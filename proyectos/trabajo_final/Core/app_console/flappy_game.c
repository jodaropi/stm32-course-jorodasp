/*
 * Core/app_console/flappy_game.c
 * Juego 4 ("Flappy Bird") para STM32F411RE:
 *   1. Selector inicial entre dos modos de control:
 *        - Boton 1 (PB12): el pajaro vuela con cada pulsacion.
 *        - Modo Real (eje Z): usa la aceleracion vertical Z del acelerometro I2C1;
 *          cuando detecta una subida el pajaro asciende, y si se queda quieto o baja desciende.
 *   2. Obstaculos tipo tuberia que se desplazan de derecha a izquierda aumentando
 *      progresivamente velocidad, estrechez de hueco y frecuencia al avanzar.
 *   3. Temporizador pequeno en la barra superior mostrando el tiempo sin chocar.
 *   4. Oprimir SW (PC0) una vez iniciada la partida regresa automaticamente al menu.
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "flappy_game.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "accel.h"
#include "buzzer.h"
#include "game_io.h"
#include "uart_log.h"

/* Dimensiones del area jugable, del pajaro y de los obstaculos en la OLED 128x64. */
#define FLAPPY_FIELD_Y_MIN       10
#define FLAPPY_FIELD_Y_MAX       63
#define FLAPPY_BIRD_X            24
#define FLAPPY_BIRD_R             3
#define FLAPPY_PIPE_W            10
#define FLAPPY_MAX_PIPES          3U
#define FLAPPY_TICK_MS           30U
#define FLAPPY_CALIBRATE_MS     700U
#define FLAPPY_Z_UP_THRESH_MG   120
#define FLAPPY_Z_DN_THRESH_MG  -120

/* Modos de control seleccionables al entrar al juego. */
typedef enum {
    FLAPPY_MODE_BUTTON = 0,
    FLAPPY_MODE_REAL,
    FLAPPY_MODE_COUNT
} flappy_mode_t;

/* Estados internos del flujo de Flappy Bird. */
typedef enum {
    FLAPPY_STATE_SELECT_MODE = 0,
    FLAPPY_STATE_CALIBRATE,
    FLAPPY_STATE_PLAYING,
    FLAPPY_STATE_GAME_OVER
} flappy_state_t;

/* Estructura de cada par de obstaculos verticales (columna superior e inferior). */
typedef struct {
    int32_t x_fp;
    int16_t gap_y;
    int16_t gap_h;
    bool passed;
    bool active;
} flappy_pipe_t;

/* Etiquetas mostradas en el selector de modo inicial. */
static const char *mode_labels[FLAPPY_MODE_COUNT] = {
    "1. Boton 1",
    "2. Modo Real (Z)"
};

/* Variables de estado general, modo elegido y temporizadores. */
static flappy_state_t state = FLAPPY_STATE_SELECT_MODE;
static flappy_mode_t selected_mode = FLAPPY_MODE_BUTTON;
static uint32_t state_timer_ms = 0U;
static uint32_t last_tick_ms = 0U;
static uint32_t run_start_ms = 0U;
static uint32_t survival_ms = 0U;
static bool needs_redraw = true;

/* Variables de fisica del pajaro en punto fijo (100 unidades = 1 pixel). */
static int32_t bird_y_fp = 3600L;
static int32_t bird_vy_fp = 0L;

/* Arreglo de obstaculos activos, puntaje, nivel progresivo y records. */
static flappy_pipe_t pipes[FLAPPY_MAX_PIPES];
static uint32_t score = 0U;
static uint32_t best_score = 0U;
static uint32_t best_time_ms = 0U;
static uint8_t diff_level = 1U;
static uint32_t rng_state = 0x2468ACE1U;

/* Variables de calibracion del eje Z y deteccion de flanco de subida en modo Real. */
static int32_t cal_sum_z = 0;
static uint16_t cal_samples = 0U;
static uint32_t cal_last_sample_ms = 0U;
static int16_t zero_z_mg = 1000;
static int8_t z_sign = 1;
static bool z_lift_active = false;
static bool accel_ok = false;

/* Prototipos privados de logica, colisiones, dificultad progresiva y renderizado. */
static void rng_seed(void);
static uint32_t rng_next(void);
static void start_run(void);
static void spawn_pipe(uint8_t idx, int32_t x_fp);
static int16_t get_current_gap_h(void);
static int32_t get_current_speed_fp(void);
static int32_t get_current_spacing_fp(void);
static void update_difficulty(void);
static void step_physics(void);
static bool check_collision(void);
static void calibrate_z_now(void);
static void draw_select_mode(void);
static void draw_calibrate(void);
static void draw_playing(void);
static void draw_game_over(void);

/* Inicia Flappy Bird en la pantalla de seleccion entre modo Boton 1 y modo Real. */
void flappy_game_start(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
    game_io_set_fast_mode(true);
    game_io_clear_switch_events();
    joystick_clear_button_events();

    selected_mode = FLAPPY_MODE_BUTTON;
    state = FLAPPY_STATE_SELECT_MODE;
    state_timer_ms = HAL_GetTick();
    needs_redraw = true;
    uart_log_line("[FLAPPY] Seleccion de modo (Boton 1 / Real Z)");
}

/* Restaura el antirrebote normal y apaga LEDs y buzzer al salir hacia el menu principal. */
void flappy_game_abort(void)
{
    game_io_set_fast_mode(false);
    game_io_set_all_leds(false);
    buzzer_off();
}

/* Ejecuta un paso no bloqueante de la maquina de estados de Flappy Bird. */
flappy_status_t flappy_game_task(void)
{
    uint32_t now = HAL_GetTick();
    joy_dir_t dir;
    uint8_t sw_idx = 0U;

    /* Atiende primero la configuracion inicial de modo; luego SW sale al menu principal. */
    if (state == FLAPPY_STATE_SELECT_MODE) {
        dir = joystick_poll_nav_dir();
        if ((dir == JOY_DIR_DOWN) || (dir == JOY_DIR_RIGHT)) {
            selected_mode = (flappy_mode_t)((selected_mode + 1U) % FLAPPY_MODE_COUNT);
            buzzer_sfx_nav();
            needs_redraw = true;
        } else if ((dir == JOY_DIR_UP) || (dir == JOY_DIR_LEFT)) {
            selected_mode = (selected_mode == 0U) ? (flappy_mode_t)(FLAPPY_MODE_COUNT - 1U)
                                                  : (flappy_mode_t)(selected_mode - 1U);
            buzzer_sfx_nav();
            needs_redraw = true;
        }

        if (joystick_consume_button_event()) {
            buzzer_sfx_select();
            if (selected_mode == FLAPPY_MODE_REAL) {
                if (!accel_is_ready()) {
                    (void)accel_init();
                }
                accel_ok = accel_is_ready();
                cal_sum_z = 0;
                cal_samples = 0U;
                cal_last_sample_ms = 0U;
                zero_z_mg = 1000;
                z_sign = 1;
                state = FLAPPY_STATE_CALIBRATE;
                state_timer_ms = now;
                needs_redraw = true;
                uart_log_line("[FLAPPY] Calibrando eje Z del acelerometro");
            } else {
                start_run();
            }
        }

        if (needs_redraw) {
            draw_select_mode();
            needs_redraw = false;
        }
        return FLAPPY_RUNNING;
    }

    /* Una vez dentro del juego, oprimir SW (PC0) regresa automaticamente al menu principal. */
    if (joystick_consume_button_event()) {
        flappy_game_abort();
        buzzer_sfx_back();
        return FLAPPY_EXIT_TO_MENU;
    }

    switch (state) {
    case FLAPPY_STATE_CALIBRATE:
        /* Promedia el eje Z en reposo durante 700 ms para fijar la linea base de gravedad. */
        if (needs_redraw) {
            draw_calibrate();
            needs_redraw = false;
        }

        if ((now - cal_last_sample_ms) >= 40U) {
            accel_data_t sample;
            cal_last_sample_ms = now;
            if (accel_read_mg(&sample)) {
                cal_sum_z += (int32_t)sample.z_mg;
                cal_samples++;
                accel_ok = true;
            }
        }

        if ((now - state_timer_ms) >= FLAPPY_CALIBRATE_MS) {
            if (cal_samples > 0U) {
                zero_z_mg = (int16_t)(cal_sum_z / (int32_t)cal_samples);
                z_sign = (zero_z_mg >= 0) ? 1 : -1;
            }
            start_run();
        }
        break;

    case FLAPPY_STATE_PLAYING:
        /* En modo Boton 1, cada pulsacion del interruptor 1 impulsa al pajaro hacia arriba. */
        while (game_io_consume_switch_event(&sw_idx)) {
            if ((selected_mode == FLAPPY_MODE_BUTTON) && (sw_idx == 0U)) {
                bird_vy_fp = -255L;
                buzzer_play_tone(780U, 30U);
            } else if ((selected_mode == FLAPPY_MODE_REAL) && (sw_idx == 1U)) {
                z_sign = (int8_t)(-z_sign);
                buzzer_sfx_nav();
            } else if ((selected_mode == FLAPPY_MODE_REAL) && (sw_idx == 3U)) {
                calibrate_z_now();
                buzzer_sfx_select();
            }
        }

        /* Cada 30 ms avanza la fisica, los obstaculos, el temporizador y verifica choques. */
        if ((now - last_tick_ms) >= FLAPPY_TICK_MS) {
            last_tick_ms = now;
            survival_ms = now - run_start_ms;
            step_physics();

            if (check_collision()) {
                char msg[64];
                if (score > best_score) {
                    best_score = score;
                }
                if (survival_ms > best_time_ms) {
                    best_time_ms = survival_ms;
                }
                buzzer_sfx_wrong();
                state = FLAPPY_STATE_GAME_OVER;
                needs_redraw = true;
                (void)snprintf(msg, sizeof msg, "[FLAPPY] Choque! Tiempo: %lu.%lus Pts: %lu",
                               (unsigned long)(survival_ms / 1000U),
                               (unsigned long)((survival_ms % 1000U) / 100U),
                               (unsigned long)score);
                uart_log_line(msg);
                break;
            }

            draw_playing();
        }
        break;

    case FLAPPY_STATE_GAME_OVER:
        /* Muestra el resumen final; Boton 1 permite reiniciar rapido y SW vuelve al menu. */
        if (needs_redraw) {
            draw_game_over();
            needs_redraw = false;
        }
        if (game_io_consume_switch_event(&sw_idx) && (sw_idx == 0U)) {
            buzzer_sfx_select();
            start_run();
        }
        break;

    default:
        state = FLAPPY_STATE_SELECT_MODE;
        needs_redraw = true;
        break;
    }

    return FLAPPY_RUNNING;
}

/* Inicializa la semilla pseudoaleatoria con SysTick y ruido analogico del ADC. */
static void rng_seed(void)
{
    uint16_t rx = 0U;
    uint16_t ry = 0U;
    uint32_t s;

    joystick_get_raw(&rx, &ry);
    s = HAL_GetTick() ^ ((uint32_t)rx << 14U) ^ ((uint32_t)ry << 5U) ^ 0x6A09E667U;
    if (s == 0U) {
        s = 0x9E3779B9U;
    }
    rng_state = s;
}

/* Genera un entero pseudoaleatorio de 32 bits mediante xorshift32. */
static uint32_t rng_next(void)
{
    uint32_t x = rng_state;

    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    rng_state = x;
    return x;
}

/* Prepara una nueva partida reiniciando pajaro, obstaculos, dificultad y temporizador. */
static void start_run(void)
{
    uint32_t now = HAL_GetTick();
    int32_t spacing = 6400L;

    rng_seed();
    game_io_clear_switch_events();

    bird_y_fp = 3500L;
    bird_vy_fp = 0L;
    score = 0U;
    diff_level = 1U;
    z_lift_active = false;
    run_start_ms = now;
    survival_ms = 0U;
    last_tick_ms = now;

    /* Ubica los primeros obstaculos fuera del borde derecho con separacion uniforme. */
    for (uint8_t i = 0U; i < FLAPPY_MAX_PIPES; i++) {
        spawn_pipe(i, (int32_t)(12800L + ((int32_t)i * spacing)));
    }

    state = FLAPPY_STATE_PLAYING;
    needs_redraw = true;
    uart_log_line("[FLAPPY] Inicio de vuelo");
}

/* Crea un obstaculo en la posicion horizontal 'x_fp' con hueco aleatorio dentro del campo. */
static void spawn_pipe(uint8_t idx, int32_t x_fp)
{
    int16_t gap_h = get_current_gap_h();
    int16_t min_y = FLAPPY_FIELD_Y_MIN + 4;
    int16_t max_y = (int16_t)(FLAPPY_FIELD_Y_MAX - gap_h - 4);
    int16_t span = (int16_t)(max_y - min_y + 1);

    if (span < 1) {
        span = 1;
    }

    pipes[idx].x_fp = x_fp;
    pipes[idx].gap_h = gap_h;
    pipes[idx].gap_y = (int16_t)(min_y + (int16_t)(rng_next() % (uint32_t)span));
    pipes[idx].passed = false;
    pipes[idx].active = true;
}

/* Calcula la altura del hueco entre tuberias segun el nivel progresivo actual. */
static int16_t get_current_gap_h(void)
{
    int16_t gap = (int16_t)(28 - (int16_t)(diff_level - 1U));

    if (gap < 19) {
        gap = 19;
    }
    return gap;
}

/* Calcula la velocidad horizontal de desplazamiento de obstaculos en punto fijo por tick. */
static int32_t get_current_speed_fp(void)
{
    int32_t spd = 115L + ((int32_t)(diff_level - 1U) * 14L);

    if (spd > 235L) {
        spd = 235L;
    }
    return spd;
}

/* Calcula la separacion horizontal entre tuberias consecutivas segun la dificultad. */
static int32_t get_current_spacing_fp(void)
{
    int32_t spacing = 6400L - ((int32_t)(diff_level - 1U) * 170L);

    if (spacing < 4900L) {
        spacing = 4900L;
    }
    return spacing;
}

/* Incrementa el nivel de dificultad conforme aumentan las tuberias superadas o el tiempo. */
static void update_difficulty(void)
{
    uint8_t by_score = (uint8_t)(1U + (score / 3U));
    uint8_t by_time = (uint8_t)(1U + (survival_ms / 12000U));
    uint8_t next_lvl = (by_score > by_time) ? by_score : by_time;

    if (next_lvl > 10U) {
        next_lvl = 10U;
    }
    diff_level = next_lvl;
}

/* Actualiza la dinamica vertical del pajaro y desplaza las tuberias de derecha a izquierda. */
static void step_physics(void)
{
    int32_t speed_fp;
    int32_t max_x_fp = 0L;

    update_difficulty();

    if (selected_mode == FLAPPY_MODE_BUTTON) {
        /* Gravedad constante hacia abajo; los impulsos hacia arriba llegan por Boton 1. */
        bird_vy_fp += 24L;
    } else {
        /* Modo Real: lee la componente Z; sube al acelerar hacia arriba y baja en reposo o bajada. */
        accel_data_t sample;

        if (accel_read_mg(&sample)) {
            int32_t dz_up = ((int32_t)sample.z_mg - (int32_t)zero_z_mg) * (int32_t)z_sign;
            accel_ok = true;

            if (dz_up >= FLAPPY_Z_UP_THRESH_MG) {
                int32_t target_vy = -135L - ((dz_up - FLAPPY_Z_UP_THRESH_MG) / 3L);
                if (target_vy < -265L) {
                    target_vy = -265L;
                }
                bird_vy_fp = target_vy;
                if (!z_lift_active) {
                    z_lift_active = true;
                    buzzer_play_tone(780U, 28U);
                }
            } else {
                z_lift_active = false;
                if (dz_up <= FLAPPY_Z_DN_THRESH_MG) {
                    bird_vy_fp += 28L;
                } else {
                    bird_vy_fp += 18L;
                }
            }
        } else {
            /* Si el sensor se desconecta momentaneamente, aplica caida suave mientras se recupera. */
            accel_ok = false;
            z_lift_active = false;
            bird_vy_fp += 16L;
        }
    }

    if (bird_vy_fp > 310L) {
        bird_vy_fp = 310L;
    } else if (bird_vy_fp < -280L) {
        bird_vy_fp = -280L;
    }

    bird_y_fp += bird_vy_fp;

    /* Desplaza todas las tuberias activas y busca la posicion mas lejana a la derecha. */
    speed_fp = get_current_speed_fp();
    for (uint8_t i = 0U; i < FLAPPY_MAX_PIPES; i++) {
        if (pipes[i].active) {
            pipes[i].x_fp -= speed_fp;
            if (pipes[i].x_fp > max_x_fp) {
                max_x_fp = pipes[i].x_fp;
            }
        }
    }

    /* Reemplaza tuberias que salen por la izquierda y suma punto al cruzar el pajaro. */
    for (uint8_t i = 0U; i < FLAPPY_MAX_PIPES; i++) {
        int32_t pipe_right = (pipes[i].x_fp / 100L) + (int32_t)FLAPPY_PIPE_W;

        if (!pipes[i].passed && (pipe_right < (int32_t)(FLAPPY_BIRD_X - FLAPPY_BIRD_R))) {
            pipes[i].passed = true;
            score++;
            buzzer_play_tone(1046U, 30U);
        }

        if (pipe_right < 0L) {
            int32_t next_x = max_x_fp + get_current_spacing_fp();
            if (next_x < 12800L) {
                next_x = 12800L;
            }
            spawn_pipe(i, next_x);
            max_x_fp = next_x;
        }
    }
}

/* Evalua si el pajaro choca con el techo, el suelo o alguna tuberia superior/inferior. */
static bool check_collision(void)
{
    int16_t by = (int16_t)(bird_y_fp / 100L);

    if (((by - FLAPPY_BIRD_R) <= FLAPPY_FIELD_Y_MIN) ||
        ((by + FLAPPY_BIRD_R) >= FLAPPY_FIELD_Y_MAX)) {
        return true;
    }

    for (uint8_t i = 0U; i < FLAPPY_MAX_PIPES; i++) {
        int16_t px = (int16_t)(pipes[i].x_fp / 100L);
        int16_t px_end = (int16_t)(px + FLAPPY_PIPE_W - 1);

        if (((FLAPPY_BIRD_X + FLAPPY_BIRD_R) >= px) &&
            ((FLAPPY_BIRD_X - FLAPPY_BIRD_R) <= px_end)) {
            if (((by - FLAPPY_BIRD_R) < pipes[i].gap_y) ||
                ((by + FLAPPY_BIRD_R) > (pipes[i].gap_y + pipes[i].gap_h))) {
                return true;
            }
        }
    }

    return false;
}

/* Recalibra instantaneamente la referencia en reposo del eje Z con la lectura actual. */
static void calibrate_z_now(void)
{
    accel_data_t sample;

    if (accel_read_mg(&sample)) {
        zero_z_mg = sample.z_mg;
        z_sign = (zero_z_mg >= 0) ? 1 : -1;
        accel_ok = true;
    }
}

/* Dibuja el menu de seleccion inicial entre Boton 1 y Modo Real con acelerometro Z. */
static void draw_select_mode(void)
{
    oled_clear();
    oled_draw_str_centered(2, "FLAPPY BIRD", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);
    oled_draw_str_centered(16, "Elige el modo:", 1U, true);

    for (uint8_t i = 0U; i < FLAPPY_MODE_COUNT; i++) {
        int16_t y = (int16_t)(28 + (i * 12));
        bool sel = (i == (uint8_t)selected_mode);

        if (sel) {
            oled_fill_rect(6, y - 1, 116, 10, true);
            oled_draw_str(12, y, mode_labels[i], 1U, false);
        } else {
            oled_draw_str(12, y, mode_labels[i], 1U, true);
        }
    }

    oled_draw_str_centered(55, "Joy:Elegir SW:Entrar", 1U, true);
    (void)oled_update();
}

/* Dibuja la pantalla de calibracion del eje Z antes de iniciar el vuelo en Modo Real. */
static void draw_calibrate(void)
{
    char info[32];

    oled_clear();
    oled_draw_str_centered(2, "FLAPPY REAL (Z)", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);
    if (accel_is_ready()) {
        (void)snprintf(info, sizeof info, "Sensor: %s", accel_get_name());
    } else {
        (void)snprintf(info, sizeof info, "Buscando sensor...");
    }
    oled_draw_str_centered(20, info, 1U, true);
    oled_draw_str_centered(33, "Calibrando eje Z...", 1U, true);
    oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
    (void)oled_update();
}

/* Dibuja el temporizador compacto, puntaje, nivel, tuberias y pajaro en tiempo real. */
static void draw_playing(void)
{
    char header[32];
    int16_t by = (int16_t)(bird_y_fp / 100L);
    uint32_t sec = survival_ms / 1000U;
    uint32_t tenths = (survival_ms % 1000U) / 100U;

    oled_clear();

    /* Temporizador pequeno de supervivencia junto con puntos y nivel actual. */
    if ((selected_mode == FLAPPY_MODE_REAL) && !accel_ok) {
        (void)snprintf(header, sizeof header, "%lu.%lus Acel:DESC",
                       (unsigned long)sec, (unsigned long)tenths);
    } else {
        (void)snprintf(header, sizeof header, "%lu.%lus P:%lu N:%u",
                       (unsigned long)sec, (unsigned long)tenths,
                       (unsigned long)score, (unsigned int)diff_level);
    }
    oled_draw_str(2, 1, header, 1U, true);

    /* Lineas superior e inferior que delimitan la zona de vuelo. */
    oled_draw_hline(0, FLAPPY_FIELD_Y_MIN, OLED_WIDTH, true);
    oled_draw_hline(0, FLAPPY_FIELD_Y_MAX, OLED_WIDTH, true);

    /* Dibuja cada par de tuberias respetando los limites del area de juego. */
    for (uint8_t i = 0U; i < FLAPPY_MAX_PIPES; i++) {
        int16_t px = (int16_t)(pipes[i].x_fp / 100L);
        int16_t top_h = (int16_t)(pipes[i].gap_y - FLAPPY_FIELD_Y_MIN - 1);
        int16_t bot_y = (int16_t)(pipes[i].gap_y + pipes[i].gap_h);
        int16_t bot_h = (int16_t)(FLAPPY_FIELD_Y_MAX - bot_y);

        if (top_h > 0) {
            oled_fill_rect(px, (int16_t)(FLAPPY_FIELD_Y_MIN + 1), FLAPPY_PIPE_W, top_h, true);
        }
        if (bot_h > 0) {
            oled_fill_rect(px, bot_y, FLAPPY_PIPE_W, bot_h, true);
        }
    }

    /* Dibuja el pajaro con cuerpo circular, pico frontal y ala segun la velocidad vertical. */
    oled_fill_circle(FLAPPY_BIRD_X, by, FLAPPY_BIRD_R, true);
    oled_draw_pixel((int16_t)(FLAPPY_BIRD_X + 4), by, true);
    oled_draw_pixel((int16_t)(FLAPPY_BIRD_X + 4), (int16_t)(by + 1), true);
    if (bird_vy_fp < 0L) {
        oled_draw_pixel((int16_t)(FLAPPY_BIRD_X - 1), (int16_t)(by + 1), false);
    } else {
        oled_draw_pixel((int16_t)(FLAPPY_BIRD_X - 1), (int16_t)(by - 1), false);
    }

    (void)oled_update();
}

/* Dibuja la pantalla de choque mostrando tiempo de supervivencia, puntaje y record. */
static void draw_game_over(void)
{
    char line[32];

    oled_clear();
    oled_draw_str_centered(2, "FLAPPY BIRD", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);
    oled_draw_str_centered(16, "CHOCASTE!", 2U, true);

    (void)snprintf(line, sizeof line, "Tiempo: %lu.%lus",
                   (unsigned long)(survival_ms / 1000U),
                   (unsigned long)((survival_ms % 1000U) / 100U));
    oled_draw_str_centered(35, line, 1U, true);

    (void)snprintf(line, sizeof line, "Pts:%lu Rec:%lu N:%u",
                   (unsigned long)score,
                   (unsigned long)best_score,
                   (unsigned int)diff_level);
    oled_draw_str_centered(45, line, 1U, true);

    oled_draw_str_centered(55, "B1:Otra  SW:Menu", 1U, true);
    (void)oled_update();
}
