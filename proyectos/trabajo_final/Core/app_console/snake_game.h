/*
 * Core/app_console/snake_game.h
 * Juego de la Serpiente (1 jugador) en pantalla OLED SSD1306:
 *   - Control con joystick (PA0/PB0) y salida al menu con SW (PC0).
 *   - Crecimiento progresivo al comer puntos con sonido de comida y muerte distinta.
 */
#ifndef _SNAKE_GAME_H_
#define _SNAKE_GAME_H_

typedef enum {
    SNAKE_RUNNING = 0,
    SNAKE_EXIT_TO_MENU
} snake_status_t;

/* Inicia una nueva partida de la serpiente. */
void snake_game_start(void);

/* Ejecuta un paso no bloqueante del juego de la serpiente. */
snake_status_t snake_game_task(void);

/* Detiene el buzzer al salir del juego al menu principal. */
void snake_game_abort(void);

#endif /* _SNAKE_GAME_H_ */
