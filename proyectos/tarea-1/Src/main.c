/* 
 * TAREA #2 - TIMERS: SIMPLE, CAPTURA, PWM, ENCODERS
 * Taller V (2.0) - 2do Semestre 2026
 * Estudiante: Jonatan Rodas Pastrana (jodaropi@unal.edu.co)
 * Profesor: Nerio Andres Montoya Giraldo, PhD.
 *
 * 

El sistema está compuesto por un LED de estado (Blinky) conectado al pin PH1, que 
conmuta a una frecuencia de 2 Hz mediante interrupciones del temporizador TIM2; 
un LED RGB controlado mediante cuatro salidas PWM de 1 kHz, distribuidas de la siguiente manera: 
el canal rojo utiliza PB10, el verde utiliza PB6 y el azul
utiliza PC9, mientras que la cuarta señal PWM se genera en PB0 
para implementar un DAC simple, cuya salida se conecta a un filtro 
pasabajas RC de segundo orden compuesto por dos resistencias y dos condensadores,
seguido de un amplificador operacional configurado como buffer seguidor de tensión, 
permitiendo obtener un voltaje analógico entre 0 V y 3.3 V; adicionalmente, 
el sistema incorpora un encoder rotativo, cuyo pulsador SW1 está conectado a PA1 mediante EXTI1 
con resistencia Pull-Up y un sistema de debounce por hardware implementado con TIM10, mientras 
que las señales CLK y DT están conectadas a PA4 y PA0, respectivamente, permitiendo detectar el 
sentido de giro horario (CW) y antihorario (CCW), así como un canal de captura de señales externas 
conectado a PC6 (TIM3_CH1, AF2), configurado en modo Input Capture de 16 bits para medir el periodo 
y calcular la frecuencia de una señal de entrada. En cuanto al funcionamiento de los temporizadores, 
TIM2 proporciona una base de tiempo de 1 ms para controlar el parpadeo del LED de estado y también 
participa en la generación de la señal PWM del canal rojo; TIM3 y TIM4 se encargan de generar las 
demás señales PWM, incluyendo los canales RGB y la salida destinada al DAC, manteniendo una frecuencia 
de conmutación de 1 kHz; TIM3 (CH1) funciona como temporizador de captura de entrada, 
registrando los instantes de llegada de los flancos de una señal externa para determinar su periodo 
y frecuencia; EXTI4 gestiona las interrupciones del encoder rotativo, implementando un divisor suave 
para evitar saltos o incrementos involuntarios durante la lectura de la cuadratura; y TIM10 genera 
una interrupción cada 50 ms para realizar el debounce no bloqueante del pulsador SW1. Finalmente, 
mediante el pulsador SW1 se seleccionan cinco modos de operación: COLOR_ROJO, que permite controlar 
individualmente la intensidad del canal rojo; COLOR_VERDE, que permite controlar el canal verde; 
COLOR_AZUL, que permite controlar el canal azul; COLOR_ALL, que permite controlar simultáneamente los 
tres canales del LED RGB; y OTHER, que permite utilizar el encoder para controlar el voltaje de salida 
del DAC, ajustándolo dentro del intervalo de 0.0 V a 3.3 V.
*/

#include <stdint.h>
#include "stm32f411xe.h"
#include "stm32f4xx.h"

/*
  DEFINICIONES Y CONSTANTES
 */
#define PWM_ARR_VALUE     1000
#define PWM_STEP            20

/* Modos de operacion usando maquinas de estado*/
typedef enum
{
    COLOR_ROJO = 0,
    COLOR_VERDE,
    COLOR_AZUL,
    COLOR_ALL,
    OTHER
} system_mode_t;

/*funciones basicas */
void init_gpio(void);
void init_exti(void);
void init_pwm_timers(void);
void init_tim3_input_capture(void);
void init_tim10_debounce(void);
void actualizar_salidas(void);

/* Banderas y variables globales volatiles para comunicacion ISR -> main */
volatile uint8_t  flag_timer_tick     = 0;
volatile uint8_t  flag_debounce_done  = 0;
volatile uint8_t  flag_encoder_pulse  = 0;
volatile uint8_t  flag_encoder_sw     = 0;
volatile int8_t   encoder_delta       = 0;
volatile uint8_t  flag_ic_ready       = 0;
volatile uint32_t ic_raw_val          = 0;
volatile uint32_t ic_signal_freq      = 0;

/* Valores de Duty Cycle para cada canal (0 a 1000) */
uint16_t duty_rojo  = 600;
uint16_t duty_verde = 600;
uint16_t duty_azul  = 600;
uint16_t duty_dac   = 500;

system_mode_t current_mode = COLOR_ROJO;

/*
 main
*/

int main(void)
{
    /* 1. Inicializacion de hardware */
    init_gpio();
    init_exti();
    init_pwm_timers();
    init_tim3_input_capture();
    init_tim10_debounce();

    /* 2. Cargar estado inicial*/
    actualizar_salidas();

    while (1)
    {
        /*LED de estado Blinky a 2 Hz (conmuta cada 250 ms) */
        if (flag_timer_tick)
        {
            flag_timer_tick = 0;
            static uint16_t ticks_blinky = 0;
            ticks_blinky++;
            if (ticks_blinky >= 250)
            {
                ticks_blinky = 0;
                GPIOH->ODR ^= GPIO_ODR_OD1;
            }
        }

        /*Fin de debounce del boton SW1*/
        if (flag_debounce_done)
        {
            flag_debounce_done = 0;
            if (!(GPIOA->IDR & GPIO_IDR_ID1))
            {
                flag_encoder_sw = 1;
            }
            EXTI->PR = EXTI_PR_PR1;
            EXTI->IMR |= EXTI_IMR_MR1;
        }

        /*Cambio de modo al pulsar SW1 */
        if (flag_encoder_sw)
        {
            flag_encoder_sw = 0;
            switch (current_mode)
            {
                case COLOR_ROJO:  current_mode = COLOR_VERDE; break;
                case COLOR_VERDE: current_mode = COLOR_AZUL;  break;
                case COLOR_AZUL:  current_mode = COLOR_ALL;   break;
                case COLOR_ALL:   current_mode = OTHER;       break;
                case OTHER:       current_mode = COLOR_ROJO;  break;
                default:          current_mode = COLOR_ROJO;  break;
            }
            actualizar_salidas();
        }

        /* Procesamiento suave de transiciones del Encoder */
        if (flag_encoder_pulse)
        {
            flag_encoder_pulse = 0;
            static uint8_t pulse_count = 0;
            pulse_count++;
            if (pulse_count >= 2)
            {
                pulse_count = 0;
                if (GPIOA->IDR & GPIO_IDR_ID0)
                {
                    encoder_delta++;
                }
                else
                {
                    encoder_delta--;
                }
            }
        }

        /* Variacion gradual de Duty Cycle */
        if (encoder_delta != 0)
        {
            int16_t cambio = encoder_delta * PWM_STEP;
            encoder_delta = 0;

            switch (current_mode)
            {
                case COLOR_ROJO:
                    if (cambio > 0 && (duty_rojo + cambio <= PWM_ARR_VALUE)) duty_rojo += cambio;
                    else if (cambio < 0 && (duty_rojo >= -cambio)) duty_rojo += cambio;
                    break;

                case COLOR_VERDE:
                    if (cambio > 0 && (duty_verde + cambio <= PWM_ARR_VALUE)) duty_verde += cambio;
                    else if (cambio < 0 && (duty_verde >= -cambio)) duty_verde += cambio;
                    break;

                case COLOR_AZUL:
                    if (cambio > 0 && (duty_azul + cambio <= PWM_ARR_VALUE)) duty_azul += cambio;
                    else if (cambio < 0 && (duty_azul >= -cambio)) duty_azul += cambio;
                    break;

                case COLOR_ALL:
                    if (cambio > 0)
                    {
                        if (duty_rojo  + cambio <= PWM_ARR_VALUE) duty_rojo  += cambio;
                        if (duty_verde + cambio <= PWM_ARR_VALUE) duty_verde += cambio;
                        if (duty_azul  + cambio <= PWM_ARR_VALUE) duty_azul  += cambio;
                    }
                    else if (cambio < 0)
                    {
                        if (duty_rojo  >= -cambio) duty_rojo  += cambio;
                        if (duty_verde >= -cambio) duty_verde += cambio;
                        if (duty_azul  >= -cambio) duty_azul  += cambio;
                    }
                    break;

                case OTHER:
                    if (cambio > 0 && (duty_dac + cambio <= PWM_ARR_VALUE)) duty_dac += cambio;
                    else if (cambio < 0 && (duty_dac >= -cambio)) duty_dac += cambio;
                    break;
            }
            actualizar_salidas();
        }

        /*Calculo de frecuencia (Input Capture) */
        if (flag_ic_ready)
        {
            flag_ic_ready = 0;
            static uint32_t last_capture = 0;
            if (ic_raw_val > last_capture)
            {
                uint32_t diff = ic_raw_val - last_capture;
                if (diff > 0) ic_signal_freq = 1000000 / diff;
            }
            else if (ic_raw_val < last_capture)
            {
                uint32_t diff = (PWM_ARR_VALUE - last_capture) + ic_raw_val;
                if (diff > 0) ic_signal_freq = 1000000 / diff;
            }
            last_capture = ic_raw_val;
        }
    }
    return 0;
}

/*
* ACTUALIZACION DE SALIDAS PWM SEGUN EL MODO
*/
void actualizar_salidas(void)
{
    switch (current_mode)
    {
        case COLOR_ROJO:
            TIM2->CCR3 = duty_rojo;
            TIM4->CCR1 = 0;
            TIM3->CCR4 = 0;
            TIM3->CCR3 = 0;
            break;

        case COLOR_VERDE:
            TIM2->CCR3 = 0;
            TIM4->CCR1 = duty_verde;
            TIM3->CCR4 = 0;
            TIM3->CCR3 = 0;
            break;

        case COLOR_AZUL:
            TIM2->CCR3 = 0;
            TIM4->CCR1 = 0;
            TIM3->CCR4 = duty_azul;
            TIM3->CCR3 = 0;
            break;

        case COLOR_ALL:
            TIM2->CCR3 = duty_rojo;
            TIM4->CCR1 = duty_verde;
            TIM3->CCR4 = duty_azul;
            TIM3->CCR3 = 0;
            break;

        case OTHER:
            TIM2->CCR3 = 0;
            TIM4->CCR1 = 0;
            TIM3->CCR4 = 0;
            TIM3->CCR3 = duty_dac;
            break;
    }
}

/* 
CONFIGURACION DE HARDWARE Y PERIFERICOS
*/
void init_gpio(void)
{
    RCC->AHB1ENR |= (RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN |
                     RCC_AHB1ENR_GPIOCEN | RCC_AHB1ENR_GPIOHEN);

    /* PH1: Salida push-pull para Blinky */
    GPIOH->MODER &= ~(0b11 << GPIO_MODER_MODE1_Pos);
    GPIOH->MODER |=  (0b1 << GPIO_MODER_MODE1_Pos);

    /* Encoder: PA1 (SW1), PA4 (CLK), PA0 (DT) como entradas con Pull-Up */
    GPIOA->MODER &= ~((0b11 << GPIO_MODER_MODE0_Pos) |
                      (0b11 << GPIO_MODER_MODE1_Pos) |
                      (0b11 << GPIO_MODER_MODE4_Pos));
    GPIOA->PUPDR &= ~((0b11 << GPIO_PUPDR_PUPD0_Pos) |
                      (0b11 << GPIO_PUPDR_PUPD1_Pos) |
                      (0b11 << GPIO_PUPDR_PUPD4_Pos));
    GPIOA->PUPDR |=  ((0b1 << GPIO_PUPDR_PUPD0_Pos) |
                      (0b1 << GPIO_PUPDR_PUPD1_Pos) |
                      (0b1 << GPIO_PUPDR_PUPD4_Pos));

    /* PC6: TIM3_CH1 (AF2) y PC9: TIM3_CH4 (AF2) */
    GPIOC->MODER &= ~((0b11 << GPIO_MODER_MODE6_Pos) |
                      (0b11 << GPIO_MODER_MODE9_Pos));
    GPIOC->MODER |=  ((0b10 << GPIO_MODER_MODE6_Pos) |
                      (0b10 << GPIO_MODER_MODE9_Pos));
    GPIOC->OTYPER &= ~((1 << 6) | (1 << 9));
    GPIOC->OSPEEDR |= ((0b10 << (6 * 2)) | (0b10 << (9 * 2)));
    GPIOC->AFR[0] &= ~(0b1111 << (6 * 4));
    GPIOC->AFR[0] |=  (0b10 << (6 * 4));
    GPIOC->AFR[1] &= ~(0b1111 << ((9 - 8) * 4));
    GPIOC->AFR[1] |=  (0b10 << ((9 - 8) * 4));

    /* PB0 (TIM3_CH3, AF2), PB6 (TIM4_CH1, AF2), PB10 (TIM2_CH3, AF1) */
    GPIOB->MODER &= ~((0b11 << GPIO_MODER_MODE0_Pos) |
                      (0b11 << GPIO_MODER_MODE6_Pos) |
                      (0b11 << GPIO_MODER_MODE10_Pos));
    GPIOB->MODER |=  ((0b10 << GPIO_MODER_MODE0_Pos) |
                      (0b10 << GPIO_MODER_MODE6_Pos) |
                      (0b10 << GPIO_MODER_MODE10_Pos));
    GPIOB->OTYPER &= ~((1 << 0) | (1 << 6) | (1 << 10));
    GPIOB->OSPEEDR |= ((0b10 << (0 * 2)) | (0b10 << (6 * 2)) | (0b10 << (10 * 2)));

    GPIOB->AFR[0] &= ~((0b1111 << (0 * 4)) | (0b1111 << (6 * 4)));
    GPIOB->AFR[0] |=  ((0b10 << (0 * 4)) | (0b10 << (6 * 4)));

    GPIOB->AFR[1] &= ~(0b1111 << ((10 - 8) * 4));
    GPIOB->AFR[1] |=  (0b1 << ((10 - 8) * 4));
}

void init_exti(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    SYSCFG->EXTICR[0] &= ~(0b1111 << 4);
    SYSCFG->EXTICR[1] &= ~(0b1111 << 0);

    EXTI->FTSR |= (EXTI_FTSR_TR1 | EXTI_FTSR_TR4);
    EXTI->RTSR &= ~(EXTI_RTSR_TR1 | EXTI_RTSR_TR4);
    EXTI->IMR  |= (EXTI_IMR_MR1 | EXTI_IMR_MR4);

    NVIC_EnableIRQ(EXTI1_IRQn);
    NVIC_EnableIRQ(EXTI4_IRQn);
}

void init_pwm_timers(void)
{
    RCC->APB1ENR |= (RCC_APB1ENR_TIM2EN | RCC_APB1ENR_TIM3EN | RCC_APB1ENR_TIM4EN);

    /* TIM2: PB10 (CH3) y base de tiempo 1 ms */
    TIM2->PSC = (16 - 1);
    TIM2->ARR = (PWM_ARR_VALUE - 1);
    TIM2->CCMR2 &= ~(TIM_CCMR2_OC3M | TIM_CCMR2_CC3S);
    TIM2->CCMR2 |=  (0b110 << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;
    TIM2->CCER  |= TIM_CCER_CC3E;
    TIM2->CCR3   = duty_rojo;
    TIM2->DIER  |= TIM_DIER_UIE;
    NVIC_EnableIRQ(TIM2_IRQn);
    TIM2->CR1   |= TIM_CR1_ARPE | TIM_CR1_CEN;

    /* TIM3: PB0 (CH3) y PC9 (CH4) */
    TIM3->PSC = (16 - 1);
    TIM3->ARR = (PWM_ARR_VALUE - 1);
    TIM3->CCMR2 &= ~(TIM_CCMR2_OC3M | TIM_CCMR2_OC4M | TIM_CCMR2_CC3S | TIM_CCMR2_CC4S);
    TIM3->CCMR2 |=  (0b110 << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE |
                    (0b110 << TIM_CCMR2_OC4M_Pos) | TIM_CCMR2_OC4PE;
    TIM3->CCER  |= (TIM_CCER_CC3E | TIM_CCER_CC4E);
    TIM3->CCR3   = 0;
    TIM3->CCR4   = 0;
    TIM3->CR1   |= TIM_CR1_ARPE | TIM_CR1_CEN;

    /* TIM4: PB6 (CH1) */
    TIM4->PSC = (16 - 1);
    TIM4->ARR = (PWM_ARR_VALUE - 1);
    TIM4->CCMR1 &= ~(TIM_CCMR1_OC1M | TIM_CCMR1_CC1S);
    TIM4->CCMR1 |=  (0b110 << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE;
    TIM4->CCER  |= TIM_CCER_CC1E;
    TIM4->CCR1   = 0;
    TIM4->CR1   |= TIM_CR1_ARPE | TIM_CR1_CEN;
}

void init_tim3_input_capture(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;
    /* TIM3 Canal 1 en modo captura mapeado a TI1 (Pin PC6) */
    TIM3->CCMR1 &= ~(TIM_CCMR1_CC1S);
    TIM3->CCMR1 |=  (0b01 << TIM_CCMR1_CC1S_Pos);
    TIM3->CCER &= ~(TIM_CCER_CC1P | TIM_CCER_CC1NP);
    TIM3->CCER |=  TIM_CCER_CC1E;
    TIM3->DIER |= TIM_DIER_CC1IE;
    NVIC_EnableIRQ(TIM3_IRQn);
    TIM3->CR1 |= TIM_CR1_CEN;
}

void init_tim10_debounce(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_TIM10EN;
    TIM10->PSC = (16000 - 1);
    TIM10->ARR = (50 - 1);
    TIM10->CNT = 0;
    TIM10->DIER |= TIM_DIER_UIE;
    NVIC_EnableIRQ(TIM1_UP_TIM10_IRQn);
    TIM10->CR1 &= ~TIM_CR1_CEN;
}

/*
 RUTINAS DE SERVICIO DE INTERRUPCION (ISR)
*/

/*ISR Timer_A (TIM2)*/
void TIM2_IRQHandler(void)
{
    TIM2->SR &= ~TIM_SR_UIF;
    flag_timer_tick = 1;
}

/* ISR Timer_E (TIM10)*/
void TIM1_UP_TIM10_IRQHandler(void)
{
    TIM10->SR &= ~TIM_SR_UIF;
    TIM10->CR1 &= ~TIM_CR1_CEN;
    flag_debounce_done = 1;
}

/* ISR Timer_C (TIM3)*/
void TIM3_IRQHandler(void)
{
    TIM3->SR &= ~TIM_SR_CC1IF;
    ic_raw_val = TIM3->CCR1;
    flag_ic_ready = 1;
}

/* ISR EXTI1 (SW1)*/
void EXTI1_IRQHandler(void)
{
    EXTI->PR = EXTI_PR_PR1;
    EXTI->IMR &= ~EXTI_IMR_MR1;
    TIM10->CNT = 0;
    TIM10->CR1 |= TIM_CR1_CEN;
}

/* ISR EXTI4 (CLK Encoder)*/
void EXTI4_IRQHandler(void)
{
    EXTI->PR = EXTI_PR_PR4;
    flag_encoder_pulse = 1;
}
