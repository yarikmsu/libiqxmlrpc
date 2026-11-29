//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef LIBIQNET_CONNECTION_FACTORY_H
#define LIBIQNET_CONNECTION_FACTORY_H

#include "inet_addr.h"

namespace iqnet
{

//! Abstract factory for accepted connections.
class LIBIQXMLRPC_API Accepted_conn_factory {
public:
  virtual ~Accepted_conn_factory() = default;
  virtual void create_accepted( const Socket& ) = 0;
};


//! Factory class for single threaded connections.
/*! A connection deletes itself in finish(). When post_create() or
    post_accept() throws, no finish() will run, so the factory deletes
    the connection; post_accept() must undo its own registrations
    before it throws. */
template <class Conn_type>
class Serial_conn_factory: public Accepted_conn_factory {
public:
  void create_accepted( const Socket& sock ) override
  {
    auto* c = new Conn_type( sock );
    try {
      post_create( c );
      c->post_accept();
    }
    catch( ... )
    {
      delete c;
      throw;
    }
  }

  virtual void post_create( Conn_type* ) {}
};

} // namespace iqnet

#endif
