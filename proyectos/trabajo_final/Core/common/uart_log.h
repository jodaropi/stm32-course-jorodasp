/*
 * Core/common/uart_log.h
 * Interfaz ligera para enviar mensajes de telemetria no bloqueantes por UART2 DMA.
 */
#ifndef _UART_LOG_H_
#define _UART_LOG_H_

/* Encola una linea ASCII (anadiendo \r\n) en el buffer de salida UART2. */
void uart_log_line(const char *msg);

#endif /* _UART_LOG_H_ */
