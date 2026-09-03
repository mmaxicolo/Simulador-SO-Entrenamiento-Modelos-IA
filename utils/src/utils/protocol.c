#include <utils/protocol.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdio.h>

int enviar_handshake(int socket, op_code codigo_modulo) {
    uint8_t codigo = (uint8_t)codigo_modulo;
    if (send(socket, &codigo, sizeof(uint8_t), 0) <= 0) {
        return -1;
    }

    uint8_t respuesta = 0;
    if (recv(socket, &respuesta, sizeof(uint8_t), MSG_WAITALL) <= 0) {
        return -1;
    }

    return (respuesta == HANDSHAKE_OK) ? 0 : -1;
}

op_code recibir_handshake(int socket_cliente) {
    uint8_t codigo = 0;
    if (recv(socket_cliente, &codigo, sizeof(uint8_t), MSG_WAITALL) <= 0) {
        return HANDSHAKE_ERROR;
    }

    uint8_t respuesta = HANDSHAKE_OK;
    send(socket_cliente, &respuesta, sizeof(uint8_t), 0);

    return (op_code)codigo;
}

char* nombre_modulo(op_code codigo) {
    switch (codigo) {
        case HANDSHAKE_PLANIFICADOR: return "PLANIFICADOR";
        case HANDSHAKE_CORE: return "CORE";
        default: return "DESCONOCIDO";
    }
}