#ifndef JOURNAL_H_
#define JOURNAL_H_

#include <stdint.h>
#include <stdbool.h>
#include <commons/log.h>

/* Inicializa el sistema de Journaling.
   Abre o crea el archivo 'journal.txt' dentro de path_storage y busca el próximo ID disponible. */
bool journal_init(const char* path_storage, int retardo_commit, t_log* logger);

/* Cierra el archivo del Journal y libera sus recursos. */
void journal_destroy(void);

/* Inicia un nuevo Asiento con un ID incremental.
   Escribe "RECORD_STARTED: <id>" en el journal y emite el log obligatorio.
   Devuelve el ID asignado a este asiento. */
uint32_t journal_iniciar_asiento(void);

/* Registra una modificación sobre una entrada del Directorio:
   Escribe "OP_DIR: Directorio <nro_entrada> - Checkpoint "<nombre>" - Tamaño <tamanio> - Bloque Inicial 0x<primer_bloque>"
   (o "OP_DIR: Directorio <nro_entrada> - Entrada Libre" si se está eliminando). */
void journal_registrar_op_dir(uint32_t id, uint32_t nro_entrada, const char* nombre, uint32_t tamanio, uint32_t primer_bloque, bool libre);

/* Registra una modificación sobre una entrada de la tabla FAT:
   Escribe "OP_FAT: Entrada 0x<nro_bloque> -> Valor 0x<valor_siguiente>" */
void journal_registrar_op_fat(uint32_t id, uint32_t nro_bloque, uint32_t valor_siguiente);

/* Registra la escritura de un bloque de datos:
   Escribe "OP_WRITE: Bloque 0x<nro_bloque> - Contenido: <hexaContent>" */
void journal_registrar_op_write(uint32_t id, uint32_t nro_bloque, const void* contenido, uint32_t tam_bloque);

/* Marca el fin del registro en el Journal:
   Espera 'retardo_commit' ms con usleep, escribe "RECORD_COMMITED <id>" y baja a disco con fsync.
   Emite el log obligatorio "## Nueva marca en asiento: <ID>: - COMMIT". */
void journal_commit(uint32_t id);

/* Marca que los cambios ya se aplicaron en el volumen.dat:
   Escribe "RECORD_APPLIED <id>" y baja a disco con fsync.
   Emite el log obligatorio "## Nueva marca en asiento: <ID>: - APPLIED". */
void journal_applied(uint32_t id);

/* Tipo de callback para que el journal le pida a filesystem.c re-aplicar una operación durante la recuperación */
typedef void (*t_callback_aplicar_dir)(uint32_t nro_entrada, const char* nombre, uint32_t tamanio, uint32_t primer_bloque, bool libre);
typedef void (*t_callback_aplicar_fat)(uint32_t nro_bloque, uint32_t valor);
typedef void (*t_callback_aplicar_write)(uint32_t nro_bloque, const void* buffer);

/* Recorre cronológicamente el journal al arrancar Storage.
   Re-aplica los asientos que tengan COMMIT pero NO tengan APPLIED, y descarta los demás. */
void journal_recuperar(t_callback_aplicar_dir cb_dir, t_callback_aplicar_fat cb_fat, t_callback_aplicar_write cb_write, uint32_t tam_bloque);

#endif /* JOURNAL_H_ */
