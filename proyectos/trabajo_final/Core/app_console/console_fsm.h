/*
 * Core/app_console/console_fsm.h
 * Maquina de estados principal de la consola de juegos:
 *   - Pantalla de bienvenida.
 *   - Menu selector de juegos controlado por joystick + buzzer.
 *   - Despacho de juego activo (Simon Dice, ranuras para juegos futuros, test hardware).
 */
#ifndef _CONSOLE_FSM_H_
#define _CONSOLE_FSM_H_

/* Inicializa la maquina de estados de la consola y muestra la pantalla de bienvenida. */
void console_fsm_init(void);

/* Tarea periodica no bloqueante ejecutada desde app_loop(). */
void console_fsm_task(void);

/* Devuelve el nombre del estado actual de la consola para diagnostico por UART. */
const char *console_fsm_get_state_name(void);

#endif /* _CONSOLE_FSM_H_ */
