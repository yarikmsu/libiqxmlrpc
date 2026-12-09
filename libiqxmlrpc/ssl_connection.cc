//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include <cerrno>
#include <cstdint>
#include <limits>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include "ssl_connection.h"
#include "sysinc.h"

using namespace iqnet;

#ifndef _WIN32
namespace {

// OpenSSL's socket BIO writes with write(). On Linux, a write to a socket
// whose peer has gone away raises SIGPIPE, which kills a program that
// does not ignore it. This BIO sends with MSG_NOSIGNAL, as Socket::send()
// does; on macOS, SO_NOSIGPIPE on the socket also covers older SDKs
// without MSG_NOSIGNAL. It implements only
// what libssl uses, as the deprecated BIO_meth_get_*() cannot copy the
// rest from BIO_s_socket(). Windows has no SIGPIPE and keeps SSL_set_fd().
#if defined(MSG_NOSIGNAL)
constexpr int send_flags = MSG_NOSIGNAL;
#else
constexpr int send_flags = 0;
#endif

int bio_socket( BIO* b )
{
  return static_cast<int>( reinterpret_cast<std::intptr_t>( BIO_get_data(b) ) );
}

// Like OpenSSL's sock_read(): the retry flag for EAGAIN, the EOF flag for
// a closed peer, which libssl 3.x asks for through BIO_CTRL_EOF.
int bio_read( BIO* b, char* out, int len )
{
  errno = 0;
  const auto n = static_cast<int>( ::recv( bio_socket(b), out, static_cast<size_t>(len), 0 ) );
  BIO_clear_retry_flags( b );
  if( n <= 0 )
  {
    if( BIO_sock_should_retry( n ) )
      BIO_set_retry_read( b );
    else if( n == 0 )
      BIO_set_flags( b, BIO_FLAGS_IN_EOF );
  }
  return n;
}

int bio_write( BIO* b, const char* in, int len )
{
  errno = 0;
  const auto n = static_cast<int>(
    ::send( bio_socket(b), in, static_cast<size_t>(len), send_flags ) );
  BIO_clear_retry_flags( b );
  if( n <= 0 && BIO_sock_should_retry( n ) )
    BIO_set_retry_write( b );
  return n;
}

long bio_ctrl( BIO* b, int cmd, long, void* ptr )
{
  switch( cmd )
  {
    case BIO_CTRL_FLUSH:  // nothing is buffered
      return 1;

    case BIO_CTRL_EOF:
      return BIO_test_flags( b, BIO_FLAGS_IN_EOF ) != 0;

    case BIO_C_GET_FD:  // SSL_get_fd()
      if( ptr )
        *static_cast<int*>(ptr) = bio_socket( b );
      return bio_socket( b );

    default:
      return 0;
  }
}

BIO_METHOD* make_socket_bio_method()
{
  const int index = BIO_get_new_index();
  if( index == -1 )
    return nullptr;

  BIO_METHOD* m = BIO_meth_new(
    index | BIO_TYPE_SOURCE_SINK | BIO_TYPE_DESCRIPTOR, "iqxmlrpc socket" );
  if( m && BIO_meth_set_read( m, bio_read ) && BIO_meth_set_write( m, bio_write ) &&
      BIO_meth_set_ctrl( m, bio_ctrl ) )
    return m;

  BIO_meth_free( m );
  return nullptr;
}

// Attaches the socket to ssl for reading and writing. The socket stays
// open when ssl is freed, as with SSL_set_fd().
bool set_socket_bio( SSL* ssl, int fd )
{
  // Made once and never freed, like OpenSSL's own methods.
  static BIO_METHOD* const method = make_socket_bio_method();
  if( !method )
    return false;

  BIO* bio = BIO_new( method );
  if( !bio )
    return false;

  BIO_set_data( bio, reinterpret_cast<void*>( static_cast<std::intptr_t>(fd) ) );
  BIO_set_init( bio, 1 );
  SSL_set_bio( ssl, bio, bio );
  return true;
}

} // namespace
#endif

ssl::Connection::Connection( const Socket& s ):
  iqnet::Connection( s ),
  ssl_ctx( ssl::ctx ),
  ssl(nullptr),
  expected_hostname_()
{
  if( !ssl_ctx )
    throw ssl::not_initialized();

  // A failure below reports the first queued entry, which must be its own.
  ERR_clear_error();
  ssl = SSL_new( ssl_ctx->context() );

  if( !ssl )
    throw ssl::exception();

#ifdef _WIN32
  if( !SSL_set_fd( ssl, static_cast<int>(sock.get_handler()) ) )
#else
  if( !set_socket_bio( ssl, sock.get_handler() ) )
#endif
  {
    // The destructor does not run when the constructor throws.
    SSL_free( ssl );
    ssl = nullptr;
    throw ssl::exception();
  }
}


ssl::Connection::~Connection()
{
  SSL_free( ssl );
}


void ssl::Connection::post_accept()
{
  ssl_accept();
}


void ssl::Connection::post_connect()
{
  ssl_connect();
}


void ssl::Connection::prepare_for_ssl_accept()
{
  ssl_ctx->prepare_verify(ssl, true);
}


void ssl::Connection::prepare_for_ssl_connect()
{
  ssl_ctx->prepare_verify(ssl, false);
  prepare_hostname_for_connect();
}


void ssl::Connection::ssl_accept()
{
  prepare_for_ssl_accept();
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_accept( ssl );

  if( ret != 1 )
    throw_io_exception( ssl, ret );
}


void ssl::Connection::prepare_hostname_for_connect()
{
  if (!expected_hostname_.empty()) {
    if (!SSL_set_tlsext_host_name(ssl, expected_hostname_.c_str())) {
      // The exception has its own text: drop the reason that OpenSSL
      // queued, so that later code on this thread does not report it.
      ERR_clear_error();
      throw ssl::exception("Failed to set SNI hostname");
    }
    if (ssl_ctx->hostname_verification_enabled()) {
      X509_VERIFY_PARAM* param = SSL_get0_param(ssl);
      if (!param)
        throw ssl::exception("Failed to get SSL verify parameters");
      X509_VERIFY_PARAM_set_hostflags(param, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
      if (!X509_VERIFY_PARAM_set1_host(param, expected_hostname_.c_str(),
                                       expected_hostname_.length()))
        throw ssl::exception("Failed to set hostname for verification");
    }
  } else {
    // Fallback: use Ctx-level shared hostname (not thread-safe when
    // clients connect to different hosts concurrently)
    ssl_ctx->prepare_sni(ssl);
    ssl_ctx->prepare_hostname_verify(ssl);
  }
}


void ssl::Connection::ssl_connect()
{
  prepare_for_ssl_connect();
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_connect( ssl );

  if( ret != 1 )
    throw_io_exception( ssl, ret );
}


void ssl::Connection::shutdown()
{
  if( shutdown_recved() && shutdown_sent() )
    return;

  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_shutdown( ssl );
  switch( ret )
  {
    case 1:
      return;

    case 0:
      // Clear stale entries before SSL_get_error() inspects the queue.
      ERR_clear_error();
      SSL_shutdown( ssl );
      // Its result is ignored, so a failure must not stay in the queue.
      ERR_clear_error();
      SSL_set_shutdown( ssl, SSL_RECEIVED_SHUTDOWN );
      break;

    default:
      throw_io_exception( ssl, ret );
  }
}


size_t ssl::Connection::send( const char* data, size_t len )
{
  // SECURITY: Prevent integer truncation when casting size_t to int.
  // On 64-bit systems, len > INT_MAX would wrap to negative/small value,
  // causing undefined behavior in the OpenSSL call.
  if (len > static_cast<size_t>(std::numeric_limits<int>::max())) {
    throw exception("SSL::send: buffer size exceeds INT_MAX");
  }

  // Handle partial writes by retrying until all data is sent.
  // In blocking mode, SSL_write typically writes all data or fails,
  // but this loop provides robustness if SSL_MODE_ENABLE_PARTIAL_WRITE
  // is enabled or in edge cases.
  size_t total_written = 0;

  while( total_written < len )
  {
    // Clear stale entries before SSL_get_error() inspects the queue.
    ERR_clear_error();
    int ret = SSL_write( ssl, data + total_written,
                         static_cast<int>(len - total_written) );

    if( ret <= 0 )
      throw_io_exception( ssl, ret );

    total_written += static_cast<size_t>(ret);
  }

  return total_written;
}


size_t ssl::Connection::recv( char* buf, size_t len )
{
  // SECURITY: Prevent integer truncation when casting size_t to int.
  // On 64-bit systems, len > INT_MAX would wrap to negative/small value,
  // causing undefined behavior in the OpenSSL call.
  if (len > static_cast<size_t>(std::numeric_limits<int>::max())) {
    throw exception("SSL::recv: buffer size exceeds INT_MAX");
  }

  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_read( ssl, buf, static_cast<int>(len) );

  if( ret <= 0 )
    throw_io_exception( ssl, ret );

  return static_cast<size_t>(ret);
}


inline bool ssl::Connection::shutdown_recved()
{
  return (SSL_get_shutdown(ssl) & SSL_RECEIVED_SHUTDOWN) != 0;
}


inline bool ssl::Connection::shutdown_sent()
{
  return SSL_get_shutdown(ssl) & SSL_SENT_SHUTDOWN;
}


// ----------------------------------------------------------------------------
// P3 Optimization: Non-throwing SSL I/O methods
// These return SslIoResult instead of throwing exceptions for the common
// WANT_READ/WANT_WRITE cases, providing ~800x performance improvement.
// ----------------------------------------------------------------------------

ssl::SslIoResult ssl::Connection::try_ssl_read( char* buf, size_t len, size_t& bytes_read )
{
  // SECURITY: Prevent integer truncation when casting size_t to int.
  // Returns ERROR for oversized buffers to maintain non-throwing semantics.
  if (len > static_cast<size_t>(std::numeric_limits<int>::max())) {
    bytes_read = 0;
    return SslIoResult::ERROR;
  }

  bytes_read = 0;
  // Clear stale entries before SSL_get_error() inspects the queue.
  // A lingering entry from earlier unrelated OpenSSL work (verify callback,
  // BIO helper, parallel teardown) would mask a benign WANT_READ as
  // SSL_ERROR_SSL. Contract required by SSL_get_error(3).
  ERR_clear_error();
  int ret = SSL_read( ssl, buf, static_cast<int>(len) );

  if( ret > 0 ) {
    bytes_read = static_cast<size_t>(ret);
    return SslIoResult::OK;
  }

  bool clean_close = false;
  return check_io_result( ssl, ret, clean_close );
}


ssl::SslIoResult ssl::Connection::try_ssl_write( const char* buf, size_t len, size_t& bytes_written )
{
  // SECURITY: Prevent integer truncation when casting size_t to int.
  // Returns ERROR for oversized buffers to maintain non-throwing semantics.
  if (len > static_cast<size_t>(std::numeric_limits<int>::max())) {
    bytes_written = 0;
    return SslIoResult::ERROR;
  }

  bytes_written = 0;
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_write( ssl, buf, static_cast<int>(len) );

  if( ret > 0 ) {
    bytes_written = static_cast<size_t>(ret);
    return SslIoResult::OK;  // Caller checks bytes_written for partial writes
  }

  bool clean_close = false;
  return check_io_result( ssl, ret, clean_close );
}


ssl::SslIoResult ssl::Connection::try_ssl_accept_nonblock()
{
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_accept( ssl );

  if( ret == 1 ) {
    return SslIoResult::OK;
  }

  bool clean_close = false;
  return check_io_result( ssl, ret, clean_close );
}


ssl::SslIoResult ssl::Connection::try_ssl_connect_nonblock()
{
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_connect( ssl );

  if( ret == 1 ) {
    return SslIoResult::OK;
  }

  bool clean_close = false;
  return check_io_result( ssl, ret, clean_close );
}


ssl::SslIoResult ssl::Connection::try_ssl_shutdown_nonblock()
{
  if( shutdown_recved() && shutdown_sent() ) {
    return SslIoResult::OK;
  }

  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_shutdown( ssl );

  if( ret == 1 ) {
    return SslIoResult::OK;
  }

  if( ret == 0 ) {
    // Phase 1 done (our close_notify sent); try phase 2 to read peer's.
    // Mark SSL_RECEIVED_SHUTDOWN unconditionally so non-ack'ing peers can't
    // wedge us. A real phase-2 error becomes CONNECTION_CLOSE (graceful
    // reactor tear-down) rather than a thrown ssl::exception from a
    // teardown path that previously couldn't throw.
    ERR_clear_error();
    int ret2 = SSL_shutdown( ssl );
    SSL_set_shutdown( ssl, SSL_RECEIVED_SHUTDOWN );
    if( ret2 < 0 ) {
      bool clean_close = false;
      SslIoResult phase2 = check_io_result( ssl, ret2, clean_close );
      if( phase2 == SslIoResult::ERROR ||
          phase2 == SslIoResult::CONNECTION_CLOSE ) {
        // Nobody reports this failure, so it must not stay in the queue.
        ERR_clear_error();
        return SslIoResult::CONNECTION_CLOSE;
      }
      // WANT_READ / WANT_WRITE: peer hasn't ack'd; cheaper to drop the
      // connection than to re-poll indefinitely. Reactor tear-down follows.
    }
    return SslIoResult::OK;
  }

  bool clean_close = false;
  const SslIoResult result = check_io_result( ssl, ret, clean_close );
  // After the peer has gone (an EOF without close_notify, a reset), the
  // connection has had a fatal error, and OpenSSL 3 fails SSL_shutdown().
  // Nobody is left to send close_notify to, so end the connection as
  // phase 2 does instead of throwing.
  if( result == SslIoResult::ERROR ) {
    ERR_clear_error();
    return SslIoResult::CONNECTION_CLOSE;
  }
  return result;
}


ssl::SslIoResult ssl::Connection::try_send_close_notify()
{
  // The first call sends close_notify and returns 0 (1 when the peer's
  // close_notify is already read). When the socket is full, it returns -1
  // with WANT_WRITE, and the next call sends what is left. A call after that would read the peer's close_notify and drop
  // the data before it, so callers stop at OK.
  // Clear stale entries before SSL_get_error() inspects the queue.
  ERR_clear_error();
  int ret = SSL_shutdown( ssl );

  if( ret >= 0 ) {
    return SslIoResult::OK;
  }

  bool clean_close = false;
  return check_io_result( ssl, ret, clean_close );
}


// ----------------------------------------------------------------------------
ssl::Reaction_connection::Reaction_connection( const Socket& s, Reactor_base* r ):
  ssl::Connection( s ),
  reactor(r)
{
  sock.set_non_blocking( true );
}


void ssl::Reaction_connection::post_accept()
{
  reg_accept();
}


void ssl::Reaction_connection::post_connect()
{
  reg_connect();
}


void ssl::Reaction_connection::ssl_accept()
{
  ssl::Connection::ssl_accept();
  state = EMPTY;
}


void ssl::Reaction_connection::ssl_connect()
{
  ssl::Connection::ssl_connect();
  state = EMPTY;
}


// P3 Optimization: Use return codes instead of exceptions for hot path
// This eliminates ~3000ns exception overhead per WANT_READ/WANT_WRITE
void ssl::Reaction_connection::handle_io_result( SslIoResult result, bool& terminate )
{
  switch( result )
  {
    case SslIoResult::OK:
      break;

    case SslIoResult::WANT_READ:
      reactor->register_handler( this, Reactor_base::INPUT );
      break;

    case SslIoResult::WANT_WRITE:
      reactor->register_handler( this, Reactor_base::OUTPUT );
      break;

    case SslIoResult::CONNECTION_CLOSE:
      // When both close_notify alerts are already done, nothing is
      // registered, so only terminate closes the connection.
      if( reg_shutdown() )
        terminate = true;
      break;

    case SslIoResult::ERROR:
      throw ssl::exception("SSL I/O error");
  }
}

void ssl::Reaction_connection::switch_state( bool& terminate )
{
  SslIoResult result = SslIoResult::OK;

  switch( state )
  {
    case ACCEPTING:
      result = try_ssl_accept_nonblock();
      if( result == SslIoResult::OK ) {
        state = EMPTY;
        accept_succeed();
      }
      break;

    case CONNECTING:
      result = try_ssl_connect_nonblock();
      if( result == SslIoResult::OK ) {
        state = EMPTY;
        connect_succeed();
      }
      break;

    case READING:
    {
      size_t bytes_read = 0;
      result = try_ssl_read( recv_buf, buf_len, bytes_read );
      if( result == SslIoResult::OK ) {
        state = EMPTY;
        recv_succeed( terminate, buf_len, bytes_read );
      }
      break;
    }

    case WRITING:
    {
      size_t bytes_written = 0;
      result = try_ssl_write( send_buf, buf_len, bytes_written );
      if( result == SslIoResult::OK ) {
        if( bytes_written < buf_len ) {
          // SSL_write may return fewer bytes than requested; advance and
          // stay in WRITING so the next writable event flushes the tail.
          // Typically dormant (this library does not currently enable
          // SSL_MODE_ENABLE_PARTIAL_WRITE) but defends against silent
          // truncation if that changes.
          send_buf += bytes_written;
          buf_len  -= bytes_written;
          result = SslIoResult::WANT_WRITE;
        } else {
          state = EMPTY;
          send_succeed( terminate );
        }
      }
      break;
    }

    case SHUTDOWN:
      result = try_ssl_shutdown_nonblock();
      // OK and CONNECTION_CLOSE are both terminal: the former means the
      // handshake-level shutdown completed; the latter means the wrapper
      // decided retrying is pointless (peer gone, phase-2 error, etc.).
      // Without setting terminate here for CONNECTION_CLOSE, reg_shutdown()
      // would take its "both flags already set" branch, free no handler,
      // and orphan the connection.
      if( result == SslIoResult::OK ||
          result == SslIoResult::CONNECTION_CLOSE ) {
        terminate = true;
      }
      break;

    case CLOSE_NOTIFY:
      result = try_send_close_notify();
      if( result == SslIoResult::OK ) {
        state = EMPTY;
        close_notify_sent( terminate );
      }
      break;

    case EMPTY:
    default:
      terminate = true;
      return;
  }

  handle_io_result( result, terminate );
}


void ssl::Reaction_connection::handle_input( bool& terminate )
{
  reactor->unregister_handler( this, Reactor_base::INPUT );
  switch_state( terminate );
}


void ssl::Reaction_connection::handle_output( bool& terminate )
{
  reactor->unregister_handler( this, Reactor_base::OUTPUT );
  switch_state( terminate );
}


void ssl::Reaction_connection::try_send()
{
  send( send_buf, buf_len );
  state = EMPTY;
}


size_t ssl::Reaction_connection::try_recv()
{
  size_t ln = recv( recv_buf, buf_len );
  state = EMPTY;

  return ln;
}


bool ssl::Reaction_connection::reg_shutdown()
{
  state = SHUTDOWN;

  if( !shutdown_sent() )
  {
    reactor->register_handler( this, Reactor_base::OUTPUT );
  }
  else if( !shutdown_recved() )
  {
    reactor->register_handler( this, Reactor_base::INPUT );
  }
  else
  {
    state = EMPTY;
    return true;
  }

  return false;
}


void ssl::Reaction_connection::reg_close_notify()
{
  state = CLOSE_NOTIFY;
  reactor->register_handler( this, Reactor_base::OUTPUT );
}


void ssl::Reaction_connection::cancel_events()
{
  reactor->unregister_handler( this );
}


void ssl::Reaction_connection::reg_accept()
{
  prepare_for_ssl_accept();
  state = ACCEPTING;
  reactor->register_handler( this, Reactor_base::INPUT );
}


void ssl::Reaction_connection::reg_connect()
{
  prepare_for_ssl_connect();
  state = CONNECTING;
  reactor->register_handler( this, Reactor_base::OUTPUT );
}


void ssl::Reaction_connection::reg_send( const char* buf, size_t len )
{
  state = WRITING;
  send_buf = buf;
  buf_len = len;
  reactor->register_handler( this, Reactor_base::OUTPUT );
}


void ssl::Reaction_connection::reg_recv( char* buf, size_t len )
{
  state = READING;
  recv_buf = buf;
  buf_len = len;
  reactor->register_handler( this, Reactor_base::INPUT );

  if( SSL_pending(ssl) )
    reactor->fake_event( this, Reactor_base::INPUT );
}
