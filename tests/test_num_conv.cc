// Unit tests for num_conv.h - number conversion utilities
// Tests both string and string_view overloads with focus on error paths

#define BOOST_TEST_MODULE num_conv_tests
#include <boost/test/unit_test.hpp>

#include "libiqxmlrpc/num_conv.h"
#include "test_locale.h"

#include <cfenv>
#include <clocale>

#include <limits>
#include <string>
#include <string_view>

using namespace iqxmlrpc::num_conv;

BOOST_AUTO_TEST_SUITE(from_string_tests)

// ============================================================================
// Valid Input Tests - both overloads
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_valid_int)
{
  // string_view overload
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("42")), 42);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("-123")), -123);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("0")), 0);

  // std::string overload (delegates to string_view)
  BOOST_CHECK_EQUAL(from_string<int>(std::string("42")), 42);
  BOOST_CHECK_EQUAL(from_string<int>(std::string("-123")), -123);
  BOOST_CHECK_EQUAL(from_string<int>(std::string("0")), 0);
}

BOOST_AUTO_TEST_CASE(from_string_valid_int64)
{
  BOOST_CHECK_EQUAL(from_string<int64_t>(std::string_view("9223372036854775807")),
                    std::numeric_limits<int64_t>::max());
  BOOST_CHECK_EQUAL(from_string<int64_t>(std::string_view("-9223372036854775808")),
                    std::numeric_limits<int64_t>::min());
}

BOOST_AUTO_TEST_CASE(from_string_valid_unsigned)
{
  BOOST_CHECK_EQUAL(from_string<unsigned int>(std::string_view("4294967295")),
                    std::numeric_limits<unsigned int>::max());
  BOOST_CHECK_EQUAL(from_string<uint64_t>(std::string_view("18446744073709551615")),
                    std::numeric_limits<uint64_t>::max());
}

BOOST_AUTO_TEST_CASE(from_string_boundary_values)
{
  // INT_MAX and INT_MIN
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("2147483647")),
                    std::numeric_limits<int>::max());
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("-2147483648")),
                    std::numeric_limits<int>::min());

  // Smaller types
  BOOST_CHECK_EQUAL(from_string<int16_t>(std::string_view("32767")),
                    std::numeric_limits<int16_t>::max());
  BOOST_CHECK_EQUAL(from_string<int16_t>(std::string_view("-32768")),
                    std::numeric_limits<int16_t>::min());
}

// ============================================================================
// Error Path Tests - Empty String
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_empty_throws)
{
  BOOST_CHECK_THROW(from_string<int>(std::string_view("")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string("")), conversion_error);
  BOOST_CHECK_THROW(from_string<int64_t>(std::string_view("")), conversion_error);
}

// ============================================================================
// Error Path Tests - Invalid Input (non-numeric)
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_invalid_throws)
{
  BOOST_CHECK_THROW(from_string<int>(std::string_view("abc")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("xyz123")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("--123")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("++123")), conversion_error);
}

// ============================================================================
// Error Path Tests - Integer Overflow
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_overflow_throws)
{
  // Overflow for int
  BOOST_CHECK_THROW(from_string<int>(std::string_view("2147483648")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("-2147483649")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("99999999999999")), conversion_error);

  // Overflow for smaller types
  BOOST_CHECK_THROW(from_string<int8_t>(std::string_view("128")), conversion_error);
  BOOST_CHECK_THROW(from_string<int8_t>(std::string_view("-129")), conversion_error);
  BOOST_CHECK_THROW(from_string<int16_t>(std::string_view("32768")), conversion_error);
  BOOST_CHECK_THROW(from_string<uint8_t>(std::string_view("256")), conversion_error);
}

// ============================================================================
// Error Path Tests - Trailing Characters (partial parse rejected)
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_trailing_chars_throws)
{
  BOOST_CHECK_THROW(from_string<int>(std::string_view("123abc")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("123 ")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("123.")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("123.0")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("42x")), conversion_error);
}

// ============================================================================
// Error Path Tests - Leading Whitespace/Characters
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_leading_whitespace_throws)
{
  BOOST_CHECK_THROW(from_string<int>(std::string_view(" 123")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("\t123")), conversion_error);
  BOOST_CHECK_THROW(from_string<int>(std::string_view("\n123")), conversion_error);
}

// ============================================================================
// Error Path Tests - Negative for Unsigned Types
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_negative_unsigned_throws)
{
  // Note: std::from_chars behavior for negative + unsigned varies by implementation
  // On most implementations, this will fail the full-consumption check or overflow
  BOOST_CHECK_THROW(from_string<unsigned int>(std::string_view("-1")), conversion_error);
  BOOST_CHECK_THROW(from_string<uint64_t>(std::string_view("-100")), conversion_error);
}

// ============================================================================
// HTTP Status Code Tests (realistic usage)
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_http_status_codes)
{
  // Common HTTP status codes
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("200")), 200);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("201")), 201);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("301")), 301);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("400")), 400);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("404")), 404);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("500")), 500);
  BOOST_CHECK_EQUAL(from_string<int>(std::string_view("503")), 503);
}

// ============================================================================
// Content-Length Tests (realistic usage)
// ============================================================================

BOOST_AUTO_TEST_CASE(from_string_content_length)
{
  // Typical content lengths
  BOOST_CHECK_EQUAL(from_string<size_t>(std::string_view("0")), 0u);
  BOOST_CHECK_EQUAL(from_string<size_t>(std::string_view("1024")), 1024u);
  BOOST_CHECK_EQUAL(from_string<size_t>(std::string_view("1048576")), 1048576u);  // 1MB
  BOOST_CHECK_EQUAL(from_string<size_t>(std::string_view("104857600")), 104857600u);  // 100MB
}

BOOST_AUTO_TEST_SUITE_END()

// ============================================================================
// to_string Tests
// ============================================================================

BOOST_AUTO_TEST_SUITE(to_string_tests)

BOOST_AUTO_TEST_CASE(to_string_int)
{
  BOOST_CHECK_EQUAL(to_string(42), "42");
  BOOST_CHECK_EQUAL(to_string(-123), "-123");
  BOOST_CHECK_EQUAL(to_string(0), "0");
  BOOST_CHECK_EQUAL(to_string(std::numeric_limits<int>::max()), "2147483647");
  BOOST_CHECK_EQUAL(to_string(std::numeric_limits<int>::min()), "-2147483648");
}

BOOST_AUTO_TEST_CASE(to_string_int64)
{
  BOOST_CHECK_EQUAL(to_string(int64_t(9223372036854775807LL)), "9223372036854775807");
}

BOOST_AUTO_TEST_SUITE_END()

// ============================================================================
// double_to_string Tests
// ============================================================================

BOOST_AUTO_TEST_SUITE(double_conversion_tests)

BOOST_AUTO_TEST_CASE(double_to_string_precision)
{
  // Check that full precision is maintained (uses %.17g format)
  // Note: Floating point representation may add trailing digits
  auto pi_str = double_to_string(3.141592653589793);
  BOOST_CHECK(pi_str.find("3.14159265358979") == 0);  // Prefix match
  BOOST_CHECK_EQUAL(double_to_string(0.0), "0");
  BOOST_CHECK_EQUAL(double_to_string(-1.5), "-1.5");
}

BOOST_AUTO_TEST_CASE(string_to_double_valid)
{
  BOOST_CHECK_CLOSE(string_to_double("3.14159"), 3.14159, 0.00001);
  BOOST_CHECK_CLOSE(string_to_double("-2.5"), -2.5, 0.00001);
  BOOST_CHECK_CLOSE(string_to_double("0.0"), 0.0, 0.00001);
  BOOST_CHECK_CLOSE(string_to_double("1e10"), 1e10, 0.00001);
}

BOOST_AUTO_TEST_CASE(string_to_double_invalid_throws)
{
  // Note: Empty string behavior differs between from_chars (throws) and strtod fallback
  // The strtod fallback may not throw for empty strings on all platforms
  BOOST_CHECK_THROW(string_to_double("abc"), conversion_error);
  BOOST_CHECK_THROW(string_to_double("1.2.3"), conversion_error);
  BOOST_CHECK_THROW(string_to_double("1.0abc"), conversion_error);
}

// A subnormal double that double_to_string writes reads back the same.
// strtod sets ERANGE for it, and libstdc++ before GCC 12 rejects it in
// from_chars, but it is not out of range.
BOOST_AUTO_TEST_CASE(string_to_double_subnormal_round_trip)
{
  const double values[] = {
    std::numeric_limits<double>::denorm_min(), 1e-310,
    std::numeric_limits<double>::min() / 2,
  };
  for (double v : values) {
    BOOST_TEST_CONTEXT("value: " << double_to_string(v)) {
      BOOST_CHECK_EQUAL(string_to_double(double_to_string(v)), v);
    }
  }
  BOOST_CHECK_THROW(string_to_double("1e-400"), conversion_error);
  BOOST_CHECK_THROW(string_to_double("1e400"), conversion_error);
  BOOST_CHECK_THROW(string_to_double("-1e400"), conversion_error);
}

// In a directed rounding mode, strtod returns DBL_MAX, not infinity, for
// a value too large for a double. The value is still out of range.
BOOST_AUTO_TEST_CASE(string_to_double_overflow_in_any_rounding_mode)
{
  const int old_mode = std::fegetround();
  for (int mode : {FE_TOWARDZERO, FE_DOWNWARD, FE_UPWARD}) {
    std::fesetround(mode);
    BOOST_TEST_CONTEXT("rounding mode: " << mode) {
      BOOST_CHECK_THROW(string_to_double("1e400"), conversion_error);
      BOOST_CHECK_THROW(string_to_double("-1e400"), conversion_error);
    }
    std::fesetround(old_mode);
  }
}

BOOST_AUTO_TEST_SUITE_END()

// XML-RPC doubles use '.' (and the peer may be in any locale), so a
// program that calls setlocale() must not change them. In de_DE or fr_FR,
// printf writes "1,5" and strtod stops at the '.' of "1.5".
namespace {

bool decimal_point_is_not_dot()
{
  const char* point = std::localeconv()->decimal_point;
  return point && std::string(point) != ".";
}

} // anonymous namespace

BOOST_AUTO_TEST_SUITE(locale_independent_doubles)

BOOST_AUTO_TEST_CASE(doubles_ignore_decimal_comma_locale)
{
  iqxmlrpc_test::Quirk_locale loc({"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8",
                                   "fr_FR.utf8", "de_DE.ISO8859-1", "de_DE"},
                                  decimal_point_is_not_dot);
  if (!loc.active()) {
    BOOST_TEST_MESSAGE("no locale with a decimal comma, doubles not checked");
    return;
  }

  BOOST_CHECK_EQUAL(double_to_string(1.5), "1.5");
  BOOST_CHECK_EQUAL(double_to_string(-0.25), "-0.25");
  BOOST_CHECK_EQUAL(double_to_string(1.5e-300), "1.5000000000000001e-300");

  BOOST_CHECK_EQUAL(string_to_double("1.5"), 1.5);
  BOOST_CHECK_EQUAL(string_to_double("-2.5e3"), -2500.0);
  BOOST_CHECK_THROW(string_to_double("1,5"), conversion_error);

  // The locale of the program is left as it was.
  BOOST_CHECK(decimal_point_is_not_dot());
}

BOOST_AUTO_TEST_SUITE_END()
