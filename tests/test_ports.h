#ifndef IQXMLRPC_TEST_PORTS_H
#define IQXMLRPC_TEST_PORTS_H

// TCP ports of the test servers. "ctest -j" runs test executables at the
// same time, so the ranges of different executables must not overlap.
// A port is used again inside one executable only by tests that run one
// after another.

namespace iqxmlrpc_test {

// integration-test: IntegrationFixture and the plain INTEGRATION_TEST_PORT
// offsets start here, HttpsIntegrationFixture at HTTPS_FIXTURE_BASE_PORT.
// All its ports must be below INTEGRATION_TEST_PORT_END. The two fixtures
// check it at start; a test that uses INTEGRATION_TEST_PORT + N directly
// must keep N small enough itself.
constexpr int INTEGRATION_TEST_PORT = 19876;
constexpr int HTTPS_FIXTURE_BASE_PORT = 19950;
constexpr int INTEGRATION_TEST_PORT_END = 20800;

// thread-safety-test: offsets from port_offset in test_common.h.
constexpr int THREAD_SAFETY_TEST_PORT = 20800;

// parse-memory-test: an HTTP server on this port, then an HTTPS server on
// the next one. thread-safety-test uses the ports up to 20809.
constexpr int PARSE_MEMORY_TEST_PORT = 20900;

static_assert(HTTPS_FIXTURE_BASE_PORT >= INTEGRATION_TEST_PORT &&
              HTTPS_FIXTURE_BASE_PORT < INTEGRATION_TEST_PORT_END,
              "HTTPS fixture ports must be in the integration-test range");
static_assert(THREAD_SAFETY_TEST_PORT >= INTEGRATION_TEST_PORT_END,
              "thread-safety-test ports overlap integration-test ports");
static_assert(PARSE_MEMORY_TEST_PORT >= THREAD_SAFETY_TEST_PORT + 10,
              "parse-memory-test ports overlap thread-safety-test ports");

} // namespace iqxmlrpc_test

#endif
