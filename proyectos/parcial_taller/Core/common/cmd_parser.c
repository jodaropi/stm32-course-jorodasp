/*
 * Core/common/cmd_parser.c
 * Tokenizador y tabla de comandos independiente del hardware:
 *   - Separa la cadena recibida por espacios (' '), tabuladores ('\t') y saltos de linea.
 *   - Reemplaza separadores por '\0' directamente sobre el buffer 'line' recibido
 *     (modificacion in-place sin usar malloc() ni copias adicionales).
 *   - Mapea la primera palabra contra cmd_table[] hacia un enumerado cmd_id_t.
 */
#include <string.h>
#include "cmd_parser.h"

/* Entrada de la tabla de busqueda: asocia texto escrito por UART con su identificador enum. */
typedef struct {
    const char *name;   /* Nombre exacto en minusculas esperado por consola */
    cmd_id_t    id;     /* Codigo interno entregado a commands_execute() */
} cmd_entry_t;

/* Catalogo de los 15 comandos reconocidos por el sistema. */
static const cmd_entry_t cmd_table[] = {
    { "help",         CMD_HELP         },
    { "info",         CMD_INFO         },
    { "blink",        CMD_BLINK        },
    { "echo",         CMD_ECHO         },
    { "mco_src",      CMD_MCO_SRC      },
    { "mco_div",      CMD_MCO_DIV      },
    { "rtc_get",      CMD_RTC_GET      },
    { "rtc_set_time", CMD_RTC_SET_TIME },
    { "rtc_set_date", CMD_RTC_SET_DATE },
    { "rtc_check",    CMD_RTC_CHECK    },
    { "adc_rate",     CMD_ADC_RATE     },
    { "adc_capture",  CMD_ADC_CAPTURE  },
    { "adc_info",     CMD_ADC_INFO     },
    { "motor_dir",    CMD_MOTOR_DIR    },
    { "motor_pwm",    CMD_MOTOR_PWM    },
};

/* Numero total de entradas calculado en tiempo de compilacion. */
#define CMD_TABLE_LEN (sizeof cmd_table / sizeof cmd_table[0])

/* Prototipo auxiliar para detectar caracteres separadores. */
static bool is_separator(char c);

/*
 * Analiza la cadena 'line' in-place y rellena la estructura 'cmd':
 *   - Retorna false si la linea solo contenia espacios o estaba vacia.
 *   - Si hay mas de CMD_MAX_ARGS argumentos, marca cmd->too_many_args = true.
 */
bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U];
    uint8_t word_count = 0U;
    char *cursor = line;

    cmd->too_many_args = false;

    /* 1. Recorrer la cadena insertando '\0' en separadores y guardando inicios de palabra. */
    while (*cursor != '\0') {
        if (is_separator(*cursor)) {
            /* Sustituir delimitador por '\0' para aislar la palabra anterior. */
            *cursor = '\0';
            cursor++;
        } else if (word_count == (CMD_MAX_ARGS + 1U)) {
            /* Se excedio el cupo maximo de comando + argumentos permitido. */
            cmd->too_many_args = true;
            break;
        } else {
            /* Registrar puntero al primer caracter no separador de la nueva palabra. */
            words[word_count] = cursor;
            word_count++;

            /* Avanzar hasta terminar la palabra actual. */
            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    /* Si no se encontro ninguna palabra valida, ignorar la linea (ej. solo Enter). */
    if (word_count == 0U) {
        return false;
    }

    /* 2. Buscar el nombre del comando (words[0]) dentro de cmd_table[]. */
    cmd->name = words[0];
    cmd->id = CMD_UNKNOWN;

    for (size_t i = 0U; i < CMD_TABLE_LEN; i++) {
        if (strcmp(words[0], cmd_table[i].name) == 0) {
            cmd->id = cmd_table[i].id;
            break;
        }
    }

    /* 3. Guardar la cantidad de argumentos y copiar sus punteros hacia cmd->argv[]. */
    cmd->argc = (uint8_t)(word_count - 1U);
    for (uint8_t i = 0U; i < cmd->argc; i++) {
        cmd->argv[i] = words[i + 1U];
    }

    return true;
}

/* Retorna true si 'c' corresponde a espacio, tabulador horizontal o fin de linea. */
static bool is_separator(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n');
}
