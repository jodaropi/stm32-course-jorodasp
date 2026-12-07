/*
 * Core/common/mco.h
 * Control de la salida de reloj MCO1 en el pin PA8 (AF0) del STM32F411.
 */
#ifndef _MCO_H_
#define _MCO_H_

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MCO_SRC_HSI = 0,
    MCO_SRC_LSE,
    MCO_SRC_PLL
} mco_source_t;

/* Configura PA8 como MCO1 y lo deja activo por defecto con PLL / 4 (25 MHz). */
void mco_init(void);

/* Cambia la fuente de reloj presentada por MCO1 (HSI, LSE o PLL). */
bool mco_set_source(mco_source_t src);

/* Cambia el preescaler de MCO1 (valores validos: 1 a 5). */
bool mco_set_prescaler(uint32_t div);

/* Consultas de estado actual de MCO1. */
mco_source_t mco_get_source(void);
uint32_t mco_get_prescaler(void);
const char *mco_get_source_name(void);

#endif /* _MCO_H_ */
