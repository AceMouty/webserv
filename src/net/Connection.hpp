#ifndef NET_CONNECTION_HPP
#define NET_CONNECTION_HPP

#include <string>

#include "util/Buffer.hpp"
#include "http/HttpParser.hpp"
#include "app/Router.hpp"

class Connection {
public:
  explicit Connection(int fd);
  ~Connection();

  int fd() const;

  /*
    Step 6: onReadable / onWritable must NOT check errno after recv/send.
    To support timeouts, the manager needs to know if we made progress
    (actually read bytes / actually wrote bytes), so we output didProgress.
  */
  int onReadable(Router &router, bool &didProgress); // 0 ok, 1 peer closed, -1 fatal
  int onWritable(bool &didProgress);                // 0 ok, -1 fatal

  bool wantsWrite() const { return !outBuf.empty(); }
  bool shouldCloseNow() const { return closeAfterWrite && outBuf.empty(); }

  // timeout bookkeeping (managed externally by ConnectionManager)
  void addIdleMs(int delta) { idleMs += delta; if (headerWaitActive) headerWaitMs += delta; }
  void resetIdle() { idleMs = 0; }
  void startHeaderTimerIfNeeded() { if (!headerWaitActive) { headerWaitActive = true; headerWaitMs = 0; } }
  void stopHeaderTimer() { headerWaitActive = false; headerWaitMs = 0; }

  int  getIdleMs() const { return idleMs; }
  bool headerTimerActive() const { return headerWaitActive; }
  int  getHeaderWaitMs() const { return headerWaitMs; }

  bool isUploading() const { return uploadActive; }
  bool hasUploadFd() const { return uploadFd >= 0; }
  int  getUploadFd() const { return uploadFd; }
  bool wantsUploadWrite() const { return uploadActive && !uploadPending.empty(); }

  int onUploadWritable(bool &didProgress);
  void startBodyTimer() { bodyTimerOn = true; bodyWaitMs = 0; }
  void stopBodyTimer() { bodyTimerOn = false; bodyWaitMs = 0; }
  void addBodyWaitMs(int delta) { if (bodyTimerOn) bodyWaitMs += delta; }
  bool bodyTimerActive() const { return bodyTimerOn; }
  int  getBodyWaitMs() const { return bodyWaitMs; }
private:
  int fd_;

  Buffer inBuf;
  std::string outBuf;

  HttpParser parser;
  Request req;

  bool closeAfterWrite;

  // timeouts
  int  idleMs;            // time since last read/write progress
  bool headerWaitActive;  // started when we first receive bytes for a new request
  int  headerWaitMs;      // time waiting for request headers to complete

  // --- upload state ---
  bool uploadActive;
  int  uploadFd;               // file descriptor for upload target
  std::string uploadPending;   // bytes waiting to be written to disk (ONLY written on EPOLLOUT(uploadFd))
  long bodyExpected;           // Content-Length
  long bodyReceived;           // bytes received from client body so far
  bool bodyTimerOn;
int  bodyWaitMs;

  void enqueue(const std::string &bytes);

  // Decide whether this request wants the connection closed after responding.
  bool should_close_after_response(const Request &r) const;
  bool isUploadTarget(const std::string &target) const;
  std::string uploadPathFor(const std::string &target) const;
  void feedBodyBytesIntoUploadPending();
};

#endif
