#pragma once
// Fuego amigo por jugador: el host elige en el panel quién puede herir a los demás. Con el de un jugador apagado, lo que
// él dispara, lanza, golpea o atropella no les hace nada a los otros jugadores; a sí mismo, a los enemigos y a los marines,
// lo de siempre. Solo MCC Steam 1.3528: si el código no tiene los bytes esperados, no hace nada.
#include <cstdint>

void friendly_fire_start();               // después de MH_Initialize: se engancha a cada carga de halo1.dll
void friendly_fire_set_off(uint8_t off);  // desde cualquier hilo; bit 0..3: jugadores 1..4 con el fuego amigo apagado
uint8_t friendly_fire_off();              // lo último de arriba, para el menú F2 del host
