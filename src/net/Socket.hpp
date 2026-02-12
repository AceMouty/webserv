#ifndef NET_SOCKET_HTTP
#define NET_SOCKET_HTTP

#include <string>
// Creates a non-blocking TCP listening socket.
// - host: "" or "0.0.0.0" to bind all (pass "" to use AI_PASSIVE)
// - port: "8080"
// - backlog: e.g. 128
// Returns fd >= 0 on success, -1 on failure.
int create_listen_socket(const std::string &host, const std::string &port, int backlog);

// Set O_NONBLOCK on fd. Returns 0 on success, -1 on error.
int set_nonblocking(int fd);

#endif
