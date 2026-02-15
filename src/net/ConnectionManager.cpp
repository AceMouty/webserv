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
  /*
    Listener socket is non-blocking.
    When epoll says listenFd is readable, it means:
      "there is at least one pending connection to accept()"

    We accept in a loop to grab all queued connections so we don't
    leave work sitting in the kernel backlog.
  */
  while (1) {
    int cfd = accept(listenFd, 0, 0);
    if (cfd < 0) {
      // No more clients ready right now (common case for non-blocking listen fd).
      // NOTE: This errno check is after accept(), not after read/write.
      if (errno == EAGAIN || errno == EWOULDBLOCK) break;

      // Some other error. Don't spam; just stop accepting this round.
      // The server can keep running; next EPOLLIN may succeed.
      // (If you want, you can log once here.)
      break;
    }

    // Client socket must be non-blocking as well.
    if (set_nonblocking(cfd) < 0) {
      close(cfd);
      continue;
    }

    // Create per-connection state object.
    Connection *c = new Connection(cfd);
    clients[cfd] = c;


    if (!ep.add(cfd, EPOLLIN | EPOLLRDHUP)) {
      // We failed to register the fd in epoll, so we must undo everything.
      clients.erase(cfd);
      delete c;
      close(cfd);
      continue;
    }

    // Register client for read events + hangup detection.
    // EPOLLOUT will be enabled only when we actually have bytes to send.
    ep.add(cfd, EPOLLIN | EPOLLRDHUP);
  }
}

void ConnectionManager::run() {
  std::vector<EpEvent> events;

  while (1) {
    int n = ep.wait(events, maxEvents, epollTimeoutMs);
    if (n < 0) {
      // errno checks after epoll_wait are fine (rule is about read/write)
      if (errno == EINTR) continue;
      std::cerr << "epoll_wait error\n";
      break;
    }

    for (int i = 0; i < n; i++) {
      int fd = events[i].fd;
      unsigned int ev = events[i].events;

      // 1) Listener readiness => accept new clients (accept loop can use errno; not read/write)
      if (fd == listenFd) {
        accept_loop();
        continue;
      }

      // 2) For clients: close quickly on error/hangup signals
      if (ev & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
        close_client(fd);
        continue;
      }

      // Lookup connection
      std::map<int, Connection*>::iterator it = clients.find(fd);
      if (it == clients.end()) continue;
      Connection *c = it->second;

      /*
        3) IMPORTANT ordering:
           Handle READ first, because a read may produce a response and fill outBuf,
           which means we should enable EPOLLOUT in the same iteration.
      */
      if (ev & EPOLLIN) {
        int rc = c->onReadable(router);
        if (rc != 0) {
          close_client(fd);
          continue;
        }
      }

      // Connection might have been closed by close_client in read path; re-check
      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      if (ev & EPOLLOUT) {
        int rc = c->onWritable();
        if (rc != 0) {
          close_client(fd);
          continue;
        }
      }

      // Re-check (not strictly needed here, but safe)
      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      /*
        4) Update epoll interest set based on connection state.
           This is the core of compliance: we only write when EPOLLOUT is armed.
      */
      unsigned int wantEvents = EPOLLIN | EPOLLRDHUP;
      if (c->wantsWrite()) wantEvents |= EPOLLOUT;

      ep.mod(fd, wantEvents);

      /*
        5) Close-after-write logic:
           For step 5 you set closeAfterWrite=true after enqueueing a response.
           Only close once outBuf is fully flushed.
      */
      if (c->shouldCloseNow()) {
        close_client(fd);
        continue;
      }
    }
  }
}
