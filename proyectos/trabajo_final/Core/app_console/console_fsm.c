/*
 * Core/app_console/console_fsm.c
 * Selector principal de juegos con joystick (PA0/PB0/PC0), OLED SSD1306 y buzzer (PA1).
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "console_fsm.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "buzzer.h"
#include "game_io.h"
#include "simon_game.h"
#include "ball_game.h"
#include "snake_game.h"
#include "flappy_game.h"
#include "safe_game.h"
#include "accel.h"
#include "uart_log.h"

/* Tiempos de permanencia en la pantalla de bienvenida y periodo de refresco del test hardware. */
#define SPLASH_DURATION_MS  1500U
#define HW_TEST_REFRESH_MS   100U

/* Opciones visibles en el menu principal de la consola. */
typedef enum {
    MENU_GAME_SIMON = 0,
    MENU_GAME_BALL,
    MENU_GAME_SNAKE,
    MENU_GAME_FLAPPY,
    MENU_GAME_SAFE,
    MENU_HW_TEST,
    MENU_ITEM_COUNT
} menu_item_t;

/* Estados globales gestionados por la maquina de estados de la consola. */
typedef enum {
    CONSOLE_STATE_SPLASH = 0,
    CONSOLE_STATE_MENU,
    CONSOLE_STATE_SIMON,
    CONSOLE_STATE_BALL,
    CONSOLE_STATE_SNAKE,
    CONSOLE_STATE_FLAPPY,
    CONSOLE_STATE_SAFE,
    CONSOLE_STATE_HW_TEST
} console_state_t;

/* Textos de cada entrada del menu principal mostrados en la OLED. */
static const char *menu_labels[MENU_ITEM_COUNT] = {
    "1. Simon Dice",
    "2. Pelotica (Acel)",
    "3. Serpiente",
    "4. Flappy Bird",
    "5. Caja Fuerte",
    "6. Test Hardware"
};

/* Variables internas de estado, cursor seleccionado, desplazamiento y control de redibujado. */
static console_state_t state = CONSOLE_STATE_SPLASH;
static menu_item_t menu_cursor = MENU_GAME_SIMON;
static uint8_t menu_scroll_top = 0U;
static uint32_t state_start_ms = 0U;
static uint32_t last_hw_draw_ms = 0U;
static bool needs_redraw = true;

/* Prototipos privados de renderizado para cada vista propia de la consola. */
static void draw_splash(void);
static void draw_menu(void);
static void draw_hw_test(void);

/* Inicializa la pantalla de arranque, posiciona el cursor en el primer juego y reproduce el sonido de bienvenida. */
void console_fsm_init(void)
{
    state = CONSOLE_STATE_SPLASH;
    menu_cursor = MENU_GAME_SIMON;
    menu_scroll_top = 0U;
    state_start_ms = HAL_GetTick();
    needs_redraw = true;
    buzzer_sfx_startup();
}

/* Ejecuta un ciclo no bloqueante de la interfaz principal o delega la ejecucion al juego activo. */
void console_fsm_task(void)
{
    uint32_t now = HAL_GetTick();
    joy_dir_t dir;

    switch (state) {
    case CONSOLE_STATE_SPLASH:
        /* Dibuja la portada inicial una sola vez y espera 1.5 s o una pulsacion de SW para pasar al menu. */
        if (needs_redraw) {
            draw_splash();
            needs_redraw = false;
        }
        if (((now - state_start_ms) >= SPLASH_DURATION_MS) ||
            joystick_consume_button_event()) {
            joystick_clear_button_events();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_MENU:
        /* Descarta eventos de pulsacion larga acumulados antes de navegar el menu. */
        (void)joystick_consume_long_press_event();

        /* Lee el joystick y desplaza el cursor verticalmente emitiendo un tono de navegacion. */
        dir = joystick_poll_nav_dir();
        if ((dir == JOY_DIR_DOWN) || (dir == JOY_DIR_RIGHT)) {
            menu_cursor = (menu_item_t)((menu_cursor + 1U) % MENU_ITEM_COUNT);
            buzzer_sfx_nav();
            needs_redraw = true;
        } else if ((dir == JOY_DIR_UP) || (dir == JOY_DIR_LEFT)) {
            menu_cursor = (menu_cursor == 0U) ? (menu_item_t)(MENU_ITEM_COUNT - 1U)
                                              : (menu_item_t)(menu_cursor - 1U);
            buzzer_sfx_nav();
            needs_redraw = true;
        }

        /* Al oprimir SW, reproduce el tono de confirmacion e ingresa al modulo seleccionado. */
        if (joystick_consume_button_event()) {
            buzzer_sfx_select();
            if (menu_cursor == MENU_GAME_SIMON) {
                state = CONSOLE_STATE_SIMON;
                simon_game_start();
            } else if (menu_cursor == MENU_GAME_BALL) {
                state = CONSOLE_STATE_BALL;
                ball_game_start();
            } else if (menu_cursor == MENU_GAME_SNAKE) {
                state = CONSOLE_STATE_SNAKE;
                snake_game_start();
            } else if (menu_cursor == MENU_GAME_FLAPPY) {
                state = CONSOLE_STATE_FLAPPY;
                flappy_game_start();
            } else if (menu_cursor == MENU_GAME_SAFE) {
                state = CONSOLE_STATE_SAFE;
                safe_game_start();
            } else {
                state = CONSOLE_STATE_HW_TEST;
                game_io_clear_switch_events();
                game_io_set_all_leds(false);
                needs_redraw = true;
            }
        }

        /* Actualiza la OLED solo cuando cambia la seleccion o al regresar desde un juego. */
        if (needs_redraw && (state == CONSOLE_STATE_MENU)) {
            draw_menu();
            needs_redraw = false;
        }
        break;

    case CONSOLE_STATE_SIMON:
        /* Permite regresar al menu por pulsacion larga de SW o cuando el propio juego solicita salir. */
        if (joystick_consume_long_press_event()) {
            simon_game_abort();
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            uart_log_line("[MENU] Regreso al menu principal");
            break;
        }
        if (simon_game_task() == SIMON_EXIT_TO_MENU) {
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_BALL:
        /* Atiende la salida de emergencia y ejecuta la tarea periodica del juego de la pelotica. */
        if (joystick_consume_long_press_event()) {
            ball_game_abort();
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            uart_log_line("[MENU] Regreso al menu principal");
            break;
        }
        if (ball_game_task() == BALL_EXIT_TO_MENU) {
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_SNAKE:
        /* Atiende la salida de emergencia y ejecuta la tarea periodica del juego de la serpiente. */
        if (joystick_consume_long_press_event()) {
            snake_game_abort();
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            uart_log_line("[MENU] Regreso al menu principal");
            break;
        }
        if (snake_game_task() == SNAKE_EXIT_TO_MENU) {
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_FLAPPY:
        /* Atiende la salida de emergencia y ejecuta la tarea periodica de Flappy Bird. */
        if (joystick_consume_long_press_event()) {
            flappy_game_abort();
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            uart_log_line("[MENU] Regreso al menu principal");
            break;
        }
        if (flappy_game_task() == FLAPPY_EXIT_TO_MENU) {
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_SAFE:
        /* Atiende la salida de emergencia y ejecuta la tarea periodica de la caja fuerte. */
        if (joystick_consume_long_press_event()) {
            safe_game_abort();
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            uart_log_line("[MENU] Regreso al menu principal");
            break;
        }
        if (safe_game_task() == SAFE_EXIT_TO_MENU) {
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
        }
        break;

    case CONSOLE_STATE_HW_TEST:
        /* Sale al menu al detectar pulsacion corta o larga en SW. */
        if (joystick_consume_button_event() || joystick_consume_long_press_event()) {
            game_io_set_all_leds(false);
            buzzer_sfx_back();
            state = CONSOLE_STATE_MENU;
            needs_redraw = true;
            break;
        }

        /* Refleja los 4 interruptores directamente en los 4 LEDs y activa el tono asociado en el buzzer. */
        {
            uint8_t active_cnt = 0U;
            uint16_t tone = 0U;

            for (uint8_t i = 0U; i < GAME_IO_NUM_CHANNELS; i++) {
                bool active = game_io_is_switch_active(i);
                game_io_set_led(i, active);
                if (active) {
                    tone = buzzer_get_led_freq(i);
                    active_cnt++;
                }
            }
            if (active_cnt > 0U) {
                buzzer_on(tone);
            } else {
                buzzer_off();
            }
        }

        /* Refresca las lecturas del joystick y del acelerometro en la OLED cada 100 ms. */
        if ((now - last_hw_draw_ms) >= HW_TEST_REFRESH_MS) {
            draw_hw_test();
            last_hw_draw_ms = now;
        }
        break;

    default:
        state = CONSOLE_STATE_MENU;
        needs_redraw = true;
        break;
    }
}

/* Devuelve el identificador textual del estado actual para reportes por consola UART. */
const char *console_fsm_get_state_name(void)
{
    switch (state) {
    case CONSOLE_STATE_SPLASH:      return "SPLASH";
    case CONSOLE_STATE_MENU:        return "MENU";
    case CONSOLE_STATE_SIMON:       return "SIMON_DICE";
    case CONSOLE_STATE_BALL:        return "PELOTICA";
    case CONSOLE_STATE_SNAKE:       return "SERPIENTE";
    case CONSOLE_STATE_FLAPPY:      return "FLAPPY_BIRD";
    case CONSOLE_STATE_SAFE:        return "CAJA_FUERTE";
    case CONSOLE_STATE_HW_TEST:     return "HW_TEST";
    default:                        return "UNKNOWN";
    }
}

/* Dibuja la pantalla de presentacion inicial con el titulo del proyecto. */
static void draw_splash(void)
{
    oled_clear();
    oled_draw_rect(0, 0, OLED_WIDTH, OLED_HEIGHT, true);
    oled_draw_str_centered(14, "ARCADE STM32", 1U, true);
    oled_draw_str_centered(30, "TRABAJO FINAL", 1U, true);
    oled_draw_str_centered(46, "F411 @ 100 MHz", 1U, true);
    (void)oled_update();
}

/* Renderiza el menu principal con ventana desplazable de 4 filas destacando la opcion activa. */
static void draw_menu(void)
{
    uint8_t cursor_idx = (uint8_t)menu_cursor;
    const uint8_t visible_rows = 4U;

    /* Ajusta la ventana visible para mantener siempre el cursor dentro de la pantalla. */
    if (cursor_idx < menu_scroll_top) {
        menu_scroll_top = cursor_idx;
    } else if (cursor_idx >= (uint8_t)(menu_scroll_top + visible_rows)) {
        menu_scroll_top = (uint8_t)(cursor_idx - visible_rows + 1U);
    }

    oled_clear();
    oled_draw_str_centered(2, "MENU DE JUEGOS", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    for (uint8_t row = 0U; row < visible_rows; row++) {
        uint8_t item_idx = (uint8_t)(menu_scroll_top + row);
        int16_t y = (int16_t)(16 + (row * 10));
        bool sel = (item_idx == cursor_idx);

        if (item_idx >= MENU_ITEM_COUNT) {
            break;
        }

        if (sel) {
            oled_fill_rect(2, y - 1, 118, 9, true);
            oled_draw_str(6, y, menu_labels[item_idx], 1U, false);
        } else {
            oled_draw_str(6, y, menu_labels[item_idx], 1U, true);
        }
    }

    /* Dibuja indicadores laterales discretos cuando existen opciones ocultas arriba o abajo. */
    if (menu_scroll_top > 0U) {
        oled_draw_str(121, 16, "^", 1U, true);
    }
    if ((uint8_t)(menu_scroll_top + visible_rows) < MENU_ITEM_COUNT) {
        oled_draw_str(121, 46, "v", 1U, true);
    }

    oled_draw_hline(0, 54, OLED_WIDTH, true);
    oled_draw_str_centered(56, "Joy:Elegir SW:Entrar", 1U, true);
    (void)oled_update();
}

/* Dibuja en tiempo real los ejes normalizados del joystick y las coordenadas AX/AY/AZ del acelerometro. */
static void draw_hw_test(void)
{
    char line[32];
    int16_t x_norm = 0;
    int16_t y_norm = 0;
    accel_data_t accel = {0};
    bool accel_ok;

    joystick_get_norm(&x_norm, &y_norm);
    accel_ok = accel_read_mg(&accel);

    oled_clear();
    oled_draw_str_centered(2, "TEST HARDWARE", 1U, true);
    oled_draw_hline(0, 11, OLED_WIDTH, true);

    (void)snprintf(line, sizeof line, "Joy X:%+4d%% Y:%+4d%%", (int)x_norm, (int)y_norm);
    oled_draw_str(2, 14, line, 1U, true);

    if (accel_ok) {
        (void)snprintf(line, sizeof line, "Acel:%s (0x%02X)",
                       accel_get_name(), (unsigned int)accel_get_addr());
        oled_draw_str(2, 24, line, 1U, true);

        (void)snprintf(line, sizeof line, "AX:%+5d AY:%+5d",
                       (int)accel.x_mg, (int)accel.y_mg);
        oled_draw_str(2, 34, line, 1U, true);

        (void)snprintf(line, sizeof line, "AZ:%+5d mg", (int)accel.z_mg);
        oled_draw_str(2, 44, line, 1U, true);
    } else {
        oled_draw_str(2, 26, "Acel: Desconectado", 1U, true);
        oled_draw_str(2, 37, "Revisa PB8/PB9", 1U, true);
    }

    oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
    (void)oled_update();
}
