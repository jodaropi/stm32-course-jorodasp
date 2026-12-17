/*
 * Core/app_console/snake_game.c
 * Juego 3 ("Serpiente"):
 *   - Cuadricula de 32 x 13 celdas (4x4 px) sobre OLED 128x64 (y = 12..63).
 *   - Cruce continuo en los bordes (wrap-around); muere al morderse a si misma.
 *   - Al comer un puntico crece +1 segmento, suma puntos y emite tono de comida.
 *   - Al morderse a si misma emite sonido grave descendente de muerte y muestra Game Over.
 *   - Oprimir SW (PC0) en cualquier momento regresa al menu principal.
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "snake_game.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "buzzer.h"
#include "game_io.h"
#include "uart_log.h"

/* Dimensiones de la cuadricula logica, longitud maxima y velocidades de avance. */
#define SNAKE_CELL_PX        4
#define SNAKE_GRID_W        32
#define SNAKE_GRID_H        13
#define SNAKE_ORIGIN_Y      12
#define SNAKE_MAX_LEN      200U
#define SNAKE_INIT_LEN       3U
#define SNAKE_STEP_MAX_MS  170U
#define SNAKE_STEP_MIN_MS   75U
#define SNAKE_JOY_THRESH    45

/* Estados internos del juego de la serpiente. */
typedef enum {
    SNAKE_STATE_PLAYING = 0,
    SNAKE_STATE_GAME_OVER
} snake_state_t;

/* Direcciones cardinales permitidas para el movimiento de la cabeza. */
typedef enum {
    DIR_RIGHT = 0,
    DIR_LEFT,
    DIR_UP,
    DIR_DOWN
} snake_dir_t;

/* Coordenada discreta en celdas dentro de la cuadricula del tablero. */
typedef struct {
    int8_t x;
    int8_t y;
} snake_pt_t;

/* Variables internas que representan el cuerpo de la serpiente, comida y marcador. */
static snake_state_t state = SNAKE_STATE_PLAYING;
static snake_pt_t body[SNAKE_MAX_LEN];
static uint16_t snake_len = SNAKE_INIT_LEN;
static snake_dir_t cur_dir = DIR_RIGHT;
static snake_dir_t next_dir = DIR_RIGHT;
static snake_pt_t food = {20, 6};

static uint32_t score = 0U;
static uint32_t best_score = 0U;
static uint32_t step_interval_ms = SNAKE_STEP_MAX_MS;
static uint32_t last_step_ms = 0U;
static uint32_t rng_state = 0x5A3C9611U;
static bool needs_redraw = true;

/* Prototipos privados de generacion de comida, lectura de joystick, logica y dibujo. */
static void rng_seed(void);
static uint32_t rng_next(void);
static void spawn_food(void);
static bool point_on_snake(int8_t x, int8_t y, uint16_t len);
static void read_joystick_dir(void);
static void step_snake(void);
static void play_eat_sfx(void);
static void play_die_sfx(void);
static void draw_playing(void);
static void draw_game_over(void);

/* Inicializa la serpiente con 3 segmentos en el centro y coloca el primer puntico de comida. */
void snake_game_start(void)
{
    uint32_t now = HAL_GetTick();

    game_io_set_all_leds(false);
    buzzer_off();
    joystick_clear_button_events();
    rng_seed();

    snake_len = SNAKE_INIT_LEN;
    for (uint16_t i = 0U; i < snake_len; i++) {
        body[i].x = (int8_t)(10 - (int8_t)i);
        body[i].y = 6;
    }

    cur_dir = DIR_RIGHT;
    next_dir = DIR_RIGHT;
    score = 0U;
    step_interval_ms = SNAKE_STEP_MAX_MS;
    last_step_ms = now;
    state = SNAKE_STATE_PLAYING;
    spawn_food();
    needs_redraw = true;
    uart_log_line("[SERPIENTE] Inicio de partida");
}

/* Detiene LEDs y buzzer si se interrumpe el juego para volver al menu principal. */
void snake_game_abort(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
}

/* Ejecuta un ciclo no bloqueante de lectura del joystick, avance de la serpiente y refresco OLED. */
snake_status_t snake_game_task(void)
{
    uint32_t now = HAL_GetTick();

    /* Oprimir SW (PC0) en cualquier momento sale automaticamente al menu principal. */
    if (joystick_consume_button_event()) {
        snake_game_abort();
        buzzer_sfx_back();
        return SNAKE_EXIT_TO_MENU;
    }

    switch (state) {
    case SNAKE_STATE_PLAYING:
        /* Lee continuamente el joystick entre pasos para responder con agilidad a giros rapidos. */
        read_joystick_dir();

        if ((now - last_step_ms) >= step_interval_ms) {
            last_step_ms = now;
            step_snake();
            needs_redraw = true;
        }

        if (needs_redraw) {
            if (state == SNAKE_STATE_PLAYING) {
                draw_playing();
            } else {
                draw_game_over();
            }
            needs_redraw = false;
        }
        break;

    case SNAKE_STATE_GAME_OVER:
        /* Mantiene la pantalla de fin de juego hasta que el usuario oprima SW. */
        if (needs_redraw) {
            draw_game_over();
            needs_redraw = false;
        }
        break;

    default:
        state = SNAKE_STATE_PLAYING;
        break;
    }

    return SNAKE_RUNNING;
}

/* Siembra el generador pseudoaleatorio combinando SysTick y lecturas crudas del ADC. */
static void rng_seed(void)
{
    uint16_t rx = 0U;
    uint16_t ry = 0U;
    uint32_t s;

    joystick_get_raw(&rx, &ry);
    s = HAL_GetTick() ^ ((uint32_t)rx << 12U) ^ ((uint32_t)ry << 3U) ^ 0x3C6EF372U;
    if (s == 0U) {
        s = 0x13579BDFU;
    }
    rng_state = s;
}

/* Genera un numero entero pseudoaleatorio de 32 bits mediante algoritmo xorshift32. */
static uint32_t rng_next(void)
{
    uint32_t x = rng_state;

    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    rng_state = x;
    return x;
}

/* Verifica si la coordenada (x, y) esta ocupada por alguno de los primeros 'len' segmentos. */
static bool point_on_snake(int8_t x, int8_t y, uint16_t len)
{
    for (uint16_t i = 0U; i < len; i++) {
        if ((body[i].x == x) && (body[i].y == y)) {
            return true;
        }
    }
    return false;
}

/* Elige una celda libre aleatoria para ubicar el siguiente puntico de comida. */
static void spawn_food(void)
{
    for (uint16_t tries = 0U; tries < 256U; tries++) {
        int8_t fx = (int8_t)(rng_next() % (uint32_t)SNAKE_GRID_W);
        int8_t fy = (int8_t)(rng_next() % (uint32_t)SNAKE_GRID_H);
        if (!point_on_snake(fx, fy, snake_len)) {
            food.x = fx;
            food.y = fy;
            return;
        }
    }

    /* Recorre la cuadricula secuencialmente como respaldo si hay pocas celdas libres. */
    for (int8_t fy = 0; fy < SNAKE_GRID_H; fy++) {
        for (int8_t fx = 0; fx < SNAKE_GRID_W; fx++) {
            if (!point_on_snake(fx, fy, snake_len)) {
                food.x = fx;
                food.y = fy;
                return;
            }
        }
    }
}

/* Traduce la inclinacion del joystick a la proxima direccion cardinal bloqueando giros de 180 grados. */
static void read_joystick_dir(void)
{
    int16_t x = 0;
    int16_t y = 0;
    int16_t abs_x;
    int16_t abs_y;

    joystick_get_norm(&x, &y);
    abs_x = (x < 0) ? (int16_t)(-x) : x;
    abs_y = (y < 0) ? (int16_t)(-y) : y;

    if ((abs_x < SNAKE_JOY_THRESH) && (abs_y < SNAKE_JOY_THRESH)) {
        return;
    }

    if (abs_x >= abs_y) {
        if ((x >= SNAKE_JOY_THRESH) && (cur_dir != DIR_LEFT)) {
            next_dir = DIR_RIGHT;
        } else if ((x <= -SNAKE_JOY_THRESH) && (cur_dir != DIR_RIGHT)) {
            next_dir = DIR_LEFT;
        }
    } else {
        if ((y >= SNAKE_JOY_THRESH) && (cur_dir != DIR_DOWN)) {
            next_dir = DIR_UP;
        } else if ((y <= -SNAKE_JOY_THRESH) && (cur_dir != DIR_UP)) {
            next_dir = DIR_DOWN;
        }
    }
}

/* Avanza la serpiente una celda, evalua automordida, crecimiento al comer y aceleracion gradual. */
static void step_snake(void)
{
    snake_pt_t head = body[0];
    snake_pt_t tail = body[snake_len - 1U];
    bool ate_food;
    uint16_t check_len;

    cur_dir = next_dir;

    /* Calcula la nueva posicion de la cabeza en la direccion seleccionada. */
    if (cur_dir == DIR_RIGHT) {
        head.x++;
    } else if (cur_dir == DIR_LEFT) {
        head.x--;
    } else if (cur_dir == DIR_UP) {
        head.y--;
    } else {
        head.y++;
    }

    /* Aplica envoltura continua en los bordes para que la unica causa de muerte sea morderse. */
    if (head.x < 0) {
        head.x = (int8_t)(SNAKE_GRID_W - 1);
    } else if (head.x >= SNAKE_GRID_W) {
        head.x = 0;
    }

    if (head.y < 0) {
        head.y = (int8_t)(SNAKE_GRID_H - 1);
    } else if (head.y >= SNAKE_GRID_H) {
        head.y = 0;
    }

    /* Si no come en este paso, la ultima celda de la cola se libera y no cuenta como colision. */
    ate_food = ((head.x == food.x) && (head.y == food.y));
    check_len = ate_food ? snake_len : (uint16_t)(snake_len - 1U);

    if (point_on_snake(head.x, head.y, check_len)) {
        char msg[64];
        if (score > best_score) {
            best_score = score;
        }
        play_die_sfx();
        state = SNAKE_STATE_GAME_OVER;
        (void)snprintf(msg, sizeof msg, "[SERPIENTE] Muerte! Puntos: %lu (Len: %u)",
                       (unsigned long)score, (unsigned int)snake_len);
        uart_log_line(msg);
        return;
    }

    /* Desplaza cada segmento hacia la posicion que ocupaba el segmento anterior. */
    for (uint16_t i = (uint16_t)(snake_len - 1U); i > 0U; i--) {
        body[i] = body[i - 1U];
    }
    body[0] = head;

    /* Al comer el puntico anade un segmento en la cola previa, incrementa puntaje y acelera. */
    if (ate_food) {
        if (snake_len < SNAKE_MAX_LEN) {
            body[snake_len] = tail;
            snake_len++;
        }
        score += 10U;
        if (score > best_score) {
            best_score = score;
        }
        if (step_interval_ms > SNAKE_STEP_MIN_MS) {
            step_interval_ms -= 3U;
        }
        play_eat_sfx();
        spawn_food();
    }
}

/* Reproduce un sonido alegre y agudo cuando la serpiente come un puntico. */
static void play_eat_sfx(void)
{
    static const buzzer_note_t notes[2] = {
        {880U, 45U},
        {1318U, 70U}
    };

    buzzer_play_melody(notes, 2U);
}

/* Reproduce un sonido grave descendente cuando la serpiente se muerde a si misma. */
static void play_die_sfx(void)
{
    static const buzzer_note_t notes[3] = {
        {330U, 100U},
        {220U, 120U},
        {131U, 240U}
    };

    buzzer_play_melody(notes, 3U);
}

/* Dibuja el marcador superior, el alimento parpadeante y todos los segmentos de la serpiente. */
static void draw_playing(void)
{
    char header[32];
    int16_t fx;
    int16_t fy;
    bool blink = ((HAL_GetTick() / 220U) % 2U) == 0U;

    oled_clear();
    (void)snprintf(header, sizeof header, "Pts:%lu  Tam:%u",
                   (unsigned long)score, (unsigned int)snake_len);
    oled_draw_str(2, 1, header, 1U, true);
    oled_draw_hline(0, 10, OLED_WIDTH, true);

    /* Dibuja el puntico de comida con borde parpadeante para destacarlo sobre la cuadricula. */
    fx = (int16_t)(food.x * SNAKE_CELL_PX);
    fy = (int16_t)(SNAKE_ORIGIN_Y + (food.y * SNAKE_CELL_PX));
    oled_fill_rect((int16_t)(fx + 1), (int16_t)(fy + 1), 2, 2, true);
    if (blink) {
        oled_draw_rect(fx, fy, 4, 4, true);
    }

    /* Dibuja la cabeza de 4x4 px y cada segmento del cuerpo de 3x3 px. */
    for (uint16_t i = 0U; i < snake_len; i++) {
        int16_t sx = (int16_t)(body[i].x * SNAKE_CELL_PX);
        int16_t sy = (int16_t)(SNAKE_ORIGIN_Y + (body[i].y * SNAKE_CELL_PX));
        if (i == 0U) {
            oled_fill_rect(sx, sy, 4, 4, true);
        } else {
            oled_fill_rect(sx, sy, 3, 3, true);
        }
    }

    (void)oled_update();
}

/* Dibuja la pantalla de derrota indicando el puntaje obtenido y el record de la sesion. */
static void draw_game_over(void)
{
    char line[32];

    oled_clear();
    oled_draw_str_centered(2, "SERPIENTE", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);
    oled_draw_str_centered(17, "MORISTE!", 2U, true);
    (void)snprintf(line, sizeof line, "Pts:%lu  Rec:%lu",
                   (unsigned long)score, (unsigned long)best_score);
    oled_draw_str_centered(39, line, 1U, true);
    oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
    (void)oled_update();
}
