# Testing & Coverage Guide

## General Testing Rules

- Add tests for new functionality
- Run existing tests before committing
- Fix broken tests immediately
- Prefer unit tests over integration tests when possible

## Coverage Targets
- **Lines:** 95%
- **Branches:** 60%

These are goals, and no CI check enforces them. They are lcov's `lines` and
`branches` numbers, which the CI coverage job prints under "Coverage
Summary" (November 2026: lines 92.0%, branches 76.0%). They are not the
percentage that Codecov shows.

The branch number counts only branches on source lines that contain a
condition (`if`, a loop, `?:`, `&&`, `||`). The job captures with
`--filter branch`, which leaves out the hidden branch that the compiler adds
to every call that may throw. A line with both a condition and such a call
keeps all of its branches.

## Configuration

The CI coverage job uploads only `coverage.info` to Codecov, so the Codecov
totals contain what that file contains: `lcov --remove` takes out tests,
system headers and Boost. `codecov.yml` adds:
- Test files (`tests/**`) are ignored
- The `codecov/patch` check counts only changes under `libiqxmlrpc/**`

Codecov counts a line as covered only when every branch on it was taken.
A line that ran with a branch not taken is "partial" and counts as missing,
so the Codecov percentage is lower than lcov's line coverage. Hits plus
partials is the share of lines that ran.

Codecov posts only the informational `codecov/patch` check. `codecov.yml`
also sets an informational project status, but Codecov does not post it on
this repository (the cause is not known), so no check stops total coverage
from dropping: compare the lcov summary with master's.

## Running Coverage Locally

These are the commands of the CI coverage job. They need lcov 2.0 or newer.

```bash
mkdir -p build && cd build
cmake .. -DENABLE_COVERAGE=ON
make check

lcov --capture --directory . --output-file coverage.info \
  --rc branch_coverage=1 --filter branch
lcov --remove coverage.info '/usr/*' '*/tests/*' '*/boost/*' \
  --output-file coverage.info --rc branch_coverage=1 --ignore-errors unused

# The numbers to compare with the CI "Coverage Summary"
lcov --summary coverage.info --rc branch_coverage=1

# HTML report
genhtml coverage.info --output-directory coverage_html --rc branch_coverage=1
open coverage_html/index.html
```

If lcov stops on a `mismatch`, `negative` or `gcov` error, add
`--ignore-errors mismatch,negative,gcov` to the capture, as CI does. With
Clang on macOS it can also stop on `inconsistent`. The numbers there differ
from CI's, which uses GCC on Linux.

## Effective Test Patterns

### 1. Error Path Testing

Target catch blocks and error handling:

```cpp
BOOST_AUTO_TEST_CASE(ssl_invalid_cert_path)
{
    bool exception_thrown = false;
    try {
        iqnet::ssl::Ctx::client_server("/invalid/path", "/invalid/key");
    } catch (...) {
        exception_thrown = true;
    }
    BOOST_CHECK(exception_thrown);
}
```

### 2. Network Error Simulation

Use non-routable IPs for timeouts:

```cpp
// 192.0.2.x (TEST-NET-1) won't route, perfect for timeout testing
Inet_addr addr("192.0.2.1", 12345);
client.set_timeout(1);  // Short timeout
```

### 3. Raw Socket Testing

Send malformed HTTP to trigger error paths:

```cpp
std::string send_raw_http(const std::string& host, int port, const std::string& data)
{
    iqnet::Socket sock;
    sock.connect(iqnet::Inet_addr(host, port));
    sock.send(data.c_str(), data.length());
    // ... recv response
}
```

### 4. Exception Type Verification

When you can't trigger the full path:

```cpp
BOOST_CHECK_NO_THROW({
    try {
        throw iqnet::Reactor_base::No_handlers();
    } catch (const std::exception& e) {
        BOOST_CHECK(e.what() != nullptr);
    }
});
```

## Common Pitfalls

### Memory Leaks with Abrupt Disconnects
- Don't use 0-second timeouts that disconnect before server cleanup
- ASan will catch leaked connections from incomplete handshakes
- Always let connections complete gracefully in tests

### SSL Exception Constructor Issue
- `ssl::exception()` default constructor can crash when no SSL error is queued
- Always catch with `catch (...)` when testing SSL errors
- Create invalid cert files instead of using non-existent paths

### IntegrationFixture Server Cleanup
- Always call `stop_server()` in test cleanup
- Use unique port offsets for each test to avoid conflicts
- Example: `start_server(1, 120)` uses port TEST_PORT + 120

### Branch Coverage Challenges
- Each `if` creates 2 branches; error tests only cover one side
- System call failures (send/recv errors) are hard to trigger without mocks
- Focus on reachable error paths first

## Key Files for Coverage Improvement

| File | Typical Coverage | Key Uncovered Areas |
|------|------------------|---------------------|
| `connector.cc` | ~85% | Timeout handling, connection errors |
| `http_client.cc` | ~75% | Request timeout, peer disconnect |
| `ssl_lib.cc` | ~80% | Cert loading errors, SSL_ERROR_SYSCALL |
| `http_server.cc` | ~82% | Error logging, malformed packets |
| `server_conn.cc` | ~76% | Expect-continue, Malformed_packet catch |
| `reactor_*.cc` | ~70% | poll()/select() errors, POLLERR/POLLHUP |

## Finding Uncovered Lines

```bash
gcov -b libiqxmlrpc/CMakeFiles/iqxmlrpc.dir/connector.cc.gcno
grep -n "#####" connector.cc.gcov  # Shows uncovered lines
```
