/*
 * Core/common/rtc_ds1307.h
 * Controlador del RTC externo DS1307 por I2C (direccion 0x68).
 * Fecha y hora por defecto: 2 de diciembre de 2026, 19:00:00 (7:00 PM).
 */
#ifndef _RTC_DS1307_H_
#define _RTC_DS1307_H_

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  seconds;
    uint8_t  minutes;
    uint8_t  hours;        /* Formato 24h: 0..23 */
    uint8_t  dow;          /* Dia de la semana: 1..7 */
    uint8_t  day;          /* Dia del mes: 1..31 */
    uint8_t  month;        /* Mes: 1..12 */
    uint16_t year;         /* Ano completo: 2000..2099 */
    bool     clock_halted; /* Bit CH del registro 0x00 */
    bool     hw_ok;        /* true si el DS1307 respondio por I2C */
} rtc_datetime_t;

/* Inicializa el DS1307 y carga por defecto 2026-12-02 19:00:00 (7:00 PM). */
void rtc_init(void);

/* Lee la fecha y hora actuales del DS1307 (con respaldo por tick si el bus falla). */
bool rtc_get_datetime(rtc_datetime_t *dt);

/* Configura la hora del DS1307 (24 horas: hh 0..23, mm 0..59, ss 0..59). */
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds);

/* Configura la fecha del DS1307 (dd 1..31, mm 1..12, yyyy 2000..2099). */
bool rtc_set_date(uint8_t day, uint8_t month, uint16_t year);

/* Verifica comunicacion I2C, bit CH=0 y coherencia de registros del DS1307. */
bool rtc_check(rtc_datetime_t *dt);

#endif /* _RTC_DS1307_H_ */
