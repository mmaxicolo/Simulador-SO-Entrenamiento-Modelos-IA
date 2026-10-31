#include <stdlib.h>
#include <commons/log.h>
#include "servicios.h"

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

// TEMPORAL (stub): no hace el trabajo del Servicio, solo devuelve el Job a READY.
// Sirve para que el flujo EXEC -> BLOCKED -> READY se pueda probar ya.
// Se reemplaza por las colas e hilos de cada Servicio.
void encolar_en_servicio(t_peticion_servicio* peticion) {
    t_job* job = peticion->job;
    log_debug(logger, "## (%d) - [STUB] %s no implementado, pasa directo a READY",
              job->jid, nombre_servicio(peticion->tipo));

    deslockear_paginas_job(job->jid);
    desbloquear_job(job);
    destruir_peticion(peticion);
    intentar_despachar();
}

void iniciar_servicios(void) {
}