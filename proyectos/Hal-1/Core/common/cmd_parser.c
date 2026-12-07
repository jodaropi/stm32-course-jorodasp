#include <string.h>
#include "cmd_parser.h"

/* Guarda la relación entre el nombre del comando y su identificador. */
typedef struct {
    const char *name;
    cmd_id_t    id;
} cmd_entry_t;

/* Lista de comandos que el programa puede reconocer. */
static const cmd_entry_t cmd_table[] = {
    { "help",  CMD_HELP  },
    { "info",  CMD_INFO  },
    { "blink", CMD_BLINK },
    { "echo",  CMD_ECHO  },
    { "pwm",   CMD_PWM   },     /* Nuevamente, es el comando para controlar el PWM. */
};

/* Obtiene cuántos comandos hay registrados en la tabla. */
#define CMD_TABLE_LEN  (sizeof cmd_table / sizeof cmd_table[0])

static bool is_separator(char c);

/* Separa el texto recibido en el comando y sus argumentos.
   Identifica el comando y guarda las palabras restantes.
   Devuelve false cuando no hay texto para procesar. */
bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U];
    uint8_t word_count = 0U;
    char *cursor = line;

    /* Limpiar el indicador antes de analizar una nueva línea. */
    cmd->too_many_args = false;

    /* Separar la línea en palabras. */
    while (*cursor != '\0') {
        if (is_separator(*cursor)) {
            *cursor = '\0';
            cursor++;
        } else if (word_count == (CMD_MAX_ARGS + 1U)) {
            cmd->too_many_args = true;
            break;
        } else {
            words[word_count] = cursor;
            word_count++;

            /* Continuar hasta llegar al siguiente espacio o separador. */
            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    /* Si no hay palabras, no existe ningún comando que analizar. */
    if (word_count == 0U) {
        return false;
    }

    /* Identificar el comando escrito por el usuario. */
    cmd->name = words[0];
    cmd->id = CMD_UNKNOWN;

    for (size_t i = 0U; i < CMD_TABLE_LEN; i++) {
        if (strcmp(words[0], cmd_table[i].name) == 0) {
            cmd->id = cmd_table[i].id;
            break;
        }
    }

    /* Almacenar los argumentos que acompañan al comando. */
    cmd->argc = (uint8_t)(word_count - 1U);

    for (uint8_t i = 0U; i < cmd->argc; i++) {
        cmd->argv[i] = words[i + 1U];
    }

    return true;
}

/* Reconoce los caracteres que separan las palabras de una línea. */
static bool is_separator(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n');
}