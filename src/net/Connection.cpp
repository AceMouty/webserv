#include "Connection.hpp"

#include <sys/socket.h> // recv, send
#include <errno.h>
#include <unistd.h>     // close
#include <sstream>

static std::string itos_int(int n) {
  std::ostringstream oss;
  oss << n;
  return oss.str();
}

Connection::Connection(int fd)
: fd_(fd), outBuf(), responded(false), closeAfterWrite(false) {}

Connection::~Connection() {}

int Connection::fd() const { return fd_; }

void Connection::queue_fixed_response_200() {
  const std::string body = "hello from step 4\n";

  outBuf =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/plain; charset=utf-8\r\n"
    "Content-Length: " + itos_int((int)body.size()) + "\r\n"
    "Connection: close\r\n"
    "\r\n" +
    body;

  closeAfterWrite = true;
}

int Connection::onReadable() {
  char tmp[4096];

  while (1) {
    ssize_t n = recv(fd_, tmp, sizeof(tmp), 0);
    if (n > 0) {
      inBuf.append(tmp, (size_t)n);

      // Step 4 behavior: as soon as we see any bytes at all, respond once.
      if (!responded) {
        queue_fixed_response_200();
        responded = true;
      }
      continue; // drain to EAGAIN
    }
    if (n == 0) return 1; // peer closed

    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
    return -1;
  }
}

int Connection::onWritable() {
  while (!outBuf.empty()) {
    ssize_t n = send(fd_, outBuf.data(), outBuf.size(), 0);
    if (n > 0) {
      outBuf.erase(0, (size_t)n);
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      return 0; // try again later
    }
    return -1; // error
  }
  return 0;
}
