//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef LIBIQNET_SOCKET_H
#define LIBIQNET_SOCKET_H

#include "inet_addr.h"

namespace iqnet
{

//! Relatively portable socket class.
class LIBIQXMLRPC_API Socket {
public:
#ifdef _WINDOWS
  typedef SOCKET Handler;
#else
  typedef int Handler;
#endif //_WINDOWS

private:
  Handler sock;
  Inet_addr peer;

public:
  //! Creates TCP, reusable socket.
  Socket();
  //! Create object from existing socket handler.
  Socket( Handler, const Inet_addr& );
  //! Destructor. Does not close actual socket.
  //! Socket uses explicit close() for resource management to support
  //! value semantics and ownership transfer (e.g., from accept()).
  // coverity[autosar_cpp14_a15_5_1_violation : FALSE_POSITIVE]
  // coverity[CTOR_DTOR_LEAK : FALSE_POSITIVE]
  virtual ~Socket() = default;

  Handler get_handler() const { return sock; }

  //! Check if socket handler is valid (not closed/uninitialized).
  bool is_valid() const {
#ifdef _WINDOWS
    return sock != INVALID_SOCKET;
#else
    return sock != -1;
#endif
  }

  void shutdown();
  void close();

  //! Forgets the handler without closing it, and returns it. Use it when
  //! another object has taken over the socket and will close it.
  Handler release()
  {
    const Handler h = sock;
#ifdef _WINDOWS
    sock = INVALID_SOCKET;
#else
    sock = -1;
#endif
    return h;
  }

  //! \note Does not disable non-blocking mode under UNIX.
  void set_non_blocking( bool );

  //! Enable/disable TCP_NODELAY (Nagle's algorithm).
  //! Recommended for RPC workloads to reduce latency.
  void set_nodelay( bool enable );

  /*! \b Can \b not cause SIGPIPE signal. */
  virtual size_t send( const char*, size_t );
  virtual void send_shutdown( const char*, size_t );
  /*! \b Can \b not cause SIGPIPE signal. */
  virtual size_t recv( char*, size_t );

  void   bind( const Inet_addr& addr );
  void   listen( unsigned backlog = 5 );
  //! Throws network_error on failure, also when the peer address cannot
  //! be allocated (ENOMEM). See try_accept().
  Socket accept();
  //! Accepts a connection without throwing. On success fills \a accepted
  //! and returns true. On failure returns false and sets \a sys_errno
  //! to a platform error code (including failure to allocate the peer address).
  bool   try_accept( Socket& accepted, int& sys_errno );
  bool   connect( const iqnet::Inet_addr& );

  //! Returns an inet addr the socket asscociated with.
  Inet_addr get_addr() const;

  //! Returns peer addr of connected or accepted socket.
  const Inet_addr& get_peer_addr() const { return peer; }

  //! Returns last error occured with socket.
  int get_last_error();
};

} // namespace iqnet

#endif
