# Simulador de Sistema Operativo para Entrenamiento de Modelos IA

> Trabajo Práctico de **Sistemas Operativos — UTN FRBA**.  
> Sistema distribuido desarrollado en **C** sobre **Linux** que simula la ejecución concurrente de *jobs* de entrenamiento de modelos de IA, integrando planificación de procesos, memoria virtual con paginación y un sistema de archivos propio con *journaling*.

![Lenguaje](https://img.shields.io/badge/Lenguaje-C-00599C?style=flat-square&logo=c)
![Plataforma](https://img.shields.io/badge/Plataforma-Linux-FCC624?style=flat-square&logo=linux&logoColor=black)
![Comunicación](https://img.shields.io/badge/Comunicación-Sockets%20TCP-4A5568?style=flat-square)
![Concurrencia](https://img.shields.io/badge/Concurrencia-pthreads%20%26%20mutex-2B6CB0?style=flat-square)

---

## Arquitectura

El sistema está compuesto por **4 módulos independientes** que se comunican mediante **sockets TCP** usando un protocolo binario compartido en `utils/`:

```mermaid
flowchart LR
    Core["Core\n(CPU / MMU)"] <-->|TCP :8080| Plan["Planificador\n(Scheduler & Syscalls)"]
    Core <-->|TCP :8081| Placa["Placa\n(RAM, Paginación & Offload)"]
    Plan <-->|TCP :8081| Placa
    Plan <-->|TCP :8082| Storage["Storage\n(File System FAT32_TRAIN)"]
```

| Módulo | Responsabilidad principal |
| :--- | :--- |
| **`planificador`** | Administra el ciclo de vida de los *jobs* (modelo de 5 estados: `NEW`, `READY`, `EXEC`, `BLOCKED`, `EXIT`), el grado de multiprogramación, los algoritmos de planificación, el despacho hacia los *cores*, las *syscalls* bloqueantes y las métricas de ejecución (tiempo en `READY`, *page faults*, *syscalls*, uso máximo de memoria). |
| **`core`** | Simula una unidad de procesamiento que ejecuta pseudocódigo de entrenamiento, resuelve traducciones lógicas → físicas mediante la MMU, gestiona interrupciones por *quantum* y notifica *page faults* y *syscalls* al Planificador. |
| **`placa`** | Simula memoria de instrucciones y memoria principal paginada con memoria virtual respaldada en archivo de *offload* (`offload.dat`). Implementa reemplazo de páginas y escritura *dirty-only* al bajar víctimas a *offload*. Incluye consola interactiva (`INFO`, `TLS`, `CLEAR`, `EXIT`). |
| **`storage`** | Implementa un sistema de archivos propio (**`FAT32_TRAIN`**) con superbloque, tabla FAT, directorio de entradas fijas y *journaling* (`journal.c`) para persistir, leer y eliminar *checkpoints* de entrenamiento. Incluye consola interactiva (`INFO`, `LS`, `CAT`, `WRITE`, `RM`, `CLEAR`, `EXIT`). |
| **`utils`** | Biblioteca compartida con el protocolo de comunicación TCP, serialización de buffers y estructuras de contexto de ejecución. |

---

## Características técnicas destacadas

- **Planificación configurable (`planificador.config`):**
  - `FIFO` (First-In, First-Out)
  - `RR` (Round Robin con *quantum* configurable y *timer* por job)
  - `HRRN` (Highest Response Ratio Next con estimación exponencial de ráfaga y factor `HRRN_ALFA`)
- **Gestión de memoria y paginación (`placa.config`):**
  - Paginación simple con tabla de páginas por *job* y manejo de *page faults*.
  - Memoria virtual / *swap* mediante archivo de *offload* con bajada selectiva únicamente de páginas modificadas (*dirty-only*).
  - Algoritmos de reemplazo: **`LRU`** y **`CLOCK-M`** (bits de uso `U` y modificado `M`).
  - *Lockeo* de páginas durante operaciones de E/S del Planificador.
- **Set de instrucciones propio (`core/src/instrucciones.h`):**
  - Control y cómputo: `NOOP`, `SET`, `SUM`, `SUB`, `JNZ`, `EXIT`.
  - Acceso a memoria: `FORWARD`, `BACKWARD`, `UPDATE`, `ALLOC`, `FREE`.
  - Entrenamiento y persistencia: `LOAD_BATCH`, `LABEL`, `REPORT`, `SAVE_CHECKPOINT`, `LOAD_CHECKPOINT`, `DELETE_CHECKPOINT`, `INIT_JOB`.
- **Sistema de archivos `FAT32_TRAIN` (`storage.config`):**
  - Superbloque (`magic`, tamaño y cantidad de bloques, bloques de directorio).
  - Tabla FAT con estados `FAT_FREE`, `FAT_RESERVED` y `FAT_EOF`.
  - Soporte de *journaling* para consistencia ante fallos.
- **Concurrencia y robustez en Linux:**
  - Sincronización con `pthread_mutex_t` para colas de estado y recursos compartidos.
  - Manejo de señales (`SIGINT` / `Ctrl+C` para apagado ordenado e ignorado de `SIGPIPE`).
  - Registro detallado de eventos y liberación de memoria evitando *leaks*.

---

## Estructura del repositorio

```text
.
├── core/            # Ejecución de instrucciones y MMU
├── placa/           # Memoria de instrucciones, RAM paginada, offload y consola
├── planificador/    # Planificación de jobs, timers de quantum y servicios (Loader/Labeler/Logger)
├── storage/         # File System FAT32_TRAIN, journaling y consola
├── utils/           # Protocolo TCP, buffers y estructuras compartidas
└── tp.code-workspace
```

---

## Dependencias y compilación

Requiere Linux, `gcc`, `make` y la biblioteca [`so-commons-library`](https://github.com/sisoputnfrba/so-commons-library) de la cátedra:

```bash
# 1. Instalar so-commons-library
git clone https://github.com/sisoputnfrba/so-commons-library
cd so-commons-library
make debug
make install
```

Cada módulo se compila de forma independiente mediante su `Makefile` (genera el binario en `./bin/<modulo>`):

```bash
# Compilar utils y cada módulo desde la raíz del repo
for mod in utils storage placa planificador core; do
  make -C "$mod"
done
```

### Orden sugerido de ejecución

Una vez ajustadas las rutas e IPs en los archivos `*.config` de cada módulo:

```bash
# Terminal 1
cd storage && ./bin/storage

# Terminal 2
cd placa && ./bin/placa

# Terminal 3
cd planificador && ./bin/planificador

# Terminal 4 (se pueden levantar múltiples instancias)
cd core && ./bin/core
```

> **Nota para despliegue automatizado:** el proyecto también es compatible con [`so-deploy`](https://github.com/sisoputnfrba/so-deploy) de la cátedra.

---

## Configuración principal

| Archivo | Parámetros clave |
| :--- | :--- |
| `planificador/planificador.config` | `PUERTO_ESCUCHA`, `ALGORITMO_PLANIFICACION`, `RR_QUANTUM`, `ESTIMACION_INICIAL`, `HRRN_ALFA`, `GRADO_MULTIPROGRAMACION`, `SCRIPTS` |
| `placa/placa.config` | `PUERTO_ESCUCHA`, `TAM_MEMORIA`, `TAM_PAGINA`, `ALGORITMO_REEMPLAZO` (`LRU` / `CLOCK-M`), `PATH_OFFLOAD`, `TAM_OFFLOAD` |
| `storage/storage.config` | `PUERTO_ESCUCHA`, `PATH_STORAGE`, `CANT_BLOQUES`, `TAM_BLOQUE`, `BLOQUES_DIRECTORIO`, `RETARDO_COMMIT` |
| `core/core.config` | `IP_PLANIFICADOR`, `PUERTO_PLANIFICADOR`, `IP_PLACA`, `PUERTO_PLACA`, `TAM_PAGINA` |

---

## Tecnologías utilizadas

- **C (estándar POSIX / Linux)**
- **Sockets TCP** y protocolo binario propio
- **Programación concurrente** (`pthreads`, `mutex`, sincronización)
- **Makefiles** modulares y **Git**
- **`so-commons-library`** (UTN FRBA)

---

## Contexto y contacto

Proyecto desarrollado en equipo para la materia **Sistemas Operativos** de **Ingeniería en Sistemas de Información — UTN FRBA**.

- **Autor:** Máximo Colombatto
- **GitHub:** [@mmaxicolo](https://github.com/mmaxicolo)
- **LinkedIn:** [maximo-colombatto](https://www.linkedin.com/in/maximo-colombatto-3614622a0/)
