#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "planificador.h"
#include <string.h>


t_log* logger;

t_list* cola_new;
t_list* cola_ready;
t_list* cola_blocked;

pthread_mutex_t mutex_cola_new = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_cola_ready = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_cola_blocked = PTHREAD_MUTEX_INITIALIZER;

t_list* todos_los_jobs;
pthread_mutex_t mutex_todos_los_jobs = PTHREAD_MUTEX_INITIALIZER;

int proximo_jid = 0;
pthread_mutex_t mutex_proximo_jid = PTHREAD_MUTEX_INITIALIZER;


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

void inicializar_estructuras_planificador(void) {
    cola_new = list_create();
    cola_ready = list_create();
    cola_blocked = list_create();
    todos_los_jobs = list_create();
}

t_job* crear_job(char* path_pseudocodigo) {
    t_job* job = malloc(sizeof(t_job));

    pthread_mutex_lock(&mutex_proximo_jid);
    job->jid = proximo_jid++;
    pthread_mutex_unlock(&mutex_proximo_jid);

    job->estado = JOB_NEW;
    job->fd_core_asignado = -1;
    job->path_pseudocodigo = strdup(path_pseudocodigo);
    memset(&job->contexto, 0, sizeof(t_contexto_ejecucion));

    pthread_mutex_lock(&mutex_todos_los_jobs);
    list_add(todos_los_jobs, job);
    pthread_mutex_unlock(&mutex_todos_los_jobs);

    pthread_mutex_lock(&mutex_cola_new);
    list_add(cola_new, job);
    pthread_mutex_unlock(&mutex_cola_new);

    log_info(logger, "## (%d) Se crea el Job - Estado: NEW", job->jid);

    return job;
}

t_job* buscar_job_por_jid(int jid) {
    pthread_mutex_lock(&mutex_todos_los_jobs);
    t_job* encontrado = NULL;
    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->jid == jid) {
            encontrado = job;
            break;
        }
    }
    pthread_mutex_unlock(&mutex_todos_los_jobs);
    return encontrado;
}

void finalizar_job(t_job* job, char* motivo_fin) {
    pthread_mutex_lock(&mutex_todos_los_jobs);
    list_remove_element(todos_los_jobs, job);
    pthread_mutex_unlock(&mutex_todos_los_jobs);

    free(job->path_pseudocodigo);
    free(job);
}


int main(int argc, char* argv[]) {
    if ( argc < 3){
        fprintf(stderr,"Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }
    inicializar_estructuras_planificador();// lo colocamos acá porque no depende de nada
    
    t_config* config = cargar_config(argv[1]);
    
    logger = iniciar_logger("planificador.log", "PLANIFICADOR", config);
    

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
