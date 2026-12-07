
/*
 * Core/common/heartbeat.c
 * Senal de vida (Heartbeat) independiente por interrupcion del temporizador TIM2:
 *   - Conmuta el LED en el pin PH1 cada toggle_ms (250 ms por defecto -> parpadeo a 2 Hz).
 *   - Permite ajustar el periodo dinamicamente mediante el comando UART "blink <ms>".
 */

#include "stm32f4xx_hal.h"
#include "heartbeat.h"
#include "system.h"

#define HB_TIM       TIM2
#define HB_TICK_HZ   10000U        /* Base de tiempo de 10 kHz (1 tick = 0.1 ms = 100 us) */
#define HB_LED_PORT  GPIOH
#define HB_LED_PIN   GPIO_PIN_1    /* Pin PH1 conectado al LED de estado de la placa */

/* Manejador HAL de TIM2 y copia del periodo actual de conmutacion en ms. */
static TIM_HandleTypeDef htim_hb;
static volatile uint32_t hb_period_ms;

/*
 * TIM2 esta conectado al bus APB1 (PCLK1 = 50 MHz cuando SYSCLK = 100 MHz).
 * En la familia STM32F4, cuando el prescaler de APB1 es distinto de /1 (/2 en este proyecto),
 * el reloj entregado a los temporizadores de APB1 se multiplica internamente por 2 (100 MHz).
 */
static uint32_t hb_timer_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }

    return 2U * pclk1;
}

/*
 * Inicializa PH1 como salida push-pull y programa TIM2 para disparar una interrupcion cada
 * 'toggle_ms' milisegundos (PSC = 9999 a 100 MHz -> 10 kHz; ARR = toggle_ms * 10 - 1).
 */
void heartbeat_init(uint32_t toggle_ms)
{
    GPIO_InitTypeDef gpio = {0};

    /* 1. Habilitamos los relojes del puerto GPIOH y del temporizador TIM2 */
    __HAL_RCC_GPIOH_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();

    /* 2. Configuramos el pin PH1 del LED como salida digital push-pull de baja velocidad */
    gpio.Pin   = HB_LED_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(HB_LED_PORT, &gpio);

    /* 3. Configuramos prescaler y autorecarga de TIM2 con AutoReloadPreload activo */
    hb_period_ms = toggle_ms;
    htim_hb.Instance               = HB_TIM;
    htim_hb.Init.Prescaler         = (hb_timer_clock_hz() / HB_TICK_HZ) - 1U;
    htim_hb.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim_hb.Init.Period            = (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U;
    htim_hb.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim_hb.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_Base_Init(&htim_hb) != HAL_OK) {
        Error_Handler();
    }

    /* 4. Configuramos prioridad 3 en el NVIC (menor que UART DMA de prioridad 2)
       y arrancamos TIM2 habilitando su interrupcion de desbordamiento (UIE). */
    HAL_NVIC_SetPriority(TIM2_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);

    if (HAL_TIM_Base_Start_IT(&htim_hb) != HAL_OK) {
        Error_Handler();
    }
}

/* Cambia el tiempo de parpadeo sin reinicializar todo el temporizador */
bool heartbeat_set_period(uint32_t toggle_ms)
{
    /* Rechazamos los tiempos fuera del rango permitido */
    if ((toggle_ms < HEARTBEAT_MIN_MS) || (toggle_ms > HEARTBEAT_MAX_MS)) {
        return false;
    }

    hb_period_ms = toggle_ms;

    /* Actualizamos al vuelo el registro ARR de TIM2 gracias a AutoReloadPreload */
    __HAL_TIM_SET_AUTORELOAD(&htim_hb, (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U);

    return true;
}

/* Devolvemos el tiempo actual de conmutacion en milisegundos */
uint32_t heartbeat_get_period(void)
{
    return hb_period_ms;
}

/* Rutinas de atencion a interrupcion (ISR) del heartbeat */

/* Vector NVIC de TIM2: delega limpieza de banderas y disparo de callback a HAL */
void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim_hb);
}

/* Callback de HAL invocado en cada desbordamiento de TIM2: invierte el pin PH1 */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == HB_TIM) {
        /* Cambiamos el estado del LED (ON <-> OFF) */
        HAL_GPIO_TogglePin(HB_LED_PORT, HB_LED_PIN);
    }
}
