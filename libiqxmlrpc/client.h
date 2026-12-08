//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef IQXMLRPC_CLIENT_H
#define IQXMLRPC_CLIENT_H

#include "connector.h"
#include "parse_depth.h"
#include "request.h"
#include "response.h"

#include <memory>
#include <optional>

namespace iqxmlrpc {

class Client_connection;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4251)
#endif

//! Client base class.
//! It is responsible for performing RPC calls and connection management.
class LIBIQXMLRPC_API Client_base {
public:
  Client_base(const Client_base&) = delete;
  Client_base& operator=(const Client_base&) = delete;

  Client_base(
    const iqnet::Inet_addr& addr,
    const std::string& uri,
    const std::string& vhost
  );

  virtual ~Client_base();

  //! Perform Remote Procedure Call
  /*! \throws Client_request_error if the request cannot be built: a URI
      with a space or a control byte; a vhost, Host X-header or (through
      an HTTPS proxy) target host that is not a host name, an IPv4 address
      or an IP literal; an X-header that is not a valid header; a
      Transfer-Encoding or Expect X-header; a user name with a colon; or a
      control character in the user name or password.
      The connection may be opened, but no request is sent.
      \throws http::Error_response if the server replies with a status
      other than 200. A bad response may throw a subclass of it too (such
      as http::Http_header_error, http::Length_required or
      http::Expectation_failed), whose code then describes the response,
      not a status sent by the server.
      \throws http::Malformed_packet, http::Response_too_large,
      Client_timeout, iqnet::network_error or an SSL error for a bad or
      missing response, and a parse error for a response body that is
      not valid XML-RPC.
  */
  Response execute( const std::string&, const Param_list&, const XHeaders& xheaders = XHeaders() );

  //! Perform Remote Procedure Call with only one parameter transfered
  Response execute( const std::string& method, const Value& val )
  {
    Param_list pl;
    pl.push_back( val );
    return execute( method, pl );
  }

  //! Set address where actually connect to. For HTTPS the client opens a
  //! tunnel with CONNECT; with keep-alive, the next calls reuse the tunnel.
  void set_proxy(const iqnet::Inet_addr&);

  //! Set connection timeout
  /*! \param seconds TO value in seconds, negative number means infinity.
  */
  void set_timeout( int seconds );

  //! Set connection keep-alive flag
  void set_keep_alive( bool keep_alive );

  //! Set data for HTTP Basic authentication
  void set_authinfo(const std::string& user, const std::string& password);

  void set_xheaders(const XHeaders& xheaders);

  //! Set expected hostname for SSL certificate verification.
  /*! Each client instance stores its own hostname, avoiding the shared-state
      race in Ctx::set_expected_hostname(). Each connection will verify
      the server certificate against this hostname independently
      (when Ctx-level hostname verification is enabled via
      Ctx::set_hostname_verification(true)).
      \param hostname The expected server hostname (e.g. "example.com")
  */
  void set_expected_hostname(const std::string& hostname);

  //! Set maximum response size the client will accept.
  /*! Limits the total HTTP response (headers + body) the client buffers
      from the server.  Throws http::Response_too_large if a response
      exceeds this limit.  The check is enforced incrementally as data
      arrives, so the client limits buffering to approximately \p sz
      bytes (up to one 64 KB read-buffer chunk beyond the limit).
      \param sz Maximum response size in bytes. 0 means unlimited (default).

      \note When using an HTTPS proxy, this limit also applies to the
      proxy CONNECT handshake response.  Avoid setting the limit below
      ~1 KB when using proxies.

      \note On keep-alive connections, a Response_too_large exception
      automatically invalidates the cached connection so the next
      request starts on a clean socket.

      \sa http::Response_too_large
  */
  void set_max_response_sz(size_t sz);

  //! Get the maximum response size the client will accept.
  /*! \return Maximum response size in bytes. 0 means unlimited. */
  size_t get_max_response_sz() const;

  //! Set the maximum XML nesting depth of a response.
  /*! The root element <methodResponse> is at depth 0, and each array or
      struct level adds 3. A deeper response makes execute() throw
      Parse_depth_error, and a keep-alive connection is closed.
      \param depth Default DEFAULT_MAX_PARSE_DEPTH (32).
      \throws std::invalid_argument unless MIN_PARSE_DEPTH_LIMIT (6)
      <= depth <= MAX_PARSE_DEPTH_LIMIT (256); see parse_depth.h.
  */
  void set_max_parse_depth(int depth);

  //! Get the maximum XML nesting depth of a response.
  int get_max_parse_depth() const;

protected:
  int timeout() const;
  const std::string& expected_hostname() const;

private:
  virtual void do_set_proxy( const iqnet::Inet_addr& ) = 0;
  virtual Client_connection* get_connection() = 0;

  friend class Auto_conn;
  class Impl;

  std::unique_ptr<Impl> impl_;
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

//! Template of concrete client class.
//! It is responsible for conneciton establishment
//! (i.e. initialization of a concrete transport).
template <class TRANSPORT>
class Client: public iqxmlrpc::Client_base {
public:
  /*! \param addr Actual server address;
      \param uri  Requested URI (default "/RPC");
      \param vhost Requested virtual host (by default calculated form addr).
  */
  explicit Client(
    const iqnet::Inet_addr& addr,
    const std::string& uri   = "/RPC",
    const std::string& vhost = ""
  ):
    Client_base(addr, uri, vhost),
    ctr(addr),
    proxy_ctr() {}

private:
  void do_set_proxy(const iqnet::Inet_addr& addr) override
  {
    proxy_ctr = iqnet::Connector<Proxy_connection>(addr);
  }

  Client_connection* get_connection() override
  {
    if (proxy_ctr) {
      proxy_ctr->set_expected_hostname(expected_hostname());
      return proxy_ctr->connect(timeout());
    }

    ctr.set_expected_hostname(expected_hostname());
    return ctr.connect(timeout());
  }

  iqnet::Connector<TRANSPORT> ctr;

  typedef typename TRANSPORT::Proxy_connection Proxy_connection;
  std::optional<iqnet::Connector<Proxy_connection>> proxy_ctr;
};

} // namespace iqxmlrpc

#endif
// vim:ts=2:sw=2:et
