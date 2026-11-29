//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef LIBIQNET_ACCEPTOR_H
#define LIBIQNET_ACCEPTOR_H

#include "inet_addr.h"
#include "reactor.h"
#include "socket.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace iqnet {

class Accepted_conn_factory;
class Firewall_base;

//! An implementation of pattern that separates TCP-connection
//! establishment from connection handling.
/*!
    Acceptor binds server-side socket to specified bind_addr
    and waits for incoming connections. When incoming connection
    is occured the Acceptor is using instance of Connection_factory
    to create a specific connection handler.
*/
class LIBIQXMLRPC_API Acceptor: public Event_handler {
public:
  //! Receives the text of a warning (see set_error_log()).
  typedef std::function<void(const std::string&)> Error_log;

private:
  enum Warning : std::uint8_t { DROPPED_CONNECTION, ACCEPT_FAILED, SETUP_FAILED, WARNING_KINDS };
  typedef std::optional<std::chrono::steady_clock::time_point> Time;

  Socket sock;
  Accepted_conn_factory *factory;
  Reactor_base *reactor;
  std::shared_ptr<Firewall_base> firewall;
  //! Spare descriptor, freed to accept and drop one connection
  //! when accept() fails with "too many open files" (-1 if none).
  int reserve_fd_ = -1;
  Error_log error_log_;
  std::array<Time, WARNING_KINDS> last_warning_{};

public:
  Acceptor( const iqnet::Inet_addr& bind_addr, Accepted_conn_factory*, Reactor_base* );
  ~Acceptor() override;

  Acceptor(const Acceptor&) = delete;
  Acceptor& operator=(const Acceptor&) = delete;

  void set_firewall( std::shared_ptr<Firewall_base> );

  //! Sets where warnings about failed accepts go; by default, to stderr.
  //! Clients can cause them, so each kind of warning is written at most
  //! once per second.
  void set_error_log( Error_log );

  void handle_input( bool& ) override;

protected:
  void finish() override {}
  Socket::Handler get_handler() const override { return sock.get_handler(); }

  void accept();
  void listen();

private:
  void start_connection( Socket& );
  void accept_failed( int err );
  int shed_one_connection();
  //! Writes the text that make_text() returns. Defined in acceptor.cc.
  template <class Make_text>
  void warn( Warning, Make_text make_text ) noexcept;
};

} // namespace iqnet

#endif
