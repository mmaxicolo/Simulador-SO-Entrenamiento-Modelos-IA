#include <utils/conexiones.h>
#include <utils/logs.h>
#include <utils/protocol.h>
#include "memoria_instrucciones.h"
#include "memoria_datos.h"
#include "controlador.h"
#include "offload.h"
#include "consola.h"
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>


void * atender_cliente(void* arg){
    t_procesar_conexion_args* args = (t_procesar_conexion_args*) arg;

    // PROTOCOLO DE CONEXION
    op_code modulo_conectado = recibir_handshake(args->fd_cliente);
    args->modulo_conectado = modulo_conectado;
    log_info(args->logger, "## Módulo: %s", nombre_modulo(modulo_conectado));
    
    // INTERACCION CLIENTE
    while (1) {

        t_paquete* paquete = recibir_paquete(args->fd_cliente);
        if (paquete == NULL) break;

        procesar_operacion(paquete, args);

        destruir_paquete(paquete);
    }
    close(args->fd_cliente);
    free(args);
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

    int retardo_memoria = 0;   // ms que espera la Placa antes de responder
    if (config_has_property(config, "RETARDO_MEMORIA")) {
       retardo_memoria = config_get_int_value(config, "RETARDO_MEMORIA");
    }
 
    int tam_memoria        = config_get_int_value(config, "TAM_MEMORIA");
    int tam_pagina         = config_get_int_value(config, "TAM_PAGINA");
    char* algoritmo        = config_get_string_value(config, "ALGORITMO_REEMPLAZO");
    char* path_offload     = config_get_string_value(config, "PATH_OFFLOAD");
    int tam_offload        = config_get_int_value(config, "TAM_OFFLOAD");
    int retardo_offload    = config_get_int_value(config, "RETARDO_OFFLOAD");

    offload_init(logger, path_offload, tam_offload, tam_pagina, retardo_offload);
    memoria_datos_init(logger, tam_memoria, tam_pagina,algoritmo);

    int socket_servidor = iniciar_servidor(puerto);
    if (socket_servidor < 0) {
        log_error(logger, "## No se pudo tomar el puerto %s", puerto);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Servidor placa conectado exitosamente. ");

    // Iniciar hilo de la consola interactiva (INFO / TLS)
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
        args->path_instrucciones = path_instrucciones;
        args->retardo_memoria = retardo_memoria;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, (void*) args);
        pthread_detach(hilo_cliente);
    }

    close(socket_servidor);
    memoria_instrucciones_destroy();
    memoria_datos_destroy();
    offload_destroy();
    config_destroy(config);
    log_destroy(logger);

    return 0;
}
