#include "filesystem.h"
#include "journal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <commons/string.h>
#include <pthread.h>

// // // // // // // // // // // //   VARIABLES PRIVADAS   // // // // // // // // // // // //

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


// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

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

// Busca un Checkpoint por nombre en el directorio. Si lo encuentra, devuelve true y completa el bloque, el offset dentro del bloque y la copia de la entrada.
static bool buscar_entrada_directorio(const char* nombre, uint32_t* out_bloque, uint32_t* out_offset, t_entrada_directorio* out_entrada) {
    uint32_t entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    void* buffer_bloque = malloc(tam_bloque);

    for (uint32_t b = 0; b < bloques_directorio; b++) {
        uint32_t nro_bloque = bloque_inicio_directorio + b;
        leer_bloque(nro_bloque, buffer_bloque);

        for (uint32_t e = 0; e < entradas_por_bloque; e++) {
            uint32_t offset = e * sizeof(t_entrada_directorio);
            t_entrada_directorio* entrada = (t_entrada_directorio*)((char*)buffer_bloque + offset);

            if (entrada->estado == 1 && strncmp(entrada->nombre, nombre, 23) == 0) {
                if (out_bloque) *out_bloque = nro_bloque;
                if (out_offset) *out_offset = offset;
                if (out_entrada) memcpy(out_entrada, entrada, sizeof(t_entrada_directorio));
                free(buffer_bloque);
                return true;
            }
        }
    }

    free(buffer_bloque);
    return false;
}

// Busca la primera entrada libre (estado == 0) en el directorio.
static bool buscar_entrada_libre_directorio(uint32_t* out_bloque, uint32_t* out_offset) {
    uint32_t entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    void* buffer_bloque = malloc(tam_bloque);

    for (uint32_t b = 0; b < bloques_directorio; b++) {
        uint32_t nro_bloque = bloque_inicio_directorio + b;
        leer_bloque(nro_bloque, buffer_bloque);

        for (uint32_t e = 0; e < entradas_por_bloque; e++) {
            uint32_t offset = e * sizeof(t_entrada_directorio);
            t_entrada_directorio* entrada = (t_entrada_directorio*)((char*)buffer_bloque + offset);

            if (entrada->estado == 0) {
                *out_bloque = nro_bloque;
                *out_offset = offset;
                free(buffer_bloque);
                return true;
            }
        }
    }

    free(buffer_bloque);
    return false;
}

// Cuenta cuántos bloques libres hay actualmente en la tabla FAT.
static uint32_t contar_bloques_libres(void) {
    uint32_t libres = 0;
    for (uint32_t i = bloque_inicio_datos; i < cant_bloques; i++) {
        if (tabla_fat[i] == FAT_FREE) {
            libres++;
        }
    }
    return libres;
}

// Recorre la cadena de bloques de un archivo en la tabla FAT y los marca como libres.
static void liberar_cadena_fat(uint32_t primer_bloque) {
    uint32_t actual = primer_bloque;

    while (actual >= bloque_inicio_datos && actual < cant_bloques) {
        uint32_t siguiente = tabla_fat[actual] & FAT_MASK;
        tabla_fat[actual] = FAT_FREE;
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", actual, FAT_FREE);

        if (siguiente == FAT_EOF || siguiente == FAT_FREE || siguiente == FAT_RESERVED) {
            break;
        }
        actual = siguiente;
    }
}

// // Callbacks usados por journal_recuperar() para re-aplicar asientos inconclusos // //

static void aplicar_fat(uint32_t nro_bloque, uint32_t valor) {
    if (nro_bloque >= bloque_inicio_datos && nro_bloque < cant_bloques) {
        tabla_fat[nro_bloque] = valor;
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", nro_bloque, valor);
        sincronizar_fat();
    }
}

static void aplicar_write(uint32_t nro_bloque, const void* buffer) {
    if (nro_bloque >= bloque_inicio_datos && nro_bloque < cant_bloques) {
        escribir_bloque(nro_bloque, buffer);
    }
}

static void aplicar_dir(uint32_t nro_entrada, const char* nombre, uint32_t tamanio, uint32_t primer_bloque, bool libre) {
    uint32_t entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    uint32_t nro_bloque_dir = bloque_inicio_directorio + (nro_entrada / entradas_por_bloque);
    uint32_t offset_dir = (nro_entrada % entradas_por_bloque) * sizeof(t_entrada_directorio);

    void* buffer_dir = malloc(tam_bloque);
    leer_bloque(nro_bloque_dir, buffer_dir);

    if (libre) {
        memset((char*)buffer_dir + offset_dir, 0, sizeof(t_entrada_directorio));
    } else {
        t_entrada_directorio nueva_entrada;
        memset(&nueva_entrada, 0, sizeof(t_entrada_directorio));
        nueva_entrada.estado = 1;
        strncpy(nueva_entrada.nombre, nombre, sizeof(nueva_entrada.nombre) - 1);
        nueva_entrada.tamanio = tamanio;
        nueva_entrada.primer_bloque = primer_bloque;

        memcpy((char*)buffer_dir + offset_dir, &nueva_entrada, sizeof(t_entrada_directorio));
    }

    escribir_bloque(nro_bloque_dir, buffer_dir);
    free(buffer_dir);
}
// // ------------------------------------------------------------------------------- // //

static uint32_t calcular_indice_directorio(uint32_t nro_bloque_dir, uint32_t offset_dir) {
    uint32_t entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    uint32_t bloque_relativo = nro_bloque_dir - bloque_inicio_directorio;
    uint32_t entrada_en_bloque = offset_dir / sizeof(t_entrada_directorio);
    return (bloque_relativo * entradas_por_bloque) + entrada_en_bloque;
}

static void armar_bloque_datos(void* buffer_destino, const void* datos, uint32_t tamanio, uint32_t indice_bloque) {
    memset(buffer_destino, 0, tam_bloque);
    uint32_t bytes_restantes = tamanio - (indice_bloque * tam_bloque);
    uint32_t bytes_a_copiar = (bytes_restantes < tam_bloque) ? bytes_restantes : tam_bloque;
    memcpy(buffer_destino, (const char*)datos + (indice_bloque * tam_bloque), bytes_a_copiar);
}

// Inicia un asiento en el Journal, registra las modificaciones de una ELIMINACIÓN (OP_DIR y OP_FAT) y hace el COMMIT.
static uint32_t asentar_eliminacion_en_journal(uint32_t nro_entrada, const t_entrada_directorio* entrada) {
    uint32_t id = journal_iniciar_asiento();

    // 1. Escribe "OP_DIR: Directorio <nro_entrada> - Entrada Libre" en journal.txt
    journal_registrar_op_dir(id, nro_entrada, "", 0, 0, true);

    // 2. Escribe "OP_FAT: Entrada 0x... -> Valor 0x00000000" por cada bloque que ocupaba el archivo
    if (entrada->tamanio > 0) {
        uint32_t actual = entrada->primer_bloque;
        while (actual >= bloque_inicio_datos && actual < cant_bloques) {
            uint32_t siguiente = tabla_fat[actual] & FAT_MASK;
            journal_registrar_op_fat(id, actual, FAT_FREE);

            if (siguiente == FAT_EOF || siguiente == FAT_FREE || siguiente == FAT_RESERVED) {
                break;
            }
            actual = siguiente;
        }
    }

    // 3. Escribe "RECORD_COMMITED <id>"
    journal_commit(id);
    return id;
}

// Inicia un asiento en el Journal, registra las modificaciones de un GUARDADO (OP_DIR, OP_FAT y OP_WRITE) y hace el COMMIT.
static uint32_t asentar_guardado_en_journal(uint32_t nro_entrada, const char* nombre, uint32_t tamanio, const void* datos, const uint32_t* bloques_asignados, uint32_t bloques_necesarios) {
    uint32_t id = journal_iniciar_asiento();
    uint32_t primer_bloque = (bloques_necesarios > 0) ? bloques_asignados[0] : 0;

    // 1. Escribe "OP_DIR: Directorio <nro> - Checkpoint "<nombre>" - Tamaño <tam> - Bloque Inicial 0x..."
    journal_registrar_op_dir(id, nro_entrada, nombre, tamanio, primer_bloque, false);

    // 2. Escribe "OP_FAT: Entrada 0x... -> Valor 0x..." por cada bloque asignado
    for (uint32_t i = 0; i < bloques_necesarios; i++) {
        uint32_t valor_fat = (i == bloques_necesarios - 1) ? FAT_EOF : bloques_asignados[i + 1];
        journal_registrar_op_fat(id, bloques_asignados[i], valor_fat);
    }

    // 3. Escribe "OP_WRITE: Bloque 0x... - Contenido: <hexa>" por cada bloque de datos
    if (bloques_necesarios > 0) {
        void* buffer_dato = malloc(tam_bloque);
        for (uint32_t i = 0; i < bloques_necesarios; i++) {
            armar_bloque_datos(buffer_dato, datos, tamanio, i);
            journal_registrar_op_write(id, bloques_asignados[i], buffer_dato, tam_bloque);
        }
        free(buffer_dato);
    }

    // 4. Escribe "RECORD_COMMITED <id>"
    journal_commit(id);
    return id;
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

bool fs_init(t_config* config, t_log* logger) {
    fs_logger = logger;

    char* path_storage = config_get_string_value(config, "PATH_STORAGE");
    cant_bloques = config_get_int_value(config, "CANT_BLOQUES");
    tam_bloque = config_get_int_value(config, "TAM_BLOQUE");
    bloques_directorio = config_get_int_value(config, "BLOQUES_DIRECTORIO");
    retardo_acceso_bloque = config_get_int_value(config, "RETARDO_ACCESO_BLOQUE");
    int retardo_commit = config_get_int_value(config, "RETARDO_COMMIT");

    // Crear carpeta PATH_STORAGE si no existe
    mkdir(path_storage, 0777);

    // Ruta completa al archivo del volumen
    path_archivo_volumen = string_from_format("%svolumen.dat", path_storage);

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
        journal_init(path_storage, retardo_commit, logger);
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
            journal_init(path_storage, retardo_commit, logger);
        } else {
            log_info(fs_logger, "Volumen montado correctamente: %s (Bloques: %u, Tam: %u)", FAT_MAGIC, sb.cant_bloques, sb.tam_bloque);

            // Cargar la FAT existente a memoria
            void* buffer_fat = malloc(bloques_fat * tam_bloque);
            for (uint32_t i = 0; i < bloques_fat; i++) {
                leer_bloque(bloque_inicio_fat + i, (char*)buffer_fat + (i * tam_bloque));
            }
            memcpy(tabla_fat, buffer_fat, cant_bloques * sizeof(uint32_t));
            free(buffer_fat);

            // Inicializar Journal y recuperar asientos inconclusos sobre el volumen montado
            if (journal_init(path_storage, retardo_commit, logger)) {
                journal_recuperar(aplicar_dir, aplicar_fat, aplicar_write, tam_bloque);
            }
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
    journal_destroy();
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
    printf("    - Tabla FAT:                %u bloques (%u a %u)\n", bloques_fat, bloque_inicio_fat, bloque_inicio_directorio - 1);
    printf("    - Directorio Raiz:          %u bloques (%u a %u)\n", bloques_directorio, bloque_inicio_directorio, bloque_inicio_datos - 1);
    printf("  Bloques de Datos Totales:     %u (del %u al %u)\n", bloques_datos_totales, bloque_inicio_datos, cant_bloques - 1);
    printf("    - Libres:                   %u\n", bloques_datos_libres);
    printf("    - Ocupados:                 %u\n", bloques_datos_ocupados);
    printf("  Entradas Máx. Directorio:     %u archivos\n", cant_entradas_directorio);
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
        leer_bloque(bloque_inicio_directorio + b, buffer_bloque);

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

bool fs_eliminar_checkpoint(const char* nombre, uint32_t* out_tamanio) {
    pthread_mutex_lock(&mutex_fs);

    if (!archivo_volumen) {
        printf("Error: File System no inicializado.\n");
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    uint32_t nro_bloque_dir = 0;
    uint32_t offset_dir = 0;
    t_entrada_directorio entrada;

    if (!buscar_entrada_directorio(nombre, &nro_bloque_dir, &offset_dir, &entrada)) {
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    if (out_tamanio != NULL) {
        *out_tamanio = entrada.tamanio;
    }

    // Paso 1 (Journal): Iniciar asiento, registrar operaciones y hacer COMMIT
    uint32_t nro_entrada = calcular_indice_directorio(nro_bloque_dir, offset_dir);
    uint32_t id_asiento = asentar_eliminacion_en_journal(nro_entrada, &entrada);

    // Paso 2 (Filesystem): Liberar todos los bloques de la cadena en la FAT y sincronizar a disco
    if (entrada.tamanio > 0) {
        liberar_cadena_fat(entrada.primer_bloque);
        sincronizar_fat();
    }

    // Marcar la entrada de directorio como libre (estado = 0) y reescribir el bloque
    void* buffer_bloque = malloc(tam_bloque);
    leer_bloque(nro_bloque_dir, buffer_bloque);
    memset((char*)buffer_bloque + offset_dir, 0, sizeof(t_entrada_directorio));
    escribir_bloque(nro_bloque_dir, buffer_bloque);
    free(buffer_bloque);

    // Paso 3 (Journal): Marcar el asiento como APPLIED
    journal_applied(id_asiento);

    pthread_mutex_unlock(&mutex_fs);
    return true;
}

bool fs_guardar_checkpoint(const char* nombre, const void* datos, uint32_t tamanio) {
    pthread_mutex_lock(&mutex_fs);

    if (!archivo_volumen) {
        printf("Error: File System no inicializado.\n");
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    uint32_t nro_bloque_dir = 0;
    uint32_t offset_dir = 0;
    t_entrada_directorio entrada_existente;
    bool ya_existe = buscar_entrada_directorio(nombre, &nro_bloque_dir, &offset_dir, &entrada_existente);

    if (!ya_existe && !buscar_entrada_libre_directorio(&nro_bloque_dir, &offset_dir)) {
        log_error(fs_logger, "## ERROR - Directorio lleno al intentar guardar: %s", nombre);
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    // Calcular bloques necesarios y verificar espacio (contando los que liberaría si ya existe)
    uint32_t bloques_necesarios = (tamanio == 0) ? 0 : (tamanio + tam_bloque - 1) / tam_bloque;
    uint32_t bloques_actuales = (ya_existe && entrada_existente.tamanio > 0)
                                    ? (entrada_existente.tamanio + tam_bloque - 1) / tam_bloque
                                    : 0;

    if (contar_bloques_libres() + bloques_actuales < bloques_necesarios) {
        log_error(fs_logger, "## ERROR - Falta de espacio en FAT al intentar guardar: %s", nombre);
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    // Si ya existía, liberar su cadena anterior antes de asignar los nuevos bloques
    if (ya_existe && entrada_existente.tamanio > 0) {
        liberar_cadena_fat(entrada_existente.primer_bloque);
    }

    uint32_t primer_bloque = 0;
    uint32_t* bloques_asignados = NULL;

    if (bloques_necesarios > 0) {
        bloques_asignados = malloc(bloques_necesarios * sizeof(uint32_t));
        uint32_t asignados = 0;

        for (uint32_t i = bloque_inicio_datos; i < cant_bloques && asignados < bloques_necesarios; i++) {
            if (tabla_fat[i] == FAT_FREE) {
                bloques_asignados[asignados++] = i;
            }
        }
        primer_bloque = bloques_asignados[0];
    }

    // Paso 1 (Journal): Iniciar asiento, registrar operaciones y hacer COMMIT antes de escribir en el volumen
    uint32_t nro_entrada = calcular_indice_directorio(nro_bloque_dir, offset_dir);
    uint32_t id_asiento = asentar_guardado_en_journal(nro_entrada, nombre, tamanio, datos, bloques_asignados, bloques_necesarios);

    // Paso 2 (Filesystem): Encadenar los bloques en la FAT y escribir los datos en disco
    if (bloques_necesarios > 0) {
        void* buffer_dato = malloc(tam_bloque);
        for (uint32_t i = 0; i < bloques_necesarios; i++) {
            uint32_t bloque_actual = bloques_asignados[i];
            uint32_t valor_fat = (i == bloques_necesarios - 1) ? FAT_EOF : bloques_asignados[i + 1];

            tabla_fat[bloque_actual] = valor_fat;
            log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", bloque_actual, valor_fat);

            armar_bloque_datos(buffer_dato, datos, tamanio, i);
            escribir_bloque(bloque_actual, buffer_dato);
            log_info(fs_logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, bloque_actual);
        }

        free(buffer_dato);
        free(bloques_asignados);
    }

    // Sincronizar la FAT actualizada al disco
    sincronizar_fat();

    // Actualizar la entrada en el bloque del directorio
    t_entrada_directorio nueva_entrada;
    memset(&nueva_entrada, 0, sizeof(t_entrada_directorio));
    nueva_entrada.estado = 1;
    strncpy(nueva_entrada.nombre, nombre, sizeof(nueva_entrada.nombre) - 1);
    nueva_entrada.tamanio = tamanio;
    nueva_entrada.primer_bloque = primer_bloque;

    void* buffer_dir = malloc(tam_bloque);
    leer_bloque(nro_bloque_dir, buffer_dir);
    memcpy((char*)buffer_dir + offset_dir, &nueva_entrada, sizeof(t_entrada_directorio));
    escribir_bloque(nro_bloque_dir, buffer_dir);
    free(buffer_dir);

    // Paso 3 (Journal): Marcar el asiento como APPLIED
    journal_applied(id_asiento);

    pthread_mutex_unlock(&mutex_fs);
    return true;
}

bool fs_leer_checkpoint(const char* nombre, uint32_t cant_bytes, void** out_datos, uint32_t* out_leidos) {
    pthread_mutex_lock(&mutex_fs);

    if (!archivo_volumen) {
        printf("Error: File System no inicializado.\n");
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    t_entrada_directorio entrada;
    if (!buscar_entrada_directorio(nombre, NULL, NULL, &entrada)) {
        pthread_mutex_unlock(&mutex_fs);
        return false;
    }

    // Si cant_bytes == 0, leemos el archivo completo
    uint32_t bytes_objetivo = (cant_bytes == 0 || cant_bytes > entrada.tamanio) ? entrada.tamanio : cant_bytes;
    if (bytes_objetivo == 0) {
        *out_datos = NULL;
        *out_leidos = 0;
        pthread_mutex_unlock(&mutex_fs);
        return true;
    }

    uint8_t* resultado = malloc(bytes_objetivo);
    void* buffer_bloque = malloc(tam_bloque);
    uint32_t leidos = 0;
    uint32_t actual = entrada.primer_bloque;

    while (leidos < bytes_objetivo && actual >= bloque_inicio_datos && actual < cant_bloques) {
        leer_bloque(actual, buffer_bloque);
        log_info(fs_logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, actual);

        uint32_t faltan = bytes_objetivo - leidos;
        uint32_t a_copiar = (faltan < tam_bloque) ? faltan : tam_bloque;
        memcpy(resultado + leidos, buffer_bloque, a_copiar);
        leidos += a_copiar;

        uint32_t siguiente = tabla_fat[actual] & FAT_MASK;
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", actual, siguiente);

        if (siguiente == FAT_EOF || siguiente == FAT_FREE || siguiente == FAT_RESERVED) {
            break;
        }
        actual = siguiente;
    }

    free(buffer_bloque);
    *out_datos = resultado;
    *out_leidos = leidos;

    pthread_mutex_unlock(&mutex_fs);
    return true;
}
