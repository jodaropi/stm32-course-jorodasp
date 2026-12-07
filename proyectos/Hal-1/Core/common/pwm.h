#ifndef PWM_H
#define PWM_H

#include <stdbool.h>
#include <stdint.h>

void     pwm_init(void);                     /* Inicia la salida con un ciclo de trabajo del 0 %. */
bool     pwm_set_duty(uint32_t percent);     /* Establece un valor entre 0 y 100; devuelve false si no se ha iniciado. */
uint32_t pwm_get_duty(void);                 /* Devuelve el ciclo de trabajo actual. */

#endif