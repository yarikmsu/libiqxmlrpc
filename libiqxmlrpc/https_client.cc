//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include "https_client.h"

#include <string>

#include "client_opts.h"
#include "http_host.h"
#include "num_conv.h"
#include "reactor_impl.h"
#include "safe_math.h"

using namespace iqnet;

namespace iqxmlrpc {

//
// Proxy_request_header
//

class LIBIQXMLRPC_API Proxy_request_header: public http::Header {
public:
  explicit Proxy_request_header( const iqnet::Inet_addr& connect_addr ):
    addr_(connect_addr) {}

private:
  std::string dump_head() const override
  {
    return
      "CONNECT "
      + addr_.get_host_name() + ":"
      + num_conv::to_string(addr_.get_port())
      + " HTTP/1.0\r\n";
  }

  const iqnet::Inet_addr& addr_;
};

//
// Https_proxy_client_connection
//

Https_proxy_client_connection::Https_proxy_client_connection(
  const iqnet::Socket& s,
  bool nb
):
  Client_connection(),
  Connection( s ),
  reactor( new Reactor<Null_lock> ),
  resp_packet(),
  non_blocking(nb),
  out_str(),
  out_str_offset(0),
  expected_hostname_(),
  tls_conn_()
{
  sock.set_non_blocking( nb );
}

Https_proxy_client_connection::~Https_proxy_client_connection() = default;

std::unique_ptr<http::Packet> Https_proxy_client_connection::do_process_session( const std::string& s )
{
  if( !tls_conn_ )
  {
    // A failed start_tls() has given the socket away and closed it.
    if( !sock.is_valid() )
      throw iqnet::network_error( "Connection closed after a failed TLS setup.", false );

    setup_tunnel();
    resp_packet.reset();  // Tunnel response no longer needed

#ifdef IQXMLRPC_TESTING
    // Use factory if provided (for testing), otherwise create real SSL connection
    if (ssl_factory_) {
      return ssl_factory_(sock, non_blocking, s);
    }
#endif

    start_tls();
  }

  tls_conn_->set_options(opts());
  return tls_conn_->do_process_session(s);
}

void Https_proxy_client_connection::start_tls()
{
  // The TLS connection takes over the socket: once its iqnet::Connection
  // base is built, its ~Connection() closes it, also when the code below
  // throws. Forget it here, so that our own ~Connection() does not close the
  // same number again later, when it may belong to another file. If the
  // object cannot be built at all (std::bad_alloc), the descriptor leaks.
  const iqnet::Socket tunnel = sock;
  sock.release();

  auto conn = std::make_unique<Https_client_connection>(tunnel, non_blocking);
  conn->set_options(opts());
  if (!expected_hostname_.empty())
    conn->set_ssl_expected_hostname(expected_hostname_);
  conn->post_connect();

  tls_conn_ = std::move(conn);
}

void Https_proxy_client_connection::setup_tunnel()
{
  // SECURITY: the target host goes into the CONNECT line as it is, and the
  // proxy resolves it, not this side. A space would add a word to the line,
  // and a ':' or '/' would move the place where the port starts, so a lax
  // proxy may connect to another port.
  const iqnet::Inet_addr& addr = opts().addr();
  if (!http::is_host_and_port( addr.get_host_name() + ":" + std::to_string(addr.get_port()) ))
    throw Client_request_error( "invalid CONNECT host" );

  reactor->register_handler( this, Reactor_base::OUTPUT );

  Proxy_request_header h(opts().addr());
  out_str = h.dump();
  out_str_offset = 0;  // Reset offset for new request

  do {
    int to = opts().timeout() >= 0 ? opts().timeout() * 1000 : -1;
    if( !reactor->handle_events(to) )
      throw Client_timeout();
  }
  while( !resp_packet );

  const auto* res_h =
    static_cast<const http::Response_header*>(resp_packet->header());

  if( res_h->code() != 200 )
    throw http::Error_response( res_h->phrase(), res_h->code() );
}

void Https_proxy_client_connection::handle_output( bool& )
{
  // Use offset tracking instead of string.erase() for O(1) vs O(n) performance
  size_t remaining = out_str.length() - out_str_offset;
  size_t sz = send( out_str.c_str() + out_str_offset, remaining );
  safe_math::add_assign(out_str_offset, sz);

  if( out_str_offset >= out_str.length() )
  {
    out_str.clear();  // Release memory
    out_str_offset = 0;
    reactor->unregister_handler( this, Reactor_base::OUTPUT );
    reactor->register_handler( this, Reactor_base::INPUT );
  }
}

void Https_proxy_client_connection::handle_input( bool& )
{
  // One read for each event, as in Http_client_connection::handle_input().
  const size_t sz = recv( read_buf(), read_buf_sz() );
  if( sz == 0 )
    throw iqnet::network_error( "Connection closed by peer.", false );

  resp_packet = read_response( std::string(read_buf(), sz), true );

  if( resp_packet )
  {
    reactor->unregister_handler( this );
  }
}

//
// Https_client_connection
//

Https_client_connection::Https_client_connection( const iqnet::Socket& s, bool nb ):
  Client_connection(),
  iqnet::ssl::Reaction_connection( s ),
  reactor( new Reactor<Null_lock> ),
  resp_packet(),
  out_str(),
  established(false),
  closed(false)
{
  iqnet::ssl::Reaction_connection::sock.set_non_blocking( nb );
}


inline void Https_client_connection::reg_send_request()
{
  reg_send( out_str.c_str(), out_str.length() );
}


std::unique_ptr<http::Packet> Https_client_connection::do_process_session( const std::string& s )
{
  out_str = s;
  resp_packet.reset();

  if( established )
    reg_send_request();

  do {
    int to = opts().timeout() >= 0 ? opts().timeout() * 1000 : -1;
    const bool got_event = reactor->handle_events(to);
    // When the peer closes the connection, the TLS layer ends it and the
    // reactor calls finish(). With no handler left, handle_events()
    // returns false, as on a timeout, so check this first.
    if( closed )
      throw iqnet::network_error( "Connection closed by peer.", false );
    if( !got_event )
      throw Client_timeout();
  }
  while( !resp_packet );

  return std::move(resp_packet);
}


void Https_client_connection::connect_succeed()
{
  established = true;
  reg_send_request();
}


void Https_client_connection::send_succeed( bool& )
{
  reg_recv( read_buf(), read_buf_sz() );
}


void Https_client_connection::recv_succeed( bool&, size_t, size_t sz )
{
  if( !sz )
    throw iqnet::network_error( "Connection closed by peer.", false );

  std::string s( read_buf(), sz );
  resp_packet = read_response( s );

  if( !resp_packet )
  {
    reg_recv( read_buf(), read_buf_sz() );
  }
}

} // namespace iqxmlrpc

// vim:ts=2:sw=2:et
