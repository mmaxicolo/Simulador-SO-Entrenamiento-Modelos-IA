#ifndef UTILS_STRINGS_H_
#define UTILS_STRINGS_H_



#include <stddef.h>

// Convierte bytes a su representacion hexadecimal en ASCII.
void bytes_a_hex(const void* datos, size_t len, char* salida);

// Convierte texto hexadecimal en bytes.
size_t hex_a_bytes(const char* hex, void* destino, size_t len_maximo);

#endif