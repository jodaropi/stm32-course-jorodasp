/*
 * stm32f4xx_it.c
 * Interrupt service routines
 * Author: your name
 */

#include "stm32f4xx_hal.h"
#include "game_io.h"
#include "encoder.h"

/* SysTick handler — required by HAL for HAL_Delay() and 1 ms input sampling */
void SysTick_Handler(void)
{
    HAL_IncTick();
    game_io_tick_isr();
    encoder_tick_isr();
}
