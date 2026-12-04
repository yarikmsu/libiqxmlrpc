//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include "request.h"
#include "request_parser.h"

#include "except.h"
#include "value.h"
#include "value_type_xml.h"
#include "xml_builder.h"

namespace iqxmlrpc {

Request*
parse_request( const std::string& request_string )
{
  return parse_request(request_string, DEFAULT_MAX_PARSE_DEPTH);
}

Request*
parse_request( const std::string& request_string, int max_depth )
{
  Parser parser(request_string, max_depth);
  RequestBuilder builder(parser);
  builder.build();
  return builder.get();
}

std::string
dump_request(const Request& request)
{
  XmlBuilder writer;
  XmlBuilder::Node root(writer, "methodCall");

  {
    XmlBuilder::Node name(writer, "methodName");
    name.set_textdata(request.get_name());
  }

  {
    XmlBuilder::Node params(writer, "params");
    for (const Value& v : request.get_params()) {
      XmlBuilder::Node param(writer, "param");
      value_to_xml(writer, v);
    }
  }

  writer.stop();
  return writer.content();
}

//
// Request
//

Request::Request( const std::string& name_, const Param_list& params_ ):
  name(name_),
  params(params_)
{
}

} // namespace iqxmlrpc
