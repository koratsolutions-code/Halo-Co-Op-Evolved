#include "net_server.h"
#include "log.h"
#include "pads.h"

#include "../common/armor_colors.h"
#include "../common/skins.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace {

struct Slot {
    bool connected = false;
    sockaddr_in address{};
    char nickname[proto::k_nickname_size] = {};
    ULONGLONG last_seen = 0;
    uint32_t last_sequence = 0;
    unsigned inputs = 0;             // contador de la ventana actual
    unsigned inputs_per_second = 0;  // último valor medido
    uint32_t armor_color = 0;  // ArmorRgb (lo manda el cliente)
    uint8_t skin = 0;         // índice en k_skins (lo manda el cliente)
    uint8_t subtitles = 1;    // 0: no quiere la copia de los subtítulos (lo manda el cliente)
    // Mira directa con mouse: último total recibido (el primero de cada conexión solo marca el punto de partida).
    bool look_started = false;
    uint32_t look_sequence = 0;
    double yaw_total = 0, pitch_total = 0;
    ULONGLONG last_look = 0;
    // Menú F2 del amigo (suicidarse / ir junto a otro): id del último pedido, para no pasar sus repeticiones.
    bool action_started = false;
    uint32_t last_action_id = 0;
};

// Límite de ritmo: deja pasar hasta `burst` seguidos y después uno cada `refill_ms`.
struct Bucket {
    int tokens = 0;
    ULONGLONG refilled = 0;  // hasta cuándo están contadas las fichas nuevas (0: sin estrenar, o sea lleno)

    bool take(int burst, ULONGLONG refill_ms) {
        ULONGLONG now = GetTickCount64();
        if (!refilled) {
            tokens = burst;
            refilled = now;
        }
        ULONGLONG fresh = (now - refilled) / refill_ms;
        if (fresh) {
            tokens = int(std::min(ULONGLONG(burst), ULONGLONG(tokens) + fresh));
            refilled += fresh * refill_ms;
        }
        if (tokens <= 0) return false;
        --tokens;
        return true;
    }
};

// Lo que es del lugar (jugador 2, 3 o 4) y no de quien lo ocupa ahora. release_slot no lo toca: si cada conexión
// lo dejara en cero, quien entra y sale sin parar se saltaría estos límites.
struct Place {
    // Fotogramas completos pedidos: el DLL del juego manda uno cada vez que este número cambia, y recuerda el
    // último que vio aunque el lugar cambie de dueño. Por eso no vuelve a 0 y sube también con cada entrada: si no,
    // el primer pedido de quien entra podía coincidir con el número recordado y perderse.
    uint32_t keyframe_requests = 0;
    ULONGLONG last_keyframe_request = 0;  // para no aceptar más de 4 por segundo
    // Pedidos del menú F2 del amigo: cada uno va al juego y deja una línea en el log.
    Bucket actions;
    unsigned actions_ignored = 0;  // los que pasaron el límite y todavía no se avisaron en el log
    ULONGLONG actions_ignored_log = 0;
};

// Un pedido del menú F2 se hace a mano (abrir el menú y elegir; el menú se cierra con cada pedido) y el juego hace
// como mucho uno por segundo y por jugador. Con cinco seguidos y después uno cada 500 ms, un pedido solo se ignora
// si ya pasaron otros cinco en los 2,5 s anteriores: eso no sale de clics, sale de un programa.
constexpr int k_action_burst = 5;
constexpr ULONGLONG k_action_refill_ms = 500;

SOCKET g_socket = INVALID_SOCKET;
std::thread g_thread;
std::atomic<bool> g_running{false};
std::mutex g_mutex;
// El hilo del servidor usa g_socket hasta que termina. Los demás hilos solo con g_mutex o con g_send_mutex tomado:
// net_server_stop lo cierra con los dos. El audio usa g_send_mutex para no tener g_mutex durante el envío.
std::mutex g_send_mutex;
Slot g_slots[k_remote_players];
Place g_places[k_remote_players];  // con g_mutex
std::atomic<int> g_fps{60};
proto::VideoStatus g_video_status;
ULONGLONG g_video_status_time = 0;
HostOptions g_host_options;  // con g_mutex
proto::HostMenu g_host_menu;  // con g_mutex
bool g_host_menu_pending = false;
proto::HostRules g_host_rules;  // con g_mutex: lo último que llegó del menú F2 del host
bool g_host_rules_pending = false;
proto::FriendlyFire g_host_fire;  // con g_mutex: lo mismo
bool g_host_fire_pending = false;

// Expulsados hace poco (con g_mutex): su IP no puede volver a entrar durante un minuto. Sin contraseña, así un
// desconocido de la red de Radmin no vuelve a tomar el lugar apenas lo echan; un amigo puede volver al rato.
constexpr ULONGLONG k_kick_block_ms = 60000;
struct Blocked {
    uint32_t ip = 0;
    ULONGLONG until = 0;
} g_blocked[8];

bool blocked(const sockaddr_in& from) {
    ULONGLONG now = GetTickCount64();
    for (const Blocked& b : g_blocked)
        if (b.ip == from.sin_addr.s_addr && now < b.until) return true;
    return false;
}

void block(const sockaddr_in& from) {
    Blocked* slot = &g_blocked[0];  // el que vence antes se reemplaza
    for (Blocked& b : g_blocked)
        if (b.ip == from.sin_addr.s_addr || b.until < slot->until) slot = &b;
    slot->ip = from.sin_addr.s_addr;
    slot->until = GetTickCount64() + k_kick_block_ms;
}

// Entradas por IP (con g_mutex): como mucho 5 en 10 s. Cada entrada hace que el juego abra un codificador de video
// en su hilo de dibujo y deja líneas en el log, así que alguien de la red que entrara y saliera sin parar frenaría
// el juego y llenaría el disco. Una persona no llega a ese ritmo ni reconectándose varias veces seguidas.
constexpr int k_joins_per_window = 5;
constexpr ULONGLONG k_join_window_ms = 10000;
struct Joins {
    uint32_t ip = 0;
    ULONGLONG last = 0;                        // el último intento (0: renglón sin usar)
    ULONGLONG times[k_joins_per_window] = {};  // las últimas entradas (0: ninguna); la más vieja se reemplaza
} g_joins[16];

// true si esta IP puede entrar ahora; en ese caso la entrada queda anotada.
bool join_allowed(const sockaddr_in& from) {
    ULONGLONG now = GetTickCount64();
    Joins* entry = nullptr;
    Joins* unused = &g_joins[0];  // para una IP nueva: el renglón que hace más tiempo no se usa
    for (Joins& j : g_joins) {
        if (j.last && j.ip == from.sin_addr.s_addr) entry = &j;
        if (j.last < unused->last) unused = &j;
    }
    if (!entry) {
        entry = unused;
        *entry = Joins{};
        entry->ip = from.sin_addr.s_addr;
    }
    entry->last = now;
    ULONGLONG* oldest = &entry->times[0];
    for (ULONGLONG& time : entry->times)
        if (time < *oldest) oldest = &time;
    if (*oldest && now - *oldest < k_join_window_ms) return false;  // ya van 5 en los últimos 10 s
    *oldest = now;
    return true;
}

// Líneas de conexión y de desconexión en el log (con g_mutex). El límite es uno solo para todas: en la red local
// se puede cambiar de IP y esquivar la cuenta por IP. En una partida normal son pocas (tres amigos que entran o
// salen a la vez): pasan hasta 12 seguidas y después una por segundo; de las demás solo queda cuántas fueron.
Bucket g_join_log;
unsigned g_join_log_omitted = 0;
ULONGLONG g_join_log_omitted_time = 0;  // cuándo se omitió la última

void log_omitted_joins() {
    if (!g_join_log_omitted) return;
    log_write("(%u líneas de conexión y desconexión omitidas: eran demasiadas seguidas)", g_join_log_omitted);
    g_join_log_omitted = 0;
}

bool join_log_allowed() {
    if (!g_join_log.take(12, 1000)) {
        ++g_join_log_omitted;
        g_join_log_omitted_time = GetTickCount64();
        return false;
    }
    log_omitted_joins();  // antes de la línea que sí se escribe
    return true;
}

// El nombre llega tal cual de la red: se deja solo UTF-8 válido (sin cortar una letra por la mitad) y sin
// caracteres de control, para que el log, el panel y los nombres sobre los personajes no muestren basura.
void clean_nickname(char* name, size_t size) {
    char out[proto::k_nickname_size] = {};
    size_t used = 0;
    auto* in = reinterpret_cast<const unsigned char*>(name);
    size_t length = strnlen(name, size);
    for (size_t i = 0; i < length;) {
        unsigned char c = in[i];
        size_t bytes = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
        bool valid = bytes > 0 && i + bytes <= length && !(bytes == 2 && c < 0xC2);
        for (size_t k = 1; valid && k < bytes; ++k) valid = (in[i + k] & 0xC0) == 0x80;
        if (!valid) {  // byte suelto o letra cortada: se salta
            ++i;
            continue;
        }
        if (used + bytes >= sizeof(out)) break;
        if (bytes == 1 && (c < 0x20 || c == 0x7F)) {
            if (used && out[used - 1] != ' ') out[used++] = ' ';  // control (salto de línea, tab...) -> espacio
        } else {
            memcpy(out + used, in + i, bytes);
            used += bytes;
        }
        i += bytes;
    }
    size_t start = 0;
    while (start < used && out[start] == ' ') ++start;
    while (used > start && out[used - 1] == ' ') --used;
    memset(name, 0, size);
    memcpy(name, out + start, used - start);
}

// Con g_mutex tomado.
proto::HostRules current_rules() {
    proto::HostRules rules;
    rules.friends_teleport = g_host_options.friends_teleport ? 1 : 0;
    return rules;
}

// Con g_mutex tomado.
void set_friendly_fire(const bool (&on)[4]) {
    for (int p = 0; p < 4; ++p) {
        if (on[p] != g_host_options.friendly_fire[p])
            log_write("Fuego amigo de J%d: %s", p + 1, on[p] ? "activado" : "apagado");
        g_host_options.friendly_fire[p] = on[p];
    }
}

// Con g_mutex tomado. Le dice al DLL del juego a quién mandar cada cuadrante y qué nombres y colores poner.
void send_video_config() {
    proto::VideoConfig config;
    config.fps = uint8_t(g_fps.load());
    config.name_tags = g_host_options.enabled ? 1 : 0;
    config.name_fov = uint8_t(g_host_options.fov);
    memcpy(config.names[0], g_host_options.host_name, sizeof(config.names[0]));
    config.armor_colors[0] = armor_sanitize(g_host_options.host_armor_color);
    config.skins[0] = uint8_t(g_host_options.host_skin);
    config.p1_fullscreen = g_host_options.p1_fullscreen ? 1 : 0;
    config.full_cinematics = g_host_options.full_cinematics ? 1 : 0;
    config.hide_subtitles = g_host_options.hide_subtitles ? 1 : 0;
    config.copy_subtitles = g_host_options.copy_subtitles ? 1 : 0;
    config.subtitles_for[0] = g_host_options.p1_subtitles ? 1 : 0;
    config.lang = uint8_t(g_host_options.lang);
    for (int i = 0; i < k_remote_players; ++i) {
        config.targets[i].active = g_slots[i].connected ? 1 : 0;
        config.targets[i].ip = g_slots[i].address.sin_addr.s_addr;
        config.targets[i].port = g_slots[i].address.sin_port;
        config.targets[i].keyframe_requests = g_places[i].keyframe_requests;
        if (g_slots[i].connected) {
            memcpy(config.names[i + 1], g_slots[i].nickname, sizeof(config.names[i + 1]));
            config.armor_colors[i + 1] = g_slots[i].armor_color;
            config.skins[i + 1] = g_slots[i].skin;
            config.subtitles_for[i + 1] = g_slots[i].subtitles;
        }
    }
    sockaddr_in game{};
    game.sin_family = AF_INET;
    game.sin_port = htons(proto::k_video_control_port);
    game.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(g_socket, reinterpret_cast<const char*>(&config), sizeof(config), 0, reinterpret_cast<sockaddr*>(&game),
           sizeof(game));
    proto::HostRules rules = current_rules();  // para la casilla del menú F2 del host
    sendto(g_socket, reinterpret_cast<const char*>(&rules), sizeof(rules), 0, reinterpret_cast<sockaddr*>(&game),
           sizeof(game));
    proto::FriendlyFire fire;
    for (int p = 0; p < 4; ++p)
        if (!g_host_options.friendly_fire[p]) fire.off |= uint8_t(1 << p);
    sendto(g_socket, reinterpret_cast<const char*>(&fire), sizeof(fire), 0, reinterpret_cast<sockaddr*>(&game),
           sizeof(game));
}

// Solo se atiende a Radmin VPN (26.0.0.0/8), redes locales y este PC. Así, aunque el puerto quede abierto a
// internet (firewall en "redes públicas", reenvío de puertos del router), nadie de afuera puede tomar un jugador.
bool allowed_source(const sockaddr_in& from) {
    uint32_t ip = ntohl(from.sin_addr.s_addr);
    auto in = [ip](uint32_t net, int bits) { return (ip >> (32 - bits)) == (net >> (32 - bits)); };
    bool allowed = in(0x7F000000, 8) ||   // 127.0.0.0/8: este PC
                   in(0x1A000000, 8) ||   // 26.0.0.0/8: Radmin VPN
                   in(0x0A000000, 8) ||   // 10.0.0.0/8
                   in(0xAC100000, 12) ||  // 172.16.0.0/12
                   in(0xC0A80000, 16);    // 192.168.0.0/16
    if (!allowed) {
        static ULONGLONG last_log = 0;  // sin inundar el log si alguien insiste
        if (GetTickCount64() - last_log > 60000) {
            last_log = GetTickCount64();
            log_write("Ignorado un paquete de una dirección fuera de Radmin VPN y de la red local");
        }
    }
    return allowed;
}

bool same_address(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

void format_address(const sockaddr_in& address, char* out, size_t size) {
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
    snprintf(out, size, "%s", ip);
}

template <typename T>
void send_to(const sockaddr_in& to, const T& message) {
    sendto(g_socket, reinterpret_cast<const char*>(&message), sizeof(T), 0, reinterpret_cast<const sockaddr*>(&to),
           sizeof(to));
}

// Con g_mutex tomado.
void release_slot(int index, const char* why) {
    Slot& slot = g_slots[index];
    if (!slot.connected) return;
    if (join_log_allowed())
        log_write("Jugador %d (%s) desconectado: %s", index + k_first_remote_player, slot.nickname, why);
    slot = Slot{};
    pads_reset(index + k_first_remote_player);
}

int slot_of(const sockaddr_in& from) {
    for (int i = 0; i < k_remote_players; ++i)
        if (g_slots[i].connected && same_address(g_slots[i].address, from)) return i;
    return -1;
}

// Con g_mutex tomado. Expulsa a quien esté en ese lugar: su IP no puede volver a entrar durante un minuto.
void kick_locked(int index) {
    if (index < 0 || index >= k_remote_players || !g_slots[index].connected) return;
    proto::Kicked kicked;
    send_to(g_slots[index].address, kicked);
    block(g_slots[index].address);
    release_slot(index, "expulsado por el host");
}

// Un cliente conectado manda su mando cada 4 ms: si de un lugar no llega nada en este tiempo, ese cliente ya no está
// (se cerró mal, o se perdió su aviso de salida), aunque el lugar todavía no haya vencido.
constexpr ULONGLONG k_gone_ms = 1000;

void handle_hello(const proto::Hello& hello, const sockaddr_in& from) {
    proto::Welcome welcome;
    welcome.player = hello.player;
    int index = hello.player - k_first_remote_player;
    char ip[64];
    format_address(from, ip, sizeof(ip));
    bool too_many = false;

    if (hello.version != proto::k_version) {
        welcome.reason = proto::Reason::bad_version;
    } else if (blocked(from)) {
        welcome.reason = proto::Reason::kicked;
    } else if (index < 0 || index >= k_remote_players) {
        welcome.reason = proto::Reason::bad_player;
    } else {
        Slot& slot = g_slots[index];
        bool mine = slot.connected && same_address(slot.address, from);
        // La misma persona vuelve a entrar después de que su cliente se cerró mal: misma IP, otro puerto (cada
        // conexión usa uno nuevo) y el cliente anterior ya no está. No se la rechaza hasta que venza el lugar.
        bool returned = slot.connected && !mine && slot.address.sin_addr.s_addr == from.sin_addr.s_addr &&
                        GetTickCount64() - slot.last_seen > k_gone_ms;
        if (slot.connected && !mine && !returned) {
            welcome.reason = proto::Reason::slot_taken;
        } else if (!mine && !join_allowed(from)) {
            // Demasiadas entradas seguidas desde esta IP (el cliente lo reintenta: se pasa solo a los 10 s).
            welcome.reason = proto::Reason::too_many;
            too_many = true;
        } else {
            if (returned) release_slot(index, "volvió a entrar desde otro puerto");
            // Si esta misma persona estaba en otro jugador, lo suelta.
            int previous = slot_of(from);
            if (previous >= 0 && previous != index) release_slot(previous, "cambió de jugador");
            bool is_new = !slot.connected;
            slot.connected = true;
            slot.address = from;
            memcpy(slot.nickname, hello.nickname, sizeof(slot.nickname));
            clean_nickname(slot.nickname, sizeof(slot.nickname));
            slot.last_seen = GetTickCount64();
            slot.last_sequence = 0;
            slot.look_started = false;
            welcome.accepted = 1;
            if (is_new) {
                ++g_places[index].keyframe_requests;  // un fotograma completo para quien entra (ver Place)
                if (join_log_allowed())
                    log_write("Jugador %d conectado: \"%s\" desde %s", hello.player, slot.nickname, ip);
            }
        }
    }
    // Alguien que insiste miles de veces no llena el log: como mucho una línea por segundo.
    static ULONGLONG last_rejected_log = 0;
    if (!welcome.accepted && GetTickCount64() - last_rejected_log >= 1000) {
        last_rejected_log = GetTickCount64();
        log_write("Rechazado %s como jugador %d (motivo %d)%s", ip, hello.player, int(welcome.reason),
                  too_many ? ": demasiadas entradas seguidas desde esa IP" : "");
    }
    send_to(from, welcome);
}

void handle_input(const proto::Input& input, const sockaddr_in& from) {
    int index = slot_of(from);
    if (index < 0) return;
    Slot& slot = g_slots[index];
    slot.last_seen = GetTickCount64();
    // Paquetes que llegan desordenados: el estado viejo no debe pisar al nuevo.
    if (input.sequence <= slot.last_sequence && slot.last_sequence - input.sequence < 1000) return;
    slot.last_sequence = input.sequence;
    ++slot.inputs;
    PadState state;
    state.buttons = input.pad.buttons;
    state.left_trigger = input.pad.left_trigger;
    state.right_trigger = input.pad.right_trigger;
    state.lx = input.pad.lx;
    state.ly = input.pad.ly;
    state.rx = input.pad.rx;
    state.ry = input.pad.ry;
    pads_update(index + k_first_remote_player, state);
}

// Mira directa: lo que el mouse se movió desde el paquete anterior va enseguida al DLL del juego, que lo suma a
// la cámara de ese jugador. Con g_mutex tomado.
void handle_mouse_look(const proto::MouseLook& look, const sockaddr_in& from) {
    int index = slot_of(from);
    if (index < 0) return;
    Slot& slot = g_slots[index];
    slot.last_seen = GetTickCount64();
    // Totales inválidos (NaN, infinito) no se guardan: si no, todas las diferencias siguientes darían NaN.
    if (!std::isfinite(look.yaw_total) || !std::isfinite(look.pitch_total)) return;
    if (slot.look_started && look.sequence <= slot.look_sequence && slot.look_sequence - look.sequence < 1000) return;
    double yaw = look.yaw_total - slot.yaw_total, pitch = look.pitch_total - slot.pitch_total;
    bool first = !slot.look_started;
    slot.look_started = true;
    slot.look_sequence = look.sequence;
    slot.yaw_total = look.yaw_total;
    slot.pitch_total = look.pitch_total;
    slot.last_look = GetTickCount64();
    // Un salto enorme solo puede ser un error (o un cliente que reinició sus totales): se descarta.
    if (first || !(std::fabs(yaw) < 3.0 && std::fabs(pitch) < 3.0) || (yaw == 0 && pitch == 0)) return;
    proto::Aim aim;
    aim.yaw[index] = float(yaw);
    aim.pitch[index] = float(pitch);
    sockaddr_in game{};
    game.sin_family = AF_INET;
    game.sin_port = htons(proto::k_video_control_port);
    game.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(g_socket, reinterpret_cast<const char*>(&aim), sizeof(aim), 0, reinterpret_cast<sockaddr*>(&game),
           sizeof(game));
}

// Menú F2 de un amigo: suicidarse o ir junto a otro jugador. Va al DLL del juego una sola vez por pedido y con el
// número de jugador del lugar que ocupa quien lo mandó. Con g_mutex tomado.
void handle_player_action(const proto::PlayerAction& action, const sockaddr_in& from) {
    int index = slot_of(from);
    if (index < 0) return;
    Slot& slot = g_slots[index];
    slot.last_seen = GetTickCount64();
    if (slot.action_started && action.id <= slot.last_action_id) return;  // repetición o paquete viejo
    slot.action_started = true;
    slot.last_action_id = action.id;
    // Ir junto a uno mismo no existe en el menú del cliente: no se le pasa al juego.
    bool valid = action.action == proto::Action::suicide || action.action == proto::Action::reappear ||
                 (action.action == proto::Action::teleport && action.target >= 1 && action.target <= 4 &&
                  action.target != index + k_first_remote_player);
    if (!valid) return;
    // Más pedidos nuevos de los que se pueden hacer a mano: se ignoran, sin una línea en el log por cada uno
    // (server_thread avisa cada tanto cuántos fueron).
    Place& place = g_places[index];
    if (!place.actions.take(k_action_burst, k_action_refill_ms)) {
        ++place.actions_ignored;
        return;
    }
    // El host decide si los amigos pueden teletransportarse. Se corta aquí y no solo en el botón del cliente: así
    // tampoco puede uno viejo o modificado.
    if (action.action == proto::Action::teleport && !g_host_options.friends_teleport) {
        log_write("Jugador %d quiso ir junto al jugador %d: el host tiene apagado el teletransporte de los amigos",
                  index + k_first_remote_player, action.target);
        return;
    }
    proto::PlayerAction forward = action;
    forward.player = uint8_t(index + k_first_remote_player);
    sockaddr_in game{};
    game.sin_family = AF_INET;
    game.sin_port = htons(proto::k_video_control_port);
    game.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(g_socket, reinterpret_cast<const char*>(&forward), sizeof(forward), 0, reinterpret_cast<sockaddr*>(&game),
           sizeof(game));
    if (action.action == proto::Action::suicide)
        log_write("Jugador %d se suicida (menú F2)", forward.player);
    else if (action.action == proto::Action::reappear)
        log_write("Jugador %d vuelve a entrar en el mapa (menú F2)", forward.player);
    else
        log_write("Jugador %d va junto al jugador %d (menú F2)", forward.player, action.target);
}

void server_thread() {
    char buffer[1500];
    ULONGLONG last_rate = GetTickCount64();
    ULONGLONG last_video_config = 0;
    while (g_running) {
        sockaddr_in from{};
        int from_size = sizeof(from);
        int size = recvfrom(g_socket, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &from_size);
        std::lock_guard lock(g_mutex);
        if (size > 0 && allowed_source(from)) {
            if (const proto::Header* header = proto::header_of(buffer, size)) {
                switch (header->type) {
                case proto::Type::hello:
                    if (auto* m = proto::as<proto::Hello>(buffer, size)) handle_hello(*m, from);
                    break;
                case proto::Type::input:
                    if (auto* m = proto::as<proto::Input>(buffer, size)) handle_input(*m, from);
                    break;
                case proto::Type::ping:
                    if (auto* m = proto::as<proto::Ping>(buffer, size)) {
                        // Solo se contesta a jugadores conectados: el cliente recién manda pings tras el welcome.
                        int index = slot_of(from);
                        if (index < 0) break;
                        g_slots[index].last_seen = GetTickCount64();
                        proto::Pong pong;
                        pong.client_time_us = m->client_time_us;
                        bool game = g_video_status_time && GetTickCount64() - g_video_status_time < 3000;
                        pong.direct_aim_ready = game && g_video_status.aim_ready;
                        pong.skins_available = game ? g_video_status.skins_available : 0;
                        // Jugador que no está en la misión en curso (se conectó después de que empezó).
                        pong.watching = game && index >= 0 && g_video_status.local_players &&
                                        index + k_first_remote_player > g_video_status.local_players;
                        pong.host_subtitles = !g_host_options.hide_subtitles && g_host_options.copy_subtitles;
                        send_to(from, pong);
                        send_to(from, current_rules());
                    }
                    break;
                case proto::Type::mouse_look:
                    if (auto* m = proto::as<proto::MouseLook>(buffer, size)) handle_mouse_look(*m, from);
                    break;
                case proto::Type::player_action:
                    if (auto* m = proto::as<proto::PlayerAction>(buffer, size)) handle_player_action(*m, from);
                    break;
                case proto::Type::player_options:
                    if (auto* m = proto::as<proto::PlayerOptions>(buffer, size)) {
                        int index = slot_of(from);
                        if (index >= 0) g_slots[index].armor_color = armor_sanitize(m->armor_color);
                        if (index >= 0 && m->skin < k_skin_count) g_slots[index].skin = m->skin;
                        if (index >= 0) g_slots[index].subtitles = m->subtitles ? 1 : 0;
                    }
                    break;
                case proto::Type::bye: {
                    int index = slot_of(from);
                    if (index >= 0) release_slot(index, "salió");
                    break;
                }
                case proto::Type::keyframe_request: {
                    int index = slot_of(from);
                    // Cada pedido hace una imagen completa (pesada): más de 4 por segundo no ayudan y saturan la subida.
                    if (index >= 0 && GetTickCount64() - g_places[index].last_keyframe_request >= 250) {
                        g_places[index].last_keyframe_request = GetTickCount64();
                        ++g_places[index].keyframe_requests;
                        g_slots[index].last_seen = GetTickCount64();
                        send_video_config();  // que llegue ya, no en el próximo envío periódico
                    }
                    break;
                }
                case proto::Type::video_status:
                    if (auto* m = proto::as<proto::VideoStatus>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                        g_video_status = *m;
                        g_video_status_time = GetTickCount64();
                    }
                    break;
                case proto::Type::host_menu:
                    if (auto* m = proto::as<proto::HostMenu>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                        g_host_menu = *m;
                        g_host_menu_pending = true;
                    }
                    break;
                case proto::Type::host_rules:
                    if (auto* m = proto::as<proto::HostRules>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                        g_host_rules = *m;
                        g_host_rules_pending = true;
                    }
                    break;
                case proto::Type::friendly_fire:
                    // Vale ya, en plena pelea: no espera a que el panel lo guarde ni al próximo envío periódico.
                    if (auto* m = proto::as<proto::FriendlyFire>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) {
                        g_host_fire = *m;
                        g_host_fire_pending = true;
                        bool on[4];
                        for (int p = 0; p < 4; ++p) on[p] = !(m->off & (1 << p));
                        if (memcmp(on, g_host_options.friendly_fire, sizeof(on)) != 0) {
                            set_friendly_fire(on);
                            send_video_config();
                        }
                    }
                    break;
                case proto::Type::host_kick:
                    // Se expulsa aquí mismo, no cuando el panel lo atienda: con un cuadro de mensaje abierto el
                    // panel no atiende nada, y al cerrarlo el expulsado sería quien estuviera entonces en ese lugar.
                    // El DLL lo manda dos veces: la segunda ya no encuentra a nadie.
                    if (auto* m = proto::as<proto::HostKick>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && m->player >= k_first_remote_player &&
                        m->player < k_first_remote_player + k_remote_players &&
                        g_slots[m->player - k_first_remote_player].connected) {
                        log_write("Jugador %d expulsado desde el menú F2 del juego", m->player);
                        kick_locked(m->player - k_first_remote_player);
                    }
                    break;
                default:
                    break;
                }
            }
        }
        ULONGLONG now = GetTickCount64();
        for (int i = 0; i < k_remote_players; ++i)
            if (g_slots[i].connected && now - g_slots[i].last_seen > proto::k_timeout_ms)
                release_slot(i, "sin respuesta");
        if (now - last_video_config >= 250) {
            send_video_config();
            last_video_config = now;
        }
        if (now - last_rate >= 1000) {
            for (Slot& slot : g_slots) {
                slot.inputs_per_second = slot.inputs;
                slot.inputs = 0;
            }
            // Pedidos del menú F2 ignorados por pasar el límite: un aviso por lugar cada 5 s como mucho.
            for (int i = 0; i < k_remote_players; ++i) {
                Place& place = g_places[i];
                if (!place.actions_ignored || now - place.actions_ignored_log < 5000) continue;
                log_write("Jugador %d: %u pedidos del menú F2 ignorados (más de los que se hacen a mano)",
                          i + k_first_remote_player, place.actions_ignored);
                place.actions_ignored = 0;
                place.actions_ignored_log = now;
            }
            // Líneas de conexión omitidas que quedaron sin avisar porque la tanda ya terminó.
            if (GetTickCount64() - g_join_log_omitted_time >= 3000) log_omitted_joins();
            last_rate = now;
        }
    }
}

}  // namespace

bool net_server_start() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_socket == INVALID_SOCKET) {
        WSACleanup();
        return false;
    }

    // Sin esto, un ICMP "puerto inalcanzable" (cliente que se cerró) hace fallar el próximo recvfrom.
    BOOL off = FALSE;
    DWORD returned = 0;
    WSAIoctl(g_socket, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &returned, nullptr, nullptr);
    DWORD timeout_ms = 100;  // para revisar desconexiones aunque no llegue nada
    setsockopt(g_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    // El puerto es solo de este socket. Sin esto, otro programa de este PC puede abrir el mismo puerto en una de
    // las direcciones del PC (la de Radmin, 127.0.0.1) y quedarse con los paquetes de los amigos o del juego. Al
    // cerrar el socket el puerto queda libre enseguida (es UDP): cerrar y volver a abrir el programa sigue andando.
    BOOL exclusive = TRUE;
    setsockopt(g_socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive),
               sizeof(exclusive));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(proto::k_port);
    address.sin_addr.s_addr = INADDR_ANY;
    if (bind(g_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        log_write("No se pudo abrir el puerto UDP %u (error %d)", proto::k_port, WSAGetLastError());
        closesocket(g_socket);
        g_socket = INVALID_SOCKET;
        WSACleanup();
        return false;
    }
    g_running = true;
    g_thread = std::thread(server_thread);
    log_write("Servidor escuchando en UDP %u", proto::k_port);
    return true;
}

void net_server_stop() {
    if (!g_running) return;
    {
        std::lock_guard lock(g_mutex);
        proto::Kicked bye;
        bye.reason = proto::Reason::host_closed;
        for (int i = 0; i < k_remote_players; ++i) {
            if (g_slots[i].connected) send_to(g_slots[i].address, bye);
            release_slot(i, "el host se cerró");
        }
        log_omitted_joins();
    }
    g_running = false;
    if (g_thread.joinable()) g_thread.join();
    {
        // Con los dos candados nadie está usando el socket en otro hilo (el de audio puede seguir vivo), y quien
        // llegue después lo encuentra ya cerrado.
        std::scoped_lock lock(g_mutex, g_send_mutex);
        closesocket(g_socket);
        g_socket = INVALID_SOCKET;
    }
    WSACleanup();
}

PlayerInfo net_server_player(int player) {
    PlayerInfo info;
    int index = player - k_first_remote_player;
    if (index < 0 || index >= k_remote_players) return info;
    std::lock_guard lock(g_mutex);
    const Slot& slot = g_slots[index];
    info.connected = slot.connected;
    if (!slot.connected) return info;
    memcpy(info.nickname, slot.nickname, sizeof(info.nickname));
    format_address(slot.address, info.address, sizeof(info.address));
    info.ms_since_packet = unsigned(GetTickCount64() - slot.last_seen);
    info.inputs_per_second = slot.inputs_per_second;
    info.armor_color = slot.armor_color;
    info.skin = slot.skin;
    info.direct_aim = slot.last_look && GetTickCount64() - slot.last_look < 2000;
    return info;
}

void net_server_send_audio(const uint8_t* packet, size_t size) {
    sockaddr_in targets[k_remote_players];
    int count = 0;
    {
        std::lock_guard lock(g_mutex);
        for (const Slot& slot : g_slots)
            if (slot.connected) targets[count++] = slot.address;
    }
    // Lo llama el hilo de audio: sin g_mutex, para no frenar al servidor, pero net_server_stop no puede cerrar el
    // socket en medio del envío (ver g_send_mutex).
    std::lock_guard lock(g_send_mutex);
    if (g_socket == INVALID_SOCKET) return;
    for (int i = 0; i < count; ++i)
        sendto(g_socket, reinterpret_cast<const char*>(packet), int(size), 0,
               reinterpret_cast<const sockaddr*>(&targets[i]), sizeof(targets[i]));
}

void net_server_set_fps(int fps) {
    g_fps = fps;
    log_write("Video a %d FPS", fps);
}

int net_server_fps() {
    return g_fps;
}

bool net_server_video_status(proto::VideoStatus& status) {
    std::lock_guard lock(g_mutex);
    if (!g_video_status_time || GetTickCount64() - g_video_status_time > 3000) return false;
    status = g_video_status;
    return true;
}

void net_server_set_host_options(const HostOptions& options) {
    std::lock_guard lock(g_mutex);
    if (options.friends_teleport != g_host_options.friends_teleport)
        log_write("Teletransporte de los amigos: %s", options.friends_teleport ? "permitido" : "apagado");
    set_friendly_fire(options.friendly_fire);
    g_host_options = options;
    g_host_options.host_name[sizeof(g_host_options.host_name) - 1] = '\0';
}

bool net_server_take_host_menu(proto::HostMenu& menu) {
    std::lock_guard lock(g_mutex);
    if (!g_host_menu_pending) return false;
    g_host_menu_pending = false;
    menu = g_host_menu;
    return true;
}

bool net_server_take_host_rules(proto::HostRules& rules) {
    std::lock_guard lock(g_mutex);
    if (!g_host_rules_pending) return false;
    g_host_rules_pending = false;
    rules = g_host_rules;
    return true;
}

bool net_server_take_friendly_fire(proto::FriendlyFire& fire) {
    std::lock_guard lock(g_mutex);
    if (!g_host_fire_pending) return false;
    g_host_fire_pending = false;
    fire = g_host_fire;
    return true;
}

void net_server_kick(int player) {
    std::lock_guard lock(g_mutex);
    kick_locked(player - k_first_remote_player);
}
