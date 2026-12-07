/*
 * Core/common/mco.c
 * Configuracion y control en tiempo real de la salida de reloj MCO1 en el pin PA8 (AF0).
 * Permite observar con osciloscopio o analizador logico las fuentes internas del MCU:
 *   - HSI: oscilador RC interno de 16 MHz
 *   - LSE: cristal externo de baja velocidad de 32.768 kHz
 *   - PLL: salida principal del sistema a 100 MHz
 * Con divisores configurables /1, /2, /3, /4 o /5 directamente sobre el registro RCC->CFGR.
 */
#include "stm32f4xx_hal.h"
#include "mco.h"

/* Estado reflejado de la configuracion actual de MCO1 en PA8. */
static mco_source_t mco_current_src = MCO_SRC_PLL;
static uint32_t mco_current_div = 4U;

/* Prototipo interno para reprogramar el multiplexor y divisor MCO1 via HAL. */
static void mco_apply(void);

/* Inicializa PA8 como MCO1 dejando por defecto PLL / 4 (25 MHz) activo al arrancar. */
void mco_init(void)
{
    mco_current_src = MCO_SRC_PLL;
    mco_current_div = 4U;
    mco_apply();
}

/* Cambia la fuente interna presentada en PA8 (MCO_SRC_HSI, MCO_SRC_LSE o MCO_SRC_PLL). */
bool mco_set_source(mco_source_t src)
{
    if ((src != MCO_SRC_HSI) && (src != MCO_SRC_LSE) && (src != MCO_SRC_PLL)) {
        return false;
    }

    mco_current_src = src;
    mco_apply();
    return true;
}

/* Cambia el prescaler divisor de MCO1 en RCC->CFGR (valores validos: 1 a 5). */
bool mco_set_prescaler(uint32_t div)
{
    if ((div < 1U) || (div > 5U)) {
        return false;
    }

    mco_current_div = div;
    mco_apply();
    return true;
}

/* Devuelve el enumerado de la fuente MCO1 activa. */
mco_source_t mco_get_source(void)
{
    return mco_current_src;
}

/* Devuelve el divisor MCO1 activo (1..5). */
uint32_t mco_get_prescaler(void)
{
    return mco_current_div;
}

/* Devuelve el nombre corto ASCII de la fuente activa para mostrar en OLED y UART. */
const char *mco_get_source_name(void)
{
    switch (mco_current_src) {
    case MCO_SRC_HSI:
        return "HSI";
    case MCO_SRC_LSE:
        return "LSE";
    case MCO_SRC_PLL:
    default:
        return "PLL";
    }
}

/*
 * Traduce la fuente y divisor logicos a las constantes del registro RCC->CFGR y llama a
 * HAL_RCC_MCOConfig(), que ademas configura PA8 en modo GPIO_MODE_AF_PP (AF0).
 */
static void mco_apply(void)
{
    uint32_t hal_src = RCC_MCO1SOURCE_PLLCLK;
    uint32_t hal_div = RCC_MCODIV_4;

    /* Seleccionar los bits MCO1[22:21] en RCC->CFGR. */
    switch (mco_current_src) {
    case MCO_SRC_HSI:
        hal_src = RCC_MCO1SOURCE_HSI;
        break;
    case MCO_SRC_LSE:
        hal_src = RCC_MCO1SOURCE_LSE;
        break;
    case MCO_SRC_PLL:
    default:
        hal_src = RCC_MCO1SOURCE_PLLCLK;
        break;
    }

    /* Seleccionar los bits MCO1PRE[26:24] en RCC->CFGR. */
    switch (mco_current_div) {
    case 1U:
        hal_div = RCC_MCODIV_1;
        break;
    case 2U:
        hal_div = RCC_MCODIV_2;
        break;
    case 3U:
        hal_div = RCC_MCODIV_3;
        break;
    case 4U:
        hal_div = RCC_MCODIV_4;
        break;
    case 5U:
    default:
        hal_div = RCC_MCODIV_5;
        break;
    }

    HAL_RCC_MCOConfig(RCC_MCO1, hal_src, hal_div);
}
