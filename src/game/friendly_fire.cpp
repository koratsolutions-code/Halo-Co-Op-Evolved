#include "friendly_fire.h"
#include "halo1_load.h"
#include "halo1_players.h"
#include "log.h"

#include <windows.h>

#include <MinHook.h>

#include <atomic>
#include <cstring>

namespace {

// object_cause_damage: por aquí pasa todo el daño del juego (balas, golpes, explosiones, atropellos, caídas y guiones).
// rcx datos del daño, edx objeto, r8w y r9w parte del cuerpo, y dos más en la pila. Al herir un vehículo se llama a sí
// misma con cada pasajero, así que ellos también quedan cubiertos.
constexpr uintptr_t k_cause_damage_rva = 0xB9EA28;
constexpr uint8_t k_cause_damage_bytes[] = {0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56, 0x57, 0x41,
                                            0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48};
// Datos del daño: quién lo causó. Un proyectil lleva a su dueño aunque ese jugador ya haya muerto; en un atropello, el
// motor pone a quien maneja. En el daño de los guiones y en las caídas los dos son k_none.
constexpr size_t k_damage_player_offset = 0x0C, k_damage_unit_offset = 0x10;
constexpr size_t k_player_size = 0xC20, k_player_unit_offset = 0x64;  // registro del jugador
constexpr size_t k_parent_offset = 0xD8;       // objeto que lleva a este
constexpr size_t k_driver_offset = 0x304;      // vehículo: quien lo maneja
constexpr uint32_t k_none = 0xFFFFFFFF;
constexpr uint8_t k_type_vehicle = 1;

using CauseDamageFn = void(__fastcall*)(const uint8_t*, uint32_t, uint16_t, uint16_t, uint16_t, void*);
CauseDamageFn g_original = nullptr;
std::atomic<uint8_t> g_off{0};
std::atomic<uint8_t> g_told{0};  // de quién ya se anotó el primer golpe evitado (desde el último cambio del host)

template <typename T>
T read_or(uintptr_t address, T fallback) {
    T value = fallback;
    SIZE_T read = 0;
    if (!address || !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), &value, sizeof(T), &read) ||
        read != sizeof(T))
        return fallback;
    return value;
}

// Los 4 jugadores, leídos una sola vez por golpe (en una pelea grande hay decenas de golpes por cuadro).
struct Players {
    uint16_t salt[4] = {};  // 0: no hay
    uint32_t unit[4] = {k_none, k_none, k_none, k_none};

    Players() {
        const uintptr_t first = halo1_player_record(0);
        for (int p = 0; first && p < 4; ++p) {
            const uintptr_t record = first + p * k_player_size;
            salt[p] = read_or<uint16_t>(record, 0);
            if (salt[p]) unit[p] = read_or<uint32_t>(record + k_player_unit_offset, k_none);
        }
    }

    int of_unit(uint32_t handle) const {
        for (int p = 0; handle != k_none && p < 4; ++p)
            if (unit[p] == handle) return p;
        return -1;
    }
};

// Jugador 0..3 que causó el daño; -1 si no fue un jugador.
int attacker_of(const Players& players, const uint8_t* damage) {
    uint32_t player, unit;
    memcpy(&player, damage + k_damage_player_offset, sizeof(player));
    memcpy(&unit, damage + k_damage_unit_offset, sizeof(unit));
    const uint32_t index = player & 0xFFFF;
    if (index < 4 && (player >> 16) != 0 && players.salt[index] == (player >> 16)) return int(index);
    if (unit == k_none) return -1;
    int p = players.of_unit(unit);
    if (p >= 0) return p;
    const uintptr_t entry = halo1_object_entry(unit);
    if (!entry || read_or<uint8_t>(entry + 3, 0xFF) != k_type_vehicle) return -1;
    const uintptr_t vehicle = halo1_object(unit);
    return vehicle ? players.of_unit(read_or<uint32_t>(vehicle + k_driver_offset, k_none)) : -1;
}

// Jugador 0..3 al que le pega: su cuerpo o algo que lleva encima. -1 si no es de un jugador.
int victim_of(const Players& players, uint32_t object) {
    for (int depth = 0; object != k_none && depth < 8; ++depth) {
        int p = players.of_unit(object);
        if (p >= 0) return p;
        const uintptr_t data = halo1_object(object);
        object = data ? read_or<uint32_t>(data + k_parent_offset, k_none) : k_none;
    }
    return -1;
}

void __fastcall hooked_cause_damage(const uint8_t* damage, uint32_t object, uint16_t region, uint16_t part,
                                    uint16_t material, void* extra) {
    const uint8_t off = g_off;
    if (off && damage) {
        Halo1Early early;  // las tablas del motor, desde el primer cuadro de la misión
        const Players players;
        const int attacker = attacker_of(players, damage);
        if (attacker >= 0 && (off & (1 << attacker))) {
            const int victim = victim_of(players, object);
            if (victim >= 0 && victim != attacker) {
                if (!(g_told.fetch_or(uint8_t(1 << attacker)) & (1 << attacker)))
                    log_write("Fuego amigo: J%d le pegó a J%d y no le hizo nada", attacker + 1, victim + 1);
                return;
            }
        }
    }
    g_original(damage, object, region, part, material, extra);
}

// Solo desde el aviso de carga de halo1.dll (halo1_load.h): nunca mientras se descarga.
void hook(uintptr_t halo1) {
    auto* target = reinterpret_cast<void*>(halo1 + k_cause_damage_rva);
    uint8_t current[sizeof(k_cause_damage_bytes)] = {};
    SIZE_T read = 0;
    ReadProcessMemory(GetCurrentProcess(), target, current, sizeof(current), &read);
    static uintptr_t hooked_at = 0;
    if (read == sizeof(current) && current[0] == 0xE9 && hooked_at == halo1) return;  // segundo aviso de la misma carga
    hooked_at = 0;
    if (read != sizeof(current) || memcmp(current, k_cause_damage_bytes, sizeof(current)) != 0) {
        log_write("Fuego amigo: halo1.dll no tiene el código esperado: no se puede apagar");
        return;
    }
    MH_RemoveHook(target);  // el de la carga anterior: MinHook todavía cree que existe
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&hooked_cause_damage),
                                     reinterpret_cast<void**>(&g_original));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status == MH_OK)
        hooked_at = halo1;
    else
        log_write("Fuego amigo: no se pudo desviar el daño (%s): no se puede apagar", MH_StatusToString(status));
}

}  // namespace

void friendly_fire_start() {
    halo1_load_subscribe(&hook);
}

uint8_t friendly_fire_off() {
    return g_off;
}

void friendly_fire_set_off(uint8_t off) {
    off &= 0x0F;
    const uint8_t before = g_off.exchange(off);
    if (before == off) return;
    g_told = 0;
    for (int p = 0; p < 4; ++p)
        if ((before ^ off) & (1 << p))
            log_write("Fuego amigo de J%d: %s", p + 1, off & (1 << p) ? "apagado" : "activado");
}
