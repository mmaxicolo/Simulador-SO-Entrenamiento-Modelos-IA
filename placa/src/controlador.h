#ifndef CONTROLADOR_H_
#define CONTROLADOR_H_
#include <utils/protocol.h>

#include <stdint.h>
#include <commons/log.h>

typedef struct {
    int fd_cliente;
    t_log* logger;
    char* path_instrucciones;
    int retardo_memoria;
    op_code modulo_conectado;
} t_procesar_conexion_args;

void procesar_operacion(t_paquete* paquete, t_procesar_conexion_args* ctx);

#endif