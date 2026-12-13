#include "net_server.h"
#include "log.h"
#include "pads.h"

#include "../common/armor_colors.h"
#include "../common/skins.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>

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
    uint32_t keyframe_requests = 0;
    ULONGLONG last_keyframe_request = 0;  // para no aceptar más de 4 por segundo
    uint32_t armor_color = 0;  // ArmorRgb (lo manda el cliente)
    uint8_t skin = 0;         // índice en k_skins (lo manda el cliente)
    uint8_t subtitles = 1;    // 0: no quiere la copia de los subtítulos (lo manda el cliente)
    // Mira directa con mouse: último total recibido (el primero de cada conexión solo marca el punto de partida).
    bool look_started = false;
    uint32_t look_sequence = 0;
    double yaw_total = 0, pitch_total = 0;
    ULONGLONG last_look = 0;
};

SOCKET g_socket = INVALID_SOCKET;
std::thread g_thread;
std::atomic<bool> g_running{false};
std::mutex g_mutex;
Slot g_slots[k_remote_players];
std::atomic<int> g_fps{60};
proto::VideoStatus g_video_status;
ULONGLONG g_video_status_time = 0;
HostOptions g_host_options;  // con g_mutex
proto::HostMenu g_host_menu;  // con g_mutex
bool g_host_menu_pending = false;
int g_host_kick = 0;  // con g_mutex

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
        config.targets[i].keyframe_requests = g_slots[i].keyframe_requests;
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
    log_write("Jugador %d (%s) desconectado: %s", index + k_first_remote_player, slot.nickname, why);
    slot = Slot{};
    pads_reset(index + k_first_remote_player);
}

int slot_of(const sockaddr_in& from) {
    for (int i = 0; i < k_remote_players; ++i)
        if (g_slots[i].connected && same_address(g_slots[i].address, from)) return i;
    return -1;
}

void handle_hello(const proto::Hello& hello, const sockaddr_in& from) {
    proto::Welcome welcome;
    welcome.player = hello.player;
    int index = hello.player - k_first_remote_player;
    char ip[64];
    format_address(from, ip, sizeof(ip));

    if (hello.version != proto::k_version) {
        welcome.reason = proto::Reason::bad_version;
    } else if (blocked(from)) {
        welcome.reason = proto::Reason::kicked;
    } else if (index < 0 || index >= k_remote_players) {
        welcome.reason = proto::Reason::bad_player;
    } else {
        Slot& slot = g_slots[index];
        if (slot.connected && !same_address(slot.address, from)) {
            welcome.reason = proto::Reason::slot_taken;
        } else {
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
            if (is_new) log_write("Jugador %d conectado: \"%s\" desde %s", hello.player, slot.nickname, ip);
        }
    }
    // Alguien que insiste miles de veces no llena el log: como mucho una línea por segundo.
    static ULONGLONG last_rejected_log = 0;
    if (!welcome.accepted && GetTickCount64() - last_rejected_log >= 1000) {
        last_rejected_log = GetTickCount64();
        log_write("Rechazado %s como jugador %d (motivo %d)", ip, hello.player, int(welcome.reason));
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
                    }
                    break;
                case proto::Type::mouse_look:
                    if (auto* m = proto::as<proto::MouseLook>(buffer, size)) handle_mouse_look(*m, from);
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
                    if (index >= 0 && GetTickCount64() - g_slots[index].last_keyframe_request >= 250) {
                        g_slots[index].last_keyframe_request = GetTickCount64();
                        ++g_slots[index].keyframe_requests;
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
                case proto::Type::host_kick:
                    if (auto* m = proto::as<proto::HostKick>(buffer, size);
                        m && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && m->player >= k_first_remote_player &&
                        m->player < k_first_remote_player + k_remote_players)
                        g_host_kick = m->player;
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
            last_rate = now;
        }
    }
}

}  // namespace

bool net_server_start() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    g_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_socket == INVALID_SOCKET) return false;

    // Sin esto, un ICMP "puerto inalcanzable" (cliente que se cerró) hace fallar el próximo recvfrom.
    BOOL off = FALSE;
    DWORD returned = 0;
    WSAIoctl(g_socket, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &returned, nullptr, nullptr);
    DWORD timeout_ms = 100;  // para revisar desconexiones aunque no llegue nada
    setsockopt(g_socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(proto::k_port);
    address.sin_addr.s_addr = INADDR_ANY;
    if (bind(g_socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        log_write("No se pudo abrir el puerto UDP %u (error %d)", proto::k_port, WSAGetLastError());
        closesocket(g_socket);
        g_socket = INVALID_SOCKET;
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
    }
    g_running = false;
    if (g_thread.joinable()) g_thread.join();
    closesocket(g_socket);
    g_socket = INVALID_SOCKET;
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

int net_server_take_host_kick() {
    std::lock_guard lock(g_mutex);
    int player = g_host_kick;
    g_host_kick = 0;
    return player;
}

void net_server_kick(int player) {
    int index = player - k_first_remote_player;
    if (index < 0 || index >= k_remote_players) return;
    std::lock_guard lock(g_mutex);
    if (!g_slots[index].connected) return;
    proto::Kicked kicked;
    send_to(g_slots[index].address, kicked);
    block(g_slots[index].address);
    release_slot(index, "expulsado por el host");
}
