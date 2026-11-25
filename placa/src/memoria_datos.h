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
    int ultimo_uso;      // marca de tiempo LRU: cuanto mas grande, mas recientemente usado
    bool bit_uso;        // Para CLOCK-M (U): se pone en true al cargar, leer o escribir en el marco
    bool bit_modificado; // Para CLOCK-M (M): empieza en false al cargar, se pone en true al ESCRIBIR en el marco
} t_marco;

// Una entrada de la tabla de paginas = una pagina del Job.
typedef struct {
    bool asignada;          // true si pertenece a un ALLOC vigente (false si se libero con FREE)
    bool presente;          // Bit de Presencia (P): true si esta cargada en un marco de RAM
    int marco;              // si presente == true, en que marco fisico esta (sino, -1)
    int tamanio_alloc;      // en la 1ra pagina de un ALLOC guarda el tamaño en bytes pedido (para el log de FREE)
    int cant_paginas_alloc; // en la 1ra pagina de un ALLOC guarda cuantas paginas abarca ese ALLOC
    int slot_offload;       // indica el slot del disco de esta pagina luego del ALLOC
} t_pagina;

// Tabla de paginas de un Job: array indexado por nro de pagina.
typedef struct {
    t_pagina* paginas;  // array de 'cantidad' entradas
    int cantidad;       // cantidad de paginas del Job
} t_tabla_job;

// Reserva la memoria de datos y el array de marcos a partir del config.
void memoria_datos_init(t_log* logger, int tam_memoria, int tam_pagina, char* algoritmo);

// Libera la memoria de datos y el array de marcos.
void memoria_datos_destroy(void);

// Devuelve el tamaño de página configurado (para que el Core lo consulte).
int memoria_datos_get_tam_pagina(void);

// // // operaciones memoria // // //

int memoria_datos_alloc(uint32_t jid, int tamanio);

int memoria_datos_free(uint32_t jid, int direccion_logica);

void memoria_datos_finalizar_job(uint32_t jid);

void memoria_datos_leer(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, void* destino);

void memoria_datos_escribir(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, void* origen);

int memoria_datos_obtener_marco(uint32_t jid, int nro_pagina);

void memoria_datos_deslockear_paginas(uint32_t jid);

bool memoria_datos_cargar_pagina(uint32_t jid, uint32_t nro_pagina);

// Comandos de consola local
void memoria_datos_cmd_info(void);
void memoria_datos_cmd_tls(void);

#endif
