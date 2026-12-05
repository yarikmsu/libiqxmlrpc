//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2026 Yaroslav Gorbunov

#ifndef IQXMLRPC_PARSE_DEPTH_H
#define IQXMLRPC_PARSE_DEPTH_H

#include "api_export.h"

namespace iqxmlrpc {

//! Default maximum XML nesting depth of a request or response (DoS
//! protection). The root element is at depth 0, and each array or struct
//! level adds 3, so 32 allows 9 nested arrays or structs in a message.
//! Server::set_max_parse_depth() and Client_base::set_max_parse_depth()
//! change it.
constexpr int DEFAULT_MAX_PARSE_DEPTH = 32;

//! Lowest maximum depth that can be set. The faultCode value of a fault
//! response is at depth 6, so a lower limit would turn every fault reply
//! into Parse_depth_error.
constexpr int MIN_PARSE_DEPTH_LIMIT = 6;

//! Highest maximum depth that can be set. The parser recurses once per
//! nesting level, so a higher limit lets a hostile message use more stack.
constexpr int MAX_PARSE_DEPTH_LIMIT = 256;

static_assert(DEFAULT_MAX_PARSE_DEPTH >= MIN_PARSE_DEPTH_LIMIT &&
              DEFAULT_MAX_PARSE_DEPTH <= MAX_PARSE_DEPTH_LIMIT,
              "the default depth must pass check_max_parse_depth()");

//! Throws std::invalid_argument unless
//! MIN_PARSE_DEPTH_LIMIT <= max_depth <= MAX_PARSE_DEPTH_LIMIT.
LIBIQXMLRPC_API void check_max_parse_depth(int max_depth);

} // namespace iqxmlrpc

#endif
