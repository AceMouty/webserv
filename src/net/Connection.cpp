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

  /*
    IMPORTANT PROJECT RULES (webserv-style):
    - We only call recv() because epoll told us this fd is readable (EPOLLIN).
    - We MUST NOT check errno after recv(). So we avoid “drain until EAGAIN”.
    - Instead, we do at most ONE recv() per EPOLLIN notification and rely on
      future EPOLLIN events to deliver more data.

    Why this works:
    - With level-triggered epoll (your current setup), if there is still unread data
      in the kernel socket buffer, epoll will keep reporting EPOLLIN again.
    - If we read everything that is currently available, EPOLLIN will stop until
      new bytes arrive.
    - If recv() returns -1, we *do not* branch on errno. We simply treat it as
      “no progress right now” and let epoll drive the next attempt. Actual socket
      failure will be handled via EPOLLERR/EPOLLHUP/EPOLLRDHUP in the event loop.
  */

  // 1) Read ONCE from the socket (no draining loop).
  //    This is enough for correctness under the rubric; we trade a bit of performance
  //    (more epoll wakeups) for strict compliance.
  ssize_t n = recv(fd_, tmp, sizeof(tmp), 0);

  if (n > 0) {
    // We received bytes from the client; append them to the input buffer.
    // The buffer may now contain:
    //   - partial request headers
    //   - full request headers + maybe extra bytes (e.g., pipelined requests)
    // For step 5 we're only parsing headers (until "\r\n\r\n").
    inBuf.append(tmp, (size_t)n);
  } else if (n == 0) {
    // recv() == 0 means the peer performed an orderly shutdown.
    // There will be no more bytes coming; tell the manager to close the connection.
    return 1; // peer closed
  } else {
    /*
      recv() < 0:
      - We do NOT inspect errno (strictly forbidden).
      - If this was a transient “would block”, we simply do nothing and wait for the
        next EPOLLIN.
      - If this was a real error, the event loop will also see EPOLLERR / HUP / RDHUP
        and close the fd. (That’s where you make the close decision.)
    */
    return 0;
  }

  // 2) Try to parse ONE request (headers only) out of our buffered bytes.
  //    The parser will:
  //      - return incomplete if "\r\n\r\n" is not present yet
  //      - return complete when it can build a Request (method/target/version/headers)
  //      - return error when the request is malformed or unsupported (e.g. chunked)
  ParseResult pr = parser.parse_one(inBuf, req);

  if (pr.error) {
    // Parser decided the request is invalid / unsupported.
    // We generate an error response, enqueue it into outBuf, and mark that we will close.
    // (Later, with keep-alive, you might keep the connection open for some errors,
    //  but "close on protocol error" is a safe default.)
    Response err = make_text(pr.errorStatus, pr.errorReason, "error\n");
    enqueue(serialize_response(err, true));
    closeAfterWrite = true;
    return 0;
  }

  if (!pr.complete) {
    // We *do not* have a full header block yet.
    // Nothing to respond with—wait for more EPOLLIN events and accumulate more bytes.
    return 0;
  }

  // 3) We have a complete request: route it to application logic.
  //    Router is pure logic: it maps (method,target,headers,...) -> Response
  Response resp = router.handle(req);

  // Step 5 policy: always close after sending a response.
  // This simplifies HTTP/1.1 correctness early on.
  // Step 6 will implement keep-alive rules and allow multiple requests per connection.
  enqueue(serialize_response(resp, true));
  closeAfterWrite = true;

  return 0;
}

int Connection::onWritable() {
  /*
    IMPORTANT PROJECT RULES (webserv-style):
    - We only call send() because epoll told us this fd is writable (EPOLLOUT).
    - We MUST NOT check errno after send().
    - So we avoid the classic “send until EAGAIN” loop.

    Strategy:
    - Do at most ONE send() per EPOLLOUT notification.
    - If we manage to send some bytes, we remove them from outBuf.
    - If send() returns -1, we don't inspect errno; we assume "no progress right now"
      and rely on epoll to notify us again when the socket becomes writable.
    - If send() returns 0 (rare for TCP send; but handle it safely), we also treat it
      as "no progress" and wait for the next EPOLLOUT.

    Where fatal errors are handled:
    - The event loop should close on EPOLLERR / EPOLLHUP / EPOLLRDHUP.
    - If a true fatal send error occurs, it typically correlates with those events.
  */

  if (outBuf.empty()) {
    // Nothing to write; caller should normally have EPOLLOUT disabled in this state.
    return 0;
  }

  // 1) Attempt to write ONCE.
  ssize_t n = send(fd_, outBuf.data(), outBuf.size(), 0);

  if (n > 0) {
    // Successfully wrote n bytes. Remove them from the front of the output buffer.
    outBuf.erase(0, (size_t)n);
    return 0;
  }

  if (n == 0) {
    // TCP send() returning 0 is uncommon, but treat it as "no progress".
    // Keep outBuf intact and wait for another EPOLLOUT.
    return 0;
  }

  // n < 0:
  // - We do NOT inspect errno (strictly forbidden).
  // - Treat as "couldn't write right now" and try again on the next EPOLLOUT event.
  // - If this was a real fatal error, EPOLLERR/HUP will trigger closure in the manager.
  return 0;
}
