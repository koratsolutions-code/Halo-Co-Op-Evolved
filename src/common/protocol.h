#pragma once
// Protocolo UDP entre CoOpEvolvedClient (jugadores 2-4) y CoOpEvolvedHost. Todos los enteros en little endian.
#include <cstdint>

// Ioctl de Winsock para que un ICMP "puerto inalcanzable" no haga fallar el siguiente recvfrom.
// (mstcpip.h no siempre lo declara.)
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET 0x9800000C
#endif

namespace proto {

constexpr uint16_t k_port = 27960;
// Puerto local (solo 127.0.0.1) del DLL del juego: ahí el launcher le dice a quién mandar el video.
constexpr uint16_t k_video_control_port = 27961;
constexpr uint32_t k_magic = 0x50434F48;  // "HOCP"
constexpr uint16_t k_version = 7;
constexpr int k_nickname_size = 24;       // UTF-8 con '\0'

// Si el host no recibe nada de un cliente en este tiempo, libera su lugar y suelta su mando.
constexpr int k_timeout_ms = 3000;

enum class Type : uint8_t {
    hello = 1,    // cliente -> host: quiero ser el jugador N
    welcome = 2,  // host -> cliente: respuesta al hello
    input = 3,    // cliente -> host: estado del mando
    ping = 4,     // cliente -> host
    pong = 5,     // host -> cliente (devuelve el mismo tiempo)
    bye = 6,      // cliente -> host: me desconecto
    kicked = 7,   // host -> cliente: el host te expulsó / cerró
    keyframe_request = 8,  // cliente -> host: perdí video, mándame un fotograma completo
    video = 9,             // DLL del juego -> cliente: un fragmento de un fotograma H.264
    video_config = 10,     // launcher -> DLL (local): a quién mandar video, FPS y bitrate
    video_status = 11,     // DLL -> launcher (local): estado del video para el panel
    audio = 12,            // host -> cliente: 10 ms de audio del juego en Opus
    player_options = 13,   // cliente -> host: color de armadura y skin (con cada ping)
    mouse_look = 14,       // cliente -> host: mira directa con mouse (giro y altura acumulados)
    aim = 15,              // launcher -> DLL (local): cuánto girar la cámara de J2-J4
    pads = 16,             // launcher -> DLL (local): mandos de J2-J4
    host_menu = 17,        // DLL -> launcher (local): el host cambió algo en su menú F2 dentro del juego
    host_kick = 18,        // DLL -> launcher (local): el host expulsa a un jugador desde el menú F2
    // cliente -> host y launcher -> DLL (local): suicidarse o ir junto a otro jugador (menú F2). Un host o un
    // cliente de una versión anterior ignora este tipo: por eso no cambia k_version.
    player_action = 19,
    // host -> cliente (con cada pong), launcher -> DLL y DLL -> launcher (local): lo que el host les permite a los
    // amigos. Tipo aparte para no agrandar Pong, VideoConfig ni HostMenu: las versiones anteriores lo ignoran.
    host_rules = 20,
    // launcher -> DLL (con cada video_config) y DLL -> launcher (menú F2 del host), local: quién no puede herir a los
    // otros jugadores. Tipo aparte por lo mismo que host_rules.
    friendly_fire = 21,
};

enum class Action : uint8_t {
    suicide = 1,   // el personaje del jugador muere (como unit_kill de los guiones)
    teleport = 2,  // el jugador aparece junto a target
    reappear = 3,  // el jugador vuelve a entrar en el mapa (si quedó fuera: invisible y sin recibir daño)
};

// Audio: 48 kHz estéreo, paquetes de 10 ms (480 muestras por canal) comprimidos con Opus.
constexpr int k_audio_rate = 48000;
constexpr int k_audio_channels = 2;
constexpr int k_audio_frame = 480;

constexpr int k_video_payload = 1180;  // bytes de H.264 por paquete (cabe en el MTU de Radmin)
constexpr int k_fps_options[] = {30, 60, 120};

enum class Reason : uint8_t {
    none = 0,
    slot_taken = 1,   // ese jugador ya está ocupado por otra persona
    bad_version = 2,  // cliente y host de versiones distintas
    bad_player = 3,   // jugador fuera de 2..4
    kicked = 4,
    host_closed = 5,
    too_many = 6,     // demasiadas conexiones seguidas desde el mismo PC (las versiones viejas muestran el texto general)
};

enum class VideoError : uint8_t {
    none = 0,
    nvenc_failed = 1,  // no se pudo iniciar NVENC
    no_d3d11_4 = 2,    // el juego no usa D3D11.4
    msaa = 3,          // el juego usa MSAA
};

#pragma pack(push, 1)
struct Header {
    uint32_t magic = k_magic;
    Type type;
};

struct Hello {
    Header header{k_magic, Type::hello};
    uint16_t version = k_version;
    uint8_t player = 0;  // 2..4
    char nickname[k_nickname_size] = {};
};

struct Welcome {
    Header header{k_magic, Type::welcome};
    uint8_t accepted = 0;
    Reason reason = Reason::none;
    uint8_t player = 0;
};

// Mismo formato que XINPUT_GAMEPAD.
struct GamepadState {
    uint16_t buttons = 0;
    uint8_t left_trigger = 0, right_trigger = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
};

struct Input {
    Header header{k_magic, Type::input};
    uint32_t sequence = 0;  // creciente: el host ignora paquetes viejos que lleguen desordenados
    GamepadState pad;
};

struct Ping {
    Header header{k_magic, Type::ping};
    uint64_t client_time_us = 0;
};

struct Pong {
    Header header{k_magic, Type::pong};
    uint64_t client_time_us = 0;
    uint8_t direct_aim_ready = 0;  // 1: el mod del juego puede mover la cámara directo (mira directa con mouse)
    uint16_t skins_available = 0;  // bit i: la skin i de k_skins está en la misión actual (0: aún no se sabe)
    uint8_t watching = 0;          // 1: entraste con la misión empezada; ves la pantalla entera hasta que el host
                                   // la recargue (menú F2 del host) o la vuelva a empezar desde el menú de MCC
    uint8_t host_subtitles = 1;    // 0: el host ocultó los subtítulos (o sus copias): el cliente no puede activarlos
};

// Mira directa con mouse: totales acumulados desde que el cliente se conectó, en radianes (giro: + a la
// izquierda; altura: + hacia arriba). Al mandar totales, un paquete perdido no pierde movimiento: el siguiente
// lo trae. Mientras se usa, el stick derecho del mando virtual queda en cero.
struct MouseLook {
    Header header{k_magic, Type::mouse_look};
    uint32_t sequence = 0;  // creciente: el host ignora paquetes viejos
    double yaw_total = 0, pitch_total = 0;
};

struct PlayerOptions {
    Header header{k_magic, Type::player_options};
    uint32_t armor_color = 0;  // ArmorRgb (0: por defecto; si no, 0x01RRGGBB)
    uint8_t skin = 0;          // índice en k_skins (0: Master Chief)
    uint8_t subtitles = 1;     // 0: no quiere la copia de los subtítulos en su video
};

struct Bye {
    Header header{k_magic, Type::bye};
};

struct Kicked {
    Header header{k_magic, Type::kicked};
    Reason reason = Reason::kicked;
};

// Seguido del paquete Opus.
struct AudioHeader {
    Header header{k_magic, Type::audio};
    uint32_t sequence = 0;  // creciente: el cliente detecta paquetes perdidos y los rellena
};

struct KeyframeRequest {
    Header header{k_magic, Type::keyframe_request};
};

// Seguido de hasta k_video_payload bytes del fotograma.
struct VideoHeader {
    Header header{k_magic, Type::video};
    uint32_t frame_id = 0;
    uint16_t fragment_index = 0;
    uint16_t fragment_count = 0;
    uint8_t keyframe = 0;
    uint16_t width = 0, height = 0;
    uint64_t capture_us = 0;  // reloj del host, para estadísticas
};

struct VideoTarget {
    uint8_t active = 0;
    uint32_t ip = 0;          // orden de red, como sin_addr
    uint16_t port = 0;        // orden de red, como sin_port
    uint32_t keyframe_requests = 0;  // contador: si sube, el DLL manda un fotograma completo
};

// El launcher lo manda al DLL cada 250 ms. Si el DLL deja de recibirlo, deja de mandar video.
struct VideoConfig {
    Header header{k_magic, Type::video_config};
    uint8_t fps = 60;
    VideoTarget targets[3];  // jugadores 2, 3, 4
    // Nombres sobre los jugadores (los dibuja el DLL en la pantalla del juego).
    uint8_t name_tags = 1;    // 0: apagados
    uint8_t name_fov = 70;    // FOV horizontal del juego en grados, para proyectar los nombres
    char names[4][k_nickname_size] = {};  // jugadores 1..4 (vacío: "Player N")
    uint32_t armor_colors[4] = {};        // jugadores 1..4, ArmorRgb (0: sin cambiar)
    uint8_t p1_fullscreen = 0;            // 1: el host ve solo su cuadrante a pantalla completa (F6 lo cambia)
    uint8_t skins[4] = {};                // jugadores 1..4, índice en k_skins (0: Master Chief)
    uint8_t full_cinematics = 1;          // 1: durante las cinemáticas cada amigo recibe la pantalla entera
    uint8_t hide_subtitles = 0;           // 1: el mod hace que Halo oculte los subtítulos de MCC
    uint8_t copy_subtitles = 1;           // 1: la línea de subtítulos se copia en la parte de cada jugador
    uint8_t subtitles_for[4] = {1, 1, 1, 1};  // jugadores 1..4: 0 si ese jugador no quiere la copia
    uint8_t lang = 0;                     // idioma del panel del host (0 inglés, 1 español), para el menú F2
};

// Menú F2 del host dentro del juego: lo que eligió ahí. El launcher lo guarda y lo vuelve a mandar en VideoConfig.
struct HostMenu {
    Header header{k_magic, Type::host_menu};
    uint32_t armor_color = 0;  // ArmorRgb del jugador 1
    uint8_t skin = 0;          // índice en k_skins
    uint8_t p1_subtitles = 1;  // copia de los subtítulos en la parte del jugador 1 (se ve con F6)
    uint8_t name_tags = 1;
    uint8_t full_cinematics = 1;
    uint8_t hide_subtitles = 0;
    uint8_t copy_subtitles = 1;
};

struct HostKick {
    Header header{k_magic, Type::host_kick};
    uint8_t player = 0;  // 2..4
};

// Menú F2: el cliente lo manda dos veces con el mismo id (UDP); el host lo pasa al DLL una sola vez, con player
// puesto por él según quién lo mandó (lo que diga el cliente en player no cuenta).
struct PlayerAction {
    Header header{k_magic, Type::player_action};
    uint32_t id = 0;      // creciente por cliente: el host descarta las repeticiones
    uint8_t player = 0;   // 1..4 (solo launcher -> DLL)
    Action action = Action::suicide;
    uint8_t target = 0;   // teleport: jugador 1..4 al que ir
};

// Lo que el host les permite a los amigos (panel y menú F2 del host). Quien lo hace cumplir es el launcher: el cliente
// solo lo usa para apagar sus botones.
struct HostRules {
    Header header{k_magic, Type::host_rules};
    uint8_t friends_teleport = 0;  // 1: los amigos pueden usar "Ir junto a". El host siempre puede.
};

struct FriendlyFire {
    Header header{k_magic, Type::friendly_fire};
    uint8_t off = 0;  // bit 0..3: jugadores 1..4 con el fuego amigo apagado
};

// El launcher lo manda al DLL apenas llega movimiento de un cliente: radianes a sumar a la cámara.
struct Aim {
    Header header{k_magic, Type::aim};
    float yaw[3] = {}, pitch[3] = {};  // jugadores 2, 3, 4
};

// Mandos de J2-J4: el launcher manda su estado al DLL apenas cambia y cada 50 ms.
struct Pads {
    Header header{k_magic, Type::pads};
    GamepadState pads[3];  // jugadores 2, 3, 4 (en cero si no hay nadie)
};

struct VideoStatus {
    Header header{k_magic, Type::video_status};
    uint8_t encoder_ok = 0;
    uint16_t game_width = 0, game_height = 0;
    uint16_t fps_sent[3] = {};       // por jugador 2, 3, 4
    uint32_t kbps_sent[3] = {};
    VideoError error = VideoError::none;  // el panel lo muestra en el idioma elegido
    uint8_t aim_ready = 0;  // 1: encontró las cámaras de los jugadores (mira directa con mouse disponible)
    uint16_t skins_available = 0;  // bit i: la skin i de k_skins está en la misión actual (0: sin misión)
    uint8_t local_players = 0;     // jugadores de la misión en curso (0: sin misión); los demás entran al recargarla
};
#pragma pack(pop)

template <typename T>
inline const T* as(const char* data, int size) {
    if (size < int(sizeof(T))) return nullptr;
    auto* message = reinterpret_cast<const T*>(data);
    return message->header.magic == k_magic ? message : nullptr;
}

inline const Header* header_of(const char* data, int size) {
    if (size < int(sizeof(Header))) return nullptr;
    auto* header = reinterpret_cast<const Header*>(data);
    return header->magic == k_magic ? header : nullptr;
}

}  // namespace proto
