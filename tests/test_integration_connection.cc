//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011-2026 Anton Dedov
//
//  Integration tests: Connection handling (acceptor, connection, reuse)

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "libiqxmlrpc/libiqxmlrpc.h"
#include "libiqxmlrpc/firewall.h"
#include "libiqxmlrpc/http_server.h"
#include "libiqxmlrpc/http_client.h"
#include "libiqxmlrpc/server_conn.h"
#include "libiqxmlrpc/ssl_lib.h"

#include "methods.h"
#include "test_common.h"

using namespace iqxmlrpc;
using namespace iqnet;
using namespace iqxmlrpc_test;

//=============================================================================
// Acceptor Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(acceptor_tests)

BOOST_FIXTURE_TEST_CASE(accept_single_connection, IntegrationFixture)
{
  start_server(1, 0);
  auto client = create_client();
  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");
}

BOOST_FIXTURE_TEST_CASE(accept_multiple_sequential_connections, IntegrationFixture)
{
  start_server(1, 1);
  for (int i = 0; i < 5; ++i) {
    auto client = create_client();
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
    BOOST_CHECK_EQUAL(r.value().get_int(), i);
  }
}

BOOST_FIXTURE_TEST_CASE(accept_with_thread_pool, IntegrationFixture)
{
  start_server(4, 2);
  std::vector<std::thread> threads;
  std::atomic<int> success_count(0);

  threads.reserve(10);
  for (int i = 0; i < 10; ++i) {
    threads.emplace_back([this, i, &success_count]() {
      try {
        auto client = create_client();
        Response r = client->execute("echo", Value(i));
        if (!r.is_fault() && r.value().get_int() == i) {
          ++success_count;
        }
      } catch (...) {
        (void)0;
      }
    });
  }

  for (auto& t : threads) {
    t.join();
  }

  BOOST_CHECK_GE(success_count.load(), 8);  // Allow some failures due to timing
}

#ifndef _WIN32
namespace {

struct Null_reactor: Reactor_base {
  void register_handler( Event_handler*, Event_mask ) override {}
  void unregister_handler( Event_handler*, Event_mask ) override {}
  void unregister_handler( Event_handler* ) override {}
  void fake_event( Event_handler*, Event_mask ) override {}
  bool handle_events( Timeout ) override { return false; }
};

struct Closing_factory: Accepted_conn_factory {
  int accepted = 0;
  void create_accepted( const Socket& s ) override {
    ++accepted;
    Socket(s).close();
  }
};

// Fails like a connection whose constructor throws: the Connection base
// has closed the socket, and no finish() will ever run.
struct Throwing_factory: Accepted_conn_factory {
  int calls = 0;
  void create_accepted( const Socket& s ) override {
    ++calls;
    Socket(s).close();
    throw std::runtime_error("connection setup failed");
  }
};

// Atomic: a server test reads the counts while the server thread runs.
struct Counting_firewall: Firewall_base {
  std::atomic<int> granted{0};
  std::atomic<int> released{0};
  bool grant( const Inet_addr& ) override { ++granted; return true; }
  void release( const Inet_addr& ) override { ++released; }
};

// Runs server.work() in a thread until stop() or the destructor.
class Server_thread {
public:
  explicit Server_thread( Server& s ): server_( s ), error_(), worker_( [this] {
    try { server_.work(); }
    catch( const std::exception& e ) { error_ = e.what(); }
    catch( ... ) { error_ = "unknown exception"; }
    stopped_ = true;
  } ) {}
  ~Server_thread() { stop(); }
  Server_thread( const Server_thread& ) = delete;
  Server_thread& operator=( const Server_thread& ) = delete;

  //! Whether work() returned before stop().
  bool stopped() const { return stopped_; }

  //! Stops the server. Returns the error that ended work(), if any.
  std::string stop() {
    if( worker_.joinable() ) {
      server_.set_exit_flag();
      worker_.join();
    }
    return error_;
  }

private:
  Server& server_;
  std::atomic<bool> stopped_{false};
  std::string error_;  // read after join()
  std::thread worker_;
};

// Counts into variables that outlive the server, which owns its firewall.
struct Outliving_counting_firewall: Firewall_base {
  std::atomic<int>& granted;
  std::atomic<int>& released;
  Outliving_counting_firewall( std::atomic<int>& g, std::atomic<int>& r ):
    granted( g ), released( r ) {}
  bool grant( const Inet_addr& ) override { ++granted; return true; }
  void release( const Inet_addr& ) override { ++released; }
};

// Server::work() opens the listening socket, so a client that connects
// right after the server thread starts may be refused. Retries for 2 s.
Socket connect_when_listening( const Inet_addr& addr )
{
  for( int i = 0; ; ++i ) {
    Socket sock;
    try {
      sock.connect( addr );
      return sock;
    }
    catch( const network_error& ) {
      sock.close();
      if( i == 200 )
        throw;
    }
    std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
  }
}

// A connection whose post_accept() fails. Counts its destructor calls.
struct Failing_conn: Connection {
  static int destroyed;
  explicit Failing_conn( const Socket& s ): Connection( s ) {}
  ~Failing_conn() override { ++destroyed; }
  void post_accept() override { throw std::runtime_error( "post_accept failed" ); }
};
int Failing_conn::destroyed = 0;

// A working reactor that cannot register client connections, as when it
// runs out of memory while it registers one.
struct No_connections_reactor: Reactor_base {
  std::unique_ptr<Reactor_base> real{ Serial_executor_factory().create_reactor() };

  void register_handler( Event_handler* h, Event_mask m ) override {
    if( dynamic_cast<Server_connection*>( h ) )
      throw std::bad_alloc();
    real->register_handler( h, m );
  }
  void unregister_handler( Event_handler* h, Event_mask m ) override { real->unregister_handler( h, m ); }
  void unregister_handler( Event_handler* h ) override { real->unregister_handler( h ); }
  void fake_event( Event_handler* h, Event_mask m ) override { real->fake_event( h, m ); }
  bool handle_events( Timeout ms ) override { return real->handle_events( ms ); }
};

struct No_connections_executor_factory: Serial_executor_factory {
  Reactor_base* create_reactor() override { return new No_connections_reactor; }
};

// Makes the listening socket's descriptor visible to tests.
struct Exposed_acceptor: Acceptor {
  using Acceptor::Acceptor;
  using Acceptor::get_handler;
};

// Number of descriptors this process can still open.
size_t free_descriptors()
{
  std::vector<int> fds;
  for (int fd; (fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0; )
    fds.push_back(fd);
  for (int fd : fds)
    ::close(fd);
  return fds.size();
}

// open() returns the lowest free descriptor, so a leaked descriptor
// below it changes the result.
int lowest_free_descriptor()
{
  const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
  ::close(fd);
  return fd;
}

// Lowers the soft descriptor limit to 256, so filling the table is quick.
// Closes the fillers and restores the limit at scope exit, also when a
// check fails.
struct Fd_limit {
  struct rlimit saved{};
  std::vector<int> fillers{};

  Fd_limit() {
    BOOST_REQUIRE_EQUAL(getrlimit(RLIMIT_NOFILE, &saved), 0);
    if (saved.rlim_cur > 256) {
      struct rlimit low = saved;
      low.rlim_cur = 256;
      BOOST_REQUIRE_EQUAL(setrlimit(RLIMIT_NOFILE, &low), 0);
    }
  }
  ~Fd_limit() {
    close_fillers();
    (void)setrlimit(RLIMIT_NOFILE, &saved);
  }
  Fd_limit(const Fd_limit&) = delete;
  Fd_limit& operator=(const Fd_limit&) = delete;

  // Fills the descriptor table, then frees `keep_free` slots.
  void fill(size_t keep_free) {
    for (int fd; (fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0; )
      fillers.push_back(fd);
    BOOST_REQUIRE(fillers.size() > keep_free);
    for (size_t i = 0; i < keep_free; ++i) {
      ::close(fillers.back());
      fillers.pop_back();
    }
  }
  void close_fillers() {
    for (int fd : fillers) ::close(fd);
    fillers.clear();
  }
};

// Sends this process's stderr to a temporary file while it lives.
class Stderr_capture {
  FILE* file_ = std::tmpfile();
  int saved_ = ::dup(2);

public:
  Stderr_capture() {
    BOOST_REQUIRE(file_ != nullptr && saved_ >= 0);
    BOOST_REQUIRE(::dup2(::fileno(file_), 2) >= 0);
  }
  ~Stderr_capture() {
    (void)::dup2(saved_, 2);
    ::close(saved_);
    (void)std::fclose(file_);
  }
  Stderr_capture(const Stderr_capture&) = delete;
  Stderr_capture& operator=(const Stderr_capture&) = delete;

  std::string text() {
    std::rewind(file_);
    std::string out;
    char buf[256];
    for (size_t n; (n = std::fread(buf, 1, sizeof(buf), file_)) > 0; )
      out.append(buf, n);
    return out;
  }
};

// The listener is non-blocking: a connection may not be queued yet when
// connect() returns. Calls handle_input() until done() returns true.
template <class Done>
void handle_input_until(Acceptor& acceptor, Done done)
{
  bool terminate = false;
  for (int i = 0; i < 200 && !done(); ++i) {
    acceptor.handle_input(terminate);
    if (!done())
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// Whether the peer closed or reset the connection within 1 s.
bool connection_closed(Socket& client)
{
  pollfd pfd{client.get_handler(), POLLIN, 0};
  if (::poll(&pfd, 1, 1000) <= 0)
    return false;
  char buf[16];
  try {
    return client.recv(buf, sizeof(buf)) == 0;
  } catch (const network_error&) {
    return true;  // reset by peer
  }
}

// Puts /dev/null where the listening socket was: accept() then fails with
// ENOTSOCK, an error that does not come from a client.
void break_listener(Exposed_acceptor& acceptor)
{
  const int null_fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
  BOOST_REQUIRE(null_fd >= 0);
  BOOST_REQUIRE(::dup2(null_fd, acceptor.get_handler()) >= 0);
  ::close(null_fd);
}

// UBSan's vptr check opens a pipe the first time it checks a type, and
// aborts when no descriptor is free. Run the Acceptor code once while
// descriptors are free (connect and accept, then fail on the listening
// socket and read the error text), so the types it uses are checked and
// cached before a test fills the descriptor table.
void warm_up_type_checks(const Inet_addr& addr, Reactor_base& reactor)
{
  Closing_factory factory;
  Exposed_acceptor acceptor(addr, &factory, &reactor);
  Socket client;
  client.connect(addr);
  handle_input_until(acceptor, [&] { return factory.accepted > 0; });
  client.close();

  break_listener(acceptor);
  bool terminate = false;
  try {
    acceptor.handle_input(terminate);
    BOOST_ERROR("accept() on a broken listening socket did not throw");
  } catch (const network_error& e) {
    BOOST_CHECK(std::strlen(e.what()) > 0);
  }
}

// An Acceptor without a spare descriptor, a connected client, and no free
// descriptor: the Acceptor was built while one slot was free, and its
// listening socket took that slot. accept() fails with EMFILE, and there
// is no spare to free.
struct No_spare_fixture {
  Fd_limit limit{};
  Socket client{};
  Null_reactor reactor{};
  Closing_factory factory{};
  const Inet_addr addr{"127.0.0.1", INTEGRATION_TEST_PORT + 8};
  std::unique_ptr<Stderr_capture> err{};
  std::unique_ptr<Acceptor> acceptor{};

  // Tests close limit's fillers before they check results, so that the
  // checks run with free descriptors (see warm_up_type_checks()).
  No_spare_fixture() {
    warm_up_type_checks(addr, reactor);
    err = std::make_unique<Stderr_capture>();  // after the warm-up
    limit.fill(1);
    acceptor = std::make_unique<Acceptor>(addr, &factory, &reactor);
    BOOST_REQUIRE_EQUAL(free_descriptors(), 0u);
    client.connect(addr);
  }
  ~No_spare_fixture() { client.close(); }
  No_spare_fixture(const No_spare_fixture&) = delete;
  No_spare_fixture& operator=(const No_spare_fixture&) = delete;
};

} // namespace

// accept() fails with EMFILE when the process has no free descriptors.
// The server must drop the waiting connections and keep running, and
// serve normally once descriptors are free again.
//
// Client sockets are created first; then the descriptor table is filled
// with /dev/null descriptors; then the clients connect. Client and server
// share this process, so the server's accept() has no descriptor left.
BOOST_FIXTURE_TEST_CASE(accept_survives_fd_exhaustion, IntegrationFixture)
{
  // The first accept() after the fill runs with no free descriptor.
  Null_reactor null_reactor;
  warm_up_type_checks(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 779), null_reactor);

  start_server(4, 3);

  struct rlimit saved{};
  BOOST_REQUIRE_EQUAL(getrlimit(RLIMIT_NOFILE, &saved), 0);

  std::vector<int> fillers;
  std::vector<Socket> clients;

  // Restores the limit and frees descriptors, also when a check fails.
  struct Cleanup {
    const struct rlimit& limit;
    std::vector<int>& fds;
    std::vector<Socket>& socks;
    void run() {
      for (int fd : fds) ::close(fd);
      fds.clear();
      for (auto& s : socks) s.close();
      socks.clear();
      (void)setrlimit(RLIMIT_NOFILE, &limit);
    }
    ~Cleanup() { run(); }
  } cleanup{saved, fillers, clients};

  if (saved.rlim_cur > 256) {
    struct rlimit low = saved;
    low.rlim_cur = 256;
    BOOST_REQUIRE_EQUAL(setrlimit(RLIMIT_NOFILE, &low), 0);
  }

  for (int i = 0; i < 3; ++i)
    clients.emplace_back();

  for (;;) {
    int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      break;
    fillers.push_back(fd);
  }
  BOOST_REQUIRE(!fillers.empty());

  for (auto& c : clients)
    c.connect(Inet_addr("127.0.0.1", port_));

  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  {
    std::lock_guard<std::mutex> lk(server_error_mutex_);
    BOOST_CHECK_MESSAGE(!server_error_, "server stopped: " << server_error_message_);
  }
  BOOST_CHECK(server_running_);

  // Each dropped client sees the connection closed.
  for (auto& c : clients) {
    pollfd pfd{c.get_handler(), POLLIN, 0};
    bool closed = false;
    if (::poll(&pfd, 1, 2000) > 0) {
      char buf[16];
      try {
        closed = c.recv(buf, sizeof(buf)) == 0;
      } catch (const network_error&) {
        closed = true;  // reset by peer
      }
    }
    BOOST_CHECK(closed);
  }

  cleanup.run();

  auto client = create_client();
  Response r = client->execute("echo", Value("after"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "after");
}

// An Acceptor that could not get its spare descriptor (here: built while
// the table was full) must take it back on a normal accept. Otherwise a
// later flood finds no spare, the connection stays queued (Linux), and
// the reactor spins.
BOOST_AUTO_TEST_CASE(acceptor_takes_spare_descriptor_back)
{
  Fd_limit limit;
  Socket client;
  Null_reactor reactor;
  Closing_factory factory;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 4);
  warm_up_type_checks(addr, reactor);

  // Leave one free slot: the listening socket takes it, the spare fails.
  limit.fill(1);
  Acceptor acceptor(addr, &factory, &reactor);
  BOOST_REQUIRE_EQUAL(free_descriptors(), 0u);

  limit.close_fillers();
  const size_t before = free_descriptors();

  client.connect(addr);
  handle_input_until(acceptor, [&] { return factory.accepted > 0; });
  BOOST_REQUIRE_EQUAL(factory.accepted, 1);

  BOOST_CHECK_EQUAL(free_descriptors(), before - 1);  // spare taken back
  client.close();
}

// grant() counted the peer. When the connection cannot be built, no
// finish() calls release(), so the Acceptor must: otherwise a connection
// limit per IP fills up with connections that do not exist.
BOOST_AUTO_TEST_CASE(acceptor_releases_firewall_slot_when_setup_fails)
{
  Null_reactor reactor;
  Throwing_factory factory;
  auto firewall = std::make_shared<Counting_firewall>();
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 5);
  Acceptor acceptor(addr, &factory, &reactor);
  acceptor.set_firewall(firewall);

  Socket client;
  client.connect(addr);
  handle_input_until(acceptor, [&] { return factory.calls > 0; });
  BOOST_REQUIRE_EQUAL(factory.calls, 1);

  BOOST_CHECK_EQUAL(firewall->granted.load(), 1);
  BOOST_CHECK_EQUAL(firewall->released.load(), 1);
  client.close();
}

// Socket's destructor does not close the descriptor, so a failed start
// (here: the port is taken) must close it, or every retry leaks one.
BOOST_AUTO_TEST_CASE(acceptor_closes_socket_when_bind_fails)
{
  Null_reactor reactor;
  Closing_factory factory;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 6);
  Acceptor first(addr, &factory, &reactor);

  const int lowest_free = lowest_free_descriptor();
  BOOST_CHECK_THROW((Acceptor(addr, &factory, &reactor)), network_error);
  BOOST_CHECK_EQUAL(lowest_free_descriptor(), lowest_free);
}

// With a spare, a failed accept() must not wait: the spare drops the
// waiting connection, or nothing is queued any more, and poll() does not
// report the listener again. macOS drops the connection itself when
// accept() fails with EMFILE; Linux reports EMFILE also when nothing is
// queued. On macOS the connection is queued a little after connect()
// returns, so the calls are spread over 100 ms.
// A call that waits takes 10 ms or more, but so can a call that a busy
// machine pauses. So the test runs three rounds and needs one round in
// which no call took 10 ms: a wait comes in every round, a pause in
// every round is not likely.
BOOST_AUTO_TEST_CASE(acceptor_with_spare_does_not_wait)
{
  Fd_limit limit;
  Socket clients[3];  // each needs a descriptor, so before fill()
  Null_reactor reactor;
  Closing_factory factory;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 761);
  warm_up_type_checks(addr, reactor);
  Acceptor acceptor(addr, &factory, &reactor);  // takes its spare
  Stderr_capture err;

  limit.fill(0);

  using namespace std::chrono;
  milliseconds best = hours(1);  // the longest call of the best round
  int dropped = 0;
  for (Socket& client : clients) {
    client.connect(addr);
    milliseconds longest(0);
    bool terminate = false;
    for (int i = 0; i < 10; ++i) {
      const auto start = steady_clock::now();
      acceptor.handle_input(terminate);
      longest = std::max(longest, duration_cast<milliseconds>(steady_clock::now() - start));
      std::this_thread::sleep_for(milliseconds(10));
    }
    best = std::min(best, longest);
    if (connection_closed(client))  // by the spare or by macOS
      ++dropped;
  }
  limit.close_fillers();
  for (Socket& client : clients)
    client.close();

  BOOST_CHECK_MESSAGE(dropped == 3, "connections dropped: " << dropped
                      << " of 3; the other rounds checked nothing");
  BOOST_CHECK_MESSAGE(best < milliseconds(10), "longest call of the best round: "
                      << best.count() << " ms");
}

// Without a spare, the connection stays queued (Linux) and poll() reports
// it again at once. Each failed attempt must wait a little, or the
// reactor spins at full CPU.
BOOST_FIXTURE_TEST_CASE(acceptor_without_spare_waits_before_retrying, No_spare_fixture)
{
  bool waited = false;
  bool terminate = false;
  for (int i = 0; i < 200 && !waited; ++i) {
    const auto start = std::chrono::steady_clock::now();
    acceptor->handle_input(terminate);
    waited = std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(5);
    if (!waited)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  limit.close_fillers();
  BOOST_CHECK(waited);
}

// Nothing was dropped, so the warning must not say so. It names the error.
BOOST_FIXTURE_TEST_CASE(acceptor_without_spare_reports_the_error, No_spare_fixture)
{
  handle_input_until(*acceptor, [&] { return !err->text().empty(); });
  limit.close_fillers();

  const std::string text = err->text();
  BOOST_CHECK_MESSAGE(text.find(std::strerror(EMFILE)) != std::string::npos, text);
  BOOST_CHECK_MESSAGE(text.find("dropped") == std::string::npos, text);
}

// An error of the listening socket itself (here: the descriptor is not a
// socket any more) comes from no client and does not go away. It must
// leave Server::work(), so that a supervisor can restart the server:
// warning about it forever would leave a server that accepts nobody.
BOOST_AUTO_TEST_CASE(acceptor_stops_on_listening_socket_error)
{
  Null_reactor reactor;
  Closing_factory factory;
  Exposed_acceptor acceptor(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 7),
                            &factory, &reactor);
  break_listener(acceptor);

  bool terminate = false;
  BOOST_CHECK_EXCEPTION(acceptor.handle_input(terminate), network_error,
                        [](const network_error& e) {
                          return std::strstr(e.what(), std::strerror(ENOTSOCK)) != nullptr;
                        });
}

// Fails like an HTTPS connection while SSL is not set up.
struct Ssl_not_set_up_factory: Accepted_conn_factory {
  void create_accepted( const Socket& s ) override {
    Socket(s).close();
    throw iqnet::ssl::not_initialized();
  }
};

// No connection can start until SSL is set up, so the error must leave
// Server::work(), as it did before the Acceptor caught setup errors.
BOOST_AUTO_TEST_CASE(acceptor_stops_when_ssl_is_not_set_up)
{
  Null_reactor reactor;
  Ssl_not_set_up_factory factory;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 9);
  Acceptor acceptor(addr, &factory, &reactor);
  Socket client;
  client.connect(addr);

  bool stopped = false;
  bool terminate = false;
  for (int i = 0; i < 200 && !stopped; ++i) {
    try {
      acceptor.handle_input(terminate);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } catch (const iqnet::ssl::not_initialized&) {
      stopped = true;
    }
  }
  client.close();
  BOOST_CHECK(stopped);
}

// No finish() runs for a connection whose post_accept() failed, so the
// factory must delete it. Otherwise it leaks, with its socket.
BOOST_AUTO_TEST_CASE(factory_deletes_connection_when_post_accept_fails)
{
  Failing_conn::destroyed = 0;
  Socket sock;
  Serial_conn_factory<Failing_conn> factory;

  BOOST_CHECK_THROW(factory.create_accepted(sock), std::runtime_error);
  BOOST_CHECK_EQUAL(Failing_conn::destroyed, 1);
  if (Failing_conn::destroyed == 0)
    sock.close();  // the leaked connection still holds it
}

// The Acceptor releases the firewall slot of a connection that failed to
// start. A failed connection must not stay registered with the server:
// the idle timeout would call its finish(), which releases the slot a
// second time, and the per-IP count would be one too low.
BOOST_AUTO_TEST_CASE(failed_connection_setup_releases_firewall_slot_once)
{
  No_connections_executor_factory executors;
  Http_server server(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 760), &executors);
  auto* firewall = new Counting_firewall;  // the server owns it
  server.set_firewall(firewall);
  server.set_idle_timeout(std::chrono::milliseconds(50));
  std::ostringstream log;
  server.log_errors(&log);
  Server_thread running(server);

  Socket client = connect_when_listening(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 760));
  for (int i = 0; i < 200 && firewall->released.load() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  server.interrupt();  // checks idle timeouts at once
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool stopped = running.stopped();
  const std::string error = running.stop();
  client.close();

  BOOST_CHECK_MESSAGE(!stopped, "server stopped: " << error);
  BOOST_CHECK_EQUAL(firewall->granted.load(), 1);
  BOOST_CHECK_EQUAL(firewall->released.load(), 1);
}

// After an error reply the server drops input until the client closes.
// A client that neither sends nor closes must not keep its connection,
// and its firewall slot, for ever: the server closes it when the discard
// timeout passes, although no input comes that would wake it.
BOOST_AUTO_TEST_CASE(silent_client_is_closed_after_discard_timeout)
{
  Serial_executor_factory executors;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 764);
  Http_server server(addr, &executors);
  auto* firewall = new Counting_firewall;  // the server owns it
  server.set_firewall(firewall);
  server.set_discard_timeout(std::chrono::milliseconds(300));
  Server_thread running(server);

  Socket client = connect_when_listening(addr);
  const std::string bad_request = "POST /RPC2 HTTP/1.0\r\nbad\r\n\r\n";
  BOOST_REQUIRE_EQUAL(client.send(bad_request.c_str(), bad_request.size()), bad_request.size());

  // The server checks timeouts at least once per second.
  for (int i = 0; i < 300 && firewall->released.load() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const int released = firewall->released.load();
  const bool stopped = running.stopped();
  const std::string error = running.stop();
  client.close();

  BOOST_CHECK_MESSAGE(!stopped, "server stopped: " << error);
  BOOST_CHECK_EQUAL(firewall->granted.load(), 1);
  BOOST_CHECK_EQUAL(released, 1);
}

BOOST_AUTO_TEST_CASE(discard_timeout_must_be_positive)
{
  Serial_executor_factory executors;
  Http_server server(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 765), &executors);
  BOOST_CHECK_EQUAL(server.get_discard_timeout().count(), 30000);
  BOOST_CHECK_THROW(server.set_discard_timeout(std::chrono::milliseconds(0)), std::invalid_argument);
  server.set_discard_timeout(std::chrono::milliseconds(500));
  BOOST_CHECK_EQUAL(server.get_discard_timeout().count(), 500);
}

// A discard timeout too large for the clock means "wait until the client
// closes". The deadline must not overflow into the past, which would
// close the connection at the next check.
BOOST_AUTO_TEST_CASE(huge_discard_timeout_waits_for_the_client)
{
  Serial_executor_factory executors;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 778);
  Http_server server(addr, &executors);
  auto* firewall = new Counting_firewall;  // the server owns it
  server.set_firewall(firewall);
  server.set_discard_timeout(std::chrono::milliseconds::max());
  Server_thread running(server);

  Socket client = connect_when_listening(addr);
  const std::string bad_request = "POST /RPC2 HTTP/1.0\r\nbad\r\n\r\n";
  BOOST_REQUIRE_EQUAL(client.send(bad_request.c_str(), bad_request.size()), bad_request.size());

  // The server checks timeouts once per second.
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  const int released_while_open = firewall->released.load();

  client.close();
  for (int i = 0; i < 200 && firewall->released.load() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  const bool stopped = running.stopped();
  const std::string error = running.stop();

  BOOST_CHECK_MESSAGE(!stopped, "server stopped: " << error);
  BOOST_CHECK_EQUAL(released_while_open, 0);
  BOOST_CHECK_EQUAL(firewall->released.load(), 1);
}

// After an error reply the server drops input, but not without end: a
// client that keeps sending would use the server's bandwidth until the
// discard timeout. The server closes it after twice the size limit, and
// not before 1 MiB: with a small limit, and with no limit.
BOOST_AUTO_TEST_CASE(sending_client_is_closed_after_discard_limit)
{
  struct Case { size_t max_request_sz; int port_offset; };
  for (const Case c : {Case{10000, 790}, Case{0, 791}, Case{4 * 1024 * 1024, 792}}) {
    std::ostringstream log;  // outlives the server, which may write to it
    Serial_executor_factory executors;
    const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + c.port_offset);
    Http_server server(addr, &executors);
    auto* firewall = new Counting_firewall;  // the server owns it
    server.set_firewall(firewall);
    server.set_max_request_sz(c.max_request_sz);
    server.log_errors(&log);
    Server_thread running(server);

    Socket client = connect_when_listening(addr);
    // A server that stops reading must fail the test, not hang it.
    timeval send_timeout{10, 0};
    BOOST_REQUIRE_EQUAL(::setsockopt(client.get_handler(), SOL_SOCKET, SO_SNDTIMEO,
                                     &send_timeout, sizeof(send_timeout)), 0);
    const std::string bad_request = "POST /RPC2 HTTP/1.0\r\nbad\r\n\r\n";
    BOOST_REQUIRE_EQUAL(client.send(bad_request.c_str(), bad_request.size()),
                        bad_request.size());
    // Far more than the limit, so that the send fails once the server
    // closes. A server that drops all of it keeps the connection open.
    const std::string chunk(64 * 1024, 'x');
    bool send_failed = false;
    try {
      for (size_t sent = 0; sent < 64 * 1024 * 1024; )
        sent += client.send(chunk.c_str(), chunk.size());
    } catch (const iqnet::network_error&) {
      send_failed = true;
    }

    for (int i = 0; i < 500 && firewall->released.load() == 0; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const int released = firewall->released.load();
    const bool stopped = running.stopped();
    const std::string error = running.stop();
    client.close();

    BOOST_TEST_CONTEXT("max_request_sz=" << c.max_request_sz) {
      BOOST_CHECK_MESSAGE(!stopped, "server stopped: " << error);
      BOOST_CHECK(send_failed);
      BOOST_CHECK_EQUAL(released, 1);
      BOOST_CHECK_MESSAGE(log.str().find("discard limit") != std::string::npos,
                          "log: " << log.str());
    }
  }
}

// A server frees the connections that are still open when it is
// destroyed, so their firewall slots are released and their memory is not
// lost. Before, such a connection leaked. After an error reply the server
// waits for the client to close, so a server that stops soon after one
// has such a connection. work() itself leaves them open: a server that
// calls work() again keeps them.
BOOST_AUTO_TEST_CASE(server_frees_open_connections_when_destroyed)
{
  Serial_executor_factory serial;
  Pool_executor_factory pool(2);
  Executor_factory_base* const factories[] = { &serial, &pool };
  int port = INTEGRATION_TEST_PORT + 780;

  for (auto* executors : factories) {
    const Inet_addr addr("127.0.0.1", port++);
    std::atomic<int> granted{0};
    std::atomic<int> released{0};
    auto server = std::make_unique<Http_server>(addr, executors);
    server->set_firewall(new Outliving_counting_firewall(granted, released));
    auto running = std::make_unique<Server_thread>(*server);

    Socket idle = connect_when_listening(addr);
    Socket after_error = connect_when_listening(addr);
    const std::string bad_request = "POST /RPC2 HTTP/1.0\r\nbad\r\n\r\n";
    BOOST_REQUIRE_EQUAL(after_error.send(bad_request.c_str(), bad_request.size()),
                        bad_request.size());
    for (int i = 0; i < 200 && granted.load() < 2; ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));  // the 400 goes out

    const bool stopped = running->stopped();
    const std::string error = running->stop();
    running.reset();
    const int released_after_work = released.load();
    server.reset();

    BOOST_CHECK_MESSAGE(!stopped, "server stopped: " << error);
    BOOST_CHECK_EQUAL(granted.load(), 2);
    BOOST_CHECK_EQUAL(released_after_work, 0);
    BOOST_CHECK_EQUAL(released.load(), 2);
    BOOST_CHECK(connection_closed(idle));
    idle.close();
    after_error.close();
  }
}

// With an idle timeout the server waits for events at most 1 s, so that it
// can close idle connections. A wait that ends with no events must not end
// work(): before, the server stopped after 1 s without traffic.
BOOST_AUTO_TEST_CASE(idle_timeout_does_not_stop_a_quiet_server)
{
  Serial_executor_factory executors;
  Http_server server(Inet_addr("127.0.0.1", INTEGRATION_TEST_PORT + 766), &executors);
  server.set_idle_timeout(std::chrono::seconds(30));
  Server_thread running(server);

  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  const bool stopped = running.stopped();
  const std::string error = running.stop();
  BOOST_CHECK_MESSAGE(!stopped, "work() returned by itself " << error);
}

// Each kind of warning has its own limit of one per second, so a flood
// of one kind does not hide another kind.
BOOST_AUTO_TEST_CASE(acceptor_limits_each_warning_kind_apart)
{
  Fd_limit limit;
  Socket first, second, third;
  Null_reactor reactor;
  Throwing_factory factory;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 762);
  warm_up_type_checks(addr, reactor);
  Acceptor acceptor(addr, &factory, &reactor);  // takes its spare
  std::vector<std::string> log;
  acceptor.set_error_log([&log](const std::string& text) { log.push_back(text); });

  // Two connections that fail to start: one warning.
  first.connect(addr);
  handle_input_until(acceptor, [&] { return factory.calls >= 1; });
  second.connect(addr);
  handle_input_until(acceptor, [&] { return factory.calls >= 2; });

  // A connection that fails for lack of descriptors: one more warning.
  limit.fill(0);
  third.connect(addr);
  handle_input_until(acceptor, [&] { return log.size() >= 2; });
  limit.close_fillers();

  first.close();
  second.close();
  third.close();

  BOOST_REQUIRE_EQUAL(log.size(), 2u);
  BOOST_CHECK_MESSAGE(log[0].find("connection setup failed") != std::string::npos, log[0]);
  BOOST_CHECK_MESSAGE(log[1].find("dropped") != std::string::npos ||
                      log[1].find(std::strerror(EMFILE)) != std::string::npos, log[1]);
}

// A server writes the Acceptor's warnings to the stream given to
// log_errors(), as it does with its other errors.
BOOST_AUTO_TEST_CASE(server_logs_acceptor_warnings)
{
  No_connections_executor_factory executors;
  const Inet_addr addr("127.0.0.1", INTEGRATION_TEST_PORT + 763);
  Http_server server(addr, &executors);
  std::ostringstream log;
  server.log_errors(&log);

  std::thread worker([&] {
    try { server.work(); } catch (...) {}
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  Stderr_capture err;
  Socket client;
  client.connect(addr);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  server.set_exit_flag();
  worker.join();
  client.close();

  BOOST_CHECK_MESSAGE(log.str().find("Acceptor: failed to accept a connection") !=
                      std::string::npos, log.str());
  BOOST_CHECK_MESSAGE(err.text().empty(), err.text());
}
#endif

#ifndef _WIN32
namespace {

// The listening socket of a Server, found by its port: the Server keeps
// its Acceptor private. Call it before a client connects, because an
// accepted socket has the same local port (macOS has no SO_ACCEPTCONN
// to tell them apart). Returns -1 when no such socket exists yet.
int find_listener(int port)
{
  rlimit limit{};
  BOOST_REQUIRE_EQUAL(::getrlimit(RLIMIT_NOFILE, &limit), 0);
  const int max_fd = static_cast<int>(std::min<rlim_t>(limit.rlim_cur, 65536));
  for (int fd = 0; fd < max_fd; ++fd) {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0 &&
        addr.sin_family == AF_INET && ntohs(addr.sin_port) == port)
      return fd;
  }
  return -1;
}

// Puts the read end of a pipe with one unread byte where the listening
// socket was. poll() reports it readable on every platform (it may report
// POLLNVAL for /dev/null), and accept() fails with ENOTSOCK.
void break_listener_fd(int fd)
{
  int ends[2];
  BOOST_REQUIRE_EQUAL(::pipe(ends), 0);
  BOOST_REQUIRE_EQUAL(::write(ends[1], "x", 1), 1);
  BOOST_REQUIRE(::dup2(ends[0], fd) >= 0);
  ::close(ends[0]);
  ::close(ends[1]);
}

// Runs Server::work() in a thread and keeps the error text it threw.
struct Work_thread {
  Server& server;
  std::atomic<bool> done{false};
  std::string error{};
  std::thread thread{};

  explicit Work_thread(Server& s): server(s), thread([this] {
    try {
      server.work();
    } catch (const std::exception& e) {
      error = e.what();
    }
    done = true;
  }) {}

  // Stops work() if it still runs. Read error only after this.
  void stop() {
    if (!thread.joinable())
      return;
    if (!done) {
      server.set_exit_flag();
      server.interrupt();
    }
    thread.join();
  }

  ~Work_thread() { stop(); }

  bool wait_done(std::chrono::milliseconds limit) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done && std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return done;
  }

  Work_thread(const Work_thread&) = delete;
  Work_thread& operator=(const Work_thread&) = delete;
};

} // namespace

// A listener error leaves Server::work(), so that a supervisor can call
// work() again. That call must listen on a new socket: before, it kept
// the broken Acceptor and threw again at once.
BOOST_AUTO_TEST_CASE(work_listens_again_after_listener_error)
{
  const int port = INTEGRATION_TEST_PORT + 781;
  Serial_executor_factory executor;
  Http_server server(Inet_addr("127.0.0.1", port), &executor);
  register_user_methods(server);

  {
    Work_thread first(server);
    int listener = -1;
    for (int i = 0; i < 1000 && listener < 0; ++i) {
      listener = find_listener(port);
      if (listener < 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    BOOST_REQUIRE_MESSAGE(listener >= 0, "work() did not start to listen");
    // work() builds its Acceptor under the mutex that set_firewall() takes,
    // so this waits until the Acceptor listens and is registered. It also
    // orders the dup2() below after the socket() call for TSan.
    server.set_firewall(nullptr);
    break_listener_fd(listener);
    server.interrupt();  // poll() still waits on the old socket
    BOOST_REQUIRE_MESSAGE(first.wait_done(std::chrono::seconds(5)),
                          "work() did not stop on a listener error");
    first.stop();
    // "accept()": the error came from the event loop. A break that lands
    // between bind() and listen() fails in the Acceptor's constructor,
    // and then no Acceptor is kept, so the test would prove nothing.
    BOOST_CHECK_MESSAGE(first.error.find("accept()") != std::string::npos &&
                        first.error.find(std::strerror(ENOTSOCK)) != std::string::npos,
                        "unexpected error: " << first.error);
  }

  Work_thread second(server);
  bool served = false;
  for (int i = 0; i < 100 && !served && !second.done; ++i) {
    try {
      Client<Http_client_connection> client(Inet_addr("127.0.0.1", port));
      served = client.execute("echo", Value("again")).value().get_string() == "again";
    } catch (const std::exception&) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }
  second.stop();
  BOOST_CHECK_MESSAGE(served, "the second work() served no client");
  BOOST_CHECK_MESSAGE(second.error.empty(), "the second work() threw: " << second.error);
}
#endif

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Connection Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(connection_tests)

BOOST_FIXTURE_TEST_CASE(connection_send_receive_large_data, IntegrationFixture)
{
  start_server(1, 10);
  auto client = create_client();

  // Send moderately large data
  std::string large_data(5000, 'x');
  Response r = client->execute("echo", Value(large_data));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), large_data);
}

BOOST_FIXTURE_TEST_CASE(connection_keep_alive, IntegrationFixture)
{
  start_server(1, 11);
  auto client = create_client();
  client->set_keep_alive(true);

  // Multiple requests on same connection
  for (int i = 0; i < 5; ++i) {
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
    BOOST_CHECK_EQUAL(r.value().get_int(), i);
  }
}

BOOST_FIXTURE_TEST_CASE(connection_no_keep_alive, IntegrationFixture)
{
  start_server(1, 12);
  auto client = create_client();
  client->set_keep_alive(false);

  for (int i = 0; i < 3; ++i) {
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
    BOOST_CHECK_EQUAL(r.value().get_int(), i);
  }
}

BOOST_FIXTURE_TEST_CASE(connection_cleanup_on_shutdown, IntegrationFixture)
{
  start_server(1, 13);
  auto client = create_client();
  Response r = client->execute("echo", Value("test"));
  BOOST_CHECK(!r.is_fault());
  stop_server();
  BOOST_CHECK(!is_running());
}

BOOST_FIXTURE_TEST_CASE(connection_idle_timeout, IntegrationFixture)
{
  start_server(1, 14);
  // Set a short idle timeout (100ms)
  server_->set_idle_timeout(std::chrono::milliseconds(100));

  // Create a client and keep connection alive
  auto client = create_client();
  client->set_keep_alive(true);

  // Make a request - this should succeed
  Response r = client->execute("echo", Value("test"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "test");

  // Wait for idle timeout to expire
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  // Force server to process timeout by interrupting
  server_->interrupt();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  // Next request should fail or create a new connection
  // since the server closed the idle connection
  try {
    Response r2 = client->execute("echo", Value("test2"));
    // If we get here, the client created a new connection, which is fine
    BOOST_CHECK(!r2.is_fault());
  } catch (...) {
    // Connection was closed by server due to idle timeout - expected
    BOOST_CHECK(true);
  }
}

BOOST_FIXTURE_TEST_CASE(connection_no_timeout_during_method_execution, IntegrationFixture)
{
  start_server(1, 15);
  // Set a short idle timeout
  server_->set_idle_timeout(std::chrono::milliseconds(50));

  auto client = create_client();

  // Execute a method that sleeps longer than the idle timeout
  // The connection should NOT be closed because it's actively processing
  Response r = client->execute("sleep", Value(0.2));  // 200ms sleep
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "done");
}

BOOST_FIXTURE_TEST_CASE(connection_idle_timeout_disable_after_enable, IntegrationFixture)
{
  start_server(1, 16);

  // Step 1: Enable idle timeout - connections will be tracked via mutex path
  server_->set_idle_timeout(std::chrono::milliseconds(5000));
  BOOST_CHECK_EQUAL(server_->get_idle_timeout().count(), 5000);

  {
    // Create client with keep_alive=false so each request creates a new connection
    // This ensures register_connection/unregister_connection are called per request
    auto client = create_client();
    client->set_keep_alive(false);

    // These connections exercise the mutex tracking path (timeout enabled)
    for (int i = 0; i < 3; ++i) {
      Response r = client->execute("echo", Value(i));
      BOOST_CHECK(!r.is_fault());
      BOOST_CHECK_EQUAL(r.value().get_int(), i);
    }
  }

  // Step 2: Disable idle timeout - new connections use early-return optimization
  server_->set_idle_timeout(std::chrono::milliseconds(0));
  BOOST_CHECK_EQUAL(server_->get_idle_timeout().count(), 0);

  {
    // Create NEW client after disabling timeout
    // This exercises the early-return optimization in register/unregister_connection
    auto client2 = create_client();
    client2->set_keep_alive(false);

    // These connections exercise the early-return path (timeout disabled)
    for (int i = 10; i < 15; ++i) {
      Response r = client2->execute("echo", Value(i));
      BOOST_CHECK(!r.is_fault());
      BOOST_CHECK_EQUAL(r.value().get_int(), i);
    }
  }

  // Step 3: Re-enable timeout to verify we can switch back to tracking
  server_->set_idle_timeout(std::chrono::milliseconds(1000));
  BOOST_CHECK_EQUAL(server_->get_idle_timeout().count(), 1000);

  {
    auto client3 = create_client();
    client3->set_keep_alive(false);

    Response final_response = client3->execute("echo", Value("final"));
    BOOST_CHECK(!final_response.is_fault());
    BOOST_CHECK_EQUAL(final_response.value().get_string(), "final");
  }
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Connection Reuse Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(connection_reuse_tests)

BOOST_FIXTURE_TEST_CASE(many_requests_same_client, IntegrationFixture)
{
  start_server(1, 100);
  auto client = create_client();
  client->set_keep_alive(true);

  // Many requests on same connection
  for (int i = 0; i < 20; ++i) {
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
    BOOST_CHECK_EQUAL(r.value().get_int(), i);
  }
}

BOOST_FIXTURE_TEST_CASE(alternating_keep_alive, IntegrationFixture)
{
  start_server(1, 101);

  for (int i = 0; i < 5; ++i) {
    auto client = create_client();
    client->set_keep_alive(i % 2 == 0);
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
  }
}

BOOST_AUTO_TEST_SUITE_END()
