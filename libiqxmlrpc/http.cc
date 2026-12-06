//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#include "sysinc.h"

#include "http_errors.h"
#include "http_host.h"
#include "method.h"
#include "safe_math.h"
#include "version.h"

#include "num_conv.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string_view>

namespace iqxmlrpc {
namespace http {

namespace {

// Helper: convert ASCII letters to lowercase in-place. std::tolower is not
// used: it follows the locale, and in a Turkish one 'I' becomes 0xFD or
// stays 'I', so "BASIC" would not match "basic".
inline void to_lower_inplace(std::string& s) {
  std::transform(s.begin(), s.end(), s.begin(), [](char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c | 0x20) : c;
  });
}

// Helper: the whitespace of the C locale. std::isspace is not used: in
// some locales it takes a byte such as 0xA0 for a space.
inline bool is_c_space(char c) {
  return c == ' ' || (c >= '\t' && c <= '\r');
}

// Helper: check if all characters are ASCII digits. std::isdigit is not
// used: some C libraries take it from the locale's code page and accept
// bytes such as 0xB2 (superscript two).
inline bool all_digits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(),
    [](char c) { return c >= '0' && c <= '9'; });
}

// Helper: check if string starts with prefix
inline bool starts_with(const std::string& s, const char* prefix) {
  size_t len = std::strlen(prefix);
  return s.size() >= len && s.compare(0, len, prefix) == 0;
}

// Helper: check if string contains substring
inline bool contains(const std::string& s, const char* sub) {
  return s.find(sub) != std::string::npos;
}

// Helper: split string_view by whitespace, zero-allocation version
// Returns string_view tokens that reference the source string
// IMPORTANT: Source string must outlive the returned views
template<typename Container>
void split_by_whitespace_sv(Container& result, std::string_view s) {
  result.clear();
  size_t start = 0;
  size_t len = s.size();

  while (start < len) {
    // Skip leading whitespace
    while (start < len && is_c_space(s[start])) ++start;
    if (start >= len) break;

    // Find end of token
    size_t end = start;
    while (end < len && !is_c_space(s[end])) ++end;

    result.push_back(s.substr(start, end - start));
    start = end;
  }
}

// Helper: split string_view by any character in delimiters, zero-allocation version
// Returns string_view tokens that reference the source string
// IMPORTANT: Source string must outlive the returned views
template<typename Container>
void split_by_chars_sv(Container& result, std::string_view s, const char* delims) {
  result.clear();
  size_t start = 0;
  size_t len = s.size();

  while (start < len) {
    // Find next delimiter
    size_t end = s.find_first_of(delims, start);
    if (end == std::string_view::npos) end = len;

    if (end > start) {
      result.push_back(s.substr(start, end - start));
    }
    start = end + 1;
  }
}

// The characters allowed in a header name (tchar, RFC 7230, 3.2.6).
constexpr std::array<bool, 256> tchar_table = make_char_table("!#$%&'*+-.^_`|~");

// The characters allowed in a Host value: uri-host [":" port] (RFC 7230,
// 5.4), that is the RFC 3986 unreserved, pct-encoded and sub-delims
// characters, ":" and the "[" "]" of an IPv6 literal. The comma is left
// out, although RFC 3986 allows it: a proxy may read "a, b" as a list.
constexpr std::array<bool, 256> host_char_table = make_char_table("-._~%!$&'()*+;=:[]");

// SECURITY: A value must not hold a control byte other than HTAB. CR and LF
// would inject a header line. RFC 9110, 5.5 asks to reject NUL as well: a C
// API cuts "a\0b" at the NUL, while a proxy may keep all of it. The other
// control bytes (\v, \f, DEL, ...) are rejected too, as proxies treat them
// differently. Bytes from 0x80 up (obs-text) are allowed.
inline bool is_control_byte(char ch) {
  const auto c = static_cast<unsigned char>(ch);
  return (c < 0x20 && c != '\t') || c == 0x7f;
}

inline bool has_control_byte(const std::string& value) {
  return std::any_of(value.begin(), value.end(), is_control_byte);
}

// SECURITY: Validate a header before it is stored, parsed or to be sent.
// The name must be a token (RFC 7230, 3.2.6). A proxy may strip other bytes
// ("Content-Length\v") and read a header that this side stores under
// another name. The check is also on the sending side, so that a bad name
// (such as "x-foo ") fails before it is sent, not with a 400 from the
// server.
inline void validate_header(const std::string& name, const std::string& value) {
  if (name.empty())
    throw Http_header_error("empty header name");
  if (!std::all_of(name.begin(), name.end(),
                   [](unsigned char c) { return tchar_table[c]; }))
    throw Http_header_error("invalid character in header name");
  if (has_control_byte(value))
    throw Http_header_error("control character in header value");
}

// "HTTP/1." and one digit (RFC 7230, 2.6).
inline bool is_http1_version(std::string_view v) {
  return v.size() == 8 && v.compare(0, 7, "HTTP/1.") == 0 && v[7] >= '0' && v[7] <= '9';
}

// SECURITY (CWE-444): the request line must be "POST <uri> HTTP/1.x" with
// single spaces (RFC 7230, 3.1.1), and hold no control byte, not even a
// tab. A NUL or "\x01" would reach uri(), and a proxy may split a line
// with a tab or two spaces in another place, or keep "/a b" as one URI.
// parts are the words of line, as views into it.
void check_request_line(const std::string& line, const std::vector<std::string_view>& parts)
{
  if (has_control_byte(line) || line.find('\t') != std::string::npos)
    throw Http_header_error("control character in request line");

  // With no control byte left, only a space separates the words, so each
  // word must start one byte after the one before.
  const char* next = line.data();
  for (std::string_view part : parts) {
    if (part.data() != next)
      throw Http_header_error("bad request line");
    next = part.data() + part.size() + 1;
  }
  if (parts.size() != 3 || next != line.data() + line.size() + 1 ||
      !is_http1_version(parts[2]))
    throw Http_header_error("bad request line");
}

// SECURITY: a proxy that routes by Host may read "a, b" or "a b" in
// another way than the server it sends the request to.
void check_host_value(const std::string& host)
{
  if (!std::all_of(host.begin(), host.end(),
                   [](unsigned char c) { return host_char_table[c]; }))
    throw Http_header_error("invalid Host header");
}

// Appends a read to the body buffer. The buffer grows to 4x the bytes
// received, so a large body is copied a few times instead of at every
// doubling. The growth follows received bytes, not Content-Length, which
// the peer sets and the size limits (off by default) may not cap: a peer
// that sends only a header makes the reader hold nothing. The buffer does
// not grow past Content-Length (unless the peer sends more), because the
// packet keeps it while the body is parsed.
void append_body(std::string& body, const std::string& read, size_t content_length)
{
  const size_t needed = body.size() + read.size();
  if (needed > body.capacity() && !safe_math::would_overflow_mul(needed, 4))
    body.reserve(std::max(needed, std::min(content_length, 4 * needed)));
  body += read;
}

} // anonymous namespace

namespace names {
  const char crlf[]           = "\r\n";
  const char content_length[] = "content-length";
  const char content_type[]   = "content-type";
  const char connection[]     = "connection";
  const char host[]           = "host";
  const char user_agent[]     = "user-agent";
  const char server[]         = "server";
  const char date[]           = "date";
  const char authorization[]  = "authorization";
  const char expect_continue[]= "expect";
  const char transfer_encoding[] = "transfer-encoding";
} // namespace names

// SECURITY: Thread-safe static configuration for server version disclosure
// Note: Strings protected by mutex; bools/ints are atomic for lock-free reads
static std::mutex s_config_mutex;
static std::string s_custom_server_header;
static std::atomic<bool> s_hide_server_version{false};

void Header::set_server_header(const std::string& header)
{
  // SECURITY: Validate early for fail-fast behavior
  if (has_control_byte(header))
    throw Http_header_error("control character in Server header");
  std::lock_guard<std::mutex> lock(s_config_mutex);
  s_custom_server_header = header;
}

void Header::hide_server_version(bool hide)
{
  s_hide_server_version.store(hide, std::memory_order_relaxed);
}

// SECURITY: Thread-safe static configuration for HSTS and CSP headers
static std::atomic<bool> s_hsts_enabled{false};
static std::atomic<int> s_hsts_max_age{31536000};  // 1 year
static std::string s_csp_policy;

void Header::enable_hsts(bool enable, int max_age)
{
  s_hsts_enabled.store(enable, std::memory_order_relaxed);
  s_hsts_max_age.store(max_age, std::memory_order_relaxed);
}

void Header::set_content_security_policy(const std::string& policy)
{
  // SECURITY: Validate early for fail-fast behavior
  if (has_control_byte(policy))
    throw Http_header_error("control character in CSP policy");
  std::lock_guard<std::mutex> lock(s_config_mutex);
  s_csp_policy = policy;
}

namespace validator {

void unsigned_number(const std::string& val)
{
  const char errmsg[] = "bad format of numeric option";

  if (!all_digits(val))
    throw Malformed_packet(errmsg);

  try {
    num_conv::from_string<unsigned>(val);
  } catch (const num_conv::conversion_error&) {
    throw Malformed_packet(errmsg);
  }
}

void content_type(const std::string& val)
{
  std::string cont_type(val);
  to_lower_inplace(cont_type);

  if (!contains(cont_type, "text/xml"))
    throw Unsupported_content_type(cont_type);
}

void expect_continue(const std::string& val)
{
  std::string exp(val);
  to_lower_inplace(exp);

  if (!starts_with(exp, "100-continue"))
    throw Expectation_failed();
}

// SECURITY (CWE-444): Reject Transfer-Encoding to prevent HTTP request smuggling.
// libiqxmlrpc uses Content-Length framing exclusively. Allowing Transfer-Encoding
// creates CL.TE desynchronization (proxy interprets TE, backend interprets CL)
// when deployed behind a reverse proxy.
void reject_transfer_encoding(const std::string&)
{
  throw Http_header_error("Transfer-Encoding is not supported");
}

} // namespace validator


Header::Header(Verification_level lev):
  head_line_(),
  options_(),
  validators_(),
  ver_level_(lev)
{
  set_option_default(names::connection, "close");
  register_validator(names::content_length, validator::unsigned_number, HTTP_CHECK_WEAK);
  register_validator(names::expect_continue, validator::expect_continue, HTTP_CHECK_WEAK);
  register_validator(names::transfer_encoding, validator::reject_transfer_encoding, HTTP_CHECK_WEAK);
  register_validator(names::content_type, validator::content_type, HTTP_CHECK_STRICT);
}

Header::~Header() = default;

void Header::register_validator(
  const std::string& name,
  Header::Option_validator_fn fn,
  Verification_level level)
{
  Option_validator v = { level, std::move(fn) };
  validators_.insert(std::make_pair(name, v));
}

void Header::parse(const std::string& s)
{
  parse(s, false);
}

// Single-pass HTTP header parser
// Replaces 5-pass approach (split, find, trim×2, lowercase) with one scan
void Header::parse(const std::string& s, bool join_folded_lines)
{
  const char* data = s.data();
  const char* end = data + s.size();
  const char* pos = data;

  // Helper: find end of current line (returns pointer to \r or \n, or end)
  auto find_line_end = [end](const char* p) {
    while (p < end && *p != '\r' && *p != '\n') ++p;
    return p;
  };

  // Helper: skip the line end at p (CRLF, LF, or none at the end of s).
  // SECURITY (CWE-444): a CR without LF does not end a line (RFC 7230,
  // 3.5). A proxy may keep it inside the line, and the text after it is
  // then a header that only this side sees. For the same reason all lines
  // must end the way the first one does: a proxy that ends lines only at
  // CRLF joins a line that ends with a bare LF to the next one.
  const char* line_end = find_line_end(pos);
  const bool crlf_mode = line_end < end && *line_end == '\r';
  auto skip_newline = [end, crlf_mode](const char* p) {
    if (p == end)
      return p;
    const bool crlf = (*p == '\r');
    if (crlf && (p + 1 == end || p[1] != '\n'))
      throw Http_header_error("CR without LF in header");
    if (crlf != crlf_mode)
      throw Http_header_error("mixed CRLF and LF line ends in header");
    return p + (crlf ? 2 : 1);
  };

  // Helper: the text between b and e without whitespace (space or tab)
  // at its ends.
  auto is_ws = [](char c) { return c == ' ' || c == '\t'; };
  auto trimmed = [&is_ws](const char* b, const char* e) {
    while (b < e && is_ws(*b)) ++b;
    while (e > b && is_ws(*(e - 1))) --e;
    return std::string(b, e);
  };

  // Parse first line (request/response line)
  head_line_.assign(pos, line_end);
  pos = skip_newline(line_end);

  // The lowercase name of the last header line. A folded line continues
  // its value. It is empty before the first header line (set_option()
  // rejects an empty name, so it is never empty after one).
  std::string opt_name;

  // Parse header options
  while (pos < end) {
    line_end = find_line_end(pos);

    // An empty line ends the header (RFC 7230, 3). Packet_reader cuts the
    // header before it, so only a header given to the constructor directly
    // can have one. SECURITY (CWE-444): every other reader takes the text
    // after it as body, so it must not be read as headers here.
    if (pos == line_end) {
      if (skip_newline(line_end) != end)
        throw Http_header_error("text after the empty line in header");
      break;
    }

    // SECURITY (CWE-444): a line that starts with whitespace continues the
    // line before (obsolete line folding, RFC 7230, 3.2.4). A proxy may
    // join it to that line, so a server rejects it. A user agent must
    // replace the fold with a space instead, so in a response the line is
    // added to the value of the header before it.
    if (is_ws(*pos)) {
      if (!join_folded_lines || opt_name.empty())
        throw Http_header_error("header line starts with whitespace");
      std::string value = options_[opt_name];
      const std::string more = trimmed(pos, line_end);
      if (!value.empty() && !more.empty())
        value += ' ';
      value += more;
      set_option_checked(opt_name, value);
      pos = skip_newline(line_end);
      continue;
    }

    // Find colon separator
    const char* colon = pos;
    while (colon < line_end && *colon != ':') ++colon;

    if (colon == line_end)
      throw Malformed_packet("option line does not contain a colon symbol");

    // Lowercase name. set_option() checks that it is a token, so whitespace
    // before the colon (RFC 7230, 3.2.4) is rejected too.
    opt_name.assign(pos, colon);
    to_lower_inplace(opt_name);

    std::string opt_value = trimmed(colon + 1, line_end);

    // SECURITY (CWE-444): with two different Content-Length values the
    // message length is ambiguous (RFC 7230, 3.3.2 and 3.3.3). A proxy in
    // front may use the other value, and the rest of the body is then read
    // as a smuggled request. Repeated identical values are harmless.
    if (opt_name == names::content_length) {
      auto prev = options_.find(opt_name);
      if (prev != options_.end() && prev->second != opt_value)
        throw Http_header_error("conflicting Content-Length values");
    } else if ((opt_name == names::host || opt_name == names::authorization) &&
               option_exists(opt_name)) {
      // RFC 7230, 5.4: more than one Host gets 400, even with the same
      // value. A proxy that routes by Host may use another one. In the
      // same way, a proxy that checks the first Authorization would let
      // through a request that runs as the user of the second one.
      throw Http_header_error("more than one " + opt_name + " header");
    }

    set_option_checked(opt_name, opt_value);

    pos = skip_newline(line_end);
  }
}

template <class T>
T Header::get_option(const std::string& name) const
{
  auto i = options_.find(name);

  if (i == options_.end()) {
      throw Malformed_packet("Missing mandatory header option '" + name + "'.");
  }

  try {
    if constexpr (std::is_same_v<T, std::string>) {
      return i->second;
    } else {
      return num_conv::from_string<T>(i->second);
    }
  } catch (const num_conv::conversion_error&) {
    throw Malformed_packet("Header option '" + name + "' has wrong format.");
  }
}

std::string Header::get_string(const std::string& name) const
{
  return get_option<std::string>(name);
}

unsigned Header::get_unsigned(const std::string& name) const
{
  return get_option<unsigned>(name);
}

inline
void Header::set_option_checked(const std::string& name, const std::string& value)
{
  std::pair<Validators::const_iterator, Validators::const_iterator> v =
    validators_.equal_range(name);

  for (auto i = v.first; i != v.second; ++i)
  {
    if (i->second.level <= ver_level_)
      i->second.fn(value);
  }

  set_option(name, value);
}

void Header::set_option(const std::string& name, const std::string& value)
{
  validate_header(name, value);
  options_[name] = value;
}

void Header::set_option(const std::string& name, size_t value)
{
  set_option(name, num_conv::to_string(value));
}

bool Header::option_exists(const std::string& name) const
{
  return options_.find(name) != options_.end();
}

void Header::set_option_default(const std::string& name, const std::string& value)
{
  validate_header(name, value);
  // insert() is a no-op if key exists, avoiding double lookup
  options_.insert({name, value});
}

std::string Header::dump() const
{
  std::string retval = dump_head();
  // Pre-reserve space: estimate ~64 bytes per option (with overflow protection)
  if (!safe_math::would_overflow_mul(options_.size(), size_t(64))) {
    size_t options_size = options_.size() * 64;
    if (!safe_math::would_overflow_add(retval.size(), options_size) &&
        !safe_math::would_overflow_add(retval.size() + options_size, size_t(4))) {
      retval.reserve(retval.size() + options_size + 4);
    }
  }

  for (const auto& opt : options_) {
    retval += opt.first;
    retval += ": ";
    retval += opt.second;
    retval += names::crlf;
  }

  retval += names::crlf;
  return retval;
}

void Header::set_content_length(size_t len)
{
  set_option(names::content_length, len);

  if (len)
    set_option(names::content_type, "text/xml");
}

void Header::set_conn_keep_alive(bool c)
{
  set_option(names::connection, c ? "keep-alive" : "close");
}

unsigned Header::content_length() const
{
  if (!option_exists(names::content_length))
    throw Length_required();

  return get_unsigned(names::content_length);
}

bool Header::conn_keep_alive() const
{
  return get_string(names::connection) == "keep-alive";
}

bool Header::expect_continue() const
{
  return option_exists(names::expect_continue);
}

// ----------------------------------------------------------------------------
Request_header::Request_header(Verification_level lev, const std::string& to_parse):
  Header(lev),
  uri_()
{
  parse(to_parse);
  const bool has_host = option_exists(names::host);
  set_option_default(names::host, "");
  set_option_default(names::user_agent, "unknown");

  // parse method - using string_view for zero-allocation tokenization. The
  // separators are a fixed set: std::isspace depends on the locale, and may
  // take a byte such as 0xA0 for a space.
  std::vector<std::string_view> method_line;
  split_by_chars_sv(method_line, get_head_line(), " \t\v\f\r\n");

  if (method_line.empty())
    throw Bad_request();

  if (method_line[0] != "POST")
    throw Method_not_allowed();

  if (method_line.size() > 1)
    uri_ = std::string(method_line[1]);  // Only allocate when storing

  // RFC 7230, 5.4: an HTTP/1.1 request without Host gets 400. Only an
  // exact "POST <uri> HTTP/1.0" line may leave it out: a proxy may read a
  // near spelling ("http/1.1", "HTTP/1.2", an extra word) as HTTP/1.1.
  // The whole line is compared, not the tokens, so that a tab or a double
  // space between the parts is not exact either. libiqxmlrpc's own client
  // sends HTTP/1.0, and always sends Host.
  if (!has_host && get_head_line() != "POST " + uri_ + " HTTP/1.0")
    throw Http_header_error("missing Host header");

  check_request_line(get_head_line(), method_line);
  check_host_value(host());
}

Request_header::Request_header(
  const std::string& req_uri,
  const std::string& vhost,
  int port
):
  // An empty path is sent as "/" (RFC 7230, 5.3.1).
  uri_(req_uri.empty() ? "/" : req_uri)
{
  // The vhost is checked first: through an HTTP proxy it is also in the
  // URI, and the error should name it.
  std::string host_opt = vhost + ":" + std::to_string(port);
  if (!is_host_and_port(host_opt))
    throw Http_header_error("invalid vhost");

  // SECURITY: the URI goes into the request line as it is. A space, CR, LF
  // or another control byte would end the line or the request there, and
  // the rest would be read as headers or as a second request.
  if (std::any_of(uri_.begin(), uri_.end(),
                  [](unsigned char c) { return c <= 0x20 || c == 0x7f; }))
    throw Http_header_error("invalid character in URI");

  set_option(names::host, host_opt);
  set_option(names::user_agent, PACKAGE " " VERSION);
}

std::string Request_header::dump_head() const
{
  return "POST " + uri() + " HTTP/1.0" + names::crlf;
}

std::string Request_header::host() const
{
  return get_string(names::host);
}

std::string Request_header::agent() const
{
  return get_string(names::user_agent);
}

void Header::get_xheaders(iqxmlrpc::XHeaders& xheaders) const
{
  // Clear first to prevent stale headers from persisting when object is reused
  xheaders = std::map<std::string, std::string>();

  for (const auto& opt : options_) {
    xheaders[opt.first] = opt.second;
  }
}

void Header::set_xheaders(const iqxmlrpc::XHeaders& xheaders)
{
  for (const auto& header : xheaders) {
    // SECURITY (CWE-444): Content-Length framing only, see
    // reject_transfer_encoding(). XHeaders keeps names in lowercase.
    if (header.first == names::transfer_encoding)
      validator::reject_transfer_encoding(header.second);
    set_option(header.first, header.second);
  }
}

bool Request_header::has_authinfo() const
{
  return option_exists(names::authorization);
}

void Request_header::get_authinfo(std::string& user, std::string& pw) const
{
  if (!has_authinfo())
    throw Unauthorized();

  // Using string_view for zero-allocation tokenization
  // authstring must persist since string_views reference it
  std::vector<std::string_view> v;
  std::string authstring = get_string(names::authorization);
  split_by_chars_sv(v, authstring, " \t");

  if (v.size() != 2)
    throw Unauthorized();

  // Need to convert to string for lowercase comparison
  std::string auth_type(v[0]);
  to_lower_inplace(auth_type);
  if (auth_type != "basic")
    throw Unauthorized();

  std::unique_ptr<Binary_data> bin_authinfo( Binary_data::from_base64(std::string(v[1])) );
  std::string data = bin_authinfo->get_data();

  size_t colon_pos = data.find(':');
  if (colon_pos == std::string::npos) {
    user = std::move(data);
    pw.clear();
  } else {
    user = data.substr(0, colon_pos);
    pw = data.substr(colon_pos + 1);
  }
}

void Request_header::set_authinfo(const std::string& u, const std::string& p)
{
  // SECURITY: the server splits "user:password" at the first colon
  // (RFC 7617, 2), so a user name with a colon would reach it as another
  // user. Neither part may hold a control character.
  if (u.find(':') != std::string::npos)
    throw Http_header_error("colon in user name");
  const auto is_ctl = [](unsigned char c) { return c < 0x20 || c == 0x7f; };
  if (std::any_of(u.begin(), u.end(), is_ctl) || std::any_of(p.begin(), p.end(), is_ctl))
    throw Http_header_error("control character in user name or password");

  std::string h = u + ":" + p;
  std::unique_ptr<Binary_data> bin_authinfo( Binary_data::from_data(h) );
  set_option( names::authorization, "Basic " + bin_authinfo->get_base64() );
}

// ---------------------------------------------------------------------------
Response_header::Response_header(Verification_level lev, const std::string& to_parse):
  Header(lev),
  code_(0),
  phrase_()
{
  parse(to_parse, true);
  set_option_default(names::server, "unknown");

  // parse response - using string_view for zero-allocation tokenization
  std::vector<std::string_view> resp_line;
  split_by_whitespace_sv(resp_line, get_head_line());

  if (resp_line.size() < 2) {
    throw Malformed_packet("Bad response");
  }

  // The line starts with exactly "HTTP/1.x " (RFC 7230, 3.1.2).
  const std::string& line = get_head_line();
  if (line.size() < 9 || !is_http1_version(std::string_view(line).substr(0, 8)) ||
      line[8] != ' ')
    throw Malformed_packet("Bad response version");

  // RFC 7230, 3.1.2: the status code is exactly 3 digits, right after the
  // space, and a space or the end of the line follows. The split above
  // skips any whitespace, so it would take "HTTP/1.1 \v200" too.
  const std::string_view status = std::string_view(line).substr(9, 3);
  if (status.size() != 3 || !all_digits(status) || (line.size() > 12 && line[12] != ' '))
    throw Malformed_packet("Bad response status code");
  code_ = (status[0] - '0') * 100 + (status[1] - '0') * 10 + (status[2] - '0');

  // The reason phrase is the rest of the line and may hold spaces
  // ("Not Found"): from its first word to the end of its last one.
  if (resp_line.size() > 2) {
    const std::string_view last = resp_line.back();
    phrase_.assign(resp_line[2].data(), last.data() + last.size());
  }
}

Response_header::Response_header( int c, const std::string& p ):
  code_(c),
  phrase_(p)
{
  // SECURITY: the phrase may come from another server, when a method lets
  // its Error_response go, or from the application. A control byte would
  // reach the status line: CR LF would start a header, and a NUL cut a
  // short phrase in dump_head() but was sent as is in a long one.
  std::replace_if(phrase_.begin(), phrase_.end(), is_control_byte, ' ');

  set_option(names::date, current_date());

  // SECURITY: Allow hiding or customizing server version disclosure
  // Use atomic load for bool, mutex-protected copy for string
  if (!s_hide_server_version.load(std::memory_order_relaxed)) {
    std::string server_header;
    {
      std::lock_guard<std::mutex> lock(s_config_mutex);
      server_header = s_custom_server_header;
    }
    // NOLINTNEXTLINE(bugprone-branch-clone) - false positive: different string arguments
    if (server_header.empty()) {
      set_option(names::server, PACKAGE " " VERSION);
    } else {
      set_option(names::server, server_header);
    }
  }

  // SECURITY: Add standard security headers for defense-in-depth
  // These protect against content type sniffing and framing attacks
  set_option("x-content-type-options", "nosniff");
  set_option("x-frame-options", "DENY");
  set_option("cache-control", "no-store");

  // SECURITY: Optional HSTS header (only enable for HTTPS servers)
  if (s_hsts_enabled.load(std::memory_order_relaxed)) {
    set_option("strict-transport-security",
               "max-age=" + std::to_string(s_hsts_max_age.load(std::memory_order_relaxed)));
  }

  // SECURITY: Optional Content-Security-Policy header
  {
    std::lock_guard<std::mutex> lock(s_config_mutex);
    if (!s_csp_policy.empty()) {
      set_option("content-security-policy", s_csp_policy);
    }
  }
}

std::string Response_header::current_date()
{
  // Cache the formatted date string. The IMF-fixdate format (RFC 9110,
  // Section 5.6.7) has second-level resolution, so the string is identical
  // within the same wall-clock second. It is built with snprintf (not
  // boost::posix_time) to avoid expensive std::locale construction.
  static std::mutex s_mutex;
  static bool s_cache_valid{false};
  static std::time_t s_cached_time{};
  static std::string s_cached_date;

  std::lock_guard<std::mutex> lock(s_mutex);
  std::time_t now = std::time(nullptr);

  // Fallback for time/formatting failures: return cached value or epoch string.
  auto fallback = [&]() -> std::string {
    if (s_cached_date.empty())
      s_cached_date = "Thu, 01 Jan 1970 00:00:00 GMT";
    return s_cached_date;
  };

  if (now == static_cast<time_t>(-1)) {
    return fallback();
  }

  if (s_cache_valid && now == s_cached_time) {
    return s_cached_date;
  }

  std::tm gmt{};
#ifdef _WIN32
  bool gmt_ok = (gmtime_s(&gmt, &now) == 0);
#else
  bool gmt_ok = (gmtime_r(&now, &gmt) != nullptr);
#endif
  if (!gmt_ok) {
    return fallback();
  }

  // The names are English in every locale (RFC 9110, 5.6.7): strftime's
  // %a and %b follow LC_TIME, which a program may set with setlocale().
  static const char* const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (gmt.tm_wday < 0 || gmt.tm_wday > 6 || gmt.tm_mon < 0 || gmt.tm_mon > 11) {
    return fallback();
  }

  // "Fri, 10 Jan 2026 12:30:45 GMT" = 29 chars + null (4-digit year).
  // A 5+ digit year does not fit, and the fallback is used.
  char buf[30];
  int len = std::snprintf(buf, sizeof(buf), "%s, %02d %s %04d %02d:%02d:%02d GMT",
                          days[gmt.tm_wday], gmt.tm_mday, months[gmt.tm_mon],
                          gmt.tm_year + 1900, gmt.tm_hour, gmt.tm_min, gmt.tm_sec);

  if (len <= 0 || len >= static_cast<int>(sizeof(buf))) {
    return fallback();
  }

  s_cached_date.assign(buf, static_cast<size_t>(len));
  s_cached_time = now;
  s_cache_valid = true;
  return s_cached_date;
}

std::string Response_header::dump_head() const
{
  // Use snprintf instead of ostringstream for performance (M4 optimization)
  // Avoids allocation overhead and locale baggage (~3x faster)
  char buf[128];
  int len = snprintf(buf, sizeof(buf), "HTTP/1.1 %d %s\r\n",
                     code(), phrase().c_str());
  if (len >= 0 && len < static_cast<int>(sizeof(buf))) {
    return std::string(buf, static_cast<size_t>(len));
  }
  // Fallback to string concatenation for long phrases or encoding errors
  // Preserves original status code instead of silently changing to 500
  return "HTTP/1.1 " + std::to_string(code()) + " " + phrase() + "\r\n";
}

std::string Response_header::server() const
{
  return get_string(names::server);
}

// ---------------------------------------------------------------------------
Packet::Packet( Header* h, const std::string& co ):
  header_(h),
  content_(co)
{
  header_->set_content_length(content_.length());
}

Packet::Packet( Header* h, std::string&& co ):
  header_(h),
  content_(std::move(co))
{
  header_->set_content_length(content_.length());
}

Packet::Packet( std::unique_ptr<Header> h, std::string&& co ):
  Packet( h.release(), std::move(co) )
{
}

Packet::~Packet() = default;

void Packet::set_keep_alive( bool keep_alive )
{
  header_->set_conn_keep_alive( keep_alive );
}

// ---------------------------------------------------------------------------
void Packet_reader::clear()
{
  header.reset();
  content_cache.erase();
  header_cache.erase();
  constructed = false;
  total_sz = 0;
  continue_sent_ = false;  // the next request may expect its own "100"
  // reading_response_ intentionally NOT reset: it reflects the reader's role
  // (client-side vs server-side), which persists across packets on a connection.
}

void Packet_reader::check_sz( size_t sz )
{
  if( !pkt_max_sz )
    return;

  if (header) {
    // Use safe arithmetic to prevent integer overflow when summing sizes
    size_t total_expected;
    if (safe_math::would_overflow_add(header->content_length(), header_cache.length())) {
      if (reading_response_) throw Response_too_large();
      else throw Request_too_large();
    }
    total_expected = header->content_length() + header_cache.length();
    if (total_expected >= pkt_max_sz) {
      if (reading_response_) throw Response_too_large();
      else throw Request_too_large();
    }
  }

  // Use safe arithmetic for cumulative size tracking
  if (safe_math::would_overflow_add(total_sz, sz)) {
    if (reading_response_) throw Response_too_large();
    else throw Request_too_large();
  }
  total_sz += sz;
  if( total_sz >= pkt_max_sz ) {
    if (reading_response_) throw Response_too_large();
    else throw Request_too_large();
  }
}

bool Packet_reader::read_header( const std::string& s )
{
  header_cache += s;

  // The header ends at the first empty line (RFC 7230, 3). A line may end
  // with CRLF or with LF alone (3.5). SECURITY (CWE-444): all lines, the
  // empty one too, must end the way the first line ends. With mixed line
  // ends a proxy that ends lines only at CRLF and one that also ends them
  // at LF find the end of the header in different places, and body bytes
  // become headers on one side. Header::parse() checks the lines again;
  // the check here also covers the empty line, which is cut off.
  size_t sep_pos = std::string::npos;
  size_t content_start = 0;

  auto ends_with_cr = [this](size_t lf) {
    return lf > 0 && header_cache[lf - 1] == '\r';
  };
  size_t lf = header_cache.find('\n');
  const bool crlf = lf != std::string::npos && ends_with_cr(lf);

  // The empty line is an LF right after the line end before it.
  const size_t empty_line_len = crlf ? 2 : 1;
  for (size_t prev = std::string::npos; lf != std::string::npos;
       prev = lf, lf = header_cache.find('\n', lf + 1))
  {
    if (ends_with_cr(lf) != crlf)
      throw Http_header_error("mixed CRLF and LF line ends in header");

    if (prev != std::string::npos && lf - prev == empty_line_len) {
      sep_pos = crlf ? prev - 1 : prev;
      content_start = lf + 1;
      break;
    }
  }

  // SECURITY: Check header size limit to prevent header-based DoS attacks
  if (header_max_sz) {
    // NOLINTNEXTLINE(bugprone-branch-clone) - false positive: different size conditions
    if (sep_pos == std::string::npos) {
      // No separator found yet - if accumulated data exceeds limit, reject
      // (headers alone shouldn't be this big)
      if (header_cache.length() > header_max_sz) {
        if (reading_response_) throw Response_too_large();
        else throw Request_too_large();
      }
    } else {
      // Separator found - check actual header size
      if (sep_pos > header_max_sz) {
        if (reading_response_) throw Response_too_large();
        else throw Request_too_large();
      }
    }
  }

  if (sep_pos == std::string::npos)
    return false;

  content_cache.append(header_cache, content_start, std::string::npos);
  header_cache.erase(sep_pos);
  // The block may hold whole reads, body bytes too. Without this the
  // reader keeps it while the connection waits for the next request:
  // clear() empties the string but keeps its block. The cost is one small
  // allocation per request; on a keep-alive connection the first read of
  // the next request then allocates again.
  header_cache.shrink_to_fit();
  return true;
}

template <class Header_type>
std::unique_ptr<Packet> Packet_reader::read_packet( const std::string& s, bool hdr_only )
{
  if( constructed )
    clear();

  check_sz( s.length() );

  if( !header )
  {
    if( s.empty() )
      throw http::Malformed_packet();

    if (read_header(s))
    {
      header = std::make_unique<Header_type>(ver_level_, header_cache);
      // check_sz() above ran before Content-Length was known. Check it
      // now, so that a request over the limit gets its error before the
      // server answers "Expect: 100-continue" (RFC 7231, 5.1.1).
      if( !hdr_only )
        check_sz( 0 );
    }
  }
  else
    append_body( content_cache, s, header->content_length() );

  if( header )
  {
    if ( hdr_only )
    {
      // Set before the packet is built: if building it throws, the next
      // read still starts a new packet.
      constructed = true;
      return std::make_unique<Packet>( std::move(header), std::string() );
    }

    bool ready = (header->content_length() == 0 && s.empty()) ||
                 content_cache.length() >= header->content_length();

    if( ready )
    {
      content_cache.erase( header->content_length(), std::string::npos );
      constructed = true;
      // The packet takes the buffer, so the body is not held twice while
      // it is parsed; clear() empties content_cache for the next packet.
      return std::make_unique<Packet>( std::move(header), std::move(content_cache) );
    }
  }

  return nullptr;
}

bool Packet_reader::expect_continue() const
{
  return header && header->expect_continue() && !continue_sent_;
}

void Packet_reader::set_continue_sent()
{
  continue_sent_ = true;
}

std::unique_ptr<Packet> Packet_reader::read_request( const std::string& s )
{
  return read_packet<Request_header>(s);
}

std::unique_ptr<Packet> Packet_reader::read_response( const std::string& s, bool hdr_only )
{
  return read_packet<Response_header>(s, hdr_only);
}

} // namespace http
} // namespace iqxmlrpc

// vim:ts=2:sw=2:et
