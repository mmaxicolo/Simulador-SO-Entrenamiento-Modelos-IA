#include "logs.h"
#include <stdlib.h>
#include <stdio.h>

t_log* iniciar_logger(char* archivo_log, char* nombre_programa, t_config* config) {
    char* nivel_str = config_get_string_value(config, "LOG_LEVEL");
    t_log_level nivel = log_level_from_string(nivel_str);

    t_log* logger = log_create(archivo_log, nombre_programa, true, nivel);
    if (logger == NULL) {
        perror("Error al instanciar el logger");
        exit(EXIT_FAILURE);
    }
    return logger;
}


t_config* cargar_config(char* path) {
    t_config* config = config_create(path);
    if (config == NULL) {
        perror("No se pudo cargar el archivo de configuracion");
        exit(EXIT_FAILURE);
    }
    return config;
}