#ifndef UTIL_BUFFER_HPP
#define UTIL_BUFFER_HPP

#include <string>

/*
  Buffer is a simple growable byte container.
  We append raw bytes read from recv() and then parse/consume from the front.
*/
class Buffer {
public:
  Buffer() : buf_() {}

  void append(const char *data, size_t n) {
    buf_.append(data, n);
  }

  size_t size() const { return buf_.size(); }
  bool empty() const { return buf_.empty(); }
  const char *data() const {
    if (buf_.empty()) return 0;
    return &buf_[0]; // C++98-safe pointer to contiguous bytes
  }

  // Read-only access to all buffered bytes.
  const std::string &str() const { return buf_; }

  // Find a substring within the buffered data.
  size_t find(const std::string &needle) const { return buf_.find(needle); }

  // Copy out [pos, pos+len) from the buffer.
  std::string slice(size_t pos, size_t len) const { return buf_.substr(pos, len); }

  // Remove first n bytes from the buffer (i.e., we "consumed" them).
  void consume(size_t n) {
    if (n >= buf_.size()) buf_.clear();
    else buf_.erase(0, n);
  }

private:
  std::string buf_;
};

#endif
