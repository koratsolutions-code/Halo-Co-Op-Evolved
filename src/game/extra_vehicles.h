#pragma once
// Vehículos extra para 3 y 4 jugadores, sin tocar los mapas: copias de los vehículos que pone la misión.
// - Halo (a30): cuando el guion suelta el primer Warthog ("jeep") de la nave, con 4 jugadores aparece otro a su lado.
// - Two Betrayals (c40): cada vez que la misión deja sus dos Banshees (cinco lugares), uno más por cada jugador extra (1
//   con 3 jugadores, 2 con 4), cerca de los originales.
#include <cstdint>

void extra_vehicles_game_tick(uintptr_t halo1, int players, int32_t tick);  // hilo del juego, en cada cuadro
void extra_vehicles_on_script_exit(uintptr_t halo1, uint32_t unit);  // hilo del juego: un guion bajó a una unidad
void extra_vehicles_reverted(int32_t tick);  // hilo del juego: la misión volvió a ese cuadro (-1: empezó)
