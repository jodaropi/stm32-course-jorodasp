/*
 * Core/common/joystick_adc.h
 * Lectura de joystick (Vrx=PA1, Vry=PA4) por ADC1 a 12 bits con disparo externo de TIM5_CC1
 * y transferencia por DMA2_Stream0 hacia arreglos de 512 datos por canal, mas boton Sw=PB0 (EXTI0).
 */
#ifndef _JOYSTICK_ADC_H_
#define _JOYSTICK_ADC_H_

#include <stdbool.h>
#include <stdint.h>

#define ADC_CAPTURE_SAMPLES  512U
#define ADC_RATE_MIN_HZ       10U
#define ADC_RATE_MAX_HZ    20000U
#define ADC_RATE_DEFAULT_HZ 1000U

/* Inicializa PA1/PA4 (ADC1 Ch1/Ch4), TIM5_CC1 (disparo externo sin IRQ), DMA2 y PB0 (EXTI0). */
void joystick_adc_init(void);

/* Configura la frecuencia de muestreo del ADC cambiando el periodo de TIM5 (en Hz). */
bool joystick_adc_set_rate(uint32_t rate_hz);
uint32_t joystick_adc_get_rate(void);

/* Lectura en tiempo real (12 bits: 0..4095) y coordenadas normalizadas (-100..+100). */
void joystick_get_raw(uint16_t *x_raw, uint16_t *y_raw);
void joystick_get_norm(int16_t *x_norm, int16_t *y_norm);

/* Gestion de captura de 512 muestras por canal (uint16_t). */
void joystick_capture_start(void);
bool joystick_capture_is_ready(void);
const uint16_t *joystick_get_buf_x(void);
const uint16_t *joystick_get_buf_y(void);

/* Consumo de evento del pulsador PB0 con debounce por EXTI0. */
bool joystick_consume_button_event(void);
bool joystick_is_button_pressed(void);

#endif /* _JOYSTICK_ADC_H_ */
