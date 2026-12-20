//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <vector>

#include "server.h"
#include "auth_plugin.h"
#include "http_errors.h"
#include "parse_depth.h"
#include "reactor.h"
#include "reactor_interrupter.h"
#include "request.h"
#include "response.h"
#include "server_conn.h"
#include "xheaders.h"

namespace iqxmlrpc {

// CWE-209: Generic fault message sent to clients in place of internal details.
static constexpr char GENERIC_FAULT_MSG[] = "Internal server error";

class Server::Impl {
public:
  Executor_factory_base* exec_factory;

  iqnet::Inet_addr bind_addr;

  std::unique_ptr<iqnet::Reactor_base>          reactor;
  std::unique_ptr<iqnet::Reactor_interrupter>   interrupter;
  std::unique_ptr<iqnet::Accepted_conn_factory> conn_factory;
  std::unique_ptr<iqnet::Acceptor>              acceptor;
  std::shared_ptr<iqnet::Firewall_base> firewall;

  std::atomic<bool> exit_flag;
  std::ostream* log;
  size_t max_req_sz;
  http::Verification_level ver_level;

  Method_dispatcher_manager  disp_manager;
  std::unique_ptr<Interceptor> interceptors;
  const Auth_Plugin_base*    auth_plugin;
  std::atomic<bool>          require_tls_for_auth_;

  std::atomic<int64_t> idle_timeout_ms{0};
  std::atomic<int64_t> discard_timeout_ms{30000};
  std::atomic<int> max_parse_depth{DEFAULT_MAX_PARSE_DEPTH};

  // Mutex for connections set - provides defensive synchronization.
  // Currently all access is from the reactor thread, but mutex protects
  // against future changes or API misuse.
  std::set<Server_connection*> connections;
  // Connections that drop input after an error reply, with the time when
  // the server closes them. Also guarded by connections_mutex.
  std::map<Server_connection*, std::chrono::steady_clock::time_point> discard_deadlines;
  mutable std::mutex connections_mutex;
  ConnectionGuardPtr failed_responses{};

  // Mutex for acceptor - protects against race between set_firewall()
  // from main thread and work() from worker thread
  mutable std::mutex acceptor_mutex;
  mutable std::mutex log_mutex;

  Impl(
    const iqnet::Inet_addr& addr,
    iqnet::Accepted_conn_factory* cf,
    Executor_factory_base* ef):
      exec_factory(ef),
      bind_addr(addr),
      reactor(ef->create_reactor()),
      interrupter(new iqnet::Reactor_interrupter(reactor.get())),
      conn_factory(cf),
      acceptor(nullptr),
      firewall(),
      exit_flag(false),
      log(nullptr),
      max_req_sz(0),
      ver_level(http::HTTP_CHECK_WEAK),
      disp_manager(),
      interceptors(nullptr),
      auth_plugin(nullptr),
      require_tls_for_auth_(false),
      idle_timeout_ms(0),
      discard_timeout_ms(30000),
      max_parse_depth(DEFAULT_MAX_PARSE_DEPTH),
      connections(),
      discard_deadlines(),
      connections_mutex(),
      acceptor_mutex(),
      log_mutex()
  {
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;
};

// ---------------------------------------------------------------------------
Server::Server(
  const iqnet::Inet_addr& addr,
  iqnet::Accepted_conn_factory* cf,
  Executor_factory_base* ef):
    impl(new Server::Impl(addr, cf, ef))
{
}

Server::~Server()
{
  // Wait for in-flight pool executors to finish before destroying Server state.
  impl->exec_factory->drain();
  close_failed_responses();
  // Free the connections that are still open, for example one that waits
  // for its client after an error reply. After drain() no request runs,
  // so each of them is registered with the reactor. work() leaves them
  // open, so that a server that calls work() again keeps them.
  impl->reactor->finish_handlers();
  delete impl;
}

void Server::register_method(const std::string& name, Method_factory_base* f)
{
  impl->disp_manager.register_method(name, f);
}

void Server::set_exit_flag()
{
  impl->exit_flag = true;
  interrupt();
}

void Server::interrupt()
{
  impl->interrupter->make_interrupt();
}

iqnet::Reactor_base* Server::get_reactor()
{
  return impl->reactor.get();
}

void Server::push_interceptor(Interceptor* ic)
{
  // Exception-safe interceptor chaining:
  // Release old interceptor first, then try to nest it in the new one.
  // If nest() throws, restore the old interceptor to prevent memory leak.
  Interceptor* old = impl->interceptors.release();
  try {
    ic->nest(old);
    impl->interceptors.reset(ic);
  } catch (...) {
    impl->interceptors.reset(old);  // Restore on failure
    throw;
  }
}

void Server::push_dispatcher(Method_dispatcher_base* disp)
{
  impl->disp_manager.push_back(disp);
}

void Server::enable_introspection()
{
  impl->disp_manager.enable_introspection();
}

void Server::log_errors( std::ostream* log_ )
{
  std::lock_guard<std::mutex> lock(impl->log_mutex);
  impl->log = log_;
}

void Server::set_max_request_sz( size_t sz )
{
  impl->max_req_sz = sz;
}

size_t Server::get_max_request_sz() const
{
  return impl->max_req_sz;
}

void Server::set_max_parse_depth( int depth )
{
  check_max_parse_depth(depth);
  impl->max_parse_depth = depth;
}

int Server::get_max_parse_depth() const
{
  return impl->max_parse_depth;
}

void Server::set_verification_level( http::Verification_level lev )
{
  impl->ver_level = lev;
}

http::Verification_level Server::get_verification_level() const
{
  return impl->ver_level;
}

bool Server::is_tls() const noexcept
{
  return false;
}

void Server::require_tls_for_auth()
{
  if (impl->auth_plugin && !is_tls()) {
    throw std::logic_error(
      "require_tls_for_auth() called after set_auth_plugin() on a non-TLS server. "
      "Call require_tls_for_auth() before set_auth_plugin().");
  }
  impl->require_tls_for_auth_ = true;
}

void Server::set_auth_plugin( const Auth_Plugin_base& ap )
{
  if (impl->require_tls_for_auth_ && !is_tls()) {
    throw std::logic_error(
      "set_auth_plugin() called on non-TLS server with require_tls_for_auth() enabled. "
      "Use Https_server or remove require_tls_for_auth() call.");
  }
  impl->auth_plugin = &ap;
}

void Server::set_idle_timeout(std::chrono::milliseconds timeout)
{
  // Note: Only connections opened AFTER this call will be tracked for idle timeout.
  // Existing connections are not retroactively added to the tracking set.
  // Call this method before starting the server for consistent behavior.
  // Use release ordering to synchronize with acquire loads in register_connection()
  // and check_idle_timeouts().
  impl->idle_timeout_ms.store(timeout.count(), std::memory_order_release);
}

std::chrono::milliseconds Server::get_idle_timeout() const
{
  return std::chrono::milliseconds(impl->idle_timeout_ms.load());
}

void Server::set_discard_timeout(std::chrono::milliseconds timeout)
{
  if (timeout.count() <= 0)
    throw std::invalid_argument("Server::set_discard_timeout(): timeout must be positive");
  impl->discard_timeout_ms.store(timeout.count());
}

std::chrono::milliseconds Server::get_discard_timeout() const
{
  return std::chrono::milliseconds(impl->discard_timeout_ms.load());
}

void Server::start_discard_timer(Server_connection* conn)
{
  using Clock = std::chrono::steady_clock;
  const auto now = Clock::now();
  const auto timeout = get_discard_timeout();
  // A timeout too large for the clock would overflow into the past, and
  // the connection would close at once. Such a timeout means "never".
  const auto room = std::chrono::duration_cast<std::chrono::milliseconds>(
      Clock::time_point::max() - now);
  const auto deadline = timeout < room ? now + timeout : Clock::time_point::max();
  std::lock_guard<std::mutex> lock(impl->connections_mutex);
  impl->discard_deadlines[conn] = deadline;
}

void Server::register_connection(Server_connection* conn)
{
  // PERFORMANCE: Only track connections when idle timeout is enabled.
  // Connection tracking requires mutex lock on every connection open/close,
  // which creates significant contention under high load. Skip when not needed.
  // Use acquire to synchronize with set_idle_timeout() store, ensuring
  // connections opened after set_idle_timeout() see the updated value.
  if (impl->idle_timeout_ms.load(std::memory_order_acquire) <= 0)
    return;

  std::lock_guard<std::mutex> lock(impl->connections_mutex);
  impl->connections.insert(conn);
}

namespace {

// For code that must go on when the log stream throws.
void log_without_throwing(Server& server, const char* text, const char* detail = "") noexcept
{
  try {
    server.log_err_msg(std::string(text) + detail);
  } catch (...) {
    (void)std::fprintf(stderr, "iqxmlrpc: WARNING: %s%s (the server log failed too)\n", text, detail);
  }
}

} // anonymous namespace

void Server::unregister_connection(Server_connection* conn)
{
  // SECURITY: Notify firewall that connection is closing for accurate tracking.
  // coverity[MISSING_LOCK : FALSE_POSITIVE] - std::atomic_load provides lock-free synchronization
  auto fw = std::atomic_load(&impl->firewall);
  if (fw) {
    try {
      fw->release(conn->get_peer_addr());
    } catch (const std::exception& e) {
      log_without_throwing(*this, "Firewall release failed: ", e.what());
    } catch (...) {
      log_without_throwing(*this, "Firewall release failed: unknown exception");
    }
  }

  // SAFETY: Always remove from connections set to prevent dangling pointers.
  // Even if idle_timeout is currently disabled, this connection might have been
  // registered when it was enabled. Skipping removal would leave a dangling
  // pointer that causes UAF if timeout is later re-enabled.
  // Note: erase() is safe even if conn is not in the set (no-op).
  std::lock_guard<std::mutex> lock(impl->connections_mutex);
  impl->connections.erase(conn);
  impl->discard_deadlines.erase(conn);
}

void Server::log_err_msg( const std::string& msg )
{
  std::lock_guard<std::mutex> lock(impl->log_mutex);
  if( impl->log )
    *impl->log << msg << '\n';
}

namespace {

std::optional<std::string>
authenticate(const http::Packet& pkt, const Auth_Plugin_base* ap)
{
  using namespace http;

  if (!ap)
    return std::nullopt;

  // Use type tag instead of dynamic_cast for performance (M3 optimization)
  const Header* hdr_base = pkt.header();
  if (hdr_base->header_type() != HeaderType::REQUEST)
    throw http::Malformed_packet("Expected request header");
  const auto& hdr = static_cast<const Request_header&>(*hdr_base);

  if (!hdr.has_authinfo())
  {
    if (!ap->authenticate_anonymous())
      throw Unauthorized();

    return std::nullopt;
  }

  std::string username, password;
  hdr.get_authinfo(username, password);

  if (!ap->authenticate(username, password))
    throw Unauthorized();

  return username;
}

// The reply for an Error_response, which may come from another server
// when a method lets it go. The reply is a final error, so a code outside
// 400-599 is sent as 500: a 1xx would be read as an interim reply, and the
// client would wait for another one; a 2xx or 3xx would say that the call
// worked or moved (and a 204 or 304 must not have a body).
http::Packet* make_error_reply(const http::Error_response& e)
{
  const http::Response_header* h = e.response_header();
  if (!h || h->code() < 400 || h->code() > 599)
    return new http::Packet(http::Error_response("Internal Server Error", 500));  // NOLINT(cppcoreguidelines-slicing)

  // Packet payload is sufficient here; slicing is intentional.
  return new http::Packet(e);  // NOLINT(cppcoreguidelines-slicing)
}

} // anonymous namespace

void Server::schedule_execute( std::unique_ptr<http::Packet> packet, Server_connection* conn )
{
  Executor* executor = nullptr;
  const ConnectionGuardPtr guard = conn->connection_guard();
  // A connection that closed while it sent a reply gets no second one.
  auto send_fault = [&]( int code, const std::string& text ) {
    if (guard->open_connection())
      schedule_response( Response(code, text), conn, nullptr );
  };

  try {
    std::optional<std::string> authname = authenticate(*packet, impl->auth_plugin);
    std::unique_ptr<Request> req(
      parse_request(packet->content(), impl->max_parse_depth) );

    Method::Data mdata = {
      req->get_name(),
      conn->get_peer_addr(),
      Server_feedback(this)
    };

    Method* meth = impl->disp_manager.create_method( mdata );

    if (authname)
      meth->authname(*authname);

    packet->header()->get_xheaders(meth->xheaders());

    executor = impl->exec_factory->create( meth, this, conn );
    executor->set_interceptors(impl->interceptors.get());
    // PERFORMANCE: Move params to avoid cloning all Values
    executor->execute( req->take_params() );
  }
  catch( const iqxmlrpc::http::Error_response& e )
  {
    std::unique_ptr<Executor> executor_to_delete(executor);
    log_without_throwing( *this, e.what() );
    if (guard->open_connection())
      conn->schedule_response( make_error_reply(e) );
  }
  catch( const iqxmlrpc::Exception& e )
  {
    // Library exceptions carry XML-RPC interop fault codes; safe to return.
    std::unique_ptr<Executor> executor_to_delete(executor);
    log_without_throwing( *this, "Server: ", e.what() );
    send_fault( e.code(), e.what() );
  }
  catch( const std::exception& e )
  {
    // CWE-209: generic message to client, detail logged server-side.
    std::unique_ptr<Executor> executor_to_delete(executor);
    log_without_throwing( *this, "Server: ", e.what() );
    send_fault( -32500, GENERIC_FAULT_MSG );
  }
  catch( ... )
  {
    std::unique_ptr<Executor> executor_to_delete(executor);
    log_without_throwing( *this, "Server: Unknown exception" );
    send_fault( -32500, GENERIC_FAULT_MSG );
  }
}

// cppcheck-suppress functionStatic
void Server::schedule_response(
  const Response& resp, Server_connection* conn, Executor* exec )
{
  std::string resp_str = dump_response(resp);
  auto *packet = new http::Packet(new http::Response_header(), std::move(resp_str));
  conn->schedule_response( packet );
  std::unique_ptr<Executor> executor_to_delete(exec);
}

void Server::schedule_response(
  const Response& resp, const ConnectionGuardPtr& guard, Executor* exec )
{
  std::string resp_str = dump_response(resp);
  auto *packet = new http::Packet(new http::Response_header(), std::move(resp_str));
  // Nothing below throws.
  std::unique_ptr<Executor> executor_to_delete(exec);
  if (!guard->try_schedule_response(packet))
    log_without_throwing(*this, "Response delivery failed (connection may have been closed)");
}

// The pool executor interrupts the reactor after handing off its response.
void Server::queue_failed_response(const ConnectionGuardPtr& guard)
{
  std::lock_guard<std::mutex> lock(impl->connections_mutex);
  guard->next_failed_ = std::move(impl->failed_responses);
  impl->failed_responses = guard;
}

void Server::close_failed_responses()
{
  ConnectionGuardPtr pending;
  {
    std::lock_guard<std::mutex> lock(impl->connections_mutex);
    pending = std::move(impl->failed_responses);
  }
  // Never take a guard lock under connections_mutex. A reactor event
  // may already have closed the connection since the worker queued it.
  while (pending) {
    auto guard = std::move(pending);
    pending = std::move(guard->next_failed_);
    const std::shared_ptr<Server_connection> conn = guard->open_connection();
    if (!conn)
      continue;
    // The other connections in the list have no other way to close.
    try {
      conn->terminate_idle();
    } catch (const std::exception& e) {
      log_without_throwing(*this, "Closing a connection failed: ", e.what());
    } catch (...) {
      log_without_throwing(*this, "Closing a connection failed: unknown exception");
    }
  }
}

void Server::set_firewall( iqnet::Firewall_base* _firewall )
{
  auto fw = std::shared_ptr<iqnet::Firewall_base>(_firewall);
  // Lock ensures store + acceptor propagation are atomic.
  // atomic_store still needed because readers use lock-free atomic_load.
  std::lock_guard<std::mutex> lock(impl->acceptor_mutex);
  std::atomic_store(&impl->firewall, fw);
  if (impl->acceptor)
    impl->acceptor->set_firewall(std::move(fw));
}

void Server::check_idle_timeouts()
{
  // Use acquire to synchronize with release store in set_idle_timeout()
  const auto timeout_ms = impl->idle_timeout_ms.load(std::memory_order_acquire);
  if (timeout_ms <= 0)
    return;

  // Collect expired connections first to avoid modifying set during iteration
  std::vector<Server_connection*> expired;
  auto timeout = std::chrono::milliseconds(timeout_ms);
  {
    std::lock_guard<std::mutex> lock(impl->connections_mutex);
    std::copy_if(impl->connections.begin(), impl->connections.end(),
                 std::back_inserter(expired),
                 // cppcheck-suppress constParameterPointer
                 [timeout](Server_connection* conn) {
                   return conn->is_idle_timeout_expired(timeout);
                 });
  }

  // Terminate expired connections (outside lock).
  // Use try_claim_for_termination() to prevent TOCTOU race: a connection
  // that was idle during the scan above may have received data since then.
  for (auto* conn : expired)
  {
    if (conn->try_claim_for_termination()) {
      log_err_msg("Connection idle timeout expired for " +
                  conn->get_peer_addr().get_host_name());
      conn->terminate_idle();
    }
  }
}

// A connection that drops input after an error reply may get no more
// input, so only this check closes it when its time is over.
void Server::check_discard_timeouts()
{
  const auto now = std::chrono::steady_clock::now();
  std::vector<Server_connection*> expired;
  {
    std::lock_guard<std::mutex> lock(impl->connections_mutex);
    for (const auto& [conn, deadline] : impl->discard_deadlines)
      if (deadline <= now)
        expired.push_back(conn);
  }

  // No executor runs for such a connection: its request failed before
  // dispatch. So it can be closed at once.
  for (auto* conn : expired)
  {
    log_err_msg("Connection discard timeout expired for " +
                conn->get_peer_addr().get_host_name());
    conn->terminate_idle();
  }
}

// While a timeout must be checked, wait for events at most 1 s, so that
// the check runs also when no events come.
int Server::poll_timeout_ms() const
{
  if (impl->idle_timeout_ms.load() > 0)
    return 1000;
  std::lock_guard<std::mutex> lock(impl->connections_mutex);
  return impl->discard_deadlines.empty() ? -1 : 1000;
}

void Server::work()
{
  // Lock to prevent race with set_firewall() accessing acceptor
  {
    std::lock_guard<std::mutex> lock(impl->acceptor_mutex);
    if( !impl->acceptor )
    {
      impl->acceptor = std::make_unique<iqnet::Acceptor>( impl->bind_addr, get_conn_factory(), get_reactor());
      impl->acceptor->set_firewall( std::atomic_load(&impl->firewall) );
      impl->acceptor->set_error_log( [this]( const std::string& text ) {
        log_err_msg( "Acceptor: " + text );
      } );
    }
  }

  // Runs also when an exception leaves the loop, for example a listener
  // error: a later work() must then listen on a new socket, not on the
  // broken one.
  auto stop_listening = [this] {
    // Lock to prevent race with set_firewall() accessing acceptor
    {
      std::lock_guard<std::mutex> lock(impl->acceptor_mutex);
      impl->acceptor.reset();
    }
    impl->exit_flag = false;
  };

  // handle_events() returns false when it timed out, or when the reactor
  // has no handlers. The second never happens here, because the
  // interrupter stays registered. So the loop ignores the result and runs
  // until set_exit_flag(); before, the first timeout ended work().
  try {
    while (!impl->exit_flag)
    {
      (void)get_reactor()->handle_events(poll_timeout_ms());
      close_failed_responses();
      check_idle_timeouts();
      check_discard_timeouts();
    }
  }
  catch( ... )
  {
    stop_listening();
    throw;
  }

  stop_listening();
}

iqnet::Accepted_conn_factory* Server::get_conn_factory()
{
  return impl->conn_factory.get();
}

} // namespace iqxmlrpc

// vim:ts=2:sw=2:et
