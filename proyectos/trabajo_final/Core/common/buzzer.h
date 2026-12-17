/*
 * Core/common/buzzer.h
 * Controlador PWM no bloqueante para buzzer en PA1 (TIM5_CH2).
 * Soporta tonos continuos sincronizados con LEDs y secuencias de efectos sonoros.
 */
#ifndef _BUZZER_H_
#define _BUZZER_H_

#include <stdbool.h>
#include <stdint.h>

/* Nota individual para melodias no bloqueantes (freq_hz = 0 representa silencio). */
typedef struct {
    uint16_t freq_hz;
    uint16_t duration_ms;
} buzzer_note_t;

/* Inicializa PA1 como salida AF2 (TIM5_CH2) con el buzzer apagado. */
void buzzer_init(void);

/* Tarea periodica no bloqueante: gestiona la duracion de tonos y melodias. */
void buzzer_task(void);

/* Enciende un tono continuo a 'freq_hz' (cancela cualquier melodia activa). */
void buzzer_on(uint16_t freq_hz);

/* Silencia el buzzer inmediatamente llevando PA1 a nivel bajo. */
void buzzer_off(void);

/* Reproduce un tono de duracion acotada de forma no bloqueante. */
void buzzer_play_tone(uint16_t freq_hz, uint32_t duration_ms);

/* Reproduce una secuencia de notas de forma no bloqueante. */
void buzzer_play_melody(const buzzer_note_t *notes, uint8_t count);

/* Efectos sonoros predefinidos para menus y juego Simon Dice. */
void buzzer_sfx_startup(void);
void buzzer_sfx_nav(void);
void buzzer_sfx_select(void);
void buzzer_sfx_back(void);
void buzzer_sfx_correct(void);
void buzzer_sfx_wrong(void);
void buzzer_sfx_win(void);
uint16_t buzzer_get_led_freq(uint8_t led_idx);

#endif /* _BUZZER_H_ */
