/*
 * Core/common/system.c
 * Configuracion principal del arbol de relojes del STM32F411RET6 a 100 MHz (HSI -> PLL),
 * habilitacion no fatal del cristal externo LSE (32.768 kHz) para la salida MCO1
 * y manejador de errores criticos Error_Handler().
 */
#include "stm32f4xx_hal.h"
#include "system.h"

#define LSE_WAIT_TIMEOUT_MS 1000U  /* Tiempo maximo de espera para estabilizar el cristal LSE */

/* Bandera interna que registra si el oscilador LSE de 32.768 kHz oscila correctamente. */
static bool lse_ready = false;

/*
 * Configura SYSCLK = 100 MHz, HCLK = 100 MHz, APB1 = 50 MHz, APB2 = 100 MHz
 * e intenta encender el cristal LSE para poder enrutarlo hacia MCO1 (PA8).
 */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef rcc_osc = {0};
    RCC_ClkInitTypeDef rcc_clk = {0};
    uint32_t start_tick;

    /* 1. Habilitar reloj del controlador de potencia (PWR) y escala de voltaje 1 (requerida para 100 MHz). */
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /* 2. Configurar HSI (16 MHz) como fuente del PLL principal:
          VCO_in  = 16 MHz / PLLM (8)  = 2 MHz (dentro del rango recomendado 1..2 MHz)
          VCO_out = 2 MHz  * PLLN (100)= 200 MHz
          SYSCLK  = 200 MHz / PLLP (2) = 100 MHz */
    rcc_osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    rcc_osc.HSIState            = RCC_HSI_ON;
    rcc_osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    rcc_osc.PLL.PLLState        = RCC_PLL_ON;
    rcc_osc.PLL.PLLSource       = RCC_PLLSOURCE_HSI;
    rcc_osc.PLL.PLLM            = 8U;
    rcc_osc.PLL.PLLN            = 100U;
    rcc_osc.PLL.PLLP            = RCC_PLLP_DIV2;
    rcc_osc.PLL.PLLQ            = 4U;

    if (HAL_RCC_OscConfig(&rcc_osc) != HAL_OK) {
        Error_Handler();
    }

    /* 3. Configurar divisores de buses internos y estados de espera de memoria Flash:
          SYSCLK = 100 MHz, HCLK = 100 MHz, APB1 = 50 MHz (tope del bus lento), APB2 = 100 MHz.
          A 100 MHz alimentado a 3.3 V la Flash exige 3 ciclos de espera (FLASH_LATENCY_3). */
    rcc_clk.ClockType      = RCC_CLOCKTYPE_SYSCLK |
                             RCC_CLOCKTYPE_HCLK   |
                             RCC_CLOCKTYPE_PCLK1  |
                             RCC_CLOCKTYPE_PCLK2;
    rcc_clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    rcc_clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    rcc_clk.APB1CLKDivider = RCC_HCLK_DIV2;
    rcc_clk.APB2CLKDivider = RCC_HCLK_DIV1;

    if (HAL_RCC_ClockConfig(&rcc_clk, FLASH_LATENCY_3) != HAL_OK) {
        Error_Handler();
    }

    /* 4. Habilitar acceso al dominio de respaldo (Backup Domain) y encender LSE (32.768 kHz).
          El timeout es no fatal: si la placa no tuviera cristal de 32.768 kHz el MCU continua operando. */
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_LSE_CONFIG(RCC_LSE_ON);

    start_tick = HAL_GetTick();
    while (__HAL_RCC_GET_FLAG(RCC_FLAG_LSERDY) == RESET) {
        if ((HAL_GetTick() - start_tick) >= LSE_WAIT_TIMEOUT_MS) {
            lse_ready = false;
            return;
        }
    }
    lse_ready = true;
}

/* Indica si el oscilador LSE alcanzo estabilidad tras el arranque (consultado por mco_src lse). */
bool system_is_lse_ready(void)
{
    return lse_ready;
}

/*
 * Manejador de errores criticos de configuracion:
 * Deshabilita todas las interrupciones globales (deteniendo el parpadeo del heartbeat PH1
 * como indicador visual de fallo) y atrapa la ejecucion en un bucle infinito.
 */
void Error_Handler(void)
{
    __disable_irq();
    while (1) {
    }
}
