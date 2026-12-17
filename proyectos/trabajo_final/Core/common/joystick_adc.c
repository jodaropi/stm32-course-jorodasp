/*
 * Core/common/joystick_adc.c
 * Adquisicion continua de joystick analogico en STM32F411RE:
 *   - VRx = PA0 (ADC1_IN0)
 *   - VRy = PB0 (ADC1_IN8)
 *   - SW  = PC0 (interrupcion externa EXTI0 con pull-up interno y debounce 180 ms)
 * Disparo hardware mediante TIM3_CC1 sin interrupciones de timer y DMA2_Stream0 circular.
 */
#include "stm32f4xx_hal.h"
#include "joystick_adc.h"
#include "system.h"

/* Constantes de base de tiempo de disparo ADC, antirrebote de SW y umbrales de navegacion. */
#define ADC_TIM_TICK_HZ       10000000U  /* Base de tiempo TIM3 a 10 MHz */
#define BTN_DEBOUNCE_MS            180U  /* Antirrebote en EXTI0 para PC0 */
#define BTN_LONG_PRESS_MS         1200U  /* Pulsacion larga para regresar al menu */
#define JOY_DEADZONE                 6   /* Zona muerta +-6 % */
#define JOY_NAV_HIGH_THRESH         55   /* Umbral de activacion direccional */
#define JOY_NAV_LOW_THRESH          25   /* Umbral de liberacion (histeresis) */
#define JOY_NAV_REPEAT_MS          380U  /* Auto-repeticion si se mantiene inclinado */

/* Manejadores HAL de ADC1, su stream DMA2 y el temporizador disparador TIM3. */
static ADC_HandleTypeDef hadc1;
static DMA_HandleTypeDef hdma_adc1;
static TIM_HandleTypeDef htim3;

/* Buffer intercalado donde escribe DMA2_Stream0: [ch0_0, ch8_0, ch0_1, ch8_1, ...]. */
static uint16_t adc_dma_buf[ADC_CAPTURE_SAMPLES * 2U];

/* Ultimas lecturas crudas de respaldo y frecuencia de muestreo activa. */
static volatile uint16_t live_x_raw = 2048U;
static volatile uint16_t live_y_raw = 2048U;
static uint32_t current_rate_hz = ADC_RATE_DEFAULT_HZ;

/* Estado de interrupcion EXTI0 para el pulsador SW (PC0). */
static volatile bool btn_event_pending = false;
static volatile uint32_t btn_last_tick = 0U;

/* Estado del detector de pulsacion mantenida en PC0. */
static bool long_press_armed = false;
static bool long_press_fired = false;
static bool long_press_event = false;
static uint32_t btn_hold_start_ms = 0U;

/* Estado de navegacion direccional con histeresis para evitar saltos multiples en menus. */
static joy_dir_t nav_held_dir = JOY_DIR_NONE;
static uint32_t nav_last_fire_ms = 0U;

/* Prototipos privados de configuracion hardware, mapeo lineal y lectura de buffer circular. */
static uint32_t tim3_clock_hz(void);
static void tim3_trigger_init(uint32_t rate_hz);
static void button_pc0_init(void);
static int16_t map_adc_to_norm(uint16_t raw);
static void joystick_read_latest_dma(uint16_t *ch0_raw, uint16_t *ch8_raw);

/* Inicializa PC0 (EXTI0), TIM3_CC1 (disparo ADC), ADC1 (PA0 + PB0) y DMA2_Stream0. */
void joystick_adc_init(void)
{
    ADC_ChannelConfTypeDef sConfig = {0};

    button_pc0_init();
    tim3_trigger_init(ADC_RATE_DEFAULT_HZ);

    /* Configura ADC1 en modo Scan de 2 canales con disparo externo por flanco ascendente de TIM3_CC1. */
    hadc1.Instance                   = ADC1;
    hadc1.Init.ClockPrescaler        = ADC_CLOCK_SYNC_PCLK_DIV4; /* 25 MHz */
    hadc1.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc1.Init.ScanConvMode          = ENABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_RISING;
    hadc1.Init.ExternalTrigConv      = ADC_EXTERNALTRIGCONV_T3_CC1;
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 2U;
    hadc1.Init.DMAContinuousRequests = ENABLE;
    hadc1.Init.EOCSelection          = ADC_EOC_SEQ_CONV;

    if (HAL_ADC_Init(&hadc1) != HAL_OK) {
        Error_Handler();
    }

    /* Rank 1: Canal 0 en PA0 correspondiente al primer eje del joystick. */
    sConfig.Channel      = ADC_CHANNEL_0;
    sConfig.Rank         = 1U;
    sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK) {
        Error_Handler();
    }

    /* Rank 2: Canal 8 en PB0 correspondiente al segundo eje del joystick. */
    sConfig.Channel      = ADC_CHANNEL_8;
    sConfig.Rank         = 2U;
    sConfig.SamplingTime = ADC_SAMPLETIME_84CYCLES;
    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK) {
        Error_Handler();
    }

    /* Arranca la transferencia circular por DMA y luego el generador de disparo TIM3_CH1. */
    if (HAL_ADC_Start_DMA(&hadc1, (uint32_t *)adc_dma_buf, ADC_CAPTURE_SAMPLES * 2U) != HAL_OK) {
        Error_Handler();
    }

    if (HAL_TIM_PWM_Start(&htim3, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }
}

/* Hook de HAL invocado por HAL_ADC_Init(): habilita relojes de PA0, PB0, ADC1 y DMA2_Stream0. */
void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
    GPIO_InitTypeDef gpio = {0};

    if (hadc->Instance != ADC1) {
        return;
    }

    __HAL_RCC_ADC1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();

    /* Configura PA0 (ADC1_IN0) en modo analogico sin resistencias pull. */
    gpio.Pin  = GPIO_PIN_0;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Configura PB0 (ADC1_IN8) en modo analogico sin resistencias pull. */
    gpio.Pin  = GPIO_PIN_0;
    gpio.Mode = GPIO_MODE_ANALOG;
    gpio.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* Configura DMA2 Stream 0 Canal 0 en modo circular para medias palabras de 16 bits. */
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

/* Vector NVIC de DMA2_Stream0: atiende las interrupciones de mitad y fin de buffer del ADC1. */
void DMA2_Stream0_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_adc1);
}

/* Manejador de interrupcion externa EXTI0 asociado al pulsador SW en PC0. */
void EXTI0_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_0);
}

/* Callback HAL de EXTI0: aplica antirrebote temporal de 180 ms y registra la pulsacion corta. */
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

/* Callback de mitad de buffer DMA: actualiza el respaldo de lecturas crudas del joystick. */
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        uint32_t idx = (ADC_CAPTURE_SAMPLES - 2U);
        live_x_raw = adc_dma_buf[idx];
        live_y_raw = adc_dma_buf[idx + 1U];
    }
}

/* Callback de fin de buffer DMA: guarda el ultimo par convertido como respaldo. */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        uint32_t last_idx = (ADC_CAPTURE_SAMPLES * 2U) - 2U;
        live_x_raw = adc_dma_buf[last_idx];
        live_y_raw = adc_dma_buf[last_idx + 1U];
    }
}

/* Supervisa el tiempo de retencion de PC0 para detectar pulsaciones largas de retorno al menu. */
void joystick_task(void)
{
    bool pressed = joystick_is_button_pressed();
    uint32_t now = HAL_GetTick();

    if (pressed) {
        if (!long_press_armed) {
            long_press_armed = true;
            long_press_fired = false;
            btn_hold_start_ms = now;
        } else if (!long_press_fired && ((now - btn_hold_start_ms) >= BTN_LONG_PRESS_MS)) {
            long_press_fired = true;
            long_press_event = true;
            joystick_clear_button_events();
        }
    } else {
        long_press_armed = false;
        long_press_fired = false;
    }
}

/* Cambia la frecuencia de disparo de TIM3_CC1 en el rango permitido de 10 a 10000 Hz. */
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

    __HAL_TIM_SET_AUTORELOAD(&htim3, period_ticks - 1U);
    __HAL_TIM_SET_COMPARE(&htim3, TIM_CHANNEL_1, period_ticks / 2U);
    __HAL_TIM_SET_COUNTER(&htim3, 0U);
    return true;
}

/* Devuelve la frecuencia de muestreo actualmente configurada en TIM3. */
uint32_t joystick_adc_get_rate(void)
{
    return current_rate_hz;
}

/* Lee el par de conversiones mas reciente del DMA circular (PA0 -> VRx, PB0 -> VRy). */
void joystick_get_raw(uint16_t *x_raw, uint16_t *y_raw)
{
    uint16_t ch0_raw = live_x_raw;
    uint16_t ch8_raw = live_y_raw;

    joystick_read_latest_dma(&ch0_raw, &ch8_raw);
    live_x_raw = ch0_raw;
    live_y_raw = ch8_raw;

    if (x_raw != NULL) {
        *x_raw = ch0_raw;
    }
    if (y_raw != NULL) {
        *y_raw = ch8_raw;
    }
}

/* Convierte VRx/VRy al rango normalizado [-100, +100] segun la orientacion fisica del modulo:
 *   - Derecha fisica (sentido contrario a terminales, +PA0) -> +Y (Arriba)
 *   - Izquierda fisica (-PA0) -> -Y (Abajo)
 *   - Arriba fisico (-PB0) -> -X (Izquierda)
 *   - Abajo fisico (+PB0) -> +X (Derecha)
 */
void joystick_get_norm(int16_t *x_norm, int16_t *y_norm)
{
    uint16_t rx = 2048U;
    uint16_t ry = 2048U;
    int16_t raw_x_norm;
    int16_t raw_y_norm;

    joystick_get_raw(&rx, &ry);
    raw_x_norm = map_adc_to_norm(rx);
    raw_y_norm = map_adc_to_norm(ry);

    if (x_norm != NULL) {
        *x_norm = raw_y_norm;
    }
    if (y_norm != NULL) {
        *y_norm = raw_x_norm;
    }
}

/*
 * Detecta eventos discretos de navegacion en menus con histeresis:
 *   - Se dispara al superar +-55 % en X o Y (+Y = arriba, -Y = abajo).
 *   - Regresa a reposo al bajar de +-25 %, o auto-repite tras 380 ms.
 */
joy_dir_t joystick_poll_nav_dir(void)
{
    int16_t x = 0;
    int16_t y = 0;
    int16_t abs_x;
    int16_t abs_y;
    joy_dir_t candidate = JOY_DIR_NONE;
    uint32_t now = HAL_GetTick();

    joystick_get_norm(&x, &y);
    abs_x = (x < 0) ? (int16_t)(-x) : x;
    abs_y = (y < 0) ? (int16_t)(-y) : y;

    /* Toma el eje con mayor deflexion para evitar falsas diagonales en los menus. */
    if (abs_x >= abs_y) {
        if (x >= JOY_NAV_HIGH_THRESH) {
            candidate = JOY_DIR_RIGHT;
        } else if (x <= -JOY_NAV_HIGH_THRESH) {
            candidate = JOY_DIR_LEFT;
        }
    } else {
        if (y >= JOY_NAV_HIGH_THRESH) {
            candidate = JOY_DIR_UP;
        } else if (y <= -JOY_NAV_HIGH_THRESH) {
            candidate = JOY_DIR_DOWN;
        }
    }

    /* Libera la direccion retenida cuando ambos ejes retornan por debajo del umbral de histeresis. */
    if ((abs_x < JOY_NAV_LOW_THRESH) && (abs_y < JOY_NAV_LOW_THRESH)) {
        nav_held_dir = JOY_DIR_NONE;
        return JOY_DIR_NONE;
    }

    /* Dispara inmediatamente si el usuario cambio hacia una direccion distinta a la anterior. */
    if ((candidate != JOY_DIR_NONE) && (candidate != nav_held_dir)) {
        nav_held_dir = candidate;
        nav_last_fire_ms = now;
        return candidate;
    }

    /* Aplica auto-repeticion controlada si la palanca permanece inclinada en la misma direccion. */
    if ((candidate != JOY_DIR_NONE) && (candidate == nav_held_dir) &&
        ((now - nav_last_fire_ms) >= JOY_NAV_REPEAT_MS)) {
        nav_last_fire_ms = now;
        return candidate;
    }

    return JOY_DIR_NONE;
}

/* Consume de forma atomica una pulsacion corta registrada por la interrupcion EXTI0. */
bool joystick_consume_button_event(void)
{
    bool pending;

    __disable_irq();
    pending = btn_event_pending;
    btn_event_pending = false;
    __enable_irq();

    return pending;
}

/* Descarta cualquier evento pendiente del pulsador PC0 sin procesarlo. */
void joystick_clear_button_events(void)
{
    __disable_irq();
    btn_event_pending = false;
    __enable_irq();
}

/* Consume el evento de pulsacion larga cuando PC0 permanecio oprimido mas de 1.2 s. */
bool joystick_consume_long_press_event(void)
{
    bool fired = long_press_event;
    long_press_event = false;
    return fired;
}

/* Lee el nivel logico instantaneo del pin PC0 (retorna true cuando esta en bajo). */
bool joystick_is_button_pressed(void)
{
    return (HAL_GPIO_ReadPin(GPIOC, GPIO_PIN_0) == GPIO_PIN_RESET);
}

/* Configura TIM3_CC1 como disparo interno periodico de ADC1 sin utilizar pines GPIO. */
static void tim3_trigger_init(uint32_t rate_hz)
{
    TIM_OC_InitTypeDef oc = {0};
    uint32_t period_ticks;

    __HAL_RCC_TIM3_CLK_ENABLE();

    current_rate_hz = rate_hz;
    period_ticks = ADC_TIM_TICK_HZ / rate_hz;

    htim3.Instance               = TIM3;
    htim3.Init.Prescaler         = (tim3_clock_hz() / ADC_TIM_TICK_HZ) - 1U;
    htim3.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim3.Init.Period            = period_ticks - 1U;
    htim3.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_PWM_Init(&htim3) != HAL_OK) {
        Error_Handler();
    }

    oc.OCMode     = TIM_OCMODE_PWM1;
    oc.Pulse      = period_ticks / 2U;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;

    if (HAL_TIM_PWM_ConfigChannel(&htim3, &oc, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }
}

/* Configura PC0 (SW) como interrupcion externa EXTI0 por flanco de bajada con pull-up. */
static void button_pc0_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOC_CLK_ENABLE();

    gpio.Pin  = GPIO_PIN_0;
    gpio.Mode = GPIO_MODE_IT_FALLING;
    gpio.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOC, &gpio);

    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0);
    HAL_NVIC_SetPriority(EXTI0_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

/* Calcula la frecuencia de reloj efectiva de TIM3 en APB1 (2 * PCLK1 cuando APB1 != /1). */
static uint32_t tim3_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }
    return 2U * pclk1;
}

/* Escala una muestra de 12 bits (0..4095) al rango [-100, +100] aplicando zona muerta central. */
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

/* Consulta el contador NDTR de DMA2_Stream0 para extraer el ultimo par completo escrito. */
static void joystick_read_latest_dma(uint16_t *ch0_raw, uint16_t *ch8_raw)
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
    if (pairs_done == 0U) {
        pair_idx = (ADC_CAPTURE_SAMPLES - 1U) * 2U;
    } else {
        pair_idx = (pairs_done - 1U) * 2U;
    }

    *ch0_raw = adc_dma_buf[pair_idx];
    *ch8_raw = adc_dma_buf[pair_idx + 1U];
}
