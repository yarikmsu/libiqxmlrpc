//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011-2026 Anton Dedov
//
//  Integration tests: Client operations

#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

#include <sys/socket.h>
#include <unistd.h>

#include <boost/test/unit_test.hpp>

#include "libiqxmlrpc/client_opts.h"
#include "libiqxmlrpc/libiqxmlrpc.h"
#include "libiqxmlrpc/http_server.h"
#include "libiqxmlrpc/http_client.h"
#include "libiqxmlrpc/http_errors.h"
#include "libiqxmlrpc/parse_depth.h"

#include "methods.h"
#include "test_common.h"

using namespace iqxmlrpc;
using namespace iqnet;
using namespace iqxmlrpc_test;

// Port allocation per test suite (each test gets a unique port):
//   client_tests:                       50-53
//   parse_depth_tests:                  54-55
//   client_response_size_limit_tests:   60-69

//=============================================================================
// Client Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(client_tests)

BOOST_FIXTURE_TEST_CASE(client_execute_single, IntegrationFixture)
{
  start_server(1, 50);
  auto client = create_client();

  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");
}

BOOST_FIXTURE_TEST_CASE(client_multiple_params, IntegrationFixture)
{
  start_server(1, 51);
  auto client = create_client();

  Param_list params;
  params.emplace_back("a");
  params.emplace_back("b");
  params.emplace_back("c");

  Response r = client->execute("trace", params);
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "abc");
}

BOOST_FIXTURE_TEST_CASE(client_struct_value, IntegrationFixture)
{
  start_server(1, 52);
  auto client = create_client();

  Struct s;
  s.insert("key1", Value("value1"));
  s.insert("key2", Value(42));

  Response r = client->execute("echo", Value(s));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK(r.value().is_struct());
  BOOST_CHECK_EQUAL(r.value()["key1"].get_string(), "value1");
  BOOST_CHECK_EQUAL(r.value()["key2"].get_int(), 42);
}

BOOST_FIXTURE_TEST_CASE(client_array_value, IntegrationFixture)
{
  start_server(1, 53);
  auto client = create_client();

  Array a;
  a.push_back(Value(1));
  a.push_back(Value(2));
  a.push_back(Value(3));

  Response r = client->execute("echo", Value(a));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK(r.value().is_array());
  BOOST_CHECK_EQUAL(r.value().size(), 3u);
  BOOST_CHECK_EQUAL(r.value()[0].get_int(), 1);
}

// The client's socket is non-blocking, and a read that fills the read
// buffer does not mean that more bytes are waiting. Here exactly the first
// 64 KiB of the response wait in the socket when the client starts to
// read, and the rest comes 100 ms later. A client that reads again at once
// gets EAGAIN, and threw "Socket::recv: Resource temporarily unavailable".
BOOST_AUTO_TEST_CASE(client_waits_after_read_that_fills_buffer)
{
  const std::string text(100000, 'a');
  const std::string body = "<methodResponse><params><param><value><string>" + text
                           + "</string></value></param></params></methodResponse>";
  const std::string wire = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: "
                           + std::to_string(body.size()) + "\r\n\r\n" + body;
  const size_t first_part = 65536;  // the size of the client's read buffer

  int sv[2] = { -1, -1 };
  BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
  const int client_fd = sv[0];  // the connection closes it
  const int server_fd = sv[1];
  // Room for the first part, so that it is sent before the client reads.
  const int buf_size = 1 << 20;
  (void)::setsockopt(server_fd, SOL_SOCKET, SO_SNDBUF, &buf_size, sizeof(buf_size));
  (void)::setsockopt(client_fd, SOL_SOCKET, SO_RCVBUF, &buf_size, sizeof(buf_size));
  // When the client fails early, the thread sends to a socket shut down
  // below. That must fail the send, not stop the test program with SIGPIPE.
#ifdef MSG_NOSIGNAL
  const int send_flags = MSG_NOSIGNAL;
#else
  const int send_flags = 0;
  const int on = 1;
  (void)::setsockopt(server_fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
  const ssize_t sent = ::send(server_fd, wire.data(), first_part, send_flags | MSG_DONTWAIT);

  Client_options opts(Inet_addr("127.0.0.1", 0), "/RPC", "localhost");
  opts.set_timeout(5);  // a lost response fails the test instead of hanging it
  std::string error;
  size_t received = 0;
  {
    Http_client_connection conn(Socket(client_fd, Inet_addr("127.0.0.1", 0)), true);
    conn.set_options(opts);
    std::thread server([&] {
      std::string request;
      char buf[4096];
      while (request.find("</methodCall>") == std::string::npos) {
        const ssize_t n = ::recv(server_fd, buf, sizeof(buf), 0);
        if (n <= 0)
          return;
        request.append(buf, static_cast<size_t>(n));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      (void)::send(server_fd, wire.data() + first_part, wire.size() - first_part, send_flags);
    });
    try {
      if (sent == static_cast<ssize_t>(first_part))
        received = conn.process_session(Request("m", Param_list())).value().get_string().size();
    } catch (const std::exception& e) {
      error = e.what();
    }
    ::shutdown(client_fd, SHUT_RDWR);  // ends the thread's recv() if no request came
    server.join();
  }
  ::close(server_fd);

  BOOST_REQUIRE_EQUAL(sent, static_cast<ssize_t>(first_part));
  BOOST_CHECK_EQUAL(error, "");
  BOOST_CHECK_EQUAL(received, text.size());
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Client Response Size Limit Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(client_response_size_limit_tests)

BOOST_FIXTURE_TEST_CASE(max_response_size_default_unlimited, IntegrationFixture)
{
  // Default behavior: no limit, large responses accepted
  start_server(1, 60);
  auto client = create_client();

  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 0u);

  // Echo a reasonably large string - should work with default (unlimited)
  std::string large_str(500, 'A');
  Response r = client->execute("echo", Value(large_str));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), large_str);
}

BOOST_FIXTURE_TEST_CASE(max_response_size_enforcement, IntegrationFixture)
{
  // Set a tiny limit - the XML-RPC response envelope alone exceeds it
  start_server(1, 61);
  auto client = create_client();

  client->set_max_response_sz(10);  // 10 bytes is way too small for any XML-RPC response
  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 10u);

  BOOST_CHECK_THROW(
      client->execute("echo", Value("hello")),
      http::Response_too_large);
}

BOOST_FIXTURE_TEST_CASE(max_response_size_allows_small_responses, IntegrationFixture)
{
  // A generous limit should allow normal responses
  start_server(1, 62);
  auto client = create_client();

  // XML-RPC response for "hello" is ~200 bytes. Set limit to 4KB.
  client->set_max_response_sz(4096);

  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");
}

BOOST_FIXTURE_TEST_CASE(max_response_size_setter_getter, IntegrationFixture)
{
  start_server(1, 63);
  auto client = create_client();

  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 0u);

  client->set_max_response_sz(1024);
  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 1024u);

  client->set_max_response_sz(0);
  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 0u);
}

BOOST_FIXTURE_TEST_CASE(max_response_size_recovery_after_error, IntegrationFixture)
{
  // After Response_too_large, a new request with a larger limit should succeed
  start_server(1, 64);
  auto client = create_client();

  client->set_max_response_sz(10);
  BOOST_CHECK_THROW(
      client->execute("echo", Value("hello")),
      http::Response_too_large);

  // Increase limit and retry
  client->set_max_response_sz(4096);
  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");
}

BOOST_FIXTURE_TEST_CASE(max_response_size_keepalive_recovery, IntegrationFixture)
{
  // With keep-alive, a Response_too_large must invalidate the cached
  // connection so the next request starts on a clean socket/reader.
  start_server(1, 65);
  auto client = create_client();
  client->set_keep_alive(true);

  client->set_max_response_sz(10);
  BOOST_CHECK_THROW(
      client->execute("echo", Value("hello")),
      http::Response_too_large);

  // Increase limit and retry on the same client (keep-alive)
  client->set_max_response_sz(4096);
  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");
}

BOOST_FIXTURE_TEST_CASE(max_response_size_reset_to_unlimited, IntegrationFixture)
{
  // Transition from a restrictive limit to unlimited (0) and verify
  // that large responses succeed again.
  start_server(1, 67);
  auto client = create_client();

  client->set_max_response_sz(10);
  BOOST_CHECK_THROW(
      client->execute("echo", Value("hello")),
      http::Response_too_large);

  // Reset to unlimited
  client->set_max_response_sz(0);
  BOOST_CHECK_EQUAL(client->get_max_response_sz(), 0u);

  std::string large_str(500, 'Z');
  Response r = client->execute("echo", Value(large_str));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), large_str);
}

BOOST_FIXTURE_TEST_CASE(max_response_size_tightened_between_requests, IntegrationFixture)
{
  // Verify that reducing the limit between successful requests takes
  // effect on the next request (confirms per-read re-application).
  start_server(1, 68);
  auto client = create_client();

  // First request succeeds with generous limit
  client->set_max_response_sz(4096);
  Response r = client->execute("echo", Value("hello"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hello");

  // Tighten limit — next request should fail
  client->set_max_response_sz(10);
  BOOST_CHECK_THROW(
      client->execute("echo", Value("hello")),
      http::Response_too_large);
}

BOOST_FIXTURE_TEST_CASE(max_response_size_keepalive_success_reuses_connection, IntegrationFixture)
{
  // Verify that successful keep-alive requests reuse the connection,
  // and the response size limit does not interfere with normal reuse.
  start_server(1, 66);
  auto client = create_client();
  client->set_keep_alive(true);
  client->set_max_response_sz(4096);

  // First request
  Response r1 = client->execute("echo", Value("first"));
  BOOST_CHECK(!r1.is_fault());
  BOOST_CHECK_EQUAL(r1.value().get_string(), "first");

  // Second request on the same kept-alive connection
  Response r2 = client->execute("echo", Value("second"));
  BOOST_CHECK(!r2.is_fault());
  BOOST_CHECK_EQUAL(r2.value().get_string(), "second");
}

BOOST_FIXTURE_TEST_CASE(set_keepalive_false_clears_cached_connection, IntegrationFixture)
{
  // Exercises client.cc:135 — set_keep_alive(false) must drop the
  // cached connection immediately so the next request opens a fresh
  // socket rather than reusing stale state.
  start_server(1, 69);
  auto client = create_client();
  client->set_keep_alive(true);

  // First request creates and caches a connection
  Response r1 = client->execute("echo", Value("first"));
  BOOST_CHECK(!r1.is_fault());
  BOOST_CHECK_EQUAL(r1.value().get_string(), "first");

  // Transition to non-keep-alive while cached connection exists
  client->set_keep_alive(false);

  // Second request should succeed on a fresh connection
  Response r2 = client->execute("echo", Value("second"));
  BOOST_CHECK(!r2.is_fault());
  BOOST_CHECK_EQUAL(r2.value().get_string(), "second");
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// XML Parse Depth Tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(parse_depth_tests)

namespace {

// An int inside n nested arrays. In a request or a response the int is at
// XML depth 4 + 3n, so 12 levels give 40: over the default of 32.
Value nested_arrays(int levels)
{
  Value v(42);
  for (int i = 0; i < levels; ++i) {
    Array a;
    a.push_back(v);
    v = Value(a);
  }
  return v;
}

int nesting_levels(const Value& v)
{
  int levels = 0;
  const Value* p = &v;
  while (p->is_array()) {
    p = &(*p)[0];
    ++levels;
  }
  return levels;
}

} // anonymous namespace

BOOST_FIXTURE_TEST_CASE(server_rejects_deep_request_by_default, IntegrationFixture)
{
  start_server(1, 54);
  auto client = create_client();

  BOOST_CHECK_EQUAL(server().get_max_parse_depth(), DEFAULT_MAX_PARSE_DEPTH);
  Response r = client->execute("echo", nested_arrays(12));
  BOOST_CHECK(r.is_fault());
  BOOST_CHECK_EQUAL(r.fault_code(), -32700);

  // A value out of range throws and keeps the old one.
  BOOST_CHECK_THROW(server().set_max_parse_depth(MIN_PARSE_DEPTH_LIMIT - 1),
                    std::invalid_argument);
  BOOST_CHECK_THROW(server().set_max_parse_depth(MAX_PARSE_DEPTH_LIMIT + 1),
                    std::invalid_argument);
  BOOST_CHECK_EQUAL(server().get_max_parse_depth(), DEFAULT_MAX_PARSE_DEPTH);
}

BOOST_FIXTURE_TEST_CASE(configured_depth_on_server_and_client, IntegrationFixture)
{
  start_server(1, 55);
  server().set_max_parse_depth(64);
  BOOST_CHECK_EQUAL(server().get_max_parse_depth(), 64);
  auto client = create_client();

  // The server now accepts the request, but the client still rejects
  // the equally deep response.
  BOOST_CHECK_EQUAL(client->get_max_parse_depth(), DEFAULT_MAX_PARSE_DEPTH);
  BOOST_CHECK_THROW(client->execute("echo", nested_arrays(12)), Parse_depth_error);

  client->set_max_parse_depth(64);
  BOOST_CHECK_EQUAL(client->get_max_parse_depth(), 64);
  Response r = client->execute("echo", nested_arrays(12));
  BOOST_REQUIRE(!r.is_fault());
  BOOST_CHECK_EQUAL(nesting_levels(r.value()), 12);
}

BOOST_AUTO_TEST_SUITE_END()
