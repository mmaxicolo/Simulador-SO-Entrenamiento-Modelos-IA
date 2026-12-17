#include <utils/protocol.h>
#include <sys/socket.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/select.h>
 #include <sys/time.h> 

char* nombre_modulo(op_code codigo) {
    switch (codigo) {
        case HANDSHAKE_PLANIFICADOR: return "PLANIFICADOR";
        case HANDSHAKE_CORE: return "CORE";
        case HANDSHAKE_PLACA: return "PLACA";
        case HANDSHAKE_STORAGE: return "STORAGE";
        case HANDSHAKE_OK: return "OK";
        case HANDSHAKE_ERROR: return "ERROR";
        default: return "DESCONOCIDO";
    }
}

int enviar_handshake(int socket, op_code codigo_modulo) {
    uint8_t codigo = (uint8_t)codigo_modulo;

    if (send(socket, &codigo, sizeof(uint8_t), 0) <= 0) {
        fprintf(stderr, "Handshake: no se pudo enviar el modulo %s\n",
                nombre_modulo(codigo_modulo));
        return -1;
    }

    // Timeout esperando el OK. El recv de abajo no tiene timeout propio:
    // si el otro modulo acepta la conexion pero nunca responde, el
    // cliente quedaba colgado para siempre sin decir una palabra.
    fd_set readable;
    struct timeval tv;
    FD_ZERO(&readable);
    FD_SET(socket, &readable);
    tv.tv_sec = 5;
    tv.tv_usec = 0;

    if (select(socket + 1, &readable, NULL, NULL, &tv) <= 0) {
        fprintf(stderr, "Handshake: timeout de 5s esperando la respuesta de %s\n",
                nombre_modulo(codigo_modulo));
        return -1;
    }

    uint8_t respuesta = 0;
    if (recv(socket, &respuesta, sizeof(uint8_t), MSG_WAITALL) <= 0) {
        fprintf(stderr, "Handshake: no se pudo leer la respuesta de %s (%s)\n",
                nombre_modulo(codigo_modulo), strerror(errno));
        return -1;
    }

    if (respuesta != HANDSHAKE_OK) {
        fprintf(stderr, "Handshake: respuesta inesperada %d de %s (se esperaba HANDSHAKE_OK)\n",
                respuesta, nombre_modulo(codigo_modulo));
        return -1;
    }

    return 0;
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

t_paquete* crear_paquete(op_code codigo_operacion) {
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = codigo_operacion;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->tamanio = 0;
    paquete->buffer->offset = 0;
    paquete->buffer->stream = NULL;
    return paquete;
}

void agregar_a_paquete(t_paquete* paquete, void* valor, uint32_t tamanio) {
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->tamanio + tamanio);
    memcpy(paquete->buffer->stream + paquete->buffer->tamanio, valor, tamanio);
    paquete->buffer->tamanio += tamanio;
}

void agregar_uint32_a_paquete(t_paquete* paquete, uint32_t valor) {
    agregar_a_paquete(paquete, &valor, sizeof(uint32_t));
}

void agregar_string_a_paquete(t_paquete* paquete, char* string) {
    agregar_uint32_a_paquete(paquete, strlen(string) + 1);
    agregar_a_paquete(paquete, string, strlen(string) + 1);
}

bool enviar_paquete(int socket, t_paquete* paquete) {
    uint32_t tamanio_contenido= paquete->buffer ? paquete->buffer->tamanio : 0;
    uint32_t total = sizeof(uint8_t) + sizeof(uint32_t) + tamanio_contenido;
    void* datos = malloc(total);
    uint32_t offset = 0;

    memcpy(datos + offset, &(paquete->codigo_operacion), sizeof(uint8_t));
    offset += sizeof(uint8_t);
    memcpy(datos + offset, &tamanio_contenido, sizeof(uint32_t));
    offset += sizeof(uint32_t);
    if (tamanio_contenido > 0)
        memcpy(datos + offset, paquete->buffer->stream, tamanio_contenido);

    uint32_t enviados = 0;
    while (enviados < total) {
        int n = send(socket, datos + enviados, total - enviados, 0);
        if (n <= 0){
            free(datos);
            return false;
        }
        enviados += n;
    }
    free(datos);
    return true;
}

t_paquete* recibir_paquete(int socket) {
    uint8_t op;
    if (recv(socket, &op, sizeof(uint8_t), MSG_WAITALL) <= 0)
        return NULL;

    uint32_t size;
    if (recv(socket, &size, sizeof(uint32_t), MSG_WAITALL) <= 0)
        return NULL;

    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = (op_code)op;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->tamanio = size;
    paquete->buffer->offset = 0;
    paquete->buffer->stream = malloc(size);

    uint32_t leidos = 0;
    while (leidos < size) {
        int n = recv(socket, paquete->buffer->stream + leidos, size - leidos, 0);
        if (n <= 0) break;
        leidos += n;
    }
    if (leidos < size) {      
        destruir_paquete(paquete);
        return NULL;
    }
    return paquete;
}

void destruir_paquete(t_paquete* paquete) {
    if (paquete == NULL) { return; }  
    free(paquete->buffer->stream);
    free(paquete->buffer);
    free(paquete);
}

uint32_t buffer_leer_uint32(t_buffer* buffer) {
    uint32_t valor = 0;

    if (buffer->offset + sizeof(uint32_t) <= buffer->tamanio) {
        memcpy(&valor, buffer->stream + buffer->offset, sizeof(uint32_t));
        buffer->offset += sizeof(uint32_t);
    }

    return valor;
}

void buffer_leer_bytes(t_buffer* buffer, void* destino, uint32_t tamanio) {
    if (buffer->offset + tamanio <= buffer->tamanio) {
        memcpy(destino, buffer->stream + buffer->offset, tamanio);
        buffer->offset += tamanio;
    }
}

char* buffer_leer_string(t_buffer* buffer) {
    uint32_t largo = buffer_leer_uint32(buffer);

    if (largo == 0 || buffer->offset + largo > buffer->tamanio) {
        return NULL;
    }

    char* string = malloc(largo);
    memcpy(string, buffer->stream + buffer->offset, largo);
    buffer->offset += largo;
    return string;
}

// Helpers base para no repetir lectura de uint32_t
void buffer_deserializar_un_uint32(t_buffer* buffer, uint32_t* a){
    *a = buffer_leer_uint32(buffer);
}
void buffer_deserializar_dos_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b){
    *a = buffer_leer_uint32(buffer);
    *b = buffer_leer_uint32(buffer);
}
void buffer_deserializar_tres_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b, uint32_t* c){
    *a = buffer_leer_uint32(buffer);
    *b = buffer_leer_uint32(buffer);
    *c = buffer_leer_uint32(buffer);
}

// Helpers específicos y declarativos de protocolo para Placa
void buffer_deserializar_crear_job(t_buffer* buffer, uint32_t* jid, char** nombre_archivo){
    *jid = buffer_leer_uint32(buffer);
    *nombre_archivo = buffer_leer_string(buffer);
}
void buffer_deserializar_obtener_instruccion(t_buffer* buffer, uint32_t* jid, uint32_t* pc){
    buffer_deserializar_dos_uint32(buffer, jid, pc);
}
void buffer_deserializar_finalizar_job(t_buffer* buffer, uint32_t* jid){
    buffer_deserializar_un_uint32(buffer, jid);
}
void buffer_deserializar_deslockear(t_buffer* buffer, uint32_t* jid){
    buffer_deserializar_un_uint32(buffer, jid);
}
void buffer_deserializar_alloc(t_buffer* buffer, uint32_t* jid, uint32_t* tamanio){
    buffer_deserializar_dos_uint32(buffer, jid, tamanio);
}
void buffer_deserializar_free(t_buffer* buffer, uint32_t* jid, uint32_t* dir_logica){
    buffer_deserializar_dos_uint32(buffer, jid, dir_logica);
}
void buffer_deserializar_pagina(t_buffer* buffer, uint32_t* jid, uint32_t* nro_pagina){
    buffer_deserializar_dos_uint32(buffer, jid, nro_pagina);
}
void buffer_deserializar_leer_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio){
    buffer_deserializar_tres_uint32(buffer, jid, dir_fisica, tamanio);
}
void buffer_deserializar_escribir_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio, void** datos){
    buffer_deserializar_tres_uint32(buffer, jid, dir_fisica, tamanio);
    *datos = malloc(*tamanio);
    buffer_leer_bytes(buffer, *datos, *tamanio);
}

// Helpers específicos y declarativos de protocolo para Storage
void buffer_deserializar_guardar_checkpoint(t_buffer* buffer, char** nombre, uint32_t* tamanio, void** datos){
    *nombre = buffer_leer_string(buffer);
    buffer_deserializar_un_uint32(buffer, tamanio);
    *datos = malloc(*tamanio);
    buffer_leer_bytes(buffer, *datos, *tamanio);
}

// ---- Check 3: contexto de ejecución y rangos de memoria ----

// Formato t_contexto_job: { JID, t_contexto_ejecucion registros }
void buffer_deserializar_contexto_job(t_buffer* buffer, t_contexto_ejecucion* contexto) {
    uint32_t jid = buffer_leer_uint32(buffer);
    buffer_leer_bytes(buffer, contexto, sizeof(t_contexto_ejecucion));
    contexto->JID = jid;
}

// Formato t_contexto_ejecucion: solo los registros
void buffer_deserializar_contexto_ejecucion(t_buffer* buffer, t_contexto_ejecucion* contexto) {
    buffer_leer_bytes(buffer, contexto, sizeof(t_contexto_ejecucion));
}

// Detecta el formato por el tamaño del buffer.
//60 bytes -> el Core mandó solo los registros (t_contexto_ejecucion)
// 64 bytes -> el Core mandó JID + registros (t_contexto_job)


// Lista de pares [DireccionFisica; Tamaño]
t_list* buffer_deserializar_bloques(t_buffer* buffer) {
    t_list* bloques = list_create();
    uint32_t cantidad = buffer_leer_uint32(buffer);
    for (uint32_t i = 0; i < cantidad; i++) {
        t_bloque_memoria* bloque = malloc(sizeof(t_bloque_memoria));
        bloque->direccion_fisica = buffer_leer_uint32(buffer);
        bloque->tamanio = buffer_leer_uint32(buffer);
        list_add(bloques, bloque);
    }
    return bloques;
}

bool buffer_deserializar_page_fault(t_buffer* buffer,
                                    t_contexto_ejecucion* contexto,
                                    uint32_t* nro_pagina,
                                    bool* tiene_jid,
                                    uint32_t tamanio_con_jid) {
    uint32_t tamanio_sin_jid = sizeof(t_contexto_ejecucion);

    if (buffer->tamanio != tamanio_sin_jid + sizeof(uint32_t) &&
        buffer->tamanio != tamanio_con_jid + sizeof(uint32_t)) {
        return false;
    }

    uint32_t tamanio_contexto = buffer->tamanio - sizeof(uint32_t);

    if (tamanio_contexto == tamanio_con_jid) {
        uint32_t jid = buffer_leer_uint32(buffer);
        buffer_leer_bytes(buffer, contexto, sizeof(t_contexto_ejecucion));
        contexto->JID = jid;
        *tiene_jid = true;
    } else {
        buffer_leer_bytes(buffer, contexto, sizeof(t_contexto_ejecucion));
        *tiene_jid = false;
    }

    *nro_pagina = buffer_leer_uint32(buffer);
    return true;
}

void responder_codigo(int socket_cliente, op_code codigo){
    t_paquete* respuesta = crear_paquete(codigo);
    enviar_paquete(socket_cliente, respuesta);
    destruir_paquete(respuesta);   
}
void responder_instruccion(int socket_cliente, const char* instruccion){
    t_paquete* respuesta = crear_paquete(PLACA_OK);
    agregar_string_a_paquete(respuesta, (char*)instruccion);
    enviar_paquete(socket_cliente, respuesta);
    destruir_paquete(respuesta);
}
void responder_uint32(int socket_cliente, op_code codigo, uint32_t valor){
    t_paquete* respuesta = crear_paquete(codigo);
    agregar_uint32_a_paquete(respuesta, valor);
    enviar_paquete(socket_cliente, respuesta);
    destruir_paquete(respuesta);
}
void responder_bytes(int socket_cliente, void* datos, uint32_t tamanio){
    t_paquete* respuesta = crear_paquete(PLACA_OK);
    agregar_a_paquete(respuesta, datos, tamanio);
    enviar_paquete(socket_cliente, respuesta);
    destruir_paquete(respuesta);
}