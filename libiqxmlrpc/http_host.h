//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef LIBIQXMLRPC_HTTP_HOST_H
#define LIBIQXMLRPC_HTTP_HOST_H

// The check of a host and port that the client sends. This header is not
// installed. The functions are inline so that tests can call them without
// exporting them from the library.

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

namespace iqxmlrpc {
namespace http {

//! A table of the bytes that are letters, digits or in extra. http.cc
//! builds its header name and Host tables with it too.
constexpr std::array<bool, 256> make_char_table(const char* extra)
{
  std::array<bool, 256> table{};
  for (int c = '0'; c <= '9'; ++c) table[c] = true;
  for (int c = 'a'; c <= 'z'; ++c) table[c] = true;
  for (int c = 'A'; c <= 'Z'; ++c) table[c] = true;
  for (const char* p = extra; *p; ++p)
    table[static_cast<unsigned char>(*p)] = true;
  return table;
}

// The characters of a host name or IPv4 address: the RFC 3986 unreserved,
// pct-encoded and sub-delims characters, without the comma (a proxy may
// read "a, b" as a list). An IP literal in "[ ]" may also hold ':'.
// inline: is_host_and_port() is inline, so every file must see one object.
inline constexpr std::array<bool, 256> reg_name_char_table = make_char_table("-._~%!$&'()*+;=");
inline constexpr std::array<bool, 256> ip_literal_char_table = make_char_table("-._~%!$&'()*+;=:");

//! True if value is uri-host [":" port] (RFC 7230, 5.4): a host name or
//! IPv4 address, or an IP literal in "[ ]", then an optional ":" and digits.
/*! SECURITY: the client puts its host into the Host header, the absolute
    URI of an HTTP proxy and the CONNECT line of an HTTPS proxy. A ':', '/'
    or '@' in the host would move the place where the port starts, and a
    proxy may then connect to another port or host.
*/
inline bool is_host_and_port(std::string_view value)
{
  const bool literal = !value.empty() && value.front() == '[';
  std::string_view host;
  std::string_view port;
  if (literal) {
    const std::size_t close = value.find(']');
    if (close == std::string_view::npos || close == 1)
      return false;
    host = value.substr(1, close - 1);
    port = value.substr(close + 1);
  } else {
    const std::size_t colon = value.find(':');
    host = value.substr(0, colon);
    if (colon != std::string_view::npos)
      port = value.substr(colon);
  }

  const auto& table = literal ? ip_literal_char_table : reg_name_char_table;
  const auto in_table = [&table](unsigned char c) { return table[c]; };
  const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
  return std::all_of(host.begin(), host.end(), in_table) &&
         (port.empty() ||
          (port.front() == ':' && std::all_of(port.begin() + 1, port.end(), is_digit)));
}

} // namespace http
} // namespace iqxmlrpc

#endif
