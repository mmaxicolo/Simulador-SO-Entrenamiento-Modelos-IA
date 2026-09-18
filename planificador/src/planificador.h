#ifndef PLANIFICADOR_H_
#define PLANIFICADOR_H_

#include <stdint.h>
#include <pthread.h>
#include <commons/collections/list.h>
#include <commons/log.h>

// ---- Estados del Job (modelo de 5 estados) ----
typedef enum {
    JOB_NEW,
    JOB_READY,
    JOB_EXEC,
    JOB_BLOCKED,
    JOB_EXIT
} t_estado_job;


// ---- Contexto de ejecución: copia de los registros del Core ----
typedef struct {
    uint32_t PC;
    uint32_t P0, P1, P2, P3, P4, P5;
    uint32_t AX, BX, CX, DX;
    uint32_t E1, E2, E3;
} t_contexto_ejecucion;

// ---- Estructura administrativa del Job ----
typedef struct {
    int jid;
    t_estado_job estado;
    t_contexto_ejecucion contexto;
    int fd_core_asignado;
    char* path_pseudocodigo;   // nombre del archivo de instrucciones del Job
} t_job;

// ---- Colas por estado ----
extern t_list* cola_new;
extern t_list* cola_ready;
extern t_list* cola_blocked;

extern pthread_mutex_t mutex_cola_new;
extern pthread_mutex_t mutex_cola_ready;
extern pthread_mutex_t mutex_cola_blocked;

extern t_log* logger;

t_job* crear_job(char* path_pseudocodigo);
void bloquear_job(t_job* job, char* motivo_bloqueo);
void desbloquear_job(t_job* job);
void finalizar_job(t_job* job, char* motivo_fin);

#endif