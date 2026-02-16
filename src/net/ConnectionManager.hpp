#ifndef NET_CONNECTION_MANAGER_HPP
#define NET_CONNECTION_MANAGER_HPP

#include <map>
#include <vector>
#include <string>

#include "Epoll.hpp"
#include "app/Router.hpp"

class Connection;

class ConnectionManager {
public:
  ConnectionManager();
  ~ConnectionManager();

  bool start(const std::string &host, const std::string &port);
  void run();

private:
  int listenFd;
  Epoll ep;

  Router router;
  std::map<int, Connection*> clients;
  std::map<int, Connection*> uploadOwners; // uploadFd -> owning Connection*

  void accept_loop();
  void close_client(int fd);

  int maxEvents;
  int epollTimeoutMs;
  // timeouts (tweakable)
  int keepAliveTimeoutMs;
  int headerTimeoutMs;
};

#endif
