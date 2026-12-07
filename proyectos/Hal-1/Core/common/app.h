/* funciones que  se ejecutaran en cada etapa*/
#ifndef APP_H
#define APP_H

/*la funcion de abajo se llama una unica vez, cuando ya tanto el reloj y el llamado heartbeat funcionen correctamente*/
void app_init(void);   

/*la funcion de abajo se usa en el bucle while, haciendo que se ejecute indefinidamente dentro del main*/
void app_loop(void);   

#endif