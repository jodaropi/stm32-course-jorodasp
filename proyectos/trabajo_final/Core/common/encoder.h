/*
 * Core/common/encoder.h
 * Controlador de encoder rotativo incremental con pulsador integrado:
 *   - CLK -> PB14
 *   - DT  -> PB1
 *   - SW  -> PB2
 */
#ifndef _ENCODER_H_
#define _ENCODER_H_

#include <stdbool.h>
#include <stdint.h>

/* Inicializa los pines PB14, PB1 y PB2 como entradas con pull-up interno. */
void encoder_init(void);

/* Rutina de muestreo de 1 ms invocada desde SysTick para decodificacion en cuadratura y SW. */
void encoder_tick_isr(void);

/* Extrae y reinicia atomicamente los pasos acumulados (+ horario / - antihorario). */
int32_t encoder_consume_steps(void);

/* Descarta pasos acumulados y eventos de pulsacion pendientes del encoder. */
void encoder_clear(void);

/* Consume atomicamente un evento de pulsacion corta del boton SW (PB2). */
bool encoder_consume_button_event(void);

/* Consulta el nivel estable actual del pulsador SW en PB2 (true = oprimido). */
bool encoder_is_button_pressed(void);

/* Lee el estado crudo actual de CLK (PB14), DT (PB1) y SW (PB2) para diagnostico. */
void encoder_get_raw_pins(uint8_t *clk, uint8_t *dt, uint8_t *sw);

#endif /* _ENCODER_H_ */
