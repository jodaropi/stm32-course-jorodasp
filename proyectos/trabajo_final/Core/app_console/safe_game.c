/*
 * Core/app_console/safe_game.c
 * Juego 5 ("Caja Fuerte"):
 *   1. Genera una combinacion secreta de 3 numeros entre 0 y 99.
 *   2. La OLED muestra el numero actual del dial y el progreso de digitos (1/3, 2/3, 3/3).
 *   3. Al girar el encoder (PB14/PB1): cada paso normal emite un "tic" corto y agudo;
 *      al pasar por el numero correcto emite un "CLAC" doble y grave para identificarlo.
 *   4. Al presionar SW del encoder (PB2):
 *        - Si coincide con el numero secreto, suena tono de exito y avanza al siguiente digito.
 *        - Si no coincide, suena tono de error y la combinacion se reinicia a 1/3.
 *   5. Al acertar los 3 numeros, muestra animacion de apertura de la caja y melodia de victoria.
 *   6. Oprimir SW del joystick (PC0) en cualquier momento regresa al menu principal.
 */
#include <stdio.h>
#include "stm32f4xx_hal.h"
#include "safe_game.h"
#include "encoder.h"
#include "oled_ssd1306.h"
#include "joystick_adc.h"
#include "buzzer.h"
#include "game_io.h"
#include "uart_log.h"

/* Constantes de rango del dial, cantidad de digitos y duracion de animaciones. */
#define SAFE_NUM_DIGITS        3U
#define SAFE_DIAL_MOD        100
#define SAFE_FEEDBACK_MS    1000U
#define SAFE_ANIM_TICK_MS    110U
#define SAFE_ANIM_FRAMES      12U

/* Estados internos de la maquina de estados de la caja fuerte. */
typedef enum {
    SAFE_STATE_CRACKING = 0,
    SAFE_STATE_STEP_OK,
    SAFE_STATE_STEP_FAIL,
    SAFE_STATE_OPEN_ANIM,
    SAFE_STATE_OPENED
} safe_state_t;

/* Variables de combinacion secreta, posicion del dial, progreso y temporizadores. */
static safe_state_t state = SAFE_STATE_CRACKING;
static int16_t combo[SAFE_NUM_DIGITS];
static int16_t dial_num = 0;
static uint8_t step_idx = 0U;
static uint8_t anim_frame = 0U;
static uint32_t state_timer_ms = 0U;
static uint32_t anim_last_ms = 0U;
static uint32_t rng_state = 0x71F5A293U;
static bool needs_redraw = true;

/* Prototipos privados de generacion aleatoria, efectos sonoros y renderizado OLED. */
static void rng_seed(void);
static uint32_t rng_next(void);
static void generate_combo(void);
static void play_tic_sfx(void);
static void play_clac_sfx(void);
static void play_confirm_ok_sfx(void);
static void play_confirm_fail_sfx(void);
static void play_victory_melody(void);
static void draw_cracking(void);
static void draw_step_feedback(bool ok);
static void draw_open_animation(uint8_t frame);
static void draw_opened(void);

/* Inicia una nueva caja fuerte con combinacion aleatoria de 3 numeros desde 1/3. */
void safe_game_start(void)
{
    char msg[64];

    game_io_set_all_leds(false);
    buzzer_off();
    encoder_clear();
    joystick_clear_button_events();
    rng_seed();

    generate_combo();
    dial_num = 0;
    step_idx = 0U;
    anim_frame = 0U;
    state = SAFE_STATE_CRACKING;
    state_timer_ms = HAL_GetTick();
    needs_redraw = true;

    (void)snprintf(msg, sizeof msg, "[CAJA] Nueva combinacion lista (%02d-%02d-%02d)",
                   (int)combo[0], (int)combo[1], (int)combo[2]);
    uart_log_line(msg);
}

/* Apaga LEDs y buzzer si el jugador abandona la caja fuerte hacia el menu. */
void safe_game_abort(void)
{
    game_io_set_all_leds(false);
    buzzer_off();
}

/* Ejecuta un ciclo no bloqueante de lectura del encoder, sonidos y animacion en OLED. */
safe_status_t safe_game_task(void)
{
    uint32_t now = HAL_GetTick();
    int32_t steps;

    /* Oprimir el boton SW del joystick (PC0) regresa al menu principal. */
    if (joystick_consume_button_event()) {
        safe_game_abort();
        buzzer_sfx_back();
        return SAFE_EXIT_TO_MENU;
    }

    switch (state) {
    case SAFE_STATE_CRACKING:
        /* Aplica todos los pasos girados en la perilla del encoder desde el ultimo ciclo. */
        steps = encoder_consume_steps();
        if (steps != 0) {
            int32_t next = ((int32_t)dial_num + steps) % SAFE_DIAL_MOD;
            if (next < 0L) {
                next += SAFE_DIAL_MOD;
            }
            dial_num = (int16_t)next;
            needs_redraw = true;

            /* Emite un "CLAC" grave/doble al pasar por el numero secreto; si no, un "tic" corto. */
            if (dial_num == combo[step_idx]) {
                play_clac_sfx();
            } else {
                play_tic_sfx();
            }
        }

        /* Verifica si el jugador presiono SW del encoder (PB2) para confirmar el numero actual. */
        if (encoder_consume_button_event()) {
            if (dial_num == combo[step_idx]) {
                step_idx++;
                if (step_idx >= SAFE_NUM_DIGITS) {
                    /* Acierto del tercer numero: abre la caja con animacion y melodia de victoria. */
                    game_io_set_all_leds(true);
                    play_victory_melody();
                    anim_frame = 0U;
                    anim_last_ms = now;
                    state = SAFE_STATE_OPEN_ANIM;
                    needs_redraw = true;
                    uart_log_line("[CAJA] Caja fuerte ABIERTA!");
                } else {
                    game_io_set_led((uint8_t)(step_idx - 1U), true);
                    play_confirm_ok_sfx();
                    state_timer_ms = now;
                    state = SAFE_STATE_STEP_OK;
                    needs_redraw = true;
                }
            } else {
                /* Numero incorrecto: sonido feo de error y reinicio de toda la combinacion. */
                game_io_set_all_leds(false);
                play_confirm_fail_sfx();
                step_idx = 0U;
                state_timer_ms = now;
                state = SAFE_STATE_STEP_FAIL;
                needs_redraw = true;
                uart_log_line("[CAJA] Numero incorrecto - Combinacion reiniciada");
            }
        }

        if (needs_redraw && (state == SAFE_STATE_CRACKING)) {
            draw_cracking();
            needs_redraw = false;
        }
        break;

    case SAFE_STATE_STEP_OK:
        /* Muestra confirmacion breve del digito acertado y pasa al siguiente paso. */
        if (needs_redraw) {
            draw_step_feedback(true);
            needs_redraw = false;
        }
        if ((now - state_timer_ms) >= SAFE_FEEDBACK_MS) {
            encoder_clear();
            state = SAFE_STATE_CRACKING;
            needs_redraw = true;
        }
        break;

    case SAFE_STATE_STEP_FAIL:
        /* Muestra aviso de error y reinicia el dial al primer digito (1/3). */
        if (needs_redraw) {
            draw_step_feedback(false);
            needs_redraw = false;
        }
        if ((now - state_timer_ms) >= SAFE_FEEDBACK_MS) {
            encoder_clear();
            dial_num = 0;
            step_idx = 0U;
            state = SAFE_STATE_CRACKING;
            needs_redraw = true;
        }
        break;

    case SAFE_STATE_OPEN_ANIM:
        /* Avanza cuadro a cuadro la animacion de giro de perilla y apertura de puerta. */
        if (needs_redraw) {
            draw_open_animation(anim_frame);
            needs_redraw = false;
        }
        if ((now - anim_last_ms) >= SAFE_ANIM_TICK_MS) {
            anim_last_ms = now;
            anim_frame++;
            if (anim_frame >= SAFE_ANIM_FRAMES) {
                state = SAFE_STATE_OPENED;
                needs_redraw = true;
                encoder_clear();
            } else {
                needs_redraw = true;
            }
        }
        break;

    case SAFE_STATE_OPENED:
        /* Muestra la caja abierta; presionar PB2 genera una nueva caja para seguir jugando. */
        if (needs_redraw) {
            draw_opened();
            needs_redraw = false;
        }
        if (encoder_consume_button_event()) {
            buzzer_sfx_select();
            safe_game_start();
        }
        break;

    default:
        state = SAFE_STATE_CRACKING;
        needs_redraw = true;
        break;
    }

    return SAFE_RUNNING;
}

/* Inicializa la semilla pseudoaleatoria combinando SysTick y ruido analogico del ADC. */
static void rng_seed(void)
{
    uint16_t rx = 0U;
    uint16_t ry = 0U;
    uint32_t s;

    joystick_get_raw(&rx, &ry);
    s = HAL_GetTick() ^ ((uint32_t)rx << 15U) ^ ((uint32_t)ry << 7U) ^ 0x9B4E12C5U;
    if (s == 0U) {
        s = 0x517CC1B7U;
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

/* Genera 3 numeros secretos (0..99) evitando que coincidan con 0 inicial o con el paso previo. */
static void generate_combo(void)
{
    for (uint8_t i = 0U; i < SAFE_NUM_DIGITS; i++) {
        int16_t candidate;
        do {
            candidate = (int16_t)(rng_next() % (uint32_t)SAFE_DIAL_MOD);
        } while (((i == 0U) && (candidate == 0)) ||
                 ((i > 0U) && (candidate == combo[i - 1U])));
        combo[i] = candidate;
    }
}

/* Emite un "tic" corto y agudo en cada giro normal del encoder. */
static void play_tic_sfx(void)
{
    buzzer_play_tone(1250U, 18U);
}

/* Emite un "CLAC" doble, mas grave y prolongado al pasar exactamente sobre el numero secreto. */
static void play_clac_sfx(void)
{
    static const buzzer_note_t notes[3] = {
        {240U, 55U},
        {0U,   28U},
        {175U, 85U}
    };

    buzzer_play_melody(notes, 3U);
}

/* Emite un tono doble ascendente al confirmar correctamente un digito de la combinacion. */
static void play_confirm_ok_sfx(void)
{
    static const buzzer_note_t notes[2] = {
        {659U, 75U},
        {988U, 130U}
    };

    buzzer_play_melody(notes, 2U);
}

/* Emite un tono grave disonante cuando se confirma un numero equivocado. */
static void play_confirm_fail_sfx(void)
{
    static const buzzer_note_t notes[3] = {
        {190U, 110U},
        {140U, 120U},
        {110U, 230U}
    };

    buzzer_play_melody(notes, 3U);
}

/* Reproduce la melodia festiva de apertura cuando se completan los 3 numeros secretos. */
static void play_victory_melody(void)
{
    static const buzzer_note_t notes[6] = {
        {523U, 85U},
        {659U, 85U},
        {784U, 85U},
        {1046U, 130U},
        {784U, 75U},
        {1318U, 260U}
    };

    buzzer_play_melody(notes, 6U);
}

/* Dibuja el numero actual del dial en grande, el progreso (1/3..3/3) y los digitos desbloqueados. */
static void draw_cracking(void)
{
    char line[32];

    oled_clear();
    (void)snprintf(line, sizeof line, "CAJA FUERTE   %u/%u",
                   (unsigned int)(step_idx + 1U),
                   (unsigned int)SAFE_NUM_DIGITS);
    oled_draw_str(4, 2, line, 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    /* Numero grande del dial sin pista visual para obligar a guiarse por el sonido. */
    (void)snprintf(line, sizeof line, "%02d", (int)dial_num);
    oled_draw_str_centered(19, line, 3U, true);

    /* Casillas de combinacion mostrando los numeros ya descubiertos. */
    for (uint8_t i = 0U; i < SAFE_NUM_DIGITS; i++) {
        int16_t bx = (int16_t)(16 + (i * 36));
        oled_draw_rect(bx, 43, 24, 11, true);
        if (i < step_idx) {
            (void)snprintf(line, sizeof line, "%02d", (int)combo[i]);
            oled_draw_str((int16_t)(bx + 6), 45, line, 1U, true);
        } else {
            oled_draw_str((int16_t)(bx + 6), 45, "--", 1U, true);
        }
    }

    oled_draw_str_centered(56, "Enc:Girar  PB2:OK", 1U, true);
    (void)oled_update();
}

/* Dibuja el resultado temporal de confirmacion (numero acertado o reinicio por error). */
static void draw_step_feedback(bool ok)
{
    char line[32];

    oled_clear();
    oled_draw_str_centered(2, "CAJA FUERTE", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    if (ok) {
        oled_draw_str_centered(20, "CORRECTO!", 2U, true);
        (void)snprintf(line, sizeof line, "Digito %u/%u listo",
                       (unsigned int)step_idx, (unsigned int)SAFE_NUM_DIGITS);
        oled_draw_str_centered(45, line, 1U, true);
    } else {
        oled_draw_str_centered(18, "FALLASTE!", 2U, true);
        oled_draw_str_centered(42, "Se reinicia a 1/3", 1U, true);
    }

    (void)oled_update();
}

/* Dibuja un cuadro de la animacion de apertura de la puerta de la caja fuerte en la OLED. */
static void draw_open_animation(uint8_t frame)
{
    int16_t box_x = 34;
    int16_t box_y = 14;
    int16_t box_w = 60;
    int16_t box_h = 44;
    int16_t door_w;

    oled_clear();
    oled_draw_str_centered(2, "DESBLOQUEADA!", 1U, true);
    oled_draw_hline(0, 11, OLED_WIDTH, true);

    /* Cuerpo exterior de la caja fuerte. */
    oled_draw_rect(box_x, box_y, box_w, box_h, true);
    oled_draw_rect((int16_t)(box_x + 3), (int16_t)(box_y + 3),
                   (int16_t)(box_w - 6), (int16_t)(box_h - 6), true);

    if (frame < 4U) {
        /* Fase 1: la manija gira y los pasadores se retraen. */
        int16_t cx = (int16_t)(box_x + (box_w / 2));
        int16_t cy = (int16_t)(box_y + (box_h / 2));

        oled_draw_rect((int16_t)(cx - 9), (int16_t)(cy - 9), 18, 18, true);
        if ((frame % 2U) == 0U) {
            oled_draw_hline((int16_t)(cx - 6), cy, 13, true);
            oled_draw_vline(cx, (int16_t)(cy - 6), 13, true);
        } else {
            oled_draw_pixel((int16_t)(cx - 5), (int16_t)(cy - 5), true);
            oled_draw_pixel((int16_t)(cx + 5), (int16_t)(cy + 5), true);
            oled_draw_pixel((int16_t)(cx - 5), (int16_t)(cy + 5), true);
            oled_draw_pixel((int16_t)(cx + 5), (int16_t)(cy - 5), true);
            oled_fill_circle(cx, cy, 3, true);
        }
    } else {
        /* Fase 2: la puerta se abre progresivamente revelando el simbolo OK interior. */
        int16_t open_step = (int16_t)(frame - 3U);
        door_w = (int16_t)(52 - (open_step * 6));
        if (door_w < 6) {
            door_w = 6;
        }

        oled_draw_str((int16_t)(box_x + 22), (int16_t)(box_y + 18), "OK!", 1U, true);
        oled_fill_rect((int16_t)(box_x + 4), (int16_t)(box_y + 4),
                       door_w, (int16_t)(box_h - 8), false);
        oled_draw_rect((int16_t)(box_x + 4), (int16_t)(box_y + 4),
                       door_w, (int16_t)(box_h - 8), true);
        if (door_w >= 14) {
            oled_fill_circle((int16_t)(box_x + 4 + door_w - 5),
                             (int16_t)(box_y + (box_h / 2)), 2, true);
        }
    }

    (void)oled_update();
}

/* Dibuja la pantalla final de caja abierta mostrando la combinacion completa acertada. */
static void draw_opened(void)
{
    char line[32];

    oled_clear();
    oled_draw_str_centered(2, "CAJA ABIERTA!", 1U, true);
    oled_draw_hline(0, 12, OLED_WIDTH, true);

    /* Dibuja el interior abierto y los tres digitos acertados. */
    oled_draw_rect(12, 16, 104, 28, true);
    oled_draw_str_centered(20, "GANASTE!", 1U, true);
    (void)snprintf(line, sizeof line, "Clave: %02d-%02d-%02d",
                   (int)combo[0], (int)combo[1], (int)combo[2]);
    oled_draw_str_centered(32, line, 1U, true);

    oled_draw_str_centered(54, "PB2:Otra  SW:Menu", 1U, true);
    (void)oled_update();
}
