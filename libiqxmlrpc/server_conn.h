//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef IQXMLRPC_SERVER_CONN_H
#define IQXMLRPC_SERVER_CONN_H

#include <chrono>
#include <memory>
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

// The guard may outlive the connection. Its mutex serializes delivery with
// invalidation, so a connection that calls invalidate_guard() before it is
// deleted waits for a running delivery. Delivery also owns a transport that
// has a shared owner.
class LIBIQXMLRPC_API ConnectionGuard {
public:
  ConnectionGuard(const ConnectionGuard&) = delete;
  ConnectionGuard& operator=(const ConnectionGuard&) = delete;

  void invalidate();
  bool try_schedule_response(http::Packet* packet) noexcept;

private:
  friend class Server;
  friend class Server_connection;
  explicit ConnectionGuard(Server_connection* conn);

  // Call with mutex_ locked. Returns null when the connection is closed.
  // The result owns the transport only if it has a shared owner. Another
  // transport stays valid while mutex_ is locked, and on the reactor
  // thread, which is the one that closes it.
  std::shared_ptr<Server_connection> lock_connection() const;

  // The same for a caller that does not hold mutex_.
  std::shared_ptr<Server_connection> open_connection();

  // A transport may close from inside its own scheduling callback.
  std::recursive_mutex mutex_{};
  Server_connection* conn_;  // null after invalidate()
  std::weak_ptr<Server_connection> owner_{};
  bool shared_ = false;
  bool failed_ = false;
  // Intrusive server queue so a scheduling failure needs no allocation.
  std::shared_ptr<ConnectionGuard> next_failed_{};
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

  //! Let pool delivery keep this connection alive while it runs.
  //! Server_conn_factory<T, true> calls it. A factory that keeps its
  //! connections in a shared_ptr itself must call it before post_accept().
  //! Without it, finish() must call invalidate_guard() before it deletes
  //! the connection.
  void set_shared_owner( const std::shared_ptr<Server_connection>& );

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
  //! Called on the reactor thread after a timeout or failed delivery.
  virtual void terminate_idle() = 0;

protected:
  std::unique_ptr<http::Packet> read_request( const std::string& );

  char* read_buf() { return &read_buf_[0]; }
  size_t read_buf_sz() const { return read_buf_.size(); }

  //! Start sending `response`. With a thread pool, this runs on a worker,
  //! maybe before Server::schedule_execute() returns on the reactor thread.
  //! So do not close the connection here on a worker: the reactor thread
  //! may still use it. Throw instead, and the server then calls
  //! terminate_idle() on the reactor thread.
  virtual void do_schedule_response() = 0;

  //! After an error reply, a connection drops its input until the client
  //! closes. Adds n bytes to `dropped`, and returns true when the total
  //! is more than twice Server::get_max_request_sz(), and more than 1 MiB:
  //! the connection must then close, so that a client cannot use the
  //! server's bandwidth until the discard timeout.
  bool discard_limit_reached( size_t& dropped, size_t n ) const;

  //! Stop pool delivery before modifying transport state during close.
  //! Waits for a concurrent delivery.
  void invalidate_guard();

  //! After removing reactor registrations, close a factory-owned connection.
  //! If delivery may still be scheduling events, invalidate the guard before
  //! removing registrations. Active delivery keeps the transport alive after
  //! the factory releases its ownership here.
  void finish_connection();

private:
  friend class ConnectionGuard;
  template <class Transport, bool SharedOwnership> friend class Server_conn_factory;

  // Calls do_schedule_response(), which may close the connection. One with
  // a shared owner is deleted only after that call. Use no member after it.
  // Throws only when the connection is still open.
  void send_response();

  ConnectionGuardPtr conn_guard_;
  std::shared_ptr<Server_connection> accepted_owner_;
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
//! With a thread pool, finish() of a transport should first call
//! invalidate_guard() and then remove its reactor registrations: a worker
//! may have added OUTPUT since the reactor removed the transport.
//! By default, finish() ends with "delete this". With SharedOwnership, it
//! must end with finish_connection() instead. The transport then stays
//! alive until a running do_schedule_response() returns.
template <class Transport, bool SharedOwnership = false>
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

  void create_accepted( const iqnet::Socket& sock ) override
  {
    if constexpr (SharedOwnership) {
      std::shared_ptr<Transport> conn(this->allocate_accepted(sock));
      conn->accepted_owner_ = conn;
      conn->set_shared_owner(conn);
      try {
        post_create(conn.get());
        conn->post_accept();
      } catch (...) {
        conn->invalidate_guard();
        conn->accepted_owner_.reset();
        throw;
      }
    } else {
      iqnet::Serial_conn_factory<Transport>::create_accepted(sock);
    }
  }
};

} // namespace iqxmlrpc

#endif
