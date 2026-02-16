#include "Connection.hpp"

#include <sys/socket.h> // recv, send
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>   // O_CREAT, O_TRUNC, O_WRONLY
#include <sys/stat.h> // mode constants (optional but safe)
#include <unistd.h>  // close, write

#include "http/Serialize.hpp"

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

static bool safe_filename(const std::string &name) {
  if (name.empty()) return false;
  for (size_t i = 0; i < name.size(); i++) {
    char c = name[i];
    bool ok =
      (c >= 'a' && c <= 'z') ||
      (c >= 'A' && c <= 'Z') ||
      (c >= '0' && c <= '9') ||
      c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

static bool starts_with(const std::string &s, const std::string &p) {
  return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

static bool parse_content_length(const Request &req, long &outLen) {
  std::map<std::string, std::string>::const_iterator it = req.headers.find("content-length");
  if (it == req.headers.end()) return false;
  const std::string &v = it->second;
  if (v.empty()) return false;

  long n = 0;
  for (size_t i = 0; i < v.size(); i++) {
    if (v[i] < '0' || v[i] > '9') return false;
    n = n * 10 + (v[i] - '0');
    if (n < 0) return false; // crude overflow guard
  }
  outLen = n;
  return true;
}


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

Connection::~Connection() {
  if (uploadFd >= 0) {
    close(uploadFd);
    uploadFd = -1;
  }
}

int Connection::fd() const { return fd_; }

void Connection::enqueue(const std::string &bytes) {
  outBuf += bytes;
}

bool Connection::isUploadTarget(const std::string &target) const {
  return starts_with(target, "/upload/") && target.size() > 8;
}

std::string Connection::uploadPathFor(const std::string &target) const {
  std::string name = target.substr(8); // after "/upload/"
  if (!safe_filename(name)) return "";
  return "./uploads/" + name;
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

  // Called only when EPOLLIN was delivered for client fd.
  ssize_t n = recv(fd_, tmp, sizeof(tmp), 0);

  if (n > 0) {
    didProgress = true;
    inBuf.append(tmp, (size_t)n);
    startHeaderTimerIfNeeded();
  } else if (n == 0) {
    return 1; // peer closed
  } else {
    // n < 0: no errno checks; no progress
    return 0;
  }

  // If we’re currently in upload mode, any buffered bytes are body bytes.
  if (uploadActive) {
    feedBodyBytesIntoUploadPending();
    // If we've read all expected body bytes, we will finish only after uploadPending is flushed to disk.
    return 0;
  }

  // Parse as many header-only requests as are buffered (keep-alive / pipelining)
  while (1) {
    ParseResult pr = parser.parse_one(inBuf, req);

    if (pr.error) {
      Response err = make_text(pr.errorStatus, pr.errorReason, "error\n");
      enqueue(serialize_response(err, true));
      closeAfterWrite = true;
      stopHeaderTimer();
      break;
    }

    if (!pr.complete) {
      // Need more bytes for headers.
      break;
    }

    // Completed one request's headers
    stopHeaderTimer();

    // HTTP/1.1 Host required (browser sanity)
    if (req.version == "HTTP/1.1" && req.headers.find("host") == req.headers.end()) {
      Response err = make_text(400, "Bad Request", "missing host\n");
      enqueue(serialize_response(err, true));
      closeAfterWrite = true;
      break;
    }

    // POST upload path
    if (req.method == "POST" && isUploadTarget(req.target)) {
      long len = 0;
      if (!parse_content_length(req, len)) {
        bool closeConn = should_close_after_response(req);
        Response err = make_text(411, "Length Required", "error\n");
        enqueue(serialize_response(err, closeConn));
        closeAfterWrite = closeConn;
        break;
      }

      // size limit
      const long MAX_BODY = 10L * 1024L * 1024L;
      if (len > MAX_BODY) {
        bool closeConn = should_close_after_response(req);
        Response err = make_text(413, "Payload Too Large", "error\n");
        enqueue(serialize_response(err, closeConn));
        closeAfterWrite = closeConn;
        break;
      }

      std::string path = uploadPathFor(req.target);
      if (path.empty()) {
        bool closeConn = should_close_after_response(req);
        Response err = make_text(400, "Bad Request", "error\n");
        enqueue(serialize_response(err, closeConn));
        closeAfterWrite = closeConn;
        break;
      }

      int f = open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0644);
      if (f < 0) {
        bool closeConn = should_close_after_response(req);
        Response err = make_text(500, "Internal Server Error", "error\n");
        enqueue(serialize_response(err, closeConn));
        closeAfterWrite = closeConn;
        break;
      }

      // Mark upload mode
      uploadFd = f;
      uploadActive = true;
      bodyExpected = len;
      bodyReceived = 0;
      uploadPending.clear();

      startBodyTimer();

      // Consume any already-buffered body bytes (they're already in inBuf)
      feedBodyBytesIntoUploadPending();

      // Stop parsing further requests until body is done.
      break;
    }

    // Normal GET path
    bool closeConn = should_close_after_response(req);
    Response resp = router.handle(req);
    enqueue(serialize_response(resp, closeConn));
    closeAfterWrite = closeConn;
    if (closeConn) break;

    // continue loop for pipelined requests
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

void Connection::feedBodyBytesIntoUploadPending() {
  if (!uploadActive) return;

  long remaining = bodyExpected - bodyReceived;
  if (remaining <= 0) return;

  size_t avail = inBuf.size();
  if (avail == 0) return;

  size_t take = avail;
  if ((long)take > remaining) take = (size_t)remaining;

  // Move from inBuf -> uploadPending (pending disk write)
  uploadPending.append(inBuf.data(), take);
  inBuf.consume(take);

  bodyReceived += (long)take;

  // Note: we do NOT respond here. We respond after the file is fully written.
}

int Connection::onUploadWritable(bool &didProgress) {
  didProgress = false;

  if (!uploadActive || uploadFd < 0) return 0;

  if (!uploadPending.empty()) {
    // one write attempt only; no errno checks
    ssize_t n = write(uploadFd, uploadPending.data(), uploadPending.size());
    if (n > 0) {
      didProgress = true;
      uploadPending.erase(0, (size_t)n);
    }
  }

  // If we've received all body bytes AND flushed all pending bytes to disk, finish.
  if (bodyReceived >= bodyExpected && uploadPending.empty()) {
    close(uploadFd);
    uploadFd = -1;
    uploadActive = false;
    stopBodyTimer();

    bool closeConn = should_close_after_response(req);
    Response ok = make_text(201, "Created", "uploaded\n");
    enqueue(serialize_response(ok, closeConn));
    closeAfterWrite = closeConn;
  }

  return 0;
}

