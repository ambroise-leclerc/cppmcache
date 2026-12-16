// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzHttp1.cpp
 * @brief libFuzzer target: the HTTP/1.1 response reader and the URL parser.
 */
import std;
import cppmcache.http;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    if (size == 0) {
        return 0;
    }
    // The first byte chooses how the response is cut into reads, and whether it answers a HEAD.
    const std::size_t      chunk = 1 + (data[0] >> 1) % 64;
    const std::string_view input{reinterpret_cast<const char*>(data) + 1, size - 1};
    HttpResponseReader     reader{(data[0] & 1) != 0};
    for (std::size_t offset = 0; offset < input.size(); offset += chunk) {
        reader.feed(input.substr(offset, chunk));
    }
    reader.endOfStream();
    if (reader.complete()) {
        (void)reader.response().body.size();
        (void)reader.remainder();
    }

    (void)parseHttpUrl(input);
    (void)describeRejectedUrl(input);
    return 0;
}
