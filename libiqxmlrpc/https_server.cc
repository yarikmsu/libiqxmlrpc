//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include "https_server.h"
#include "server_conn.h"
#include "ssl_connection.h"

using namespace iqnet;

namespace iqxmlrpc {

namespace {

//! Represents server-side \b HTTPS non-blocking connection.
class Https_server_connection:
  public iqnet::ssl::Reaction_connection,
  public iqxmlrpc::Server_connection
{
  //! An error reply is queued or sent: read and drop the rest of the
  //! request until the client closes, or until the server's discard
  //! timeout or discard limit closes the connection.
  bool discard_input = false;
  size_t discarded = 0;

public:
  explicit Https_server_connection( const iqnet::Socket& );

  void post_accept() override { Reaction_connection::post_accept(); }
  void finish() override;

  void terminate_idle() override;

  bool catch_in_reactor() const override { return true; }
  void log_exception( const std::exception& ) override;
  void log_unknown_exception() override;

protected:
  void my_reg_recv();
  void accept_succeed() override;
  void recv_succeed( bool& terminate, size_t req_len, size_t real_len ) override;
  void send_succeed( bool& terminate ) override;
  void close_notify_sent( bool& terminate ) override;
  void do_schedule_response() override;
};

typedef Server_conn_factory<Https_server_connection> Https_conn_factory;

} // anonymous namespace

//
// Https_server
//

Https_server::Https_server(const iqnet::Inet_addr& bind_addr, Executor_factory_base* ef):
  Server(bind_addr, new Https_conn_factory, ef)
{
  static_cast<Https_conn_factory*>(get_conn_factory())->post_init(this, get_reactor());
}

bool Https_server::is_tls() const noexcept
{
  return true;
}


//
// Https_server_connection
//

Https_server_connection::Https_server_connection( const iqnet::Socket& s ):
  ssl::Reaction_connection( s ),
  Server_connection( s.get_peer_addr() )
{
}


inline void Https_server_connection::my_reg_recv()
{
  reg_recv( read_buf(), read_buf_sz() );
}


void Https_server_connection::finish()
{
  invalidate_guard();
  server->unregister_connection(this);
  delete this;
}


void Https_server_connection::terminate_idle()
{
  // Called by the server's idle or discard timeout, when no executor
  // works on this connection. The reactor keeps a pointer to the
  // connection by socket number, so remove it there before deleting.
  cancel_events();
  finish();
}


void Https_server_connection::accept_succeed()
{
  server->register_connection(this);
  start_idle();
  my_reg_recv();
}


void Https_server_connection::recv_succeed( bool& terminate, size_t, size_t real_len )
{
  // The connection closes after an error reply. Closing it while the
  // client still sends resets it, and a client that sends the whole
  // request before it reads gets the reset instead of the reply. So the
  // connection closes in stages (RFC 7230, 6.6): send the reply, then
  // close_notify, and drop input until the client closes, or until the
  // server's discard timeout or discard limit. After close_notify,
  // OpenSSL drops TLS handshake records, so a client that sends a
  // KeyUpdate now gets an SSL error and may miss the reply; this is very
  // rare.
  if( discard_input )
  {
    if( discard_limit_reached( discarded, real_len ) )
      terminate = true;
    else
      my_reg_recv();
    return;
  }

  try
  {
    std::string s( read_buf(), real_len );
    auto packet = read_request( s );

    if( !packet )
    {
      if (response.empty())
        my_reg_recv();
      return;
    }

    stop_idle();
    server->schedule_execute( std::move(packet), this );
  }
  catch( const http::Error_response& e )
  {
    server->log_err_msg( std::string("Https: ") + e.what() );
    keep_alive = false;
    discard_input = true;
    server->start_discard_timer( this );
    schedule_response( new http::Packet(e) );  // NOLINT(cppcoreguidelines-slicing)
  }
}


void Https_server_connection::send_succeed( bool& terminate )
{
  // Free the block. Assigning an empty string is not enough: libstdc++
  // copies a short string into the block it already has.
  std::string().swap(response);

  if( discard_input )
    reg_close_notify();
  else if( keep_alive )
  {
    start_idle();
    my_reg_recv();
  }
  else
    terminate = reg_shutdown();
}


void Https_server_connection::close_notify_sent( bool& )
{
  my_reg_recv();
}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4996)
#endif

void Https_server_connection::do_schedule_response()
{
  reg_send( response.data(), response.length() );
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

void Https_server_connection::log_exception( const std::exception& ex )
{
  std::string s( "iqxmlrpc::Https_server_connection: " );
  s += ex.what();
  server->log_err_msg( s );
}


void Https_server_connection::log_unknown_exception()
{
  server->log_err_msg( "iqxmlrpc::Https_server_connection: unknown exception." );
}

} // namespace iqxmlrpc
