// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file FuzzHpack.cpp
 * @brief libFuzzer target: the HPACK decoder (RFC 7541) and its Huffman code.
 */
import std;
import cppmcache.hpack;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace cppmcache;
    const std::string_view input{reinterpret_cast<const char*>(data), size};
    (void)huffmanDecode(input);

    // One block, then the same bytes cut in two, which go through one decoder: the second half
    // meets the dynamic table that the first one built, and its size updates.
    HpackDecoder whole;
    (void)whole.decode(input);
    HpackDecoder cut{size % 7 == 0 ? std::size_t{0} : std::size_t{128}};
    (void)cut.decode(input.substr(0, size / 2));
    (void)cut.decode(input.substr(size / 2));
    return 0;
}
