#ifndef MAIN_H_
#define MAIN_H_

#include <stdint.h>
#include "stm32f411xe.h"
#include "stm32f4xx.h"

/* Enum para la maquina de estados de los digitos del 7 segmentos */
typedef enum
{
    DISPLAY_UNI,
    DISPLAY_DEC,
    DISPLAY_CENT,
    DISPLAY_UMIL
} display_to_show_t;

/* Enum para la maquina de estados del flujo principal del programa */
typedef enum
{
    IDLE,
    STATE_DEBOUNCE,
    UPDATE_DISPLAY
} homework_states_t;

#endif /* MAIN_H_ */