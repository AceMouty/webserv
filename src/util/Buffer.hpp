#ifndef UTIL_BUFFER_HPP
#define UTIL_BUFFER_HPP

#include <string>

class Buffer {
public:
  Buffer() {}

  void append(const char *data, size_t n) {
    buf_.append(data, n);
  }

  size_t size() const { return buf_.size(); }
  bool empty() const { return buf_.empty(); }

  // Access (read-only)
  const std::string &str() const { return buf_; }

  // Find substring, returns std::string::npos if not found
  size_t find(const std::string &needle) const {
    return buf_.find(needle);
  }

  // Consume first n bytes
  void consume(size_t n) {
    if (n >= buf_.size()) buf_.clear();
    else buf_.erase(0, n);
  }

  // Read a line (up to '\n') without consuming; returns "" if not complete
  std::string peek_line() const {
    size_t pos = buf_.find('\n');
    if (pos == std::string::npos) return "";
    return buf_.substr(0, pos + 1);
  }

private:
  std::string buf_;
};

#endif
