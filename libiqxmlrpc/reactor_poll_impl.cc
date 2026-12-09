//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#include "config.h"

#ifdef HAVE_POLL
#include "reactor_poll_impl.h"

#include <deque>
#include <sys/poll.h>
#include <vector>

using namespace iqnet;

typedef Reactor_base::HandlerStateList HandlerStateList;

struct Reactor_poll_impl::Impl {
  typedef std::vector<struct pollfd> Pollfd_vec;
  Pollfd_vec pfd;

  Impl() : pfd() {}
};

Reactor_poll_impl::Reactor_poll_impl():
  impl(new Impl)
{
}

Reactor_poll_impl::~Reactor_poll_impl()
{
  delete impl;
}

void Reactor_poll_impl::reset(const HandlerStateList& in)
{
  impl->pfd.clear();

  for (const auto& h : in)
  {
    short events = (h.mask & Reactor_base::INPUT) ? POLLIN : 0;
    events |= (h.mask & Reactor_base::OUTPUT) ? POLLOUT : 0;
    struct pollfd sfd = { h.fd, events, 0 };
    impl->pfd.push_back(sfd);
  }
}

bool Reactor_poll_impl::poll(HandlerStateList& out, Reactor_base::Timeout to_ms)
{
  do {
    int code = ::poll( &impl->pfd[0], impl->pfd.size(), to_ms );

    if( code < 0 )
    {
      if (errno == EINTR)
        continue;

      throw network_error( "poll()" );
    }

    if( !code )
      return false;

    break;  // Success - exit loop to process results
  } while (true);

  for (const auto& pfd_entry : impl->pfd)
  {
    if( pfd_entry.revents )
    {
      Reactor_base::HandlerState hs(pfd_entry.fd);
      hs.revents |= (pfd_entry.revents & POLLIN)  ? Reactor_base::INPUT : 0;
      hs.revents |= (pfd_entry.revents & POLLOUT) ? Reactor_base::OUTPUT : 0;
      hs.revents |= (pfd_entry.revents & POLLERR) ? Reactor_base::OUTPUT : 0;
      hs.revents |= (pfd_entry.revents & POLLHUP) ? Reactor_base::OUTPUT : 0;
      // POLLNVAL alone means the descriptor is not open. Pass it on as the
      // event that the handler waits for, so that its I/O call fails with
      // EBADF. Dropped, it made handle_events() return at once again and
      // again, and the caller's timeout never fired.
      // The owner then closes this number once more. If another thread has
      // opened a file with it in the meantime, that file is closed. The
      // bug that closed the descriptor first already made this possible.
      if( pfd_entry.revents & POLLNVAL )
      {
        hs.revents |= (pfd_entry.events & POLLIN)  ? Reactor_base::INPUT : 0;
        hs.revents |= (pfd_entry.events & POLLOUT) ? Reactor_base::OUTPUT : 0;
      }
      out.push_back( hs );
    }
  }

  return true;
}

#endif // HAVE_POLL
