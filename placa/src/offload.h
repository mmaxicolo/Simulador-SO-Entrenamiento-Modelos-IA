#ifndef OFFLOAD_H_
#define OFFLOAD_H_

#include <commons/log.h>


// Crear/Abrir arhcivo de OffLoad, del tamaño indicado.
void offload_init(t_log* logger, char * path, int tam_offload, int tam_pagina, int retardo_offload);

// Cierra archivo y libera las estructuras
void offload_destroy(void);
    
// Reservar  un slot libre, devuelve el byte del inicio del archivo , o -1 si no hay lugar.
int offload_reservar_slot(void);

// Marca como libre el slot  que arranca en pos
void offload_liberar_slot(int pos);

// Baja una pagina desde buffer al offload en pos
void offload_escribir_pagina(int slot, void * buffer);

// Sube una pagina desde el offload  hacia el buffer
void offload_leer_pagina(int slot,  void *buffer);

// Obtiene la cantidad de slots ocupados y totales para la consola (INFO)
void offload_obtener_estadisticas(int* slots_ocupados, int* slots_totales);

#endif