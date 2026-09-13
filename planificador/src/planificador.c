#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "planificador.h"


typedef struct {
    int fd_cliente;
    t_log* logger;
} t_procesar_conexion_args;


void * atender_cliente(void* arg){

    t_procesar_conexion_args* args = (t_procesar_conexion_args*) arg;
    int socket_cliente = args->fd_cliente;
    t_log* logger = args->logger;
    free(args);

    op_code modulo_conectado = recibir_handshake(socket_cliente);
    log_info(logger, "## Módulo: %s", nombre_modulo(modulo_conectado));


    while (1) {
        t_paquete* paquete = recibir_paquete(socket_cliente);
        if (paquete == NULL) break;           
        if (paquete->codigo_operacion == MENSAJE) {
            char* mensaje = buffer_leer_string(paquete->buffer);
            log_info(logger, "## Mensaje recibido: %s", mensaje);
            free(mensaje);
        }
        destruir_paquete(paquete);            
    }
    close(socket_cliente);                   
    return NULL;
 
}



int main(int argc, char* argv[]) {
    if ( argc < 3){
        fprintf(stderr,"Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }
    
    t_config* config = cargar_config(argv[1]);
    t_log* logger = iniciar_logger("planificador.log", "PLANIFICADOR", config);

    char* ip_storage = config_get_string_value(config, "IP_STORAGE");
    char* puerto_storage = config_get_string_value(config, "PUERTO_STORAGE");
    char* ip_placa = config_get_string_value(config, "IP_PLACA");
    char* puerto_placa = config_get_string_value(config, "PUERTO_PLACA");

    // conexion a placa y storage
    int fd_placa = crear_conexion(ip_placa, puerto_placa);
    if (enviar_handshake(fd_placa, HANDSHAKE_PLANIFICADOR) == 0) {
        log_info(logger, "## Conectado a Placa exitosamente");
        t_paquete* paquete = crear_paquete(MENSAJE);
        agregar_string_a_paquete(paquete, "Planificador conectado a la placa");
        enviar_paquete(fd_placa, paquete);
        destruir_paquete(paquete);  
    }

    int fd_storage = crear_conexion(ip_storage, puerto_storage);
    if (enviar_handshake(fd_storage, HANDSHAKE_PLANIFICADOR) == 0) {
        log_info(logger, "## Conectado a Storage exitosamente");
        t_paquete* paquete = crear_paquete(MENSAJE);
        agregar_string_a_paquete(paquete, "Planificador conectado a storage");
        enviar_paquete(fd_storage, paquete);
        destruir_paquete(paquete);
    }
    
    // levantar servidor
    char* puerto = config_get_string_value(config,"PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto);

    log_info(logger, "## Servidor planificador listo para recibir conexiones.");


     while(1) {
        int socket_cliente = esperar_cliente(socket_servidor);

        if (socket_cliente < 0) {
        log_error(logger, "Error al aceptar cliente");
        continue;
        }

        t_procesar_conexion_args* args = malloc(sizeof(t_procesar_conexion_args));
        args->fd_cliente = socket_cliente;
        args->logger = logger;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, (void*) args);
        pthread_detach(hilo_cliente);
    }

    return 0;
}
