/*
 * Core/common/commands.c
 * Despacho y validacion de comandos UART para control del blinky (heartbeat),
 * diagnostico de perifericos (joystick, LEDs, interruptores, buzzer, bus I2C, acelerometro)
 * y consulta de puntajes de Simon Dice.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "heartbeat.h"
#include "joystick_adc.h"
#include "game_io.h"
#include "buzzer.h"
#include "i2c_bus.h"
#include "oled_ssd1306.h"
#include "accel.h"
#include "encoder.h"
#include "console_fsm.h"
#include "simon_game.h"

/* Prototipos privados de conversion numerica y manejadores individuales de comandos. */
static bool parse_long(const char *str, long *out);
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size);
static void cmd_blink_hz(const cmd_t *cmd, char *reply, size_t size);
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size);
static void cmd_adc_info(const cmd_t *cmd, char *reply, size_t size);
static void cmd_io_test(const cmd_t *cmd, char *reply, size_t size);
static void cmd_led(const cmd_t *cmd, char *reply, size_t size);
static void cmd_buzzer(const cmd_t *cmd, char *reply, size_t size);
static void cmd_i2c_scan(const cmd_t *cmd, char *reply, size_t size);
static void cmd_accel_info(const cmd_t *cmd, char *reply, size_t size);
static void cmd_enc_info(const cmd_t *cmd, char *reply, size_t size);
static void cmd_sw_mode(const cmd_t *cmd, char *reply, size_t size);

/* Enruta el comando analizado hacia su manejador y escribe la respuesta textual en 'reply'. */
void commands_execute(const cmd_t *cmd, char *reply, size_t size)
{
    /* Rechaza cualquier instruccion que exceda la cantidad maxima de argumentos. */
    if (cmd->too_many_args) {
        (void)snprintf(reply, size, "error: too many arguments");
        return;
    }

    switch (cmd->id) {
    case CMD_HELP:
        /* Imprime la lista resumida de comandos y rangos validos. */
        (void)snprintf(reply, size,
                       "commands:\r\n"
                       "  help | info | echo <text>\r\n"
                       "  blink <ms> (50..5000) | blink_hz <hz> (1..10)\r\n"
                       "  adc_info | io_test | i2c_scan | accel_info | enc_info\r\n"
                       "  led <1..4> <0|1> | buzzer <hz> <ms>\r\n"
                       "  sw_mode <btn|toggle> | simon_score");
        break;

    case CMD_INFO:
        /* Resume frecuencia del reloj, tiempo encendido, periodo del blinky, OLED y estado. */
        (void)snprintf(reply, size,
                       "sys %lu MHz, up %lu ms, blink %lu ms, oled=%s, state=%s",
                       (unsigned long)(HAL_RCC_GetSysClockFreq() / 1000000U),
                       (unsigned long)HAL_GetTick(),
                       (unsigned long)heartbeat_get_period(),
                       oled_is_ready() ? "ok" : "nack",
                       console_fsm_get_state_name());
        break;

    case CMD_BLINK:
        /* Delega la configuracion del periodo de conmutacion del blinky en ms. */
        cmd_blink(cmd, reply, size);
        break;

    case CMD_BLINK_HZ:
        /* Delega la configuracion de frecuencia del blinky en Hz. */
        cmd_blink_hz(cmd, reply, size);
        break;

    case CMD_ECHO:
        /* Delega la repeticion de texto por consola. */
        cmd_echo(cmd, reply, size);
        break;

    case CMD_ADC_INFO:
        /* Delega la lectura instantanea de ejes y boton del joystick. */
        cmd_adc_info(cmd, reply, size);
        break;

    case CMD_IO_TEST:
        /* Delega la lectura del estado de los 4 interruptores y 4 LEDs. */
        cmd_io_test(cmd, reply, size);
        break;

    case CMD_LED:
        /* Delega el encendido o apagado manual de un LED especifico. */
        cmd_led(cmd, reply, size);
        break;

    case CMD_BUZZER:
        /* Delega la generacion de un tono de prueba en el buzzer. */
        cmd_buzzer(cmd, reply, size);
        break;

    case CMD_I2C_SCAN:
        /* Delega el escaneo completo de direcciones activas en I2C1. */
        cmd_i2c_scan(cmd, reply, size);
        break;

    case CMD_ACCEL_INFO:
        /* Delega la consulta de identificacion y ejes X/Y/Z del acelerometro. */
        cmd_accel_info(cmd, reply, size);
        break;

    case CMD_ENC_INFO:
        /* Delega la lectura del estado de pines y pasos acumulados del encoder. */
        cmd_enc_info(cmd, reply, size);
        break;

    case CMD_SW_MODE:
        /* Delega el cambio de modo de deteccion de los interruptores (pulsador o palanca). */
        cmd_sw_mode(cmd, reply, size);
        break;

    case CMD_SIMON_SCORE:
        /* Obtiene el resumen de puntajes actuales y el record de Simon Dice. */
        simon_get_score_summary(reply, (uint32_t)size);
        break;

    case CMD_UNKNOWN:
    default:
        /* Informa que el comando recibido no coincide con ninguno registrado. */
        (void)snprintf(reply, size, "error: unknown command '%s' (type help)", cmd->name);
        break;
    }
}

/* Convierte una cadena ASCII decimal a entero con signo verificando que no sobren caracteres. */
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

/* Procesa el comando "blink <ms>" para modificar el semiperiodo del LED heartbeat (PH1). */
static void cmd_blink(const cmd_t *cmd, char *reply, size_t size)
{
    long period_ms;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blink <ms> (now: %lu ms)",
                       (unsigned long)heartbeat_get_period());
        return;
    }

    if (!parse_long(cmd->argv[0], &period_ms)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
    } else if ((period_ms < 0L) || !heartbeat_set_period((uint32_t)period_ms)) {
        (void)snprintf(reply, size, "error: blink accepts %u to %u ms",
                       HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS);
    } else {
        (void)snprintf(reply, size, "ok: blink toggle %ld ms", period_ms);
    }
}

/* Procesa el comando "blink_hz <1..10>" convirtiendo la frecuencia a milisegundos de conmutacion. */
static void cmd_blink_hz(const cmd_t *cmd, char *reply, size_t size)
{
    long hz;
    uint32_t toggle_ms;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: blink_hz <1..10>");
        return;
    }

    if (!parse_long(cmd->argv[0], &hz)) {
        (void)snprintf(reply, size, "error: '%s' is not a number", cmd->argv[0]);
        return;
    }

    if ((hz < 1L) || (hz > 10L)) {
        (void)snprintf(reply, size, "error: blink_hz accepts 1 to 10 Hz");
        return;
    }

    /* Calcula el semiperiodo en ms (un ciclo completo tiene encendido y apagado: 1000 / (2 * hz)). */
    toggle_ms = 500U / (uint32_t)hz;
    if (heartbeat_set_period(toggle_ms)) {
        (void)snprintf(reply, size, "ok: blink %ld Hz (toggle %lu ms)",
                       hz, (unsigned long)toggle_ms);
    } else {
        (void)snprintf(reply, size, "error: out of range");
    }
}

/* Procesa el comando "echo <text>" concatenando los argumentos recibidos separados por espacios. */
static void cmd_echo(const cmd_t *cmd, char *reply, size_t size)
{
    size_t used = 0U;

    reply[0] = '\0';
    for (uint8_t i = 0U; i < cmd->argc; i++) {
        int written = snprintf(&reply[used], size - used, "%s%s",
                               (i == 0U) ? "" : " ", cmd->argv[i]);
        if ((written < 0) || ((size_t)written >= (size - used))) {
            break;
        }
        used += (size_t)written;
    }
}

/* Procesa el comando "adc_info" mostrando lecturas crudas, porcentuales y nivel fisico de PC0. */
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
                   "joy: PA0_X=%u (%+d%%), PB0_Y=%u (%+d%%), PC0_SW=%s (raw=%u)",
                   (unsigned int)x_raw, (int)x_norm,
                   (unsigned int)y_raw, (int)y_norm,
                   joystick_is_button_pressed() ? "PRESSED" : "RELEASED",
                   (HAL_GPIO_ReadPin(GPIOC, GPIO_PIN_0) == GPIO_PIN_SET) ? 1U : 0U);
}

/* Procesa el comando "io_test" reportando el estado de los 4 interruptores y 4 LEDs del tablero. */
static void cmd_io_test(const cmd_t *cmd, char *reply, size_t size)
{
    uint8_t mask = game_io_get_active_mask();

    (void)cmd;
    (void)snprintf(reply, size,
                   "sw(%s): 1=%u 2=%u 3=%u 4=%u | leds: 1=%u 2=%u 3=%u 4=%u",
                   (game_io_get_sw_mode() == GAME_IO_MODE_BUTTON) ? "btn" : "toggle",
                   (unsigned int)((mask >> 0U) & 1U),
                   (unsigned int)((mask >> 1U) & 1U),
                   (unsigned int)((mask >> 2U) & 1U),
                   (unsigned int)((mask >> 3U) & 1U),
                   game_io_get_led(0U) ? 1U : 0U,
                   game_io_get_led(1U) ? 1U : 0U,
                   game_io_get_led(2U) ? 1U : 0U,
                   game_io_get_led(3U) ? 1U : 0U);
}

/* Procesa el comando "led <1..4> <0|1>" permitiendo encender o apagar un LED individual. */
static void cmd_led(const cmd_t *cmd, char *reply, size_t size)
{
    long led_num;
    long val;

    if (cmd->argc != 2U) {
        (void)snprintf(reply, size, "usage: led <1..4> <0|1>");
        return;
    }

    if (!parse_long(cmd->argv[0], &led_num) || !parse_long(cmd->argv[1], &val)) {
        (void)snprintf(reply, size, "error: invalid numbers");
        return;
    }

    if ((led_num < 1L) || (led_num > 4L) || ((val != 0L) && (val != 1L))) {
        (void)snprintf(reply, size, "error: led <1..4> <0|1>");
        return;
    }

    game_io_set_led((uint8_t)(led_num - 1L), (val != 0L));
    (void)snprintf(reply, size, "ok: led %ld -> %ld", led_num, val);
}

/* Procesa el comando "buzzer <freq_hz> <ms>" reproduciendo un tono de prueba no bloqueante. */
static void cmd_buzzer(const cmd_t *cmd, char *reply, size_t size)
{
    long freq;
    long ms;

    if (cmd->argc != 2U) {
        (void)snprintf(reply, size, "usage: buzzer <freq_hz> <ms>");
        return;
    }

    if (!parse_long(cmd->argv[0], &freq) || !parse_long(cmd->argv[1], &ms)) {
        (void)snprintf(reply, size, "error: invalid numbers");
        return;
    }

    if ((freq < 100L) || (freq > 5000L) || (ms < 10L) || (ms > 3000L)) {
        (void)snprintf(reply, size, "error: freq 100..5000 Hz, ms 10..3000");
        return;
    }

    buzzer_play_tone((uint16_t)freq, (uint32_t)ms);
    (void)snprintf(reply, size, "ok: buzzer %ld Hz for %ld ms", freq, ms);
}

/* Procesa el comando "i2c_scan" buscando dispositivos que respondan ACK entre 0x08 y 0x77 en I2C1. */
static void cmd_i2c_scan(const cmd_t *cmd, char *reply, size_t size)
{
    size_t used = 0U;
    uint8_t found = 0U;
    int written;

    (void)cmd;
    written = snprintf(reply, size, "i2c1 scan:");
    if ((written > 0) && ((size_t)written < size)) {
        used = (size_t)written;
    }

    for (uint8_t addr = 0x08U; addr <= 0x77U; addr++) {
        if (i2c1_is_device_ready(addr)) {
            found++;
            written = snprintf(&reply[used], size - used, " 0x%02X", (unsigned int)addr);
            if ((written > 0) && ((size_t)written < (size - used))) {
                used += (size_t)written;
            }
        }
    }

    if (found == 0U) {
        (void)snprintf(&reply[used], size - used, " none");
    }
}

/* Procesa el comando "accel_info" leyendo el acelerometro I2C1 e imprimiendo sus valores en mg. */
static void cmd_accel_info(const cmd_t *cmd, char *reply, size_t size)
{
    accel_data_t d = {0};

    (void)cmd;
    if (!accel_is_ready()) {
        (void)accel_init();
    }

    if (!accel_is_ready()) {
        (void)snprintf(reply, size, "accel: not detected on I2C1 (PB8/PB9)");
        return;
    }

    if (!accel_read_mg(&d)) {
        (void)snprintf(reply, size, "accel: %s (0x%02X) read error",
                       accel_get_name(), (unsigned int)accel_get_addr());
        return;
    }

    (void)snprintf(reply, size, "accel: %s (0x%02X) X=%d mg Y=%d mg Z=%d mg",
                   accel_get_name(), (unsigned int)accel_get_addr(),
                   (int)d.x_mg, (int)d.y_mg, (int)d.z_mg);
}

/* Procesa el comando "enc_info" mostrando niveles fisicos de PB14, PB1, PB2 y pasos acumulados. */
static void cmd_enc_info(const cmd_t *cmd, char *reply, size_t size)
{
    uint8_t clk = 0U;
    uint8_t dt = 0U;
    uint8_t sw = 0U;
    int32_t steps = encoder_consume_steps();

    (void)cmd;
    encoder_get_raw_pins(&clk, &dt, &sw);
    (void)snprintf(reply, size,
                   "enc: PB14_CLK=%u PB1_DT=%u PB2_SW=%u (%s) steps=%ld",
                   (unsigned int)clk, (unsigned int)dt, (unsigned int)sw,
                   encoder_is_button_pressed() ? "PRESSED" : "RELEASED",
                   (long)steps);
}

/* Procesa el comando "sw_mode <btn|toggle>" ajustando si los interruptores disparan por pulsacion o palanca. */
static void cmd_sw_mode(const cmd_t *cmd, char *reply, size_t size)
{
    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "usage: sw_mode <btn|toggle> (now: %s)",
                       (game_io_get_sw_mode() == GAME_IO_MODE_BUTTON) ? "btn" : "toggle");
        return;
    }

    if (strcmp(cmd->argv[0], "btn") == 0) {
        game_io_set_sw_mode(GAME_IO_MODE_BUTTON);
        (void)snprintf(reply, size, "ok: sw_mode btn");
    } else if (strcmp(cmd->argv[0], "toggle") == 0) {
        game_io_set_sw_mode(GAME_IO_MODE_TOGGLE);
        (void)snprintf(reply, size, "ok: sw_mode toggle");
    } else {
        (void)snprintf(reply, size, "error: sw_mode accepts btn or toggle");
    }
}
