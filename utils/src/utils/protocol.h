#ifndef UTILS_PROTOCOLO_H_
#define UTILS_PROTOCOLO_H_

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    HANDSHAKE_PLANIFICADOR = 1,
    HANDSHAKE_CORE,
    HANDSHAKE_OK,
    HANDSHAKE_ERROR,
    HANDSHAKE_PLACA = 5,
    HANDSHAKE_STORAGE = 6,
    MENSAJE = 10,
    PLACA_CREAR_JOB = 20,
    PLACA_OBTENER_INSTRUCCION,
    PLACA_FINALIZAR_JOB,
    PLACA_OK,
    PLACA_ERROR,
    DESPACHO_JOB = 30,
    CORE_LIBERADO,
    INTERRRUPCION_QUANTUM,
    SYSCALL_INIT_JOB,
    SYSCALL_EXIT,
    SYSCALL_IO,
    SYSCALL_DUMP_MEMORY,
    LEER_PAGINA,
    LEER_MEMORIA,
    SOLICITA_MARCO,
    ESCRIBIR_MEMORIA,

     // ---- Check 3: Core -> Planificador ----
    SYSCALL_ALLOC = 50,
    SYSCALL_FREE,
    SYSCALL_LOAD_BATCH,
    SYSCALL_LABEL,
    SYSCALL_REPORT,
    SYSCALL_SAVE_CHECKPOINT,
    SYSCALL_LOAD_CHECKPOINT,
    SYSCALL_DELETE_CHECKPOINT,
    PAGE_FAULT,

    // ---- Check 3: Planificador -> Placa ----
    PLACA_ALLOC = 70,
    PLACA_FREE,
    PLACA_CARGAR_PAGINA,
    PLACA_LEER_BYTES,
    PLACA_ESCRIBIR_BYTES,
    PLACA_DESLOCKEAR,
    
    MARCO,
    DESLOCKEAR_PAGINAS,
    ALLOC,
} op_code;

typedef struct {
    uint32_t tamanio;
    uint32_t offset;
    void* stream;
} t_buffer;

typedef struct {
    op_code codigo_operacion;
    t_buffer* buffer;
} t_paquete;

char* nombre_modulo(op_code codigo);

// PROTOCOLOS COMUNICACION (HANDSHAKES)
int enviar_handshake(int socket, op_code codigo_modulo);
op_code recibir_handshake(int socket_cliente);

// OPERACIONES PAQUETES
t_paquete* crear_paquete(op_code codigo_operacion);
void agregar_a_paquete(t_paquete* paquete, void* valor, uint32_t tamanio); 
void agregar_uint32_a_paquete(t_paquete* paquete, uint32_t valor);
void agregar_string_a_paquete(t_paquete* paquete, char* valor);
void destruir_paquete(t_paquete* paquete);
bool enviar_paquete(int socket, t_paquete* paquete);
t_paquete* recibir_paquete(int socket_cliente);

// LECTURA PAQUETES
void buffer_leer_bytes(t_buffer* buffer, void* destino, uint32_t tamanio);
uint32_t buffer_leer_uint32(t_buffer* buffer);
char* buffer_leer_string(t_buffer* buffer);

// PAQUETES PLACA (Helpers genéricos y declarativos)
void buffer_deserializar_un_uint32(t_buffer* buffer, uint32_t* a);
void buffer_deserializar_dos_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b);
void buffer_deserializar_tres_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b, uint32_t* c);

void buffer_deserializar_crear_job(t_buffer* buffer, uint32_t* jid, char** nombre_archivo);
void buffer_deserializar_obtener_instruccion(t_buffer* buffer, uint32_t* jid, uint32_t* pc);
void buffer_deserializar_finalizar_job(t_buffer* buffer, uint32_t* jid);
void buffer_deserializar_deslockear(t_buffer* buffer, uint32_t* jid);
void buffer_deserializar_alloc(t_buffer* buffer, uint32_t* jid, uint32_t* tamanio);
void buffer_deserializar_free(t_buffer* buffer, uint32_t* jid, uint32_t* dir_logica);
void buffer_deserializar_pagina(t_buffer* buffer, uint32_t* jid, uint32_t* nro_pagina);
void buffer_deserializar_leer_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio);
void buffer_deserializar_escribir_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio, void** datos);

// RESPUESTAS PLACA
void responder_codigo(int socket_cliente, op_code codigo);
void responder_instruccion(int socket_cliente, const char* instruccion);
void responder_uint32(int socket_cliente, op_code codigo, uint32_t valor);
void responder_bytes(int socket_cliente, void* datos, uint32_t tamanio);

#endif