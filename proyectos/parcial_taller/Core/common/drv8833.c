/*
 * Core/common/drv8833.c
 * Controlador del puente H DRV8833 mediante dos canales PWM por hardware a 1 kHz:
 *   - IN1 = PA11 -> TIM1_CH4 (AF1, reloj APB2 = 100 MHz)
 *   - IN2 = PC8  -> TIM3_CH3 (AF2, reloj APB1x2 = 100 MHz)
 *   - SLEEP conectado fisicamente a 3.3 V (driver siempre habilitado).
 * Tabla de verdad resumida del DRV8833:
 *   - IN1 = PWM, IN2 = 0    -> Giro adelante (FWD, decaimiento rapido/lento segun PWM)
 *   - IN1 = 0,   IN2 = PWM  -> Giro reversa (REV)
 *   - IN1 = 1,   IN2 = 1    -> Freno activo (BRAKE)
 *   - IN1 = 0,   IN2 = 0    -> Desenergizado / rueda libre (STOP)
 */
#include "stm32f4xx_hal.h"
#include "drv8833.h"
#include "system.h"

#define DRV_PWM_TICK_HZ       1000000U  /* Contador de ambos timers a 1 MHz (1 us por tick) */
#define DRV_PWM_PERIOD_TICKS     1000U  /* 1000 ticks de 1 us = 1 ms -> frecuencia PWM = 1 kHz */

/* Manejadores HAL independientes para cada entrada del puente H y estado actual guardado. */
static TIM_HandleTypeDef htim1_in1;
static TIM_HandleTypeDef htim3_in2;

static bool drv_started = false;
static drv_dir_t drv_dir = DRV_DIR_STOP;
static uint32_t drv_duty = 0U;

/* Prototipos de ayuda para consultar reloj real de timers y escribir registros CCR. */
static uint32_t tim_apb1_clk_hz(void);
static uint32_t tim_apb2_clk_hz(void);
static void drv_apply_outputs(void);

/* Configura PA11/PC8 y los temporizadores TIM1_CH4 y TIM3_CH3 a 1 kHz en estado STOP. */
void drv8833_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    TIM_OC_InitTypeDef oc = {0};

    /* 1. Habilitar relojes de los puertos GPIOA/GPIOC y de los timers TIM1/TIM3. */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();

    /* 2. PA11 -> TIM1_CH4 (entrada IN1 del DRV8833 en funcion alternativa AF1). */
    gpio.Pin       = GPIO_PIN_11;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF1_TIM1;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* 3. PC8 -> TIM3_CH3 (entrada IN2 del DRV8833 en funcion alternativa AF2). */
    gpio.Pin       = GPIO_PIN_8;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF2_TIM3;
    HAL_GPIO_Init(GPIOC, &gpio);

    /* 4. Configurar TIM1 (bus APB2 a 100 MHz): PSC = 99 -> 1 MHz, ARR = 999 -> 1 kHz. */
    htim1_in1.Instance               = TIM1;
    htim1_in1.Init.Prescaler         = (tim_apb2_clk_hz() / DRV_PWM_TICK_HZ) - 1U;
    htim1_in1.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim1_in1.Init.Period            = DRV_PWM_PERIOD_TICKS - 1U;
    htim1_in1.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim1_in1.Init.RepetitionCounter = 0U;
    htim1_in1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_PWM_Init(&htim1_in1) != HAL_OK) {
        Error_Handler();
    }

    /* 5. Configurar TIM3 (bus APB1x2 a 100 MHz): PSC = 99 -> 1 MHz, ARR = 999 -> 1 kHz. */
    htim3_in2.Instance               = TIM3;
    htim3_in2.Init.Prescaler         = (tim_apb1_clk_hz() / DRV_PWM_TICK_HZ) - 1U;
    htim3_in2.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim3_in2.Init.Period            = DRV_PWM_PERIOD_TICKS - 1U;
    htim3_in2.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim3_in2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_PWM_Init(&htim3_in2) != HAL_OK) {
        Error_Handler();
    }

    /* 6. Configurar modo PWM1 con pulso inicial 0 (salida en bajo hasta elegir sentido). */
    oc.OCMode       = TIM_OCMODE_PWM1;
    oc.Pulse        = 0U;
    oc.OCPolarity   = TIM_OCPOLARITY_HIGH;
    oc.OCNPolarity  = TIM_OCNPOLARITY_HIGH;
    oc.OCFastMode   = TIM_OCFAST_DISABLE;
    oc.OCIdleState  = TIM_OCIDLESTATE_RESET;
    oc.OCNIdleState = TIM_OCNIDLESTATE_RESET;

    if (HAL_TIM_PWM_ConfigChannel(&htim1_in1, &oc, TIM_CHANNEL_4) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_TIM_PWM_ConfigChannel(&htim3_in2, &oc, TIM_CHANNEL_3) != HAL_OK) {
        Error_Handler();
    }

    /* 7. Arrancar la generacion PWM (en TIM1, HAL_TIM_PWM_Start habilita tambien BDTR.MOE). */
    if (HAL_TIM_PWM_Start(&htim1_in1, TIM_CHANNEL_4) != HAL_OK) {
        Error_Handler();
    }
    if (HAL_TIM_PWM_Start(&htim3_in2, TIM_CHANNEL_3) != HAL_OK) {
        Error_Handler();
    }

    drv_started = true;
    drv_dir = DRV_DIR_STOP;
    drv_duty = 50U; /* Velocidad por defecto preconfigurada para cuando se active FWD o REV */
    drv_apply_outputs();
}

/* Selecciona el modo de operacion del puente H (STOP, FWD, REV, BRAKE) y actualiza salidas. */
bool drv8833_set_dir(drv_dir_t dir)
{
    if (!drv_started) {
        return false;
    }
    if ((dir != DRV_DIR_STOP) && (dir != DRV_DIR_FWD) &&
        (dir != DRV_DIR_REV) && (dir != DRV_DIR_BRAKE)) {
        return false;
    }

    drv_dir = dir;
    drv_apply_outputs();
    return true;
}

/* Ajusta el ciclo util (0..100 %) aplicado al canal activo segun la direccion elegida. */
bool drv8833_set_duty(uint32_t percent)
{
    if ((!drv_started) || (percent > 100U)) {
        return false;
    }

    drv_duty = percent;
    drv_apply_outputs();
    return true;
}

/* Devuelve el modo actual del DRV8833. */
drv_dir_t drv8833_get_dir(void)
{
    return drv_dir;
}

/* Devuelve el ciclo util configurado en porcentaje (0..100). */
uint32_t drv8833_get_duty(void)
{
    return drv_duty;
}

/* Devuelve la etiqueta textual del modo actual para mostrar en OLED y UART. */
const char *drv8833_get_dir_name(void)
{
    switch (drv_dir) {
    case DRV_DIR_FWD:
        return "FWD";
    case DRV_DIR_REV:
        return "REV";
    case DRV_DIR_BRAKE:
        return "BRAKE";
    case DRV_DIR_STOP:
    default:
        return "STOP";
    }
}

/*
 * Aplica la tabla de verdad del DRV8833 sobre los registros CCR4 (TIM1) y CCR3 (TIM3).
 * Como ARR = 999 y periodo = 1000 ticks, asignar CCR = DRV_PWM_PERIOD_TICKS produce 100 % DC.
 */
static void drv_apply_outputs(void)
{
    uint32_t pulse = (DRV_PWM_PERIOD_TICKS * drv_duty) / 100U;

    switch (drv_dir) {
    case DRV_DIR_FWD:
        /* IN1 pulsando al ciclo util configurado, IN2 fijo en 0 V. */
        __HAL_TIM_SET_COMPARE(&htim1_in1, TIM_CHANNEL_4, pulse);
        __HAL_TIM_SET_COMPARE(&htim3_in2, TIM_CHANNEL_3, 0U);
        break;
    case DRV_DIR_REV:
        /* IN1 fijo en 0 V, IN2 pulsando al ciclo util configurado. */
        __HAL_TIM_SET_COMPARE(&htim1_in1, TIM_CHANNEL_4, 0U);
        __HAL_TIM_SET_COMPARE(&htim3_in2, TIM_CHANNEL_3, pulse);
        break;
    case DRV_DIR_BRAKE:
        /* Ambas entradas en alto (100 %) cortocircuitan el devanado del motor a masa/Vcc. */
        __HAL_TIM_SET_COMPARE(&htim1_in1, TIM_CHANNEL_4, DRV_PWM_PERIOD_TICKS);
        __HAL_TIM_SET_COMPARE(&htim3_in2, TIM_CHANNEL_3, DRV_PWM_PERIOD_TICKS);
        break;
    case DRV_DIR_STOP:
    default:
        /* Ambas entradas en 0 V dejan las salidas del puente H en alta impedancia (coast). */
        __HAL_TIM_SET_COMPARE(&htim1_in1, TIM_CHANNEL_4, 0U);
        __HAL_TIM_SET_COMPARE(&htim3_in2, TIM_CHANNEL_3, 0U);
        break;
    }
}

/* Obtiene la frecuencia de reloj de timers en APB1 (2 * PCLK1 cuando prescaler != 1). */
static uint32_t tim_apb1_clk_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }
    return 2U * pclk1;
}

/* Obtiene la frecuencia de reloj de timers en APB2 (2 * PCLK2 cuando prescaler != 1). */
static uint32_t tim_apb2_clk_hz(void)
{
    uint32_t pclk2 = HAL_RCC_GetPCLK2Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE2) == RCC_CFGR_PPRE2_DIV1) {
        return pclk2;
    }
    return 2U * pclk2;
}
