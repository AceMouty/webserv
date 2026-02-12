#ifndef HTTP_RESPONSE_HPP
#define HTTP_RESPONSE_HPP

#include <string>
#include <map>

struct Response {
  int status;
  std::string reason;
  std::map<std::string, std::string> headers;
  std::string body;
};

#endif
