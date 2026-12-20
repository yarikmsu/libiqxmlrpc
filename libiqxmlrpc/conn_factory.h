//  Libiqxmlrpc - an object-oriented XML-RPC solution.
//  Copyright (C) 2011 Anton Dedov

#ifndef LIBIQNET_CONNECTION_FACTORY_H
#define LIBIQNET_CONNECTION_FACTORY_H

#include <cstddef>
#include <new>
#include <type_traits>

#include "inet_addr.h"

namespace iqnet
{

namespace detail {

// Whether T (or a base) declares its own operator new or operator delete.
template <class T, class = void>
struct has_own_operator_new: std::false_type {};
template <class T>
struct has_own_operator_new<T, std::void_t<decltype( T::operator new( std::size_t{} ) )>>:
  std::true_type {};

template <class T, class = void>
struct has_own_unsized_delete: std::false_type {};
template <class T>
struct has_own_unsized_delete<T, std::void_t<decltype( T::operator delete( static_cast<void*>( nullptr ) ) )>>:
  std::true_type {};

template <class T, class = void>
struct has_own_sized_delete: std::false_type {};
template <class T>
struct has_own_sized_delete<T, std::void_t<decltype( T::operator delete( static_cast<void*>( nullptr ), std::size_t{} ) )>>:
  std::true_type {};

template <class T>
struct has_own_operator_delete:
  std::disjunction<has_own_unsized_delete<T>, has_own_sized_delete<T>> {};

} // namespace detail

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
    before it throws.

    Conn_type must not define its own operator new or operator delete:
    the factory allocates with the global one. Its Connection base must
    be built before anything in it that can throw, because the factory
    closes the socket only when the allocation fails; later, the
    Connection owns it. */
template <class Conn_type>
class Serial_conn_factory: public Accepted_conn_factory {
public:
  void create_accepted( const Socket& sock ) override
  {
    Conn_type* c = allocate_accepted( sock );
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

protected:
  static Conn_type* allocate_accepted( const Socket& sock )
  {
    static_assert( alignof(Conn_type) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__,
                   "Conn_type needs aligned allocation" );
    static_assert( !detail::has_own_operator_new<Conn_type>::value &&
                   !detail::has_own_operator_delete<Conn_type>::value,
                   "Conn_type must use the global operator new and delete" );

    // Allocation is split from construction because only a failed
    // allocation leaves the socket to the factory: no Connection owns it.
    void* mem = nullptr;
    try {
      mem = ::operator new( sizeof(Conn_type) );
    }
    catch( ... )
    {
      Socket( sock ).close();
      throw;
    }

    try {
      return new( mem ) Conn_type( sock );
    }
    catch( ... )
    {
      // The Connection base has already closed the socket, and its fd
      // number may belong to another thread now, so do not close it.
      ::operator delete( mem );
      throw;
    }
  }
};

} // namespace iqnet

#endif
