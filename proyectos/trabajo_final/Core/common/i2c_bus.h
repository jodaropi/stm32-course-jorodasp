/*
 * Core/common/i2c_bus.h
 * Bus I2C1 compartido en PB8 (SCL) y PB9 (SDA) para OLED SSD1306 (0x3C) y RTC DS1307 (0x68).
 */
#ifndef _I2C_BUS_H_
#define _I2C_BUS_H_

#include <stdbool.h>
#include <stdint.h>

/* Inicializa I2C1 a 100 kHz (compatible con DS1307 y SSD1306) con recuperacion de bus. */
void i2c1_init(void);

/* Verifica si un dispositivo con direccion de 7 bits responde en el bus I2C1. */
bool i2c1_is_device_ready(uint8_t addr_7bit);

/* Escribe bytes en un registro/direccion de memoria de un esclavo I2C. */
bool i2c1_mem_write(uint8_t addr_7bit, uint8_t mem_addr, const uint8_t *data, uint16_t len);

/* Lee bytes desde un registro/direccion de memoria de un esclavo I2C. */
bool i2c1_mem_read(uint8_t addr_7bit, uint8_t mem_addr, uint8_t *data, uint16_t len);

/* Transmite una trama directa al esclavo I2C. */
bool i2c1_master_transmit(uint8_t addr_7bit, const uint8_t *data, uint16_t len);

#endif /* _I2C_BUS_H_ */
