#ifndef UTILS_CONTEXTO_EJECUCION_H_
#define UTILS_CONTEXTO_EJECUCION_H_

#include <stdint.h>

typedef struct {
    uint32_t JID;
    uint32_t PC;
    uint32_t P0, P1, P2, P3, P4, P5;
    uint32_t AX, BX, CX, DX;
    uint32_t E1, E2, E3;
} t_contexto_ejecucion;

#endif