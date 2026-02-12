#ifndef APP_ROUTER_HPP
#define APP_ROUTER_HPP

#include "http/Request.hpp"
#include "http/Response.hpp"

class Router {
public:
  Response handle(const Request &req);
};

#endif
