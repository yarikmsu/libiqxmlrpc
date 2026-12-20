#define BOOST_TEST_MODULE accept_allocation_test
#include <boost/test/unit_test.hpp>

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <new>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

#include "libiqxmlrpc/acceptor.h"
#include "libiqxmlrpc/conn_factory.h"
#include "libiqxmlrpc/connection.h"
#include "libiqxmlrpc/executor.h"
#include "libiqxmlrpc/firewall.h"

namespace {
thread_local std::size_t fail_size = 0;
thread_local bool fail_next = false;
thread_local int succeed_first = 0;  // allocations to allow before fail_next
thread_local bool fail_all = false;  // memory stays short, as under ulimit -v
} // namespace

void* operator new(std::size_t size)
{
  if (fail_all)
    throw std::bad_alloc();
  if (fail_next && (fail_size == 0 || fail_size == size) && succeed_first-- <= 0) {
    fail_next = false;
    throw std::bad_alloc();
  }
  if (void* memory = std::malloc(size == 0 ? 1 : size))
    return memory;
  throw std::bad_alloc();
}

// The replacement operator new above uses malloc(), so free() is right
// here. GCC 11+ sees free() on memory "from operator new" and warns.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 11
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 11
#pragma GCC diagnostic pop
#endif

namespace {
using namespace iqnet;

Inet_addr loopback()
{
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return Inet_addr(address);
}

struct Scoped_socket {
  Socket socket{};
  ~Scoped_socket() { socket.close(); }
};

struct Counting_firewall: Firewall_base {
  int grants = 0;
  int releases = 0;

  bool grant(const Inet_addr&) override { ++grants; return true; }
  void release(const Inet_addr&) override { ++releases; }
};

// Size distinct from the peer address and the reactor's event storage.
struct Test_connection: Connection {
  char padding[513]{};

  explicit Test_connection(const Socket& socket): Connection(socket) {}
  void post_accept() override { delete this; }
};

// Bases are destroyed in reverse order, so this destructor runs after the
// Connection base has closed its socket, and it takes the freed fd number,
// as another thread could.
struct Fd_reuser {
  static int reused_fd;
  virtual ~Fd_reuser() { reused_fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC); }
};

int Fd_reuser::reused_fd = -1;

struct Reusing_connection: Fd_reuser, Connection {
  explicit Reusing_connection(const Socket& socket): Fd_reuser(), Connection(socket)
  {
    throw std::bad_alloc();
  }
};

struct Counting_factory: Serial_conn_factory<Test_connection> {
  int accepted = 0;
  void post_create(Test_connection*) override { ++accepted; }
};

struct Test_acceptor: Acceptor {
  using Acceptor::Acceptor;
  using Acceptor::get_handler;

  Inet_addr bound_addr() const { return Socket(get_handler(), Inet_addr()).get_addr(); }
};

struct Recording_handler: Event_handler {
  Socket::Handler fd;
  int inputs = 0;
  int outputs = 0;

  explicit Recording_handler(Socket::Handler h): fd(h) {}
  void handle_input(bool&) override { ++inputs; }
  void handle_output(bool&) override { ++outputs; }
  void finish() override {}
  Socket::Handler get_handler() const override { return fd; }
};

int lowest_free_descriptor()
{
  const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
  BOOST_REQUIRE(fd >= 0);
  ::close(fd);
  return fd;
}

void wait_for_connection(int listener)
{
  pollfd ready{listener, POLLIN, 0};
  BOOST_REQUIRE_EQUAL(::poll(&ready, 1, 2000), 1);
  BOOST_REQUIRE(ready.revents & POLLIN);
}
} // namespace

BOOST_AUTO_TEST_CASE(connection_allocation_failure_releases_socket_and_firewall)
{
  std::unique_ptr<Reactor_base> reactor(iqxmlrpc::Serial_executor_factory().create_reactor());
  Serial_conn_factory<Test_connection> factory;
  Test_acceptor acceptor(loopback(), &factory, reactor.get());
  auto firewall = std::make_shared<Counting_firewall>();
  acceptor.set_firewall(firewall);
  Scoped_socket client;
  client.socket.connect(acceptor.bound_addr());
  wait_for_connection(acceptor.get_handler());
  const int before = lowest_free_descriptor();

  bool terminate = false;
  fail_size = sizeof(Test_connection);
  fail_next = true;
  acceptor.handle_input(terminate);
  bool allocation_failed = !fail_next;
  fail_next = false;

  BOOST_CHECK(allocation_failed);
  BOOST_CHECK_EQUAL(firewall->grants, 1);
  BOOST_CHECK_EQUAL(firewall->releases, 1);
  BOOST_CHECK_EQUAL(lowest_free_descriptor(), before);
}

BOOST_AUTO_TEST_CASE(peer_address_allocation_failure_closes_accepted_socket)
{
  Scoped_socket listener;
  listener.socket.bind(loopback());
  listener.socket.listen();
  const auto address = listener.socket.get_addr();
  Scoped_socket client;
  client.socket.connect(address);
  wait_for_connection(listener.socket.get_handler());
  const int before = lowest_free_descriptor();
  Socket accepted(-1, address);
  int error = 0;
  bool success = false;
  bool threw = false;

  fail_size = 0;
  fail_next = true;
  try {
    success = listener.socket.try_accept(accepted, error);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  bool allocation_failed = !fail_next;
  fail_next = false;

  BOOST_CHECK(allocation_failed);
  BOOST_CHECK(!threw);
  BOOST_CHECK(!success);
  BOOST_CHECK(!accepted.is_valid());
  BOOST_CHECK_EQUAL(error, ENOMEM);
  BOOST_CHECK_EQUAL(lowest_free_descriptor(), before);

  Scoped_socket later_client;
  later_client.socket.connect(address);
  wait_for_connection(listener.socket.get_handler());
  BOOST_REQUIRE(listener.socket.try_accept(accepted, error));
  accepted.close();
}

BOOST_AUTO_TEST_CASE(constructor_failure_preserves_reused_descriptor)
{
  Socket socket;
  const int fd = socket.get_handler();
  Serial_conn_factory<Reusing_connection> factory;
  BOOST_CHECK_THROW(factory.create_accepted(socket), std::bad_alloc);
  BOOST_CHECK_EQUAL(Fd_reuser::reused_fd, fd);
  BOOST_CHECK_NE(::fcntl(Fd_reuser::reused_fd, F_GETFD), -1);
  ::close(Fd_reuser::reused_fd);
}

BOOST_AUTO_TEST_CASE(acceptor_keeps_accepting_after_address_allocation_failure)
{
  std::unique_ptr<Reactor_base> reactor(iqxmlrpc::Serial_executor_factory().create_reactor());
  Counting_factory factory;
  Test_acceptor acceptor(loopback(), &factory, reactor.get());
  const auto address = acceptor.bound_addr();
  Scoped_socket rejected_client;
  rejected_client.socket.connect(address);
  wait_for_connection(acceptor.get_handler());
  const int before = lowest_free_descriptor();

  bool terminate = false;
  bool threw = false;
  fail_size = 0;
  fail_next = true;
  try {
    acceptor.handle_input(terminate);
  } catch (const std::bad_alloc&) {
    threw = true;
  }
  bool allocation_failed = !fail_next;
  fail_next = false;

  BOOST_CHECK(allocation_failed);
  BOOST_REQUIRE(!threw);
  BOOST_CHECK(!terminate);
  BOOST_CHECK_EQUAL(factory.accepted, 0);
  BOOST_CHECK_EQUAL(lowest_free_descriptor(), before);

  Scoped_socket later_client;
  later_client.socket.connect(address);
  wait_for_connection(acceptor.get_handler());
  acceptor.handle_input(terminate);
  BOOST_CHECK_EQUAL(factory.accepted, 1);
}

// When memory stays short, the warning about the failed accept() cannot
// get memory for its text either. It must be dropped, not thrown out of
// the reactor, which would stop the server.
BOOST_AUTO_TEST_CASE(acceptor_survives_lasting_memory_shortage)
{
  std::unique_ptr<Reactor_base> reactor(iqxmlrpc::Serial_executor_factory().create_reactor());
  Counting_factory factory;
  Test_acceptor acceptor(loopback(), &factory, reactor.get());
  std::string logged;
  acceptor.set_error_log([&](const std::string& text) { logged = text; });
  const auto address = acceptor.bound_addr();
  Scoped_socket rejected_client;
  rejected_client.socket.connect(address);
  wait_for_connection(acceptor.get_handler());
  const int before = lowest_free_descriptor();

  bool terminate = false;
  bool threw = false;
  fail_all = true;
  try {
    acceptor.handle_input(terminate);
  } catch (...) {
    threw = true;
  }
  fail_all = false;

  BOOST_REQUIRE(!threw);
  BOOST_CHECK(logged.empty());
  BOOST_CHECK_EQUAL(factory.accepted, 0);
  BOOST_CHECK_EQUAL(lowest_free_descriptor(), before);

  Scoped_socket later_client;
  later_client.socket.connect(address);
  wait_for_connection(acceptor.get_handler());
  acceptor.handle_input(terminate);
  BOOST_CHECK_EQUAL(factory.accepted, 1);
}

// A registration that fails must leave nothing behind: the next connection
// may get the same socket number, and must not get events it did not ask for.
BOOST_AUTO_TEST_CASE(failed_registration_leaves_no_events_for_the_next_handler)
{
  int failures = 0;
  for (bool registered = false; !registered; ) {
    std::unique_ptr<Reactor_base> reactor(iqxmlrpc::Serial_executor_factory().create_reactor());
    int fds[2];
    BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);
    Recording_handler failed(fds[0]);
    Recording_handler next(fds[0]);

    fail_size = 0;
    succeed_first = failures;
    fail_next = true;
    try {
      reactor->register_handler(&failed, Reactor_base::OUTPUT);
      registered = true;
    } catch (const std::bad_alloc&) {
      ++failures;
    }
    fail_next = false;
    succeed_first = 0;

    if (!registered) {
      reactor->unregister_handler(&failed);
      reactor->register_handler(&next, Reactor_base::INPUT);
      (void)reactor->handle_events(0);
      BOOST_CHECK_EQUAL(next.outputs, 0);
      BOOST_CHECK_EQUAL(::write(fds[1], "x", 1), 1);
      (void)reactor->handle_events(0);
      BOOST_CHECK_EQUAL(next.inputs, 1);
      BOOST_CHECK_EQUAL(next.outputs, 0);
    }
    ::close(fds[0]);
    ::close(fds[1]);
  }
  // The list entry and the map entry are separate allocations.
  BOOST_CHECK_GE(failures, 2);
}

namespace {
struct Kept_connection: Connection {
  static Kept_connection* last;

  explicit Kept_connection(const Socket& socket): Connection(socket) {}
  void post_accept() override { last = this; }
};

Kept_connection* Kept_connection::last = nullptr;
} // namespace

// A connection deleted without unregistering leaves its entry behind. The
// next connection with its socket number often gets its address too, so
// the reactor cannot tell them apart: the Acceptor must drop the entry.
BOOST_AUTO_TEST_CASE(acceptor_drops_a_stale_entry_for_the_accepted_socket)
{
  std::unique_ptr<Reactor_base> reactor(iqxmlrpc::Serial_executor_factory().create_reactor());
  Serial_conn_factory<Kept_connection> factory;
  Test_acceptor acceptor(loopback(), &factory, reactor.get());
  Scoped_socket client;
  client.socket.connect(acceptor.bound_addr());
  wait_for_connection(acceptor.get_handler());

  // The deleted connection and the new one share this handler, as they
  // share an address when the allocator reuses the memory.
  Recording_handler handler(lowest_free_descriptor());
  reactor->register_handler(&handler, Reactor_base::OUTPUT);

  bool terminate = false;
  Kept_connection::last = nullptr;
  acceptor.handle_input(terminate);
  std::unique_ptr<Kept_connection> accepted(Kept_connection::last);
  BOOST_REQUIRE(accepted);
  BOOST_REQUIRE_EQUAL(accepted->get_handler(), handler.fd);

  reactor->register_handler(&handler, Reactor_base::INPUT);
  (void)reactor->handle_events(0);
  BOOST_CHECK_EQUAL(handler.outputs, 0);
  BOOST_CHECK_EQUAL(::write(client.socket.get_handler(), "x", 1), 1);
  (void)reactor->handle_events(2000);  // TCP may deliver the byte later
  BOOST_CHECK_EQUAL(handler.inputs, 1);
  BOOST_CHECK_EQUAL(handler.outputs, 0);

  reactor->unregister_handler(&handler);
}
