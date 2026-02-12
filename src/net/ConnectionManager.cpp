#include "ConnectionManager.hpp"
#include "Connection.hpp"
#include "Socket.hpp"

#include <sys/socket.h>  // accept
#include <errno.h>
#include <unistd.h>      // close
#include <iostream>
#include <cstring>       // strerror

ConnectionManager::ConnectionManager()
: listenFd(-1), maxEvents(64), epollTimeoutMs(1000) {}

ConnectionManager::~ConnectionManager() {
  for (std::map<int, Connection*>::iterator it = clients.begin(); it != clients.end(); ++it) {
    close(it->first);
    delete it->second;
  }
  clients.clear();

  if (listenFd >= 0) close(listenFd);
}

bool ConnectionManager::start(const std::string &host, const std::string &port) {
  listenFd = create_listen_socket(host, port, 128);
  if (listenFd < 0) return false;

  if (!ep.open(256)) return false;

  if (!ep.add(listenFd, EPOLLIN)) return false;

  std::cout << "Listening on " << (host.empty() ? "0.0.0.0" : host)
            << ":" << port << " (listenFd=" << listenFd << ")\n";
  return true;
}

void ConnectionManager::close_client(int fd) {
  std::map<int, Connection*>::iterator it = clients.find(fd);
  if (it == clients.end()) return;

  ep.del(fd);
  close(fd);
  delete it->second;
  clients.erase(it);
}

void ConnectionManager::accept_loop() {
  while (1) {
    int cfd = accept(listenFd, 0, 0);
    if (cfd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) break;
      std::cerr << "accept() error: " << strerror(errno) << "\n";
      break;
    }

    if (set_nonblocking(cfd) < 0) {
      close(cfd);
      continue;
    }

    Connection *c = new Connection(cfd);
    clients[cfd] = c;

    ep.add(cfd, EPOLLIN | EPOLLRDHUP);

    std::cout << "Accepted fd=" << cfd << " (clients=" << clients.size() << ")\n";
  }
}

void ConnectionManager::run() {
  std::vector<EpEvent> events;

  while (1) {
    int n = ep.wait(events, maxEvents, epollTimeoutMs);
    if (n < 0) {
      if (errno == EINTR) continue;
      std::cerr << "epoll_wait error: " << strerror(errno) << "\n";
      break;
    }

    for (int i = 0; i < n; i++) {
      int fd = events[i].fd;
      unsigned int ev = events[i].events;

      if (fd == listenFd) {
        accept_loop();
        continue;
      }

      if (ev & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
        std::cout << "Closing fd=" << fd << " (hup/err)\n";
        close_client(fd);
        continue;
      }

      std::map<int, Connection*>::iterator it = clients.find(fd);
      if (it == clients.end()) continue;
      Connection *c = it->second;

      if (ev & EPOLLIN) {
        int rc = c->onReadable();
        if (rc != 0) {
          close_client(fd);
          continue;
        }
      
        // If connection now has data to write, enable EPOLLOUT
        if (c->wantsWrite()) {
          ep.mod(fd, EPOLLIN | EPOLLOUT | EPOLLRDHUP);
        }
      }
      
      if (ev & EPOLLOUT) {
        int rc = c->onWritable();
        if (rc != 0) {
          close_client(fd);
          continue;
        }
      
        // If write finished, either close or go back to read-only
        if (!c->wantsWrite()) {
          if (c->shouldClose()) {
            close_client(fd);
            continue;
          }
          ep.mod(fd, EPOLLIN | EPOLLRDHUP);
        }
      }
    }
  }
}
