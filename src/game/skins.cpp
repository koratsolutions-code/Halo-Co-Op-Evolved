#include "skins.h"
#include "halo1_load.h"
#include "halo1_players.h"
#include "log.h"
#include "video.h"

#include "../common/skins.h"

#include <windows.h>

#include <MinHook.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
#include <thread>

namespace {

constexpr uintptr_t k_tag_list_rva = 0x1C34FB0;  // puntero a la lista de tags de la misión
constexpr uintptr_t k_tag_data_rva = 0x2B22F50;  // puntero al bloque de datos de los tags (lista = bloque + 0x28)
constexpr uint32_t k_tag_base = 0x50000000;      // los punteros de 32 bits de los tags valen bloque + (p - base)
constexpr size_t k_entry_size = 0x20;
constexpr uint32_t k_bipd = 0x62697064, k_mod2 = 0x6D6F6432, k_antr = 0x616E7472;

// Búsqueda de tags del juego: rax = datos del tag cuyo índice son los 16 bits bajos (con signo) de ecx.
constexpr uintptr_t k_tag_lookup_rva = 0xA9B648;
constexpr uint8_t k_tag_lookup_bytes[] = {0x48, 0x8B, 0x05, 0x61, 0x99, 0x19, 0x01,  // mov rax,[lista]
                                          0x48, 0x0F, 0xBF, 0xD1};                   // movsx rdx,cx
constexpr size_t k_clone_size = 0x1000;  // de sobra para la definición de un biped

uintptr_t g_halo1 = 0;
std::atomic<uint16_t> g_available{0};

// Lo que lee el desvío de la búsqueda: primer índice de las copias (enorme = ninguna) y dirección de la copia de
// cada skin (0 = sin copia: la búsqueda original, que da Master Chief).
constexpr int k_clone_slots = 16;  // una por skin (la 0, Master Chief, no se usa)
static_assert(k_skin_count <= k_clone_slots, "el desvío reserva 16 copias");
volatile int64_t g_first_clone_index = 0x7FFFFFFFFFFFFFFF;
volatile uint64_t g_clone_data[k_clone_slots] = {};
// Dentro del desvío: la lista de tags con la que valen las copias (0 = ninguna). Cada carga de halo1.dll trae un
// desvío nuevo con la suya en 0.
volatile uint64_t* g_expected_list = nullptr;
// Mientras el juego crea el cuerpo de un jugador con skin: el índice de Master Chief da la copia de su skin, así el
// cuerpo nace con el modelo y las animaciones de la skin. Tiene que nacer con ella: el juego reserva el espacio de los
// huesos de un cuerpo al crearlo, y uno nacido como Chief (19 huesos) no tiene sitio para los de otro modelo (el
// marine tiene 20): T-pose al aparecer y la mano con el arma descolocada al quedarse quieto.
volatile int64_t g_override_index = 0x7FFFFFFFFFFFFFFF;
volatile uint64_t g_override_data = 0;
// Para el desvío de la aparición (se lee desde el hilo del juego).
std::atomic<int64_t> g_chief_index{-1};  // índice de tag de Master Chief en la misión cargada (-1: ninguna)
std::atomic<uint32_t> g_chief_id{0};
std::atomic<int> g_wanted[4] = {};                 // skin con la que nacerá el próximo cuerpo de cada jugador
std::atomic<uint32_t> g_fake_id[k_clone_slots] = {};  // ID de la copia de cada skin (0: sin copia)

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

bool safe_write(uintptr_t address, const void* data, size_t size) {
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &written) &&
           written == size;
}

// Desvío en código máquina al principio de la búsqueda de tags. Toca solo rax, rdx y las banderas, igual que la
// función original (así no importa qué registros den por intactos los que la llaman).
bool hook_tag_lookup() {
    uint8_t bytes[sizeof(k_tag_lookup_bytes)];
    if (!safe_read(g_halo1 + k_tag_lookup_rva, bytes, sizeof(bytes)) ||
        memcmp(bytes, k_tag_lookup_bytes, sizeof(bytes)) != 0) {
        log_write("Skins: esta versión de MCC no coincide con la esperada, skins desactivadas");
        return false;
    }
    uint8_t* stub = static_cast<uint8_t*>(VirtualAlloc(nullptr, 256, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    if (!stub) return false;
    uint8_t* p = stub;
    auto put = [&](std::initializer_list<uint8_t> list) { for (uint8_t b : list) *p++ = b; };
    auto put64 = [&](uint64_t value) { memcpy(p, &value, 8); p += 8; };
    put({0x48, 0x0F, 0xBF, 0xD1});                             // movsx rdx, cx
    put({0x48, 0xB8}); put64(uint64_t(&g_override_index));     // mov rax, &índice sustituido
    put({0x48, 0x3B, 0x10});                                   // cmp rdx, [rax]
    put({0x75, 0x0E});                                         // jne copias
    put({0x48, 0xB8}); put64(uint64_t(&g_override_data));      // mov rax, &copia que lo sustituye
    put({0x48, 0x8B, 0x00});                                   // mov rax, [rax]
    put({0xC3});                                               // ret
    // Saltos cortos hacia "original" (se completan al final).
    uint8_t* to_original[3];
    int jumps = 0;
    auto jump_to_original = [&](uint8_t opcode) { put({opcode, 0x00}); to_original[jumps++] = p - 1; };
    put({0x48, 0xB8}); put64(uint64_t(&g_first_clone_index));  // copias: mov rax, &primer índice
    put({0x48, 0x2B, 0x10});                                   // sub rdx, [rax]
    put({0x48, 0x83, 0xFA, 0x10});                             // cmp rdx, 16
    jump_to_original(0x73);                                    // jae original
    // Solo mientras el juego usa nuestra lista: si empezó a cargar otra misión, las copias ya no valen (sus
    // referencias son de la misión anterior) aunque el hilo de las skins todavía no se haya enterado.
    put({0x48, 0xB8}); put64(uint64_t(g_halo1 + k_tag_list_rva));  // mov rax, &lista del juego
    put({0x48, 0x8B, 0x00});                                       // mov rax, [rax]
    put({0x48, 0x3B, 0x05}); uint8_t* expected_disp = p; p += 4;   // cmp rax, [rip + lista esperada]
    jump_to_original(0x75);                                        // jne original
    put({0x48, 0xB8}); put64(uint64_t(&g_clone_data[0]));      // mov rax, &copias
    put({0x48, 0x8B, 0x04, 0xD0});                             // mov rax, [rax + rdx*8]
    put({0x48, 0x85, 0xC0});                                   // test rax, rax
    jump_to_original(0x74);                                    // jz original
    put({0xC3});                                               // ret
    for (int j = 0; j < jumps; ++j) *to_original[j] = uint8_t(p - (to_original[j] + 1));
    put({0xFF, 0x25, 0x00, 0x00, 0x00, 0x00});                 // original: jmp [rip]
    uint8_t* trampoline_slot = p;
    put64(0);
    // Lista esperada: la pone install_clones (0 = ninguna, nunca se entregan copias). Alineada a 8 para que el
    // hilo de las skins la cambie de una sola escritura.
    while ((p - stub) % 8) *p++ = 0xCC;
    int32_t displacement = int32_t(p - (expected_disp + 4));
    memcpy(expected_disp, &displacement, 4);
    g_expected_list = reinterpret_cast<volatile uint64_t*>(p);
    put64(0);
    void* target = reinterpret_cast<void*>(g_halo1 + k_tag_lookup_rva);
    void* trampoline = nullptr;
    MH_STATUS status = MH_CreateHook(target, stub, &trampoline);
    if (status == MH_OK) {
        uint64_t address = uint64_t(trampoline);
        memcpy(trampoline_slot, &address, 8);
        FlushInstructionCache(GetCurrentProcess(), stub, 256);
        status = MH_EnableHook(target);
    }
    if (status != MH_OK) log_write("Skins: no se pudo desviar la búsqueda de tags (%s)", MH_StatusToString(status));
    return status == MH_OK;
}

// Lista de tags de la misión cargada.
struct Tags {
    uintptr_t list = 0;
    size_t count = 0;
    uintptr_t base = 0;  // dirección = base + puntero de 32 bits
    uintptr_t at(uint32_t pointer) const { return base + (pointer - k_tag_base); }
    uintptr_t entry(size_t index) const { return list + index * k_entry_size; }
};

// Cabecera del bloque de datos de los tags (igual que en el .map): +0x00 puntero a la lista, +0x08 checksum de la
// misión, +0x0C cantidad de tags, +0x24 firma "tags". La cantidad sale de la cabecera: contar entradas hasta la
// primera con el índice fuera de orden se quedaba corto (b30: 3605 contados, 3715 en la cabecera del .map) y las
// copias de las skins usaban índices de tags reales del juego.
constexpr size_t k_header_checksum = 0x08, k_header_count = 0x0C, k_header_signature = 0x24;
constexpr uint32_t k_tags_signature = 0x74616773;  // "tags"

bool read_tags(uintptr_t list, Tags& tags) {
    uintptr_t data = read_as<uintptr_t>(g_halo1 + k_tag_data_rva);
    if (!list || !data || list != data + 0x28) return false;
    if (read_as<uint32_t>(data) != k_tag_base + 0x28 ||
        read_as<uint32_t>(data + k_header_signature) != k_tags_signature)
        return false;
    uint32_t count = read_as<uint32_t>(data + k_header_count);
    if (count == 0 || count >= 0x7FF0) return false;
    // La primera entrada tiene que estar escrita y la última, en memoria legible.
    uint32_t last = 0;
    if ((read_as<uint32_t>(list + 12, 0xFFFFFFFF) & 0xFFFF) != 0 ||
        !safe_read(list + (count - 1) * k_entry_size, &last, sizeof(last)))
        return false;
    tags.list = list;
    tags.base = data;
    tags.count = count;
    return true;
}

// Identifica la misión cargada en ese bloque (cambia si el juego carga otra en la misma memoria).
uint64_t mission_key(uintptr_t list) {
    uintptr_t data = list ? list - 0x28 : 0;
    return data ? (uint64_t(read_as<uint32_t>(data + k_header_checksum)) << 32) |
                      read_as<uint32_t>(data + k_header_count)
                : 0;
}

uintptr_t find_tag(const Tags& tags, uint32_t cls, const char* name) {
    char text[128];
    size_t length = strlen(name) + 1;
    if (length > sizeof(text)) return 0;
    for (size_t i = 0; i < tags.count; ++i) {
        uintptr_t entry = tags.entry(i);
        if (read_as<uint32_t>(entry) != cls) continue;
        if (safe_read(tags.at(read_as<uint32_t>(entry + 0x10)), text, length) && memcmp(text, name, length) == 0)
            return entry;
    }
    return 0;
}

// Referencia (clase, nombre, 0, ID) a un tag de esa clase dentro de los datos de un personaje.
uintptr_t find_reference(const Tags& tags, uintptr_t data, uint32_t cls) {
    for (size_t offset = 0; offset < 0x200; offset += 4) {
        if (read_as<uint32_t>(data + offset) != cls) continue;
        uint32_t id = read_as<uint32_t>(data + offset + 12);
        if ((id & 0xFFFF) >= tags.count) continue;
        uintptr_t entry = tags.entry(id & 0xFFFF);
        if (read_as<uint32_t>(entry) == cls && read_as<uint32_t>(entry + 12) == id) return data + offset;
    }
    return 0;
}

// Modelo y animaciones de un personaje (las dos referencias completas de 16 bytes).
struct Look {
    uint8_t model[16];
    uint8_t animations[16];
};

bool read_look(const Tags& tags, uintptr_t entry, uintptr_t* model_at, uintptr_t* animations_at, Look& look) {
    uintptr_t data = tags.at(read_as<uint32_t>(entry + 0x14));
    uintptr_t model = find_reference(tags, data, k_mod2), animations = find_reference(tags, data, k_antr);
    if (model_at) *model_at = model;
    if (animations_at) *animations_at = animations;
    return model && animations && safe_read(model, look.model, 16) && safe_read(animations, look.animations, 16);
}

// Todo lo de la misión cargada. Cuando el juego pone otra lista de tags (otra misión, reinicio) se rehace.
// Por skin hay una copia fija de la definición de Master Chief (índice de tag count + 1 + skin) con el modelo de la
// skin y unas animaciones que calzan con ese modelo (ver common/skins.h). Un cuerpo nace con la copia de la skin de
// su jugador y la conserva hasta morir: elegir otra skin cambia el próximo cuerpo, no el actual (no cabe, ver arriba).
// La lista ampliada (esas entradas apuntan a Master Chief, por si algo del juego lee la lista sin pasar por la
// búsqueda) solo se pone cuando alguien usa una skin. Nada se libera: el juego puede estar leyendo en otro hilo.
struct Mission {
    uintptr_t list = 0;  // la del juego
    size_t count = 0;
    bool ok = false;
    uint32_t chief_id = 0;
    uintptr_t chief_entry = 0, chief_data = 0;
    size_t model_offset = 0, animations_offset = 0;  // dentro de la definición
    uint16_t available = 0;
    Look looks[k_skin_count]{};
    uint64_t key = 0;        // mission_key de la lista del juego
    uintptr_t our_list = 0;  // 0 = todavía no puesta
    int wanted[4] = {};      // última skin pedida por cada jugador (para el log)
} g_mission;

uint32_t model_checksum(const Tags& tags, const Look& look) {
    uint32_t id;
    memcpy(&id, look.model + 12, 4);
    uintptr_t entry = tags.entry(id & 0xFFFF);
    return read_as<uint32_t>(tags.at(read_as<uint32_t>(entry + 0x14)) + 4);  // suma de nodos del modelo
}

// ---- Variantes del modelo (cara, brazos...) ----
// Modelo (mod2): +0xC4 bloque de regiones (0x4C cada una: nombre de 32 bytes, +0x40 bloque de variantes); variante:
// 0x58 bytes, nombre de 32 bytes que termina en "-N" (N = número de variante; las de Johnson, "-100").
// Cuerpo: +0x7A número de variante pedido (1 byte) y +0x13C la variante elegida en cada región (1 byte por región).
// Encontrado comparando los marines de a10: +0x13D (cabeza) = 1, 2, 4, 5, 6 con +0x7A = 10, 11, 12, 13, 14.
constexpr size_t k_mod2_regions = 0xC4, k_region_size = 0x4C, k_region_permutations = 0x40, k_permutation_size = 0x58;
constexpr size_t k_body_variant_number = 0x7A, k_body_regions = 0x13C;
constexpr int k_max_regions = 8;
constexpr uint8_t k_keep = 0xFF;  // esa región se queda con la variante que eligió el juego

// Por skin con variante fija (lo lee el desvío de la aparición).
volatile uint8_t g_region_variant[k_clone_slots][k_max_regions];
volatile uint8_t g_variant_number[k_clone_slots];

// Busca la variante en cada región del modelo de `look`. false si ninguna región la tiene.
bool find_variant(const Tags& tags, const Look& look, const char* prefix, uint8_t regions_out[k_max_regions],
                  uint8_t* number) {
    for (int r = 0; r < k_max_regions; ++r) regions_out[r] = k_keep;
    *number = 0;
    uint32_t model_id;
    memcpy(&model_id, look.model + 12, 4);
    uintptr_t model = tags.at(read_as<uint32_t>(tags.entry(model_id & 0xFFFF) + 0x14));
    uint32_t regions = read_as<uint32_t>(model + k_mod2_regions);
    uintptr_t region = tags.at(read_as<uint32_t>(model + k_mod2_regions + 4));
    size_t length = strlen(prefix);
    bool found = false;
    for (uint32_t r = 0; r < regions && r < uint32_t(k_max_regions); ++r, region += k_region_size) {
        uint32_t count = read_as<uint32_t>(region + k_region_permutations);
        uintptr_t permutation = tags.at(read_as<uint32_t>(region + k_region_permutations + 4));
        for (uint32_t v = 0; v < count && v < 64; ++v, permutation += k_permutation_size) {
            char name[33] = {};
            if (!safe_read(permutation, name, 32) || strncmp(name, prefix, length) != 0) continue;
            regions_out[r] = uint8_t(v);
            if (const char* dash = strrchr(name, '-')) *number = uint8_t(atoi(dash + 1));
            found = true;
            break;
        }
    }
    return found;
}

void load_mission(uintptr_t list) {
    if (g_expected_list) *g_expected_list = 0;
    g_first_clone_index = 0x7FFFFFFFFFFFFFFF;
    g_chief_index = -1;
    for (auto& data : g_clone_data) data = 0;
    for (auto& id : g_fake_id) id = 0;
    for (auto& skin : g_wanted) skin = 0;
    for (int s = 0; s < k_clone_slots; ++s) {
        for (int r = 0; r < k_max_regions; ++r) g_region_variant[s][r] = k_keep;
        g_variant_number[s] = 0;
    }
    g_mission = Mission{};
    g_mission.list = list;
    g_mission.key = mission_key(list);
    g_available = 0;
    Tags tags;
    if (!read_tags(list, tags)) return;
    Mission& m = g_mission;
    m.count = tags.count;
    uintptr_t chief = find_tag(tags, k_bipd, k_skins[0].tag);
    uintptr_t model = 0, animations = 0;
    if (!chief || !read_look(tags, chief, &model, &animations, m.looks[0])) {
        log_write("Skins: no se encontró Master Chief en esta misión");
        return;
    }
    m.chief_entry = chief;
    m.chief_id = read_as<uint32_t>(chief + 12);
    m.chief_data = tags.at(read_as<uint32_t>(chief + 0x14));
    m.model_offset = model - m.chief_data;
    m.animations_offset = animations - m.chief_data;
    // Animaciones del marine, para las skins con su mismo esqueleto.
    Look marine{};
    uintptr_t marine_entry = find_tag(tags, k_bipd, "characters\\marine\\marine");
    bool has_marine = marine_entry && read_look(tags, marine_entry, nullptr, nullptr, marine);
    uint32_t marine_checksum = has_marine ? model_checksum(tags, marine) : 0;
    m.available = 1;
    char names[512] = "";
    for (int s = 1; s < k_skin_count; ++s) {
        uintptr_t entry = find_tag(tags, k_bipd, k_skins[s].tag);
        if (!entry || !read_look(tags, entry, nullptr, nullptr, m.looks[s])) continue;
        if (k_skins[s].animations == SkinAnimations::marine) {
            if (!has_marine || model_checksum(tags, m.looks[s]) != marine_checksum) {
                log_write("Skins: %s está en la misión pero su esqueleto no es el del marine: no disponible",
                          k_skins[s].name_es);
                continue;
            }
            memcpy(m.looks[s].animations, marine.animations, 16);
        }
        if (k_skins[s].variant) {
            uint8_t regions[k_max_regions], number = 0;
            if (!find_variant(tags, m.looks[s], k_skins[s].variant, regions, &number)) {
                log_write("Skins: %s: el modelo de esta misión no tiene su variante: no disponible",
                          k_skins[s].name_es);
                continue;
            }
            for (int r = 0; r < k_max_regions; ++r) g_region_variant[s][r] = regions[r];
            g_variant_number[s] = number;
        }
        m.available |= uint16_t(1u << s);
        strncat_s(names, " ", _TRUNCATE);
        strncat_s(names, k_skins[s].name_es, _TRUNCATE);
        strncat_s(names, ",", _TRUNCATE);
    }
    m.ok = true;
    g_chief_id = m.chief_id;
    g_chief_index = int64_t(m.chief_id & 0xFFFF);
    g_available = m.available;
    size_t in_order = 0;  // solo para el log: entradas seguidas con su índice en orden
    while (in_order < tags.count && (read_as<uint32_t>(tags.entry(in_order) + 12, 0xFFFFFFFF) & 0xFFFF) == in_order)
        ++in_order;
    log_write("Skins: misión con %zu tags (%zu en orden); skins disponibles: Master Chief,%s", tags.count, in_order,
              names);
}

// Pone la lista ampliada con una copia por cada skin de la misión (la primera vez que alguien usa una skin).
bool install_clones() {
    Mission& m = g_mission;
    if (m.our_list) return true;
    size_t total = m.count + 1 + k_clone_slots;
    if (total >= 0x7FFF) return false;
    uintptr_t clones = reinterpret_cast<uintptr_t>(
        VirtualAlloc(nullptr, k_clone_slots * k_clone_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    uintptr_t list = reinterpret_cast<uintptr_t>(
        VirtualAlloc(nullptr, total * k_entry_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!clones || !list) {
        log_write("Skins: sin memoria para las copias");
        return false;
    }
    if (!safe_read(m.list, reinterpret_cast<void*>(list), m.count * k_entry_size)) return false;
    uint32_t fake_id[k_clone_slots] = {};
    for (int s = 0; s < k_clone_slots; ++s) {
        size_t index = m.count + 1 + s;
        uint32_t salt = ((m.chief_id >> 16) + uint32_t(index - (m.chief_id & 0xFFFF))) & 0xFFFF;
        fake_id[s] = (salt << 16) | uint32_t(index);
        uintptr_t entry = list + index * k_entry_size;
        if (!safe_read(m.chief_entry, reinterpret_cast<void*>(entry), k_entry_size)) return false;
        memcpy(reinterpret_cast<void*>(entry + 12), &fake_id[s], 4);  // sus datos siguen siendo los de Chief
        if (s == 0 || s >= k_skin_count || !(m.available & (1u << s))) continue;
        uintptr_t clone = clones + s * k_clone_size;
        if (!safe_read(m.chief_data, reinterpret_cast<void*>(clone), k_clone_size)) return false;
        memcpy(reinterpret_cast<void*>(clone + m.model_offset), m.looks[s].model, 16);
        memcpy(reinterpret_cast<void*>(clone + m.animations_offset), m.looks[s].animations, 16);
    }
    for (int s = 1; s < k_skin_count; ++s) {
        if (!(m.available & (1u << s))) continue;
        g_clone_data[s] = clones + s * k_clone_size;
        g_fake_id[s] = fake_id[s];
    }
    // El desvío entrega las copias que tengan dirección cuando el juego ya use esta lista.
    if (!g_expected_list) return false;
    *g_expected_list = list;
    g_first_clone_index = int64_t(m.count + 1);
    if (!safe_write(g_halo1 + k_tag_list_rva, &list, sizeof(list))) {
        *g_expected_list = 0;
        g_first_clone_index = 0x7FFFFFFFFFFFFFFF;
        log_write("Skins: no se pudo poner la lista de tags con las copias");
        return false;
    }
    m.our_list = list;
    log_write("Skins: copias listas");
    return true;
}

// Solo anota con qué skin nacerá el próximo cuerpo del jugador; el actual se queda como está.
void update_player(int player, int wanted) {
    Mission& m = g_mission;
    if (wanted <= 0 || wanted >= k_skin_count || !(m.available & (1u << wanted))) wanted = 0;  // → Master Chief
    if (wanted == m.wanted[player]) return;
    if (wanted && !install_clones()) return;
    g_wanted[player] = wanted;
    m.wanted[player] = wanted;
    log_write("Skins: J%d será %s al reaparecer", player + 1, k_skins[wanted].name_es);
}

// ---- Cuerpos que nacen con su skin ----
// halo1.dll+0xAD4184 crea el cuerpo de un jugador al aparecer o reaparecer (se encontró vigilando quién escribe el
// personaje del jugador). Uno de sus argumentos identifica al jugador: 16 bits bajos = índice 0-3 y 16 altos = la
// "sal" que está al principio de su registro.
constexpr uintptr_t k_spawn_rva = 0xAD4184;
constexpr uint8_t k_spawn_prologue[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48,
                                        0x89, 0x78, 0x20, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};

int player_of(const uint64_t* args, int count) {
    for (int i = 0; i < count; ++i) {
        uint32_t value = uint32_t(args[i]);
        int index = value & 0xFFFF;
        if (index > 3) continue;
        uintptr_t record = halo1_player_record(index);
        if (record && read_as<uint16_t>(record) == uint16_t(value >> 16)) return index;
    }
    return -1;
}

using SpawnFn = uint64_t(__fastcall*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
SpawnFn g_original_spawn = nullptr;

// Mismos 8 argumentos enteros que recibe (4 en registros, 4 en la pila) y se los pasa tal cual al original.
uint64_t __fastcall spawn_hook(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6,
                               uint64_t a7, uint64_t a8) {
    uint64_t args[4] = {a1, a2, a3, a4};
    int player = player_of(args, 4);
    int skin = player >= 0 ? g_wanted[player].load() : 0;
    uint64_t clone = skin > 0 && skin < k_clone_slots ? g_clone_data[skin] : 0;
    uint32_t fake = clone ? g_fake_id[skin].load() : 0;
    int64_t chief_index = g_chief_index;
    bool with_skin = clone && fake && chief_index >= 0;
    if (with_skin) {
        g_override_data = clone;
        g_override_index = chief_index;
    }
    uint64_t result = g_original_spawn(a1, a2, a3, a4, a5, a6, a7, a8);
    g_override_index = 0x7FFFFFFFFFFFFFFF;
    if (with_skin) {
        // El cuerpo nuevo dice "soy Master Chief": que diga la copia de su skin, así la conserva toda su vida
        // (aunque el jugador elija otra skin, que le llega al reaparecer).
        uint32_t chief = g_chief_id;
        if (uintptr_t biped = halo1_player_biped(player); biped && read_as<uint32_t>(biped) == chief) {
            safe_write(biped, &fake, 4);
            // Skin con variante fija (Johnson): su cara y sus brazos en vez de los que eligió el juego al azar.
            for (int r = 0; r < k_max_regions; ++r) {
                uint8_t variant = g_region_variant[skin][r];
                if (variant != k_keep) safe_write(biped + k_body_regions + r, &variant, 1);
            }
            if (uint8_t number = g_variant_number[skin]) safe_write(biped + k_body_variant_number, &number, 1);
        }
    }
    return result;
}

bool hook_spawn() {
    void* spawn = reinterpret_cast<void*>(g_halo1 + k_spawn_rva);
    uint8_t prologue[sizeof(k_spawn_prologue)];
    if (!safe_read(uintptr_t(spawn), prologue, sizeof(prologue)) ||
        memcmp(prologue, k_spawn_prologue, sizeof(prologue)) != 0) {
        log_write("Skins: la función de aparición no es la esperada (las skins se ponen después de aparecer)");
        return false;
    }
    MH_STATUS status = MH_CreateHook(spawn, reinterpret_cast<void*>(&spawn_hook),
                                     reinterpret_cast<void**>(&g_original_spawn));
    if (status == MH_OK) status = MH_EnableHook(spawn);
    if (status != MH_OK) log_write("Skins: no se pudo enganchar la aparición (%s)", MH_StatusToString(status));
    return status == MH_OK;
}

}  // namespace

uint16_t skins_available() { return g_available; }

bool skins_is_skin_body(uintptr_t biped) {
    if (!biped) return false;
    uint32_t id = read_as<uint32_t>(biped);
    if (!id) return false;
    for (const auto& fake : g_fake_id)
        if (fake.load() == id) return true;
    return false;
}

namespace {

// halo1.dll se carga al abrir Halo CE desde el menú de MCC y se vuelve a cargar cada vez que se empieza una misión
// desde el menú: su código vuelve a estar como en el disco y los desvíos se pierden. Se ponen otra vez en el aviso de
// carga (halo1_load.h), nunca mientras se descarga.
std::atomic<bool> g_hooked_once{false}, g_disabled{false};

void on_halo1_loaded(uintptr_t base) {
    if (g_disabled) return;
    g_halo1 = base;
    uint8_t bytes[sizeof(k_tag_lookup_bytes)];
    if (safe_read(base + k_tag_lookup_rva, bytes, sizeof(bytes)) &&
        memcmp(bytes, k_tag_lookup_bytes, sizeof(bytes)) == 0) {
        // Los de la carga anterior: MinHook los da por puestos y guarda sus trampolines.
        MH_RemoveHook(reinterpret_cast<void*>(base + k_tag_lookup_rva));
        MH_RemoveHook(reinterpret_cast<void*>(base + k_spawn_rva));
        if (!hook_tag_lookup()) {
            g_disabled = true;
            return;
        }
        hook_spawn();
        log_write(g_hooked_once ? "Skins: halo1.dll se recargó, desvíos puestos otra vez" : "Skins: listas");
        g_hooked_once = true;
    } else if (!g_hooked_once) {
        log_write("Skins: esta versión de MCC no coincide con la esperada, skins desactivadas");
        g_disabled = true;
    }
}

}  // namespace

void skins_start() {
    halo1_load_subscribe(&on_halo1_loaded);
    std::thread([] {
        ULONGLONG retry_at = 0, stable_since = 0;
        uintptr_t stable_list = 0;
        uint64_t stable_key = 0;
        while (!g_disabled) {
            Sleep(50);
            uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"halo1.dll"));
            if (!base || !g_hooked_once) {
                if (g_mission.list) load_mission(0);
                continue;
            }
            g_halo1 = base;
            uintptr_t list = read_as<uintptr_t>(g_halo1 + k_tag_list_rva);
            if (!list) {
                if (g_mission.list) load_mission(0);
                continue;
            }
            // El juego cargó (o recargó) una misión: otra lista, la suya en vez de la nuestra, u otra misión en la
            // misma memoria (cambia la cabecera). Lo viejo se olvida enseguida, pero la misión nueva se lee recién
            // cuando lleva un segundo sin cambiar (mientras carga, la cabecera y la lista pueden estar a medias).
            uintptr_t game_list = list == g_mission.our_list ? g_mission.list : list;
            uint64_t key = mission_key(game_list);
            bool changed = (list != g_mission.list && list != g_mission.our_list) ||
                           (g_mission.our_list && list == g_mission.list) || key != g_mission.key;
            ULONGLONG now = GetTickCount64();
            if (changed) {
                if (g_mission.list) load_mission(0);  // deja de entregar copias de la misión anterior
                if (game_list != stable_list || key != stable_key) {
                    stable_list = game_list;
                    stable_key = key;
                    stable_since = now;
                }
                if (now - stable_since < 1000) continue;
                load_mission(game_list);
                retry_at = now + 1000;
            } else if (!g_mission.ok && now >= retry_at) {
                load_mission(game_list);
                retry_at = now + 1000;
            }
            if (!g_mission.ok) continue;
            proto::VideoConfig config;
            bool fresh = video_config(config);  // sin Co Op Evolved Host: todos como Master Chief
            for (int p = 0; p < 4; ++p) update_player(p, fresh ? config.skins[p] : 0);
        }
    }).detach();
}
