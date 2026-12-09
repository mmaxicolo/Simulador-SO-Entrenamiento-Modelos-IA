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

// true mientras se esta recuperando el journal. En ese modo los cambios de la
// FAT se acumulan solo en memoria y se escriben una sola vez al final: si no,
// se reescribe la FAT completa por cada entrada recuperada y la recuperacion
// tarda 25 segundos en vez de 6.
static bool en_recuperacion = false;


// // // // // // // // // // // //   FUNCIONES AUXILIARES (STATIC)   // // // // // // // // // // // //

static uint32_t min_u32(uint32_t a, uint32_t b) {
    return (a < b) ? a : b;
}

static uint32_t cantidad_bloques_para_tamanio(uint32_t tamanio) {
    return (tamanio == 0) ? 0 : (tamanio + tam_bloque - 1) / tam_bloque;
}

static bool es_bloque_datos_valido(uint32_t nro_bloque) {
    return nro_bloque >= bloque_inicio_datos && nro_bloque < cant_bloques;
}

static bool es_fin_cadena_fat(uint32_t valor) {
    return valor == FAT_EOF || valor == FAT_FREE || valor == FAT_RESERVED;
}

static uint32_t siguiente_bloque_fat(uint32_t nro_bloque) {
    return tabla_fat[nro_bloque] & FAT_MASK;
}

static uint32_t entradas_por_bloque_dir(void) {
    return tam_bloque / sizeof(t_entrada_directorio);
}

static bool reportar_fs_no_inicializado(void) {
    printf("Error: File System no inicializado.\n");
    return false;
}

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

static void leer_superbloque(t_superbloque* out_sb) {
    void* buffer_sb = malloc(tam_bloque);
    leer_bloque(0, buffer_sb);
    memcpy(out_sb, buffer_sb, sizeof(t_superbloque));
    free(buffer_sb);
}

static void escribir_superbloque(void) {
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

static void cargar_fat_desde_disco(void) {
    void* buffer_fat = malloc(bloques_fat * tam_bloque);
    for (uint32_t i = 0; i < bloques_fat; i++) {
        leer_bloque(bloque_inicio_fat + i, (char*)buffer_fat + (i * tam_bloque));
    }
    memcpy(tabla_fat, buffer_fat, cant_bloques * sizeof(uint32_t));
    free(buffer_fat);
}

static void inicializar_tabla_fat(void) {
    for (uint32_t i = 0; i < cant_bloques; i++) {
        tabla_fat[i] = (i < bloque_inicio_datos) ? FAT_RESERVED : FAT_FREE;
    }
    sincronizar_fat();
}

static void inicializar_directorio_vacio(void) {
    void* bloque_vacio = calloc(1, tam_bloque);
    for (uint32_t i = 0; i < bloques_directorio; i++) {
        escribir_bloque(bloque_inicio_directorio + i, bloque_vacio);
    }
    free(bloque_vacio);
}

// Formatea el volumen escribiendo Superbloque, FAT y Directorio vacío.
static void fs_formatear(void) {
    log_info(fs_logger, "Formateando volumen FAT32_TRAIN...");

    escribir_superbloque();
    inicializar_tabla_fat();
    inicializar_directorio_vacio();

    log_info(fs_logger, "Formateo completado exitosamente: %u bloques de datos disponibles.",
             cant_bloques - bloque_inicio_datos);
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

    while (es_bloque_datos_valido(actual)) {
        uint32_t siguiente = siguiente_bloque_fat(actual);
        tabla_fat[actual] = FAT_FREE;
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", actual, FAT_FREE);

        if (es_fin_cadena_fat(siguiente)) {
            break;
        }
        actual = siguiente;
    }
}

static uint32_t calcular_indice_directorio(uint32_t nro_bloque_dir, uint32_t offset_dir) {
    uint32_t bloque_relativo = nro_bloque_dir - bloque_inicio_directorio;
    uint32_t entrada_en_bloque = offset_dir / sizeof(t_entrada_directorio);
    return (bloque_relativo * entradas_por_bloque_dir()) + entrada_en_bloque;
}

static void calcular_ubicacion_directorio(uint32_t nro_entrada, uint32_t* out_bloque, uint32_t* out_offset) {
    uint32_t por_bloque = entradas_por_bloque_dir();
    *out_bloque = bloque_inicio_directorio + (nro_entrada / por_bloque);
    *out_offset = (nro_entrada % por_bloque) * sizeof(t_entrada_directorio);
}

static t_entrada_directorio construir_entrada_directorio(const char* nombre, uint32_t tamanio, uint32_t primer_bloque) {
    t_entrada_directorio entrada;
    memset(&entrada, 0, sizeof(t_entrada_directorio));
    entrada.estado = 1;
    strncpy(entrada.nombre, nombre, sizeof(entrada.nombre) - 1);
    entrada.tamanio = tamanio;
    entrada.primer_bloque = primer_bloque;
    return entrada;
}

// Reescribe una entrada en el directorio; si nueva_entrada es NULL, marca la entrada como libre (ceros).
static void persistir_entrada_directorio(uint32_t nro_bloque_dir, uint32_t offset_dir, const t_entrada_directorio* nueva_entrada) {
    void* buffer_dir = malloc(tam_bloque);
    leer_bloque(nro_bloque_dir, buffer_dir);

    if (nueva_entrada == NULL) {
        memset((char*)buffer_dir + offset_dir, 0, sizeof(t_entrada_directorio));
    } else {
        memcpy((char*)buffer_dir + offset_dir, nueva_entrada, sizeof(t_entrada_directorio));
    }

    escribir_bloque(nro_bloque_dir, buffer_dir);
    free(buffer_dir);
}

static bool es_entrada_con_nombre(const t_entrada_directorio* entrada, const char* nombre) {
    return entrada->estado == 1 && strncmp(entrada->nombre, nombre, 23) == 0;
}

static bool es_entrada_libre(const t_entrada_directorio* entrada, const char* nombre) {
    (void)nombre;
    return entrada->estado == 0;
}

static bool buscar_entrada_con_criterio(
    bool (*criterio)(const t_entrada_directorio*, const char*),
    const char* nombre,
    uint32_t* out_bloque,
    uint32_t* out_offset,
    t_entrada_directorio* out_entrada
) {
    uint32_t por_bloque = entradas_por_bloque_dir();
    void* buffer_bloque = malloc(tam_bloque);

    for (uint32_t b = 0; b < bloques_directorio; b++) {
        uint32_t nro_bloque = bloque_inicio_directorio + b;
        leer_bloque(nro_bloque, buffer_bloque);

        for (uint32_t e = 0; e < por_bloque; e++) {
            uint32_t offset = e * sizeof(t_entrada_directorio);
            t_entrada_directorio* entrada = (t_entrada_directorio*)((char*)buffer_bloque + offset);

            if (criterio(entrada, nombre)) {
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

static bool buscar_entrada_directorio(const char* nombre, uint32_t* out_bloque, uint32_t* out_offset, t_entrada_directorio* out_entrada) {
    return buscar_entrada_con_criterio(es_entrada_con_nombre, nombre, out_bloque, out_offset, out_entrada);
}

static bool buscar_entrada_libre_directorio(uint32_t* out_bloque, uint32_t* out_offset) {
    return buscar_entrada_con_criterio(es_entrada_libre, NULL, out_bloque, out_offset, NULL);
}

// // Callbacks usados por journal_recuperar() para re-aplicar asientos inconclusos // //

static void aplicar_fat(uint32_t nro_bloque, uint32_t valor) {
    if (es_bloque_datos_valido(nro_bloque)) {
        tabla_fat[nro_bloque] = valor;
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", nro_bloque, valor);

        // En operacion normal la FAT se persiste en el momento.
        // En recuperacion se persiste una sola vez, al terminar (ver
        // montar_volumen_existente): si no, cada entrada recuperada
        // reescribe los 64 bloques de la FAT y tarda 6,4 s cada una.
        if (!en_recuperacion) {
            sincronizar_fat();
        }
    }
}

static void aplicar_write(uint32_t nro_bloque, const void* buffer) {
    if (es_bloque_datos_valido(nro_bloque)) {
        escribir_bloque(nro_bloque, buffer);
    }
}

static void aplicar_dir(uint32_t nro_entrada, const char* nombre, uint32_t tamanio, uint32_t primer_bloque, bool libre) {
    uint32_t nro_bloque_dir = 0;
    uint32_t offset_dir = 0;
    calcular_ubicacion_directorio(nro_entrada, &nro_bloque_dir, &offset_dir);

    if (libre) {
        persistir_entrada_directorio(nro_bloque_dir, offset_dir, NULL);
    } else {
        t_entrada_directorio nueva_entrada = construir_entrada_directorio(nombre, tamanio, primer_bloque);
        persistir_entrada_directorio(nro_bloque_dir, offset_dir, &nueva_entrada);
    }
}
// // ------------------------------------------------------------------------------- // //

static void armar_bloque_datos(void* buffer_destino, const void* datos, uint32_t tamanio, uint32_t indice_bloque) {
    memset(buffer_destino, 0, tam_bloque);
    uint32_t bytes_restantes = tamanio - (indice_bloque * tam_bloque);
    uint32_t bytes_a_copiar = min_u32(bytes_restantes, tam_bloque);
    memcpy(buffer_destino, (const char*)datos + (indice_bloque * tam_bloque), bytes_a_copiar);
}

// Inicia un asiento en el Journal, registra las modificaciones de una ELIMINACIÓN (OP_DIR y OP_FAT) y hace el COMMIT.
static uint32_t asentar_eliminacion_en_journal(uint32_t nro_entrada, const t_entrada_directorio* entrada) {
    uint32_t id = journal_iniciar_asiento();

    journal_registrar_op_dir(id, nro_entrada, "", 0, 0, true);

    if (entrada->tamanio > 0) {
        uint32_t actual = entrada->primer_bloque;
        while (es_bloque_datos_valido(actual)) {
            uint32_t siguiente = siguiente_bloque_fat(actual);
            journal_registrar_op_fat(id, actual, FAT_FREE);

            if (es_fin_cadena_fat(siguiente)) {
                break;
            }
            actual = siguiente;
        }
    }

    journal_commit(id);
    return id;
}

// Inicia un asiento en el Journal, registra las modificaciones de un GUARDADO (OP_DIR, OP_FAT y OP_WRITE) y hace el COMMIT.
static uint32_t asentar_guardado_en_journal(uint32_t nro_entrada, const char* nombre, uint32_t tamanio, const void* datos, const uint32_t* bloques_asignados, uint32_t bloques_necesarios) {
    uint32_t id = journal_iniciar_asiento();
    uint32_t primer_bloque = (bloques_necesarios > 0) ? bloques_asignados[0] : 0;

    journal_registrar_op_dir(id, nro_entrada, nombre, tamanio, primer_bloque, false);

    for (uint32_t i = 0; i < bloques_necesarios; i++) {
        uint32_t valor_fat = (i == bloques_necesarios - 1) ? FAT_EOF : bloques_asignados[i + 1];
        journal_registrar_op_fat(id, bloques_asignados[i], valor_fat);
    }

    if (bloques_necesarios > 0) {
        void* buffer_dato = malloc(tam_bloque);
        for (uint32_t i = 0; i < bloques_necesarios; i++) {
            armar_bloque_datos(buffer_dato, datos, tamanio, i);
            journal_registrar_op_write(id, bloques_asignados[i], buffer_dato, tam_bloque);
        }
        free(buffer_dato);
    }

    journal_commit(id);
    return id;
}

static void cargar_configuracion_fs(t_config* config, char** out_path_storage, int* out_retardo_commit) {
    *out_path_storage = config_get_string_value(config, "PATH_STORAGE");
    cant_bloques = config_get_int_value(config, "CANT_BLOQUES");
    tam_bloque = config_get_int_value(config, "TAM_BLOQUE");
    bloques_directorio = config_get_int_value(config, "BLOQUES_DIRECTORIO");
    retardo_acceso_bloque = config_get_int_value(config, "RETARDO_ACCESO_BLOQUE");
    *out_retardo_commit = config_get_int_value(config, "RETARDO_COMMIT");

    mkdir(*out_path_storage, 0777);
    path_archivo_volumen = string_from_format("%svolumen.dat", *out_path_storage);
}

static bool calcular_layout_regiones(void) {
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

    return true;
}

static bool inicializar_volumen_nuevo(const char* path_storage, int retardo_commit) {
    archivo_volumen = fopen(path_archivo_volumen, "wb+");
    if (!archivo_volumen) {
        log_error(fs_logger, "No se pudo crear el archivo de volumen en %s", path_archivo_volumen);
        return false;
    }

    if (ftruncate(fileno(archivo_volumen), (off_t)cant_bloques * tam_bloque) != 0) {
        log_error(fs_logger, "Error al truncar el archivo de volumen");
        return false;
    }

    fs_formatear();
    journal_init(path_storage, retardo_commit, fs_logger);
    return true;
}

static bool montar_volumen_existente(const char* path_storage, int retardo_commit) {
    archivo_volumen = fopen(path_archivo_volumen, "rb+");
    if (!archivo_volumen) {
        log_error(fs_logger, "No se pudo abrir el archivo de volumen existente en %s", path_archivo_volumen);
        return false;
    }

    t_superbloque sb;
    leer_superbloque(&sb);

    if (memcmp(sb.magic, FAT_MAGIC, FAT_MAGIC_LEN) != 0) {
        log_error(fs_logger, "Volumen corrupto o desconocido (Magic inválido). Re-formateando...");
        fs_formatear();
        journal_init(path_storage, retardo_commit, fs_logger);
        return true;
    }

    log_info(fs_logger, "Volumen montado correctamente: %s (Bloques: %u, Tam: %u)", FAT_MAGIC, sb.cant_bloques, sb.tam_bloque);
    cargar_fat_desde_disco();

    if (journal_init(path_storage, retardo_commit, fs_logger)) {
        // Durante la recuperacion la FAT se actualiza solo en memoria
        // (ver aplicar_fat) y se escribe una unica vez al final.
        en_recuperacion = true;
        journal_recuperar(aplicar_dir, aplicar_fat, aplicar_write, tam_bloque);
        en_recuperacion = false;

        // Persistir la FAT completa una sola vez (64 bloques x 100 ms = 6,4 s).
        sincronizar_fat();
    }

    return true;
}

static void imprimir_reporte_info(const t_superbloque* sb, uint32_t bloques_libres) {
    char magic_str[FAT_MAGIC_LEN + 1];
    memcpy(magic_str, sb->magic, FAT_MAGIC_LEN);
    magic_str[FAT_MAGIC_LEN] = '\0';

    uint32_t bloques_datos_totales = cant_bloques - bloque_inicio_datos;
    uint32_t bloques_datos_ocupados = bloques_datos_totales - bloques_libres;

    printf("\n================ SUPERBLOQUE ================\n");
    printf("  Magic Number:                 %s\n", magic_str);
    printf("  Tamaño de Bloque:             %u bytes\n", sb->tam_bloque);
    printf("  Cantidad Total de Bloques:    %u\n", sb->cant_bloques);
    printf("  Bloques de Directorio:        %u\n", sb->bloques_directorio);
    printf("---------------------------------------------\n");
    printf("  Bloques Reservados (Admin):   %u (0 a %u)\n", bloque_inicio_datos, bloque_inicio_datos - 1);
    printf("    - Superbloque:              1 bloque  (0)\n");
    printf("    - Tabla FAT:                %u bloques (%u a %u)\n", bloques_fat, bloque_inicio_fat, bloque_inicio_directorio - 1);
    printf("    - Directorio Raiz:          %u bloques (%u a %u)\n", bloques_directorio, bloque_inicio_directorio, bloque_inicio_datos - 1);
    printf("  Bloques de Datos Totales:     %u (del %u al %u)\n", bloques_datos_totales, bloque_inicio_datos, cant_bloques - 1);
    printf("    - Libres:                   %u\n", bloques_libres);
    printf("    - Ocupados:                 %u\n", bloques_datos_ocupados);
    printf("  Entradas Máx. Directorio:     %u archivos\n", cant_entradas_directorio);
    printf("=============================================\n\n");
}

static void cmd_info_interno(void) {
    t_superbloque sb;
    leer_superbloque(&sb);
    uint32_t libres = contar_bloques_libres();
    imprimir_reporte_info(&sb, libres);
}

static uint32_t imprimir_entradas_bloque_dir(uint32_t nro_bloque, uint32_t idx_base, void* buffer_bloque) {
    leer_bloque(nro_bloque, buffer_bloque);
    uint32_t por_bloque = entradas_por_bloque_dir();
    uint32_t encontradas = 0;

    for (uint32_t e = 0; e < por_bloque; e++) {
        t_entrada_directorio* entrada = (t_entrada_directorio*)((char*)buffer_bloque + (e * sizeof(t_entrada_directorio)));
        if (entrada->estado == 1) {
            printf("[%02u] | %-24s | %-12u | 0x%08X (%u)\n",
                   idx_base + e,
                   entrada->nombre,
                   entrada->tamanio,
                   entrada->primer_bloque,
                   entrada->primer_bloque);
            encontradas++;
        }
    }

    return encontradas;
}

static void cmd_ls_interno(void) {
    printf("\n%-4s | %-24s | %-12s | %-16s\n", "IDX", "NOMBRE CHECKPOINT", "TAMANIO (B)", "PRIMER BLOQUE");
    printf("-----+--------------------------+--------------+----------------\n");

    void* buffer_bloque = malloc(tam_bloque);
    uint32_t archivos_encontrados = 0;
    uint32_t por_bloque = entradas_por_bloque_dir();

    for (uint32_t b = 0; b < bloques_directorio; b++) {
        archivos_encontrados += imprimir_entradas_bloque_dir(bloque_inicio_directorio + b, b * por_bloque, buffer_bloque);
    }

    free(buffer_bloque);

    if (archivos_encontrados == 0) {
        printf("  (Directorio vacio - no hay Checkpoints guardados)\n");
    }
    printf("Total: %u archivo(s) registrado(s).\n\n", archivos_encontrados);
}

static bool eliminar_checkpoint_interno(const char* nombre, uint32_t* out_tamanio) {
    uint32_t nro_bloque_dir = 0;
    uint32_t offset_dir = 0;
    t_entrada_directorio entrada;

    if (!buscar_entrada_directorio(nombre, &nro_bloque_dir, &offset_dir, &entrada)) {
        return false;
    }

    if (out_tamanio != NULL) {
        *out_tamanio = entrada.tamanio;
    }

    // Paso 1 (Journal): Iniciar asiento, registrar operaciones y hacer COMMIT
    uint32_t nro_entrada = calcular_indice_directorio(nro_bloque_dir, offset_dir);
    uint32_t id_asiento = asentar_eliminacion_en_journal(nro_entrada, &entrada);

    // Paso 2 (Filesystem): Liberar bloques FAT y marcar entrada de directorio como libre
    if (entrada.tamanio > 0) {
        liberar_cadena_fat(entrada.primer_bloque);
        sincronizar_fat();
    }
    persistir_entrada_directorio(nro_bloque_dir, offset_dir, NULL);

    // Paso 3 (Journal): Marcar el asiento como APPLIED
    journal_applied(id_asiento);
    return true;
}

static bool resolver_ubicacion_guardado(
    const char* nombre,
    uint32_t* out_bloque_dir,
    uint32_t* out_offset_dir,
    t_entrada_directorio* out_existente,
    bool* out_ya_existe
) {
    *out_ya_existe = buscar_entrada_directorio(nombre, out_bloque_dir, out_offset_dir, out_existente);

    if (!(*out_ya_existe) && !buscar_entrada_libre_directorio(out_bloque_dir, out_offset_dir)) {
        log_error(fs_logger, "## ERROR - Directorio lleno al intentar guardar: %s", nombre);
        return false;
    }

    return true;
}

static bool hay_espacio_para_checkpoint(
    const char* nombre,
    uint32_t bloques_necesarios,
    bool ya_existe,
    const t_entrada_directorio* entrada_existente
) {
    uint32_t bloques_actuales = ya_existe ? cantidad_bloques_para_tamanio(entrada_existente->tamanio) : 0;

    if (contar_bloques_libres() + bloques_actuales < bloques_necesarios) {
        log_error(fs_logger, "## ERROR - Falta de espacio en FAT al intentar guardar: %s", nombre);
        return false;
    }

    return true;
}

static uint32_t* asignar_bloques_libres_fat(uint32_t bloques_necesarios, uint32_t* out_primer_bloque) {
    if (bloques_necesarios == 0) {
        *out_primer_bloque = 0;
        return NULL;
    }

    uint32_t* bloques_asignados = malloc(bloques_necesarios * sizeof(uint32_t));
    uint32_t asignados = 0;

    for (uint32_t i = bloque_inicio_datos; i < cant_bloques && asignados < bloques_necesarios; i++) {
        if (tabla_fat[i] == FAT_FREE) {
            bloques_asignados[asignados++] = i;
        }
    }

    *out_primer_bloque = bloques_asignados[0];
    return bloques_asignados;
}

static void escribir_bloques_y_encadenar_fat(
    const char* nombre,
    const void* datos,
    uint32_t tamanio,
    const uint32_t* bloques_asignados,
    uint32_t bloques_necesarios
) {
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
    }

    sincronizar_fat();
}

static bool guardar_checkpoint_interno(const char* nombre, const void* datos, uint32_t tamanio) {
    uint32_t nro_bloque_dir = 0;
    uint32_t offset_dir = 0;
    t_entrada_directorio entrada_existente;
    bool ya_existe = false;

    if (!resolver_ubicacion_guardado(nombre, &nro_bloque_dir, &offset_dir, &entrada_existente, &ya_existe)) {
        return false;
    }

    uint32_t bloques_necesarios = cantidad_bloques_para_tamanio(tamanio);
    if (!hay_espacio_para_checkpoint(nombre, bloques_necesarios, ya_existe, &entrada_existente)) {
        return false;
    }

    if (ya_existe && entrada_existente.tamanio > 0) {
        liberar_cadena_fat(entrada_existente.primer_bloque);
    }

    uint32_t primer_bloque = 0;
    uint32_t* bloques_asignados = asignar_bloques_libres_fat(bloques_necesarios, &primer_bloque);

    // Paso 1 (Journal): Iniciar asiento, registrar operaciones y hacer COMMIT antes de escribir en el volumen
    uint32_t nro_entrada = calcular_indice_directorio(nro_bloque_dir, offset_dir);
    uint32_t id_asiento = asentar_guardado_en_journal(nro_entrada, nombre, tamanio, datos, bloques_asignados, bloques_necesarios);

    // Paso 2 (Filesystem): Encadenar bloques en FAT, escribir datos y actualizar entrada de directorio
    escribir_bloques_y_encadenar_fat(nombre, datos, tamanio, bloques_asignados, bloques_necesarios);
    free(bloques_asignados);

    t_entrada_directorio nueva_entrada = construir_entrada_directorio(nombre, tamanio, primer_bloque);
    persistir_entrada_directorio(nro_bloque_dir, offset_dir, &nueva_entrada);

    // Paso 3 (Journal): Marcar el asiento como APPLIED
    journal_applied(id_asiento);
    return true;
}

static uint32_t calcular_bytes_a_leer(uint32_t cant_bytes, uint32_t tamanio_archivo) {
    return (cant_bytes == 0 || cant_bytes > tamanio_archivo) ? tamanio_archivo : cant_bytes;
}

static void* leer_cadena_bloques(const char* nombre, uint32_t primer_bloque, uint32_t bytes_objetivo, uint32_t* out_leidos) {
    uint8_t* resultado = malloc(bytes_objetivo);
    void* buffer_bloque = malloc(tam_bloque);
    uint32_t leidos = 0;
    uint32_t actual = primer_bloque;

    while (leidos < bytes_objetivo && es_bloque_datos_valido(actual)) {
        leer_bloque(actual, buffer_bloque);
        log_info(fs_logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, actual);

        uint32_t a_copiar = min_u32(bytes_objetivo - leidos, tam_bloque);
        memcpy(resultado + leidos, buffer_bloque, a_copiar);
        leidos += a_copiar;

        uint32_t siguiente = siguiente_bloque_fat(actual);
        log_info(fs_logger, "## Acceso FAT - Entrada: %u - Valor: 0x%X", actual, siguiente);

        if (es_fin_cadena_fat(siguiente)) {
            break;
        }
        actual = siguiente;
    }

    free(buffer_bloque);
    *out_leidos = leidos;
    return resultado;
}

static bool leer_checkpoint_interno(const char* nombre, uint32_t cant_bytes, void** out_datos, uint32_t* out_leidos) {
    t_entrada_directorio entrada;
    if (!buscar_entrada_directorio(nombre, NULL, NULL, &entrada)) {
        return false;
    }

    uint32_t bytes_objetivo = calcular_bytes_a_leer(cant_bytes, entrada.tamanio);
    if (bytes_objetivo == 0) {
        *out_datos = NULL;
        *out_leidos = 0;
        return true;
    }

    *out_datos = leer_cadena_bloques(nombre, entrada.primer_bloque, bytes_objetivo, out_leidos);
    return true;
}


// // // // // // // // // // // //   FUNCIONES PÚBLICAS (INTERFAZ)   // // // // // // // // // // // //

bool fs_init(t_config* config, t_log* logger) {
    fs_logger = logger;

    char* path_storage = NULL;
    int retardo_commit = 0;
    cargar_configuracion_fs(config, &path_storage, &retardo_commit);

    if (!calcular_layout_regiones()) {
        return false;
    }

    tabla_fat = malloc(cant_bloques * sizeof(uint32_t));
    bool archivo_existe = (access(path_archivo_volumen, F_OK) == 0);

    return archivo_existe
        ? montar_volumen_existente(path_storage, retardo_commit)
        : inicializar_volumen_nuevo(path_storage, retardo_commit);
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
    if (archivo_volumen) {
        cmd_info_interno();
    } else {
        reportar_fs_no_inicializado();
    }
    pthread_mutex_unlock(&mutex_fs);
}

void fs_cmd_ls(void) {
    pthread_mutex_lock(&mutex_fs);
    if (archivo_volumen) {
        cmd_ls_interno();
    } else {
        reportar_fs_no_inicializado();
    }
    pthread_mutex_unlock(&mutex_fs);
}

bool fs_eliminar_checkpoint(const char* nombre, uint32_t* out_tamanio) {
    pthread_mutex_lock(&mutex_fs);
    bool resultado = archivo_volumen
        ? eliminar_checkpoint_interno(nombre, out_tamanio)
        : reportar_fs_no_inicializado();
    pthread_mutex_unlock(&mutex_fs);
    return resultado;
}

bool fs_guardar_checkpoint(const char* nombre, const void* datos, uint32_t tamanio) {
    pthread_mutex_lock(&mutex_fs);
    bool resultado = archivo_volumen
        ? guardar_checkpoint_interno(nombre, datos, tamanio)
        : reportar_fs_no_inicializado();
    pthread_mutex_unlock(&mutex_fs);
    return resultado;
}

bool fs_leer_checkpoint(const char* nombre, uint32_t cant_bytes, void** out_datos, uint32_t* out_leidos) {
    pthread_mutex_lock(&mutex_fs);
    bool resultado = archivo_volumen
        ? leer_checkpoint_interno(nombre, cant_bytes, out_datos, out_leidos)
        : reportar_fs_no_inicializado();
    pthread_mutex_unlock(&mutex_fs);
    return resultado;
}
