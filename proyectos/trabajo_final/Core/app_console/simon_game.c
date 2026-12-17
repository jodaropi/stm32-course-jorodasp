/*
 * Core/app_console/simon_game.c
 * Implementacion completa del juego Simon Dice para STM32F411RE:
 *   1. Seleccion de numero de jugadores (1..3) con joystick + sonidos distintos mover/oprimir.
 *   2. Seleccion de dificultad (Facil, Normal, Dificil) variando longitud, velocidad y tiempo limite.
 *   3. Pantalla "Jugador X preparate!" antes de cada turno.
 *   4. Secuencia aleatoria de LEDs con buzzer sincronizado (suena y se apaga con cada LED).
 *   5. Lectura de los 4 interruptores con tono por pulsacion, verificacion en tiempo real,
 *      indicacion "CORRECTO!" / "INCORRECTO!" en OLED y puntuacion por ronda.
 *   6. Pantalla final de puntuaciones y ganador.
 */
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "simon_game.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "buzzer.h"
#include "game_io.h"
#include "uart_log.h"

/* Constantes de longitud maxima de secuencia y temporizaciones de animacion/retroalimentacion. */
#define SIMON_MAX_SEQ          12U
#define SIMON_PREP_MS        1800U
#define SIMON_FEEDBACK_MS    1600U
#define SIMON_BTN_TONE_MS     150U
#define SIMON_OLED_REFRESH_MS 100U

/* Estados internos que gobiernan el flujo completo del juego Simon Dice. */
typedef enum {
    SIMON_STATE_SELECT_PLAYERS = 0,
    SIMON_STATE_SELECT_DIFF,
    SIMON_STATE_PLAYER_PREP,
    SIMON_STATE_SHOW_ON,
    SIMON_STATE_SHOW_OFF,
    SIMON_STATE_WAIT_INPUT,
    SIMON_STATE_INPUT_HOLD,
    SIMON_STATE_ROUND_RESULT,
    SIMON_STATE_GAME_OVER
} simon_state_t;

/* Niveles de dificultad seleccionables antes de iniciar la partida. */
typedef enum {
    DIFF_EASY = 0,
    DIFF_NORMAL,
    DIFF_HARD,
    DIFF_COUNT
} simon_diff_t;

/* Parametros de configuracion propios de cada nivel de dificultad. */
typedef struct {
    const char *name;
    const char *hint;
    uint8_t start_len;
    uint8_t max_rounds;
    uint16_t led_on_ms;
    uint16_t led_gap_ms;
    uint32_t reply_timeout_ms;
    uint16_t score_mult;
} simon_diff_cfg_t;

/* Estructura que almacena la secuencia asignada, puntaje acumulado y vigencia de un jugador. */
typedef struct {
    uint8_t seq[SIMON_MAX_SEQ];
    uint8_t seq_len;
    uint32_t score;
    bool alive;
} simon_player_t;

/* Tabla de dificultades: ajusta cantidad de LEDs, velocidad de reproduccion y tiempo limite. */
static const simon_diff_cfg_t diff_table[DIFF_COUNT] = {
    {"Facil",   "2..5 LED | 5.0s", 2U, 4U, 600U, 300U, 5000U, 1U},
    {"Normal",  "3..8 LED | 3.0s", 3U, 6U, 400U, 200U, 3000U, 2U},
    {"Dificil", "4..11LED | 1.8s", 4U, 8U, 220U, 110U, 1800U, 3U}
};

/* Variables de estado de la partida, turno vigente y temporizadores no bloqueantes. */
static simon_state_t state = SIMON_STATE_SELECT_PLAYERS;
static uint8_t num_players = 1U;
static simon_diff_t selected_diff = DIFF_EASY;
static simon_player_t players[SIMON_MAX_PLAYERS];

static uint8_t current_player = 0U;
static uint8_t current_round = 1U;
static uint8_t show_idx = 0U;
static uint8_t input_idx = 0U;
static uint32_t state_timer_ms = 0U;
static uint32_t step_start_ms = 0U;
static uint32_t last_draw_ms = 0U;
static bool needs_redraw = true;

/* Variables de retroalimentacion visual y sonora para cada paso o ronda completada. */
static uint8_t active_fb_led = 0U;
static uint32_t fb_led_start_ms = 0U;
static bool turn_failed = false;
static bool last_round_ok = false;
static bool last_fail_timeout = false;
static uint8_t last_expected_led = 0U;
static uint8_t last_pressed_led = 0U;
static uint32_t last_round_points = 0U;
static uint32_t best_score = 0U;

/* Estado interno del generador pseudoaleatorio xorshift32. */
static uint32_t rng_state = 0x12345678U;

/* Prototipos privados de generacion aleatoria, control de turnos y renderizado OLED. */
static void rng_seed(void);
static uint8_t rng_next_led(void);
static void start_match(void);
static void prepare_player_turn(void);
static bool advance_to_next_turn(void);
static void enter_state(simon_state_t next_state);
static void draw_screen(void);
static void draw_select_players(void);
static void draw_select_diff(void);
static void draw_player_prep(void);
static void draw_show_seq(void);
static void draw_wait_input(void);
static void draw_round_result(void);
static void draw_game_over(void);

/* Inicia el juego Simon Dice en la pantalla de seleccion de jugadores (1 a 3). */
void simon_game_start(void)
{
    num_players = 1U;
    selected_diff = DIFF_EASY;
    game_io_set_all_leds(false);
    buzzer_off();
    game_io_clear_switch_events();
    joystick_clear_button_events();
    enter_state(SIMON_STATE_SELECT_PLAYERS);
    uart_log_line("[SIMON] Seleccion de jugadores (1-3)");
}

/* Detiene LEDs y buzzer ante una salida forzada hacia el menu principal. */
void simon_game_abort(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
}

/* Ejecuta un paso no bloqueante de la maquina de estados de Simon Dice. */
simon_status_t simon_game_task(void)
{
    uint32_t now = HAL_GetTick();
    joy_dir_t dir;
    uint8_t sw_idx = 0U;
    const simon_diff_cfg_t *cfg = &diff_table[selected_diff];

    /* Fase inicial: configuracion previa (jugadores y dificultad) o salida con SW en partida. */
    switch (state) {
    case SIMON_STATE_SELECT_PLAYERS:
        dir = joystick_poll_nav_dir();
        if ((dir == JOY_DIR_RIGHT) || (dir == JOY_DIR_DOWN)) {
            num_players = (num_players >= SIMON_MAX_PLAYERS) ? 1U : (uint8_t)(num_players + 1U);
            buzzer_sfx_nav();
            needs_redraw = true;
        } else if ((dir == JOY_DIR_LEFT) || (dir == JOY_DIR_UP)) {
            num_players = (num_players <= 1U) ? SIMON_MAX_PLAYERS : (uint8_t)(num_players - 1U);
            buzzer_sfx_nav();
            needs_redraw = true;
        }

        if (joystick_consume_button_event()) {
            buzzer_sfx_select();
            enter_state(SIMON_STATE_SELECT_DIFF);
        }
        break;

    case SIMON_STATE_SELECT_DIFF:
        dir = joystick_poll_nav_dir();
        if ((dir == JOY_DIR_DOWN) || (dir == JOY_DIR_RIGHT)) {
            selected_diff = (simon_diff_t)((selected_diff + 1U) % DIFF_COUNT);
            buzzer_sfx_nav();
            needs_redraw = true;
        } else if ((dir == JOY_DIR_UP) || (dir == JOY_DIR_LEFT)) {
            selected_diff = (selected_diff == 0U) ? (simon_diff_t)(DIFF_COUNT - 1U)
                                                  : (simon_diff_t)(selected_diff - 1U);
            buzzer_sfx_nav();
            needs_redraw = true;
        }

        if (joystick_consume_button_event()) {
            buzzer_sfx_select();
            start_match();
        }
        break;

    default:
        /* Una vez iniciada la partida, oprimir SW (PC0) regresa automaticamente al menu principal. */
        if (joystick_consume_button_event()) {
            simon_game_abort();
            buzzer_sfx_back();
            return SIMON_EXIT_TO_MENU;
        }
        break;
    }

    /* Fase operativa: atiende los estados activos de secuencia, captura de interruptores y resultados. */
    switch (state) {
    case SIMON_STATE_SELECT_PLAYERS:
    case SIMON_STATE_SELECT_DIFF:
        break;

    case SIMON_STATE_PLAYER_PREP:
        /* Mantiene el aviso de preparacion antes de encender el primer LED de la secuencia. */
        if ((now - state_timer_ms) >= SIMON_PREP_MS) {
            show_idx = 0U;
            enter_state(SIMON_STATE_SHOW_ON);
            game_io_set_led(players[current_player].seq[show_idx], true);
            buzzer_on(buzzer_get_led_freq(players[current_player].seq[show_idx]));
        }
        break;

    case SIMON_STATE_SHOW_ON:
        /* Apaga LED y buzzer al cumplirse el tiempo ON; si era el ultimo paso, habilita los interruptores. */
        if ((now - state_timer_ms) >= cfg->led_on_ms) {
            game_io_set_all_leds(false);
            buzzer_off();
            show_idx++;
            if (show_idx >= players[current_player].seq_len) {
                input_idx = 0U;
                last_round_points = 0U;
                game_io_clear_switch_events();
                step_start_ms = now;
                enter_state(SIMON_STATE_WAIT_INPUT);
            } else {
                enter_state(SIMON_STATE_SHOW_OFF);
            }
        }
        break;

    case SIMON_STATE_SHOW_OFF:
        /* Espera la pausa entre destellos y enciende el siguiente LED junto con su tono. */
        if ((now - state_timer_ms) >= cfg->led_gap_ms) {
            enter_state(SIMON_STATE_SHOW_ON);
            game_io_set_led(players[current_player].seq[show_idx], true);
            buzzer_on(buzzer_get_led_freq(players[current_player].seq[show_idx]));
        }
        break;

    case SIMON_STATE_WAIT_INPUT:
        /* Verifica si el jugador agoto el tiempo limite asignado por la dificultad actual. */
        if ((now - step_start_ms) >= cfg->reply_timeout_ms) {
            game_io_set_all_leds(false);
            buzzer_sfx_wrong();
            turn_failed = true;
            last_round_ok = false;
            last_fail_timeout = true;
            last_expected_led = players[current_player].seq[input_idx];
            if (num_players == 1U) {
                players[current_player].alive = false;
            }
            enter_state(SIMON_STATE_ROUND_RESULT);
            uart_log_line("[SIMON] Tiempo agotado - Incorrecto");
            break;
        }

        /* Refresca periodicamente la barra visual de tiempo restante en la OLED. */
        if ((now - last_draw_ms) >= SIMON_OLED_REFRESH_MS) {
            needs_redraw = true;
        }

        /* Atiende el primer interruptor accionado y valida si coincide con el paso esperado. */
        if (game_io_consume_switch_event(&sw_idx)) {
            uint8_t expected = players[current_player].seq[input_idx];
            active_fb_led = sw_idx;
            fb_led_start_ms = now;
            game_io_set_all_leds(false);
            game_io_set_led(sw_idx, true);
            buzzer_on(buzzer_get_led_freq(sw_idx));

            if (sw_idx == expected) {
                uint32_t pts = 10U * (uint32_t)cfg->score_mult;
                players[current_player].score += pts;
                last_round_points += pts;
                input_idx++;
                step_start_ms = now;

                if (input_idx >= players[current_player].seq_len) {
                    uint32_t bonus = 50U * (uint32_t)cfg->score_mult;
                    players[current_player].score += bonus;
                    last_round_points += bonus;
                    last_round_ok = true;
                    last_fail_timeout = false;
                    enter_state(SIMON_STATE_INPUT_HOLD);
                } else {
                    enter_state(SIMON_STATE_INPUT_HOLD);
                }
            } else {
                turn_failed = true;
                last_round_ok = false;
                last_fail_timeout = false;
                last_expected_led = expected;
                last_pressed_led = sw_idx;
                if (num_players == 1U) {
                    players[current_player].alive = false;
                }
                enter_state(SIMON_STATE_INPUT_HOLD);
            }
        }
        break;

    case SIMON_STATE_INPUT_HOLD:
        /* Sostiene brevemente el LED y tono del boton pulsado, permitiendo tambien pulsaciones rapidas seguidas. */
        if (turn_failed) {
            if ((now - fb_led_start_ms) >= SIMON_BTN_TONE_MS) {
                game_io_set_all_leds(false);
                buzzer_sfx_wrong();
                enter_state(SIMON_STATE_ROUND_RESULT);
                uart_log_line("[SIMON] Interruptor equivocado - Incorrecto");
            }
        } else if (input_idx >= players[current_player].seq_len) {
            if ((now - fb_led_start_ms) >= SIMON_BTN_TONE_MS) {
                char msg[64];
                game_io_set_all_leds(false);
                buzzer_sfx_correct();
                enter_state(SIMON_STATE_ROUND_RESULT);
                (void)snprintf(msg, sizeof msg, "[SIMON] J%u ronda %u CORRECTA (+%lu pts)",
                               (unsigned int)(current_player + 1U),
                               (unsigned int)current_round,
                               (unsigned long)last_round_points);
                uart_log_line(msg);
            }
        } else {
            /* Paso intermedio correcto: procesa otra pulsacion inmediata o retorna a esperar al soltar. */
            if (game_io_consume_switch_event(&sw_idx)) {
                uint8_t expected = players[current_player].seq[input_idx];
                active_fb_led = sw_idx;
                fb_led_start_ms = now;
                game_io_set_all_leds(false);
                game_io_set_led(sw_idx, true);
                buzzer_on(buzzer_get_led_freq(sw_idx));

                if (sw_idx == expected) {
                    uint32_t pts = 10U * (uint32_t)cfg->score_mult;
                    players[current_player].score += pts;
                    last_round_points += pts;
                    input_idx++;
                    step_start_ms = now;
                    if (input_idx >= players[current_player].seq_len) {
                        uint32_t bonus = 50U * (uint32_t)cfg->score_mult;
                        players[current_player].score += bonus;
                        last_round_points += bonus;
                        last_round_ok = true;
                        last_fail_timeout = false;
                    }
                } else {
                    turn_failed = true;
                    last_round_ok = false;
                    last_fail_timeout = false;
                    last_expected_led = expected;
                    last_pressed_led = sw_idx;
                    if (num_players == 1U) {
                        players[current_player].alive = false;
                    }
                }
                needs_redraw = true;
            } else {
                bool min_done = ((now - fb_led_start_ms) >= SIMON_BTN_TONE_MS);
                bool max_done = ((now - fb_led_start_ms) >= 350U);
                bool released = !game_io_is_switch_active(active_fb_led);
                bool toggle_done = (game_io_get_sw_mode() == GAME_IO_MODE_TOGGLE) && min_done;

                if ((min_done && released) || max_done || toggle_done) {
                    game_io_set_all_leds(false);
                    buzzer_off();
                    step_start_ms = now;
                    enter_state(SIMON_STATE_WAIT_INPUT);
                } else if ((now - last_draw_ms) >= SIMON_OLED_REFRESH_MS) {
                    needs_redraw = true;
                }
            }
        }
        break;

    case SIMON_STATE_ROUND_RESULT:
        /* Muestra el veredicto de la ronda y luego avanza al siguiente jugador o ronda. */
        if ((now - state_timer_ms) >= SIMON_FEEDBACK_MS) {
            if (!advance_to_next_turn()) {
                bool any_alive = false;
                for (uint8_t p = 0U; p < num_players; p++) {
                    if (players[p].score > best_score) {
                        best_score = players[p].score;
                    }
                    if (players[p].alive) {
                        any_alive = true;
                    }
                }
                if (any_alive) {
                    buzzer_sfx_win();
                } else {
                    buzzer_sfx_wrong();
                }
                enter_state(SIMON_STATE_GAME_OVER);
                uart_log_line("[SIMON] Fin de la partida");
            }
        }
        break;

    case SIMON_STATE_GAME_OVER:
        /* Permanece mostrando la tabla final de puntajes hasta que el usuario oprima SW. */
        break;

    default:
        enter_state(SIMON_STATE_SELECT_PLAYERS);
        break;
    }

    if (needs_redraw) {
        draw_screen();
        needs_redraw = false;
        last_draw_ms = now;
    }

    return SIMON_RUNNING;
}

/* Formatea los puntajes actuales y el record historico para impresion por UART. */
void simon_get_score_summary(char *buf, uint32_t size)
{
    if ((buf == NULL) || (size == 0U)) {
        return;
    }

    (void)snprintf(buf, size,
                   "simon (%s): P1=%lu P2=%lu P3=%lu | best=%lu",
                   diff_table[selected_diff].name,
                   (unsigned long)players[0].score,
                   (unsigned long)players[1].score,
                   (unsigned long)players[2].score,
                   (unsigned long)best_score);
}

/* Inicializa la semilla del generador aleatorio usando el reloj del sistema y ruido del ADC. */
static void rng_seed(void)
{
    uint16_t rx = 0U;
    uint16_t ry = 0U;
    uint32_t s;

    joystick_get_raw(&rx, &ry);
    s = HAL_GetTick() ^ ((uint32_t)rx << 16U) ^ ((uint32_t)ry << 4U) ^ 0xA55A3C3CU;
    if (s == 0U) {
        s = 0xCAFEBABEU;
    }
    rng_state = s;
}

/* Genera un indice aleatorio de LED/interruptor en el rango 0..3 mediante xorshift32. */
static uint8_t rng_next_led(void)
{
    uint32_t x = rng_state;

    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    rng_state = x;
    return (uint8_t)(x & 0x03U);
}

/* Reinicia puntajes, genera la secuencia inicial de cada jugador y arranca la ronda 1. */
static void start_match(void)
{
    const simon_diff_cfg_t *cfg = &diff_table[selected_diff];
    char msg[64];

    rng_seed();
    memset(players, 0, sizeof(players));

    for (uint8_t p = 0U; p < num_players; p++) {
        players[p].alive = true;
        players[p].score = 0U;
        players[p].seq_len = cfg->start_len;
        for (uint8_t i = 0U; i < cfg->start_len; i++) {
            players[p].seq[i] = rng_next_led();
        }
    }

    current_player = 0U;
    current_round = 1U;
    prepare_player_turn();

    (void)snprintf(msg, sizeof msg, "[SIMON] Inicio: %u jugadores, modo %s",
                   (unsigned int)num_players, cfg->name);
    uart_log_line(msg);
}

/* Prepara el turno del jugador vigente limpiando eventos previos y mostrando el aviso de preparacion. */
static void prepare_player_turn(void)
{
    char msg[64];

    turn_failed = false;
    last_round_points = 0U;
    game_io_set_all_leds(false);
    buzzer_off();
    game_io_clear_switch_events();
    enter_state(SIMON_STATE_PLAYER_PREP);

    (void)snprintf(msg, sizeof msg, "[SIMON] Jugador %u preparate (Ronda %u/%u)",
                   (unsigned int)(current_player + 1U),
                   (unsigned int)current_round,
                   (unsigned int)diff_table[selected_diff].max_rounds);
    uart_log_line(msg);
}

/* Avanza al siguiente jugador pendiente de la ronda o incrementa la ronda anadiendo un paso nuevo. */
static bool advance_to_next_turn(void)
{
    const simon_diff_cfg_t *cfg = &diff_table[selected_diff];

    /* Busca otro jugador activo en la ronda actual. */
    for (uint8_t p = (uint8_t)(current_player + 1U); p < num_players; p++) {
        if (players[p].alive) {
            current_player = p;
            prepare_player_turn();
            return true;
        }
    }

    /* Finaliza la partida si ya se completo el maximo de rondas de la dificultad elegida. */
    if (current_round >= cfg->max_rounds) {
        return false;
    }

    /* Pasa a la siguiente ronda y agrega un nuevo LED aleatorio a cada jugador participante. */
    current_round++;
    for (uint8_t p = 0U; p < num_players; p++) {
        if (players[p].alive) {
            if (players[p].seq_len < SIMON_MAX_SEQ) {
                players[p].seq[players[p].seq_len] = rng_next_led();
                players[p].seq_len++;
            }
        }
    }

    for (uint8_t p = 0U; p < num_players; p++) {
        if (players[p].alive) {
            current_player = p;
            prepare_player_turn();
            return true;
        }
    }

    return false;
}

/* Cambia el estado de la maquina, reinicia el temporizador de estado y solicita redibujar OLED. */
static void enter_state(simon_state_t next_state)
{
    state = next_state;
    state_timer_ms = HAL_GetTick();
    needs_redraw = true;
}

/* Despacha el renderizado de la pantalla OLED acorde al estado actual del juego. */
static void draw_screen(void)
{
    oled_clear();

    switch (state) {
    case SIMON_STATE_SELECT_PLAYERS:
        draw_select_players();
        break;
    case SIMON_STATE_SELECT_DIFF:
        draw_select_diff();
        break;
    case SIMON_STATE_PLAYER_PREP:
        draw_player_prep();
        break;
    case SIMON_STATE_SHOW_ON:
    case SIMON_STATE_SHOW_OFF:
        draw_show_seq();
        break;
    case SIMON_STATE_WAIT_INPUT:
    case SIMON_STATE_INPUT_HOLD:
        draw_wait_input();
        break;
    case SIMON_STATE_ROUND_RESULT:
        draw_round_result();
        break;
    case SIMON_STATE_GAME_OVER:
        draw_game_over();
        break;
    default:
        break;
    }

    (void)oled_update();
}

/* Dibuja la pantalla de seleccion de cantidad de jugadores (cuadros del 1 al 3). */
static void draw_select_players(void)
{
    oled_draw_str_centered(2, "SIMON DICE", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);
    oled_draw_str_centered(17, "Cuantos jugadores?", 1U, true);

    for (uint8_t n = 1U; n <= SIMON_MAX_PLAYERS; n++) {
        char num_str[2];
        int16_t bx = (int16_t)(16 + ((n - 1U) * 36));
        bool selected = (n == num_players);

        num_str[0] = (char)('0' + n);
        num_str[1] = '\0';

        if (selected) {
            oled_fill_rect(bx, 30, 24, 20, true);
            oled_draw_str((int16_t)(bx + 7), 33, num_str, 2U, false);
        } else {
            oled_draw_rect(bx, 30, 24, 20, true);
            oled_draw_str((int16_t)(bx + 7), 33, num_str, 2U, true);
        }
    }

    oled_draw_str_centered(55, "Joy:Cambiar  SW:OK", 1U, true);
}

/* Dibuja la lista de niveles de dificultad y una pista de sus parametros en la parte inferior. */
static void draw_select_diff(void)
{
    char line[32];

    oled_draw_str_centered(2, "DIFICULTAD", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    for (uint8_t i = 0U; i < DIFF_COUNT; i++) {
        int16_t y = (int16_t)(16 + (i * 12));
        bool sel = (i == (uint8_t)selected_diff);

        if (sel) {
            oled_fill_rect(12, y - 1, 104, 10, true);
            (void)snprintf(line, sizeof line, "> %s", diff_table[i].name);
            oled_draw_str(18, y, line, 1U, false);
        } else {
            (void)snprintf(line, sizeof line, "  %s", diff_table[i].name);
            oled_draw_str(18, y, line, 1U, true);
        }
    }

    oled_draw_hline(0, 52, OLED_WIDTH, true);
    oled_draw_str_centered(55, diff_table[selected_diff].hint, 1U, true);
}

/* Dibuja el mensaje "Jugador X preparate!" junto con la ronda y el puntaje acumulado. */
static void draw_player_prep(void)
{
    char line[32];

    (void)snprintf(line, sizeof line, "Jugador %u", (unsigned int)(current_player + 1U));
    oled_draw_str_centered(6, line, 2U, true);
    oled_draw_str_centered(28, "preparate!", 2U, true);

    oled_draw_hline(0, 48, OLED_WIDTH, true);
    (void)snprintf(line, sizeof line, "Ronda %u/%u  Pts:%lu",
                   (unsigned int)current_round,
                   (unsigned int)diff_table[selected_diff].max_rounds,
                   (unsigned long)players[current_player].score);
    oled_draw_str_centered(53, line, 1U, true);
}

/* Dibuja la pantalla de observacion mientras el sistema reproduce la secuencia de LEDs y tonos. */
static void draw_show_seq(void)
{
    char line[32];
    uint8_t step_disp = (show_idx < players[current_player].seq_len)
                        ? (uint8_t)(show_idx + 1U)
                        : players[current_player].seq_len;

    (void)snprintf(line, sizeof line, "J%u  Ronda %u/%u",
                   (unsigned int)(current_player + 1U),
                   (unsigned int)current_round,
                   (unsigned int)diff_table[selected_diff].max_rounds);
    oled_draw_str_centered(4, line, 1U, true);
    oled_draw_hline(0, 14, OLED_WIDTH, true);

    oled_draw_str_centered(22, "Observa LEDs", 1U, true);
    (void)snprintf(line, sizeof line, "Paso %u / %u",
                   (unsigned int)step_disp,
                   (unsigned int)players[current_player].seq_len);
    oled_draw_str_centered(38, line, 1U, true);
}

/* Dibuja el turno de respuesta del jugador con progreso de pasos y barra regresiva de tiempo. */
static void draw_wait_input(void)
{
    char line[32];
    uint32_t elapsed = HAL_GetTick() - step_start_ms;
    uint32_t limit = diff_table[selected_diff].reply_timeout_ms;
    uint32_t rem_ms = (elapsed >= limit) ? 0U : (limit - elapsed);
    int16_t bar_w;

    (void)snprintf(line, sizeof line, "J%u   Pts:%lu",
                   (unsigned int)(current_player + 1U),
                   (unsigned long)players[current_player].score);
    oled_draw_str(4, 2, line, 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    oled_draw_str_centered(18, "Tu turno! Repite", 1U, true);
    (void)snprintf(line, sizeof line, "Paso %u / %u",
                   (unsigned int)input_idx,
                   (unsigned int)players[current_player].seq_len);
    oled_draw_str_centered(30, line, 1U, true);

    (void)snprintf(line, sizeof line, "Tiempo: %lu.%lus",
                   (unsigned long)(rem_ms / 1000U),
                   (unsigned long)((rem_ms % 1000U) / 100U));
    oled_draw_str_centered(43, line, 1U, true);

    /* Dibuja la barra horizontal proporcional al tiempo restante para oprimir el interruptor. */
    oled_draw_rect(14, 54, 100, 8, true);
    bar_w = (int16_t)((rem_ms * 96U) / limit);
    if (bar_w > 0) {
        oled_fill_rect(16, 56, bar_w, 4, true);
    }
}

/* Dibuja en OLED si la replica fue correcta o incorrecta (por error de boton o tiempo agotado). */
static void draw_round_result(void)
{
    char line[32];

    (void)snprintf(line, sizeof line, "Jugador %u", (unsigned int)(current_player + 1U));
    oled_draw_str_centered(2, line, 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    if (last_round_ok) {
        oled_draw_str_centered(20, "CORRECTO!", 2U, true);
        (void)snprintf(line, sizeof line, "+%lu pts  Tot:%lu",
                       (unsigned long)last_round_points,
                       (unsigned long)players[current_player].score);
        oled_draw_str_centered(46, line, 1U, true);
    } else {
        oled_draw_str_centered(18, "INCORRECTO", 2U, true);
        if (last_fail_timeout) {
            oled_draw_str_centered(40, "Tiempo agotado!", 1U, true);
        } else {
            (void)snprintf(line, sizeof line, "Era L%u, diste L%u",
                           (unsigned int)(last_expected_led + 1U),
                           (unsigned int)(last_pressed_led + 1U));
            oled_draw_str_centered(40, line, 1U, true);
        }
        (void)snprintf(line, sizeof line, "Total: %lu pts",
                       (unsigned long)players[current_player].score);
        oled_draw_str_centered(53, line, 1U, true);
    }
}

/* Calcula el ganador o empate y muestra el marcador final de todos los jugadores participantes. */
static void draw_game_over(void)
{
    char line[32];
    uint32_t top_score = 0U;
    uint8_t winner = 0U;
    bool tie = false;

    for (uint8_t p = 0U; p < num_players; p++) {
        if (players[p].score > top_score) {
            top_score = players[p].score;
            winner = p;
            tie = false;
        } else if ((players[p].score == top_score) && (p != winner)) {
            tie = true;
        }
    }

    oled_draw_str_centered(2, "FIN DEL JUEGO", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    if (num_players == 1U) {
        (void)snprintf(line, sizeof line, "Pts: %lu", (unsigned long)players[0].score);
        oled_draw_str_centered(18, line, 2U, true);
    } else {
        if (tie) {
            oled_draw_str_centered(15, "Empate!", 1U, true);
        } else {
            (void)snprintf(line, sizeof line, "Ganador: Jugador %u", (unsigned int)(winner + 1U));
            oled_draw_str_centered(15, line, 1U, true);
        }

        for (uint8_t p = 0U; p < num_players; p++) {
            (void)snprintf(line, sizeof line, "J%u: %lu pts",
                           (unsigned int)(p + 1U),
                           (unsigned long)players[p].score);
            oled_draw_str(18, (int16_t)(27 + (p * 9)), line, 1U, true);
        }
    }

    oled_draw_str_centered(55, "SW: Volver al menu", 1U, true);
}
