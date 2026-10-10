#include <math.h> //para el floor();
#include <utils/conexiones.h>
#include <utils/protocol.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>  
#include <commons/string.h>
#include <stdlib.h>
#include <main.h>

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

    // uint32_t tamanio_pagina = 0;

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
        //t_paquete* respuesta = recibir_paquete(fd_placa);
        //tamanio_pagina = buffer_leer_uint32(respuesta->buffer);
       // destruir_paquete(respuesta);
    }

    while(1){
        t_paquete* paquete = recibir_paquete(fd_planificador);
       
        if (paquete == NULL) {
            log_info(logger, "El Planificador se desconectó. Finalizando Core.");
            break;
        }
        if (paquete->codigo_operacion != DESPACHO_JOB) { destruir_paquete(paquete); continue; }
        // deserealizacion del paquete y guardado de datos en el registro de contexto
        t_contexto_job* contexto = deserializar_contexto(paquete->buffer);

        destruir_paquete(paquete);

        bool job_en_ejecucion = true;
        
        while(job_en_ejecucion){
            // -------------------------------      FETCH       ------------------------------- 
            // Envío datos a placa para identidicar la operacion
            t_paquete* solicita_instruccion = crear_paquete(PLACA_OBTENER_INSTRUCCION);                                      //creo el paquete que envio para pedir la instruccion
            agregar_uint32_a_paquete(solicita_instruccion,contexto->JID);                                               // agrego el JID del paquete para enviar a la placa
            agregar_uint32_a_paquete(solicita_instruccion,contexto->registros.PC);                                      // agrego el PC del paquete para enviar a la placa

            log_info(logger, "## JID: %d - FETCH - Program Counter: %d", contexto->JID, contexto->registros.PC);

            enviar_paquete(fd_placa,solicita_instruccion);                                                              //Envía la solicitud
            destruir_paquete(solicita_instruccion);                                                                     //Destruye de manera local la solicitud

            t_paquete* respuesta = recibir_paquete(fd_placa);

            if(respuesta == NULL){
                log_error(logger,"Error al recibir la instrucción desde la Placa");
                return EXIT_FAILURE;
            }
             // ---- NUEVO: la Placa no tiene instrucción para ese JID/PC ----
            if (respuesta->codigo_operacion != PLACA_OK) {
                log_error(logger, "## JID: %u - La Placa no devolvió instrucción para el PC %u",
                          contexto->JID, contexto->registros.PC);
                destruir_paquete(respuesta);

                // Se finaliza el Job para que el Planificador no quede esperando
                t_paquete* paquete = crear_paquete(SYSCALL_EXIT);
                agregar_uint32_a_paquete(paquete, contexto->JID);
                enviar_paquete(fd_planificador, paquete);
                destruir_paquete(paquete);
                free(contexto);
                break;      // sale del while(job_en_ejecucion) y espera otro Job
            }
            char* instruccion = buffer_leer_string(respuesta->buffer);                                                  //lee la instruccion a ejecutar
            destruir_paquete(respuesta);

            // -------------------------------      DECODE      -------------------------------
            t_instruccion_decodificada* decodificada = decodificar_instruccion(instruccion);                            //Interpreta que instruccion ejecutar

            bool hubo_page_fault = false;

            // uint32_t dir_fisica[3];

            // if(requiere_traducir(decodificada->tipo)){                                                                  //requiere traduccion de dir. lógica a dir. física.
            //     for(int i=1;i<=3;i++){
            //         uint32_t dir_logica = *obtener_puntero_registro(contexto, decodificada->parametros[i]);

            //         uint32_t nro_pagina     = floor(dir_logica / tamanio_pagina);
            //         uint32_t desplazamiento = dir_logica % tamanio_pagina;

            //         t_paquete* paquete = crear_paquete(SOLICITA_MARCO);
            //         agregar_uint32_a_paquete(paquete, contexto->JID);
            //         agregar_uint32_a_paquete(paquete, nro_pagina);
            //         enviar_paquete(fd_placa, paquete);
            //         destruir_paquete(paquete);

            //         t_paquete* respuesta = recibir_paquete(fd_placa);
            //         if(respuesta == NULL){
            //             log_error(logger,"Error al recibir la instrucción desde la Placa");
            //             return EXIT_FAILURE;
            //         }
            //         uint32_t marco = buffer_leer_uint32(respuesta->buffer);
                    
            //         //if(marco = no se que debo esperar para etectar que hubo page fault) hubo_page_fault = true;

            //         dir_fisica[i-1] = (marco * tamanio_pagina) + desplazamiento;
            //     }
                

            // }
            
            // -------------------------------      EXEC        -------------------------------

            bool hubo_jnz = false;

            char* parametros_log = strchr(instruccion, ' ');
            if (parametros_log != NULL) parametros_log++;           // saltea el espacio
            else parametros_log = "";                               // no tiene parámetros (como NOOP o EXIT)

            log_info(logger, "## JID: %d - Ejecutando: %s - %s", contexto->JID, decodificada->parametros[0], parametros_log);

            switch (decodificada->tipo) {
                case INS_NOOP: break;

                case INS_SET: {
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    if (obtener_puntero_registro(contexto, decodificada->parametros[2]) == NULL) *pnt_registro_A = atoi(decodificada->parametros[2]);
                    else *pnt_registro_A = *obtener_puntero_registro(contexto, decodificada->parametros[2]);
                    break;
                }

                case INS_SUM: {
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    if (obtener_puntero_registro(contexto, decodificada->parametros[2]) == NULL) *pnt_registro_A += atoi(decodificada->parametros[2]);
                    else  *pnt_registro_A += *obtener_puntero_registro(contexto, decodificada->parametros[2]);
                    break;
                }

                case INS_SUB: {
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    if (obtener_puntero_registro(contexto, decodificada->parametros[2]) == NULL) *pnt_registro_A -= atoi(decodificada->parametros[2]);
                    else *pnt_registro_A -= *obtener_puntero_registro(contexto, decodificada->parametros[2]);
                    break;
                }

                case INS_JNZ:{
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    if (*pnt_registro_A != 0) {
                        contexto->registros.PC = atoi(decodificada->parametros[2]);
                        hubo_jnz = true;
                    }
                    break;
                }
                
                case INS_FORWARD:{  //FORWARD P0 P1 P2 BX
                char* reg_pesos = decodificada->parametros[1];      
                char* reg_entrada = decodificada->parametros[2];    
                char* reg_salida = decodificada->parametros[3];     
                char* reg_acumulador = decodificada->parametros[4]; 

                uint32_t dir_pesos = *obtener_puntero_registro(contexto, reg_pesos);
                uint32_t dir_entrada = *obtener_puntero_registro(contexto, reg_entrada);
                uint32_t dir_salida = *obtener_puntero_registro(contexto, reg_salida);
                uint32_t* acumulador = obtener_puntero_registro(contexto, reg_acumulador);

                contexto->registros.E1 = leer_memoria_placa(fd_placa, contexto->JID, dir_pesos,logger);
                contexto->registros.E2 = leer_memoria_placa(fd_placa, contexto->JID, dir_entrada,logger);

                *acumulador = *acumulador + (contexto->registros.E1 * contexto->registros.E2);
                contexto->registros.E3 = *acumulador;

                escribir_memoria_placa(fd_placa, contexto->JID, dir_salida, &(contexto->registros.E3));
                break;}
                
                case INS_BACKWARD:{ //BACKWARD P0 P1 P2 BX
                char* reg_pesos = decodificada->parametros[1];      
                char* reg_entrada = decodificada->parametros[2];    
                char* reg_salida = decodificada->parametros[3];     
                char* reg_acumulador = decodificada->parametros[4]; 

                uint32_t dir_pesos = *obtener_puntero_registro(contexto, reg_pesos);
                uint32_t dir_entrada = *obtener_puntero_registro(contexto, reg_entrada);
                uint32_t dir_salida = *obtener_puntero_registro(contexto, reg_salida);
                uint32_t* acumulador = obtener_puntero_registro(contexto, reg_acumulador);

                contexto->registros.E1 = leer_memoria_placa(fd_placa, contexto->JID, dir_pesos,logger);
                contexto->registros.E2 = leer_memoria_placa(fd_placa, contexto->JID, dir_entrada,logger);

                *acumulador = *acumulador + (contexto->registros.E1 * contexto->registros.E2);
                contexto->registros.E3 = *acumulador;

                escribir_memoria_placa(fd_placa, contexto->JID, dir_salida, &(contexto->registros.E3));
                break;}

                case INS_UPDATE:{   //UPDATE P2 P3 P0
                
                char* reg_pesos = decodificada->parametros[1];      
                char* reg_entrada = decodificada->parametros[2];    
                char* reg_salida = decodificada->parametros[3];     
                char* reg_acumulador = decodificada->parametros[4]; 

                uint32_t dir_pesos = *obtener_puntero_registro(contexto, reg_pesos);
                uint32_t dir_entrada = *obtener_puntero_registro(contexto, reg_entrada);
                uint32_t dir_salida = *obtener_puntero_registro(contexto, reg_salida);
                uint32_t* acumulador = obtener_puntero_registro(contexto, reg_acumulador);

                contexto->registros.E1 = leer_memoria_placa(fd_placa, contexto->JID, dir_pesos,logger);
                contexto->registros.E2 = leer_memoria_placa(fd_placa, contexto->JID, dir_entrada,logger);

                *acumulador = *acumulador + (contexto->registros.E1 * contexto->registros.E2);
                contexto->registros.E3 = *acumulador;

                escribir_memoria_placa(fd_placa, contexto->JID, dir_salida, &(contexto->registros.E3));
                break;}
                
                case INS_INIT_JOB:{
                char* arch_ins = decodificada->parametros[1];
                
                t_paquete* paquete = crear_paquete(SYSCALL_INIT_JOB);
                agregar_string_a_paquete(paquete, arch_ins);
                agregar_uint32_a_paquete(paquete,contexto->JID);
                enviar_paquete(fd_planificador,paquete);
                destruir_paquete(paquete);
                t_paquete* respuesta = recibir_paquete(fd_planificador);
                if (respuesta == NULL) {
                    log_error(logger, "Error al recibir respuesta de lectura del Planificador");
                    return 0;
                }   
                destruir_paquete(respuesta);
                break;
                }
                case INS_EXIT: {
                    // Contexto final, para comparar con resultados/individuales.md
                    log_info(logger, "## JID: %u - Contexto final - PC: %u - AX: %u - BX: %u - CX: %u - DX: %u"
                                     " - P0: %u - P1: %u - P2: %u - P3: %u - P4: %u - P5: %u - E1: %u - E2: %u - E3: %u",
                             contexto->JID, contexto->registros.PC,
                             contexto->registros.AX, contexto->registros.BX,
                             contexto->registros.CX, contexto->registros.DX,
                             contexto->registros.P0, contexto->registros.P1, contexto->registros.P2,
                             contexto->registros.P3, contexto->registros.P4, contexto->registros.P5,
                             contexto->registros.E1, contexto->registros.E2, contexto->registros.E3);

                    t_paquete* paquete = crear_paquete(SYSCALL_EXIT);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                    job_en_ejecucion = false;
                    free(contexto);
                    break;
                }

                default:
                break;
            }

            if(!hubo_page_fault && job_en_ejecucion && !hubo_jnz) contexto->registros.PC++;        //Aumenta el PC a la siguiente posicion de memoria si es que no hubo page fault o jnz

            // Al final de la instrucción, liberar la memoria del split:
            string_array_destroy(decodificada->parametros);
            free(decodificada);
            free(instruccion);    
            if (!job_en_ejecucion) break;
            // -------------------------------   CHECK INTERRUPT  -------------------------------
            uint8_t byte_peek;
            int bytes_recibidos = recv(fd_planificador, &byte_peek, 1, MSG_PEEK | MSG_DONTWAIT);

            if (bytes_recibidos > 0) {
                t_paquete* interrupt = recibir_paquete(fd_planificador);
                if (interrupt != NULL && interrupt->codigo_operacion == INTERRRUPCION_QUANTUM) {
                    log_info(logger, "## Interrupción recibida");
                    t_paquete* paquete = crear_paquete(CORE_LIBERADO);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_a_paquete(paquete, &contexto->registros, sizeof(t_contexto_ejecucion));
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                    job_en_ejecucion = false;
                    free(contexto);
                }
                destruir_paquete(interrupt);
            }

        }

    }

    
    return 0;
}
