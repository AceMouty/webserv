#ifndef HTTP_PARSER_HPP
#define HTTP_PARSER_HPP

#include "Request.hpp"
#include "util/Buffer.hpp"

/*
  ParseResult describes what happened after feeding the parser.
  - complete: we parsed a full request (headers only for step 5)
  - error:    parsing failed and you should respond with errorStatus
*/
struct ParseResult {
  bool complete;
  bool error;
  int  errorStatus;
  std::string errorReason;

  ParseResult() : complete(false), error(false), errorStatus(400), errorReason("Bad Request") {}
};

class HttpParser {
public:
  HttpParser();

  // Attempt to parse exactly one request from inBuf.
  // On success (complete=true), fills outReq and consumes bytes from inBuf.
  ParseResult parse_one(Buffer &inBuf, Request &outReq);

private:
  static std::string trim(const std::string &s);
  static std::string to_lower(const std::string &s);
};

#endif
