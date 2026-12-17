#include <math.h> //para el floor();
#include <utils/conexiones.h>
#include <utils/protocol.h>
#include <utils/logs.h>
#include <commons/config.h>
#include <stdio.h>  
#include <commons/string.h>
#include <stdlib.h>
#include <main.h>
#include <signal.h>


int main(int argc, char* argv[]){
    signal(SIGPIPE, SIG_IGN); // Ignorar señales SIGPIPE para evitar que el programa se cierre al enviar datos a un socket cerrado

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

    uint32_t tamanio_pagina = 0;   // se usa recién en el Check 3
    if (config_has_property(config, "TAM_PAGINA"))  tamanio_pagina = config_get_int_value(config, "TAM_PAGINA");
    
        //conexion a planificador y placa
    int fd_planificador = crear_conexion(ip_planificador, puerto_planificador);
    if (fd_planificador < 0) {
        log_error(logger, "## No se pudo conectar con el Planificador (%s:%s)",
                  ip_planificador, puerto_planificador);
        exit(EXIT_FAILURE);
    }
    if (enviar_handshake(fd_planificador, HANDSHAKE_CORE) != 0) {
        log_error(logger, "## Handshake fallido con el Planificador (%s:%s)",
                  ip_planificador, puerto_planificador);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Conectado a Planificador exitosamente");
    t_paquete* paquete = crear_paquete(MENSAJE);
    agregar_string_a_paquete(paquete, "Core conectado al planificador");
    enviar_paquete(fd_planificador, paquete);
    destruir_paquete(paquete);

    int fd_placa = crear_conexion(ip_placa, puerto_placa);
    if (fd_placa < 0) {
        log_error(logger, "## No se pudo conectar con la Placa (%s:%s)", ip_placa, puerto_placa);
        exit(EXIT_FAILURE);
    }
    if (enviar_handshake(fd_placa, HANDSHAKE_CORE) != 0) {
        log_error(logger, "## Handshake fallido con la Placa (%s:%s)", ip_placa, puerto_placa);
        exit(EXIT_FAILURE);
    }
    log_info(logger, "## Conectado a Placa exitosamente");
    t_paquete* paquete_placa = crear_paquete(MENSAJE);
    agregar_string_a_paquete(paquete_placa, "Core conectado a la placa");
    enviar_paquete(fd_placa, paquete_placa);
    destruir_paquete(paquete_placa);

    // El config del Core no trae TAM_PAGINA: se lo pedimos a la Placa, que es su dueña.
    t_paquete* pedido_tp = crear_paquete(SOLICITAR_TAM_PAGINA);
    enviar_paquete(fd_placa, pedido_tp);
    destruir_paquete(pedido_tp);

    t_paquete* respuesta_tp = recibir_paquete(fd_placa);
    if (respuesta_tp != NULL) {
        tamanio_pagina = buffer_leer_uint32(respuesta_tp->buffer);
        destruir_paquete(respuesta_tp);
        log_info(logger, "## TAM_PAGINA recibido de la Placa: %u", tamanio_pagina);
    } else {
        log_error(logger, "## No se pudo obtener el TAM_PAGINA de la Placa");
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
        // Interrupción de quantum que llegó mientras el Core esperaba una
        // respuesta del Planificador. Se consume en el Check Interrupt.
        bool interrupcion_pendiente = false;
        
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

            if (respuesta->codigo_operacion != PLACA_OK) {
                log_error(logger, "## JID: %u - La Placa no devolvió instrucción para el PC %u",
                          contexto->JID, contexto->registros.PC);
                destruir_paquete(respuesta);
                t_paquete* paquete_exit = crear_paquete(SYSCALL_EXIT);
                agregar_uint32_a_paquete(paquete_exit, contexto->JID);
                enviar_paquete(fd_planificador, paquete_exit);
                destruir_paquete(paquete_exit);
                job_en_ejecucion = false;
                free(contexto);
                break;
            }

            char* instruccion = buffer_leer_string(respuesta->buffer);                                                  //lee la instruccion a ejecutar
            destruir_paquete(respuesta);

            // -------------------------------      DECODE      -------------------------------
            t_instruccion_decodificada* decodificada = decodificar_instruccion(instruccion);                            //Interpreta que instruccion ejecutar

            bool hubo_page_fault = false;

            uint32_t dir_fisica[3]= {0,0,0};

            if(requiere_traducir(decodificada->tipo)){                                                                  //requiere traduccion de dir. lógica a dir. física.
                for(int i=1;i<=3;i++){
                    uint32_t dir_logica = *obtener_puntero_registro(contexto, decodificada->parametros[i]);

                    if (tamanio_pagina == 0) {
                        log_error(logger, "## JID: %u - TAM_PAGINA no esta definida o es 0 - "
                                  "no se puede traducir la direccion logica %u",
                                  contexto->JID, dir_logica);
                        t_paquete* paquete_exit = crear_paquete(SYSCALL_EXIT);
                        agregar_uint32_a_paquete(paquete_exit, contexto->JID);
                        enviar_paquete(fd_planificador, paquete_exit);
                        destruir_paquete(paquete_exit);
                        job_en_ejecucion = false;
                        free(contexto);
                        break;
                    }

                    uint32_t nro_pagina     = floor(dir_logica / tamanio_pagina);
                    uint32_t desplazamiento = dir_logica % tamanio_pagina;

                    t_paquete* paquete = crear_paquete(SOLICITA_MARCO);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_uint32_a_paquete(paquete, nro_pagina);
                    enviar_paquete(fd_placa, paquete);
                    destruir_paquete(paquete);

                    t_paquete* respuesta = recibir_paquete(fd_placa);
                    if(respuesta == NULL){
                        log_error(logger,"Error al recibir la instrucción desde la Placa");
                        string_array_destroy(decodificada->parametros);
                        free(decodificada); //evita memori lic
                        return 0;
                    }
                    
                    if(respuesta->codigo_operacion == PAGE_FAULT){
                        hubo_page_fault = true;
                        destruir_paquete(respuesta);
                        

                        log_info(logger, "## JID: %d - Page Fault - Página: %d", contexto->JID, nro_pagina); 

                        // Notificar a la Placa para deslockear las páginas obtenidas previamente en este ciclo
                        t_paquete* deslock = crear_paquete(DESLOCKEAR_PAGINAS);
                        agregar_uint32_a_paquete(deslock, contexto->JID);
                        enviar_paquete(fd_placa, deslock);
                        destruir_paquete(deslock);


                        // Notificar desalojo al Planificador
                        t_paquete* paquete = crear_paquete(PAGE_FAULT);
                        agregar_a_paquete(paquete, contexto, sizeof(t_contexto_job));
                        agregar_uint32_a_paquete(paquete, nro_pagina); // <--- Dato que necesita el Planificador
                        enviar_paquete(fd_planificador,paquete);
                        destruir_paquete(paquete);

                        job_en_ejecucion = false;

                        break;
                    }   
                    
                    if(respuesta->codigo_operacion == MARCO){
                        uint32_t marco = buffer_leer_uint32(respuesta->buffer);
                        destruir_paquete(respuesta);
                        dir_fisica[i-1] = (marco * tamanio_pagina) + desplazamiento;
                    }
                    
                    else {
                        log_error(logger, "## Código de operación desconocido de la Placa: %d", respuesta->codigo_operacion);
                        destruir_paquete(respuesta);
                        hubo_page_fault = true;
                        job_en_ejecucion = false;
                    }
                    

                }
            }

            // Si falló alguna página, abortar el ciclo y no pasar al EXEC
            if (hubo_page_fault) {
                string_array_destroy(decodificada->parametros);
                free(decodificada);
                free(instruccion);
                free(contexto);
                continue; // Vuelve al inicio del while a aguardar el próximo Job
            }
            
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
                    if (pnt_registro_A == NULL) break;
                    uint32_t* pnt_registro_B = obtener_puntero_registro(contexto,decodificada->parametros[2]);
                    uint32_t valor = (pnt_registro_B != NULL) ? *pnt_registro_B : (uint32_t) atoi(decodificada->parametros[2]);
                    *pnt_registro_A = valor;
                    break;
                }

                case INS_SUM: {
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto,decodificada->parametros[1]);
                    uint32_t* pnt_registro_B = obtener_puntero_registro(contexto,decodificada->parametros[2]);
                    if (pnt_registro_A == NULL) break;
                    uint32_t valor_B = (pnt_registro_B != NULL) ? *pnt_registro_B : (uint32_t) atoi(decodificada->parametros[2]);
                    *pnt_registro_A += valor_B;
                    break;
                }

                case INS_SUB: {
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto,decodificada->parametros[1]);
                    uint32_t* pnt_registro_B = obtener_puntero_registro(contexto,decodificada->parametros[2]);
                    if (pnt_registro_A == NULL) break;
                    uint32_t valor_B = (pnt_registro_B != NULL) ? *pnt_registro_B : (uint32_t) atoi(decodificada->parametros[2]);
                    *pnt_registro_A -= valor_B;
                    break;
                }

                case INS_JNZ:{
                    uint32_t* pnt_registro_A = obtener_puntero_registro(contexto,decodificada->parametros[1]);
                    if(pnt_registro_A == NULL) break;
                    if(*pnt_registro_A != 0) {
                        contexto->registros.PC = atoi(decodificada->parametros[2]);
                        hubo_jnz = true;
                    }
                    break;
                }
                
                case INS_FORWARD:  //FORWARD P0 P1 P2 BX
                case INS_BACKWARD: //BACKWARD P0 P1 P2 BX
                case INS_UPDATE:   //UPDATE P2 P3 P0
                {
                    // Las direcciones FISICAS ya fueron resueltas por la MMU en
                    // la etapa DECODE: dir_fisica[0..2] <-> params[1..3].
                    // Acá nunca hay que usar la dirección lógica.
                    uint32_t df_pesos   = dir_fisica[0];   // params[1]
                    uint32_t df_entrada = dir_fisica[1];   // params[2]
                    uint32_t df_salida  = dir_fisica[2];   // params[3]

                    contexto->registros.E1 = leer_memoria_placa(fd_placa, contexto->JID, df_pesos, logger);
                    contexto->registros.E2 = leer_memoria_placa(fd_placa, contexto->JID, df_entrada, logger);
                    if (decodificada->tipo == INS_UPDATE) {
                        contexto->registros.E3 = leer_memoria_placa(fd_placa, contexto->JID, df_salida, logger);
                    }

                    if(decodificada->tipo == INS_FORWARD || decodificada->tipo == INS_BACKWARD){
                        char* reg_acumulador = decodificada->parametros[4];
                        uint32_t* acumulador = obtener_puntero_registro(contexto, reg_acumulador);
                        *acumulador = (decodificada->tipo == INS_FORWARD) ? *acumulador + (contexto->registros.E1 * contexto->registros.E2) : *acumulador - (contexto->registros.E1 * contexto->registros.E2);
                        contexto->registros.E3 = *acumulador;
                    }

                    if(decodificada->tipo == INS_UPDATE){
                        // E2 corresponde al registro de params[2] (estado) y
                        // E3 al de params[3] (pesos): se escriben en SU marco.
                        contexto->registros.E2 = (contexto->registros.E1 + contexto->registros.E2) / 2;
                        contexto->registros.E3 = contexto->registros.E3 - contexto->registros.E2;
                        escribir_memoria_placa(fd_placa, contexto->JID, df_entrada, &(contexto->registros.E2), logger);
                    }

                    escribir_memoria_placa(fd_placa, contexto->JID, df_salida, &(contexto->registros.E3), logger);

                    // Notificar a la Placa para deslockear las páginas obtenidas previamente en este ciclo
                    t_paquete* deslock = crear_paquete(DESLOCKEAR_PAGINAS);
                    agregar_uint32_a_paquete(deslock, contexto->JID);
                    enviar_paquete(fd_placa, deslock);
                    destruir_paquete(deslock);
                }

                break;
                
                case INS_ALLOC:{
                    uint32_t* registro  = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    uint32_t  tamanio_alloc = atoi(decodificada->parametros[2]);

                    t_paquete* paquete = crear_paquete(ALLOC);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_uint32_a_paquete(paquete, tamanio_alloc);
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                    
                    t_paquete* respuesta = recibir_respuesta_del_planificador(fd_planificador, &interrupcion_pendiente, logger);
                    if (respuesta == NULL) {
                        log_error(logger, "Error al recibir respuesta de ALLOC del Planificador");
                        job_en_ejecucion = false;
                        free(contexto);
                        break;
                    }

                    if (respuesta->codigo_operacion != PLACA_OK) {
                        log_error(logger, "## JID: %u - ALLOC falló: la Placa no pudo reservar %u bytes",
                                  contexto->JID, tamanio_alloc);
                        destruir_paquete(respuesta);
                        job_en_ejecucion = false;
                        free(contexto);
                        break;
                    }

                    uint32_t dir_logica = buffer_leer_uint32(respuesta->buffer);
                    destruir_paquete(respuesta);

                    if(registro != NULL) *registro = dir_logica;
                    break;}

                case INS_LOAD_BATCH:{
                    char* nombre_archivo = decodificada->parametros[1];
                    uint32_t* registro_Base   = obtener_puntero_registro(contexto, decodificada->parametros[2]);
                    uint32_t* registro_A_Leer   = obtener_puntero_registro(contexto, decodificada->parametros[3]);

                    if (registro_Base == NULL || registro_A_Leer == NULL) {
                        log_error(logger, "Error: Parámetros inválidos en LOAD_BATCH");
                        break;
                    }

                    uint32_t dir_logica = *registro_Base;
                    uint32_t tamanio = *registro_A_Leer;

                    t_list* bloques = traducir_rango_memoria(fd_placa, fd_planificador, contexto, dir_logica, tamanio, tamanio_pagina, logger);

                    if (bloques == NULL) {
                        job_en_ejecucion = false;
                        free(contexto);
                        break; // No incrementa PC y sale del Job
                    }

                    contexto->registros.PC++;

                    t_paquete* paquete = crear_paquete(SYSCALL_LOAD_BATCH);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_a_paquete(paquete, contexto, sizeof(t_contexto_job));
                    agregar_string_a_paquete(paquete, nombre_archivo);
                    agregar_uint32_a_paquete(paquete, list_size(bloques));

                    for (int i = 0; i < list_size(bloques); i++) {
                        agregar_a_paquete(paquete,list_get(bloques,i),sizeof(t_bloque_memoria));
                    }
                
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                
                    list_destroy_and_destroy_elements(bloques, free);
                
                    // Desalojo del Core: el Job pasa a BLOCKED en el Planificador
                    job_en_ejecucion = false;
                    free(contexto);

                break;}
                

                case INS_FREE:{
                    uint32_t* registro  = obtener_puntero_registro(contexto, decodificada->parametros[1]);

                    if (registro == NULL) {
                        log_error(logger, "Error: Registro inválido en FREE");
                        break;
                    }

                    t_paquete* paquete = crear_paquete(SYSCALL_FREE);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_uint32_a_paquete(paquete, *registro);
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);

                    t_paquete* respuesta = recibir_respuesta_del_planificador(fd_planificador, &interrupcion_pendiente, logger);
                    if (respuesta == NULL) {
                        log_error(logger, "Error al recibir respuesta de FREE del Planificador");
                        job_en_ejecucion = false;
                        free(contexto);
                        break;
                    }
                    if (respuesta->codigo_operacion != PLACA_OK) {
                        log_error(logger, "## JID: %u - FREE falló: la Placa no pudo liberar el espacio",
                                  contexto->JID);
                    }
                    destruir_paquete(respuesta);

                break;}

                case INS_LABEL:
                case INS_REPORT:{
                    uint32_t* dir_log_label = obtener_puntero_registro(contexto, decodificada->parametros[1]);
                    uint32_t* tamanio_label = obtener_puntero_registro(contexto, decodificada->parametros[2]);

                    if (dir_log_label == NULL || tamanio_label == NULL) {
                        log_error(logger, "Error: Parámetros inválidos en LABEL");
                        break;
                    }

                    t_list* bloques = traducir_rango_memoria(fd_placa, fd_planificador, contexto, *dir_log_label, *tamanio_label, tamanio_pagina, logger);

                    if (bloques == NULL) {job_en_ejecucion = false;free(contexto); break;} // Si hubo Page Fault, traducir_rango_memoria ya notificó al Planificador y deslockeó    

                    contexto->registros.PC++;

                    op_code codigo = (decodificada->tipo == INS_LABEL) ? SYSCALL_LABEL: SYSCALL_REPORT;

                    t_paquete* paquete = crear_paquete(codigo);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_a_paquete(paquete, contexto, sizeof(t_contexto_job));
                    agregar_uint32_a_paquete(paquete, list_size(bloques));

                    for (int i = 0; i < list_size(bloques); i++) {
                        t_bloque_memoria* b = list_get(bloques, i);
                        agregar_uint32_a_paquete(paquete, b->direccion_fisica);
                        agregar_uint32_a_paquete(paquete, b->tamanio);
                    }
                
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                
                    list_destroy_and_destroy_elements(bloques, free);
                    // Desalojo del Core: el Job pasa a BLOCKED en el Planificador
                    job_en_ejecucion = false;
                    free(contexto);
                break;}

                case INS_SAVE_CHECKPOINT:
                case INS_LOAD_CHECKPOINT:{
                    char* check             = decodificada->parametros[1];
                    uint32_t* dir_log_check = obtener_puntero_registro(contexto, decodificada->parametros[2]);
                    uint32_t* tamanio_check = obtener_puntero_registro(contexto, decodificada->parametros[3]);

                    if (dir_log_check == NULL || tamanio_check == NULL) {
                        log_error(logger, "Error: Registros inválidos en Checkpoint");
                        break;
                    }

                    t_list* bloques = traducir_rango_memoria(fd_placa, fd_planificador, contexto, *dir_log_check, *tamanio_check, tamanio_pagina, logger);
                    
                    if (bloques == NULL) {job_en_ejecucion = false; free(contexto); break;} // Si hubo Page Fault, traducir_rango_memoria ya notificó al Planificador y deslockeó

                    contexto->registros.PC++; //Incrementa el PC aca porque es bloqueante

                    op_code codigo = (decodificada->tipo == INS_SAVE_CHECKPOINT) ? SYSCALL_SAVE_CHECKPOINT : SYSCALL_LOAD_CHECKPOINT;

                    t_paquete* paquete = crear_paquete(codigo);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_a_paquete(paquete, contexto, sizeof(t_contexto_job));
                    agregar_string_a_paquete(paquete, check);
                    agregar_uint32_a_paquete(paquete, list_size(bloques));

                    for (int i = 0; i < list_size(bloques); i++) {
                        t_bloque_memoria* b = list_get(bloques, i);
                        agregar_uint32_a_paquete(paquete, b->direccion_fisica);
                        agregar_uint32_a_paquete(paquete, b->tamanio);
                    }
                    
                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                    
                    list_destroy_and_destroy_elements(bloques, free);
                    
                    job_en_ejecucion = false;
                    free(contexto);
                break;}

                case INS_DELETE_CHECKPOINT:{
                    char* check             = decodificada->parametros[1];
                    
                    contexto->registros.PC++; //Incrementa el PC aca porque es bloqueante

                    t_paquete* paquete = crear_paquete(SYSCALL_DELETE_CHECKPOINT);
                    agregar_uint32_a_paquete(paquete, contexto->JID);
                    agregar_a_paquete(paquete, contexto, sizeof(t_contexto_job));
                    agregar_string_a_paquete(paquete, check);

                    enviar_paquete(fd_planificador, paquete);
                    destruir_paquete(paquete);
                                        
                    job_en_ejecucion = false;
                    free(contexto);
                break;}

                case INS_INIT_JOB:{
                    char* arch_ins = decodificada->parametros[1];

                    t_paquete* paquete = crear_paquete(SYSCALL_INIT_JOB);
                    agregar_string_a_paquete(paquete, arch_ins);
                    agregar_uint32_a_paquete(paquete,contexto->JID);
                    enviar_paquete(fd_planificador,paquete);
                    destruir_paquete(paquete);
                    t_paquete* respuesta = recibir_respuesta_del_planificador(fd_planificador, &interrupcion_pendiente, logger);
                    if (respuesta == NULL) {
                        log_error(logger, "Error al recibir respuesta de INIT_JOB del Planificador");
                        job_en_ejecucion = false;
                        free(contexto);
                        break;
                    }
                    if (respuesta->codigo_operacion != SYSCALL_INIT_JOB) {
                        log_error(logger, "## JID: %u - INIT_JOB devolvió un código inesperado: %d",
                                  contexto->JID, respuesta->codigo_operacion);
                    }
                    destruir_paquete(respuesta);
                break;}

                case INS_EXIT: {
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
                break;}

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
            bool hay_interrupcion = interrupcion_pendiente;

            if (!hay_interrupcion) {
                uint8_t byte_peek;
                int bytes_recibidos = recv(fd_planificador, &byte_peek, 1, MSG_PEEK | MSG_DONTWAIT);

                if (bytes_recibidos > 0) {
                    t_paquete* pendiente = recibir_paquete(fd_planificador);
                    if (pendiente != NULL) {
                        if (pendiente->codigo_operacion == INTERRRUPCION_QUANTUM) {
                            hay_interrupcion = true;
                            destruir_paquete(pendiente);      // <-- AGREGÁ ESTA LÍNEA
                        } else {
                            // No es una interrupción: no la perdemos. Queda en
                            // espera para la próxima respuesta que necesite el Core.
                            paquete_en_espera = pendiente;
                        }
                    }
                }
                else if (bytes_recibidos == 0) {
                    log_error(logger, "El Planificador se desconectó durante la ejecución del Job %u", contexto->JID);
                    job_en_ejecucion = false;
                    free(contexto);
                    break;
                }
            }

            if (hay_interrupcion) {
                log_info(logger, "## Interrupción recibida");
                t_paquete* paquete_liberado = crear_paquete(CORE_LIBERADO);
                agregar_uint32_a_paquete(paquete_liberado, contexto->JID);
                agregar_a_paquete(paquete_liberado, &contexto->registros, sizeof(t_contexto_ejecucion));
                enviar_paquete(fd_planificador, paquete_liberado);
                destruir_paquete(paquete_liberado);
                job_en_ejecucion = false;
                free(contexto);
            }
        }

    }

    config_destroy(config);
    log_destroy(logger);

    return 0;
}