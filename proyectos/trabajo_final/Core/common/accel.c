/*
 * Core/common/accel.c
 * Deteccion automatica, recuperacion tras desconexion en caliente (hot-plug)
 * y lectura en milli-g para acelerometros I2C sobre I2C1 (PB8/PB9).
 * Soporta MPU6050/6500/9250, ADXL345, LIS3DH, LSM6DS3/DSL y MMA8451/8452.
 */
#include <stddef.h>
#include "stm32f4xx_hal.h"
#include "accel.h"
#include "i2c_bus.h"

/* Periodo minimo entre intentos de redeteccion cuando el sensor no responde. */
#define ACCEL_REINIT_RETRY_MS  300U
/* Cantidad de lecturas nulas consecutivas antes de asumir que el chip entro en modo SLEEP. */
#define ACCEL_ZERO_SLEEP_LIM     4U

/* Variables internas que almacenan la identidad y el estado del sensor detectado. */
static accel_type_t detected_type = ACCEL_TYPE_NONE;
static uint8_t detected_addr = 0U;
static const char *detected_name = "NONE";
static bool is_mma8452 = false;
static uint32_t last_reinit_ms = 0U;
static uint8_t zero_streak = 0U;

/* Prototipos de las rutinas privadas de sondeo por familia de acelerometro y escalado. */
static bool probe_mpu(uint8_t addr);
static bool probe_adxl345(uint8_t addr);
static bool probe_lis3dh(uint8_t addr);
static bool probe_lsm6ds(uint8_t addr);
static bool probe_mma845x(uint8_t addr);
static int16_t scale_to_mg(int32_t raw, int32_t lsb_per_g);
static void accel_mark_lost(void);

/* Escanea las direcciones I2C de los sensores soportados y configura el primero que responda. */
bool accel_init(void)
{
    /* Reinicia el estado interno antes de comenzar el barrido del bus I2C1. */
    detected_type = ACCEL_TYPE_NONE;
    detected_addr = 0U;
    detected_name = "NONE";
    is_mma8452 = false;
    zero_streak = 0U;
    last_reinit_ms = HAL_GetTick();

    /* Sondea secuencialmente cada familia de acelerometros en sus dos direcciones posibles. */
    if (probe_mpu(0x68U) || probe_mpu(0x69U)) {
        return true;
    }
    if (probe_adxl345(0x53U) || probe_adxl345(0x1DU)) {
        return true;
    }
    if (probe_lis3dh(0x18U) || probe_lis3dh(0x19U)) {
        return true;
    }
    if (probe_lsm6ds(0x6AU) || probe_lsm6ds(0x6BU)) {
        return true;
    }
    if (probe_mma845x(0x1CU) || probe_mma845x(0x1DU)) {
        return true;
    }

    return false;
}

/* Informa si existe un acelerometro detectado e inicializado en el bus. */
bool accel_is_ready(void)
{
    return (detected_type != ACCEL_TYPE_NONE);
}

/* Devuelve la cadena descriptiva del modelo de acelerometro activo. */
const char *accel_get_name(void)
{
    return detected_name;
}

/* Devuelve la direccion I2C de 7 bits correspondiente al sensor activo. */
uint8_t accel_get_addr(void)
{
    return detected_addr;
}

/* Lee los 3 ejes en milli-g; si el sensor se desconecto o entro en SLEEP, intenta recuperarlo automaticamente. */
bool accel_read_mg(accel_data_t *out)
{
    uint8_t buf[6];
    int16_t rx;
    int16_t ry;
    int16_t rz;
    uint32_t now = HAL_GetTick();
    bool read_ok = false;

    if (out == NULL) {
        return false;
    }

    /* Si no hay sensor activo, reintenta la deteccion respetando el intervalo de espera. */
    if (detected_type == ACCEL_TYPE_NONE) {
        if ((now - last_reinit_ms) < ACCEL_REINIT_RETRY_MS) {
            return false;
        }
        if (!accel_init()) {
            return false;
        }
    }

    /* Lee los 6 bytes de aceleracion segun la distribucion de registros y endianness del chip. */
    switch (detected_type) {
    case ACCEL_TYPE_MPU6050:
        /* Familia MPU: registros 0x3B..0x40 en formato big-endian (16384 LSB/g a +-2g). */
        if (i2c1_mem_read(detected_addr, 0x3BU, buf, 6U)) {
            rx = (int16_t)(((uint16_t)buf[0] << 8U) | buf[1]);
            ry = (int16_t)(((uint16_t)buf[2] << 8U) | buf[3]);
            rz = (int16_t)(((uint16_t)buf[4] << 8U) | buf[5]);
            out->x_mg = scale_to_mg(rx, 16384);
            out->y_mg = scale_to_mg(ry, 16384);
            out->z_mg = scale_to_mg(rz, 16384);
            read_ok = true;
        }
        break;

    case ACCEL_TYPE_ADXL345:
        /* ADXL345: registros 0x32..0x37 en formato little-endian (256 LSB/g en full-res). */
        if (i2c1_mem_read(detected_addr, 0x32U, buf, 6U)) {
            rx = (int16_t)(((uint16_t)buf[1] << 8U) | buf[0]);
            ry = (int16_t)(((uint16_t)buf[3] << 8U) | buf[2]);
            rz = (int16_t)(((uint16_t)buf[5] << 8U) | buf[4]);
            out->x_mg = scale_to_mg(rx, 256);
            out->y_mg = scale_to_mg(ry, 256);
            out->z_mg = scale_to_mg(rz, 256);
            read_ok = true;
        }
        break;

    case ACCEL_TYPE_LIS3DH:
        /* LIS3DH: bit MSB en 0x28 habilita auto-incremento de direccion; datos little-endian. */
        if (i2c1_mem_read(detected_addr, (uint8_t)(0x28U | 0x80U), buf, 6U)) {
            rx = (int16_t)(((uint16_t)buf[1] << 8U) | buf[0]);
            ry = (int16_t)(((uint16_t)buf[3] << 8U) | buf[2]);
            rz = (int16_t)(((uint16_t)buf[5] << 8U) | buf[4]);
            out->x_mg = scale_to_mg(rx, 16384);
            out->y_mg = scale_to_mg(ry, 16384);
            out->z_mg = scale_to_mg(rz, 16384);
            read_ok = true;
        }
        break;

    case ACCEL_TYPE_LSM6DS:
        /* LSM6DS: registros 0x28..0x2D en formato little-endian (0.061 mg/LSB a +-2g). */
        if (i2c1_mem_read(detected_addr, 0x28U, buf, 6U)) {
            rx = (int16_t)(((uint16_t)buf[1] << 8U) | buf[0]);
            ry = (int16_t)(((uint16_t)buf[3] << 8U) | buf[2]);
            rz = (int16_t)(((uint16_t)buf[5] << 8U) | buf[4]);
            out->x_mg = scale_to_mg(rx, 16393);
            out->y_mg = scale_to_mg(ry, 16393);
            out->z_mg = scale_to_mg(rz, 16393);
            read_ok = true;
        }
        break;

    case ACCEL_TYPE_MMA845X:
        /* MMA8451/MMA8452: registros 0x01..0x06 big-endian justificados a la izquierda. */
        if (i2c1_mem_read(detected_addr, 0x01U, buf, 6U)) {
            rx = (int16_t)(((uint16_t)buf[0] << 8U) | buf[1]);
            ry = (int16_t)(((uint16_t)buf[2] << 8U) | buf[3]);
            rz = (int16_t)(((uint16_t)buf[4] << 8U) | buf[5]);
            if (is_mma8452) {
                /* MMA8452 posee resolucion de 12 bits (1024 LSB/g a +-2g). */
                out->x_mg = scale_to_mg(rx >> 4, 1024);
                out->y_mg = scale_to_mg(ry >> 4, 1024);
                out->z_mg = scale_to_mg(rz >> 4, 1024);
            } else {
                /* MMA8451 posee resolucion de 14 bits (4096 LSB/g a +-2g). */
                out->x_mg = scale_to_mg(rx >> 2, 4096);
                out->y_mg = scale_to_mg(ry >> 2, 4096);
                out->z_mg = scale_to_mg(rz >> 2, 4096);
            }
            read_ok = true;
        }
        break;

    default:
        break;
    }

    /* Si fallo la lectura I2C, marca el sensor como perdido para buscarlo nuevamente luego. */
    if (!read_ok) {
        accel_mark_lost();
        return false;
    }

    /* Si tras un microcorte de energia el chip regreso a modo SLEEP (0,0,0), lo reinicializa. */
    if ((out->x_mg == 0) && (out->y_mg == 0) && (out->z_mg == 0)) {
        zero_streak++;
        if (zero_streak >= ACCEL_ZERO_SLEEP_LIM) {
            zero_streak = 0U;
            (void)accel_init();
            return false;
        }
    } else {
        zero_streak = 0U;
    }

    return true;
}

/* Limpia las banderas de presencia del acelerometro y registra el instante del fallo. */
static void accel_mark_lost(void)
{
    detected_type = ACCEL_TYPE_NONE;
    detected_addr = 0U;
    detected_name = "NONE";
    zero_streak = 0U;
    last_reinit_ms = HAL_GetTick();
}

/* Verifica el registro WHO_AM_I (0x75) de la familia MPU y despierta el sensor a +-2g. */
static bool probe_mpu(uint8_t addr)
{
    uint8_t who = 0U;
    uint8_t val;

    if (!i2c1_is_device_ready(addr) || !i2c1_mem_read(addr, 0x75U, &who, 1U)) {
        return false;
    }
    if ((who != 0x68U) && (who != 0x70U) && (who != 0x71U) && (who != 0x73U)) {
        return false;
    }

    /* Escribe 0x00 en PWR_MGMT_1 (0x6B) para salir de SLEEP y en ACCEL_CONFIG (0x1C) para +-2g. */
    val = 0x00U;
    if (!i2c1_mem_write(addr, 0x6BU, &val, 1U)) {
        return false;
    }
    if (!i2c1_mem_write(addr, 0x1CU, &val, 1U)) {
        return false;
    }

    detected_type = ACCEL_TYPE_MPU6050;
    detected_addr = addr;
    detected_name = (who == 0x68U) ? "MPU6050" : "MPU6500/9250";
    return true;
}

/* Verifica el identificador DEVID (0x00 = 0xE5) del ADXL345 y activa la medicion a 100 Hz. */
static bool probe_adxl345(uint8_t addr)
{
    uint8_t devid = 0U;
    uint8_t val;

    if (!i2c1_is_device_ready(addr) || !i2c1_mem_read(addr, 0x00U, &devid, 1U) || (devid != 0xE5U)) {
        return false;
    }

    /* Configura tasa de datos (BW_RATE), formato full-res (DATA_FORMAT) y modo medida (POWER_CTL). */
    val = 0x0AU;
    (void)i2c1_mem_write(addr, 0x2CU, &val, 1U);
    val = 0x08U;
    (void)i2c1_mem_write(addr, 0x31U, &val, 1U);
    val = 0x08U;
    if (!i2c1_mem_write(addr, 0x2DU, &val, 1U)) {
        return false;
    }

    detected_type = ACCEL_TYPE_ADXL345;
    detected_addr = addr;
    detected_name = "ADXL345";
    return true;
}

/* Verifica el registro WHO_AM_I (0x0F = 0x33) del LIS3DH y habilita los tres ejes a 100 Hz. */
static bool probe_lis3dh(uint8_t addr)
{
    uint8_t who = 0U;
    uint8_t val;

    if (!i2c1_is_device_ready(addr) || !i2c1_mem_read(addr, 0x0FU, &who, 1U) || (who != 0x33U)) {
        return false;
    }

    /* Configura CTRL_REG1 (100 Hz, XYZ activos) y CTRL_REG4 (BDU activo, +-2g). */
    val = 0x57U;
    if (!i2c1_mem_write(addr, 0x20U, &val, 1U)) {
        return false;
    }
    val = 0x80U;
    (void)i2c1_mem_write(addr, 0x23U, &val, 1U);

    detected_type = ACCEL_TYPE_LIS3DH;
    detected_addr = addr;
    detected_name = "LIS3DH";
    return true;
}

/* Verifica el registro WHO_AM_I (0x0F) de la familia LSM6DS y activa muestreo a 104 Hz. */
static bool probe_lsm6ds(uint8_t addr)
{
    uint8_t who = 0U;
    uint8_t val;

    if (!i2c1_is_device_ready(addr) || !i2c1_mem_read(addr, 0x0FU, &who, 1U)) {
        return false;
    }
    if ((who != 0x69U) && (who != 0x6AU) && (who != 0x6CU)) {
        return false;
    }

    /* Configura CTRL1_XL (0x10) para ODR de 104 Hz y escala de +-2g. */
    val = 0x40U;
    if (!i2c1_mem_write(addr, 0x10U, &val, 1U)) {
        return false;
    }

    detected_type = ACCEL_TYPE_LSM6DS;
    detected_addr = addr;
    detected_name = "LSM6DS";
    return true;
}

/* Verifica el registro WHO_AM_I (0x0D) del MMA8451/8452 y lo configura en modo activo a +-2g. */
static bool probe_mma845x(uint8_t addr)
{
    uint8_t who = 0U;
    uint8_t val;

    if (!i2c1_is_device_ready(addr) || !i2c1_mem_read(addr, 0x0DU, &who, 1U)) {
        return false;
    }
    if ((who != 0x1AU) && (who != 0x2AU)) {
        return false;
    }

    /* Pasa a standby, ajusta rango +-2g en XYZ_DATA_CFG (0x0E) y reactiva el sensor. */
    val = 0x00U;
    (void)i2c1_mem_write(addr, 0x2AU, &val, 1U);
    val = 0x00U;
    (void)i2c1_mem_write(addr, 0x0EU, &val, 1U);
    val = 0x01U;
    if (!i2c1_mem_write(addr, 0x2AU, &val, 1U)) {
        return false;
    }

    is_mma8452 = (who == 0x2AU);
    detected_type = ACCEL_TYPE_MMA845X;
    detected_addr = addr;
    detected_name = is_mma8452 ? "MMA8452" : "MMA8451";
    return true;
}

/* Convierte un valor crudo del ADC del acelerometro a milli-g y lo acota entre +-4000 mg. */
static int16_t scale_to_mg(int32_t raw, int32_t lsb_per_g)
{
    int32_t mg = (raw * 1000L) / lsb_per_g;

    if (mg > 4000L) {
        mg = 4000L;
    } else if (mg < -4000L) {
        mg = -4000L;
    }
    return (int16_t)mg;
}
