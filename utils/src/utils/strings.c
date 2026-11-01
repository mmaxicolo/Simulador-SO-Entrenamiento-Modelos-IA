#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "strings.h"

// Convierte bytes a su representacion hexadecimal en ASCII.
void bytes_a_hex(const void* datos, size_t len, char* salida) {
    if (salida == NULL) return;

    const unsigned char* bytes = (const unsigned char*) datos;

    for (size_t i = 0; i < len; i++) {
        // Cada byte ocupa 2 digitos hex + el separador (salvo el ultimo).
        sprintf(salida + (i * 3), "%02X", bytes[i]);
        if (i + 1 < len) {
            salida[(i * 3) + 2] = ' ';
        }
    }
    salida[(len > 0) ? ((len - 1) * 3) : 0] = '\0';
}

// Convierte texto hexadecimal en bytes. Ignora los espacios.
size_t hex_a_bytes(const char* hex, void* destino, size_t len_maximo) {
    if (hex == NULL || destino == NULL) return 0;

    unsigned char* bytes = (unsigned char*) destino;
    size_t escritos = 0;
    int nibble_alto = -1;

    for (size_t i = 0; hex[i] != '\0' && escritos < len_maximo; i++) {
        char c = hex[i];
        if (c == ' ') continue;

        int valor;
        if (c >= '0' && c <= '9')       valor = c - '0';
        else if (c >= 'a' && c <= 'f')  valor = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')  valor = c - 'A' + 10;
        else continue;

        if (nibble_alto < 0) {
            nibble_alto = valor;
        } else {
            bytes[escritos++] = (unsigned char) ((nibble_alto << 4) | valor);
            nibble_alto = -1;
        }
    }

    return escritos;
}