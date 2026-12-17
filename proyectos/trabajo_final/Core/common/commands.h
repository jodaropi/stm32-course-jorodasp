/*
 * Core/common/commands.h
 * Despachador de comandos de consola UART2 para blinky, hardware y consola de juegos.
 */
#ifndef _COMMANDS_H_
#define _COMMANDS_H_

#include <stddef.h>
#include "cmd_parser.h"

/* Ejecuta el comando recibido y escribe la respuesta en 'reply'. */
void commands_execute(const cmd_t *cmd, char *reply, size_t size);

#endif /* _COMMANDS_H_ */
