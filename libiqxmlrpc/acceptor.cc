//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include "acceptor.h"

#include "connection.h"
#include "conn_factory.h"
#include "firewall.h"
#include "inet_addr.h"
#include "net_except.h"
#include "ssl_lib.h"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <thread>

#ifndef WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace iqnet;

namespace {

int open_reserve_fd()
{
#ifndef WIN32
  return ::open( "/dev/null", O_RDONLY | O_CLOEXEC );
#else
  return -1;
#endif
}

void close_reserve_fd( int& fd )
{
#ifndef WIN32
  if( fd >= 0 )
    ::close( fd );
#endif
  fd = -1;
}

// accept() errors about one client, or "nothing is queued": the next
// poll() tries again, and a warning would only be noise. Linux reports
// network errors of the waiting connection from accept(), and accept(2)
// says to treat them like EAGAIN; EPERM means a firewall rule refused it.
bool transient_error( int err )
{
#ifndef WIN32
  return err == EAGAIN || err == EWOULDBLOCK || err == EINTR ||
         err == ECONNABORTED || err == EPROTO || err == EPERM ||
         err == ENETDOWN || err == ENETUNREACH || err == EHOSTDOWN ||
         err == EHOSTUNREACH || err == ENOPROTOOPT || err == EOPNOTSUPP
#ifdef ENONET
         || err == ENONET
#endif
         ;
#else
  return err == WSAEWOULDBLOCK || err == WSAEINTR || err == WSAECONNRESET;
#endif
}

// accept() errors of the listening socket itself. No client causes them,
// and they do not go away, so they stop the server.
bool listener_error( int err )
{
#ifndef WIN32
  return err == EBADF || err == ENOTSOCK || err == EINVAL || err == EFAULT;
#else
  return err == WSAENOTSOCK || err == WSAEINVAL || err == WSAEFAULT ||
         err == WSANOTINITIALISED;
#endif
}

// Errors that freeing one descriptor can fix. Not ENOBUFS or ENOMEM:
// a free descriptor gives no memory, and it would drop a client for nothing.
bool out_of_descriptors( int err )
{
#ifndef WIN32
  return err == EMFILE || err == ENFILE;
#else
  return err == WSAEMFILE;
#endif
}

// Returns false when the firewall denies the peer; then the socket has
// been sent the firewall's message and closed.
bool admitted( Firewall_base& fw, Socket& sock )
{
  try {
    if( fw.grant( sock.get_peer_addr() ) )
      return true;

    const std::string msg = fw.message();
    if( !msg.empty() )
      sock.send_shutdown( msg.c_str(), msg.size() );
    else
      sock.shutdown();
  }
  catch( ... )
  {
    sock.close();  // e.g. send() to a client that has reset already
    throw;
  }

  sock.close();
  return false;
}

} // namespace


Acceptor::Acceptor( const iqnet::Inet_addr& bind_addr, Accepted_conn_factory* factory_, Reactor_base* reactor_ ):
  sock(),
  factory(factory_),
  reactor(reactor_),
  firewall(),
  error_log_()
{
  try {
    sock.bind( bind_addr );
    // Non-blocking, so accept() cannot block the reactor when the waiting
    // connection is gone (reset by the client, or dropped by the kernel
    // when accept() fails with EMFILE on macOS). On macOS, BSD and Windows
    // accepted sockets inherit this mode; the built-in connections make
    // their sockets non-blocking anyway.
    sock.set_non_blocking( true );
    listen();
    reactor->register_handler( this, Reactor_base::INPUT );
  }
  catch( ... )
  {
    sock.close();  // ~Socket() does not close: each failed start would leak one
    throw;
  }
  reserve_fd_ = open_reserve_fd();
}


Acceptor::~Acceptor()
{
  reactor->unregister_handler(this);
  sock.close();
  close_reserve_fd( reserve_fd_ );
}


void Acceptor::set_firewall( std::shared_ptr<Firewall_base> fw )
{
  std::atomic_store(&firewall, std::move(fw));
}


void Acceptor::set_error_log( Error_log log )
{
  error_log_ = std::move( log );
}


// Clients can cause warnings, so each kind is written at most once per
// second. Each kind has its own limit, so one kind does not hide another.
void Acceptor::warn( Warning kind, const std::string& text )
{
  const auto now = std::chrono::steady_clock::now();
  Time& last = last_warning_[kind];
  if( last && now - *last < std::chrono::seconds( 1 ) )
    return;
  last = now;

  if( error_log_ )
    error_log_( text );
  else
    (void)std::fprintf( stderr, "iqxmlrpc: WARNING: %s\n", text.c_str() );
}


// The reactor does not catch exceptions from the acceptor, so one that
// leaves this handler stops Server::work(). accept() lets out only the
// errors that no client causes and that do not go away.
void Acceptor::handle_input( bool& )
{
  accept();
}


inline void Acceptor::listen()
{
  sock.listen( 100 );
}


void Acceptor::accept()
{
  Socket new_sock( -1, Inet_addr() );
  int err = 0;

  if( !sock.try_accept( new_sock, err ) )
  {
    accept_failed( err );
    return;
  }

  // The spare is lost if another thread took the freed slot during a shed,
  // or if the table was full when this Acceptor was built. Take it back
  // now that descriptors are free again, so the next flood finds one.
  if( reserve_fd_ < 0 )
    reserve_fd_ = open_reserve_fd();

  // A client must not be able to stop the server, so a connection that
  // fails to start is only reported.
  try {
    start_connection( new_sock );
  }
  catch( const ssl::not_initialized& )
  {
    throw;  // no connection can start until SSL is set up
  }
  catch( const std::exception& e )
  {
    warn( SETUP_FAILED, std::string( "failed to accept a connection: " ) + e.what() );
  }
  catch( ... )
  {
    warn( SETUP_FAILED, "failed to accept a connection: unknown exception" );
  }
}


void Acceptor::start_connection( Socket& new_sock )
{
  // Local shared_ptr copy keeps firewall alive: set_firewall() may replace it concurrently.
  auto fw = std::atomic_load(&firewall);
  if( fw && !admitted( *fw, new_sock ) )
    return;

  try {
    factory->create_accepted( new_sock );
  }
  catch( ... )
  {
    // grant() counted this peer, and no finish() will release it, because
    // the connection was not built. The socket is not closed here: a
    // Connection that took it has closed it in its destructor.
    if( fw )
      fw->release( new_sock.get_peer_addr() );
    throw;
  }
}


// The connection that made accept() fail may still be queued, and then
// poll() reports the listener again at once. Drop that connection when
// a spare descriptor allows it; otherwise wait a little, so the reactor
// does not spin at full CPU while the error lasts.
void Acceptor::accept_failed( int err )
{
  if( transient_error( err ) )
    return;

  if( listener_error( err ) )
    throw network_error( "accept()", true, err );

  bool wait = true;
  if( out_of_descriptors( err ) && reserve_fd_ >= 0 )
  {
    const int shed_err = shed_one_connection();
    if( !shed_err )
    {
      warn( DROPPED_CONNECTION, "out of file descriptors, dropped an incoming connection" );
      return;
    }
    // Nothing is queued any more, so poll() does not report it again.
    wait = !transient_error( shed_err );
  }

  warn( ACCEPT_FAILED, network_error( "accept()", true, err ).what() );
  if( wait )
    std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
}


// Frees the spare descriptor, accepts the waiting connection, closes it,
// and takes the spare back. Returns 0 when it dropped a connection, or
// the error of that accept(): EMFILE when another thread took the freed
// slot, a transient one when nothing is queued (macOS drops the
// connection itself when accept() fails with EMFILE). A lost spare comes
// back on the next normal accept().
int Acceptor::shed_one_connection()
{
  close_reserve_fd( reserve_fd_ );

  Socket dropped( -1, Inet_addr() );
  int err = 0;
  if( sock.try_accept( dropped, err ) )
    dropped.close();

  reserve_fd_ = open_reserve_fd();
  return err;
}
