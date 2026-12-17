/*
 * Core/app_console/ball_game.h
 * Juego de laberinto con acelerometro (1 jugador) y niveles de dificultad creciente
 * por cantidad de obstaculos en la pantalla OLED SSD1306.
 */
#ifndef _BALL_GAME_H_
#define _BALL_GAME_H_

typedef enum {
    BALL_RUNNING = 0,
    BALL_EXIT_TO_MENU
} ball_status_t;

/* Inicializa el juego de la pelotica en el nivel 1. */
void ball_game_start(void);

/* Ejecuta un paso no bloqueante de fisica, colisiones y dibujo en OLED. */
ball_status_t ball_game_task(void);

/* Detiene buzzer y LEDs si se sale del juego al menu principal. */
void ball_game_abort(void);

#endif /* _BALL_GAME_H_ */
