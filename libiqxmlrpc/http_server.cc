//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include "http_server.h"
#include "server.h"
#include "server_conn.h"
#include "sysinc.h"

using namespace iqnet;

namespace iqxmlrpc {

namespace {

//! Represents server-side \b HTTP non-blocking connection.
class Http_server_connection:
  public iqnet::Connection,
  public Server_connection
{
  iqnet::Reactor_base* reactor = nullptr;
  //! An error reply is queued or sent: read and drop the rest of the
  //! request until the client closes, or until the server's discard
  //! timeout or discard limit closes the connection.
  bool discard_input = false;
  size_t discarded = 0;

public:
  explicit Http_server_connection( const iqnet::Socket& );

  Http_server_connection(const Http_server_connection&) = delete;
  Http_server_connection& operator=(const Http_server_connection&) = delete;

  void set_reactor( iqnet::Reactor_base* r ) { reactor = r; }

  void post_accept() override;
  void finish() override;

  void handle_input( bool& ) override;
  void handle_output( bool& ) override;

  void terminate_idle() override;

  bool catch_in_reactor() const override { return true; }
  void log_exception( const std::exception& ) override;
  void log_unknown_exception() override;

private:
  void do_schedule_response() override;
};

typedef Server_conn_factory<Http_server_connection> Http_conn_factory;

} // anonymous namespace

//
// Http_server
//

Http_server::Http_server(const iqnet::Inet_addr& bind_addr, Executor_factory_base* ef):
  Server(bind_addr, new Http_conn_factory, ef)
{
  static_cast<Http_conn_factory*>(get_conn_factory())->post_init(this, get_reactor());
}

//
// Http_server_connection
//

Http_server_connection::Http_server_connection( const iqnet::Socket& s ):
  Connection( s ),
  Server_connection( s.get_peer_addr() )
{
}


void Http_server_connection::post_accept()
{
  sock.set_non_blocking(true);
  start_idle();
  // When this throws, the factory deletes the connection, so nothing may
  // keep a pointer to it. The reactor goes first: unregistering from it
  // does not touch the firewall, which the Acceptor releases.
  reactor->register_handler( this, Reactor_base::INPUT );
  try {
    server->register_connection(this);
  }
  catch( ... )
  {
    reactor->unregister_handler( this );
    throw;
  }
}


void Http_server_connection::finish()
{
  invalidate_guard();
  server->unregister_connection(this);
  delete this;
}


void Http_server_connection::handle_input( bool& terminate )
{
  try {
    size_t n = recv( read_buf(), read_buf_sz() );

    if( !n )
    {
      terminate = true;
      return;
    }

    // The connection closes after an error reply. Closing it while the
    // client still sends resets it, and a client that sends the whole
    // request before it reads gets the reset instead of the reply. So the
    // connection closes in stages (RFC 7230, 6.6): handle_output() sends
    // the reply, half-closes and registers INPUT again, and input is
    // dropped until the client closes, or until the server's discard
    // timeout or discard limit.
    if( discard_input )
    {
      if( discard_limit_reached( discarded, n ) )
        terminate = true;
      return;
    }

    // While a reply is queued, do not read more input: a request read now
    // would run while that reply is still being sent, and both the
    // executor and handle_output() would use `response`. handle_output()
    // registers INPUT again once a keep-alive reply has been sent.
    auto packet = read_request( std::string(read_buf(), n) );
    if( !packet )
    {
      if( !response.empty() )  // "100 Continue" queued by read_request()
        reactor->unregister_handler( this, Reactor_base::INPUT );
      return;
    }

    stop_idle();
    reactor->unregister_handler( this, Reactor_base::INPUT );
    server->schedule_execute( std::move(packet), this );
  }
  catch( const http::Error_response& e )
  {
    server->log_err_msg( std::string("Http: ") + e.what() );
    keep_alive = false;
    schedule_response( new http::Packet(e) );  // NOLINT(cppcoreguidelines-slicing)
    // The reactor handles input before output. While input is registered,
    // a client that keeps sending, or has closed its side, would keep the
    // reply from going out. So input waits until the reply is sent.
    reactor->unregister_handler( this, Reactor_base::INPUT );
    discard_input = true;
    server->start_discard_timer( this );
  }
}


void Http_server_connection::handle_output( bool& terminate )
{
  // Defensive check: prevent unsigned underflow if offset exceeds length
  // This should never happen in normal operation, but protects against
  // corruption or logic errors that could cause buffer over-read in send()
  if (response_offset > response.length()) {
    server->log_err_msg("Response offset corruption detected, resetting connection");
    response.clear();
    response_offset = 0;
    terminate = true;
    return;
  }

  // Use offset tracking instead of O(n) string erase for partial sends
  size_t remaining = response.length() - response_offset;
  size_t sz = send( response.c_str() + response_offset, remaining );

  if( sz == remaining )
  {
    // Free the block: clear() keeps it, and a keep-alive connection
    // would hold its last response while it waits for a request.
    std::string().swap(response);
    response_offset = 0;

    if( keep_alive )
    {
      reactor->unregister_handler( this, Reactor_base::OUTPUT );
      start_idle();
      reactor->register_handler( this, Reactor_base::INPUT );
    }
    else if( discard_input )
    {
      // Half-close after the error reply: the client sees the end of the
      // reply, and handle_input() drops input until the client closes.
      // 1 is SHUT_WR, and SD_SEND on Windows.
      (void)::shutdown( sock.get_handler(), 1 );
      reactor->register_handler( this, Reactor_base::INPUT );
      reactor->unregister_handler( this, Reactor_base::OUTPUT );
    }
    else
      terminate = true;

    return;
  }

  // Partial send - just advance offset (O(1) instead of O(n) erase)
  response_offset += sz;
}


void Http_server_connection::do_schedule_response()
{
  reactor->register_handler( this, iqnet::Reactor_base::OUTPUT );
}


void Http_server_connection::terminate_idle()
{
  // Called by the server's idle or discard timeout, when no executor
  // works on this connection.
  reactor->unregister_handler( this );
  finish();
}


void Http_server_connection::log_exception( const std::exception& ex )
{
  std::string s( "iqxmlrpc::Http_server_connection: " );
  s += ex.what();
  server->log_err_msg( s );
}


void Http_server_connection::log_unknown_exception()
{
  server->log_err_msg( "iqxmlrpc::Http_server_connection: unknown exception." );
}

} // namespace iqxmlrpc
