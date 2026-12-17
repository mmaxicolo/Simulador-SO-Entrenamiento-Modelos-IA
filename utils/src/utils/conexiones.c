#include<utils/conexiones.h>
#include<stdio.h>
#include<stdlib.h>
#include<sys/socket.h>
#include<unistd.h>
#include<netdb.h>
#include<commons/log.h>
#include<commons/collections/list.h>
#include<string.h>
#include<assert.h>
#include<errno.h>
#include<fcntl.h>
#include<sys/select.h>
#include<sys/time.h>

/*typedef enum {
    PLANIFICADOR = 0,
    CORE = 1,
    PLACA = 2,
    STORAGE = 3
} t_modulo;*/

int iniciar_servidor(char * puerto)
{
	int err;
	int socket_servidor;

	struct addrinfo hints, *servinfo;

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_PASSIVE;

	err = getaddrinfo(NULL, puerto, &hints, &servinfo);
	if (err != 0)
	{
		fprintf(stderr, "Error al resolver el puerto de escucha '%s': %s\n",
				puerto, gai_strerror(err));
		return -1;
	}

	// Creamos el socket de escucha del servidor
	socket_servidor = socket(servinfo->ai_family,
							servinfo->ai_socktype,
							servinfo->ai_protocol);
	if (socket_servidor < 0)
	{
		fprintf(stderr, "Error al crear el socket de escucha: %s\n", strerror(errno));
		freeaddrinfo(servinfo);
		return -1;
	}

	// Asociamos el socket a un puerto
	if (setsockopt(socket_servidor, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int)) < 0)
	{
		fprintf(stderr, "Error al configurar SO_REUSEADDR: %s\n", strerror(errno));
		close(socket_servidor);
		freeaddrinfo(servinfo);
		return -1;
	}

	// Sin este chequeo, un puerto ya tomado dejaba al modulo "vivo" pero
	// sin escuchar: el kernel completaba el TCP y el handshake nunca
	// terminaba, asi que el cliente se colgaba sin decir nada.
	if (bind(socket_servidor, servinfo->ai_addr, servinfo->ai_addrlen) < 0)
	{
		fprintf(stderr, "Error: no se pudo tomar el puerto %s (%s). "
						"Hay otro modulo usando ese puerto?\n",
				puerto, strerror(errno));
		close(socket_servidor);
		freeaddrinfo(servinfo);
		return -1;
	}

	// Escuchamos las conexiones entrantes
	if (listen(socket_servidor, SOMAXCONN) < 0)
	{
		fprintf(stderr, "Error al escuchar en el puerto %s: %s\n", puerto, strerror(errno));
		close(socket_servidor);
		freeaddrinfo(servinfo);
		return -1;
	}

	freeaddrinfo(servinfo);
	return socket_servidor;
}

int esperar_cliente(int socket_servidor)
{
	// Aceptamos un nuevo cliente
	int socket_cliente;

	socket_cliente = accept(socket_servidor, NULL, NULL);


	return socket_cliente;
}


int crear_conexion(char* ip, char* puerto)
{
	struct addrinfo hints, *servinfo;
	int err;
	int socket_cliente;
	int error = 0;
	socklen_t len = sizeof(error);
	struct timeval tv;
	fd_set writable;

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;

	err = getaddrinfo(ip, puerto, &hints, &servinfo);
	if (err != 0)
	{
		fprintf(stderr, "Error al resolver %s:%s -> %s\n", ip, puerto, gai_strerror(err));
		return -1;
	}

	socket_cliente = socket(servinfo->ai_family, servinfo->ai_socktype, servinfo->ai_protocol);
	if (socket_cliente < 0)
	{
		fprintf(stderr, "Error al crear el socket cliente: %s\n", strerror(errno));
		freeaddrinfo(servinfo);
		return -1;
	}

	// Conexion no bloqueante + select(): connect() a un host inalcanzable
	// se quedaba ~2 minutos en los reintentos del SYN, sin ningun log.
	fcntl(socket_cliente, F_SETFL, fcntl(socket_cliente, F_GETFL) | O_NONBLOCK);

	if (connect(socket_cliente, servinfo->ai_addr, servinfo->ai_addrlen) < 0 && errno != EINPROGRESS)
	{
		fprintf(stderr, "No se pudo conectar con %s:%s (%s)\n", ip, puerto, strerror(errno));
		close(socket_cliente);
		freeaddrinfo(servinfo);
		return -1;
	}

	FD_ZERO(&writable);
	FD_SET(socket_cliente, &writable);
	tv.tv_sec = 5;
	tv.tv_usec = 0;

	if (select(socket_cliente + 1, NULL, &writable, NULL, &tv) <= 0)
	{
		fprintf(stderr, "Timeout de 5s conectando con %s:%s\n", ip, puerto);
		close(socket_cliente);
		freeaddrinfo(servinfo);
		return -1;
	}

	if (getsockopt(socket_cliente, SOL_SOCKET, SO_ERROR, &error, &len) < 0 || error != 0)
	{
		fprintf(stderr, "No se pudo conectar con %s:%s (%s)\n", ip, puerto, strerror(error));
		close(socket_cliente);
		freeaddrinfo(servinfo);
		return -1;
	}

	// Volvemos a modo bloqueante para el resto del protocolo
	fcntl(socket_cliente, F_SETFL, fcntl(socket_cliente, F_GETFL) & ~O_NONBLOCK);

	freeaddrinfo(servinfo);
	return socket_cliente;
}

