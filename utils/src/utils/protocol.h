#ifndef UTILS_PROTOCOLO_H_
#define UTILS_PROTOCOLO_H_

#include <stdint.h>

typedef enum {
    HANDSHAKE_PLANIFICADOR = 1,
    HANDSHAKE_CORE,
    HANDSHAKE_OK,
    HANDSHAKE_ERROR
} op_code;

// Envía el código de identificación al conectarse
int enviar_handshake(int socket, op_code codigo_modulo);

// Recibe el código y devuelve qué módulo es
op_code recibir_handshake(int socket_cliente);

char* nombre_modulo(op_code codigo);

#endif