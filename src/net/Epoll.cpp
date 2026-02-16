#include "Epoll.hpp"
#include <unistd.h>     // close
#include <cstring>    // memset, strerror
#include <iostream>   // std::cerrinclude <errno.h>

Epoll::Epoll() : epfd(-1) {}
Epoll::~Epoll() {
  if (epfd >= 0) close(epfd);
}

bool Epoll::open(int size_hint) {
  // epoll_create() ignores size_hint on modern kernels but requires > 0
  epfd = epoll_create(size_hint > 0 ? size_hint : 64);
  return epfd >= 0;
}

int Epoll::fd() const { return epfd; }

bool Epoll::add(int fd, unsigned int events) {
  struct epoll_event ev;
  std::memset(&ev, 0, sizeof(ev));
  ev.events = events;
  ev.data.fd = fd;
  if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
    std::cerr << "epoll_ctl ADD fd=" << fd << " failed: " << strerror(errno) << "\n";
    return false;
  }
  return true;
}

bool Epoll::mod(int fd, unsigned int events) {
  struct epoll_event ev;
  ev.events = events;
  ev.data.fd = fd;
  return epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev) == 0;
}

bool Epoll::del(int fd) {
  // per manpage, the event argument is ignored for DEL; pass NULL is fine
  return epoll_ctl(epfd, EPOLL_CTL_DEL, fd, 0) == 0;
}

int Epoll::wait(std::vector<EpEvent> &out, int maxEvents, int timeoutMs) {
  out.clear();
  if (maxEvents <= 0) return 0;

  std::vector<struct epoll_event> evs(maxEvents);
  int n = epoll_wait(epfd, &evs[0], maxEvents, timeoutMs);
  if (n <= 0) return n;

  out.reserve(n);
  for (int i = 0; i < n; i++) {
    EpEvent e;
    e.fd = evs[i].data.fd;
    e.events = evs[i].events;
    out.push_back(e);
  }
  return n;
}
