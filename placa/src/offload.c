#include "offload.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static FILE* archivo_offload = NULL;          // el archivo de Offload abierto
static bool* slots = NULL;            // slots[i] = true si el slot i esta ocupado
static int cant_slots = 0;
static int tamanio_pagina = 0;        // tamaño de cada slot (= TAM_PAGINA)
static int retardo = 0;               // ms a esperar en cada I/O
static pthread_mutex_t mutex_offload = PTHREAD_MUTEX_INITIALIZER;
static t_log* logger_off = NULL;

void offload_init(t_log* logger, char * path, int tam_offload, int tam_pagina, int retardo_offload){
    logger_off = logger;
    tamanio_pagina = tam_pagina;
    retardo = retardo_offload;
    cant_slots = tam_offload / tam_pagina;

    // crear archivo
    archivo_offload = fopen(path, "wb+");
    ftruncate(fileno(archivo_offload), tam_offload);
    slots = calloc(cant_slots, sizeof(bool));

    log_info(logger_off, "Offload inicializado: %d bytes, %d slots de %d bytes", tam_offload, cant_slots, tam_pagina);
}    

void offload_destroy(void){
    if (archivo_offload != NULL) fclose(archivo_offload);
    free(slots);
    archivo_offload = NULL;
    slots = NULL;
}

int offload_reservar_slot(void){
    pthread_mutex_lock(&mutex_offload);

    int pos = -1;
    for (int i = 0; i < cant_slots; i++){
        if (!slots[i]){
            slots[i] = true;
            pos = i * tamanio_pagina;   // byte donde arranca el slot i
            if (archivo_offload != NULL) {
                void* ceros = calloc(1, tamanio_pagina);
                fseek(archivo_offload, pos, SEEK_SET);
                fwrite(ceros, 1, tamanio_pagina, archivo_offload);
                fflush(archivo_offload);
                free(ceros);
            }
            break;
        }
    }

    pthread_mutex_unlock(&mutex_offload);
    return pos;
}

void offload_liberar_slot(int pos){
    pthread_mutex_lock(&mutex_offload);
    slots[pos / tamanio_pagina] = false;   // de byte a nro de slot
    pthread_mutex_unlock(&mutex_offload);
}

void offload_escribir_pagina(int pos, void* buffer){
   pthread_mutex_lock(&mutex_offload);
   usleep(retardo * 1000);
   fseek(archivo_offload, pos, SEEK_SET);
   fwrite(buffer, 1, tamanio_pagina, archivo_offload);
   fflush(archivo_offload);
   pthread_mutex_unlock(&mutex_offload);
}

void offload_leer_pagina(int pos, void* buffer){
    pthread_mutex_lock(&mutex_offload);

    usleep(retardo * 1000);
    fseek(archivo_offload, pos, SEEK_SET);
    fread(buffer, 1, tamanio_pagina, archivo_offload);

    pthread_mutex_unlock(&mutex_offload);
}

void offload_obtener_estadisticas(int* slots_ocupados, int* slots_totales) {
    pthread_mutex_lock(&mutex_offload);
    int ocupados = 0;
    for (int i = 0; i < cant_slots; i++) {
        if (slots[i]) ocupados++;
    }
    if (slots_ocupados != NULL) *slots_ocupados = ocupados;
    if (slots_totales != NULL) *slots_totales = cant_slots;
    pthread_mutex_unlock(&mutex_offload);
}
