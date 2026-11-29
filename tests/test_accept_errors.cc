// Unit tests for accept_errors.h - how the Acceptor classifies accept() errors

#define BOOST_TEST_MODULE accept_errors_tests
#include <boost/test/unit_test.hpp>

#include "libiqxmlrpc/accept_errors.h"

#include <cerrno>

using namespace iqnet::accept_errors;

#ifndef WIN32

BOOST_AUTO_TEST_SUITE(accept_errors_tests)

BOOST_AUTO_TEST_CASE(client_errors_are_transient)
{
  for (int err : {EAGAIN, EWOULDBLOCK, EINTR, ECONNABORTED, EPROTO, EPERM,
                  ENETDOWN, ENETUNREACH, EHOSTDOWN, EHOSTUNREACH,
                  ENOPROTOOPT, EOPNOTSUPP}) {
    BOOST_TEST_CONTEXT("errno " << err) {
      BOOST_CHECK(transient_error(err));
      BOOST_CHECK(!listener_error(err));
      BOOST_CHECK(!out_of_descriptors(err));
    }
  }
#ifdef ENONET
  BOOST_CHECK(transient_error(ENONET));
#endif
}

// accept(2) on Linux lists these too as errors of the waiting connection.
BOOST_AUTO_TEST_CASE(more_waiting_connection_errors_are_transient)
{
  for (int err : {ETIMEDOUT, EPROTONOSUPPORT
#ifdef ENOSR
                  , ENOSR
#endif
#ifdef ESOCKTNOSUPPORT
                  , ESOCKTNOSUPPORT
#endif
                 }) {
    BOOST_TEST_CONTEXT("errno " << err) {
      BOOST_CHECK(transient_error(err));
      BOOST_CHECK(!listener_error(err));
      BOOST_CHECK(!out_of_descriptors(err));
    }
  }
}

BOOST_AUTO_TEST_CASE(listening_socket_errors_stop_the_server)
{
  for (int err : {EBADF, ENOTSOCK, EINVAL, EFAULT}) {
    BOOST_TEST_CONTEXT("errno " << err) {
      BOOST_CHECK(listener_error(err));
      BOOST_CHECK(!transient_error(err));
      BOOST_CHECK(!out_of_descriptors(err));
    }
  }
}

BOOST_AUTO_TEST_CASE(descriptor_limits_are_out_of_descriptors)
{
  for (int err : {EMFILE, ENFILE}) {
    BOOST_TEST_CONTEXT("errno " << err) {
      BOOST_CHECK(out_of_descriptors(err));
      BOOST_CHECK(!transient_error(err));
      BOOST_CHECK(!listener_error(err));
    }
  }
}

// A free descriptor gives no memory, so these only wait and retry.
BOOST_AUTO_TEST_CASE(memory_errors_are_in_no_class)
{
  for (int err : {ENOMEM, ENOBUFS}) {
    BOOST_TEST_CONTEXT("errno " << err) {
      BOOST_CHECK(!transient_error(err));
      BOOST_CHECK(!listener_error(err));
      BOOST_CHECK(!out_of_descriptors(err));
    }
  }
}

BOOST_AUTO_TEST_SUITE_END()

#endif // WIN32
