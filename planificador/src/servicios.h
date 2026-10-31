#ifndef SERVICIOS_H_
#define SERVICIOS_H_

#include <stdint.h>
#include <commons/collections/list.h>
#include "planificador.h"

// ---- Servicios propios del Planificador ----
typedef enum {
    SERVICIO_LOADER,    
    SERVICIO_LABELER,   
    SERVICIO_LOGGER     
} t_tipo_servicio;



// Petición que el handler del Core le entrega a un Servicio.
// Una vez encolada, es del Servicio: él la libera al terminar.
typedef struct {
    t_job* job;               
    t_tipo_servicio tipo;
    char* nombre_archivo;     
    uint32_t tamanio;        
    t_list* direcciones;     
} t_peticion_servicio;

const char* nombre_servicio(t_tipo_servicio tipo);

// Encola la petición en la cola FIFO del Servicio que corresponda.
// Precondición: el Job ya fue pasado a BLOCKED con bloquear_job().
void encolar_en_servicio(t_peticion_servicio* peticion);

void iniciar_servicios(void);

#endif

