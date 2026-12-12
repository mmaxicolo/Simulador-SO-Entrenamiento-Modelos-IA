#include "consola.h"
#include "memoria_datos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <commons/string.h>
#include <readline/readline.h>
#include <readline/history.h>

extern int rl_catch_signals;

void consola_cmd_info(void) {
    memoria_datos_cmd_info();
}

void consola_cmd_tls(void) {
    memoria_datos_cmd_tls();
}

void* consola_interactiva(void* arg) {
    (void)arg; // Evita warning de parámetro no usado
    rl_catch_signals = 0;

    printf("\n=== Consola de PLACA iniciada ===\n");
    printf("Comandos disponibles: INFO, TLS, CLEAR, EXIT\n\n");

    while (1) {
        char* linea = readline("PLACA> ");
        if (linea == NULL) {
            break; // EOF (Ctrl+D)
        }

        string_trim(&linea);

        if (strlen(linea) > 0) {
            add_history(linea);

            if (strcasecmp(linea, "INFO") == 0) {
                consola_cmd_info();
            } else if (strcasecmp(linea, "TLS") == 0) {
                consola_cmd_tls();
            } else if (strcasecmp(linea, "CLEAR") == 0) {
                printf("\e[1;1H\e[2J"); // Limpia pantalla
            } else if (strcasecmp(linea, "EXIT") == 0) {
                free(linea);
                printf("Saliendo de la consola...\n");
                break;
            } else {
                printf("Comando no reconocido: '%s'. Comandos válidos: INFO, TLS, CLEAR, EXIT\n", linea);
            }
        }

        free(linea);
    }

    return NULL;
}
