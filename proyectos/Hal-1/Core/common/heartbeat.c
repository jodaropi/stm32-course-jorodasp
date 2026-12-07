
/* Core/common/heartbeat.c */

#include "stm32f4xx_hal.h"
#include "heartbeat.h"
#include "system.h"

#define HB_TIM       TIM2
#define HB_TICK_HZ   10000U        /* Debido a que 1 tick es igual a 0.1 ms, tenemos que el contador trabaja a 10 Khz haciendo la conversion*/
#define HB_LED_PORT  GPIOH
#define HB_LED_PIN   GPIO_PIN_1    /* LED LD2 de la placa */

static TIM_HandleTypeDef htim_hb;  
static volatile uint32_t hb_period_ms;

/* TIM2 utiliza el reloj APB1 (PCLK1). Si el divisor de APB1 no es 1,
   la frecuencia del temporizador es el doble de PCLK1. */
static uint32_t hb_timer_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }

    return 2U * pclk1;
}

/* Inicializamos el LED y el temporizador */
void heartbeat_init(uint32_t toggle_ms)
{
    GPIO_InitTypeDef gpio = {0};

    /* 1. Habilitamos los relojes de GPIOA y TIM2 */
    __HAL_RCC_GPIOH_CLK_ENABLE();
    __HAL_RCC_TIM2_CLK_ENABLE();

    /* 2. Configuramos el pin del LED */
    gpio.Pin   = HB_LED_PIN;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(HB_LED_PORT, &gpio);

    /* 3. Configuramos los registros del temporizador */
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

    /* 4. Configuramos primero el NVIC y luego iniciamos el temporizador
       habilitando sus interrupciones */
    HAL_NVIC_SetPriority(TIM2_IRQn, 3, 0);
    HAL_NVIC_EnableIRQ(TIM2_IRQn);

    if (HAL_TIM_Base_Start_IT(&htim_hb) != HAL_OK) {
        Error_Handler();
    }
}

/* Cambiamos el tiempo de parpadeo sin reinicializar todo el temporizador */
bool heartbeat_set_period(uint32_t toggle_ms)
{
    /* Rechazamos los tiempos fuera del rango permitido */
    if ((toggle_ms < HEARTBEAT_MIN_MS) || (toggle_ms > HEARTBEAT_MAX_MS)) {
        return false;
    }

    hb_period_ms = toggle_ms;

    /* Actualizamos el valor de ARR del temporizador */
    __HAL_TIM_SET_AUTORELOAD(&htim_hb, (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U);

    return true;
}

/* Devolvemos el tiempo de parpadeo actual */
uint32_t heartbeat_get_period(void)
{
    return hb_period_ms;
}

/*Aqui para abajo organizamos todo el tema de las interrupciones */

/* Atendemos la interrupcion generada por TIM2 */
void TIM2_IRQHandler(void)
{
    HAL_TIM_IRQHandler(&htim_hb);
}

/* Funcion de HAL que se ejecuta cuando TIM2 genera un evento de actualizacion */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == HB_TIM) {
        /* Cambiamos el estado del LED */
        HAL_GPIO_TogglePin(HB_LED_PORT, HB_LED_PIN);
    }
}
