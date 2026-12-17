/*
 * Core/app_console/safe_game.h
 * Juego 5 ("Caja Fuerte") con encoder rotativo (CLK=PB14, DT=PB1, SW=PB2):
 *   - El jugador busca una combinacion secreta de 3 numeros guiandose por el sonido
 *     ("tic" normal vs "CLAC" grave/doble en el numero correcto).
 *   - Al acertar los 3 numeros la caja se abre con animacion en OLED y melodia de victoria.
 */
#ifndef _SAFE_GAME_H_
#define _SAFE_GAME_H_

/* Resultado devuelto por safe_game_task() hacia la maquina de estados de la consola. */
typedef enum {
    SAFE_RUNNING = 0,
    SAFE_EXIT_TO_MENU
} safe_status_t;

/* Inicia una nueva partida de la caja fuerte generando una combinacion de 3 numeros. */
void safe_game_start(void);

/* Ejecuta un paso no bloqueante del juego (encoder, sonidos, validacion y animacion). */
safe_status_t safe_game_task(void);

/* Apaga LEDs y buzzer si el jugador regresa al menu principal. */
void safe_game_abort(void);

#endif /* _SAFE_GAME_H_ */
