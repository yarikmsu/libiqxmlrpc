#define BOOST_TEST_MODULE request_response_test
#include <memory>
#include <boost/test/test_tools.hpp>
#include <boost/test/unit_test.hpp>
#include "libiqxmlrpc/request.h"
#include "libiqxmlrpc/response.h"
#include "test_utils.h"

using namespace boost::unit_test;
using namespace iqxmlrpc;
using iqxmlrpc::test::OmitStringTagGuard;
using iqxmlrpc::test::DefaultIntGuard;
using iqxmlrpc::test::DefaultInt64Guard;

BOOST_AUTO_TEST_SUITE(request_tests)

BOOST_AUTO_TEST_CASE(request_construction)
{
    Param_list params;
    params.emplace_back(42);
    params.emplace_back("hello");

    Request req("test.method", params);
    BOOST_CHECK_EQUAL(req.get_name(), "test.method");
    BOOST_CHECK_EQUAL(req.get_params().size(), 2u);
}

BOOST_AUTO_TEST_CASE(request_empty_params)
{
    Param_list params;
    Request req("noargs.method", params);
    BOOST_CHECK_EQUAL(req.get_name(), "noargs.method");
    BOOST_CHECK(req.get_params().empty());
}

BOOST_AUTO_TEST_CASE(request_dump_simple)
{
    Param_list params;
    params.emplace_back(42);
    Request req("test.method", params);

    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("methodCall") != std::string::npos);
    BOOST_CHECK(xml.find("methodName") != std::string::npos);
    BOOST_CHECK(xml.find("test.method") != std::string::npos);
    BOOST_CHECK(xml.find("<i4>42</i4>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(request_dump_multiple_params)
{
    Param_list params;
    params.emplace_back(1);
    params.emplace_back(2);
    params.emplace_back(3);
    Request req("sum", params);

    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("<i4>1</i4>") != std::string::npos);
    BOOST_CHECK(xml.find("<i4>2</i4>") != std::string::npos);
    BOOST_CHECK(xml.find("<i4>3</i4>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(request_parse_simple)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.method</methodName>"
        "<params>"
        "<param><value><i4>42</i4></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "test.method");
    BOOST_CHECK_EQUAL(req->get_params().size(), 1u);
    BOOST_CHECK_EQUAL(req->get_params()[0].get_int(), 42);
}

BOOST_AUTO_TEST_CASE(request_parse_multiple_params)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>add</methodName>"
        "<params>"
        "<param><value><i4>5</i4></value></param>"
        "<param><value><i4>3</i4></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "add");
    BOOST_CHECK_EQUAL(req->get_params().size(), 2u);
    BOOST_CHECK_EQUAL(req->get_params()[0].get_int(), 5);
    BOOST_CHECK_EQUAL(req->get_params()[1].get_int(), 3);
}

BOOST_AUTO_TEST_CASE(request_parse_string_param)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>greet</methodName>"
        "<params>"
        "<param><value><string>Hello World</string></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_params()[0].get_string(), "Hello World");
}

BOOST_AUTO_TEST_CASE(request_parse_no_params)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>noargs</methodName>"
        "<params></params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "noargs");
    BOOST_CHECK(req->get_params().empty());
}

BOOST_AUTO_TEST_CASE(request_roundtrip)
{
    Param_list params;
    params.emplace_back(123);
    params.emplace_back("test");
    params.emplace_back(true);
    Request orig("roundtrip.test", params);

    std::string xml = dump_request(orig);
    std::unique_ptr<Request> parsed(parse_request(xml));

    BOOST_CHECK_EQUAL(parsed->get_name(), orig.get_name());
    BOOST_CHECK_EQUAL(parsed->get_params().size(), orig.get_params().size());
    BOOST_CHECK_EQUAL(parsed->get_params()[0].get_int(), 123);
    BOOST_CHECK_EQUAL(parsed->get_params()[1].get_string(), "test");
    BOOST_CHECK_EQUAL(parsed->get_params()[2].get_bool(), true);
}

BOOST_AUTO_TEST_CASE(request_take_params_moves)
{
    // Test that take_params() moves params out of request
    Param_list params;
    params.emplace_back(42);
    params.emplace_back("hello");

    Struct s;
    s.insert("key", Value("value"));
    params.emplace_back(s);

    Request req("test.method", params);
    BOOST_CHECK_EQUAL(req.get_params().size(), 3u);

    // take_params() should move the params out
    Param_list taken = req.take_params();

    // Taken params should have the values
    BOOST_CHECK_EQUAL(taken.size(), 3u);
    BOOST_CHECK_EQUAL(taken[0].get_int(), 42);
    BOOST_CHECK_EQUAL(taken[1].get_string(), "hello");
    BOOST_CHECK(taken[2].is_struct());
    BOOST_CHECK_EQUAL(taken[2]["key"].get_string(), "value");

    // Original request params should now be empty (moved-from state)
    BOOST_CHECK(req.get_params().empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(response_tests)

BOOST_AUTO_TEST_CASE(response_value_construction)
{
    Response resp(new Value(42));
    BOOST_CHECK(!resp.is_fault());
    BOOST_CHECK_EQUAL(resp.value().get_int(), 42);
}

BOOST_AUTO_TEST_CASE(response_fault_construction)
{
    Response resp(100, "Test error");
    BOOST_CHECK(resp.is_fault());
    BOOST_CHECK_EQUAL(resp.fault_code(), 100);
    BOOST_CHECK_EQUAL(resp.fault_string(), "Test error");
}

BOOST_AUTO_TEST_CASE(response_fault_value_throws)
{
    Response resp(100, "Test error");
    BOOST_CHECK_THROW(resp.value(), Exception);
}

BOOST_AUTO_TEST_CASE(response_nullptr_construction_is_fault)
{
    // Response with nullptr is treated as fault (is_fault() returns true)
    Response resp(nullptr);

    BOOST_CHECK(resp.is_fault());
    BOOST_CHECK_EQUAL(resp.fault_code(), 0);
    // Attempting to get value should throw
    BOOST_CHECK_THROW(resp.value(), Exception);
}

BOOST_AUTO_TEST_CASE(response_dump_value)
{
    Response resp(new Value("result string"));
    std::string xml = dump_response(resp);

    BOOST_CHECK(xml.find("methodResponse") != std::string::npos);
    BOOST_CHECK(xml.find("params") != std::string::npos);
    BOOST_CHECK(xml.find("result string") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_dump_fault)
{
    Response resp(404, "Not found");
    std::string xml = dump_response(resp);

    BOOST_CHECK(xml.find("methodResponse") != std::string::npos);
    BOOST_CHECK(xml.find("fault") != std::string::npos);
    BOOST_CHECK(xml.find("faultCode") != std::string::npos);
    BOOST_CHECK(xml.find("faultString") != std::string::npos);
    BOOST_CHECK(xml.find("404") != std::string::npos);
    BOOST_CHECK(xml.find("Not found") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_parse_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><string>Success</string></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(!resp.is_fault());
    BOOST_CHECK_EQUAL(resp.value().get_string(), "Success");
}

BOOST_AUTO_TEST_CASE(response_parse_int_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><int>999</int></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(!resp.is_fault());
    BOOST_CHECK_EQUAL(resp.value().get_int(), 999);
}

BOOST_AUTO_TEST_CASE(response_parse_fault)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<fault>"
        "<value>"
        "<struct>"
        "<member><name>faultCode</name><value><int>500</int></value></member>"
        "<member><name>faultString</name><value><string>Server error</string></value></member>"
        "</struct>"
        "</value>"
        "</fault>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.is_fault());
    BOOST_CHECK_EQUAL(resp.fault_code(), 500);
    BOOST_CHECK_EQUAL(resp.fault_string(), "Server error");
}

BOOST_AUTO_TEST_CASE(response_roundtrip_value)
{
    Response orig(new Value(12345));
    std::string xml = dump_response(orig);
    Response parsed = parse_response(xml);

    BOOST_CHECK(!parsed.is_fault());
    BOOST_CHECK_EQUAL(parsed.value().get_int(), 12345);
}

BOOST_AUTO_TEST_CASE(response_roundtrip_fault)
{
    Response orig(999, "Roundtrip error");
    std::string xml = dump_response(orig);
    Response parsed = parse_response(xml);

    BOOST_CHECK(parsed.is_fault());
    BOOST_CHECK_EQUAL(parsed.fault_code(), 999);
    BOOST_CHECK_EQUAL(parsed.fault_string(), "Roundtrip error");
}

BOOST_AUTO_TEST_CASE(response_complex_value)
{
    Array arr;
    arr.push_back(Value(1));
    arr.push_back(Value(2));
    arr.push_back(Value(3));

    Response resp(new Value(arr));
    std::string xml = dump_response(resp);
    Response parsed = parse_response(xml);

    BOOST_CHECK(!parsed.is_fault());
    BOOST_CHECK(parsed.value().is_array());
    BOOST_CHECK_EQUAL(parsed.value().size(), 3u);
}

BOOST_AUTO_TEST_CASE(response_struct_value)
{
    Struct s;
    s.insert("name", Value("test"));
    s.insert("value", Value(42));

    Response resp(new Value(s));
    std::string xml = dump_response(resp);
    Response parsed = parse_response(xml);

    BOOST_CHECK(!parsed.is_fault());
    BOOST_CHECK(parsed.value().is_struct());
    BOOST_CHECK_EQUAL(parsed.value()["name"].get_string(), "test");
    BOOST_CHECK_EQUAL(parsed.value()["value"].get_int(), 42);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(namespace_prefix_tests)

BOOST_AUTO_TEST_CASE(parse_response_with_namespace_prefix)
{
    // Test that namespace prefixes are correctly stripped from tag names
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<ns:methodResponse xmlns:ns=\"http://example.com/ns/\">"
        "<ns:params>"
        "<ns:param><ns:value><ns:int>42</ns:int></ns:value></ns:param>"
        "</ns:params>"
        "</ns:methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(!resp.is_fault());
    BOOST_CHECK(resp.value().is_int());
    BOOST_CHECK_EQUAL(resp.value().get_int(), 42);
}

BOOST_AUTO_TEST_CASE(parse_response_with_mixed_namespace)
{
    // Mix of prefixed and non-prefixed elements
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse xmlns:ns=\"http://example.com/ns/\">"
        "<params>"
        "<param><value><ns:string>hello</ns:string></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(!resp.is_fault());
    BOOST_CHECK(resp.value().is_string());
    BOOST_CHECK_EQUAL(resp.value().get_string(), "hello");
}

BOOST_AUTO_TEST_CASE(parse_request_with_namespace_prefix)
{
    // Test request parsing with namespace prefix
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<ns:methodCall xmlns:ns=\"http://example.com/ns/\">"
        "<ns:methodName>test.method</ns:methodName>"
        "<ns:params>"
        "<ns:param><ns:value><ns:i4>99</ns:i4></ns:value></ns:param>"
        "</ns:params>"
        "</ns:methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "test.method");
    BOOST_CHECK_EQUAL(req->get_params().size(), 1u);
    BOOST_CHECK_EQUAL(req->get_params()[0].get_int(), 99);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(value_type_tests)

BOOST_AUTO_TEST_CASE(parse_double_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><double>3.14159</double></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_double());
    BOOST_CHECK_CLOSE(resp.value().get_double(), 3.14159, 0.0001);
}

BOOST_AUTO_TEST_CASE(parse_bool_value_true)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><boolean>1</boolean></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_bool());
    BOOST_CHECK_EQUAL(resp.value().get_bool(), true);
}

BOOST_AUTO_TEST_CASE(parse_bool_value_false)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><boolean>0</boolean></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_bool());
    BOOST_CHECK_EQUAL(resp.value().get_bool(), false);
}

BOOST_AUTO_TEST_CASE(parse_int64_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><i8>9223372036854775807</i8></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_int64());
    BOOST_CHECK_EQUAL(resp.value().get_int64(), 9223372036854775807LL);
}

BOOST_AUTO_TEST_CASE(parse_nested_array)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value>"
        "<array><data>"
        "<value><array><data>"
        "<value><i4>1</i4></value>"
        "<value><i4>2</i4></value>"
        "</data></array></value>"
        "<value><array><data>"
        "<value><i4>3</i4></value>"
        "<value><i4>4</i4></value>"
        "</data></array></value>"
        "</data></array>"
        "</value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_array());
    BOOST_CHECK_EQUAL(resp.value().size(), 2u);
    BOOST_CHECK(resp.value()[0].is_array());
    BOOST_CHECK_EQUAL(resp.value()[0][0].get_int(), 1);
}

BOOST_AUTO_TEST_CASE(parse_nested_struct)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value>"
        "<struct>"
        "<member><name>outer</name><value>"
        "<struct>"
        "<member><name>inner</name><value><string>nested</string></value></member>"
        "</struct>"
        "</value></member>"
        "</struct>"
        "</value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_struct());
    BOOST_CHECK(resp.value()["outer"].is_struct());
    BOOST_CHECK_EQUAL(resp.value()["outer"]["inner"].get_string(), "nested");
}

BOOST_AUTO_TEST_CASE(parse_nil_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><nil/></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_nil());
}

BOOST_AUTO_TEST_CASE(dump_nil_value)
{
    Response resp(new Value(Nil()));
    std::string xml = dump_response(resp);
    BOOST_CHECK(xml.find("<nil/>") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(xml_parsing_edge_cases)

BOOST_AUTO_TEST_CASE(parse_empty_string_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><string></string></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_string());
    BOOST_CHECK(resp.value().get_string().empty());
}

BOOST_AUTO_TEST_CASE(parse_value_without_type_tag)
{
    // Value without type tag should be treated as string
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value>implicit string</value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_string());
    BOOST_CHECK_EQUAL(resp.value().get_string(), "implicit string");
}

BOOST_AUTO_TEST_CASE(parse_base64_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><base64>SGVsbG8gV29ybGQ=</base64></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_binary());
}

BOOST_AUTO_TEST_CASE(parse_datetime_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><dateTime.iso8601>20260101T12:00:00</dateTime.iso8601></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_datetime());
}

BOOST_AUTO_TEST_CASE(parse_request_without_params_element)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>no.params</methodName>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "no.params");
    BOOST_CHECK(req->get_params().empty());
}

BOOST_AUTO_TEST_CASE(parse_empty_array)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><array><data></data></array></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_array());
    BOOST_CHECK_EQUAL(resp.value().size(), 0u);
}

BOOST_AUTO_TEST_CASE(parse_struct_with_member)
{
    // Test struct parsing using dump/parse roundtrip
    Struct s;
    s.insert("key", Value("val"));
    Response orig(new Value(s));

    std::string xml = dump_response(orig);
    Response parsed = parse_response(xml);

    BOOST_CHECK(!parsed.is_fault());
    BOOST_CHECK(parsed.value().is_struct());
    BOOST_CHECK_EQUAL(parsed.value()["key"].get_string(), "val");
}

BOOST_AUTO_TEST_CASE(parse_negative_int)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><i4>-12345</i4></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_int());
    BOOST_CHECK_EQUAL(resp.value().get_int(), -12345);
}

BOOST_AUTO_TEST_CASE(parse_negative_double)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><double>-123.456</double></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_double());
    BOOST_CHECK_CLOSE(resp.value().get_double(), -123.456, 0.001);
}

BOOST_AUTO_TEST_CASE(parse_special_chars_in_string)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><string>&lt;test&gt; &amp; \"quoted\"</string></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_string());
    BOOST_CHECK_EQUAL(resp.value().get_string(), "<test> & \"quoted\"");
}

BOOST_AUTO_TEST_CASE(dump_special_chars_in_string)
{
    Param_list params;
    params.emplace_back("<test> & \"quoted\"");
    Request req("test", params);
    std::string xml = dump_request(req);

    // Should be XML-escaped
    BOOST_CHECK(xml.find("&lt;") != std::string::npos);
    BOOST_CHECK(xml.find("&gt;") != std::string::npos);
    BOOST_CHECK(xml.find("&amp;") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(parse_mixed_array)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<params>"
        "<param><value><array><data>"
        "<value><i4>1</i4></value>"
        "<value><string>two</string></value>"
        "<value><boolean>1</boolean></value>"
        "<value><double>4.0</double></value>"
        "</data></array></value></param>"
        "</params>"
        "</methodResponse>";

    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_array());
    BOOST_CHECK_EQUAL(resp.value().size(), 4u);
    BOOST_CHECK(resp.value()[0].is_int());
    BOOST_CHECK(resp.value()[1].is_string());
    BOOST_CHECK(resp.value()[2].is_bool());
    BOOST_CHECK(resp.value()[3].is_double());
}

BOOST_AUTO_TEST_CASE(fault_with_negative_code)
{
    Response resp(-32600, "Invalid Request");
    std::string xml = dump_response(resp);
    Response parsed = parse_response(xml);

    BOOST_CHECK(parsed.is_fault());
    BOOST_CHECK_EQUAL(parsed.fault_code(), -32600);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(server_mode_serialization)

BOOST_AUTO_TEST_CASE(response_string_without_omit_tag)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(false);

    Response resp(new Value("test string"));
    std::string xml = dump_response(resp);

    // Should have <string> tag
    BOOST_CHECK(xml.find("<string>") != std::string::npos);
    BOOST_CHECK(xml.find("</string>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_string_with_omit_tag)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(true);

    Response resp(new Value("test string"));
    std::string xml = dump_response(resp);

    // Should NOT have <string> tag (just raw text in <value>)
    BOOST_CHECK(xml.find("<string>") == std::string::npos);
    BOOST_CHECK(xml.find("</string>") == std::string::npos);
    // But should still have the string content within <value>
    BOOST_CHECK(xml.find("test string") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_string_with_omit_tag_roundtrip)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(true);

    Response resp(new Value("roundtrip test"));
    std::string xml = dump_response(resp);
    Response parsed = parse_response(xml);

    BOOST_CHECK(!parsed.is_fault());
    BOOST_CHECK(parsed.value().is_string());
    BOOST_CHECK_EQUAL(parsed.value().get_string(), "roundtrip test");
}

BOOST_AUTO_TEST_CASE(response_struct_with_string_omit_tag)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(true);

    Struct s;
    s.insert("key", Value("value"));
    Response resp(new Value(s));
    std::string xml = dump_response(resp);

    // String values in struct should not have <string> tag
    BOOST_CHECK(xml.find("<string>") == std::string::npos);
    BOOST_CHECK(xml.find("value") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_array_with_string_omit_tag)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(true);

    Array arr;
    arr.push_back(Value("first"));
    arr.push_back(Value("second"));
    Response resp(new Value(arr));
    std::string xml = dump_response(resp);

    // String values in array should not have <string> tag
    BOOST_CHECK(xml.find("<string>") == std::string::npos);
    BOOST_CHECK(xml.find("first") != std::string::npos);
    BOOST_CHECK(xml.find("second") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_fault_with_string_omit_tag)
{
    OmitStringTagGuard guard;  // RAII ensures restoration even on failure
    Value::omit_string_tag_in_responses(true);

    Response resp(500, "Server error message");
    std::string xml = dump_response(resp);

    // Fault string should not have <string> tag
    BOOST_CHECK(xml.find("<string>") == std::string::npos);
    BOOST_CHECK(xml.find("Server error message") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(parser_state_machine_tests)

BOOST_AUTO_TEST_CASE(parse_empty_int_with_default)
{
    DefaultIntGuard guard;  // RAII ensures cleanup even on failure
    Value::set_default_int(42);
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><i4></i4></value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_int());
    BOOST_CHECK_EQUAL(resp.value().get_int(), 42);
}

BOOST_AUTO_TEST_CASE(parse_empty_int64_with_default)
{
    DefaultInt64Guard guard;  // RAII ensures cleanup even on failure
    Value::set_default_int64(9876543210LL);
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><i8></i8></value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_int64());
    BOOST_CHECK_EQUAL(resp.value().get_int64(), 9876543210LL);
}

BOOST_AUTO_TEST_CASE(parse_empty_int_without_default_throws)
{
    DefaultIntGuard guard;  // RAII ensures cleanup even on failure
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><i4></i4></value></param></params></methodResponse>";
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(parse_empty_int64_without_default_throws)
{
    DefaultInt64Guard guard;  // RAII ensures cleanup even on failure
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><i8></i8></value></param></params></methodResponse>";
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(parse_empty_binary_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><base64></base64></value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_binary());
    BOOST_CHECK(resp.value().get_binary().get_data().empty());
}

BOOST_AUTO_TEST_CASE(parse_empty_value_tag)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value></value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_string());
    BOOST_CHECK(resp.value().get_string().empty());
}

BOOST_AUTO_TEST_CASE(parse_struct_with_empty_value_member)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value>"
        "<struct><member><name>key</name><value></value></member></struct>"
        "</value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_struct());
    BOOST_CHECK(resp.value()["key"].is_string());
    BOOST_CHECK(resp.value()["key"].get_string().empty());
}

BOOST_AUTO_TEST_CASE(parse_array_with_empty_value)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value>"
        "<array><data><value></value><value><i4>42</i4></value></data></array>"
        "</value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK(resp.value().is_array());
    BOOST_CHECK_EQUAL(resp.value().size(), 2u);
    BOOST_CHECK(resp.value()[0].is_string());
    BOOST_CHECK_EQUAL(resp.value()[1].get_int(), 42);
}

BOOST_AUTO_TEST_CASE(parse_deeply_nested_struct)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value>"
        "<struct><member><name>l1</name><value>"
        "<struct><member><name>l2</name><value>"
        "<struct><member><name>l3</name><value><string>deep</string></value></member></struct>"
        "</value></member></struct>"
        "</value></member></struct>"
        "</value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK_EQUAL(resp.value()["l1"]["l2"]["l3"].get_string(), "deep");
}

BOOST_AUTO_TEST_CASE(parse_struct_multiple_members)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value>"
        "<struct>"
        "<member><name>a</name><value><i4>1</i4></value></member>"
        "<member><name>b</name><value><i4>2</i4></value></member>"
        "<member><name>c</name><value><i4>3</i4></value></member>"
        "</struct>"
        "</value></param></params></methodResponse>";
    Response resp = parse_response(xml);
    BOOST_CHECK_EQUAL(resp.value()["a"].get_int(), 1);
    BOOST_CHECK_EQUAL(resp.value()["b"].get_int(), 2);
    BOOST_CHECK_EQUAL(resp.value()["c"].get_int(), 3);
}

BOOST_AUTO_TEST_CASE(dump_request_with_all_types)
{
    Param_list params;
    params.emplace_back(42);
    params.emplace_back(static_cast<int64_t>(123456789012LL));
    params.emplace_back(3.14);
    params.emplace_back(true);
    params.emplace_back("test");
    params.emplace_back(Nil());
    Request req("test.allTypes", params);
    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("<i4>42</i4>") != std::string::npos);
    BOOST_CHECK(xml.find("<i8>123456789012</i8>") != std::string::npos);
    BOOST_CHECK(xml.find("<boolean>1</boolean>") != std::string::npos);
    BOOST_CHECK(xml.find("<nil/>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(dump_request_with_nested_struct)
{
    Struct inner;
    inner.insert("nk", Value("nv"));
    Struct outer;
    outer.insert("inner", Value(inner));
    Param_list params;
    params.emplace_back(outer);
    Request req("test.nested", params);
    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("<name>inner</name>") != std::string::npos);
    BOOST_CHECK(xml.find("<name>nk</name>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(dump_request_with_binary)
{
    std::unique_ptr<Binary_data> bin(Binary_data::from_data("bin"));
    Param_list params;
    params.emplace_back(*bin);
    Request req("test.bin", params);
    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("<base64>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(dump_request_with_datetime)
{
    Date_time dt(std::string("20260108T12:30:45"));
    Param_list params;
    params.emplace_back(dt);
    Request req("test.dt", params);
    std::string xml = dump_request(req);
    BOOST_CHECK(xml.find("<dateTime.iso8601>20260108T12:30:45</dateTime.iso8601>") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(parse_empty_boolean_throws)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><boolean></boolean></value></param></params></methodResponse>";
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(parse_empty_double_throws)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><double></double></value></param></params></methodResponse>";
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(parse_empty_datetime_throws)
{
    // Empty datetime causes XML_RPC_violation at parsing level
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse><params><param><value><dateTime.iso8601></dateTime.iso8601></value></param></params></methodResponse>";
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(error_handling_tests)

BOOST_AUTO_TEST_CASE(parse_malformed_xml_throws)
{
    std::string xml = "not valid xml at all";
    BOOST_CHECK_THROW(parse_response(xml), Parse_error);
}

BOOST_AUTO_TEST_CASE(parse_missing_method_name_throws)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<params></params>"
        "</methodCall>";

    BOOST_CHECK_THROW(parse_request(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_CASE(parse_empty_method_name_accepted)
{
    // Empty method name is accepted by the parser (validation happens at dispatch)
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName></methodName>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK(req->get_name().empty());
}

BOOST_AUTO_TEST_CASE(parse_invalid_root_element_throws)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<invalid>content</invalid>";

    BOOST_CHECK_THROW(parse_request(xml), XML_RPC_violation);
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

// Test parsing fault with wrong field names
// Covers response_parser.cc line 74 (fault struct field validation)
BOOST_AUTO_TEST_CASE(parse_fault_wrong_field_name_throws)
{
    // Fault with wrong field name instead of faultCode
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<fault><value><struct>"
        "<member><name>errorCode</name><value><int>500</int></value></member>"
        "<member><name>faultString</name><value><string>Error</string></value></member>"
        "</struct></value></fault>"
        "</methodResponse>";

    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

// Test parsing fault with missing faultString field
BOOST_AUTO_TEST_CASE(parse_fault_missing_field_throws)
{
    // Fault with only faultCode, missing faultString
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<fault><value><struct>"
        "<member><name>faultCode</name><value><int>500</int></value></member>"
        "</struct></value></fault>"
        "</methodResponse>";

    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

// Test parsing fault with extra fields is rejected (strict validation)
// Covers response_parser.cc line 73 (s.size() != 2 check)
BOOST_AUTO_TEST_CASE(parse_fault_extra_fields_rejected)
{
    // Fault with extra field - libiqxmlrpc uses strict validation
    // requiring exactly 2 fields (faultCode and faultString)
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodResponse>"
        "<fault><value><struct>"
        "<member><name>faultCode</name><value><int>500</int></value></member>"
        "<member><name>faultString</name><value><string>Error</string></value></member>"
        "<member><name>extra</name><value><string>Ignored</string></value></member>"
        "</struct></value></fault>"
        "</methodResponse>";

    // Strict validation rejects extra fields (s.size() != 2)
    BOOST_CHECK_THROW(parse_response(xml), XML_RPC_violation);
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Additional coverage tests for request_parser.cc
// These tests exercise the emplace_back path with complex parameter types
//=============================================================================

BOOST_AUTO_TEST_SUITE(request_parser_coverage_tests)

// Test request parsing with struct parameter
// Covers request_parser.cc line 47 (emplace_back with struct)
BOOST_AUTO_TEST_CASE(parse_request_with_struct_param)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.struct</methodName>"
        "<params>"
        "<param><value><struct>"
        "<member><name>key1</name><value><i4>42</i4></value></member>"
        "<member><name>key2</name><value><string>hello</string></value></member>"
        "</struct></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "test.struct");
    BOOST_CHECK_EQUAL(req->get_params().size(), 1u);
    BOOST_CHECK(req->get_params()[0].is_struct());
    BOOST_CHECK_EQUAL(req->get_params()[0]["key1"].get_int(), 42);
    BOOST_CHECK_EQUAL(req->get_params()[0]["key2"].get_string(), "hello");
}

// Test request parsing with array parameter
// Covers request_parser.cc line 47 (emplace_back with array)
BOOST_AUTO_TEST_CASE(parse_request_with_array_param)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.array</methodName>"
        "<params>"
        "<param><value><array><data>"
        "<value><i4>1</i4></value>"
        "<value><i4>2</i4></value>"
        "<value><i4>3</i4></value>"
        "</data></array></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), "test.array");
    BOOST_CHECK_EQUAL(req->get_params().size(), 1u);
    BOOST_CHECK(req->get_params()[0].is_array());
    BOOST_CHECK_EQUAL(req->get_params()[0].size(), 3u);
    BOOST_CHECK_EQUAL(req->get_params()[0][0].get_int(), 1);
    BOOST_CHECK_EQUAL(req->get_params()[0][2].get_int(), 3);
}

// Test request parsing with nested struct in array
// Covers multiple emplace_back invocations with complex nested types
BOOST_AUTO_TEST_CASE(parse_request_nested_complex)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.nested</methodName>"
        "<params>"
        "<param><value><array><data>"
        "<value><struct>"
        "<member><name>id</name><value><i4>1</i4></value></member>"
        "</struct></value>"
        "<value><struct>"
        "<member><name>id</name><value><i4>2</i4></value></member>"
        "</struct></value>"
        "</data></array></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_params().size(), 1u);
    BOOST_CHECK(req->get_params()[0].is_array());
    BOOST_CHECK_EQUAL(req->get_params()[0].size(), 2u);
    BOOST_CHECK(req->get_params()[0][0].is_struct());
    BOOST_CHECK_EQUAL(req->get_params()[0][0]["id"].get_int(), 1);
    BOOST_CHECK_EQUAL(req->get_params()[0][1]["id"].get_int(), 2);
}

// Test request parsing with many parameters
// Exercises multiple emplace_back calls in sequence
BOOST_AUTO_TEST_CASE(parse_request_many_params)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.many</methodName>"
        "<params>"
        "<param><value><i4>1</i4></value></param>"
        "<param><value><string>two</string></value></param>"
        "<param><value><boolean>1</boolean></value></param>"
        "<param><value><double>4.0</double></value></param>"
        "<param><value><i4>5</i4></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_params().size(), 5u);
    BOOST_CHECK_EQUAL(req->get_params()[0].get_int(), 1);
    BOOST_CHECK_EQUAL(req->get_params()[1].get_string(), "two");
    BOOST_CHECK_EQUAL(req->get_params()[2].get_bool(), true);
    BOOST_CHECK_CLOSE(req->get_params()[3].get_double(), 4.0, 0.001);
    BOOST_CHECK_EQUAL(req->get_params()[4].get_int(), 5);
}

// Test request parsing with datetime and binary parameters
BOOST_AUTO_TEST_CASE(parse_request_datetime_binary)
{
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>test.datetime</methodName>"
        "<params>"
        "<param><value><dateTime.iso8601>20260108T12:30:45</dateTime.iso8601></value></param>"
        "<param><value><base64>SGVsbG8=</base64></value></param>"
        "</params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_params().size(), 2u);
    BOOST_CHECK(req->get_params()[0].is_datetime());
    BOOST_CHECK(req->get_params()[1].is_binary());
    BOOST_CHECK_EQUAL(req->get_params()[1].get_binary().get_data(), "Hello");
}

// Test roundtrip with complex request containing all types
BOOST_AUTO_TEST_CASE(request_complex_roundtrip)
{
    // Build a complex request
    Param_list params;
    params.emplace_back(42);
    params.emplace_back("string");
    params.emplace_back(true);
    params.emplace_back(3.14);

    Struct s;
    s.insert("nested_key", Value("nested_value"));
    params.emplace_back(s);

    Array arr;
    arr.push_back(Value(1));
    arr.push_back(Value(2));
    params.emplace_back(arr);

    Request orig("test.complex", params);

    // Serialize and parse back
    std::string xml = dump_request(orig);
    std::unique_ptr<Request> parsed(parse_request(xml));

    BOOST_REQUIRE(parsed != nullptr);
    BOOST_CHECK_EQUAL(parsed->get_name(), "test.complex");
    BOOST_CHECK_EQUAL(parsed->get_params().size(), 6u);
    BOOST_CHECK_EQUAL(parsed->get_params()[0].get_int(), 42);
    BOOST_CHECK_EQUAL(parsed->get_params()[1].get_string(), "string");
    BOOST_CHECK_EQUAL(parsed->get_params()[2].get_bool(), true);
    BOOST_CHECK(parsed->get_params()[4].is_struct());
    BOOST_CHECK(parsed->get_params()[5].is_array());
}

// Test that method names at the 256-byte limit are accepted at parse time
BOOST_AUTO_TEST_CASE(parse_request_method_name_at_limit)
{
    std::string name(256, 'a');
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>" + name + "</methodName>"
        "<params></params>"
        "</methodCall>";

    std::unique_ptr<Request> req(parse_request(xml));
    BOOST_REQUIRE(req != nullptr);
    BOOST_CHECK_EQUAL(req->get_name(), name);
}

// Test that method names exceeding 256 bytes are rejected at parse time
// Covers parse-time rejection in request_parser.cc;
// dispatcher_manager.cc has a second check as defense-in-depth
BOOST_AUTO_TEST_CASE(parse_request_method_name_over_limit)
{
    std::string name(257, 'a');
    std::string xml =
        "<?xml version=\"1.0\"?>"
        "<methodCall>"
        "<methodName>" + name + "</methodName>"
        "<params></params>"
        "</methodCall>";

    BOOST_CHECK_EXCEPTION(
        parse_request(xml),
        XML_RPC_violation,
        [](const XML_RPC_violation& e) {
            return std::string(e.what()).find("256-byte limit") != std::string::npos;
        });
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// XmlBuilder content_view() tests
// These tests exercise the zero-copy string_view API
//=============================================================================

#include "libiqxmlrpc/xml_builder.h"

BOOST_AUTO_TEST_SUITE(xml_builder_content_view_tests)

// Test content_view() returns same data as content()
BOOST_AUTO_TEST_CASE(content_view_matches_content)
{
    iqxmlrpc::XmlBuilder builder;

    {
        iqxmlrpc::XmlBuilder::Node root(builder, "test");
        root.set_textdata("Hello World");
    }
    builder.stop();

    std::string content_copy = builder.content();
    std::string_view content_view = builder.content_view();

    // content_view should return same data as content
    BOOST_CHECK_EQUAL(std::string(content_view), content_copy);
}

// Test content_view() with empty document (only XML declaration)
BOOST_AUTO_TEST_CASE(content_view_empty_doc)
{
    iqxmlrpc::XmlBuilder builder;
    builder.stop();

    std::string_view view = builder.content_view();
    BOOST_CHECK(!view.empty());  // Should contain XML declaration
    BOOST_CHECK(view.find("<?xml") != std::string_view::npos);
}

// Test content_view() with nested elements
BOOST_AUTO_TEST_CASE(content_view_nested_elements)
{
    iqxmlrpc::XmlBuilder builder;

    {
        iqxmlrpc::XmlBuilder::Node root(builder, "root");
        {
            iqxmlrpc::XmlBuilder::Node child(builder, "child");
            child.set_textdata("nested content");
        }
    }
    builder.stop();

    std::string_view view = builder.content_view();
    BOOST_CHECK(view.find("<root>") != std::string_view::npos);
    BOOST_CHECK(view.find("<child>nested content</child>") != std::string_view::npos);
}

// Test content_view() can be called multiple times with same result
BOOST_AUTO_TEST_CASE(content_view_multiple_calls)
{
    iqxmlrpc::XmlBuilder builder;

    {
        iqxmlrpc::XmlBuilder::Node root(builder, "data");
        root.set_textdata("test");
    }
    builder.stop();

    std::string_view view1 = builder.content_view();
    std::string_view view2 = builder.content_view();

    // Both views should be identical (same pointer and length)
    BOOST_CHECK_EQUAL(view1.data(), view2.data());
    BOOST_CHECK_EQUAL(view1.length(), view2.length());
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// XmlBuilder error handling
//=============================================================================

#include <climits>
#include <libxml/xmlmemory.h>

namespace {

// Apple's libxml2 marks the memory hooks deprecated (since macOS 15.4).
// They still exist, and the test only needs them while it runs.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

// libxml2's own allocator, and how many more allocations may succeed
struct LibxmlAllocState {
  xmlFreeFunc free;
  xmlMallocFunc malloc;
  xmlReallocFunc realloc;
  xmlStrdupFunc strdup;
  long allowed;
  long calls;
};
LibxmlAllocState g_alloc;

bool
allocAllowed()
{
  return g_alloc.calls++ < g_alloc.allowed;
}

void*
limitedMalloc(size_t size)
{
  return allocAllowed() ? g_alloc.malloc(size) : nullptr;
}

void*
limitedRealloc(void* mem, size_t size)
{
  return allocAllowed() ? g_alloc.realloc(mem, size) : nullptr;
}

char*
limitedStrdup(const char* str)
{
  return allocAllowed() ? g_alloc.strdup(str) : nullptr;
}

// While it exists, libxml2's allocations fail once `allowed` of them have
// succeeded. calls() counts the allocations libxml2 asked for. If libxml2
// won't hand over its allocator, nothing is changed and calls() stays 0.
class LibxmlAllocLimit {
public:
  explicit LibxmlAllocLimit(long allowed)
  {
    g_alloc.allowed = allowed;
    g_alloc.calls = 0;
    if (xmlMemGet(&g_alloc.free, &g_alloc.malloc, &g_alloc.realloc, &g_alloc.strdup) != 0
        || !g_alloc.free || !g_alloc.malloc || !g_alloc.realloc || !g_alloc.strdup)
      return;
    installed_ = xmlMemSetup(g_alloc.free, limitedMalloc, limitedRealloc, limitedStrdup) == 0;
  }

  ~LibxmlAllocLimit()
  {
    if (installed_)
      xmlMemSetup(g_alloc.free, g_alloc.malloc, g_alloc.realloc, g_alloc.strdup);
  }

  LibxmlAllocLimit(const LibxmlAllocLimit&) = delete;
  LibxmlAllocLimit& operator=(const LibxmlAllocLimit&) = delete;

  long
  calls() const { return g_alloc.calls; }

private:
  bool installed_ = false;
};

#pragma GCC diagnostic pop

struct FinishResult {
  bool stop_failed = false;
  bool content_failed = false;
  std::string content{};
  long allocs = 0;
};

// Builds about 20 KB of XML, so libxml2 has to grow its buffers, and finishes
// it the way request.cc and response.cc do: stop() while the root element is
// still open, then content() or content_view(). From stop() on, libxml2 may
// make only `allowed` allocations. The content is read even after stop()
// failed, because it must not then come back as part of the document.
FinishResult
buildAndFinish(bool use_view, long allowed)
{
  FinishResult r;
  iqxmlrpc::XmlBuilder builder;
  iqxmlrpc::XmlBuilder::Node root(builder, "root");
  for (int i = 0; i < 20; ++i) {
    iqxmlrpc::XmlBuilder::Node item(builder, "item");
    item.set_textdata(std::string(1000, static_cast<char>('a' + i)));
  }

  LibxmlAllocLimit limit(allowed);
  try {
    builder.stop();
  } catch (const iqxmlrpc::XmlBuild_error&) {
    r.stop_failed = true;
  }
  try {
    r.content = use_view ? std::string(builder.content_view()) : builder.content();
  } catch (const iqxmlrpc::XmlBuild_error&) {
    r.content_failed = true;
  }
  r.allocs = limit.calls();
  return r;
}

} // namespace

BOOST_AUTO_TEST_SUITE(xml_builder_error_tests)

// If libxml2 runs out of memory while stop() and content() or content_view()
// finish the document, XmlBuilder must throw XmlBuild_error rather than return
// the document with its end missing. Each run fails a different one of the
// allocations those calls make.
BOOST_AUTO_TEST_CASE(out_of_memory_while_finishing_is_reported)
{
  for (bool use_view : {false, true}) {
    const char* accessor = use_view ? "content_view()" : "content()";
    const FinishResult full = buildAndFinish(use_view, LONG_MAX);
    BOOST_REQUIRE(!full.stop_failed && !full.content_failed);
    BOOST_TEST_MESSAGE("stop() and " << accessor << " make " << full.allocs
                       << " allocations");

    int reported = 0;
    for (long allowed = 0; allowed < full.allocs; ++allowed) {
      const FinishResult r = buildAndFinish(use_view, allowed);
      if (r.stop_failed || r.content_failed)
        ++reported;
      BOOST_CHECK_MESSAGE(!r.stop_failed || r.content_failed,
          "allocation " << allowed + 1 << " of " << full.allocs << " failed: "
          "stop() threw, but " << accessor << " still returned "
          << r.content.size() << " bytes");
      BOOST_CHECK_MESSAGE(r.stop_failed || r.content_failed || r.content == full.content,
          "allocation " << allowed + 1 << " of " << full.allocs << " failed: "
          << accessor << " returned " << r.content.size() << " of "
          << full.content.size() << " bytes and no error");
    }
    // Some libxml2 versions have room left in their buffers and allocate
    // nothing here, or don't let the test replace their allocator. Then there
    // is nothing to fail.
    if (full.allocs > 0)
      BOOST_CHECK_GT(reported, 0);
  }
}

BOOST_AUTO_TEST_SUITE_END()

// vim:ts=2:sw=2:et
