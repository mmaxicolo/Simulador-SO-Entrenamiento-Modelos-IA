#include "memoria_datos.h"
#include "offload.h"
#include <commons/collections/dictionary.h>
#include <commons/string.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// // // // // // // // // // // //   VARIABLES PRIVADAS   // // // // // // // // // // // //

static void* memoria = NULL;          // espacio contiguo de datos (el "RAM")
static t_marco* marcos = NULL;        // metadata, un elemento por marco
static int cantidad_marcos = 0;
static int tamanio_pagina = 0;
static int contador_lru = 0;
static t_dictionary* tablas_por_job = NULL;  // clave: JID (string) -> t_tabla_job*

static char* algoritmo = NULL;
static int puntero_clock = 0;

static pthread_mutex_t mutex_memoria = PTHREAD_MUTEX_INITIALIZER;
static t_log* logger_placa = NULL;

// // // // // // // // // // // //   HELPERS PRIVADOS: CONVERSIONES Y DIRECCIONES   // // // // // // // // // // // //

// Convierte un JID numérico en clave string para usar en el diccionario (hay que hacer free luego).
static char* jid_a_clave(uint32_t jid) {
    return string_itoa(jid);
}

// Calcula cuántas páginas enteras se necesitan para cubrir 'tamanio_bytes' (redondeo hacia arriba).
static int calcular_cantidad_paginas(int tamanio_bytes) {
    return (tamanio_bytes + tamanio_pagina - 1) / tamanio_pagina;
}

// Convierte un número de página en su dirección lógica de inicio.
static int pagina_a_direccion_logica(int nro_pagina) {
    return nro_pagina * tamanio_pagina;
}

// Convierte una dirección lógica en el número de página correspondiente.
static int direccion_logica_a_pagina(int direccion_logica) {
    return direccion_logica / tamanio_pagina;
}

static int direccion_fisica_a_marco(int direccion_fisica) {
    return direccion_fisica / tamanio_pagina;
}

// Devuelve el puntero en RAM (dentro de 'void* memoria') donde empieza una dirección física.
static void* puntero_en_memoria_fisica(uint32_t direccion_fisica) {
    return (char*)memoria + direccion_fisica;
}

// Devuelve el puntero en RAM donde empieza un marco físico específico.
static void* puntero_inicio_marco(int nro_marco) {
    return (char*)memoria + (nro_marco * tamanio_pagina);
}


// // // // // // // // // // // //   HELPERS PRIVADOS: GESTIÓN DE MARCOS (FRAMES)   // // // // // // // // // // // //

// Deja un marco físico limpio y marcado como libre.
static void liberar_marco(int nro_marco) {
    marcos[nro_marco].ocupado = false;
    marcos[nro_marco].lockeado = false;
    marcos[nro_marco].jid = 0;
    marcos[nro_marco].nro_pagina = 0;
    marcos[nro_marco].ultimo_uso = 0;
    marcos[nro_marco].bit_uso = false;
    marcos[nro_marco].bit_modificado = false;
}

// Asigna un marco físico a una página específica de un Job.
static void ocupar_marco(int nro_marco, uint32_t jid, uint32_t nro_pagina) {
    marcos[nro_marco].ocupado = true;
    marcos[nro_marco].lockeado = false;
    marcos[nro_marco].jid = jid;
    marcos[nro_marco].nro_pagina = nro_pagina;
    marcos[nro_marco].ultimo_uso = 0;
    marcos[nro_marco].ultimo_uso = ++contador_lru;
    marcos[nro_marco].bit_uso = true;
    marcos[nro_marco].bit_modificado = false;
}

// Busca el primer marco físico libre en la memoria. Devuelve el nro de marco, o -1 si están todos ocupados.
static int buscar_marco_libre(void) {
    for (int i = 0; i < cantidad_marcos; i++) {
        if (!marcos[i].ocupado) {
            return i;
        }
    }
    return -1;
}


// // // // // // // // // // // //   HELPERS PRIVADOS: GESTIÓN DE PÁGINAS Y TABLAS   // // // // // // // // // // // //

// Inicializa una entrada de página recién creada por un ALLOC (sin marco asignado todavía: paginación bajo demanda).
static void inicializar_pagina_asignada(t_pagina* pagina) { 
    pagina->asignada = true;
    pagina->presente = false;
    pagina->marco = -1;
    pagina->tamanio_alloc = 0;
    pagina->cant_paginas_alloc = 0;
    pagina->slot_offload = -1;
}

// Si la página estaba presente en RAM, libera el marco físico que ocupaba y la marca como no presente.
static void desalojar_pagina_de_memoria(t_pagina* pagina) {
    if (pagina->presente && pagina->marco >= 0) {
        liberar_marco(pagina->marco);
    }
    pagina->presente = false;
    pagina->marco = -1;
}

// Elimina la página por completo del Job (sirve para FREE y FINALIZAR_JOB)
static void liberar_pagina(t_pagina* pagina) {
    desalojar_pagina_de_memoria(pagina);
    pagina->asignada = false;
    if ( pagina->slot_offload != -1){
        offload_liberar_slot(pagina->slot_offload);
        pagina->slot_offload=-1;
    }

}

// Busca la tabla de páginas de un Job que ya existe (devuelve NULL si el Job no tiene tabla).
// Asume que 'mutex_memoria' ya está tomado.
static t_tabla_job* obtener_tabla_job(uint32_t jid) {
    char* clave = jid_a_clave(jid);
    t_tabla_job* tabla = dictionary_get(tablas_por_job, clave);
    free(clave);
    return tabla;
}

// Devuelve la tabla del Job. Si no existe todavía, la crea vacía y la guarda en el diccionario.
// Asume que 'mutex_memoria' ya está tomado.
static t_tabla_job* obtener_o_crear_tabla_job(uint32_t jid) {
    char* clave = jid_a_clave(jid);
    t_tabla_job* tabla = dictionary_get(tablas_por_job, clave);
    if (tabla == NULL) {
        tabla = malloc(sizeof(t_tabla_job));
        tabla->paginas = NULL;   // todavía no tiene ninguna página
        tabla->cantidad = 0;
        dictionary_put(tablas_por_job, clave, tabla);
    }
    free(clave);
    return tabla;
}

// Agranda la tabla del Job agregando 'cant_paginas' nuevas al final y devuelve el nro de la primera página agregada.
static int agregar_paginas_a_tabla(t_tabla_job* tabla, int cant_paginas, int tamanio_bytes) {
    int pagina_inicial = tabla->cantidad;
    int nueva_cantidad = tabla->cantidad + cant_paginas;

    tabla->paginas = realloc(tabla->paginas, nueva_cantidad * sizeof(t_pagina));

    for (int i = pagina_inicial; i < nueva_cantidad; i++) {
        inicializar_pagina_asignada(&tabla->paginas[i]);
    }

    // En la primera página del bloque guardamos los datos del ALLOC para poder recuperarlos cuando hagan FREE
    tabla->paginas[pagina_inicial].tamanio_alloc = tamanio_bytes;
    tabla->paginas[pagina_inicial].cant_paginas_alloc = cant_paginas;

    tabla->cantidad = nueva_cantidad;
    return pagina_inicial;
}

// Libera todas las páginas de la tabla (y sus marcos/offload) y luego libera la memoria de la estructura.
static void tabla_job_destruir(t_tabla_job* tabla) {
    if (tabla == NULL) return;

    for (int i = 0; i < tabla->cantidad; i++) {
        if (tabla->paginas[i].asignada) {
            liberar_pagina(&tabla->paginas[i]);
        }
    }

    free(tabla->paginas);
    free(tabla);
}

// Quita la tabla del Job del diccionario 'tablas_por_job' y la destruye (liberando sus páginas y marcos).
// Asume que 'mutex_memoria' ya está tomado.
static void eliminar_y_destruir_tabla_job(uint32_t jid) {
    char* clave = jid_a_clave(jid);
    t_tabla_job* tabla = dictionary_remove(tablas_por_job, clave);
    free(clave);

    tabla_job_destruir(tabla);
}

// // // // // // // // // // // //   HELPERS PRIVADOS: ALGORITMOS DE REEMPLAZO Y OFFLOAD   // // // // // // // // // // // //


static int elegir_marco_victima_lru(void){
    int menor_tiempo = -1;
    int victima = -1;
    for (int i = 0; i < cantidad_marcos; i++) {
        if (marcos[i].ocupado && !marcos[i].lockeado) {
            if (victima == -1 || marcos[i].ultimo_uso < menor_tiempo) {
                menor_tiempo = marcos[i].ultimo_uso;
                victima = i;
            }
        }
    }
    return victima;
}

// Avanza la aguja al siguiente marco. Si llega al final, vuelve al marco 0 (reloj circular).
static void avanzar_aguja_clock(void) {
    puntero_clock = (puntero_clock + 1) % cantidad_marcos;
}

static int clock_m_buscar_0_0(void) {
    for (int i = 0; i < cantidad_marcos; i++) {
        int m = puntero_clock;
        avanzar_aguja_clock(); 
        if (!marcos[m].ocupado || marcos[m].lockeado)  continue; 
        if (!marcos[m].bit_uso && !marcos[m].bit_modificado) {
            return m; 
        }
    }
    return -1; // Dio toda la vuelta y no encontró ningún (0, 0)
}

static int clock_m_buscar_0_1_bajando_uso(void) {
    for (int i = 0; i < cantidad_marcos; i++) {
        int m = puntero_clock;
        avanzar_aguja_clock();
        if (!marcos[m].ocupado || marcos[m].lockeado)  continue; 
        if (!marcos[m].bit_uso && marcos[m].bit_modificado) {
            return m; 
        }
        marcos[m].bit_uso = false;
    }
    return -1; // Dio toda la vuelta y no encontró ningún (0, 1)
}

static int elegir_victima_clock_m(void){
    for (int intento = 0; intento < 2; intento++) {
        int victima = clock_m_buscar_0_0();
        if (victima != -1) return victima;
        victima = clock_m_buscar_0_1_bajando_uso();
        if (victima != -1) return victima;
    }
    return -1; // Solo llegaría acá si TODOS los marcos de la Placa estuvieran lockeados
}

static int buscar_marco_victima(void) {
    if (strcmp(algoritmo, "LRU") == 0) {
        return elegir_marco_victima_lru();
    } else {
        return elegir_victima_clock_m();
    }
}

static void bajar_victima_al_offload(int victima) {
    uint32_t jid_victima = marcos[victima].jid;
    uint32_t pagina_victima = marcos[victima].nro_pagina;

    t_tabla_job* tabla = obtener_tabla_job(jid_victima);
    t_pagina* pagina = &tabla->paginas[pagina_victima];

    if (marcos[victima].bit_modificado) {
        offload_escribir_pagina(pagina->slot_offload, puntero_inicio_marco(victima));
        log_info(logger_placa, "## JID: %u - Bajada al Offload - Página: %u", jid_victima, pagina_victima);
    }

    log_info(logger_placa, "## Reemplazo - Marco: %d - JID Víctima: %u - Página Víctima: %u", victima, jid_victima, pagina_victima);

    pagina->presente = false;
    pagina->marco = -1;
    liberar_marco(victima);
}


// // // // // // // // // // // //   INIT / DESTROY   // // // // // // // // // // // //

void memoria_datos_init(t_log* logger, int tam_memoria, int tam_pagina, char* alg) {
    logger_placa = logger;
    tamanio_pagina = tam_pagina;
    cantidad_marcos = tam_memoria / tam_pagina;
    algoritmo = alg;

    memoria = malloc(tam_memoria);
    marcos = malloc(cantidad_marcos * sizeof(t_marco));
    tablas_por_job = dictionary_create();

    for (int i = 0; i < cantidad_marcos; i++) {
        liberar_marco(i);
    }

    log_info(logger_placa, "Memoria de datos inicializada: %d bytes, %d marcos de %d bytes",
             tam_memoria, cantidad_marcos, tam_pagina);
}

int memoria_datos_get_tam_pagina(void) {
    return tamanio_pagina;
}

void memoria_datos_destroy(void) {
    if (tablas_por_job != NULL)
        dictionary_destroy_and_destroy_elements(
            tablas_por_job, (void (*)(void*))tabla_job_destruir);
    free(memoria);
    free(marcos);
    memoria = NULL;
    marcos = NULL;
    tablas_por_job = NULL;
}


// // // // // // // // // // // //   OPERACIONES   // // // // // // // // // // // //

int memoria_datos_alloc(uint32_t jid, int tamanio) {
    int cant_paginas = calcular_cantidad_paginas(tamanio);

    pthread_mutex_lock(&mutex_memoria);


    int *slots = malloc(cant_paginas * sizeof(int));
    int reservados = 0; 
    for ( int i = 0; i < cant_paginas; i++) {
            int s = offload_reservar_slot();
            if ( s == -1) break;
            slots[i] = s;
            reservados++;
    }

    if ( reservados < cant_paginas){
    for (int i = 0; i < reservados; i++) offload_liberar_slot(slots[i]);
    free(slots);
    pthread_mutex_unlock(&mutex_memoria);
    log_warning(logger_placa, "## JID: %u - ALLOC sin espacio en Offload", jid);
    return -1;
    



    }

    t_tabla_job* tabla = obtener_o_crear_tabla_job(jid);
    int pagina_inicial = agregar_paginas_a_tabla(tabla, cant_paginas, tamanio);
    for (int i = 0; i < cant_paginas; i++) {
        tabla->paginas[pagina_inicial + i].slot_offload = slots[i];
    }

    int direccion_logica = pagina_a_direccion_logica(pagina_inicial);
    free(slots);
    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger_placa, "## JID: %u - Asignación - Dirección Lógica: %d - Tamaño: %d",
             jid, direccion_logica, tamanio);

    return direccion_logica;
}

int memoria_datos_free(uint32_t jid, int direccion_logica){
    int pagina_inicio = direccion_logica_a_pagina(direccion_logica);
    pthread_mutex_lock(&mutex_memoria);

    t_tabla_job* tabla = obtener_tabla_job(jid);
    if (tabla == NULL || pagina_inicio < 0 || pagina_inicio >= tabla->cantidad) {
        pthread_mutex_unlock(&mutex_memoria);
        return -1;
    }

    int tamanio = tabla->paginas[pagina_inicio].tamanio_alloc;
    int cantidad_paginas = tabla->paginas[pagina_inicio].cant_paginas_alloc;

    for(int i = pagina_inicio; i < pagina_inicio + cantidad_paginas && i < tabla->cantidad; i++) {
        liberar_pagina(&tabla->paginas[i]);
    }

    log_info(logger_placa, "## JID: %u - Liberación - Dirección Lógica: %d - Tamaño: %d",
             jid, direccion_logica, tamanio);

    pthread_mutex_unlock(&mutex_memoria);
    return tamanio;
}

void memoria_datos_finalizar_job(uint32_t jid){
    pthread_mutex_lock(&mutex_memoria);
    eliminar_y_destruir_tabla_job(jid);
    pthread_mutex_unlock(&mutex_memoria);
}

int memoria_datos_obtener_marco(uint32_t jid, int nro_pagina){
    pthread_mutex_lock(&mutex_memoria);

    t_tabla_job* tabla = obtener_tabla_job(jid);
    if (tabla == NULL || nro_pagina < 0 || nro_pagina >= tabla->cantidad || !tabla->paginas[nro_pagina].asignada) {
        pthread_mutex_unlock(&mutex_memoria);
        return -1;
    }
    t_pagina* pagina = &tabla->paginas[nro_pagina];

    int marco;
    if (pagina->presente){
        marco = pagina->marco;
        marcos[marco].lockeado = true;
        marcos[marco].ultimo_uso = ++contador_lru;
        marcos[marco].bit_uso = true;
    } else {
        marco = -1;
    }

    pthread_mutex_unlock(&mutex_memoria);
    return marco;
}

void memoria_datos_deslockear_paginas(uint32_t jid){
    pthread_mutex_lock(&mutex_memoria);

    for (int i = 0; i < cantidad_marcos ;i++ ){
          if (marcos[i].lockeado == true && marcos[i].jid == jid){
            marcos[i].lockeado = false;
          }
    }
    
    pthread_mutex_unlock(&mutex_memoria);
}

void memoria_datos_leer(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio,  void* destino){
    int marco = dir_fisica / tamanio_pagina;

    pthread_mutex_lock(&mutex_memoria);

    memcpy(destino, puntero_en_memoria_fisica(dir_fisica), tamanio);
    marcos[marco].ultimo_uso = ++contador_lru;
    marcos[marco].bit_uso = true;

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger_placa, "## JID: %u - Lectura - Dir. Física: %u - Tamaño: %u", jid, dir_fisica, tamanio);
}


void memoria_datos_escribir(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, void* origen){
    int marco = direccion_fisica_a_marco(dir_fisica); 

    pthread_mutex_lock(&mutex_memoria);

    memcpy(puntero_en_memoria_fisica(dir_fisica), origen, tamanio);
    marcos[marco].ultimo_uso = ++contador_lru;
    marcos[marco].bit_uso = true;
    marcos[marco].bit_modificado = true;

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger_placa, "## JID: %u - Escritura - Dir. Física: %u - Tamaño: %u",jid, dir_fisica, tamanio);
}

bool memoria_datos_cargar_pagina(uint32_t jid, uint32_t nro_pagina){
    pthread_mutex_lock(&mutex_memoria);

    t_tabla_job* tabla = obtener_tabla_job(jid);
    if (tabla == NULL || nro_pagina >= tabla->cantidad) {
        pthread_mutex_unlock(&mutex_memoria);
        log_warning(logger_placa, "## JID: %u - Página %u inexistente", jid, nro_pagina);
        return false;
    }

    t_pagina* pagina = &tabla->paginas[nro_pagina];

    int marcoLibre = buscar_marco_libre();
    if (marcoLibre == -1){
        marcoLibre = buscar_marco_victima();

        if (marcoLibre == -1) {
            pthread_mutex_unlock(&mutex_memoria);
            log_warning(logger_placa, "## JID: %u - No hay marcos disponibles para la página %u",
                        jid, nro_pagina);
            return false;
        }

        bajar_victima_al_offload(marcoLibre);
    }

    offload_leer_pagina(pagina->slot_offload, puntero_inicio_marco(marcoLibre));

    ocupar_marco(marcoLibre, jid, nro_pagina);
    pagina->presente = true;
    pagina->marco = marcoLibre;

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger_placa, "## JID: %u - Subida a Memoria - Página: %u - Marco: %d",
             jid, nro_pagina, marcoLibre);
    return true;
}

// // // COMANDOS DE CONSOLA (INFO y TLS) // // //

void memoria_datos_cmd_info(void) {
    pthread_mutex_lock(&mutex_memoria);

    // 1. Obtener estadísticas de Offload (slots ocupados y totales)
    int slots_offload_ocupados = 0;
    int slots_offload_totales = 0;
    offload_obtener_estadisticas(&slots_offload_ocupados, &slots_offload_totales);

    int marcos_libres = 0;
    int marcos_ocupados = 0;
    int marcos_lockeados = 0;

    for (int i = 0; i < cantidad_marcos; i++) {
        if (!marcos[i].ocupado) {
            marcos_libres++;
        } else {
            marcos_ocupados++;
            if (marcos[i].lockeado) {
                marcos_lockeados++;
            }
        }
    }

    double pct_memoria = (cantidad_marcos > 0) ? ((marcos_ocupados * 100.0) / cantidad_marcos) : 0.0;
    double pct_offload = (slots_offload_totales > 0) ? ((slots_offload_ocupados * 100.0) / slots_offload_totales) : 0.0;
    int cant_jobs = dictionary_size(tablas_por_job);

    printf("\n==================== INFO PLACA ====================\n");
    printf("Memoria ocupada:   %.2f%%\n", pct_memoria);
    printf("Offload ocupado:   %.2f%%\n", pct_offload);
    printf("Frames libres:     %d\n", marcos_libres);
    printf("Frames lockeados:  %d\n", marcos_lockeados);
    printf("Frames ocupados:   %d\n", marcos_ocupados);
    printf("Frames totales:    %d\n", cantidad_marcos);
    printf("Jobs actuales:     %d\n", cant_jobs);
    printf("====================================================\n\n");

    pthread_mutex_unlock(&mutex_memoria);
}

// Función auxiliar que dictionary_iterator ejecuta para cada Job
static void imprimir_tls_job(char* clave_jid, void* valor) {
    t_tabla_job* tabla = (t_tabla_job*) valor;
    int paginas_residentes = 0;
    int paginas_totales = 0;

    for (int i = 0; i < tabla->cantidad; i++) {
        if (tabla->paginas[i].asignada) {
            paginas_totales++;
            if (tabla->paginas[i].presente) {
                paginas_residentes++;
            }
        }
    }

    printf("  JID: %-5s | Páginas Residentes: %-4d | Páginas Totales: %-4d\n", clave_jid, paginas_residentes, paginas_totales);
}

void memoria_datos_cmd_tls(void) {
    pthread_mutex_lock(&mutex_memoria);

    printf("\n================ TLS (Jobs en Memoria) ================\n");
    if (dictionary_is_empty(tablas_por_job)) {
        printf("(No hay Jobs registrados en la Placa)\n");
    } else {
        dictionary_iterator(tablas_por_job, imprimir_tls_job);
    }
    printf("=======================================================\n\n");

    pthread_mutex_unlock(&mutex_memoria);
}
