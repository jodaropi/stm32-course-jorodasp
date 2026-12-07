/*
 * Core/common/rtc_ds1307.c
 * Driver del reloj en tiempo real DS1307 sobre el bus compartido I2C1 (direccion 0x68).
 * - Preserva la hora respaldada por la bateria del modulo si el reloj ya esta corriendo
 *   con una fecha valida.
 * - Solo carga la fecha/hora por defecto (2026-12-02 19:00:00) si el oscilador estaba
 *   detenido (CH = 1) o tenia fecha de fabrica invalida (ano < 2026).
 * - Si el DS1307 se desconecta fisicamente, mantiene un reloj sombra por SysTick y
 *   reintenta la reconexion cada 1 segundo sin frenar la OLED ni el joystick.
 */
#include "stm32f4xx_hal.h"
#include "rtc_ds1307.h"
#include "i2c_bus.h"

/* Direcciones de registros internos del DS1307 (codificados en formato BCD). */
#define DS1307_ADDR_7BIT      0x68U  /* Direccion fija I2C de 7 bits del DS1307 */
#define DS1307_REG_SEC        0x00U  /* Registro 0x00: segundos (bit 7 = CH, Clock Halt) */
#define DS1307_REG_DATE       0x04U  /* Registro 0x04..0x06: dia, mes y ano (00..99) */
#define DS1307_REG_CTRL       0x07U  /* Registro 0x07: control de salida de onda cuadrada SQW */
#define RTC_RETRY_COOLDOWN_MS 1000U  /* Intervalo de espera tras fallo I2C antes de reintentar */

/* Fecha y hora por defecto cuando el RTC nunca ha sido configurado: 2 dic 2026, 7:00 PM. */
#define DEFAULT_DAY           2U
#define DEFAULT_MONTH         12U
#define DEFAULT_YEAR          2026U
#define DEFAULT_DOW           3U   /* Miercoles */
#define DEFAULT_HOUR          19U
#define DEFAULT_MIN           0U
#define DEFAULT_SEC           0U

/*
 * Reloj sombra en RAM (fallback):
 *   - Si el modulo DS1307 tiene pila y esta conectado, shadow_dt se sincroniza con sus registros.
 *   - Si el DS1307 esta desconectado o sin energia, shadow_dt sigue contando por SysTick.
 */
static rtc_datetime_t shadow_dt = {
    .seconds      = DEFAULT_SEC,
    .minutes      = DEFAULT_MIN,
    .hours        = DEFAULT_HOUR,
    .dow          = DEFAULT_DOW,
    .day          = DEFAULT_DAY,
    .month        = DEFAULT_MONTH,
    .year         = DEFAULT_YEAR,
    .clock_halted = false,
    .hw_ok        = false
};
static uint32_t shadow_last_tick = 0U; /* Marca SysTick de la ultima actualizacion de segundos */
static uint32_t last_probe_tick = 0U;  /* Marca SysTick del ultimo sondeo I2C realizado */

/* Prototipos privados de conversion BCD, calendario y acceso I2C de bajo nivel. */
static uint8_t bin_to_bcd(uint8_t val);
static uint8_t bcd_to_bin(uint8_t bcd);
static uint8_t days_in_month(uint8_t month, uint16_t year);
static bool rtc_datetime_is_valid(const rtc_datetime_t *dt);
static void shadow_advance(void);
static bool ds1307_write_all(const rtc_datetime_t *dt);
static bool ds1307_read_all(rtc_datetime_t *dt);

/* Inicializa el DS1307 respetando la hora respaldada por pila si ya es valida. */
void rtc_init(void)
{
    rtc_datetime_t hw_dt = {0};
    uint8_t ctrl = 0x00U;

    shadow_last_tick = HAL_GetTick();
    last_probe_tick = shadow_last_tick;

    shadow_dt.seconds      = DEFAULT_SEC;
    shadow_dt.minutes      = DEFAULT_MIN;
    shadow_dt.hours        = DEFAULT_HOUR;
    shadow_dt.dow          = DEFAULT_DOW;
    shadow_dt.day          = DEFAULT_DAY;
    shadow_dt.month        = DEFAULT_MONTH;
    shadow_dt.year         = DEFAULT_YEAR;
    shadow_dt.clock_halted = false;
    shadow_dt.hw_ok        = false;

    if (!i2c1_is_device_ready(DS1307_ADDR_7BIT)) {
        return;
    }

    /* Deshabilitar salida de onda cuadrada SQW manteniendo el bit OUT en 0. */
    (void)i2c1_mem_write(DS1307_ADDR_7BIT, DS1307_REG_CTRL, &ctrl, 1U);

    /* Leer primero los registros actuales del DS1307 para conservar la hora de la bateria CR2032. */
    if (ds1307_read_all(&hw_dt) && rtc_datetime_is_valid(&hw_dt)) {
        shadow_dt = hw_dt;
        shadow_dt.hw_ok = true;
        return;
    }

    /* Solo si el reloj estaba detenido (CH=1) o con fecha de fabrica invalida, cargar 2026-12-02 19:00:00. */
    shadow_dt.hw_ok = ds1307_write_all(&shadow_dt);
}

/* Lee la hora actual del DS1307; si no responde, usa el reloj sombra y reintenta cada 1 s. */
bool rtc_get_datetime(rtc_datetime_t *dt)
{
    rtc_datetime_t hw_dt = {0};
    uint32_t now = HAL_GetTick();

    if (dt == NULL) {
        return false;
    }

    shadow_advance();

    /* Si antes fallo el I2C, esperar RTC_RETRY_COOLDOWN_MS antes de volver a sondear. */
    if (!shadow_dt.hw_ok && ((now - last_probe_tick) < RTC_RETRY_COOLDOWN_MS)) {
        *dt = shadow_dt;
        return false;
    }
    last_probe_tick = now;

    if (ds1307_read_all(&hw_dt)) {
        /* Si el modulo se reconecto pero tenia CH=1 o fecha invalida, reanudar con shadow_dt. */
        if (!rtc_datetime_is_valid(&hw_dt)) {
            shadow_dt.hw_ok = ds1307_write_all(&shadow_dt);
            *dt = shadow_dt;
            return shadow_dt.hw_ok;
        }
        shadow_dt = hw_dt;
        shadow_last_tick = now;
        *dt = hw_dt;
        return true;
    }

    shadow_dt.hw_ok = false;
    *dt = shadow_dt;
    return false;
}

/* Configura la hora en formato 24h en el DS1307 garantizando CH = 0. */
bool rtc_set_time(uint8_t hours, uint8_t minutes, uint8_t seconds)
{
    uint8_t regs[3];

    if ((hours > 23U) || (minutes > 59U) || (seconds > 59U)) {
        return false;
    }

    shadow_dt.hours        = hours;
    shadow_dt.minutes      = minutes;
    shadow_dt.seconds      = seconds;
    shadow_dt.clock_halted = false;
    shadow_last_tick     = HAL_GetTick();

    /* Bit 7 de 0x00 (CH) = 0 para mantener el oscilador activo; bit 6 de 0x02 = 0 (modo 24h). */
    regs[0] = (uint8_t)(bin_to_bcd(seconds) & 0x7FU);
    regs[1] = bin_to_bcd(minutes);
    regs[2] = (uint8_t)(bin_to_bcd(hours) & 0x3FU);

    shadow_dt.hw_ok = i2c1_mem_write(DS1307_ADDR_7BIT, DS1307_REG_SEC, regs, 3U);
    return shadow_dt.hw_ok;
}

/* Configura la fecha (dia, mes, ano) validando dias del mes y anos bisiestos. */
bool rtc_set_date(uint8_t day, uint8_t month, uint16_t year)
{
    uint8_t regs[3];
    uint8_t max_day;

    if ((month < 1U) || (month > 12U) || (year < 2000U) || (year > 2099U)) {
        return false;
    }

    max_day = days_in_month(month, year);
    if ((day < 1U) || (day > max_day)) {
        return false;
    }

    shadow_dt.day   = day;
    shadow_dt.month = month;
    shadow_dt.year  = year;

    regs[0] = bin_to_bcd(day);
    regs[1] = bin_to_bcd(month);
    regs[2] = bin_to_bcd((uint8_t)(year - 2000U));

    shadow_dt.hw_ok = i2c1_mem_write(DS1307_ADDR_7BIT, DS1307_REG_DATE, regs, 3U);
    return shadow_dt.hw_ok;
}

/* Verifica comunicacion I2C directa con el DS1307, bit CH = 0 y coherencia de registros. */
bool rtc_check(rtc_datetime_t *dt)
{
    rtc_datetime_t read_dt = {0};

    if (!ds1307_read_all(&read_dt)) {
        if (dt != NULL) {
            shadow_advance();
            shadow_dt.hw_ok = false;
            *dt = shadow_dt;
        }
        return false;
    }

    shadow_dt = read_dt;
    shadow_last_tick = HAL_GetTick();

    if (dt != NULL) {
        *dt = read_dt;
    }

    return rtc_datetime_is_valid(&read_dt);
}

/* Comprueba que el oscilador este activo (CH=0) y que fecha/hora sean coherentes. */
static bool rtc_datetime_is_valid(const rtc_datetime_t *dt)
{
    if ((dt == NULL) || dt->clock_halted) {
        return false;
    }
    if ((dt->year < 2026U) || (dt->year > 2099U)) {
        return false;
    }
    if ((dt->month < 1U) || (dt->month > 12U)) {
        return false;
    }
    if ((dt->day < 1U) || (dt->day > days_in_month(dt->month, dt->year))) {
        return false;
    }
    if ((dt->hours >= 24U) || (dt->minutes >= 60U) || (dt->seconds >= 60U)) {
        return false;
    }
    return true;
}

/* Escribe los 7 registros de tiempo/fecha (0x00..0x06) codificados en BCD. */
static bool ds1307_write_all(const rtc_datetime_t *dt)
{
    uint8_t regs[7];

    regs[0] = (uint8_t)(bin_to_bcd(dt->seconds) & 0x7FU); /* Bit CH = 0 */
    regs[1] = bin_to_bcd(dt->minutes);
    regs[2] = (uint8_t)(bin_to_bcd(dt->hours) & 0x3FU);   /* Formato 24h */
    regs[3] = bin_to_bcd((dt->dow >= 1U && dt->dow <= 7U) ? dt->dow : 1U);
    regs[4] = bin_to_bcd(dt->day);
    regs[5] = bin_to_bcd(dt->month);
    regs[6] = bin_to_bcd((uint8_t)(dt->year >= 2000U ? (dt->year - 2000U) : 0U));

    return i2c1_mem_write(DS1307_ADDR_7BIT, DS1307_REG_SEC, regs, 7U);
}

/* Lee los 7 registros BCD (0x00..0x06) del DS1307 y los convierte a binario. */
static bool ds1307_read_all(rtc_datetime_t *dt)
{
    uint8_t regs[7];

    if (!i2c1_mem_read(DS1307_ADDR_7BIT, DS1307_REG_SEC, regs, 7U)) {
        return false;
    }

    dt->clock_halted = ((regs[0] & 0x80U) != 0U);
    dt->seconds      = bcd_to_bin((uint8_t)(regs[0] & 0x7FU));
    dt->minutes      = bcd_to_bin((uint8_t)(regs[1] & 0x7FU));

    /* Soportar lectura tanto en modo 12h (bit 6=1) como en 24h (bit 6=0). */
    if ((regs[2] & 0x40U) != 0U) {
        uint8_t hr12 = bcd_to_bin((uint8_t)(regs[2] & 0x1FU));
        bool pm = ((regs[2] & 0x20U) != 0U);
        if (hr12 == 12U) {
            dt->hours = pm ? 12U : 0U;
        } else {
            dt->hours = pm ? (uint8_t)(hr12 + 12U) : hr12;
        }
    } else {
        dt->hours = bcd_to_bin((uint8_t)(regs[2] & 0x3FU));
    }

    dt->dow   = bcd_to_bin((uint8_t)(regs[3] & 0x07U));
    dt->day   = bcd_to_bin((uint8_t)(regs[4] & 0x3FU));
    dt->month = bcd_to_bin((uint8_t)(regs[5] & 0x1FU));
    dt->year  = (uint16_t)(2000U + bcd_to_bin(regs[6]));
    dt->hw_ok = true;

    return true;
}

/*
 * Avanza el reloj sombra por software usando los milisegundos de HAL_GetTick().
 * Desplaza shadow_last_tick exactamente en multiplos de 1000 ms para no perder fraccion
 * de segundo entre llamadas, y propaga acarreos de segundos -> minutos -> horas -> dias -> meses -> anos.
 */
static void shadow_advance(void)
{
    uint32_t now = HAL_GetTick();
    uint32_t elapsed_ms = now - shadow_last_tick;

    if (elapsed_ms < 1000U) {
        return;
    }

    uint32_t add_sec = elapsed_ms / 1000U;
    shadow_last_tick += add_sec * 1000U;

    while (add_sec > 0U) {
        add_sec--;
        shadow_dt.seconds++;
        if (shadow_dt.seconds >= 60U) {
            shadow_dt.seconds = 0U;
            shadow_dt.minutes++;
            if (shadow_dt.minutes >= 60U) {
                shadow_dt.minutes = 0U;
                shadow_dt.hours++;
                if (shadow_dt.hours >= 24U) {
                    shadow_dt.hours = 0U;
                    shadow_dt.day++;
                    if (shadow_dt.day > days_in_month(shadow_dt.month, shadow_dt.year)) {
                        shadow_dt.day = 1U;
                        shadow_dt.month++;
                        if (shadow_dt.month > 12U) {
                            shadow_dt.month = 1U;
                            shadow_dt.year++;
                        }
                    }
                }
            }
        }
    }
}

/* Convierte un entero binario (0..99) a formato BCD (nibble alto = decenas, bajo = unidades). */
static uint8_t bin_to_bcd(uint8_t val)
{
    return (uint8_t)(((val / 10U) << 4U) | (val % 10U));
}

/* Convierte un byte BCD del DS1307 a su entero binario equivalente (0..99). */
static uint8_t bcd_to_bin(uint8_t bcd)
{
    return (uint8_t)(((bcd >> 4U) * 10U) + (bcd & 0x0FU));
}

/* Devuelve la cantidad de dias del mes considerando la regla gregoriana de anos bisiestos. */
static uint8_t days_in_month(uint8_t month, uint16_t year)
{
    static const uint8_t days_tbl[12] = {31U, 28U, 31U, 30U, 31U, 30U, 31U, 31U, 30U, 31U, 30U, 31U};

    if ((month < 1U) || (month > 12U)) {
        return 31U;
    }
    if ((month == 2U) && (((year % 4U) == 0U && (year % 100U) != 0U) || ((year % 400U) == 0U))) {
        return 29U;
    }
    return days_tbl[month - 1U];
}
