#include "stm32f4xx_hal.h"
#include "system.h"


/*Como se dijo en el system.h, se encarga de configurar el reloj del microcontrolador*/
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

/* Indicamos que vamos a trabajar con el reloj interno HSI */
RCC_OscInitStruct.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
RCC_OscInitStruct.HSIState            = RCC_HSI_ON;
RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
RCC_OscInitStruct.PLL.PLLState        = RCC_PLL_NONE;
HAL_RCC_OscConfig(&RCC_OscInitStruct);

/* Usamos HSI como reloj principal y dejamos los divisores en 1 */
RCC_ClkInitStruct.ClockType      = RCC_CLOCKTYPE_SYSCLK |
                                   RCC_CLOCKTYPE_HCLK   |
                                   RCC_CLOCKTYPE_PCLK1  |
                                   RCC_CLOCKTYPE_PCLK2;
RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_HSI;
RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;   /* HCLK queda en 16 MHz */
RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;     /* APB1 queda en 16 MHz */
RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;     /* APB2 queda en 16 MHz */

/* Configuramos la memoria Flash para trabajar correctamente a 16 MHz */
HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0);
}


/*esta parte deshabilita las interrupciones globales del procesador y por ende significa que interrumpe
 los callback*/
void Error_Handler(void)
{
    /*esta parte deshabilita las interrupciones globales del procesador y por ende significa que interrumpe
 los callback*/
    __disable_irq();     
    while (1) {
        
    }
}