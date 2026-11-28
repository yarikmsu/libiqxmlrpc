//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011-2026 Anton Dedov
//
//  Shared fixtures and helpers for integration tests

#ifndef IQXMLRPC_TEST_INTEGRATION_COMMON_H
#define IQXMLRPC_TEST_INTEGRATION_COMMON_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>

#include "libiqxmlrpc/auth_plugin.h"
#include "libiqxmlrpc/firewall.h"
#include "libiqxmlrpc/https_server.h"
#include "libiqxmlrpc/https_client.h"
#include "libiqxmlrpc/executor.h"
#include "libiqxmlrpc/ssl_lib.h"
#include "libiqxmlrpc/connection.h"

#include <openssl/ssl.h>
#include <openssl/err.h>

#include "methods.h"
#include "test_resource_limits.h"

namespace iqxmlrpc_test {

//=============================================================================
// Port Constants for Test Fixtures
//=============================================================================
// Each fixture uses a unique port range to avoid conflicts when tests run in parallel
// Base ports allocation:
//   19876 - IntegrationFixture (test_common.h)
//   19950 - Thread safety tests, HttpsIntegrationFixture

constexpr int HTTPS_FIXTURE_BASE_PORT = 19950;

// Timing constants
constexpr int SERVER_SETTLE_TIME_MS = 100;  // Extra time after server signals ready

//=============================================================================
// Auth Plugins for Testing
//=============================================================================
// WARNING: These auth plugins contain hardcoded test credentials.
// DO NOT use in production code or copy these patterns to production configs.

// Simple auth plugin for testing
// WARNING: Contains hardcoded credentials - TEST USE ONLY
class TestAuthPlugin : public iqxmlrpc::Auth_Plugin_base {
  bool allow_anonymous_;
public:
  explicit TestAuthPlugin(bool allow_anonymous = true)
    : allow_anonymous_(allow_anonymous) {}

  // WARNING: Hardcoded test credentials - DO NOT USE IN PRODUCTION
  bool do_authenticate(const std::string& user, const std::string& password) const override {
    return user == "testuser" && password == "testpass";
  }

  bool do_authenticate_anonymous() const override {
    return allow_anonymous_;
  }
};

// Firewall that blocks all connections
class BlockAllFirewall : public iqnet::Firewall_base {
public:
  bool grant(const iqnet::Inet_addr&) override { return false; }
};

// Firewall with custom message
class CustomMessageFirewall : public iqnet::Firewall_base {
public:
  bool grant(const iqnet::Inet_addr&) override { return false; }
  std::string message() override { return "HTTP/1.0 403 Custom Forbidden\r\n\r\n"; }
};

// Firewall that blocks silently (empty message — exercises shutdown-only path)
class SilentFirewall : public iqnet::Firewall_base {
public:
  bool grant(const iqnet::Inet_addr&) override { return false; }
  std::string message() override { return ""; }
};

// Firewall whose release() throws (exercises error path in unregister_connection)
class ThrowingReleaseFirewall : public iqnet::Firewall_base {
public:
  bool grant(const iqnet::Inet_addr&) override { return true; }
  void release(const iqnet::Inet_addr&) override {
    throw std::runtime_error("release failed on purpose");
  }
};

// Firewall that allows all connections
class AllowAllFirewall : public iqnet::Firewall_base {
public:
  bool grant(const iqnet::Inet_addr&) override { return true; }
};

//=============================================================================
// Embedded Test Certificates
//=============================================================================

// Embedded self-signed certificate for testing, with its private key.
// Generated with OpenSSL 3.4+ (older versions have no -not_before):
//   openssl req -x509 -newkey rsa:2048 -keyout key.pem -out cert.pem -nodes
//     -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost"
//     -not_before 20000101000000Z -not_after 21251231235959Z
// The subjectAltName is required: from OpenSSL 4.1, hostname checks no longer
// fall back to the subject CN, so a CN-only certificate never matches. The
// backdated start keeps the certificate valid on hosts whose clock is behind.
inline const char* EMBEDDED_TEST_CERT = R"(-----BEGIN CERTIFICATE-----
MIIDADCCAeigAwIBAgIUQA7emXA3XnIT+w6oOBzGOYjHd44wDQYJKoZIhvcNAQEL
BQAwFDESMBAGA1UEAwwJbG9jYWxob3N0MCAXDTAwMDEwMTAwMDAwMFoYDzIxMjUx
MjMxMjM1OTU5WjAUMRIwEAYDVQQDDAlsb2NhbGhvc3QwggEiMA0GCSqGSIb3DQEB
AQUAA4IBDwAwggEKAoIBAQC/sYej1g549i5cL5imYB2a4vSo0db8aTCIZmO2xrSV
9sB0zXo8LCHLertRJMr+Ly3v9TM+y10qDs+UQ0AsWC0B5CP2gChbW+g06YBKZxGV
42EVMKiA3m4lAkhq95ooXzJVRfjDgvGbb5GOg/L8aCd/KfNB8pmg2jYdZn4pRzBF
ykf5zD9EHoJaIO2EOU/R0dG81Zapn6inVSSo97kWNaNw6ske3tKYsDdc3c1FQ+at
loFVEFYjLedXRxqYLUXPbb5aLNg/fRjW2ztATdxcmDxt1X+EyAeBCNw5vh2MY3mB
efjxABU2rLMGQ77w2DEQNxV5U346ktmJdy7DgwaTm2pxAgMBAAGjSDBGMB0GA1Ud
DgQWBBSjRo6Uh+URfQz7EGMnc9o90Jf/tDAPBgNVHRMBAf8EBTADAQH/MBQGA1Ud
EQQNMAuCCWxvY2FsaG9zdDANBgkqhkiG9w0BAQsFAAOCAQEAc0sLjWusFNryuyng
GTNwG/pYL1lzGXeuwc8Om1WGS1Dm6JVhOpybEP4T1Jv/dFZXK+mMV8LK7Y4pF9XS
fS2eIr1DCNwvcJ+r4llPbPVMmmvVvQxb+KVf9sXL3gD9Ety+5A+KkBFawwIkIxHB
ImScrFPcV2Viwi9ZHU60dRvC+2vZSHdPSy1L8gJnsvC7T/e5b462UsUBJbEr71Q8
7bTz5cHF+tDS6IgG1VEe2z4ZW56H4bZv8H1h7IZZ0pw387qiWVtCgYZB6tipqzjK
c4q/Uw5VRemqv3za0OS2RvhqD66lOC9gIA4sTzH4OzvoSqHoPu5CQ0H+AdGM13Dr
/pTVcA==
-----END CERTIFICATE-----
)";

inline const char* EMBEDDED_TEST_KEY = R"(-----BEGIN PRIVATE KEY-----
MIIEvgIBADANBgkqhkiG9w0BAQEFAASCBKgwggSkAgEAAoIBAQC/sYej1g549i5c
L5imYB2a4vSo0db8aTCIZmO2xrSV9sB0zXo8LCHLertRJMr+Ly3v9TM+y10qDs+U
Q0AsWC0B5CP2gChbW+g06YBKZxGV42EVMKiA3m4lAkhq95ooXzJVRfjDgvGbb5GO
g/L8aCd/KfNB8pmg2jYdZn4pRzBFykf5zD9EHoJaIO2EOU/R0dG81Zapn6inVSSo
97kWNaNw6ske3tKYsDdc3c1FQ+atloFVEFYjLedXRxqYLUXPbb5aLNg/fRjW2ztA
TdxcmDxt1X+EyAeBCNw5vh2MY3mBefjxABU2rLMGQ77w2DEQNxV5U346ktmJdy7D
gwaTm2pxAgMBAAECggEAFFEakTDEw+lDrJ2Wzjttp9baG3JyGLqFXE+NzfdteF94
smh8xhffVROi+sytfxc9BSu1zLf9HdIICiy+hnSqAINPlHas0FIDYGhHIpud74bz
6S0JDu+EOQPu7PdlLVY5nXQXE5GzTcgbY0F05W+ckAvALoMp6TR3e9I7GODkquDA
nuiUoKdch9esmr/+vTQBjkNNvO6ie84FdC0bDpF6tP0XQFtF4tYzz+dS5Qeke9YY
ut+hVw6/gGitwaQtvZlU/zem9A/wCf/Z+3P+DABqbj61WqRtulSu25tpeQlwNpD2
ghdzC1kCFEkIZosfDFdXqA8YQAf80e7E86/SZViqgQKBgQDd/fo1mBds++7IsKP5
qVr20psv0zHJZ4NNhENG5UuII0Qmy4/Gh2x9aBVfSV9DPY51mRG7phqtXb51FKH5
eA1SMIXd53xR+oXNivHZGUw/TWPVaEBmjqjEHKidaoDhLNBNN6J+CkH76Q2f7ax4
jN0P4GCttygXIE/YWntMMyVh6QKBgQDdD09KazxVTh6FJtrwZF0/0OnVw8Q1sllG
ln6qOUw+TI19V7ZO2JPAzrS4H+sRuq4F8vhUgtJEGrKCMboN15hY+jtaU58IGQCW
WV5Q9Htxa0r7EhIecw971aXJrg0BvOvS+TOIebz/mToTh21D69wySebvgR+K1dHM
s02HnsgnSQKBgQCsA0bEDIvqWPTX8Xe91uqzYtH5Ju7nHxxxDlGLN9VlMd53KTjJ
HtqD+gjFgvccBTDEEs3Y14bIW2FfG5O+2LWJwCuanOqKI1NWx5lLHf0k9/SpwlRU
o6pF++bzwzkGQlFN5BQ3Ef+7EQULrYD9EDmjObvwH4IjGViFTudHTkJjMQKBgEJm
5ORvzdG6A4TvpPhszW3r7TGe+oM+rX58mlO7nmFgUWgDPun0OH3EGZjtTYkn0DpN
P7bzDQIUGubs1PxvdH3VvJpnX+/owrpm4ePjbGknV4CPbw3idhY2mPQ56gJJo3Te
ElK+br1AY6eWGIY8hQo+FLaAzN7BV6HrgjBoy6qxAoGBAKxr7HHyBm/yxd85FMuO
6/4NYNe9h8V2nrGbaXibcJ+h6/dNjyYfc2vsREIfH3HsHU2JAxyJk17SNjGfX4bf
K+8bok2xc7vuo4bKdmWwk+saymmfo18Z/yprun9pDt33HjHpeLcMc6qr/cMdjR09
MP5zWqTNcWKp7cBqS5jvYQFI
-----END PRIVATE KEY-----
)";

//=============================================================================
// SSL Certificate Helpers
//=============================================================================

// Write embedded cert/key to temp files and return their paths
// Security measures:
//   - Uses O_EXCL to prevent symlink/TOCTOU attacks
//   - Sets restrictive permissions (0600) on private key file
//   - Includes PID and random suffix for uniqueness
inline std::pair<std::string, std::string> create_temp_cert_files() {
  // Include PID and timestamp for uniqueness across parallel test runs
  std::string suffix = std::to_string(getpid()) + "_" +
    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  std::string cert_path = "/tmp/iqxmlrpc_test_cert_" + suffix + ".pem";
  std::string key_path = "/tmp/iqxmlrpc_test_key_" + suffix + ".pem";

  // Create cert file with O_EXCL to prevent TOCTOU/symlink attacks
  // Certificate can be world-readable (0644)
  size_t cert_len = strlen(EMBEDDED_TEST_CERT);
  int cert_fd = open(cert_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
  if (cert_fd < 0) {
    throw std::runtime_error("Failed to create temp cert file (may already exist): " + cert_path);
  }
  ssize_t cert_written = write(cert_fd, EMBEDDED_TEST_CERT, cert_len);
  close(cert_fd);
  if (cert_written < 0 || static_cast<size_t>(cert_written) != cert_len) {
    (void)std::remove(cert_path.c_str());
    throw std::runtime_error("Failed to write temp cert file: " + cert_path);
  }

  // Create key file with O_EXCL and restrictive permissions (0600)
  // Private keys must NOT be world-readable
  size_t key_len = strlen(EMBEDDED_TEST_KEY);
  int key_fd = open(key_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (key_fd < 0) {
    (void)std::remove(cert_path.c_str());
    throw std::runtime_error("Failed to create temp key file (may already exist): " + key_path);
  }
  ssize_t key_written = write(key_fd, EMBEDDED_TEST_KEY, key_len);
  close(key_fd);
  if (key_written < 0 || static_cast<size_t>(key_written) != key_len) {
    (void)std::remove(cert_path.c_str());
    (void)std::remove(key_path.c_str());
    throw std::runtime_error("Failed to write temp key file: " + key_path);
  }

  return std::make_pair(cert_path, key_path);
}

// Check if external test certificates are available (for backward compat tests)
inline bool ssl_certs_available() {
  std::ifstream cert("../tests/data/cert.pem");
  std::ifstream key("../tests/data/pk.pem");
  return cert.good() && key.good();
}

// Build a payload with index-dependent bytes. Intended for integrity tests
// that must catch mid-stream truncation, duplication, or off-by-N corruption
// — a uniform fill would pass a truncate-then-repad scenario.
inline std::string make_indexed_payload(size_t n) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; ++i) {
    s[i] = static_cast<char>('a' + (i % 26));
  }
  return s;
}

//=============================================================================
// SSL Verification Helpers
//=============================================================================

// Skip test if SSL certificates are not available
#define SKIP_IF_NO_CERTS() \
  if (!ssl_certs_available()) { \
    BOOST_TEST_MESSAGE("Skipping - SSL certificates not available"); \
    return; \
  }

// Named constants for verify_client() parameter
constexpr bool REQUIRE_CLIENT_CERT = true;
constexpr bool OPTIONAL_CLIENT_CERT = false;

// WARNING: This verifier accepts ALL certificates - TEST USE ONLY
// Production code MUST check preverified_ok and perform proper validation
// Verifier that tracks how many times it was called
class TrackingVerifier : public iqnet::ssl::ConnectionVerifier {
  mutable std::atomic<int> call_count_{0};

  int do_verify(bool, X509_STORE_CTX*) const override {
    ++call_count_;
    return 1;  // Accept all - TEST ONLY
  }

public:
  int get_call_count() const { return call_count_.load(); }
  void reset() { call_count_ = 0; }
};

// WARNING: This verifier accepts ALL certificates - TEST USE ONLY
// Production code MUST check preverified_ok and perform proper validation
// Verifier that captures certificate fingerprint during verification
// Note: fingerprint_ is safe without atomic because SSL verification
// callbacks are synchronous - fingerprint() is only read after handshake completes.
class FingerprintVerifier : public iqnet::ssl::ConnectionVerifier {
  mutable std::string fingerprint_;
  mutable std::atomic<int> call_count_{0};

  int do_verify(bool, X509_STORE_CTX* ctx) const override {
    ++call_count_;
    fingerprint_ = cert_finger_sha256(ctx);
    return 1;  // Accept all - TEST ONLY
  }

public:
  FingerprintVerifier() : fingerprint_() {}
  std::string fingerprint() const { return fingerprint_; }
  int get_call_count() const { return call_count_.load(); }
  void reset() { call_count_ = 0; fingerprint_.clear(); }
};

// RAII helper for SSL context tests that need temporary context without server
// Automatically saves/restores global ssl::ctx and cleans up test context
class SslContextGuard {
  iqnet::ssl::Ctx* saved_ctx_;
  iqnet::ssl::Ctx* test_ctx_;

public:
  explicit SslContextGuard(iqnet::ssl::Ctx* ctx)
    : saved_ctx_(iqnet::ssl::ctx), test_ctx_(ctx) {
    iqnet::ssl::ctx = test_ctx_;
  }

  ~SslContextGuard() {
    iqnet::ssl::ctx = saved_ctx_;
    delete test_ctx_;
  }

  // Non-copyable, non-movable
  SslContextGuard(const SslContextGuard&) = delete;
  SslContextGuard& operator=(const SslContextGuard&) = delete;

  iqnet::ssl::Ctx* get() const { return test_ctx_; }
  iqnet::ssl::Ctx* operator->() const { return test_ctx_; }
};

//=============================================================================
// HTTPS Integration Fixture
//=============================================================================

// HTTPS integration test fixture with embedded certificates
class HttpsIntegrationFixture {
protected:
  std::unique_ptr<iqxmlrpc::Https_server> server_;
  std::unique_ptr<iqxmlrpc::Executor_factory_base> exec_factory_;
  std::thread server_thread_;
  std::mutex ready_mutex_;
  std::condition_variable ready_cond_;
  std::mutex server_error_mutex_;
  bool server_ready_ = false;
  std::atomic<bool> server_error_{false};
  std::atomic<bool> server_running_{false};
  int port_ = HTTPS_FIXTURE_BASE_PORT;
  iqnet::ssl::Ctx* saved_ctx_ = nullptr;
  iqnet::ssl::Ctx* test_ctx_ = nullptr;
  std::string temp_cert_path_;
  std::string temp_key_path_;
  std::string server_error_message_;
  // Optional hook: runs synchronously inside start_server(), after the
  // built-in user methods are registered but before the reactor thread
  // begins work(). Tests use this to register additional methods safely
  // (the dispatcher map is not thread-safe once work() starts).
  std::function<void(iqxmlrpc::Server&)> extra_registration_hook_;

public:
  HttpsIntegrationFixture(const HttpsIntegrationFixture&) = delete;
  HttpsIntegrationFixture& operator=(const HttpsIntegrationFixture&) = delete;

  HttpsIntegrationFixture()
    : server_()
    , exec_factory_()
    , server_thread_()
    , ready_mutex_()
    , ready_cond_()
    , server_error_mutex_()
    , saved_ctx_(iqnet::ssl::ctx)
    , temp_cert_path_()
    , temp_key_path_()
    , server_error_message_()
    , extra_registration_hook_()
  {}

  ~HttpsIntegrationFixture() {
    stop_server();
    cleanup_ssl();
    cleanup_temp_files();
  }

  bool setup_ssl_context() {
    try {
      auto paths = create_temp_cert_files();
      temp_cert_path_ = paths.first;
      temp_key_path_ = paths.second;

      test_ctx_ = iqnet::ssl::Ctx::client_server(temp_cert_path_, temp_key_path_);
      iqnet::ssl::ctx = test_ctx_;
      return true;
    } catch (...) {
      return false;
    }
  }

  void cleanup_ssl() {
    iqnet::ssl::ctx = saved_ctx_;
    if (test_ctx_) {
      delete test_ctx_;
      test_ctx_ = nullptr;
    }
  }

  void cleanup_temp_files() {
    if (!temp_cert_path_.empty()) (void)std::remove(temp_cert_path_.c_str());
    if (!temp_key_path_.empty()) (void)std::remove(temp_key_path_.c_str());
  }

  void start_server(int port_offset = 0) {
    ensure_fd_limit();
    port_ = HTTPS_FIXTURE_BASE_PORT + port_offset;
    server_error_ = false;

    exec_factory_ = std::make_unique<iqxmlrpc::Serial_executor_factory>();

    server_ = std::make_unique<iqxmlrpc::Https_server>(
      iqnet::Inet_addr("127.0.0.1", port_),
      exec_factory_.get());

    register_user_methods(*server_);

    if (extra_registration_hook_) {
      extra_registration_hook_(*server_);
    }

    server_running_ = true;
    server_thread_ = std::thread([this]() {
      {
        std::unique_lock<std::mutex> lk(ready_mutex_);
        server_ready_ = true;
        ready_cond_.notify_one();
      }
      try {
        server_->work();
      } catch (const std::exception& ex) {
        {
          std::lock_guard<std::mutex> lk(server_error_mutex_);
          server_error_message_ = ex.what();
        }
        server_error_ = true;
      } catch (...) {
        {
          std::lock_guard<std::mutex> lk(server_error_mutex_);
          server_error_message_ = "unknown exception";
        }
        server_error_ = true;
      }
      server_running_ = false;
    });

    std::unique_lock<std::mutex> lk(ready_mutex_);
    ready_cond_.wait_for(lk,
      std::chrono::seconds(5),
      [this]{ return server_ready_; });

    std::this_thread::sleep_for(std::chrono::milliseconds(SERVER_SETTLE_TIME_MS));
  }

  void stop_server() {
    if (server_ && server_running_) {
      server_->set_exit_flag();
      server_->interrupt();
      if (server_thread_.joinable()) {
        server_thread_.join();
      }
    }
    server_.reset();
    exec_factory_.reset();
    server_ready_ = false;
    server_running_ = false;
  }

  std::unique_ptr<iqxmlrpc::Client_base> create_client() {
    if (server_error_) {
      std::string msg;
      {
        std::lock_guard<std::mutex> lk(server_error_mutex_);
        msg = server_error_message_;
      }
      throw std::runtime_error("Server thread failed: " + msg);
    }
    auto client = std::unique_ptr<iqxmlrpc::Client_base>(
      new iqxmlrpc::Client<iqxmlrpc::Https_client_connection>(
        iqnet::Inet_addr("127.0.0.1", port_)));
    if (should_disable_keep_alive()) {
      client->set_keep_alive(false);
    }
    return client;
  }

  iqnet::ssl::Ctx* get_context() { return test_ctx_; }
  int port() const { return port_; }
};

//=============================================================================
// SSL Factory Test Helpers (Test-build only)
//=============================================================================

#ifdef IQXMLRPC_TESTING

// RAII guard for mock proxy socket and thread cleanup
struct SslFactoryTestProxyGuard {
  iqnet::Socket& sock;
  std::thread& thr;
  ~SslFactoryTestProxyGuard() {
    if (thr.joinable()) thr.join();
    try { sock.close(); } catch (...) {}
  }
};

// Note: SimpleTunnelProxyFixture and SslTunnelProxyFixture classes were removed
// as they were unused. The existing https_proxy_ssl_factory_* tests in
// test_integration.cc provide adequate coverage using inline proxy patterns
// with SslFactoryTestProxyGuard above.

#endif // IQXMLRPC_TESTING

} // namespace iqxmlrpc_test

#endif // IQXMLRPC_TEST_INTEGRATION_COMMON_H
