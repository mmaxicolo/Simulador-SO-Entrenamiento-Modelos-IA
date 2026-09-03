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
    
    t_config* config = cargar_config(argv[1]);
    t_log* logger = iniciar_logger("planificador.log", "PLANIFICADOR", config);
    return 0;
}
