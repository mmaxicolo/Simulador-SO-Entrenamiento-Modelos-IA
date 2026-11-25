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

    buffer_deserializar_crear_job(buffer, &jid, &nombre_archivo);

    if (nombre_archivo == NULL) {
        log_error(arg->logger, "## PLACA_CREAR_JOB con nombre de archivo inválido");
        responder_codigo(arg->fd_cliente, PLACA_ERROR);
        return;
    }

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

    if (mensaje != NULL) {
        log_info(arg->logger, "## Mensaje recibido: %s", mensaje);
        free(mensaje);
    } else {
        log_error(arg->logger, "## Mensaje recibido con formato inválido");
    }
}

static void atender_alloc(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, tamanio;
    buffer_deserializar_alloc(buffer, &jid, &tamanio);

    usleep(arg->retardo_memoria * 1000);

    int dir_logica = memoria_datos_alloc(jid, (int)tamanio);

    bool ok = dir_logica >= 0;

    responder_uint32(arg->fd_cliente, ok ? PLACA_OK : PLACA_ERROR, (uint32_t) dir_logica);
}

static void atender_free(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, dir_logica;
    buffer_deserializar_free(buffer, &jid, &dir_logica);

    usleep(arg->retardo_memoria * 1000);

    int tamanio_liberado = memoria_datos_free(jid, (int)dir_logica);

    if (tamanio_liberado >= 0) {
        responder_uint32(arg->fd_cliente, PLACA_OK, (uint32_t) tamanio_liberado);
    } else {
        responder_codigo(arg->fd_cliente, PLACA_ERROR);
    }
}

static void atender_solicitar_marco(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, nro_pagina;
    buffer_deserializar_pagina(buffer, &jid, &nro_pagina);

    usleep(arg->retardo_memoria * 1000);

    int marco = memoria_datos_obtener_marco(jid, nro_pagina);

    if (marco == -1)
        responder_codigo(arg->fd_cliente, PAGE_FAULT);
    else
        responder_uint32(arg->fd_cliente, MARCO, (uint32_t) marco);
}

static void atender_cargar_pagina(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, nro_pagina;
    buffer_deserializar_pagina(buffer, &jid, &nro_pagina);

    usleep(arg->retardo_memoria * 1000);

    bool ok = memoria_datos_cargar_pagina(jid, nro_pagina);

    responder_codigo(arg->fd_cliente, ok ? PLACA_OK : PLACA_ERROR);
}

static void atender_deslockear_pagina(t_buffer* buffer, t_procesar_conexion_args* arg, op_code codigo){
    uint32_t jid;
      
    buffer_deserializar_deslockear(buffer, &jid);

    usleep(arg->retardo_memoria * 1000);

    memoria_datos_deslockear_paginas(jid);

    // El Planificador espera respuesta (pedir_a_placa), mientras que el Core envía DESLOCKEAR_PAGINAS sin esperar respuesta
    if (arg->modulo_conectado == HANDSHAKE_PLANIFICADOR || codigo == PLACA_DESLOCKEAR) {
        responder_codigo(arg->fd_cliente, PLACA_OK);
    }
}

static void atender_leer_memoria(t_buffer* buffer, t_procesar_conexion_args* arg){
  uint32_t jid, dir_fisica, tamanio;

    buffer_deserializar_leer_bytes(buffer, &jid, &dir_fisica, &tamanio);

    usleep(arg->retardo_memoria * 1000);


    void* datos = malloc(tamanio);
    memoria_datos_leer(jid, dir_fisica, tamanio, datos);

    responder_bytes(arg->fd_cliente, datos, tamanio);

    free(datos);

}

static void atender_escribir_memoria(t_buffer* buffer, t_procesar_conexion_args* arg){
        uint32_t jid, dir_fisica, tamanio;
        void* datos;

        buffer_deserializar_escribir_bytes(buffer,&jid,&dir_fisica,&tamanio,&datos);

        usleep(arg->retardo_memoria * 1000);
        
        memoria_datos_escribir(jid,dir_fisica,tamanio,datos);

        responder_codigo(arg->fd_cliente,PLACA_OK);

        free(datos);
}

static void atender_leer_memoria_core(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, dir_fisica;
    buffer_deserializar_dos_uint32(buffer, &jid, &dir_fisica);

    uint32_t valor = 0;
    usleep(arg->retardo_memoria * 1000);
    memoria_datos_leer(jid, dir_fisica, sizeof(uint32_t), &valor);

    responder_uint32(arg->fd_cliente, PLACA_OK, valor);
}

static void atender_escribir_memoria_core(t_buffer* buffer, t_procesar_conexion_args* arg){
    uint32_t jid, dir_fisica, valor;
    buffer_deserializar_tres_uint32(buffer, &jid, &dir_fisica, &valor);

    usleep(arg->retardo_memoria * 1000);
    memoria_datos_escribir(jid, dir_fisica, sizeof(uint32_t), &valor);

    responder_codigo(arg->fd_cliente, PLACA_OK);
}


static void atender_solicitar_tam_pagina(t_procesar_conexion_args* arg){
    uint32_t tam_pagina = (uint32_t) memoria_datos_get_tam_pagina();
    responder_uint32(arg->fd_cliente, SOLICITAR_TAM_PAGINA, tam_pagina);
}

void procesar_operacion(t_paquete* paquete, t_procesar_conexion_args* args){
    switch (paquete->codigo_operacion)  {
        case SOLICITAR_TAM_PAGINA:
            atender_solicitar_tam_pagina(args);
            break;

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
        
        case PLACA_ALLOC:
            atender_alloc(paquete->buffer, args);
            break;

        case PLACA_FREE:
            atender_free(paquete->buffer, args);
            break;

        case SOLICITA_MARCO:
            atender_solicitar_marco(paquete->buffer, args);
            break;

        case PLACA_CARGAR_PAGINA:
            atender_cargar_pagina(paquete->buffer, args);
            break;

        case PLACA_DESLOCKEAR:
        case DESLOCKEAR_PAGINAS:
            atender_deslockear_pagina(paquete->buffer, args, paquete->codigo_operacion);
            break;

        case LEER_MEMORIA:
            atender_leer_memoria_core(paquete->buffer, args);
            break;

        case ESCRIBIR_MEMORIA:
            atender_escribir_memoria_core(paquete->buffer, args);
            break;

        case PLACA_LEER_BYTES:
            atender_leer_memoria(paquete->buffer, args);
            break;

        case PLACA_ESCRIBIR_BYTES:
            atender_escribir_memoria(paquete->buffer, args);
            break;

        default: 
            log_debug(args->logger, "## [DEBUG-PLACA] op_code no manejado: %d", paquete->codigo_operacion);
            break;       
        }  
}
