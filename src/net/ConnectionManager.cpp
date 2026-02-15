#include "ConnectionManager.hpp"
#include "Connection.hpp"
#include "Socket.hpp"

#include <sys/socket.h>  // accept
#include <errno.h>
#include <unistd.h>      // close
#include <iostream>
#include <cstring>       // strerror

ConnectionManager::ConnectionManager()
: listenFd(-1),
  maxEvents(64),
  epollTimeoutMs(50),
  keepAliveTimeoutMs(15000),
  headerTimeoutMs(5000) {}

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
      if (errno == EINTR) continue; // errno check here is fine (not read/write)
      break;
    }

    // ---- Coarse timeout tick (no gettimeofday allowed) ----
    // We assume each loop represents ~epollTimeoutMs worth of time passing.
    // This is approximate but satisfies "requests never hang forever".
    for (std::map<int, Connection*>::iterator it = clients.begin(); it != clients.end(); ) {
      Connection *c = it->second;
      c->addIdleMs(epollTimeoutMs);

      // Header timeout: if we've seen some bytes but headers never finished
      if (c->headerTimerActive() && c->getHeaderWaitMs() > headerTimeoutMs) {
        int fd = it->first;
        ++it;
        close_client(fd);
        continue;
      }

      // Keep-alive timeout: no progress for too long
      if (c->getIdleMs() > keepAliveTimeoutMs) {
        int fd = it->first;
        ++it;
        close_client(fd);
        continue;
      }

      ++it;
    }

    // ---- Handle epoll events ----
    for (int i = 0; i < n; i++) {
      int fd = events[i].fd;
      unsigned int ev = events[i].events;

      if (fd == listenFd) {
        accept_loop();
        continue;
      }

      if (ev & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
        close_client(fd);
        continue;
      }

      std::map<int, Connection*>::iterator it = clients.find(fd);
      if (it == clients.end()) continue;
      Connection *c = it->second;

      // READ first: a read may produce a response and fill outBuf.
      if (ev & EPOLLIN) {
        bool didRead = false;
        int rc = c->onReadable(router, didRead);
        if (rc != 0) {
          close_client(fd);
          continue;
        }
        if (didRead) c->resetIdle();
      }

      // Re-check existence (defensive)
      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      if (ev & EPOLLOUT) {
        bool didWrite = false;
        int rc = c->onWritable(didWrite);
        if (rc != 0) {
          close_client(fd);
          continue;
        }
        if (didWrite) c->resetIdle();
      }

      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      // Update interest set: only arm EPOLLOUT when we actually have data to send.
      unsigned int wantEvents = EPOLLIN | EPOLLRDHUP;
      if (c->wantsWrite()) wantEvents |= EPOLLOUT;
      ep.mod(fd, wantEvents);

      // Close if we finished flushing and policy says close.
      if (c->shouldCloseNow()) {
        close_client(fd);
        continue;
      }
    }
  }
}
