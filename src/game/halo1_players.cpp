#include "halo1_players.h"
#include "log.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t k_signature = 0x64407440;  // 'd@t@' leído como entero: firma de las data arrays de Halo
constexpr size_t k_signature_offset = 0x28;
constexpr uintptr_t k_player_count_rva = 0x1B7B910;  // cantidad de jugadores locales en halo1.dll
// Punteros del motor a las cabeceras de las tablas vivas (los usa, por ejemplo, object_teleport).
constexpr uintptr_t k_players_pointer_rva = 0x1C40480, k_objects_pointer_rva = 0x1C42248;
constexpr uint32_t k_halo1_timestamp = 0x68A0E4CF;  // cabecera PE del halo1.dll de MCC 1.3528, el de esos punteros

// Lectura segura (no se cae si la página no es legible).
bool safe_read(uintptr_t address, void* out, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), out, size, &read) &&
           read == size;
}

template <typename T>
T read_as(uintptr_t address, T fallback = T{}) {
    T value = fallback;
    safe_read(address, &value, sizeof(T));
    return value;
}

struct Tables {
    uintptr_t players_header = 0, players_data = 0, objects_header = 0, objects_data = 0, pool = 0;
    int16_t player_size = 0;
};

std::mutex g_mutex;
Tables g_tables;  // copia viva (players_header == 0: no encontrada)

bool header_valid(uintptr_t header, const char* name) {
    char text[32] = {};
    return read_as<uint32_t>(header + k_signature_offset) == k_signature && safe_read(header, text, sizeof(text)) &&
           strncmp(text, name, 32) == 0;
}

Tables tables_from(uintptr_t players_header, uintptr_t objects_header) {
    Tables t;
    t.players_header = players_header;
    t.players_data = players_header + read_as<uint32_t>(players_header + 0x34);
    t.player_size = read_as<int16_t>(players_header + 0x22);
    t.objects_header = objects_header;
    t.objects_data = objects_header + read_as<uint32_t>(objects_header + 0x34);
    t.pool = objects_header + 0x38 + size_t(read_as<int16_t>(objects_header + 0x20)) * 12 + 0x34;
    return t;
}

// Las tablas según el motor. Con otra versión de halo1.dll los nombres no coinciden y queda vacío.
Tables engine_tables() {
    uintptr_t halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
    if (!halo1) return {};
    uintptr_t players = read_as<uintptr_t>(halo1 + k_players_pointer_rva);
    uintptr_t objects = read_as<uintptr_t>(halo1 + k_objects_pointer_rva);
    if (!players || !objects || !header_valid(players, "players") || !header_valid(objects, "object")) return {};
    return tables_from(players, objects);
}

// true si el halo1.dll cargado no es el de esos punteros: solo entonces hay que buscar las tablas recorriendo la
// memoria. Con el esperado, si el motor no las tiene es que no hay misión. (false también si no se pudo leer.)
bool other_halo1() {
    uintptr_t halo1 = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    return halo1 && safe_read(halo1, &dos, sizeof(dos)) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
           safe_read(halo1 + dos.e_lfanew, &nt, sizeof(nt)) && nt.Signature == IMAGE_NT_SIGNATURE &&
           nt.FileHeader.TimeDateStamp != k_halo1_timestamp;
}

thread_local bool g_early = false;  // ver Halo1Early

Tables current_tables() {
    if (g_early) {
        Tables t = engine_tables();
        if (t.players_header) return t;
    }
    std::lock_guard lock(g_mutex);
    return g_tables;
}

// Recorre la memoria buscando data arrays 'players' y 'object' (misma reserva de memoria = misma copia).
std::vector<Tables> find_copies() {
    struct Found {
        uintptr_t header;
        bool players;
    };
    std::vector<Found> found;
    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t address = 0;
    // Se lee por bloques: un búfer del tamaño de la región entera (hasta 1 GB) podía no caber en la memoria. Cada
    // bloque repite los últimos k_signature_offset bytes del anterior: así el nombre de una tabla y su firma quedan
    // siempre en el mismo bloque y ninguna cabecera se encuentra dos veces.
    constexpr size_t k_block = 4 << 20;
    std::vector<uint8_t> buffer(k_signature_offset + k_block);
    while (VirtualQuery(reinterpret_cast<void*>(address), &mbi, sizeof(mbi))) {
        uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
                        (mbi.Protect & PAGE_READWRITE);  // el estado del juego siempre es escribible
        if (readable && mbi.RegionSize < (1ull << 30)) {
            for (size_t start = 0; start < mbi.RegionSize; start += k_block) {
                const size_t from = start ? start - k_signature_offset : 0;  // con lo que se repite del anterior
                const size_t size = std::min(start + k_block, size_t(mbi.RegionSize)) - from;
                if (!safe_read(base + from, buffer.data(), size)) continue;
                for (size_t i = k_signature_offset; i + 4 <= size; i += 4) {
                    uint32_t value;
                    memcpy(&value, &buffer[i], 4);
                    if (value != k_signature) continue;
                    const char* name = reinterpret_cast<const char*>(&buffer[i - k_signature_offset]);
                    bool players = strncmp(name, "players", 32) == 0;
                    if (players || strncmp(name, "object", 32) == 0)
                        found.push_back({base + from + i - k_signature_offset, players});
                }
            }
        }
        address = base + mbi.RegionSize;
        if (address < base) break;
    }

    auto allocation_of = [](uintptr_t a) {
        MEMORY_BASIC_INFORMATION m{};
        VirtualQuery(reinterpret_cast<void*>(a), &m, sizeof(m));
        return reinterpret_cast<uintptr_t>(m.AllocationBase);
    };
    std::vector<Tables> copies;
    for (const auto& p : found) {
        if (!p.players) continue;
        for (const auto& o : found) {
            if (o.players || allocation_of(o.header) != allocation_of(p.header)) continue;
            copies.push_back(tables_from(p.header, o.header));
        }
    }
    return copies;
}

// La copia viva es la que el juego actualiza: el contador en +0x74 del registro del jugador 1 avanza.
bool pick_live(const std::vector<Tables>& copies, Tables* out) {
    std::vector<uint32_t> before;
    for (const auto& c : copies) before.push_back(read_as<uint32_t>(c.players_data + 0x74));
    Sleep(500);
    for (size_t i = 0; i < copies.size(); ++i) {
        if (read_as<uint32_t>(copies[i].players_data + 0x74) != before[i]) {
            *out = copies[i];
            return true;
        }
    }
    return false;
}

// Lo mismo para unas tablas ya elegidas: ¿el juego las está actualizando ahora? (No mientras carga ni en pausa.)
bool advancing(const Tables& t) {
    uint32_t before = read_as<uint32_t>(t.players_data + 0x74);
    Sleep(500);
    return read_as<uint32_t>(t.players_data + 0x74) != before;
}

uintptr_t object_entry(const Tables& t, uint32_t handle) {
    if (!t.objects_header || handle == 0xFFFFFFFF) return 0;
    uintptr_t entry = t.objects_data + size_t(handle & 0xFFFF) * 12;
    return read_as<uint16_t>(entry) == (handle >> 16) ? entry : 0;
}

uintptr_t object_address(const Tables& t, uint32_t handle) {
    if (!t.objects_header || handle == 0xFFFFFFFF) return 0;
    uint8_t entry[12];
    if (!safe_read(t.objects_data + size_t(handle & 0xFFFF) * 12, entry, 12)) return 0;
    uint16_t salt;
    uint32_t offset;
    memcpy(&salt, entry, 2);
    memcpy(&offset, entry + 8, 4);
    return salt == (handle >> 16) ? t.pool + offset : 0;
}

uintptr_t biped_address(const Tables& t, int p) {
    if (!t.players_header) return 0;
    return object_address(t, read_as<uint32_t>(t.players_data + size_t(p) * size_t(t.player_size) + 0x64, 0xFFFFFFFF));
}

}  // namespace

void halo1_players_start() {
    std::thread([] {
        int16_t last_count = -1;
        bool rescan = true;
        while (true) {
            Sleep(1000);
            HMODULE halo1 = GetModuleHandleW(L"halo1.dll");
            int16_t count = halo1 ? read_as<int16_t>(reinterpret_cast<uintptr_t>(halo1) + k_player_count_rva, -1) : -1;
            if (count != last_count) {  // cambió la partida (mapa nuevo, otra cantidad de jugadores)
                last_count = count;
                rescan = true;
            }
            {
                std::lock_guard lock(g_mutex);
                if (g_tables.players_header && (!header_valid(g_tables.players_header, "players") ||
                                                !header_valid(g_tables.objects_header, "object"))) {
                    g_tables = {};
                    rescan = true;
                }
            }
            if (!rescan || count < 1) continue;
            Sleep(2000);  // dejar que el mapa termine de cargar
            // Las tablas las da el motor, sin recorrer la memoria. Si no las tiene es que no hay misión (la cantidad de
            // jugadores vale 1 desde que halo1.dll se carga) y no hay nada que buscar: antes, ahí y con el juego en
            // pausa, la memoria entera se recorría una y otra vez. Solo se recorre con otro halo1.dll, donde esos
            // punteros no valen.
            Tables live = engine_tables();
            size_t scanned = 0;  // copias encontradas recorriendo la memoria (0: las dio el motor)
            if (live.players_header) {
                if (!advancing(live)) continue;
            } else {
                if (!other_halo1()) continue;
                try {
                    std::vector<Tables> copies = find_copies();
                    scanned = copies.size();
                    if (copies.empty() || !pick_live(copies, &live)) continue;
                } catch (const std::bad_alloc&) {
                    // Sin memoria para buscar: no es motivo para cerrar el juego. Se intenta en la próxima vuelta.
                    static bool logged = false;
                    if (!logged) log_write("Nombres: no hay memoria para buscar a los jugadores, se reintenta");
                    logged = true;
                    continue;
                }
            }
            // Recorrer la memoria tardaba varios segundos, y skins y colores cuentan con esa espera (ver Halo1Early:
            // con la misión a medio cargar se caían). Las tablas del motor llegan enseguida, así que se espera aquí y
            // se publican solo si después siguen siendo válidas y el juego las sigue actualizando.
            Sleep(2500);
            if (!header_valid(live.players_header, "players") || !header_valid(live.objects_header, "object") ||
                !advancing(live))
                continue;
            std::lock_guard lock(g_mutex);
            g_tables = live;
            rescan = false;
            if (scanned)
                log_write("Nombres: jugadores de Halo 1 encontrados (%zu copias de las tablas, buscadas en la memoria)",
                          scanned);
            else
                log_write("Nombres: jugadores de Halo 1 encontrados (las tablas del motor)");
        }
    }).detach();
}

Halo1Early::Halo1Early() : before_(g_early) { g_early = true; }
Halo1Early::~Halo1Early() { g_early = before_; }

bool halo1_mission_loaded() {
    return engine_tables().players_header != 0;
}

uintptr_t halo1_player_biped(int player) {
    return player >= 0 && player < 4 ? biped_address(current_tables(), player) : 0;
}

uintptr_t halo1_object(uint32_t handle) {
    return object_address(current_tables(), handle);
}

uintptr_t halo1_object_entry(uint32_t handle) {
    return object_entry(current_tables(), handle);
}

uintptr_t halo1_player_record(int player) {
    Tables t = current_tables();
    if (!t.players_header || player < 0 || player > 3) return 0;
    return t.players_data + size_t(player) * size_t(t.player_size);
}

bool halo1_players_read(Halo1Player out[4]) {
    Tables t = current_tables();
    if (!t.players_header) return false;
    for (int p = 0; p < 4; ++p) {
        Halo1Player& player = out[p];
        player = {};
        uintptr_t biped = biped_address(t, p);
        if (!biped) continue;
        if (!safe_read(biped + 0x18, player.position, 12) || !safe_read(biped + 0x5C, player.center, 12) ||
            !safe_read(biped + 0x210, player.look, 12))
            continue;
        player.seated = read_as<uint32_t>(biped + 0xD8, 0xFFFFFFFF) != 0xFFFFFFFF;
        float length = std::sqrt(player.look[0] * player.look[0] + player.look[1] * player.look[1] +
                                 player.look[2] * player.look[2]);
        player.alive = std::isfinite(player.position[0]) && length > 0.9f && length < 1.1f;
    }
    return true;
}
