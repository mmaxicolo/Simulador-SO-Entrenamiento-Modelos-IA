#include <utils/conexiones.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>


int main(int argc, char* argv[]) {

    if ( argc < 3){
        fprintf(stderr,"Uso: %s [archivo.config]\n", argv[0]);
        return 1;
    }

    char nombre_log[64];
    snprintf(nombre_log, sizeof(nombre_log), "core_%s.log", argv[2]);

    
    
    t_config* config = cargar_config(argv[1]);
    t_log* logger = iniciar_logger(nombre_log, "CORE", config);

    return 0;
}
