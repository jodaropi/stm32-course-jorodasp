#ifndef CMD_PARSER_H
#define CMD_PARSER_H

#include <stdbool.h>
#include <stdint.h>

#define CMD_MAX_ARGS  4U  // Límite de argumentos para cada comando.

/* Identifica los comandos disponibles en el programa. */
typedef enum {
    CMD_HELP,
    CMD_INFO,
    CMD_BLINK,
    CMD_ECHO,
    CMD_PWM,        /* comando para controlar el PWM. */
    CMD_UNKNOWN
} cmd_id_t;

typedef struct {
    cmd_id_t id;                    // Código que identifica el comando.
    const char *name;               // Palabra que escribió el usuario.
    uint8_t argc;                   // Número de argumentos encontrados.
    const char *argv[CMD_MAX_ARGS]; // Guarda los argumentos recibidos.
    bool too_many_args;              // Indica si se excedió el límite permitido.
} cmd_t;

/* Divide la línea en el comando y sus argumentos ydevuelve false cuando no hay ningún }
comando para procesar. */

bool cmd_parse(char *line, cmd_t *cmd);

#endif