#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"

#define RX_TIMEOUT_MS   10U
#define TICK_PERIOD_MS  1000U

/* Tiempo maximo de espera para enviar un mensaje, en milisegundos , que como ya se dijo en uno de
los comentarios anteriores, el U significa sin signo*/
#define TX_TIMEOUT_MS  100U

/* Estructura que guarda la configuracion y el estado de USARt2*/
static UART_HandleTypeDef huart2;

/* Funciones auxiliares para configurar y utilizar USART2 */
static void uart2_init(void);
static void uart2_send_text(const char *text);

/* ESta se eecuta una sola vez al iniciar el programa,Configura la comunicacion UART y envia un mensaje inicial. */
void app_init(void)
{
    uart2_init();
    uart2_send_text("\r\nStage 1: polling. Type something.\r\n");
}

/* Se ejecuta continuamente desde el bucle principal( de ahi el loop). */  
void app_loop(void)
{
    static uint32_t last_tick_ms = 0U;
    static uint32_t tick_count = 0U;
    uint8_t byte_aux;
    char msg[40];

    /* Cada segundo enviamos un mensaje para comprobar que el
       programa sigue ejecutandose y mostrar cuanto tiempo ha pasado. */
    if ((HAL_GetTick() - last_tick_ms) >= TICK_PERIOD_MS) {
        last_tick_ms = HAL_GetTick();
        tick_count++;

        (void)snprintf(msg, sizeof msg, "tick %lu at %lu ms\r\n",
                       (unsigned long)tick_count, (unsigned long)last_tick_ms);

        uart2_send_text(msg);
    }

    /*  Esperamos a recibir un byte por UART.Si llega dentro del tiempo establecido, mostramos el 
    caracter recibido y su valor en hexadecimal. */
    if (HAL_UART_Receive(&huart2, &byte_aux, 1U, RX_TIMEOUT_MS) == HAL_OK) {

        /* Si el byte representa un caracter visible, lo mostramos.
           Si no es visible, utilizamos un punto en su lugar. */
        char shown = ((byte_aux >= 0x20U) && (byte_aux < 0x7FU)) ? (char)byte_aux : '.';

        (void)snprintf(msg, sizeof msg, "rx: '%c' 0x%02X\r\n", shown, byte_aux);

        /* Enviamos al terminal la informacion del byte recibido. */
        uart2_send_text(msg);
    }
}



/* Configura USART2 para comunicarse a 115200 baudios,utilizando los pines PA2 (transmision) y PA3 (recepcion).
Seguimos tres pasos: activar los relojes, configurar los pinesy establecer los parametros de comunicacion. */

static void uart2_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* Activamos los relojes de los perifericos que vamos a utilizar.USART2 necesita el reloj de APB1 y los pines necesitan GPIOA. */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    /* Configuramos los pines que usara USART2.PA2 se encarga de enviar datos y PA3 de recibirlos.
       La funcion alternativa AF7 conecta estos pines con USART2. */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP; 
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /*  Configuramos los parametros de comunicacion:
       - Velocidad: 115200 baudios.
       - 8 bits de datos.
       - 1 bit de parada.
       - Sin bit de paridad.
       - Permite enviar y recibir datos.
       - Sin control de flujo por hardware. */
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;

    /* Aplicamos la configuracion. Si algo falla, detenemos el programa
       mediante Error_Handler() */
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }

    
}

/* Envia un texto por USART2.
   La funcion espera hasta que termine el envio o se alcance el tiempo limite. */
static void uart2_send_text(const char *text)
{
    (void)HAL_UART_Transmit(&huart2, (const uint8_t *)text,
                            (uint16_t)strlen(text), TX_TIMEOUT_MS);
}
