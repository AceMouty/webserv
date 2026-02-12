#include "HttpParser.hpp"
#include <sstream>

static const size_t MAX_HEADER_BYTES = 16 * 1024;

HttpParser::HttpParser() {}

std::string HttpParser::to_lower(const std::string &s) {
  std::string r = s;
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i] >= 'A' && r[i] <= 'Z') r[i] = char(r[i] - 'A' + 'a');
  }
  return r;
}

std::string HttpParser::trim(const std::string &s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  size_t b = s.size();
  while (b > a && (s[b-1] == ' ' || s[b-1] == '\t' || s[b-1] == '\r' || s[b-1] == '\n')) b--;
  return s.substr(a, b - a);
}

/*
  Step 5 parsing strategy:
  1) Wait until we have "\r\n\r\n" in the buffer (end of headers).
  2) Extract that header block.
  3) Parse request line: METHOD TARGET VERSION
  4) Parse header lines: "Key: Value"
  5) Consume header bytes from buffer.
*/
ParseResult HttpParser::parse_one(Buffer &inBuf, Request &outReq) {
  ParseResult pr;

  if (inBuf.size() > MAX_HEADER_BYTES) {
    pr.error = true;
    pr.errorStatus = 431;
    pr.errorReason = "Request Header Fields Too Large";
    return pr;
  }

  // Find end of headers
  size_t end = inBuf.find("\r\n\r\n");
  if (end == std::string::npos) {
    // Not enough data yet (wait for more recv())
    return pr;
  }

  // Extract header block (excluding the last "\r\n\r\n")
  std::string headerBlock = inBuf.slice(0, end);
  // Consume header block + delimiter from buffer so next request can be parsed later
  inBuf.consume(end + 4);

  outReq.clear();

  // Parse headerBlock line-by-line
  std::istringstream iss(headerBlock);
  std::string line;

  // --- Request line ---
  if (!std::getline(iss, line)) {
    pr.error = true;
    return pr;
  }
  if (!line.empty() && line[line.size()-1] == '\r') line.erase(line.size()-1);

  std::istringstream rls(line);
  if (!(rls >> outReq.method >> outReq.target >> outReq.version)) {
    pr.error = true;
    return pr;
  }

  // Basic sanity
  if (outReq.version != "HTTP/1.1" && outReq.version != "HTTP/1.0") {
    pr.error = true;
    pr.errorStatus = 505;
    pr.errorReason = "HTTP Version Not Supported";
    return pr;
  }

  // --- Headers ---
  while (std::getline(iss, line)) {
    if (!line.empty() && line[line.size()-1] == '\r') line.erase(line.size()-1);
    if (line.empty()) break;

    size_t colon = line.find(':');
    if (colon == std::string::npos) {
      pr.error = true;
      return pr;
    }

    std::string key = to_lower(trim(line.substr(0, colon)));
    std::string val = trim(line.substr(colon + 1));
    outReq.headers[key] = val;

    // Step 5 policy: reject chunked requests (we don't support bodies yet)
    if (key == "transfer-encoding") {
      std::string v = to_lower(val);
      if (v.find("chunked") != std::string::npos) {
        pr.error = true;
        pr.errorStatus = 501;
        pr.errorReason = "Not Implemented";
        return pr;
      }
    }
  }

  pr.complete = true;
  return pr;
}
