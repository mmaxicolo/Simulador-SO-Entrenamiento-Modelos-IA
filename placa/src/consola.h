#ifndef CONSOLA_H_
#define CONSOLA_H_

// Inicia el bucle de lectura de comandos por teclado (para ejecutar en un hilo separado)
void* consola_interactiva(void* arg);

// Handlers de cada comando (el esqueleto para que completes la lógica)
void consola_cmd_info(void);
void consola_cmd_tls(void);

#endif
