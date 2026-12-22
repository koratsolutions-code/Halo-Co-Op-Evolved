#include "coop_follow.h"
#include "extra_vehicles.h"
#include "halo1_load.h"
#include "halo1_players.h"
#include "local_players.h"
#include "log.h"

#include <windows.h>

#include <MinHook.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace {

// ================================================================================================================
// Por qué J3/J4 rompían el principio, el medio y el final de las misiones (leído del motor de MCC Steam 1.3528)
// ================================================================================================================
// Los guiones solo conocen a (player0) y (player1): son (unit (list_get (players) 0)) y (unit (list_get (players) 1)).
// La lista (players) la arma el motor en +0xC56F98: recorre los registros de jugador de menor a mayor y mete la unidad
// de cada uno AL PRINCIPIO de la lista (+0xBFC144). Queda al revés e incluye a J3/J4:
//   2 jugadores: player0 = J2 y player1 = J1 (así es también el juego sin modificar);
//   4 jugadores: player0 = J4 y player1 = J3, y J1/J2 no reciben nada de los guiones.
// El motor crea a J3/J4 apenas J1/J2 dejan libres los dos puntos de inicio del mapa (un cuadro después de que un guion
// los sube al Pelican o los mueve con object_teleport). Entonces el "subir" de un guion iba a J1/J2, pero el "bajar",
// los object_teleport y el "soltar" iban a J4/J3: J1/J2 no se bajaban del Pelican (c10, b40, a50), quedaban fuera del
// mapa después de las cinemáticas y no recibían las pistolas (a10).
// Arreglo: con 3 o más jugadores se da vuelta la lista recién armada (player0 = J1, player1 = J2) y lo que un guion le
// hace a J1 se le copia a J3, y lo de J2 a J4. Con 2 jugadores la lista no se toca. Los mapas de mods con 4 puntos de
// inicio ya traen a J3/J4 en sus guiones: ahí no se toca nada.
//
// Todo lo que mueve jugadores corre en el hilo del juego: en los desvíos (dentro del comando del guion) o en
// coop_follow_game_tick (antes de cada cuadro de la simulación). Los tiempos se cuentan en cuadros del juego (30 por
// segundo): con el juego en pausa no corre nada. El estado (congelado, sentado, fuera del mapa) se lee del juego en
// cada cuadro, así que volver a un checkpoint o saltar una cinemática no deja a nadie trabado.

constexpr uint32_t k_none = 0xFFFFFFFF;
constexpr uint32_t k_halo1_timestamp = 0x68A0E4CF;  // cabecera PE de halo1.dll de MCC 1.3528

// ---- Variables de halo1.dll ----
constexpr uintptr_t k_players_header_rva = 0x1C40480;  // -> tabla 'players' (nullptr sin misión)
constexpr uintptr_t k_objects_header_rva = 0x1C42248;  // -> tabla 'object'
constexpr uintptr_t k_object_pool_rva = 0x2D9CDF8;     // -> memoria de objetos: datos = esto + 0x34 + desplazamiento
constexpr uintptr_t k_player_count_rva = 0x1B7B910;    // int16: jugadores de la partida
constexpr uintptr_t k_current_map_rva = 0x2B23745;     // nombre del mapa ("levels\a10\a10")
constexpr uintptr_t k_scenario_rva = 0x1C55C78;        // -> escenario de la misión
constexpr uintptr_t k_tag_address_rva = 0x2EA3410, k_tag_memory_rva = 0x2D9CE10;  // puntero de tags -> memoria
constexpr uintptr_t k_game_time_rva = 0x2E9FD68;       // -> reloj: +0 iniciado, +0x0C cuadros
constexpr uintptr_t k_cinematic_rva = 0x2EA0208;       // -> cinemáticas: +0x0A en curso (cinematic_start / _stop)
constexpr uintptr_t k_lists_rva = 0x2A06DD8, k_list_references_rva = 0x2A06E50;  // listas de objetos de los guiones
constexpr uintptr_t k_tag_data_rva = 0x2B22F50;        // -> índice de tags: +0x0C cantidad, entradas de 0x20 en +0x28

// ---- Funciones que se desvían ----
// Las de "evaluar" son las que corre un guion por cada comando: leen los argumentos y llaman a la del motor. El motor
// también usa las suyas por su cuenta (la IA sube y baja de vehículos, cada jugador aparece con sus armas...): solo se
// copia a J3/J4 cuando las llama un guion (g_in_script).
//   (players)                        motor +0xC56F98 (sin argumentos; devuelve el handle de la lista)
//   object_teleport <obj> <punto>    evaluar +0xB196D0 -> motor +0xC57B9C (ecx objeto, dx punto, r8b = 1) y +0xBA83EC
//   object_set_facing <obj> <punto>  evaluar +0xB19730 -> motor +0xC57B9C con r8b = 0 (solo lo gira)
//   unit_suspended <unidad> <bool>   evaluar +0xB1B3FC -> motor +0xB064B0 (ecx unidad, dl congelada)
//   unit_enter_vehicle <u> <v> <a>   evaluar +0xB1ABF0 -> motor +0xB062C4 (ecx unidad, edx vehículo, r8 asiento)
//   unit_exit_vehicle <unidad>       evaluar +0xB1AD84 -> motor +0xB06EC8 (ecx unidad)
//   player_add_equipment <u> <perf>  evaluar +0xB1DB54 -> motor +0xAD0174 (ecx unidad, dx perfil, r8b reiniciar)
constexpr uintptr_t k_players_list_rva = 0xC56F98;
constexpr uintptr_t k_teleport_eval_rva = 0xB196D0, k_facing_eval_rva = 0xB19730, k_teleport_rva = 0xC57B9C;
constexpr uintptr_t k_suspend_eval_rva = 0xB1B3FC, k_suspend_rva = 0xB064B0;
constexpr uintptr_t k_enter_eval_rva = 0xB1ABF0, k_enter_rva = 0xB062C4;
constexpr uintptr_t k_exit_eval_rva = 0xB1AD84, k_exit_rva = 0xB06EC8;
constexpr uintptr_t k_equipment_eval_rva = 0xB1DB54, k_equipment_rva = 0xAD0174;
// Y cuatro del motor que fallan con 3 o 4 jugadores (ver cada desvío):
//   traer a un jugador al cambiar de BSP  +0xAD2784 (ecx jugador, edx unidad que cruzó, r8 posición)
//   volume_test_objects / _all            +0xC572B0 (cx volumen, edx lista, r8b = 1: todos) -> al
//   damage_object                         +0xC58310 (ecx efecto, edx objeto)
//   vehicle_load_magic                    +0xB067AC (ecx vehículo, rdx texto del asiento, r8d lista) -> ax subidos; solo la
//                                         llama el comando de los guiones (+0xB1AF48)
constexpr uintptr_t k_bring_rva = 0xAD2784, k_volume_list_rva = 0xC572B0, k_damage_rva = 0xC58310;
constexpr uintptr_t k_load_rva = 0xB067AC;
constexpr uint8_t k_bring_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C,
                                     0x24, 0x18, 0x56, 0x57, 0x41, 0x54, 0x41, 0x56};
constexpr uint8_t k_volume_list_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
                                           0xEC, 0x20, 0x41, 0x8A, 0xD8, 0x8B, 0xC2, 0x0F};
constexpr uint8_t k_damage_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x18, 0x57, 0x48, 0x81,
                                      0xEC, 0xA0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x05};
constexpr uint8_t k_load_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x20, 0x55, 0x56, 0x57,
                                    0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
constexpr uint8_t k_players_list_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74,
                                            0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0xE8};
constexpr uint8_t k_teleport_eval_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83,
                                             0xEC, 0x20, 0x48, 0x0F, 0xBF, 0xC1, 0x8B, 0xFA};
// Comienzo común de las otras funciones de evaluar desviadas.
constexpr uint8_t k_eval_bytes[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x0F,
                                    0xBF, 0xC1, 0x8B, 0xDA, 0x45, 0x8A, 0xC8, 0x48};
constexpr uint8_t k_teleport_bytes[] = {0x83, 0xF9, 0xFF, 0x0F, 0x84, 0x8A, 0x02, 0x00,
                                        0x00, 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18};
constexpr uint8_t k_suspend_bytes[] = {0x83, 0xF9, 0xFF, 0x0F, 0x84, 0xD2, 0x00, 0x00,
                                       0x00, 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89};
constexpr uint8_t k_enter_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
                                     0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57};
constexpr uint8_t k_exit_bytes[] = {0x48, 0x83, 0xEC, 0x28, 0x41, 0x83, 0xCB, 0xFF,
                                    0x41, 0x3B, 0xCB, 0x74, 0x60, 0x0F, 0xB7, 0xD1};
constexpr uint8_t k_equipment_bytes[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x48,
                                         0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48};

// ---- Funciones del motor que se llaman directamente (solo desde el hilo del juego, con la versión esperada de
// halo1.dll y sus primeros bytes comprobados) ----
// +0xAD2920 (ecx = jugador (salt << 16 | índice), edx = unidad de referencia o -1, r8 = posición, r9b = sacarlo del
//   juego si no hay lugar) -> al. Es lo que usan object_teleport y la reaparición junto a un compañero. Prueba la
//   posición y, si no cabe, 18 direcciones a 0,4 y 8 desvíos al azar. Medidas de Master Chief (tag
//   characters\cyborg\cyborg): radio 0,2, altura 0,7 de pie; 1 unidad son unos 3 m. La posición es el centro de la
//   esfera de abajo de la cápsula: los pies quedan 0,2 más abajo. Cada lugar necesita una zona válida del mapa, la
//   cápsula libre (paredes y otros objetos) y, con referencia, verla en línea recta. Con la referencia sentada busca
//   alrededor de su vehículo sin mirar el suelo: nunca junto a un vehículo en el aire. Al encontrar lugar escribe la
//   posición y vuelve a conectar la unidad al mapa; con referencia, además copia hacia dónde mira y reinicia la cámara.
//   Devuelve false (aunque ya lo movió) si el lugar está dentro de un volumen que cambia de BSP. No baja del asiento ni
//   enciende. Sin unidad se cae: siempre se comprueba antes. r9b = 1 nunca: sacarlo del juego no le suma una muerte y
//   lo devuelve al cuadro siguiente donde estaba.
// +0xB07E54 (ecx unidad, 0, 0, 1): la saca de su asiento en el acto, en el lugar del asiento (object_teleport la usa así).
// +0xB3591C (ecx objeto): lo enciende. Un objeto apagado no se actualiza: no camina, no se baja, no muere.
// +0xBA83EC (ecx objeto): olvida la interpolación del objeto movido (object_teleport la llama después de moverlo).
// +0xB359E8 object_set_position (ecx objeto, rdx posición, r8 adelante, r9 arriba): lo saca del mapa, lo mueve y lo
//   vuelve a conectar.
// +0xB721CC (cx volumen, edx objeto) -> al: si el centro del objeto está dentro de ese volumen del escenario.
constexpr uintptr_t k_place_rva = 0xAD2920, k_detach_rva = 0xB07E54, k_activate_rva = 0xB3591C;
constexpr uintptr_t k_interpolation_rva = 0xBA83EC, k_set_position_rva = 0xB359E8;
constexpr uintptr_t k_in_volume_rva = 0xB721CC;
constexpr uint8_t k_in_volume_bytes[] = {0x48, 0x83, 0xEC, 0x28, 0x32, 0xC0, 0x44, 0x0F,
                                         0xB7, 0xD1, 0x83, 0xFA, 0xFF, 0x74, 0x3D, 0x0F};
constexpr uint8_t k_place_bytes[] = {0x48, 0x8B, 0xC4, 0x44, 0x88, 0x48, 0x20, 0x4C,
                                     0x89, 0x40, 0x18, 0x89, 0x48, 0x08, 0x55, 0x53};
constexpr uint8_t k_detach_bytes[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x44,
                                      0x88, 0x48, 0x20, 0x88, 0x50, 0x10, 0x55, 0x56};
constexpr uint8_t k_activate_bytes[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x4C, 0x8B, 0x0D};
constexpr uint8_t k_interpolation_bytes[] = {0x83, 0xF9, 0xFF, 0x74, 0x1F, 0x80, 0x3D, 0x5A,
                                             0x8D, 0xF7, 0x01, 0x00, 0x74, 0x16, 0x48, 0x8B};
constexpr uint8_t k_set_position_bytes[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x48,
                                            0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48};
// unit_kill de los guiones (evaluar +0xB1A828) hace `or word [objeto+0xC2], 0x20` y el juego lo mata en su próxima
// actualización. object_cannot_take_damage (+0xB9FA98) pone 0x0800 en esa palabra: la invulnerabilidad de los guiones.
// Antes de escribirla se comprueba que el juego siga teniendo esas instrucciones.
constexpr uintptr_t k_kill_check_rva = 0xB1A867, k_invulnerable_check_rva = 0xB9FAF7;
constexpr uint8_t k_kill_check_bytes[] = {0x66, 0x83, 0x88, 0xC2, 0x00, 0x00, 0x00, 0x20};
constexpr uint8_t k_invulnerable_check_bytes[] = {0xB8, 0x00, 0x08, 0x00, 0x00, 0x66, 0x41, 0x09, 0x00};

using EvalFn = void(__fastcall*)(int16_t, int, uint8_t);
using PlayersListFn = uint32_t(__fastcall*)();
using TeleportFn = void(__fastcall*)(uint32_t, uint16_t, uint8_t);
using SuspendFn = void(__fastcall*)(uint32_t, uint8_t);
using EnterFn = void(__fastcall*)(uint32_t, uint32_t, const char*);
using ExitFn = void(__fastcall*)(uint32_t);
using EquipmentFn = void(__fastcall*)(uint32_t, uint16_t, uint8_t);
using PlaceFn = uint8_t(__fastcall*)(uint32_t, uint32_t, const float*, uint8_t);
using DetachFn = void(__fastcall*)(uint32_t, uint8_t, uint8_t, uint8_t);
using ObjectFn = void(__fastcall*)(uint32_t);
using BringFn = void(__fastcall*)(uint32_t, uint32_t, const float*);
using VolumeListFn = uint8_t(__fastcall*)(uint16_t, uint32_t, uint8_t);
using DamageFn = void(__fastcall*)(uint32_t, uint32_t);
using LoadFn = uint16_t(__fastcall*)(uint32_t, const char*, uint32_t);
using InVolumeFn = uint8_t(__fastcall*)(uint16_t, uint32_t);
using SetPositionFn = void(__fastcall*)(uint32_t, const float*, const float*, const float*);

// ---- Datos de los objetos (desplazamientos dentro de sus datos) ----
constexpr size_t k_flags_offset = 0x10;         // u32: 0x200000 = fuera del mapa (+0xB368B0 al conectarlo)
constexpr size_t k_position_offset = 0x18;      // pies; relativa al vehículo si va sentado
constexpr size_t k_velocity_offset = 0x24;
constexpr size_t k_forward_offset = 0x30, k_up_offset = 0x3C, k_spin_offset = 0x48;  // orientación y giro
constexpr size_t k_cluster_offset = 0x58;       // int16: zona del mapa (-1 sentado; fuera del mapa no se actualiza)
constexpr size_t k_center_offset = 0x5C;        // centro del cuerpo, siempre en coordenadas del mundo
constexpr size_t k_damage_flags_offset = 0xC2;  // u16: 4 muerto, 0x20 matar, 0x0800 invulnerable por un guion
constexpr size_t k_parent_offset = 0xD8;        // vehículo que lo lleva (k_none: ninguno)
constexpr size_t k_unit_flags_offset = 0x1D4;   // u32: 0x100000 = congelado (unit_suspended)
constexpr size_t k_unit_state_offset = 0x283;   // u8: estado de la animación (0x1B = bajándose)
constexpr size_t k_seat_index_offset = 0x2D0;   // int16: asiento en su vehículo
constexpr size_t k_biped_flags_offset = 0x4D8;  // biped, bit 0: en el aire
constexpr size_t k_vehicle_airborne_offset = 0x4DC;  // vehículo, byte: distinto de 0 en el aire
constexpr size_t k_unit_block = 0x2E0;          // lo que se lee de una vez de cada unidad
constexpr uint32_t k_outside_map_flag = 0x200000, k_suspended_flag = 0x100000;
constexpr uint16_t k_dead_flag = 4, k_kill_flag = 0x20, k_invulnerable_flag = 0x0800;
constexpr uint8_t k_state_exiting = 0x1B, k_type_biped = 0, k_type_vehicle = 1;
// Registro de jugador (tabla 'players', 0xC20 bytes; el registro N es el jugador local N): +0 salt, +0x64 unidad,
// +0x6FE muertes (int16). El motor crea la unidad de un jugador sin unidad y sin muertes en un punto de inicio libre.
constexpr size_t k_player_size = 0xC20, k_player_unit_offset = 0x64, k_player_deaths_offset = 0x6FE;
// Escenario: puntos de inicio de los jugadores (+0x354 cantidad, +0x358 puntero de tags; 0x34 bytes, posición en +0).
constexpr size_t k_starts_count_offset = 0x354, k_starts_offset = 0x358, k_start_size = 0x34;

// Escenario: volúmenes (+0x360 cantidad, +0x364 puntero de tags; 0x60 bytes, nombre en +4).
constexpr size_t k_volumes_count_offset = 0x360, k_volumes_offset = 0x364, k_volume_size = 0x60;

constexpr float k_lift = 0.35f;  // pies -> posición para +0xAD2920: radio 0,2 y 0,15 de margen (cae 0,15)
constexpr float k_near = 3.0f;   // "junto a su compañero": a menos de 3 unidades (unos 9 m)

// Tiempos, en cuadros del juego (30 por segundo).
constexpr int32_t k_request_expiry = 900;    // un pedido del menú F2 vence a los 30 s
constexpr int32_t k_request_spacing = 15;    // como mucho un pedido cada medio segundo por jugador
constexpr int32_t k_kill_watch = 90;         // se insiste con la marca de muerte durante 3 s
constexpr int32_t k_outside_wait = 90;       // 3 s a pie fuera del mapa antes de volverlo a meter
constexpr int32_t k_forgotten_wait = 150;    // 5 s congelado fuera de una cinemática sin motivo: se lo suelta
constexpr int32_t k_absent_wait = 150;       // 5 s sin conexión: los guiones dejan de esperar a ese jugador
constexpr int32_t k_convoy_expiry = 1350;    // 45 s para devolverle el vehículo a quien lo perdió al cambiar de zona

// ---- Estado ----
EvalFn g_original_teleport_eval = nullptr, g_original_facing_eval = nullptr, g_original_suspend_eval = nullptr;
EvalFn g_original_enter_eval = nullptr, g_original_exit_eval = nullptr, g_original_equipment_eval = nullptr;
PlayersListFn g_original_players_list = nullptr;
TeleportFn g_original_teleport = nullptr;
SuspendFn g_original_suspend = nullptr;
EnterFn g_original_enter = nullptr;
ExitFn g_original_exit = nullptr;
EquipmentFn g_original_equipment = nullptr;
BringFn g_original_bring = nullptr;
VolumeListFn g_original_volume_list = nullptr;
DamageFn g_original_damage = nullptr;
LoadFn g_original_load = nullptr;
std::atomic<uintptr_t> g_halo1{0};
std::atomic<bool> g_hooks_ready{false};  // todos los desvíos puestos en el halo1.dll cargado
thread_local bool g_in_script = false;   // dentro de un comando de guion desviado
int32_t g_now = 0;                       // hilo del juego: cuadro actual de la misión
uint32_t g_mission = 0;                  // hilo del juego: número de misión (cambia al empezar otra o reiniciarla)

bool safe_read(uintptr_t address, void* out, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &read) && read == size;
}

bool safe_write(uintptr_t address, const void* data, size_t size) {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &written) &&
           written == size;
}

template <typename T>
T read_or(uintptr_t address, T fallback) {
    T value = fallback;
    if (!safe_read(address, &value, sizeof(T))) return fallback;
    return value;
}

float flat_distance(const float a[3], const float b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]));
}

float distance(const float a[3], const float b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

const float* lift(const float feet[3], float out[3]) {
    out[0] = feet[0];
    out[1] = feet[1];
    out[2] = feet[2] + k_lift;
    return out;
}

bool expected_halo1() {
    static std::atomic<uintptr_t> checked{0};
    static std::atomic<bool> valid{false};
    uintptr_t halo1 = g_halo1;
    if (!halo1) return false;
    if (halo1 != checked) {
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        bool ok = safe_read(halo1, &dos, sizeof(dos)) && safe_read(halo1 + dos.e_lfanew, &nt, sizeof(nt)) &&
                  nt.FileHeader.TimeDateStamp == k_halo1_timestamp;
        valid = ok;
        checked = halo1;
        if (!ok) log_write("J3/J4: esta versión de halo1.dll no es la esperada: no se mueve a nadie");
    }
    return valid;
}

bool same_bytes(uintptr_t rva, const uint8_t* bytes, size_t size) {
    uint8_t current[16];
    uintptr_t halo1 = g_halo1;
    return halo1 && size <= sizeof(current) && safe_read(halo1 + rva, current, size) && memcmp(current, bytes, size) == 0;
}

template <size_t N>
bool callable(uintptr_t rva, const uint8_t (&bytes)[N]) {
    return expected_halo1() && same_bytes(rva, bytes, N);
}

// ================================================================================================================
// Lectura de las tablas del motor (sus propios punteros: válidos desde el primer cuadro de la misión)
// ================================================================================================================
struct Engine {
    uintptr_t halo1 = 0, player_data = 0, object_entries = 0, object_pool = 0;
    int player_max = 0, object_max = 0;
};

bool engine_read(uintptr_t halo1, Engine* out) {
    uintptr_t players = read_or<uintptr_t>(halo1 + k_players_header_rva, 0);
    uintptr_t objects = read_or<uintptr_t>(halo1 + k_objects_header_rva, 0);
    uintptr_t pool = read_or<uintptr_t>(halo1 + k_object_pool_rva, 0);
    if (!players || !objects || !pool || read_or<int16_t>(players + 0x22, 0) != int16_t(k_player_size) ||
        read_or<int16_t>(objects + 0x22, 0) != 12)
        return false;
    Engine e;
    e.halo1 = halo1;
    e.player_max = read_or<int16_t>(players + 0x20, 0);
    e.object_max = read_or<int16_t>(objects + 0x20, 0);
    e.player_data = players + read_or<int32_t>(players + 0x34, 0);
    e.object_entries = objects + read_or<int32_t>(objects + 0x34, 0);
    e.object_pool = pool + 0x34;
    if (e.player_max <= 0 || e.object_max <= 0) return false;
    *out = e;
    return true;
}

uintptr_t player_record(const Engine& e, int player) {
    return player >= 0 && player < 4 && player < e.player_max ? e.player_data + size_t(player) * k_player_size : 0;
}

uint16_t player_salt(const Engine& e, int player) {
    uintptr_t record = player_record(e, player);
    return record ? read_or<uint16_t>(record, 0) : 0;
}

uint32_t player_unit(const Engine& e, int player) {
    uintptr_t record = player_record(e, player);
    if (!record || !read_or<uint16_t>(record, 0)) return k_none;
    return read_or<uint32_t>(record + k_player_unit_offset, k_none);
}

int player_deaths(const Engine& e, int player) {
    uintptr_t record = player_record(e, player);
    return record ? read_or<int16_t>(record + k_player_deaths_offset, 0) : 0;
}

uintptr_t object_entry(const Engine& e, uint32_t handle) {
    if (handle == k_none || (handle >> 16) == 0 || int(handle & 0xFFFF) >= e.object_max) return 0;
    uintptr_t entry = e.object_entries + size_t(handle & 0xFFFF) * 12;
    return read_or<uint16_t>(entry, 0) == (handle >> 16) ? entry : 0;
}

uintptr_t object_data(const Engine& e, uint32_t handle) {
    uintptr_t entry = object_entry(e, handle);
    int32_t offset = entry ? read_or<int32_t>(entry + 8, -1) : -1;
    return offset < 0 ? 0 : e.object_pool + uint32_t(offset);
}

bool vehicle_airborne(const Engine& e, uint32_t vehicle) {
    uintptr_t entry = object_entry(e, vehicle);
    uintptr_t data = object_data(e, vehicle);
    return entry && data && read_or<uint8_t>(entry + 3, 0xFF) == k_type_vehicle &&
           read_or<uint8_t>(data + k_vehicle_airborne_offset, 0) != 0;
}

// Lo que se necesita de una unidad, leído de una vez.
struct Unit {
    uint32_t handle = k_none;
    uintptr_t data = 0;
    uint32_t parent = k_none;
    uint32_t flags = 0, unit_flags = 0;
    uint16_t damage = 0;
    int16_t cluster = -1;
    uint8_t marks = 0, type = 0xFF, state = 0;
    bool airborne = false;  // a pie: saltando o cayendo; sentado: su vehículo está en el aire
    float feet[3] = {}, center[3] = {};

    bool on_foot() const { return parent == k_none; }
    bool suspended() const { return (unit_flags & k_suspended_flag) != 0; }
    bool dead() const { return (damage & k_dead_flag) != 0; }
    bool active() const { return (marks & 1) != 0; }
    // Fuera del mapa: +0xB368B0 marca 0x200000 y no actualiza la zona; lo que nunca estuvo en una zona tiene -1.
    bool outside() const { return on_foot() && ((flags & k_outside_map_flag) != 0 || cluster == -1); }
};

bool read_unit(const Engine& e, uint32_t handle, Unit* out) {
    uintptr_t entry = object_entry(e, handle);
    uint8_t raw[12];
    if (!entry || !safe_read(entry, raw, sizeof(raw))) return false;
    int32_t offset;
    memcpy(&offset, raw + 8, sizeof(offset));
    if (offset < 0) return false;
    Unit u;
    u.handle = handle;
    u.marks = raw[2];
    u.type = raw[3];
    u.data = e.object_pool + uint32_t(offset);
    uint8_t block[k_unit_block];
    if (!safe_read(u.data, block, sizeof(block))) return false;
    memcpy(&u.flags, block + k_flags_offset, sizeof(u.flags));
    memcpy(u.feet, block + k_position_offset, sizeof(u.feet));
    memcpy(&u.cluster, block + k_cluster_offset, sizeof(u.cluster));
    memcpy(u.center, block + k_center_offset, sizeof(u.center));
    memcpy(&u.damage, block + k_damage_flags_offset, sizeof(u.damage));
    memcpy(&u.parent, block + k_parent_offset, sizeof(u.parent));
    memcpy(&u.unit_flags, block + k_unit_flags_offset, sizeof(u.unit_flags));
    u.state = block[k_unit_state_offset];
    if (!std::isfinite(u.feet[0]) || !std::isfinite(u.feet[1]) || !std::isfinite(u.feet[2]) ||
        !std::isfinite(u.center[0]) || !std::isfinite(u.center[1]) || !std::isfinite(u.center[2]))
        return false;
    if (u.on_foot())
        u.airborne = u.type == k_type_biped && (read_or<uint8_t>(u.data + k_biped_flags_offset, 0) & 1) != 0;
    else
        u.airborne = vehicle_airborne(e, u.parent);
    *out = u;
    return true;
}

// ---- Escenario ----
uintptr_t scenario_of(uintptr_t halo1) {
    return read_or<uintptr_t>(halo1 + k_scenario_rva, 0);
}

int scenario_start_count(uintptr_t halo1) {
    uintptr_t scenario = scenario_of(halo1);
    return scenario ? read_or<int32_t>(scenario + k_starts_count_offset, -1) : -1;
}

// Posiciones (pies) de los puntos de inicio; devuelve cuántas.
int scenario_starts(uintptr_t halo1, float out[][3], int max) {
    uintptr_t scenario = scenario_of(halo1);
    int32_t count = scenario ? read_or<int32_t>(scenario + k_starts_count_offset, 0) : 0;
    int32_t pointer = scenario ? read_or<int32_t>(scenario + k_starts_offset, 0) : 0;
    if (count <= 0 || !pointer) return 0;
    uintptr_t base = uintptr_t(intptr_t(pointer)) - read_or<uintptr_t>(halo1 + k_tag_address_rva, 0) +
                     read_or<uintptr_t>(halo1 + k_tag_memory_rva, 0);
    int n = 0;
    for (int i = 0; i < count && n < max; ++i)
        if (safe_read(base + size_t(i) * k_start_size, out[n], sizeof(out[n])) && std::isfinite(out[n][0])) ++n;
    return n;
}

// Índice del volumen con ese nombre en la misión cargada (-1 si no está).
int volume_index(uintptr_t halo1, const char* wanted) {
    uintptr_t scenario = scenario_of(halo1);
    int32_t count = scenario ? read_or<int32_t>(scenario + k_volumes_count_offset, 0) : 0;
    int32_t pointer = scenario ? read_or<int32_t>(scenario + k_volumes_offset, 0) : 0;
    if (count <= 0 || count > 1024 || !pointer) return -1;
    uintptr_t base = uintptr_t(intptr_t(pointer)) - read_or<uintptr_t>(halo1 + k_tag_address_rva, 0) +
                     read_or<uintptr_t>(halo1 + k_tag_memory_rva, 0);
    for (int32_t i = 0; i < count; ++i) {
        char name[33] = {};
        if (safe_read(base + size_t(i) * k_volume_size + 4, name, 32) && strcmp(name, wanted) == 0) return i;
    }
    return -1;
}

bool on_start(uintptr_t halo1, const float feet[3]) {
    float starts[16][3];
    int n = scenario_starts(halo1, starts, 16);
    for (int i = 0; i < n; ++i)
        if (flat_distance(starts[i], feet) < 0.25f && std::fabs(starts[i][2] - feet[2]) < 1.0f) return true;
    return false;
}

bool cinematic_in_progress(uintptr_t halo1) {
    uintptr_t cinematic = read_or<uintptr_t>(halo1 + k_cinematic_rva, 0);
    return cinematic && read_or<uint8_t>(cinematic + 0x0A, 0) != 0;
}

// ---- Quién es quién ----
struct Context {
    Engine e;
    int players = 0;         // jugadores de la partida (1..4)
    bool four_starts = false;  // el mapa ya trae puntos de inicio para J3/J4
    bool followers = false;  // 3 o más jugadores en un mapa original: J3 sigue a J1 y J4 a J2
    uint32_t units[4] = {k_none, k_none, k_none, k_none};  // unidad de cada jugador
    int roster[4] = {-1, -1, -1, -1};  // jugadores con unidad, de J1 a J4: lo que ven los guiones como (players)
    int roster_count = 0;
};

bool context_read(Context* c) {
    uintptr_t halo1 = g_halo1;
    if (!halo1 || !engine_read(halo1, &c->e)) return false;
    int16_t players = read_or<int16_t>(halo1 + k_player_count_rva, 0);
    c->players = players < 0 ? 0 : players > 4 ? 4 : players;
    c->four_starts = scenario_start_count(halo1) >= 4;
    c->followers = c->players >= 3 && !c->four_starts && g_hooks_ready;
    c->roster_count = 0;
    for (int p = 0; p < 4; ++p) {
        c->units[p] = p < c->players ? player_unit(c->e, p) : k_none;
        if (c->units[p] != k_none) c->roster[c->roster_count++] = p;
    }
    return true;
}

int player_of_unit(const Context& c, uint32_t unit) {
    for (int p = 0; unit != k_none && p < 4; ++p)
        if (c.units[p] == unit) return p;
    return -1;
}

int roster_index(const Context& c, int player) {
    for (int k = 0; k < c.roster_count; ++k)
        if (c.roster[k] == player) return k;
    return -1;
}

// El seguidor de una unidad que manejan los guiones: (players) 0 -> 2 y 1 -> 3. -1 si no tiene.
int follower_of(const Context& c, uint32_t unit) {
    if (!c.followers || unit == k_none) return -1;
    for (int k = 0; k < 2 && k + 2 < c.roster_count; ++k)
        if (c.units[c.roster[k]] == unit) return c.roster[k + 2];
    return -1;
}

// A quién espera un jugador congelado: el que los guiones ven dos lugares antes (J3 a J1, J4 a J2) o, si es el segundo
// de la lista (por ejemplo, J3 cuando J2 está muerto), el primero.
int reference_of(const Context& c, int player) {
    int k = roster_index(c, player);
    return k >= 2 ? c.roster[k - 2] : k == 1 ? c.roster[0] : -1;
}

// ================================================================================================================
// Mover jugadores
// ================================================================================================================
void set_suspended(const Unit& u, bool suspended) {
    if (g_original_suspend && u.handle != k_none && u.suspended() != suspended)
        g_original_suspend(u.handle, suspended ? 1 : 0);
}

void activate(const Engine& e, uint32_t object) {
    if (object_entry(e, object) && callable(k_activate_rva, k_activate_bytes))
        reinterpret_cast<ObjectFn>(e.halo1 + k_activate_rva)(object);
}

void forget_interpolation(const Engine& e, uint32_t object) {
    if (object_entry(e, object) && callable(k_interpolation_rva, k_interpolation_bytes))
        reinterpret_cast<ObjectFn>(e.halo1 + k_interpolation_rva)(object);
}

bool set_position(const Engine& e, uint32_t object, const float position[3]) {
    if (!object_entry(e, object) || !callable(k_set_position_rva, k_set_position_bytes)) return false;
    static const float k_still[3] = {};
    uintptr_t data = object_data(e, object);
    if (data) safe_write(data + k_velocity_offset, k_still, sizeof(k_still));
    reinterpret_cast<SetPositionFn>(e.halo1 + k_set_position_rva)(object, position, nullptr, nullptr);
    forget_interpolation(e, object);
    return true;
}

// true si quedó a pie.
bool detach(const Engine& e, uint32_t unit) {
    Unit u;
    if (!read_unit(e, unit, &u)) return false;
    if (u.on_foot()) return true;
    if (!callable(k_detach_rva, k_detach_bytes)) return false;
    reinterpret_cast<DetachFn>(e.halo1 + k_detach_rva)(unit, 0, 0, 1);
    return read_unit(e, unit, &u) && u.on_foot();
}

// Pone al jugador con +0xAD2920 (ver arriba) cerca de 'position', que ya es la posición que espera esa función: unos
// pies + k_lift, o el centro del cuerpo de la referencia (así lo hace el juego al reaparecer junto a un compañero).
// source: unidad junto a la que se lo pone (k_none: ninguna). Lo baja antes de su asiento. Si el lugar estaba dentro
// de un volumen que cambia de BSP, lo devuelve a donde estaba: ahí cambiaría el BSP de todos. true si quedó dentro
// del mapa (y encendido).
bool place(const Engine& e, int player, uint32_t source, const float position[3]) {
    uint16_t salt = player_salt(e, player);
    uint32_t unit = player_unit(e, player);
    Unit before, after;
    if (!salt || unit == k_none || unit == source || !callable(k_place_rva, k_place_bytes)) return false;
    if (!read_unit(e, unit, &before) || (!before.on_foot() && !detach(e, unit)) || !read_unit(e, unit, &before))
        return false;
    static const float k_still[3] = {};
    safe_write(before.data + k_velocity_offset, k_still, sizeof(k_still));
    const float target[3] = {position[0], position[1], position[2]};
    uint32_t player_handle = (uint32_t(salt) << 16) | uint32_t(player);
    bool placed = reinterpret_cast<PlaceFn>(e.halo1 + k_place_rva)(player_handle, source, target, 0) != 0;
    if (!read_unit(e, unit, &after)) return false;
    if (!placed) {
        if (distance(after.feet, before.feet) > 0.01f) set_position(e, unit, before.feet);
        return false;
    }
    activate(e, unit);
    forget_interpolation(e, unit);
    return read_unit(e, unit, &after) && !after.outside();
}

bool in_volume(const Engine& e, int volume, uint32_t object) {
    return volume >= 0 && object_entry(e, object) && callable(k_in_volume_rva, k_in_volume_bytes) &&
           reinterpret_cast<InVolumeFn>(e.halo1 + k_in_volume_rva)(uint16_t(volume), object) != 0;
}

// ---- Asientos ----
// Asientos para el compañero en el Pelican, en orden de preferencia. En los mapas originales Master Chief solo tiene
// animaciones para los asientos de pasajero delanteros (P-riderLF y P-riderRF) y el juego no deja subir a un asiento
// sin animación: add_middle_seats le agrega los del medio (LM y RM) con las de los delanteros.
struct SeatPair {
    const char* leader;
    const char* followers[3];
};
// El motor compara los nombres de asiento sin distinguir mayúsculas (los guiones usan "p-riderlf" y los mapas "P-riderLF").
constexpr SeatPair k_seat_pairs[] = {
    {"p-riderlf", {"p-riderlm", "p-riderrm", "p-riderrf"}},
    {"p-riderrf", {"p-riderrm", "p-riderlm", "p-riderlf"}},
};
constexpr uint32_t k_tag_base = 0x50000000;
constexpr size_t k_tag_entry_size = 0x20;
// Definición de un vehículo (tag): +0x2E4 cantidad de asientos, +0x2E8 puntero de tags; 0x11C bytes, nombre en +4.
constexpr size_t k_seat_count_offset = 0x2E4, k_seats_offset = 0x2E8, k_seat_size = 0x11C, k_seat_name_offset = 4;

const SeatPair* seat_pair(const char* leader_seat) {
    for (const SeatPair& pair : k_seat_pairs)
        if (_stricmp(leader_seat, pair.leader) == 0) return &pair;
    return nullptr;
}

uintptr_t tag_data(uintptr_t halo1) {
    return read_or<uintptr_t>(halo1 + k_tag_data_rva, 0);
}

// Definición de un tag por su handle (0 si no se encuentra).
uintptr_t tag_definition(uintptr_t halo1, uint32_t tag) {
    uintptr_t data = tag_data(halo1);
    uint32_t count = data ? read_or<uint32_t>(data + 0x0C, 0) : 0;
    if (!data || tag == k_none || (tag & 0xFFFF) >= count) return 0;
    uint32_t pointer = read_or<uint32_t>(data + 0x28 + (tag & 0xFFFF) * k_tag_entry_size + 0x14, 0);
    return pointer >= k_tag_base ? data + (pointer - k_tag_base) : 0;
}

// Asientos del vehículo: puntero a la tabla y cantidad (0 si no se pudo leer).
int vehicle_seats(const Engine& e, uint32_t vehicle, uintptr_t* seats) {
    uintptr_t data = object_data(e, vehicle);
    uintptr_t definition = data ? tag_definition(e.halo1, read_or<uint32_t>(data, k_none)) : 0;
    int32_t count = definition ? read_or<int32_t>(definition + k_seat_count_offset, 0) : 0;
    uint32_t pointer = definition ? read_or<uint32_t>(definition + k_seats_offset, 0) : 0;
    if (count <= 0 || count > 64 || pointer < k_tag_base) return 0;
    *seats = tag_data(e.halo1) + (pointer - k_tag_base);
    return count;
}

// Tipo de vehículo, de su definición (+0x2F4): 0 tanque, 1 Warthog, 3 naves, 4 Ghost, 5 Banshee, 6 torretas y cápsulas.
int16_t vehicle_type(const Engine& e, uint32_t vehicle) {
    uintptr_t data = object_data(e, vehicle);
    uintptr_t definition = data ? tag_definition(e.halo1, read_or<uint32_t>(data, k_none)) : 0;
    return definition ? read_or<int16_t>(definition + 0x2F4, -1) : int16_t(-1);
}

bool drivable(int16_t type) {  // los que manejan los jugadores
    return type == 0 || type == 1 || type == 4 || type == 5;
}

bool seat_name_at(uintptr_t seats, int index, char name[32]) {
    memset(name, 0, 32);
    return safe_read(seats + size_t(index) * k_seat_size + k_seat_name_offset, name, 31) && name[0];
}

// Nombre del asiento que ocupa la unidad ("" y false si va a pie).
bool seat_name(const Engine& e, const Unit& u, char name[32]) {
    name[0] = 0;
    if (u.on_foot()) return false;
    int16_t index = read_or<int16_t>(u.data + k_seat_index_offset, -1);
    uintptr_t seats = 0;
    int count = vehicle_seats(e, u.parent, &seats);
    return index >= 0 && index < count && seat_name_at(seats, index, name);
}

// true si va en ese vehículo, en un asiento cuyo nombre contiene el texto (así elige asiento vehicle_load_magic).
bool seated_in(const Engine& e, uint32_t unit, uint32_t vehicle, const char* text) {
    Unit u;
    char name[32], wanted[32];
    if (!read_unit(e, unit, &u) || u.parent != vehicle || !seat_name(e, u, name) || strcpy_s(wanted, text) != 0)
        return false;
    _strlwr_s(name);
    _strlwr_s(wanted);
    return strstr(name, wanted) != nullptr;
}

// Lo sube al asiento con ese nombre (el juego no lo sube si está ocupado o no tiene animación: se mira si quedó).
bool enter_seat(const Engine& e, uint32_t unit, uint32_t vehicle, const char* seat) {
    if (!g_original_enter) return false;
    g_original_enter(unit, vehicle, seat);
    Unit u;
    return read_unit(e, unit, &u) && u.parent == vehicle;
}

// Al lado del asiento de su compañero: en el Pelican los conocidos (primero los del medio; el delantero de enfrente solo
// con front); si no, el mismo nombre.
bool seat_beside(const Engine& e, uint32_t unit, uint32_t vehicle, const char* leader_seat, bool front,
                 const char** used) {
    const SeatPair* pair = seat_pair(leader_seat);
    const char* const* seats = pair ? pair->followers : &leader_seat;
    int count = !pair ? 1 : front ? 3 : 2;
    for (int i = 0; i < count; ++i) {
        if (enter_seat(e, unit, vehicle, seats[i])) {
            *used = seats[i];
            return true;
        }
    }
    return false;
}

// Cualquier asiento libre del vehículo: primero pasajeros y artillero, después los del medio del Pelican (los guiones
// cuentan a los de adelante: el final de b30 espera a que los dos estén ocupados) y al final el de manejar. Nunca el
// del piloto del Pelican: Master Chief no tiene animación para bajarse de ahí y ningún guion lo baja.
bool seat_anywhere(const Engine& e, uint32_t unit, uint32_t vehicle, char used[32]) {
    uintptr_t seats = 0;
    int count = vehicle_seats(e, vehicle, &seats);
    for (int pass = 0; pass < 3; ++pass) {
        for (int i = 0; i < count && i < 16; ++i) {
            char name[32];
            if (!seat_name_at(seats, i, name) || _stricmp(name, "P-driver") == 0) continue;
            bool middle = _stricmp(name, "P-riderLM") == 0 || _stricmp(name, "P-riderRM") == 0;
            if ((middle ? 1 : strstr(name, "driver") ? 2 : 0) != pass) continue;
            if (enter_seat(e, unit, vehicle, name)) {
                memcpy(used, name, sizeof(name));
                return true;
            }
        }
    }
    return false;
}

// ---- Asientos del medio del Pelican ----
// La lista de animaciones de Master Chief (tag antr characters\cyborg\cyborg) tiene una entrada por asiento ("units":
// en +0x0C cantidad y en +0x10 puntero de tags; entradas de 0x64 bytes con el nombre en +0). En los mapas originales
// solo hay P-riderLF y P-riderRF para el Pelican: se agregan P-riderLM y P-riderRM, copias de esas dos (las mismas
// animaciones, el asiento las ubica en su lugar). La lista nueva va en memoria propia al alcance de los punteros de
// tags de 32 bits (dirección = datos de tags + (puntero - 0x50000000)). Cada misión trae sus tags de nuevo.
constexpr uint32_t k_antr = 0x616E7472;
constexpr size_t k_units_offset = 0x0C, k_unit_size = 0x64, k_max_units = 64;
constexpr char k_chief_animations[] = "characters\\cyborg\\cyborg";

struct MiddleSeats {
    uint32_t mission = 0;
    uintptr_t data = 0, definition = 0;
    int32_t searched_at = -1000;
    bool gave_up = false;  // no hubo memoria: no se vuelve a intentar en esta misión
} g_middle;  // hilo del juego
uintptr_t g_units_buffer = 0, g_units_buffer_data = 0;  // memoria para la lista nueva y los datos de tags que sirve

// El motor lee los punteros de tags como enteros de 32 bits CON signo y los pasa a memoria con
// datos + (puntero - 0x50000000): la lista nueva tiene que tener un puntero entre 1 y 0x7FFFFFFF, es decir, quedar a
// menos de 768 MB después de los datos de tags o de 1,25 GB antes. Más lejos, el juego leía 4 GB más abajo.
uintptr_t units_buffer(uintptr_t data) {
    if (g_units_buffer && g_units_buffer_data == data) return g_units_buffer;
    auto reserve = [data](uintptr_t address) {
        void* block = VirtualAlloc(reinterpret_cast<void*>(address), 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!block) return false;
        g_units_buffer = reinterpret_cast<uintptr_t>(block);
        g_units_buffer_data = data;
        return true;
    };
    for (uintptr_t offset = 0x08000000; offset + 0x10000 <= 0x30000000; offset += 0x100000)
        if (reserve(data + offset)) return g_units_buffer;
    for (uintptr_t offset = 0x08000000; offset < 0x4FF00000 && offset < data; offset += 0x100000)
        if (reserve(data - offset)) return g_units_buffer;
    return 0;
}

// Definición del tag de esa clase y ese nombre (0 si la misión no lo tiene) y, si se pide, su handle.
uintptr_t find_tag_named(uintptr_t data, uint32_t type, const char* wanted, uint32_t* handle) {
    char name[64] = {};
    const size_t length = strlen(wanted) + 1;
    if (!data || length > sizeof(name)) return 0;
    uint32_t count = read_or<uint32_t>(data + 0x0C, 0);
    if (!count || count > 0x8000) return 0;
    static uint32_t entries[256][8];  // hilo del juego
    for (uint32_t first = 0; first < count; first += 256) {
        uint32_t n = count - first < 256 ? count - first : 256;
        if (!safe_read(data + 0x28 + size_t(first) * k_tag_entry_size, entries, size_t(n) * k_tag_entry_size)) return 0;
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t* entry = entries[i];  // +0 clase, +0x0C handle, +0x10 nombre, +0x14 definición
            if (entry[0] != type || entry[4] < k_tag_base || entry[5] < k_tag_base) continue;
            if (!safe_read(data + (entry[4] - k_tag_base), name, length) || memcmp(name, wanted, length) != 0) continue;
            if (handle) *handle = entry[3];
            return data + (entry[5] - k_tag_base);
        }
    }
    return 0;
}

// true si Master Chief ya puede sentarse en los asientos del medio del Pelican, si este mapa no los necesita o si no
// hay memoria para agregarlos (sin ellos, J3/J4 viajan escondidos). false: todavía no se sabe, probar más tarde.
bool add_middle_seats(uintptr_t halo1) {
    uintptr_t data = tag_data(halo1);
    if (!data) return false;
    MiddleSeats& m = g_middle;
    if (m.mission != g_mission || m.data != data) m = MiddleSeats{g_mission, data};
    if (m.gave_up) return true;
    if (!m.definition) {
        if (g_now - m.searched_at < 30) return false;  // los tags pueden no estar todavía: se busca cada 1 s
        m.searched_at = g_now;
        m.definition = find_tag_named(data, k_antr, k_chief_animations, nullptr);
        if (!m.definition) return false;
    }
    int32_t count = 0, pointer = 0;  // con signo, como lo lee el motor (ver units_buffer)
    if (!safe_read(m.definition + k_units_offset, &count, sizeof(count)) ||
        !safe_read(m.definition + k_units_offset + 4, &pointer, sizeof(pointer)) || count <= 0 ||
        count + 2 > int32_t(k_max_units) || pointer <= 0)
        return false;
    static uint8_t units[k_max_units * k_unit_size];  // hilo del juego
    uintptr_t list = uintptr_t(intptr_t(data) + intptr_t(pointer) - intptr_t(k_tag_base));
    if (!safe_read(list, units, size_t(count) * k_unit_size)) return false;
    int left = -1, right = -1;
    for (int i = 0; i < count; ++i) {
        char label[33] = {};
        memcpy(label, units + size_t(i) * k_unit_size, 32);
        if (_stricmp(label, "P-riderLM") == 0 || _stricmp(label, "P-riderRM") == 0) return true;  // ya están
        if (_stricmp(label, "P-riderLF") == 0) left = i;
        if (_stricmp(label, "P-riderRF") == 0) right = i;
    }
    if (left < 0 || right < 0) return true;  // este mapa no tiene animaciones de Pelican: nada que hacer
    memcpy(units + size_t(count) * k_unit_size, units + size_t(left) * k_unit_size, k_unit_size);
    memcpy(units + size_t(count + 1) * k_unit_size, units + size_t(right) * k_unit_size, k_unit_size);
    memset(units + size_t(count) * k_unit_size, 0, 32);
    memset(units + size_t(count + 1) * k_unit_size, 0, 32);
    strcpy_s(reinterpret_cast<char*>(units + size_t(count) * k_unit_size), 32, "P-riderLM");
    strcpy_s(reinterpret_cast<char*>(units + size_t(count + 1) * k_unit_size), 32, "P-riderRM");
    uintptr_t buffer = units_buffer(data);
    intptr_t tag_pointer = intptr_t(buffer) - intptr_t(data) + intptr_t(k_tag_base);
    if (!buffer || tag_pointer <= 0 || tag_pointer + 0x10000 > 0x7FFFFFFF) {
        m.gave_up = true;
        log_write("J3/J4: no hay memoria cerca de los tags para los asientos del medio del Pelican: sin asiento libre, "
                  "J3/J4 viajan escondidos");
        return true;
    }
    int32_t new_count = count + 2, new_pointer = int32_t(tag_pointer);
    // Primero la lista (con las entradas de antes en su lugar), después el puntero y al final la cantidad: quien la
    // lea en medio ve una lista válida.
    if (!safe_write(buffer, units, size_t(new_count) * k_unit_size) ||
        !safe_write(m.definition + k_units_offset + 4, &new_pointer, sizeof(new_pointer)) ||
        !safe_write(m.definition + k_units_offset, &new_count, sizeof(new_count)))
        return false;
    log_write("J3/J4: Master Chief ya puede sentarse en los asientos del medio del Pelican");
    return true;
}

// ---- Rastro: por dónde caminó cada jugador hace poco (a pie, dentro del mapa, en el suelo) ----
constexpr int k_trail_points = 24;
struct Trail {
    float points[k_trail_points][3] = {};  // del más nuevo al más viejo
    int count = 0;
} g_trails[4];  // hilo del juego

void record_trail(int player, const Unit& u) {
    if (!u.on_foot() || u.outside() || u.airborne || u.suspended() || u.dead()) return;
    Trail& trail = g_trails[player];
    if (trail.count && distance(trail.points[0], u.feet) < 0.4f) return;
    memmove(trail.points[1], trail.points[0], sizeof(trail.points) - sizeof(trail.points[0]));
    memcpy(trail.points[0], u.feet, sizeof(trail.points[0]));
    if (trail.count < k_trail_points) ++trail.count;
}

// En un punto del rastro de owner (los más nuevos primero, como mucho 'tries').
bool place_on_trail(const Engine& e, int player, int owner, int tries) {
    const Trail& trail = g_trails[owner];
    for (int i = 0; i < trail.count && i < tries; ++i) {
        float spot[3];
        if (place(e, player, k_none, lift(trail.points[i], spot))) return true;
    }
    return false;
}

// Un compañero sirve de referencia si está a pie, dentro del mapa, en el suelo, vivo y suelto.
bool good_reference(const Unit& u) {
    return u.on_foot() && !u.outside() && !u.airborne && !u.dead() && !u.suspended();
}

enum class Own { first, last, never };
constexpr int k_into_own = 4, k_into_trail = 5, k_into_start = 6;

// Lo mete en el mapa: en su lugar (según own), junto a un compañero (primero el que sigue), por donde caminó alguien
// hace poco o en un punto de inicio. Devuelve -1 si no se pudo; 0..3 junto a ese jugador, o k_into_*.
int bring_into_map(const Context& c, int player, Own own) {
    Unit u;
    if (!read_unit(c.e, c.units[player], &u)) return -1;
    if (!u.on_foot() && (!detach(c.e, u.handle) || !read_unit(c.e, u.handle, &u))) return -1;
    float spot[3];
    if (own == Own::first && place(c.e, player, k_none, lift(u.feet, spot))) return k_into_own;
    int reference = reference_of(c, player);
    int order[4];
    int count = 0;
    if (reference >= 0) order[count++] = reference;
    for (int q = 0; q < 4; ++q)
        if (q != reference) order[count++] = q;
    for (int i = 0; i < count; ++i) {
        int q = order[i];
        Unit other;
        if (q == player || !read_unit(c.e, c.units[q], &other) || !good_reference(other)) continue;
        if (place(c.e, player, other.handle, other.center)) return q;
    }
    for (int i = 0; i < count; ++i) {  // si no, al costado del vehículo de un compañero, si está en el suelo
        int q = order[i];
        Unit other;
        if (q == player || !read_unit(c.e, c.units[q], &other) || other.on_foot() || other.airborne || other.dead())
            continue;
        if (place(c.e, player, other.handle, other.center)) return q;
    }
    if (own == Own::last && place(c.e, player, k_none, lift(u.feet, spot))) return k_into_own;
    for (int i = 0; i < 4; ++i)
        if (place_on_trail(c.e, player, (player + i) % 4, 3)) return k_into_trail;
    float starts[8][3];
    int n = scenario_starts(c.e.halo1, starts, 8);
    for (int i = 0; i < n; ++i)
        if (place(c.e, player, k_none, lift(starts[i], spot))) return k_into_start;
    return -1;
}

const char* into_text(int how, char buffer[16]) {
    if (how >= 0 && how < 4) {
        sprintf_s(buffer, 16, "junto a J%d", how + 1);
        return buffer;
    }
    return how == k_into_own ? "en su lugar" : how == k_into_trail ? "donde caminó alguien" :
           how == k_into_start ? "en un punto de inicio" : "no se encontró lugar";
}

bool mark_for_death(const Engine& e, uint32_t unit) {
    uintptr_t data = object_data(e, unit);
    uint16_t flags = 0;
    if (!data || !safe_read(data + k_damage_flags_offset, &flags, sizeof(flags))) return false;
    uint16_t wanted = uint16_t((flags & ~k_invulnerable_flag) | k_kill_flag);
    return wanted == flags || safe_write(data + k_damage_flags_offset, &wanted, sizeof(wanted));
}

// ================================================================================================================
// Estado del hilo del juego
// ================================================================================================================
// object_teleport copiado a J3/J4: se hace al empezar el cuadro siguiente, con J1 y J2 ya en sus puntos (si no, el
// seguidor de J1 podía ocupar el lugar de J2) y con lo que el guion hizo después en el mismo cuadro (subirlos a un
// vehículo, congelarlos).
struct TeleportCopy {
    bool pending = false;
    uint32_t leader = k_none, follower = k_none;
    uint16_t flag = 0;
} g_teleport_copy[4];  // por jugador seguidor

// J3/J4 congelados esperando a su compañero (ver hold_followers).
struct Hold {
    uint32_t tried_vehicle = k_none;  // vehículo de la referencia donde ya se intentó sentarlo
    bool cryo = false;                // la referencia va en la cápsula criogénica: espera encima
    bool hidden = false;              // a pie, escondido dentro del vehículo de la referencia (o encima de la cápsula)
    int32_t next_try = 0, airborne_since = -1;
    int failures = 0, reason = 0;
    bool parked = false;  // ya se lo sacó del punto de inicio, a la vista de la cinemática
    bool away = false;    // escena final sin asiento para él: espera debajo del mapa, donde no se lo ve (hooked_load)
} g_hold[4];

// Cada bajada que pide un guion se vigila (ver check_exits).
struct ExitWatch {
    uint32_t unit = k_none, vehicle = k_none;
    int32_t since = 0, asked = 0;
    int asks = 0;
} g_exit[4];

struct CryoWatch {
    int32_t since = -1, next = 0;
    int tries = 0;
} g_cryo[4];

struct MapWatch {
    int32_t outside_since = -1, off_since = -1, next_try = 0;
    bool told = false;
} g_map_watch[4];

int32_t g_frozen_since[4] = {-1, -1, -1, -1};
bool g_fresh[4] = {true, true, true, true};  // todavía no apareció (en esta misión, desde su muerte o un checkpoint)

// Amigos que se desconectaron: su personaje sigue en la misión, pero los guiones no lo esperan (hooked_volume_list).
struct Absence {
    int32_t since = -1, next_look = 0;
    bool gone = false;
} g_absence[4];

// ---- Vehículos que el motor deja atrás al cambiar de zona (hooked_bring) ----
struct Rider {
    int player = -1;
    uint32_t unit = k_none;
    char seat[32] = {};
};
struct Convoy {
    uint32_t vehicle = k_none;
    int16_t type = -1;
    int32_t since = 0;
    Rider riders[4];
    int count = 0;
} g_convoys[3];
// Por dónde pasó, ya en la zona nueva, el vehículo de quien la cambió: ahí hay lugar y suelo seguros.
struct RoadPoint {
    float position[3], forward[3], up[3];
    bool airborne;
};
constexpr int k_road_points = 24;
struct Road {
    uint32_t source = k_none, vehicle = k_none;
    int32_t since = -1;
    RoadPoint points[k_road_points] = {};  // del más nuevo al más viejo
    int count = 0;
} g_road;

// ---- Pedidos del menú F2 ----
enum RequestKind { k_no_request = 0, k_suicide = 1, k_teleport = 2, k_reappear = 3 };
struct Mailbox {
    int kind = k_no_request;
    int target = -1;
    uint32_t serial = 0;
};
std::mutex g_mailbox_mutex;
Mailbox g_mailbox[4];           // con g_mailbox_mutex: lo último que pidió cada jugador
uint32_t g_mailbox_serial = 0;  // con g_mailbox_mutex

struct Request {
    int kind = k_no_request;
    int target = -1;
    int32_t waited = 0;  // cuadros de espera, sin contar las cinemáticas que no lo dejaban hacerse
    int32_t exiting_since = -1, airborne_since = -1;  // ir junto a alguien que se está bajando o está en el aire
} g_request[4];  // hilo del juego
uint32_t g_request_seen[4] = {};
int32_t g_last_action[4] = {-1000, -1000, -1000, -1000};

struct KillWatch {
    uint32_t unit = k_none;
    int32_t since = 0;
} g_kill[4];

void forget_exit(const Context& c, uint32_t unit) {
    int p = player_of_unit(c, unit);
    if (p >= 0) g_exit[p] = {};
}

void watch_exit(const Context& c, uint32_t unit, uint32_t vehicle) {
    int p = player_of_unit(c, unit);
    if (p >= 0 && vehicle != k_none) g_exit[p] = ExitWatch{unit, vehicle, g_now, g_now, 0};
}

// Juntos: el seguidor va sentado, o los dos a pie dentro del mapa y cerca.
bool together(const Unit& leader, const Unit& follower) {
    if (!follower.on_foot()) return true;
    if (!leader.on_foot() || leader.outside() || follower.outside()) return false;
    return flat_distance(leader.feet, follower.feet) < k_near && std::fabs(leader.feet[2] - follower.feet[2]) < 1.5f;
}

// ================================================================================================================
// Desvíos
// ================================================================================================================
// Da vuelta la lista que acaba de armar el motor: J1 primero. Se lee y escribe la memoria del motor directamente
// (estamos dentro de su llamada); sin objetos con destructor por el __try.
bool reverse_players_list(uintptr_t halo1, uint32_t list) {
    __try {
        if (*reinterpret_cast<const int16_t*>(halo1 + k_player_count_rva) < 3) return false;
        uintptr_t scenario = *reinterpret_cast<const uintptr_t*>(halo1 + k_scenario_rva);
        if (!scenario || *reinterpret_cast<const int32_t*>(scenario + k_starts_count_offset) >= 4) return false;
        uintptr_t lists = *reinterpret_cast<const uintptr_t*>(halo1 + k_lists_rva);
        uintptr_t references = *reinterpret_cast<const uintptr_t*>(halo1 + k_list_references_rva);
        if (!lists || !references) return false;
        // Data arrays de 12 bytes por elemento. Lista: +6 cantidad (u16), +8 primera referencia. Referencia: +4 objeto,
        // +8 siguiente referencia (-1 al final).
        uint16_t list_index = uint16_t(list & 0xFFFF);
        if (list_index >= *reinterpret_cast<const uint16_t*>(lists + 0x20)) return false;
        uintptr_t list_entry = lists + *reinterpret_cast<const int32_t*>(lists + 0x34) + size_t(list_index) * 12;
        uint16_t reference_max = *reinterpret_cast<const uint16_t*>(references + 0x20);
        uintptr_t reference_data = references + *reinterpret_cast<const int32_t*>(references + 0x34);
        uintptr_t entries[16];
        uint32_t objects[16];
        int count = 0;
        uint32_t reference = *reinterpret_cast<const uint32_t*>(list_entry + 8);
        while (reference != k_none) {
            uint16_t index = uint16_t(reference & 0xFFFF);
            if (count == 16 || index >= reference_max) return false;  // no es la lista de jugadores esperada
            uintptr_t entry = reference_data + size_t(index) * 12;
            entries[count] = entry;
            objects[count] = *reinterpret_cast<const uint32_t*>(entry + 4);
            ++count;
            reference = *reinterpret_cast<const uint32_t*>(entry + 8);
        }
        for (int i = 0; i < count; ++i) *reinterpret_cast<uint32_t*>(entries[i] + 4) = objects[count - 1 - i];
        return count > 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint32_t __fastcall hooked_players_list() {
    uint32_t list = g_original_players_list();
    uintptr_t halo1 = g_halo1;
    if (list != k_none && halo1 && g_hooks_ready) reverse_players_list(halo1, list);
    return list;
}

struct ScriptScope {
    bool before;
    ScriptScope() : before(g_in_script) { g_in_script = true; }
    ~ScriptScope() { g_in_script = before; }
    ScriptScope(const ScriptScope&) = delete;
    ScriptScope& operator=(const ScriptScope&) = delete;
};

void __fastcall hooked_teleport_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_teleport_eval(function, thread, initialize);
}

void __fastcall hooked_facing_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_facing_eval(function, thread, initialize);
}

void __fastcall hooked_suspend_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_suspend_eval(function, thread, initialize);
}

void __fastcall hooked_enter_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_enter_eval(function, thread, initialize);
}

void __fastcall hooked_exit_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_exit_eval(function, thread, initialize);
}

void __fastcall hooked_equipment_eval(int16_t function, int thread, uint8_t initialize) {
    ScriptScope scope;
    g_original_equipment_eval(function, thread, initialize);
}

// object_teleport (move = 1) y object_set_facing (move = 0).
void __fastcall hooked_teleport(uint32_t object, uint16_t flag, uint8_t move) {
    g_original_teleport(object, flag, move);
    if (!g_in_script) return;
    Context c;
    if (!context_read(&c)) return;
    int follower = follower_of(c, object);
    if (follower < 0) return;
    uint32_t mine = c.units[follower];
    if (!move) {
        g_original_teleport(mine, flag, 0);  // solo lo gira, como a su compañero
        return;
    }
    Unit waiting;
    if (!read_unit(c.e, mine, &waiting) || waiting.dead()) return;  // muerto: reaparece solo junto a un compañero
    g_teleport_copy[follower] = TeleportCopy{true, object, mine, flag};
    // Congelado hasta que se copie (al empezar el cuadro siguiente): si el juego guarda un checkpoint en el medio, al
    // volver a él hold_followers lo lleva junto a su compañero en vez de dejarlo donde estaba.
    if (waiting.on_foot()) set_suspended(waiting, true);
    log_write("J3/J4: el guion movió a J%d al punto %u: J%d va a su lado", player_of_unit(c, object) + 1, flag,
              follower + 1);
}

void __fastcall hooked_suspend(uint32_t unit, uint8_t suspended) {
    g_original_suspend(unit, suspended);
    if (!g_in_script) return;
    Context c;
    if (!context_read(&c)) return;
    int follower = follower_of(c, unit);
    Unit leader, mine;
    if (follower < 0 || !read_unit(c.e, unit, &leader) || !read_unit(c.e, c.units[follower], &mine) || mine.dead())
        return;
    if (suspended) {
        set_suspended(mine, true);
        return;
    }
    // Se suelta junto con su compañero solo si está con él. Si no (o si todavía tiene que ir a su lado por un
    // object_teleport de este cuadro), lo lleva hold_followers y después lo suelta.
    // Tampoco si esperó la cinemática en su mismo lugar (parked): suelto ahí quedaría dentro de él.
    if (!mine.suspended() || g_teleport_copy[follower].pending || g_hold[follower].parked || !together(leader, mine))
        return;
    set_suspended(mine, false);
    g_hold[follower] = {};
}

// Lee el nombre del asiento que pasa un guion (memoria del juego), de a un byte.
bool copy_seat(const char* seat, char name[32]) {
    memset(name, 0, 32);
    for (int i = 0; i < 31; ++i) {
        if (!safe_read(reinterpret_cast<uintptr_t>(seat) + i, &name[i], 1)) return false;
        if (!name[i]) break;
    }
    return name[0] != 0;
}

// Sienta al seguidor al lado de quien subió un guion, sin el delantero de enfrente: ahí puede ir el otro jugador.
bool sit_follower(const Context& c, int leader, int follower, uint32_t vehicle, const char* seat) {
    const char* used = nullptr;
    if (!seat_beside(c.e, c.units[follower], vehicle, seat, false, &used)) return false;
    Unit now;
    if (read_unit(c.e, c.units[follower], &now)) set_suspended(now, false);
    g_hold[follower] = {};
    log_write("J3/J4: el guion subió a J%d al asiento %s: J%d al %s", leader + 1, seat, follower + 1, used);
    return true;
}

void __fastcall hooked_enter(uint32_t unit, uint32_t vehicle, const char* seat) {
    if (!g_in_script || !seat) {
        g_original_enter(unit, vehicle, seat);
        return;
    }
    Context c;
    bool have = context_read(&c);
    int follower = have ? follower_of(c, unit) : -1;
    // Los asientos del medio, antes de que el guion llene el Pelican de marines (pasa en el mismo cuadro).
    if (follower >= 0) add_middle_seats(c.e.halo1);
    if (have) forget_exit(c, unit);
    g_original_enter(unit, vehicle, seat);
    char name[32];
    Unit mine;
    if (follower < 0 || !copy_seat(seat, name) || !read_unit(c.e, c.units[follower], &mine) || mine.dead()) return;
    g_teleport_copy[follower] = {};  // el guion ya lo llevó a otro lado
    forget_exit(c, mine.handle);
    if (mine.parent == vehicle) return;
    int leader = player_of_unit(c, unit);
    Hold& hold = g_hold[follower];
    if (_strnicmp(name, "CT-", 3) == 0) {
        // Cápsula criogénica de The Pillar of Autumn: un solo asiento. Espera encima (ver hold_followers).
        set_suspended(mine, true);
        hold = {};
        hold.tried_vehicle = vehicle;
        hold.cryo = hold.hidden = true;
        log_write("J3/J4: el guion metió a J%d en la cápsula criogénica: J%d espera encima", leader + 1, follower + 1);
        return;
    }
    if (sit_follower(c, leader, follower, vehicle, name)) return;  // en el mismo cuadro sube al otro (b40)
    set_suspended(mine, true);
    hold = {};
    hold.hidden = true;  // hold_followers prueba otra vez, ya con todos los asientos que ocupó el guion
    log_write("J3/J4: el guion subió a J%d al asiento %s y J%d no cabe a su lado", leader + 1, name, follower + 1);
}

// Cuando un guion baja a J1/J2 (por ejemplo, al aterrizar el Pelican), J3/J4 se bajan también si van en el mismo
// vehículo. Toda bajada pedida por un guion se vigila (check_exits).
void __fastcall hooked_exit(uint32_t unit) {
    if (!g_in_script) {
        g_original_exit(unit);
        return;
    }
    {
        Halo1Early early;
        extra_vehicles_on_script_exit(g_halo1, unit);  // por ejemplo, la nave suelta el Warthog
    }
    Context c;
    bool have = context_read(&c);
    Unit leader, mine;
    bool leader_ok = have && read_unit(c.e, unit, &leader);
    int follower = have ? follower_of(c, unit) : -1;
    bool mine_ok = follower >= 0 && read_unit(c.e, c.units[follower], &mine);
    g_original_exit(unit);
    if (!leader_ok || leader.on_foot()) return;
    watch_exit(c, unit, leader.parent);
    if (mine_ok && mine.parent == leader.parent) {
        g_original_exit(mine.handle);
        watch_exit(c, mine.handle, leader.parent);
        log_write("J3/J4: el guion bajó a J%d del vehículo: J%d también", player_of_unit(c, unit) + 1, follower + 1);
    }
}

// player_add_equipment: las armas que da un guion (por ejemplo, las pistolas del puente en a10).
void __fastcall hooked_equipment(uint32_t unit, uint16_t profile, uint8_t reset) {
    g_original_equipment(unit, profile, reset);
    if (!g_in_script) return;
    Context c;
    if (!context_read(&c)) return;
    int follower = follower_of(c, unit);
    if (follower < 0) return;
    g_original_equipment(c.units[follower], profile, reset);
    log_write("J3/J4: el guion le dio equipo a J%d (perfil %u): a J%d también", player_of_unit(c, unit) + 1, profile,
              follower + 1);
}

// Al cambiar de zona (BSP), el motor trae junto a quien la cruzó a todo el que no esté en el volumen del cambio, y a
// quien va en otro vehículo lo baja antes: en la carrera final de The Maw, el cuarto jugador perdía su Warthog. Se anota
// qué vehículo tenía y quiénes iban en él; run_convoys se lo lleva y los vuelve a sentar.
void __fastcall hooked_bring(uint32_t player, uint32_t source, const float* position) {
    Context c;
    Unit before, leader, after;
    Rider rider;
    int p = int(player & 0xFFFF);
    bool convoy_possible = g_hooks_ready && p < 4 && expected_halo1() && context_read(&c) && c.players >= 3 &&
                           read_unit(c.e, source, &leader) && !leader.on_foot() &&
                           drivable(vehicle_type(c.e, leader.parent));
    bool seated = convoy_possible && read_unit(c.e, c.units[p], &before) && !before.on_foot() && !before.dead() &&
                  before.state != k_state_exiting && leader.parent != before.parent &&
                  drivable(vehicle_type(c.e, before.parent)) && seat_name(c.e, before, rider.seat);
    g_original_bring(player, source, position);
    if (!convoy_possible) return;
    if (g_road.source != source || g_now < g_road.since || g_now - g_road.since > 30) {
        g_road = Road{};  // lo de antes de este cambio ya no vale: puede ser de la otra zona
        g_road.source = source;
        g_road.vehicle = leader.parent;
        g_road.since = g_now;
    }
    if (!seated || !read_unit(c.e, before.handle, &after) || !after.on_foot()) return;
    Convoy* mine = nullptr;
    for (Convoy& convoy : g_convoys)
        if (convoy.count && convoy.vehicle == before.parent) mine = &convoy;
    for (Convoy& convoy : g_convoys)
        if (!mine && !convoy.count) mine = &convoy;
    if (!mine) return;
    if (!mine->count) {
        *mine = Convoy{};
        mine->vehicle = before.parent;
        mine->type = vehicle_type(c.e, before.parent);
    }
    mine->since = g_now;
    for (int i = 0; i < mine->count; ++i)
        if (mine->riders[i].player == p) return;
    if (mine->count >= 4) return;
    rider.player = p;
    rider.unit = before.handle;
    mine->riders[mine->count++] = rider;
    log_write("Zona nueva: el juego bajó a J%d de su vehículo (%s): se le lleva", p + 1, rider.seat);
}

// Los objetos de una lista de guion (ver reverse_players_list); -1 si no se pudo leer.
int list_objects(uintptr_t halo1, uint32_t list, uint32_t out[16]) {
    uintptr_t lists = read_or<uintptr_t>(halo1 + k_lists_rva, 0);
    uintptr_t references = read_or<uintptr_t>(halo1 + k_list_references_rva, 0);
    if (list == k_none || !lists || !references || (list & 0xFFFF) >= read_or<uint16_t>(lists + 0x20, 0)) return -1;
    uint16_t reference_max = read_or<uint16_t>(references + 0x20, 0);
    uintptr_t data = references + read_or<int32_t>(references + 0x34, 0);
    uint32_t reference =
        read_or<uint32_t>(lists + read_or<int32_t>(lists + 0x34, 0) + size_t(list & 0xFFFF) * 12 + 8, k_none);
    int count = 0;
    while (reference != k_none) {
        if (count == 16 || (reference & 0xFFFF) >= reference_max) return -1;
        uintptr_t entry = data + size_t(reference & 0xFFFF) * 12;
        if (!safe_read(entry + 4, &out[count++], sizeof(uint32_t)) ||
            !safe_read(entry + 8, &reference, sizeof(reference)))
            return -1;
    }
    return count;
}

// vehicle_load_magic: los finales de Halo (Pelican) y de Keyes (dos Banshees) suben a (player0) y (player1) a su asiento,
// vayan donde vayan. El motor solo usa asientos LIBRES: con J3 o J4 en uno de esos, J1 o J2 se quedaba a pie, fuera de la
// escena; y a J3/J4 no los subía nadie.
constexpr float k_below_map = 200.0f;  // tan abajo no hay mapa: el juego no dibuja lo que está fuera (ver Unit::outside)

// El lugar de J3/J4 cuando el guion subió a 'leader': a su lado en el Pelican o, en una nave de un solo asiento, fuera de
// la vista hasta que termine la misión.
void load_follower(const Context& c, int leader, int follower, uint32_t vehicle, const char* seat) {
    Unit mine, driver;
    if (!read_unit(c.e, c.units[follower], &mine) || mine.dead()) return;
    g_teleport_copy[follower] = {};
    forget_exit(c, mine.handle);
    if (mine.parent == vehicle || !detach(c.e, mine.handle)) return;
    if (sit_follower(c, leader, follower, vehicle, seat)) return;
    if (read_unit(c.e, mine.handle, &mine)) set_suspended(mine, true);
    Hold& hold = g_hold[follower];
    hold = {};
    hold.hidden = true;
    if (!seat_pair(seat) && read_unit(c.e, c.units[leader], &driver)) {
        const float below[3] = {driver.center[0], driver.center[1], driver.center[2] - k_below_map};
        hold.away = set_position(c.e, mine.handle, below);
    }
    log_write("J3/J4: el guion subió a J%d al asiento %s y J%d no cabe: espera %s", leader + 1, seat, follower + 1,
              hold.away ? "fuera de la vista" : "escondido con él");
}

uint16_t __fastcall hooked_load(uint32_t vehicle, const char* seat, uint32_t list) {
    Context c;
    uint32_t objects[16];
    char wanted[32], name[32];
    Unit leader;
    int k = -1;  // lugar en (players) de quien sube: 0 o 1
    if (g_hooks_ready && expected_halo1() && context_read(&c) && c.followers &&
        list_objects(c.e.halo1, list, objects) == 1)
        k = roster_index(c, player_of_unit(c, objects[0]));
    if (k < 0 || k > 1 || !copy_seat(seat, wanted) || !read_unit(c.e, objects[0], &leader) || leader.dead())
        return g_original_load(vehicle, seat, list);
    const int player = c.roster[k];
    add_middle_seats(c.e.halo1);
    forget_exit(c, leader.handle);
    uint16_t loaded = g_original_load(vehicle, seat, list);
    // No quedó en su asiento: lo ocupa otro. Se baja a quien va después en la lista: a J2 lo sube el comando siguiente
    // del guion, y a J3/J4, load_follower.
    bool moved[4] = {};
    if (!seated_in(c.e, leader.handle, vehicle, wanted)) {
        bool anyone = false;
        for (int j = k + 1; j < c.roster_count; ++j) {
            int p = c.roster[j];
            if (!seated_in(c.e, c.units[p], vehicle, wanted) || !detach(c.e, c.units[p])) continue;
            anyone = moved[p] = true;
            log_write("J3/J4: J%d ocupaba el asiento %s que el guion le da a J%d: se lo deja", p + 1, wanted, player + 1);
        }
        if (anyone) loaded = g_original_load(vehicle, seat, list);
    }
    if (!read_unit(c.e, leader.handle, &leader) || leader.parent != vehicle || !seat_name(c.e, leader, name)) return loaded;
    const int follower = follower_of(c, leader.handle);
    for (int j = 2; j < c.roster_count; ++j) {
        int p = c.roster[j];
        if (p == follower || moved[p]) load_follower(c, player, p, vehicle, name);
    }
    return loaded;
}

// ---- Volúmenes que hieren ----
// Un guion prueba uno por uno a (player0) y (player1) y hiere al que esté dentro: J3 y J4 no recibían nada. Se los prueba
// junto con su compañero, en la misma llamada, así vale también lo que el guion esperó antes (cada 3 s en Halo; la puerta ya
// cerrada en The Pillar of Autumn). Los hornos de The Maw no están: tampoco dañan a J2 y nadie queda atrapado ahí.
struct HurtZone {
    const char* map;
    const char* volume;
    const char* effect;  // el daño del guion; nullptr: muere
};
constexpr uint32_t k_jpt = 0x6A707421;  // 'jpt!': efecto de daño
constexpr HurtZone k_hurt_zones[] = {
    {"levels\\a30\\a30", "beam_emitter_killer_1", "effects\\damage effects\\shock explosion"},
    {"levels\\a30\\a30", "beam_emitter_killer_2", "effects\\damage effects\\shock explosion"},
    // Entre dos puertas que se cierran para siempre. Con J1 o J2 dentro, el guion vuelve al checkpoint; J3 y J4 mueren y
    // reaparecen con su compañero.
    {"levels\\a10\\a10", "blam_burn_trap", nullptr},
};
constexpr int k_hurt_zone_count = int(sizeof(k_hurt_zones) / sizeof(k_hurt_zones[0]));
int g_hurt_volume[k_hurt_zone_count] = {-1, -1, -1};  // su índice en la misión cargada; -1: de otra misión

void find_hurt_zones(uintptr_t halo1, const char* map) {
    for (int z = 0; z < k_hurt_zone_count; ++z)
        if (g_hurt_volume[z] < 0 && _stricmp(map, k_hurt_zones[z].map) == 0)
            g_hurt_volume[z] = volume_index(halo1, k_hurt_zones[z].volume);
}

void hurt_follower(uint16_t volume, uint32_t list) {
    const HurtZone* zone = nullptr;
    for (int z = 0; z < k_hurt_zone_count; ++z)
        if (g_hurt_volume[z] == int(volume)) zone = &k_hurt_zones[z];
    Context c;
    uint32_t objects[16];
    if (!zone || !g_hooks_ready || !expected_halo1() || !context_read(&c) || !c.followers ||
        list_objects(c.e.halo1, list, objects) != 1)
        return;
    int p = follower_of(c, objects[0]);
    Unit u;
    if (p < 0 || !read_unit(c.e, c.units[p], &u) || u.dead() || !in_volume(c.e, volume, u.handle)) return;
    if (!zone->effect) {
        if ((u.damage & k_kill_flag) == 0 && mark_for_death(c.e, u.handle))
            log_write("Caídas: J%d quedó encerrado en %s: muere y reaparece", p + 1, zone->volume);
        return;
    }
    uint32_t effect = k_none;
    if (find_tag_named(tag_data(c.e.halo1), k_jpt, zone->effect, &effect) && effect != k_none)
        g_original_damage(effect, u.handle);
}

// volume_test_objects_all (players): puertas, ascensores y finales que esperan a TODOS. El personaje de un amigo que se
// desconectó se queda donde estaba y la misión no seguía nunca: a ese no se lo espera.
uint8_t __fastcall hooked_volume_list(uint16_t volume, uint32_t list, uint8_t all) {
    uint8_t result = g_original_volume_list(volume, list, all);
    if (!all) hurt_follower(volume, list);
    if (!all || result || !g_hooks_ready) return result;
    bool anyone_gone = false;
    for (const Absence& absence : g_absence) anyone_gone = anyone_gone || absence.gone;
    Context c;
    uint32_t objects[16];
    if (!anyone_gone || !expected_halo1() || !context_read(&c)) return result;
    int count = list_objects(c.e.halo1, list, objects), present = 0;
    for (int i = 0; i < count; ++i) {
        int p = player_of_unit(c, objects[i]);
        if (p >= 0 && g_absence[p].gone) continue;
        if (!in_volume(c.e, int16_t(volume), objects[i])) return result;
        ++present;
    }
    return present > 0 ? uint8_t(1) : result;
}

// ---- Caídas mortales ----
// Volúmenes donde un guion mata solo a (player0) y (player1). Los demás jugadores podían quedar vivos en el fondo.
struct KillZone {
    const char* map;
    const char* volume;
    bool everyone;  // el guion tampoco mata bien a J1/J2
};
constexpr KillZone k_kill_zones[] = {
    {"levels\\c20\\c20", "fall_killer1", false},
    {"levels\\c20\\c20", "fall_killer2", false},
    {"levels\\c20\\c20", "fall_killer3", false},
    {"levels\\c20\\c20", "fall_killer4", false},
    {"levels\\c20\\c20", "fall_killer5", false},
    {"levels\\b30\\b30", "shafta_killer_trigger", false},
    // Two Betrayals: caiga quien caiga, el guion mata a (player0), una sola vez (ver hooked_damage).
    {"levels\\c40\\c40", "kill_box_1", true},
};
constexpr int k_kill_zone_count = int(sizeof(k_kill_zones) / sizeof(k_kill_zones[0]));
int g_kill_volume[k_kill_zone_count] = {-1, -1, -1, -1, -1, -1, -1};  // su índice en la misión cargada; -1: de otra misión

// damage_object: en Two Betrayals, el daño del guion de kill_box_1 no le toca a J1 si el que cayó es otro (a ese lo mata
// run_kill_zones).
void __fastcall hooked_damage(uint32_t effect, uint32_t object) {
    Context c;
    if (g_hooks_ready && expected_halo1() && context_read(&c) && c.players >= 2) {
        int p = player_of_unit(c, object);
        for (int z = 0; p >= 0 && z < k_kill_zone_count; ++z) {
            if (!k_kill_zones[z].everyone || g_kill_volume[z] < 0 || in_volume(c.e, g_kill_volume[z], object)) continue;
            for (int q = 0; q < 4; ++q) {
                if (q == p || !in_volume(c.e, g_kill_volume[z], c.units[q])) continue;
                log_write("Caídas: cayó J%d y el guion iba a matar a J%d: no se lo mata", q + 1, p + 1);
                return;
            }
        }
    }
    g_original_damage(effect, object);
}

// Crea el desvío (todavía sin activar: se activan todos juntos en hook_all, una sola pausa de los hilos del juego).
template <typename Fn, size_t N>
bool hook(uintptr_t halo1, uintptr_t rva, const uint8_t (&bytes)[N], void* detour, Fn* original, const char* what) {
    uint8_t current[N];
    if (!safe_read(halo1 + rva, current, N) || memcmp(current, bytes, N) != 0) {
        log_write("J3/J4: %s no tiene el código esperado: no se desvía", what);
        return false;
    }
    auto* target = reinterpret_cast<void*>(halo1 + rva);
    MH_RemoveHook(target);  // el de la carga anterior: MinHook todavía cree que existe
    MH_STATUS status = MH_CreateHook(target, detour, reinterpret_cast<void**>(original));
    if (status == MH_OK) status = MH_QueueEnableHook(target);
    if (status != MH_OK) log_write("J3/J4: no se pudo desviar %s (%s)", what, MH_StatusToString(status));
    return status == MH_OK;
}

std::mutex g_hook_mutex;

// Un segundo aviso de la misma carga (sin descargarla en el medio) encuentra nuestros saltos puestos en todas las funciones.
bool hooks_in_place(uintptr_t halo1) {
    if (halo1 != g_halo1 || !g_hooks_ready) return false;
    constexpr uintptr_t k_targets[] = {k_players_list_rva, k_teleport_eval_rva, k_facing_eval_rva, k_teleport_rva,
                                       k_suspend_eval_rva, k_suspend_rva, k_enter_eval_rva, k_enter_rva,
                                       k_exit_eval_rva, k_exit_rva, k_equipment_eval_rva, k_equipment_rva,
                                       k_bring_rva, k_volume_list_rva, k_damage_rva, k_load_rva};
    for (uintptr_t rva : k_targets)
        if (read_or<uint8_t>(halo1 + rva, 0) != 0xE9) return false;
    return true;
}

// Solo desde el aviso de carga de halo1.dll (halo1_load.h): nunca mientras se descarga.
void hook_all(uintptr_t halo1) {
    std::lock_guard lock(g_hook_mutex);
    if (hooks_in_place(halo1)) return;
    g_hooks_ready = false;
    g_halo1 = halo1;
    bool ok = true;
    ok = hook(halo1, k_players_list_rva, k_players_list_bytes, reinterpret_cast<void*>(&hooked_players_list),
              &g_original_players_list, "(players)") && ok;
    ok = hook(halo1, k_teleport_eval_rva, k_teleport_eval_bytes, reinterpret_cast<void*>(&hooked_teleport_eval),
              &g_original_teleport_eval, "object_teleport (guion)") && ok;
    ok = hook(halo1, k_facing_eval_rva, k_eval_bytes, reinterpret_cast<void*>(&hooked_facing_eval),
              &g_original_facing_eval, "object_set_facing (guion)") && ok;
    ok = hook(halo1, k_teleport_rva, k_teleport_bytes, reinterpret_cast<void*>(&hooked_teleport), &g_original_teleport,
              "object_teleport") && ok;
    ok = hook(halo1, k_suspend_eval_rva, k_eval_bytes, reinterpret_cast<void*>(&hooked_suspend_eval),
              &g_original_suspend_eval, "unit_suspended (guion)") && ok;
    ok = hook(halo1, k_suspend_rva, k_suspend_bytes, reinterpret_cast<void*>(&hooked_suspend), &g_original_suspend,
              "unit_suspended") && ok;
    ok = hook(halo1, k_enter_eval_rva, k_eval_bytes, reinterpret_cast<void*>(&hooked_enter_eval),
              &g_original_enter_eval, "unit_enter_vehicle (guion)") && ok;
    ok = hook(halo1, k_enter_rva, k_enter_bytes, reinterpret_cast<void*>(&hooked_enter), &g_original_enter,
              "unit_enter_vehicle") && ok;
    ok = hook(halo1, k_exit_eval_rva, k_eval_bytes, reinterpret_cast<void*>(&hooked_exit_eval), &g_original_exit_eval,
              "unit_exit_vehicle (guion)") && ok;
    ok = hook(halo1, k_exit_rva, k_exit_bytes, reinterpret_cast<void*>(&hooked_exit), &g_original_exit,
              "unit_exit_vehicle") && ok;
    ok = hook(halo1, k_equipment_eval_rva, k_eval_bytes, reinterpret_cast<void*>(&hooked_equipment_eval),
              &g_original_equipment_eval, "player_add_equipment (guion)") && ok;
    ok = hook(halo1, k_equipment_rva, k_equipment_bytes, reinterpret_cast<void*>(&hooked_equipment),
              &g_original_equipment, "player_add_equipment") && ok;
    ok = hook(halo1, k_bring_rva, k_bring_bytes, reinterpret_cast<void*>(&hooked_bring), &g_original_bring,
              "traer jugadores al cambiar de zona") && ok;
    ok = hook(halo1, k_volume_list_rva, k_volume_list_bytes, reinterpret_cast<void*>(&hooked_volume_list),
              &g_original_volume_list, "volume_test_objects") && ok;
    ok = hook(halo1, k_damage_rva, k_damage_bytes, reinterpret_cast<void*>(&hooked_damage), &g_original_damage,
              "damage_object") && ok;
    ok = hook(halo1, k_load_rva, k_load_bytes, reinterpret_cast<void*>(&hooked_load), &g_original_load,
              "vehicle_load_magic") && ok;
    MH_STATUS status = MH_ApplyQueued();
    if (status != MH_OK) log_write("J3/J4: no se pudieron activar los desvíos (%s)", MH_StatusToString(status));
    g_hooks_ready = ok && status == MH_OK;
    if (!g_hooks_ready) log_write("J3/J4: sin todos los desvíos, J3/J4 no siguen a J1/J2 en esta carga");
}

// ================================================================================================================
// Cada cuadro (hilo del juego)
// ================================================================================================================
// object_teleport copiado (ver TeleportCopy): junto a su compañero, con su mismo estado de congelado.
void run_teleport_copies(const Context& c) {
    for (int p = 0; p < 4; ++p) {
        TeleportCopy copy = g_teleport_copy[p];
        if (!copy.pending) continue;
        g_teleport_copy[p] = {};
        Unit leader, mine;
        if (c.units[p] != copy.follower || !read_unit(c.e, copy.follower, &mine) ||
            !read_unit(c.e, copy.leader, &leader) || player_of_unit(c, copy.leader) < 0)
            continue;
        if (!leader.on_foot()) continue;  // el guion ya lo subió a un vehículo: ya se copió eso
        int leader_player = player_of_unit(c, copy.leader);
        if (place(c.e, p, leader.handle, leader.center)) {
            Unit now;
            if (read_unit(c.e, mine.handle, &now)) set_suspended(now, leader.suspended());
            g_hold[p] = {};
            continue;
        }
        // Sin lugar (o su compañero quedó fuera del mapa): lo retiene hold_followers hasta poder ponerlo a su lado.
        Unit now;
        if (read_unit(c.e, mine.handle, &now)) set_suspended(now, true);
        g_hold[p] = {};
        g_hold[p].next_try = g_now + 10;
        log_write("J3/J4: no hay lugar para J%d junto a J%d en el punto %u: espera congelado", p + 1, leader_player + 1,
                  copy.flag);
    }
}

// La primera vez que aparece J3/J4 (el motor lo crea en un punto de inicio que J1/J2 dejaron libre): si su compañero
// está ahí cerca, a pie y suelto, no se hace nada (solo se los separa si quedaron uno dentro del otro). Si no (lo
// movió un guion, va en el Pelican o está congelado en una cinemática), se lo congela y lo lleva hold_followers.
void first_appearance(const Context& c) {
    for (int p = 0; p < 4; ++p) {
        if (c.units[p] == k_none) {
            g_fresh[p] = true;
            continue;
        }
        if (!g_fresh[p]) continue;
        g_fresh[p] = false;
        int k = roster_index(c, p);
        Unit u, ref;
        if (!c.followers || k < 2 || player_deaths(c.e, p) != 0 || !read_unit(c.e, c.units[p], &u) || !u.on_foot() ||
            !on_start(c.e.halo1, u.feet) || !read_unit(c.e, c.units[c.roster[k - 2]], &ref))
            continue;
        int leader = c.roster[k - 2];
        if (ref.on_foot() && !ref.suspended() && !ref.outside() && together(ref, u)) {
            for (int q = 0; q < 4; ++q) {
                Unit other;
                if (q == p || !read_unit(c.e, c.units[q], &other) || !other.on_foot() ||
                    flat_distance(other.feet, u.feet) >= 0.4f || std::fabs(other.feet[2] - u.feet[2]) >= 0.7f)
                    continue;
                bool placed = place(c.e, p, other.handle, u.center);
                log_write("J3/J4: J%d apareció encima de J%d: %s", p + 1, q + 1, placed ? "puesto a su lado" : "sin lugar");
                break;
            }
            continue;
        }
        set_suspended(u, true);
        g_hold[p] = {};
        log_write("J3/J4: J%d apareció en un punto de inicio lejos de J%d: espera para ir a su lado", p + 1, leader + 1);
    }
}

void hold_reason(int player, int reason, const char* text, int leader) {
    if (g_hold[player].reason == reason) return;
    g_hold[player].reason = reason;
    log_write("J3/J4: J%d %s J%d", player + 1, text, leader + 1);
}

// Jugadores congelados que no son el primero de (players): se los suelta junto a su referencia (reference_of). Mientras
// ella va sentada, se intenta una vez por vehículo sentarlos a su lado; si no hay asiento, viajan escondidos dentro
// del vehículo (o encima de la cápsula criogénica, donde tapaban la salida). Si está congelada o fuera del mapa,
// esperan. held[p] = true si se lo deja congelado a propósito.
void hold_followers(const Context& c, int32_t now, bool cinematic, bool held[4]) {
    if (!c.followers) return;
    for (int p = 2; p < 4; ++p) {  // solo J3/J4: J1/J2 son los que manejan los guiones
        Hold& h = g_hold[p];
        Unit u, ref;
        if (!read_unit(c.e, c.units[p], &u) || u.dead() || !u.suspended()) {
            h = {};
            continue;
        }
        int leader = reference_of(c, p);
        if (leader < 0 || !read_unit(c.e, c.units[leader], &ref)) continue;
        held[p] = true;
        if (!u.on_foot()) {
            // Sentado no hace falta tenerlo congelado, salvo que el guion también congeló a su compañero.
            if (!ref.suspended()) {
                set_suspended(u, false);
                held[p] = false;
                h = {};
            }
            continue;
        }
        if (!ref.on_foot()) {
            if (h.away && cinematic) continue;
            h.away = false;
            if (h.tried_vehicle != ref.parent && now >= h.next_try) {
                char seat[32] = {};
                bool named = seat_name(c.e, ref, seat);
                bool middle = add_middle_seats(c.e.halo1);
                h.tried_vehicle = ref.parent;
                h.cryo = named && _strnicmp(seat, "CT-", 3) == 0;
                const char* used = nullptr;
                if (named && !h.cryo && seat_beside(c.e, u.handle, ref.parent, seat, true, &used)) {
                    Unit seated;
                    if (read_unit(c.e, u.handle, &seated) && !ref.suspended()) set_suspended(seated, false);
                    held[p] = false;
                    h = {};
                    log_write("J3/J4: J%d sube con J%d (%s): asiento %s", p + 1, leader + 1, seat, used);
                    continue;
                }
                if (named && !h.cryo && !middle) {
                    // Los asientos del medio todavía no están (tags sin encontrar): otro intento en 1 s.
                    h.tried_vehicle = k_none;
                    h.next_try = now + 30;
                }
            }
            // Escondido dentro del vehículo (el centro del cuerpo está siempre en coordenadas del mundo).
            static const float k_still[3] = {};
            float position[3] = {ref.center[0], ref.center[1], ref.center[2] + (h.cryo ? 3.0f : -0.5f)};
            safe_write(u.data + k_velocity_offset, k_still, sizeof(k_still));
            safe_write(u.data + k_position_offset, position, sizeof(position));
            h.hidden = true;
            hold_reason(p, 1, h.cryo ? "espera encima de la cápsula de" : "viaja escondido con", leader);
            continue;
        }
        h.tried_vehicle = k_none;
        h.cryo = h.hidden = false;
        if (ref.suspended()) {
            // En una cinemática el guion ya apartó a su compañero de la cámara; quien apareció después en el punto de
            // inicio salía en ella (Keyes y The Maw). Se lo lleva al mismo lugar, tal cual: congelado no choca, y esa
            // zona puede no estar cargada todavía (por eso no se usa place).
            if (cinematic && !h.parked && !together(ref, u) && on_start(c.e.halo1, u.feet)) {
                h.parked = true;
                if (set_position(c.e, u.handle, ref.feet))
                    log_write("J3/J4: J%d espera la cinemática junto a J%d, fuera de cámara", p + 1, leader + 1);
            }
            hold_reason(p, 2, "espera congelado, como", leader);
            continue;
        }
        if (ref.outside() || ref.dead()) {
            hold_reason(p, 3, "espera a que vuelva al mapa", leader);
            continue;
        }
        if (ref.airborne) {
            if (h.airborne_since < 0) h.airborne_since = now;
            if (now - h.airborne_since < 60) continue;  // que toque el suelo (hasta 2 s)
        } else {
            h.airborne_since = -1;
        }
        if (now < h.next_try) continue;
        bool placed = place(c.e, p, ref.handle, ref.center);
        if (!placed && h.failures >= 3) placed = place_on_trail(c.e, p, leader, 4);
        if (placed) {
            Unit now_u;
            if (read_unit(c.e, u.handle, &now_u)) set_suspended(now_u, false);
            held[p] = false;
            log_write("J3/J4: J%d llega junto a J%d", p + 1, leader + 1);
            h = {};
            continue;
        }
        ++h.failures;
        h.next_try = now + 10;
        hold_reason(p, 4, "no tiene lugar todavía junto a", leader);
        if (h.failures >= 30) {  // 10 s sin lugar: suelto donde está (puede usar "Ir a" del menú F2)
            set_suspended(u, false);
            activate(c.e, u.handle);
            held[p] = false;
            log_write("J3/J4: J%d no encontró lugar junto a J%d en 10 s: se lo suelta donde está", p + 1, leader + 1);
            h = {};
        }
    }
}

// Bajadas pedidas por un guion: si el juego no empezó a bajarlo (estado 0x1B), se pide de nuevo cada medio segundo; a
// los 2,5 s sin bajarse, o a los 10 s bajándose, se lo saca en el acto. El Pelican de b40 despega a los 3 s.
void check_exits(const Context& c, int32_t now) {
    for (int p = 0; p < 4; ++p) {
        ExitWatch& w = g_exit[p];
        if (w.unit == k_none) continue;
        Unit u;
        if (c.units[p] != w.unit || !read_unit(c.e, w.unit, &u) || u.dead()) {
            w = {};
            continue;
        }
        if (u.parent != w.vehicle) {
            if (w.asks) log_write("Bajarse: J%d ya está fuera del vehículo", p + 1);
            w = {};
            continue;
        }
        int32_t age = now - w.since;
        if (u.state == k_state_exiting) {
            if (age < 300) continue;
        } else if (age < 75) {
            if (now - w.asked >= 15 && g_original_exit) {
                g_original_exit(w.unit);
                w.asked = now;
                if (++w.asks == 1)
                    log_write("Bajarse: el juego no hizo caso al guion que bajaba a J%d (estado %02X): se pide otra vez",
                              p + 1, u.state);
            }
            continue;
        }
        bool on_ground = !vehicle_airborne(c.e, w.vehicle);
        bool out = detach(c.e, w.unit);
        Unit after;
        float spot[3];
        if (out && on_ground && read_unit(c.e, w.unit, &after)) place(c.e, p, k_none, lift(after.feet, spot));
        log_write("Bajarse: J%d seguía sentado %d s después de que el guion lo bajó (estado %02X): %s", p + 1, age / 30,
                  u.state, out ? "sacado en el acto" : "no se pudo sacar");
        w = {};
    }
}

// Último recurso de la cápsula criogénica de The Pillar of Autumn: si fuera de la cinemática alguien sigue sentado en
// un asiento "CT-", se lo baja (hasta 3 veces, cada 4 s) y si no, se lo saca en el acto.
void free_from_cryo(const Context& c, int32_t now, bool cinematic) {
    for (int p = 0; p < 4; ++p) {
        CryoWatch& w = g_cryo[p];
        Unit u;
        char seat[32];
        if (cinematic || !read_unit(c.e, c.units[p], &u) || u.on_foot() || !seat_name(c.e, u, seat) ||
            _strnicmp(seat, "CT-", 3) != 0) {
            w = {};
            continue;
        }
        if (w.since < 0) w.since = now;
        if (now - w.since < 45 || now < w.next) continue;
        w.next = now + 120;
        if (w.tries < 3 && g_original_exit) {
            ++w.tries;
            g_original_exit(u.handle);
            log_write("Cápsula: J%d seguía dentro después de la cinemática: se lo baja (intento %d)", p + 1, w.tries);
            continue;
        }
        bool out = detach(c.e, u.handle);
        Unit after;
        float spot[3];
        if (out && read_unit(c.e, u.handle, &after)) place(c.e, p, k_none, lift(after.feet, spot));
        log_write("Cápsula: J%d no salía: %s", p + 1, out ? "sacado en el acto" : "no se pudo sacar");
        w.since = now + 100000;  // no insistir más en esta cápsula
    }
}

// Fuera de las cinemáticas (ahí los guiones dejan a los jugadores donde quieren): quien lleva 3 s a pie fuera del mapa
// vuelve solo, como con Reaparecer; y quien está dentro del mapa pero apagado se enciende.
void keep_in_map(const Context& c, int32_t now, bool cinematic) {
    for (int p = 0; p < 4; ++p) {
        MapWatch& w = g_map_watch[p];
        Unit u;
        if (cinematic || !read_unit(c.e, c.units[p], &u) || u.dead() || !u.on_foot() || u.suspended()) {
            w = {};
            continue;
        }
        if (u.outside()) {
            w.off_since = -1;
            if (w.outside_since < 0) w.outside_since = now;
            if (now - w.outside_since < k_outside_wait || now < w.next_try) continue;
            w.next_try = now + k_outside_wait;
            int how = bring_into_map(c, p, Own::first);
            char text[16];
            if (how >= 0) {
                log_write("Mapa: J%d llevaba 3 s fuera del mapa: vuelto a meter (%s)", p + 1, into_text(how, text));
                w = {};
            } else if (!w.told) {
                log_write("Mapa: J%d está fuera del mapa y todavía no hay dónde ponerlo", p + 1);
                w.told = true;
            }
            continue;
        }
        w.outside_since = -1;
        w.told = false;
        if (u.active()) {
            w.off_since = -1;
            continue;
        }
        if (w.off_since < 0) w.off_since = now;
        if (now - w.off_since < 15) continue;
        w.off_since = -1;
        activate(c.e, u.handle);
        Unit after;
        if (read_unit(c.e, u.handle, &after) && after.active())
            log_write("Mapa: J%d estaba apagado dentro del mapa: encendido", p + 1);
    }
}

// Red de seguridad: congelado más de 5 s fuera de una cinemática sin que nadie lo retenga a propósito.
void release_forgotten(const Context& c, int32_t now, bool cinematic, const bool held[4]) {
    for (int p = 0; p < 4; ++p) {
        Unit u;
        if (!c.followers || cinematic || held[p] || !read_unit(c.e, c.units[p], &u) || u.dead() || !u.suspended()) {
            g_frozen_since[p] = -1;
            continue;
        }
        if (g_frozen_since[p] < 0) g_frozen_since[p] = now;
        if (now - g_frozen_since[p] < k_forgotten_wait) continue;
        g_frozen_since[p] = -1;
        set_suspended(u, false);
        activate(c.e, u.handle);
        log_write("J3/J4: J%d llevaba 5 s congelado fuera de una cinemática: se lo suelta", p + 1);
    }
}

// ---- Amigos desconectados ----
void watch_absence(const Context& c, int32_t now) {
    for (int p = 1; p < 4; ++p) {
        Absence& a = g_absence[p];
        if (a.next_look > now + 15) a.next_look = now;  // volvió a un checkpoint
        if (now < a.next_look) continue;
        a.next_look = now + 15;
        if (p >= c.players || !local_players_absent(p + 1)) {
            if (a.gone) log_write("Jugadores: J%d volvió a conectarse: los guiones lo esperan otra vez", p + 1);
            a.since = -1;
            a.gone = false;
            continue;
        }
        if (a.since < 0 || a.since > now) a.since = now;
        if (a.gone || now - a.since < k_absent_wait) continue;
        a.gone = true;
        log_write("Jugadores: J%d no está conectado: los guiones que esperan a todos ya no lo esperan", p + 1);
    }
}

// ---- Caídas mortales ----
void run_kill_zones(const Context& c, int32_t now, const char* map, bool cinematic) {
    if (cinematic || c.players < 2 || now % 5 != 0) return;
    for (int z = 0; z < k_kill_zone_count; ++z) {
        const KillZone& zone = k_kill_zones[z];
        if (_stricmp(map, zone.map) != 0 || (!zone.everyone && !c.followers)) continue;
        if (g_kill_volume[z] < 0) g_kill_volume[z] = volume_index(c.e.halo1, zone.volume);
        for (int k = zone.everyone ? 0 : 2; k < c.roster_count; ++k) {
            int p = c.roster[k];
            Unit u;
            if (!read_unit(c.e, c.units[p], &u) || u.dead() || (u.damage & k_kill_flag) != 0 ||
                !in_volume(c.e, g_kill_volume[z], u.handle) || !mark_for_death(c.e, u.handle))
                continue;
            log_write("Caídas: J%d cayó en %s: muere, como en el guion", p + 1, zone.volume);
        }
    }
}

// ---- Vehículos que quedaron atrás al cambiar de zona ----
void record_road(const Context& c) {
    Unit leader;
    if (!read_unit(c.e, g_road.source, &leader) || leader.on_foot() || leader.dead()) return;
    g_road.vehicle = leader.parent;
    uintptr_t data = object_data(c.e, leader.parent);
    RoadPoint point;
    if (!data || !safe_read(data + k_position_offset, point.position, sizeof(point.position)) ||
        !safe_read(data + k_forward_offset, point.forward, sizeof(point.forward)) ||
        !safe_read(data + k_up_offset, point.up, sizeof(point.up)) || !std::isfinite(point.position[0]) ||
        !std::isfinite(point.position[1]) || !std::isfinite(point.position[2]) ||
        (g_road.count && distance(g_road.points[0].position, point.position) < 0.8f))
        return;
    point.airborne = leader.airborne;
    memmove(&g_road.points[1], &g_road.points[0], sizeof(g_road.points) - sizeof(g_road.points[0]));
    g_road.points[0] = point;
    if (g_road.count < k_road_points) ++g_road.count;
}

// Lugar libre de los demás jugadores y de sus vehículos.
bool road_clear(const Context& c, const Convoy& convoy, const float spot[3], float gap) {
    uintptr_t leader = g_road.vehicle != convoy.vehicle ? object_data(c.e, g_road.vehicle) : 0;
    float position[3];
    if (leader && safe_read(leader + k_center_offset, position, sizeof(position)) && distance(position, spot) < gap)
        return false;
    for (int q = 0; q < 4; ++q) {
        bool rides = false;
        for (int i = 0; i < convoy.count; ++i) rides = rides || convoy.riders[i].player == q;
        Unit other;
        if (rides || !read_unit(c.e, c.units[q], &other) || other.dead()) continue;
        if (distance(other.center, spot) < (other.on_foot() ? 1.8f : gap)) return false;
    }
    return true;
}

void run_convoys(const Context& c, int32_t now, bool cinematic) {
    bool any = false;
    for (Convoy& convoy : g_convoys) {
        if (!convoy.count) continue;
        // Siguen los que están vivos y a pie (quien ya subió a otro vehículo se queda en ese).
        int kept = 0;
        for (int i = 0; i < convoy.count; ++i) {
            Unit u;
            const Rider rider = convoy.riders[i];
            if (c.units[rider.player] == rider.unit && read_unit(c.e, rider.unit, &u) && !u.dead() && u.on_foot())
                convoy.riders[kept++] = rider;
        }
        convoy.count = kept;
        if (!kept) continue;
        bool exists = object_data(c.e, convoy.vehicle) != 0;
        if (cinematic || !exists || now - convoy.since > k_convoy_expiry) {
            log_write("Zona nueva: no se pudo llevar el vehículo de J%d (%s)", convoy.riders[0].player + 1,
                      cinematic ? "empezó una cinemática" : exists ? "no hubo lugar en 45 s" : "ya no existe");
            convoy.count = 0;
            continue;
        }
        any = true;
    }
    if (!any) return;
    record_road(c);
    if (!callable(k_set_position_rva, k_set_position_bytes)) return;
    for (Convoy& convoy : g_convoys) {
        if (!convoy.count) continue;
        // Un Warthog mide unas 2 unidades. Primero se busca con margen; si el de adelante se detuvo, más cerca.
        float gap = now - convoy.since < 90 ? 4.0f : 2.8f;
        if (convoy.type == 0 || vehicle_type(c.e, g_road.vehicle) == 0) gap += 1.5f;  // el Scorpion es más largo
        const RoadPoint* spot = nullptr;
        for (int i = 0; i < g_road.count && !spot; ++i) {
            const RoadPoint& point = g_road.points[i];
            if ((!point.airborne || convoy.type == 5) && road_clear(c, convoy, point.position, gap)) spot = &point;
        }
        if (!spot) continue;
        uintptr_t data = object_data(c.e, convoy.vehicle);
        static const float k_still[3] = {};
        safe_write(data + k_velocity_offset, k_still, sizeof(k_still));
        safe_write(data + k_spin_offset, k_still, sizeof(k_still));
        const float position[3] = {spot->position[0], spot->position[1], spot->position[2] + 0.1f};
        reinterpret_cast<SetPositionFn>(c.e.halo1 + k_set_position_rva)(convoy.vehicle, position, spot->forward,
                                                                        spot->up);
        forget_interpolation(c.e, convoy.vehicle);
        activate(c.e, convoy.vehicle);
        for (int pass = 0; pass < 2; ++pass) {  // primero quien maneja
            for (int i = 0; i < convoy.count; ++i) {
                const Rider& rider = convoy.riders[i];
                if ((strstr(rider.seat, "driver") != nullptr) != (pass == 0)) continue;
                bool back = enter_seat(c.e, rider.unit, convoy.vehicle, rider.seat);
                log_write("Zona nueva: J%d %s (%s)", rider.player + 1,
                          back ? "volvió a su vehículo" : "no pudo volver a su vehículo", rider.seat);
            }
        }
        convoy.count = 0;
    }
}

// ---- Menú F2 ----
enum Result { k_done, k_wait, k_failed };

// El juego baja a quien pide un asiento antes de mirar si hay lugar, y +0xAD2920 también lo necesita a pie: si al final
// no se pudo, vuelve a su asiento (en el aire, quedaría cayendo).
void back_to_seat(const Context& c, int p, uint32_t unit, uint32_t vehicle, const char* seat) {
    Unit now;
    if (vehicle == k_none || !seat[0] || !read_unit(c.e, unit, &now) || !now.on_foot()) return;
    bool back = enter_seat(c.e, unit, vehicle, seat);
    log_write("Menú F2: J%d %s a su asiento (%s)", p + 1, back ? "volvió" : "no pudo volver", seat);
}

// Ir junto a target (también "Teletransportar" del host: el amigo va junto a J1).
Result go_to(const Context& c, int p, Request& r, int32_t now) {
    int target = r.target;
    Unit me, them;
    if (target < 0 || target >= c.players || target == p || !read_unit(c.e, c.units[target], &them) || them.dead()) {
        log_write("Menú F2: J%d no puede ir junto a J%d (no está en la misión o está muerto)", p + 1, target + 1);
        return k_failed;
    }
    if (!read_unit(c.e, c.units[p], &me) || me.dead()) {
        log_write("Menú F2: J%d no tiene personaje ahora", p + 1);
        return k_failed;
    }
    if (them.on_foot() && them.suspended() && g_hold[target].hidden) {
        // Viaja escondido en el vehículo de su compañero: se va junto al compañero.
        int leader = reference_of(c, target);
        if (leader < 0 || leader == p || !read_unit(c.e, c.units[leader], &them) || them.dead()) {
            log_write("Menú F2: J%d viaja escondido en un vehículo: J%d no puede ir junto a él", target + 1, p + 1);
            return k_failed;
        }
        target = leader;
    }
    if (!them.on_foot() && them.state == k_state_exiting) {
        // Se está bajando (en b30 el guion vacía el Pelican y lo hace despegar): se espera a que pise el suelo.
        if (r.exiting_since < 0) r.exiting_since = now;
        if (now - r.exiting_since < 300) return k_wait;
    }
    bool was_suspended = me.suspended();
    uint32_t old_vehicle = me.state == k_state_exiting ? k_none : me.parent;  // si ya se estaba bajando, no vuelve
    char old_seat[32] = {};
    if (!me.on_foot()) seat_name(c.e, me, old_seat);
    if (!them.on_foot()) {
        if (me.parent == them.parent) {
            log_write("Menú F2: J%d ya va en el mismo vehículo que J%d", p + 1, target + 1);
            return k_done;
        }
        set_suspended(me, false);
        if (c.followers) add_middle_seats(c.e.halo1);  // con 2 jugadores, los asientos del juego sin modificar
        char used[32];
        if (seat_anywhere(c.e, me.handle, them.parent, used)) {
            g_hold[p] = {};
            log_write("Menú F2: J%d fue junto a J%d, en su vehículo (asiento %s)", p + 1, target + 1, used);
            return k_done;
        }
        // Sin asiento: al costado del vehículo si está en el suelo (la referencia sentada busca alrededor de él).
        if (!them.airborne && place(c.e, p, them.handle, them.center)) {
            g_hold[p] = {};
            log_write("Menú F2: J%d fue junto a J%d, al lado de su vehículo", p + 1, target + 1);
            return k_done;
        }
        back_to_seat(c, p, me.handle, old_vehicle, old_seat);
        Unit after;
        if (was_suspended && read_unit(c.e, me.handle, &after)) set_suspended(after, true);
        log_write("Menú F2: J%d no cabe en el vehículo de J%d%s", p + 1, target + 1,
                  them.airborne ? " y el vehículo está en el aire" : "");
        return k_failed;
    }
    if (them.outside()) {
        log_write("Menú F2: J%d no va junto a J%d, que está fuera del mapa", p + 1, target + 1);
        return k_failed;
    }
    if (them.airborne) {  // saltando o cayendo (por ejemplo, recién bajado de una nave): hasta 5 s
        if (r.airborne_since < 0) r.airborne_since = now;
        if (now - r.airborne_since < 150) return k_wait;
    }
    set_suspended(me, false);
    bool placed = !them.airborne && place(c.e, p, them.handle, them.center);
    if (!placed) placed = place_on_trail(c.e, p, target, 4);
    if (!placed) {
        back_to_seat(c, p, me.handle, old_vehicle, old_seat);
        Unit after;
        if (was_suspended && read_unit(c.e, me.handle, &after)) set_suspended(after, true);
        log_write("Menú F2: no hay lugar para J%d junto a J%d", p + 1, target + 1);
        return k_failed;
    }
    g_hold[p] = {};
    log_write("Menú F2: J%d fue junto a J%d", p + 1, target + 1);
    return k_done;
}

// Reaparecer: sentado, se lo baja y va junto a un compañero; a pie dentro del mapa, se lo vuelve a poner en su lugar
// (lo conecta y enciende de nuevo); fuera del mapa, junto a un compañero, donde caminó alguien o en un punto de inicio.
// Siempre se lo suelta y enciende.
Result reappear(const Context& c, int p) {
    Unit u;
    if (!read_unit(c.e, c.units[p], &u) || u.dead()) {
        log_write("Menú F2: J%d no tiene personaje ahora (muerto o fuera de la misión)", p + 1);
        return k_failed;
    }
    bool was_active = u.active(), was_seated = !u.on_foot();
    // Escondido dentro del vehículo de su compañero, "su lugar" es ese vehículo, que puede ir volando.
    bool hidden = !was_seated && u.suspended() && g_hold[p].hidden;
    int16_t zone = u.cluster;
    set_suspended(u, false);
    g_hold[p] = {};
    g_teleport_copy[p] = {};
    Own own = hidden ? Own::never : !was_seated ? Own::first : u.airborne ? Own::never : Own::last;
    int how = bring_into_map(c, p, own);
    Unit after;
    bool have_after = read_unit(c.e, u.handle, &after);
    if (have_after) set_suspended(after, false);
    activate(c.e, u.handle);
    char text[16];
    log_write("Menú F2: J%d reaparece %s (%szona %d -> %d, %s -> %s)", p + 1, into_text(how, text),
              was_seated ? "iba sentado; " : "", zone, have_after ? after.cluster : -1,
              was_active ? "encendido" : "apagado", have_after && after.active() ? "encendido" : "apagado");
    return k_done;
}

// Matar "sea como sea" (pedido del dueño): la marca de muerte la procesa el personaje al actualizarse, así que antes se
// lo suelta, se lo baja del asiento, se lo mete en el mapa y se lo enciende. Funciona también durante una cinemática.
Result kill(const Context& c, int p, int32_t now) {
    if (!same_bytes(k_kill_check_rva, k_kill_check_bytes, sizeof(k_kill_check_bytes)) ||
        !same_bytes(k_invulnerable_check_rva, k_invulnerable_check_bytes, sizeof(k_invulnerable_check_bytes)) ||
        !expected_halo1()) {
        log_write("Menú F2: unit_kill / object_can_take_damage no son los esperados: J%d no muere", p + 1);
        return k_failed;
    }
    Unit u;
    if (!read_unit(c.e, c.units[p], &u) || u.dead()) {
        log_write("Menú F2: J%d no tiene personaje ahora (muerto o fuera de la misión)", p + 1);
        return k_failed;
    }
    bool was_active = u.active(), was_seated = !u.on_foot(), was_suspended = u.suspended();
    int16_t zone = u.cluster;
    set_suspended(u, false);
    g_hold[p] = {};
    g_teleport_copy[p] = {};
    g_exit[p] = {};
    if (was_seated) detach(c.e, u.handle);
    Unit after;
    if (read_unit(c.e, u.handle, &after) && after.outside() && bring_into_map(c, p, Own::first) < 0) {
        // Ningún lugar del mapa a mano: directo junto a un compañero o al primer punto de inicio.
        float spot[3];
        bool moved = false;
        for (int q = 0; q < 4 && !moved; ++q) {
            Unit other;
            if (q != p && read_unit(c.e, c.units[q], &other) && other.on_foot() && !other.outside())
                moved = set_position(c.e, u.handle, lift(other.feet, spot));
        }
        float starts[1][3];
        if (!moved && scenario_starts(c.e.halo1, starts, 1) == 1) set_position(c.e, u.handle, lift(starts[0], spot));
    }
    activate(c.e, u.handle);
    forget_interpolation(c.e, u.handle);
    if (!mark_for_death(c.e, u.handle)) {
        log_write("Menú F2: no se pudo marcar a J%d para morir", p + 1);
        return k_failed;
    }
    g_kill[p] = KillWatch{u.handle, now};
    bool have_after = read_unit(c.e, u.handle, &after);
    log_write("Menú F2: J%d marcado para morir (%s%s%s, zona %d -> %d)", p + 1, was_active ? "encendido" : "apagado",
              was_seated ? ", iba sentado" : "", was_suspended ? ", congelado" : "", zone,
              have_after ? after.cluster : -1);
    return k_done;
}

void watch_kills(const Context& c, int32_t now) {
    for (int p = 0; p < 4; ++p) {
        KillWatch& k = g_kill[p];
        if (k.unit == k_none) continue;
        Unit u;
        if (c.units[p] != k.unit || !read_unit(c.e, k.unit, &u) || u.dead()) {
            log_write("Menú F2: J%d murió", p + 1);
            k = {};
        } else if (now - k.since > k_kill_watch) {
            log_write("Menú F2: J%d sigue vivo 3 s después (%s, vehículo %08X, marcas %04X, zona %d%s)", p + 1,
                      u.active() ? "encendido" : "apagado", u.parent, u.damage, u.cluster,
                      u.suspended() ? ", congelado" : "");
            k = {};
        } else {
            // Un guion (o bajarse del vehículo) puede volver a ponerle la invulnerabilidad: se insiste cada cuadro.
            if (u.suspended()) set_suspended(u, false);
            activate(c.e, k.unit);
            mark_for_death(c.e, k.unit);
        }
    }
}

const char* request_name(int kind) {
    return kind == k_suicide ? "matar" : kind == k_teleport ? "ir junto a otro" : "reaparecer";
}

// step: cuadros que pasaron desde la llamada anterior.
void run_requests(const Context& c, int32_t now, int32_t step, bool cinematic) {
    Mailbox mail[4];
    {
        std::lock_guard lock(g_mailbox_mutex);
        for (int p = 0; p < 4; ++p) mail[p] = g_mailbox[p];
    }
    for (int p = 0; p < 4; ++p) {
        if (mail[p].serial == g_request_seen[p]) continue;
        g_request_seen[p] = mail[p].serial;
        if (g_request[p].kind != k_no_request)
            log_write("Menú F2: el pedido de J%d (%s) se reemplaza por uno nuevo", p + 1, request_name(g_request[p].kind));
        g_request[p] = Request{mail[p].kind, mail[p].target};
    }
    watch_kills(c, now);
    for (int p = 0; p < 4; ++p) {
        // Si el juego volvió a un checkpoint, estos momentos quedaron en el futuro y el pedido no se hacía nunca.
        if (g_last_action[p] > now) g_last_action[p] = now - k_request_spacing;
        Request& r = g_request[p];
        if (r.kind == k_no_request) continue;
        if (r.exiting_since > now) r.exiting_since = now;
        if (r.airborne_since > now) r.airborne_since = now;
        bool blocked = cinematic && r.kind != k_suicide;  // espera a que termine la cinemática; matar no espera
        if (!blocked) r.waited += step;
        if (r.waited > k_request_expiry) {
            log_write("Menú F2: el pedido de J%d (%s) no se pudo hacer en 30 s", p + 1, request_name(r.kind));
            r = {};
            continue;
        }
        if (blocked || now - g_last_action[p] < k_request_spacing) continue;
        if (p >= c.players || c.units[p] == k_none) {
            log_write("Menú F2: J%d no tiene personaje ahora (muerto o fuera de la misión)", p + 1);
            r = {};
            continue;
        }
        Result result = r.kind == k_suicide    ? kill(c, p, now)
                        : r.kind == k_reappear ? reappear(c, p)
                                               : go_to(c, p, r, now);
        if (result == k_wait) continue;
        g_last_action[p] = now;
        r = {};
    }
}

// ---- Vida de la misión ----
struct Life {
    bool running = false;
    uintptr_t halo1 = 0;
    char map[64] = {};
    int32_t ticks = 0;
    int32_t next_middle = 0;  // próxima revisión de los asientos del medio del Pelican
    bool reported = false;
} g_life;

void reset_watchers() {
    for (int p = 0; p < 4; ++p) {
        g_teleport_copy[p] = {};
        g_hold[p] = {};
        g_exit[p] = {};
        g_cryo[p] = {};
        g_map_watch[p] = {};
        g_kill[p] = {};
        g_frozen_since[p] = -1;
        g_fresh[p] = true;
    }
    for (Convoy& convoy : g_convoys) convoy = {};
    g_road = {};
    for (int& volume : g_kill_volume) volume = -1;
    for (int& volume : g_hurt_volume) volume = -1;
}

// fresh: otra misión u otra carga de halo1.dll. Si no, la misma misión volvió a su principio (al reiniciarla o al saltar
// la primera cinemática de a10): lo que se pidió sigue en pie, salvo matar (se haría en la misión reiniciada).
void start_mission(uintptr_t halo1, const char* map, int32_t ticks, bool fresh) {
    reset_watchers();
    extra_vehicles_reverted(-1);
    for (int p = 0; p < 4; ++p) {
        g_trails[p] = {};
        g_last_action[p] = -1000;
    }
    {
        std::lock_guard lock(g_mailbox_mutex);
        for (int p = 0; p < 4; ++p) {
            bool unread = g_mailbox[p].serial != g_request_seen[p];
            int kind = unread ? g_mailbox[p].kind : g_request[p].kind;
            if (kind == k_no_request || (!fresh && kind != k_suicide)) continue;
            log_write("Menú F2: el pedido pendiente de J%d se descarta (%s)", p + 1,
                      fresh ? "es de antes de esta misión" : "la misión volvió a empezar");
            g_request_seen[p] = g_mailbox[p].serial;
            g_request[p] = {};
        }
    }
    ++g_mission;
    g_life = Life{};
    g_life.running = true;
    g_life.halo1 = halo1;
    strcpy_s(g_life.map, map);
    g_life.ticks = ticks;
    g_life.next_middle = ticks + 30;
}

}  // namespace

void coop_follow_suicide(int player) {
    if (player < 1 || player > 4) return;
    std::lock_guard lock(g_mailbox_mutex);
    g_mailbox[player - 1] = Mailbox{k_suicide, -1, ++g_mailbox_serial};
}

void coop_follow_reappear(int player) {
    if (player < 1 || player > 4) return;
    std::lock_guard lock(g_mailbox_mutex);
    g_mailbox[player - 1] = Mailbox{k_reappear, -1, ++g_mailbox_serial};
}

void coop_follow_teleport(int player, int target) {
    if (player < 1 || player > 4) return;
    std::lock_guard lock(g_mailbox_mutex);
    g_mailbox[player - 1] = Mailbox{k_teleport, target - 1, ++g_mailbox_serial};
}

void coop_follow_game_tick() {
    uintptr_t halo1 = g_halo1;
    uintptr_t clock = 0;
    uint8_t initialized = 0;
    int32_t ticks = 0;
    // Solo con halo1.dll cargado (el menú de MCC también lee los mandos) y una misión en curso.
    if (!halo1 || reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll")) != halo1 ||
        !safe_read(halo1 + k_game_time_rva, &clock, sizeof(clock)) || !clock ||
        !safe_read(clock, &initialized, sizeof(initialized)) || !initialized ||
        !safe_read(clock + 0x0C, &ticks, sizeof(ticks))) {
        g_life.running = false;
        return;
    }
    char map[64] = {};
    safe_read(halo1 + k_current_map_rva, map, sizeof(map) - 1);
    int32_t step = 0;  // cuadros desde la llamada anterior
    bool fresh = !g_life.running || halo1 != g_life.halo1 || strcmp(map, g_life.map) != 0;
    if (fresh || (ticks < g_life.ticks && ticks < 60)) {
        start_mission(halo1, map, ticks, fresh);
    } else if (ticks < g_life.ticks) {
        // Volvió a un checkpoint (o se saltó una cinemática): el estado se lee de nuevo del juego, y los lugares por
        // donde se caminó después ya no valen (pueden estar detrás de puertas que volvieron a cerrarse).
        reset_watchers();
        extra_vehicles_reverted(ticks);
        for (Trail& trail : g_trails) trail = {};
        g_life.next_middle = ticks + 30;
        log_write("Misión: volvió a un punto anterior (cuadro %d -> %d)", g_life.ticks, ticks);
    } else if (ticks == g_life.ticks && g_life.reported) {
        return;  // mismo cuadro de la simulación
    } else {
        step = ticks - g_life.ticks > 30 ? 30 : ticks - g_life.ticks;
    }
    g_life.ticks = ticks;
    g_now = ticks;
    Context c;
    if (!context_read(&c)) return;
    if (!g_life.reported) {
        g_life.reported = true;
        if (c.four_starts)
            log_write("Misión: %s (%d jugadores): el mapa ya trae puntos para J3/J4, no se mueve a nadie por nuestra "
                      "cuenta", map, c.players);
        else if (c.followers)
            log_write("Misión: %s (%d jugadores): los guiones ven a J1 y J2; J3 sigue a J1 y J4 a J2", map, c.players);
        else
            log_write("Misión: %s (%d jugadores)", map, c.players);
    }
    {
        Halo1Early early;
        extra_vehicles_game_tick(halo1, c.players, ticks);
    }
    if (!expected_halo1()) return;
    bool cinematic = cinematic_in_progress(halo1);
    if (c.followers && ticks >= g_life.next_middle) {
        g_life.next_middle = ticks + 60;
        add_middle_seats(halo1);  // con la misión ya corriendo (sus tags cargados); después solo comprueba
    }
    bool held[4] = {};
    if (c.followers) run_teleport_copies(c);
    first_appearance(c);
    hold_followers(c, ticks, cinematic, held);
    check_exits(c, ticks);
    // Solo con 3 o 4 jugadores: en el tutorial de a10 (1 jugador en Normal) Master Chief espera sentado en la cápsula
    // sin cinemática.
    if (c.players >= 3 && !c.four_starts) free_from_cryo(c, ticks, cinematic);
    keep_in_map(c, ticks, cinematic);
    release_forgotten(c, ticks, cinematic, held);
    watch_absence(c, ticks);
    if (ticks % 5 == 0) find_hurt_zones(halo1, map);
    run_kill_zones(c, ticks, map, cinematic);
    run_convoys(c, ticks, cinematic);
    for (int p = 0; p < 4; ++p) {
        Unit u;
        if (read_unit(c.e, c.units[p], &u)) record_trail(p, u);
    }
    run_requests(c, ticks, step, cinematic);
}

void coop_follow_start() {
    halo1_load_subscribe(&hook_all);  // en cada carga de halo1.dll (ver halo1_load.h)
}
