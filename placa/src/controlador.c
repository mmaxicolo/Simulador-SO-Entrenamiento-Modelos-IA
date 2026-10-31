#include "controlador.h"
#include "memoria_instrucciones.h"
#include "memoria_datos.h"

#include <utils/protocol.h>

#include <commons/log.h>

#include <stdlib.h>
#include <stdbool.h>
#include <stdint.h>
#include <unistd.h>

static void atender_crear_job(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid = 0;
    char* nombre_archivo = NULL;

    log_info(arg->logger, "## [DEBUG-PLACA] Entró a PLACA_CREAR_JOB, codigo=PLACA_CREAR_JOB");

    buffer_deserializar_crear_job(buffer, &jid, &nombre_archivo);

    log_info(arg->logger, "## [DEBUG-PLACA] JID=%u archivo=%s", jid, nombre_archivo);

    bool ok = crear_job(jid, nombre_archivo, arg->path_instrucciones);
    free(nombre_archivo);

    responder_codigo(arg->fd_cliente, ok ? PLACA_OK : PLACA_ERROR);
}

static void atender_obtener_instruccion(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid = 0;
    uint32_t pc = 0;

    buffer_deserializar_obtener_instruccion(buffer, &jid, &pc);

    usleep(arg->retardo_memoria * 1000);  // retardo de respuesta (ms -> microsegundos)

    char* linea = obtener_instruccion(jid, pc);

    if ( linea != NULL){
        responder_instruccion(arg->fd_cliente, linea);
        free(linea);
    }else{
        responder_codigo(arg->fd_cliente, PLACA_ERROR);
    }
}

static void atender_finalizar_job(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid = 0;

    buffer_deserializar_finalizar_job(buffer, &jid);

    finalizar_job(jid);
    memoria_datos_finalizar_job(jid);
    responder_codigo(arg->fd_cliente, PLACA_OK);
}

static void atender_mensaje(t_buffer* buffer, t_procesar_conexion_args* arg){
    char* mensaje = buffer_leer_string(buffer);
    log_info(arg->logger, "## Mensaje recibido: %s", mensaje);
    free(mensaje);
}

static void atender_alloc(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, tamanio;
    buffer_deserializar_alloc(buffer, &jid, &tamanio);

    usleep(arg->retardo_memoria * 1000);

    int dir_logica = memoria_datos_alloc(jid, (int)tamanio);

    bool ok = dir_logica >= 0;

    responder_uint32(arg->fd_cliente, ok ? PLACA_OK : PLACA_ERROR, (uint32_t) dir_logica);
}

static void atender_free(t_buffer* buffer, t_procesar_conexion_args* arg){}
static void atender_solicitar_marco(t_buffer* buffer, t_procesar_conexion_args* arg){}
static void atender_cargar_pagina(t_buffer* buffer, t_procesar_conexion_args* arg){}
static void atender_deslockear_pagina(t_buffer* buffer, t_procesar_conexion_args* arg){}
static void atender_leer_memoria(t_buffer* buffer, t_procesar_conexion_args* arg){}
static void atender_escribir_memoria(t_buffer* buffer, t_procesar_conexion_args* arg){}


void procesar_operacion(t_paquete* paquete, t_procesar_conexion_args* args){
    switch (paquete->codigo_operacion)  {
        case PLACA_CREAR_JOB:
            atender_crear_job(paquete->buffer, args);
            break; 
            
        case PLACA_OBTENER_INSTRUCCION: 
            atender_obtener_instruccion(paquete->buffer, args);
            break;

        case PLACA_FINALIZAR_JOB: 
            atender_finalizar_job(paquete->buffer, args);
            break;

        case MENSAJE:
            atender_mensaje(paquete->buffer, args);
            break;

        default: 
            log_info(args->logger, "## [DEBUG-PLACA] op_code no manejado: %d", paquete->codigo_operacion);
            break;       
        }  
}
