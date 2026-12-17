/*
 * Core/common/joystick_adc.h
 * Lectura de joystick (VRx=PA0 -> ADC1_IN0, VRy=PB0 -> ADC1_IN8) por DMA2_Stream0
 * con disparo hardware TIM3_CC1, mas pulsador SW=PC0 (EXTI0).
 */
#ifndef _JOYSTICK_ADC_H_
#define _JOYSTICK_ADC_H_

#include <stdbool.h>
#include <stdint.h>

#define ADC_CAPTURE_SAMPLES   64U
#define ADC_RATE_MIN_HZ       10U
#define ADC_RATE_MAX_HZ    10000U
#define ADC_RATE_DEFAULT_HZ 1000U

/* Direcciones discretas del joystick para navegacion en menus. */
typedef enum {
    JOY_DIR_NONE = 0,
    JOY_DIR_UP,
    JOY_DIR_DOWN,
    JOY_DIR_LEFT,
    JOY_DIR_RIGHT
} joy_dir_t;

/* Inicializa PA0 (ADC1_IN0), PB0 (ADC1_IN8), TIM3_CC1, DMA2_Stream0 y PC0 (EXTI0). */
void joystick_adc_init(void);

/* Tarea periodica para detectar pulsacion larga del boton SW (PC0). */
void joystick_task(void);

/* Configura la frecuencia de muestreo del ADC cambiando el periodo de TIM3 (en Hz). */
bool joystick_adc_set_rate(uint32_t rate_hz);
uint32_t joystick_adc_get_rate(void);

/* Lectura en tiempo real (12 bits: 0..4095) y coordenadas normalizadas (-100..+100). */
void joystick_get_raw(uint16_t *x_raw, uint16_t *y_raw);
void joystick_get_norm(int16_t *x_norm, int16_t *y_norm);

/* Devuelve un evento direccional discreto con histeresis para navegar menus sin rebotes. */
joy_dir_t joystick_poll_nav_dir(void);

/* Consumo de evento del pulsador PC0 (corto por EXTI0 o largo por retencion). */
bool joystick_consume_button_event(void);
void joystick_clear_button_events(void);
bool joystick_consume_long_press_event(void);
bool joystick_is_button_pressed(void);

#endif /* _JOYSTICK_ADC_H_ */
