/*Aqui definimos  las diferentes funciones para que en otras partes del proyecto se puedan usar */

/*Esto de abajo se usa para evitar de que se procese varias veces*/
#ifndef SYSTEM_H
#define SYSTEM_H

/* configura el reloj del micro */
void SystemClock_Config(void);

/* gestiona errores criticos */
void Error_Handler(void);   

#endif