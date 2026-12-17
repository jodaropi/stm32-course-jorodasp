/*
 * Core/common/game_io.h
 * Controlador de los 4 LEDs (PC6, PC8, PC9, PA6) y los 4 interruptores
 * (PB12, PA11, PA12, PC5) con antirrebote por software y cola de eventos.
 */
#ifndef _GAME_IO_H_
#define _GAME_IO_H_

#include <stdbool.h>
#include <stdint.h>

#define GAME_IO_NUM_CHANNELS 4U

/* Modo de deteccion de los 4 interruptores: pulsador (flanco activo bajo) o palanca (cualquier cambio). */
typedef enum {
    GAME_IO_MODE_BUTTON = 0,
    GAME_IO_MODE_TOGGLE
} game_io_sw_mode_t;

/* Inicializa los 4 LEDs como salidas push-pull apagadas y los 4 interruptores con pull-up. */
void game_io_init(void);

/* Tarea periodica no bloqueante (mantenida por compatibilidad con el bucle principal). */
void game_io_task(void);

/* Rutina de muestreo de 1 ms invocada desde SysTick para no perder pulsaciones rapidas. */
void game_io_tick_isr(void);

/* Controla el encendido/apagado de un LED individual (idx: 0..3) o de los 4 a la vez. */
void game_io_set_led(uint8_t idx, bool on);
void game_io_set_all_leds(bool on);
bool game_io_get_led(uint8_t idx);

/* Consume el siguiente evento de interruptor activado (devuelve indice 0..3). */
bool game_io_consume_switch_event(uint8_t *idx_out);
void game_io_clear_switch_events(void);

/* Consulta el estado debounced actual de un interruptor (true = activo/oprimido en bajo). */
bool game_io_is_switch_active(uint8_t idx);
uint8_t game_io_get_active_mask(void);

/* Configura y consulta el modo de disparo de los interruptores (pulsador o palanca). */
void game_io_set_sw_mode(game_io_sw_mode_t mode);
game_io_sw_mode_t game_io_get_sw_mode(void);

/* Activa o desactiva el antirrebote rapido (4 ms) exclusivo para Flappy Bird. */
void game_io_set_fast_mode(bool enabled);

#endif /* _GAME_IO_H_ */
