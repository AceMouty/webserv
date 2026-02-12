#include "Router.hpp"
#include "http/Serialize.hpp"

/*
  routing:
  - GET /health => 200 ok
  - GET /       => 200 hello
  - else        => 404
*/
Response Router::handle(const Request &req) {
  if (req.method == "GET" && req.target == "/health") {
    return make_text(200, "OK", "ok\n");
  }
  if (req.method == "GET" && req.target == "/") {
    return make_text(200, "OK", "hello from step 5\n");
  }
  return make_text(404, "Not Found", "not found\n");
}
