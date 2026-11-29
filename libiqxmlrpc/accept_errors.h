//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov
//  Copyright (C) 2019-2026 Yaroslav Gorbunov

#ifndef LIBIQNET_ACCEPT_ERRORS_H
#define LIBIQNET_ACCEPT_ERRORS_H

// Classes of accept() errors, used by the Acceptor. This header is not
// installed. The functions are inline so that tests can call them without
// exporting them from the library.

#include <cerrno>

#include "sysinc.h"

namespace iqnet {
namespace accept_errors {

// accept() errors about one client, or "nothing is queued": the next
// poll() tries again, and a warning would only be noise. Linux reports
// network errors of the waiting connection from accept(), and accept(2)
// says to treat them like EAGAIN; EPERM means a firewall rule refused it.
inline bool transient_error( int err )
{
#ifndef WIN32
  return err == EAGAIN || err == EWOULDBLOCK || err == EINTR ||
         err == ECONNABORTED || err == EPROTO || err == EPERM ||
         err == ENETDOWN || err == ENETUNREACH || err == EHOSTDOWN ||
         err == EHOSTUNREACH || err == ENOPROTOOPT || err == EOPNOTSUPP ||
         err == EPROTONOSUPPORT || err == ETIMEDOUT
#ifdef ENONET
         || err == ENONET
#endif
#ifdef ENOSR
         || err == ENOSR
#endif
#ifdef ESOCKTNOSUPPORT
         || err == ESOCKTNOSUPPORT
#endif
         ;
#else
  return err == WSAEWOULDBLOCK || err == WSAEINTR || err == WSAECONNRESET;
#endif
}

// accept() errors of the listening socket itself. No client causes them,
// and they do not go away, so they stop the server.
inline bool listener_error( int err )
{
#ifndef WIN32
  return err == EBADF || err == ENOTSOCK || err == EINVAL || err == EFAULT;
#else
  return err == WSAENOTSOCK || err == WSAEINVAL || err == WSAEFAULT ||
         err == WSANOTINITIALISED;
#endif
}

// Errors that freeing one descriptor can fix. Not ENOBUFS or ENOMEM:
// a free descriptor gives no memory, and it would drop a client for nothing.
inline bool out_of_descriptors( int err )
{
#ifndef WIN32
  return err == EMFILE || err == ENFILE;
#else
  return err == WSAEMFILE;
#endif
}

} // namespace accept_errors
} // namespace iqnet

#endif
