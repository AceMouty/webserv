#ifndef NET_CONNECTION_MANAGER_HPP
#define NET_CONNECTION_MANAGER_HPP

#include <map>
#include <vector>
#include <string>

#include "Epoll.hpp"

// Forward declaration (so we can store Connection* without including Connection.hpp)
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
  std::map<int, Connection*> clients; // fd -> Connection*

  void accept_loop();
  void close_client(int fd);

  // config
  int maxEvents;
  int epollTimeoutMs;
};

#endif
