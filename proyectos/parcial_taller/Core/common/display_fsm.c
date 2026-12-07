/*
 * Core/common/display_fsm.c
 * Maquina finita de estados (FSM) para controlar las pantallas de la OLED SSD1306:
 *   1. FSM_STATE_GREETING:    mensaje de saludo por ~5 segundos al encender.
 *   2. FSM_STATE_JOYSTICK:    estado por defecto con titulo, cuadrado, punto y coordenadas X/Y.
 *   3. FSM_STATE_CALENDARIO:  al pulsar PB0 muestra fecha y hora leidas del RTC DS1307.
 *   4. FSM_STATE_MOTOR_CLOCK: al pulsar PB0 muestra estado del DRV8833 y relojes (100 MHz, MCO1, ADC).
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "display_fsm.h"
#include "oled_ssd1306.h"
#include "rtc_ds1307.h"
#include "joystick_adc.h"
#include "drv8833.h"
#include "mco.h"

#define GREETING_DURATION_MS   5000U   /* Duracion aproximada del saludo inicial */
#define OLED_REFRESH_MS          20U   /* Periodo de refresco visual (50 Hz max.) */
#define RTC_POLL_MS             250U   /* Periodo de consulta I2C al DS1307 */

/* Geometria del cuadro del joystick en la zona azul inferior (y >= 16). */
#define JOY_BOX_X               78
#define JOY_BOX_Y               18
#define JOY_BOX_SIZE            44
#define JOY_CENTER_X            (JOY_BOX_X + (JOY_BOX_SIZE / 2))
#define JOY_CENTER_Y            (JOY_BOX_Y + (JOY_BOX_SIZE / 2))
#define JOY_TRAVEL_PX           16     /* Desplazamiento maximo del punto desde el centro */

/* Variables de estado internas de la FSM y cache de hora para desacoplar la tasa I2C de la OLED. */
static display_state_t current_state = FSM_STATE_GREETING;
static uint32_t state_enter_tick = 0U; /* Marca SysTick al ingresar al estado actual */
static uint32_t last_refresh_tick = 0U;/* Ultimo refresco visual enviado hacia la OLED */
static uint32_t last_rtc_tick = 0U;    /* Ultima consulta I2C realizada al DS1307 */
static rtc_datetime_t cached_dt = {
    .seconds = 0U, .minutes = 0U, .hours = 19U,
    .dow = 3U, .day = 2U, .month = 12U, .year = 2026U,
    .clock_halted = false, .hw_ok = false
};

/* Prototipos de las funciones de renderizado de cada pantalla en el framebuffer. */
static void render_header(const rtc_datetime_t *dt, const char *title);
static void render_greeting(uint32_t elapsed_ms);
static void render_joystick(const rtc_datetime_t *dt);
static void render_calendario(const rtc_datetime_t *dt);
static void render_motor_clock(const rtc_datetime_t *dt);

/* Arranca la FSM en el estado de saludo inicial y toma la hora inicial del RTC. */
void display_fsm_init(void)
{
    current_state = FSM_STATE_GREETING;
    state_enter_tick = HAL_GetTick();
    last_refresh_tick = 0U;
    last_rtc_tick = 0U;
    (void)rtc_get_datetime(&cached_dt);
}

/*
 * Tarea periodica de la FSM ejecutada continuamente desde app_loop():
 *   1. Evalua transiciones entre estados (temporizador de 5 s en saludo o pulsacion PB0).
 *   2. Limita el refresco OLED a cada OLED_REFRESH_MS (20 ms) salvo cambio inmediato de pantalla.
 *   3. Si la OLED no inicio en frio, reintenta oled_init() cada 500 ms sin bloquear el MCU.
 *   4. Sondea el RTC cada RTC_POLL_MS (250 ms) y dibuja en RAM la pantalla correspondiente.
 */
void display_fsm_task(void)
{
    uint32_t now = HAL_GetTick();
    bool btn_pressed = joystick_consume_button_event();
    bool state_changed = false;

    /* 1. Evaluar transiciones segun el estado actual y eventos recibidos. */
    switch (current_state) {
    case FSM_STATE_GREETING:
        /* Al cumplirse ~5 segundos o al pulsar PB0, pasar a la pantalla principal JOYSTICK. */
        if (((now - state_enter_tick) >= GREETING_DURATION_MS) || btn_pressed) {
            current_state = FSM_STATE_JOYSTICK;
            state_changed = true;
        }
        break;

    case FSM_STATE_JOYSTICK:
        /* Primer toque de PB0: cambiar a informacion de fecha/hora del RTC (CALENDARIO). */
        if (btn_pressed) {
            current_state = FSM_STATE_CALENDARIO;
            state_changed = true;
        }
        break;

    case FSM_STATE_CALENDARIO:
        /* Segundo toque de PB0: cambiar a resumen de relojes y motor DRV8833 (RELOJ/DRV). */
        if (btn_pressed) {
            current_state = FSM_STATE_MOTOR_CLOCK;
            state_changed = true;
        }
        break;

    case FSM_STATE_MOTOR_CLOCK:
    default:
        /* Tercer toque de PB0: cerrar el ciclo regresando a JOYSTICK. */
        if (btn_pressed) {
            current_state = FSM_STATE_JOYSTICK;
            state_changed = true;
        }
        break;
    }

    if (state_changed) {
        state_enter_tick = now;
    }

    /* 2. Limitar la tasa de refresco a OLED_REFRESH_MS (salvo cambio inmediato de estado). */
    if (!state_changed && ((now - last_refresh_tick) < OLED_REFRESH_MS)) {
        return;
    }
    last_refresh_tick = now;

    /* Si la pantalla no respondio al encender o se reconecto luego, reintentar cada 500 ms. */
    if (!oled_is_ready()) {
        static uint32_t last_oled_retry_tick = 0U;
        if ((now - last_oled_retry_tick) >= 500U) {
            last_oled_retry_tick = now;
            (void)oled_init();
        }
        if (!oled_is_ready()) {
            return;
        }
    }

    /* Consultar el RTC cada RTC_POLL_MS para no saturar I2C1 durante el movimiento del joystick. */
    if (state_changed || ((now - last_rtc_tick) >= RTC_POLL_MS)) {
        last_rtc_tick = now;
        (void)rtc_get_datetime(&cached_dt);
    }

    /* 3. Limpiar framebuffer local, dibujar la pantalla activa y volcar paginas modificadas. */
    oled_clear();

    switch (current_state) {
    case FSM_STATE_GREETING:
        render_greeting(now - state_enter_tick);
        break;
    case FSM_STATE_JOYSTICK:
        render_joystick(&cached_dt);
        break;
    case FSM_STATE_CALENDARIO:
        render_calendario(&cached_dt);
        break;
    case FSM_STATE_MOTOR_CLOCK:
    default:
        render_motor_clock(&cached_dt);
        break;
    }

    (void)oled_update();
}

/* Devuelve el estado activo de la FSM. */
display_state_t display_fsm_get_state(void)
{
    return current_state;
}

/* Dibuja la franja amarilla superior (y = 0..15): hora HH:MM:SS a la izquierda y titulo a la derecha. */
static void render_header(const rtc_datetime_t *dt, const char *title)
{
    char time_buf[16];

    (void)snprintf(time_buf, sizeof time_buf, "%02u:%02u:%02u",
                   (unsigned int)dt->hours,
                   (unsigned int)dt->minutes,
                   (unsigned int)dt->seconds);

    oled_draw_str(2, 4, time_buf, 1U, true);
    oled_draw_str(64, 4, title, 1U, true);
    oled_draw_hline(0, 14, (int16_t)OLED_WIDTH, true);
}

/* Pantalla 0: saludo inicial de ~5 segundos con barra de progreso animada. */
static void render_greeting(uint32_t elapsed_ms)
{
    uint32_t bar_w;

    oled_draw_str(10, 4, "TALLER V - EXAMEN", 1U, true);
    oled_draw_hline(0, 14, (int16_t)OLED_WIDTH, true);

    oled_draw_str(8, 22, "BIENVENIDO!", 1U, true);
    oled_draw_str(8, 34, "STM32F411 @ 100MHz", 1U, true);

    if (elapsed_ms > GREETING_DURATION_MS) {
        elapsed_ms = GREETING_DURATION_MS;
    }
    bar_w = (elapsed_ms * 108U) / GREETING_DURATION_MS;

    oled_draw_rect(8, 48, 112, 10, true);
    if (bar_w > 0U) {
        oled_fill_rect(10, 50, (int16_t)bar_w, 6, true);
    }
}

/* Pantalla 1 (por defecto): coordenadas X/Y en tiempo real, estado DRV8833 y cuadrado con punto. */
static void render_joystick(const rtc_datetime_t *dt)
{
    int16_t x_norm = 0;
    int16_t y_norm = 0;
    int16_t dot_x;
    int16_t dot_y;
    char line_buf[20];

    render_header(dt, "JOYSTICK");

    joystick_get_norm(&x_norm, &y_norm);

    /* Coordenadas y estado del puente H al lado izquierdo del cuadrado. */
    (void)snprintf(line_buf, sizeof line_buf, "X:%+4d", (int)x_norm);
    oled_draw_str(4, 20, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "Y:%+4d", (int)y_norm);
    oled_draw_str(4, 32, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "DRV:%s", drv8833_get_dir_name());
    oled_draw_str(4, 44, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "PWM:%3lu%%", (unsigned long)drv8833_get_duty());
    oled_draw_str(4, 54, line_buf, 1U, true);

    /* Cuadrado con doble borde en el lado derecho. */
    oled_draw_rect(JOY_BOX_X, JOY_BOX_Y, JOY_BOX_SIZE, JOY_BOX_SIZE, true);
    oled_draw_rect(JOY_BOX_X + 1, JOY_BOX_Y + 1, JOY_BOX_SIZE - 2, JOY_BOX_SIZE - 2, true);

    /* Pixel fijo marcando el origen (0, 0) en el centro del cuadrado. */
    oled_draw_pixel(JOY_CENTER_X, JOY_CENTER_Y, true);

    /* Proyeccion del punto movil proporcional a X e Y normalizados [-100, +100].
       En la OLED el eje Y crece hacia abajo, por eso Y positivo se resta a JOY_CENTER_Y. */
    dot_x = (int16_t)(JOY_CENTER_X + ((x_norm * JOY_TRAVEL_PX) / 100));
    dot_y = (int16_t)(JOY_CENTER_Y - ((y_norm * JOY_TRAVEL_PX) / 100));
    oled_fill_circle(dot_x, dot_y, 2, true);
}

/* Pantalla 2: fecha y hora actual del RTC DS1307 bajo el titulo CALENDARIO. */
static void render_calendario(const rtc_datetime_t *dt)
{
    char line_buf[24];
    uint8_t hr12;
    const char *ampm;

    render_header(dt, "CALENDARIO");

    (void)snprintf(line_buf, sizeof line_buf, "DAY:   %02u", (unsigned int)dt->day);
    oled_draw_str(12, 20, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "MONTH: %02u", (unsigned int)dt->month);
    oled_draw_str(12, 30, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "YEAR:  %04u", (unsigned int)dt->year);
    oled_draw_str(12, 40, line_buf, 1U, true);

    /* Convertir hora interna de 24h (0..23) a formato 12h AM/PM para visualizacion. */
    hr12 = (uint8_t)(dt->hours % 12U);
    if (hr12 == 0U) {
        hr12 = 12U;
    }
    ampm = (dt->hours >= 12U) ? "PM" : "AM";

    (void)snprintf(line_buf, sizeof line_buf, "HORA:  %02u:%02u %s",
                   (unsigned int)hr12, (unsigned int)dt->minutes, ampm);
    oled_draw_str(12, 52, line_buf, 1U, true);
}

/* Pantalla 3: estado del DRV8833, frecuencia del sistema (100 MHz), MCO1 y tasa de muestreo ADC. */
static void render_motor_clock(const rtc_datetime_t *dt)
{
    char line_buf[24];

    render_header(dt, "RELOJ/DRV");

    (void)snprintf(line_buf, sizeof line_buf, "DRV: %-5s %3lu%%",
                   drv8833_get_dir_name(), (unsigned long)drv8833_get_duty());
    oled_draw_str(4, 20, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "SYS: 100 MHz");
    oled_draw_str(4, 31, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "MCO1: %s /%lu",
                   mco_get_source_name(), (unsigned long)mco_get_prescaler());
    oled_draw_str(4, 42, line_buf, 1U, true);

    (void)snprintf(line_buf, sizeof line_buf, "ADC: %lu Hz",
                   (unsigned long)joystick_adc_get_rate());
    oled_draw_str(4, 53, line_buf, 1U, true);
}
