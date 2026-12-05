#define BOOST_TEST_MODULE http_test
#include <atomic>
#include <cctype>
#include <chrono>
#include <clocale>
#include <ctime>
#include <initializer_list>
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <boost/test/test_tools.hpp>
#include <boost/test/unit_test.hpp>
#include "libiqxmlrpc/http.h"
#include "libiqxmlrpc/http_errors.h"
#include "libiqxmlrpc/http_host.h"
#include "libiqxmlrpc/client_opts.h"
#include "libiqxmlrpc/parse_depth.h"
#include "libiqxmlrpc/value.h"
#include "test_locale.h"

using namespace boost::unit_test;
using namespace iqxmlrpc;
using namespace iqxmlrpc::http;

BOOST_AUTO_TEST_SUITE(response_header_tests)

BOOST_AUTO_TEST_CASE(response_header_default_construction)
{
    Response_header hdr;
    BOOST_CHECK_EQUAL(hdr.code(), 200);
    BOOST_CHECK_EQUAL(hdr.phrase(), "OK");
}

BOOST_AUTO_TEST_CASE(response_header_custom_code)
{
    Response_header hdr(404, "Not Found");
    BOOST_CHECK_EQUAL(hdr.code(), 404);
    BOOST_CHECK_EQUAL(hdr.phrase(), "Not Found");
}

BOOST_AUTO_TEST_CASE(response_header_500_error)
{
    Response_header hdr(500, "Internal Server Error");
    BOOST_CHECK_EQUAL(hdr.code(), 500);
    BOOST_CHECK_EQUAL(hdr.phrase(), "Internal Server Error");
}

BOOST_AUTO_TEST_CASE(response_header_dump)
{
    Response_header hdr(200, "OK");
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("HTTP/1.1 200 OK") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_header_parse_valid)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 100";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.code(), 200);
    BOOST_CHECK_EQUAL(hdr.content_length(), 100u);
}

BOOST_AUTO_TEST_CASE(response_header_parse_404)
{
    std::string raw_header = "HTTP/1.1 404 Not Found\r\ncontent-length: 0";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.code(), 404);
}

BOOST_AUTO_TEST_CASE(response_header_server)
{
    Response_header hdr;
    std::string server = hdr.server();
    BOOST_CHECK(!server.empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(request_header_tests)

BOOST_AUTO_TEST_CASE(request_header_construction)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    BOOST_CHECK_EQUAL(hdr.uri(), "/RPC2");
    BOOST_CHECK_EQUAL(hdr.host(), "localhost:8080");
}

BOOST_AUTO_TEST_CASE(request_header_dump)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("POST /RPC2 HTTP/1.0") != std::string::npos);
    BOOST_CHECK(dump.find("host: localhost:8080") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(request_header_parse_valid)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost:8080\r\ncontent-length: 50";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.uri(), "/RPC2");
    BOOST_CHECK_EQUAL(hdr.content_length(), 50u);
}

BOOST_AUTO_TEST_CASE(request_header_parse_get_method_throws)
{
    std::string raw_header = "GET /RPC2 HTTP/1.1\r\nhost: localhost:8080\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Method_not_allowed);
}

BOOST_AUTO_TEST_CASE(request_header_parse_empty_first_line_throws)
{
    // Empty first line (after split) results in Bad_request since there's no method line
    std::string raw_header = "\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Bad_request);
}

BOOST_AUTO_TEST_CASE(request_header_user_agent)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    std::string agent = hdr.agent();
    BOOST_CHECK(!agent.empty());
}

BOOST_AUTO_TEST_CASE(request_header_no_authinfo)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    BOOST_CHECK(!hdr.has_authinfo());
}

BOOST_AUTO_TEST_CASE(request_header_set_and_get_authinfo)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    hdr.set_authinfo("user", "password");
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "password");
}

BOOST_AUTO_TEST_CASE(request_header_get_authinfo_without_auth_throws)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    std::string user, password;
    BOOST_CHECK_THROW(hdr.get_authinfo(user, password), Unauthorized);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(header_options_tests)

BOOST_AUTO_TEST_CASE(header_content_length)
{
    Response_header hdr;
    hdr.set_content_length(1024);
    BOOST_CHECK_EQUAL(hdr.content_length(), 1024u);
}

BOOST_AUTO_TEST_CASE(header_missing_content_length_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_THROW(hdr.content_length(), Length_required);
}

BOOST_AUTO_TEST_CASE(header_keep_alive_default_false)
{
    Response_header hdr;
    BOOST_CHECK(!hdr.conn_keep_alive());
}

BOOST_AUTO_TEST_CASE(header_keep_alive_set_true)
{
    Response_header hdr;
    hdr.set_conn_keep_alive(true);
    BOOST_CHECK(hdr.conn_keep_alive());
}

BOOST_AUTO_TEST_CASE(header_keep_alive_set_false)
{
    Response_header hdr;
    hdr.set_conn_keep_alive(true);
    hdr.set_conn_keep_alive(false);
    BOOST_CHECK(!hdr.conn_keep_alive());
}

BOOST_AUTO_TEST_CASE(header_set_option)
{
    Response_header hdr;
    hdr.set_option("x-custom-header", "custom-value");
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("x-custom-header: custom-value") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(header_xheaders)
{
    Response_header hdr;
    XHeaders xheaders;
    xheaders["x-test-1"] = "value1";
    xheaders["x-test-2"] = "value2";
    hdr.set_xheaders(xheaders);

    XHeaders retrieved;
    hdr.get_xheaders(retrieved);
    BOOST_CHECK(retrieved.find("x-test-1") != retrieved.end());
    BOOST_CHECK(retrieved.find("x-test-2") != retrieved.end());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(packet_tests)

BOOST_AUTO_TEST_CASE(packet_construction)
{
    std::string content = "<xml>test</xml>";
    Packet pkt(new Response_header(), content);
    BOOST_CHECK_EQUAL(pkt.content(), content);
    BOOST_CHECK_EQUAL(pkt.header()->content_length(), content.length());
}

BOOST_AUTO_TEST_CASE(packet_dump)
{
    std::string content = "<xml>test</xml>";
    Packet pkt(new Response_header(200, "OK"), content);
    std::string dump = pkt.dump();
    BOOST_CHECK(dump.find("HTTP/1.1 200 OK") != std::string::npos);
    BOOST_CHECK(dump.find(content) != std::string::npos);
}

BOOST_AUTO_TEST_CASE(packet_set_keep_alive)
{
    Packet pkt(new Response_header(), "test");
    BOOST_CHECK(!pkt.header()->conn_keep_alive());
    pkt.set_keep_alive(true);
    BOOST_CHECK(pkt.header()->conn_keep_alive());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(packet_reader_tests)

BOOST_AUTO_TEST_CASE(packet_reader_read_response)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_CASE(packet_reader_read_response_header_only)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 100\r\n\r\npartial";
    auto pkt = reader.read_response(raw, true);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK(pkt->content().empty());
}

BOOST_AUTO_TEST_CASE(packet_reader_read_request)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_CASE(packet_reader_incremental_read)
{
    Packet_reader reader;
    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\n", false);
    BOOST_CHECK(pkt == nullptr);
    pkt = reader.read_response("content-length: 4\r\n\r\n", false);
    BOOST_CHECK(pkt == nullptr);
    pkt = reader.read_response("test", false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_CASE(packet_reader_max_size)
{
    Packet_reader reader;
    reader.set_max_size(10);
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 1000\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_request(raw), Request_too_large);
}

BOOST_AUTO_TEST_CASE(packet_reader_empty_throws)
{
    Packet_reader reader;
    BOOST_CHECK_THROW(reader.read_request(""), Malformed_packet);
}

BOOST_AUTO_TEST_CASE(packet_reader_verification_level)
{
    Packet_reader reader;
    reader.set_verification_level(HTTP_CHECK_STRICT);
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\ncontent-type: application/json\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Unsupported_content_type);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(http_error_tests)

BOOST_AUTO_TEST_CASE(bad_request_error)
{
    Bad_request err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 400);
}

BOOST_AUTO_TEST_CASE(unauthorized_error)
{
    Unauthorized err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 401);
}

BOOST_AUTO_TEST_CASE(method_not_allowed_error)
{
    Method_not_allowed err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 405);
}

// RFC 7231, 7.4.1: a 405 response lists the allowed methods in "Allow".
BOOST_AUTO_TEST_CASE(method_not_allowed_sends_allow_header)
{
    Method_not_allowed err;
    BOOST_CHECK(err.dump().find("\r\nallow: POST\r\n") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(length_required_error)
{
    Length_required err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 411);
}

BOOST_AUTO_TEST_CASE(request_too_large_error)
{
    Request_too_large err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 413);
}

BOOST_AUTO_TEST_CASE(unsupported_content_type_error)
{
    Unsupported_content_type err("application/json");
    BOOST_CHECK_EQUAL(err.response_header()->code(), 415);
}

BOOST_AUTO_TEST_CASE(expectation_failed_error)
{
    Expectation_failed err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 417);
}

BOOST_AUTO_TEST_CASE(error_response_dump)
{
    Bad_request err;
    std::string dump = err.dump();
    BOOST_CHECK(dump.find("400") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(malformed_packet_tests)

BOOST_AUTO_TEST_CASE(malformed_packet_default)
{
    Malformed_packet err;
    std::string what = err.what();
    BOOST_CHECK(what.find("Malformed") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(malformed_packet_with_domain)
{
    Malformed_packet err("test domain");
    std::string what = err.what();
    BOOST_CHECK(what.find("test domain") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(parse_missing_colon_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nbad option without colon\r\n";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

BOOST_AUTO_TEST_CASE(parse_bad_content_length_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: abc\r\n";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(validator_tests)

BOOST_AUTO_TEST_CASE(content_type_text_xml_valid)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-type: text/xml";
    BOOST_CHECK_NO_THROW(Response_header(HTTP_CHECK_STRICT, raw_header));
}

BOOST_AUTO_TEST_CASE(content_type_text_xml_with_charset)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-type: text/xml; charset=utf-8";
    BOOST_CHECK_NO_THROW(Response_header(HTTP_CHECK_STRICT, raw_header));
}

BOOST_AUTO_TEST_CASE(content_type_case_insensitive)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-type: TEXT/XML";
    BOOST_CHECK_NO_THROW(Response_header(HTTP_CHECK_STRICT, raw_header));
}

BOOST_AUTO_TEST_CASE(content_type_invalid_throws_strict)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-type: application/json";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_STRICT, raw_header), Unsupported_content_type);
}

BOOST_AUTO_TEST_CASE(content_type_invalid_ok_weak)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-type: application/json";
    BOOST_CHECK_NO_THROW(Response_header(HTTP_CHECK_WEAK, raw_header));
}

BOOST_AUTO_TEST_CASE(content_length_negative_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: -1\r\n";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

BOOST_AUTO_TEST_CASE(content_length_with_spaces_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 1 2 3\r\n";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

BOOST_AUTO_TEST_CASE(expect_continue_valid)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\nexpect: 100-continue";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.expect_continue());
}

BOOST_AUTO_TEST_CASE(expect_continue_case_insensitive)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\nexpect: 100-CONTINUE";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.expect_continue());
}

BOOST_AUTO_TEST_CASE(expect_invalid_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\nexpect: 200-ok";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Expectation_failed);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(packet_reader_advanced_tests)

BOOST_AUTO_TEST_CASE(packet_reader_expect_continue)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\nexpect: 100-continue\r\n\r\n";
    auto pkt = reader.read_request(raw);
    BOOST_CHECK(pkt == nullptr);  // Waiting for continue
    BOOST_CHECK(reader.expect_continue());
}

BOOST_AUTO_TEST_CASE(packet_reader_set_continue_sent)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\nexpect: 100-continue\r\n\r\n";
    reader.read_request(raw);
    BOOST_CHECK(reader.expect_continue());
    reader.set_continue_sent();
    BOOST_CHECK(!reader.expect_continue());
}

BOOST_AUTO_TEST_CASE(packet_reader_zero_content_length)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\n\r\n";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK(pkt->content().empty());
}

BOOST_AUTO_TEST_CASE(packet_reader_lf_line_ending)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\nhost: localhost\ncontent-length: 4\n\ntest";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

// Headers end with CRLF, but the empty line with LF ("\r\n\n"). Mixed line
// ends are rejected: see header_line_syntax_tests.
BOOST_AUTO_TEST_CASE(packet_reader_mixed_crlf_lf_separator)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\n\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_response_mixed_crlf_lf_separator)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\ntest";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_no_separator_incomplete)
{
    // Test that single \r or \n is not treated as separator
    Packet_reader reader;

    // Only single \r - should not find separator (returns null, incomplete)
    std::string raw1 = "POST /RPC2 HTTP/1.1\rhost: localhost\rcontent-length: 4\rtest";
    auto pkt1 = reader.read_request(raw1);
    BOOST_CHECK(pkt1 == nullptr);  // No valid separator found
}

BOOST_AUTO_TEST_CASE(packet_reader_first_separator_wins)
{
    // Test that the first valid separator is used when multiple patterns exist
    // Content contains what looks like another separator, but first one should win
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 8\r\n\r\naa\r\n\r\nbb";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    // Content should be "aa\r\n\r\nbb" (8 bytes) - the embedded separator is part of content
    BOOST_CHECK_EQUAL(pkt->content(), "aa\r\n\r\nbb");
}

BOOST_AUTO_TEST_CASE(packet_reader_multiple_reads_resets)
{
    Packet_reader reader;
    std::string raw1 = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt1 = reader.read_request(raw1);
    BOOST_REQUIRE(pkt1 != nullptr);

    std::string raw2 = "POST /other HTTP/1.1\r\nhost: example.com\r\ncontent-length: 5\r\n\r\nhello";
    auto pkt2 = reader.read_request(raw2);
    BOOST_REQUIRE(pkt2 != nullptr);
    BOOST_CHECK_EQUAL(pkt2->content(), "hello");
}

BOOST_AUTO_TEST_CASE(response_header_date_format)
{
    Response_header hdr(200, "OK");
    std::string dump = hdr.dump();
    // Date should be in RFC format: "Thu, 01 Jan 2026 00:00:00 GMT"
    BOOST_CHECK(dump.find("date:") != std::string::npos);
    BOOST_CHECK(dump.find("GMT") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_header_date_caching)
{
    // Two responses created within the same second must produce identical
    // Date headers. Guards against cache corruption in current_date().
    auto extract_date = [](const std::string& dump) {
        size_t pos = dump.find("date: ");
        BOOST_REQUIRE_MESSAGE(pos != std::string::npos, "Date header not found");
        size_t end = dump.find("\r\n", pos);
        BOOST_REQUIRE_MESSAGE(end != std::string::npos, "No CRLF after date header");
        return dump.substr(pos + 6, end - pos - 6);
    };

    // Retry once if we land on a second boundary
    for (int attempt = 0; attempt < 2; ++attempt) {
        Response_header hdr1(200, "OK");
        Response_header hdr2(200, "OK");

        std::string date1 = extract_date(hdr1.dump());
        std::string date2 = extract_date(hdr2.dump());
        if (date1 == date2) {
            BOOST_REQUIRE(!date1.empty());
            return;
        }
    }
    BOOST_FAIL("Could not get two responses in the same second after 2 attempts");
}

BOOST_AUTO_TEST_CASE(response_header_date_concurrent)
{
    // Verify current_date() cache is safe under concurrent access.
    // Multiple threads create Response_headers simultaneously; all dates
    // must not be corrupted (must still contain "date: " and "GMT" substrings).
    constexpr int NUM_THREADS = 4;
    constexpr int ITERS = 500;
    std::atomic<bool> go{false};
    std::atomic<int> valid{0};

    auto worker = [&]() {
        while (!go.load(std::memory_order_acquire)) {}
        for (int i = 0; i < ITERS; ++i) {
            Response_header hdr(200, "OK");
            std::string dump = hdr.dump();
            if (dump.find("date: ") != std::string::npos &&
                dump.find("GMT") != std::string::npos) {
                valid.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(NUM_THREADS);
    for (int i = 0; i < NUM_THREADS; ++i)
        threads.emplace_back(worker);

    go.store(true, std::memory_order_release);
    for (auto& t : threads) t.join();

    BOOST_CHECK_EQUAL(valid.load(), NUM_THREADS * ITERS);
}

BOOST_AUTO_TEST_CASE(request_header_with_query_string)
{
    std::string raw_header = "POST /RPC2?param=value HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.uri(), "/RPC2?param=value");
}

BOOST_AUTO_TEST_CASE(request_header_minimal)
{
    std::string raw_header = "POST / HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.uri(), "/");
}

// The reason phrase is the rest of the status line (RFC 7230, 3.1.2).
BOOST_AUTO_TEST_CASE(response_parse_with_extra_words_in_phrase)
{
    std::string raw_header = "HTTP/1.1 200 OK Fine\r\ncontent-length: 0";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.code(), 200);
    BOOST_CHECK_EQUAL(hdr.phrase(), "OK Fine");
}

BOOST_AUTO_TEST_CASE(response_parse_bad_code)
{
    std::string raw_header = "HTTP/1.1 abc Not A Number\r\ncontent-length: 0";
    BOOST_CHECK_EXCEPTION(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet,
        [](const Malformed_packet& e) {
            return std::string(e.what()).find("status code") != std::string::npos;
        });
}

BOOST_AUTO_TEST_CASE(response_parse_missing_phrase_accepted)
{
    // Missing phrase is accepted (phrase defaults to empty)
    std::string raw_header = "HTTP/1.1 200\r\ncontent-length: 0";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.code(), 200);
    BOOST_CHECK(hdr.phrase().empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(header_edge_cases)

BOOST_AUTO_TEST_CASE(header_option_exists)
{
    Response_header hdr;
    hdr.set_option("x-custom", "value");
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("x-custom: value") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(header_set_content_length_zero)
{
    Response_header hdr;
    hdr.set_content_length(0);
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("content-length: 0") != std::string::npos);
    // Should NOT set content-type for zero length
    // Note: Check for "\ncontent-type:" to avoid matching "x-content-type-options" security header
    BOOST_CHECK(dump.find("\ncontent-type:") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(header_set_content_length_nonzero)
{
    Response_header hdr;
    hdr.set_content_length(100);
    std::string dump = hdr.dump();
    BOOST_CHECK(dump.find("content-length: 100") != std::string::npos);
    BOOST_CHECK(dump.find("content-type: text/xml") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(request_header_default_port_80)
{
    Request_header hdr("/RPC2", "example.com", 80);
    BOOST_CHECK_EQUAL(hdr.host(), "example.com:80");
}

BOOST_AUTO_TEST_CASE(request_header_agent_contains_version)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    std::string agent = hdr.agent();
    BOOST_CHECK(agent.find("Libiqxmlrpc") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_header_server_contains_version)
{
    Response_header hdr;
    std::string server = hdr.server();
    BOOST_CHECK(server.find("Libiqxmlrpc") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(auth_edge_cases)

BOOST_AUTO_TEST_CASE(auth_with_empty_password)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    hdr.set_authinfo("user", "");
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK(password.empty());
}

// Exercises the no-colon branch in get_authinfo() where user = std::move(data).
// set_authinfo("user", "") encodes as "user:" (with colon), so we must manually
// construct credentials without a colon to exercise the move optimization path.
BOOST_AUTO_TEST_CASE(auth_username_without_colon)
{
    // Base64-encode "justusername" (no colon in decoded credentials)
    std::unique_ptr<Binary_data> bin(Binary_data::from_data("justusername"));
    std::string encoded = "Basic " + bin->get_base64();

    std::string raw_header =
        "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\n"
        "authorization: " + encoded + "\r\n\r\n";

    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "justusername");
    BOOST_CHECK(password.empty());
}

BOOST_AUTO_TEST_CASE(auth_with_colon_in_password)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    hdr.set_authinfo("user", "pass:with:colons");
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "pass:with:colons");
}

BOOST_AUTO_TEST_CASE(auth_with_special_chars)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    hdr.set_authinfo("user@domain.com", "p@ss!w0rd#$%");
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user@domain.com");
    BOOST_CHECK_EQUAL(password, "p@ss!w0rd#$%");
}

BOOST_AUTO_TEST_CASE(auth_parse_invalid_scheme_throws)
{
    // Manually construct header with non-Basic auth scheme
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: Digest abc123";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    BOOST_CHECK_THROW(hdr.get_authinfo(user, password), Unauthorized);
}

BOOST_AUTO_TEST_CASE(auth_parse_malformed_single_part_throws)
{
    // Auth with only one part (no space between scheme and credentials)
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: BasicdXNlcjpwYXNz";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    BOOST_CHECK_THROW(hdr.get_authinfo(user, password), Unauthorized);
}

BOOST_AUTO_TEST_CASE(auth_parse_too_many_parts_throws)
{
    // Auth with too many space-separated parts
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: Basic abc def ghi";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    BOOST_CHECK_THROW(hdr.get_authinfo(user, password), Unauthorized);
}

BOOST_AUTO_TEST_CASE(auth_valid_parsed_basic)
{
    // Manually construct with properly encoded Basic auth (user:pass -> dXNlcjpwYXNz)
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: Basic dXNlcjpwYXNz";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK(hdr.has_authinfo());

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "pass");
}

BOOST_AUTO_TEST_CASE(auth_case_insensitive_basic)
{
    // "basic" lowercase should work
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: basic dXNlcjpwYXNz";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "pass");
}

BOOST_AUTO_TEST_CASE(auth_uppercase_basic)
{
    // "BASIC" uppercase should work
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nauthorization: BASIC dXNlcjpwYXNz";
    Request_header hdr(HTTP_CHECK_WEAK, raw_header);

    std::string user, password;
    hdr.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "pass");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(packet_reader_size_checks)

BOOST_AUTO_TEST_CASE(packet_reader_incremental_size_check)
{
    // Test cumulative size checking (total_sz path)
    Packet_reader reader;
    reader.set_max_size(50);  // Small limit

    // First read under limit
    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\n", false);
    BOOST_CHECK(pkt == nullptr);

    // Second read should push over limit
    BOOST_CHECK_THROW(reader.read_response("content-length: 0\r\nsome-extra-long-header: value\r\n", false), Request_too_large);
}

BOOST_AUTO_TEST_CASE(packet_reader_content_length_checked_with_header)
{
    Packet_reader reader;
    reader.set_max_size(100);

    // The declared content-length is checked as soon as the header is
    // parsed, before any body arrives, so that the server can answer
    // "Expect: 100-continue" with the error instead of "100".
    BOOST_CHECK_THROW(
        reader.read_request("POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 150\r\n\r\n"),
        Request_too_large);
}

BOOST_AUTO_TEST_CASE(packet_reader_content_length_checked_with_body_in_same_chunk)
{
    Packet_reader reader;
    reader.set_max_size(100);

    // Header and the start of the body in one chunk that is under the limit.
    BOOST_CHECK_THROW(
        reader.read_request("POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 150\r\n\r\nxx"),
        Request_too_large);
}

BOOST_AUTO_TEST_CASE(packet_reader_clear_and_reuse)
{
    Packet_reader reader;

    // Read a complete packet
    std::string raw1 = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt1 = reader.read_request(raw1);
    BOOST_REQUIRE(pkt1 != nullptr);

    // Reader should auto-clear for next read
    std::string raw2 = "POST /other HTTP/1.1\r\nhost: example.com\r\ncontent-length: 5\r\n\r\nhello";
    auto pkt2 = reader.read_request(raw2);
    BOOST_REQUIRE(pkt2 != nullptr);
    BOOST_CHECK_EQUAL(pkt2->content(), "hello");
}

BOOST_AUTO_TEST_CASE(packet_reader_partial_content_completion)
{
    Packet_reader reader;

    // Send header with content-length
    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\ncontent-length: 10\r\n\r\npartial", false);
    BOOST_CHECK(pkt == nullptr);  // Only 7 chars, need 10

    // Complete the content
    pkt = reader.read_response("end", false);  // Now have "partialend" = 10 chars
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "partialend");  // Exactly 10 chars
}

BOOST_AUTO_TEST_CASE(packet_reader_excess_content_truncated)
{
    Packet_reader reader;

    // Content exceeds declared content-length
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntestextra";
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");  // Truncated to 4
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(response_header_parsing_edge_cases)

BOOST_AUTO_TEST_CASE(response_parse_short_status_line_throws)
{
    std::string raw_header = "HTTP/1.1\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

// The client throws Error_response(phrase, code) for a reply other than
// 200, so a phrase cut to its first word gave "Not" for "404 Not Found".
BOOST_AUTO_TEST_CASE(response_parse_keeps_whole_phrase)
{
    Response_header not_found(HTTP_CHECK_WEAK, "HTTP/1.1 404 Not Found\r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(not_found.code(), 404);
    BOOST_CHECK_EQUAL(not_found.phrase(), "Not Found");

    Response_header unavailable(HTTP_CHECK_WEAK, "HTTP/1.0 503 Service Unavailable");
    BOOST_CHECK_EQUAL(unavailable.code(), 503);
    BOOST_CHECK_EQUAL(unavailable.phrase(), "Service Unavailable");
}

// Spaces inside the phrase are kept; spaces at its ends are not.
BOOST_AUTO_TEST_CASE(response_parse_phrase_inner_spaces_kept)
{
    Response_header hdr(HTTP_CHECK_WEAK, "HTTP/1.1 500  Internal  Error \r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(hdr.phrase(), "Internal  Error");
}

// RFC 7230, 3.1.2: the status code is exactly 3 digits. Before, a code that
// did not convert became 0 with no error.
BOOST_AUTO_TEST_CASE(response_parse_code_not_three_digits_throws)
{
    const char* const bad_lines[] = {
        "HTTP/1.1 20 OK", "HTTP/1.1 2000 OK", "HTTP/1.1 +20 OK", "HTTP/1.1 -20 OK",
        "HTTP/1.1 2a0 OK", "HTTP/1.1 abc", "HTTP/1.1 0x1 OK", "HTTP/1.1 0200 OK",
        "HTTP/1.1 \xB2\xB2\xB2 OK",  // digits in some 8-bit code pages
        // The code starts right after the one space and ends with a space
        // or the end of the line (RFC 7230, 3.1.2).
        "HTTP/1.1  200 OK", "HTTP/1.1 \t200 OK", "HTTP/1.1 \v200 OK",
        "HTTP/1.1 200\tOK", "HTTP/1.1 200\vOK",
    };
    for (const char* line : bad_lines)
        BOOST_CHECK_EXCEPTION(
            Response_header(HTTP_CHECK_WEAK, std::string(line) + "\r\ncontent-length: 0"),
            Malformed_packet,
            [](const Malformed_packet& e) {
                return std::string(e.what()).find("status code") != std::string::npos;
            });
}

// The status line starts with "HTTP/1." and one digit (RFC 7230, 2.6).
// Before, any first word was taken, so "XYZ 200 OK" was a 200.
BOOST_AUTO_TEST_CASE(response_parse_bad_version_throws)
{
    const char* const bad_lines[] = {
        "XYZ 200 OK", "200 OK", "HTTP 200 OK", "HTTP/2 200 OK", "HTTP/2.0 200 OK",
        "HTTP/1.11 200 OK", "HTTP/1. 200 OK", "http/1.1 200 OK", "HTTP/1.x 200 OK",
        " HTTP/1.1 200 OK", "HTTP/1.1\v200 OK", "HTTP/1.1\t200 OK",
    };
    for (const char* line : bad_lines) {
        BOOST_TEST_CONTEXT("status line: " << line) {
            BOOST_CHECK_EXCEPTION(
                Response_header(HTTP_CHECK_WEAK, std::string(line) + "\r\ncontent-length: 0"),
                Malformed_packet, [](const Malformed_packet& e) {
                    return std::string(e.what()).find("Bad response version") != std::string::npos;
                });
        }
    }
}

BOOST_AUTO_TEST_CASE(response_parse_http1_versions_accepted)
{
    for (const char* version : {"HTTP/1.0", "HTTP/1.1", "HTTP/1.9"}) {
        BOOST_TEST_CONTEXT("version: " << version) {
            Response_header hdr(HTTP_CHECK_WEAK,
                                std::string(version) + " 200 OK\r\ncontent-length: 0");
            BOOST_CHECK_EQUAL(hdr.code(), 200);
        }
    }
}

// A phrase to send may come from another server (a method that lets an
// upstream Error_response go). A control byte other than a tab becomes a
// space, so ESC or NUL do not reach the status line: NUL would cut it.
BOOST_AUTO_TEST_CASE(response_phrase_control_bytes_replaced)
{
    Response_header hdr(502, std::string("a\x1b" "b\0c\x7f" "d\te\x01", 10));
    BOOST_CHECK_EQUAL(hdr.phrase(), "a b c d\te ");
    const std::string head = "HTTP/1.1 502 a b c d\te \r\n";
    BOOST_CHECK_EQUAL(hdr.dump().substr(0, head.size()), head);

    // A long phrase takes the other branch of dump_head(), where a NUL was
    // sent as it was. CR and LF become spaces too.
    const std::string a150(150, 'A');
    Response_header long_phrase(502, a150 + '\0' + "B\r\nX: y");
    const std::string long_head = "HTTP/1.1 502 " + a150 + " B  X: y\r\n";
    BOOST_CHECK_EQUAL(long_phrase.dump().substr(0, long_head.size()), long_head);

    Response_header empty(500, "");
    BOOST_CHECK_EQUAL(empty.dump().substr(0, 15), "HTTP/1.1 500 \r\n");
}

// what() of an Error_response is built from the same cleaned phrase, so
// a log of e.what() gets no ESC or NUL either.
BOOST_AUTO_TEST_CASE(error_response_what_uses_cleaned_phrase)
{
    Error_response e(std::string("a\x1b" "b\0c", 5), 502);
    BOOST_CHECK_EQUAL(std::string(e.what()), "HTTP: a b c");
    BOOST_CHECK_EQUAL(e.response_header()->phrase(), "a b c");
}

// Any 3 digits are a code; the client treats all but 200 as an error.
BOOST_AUTO_TEST_CASE(response_parse_any_three_digits_accepted)
{
    Response_header hdr(HTTP_CHECK_WEAK, "HTTP/1.1 099 X\r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(hdr.code(), 99);
}

BOOST_AUTO_TEST_CASE(response_parse_phrase_edges)
{
    Response_header no_phrase(HTTP_CHECK_WEAK, "HTTP/1.1 200 \r\ncontent-length: 0");
    BOOST_CHECK(no_phrase.phrase().empty());

    Response_header tab(HTTP_CHECK_WEAK, "HTTP/1.1 404 Not\tFound\r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(tab.phrase(), "Not\tFound");
}

// Whitespace around the value is trimmed. Whitespace around the name is
// rejected (see header_line_syntax_tests).
BOOST_AUTO_TEST_CASE(response_parse_whitespace_trimmed)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length:  100  ";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.content_length(), 100u);
}

BOOST_AUTO_TEST_CASE(request_bad_method_put_throws)
{
    std::string raw_header = "PUT /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Method_not_allowed);
}

BOOST_AUTO_TEST_CASE(request_bad_method_delete_throws)
{
    std::string raw_header = "DELETE /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Method_not_allowed);
}

BOOST_AUTO_TEST_CASE(request_whitespace_only_method_line_throws)
{
    // Whitespace-only method line results in empty container, treated as bad request
    std::string raw_header = "   \r\nhost: localhost\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Bad_request);
}

BOOST_AUTO_TEST_CASE(header_option_name_case_insensitive)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nContent-Length: 100\r\nCONNECTION: keep-alive";
    Response_header hdr(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(hdr.content_length(), 100u);
    BOOST_CHECK(hdr.conn_keep_alive());
}

BOOST_AUTO_TEST_SUITE_END()

// Edge case tests for HTTP header functionality
// (covers snprintf buffer limits, xheaders clearing, and header type tags)
BOOST_AUTO_TEST_SUITE(http_header_edge_cases)

// Test snprintf fallback path for long phrases (>128 chars)
BOOST_AUTO_TEST_CASE(response_header_dump_long_phrase)
{
    // Create a phrase longer than 128 chars to trigger snprintf fallback
    // Buffer is 128 bytes, "HTTP/1.1 XXX " is 13 bytes + "\r\n" is 2 bytes
    // So phrase > ~113 chars triggers fallback
    std::string long_phrase(150, 'X');
    Response_header hdr(599, long_phrase);
    std::string dump = hdr.dump();

    // Should still produce valid HTTP response line with original status code
    BOOST_CHECK(dump.find("HTTP/1.1 599 ") != std::string::npos);
    BOOST_CHECK(dump.find(long_phrase) != std::string::npos);
    BOOST_CHECK(dump.find("\r\n") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(response_header_dump_exact_boundary)
{
    // Buffer: 128 bytes total
    // "HTTP/1.1 XXX " = 13 bytes, "\r\n" = 2 bytes
    // Remaining for phrase: 128 - 15 = 113 bytes exactly

    // 113 chars should fit in buffer (snprintf path)
    std::string fits_phrase(113, 'Y');
    Response_header hdr_fits(200, fits_phrase);
    std::string dump_fits = hdr_fits.dump();
    BOOST_CHECK(dump_fits.find("HTTP/1.1 200 ") != std::string::npos);
    BOOST_CHECK(dump_fits.find(fits_phrase) != std::string::npos);

    // 114 chars triggers fallback (string concatenation path)
    std::string overflow_phrase(114, 'Z');
    Response_header hdr_overflow(200, overflow_phrase);
    std::string dump_overflow = hdr_overflow.dump();
    BOOST_CHECK(dump_overflow.find("HTTP/1.1 200 ") != std::string::npos);
    BOOST_CHECK(dump_overflow.find(overflow_phrase) != std::string::npos);
}

// Test get_xheaders clears existing entries before populating
BOOST_AUTO_TEST_CASE(get_xheaders_clears_existing_entries)
{
    Response_header hdr(200, "OK");
    hdr.set_option("x-new-header", "new-value");

    XHeaders xheaders;
    xheaders["x-stale-header"] = "old-value";  // Pre-existing entry

    hdr.get_xheaders(xheaders);

    // Stale entry should be cleared (not present)
    BOOST_CHECK(xheaders.find("x-stale-header") == xheaders.end());
    // New entry should be present
    BOOST_CHECK(xheaders.find("x-new-header") != xheaders.end());
    BOOST_CHECK_EQUAL(xheaders.find("x-new-header")->second, "new-value");
}

BOOST_AUTO_TEST_CASE(get_xheaders_clears_stale_not_in_header)
{
    Response_header hdr(200, "OK");
    // Header has no x-headers set

    XHeaders xheaders;
    xheaders["x-stale"] = "should-be-removed";

    hdr.get_xheaders(xheaders);

    // Stale x-header should be cleared even if header has no x-headers
    // Note: Response_header may have default options that pass XHeaders::validate(),
    // so we only verify that our specific stale entry was removed
    BOOST_CHECK(xheaders.find("x-stale") == xheaders.end());
}

// Test HeaderType enum values and virtual method overrides
BOOST_AUTO_TEST_CASE(header_type_request_override)
{
    Request_header hdr("/RPC2", "localhost", 8080);
    BOOST_CHECK(hdr.header_type() == HeaderType::REQUEST);
}

BOOST_AUTO_TEST_CASE(header_type_response_override)
{
    Response_header hdr(200, "OK");
    BOOST_CHECK(hdr.header_type() == HeaderType::RESPONSE);
}

BOOST_AUTO_TEST_CASE(header_type_enum_distinct_values)
{
    // Verify all enum values are distinct
    // Note: HeaderType::BASE is the default in the abstract Header class
    // and cannot be tested directly (Header has pure virtual dump_head()).
    // We verify its existence and distinctness through enum comparisons.
    BOOST_CHECK(HeaderType::BASE != HeaderType::REQUEST);
    BOOST_CHECK(HeaderType::BASE != HeaderType::RESPONSE);
    BOOST_CHECK(HeaderType::BASE != HeaderType::ERROR_RESPONSE);
    BOOST_CHECK(HeaderType::REQUEST != HeaderType::RESPONSE);
    BOOST_CHECK(HeaderType::REQUEST != HeaderType::ERROR_RESPONSE);
    BOOST_CHECK(HeaderType::RESPONSE != HeaderType::ERROR_RESPONSE);
}

BOOST_AUTO_TEST_CASE(error_response_header_type)
{
    Error_response err("Not Found", 404);
    const Response_header* resp_hdr = err.response_header();
    BOOST_REQUIRE(resp_hdr != nullptr);
    BOOST_CHECK(resp_hdr->header_type() == HeaderType::RESPONSE);
    BOOST_CHECK_EQUAL(resp_hdr->code(), 404);
}

// E3 Optimization Tests: Host:Port Formatting
// Tests the string concatenation optimization for host:port formatting
BOOST_AUTO_TEST_CASE(request_header_host_port_localhost)
{
    // Simple hostname with standard port
    Request_header hdr("/api", "localhost", 8080);
    BOOST_CHECK_EQUAL(hdr.host(), "localhost:8080");
}

BOOST_AUTO_TEST_CASE(request_header_host_port_fqdn)
{
    // Fully qualified domain name
    Request_header hdr("/RPC2", "api.example.com", 9000);
    BOOST_CHECK_EQUAL(hdr.host(), "api.example.com:9000");
}

BOOST_AUTO_TEST_CASE(request_header_host_port_ipv4)
{
    // IPv4 address
    Request_header hdr("/api", "192.168.1.1", 443);
    BOOST_CHECK_EQUAL(hdr.host(), "192.168.1.1:443");
}

BOOST_AUTO_TEST_CASE(request_header_host_port_long_hostname)
{
    // Very long hostname to test string capacity handling
    std::string long_host = "very.long.fully.qualified.domain.name.example.com";
    Request_header hdr("/api", long_host, 80);
    BOOST_CHECK_EQUAL(hdr.host(), long_host + ":80");
}

BOOST_AUTO_TEST_CASE(request_header_host_port_high_port)
{
    // Maximum port number (5 digits)
    Request_header hdr("/api", "example.com", 65535);
    BOOST_CHECK_EQUAL(hdr.host(), "example.com:65535");
}

BOOST_AUTO_TEST_CASE(request_header_host_port_low_port)
{
    // Minimum port number (1 digit)
    Request_header hdr("/api", "example.com", 1);
    BOOST_CHECK_EQUAL(hdr.host(), "example.com:1");
}

BOOST_AUTO_TEST_SUITE_END()

// Client-side response size limit tests
BOOST_AUTO_TEST_SUITE(response_size_limit_tests)

BOOST_AUTO_TEST_CASE(response_too_large_error)
{
    Response_too_large err;
    BOOST_CHECK_EQUAL(err.response_header()->code(), 413);
}

BOOST_AUTO_TEST_CASE(response_too_large_distinct_from_request_too_large)
{
    // Verify both exceptions are distinct types with meaningful messages
    Response_too_large resp_err;
    Request_too_large req_err;

    std::string resp_what = resp_err.what();
    std::string req_what = req_err.what();
    BOOST_CHECK(resp_what.find("Response") != std::string::npos);
    BOOST_CHECK(req_what.find("Request") != std::string::npos);
    BOOST_CHECK(resp_what != req_what);
}

BOOST_AUTO_TEST_CASE(response_size_limit_enforcement)
{
    // Set a small response size limit and feed an oversized HTTP response
    Packet_reader reader;
    reader.set_max_response_size(50);

    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 1000\r\n\r\n";
    raw += std::string(1000, 'x');

    BOOST_CHECK_THROW(reader.read_response(raw, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_cumulative)
{
    // Test incremental reads exceeding the limit
    Packet_reader reader;
    reader.set_max_response_size(40);

    // First chunk under limit
    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\n", false);
    BOOST_CHECK(pkt == nullptr);

    // Second chunk pushes over limit
    BOOST_CHECK_THROW(
        reader.read_response("content-length: 0\r\nsome-extra-long-header: value\r\n", false),
        Response_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_disabled)
{
    // With max_response_size=0, large responses should be accepted
    Packet_reader reader;
    reader.set_max_response_size(0);

    std::string content(1000, 'y');
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 1000\r\n\r\n" + content;
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content().length(), 1000u);
}

BOOST_AUTO_TEST_CASE(response_size_limit_does_not_affect_requests)
{
    // set_max_size (server-side) should still throw Request_too_large
    Packet_reader reader;
    reader.set_max_size(10);

    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 1000\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_request(raw), Request_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_content_length_check)
{
    // Declared content-length + header size triggers the limit as soon as
    // the header is parsed.
    Packet_reader reader;
    reader.set_max_response_size(100);

    BOOST_CHECK_THROW(
        reader.read_response("HTTP/1.1 200 OK\r\ncontent-length: 500\r\n\r\n", false),
        Response_too_large);
}

BOOST_AUTO_TEST_CASE(response_header_only_read_ignores_content_length)
{
    // A header-only read (the HTTPS client reads a proxy's CONNECT reply
    // this way) does not read the body, so the declared length is not
    // checked against the limit.
    Packet_reader reader;
    reader.set_max_response_size(100);

    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\ncontent-length: 500\r\n\r\n", true);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "");
}

BOOST_AUTO_TEST_CASE(response_flag_persists_across_clear)
{
    // The reading_response_ flag represents the reader's role (client vs server)
    // and persists across packets. After set_max_response_size(), the reader
    // continues throwing Response_too_large even after clear().
    Packet_reader reader;
    reader.set_max_response_size(200);

    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);

    // Reader role persists — still throws Response_too_large
    reader.set_max_size(10);
    std::string raw2 = "HTTP/1.1 200 OK\r\ncontent-length: 1000\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_response(raw2, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(request_reader_throws_request_too_large)
{
    // A reader that was never configured for responses throws Request_too_large
    Packet_reader reader;
    reader.set_max_size(10);
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 1000\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_request(raw), Request_too_large);
}

BOOST_AUTO_TEST_CASE(response_single_chunk_exceeds_cumulative_limit)
{
    // A single chunk whose raw byte count exceeds pkt_max_sz triggers the
    // cumulative total_sz check in check_sz() even on the first read.
    Packet_reader reader;
    reader.set_max_response_size(30);

    // This raw data is ~50 bytes, exceeding the 30-byte limit
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(response_oversized_header_throws_response_too_large)
{
    // Covers read_header() separator-found branch (http.cc:793-796)
    // Separator \r\n\r\n is present, but sep_pos > header_max_sz
    Packet_reader reader;
    reader.set_max_response_size(1000000);  // Large packet limit
    reader.set_max_header_size(50);         // Tiny header limit

    std::string raw = "HTTP/1.1 200 OK\r\n" + std::string(100, 'x') + ": val\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(request_oversized_header_with_separator_throws)
{
    // Covers read_header() separator-found branch for request direction
    // (http.cc:796 — reading_response_=false, sep_pos > header_max_sz)
    Packet_reader reader;
    reader.set_max_size(1000000);    // Large packet limit
    reader.set_max_header_size(50);  // Tiny header limit

    std::string raw = "POST /RPC2 HTTP/1.1\r\n"
        + std::string(100, 'x') + ": val\r\n\r\n";
    BOOST_CHECK_THROW(reader.read_request(raw), Request_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_exact_boundary_rejected)
{
    // The check uses >= so a response at exactly the limit is rejected
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    reader.set_max_response_size(raw.length());
    BOOST_CHECK_THROW(reader.read_response(raw, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_one_above_boundary_accepted)
{
    // One byte above the total size should be accepted
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    reader.set_max_response_size(raw.length() + 1);
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_CASE(response_size_reapplied_on_incremental_reads)
{
    // Simulates the client_conn.cc pattern: set_max_response_size per read
    Packet_reader reader;
    reader.set_max_response_size(200);

    auto pkt = reader.read_response("HTTP/1.1 200 OK\r\n", false);
    BOOST_CHECK(pkt == nullptr);

    // Re-apply same limit (as client_conn.cc does on each read chunk)
    reader.set_max_response_size(200);
    pkt = reader.read_response("content-length: 4\r\n\r\ntest", false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_CASE(response_oversized_header_no_separator_throws)
{
    // Covers read_header() no-separator branch (http.cc:788-791)
    // Data exceeds header_max_sz but contains no \r\n\r\n separator
    Packet_reader reader;
    reader.set_max_response_size(1000000);
    reader.set_max_header_size(50);

    std::string raw = "HTTP/1.1 200 OK\r\n" + std::string(100, 'x') + ": val\r\n";
    // No \r\n\r\n — header_cache grows beyond header_max_sz without a separator
    BOOST_CHECK_THROW(reader.read_response(raw, false), Response_too_large);
}

BOOST_AUTO_TEST_CASE(request_oversized_header_no_separator_throws)
{
    // Same no-separator branch for request direction (reading_response_=false)
    Packet_reader reader;
    reader.set_max_size(1000000);
    reader.set_max_header_size(50);

    std::string raw = "POST /RPC2 HTTP/1.1\r\n" + std::string(100, 'x') + ": val\r\n";
    BOOST_CHECK_THROW(reader.read_request(raw), Request_too_large);
}

BOOST_AUTO_TEST_CASE(response_size_limit_disabled_allows_unlimited)
{
    // When max_response_size is 0, no size check is performed
    Packet_reader reader;
    reader.set_max_response_size(0);

    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\n\r\ntest";
    auto pkt = reader.read_response(raw, false);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

BOOST_AUTO_TEST_SUITE_END()

//=============================================================================
// Client_options unit tests
//=============================================================================
BOOST_AUTO_TEST_SUITE(client_options_tests)

BOOST_AUTO_TEST_CASE(max_response_sz_default_zero)
{
    iqxmlrpc::Client_options opts(
        iqnet::Inet_addr("127.0.0.1", 8080), "/RPC", "");
    BOOST_CHECK_EQUAL(opts.max_response_sz(), 0u);
}

BOOST_AUTO_TEST_CASE(max_response_sz_setter_getter)
{
    iqxmlrpc::Client_options opts(
        iqnet::Inet_addr("127.0.0.1", 8080), "/RPC", "");

    opts.set_max_response_sz(4096);
    BOOST_CHECK_EQUAL(opts.max_response_sz(), 4096u);

    opts.set_max_response_sz(0);
    BOOST_CHECK_EQUAL(opts.max_response_sz(), 0u);

    opts.set_max_response_sz(SIZE_MAX);
    BOOST_CHECK_EQUAL(opts.max_response_sz(), SIZE_MAX);
}

BOOST_AUTO_TEST_CASE(max_parse_depth_checked)
{
    iqxmlrpc::Client_options opts(
        iqnet::Inet_addr("127.0.0.1", 8080), "/RPC", "");
    BOOST_CHECK_EQUAL(opts.max_parse_depth(), iqxmlrpc::DEFAULT_MAX_PARSE_DEPTH);

    opts.set_max_parse_depth(64);
    BOOST_CHECK_EQUAL(opts.max_parse_depth(), 64);

    // A bad value throws and keeps the old one.
    BOOST_CHECK_THROW(opts.set_max_parse_depth(0), std::invalid_argument);
    BOOST_CHECK_THROW(
        opts.set_max_parse_depth(iqxmlrpc::MIN_PARSE_DEPTH_LIMIT - 1),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        opts.set_max_parse_depth(iqxmlrpc::MAX_PARSE_DEPTH_LIMIT + 1),
        std::invalid_argument);
    BOOST_CHECK_EQUAL(opts.max_parse_depth(), 64);
}

BOOST_AUTO_TEST_SUITE_END()

// SECURITY (CWE-444): Transfer-Encoding rejection tests
// Prevents HTTP request smuggling by rejecting TE header unconditionally
BOOST_AUTO_TEST_SUITE(transfer_encoding_rejection_tests)

BOOST_AUTO_TEST_CASE(request_with_transfer_encoding_chunked_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(request_with_transfer_encoding_identity_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\ntransfer-encoding: identity";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_with_transfer_encoding_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 0\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(transfer_encoding_case_insensitive_throws)
{
    // Parser normalizes header names to lowercase before validation, so "Transfer-Encoding"
    // matches the "transfer-encoding" validator. This test confirms the normalization works.
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\nTransfer-Encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(transfer_encoding_with_both_cl_and_te_throws)
{
    // CL.TE smuggling scenario: both headers present. Transfer-Encoding alone triggers
    // rejection; the combination is tested to document the attack vector explicitly.
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_te_in_request)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\ntransfer-encoding: chunked\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

BOOST_AUTO_TEST_CASE(request_with_te_only_no_content_length_throws)
{
    // TE-only request (no Content-Length): rejected even without a CL.TE conflict
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(transfer_encoding_with_whitespace_in_value_throws)
{
    // OWS (optional whitespace) around header value must not bypass rejection
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\ntransfer-encoding:  chunked  ";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(transfer_encoding_rejected_at_strict_level)
{
    // Verify TE rejection fires at HTTP_CHECK_STRICT too (not just WEAK)
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-type: text/xml\r\ncontent-length: 0\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_STRICT, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_te_in_response)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ntransfer-encoding: chunked\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Http_header_error);
}

BOOST_AUTO_TEST_CASE(transfer_encoding_before_content_length_throws)
{
    // TE.CL order: Transfer-Encoding before Content-Length
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ntransfer-encoding: chunked\r\ncontent-length: 5";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(duplicate_transfer_encoding_headers_throws)
{
    // Duplicate TE headers must still be rejected
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\ntransfer-encoding: identity\r\ntransfer-encoding: chunked";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_SUITE_END()

// SECURITY (CWE-444): two different Content-Length values make the message
// length ambiguous (RFC 7230, 3.3.2 and 3.3.3). A proxy in front of the
// server may use the first one while the server used the last, and the
// rest of the body is then read as a second, smuggled request.
BOOST_AUTO_TEST_SUITE(duplicate_content_length_tests)

BOOST_AUTO_TEST_CASE(request_with_different_content_lengths_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r\ncontent-length: 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(different_content_lengths_any_case_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\nContent-Length: 50\r\ncontent-LENGTH: 5";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// The first value is kept, so a third header that differs is also found.
BOOST_AUTO_TEST_CASE(third_content_length_that_differs_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n"
                             "content-length: 5\r\ncontent-length: 5\r\ncontent-length: 6";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_with_different_content_lengths_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 5\r\ncontent-length: 50";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// The values are compared as text, so "05" and "5" count as different.
BOOST_AUTO_TEST_CASE(content_lengths_that_differ_only_in_format_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r\ncontent-length: 05";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// RFC 7230, 3.3.2 allows a recipient to accept repeated identical values.
BOOST_AUTO_TEST_CASE(identical_content_lengths_are_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r\ncontent-length:  5 ";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(header.content_length(), 5u);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_different_content_lengths_in_request)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\ncontent-length: 2\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_different_content_lengths_in_response)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\r\ncontent-length: 4\r\ncontent-length: 2\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Http_header_error);
}

BOOST_AUTO_TEST_SUITE_END()

// SECURITY (CWE-444): header lines that proxies read in different ways.
// A proxy that drops or joins such a line while the server reads it as a
// header can pass a hidden request (RFC 7230, 3.2.4, 3.5 and 5.4).
BOOST_AUTO_TEST_SUITE(header_line_syntax_tests)

// RFC 7230, 3.2.4: no whitespace is allowed between the name and the colon.
BOOST_AUTO_TEST_CASE(space_before_colon_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length : 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(tab_before_colon_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length\t: 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_space_before_colon_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length : 50";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// A line that starts with whitespace continues the previous one (obsolete
// line folding, RFC 7230, 3.2.4). A proxy may join it to the line before,
// so it must not be read as a header of its own.
BOOST_AUTO_TEST_CASE(line_starting_with_space_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n content-length: 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(line_starting_with_tab_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n\tcontent-length: 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// RFC 7230, 3: whitespace between the start line and the first header.
BOOST_AUTO_TEST_CASE(space_after_request_line_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\n host: localhost\r\ncontent-length: 5";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_space_after_status_line_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\n content-length: 50";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// RFC 7230, 3.2.4: a user agent replaces obs-fold in a response with SP,
// so a folded line in a response continues the value of the line before.
BOOST_AUTO_TEST_CASE(response_folded_lines_are_joined_with_space)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nx-a: 1\r\n  more\r\n\tand more \r\n"
                             "x-b:\r\n b\r\nx-c: c\r\n \t\r\ncontent-length: 2";
    Response_header header(HTTP_CHECK_WEAK, raw_header);
    iqxmlrpc::XHeaders xheaders;
    header.get_xheaders(xheaders);
    BOOST_CHECK_EQUAL(xheaders.find("x-a")->second, "1 more and more");
    BOOST_CHECK_EQUAL(xheaders.find("x-b")->second, "b");
    BOOST_CHECK_EQUAL(xheaders.find("x-c")->second, "c");
    BOOST_CHECK_EQUAL(header.content_length(), 2u);
}

// The joined value is checked like any other value.
BOOST_AUTO_TEST_CASE(response_folded_content_length_is_checked)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length: 1\r\n 0";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Malformed_packet);
}

// A folded line keeps its line end: it must match the other lines.
BOOST_AUTO_TEST_CASE(response_folded_line_with_other_line_end_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nx-a: 1\r\n more\ncontent-length: 2";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// Whitespace around the value is still allowed (RFC 7230, 3.2).
BOOST_AUTO_TEST_CASE(whitespace_around_value_is_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost:\tlocalhost \r\ncontent-length:  5\t";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(header.host(), "localhost");
    BOOST_CHECK_EQUAL(header.content_length(), 5u);
}

// RFC 7230, 3.5: a CR that is not followed by LF does not end a line.
BOOST_AUTO_TEST_CASE(bare_cr_between_headers_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\nx-a: 1\rcontent-length: 50";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(bare_cr_after_request_line_throws)
{
    // If the CR stayed in the request line, the Host line would be part of
    // it, and the request would throw for the missing Host instead. So the
    // test checks the reason.
    std::string raw_header = "POST /RPC2 HTTP/1.1\rhost: localhost\r\ncontent-length: 5";
    BOOST_CHECK_EXCEPTION(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error,
        [](const Http_header_error& e) {
            return std::string(e.what()).find("CR without LF") != std::string::npos;
        });
}

BOOST_AUTO_TEST_CASE(cr_as_last_byte_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_bare_cr_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nx-a: 1\rcontent-length: 50";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// A bare LF still ends a line (RFC 7230, 3.5 allows it).
BOOST_AUTO_TEST_CASE(bare_lf_line_ends_are_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\nhost: localhost\ncontent-length: 5\nx-a: 1";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(header.host(), "localhost");
    BOOST_CHECK_EQUAL(header.content_length(), 5u);
}

// All lines must end the way the first line ends. A proxy that ends lines
// only at CRLF reads "x-a: 1\ncontent-length: 5" as one header.
BOOST_AUTO_TEST_CASE(lf_line_end_after_crlf_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: a\r\nx-a: 1\ncontent-length: 5";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(crlf_line_end_after_lf_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\nhost: localhost\r\ncontent-length: 5";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(response_with_mixed_line_ends_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nx-a: 1\ncontent-length: 5";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// An empty line ends the header (RFC 7230, 3). A header given to the
// constructor directly may end with one, but nothing may follow it: every
// other reader takes that text as body.
BOOST_AUTO_TEST_CASE(empty_line_at_end_is_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 5\r\n\r\n";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    BOOST_CHECK_EQUAL(header.content_length(), 5u);
}

BOOST_AUTO_TEST_CASE(text_after_empty_line_throws)
{
    const std::string raws[] = {
        "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n\r\ncontent-length: 5",
        "POST /RPC2 HTTP/1.1\nhost: localhost\n\ncontent-length: 5",
        "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n\r\n\r\n",
    };
    for (const std::string& raw_header : raws)
        BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// RFC 7230, 5.4: a request with more than one Host gets 400, also when
// the values are the same.
BOOST_AUTO_TEST_CASE(two_host_headers_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: a.example\r\nhost: b.example";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(two_identical_host_headers_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nHost: a.example\r\nHOST: a.example";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

// The check is in the parser that both sides use, so a response with two
// Host headers is rejected as well (RFC 7230, 3.2.2: Host is not a list).
BOOST_AUTO_TEST_CASE(response_with_two_host_headers_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\nhost: a.example\r\nhost: a.example";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_space_before_colon)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length : 4\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

// The CR right before the end of the header is bare too: "\r\r\n\r\n".
BOOST_AUTO_TEST_CASE(packet_reader_rejects_bare_cr_before_header_end)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_two_host_headers)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: a\r\nhost: b\r\ncontent-length: 4\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

// RFC 7230, 3.2.6: a header name is a token. A proxy that strips other
// bytes, such as a vertical tab, could read "Content-Length\v" as
// Content-Length while this side sees an unknown header.
BOOST_AUTO_TEST_CASE(name_with_bytes_outside_token_throws)
{
    const std::string bad_names[] = {
        std::string("content-length\v"),
        std::string("content-length\f"),
        std::string("content-length\0", 15),
        std::string("content length"),
        std::string("content-length\x80"),
        std::string("x(a)"),
        std::string("x\x7f"),
        std::string("x@a"), std::string("x/a"), std::string("x,a"),
        std::string("x;a"), std::string("x=a"), std::string("x\"a"),
        std::string("x{a}"), std::string("x[a]"), std::string("x?a"),
        std::string("x\\a"), std::string("x<a>"),
        std::string(""),
    };
    for (const std::string& name : bad_names) {
        std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n" + name + ": 50";
        BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
    }
}

BOOST_AUTO_TEST_CASE(response_name_with_vertical_tab_throws)
{
    std::string raw_header = "HTTP/1.1 200 OK\r\ncontent-length\v: 50";
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(name_with_all_token_characters_is_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\n"
                             "X-az_AZ.09!#$%&'*+^`|~: 1";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    iqxmlrpc::XHeaders xheaders;
    header.get_xheaders(xheaders);
    BOOST_CHECK(xheaders.find("x-az_az.09!#$%&'*+^`|~") != xheaders.end());
}

// The header ends at the first empty line. A later "\r\n\r\n" must not
// make the server read body bytes as headers.
BOOST_AUTO_TEST_CASE(packet_reader_header_ends_at_first_lf_lf)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\nhost: a\ncontent-length: 8\n\nx-b: 1\r\n\r\n";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "x-b: 1\r\n");
    iqxmlrpc::XHeaders xheaders;
    pkt->header()->get_xheaders(xheaders);
    BOOST_CHECK(xheaders.find("x-b") == xheaders.end());
}

// With mixed line ends, a proxy that ends lines only at CRLF and one that
// also ends them at LF find the end of the header in different places.
// All lines, the empty one too, must end the way the first line ends.
BOOST_AUTO_TEST_CASE(packet_reader_rejects_mixed_header_ends)
{
    const std::string raws[] = {
        "POST /RPC2 HTTP/1.1\r\nhost: a\r\ncontent-length: 8\n\nx-b: 1\r\n\r\n",
        "POST /RPC2 HTTP/1.1\r\nhost: a\r\ncontent-length: 8\n\r\nx-b: 1\r\n\r\n",
        "POST /RPC2 HTTP/1.1\r\nhost: a\r\ncontent-length: 8\r\n\nx-b: 1\r\n\r\n",
        "POST /RPC2 HTTP/1.1\nhost: a\ncontent-length: 8\n\r\nx-b: 1\r\n\r\n",
        "POST /RPC2 HTTP/1.1\nhost: a\ncontent-length: 8\r\n\r\nx-b: 1\r\n\r\n",
    };
    for (const std::string& raw : raws) {
        Packet_reader reader;
        BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
    }
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_mixed_header_ends_in_response)
{
    Packet_reader reader;
    std::string raw = "HTTP/1.1 200 OK\ncontent-length: 4\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_response(raw, false), Http_header_error);
}

// Mixed line ends are rejected at once, before the end of the header comes.
BOOST_AUTO_TEST_CASE(packet_reader_rejects_mixed_line_ends_early)
{
    Packet_reader reader;
    BOOST_CHECK_THROW(reader.read_request("POST /RPC2 HTTP/1.1\r\nhost: a\nx"), Http_header_error);
}

// The header size limit applies to the header up to its first empty line.
BOOST_AUTO_TEST_CASE(packet_reader_header_limit_uses_first_empty_line)
{
    Packet_reader reader;
    reader.set_max_header_size(60);
    std::string raw = "POST /RPC2 HTTP/1.1\nhost: a\ncontent-length: 100\n\n" +
                      std::string(96, 'x') + "\r\n\r\n";
    auto pkt = reader.read_request(raw);
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content().size(), 100u);
}

// The end of the header may arrive in a later read.
BOOST_AUTO_TEST_CASE(packet_reader_separator_split_across_reads)
{
    Packet_reader reader;
    BOOST_CHECK(reader.read_request("POST /RPC2 HTTP/1.1\r\nhost: a\r\ncontent-length: 4\r\n") == nullptr);
    BOOST_CHECK(reader.read_request("\r") == nullptr);
    auto pkt = reader.read_request("\ntest");
    BOOST_REQUIRE(pkt != nullptr);
    BOOST_CHECK_EQUAL(pkt->content(), "test");
}

// A name that the parser would reject must not be sent either: the
// client fails before it sends, not with a 400 from the server.
BOOST_AUTO_TEST_CASE(set_option_rejects_name_outside_token)
{
    const std::string bad_names[] = {
        "x-foo ", " x-foo", "x foo", "x:foo", "x\tfoo", "x\vfoo", "",
    };
    for (const std::string& name : bad_names) {
        Request_header header("/RPC2", "localhost", 8080);
        BOOST_CHECK_THROW(header.set_option(name, "1"), Http_header_error);

        iqxmlrpc::XHeaders xheaders;
        xheaders[name] = "1";
        BOOST_CHECK_THROW(header.set_xheaders(xheaders), Http_header_error);
    }
}

BOOST_AUTO_TEST_CASE(set_option_accepts_token_name)
{
    Request_header header("/RPC2", "localhost", 8080);
    BOOST_CHECK_NO_THROW(header.set_option("X-az_AZ.09!#$%&'*+^`|~", "1"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(request_header_field_checks)

// Authorization holds one value. With two of them, a proxy that checks the
// first one would let through a request that this side runs as the user of
// the second one.
BOOST_AUTO_TEST_CASE(two_authorization_headers_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: a\r\n"
                             "authorization: Basic dXNlcjE6cA==\r\n"
                             "Authorization: Basic dXNlcjI6cA==";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(two_identical_authorization_headers_throw)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: a\r\n"
                             "authorization: Basic dXNlcjE6cA==\r\n"
                             "authorization: Basic dXNlcjE6cA==";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_two_authorization_headers)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\nhost: a\r\n"
                      "authorization: Basic dXNlcjE6cA==\r\n"
                      "authorization: Basic dXNlcjI6cA==\r\n"
                      "content-length: 4\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

// RFC 9110, 5.5: a NUL or another control byte in a value must be rejected.
// A C API that gets "a\0b" sees "a", while a proxy may see all of it.
BOOST_AUTO_TEST_CASE(value_with_control_byte_throws)
{
    const char bad_bytes[] = {'\0', '\x01', '\v', '\f', '\x1b', '\x1f', '\x7f'};
    for (char c : bad_bytes) {
        std::string req = "POST /RPC2 HTTP/1.1\r\nhost: a\r\nx-a: a";
        req += c;
        req += "b";
        BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, req), Http_header_error);

        std::string resp = "HTTP/1.1 200 OK\r\nx-a: a";
        resp += c;
        resp += "b";
        BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, resp), Http_header_error);

        Request_header header("/RPC2", "localhost", 8080);
        BOOST_CHECK_THROW(header.set_option("x-a", std::string("a") + c + "b"),
                          Http_header_error);
    }
}

// The Server and CSP values are sent in every response, so a bad byte must
// fail when it is set, not later on each reply.
BOOST_AUTO_TEST_CASE(static_header_setters_reject_control_byte)
{
    BOOST_CHECK_THROW(Header::set_server_header("MyServer\x01/1.0"), Http_header_error);
    BOOST_CHECK_THROW(Header::set_content_security_policy(std::string("default-src\0", 12)),
                      Http_header_error);
}

// HTAB and bytes from 0x80 up (obs-text) are allowed in a value.
BOOST_AUTO_TEST_CASE(value_with_tab_and_high_bytes_accepted)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\nhost: a\r\nx-a: a\tb\x80\xff";
    Request_header header(HTTP_CHECK_WEAK, raw_header);
    iqxmlrpc::XHeaders xheaders;
    header.get_xheaders(xheaders);
    BOOST_CHECK_EQUAL(xheaders["x-a"], "a\tb\x80\xff");
}

// RFC 7230, 5.4: an HTTP/1.1 request without Host gets 400.
BOOST_AUTO_TEST_CASE(http11_request_without_host_throws)
{
    std::string raw_header = "POST /RPC2 HTTP/1.1\r\ncontent-length: 0";
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, raw_header), Http_header_error);
}

BOOST_AUTO_TEST_CASE(packet_reader_rejects_http11_request_without_host)
{
    Packet_reader reader;
    std::string raw = "POST /RPC2 HTTP/1.1\r\ncontent-length: 4\r\n\r\ntest";
    BOOST_CHECK_THROW(reader.read_request(raw), Http_header_error);
}

// Only an exact "HTTP/1.0" may leave out Host. A proxy may read a near
// spelling, a later minor version (RFC 7230, 2.6) or a line with an extra
// word as HTTP/1.1. An absolute URI does not replace Host (RFC 7230, 5.4).
BOOST_AUTO_TEST_CASE(request_without_host_needs_exact_http10)
{
    const std::string lines[] = {
        "POST /RPC2 HTTP/1.2", "POST /RPC2 http/1.1", "POST /RPC2 HTTP/1.01",
        std::string("POST /RPC2 HTTP/1.1\0", 20), "POST /RPC2 x HTTP/1.1",
        "POST /RPC2 HTTP/1.0 x", "POST /RPC2", "POST http://a.example/RPC2 HTTP/1.1",
        // Only single spaces separate the parts of the exact line.
        "POST\t/RPC2 HTTP/1.0", "POST /RPC2\vHTTP/1.0", "POST /RPC2\fHTTP/1.0",
        "POST  /RPC2 HTTP/1.0", "POST /RPC2  HTTP/1.0", " POST /RPC2 HTTP/1.0",
        "POST /RPC2 HTTP/1.0 ", "POST /RPC2 HTTP/1.0\t",
    };
    for (const std::string& line : lines) {
        BOOST_TEST_CONTEXT("request line: " << line) {
            BOOST_CHECK_EXCEPTION(Request_header(HTTP_CHECK_WEAK, line + "\r\ncontent-length: 0"),
                Http_header_error, [](const Http_header_error& e) {
                    return std::string(e.what()).find("missing Host") != std::string::npos;
                });
        }
    }
}

// The method is checked first: a GET without Host gets 405, not 400.
BOOST_AUTO_TEST_CASE(get_without_host_is_method_not_allowed)
{
    BOOST_CHECK_THROW(Request_header(HTTP_CHECK_WEAK, "GET /RPC2 HTTP/1.1\r\ncontent-length: 0"),
                      Method_not_allowed);
}

// A folded line of a response is joined to the value before it, and the
// joined value is checked like any other.
BOOST_AUTO_TEST_CASE(control_byte_in_folded_response_line_throws)
{
    BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, "HTTP/1.1 200 OK\r\nx-a: a\r\n \x01" "b"),
                      Http_header_error);
}

// HTTP/1.0 has no Host rule, and libiqxmlrpc's own client sends HTTP/1.0.
BOOST_AUTO_TEST_CASE(http10_request_without_host_accepted)
{
    Request_header header(HTTP_CHECK_WEAK, "POST /RPC2 HTTP/1.0\r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(header.host(), "");
}

// An empty Host is allowed (RFC 7230, 5.4: the URI has no host part).
BOOST_AUTO_TEST_CASE(http11_request_with_empty_host_accepted)
{
    Request_header header(HTTP_CHECK_WEAK, "POST /RPC2 HTTP/1.1\r\nhost:\r\ncontent-length: 0");
    BOOST_CHECK_EQUAL(header.host(), "");
}

// A control byte in the request line gets 400, also a tab between the
// parts. uri() must not return a NUL or another control byte to the
// application.
BOOST_AUTO_TEST_CASE(control_byte_in_request_line_throws)
{
    const std::string lines[] = {
        std::string("POST /a\0b HTTP/1.1", 18), "POST /a\x01" "b HTTP/1.1",
        "POST /RPC2\x7f HTTP/1.1", "POST\t/RPC2 HTTP/1.1", "POST /RPC2\tHTTP/1.1",
        "POST /RPC2\vHTTP/1.1", "POST /RPC2\fHTTP/1.1", "POST /RPC2 HTTP/1.0\t",
    };
    for (const std::string& line : lines) {
        BOOST_TEST_CONTEXT("request line: " << line) {
            BOOST_CHECK_EXCEPTION(
                Request_header(HTTP_CHECK_WEAK, line + "\r\nhost: a\r\ncontent-length: 0"),
                Http_header_error, [](const Http_header_error& e) {
                    return std::string(e.what()).find("control character in request line") !=
                           std::string::npos;
                });
        }
    }
}

// An HTTP/1.0 line may leave out Host, but not hold a control byte: "\x01"
// does not split the line, so the line looks exact.
BOOST_AUTO_TEST_CASE(control_byte_in_http10_line_without_host_throws)
{
    BOOST_CHECK_EXCEPTION(
        Request_header(HTTP_CHECK_WEAK, "POST /a\x01" "b HTTP/1.0\r\ncontent-length: 0"),
        Http_header_error, [](const Http_header_error& e) {
            return std::string(e.what()).find("control character in request line") !=
                   std::string::npos;
        });
}

// The method is checked first: a control byte in it gets 405.
BOOST_AUTO_TEST_CASE(control_byte_in_method_is_method_not_allowed)
{
    BOOST_CHECK_THROW(
        Request_header(HTTP_CHECK_WEAK, "POST\x01 /RPC2 HTTP/1.1\r\nhost: a\r\ncontent-length: 0"),
        Method_not_allowed);
}

// The request line is "POST <uri> HTTP/1.x" with single spaces (RFC 7230,
// 3.1.1), also when Host is there. Before, it was split at any whitespace,
// so "POST /a b HTTP/1.1" gave the URI "/a", while a proxy may keep "/a b".
BOOST_AUTO_TEST_CASE(bad_request_line_shape_throws)
{
    const char* const lines[] = {
        "POST  /RPC2 HTTP/1.1", "POST /RPC2  HTTP/1.1", "POST /a b HTTP/1.1",
        "POST /RPC2 HTTP/1.1 x", "POST /RPC2", " POST /RPC2 HTTP/1.1", "POST /RPC2 HTTP/1.1 ",
        "POST  HTTP/1.1", "POST /RPC2 FOO/9", "POST /RPC2 HTTP/2.0", "POST /RPC2 HTTP/1.01",
        "POST /RPC2 http/1.1", "POST /RPC2 HTTP/1.x",
    };
    for (const char* line : lines) {
        BOOST_TEST_CONTEXT("request line: " << line) {
            BOOST_CHECK_EXCEPTION(
                Request_header(HTTP_CHECK_WEAK,
                               std::string(line) + "\r\nhost: a\r\ncontent-length: 0"),
                Http_header_error, [](const Http_header_error& e) {
                    return std::string(e.what()).find("bad request line") != std::string::npos;
                });
        }
    }
}

BOOST_AUTO_TEST_CASE(http1_request_lines_accepted)
{
    for (const char* version : {"HTTP/1.0", "HTTP/1.1", "HTTP/1.2"}) {
        BOOST_TEST_CONTEXT("version: " << version) {
            Request_header header(HTTP_CHECK_WEAK, std::string("POST /RPC2 ") + version +
                                                       "\r\nhost: a\r\ncontent-length: 0");
            BOOST_CHECK_EQUAL(header.uri(), "/RPC2");
        }
    }
}

// Bytes from 0x80 up are not control bytes, and do not split the line: the
// URI keeps them. (std::isspace may take 0xA0 for a space in some locales.)
BOOST_AUTO_TEST_CASE(non_ascii_uri_accepted)
{
    for (const char* uri : {"/\xc3\xa9", "/a\xa0" "b", "/a\x85" "b"}) {
        BOOST_TEST_CONTEXT("uri: " << uri) {
            Request_header header(HTTP_CHECK_WEAK, std::string("POST ") + uri +
                                                       " HTTP/1.1\r\nhost: a\r\ncontent-length: 0");
            BOOST_CHECK_EQUAL(header.uri(), uri);
        }
    }
}

// The Host value is checked on an HTTP/1.0 line too.
BOOST_AUTO_TEST_CASE(invalid_host_value_in_http10_request_throws)
{
    BOOST_CHECK_EXCEPTION(
        Request_header(HTTP_CHECK_WEAK, "POST /RPC2 HTTP/1.0\r\nhost: a b\r\ncontent-length: 0"),
        Http_header_error, [](const Http_header_error& e) {
            return std::string(e.what()).find("invalid Host header") != std::string::npos;
        });
}

// A Host value must be uri-host [":" port] (RFC 7230, 5.4): a proxy that
// routes by Host may read "a, b" as a list or cut "a b" at the space, and
// route to another host than the one checked. The comma is rejected too,
// although RFC 3986 allows it in a host name.
BOOST_AUTO_TEST_CASE(invalid_host_value_throws)
{
    const char* const hosts[] = {
        "a b", "a\tb", "a.example, b.example", "a,b", "a/b", "user@a", "a?b", "a#b",
        "a\\b", "\"a\"", "<a>", "a{b}", "a|b", "a^b", "a`b", "a\xc3\xa9",
    };
    for (const char* host : hosts) {
        BOOST_TEST_CONTEXT("host: " << host) {
            BOOST_CHECK_EXCEPTION(
                Request_header(HTTP_CHECK_WEAK, std::string("POST /RPC2 HTTP/1.1\r\nhost: ") +
                                                    host + "\r\ncontent-length: 0"),
                Http_header_error, [](const Http_header_error& e) {
                    return std::string(e.what()).find("invalid Host header") != std::string::npos;
                });
        }
    }
}

BOOST_AUTO_TEST_CASE(valid_host_values_accepted)
{
    const char* const hosts[] = {
        "localhost", "localhost:8080", "127.0.0.1:5224", "[::1]:8080", "[fe80::1%25en0]",
        "a-b.example_c~d", "%41", "a!$&'()*+;=b", "A.EXAMPLE",
    };
    for (const char* host : hosts) {
        BOOST_TEST_CONTEXT("host: " << host) {
            Request_header header(HTTP_CHECK_WEAK, std::string("POST /RPC2 HTTP/1.1\r\nhost: ") +
                                                       host + "\r\ncontent-length: 0");
            BOOST_CHECK_EQUAL(header.host(), host);
        }
    }
}

// The client puts the URI into its request line as it is. A space, CR, LF
// or another control byte would split the line or the request, so the
// header cannot be built.
BOOST_AUTO_TEST_CASE(client_uri_with_space_or_control_byte_throws)
{
    const std::string uris[] = {
        "/a b", "/a\tb", "/RPC2 HTTP/1.1\r\nHost: x\r\n\r\nPOST /admin", "/a\nb", "/a\rb",
        std::string("/a\0b", 4), "/a\x7f",
    };
    for (const std::string& uri : uris) {
        BOOST_TEST_CONTEXT("uri: " << uri) {
            BOOST_CHECK_EXCEPTION(Request_header(uri, "localhost", 80), Http_header_error,
                [](const Http_header_error& e) {
                    return std::string(e.what()).find("invalid character in URI") !=
                           std::string::npos;
                });
        }
    }
}

BOOST_AUTO_TEST_CASE(client_uri_accepted)
{
    for (const char* uri : {"/RPC2", "/a?b=c&d=%20", "/\xc3\xa9", "http://a.example/RPC2"}) {
        BOOST_TEST_CONTEXT("uri: " << uri) {
            Request_header header(uri, "localhost", 80);
            const std::string line = std::string("POST ") + uri + " HTTP/1.0\r\n";
            BOOST_CHECK_EQUAL(header.dump().compare(0, line.size(), line), 0);
        }
    }
}

// An empty URI is sent as "/" (RFC 7230, 5.3.1): "POST  HTTP/1.0", with
// two spaces, is not a valid request line.
BOOST_AUTO_TEST_CASE(client_empty_uri_sent_as_slash)
{
    Request_header header("", "localhost", 80);
    BOOST_CHECK_EQUAL(header.uri(), "/");
    BOOST_CHECK_EQUAL(header.dump().compare(0, 17, "POST / HTTP/1.0\r\n"), 0);
}

// The vhost goes into the Host header and, through an HTTP proxy, into the
// absolute URI ("http://<vhost>:<port>/..."). A ':' or '/' in it would
// move the place where the port starts, so it must be a host name, an
// IPv4 address or an IP literal in "[ ]".
BOOST_AUTO_TEST_CASE(client_vhost_must_be_a_host)
{
    const std::string bad[] = {
        "a:22", "a/b", "a@b", "a?b", "a#b", "a b", "a,b", "a|b", "a\x01",
        "[::1", "::1", "[::1]:22", "a[b]", "a\xc3\xa9",
    };
    for (const std::string& vhost : bad) {
        BOOST_TEST_CONTEXT("vhost: " << vhost) {
            BOOST_CHECK_EXCEPTION(Request_header("/RPC2", vhost, 80), Http_header_error,
                [](const Http_header_error& e) { return e.reason() == "invalid vhost"; });
        }
    }

    for (const char* vhost : {"localhost", "api.example", "127.0.0.1", "[::1]",
                              "a-b_c~d", "xn--e1afmkfd.example", ""}) {
        BOOST_TEST_CONTEXT("vhost: " << vhost) {
            BOOST_CHECK_EQUAL(Request_header("/RPC2", vhost, 80).host(),
                              std::string(vhost) + ":80");
        }
    }
}

// Through an HTTP proxy the vhost is also put into the URI
// ("http://a b:80/RPC2"). The error must name the vhost, not the URI.
BOOST_AUTO_TEST_CASE(client_bad_vhost_named_before_uri)
{
    BOOST_CHECK_EXCEPTION(Request_header("http://a b:80/RPC2", "a b", 80), Http_header_error,
        [](const Http_header_error& e) { return e.reason() == "invalid vhost"; });
}

// A Host value (or the target of CONNECT) is uri-host [":" port].
BOOST_AUTO_TEST_CASE(host_and_port_check)
{
    for (const char* good : {"a.example", "a.example:8080", "a:", "[::1]:80", "[::1]", ":80", ""}) {
        BOOST_TEST_CONTEXT("value: " << good) { BOOST_CHECK(is_host_and_port(good)); }
    }
    for (const char* bad : {"a:8x", "a:80:1", "a:-1", "[::1]x", "[]:80", "[::1", "a b:80",
                            "a:80 ", "::1:80"}) {
        BOOST_TEST_CONTEXT("value: " << bad) { BOOST_CHECK(!is_host_and_port(bad)); }
    }
}

// Basic auth sends "user:password", and the server splits it at the first
// colon (RFC 7617, 2). A user name with a colon would reach the server as
// another user, and control bytes are not allowed in either part.
BOOST_AUTO_TEST_CASE(client_authinfo_checked)
{
    struct Bad { const char* user; std::string password; const char* reason; };
    const Bad bad[] = {
        {"svc:admin", "pw", "colon in user name"},
        {"u\x01", "pw", "control character in user name or password"},
        {"u", "p\tw", "control character in user name or password"},
        {"u", std::string("p\0w", 3), "control character in user name or password"},
        {"u", "p\x7f", "control character in user name or password"},
    };
    for (const Bad& b : bad) {
        BOOST_TEST_CONTEXT("user: " << b.user) {
            Request_header header("/RPC2", "localhost", 80);
            BOOST_CHECK_EXCEPTION(header.set_authinfo(b.user, b.password), Http_header_error,
                [&b](const Http_header_error& e) { return e.reason() == b.reason; });
            BOOST_CHECK(!header.has_authinfo());
        }
    }

    // A colon in the password is fine: only the first one splits.
    Request_header header("/RPC2", "localhost", 80);
    header.set_authinfo("user", "a:b");
    Request_header parsed(HTTP_CHECK_WEAK, header.dump());
    std::string user;
    std::string password;
    parsed.get_authinfo(user, password);
    BOOST_CHECK_EQUAL(user, "user");
    BOOST_CHECK_EQUAL(password, "a:b");
}

// The client frames its body with Content-Length only. A Transfer-Encoding
// X-header would be sent next to it, and a server that reads the body as
// chunked would read another request from it.
BOOST_AUTO_TEST_CASE(transfer_encoding_xheader_throws)
{
    Request_header header("/RPC2", "localhost", 80);
    XHeaders xheaders;
    xheaders["Transfer-Encoding"] = "chunked";
    BOOST_CHECK_THROW(header.set_xheaders(xheaders), Http_header_error);
    BOOST_CHECK(header.dump().find("transfer-encoding") == std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()

// HTTP is ASCII: a program that calls setlocale() must not change how
// headers are read. Each test sets the first installed locale that shows
// the quirk it needs, and passes without checks when there is none.
namespace {

using iqxmlrpc_test::Quirk_locale;

// glibc: tolower('I') is 0xFD in tr_TR.ISO-8859-9 and 'I' in tr_TR.UTF-8.
bool tolower_is_not_ascii() { return std::tolower('I') != 'i'; }

// macOS: isspace(0xA0) is true in UTF-8 locales.
bool nbsp_is_space() { return std::isspace(0xA0) != 0; }

// strftime("%a %b") gives other names than "Thu Jan" for 1 Jan 1970.
bool day_month_names_not_english()
{
  std::tm tm{};
  tm.tm_mday = 1;
  tm.tm_wday = 4;
  char buf[64];
  const size_t len = std::strftime(buf, sizeof(buf), "%a %b", &tm);
  return std::string(buf, len) != "Thu Jan";
}

} // anonymous namespace

BOOST_AUTO_TEST_SUITE(locale_independent_parsing)

BOOST_AUTO_TEST_CASE(case_folding_ignores_locale)
{
  Quirk_locale loc({"tr_TR.ISO-8859-9", "tr_TR.ISO8859-9", "tr_TR.iso88599",
                    "tr_TR.UTF-8", "tr_TR.utf8"}, tolower_is_not_ascii);
  if (!loc.active()) {
    BOOST_TEST_MESSAGE("no Turkish locale installed, case folding not checked");
    return;
  }

  // "user:pw" in base64; the scheme is case-insensitive (RFC 7617).
  Request_header auth(HTTP_CHECK_WEAK,
    "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0\r\n"
    "authorization: BASIC dXNlcjpwdw==");
  std::string user, password;
  auth.get_authinfo(user, password);
  BOOST_CHECK_EQUAL(user, "user");
  BOOST_CHECK_EQUAL(password, "pw");

  Request_header expect(HTTP_CHECK_WEAK,
    "POST /RPC2 HTTP/1.1\r\nhost: localhost\r\ncontent-length: 4\r\n"
    "expect: 100-CONTINUE");
  BOOST_CHECK(expect.expect_continue());

  XHeaders xheaders;
  xheaders["X-ID"] = "1";
  BOOST_CHECK(xheaders.find("x-id") != xheaders.end());
  BOOST_CHECK_EQUAL(xheaders.begin()->first, "x-id");
}

BOOST_AUTO_TEST_CASE(line_split_ignores_locale)
{
  Quirk_locale loc({"C.UTF-8", "en_US.UTF-8", "C.utf8", "en_US.utf8"},
                   nbsp_is_space);
  if (!loc.active()) {
    BOOST_TEST_MESSAGE("no locale with a non-ASCII space, line split not checked");
    return;
  }

  // In the C locale 0xA0 is not a space, so it stays part of the reason
  // phrase; the split trims only ASCII whitespace from its ends.
  Response_header response(HTTP_CHECK_WEAK,
    "HTTP/1.1 404 \xa0Not Found\xa0\r\ncontent-length: 0");
  BOOST_CHECK_EQUAL(response.phrase(), "\xa0Not Found\xa0");

  BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, "HTTP/1.1 200\xa0OK"),
                    Malformed_packet);
  BOOST_CHECK_THROW(Response_header(HTTP_CHECK_WEAK, "HTTP/1.1\xa0" "200 OK"),
                    Malformed_packet);

  Request_header request(HTTP_CHECK_WEAK,
    "POST /a\xa0" "b HTTP/1.1\r\nhost: localhost\r\ncontent-length: 0");
  BOOST_CHECK_EQUAL(request.uri(), "/a\xa0" "b");
}

// The Date header is an IMF-fixdate (RFC 9110, 5.6.7) with English names:
// "Thu, 03 Dec 2026 12:00:00 GMT". strftime("%a", "%b") follows LC_TIME.
BOOST_AUTO_TEST_CASE(date_header_ignores_locale)
{
  Quirk_locale loc({"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8",
                    "tr_TR.UTF-8", "tr_TR.utf8", "de_DE"},
                   day_month_names_not_english);
  if (!loc.active()) {
    BOOST_TEST_MESSAGE("no locale with other day names, Date not checked");
    return;
  }

  // The date is kept for the current second: wait for the next one, so
  // it is built in this locale.
  const std::time_t start = std::time(nullptr);
  while (std::time(nullptr) == start)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

  const std::time_t before = std::time(nullptr);
  const std::string dump = Response_header(200, "OK").dump();
  const std::time_t after = std::time(nullptr);
  const size_t pos = dump.find("date: ");
  BOOST_REQUIRE(pos != std::string::npos);
  const std::string date = dump.substr(pos + 6, dump.find("\r\n", pos) - pos - 6);

  // A name too long for the buffer made the server send the date it had
  // kept from an earlier second, so check the time as well as the form.
  // The expected text comes from put_time in the classic locale, not from
  // a copy of the server's format.
  auto english_date = [](std::time_t t) {
    std::tm gmt{};
#ifdef _WIN32
    gmtime_s(&gmt, &t);
#else
    gmtime_r(&t, &gmt);
#endif
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::put_time(&gmt, "%a, %d %b %Y %H:%M:%S GMT");
    return out.str();
  };
  BOOST_CHECK_MESSAGE(date == english_date(before) || date == english_date(after),
                      "Date: " << date << ", expected: " << english_date(before));
}

BOOST_AUTO_TEST_SUITE_END()

// vim:ts=2:sw=2:et
