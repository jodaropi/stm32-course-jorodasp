/*
 * Core/common/cmd_parser.h
 * Analizador lexico de comandos recibidos por UART2.
 */
#ifndef _CMD_PARSER_H_
#define _CMD_PARSER_H_

#include <stdbool.h>
#include <stdint.h>

#define CMD_MAX_ARGS  4U

typedef enum {
    CMD_HELP = 0,
    CMD_INFO,
    CMD_BLINK,
    CMD_BLINK_HZ,
    CMD_ECHO,
    CMD_ADC_INFO,
    CMD_IO_TEST,
    CMD_LED,
    CMD_BUZZER,
    CMD_I2C_SCAN,
    CMD_ACCEL_INFO,
    CMD_ENC_INFO,
    CMD_SW_MODE,
    CMD_SIMON_SCORE,
    CMD_UNKNOWN
} cmd_id_t;

typedef struct {
    cmd_id_t id;
    const char *name;
    uint8_t argc;
    const char *argv[CMD_MAX_ARGS];
    bool too_many_args;
} cmd_t;

/* Separa 'line' en comando y argumentos modificando los separadores por '\0'. */
bool cmd_parse(char *line, cmd_t *cmd);

#endif /* _CMD_PARSER_H_ */
