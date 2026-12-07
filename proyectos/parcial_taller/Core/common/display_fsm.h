/*
 * Core/common/display_fsm.h
 * Maquina de estados finita para la pantalla OLED SSD1306:
 *   1. GREETING    (~5 segundos al iniciar)
 *   2. JOYSTICK    (por defecto: titulo, cuadrado con punto en movimiento y coordenadas)
 *   3. CALENDARIO  (al pulsar PB0: fecha y hora del RTC DS1307)
 *   4. MOTOR_CLOCK (al pulsar PB0: estado DRV8833 + informacion de reloj/MCO1/ADC)
 */
#ifndef _DISPLAY_FSM_H_
#define _DISPLAY_FSM_H_

#include <stdint.h>

typedef enum {
    FSM_STATE_GREETING = 0,
    FSM_STATE_JOYSTICK,
    FSM_STATE_CALENDARIO,
    FSM_STATE_MOTOR_CLOCK
} display_state_t;

/* Inicializa la FSM en el estado de saludo inicial (~5 s). */
void display_fsm_init(void);

/* Actualiza transiciones por tiempo/boton y refresca la OLED periodicamente. */
void display_fsm_task(void);

/* Devuelve el estado actual de la FSM. */
display_state_t display_fsm_get_state(void);

#endif /* _DISPLAY_FSM_H_ */
