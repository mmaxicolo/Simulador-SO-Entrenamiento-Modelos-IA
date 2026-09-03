#ifndef UTILS_CONEXIONES_H_
#define UTILS_CONEXIONES_H_



int iniciar_servidor(char* puerto);
int esperar_cliente(int socket_servidor);
int crear_conexion(char* ip, char* puerto);


#endif