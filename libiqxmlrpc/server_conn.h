//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef IQXMLRPC_SERVER_CONN_H
#define IQXMLRPC_SERVER_CONN_H

#include <chrono>
#include <mutex>
#include <optional>
#include <vector>
#include "connection.h"
#include "conn_factory.h"
#include "http.h"

namespace iqnet
{
  class Reactor_base;
}

namespace iqxmlrpc {

class Server;
class Server_connection;

// SECURITY: Guard object for safe cross-thread connection access (CWE-416).
// Outlives the connection via shared_ptr; mutex serializes deletion
// vs. response delivery to prevent use-after-free.
class LIBIQXMLRPC_API ConnectionGuard {
public:
  explicit ConnectionGuard(Server_connection* conn);

  ConnectionGuard(const ConnectionGuard&) = delete;
  ConnectionGuard& operator=(const ConnectionGuard&) = delete;

  void invalidate();
  bool try_schedule_response(http::Packet* packet);

private:
  mutable std::mutex mutex_;
  Server_connection* conn_;
};

using ConnectionGuardPtr = std::shared_ptr<ConnectionGuard>;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4251)
#endif

//! Base class for XML-RPC server connections.
class LIBIQXMLRPC_API Server_connection {
protected:
  iqnet::Inet_addr peer_addr;
  Server *server;
  http::Packet_reader preader;
  std::string response;
  size_t response_offset;  // Track send position instead of erasing
  bool keep_alive;

public:
  explicit Server_connection( const iqnet::Inet_addr& );
  virtual ~Server_connection() = 0;

  Server_connection(const Server_connection&) = delete;
  Server_connection& operator=(const Server_connection&) = delete;

  const iqnet::Inet_addr& get_peer_addr() const { return peer_addr; }

  //! Get the connection guard for safe cross-thread access.
  ConnectionGuardPtr connection_guard() const { return conn_guard_; }

  void set_server( Server* s )
  {
    server = s;
  }

  void schedule_response( http::Packet* );

  //! Called when connection starts waiting for input (idle state).
  void start_idle();

  //! Called when connection stops waiting for input (processing request).
  void stop_idle();

  //! Check if connection is in idle state (waiting for input).
  bool is_idle() const {
    std::lock_guard<std::mutex> lock(idle_mutex_);
    return is_waiting_input_;
  }

  //! Check if idle timeout has expired.
  //! Returns true only if connection is idle AND timeout has exceeded.
  bool is_idle_timeout_expired(std::chrono::milliseconds timeout) const;

  //! Atomically check if still idle and mark as non-idle.
  //! Returns true if was idle (and should be terminated), false if no longer idle.
  //! This prevents TOCTOU race between checking idle state and terminating.
  bool try_claim_for_termination();

  //! Close this connection now.
  //! Called by the server when its idle or discard timeout expires.
  virtual void terminate_idle() = 0;

protected:
  std::unique_ptr<http::Packet> read_request( const std::string& );

  char* read_buf() { return &read_buf_[0]; }
  size_t read_buf_sz() const { return read_buf_.size(); }

  virtual void do_schedule_response() = 0;

  //! After an error reply, a connection drops its input until the client
  //! closes. Adds n bytes to `dropped`, and returns true when the total
  //! is more than twice Server::get_max_request_sz(), and more than 1 MiB:
  //! the connection must then close, so that a client cannot use the
  //! server's bandwidth until the discard timeout.
  bool discard_limit_reached( size_t& dropped, size_t n ) const;

  //! Invalidate the connection guard before destroying the connection.
  void invalidate_guard();

private:
  ConnectionGuardPtr conn_guard_;
  std::vector<char> read_buf_;

  // Mutex for idle state - provides defensive synchronization.
  // Currently all access is from the reactor thread, but mutex protects
  // against future changes or API misuse.
  mutable std::mutex idle_mutex_;
  bool is_waiting_input_ = false;
  std::optional<std::chrono::steady_clock::time_point> idle_since_;
};

#ifdef _MSC_VER
#pragma warning(pop)
#pragma warning(disable: 4251)
#endif

//! Server connections factory.
template < class Transport >
class Server_conn_factory: public iqnet::Serial_conn_factory<Transport>
{
  Server* server;
  iqnet::Reactor_base* reactor;

public:
  Server_conn_factory():
    server(nullptr), reactor(nullptr) {}

  Server_conn_factory(const Server_conn_factory&) = delete;
  Server_conn_factory& operator=(const Server_conn_factory&) = delete;

  void post_init( Server* s, iqnet::Reactor_base* r )
  {
    server = s;
    reactor = r;
  }

  void post_create( Transport* c ) override
  {
    c->set_server( server );
    c->set_reactor( reactor );
  }
};

} // namespace iqxmlrpc

#endif
