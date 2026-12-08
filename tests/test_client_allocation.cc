#define BOOST_TEST_MODULE client_allocation_test
#include <boost/test/unit_test.hpp>

#include <cstdlib>
#include <fcntl.h>
#include <new>

#include "libiqxmlrpc/http_client.h"
#include "libiqxmlrpc/socket.h"

namespace {
// The next allocation of this size throws std::bad_alloc, once.
thread_local std::size_t fail_size = 0;
} // namespace

void* operator new(std::size_t size)
{
  if (fail_size != 0 && fail_size == size) {
    fail_size = 0;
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

// Client_connection, the first base, allocated its 64 KB read buffer in
// its constructor, before the iqnet::Connection base took the socket.
// When that allocation failed, nothing closed the socket. Now the buffer
// is allocated at the first read, and the connection's own destructor
// closes the socket.
BOOST_AUTO_TEST_CASE(failed_read_buffer_allocation_does_not_leak_socket)
{
  iqnet::Socket sock;
  const int fd = sock.get_handler();
  BOOST_REQUIRE(fd >= 0);

  fail_size = 65536;
  try {
    iqxmlrpc::Http_client_connection conn(sock, true);
  } catch (const std::bad_alloc&) {
  }
  fail_size = 0;

  const bool closed = ::fcntl(fd, F_GETFD) == -1;
  BOOST_CHECK_MESSAGE(closed, "the socket of the failed connection is still open");
  if (!closed)
    sock.close();
}
