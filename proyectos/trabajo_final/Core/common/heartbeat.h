#ifndef HEARTBEAT_H
#define HEARTBEAT_H

/*incluimos bibliotecas estandar*/
#include <stdbool.h>
#include <stdint.h>

/* Definimos los tiempos minimo y maximo permitidos para el parpadeo (recordando que la U significia
que es sin signo) */
#define HEARTBEAT_MIN_MS    50U
#define HEARTBEAT_MAX_MS  5000U

/* Inicializa el LED y el temporizador con el tiempo indicado */
void heartbeat_init(uint32_t toggle_ms);

/* Permite cambiar el tiempo de parpadeo */
bool heartbeat_set_period(uint32_t toggle_ms);

/* Devuelve el tiempo de parpadeo actual */
uint32_t heartbeat_get_period(void);

#endif
