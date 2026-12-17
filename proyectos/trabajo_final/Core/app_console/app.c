/*
 * Core/app_console/app.c
 * Aplicacion principal del Trabajo Final (STM32F411RE @ 100 MHz):
 *   - Consola UART2 (PA2/PA3) a 115200 8N1 con DMA ping-pong RX+IDLE y TX DMA.
 *   - Control del heartbeat (blinky) por UART (blink <ms> / blink_hz <hz>).
 *   - Inicializacion de I2C1 (PB8/PB9), OLED SSD1306, Acelerometro, Buzzer (PA1),
 *     LEDs/Interruptores y Joystick (PA0/PB0/PC0).
 *   - Ejecucion cooperativa no bloqueante de tareas y consola de juegos.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"
#include "cmd_parser.h"
#include "commands.h"
#include "i2c_bus.h"
#include "oled_ssd1306.h"
#include "accel.h"
#include "buzzer.h"
#include "game_io.h"
#include "encoder.h"
#include "joystick_adc.h"
#include "console_fsm.h"
#include "uart_log.h"

/* Dimensiones de los buffers de recepcion ping-pong, transmision DMA y linea de comando. */
#define RX_BLOCK_SIZE   32U
#define TX_BUF_SIZE    512U
#define LINE_MAX_LEN    63U

/* Estructura que representa un bloque individual del doble buffer RX por DMA. */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];
    volatile uint16_t size;
    volatile bool ready;
} rx_block_t;

/* Variables de control de recepcion UART2 ping-pong entre ISR y bucle principal. */
static rx_block_t rx_block[2];
static volatile uint8_t rx_dma_index = 0U;
static volatile bool rx_paused = false;
static volatile uint32_t rx_pause_count = 0U;

/* Manejadores HAL de USART2 y sus canales DMA1 asociados. */
static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;
static DMA_HandleTypeDef hdma_usart2_tx;

/* Doble buffer de salida TX: tx_fill acumula mensajes y tx_dma_buf alimenta al DMA. */
static uint8_t tx_fill[TX_BUF_SIZE];
static uint16_t tx_fill_len = 0U;
static uint8_t tx_dma_buf[TX_BUF_SIZE];
static volatile bool tx_busy = false;

/* Contadores de errores fisicos de UART registrados en interrupcion. */
static volatile uint32_t rx_error_count = 0U;
static volatile uint32_t rx_last_error = 0U;

/* Buffer de ensamblado de la linea recibida por consola serie. */
static char line[LINE_MAX_LEN + 1U];
static uint16_t line_len = 0U;
static bool line_too_long = false;

/* Prototipos privados de configuracion UART, transmision DMA y edicion de linea. */
static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_bytes(const uint8_t *data, uint16_t length);
static void uart2_send_text(const char *text);
static void uart2_flush(void);
static void line_add_byte(uint8_t new_byte);
static void line_execute(void);

/* Inicializa todos los perifericos de la consola y arranca la recepcion UART2 por DMA. */
void app_init(void)
{
    uart2_init();
    i2c1_init();
    (void)oled_init();
    (void)accel_init();
    buzzer_init();
    game_io_init();
    encoder_init();
    joystick_adc_init();
    console_fsm_init();

    uart2_send_text("\r\nTrabajo Final - Consola STM32F411 @ 100 MHz.\r\n"
                    "Escribe 'help' para comandos (blink <ms>, blink_hz <hz>, etc.).\r\n> ");
    uart2_start_rx();
}

/* Ejecuta una iteracion cooperativa no bloqueante de consola UART, entradas, sonido y juegos. */
void app_loop(void)
{
    static uint8_t read_index = 0U;
    static uint32_t reported_errors = 0U;
    static uint32_t reported_pauses = 0U;
    char msg[64];

    /* 1. Procesa el bloque de recepcion ping-pong cuando fue entregado por el DMA. */
    if (rx_block[read_index].ready) {
        bool restart_aux;

        for (uint16_t i = 0U; i < rx_block[read_index].size; i++) {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /* Libera el bloque de forma atomica evitando condicion de carrera con la ISR. */
        __disable_irq();
        rx_block[read_index].ready = false;
        restart_aux = rx_paused;
        rx_paused = false;
        __enable_irq();

        /* Reactiva el DMA si ambos bloques habian quedado llenos temporalmente. */
        if (restart_aux) {
            rx_dma_index = read_index;
            uart2_start_rx();
        }

        read_index = (uint8_t)(1U - read_index);
    }

    /* 2. Notifica por terminal cualquier error hardware o saturacion ocurrida en RX. */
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

    /* 3. Actualiza las tareas periodicas de audio, interruptores, joystick, consola y TX DMA. */
    buzzer_task();
    game_io_task();
    joystick_task();
    console_fsm_task();
    uart2_flush();
}

/* Encola una linea informativa terminada en CRLF para enviarla por UART2 sin bloquear. */
void uart_log_line(const char *msg)
{
    if (msg == NULL) {
        return;
    }
    uart2_send_text(msg);
    uart2_send_text("\r\n");
}

/* Vector NVIC de USART2: delega eventos IDLE, TC y errores a la capa HAL. */
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

/* Vector NVIC del stream DMA1_Stream5 utilizado por la recepcion RX de USART2. */
void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

/* Vector NVIC del stream DMA1_Stream6 utilizado por la transmision TX de USART2. */
void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

/* Callback de fin de transmision UART TX: habilita el siguiente envio pendiente. */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;
    }
}

/* Configura los relojes, pines PA2/PA3, streams DMA1 y prioridades NVIC para USART2. */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    if (huart->Instance != USART2) {
        return;
    }

    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* Configura PA2 (TX) y PA3 (RX) en funcion alternativa AF7 con pull-up. */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Configura DMA1 Stream 5 Canal 4 para transferencia periferico -> memoria en RX. */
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
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);

    /* Configura DMA1 Stream 6 Canal 4 para transferencia memoria -> periferico en TX. */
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
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);

    /* Asigna prioridad 2 en NVIC para asegurar atencion oportuna de tramas UART. */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);

    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

/* Callback ejecutado por HAL al detectarse linea IDLE o llenado completo del bloque RX. */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;
        uint8_t other_index = (uint8_t)(1U - filled_index);

        rx_block[filled_index].size = Size;
        rx_block[filled_index].ready = true;

        /* Alterna al segundo bloque si esta libre; de lo contrario pausa la recepcion. */
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;
            uart2_start_rx();
        } else {
            rx_paused = true;
            rx_pause_count++;
        }
    }
}

/* Callback invocado ante errores hardware de USART2; registra el fallo y reinicia RX. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;

        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;
        }

        if (!rx_paused) {
            uart2_start_rx();
        }
    }
}

/* Inicializa USART2 a 115200 baudios, 8 bits de datos, sin paridad y 1 bit de parada. */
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

/* Inicia la recepcion DMA con deteccion de linea en reposo (IDLE) deshabilitando Half-Transfer. */
static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

/* Copia una secuencia de bytes al buffer temporal tx_fill si existe espacio disponible. */
static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

/* Encola una cadena ASCII terminada en nulo hacia el buffer de salida UART2. */
static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

/* Transfiere por DMA el contenido acumulado en tx_fill cuando el canal TX se encuentra libre. */
static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);
        tx_busy = true;

        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;
        } else {
            tx_busy = false;
        }
    }
}

/* Agrega un byte recibido al editor de linea, aplicando eco, Backspace y fin de linea. */
static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;

    /* Evita doble ejecucion cuando el terminal serie envia la pareja CRLF. */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;
    }
    previous_byte = new_byte;

    if ((new_byte == '\r') || (new_byte == '\n')) {
        uart2_send_text("\r\n");
        line_execute();
        uart2_send_text("> ");
    } else if ((new_byte == 0x08U) || (new_byte == 0x7FU)) {
        if (line_len > 0U) {
            line_len--;
            uart2_send_text("\b \b");
        }
    } else if (line_len < LINE_MAX_LEN) {
        line[line_len] = (char)new_byte;
        line_len++;
        uart2_send_bytes(&new_byte, 1U);
    } else {
        line_too_long = true;
    }
}

/* Finaliza la linea ingresada, invoca el analizador y despacha el comando resultante. */
static void line_execute(void)
{
    cmd_t cmd;
    char reply[320];

    if (line_too_long) {
        uart2_send_text("error: line too long\r\n");
    } else {
        line[line_len] = '\0';

        if (cmd_parse(line, &cmd)) {
            commands_execute(&cmd, reply, sizeof reply);
            uart2_send_text(reply);
            uart2_send_text("\r\n");
        }
    }

    line_len = 0U;
    line_too_long = false;
}
