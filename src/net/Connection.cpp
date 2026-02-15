#include "Connection.hpp"

#include <sys/socket.h> // recv, send
#include <errno.h>

#include "http/Serialize.hpp"

Connection::Connection(int fd)
: fd_(fd),
  inBuf(),
  outBuf(),
  parser(),
  req(),
  closeAfterWrite(false),
  idleMs(0),
  headerWaitActive(false),
  headerWaitMs(0) {}

Connection::~Connection() {}

int Connection::fd() const { return fd_; }

void Connection::enqueue(const std::string &bytes) {
  outBuf += bytes;
}

/*
  Keep-alive policy (HTTP/1.0 vs 1.1):

  HTTP/1.1:
    - keep-alive by default
    - close only if "Connection: close" is present

  HTTP/1.0:
    - close by default
    - keep alive only if "Connection: keep-alive" is present

  NOTE:
  - headers are stored lowercase keys in your parser; values are not guaranteed lowercase.
*/
static std::string to_lower_copy(const std::string &s) {
  std::string r = s;
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i] >= 'A' && r[i] <= 'Z') r[i] = char(r[i] - 'A' + 'a');
  }
  return r;
}

bool Connection::should_close_after_response(const Request &r) const {
  std::map<std::string, std::string>::const_iterator it = r.headers.find("connection");
  std::string conn = (it == r.headers.end()) ? "" : to_lower_copy(it->second);

  if (r.version == "HTTP/1.1") {
    // keep-alive unless explicitly close
    if (conn.find("close") != std::string::npos) return true;
    return false;
  }

  // HTTP/1.0
  // close unless explicitly keep-alive
  if (conn.find("keep-alive") != std::string::npos) return false;
  return true;
}

int Connection::onReadable(Router &router, bool &didProgress) {
  didProgress = false;

  char tmp[4096];

  /*
    RULE COMPLIANCE:
    - Called only because epoll delivered EPOLLIN for this fd.
    - We perform ONE recv() attempt and DO NOT inspect errno afterwards.
    - Any additional data will trigger EPOLLIN again (level-triggered epoll).
  */
  ssize_t n = recv(fd_, tmp, sizeof(tmp), 0);

  if (n > 0) {
    didProgress = true;
    inBuf.append(tmp, (size_t)n);

    // We saw bytes for an in-flight request; start the "header timeout" clock.
    // If the request never completes its headers, the manager will close it.
    startHeaderTimerIfNeeded();
  } else if (n == 0) {
    // Peer closed cleanly.
    return 1;
  } else {
    // n < 0:
    // No errno checks allowed. Treat as "no progress" and wait for the next EPOLLIN.
    return 0;
  }

  /*
    Parsing strategy (step 6):
    - We may have buffered:
        * partial headers (incomplete request)
        * exactly one request
        * multiple pipelined requests (rare but possible)
    - We parse in a loop while complete requests are available.
    - For each request:
        * decide keep-alive vs close
        * route -> response
        * enqueue serialized bytes
        * if close is required, stop parsing more and mark closeAfterWrite
  */
  while (1) {
    ParseResult pr = parser.parse_one(inBuf, req);

    if (pr.error) {
      // Protocol error: respond with error and close.
      Response err = make_text(pr.errorStatus, pr.errorReason, "error\n");
      enqueue(serialize_response(err, true));
      closeAfterWrite = true;
      stopHeaderTimer();
      break;
    }

    if (!pr.complete) {
      // Need more bytes before we can respond.
      break;
    }

    // We completed at least one request, so header wait is over for this request.
    stopHeaderTimer();

    bool closeConn = should_close_after_response(req);

    Response resp = router.handle(req);

    // Serialize with accurate Connection header
    enqueue(serialize_response(resp, closeConn));

    if (closeConn) {
      // We will close after flushing outBuf.
      closeAfterWrite = true;
      break;
    }

    // Keep-alive path:
    // Continue loop to see if another request is already buffered (pipelining).
    // If not, parse_one will return !complete and we exit.
  }

  return 0;
}

int Connection::onWritable(bool &didProgress) {
  didProgress = false;

  /*
    RULE COMPLIANCE:
    - Called only because epoll delivered EPOLLOUT for this fd.
    - We perform ONE send() attempt and DO NOT inspect errno afterwards.
  */
  if (outBuf.empty()) return 0;

  ssize_t n = send(fd_, outBuf.data(), outBuf.size(), 0);

  if (n > 0) {
    didProgress = true;
    outBuf.erase(0, (size_t)n);
    return 0;
  }

  if (n == 0) {
    // Uncommon for TCP send; treat as no progress.
    return 0;
  }

  // n < 0: no errno checks allowed; wait for next EPOLLOUT
  return 0;
}
