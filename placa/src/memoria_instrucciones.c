#include "memoria_instrucciones.h"

#include <commons/collections/dictionary.h>
#include <commons/string.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// Estructuras globales
static t_dictionary* tabla_instrucciones_jobs = NULL;
static pthread_mutex_t mutex_instrucciones_jobs = PTHREAD_MUTEX_INITIALIZER;
static t_log* logger_placa = NULL;

void memoria_instrucciones_init(t_log* logger){
    tabla_instrucciones_jobs = dictionary_create();
    logger_placa = logger;
}

static char * leer_archivo_completo(char* path){
    FILE* archivo = fopen(path,"r");
    if (archivo == NULL) {
        return NULL;
    }
    fseek(archivo,0,SEEK_END);
    long tamanio = ftell(archivo);
    fseek(archivo,0,SEEK_SET);

    char* contenido = malloc(tamanio + 1);
    size_t leidos = fread(contenido,1,tamanio,archivo); // dodnde guardar, tamanio c elemnto,cuantos elementos y archivo.
    contenido[leidos] = '\0'; // ultima pos
    fclose(archivo);    

    while (leidos > 0 && (contenido[leidos - 1] == '\n')) {
    contenido[--leidos] = '\0';
    }
    
    return contenido;
    
}
    
bool crear_job(uint32_t jid, char* nombrearchivo, char* path_base){
    char* path = string_from_format("%s%s", path_base, nombrearchivo);

    char* contenido = leer_archivo_completo(path);
    free(path); 

    if(contenido == NULL){
         log_error(logger_placa, "No se pudo abrir el script de JID %u", jid);
        return false;
    }

    t_job_instrucciones* job = malloc(sizeof(t_job_instrucciones));
    job->jid = jid;
    job->instrucciones = string_split(contenido, "\n");
    free(contenido);
    job->cantidad = string_array_size(job->instrucciones);



    char * clave = string_itoa(jid);    
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    dictionary_put(tabla_instrucciones_jobs, clave, job);
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    free(clave);

    log_info(logger_placa, "## JID: %u - Job Creado", jid);
    return true;
}

char* obtener_instruccion(uint32_t jid, uint32_t pc){

    char * clave = string_itoa(jid);    
    
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    t_job_instrucciones* job = dictionary_get(tabla_instrucciones_jobs, clave);
   
    

    char* linea = NULL;

    if ( job != NULL && pc < job->cantidad){
       linea = strdup(job->instrucciones[pc]);
       log_info(logger_placa, "## JID: %u - Obtener instrucción: %u - Instrucción: %s", jid, pc, linea);
    }
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    free(clave);
    return linea;
     
}

void finalizar_job(uint32_t jid){
    char * clave = string_itoa(jid);  
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    t_job_instrucciones* job = dictionary_remove(tabla_instrucciones_jobs, clave);
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    free(clave);
    if ( job == NULL){
        log_warning(logger_placa, "Se pidió finalizar el JID %u, que no existe", jid);
        return;
    }
    string_array_destroy(job->instrucciones); 
    free(job);
}