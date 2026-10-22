#include "memoria_datos.h"

#include <commons/collections/dictionary.h>
#include <commons/string.h>
#include <pthread.h>
#include <stdlib.h>

// // // // // // // // // // // //   VARIABLES PRIVADAS   // // // // // // // // // // // //

static void* memoria = NULL;          // espacio contiguo de datos (el "RAM")
static t_marco* marcos = NULL;        // metadata, un elemento por marco
static int cantidad_marcos = 0;
static int tamanio_pagina = 0;

static t_dictionary* tablas_por_job = NULL;  // clave: JID (string) -> t_tabla_job*

static pthread_mutex_t mutex_memoria = PTHREAD_MUTEX_INITIALIZER;
static t_log* logger_placa = NULL;

// // // // // // // // // // // //   HELPERS PRIVADOS   // // // // // // // // // // // //

// Devuelve la tabla del Job. Si no existe todavia, la crea vacia y la guarda.
// Asume que el mutex ya esta tomado por quien llama.
static t_tabla_job* obtener_o_crear_tabla(char* clave){
    t_tabla_job* tabla = dictionary_get(tablas_por_job, clave);
    if (tabla == NULL) {
        tabla = malloc(sizeof(t_tabla_job));
        tabla->paginas = NULL;   // todavia no tiene ninguna pagina
        tabla->cantidad = 0;
        dictionary_put(tablas_por_job, clave, tabla);
    }
    return tabla;
}



// // // // // // // // // // // //   INIT / DESTROY   // // // // // // // // // // // //

void memoria_datos_init(t_log* logger, int tam_memoria, int tam_pagina){
    logger_placa = logger;
    tamanio_pagina = tam_pagina;
    cantidad_marcos = tam_memoria / tam_pagina;

    memoria = malloc(tam_memoria);
    marcos = malloc(cantidad_marcos * sizeof(t_marco));
    tablas_por_job = dictionary_create();

    for (int i = 0; i < cantidad_marcos; i++) {
        marcos[i].ocupado = false;
        marcos[i].lockeado = false;
        marcos[i].jid = 0;
        marcos[i].nro_pagina = 0;
    }

    log_info(logger_placa, "Memoria de datos inicializada: %d bytes, %d marcos de %d bytes",
             tam_memoria, cantidad_marcos, tam_pagina);
}

static void tabla_job_destruir(t_tabla_job* tabla){
    free(tabla->paginas);
    free(tabla);
}

void memoria_datos_destroy(void){
    if (tablas_por_job != NULL)
        dictionary_destroy_and_destroy_elements(
            tablas_por_job, (void (*)(void*))tabla_job_destruir);
    free(memoria);
    free(marcos);
    memoria = NULL;
    marcos = NULL;
    tablas_por_job = NULL;
}

// // // // // // // // // // // //   OPERACIONES   // // // // // // // // // // // //

int memoria_datos_alloc(uint32_t jid, int tamanio){
    int cant_paginas = (tamanio + tamanio_pagina - 1) / tamanio_pagina; //  para el 

    char* clave = string_itoa(jid);

    pthread_mutex_lock(&mutex_memoria);

    t_tabla_job* tabla = obtener_o_crear_tabla(clave);


    int direccion_logica = tabla->cantidad * tamanio_pagina;

    int nueva_cantidad = tabla->cantidad + cant_paginas;
    tabla->paginas = realloc(tabla->paginas, nueva_cantidad * sizeof(t_pagina));


    for ( int i = tabla->cantidad; i < nueva_cantidad; i++){
             tabla->paginas[i].presente = false;
            tabla->paginas[i].marco = -1;
    }
    tabla->cantidad = nueva_cantidad;


    pthread_mutex_unlock(&mutex_memoria);

    free(clave);

    log_info(logger_placa, "## JID: %u - Asignación - Dirección Lógica: %d - Tamaño: %d",
             jid, direccion_logica, tamanio);

    return direccion_logica;
}
