#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"
#include "cmd_parser.h"
#include "commands.h"
#include "pwm.h"                 /* Permite utilizar las funciones de configuración del PWM. */

/* Tamaño de cada bloque de recepción y de los buffers de transmisión. */
#define RX_BLOCK_SIZE  32U
#define TX_BUF_SIZE    256U
#define LINE_MAX_LEN   63U    /* longitud máxima del comando, sin contar '\0' */

/* Cada bloque almacena los datos recibidos y su estado. */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];
    volatile uint16_t size;
    volatile bool ready;
} rx_block_t;

/* Se utilizan dos bloques para alternar la recepción sin detener el programa. */
static rx_block_t rx_block[2];
static volatile uint8_t rx_dma_index = 0U;
static volatile bool rx_paused = false;
static volatile uint32_t rx_pause_count = 0U;

static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;

static DMA_HandleTypeDef hdma_usart2_tx;
static uint8_t tx_fill[TX_BUF_SIZE];
static uint16_t tx_fill_len = 0U;
static uint8_t tx_dma_buf[TX_BUF_SIZE];
static volatile bool tx_busy = false;

/* Variables para llevar el control de los errores de recepción. */
static volatile uint32_t rx_error_count = 0U;
static volatile uint32_t rx_last_error = 0U;

/* Buffer donde se construye el comando a medida que llegan los caracteres. */
static char line[LINE_MAX_LEN + 1U];
static uint16_t line_len = 0U;
static bool line_too_long = false;

static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_text(const char *text);

static void uart2_send_bytes(const uint8_t *data, uint16_t length);
static void uart2_flush(void);

static void line_add_byte(uint8_t new_byte);
static void line_execute(void);

void app_init(void)
{
    /* Primero se configura la comunicación UART y después se inicia la recepción. */
    uart2_init();

    /* Inicializa la salida PWM con un ciclo de trabajo inicial del 0 %. */
    pwm_init();

    uart2_send_text("\r\nStage 4: ping-pong reception.\r\n> ");

    uart2_start_rx();
}

/* Se ejecuta continuamente desde main(). Atiende los datos recibidos
   y permite que la comunicación continúe funcionando. */
void app_loop(void)
{
    static uint8_t read_index = 0U;
    static uint32_t reported_errors = 0U;
    static uint32_t reported_pauses = 0U;
    char msg[64];

    /*  Revisar si hay datos nuevos para procesar,el bloque ready contiene 
    información que ya terminó de recibir el DMA. */
    if (rx_block[read_index].ready) {
        bool restart_aux;

        /* Se procesan todos los caracteres del bloque recibido. */
        for (uint16_t i = 0U; i < rx_block[read_index].size; i++) {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /* Se libera el bloque para que pueda utilizarse nuevamente. */
        __disable_irq();
        rx_block[read_index].ready = false;
        restart_aux = rx_paused;
        rx_paused = false;
        __enable_irq();

        /* Si la recepción se había detenido, se vuelve a iniciar. */
        if (restart_aux) {
            rx_dma_index = read_index;
            uart2_start_rx();
        }

        /* Se cambia al otro bloque para procesar la siguiente recepción. */
        read_index = (uint8_t)(1U - read_index);
    }

    /* Informar si ocurrió algún error o se detuvo la recepción */
    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;

        (void)snprintf(msg, sizeof msg,
                       "\r\n[uart error 0x%02lX, reception restarted]\r\n",
                       (unsigned long)rx_last_error);

        uart2_send_text(msg);
    }

    if (rx_pause_count != reported_pauses) {
        reported_pauses = rx_pause_count;

        uart2_send_text("\r\n[reception paused: both blocks busy, data lost]\r\n");
    }

    /* Esta función inicia la transmisión cuando el DMA está disponible. */
    uart2_flush();
}

/* Interrupción de USART2: permite que HAL atienda los eventos de UART. */
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

/* Interrupción del DMA encargado de recibir los datos. */
void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

/* Atiende las interrupciones encargadas de enviar los datos. */
void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

/* Cuando termina el envío, permite transmitir el siguiente mensaje. */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;
    }
}

/* Configuración de los recursos de hardware utilizados por USART2 y sus DMA. */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    if (huart->Instance != USART2) {
        return;
    }

    /* Activar los relojes de los periféricos necesarios. */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* Configurar los pines PA2 y PA3 para la comunicación UART. */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;

    HAL_GPIO_Init(GPIOA, &gpio);

    /* Preparar el DMA que recibe los datos. */
    hdma_usart2_rx.Instance                 = DMA1_Stream5;
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_HIGH;
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;

    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
        Error_Handler();
    }

    /* Asociar el DMA de recepción con USART2. */
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);

    /* Preparar el DMA que envía los datos. */
    hdma_usart2_tx.Instance                 = DMA1_Stream6;
    hdma_usart2_tx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH;
    hdma_usart2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_tx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_tx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_tx.Init.Priority            = DMA_PRIORITY_LOW;
    hdma_usart2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;

    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {
        Error_Handler();
    }

    /* Asociar el DMA de transmisión con USART2. */
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);

    /* Activar las interrupciones necesarias. */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);

    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

/* Cuando termina una recepción, entrega los datos y continúa con el otro bloque. */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        /* Identificar el bloque que acaba de recibir datos y el siguiente disponible. */
        uint8_t filled_index = rx_dma_index;
        uint8_t other_index = (uint8_t)(1U - filled_index);

        /* Guardar el tamaño recibido y avisar que el bloque está listo. */
        rx_block[filled_index].size = Size;
        rx_block[filled_index].ready = true;

        /* Si el otro bloque está libre, continuar recibiendo allí. */
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;
            uart2_start_rx();
        } else {
            /* Si ambos están ocupados, no hay espacio para continuar recibiendo. */
            rx_paused = true;
            rx_pause_count++;
        }
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        /* Guardar información sobre el error ocurrido. */
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;

        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;
        }

        /* Intentar continuar la recepción si no está pausada. */
        if (!rx_paused) {
            uart2_start_rx();
        }
    }
}

/* Configurar los parámetros de comunicación de USART2. */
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

/* Indica dónde se guardarán los datos que lleguen. */
static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        /* No utilizar la interrupción de mitad de transferencia. */
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

/* Guarda los datos que se van a enviar. Si no hay espacio, descarta el mensaje. */
static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }

    /* Copiar los datos al buffer de transmisión. */
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

/* Prepara un mensaje de texto para enviarlo. */
static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

/* Envía los datos pendientes cuando la transmisión está disponible. */
static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {
        /* Copiar los datos al buffer que utilizará el DMA. */
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);
        tx_busy = true;

        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;
        } else {
            tx_busy = false;
        }
    }
}

/* Añade cada carácter recibido al comando y lo muestra en la terminal.
   Al presionar Enter, ejecuta el comando escrito. */
static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;

    /* Evitar procesar dos veces el Enter cuando llega como "\r\n". */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;                 /* ya se procesó la primera parte de "\r\n" */
    }
    previous_byte = new_byte;

    if ((new_byte == '\r') || (new_byte == '\n')) {  /* fin de la línea */
        uart2_send_text("\r\n");
        line_execute();
        uart2_send_text("> ");
    } else if (line_len < LINE_MAX_LEN) {
        /* Guardar el carácter recibido y mostrarlo en la terminal. */
        line[line_len] = (char)new_byte;
        line_len++;
        uart2_send_bytes(&new_byte, 1U);
    } else {
        /* La línea superó el límite permitido. */
        line_too_long = true;
    }
}

/* Prepara el comando completo, lo ejecuta y deja espacio para el siguiente.
   Si la línea está vacía, no ejecuta ningún comando. */
static void line_execute(void)
{
    cmd_t cmd;
    char reply[96];

    if (line_too_long) {
        uart2_send_text("error: line too long\r\n");
    } else {
        /* Terminar la cadena para que pueda ser interpretada como texto en C. */
        line[line_len] = '\0';

        /* Identificar el comando y ejecutar la acción correspondiente. */
        if (cmd_parse(line, &cmd)) {
            commands_execute(&cmd, reply, sizeof reply);
            uart2_send_text(reply);
            uart2_send_text("\r\n");
        }
    }

    /* Preparar el buffer para recibir el siguiente comando. */
    line_len = 0U;
    line_too_long = false;
}