#include "consola.h"
#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <commons/string.h>
#include <readline/readline.h>
#include <readline/history.h>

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
                // Lo implementaremos en el próximo paso
                printf("CAT aun no implementado\n");
            } else if (strcasecmp(cmd, "WRITE") == 0) {
                // Lo implementaremos en el próximo paso
                printf("WRITE aun no implementado\n");
            } else if (strcasecmp(cmd, "RM") == 0) {
                // Lo implementaremos en el próximo paso
                printf("RM aun no implementado\n");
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
