#include "consola.h"
#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <commons/string.h>
#include <readline/readline.h>
#include <readline/history.h>

extern int rl_catch_signals;

// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

static bool es_hex_valido(const char* hex_str) {
    size_t hex_len = strlen(hex_str);

    if (hex_len == 0 || hex_len % 2 != 0 || hex_len > 40) {
        printf("Error: <hexaContent> debe tener longitud par y hasta 20 bytes (40 caracteres hex).\n");
        return false;
    }

    for (size_t i = 0; i < hex_len; i++) {
        if (!isxdigit((unsigned char)hex_str[i])) {
            printf("Error: Caracter hexadecimal invalido en '%s'.\n", hex_str);
            return false;
        }
    }

    return true;
}

static bool parsear_hex_a_bytes(const char* hex_str, uint8_t** out_bytes, uint32_t* out_len) {
    if (!es_hex_valido(hex_str)) {
        return false;
    }

    uint32_t cant_bytes = (uint32_t)(strlen(hex_str) / 2);
    uint8_t* buffer = malloc(cant_bytes);

    for (uint32_t i = 0; i < cant_bytes; i++) {
        unsigned int byte_val = 0;
        sscanf(&hex_str[i * 2], "%2x", &byte_val);
        buffer[i] = (uint8_t)byte_val;
    }

    *out_bytes = buffer;
    *out_len = cant_bytes;
    return true;
}

static bool parsear_entero_no_negativo(const char* str, uint32_t* out_val) {
    char* endptr = NULL;
    long cant_raw = strtol(str, &endptr, 10);
    if (*endptr != '\0' || cant_raw < 0) {
        return false;
    }
    *out_val = (uint32_t)cant_raw;
    return true;
}

static void imprimir_hexdump(const char* nombre, const void* datos, uint32_t leidos) {
    printf("Contenido de '%s' (%u bytes en hexa):\n", nombre, leidos);
    const uint8_t* bytes = (const uint8_t*)datos;

    for (uint32_t i = 0; i < leidos; i++) {
        printf("%02X ", bytes[i]);
        if ((i + 1) % 16 == 0) printf("\n");
    }
    if (leidos % 16 != 0 || leidos == 0) printf("\n");
}

static void cmd_write(char** tokens) {
    if (tokens[1] == NULL || tokens[2] == NULL) {
        printf("Uso: WRITE <CheckpointName> <hexaContent>\n");
        return;
    }

    uint8_t* buffer = NULL;
    uint32_t cant_bytes = 0;
    if (!parsear_hex_a_bytes(tokens[2], &buffer, &cant_bytes)) {
        return;
    }

    if (fs_guardar_checkpoint(tokens[1], buffer, cant_bytes)) {
        printf("Checkpoint '%s' guardado (%u bytes).\n", tokens[1], cant_bytes);
    } else {
        printf("Error al guardar el Checkpoint '%s'.\n", tokens[1]);
    }

    free(buffer);
}

static void cmd_cat(char** tokens) {
    if (tokens[1] == NULL || tokens[2] == NULL) {
        printf("Uso: CAT <CheckpointName> <cantBytes>\n");
        return;
    }

    uint32_t cant_bytes = 0;
    if (!parsear_entero_no_negativo(tokens[2], &cant_bytes)) {
        printf("Error: <cantBytes> debe ser un entero mayor o igual a 0.\n");
        return;
    }

    void* datos = NULL;
    uint32_t leidos = 0;
    if (!fs_leer_checkpoint(tokens[1], cant_bytes, &datos, &leidos)) {
        printf("Error: No se encontro el Checkpoint '%s'.\n", tokens[1]);
        return;
    }

    imprimir_hexdump(tokens[1], datos, leidos);
    free(datos);
}

static void cmd_rm(char** tokens) {
    if (tokens[1] == NULL) {
        printf("Uso: RM <CheckpointName>\n");
        return;
    }

    if (fs_eliminar_checkpoint(tokens[1], NULL)) {
        printf("Checkpoint '%s' eliminado correctamente.\n", tokens[1]);
    } else {
        printf("Error: No se encontro el Checkpoint '%s'.\n", tokens[1]);
    }
}

static void cmd_clear(void) {
    printf("\e[1;1H\e[2J");
}

static bool despachar_comando(char** tokens) {
    char* cmd = tokens[0];

    if (strcasecmp(cmd, "INFO") == 0)       fs_cmd_info();
    else if (strcasecmp(cmd, "LS") == 0)    fs_cmd_ls();
    else if (strcasecmp(cmd, "CAT") == 0)   cmd_cat(tokens);
    else if (strcasecmp(cmd, "WRITE") == 0) cmd_write(tokens);
    else if (strcasecmp(cmd, "RM") == 0)    cmd_rm(tokens);
    else if (strcasecmp(cmd, "CLEAR") == 0) cmd_clear();
    else if (strcasecmp(cmd, "EXIT") == 0) {
        printf("Saliendo de la consola...\n");
        return false;
    } else {
        printf("Comando no reconocido: '%s'. Comandos validos: INFO, LS, CAT, WRITE, RM, CLEAR, EXIT\n", cmd);
    }

    return true;
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

void* consola_interactiva(void* arg) {
    (void)arg;
    rl_catch_signals = 0;

    printf("\n=== Consola de STORAGE iniciada ===\n");
    printf("Comandos disponibles: INFO, LS, CAT, WRITE, RM, CLEAR, EXIT\n\n");

    bool seguir = true;
    while (seguir) {
        char* linea = readline("STORAGE> ");
        if (linea == NULL) break;

        string_trim(&linea);
        if (strlen(linea) > 0) {
            add_history(linea);
            char** tokens = string_split(linea, " ");
            seguir = despachar_comando(tokens);
            string_array_destroy(tokens);
        }

        free(linea);
    }

    return NULL;
}
