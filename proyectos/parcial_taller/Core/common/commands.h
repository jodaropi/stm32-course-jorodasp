/*
 * Core/common/commands.h
 * Ejecucion de los comandos del puerto serial y control de volcado de muestras ADC.
 */
#ifndef _COMMANDS_H_
#define _COMMANDS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cmd_parser.h"

/* Ejecuta un comando parseado y escribe la respuesta en 'reply'. */
void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size);

/* Consulta si adc_capture solicito imprimir muestras por UART DMA. */
bool commands_consume_adc_dump_request(uint16_t *count);

#endif /* _COMMANDS_H_ */
