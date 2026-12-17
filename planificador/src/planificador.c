#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <commons/string.h>
#include <stdio.h>
#include <stdlib.h>
#include <utils/protocol.h>
#include <pthread.h>
#include <unistd.h>
#include "planificador.h"
#include "servicios.h"
#include <string.h>
#include <signal.h>
#include <time.h>
#include <stdbool.h>
#include <sys/time.h>
#include <sys/socket.h>

t_log *logger;

t_list *cola_new;
t_list *cola_ready;
t_list *cola_blocked;

pthread_mutex_t mutex_cola_new = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_cola_ready = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_cola_blocked = PTHREAD_MUTEX_INITIALIZER;

t_list *todos_los_jobs;
pthread_mutex_t mutex_todos_los_jobs = PTHREAD_MUTEX_INITIALIZER;

int proximo_jid = 0;
pthread_mutex_t mutex_proximo_jid = PTHREAD_MUTEX_INITIALIZER;

int grado_multiprogramacion = 0;
int jobs_admitidos = 0;
pthread_mutex_t mutex_admision = PTHREAD_MUTEX_INITIALIZER;

t_list *cores_libres;
pthread_mutex_t mutex_cores_libres = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t mutex_despacho = PTHREAD_MUTEX_INITIALIZER;

// ---- Planificador: quantum (RR) y fd de Placa ----
int quantum = 0;
int fd_placa = -1;
pthread_mutex_t mutex_fd_placa = PTHREAD_MUTEX_INITIALIZER;

// ---- Storage ----
int fd_storage = -1;
pthread_mutex_t mutex_fd_storage = PTHREAD_MUTEX_INITIALIZER;

// ---- Configuración de los Servicios (usan el Loader, el Labeler y el Logger) ----
char *path_datos = NULL;
int retardo_loader = 0;
char *path_reportes = NULL;

int estimacion_inicial = 0;
double hrrn_alfa = 0.5;
bool es_hrrn = false;

typedef struct
{
    int jid;
    int fd_core;
    int quantum_ms;
    bool activo;       // cuando pasa a false, el hilo termina solo
    pthread_mutex_t m; // protege 'activo'
} t_timer_quantum;

static t_list *timers_quantum = NULL;
static pthread_mutex_t mutex_timers_quantum = PTHREAD_MUTEX_INITIALIZER;

void registrar_core_libre(int fd_core);
void quitar_core_libre(int fd_core);
void intentar_despachar(void);

static t_job *buscar_job_por_core(int fd_core);
const char *nombre_estado(t_estado_job estado);
static const char *nombre_motivo(t_motivo_liberacion m);

static void manejar_paquete_del_core(int socket_core, t_paquete *paquete);

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

// HRRN: al terminar una ráfaga, recalcula la estimación de la próxima. Se llama ANTES de cambiarle el estado (todavía está en EXEC).
static void actualizar_estimacion_hrrn(t_job *job)
{
    if (!es_hrrn || job == NULL || job->estado != JOB_EXEC)
        return;

    double rafaga_real = (double)(now_ms() - job->exec_start_ms);
    job->estimacion_rafaga = hrrn_alfa * rafaga_real
                           + (1.0 - hrrn_alfa) * job->estimacion_rafaga;
}

// HRRN: elige el índice de cola_ready con mayor (W + S) / S.
// Se llama con mutex_cola_ready ya tomado.
static int elegir_indice_hrrn(void)
{
    struct timeval ahora;
    gettimeofday(&ahora, NULL);

    int mejor_indice = 0;
    double mejor_prioridad = -1.0;

    for (int i = 0; i < list_size(cola_ready); i++)
    {
        t_job *j = list_get(cola_ready, i);

        double espera = (ahora.tv_sec - j->timestamp_ready.tv_sec) * 1000.0
                      + (ahora.tv_usec - j->timestamp_ready.tv_usec) / 1000.0;
        double s = j->estimacion_rafaga > 0 ? j->estimacion_rafaga : 1.0;
        double prioridad = (espera + s) / s;

        log_info(logger, "## (%d) - Prioridad HRRN calculada: %.2f - Estimación próxima ráfaga: %.2f",
                 j->jid, prioridad, j->estimacion_rafaga);

        if (prioridad > mejor_prioridad)   // ">" estricto: en empate gana el que llegó antes
        {
            mejor_prioridad = prioridad;
            mejor_indice = i;
        }
    }
    return mejor_indice;
}

typedef struct
{
    int fd_cliente;
    t_log *logger;
} t_procesar_conexion_args;

void *atender_cliente(void *arg)
{

    t_procesar_conexion_args *args = (t_procesar_conexion_args *)arg;
    int socket_cliente = args->fd_cliente;
    t_log *logger = args->logger;
    free(args);

    op_code modulo_conectado = recibir_handshake(socket_cliente);
    log_info(logger, "## Módulo: %s", nombre_modulo(modulo_conectado));

    if (modulo_conectado != HANDSHAKE_CORE)
    {
        close(socket_cliente);
        return NULL;
    }

    registrar_core_libre(socket_cliente);
    intentar_despachar();

    while (1)
    {
        t_paquete *paquete = recibir_paquete(socket_cliente);
        if (paquete == NULL)
            break;

        if (paquete->codigo_operacion == MENSAJE)
        {
            char *mensaje = buffer_leer_string(paquete->buffer);
            if (mensaje != NULL)
            {
                log_info(logger, "## Mensaje recibido: %s", mensaje);
                free(mensaje);
            }
        }
        else
        {
            // CORE_LIBERADO, SYSCALL_INIT_JOB, SYSCALL_EXIT, etc.
            manejar_paquete_del_core(socket_cliente, paquete);
        }

        destruir_paquete(paquete);
    }

    t_job *job_huerfano = buscar_job_por_core(socket_cliente);
    if (job_huerfano != NULL)
    {
        log_warning(logger, "## Core %d se desconecto con el JID %d en ejecucion - "
                            "el Job vuelve a READY",
                    socket_cliente, job_huerfano->jid);
        detener_timer_quantum(job_huerfano->jid);
        job_huerfano->fd_core_asignado = -1;
        deslockear_paginas_job(job_huerfano->jid);

        actualizar_estimacion_hrrn(job_huerfano);
        t_estado_job estado_anterior = job_huerfano->estado;
        job_huerfano->estado = JOB_READY;
        gettimeofday(&job_huerfano->timestamp_ready, NULL);

        pthread_mutex_lock(&mutex_cola_ready);
        list_add(cola_ready, job_huerfano);
        pthread_mutex_unlock(&mutex_cola_ready);

        log_info(logger, "## (%d) Pasa del estado %s al estado %s",
                 job_huerfano->jid, nombre_estado(estado_anterior), nombre_estado(job_huerfano->estado));
    }

    quitar_core_libre(socket_cliente);
    close(socket_cliente);
    return NULL;
}

void inicializar_estructuras_planificador(void)
{
    cola_new = list_create();
    cola_ready = list_create();
    cola_blocked = list_create();
    todos_los_jobs = list_create();
    cores_libres = list_create();
}
const char *nombre_estado(t_estado_job estado)
{
    switch (estado)
    {
    case JOB_NEW:
        return "NEW";
    case JOB_READY:
        return "READY";
    case JOB_EXEC:
        return "EXEC";
    case JOB_BLOCKED:
        return "BLOCKED";
    case JOB_EXIT:
        return "EXIT";
    }
    return "DESCONOCIDO";
}

void planificar_largo_plazo(void)
{
    pthread_mutex_lock(&mutex_admision);

    while (jobs_admitidos < grado_multiprogramacion)
    {
        pthread_mutex_lock(&mutex_cola_new);
        if (list_is_empty(cola_new))
        {
            pthread_mutex_unlock(&mutex_cola_new);
            break;
        }
        t_job *job = list_remove(cola_new, 0);
        pthread_mutex_unlock(&mutex_cola_new);

        jobs_admitidos++;

        t_estado_job estado_anterior = job->estado;
        job->estado = JOB_READY;
        gettimeofday(&job->timestamp_ready, NULL);
        job->timestamp_admision = job->timestamp_ready;

        pthread_mutex_lock(&mutex_cola_ready);
        list_add(cola_ready, job);
        pthread_mutex_unlock(&mutex_cola_ready);

        log_info(logger, "## (%d) Pasa del estado %s al estado %s",
                 job->jid, nombre_estado(estado_anterior), nombre_estado(job->estado));
    }

    pthread_mutex_unlock(&mutex_admision);
}

t_job *planificar_corto_plazo(void)
{
    pthread_mutex_lock(&mutex_cola_ready);
    if (list_is_empty(cola_ready))
    {
        pthread_mutex_unlock(&mutex_cola_ready);
        return NULL;
    }
    int indice = es_hrrn ? elegir_indice_hrrn() : 0;
    t_job *job = list_remove(cola_ready, indice);
    pthread_mutex_unlock(&mutex_cola_ready);

    // Acumula el tiempo que estuvo en READY (desde que entró hasta ahora).
    if (job->timestamp_ready.tv_sec != 0)
    {
        struct timeval ahora;
        gettimeofday(&ahora, NULL);
        job->tiempo_total_ready_ms +=
            (ahora.tv_sec - job->timestamp_ready.tv_sec) * 1000 +
            (ahora.tv_usec - job->timestamp_ready.tv_usec) / 1000;
    }

    t_estado_job estado_anterior = job->estado;
    job->estado = JOB_EXEC;
    job->cantidad_transiciones_ready_exec++;
    job->exec_start_ms = now_ms();

    if (quantum > 0)
    {
        job->quantum_restante = quantum;
    }
    else
    {
        job->quantum_restante = 0;
    }

    log_info(logger, "## (%d) Pasa del estado %s al estado %s",
             job->jid, nombre_estado(estado_anterior), nombre_estado(job->estado));

    return job;
}

void bloquear_job(t_job *job, t_motivo_liberacion motivo)
{
    if (job == NULL)
        return;

    pthread_mutex_lock(&mutex_cola_ready);
    list_remove_element(cola_ready, job);
    pthread_mutex_unlock(&mutex_cola_ready);
    actualizar_estimacion_hrrn(job);

    t_estado_job estado_anterior = job->estado;
    job->estado = JOB_BLOCKED;

    pthread_mutex_lock(&mutex_cola_blocked);
    list_add(cola_blocked, job);
    pthread_mutex_unlock(&mutex_cola_blocked);

    log_info(logger, "## (%d) Pasa del estado %s al estado %s",
             job->jid, nombre_estado(estado_anterior), nombre_estado(job->estado));
    log_debug(logger, "## (%d) Motivo de bloqueo: %s",
              job->jid, nombre_motivo(motivo));
}

void desbloquear_job(t_job *job)
{
    if (job == NULL)
        return;

    pthread_mutex_lock(&mutex_cola_blocked);
    list_remove_element(cola_blocked, job);
    pthread_mutex_unlock(&mutex_cola_blocked);

    t_estado_job estado_anterior = job->estado;
    job->estado = JOB_READY;
    gettimeofday(&job->timestamp_ready, NULL);

    pthread_mutex_lock(&mutex_cola_ready);
    list_add(cola_ready, job);
    pthread_mutex_unlock(&mutex_cola_ready);

    log_info(logger, "## (%d) Pasa del estado %s al estado %s",
             job->jid, nombre_estado(estado_anterior), nombre_estado(job->estado));
}

void registrar_core_libre(int fd_core)
{
    int *fd = malloc(sizeof(int));
    *fd = fd_core;

    pthread_mutex_lock(&mutex_cores_libres);
    list_add(cores_libres, fd);
    pthread_mutex_unlock(&mutex_cores_libres);
}

void quitar_core_libre(int fd_core)
{
    pthread_mutex_lock(&mutex_cores_libres);
    for (int i = 0; i < list_size(cores_libres); i++)
    {
        int *fd = list_get(cores_libres, i);
        if (*fd == fd_core)
        {
            list_remove(cores_libres, i);
            free(fd);
            break;
        }
    }
    pthread_mutex_unlock(&mutex_cores_libres);
}

// ---- Helpers privados ----
static const char *nombre_motivo(t_motivo_liberacion m)
{
    switch (m)
    {
    case MOTIVO_EXIT:
        return "EXIT";
    case MOTIVO_QUANTUM:
        return "QUANTUM";
    case MOTIVO_INTERRUPCION:
        return "INTERRUPCION";
    case MOTIVO_PAGE_FAULT:
        return "PAGE_FAULT";
    case MOTIVO_SYSCALL_BLOQUEANTE:
        return "SYSCALL_BLOQUEANTE";
    }
    return "DESCONOCIDO";
}

t_job *buscar_job_por_jid(int jid)
{
    pthread_mutex_lock(&mutex_todos_los_jobs);
    t_job *encontrado = NULL;
    for (int i = 0; i < list_size(todos_los_jobs); i++)
    {
        t_job *job = list_get(todos_los_jobs, i);
        if (job->jid == jid)
        {
            encontrado = job;
            break;
        }
    }
    pthread_mutex_unlock(&mutex_todos_los_jobs);
    return encontrado;
}

static t_job *buscar_job_por_core(int fd_core)
{
    pthread_mutex_lock(&mutex_todos_los_jobs);
    t_job *encontrado = NULL;
    for (int i = 0; i < list_size(todos_los_jobs); i++)
    {
        t_job *job = list_get(todos_los_jobs, i);
        if (job->fd_core_asignado == fd_core && job->estado == JOB_EXEC)
        {
            encontrado = job;
            break;
        }
    }
    pthread_mutex_unlock(&mutex_todos_los_jobs);
    return encontrado;
}

static t_timer_quantum *buscar_timer_locked(int jid_buscado)
{
    if (timers_quantum == NULL)
        return NULL;
    for (int i = 0; i < list_size(timers_quantum); i++)
    {
        t_timer_quantum *t = list_get(timers_quantum, i);
        if (t->jid == jid_buscado)
            return t;
    }
    return NULL;
}

static void liberar_timer(t_timer_quantum *t)
{
    pthread_mutex_lock(&mutex_timers_quantum);
    if (timers_quantum != NULL)
        list_remove_element(timers_quantum, t);
    pthread_mutex_unlock(&mutex_timers_quantum);
    pthread_mutex_destroy(&t->m);
    free(t);
}

static void *rutina_timer_quantum(void *arg)
{
    t_timer_quantum *t = (t_timer_quantum *)arg;

    pthread_mutex_lock(&t->m);
    int fd = t->fd_core;
    int q_ms = t->quantum_ms;
    pthread_mutex_unlock(&t->m);

    int restante = q_ms;
    while (restante > 0)
    {
        pthread_mutex_lock(&t->m);
        bool sigue = t->activo;
        pthread_mutex_unlock(&t->m);
        if (!sigue)
        {
            liberar_timer(t);
            return NULL;
        }

        int chunk = (restante > 50) ? 50 : restante;
        usleep((useconds_t)chunk * 1000);
        restante -= chunk;
    }

    pthread_mutex_lock(&t->m);
    bool sigue_activo = t->activo;
    pthread_mutex_unlock(&t->m);
    if (!sigue_activo)
    {
        liberar_timer(t);
        return NULL;
    }

    t_paquete *p = crear_paquete(INTERRRUPCION_QUANTUM);
    bool ok = enviar_paquete(fd, p);
    destruir_paquete(p);

    if (!ok)
    {
        log_warning(logger, "## No se pudo enviar la interrupcion de quantum al JID %d", t->jid);
        liberar_timer(t);
        return NULL;
    }

    log_info(logger, "## (%d) Interrupción enviada al Core %d (fin de quantum)", t->jid, fd);
    liberar_timer(t);
    return NULL;
}

static t_paquete *pedir_a_placa(t_paquete *pedido)
{
    pthread_mutex_lock(&mutex_fd_placa);
    if (fd_placa < 0)
    {
        pthread_mutex_unlock(&mutex_fd_placa);
        return NULL;
    }
    enviar_paquete(fd_placa, pedido);
    t_paquete *respuesta = recibir_paquete(fd_placa);
    pthread_mutex_unlock(&mutex_fd_placa);
    return respuesta;
}

// Manda un pedido al Storage y espera su respuesta, todo bajo el mutex.
// Devuelve NULL si no hay conexión o si el Storage se cayó.
static t_paquete *pedir_a_storage(t_paquete *pedido)
{
    pthread_mutex_lock(&mutex_fd_storage);
    if (fd_storage < 0)
    {
        pthread_mutex_unlock(&mutex_fd_storage);
        return NULL;
    }
    if (!enviar_paquete(fd_storage, pedido))
    {
        pthread_mutex_unlock(&mutex_fd_storage);
        return NULL;
    }
    t_paquete *respuesta = recibir_paquete(fd_storage);
    pthread_mutex_unlock(&mutex_fd_storage);
    return respuesta;
}


// Lee del paquete del Core la lista de pares [DF; Tamaño].
t_list *leer_direcciones_fisicas(t_buffer *buffer)
{
    t_list *direcciones = list_create();
    uint32_t cantidad = buffer_leer_uint32(buffer);
    for (uint32_t i = 0; i < cantidad; i++)
    {
        t_direccion_fisica *d = malloc(sizeof(t_direccion_fisica));
        d->direccion_fisica = buffer_leer_uint32(buffer);
        d->tamanio = buffer_leer_uint32(buffer);
        list_add(direcciones, d);
    }
    return direcciones;
}

// Escribe 'datos' en la memoria del Job, repartido en los pares [DF; Tamaño].
// Devuelve false si la Placa no respondió o rechazó alguna escritura.
bool escribir_memoria_job(int jid, t_list *direcciones, void *datos)
{
    uint32_t offset = 0;
    for (int i = 0; i < list_size(direcciones); i++)
    {
        t_direccion_fisica *d = list_get(direcciones, i);

        t_paquete *p = crear_paquete(PLACA_ESCRIBIR_BYTES);
        agregar_uint32_a_paquete(p, (uint32_t)jid);
        agregar_uint32_a_paquete(p, d->direccion_fisica);
        agregar_uint32_a_paquete(p, d->tamanio);
        agregar_a_paquete(p, (char *)datos + offset, d->tamanio);
        t_paquete *resp = pedir_a_placa(p);
        destruir_paquete(p);

        if (resp == NULL || resp->codigo_operacion != PLACA_OK)
        {
            log_error(logger, "## (%d) - Placa no pudo escribir en DF %u", jid, d->direccion_fisica);
            destruir_paquete(resp);
            return false;
        }
        destruir_paquete(resp);

        log_info(logger, "## (%d) - Escritura - Dirección Física: %u - Tamaño: %u",
                 jid, d->direccion_fisica, d->tamanio);
        offset += d->tamanio;
    }
    return true;
}
// Lee de la memoria del Job los pares [DF; Tamaño] y los deja seguidos en 'destino'.
// 'destino' tiene que tener lugar para la suma de todos los tamaños.
bool leer_memoria_job(int jid, t_list *direcciones, void *destino)
{
    uint32_t offset = 0;
    for (int i = 0; i < list_size(direcciones); i++)
    {
        t_direccion_fisica *d = list_get(direcciones, i);

        t_paquete *p = crear_paquete(PLACA_LEER_BYTES);
        agregar_uint32_a_paquete(p, (uint32_t)jid);
        agregar_uint32_a_paquete(p, d->direccion_fisica);
        agregar_uint32_a_paquete(p, d->tamanio);
        t_paquete *resp = pedir_a_placa(p);
        destruir_paquete(p);

        if (resp == NULL || resp->codigo_operacion != PLACA_OK || resp->buffer->tamanio < d->tamanio)
        {
            log_error(logger, "## (%d) - Placa no pudo leer en DF %u", jid, d->direccion_fisica);
            destruir_paquete(resp);
            return false;
        }
        buffer_leer_bytes(resp->buffer, (char *)destino + offset, d->tamanio);
        destruir_paquete(resp);

        log_info(logger, "## (%d) - Lectura - Dirección Física: %u - Tamaño: %u",
        jid, d->direccion_fisica, d->tamanio);
        offset += d->tamanio;
    }
    return true;
}

// Pide a la Placa que deslockee los marcos del Job .
void deslockear_paginas_job(int jid)
{
    t_paquete* p = crear_paquete(DESLOCKEAR_PAGINAS);
    agregar_uint32_a_paquete(p, (uint32_t)jid);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    if (resp == NULL)
    {
        log_error(logger, "## (%d) - Placa no respondió al deslockeo", jid);
        return;
    }
    destruir_paquete(resp);

    log_info(logger, "## (%d) - Deslockeo de páginas", jid);
}

static void enviar_a_placa_crear_job(t_job *job)
{
    t_paquete *p = crear_paquete(PLACA_CREAR_JOB);
    agregar_uint32_a_paquete(p, (uint32_t)job->jid);
    agregar_string_a_paquete(p, job->path_pseudocodigo);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    if (resp == NULL)
    {
        log_error(logger, "## Placa no respondió al crear JID %d", job->jid);
        return;
    }
    if (resp->codigo_operacion != PLACA_OK)
    {
        log_error(logger, "## Placa rechazó la creación del JID %d (no se cargó el script)", job->jid);
    }
    destruir_paquete(resp);
}

static void enviar_a_placa_finalizar_job(int jid)
{
    t_paquete *p = crear_paquete(PLACA_FINALIZAR_JOB);
    agregar_uint32_a_paquete(p, (uint32_t)jid);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    if (resp == NULL)
    {
        log_warning(logger, "## Placa no respondió al finalizar JID %d", jid);
        return;
    }
    destruir_paquete(resp);
}

bool despachar_job(t_job *job, int fd_core)
{
    t_paquete *paquete = crear_paquete(DESPACHO_JOB);
    agregar_uint32_a_paquete(paquete, (uint32_t)job->jid);
    agregar_a_paquete(paquete, &job->contexto, sizeof(t_contexto_ejecucion));
    bool ok = enviar_paquete(fd_core, paquete);
    destruir_paquete(paquete);
    return ok;
}

void intentar_despachar(void)
{
    pthread_mutex_lock(&mutex_despacho);

    while (1)
    {
        pthread_mutex_lock(&mutex_cores_libres);
        if (list_is_empty(cores_libres))
        {
            pthread_mutex_unlock(&mutex_cores_libres);
            break;
        }
        int *fd_core = list_remove(cores_libres, 0);
        pthread_mutex_unlock(&mutex_cores_libres);

        // El Core pudo caerse entre que se lo saco de la lista y ahora:
        // en ese caso NO le asignamos ningun Job, porque se quedaria en EXEC para siempre.
        int erro = 0;
        socklen_t len = sizeof(erro);
        if (getsockopt(*fd_core, SOL_SOCKET, SO_ERROR, &erro, &len) < 0 || erro != 0)
        {
            log_warning(logger, "## El Core %d esta caido - se descarta sin Job asignado", *fd_core);
            free(fd_core);
            continue;
        }

        t_job *job = planificar_corto_plazo();
        if (job == NULL)
        {
            pthread_mutex_lock(&mutex_cores_libres);
            list_add(cores_libres, fd_core);
            pthread_mutex_unlock(&mutex_cores_libres);
            break;
        }

        job->fd_core_asignado = *fd_core;
        if (quantum > 0)
        {
            lanzar_timer_quantum(job->jid, *fd_core, quantum);
        }
        if (!despachar_job(job, *fd_core))
        {
            log_warning(logger, "## No se pudo despachar el JID %d al Core %d - vuelve a READY",
                        job->jid, *fd_core);
            detener_timer_quantum(job->jid);
            job->fd_core_asignado = -1;
            job->estado = JOB_READY;
            gettimeofday(&job->timestamp_ready, NULL);
            pthread_mutex_lock(&mutex_cola_ready);
            list_add(cola_ready, job);
            pthread_mutex_unlock(&mutex_cola_ready);
            free(fd_core);
            continue;
        }
        free(fd_core);
    }

    pthread_mutex_unlock(&mutex_despacho);
}

t_job *crear_job(char *path_pseudocodigo)
{

    t_job *job = malloc(sizeof(t_job));

    pthread_mutex_lock(&mutex_proximo_jid);
    job->jid = proximo_jid++;
    pthread_mutex_unlock(&mutex_proximo_jid);

    job->estado = JOB_NEW;
    job->fd_core_asignado = -1;
    job->path_pseudocodigo = strdup(path_pseudocodigo);
    memset(&job->contexto, 0, sizeof(t_contexto_ejecucion));
    job->tiempo_total_ready_ms = 0;
    job->cantidad_syscalls = 0;
    job->cantidad_page_faults = 0;
    job->cantidad_transiciones_ready_exec = 0;
    job->tamano_max_memoria = 0;
    job->memoria_actual = 0;
    job->estimacion_rafaga = estimacion_inicial;
    memset(&job->timestamp_admision, 0, sizeof(job->timestamp_admision));
    gettimeofday(&job->timestamp_new, NULL);

    pthread_mutex_lock(&mutex_todos_los_jobs);
    list_add(todos_los_jobs, job);
    pthread_mutex_unlock(&mutex_todos_los_jobs);

    pthread_mutex_lock(&mutex_cola_new);
    list_add(cola_new, job);
    pthread_mutex_unlock(&mutex_cola_new);

    log_info(logger, "## (%d) Se crea el Job - Estado: NEW", job->jid);

    enviar_a_placa_crear_job(job); // avisarle a la Placa que cargue el script de este Job

    planificar_largo_plazo(); // <-- intenta admitir Jobs esperando en NEW

    return job;
}

void finalizar_job(t_job *job, char *motivo_fin)
{
    pthread_mutex_lock(&mutex_todos_los_jobs);
    list_remove_element(todos_los_jobs, job);
    pthread_mutex_unlock(&mutex_todos_los_jobs);
    // Lo saco de cualquier cola en la que esté, para que nadie quede apuntando al Job después del free().
 
    pthread_mutex_lock(&mutex_cola_blocked);
    list_remove_element(cola_blocked, job);
    pthread_mutex_unlock(&mutex_cola_blocked);

    pthread_mutex_lock(&mutex_cola_ready);
    list_remove_element(cola_ready, job);
    pthread_mutex_unlock(&mutex_cola_ready);

    t_estado_job estado_anterior = job->estado;
    job->estado = JOB_EXIT;

    log_info(logger, "## (%d) Pasa del estado %s al estado %s",
             job->jid, nombre_estado(estado_anterior), nombre_estado(job->estado));

    struct timeval ahora;
    gettimeofday(&ahora, NULL);

    uint64_t t_total_ms = (ahora.tv_sec - job->timestamp_new.tv_sec) * 1000 + (ahora.tv_usec - job->timestamp_new.tv_usec) / 1000;

    uint64_t t_new_ms = 0;
    if (job->timestamp_admision.tv_sec != 0)
    {
        t_new_ms = (job->timestamp_admision.tv_sec - job->timestamp_new.tv_sec) * 1000 + (job->timestamp_admision.tv_usec - job->timestamp_new.tv_usec) / 1000;
    }

    log_info(logger, "## (%d) finalizó su ejecución con motivo de %s. Estadísticas: "
                     "t_total_ejec=%lu ms - t_espera_READY=%lu ms - t_en_NEW=%lu ms - "
                     "tam_max_memoria=%u bytes - syscalls=%u - page_faults=%u - "
                     "transiciones_READY_EXEC=%u",
             job->jid, motivo_fin, t_total_ms, job->tiempo_total_ready_ms, t_new_ms,
             job->tamano_max_memoria, job->cantidad_syscalls, job->cantidad_page_faults,
             job->cantidad_transiciones_ready_exec);

    pthread_mutex_lock(&mutex_admision);
    jobs_admitidos--;
    pthread_mutex_unlock(&mutex_admision);

    enviar_a_placa_finalizar_job(job->jid);
    free(job->path_pseudocodigo);
    free(job);

    planificar_largo_plazo(); // <-- nuevo: el lugar que se liberó puede admitir al siguiente en NEW
}

static t_list *convertir_rango_a_direcciones(t_list *bloques)
{
    t_list *direcciones = list_create();
    for (int i = 0; i < list_size(bloques); i++)
    {
        t_bloque_memoria *b = list_get(bloques, i);
        t_direccion_fisica *d = malloc(sizeof(t_direccion_fisica));
        d->direccion_fisica = b->direccion_fisica;
        d->tamanio = b->tamanio;
        list_add(direcciones, d);
    }
    return direcciones;
}

static t_job *obtener_job_del_paquete(int socket_core, uint32_t jid, bool tiene_jid)
{
    t_job *job = NULL;

    if (tiene_jid)
    {
        job = buscar_job_por_jid((int)jid);
    }
    else
    {
        job = buscar_job_por_core(socket_core);
    }

    if (job == NULL)
    {
        log_warning(logger, "## No se encontró el Job del paquete del Core %d (JID %d)",
                    socket_core, jid);
        return NULL;
    }

    // El paquete tiene que venir del Core que tiene asignado el Job.
    if (job->fd_core_asignado != socket_core && job->fd_core_asignado != -1)
    {
        log_warning(logger, "## JID %d - paquete de Core %d, asignado a Core %d - descartado",
                    job->jid, socket_core, job->fd_core_asignado);
        return NULL;
    }

    return job;
}

// Log obligatorio de "Syscall recibida".
static void log_syscall(t_job *job, const char *nombre_syscall)
{
    log_info(logger, "## (%d) - Solicitó syscall: %s", job->jid, nombre_syscall);
}

static void atender_page_fault(int socket_core, t_paquete *paquete)
{
    t_contexto_ejecucion contexto;
    memset(&contexto, 0, sizeof(contexto));

    uint32_t nro_pagina = 0;
    bool tiene_jid = false;

    if (!buffer_deserializar_page_fault(paquete->buffer, &contexto, &nro_pagina, &tiene_jid, sizeof(uint32_t) + sizeof(t_contexto_ejecucion))) {
        log_error(logger, "## PAGE_FAULT con formato de contexto desconocido");
        return;
    }


    t_job *job = obtener_job_del_paquete(socket_core, contexto.JID, tiene_jid);
    if (job == NULL)
        return;

    job->contexto = contexto;
    job->cantidad_page_faults++;
    job->nro_pagina_fault = nro_pagina;

    // Bloquear al Job: EXEC -> BLOCKED
    bloquear_job(job, MOTIVO_PAGE_FAULT);

    detener_timer_quantum(job->jid);
    job->fd_core_asignado = -1;

    // Pedirle a la Placa que cargue la página.
    t_paquete *p = crear_paquete(PLACA_CARGAR_PAGINA);
    agregar_uint32_a_paquete(p, (uint32_t)job->jid);
    agregar_uint32_a_paquete(p, nro_pagina);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    if (resp == NULL || resp->codigo_operacion != PLACA_OK)
    {
        log_error(logger, "## (%d) - La Placa no pudo cargar la página %u",
                  job->jid, nro_pagina);
        destruir_paquete(resp);
        finalizar_job(job, "PAGE_FAULT_SIN_ESPACIO");
        registrar_core_libre(socket_core);
        intentar_despachar();
        return;
    }
    destruir_paquete(resp);

    // La página ya está cargada: el Job vuelve a READY.
    desbloquear_job(job);

    registrar_core_libre(socket_core);
    intentar_despachar();
}

static void atender_alloc(int socket_core, t_paquete *paquete)
{
    uint32_t jid = buffer_leer_uint32(paquete->buffer);
    uint32_t tamanio = buffer_leer_uint32(paquete->buffer);

    t_job *job = obtener_job_del_paquete(socket_core, jid, true);
    if (job == NULL)
    {
        log_warning(logger, "## ALLOC de JID %d desconocido o Core no asignado", jid);
        return;
    }

    log_syscall(job, "ALLOC");
    job->cantidad_syscalls++;

    t_paquete *p = crear_paquete(PLACA_ALLOC);
    agregar_uint32_a_paquete(p, jid);
    agregar_uint32_a_paquete(p, tamanio);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    uint32_t dir_logica = 0;
    bool ok = false;

    if (resp != NULL && resp->codigo_operacion == PLACA_OK &&
        resp->buffer->tamanio >= sizeof(uint32_t))
    {
        dir_logica = buffer_leer_uint32(resp->buffer);
        ok = true;
    }
    else
    {
        log_error(logger, "## (%d) - La Placa no pudo reservar %u bytes", jid, tamanio);
    }
    destruir_paquete(resp);

    // Responder al Core: la dirección lógica que informó la Placa.
    t_paquete *r = crear_paquete(ok ? PLACA_OK : PLACA_ERROR);
    agregar_uint32_a_paquete(r, dir_logica);
    enviar_paquete(socket_core, r);
    destruir_paquete(r);

    if (!ok)
    {
        // El enunciado dice que si no hay espacio en el Offload se le
        // informa al Planificador para que finalice el Job.
        finalizar_job(job, "ALLOC_SIN_ESPACIO");
        registrar_core_libre(socket_core);
        intentar_despachar();
        return;
    }

    job->memoria_actual += tamanio;

    if (job->memoria_actual > job->tamano_max_memoria)
    {
        job->tamano_max_memoria = job->memoria_actual;
    }
}

static void atender_free(int socket_core, t_paquete *paquete)
{
    uint32_t jid = buffer_leer_uint32(paquete->buffer);
    uint32_t dir_logica = buffer_leer_uint32(paquete->buffer);

    t_job *job = obtener_job_del_paquete(socket_core, jid, true);
    if (job == NULL)
    {
        log_warning(logger, "## FREE de JID %d desconocido o Core no asignado", jid);
        responder_codigo(socket_core, PLACA_ERROR);
        return;
    }

    log_syscall(job, "FREE");
    job->cantidad_syscalls++;

    t_paquete *p = crear_paquete(PLACA_FREE);
    agregar_uint32_a_paquete(p, jid);
    agregar_uint32_a_paquete(p, dir_logica);
    t_paquete *resp = pedir_a_placa(p);
    destruir_paquete(p);

    if (resp == NULL)
    {
        log_error(logger, "## (%d) - La Placa no respondió al liberar la memoria", jid);
        destruir_paquete(resp);
        responder_codigo(socket_core, PLACA_ERROR);
        return;
    }

    if (resp->codigo_operacion != PLACA_OK)
    {
        log_error(logger, "## (%d) - La Placa no pudo liberar la memoria", jid);
        destruir_paquete(resp);
        responder_codigo(socket_core, PLACA_ERROR);
        return;
    }

    if (resp->buffer->tamanio < sizeof(uint32_t))
    {
        log_error(logger, "## (%d) - La Placa devolvió una respuesta inválida al liberar la memoria",
                  jid);
        destruir_paquete(resp);
        responder_codigo(socket_core, PLACA_ERROR);
        return;
    }

    uint32_t tamanio_liberado = buffer_leer_uint32(resp->buffer);

    if (tamanio_liberado <= job->memoria_actual)
    {
        job->memoria_actual -= tamanio_liberado;
    }
    else
    {
        job->memoria_actual = 0;
    }

    destruir_paquete(resp);

    responder_codigo(socket_core, PLACA_OK);
}

static void atender_syscall_de_servicio(int socket_core, t_paquete *paquete, t_tipo_servicio tipo, const char *nombre_syscall)
{
    uint32_t jid = buffer_leer_uint32(paquete->buffer);

    t_job *job = obtener_job_del_paquete(socket_core, jid, true);
    if (job == NULL)
    {
        log_warning(logger, "## %s de JID %d desconocido o Core no asignado",
                    nombre_syscall, jid);
        return;
    }

    t_contexto_ejecucion contexto;
    memset(&contexto, 0, sizeof(contexto));
    buffer_deserializar_contexto_job(paquete->buffer, &contexto);

    char *nombre_archivo = NULL;
    if (tipo == SERVICIO_LOADER)
    {
        nombre_archivo = buffer_leer_string(paquete->buffer);
        if (nombre_archivo == NULL)
        {
            log_error(logger, "## LOAD_BATCH con nombre de archivo inválido");
            return;
        }
    }

    t_list *bloques = buffer_deserializar_bloques(paquete->buffer);
    uint32_t tamanio = 0;
    for (int i = 0; i < list_size(bloques); i++)
    {
        t_bloque_memoria *bloque = list_get(bloques, i);
        tamanio += bloque->tamanio;
    }

    job->contexto = contexto;
    log_syscall(job, nombre_syscall);
    job->cantidad_syscalls++;

    t_list *direcciones = convertir_rango_a_direcciones(bloques);
    list_destroy_and_destroy_elements(bloques, free);

    detener_timer_quantum(job->jid);
    job->fd_core_asignado = -1;

    bloquear_job(job, MOTIVO_SYSCALL_BLOQUEANTE);

    t_peticion_servicio *peticion = malloc(sizeof(t_peticion_servicio));
    peticion->job = job;
    peticion->tipo = tipo;
    peticion->nombre_archivo = nombre_archivo;
    peticion->tamanio = tamanio;
    peticion->direcciones = direcciones;
    encolar_en_servicio(peticion);

    registrar_core_libre(socket_core);
    intentar_despachar();
}


// SAVE_CHECKPOINT: lee 'tamanio' bytes de la memoria del Job (en las DF  que mandó el Core) y se los manda al Storage para que los persista.

static bool guardar_checkpoint_en_storage(t_job *job, char *nombre,
                                          t_list *direcciones, uint32_t tamanio)
{
    void *datos = malloc(tamanio > 0 ? tamanio : 1);
    if (!leer_memoria_job(job->jid, direcciones, datos))
    {
        log_error(logger, "## (%d) - No se pudo leer la memoria para el checkpoint %s",
                  job->jid, nombre);
        free(datos);
        return false;
    }

    t_paquete *p = crear_paquete(STORAGE_GUARDAR_CHECKPOINT);
    agregar_string_a_paquete(p, nombre);
    agregar_uint32_a_paquete(p, tamanio);
    agregar_a_paquete(p, datos, tamanio);
    free(datos);

    t_paquete *resp = pedir_a_storage(p);
    destruir_paquete(p);

    bool ok = (resp != NULL && resp->codigo_operacion == STORAGE_OK);
    if (!ok)
    {
        log_error(logger, "## (%d) - El Storage no pudo guardar el checkpoint %s",
                  job->jid, nombre);
    }
    destruir_paquete(resp);
    return ok;
}

// LOAD_CHECKPOINT: le pide al Storage el contenido del checkpoint y lo escribe en la memoria del Job (en las DF que mandó el Core).
static bool cargar_checkpoint_desde_storage(t_job *job, char *nombre,
                                            t_list *direcciones, uint32_t tamanio)
{
    t_paquete *p = crear_paquete(STORAGE_CARGAR_CHECKPOINT);
    agregar_string_a_paquete(p, nombre);

    t_paquete *resp = pedir_a_storage(p);
    destruir_paquete(p);

    if (resp == NULL || resp->codigo_operacion != STORAGE_OK)
    {
        log_error(logger, "## (%d) - El Storage no pudo cargar el checkpoint %s",
                  job->jid, nombre);
        destruir_paquete(resp);
        return false;
    }

    uint32_t tamanio_guardado = buffer_leer_uint32(resp->buffer);

    // Si el checkpoint es más chico que lo pedido, el resto queda en 0.
    // Si es más grande, se copia solo lo que entra en el rango del Job.
    void *datos = calloc(1, tamanio > 0 ? tamanio : 1);
    uint32_t a_copiar = (tamanio_guardado < tamanio) ? tamanio_guardado : tamanio;
    buffer_leer_bytes(resp->buffer, datos, a_copiar);
    destruir_paquete(resp);

    bool ok = escribir_memoria_job(job->jid, direcciones, datos);
    if (!ok)
    {
        log_error(logger, "## (%d) - No se pudo escribir en memoria el checkpoint %s",
                  job->jid, nombre);
    }
    free(datos);
    return ok;
}
// DELETE_CHECKPOINT: le pide al Storage que borre el checkpoint.
// Si no existe, se informa pero el Job sigue.
static bool eliminar_checkpoint_en_storage(t_job *job, char *nombre)
{
    t_paquete *p = crear_paquete(STORAGE_ELIMINAR_CHECKPOINT);
    agregar_string_a_paquete(p, nombre);

    t_paquete *resp = pedir_a_storage(p);
    destruir_paquete(p);

    bool ok = (resp != NULL && resp->codigo_operacion == STORAGE_OK);
    if (!ok)
    {
        log_warning(logger, "## (%d) - No se pudo eliminar el checkpoint %s (no existe o Storage no disponible)",
                    job->jid, nombre);
    }
    destruir_paquete(resp);
    return ok;
}

static void atender_checkpoint(int socket_core, t_paquete *paquete,
                               op_code codigo, const char *nombre_syscall)
{
    // ----  Parseo: lo que manda el Core ----
    // SAVE / LOAD: JID | contexto | nombre | cant_bloques | [DF, tam]...
    // DELETE:      JID | contexto | nombre
    uint32_t jid = buffer_leer_uint32(paquete->buffer);

    t_job *job = obtener_job_del_paquete(socket_core, jid, true);
    if (job == NULL)
    {
        log_warning(logger, "## %s de JID %d desconocido o Core no asignado",
                    nombre_syscall, jid);
        return;
    }

    // Los tres traen el contexto después del JID (incluido DELETE).
    t_contexto_ejecucion contexto;
    memset(&contexto, 0, sizeof(contexto));
    buffer_deserializar_contexto_job(paquete->buffer, &contexto);

    char *nombre = buffer_leer_string(paquete->buffer);
    if (nombre == NULL)
    {
        log_error(logger, "## %s sin nombre válido", nombre_syscall);
        return;
    }

    // SAVE y LOAD traen el rango de memoria. El tamaño no viene en el
    // paquete: es la suma de los tamaños de cada bloque.
    t_list *direcciones = NULL;
    uint32_t tamanio = 0;
    if (codigo != SYSCALL_DELETE_CHECKPOINT)
    {
        t_list *bloques = buffer_deserializar_bloques(paquete->buffer);
        for (int i = 0; i < list_size(bloques); i++)
        {
            t_bloque_memoria *bloque = list_get(bloques, i);
            tamanio += bloque->tamanio;
        }
        direcciones = convertir_rango_a_direcciones(bloques);
        list_destroy_and_destroy_elements(bloques, free);
    }

    // ----  El Job se bloquea y el Core queda libre ----
    job->contexto = contexto;
    log_syscall(job, nombre_syscall);
    job->cantidad_syscalls++;

    detener_timer_quantum(job->jid);
    job->fd_core_asignado = -1;
    bloquear_job(job, MOTIVO_SYSCALL_BLOQUEANTE);

    registrar_core_libre(socket_core);
    intentar_despachar();

    // ----  La operación contra el Storage ----
    bool ok = true;
    const char *motivo_error = NULL;

    if (codigo == SYSCALL_SAVE_CHECKPOINT)
    {
        ok = guardar_checkpoint_en_storage(job, nombre, direcciones, tamanio);
        motivo_error = "CHECKPOINT_SIN_ESPACIO";
    }
    else if (codigo == SYSCALL_LOAD_CHECKPOINT)
    {
        ok = cargar_checkpoint_desde_storage(job, nombre, direcciones, tamanio);
        motivo_error = "CHECKPOINT_INEXISTENTE";
    }
    else
    {
        // DELETE: si falla se informa (ya lo loguea la función), pero el Job sigue.
        eliminar_checkpoint_en_storage(job, nombre);
    }

    free(nombre);
    if (direcciones != NULL)
        list_destroy_and_destroy_elements(direcciones, free);

    // ----  Resultado: el Job vuelve a READY o se finaliza ----
    if (!ok)
    {
        finalizar_job(job, (char *)motivo_error);
    }
    else
    {
        // El Core lockeó las páginas del rango al traducirlo: ya no hacen falta.
        if (codigo != SYSCALL_DELETE_CHECKPOINT)
            deslockear_paginas_job(job->jid);
        desbloquear_job(job);
    }

    intentar_despachar();
}


// ---- Handler unificado de paquetes que llegan del Core ----
static void manejar_paquete_del_core(int socket_core, t_paquete *paquete)
{
    op_code codigo = paquete->codigo_operacion;

    switch (codigo)
    {
    case CORE_LIBERADO:
    {
        uint32_t jid = buffer_leer_uint32(paquete->buffer);
        t_job *job = buscar_job_por_jid((int)jid);
        if (job == NULL)
        {
            log_warning(logger, "## CORE_LIBERADO de JID %d desconocido", jid);
            return;
        }

        buffer_leer_bytes(paquete->buffer, &job->contexto, sizeof(t_contexto_ejecucion));

        if (job->fd_core_asignado != socket_core && job->fd_core_asignado != -1)
        {
            log_warning(logger, "## JID %d - CORE_LIBERADO de Core %d, asignado a Core %d - descartado",
                        job->jid, socket_core, job->fd_core_asignado);
            return;
        }

        job->fd_core_asignado = -1;
        detener_timer_quantum((int)jid);

        // El Core solo manda CORE_LIBERADO cuando lo interrumpio el Quantum
        if (quantum > 0)
        {
            log_info(logger, "## (%d) - Desalojado por fin de quantum", job->jid);
        }
        else
        {
            log_info(logger, "## (%d) - Devuelto al Planificador", job->jid);
        }
        log_info(logger, "## (%d) Pasa del estado EXEC al estado READY", job->jid);

        actualizar_estimacion_hrrn(job);
        job->estado = JOB_READY;
        gettimeofday(&job->timestamp_ready, NULL);
        pthread_mutex_lock(&mutex_cola_ready);
        list_add(cola_ready, job);
        pthread_mutex_unlock(&mutex_cola_ready);

        registrar_core_libre(socket_core);
        intentar_despachar();
        return;
    }

    case SYSCALL_INIT_JOB:
    {
        char *path = buffer_leer_string(paquete->buffer);
        if (path == NULL)
        {
            log_error(logger, "## INIT_JOB sin path válido");
            return;
        }

        uint32_t jid_solicitante = buffer_leer_uint32(paquete->buffer);
        log_info(logger, "## (%d) - Solicitó syscall: INIT_JOB", jid_solicitante);

        t_job *job_solicitante = buscar_job_por_jid((int)jid_solicitante);
        if (job_solicitante != NULL)
        {
            job_solicitante->cantidad_syscalls++;
        }

        t_job *nuevo = crear_job(path);
        free(path);

        t_paquete *resp = crear_paquete(SYSCALL_INIT_JOB);
        agregar_uint32_a_paquete(resp, (uint32_t)nuevo->jid);
        agregar_a_paquete(resp, &nuevo->contexto, sizeof(t_contexto_ejecucion));
        enviar_paquete(socket_core, resp);
        destruir_paquete(resp);
        return;
    }

    case SYSCALL_EXIT:
    {
        uint32_t jid = buffer_leer_uint32(paquete->buffer);
        t_job *job = buscar_job_por_jid((int)jid);

        if (job != NULL && job->fd_core_asignado != socket_core && job->fd_core_asignado != -1)
        {
            log_warning(logger, "## JID %d - SYSCALL_EXIT de Core %d, asignado a Core %d - descartado",
                        (int)jid, socket_core, job->fd_core_asignado);
            return;
        }

        if (job != NULL)
        {
            log_info(logger, "## (%d) - Solicitó syscall: EXIT", job->jid);
            job->cantidad_syscalls++;
            detener_timer_quantum(job->jid);
            finalizar_job(job, "EXIT");
            registrar_core_libre(socket_core);
            intentar_despachar();
        }
        return;
    }

    case PAGE_FAULT:
        atender_page_fault(socket_core, paquete);
        return;

    case ALLOC:
        atender_alloc(socket_core, paquete);
        return;

    case SYSCALL_FREE:
        atender_free(socket_core, paquete);
        return;

    case SYSCALL_LOAD_BATCH:
        atender_syscall_de_servicio(socket_core, paquete, SERVICIO_LOADER, "LOAD_BATCH");
        return;

    case SYSCALL_LABEL:
        atender_syscall_de_servicio(socket_core, paquete, SERVICIO_LABELER, "LABEL");
        return;

    case SYSCALL_REPORT:
        atender_syscall_de_servicio(socket_core, paquete, SERVICIO_LOGGER, "REPORT");
        return;

    case SYSCALL_SAVE_CHECKPOINT:
        atender_checkpoint(socket_core, paquete, SYSCALL_SAVE_CHECKPOINT, "SAVE_CHECKPOINT");
        return;

    case SYSCALL_LOAD_CHECKPOINT:
        atender_checkpoint(socket_core, paquete, SYSCALL_LOAD_CHECKPOINT, "LOAD_CHECKPOINT");
        return;

    case SYSCALL_DELETE_CHECKPOINT:
        atender_checkpoint(socket_core, paquete, SYSCALL_DELETE_CHECKPOINT, "DELETE_CHECKPOINT");
        return;

    default:
        log_warning(logger, "## Opcode %d del Core no manejado por el Planificador",
                    (int)codigo);
        return;
    }
}

// ---- Disparador de Jobs desde la clave SCRIPTS= del config ----
int cargar_jobs_desde_config(t_config *config)
{
    if (!config_has_property(config, "SCRIPTS"))
    {
        return 0;
    }

    char *scripts_raw = config_get_string_value(config, "SCRIPTS");
    if (scripts_raw == NULL || string_is_empty(scripts_raw))
    {
        return 0;
    }

    char **lista = string_split(scripts_raw, ",");
    int cargados = 0;
    for (int i = 0; lista[i] != NULL; i++)
    {
        crear_job(lista[i]);
        cargados++;
    }
    string_array_destroy(lista);

    log_info(logger, "## Se cargaron %d Jobs desde config", cargados);
    return cargados;
}

void lanzar_timer_quantum(int jid, int fd_core, int quantum_ms)
{
    if (quantum_ms <= 0)
        return;
    if (fd_core < 0)
        return;

    t_timer_quantum *t = malloc(sizeof(t_timer_quantum));
    t->jid = jid;
    t->fd_core = fd_core;
    t->quantum_ms = quantum_ms;
    t->activo = true;
    pthread_mutex_init(&t->m, NULL);

    pthread_mutex_lock(&mutex_timers_quantum);
    if (timers_quantum == NULL)
        timers_quantum = list_create();
    t_timer_quantum *existente = buscar_timer_locked(jid);
    if (existente != NULL)
    {
        pthread_mutex_lock(&existente->m);
        existente->activo = false;
        pthread_mutex_unlock(&existente->m);
        list_remove_element(timers_quantum, existente);
    }
    list_add(timers_quantum, t);
    pthread_mutex_unlock(&mutex_timers_quantum);

    pthread_t hilo;
    pthread_create(&hilo, NULL, rutina_timer_quantum, t);
    pthread_detach(hilo);
}

void detener_timer_quantum(int jid)
{
    pthread_mutex_lock(&mutex_timers_quantum);
    t_timer_quantum *t = buscar_timer_locked(jid);
    if (t != NULL)
    {
        pthread_mutex_lock(&t->m);
        t->activo = false;
        pthread_mutex_unlock(&t->m);
        list_remove_element(timers_quantum, t);
    }
    pthread_mutex_unlock(&mutex_timers_quantum);
}

void destruir_timers_quantum(void)
{
    pthread_mutex_lock(&mutex_timers_quantum);
    if (timers_quantum != NULL)
    {
        for (int i = 0; i < list_size(timers_quantum); i++)
        {
            t_timer_quantum *t = list_get(timers_quantum, i);
            pthread_mutex_lock(&t->m);
            t->activo = false;
            pthread_mutex_unlock(&t->m);
        }
        list_destroy_and_destroy_elements(timers_quantum, free);
        timers_quantum = NULL;
    }
    pthread_mutex_unlock(&mutex_timers_quantum);
}

static t_algoritmo_planificacion parsear_algoritmo(const char *algoritmo)
{
    if (algoritmo != NULL && strcmp(algoritmo, "FIFO") == 0)
    {
        quantum = 0;
        log_info(logger, "## Algoritmo FIFO: timer de quantum deshabilitado");
        return ALGORITMO_FIFO;
    }
    if (algoritmo != NULL && strcmp(algoritmo, "RR") == 0)
    {
        log_info(logger, "## Algoritmo RR: quantum=%d ms", quantum);
        return ALGORITMO_RR;
    }
    if (algoritmo != NULL && strcmp(algoritmo, "HRRN") == 0)
    {
        es_hrrn = true;
        quantum = 0;   // HRRN no desaloja: sin timer de quantum
        log_info(logger, "## Algoritmo HRRN: estimacion_inicial=%d ms - alfa=%.2f",
                 estimacion_inicial, hrrn_alfa);
        return ALGORITMO_HRRN;
    }

    log_error(logger, "## ALGORITMO_PLANIFICACION desconocido: %s",
              algoritmo != NULL ? algoritmo : "(null)");
    return ALGORITMO_DESCONOCIDO;
}

int main(int argc, char *argv[])
{
    signal(SIGPIPE, SIG_IGN);

    if (argc < 2)
    {
        fprintf(stderr, "Uso: %s [archivo.config] [script_inicial_opcional]\n", argv[0]);
        return 1;
    }

    inicializar_estructuras_planificador(); // lo colocamos acá porque no depende de nada

    // ------------------------------- CONFIG ---------------------------------- //

    t_config *config = cargar_config(argv[1]);

    grado_multiprogramacion = config_get_int_value(config, "GRADO_MULTIPROGRAMACION");

    if (config_has_property(config, "ESTIMACION_INICIAL"))
        estimacion_inicial = config_get_int_value(config, "ESTIMACION_INICIAL");
    if (config_has_property(config, "HRRN_ALFA"))
        hrrn_alfa = config_get_double_value(config, "HRRN_ALFA");

    logger = iniciar_logger("planificador.log", "PLANIFICADOR", config);

    // Configuración de los Servicios
    if (config_has_property(config, "PATH_DATOS"))
        path_datos = config_get_string_value(config, "PATH_DATOS");
    if (config_has_property(config, "RETARDO_LOADER"))
        retardo_loader = config_get_int_value(config, "RETARDO_LOADER");
    if (config_has_property(config, "PATH_REPORTES"))
        path_reportes = config_get_string_value(config, "PATH_REPORTES");


    // ------------------------------- CONFIG ---------------------------------- //

    char *ip_storage = config_get_string_value(config, "IP_STORAGE");
    char *puerto_storage = config_get_string_value(config, "PUERTO_STORAGE");
    char *ip_placa = config_get_string_value(config, "IP_PLACA");
    char *puerto_placa = config_get_string_value(config, "PUERTO_PLACA");
    char *puerto = config_get_string_value(config, "PUERTO_ESCUCHA");

    // leer quantum del config (0 = FIFO, >0 = RR)
    quantum = config_get_int_value(config, "RR_QUANTUM");

    // leer algoritmo: si es FIFO, forzar quantum=0 para no lanzar timer
    if (config_has_property(config, "ALGORITMO_PLANIFICACION"))
        parsear_algoritmo(config_get_string_value(config, "ALGORITMO_PLANIFICACION"));

    // ---------------------------------------------------------------------- //

        // CONEXION A PLACA
    int fd_placa_local = crear_conexion(ip_placa, puerto_placa);
    if (fd_placa_local < 0) {
        log_error(logger, "## No se pudo conectar con la Placa (%s:%s)", ip_placa, puerto_placa);
        exit(EXIT_FAILURE);
    }
    if (enviar_handshake(fd_placa_local, HANDSHAKE_PLANIFICADOR) != 0) {
        log_error(logger, "## Handshake fallido con la Placa (%s:%s)", ip_placa, puerto_placa);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Conectado a Placa exitosamente");
    pthread_mutex_lock(&mutex_fd_placa);
    fd_placa = fd_placa_local;
    pthread_mutex_unlock(&mutex_fd_placa);

    t_paquete *paquete = crear_paquete(MENSAJE);
    agregar_string_a_paquete(paquete, "Planificador conectado a la placa");
    enviar_paquete(fd_placa, paquete);
    destruir_paquete(paquete);

    // CONEXION A STORAGE
    int fd_storage_local = crear_conexion(ip_storage, puerto_storage);
    if (fd_storage_local < 0) {
        log_error(logger, "## No se pudo conectar con el Storage (%s:%s)", ip_storage, puerto_storage);
        exit(EXIT_FAILURE);
    }
    if (enviar_handshake(fd_storage_local, HANDSHAKE_PLANIFICADOR) != 0) {
        log_error(logger, "## Handshake fallido con el Storage (%s:%s)", ip_storage, puerto_storage);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Conectado a Storage exitosamente");
    pthread_mutex_lock(&mutex_fd_storage);
    fd_storage = fd_storage_local;
    pthread_mutex_unlock(&mutex_fd_storage);

    t_paquete *paquete_storage = crear_paquete(MENSAJE);
    agregar_string_a_paquete(paquete_storage, "Planificador conectado a storage");
    enviar_paquete(fd_storage, paquete_storage);
    destruir_paquete(paquete_storage);

    // LEVANTAR SERVIDOR
    int socket_servidor = iniciar_servidor(puerto);
        if (socket_servidor < 0) {
        log_error(logger, "## No se pudo tomar el puerto %s", puerto);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Servidor planificador listo para recibir conexiones.");

    // cargar Jobs desde SCRIPTS= del config
    cargar_jobs_desde_config(config);

    iniciar_servicios();

    if (argc >= 3 && argv[2] != NULL)
    {
        log_info(logger, "## Creando Job inicial desde argv[2]: %s", argv[2]);
        crear_job(argv[2]);
    }

    while (1)
    {
        int socket_cliente = esperar_cliente(socket_servidor);

        if (socket_cliente < 0)
        {
            log_error(logger, "Error al aceptar cliente");
            continue;
        }

        t_procesar_conexion_args *args = malloc(sizeof(t_procesar_conexion_args));
        args->fd_cliente = socket_cliente;
        args->logger = logger;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, (void *)args);
        pthread_detach(hilo_cliente);
    }

    config_destroy(config);
    log_destroy(logger);

    return 0;
    
}
