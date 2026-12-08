//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include <memory>

#include "client_conn.h"
#include "client_opts.h"
#include "http.h"
#include "http_errors.h"
#include "http_host.h"

namespace iqxmlrpc {

namespace {

// The client sends its body together with the header and reads the first
// reply as the final one, so it cannot wait for a "100 Continue".
void reject_expect( const XHeaders& xheaders )
{
  if (xheaders.find("expect") != xheaders.end())
    throw Client_request_error( "Expect is not supported" );
}

// Builds the header of a request. A URI, vhost, user name or X-header that
// cannot be sent throws Client_request_error. http::Http_header_error is
// not let through: it is an Error_response with code 400, and would look
// like a reply of the server.
std::unique_ptr<http::Request_header> make_request_header(
  const Client_options& opts, const std::string& uri, const XHeaders& xheaders )
{
  using namespace http;

  reject_expect( opts.xheaders() );
  reject_expect( xheaders );

  try {
    auto req_h = std::make_unique<Request_header>(
      uri, opts.vhost(), opts.addr().get_port() );

    if (opts.has_authinfo())
      req_h->set_authinfo( opts.auth_user(), opts.auth_passwd() );

    req_h->set_xheaders( opts.xheaders() );
    req_h->set_xheaders( xheaders );

    // A Host X-header replaces the value made from the vhost.
    if (!is_host_and_port( req_h->host() ))
      throw Client_request_error( "invalid Host header" );
    return req_h;
  }
  catch (const Http_header_error& e) {
    throw Client_request_error( e.reason() );
  }
}

} // anonymous namespace

Client_connection::Client_connection():
  preader(),
  read_buf_()
{
}

// Not in the constructor: Client_connection is the first base of the
// client connections, so it is built before their iqnet::Connection base
// takes the socket. A std::bad_alloc there left the socket with no owner.
char* Client_connection::read_buf()
{
  if( read_buf_.empty() )
    read_buf_.resize( read_buf_capacity );
  return read_buf_.data();
}

Client_connection::~Client_connection() = default;

Response Client_connection::process_session( const Request& req, const XHeaders& xheaders )
{
  using namespace http;

  std::string req_xml_str( dump_request(req) );

  Packet req_p(
    make_request_header( opts(), decorate_uri(), xheaders ).release(), req_xml_str );
  req_p.set_keep_alive( opts().keep_alive() );

  auto res_p = do_process_session(req_p.dump());

  const auto* res_h =
    static_cast<const Response_header*>(res_p->header());

  if( res_h->code() != 200 )
    throw Error_response( res_h->phrase(), res_h->code() );

  return parse_response( res_p->content(), opts().max_parse_depth() );
}

std::unique_ptr<http::Packet> Client_connection::read_response( const std::string& s, bool hdr_only )
{
  // Re-apply the limit before each chunk so that any change to
  // max_response_sz() takes effect immediately.  Packet_reader
  // accumulates total_sz across reads, so cumulative size enforcement
  // is preserved even when the limit value is re-set.  This mirrors
  // the server pattern in server_conn.cc where set_max_size() precedes
  // each read_request().
  preader.set_max_response_size( opts().max_response_sz() );
  // nullptr is a valid return meaning the packet is incomplete (more data expected).
  // The caller must supply subsequent data chunks via further calls until a non-null
  // packet is returned: each connection passes one read per event.
  return preader.read_response( s, hdr_only );
}

std::string Client_connection::decorate_uri() const
{
  return opts().uri();
}

} // namespace iqxmlrpc

// vim:ts=2:sw=2:et
