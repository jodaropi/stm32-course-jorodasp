#include <stdio.h>
#include <stdlib.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "heartbeat.h"
#include "pwm.h" 

/* Funciones encargadas de procesar los comandos blink, echo y pwm. */
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size);
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size);
static void cmd_pwm(const cmd_t *cmd, char *reply, size_t size);

/* Determina qué debe hacer el microcontrolador según el comando que se escriba. */
void commands_execute(const cmd_t *cmd, char *reply, size_t size)
{
    /* No se ejecuta el comando si contiene más argumentos de los permitidos. */
    if (cmd->too_many_args) {
        (void)snprintf(reply, size, "error: too many arguments");
        return;
    }

    /* Cada identificador conduce a una operación diferente. */
    switch (cmd->id) {
    case CMD_HELP:
        (void)snprintf(reply, size,
                       "commands: help, info, blink <ms>, echo <text>, pwm <0..100>");
        break;

    case CMD_INFO:
        (void)snprintf(reply, size, "uptime %lu ms, blink %lu ms",
                       (unsigned long)HAL_GetTick(), (unsigned long)heartbeat_get_period());
        break;

    case CMD_BLINK:
        cmd_blink(cmd, reply, size);
        break;

    case CMD_ECHO:
        cmd_echo(cmd, reply, size);
        break;

    case CMD_PWM:
        cmd_pwm(cmd, reply, size);
        break;

    case CMD_UNKNOWN:
    default:
        (void)snprintf(reply, size, "error: unknown command '%s' (type help)", cmd->name);
        break;
    }
}

/* Permite modificar la velocidad de parpadeo del LED mediante un valor
   introducido por el usuario. */
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size)
{
    char *end = NULL;
    long period_ms;

    /* El comando necesita recibir un único valor después de blink. */
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blink <ms>");
        return;
    }

    /* Interpreta el texto recibido como un número en base decimal. */
    period_ms = strtol(cmd->argv[0], &end, 10);

    /* Detecta entradas que no representan correctamente un número. */
    if ((end == cmd->argv[0]) || (*end != '\0')) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);

    /* Rechaza valores negativos o periodos que el sistema no admite. */
    } else if ((period_ms < 0L) || !heartbeat_set_period((uint32_t)period_ms)) {
        (void)snprintf(reply, size, "error: blink accepts %u to %u ms",
                       HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS);

    /* Confirma al usuario el nuevo periodo configurado. */
    } else {
        (void)snprintf(reply, size, "ok: blink %ld ms", period_ms);
    }
}

/* Devuelve al terminal el texto que acompañaba al comando echo. */
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size)
{
    size_t used = 0U; /* Posición disponible para continuar escribiendo. */

    /* Prepara el espacio de respuesta antes de copiar los argumentos. */
    reply[0] = '\0';

    /* Construye el mensaje incorporando cada palabra recibida. */
    for (uint8_t i = 0U; i < cmd->argc; i++) {

        /* Entre dos argumentos consecutivos se inserta un espacio. */
        int written = snprintf(&reply[used], size - used, "%s%s",
                               (i == 0U) ? "" : " ", cmd->argv[i]);

        /* Evita continuar si hubo un error o se agotó la capacidad del búfer. */
        if ((written < 0) || ((size_t)written >= (size - used))) {
            break;
        }

        /* Desplaza el punto de escritura hasta el final del texto añadido. */
        used += (size_t)written;
    }
}

/* Comprueba que pwm reciba un número entero entre 0 y 100. */
static void cmd_pwm(const cmd_t *cmd, char *reply, size_t size)
{
    char *end = NULL;
    long percent;

    /* Este comando necesita exactamente un argumento. */
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: pwm <0..100>");
        return;
    }

    /* Convierte el argumento recibido en un número decimal. */
    percent = strtol(cmd->argv[0], &end, 10);

    /* Comprueba que el argumento realmente sea un número entero. */
    if ((end == cmd->argv[0]) || (*end != '\0')) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);

    /* El porcentaje debe estar dentro del intervalo permitido. */
    } else if ((percent < 0L) || (percent > 100L)) {
        (void)snprintf(reply, size, "error: pwm accepts 0 to 100 %%");

    /* Solicita al módulo PWM que aplique el porcentaje indicado. */
    } else if (!pwm_set_duty((uint32_t)percent)) {
        (void)snprintf(reply, size, "error: pwm is not started in this application");

    /* Confirma el porcentaje recibido si es válido. */
    } else {
        (void)snprintf(reply, size, "ok: pwm %ld %%", percent);
    }
}
