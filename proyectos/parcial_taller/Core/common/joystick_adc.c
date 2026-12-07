/*
 * Core/common/joystick_adc.c
 * Adquisicion de joystick analogico (PA1 = ADC1_IN1, PA4 = ADC1_IN4) a 12 bits:
 *   - Disparo externo por hardware usando TIM5_CC1 (bits EXTEN=01 y EXTSEL=TIM5_CC1 en ADC_CR2),
 *     totalmente autonomo y sin interrupciones de Timer en CPU.
 *   - DMA2_Stream0 Canal 0 en modo circular transfiriendo pares intercalados hacia
 *     adc_dma_buf[1024] (512 muestras de canal 1 + 512 muestras de canal 4).
 *   - Arreglos separados adc_buf_x[512] y adc_buf_y[512] (uint16_t) por canal para el
 *     comando UART adc_capture.
 *   - Lectura instantanea sin lag (< 1 ms) consultando directamente el registro NDTR del DMA
 *     mediante __HAL_DMA_GET_COUNTER(&hdma_adc1).
 *   - Pulsador SW en PB0 configurado como interrupcion externa EXTI0 con debounce de 200 ms.
 */
#include <string.h>
#include "stm32f4xx_hal.h"
#include "joystick_adc.h"
#include "system.h"

#define ADC_TIM_TICK_HZ       10000000U  /* Reloj del contador TIM5 a 10 MHz (0.1 us por tick) */
#define BTN_DEBOUNCE_MS            200U  /* Ventana antirrebote por software para PB0 */
#define JOY_DEADZONE                 5   /* Zona muerta +-5% alrededor del origen (0, 0) */

/* Maquina de estados interna para capturar 512 muestras alineadas por canal. */
typedef enum {
    CAP_IDLE = 0,
    CAP_ARMED,
    CAP_READY
} cap_state_t;

/* Manejadores HAL de ADC1, su stream DMA2 y el timer disparador TIM5. */
static ADC_HandleTypeDef hadc1;
static DMA_HandleTypeDef hdma_adc1;
static TIM_HandleTypeDef htim5;

/* Buffer intercalado donde escribe el DMA circular: [ch1_0, ch4_0, ch1_1, ch4_1, ...]. */
static uint16_t adc_dma_buf[ADC_CAPTURE_SAMPLES * 2U];

/* Arreglos independientes de 512 datos uint16_t (12 bits efectivos) uno por cada canal. */
static uint16_t adc_buf_x[ADC_CAPTURE_SAMPLES];
static uint16_t adc_buf_y[ADC_CAPTURE_SAMPLES];

/* Variables compartidas entre ISR del DMA/EXTI y la lectura desde display_fsm/commands. */
static volatile uint16_t live_x_raw = 2048U;
static volatile uint16_t live_y_raw = 2048U;
static volatile cap_state_t cap_state = CAP_ARMED;
static uint32_t current_rate_hz = ADC_RATE_DEFAULT_HZ;

static volatile bool btn_event_pending = false;
static volatile uint32_t btn_last_tick = 0U;

/* Prototipos privados de inicializacion, mapeo matematico y consulta del puntero DMA. */
static uint32_t tim5_clock_hz(void);
static void tim5_trigger_init(uint32_t rate_hz);
static void button_pb0_init(void);
static int16_t map_adc_to_norm(uint16_t raw);
static void joystick_read_latest_dma(uint16_t *ch1_raw, uint16_t *ch4_raw);

/* Inicializa PB0 (EXTI0), TIM5_CC1 (disparo ADC), ADC1 (12 bits, 2 canales) y DMA2_Stream0. */
void joystick_adc_init(void)
{
    ADC_ChannelConfTypeDef sConfig = {0};

    /* 1. Configurar el boton Sw (PB0) con EXTI0. */
    button_pb0_init();

    /* 2. Configurar TIM5_CC1 como disparo externo del ADC (sin interrupcion de Timer). */
    tim5_trigger_init(ADC_RATE_DEFAULT_HZ);

    /* 3. Configurar ADC1: 12 bits, Scan de 2 canales, disparo por flanco de subida de TIM5_CC1. */
    hadc1.Instance                   = ADC1;
    hadc1.Init.ClockPrescaler        = ADC_CLOCK_SYNC_PCLK_DIV4; /* 100 MHz / 4 = 25 MHz */
    hadc1.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc1.Init.ScanConvMode          = ENABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;                  /* Disparo por TIM5, no continuo */
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_RISING; /* ADC_CR2 EXTEN = 01 */
    hadc1.Init.ExternalTrigConv      = ADC_EXTERNALTRIGCONV_T5_CC1;     /* ADC_CR2 EXTSEL = TIM5_CC1 */
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 2U;
    hadc1.Init.DMAContinuousRequests = ENABLE;
    hadc1.Init.EOCSelection          = ADC_EOC_SEQ_CONV;

    if (HAL_ADC_Init(&hadc1) != HAL_OK) {
        Error_Handler();
    }

    /* Rank 1: Canal 1 en PA1 (84 ciclos + 12 = 96 ciclos -> 3.84 us a 25 MHz). */
    sConfig.Channel      = ADC_CHANNEL_1;
    sConfig.Rank         = 1U;
    sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK) {
        Error_Handler();
    }

    /* Rank 2: Canal 4 en PA4 (total 2 canales = 7.68 us -> hasta ~130 kHz). */
    sConfig.Channel      = ADC_CHANNEL_4;
    sConfig.Rank         = 2U;
    sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK) {
        Error_Handler();
    }

    /* 4. Iniciar ADC1 con DMA2_Stream0 en modo circular y arrancar la base de tiempo TIM5_CH1. */
    cap_state = CAP_ARMED;
    if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_dma_buf, ADC_CAPTURE_SAMPLES * 2U) != HAL_OK) {
        Error_Handler();
    }

    if (HAL_TIM_PWM_Start(&htim5, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }
}

/* Hook de HAL invocado por HAL_ADC_Init(): habilita relojes, pines analogicos y DMA2_Stream0. */
void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
    GPIO_InitTypeDef gpio = {0};

    if (hadc->Instance != ADC1) {
        return;
    }

    __HAL_RCC_ADC1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();

    /* PA1 (ADC1_IN1) y PA4 (ADC1_IN4) en modo analogico sin pull-up/down. */
    gpio.Pin  = GPIO_PIN_1 | GPIO_PIN_4;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* DMA2 Stream 0 Canal 0 corresponde a ADC1 en modo circular de medias palabras (16 bits). */
    hdma_adc1.Instance                 = DMA2_Stream0;
    hdma_adc1.Init.Channel             = DMA_CHANNEL_0;
    hdma_adc1.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_adc1.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_adc1.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_adc1.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    hdma_adc1.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
    hdma_adc1.Init.Mode                = DMA_CIRCULAR;
    hdma_adc1.Init.Priority            = DMA_PRIORITY_MEDIUM;
    hdma_adc1.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;

    if (HAL_DMA_Init(&hdma_adc1) != HAL_OK) {
        Error_Handler();
    }

    __HAL_LINKDMA(hadc, DMA_Handle, hdma_adc1);

    HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
}

/* Manejador de interrupcion de DMA2_Stream0 (mitad y fin de transferencia del ADC1). */
void DMA2_Stream0_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_adc1);
}

/* Manejador de interrupcion externa de linea 0 (boton PB0). */
void EXTI0_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_0);
}

/* Callback de EXTI0: aplica antirrebote por tiempo de 200 ms y notifica a la FSM. */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == GPIO_PIN_0) {
        uint32_t now = HAL_GetTick();
        if ((now - btn_last_tick) >= BTN_DEBOUNCE_MS) {
            btn_last_tick = now;
            btn_event_pending = true;
        }
    }
}

/* Callback de mitad de buffer DMA (256 pares): actualiza lectura de respaldo. */
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        uint32_t idx = (ADC_CAPTURE_SAMPLES - 2U);
        live_x_raw = adc_dma_buf[idx];
        live_y_raw = adc_dma_buf[idx + 1U];
    }
}

/* Callback de buffer DMA completo (512 pares): guarda snapshot separado en adc_buf_x y adc_buf_y. */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        uint32_t last_idx = (ADC_CAPTURE_SAMPLES * 2U) - 2U;
        live_x_raw = adc_dma_buf[last_idx];
        live_y_raw = adc_dma_buf[last_idx + 1U];

        if (cap_state == CAP_ARMED) {
            for (uint32_t i = 0U; i < ADC_CAPTURE_SAMPLES; i++) {
                adc_buf_x[i] = adc_dma_buf[i * 2U];
                adc_buf_y[i] = adc_dma_buf[(i * 2U) + 1U];
            }
            cap_state = CAP_READY;
        }
    }
}

/* Cambia la frecuencia de muestreo del ADC recalibrando ARR y CCR1 de TIM5 (10..20000 Hz). */
bool joystick_adc_set_rate(uint32_t rate_hz)
{
    uint32_t period_ticks;

    if ((rate_hz < ADC_RATE_MIN_HZ) || (rate_hz > ADC_RATE_MAX_HZ)) {
        return false;
    }

    current_rate_hz = rate_hz;
    period_ticks = ADC_TIM_TICK_HZ / rate_hz;
    if (period_ticks < 2U) {
        period_ticks = 2U;
    }

    __HAL_TIM_SET_AUTORELOAD(&htim5, period_ticks - 1U);
    __HAL_TIM_SET_COMPARE(&htim5, TIM_CHANNEL_1, period_ticks / 2U);
    __HAL_TIM_SET_COUNTER(&htim5, 0U);
    return true;
}

/* Devuelve la frecuencia de muestreo actual en Hz. */
uint32_t joystick_adc_get_rate(void)
{
    return current_rate_hz;
}

/* Lee en tiempo real el ultimo par completo del DMA y asigna PA4->X, PA1->Y segun montaje fisico. */
void joystick_get_raw(uint16_t *x_raw, uint16_t *y_raw)
{
    uint16_t ch1_raw = live_x_raw;
    uint16_t ch4_raw = live_y_raw;

    joystick_read_latest_dma(&ch1_raw, &ch4_raw);
    live_x_raw = ch1_raw;
    live_y_raw = ch4_raw;

    /* Orientacion fisica del joystick: PA4 corresponde al eje X (izq/der) y PA1 al eje Y (abajo/arriba). */
    if (x_raw != NULL) {
        *x_raw = ch4_raw;
    }
    if (y_raw != NULL) {
        *y_raw = ch1_raw;
    }
}

/* Devuelve coordenadas normalizadas en el rango [-100, +100] con zona muerta en el centro. */
void joystick_get_norm(int16_t *x_norm, int16_t *y_norm)
{
    uint16_t rx = 2048U;
    uint16_t ry = 2048U;

    joystick_get_raw(&rx, &ry);

    if (x_norm != NULL) {
        *x_norm = map_adc_to_norm(rx);
    }
    if (y_norm != NULL) {
        *y_norm = map_adc_to_norm(ry);
    }
}

/* Arma una nueva captura coherente de 512 muestras por canal. */
void joystick_capture_start(void)
{
    __disable_irq();
    cap_state = CAP_ARMED;
    __enable_irq();
}

/* Indica si los arreglos adc_buf_x[512] y adc_buf_y[512] ya estan listos para leer. */
bool joystick_capture_is_ready(void)
{
    return (cap_state == CAP_READY);
}

/* Retorna puntero de solo lectura al arreglo de 512 muestras del canal 1 (PA1). */
const uint16_t *joystick_get_buf_x(void)
{
    return adc_buf_x;
}

/* Retorna puntero de solo lectura al arreglo de 512 muestras del canal 2 (PA4). */
const uint16_t *joystick_get_buf_y(void)
{
    return adc_buf_y;
}

/* Consume atomicamente el evento de pulsacion del boton PB0 para cambiar el estado de la FSM. */
bool joystick_consume_button_event(void)
{
    bool pending;

    __disable_irq();
    pending = btn_event_pending;
    btn_event_pending = false;
    __enable_irq();

    return pending;
}

/* Lee el nivel fisico actual del pulsador PB0 (activo en bajo por pull-up interno). */
bool joystick_is_button_pressed(void)
{
    return (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_0) == GPIO_PIN_RESET);
}

/*
 * Configura TIM5 en modo PWM1 interno (sin asociar pin GPIO ni interrupcion IRQ):
 * Al desbordar el contador CNT=0 el canal CC1 genera un flanco de subida interno que el bloque
 * ADC1 detecta automaticamente mediante ADC_CR2 EXTSEL = TIM5_CC1 y EXTEN = RISING.
 */
static void tim5_trigger_init(uint32_t rate_hz)
{
    TIM_OC_InitTypeDef oc = {0};
    uint32_t period_ticks;

    __HAL_RCC_TIM5_CLK_ENABLE();

    current_rate_hz = rate_hz;
    period_ticks = ADC_TIM_TICK_HZ / rate_hz;

    htim5.Instance               = TIM5;
    htim5.Init.Prescaler         = (tim5_clock_hz() / ADC_TIM_TICK_HZ) - 1U;
    htim5.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim5.Init.Period            = period_ticks - 1U;
    htim5.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim5.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_PWM_Init(&htim5) != HAL_OK) {
        Error_Handler();
    }

    /* Canal 1 interno al 50% de ciclo util: produce exactamente 1 flanco de subida por periodo. */
    oc.OCMode     = TIM_OCMODE_PWM1;
    oc.Pulse      = period_ticks / 2U;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;

    if (HAL_TIM_PWM_ConfigChannel(&htim5, &oc, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }
}

/* Configura PB0 (pulsador SW del joystick) como entrada con pull-up e interrupcion EXTI0. */
static void button_pb0_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();

    gpio.Pin  = GPIO_PIN_0;
    gpio.Mode = GPIO_MODE_IT_FALLING;
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &gpio);

    HAL_NVIC_SetPriority(EXTI0_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

/* Calcula la frecuencia real de TIM5 en APB1 (2 * PCLK1 si APB1 prescaler != 1). */
static uint32_t tim5_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }
    return 2U * pclk1;
}

/*
 * Mapea linealmente una conversion ADC de 12 bits (0..4095, centro teorico 2048) hacia el
 * rango normalizado [-100, +100] y recorta a 0 dentro de +-JOY_DEADZONE para eliminar ruido de reposo.
 */
static int16_t map_adc_to_norm(uint16_t raw)
{
    int32_t val = ((int32_t)raw - 2048L) * 100L / 2048L;

    if (val > 100L) {
        val = 100L;
    } else if (val < -100L) {
        val = -100L;
    }

    if ((val > -JOY_DEADZONE) && (val < JOY_DEADZONE)) {
        val = 0L;
    }

    return (int16_t)val;
}

/*
 * Consulta el registro NDTR del DMA2_Stream0 para extraer el par (ch1, ch4) mas reciente
 * sin esperar a los callbacks de mitad/fin de bloque, eliminando el retardo en pantalla.
 * Explicacion matematica:
 *   - total = 1024 medias palabras; NDTR cuenta descendentemente de 1024 hasta 1.
 *   - written = total - NDTR indica cuantos uint16_t se escribieron en la vuelta actual.
 *   - pairs_done = written / 2 asegura leer solo un par completo [ch1, ch4] ya estabilizado.
 */
static void joystick_read_latest_dma(uint16_t *ch1_raw, uint16_t *ch4_raw)
{
    uint32_t total = ADC_CAPTURE_SAMPLES * 2U;
    uint32_t rem = __HAL_DMA_GET_COUNTER(&hdma_adc1);
    uint32_t written;
    uint32_t pairs_done;
    uint32_t pair_idx;

    if (rem > total) {
        rem = total;
    }
    written = total - rem;
    pairs_done = written / 2U;
    /* Si aun no se ha completado el primer par de la vuelta actual, leer el ultimo de la anterior. */
    if (pairs_done == 0U) {
        pair_idx = (ADC_CAPTURE_SAMPLES - 1U) * 2U;
    } else {
        pair_idx = (pairs_done - 1U) * 2U;
    }

    *ch1_raw = adc_dma_buf[pair_idx];
    *ch4_raw = adc_dma_buf[pair_idx + 1U];
}
