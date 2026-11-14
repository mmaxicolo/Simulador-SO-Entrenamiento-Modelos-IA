#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <semaphore.h>
#include <readline/readline.h>
#include <commons/log.h>
#include <commons/string.h>
#include <commons/txt.h>
#include <commons/collections/queue.h>
#include "servicios.h"

// ---- Un Servicio: cola FIFO + mutex que la protege + semáforo de pendientes ----
typedef struct {
    t_tipo_servicio tipo;
    t_queue* cola;
    pthread_mutex_t mutex;
    sem_t pendientes;
} t_servicio;

static t_servicio servicios[3];   // indexado por t_tipo_servicio

const char* nombre_servicio(t_tipo_servicio tipo) {
    switch (tipo) {
        case SERVICIO_LOADER:  return "Loader";
        case SERVICIO_LABELER: return "Labeler";
        case SERVICIO_LOGGER:  return "Logger";
    }
    return "DESCONOCIDO";
}

static void destruir_peticion(t_peticion_servicio* peticion) {
    free(peticion->nombre_archivo);
    list_destroy_and_destroy_elements(peticion->direcciones, free);
    free(peticion);
}

// ---- Loader (LOAD_BATCH): archivo de PATH_DATOS -> memoria del Job ----
static bool atender_loader(t_peticion_servicio* pet) {
    if (path_datos == NULL) {
        log_error(logger, "## (%d) - Loader: PATH_DATOS no está configurado", pet->job->jid);
        return false;
    }

    char* path = string_from_format("%s/%s", path_datos, pet->nombre_archivo);
    FILE* archivo = fopen(path, "rb");
    if (archivo == NULL) {
        log_error(logger, "## (%d) - Loader: no se pudo abrir %s", pet->job->jid, path);
        free(path);
        return false;
    }

    void* datos = calloc(1, pet->tamanio);
    size_t leidos = fread(datos, 1, pet->tamanio, archivo);
    fclose(archivo);
    if (leidos < pet->tamanio) {
        log_warning(logger, "## (%d) - Loader: %s tiene %zu bytes, se pidieron %u",
                    pet->job->jid, path, leidos, pet->tamanio);
    }
    free(path);

    usleep((useconds_t) retardo_loader * 1000);

    bool ok = escribir_memoria_job(pet->job->jid, pet->direcciones, datos);
    free(datos);
    return ok;
}

// ---- Labeler (LABEL): teclado -> memoria del Job ----
static bool atender_labeler(t_peticion_servicio* pet) {
    log_info(logger, "## (%d) - Ingrese %u caracteres:", pet->job->jid, pet->tamanio);
    char* linea = readline("> ");

    void* datos = calloc(1, pet->tamanio);   // si escribe menos, el resto queda en 0
    if (linea != NULL) {
        size_t largo = strlen(linea);
        memcpy(datos, linea, largo < pet->tamanio ? largo : pet->tamanio);
        free(linea);
    }

    bool ok = escribir_memoria_job(pet->job->jid, pet->direcciones, datos);
    free(datos);
    return ok;
}

// ---- Logger (REPORT): memoria del Job -> PATH_REPORTES en hexadecimal ----
static bool atender_logger(t_peticion_servicio* pet) {
    unsigned char* datos = malloc(pet->tamanio);
    if (!leer_memoria_job(pet->job->jid, pet->direcciones, datos)) {
        free(datos);
        return false;
    }

    if (path_reportes == NULL) {
        log_error(logger, "## (%d) - Logger: PATH_REPORTES no está configurado", pet->job->jid);
        free(datos);
        return false;
    }

    char* hex = malloc(pet->tamanio * 2 + 1);
    for (uint32_t i = 0; i < pet->tamanio; i++) {
        sprintf(hex + i * 2, "%02X", datos[i]);
    }
    hex[pet->tamanio * 2] = '\0';
    free(datos);

    FILE* reportes = txt_open_for_append(path_reportes);
    if (reportes == NULL) {
        log_error(logger, "## (%d) - Logger: no se pudo abrir %s", pet->job->jid, path_reportes);
        free(hex);
        return false;
    }

    char* linea = string_from_format("## (%d) - %s\n", pet->job->jid, hex);
    txt_write_in_file(reportes, linea);
    txt_close_file(reportes);

    free(linea);
    free(hex);
    return true;
}

// Cierre común: deslockear -> log de fin -> BLOCKED a READY -> corto plazo.
static void terminar_peticion(t_peticion_servicio* pet, bool ok) {
    t_job* job = pet->job;
    const char* nombre = nombre_servicio(pet->tipo);

    if (!ok) {
        log_warning(logger, "## (%d) - %s terminó con error", job->jid, nombre);
    }
    deslockear_paginas_job(job->jid);
    log_info(logger, "## (%d) finalizó %s y pasa a READY", job->jid, nombre);
    desbloquear_job(job);
    destruir_peticion(pet);
    intentar_despachar();
}

// Hilo consumidor de un Servicio: atiende de a una petición, en orden FIFO.
static void* rutina_servicio(void* arg) {
    t_servicio* servicio = (t_servicio*) arg;

    while (1) {
        sem_wait(&servicio->pendientes);

        pthread_mutex_lock(&servicio->mutex);
        t_peticion_servicio* pet = queue_pop(servicio->cola);
        pthread_mutex_unlock(&servicio->mutex);

        log_info(logger, "## (%d) inicia %s", pet->job->jid, nombre_servicio(servicio->tipo));

        bool ok = false;
        switch (servicio->tipo) {
            case SERVICIO_LOADER:  ok = atender_loader(pet);  break;
            case SERVICIO_LABELER: ok = atender_labeler(pet); break;
            case SERVICIO_LOGGER:  ok = atender_logger(pet);  break;
        }
        terminar_peticion(pet, ok);
    }
    return NULL;
}

// Levanta un hilo por Servicio. Usa path_datos, retardo_loader y path_reportes,
// que el main ya leyó del config.
void iniciar_servicios(void) {
    for (int i = 0; i < 3; i++) {
        servicios[i].tipo = (t_tipo_servicio) i;
        servicios[i].cola = queue_create();
        pthread_mutex_init(&servicios[i].mutex, NULL);
        sem_init(&servicios[i].pendientes, 0, 0);

        pthread_t hilo;
        pthread_create(&hilo, NULL, rutina_servicio, &servicios[i]);
        pthread_detach(hilo);
    }
}

// Productor: lo llama el handler del Core con el Job ya en BLOCKED.
void encolar_en_servicio(t_peticion_servicio* peticion) {
    t_servicio* servicio = &servicios[peticion->tipo];

    pthread_mutex_lock(&servicio->mutex);
    queue_push(servicio->cola, peticion);
    pthread_mutex_unlock(&servicio->mutex);

    sem_post(&servicio->pendientes);
}