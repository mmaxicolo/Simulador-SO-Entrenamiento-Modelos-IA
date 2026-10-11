#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "memoria_instrucciones.h"

static int retardo_memoria = 0;   // ms que espera la Placa antes de responder

typedef struct {
    int fd_cliente;
    t_log* logger;
    char* path_instrucciones;
} t_procesar_conexion_args;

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

        op_code codigo = paquete->codigo_operacion;
        t_buffer* buffer = paquete->buffer;
        uint32_t jid = 0;
        uint32_t pc = 0;
        char* nombre_archivo = NULL;

        switch (codigo)  {
            case PLACA_CREAR_JOB: {
                log_info(logger, "## [DEBUG-PLACA] Entró a PLACA_CREAR_JOB, codigo=%d", codigo);
                buffer_deserializar_crear_job(buffer, &jid, &nombre_archivo);
                log_info(logger, "## [DEBUG-PLACA] JID=%u archivo=%s", jid, nombre_archivo);
                bool ok = crear_job(jid, nombre_archivo, path_instrucciones);
                free(nombre_archivo);
                responder_codigo(socket_cliente, ok ? PLACA_OK : PLACA_ERROR);
                break;
            }
                
            case PLACA_OBTENER_INSTRUCCION: {
                buffer_deserializar_obtener_instruccion(buffer, &jid, &pc);
                usleep(retardo_memoria * 1000);  // retardo de respuesta (ms -> microsegundos)
                char* linea = obtener_instruccion(jid, pc);

                if ( linea != NULL){
                    responder_instruccion(socket_cliente, linea);
                    free(linea);
                }else{
                    responder_codigo(socket_cliente, PLACA_ERROR);
                }
                break;
            }

            case PLACA_FINALIZAR_JOB: {
                    buffer_deserializar_finalizar_job(buffer, &jid);
                    finalizar_job(jid);
                    responder_codigo(socket_cliente, PLACA_OK);
                    break;
                
            }
            case MENSAJE: {
                char* mensaje = buffer_leer_string(paquete->buffer);
                log_info(logger, "## Mensaje recibido: %s", mensaje);
                free(mensaje);
                break;
            }   
            default: 
    log_info(logger, "## [DEBUG-PLACA] op_code no manejado: %d", codigo);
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
     if (config_has_property(config, "RETARDO_MEMORIA"))
        retardo_memoria = config_get_int_value(config, "RETARDO_MEMORIA");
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
