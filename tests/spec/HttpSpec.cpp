// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file HttpSpec.cpp
 * @brief Scenarios for the HTTP client of the remote cache: URLs, requests, response parsing and
 * credentials.
 */
import std;
import speclab;
import cppmcache.http;
import cppmcache.remote;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;

// Feeds a response to a reader one byte at a time, which exercises every resumption point.
HttpResponseReader readByteByByte(std::string_view response, bool head = false) {
    HttpResponseReader reader{head};
    for (const char byte : response) {
        reader.feed(std::string_view{&byte, 1});
    }
    return reader;
}

const speclab::Register urls{
    "HTTP: parsing the URL of a remote cache",
    "unit,http",
    [] {
        return speclab::Test("HTTP-001")
            .Then("host, port and prefix are extracted; anything but http and https is refused",
                  [] {
                      const auto simple = parseHttpUrl("http://cache.example");
                      const auto full   = parseHttpUrl("http://cache.example:8080/team/a/");
                      const auto ipv6   = parseHttpUrl("http://[::1]:9090");
                      Assertions::require(simple && full && ipv6, "a valid URL was refused");
                      Checks checks;
                      checks.expect(simple->host == "cache.example" && simple->port == 80 && simple->prefix.empty(), "default port, no prefix");
                      checks.expect(full->host == "cache.example" && full->port == 8080 && full->prefix == "/team/a",
                                    "port and prefix without a trailing slash");
                      checks.expect(ipv6->host == "::1" && ipv6->port == 9090, "IPv6 literal");
                      checks.expect(simple->authority() == "cache.example" && full->authority() == "cache.example:8080" && ipv6->authority() == "[::1]:9090",
                                    "Host header value");
                      checks.expect(!simple->secure && simple->text() == "http://cache.example", "plain http");
                      checks.expect(!parseHttpUrl("ftp://cache.example") && !parseHttpUrl("HTTP://cache.example"), "other schemes");
                      checks.expect(!parseHttpUrl("cache.example:8080"), "missing scheme");
                      checks.expect(!parseHttpUrl("http://"), "missing host");
                      checks.expect(!parseHttpUrl("http://host:0") && !parseHttpUrl("http://host:65536") && !parseHttpUrl("http://host:x"), "invalid port");
                      checks.expect(!parseHttpUrl("http://host:"), "empty port");
                      checks.expect(!parseHttpUrl("http://user@host"), "credentials in the URL");
                      checks.expect(!parseHttpUrl("http://host/a?b"), "query string");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register secureUrls{"HTTP: parsing an https URL", "unit,http", [] {
                                       return speclab::Test("HTTP-007")
                                           .Then("https takes port 443 by default and writes it only when it differs",
                                                 [] {
                                                     const auto plain  = parseHttpUrl("https://cache.example/prefix/");
                                                     const auto custom = parseHttpUrl("https://cache.example:8443");
                                                     const auto on80   = parseHttpUrl("https://cache.example:80");
                                                     Assertions::require(plain && custom && on80, "a valid https URL was refused");
                                                     Checks checks;
                                                     checks.expect(plain->secure && plain->port == 443 && plain->prefix == "/prefix",
                                                                   "default port and prefix");
                                                     checks.expect(plain->authority() == "cache.example" && plain->text() == "https://cache.example/prefix",
                                                                   "443 is not written");
                                                     checks.expect(custom->authority() == "cache.example:8443", "another port is written");
                                                     checks.expect(on80->authority() == "cache.example:80", "port 80 is not the default of https");
                                                     checks.expect(!parseHttpUrl("https://user:secret@cache.example"), "credentials in an https URL");
                                                     checks.raise();
                                                 })
                                           .Execute();
                                   }};

const speclab::Register rejectedUrls{"HTTP: describing a refused URL", "unit,http", [] {
                                         return speclab::Test("HTTP-008")
                                             .Then("the message says why without repeating the URL, which may hold a password",
                                                   [] {
                                                       const auto withCredentials = describeRejectedUrl("https://user:s3cret@cache.example/x");
                                                       Checks     checks;
                                                       checks.expect(!withCredentials.contains("s3cret") && !withCredentials.contains("user:"),
                                                                     "the password is not repeated");
                                                       checks.expect(withCredentials.contains("CPPMCACHE_REMOTE_TOKEN"), "the remedy is named");
                                                       checks.expect(describeRejectedUrl("cache.example").contains("not an http:// or https:// URL"),
                                                                     "missing scheme");
                                                       checks.expect(!describeRejectedUrl("http://host/a@b?q").contains("credentials"),
                                                                     "an @ in the path is not taken for credentials");
                                                       checks.raise();
                                                   })
                                             .Execute();
                                     }};

const speclab::Register base64Encoding{
    "HTTP: Base64 for Basic authentication",
    "unit,http",
    [] {
        return speclab::Test("HTTP-009")
            .Then("the test vectors of RFC 4648 are encoded with padding",
                  [] {
                      Checks checks;
                      checks.expect(base64("").empty(), "empty");
                      checks.expect(base64("f") == "Zg==" && base64("fo") == "Zm8=" && base64("foo") == "Zm9v", "one, two and three bytes");
                      checks.expect(base64("foob") == "Zm9vYg==" && base64("fooba") == "Zm9vYmE=" && base64("foobar") == "Zm9vYmFy", "four to six bytes");
                      checks.expect(base64(std::string{"\xff\xfe\x00", 3}) == "//4A", "bytes above 127 and a zero byte");
                      checks.raise();
                  })
            .Execute();
    }};

// An environment made of the given variables only.
EnvironmentLookup environmentOf(std::map<std::string, std::string> variables) {
    return [variables = std::move(variables)](const char* name) -> std::optional<std::string> {
        const auto found = variables.find(name);
        if (found == variables.end() || found->second.empty()) {
            return std::nullopt;
        }
        return found->second;
    };
}

const speclab::Register credentials{"HTTP: credentials of the remote cache", "unit,http", [] {
                                        return speclab::Test("HTTP-010")
                                            .Then("a token or a user and password become the Authorization header; no error repeats a secret",
                                                  [] {
                                                      Checks checks;
                                                      checks.expect(remoteAuthorization(environmentOf({})) == std::string{}, "no credentials");
                                                      checks.expect(remoteAuthorization(environmentOf({
                                                                        {"CPPMCACHE_REMOTE_TOKEN", "abc.def"}
                                                      }))
                                                                        == "Bearer abc.def",
                                                                    "bearer token");
                                                      checks.expect(remoteAuthorization(environmentOf({
                                                                        {    "CPPMCACHE_REMOTE_USER",     "Aladdin"},
                                                                        {"CPPMCACHE_REMOTE_PASSWORD", "open sesame"}
                                                      }))
                                                                        == "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==",
                                                                    "Basic, the example of RFC 7617");

                                                      const auto both = remoteAuthorization(environmentOf({
                                                          {"CPPMCACHE_REMOTE_TOKEN", "t0ken"},
                                                          { "CPPMCACHE_REMOTE_USER",     "u"}
                                                      }));
                                                      checks.expect(!both && !both.error().contains("t0ken"), "a token and a user are exclusive");
                                                      const auto alone = remoteAuthorization(environmentOf({
                                                          {"CPPMCACHE_REMOTE_PASSWORD", "pa55"}
                                                      }));
                                                      checks.expect(!alone && !alone.error().contains("pa55"), "a password without a user");
                                                      checks.expect(!remoteAuthorization(environmentOf({
                                                                        {"CPPMCACHE_REMOTE_USER", "u"}
                                                      })),
                                                                    "a user without a password");
                                                      checks.expect(!remoteAuthorization(environmentOf({
                                                                        {    "CPPMCACHE_REMOTE_USER", "a:b"},
                                                                        {"CPPMCACHE_REMOTE_PASSWORD",   "p"}
                                                      })),
                                                                    "a colon in the user name");
                                                      const auto injected = remoteAuthorization(environmentOf({
                                                          {"CPPMCACHE_REMOTE_TOKEN", "x\r\nX-Evil: 1"}
                                                      }));
                                                      checks.expect(!injected && !injected.error().contains("Evil"), "a line break cannot add a header");
                                                      checks.expect(!remoteAuthorization(environmentOf({
                                                                        {     "CPPMCACHE_REMOTE_TOKEN", "a"},
                                                                        {"CPPMCACHE_REMOTE_TOKEN_FILE", "f"}
                                                      })),
                                                                    "a value and a file for the same secret");
                                                      checks.raise();
                                                  })
                                            .Then("a secret is read from the file that NAME_FILE names, without its final line break",
                                                  [] {
                                                      const auto directory = std::filesystem::temp_directory_path()
                                                                             / std::format("cppmcache-spec-http-{}", std::random_device{}());
                                                      std::filesystem::create_directories(directory);
                                                      const auto token    = directory / "token";
                                                      const auto password = directory / "password";
                                                      const auto empty    = directory / "empty";
                                                      std::ofstream{token, std::ios::binary} << "from-file\r\n";
                                                      std::ofstream{password, std::ios::binary} << "pw \n";
                                                      std::ofstream{empty, std::ios::binary} << "\n";
                                                      Checks checks;
                                                      checks.expect(remoteAuthorization(environmentOf({
                                                                        {"CPPMCACHE_REMOTE_TOKEN_FILE", token.string()}
                                                      }))
                                                                        == "Bearer from-file",
                                                                    "token file");
                                                      checks.expect(remoteAuthorization(environmentOf({
                                                                        {         "CPPMCACHE_REMOTE_USER",               "u"},
                                                                        {"CPPMCACHE_REMOTE_PASSWORD_FILE", password.string()}
                                                      }))
                                                                        == "Basic " + base64("u:pw "),
                                                                    "password file: the line break goes, a trailing space stays");
                                                      checks.expect(!remoteAuthorization(environmentOf({
                                                                        {"CPPMCACHE_REMOTE_TOKEN_FILE", empty.string()}
                                                      })),
                                                                    "an empty file");
                                                      checks.expect(!remoteAuthorization(environmentOf({
                                                                        {"CPPMCACHE_REMOTE_TOKEN_FILE", (directory / "missing").string()}
                                                      })),
                                                                    "a missing file");
                                                      std::filesystem::remove_all(directory);
                                                      checks.raise();
                                                  })
                                            .Execute();
                                    }};

const speclab::Register requests{
    "HTTP: formatting requests",
    "unit,http",
    [] {
        return speclab::Test("HTTP-002")
            .Then("the target follows the prefix and only PUT carries a body",
                  [] {
                      const HttpUrl url = *parseHttpUrl("http://cache.example:8080/team");
                      Checks        checks;
                      checks.expect(formatHttpRequest("GET", url, "/ac/abc")
                                        == "GET /team/ac/abc HTTP/1.1\r\nHost: cache.example:8080\r\nUser-Agent: cppmcache\r\nAccept: */*\r\n\r\n",
                                    "GET");
                      checks.expect(formatHttpRequest("PUT", url, "/cas/abc", "body")
                                        == "PUT /team/cas/abc HTTP/1.1\r\nHost: cache.example:8080\r\nUser-Agent: cppmcache\r\nAccept: */*\r\n"
                                           "Content-Type: application/octet-stream\r\nContent-Length: 4\r\n\r\nbody",
                                    "PUT with a body");
                      checks.expect(formatHttpRequest("PUT", url, "/cas/abc").contains("Content-Length: 0\r\n"), "PUT of an empty blob declares a zero length");
                      checks.expect(formatHttpRequest("GET", url, "/ac/abc", {}, "Bearer t")
                                        == "GET /team/ac/abc HTTP/1.1\r\nHost: cache.example:8080\r\nUser-Agent: cppmcache\r\nAccept: */*\r\n"
                                           "Authorization: Bearer t\r\n\r\n",
                                    "credentials in the Authorization header");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register fixedLength{"HTTP: response with a declared length", "unit,http", [] {
                                        return speclab::Test("HTTP-003")
                                            .Then("the body is complete exactly at its length, whatever the fragmentation",
                                                  [] {
                                                      const std::string_view response = "HTTP/1.1 200 OK\r\ncontent-LENGTH: 5\r\nX-Other: y\r\n\r\nhello";
                                                      HttpResponseReader     whole;
                                                      whole.feed(response.substr(0, response.size() - 1));
                                                      const bool incompleteBeforeLastByte = !whole.complete();
                                                      whole.feed(response.substr(response.size() - 1));
                                                      const auto byByte = readByteByByte(response);

                                                      Checks checks;
                                                      checks.expect(incompleteBeforeLastByte, "not complete before the last byte");
                                                      checks.expect(whole.complete() && whole.response().status == 200 && whole.response().body == "hello",
                                                                    "status and body");
                                                      checks.expect(whole.response().keepAlive, "HTTP/1.1 keeps the connection by default");
                                                      checks.expect(byByte.complete() && byByte.response().body == "hello", "one byte at a time");
                                                      const std::string binaryBody{"\r\n\0\n", 4};
                                                      const auto        binary = readByteByByte("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\n" + binaryBody);
                                                      checks.expect(binary.complete() && binary.response().body == binaryBody,
                                                                    "binary body with line terminators and a zero byte");
                                                      checks.raise();
                                                  })
                                            .Execute();
                                    }};

const speclab::Register chunked{
    "HTTP: chunked response",
    "unit,http",
    [] {
        return speclab::Test("HTTP-004")
            .Then("chunks are joined, extensions and trailers are skipped",
                  [] {
                      const std::string_view response = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                                                        "4;name=value\r\nWiki\r\n5\r\npedia\r\nA\r\n in chunks\r\n0\r\nTrailer: x\r\n\r\n";
                      HttpResponseReader     whole;
                      whole.feed(response);
                      const auto byByte = readByteByByte(response);
                      Checks     checks;
                      checks.expect(whole.complete() && whole.response().body == "Wikipedia in chunks", "fed at once");
                      checks.expect(byByte.complete() && byByte.response().body == "Wikipedia in chunks", "one byte at a time");
                      checks.expect(readByteByByte("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n").failed(), "invalid chunk size");
                      checks.expect(readByteByByte("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\naXX").failed(),
                                    "chunk not followed by a line end");
                      checks.raise();
                  })
            .Execute();
    }};

const speclab::Register bodiless{"HTTP: responses without a body", "unit,http", [] {
                                     return speclab::Test("HTTP-005")
                                         .Then("HEAD, 204 and a zero length end with the headers; an interim response is skipped",
                                               [] {
                                                   Checks     checks;
                                                   const auto head = readByteByByte("HTTP/1.1 200 OK\r\nContent-Length: 1234\r\n\r\n", true);
                                                   checks.expect(head.complete() && head.response().status == 200 && head.response().body.empty(),
                                                                 "HEAD: the length describes a body that is not sent");
                                                   const auto missing = readByteByByte("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
                                                   checks.expect(missing.complete() && missing.response().status == 404, "404 with a zero length");
                                                   checks.expect(readByteByByte("HTTP/1.1 204 No Content\r\n\r\n").complete(), "204");
                                                   const auto interim = readByteByByte(
                                                       "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
                                                   checks.expect(interim.complete() && interim.response().status == 200 && interim.response().body == "ok",
                                                                 "100 Continue then the real response");
                                                   checks.raise();
                                               })
                                         .Execute();
                                 }};

const speclab::Register connectionEnd{"HTTP: connection handling and malformed responses", "unit,http", [] {
                                          return speclab::Test("HTTP-006")
                                              .Then("a body without a length ends with the stream; a truncated response fails",
                                                    [] {
                                                        Checks checks;

                                                        auto       untilClose         = readByteByByte("HTTP/1.0 200 OK\r\n\r\npartial");
                                                        const bool pendingBeforeClose = !untilClose.complete();
                                                        untilClose.endOfStream();
                                                        checks.expect(pendingBeforeClose && untilClose.complete() && untilClose.response().body == "partial",
                                                                      "body delimited by the end of the stream");
                                                        checks.expect(!untilClose.response().keepAlive, "such a connection cannot be reused");

                                                        const auto closing = readByteByByte(
                                                            "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                                                        checks.expect(closing.complete() && !closing.response().keepAlive, "Connection: close");

                                                        auto truncated = readByteByByte("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nshort");
                                                        truncated.endOfStream();
                                                        checks.expect(truncated.failed(), "stream ended before the declared length");

                                                        auto noHeaders = readByteByByte("HTTP/1.1 200 OK\r\nContent-Le");
                                                        noHeaders.endOfStream();
                                                        checks.expect(noHeaders.failed(), "stream ended inside the headers");

                                                        checks.expect(readByteByByte("SSH-2.0-OpenSSH\r\n\r\n").failed(), "not an HTTP response");
                                                        checks.expect(readByteByByte("HTTP/1.1 abc OK\r\n\r\n").failed(), "non-numeric status");
                                                        checks.raise();
                                                    })
                                              .Execute();
                                      }};

const speclab::Register pipelined{
    "HTTP: pipelined responses",
    "unit,http",
    [] {
        return speclab::Test("HTTP-011")
            .Then("a reader stops at the end of its response and hands over the bytes of the next ones",
                  [] {
                      const std::string_view stream = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nab"
                                                      "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\n"
                                                      "HTTP/1.1 404 Not Found\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nxyz\r\n0\r\n\r\n";
                      HttpResponseReader     first;
                      first.feed(stream);
                      HttpResponseReader head{true};
                      head.feed(first.remainder());
                      HttpResponseReader last;
                      last.feed(head.remainder());
                      Checks checks;
                      checks.expect(first.complete() && first.response().body == "ab", "the first body ends at its length");
                      checks.expect(head.complete() && head.response().body.empty(), "the answer to a HEAD has no body, whatever its length says");
                      checks.expect(last.complete() && last.response().status == 404 && last.response().body == "xyz", "a chunked response follows");
                      checks.expect(last.remainder().empty(), "nothing is left");
                      HttpResponseReader partial;
                      partial.feed(stream.substr(0, 20));
                      checks.expect(!partial.complete() && partial.remainder().empty(), "an incomplete response hands over nothing");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
