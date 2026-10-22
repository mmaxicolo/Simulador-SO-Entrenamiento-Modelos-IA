#ifndef MEMORIA_DATOS_H_
#define MEMORIA_DATOS_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/log.h>

// Metadata de un marco de la memoria de datos.
// El array de marcos es paralelo a la memoria: el indice = numero de marco.
typedef struct {
    bool ocupado;        // hay una pagina residente en este marco
    bool lockeado;       // no puede ser elegido como victima de reemplazo
    uint32_t jid;        // Job dueño de la pagina residente
    uint32_t nro_pagina; // numero de pagina del Job
} t_marco;

// Una entrada de la tabla de paginas = una pagina del Job.
typedef struct {
    bool presente;   // la pagina esta cargada en un marco
    int marco;       // si presente, en que marco (sino, -1)
} t_pagina;

// Tabla de paginas de un Job: array indexado por nro de pagina.
typedef struct {
    t_pagina* paginas;  // array de 'cantidad' entradas
    int cantidad;       // cantidad de paginas del Job
} t_tabla_job;

// Reserva la memoria de datos y el array de marcos a partir del config.
void memoria_datos_init(t_log* logger, int tam_memoria, int tam_pagina);

// Libera la memoria de datos y el array de marcos.
void memoria_datos_destroy(void);

int memoria_datos_alloc(uint32_t jid, int tamanio);
#endif
