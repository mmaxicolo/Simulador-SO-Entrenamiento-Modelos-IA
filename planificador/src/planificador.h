#ifndef PLANIFICADOR_H_
#define PLANIFICADOR_H_
#include <stdint.h>
#include <pthread.h>
#include <commons/collections/list.h>
#include <utils/contexto_ejecucion.h>
#include <commons/log.h>
#include <sys/time.h> 
#include <stdbool.h>
#include <utils/protocol.h>

// ---- Estados del Job (modelo de 5 estados) ----
typedef enum {
    JOB_NEW,
    JOB_READY,
    JOB_EXEC,
    JOB_BLOCKED,
    JOB_EXIT
} t_estado_job;

// ---- Motivo por el que un Core devuelve un Job al Planificador ----
typedef enum {
    MOTIVO_EXIT,            // el Job terminó por syscall EXIT
    MOTIVO_QUANTUM,         // se acabó el quantum (desalojo por RR)
    MOTIVO_INTERRUPCION,     // una interrupción externa (futuro, no se usa en check 2)
    MOTIVO_PAGE_FAULT,         
    MOTIVO_SYSCALL_BLOQUEANTE 
} t_motivo_liberacion;

// ---- Algoritmos de planificación ----
typedef enum {
    ALGORITMO_FIFO,
    ALGORITMO_RR,
    ALGORITMO_HRRN,
    ALGORITMO_DESCONOCIDO
} t_algoritmo_planificacion;


// ---- Estructura administrativa del Job ----
typedef struct {
    int jid;
    t_estado_job estado;
    t_contexto_ejecucion contexto;
    uint64_t exec_start_ms;
    int fd_core_asignado;
    int quantum_restante;
    char* path_pseudocodigo;   // nombre del archivo de instrucciones del Job
    struct timeval timestamp_new;
    struct timeval timestamp_ready;
    struct timeval timestamp_admision;
    struct timeval timestamp_exec;
    uint64_t tiempo_total_ready_ms;   // acumulado: se suma al salir de READY
    uint32_t cantidad_syscalls;
    uint32_t cantidad_page_faults;
    uint32_t cantidad_transiciones_ready_exec;
    uint32_t tamano_max_memoria;
    uint32_t memoria_actual;
    uint32_t nro_pagina_fault; 
    double estimacion_rafaga;

} t_job;

// ---- Par [DireccionFisica; Tamaño] que manda el Core, uno por página ----
typedef struct {
    uint32_t direccion_fisica;
    uint32_t tamanio;
} t_direccion_fisica;


// Memoria del Job (a través de la Placa)
t_list* leer_direcciones_fisicas(t_buffer* buffer);
bool escribir_memoria_job(int jid, t_list* direcciones, void* datos);
bool leer_memoria_job(int jid, t_list* direcciones, void* destino);
void deslockear_paginas_job(int jid);

// ---- Colas por estado ----
extern t_list* cola_new;
extern t_list* cola_ready;
extern t_list* cola_blocked;

extern pthread_mutex_t mutex_cola_new;
extern pthread_mutex_t mutex_cola_ready;
extern pthread_mutex_t mutex_cola_blocked;

extern int quantum;

extern t_log* logger;

extern int fd_storage;

// Configuración de los Servicios (Loader, el Labeler y el Logger) 
extern char* path_datos;     
extern int retardo_loader; 
extern char* path_reportes;     

t_job* crear_job(char* path_pseudocodigo);
void bloquear_job(t_job* job, t_motivo_liberacion motivo);
void desbloquear_job(t_job* job);
void finalizar_job(t_job* job, char* motivo_fin);
void intentar_despachar(void);

t_job* buscar_job_por_jid(int jid);

// Arranca los Servicios 
void iniciar_servicios(void);

// Quantum
void lanzar_timer_quantum(int jid, int fd_core, int quantum_ms);
void detener_timer_quantum(int jid);
void destruir_timers_quantum(void);

#endif