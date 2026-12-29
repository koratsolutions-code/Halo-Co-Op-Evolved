#pragma once
#include "../common/protocol.h"

// Servidor UDP del host: recibe el input de los jugadores 2, 3 y 4 y lo manda al mod del juego como sus mandos.

struct PlayerInfo {
    bool connected = false;
    char nickname[proto::k_nickname_size] = {};
    char address[64] = {};
    unsigned ms_since_packet = 0;
    unsigned inputs_per_second = 0;
    uint32_t armor_color = 0;  // ArmorRgb
    int skin = 0;         // índice en k_skins (lo que eligió; si no está en la misión se ve como Master Chief)
    bool direct_aim = false;  // usa la mira directa con mouse
};

bool net_server_start();   // false si el puerto está ocupado (¿otro Co Op Evolved Host abierto?)
void net_server_stop();    // avisa a los clientes que el host se cerró
PlayerInfo net_server_player(int player);  // player 2..4
void net_server_kick(int player);

// Audio del juego: el mismo paquete para todos los jugadores conectados.
void net_server_send_audio(const uint8_t* packet, size_t size);

// Video: el DLL del juego manda los cuadrantes; el launcher le dice a quién y a cuántos FPS.
void net_server_set_fps(int fps);
int net_server_fps();
// false si el DLL del juego no reporta (juego cerrado o sin el DLL instalado).
bool net_server_video_status(proto::VideoStatus& status);

// Lo que el host elige para el juego. Nombres y colores de J2-J4 los manda cada cliente.
struct HostOptions {
    bool enabled = true;  // nombres sobre los jugadores
    int fov = 70;         // FOV horizontal del juego (grados), para los nombres
    char host_name[proto::k_nickname_size] = {};  // jugador 1
    uint32_t host_armor_color = 0;                // jugador 1, ArmorRgb
    int host_skin = 0;                            // jugador 1, índice en k_skins
    bool p1_fullscreen = false;                   // jugador 1 a pantalla completa al abrir el juego
    bool full_cinematics = true;                  // cinemáticas: pantalla entera para cada amigo
    bool hide_subtitles = false;                  // ocultar los subtítulos de MCC (los amigos los ven cortados)
    bool copy_subtitles = true;                   // copiar la línea de subtítulos en la parte de cada jugador
    bool p1_subtitles = true;                     // esa copia también en la parte del jugador 1 (con F6)
    bool friends_teleport = false;                // los amigos pueden usar "Ir junto a" (el host siempre puede)
    bool friendly_fire[4] = {true, true, true, true};  // jugadores 1..4: false si no puede herir a los otros
    int lang = 0;                                 // idioma del panel (para el menú F2 dentro del juego)
};
void net_server_set_host_options(const HostOptions& options);

// Lo último que el host cambió en su menú F2 dentro del juego (true una vez por cada cambio).
bool net_server_take_host_menu(proto::HostMenu& menu);
bool net_server_take_host_rules(proto::HostRules& rules);
bool net_server_take_friendly_fire(proto::FriendlyFire& fire);
