/*
 * Core/app_console/flappy_game.h
 * Juego 4 ("Flappy Bird") en pantalla OLED SSD1306 con dos modos de control:
 *   - Boton 1 (PB12): cada pulsacion impulsa al pajaro hacia arriba.
 *   - Modo Real (eje Z del acelerometro): detecta subidas en Z para elevar al pajaro.
 * Incluye obstaculos de dificultad progresiva y temporizador compacto de supervivencia.
 */
#ifndef _FLAPPY_GAME_H_
#define _FLAPPY_GAME_H_

/* Resultado devuelto por flappy_game_task() hacia la maquina de estados de la consola. */
typedef enum {
    FLAPPY_RUNNING = 0,
    FLAPPY_EXIT_TO_MENU
} flappy_status_t;

/* Inicia el juego Flappy Bird en la pantalla de seleccion de modo (Boton 1 o Real). */
void flappy_game_start(void);

/* Ejecuta un ciclo no bloqueante de seleccion de modo, fisica, obstaculos y dibujo OLED. */
flappy_status_t flappy_game_task(void);

/* Detiene buzzer y LEDs al abandonar el juego hacia el menu principal. */
void flappy_game_abort(void);

#endif /* _FLAPPY_GAME_H_ */
