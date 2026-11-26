#include "journal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <commons/string.h>
#include <commons/collections/list.h>

// // // // // // // // // // // //   VARIABLES PRIVADAS   // // // // // // // // // // // //

typedef struct {
    int id;
    bool tiene_commit;
    bool tiene_applied;
    t_list* operaciones;
} t_asiento_recuperacion;

typedef struct {
    t_callback_aplicar_dir dir;
    t_callback_aplicar_fat fat;
    t_callback_aplicar_write write;
    uint32_t tam_bloque;
} t_callbacks_recuperacion;

static FILE* archivo_journal = NULL;
static char* path_archivo_journal = NULL;
static int retardo_commit_ms = 0;
static t_log* journal_logger = NULL;
static uint32_t proximo_id_asiento = 1;
static pthread_mutex_t mutex_journal = PTHREAD_MUTEX_INITIALIZER;


// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

static uint32_t buscar_ultimo_asiento_id(FILE* archivo) {
    char linea[256];
    uint32_t id_leido = 0;
    uint32_t max_id = 0;

    while (fgets(linea, sizeof(linea), archivo) != NULL) {
        if (sscanf(linea, "RECORD_STARTED: %u", &id_leido) == 1 && id_leido > max_id) {
            max_id = id_leido;
        }
    }

    fseek(archivo, 0, SEEK_END);
    return max_id + 1;
}

static void sincronizar_journal_en_disco(void) {
    if (archivo_journal != NULL) {
        fflush(archivo_journal);
        fsync(fileno(archivo_journal));
    }
}

static void* hex_a_bytes(const char* hex, uint32_t tam_bloque) {
    uint8_t* buffer = calloc(1, tam_bloque);
    size_t hex_len = strlen(hex);

    for (size_t i = 0; i < hex_len / 2 && i < tam_bloque; i++) {
        unsigned int byte_val = 0;
        sscanf(&hex[i * 2], "%02X", &byte_val);
        buffer[i] = (uint8_t)byte_val;
    }

    return buffer;
}

static char* bytes_a_hex(const void* datos, uint32_t longitud) {
    char* hex_str = malloc(longitud * 2 + 1);
    hex_str[0] = '\0';
    const uint8_t* bytes = (const uint8_t*)datos;

    for (uint32_t i = 0; i < longitud; i++) {
        sprintf(hex_str + i * 2, "%02X", bytes[i]);
    }

    return hex_str;
}

static void recuperar_op_dir(const char* op, t_callback_aplicar_dir cb_dir) {
    uint32_t nro_entrada = 0;

    if (string_contains((char*)op, "Entrada Libre")) {
        sscanf(op, "OP_DIR: Directorio %u", &nro_entrada);
        cb_dir(nro_entrada, "", 0, 0, true);
        return;
    }

    char nombre[24] = {0};
    uint32_t tamanio = 0;
    uint32_t primer_bloque = 0;

    sscanf(op, "OP_DIR: Directorio %u - Checkpoint \"%23[^\"]\" - Tamaño %u - Bloque Inicial 0x%X",
           &nro_entrada, nombre, &tamanio, &primer_bloque);

    cb_dir(nro_entrada, nombre, tamanio, primer_bloque, false);
}

static void recuperar_op_fat(const char* op, t_callback_aplicar_fat cb_fat) {
    uint32_t bloque = 0;
    uint32_t valor = 0;

    sscanf(op, "OP_FAT: Entrada 0x%X -> Valor 0x%X", &bloque, &valor);
    cb_fat(bloque, valor);
}

static void recuperar_op_write(const char* op, t_callback_aplicar_write cb_write, uint32_t tam_bloque) {
    uint32_t bloque = 0;
    sscanf(op, "OP_WRITE: Bloque 0x%X", &bloque);

    const char* inicio_hex = strstr(op, "Contenido: ");
    if (inicio_hex == NULL) return;
    inicio_hex += strlen("Contenido: ");

    void* datos = hex_a_bytes(inicio_hex, tam_bloque);
    cb_write(bloque, datos);
    free(datos);
}

static void ejecutar_operacion_recuperada(const char* op, const t_callbacks_recuperacion* cbs) {
    if (string_starts_with((char*)op, "OP_DIR:"))        recuperar_op_dir(op, cbs->dir);
    else if (string_starts_with((char*)op, "OP_FAT:"))   recuperar_op_fat(op, cbs->fat);
    else if (string_starts_with((char*)op, "OP_WRITE:")) recuperar_op_write(op, cbs->write, cbs->tam_bloque);
}

static void aplicar_operaciones_asiento(const t_asiento_recuperacion* asiento, const t_callbacks_recuperacion* cbs) {
    for (int i = 0; i < list_size(asiento->operaciones); i++) {
        char* op = list_get(asiento->operaciones, i);
        ejecutar_operacion_recuperada(op, cbs);
    }
}

static void procesar_asiento_leido(const t_asiento_recuperacion* asiento, const t_callbacks_recuperacion* cbs) {
    if (asiento->tiene_commit && !asiento->tiene_applied) {
        aplicar_operaciones_asiento(asiento, cbs);

        // Volvemos al final del archivo antes de escribir la marca APPLIED
        fseek(archivo_journal, 0, SEEK_END);
        journal_applied((uint32_t)asiento->id);
        log_info(journal_logger, "## Recuperación - Asiento: %d - APLICADO", asiento->id);
    } else {
        log_info(journal_logger, "## Recuperación - Asiento: %d - DESCARTADO", asiento->id);
    }
}

static void verificar_asiento_leido(t_asiento_recuperacion* asiento, const t_callbacks_recuperacion* cbs) {
    if (asiento->id == -1) return;

    long pos_lectura = ftell(archivo_journal);
    procesar_asiento_leido(asiento, cbs);
    fseek(archivo_journal, pos_lectura, SEEK_SET); // volvemos a lo ultimo leido
    list_clean_and_destroy_elements(asiento->operaciones, free);
}

static void recortar_fin_de_linea(char* linea) {
    size_t len = strlen(linea);
    while (len > 0 && (linea[len - 1] == '\n' || linea[len - 1] == '\r')) {
        linea[--len] = '\0';
    }
}

static void insertar_linea_a_lista(char* linea, t_list* lista) {
    recortar_fin_de_linea(linea);
    if (strlen(linea) > 0) {
        list_add(lista, strdup(linea));
    }
}

static void reiniciar_asiento_recuperacion(t_asiento_recuperacion* asiento, uint32_t nuevo_id) {
    asiento->id = (int)nuevo_id;
    asiento->tiene_commit = false;
    asiento->tiene_applied = false;
}

static void procesar_linea_recuperacion(char* linea, t_asiento_recuperacion* asiento, const t_callbacks_recuperacion* cbs) {
    uint32_t id_leido = 0;

    if (sscanf(linea, "RECORD_STARTED: %u", &id_leido) == 1) {
        verificar_asiento_leido(asiento, cbs);
        reiniciar_asiento_recuperacion(asiento, id_leido);
    } else if (sscanf(linea, "RECORD_COMMITED %u", &id_leido) == 1) {
        asiento->tiene_commit = true;
    } else if (sscanf(linea, "RECORD_APPLIED %u", &id_leido) == 1) {
        asiento->tiene_applied = true;
    } else {
        insertar_linea_a_lista(linea, asiento->operaciones);
    }
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

bool journal_init(const char* path_storage, int retardo_commit, t_log* logger) {
    journal_logger = logger;
    retardo_commit_ms = retardo_commit;

    path_archivo_journal = string_from_format("%sjournal.txt", path_storage);

    bool archivo_existe = (access(path_archivo_journal, F_OK) == 0);

    if (!archivo_existe) {
        archivo_journal = fopen(path_archivo_journal, "a+");
    } else {
        archivo_journal = fopen(path_archivo_journal, "r+");
        if (archivo_journal != NULL) {
            proximo_id_asiento = buscar_ultimo_asiento_id(archivo_journal);
        }
    }

    return (archivo_journal != NULL);
}

void journal_destroy(void) {
    if (archivo_journal != NULL) {
        fclose(archivo_journal);
        archivo_journal = NULL;
    }
    free(path_archivo_journal);
    path_archivo_journal = NULL;
}

uint32_t journal_iniciar_asiento(void) {
    pthread_mutex_lock(&mutex_journal);
    uint32_t id = proximo_id_asiento++;

    fprintf(archivo_journal, "RECORD_STARTED: %u\n", id);
    sincronizar_journal_en_disco();

    log_info(journal_logger, "## Asiento iniciado: %u", id);

    pthread_mutex_unlock(&mutex_journal);
    return id;
}

void journal_registrar_op_dir(uint32_t id, uint32_t nro_entrada, const char* nombre, uint32_t tamanio, uint32_t primer_bloque, bool libre) {
    pthread_mutex_lock(&mutex_journal);

    if (libre) {
        fprintf(archivo_journal, "OP_DIR: Directorio %u - Entrada Libre\n", nro_entrada);
        log_info(journal_logger, "## Asiento: %u - Modificacion: Directorio %u - Entrada Libre", id, nro_entrada);
    } else {
        fprintf(archivo_journal, "OP_DIR: Directorio %u - Checkpoint \"%s\" - Tamaño %u - Bloque Inicial 0x%08X\n",
                nro_entrada, nombre, tamanio, primer_bloque);
        log_info(journal_logger, "## Asiento: %u - Modificacion: Directorio %u - Checkpoint \"%s\" - Tamaño %u - Bloque Inicial 0x%08X",
                 id, nro_entrada, nombre, tamanio, primer_bloque);
    }
    sincronizar_journal_en_disco();

    pthread_mutex_unlock(&mutex_journal);
}

void journal_registrar_op_fat(uint32_t id, uint32_t nro_bloque, uint32_t valor_siguiente) {
    pthread_mutex_lock(&mutex_journal);

    fprintf(archivo_journal, "OP_FAT: Entrada 0x%08X -> Valor 0x%08X\n", nro_bloque, valor_siguiente);
    log_info(journal_logger, "## Asiento: %u - Modificacion: Entrada 0x%08X -> Valor 0x%08X", id, nro_bloque, valor_siguiente);

    sincronizar_journal_en_disco();

    pthread_mutex_unlock(&mutex_journal);
}

void journal_registrar_op_write(uint32_t id, uint32_t nro_bloque, const void* contenido, uint32_t tam_bloque) {
    pthread_mutex_lock(&mutex_journal);

    char* hex_str = bytes_a_hex(contenido, tam_bloque);

    fprintf(archivo_journal, "OP_WRITE: Bloque 0x%08X - Contenido: %s\n", nro_bloque, hex_str);
    log_info(journal_logger, "## Asiento: %u - Modificacion: Bloque 0x%08X - Contenido: %s", id, nro_bloque, hex_str);

    free(hex_str);
    sincronizar_journal_en_disco();

    pthread_mutex_unlock(&mutex_journal);
}

void journal_commit(uint32_t id) {
    pthread_mutex_lock(&mutex_journal);

    if (retardo_commit_ms > 0) {
        usleep(retardo_commit_ms * 1000);
    }

    fprintf(archivo_journal, "RECORD_COMMITED %u\n", id);
    log_info(journal_logger, "## Nueva marca en asiento: %u: - COMMIT", id);

    sincronizar_journal_en_disco();

    pthread_mutex_unlock(&mutex_journal);
}

void journal_applied(uint32_t id) {
    pthread_mutex_lock(&mutex_journal);

    fprintf(archivo_journal, "RECORD_APPLIED %u\n", id);
    log_info(journal_logger, "## Nueva marca en asiento: %u: - APPLIED", id);

    sincronizar_journal_en_disco();

    pthread_mutex_unlock(&mutex_journal);
}

void journal_recuperar(t_callback_aplicar_dir cb_dir, t_callback_aplicar_fat cb_fat, t_callback_aplicar_write cb_write, uint32_t tam_bloque) {
    if (archivo_journal == NULL) return;

    fseek(archivo_journal, 0, SEEK_SET);

    t_callbacks_recuperacion cbs = {
        .dir = cb_dir,
        .fat = cb_fat,
        .write = cb_write,
        .tam_bloque = tam_bloque
    };
    t_asiento_recuperacion asiento = {
        .id = -1,
        .tiene_commit = false,
        .tiene_applied = false,
        .operaciones = list_create()
    };

    char linea[4096];
    while (fgets(linea, sizeof(linea), archivo_journal) != NULL) {
        procesar_linea_recuperacion(linea, &asiento, &cbs);
    }

    verificar_asiento_leido(&asiento, &cbs);
    list_destroy_and_destroy_elements(asiento.operaciones, free);

    // Dejar el puntero al final para futuras escrituras
    fseek(archivo_journal, 0, SEEK_END);
}
