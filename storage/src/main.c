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
#include "controlador.h"

// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

static void* atender_cliente(void* arg) {
    t_procesar_conexion_args* args = (t_procesar_conexion_args*) arg;
    int socket_cliente = args->fd_cliente;
    t_log* logger = args->logger;

    op_code modulo_conectado = recibir_handshake(socket_cliente);
    args->modulo_conectado = modulo_conectado;

    log_info(logger, "## Módulo: %s", nombre_modulo(modulo_conectado));

    while (1) {
        t_paquete* paquete = recibir_paquete(socket_cliente);
        if (paquete == NULL) break;

        procesar_operacion(paquete, args);
        destruir_paquete(paquete);
    }

    close(socket_cliente);
    free(args);
    return NULL;
}

static void iniciar_hilo_consola(void) {
    pthread_t hilo_consola;
    pthread_create(&hilo_consola, NULL, consola_interactiva, NULL);
    pthread_detach(hilo_consola);
}

static void lanzar_hilo_cliente(int socket_cliente, t_log* logger) {
    t_procesar_conexion_args* args = malloc(sizeof(t_procesar_conexion_args));
    args->fd_cliente = socket_cliente;
    args->logger = logger;
    args->modulo_conectado = 0;

    pthread_t hilo_cliente;
    pthread_create(&hilo_cliente, NULL, atender_cliente, (void*) args);
    pthread_detach(hilo_cliente);
}

static void aceptar_conexiones(int socket_servidor, t_log* logger) {
    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor);

        if (socket_cliente < 0) {
            log_error(logger, "Error al aceptar cliente");
            continue;
        }

        lanzar_hilo_cliente(socket_cliente, logger);
    }
}

static bool inicializar_entorno(const char* path_config, t_config** out_config, t_log** out_logger, int* out_socket_servidor) {
    *out_config = cargar_config((char*)path_config);
    *out_logger = iniciar_logger("storage.log", "STORAGE", *out_config);

    char* puerto = config_get_string_value(*out_config, "PUERTO_ESCUCHA");
    *out_socket_servidor = iniciar_servidor(puerto);

    // Si el puerto ya lo tiene otro Storage, iniciar_servidor devuelve -1.
    // Sin este chequeo el modulo seguia "vivo" sin escuchar: el kernel
    // completaba el TCP y el Planificador se colgaba esperando el handshake.
    if (*out_socket_servidor < 0) {
        log_error(*out_logger, "## No se pudo tomar el puerto %s. Hay otro Storage usando ese puerto?", puerto);
        return false;
    }

    log_info(*out_logger, "## Servidor storage listo para recibir conexiones");

    if (!fs_init(*out_config, *out_logger)) {
        log_error(*out_logger, "Fallo al inicializar el File System");
        return false;
    }
        log_info(*out_logger, "## FS inicializado (volumen montado + journal recuperado)");

    return true;
}

static void liberar_entorno(int socket_servidor, t_config* config, t_log* logger) {
    close(socket_servidor);
    fs_destroy();
    config_destroy(config);
    log_destroy(logger);
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

int main(int argc, char* argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }

    t_config* config = NULL;
    t_log* logger = NULL;
    int socket_servidor = -1;

    if (!inicializar_entorno(argv[1], &config, &logger, &socket_servidor)) {
        return 1;
    }

    iniciar_hilo_consola();
    aceptar_conexiones(socket_servidor, logger);
    liberar_entorno(socket_servidor, config, logger);

    return 0;
}
