#include "aim.h"
#include "cinematic.h"
#include "halo1_load.h"
#include "halo1_players.h"
#include "log.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <thread>

namespace {

constexpr size_t k_stride = 0x58;
constexpr float k_two_pi = 6.2831853f;
constexpr float k_max_pitch = 1.4835f;  // 85°, como el límite de Halo

std::mutex g_mutex;
uintptr_t g_cameras = 0;  // cámara de J1 (las demás cada k_stride); 0: sin encontrar
int g_pointer = -1;       // qué entrada de k_camera_pointers dio g_cameras (-1: se encontraron buscando)
// Dónde estaban la última vez: al empezar la misión el juego mueve la cámara un rato (la cápsula) y dejan de
// coincidir, pero después vuelven a estar ahí. Con g_mutex, como las dos de arriba.
uintptr_t g_last_known = 0;
std::atomic<unsigned> g_loads{0};  // cargas de halo1.dll: lo encontrado antes de una carga no vale después
std::atomic<bool> g_ready{false};

bool safe_read(uintptr_t address, void* out, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &read) &&
           read == size;
}

bool safe_write(uintptr_t address, const void* data, size_t size) {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &written) &&
           written == size;
}

void look_to_angles(const float look[3], float* yaw, float* pitch) {
    *yaw = std::atan2(look[1], look[0]);
    if (*yaw < 0) *yaw += k_two_pi;
    *pitch = std::asin(std::clamp(look[2], -1.0f, 1.0f));
}

float yaw_distance(float a, float b) {
    float d = std::fmod(std::fabs(a - b), k_two_pi);
    return std::min(d, k_two_pi - d);
}

// ¿Las cámaras de los jugadores vivos coinciden con su mira (J1 cuenta solo si coincide)? Para encontrarlas hacen falta al menos
// dos, para no confundirse con otro par de floats parecido; para seguir usándolas basta uno (con 2 jugadores, si
// uno muere solo queda el otro). J1 (el host) suele estar moviendo el mouse y la mira de su biped va un poco atrás
// de su cámara: se compara con un margen más amplio (host_tolerance).
bool cameras_match(uintptr_t cameras, const Halo1Player players[4], float tolerance, int needed,
                   float host_tolerance = -1) {
    if (host_tolerance < 0) host_tolerance = tolerance;
    int checked = 0;
    for (int p = 0; p < 4; ++p) {
        if (!players[p].alive) continue;
        float yaw, pitch, camera[2];
        look_to_angles(players[p].look, &yaw, &pitch);
        float limit = p == 0 ? host_tolerance : tolerance;
        bool match = safe_read(cameras + p * k_stride, camera, 8) && std::isfinite(camera[0]) &&
                     yaw_distance(camera[0], yaw) <= limit && std::fabs(camera[1] - pitch) <= limit;
        if (!match && p == 0) continue;  // J1 suma si coincide, pero no descarta (su cámara no está confirmada)
        if (!match) return false;
        ++checked;
    }
    return checked >= needed;
}

// Recorre la memoria buscando las cámaras. Recorrerla tarda: la mira de los jugadores se vuelve a leer justo antes
// de cada bloque, así los valores se comparan casi en el mismo instante aunque estén moviendo la mira.
// Se lee en bloques de 16 MB: reservar de una vez una región entera (hasta 1 GB) podía fallar y, como en este hilo
// nadie atrapa ese error, cerraba MCC. Además, si una página no se puede leer solo se pierde su bloque.
uintptr_t find_cameras() {
    constexpr float k_tolerance = 0.01f;
    constexpr size_t k_block = size_t(16) << 20;
    // Cada bloque empieza en el último float del anterior: el par (giro, altura) que cae justo en el corte no se
    // pierde.
    constexpr size_t k_overlap = sizeof(float);
    std::unique_ptr<float[]> values(new (std::nothrow) float[k_block / sizeof(float)]);
    if (!values) return 0;  // sin memoria ahora: se vuelve a intentar en la próxima búsqueda
    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t address = 0;
    Halo1Player players[4];
    while (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi))) {
        uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        bool writable = mbi.State == MEM_COMMIT && mbi.Type != MEM_MAPPED &&
                        !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
                        (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE));
        if (writable && mbi.RegionSize < (1ull << 30)) {
            for (size_t offset = 0; offset + k_overlap < mbi.RegionSize; offset += k_block - k_overlap) {
                size_t size = std::min(k_block, mbi.RegionSize - offset);
                if (!halo1_players_read(players)) return 0;
                int first = -1;
                float yaw = 0, pitch = 0;
                for (int p = 1; p < 4 && first < 0; ++p)
                    if (players[p].alive) {
                        first = p;
                        look_to_angles(players[p].look, &yaw, &pitch);
                    }
                if (first < 0) return 0;
                if (!safe_read(base + offset, values.get(), size)) continue;
                size_t count = size / sizeof(float);
                for (size_t i = 0; i + 1 < count; ++i) {
                    if (std::fabs(values[i + 1] - pitch) >= k_tolerance) continue;
                    if (std::fabs(values[i] - yaw) >= k_tolerance) continue;
                    uintptr_t at = base + offset + i * 4;
                    if (at < first * k_stride) continue;
                    uintptr_t cameras = at - first * k_stride;
                    if (cameras_match(cameras, players, k_tolerance, 2, 0.15f)) return cameras;
                }
            }
        }
        address = base + mbi.RegionSize;
        if (address < base) break;
    }
    return 0;
}

// Dónde las tiene halo1.dll (MCC Steam 1.3528): las cámaras están en el bloque del estado del juego, y halo1.dll
// guarda punteros fijos hacia ellas. Se comprueba que coincidan con la mira antes de usarlas; si no, se buscan.
struct CameraPointer {
    uintptr_t rva;      // dónde está el puntero en halo1.dll
    uintptr_t offset;   // cámaras = puntero + offset
};
constexpr CameraPointer k_camera_pointers[] = {
    {0x1C403B8, 0x124},     // la estructura que contiene las cámaras
    {0x2B259C0, 0x35D4A0},  // el principio del bloque del estado del juego
};

// *index: qué entrada las dio.
uintptr_t cameras_from_pointers(const Halo1Player players[4], int* index) {
    auto halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
    if (!halo1) return 0;
    for (const CameraPointer& pointer : k_camera_pointers) {
        uintptr_t base = 0;
        if (!safe_read(halo1 + pointer.rva, &base, sizeof(base)) || !base) continue;
        if (cameras_match(base + pointer.offset, players, 0.05f, 1, 0.3f)) {
            *index = int(&pointer - k_camera_pointers);
            return base + pointer.offset;
        }
    }
    return 0;
}

// Con g_mutex. ¿g_cameras sigue siendo de la partida en curso? halo1.dll tiene que seguir cargado y, si la dirección
// salió de un puntero del motor, ese puntero tiene que seguir dándola: el motor pone en nullptr el de la primera
// entrada al descartar a los jugadores (+0x901A5, +0xAAEBE5, +0xACF390) y cada carga de halo1.dll los trae en cero.
// halo1: la base de halo1.dll, pedida antes de tomar g_mutex (0 si no está cargado).
bool cameras_current(uintptr_t halo1) {
    if (!halo1) return false;
    if (g_pointer < 0) return true;  // se encontraron buscando: no hay puntero con el que comparar
    const CameraPointer& pointer = k_camera_pointers[g_pointer];
    uintptr_t base = 0;
    return safe_read(halo1 + pointer.rva, &base, sizeof(base)) && base && base + pointer.offset == g_cameras;
}

// Con g_mutex. Sin cámaras aim_ready() da false y el programa del amigo vuelve solo al stick.
void release_cameras() {
    g_cameras = 0;
    g_pointer = -1;
    g_ready = false;
}

// Cada carga de halo1.dll trae otro estado del juego: la dirección de la partida anterior ya no vale, tampoco como
// "donde estaban la última vez" ni lo que el hilo esté buscando en ese momento (g_loads).
void on_halo1_loaded(uintptr_t) {
    std::lock_guard lock(g_mutex);
    release_cameras();
    g_last_known = 0;
    ++g_loads;
}

}  // namespace

void aim_start() {
    halo1_load_subscribe(&on_halo1_loaded);
    std::thread([] {
        int misses = 0;
        ULONGLONG next_search = 0;
        while (true) {
            Sleep(g_ready ? 1000 : 200);  // sin cámaras se mira seguido: la mira directa empieza apenas se puede
            unsigned loads = g_loads;  // antes de leer nada: ver abajo, al guardar lo encontrado
            Halo1Player players[4];
            bool have_players = halo1_players_read(players);
            auto halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
            uintptr_t cameras, last_known;
            bool released = false;
            {
                std::lock_guard lock(g_mutex);
                // Sin las tablas de jugadores ya no hay misión (solo se vacían cuando sus cabeceras dejan de valer), y
                // si el puntero del motor ya no da esa dirección, la partida terminó o empezó otra: se sueltan
                // enseguida, sin contar fallas. También durante una cinemática (la de apertura de la misión
                // siguiente): si no, aim_apply seguía escribiendo en la dirección vieja y el amigo no podía mirar ni
                // con el mouse ni con el stick.
                if (g_cameras && (!have_players || !cameras_current(halo1))) {
                    release_cameras();
                    g_last_known = 0;  // la partida de esas direcciones ya no existe: no "vuelven a estar ahí"
                    released = true;
                }
                cameras = g_cameras;
                last_known = g_last_known;
            }
            if (released) {
                misses = 0;
                log_write("Mira directa: la partida terminó o cambió, se sueltan las cámaras");
            }
            if (!have_players) continue;
            if (cameras) {
                // En las cinemáticas la cámara la mueve el juego: no cuenta como falla.
                if (cinematic_now()) {
                    misses = 0;
                    continue;
                }
                // Al girar rápido la mira del biped va un poco atrás de la cámara: margen amplio y varias fallas
                // seguidas antes de soltarlas (otro nivel, reaparecer, volver al menú).
                misses = cameras_match(cameras, players, 0.3f, 1) ? 0 : misses + 1;
                if (misses < 3) continue;
                std::lock_guard lock(g_mutex);
                if (g_cameras != cameras) continue;  // mientras tanto ya las soltó aim_apply o una carga de halo1.dll
                release_cameras();
                g_last_known = cameras;
                log_write("Mira directa: las cámaras ya no coinciden, se vuelven a buscar");
                continue;
            }
            // Primero los punteros de halo1.dll y donde estaban (casi gratis); la búsqueda completa recorre la
            // memoria y va cada 3 s.
            int index = -1;
            if (uintptr_t found = cameras_from_pointers(players, &index)) {
                cameras = found;
            } else if (last_known && cameras_match(last_known, players, 0.05f, 1)) {
                cameras = last_known;
            } else {
                if (GetTickCount64() < next_search) continue;
                cameras = find_cameras();
                if (!cameras) {
                    next_search = GetTickCount64() + 3000;
                    continue;
                }
            }
            misses = 0;
            std::lock_guard lock(g_mutex);
            // halo1.dll se volvió a cargar mientras se buscaba: lo encontrado puede ser de la partida anterior.
            if (loads != g_loads) continue;
            g_cameras = cameras;
            g_pointer = index;
            g_ready = true;
            log_write("Mira directa: cámaras de los jugadores encontradas%s", index >= 0 ? "" : " (buscándolas)");
        }
    }).detach();
}

bool aim_ready() {
    return g_ready;
}

void aim_apply(int player, float yaw, float pitch) {
    if (player < 2 || player > 4 || !std::isfinite(yaw) || !std::isfinite(pitch)) return;
    if (!g_ready) return;  // sin cámaras no hay nada que girar (g_ready solo es true con g_cameras puesta)
    auto halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));  // antes de tomar g_mutex
    std::lock_guard lock(g_mutex);
    if (!g_cameras) return;
    // La misión pudo terminar después de la última vuelta del hilo (que mira una vez por segundo): no se escribe en
    // la dirección de una partida que ya no existe, donde ahora puede haber cualquier otra cosa.
    if (!cameras_current(halo1)) {
        release_cameras();
        g_last_known = 0;
        log_write("Mira directa: la partida terminó, se sueltan las cámaras");
        return;
    }
    uintptr_t at = g_cameras + (player - 1) * k_stride;
    float camera[2];
    if (!safe_read(at, camera, 8) || !std::isfinite(camera[0]) || !std::isfinite(camera[1])) return;
    camera[0] = std::fmod(camera[0] + yaw, k_two_pi);
    if (camera[0] < 0) camera[0] += k_two_pi;
    camera[1] = std::clamp(camera[1] + pitch, -k_max_pitch, k_max_pitch);
    safe_write(at, camera, 8);
}
