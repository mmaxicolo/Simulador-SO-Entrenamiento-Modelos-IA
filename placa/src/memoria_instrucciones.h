#ifndef MEMORIA_INSTRUCCIONES_H_
#define MEMORIA_INSTRUCCIONES_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/log.h>

typedef struct {
    uint32_t jid;
    char** instrucciones;
    uint32_t cantidad;
} t_job_instrucciones;



void memoria_instrucciones_init(t_log* logger);

void memoria_instrucciones_destroy(t_log* logger);

bool crear_job(uint32_t jid, char* nombrearchivo, char* path_base);

char * obtener_instruccion(uint32_t jid, uint32_t pc);

void finalizar_job(uint32_t jid);

#endif