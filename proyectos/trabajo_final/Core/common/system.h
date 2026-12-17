/*
 * Core/common/system.h
 * Configuracion del reloj del sistema (100 MHz) y manejador de errores criticos.
 */
#ifndef _SYSTEM_H_
#define _SYSTEM_H_

#include <stdbool.h>

/* Configura el procesador a 100 MHz usando HSI + PLL e intenta habilitar LSE (32.768 kHz). */
void SystemClock_Config(void);

/* Indica si el oscilador externo de baja velocidad LSE esta estabilizado y disponible para MCO1. */
bool system_is_lse_ready(void);

/* Deshabilita interrupciones y detiene la ejecucion ante un fallo critico. */
void Error_Handler(void);

#endif /* _SYSTEM_H_ */
