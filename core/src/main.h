#include <sys/socket.h>
#include <string.h>
#include <utils/conexiones.h>
#include <utils/protocol.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <instrucciones.h>
#include <utils/contexto_ejecucion.h>

//typedef struct {
//    uint32_t dir_fisica;
//    uint32_t tamanio;
//} t_bloque_memoria;

// Contexto de ejecución que viaja entre Planificador y Core
typedef struct {
    uint32_t JID;               // Job ID 
    t_contexto_ejecucion registros; // Contenedor de PC y registros
} t_contexto_job;

t_list* traducir_rango_memoria(int fd_placa, int fd_planificador, t_contexto_job* contexto, uint32_t dir_logica, uint32_t tamanio_total, uint32_t tamanio_pagina, t_log* logger);
t_list* traducir_rango_memoria(int fd_placa, int fd_planificador, t_contexto_job* contexto, uint32_t dir_logica, uint32_t tamanio_total, uint32_t tamanio_pagina, t_log* logger){
    t_list* bloques = list_create();
    uint32_t bytes_restantes = tamanio_total;
    uint32_t dir_actual = dir_logica;

    while (bytes_restantes > 0) {
        uint32_t nro_pagina = dir_actual / tamanio_pagina;
        uint32_t desplazamiento = dir_actual % tamanio_pagina;

        // Cuántos bytes caben en la página actual antes del límite
        uint32_t bytes_en_esta_pagina = tamanio_pagina - desplazamiento;
        if (bytes_en_esta_pagina > bytes_restantes) {
            bytes_en_esta_pagina = bytes_restantes;
        }

        // 1. Pedir marco a la Placa (la página quedará lockeada si está presente)
        t_paquete* paquete = crear_paquete(SOLICITA_MARCO);
        agregar_uint32_a_paquete(paquete, contexto->JID);
        agregar_uint32_a_paquete(paquete, nro_pagina);
        enviar_paquete(fd_placa, paquete);
        destruir_paquete(paquete);

        t_paquete* respuesta = recibir_paquete(fd_placa);
        if (respuesta == NULL) {
            log_error(logger, "Error de comunicación con la Placa en traducción de rango");
            list_destroy_and_destroy_elements(bloques, free);
            return NULL;
        }

        // 2. Si ocurre Page Fault en cualquiera de las páginas del rango
        if (respuesta->codigo_operacion == PAGE_FAULT) {
            destruir_paquete(respuesta);
            log_info(logger, "## JID: %u - Page Fault - Página: %u", contexto->JID, nro_pagina);

            // Deslockear páginas que se hayan llegado a lockear en este intento
            t_paquete* deslock = crear_paquete(DESLOCKEAR_PAGINAS);
            agregar_uint32_a_paquete(deslock, contexto->JID);
            enviar_paquete(fd_placa, deslock);
            destruir_paquete(deslock);

            // Notificar Page Fault al Planificador (sin tocar el PC)
            t_paquete* paquete_pf = crear_paquete(PAGE_FAULT);
            agregar_a_paquete(paquete_pf, contexto, sizeof(t_contexto_job));
            agregar_uint32_a_paquete(paquete_pf, nro_pagina);
            enviar_paquete(fd_planificador, paquete_pf);
            destruir_paquete(paquete_pf);

            list_destroy_and_destroy_elements(bloques, free);
            return NULL;
        }

        // 3. Página presente: calcular dirección física
        uint32_t marco = buffer_leer_uint32(respuesta->buffer);
        destruir_paquete(respuesta);

        t_bloque_memoria* bloque = malloc(sizeof(t_bloque_memoria));
        bloque->direccion_fisica = (marco * tamanio_pagina) + desplazamiento;
        bloque->tamanio = bytes_en_esta_pagina;
        list_add(bloques, bloque); 

        // Avanzar a la siguiente página o fragmento
        dir_actual += bytes_en_esta_pagina;
        bytes_restantes -= bytes_en_esta_pagina;
    }

    return bloques;
}

t_contexto_job* deserializar_contexto(t_buffer* buffer);
t_contexto_job* deserializar_contexto(t_buffer* buffer) {
    t_contexto_job* contexto = malloc(sizeof(t_contexto_job));
    if (contexto == NULL) return NULL;

    // 1. Leer identificador
    contexto->JID = buffer_leer_uint32(buffer);
    buffer_leer_bytes(buffer, &contexto->registros, sizeof(t_contexto_ejecucion));

    return contexto;
}

t_instruccion_decodificada* decodificar_instruccion(char* linea);
t_instruccion_decodificada* decodificar_instruccion(char* linea) {
    t_instruccion_decodificada* decodificada = malloc(sizeof(t_instruccion_decodificada));
    
    // Separa la línea por espacios: parametros[0] es la operación
    decodificada->parametros = string_split(linea, " ");
    char* operacion = decodificada->parametros[0];

    if (strcmp(operacion, "NOOP") == 0) decodificada->tipo = INS_NOOP;
    else if (strcmp(operacion, "EXIT") == 0) decodificada->tipo = INS_EXIT;
    else if (strcmp(operacion, "SET") == 0) decodificada->tipo = INS_SET;
    else if (strcmp(operacion, "SUM") == 0) decodificada->tipo = INS_SUM;
    else if (strcmp(operacion, "SUB") == 0) decodificada->tipo = INS_SUB;
    else if (strcmp(operacion, "JNZ") == 0) decodificada->tipo = INS_JNZ;
    else if (strcmp(operacion, "FORWARD") == 0) decodificada->tipo = INS_FORWARD;
    else if (strcmp(operacion, "BACKWARD") == 0) decodificada->tipo = INS_BACKWARD;
    else if (strcmp(operacion, "UPDATE") == 0) decodificada->tipo = INS_UPDATE;
    else if (strcmp(operacion, "ALLOC") == 0) decodificada->tipo = INS_ALLOC;
    else if (strcmp(operacion, "FREE") == 0) decodificada->tipo = INS_FREE;
    else if (strcmp(operacion, "LOAD_BATCH") == 0) decodificada->tipo = INS_LOAD_BATCH;
    else if (strcmp(operacion, "LABEL") == 0) decodificada->tipo = INS_LABEL;
    else if (strcmp(operacion, "REPORT") == 0) decodificada->tipo = INS_REPORT;
    else if (strcmp(operacion, "SAVE_CHECKPOINT") == 0) decodificada->tipo = INS_SAVE_CHECKPOINT;
    else if (strcmp(operacion, "LOAD_CHECKPOINT") == 0) decodificada->tipo = INS_LOAD_CHECKPOINT;
    else if (strcmp(operacion, "DELETE_CHECKPOINT") == 0) decodificada->tipo = INS_DELETE_CHECKPOINT;
    else if (strcmp(operacion, "INIT_JOB") == 0) decodificada->tipo = INS_INIT_JOB;
    else decodificada->tipo = INS_DESCONOCIDA;

    return decodificada;
}


uint32_t* obtener_puntero_registro(t_contexto_job* contexto, char* nombre_reg) {
    if (strcmp(nombre_reg, "PC") == 0) return &(contexto->registros.PC);
    if (strcmp(nombre_reg, "AX") == 0) return &(contexto->registros.AX);
    if (strcmp(nombre_reg, "BX") == 0) return &(contexto->registros.BX);
    if (strcmp(nombre_reg, "CX") == 0) return &(contexto->registros.CX);
    if (strcmp(nombre_reg, "DX") == 0) return &(contexto->registros.DX);
    if (strcmp(nombre_reg, "E1") == 0) return &(contexto->registros.E1);
    if (strcmp(nombre_reg, "E2") == 0) return &(contexto->registros.E2);
    if (strcmp(nombre_reg, "E3") == 0) return &(contexto->registros.E3);
    if (strcmp(nombre_reg, "P0") == 0) return &(contexto->registros.P0);
    if (strcmp(nombre_reg, "P1") == 0) return &(contexto->registros.P1);
    if (strcmp(nombre_reg, "P2") == 0) return &(contexto->registros.P2);
    if (strcmp(nombre_reg, "P3") == 0) return &(contexto->registros.P3);
    if (strcmp(nombre_reg, "P4") == 0) return &(contexto->registros.P4);
    if (strcmp(nombre_reg, "P5") == 0) return &(contexto->registros.P5);
    return NULL;
}
bool requiere_traducir(t_tipo_instruccion tipo );
bool requiere_traducir(t_tipo_instruccion tipo ){
    switch (tipo)
    {
    case INS_FORWARD:
    case INS_BACKWARD:
    case INS_UPDATE:
    return true;
    default:
    return false;
    }
}

void escribir_memoria_placa(uint32_t fd_placa, uint32_t JID, uint32_t dir, uint32_t* resultado, t_log* logger);
void escribir_memoria_placa(uint32_t fd_placa, uint32_t JID, uint32_t dir, uint32_t* resultado, t_log* logger){

    t_paquete* paquete = crear_paquete(ESCRIBIR_MEMORIA);
    agregar_uint32_a_paquete(paquete,JID);
    agregar_uint32_a_paquete(paquete,dir);
    agregar_uint32_a_paquete(paquete,*resultado);

    enviar_paquete(fd_placa, paquete);
    destruir_paquete(paquete);

    t_paquete* respuesta = recibir_paquete(fd_placa);
    destruir_paquete(respuesta);

    log_info(logger, "## JID: %u - Acción: Escritura - Dirección Física: %u - Tamaño: %u",
             JID, dir, (uint32_t) sizeof(uint32_t));
    return;
}

uint32_t leer_memoria_placa(uint32_t fd_placa,uint32_t JID,uint32_t dir,t_log* logger);
uint32_t leer_memoria_placa(uint32_t fd_placa,uint32_t JID,uint32_t dir,t_log* logger){

    t_paquete* paquete = crear_paquete(LEER_MEMORIA);
    agregar_uint32_a_paquete(paquete,JID);
    agregar_uint32_a_paquete(paquete,dir);

    enviar_paquete(fd_placa, paquete);
    destruir_paquete(paquete);

    t_paquete* respuesta = recibir_paquete(fd_placa);
    if (respuesta == NULL) {
        log_error(logger, "Error al recibir respuesta de lectura de la Placa");
        return 0;
    }

    uint32_t direccion = buffer_leer_uint32(respuesta->buffer);
    destruir_paquete(respuesta);

    log_info(logger, "## JID: %u - Acción: Lectura - Dirección Física: %u - Tamaño: %u",
             JID, dir, (uint32_t) sizeof(uint32_t));

    return direccion;
}

/* ---------------------------------------------------------------------------
 * RECEPCIÓN UNIFICADA DE PAQUETES DEL PLANIFICADOR
 *
 * Por el socket del Core, el Planificador manda dos cosas distintas:
 *   1) la respuesta a las syscalls no bloqueantes (ALLOC, FREE, INIT_JOB)
 *   2) la interrupción de quantum, que envía el hilo del timer del Planificador
 *      en cualquier momento (puede caer justo mientras el Core espera la
 *      respuesta de un ALLOC).
 *
 * Si el Core tomara la interrupción como si fuera la respuesta, leería una
 * dirección lógica basura en el registro y además perdería el desalojo (nunca
 * devolvería el contexto => el Job queda en EXEC para siempre).
 *
 * Por eso la interrupción se guarda como PENDIENTE y se sigue leyendo hasta
 * encontrar la respuesta real; el Core la procesa en el Check Interrupt.
 * ------------------------------------------------------------------------- */

// Un paquete del Planificador que no era interrupción y todavía no se usó.
static t_paquete* paquete_en_espera = NULL;

// Devuelve el próximo paquete REAL del Planificador (respuesta a una syscall).
// Si lo que llega es una interrupción, la deja pendiente y sigue leyendo.
// Devuelve NULL si el Planificador se desconectó.
t_paquete* recibir_respuesta_del_planificador(int fd_planificador, bool* interrupcion_pendiente, t_log* logger) {
    if (paquete_en_espera != NULL) {
        t_paquete* paquete = paquete_en_espera;
        paquete_en_espera = NULL;
        return paquete;
    }

    while (true) {
        t_paquete* paquete = recibir_paquete(fd_planificador);
        if (paquete == NULL) {
            log_error(logger, "El Planificador se desconectó");
            return NULL;
        }

        if (paquete->codigo_operacion == INTERRRUPCION_QUANTUM) {
            *interrupcion_pendiente = true;
            destruir_paquete(paquete);
            continue;   // todavía no es la respuesta: seguimos esperando
        }

        return paquete;
    }
}
