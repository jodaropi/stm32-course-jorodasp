/*
 * Core/common/commands.c
 * Despacho y validacion de los 15 comandos UART del examen. Se implementa mediante una
 * sentencia switch/case sobre el enumerado cmd_id_t, evitando tablas de punteros a funcion:
 *   - Sistema: help, info, blink <ms>, echo <text>
 *   - MCO1:    mco_src <hsi|lse|pll>, mco_div <1..5>
 *   - RTC:     rtc_get, rtc_set_time, rtc_set_date, rtc_check
 *   - ADC:     adc_rate <hz>, adc_capture [n], adc_info
 *   - DRV8833: motor_dir <fwd|rev|stop|brake>, motor_pwm <0..100>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "heartbeat.h"
#include "system.h"
#include "mco.h"
#include "rtc_ds1307.h"
#include "joystick_adc.h"
#include "drv8833.h"

/*
 * Banderas compartidas con la tarea adc_dump_task() de app.c:
 * cuando se ejecuta el comando "adc_capture [n]", el modulo arma la captura DMA en
 * el ADC1 y activa adc_dump_requested para que el bucle principal transmita las filas CSV
 * por fragmentos sin bloquear la recepcion ni la pantalla OLED.
 */
static bool adc_dump_requested = false;
static uint16_t adc_dump_count = ADC_CAPTURE_SAMPLES;

/* Prototipos privados de conversion numerica y manejadores individuales para cada comando. */
static bool parse_long(const char *str, long *out);
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size);
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size);
static void cmd_mco_src(const cmd_t *cmd, char *reply, size_t size);
static void cmd_mco_div(const cmd_t *cmd, char *reply, size_t size);
static void cmd_rtc_get(const cmd_t *cmd, char *reply, size_t size);
static void cmd_rtc_set_time(const cmd_t *cmd, char *reply, size_t size);
static void cmd_rtc_set_date(const cmd_t *cmd, char *reply, size_t size);
static void cmd_rtc_check(const cmd_t *cmd, char *reply, size_t size);
static void cmd_adc_rate(const cmd_t *cmd, char *reply, size_t size);
static void cmd_adc_capture(const cmd_t *cmd, char *reply, size_t size);
static void cmd_adc_info(const cmd_t *cmd, char *reply, size_t size);
static void cmd_motor_dir(const cmd_t *cmd, char *reply, size_t size);
static void cmd_motor_pwm(const cmd_t *cmd, char *reply, size_t size);

/*
 * Enruta el comando ya tokenizado por cmd_parse() hacia su funcion manejadora y deposita
 * la cadena resultante en el buffer 'reply' con limite seguro 'size'.
 */
void commands_execute(const cmd_t *cmd, char *reply, size_t size)
{
    /* Se rechaza la instruccion si el parser indico exceso respecto a CMD_MAX_ARGS. */
    if (cmd->too_many_args) {
        (void)snprintf(reply, size, "error: too many arguments");
        return;
    }

    switch (cmd->id) {
    case CMD_HELP:
        /* Se redacta el listado resumido con la sintaxis valida de cada comando. */
        (void)snprintf(reply, size,
                       "commands:\r\n"
                       "  help | info | blink <ms> | echo <text>\r\n"
                       "  mco_src <hsi|lse|pll> | mco_div <1..5>\r\n"
                       "  rtc_get | rtc_check | rtc_set_time <hh> <mm> <ss> | rtc_set_date <dd> <mm> <yyyy>\r\n"
                       "  adc_rate <hz> | adc_capture [1..512] | adc_info\r\n"
                       "  motor_dir <fwd|rev|stop|brake> | motor_pwm <0..100>");
        break;

    case CMD_INFO:
        /* Se recopila el estado general del sistema: relojes, tiempo encendido, MCO1 y puente H. */
        (void)snprintf(reply, size,
                       "sys %lu MHz, up %lu ms, blink %lu ms, mco1 %s/%lu, drv %s %lu%%",
                       (unsigned long)(HAL_RCC_GetSysClockFreq() / 1000000U),
                       (unsigned long)HAL_GetTick(),
                       (unsigned long)heartbeat_get_period(),
                       mco_get_source_name(),
                       (unsigned long)mco_get_prescaler(),
                       drv8833_get_dir_name(),
                       (unsigned long)drv8833_get_duty());
        break;

    case CMD_BLINK:
        /* Se delega el ajuste del periodo de parpadeo del LED heartbeat. */
        cmd_blink(cmd, reply, size);
        break;

    case CMD_ECHO:
        /* Se delega la concatenacion textual de los argumentos recibidos. */
        cmd_echo(cmd, reply, size);
        break;

    case CMD_MCO_SRC:
        /* Se delega el cambio de fuente interna expuesta por PA8 (MCO1). */
        cmd_mco_src(cmd, reply, size);
        break;

    case CMD_MCO_DIV:
        /* Se delega la modificacion del divisor de salida en PA8 (MCO1). */
        cmd_mco_div(cmd, reply, size);
        break;

    case CMD_RTC_GET:
        /* Se delega la lectura de fecha y hora actuales del DS1307 o reloj sombra. */
        cmd_rtc_get(cmd, reply, size);
        break;

    case CMD_RTC_SET_TIME:
        /* Se delega la programacion de horas, minutos y segundos en el DS1307. */
        cmd_rtc_set_time(cmd, reply, size);
        break;

    case CMD_RTC_SET_DATE:
        /* Se delega la programacion de dia, mes y ano en el DS1307. */
        cmd_rtc_set_date(cmd, reply, size);
        break;

    case CMD_RTC_CHECK:
        /* Se delega la comprobacion de salud I2C y oscilador del DS1307. */
        cmd_rtc_check(cmd, reply, size);
        break;

    case CMD_ADC_RATE:
        /* Se delega la reconfiguracion de frecuencia de muestreo en TIM5_CC1. */
        cmd_adc_rate(cmd, reply, size);
        break;

    case CMD_ADC_CAPTURE:
        /* Se delega la solicitud de captura y volcado CSV de 512 pares ADC. */
        cmd_adc_capture(cmd, reply, size);
        break;

    case CMD_ADC_INFO:
        /* Se delega la lectura instantanea de coordenadas del joystick y pulsador. */
        cmd_adc_info(cmd, reply, size);
        break;

    case CMD_MOTOR_DIR:
        /* Se delega el cambio de modo o sentido del driver DRV8833. */
        cmd_motor_dir(cmd, reply, size);
        break;

    case CMD_MOTOR_PWM:
        /* Se delega el ajuste de ciclo util PWM del driver DRV8833. */
        cmd_motor_pwm(cmd, reply, size);
        break;

    case CMD_UNKNOWN:
    default:
        /* Se informa al operador cuando la primera palabra no coincide con el catalogo. */
        (void)snprintf(reply, size, "error: unknown command '%s' (type help)", cmd->name);
        break;
    }
}

/*
 * Permite que app.c consuma una unica vez la solicitud pendiente de volcado CSV.
 * Devuelve true y entrega en '*count' la cantidad de muestras pedida si estaba activa;
 * en caso contrario devuelve false sin modificar el contenido de '*count'.
 */
bool commands_consume_adc_dump_request(uint16_t *count)
{
    if (!adc_dump_requested) {
        return false;
    }

    /* Se limpia la bandera inmediatamente para evitar que app_loop() dispare dos volcados. */
    adc_dump_requested = false;
    if (count != NULL) {
        *count = adc_dump_count;
    }
    return true;
}

/*
 * Convierte de forma estricta una cadena ASCII decimal en un entero con signo (long).
 * Exige que la cadena no sea nula ni vacia y que strtol() consuma todos sus caracteres hasta '\0',
 * rechazando entradas mixtas como "12abc".
 */
static bool parse_long(const char *str, long *out)
{
    char *end = NULL;
    long val;

    if ((str == NULL) || (*str == '\0')) {
        return false;
    }
    val = strtol(str, &end, 10);
    if ((end == str) || (*end != '\0')) {
        return false;
    }
    *out = val;
    return true;
}

/*
 * Manejador del comando "blink <ms>":
 * Valida la existencia de exactamente un argumento numerico dentro del rango
 * [HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS] y reprograma al vuelo el periodo de TIM2 en PH1.
 */
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size)
{
    long period_ms;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blink <ms>");
        return;
    }

    /* Se verifica primero formato numerico valido y luego se delega la validacion de rango. */
    if (!parse_long(cmd->argv[0], &period_ms)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
    } else if ((period_ms < 0L) || !heartbeat_set_period((uint32_t)period_ms)) {
        (void)snprintf(reply, size, "error: blink accepts %u to %u ms",
                       HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS);
    } else {
        (void)snprintf(reply, size, "ok: blink %ld ms", period_ms);
    }
}

/*
 * Manejador del comando "echo <text>":
 * Recorre todos los tokens recibidos en cmd->argv[] y los concatena en 'reply' separados por
 * un espacio simple, deteniendose de forma segura si se alcanza el limite del buffer de salida.
 */
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size)
{
    size_t used = 0U;

    reply[0] = '\0';
    for (uint8_t i = 0U; i < cmd->argc; i++) {
        int written = snprintf(&reply[used], size - used, "%s%s",
                               (i == 0U) ? "" : " ", cmd->argv[i]);
        /* Si ocurre error de formato o truncamiento, se interrumpe para no desbordar 'used'. */
        if ((written < 0) || ((size_t)written >= (size - used))) {
            break;
        }
        used += (size_t)written;
    }
}

/*
 * Manejador del comando "mco_src <hsi|lse|pll>":
 * Conmuta la fuente de reloj multiplexada hacia el pin PA8 (MCO1) manteniendo el divisor
 * vigente y confirmando la frecuencia base seleccionada junto al estado del cristal LSE.
 */
static void cmd_mco_src(const cmd_t *cmd, char *reply, size_t size)
{
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: mco_src <hsi|lse|pll> (now: %s/%lu)",
                       mco_get_source_name(), (unsigned long)mco_get_prescaler());
        return;
    }

    /* Se compara la opcion textual contra las tres fuentes internas soportadas por RCC_CFGR. */
    if (strcmp(cmd->argv[0], "hsi") == 0) {
        (void)mco_set_source(MCO_SRC_HSI);
        (void)snprintf(reply, size, "ok: mco1 source HSI (16 MHz / %lu)",
                       (unsigned long)mco_get_prescaler());
    } else if (strcmp(cmd->argv[0], "lse") == 0) {
        (void)mco_set_source(MCO_SRC_LSE);
        (void)snprintf(reply, size, "ok: mco1 source LSE (32.768 kHz / %lu, ready=%s)",
                       (unsigned long)mco_get_prescaler(),
                       system_is_lse_ready() ? "yes" : "no");
    } else if (strcmp(cmd->argv[0], "pll") == 0) {
        (void)mco_set_source(MCO_SRC_PLL);
        (void)snprintf(reply, size, "ok: mco1 source PLL (100 MHz / %lu)",
                       (unsigned long)mco_get_prescaler());
    } else {
        (void)snprintf(reply, size, "error: mco_src accepts hsi, lse or pll");
    }
}

/*
 * Manejador del comando "mco_div <1..5>":
 * Analiza el divisor entero suministrado y actualiza los bits MCO1PRE del registro RCC->CFGR.
 */
static void cmd_mco_div(const cmd_t *cmd, char *reply, size_t size)
{
    long div;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: mco_div <1..5> (now: %s/%lu)",
                       mco_get_source_name(), (unsigned long)mco_get_prescaler());
        return;
    }

    /* El hardware MCO1 del STM32F411 solo admite divisores enteros entre 1 y 5. */
    if (!parse_long(cmd->argv[0], &div)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
    } else if ((div < 1L) || (div > 5L) || !mco_set_prescaler((uint32_t)div)) {
        (void)snprintf(reply, size, "error: mco_div accepts 1 to 5");
    } else {
        (void)snprintf(reply, size, "ok: mco1 %s /%ld", mco_get_source_name(), div);
    }
}

/*
 * Manejador del comando "rtc_get":
 * Consulta la fecha y hora actuales al driver DS1307 e informa si el dato provino
 * directamente del chip I2C ("ok") o del reloj sombra mantenido por SysTick ("fallback").
 */
static void cmd_rtc_get(const cmd_t *cmd, char *reply, size_t size)
{
    rtc_datetime_t dt = {0};

    (void)cmd;
    (void)rtc_get_datetime(&dt);
    (void)snprintf(reply, size, "rtc: %04u-%02u-%02u %02u:%02u:%02u (i2c=%s)",
                   (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
                   (unsigned int)dt.hours, (unsigned int)dt.minutes, (unsigned int)dt.seconds,
                   dt.hw_ok ? "ok" : "fallback");
}

/*
 * Manejador del comando "rtc_set_time <hh> <mm> <ss>":
 * Exige tres enteros validos en formato de 24 horas (hh: 0..23, mm: 0..59, ss: 0..59)
 * y actualiza tanto el reloj sombra interno como los registros 0x00..0x02 del DS1307.
 */
static void cmd_rtc_set_time(const cmd_t *cmd, char *reply, size_t size)
{
    long hh, mm, ss;
    bool hw_ok;

    if (cmd->argc != 3U) {
        (void)snprintf(reply, size, "usage: rtc_set_time <hh> <mm> <ss>");
        return;
    }

    /* Se convierte cada campo de tiempo y se comprueban sus cotas antes de escribir por I2C. */
    if (!parse_long(cmd->argv[0], &hh) || !parse_long(cmd->argv[1], &mm) || !parse_long(cmd->argv[2], &ss)) {
        (void)snprintf(reply, size, "error: invalid time numbers");
        return;
    }
    if ((hh < 0L) || (hh > 23L) || (mm < 0L) || (mm > 59L) || (ss < 0L) || (ss > 59L)) {
        (void)snprintf(reply, size, "error: valid range hh=0..23 mm=0..59 ss=0..59");
        return;
    }

    hw_ok = rtc_set_time((uint8_t)hh, (uint8_t)mm, (uint8_t)ss);
    (void)snprintf(reply, size, "ok: time %02ld:%02ld:%02ld (i2c=%s)",
                   hh, mm, ss, hw_ok ? "ok" : "err");
}

/*
 * Manejador del comando "rtc_set_date <dd> <mm> <yyyy>":
 * Valida la presencia de tres argumentos numericos en rango calendarios (2000..2099)
 * y delega en rtc_set_date() la comprobacion exacta de dias por mes y escritura BCD.
 */
static void cmd_rtc_set_date(const cmd_t *cmd, char *reply, size_t size)
{
    long dd, mm, yyyy;
    bool hw_ok;

    if (cmd->argc != 3U) {
        (void)snprintf(reply, size, "usage: rtc_set_date <dd> <mm> <yyyy>");
        return;
    }

    /* Se validan sintaxis decimal y cotas generales antes de invocar al controlador RTC. */
    if (!parse_long(cmd->argv[0], &dd) || !parse_long(cmd->argv[1], &mm) || !parse_long(cmd->argv[2], &yyyy)) {
        (void)snprintf(reply, size, "error: invalid date numbers");
        return;
    }
    if ((dd < 1L) || (dd > 31L) || (mm < 1L) || (mm > 12L) || (yyyy < 2000L) || (yyyy > 2099L)) {
        (void)snprintf(reply, size, "error: valid range dd=1..31 mm=1..12 yyyy=2000..2099");
        return;
    }

    hw_ok = rtc_set_date((uint8_t)dd, (uint8_t)mm, (uint16_t)yyyy);
    (void)snprintf(reply, size, "ok: date %04ld-%02ld-%02ld (i2c=%s)",
                   yyyy, mm, dd, hw_ok ? "ok" : "err");
}

/*
 * Manejador del comando "rtc_check":
 * Ejecuta una lectura fisica directa al DS1307 y reporta PASS/FAIL junto con el estado
 * de ACK en el bus I2C, la bandera Clock Halt (CH) y los registros decodificados.
 */
static void cmd_rtc_check(const cmd_t *cmd, char *reply, size_t size)
{
    rtc_datetime_t dt = {0};
    bool ok;

    (void)cmd;
    ok = rtc_check(&dt);
    (void)snprintf(reply, size, "rtc_check: %s (i2c=%s, ch=%u, %04u-%02u-%02u %02u:%02u:%02u)",
                   ok ? "PASS" : "FAIL",
                   dt.hw_ok ? "ok" : "nack",
                   dt.clock_halted ? 1U : 0U,
                   (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
                   (unsigned int)dt.hours, (unsigned int)dt.minutes, (unsigned int)dt.seconds);
}

/*
 * Manejador del comando "adc_rate <hz>":
 * Reconfigura la frecuencia del disparo hardware TIM5_CC1 para el ADC1 dentro de los limites
 * [ADC_RATE_MIN_HZ, ADC_RATE_MAX_HZ] sin detener ni reiniciar el stream DMA2 circular.
 */
static void cmd_adc_rate(const cmd_t *cmd, char *reply, size_t size)
{
    long hz;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: adc_rate <%u..%u> (now: %lu Hz)",
                       ADC_RATE_MIN_HZ, ADC_RATE_MAX_HZ,
                       (unsigned long)joystick_adc_get_rate());
        return;
    }

    /* Se comprueba que el valor recibido sea entero y aceptado por tim5_trigger/set_rate. */
    if (!parse_long(cmd->argv[0], &hz)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
    } else if ((hz < (long)ADC_RATE_MIN_HZ) || (hz > (long)ADC_RATE_MAX_HZ) ||
               !joystick_adc_set_rate((uint32_t)hz)) {
        (void)snprintf(reply, size, "error: adc_rate accepts %u to %u Hz",
                       ADC_RATE_MIN_HZ, ADC_RATE_MAX_HZ);
    } else {
        (void)snprintf(reply, size, "ok: adc rate %ld Hz (TIM5_CC1 ext trigger)", hz);
    }
}

/*
 * Manejador del comando "adc_capture [n]":
 * Permite solicitar un numero opcional de muestras (por defecto ADC_CAPTURE_SAMPLES = 512),
 * arma una captura nueva en joystick_adc.c y habilita adc_dump_requested para que app_loop()
 * transmita el bloque CSV completo de forma asincrona.
 */
static void cmd_adc_capture(const cmd_t *cmd, char *reply, size_t size)
{
    long n = (long)ADC_CAPTURE_SAMPLES;

    if (cmd->argc > 1U) {
        (void)snprintf(reply, size, "usage: adc_capture [1..%u]", ADC_CAPTURE_SAMPLES);
        return;
    }
    /* Si se especifico cantidad opcional, se verifica que este entre 1 y 512. */
    if (cmd->argc == 1U) {
        if (!parse_long(cmd->argv[0], &n) || (n < 1L) || (n > (long)ADC_CAPTURE_SAMPLES)) {
            (void)snprintf(reply, size, "error: count must be 1 to %u", ADC_CAPTURE_SAMPLES);
            return;
        }
    }

    /* Se registra el conteo, se notifica a adc_dump_task() y se arma el snapshot DMA. */
    adc_dump_count = (uint16_t)n;
    adc_dump_requested = true;
    joystick_capture_start();

    (void)snprintf(reply, size, "ok: capturing %ld samples per channel at %lu Hz...",
                   n, (unsigned long)joystick_adc_get_rate());
}

/*
 * Manejador del comando "adc_info":
 * Consulta las lecturas mas recientes en crudo (0..4095) y normalizadas (-100..+100 %) de los
 * ejes X e Y del joystick, junto con la frecuencia de TIM5 y el nivel logico del boton PB0.
 */
static void cmd_adc_info(const cmd_t *cmd, char *reply, size_t size)
{
    uint16_t x_raw = 0U;
    uint16_t y_raw = 0U;
    int16_t x_norm = 0;
    int16_t y_norm = 0;

    (void)cmd;
    joystick_get_raw(&x_raw, &y_raw);
    joystick_get_norm(&x_norm, &y_norm);

    (void)snprintf(reply, size,
                   "adc: 12b rate %lu Hz, X=%u (%+d%%), Y=%u (%+d%%), SW=%s",
                   (unsigned long)joystick_adc_get_rate(),
                   (unsigned int)x_raw, (int)x_norm,
                   (unsigned int)y_raw, (int)y_norm,
                   joystick_is_button_pressed() ? "PRESSED" : "RELEASED");
}

/*
 * Manejador del comando "motor_dir <fwd|rev|stop|brake>":
 * Interpreta la palabra clave solicitada y aplica el modo correspondiente sobre los canales
 * PWM IN1/IN2 del controlador DRV8833 conservando el ciclo util configurado.
 */
static void cmd_motor_dir(const cmd_t *cmd, char *reply, size_t size)
{
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: motor_dir <fwd|rev|stop|brake> (now: %s)",
                       drv8833_get_dir_name());
        return;
    }

    /* Se traduce la cadena de entrada al enumerado drv_dir_t; cualquier otra palabra se rechaza. */
    if (strcmp(cmd->argv[0], "fwd") == 0) {
        (void)drv8833_set_dir(DRV_DIR_FWD);
    } else if (strcmp(cmd->argv[0], "rev") == 0) {
        (void)drv8833_set_dir(DRV_DIR_REV);
    } else if (strcmp(cmd->argv[0], "stop") == 0) {
        (void)drv8833_set_dir(DRV_DIR_STOP);
    } else if (strcmp(cmd->argv[0], "brake") == 0) {
        (void)drv8833_set_dir(DRV_DIR_BRAKE);
    } else {
        (void)snprintf(reply, size, "error: motor_dir accepts fwd, rev, stop or brake");
        return;
    }

    (void)snprintf(reply, size, "ok: motor %s at %lu%%",
                   drv8833_get_dir_name(), (unsigned long)drv8833_get_duty());
}

/*
 * Manejador del comando "motor_pwm <0..100>":
 * Valida que el porcentaje solicitado sea un entero entre 0 y 100 y actualiza la comparacion
 * PWM de los temporizadores TIM1_CH4 / TIM3_CH3 en drv8833.c.
 */
static void cmd_motor_pwm(const cmd_t *cmd, char *reply, size_t size)
{
    long percent;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: motor_pwm <0..100> (now: %lu%%)",
                       (unsigned long)drv8833_get_duty());
        return;
    }

    /* Solo se permiten valores porcentuales enteros en el intervalo cerrado [0, 100]. */
    if (!parse_long(cmd->argv[0], &percent)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
    } else if ((percent < 0L) || (percent > 100L) || !drv8833_set_duty((uint32_t)percent)) {
        (void)snprintf(reply, size, "error: motor_pwm accepts 0 to 100 %%");
    } else {
        (void)snprintf(reply, size, "ok: motor %s at %ld%%", drv8833_get_dir_name(), percent);
    }
}
