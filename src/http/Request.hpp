#ifndef HTTP_REQUEST_HPP
#define HTTP_REQUEST_HPP

#include <string>
#include <map>

struct Request {
  std::string method;
  std::string target;
  std::string version;
  std::map<std::string, std::string> headers;

  void clear() {
    method.clear();
    target.clear();
    version.clear();
    headers.clear();
  }
};

#endif
