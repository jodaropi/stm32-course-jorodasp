/*
 * Core/common/game_io.c
 * Gestiona las salidas de los 4 LEDs y las entradas de los 4 interruptores del tablero:
 *   LED 1 -> PC6      Interruptor 1 -> PB12
 *   LED 2 -> PC8      Interruptor 2 -> PA11
 *   LED 3 -> PC9      Interruptor 3 -> PA12
 *   LED 4 -> PA6      Interruptor 4 -> PC5
 */
#include "stm32f4xx_hal.h"
#include "game_io.h"

/* Ventanas de confirmacion (en ms a 1 kHz) para modo normal (35 ms) y modo rapido Flappy Bird. */
#define GAME_IO_DEBOUNCE_MS         35U
#define GAME_IO_FAST_PRESS_MS        4U
#define GAME_IO_FAST_RELEASE_MS     12U
#define GAME_IO_EVENT_QUEUE         16U

/* Descriptor de pin GPIO compuesto por puerto y mascara de bit. */
typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
} io_pin_t;

/* Estado interno del filtro antirrebote por conteo continuo de 1 ms. */
typedef struct {
    volatile bool stable;
    uint8_t confirm_cnt;
} sw_debounce_t;

/* Tabla de pines asignados a los 4 LEDs indicadores del tablero. */
static const io_pin_t led_pins[GAME_IO_NUM_CHANNELS] = {
    {GPIOC, GPIO_PIN_6},   /* LED 1 */
    {GPIOC, GPIO_PIN_8},   /* LED 2 */
    {GPIOC, GPIO_PIN_9},   /* LED 3 */
    {GPIOA, GPIO_PIN_6}    /* LED 4 */
};

/* Tabla de pines asignados a los 4 interruptores de entrada con pull-up interno. */
static const io_pin_t sw_pins[GAME_IO_NUM_CHANNELS] = {
    {GPIOB, GPIO_PIN_12},  /* Interruptor 1 */
    {GPIOA, GPIO_PIN_11},  /* Interruptor 2 */
    {GPIOA, GPIO_PIN_12},  /* Interruptor 3 */
    {GPIOC, GPIO_PIN_5}    /* Interruptor 4 */
};

/* Arreglos de estado logico de LEDs, antirrebote de interruptores y cola circular de eventos. */
static bool led_state[GAME_IO_NUM_CHANNELS];
static sw_debounce_t sw_state[GAME_IO_NUM_CHANNELS];
static volatile uint8_t event_queue[GAME_IO_EVENT_QUEUE];
static volatile uint8_t event_head = 0U;
static volatile uint8_t event_tail = 0U;
static volatile game_io_sw_mode_t sw_mode = GAME_IO_MODE_BUTTON;
static volatile bool fast_mode = false;
static volatile bool game_io_ready = false;

/* Prototipos privados de insercion en cola FIFO y lectura cruda del pin. */
static void push_switch_event(uint8_t idx);
static bool read_raw_active(uint8_t idx);

/* Inicializa GPIOA, GPIOB y GPIOC configurando los 4 LEDs como salidas y los 4 interruptores con pull-up. */
void game_io_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* Configura los 4 pines de LEDs en modo salida push-pull inicialmente apagados. */
    for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
        gpio.Pin   = led_pins[i].pin;
        gpio.Mode  = GPIO_MODE_OUTPUT_PP;
        gpio.Pull  = GPIO_NOPULL;
        gpio.Speed = GPIO_SPEED_FREQ_LOW;
        HAL_GPIO_Init(led_pins[i].port, &gpio);
        HAL_GPIO_WritePin(led_pins[i].port, led_pins[i].pin, GPIO_PIN_RESET);
        led_state[i] = false;
    }

    /* Configura los 4 interruptores como entradas con resistencia pull-up interna (activo en bajo). */
    for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
        gpio.Pin  = sw_pins[i].pin;
        gpio.Mode = GPIO_MODE_INPUT;
        gpio.Pull = GPIO_PULLUP;
        HAL_GPIO_Init(sw_pins[i].port, &gpio);

        sw_state[i].stable = read_raw_active(i);
        sw_state[i].confirm_cnt = 0U;
    }

    game_io_clear_switch_events();
    game_io_ready = true;
}

/* Mantiene compatibilidad con el lazo cooperativo; el muestreo ocurre en SysTick cada 1 ms. */
void game_io_task(void)
{
}

/* Muestrea los 4 interruptores cada 1 ms desde SysTick para capturar pulsaciones rapidas sin bloqueos I2C. */
void game_io_tick_isr(void)
{
    if (!game_io_ready) {
        return;
    }

    for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
        bool raw = read_raw_active(i);

        if (raw == sw_state[i].stable) {
            sw_state[i].confirm_cnt = 0U;
        } else {
            uint8_t limit;
            if (fast_mode) {
                limit = raw ? GAME_IO_FAST_PRESS_MS : GAME_IO_FAST_RELEASE_MS;
            } else {
                limit = GAME_IO_DEBOUNCE_MS;
            }
            sw_state[i].confirm_cnt++;
            if (sw_state[i].confirm_cnt >= limit) {
                bool prev = sw_state[i].stable;
                sw_state[i].stable = raw;
                sw_state[i].confirm_cnt = 0U;

                /* En modo boton encola al oprimir; en modo toggle encola en cada cambio. */
                if (sw_mode == GAME_IO_MODE_BUTTON) {
                    if (!prev && raw) {
                        push_switch_event(i);
                    }
                } else {
                    push_switch_event(i);
                }
            }
        }
    }
}

/* Enciende o apaga uno de los 4 LEDs (indice 0..3) y actualiza su copia de estado. */
void game_io_set_led(uint8_t idx, bool on)
{
    if (idx >= GAME_IO_NUM_CHANNELS) {
        return;
    }

    led_state[idx] = on;
    HAL_GPIO_WritePin(led_pins[idx].port, led_pins[idx].pin,
                      on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* Aplica el mismo estado logico (encendido o apagado) a los 4 LEDs simultaneamente. */
void game_io_set_all_leds(bool on)
{
    for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
        game_io_set_led(i, on);
    }
}

/* Devuelve el estado logico actual del LED especificado. */
bool game_io_get_led(uint8_t idx)
{
    if (idx >= GAME_IO_NUM_CHANNELS) {
        return false;
    }
    return led_state[idx];
}

/* Extrae atomicamente el siguiente evento de interruptor pendiente en orden FIFO. */
bool game_io_consume_switch_event(uint8_t *idx_out)
{
    bool has_event = false;

    __disable_irq();
    if (event_head != event_tail) {
        if (idx_out != NULL) {
            *idx_out = event_queue[event_tail];
        }
        event_tail = (uint8_t)((event_tail + 1U) % GAME_IO_EVENT_QUEUE);
        has_event = true;
    }
    __enable_irq();

    return has_event;
}

/* Vacia atomicamente la cola FIFO descartando pulsaciones previas pendientes. */
void game_io_clear_switch_events(void)
{
    __disable_irq();
    event_head = 0U;
    event_tail = 0U;
    __enable_irq();
}

/* Indica si el interruptor idx (0..3) se encuentra actualmente activo tras el filtro antirrebote. */
bool game_io_is_switch_active(uint8_t idx)
{
    if (idx >= GAME_IO_NUM_CHANNELS) {
        return false;
    }
    return sw_state[idx].stable;
}

/* Construye una mascara de 4 bits representando el estado activo de los 4 interruptores. */
uint8_t game_io_get_active_mask(void)
{
    uint8_t mask = 0U;

    for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
        if (sw_state[i].stable) {
            mask |= (uint8_t)(1U << i);
        }
    }
    return mask;
}

/* Configura el modo de disparo de los interruptores (pulsador momentaneo o palanca). */
void game_io_set_sw_mode(game_io_sw_mode_t mode)
{
    sw_mode = mode;
}

/* Devuelve el modo de deteccion vigente para los 4 interruptores. */
game_io_sw_mode_t game_io_get_sw_mode(void)
{
    return sw_mode;
}

/* Habilita o deshabilita el antirrebote rapido de pulsaciones usado exclusivamente en Flappy Bird. */
void game_io_set_fast_mode(bool enabled)
{
    fast_mode = enabled;
}

/* Inserta un indice de interruptor en la cola circular si aun hay espacio libre. */
static void push_switch_event(uint8_t idx)
{
    uint8_t next = (uint8_t)((event_head + 1U) % GAME_IO_EVENT_QUEUE);

    if (next != event_tail) {
        event_queue[event_head] = idx;
        event_head = next;
    }
}

/* Lee el nivel fisico del pin correspondiente; retorna true cuando se cierra a GND. */
static bool read_raw_active(uint8_t idx)
{
    return (HAL_GPIO_ReadPin(sw_pins[idx].port, sw_pins[idx].pin) == GPIO_PIN_RESET);
}
