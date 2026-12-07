#include "stm32f4xx_hal.h"
#include "pwm.h"
#include "system.h"

#define PWM_TICK_HZ      1000000U    /* Frecuencia del contador: un incremento cada microsegundo. */
#define PWM_PERIOD_TICKS 1000U       /* 1000 incrementos forman un periodo de 1 ms. */

static TIM_HandleTypeDef htim_pwm;  /* Control del temporizador, accesible únicamente desde este archivo. */
static bool pwm_started = false;    /* Indica si el PWM ya fue puesto en marcha. */
static uint32_t pwm_duty = 0U;      /* Guarda el porcentaje de trabajo configurado. */

static uint32_t pwm_timer_clock_hz(void);

void pwm_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    TIM_OC_InitTypeDef oc  = {0};

    /* Habilita los relojes necesarios para utilizar TIM3 y el puerto A. */
    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    /* Configura PA6 para que funcione como salida del canal PWM de TIM3. */
    gpio.Pin       = GPIO_PIN_6;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF2_TIM3;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Define los parámetros básicos del contador del temporizador. */
    htim_pwm.Instance               = TIM3;
    htim_pwm.Init.Prescaler         = (uint32_t)(pwm_timer_clock_hz() / PWM_TICK_HZ) - 1U;
    htim_pwm.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim_pwm.Init.Period            = PWM_PERIOD_TICKS - 1U;
    htim_pwm.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim_pwm.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    /* Inicializa TIM3 en modo de generación PWM. */
    if (HAL_TIM_PWM_Init(&htim_pwm) != HAL_OK) {
        Error_Handler();
    }

    /* Selecciona el modo PWM 1 y comienza con una salida en 0 %. */
    oc.OCMode       = TIM_OCMODE_PWM1;
    oc.Pulse        = 0U;
    oc.OCPolarity   = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode   = TIM_OCFAST_DISABLE;

    /* Aplica la configuración al canal 1 del temporizador. */
    if (HAL_TIM_PWM_ConfigChannel(&htim_pwm, &oc, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }

    /* Activa la generación de la señal en el pin configurado. */
    if (HAL_TIM_PWM_Start(&htim_pwm, TIM_CHANNEL_1) != HAL_OK) {
        Error_Handler();
    }

    pwm_started = true;
}

bool pwm_set_duty(uint32_t percent)
{
    uint32_t pulse;

    /* No permite porcentajes superiores al rango admitido. */
    if (percent > 100U) {
        return false;
    }

    /* Conserva el nuevo porcentaje y calcula cuánto debe durar el pulso. */
    pwm_duty = percent;
    pulse = (PWM_PERIOD_TICKS * percent) / 100U;

    /* Actualiza el tiempo durante el cual la señal permanece activa. */
    __HAL_TIM_SET_COMPARE(&htim_pwm, TIM_CHANNEL_1, pulse);

    return true;
}

uint32_t pwm_get_duty(void)
{
    /* Entrega el último porcentaje establecido. */
    return pwm_duty;
}

static uint32_t pwm_timer_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    /* Si el prescaler del bus APB1 es 1, el temporizador usa directamente PCLK1. */
    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }

    /* Con otro prescaler, el reloj de los temporizadores APB1 es el doble de PCLK1. */
    return 2U * pclk1;
}