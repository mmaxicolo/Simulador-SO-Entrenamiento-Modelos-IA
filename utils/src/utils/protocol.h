#ifndef UTILS_PROTOCOLO_H_
#define UTILS_PROTOCOLO_H_

#include <stdint.h>

typedef enum {
    HANDSHAKE_PLANIFICADOR = 1,
    HANDSHAKE_CORE,
    HANDSHAKE_OK,
    HANDSHAKE_ERROR,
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
    SOLICITA_INSTRUCCION,
    LEER_MEMORIA,
    INICIAR_JOB,
    SOLICITA_MARCO,
    ESCRIBIR_MEMORIA,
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

typedef struct {
    uint32_t PC;
    uint32_t AX;
    uint32_t BX;
    uint32_t CX;
    uint32_t DX;
    uint32_t E1;
    uint32_t E2;
    uint32_t E3;
    uint32_t P0;
    uint32_t P1;
    uint32_t P2;
    uint32_t P3;
    uint32_t P4;
    uint32_t P5;
} t_registros_cpu;

// Contexto de ejecución que viaja entre Planificador y Core
typedef struct {
    uint32_t JID;               // Job ID 
    t_registros_cpu registros; // Contenedor de PC y registros
} t_contexto_ejecucion;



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
void enviar_paquete(int socket, t_paquete* paquete);
t_paquete* recibir_paquete(int socket_cliente);

// LECTURA PAQUETES
void buffer_leer_bytes(t_buffer* buffer, void* destino, uint32_t tamanio);
uint32_t buffer_leer_uint32(t_buffer* buffer);
char* buffer_leer_string(t_buffer* buffer);

// PAQUETES PLACA
void buffer_deserializar_crear_job(t_buffer* buffer, uint32_t* jid, char** nombre_archivo);
void buffer_deserializar_obtener_instruccion(t_buffer* buffer, uint32_t* jid, uint32_t* pc);
void buffer_deserializar_finalizar_job(t_buffer* buffer, uint32_t* jid);

// RESPUESTAS PLACA
void responder_codigo(int socket_cliente, op_code codigo);
void responder_instruccion(int socket_cliente, const char* instruccion);

#endif