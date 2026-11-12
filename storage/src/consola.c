#include "consola.h"
#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <commons/string.h>
#include <readline/readline.h>
#include <readline/history.h>

static void cmd_write(char** tokens) {
    if (tokens[1] == NULL || tokens[2] == NULL) {
        printf("Uso: WRITE <CheckpointName> <hexaContent>\n");
        return;
    }

    char* nombre = tokens[1];
    char* hex_str = tokens[2];
    size_t hex_len = strlen(hex_str);

    if (hex_len == 0 || hex_len % 2 != 0 || hex_len > 40) {
        printf("Error: <hexaContent> debe tener longitud par y hasta 20 bytes (40 caracteres hex).\n");
        return;
    }

    uint32_t cant_bytes = (uint32_t)(hex_len / 2);
    uint8_t* buffer = malloc(cant_bytes);

    for (uint32_t i = 0; i < cant_bytes; i++) {
        if (!isxdigit((unsigned char)hex_str[i * 2]) || !isxdigit((unsigned char)hex_str[i * 2 + 1])) {
            printf("Error: Caracter hexadecimal invalido en '%s'.\n", hex_str);
            free(buffer);
            return;
        }
        unsigned int byte_val = 0;
        sscanf(&hex_str[i * 2], "%2x", &byte_val);
        buffer[i] = (uint8_t)byte_val;
    }

    if (fs_guardar_checkpoint(nombre, buffer, cant_bytes)) {
        printf("Checkpoint '%s' guardado (%u bytes).\n", nombre, cant_bytes);
    } else {
        printf("Error al guardar el Checkpoint '%s'.\n", nombre);
    }

    free(buffer);
}

static void cmd_cat(char** tokens) {
    if (tokens[1] == NULL || tokens[2] == NULL) {
        printf("Uso: CAT <CheckpointName> <cantBytes>\n");
        return;
    }

    char* endptr = NULL;
    long cant_raw = strtol(tokens[2], &endptr, 10);
    if (*endptr != '\0' || cant_raw < 0) {
        printf("Error: <cantBytes> debe ser un entero mayor o igual a 0.\n");
        return;
    }

    void* datos = NULL;
    uint32_t leidos = 0;

    if (!fs_leer_checkpoint(tokens[1], (uint32_t)cant_raw, &datos, &leidos)) {
        printf("Error: No se encontro el Checkpoint '%s'.\n", tokens[1]);
        return;
    }

    printf("Contenido de '%s' (%u bytes en hexa):\n", tokens[1], leidos);
    uint8_t* bytes = (uint8_t*)datos;
    for (uint32_t i = 0; i < leidos; i++) {
        printf("%02X ", bytes[i]);
        if ((i + 1) % 16 == 0) printf("\n");
    }
    if (leidos % 16 != 0 || leidos == 0) printf("\n");

    free(datos);
}

void* consola_interactiva(void* arg) {
    (void)arg;

    printf("\n=== Consola de STORAGE iniciada ===\n");
    printf("Comandos disponibles: INFO, LS, CAT, WRITE, RM, CLEAR, EXIT\n\n");

    while (1) {
        char* linea = readline("STORAGE> ");
        if (linea == NULL) {
            break; // EOF (Ctrl+D)
        }

        string_trim(&linea);

        if (strlen(linea) > 0) {
            add_history(linea);

            char** tokens = string_split(linea, " ");
            char* cmd = tokens[0];

            if (strcasecmp(cmd, "INFO") == 0) {
                fs_cmd_info();
            } else if (strcasecmp(cmd, "LS") == 0) {
                fs_cmd_ls();
            } else if (strcasecmp(cmd, "CAT") == 0) {
                cmd_cat(tokens);
            } else if (strcasecmp(cmd, "WRITE") == 0) {
                cmd_write(tokens);
            } else if (strcasecmp(cmd, "RM") == 0) {
                if (tokens[1] == NULL) {
                    printf("Uso: RM <CheckpointName>\n");
                } else if (fs_eliminar_checkpoint(tokens[1], NULL)) {
                    printf("Checkpoint '%s' eliminado correctamente.\n", tokens[1]);
                } else {
                    printf("Error: No se encontro el Checkpoint '%s'.\n", tokens[1]);
                }
            } else if (strcasecmp(cmd, "CLEAR") == 0) {
                printf("\e[1;1H\e[2J");
            } else if (strcasecmp(cmd, "EXIT") == 0) {
                string_array_destroy(tokens);
                free(linea);
                printf("Saliendo de la consola...\n");
                break;
            } else {
                printf("Comando no reconocido: '%s'. Comandos validos: INFO, LS, CAT, WRITE, RM, CLEAR, EXIT\n", cmd);
            }

            string_array_destroy(tokens);
        }

        free(linea);
    }

    return NULL;
}
