
#ifndef NET_CONNECTION_HPP
#define NET_CONNECTION_HPP

#include <string>

#include "util/Buffer.hpp"
#include "http/HttpParser.hpp"
#include "app/Router.hpp"

/*
  Connection: read → parse → enqueue response → write
 
  A Connection represents ONE client socket.
  It owns:
  - input buffer (bytes from recv)
  - output buffer (bytes waiting to send)
  - HTTP parser state
*/
class Connection {
public:
  explicit Connection(int fd);
  ~Connection();

  int fd() const;

  // Read incoming bytes into inBuf and try parsing.
  // Returns: 0 ok, 1 peer closed, -1 error
  int onReadable(Router &router);

  // Flush outgoing bytes (outBuf) to socket.
  // Returns: 0 ok, -1 error
  int onWritable();

  bool wantsWrite() const { return !outBuf.empty(); }
  bool shouldCloseNow() const { return closeAfterWrite && outBuf.empty(); }

private:
  int fd_;
  Buffer inBuf;
  std::string outBuf;

  HttpParser parser;
  Request req;

  bool closeAfterWrite;

  void enqueue(const std::string &bytes);
};

#endif
