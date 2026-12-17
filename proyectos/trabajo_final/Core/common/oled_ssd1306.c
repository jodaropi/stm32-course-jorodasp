/*
 * Core/common/oled_ssd1306.c
 * Driver I2C y motor grafico basico para pantalla OLED SSD1306 de 128x64 pixeles:
 *   - Framebuffer local en RAM de 1024 bytes (8 paginas horizontales de 128 columnas).
 *   - Buffer espejo oled_prev_buf[] para refresco diferencial (solo envia paginas modificadas).
 *   - Primitivas geometricas (pixel, lineas, rectangulos, circulo) y fuente ASCII 5x7 escalable.
 */
#include <string.h>
#include "stm32f4xx_hal.h"
#include "oled_ssd1306.h"
#include "i2c_bus.h"

/* Direccion I2C de 7 bits del controlador SSD1306 y geometria por paginas de 8 filas. */
#define SSD1306_ADDR_7BIT  0x3CU
#define SSD1306_PAGES      (OLED_HEIGHT / 8U)
#define SSD1306_BUF_SIZE   (OLED_WIDTH * SSD1306_PAGES)

/*
 * Buffers de video en RAM:
 *   - oled_buf:        cuadro actual sobre el que dibujan las primitivas.
 *   - oled_prev_buf:   copia exacta del ultimo cuadro enviado con exito a la OLED.
 *   - oled_force_full: fuerza el envio de las 8 paginas en el primer cuadro o tras un fallo I2C.
 *   - oled_ready:      indica si la pantalla respondio y acepto la secuencia de arranque.
 */
static uint8_t oled_buf[SSD1306_BUF_SIZE];
static uint8_t oled_prev_buf[SSD1306_BUF_SIZE];
static bool oled_force_full = true;
static bool oled_ready = false;
static bool oled_needs_reinit = false;
static uint32_t oled_last_reinit_ms = 0U;

/* Fuente compacta 5x7 para caracteres ASCII imprimibles 0x20 (' ') .. 0x7E ('~'). */
static const uint8_t font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* '\'' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}  /* '~' */
};

/* Envia un byte de comando al registro de control 0x00 del SSD1306. */
static bool oled_cmd(uint8_t cmd);
static bool oled_send_init_seq(void);

static bool oled_send_init_seq(void)
{
    static const uint8_t init_cmds[] = {
        0xAEU,        /* Display OFF */
        0xD5U, 0x80U, /* Display clock divide ratio */
        0xA8U, 0x3FU, /* Multiplex ratio: 1/64 duty */
        0xD3U, 0x00U, /* Display offset = 0 */
        0x40U,        /* Start line = 0 */
        0x8DU, 0x14U, /* Charge pump ON */
        0x20U, 0x02U, /* Page addressing mode */
        0xA1U,        /* Segment remap (col 127 -> SEG0) */
        0xC8U,        /* COM output scan direction remapped */
        0xDAU, 0x12U, /* COM pins hardware config for 128x64 */
        0x81U, 0xCFU, /* Contrast */
        0xD9U, 0xF1U, /* Pre-charge period */
        0xDBU, 0x40U, /* VCOMH deselect level */
        0xA4U,        /* Resume to RAM content display */
        0xA6U,        /* Normal display (non-inverted) */
        0xAFU         /* Display ON */
    };

    if (!i2c1_is_device_ready(SSD1306_ADDR_7BIT)) {
        return false;
    }

    for (uint16_t i = 0U; i < (uint16_t)(sizeof init_cmds); i++) {
        if (!oled_cmd(init_cmds[i])) {
            return false;
        }
    }

    return true;
}

/*
 * Inicializa el controlador SSD1306 enviando su tabla completa de configuracion:
 * bomba de carga interna activa (0x8D, 0x14), direccionamiento por paginas, contraste alto
 * y encendido de matriz (0xAF). Devuelve true si la pantalla respondio por I2C.
 */
bool oled_init(void)
{
    /* Esperar breve estabilizacion de alimentacion del controlador SSD1306 en arranque en frio. */
    if (HAL_GetTick() < 200U) {
        HAL_Delay(100U);
    }

    if (!oled_send_init_seq()) {
        oled_ready = false;
        oled_needs_reinit = true;
        return false;
    }

    oled_ready = true;
    oled_needs_reinit = false;
    oled_force_full = true;
    oled_clear();
    return oled_update();
}

/* Informa si la pantalla OLED ya fue inicializada con exito. */
bool oled_is_ready(void)
{
    return oled_ready;
}

/* Borra todo el framebuffer local poniendo a 0 sus 1024 bytes (pixeles apagados). */
void oled_clear(void)
{
    memset(oled_buf, 0, sizeof oled_buf);
}

/*
 * Dibuja o apaga un pixel en coordenadas (x, y) dentro de 128x64.
 * En el SSD1306 cada byte representa 8 pixeles verticales consecutivos de una columna:
 *   - pagina = y / 8 (0..7)
 *   - bit    = y % 8 (bit 0 arriba, bit 7 abajo)
 */
void oled_draw_pixel(int16_t x, int16_t y, bool on)
{
    uint16_t index;
    uint8_t bit_mask;

    if ((x < 0) || (x >= (int16_t)OLED_WIDTH) ||
        (y < 0) || (y >= (int16_t)OLED_HEIGHT)) {
        return;
    }

    index = (uint16_t)x + ((uint16_t)(y / 8) * OLED_WIDTH);
    bit_mask = (uint8_t)(1U << (uint8_t)(y % 8));

    if (on) {
        oled_buf[index] |= bit_mask;
    } else {
        oled_buf[index] &= (uint8_t)(~bit_mask);
    }
}

/* Traza una linea horizontal de ancho 'w' pixeles comenzando en (x, y). */
void oled_draw_hline(int16_t x, int16_t y, int16_t w, bool on)
{
    for (int16_t i = 0; i < w; i++) {
        oled_draw_pixel((int16_t)(x + i), y, on);
    }
}

/* Traza una linea vertical de alto 'h' pixeles comenzando en (x, y). */
void oled_draw_vline(int16_t x, int16_t y, int16_t h, bool on)
{
    for (int16_t i = 0; i < h; i++) {
        oled_draw_pixel(x, (int16_t)(y + i), on);
    }
}

/* Dibuja el contorno de un rectangulo de ancho 'w' y alto 'h' con esquina superior izquierda (x, y). */
void oled_draw_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool on)
{
    if ((w <= 0) || (h <= 0)) {
        return;
    }
    oled_draw_hline(x, y, w, on);
    oled_draw_hline(x, (int16_t)(y + h - 1), w, on);
    oled_draw_vline(x, y, h, on);
    oled_draw_vline((int16_t)(x + w - 1), y, h, on);
}

/* Dibuja un rectangulo relleno de ancho 'w' y alto 'h' (usado en barra de progreso y escala). */
void oled_fill_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool on)
{
    for (int16_t dy = 0; dy < h; dy++) {
        oled_draw_hline(x, (int16_t)(y + dy), w, on);
    }
}

/* Rellena un circulo centrado en (cx, cy) de radio 'r' mediante la ecuacion dx^2 + dy^2 <= r^2. */
void oled_fill_circle(int16_t cx, int16_t cy, int16_t r, bool on)
{
    int16_t r2 = (int16_t)(r * r);

    for (int16_t dy = (int16_t)(-r); dy <= r; dy++) {
        for (int16_t dx = (int16_t)(-r); dx <= r; dx++) {
            if (((dx * dx) + (dy * dy)) <= r2) {
                oled_draw_pixel((int16_t)(cx + dx), (int16_t)(cy + dy), on);
            }
        }
    }
}

/*
 * Dibuja un caracter ASCII en (x, y) usando la matriz de columnas font5x7[].
 * Si 'scale' > 1 cada pixel logico de la fuente se expande como un bloque scale x scale.
 */
void oled_draw_char(int16_t x, int16_t y, char c, uint8_t scale, bool on)
{
    uint8_t idx;

    if (scale == 0U) {
        scale = 1U;
    }

    if ((c < ' ') || (c > '~')) {
        c = ' ';
    }
    idx = (uint8_t)(c - ' ');

    for (uint8_t col = 0U; col < 5U; col++) {
        uint8_t col_bits = font5x7[idx][col];
        for (uint8_t row = 0U; row < 7U; row++) {
            if ((col_bits & (1U << row)) != 0U) {
                if (scale == 1U) {
                    oled_draw_pixel((int16_t)(x + col), (int16_t)(y + row), on);
                } else {
                    oled_fill_rect((int16_t)(x + (col * scale)),
                                   (int16_t)(y + (row * scale)),
                                   (int16_t)scale, (int16_t)scale, on);
                }
            }
        }
    }
}

/* Dibuja una cadena C en (x, y) avanzando 6 * scale pixeles (5 de glifo + 1 de separacion). */
void oled_draw_str(int16_t x, int16_t y, const char *str, uint8_t scale, bool on)
{
    int16_t cursor_x = x;
    int16_t step;

    if (str == NULL) {
        return;
    }
    if (scale == 0U) {
        scale = 1U;
    }
    step = (int16_t)(6U * scale);

    while (*str != '\0') {
        oled_draw_char(cursor_x, y, *str, scale, on);
        cursor_x = (int16_t)(cursor_x + step);
        str++;
    }
}

/* Dibuja una cadena centrada horizontalmente en la pantalla OLED (128 px). */
void oled_draw_str_centered(int16_t y, const char *str, uint8_t scale, bool on)
{
    size_t len;
    int16_t text_w;
    int16_t x;

    if (str == NULL) {
        return;
    }
    if (scale == 0U) {
        scale = 1U;
    }

    len = strlen(str);
    if (len == 0U) {
        return;
    }

    text_w = (int16_t)(((len * 6U) - 1U) * scale);
    x = (int16_t)(((int16_t)OLED_WIDTH - text_w) / 2);
    if (x < 0) {
        x = 0;
    }
    oled_draw_str(x, y, str, scale, on);
}

/*
 * Transfiere hacia la OLED unicamente las paginas de 128 bytes que cambiaron respecto al cuadro previo.
 * Al enviar por diferencia, mover el punto del joystick solo actualiza ~2 paginas (~25 ms en I2C
 * a 100 kHz) en lugar de los 1024 bytes completos (~95 ms). Si ocurre un error I2C, activa
 * oled_force_full para resincronizar toda la pantalla en la siguiente llamada.
 */
bool oled_update(void)
{
    uint8_t page_cmds[3];
    uint32_t now = HAL_GetTick();

    if (!oled_ready || oled_needs_reinit) {
        if ((now - oled_last_reinit_ms) < 300U) {
            return false;
        }
        oled_last_reinit_ms = now;
        if (!oled_send_init_seq()) {
            oled_ready = false;
            oled_needs_reinit = true;
            return false;
        }
        oled_ready = true;
        oled_needs_reinit = false;
        oled_force_full = true;
    }

    for (uint8_t page = 0U; page < SSD1306_PAGES; page++) {
        uint16_t offset = (uint16_t)page * OLED_WIDTH;

        /* Omitir paginas sin cambios para acelerar el refresco sobre I2C a 100 kHz. */
        if (!oled_force_full &&
            (memcmp(&oled_buf[offset], &oled_prev_buf[offset], OLED_WIDTH) == 0)) {
            continue;
        }

        /* Enviar pagina (0xB0..0xB7) y columna inicial 0x00 (nibble bajo 0x00 y alto 0x10). */
        page_cmds[0] = (uint8_t)(0xB0U | page);
        page_cmds[1] = 0x00U;
        page_cmds[2] = 0x10U;

        if (!i2c1_mem_write(SSD1306_ADDR_7BIT, 0x00U, page_cmds, 3U)) {
            oled_force_full = true;
            oled_needs_reinit = true;
            return false;
        }
        /* Prefijo I2C 0x40 indica que los 128 bytes siguientes son datos graficos de GDDRAM. */
        if (!i2c1_mem_write(SSD1306_ADDR_7BIT, 0x40U, &oled_buf[offset], OLED_WIDTH)) {
            oled_force_full = true;
            oled_needs_reinit = true;
            return false;
        }
        memcpy(&oled_prev_buf[offset], &oled_buf[offset], OLED_WIDTH);
    }

    oled_force_full = false;
    return true;
}

/* Escribe un comando individual hacia el registro de control 0x00 del SSD1306. */
static bool oled_cmd(uint8_t cmd)
{
    return i2c1_mem_write(SSD1306_ADDR_7BIT, 0x00U, &cmd, 1U);
}
