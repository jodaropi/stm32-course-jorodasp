
/* Core/Src/main.c */

#include "stm32f4xx_hal.h"
#include "system.h"
#include "heartbeat.h"
#include "app.h"


int main(void)
{
    /* Inicializamos la biblioteca HAL */
    HAL_Init();

    /* Configuramos el reloj del microcontrolador */
    SystemClock_Config();

    /* Inicializamos el LED y TIM2 para que cambie de estado cada 250 ms */
    heartbeat_init(250U);

    /* Inicializamos la aplicacion seleccionada */
    app_init();

    /* Bucle principal donde ejecutamos continuamente la aplicacion */
    while (1) {
        app_loop();
    }
}
