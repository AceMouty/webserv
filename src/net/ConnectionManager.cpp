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
      if (errno == EINTR) continue; // ok (not read/write)
      break;
    }

    // ---- Coarse timeout tick ----
    for (std::map<int, Connection*>::iterator it = clients.begin(); it != clients.end(); ) {
      Connection *c = it->second;

      c->addIdleMs(epollTimeoutMs);

      // If you already have a header timer in Connection, you can keep this:
      // (No need for addHeaderWaitMs if Connection updates internally on reads)
      if (c->headerTimerActive() && c->getHeaderWaitMs() > headerTimeoutMs) {
        int fd = it->first;
        ++it;
        close_client(fd);
        continue;
      }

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

      // Listener => accept
      if (fd == listenFd) {
        accept_loop();
        continue;
      }

      // Upload FD events
      std::map<int, Connection*>::iterator up = uploadOwners.find(fd);
      if (up != uploadOwners.end()) {
        Connection *owner = up->second;

        if (ev & (EPOLLERR | EPOLLHUP)) {
          close_client(owner->fd()); // change to clientFd() if needed
          continue;
        }

        if (ev & EPOLLOUT) {
          bool didWrite = false;
          int rc = owner->onUploadWritable(didWrite);
          if (rc != 0) {
            close_client(owner->fd()); // change name if needed
            continue;
          }
          if (didWrite) owner->resetIdle();
        }

        // Disarm/unregister upload fd if no pending bytes
        if (!owner->wantsUploadWrite()) {
          ep.del(fd);
          uploadOwners.erase(fd);
        } else {
          ep.mod(fd, (unsigned int)EPOLLOUT);
        }

        // Upload completion may have queued a client response -> arm EPOLLOUT on client
        unsigned int wantClient = 0u;
        wantClient |= (unsigned int)EPOLLIN;
        wantClient |= (unsigned int)EPOLLRDHUP;
        if (owner->wantsWrite()) wantClient |= (unsigned int)EPOLLOUT;
        ep.mod(owner->fd(), wantClient); // change name if needed

        continue;
      }

      // Client socket events
      if (ev & (EPOLLERR | EPOLLHUP)) {
        close_client(fd);
        continue;
      }

      bool peerClosedRead = (ev & EPOLLRDHUP) != 0;

      std::map<int, Connection*>::iterator it = clients.find(fd);
      if (it == clients.end()) continue;
      Connection *c = it->second;

      // READ (only if peer hasn't half-closed)
      if ((ev & EPOLLIN) && !peerClosedRead) {
        bool didRead = false;
        int rc = c->onReadable(router, didRead);
        if (rc != 0) {
          close_client(fd);
          continue;
        }
        if (didRead) c->resetIdle();
      }

      // Defensive re-check
      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      // If we have an upload fd AND pending bytes to write, register/arm it.
      if (c->hasUploadFd() && c->wantsUploadWrite()) {
        int ufd = c->getUploadFd();
        if (uploadOwners.find(ufd) == uploadOwners.end()) {
          uploadOwners[ufd] = c;
          ep.add(ufd, (unsigned int)EPOLLOUT);
        } else {
          ep.mod(ufd, (unsigned int)EPOLLOUT);
        }
      }

      // WRITE
      if (ev & EPOLLOUT) {
        bool didWrite = false;
        int rc = c->onWritable(didWrite);
        if (rc != 0) {
          close_client(fd);
          continue;
        }
        if (didWrite) c->resetIdle();
      }

      // Defensive re-check
      it = clients.find(fd);
      if (it == clients.end()) continue;
      c = it->second;

      // Update client interest set
      unsigned int wantEvents = 0u;
      if (!peerClosedRead) wantEvents |= (unsigned int)EPOLLIN;
      wantEvents |= (unsigned int)EPOLLRDHUP;
      if (c->wantsWrite()) wantEvents |= (unsigned int)EPOLLOUT;
      ep.mod(fd, wantEvents);

      // Half-close clean shutdown if nothing left to do
      if (peerClosedRead) {
        if (!c->wantsWrite() && !c->isUploading()) {
          close_client(fd);
          continue;
        }
      }

      if (c->shouldCloseNow()) {
        close_client(fd);
        continue;
      }
    }
  }
}
