
#ifndef NET_CONNECTION_HPP
#define NET_CONNECTION_HPP

#include <string>
#include "util/Buffer.hpp"

class Connection {
public:
  explicit Connection(int fd);
  ~Connection();

  int fd() const;

  // Returns: 0 ok, 1 peer closed, -1 error
  int onReadable();
  // Returns: 0 ok, -1 error
  int onWritable();

  bool wantsWrite() const { return !outBuf.empty(); }
  bool shouldClose() const { return closeAfterWrite && outBuf.empty(); }

private:
  int fd_;
  Buffer inBuf;
  std::string outBuf;

  bool responded;
  bool closeAfterWrite;

  void queue_fixed_response_200();
};

#endif
