#define BOOST_TEST_MODULE connection_guard_test

#include <boost/test/unit_test.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <new>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>

#include "libiqxmlrpc/connection.h"
#include "libiqxmlrpc/http_client.h"
#include "libiqxmlrpc/http_server.h"
#include "libiqxmlrpc/reactor.h"
#include "libiqxmlrpc/request.h"
#include "libiqxmlrpc/response.h"
#include "libiqxmlrpc/server_conn.h"
#include "test_ports.h"

using namespace iqxmlrpc;

namespace {

// Minimal concrete Server_connection for testing ConnectionGuard.
// Only implements the pure virtual methods; does not need a real socket.
class Stub_server_connection : public Server_connection {
public:
  std::atomic<int> schedule_count{0};
  std::function<void()> on_schedule{};
  std::function<void()> on_close{};
  bool throw_on_schedule = false;
  bool throw_non_std = false;

  using Server_connection::read_request;

  Stub_server_connection()
    : Server_connection(iqnet::Inet_addr("127.0.0.1", 0))
  {
  }

  void do_schedule_response() override {
    if (throw_non_std)
      throw 42;  // NOLINT: exercises catch(...) path
    if (throw_on_schedule)
      throw std::runtime_error("stub: forced schedule failure");
    if (on_schedule)
      on_schedule();
    schedule_count.fetch_add(1, std::memory_order_relaxed);
  }

  void terminate_idle() override {
    invalidate_guard();
    if (on_close)
      on_close();
  }
};

class Rejecting_log_buffer : public std::streambuf {
  std::streamsize xsputn(const char*, std::streamsize) override { return 0; }
};

class Tracking_executor : public Serial_executor {
public:
  explicit Tracking_executor(int& destructions, Method* m = nullptr,
                             Server* s = nullptr, Server_connection* c = nullptr)
    : Serial_executor(m, s, c), destructions_(destructions)
  {}

  ~Tracking_executor() override { ++destructions_; }

private:
  int& destructions_;
};

// A stub owned by a shared_ptr that its guard knows about.
std::shared_ptr<Stub_server_connection> make_shared_stub()
{
  auto conn = std::make_shared<Stub_server_connection>();
  conn->set_shared_owner(conn);
  return conn;
}

// Closes and deletes itself as soon as a response is scheduled.
class Self_deleting_connection : public Server_connection {
public:
  explicit Self_deleting_connection(bool throw_after_close)
    : Server_connection(iqnet::Inet_addr("127.0.0.1", 0)), throw_after_close_(throw_after_close)
  {}

  void terminate_idle() override {
    invalidate_guard();
    delete this;
  }

private:
  void do_schedule_response() override {
    const bool fail = throw_after_close_;
    terminate_idle();
    if (fail)
      throw std::runtime_error("stub: failure after close");
  }

  bool throw_after_close_;
};

// A transport as an application may have written it for 0.14.3: nothing
// shares its ownership, and finish() deletes it.
class Unshared_transport : public iqnet::Connection, public Server_connection {
public:
  explicit Unshared_transport(const iqnet::Socket& s)
    : iqnet::Connection(s), Server_connection(s.get_peer_addr())
  {}

  Unshared_transport(const Unshared_transport&) = delete;
  Unshared_transport& operator=(const Unshared_transport&) = delete;

  void set_reactor(iqnet::Reactor_base* r) { reactor_ = r; }

  void post_accept() override {
    sock.set_non_blocking(true);
    reactor_->register_handler(this, iqnet::Reactor_base::INPUT);
  }

  void handle_input(bool& terminate) override {
    const size_t n = recv(read_buf(), read_buf_sz());
    if (n == 0) {
      terminate = true;
      return;
    }
    if (auto packet = read_request(std::string(read_buf(), n))) {
      reactor_->unregister_handler(this, iqnet::Reactor_base::INPUT);
      server->schedule_execute(std::move(packet), this);
    }
  }

  void handle_output(bool& terminate) override {
    response_offset += send(response.data() + response_offset, response.size() - response_offset);
    terminate = response_offset == response.size();
  }

  void finish() override {
    invalidate_guard();
    server->unregister_connection(this);
    delete this;
  }

  void terminate_idle() override {
    reactor_->unregister_handler(this);
    finish();
  }

protected:
  void do_schedule_response() override {
    reactor_->register_handler(this, iqnet::Reactor_base::OUTPUT);
  }

  iqnet::Reactor_base* reactor_ = nullptr;
};

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#endif
// A shared transport that already uses enable_shared_from_this itself.
class Shared_transport : public Unshared_transport,
                         public std::enable_shared_from_this<Shared_transport> {
public:
  static std::atomic<int> owned_deliveries;

  explicit Shared_transport(const iqnet::Socket& s)
    : Unshared_transport(s), std::enable_shared_from_this<Shared_transport>()
  {}

  void finish() override {
    invalidate_guard();
    reactor_->unregister_handler(this);
    finish_connection();
  }

private:
  void do_schedule_response() override {
    // The factory's owner, and the delivery that runs now.
    if (weak_from_this().use_count() >= 2)
      ++owned_deliveries;
    Unshared_transport::do_schedule_response();
  }
};
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

std::atomic<int> Shared_transport::owned_deliveries{0};

void echo_method(Method*, const Param_list& params, Value& result)
{
  result = params.at(0);
}

// Fails when the reply is built, as a reply too large for the memory does.
class Unserializable : public Value_type {
public:
  Unserializable() : Value_type(ValueTypeTag::String) {}

  Value_type* clone() const override { return new Unserializable; }
  const std::string& type_name() const override {
    static const std::string name = "unserializable";
    return name;
  }
  void apply_visitor(Value_type_visitor&) const override { throw std::bad_alloc(); }
};

void unserializable_method(Method*, const Param_list&, Value& result)
{
  result = Value(new Unserializable);
}

// Runs a server in its own thread for the life of the object.
class Running_server {
public:
  Running_server(iqnet::Accepted_conn_factory* conn_factory, Executor_factory_base& executors)
    : server_(iqnet::Inet_addr("127.0.0.1", port), conn_factory, &executors), work_()
  {}

  ~Running_server() {
    server_.set_exit_flag();
    if (work_.valid())
      work_.wait();
  }

  Server& server() { return server_; }

  void start() {
    work_ = std::async(std::launch::async, [this] { server_.work(); });
  }

  // The server may not listen yet, so the first call may need more tries.
  Response call(const std::string& method, const Value& param) {
    for (int tries = 0;; ++tries) {
      try {
        Client<Http_client_connection> client(iqnet::Inet_addr("127.0.0.1", port));
        client.set_timeout(5);
        return client.execute(method, param);
      } catch (const iqnet::network_error&) {
        if (tries == 100)
          throw;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    }
  }

private:
  static constexpr int port = iqxmlrpc_test::CONNECTION_GUARD_TEST_PORT;
  Server server_;
  std::future<void> work_;
};

template <class Conn_factory>
void check_pooled_echo()
{
  Pool_executor_factory executors(2);
  auto* conn_factory = new Conn_factory;
  Running_server running(conn_factory, executors);
  conn_factory->post_init(&running.server(), running.server().get_reactor());
  register_method(running.server(), "echo", echo_method);
  running.start();

  for (int i = 0; i < 10; ++i) {
    const Response response = running.call("echo", i);
    BOOST_REQUIRE_MESSAGE(!response.is_fault(), response.fault_string());
    BOOST_CHECK_EQUAL(response.value().get_int(), i);
  }
}

std::unique_ptr<http::Packet> request_packet(const std::string& method)
{
  return std::make_unique<http::Packet>(
    new http::Request_header("/", "localhost", 80), dump_request(Request(method, Param_list(1, 1))));
}

http::Packet* response_packet()
{
  return new http::Packet(new http::Response_header(), std::string("OK"));
}

static_assert(!std::is_constructible_v<ConnectionGuard, Server_connection*>);
static_assert(!std::is_default_constructible_v<ConnectionGuard>);

} // anonymous namespace

BOOST_AUTO_TEST_SUITE(connection_guard_tests)

// Basic lifecycle: create guard, verify alive, invalidate, verify dead.
BOOST_AUTO_TEST_CASE(guard_basic_lifecycle)
{
  auto conn = std::make_shared<Stub_server_connection>();
  ConnectionGuardPtr guard = conn->connection_guard();
  BOOST_REQUIRE(guard != nullptr);

  // Guard is alive — try_schedule_response should succeed
  auto* pkt = new http::Packet(new http::Response_header(), std::string("OK"));
  BOOST_CHECK(guard->try_schedule_response(pkt));
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 1);

  // Invalidate the guard
  guard->invalidate();
  BOOST_CHECK(conn->connection_guard() == guard);

  // Guard is dead — try_schedule_response should return false and delete the packet
  auto* pkt2 = new http::Packet(new http::Response_header(), std::string("DROPPED"));
  BOOST_CHECK(!guard->try_schedule_response(pkt2));
  // schedule_count should still be 1 (packet was not delivered)
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 1);
}

// Verify that try_schedule_response deletes the packet when guard is invalidated.
BOOST_AUTO_TEST_CASE(guard_invalidated_drops_response)
{
  auto conn = std::make_shared<Stub_server_connection>();
  ConnectionGuardPtr guard = conn->connection_guard();

  guard->invalidate();

  // Every call should return false and delete the packet (no leak under ASan)
  for (int i = 0; i < 10; ++i) {
    auto* pkt = new http::Packet(new http::Response_header(), std::string("X"));
    BOOST_CHECK(!guard->try_schedule_response(pkt));
  }
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 0);
}

BOOST_AUTO_TEST_CASE(guard_survives_connection_destruction)
{
  ConnectionGuardPtr guard;
  {
    auto conn = std::make_shared<Stub_server_connection>();
    guard = conn->connection_guard();
  }

  // Guard outlives connection — must safely reject
  auto* pkt = new http::Packet(new http::Response_header(), std::string("LATE"));
  BOOST_CHECK(!guard->try_schedule_response(pkt));
}

BOOST_AUTO_TEST_CASE(guard_delivers_to_unshared_transport)
{
  auto conn = std::make_unique<Stub_server_connection>();
  auto guard = conn->connection_guard();
  BOOST_CHECK(guard->try_schedule_response(response_packet()));
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 1);

  // Also when the transport never calls invalidate_guard().
  conn.reset();
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));
}

// Without a shared owner, closing must wait until the delivery ends.
BOOST_AUTO_TEST_CASE(closing_unshared_transport_waits_for_delivery)
{
  auto conn = std::make_unique<Stub_server_connection>();
  auto guard = conn->connection_guard();
  std::promise<void> entered;
  auto delivery_started = entered.get_future();
  std::promise<void> resume;
  auto can_finish = resume.get_future();
  conn->on_schedule = [&] {
    entered.set_value();
    can_finish.wait();
  };

  bool delivered = false;
  std::thread worker([&] { delivered = guard->try_schedule_response(response_packet()); });
  delivery_started.wait();
  auto closed = std::async(std::launch::async, [&] {
    conn->terminate_idle();
    conn.reset();
  });
  const bool closed_early =
    closed.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready;
  resume.set_value();
  worker.join();
  closed.get();

  BOOST_CHECK(!closed_early);
  BOOST_CHECK(delivered);
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));
}

BOOST_AUTO_TEST_CASE(unshared_transport_can_delete_itself_during_delivery)
{
  for (const bool throw_after_close : {false, true}) {
    auto* conn = new Self_deleting_connection(throw_after_close);
    auto guard = conn->connection_guard();
    BOOST_CHECK(guard->try_schedule_response(response_packet()));
    BOOST_CHECK(!guard->try_schedule_response(response_packet()));
  }
}

BOOST_AUTO_TEST_CASE(pool_serves_unshared_custom_transport)
{
  check_pooled_echo<Server_conn_factory<Unshared_transport>>();
}

BOOST_AUTO_TEST_CASE(pool_owns_shared_custom_transport_with_its_own_shared_base)
{
  Shared_transport::owned_deliveries = 0;
  check_pooled_echo<Server_conn_factory<Shared_transport, true>>();
  BOOST_CHECK_EQUAL(Shared_transport::owned_deliveries.load(), 10);
}

BOOST_AUTO_TEST_CASE(delivery_keeps_transport_alive_after_owner_releases_it)
{
  auto conn = make_shared_stub();
  std::weak_ptr<Stub_server_connection> lifetime = conn;
  auto guard = conn->connection_guard();
  std::promise<void> entered;
  auto delivery_started = entered.get_future();
  std::promise<void> resume;
  auto can_finish = resume.get_future();
  conn->on_schedule = [&] {
    entered.set_value();
    can_finish.wait();
  };

  bool delivered = false;
  std::thread worker([&] { delivered = guard->try_schedule_response(response_packet()); });
  delivery_started.wait();
  conn.reset();
  const bool alive_during_delivery = !lifetime.expired();
  resume.set_value();
  worker.join();

  BOOST_CHECK(alive_during_delivery);
  BOOST_CHECK(delivered);
  BOOST_CHECK(lifetime.expired());
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));
}

BOOST_AUTO_TEST_CASE(transport_can_close_synchronously_during_delivery)
{
  auto conn = make_shared_stub();
  std::weak_ptr<Stub_server_connection> lifetime = conn;
  auto guard = conn->connection_guard();
  bool alive_after_close = false;
  conn->on_schedule = [&] {
    conn->terminate_idle();
    conn.reset();
    alive_after_close = !lifetime.expired();
  };

  BOOST_CHECK(guard->try_schedule_response(response_packet()));
  BOOST_CHECK(alive_after_close);
  BOOST_CHECK(lifetime.expired());
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));
}

// Replies sent on the reactor thread do not go through the guard: all of
// the serial executor, and the faults for a request that could not start.
BOOST_AUTO_TEST_CASE(transport_can_close_during_reply_on_reactor_thread)
{
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  register_method(server, "echo", echo_method);

  for (const char* method : {"echo", "missing"}) {
    for (const int failure : {0, 1, 2}) {
      BOOST_TEST_CONTEXT("method " << method << ", failure " << failure) {
        auto conn = make_shared_stub();
        conn->set_server(&server);
        std::weak_ptr<Stub_server_connection> lifetime = conn;
        auto* raw = conn.get();
        int replies = 0;
        bool alive_after_close = false;
        conn->on_schedule = [&] {
          ++replies;
          conn->terminate_idle();
          conn.reset();
          alive_after_close = !lifetime.expired();
          if (failure == 1)
            throw std::runtime_error("stub: failure after close");
          if (failure == 2)
            throw Fault(1, "stub: fault after close");
        };

        // The reactor would use the deleted transport after an exception.
        BOOST_CHECK_NO_THROW(server.schedule_execute(request_packet(method), raw));
        BOOST_CHECK(alive_after_close);
        BOOST_CHECK(lifetime.expired());
        BOOST_CHECK_EQUAL(replies, 1);
      }
    }
  }
}

BOOST_AUTO_TEST_CASE(unshared_transport_can_delete_itself_during_reply_on_reactor_thread)
{
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  register_method(server, "echo", echo_method);

  for (const char* method : {"echo", "missing"}) {
    for (const bool throw_after_close : {false, true}) {
      auto* conn = new Self_deleting_connection(throw_after_close);
      auto guard = conn->connection_guard();
      BOOST_CHECK_NO_THROW(server.schedule_execute(request_packet(method), conn));
      BOOST_CHECK(!guard->try_schedule_response(response_packet()));
    }
  }

  // A reply that the transport sends itself, for example a 413.
  for (const bool throw_after_close : {false, true}) {
    auto* conn = new Self_deleting_connection(throw_after_close);
    BOOST_CHECK_NO_THROW(conn->schedule_response(response_packet()));
  }
}

BOOST_AUTO_TEST_CASE(transport_can_close_during_100_continue)
{
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  const std::string headers = "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Type: text/xml\r\n"
                              "Content-Length: 10\r\nExpect: 100-continue\r\n\r\n";
  for (const bool throw_after_close : {false, true}) {
    auto conn = make_shared_stub();
    conn->set_server(&server);
    std::weak_ptr<Stub_server_connection> lifetime = conn;
    auto* raw = conn.get();
    bool alive_after_close = false;
    conn->on_schedule = [&] {
      conn->terminate_idle();
      conn.reset();
      alive_after_close = !lifetime.expired();
      if (throw_after_close)
        throw 42;  // NOLINT: exercises catch(...) path
    };

    BOOST_CHECK_NO_THROW(BOOST_CHECK(!raw->read_request(headers)));
    BOOST_CHECK(alive_after_close);
    BOOST_CHECK(lifetime.expired());
  }
}

// Stress test: concurrent invalidate + try_schedule_response from multiple threads.
BOOST_AUTO_TEST_CASE(guard_concurrent_invalidate_and_response)
{
  constexpr int NUM_TRIALS = 100;
  constexpr int THREADS_PER_TRIAL = 4;

  for (int trial = 0; trial < NUM_TRIALS; ++trial) {
    auto conn = trial % 2 ? make_shared_stub() : std::make_shared<Stub_server_connection>();
    ConnectionGuardPtr guard = conn->connection_guard();
    std::atomic<bool> start{false};
    std::atomic<int> delivered{0};
    std::atomic<int> dropped{0};

    std::vector<std::thread> threads;
    threads.reserve(THREADS_PER_TRIAL + 1);

    // Invalidator thread
    threads.emplace_back([&guard, &start]() {
      while (!start.load(std::memory_order_acquire)) {}
      guard->invalidate();
    });

    // Response threads
    for (int t = 0; t < THREADS_PER_TRIAL; ++t) {
      threads.emplace_back([&guard, &start, &delivered, &dropped]() {
        while (!start.load(std::memory_order_acquire)) {}
        auto* pkt = new http::Packet(new http::Response_header(), std::string("R"));
        if (guard->try_schedule_response(pkt)) {
          delivered.fetch_add(1, std::memory_order_relaxed);
        } else {
          dropped.fetch_add(1, std::memory_order_relaxed);
        }
      });
    }

    // Release all threads simultaneously
    start.store(true, std::memory_order_release);

    for (auto& t : threads) t.join();

    // Invariant: delivered + dropped == THREADS_PER_TRIAL
    BOOST_CHECK_EQUAL(delivered.load() + dropped.load(), THREADS_PER_TRIAL);
    // schedule_count must match delivered
    BOOST_CHECK_EQUAL(conn->schedule_count.load(), delivered.load());
  }
}

// Exception safety: if schedule_response throws std::exception, the guard
// catches it, returns false, and does not propagate to the pool thread.
BOOST_AUTO_TEST_CASE(guard_handles_schedule_exception)
{
  auto conn = std::make_shared<Stub_server_connection>();
  conn->throw_on_schedule = true;
  ConnectionGuardPtr guard = conn->connection_guard();

  auto* pkt = new http::Packet(new http::Response_header(), std::string("X"));
  // Must not throw; must return false
  BOOST_CHECK(!guard->try_schedule_response(pkt));
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 0);
}

// Same as above but for non-std::exception types (exercises catch(...) path).
BOOST_AUTO_TEST_CASE(guard_handles_unknown_exception)
{
  auto conn = std::make_shared<Stub_server_connection>();
  conn->throw_non_std = true;
  ConnectionGuardPtr guard = conn->connection_guard();

  auto* pkt = new http::Packet(new http::Response_header(), std::string("X"));
  BOOST_CHECK(!guard->try_schedule_response(pkt));
  BOOST_CHECK_EQUAL(conn->schedule_count.load(), 0);
}

BOOST_AUTO_TEST_CASE(http_finish_removes_output_registered_after_reactor_unregistration)
{
  struct RecordingReactor : iqnet::Reactor_base {
    iqnet::Event_handler* registered = nullptr;
    void register_handler(iqnet::Event_handler* h, Event_mask) override {
      if (!h->is_stopper())
        registered = h;
    }
    void unregister_handler(iqnet::Event_handler* h) override {
      if (registered == h)
        registered = nullptr;
    }
    void unregister_handler(iqnet::Event_handler* h, Event_mask) override { unregister_handler(h); }
    void fake_event(iqnet::Event_handler*, Event_mask) override {}
    bool handle_events(Timeout) override { return false; }
  };
  struct Factory : Serial_executor_factory {
    iqnet::Reactor_base* create_reactor() override { return new RecordingReactor; }
  } factory;
  struct TestServer : Http_server {
    using Http_server::Http_server;
    using Server::get_conn_factory;
  };
  const iqnet::Inet_addr addr("127.0.0.1", 0);
  TestServer server(addr, &factory);
  auto& reactor = static_cast<RecordingReactor&>(*server.get_reactor());
  iqnet::Socket listener;
  listener.bind(addr);
  listener.listen(1);
  iqnet::Socket client;
  client.connect(listener.get_addr());
  server.get_conn_factory()->create_accepted(listener.accept());
  auto* handler = reactor.registered;
  auto* conn = dynamic_cast<Server_connection*>(handler);
  BOOST_REQUIRE(conn);
  auto guard = conn->connection_guard();

  // Reproduce the worker interleaving without relying on thread timing.
  reactor.unregister_handler(handler);
  BOOST_CHECK(guard->try_schedule_response(response_packet()));
  BOOST_CHECK(reactor.registered == handler);
  handler->finish();
  BOOST_CHECK(reactor.registered == nullptr);
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));
}

BOOST_AUTO_TEST_CASE(failed_response_closes_on_reactor_without_idle_tracking)
{
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  auto conn = std::make_shared<Stub_server_connection>();
  conn->set_server(&server);
  conn->throw_on_schedule = true;
  auto guard = conn->connection_guard();
  std::thread::id closed_by;
  conn->on_close = [&] {
    closed_by = std::this_thread::get_id();
    server.set_exit_flag();
  };

  std::thread worker([&] {
    server.schedule_response(Response(0, "failed"), guard, nullptr);
    server.interrupt(); // Normally done by the pool executor destructor.
  });
  worker.join();
  BOOST_CHECK(closed_by == std::thread::id{});
  conn->throw_on_schedule = false;
  BOOST_CHECK(!guard->try_schedule_response(response_packet()));

  auto reactor = std::async(std::launch::async, [&] {
    server.work();
    return std::this_thread::get_id();
  });
  if (reactor.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
    server.set_exit_flag();
  const auto reactor_id = reactor.get();
  BOOST_CHECK(closed_by == reactor_id);
}

BOOST_AUTO_TEST_CASE(shutdown_drains_failed_responses_and_skips_closed_transports)
{
  Serial_executor_factory factory;
  auto live = make_shared_stub();
  auto unshared = std::make_shared<Stub_server_connection>();
  auto closed = make_shared_stub();
  int closes = 0;
  live->on_close = [&] { ++closes; };
  unshared->on_close = [&] { ++closes; };
  closed->on_close = [&] { ++closes; };
  {
    Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
    for (const auto& conn : {live, unshared, closed}) {
      conn->set_server(&server);
      conn->throw_non_std = true;
      BOOST_CHECK(!conn->connection_guard()->try_schedule_response(response_packet()));
    }
    closed->terminate_idle();
    BOOST_CHECK_EQUAL(closes, 1);
  }
  BOOST_CHECK_EQUAL(closes, 3);
}

// One transport that fails to close must not leave the others open, also
// when the log fails too.
BOOST_AUTO_TEST_CASE(failed_close_does_not_stop_the_other_closes)
{
  for (const bool in_destructor : {false, true}) {
    Rejecting_log_buffer buffer;
    std::ostream log(&buffer);
    log.exceptions(std::ios::badbit | std::ios::failbit);
    Serial_executor_factory factory;
    std::vector<std::shared_ptr<Stub_server_connection>> conns;
    int closes = 0;
    {
      Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
      server.log_errors(&log);
      for (int i = 0; i < 4; ++i) {
        auto conn = make_shared_stub();
        conn->set_server(&server);
        conn->throw_on_schedule = true;
        conn->on_close = [&closes, &server, i] {
          if (++closes == 4)
            server.set_exit_flag();
          if (i == 1)
            throw std::runtime_error("stub: failure in close");
          if (i == 2)
            throw 42;  // NOLINT: exercises catch(...) path
        };
        BOOST_CHECK(!conn->connection_guard()->try_schedule_response(response_packet()));
        conns.push_back(conn);
      }
      if (!in_destructor) {
        server.interrupt();
        BOOST_CHECK_NO_THROW(server.work());
        BOOST_CHECK_EQUAL(closes, 4);
      }
    }
    BOOST_CHECK_EQUAL(closes, 4);
  }
}

BOOST_AUTO_TEST_CASE(rejected_responses_share_the_server_log)
{
  std::ostringstream log;
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  server.log_errors(&log);
  auto conn = std::make_shared<Stub_server_connection>();
  auto guard = conn->connection_guard();
  guard->invalidate();

  constexpr int count = 50;
  auto send_rejected_responses = [&] {
    for (int i = 0; i < count; ++i)
      server.schedule_response(Response(0, "dropped"), guard, nullptr);
  };
  std::thread first(send_rejected_responses);
  std::thread second(send_rejected_responses);
  for (int i = 0; i < count; ++i)
    server.log_err_msg("Reactor diagnostic");
  first.join();
  second.join();

  std::istringstream entries(log.str());
  std::string line;
  int rejections = 0;
  int diagnostics = 0;
  while (std::getline(entries, line)) {
    if (line == "Response delivery failed (connection may have been closed)")
      ++rejections;
    else if (line == "Reactor diagnostic")
      ++diagnostics;
    else
      BOOST_ERROR("Unexpected log entry: " << line);
  }
  BOOST_CHECK_EQUAL(rejections, 2 * count);
  BOOST_CHECK_EQUAL(diagnostics, count);
}

BOOST_AUTO_TEST_CASE(rejection_log_failure_still_releases_executor)
{
  Rejecting_log_buffer buffer;
  std::ostream log(&buffer);
  log.exceptions(std::ios::badbit | std::ios::failbit);
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  server.log_errors(&log);
  auto conn = std::make_shared<Stub_server_connection>();
  auto guard = conn->connection_guard();
  guard->invalidate();

  int destructions = 0;
  BOOST_CHECK_NO_THROW(server.schedule_response(
    Response(0, "dropped"), guard, new Tracking_executor(destructions)));
  BOOST_CHECK(log.bad());
  BOOST_CHECK_EQUAL(destructions, 1);
}

BOOST_AUTO_TEST_CASE(response_that_cannot_be_built_leaves_executor_to_caller)
{
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  Stub_server_connection conn;
  const Response bad(new Value(new Unserializable));
  const Response fault(-1, "small");

  int destructions = 0;
  auto* executor = new Tracking_executor(destructions);
  BOOST_CHECK_THROW(server.schedule_response(bad, conn.connection_guard(), executor), std::bad_alloc);
  BOOST_REQUIRE_EQUAL(destructions, 0);
  server.schedule_response(fault, conn.connection_guard(), executor);
  BOOST_CHECK_EQUAL(destructions, 1);

  executor = new Tracking_executor(destructions);
  BOOST_CHECK_THROW(server.schedule_response(bad, &conn, executor), std::bad_alloc);
  BOOST_REQUIRE_EQUAL(destructions, 1);
  server.schedule_response(fault, &conn, executor);
  BOOST_CHECK_EQUAL(destructions, 2);
  BOOST_CHECK_EQUAL(conn.schedule_count.load(), 2);
}

// The fault that replaces a failed reply may fail too.
BOOST_AUTO_TEST_CASE(failed_request_releases_its_executor_once)
{
  struct Factory : Serial_executor_factory {
    int destructions = 0;
    Executor* create(Method* m, Server* s, Server_connection* c) override {
      return new Tracking_executor(destructions, m, s, c);
    }
  } factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  register_method(server, "echo", echo_method);
  Stub_server_connection conn;
  conn.set_server(&server);
  conn.throw_on_schedule = true;

  BOOST_CHECK_THROW(server.schedule_execute(request_packet("echo"), &conn), std::runtime_error);
  BOOST_CHECK_EQUAL(factory.destructions, 1);
}

BOOST_AUTO_TEST_CASE(failing_log_does_not_lose_the_fault_or_the_executor)
{
  struct Factory : Serial_executor_factory {
    int destructions = 0;
    Executor* create(Method* m, Server* s, Server_connection* c) override {
      return new Tracking_executor(destructions, m, s, c);
    }
  } factory;
  Rejecting_log_buffer buffer;
  std::ostream log(&buffer);
  log.exceptions(std::ios::badbit | std::ios::failbit);
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  server.log_errors(&log);
  register_method(server, "unserializable", unserializable_method);
  Stub_server_connection conn;
  conn.set_server(&server);

  BOOST_CHECK_NO_THROW(server.schedule_execute(request_packet("unserializable"), &conn));
  BOOST_CHECK_EQUAL(factory.destructions, 1);
  BOOST_CHECK_EQUAL(conn.schedule_count.load(), 1);
  BOOST_CHECK_NO_THROW(server.schedule_execute(request_packet("missing"), &conn));
  BOOST_CHECK_EQUAL(conn.schedule_count.load(), 2);
}

// The connection must leave the server's lists also when its firewall and
// the log fail.
BOOST_AUTO_TEST_CASE(failing_log_does_not_stop_unregistration)
{
  struct Failing_firewall : iqnet::Firewall_base {
    bool grant(const iqnet::Inet_addr&) override { return true; }
    void release(const iqnet::Inet_addr&) override { throw std::runtime_error("stub: firewall failure"); }
  };
  Rejecting_log_buffer buffer;
  std::ostream log(&buffer);
  log.exceptions(std::ios::badbit | std::ios::failbit);
  Serial_executor_factory factory;
  Http_server server(iqnet::Inet_addr("127.0.0.1", 0), &factory);
  server.log_errors(&log);
  server.set_firewall(new Failing_firewall);
  Stub_server_connection conn;
  BOOST_CHECK_NO_THROW(server.unregister_connection(&conn));
}

BOOST_AUTO_TEST_CASE(server_replies_with_fault_when_response_cannot_be_built)
{
  Serial_executor_factory serial;
  Pool_executor_factory pool(2);
  for (Executor_factory_base* executors : {static_cast<Executor_factory_base*>(&serial),
                                           static_cast<Executor_factory_base*>(&pool)}) {
    using Conn_factory = Server_conn_factory<Shared_transport, true>;
    auto* conn_factory = new Conn_factory;
    Running_server running(conn_factory, *executors);
    conn_factory->post_init(&running.server(), running.server().get_reactor());
    register_method(running.server(), "unserializable", unserializable_method);
    register_method(running.server(), "echo", echo_method);
    running.start();

    for (int i = 0; i < 5; ++i) {
      const Response response = running.call("unserializable", 0);
      BOOST_REQUIRE(response.is_fault());
      BOOST_CHECK_EQUAL(response.fault_string(), "Internal server error");
    }
    BOOST_CHECK_EQUAL(running.call("echo", 7).value().get_int(), 7);
  }
}

BOOST_AUTO_TEST_SUITE_END()
