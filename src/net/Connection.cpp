#include "Connection.hpp"

#include <sys/socket.h> // recv, send
#include <errno.h>

#include "http/Serialize.hpp"

/*
  Connection lifecycle:

  EPOLLIN event -> onReadable():
    1) recv() loop: drain kernel socket buffer into inBuf until EAGAIN
    2) try parser.parse_one(inBuf, req):
         - if incomplete: return (wait for more data)
         - if error: enqueue 400/501/etc and mark closeAfterWrite
         - if complete: call router.handle(req) -> Response -> serialize -> enqueue
    3) we do NOT implement keep-alive yet: always close after response

  EPOLLOUT event -> onWritable():
    1) send() loop: flush outBuf until EAGAIN or empty
    2) when empty and closeAfterWrite==true: manager will close fd
*/

Connection::Connection(int fd)
: fd_(fd), inBuf(), outBuf(), parser(), req(), closeAfterWrite(false) {}

Connection::~Connection() {}

int Connection::fd() const { return fd_; }

void Connection::enqueue(const std::string &bytes) {
  outBuf += bytes;
}

int Connection::onReadable(Router &router) {
  char tmp[4096];

  // 1) Drain reads
  while (1) {
    ssize_t n = recv(fd_, tmp, sizeof(tmp), 0);
    if (n > 0) {
      inBuf.append(tmp, (size_t)n);
      continue;
    }
    if (n == 0) return 1; // peer closed
    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
    return -1;
  }

  // 2) Try to parse ONE request (headers only)
  ParseResult pr = parser.parse_one(inBuf, req);

  if (pr.error) {
    Response err = make_text(pr.errorStatus, pr.errorReason, "error\n");
    enqueue(serialize_response(err, true));
    closeAfterWrite = true;
    return 0;
  }

  if (!pr.complete) {
    // Need more bytes before we can respond
    return 0;
  }

  // 3) We have a complete request: route it
  Response resp = router.handle(req);

  // Step 5 policy: always close after response (simplifies correctness)
  enqueue(serialize_response(resp, true));
  closeAfterWrite = true;

  return 0;
}

int Connection::onWritable() {
  while (!outBuf.empty()) {
    ssize_t n = send(fd_, outBuf.data(), outBuf.size(), 0);
    if (n > 0) {
      outBuf.erase(0, (size_t)n);
      continue;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      return 0;
    }
    return -1;
  }
  return 0;
}
