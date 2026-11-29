#define BOOST_TEST_MODULE accept_allocation_test
#include <boost/test/unit_test.hpp>

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <new>
#include <poll.h>
#include <string>
#include <unistd.h>

#include "libiqxmlrpc/acceptor.h"
#include "libiqxmlrpc/conn_factory.h"
#include "libiqxmlrpc/connection.h"
#include "libiqxmlrpc/executor.h"
#include "libiqxmlrpc/firewall.h"

namespace {
thread_local std::size_t fail_size = 0;
thread_local bool fail_next = false;
thread_local bool fail_all = false;  // memory stays short, as under ulimit -v
} // namespace

void* operator new(std::size_t size)
{
  if (fail_all)
    throw std::bad_alloc();
  if (fail_next && (fail_size == 0 || fail_size == size)) {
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
