#include "filesystem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <commons/string.h>
#include <pthread.h>

// Variables administrativas internas del File System
static t_log* fs_logger = NULL;
static FILE* archivo_volumen = NULL;
static char* path_archivo_volumen = NULL;

// Parámetros de configuración
static uint32_t tam_bloque = 0;
static uint32_t cant_bloques = 0;
static uint32_t bloques_directorio = 0;
static int retardo_acceso_bloque = 0;

// Cálculos de las regiones
static uint32_t bloque_inicio_fat = 1;
static uint32_t bloques_fat = 0;
static uint32_t bloque_inicio_directorio = 0;
static uint32_t bloque_inicio_datos = 0;
static uint32_t cant_entradas_directorio = 0;

// Copia en memoria de la tabla FAT para acceso rápido y control
static uint32_t* tabla_fat = NULL;

// Mutex para sincronizar accesos concurrentes al volumen
static pthread_mutex_t mutex_fs = PTHREAD_MUTEX_INITIALIZER;

static void simular_retardo_bloque(void) {
    if (retardo_acceso_bloque > 0) {
        usleep(retardo_acceso_bloque * 1000);
    }
}

// Escribe un bloque completo en el archivo de volumen.
static void escribir_bloque(uint32_t nro_bloque, const void* buffer) {
    simular_retardo_bloque();
    fseek(archivo_volumen, (long)nro_bloque * tam_bloque, SEEK_SET);
    fwrite(buffer, 1, tam_bloque, archivo_volumen);
    fflush(archivo_volumen);
}

// Lee un bloque completo del archivo de volumen.
static void leer_bloque(uint32_t nro_bloque, void* buffer) {
    simular_retardo_bloque();
    fseek(archivo_volumen, (long)nro_bloque * tam_bloque, SEEK_SET);
    fread(buffer, 1, tam_bloque, archivo_volumen);
}

// Escribe la tabla FAT completa al archivo de volumen.
static void sincronizar_fat(void) {
    size_t tamanio_fat_bytes = cant_bloques * sizeof(uint32_t);
    void* buffer = calloc(bloques_fat, tam_bloque);
    if (!buffer) return;

    memcpy(buffer, tabla_fat, tamanio_fat_bytes);

    for (uint32_t i = 0; i < bloques_fat; i++) {
        escribir_bloque(bloque_inicio_fat + i, (char*)buffer + (i * tam_bloque));
    }

    free(buffer);
}

// Formatea el volumen escribiendo Superbloque, FAT y Directorio vacío.
static void fs_formatear(void) {
    log_info(fs_logger, "Formateando volumen FAT32_TRAIN...");

    // 1. Escribir Superbloque (Bloque 0)
    void* bloque_0 = calloc(1, tam_bloque);
    t_superbloque sb = {
        .tam_bloque = tam_bloque,
        .cant_bloques = cant_bloques,
        .bloques_directorio = bloques_directorio
    };
    memcpy(sb.magic, FAT_MAGIC, FAT_MAGIC_LEN);

    memcpy(bloque_0, &sb, sizeof(t_superbloque));
    escribir_bloque(0, bloque_0);
    free(bloque_0);

    // 2. Inicializar la tabla FAT en memoria
    for (uint32_t i = 0; i < cant_bloques; i++) {
        if (i < bloque_inicio_datos) {
            tabla_fat[i] = FAT_RESERVED; // Superbloque, FAT y Directorio
        } else {
            tabla_fat[i] = FAT_FREE;     // Bloques de datos disponibles
        }
    }

    // Escribir la tabla FAT a disco
    sincronizar_fat();

    // 3. Inicializar Directorio Raíz con ceros (todas las entradas libres)
    void* bloque_vacio = calloc(1, tam_bloque);
    for (uint32_t i = 0; i < bloques_directorio; i++) {
        escribir_bloque(bloque_inicio_directorio + i, bloque_vacio);
    }
    free(bloque_vacio);

    log_info(fs_logger, "Formateo completado exitosamente: %u bloques de datos disponibles.",
             cant_bloques - bloque_inicio_datos);
}

bool fs_init(t_config* config, t_log* logger) {
    fs_logger = logger;

    char* path_storage = config_get_string_value(config, "PATH_STORAGE");
    cant_bloques = config_get_int_value(config, "CANT_BLOQUES");
    tam_bloque = config_get_int_value(config, "TAM_BLOQUE");
    bloques_directorio = config_get_int_value(config, "BLOQUES_DIRECTORIO");
    retardo_acceso_bloque = config_get_int_value(config, "RETARDO_ACCESO_BLOQUE");

    // Crear carpeta PATH_STORAGE si no existe
    mkdir(path_storage, 0777);

    // Ruta completa al archivo del volumen
    if (string_ends_with(path_storage, "/")) {
        path_archivo_volumen = string_from_format("%svolumen.dat", path_storage);
    } else {
        path_archivo_volumen = string_from_format("%s/volumen.dat", path_storage);
    }

    // Calcular dimensiones de las regiones
    size_t tamanio_fat_bytes = cant_bloques * sizeof(uint32_t);
    bloques_fat = (tamanio_fat_bytes + tam_bloque - 1) / tam_bloque;
    bloque_inicio_fat = 1;
    bloque_inicio_directorio = bloque_inicio_fat + bloques_fat;
    bloque_inicio_datos = bloque_inicio_directorio + bloques_directorio;
    cant_entradas_directorio = (bloques_directorio * tam_bloque) / sizeof(t_entrada_directorio);

    if (bloque_inicio_datos >= cant_bloques) {
        log_error(fs_logger, "Error: Las estructuras administrativas superan el tamaño del disco.");
        return false;
    }

    // Reservar espacio para la tabla FAT en memoria
    tabla_fat = malloc(cant_bloques * sizeof(uint32_t));

    // Verificar si el archivo ya existe
    bool archivo_existe = (access(path_archivo_volumen, F_OK) == 0);

    if (!archivo_existe) {
        // Crear archivo nuevo y redimensionar
        archivo_volumen = fopen(path_archivo_volumen, "wb+");
        if (!archivo_volumen) {
            log_error(fs_logger, "No se pudo crear el archivo de volumen en %s", path_archivo_volumen);
            return false;
        }
        int fd = fileno(archivo_volumen);
        if (ftruncate(fd, (off_t)cant_bloques * tam_bloque) != 0) {
            log_error(fs_logger, "Error al truncar el archivo de volumen");
            return false;
        }

        fs_formatear();
    } else {
        // Abrir archivo existente
        archivo_volumen = fopen(path_archivo_volumen, "rb+");
        if (!archivo_volumen) {
            log_error(fs_logger, "No se pudo abrir el archivo de volumen existente en %s", path_archivo_volumen);
            return false;
        }

        // Leer Superbloque del Bloque 0
        void* bloque_0 = malloc(tam_bloque);
        leer_bloque(0, bloque_0);
        t_superbloque sb;
        memcpy(&sb, bloque_0, sizeof(t_superbloque));
        free(bloque_0);

        // Validar firma
        if (memcmp(sb.magic, FAT_MAGIC, FAT_MAGIC_LEN) != 0) {
            log_error(fs_logger, "Volumen corrupto o desconocido (Magic inválido). Re-formateando...");
            fs_formatear();
        } else {
            log_info(fs_logger, "Volumen montado correctamente: %s (Bloques: %u, Tam: %u)", FAT_MAGIC, sb.cant_bloques, sb.tam_bloque);

            // Cargar la FAT existente a memoria
            void* buffer_fat = malloc(bloques_fat * tam_bloque);
            for (uint32_t i = 0; i < bloques_fat; i++) {
                leer_bloque(bloque_inicio_fat + i, (char*)buffer_fat + (i * tam_bloque));
            }
            memcpy(tabla_fat, buffer_fat, cant_bloques * sizeof(uint32_t));
            free(buffer_fat);
        }
    }

    return true;
}

void fs_destroy(void) {
    if (archivo_volumen != NULL) {
        fclose(archivo_volumen);
        archivo_volumen = NULL;
    }
    if (tabla_fat != NULL) {
        free(tabla_fat);
        tabla_fat = NULL;
    }
    if (path_archivo_volumen != NULL) {
        free(path_archivo_volumen);
        path_archivo_volumen = NULL;
    }
}

void fs_cmd_info(void) {
    pthread_mutex_lock(&mutex_fs);

    if (!archivo_volumen) {
        printf("Error: File System no inicializado.\n");
        pthread_mutex_unlock(&mutex_fs);
        return;
    }

    // 1. Leer el superbloque directamente del bloque 0
    void* buffer_sb = malloc(tam_bloque);
    leer_bloque(0, buffer_sb);
    t_superbloque sb;
    memcpy(&sb, buffer_sb, sizeof(t_superbloque));
    free(buffer_sb);

    char magic_str[FAT_MAGIC_LEN + 1];
    memcpy(magic_str, sb.magic, FAT_MAGIC_LEN);
    magic_str[FAT_MAGIC_LEN] = '\0';

    // 2. Contabilizar bloques de datos libres y ocupados
    uint32_t bloques_datos_totales = cant_bloques - bloque_inicio_datos;
    uint32_t bloques_datos_libres = 0;
    uint32_t bloques_datos_ocupados = 0;

    for (uint32_t i = bloque_inicio_datos; i < cant_bloques; i++) {
        if (tabla_fat[i] == FAT_FREE) {
            bloques_datos_libres++;
        } else {
            bloques_datos_ocupados++;
        }
    }

    // 3. Imprimir información human-readable
    printf("\n================ SUPERBLOQUE ================\n");
    printf("  Magic Number:                 %s\n", magic_str);
    printf("  Tamaño de Bloque:             %u bytes\n", sb.tam_bloque);
    printf("  Cantidad Total de Bloques:    %u\n", sb.cant_bloques);
    printf("  Bloques de Directorio:        %u\n", sb.bloques_directorio);
    printf("---------------------------------------------\n");
    printf("  Bloques Reservados (Admin):   %u (0 a %u)\n", bloque_inicio_datos, bloque_inicio_datos - 1);
    printf("    - Superbloque:              1 bloque  (0)\n");
    printf("    - Tabla FAT:                %u bloques (%u a %u)\n", bloques_fat, bloque_inicio_fat, bloque_inicio_dir - 1);
    printf("    - Directorio Raiz:          %u bloques (%u a %u)\n", bloques_directorio, bloque_inicio_dir, bloque_inicio_datos - 1);
    printf("  Bloques de Datos Totales:     %u (del %u al %u)\n", bloques_datos_totales, bloque_inicio_datos, cant_bloques - 1);
    printf("    - Libres:                   %u\n", bloques_datos_libres);
    printf("    - Ocupados:                 %u\n", bloques_datos_ocupados);
    printf("  Entradas Máx. Directorio:     %u archivos\n", cant_entradas_dir);
    printf("=============================================\n\n");

    pthread_mutex_unlock(&mutex_fs);
}

void fs_cmd_ls(void) {
    pthread_mutex_lock(&mutex_fs);

    if (!archivo_volumen) {
        printf("Error: File System no inicializado.\n");
        pthread_mutex_unlock(&mutex_fs);
        return;
    }

    printf("\n%-4s | %-24s | %-12s | %-16s\n", "IDX", "NOMBRE CHECKPOINT", "TAMANIO (B)", "PRIMER BLOQUE");
    printf("-----+--------------------------+--------------+----------------\n");

    uint32_t entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    void* buffer_bloque = malloc(tam_bloque);
    uint32_t archivos_encontrados = 0;
    uint32_t idx_global = 0;

    for (uint32_t b = 0; b < bloques_directorio; b++) {
        leer_bloque(bloque_inicio_dir + b, buffer_bloque);

        for (uint32_t e = 0; e < entradas_por_bloque; e++) {
            t_entrada_directorio* entrada = (t_entrada_directorio*)((char*)buffer_bloque + (e * sizeof(t_entrada_directorio)));

            if (entrada->estado == 1) { // Entrada ocupada
                printf("[%02u] | %-24s | %-12u | 0x%08X (%u)\n", 
                    idx_global,
                    entrada->nombre,
                    entrada->tamanio,
                    entrada->primer_bloque,
                    entrada->primer_bloque);
                archivos_encontrados++;
            }
            idx_global++;
        }
    }

    free(buffer_bloque);

    if (archivos_encontrados == 0) {
        printf("  (Directorio vacio - no hay Checkpoints guardados)\n");
    }
    printf("Total: %u archivo(s) registrado(s).\n\n", archivos_encontrados);

    pthread_mutex_unlock(&mutex_fs);
}
