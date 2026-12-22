#include "armor_colors.h"
#include "halo1_players.h"
#include "log.h"
#include "skins.h"
#include "video.h"

#include "../common/armor_colors.h"

#include <windows.h>

#include <cstring>
#include <thread>

namespace {

constexpr uintptr_t k_change_colors = 0x174;
constexpr size_t k_change_colors_size = 4 * 3 * sizeof(float);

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

// Lo que se le pintó a cada jugador, para devolver el color original si vuelve a "por defecto".
struct Painted {
    uintptr_t biped = 0;
    uint32_t color = 0;
    uint8_t original[k_change_colors_size] = {};
    bool told = false;  // ya se anotó en el registro que este cuerpo volvió pintado de un punto de control
};

// Los últimos colores propios del juego que se le vieron a cada jugador. Van fuera de Painted porque tienen que durar
// más que el cuerpo: un punto de control guarda el cuerpo como esté, y si se guardó pintado, al volver a él ya no se
// le pueden leer los originales.
struct Clean {
    bool have = false;
    uint8_t colors[k_change_colors_size] = {};
};

// ¿Esos 4 colores los pintó el mod? El mod pone los cuatro iguales, pero a Master Chief el motor le vuelve a calcular
// los dos primeros en cada tic (su tag los ata a funciones del objeto: halo1.dll +0xB3B80C), así que lo que dura es
// que el tercero y el cuarto sean iguales. El juego nunca los deja así: al crear el cuerpo pone en el tercero el verde
// oliva del tag y en el cuarto el color del jugador, que sale de una lista de 18 donde ese verde no está (+0xAD4184,
// +0xB3B004, +0xB54D68; el tag es igual en las diez misiones).
bool painted_by_mod(const void* colors) {
    auto third = static_cast<const uint8_t*>(colors) + 2 * 3 * sizeof(float);
    return memcmp(third, third + 3 * sizeof(float), 3 * sizeof(float)) == 0;
}

// El motor cambia los cuerpos de lugar en la memoria: justo antes de escribir se mira que ahí siga el de este jugador, o
// el color podía caer en el de otro.
bool write_colors(int player, uintptr_t biped, const void* colors) {
    return halo1_player_biped(player) == biped && safe_write(biped + k_change_colors, colors, k_change_colors_size);
}

void update(Painted& painted, Clean& clean, int player, uint32_t color) {
    uintptr_t biped = halo1_player_biped(player);
    // Las skins conservan sus colores: el de armadura es solo para Master Chief (si alcanzó a pintarse antes de que
    // el cuerpo pasara a ser la skin, se devuelve el original).
    bool skin = skins_is_skin_body(biped);
    if (biped != painted.biped) {  // personaje nuevo (o ninguno): sus colores son los originales
        painted = Painted{};
        if (!biped || !safe_read(biped + k_change_colors, painted.original, sizeof(painted.original))) return;
        painted.biped = biped;
        // ...salvo que vuelva de un punto de control que se guardó con el cuerpo pintado (basta con morir y volver
        // a él): entonces los originales son los últimos colores propios que se le vieron a este jugador. Los de
        // una skin no se guardan ni se cambian.
        if (!skin) {
            if (!painted_by_mod(painted.original)) {
                memcpy(clean.colors, painted.original, sizeof(clean.colors));
                clean.have = true;
            } else if (clean.have) {
                memcpy(painted.original, clean.colors, sizeof(painted.original));
            }
        }
    }
    if (!biped) return;
    if (skin) color = 0;
    float wanted[12];
    if (!armor_change_colors(color, double(GetTickCount64()) / 1000.0, wanted)) {
        // "Por defecto" con un cuerpo que volvió pintado de un punto de control: aquí no consta que se pintó (color
        // 0) y puede haber vuelto a la misma dirección, sin pasar por "personaje nuevo". Si está pintado y los
        // originales que se conocen no lo están, también se le devuelven.
        bool restore = painted.color != 0;
        float current[12];
        if (!restore && !skin && !painted_by_mod(painted.original) &&
            safe_read(biped + k_change_colors, current, sizeof(current)) && painted_by_mod(current)) {
            restore = true;
            if (!painted.told) log_write("Colores: jugador %d volvió pintado, se devuelve su color", player + 1);
            painted.told = true;
        }
        if (restore) write_colors(player, biped, painted.original);
        painted.color = 0;
        return;
    }
    // Los 4 colores con el elegido (así lo confirmó la prueba en el juego). Se reescribe solo si cambió.
    float current[12];
    if (!safe_read(biped + k_change_colors, current, sizeof(current))) return;
    if (memcmp(current, wanted, sizeof(wanted)) != 0 && write_colors(player, biped, wanted)) {
        if (painted.color != color) log_write("Colores: jugador %d de %08X", player + 1, color);
    }
    painted.color = color;
}

}  // namespace

void armor_colors_start() {
    std::thread([] {
        Painted painted[4];
        Clean clean[4];
        while (true) {
            Sleep(50);  // el arcoíris animado cambia de tono en cada vuelta
            proto::VideoConfig config;
            bool fresh = video_config(config);  // sin Co Op Evolved Host: se devuelven los colores originales
            for (int p = 0; p < 4; ++p) update(painted[p], clean[p], p, fresh ? config.armor_colors[p] : 0);
        }
    }).detach();
}
