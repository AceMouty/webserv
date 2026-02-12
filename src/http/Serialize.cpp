#include "Serialize.hpp"
#include <sstream>

static std::string itos_int(int n) {
  std::ostringstream oss;
  oss << n;
  return oss.str();
}

Response make_text(int status, const std::string &reason, const std::string &body) {
  Response r;
  r.status = status;
  r.reason = reason;
  r.body = body;
  r.headers["Content-Type"] = "text/plain; charset=utf-8";
  return r;
}

/*
  Turn a Response struct into raw HTTP/1.1 bytes.
  For now we always send Content-Length and (optionally) Connection: close.
*/
std::string serialize_response(const Response &res, bool closeConn) {
  std::string out;

  out += "HTTP/1.1 " + itos_int(res.status) + " " + res.reason + "\r\n";

  // Ensure Content-Length exists and is correct
  out += "Content-Length: " + itos_int((int)res.body.size()) + "\r\n";

  // Connection header (step 5: we will close after each response)
  out += "Connection: ";
  out += (closeConn ? "close" : "keep-alive");
  out += "\r\n";

  // User headers
  for (std::map<std::string, std::string>::const_iterator it = res.headers.begin();
       it != res.headers.end(); ++it) {
    out += it->first + ": " + it->second + "\r\n";
  }

  out += "\r\n";
  out += res.body;

  return out;
}
