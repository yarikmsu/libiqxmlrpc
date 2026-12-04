#ifndef IQXMLRPC_TEST_SUITE_METHODS_H
#define IQXMLRPC_TEST_SUITE_METHODS_H

#include "libiqxmlrpc/libiqxmlrpc.h"

//! Register actual test methods in specified server object.
void register_user_methods(iqxmlrpc::Server& server);

class serverctl_stop: public iqxmlrpc::Method {
public:
  void execute( const iqxmlrpc::Param_list&, iqxmlrpc::Value& ) override;
};

class serverctl_log: public iqxmlrpc::Method {
public:
  void execute( const iqxmlrpc::Param_list&, iqxmlrpc::Value& ) override;
};

void echo_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void echo_user(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void trace_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void error_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void std_exception_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void unknown_exception_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void library_exception_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void relay_http_error_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void relay_http_code_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);
void sleep_method(iqxmlrpc::Method*, const iqxmlrpc::Param_list&, iqxmlrpc::Value&);

class Get_file: public iqxmlrpc::Method {
public:
  void execute( const iqxmlrpc::Param_list&, iqxmlrpc::Value& ) override;
};

#endif
