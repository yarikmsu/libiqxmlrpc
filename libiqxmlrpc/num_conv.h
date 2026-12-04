//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef LIBIQXMLRPC_NUM_CONV_H
#define LIBIQXMLRPC_NUM_CONV_H

#include <cerrno>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

// libstdc++ before GCC 12 has from_chars for double, but it rejects every
// subnormal value as out of range, so it is not used there.
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && \
    !(defined(_GLIBCXX_RELEASE) && _GLIBCXX_RELEASE < 12)
#define IQXMLRPC_HAS_FLOAT_CHARCONV 1
#elif defined(_WIN32) || defined(__GLIBC__)
#include <locale.h>
#elif defined(__APPLE__) || defined(__FreeBSD__)
#include <locale.h>
#include <xlocale.h>
#endif

namespace iqxmlrpc {
namespace num_conv {

// Exception for conversion errors
class conversion_error : public std::runtime_error {
public:
  explicit conversion_error(const char* msg) : std::runtime_error(msg) {}
};

// Integer to string conversion
// Use std::to_string which is well-optimized in modern standard libraries
template<typename T>
inline std::string to_string(T value) {
  static_assert(std::is_integral_v<T>, "to_string requires integral type");
  return std::to_string(value);
}

#if !defined(IQXMLRPC_HAS_FLOAT_CHARCONV)
namespace detail {

// XML-RPC doubles use '.', but printf and strtod follow LC_NUMERIC: after
// setlocale(LC_ALL, "de_DE.UTF-8") they write and expect "1,5". Where
// std::to_chars and std::from_chars for double are missing or not used
// (GCC before 12, Apple libc++), the C locale is given to the *_l
// functions instead. Other C libraries (NetBSD, OpenBSD) may lack them,
// so there the plain functions are still used, and a program must keep
// LC_NUMERIC as "C".
#if defined(_WIN32)
inline _locale_t c_locale() {
  static const _locale_t loc = _create_locale(LC_ALL, "C");
  return loc;
}
#elif defined(__GLIBC__) || defined(__APPLE__) || defined(__FreeBSD__)
inline locale_t c_locale() {
  static const locale_t loc = newlocale(LC_ALL_MASK, "C", nullptr);
  return loc;
}
#endif

// printf("%.17g") in the C locale.
inline int format_double_c(char* buf, size_t size, double value) {
#if defined(_WIN32)
  if (c_locale())
    return _snprintf_l(buf, size, "%.17g", c_locale(), value);
#elif defined(__APPLE__) || defined(__FreeBSD__)
  if (c_locale())
    return snprintf_l(buf, size, c_locale(), "%.17g", value);
#elif defined(__GLIBC__)
  // glibc has no snprintf_l: set the C locale for this thread during the
  // call. uselocale() does not change other threads or setlocale().
  if (c_locale()) {
    const locale_t old = uselocale(c_locale());
    const int len = std::snprintf(buf, size, "%.17g", value);
    uselocale(old);
    return len;
  }
#endif
  return std::snprintf(buf, size, "%.17g", value);
}

// strtod() in the C locale.
inline double parse_double_c(const char* str, char** end) {
#if defined(_WIN32)
  if (c_locale())
    return _strtod_l(str, end, c_locale());
#elif defined(__GLIBC__) || defined(__APPLE__) || defined(__FreeBSD__)
  if (c_locale())
    return strtod_l(str, end, c_locale());
#endif
  return std::strtod(str, end);
}

} // namespace detail
#endif

// Double to string with 17 significant digits ("%.17g"), so the value
// reads back the same; std::to_string has only 6 digits after the point.
inline std::string double_to_string(double value) {
  char buf[32];
#if defined(IQXMLRPC_HAS_FLOAT_CHARCONV)
  // Same text as printf("%.17g") in the C locale.
  auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value,
                                 std::chars_format::general, 17);
  if (ec != std::errc()) {
    throw conversion_error("to_chars failed for double");
  }
  return std::string(buf, ptr);
#else
  int len = detail::format_double_c(buf, sizeof(buf), value);
  if (len < 0 || len >= static_cast<int>(sizeof(buf))) {
    throw conversion_error("snprintf failed for double");
  }
  return std::string(buf, static_cast<size_t>(len));
#endif
}

// String to integer using std::from_chars (string_view version - zero allocation)
// This is the primary implementation that works directly with character ranges.
// Throws: conversion_error if parsing fails (empty, invalid, overflow, trailing chars)
// Exception guarantee: Strong (no side effects on failure)
template<typename T>
inline T from_string(std::string_view str) {
  static_assert(std::is_integral_v<T>, "from_string requires integral type");
  T value{};
  const char* first = str.data();
  const char* last = first + str.size();
  auto [ptr, ec] = std::from_chars(first, last, value);
  if (ec != std::errc() || ptr != last) {
    throw conversion_error("from_chars failed");
  }
  return value;
}

// String to integer using std::from_chars (std::string overload)
// Delegates to the string_view version for consistency
template<typename T>
inline T from_string(const std::string& str) {
  return from_string<T>(std::string_view(str));
}

// String to double
inline double string_to_double(const std::string& str) {
#if defined(IQXMLRPC_HAS_FLOAT_CHARCONV)
  double value{};
  const char* first = str.data();
  const char* last = first + str.size();
  auto [ptr, ec] = std::from_chars(first, last, value);
  if (ec != std::errc() || ptr != last) {
    throw conversion_error("from_chars failed for double");
  }
  return value;
#else
  // Fallback: strtod is still faster than lexical_cast
  char* end = nullptr;
  errno = 0;
  double value = detail::parse_double_c(str.c_str(), &end);
  // ERANGE also comes for a subnormal value, which from_chars accepts.
  // Any other value is out of range: 0, infinity, or DBL_MAX in a
  // directed rounding mode.
  if (end != str.c_str() + str.size() ||
      (errno == ERANGE && std::fpclassify(value) != FP_SUBNORMAL)) {
    throw conversion_error("strtod failed");
  }
  return value;
#endif
}

} // namespace num_conv
} // namespace iqxmlrpc

#endif // LIBIQXMLRPC_NUM_CONV_H
