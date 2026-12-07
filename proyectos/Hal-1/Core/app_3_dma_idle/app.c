#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"

#define TX_TIMEOUT_MS  100U
#define RX_DMA_SIZE    32U   
static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;  /* Se mantiene disponible durante todo el programa */
static uint8_t rx_dma_buf[RX_DMA_SIZE];   /* Aquí se guardan los bytes que van llegando */

static volatile bool rx_event_ready = false;  /* Indica que hay datos nuevos por revisar */
static volatile uint16_t rx_event_size = 0U;
static volatile uint32_t rx_event_type = 0U;
static volatile uint32_t rx_error_count = 0U;
static volatile uint32_t rx_last_error = 0U;

static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_text(const char *text);
static void print_block(uint32_t event_type, uint16_t size);
static void event_name(uint32_t event_type, char *name, size_t name_size);


/* Se ejecuta una sola vez al encender el programa y prepara la comunicación, 
muestra un mensaje inicial y deja lista la recepción. */

void app_init(void)
{
    uart2_init();
    uart2_send_text("\r\nStage 3: DMA reception, ended by IDLE.\r\n");
    uart2_start_rx();
}


/* Esta función se repite continuamente,Revisa si llegaron datos nuevos y si hubo algún problema 
durante la recepción. */

void app_loop(void)
{
    static uint32_t reported_errors = 0U;
    char msg[64];

    if (rx_event_ready) {
        uint16_t size_aux;
        uint32_t type_aux;

        /* Tomamos los datos del último aviso sin permitir que una interrupción
           los cambie mientras estamos copiando sus valores. */

        __disable_irq();
        size_aux = rx_event_size;
        type_aux = rx_event_type;
        rx_event_ready = false;
        __enable_irq();

        print_block(type_aux, size_aux);
    }

    /* Si apareció un error nuevo, mostramos su código por el terminal. */

    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;
        (void)snprintf(msg, sizeof msg, "\r\n[uart error 0x%02lX, reception restarted]\r\n",
                       (unsigned long)rx_last_error);
        uart2_send_text(msg);
    }
}


/* las funciones de abajo atienden las interrupciones */

/* Se ocupa de los avisos que vienen directamente de USART2. */

void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}


/* Atiende los avisos que genera el DMA cuando termina una transferencia
   o cuando ocurre algún problema mientras mueve los datos. */

void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}


/* Aquí reunimos los ajustes necesarios para que USART2 pueda trabajar.
   Esta función es llamada automáticamente durante la inicialización de UART. */

void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    /* Si la llamada corresponde a otro puerto, no hacemos nada. */

    if (huart->Instance != USART2) {
        return;
    }

    /* Encendemos los relojes de los elementos que vamos a utilizar. */

    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* Preparamos los pines PA2 y PA3 para enviar y recibir información
       utilizando USART2. */

    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Indicamos cómo debe trabajar el DMA, toma los datos de USART2 y los 
    guarda uno detrás de otro en memoria. */
    
    hdma_usart2_rx.Instance                 = DMA1_Stream5;
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;  /* Siempre lee del mismo lugar */
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;   /* Avanza al siguiente espacio */
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;        /* Se detiene al completar el búfer */
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_HIGH;
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;

    /* Si no se puede preparar el DMA, detenemos el programa para evitar
       continuar con una configuración incorrecta. */

    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
        Error_Handler();
    }

    /* Relacionamos UART con DMA para que ambos puedan trabajar juntos. */

    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);

    /* Permitimos que el procesador atienda los avisos de ambos elementos */

    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}


/* Se ejecuta cuando HAL informa que terminó un bloque de recepción.
   Guardamos qué ocurrió y cuántos bytes llegaron, y preparamos otra recepción. */

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if (huart->Instance == USART2) {
        rx_event_size = Size;
        rx_event_type = HAL_UARTEx_GetRxEventType(huart);
        rx_event_ready = true;

        /* Dejamos el mismo espacio disponible para recibir el siguiente bloque. */

        uart2_start_rx();
    }
}


/* Se ejecuta cuando aparece un problema durante la comunicación.
   Guardamos la información del error e intentamos continuar recibiendo datos. */

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;

        /* Volvemos a preparar la recepción para poder seguir trabajando. */

        uart2_start_rx();
    }
}


/* Se empiezan las funciones auxiliares */

/* Configuramos los parámetros básicos de USART2.
   Los demás elementos necesarios se preparan automáticamente en HAL_UART_MspInit(). */

static void uart2_init(void)
{
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;

    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}


/* Iniciamos una nueva recepción para que el DMA pueda guardar los próximos datos,también 
desactivamos el aviso que se produciría al llegar a la mitad del búfer. */

static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_dma_buf, RX_DMA_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}


/* Envía un mensaje por UART y espera hasta que termine la transmisión. */

static void uart2_send_text(const char *text)
{
    (void)HAL_UART_Transmit(&huart2, (const uint8_t *)text,
                            (uint16_t)strlen(text), TX_TIMEOUT_MS);
}


/* Prepara los datos recibidos para mostrarlos en el terminal,los caracteres
 que no se pueden representar directamente se sustituyen por puntos. */

static void print_block(uint32_t event_type, uint16_t size)
{
    char name[5];                       /* Espacio para el nombre del evento */
    char text[RX_DMA_SIZE + 1U];
    char msg[RX_DMA_SIZE + 32U];

    /* Nos aseguramos de no intentar leer más posiciones de las disponibles. */

    if (size > RX_DMA_SIZE) {
        size = RX_DMA_SIZE;
    }

    /* Copiamos los datos recibidos y preparamos una cadena que pueda imprimirse. */

    for (uint16_t i = 0U; i < size; i++) {
        uint8_t byte_aux = rx_dma_buf[i];
        text[i] = ((byte_aux >= 0x20U) && (byte_aux < 0x7FU)) ? (char)byte_aux : '.';
    }

    /* Marcamos el final de la cadena para que C sepa dónde termina el texto. */

    text[size] = '\0';

    /* Averiguamos qué evento produjo la llegada de este bloque. */

    event_name(event_type, name, sizeof name);

    /* Organizamos la información y la enviamos al terminal. */

    (void)snprintf(msg, sizeof msg, "[%s %2u bytes] '%s'\r\n",
                   name, (unsigned int)size, text);

    uart2_send_text(msg);
}


/* Convierte el código del evento en una palabra que podamos mostrar.
   El resultado se guarda en el arreglo que recibió esta función. */
   
static void event_name(uint32_t event_type, char *name, size_t name_size)
{
    switch (event_type) {
    case HAL_UART_RXEVENT_IDLE:
        (void)snprintf(name, name_size, "IDLE");
        break;

    case HAL_UART_RXEVENT_TC:
        (void)snprintf(name, name_size, "TC");
        break;

    case HAL_UART_RXEVENT_HT:
        (void)snprintf(name, name_size, "HT");
        break;

    default:
        (void)snprintf(name, name_size, "?");
        break;
    }
}
