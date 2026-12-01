// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Hpack.cppm
 * @brief HPACK (RFC 7541), the header compression of HTTP/2: what a gRPC client needs.
 *
 * The encoder writes every field as a literal that is not indexed, without Huffman coding: the
 * peer's decoder keeps no state for it, and the few headers of a gRPC call cost little. The decoder
 * implements the whole format, since a server may use its dynamic table and Huffman coding.
 */
export module cppmcache.hpack;

import std;

namespace cppmcache {

struct HuffmanCode {
    std::uint32_t code;
    int           length;
};

// RFC 7541, Appendix B: code and length in bits of each symbol, 256 being EOS.
constexpr std::array<HuffmanCode, 257> huffmanCodes{
    {
     {0x1ff8, 13},     {0x7fffd8, 23},  {0xfffffe2, 28},  {0xfffffe3, 28}, {0xfffffe4, 28}, {0xfffffe5, 28},  {0xfffffe6, 28},  {0xfffffe7, 28},
     {0xfffffe8, 28},  {0xffffea, 24},  {0x3ffffffc, 30}, {0xfffffe9, 28}, {0xfffffea, 28}, {0x3ffffffd, 30}, {0xfffffeb, 28},  {0xfffffec, 28},
     {0xfffffed, 28},  {0xfffffee, 28}, {0xfffffef, 28},  {0xffffff0, 28}, {0xffffff1, 28}, {0xffffff2, 28},  {0x3ffffffe, 30}, {0xffffff3, 28},
     {0xffffff4, 28},  {0xffffff5, 28}, {0xffffff6, 28},  {0xffffff7, 28}, {0xffffff8, 28}, {0xffffff9, 28},  {0xffffffa, 28},  {0xffffffb, 28},
     {0x14, 6},        {0x3f8, 10},     {0x3f9, 10},      {0xffa, 12},     {0x1ff9, 13},    {0x15, 6},        {0xf8, 8},        {0x7fa, 11},
     {0x3fa, 10},      {0x3fb, 10},     {0xf9, 8},        {0x7fb, 11},     {0xfa, 8},       {0x16, 6},        {0x17, 6},        {0x18, 6},
     {0x0, 5},         {0x1, 5},        {0x2, 5},         {0x19, 6},       {0x1a, 6},       {0x1b, 6},        {0x1c, 6},        {0x1d, 6},
     {0x1e, 6},        {0x1f, 6},       {0x5c, 7},        {0xfb, 8},       {0x7ffc, 15},    {0x20, 6},        {0xffb, 12},      {0x3fc, 10},
     {0x1ffa, 13},     {0x21, 6},       {0x5d, 7},        {0x5e, 7},       {0x5f, 7},       {0x60, 7},        {0x61, 7},        {0x62, 7},
     {0x63, 7},        {0x64, 7},       {0x65, 7},        {0x66, 7},       {0x67, 7},       {0x68, 7},        {0x69, 7},        {0x6a, 7},
     {0x6b, 7},        {0x6c, 7},       {0x6d, 7},        {0x6e, 7},       {0x6f, 7},       {0x70, 7},        {0x71, 7},        {0x72, 7},
     {0xfc, 8},        {0x73, 7},       {0xfd, 8},        {0x1ffb, 13},    {0x7fff0, 19},   {0x1ffc, 13},     {0x3ffc, 14},     {0x22, 6},
     {0x7ffd, 15},     {0x3, 5},        {0x23, 6},        {0x4, 5},        {0x24, 6},       {0x5, 5},         {0x25, 6},        {0x26, 6},
     {0x27, 6},        {0x6, 5},        {0x74, 7},        {0x75, 7},       {0x28, 6},       {0x29, 6},        {0x2a, 6},        {0x7, 5},
     {0x2b, 6},        {0x76, 7},       {0x2c, 6},        {0x8, 5},        {0x9, 5},        {0x2d, 6},        {0x77, 7},        {0x78, 7},
     {0x79, 7},        {0x7a, 7},       {0x7b, 7},        {0x7ffe, 15},    {0x7fc, 11},     {0x3ffd, 14},     {0x1ffd, 13},     {0xffffffc, 28},
     {0xfffe6, 20},    {0x3fffd2, 22},  {0xfffe7, 20},    {0xfffe8, 20},   {0x3fffd3, 22},  {0x3fffd4, 22},   {0x3fffd5, 22},   {0x7fffd9, 23},
     {0x3fffd6, 22},   {0x7fffda, 23},  {0x7fffdb, 23},   {0x7fffdc, 23},  {0x7fffdd, 23},  {0x7fffde, 23},   {0xffffeb, 24},   {0x7fffdf, 23},
     {0xffffec, 24},   {0xffffed, 24},  {0x3fffd7, 22},   {0x7fffe0, 23},  {0xffffee, 24},  {0x7fffe1, 23},   {0x7fffe2, 23},   {0x7fffe3, 23},
     {0x7fffe4, 23},   {0x1fffdc, 21},  {0x3fffd8, 22},   {0x7fffe5, 23},  {0x3fffd9, 22},  {0x7fffe6, 23},   {0x7fffe7, 23},   {0xffffef, 24},
     {0x3fffda, 22},   {0x1fffdd, 21},  {0xfffe9, 20},    {0x3fffdb, 22},  {0x3fffdc, 22},  {0x7fffe8, 23},   {0x7fffe9, 23},   {0x1fffde, 21},
     {0x7fffea, 23},   {0x3fffdd, 22},  {0x3fffde, 22},   {0xfffff0, 24},  {0x1fffdf, 21},  {0x3fffdf, 22},   {0x7fffeb, 23},   {0x7fffec, 23},
     {0x1fffe0, 21},   {0x1fffe1, 21},  {0x3fffe0, 22},   {0x1fffe2, 21},  {0x7fffed, 23},  {0x3fffe1, 22},   {0x7fffee, 23},   {0x7fffef, 23},
     {0xfffea, 20},    {0x3fffe2, 22},  {0x3fffe3, 22},   {0x3fffe4, 22},  {0x7ffff0, 23},  {0x3fffe5, 22},   {0x3fffe6, 22},   {0x7ffff1, 23},
     {0x3ffffe0, 26},  {0x3ffffe1, 26}, {0xfffeb, 20},    {0x7fff1, 19},   {0x3fffe7, 22},  {0x7ffff2, 23},   {0x3fffe8, 22},   {0x1ffffec, 25},
     {0x3ffffe2, 26},  {0x3ffffe3, 26}, {0x3ffffe4, 26},  {0x7ffffde, 27}, {0x7ffffdf, 27}, {0x3ffffe5, 26},  {0xfffff1, 24},   {0x1ffffed, 25},
     {0x7fff2, 19},    {0x1fffe3, 21},  {0x3ffffe6, 26},  {0x7ffffe0, 27}, {0x7ffffe1, 27}, {0x3ffffe7, 26},  {0x7ffffe2, 27},  {0xfffff2, 24},
     {0x1fffe4, 21},   {0x1fffe5, 21},  {0x3ffffe8, 26},  {0x3ffffe9, 26}, {0xffffffd, 28}, {0x7ffffe3, 27},  {0x7ffffe4, 27},  {0x7ffffe5, 27},
     {0xfffec, 20},    {0xfffff3, 24},  {0xfffed, 20},    {0x1fffe6, 21},  {0x3fffe9, 22},  {0x1fffe7, 21},   {0x1fffe8, 21},   {0x7ffff3, 23},
     {0x3fffea, 22},   {0x3fffeb, 22},  {0x1ffffee, 25},  {0x1ffffef, 25}, {0xfffff4, 24},  {0xfffff5, 24},   {0x3ffffea, 26},  {0x7ffff4, 23},
     {0x3ffffeb, 26},  {0x7ffffe6, 27}, {0x3ffffec, 26},  {0x3ffffed, 26}, {0x7ffffe7, 27}, {0x7ffffe8, 27},  {0x7ffffe9, 27},  {0x7ffffea, 27},
     {0x7ffffeb, 27},  {0xffffffe, 28}, {0x7ffffec, 27},  {0x7ffffed, 27}, {0x7ffffee, 27}, {0x7ffffef, 27},  {0x7fffff0, 27},  {0x3ffffee, 26},
     {0x3fffffff, 30},
     }
};

// RFC 7541, Appendix A: the static table, from index 1.
constexpr std::array<std::pair<std::string_view, std::string_view>, 61> staticTable{
    {
     {":authority", ""},
     {":method", "GET"},
     {":method", "POST"},
     {":path", "/"},
     {":path", "/index.html"},
     {":scheme", "http"},
     {":scheme", "https"},
     {":status", "200"},
     {":status", "204"},
     {":status", "206"},
     {":status", "304"},
     {":status", "400"},
     {":status", "404"},
     {":status", "500"},
     {"accept-charset", ""},
     {"accept-encoding", "gzip, deflate"},
     {"accept-language", ""},
     {"accept-ranges", ""},
     {"accept", ""},
     {"access-control-allow-origin", ""},
     {"age", ""},
     {"allow", ""},
     {"authorization", ""},
     {"cache-control", ""},
     {"content-disposition", ""},
     {"content-encoding", ""},
     {"content-language", ""},
     {"content-length", ""},
     {"content-location", ""},
     {"content-range", ""},
     {"content-type", ""},
     {"cookie", ""},
     {"date", ""},
     {"etag", ""},
     {"expect", ""},
     {"expires", ""},
     {"from", ""},
     {"host", ""},
     {"if-match", ""},
     {"if-modified-since", ""},
     {"if-none-match", ""},
     {"if-range", ""},
     {"if-unmodified-since", ""},
     {"last-modified", ""},
     {"link", ""},
     {"location", ""},
     {"max-forwards", ""},
     {"proxy-authenticate", ""},
     {"proxy-authorization", ""},
     {"range", ""},
     {"referer", ""},
     {"refresh", ""},
     {"retry-after", ""},
     {"server", ""},
     {"set-cookie", ""},
     {"strict-transport-security", ""},
     {"transfer-encoding", ""},
     {"user-agent", ""},
     {"vary", ""},
     {"via", ""},
     {"www-authenticate", ""},
     }
};

// The symbols ordered by code length then by code: each length's codes then form one range.
struct HuffmanSymbol {
    std::uint32_t code;
    int           length;
    int           symbol;
};

const std::vector<HuffmanSymbol>& huffmanByLength() {
    static const std::vector<HuffmanSymbol> symbols = [] {
        std::vector<HuffmanSymbol> sorted;
        for (int symbol = 0; symbol < 257; ++symbol) {
            const auto [code, length] = huffmanCodes[static_cast<std::size_t>(symbol)];
            sorted.push_back({code, length, symbol});
        }
        std::ranges::sort(sorted, [](const HuffmanSymbol& a, const HuffmanSymbol& b) {
            return a.length != b.length ? a.length < b.length : a.code < b.code;
        });
        return sorted;
    }();
    return symbols;
}

}  // namespace cppmcache

export namespace cppmcache {

struct HeaderField {
    std::string name;
    std::string value;
};

// Decodes a Huffman-coded string (RFC 7541 §5.2). Nothing if it is malformed: a code that is not
// in the table, the EOS symbol, or padding longer than 7 bits or not made of ones.
std::optional<std::string> huffmanDecode(std::string_view input) {
    const auto&   symbols = huffmanByLength();
    std::string   output;
    std::uint32_t code   = 0;
    int           length = 0;
    for (const char byte : input) {
        for (int bit = 7; bit >= 0; --bit) {
            code = (code << 1) | ((static_cast<unsigned char>(byte) >> bit) & 1U);
            ++length;
            if (length > 30) {
                return std::nullopt;
            }
            const auto first = std::ranges::lower_bound(symbols, std::pair{length, code}, {}, [](const HuffmanSymbol& s) {
                return std::pair{s.length, s.code};
            });
            if (first != symbols.end() && first->length == length && first->code == code) {
                if (first->symbol == 256) {
                    return std::nullopt;
                }
                output.push_back(static_cast<char>(first->symbol));
                code   = 0;
                length = 0;
            }
        }
    }
    // The padding is the most significant bits of EOS: up to seven ones.
    if (length > 7 || code != (std::uint32_t{1} << length) - 1) {
        return std::nullopt;
    }
    return output;
}

// Encodes `value` as an HPACK integer whose first byte keeps the bits of `flags` above a
// `prefix`-bit prefix (RFC 7541 §5.1).
void hpackInteger(std::string& output, std::uint64_t value, int prefix, std::uint8_t flags) {
    const std::uint64_t limit = (std::uint64_t{1} << prefix) - 1;
    if (value < limit) {
        output.push_back(static_cast<char>(flags | static_cast<std::uint8_t>(value)));
        return;
    }
    output.push_back(static_cast<char>(flags | static_cast<std::uint8_t>(limit)));
    value -= limit;
    while (value >= 0x80) {
        output.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    output.push_back(static_cast<char>(value));
}

// Encodes a header block: each field a literal never added to the peer's table, names and values
// as plain strings. A field whose name is `authorization` is marked never-indexed, so that no
// intermediary stores it in a table either (RFC 7541 §7.1.3).
std::string hpackEncode(std::span<const HeaderField> fields) {
    std::string output;
    for (const auto& field : fields) {
        hpackInteger(output, 0, 4, field.name == "authorization" ? 0x10 : 0x00);
        hpackInteger(output, field.name.size(), 7, 0x00);
        output += field.name;
        hpackInteger(output, field.value.size(), 7, 0x00);
        output += field.value;
    }
    return output;
}

// Decoder of the header blocks of one connection: it keeps the dynamic table between blocks.
class HpackDecoder {
public:
    // `maxTableSize`: SETTINGS_HEADER_TABLE_SIZE as this side advertised it (4096 by default).
    explicit HpackDecoder(std::size_t maxTableSize = 4096) : limit_(maxTableSize), capacity_(maxTableSize) {}

    // The fields of a complete header block, or nothing on a compression error, which ends the
    // connection (RFC 7540 §4.3).
    std::optional<std::vector<HeaderField>> decode(std::string_view block) {
        std::vector<HeaderField> fields;
        std::size_t              position  = 0;
        bool                     fieldSeen = false;
        while (position < block.size()) {
            const auto first = static_cast<std::uint8_t>(block[position]);
            if ((first & 0x80) != 0) {
                // Indexed header field.
                const auto index = integer(block, position, 7);
                const auto entry = index ? lookup(*index) : nullptr;
                if (entry == nullptr) {
                    return std::nullopt;
                }
                fields.push_back(*entry);
                fieldSeen = true;
            } else if ((first & 0xE0) == 0x20) {
                // Dynamic table size update, allowed only at the start of a block.
                const auto size = integer(block, position, 5);
                if (!size || *size > limit_ || fieldSeen) {
                    return std::nullopt;
                }
                capacity_ = static_cast<std::size_t>(*size);
                evict(0);
            } else {
                // Literal: with incremental indexing (01), without indexing (0000) or never indexed (0001).
                const bool indexed = (first & 0xC0) == 0x40;
                const auto index   = integer(block, position, indexed ? 6 : 4);
                if (!index) {
                    return std::nullopt;
                }
                HeaderField field;
                if (*index != 0) {
                    const auto entry = lookup(*index);
                    if (entry == nullptr) {
                        return std::nullopt;
                    }
                    field.name = entry->name;
                } else {
                    auto name = literal(block, position);
                    if (!name) {
                        return std::nullopt;
                    }
                    field.name = std::move(*name);
                }
                auto value = literal(block, position);
                if (!value) {
                    return std::nullopt;
                }
                field.value = std::move(*value);
                if (indexed) {
                    insert(field);
                }
                fields.push_back(std::move(field));
                fieldSeen = true;
            }
        }
        return fields;
    }

private:
    static std::size_t entrySize(const HeaderField& field) {
        return field.name.size() + field.value.size() + 32;
    }

    // An integer with an N-bit prefix, or nothing if it is truncated or does not fit.
    static std::optional<std::uint64_t> integer(std::string_view block, std::size_t& position, int prefix) {
        if (position >= block.size()) {
            return std::nullopt;
        }
        const std::uint64_t limit = (std::uint64_t{1} << prefix) - 1;
        std::uint64_t       value = static_cast<std::uint8_t>(block[position++]) & limit;
        if (value < limit) {
            return value;
        }
        for (int shift = 0; shift <= 56; shift += 7) {
            if (position >= block.size()) {
                return std::nullopt;
            }
            const auto byte = static_cast<std::uint8_t>(block[position++]);
            value          += static_cast<std::uint64_t>(byte & 0x7F) << shift;
            if ((byte & 0x80) == 0) {
                return value;
            }
        }
        return std::nullopt;
    }

    static std::optional<std::string> literal(std::string_view block, std::size_t& position) {
        if (position >= block.size()) {
            return std::nullopt;
        }
        const bool huffman = (static_cast<std::uint8_t>(block[position]) & 0x80) != 0;
        const auto length  = integer(block, position, 7);
        if (!length || *length > block.size() - position) {
            return std::nullopt;
        }
        const auto bytes = block.substr(position, static_cast<std::size_t>(*length));
        position        += static_cast<std::size_t>(*length);
        if (huffman) {
            return huffmanDecode(bytes);
        }
        return std::string{bytes};
    }

    // Index 1 to 61: the static table; above: the dynamic table, newest first.
    const HeaderField* lookup(std::uint64_t index) {
        if (index == 0) {
            return nullptr;
        }
        if (index <= staticTable.size()) {
            const auto& [name, value] = staticTable[static_cast<std::size_t>(index - 1)];
            scratch_                  = {std::string{name}, std::string{value}};
            return &scratch_;
        }
        const auto dynamic = index - staticTable.size() - 1;
        return dynamic < table_.size() ? &table_[static_cast<std::size_t>(dynamic)] : nullptr;
    }

    void insert(const HeaderField& field) {
        const auto size = entrySize(field);
        if (size > capacity_) {
            // An entry larger than the table empties it and is not added (RFC 7541 §4.4).
            table_.clear();
            size_ = 0;
            return;
        }
        evict(size);
        table_.push_front(field);
        size_ += size;
    }

    // Evicts the oldest entries until `room` more bytes fit.
    void evict(std::size_t room) {
        while (!table_.empty() && size_ + room > capacity_) {
            size_ -= entrySize(table_.back());
            table_.pop_back();
        }
    }

    std::size_t             limit_;     // the largest size the peer may ask for
    std::size_t             capacity_;  // the size the peer chose
    std::size_t             size_ = 0;
    std::deque<HeaderField> table_;
    HeaderField             scratch_;
};

}  // namespace cppmcache
