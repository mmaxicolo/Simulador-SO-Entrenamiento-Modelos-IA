#include "memoria_instrucciones.h"

#include <commons/collections/dictionary.h>
#include <commons/string.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

// // // // // // // // // // // //   VARIEBALES AUXILIARES PRIVADAS   // // // // // // // // // // // //

static t_dictionary* tabla_instrucciones_jobs = NULL;
static pthread_mutex_t mutex_instrucciones_jobs = PTHREAD_MUTEX_INITIALIZER;
static t_log* logger_placa = NULL;

static char* obtener_instruccion_job(char* clave, uint32_t pc);

// // // // // // // // // // // //   FUNCIONES AUXILIARES PRIVADAS   // // // // // // // // // // // //

static char* jid_a_clave(uint32_t jid){
    return string_itoa(jid);
}

static t_job_instrucciones* job_instrucciones_crear(uint32_t jid, char* contenido){
    t_job_instrucciones* job = malloc(sizeof(t_job_instrucciones));
    job->jid = jid;
    job->instrucciones = string_split(contenido, "\n");
    free(contenido);
    job->cantidad = string_array_size(job->instrucciones);
    return job;
}

static void job_instrucciones_destruir(t_job_instrucciones* job){
    string_array_destroy(job->instrucciones); 
    free(job);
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
    size_t leidos = fread(contenido,1,tamanio,archivo);
    contenido[leidos] = '\0';
    fclose(archivo);    

    while (leidos > 0 && (contenido[leidos - 1] == '\n')) {
        contenido[--leidos] = '\0';
    }
    
    return contenido;
}


// // // // // // // // // // // //   FUNCIONES DICCIONARIO   // // // // // // // // // // // //

static bool agregar_job_si_no_existe(char* clave, t_job_instrucciones* job){
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    if (dictionary_has_key(tabla_instrucciones_jobs, clave)) {
        log_warning(logger_placa, "El Job JID %u ya existe", job->jid);
        pthread_mutex_unlock(&mutex_instrucciones_jobs);
        return false;
    }
    dictionary_put(tabla_instrucciones_jobs, clave, job);
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    log_info(logger_placa, "## JID: %u - Job Creado", job->jid);
    return true;
}

static char* obtener_instruccion_job(char* clave, uint32_t pc){
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    t_job_instrucciones* job = dictionary_get(tabla_instrucciones_jobs, clave);
   
    char* linea = NULL;

    if ( job != NULL && pc < job->cantidad){
       linea = strdup(job->instrucciones[pc]);
    log_info(logger_placa, "## JID: %u - Obtener instrucción: %u - Instrucción: %s", job->jid, pc, linea);
    }
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    return linea;
}

static t_job_instrucciones* eliminar_job(char* clave){
    pthread_mutex_lock(&mutex_instrucciones_jobs);
    t_job_instrucciones* job = dictionary_remove(tabla_instrucciones_jobs, clave);
    pthread_mutex_unlock(&mutex_instrucciones_jobs);
    return job;
}

// // // // // // // // // // // //   MANEJO DE MEMORIA   // // // // // // // // // // // //

void memoria_instrucciones_init(t_log* logger){
    tabla_instrucciones_jobs = dictionary_create();
    logger_placa = logger;
}

void memoria_instrucciones_destroy(){
    if (tabla_instrucciones_jobs != NULL) {
        pthread_mutex_lock(&mutex_instrucciones_jobs);
        dictionary_destroy_and_destroy_elements(
            tabla_instrucciones_jobs, 
            (void (*)(void*))job_instrucciones_destruir
        );
        tabla_instrucciones_jobs = NULL;
        pthread_mutex_unlock(&mutex_instrucciones_jobs);
    }
}

// // // // // // // // // // // //   OPERACIONES DE PLACA   // // // // // // // // // // // //

bool crear_job(uint32_t jid, char* nombrearchivo, char* path_base){
    char* clave = jid_a_clave(jid);

    // Si el path ya es absoluto, usarlo tal cual (vino de argv[2] del Planificador).
    // Si es relativo, concatenar con path_base (vino de un INIT_JOB del script).
    bool es_absoluto = (nombrearchivo != NULL && nombrearchivo[0] != '\0'
        && (nombrearchivo[0] == '/'
            || (strlen(nombrearchivo) > 1 && nombrearchivo[1] == ':')));

    char* path = es_absoluto
        ? strdup(nombrearchivo)
        : string_from_format("%s%s", path_base, nombrearchivo);

    char* contenido = leer_archivo_completo(path);
    free(path);

    if(contenido == NULL){
        log_error(logger_placa, "No se pudo abrir el script de JID %u", jid);
        free(clave);
        return false;
    }

    t_job_instrucciones* job = job_instrucciones_crear(jid, contenido);

    bool ok = agregar_job_si_no_existe(clave, job);
    free(clave);
    if(!ok) job_instrucciones_destruir(job);
    return ok;
}

char* obtener_instruccion(uint32_t jid, uint32_t pc){
    char* clave = jid_a_clave(jid);
    char* linea = obtener_instruccion_job(clave, pc);
    free(clave);
    return linea;
}

void finalizar_job(uint32_t jid){
    char * clave = jid_a_clave(jid); 
    t_job_instrucciones* job = eliminar_job(clave);
    free(clave);
    if (job == NULL){
        log_warning(logger_placa, "Se pidió finalizar el JID %u, que no existe", jid);
        return;
    }
    job_instrucciones_destruir(job);
}