// Peak heap use of parse_request() and parse_response() for one big value.
// Run with --log_level=message to see the numbers.
#define BOOST_TEST_MODULE parse_memory_test
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <optional>
#include <string>

#ifdef __APPLE__
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#include "libiqxmlrpc/request.h"
#include "libiqxmlrpc/response.h"
#include "libiqxmlrpc/value.h"

// Counts the bytes held through operator new. libxml2 allocates with
// malloc(), so its own buffers are not counted. The test is single-threaded.
namespace {
long long live_bytes = 0;
long long peak_bytes = 0;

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
  void* block = std::malloc(size == 0 ? 1 : size);
  if (!block)
    throw std::bad_alloc();
  live_bytes += block_size(block);
  peak_bytes = std::max(peak_bytes, live_bytes);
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

// vim:ts=2:sw=2:et
