//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011-2026 Anton Dedov
//
//  Integration tests: SSL/TLS and HTTPS

#include <boost/test/unit_test.hpp>

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <memory>
#include <netinet/in.h>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>

#include "libiqxmlrpc/libiqxmlrpc.h"
#include "libiqxmlrpc/client_opts.h"
#include "libiqxmlrpc/https_server.h"
#include "libiqxmlrpc/https_client.h"
#include "libiqxmlrpc/ssl_connection.h"
#include "libiqxmlrpc/ssl_lib.h"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "methods.h"
#include "test_common.h"
#include "test_integration_common.h"

using namespace iqxmlrpc;
using namespace iqnet;
using namespace iqxmlrpc_test;

//=============================================================================
// SSL Tests
//=============================================================================

// Embedded certificates, HttpsIntegrationFixture, TrackingVerifier,
// create_temp_cert_files(), and ssl_certs_available() are now provided
// by test_integration_common.h

BOOST_AUTO_TEST_SUITE(ssl_tests)

// Test SSL context with client-only mode (no certificates needed)
// This covers SSL_get_ex_new_index() in init_library() (ssl_lib.cc)
BOOST_AUTO_TEST_CASE(ssl_client_only_context)
{
  // client_only() doesn't require certificates
  // This still triggers init_library() which calls SSL_get_ex_new_index()
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  BOOST_REQUIRE(guard.get() != nullptr);
  BOOST_REQUIRE(guard->context() != nullptr);
}

// Test that legacy TLS versions (1.0, 1.1) are disabled
// Only TLS 1.2+ should be allowed for security compliance
BOOST_AUTO_TEST_CASE(ssl_disables_legacy_tls_versions)
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  // Check minimum protocol version is TLS 1.2 (requires OpenSSL 1.1.0+)
  int min_version = SSL_CTX_get_min_proto_version(guard->context());
  BOOST_CHECK_GE(min_version, TLS1_2_VERSION);
}

// Test SSL context creation with certificates
BOOST_AUTO_TEST_CASE(ssl_context_creation)
{
  SKIP_IF_NO_CERTS();

  SslContextGuard guard(iqnet::ssl::Ctx::client_server(
    "../tests/data/cert.pem",
    "../tests/data/pk.pem"));

  BOOST_REQUIRE(guard.get() != nullptr);
  BOOST_REQUIRE(guard->context() != nullptr);
}

// Test SSL context with server-only mode
BOOST_AUTO_TEST_CASE(ssl_server_only_context)
{
  SKIP_IF_NO_CERTS();

  SslContextGuard guard(iqnet::ssl::Ctx::server_only(
    "../tests/data/cert.pem",
    "../tests/data/pk.pem"));

  BOOST_REQUIRE(guard.get() != nullptr);
  BOOST_REQUIRE(guard->context() != nullptr);
}

// Test ConnectionVerifier setup - covers iqxmlrpc_SSL_verify() callback
// and SSL_set_ex_data() in prepare_verify() (ssl_lib.cc)
BOOST_AUTO_TEST_CASE(ssl_verifier_setup)
{
  SKIP_IF_NO_CERTS();

  SslContextGuard guard(iqnet::ssl::Ctx::client_server(
    "../tests/data/cert.pem",
    "../tests/data/pk.pem"));

  // Set up client verification - this covers verify_client() method
  TrackingVerifier verifier;
  guard->verify_client(OPTIONAL_CLIENT_CERT, &verifier);

  // Set up server verification
  TrackingVerifier server_verifier;
  guard->verify_server(&server_verifier);
}

// Test SSL exception types (no certificates needed)
BOOST_AUTO_TEST_CASE(ssl_exception_types)
{
  // Test ssl::not_initialized exception
  iqnet::ssl::not_initialized not_init;
  BOOST_CHECK(std::strstr(not_init.what(), "not initialized") != nullptr);

  // Test ssl::connection_close exception
  iqnet::ssl::connection_close close_clean(true);
  BOOST_CHECK(close_clean.is_clean());
  BOOST_CHECK(close_clean.what() != nullptr && close_clean.what()[0] != '\0');

  iqnet::ssl::connection_close close_unclean(false);
  BOOST_CHECK(!close_unclean.is_clean());
  BOOST_CHECK(close_unclean.what() != nullptr && close_unclean.what()[0] != '\0');
}

// Test basic HTTPS client/server communication (without custom verifier)
BOOST_FIXTURE_TEST_CASE(https_basic_communication, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(200);
  auto client = create_client();

  Response r = client->execute("echo", Value("https test"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "https test");
}

// Test that TLS handshake invokes verifier callback
// This test actually performs a TLS handshake and covers:
// - iqxmlrpc_SSL_verify() callback (ssl_lib.cc)
// - SSL_set_ex_data() in prepare_verify() (ssl_lib.cc)
BOOST_FIXTURE_TEST_CASE(https_handshake_triggers_verify, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  TrackingVerifier client_verifier;
  get_context()->verify_server(&client_verifier);

  start_server(201);
  auto client = create_client();

  Response r = client->execute("echo", Value("handshake test"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "handshake test");
  // Verify the callback was actually invoked during TLS handshake
  BOOST_CHECK_GT(client_verifier.get_call_count(), 0);
}

// Test that cert_finger_sha256 produces valid fingerprints during verification
// This validates the null check in cert_finger_sha256() (ssl_lib.cc)
BOOST_FIXTURE_TEST_CASE(ssl_cert_fingerprint_valid, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  FingerprintVerifier client_verifier;
  get_context()->verify_server(&client_verifier);

  start_server(202);
  auto client = create_client();

  Response r = client->execute("echo", Value("fingerprint_test"));
  BOOST_CHECK(!r.is_fault());

  // Verify the callback was invoked
  BOOST_CHECK_GT(client_verifier.get_call_count(), 0);

  // Verify fingerprint is non-empty
  // SHA256 = 32 bytes = 64 hex characters (zero-padded %02x format)
  std::string fp = client_verifier.fingerprint();
  BOOST_CHECK(!fp.empty());
  BOOST_CHECK_EQUAL(fp.length(), 64u);
}

// Test that fingerprint function handles multiple HTTPS requests correctly
BOOST_FIXTURE_TEST_CASE(ssl_cert_fingerprint_stability, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(203);

  // Make multiple HTTPS requests to exercise certificate verification
  for (int i = 0; i < 3; ++i) {
    auto client = create_client();
    Response r = client->execute("echo", Value(i));
    BOOST_CHECK(!r.is_fault());
    BOOST_CHECK_EQUAL(r.value().get_int(), i);
  }
}

// Note: The https_proxy_ssl_factory_* tests in coverage_improvement_tests provide
// good coverage of the tunnel code path (https_client.cc) using inline proxy
// patterns with SslFactoryTestProxyGuard from test_integration_common.h.

// Test verify_client() with require_certificate=true
// Covers verify_client() and the require_client_cert branch in prepare_verify() (ssl_lib.cc)
BOOST_FIXTURE_TEST_CASE(ssl_verify_client_required, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Set up server to require client certificates - covers verify_client()
  TrackingVerifier server_verifier;
  get_context()->verify_client(REQUIRE_CLIENT_CERT, &server_verifier);

  start_server(211);

  // Attempt connection without client certificate
  // This triggers prepare_verify() with server=true and require_client_cert=true
  auto client = create_client();

  // Connection behavior varies by OpenSSL version/configuration.
  // Key verification: the verify_client() API was exercised (code path covered).
  bool connection_failed = false;
  try {
    client->execute("echo", Value("test"));
  } catch (const std::exception&) {
    connection_failed = true;
  }

  // Verify the test exercised meaningful code - at least one of:
  // - Connection failed (verifier rejected), or
  // - Server verifier was invoked during handshake
  BOOST_CHECK(connection_failed || server_verifier.get_call_count() > 0);
}

// Test load_verify_locations() with CA file
BOOST_AUTO_TEST_CASE(ssl_load_verify_locations)
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  // Test with both parameters empty (should return false — both-empty guard)
  bool result_empty = guard->load_verify_locations("", "");
  BOOST_CHECK(!result_empty);

  // Test loading from a certificate file (using test cert as CA)
  if (ssl_certs_available()) {
    bool result = guard->load_verify_locations("../tests/data/cert.pem", "");
    BOOST_CHECK(result);
  }
}

// Test use_default_verify_paths()
BOOST_AUTO_TEST_CASE(ssl_use_default_verify_paths)
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  // Call use_default_verify_paths() - result is system-dependent
  // Just verify the call doesn't crash
  guard->use_default_verify_paths();
}

// Test hostname verification setup — covers set_hostname_verification()
// and set_expected_hostname() (ssl_lib.cc)
// Note: Actual hostname verification during connection is tested in
// https_hostname_verification integration test
BOOST_AUTO_TEST_CASE(ssl_hostname_verification_setup)
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  // Test API calls work without crashing
  guard->set_hostname_verification(true);
  guard->set_expected_hostname("example.com");
  guard->set_hostname_verification(false);
}

// Test hostname_verification_enabled() accessor returns correct state
BOOST_AUTO_TEST_CASE(ssl_hostname_verification_enabled_accessor)
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  // Default is enabled (security-first default)
  BOOST_CHECK(guard->hostname_verification_enabled());

  guard->set_hostname_verification(false);
  BOOST_CHECK(!guard->hostname_verification_enabled());
}

// Verifier that respects OpenSSL's verification result.
// Unlike TrackingVerifier (which accepts all), this returns preverified_ok
// so that hostname mismatches cause actual TLS failures. It also counts the
// failures by cause, so tests can tell a hostname mismatch from any other
// verification error (an untrusted or not yet valid certificate, say).
class StrictVerifier : public iqnet::ssl::ConnectionVerifier {
  mutable std::atomic<int> call_count_{0};
  mutable std::atomic<int> hostname_mismatches_{0};
  mutable std::atomic<int> other_errors_{0};

  int do_verify(bool preverified_ok, X509_STORE_CTX* ctx) const override {
    ++call_count_;
    if (!preverified_ok) {
      if (X509_STORE_CTX_get_error(ctx) == X509_V_ERR_HOSTNAME_MISMATCH)
        ++hostname_mismatches_;
      else
        ++other_errors_;
    }
    return preverified_ok ? 1 : 0;
  }

public:
  int get_call_count() const { return call_count_.load(); }
  int hostname_mismatches() const { return hostname_mismatches_.load(); }
  int other_errors() const { return other_errors_.load(); }
};

// Integration test: hostname verification using per-connection API (thread-safe)
BOOST_FIXTURE_TEST_CASE(https_hostname_verification, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Enable hostname verification at Ctx level (verification flag)
  get_context()->set_hostname_verification(true);

  // Trust the test certificate and enforce the verification result. Without
  // a verifier the handshake ignores it, and a mismatch would pass unseen.
  BOOST_REQUIRE(get_context()->load_verify_locations(temp_cert_path_));
  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(210);
  auto client = create_client();

  // Use per-connection API instead of Ctx-level set_expected_hostname()
  client->set_expected_hostname("localhost");

  // This should succeed since we're connecting to localhost
  Response r = client->execute("echo", Value("hostname test"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "hostname test");
  BOOST_CHECK_GT(strict_verifier.get_call_count(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.hostname_mismatches(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// Integration test: legacy Ctx-level hostname API still works (backward compat)
BOOST_FIXTURE_TEST_CASE(https_hostname_verification_legacy, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Use the legacy Ctx-level API
  get_context()->set_hostname_verification(true);
  get_context()->set_expected_hostname("localhost");

  // Enforce the verification result, as in https_hostname_verification
  BOOST_REQUIRE(get_context()->load_verify_locations(temp_cert_path_));
  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(212);
  auto client = create_client();

  Response r = client->execute("echo", Value("legacy hostname test"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "legacy hostname test");
  BOOST_CHECK_GT(strict_verifier.get_call_count(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.hostname_mismatches(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// Single-threaded negative test: wrong hostname must be rejected.
// This proves hostname verification actually enforces mismatches,
// independent of the concurrent test (which is noisier for CI debugging).
BOOST_FIXTURE_TEST_CASE(https_hostname_mismatch_rejected, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  get_context()->set_hostname_verification(true);
  get_context()->load_verify_locations(temp_cert_path_);

  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(214);
  auto client = create_client();

  // Set a hostname that does NOT match the cert's subjectAltName (DNS:localhost)
  client->set_expected_hostname("wrong.example.com");

  BOOST_CHECK_THROW(
    client->execute("echo", Value("should fail")),
    std::exception);

  // It must fail because of the hostname, not another verification error
  BOOST_CHECK_GT(strict_verifier.hostname_mismatches(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// Legacy Ctx-level negative test: wrong hostname via Ctx API must be rejected.
// This validates the hardened Ctx::prepare_hostname_verify() properly applies
// X509_VERIFY_PARAM_set1_host() through the legacy fallback path.
BOOST_FIXTURE_TEST_CASE(https_hostname_mismatch_rejected_legacy, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  get_context()->set_hostname_verification(true);
  get_context()->set_expected_hostname("wrong.example.com");
  get_context()->load_verify_locations(temp_cert_path_);

  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(217);
  auto client = create_client();

  // Do NOT call client->set_expected_hostname() — use legacy Ctx-level path
  BOOST_CHECK_THROW(
    client->execute("echo", Value("should fail")),
    std::exception);

  // It must fail because of the hostname, not another verification error
  BOOST_CHECK_GT(strict_verifier.hostname_mismatches(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// Concurrent test: prove per-connection hostname isolation.
// This is the core regression test for the TOCTOU race on shared SSL
// hostname state (CWE-367). See docs/SECURITY_FINDINGS_2026.md #3.
//
// Strategy: even-numbered threads use "localhost" (correct for our test cert)
// and should SUCCEED. Odd-numbered threads use "wrong.example.com" (incorrect)
// and should FAIL with a hostname mismatch. If hostnames cross-contaminate,
// an even thread could fail or an odd thread could succeed.
//
// Uses StrictVerifier (respects preverified_ok) instead of TrackingVerifier
// (accepts all). With the self-signed cert loaded as trusted CA,
// chain validation passes but hostname mismatches are enforced.
BOOST_FIXTURE_TEST_CASE(concurrent_hostname_different_clients, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  get_context()->set_hostname_verification(true);

  // Load our self-signed cert as the trusted CA so chain validation passes
  // but hostname verification is still enforced
  get_context()->load_verify_locations(temp_cert_path_);

  // StrictVerifier returns preverified_ok as-is (unlike TrackingVerifier
  // which always accepts). Combined with verify_server(), SSL_VERIFY_PEER
  // is enabled so OpenSSL enforces hostname mismatches.
  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(213);

  constexpr int NUM_THREADS = 4;
  constexpr int REQUESTS_PER_THREAD = 3;
  std::atomic<int> correct_success{0};   // even threads that succeeded (expected)
  std::atomic<int> correct_failure{0};   // odd threads that failed (expected)
  std::atomic<int> wrong_success{0};     // odd threads that succeeded (BUG!)
  std::atomic<int> wrong_failure{0};     // even threads that failed (BUG!)
  std::vector<std::thread> threads;

  for (int t = 0; t < NUM_THREADS; ++t) {
    threads.emplace_back([&, t]() {
      bool use_correct_hostname = (t % 2 == 0);
      for (int i = 0; i < REQUESTS_PER_THREAD; ++i) {
        try {
          auto client = create_client();
          client->set_expected_hostname(
            use_correct_hostname ? "localhost" : "wrong.example.com");
          client->set_keep_alive(false);

          std::string msg = "thread" + std::to_string(t) + "_req" + std::to_string(i);
          Response r = client->execute("echo", Value(msg));

          if (!r.is_fault() && r.value().get_string() == msg) {
            if (use_correct_hostname)
              ++correct_success;
            else
              ++wrong_success;  // This would indicate hostname cross-contamination
          }
        } catch (const std::exception& e) {
          if (use_correct_hostname) {
            ++wrong_failure;    // This would indicate hostname cross-contamination
            BOOST_TEST_MESSAGE("Unexpected failure for correct hostname: " << e.what());
          } else {
            ++correct_failure;
          }
        }
      }
    });
  }

  for (auto& t : threads) {
    t.join();
  }

  int even_threads = (NUM_THREADS + 1) / 2;  // threads 0, 2
  int odd_threads = NUM_THREADS / 2;          // threads 1, 3

  // Even threads ("localhost") should all succeed
  BOOST_CHECK_EQUAL(correct_success.load(), even_threads * REQUESTS_PER_THREAD);
  BOOST_CHECK_EQUAL(wrong_failure.load(), 0);

  // Odd threads ("wrong.example.com") should all fail with hostname mismatch
  BOOST_CHECK_EQUAL(correct_failure.load(), odd_threads * REQUESTS_PER_THREAD);
  BOOST_CHECK_EQUAL(wrong_success.load(), 0);

  // ...and fail because of the hostname: one mismatch per odd-thread request,
  // and no other verification error on any connection.
  BOOST_CHECK_EQUAL(strict_verifier.hostname_mismatches(), odd_threads * REQUESTS_PER_THREAD);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// Test: SNI-only path when hostname is set but verification is disabled.
// Covers the !hostname_verification_enabled() branch in
// prepare_hostname_for_connect() — SSL_set_tlsext_host_name() is called
// but X509_VERIFY_PARAM hostname check is skipped.
BOOST_FIXTURE_TEST_CASE(https_per_conn_hostname_sni_only, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Disable hostname verification at Ctx level
  get_context()->set_hostname_verification(false);

  start_server(215);
  auto client = create_client();

  // Set per-connection hostname — only SNI will be applied since
  // hostname_verification_enabled() returns false
  client->set_expected_hostname("localhost");

  Response r = client->execute("echo", Value("sni only test"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "sni only test");
}

// Negative proof: mismatched hostname with verification disabled should SUCCEED.
// The existing https_per_conn_hostname_sni_only uses "localhost" (which matches
// the cert), so it would pass even if verification were accidentally applied.
// This test uses a WRONG hostname — proving X509_VERIFY_PARAM is truly not set
// when hostname_verification_enabled() returns false.
BOOST_FIXTURE_TEST_CASE(https_per_conn_mismatched_hostname_sni_only_succeeds, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  get_context()->set_hostname_verification(false);
  get_context()->load_verify_locations(temp_cert_path_);

  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(218);
  auto client = create_client();

  // Set a WRONG hostname — but since verification is disabled, only SNI is
  // applied and the connection should succeed (cert SAN DNS:localhost, SNI=wrong)
  client->set_expected_hostname("wrong.example.com");

  Response r = client->execute("echo", Value("sni only wrong hostname"));

  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "sni only wrong hostname");
}

// Test: Proxy path exercises Https_proxy_client_connection::set_ssl_expected_hostname()
// override via Client::get_connection() → Connector::create_connection().
// Note: Only the hostname storage on the proxy object is exercised here;
// the forwarding in start_tls() is NOT reached because the CONNECT tunnel
// fails (HTTPS server rejects plain-text CONNECT data).
// https_proxy_forwards_expected_hostname covers the forwarding.
BOOST_FIXTURE_TEST_CASE(https_proxy_hostname_forwarding, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(216);
  auto client = create_client();

  // Point proxy at the HTTPS server itself (which doesn't understand
  // plain-text CONNECT requests). This exercises the code path:
  //   Client::get_connection() → proxy_ctr->set_expected_hostname()
  //   → Connector::create_connection() → c->set_ssl_expected_hostname()
  client->set_proxy(iqnet::Inet_addr("127.0.0.1", port()));
  client->set_expected_hostname("localhost");

  // The execute() fails because the HTTPS server rejects the plain-text
  // CONNECT request, but set_ssl_expected_hostname() was already called
  BOOST_CHECK_THROW(
    client->execute("echo", Value("proxy test")),
    std::exception);
}

namespace {

#ifdef MSG_NOSIGNAL
constexpr int kRelaySendFlags = MSG_NOSIGNAL;
#else
constexpr int kRelaySendFlags = 0;
#endif

bool fd_is_open(int fd)
{
  return ::fcntl(fd, F_GETFD) != -1;
}

int lowest_free_fd()
{
  const int fd = ::open("/dev/null", O_RDONLY);
  BOOST_REQUIRE(fd >= 0);
  ::close(fd);
  return fd;
}

// A minimal HTTPS proxy. It answers a CONNECT with 200, then copies bytes
// both ways between the client and the HTTPS server on target_port, so the
// TLS handshake goes through the tunnel. It serves one client at a time.
class ConnectRelay {
public:
  ConnectRelay(int listen_port, int target_port):
    target_port_(target_port),
    thread_()
  {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    BOOST_REQUIRE(listen_fd_ >= 0);
    int on = 1;
    (void)::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in addr = loopback(listen_port);
    const bool listening =
      ::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
      ::listen(listen_fd_, 4) == 0;
    // A throwing constructor gets no destructor call, so close it here.
    if (!listening)
      ::close(listen_fd_);
    BOOST_REQUIRE_MESSAGE(listening, "relay cannot listen on port " << listen_port);
    thread_ = std::thread([this] { run(); });
  }

  ~ConnectRelay()
  {
    stop_ = true;
    thread_.join();
    ::close(listen_fd_);
  }

  ConnectRelay(const ConnectRelay&) = delete;
  ConnectRelay& operator=(const ConnectRelay&) = delete;

  int connects() const { return connects_; }

private:
  static sockaddr_in loopback(int port)
  {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return addr;
  }

  static void no_sigpipe(int fd)
  {
#ifdef SO_NOSIGPIPE
    int on = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#else
    (void)fd;
#endif
  }

  static bool send_all(int fd, const char* data, size_t len)
  {
    while (len > 0) {
      const ssize_t n = ::send(fd, data, len, kRelaySendFlags);
      if (n <= 0)
        return false;
      data += n;
      len -= static_cast<size_t>(n);
    }
    return true;
  }

  // Waits up to 100 ms, so that the loops can see stop_.
  static bool readable(int fd)
  {
    pollfd p{fd, POLLIN, 0};
    return ::poll(&p, 1, 100) > 0;
  }

  void run()
  {
    while (!stop_) {
      if (!readable(listen_fd_))
        continue;
      const int client = ::accept(listen_fd_, nullptr, nullptr);
      if (client < 0)
        continue;
      no_sigpipe(client);
      serve(client);
      ::close(client);
    }
  }

  void serve(int client)
  {
    std::string head;
    char buf[4096];
    while (head.find("\r\n\r\n") == std::string::npos) {
      if (stop_)
        return;
      if (!readable(client))
        continue;
      const ssize_t n = ::recv(client, buf, sizeof(buf), 0);
      if (n <= 0)
        return;
      head.append(buf, static_cast<size_t>(n));
    }
    if (head.compare(0, 8, "CONNECT ") != 0)
      return;
    ++connects_;

    const int server = ::socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0)
      return;
    no_sigpipe(server);
    sockaddr_in addr = loopback(target_port_);
    const char ok[] = "HTTP/1.0 200 Connection established\r\n\r\n";
    if (::connect(server, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
        send_all(client, ok, sizeof(ok) - 1))
      copy_both_ways(client, server);
    ::close(server);
  }

  void copy_both_ways(int a, int b)
  {
    char buf[16384];
    pollfd fds[2] = {{a, POLLIN, 0}, {b, POLLIN, 0}};
    while (!stop_) {
      if (::poll(fds, 2, 100) <= 0)
        continue;
      for (int i = 0; i < 2; ++i) {
        if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
          continue;
        const ssize_t n = ::recv(fds[i].fd, buf, sizeof(buf), 0);
        if (n <= 0 || !send_all(fds[1 - i].fd, buf, static_cast<size_t>(n)))
          return;
      }
    }
  }

  int listen_fd_ = -1;
  int target_port_;
  std::atomic<bool> stop_{false};
  std::atomic<int> connects_{0};
  std::thread thread_;
};

} // namespace

// With keep-alive, the calls through an HTTPS proxy must share one tunnel.
// Before, the TLS connection over the tunnel lived only for one call and
// closed the socket at its end, so the next call sent CONNECT again on a
// closed descriptor. poll() then reported POLLNVAL, which the reactor does
// not handle, so the call spun at 100% CPU and never returned. The timeout
// makes such a regression fail with this test's name.
BOOST_FIXTURE_TEST_CASE(https_proxy_keep_alive_reuses_tunnel, HttpsIntegrationFixture,
                        * boost::unit_test::timeout(30))
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(227);
  ConnectRelay relay(port() + 1, port());

  auto client = create_client();
  client->set_keep_alive(true);
  client->set_timeout(5);
  client->set_proxy(iqnet::Inet_addr("127.0.0.1", port() + 1));

  for (int i = 0; i < 2; ++i) {
    Response r = client->execute("echo", Value("via proxy"));
    BOOST_CHECK_EQUAL(r.value().get_string(), "via proxy");
  }
  BOOST_CHECK_EQUAL(relay.connects(), 1);
}

// The HTTPS proxy connection must close its socket once, when it is
// destroyed. Before, the TLS connection over the tunnel closed it at the end
// of each call, and the proxy connection closed the same number again later.
// By then that number could belong to another file, which was closed.
BOOST_FIXTURE_TEST_CASE(https_proxy_closes_socket_once, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(229);
  ConnectRelay relay(port() + 1, port());

  auto client = create_client();
  // Keep-alive keeps the proxy connection alive after the call.
  client->set_keep_alive(true);
  client->set_timeout(5);
  client->set_proxy(iqnet::Inet_addr("127.0.0.1", port() + 1));

  // The client socket gets the lowest free number.
  const int client_fd = lowest_free_fd();
  Response r = client->execute("echo", Value("via proxy"));
  BOOST_CHECK_EQUAL(r.value().get_string(), "via proxy");

  // If the call has already closed the client socket, this file gets its number.
  const int other_fd = ::open("/dev/null", O_RDONLY);
  BOOST_REQUIRE(other_fd >= 0);

  client.reset();

  BOOST_CHECK_MESSAGE(fd_is_open(other_fd), "an unrelated descriptor was closed");
  ::close(other_fd);
  BOOST_CHECK_MESSAGE(!fd_is_open(client_fd), "the client socket was not closed");
}

// A failed TLS setup over the tunnel closes the socket (the TLS connection
// owned it). A later call on the same proxy connection must throw at once.
// Before, it sent CONNECT on descriptor -1, which poll() ignores: the call
// waited for the whole timeout, or forever with a negative timeout.
BOOST_FIXTURE_TEST_CASE(https_proxy_call_after_failed_tls_setup_throws, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  start_server(233);
  ConnectRelay relay(port() + 1, port());

  Socket sock;
  sock.connect(Inet_addr("127.0.0.1", port() + 1));
  Client_options opts(Inet_addr("127.0.0.1", port()), "/RPC", "");
  opts.set_timeout(2);

  // conn owns the socket from here.
  Https_proxy_client_connection conn(sock, false);
  conn.set_options(opts);
  // SNI allows at most 255 bytes, so post_connect() fails.
  conn.set_ssl_expected_hostname(std::string(256, 'a'));

  const Request req("echo", Param_list());
  BOOST_CHECK_THROW(conn.process_session(req), iqnet::ssl::exception);
  BOOST_CHECK_THROW(conn.process_session(req), iqnet::network_error);
}

// The expected host name must reach the TLS connection over the tunnel.
// A name that does not match the certificate (DNS:localhost) must fail the
// call, so the test fails if start_tls() stops passing the name on.
BOOST_FIXTURE_TEST_CASE(https_proxy_forwards_expected_hostname, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  get_context()->set_hostname_verification(true);
  BOOST_REQUIRE(get_context()->load_verify_locations(temp_cert_path_));
  StrictVerifier strict_verifier;
  get_context()->verify_server(&strict_verifier);

  start_server(235);
  ConnectRelay relay(port() + 1, port());

  auto client = create_client();
  client->set_timeout(5);
  client->set_proxy(iqnet::Inet_addr("127.0.0.1", port() + 1));
  client->set_expected_hostname("wrong.example.com");

  BOOST_CHECK_THROW(client->execute("echo", Value("via proxy")), std::exception);
  BOOST_CHECK_GT(strict_verifier.hostname_mismatches(), 0);
  BOOST_CHECK_EQUAL(strict_verifier.other_errors(), 0);
}

// =============================================================================
// Client TLS Verification Tests (Finding #1: client_verified / set_verify_peer)
// =============================================================================
// Note: ssl::Connection captures the global ssl::ctx pointer at construction time.
// Integration tests require a single context that works for both server and client
// connections. Since client_verified() creates a context without cert/key (breaking
// server accept), all integration tests use a client_server context with
// set_verify_peer(true):
//   - Positive tests: also call load_verify_locations() with the test cert
//   - Negative tests: omit load_verify_locations() so chain validation fails

// client_server context + set_verify_peer(true) + load_verify_locations -> succeeds
// Tests the upgrade path where an existing context enables peer verification.
BOOST_FIXTURE_TEST_CASE(https_set_verify_peer_with_trusted_ca, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Enable peer verification and load the self-signed cert as trusted CA
  get_context()->set_verify_peer(true);
  BOOST_REQUIRE(get_context()->load_verify_locations(temp_cert_path_));

  start_server(220);
  auto client = create_client();

  Response r = client->execute("echo", Value("verified peer test"));
  BOOST_CHECK(!r.is_fault());
  BOOST_CHECK_EQUAL(r.value().get_string(), "verified peer test");
}

// set_verify_peer(true) on client_server context without loading our test CA -> fails
// The system CAs don't include our self-signed test certificate, so the
// peer certificate chain validation fails even though the context has cert/key.
BOOST_FIXTURE_TEST_CASE(https_set_verify_peer_rejects_untrusted_cert, HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  // Enable peer verification but don't load our self-signed CA
  // System CAs won't include our test certificate
  get_context()->set_verify_peer(true);

  start_server(221);
  auto client = create_client();

  BOOST_CHECK_THROW(
    client->execute("echo", Value("should fail")),
    std::exception);
}

namespace {

// Runs f, which must throw ssl::exception, and returns the exception.
template <class F>
iqnet::ssl::exception catch_ssl_exception(F f)
{
  try {
    f();
  } catch (const iqnet::ssl::exception& e) {
    return e;
  }
  BOOST_ERROR("no ssl::exception was thrown");
  return iqnet::ssl::exception("none");
}

bool contains(const char* text, const char* part)
{
  return std::string(text).find(part) != std::string::npos;
}

} // namespace

// A failed handshake must report its cause (certificate verify failed) in
// the exception, and not leave it in the caller's error queue, where the
// thread's next OpenSSL error report would show it.
BOOST_FIXTURE_TEST_CASE(https_failed_handshake_reports_cause_and_clears_queue,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  get_context()->set_verify_peer(true);

  start_server(755);
  auto client = create_client();

  ERR_clear_error();
  const iqnet::ssl::exception e =
    catch_ssl_exception([&] { client->execute("echo", Value("x")); });
  BOOST_CHECK_MESSAGE(contains(e.what(), "certificate verify failed"), e.what());
  BOOST_CHECK_NE(e.code(), 0UL);
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
}

// A failed certificate load queues more than one entry. The exception must
// name the cause, and none of the entries may stay behind.
BOOST_AUTO_TEST_CASE(failed_certificate_load_reports_cause_and_clears_queue)
{
  ERR_clear_error();
  const iqnet::ssl::exception e = catch_ssl_exception([] {
    delete iqnet::ssl::Ctx::client_server("/nonexistent/cert.pem",
                                          "/nonexistent/key.pem");
  });
  BOOST_CHECK_MESSAGE(contains(e.what(), "No such file or directory"), e.what());
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
}

// io_error and its subclasses take an SSL_get_error() code, not an OpenSSL
// error code, and must name it.
BOOST_AUTO_TEST_CASE(io_error_names_its_ssl_get_error_code)
{
  // Loads OpenSSL's error strings.
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  const iqnet::ssl::need_read nr;
  BOOST_CHECK_MESSAGE(contains(nr.what(), "SSL_ERROR_WANT_READ"), nr.what());
  BOOST_CHECK_EQUAL(nr.code(), static_cast<unsigned long>(SSL_ERROR_WANT_READ));

  const iqnet::ssl::need_write nw;
  BOOST_CHECK_MESSAGE(contains(nw.what(), "SSL_ERROR_WANT_WRITE"), nw.what());

  // io_error is public, so a caller can pass any code, not only the ones
  // that throw_io_exception() sends to it. An exact match, because one name
  // can start with another (SSL_ERROR_WANT_ASYNC, SSL_ERROR_WANT_ASYNC_JOB).
#define IQXMLRPC_SSL_CODE(code) { code, #code }
  const struct { int code; const char* name; } codes[] = {
    IQXMLRPC_SSL_CODE(SSL_ERROR_NONE),
    IQXMLRPC_SSL_CODE(SSL_ERROR_SSL),
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_READ),
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_WRITE),
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_X509_LOOKUP),
    IQXMLRPC_SSL_CODE(SSL_ERROR_SYSCALL),
    IQXMLRPC_SSL_CODE(SSL_ERROR_ZERO_RETURN),
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_CONNECT),
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_ACCEPT),
#ifdef SSL_ERROR_WANT_ASYNC
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_ASYNC),
#endif
#ifdef SSL_ERROR_WANT_ASYNC_JOB
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_ASYNC_JOB),
#endif
#ifdef SSL_ERROR_WANT_CLIENT_HELLO_CB
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_CLIENT_HELLO_CB),
#endif
#ifdef SSL_ERROR_WANT_RETRY_VERIFY
    IQXMLRPC_SSL_CODE(SSL_ERROR_WANT_RETRY_VERIFY),
#endif
  };
#undef IQXMLRPC_SSL_CODE
  for (const auto& c : codes) {
    const iqnet::ssl::io_error e(c.code);
    BOOST_CHECK_EQUAL(std::string(e.what()), std::string("SSL: ") + c.name);
    BOOST_CHECK_EQUAL(e.code(), static_cast<unsigned long>(c.code));
  }

  // An OpenSSL error code still gets its reason.
  const iqnet::ssl::exception packed(
    ERR_PACK(ERR_LIB_SSL, 0, SSL_R_CERTIFICATE_VERIFY_FAILED));
  BOOST_CHECK_MESSAGE(contains(packed.what(), "certificate verify failed"),
                      packed.what());
}

// An entry that other code left in the thread's queue must not be reported
// as the cause of a later, unrelated failure.
BOOST_AUTO_TEST_CASE(failed_certificate_load_ignores_older_error)
{
  ERR_clear_error();
  // Leave a PEM "no start line" error in the queue.
  static const char garbage[] = "not a certificate";
  BIO* bio = BIO_new_mem_buf(garbage, static_cast<int>(sizeof(garbage) - 1));
  BOOST_REQUIRE(bio);
  BOOST_CHECK(PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) == nullptr);
  BIO_free(bio);
  BOOST_REQUIRE_NE(ERR_peek_error(), 0UL);

  const iqnet::ssl::exception e = catch_ssl_exception([] {
    delete iqnet::ssl::Ctx::client_server("/nonexistent/cert.pem",
                                          "/nonexistent/key.pem");
  });
  BOOST_CHECK_MESSAGE(contains(e.what(), "No such file or directory"), e.what());
  BOOST_CHECK_MESSAGE(!contains(e.what(), "no start line"), e.what());
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
}

// =============================================================================
// Stale OpenSSL error queue regression tests
// =============================================================================
// Invariant: every SSL I/O wrapper must call ERR_clear_error() before its
// SSL_* primitive. SSL_get_error() consults the per-thread error queue in
// addition to the return value, so a stale entry (e.g. from a verify
// callback) will misclassify WANT_READ / WANT_WRITE as SSL_ERROR_SSL and
// tear the connection down mid-transfer. These tests guard that invariant.

namespace {

// Helper: poison the thread-local OpenSSL error queue with a synthetic
// non-syscall entry. ERR_LIB_USER (!= ERR_LIB_SYS) forces SSL_get_error()
// to return SSL_ERROR_SSL when the subsequent SSL_* call returns <= 0,
// regardless of the real I/O state.
void poison_openssl_error_queue()
{
  ERR_clear_error();
  BOOST_REQUIRE_EQUAL(ERR_peek_error(), 0UL);
  ERR_put_error(ERR_LIB_USER, 0, 1, __FILE__, __LINE__);
  BOOST_REQUIRE_NE(ERR_peek_error(), 0UL);
}

// Exposes the protected non-throwing wrappers and lets a test switch the
// underlying socket to non-blocking mode.
class StaleQueueSslHelper : public iqnet::ssl::Connection {
public:
  explicit StaleQueueSslHelper(const iqnet::Socket& s)
    : iqnet::ssl::Connection(s) {}

  using iqnet::ssl::Connection::try_ssl_accept_nonblock;
  using iqnet::ssl::Connection::try_ssl_read;

  void enable_nonblocking() { sock.set_non_blocking(true); }
};

// Test method: pollutes the per-thread OpenSSL error queue, then echoes.
// Under Serial_executor_factory the method runs on the reactor thread, so
// the subsequent try_ssl_write / try_ssl_read in the reactor observes the
// poisoned queue — the exact scenario the fix must survive.
void poison_and_echo_method(
  iqxmlrpc::Method*,
  const iqxmlrpc::Param_list& args,
  iqxmlrpc::Value& retval)
{
  ERR_put_error(ERR_LIB_USER, 0, 1, __FILE__, __LINE__);
  if (!args.empty()) {
    retval = args[0];
  } else {
    retval = std::string();
  }
}

// Size exceeds typical loopback SO_SNDBUF defaults; under auto-tuned
// buffers this degrades to a large-transfer smoke test.
constexpr size_t kLargePayloadSize = 512 * 1024;  // 512 KiB

void poison_and_bulk_echo_method(
  iqxmlrpc::Method*,
  const iqxmlrpc::Param_list&,
  iqxmlrpc::Value& retval)
{
  ERR_put_error(ERR_LIB_USER, 0, 1, __FILE__, __LINE__);
  retval = iqxmlrpc_test::make_indexed_payload(kLargePayloadSize);
}

} // namespace

// Deterministic reproducer for the wrapper's queue-hygiene contract.
// AF_UNIX socketpair drives SSL_accept off a real fd without needing a
// real ClientHello. With no data from the peer, SSL_accept returns -1
// and the wrapper must report WANT_READ.
BOOST_FIXTURE_TEST_CASE(ssl_try_accept_survives_stale_error_queue,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  int sv[2] = { -1, -1 };
  BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

  // RAII guards ensure the fds outlive the SSL object (which will call
  // SSL_free -> SSL_shutdown on the server-side fd during its destructor).
  // Non-copyable; move leaves the source in a neutral state to keep the
  // invariant "at most one owner ever closes the fd".
  class FdGuard {
    int fd_;
  public:
    explicit FdGuard(int fd) : fd_(fd) {}
    ~FdGuard() { if (fd_ >= 0) ::close(fd_); }
    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;
    FdGuard(FdGuard&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    FdGuard& operator=(FdGuard&&) = delete;
  };
  FdGuard server_fd_guard(sv[0]);
  FdGuard peer_fd_guard(sv[1]);

  iqnet::ssl::SslIoResult result;
  {
    iqnet::Socket server_side(sv[0], iqnet::Inet_addr("127.0.0.1", 0));
    StaleQueueSslHelper server_conn(server_side);
    server_conn.enable_nonblocking();

    poison_openssl_error_queue();

    // No ClientHello pending on the peer end -> SSL_accept returns -1 with
    // WANT_READ under a clean queue, ERROR under a poisoned queue (the bug).
    result = server_conn.try_ssl_accept_nonblock();
    // server_conn/server_side destruct here, SSL_free runs while sv[0] is
    // still open. The FdGuards then close the fds.
  }

  BOOST_CHECK_MESSAGE(
    result == iqnet::ssl::SslIoResult::WANT_READ,
    "Expected WANT_READ from try_ssl_accept_nonblock(); got "
      << static_cast<int>(result)
      << ". Stale-error-queue regression: wrapper did not call "
         "ERR_clear_error() before SSL_accept().");

  ERR_clear_error();
}

// SNI allows at most 255 bytes, so SSL_set_tlsext_host_name() fails and
// queues an OpenSSL error. The call throws an exception with its own
// text, so it must take that entry off the caller's error queue. Left
// there, it would be reported by the next code on this thread that reads
// the queue, for example ssl::exception() for an unrelated failure.
BOOST_FIXTURE_TEST_CASE(failed_sni_setup_leaves_error_queue_empty,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  start_server(754);
  const std::string too_long(256, 'a');

  // The client's own expected host name (ssl::Connection).
  {
    auto client = create_client();
    client->set_timeout(5);
    client->set_expected_hostname(too_long);
    ERR_clear_error();
    BOOST_CHECK_THROW(client->execute("echo", Value("x")), iqnet::ssl::exception);
    BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  }

  // The name shared through the context (Ctx::prepare_sni()).
  {
    get_context()->set_expected_hostname(too_long);
    auto client = create_client();
    client->set_timeout(5);
    ERR_clear_error();
    BOOST_CHECK_THROW(client->execute("echo", Value("x")), iqnet::ssl::exception);
    BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
    get_context()->set_expected_hostname("");
  }
  ERR_clear_error();
}

// End-to-end guard: a method handler that pollutes the per-thread OpenSSL
// error queue must not break subsequent SSL I/O on that thread. Under
// Serial_executor_factory the method runs inline on the reactor thread,
// so every try_ssl_read / try_ssl_write that follows must tolerate a
// dirty queue.
BOOST_FIXTURE_TEST_CASE(https_survives_method_polluting_error_queue,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  extra_registration_hook_ = [](iqxmlrpc::Server& s) {
    iqxmlrpc::register_method(s, "poison_and_echo", &poison_and_echo_method);
  };

  start_server(224);
  auto client = create_client();

  // > 1 so at least one call happens after the queue has been poisoned.
  constexpr int kKeepAliveCalls = 4;
  for (int i = 0; i < kKeepAliveCalls; ++i) {
    const std::string payload = "poisoned_" + std::to_string(i);
    iqxmlrpc::Response r =
      client->execute("poison_and_echo", iqxmlrpc::Value(payload));

    BOOST_REQUIRE_MESSAGE(!r.is_fault(),
      "call #" << i << " faulted; fault: " << r.fault_string());
    BOOST_CHECK_EQUAL(r.value().get_string(), payload);
  }
}

// Large-payload variant: drives a 512 KiB response through the reactor's
// write path under a poisoned queue. Any mid-stream truncation, padding,
// or corruption surfaces via the byte-wise content check — the production
// failure mode this test is designed to catch.
BOOST_FIXTURE_TEST_CASE(https_large_response_survives_poisoned_queue,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  extra_registration_hook_ = [](iqxmlrpc::Server& s) {
    iqxmlrpc::register_method(s, "poison_and_bulk_echo",
                              &poison_and_bulk_echo_method);
  };

  start_server(225);
  auto client = create_client();

  iqxmlrpc::Response r =
    client->execute("poison_and_bulk_echo", iqxmlrpc::Value(std::string()));

  BOOST_REQUIRE_MESSAGE(!r.is_fault(),
    "large-response call faulted; fault: " << r.fault_string());

  const std::string expected =
    iqxmlrpc_test::make_indexed_payload(kLargePayloadSize);
  const std::string& actual = r.value().get_string();
  BOOST_REQUIRE_EQUAL(actual.size(), kLargePayloadSize);
  // Full byte-wise equality — catches mid-body corruption that a size-only
  // check (or uniform-fill payload) would silently pass.
  BOOST_CHECK(actual == expected);
}

// Shutdown-with-poisoned-queue: liveness guard. A client teardown following
// a poisoning call must not leave the server in a wedged state — a second
// fresh client must still get through. This routes the server-side shutdown
// wrapper while the queue is dirty; whether phase-2 (SSL_shutdown ret==0)
// is reached depends on the client's close_notify timing and is not
// guaranteed by this test, but any server-side throw from teardown would
// cascade into the second client's failure.
BOOST_FIXTURE_TEST_CASE(https_shutdown_survives_poisoned_queue,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE_MESSAGE(setup_ssl_context(),
    "Failed to set up SSL context with embedded certificates");

  extra_registration_hook_ = [](iqxmlrpc::Server& s) {
    iqxmlrpc::register_method(s, "poison_and_echo", &poison_and_echo_method);
  };

  start_server(226);

  {
    auto client = create_client();
    // keep-alive off: the server-side connection will go through shutdown
    // right after the response is sent, on a reactor thread that just had
    // its error queue poisoned by the method handler.
    client->set_keep_alive(false);

    iqxmlrpc::Response r =
      client->execute("poison_and_echo", iqxmlrpc::Value(std::string("x")));
    BOOST_REQUIRE(!r.is_fault());
  }

  // A second call must still succeed — if the server's shutdown path
  // tripped on the poisoned queue it would have logged/thrown internally
  // and may have poisoned state visible to the next handshake.
  auto client2 = create_client();
  iqxmlrpc::Response r2 =
    client2->execute("poison_and_echo", iqxmlrpc::Value(std::string("y")));
  BOOST_REQUIRE(!r2.is_fault());
  BOOST_CHECK_EQUAL(r2.value().get_string(), "y");
}

// HTTPS variant of reactor_error_tests/client_call_on_closed_descriptor_throws.
// The TLS layer turns the EBADF into an ssl::exception, which does not
// derive from network_error.
BOOST_AUTO_TEST_CASE(https_client_call_on_closed_descriptor_throws,
                     * boost::unit_test::timeout(30))
{
  SslContextGuard guard(iqnet::ssl::Ctx::client_only());

  Socket sock;
  Client_options opts(Inet_addr("127.0.0.1", 1), "/RPC", "");
  opts.set_timeout(2);

  // conn owns the socket from here.
  Https_client_connection conn(sock, true);
  conn.set_options(opts);
  conn.post_connect();
  // Close the descriptor behind conn's back, as a bug elsewhere would.
  // Nothing opens a file before ~Connection() closes the number again.
  ::close(sock.get_handler());

  BOOST_CHECK_THROW(conn.process_session(Request("echo", Param_list())),
                    iqnet::ssl::exception);
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Closing HTTPS connections: idle timeout, and the staged close after an
// error reply
//=============================================================================

namespace {

// Ignores SIGPIPE while it lives. On Linux, a TLS write to a socket that
// the server has closed raises SIGPIPE, which would kill the test process
// instead of failing the check.
class Scoped_sigpipe_ignore {
  struct sigaction old_{};

public:
  Scoped_sigpipe_ignore()
  {
    struct sigaction ignore{};
    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    ::sigaction(SIGPIPE, &ignore, &old_);
  }
  ~Scoped_sigpipe_ignore() { ::sigaction(SIGPIPE, &old_, nullptr); }

  Scoped_sigpipe_ignore(const Scoped_sigpipe_ignore&) = delete;
  Scoped_sigpipe_ignore& operator=(const Scoped_sigpipe_ignore&) = delete;
};

// A blocking TLS client that sends raw bytes, for requests that
// Client_base cannot make. It does not verify the server. Each read waits
// at most 5 s, each write at most 20 s.
class Raw_tls_client {
  int fd_ = -1;
  SSL_CTX* ctx_ = nullptr;
  SSL* ssl_ = nullptr;

public:
  // A small receive_buffer makes the server's writes wait for this client.
  explicit Raw_tls_client(int port, int receive_buffer = 0)
  {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    BOOST_REQUIRE(fd_ >= 0);
    if (receive_buffer > 0)
      BOOST_REQUIRE_EQUAL(::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF,
                                       &receive_buffer, sizeof(receive_buffer)), 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    BOOST_REQUIRE_EQUAL(
      ::connect(fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
    timeval read_timeout{5, 0};
    BOOST_REQUIRE_EQUAL(::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO,
                                     &read_timeout, sizeof(read_timeout)), 0);
    // A server that stops reading must fail a test, not hang it. Longer
    // than the time checks in the tests, so that a write that fails by
    // timeout is not taken for a close by the server.
    timeval send_timeout{20, 0};
    BOOST_REQUIRE_EQUAL(::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO,
                                     &send_timeout, sizeof(send_timeout)), 0);
    ctx_ = SSL_CTX_new(TLS_client_method());
    BOOST_REQUIRE(ctx_);
    ssl_ = SSL_new(ctx_);
    BOOST_REQUIRE(ssl_);
    BOOST_REQUIRE_EQUAL(SSL_set_fd(ssl_, fd_), 1);
    BOOST_REQUIRE_EQUAL(SSL_connect(ssl_), 1);
  }

  ~Raw_tls_client()
  {
    SSL_free(ssl_);
    SSL_CTX_free(ctx_);
    if (fd_ >= 0)
      ::close(fd_);
  }

  Raw_tls_client(const Raw_tls_client&) = delete;
  Raw_tls_client& operator=(const Raw_tls_client&) = delete;

  void write(const std::string& data)
  {
    ERR_clear_error();
    BOOST_REQUIRE_EQUAL(SSL_write(ssl_, data.data(), static_cast<int>(data.size())),
                        static_cast<int>(data.size()));
  }

  // Writes `total` bytes in parts. Returns false when a write fails, for
  // example because the server has closed the connection.
  bool try_write(size_t total)
  {
    const std::string chunk(64 * 1024, 'x');
    for (size_t sent = 0; sent < total; sent += chunk.size()) {
      ERR_clear_error();
      if (SSL_write(ssl_, chunk.data(), static_cast<int>(chunk.size())) <= 0)
        return false;
    }
    return true;
  }

  // Reads until reading stops. ssl_error tells why: SSL_ERROR_ZERO_RETURN
  // is the server's close_notify, SSL_ERROR_WANT_READ the read timeout.
  std::string read_all(int& ssl_error)
  {
    std::string text;
    char buf[4096];
    for (;;) {
      ERR_clear_error();
      const int n = SSL_read(ssl_, buf, sizeof(buf));
      if (n <= 0) {
        ssl_error = SSL_get_error(ssl_, n);
        return text;
      }
      text.append(buf, static_cast<size_t>(n));
    }
  }

  bool read_some()
  {
    char buf[4096];
    ERR_clear_error();
    return SSL_read(ssl_, buf, sizeof(buf)) > 0;
  }

  // Closes the TCP sending side, below TLS.
  void shutdown_write() { BOOST_REQUIRE_EQUAL(::shutdown(fd_, SHUT_WR), 0); }

  void send_close_notify()
  {
    ERR_clear_error();
    BOOST_REQUIRE_GE(SSL_shutdown(ssl_), 0);
  }

  // After the server's close_notify: waits until the server closes the TCP
  // connection. A reset, or the read timeout, is not a close.
  bool wait_for_tcp_close()
  {
    char c = 0;
    return ::recv(fd_, &c, 1, 0) == 0;
  }
};

const std::string too_large_header =
  "POST /RPC2 HTTP/1.1\r\n"
  "Host: localhost\r\n"
  "Content-Type: text/xml\r\n"
  "Content-Length: 1000000\r\n"
  "\r\n";

double ms_since(std::chrono::steady_clock::time_point start)
{
  return std::chrono::duration<double, std::milli>(
    std::chrono::steady_clock::now() - start).count();
}

} // namespace

BOOST_AUTO_TEST_SUITE(https_close_tests)

// The idle timeout deleted an HTTPS connection but left it in the
// reactor, which finds connections by socket number. Each reactor pass
// then used the deleted connection, and so did the next connection that
// got the same number.
BOOST_FIXTURE_TEST_CASE(https_serves_connection_after_idle_close, HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  start_server(740);
  server_->set_idle_timeout(std::chrono::milliseconds(50));
  {
    Raw_tls_client idle_client(port());
    // The server checks idle connections about once per second, and
    // closes this one without close_notify.
    int ssl_error = 0;
    idle_client.read_all(ssl_error);
    BOOST_REQUIRE_NE(ssl_error, SSL_ERROR_WANT_READ);  // not the 5 s read timeout
  }
  // Both sockets of the first connection are closed now. The new client
  // socket takes the lower number, and the server's accept() the number
  // of the connection that the idle timeout closed.
  auto client = create_client();
  client->set_timeout(5);
  BOOST_CHECK_EQUAL(client->execute("echo", Value("second")).value().get_string(),
                    "second");
}

// When the server closes a keep-alive connection, the next call must
// fail with network_error, as over HTTP. Before, the client ended the TLS
// shutdown and removed its handler from its reactor, whose next
// handle_events() then returned false, as on a timeout: the call threw
// Client_timeout at once, and a caller that retried on network errors
// did not retry.
BOOST_FIXTURE_TEST_CASE(https_keep_alive_peer_close_is_network_error, HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  start_server(753);
  server_->set_idle_timeout(std::chrono::milliseconds(50));

  auto client = create_client();
  client->set_keep_alive(true);
  client->set_timeout(5);
  BOOST_REQUIRE_EQUAL(client->execute("echo", Value("first")).value().get_string(),
                      "first");

  // The server checks idle connections after each pass of its loop, which
  // waits up to about a second; interrupt() starts a pass at once.
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  server_->interrupt();
  std::this_thread::sleep_for(std::chrono::milliseconds(1200));

  BOOST_CHECK_THROW(client->execute("echo", Value("second")), iqnet::network_error);
  // The failed call dropped the connection, so the next one connects again.
  BOOST_CHECK_EQUAL(client->execute("echo", Value("third")).value().get_string(),
                    "third");
}

namespace {

// A TLS client whose server closes the socket after the handshake,
// without close_notify.
struct Ssl_free {
  void operator()(SSL* ssl) const { SSL_free(ssl); }
};
struct Ssl_ctx_free {
  void operator()(SSL_CTX* ctx) const { SSL_CTX_free(ctx); }
};

// Closes the descriptor when it goes out of scope.
struct Fd_holder {
  int fd = -1;
  Fd_holder() = default;
  ~Fd_holder() { if (fd >= 0) ::close(fd); }
  Fd_holder(const Fd_holder&) = delete;
  Fd_holder& operator=(const Fd_holder&) = delete;
};

// A TLS client whose server closes the socket after the handshake,
// without close_notify. The members free themselves, so a failed
// BOOST_REQUIRE in the constructor leaks nothing.
class Eof_tls_pair {
  Fd_holder client_fd_;
  std::unique_ptr<SSL_CTX, Ssl_ctx_free> client_ctx_;
  std::unique_ptr<SSL, Ssl_free> client_;

public:
  explicit Eof_tls_pair(SSL_CTX* server_ctx):
    client_fd_(), client_ctx_(SSL_CTX_new(TLS_client_method())), client_()
  {
    int sv[2] = { -1, -1 };
    BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    Fd_holder server_fd;
    server_fd.fd = sv[0];
    client_fd_.fd = sv[1];

    std::unique_ptr<SSL, Ssl_free> server(SSL_new(server_ctx));
    BOOST_REQUIRE(server && client_ctx_);
    client_.reset(SSL_new(client_ctx_.get()));
    BOOST_REQUIRE(client_);
    SSL_set_fd(server.get(), server_fd.fd);
    SSL_set_fd(client_.get(), client_fd_.fd);

    SSL* const server_ssl = server.get();
    std::thread accept_thread([server_ssl] { (void)SSL_accept(server_ssl); });
    const int connected = SSL_connect(client_.get());
    if (connected != 1)
      ::shutdown(client_fd_.fd, SHUT_RDWR);  // so that SSL_accept() returns
    accept_thread.join();
    BOOST_REQUIRE_EQUAL(connected, 1);
    // server_fd closes here, without close_notify.
  }

  Eof_tls_pair(const Eof_tls_pair&) = delete;
  Eof_tls_pair& operator=(const Eof_tls_pair&) = delete;

  SSL* ssl() const { return client_.get(); }

  int read()
  {
    char buf[64];
    ERR_clear_error();
    return SSL_read(client_.get(), buf, sizeof(buf));
  }
};

} // namespace

// An EOF without close_notify means that the peer closed the connection.
// OpenSSL 1.1 reports it as SSL_ERROR_SYSCALL with ret 0. OpenSSL 3.0 and
// later report SSL_ERROR_SSL with the reason
// SSL_R_UNEXPECTED_EOF_WHILE_READING, which the wrappers took for a TLS
// error. They must report a close on every version, and leave no entry
// in the error queue.
BOOST_FIXTURE_TEST_CASE(ssl_eof_without_close_notify_is_connection_close,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  // OpenSSL 3 sends an alert on the closed socket.
  Scoped_sigpipe_ignore no_sigpipe;
  {
    Eof_tls_pair pair(get_context()->context());
    const int ret = pair.read();
    bool clean_close = true;
    BOOST_CHECK(iqnet::ssl::check_io_result(pair.ssl(), ret, clean_close) ==
                iqnet::ssl::SslIoResult::CONNECTION_CLOSE);
    BOOST_CHECK(!clean_close);
    BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  }
  {
    Eof_tls_pair pair(get_context()->context());
    const int ret = pair.read();
    BOOST_CHECK_THROW(iqnet::ssl::throw_io_exception(pair.ssl(), ret),
                      iqnet::ssl::connection_close);
    BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  }
  ERR_clear_error();
}

namespace {

// Opens the protected shutdown step to the tests.
class Test_ssl_connection: public iqnet::ssl::Connection {
public:
  explicit Test_ssl_connection(const iqnet::Socket& s):
    iqnet::ssl::Connection(s) {}
  using iqnet::ssl::Connection::try_ssl_shutdown_nonblock;
};

// A blocking iqnet::ssl::Connection over a socket pair. After the handshake,
// the peer sends `peer_bytes` (bytes that are not TLS, if any) and then
// closes: only its sending side with `close_all` false, the whole socket
// with it true. Neither sends close_notify.
class Bad_peer_pair {
  Fd_holder server_fd_;

public:
  std::unique_ptr<Test_ssl_connection> client;

  Bad_peer_pair(SSL_CTX* server_ctx, const std::string& peer_bytes,
                bool close_all):
    server_fd_(), client()
  {
    int sv[2] = { -1, -1 };
    BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    server_fd_.fd = sv[0];
    client.reset(new Test_ssl_connection(
      iqnet::Socket(sv[1], iqnet::Inet_addr("127.0.0.1", 1))));

    const timeval timeout{5, 0};
    for (int fd : sv) {
      BOOST_REQUIRE_EQUAL(::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO,
                                       &timeout, sizeof(timeout)), 0);
      BOOST_REQUIRE_EQUAL(::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO,
                                       &timeout, sizeof(timeout)), 0);
    }

    std::unique_ptr<SSL, Ssl_free> server(SSL_new(server_ctx));
    BOOST_REQUIRE(server);
    BOOST_REQUIRE_EQUAL(SSL_set_fd(server.get(), server_fd_.fd), 1);

    SSL* const server_ssl = server.get();
    int accepted = 0;
    std::thread accept_thread([server_ssl, server_fd = sv[0], &accepted] {
      accepted = SSL_accept(server_ssl);
      if (accepted != 1)
        ::shutdown(server_fd, SHUT_RDWR);  // so that post_connect() returns
    });
    bool connected = true;
    try {
      client->post_connect();
    } catch (const std::exception&) {
      connected = false;
      ::shutdown(sv[1], SHUT_RDWR);  // so that SSL_accept() returns
    }
    accept_thread.join();
    BOOST_REQUIRE(connected);
    BOOST_REQUIRE_EQUAL(accepted, 1);

    if (!peer_bytes.empty())
      BOOST_REQUIRE_EQUAL(::send(server_fd_.fd, peer_bytes.data(),
                                 peer_bytes.size(), 0),
                          static_cast<ssize_t>(peer_bytes.size()));
    if (close_all) {
      ::close(server_fd_.fd);
      server_fd_.fd = -1;
    } else {
      ::shutdown(server_fd_.fd, SHUT_WR);
    }
    ERR_clear_error();
  }

  Bad_peer_pair(const Bad_peer_pair&) = delete;
  Bad_peer_pair& operator=(const Bad_peer_pair&) = delete;
};

const char not_tls[] = "this is not TLS\r\n";

} // namespace

// The blocking shutdown() ignores a failed second SSL_shutdown(). The
// failure must not stay in the caller's error queue.
BOOST_FIXTURE_TEST_CASE(blocking_shutdown_failure_leaves_error_queue_empty,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  Bad_peer_pair pair(get_context()->context(), not_tls, false);

  pair.client->shutdown();
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  ERR_clear_error();
}

// try_ssl_shutdown_nonblock() turns a failed second SSL_shutdown() into
// CONNECTION_CLOSE. The failure must not stay in the error queue.
BOOST_FIXTURE_TEST_CASE(nonblock_shutdown_failure_leaves_error_queue_empty,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  Bad_peer_pair pair(get_context()->context(), not_tls, false);

  BOOST_CHECK(pair.client->try_ssl_shutdown_nonblock() ==
              iqnet::ssl::SslIoResult::CONNECTION_CLOSE);
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  ERR_clear_error();
}

// A send to a peer that has closed the socket fails with
// SSL_ERROR_SYSCALL, and throw_io_exception() throws network_error. The
// failure must not stay in the error queue.
BOOST_FIXTURE_TEST_CASE(send_to_closed_peer_leaves_error_queue_empty,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  Bad_peer_pair pair(get_context()->context(), "", true);

  const std::string data(64 * 1024, 'x');
  BOOST_CHECK_THROW(
    {
      for (int i = 0; i < 16; ++i)
        pair.client->send(data.data(), data.size());
    },
    iqnet::network_error);
  BOOST_CHECK_EQUAL(ERR_peek_error(), 0UL);
  ERR_clear_error();
}

// A client that sends a body over the size limit must get the 413, not a
// reset: the server must not close while the client still sends.
BOOST_FIXTURE_TEST_CASE(https_too_large_request_gets_413_not_a_reset, HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  start_server(741);
  // Over the limit, but under twice the limit: the server drops that much
  // input after the error reply before it closes.
  server_->set_max_request_sz(768 * 1024);

  const int rounds = 10;
  int got_413 = 0;
  std::string other;
  for (int i = 0; i < rounds; ++i) {
    try {
      auto client = create_client();
      client->set_timeout(10);
      client->execute("echo", Value(std::string(1024 * 1024, 'x')));
      other = "no error";
    } catch (const http::Error_response& e) {
      if (e.response_header()->code() == 413)
        ++got_413;
      else
        other = e.what();
    } catch (const std::exception& e) {
      other = e.what();
    }
  }
  BOOST_CHECK_MESSAGE(got_413 == rounds,
    got_413 << " of " << rounds << " requests got 413; another result: " << other);
  auto client = create_client();
  client->set_timeout(5);
  BOOST_CHECK_EQUAL(client->execute("echo", Value("after")).value().get_string(), "after");
}

// After the error reply the server sends close_notify, so a client that
// reads to the end sees the end at once. The server drops the body that
// the client sends, and closes a client that never closes after the
// discard timeout, not at once.
BOOST_FIXTURE_TEST_CASE(https_error_reply_then_close_after_discard_timeout,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  start_server(742);
  server_->set_max_request_sz(10000);
  server_->set_discard_timeout(std::chrono::milliseconds(300));

  Raw_tls_client client(port());
  // The server sees the error after this point, and its discard deadline
  // is 300 ms after the error, so no close comes before 300 ms. The body
  // part is under the discard limit (twice the size limit).
  const auto start = std::chrono::steady_clock::now();
  client.write(too_large_header + std::string(8 * 1024, 'x'));
  int ssl_error = 0;
  const std::string reply = client.read_all(ssl_error);
  BOOST_CHECK_MESSAGE(reply.find("HTTP/1.1 413") == 0, "reply: " << reply);
  BOOST_CHECK_EQUAL(ssl_error, SSL_ERROR_ZERO_RETURN);

  BOOST_CHECK(client.wait_for_tcp_close());
  BOOST_CHECK_GE(ms_since(start), 300.0);
}

// When the client answers close_notify with its own, the server closes at
// once and does not wait for the discard timeout.
BOOST_FIXTURE_TEST_CASE(https_error_reply_closes_when_client_closes, HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  start_server(743);
  server_->set_max_request_sz(10000);
  server_->set_discard_timeout(std::chrono::seconds(30));

  Raw_tls_client client(port());
  client.write(too_large_header);
  int ssl_error = 0;
  const std::string reply = client.read_all(ssl_error);
  BOOST_CHECK_MESSAGE(reply.find("HTTP/1.1 413") == 0, "reply: " << reply);
  BOOST_REQUIRE_EQUAL(ssl_error, SSL_ERROR_ZERO_RETURN);

  const auto start = std::chrono::steady_clock::now();
  client.send_close_notify();
  BOOST_CHECK(client.wait_for_tcp_close());
  BOOST_CHECK_LT(ms_since(start), 2000.0);
}

// A client that keeps sending after the error reply is closed after twice
// the size limit (here the 1 MiB floor), long before the discard timeout.
BOOST_FIXTURE_TEST_CASE(https_sending_client_is_closed_after_discard_limit,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  Scoped_sigpipe_ignore no_sigpipe;
  std::ostringstream log;
  start_server(744);
  server_->set_max_request_sz(10000);
  server_->set_discard_timeout(std::chrono::seconds(30));
  server_->log_errors(&log);
  // If a check stops the test early, the fixture destroys the server
  // after log is gone; the server must not write to it then.
  struct Detach_log {
    std::unique_ptr<iqxmlrpc::Https_server>& server;
    ~Detach_log() { if (server) server->log_errors(nullptr); }
  } detach_log{server_};

  Raw_tls_client client(port());
  const auto start = std::chrono::steady_clock::now();
  client.write(too_large_header);
  // Far more than the limit, so that a write fails once the server closes.
  // A server that drops all of it keeps the connection open.
  BOOST_CHECK(!client.try_write(64 * 1024 * 1024));
  BOOST_CHECK_LT(ms_since(start), 10000.0);

  stop_server();  // so that the server thread does not write while log is read
  BOOST_CHECK_MESSAGE(log.str().find("discard limit") != std::string::npos,
                      "log: " << log.str());
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// SIGPIPE: on Linux, a write to a socket whose peer has gone away raises
// SIGPIPE, which kills a program that does not ignore it. TLS writes must
// not raise it, as plain HTTP writes do not (MSG_NOSIGNAL).
//=============================================================================

namespace {

// Lock-free, so safe in a signal handler, and read from another thread.
std::atomic<int> sigpipe_count{0};
static_assert(std::atomic<int>::is_always_lock_free, "used in a signal handler");

extern "C" void count_sigpipe(int) { sigpipe_count.fetch_add(1); }

// Counts SIGPIPE while it lives, so that a test can check for it instead of
// being killed by it.
class Scoped_sigpipe_counter {
  struct sigaction old_{};

public:
  Scoped_sigpipe_counter()
  {
    sigpipe_count = 0;
    struct sigaction count{};
    count.sa_handler = count_sigpipe;
    sigemptyset(&count.sa_mask);
    ::sigaction(SIGPIPE, &count, &old_);
  }
  ~Scoped_sigpipe_counter() { ::sigaction(SIGPIPE, &old_, nullptr); }

  Scoped_sigpipe_counter(const Scoped_sigpipe_counter&) = delete;
  Scoped_sigpipe_counter& operator=(const Scoped_sigpipe_counter&) = delete;

  int count() const { return sigpipe_count.load(); }
};

// After the peer's FIN and then its reset, Linux fails the next write
// with EPIPE, and raises SIGPIPE unless the write uses MSG_NOSIGNAL. Each
// test makes its peer do that while the library writes.
bool wait_readable(int fd)
{
  pollfd p{fd, POLLIN, 0};
  return ::poll(&p, 1, 5000) == 1;
}

void big_reply_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value& retval)
{
  retval = iqxmlrpc_test::make_indexed_payload(4 * 1024 * 1024);
}

} // namespace

BOOST_AUTO_TEST_SUITE(tls_sigpipe_tests)

// The connection's own BIO still tells OpenSSL its socket.
BOOST_FIXTURE_TEST_CASE(ssl_connection_bio_reports_its_socket, HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  struct Exposed: iqnet::ssl::Connection {
    using iqnet::ssl::Connection::Connection;
    SSL* handle() const { return ssl; }
  };
  int sv[2] = {-1, -1};
  BOOST_REQUIRE_EQUAL(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
  {
    Exposed conn(iqnet::Socket(sv[0], iqnet::Inet_addr("127.0.0.1", 0)));
    BOOST_CHECK_EQUAL(SSL_get_fd(conn.handle()), sv[0]);
  }
  ::close(sv[1]);
}

// The server writes a big reply to a client that has gone away.
BOOST_FIXTURE_TEST_CASE(https_server_write_to_gone_client_raises_no_sigpipe,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  extra_registration_hook_ = [](iqxmlrpc::Server& s) {
    iqxmlrpc::register_method(s, "big_reply", &big_reply_method);
  };
  start_server(751);
  Scoped_sigpipe_counter sigpipe;
  {
    Raw_tls_client client(port(), 4096);
    const std::string body =
      "<?xml version=\"1.0\"?><methodCall><methodName>big_reply</methodName>"
      "<params></params></methodCall>";
    client.write("POST /RPC2 HTTP/1.1\r\nHost: localhost\r\nContent-Type: text/xml\r\n"
                 "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    client.shutdown_write();
    BOOST_REQUIRE(client.read_some());
  }  // closes with unread reply data: a reset
  // Give the server time to try the rest of the reply.
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  BOOST_CHECK_EQUAL(sigpipe.count(), 0);
  BOOST_CHECK_EQUAL(create_client()->execute("echo", Value("after")).value().get_string(),
                    "after");
}

// The client writes a big request to a server that has gone away.
BOOST_FIXTURE_TEST_CASE(https_client_write_to_gone_server_raises_no_sigpipe,
                        HttpsIntegrationFixture)
{
  BOOST_REQUIRE(setup_ssl_context());
  const int port = HTTPS_FIXTURE_BASE_PORT + 750;
  const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
  BOOST_REQUIRE(listener >= 0);
  const int yes = 1;
  const int small = 4096;
  ::setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
  BOOST_REQUIRE_EQUAL(::setsockopt(listener, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small)), 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  BOOST_REQUIRE_EQUAL(::bind(listener, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
  BOOST_REQUIRE_EQUAL(::listen(listener, 1), 0);

  SSL_CTX* server_ctx = get_context()->context();
  std::atomic<bool> handshake_ok{false};
  std::thread server([listener, server_ctx, &handshake_ok] {
    const int fd = ::accept(listener, nullptr, nullptr);
    if (fd < 0)
      return;
    SSL* ssl = SSL_new(server_ctx);
    if (ssl && SSL_set_fd(ssl, fd) == 1 && SSL_accept(ssl) == 1) {
      handshake_ok = true;
      ::shutdown(fd, SHUT_WR);
      wait_readable(fd);  // the request has started
    }
    SSL_free(ssl);
    ::close(fd);  // with unread request data: a reset
  });

  Scoped_sigpipe_counter sigpipe;
  bool threw = false;
  try {
    iqxmlrpc::Client<iqxmlrpc::Https_client_connection> client(
      iqnet::Inet_addr("127.0.0.1", port));
    client.set_timeout(10);
    // Larger than Linux's largest send buffer (tcp_wmem, 4 MB), so the
    // client still writes the request when the reset comes.
    client.execute("echo", Value(std::string(8 * 1024 * 1024, 'x')));
  } catch (const std::exception&) {
    threw = true;
  }
  server.join();
  ::close(listener);
  BOOST_REQUIRE(handshake_ok);  // else the test would check nothing
  BOOST_CHECK(threw);
  BOOST_CHECK_EQUAL(sigpipe.count(), 0);
}

BOOST_AUTO_TEST_SUITE_END()
