#pragma once
// J3 y J4 en la campaña de Halo 1. Los guiones de las misiones solo conocen a (player0) y (player1): los dos primeros
// de la lista (players). El motor arma esa lista al revés y con J3/J4 adentro (con 4 jugadores, player0 era J4 y
// player1 era J3). Este módulo, sin tocar los mapas:
// - Con 3 o más jugadores en un mapa original (2 puntos de inicio) da vuelta esa lista: player0 = J1, player1 = J2.
// - Copia a J3 lo que un guion le hace a J1, y a J4 lo de J2: object_teleport (van a su lado), object_set_facing,
//   unit_suspended, unit_enter_vehicle (el asiento de al lado), unit_exit_vehicle y player_add_equipment.
// - Si el motor crea a J3/J4 lejos de su compañero (en un punto de inicio libre), esperan congelados y van a su lado.
// - Vigila las bajadas de vehículo que piden los guiones y a quien queda fuera del mapa fuera de una cinemática.
// - Cuando el juego cambia de zona y baja a alguien de su vehículo, le lleva el vehículo y lo vuelve a sentar.
// - Los guiones que esperan a todos no esperan a un amigo que se desconectó.
// - Las caídas mortales de The Library y Two Betrayals matan a quien cae.
// - Hace los pedidos del menú F2.
// En los mapas con 4 puntos de inicio (mods), sus guiones ya manejan a J3/J4: ahí no se mueve a nadie.

#include <cstdint>

void coop_follow_start();      // después de MH_Initialize: se engancha a cada carga de halo1.dll
void coop_follow_game_tick();  // antes de cada cuadro de la simulación, desde el hilo del juego (local_players.cpp)

// Menú F2 (host y amigos). Desde cualquier hilo: se hace en el hilo del juego. player y target son 1..4. Un pedido
// nuevo de un jugador reemplaza al que tenía pendiente; vence a los 30 s de juego (sin contar las cinemáticas). Matar
// funciona también durante una cinemática; ir junto a otro y reaparecer esperan a que termine. Nada con otra versión de
// halo1.dll.
void coop_follow_suicide(int player);               // lo mata aunque esté sentado, congelado o fuera del mapa
void coop_follow_teleport(int player, int target);  // junto a target (en su vehículo si va sentado y hay lugar)
// Lo vuelve a meter en el mapa (si quedó "fuera del mapa": invisible para los demás y sin recibir daño).
void coop_follow_reappear(int player);
