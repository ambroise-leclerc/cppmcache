// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzHttp2.cpp
 * @brief libFuzzer target: the HTTP/2 and gRPC client, fed what a server could send.
 */
// The channel reads its frames through cppmcache::transport. Here the transport is the input: the
// connection accepts whatever is sent, and what it reads is the bytes of the test case, so that the
// frames, the header blocks and the gRPC messages are all the fuzzer's. This file defines every
// function of RemoteTransport.hpp, so that the real transport, in the library, is never linked.
#include "RemoteTransport.hpp"

import std;
import cppmcache.grpc;

namespace cppmcache::transport {

struct Connection {};

}  // namespace cppmcache::transport

namespace {

std::string_view fromServer;
std::size_t      consumed = 0;

}  // namespace

namespace cppmcache::transport {

bool available() noexcept {
    return true;
}
bool secureAvailable() noexcept {
    return false;
}
Connection* open(const char*, unsigned short, bool, const char*, const char*, int, char*, unsigned long long) noexcept {
    static Connection connection;
    return &connection;
}
bool sendAll(Connection*, const char*, unsigned long long, int, char*, unsigned long long) noexcept {
    return true;
}
long long receiveSome(Connection*, char* buffer, unsigned long long capacity, int, char*, unsigned long long) noexcept {
    const auto count = std::min<std::size_t>(capacity, fromServer.size() - consumed);
    std::memcpy(buffer, fromServer.data() + consumed, count);
    consumed += count;
    return static_cast<long long>(count);
}
void close(Connection*) noexcept {}

}  // namespace cppmcache::transport

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    fromServer = {reinterpret_cast<const char*>(data), size};
    consumed   = 0;
    (void)grpcUnframe(fromServer);

    GrpcChannel                    channel{"localhost", 1, false, "localhost", 1000, "", ""};
    const std::vector<std::string> requests{"request"};
    // Twice: the second call finds the first one's connection, its HPACK table and its windows.
    (void)channel.call("/build.bazel.remote.execution.v2.ContentAddressableStorage/BatchReadBlobs", requests);
    (void)channel.call("/google.bytestream.ByteStream/Read", requests);
    return 0;
}
