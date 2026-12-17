/*
 * Core/common/encoder.c
 * Decodificador en cuadratura por tabla Gray y lectura antirrebote para encoder rotativo:
 *   - CLK = PB14 (entrada con pull-up)
 *   - DT  = PB1  (entrada con pull-up)
 *   - SW  = PB2  (entrada con pull-up, activo en bajo)
 */
#include "stm32f4xx_hal.h"
#include "encoder.h"

/* Constantes de confirmacion del pulsador y reseteo de fase en reposo (en ms a 1 kHz). */
#define ENC_SW_PRESS_MS     15U
#define ENC_SW_RELEASE_MS   25U
#define ENC_IDLE_RESET_MS   25U
#define ENC_STEPS_PER_DETENT 4

/* Tabla de transicion de cuadratura indexada por (estado_previo << 2) | estado_actual. */
static const int8_t qdec_table[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0
};

/* Variables de estado compartidas entre la rutina de 1 ms en SysTick y el lazo principal. */
static volatile bool encoder_ready = false;
static uint8_t prev_ab = 0x03U;
static int8_t step_accum = 0;
static uint16_t idle_ms = 0U;
static volatile int32_t pending_steps = 0;

/* Estado del filtro antirrebote para el pulsador SW conectado a PB2. */
static volatile bool sw_stable = false;
static uint8_t sw_confirm_cnt = 0U;
static volatile bool sw_event_pending = false;

/* Prototipo privado para leer los dos canales de cuadratura en un par binario de 2 bits. */
static uint8_t read_ab_pins(void);

/* Inicializa GPIOB (PB14, PB1, PB2) como entradas digitales con resistencia pull-up interna. */
void encoder_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();

    gpio.Pin  = GPIO_PIN_14 | GPIO_PIN_1 | GPIO_PIN_2;
    gpio.Mode = GPIO_MODE_INPUT;
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &gpio);

    prev_ab = read_ab_pins();
    step_accum = 0;
    idle_ms = 0U;
    pending_steps = 0;

    sw_stable = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_2) == GPIO_PIN_RESET);
    sw_confirm_cnt = 0U;
    sw_event_pending = false;
    encoder_ready = true;
}

/* Muestrea CLK/DT/SW cada 1 ms desde SysTick para no perder giros durante refrescos I2C. */
void encoder_tick_isr(void)
{
    uint8_t curr_ab;
    int8_t delta;
    bool raw_sw;

    if (!encoder_ready) {
        return;
    }

    /* Decodifica el movimiento en cuadratura mediante la tabla de codigo Gray. */
    curr_ab = read_ab_pins();
    delta = qdec_table[(uint8_t)((prev_ab << 2U) | curr_ab)];
    prev_ab = curr_ab;

    if (delta != 0) {
        step_accum = (int8_t)(step_accum + delta);
        idle_ms = 0U;

        if (step_accum >= ENC_STEPS_PER_DETENT) {
            pending_steps++;
            step_accum = (int8_t)(step_accum - ENC_STEPS_PER_DETENT);
        } else if (step_accum <= -ENC_STEPS_PER_DETENT) {
            pending_steps--;
            step_accum = (int8_t)(step_accum + ENC_STEPS_PER_DETENT);
        }
    } else if (curr_ab == 0x03U) {
        /* Descarta medios pasos residuales si la perilla permanece en reposo sobre un detent. */
        if (idle_ms < ENC_IDLE_RESET_MS) {
            idle_ms++;
        } else {
            step_accum = 0;
        }
    } else {
        idle_ms = 0U;
    }

    /* Aplica filtro antirrebote al pulsador SW (PB2) y genera evento al oprimir. */
    raw_sw = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_2) == GPIO_PIN_RESET);
    if (raw_sw == sw_stable) {
        sw_confirm_cnt = 0U;
    } else {
        uint8_t limit = raw_sw ? ENC_SW_PRESS_MS : ENC_SW_RELEASE_MS;
        sw_confirm_cnt++;
        if (sw_confirm_cnt >= limit) {
            bool prev_sw = sw_stable;
            sw_stable = raw_sw;
            sw_confirm_cnt = 0U;
            if (!prev_sw && raw_sw) {
                sw_event_pending = true;
            }
        }
    }
}

/* Extrae y reinicia atomicamente la cantidad neta de pasos acumulados desde la ultima lectura. */
int32_t encoder_consume_steps(void)
{
    int32_t steps;

    __disable_irq();
    steps = pending_steps;
    pending_steps = 0;
    __enable_irq();

    return steps;
}

/* Limpia atomicamente cualquier giro o pulsacion pendiente del encoder. */
void encoder_clear(void)
{
    __disable_irq();
    pending_steps = 0;
    step_accum = 0;
    sw_event_pending = false;
    __enable_irq();
}

/* Consume atomicamente un evento pendiente del pulsador SW (PB2). */
bool encoder_consume_button_event(void)
{
    bool pending;

    __disable_irq();
    pending = sw_event_pending;
    sw_event_pending = false;
    __enable_irq();

    return pending;
}

/* Devuelve true si el pulsador PB2 se encuentra actualmente oprimido tras el filtro antirrebote. */
bool encoder_is_button_pressed(void)
{
    return sw_stable;
}

/* Devuelve el nivel logico instantaneo (0 o 1) de CLK (PB14), DT (PB1) y SW (PB2). */
void encoder_get_raw_pins(uint8_t *clk, uint8_t *dt, uint8_t *sw)
{
    if (clk != NULL) {
        *clk = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_14) == GPIO_PIN_SET) ? 1U : 0U;
    }
    if (dt != NULL) {
        *dt = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_1) == GPIO_PIN_SET) ? 1U : 0U;
    }
    if (sw != NULL) {
        *sw = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_2) == GPIO_PIN_SET) ? 1U : 0U;
    }
}

/* Lee el par de bits (CLK << 1) | DT correspondiente a los pines PB14 y PB1. */
static uint8_t read_ab_pins(void)
{
    uint8_t clk = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_14) == GPIO_PIN_SET) ? 1U : 0U;
    uint8_t dt  = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_1)  == GPIO_PIN_SET) ? 1U : 0U;

    return (uint8_t)((clk << 1U) | dt);
}
