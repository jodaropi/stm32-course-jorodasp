/*
 * Core/common/accel.h
 * Driver I2C1 autodetectable para acelerometros comunes (MPU6050/6500/9250,
 * ADXL345, LIS3DH, LSM6DS3/DSL, MMA8451/8452) en PB8 (SCL) y PB9 (SDA).
 */
#ifndef _ACCEL_H_
#define _ACCEL_H_

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    ACCEL_TYPE_NONE = 0,
    ACCEL_TYPE_MPU6050,
    ACCEL_TYPE_ADXL345,
    ACCEL_TYPE_LIS3DH,
    ACCEL_TYPE_LSM6DS,
    ACCEL_TYPE_MMA845X
} accel_type_t;

typedef struct {
    int16_t x_mg;
    int16_t y_mg;
    int16_t z_mg;
} accel_data_t;

/* Detecta e inicializa el acelerometro conectado en el bus I2C1. */
bool accel_init(void);

/* Indica si un acelerometro fue detectado y configurado correctamente. */
bool accel_is_ready(void);

/* Devuelve el nombre del sensor detectado y su direccion de 7 bits. */
const char *accel_get_name(void);
uint8_t accel_get_addr(void);

/* Lee aceleracion en milli-g (1000 mg = 1 g) en los ejes del chip. */
bool accel_read_mg(accel_data_t *out);

#endif /* _ACCEL_H_ */
