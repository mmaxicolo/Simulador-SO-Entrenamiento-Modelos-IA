#ifndef UTILS_LOGS_H_
#define UTILS_LOGS_H_

#include <commons/log.h>
#include <commons/config.h>

t_log* iniciar_logger(char* archivo_log, char* nombre_programa, t_config* config);
t_config* cargar_config(char* path);
#endif

