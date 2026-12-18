#pragma once
// Lectura en vivo de los 4 jugadores locales de Halo 1 (MCC 1.3528), para los nombres y los colores. Solo lee.
// Estructuras de Halo 1 encontradas con ingeniería inversa:
//   tabla 'players' (data array, elementos de 0xC20): el registro N es el jugador local N; +0x64 = handle del biped.
//   tabla 'object' (elementos de 12 bytes): +8 = desplazamiento de los datos dentro del bloque de objetos,
//   que empieza en cabecera de 'object' + 0x38 + max*12 + 0x34.
//   biped: +0x18 posición (pies) · +0x5C centro del cuerpo · +0x210 vector de la mira (unitario).
// Hay varias copias de las tablas (estado vivo y copias de checkpoint); se usa la que el juego actualiza.
#include <cstdint>

struct Halo1Player {
    bool alive;          // false: sin personaje (muerto, reapareciendo) o tablas no encontradas
    float position[3];   // pies
    float center[3];     // centro del cuerpo
    float look[3];       // dirección de la mira
    bool seated;         // va en un vehículo (padre en +0xD8): position es relativa a él; center sigue siendo del mundo
};

void halo1_players_start();                   // hilo que localiza las tablas tras cargar cada mapa
bool halo1_players_read(Halo1Player out[4]);  // false si todavía no se encontraron las tablas
uintptr_t halo1_player_biped(int player);     // datos del biped del jugador 0..3 en la copia viva; 0 si no tiene
uintptr_t halo1_player_record(int player);    // registro del jugador 0..3 en la copia viva (0xC20 bytes); 0 si no hay
uintptr_t halo1_object(uint32_t handle);      // datos de cualquier objeto (vehículo, biped...) por su handle; 0 si no
uintptr_t halo1_object_entry(uint32_t handle);  // su entrada de 12 bytes en la tabla 'object' (+2 = marcas); 0 si no
// ¿Hay una misión cargada? Lo dice el motor (su puntero a la tabla 'players', nullptr sin misión), desde el primer
// cuadro y sin esperar a que este módulo encuentre las tablas. false en los menús de MCC y con otro halo1.dll.
bool halo1_mission_loaded();

// La búsqueda en memoria tarda varios segundos después de cargar, y los guiones suben a J1/J2 al Pelican en el
// primero. Mientras exista un Halo1Early, las funciones de arriba usan en este hilo los punteros del propio motor
// (halo1+0x1C40480 = 'players', +0x1C42248 = 'object'; nullptr sin misión), válidos desde el primer cuadro. Es
// optativo porque skins y colores cuentan con la espera: leer sus tags con la misión a medio cargar los hizo caerse.
class Halo1Early {
public:
    Halo1Early();
    ~Halo1Early();
    Halo1Early(const Halo1Early&) = delete;
    Halo1Early& operator=(const Halo1Early&) = delete;

private:
    bool before_;
};
