#ifndef CORE_INSTRUCCIONES_H_
#define CORE_INSTRUCCIONES_H_



typedef enum {
    INS_NOOP,
    INS_EXIT,
    INS_SET,
    INS_SUM,
    INS_SUB,
    INS_JNZ,
    INS_FORWARD,
    INS_BACKWARD,
    INS_UPDATE,
    INS_ALLOC,
    INS_FREE,
    INS_LOAD_BATCH,
    INS_LABEL,
    INS_REPORT,
    INS_SAVE_CHECKPOINT,
    INS_LOAD_CHECKPOINT,
    INS_DELETE_CHECKPOINT,
    INS_INIT_JOB,
    INS_DESCONOCIDA,
} t_tipo_instruccion;

typedef struct {
    t_tipo_instruccion tipo;
    char** parametros; // Array de strings devuelto por string_split
} t_instruccion_decodificada;
#endif