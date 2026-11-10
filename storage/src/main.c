#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "filesystem.h"
#include "consola.h"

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
    if ( argc < 2){
        fprintf(stderr,"Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }
    
    t_config* config = cargar_config(argv[1]);
    t_log* logger = iniciar_logger("storage.log", "STORAGE", config);

    char* puerto = config_get_string_value(config,"PUERTO_ESCUCHA");
    int socket_servidor = iniciar_servidor(puerto);

    log_info(logger, "## Servidor storage listo para recibir conexiones");

    if (!fs_init(config, logger)) {
        log_error(logger, "Fallo al inicializar el File System");
        return 1;
    }

    // Iniciar hilo de la consola interactiva
    pthread_t hilo_consola;
    pthread_create(&hilo_consola, NULL, consola_interactiva, NULL);
    pthread_detach(hilo_consola);
    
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