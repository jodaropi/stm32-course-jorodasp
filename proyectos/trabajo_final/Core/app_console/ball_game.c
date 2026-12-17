/*
 * Core/app_console/ball_game.c
 * Juego 2 ("Pelotica"): un jugador inclina la placa para llevar la pelota desde la
 * posicion inicial hasta la meta evitando obstaculos. Cada nivel incrementa la cantidad
 * de obstaculos (2, 4, 6, 8 y 10).
 *
 *   - Oprimir SW (PC0) en cualquier momento sale al menu principal.
 *   - Recuperacion automatica ante desconexion/reconexion en caliente del acelerometro.
 *   - Controles auxiliares con interruptores: SW1 invierte X, SW2 invierte Y,
 *     SW3 intercambia X/Y, SW4 recalibra el cero plano.
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "ball_game.h"
#include "accel.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "buzzer.h"
#include "game_io.h"
#include "uart_log.h"

/* Constantes geometricas del tablero, fisica y temporizacion de calibracion/transicion. */
#define BALL_NUM_LEVELS      5U
#define BALL_MAX_OBSTACLES  10U
#define BALL_RADIUS          3
#define GOAL_RADIUS          5
#define FIELD_X_MIN          1
#define FIELD_X_MAX        126
#define FIELD_Y_MIN         12
#define FIELD_Y_MAX         62
#define CALIBRATE_MS       900U
#define PHYSICS_TICK_MS     25U
#define LEVEL_CLEAR_MS    1500U
#define TILT_DEADZONE_MG    55

/* Estados internos que controlan la calibracion, partida activa y pantallas de cierre. */
typedef enum {
    BALL_STATE_CALIBRATE = 0,
    BALL_STATE_PLAYING,
    BALL_STATE_LEVEL_CLEAR,
    BALL_STATE_VICTORY
} ball_state_t;

/* Rectangulo de colision que representa un obstaculo dentro del campo de juego. */
typedef struct {
    int16_t x;
    int16_t y;
    int16_t w;
    int16_t h;
} ball_obs_t;

/* Definicion completa de un nivel: inicio, meta y arreglo de obstaculos. */
typedef struct {
    int16_t start_x;
    int16_t start_y;
    int16_t goal_x;
    int16_t goal_y;
    uint8_t obs_count;
    ball_obs_t obs[BALL_MAX_OBSTACLES];
} ball_level_t;

/* Mapa de los 5 niveles progresivos con 2, 4, 6, 8 y 10 obstaculos respectivamente. */
static const ball_level_t levels[BALL_NUM_LEVELS] = {
    /* Nivel 1: 2 obstaculos */
    {
        14, 37, 114, 37, 2U,
        {
            {44, 12, 5, 32},
            {82, 30, 5, 32}
        }
    },
    /* Nivel 2: 4 obstaculos */
    {
        12, 20, 116, 54, 4U,
        {
            {32, 12, 5, 34},
            {54, 28, 5, 34},
            {76, 12, 5, 34},
            {100, 32, 5, 30}
        }
    },
    /* Nivel 3: 6 obstaculos */
    {
        12, 54, 116, 20, 6U,
        {
            {26, 28, 5, 34},
            {46, 12, 5, 34},
            {66, 28, 5, 34},
            {86, 12, 5, 34},
            {104, 30, 5, 32},
            {109, 34, 17, 5}
        }
    },
    /* Nivel 4: 8 obstaculos */
    {
        11, 20, 116, 54, 8U,
        {
            {24, 12, 5, 34},
            {42, 28, 5, 34},
            {60, 12, 5, 34},
            {78, 28, 5, 34},
            {96, 12, 5, 34},
            {1,  38, 10, 5},
            {101, 26, 14, 5},
            {114, 34, 12, 5}
        }
    },
    /* Nivel 5: 10 obstaculos */
    {
        11, 54, 116, 19, 10U,
        {
            {24, 28, 5, 34},
            {42, 12, 5, 34},
            {60, 28, 5, 34},
            {78, 12, 5, 34},
            {96, 28, 5, 34},
            {1,  28, 10, 5},
            {47, 58, 13, 4},
            {83, 58, 13, 4},
            {114, 34, 12, 5},
            {101, 44, 10, 5}
        }
    }
};

/* Variables de estado del juego, nivel actual, puntaje y temporizadores. */
static ball_state_t state = BALL_STATE_CALIBRATE;
static uint8_t current_level = 0U;
static uint32_t score = 0U;
static uint32_t state_timer_ms = 0U;
static uint32_t last_phys_ms = 0U;
static uint32_t level_start_ms = 0U;

/* Acumuladores de calibracion no bloqueante tomados al ingresar al juego. */
static int32_t cal_sum_x = 0;
static int32_t cal_sum_y = 0;
static uint16_t cal_samples = 0U;
static uint32_t cal_last_sample_ms = 0U;

/* Posicion y velocidad de la pelota en punto fijo (100 unidades = 1 pixel). */
static int32_t ball_x_fp = 0;
static int32_t ball_y_fp = 0;
static int32_t ball_vx_fp = 0;
static int32_t ball_vy_fp = 0;

/* Calibracion de cero plano, orientacion de ejes y bandera de presencia del sensor. */
static int16_t zero_x_mg = 0;
static int16_t zero_y_mg = 0;
static int8_t sign_x = -1;
static int8_t sign_y = 1;
static bool swap_xy = false;
static bool sensor_ok = false;
static bool needs_redraw = true;

/* Prototipos privados de calibracion, fisica, colisiones y renderizado. */
static void calibrate_zero_now(void);
static void load_level(uint8_t lvl_idx);
static void step_physics(void);
static bool circle_hits_rect(int32_t cx, int32_t cy, int32_t r, const ball_obs_t *obs);
static void resolve_collisions(int32_t prev_x_fp, int32_t prev_y_fp);
static void draw_playfield(void);

/* Prepara la partida desde el nivel 1, intenta inicializar el acelerometro e inicia calibracion. */
void ball_game_start(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
    game_io_clear_switch_events();
    joystick_clear_button_events();

    current_level = 0U;
    score = 0U;
    sign_x = -1;
    sign_y = 1;
    swap_xy = false;
    zero_x_mg = 0;
    zero_y_mg = 0;
    cal_sum_x = 0;
    cal_sum_y = 0;
    cal_samples = 0U;
    cal_last_sample_ms = 0U;

    if (!accel_is_ready()) {
        (void)accel_init();
    }
    sensor_ok = accel_is_ready();

    state = BALL_STATE_CALIBRATE;
    state_timer_ms = HAL_GetTick();
    needs_redraw = true;
    uart_log_line("[PELOTICA] Calibrando e iniciando Nivel 1");
}

/* Apaga LEDs y buzzer si el jugador abandona la partida hacia el menu principal. */
void ball_game_abort(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
}

/* Ejecuta un ciclo no bloqueante de calibracion, movimiento por inclinacion y avance de niveles. */
ball_status_t ball_game_task(void)
{
    uint32_t now = HAL_GetTick();
    uint8_t sw_idx = 0U;

    /* Oprimir SW (PC0) en cualquier estado regresa inmediatamente al menu principal. */
    if (joystick_consume_button_event()) {
        ball_game_abort();
        buzzer_sfx_back();
        return BALL_EXIT_TO_MENU;
    }

    switch (state) {
    case BALL_STATE_CALIBRATE:
        /* Muestra el mensaje de calibracion y promedia muestras durante 900 ms sin bloquear. */
        if (needs_redraw) {
            char info[32];
            oled_clear();
            oled_draw_str_centered(2, "PELOTICA - 1 JUG", 1U, true);
            oled_draw_hline(0, 12, OLED_WIDTH, true);
            if (accel_is_ready()) {
                (void)snprintf(info, sizeof info, "Sensor: %s", accel_get_name());
            } else {
                (void)snprintf(info, sizeof info, "Buscando sensor...");
            }
            oled_draw_str_centered(20, info, 1U, true);
            oled_draw_str_centered(34, "Calibrando plano...", 1U, true);
            oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
            (void)oled_update();
            needs_redraw = false;
        }

        if ((now - cal_last_sample_ms) >= 50U) {
            accel_data_t sample;
            cal_last_sample_ms = now;
            if (accel_read_mg(&sample)) {
                cal_sum_x += sample.x_mg;
                cal_sum_y += sample.y_mg;
                cal_samples++;
                sensor_ok = true;
            }
        }

        if ((now - state_timer_ms) >= CALIBRATE_MS) {
            if (cal_samples > 0U) {
                zero_x_mg = (int16_t)(cal_sum_x / (int32_t)cal_samples);
                zero_y_mg = (int16_t)(cal_sum_y / (int32_t)cal_samples);
            }
            load_level(0U);
            state = BALL_STATE_PLAYING;
            last_phys_ms = now;
            needs_redraw = true;
        }
        break;

    case BALL_STATE_PLAYING:
        /* Atiende los 4 interruptores como controles auxiliares de orientacion y recalibracion. */
        if (game_io_consume_switch_event(&sw_idx)) {
            if (sw_idx == 0U) {
                sign_x = (int8_t)(-sign_x);
                buzzer_sfx_nav();
            } else if (sw_idx == 1U) {
                sign_y = (int8_t)(-sign_y);
                buzzer_sfx_nav();
            } else if (sw_idx == 2U) {
                swap_xy = !swap_xy;
                buzzer_sfx_nav();
            } else if (sw_idx == 3U) {
                calibrate_zero_now();
                buzzer_sfx_select();
            }
        }

        /* Cada 25 ms integra la fisica, verifica llegada a la meta y actualiza la OLED. */
        if ((now - last_phys_ms) >= PHYSICS_TICK_MS) {
            int32_t dx;
            int32_t dy;
            int32_t cx;
            int32_t cy;
            const ball_level_t *lvl = &levels[current_level];

            last_phys_ms = now;
            step_physics();

            cx = ball_x_fp / 100L;
            cy = ball_y_fp / 100L;
            dx = cx - (int32_t)lvl->goal_x;
            dy = cy - (int32_t)lvl->goal_y;

            /* Comprueba superposicion circular entre la pelota y la meta del nivel actual. */
            if (((dx * dx) + (dy * dy)) <= ((BALL_RADIUS + GOAL_RADIUS) * (BALL_RADIUS + GOAL_RADIUS))) {
                uint32_t elapsed_s = (now - level_start_ms) / 1000U;
                uint32_t time_bonus = (elapsed_s < 30U) ? ((30U - elapsed_s) * 5U) : 0U;
                uint32_t lvl_pts = (100U * (uint32_t)(current_level + 1U)) + time_bonus;
                char msg[64];

                score += lvl_pts;
                buzzer_sfx_correct();
                state_timer_ms = now;
                state = BALL_STATE_LEVEL_CLEAR;
                needs_redraw = true;
                (void)snprintf(msg, sizeof msg, "[PELOTICA] Nivel %u superado (+%lu pts)",
                               (unsigned int)(current_level + 1U),
                               (unsigned long)lvl_pts);
                uart_log_line(msg);
                break;
            }

            draw_playfield();
        }
        break;

    case BALL_STATE_LEVEL_CLEAR:
        /* Muestra el resumen del nivel superado y avanza al siguiente o a la pantalla de victoria. */
        if (needs_redraw) {
            char line[32];
            oled_clear();
            oled_draw_str_centered(6, "META ALCANZADA!", 1U, true);
            oled_draw_hline(0, 16, OLED_WIDTH, true);
            (void)snprintf(line, sizeof line, "Nivel %u OK!", (unsigned int)(current_level + 1U));
            oled_draw_str_centered(24, line, 2U, true);
            (void)snprintf(line, sizeof line, "Puntos: %lu", (unsigned long)score);
            oled_draw_str_centered(48, line, 1U, true);
            (void)oled_update();
            needs_redraw = false;
        }
        if ((now - state_timer_ms) >= LEVEL_CLEAR_MS) {
            if ((uint8_t)(current_level + 1U) < BALL_NUM_LEVELS) {
                load_level((uint8_t)(current_level + 1U));
                state = BALL_STATE_PLAYING;
                last_phys_ms = now;
                needs_redraw = true;
            } else {
                buzzer_sfx_win();
                state = BALL_STATE_VICTORY;
                needs_redraw = true;
                uart_log_line("[PELOTICA] Todos los niveles completados!");
            }
        }
        break;

    case BALL_STATE_VICTORY:
        /* Muestra el puntaje final tras superar todos los niveles disponibles. */
        if (needs_redraw) {
            char line[32];
            oled_clear();
            oled_draw_str_centered(2, "FELICIDADES!", 1U, true);
            oled_draw_hline(0, 12, OLED_WIDTH, true);
            oled_draw_str_centered(20, "GANASTE!", 2U, true);
            (void)snprintf(line, sizeof line, "Puntos: %lu", (unsigned long)score);
            oled_draw_str_centered(42, line, 1U, true);
            oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
            (void)oled_update();
            needs_redraw = false;
        }
        break;

    default:
        state = BALL_STATE_CALIBRATE;
        break;
    }

    return BALL_RUNNING;
}

/* Captura instantaneamente la lectura actual del acelerometro como referencia plana (0, 0). */
static void calibrate_zero_now(void)
{
    accel_data_t sample;

    if (accel_read_mg(&sample)) {
        zero_x_mg = sample.x_mg;
        zero_y_mg = sample.y_mg;
        sensor_ok = true;
    }
}

/* Posiciona la pelota en el punto de partida del nivel seleccionado con velocidad nula. */
static void load_level(uint8_t lvl_idx)
{
    const ball_level_t *lvl;

    if (lvl_idx >= BALL_NUM_LEVELS) {
        lvl_idx = 0U;
    }

    current_level = lvl_idx;
    lvl = &levels[current_level];
    ball_x_fp = (int32_t)lvl->start_x * 100L;
    ball_y_fp = (int32_t)lvl->start_y * 100L;
    ball_vx_fp = 0L;
    ball_vy_fp = 0L;
    level_start_ms = HAL_GetTick();
    game_io_clear_switch_events();
}

/* Lee la inclinacion del acelerometro, actualiza la velocidad con amortiguamiento y resuelve choques. */
static void step_physics(void)
{
    accel_data_t sample;
    int32_t ax;
    int32_t ay;
    int32_t tilt_x;
    int32_t tilt_y;
    int32_t prev_x;
    int32_t prev_y;

    /* Si el sensor esta desconectado temporalmente, detiene la pelota sin congelar el juego. */
    if (!accel_read_mg(&sample)) {
        sensor_ok = false;
        ball_vx_fp = 0L;
        ball_vy_fp = 0L;
        return;
    }
    sensor_ok = true;

    ax = (int32_t)sample.x_mg - (int32_t)zero_x_mg;
    ay = (int32_t)sample.y_mg - (int32_t)zero_y_mg;

    if (swap_xy) {
        int32_t tmp = ax;
        ax = ay;
        ay = tmp;
    }

    tilt_x = ax * (int32_t)sign_x;
    tilt_y = ay * (int32_t)sign_y;

    /* Aplica una zona muerta de +-55 mg para evitar deriva cuando la placa reposa plana. */
    if ((tilt_x > -TILT_DEADZONE_MG) && (tilt_x < TILT_DEADZONE_MG)) {
        tilt_x = 0L;
    }
    if ((tilt_y > -TILT_DEADZONE_MG) && (tilt_y < TILT_DEADZONE_MG)) {
        tilt_y = 0L;
    }

    /* Integra aceleracion con friccion del 16 % y limita la velocidad maxima a 3.5 px/tick. */
    ball_vx_fp = ((ball_vx_fp * 84L) / 100L) + ((tilt_x * 45L) / 100L);
    ball_vy_fp = ((ball_vy_fp * 84L) / 100L) + ((tilt_y * 45L) / 100L);

    if (ball_vx_fp > 350L) {
        ball_vx_fp = 350L;
    } else if (ball_vx_fp < -350L) {
        ball_vx_fp = -350L;
    }
    if (ball_vy_fp > 350L) {
        ball_vy_fp = 350L;
    } else if (ball_vy_fp < -350L) {
        ball_vy_fp = -350L;
    }

    prev_x = ball_x_fp;
    prev_y = ball_y_fp;
    ball_x_fp += ball_vx_fp;
    ball_y_fp += ball_vy_fp;

    resolve_collisions(prev_x, prev_y);
}

/* Evalua la interseccion geometrica entre el circulo de la pelota y un obstaculo rectangular. */
static bool circle_hits_rect(int32_t cx, int32_t cy, int32_t r, const ball_obs_t *obs)
{
    int32_t closest_x = cx;
    int32_t closest_y = cy;
    int32_t dx;
    int32_t dy;
    int32_t max_x = (int32_t)obs->x + (int32_t)obs->w - 1L;
    int32_t max_y = (int32_t)obs->y + (int32_t)obs->h - 1L;

    if (closest_x < (int32_t)obs->x) {
        closest_x = (int32_t)obs->x;
    } else if (closest_x > max_x) {
        closest_x = max_x;
    }

    if (closest_y < (int32_t)obs->y) {
        closest_y = (int32_t)obs->y;
    } else if (closest_y > max_y) {
        closest_y = max_y;
    }

    dx = cx - closest_x;
    dy = cy - closest_y;
    return (((dx * dx) + (dy * dy)) <= (r * r));
}

/* Restringe la pelota al borde del tablero y resuelve colisiones por ejes contra obstaculos. */
static void resolve_collisions(int32_t prev_x_fp, int32_t prev_y_fp)
{
    const ball_level_t *lvl = &levels[current_level];
    int32_t min_cx = (FIELD_X_MIN + BALL_RADIUS) * 100L;
    int32_t max_cx = (FIELD_X_MAX - BALL_RADIUS) * 100L;
    int32_t min_cy = (FIELD_Y_MIN + BALL_RADIUS) * 100L;
    int32_t max_cy = (FIELD_Y_MAX - BALL_RADIUS) * 100L;
    int32_t cx;
    int32_t cy;
    bool hit_x = false;
    bool hit_y = false;

    /* Limites externos del area de juego. */
    if (ball_x_fp < min_cx) {
        ball_x_fp = min_cx;
        ball_vx_fp = 0L;
    } else if (ball_x_fp > max_cx) {
        ball_x_fp = max_cx;
        ball_vx_fp = 0L;
    }

    if (ball_y_fp < min_cy) {
        ball_y_fp = min_cy;
        ball_vy_fp = 0L;
    } else if (ball_y_fp > max_cy) {
        ball_y_fp = max_cy;
        ball_vy_fp = 0L;
    }

    /* Comprueba primero el desplazamiento en X manteniendo la Y previa para permitir deslizamiento. */
    cx = ball_x_fp / 100L;
    cy = prev_y_fp / 100L;
    for (uint8_t i = 0U; i < lvl->obs_count; i++) {
        if (circle_hits_rect(cx, cy, BALL_RADIUS, &lvl->obs[i])) {
            hit_x = true;
            break;
        }
    }
    if (hit_x) {
        ball_x_fp = prev_x_fp;
        ball_vx_fp = 0L;
    }

    /* Comprueba luego el desplazamiento en Y respecto a la posicion X ya validada. */
    cx = ball_x_fp / 100L;
    cy = ball_y_fp / 100L;
    for (uint8_t i = 0U; i < lvl->obs_count; i++) {
        if (circle_hits_rect(cx, cy, BALL_RADIUS, &lvl->obs[i])) {
            hit_y = true;
            break;
        }
    }
    if (hit_y) {
        ball_y_fp = prev_y_fp;
        ball_vy_fp = 0L;
    }
}

/* Renderiza el marcador superior, el marco, los obstaculos, la meta parpadeante y la pelota. */
static void draw_playfield(void)
{
    char header[32];
    const ball_level_t *lvl = &levels[current_level];
    int16_t bx = (int16_t)(ball_x_fp / 100L);
    int16_t by = (int16_t)(ball_y_fp / 100L);
    bool blink_goal = ((HAL_GetTick() / 250U) % 2U) == 0U;

    oled_clear();
    if (sensor_ok) {
        (void)snprintf(header, sizeof header, "Niv:%u/%u  Pts:%lu",
                       (unsigned int)(current_level + 1U),
                       (unsigned int)BALL_NUM_LEVELS,
                       (unsigned long)score);
    } else {
        (void)snprintf(header, sizeof header, "N%u Acel:DESC SW:Sal",
                       (unsigned int)(current_level + 1U));
    }
    oled_draw_str(2, 1, header, 1U, true);

    oled_draw_rect(0, 11, OLED_WIDTH, 53, true);

    for (uint8_t i = 0U; i < lvl->obs_count; i++) {
        oled_fill_rect(lvl->obs[i].x, lvl->obs[i].y, lvl->obs[i].w, lvl->obs[i].h, true);
    }

    oled_draw_rect((int16_t)(lvl->goal_x - 4), (int16_t)(lvl->goal_y - 4), 9, 9, true);
    if (blink_goal) {
        oled_fill_rect((int16_t)(lvl->goal_x - 2), (int16_t)(lvl->goal_y - 2), 5, 5, true);
    } else {
        oled_draw_pixel(lvl->goal_x, lvl->goal_y, true);
    }

    oled_fill_circle(bx, by, BALL_RADIUS, true);

    (void)oled_update();
}
