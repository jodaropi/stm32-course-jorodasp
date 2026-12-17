/*
 * Core/app_console/simon_game.h
 * Juego Simon Dice (1 a 3 jugadores) con niveles Facil, Normal y Dificil,
 * sincronizacion LED/buzzer, verificacion por interruptores y sistema de puntuacion.
 */
#ifndef _SIMON_GAME_H_
#define _SIMON_GAME_H_

#include <stdbool.h>
#include <stdint.h>

#define SIMON_MAX_PLAYERS 3U

/* Resultado devuelto por simon_game_task() hacia la consola de juegos. */
typedef enum {
    SIMON_RUNNING = 0,
    SIMON_EXIT_TO_MENU
} simon_status_t;

/* Inicia el flujo de Simon Dice desde la seleccion de jugadores (1..3). */
void simon_game_start(void);

/* Ejecuta un paso no bloqueante del juego y refresca la pantalla OLED cuando hace falta. */
simon_status_t simon_game_task(void);

/* Detiene LEDs y buzzer de forma segura si el usuario sale al menu principal. */
void simon_game_abort(void);

/* Escribe un resumen de puntajes actual y record historico para comandos UART. */
void simon_get_score_summary(char *buf, uint32_t size);

#endif /* _SIMON_GAME_H_ */
