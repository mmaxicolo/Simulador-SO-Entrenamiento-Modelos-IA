#include <utils/conexiones.h>
#include <utils/protocol.h>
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

    char* ip_planificador = config_get_string_value(config, "IP_PLANIFICADOR");
    char* puerto_planificador = config_get_string_value(config, "PUERTO_PLANIFICADOR");
    char* ip_placa = config_get_string_value(config, "IP_PLACA");
    char* puerto_placa = config_get_string_value(config, "PUERTO_PLACA");

    //conexion a planificador y placa
    int fd_planificador = crear_conexion(ip_planificador, puerto_planificador);
    if (enviar_handshake(fd_planificador, HANDSHAKE_CORE) == 0) {
        log_info(logger, "## Conectado a Planificador exitosamente");
        t_paquete* paquete = crear_paquete(MENSAJE);
        agregar_string_a_paquete(paquete, "Core conectado al planificador");
        enviar_paquete(fd_planificador, paquete);
        destruir_paquete(paquete);
    }

    int fd_placa = crear_conexion(ip_placa, puerto_placa);
    if (enviar_handshake(fd_placa, HANDSHAKE_CORE) == 0) {
        log_info(logger, "## Conectado a Placa exitosamente");
        t_paquete* paquete = crear_paquete(MENSAJE);
        agregar_string_a_paquete(paquete, "Core conectado a la placa");
        enviar_paquete(fd_placa, paquete);
        destruir_paquete(paquete);
    }

    while(1){
        t_paquete* paquete = recibir_paquete(fd_planificador);
        if (paquete == NULL) break;
        destruir_paquete(paquete);
    }
    return 0;
}
