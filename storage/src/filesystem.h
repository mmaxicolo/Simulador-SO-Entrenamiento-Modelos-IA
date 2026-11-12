#ifndef FILESYSTEM_H_
#define FILESYSTEM_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/config.h>
#include <commons/log.h>

// Firma mágica del sistema de archivos
#define FAT_MAGIC "FAT32_TRAIN"
#define FAT_MAGIC_LEN 11

// Valores especiales de las entradas de la tabla FAT
#define FAT_FREE      0x00000000
#define FAT_RESERVED  0x0FFFFFFE
#define FAT_EOF       0x0FFFFFFF
#define FAT_MASK      0x0FFFFFFF

// Superbloque: exactamente 23 bytes contiguos
typedef struct __attribute__((packed)) {
    char magic[11];              // "FAT32_TRAIN" (sin '\0')
    uint32_t tam_bloque;
    uint32_t cant_bloques;
    uint32_t bloques_directorio;
} t_superbloque;

// Entrada de Directorio: exactamente 32 bytes contiguos
typedef struct __attribute__((packed)) {
    uint8_t estado;              // 0: libre, 1: ocupada
    char nombre[23];             // Nombre terminado en '\0'
    uint32_t tamanio;            // Tamaño en bytes
    uint32_t primer_bloque;      // Número de bloque donde inicia el archivo
} t_entrada_directorio;

/* Inicializa el sistema de archivos: lee configuración, crea/abre el archivo de volumen y lo formatea si no existía */
bool fs_init(t_config* config, t_log* logger);

/* Libera los recursos del sistema de archivos y cierra el archivo de volumen */
void fs_destroy(void);

/* Comando de consola INFO: muestra información del superbloque y bloques */
void fs_cmd_info(void);

/* Comando de consola LS: lista todas las entradas ocupadas del directorio */
void fs_cmd_ls(void);

/* Elimina un Checkpoint del directorio y libera sus bloques en la tabla FAT.
   Si out_tamanio no es NULL, escribe el tamaño que tenía el archivo eliminado. */
bool fs_eliminar_checkpoint(const char* nombre, uint32_t* out_tamanio);

/* Crea o sobrescribe un Checkpoint con los datos y tamaño indicados */
bool fs_guardar_checkpoint(const char* nombre, const void* datos, uint32_t tamanio);

/* Lee un Checkpoint. Si cant_bytes == 0, lee el archivo completo (según entrada.tamanio).
   Reserva *out_datos con malloc (debe liberarse con free) y setea *out_leidos. */
bool fs_leer_checkpoint(const char* nombre, uint32_t cant_bytes, void** out_datos, uint32_t* out_leidos);

#endif /* FILESYSTEM_H_ */
