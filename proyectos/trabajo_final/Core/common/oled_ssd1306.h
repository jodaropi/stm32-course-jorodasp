/*
 * Core/common/oled_ssd1306.h
 * Controlador grafico para pantalla OLED SSD1306 128x64 por I2C (0x3C).
 */
#ifndef _OLED_SSD1306_H_
#define _OLED_SSD1306_H_

#include <stdbool.h>
#include <stdint.h>

#define OLED_WIDTH   128U
#define OLED_HEIGHT   64U

/* Inicializa la pantalla SSD1306 y limpia el framebuffer. */
bool oled_init(void);

/* Indica si la pantalla respondio correctamente por I2C. */
bool oled_is_ready(void);

/* Limpia todo el framebuffer (negro). */
void oled_clear(void);

/* Dibuja o borra un pixel en (x, y). */
void oled_draw_pixel(int16_t x, int16_t y, bool on);

/* Primitivas geometricas para cuadros, separadores y puntero del joystick. */
void oled_draw_hline(int16_t x, int16_t y, int16_t w, bool on);
void oled_draw_vline(int16_t x, int16_t y, int16_t h, bool on);
void oled_draw_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool on);
void oled_fill_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool on);
void oled_fill_circle(int16_t cx, int16_t cy, int16_t r, bool on);

/* Renderiza caracteres y cadenas ASCII con fuente 5x7 escalable. */
void oled_draw_char(int16_t x, int16_t y, char c, uint8_t scale, bool on);
void oled_draw_str(int16_t x, int16_t y, const char *str, uint8_t scale, bool on);
void oled_draw_str_centered(int16_t y, const char *str, uint8_t scale, bool on);

/* Envia el framebuffer completo (8 paginas x 128 bytes) a la OLED. */
bool oled_update(void);

#endif /* _OLED_SSD1306_H_ */
