//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include <algorithm>
#include <cstdio>
#include <limits>
#include <memory>

#include "server_conn.h"
#include "auth_plugin.h"
#include "http_errors.h"
#include "safe_math.h"
#include "server.h"

using namespace iqxmlrpc;

// ---------------------------------------------------------------------------
// ConnectionGuard
// ---------------------------------------------------------------------------

ConnectionGuard::ConnectionGuard(Server_connection* conn):
  conn_(conn)
{
}

void ConnectionGuard::invalidate()
{
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  conn_ = nullptr;
}

std::shared_ptr<Server_connection> ConnectionGuard::lock_connection() const
{
  if (!conn_)
    return nullptr;
  if (shared_)
    return owner_.lock();
  // Points to the connection but owns nothing.
  return std::shared_ptr<Server_connection>(std::shared_ptr<void>(), conn_);
}

std::shared_ptr<Server_connection> ConnectionGuard::open_connection()
{
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  return lock_connection();
}

bool ConnectionGuard::try_schedule_response(http::Packet* packet) noexcept
{
  std::unique_ptr<http::Packet> pending(packet);
  // Release ownership after unlocking, since this may destroy the transport.
  std::shared_ptr<Server_connection> conn;
  try {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    conn = lock_connection();
    if (!conn || failed_)
      return false;

    try {
      conn->schedule_response(pending.release());
      return true;
    } catch (...) {
      // Still open, see send_response(). Prevent retries and let the
      // reactor close it.
      if (conn->server) {
        failed_ = true;
        conn->server->queue_failed_response(conn->conn_guard_);
      }
      throw;
    }
  } catch (const std::exception& e) {
    (void)std::fprintf(stderr,
      "iqxmlrpc: WARNING: ConnectionGuard::try_schedule_response() failed: %s\n",
      e.what());
    return false;
  } catch (...) {
    (void)std::fprintf(stderr,
      "iqxmlrpc: WARNING: ConnectionGuard::try_schedule_response() failed "
      "(unknown exception)\n");
    return false;
  }
}

// ---------------------------------------------------------------------------
// Server_connection
// ---------------------------------------------------------------------------

Server_connection::Server_connection( const iqnet::Inet_addr& a ):
  peer_addr(a),
  server(nullptr),
  preader(),
  response(),
  response_offset(0),
  keep_alive(false),
  conn_guard_(new ConnectionGuard(this)),
  accepted_owner_(),
  read_buf_(65536, '\0'),
  idle_mutex_(),
  is_waiting_input_(false),
  idle_since_(std::nullopt)
{
}


Server_connection::~Server_connection()
{
  // Defense-in-depth: ensure guard is invalidated even if subclass
  // forgot to call invalidate_guard() in finish().
  invalidate_guard();
}


void Server_connection::set_shared_owner( const std::shared_ptr<Server_connection>& owner )
{
  std::lock_guard<std::recursive_mutex> lock(conn_guard_->mutex_);
  conn_guard_->owner_ = owner;
  conn_guard_->shared_ = true;
}


void Server_connection::invalidate_guard()
{
  conn_guard_->invalidate();
}


void Server_connection::finish_connection()
{
  invalidate_guard();
  server->unregister_connection(this);
  auto owner = std::move(accepted_owner_);
}


std::unique_ptr<http::Packet> Server_connection::read_request( const std::string& s )
{
  try
  {
    preader.set_verification_level( server->get_verification_level() );
    preader.set_max_size( server->get_max_request_sz() );
    auto r = preader.read_request(s);

    if( r ) {
      keep_alive = r->header()->conn_keep_alive();
    } else if( preader.expect_continue() ) {
      response = "HTTP/1.1 100\r\n\r\n";
      keep_alive = true;
      preader.set_continue_sent();
      send_response();
    }

    return r;
  }
  catch( const http::Malformed_packet& )
  {
    throw http::Bad_request();
  }
}


void Server_connection::schedule_response( http::Packet* pkt )
{
  std::unique_ptr<http::Packet> p(pkt);
  p->set_keep_alive( keep_alive );
  response = p->dump();
  response_offset = 0;  // Reset offset for new response
  send_response();
}


void Server_connection::send_response()
{
  const ConnectionGuardPtr guard = conn_guard_;
  const auto owner = guard->open_connection();
  try {
    do_schedule_response();
  } catch (...) {
    if (guard->open_connection())
      throw;
    // The reactor would use the deleted connection after an exception.
    (void)std::fputs("iqxmlrpc: WARNING: a connection failed after it closed itself\n", stderr);
  }
}


void Server_connection::start_idle()
{
  std::lock_guard<std::mutex> lock(idle_mutex_);
  is_waiting_input_ = true;
  idle_since_ = std::chrono::steady_clock::now();
}


bool Server_connection::discard_limit_reached( size_t& dropped, size_t n ) const
{
  // After a 413 the server drops the whole body, which is over the size
  // limit. Twice the limit, and at least 1 MiB, lets a client whose body
  // is up to that large still get the reply, and not a reset.
  constexpr size_t no_end = std::numeric_limits<size_t>::max();
  constexpr size_t floor = size_t{1024} * 1024;
  const size_t max_sz = server->get_max_request_sz();
  const size_t twice = safe_math::would_overflow_mul( max_sz, 2 ) ? no_end : 2 * max_sz;
  const size_t limit = std::max( twice, floor );
  dropped = safe_math::would_overflow_add( dropped, n ) ? no_end : dropped + n;
  if( dropped <= limit )
    return false;

  server->log_err_msg( "Connection discard limit reached for " +
                       peer_addr.get_host_name() );
  return true;
}


void Server_connection::stop_idle()
{
  std::lock_guard<std::mutex> lock(idle_mutex_);
  is_waiting_input_ = false;
  idle_since_ = std::nullopt;
}


bool Server_connection::is_idle_timeout_expired(std::chrono::milliseconds timeout) const
{
  std::lock_guard<std::mutex> lock(idle_mutex_);
  if (!is_waiting_input_ || !idle_since_) {
    return false;
  }

  auto elapsed = std::chrono::steady_clock::now() - *idle_since_;
  return elapsed > timeout;
}


bool Server_connection::try_claim_for_termination()
{
  std::lock_guard<std::mutex> lock(idle_mutex_);
  if (!is_waiting_input_) {
    // Connection is no longer idle (received data since check)
    return false;
  }
  // Atomically mark as non-idle and claim for termination
  is_waiting_input_ = false;
  idle_since_ = std::nullopt;
  return true;
}

// vim:ts=2:sw=2:et
