/*
 * Core/common/cmd_parser.c
 * Tokenizador in-place y tabla de comandos UART para el proyecto trabajo_final.
 */
#include <string.h>
#include "cmd_parser.h"

/* Estructura que vincula el nombre textual de un comando con su identificador enum. */
typedef struct {
    const char *name;
    cmd_id_t id;
} cmd_entry_t;

/* Tabla maestra de comandos validos aceptados por la consola UART2. */
static const cmd_entry_t cmd_table[] = {
    { "help",        CMD_HELP        },
    { "info",        CMD_INFO        },
    { "blink",       CMD_BLINK       },
    { "blink_hz",    CMD_BLINK_HZ    },
    { "echo",        CMD_ECHO        },
    { "adc_info",    CMD_ADC_INFO    },
    { "io_test",     CMD_IO_TEST     },
    { "led",         CMD_LED         },
    { "buzzer",      CMD_BUZZER      },
    { "i2c_scan",    CMD_I2C_SCAN    },
    { "accel_info",  CMD_ACCEL_INFO  },
    { "enc_info",    CMD_ENC_INFO    },
    { "sw_mode",     CMD_SW_MODE     },
    { "simon_score", CMD_SIMON_SCORE }
};

/* Cantidad total de comandos registrados calculada en tiempo de compilacion. */
#define CMD_TABLE_LEN (sizeof cmd_table / sizeof cmd_table[0])

/* Prototipo privado de ayuda para identificar delimitadores de palabras. */
static bool is_separator(char c);

/* Separa la cadena 'line' en comando y argumentos sustituyendo delimitadores por '\0'. */
bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U];
    uint8_t word_count = 0U;
    char *cursor = line;

    cmd->too_many_args = false;

    /* Recorre la linea aislando cada palabra sin reservar memoria dinamica. */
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

            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    /* Si la linea esta vacia o solo contiene espacios, no hay comando que ejecutar. */
    if (word_count == 0U) {
        return false;
    }

    /* Busca la primera palabra en cmd_table para asignar el identificador cmd->id. */
    cmd->name = words[0];
    cmd->id = CMD_UNKNOWN;

    for (size_t i = 0U; i < CMD_TABLE_LEN; i++) {
        if (strcmp(words[0], cmd_table[i].name) == 0) {
            cmd->id = cmd_table[i].id;
            break;
        }
    }

    /* Almacena el conteo y los punteros hacia cada argumento posterior al comando. */
    cmd->argc = (uint8_t)(word_count - 1U);
    for (uint8_t i = 0U; i < cmd->argc; i++) {
        cmd->argv[i] = words[i + 1U];
    }

    return true;
}

/* Determina si un caracter actua como separador entre tokens de la consola. */
static bool is_separator(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n');
}
