#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "memoria_instrucciones.h"

typedef struct {
    int fd_cliente;
    t_log* logger;
    char* path_instrucciones;
} t_procesar_conexion_args;


static void responder(int socket, op_code codigo_operacion){
    t_paquete* respuesta = crear_paquete(codigo_operacion);
    enviar_paquete(socket, respuesta);
    destruir_paquete(respuesta);    
}

void * atender_cliente(void* arg){

    t_procesar_conexion_args* args = (t_procesar_conexion_args*) arg;
    int socket_cliente = args->fd_cliente;
    t_log* logger = args->logger;
    char* path_instrucciones = args->path_instrucciones;
    free(args);

    op_code modulo_conectado = recibir_handshake(socket_cliente);
    log_info(logger, "## Módulo: %s", nombre_modulo(modulo_conectado));
    
    while (1) {
        t_paquete* paquete = recibir_paquete(socket_cliente);
        if (paquete == NULL) break;
        switch (paquete->codigo_operacion)  {
       

        case PLACA_CREAR_JOB: {
            uint32_t jid = buffer_leer_uint32(paquete->buffer);
            char* nombre = buffer_leer_string(paquete->buffer);
            bool ok = crear_job(jid,nombre,path_instrucciones);
            free(nombre);
            responder(socket_cliente, ok ? PLACA_OK : PLACA_ERROR);
            break;
        }
            
        case PLACA_OBTENER_INSTRUCCION: {
            uint32_t jid = buffer_leer_uint32(paquete->buffer);
            uint32_t pc = buffer_leer_uint32(paquete->buffer);
            char* linea = obtener_instruccion(jid, pc);

            if ( linea != NULL){
                t_paquete* respuesta = crear_paquete(PLACA_OK);
                agregar_string_a_paquete(respuesta,linea);
                enviar_paquete(socket_cliente, respuesta);
                destruir_paquete(respuesta);
                free(linea);
            }else{
                responder(socket_cliente, PLACA_ERROR);
            }
            break;
        }
        case PLACA_FINALIZAR_JOB: {
                uint32_t jid = buffer_leer_uint32(paquete->buffer);
                finalizar_job(jid);
                responder(socket_cliente,PLACA_OK);
                break;
            
        }
        case MENSAJE: {
            char* mensaje = buffer_leer_string(paquete->buffer);
            log_info(logger, "## Mensaje recibido: %s", mensaje);
            free(mensaje);
            break;
        
        }   
        default:
            break;        
        }   
        destruir_paquete(paquete);
    }
    close(socket_cliente);
    return NULL;
}


int main(int argc, char* argv[]) {
    if ( argc < 2){
        fprintf(stderr,"Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }
    
    t_config* config = cargar_config(argv[1]);
    t_log* logger = iniciar_logger("placa.log", "PLACA", config);

    memoria_instrucciones_init(logger);
    char* puerto = config_get_string_value(config,"PUERTO_ESCUCHA");
    char* path_instrucciones = config_get_string_value(config,"PATH_INSTRUCCIONES");
    int socket_servidor = iniciar_servidor(puerto);

    log_info(logger, "## Servidor placa conectado exitosamente. ");

    while(1) {
        int socket_cliente = esperar_cliente(socket_servidor);

        if (socket_cliente < 0) {
        log_error(logger, "Error al aceptar cliente");
        continue;
        }

        t_procesar_conexion_args* args = malloc(sizeof(t_procesar_conexion_args));
        args->fd_cliente = socket_cliente;
        args->logger = logger;
        args->path_instrucciones = path_instrucciones;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, (void*) args);
        pthread_detach(hilo_cliente);
    }



    return 0;
}
