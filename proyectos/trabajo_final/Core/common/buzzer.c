/*
 * Core/common/buzzer.c
 * Controlador PWM para buzzer conectado en PA1 (TIM5_CH2, AF2).
 * Usa base de tiempo de 1 MHz en TIM5 (32 bits) con ciclo util del 50 % para generar
 * frecuencias audibles y efectos sonoros no bloqueantes mediante buzzer_task().
 */
#include "stm32f4xx_hal.h"
#include "buzzer.h"
#include "system.h"

/* Constantes de configuracion del temporizador PWM y limites audibles soportados. */
#define BUZZER_TICK_HZ    1000000U  /* Contador TIM5 a 1 MHz (1 us por tick) */
#define BUZZER_MIN_HZ         100U
#define BUZZER_MAX_HZ        5000U
#define BUZZER_MAX_MELODY      12U

/* Manejador HAL de TIM5 y bandera que confirma la inicializacion del canal PWM. */
static TIM_HandleTypeDef htim5;
static bool buzzer_ready = false;

/* Estado del reproductor no bloqueante de tonos y melodias. */
static buzzer_note_t melody_buf[BUZZER_MAX_MELODY];
static uint8_t melody_len = 0U;
static uint8_t melody_idx = 0U;
static uint32_t note_start_ms = 0U;
static bool melody_active = false;

/* Notas musicales asociadas a cada uno de los 4 LEDs/interruptores de Simon Dice. */
static const uint16_t simon_led_freqs[4] = {
    330U,  /* LED 1 (PC6): E4 */
    440U,  /* LED 2 (PC8): A4 */
    554U,  /* LED 3 (PC9): C#5 */
    659U   /* LED 4 (PA6): E5 */
};

/* Prototipos privados para el calculo de reloj de TIM5 y ajuste del periodo PWM. */
static uint32_t buzzer_tim5_clock_hz(void);
static void buzzer_set_hw_tone(uint16_t freq_hz);

/* Inicializa PA1 en AF2 (TIM5_CH2) con ciclo util inicial del 0 % (silencio). */
void buzzer_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    TIM_OC_InitTypeDef oc = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_TIM5_CLK_ENABLE();

    /* Configura PA1 como salida alternativa AF2 conectada al canal 2 de TIM5. */
    gpio.Pin       = GPIO_PIN_1;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF2_TIM5;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Configura TIM5 con reloj base de 1 MHz para generar cualquier tono audible con precision. */
    htim5.Instance               = TIM5;
    htim5.Init.Prescaler         = (buzzer_tim5_clock_hz() / BUZZER_TICK_HZ) - 1U;
    htim5.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim5.Init.Period            = 999U;
    htim5.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim5.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;

    if (HAL_TIM_PWM_Init(&htim5) != HAL_OK) {
        Error_Handler();
    }

    /* Arranca el canal 2 en modo PWM1 con pulso en 0 para mantener el buzzer silenciado. */
    oc.OCMode     = TIM_OCMODE_PWM1;
    oc.Pulse      = 0U;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;

    if (HAL_TIM_PWM_ConfigChannel(&htim5, &oc, TIM_CHANNEL_2) != HAL_OK) {
        Error_Handler();
    }

    if (HAL_TIM_PWM_Start(&htim5, TIM_CHANNEL_2) != HAL_OK) {
        Error_Handler();
    }

    buzzer_ready = true;
}

/* Avanza las notas temporizadas de la melodia activa sin bloquear el bucle principal. */
void buzzer_task(void)
{
    uint32_t now;

    if (!buzzer_ready || !melody_active) {
        return;
    }

    now = HAL_GetTick();
    if ((now - note_start_ms) >= (uint32_t)melody_buf[melody_idx].duration_ms) {
        melody_idx++;
        if (melody_idx >= melody_len) {
            melody_active = false;
            buzzer_set_hw_tone(0U);
        } else {
            note_start_ms = now;
            buzzer_set_hw_tone(melody_buf[melody_idx].freq_hz);
        }
    }
}

/* Emite un tono continuo (cancela melodias previas) hasta que se invoque buzzer_off(). */
void buzzer_on(uint16_t freq_hz)
{
    melody_active = false;
    buzzer_set_hw_tone(freq_hz);
}

/* Detiene inmediatamente la salida sonora llevando el ciclo util a cero. */
void buzzer_off(void)
{
    melody_active = false;
    buzzer_set_hw_tone(0U);
}

/* Reproduce un unico tono de manera no bloqueante durante 'duration_ms' milisegundos. */
void buzzer_play_tone(uint16_t freq_hz, uint32_t duration_ms)
{
    buzzer_note_t single_note;

    if (duration_ms == 0U) {
        buzzer_off();
        return;
    }

    single_note.freq_hz = freq_hz;
    single_note.duration_ms = (duration_ms > 65000U) ? 65000U : (uint16_t)duration_ms;
    buzzer_play_melody(&single_note, 1U);
}

/* Copia una secuencia de notas al buffer interno e inicia la reproduccion de la primera nota. */
void buzzer_play_melody(const buzzer_note_t *notes, uint8_t count)
{
    uint8_t n;

    if ((notes == NULL) || (count == 0U) || !buzzer_ready) {
        return;
    }

    n = (count > BUZZER_MAX_MELODY) ? BUZZER_MAX_MELODY : count;
    for (uint8_t i = 0U; i < n; i++) {
        melody_buf[i] = notes[i];
    }

    melody_len = n;
    melody_idx = 0U;
    note_start_ms = HAL_GetTick();
    melody_active = true;
    buzzer_set_hw_tone(melody_buf[0].freq_hz);
}

/* Reproduce la melodia corta de bienvenida al encender la consola. */
void buzzer_sfx_startup(void)
{
    static const buzzer_note_t notes[3] = {
        {523U, 80U},
        {659U, 80U},
        {784U, 130U}
    };

    buzzer_play_melody(notes, 3U);
}

/* Reproduce un sonido corto y agudo al mover el joystick entre opciones de menu. */
void buzzer_sfx_nav(void)
{
    buzzer_play_tone(740U, 45U);
}

/* Reproduce un doble tono ascendente distinto al oprimir SW para confirmar una opcion. */
void buzzer_sfx_select(void)
{
    static const buzzer_note_t notes[2] = {
        {988U, 55U},
        {1318U, 110U}
    };

    buzzer_play_melody(notes, 2U);
}

/* Reproduce un tono descendente al cancelar una pantalla o volver al menu. */
void buzzer_sfx_back(void)
{
    static const buzzer_note_t notes[2] = {
        {523U, 55U},
        {392U, 95U}
    };

    buzzer_play_melody(notes, 2U);
}

/* Reproduce un arpegio alegre cuando el jugador completa correctamente una ronda o nivel. */
void buzzer_sfx_correct(void)
{
    static const buzzer_note_t notes[3] = {
        {523U, 70U},
        {659U, 70U},
        {784U, 140U}
    };

    buzzer_play_melody(notes, 3U);
}

/* Reproduce un tono grave descendente cuando ocurre un error o se agota el tiempo. */
void buzzer_sfx_wrong(void)
{
    static const buzzer_note_t notes[2] = {
        {220U, 140U},
        {147U, 260U}
    };

    buzzer_play_melody(notes, 2U);
}

/* Reproduce la fanfarria de victoria al finalizar exitosamente una partida. */
void buzzer_sfx_win(void)
{
    static const buzzer_note_t notes[4] = {
        {523U, 85U},
        {659U, 85U},
        {784U, 85U},
        {1046U, 220U}
    };

    buzzer_play_melody(notes, 4U);
}

/* Devuelve la frecuencia asignada a uno de los 4 LEDs o interruptores (indices 0..3). */
uint16_t buzzer_get_led_freq(uint8_t led_idx)
{
    if (led_idx >= 4U) {
        return 440U;
    }
    return simon_led_freqs[led_idx];
}

/* Reconfigura los registros ARR y CCR2 de TIM5_CH2 para emitir 'freq_hz' o silenciar con 0. */
static void buzzer_set_hw_tone(uint16_t freq_hz)
{
    uint32_t period_ticks;

    if (!buzzer_ready) {
        return;
    }

    if (freq_hz == 0U) {
        __HAL_TIM_SET_COMPARE(&htim5, TIM_CHANNEL_2, 0U);
        return;
    }

    if (freq_hz < BUZZER_MIN_HZ) {
        freq_hz = BUZZER_MIN_HZ;
    } else if (freq_hz > BUZZER_MAX_HZ) {
        freq_hz = BUZZER_MAX_HZ;
    }

    period_ticks = BUZZER_TICK_HZ / (uint32_t)freq_hz;
    __HAL_TIM_SET_AUTORELOAD(&htim5, period_ticks - 1U);
    __HAL_TIM_SET_COMPARE(&htim5, TIM_CHANNEL_2, period_ticks / 2U);
    if (__HAL_TIM_GET_COUNTER(&htim5) >= period_ticks) {
        __HAL_TIM_SET_COUNTER(&htim5, 0U);
    }
}

/* Calcula la frecuencia de reloj de TIM5 en APB1 (2 * PCLK1 si el prescaler APB1 es distinto de 1). */
static uint32_t buzzer_tim5_clock_hz(void)
{
    uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();

    if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
        return pclk1;
    }
    return 2U * pclk1;
}
