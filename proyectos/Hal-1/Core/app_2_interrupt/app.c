
#include <stdbool.h>       // Permite utilizar valores true y false.
#include <stdio.h>          // Permite crear mensajes con snprintf().
#include <string.h>         // Permite conocer la longitud de un texto con strlen().
#include "stm32f4xx_hal.h"  // Incluye las funciones de la biblioteca HAL.
#include "app.h"            // Incluye las declaraciones de la aplicación.
#include "system.h"         // Incluye las funciones generales del sistema.
#include "cmd_parser.h"     // Permite interpretar los comandos recibidos.
#include "commands.h"       // Contiene las acciones asociadas a cada comando.

/* Tiempo máximo de espera al enviar un mensaje. */
#define TX_TIMEOUT_MS  100U

/* Longitud máxima de una línea de comando, sin contar el terminador '\0'. */
#define LINE_MAX_LEN   63U

/* Cantidad de posiciones disponibles en el búfer circular.
   Debe ser una potencia de 2. */
#define RX_RING_SIZE   64U

/* Guarda la configuración de USART2. */
static UART_HandleTypeDef huart2;

/* Almacena temporalmente el byte que acaba de llegar por UART. */
static uint8_t rx_byte;

/* Espacio donde se guardan los bytes recibidos. */
static uint8_t rx_ring[RX_RING_SIZE];

/* Indica dónde se guardara el siguiente byte recibido. */
static volatile uint16_t rx_head = 0U;

/* Indica cuál es el siguiente byte que debe leer el programa principal. */
static volatile uint16_t rx_tail = 0U;

/* Cuenta cuntos errores de recepción han ocurrido. */
static volatile uint32_t rx_error_count = 0U;

/* Guarda el último error detectado durante la recepción. */
static volatile uint32_t rx_last_error = 0U;

/* Almacena los caracteres que forman la línea escrita por el usuario y 
se reserva una posición adicional para el terminador '\0'. */
static char line[LINE_MAX_LEN + 1U];

/* Indica cuántos caracteres se han almacenado en la línea actual. */
static uint16_t line_len = 0U;

/* Indica si la línea superó la longitud máxima permitida. */
static bool line_too_long = false;

/* Declaración de las funciones auxiliares utilizadas. */
static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_text(const char *text);
static void rx_ring_put(uint8_t byte_to_put);
static bool rx_ring_get(uint8_t *byte_to_get);
static void line_add_byte(uint8_t new_byte);
static void line_execute(void);

/* Se ejecuta una sola vez al iniciar la aplicación. */
void app_init(void)
{
    uart2_init();  // Configura los pines y USART2.

    /* Envía un mensaje para indicar que comenzó la etapa 2 y muestra el prompt. */
    uart2_send_text("\r\nStage 2: interrupt reception.\r\n> ");

    /* Prepara USART2 para recibir el primer byte. */
    uart2_start_rx();
}

/* Se ejecuta continuamente desde el bucle principal. */
void app_loop(void)
{
    /* Recuerda cuántos errores ya se han informado en la terminal. */
    static uint32_t reported_errors = 0U;

    /* Variable temporal para guardar cada byte leído del búfer circular. */
    uint8_t byte_aux;

    /* Espacio donde se preparan los mensajes que se enviarán. */
    char msg[64];

    /*Leer todos los bytes guardados en el búfer circularr,cada byte se entrega 
    al sistema encargado de construir la línea. */

    while (rx_ring_get(&byte_aux)) {
        line_add_byte(byte_aux);
    }

    /* Comprobar si ocurrió algún error nuevo durante la recepción. */
    if (rx_error_count != reported_errors) {

        /* Actualiza el número de errores que ya fueron informados. */
        reported_errors = rx_error_count;

        /* Prepara un mensaje con el código del último error. */
        (void)snprintf(msg, sizeof msg,
                       "\r\n[uart error 0x%02lX, reception restarted]\r\n",
                       (unsigned long)rx_last_error);

        /* Informa del error en la terminal. */
        uart2_send_text(msg);
    }
}

/* De aquí para abajo, está todo lo relacionado con las interrupciones. */

/* Atiende las interrupciones generadas por USART2. */
void USART2_IRQHandler(void)
{
    /* Deja que HAL compruebe qué ocurrió y realice el procesamiento necesario. */
    HAL_UART_IRQHandler(&huart2);
}

/* Se ejecuta cuando HAL termina de recibir el byte solicitado. */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    /* Comprueba que la interrupción corresponde a USART2. */
    if (huart->Instance == USART2) {

        /* Guarda el byte recibido en el búfer circular. */
        rx_ring_put(rx_byte);

        /* Solicita la recepción de un nuevo byte. */
        uart2_start_rx();
    }
}

/* Se ejecuta cuando HAL detecta un problema durante la recepción. */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    /* Comprueba que el error proviene de USART2. */
    if (huart->Instance == USART2) {

        /* Guarda el código que identifica el error ocurrido. */
        rx_last_error = HAL_UART_GetError(huart);

        /* Aumenta el contador de errores. */
        rx_error_count++;

        /* Vuelve a preparar USART2 para recibir datos. */
        uart2_start_rx();
    }
}

/* De aquí para abajo se encuentran las funciones auxiliares. */

/* Configura USART2 para transmitir y recibir datos a 115200 baudios. */
static void uart2_init(void)
{
    /* Estructura donde se guardan los ajustes de los pines. */
    GPIO_InitTypeDef gpio = {0};

    /* Habilitar los relojes de USART2 y GPIOA. */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();

    /* Configurar los pines PA2 y PA3 para comunicarse con USART2. */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;

    /* Permite que los pines trabajen con la función alternativa. */
    gpio.Mode      = GPIO_MODE_AF_PP;

    /* Mantiene los pines en nivel alto cuando no hay comunicación. */
    gpio.Pull      = GPIO_PULLUP;

    /* Establece la velocidad de funcionamiento de los pines. */
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;

    /* Selecciona USART2 como función de estos pines. */
    gpio.Alternate = GPIO_AF7_USART2;

    /* Aplica la configuración a los pines de GPIOA. */
    HAL_GPIO_Init(GPIOA, &gpio);

    /* 3. Configurar los parámetros de comunicación de USART2. */
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;             // Velocidad de transmisión.
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;  // Ocho bits de datos.
    huart2.Init.StopBits     = UART_STOPBITS_1;     // Un bit de parada.
    huart2.Init.Parity       = UART_PARITY_NONE;    // Sin comprobación de paridad.
    huart2.Init.Mode         = UART_MODE_TX_RX;     // Habilita transmisión y recepción.
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE; // Sin control de flujo.
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;// Factor de sobremuestreo.

    /* Aplica la configuración anterior a USART2. */
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();  // Detiene el programa si ocurre un problema.
    }

    /* Aqui se empieza a configurar el NVIC para permitir las interrupciones de USART2. */

    /* Asigna prioridad 2 a USART2, más alta que la del LED. */
    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);

    /* Permite que el procesador atienda las interrupciones de USART2. */
    HAL_NVIC_EnableIRQ(USART2_IRQn);
}

/* Inicia la recepción de un byte mediante interrupciones. */
static void uart2_start_rx(void)
{
    /* Solicita a HAL que guarde el siguiente byte recibido en rx_byte.
       La función termina inmediatamente, sin esperar a que llegue el dato. */
    (void)HAL_UART_Receive_IT(&huart2, &rx_byte, 1U);
}

/* Envía una cadena de caracteres por USART2. */
static void uart2_send_text(const char *text)
{
    /* Envía el texto completo y espera a que termine la transmisión. */
    (void)HAL_UART_Transmit(&huart2, (const uint8_t *)text,
                            (uint16_t)strlen(text), TX_TIMEOUT_MS);
}

/* Guarda un byte recibido en el búfer circular. */
static void rx_ring_put(uint8_t byte_to_put)
{
    /* Calcula la siguiente posición donde se podría guardar un byte. */
    uint16_t next = (uint16_t)((rx_head + 1U) & (RX_RING_SIZE - 1U));

    /* Comprueba que todavía exista espacio disponible. */
    if (next != rx_tail) {

        /* Guarda el nuevo byte en la posición actual. */
        rx_ring[rx_head] = byte_to_put;

        /* Avanza a la siguiente posición del búfer. */
        rx_head = next;
    }
}

/* Obtiene el siguiente byte disponible del búfer circular. */
static bool rx_ring_get(uint8_t *byte_to_get)
{
    /* Comprueba si no hay datos pendientes por leer. */
    if (rx_tail == rx_head) {
        return false;
    }

    /* Copia el byte más antiguo a la variable indicada. */
    *byte_to_get = rx_ring[rx_tail];

    /* Avanza a la siguiente posición para continuar leyendo. */
    rx_tail = (uint16_t)((rx_tail + 1U) & (RX_RING_SIZE - 1U));

    /* Indica que se obtuvo correctamente un byte. */
    return true;
}

/* Añade un byte recibido a la línea que el usuario está escribiendo
   y devuelve el carácter al terminal (eco).

   Enter (\r, \n o \r\n) indica el final de la línea y ejecuta line_execute(). */
static void line_add_byte(uint8_t new_byte)
{
    /* Recuerda el byte anterior para detectar la secuencia \r\n. */
    static uint8_t previous_byte = 0U;

    /* Si llega \n después de \r, evita procesar dos veces el mismo Enter. */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return; /* Segunda parte de "\r\n": el final de línea ya fue procesado. */
    }

    /* Guarda el byte actual para comprobar la siguiente recepción. */
    previous_byte = new_byte;

    /* Comprueba si el usuario presionó Enter. */
    if ((new_byte == '\r') || (new_byte == '\n')) {

        /* Salta a una nueva línea en el terminal. */
        uart2_send_text("\r\n");

        /* Procesa el contenido de la línea recibida. */
        line_execute();

        /* Muestra el indicador para comenzar a escribir otra línea. */
        uart2_send_text("> ");

    } else if (line_len < LINE_MAX_LEN) {

        /* Guarda el carácter recibido en el búfer de línea. */
        line[line_len] = (char)new_byte;

        /* Actualiza la cantidad de caracteres almacenados. */
        line_len++;

        /* Devuelve el carácter al terminal para mostrarlo (eco). */
        (void)HAL_UART_Transmit(&huart2, &new_byte, 1U, TX_TIMEOUT_MS);

    } else {

        /* Sigue leyendo los bytes, pero marca la línea como demasiado larga. */
        line_too_long = true;
    }
}

/* Procesa el contenido recibido por UART y prepara el sistema
   para comenzar a almacenar una nueva línea. */
static void line_execute(void)
{
    cmd_t cmd;
    char reply[96];

    /* Informa si el usuario excedió el espacio reservado para la línea. */
    if (line_too_long) {
        uart2_send_text("error: line too long\\r\\n");
    } else {
        /* Agrega el carácter final necesario para trabajar con cadenas en C. */
        line[line_len] = '\0';

        /* Si hay texto para procesar, identifica y ejecuta la instrucción. */
        if (cmd_parse(line, &cmd)) {
            commands_execute(&cmd, reply, sizeof reply);
            uart2_send_text(reply);
            uart2_send_text("\r\n");
        }
    }

    /* Borra el estado de la línea actual para recibir la siguiente. */
    line_len = 0U;
    line_too_long = false;
}