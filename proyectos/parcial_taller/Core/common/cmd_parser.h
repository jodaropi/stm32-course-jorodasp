/*
 * Core/common/cmd_parser.h
 * Analizador lexico de comandos recibidos por UART.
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
    CMD_ECHO,
    CMD_MCO_SRC,
    CMD_MCO_DIV,
    CMD_RTC_GET,
    CMD_RTC_SET_TIME,
    CMD_RTC_SET_DATE,
    CMD_RTC_CHECK,
    CMD_ADC_RATE,
    CMD_ADC_CAPTURE,
    CMD_ADC_INFO,
    CMD_MOTOR_DIR,
    CMD_MOTOR_PWM,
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
