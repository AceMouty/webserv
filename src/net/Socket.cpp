#include "Socket.hpp"

#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>

#include <fcntl.h>
#include <errno.h>
#include <string.h> // strerror

static int set_reuseaddr(int fd) {
  int yes = 1;
  if(setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0)
     return -1;
  return 0;
}

int set_nonblocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if(flags < 0) return -1;
  if(fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return -1;
  return 0;
}

int create_listen_socket(
  const std::string &host,
  const std::string &port,
  int backlog) {
  struct addrinfo hints;
  struct addrinfo *res = 0;

  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_UNSPEC; // IPv4 or IPv6
  hints.ai_socktype = SOCK_STREAM; // TCP

  // if host is empty, use AI_PASSIVE so it binds to all interfaces
  if(host.empty()) hints.ai_flags = AI_PASSIVE;

  const char *node = host.empty() ? 0 : host.c_str();
  int rc = getaddrinfo(node, port.c_str(), &hints, &res);

  if(rc != 0) {
    return -1;
  }

  int listenFd = -1;

  for(struct addrinfo *p = res; p; p = p->ai_next){
    int fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
    if(fd < 0) continue;

    if(set_reuseaddr(fd) < 0) { close(fd); continue; }
    if (bind(fd, p->ai_addr, p->ai_addrlen) < 0) { close(fd); continue; }
    if (listen(fd, backlog) < 0) { close(fd); continue; }
    if (set_nonblocking(fd) < 0) { close(fd); continue; }

    listenFd = fd;
    break;
  }

  freeaddrinfo(res);
  return listenFd; // -1 if none worked
}
