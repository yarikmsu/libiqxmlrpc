#define BOOST_TEST_MODULE test_parser
#include <iostream>
#include <memory>
#include <vector>
#include <algorithm>
#include <sstream>
#include <future>
#include <stdexcept>
#include <type_traits>
#include <boost/test/test_tools.hpp>
#include <boost/test/unit_test.hpp>
#include "libiqxmlrpc/value.h"
#include "libiqxmlrpc/value_parser.h"
#include "libiqxmlrpc/request_parser.h"
#include "libiqxmlrpc/response_parser.h"
#include "libiqxmlrpc/except.h"
#include "libiqxmlrpc/parser2.h"

using namespace boost::unit_test;
using namespace iqxmlrpc;

//
// values
//

Value parse_value(const std::string& s, int max_depth = DEFAULT_MAX_PARSE_DEPTH)
{
  Parser p(s, max_depth);
  ValueBuilder b(p);
  b.build();
  return Value(b.result());
}

BOOST_AUTO_TEST_CASE(test_parse_scalar)
{
  BOOST_CHECK_EQUAL(parse_value("<int>123</int>").get_int(), 123);
  BOOST_CHECK_EQUAL(parse_value("<i4>123</i4>").get_int(), 123);
  BOOST_CHECK_EQUAL(parse_value("<i8>5000000000</i8>").get_int64(), 5000000000L);
  BOOST_CHECK_EQUAL(parse_value("<boolean>0</boolean>").get_bool(), false);
  BOOST_CHECK_EQUAL(parse_value("<double>123.45</double>").get_double(), 123.45);
  BOOST_CHECK_EQUAL(parse_value("<string>str</string>").get_string(), "str");
  BOOST_CHECK_EQUAL(parse_value("<base64>V2h5IHNob3VsZCBJIGJsYW1lIGhlcg==</base64>").get_binary().get_data(), "Why should I blame her");
  BOOST_CHECK_EQUAL(parse_value("<dateTime.iso8601>19980717T14:08:55</dateTime.iso8601>").get_datetime().to_string(), "19980717T14:08:55");
  BOOST_CHECK(parse_value("<nil/>").is_nil());
}

BOOST_AUTO_TEST_CASE(test_parse_array)
{
  Array v = parse_value(
    "<array>"
      "<data>"
      "<value><i4>123</i4></value>"
      "<value><double>123.456</double></value>"
      "<value><string>str</string></value>"
      "<value>str2</value>"
      "<value><boolean>1</boolean></value>"
      "<value>"
          "<struct>"
          "<member><name>v1</name><value>str</value></member>"
          "<member><name>v2</name><value><int>123</int></value></member>"
          "<member><name>v3</name><value><i8>6000000000</i8></value></member>"
          "</struct>"
      "</value>"
      "<value><i8>5000000000</i8></value>"
      "</data>"
    "</array>").the_array();

  BOOST_CHECK_EQUAL(v.size(), 7);
  BOOST_CHECK_EQUAL(v[0].get_int(), 123);
  BOOST_CHECK_EQUAL(v[1].get_double(), 123.456);
  BOOST_CHECK_EQUAL(v[2].get_string(), "str");
  BOOST_CHECK_EQUAL(v[3].get_string(), "str2");
  BOOST_CHECK_EQUAL(v[4].get_bool(), true);
  BOOST_CHECK(v[5].is_struct());
  BOOST_CHECK_EQUAL(v[5].the_struct().size(), 3);
  BOOST_CHECK_EQUAL(v[5].the_struct()["v1"].get_string(), "str");
  BOOST_CHECK_EQUAL(v[5].the_struct()["v2"].get_int(), 123);
  BOOST_CHECK_EQUAL(v[5].the_struct()["v3"].get_int64(), 6000000000LL);
  BOOST_CHECK_EQUAL(v[6].get_int64(), 5000000000);
}

BOOST_AUTO_TEST_CASE(test_parse_unknown_type)
{
  BOOST_CHECK_THROW(parse_value("<abc>0</abc>"), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(test_parse_bad_xml)
{
  BOOST_CHECK_THROW(parse_value("not valid <xml>"), Parse_error);
  BOOST_CHECK_THROW(parse_value("<doc></abc></doc>"), Parse_error);
}

BOOST_AUTO_TEST_CASE(test_parse_simple_struct)
{
  Struct s = parse_value(
    "<struct>"
      "<member><name>v1</name><value>str</value></member>"
      "<member><name>v2</name><value><int>123</int></value></member>"
      "<member><name>v3</name><value><string>str2</string></value></member>"
      "<member><name/><value><string>str2</string></value></member>"
    "</struct>").the_struct();

  BOOST_CHECK_EQUAL(s.size(), 4);
  BOOST_CHECK_EQUAL(s["v1"].get_string(), "str");
  BOOST_CHECK_EQUAL(s["v2"].get_int(), 123);
  BOOST_CHECK_EQUAL(s["v3"].get_string(), "str2");
  BOOST_CHECK_EQUAL(s[""].get_string(), "str2");
}

BOOST_AUTO_TEST_CASE(test_parse_nested_struct)
{
  Struct s = parse_value(
    "<struct>"
      "<member>"
        "<name>nested</name>"
        "<value>"
          "<struct>"
            "<member><name>v1</name><value>str</value></member>"
            "<member><name>v2</name><value><int>123</int></value></member>"
            "<member><name>v3</name><value><string>str2</string></value></member>"
          "</struct>"
        "</value>"
      "</member>"
      "</struct>").the_struct();

  BOOST_CHECK_EQUAL(s.size(), 1);
  BOOST_CHECK(s["nested"].is_struct());
  Struct s2 = s["nested"].the_struct();
  BOOST_CHECK_EQUAL(s2["v1"].get_string(), "str");
  BOOST_CHECK_EQUAL(s2["v2"].get_int(), 123);
  BOOST_CHECK_EQUAL(s2["v3"].get_string(), "str2");
}

BOOST_AUTO_TEST_CASE(test_parse_formatted)
{
  Value v = parse_value(" \
<struct> \
  <member> \
    <name>name</name> \
    <value> \
      <int>123</int> \
    </value> \
  </member> \
</struct>");

  BOOST_CHECK(v.is_struct());
}

BOOST_AUTO_TEST_CASE(test_parse_emptiness)
{
  BOOST_CHECK_THROW(parse_value("<double></double>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<double/>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<boolean></boolean>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<boolean/>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<datetime.iso8601></datetime.iso8601>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<dateTime.iso8601/>"), XML_RPC_violation);

  Value::set_default_int(-123);
  Value::set_default_int64(-1234567890L);
  BOOST_CHECK_EQUAL(parse_value("<int></int>").get_int(), -123);
  BOOST_CHECK_EQUAL(parse_value("<int/>").get_int(), -123);
  BOOST_CHECK_EQUAL(parse_value("<i4></i4>").get_int(), -123);
  BOOST_CHECK_EQUAL(parse_value("<i4/>").get_int(), -123);
  BOOST_CHECK_EQUAL(parse_value("<i8></i8>").get_int64(), -1234567890L);
  BOOST_CHECK_EQUAL(parse_value("<i8/>").get_int64(), -1234567890L);

  Value::drop_default_int();
  Value::drop_default_int64();
  BOOST_CHECK_THROW(parse_value("<int></int>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<int/>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<i4></i4>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<i4/>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<i8></i8>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<i8/>"), XML_RPC_violation);

  BOOST_CHECK_EQUAL(parse_value("<string/>").get_string(), "");
  BOOST_CHECK_EQUAL(parse_value("<string></string>").get_string(), "");
  BOOST_CHECK_EQUAL(parse_value("<base64/>").get_binary().get_data(), "");
  BOOST_CHECK_EQUAL(parse_value("<base64></base64>").get_binary().get_data(), "");

  //
  // Arrays with empty values
  BOOST_CHECK_EQUAL(parse_value("<array/>").the_array().size(), 0);
  BOOST_CHECK_EQUAL(parse_value("<array></array>").the_array().size(), 0);
  BOOST_CHECK_EQUAL(parse_value("<array><data></data></array>").the_array().size(), 0);

  Array a1 = parse_value("<array><data><value/></data></array>").the_array();
  BOOST_CHECK_EQUAL(a1.size(), 1);
  BOOST_CHECK_EQUAL(a1[0].get_string(), "");

  Array a2 = parse_value("<array><data><value></value></data></array>").the_array();
  BOOST_CHECK_EQUAL(a2.size(), 1);
  BOOST_CHECK_EQUAL(a2[0].get_string(), "");

  Array a3 = parse_value("<array><data><value><struct/></value><value><struct/></value></data></array>").the_array();
  BOOST_CHECK_EQUAL(a3.size(), 2);
  BOOST_CHECK_EQUAL(a3[0].the_struct().size(), 0);
  BOOST_CHECK_EQUAL(a3[1].the_struct().size(), 0);

  //
  // Structs with empty values
  BOOST_CHECK_EQUAL(parse_value("<struct/>").the_struct().size(), 0);
  BOOST_CHECK_EQUAL(parse_value("<struct></struct>").the_struct().size(), 0);
  BOOST_CHECK_THROW(parse_value("<struct><member></member></struct>").the_struct(), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<struct><member><value/></member></struct>").the_struct(), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<struct><member><name/></member></struct>").the_struct(), XML_RPC_violation);

  Struct s1 = parse_value("<struct><member><name/><value>123</value></member></struct>").the_struct();
  BOOST_CHECK_EQUAL(s1.size(), 1);
  BOOST_CHECK_EQUAL(s1[""].get_string(), "123");

  Struct s2 = parse_value("<struct><member><name></name><value/></member></struct>").the_struct();
  BOOST_CHECK_EQUAL(s2.size(), 1);
  BOOST_CHECK_EQUAL(s2[""].get_string(), "");

  Struct s3 = parse_value("<struct><member><name></name><value></value></member></struct>").the_struct();
  BOOST_CHECK_EQUAL(s3.size(), 1);
  BOOST_CHECK_EQUAL(s3[""].get_string(), "");

  Struct s4 = parse_value("<struct><member><name/><value></value></member></struct>").the_struct();
  BOOST_CHECK_EQUAL(s4.size(), 1);
  BOOST_CHECK_EQUAL(s4[""].get_string(), "");

  Struct s5 = parse_value("<struct><member><name/><value/></member></struct>").the_struct();
  BOOST_CHECK_EQUAL(s5.size(), 1);
  BOOST_CHECK_EQUAL(s5[""].get_string(), "");

  Struct s6 = parse_value("<struct><member><name>var1</name><value><array><data><value><struct></struct></value></data></array></value></member></struct>").the_struct();
  BOOST_CHECK(s6.has_field("var1"));
  print_value(s6, std::cout);

  Struct s7 = parse_value("<struct><member><name>var1</name><value><array><data><value><struct/></value></data></array></value></member></struct>").the_struct();
  BOOST_CHECK(s7.has_field("var1"));
  print_value(s7, std::cout);
}

BOOST_AUTO_TEST_CASE(test_malfromed_value)
{
  BOOST_CHECK_THROW(parse_value("<struct><member><name><MALFORMED>abc</MALFORMED></name><value>OK</value></member></struct>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<struct><member><name>OK</name><value><MALFORMED>OK</MALFORMED></value></member></struct>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<string><MALFORMED>OK</MALFORMED></string>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<int><MALFORMED>123</MALFORMED></int>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<int><MALFORMED/>123</int>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<int>123<MALFORMED/></int>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<i8><MALFORMED>123</MALFORMED></i8>"), XML_RPC_violation);
  BOOST_CHECK_THROW(parse_value("<string>OK<MALFORMED/></string>"), XML_RPC_violation);
}

//
// request
//

BOOST_AUTO_TEST_CASE(test_parse_request)
{
  std::string r = "<methodCall> \
  <methodName>get_weather</methodName> \
  <params> \
    <param> \
      <value> \
        <string>Krasnoyarsk</string> \
      </value> \
    </param> \
    <param> \
      <value>now</value> \
    </param> \
  </params> \
</methodCall>";

  std::unique_ptr<Request> req(parse_request(r));
  BOOST_CHECK_EQUAL(req->get_name(), "get_weather");
  BOOST_CHECK_EQUAL(req->get_params().size(), 2);
  BOOST_CHECK_EQUAL(req->get_params().front().get_string(), "Krasnoyarsk");
  BOOST_CHECK_EQUAL(req->get_params().back().get_string(), "now");
}

BOOST_AUTO_TEST_CASE(test_parse_request_empty_param)
{
  std::string r = "<methodCall> \
  <methodName>do_something</methodName> \
  <params> \
    <param> \
      <value> \
      </value> \
    </param> \
  </params> \
</methodCall>";

  std::unique_ptr<Request> req(parse_request(r));
  BOOST_CHECK_EQUAL(req->get_name(), "do_something");
  BOOST_CHECK_EQUAL(req->get_params().size(), 1);
  BOOST_CHECK_EQUAL(req->get_params().back().get_string(), "");
}

BOOST_AUTO_TEST_CASE(test_parse_request_no_params)
{
  std::string r = "<methodCall><methodName>do_something</methodName></methodCall>";
  std::unique_ptr<Request> req(parse_request(r));
  BOOST_CHECK_EQUAL(req->get_name(), "do_something");
  BOOST_CHECK_EQUAL(req->get_params().size(), 0);
}

BOOST_AUTO_TEST_CASE(test_parse_malformed_request)
{
  std::string r = "<methodCall><methodName><MALFORMED>do_something</MALFORMED></methodName></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);

  // empty methodCall
  r = "<methodCall></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);

  // method call without method name
  r = "<methodCall><params><param><value><i4>1</i4></value></param></params></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);

  // method call with two method names
  r = "<methodCall><name>N1</name><params/><name>N2</name></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);
  r = "<methodCall><name>N1</name><name>N2></name><params/></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);

  // method call with multiple params
  r = "<methodCall><methodName>OK</methodName><params/><params/></methodCall>";
  BOOST_CHECK_THROW(parse_request(r), XML_RPC_violation);
}

//
// response
//

BOOST_AUTO_TEST_CASE(test_parse_empty_response)
{
  std::string r = "<methodResponse> \
  <params> \
    <param> \
      <value> \
      </value> \
    </param> \
  </params> \
</methodResponse>";

  Response res = parse_response(r);
  BOOST_CHECK_EQUAL(res.value().get_string(), "");
}

BOOST_AUTO_TEST_CASE(test_parse_ok_response)
{
  std::string r = "<methodResponse> \
  <params> \
    <param> \
      <value> \
       <struct> \
        <member> \
          <name>temp</name> \
          <value><double>15.5</double></value> \
        </member> \
       </struct> \
      </value> \
    </param> \
  </params> \
</methodResponse>";

  Response res = parse_response(r);
  BOOST_CHECK(res.value().is_struct());
  BOOST_CHECK_EQUAL(res.value().the_struct().size(), 1);
  BOOST_CHECK_EQUAL(res.value()["temp"].get_double(), 15.5);
}

BOOST_AUTO_TEST_CASE(test_parse_empty_fault_response_1)
{
  std::string r = "<methodResponse> \
    <fault> \
    </fault> \
</methodResponse>";

  BOOST_CHECK_THROW(parse_response(r), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(test_parse_empty_fault_response_2)
{
  std::string r = "<methodResponse> \
    <fault> \
    <value> \
    </value> \
    </fault> \
</methodResponse>";

  BOOST_CHECK_THROW(parse_response(r), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(test_parse_fault_response)
{
  std::string r = "<methodResponse> \
    <fault> \
      <value> \
       <struct> \
        <member> \
          <name>faultCode</name> \
          <value><int>143</int></value> \
        </member> \
        <member> \
          <name>faultString</name> \
          <value>Out of beer</value> \
        </member> \
       </struct> \
      </value> \
    </fault> \
</methodResponse>";

  Response res = parse_response(r);
  BOOST_CHECK(res.is_fault());
  BOOST_CHECK_EQUAL(res.fault_code(), 143);
  BOOST_CHECK_EQUAL(res.fault_string(), "Out of beer");
}

//
// depth limit tests
//

namespace {

// Helper: generate deeply nested arrays
std::string generate_nested_arrays(int depth)
{
  std::ostringstream xml;
  for (int i = 0; i < depth; ++i) {
    xml << "<array><data><value>";
  }
  xml << "<int>42</int>";
  for (int i = 0; i < depth; ++i) {
    xml << "</value></data></array>";
  }
  return xml.str();
}

// Helper: generate deeply nested structs
std::string generate_nested_structs(int depth)
{
  std::ostringstream xml;
  for (int i = 0; i < depth; ++i) {
    xml << "<struct><member><name>n" << i << "</name><value>";
  }
  xml << "<int>42</int>";
  for (int i = 0; i < depth; ++i) {
    xml << "</value></member></struct>";
  }
  return xml.str();
}

} // anonymous namespace

BOOST_AUTO_TEST_CASE(test_depth_limit_valid_nesting)
{
  // Normal nesting (well within limit) should work
  std::string xml = generate_nested_arrays(5);
  Value v = parse_value(xml);
  BOOST_CHECK(v.is_array());

  // Struct nesting should also work
  xml = generate_nested_structs(5);
  v = parse_value(xml);
  BOOST_CHECK(v.is_struct());
}

BOOST_AUTO_TEST_CASE(test_depth_limit_at_boundary)
{
  // Test parsing at exactly MAX_PARSE_DEPTH - should still work
  // The limit is 32, but value parsing adds structure: value->array->data->value...
  // Each array level adds about 3 XML elements (array, data, value)
  // So 10 levels of arrays = ~30 XML elements
  std::string xml = generate_nested_arrays(10);
  Value v = parse_value(xml);
  BOOST_CHECK(v.is_array());
}

BOOST_AUTO_TEST_CASE(test_depth_limit_exceeded_array)
{
  // Test exceeding depth limit with nested arrays
  // 32/3 = ~10.6, so 15 levels should definitely exceed
  std::string xml = generate_nested_arrays(15);
  BOOST_CHECK_THROW(parse_value(xml), Parse_depth_error);
}

BOOST_AUTO_TEST_CASE(test_depth_limit_exceeded_struct)
{
  // Test exceeding depth limit with nested structs
  // Each struct level adds: struct, member, name, value = ~4 elements
  // So 10 levels should exceed limit
  std::string xml = generate_nested_structs(12);
  BOOST_CHECK_THROW(parse_value(xml), Parse_depth_error);
}

BOOST_AUTO_TEST_CASE(test_depth_limit_mixed_nesting)
{
  // Test mixed array and struct nesting that exceeds limit
  std::ostringstream xml;
  for (int i = 0; i < 8; ++i) {
    xml << "<array><data><value><struct><member><name>x</name><value>";
  }
  xml << "<int>42</int>";
  for (int i = 0; i < 8; ++i) {
    xml << "</value></member></struct></value></data></array>";
  }
  BOOST_CHECK_THROW(parse_value(xml.str()), Parse_depth_error);
}

BOOST_AUTO_TEST_CASE(test_depth_limit_error_message)
{
  // Verify the error message contains useful information
  std::string xml = generate_nested_arrays(15);
  bool caught = false;
  try {
    parse_value(xml);
  } catch (const Parse_depth_error& e) {
    caught = true;
    std::string msg = e.what();
    // Check that error message mentions depth
    BOOST_CHECK(msg.find("depth") != std::string::npos ||
                msg.find("Depth") != std::string::npos ||
                msg.find("exceeded") != std::string::npos);
    // Check fault code is -32700 (parse error)
    BOOST_CHECK_EQUAL(e.code(), -32700);
  }
  BOOST_CHECK(caught);
}

BOOST_AUTO_TEST_CASE(test_depth_limit_request_parsing)
{
  // Test depth limit in request parsing context
  std::ostringstream xml;
  xml << "<methodCall><methodName>test</methodName><params><param><value>";
  for (int i = 0; i < 12; ++i) {
    xml << "<array><data><value>";
  }
  xml << "<int>1</int>";
  for (int i = 0; i < 12; ++i) {
    xml << "</value></data></array>";
  }
  xml << "</value></param></params></methodCall>";

  BOOST_CHECK_THROW(parse_request(xml.str()), Parse_depth_error);
}

BOOST_AUTO_TEST_CASE(test_depth_limit_response_parsing)
{
  // Test depth limit in response parsing context
  std::ostringstream xml;
  xml << "<methodResponse><params><param><value>";
  for (int i = 0; i < 12; ++i) {
    xml << "<struct><member><name>x</name><value>";
  }
  xml << "<int>1</int>";
  for (int i = 0; i < 12; ++i) {
    xml << "</value></member></struct>";
  }
  xml << "</value></param></params></methodResponse>";

  BOOST_CHECK_THROW(parse_response(xml.str()), Parse_depth_error);
}

BOOST_AUTO_TEST_CASE(test_max_parse_depth_constant)
{
  // Verify the constant is accessible and has a reasonable value
  BOOST_CHECK(BuilderBase::MAX_PARSE_DEPTH > 0);
  BOOST_CHECK(BuilderBase::MAX_PARSE_DEPTH <= MAX_PARSE_DEPTH_LIMIT);
  BOOST_CHECK_EQUAL(MIN_PARSE_DEPTH_LIMIT, 6);
  BOOST_CHECK_EQUAL(MAX_PARSE_DEPTH_LIMIT, 256);
  BOOST_CHECK_EQUAL(BuilderBase::MAX_PARSE_DEPTH, 32); // Current default
}

//
// configurable depth limit
//

BOOST_AUTO_TEST_CASE(test_parser_default_max_depth)
{
  const std::string xml = "<int>1</int>";
  Parser p(xml);
  BOOST_CHECK_EQUAL(p.max_depth(), DEFAULT_MAX_PARSE_DEPTH);
}

BOOST_AUTO_TEST_CASE(test_configured_depth_boundary)
{
  // With n array levels the innermost <int> is at depth 3n: 12 here.
  const std::string xml = generate_nested_arrays(4);
  BOOST_CHECK(parse_value(xml, 12).is_array());

  try {
    parse_value(xml, 11);
    BOOST_FAIL("Parse_depth_error expected");
  } catch (const Parse_depth_error& e) {
    BOOST_CHECK_EQUAL(std::string(e.what()),
                      "Parser error. Maximum XML depth exceeded (12 > 11)");
  }
}

BOOST_AUTO_TEST_CASE(test_configured_depth_request_and_response)
{
  // The innermost <int> is at depth 40 in both messages, over the default.
  const std::string value = generate_nested_arrays(12);
  const std::string req =
    "<methodCall><methodName>m</methodName><params><param><value>" + value +
    "</value></param></params></methodCall>";
  const std::string resp =
    "<methodResponse><params><param><value>" + value +
    "</value></param></params></methodResponse>";

  BOOST_CHECK_THROW(std::unique_ptr<Request>(parse_request(req)), Parse_depth_error);
  std::unique_ptr<Request> r(parse_request(req, 64));
  BOOST_CHECK(r->get_params().at(0).is_array());

  BOOST_CHECK_THROW(parse_response(resp), Parse_depth_error);
  BOOST_CHECK(parse_response(resp, 64).value().is_array());
}

BOOST_AUTO_TEST_CASE(test_max_parse_depth_range)
{
  const std::string xml = "<int>1</int>";
  BOOST_CHECK_THROW(Parser(xml, 0), std::invalid_argument);
  BOOST_CHECK_THROW(Parser(xml, -1), std::invalid_argument);
  BOOST_CHECK_THROW(Parser(xml, MIN_PARSE_DEPTH_LIMIT - 1), std::invalid_argument);
  BOOST_CHECK_THROW(Parser(xml, MAX_PARSE_DEPTH_LIMIT + 1), std::invalid_argument);
  BOOST_CHECK_NO_THROW(Parser(xml, MIN_PARSE_DEPTH_LIMIT));
  BOOST_CHECK_NO_THROW(Parser(xml, MAX_PARSE_DEPTH_LIMIT));

  BOOST_CHECK_THROW(std::unique_ptr<Request>(parse_request(xml, 0)),
                    std::invalid_argument);
  BOOST_CHECK_THROW(parse_response(xml, MIN_PARSE_DEPTH_LIMIT - 1),
                    std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(test_min_parse_depth_reads_fault_response)
{
  // The faultCode <int> is at depth 6: methodResponse, fault, value,
  // struct, member, value, int. The lowest limit must still read it.
  const std::string fault =
    "<methodResponse><fault><value><struct>"
    "<member><name>faultCode</name><value><int>4</int></value></member>"
    "<member><name>faultString</name><value><string>Too many"
    "</string></value></member>"
    "</struct></value></fault></methodResponse>";

  Response r = parse_response(fault, MIN_PARSE_DEPTH_LIMIT);
  BOOST_REQUIRE(r.is_fault());
  BOOST_CHECK_EQUAL(r.fault_code(), 4);
  BOOST_CHECK_EQUAL(r.fault_string(), "Too many");
}

BOOST_AUTO_TEST_CASE(test_max_parse_depth_limit_fits_thread_stack)
{
  // The builders recurse once per nesting level. 85 array or struct levels
  // put the innermost <int> at depth 255, the most levels the limit of 256
  // allows; 86 levels go over it. The rejected input uses the most stack,
  // because its exception unwinds from the deepest level. Parse each one
  // on a new thread: on macOS such a thread has only 512 KiB of stack (on
  // Linux it usually has 8 MiB, so this proves less). get() brings the
  // thread's result or exception back to this thread.
  auto parse_on_new_thread = [](const std::string& xml) {
    return std::async(std::launch::async, [&xml] {
      return parse_value(xml, MAX_PARSE_DEPTH_LIMIT);
    }).get();
  };
  BOOST_CHECK(parse_on_new_thread(generate_nested_arrays(85)).is_array());
  BOOST_CHECK(parse_on_new_thread(generate_nested_structs(85)).is_struct());
  BOOST_CHECK_THROW(parse_on_new_thread(generate_nested_arrays(86)),
                    Parse_depth_error);
  BOOST_CHECK_THROW(parse_on_new_thread(generate_nested_structs(86)),
                    Parse_depth_error);
}

//
// xmlTextReaderConst* optimization tests (PR #216)
// These tests exercise the code paths changed when switching from
// xmlTextReaderName/Value to xmlTextReaderConstName/ConstValue.
//

BOOST_AUTO_TEST_CASE(test_parse_namespaced_elements)
{
  // xmlTextReaderConstName returns the full qualified name including prefix.
  // tag_name() strips the namespace prefix via find(':') + erase().
  // Verify this works correctly with the ConstName API.

  // Single namespace prefix (declared via xmlns)
  Value v1 = parse_value("<ns:int xmlns:ns='urn:test'>42</ns:int>");
  BOOST_CHECK_EQUAL(v1.get_int(), 42);

  // Nested elements with namespace prefixes
  Value v2 = parse_value(
    "<ns:struct xmlns:ns='urn:test'>"
      "<ns:member><ns:name>key</ns:name><ns:value><ns:string>val</ns:string></ns:value></ns:member>"
    "</ns:struct>");
  BOOST_CHECK(v2.is_struct());
  BOOST_CHECK_EQUAL(v2["key"].get_string(), "val");
}

BOOST_AUTO_TEST_CASE(test_parse_text_content_varieties)
{
  // Exercise xmlTextReaderConstValue with content types not covered by test_parse_scalar.

  // XML entities (decoded by libxml2 before ConstValue returns)
  BOOST_CHECK_EQUAL(parse_value("<string>a &amp; b &lt; c</string>").get_string(), "a & b < c");

  // Multi-byte UTF-8
  BOOST_CHECK_EQUAL(parse_value("<string>\xC3\xA9\xC3\xA0\xC3\xBC</string>").get_string(), "\xC3\xA9\xC3\xA0\xC3\xBC");
}

// CDATA is text (XML 1.0, 2.7). libxml2 reports a CDATA section as a node of
// its own type, so a parser that reads only text nodes lost it: a CDATA
// string parsed as "", and text around CDATA kept only its last part.
BOOST_AUTO_TEST_CASE(test_parse_cdata_as_text)
{
  BOOST_CHECK_EQUAL(parse_value("<string><![CDATA[a<b & c]]></string>").get_string(), "a<b & c");
  BOOST_CHECK_EQUAL(parse_value("<string>x<![CDATA[<y>]]>z</string>").get_string(), "x<y>z");
  BOOST_CHECK_EQUAL(parse_value("<array><data><value><![CDATA[untyped]]></value></data></array>")[0].get_string(), "untyped");
  BOOST_CHECK_EQUAL(parse_value("<int><![CDATA[42]]></int>").get_int(), 42);
  BOOST_CHECK_EQUAL(parse_value("<base64><![CDATA[aGk=]]></base64>").get_binary().get_data(), "hi");
}

BOOST_AUTO_TEST_CASE(test_parse_cdata_in_struct_member_name)
{
  Value v = parse_value(
    "<struct><member><name><![CDATA[a<b]]></name>"
    "<value><string>v</string></value></member></struct>");
  BOOST_REQUIRE(v.is_struct());
  BOOST_CHECK(v.has_field("a<b"));
}

BOOST_AUTO_TEST_CASE(test_parse_cdata_in_request_and_response)
{
  std::unique_ptr<Request> req(parse_request(
    "<methodCall><methodName><![CDATA[echo]]></methodName>"
    "<params><param><value><string><![CDATA[<xml/>]]></string></value></param></params>"
    "</methodCall>"));
  BOOST_CHECK_EQUAL(req->get_name(), "echo");
  BOOST_REQUIRE_EQUAL(req->get_params().size(), 1u);
  BOOST_CHECK_EQUAL(req->get_params()[0].get_string(), "<xml/>");

  Response resp = parse_response(
    "<methodResponse><params><param><value><string><![CDATA[ok & done]]></string>"
    "</value></param></params></methodResponse>");
  BOOST_CHECK_EQUAL(resp.value().get_string(), "ok & done");
}

// Reading CDATA as text must not expand entities: the parser keeps
// entity substitution off (XXE protection).
BOOST_AUTO_TEST_CASE(test_parse_cdata_keeps_entities_unexpanded)
{
  const std::string doctype = "<!DOCTYPE string [<!ENTITY x \"EXPANDED\">]>";
  BOOST_CHECK(parse_value(doctype + "<string>&x;</string>").get_string().find("EXPANDED") == std::string::npos);
  // Inside CDATA, "&x;" is plain text.
  BOOST_CHECK_EQUAL(parse_value(doctype + "<string><![CDATA[&x;]]></string>").get_string(), "&x;");
}

BOOST_AUTO_TEST_CASE(test_parse_empty_input_throws)
{
  // Empty string creates a valid XML reader (xmlReaderForMemory returns
  // non-NULL), but parsing fails because there's no valid XML content.
  BOOST_CHECK_THROW(parse_value(""), Parse_error);
}

BOOST_AUTO_TEST_CASE(test_parse_large_text_content)
{
  // Exercise xmlTextReaderConstValue with larger text content.
  // The internal buffer pointer must remain valid until we copy to std::string.
  std::string large_text(10000, 'x');
  std::string xml = "<string>" + large_text + "</string>";
  BOOST_CHECK_EQUAL(parse_value(xml).get_string(), large_text);
}

// The reader reads the caller's string while parse() runs and keeps no
// copy, so a Parser built from a temporary would read freed memory.
static_assert(!std::is_constructible_v<Parser, std::string&&>,
              "a temporary string must not build a Parser");
static_assert(!std::is_constructible_v<Parser, const std::string&&>,
              "a const temporary string must not build a Parser");
static_assert(!std::is_constructible_v<Parser, std::string&&, int>,
              "a temporary string must not build a Parser with a depth");
static_assert(!std::is_constructible_v<Parser, const char*>,
              "a string literal must not build a Parser");
// A copy would share the reader, so it could outlive the string unseen.
static_assert(!std::is_copy_constructible_v<Parser>,
              "a Parser must not be copied");
static_assert(!std::is_copy_assignable_v<Parser>,
              "a Parser must not be copy-assigned");

// vim:ts=2:sw=2:et
