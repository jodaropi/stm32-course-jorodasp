/*
 * Core/common/i2c_bus.c
 * Driver del bus I2C1 compartido en PB8 (SCL) y PB9 (SDA) a 100 kHz.
 * Dispositivos conectados en el mismo bus I2C1:
 *   - OLED SSD1306 (direccion 7 bits: 0x3C)
 *   - RTC DS1307   (direccion 7 bits: 0x68)
 * Implementa recuperacion automatica ante bloqueos electricos (BUSY/TIMEOUT/BERR/ARLO)
 * mediante reinicio RCC de I2C1 y generacion manual de 9 pulsos de reloj en SCL,
 * evitando que desconectar un periferico congele al otro.
 */
#include "stm32f4xx_hal.h"
#include "i2c_bus.h"
#include "system.h"

/* 129 bytes a 100 kHz tardan ~11.6 ms; 25 ms brinda margen holgado sin trabar el lazo principal. */
#define I2C1_TIMEOUT_MS 25U

/* Manejador HAL del periferico I2C1 y bandera de inicializacion exitosa. */
static I2C_HandleTypeDef hi2c1;
static bool i2c1_initialized = false;

/* Prototipos privados de soporte y recuperacion de bus. */
static void i2c1_short_delay(void);
static void i2c1_bus_recover(void);
static void i2c1_recover_if_needed(HAL_StatusTypeDef status);

/*
 * Inicializa I2C1 en Modo Estandar a 100 kHz (frecuencia maxima especificada para el DS1307).
 * Antes de entregar PB8/PB9 al periferico I2C ejecuta una secuencia de liberacion de bus
 * por si un reinicio previo dejo algun esclavo manteniendo SDA en bajo.
 */
void i2c1_init(void)
{
    /* Liberar el bus por si algun esclavo quedo reteniendo SDA tras un reset. */
    i2c1_bus_recover();
    HAL_Delay(20U);

    hi2c1.Instance             = I2C1;
    hi2c1.Init.ClockSpeed      = 100000U;  /* 100 kHz requerido por el DS1307 */
    hi2c1.Init.DutyCycle       = I2C_DUTYCYCLE_2;
    hi2c1.Init.OwnAddress1     = 0U;       /* Modo maestro puro (sin direccion propia) */
    hi2c1.Init.AddressingMode  = I2C_ADDRESSINGMODE_7BIT;
    hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    hi2c1.Init.OwnAddress2     = 0U;
    hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    hi2c1.Init.NoStretchMode   = I2C_NOSTRETCH_DISABLE;

    if (HAL_I2C_Init(&hi2c1) != HAL_OK) {
        Error_Handler();
    }

    i2c1_initialized = true;
}

/*
 * Hook de HAL llamado automaticamente desde HAL_I2C_Init().
 * Habilita el reloj de GPIOB e I2C1 y configura PB8 (SCL) y PB9 (SDA) en AF4 Open-Drain.
 */
void HAL_I2C_MspInit(I2C_HandleTypeDef *hi2c)
{
    GPIO_InitTypeDef gpio = {0};

    if (hi2c->Instance != I2C1) {
        return;
    }

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_I2C1_CLK_ENABLE();

    /* PB8 = I2C1_SCL, PB9 = I2C1_SDA en drenador abierto (Open-Drain) con pull-up interno. */
    gpio.Pin       = GPIO_PIN_8 | GPIO_PIN_9;
    gpio.Mode      = GPIO_MODE_AF_OD;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF4_I2C1;
    HAL_GPIO_Init(GPIOB, &gpio);
}

/* Reintenta inicializar I2C1 si alguna recuperacion previa fallo por linea retenida. */
static bool i2c1_ensure_ready(void)
{
    if (i2c1_initialized) {
        return true;
    }

    i2c1_bus_recover();
    if (HAL_I2C_Init(&hi2c1) == HAL_OK) {
        i2c1_initialized = true;
        return true;
    }
    return false;
}

/*
 * Verifica si un esclavo I2C (direccion de 7 bits sin desplazar) responde con ACK.
 * HAL espera la direccion alineada a 8 bits (addr_7bit << 1). Realiza hasta 2 intentos.
 */
bool i2c1_is_device_ready(uint8_t addr_7bit)
{
    HAL_StatusTypeDef st;

    if (!i2c1_ensure_ready()) {
        return false;
    }

    st = HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(addr_7bit << 1U), 2U, I2C1_TIMEOUT_MS);
    if (st != HAL_OK) {
        i2c1_recover_if_needed(st);
        return false;
    }
    return true;
}

/*
 * Escribe 'len' bytes a partir del registro interno 'mem_addr' (8 bits) de un esclavo I2C.
 * Si el bus queda bloqueado durante la transaccion, intenta recuperarlo automaticamente.
 */
bool i2c1_mem_write(uint8_t addr_7bit, uint8_t mem_addr, const uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef st;

    if (!i2c1_ensure_ready()) {
        return false;
    }

    st = HAL_I2C_Mem_Write(&hi2c1, (uint16_t)(addr_7bit << 1U), mem_addr,
                           I2C_MEMADD_SIZE_8BIT, (uint8_t *)data, len,
                           I2C1_TIMEOUT_MS);
    if (st != HAL_OK) {
        i2c1_recover_if_needed(st);
        return false;
    }
    return true;
}

/*
 * Lee 'len' bytes desde el registro interno 'mem_addr' (8 bits) de un esclavo I2C.
 * Si la operacion falla por bloqueo fisico, limpia el estado BUSY para proteger el otro esclavo.
 */
bool i2c1_mem_read(uint8_t addr_7bit, uint8_t mem_addr, uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef st;

    if (!i2c1_ensure_ready()) {
        return false;
    }

    st = HAL_I2C_Mem_Read(&hi2c1, (uint16_t)(addr_7bit << 1U), mem_addr,
                          I2C_MEMADD_SIZE_8BIT, data, len,
                          I2C1_TIMEOUT_MS);
    if (st != HAL_OK) {
        i2c1_recover_if_needed(st);
        return false;
    }
    return true;
}

/* Envia una trama directa al esclavo sin byte previo de direccion de registro. */
bool i2c1_master_transmit(uint8_t addr_7bit, const uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef st;

    if (!i2c1_ensure_ready()) {
        return false;
    }

    st = HAL_I2C_Master_Transmit(&hi2c1, (uint16_t)(addr_7bit << 1U),
                                 (uint8_t *)data, len, I2C1_TIMEOUT_MS);
    if (st != HAL_OK) {
        i2c1_recover_if_needed(st);
        return false;
    }
    return true;
}

/*
 * Diagnostica si un fallo en HAL dejo colgado el modulo I2C1 o las lineas fisicas:
 *   - Un simple NACK (HAL_I2C_ERROR_AF) cuando un esclavo esta desconectado no requiere reset.
 *   - Un retorno HAL_BUSY, HAL_TIMEOUT, BERR, ARLO o BUSY activo sin AF indica linea retenida
 *     (por ejemplo al desconectar 3.3 V de un modulo en caliente), por lo que se fuerza
 *     reset de reloj RCC de I2C1, se libera SDA por GPIO y se reinicializa el periferico.
 */
static void i2c1_recover_if_needed(HAL_StatusTypeDef status)
{
    uint32_t err = HAL_I2C_GetError(&hi2c1);
    bool bus_stuck = (status == HAL_BUSY) ||
                     (status == HAL_TIMEOUT) ||
                     (((err & HAL_I2C_ERROR_AF) == 0U) && (__HAL_I2C_GET_FLAG(&hi2c1, I2C_FLAG_BUSY) == SET)) ||
                     ((err & (HAL_I2C_ERROR_BERR | HAL_I2C_ERROR_ARLO | HAL_I2C_ERROR_TIMEOUT)) != 0U);

    if (!bus_stuck) {
        return;
    }

    /* Desmontar el handle HAL actual antes de reiniciar el bloque hardware. */
    (void)HAL_I2C_DeInit(&hi2c1);

    /* Reinicio completo del modulo I2C1 por RCC para limpiar la bandera interna BUSY. */
    __HAL_RCC_I2C1_FORCE_RESET();
    i2c1_short_delay();
    __HAL_RCC_I2C1_RELEASE_RESET();

    /* Liberar SDA manualmente con pulsos en SCL y luego reconfigurar I2C1 via HAL_I2C_Init(). */
    i2c1_bus_recover();

    if (HAL_I2C_Init(&hi2c1) != HAL_OK) {
        i2c1_initialized = false;
    }
}

/* Retardo corto (~25 us a 100 MHz) para respetar la subida RC de las pull-ups durante la recuperacion. */
static void i2c1_short_delay(void)
{
    for (volatile uint32_t i = 0U; i < 600U; i++) {
    }
}

/*
 * Secuencia manual de recuperacion de bus I2C (bit-banging en Open-Drain):
 * Configura temporalmente PB8 (SCL) y PB9 (SDA) como salidas Open-Drain con pull-up,
 * inyecta hasta 9 pulsos de reloj en SCL hasta que el esclavo suelte SDA en alto (IDLE),
 * y finaliza emitiendo una condicion STOP valida (flanco ascendente de SDA con SCL alto).
 */
static void i2c1_bus_recover(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();

    gpio.Pin   = GPIO_PIN_8 | GPIO_PIN_9;
    gpio.Mode  = GPIO_MODE_OUTPUT_OD;
    gpio.Pull  = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* Soltar ambas lineas inicialmente y verificar si SDA ya esta libre. */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8 | GPIO_PIN_9, GPIO_PIN_SET);
    i2c1_short_delay();

    for (uint8_t i = 0U; i < 9U; i++) {
        if (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_9) == GPIO_PIN_SET) {
            break;
        }
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_RESET);
        i2c1_short_delay();
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_SET);
        i2c1_short_delay();
    }

    /* Condicion STOP manual: bajar SDA, asegurar SCL alto y luego subir SDA. */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_9, GPIO_PIN_RESET);
    i2c1_short_delay();
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_SET);
    i2c1_short_delay();
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_9, GPIO_PIN_SET);
    i2c1_short_delay();
}
