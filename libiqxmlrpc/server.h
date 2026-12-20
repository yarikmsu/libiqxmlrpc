//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef IQXMLRPC_SERVER_H
#define IQXMLRPC_SERVER_H

#include <chrono>

#include "acceptor.h"
#include "builtins.h"
#include "connection.h"
#include "conn_factory.h"
#include "dispatcher_manager.h"
#include "executor.h"
#include "firewall.h"
#include "http.h"
#include "parse_depth.h"
#include "util.h"

namespace iqnet
{
  class Reactor_base;
  class Reactor_interrupter;
}

namespace iqxmlrpc {

class Auth_Plugin_base;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4251)
#pragma warning(disable: 4275)
#endif

//! XML-RPC server.
class LIBIQXMLRPC_API Server {
public:
  Server(const Server&) = delete;
  Server& operator=(const Server&) = delete;

  Server(
    const iqnet::Inet_addr& addr,
    iqnet::Accepted_conn_factory* conn_factory,
    Executor_factory_base* executor_factory );

  virtual ~Server();

  //! Register method using abstract factory.
  void register_method(const std::string& name, Method_factory_base*);

  //! Push one more alternative Method Dispatcher
  //! Method Dispatchers will be used in order they added
  //! until requested method would't be found.
  //! Grabs ownership.
  void push_dispatcher(Method_dispatcher_base*);

  //! Push user defined interceptor into stack of interceptors.
  //! Grabs the ownership.
  void push_interceptor(Interceptor*);

  //! Allow clients to request introspection information
  //! via special built-in methods.
  void enable_introspection();

  //! Set stream to log errors. Transfer NULL to turn loggin off.
  //! The stream must stay valid until the Server is destroyed, or until
  //! log_errors() is called with another stream: the destructor may write
  //! to it when it closes connections that are still open.
  void log_errors( std::ostream* );

  //! Set maximum size of incoming client's request in bytes.
  //! After an error reply, the server also drops at most about twice this
  //! size (at least 1 MiB) before it closes; see set_discard_timeout().
  void set_max_request_sz( size_t );
  size_t get_max_request_sz() const;

  //! Set the maximum XML nesting depth of a request; the root element
  //! <methodCall> is at depth 0, and each array or struct level adds 3.
  //! Default DEFAULT_MAX_PARSE_DEPTH (32). A deeper request gets
  //! fault -32700. Throws std::invalid_argument unless
  //! MIN_PARSE_DEPTH_LIMIT (6) <= depth <= MAX_PARSE_DEPTH_LIMIT (256);
  //! see parse_depth.h.
  //! Can be called while the server runs.
  void set_max_parse_depth( int depth );
  int get_max_parse_depth() const;

  //! Set optional firewall object.
  //! Takes ownership of the pointer. Must be heap-allocated via new.
  //! Pass nullptr to remove the firewall.
  void set_firewall( iqnet::Firewall_base* );

  void set_verification_level(http::Verification_level);
  http::Verification_level get_verification_level() const;

  //! Returns true if this server uses TLS (HTTPS).
  //! Override in subclasses that provide TLS transport.
  //! Used as a trust boundary by require_tls_for_auth(); overrides
  //! must return a value consistent with the actual transport.
  virtual bool is_tls() const noexcept;

  //! Opt-in: require TLS for authentication.
  //! After calling this, set_auth_plugin() will throw std::logic_error
  //! if the server is not TLS-capable.
  //! Can be called before or after set_auth_plugin(). If called after
  //! set_auth_plugin() on a non-TLS server, throws immediately.
  //! Safe to call multiple times (idempotent).
  void require_tls_for_auth();

  void set_auth_plugin(const Auth_Plugin_base&);

  //! Set idle timeout for keep-alive connections.
  //! Connections waiting for input longer than this will be closed.
  //! A value of 0 disables idle timeout (default).
  void set_idle_timeout(std::chrono::milliseconds timeout);
  std::chrono::milliseconds get_idle_timeout() const;

  //! Set how long the server waits for the client after an error reply.
  //! After an error reply (such as 400 or 413), the server reads and drops
  //! the rest of the request until the client closes the connection, so
  //! that the client gets the reply and not a reset. When this time passes
  //! first, the server closes the connection. Default: 30 s.
  //! The server checks this time about once per second, so a connection
  //! may close up to 1 s late. A value too large for the clock, such as
  //! std::chrono::milliseconds::max(), waits until the client closes.
  //! The server also closes the connection when it has dropped more than
  //! about twice get_max_request_sz() bytes, and more than 1 MiB.
  //! Throws std::invalid_argument when the timeout is not positive.
  void set_discard_timeout(std::chrono::milliseconds timeout);
  std::chrono::milliseconds get_discard_timeout() const;

  //! Register a connection for idle timeout tracking.
  void register_connection(Server_connection* conn);

  //! Unregister a connection from idle timeout tracking.
  void unregister_connection(Server_connection* conn);

  //! Close the connection when the discard timeout passes, unless it
  //! closes first. Called by a connection after its error reply.
  void start_discard_timer(Server_connection* conn);
  /*! \} */

  //! \name Run/stop server
  /*! \{ */
  //! Process accepting connections and methods dispatching.
  /*! Returns after set_exit_flag(). Errors that do not go away, such as an
      error of the listening socket, leave work() as exceptions. Either
      way it closes the listening socket, so work() may be called again,
      and then listens on a new one. */
  void work();

  //! Ask server to exit from work() event handle loop.
  void set_exit_flag();

  //! Interrupt poll cycle.
  void interrupt();
  /*! \} */

  iqnet::Reactor_base* get_reactor();

  void schedule_execute( std::unique_ptr<http::Packet>, Server_connection* );

  //! Send the response and delete the executor, which may be null.
  //! When this throws (for example, no memory to build the reply), the
  //! executor is not deleted, so the caller can still send a fault with it.
  void schedule_response( const Response&, Server_connection*, Executor* );
  void schedule_response( const Response&, const ConnectionGuardPtr&, Executor* );

  void log_err_msg( const std::string& );

protected:
  iqnet::Accepted_conn_factory* get_conn_factory();

private:
  friend class ConnectionGuard;
  void queue_failed_response(const ConnectionGuardPtr&);
  void close_failed_responses();
  int poll_timeout_ms() const;
  void check_idle_timeouts();
  void check_discard_timeouts();

  class Impl;
  Impl *impl;
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

//! Register class Method_class as handler for call "name" with specific server.
template <class Method_class>
inline void register_method(Server& server, const std::string& name)
{
  server.register_method(name, new Method_factory<Method_class>);
}

//! Register function "fn" as handler for call "name" with specific server.
inline void LIBIQXMLRPC_API
register_method(Server& server, const std::string& name, Method_function fn)
{
  server.register_method(name, new Method_factory<Method_function_adapter>(fn));
}

} // namespace iqxmlrpc

#endif
// vim:ts=2:sw=2:et
