#ifndef NET_EPOLL_HPP
#define NET_EPOLL_HPP

#include <vector>
#include <sys/epoll.h>

struct EpEvent {
  int fd;
  unsigned int events;
};

class Epoll {
public:
  Epoll();
  ~Epoll();

  bool open(int size_hint);
  int  fd() const;

  bool add(int fd, unsigned int events);
  bool mod(int fd, unsigned int events);
  bool del(int fd);

  int wait(std::vector<EpEvent> &out, int maxEvents, int timeoutMs);

private:
  int epfd;
};

#endif
