#ifndef HTTP_SERIALIZE_HPP
#define HTTP_SERIALIZE_HPP

#include <string>
#include "Response.hpp"

std::string serialize_response(const Response &res, bool closeConn);

// Helper for plain text responses
Response make_text(int status, const std::string &reason, const std::string &body);

#endif
