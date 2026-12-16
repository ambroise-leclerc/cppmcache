// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzProto.cpp
 * @brief libFuzzer target: protobuf, as the Remote Execution API's messages use it.
 */
import std;
import cppmcache.proto;
import cppmcache.reapi;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    const std::string_view input{reinterpret_cast<const char*>(data), size};
    ProtoReader            reader{input};
    while (const auto field = reader.next()) {
        (void)field->data.size();
    }
    (void)decodeDigest(input);
    (void)ActionResult::decode(input);
    return 0;
}
