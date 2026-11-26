#include "controlador.h"
#include "filesystem.h"

#include <utils/protocol.h>
#include <commons/log.h>

#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

static void enviar_respuesta_checkpoint(int fd_cliente, const void* datos, uint32_t leidos) {
    t_paquete* resp = crear_paquete(STORAGE_OK);
    agregar_uint32_a_paquete(resp, leidos);
    if (leidos > 0 && datos != NULL) {
        agregar_a_paquete(resp, (void*)datos, leidos);
    }
    enviar_paquete(fd_cliente, resp);
    destruir_paquete(resp);
}

static void atender_guardar_checkpoint(t_buffer* buffer, t_procesar_conexion_args* arg){
    char* nombre = NULL;
    uint32_t tamanio = 0; 
    void* datos = NULL;

    buffer_deserializar_guardar_checkpoint(buffer, &nombre, &tamanio, &datos);

    log_info(arg->logger, "## Solicitud Guardar Checkpoint: %s", nombre);

    if (fs_guardar_checkpoint(nombre, datos, tamanio)) {
        log_info(arg->logger, "## Guardado Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
        responder_codigo(arg->fd_cliente, STORAGE_OK);
    } else {
        responder_codigo(arg->fd_cliente, STORAGE_ERROR);
    }
    
    free(nombre);
    free(datos);
}

static void atender_cargar_checkpoint(t_buffer* buffer, t_procesar_conexion_args* arg){
    char* nombre = buffer_leer_string(buffer);

    log_info(arg->logger, "## Solicitud Cargar Checkpoint: %s", nombre);

    void* datos = NULL;
    uint32_t leidos = 0;

    if (fs_leer_checkpoint(nombre, 0, &datos, &leidos)) {
        log_info(arg->logger, "## Carga Checkpoint: %s - Tamaño: %u completada", nombre, leidos);
        enviar_respuesta_checkpoint(arg->fd_cliente, datos, leidos);
        free(datos);
    } else {
        responder_codigo(arg->fd_cliente, STORAGE_ERROR);
    }

    free(nombre);
}

static void atender_eliminar_checkpoint(t_buffer* buffer, t_procesar_conexion_args* arg){
    char* nombre = buffer_leer_string(buffer);

    log_info(arg->logger, "## Solicitud Eliminacion Checkpoint: %s", nombre);

    uint32_t tamanio = 0;
    if (fs_eliminar_checkpoint(nombre, &tamanio)) {
        log_info(arg->logger, "## Eliminacion Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
        responder_codigo(arg->fd_cliente, STORAGE_OK);
    } else {
        responder_codigo(arg->fd_cliente, STORAGE_ERROR);
    }

    free(nombre);
}

static void atender_mensaje(t_buffer* buffer, t_procesar_conexion_args* arg){
    char* mensaje = buffer_leer_string(buffer);
    log_info(arg->logger, "## Mensaje recibido: %s", mensaje);
    free(mensaje);
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

void procesar_operacion(t_paquete* paquete, t_procesar_conexion_args* args){
    switch (paquete->codigo_operacion) {
        case STORAGE_GUARDAR_CHECKPOINT:
            atender_guardar_checkpoint(paquete->buffer, args);
            break; 
            
        case STORAGE_CARGAR_CHECKPOINT: 
            atender_cargar_checkpoint(paquete->buffer, args);
            break;

        case STORAGE_ELIMINAR_CHECKPOINT: 
            atender_eliminar_checkpoint(paquete->buffer, args);
            break;

        case MENSAJE:
            atender_mensaje(paquete->buffer, args);
            break;

        default: 
            log_debug(args->logger, "## [DEBUG-STORAGE] op_code no manejado: %d", paquete->codigo_operacion);
            break;       
    }  
}
