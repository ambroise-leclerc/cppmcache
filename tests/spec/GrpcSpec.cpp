// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file GrpcSpec.cpp
 * @brief Scenarios for the gRPC client: message framing and the URLs of a gRPC server.
 */
import std;
import speclab;
import cppmcache.grpc;
import cppmcache.http;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;

const speclab::Register framing{"gRPC: message framing", "unit,grpc", [] {
                                    return speclab::Test("GRPC-001")
                                        .Then("each message is prefixed with an uncompressed flag and its length; malformed bodies are refused",
                                              [] {
                                                  const std::vector<std::string> messages{"ab", "", std::string(300, 'x')};
                                                  const auto                     body = grpcFrame(messages);
                                                  const auto                     back = grpcUnframe(body);
                                                  Checks                         checks;
                                                  checks.expect(body.substr(0, 7) == std::string{"\0\0\0\0\2ab", 7},
                                                                "flag 0, length 2 in big-endian order, the message");
                                                  checks.expect(body.size() == 3 * 5 + 302, "a prefix of five bytes per message");
                                                  checks.expect(back && *back == messages, "round trip, an empty message included");
                                                  checks.expect(grpcUnframe("").has_value() && grpcUnframe("")->empty(), "no message");
                                                  checks.expect(!grpcUnframe(std::string{"\0\0\0\0\5ab", 7}), "a message shorter than its length");
                                                  checks.expect(!grpcUnframe(std::string{"\1\0\0\0\0", 5}), "a compressed message, which was not asked for");
                                                  checks.expect(!grpcUnframe(std::string{"\0\0", 2}), "a truncated prefix");
                                                  checks.raise();
                                              })
                                        .Execute();
                                }};

const speclab::Register urls{
    "gRPC: the URL of a gRPC server",
    "unit,grpc",
    [] {
        return speclab::Test("GRPC-002")
            .Then("grpc and grpcs are parsed like http and https; the path is the instance name",
                  [] {
                      const auto plain  = parseHttpUrl("grpc://cache.example:9092");
                      const auto secure = parseHttpUrl("grpcs://cache.example/team/main/");
                      Assertions::require(plain && secure, "a valid gRPC URL was refused");
                      Checks checks;
                      checks.expect(plain->grpc && !plain->secure && plain->port == 9092 && plain->instance().empty(), "plain, no instance");
                      checks.expect(secure->grpc && secure->secure && secure->port == 443 && secure->instance() == "team/main", "TLS, an instance name");
                      checks.expect(secure->text() == "grpcs://cache.example/team/main" && plain->text() == "grpc://cache.example:9092", "shown as given");
                      checks.expect(!parseHttpUrl("grpc://user:pw@cache.example") && !parseHttpUrl("grpcx://cache.example"), "credentials, another scheme");
                      checks.expect(!parseHttpUrl("https://cache.example")->grpc, "https is not gRPC");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
