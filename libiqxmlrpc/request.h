//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef IQXMLRPC_REQUEST_H
#define IQXMLRPC_REQUEST_H

#include <string>
#include <vector>

#include "parse_depth.h"
#include "value.h"

namespace iqxmlrpc {

class Request;
typedef std::vector<Value> Param_list;

//! Build request object from XML-formed string.
LIBIQXMLRPC_API  Request* parse_request( const std::string& );

//! Build request object from XML-formed string, with a maximum XML nesting
//! depth other than DEFAULT_MAX_PARSE_DEPTH (see parse_depth.h). Throws
//! std::invalid_argument for a max_depth that check_max_parse_depth() rejects.
LIBIQXMLRPC_API  Request* parse_request( const std::string&, int max_depth );

//! Dump Request to XML.
LIBIQXMLRPC_API std::string dump_request( const Request& );

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4251)
#endif

//! Incoming RPC request.
class LIBIQXMLRPC_API Request {
public:
  typedef Param_list::const_iterator const_iterator;

  Request( const std::string& name, const Param_list& params );

  const std::string& get_name()   const { return name; }
  const Param_list&  get_params() const { return params; }

  //! Move params out of the request. After this, get_params() returns empty.
  //! The request should not be used after calling this method.
  [[nodiscard]] Param_list take_params() { return std::move(params); }

private:
  std::string name;
  Param_list  params;
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace iqxmlrpc

#endif
