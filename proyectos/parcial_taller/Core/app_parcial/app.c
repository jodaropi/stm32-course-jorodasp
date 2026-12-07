/*
Transporte serie USART2 (PA2 = TX, PA3 = RX) a 115200 8N1 con DMA ping-pong
no bloqueante en recepcion (DMA1_Stream5 Canal 4 + interrupcion IDLE) y
doble buffer no bloqueante en transmision (DMA1_Stream6 Canal 4).
Inicializacion ordenada de todos los perifericos del sistema:
UART2 -> MCO1 (PA8) -> I2C1 (PB8/PB9) -> RTC DS1307 -> OLED SSD1306 ->
ADC1+TIM5+DMA2 del joystick -> DRV8833 (TIM1/TIM3) -> FSM de pantalla.
Ensamblador de lineas de consola (eco, Backspace, fin de linea) y volcado
CSV progresivo no bloqueante de las 512 muestras capturadas por el ADC.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"
#include "cmd_parser.h"
#include "commands.h"
#include "mco.h"
#include "i2c_bus.h"
#include "rtc_ds1307.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "drv8833.h"
#include "display_fsm.h"

/* Constantes de dimensionamiento del transporte UART por DMA y consola CLI. */
#define RX_BLOCK_SIZE   32U   /* Capacidad en bytes de cada bloque del ping-pong RX */
#define TX_BUF_SIZE    512U   /* Capacidad del buffer de salida antes de enviarse por DMA */
#define LINE_MAX_LEN    63U   /* Largo maximo permitido por comando (reserva 1 byte para '\0') */

/*
 * Estructura de cada bloque de recepcion ping-pong:
 *   - data[]: bytes recibidos directamente por DMA1_Stream5.
 *   - size:   cantidad valida de bytes entregados en el evento IDLE o TC.
 *   - ready:  bandera de propiedad compartida entre ISR y bucle principal
 *             (false = libre para que escriba el DMA, true = listo para app_loop()).
 */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];
    volatile uint16_t size;
    volatile bool ready;
} rx_block_t;

/* Maquina de estados interna para enviar las filas CSV de adc_capture sin bloquear. */
typedef enum {
    DUMP_IDLE = 0,            /* Sin volcado activo */
    DUMP_WAIT_CAPTURE,        /* Esperando a que ADC+DMA terminen la rafaga de muestras */
    DUMP_STREAM               /* Transmitiendo filas "idx,x_raw,y_raw" segun espacio en TX */
} dump_state_t;

/* Variables de control del doble buffer RX (ping-pong) entre ISR y bucle principal. */
static rx_block_t rx_block[2];
static volatile uint8_t rx_dma_index = 0U;   /* Indice (0 o 1) del bloque activo en DMA */
static volatile bool rx_paused = false;      /* True si ambos bloques estaban ocupados al llegar IDLE/TC */
static volatile uint32_t rx_pause_count = 0U;/* Contador de eventos de saturacion RX */

/* Manejadores HAL de USART2 y sus dos canales DMA asociados. */
static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;     /* DMA1_Stream5 Canal 4: periferico -> memoria */
static DMA_HandleTypeDef hdma_usart2_tx;     /* DMA1_Stream6 Canal 4: memoria -> periferico */

/*
 * Doble buffer de transmision TX DMA:
 *   - tx_fill[]:    cola donde app_loop() acumula respuestas sin esperar al hardware.
 *   - tx_fill_len:  bytes pendientes actualmente en tx_fill[].
 *   - tx_dma_buf[]: copia congelada que el DMA envia hacia USART2->DR.
 *   - tx_busy:      true mientras DMA1_Stream6 sigue transfiriendo tx_dma_buf[].
 */
static uint8_t tx_fill[TX_BUF_SIZE];
static uint16_t tx_fill_len = 0U;
static uint8_t tx_dma_buf[TX_BUF_SIZE];
static volatile bool tx_busy = false;

/* Contadores de diagnostico actualizados dentro de HAL_UART_ErrorCallback(). */
static volatile uint32_t rx_error_count = 0U;/* Total de errores hardware detectados en RX */
static volatile uint32_t rx_last_error = 0U; /* Mascara HAL_UART_ERROR_* del ultimo fallo */

/* Estado del editor de linea de consola para comandos recibidos por UART2. */
static char line[LINE_MAX_LEN + 1U];         /* Buffer ASCII de la linea en construccion */
static uint16_t line_len = 0U;               /* Posicion actual de escritura en line[] */
static bool line_too_long = false;           /* Se activa si se superan LINE_MAX_LEN caracteres */

/* Estado del volcado CSV por fragmentos correspondiente al comando adc_capture. */
static dump_state_t dump_state = DUMP_IDLE;
static uint16_t dump_total = 0U;             /* Total de muestras solicitadas a imprimir */
static uint16_t dump_idx = 0U;               /* Proxima muestra (0..dump_total-1) por enviar */

/* Prototipos privados del modulo. */
static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_bytes(const uint8_t *data, uint16_t length);
static void uart2_send_text(const char *text);
static void uart2_flush(void);
static void line_add_byte(uint8_t new_byte);
static void line_execute(void);
static void adc_dump_task(void);

/*
 * Inicializacion principal de la aplicacion (invocada una vez desde main()).
 * Nota: main() ya dejo el reloj del sistema en 100 MHz (PLL) y el heartbeat PH1 activo.
 */
void app_init(void)
{
    /* 1. Configurar consola UART2 (PA2/PA3) y sus canales DMA para imprimir mensajes. */
    uart2_init();

    /* 2. Habilitar salida MCO1 en PA8 (por defecto HSI a 16 MHz) y bus I2C1 (PB8/PB9). */
    mco_init();
    i2c1_init();

    /* 3. Inicializar RTC DS1307 (0x68) conservando hora de pila si ya es valida, y OLED (0x3C). */
    rtc_init();
    (void)oled_init();

    /* 4. Configurar adquisicion ADC1 del joystick por TIM5+DMA2 y PWM del puente H DRV8833. */
    joystick_adc_init();
    drv8833_init();

    /* 5. Arrancar la FSM de pantalla en el saludo inicial de 5 s (STATE_GREETING). */
    display_fsm_init();

    /* 6. Enviar banner de bienvenida a la cola TX y habilitar la primera recepcion DMA RX. */
    uart2_send_text("\r\nParcial Taller V - STM32F411 @ 100 MHz.\r\nType 'help' for commands.\r\n> ");
    uart2_start_rx();
}

/*
 * Bucle cooperativo principal (invocado continuamente dentro del while(1) de main()).
 * Todas las tareas aqui dentro son no bloqueantes para mantener respuesta fluida en OLED/ADC/UART.
 */
void app_loop(void)
{
    static uint8_t read_index = 0U;          /* Proximo bloque ping-pong (0 o 1) esperado por app_loop */
    static uint32_t reported_errors = 0U;    /* Ultimo valor ya reportado de rx_error_count */
    static uint32_t reported_pauses = 0U;    /* Ultimo valor ya reportado de rx_pause_count */
    char msg[64];

    /* 1. Consumir bloque RX entregado por el DMA (evento IDLE o buffer lleno). */
    if (rx_block[read_index].ready) {
        bool restart_aux;

        /* Alimentar cada byte recibido al analizador interactivo de linea. */
        for (uint16_t i = 0U; i < rx_block[read_index].size; i++) {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /*
         * Seccion critica breve: evitar condicion de carrera con HAL_UARTEx_RxEventCallback().
         * Al marcar ready = false se devuelve la propiedad del bloque al DMA; al mismo tiempo
         * se consulta y limpia rx_paused de forma atomica.
         */
        __disable_irq();
        rx_block[read_index].ready = false;
        restart_aux = rx_paused;
        rx_paused = false;
        __enable_irq();

        /* Si el DMA tuvo que detenerse porque los dos bloques estaban llenos, re-armarlo ahora. */
        if (restart_aux) {
            rx_dma_index = read_index;
            uart2_start_rx();
        }

        /* Alternar indice de lectura (0 -> 1 -> 0) para conservar el orden cronologico. */
        read_index = (uint8_t)(1U - read_index);
    }

    /* 2. Reportar por consola errores UART o pausas registradas desde interrupcion. */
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

    /*
     * 3. Ejecutar las tres tareas periodicas del sistema:
     *    - display_fsm_task(): atiende saludo de 5 s, boton PB0, lectura RTC/ADC y OLED.
     *    - adc_dump_task():    envia por partes el CSV de muestras si se ejecuto adc_capture.
     *    - uart2_flush():      despacha tx_fill hacia el DMA si la transmision esta libre.
     */
    display_fsm_task();
    adc_dump_task();
    uart2_flush();
}

/* Vector de interrupcion de USART2 (detecta linea IDLE, errores RX y fin de TX TC). */
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

/* Vector de interrupcion del DMA de recepcion de USART2 (DMA1 Stream 5). */
void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

/* Vector de interrupcion del DMA de transmision de USART2 (DMA1 Stream 6). */
void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

/*
 * Callback de HAL ejecutado en contexto de interrupcion cuando USART2 termina de transmitir
 * completamente el contenido de tx_dma_buf[]. Libera tx_busy para el siguiente uart2_flush().
 */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;
    }
}

/*
 * Inicializacion de bajo nivel de USART2 invocada automaticamente por HAL_UART_Init().
 * Habilita relojes, configura pines alternativos PA2/PA3, enlaza los streams DMA1 y activa NVIC.
 */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    if (huart->Instance != USART2) {
        return;
    }

    /* Habilitar relojes de periferico USART2, puerto GPIOA y controlador DMA1. */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* PA2 = USART2_TX, PA3 = USART2_RX (funcion alternativa AF7, pull-up para reposo estable). */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Configurar DMA1 Stream 5 Canal 4 para recibir bytes desde USART2->DR hacia memoria. */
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

    /* Configurar DMA1 Stream 6 Canal 4 para enviar bytes desde tx_dma_buf[] hacia USART2->DR. */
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

    /*
     * Prioridad 2 en DMA RX/TX y USART2 (mayor urgencia que el timer de heartbeat de prioridad 3)
     * para garantizar conmutacion inmediata del ping-pong sin perdida de caracteres.
     */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);

    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);

    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

/*
 * Callback de evento RX invocado por HAL al detectarse linea en reposo (IDLE) o al llenarse
 * por completo RX_BLOCK_SIZE bytes (Transfer Complete). Se descarta el evento de mitad (HT)
 * porque cada bloque se entrega completo o al finalizar una rafaga en IDLE.
 */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;
        uint8_t other_index = (uint8_t)(1U - filled_index);

        /* Ceder el bloque recien llenado a app_loop() anotando la longitud exacta recibida. */
        rx_block[filled_index].size = Size;
        rx_block[filled_index].ready = true;

        /* Conmutar al bloque opuesto y re-armar el DMA de inmediato si esta libre. */
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;
            uart2_start_rx();
        } else {
            /* Ambos bloques quedaron ocupados: pausar DMA hasta que app_loop() libere uno. */
            rx_paused = true;
            rx_pause_count++;
        }
    }
}

/*
 * Callback invocado cuando ocurre un error fisico en UART (Overrun, Noise, Framing, Parity).
 * Registra el codigo de error para imprimirlo fuera de interrupcion y reactiva la recepcion.
 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;

        /* Si el error aborto un estado TX pendiente y HAL volvio a READY, liberar bandera TX. */
        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;
        }

        /* Re-armar RX DMA en el bloque actual siempre que el ping-pong no este saturado. */
        if (!rx_paused) {
            uart2_start_rx();
        }
    }
}

/* Configura la trama asincrona de USART2: 115200 baudios, 8 bits, sin paridad, 1 bit stop. */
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

/*
 * Lanza la recepcion UART por DMA hacia rx_block[rx_dma_index] con deteccion de linea IDLE.
 * Deshabilita explicitamente la interrupcion de Half-Transfer (HT) para no despertar a mitad
 * del bloque de 32 bytes.
 */
static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

/*
 * Copia una secuencia de bytes al buffer temporal tx_fill[] sin esperar al periferico.
 * Si el espacio restante en tx_fill[] no alcanza para el mensaje completo, se descarta
 * para preservar la integridad de mensajes parciales.
 */
static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

/* Encola una cadena ASCII terminada en '\0' en tx_fill[]. */
static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

/*
 * Despacha por DMA los bytes acumulados en tx_fill[] siempre que no exista una transferencia
 * TX previa en curso. Copia tx_fill -> tx_dma_buf para que app_loop() siga escribiendo libremente.
 */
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

/*
 * Procesa cada byte recibido por la consola interactiva:
 *   - Evita doble ejecucion cuando el terminal envia "\r\n".
 *   - Ejecuta el comando al recibir '\r' o '\n' e imprime el prompt "> ".
 *   - Soporta borrado con Backspace (0x08) o DEL (0x7F) borrando en pantalla ("\b \b").
 *   - Acumula caracteres imprimibles con eco local y marca desbordamiento si excede 63 bytes.
 */
static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;

    /* Ignorar '\n' inmediatamente despues de '\r' para no disparar el comando dos veces. */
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

/*
 * Cierra la cadena acumulada con '\0', la interpreta con cmd_parse(), ejecuta la accion
 * correspondiente mediante commands_execute(), imprime la respuesta y reinicia el buffer.
 */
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

/*
 * Maquina de estados no bloqueante para exportar por UART2 las muestras capturadas del joystick.
 * Como 512 filas CSV superan los 512 bytes de tx_fill[], envia tantas filas como quepan en el
 * espacio libre de tx_fill[] en cada iteracion de app_loop(), cediendo el resto al bucle.
 */
static void adc_dump_task(void)
{
    uint16_t req_count = 0U;
    char row_buf[32];

    /* Verificar si el comando "adc_capture" solicito un nuevo volcado de muestras. */
    if (commands_consume_adc_dump_request(&req_count)) {
        dump_total = req_count;
        dump_idx = 0U;
        dump_state = DUMP_WAIT_CAPTURE;
    }

    /* Estado 1: esperar a que termine la ventana de muestreo y haya espacio para la cabecera CSV. */
    if (dump_state == DUMP_WAIT_CAPTURE) {
        if (joystick_capture_is_ready() && (!tx_busy) && ((TX_BUF_SIZE - tx_fill_len) >= 32U)) {
            uart2_send_text("idx,x_raw,y_raw\r\n");
            dump_state = DUMP_STREAM;
        }
        return;
    }

    /* Estado 2: transmitir filas "idx,x_raw,y_raw" en lotes mientras quepan en tx_fill[]. */
    if (dump_state == DUMP_STREAM) {
        const uint16_t *bx = joystick_get_buf_x();
        const uint16_t *by = joystick_get_buf_y();

        while ((dump_idx < dump_total) && ((TX_BUF_SIZE - tx_fill_len) >= 32U)) {
            (void)snprintf(row_buf, sizeof row_buf, "%03u,%u,%u\r\n",
                           (unsigned int)dump_idx,
                           (unsigned int)bx[dump_idx],
                           (unsigned int)by[dump_idx]);
            uart2_send_text(row_buf);
            dump_idx++;
        }

        /* Cuando se encolaron todas las filas, cerrar con pie de captura y nuevo prompt. */
        if ((dump_idx >= dump_total) && ((TX_BUF_SIZE - tx_fill_len) >= 32U)) {
            uart2_send_text("end of capture\r\n> ");
            dump_state = DUMP_IDLE;
        }
    }
}
