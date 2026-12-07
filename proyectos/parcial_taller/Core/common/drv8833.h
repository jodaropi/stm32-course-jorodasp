/*
 * Core/common/drv8833.h
 * Controlador del puente H DRV8833 usando PWM por hardware:
 * IN1 = PA11 (TIM1_CH4), IN2 = PC8 (TIM3_CH3), SLEEP = 3.3V.
 */
#ifndef _DRV8833_H_
#define _DRV8833_H_

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DRV_DIR_STOP = 0,
    DRV_DIR_FWD,
    DRV_DIR_REV,
    DRV_DIR_BRAKE
} drv_dir_t;

/* Inicializa TIM1_CH4 (PA11) y TIM3_CH3 (PC8) a 1 kHz con salida detenida (0 %). */
void drv8833_init(void);

/* Cambia el sentido o modo del DRV8833 (FWD, REV, STOP, BRAKE). */
bool drv8833_set_dir(drv_dir_t dir);

/* Ajusta el ciclo de trabajo (0..100 %) aplicado al canal activo. */
bool drv8833_set_duty(uint32_t percent);

/* Consultas de estado del driver. */
drv_dir_t drv8833_get_dir(void);
uint32_t drv8833_get_duty(void);
const char *drv8833_get_dir_name(void);

#endif /* _DRV8833_H_ */
