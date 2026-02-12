#include <iostream>
#include <string>

#include "net/ConnectionManager.hpp"

int main(int argc, char **argv) {
  std::string host = "";
  std::string port = "8080";
  if (argc >= 2) port = argv[1];

  ConnectionManager mgr;
  if (!mgr.start(host, port)) {
    std::cerr << "Failed to start server on port " << port << "\n";
    return 1;
  }
  mgr.run();
  return 0;
}

