#ifndef UTILS_PROTOCOLO_H_
#define UTILS_PROTOCOLO_H_

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <commons/collections/list.h>
#include <utils/contexto_ejecucion.h>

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
    SOLICITAR_TAM_PAGINA,   // Core -> Placa: pide el tamaño de página (la Placa es su dueña)

    // ---- Check 4: Planificador <-> Storage ----
    STORAGE_GUARDAR_CHECKPOINT = 90,
    STORAGE_CARGAR_CHECKPOINT,
    STORAGE_ELIMINAR_CHECKPOINT,
    STORAGE_OK,
    STORAGE_ERROR,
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
    uint32_t direccion_fisica;
    uint32_t tamanio;
} t_bloque_memoria;

typedef struct {
    uint32_t jid;
    t_contexto_ejecucion contexto;
} t_contexto_con_jid;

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

void buffer_deserializar_un_uint32(t_buffer* buffer, uint32_t* a);
void buffer_deserializar_dos_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b);
void buffer_deserializar_tres_uint32(t_buffer* buffer, uint32_t* a, uint32_t* b, uint32_t* c);

// PAQUETES PLACA (Helpers genéricos y declarativos)
void buffer_deserializar_crear_job(t_buffer* buffer, uint32_t* jid, char** nombre_archivo);
void buffer_deserializar_obtener_instruccion(t_buffer* buffer, uint32_t* jid, uint32_t* pc);
void buffer_deserializar_finalizar_job(t_buffer* buffer, uint32_t* jid);
void buffer_deserializar_deslockear(t_buffer* buffer, uint32_t* jid);
void buffer_deserializar_alloc(t_buffer* buffer, uint32_t* jid, uint32_t* tamanio);
void buffer_deserializar_free(t_buffer* buffer, uint32_t* jid, uint32_t* dir_logica);
void buffer_deserializar_pagina(t_buffer* buffer, uint32_t* jid, uint32_t* nro_pagina);
void buffer_deserializar_leer_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio);
void buffer_deserializar_escribir_bytes(t_buffer* buffer, uint32_t* jid, uint32_t* dir_fisica, uint32_t* tamanio, void** datos);

// PAQUETES STORAGE (Helpers genéricos y declarativos)
void buffer_deserializar_guardar_checkpoint(t_buffer* buffer, char** nombre, uint32_t* tamanio, void** datos);

// ---- Check 3: contexto de ejecución y rangos de memoria ----

// El Core devuelve el contexto de ejecución de dos formas distintas:
//   - CORE_LIBERADO           -> solo t_contexto_ejecucion (56 bytes: los registros)
//   - PAGE_FAULT / LOAD_BATCH -> t_contexto_job (60 bytes: JID + los registros)
// Estos dos helpers dejan el formato explícito en el código que los usa.
void buffer_deserializar_contexto_job(t_buffer* buffer, t_contexto_ejecucion* contexto);
void buffer_deserializar_contexto_ejecucion(t_buffer* buffer, t_contexto_ejecucion* contexto);

// Deserializa el contexto detectando el formato por el tamaño del buffer.
// Resuelve que el Core mande PAGE_FAULT con y sin el JID adelante:
//   - 60 bytes -> formato t_contexto_ejecucion (sin JID)
//   - 64 bytes -> formato t_contexto_job (con JID)
// Si el tamaño no corresponde a ninguno de los dos, no toca el contexto y
// devuelve false, para que el llamador lo trate como un paquete corrupto.
bool buffer_deserializar_page_fault(t_buffer* buffer, t_contexto_ejecucion* contexto, uint32_t* nro_pagina, bool* tiene_jid, uint32_t tamanio_con_jid);
// Lista de pares [DireccionFisica; Tamaño] que manda el Core.
// Devuelve una t_list de t_bloque_memoria* (cada uno malloc'd).
// El que llama la libera con list_destroy_and_destroy_elements(lista, free).
t_list* buffer_deserializar_bloques(t_buffer* buffer);

// RESPUESTAS PLACA
void responder_codigo(int socket_cliente, op_code codigo);
void responder_instruccion(int socket_cliente, const char* instruccion);
void responder_uint32(int socket_cliente, op_code codigo, uint32_t valor);
void responder_bytes(int socket_cliente, void* datos, uint32_t tamanio);

#endif