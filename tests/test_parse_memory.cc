// Heap use of reading and parsing a request or response with one big
// value, what the reader frees when an allocation fails, and what a
// keep-alive connection keeps between calls. Run with --log_level=message
// to see the numbers.
#define BOOST_TEST_MODULE parse_memory_test
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef __APPLE__
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#include "libiqxmlrpc/client.h"
#include "libiqxmlrpc/executor.h"
#include "libiqxmlrpc/http.h"
#include "libiqxmlrpc/http_client.h"
#include "libiqxmlrpc/http_server.h"
#include "libiqxmlrpc/https_client.h"
#include "libiqxmlrpc/https_server.h"
#include "libiqxmlrpc/request.h"
#include "libiqxmlrpc/response.h"
#include "libiqxmlrpc/value.h"

#include "test_integration_common.h"

// Counts the bytes held through operator new. libxml2 and OpenSSL allocate
// with malloc(), so their own buffers are not counted. The counters are
// atomic because the connection tests run a server thread; the other tests
// run on one thread.
namespace {
std::atomic<long long> live_bytes{0};
std::atomic<long long> peak_bytes{0};
long long fail_countdown = 0;  // when above 0, the allocation that counts it to 0 fails

long long block_size(void* block)
{
#ifdef __APPLE__
  return static_cast<long long>(malloc_size(block));
#else
  return static_cast<long long>(malloc_usable_size(block));
#endif
}
} // namespace

void* operator new(std::size_t size)
{
  if (fail_countdown > 0 && --fail_countdown == 0)
    throw std::bad_alloc();
  void* block = std::malloc(size == 0 ? 1 : size);
  if (!block)
    throw std::bad_alloc();
  const long long now = live_bytes += block_size(block);
  long long peak = peak_bytes;
  while (now > peak && !peak_bytes.compare_exchange_weak(peak, now)) {
  }
  return block;
}

// libstdc++ before GCC 9 does not route the nothrow forms through the
// plain operator new and delete, so they are replaced too.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
  try {
    return operator new(size);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

// The operator new above uses malloc(), so free() is right here.
// GCC 11+ sees free() on memory "from operator new" and warns.
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 11
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
void operator delete(void* memory) noexcept
{
  if (!memory)
    return;
  live_bytes -= block_size(memory);
  std::free(memory);
}
void operator delete(void* memory, std::size_t) noexcept { operator delete(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { operator delete(memory); }
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 11
#pragma GCC diagnostic pop
#endif

namespace {
constexpr long long string_size = 1 << 20;
const std::string big_string(string_size, 'a');

const std::string value_xml = "<value><string>" + big_string + "</string></value>";

// The highest number of bytes in use while f() runs, above those in use
// when it starts.
template <class F>
long long peak_growth(F f)
{
  const long long start = live_bytes;
  peak_bytes = start;
  f();
  return peak_bytes - start;
}

void report(const char* what, long long peak)
{
  BOOST_TEST_MESSAGE(what << ": peak heap growth " << peak << " bytes, "
                     << static_cast<double>(peak) / string_size << "x the string");
}
} // namespace

// A parse builds the string from libxml2's text, then copies the parsed
// values into the Request or Response: two copies of the string. A copy
// of the whole input on top of that makes three.
BOOST_AUTO_TEST_CASE(request_parse_does_not_copy_input)
{
  const std::string xml = "<methodCall><methodName>m</methodName><params><param>"
                          + value_xml + "</param></params></methodCall>";
  std::unique_ptr<iqxmlrpc::Request> request;

  const long long peak = peak_growth([&] { request.reset(iqxmlrpc::parse_request(xml)); });

  report("parse_request", peak);
  BOOST_REQUIRE(request->get_params().at(0).get_string() == big_string);
  BOOST_CHECK_LT(peak, string_size * 5 / 2);
}

BOOST_AUTO_TEST_CASE(response_parse_does_not_copy_input)
{
  const std::string xml = "<methodResponse><params><param>"
                          + value_xml + "</param></params></methodResponse>";
  std::optional<iqxmlrpc::Response> response;

  const long long peak = peak_growth([&] { response.emplace(iqxmlrpc::parse_response(xml)); });

  report("parse_response", peak);
  BOOST_REQUIRE(response->value().get_string() == big_string);
  BOOST_CHECK_LT(peak, string_size * 5 / 2);
}

// The reader collects the body in a buffer, and the packet must take that
// buffer, not copy it. With a copy, the body is in memory twice while the
// request is parsed, and the reader keeps its buffer until the next
// request on the connection. The buffer must also not grow past the body:
// the packet keeps the whole block while the body is parsed.
BOOST_AUTO_TEST_CASE(packet_reader_does_not_copy_body)
{
  const std::string wire = "POST /RPC2 HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
                           + std::to_string(string_size) + "\r\n\r\n" + big_string;
  const size_t read_size = 65536;  // the size of a server's read buffer
  std::vector<std::string> reads;
  for (size_t at = 0; at < wire.size(); at += read_size)
    reads.push_back(wire.substr(at, read_size));

  iqxmlrpc::http::Packet_reader reader;
  std::unique_ptr<iqxmlrpc::http::Packet> packet;
  const long long start = live_bytes;
  for (const std::string& read : reads)
    packet = reader.read_request(read);

  BOOST_REQUIRE(packet && packet->content() == big_string);
  // block_size() takes a void*: given a const one, GCC takes it to read
  // the block and warns on the fresh blocks of operator new.
  void* body_block = const_cast<char*>(packet->content().data());
  const long long body_block_size = block_size(body_block);
  const long long besides_packet = live_bytes - start - body_block_size;
  packet.reset();
  const long long after_packet = live_bytes - start;

  BOOST_TEST_MESSAGE("Packet_reader: body block " << body_block_size << " bytes, "
                     << besides_packet << " bytes besides it, "
                     << after_packet << " bytes after the packet is freed");
  BOOST_CHECK_LT(body_block_size, string_size + string_size / 8);
  BOOST_CHECK_LT(besides_packet, string_size / 8);
  BOOST_CHECK_LT(after_packet, string_size / 8);
}

// The peer sets Content-Length, and the size limits are off by default, so
// the reader must hold memory in step with the bytes that arrived, not with
// the size the peer claims.
BOOST_AUTO_TEST_CASE(packet_reader_grows_with_received_bytes)
{
  const long long claimed = 100LL << 20;
  const std::string head = "POST /RPC2 HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
                           + std::to_string(claimed) + "\r\n\r\n";
  const std::string read(65536, 'a');
  const long long max_growth = 4;     // the reader's growth step
  const long long slack = 64 << 10;   // the header, and malloc's rounding

  iqxmlrpc::http::Packet_reader reader;
  const long long start = live_bytes;
  BOOST_REQUIRE(!reader.read_request(head));
  const long long after_header = live_bytes - start;

  long long received = 0;
  long long worst_excess = 0;  // the most held beyond max_growth x received
  for (int i = 0; i < 20; ++i) {
    BOOST_REQUIRE(!reader.read_request(read));
    received += static_cast<long long>(read.size());
    worst_excess = std::max(worst_excess, live_bytes - start - max_growth * received);
  }

  BOOST_TEST_MESSAGE("Packet_reader: " << after_header << " bytes held after a header that claims "
                     << claimed << " bytes; at most " << worst_excess << " bytes beyond "
                     << max_growth << "x the bytes received");
  BOOST_CHECK_LT(after_header, slack);
  BOOST_CHECK_LT(worst_excess, slack);
}

// A keep-alive connection keeps its reader while it waits for the next
// request. The first read of a request also holds body bytes, up to the
// size of the read buffer, and the reader must not keep that block once
// the header is cut off: each idle connection would hold it.
BOOST_AUTO_TEST_CASE(idle_packet_reader_frees_first_read)
{
  const std::string body(200000, 'a');
  const std::string wire = "POST /RPC2 HTTP/1.1\r\nHost: localhost\r\nContent-Length: "
                           + std::to_string(body.size()) + "\r\n\r\n" + body;
  const size_t read_size = 65536;  // the size of a server's read buffer
  const long long most_held = 1024;  // the header text, and malloc's rounding

  // The numbers are checked after the loop, so that memory Boost.Test
  // keeps from a check is not counted as held by the reader.
  bool read_ok[2] = {};
  long long held[2] = {};

  iqxmlrpc::http::Packet_reader reader;
  const long long start = live_bytes;
  for (int request = 0; request < 2; ++request) {
    std::unique_ptr<iqxmlrpc::http::Packet> packet;
    for (size_t at = 0; at < wire.size(); at += read_size)
      packet = reader.read_request(wire.substr(at, read_size));
    read_ok[request] = packet && packet->content() == body;
    packet.reset();
    held[request] = live_bytes - start;
  }

  for (int request = 0; request < 2; ++request) {
    BOOST_TEST_MESSAGE("Packet_reader: " << held[request] << " bytes held after request "
                       << request + 1);
    BOOST_TEST_INFO("request " << request + 1);
    BOOST_CHECK(read_ok[request]);
    BOOST_CHECK_LT(held[request], most_held);
  }
}

namespace {
// Runs read() once for each allocation it makes, failing allocation n on
// run n, until a run makes fewer than n allocations. Each run must free
// exactly what it took: a double free crashes, a leak stays in live_bytes.
template <class Read>
void fail_each_allocation(Read read)
{
  {
    iqxmlrpc::http::Packet_reader reader;
    BOOST_REQUIRE(read(reader));  // first-use allocations, such as statics
  }
  for (long long n = 1; ; ++n) {
    const long long start = live_bytes;
    bool read_ok = false;
    bool none_failed = false;
    {
      iqxmlrpc::http::Packet_reader reader;
      fail_countdown = n;
      try {
        read_ok = read(reader);
      } catch (const std::exception&) {
        // allocation n failed; what the reader freed is checked below
      }
      none_failed = fail_countdown > 0;
      fail_countdown = 0;
    }
    const long long left = live_bytes - start;  // before Boost allocates
    BOOST_TEST_INFO("allocation " << n << " failed");
    BOOST_REQUIRE_EQUAL(left, 0);
    if (none_failed) {
      BOOST_REQUIRE(read_ok);
      break;
    }
  }
}
} // namespace

BOOST_AUTO_TEST_CASE(packet_reader_frees_header_once_on_bad_alloc)
{
  const std::string request = "POST /RPC2 HTTP/1.1\r\nHost: localhost\r\n"
                              "Content-Length: 4\r\n\r\nbody";
  const std::string response = "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nbody";

  fail_each_allocation([&](iqxmlrpc::http::Packet_reader& reader) {
    return reader.read_request(request) != nullptr;
  });
  fail_each_allocation([&](iqxmlrpc::http::Packet_reader& reader) {
    return reader.read_response(response, false) != nullptr;
  });
  // The header alone, as an HTTPS client reads a proxy's CONNECT answer.
  fail_each_allocation([&](iqxmlrpc::http::Packet_reader& reader) {
    return reader.read_response(response, true) != nullptr;
  });
}

namespace {
void size_of(iqxmlrpc::Method*, const iqxmlrpc::Param_list& params, iqxmlrpc::Value& result)
{
  result = static_cast<int>(params.at(0).get_string().size());
}

void text_of_size(iqxmlrpc::Method*, const iqxmlrpc::Param_list& params, iqxmlrpc::Value& result)
{
  result = std::string(static_cast<size_t>(params.at(0).get_int()), 'a');
}

// Runs the server on a thread. Stops it and waits for the thread, also
// when a call throws.
class Running_server {
public:
  explicit Running_server(iqxmlrpc::Server& server):
    server_(server), thread_([this] { work(); }) {}
  ~Running_server()
  {
    server_.set_exit_flag();
    server_.interrupt();
    thread_.join();
  }

  Running_server(const Running_server&) = delete;
  Running_server& operator=(const Running_server&) = delete;

  // work() opens the listening socket, so a client that connects right
  // after the thread starts may be refused. Retries for 2 s.
  static void wait_until_listening(const iqnet::Inet_addr& addr)
  {
    for (int attempt = 0; ; ++attempt) {
      iqnet::Socket probe;
      try {
        probe.connect(addr);
        probe.close();
        return;
      } catch (const iqnet::network_error&) {
        probe.close();
        if (attempt == 200)
          throw;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }

private:
  void work()
  {
    // An exception that leaves the thread would end the test program
    // without a word. The calls then fail with a network error.
    try {
      server_.work();
    } catch (const std::exception& e) {
      (void)std::fprintf(stderr, "server thread: %s\n", e.what());
    }
  }

  iqxmlrpc::Server& server_;
  std::thread thread_;
};

// The bytes in use above start, once they are below most_held, or after
// two seconds. The client can have the whole reply before the server's
// last send() returns, so the server may still free memory.
long long held_after_call(long long start, long long most_held)
{
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (live_bytes - start >= most_held && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  return live_bytes - start;
}

// A keep-alive connection waits for the next call with the buffer of the
// last message it sent: the client's request, the server's response. The
// buffer must not keep its block, or each idle connection holds a block
// the size of a message it sent. The first call sends 1 MiB from the
// client, the second 1 MiB from the server.
template <class Server, class Connection>
void check_idle_connections_free_sent_messages(const char* transport, int port)
{
  const long long most_held = string_size / 8;
  const iqnet::Inet_addr addr("127.0.0.1", port);
  iqxmlrpc::Serial_executor_factory executor_factory;
  Server server(addr, &executor_factory);
  iqxmlrpc::register_method(server, "size_of", size_of);
  iqxmlrpc::register_method(server, "text_of_size", text_of_size);
  Running_server running(server);
  Running_server::wait_until_listening(addr);

  // The numbers are checked after the calls, so that memory Boost.Test
  // keeps from a check is not counted as held by the connections.
  bool call_ok[2] = {};
  long long held[2] = {};
  {
    iqxmlrpc::Client<Connection> client(addr);
    client.set_keep_alive(true);
    // The first calls make the connection, its read buffers, and the
    // statics that stay in use.
    client.execute("size_of", iqxmlrpc::Value("a"));
    client.execute("text_of_size", iqxmlrpc::Value(1));

    const long long start = live_bytes;
    call_ok[0] = client.execute("size_of", iqxmlrpc::Value(big_string)).value().get_int()
                 == string_size;
    held[0] = held_after_call(start, most_held);
    call_ok[1] = client.execute("text_of_size", iqxmlrpc::Value(static_cast<int>(string_size)))
                 .value().get_string() == big_string;
    held[1] = held_after_call(start, most_held);
  }

  const char* sender[2] = {"the client", "the server"};
  for (int call = 0; call < 2; ++call) {
    BOOST_TEST_MESSAGE(transport << ": " << held[call] << " bytes held after "
                       << sender[call] << " sent 1 MiB");
    BOOST_TEST_CONTEXT(transport << ", " << sender[call] << " sent 1 MiB") {
      BOOST_CHECK(call_ok[call]);
      BOOST_CHECK_LT(held[call], most_held);
    }
  }
}

// Sets the global SSL context, and removes it and its files at the end.
class Test_ssl_context {
public:
  Test_ssl_context():
    saved_(iqnet::ssl::ctx), files_(iqxmlrpc_test::create_temp_cert_files())
  {
    try {
      iqnet::ssl::ctx = iqnet::ssl::Ctx::client_server(files_.first, files_.second);
    } catch (...) {
      remove_files();
      throw;
    }
  }
  ~Test_ssl_context()
  {
    delete iqnet::ssl::ctx;
    iqnet::ssl::ctx = saved_;
    remove_files();
  }

  Test_ssl_context(const Test_ssl_context&) = delete;
  Test_ssl_context& operator=(const Test_ssl_context&) = delete;

private:
  void remove_files()
  {
    (void)std::remove(files_.first.c_str());
    (void)std::remove(files_.second.c_str());
  }

  iqnet::ssl::Ctx* saved_;
  std::pair<std::string, std::string> files_;
};
} // namespace

BOOST_AUTO_TEST_CASE(idle_http_connections_free_sent_messages)
{
  check_idle_connections_free_sent_messages<iqxmlrpc::Http_server, iqxmlrpc::Http_client_connection>(
    "HTTP", iqxmlrpc_test::PARSE_MEMORY_TEST_PORT);
}

BOOST_AUTO_TEST_CASE(idle_https_connections_free_sent_messages)
{
  Test_ssl_context ssl_context;
  check_idle_connections_free_sent_messages<iqxmlrpc::Https_server, iqxmlrpc::Https_client_connection>(
    "HTTPS", iqxmlrpc_test::PARSE_MEMORY_TEST_PORT + 1);
}

// vim:ts=2:sw=2:et
