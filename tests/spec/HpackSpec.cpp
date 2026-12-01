// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file HpackSpec.cpp
 * @brief Scenarios for HPACK: the examples of RFC 7541, Appendix C, and malformed blocks.
 */
import std;
import speclab;
import cppmcache.hpack;

namespace {

using namespace cppmcache;
using speclab::core::Checks;

std::string fromHex(std::string_view hex) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        unsigned value = 0;
        std::from_chars(hex.data() + i, hex.data() + i + 2, value, 16);
        bytes.push_back(static_cast<char>(value));
    }
    return bytes;
}

struct Example {
    std::string_view                                           hex;
    std::vector<std::pair<std::string_view, std::string_view>> fields;
};

// Decodes the blocks of one section in order, with one decoder: the later ones refer to entries
// that the earlier ones added to the dynamic table.
bool decodesInOrder(std::size_t tableSize, const std::vector<Example>& examples) {
    HpackDecoder decoder{tableSize};
    for (const auto& example : examples) {
        const auto fields = decoder.decode(fromHex(example.hex));
        if (!fields || fields->size() != example.fields.size()) {
            return false;
        }
        for (std::size_t i = 0; i < fields->size(); ++i) {
            if ((*fields)[i].name != example.fields[i].first || (*fields)[i].value != example.fields[i].second) {
                return false;
            }
        }
    }
    return true;
}

// RFC 7541, C.3: requests without Huffman coding.
const std::vector<Example> section3{
    {                  "828684410f7777772e6578616d706c652e636f6d",{{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}}                                               },
    {                              "828684be58086e6f2d6361636865",
     {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}, {"cache-control", "no-cache"}}            },
    {"828785bf400a637573746f6d2d6b65790c637573746f6d2d76616c7565",
     {{":method", "GET"}, {":scheme", "https"}, {":path", "/index.html"}, {":authority", "www.example.com"}, {"custom-key", "custom-value"}}},
};

// RFC 7541, C.4: requests with Huffman coding.
const std::vector<Example> section4{
    {              "828684418cf1e3c2e5f23a6ba0ab90f4ff",{{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}}                                                        },
    {                        "828684be5886a8eb10649cbf", {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "www.example.com"}, {"cache-control", "no-cache"}}},
    {"828785bf408825a849e95ba97d7f8925a849e95bb8e8b4bf",
     {{":method", "GET"}, {":scheme", "https"}, {":path", "/index.html"}, {":authority", "www.example.com"}, {"custom-key", "custom-value"}}                                        },
};

// RFC 7541, C.5: responses without Huffman coding, a 256-byte table that evicts.
const std::vector<Example> section5{
    {"4803333032580770726976617465611d4d6f6e2c203231204f637420323031332032303a31333a323120474d546e1768747470733a2f2f7777772e6578616d706c652e636f6d",
     {{":status", "302"}, {"cache-control", "private"}, {"date", "Mon, 21 Oct 2013 20:13:21 GMT"}, {"location", "https://www.example.com"}}                                                                                },
    {                                                                                                                            "4803333037c1c0bf",
     {{":status", "307"}, {"cache-control", "private"}, {"date", "Mon, 21 Oct 2013 20:13:21 GMT"}, {"location", "https://www.example.com"}}                                                                                },
    {                                                                                            "88c1611d4d6f6e2c203231204f637420323031332032303a31333a323220474d54c05a04677a69707738666f6f3d4153444a4b48514b425a584f5157454f50495541585157454f49553b206d6"
                                                                                            "1782d6167653d333630303b2076657273696f6e3d31", {{":status", "200"},
 {"cache-control", "private"},
 {"date", "Mon, 21 Oct 2013 20:13:22 GMT"},
 {"location", "https://www.example.com"},
 {"content-encoding", "gzip"},
 {"set-cookie", "foo=ASDJKHQKBZXOQWEOPIUAXQWEOIU; max-age=3600; version=1"}}},
};

// RFC 7541, C.6: responses with Huffman coding, a 256-byte table that evicts.
const std::vector<Example> section6{
    {"488264025885aec3771a4b6196d07abe941054d444a8200595040b8166e082a62d1bff6e919d29ad171863c78f0b97c8e9ae82ae43d3",
     {{":status", "302"}, {"cache-control", "private"}, {"date", "Mon, 21 Oct 2013 20:13:21 GMT"}, {"location", "https://www.example.com"}}                                                },
    {                                                                                            "4883640effc1c0bf",
     {{":status", "307"}, {"cache-control", "private"}, {"date", "Mon, 21 Oct 2013 20:13:21 GMT"}, {"location", "https://www.example.com"}}                                                },
    {                                                                                                  "88c16196d07abe941054d444a8200595040b8166e084a62d1bffc05a839bd9ab77ad94e7821dd7f2e6c7b335dfdfcd5b3960d5af27087f3672c1ab270fb5291f9587316065c003ed4ee5b1063"
                                                                                                  "d5007", {{":status", "200"},
 {"cache-control", "private"},
 {"date", "Mon, 21 Oct 2013 20:13:22 GMT"},
 {"location", "https://www.example.com"},
 {"content-encoding", "gzip"},
 {"set-cookie", "foo=ASDJKHQKBZXOQWEOPIUAXQWEOIU; max-age=3600; version=1"}}},
};

const speclab::Register rfcExamples{"HPACK: the examples of RFC 7541", "unit,grpc", [] {
                                        return speclab::Test("HPACK-001")
                                            .Then(
                                                "the header blocks of Appendix C decode to their header lists, the dynamic table carried from one to the next",
                                                [] {
                                                    Checks checks;
                                                    checks.expect(decodesInOrder(4096, section3), "C.3, requests without Huffman coding");
                                                    checks.expect(decodesInOrder(4096, section4), "C.4, requests with Huffman coding");
                                                    checks.expect(decodesInOrder(256, section5), "C.5, responses, entries evicted");
                                                    checks.expect(decodesInOrder(256, section6), "C.6, responses with Huffman coding, entries evicted");
                                                    checks.raise();
                                                })
                                            .Execute();
                                    }};

const speclab::Register encoding{"HPACK: encoding", "unit,grpc", [] {
                                     return speclab::Test("HPACK-002")
                                         .Then("what the encoder writes, a decoder reads back; integers use their prefix and continuation bytes",
                                               [] {
                                                   const std::vector<HeaderField> fields{
                                                       {":path", "/build.bazel.remote.execution.v2.ActionCache/GetActionResult"},
                                                       {"authorization", "Bearer secret"},
                                                       {"x-long", std::string(300, 'v')}
                                                   };
                                                   HpackDecoder decoder;
                                                   const auto   decoded = decoder.decode(hpackEncode(fields));
                                                   std::string  ten;
                                                   hpackInteger(ten, 10, 5, 0);
                                                   std::string large;
                                                   hpackInteger(large, 1337, 5, 0);
                                                   Checks checks;
                                                   checks.expect(decoded && decoded->size() == 3 && (*decoded)[0].value == fields[0].value
                                                                     && (*decoded)[2].value == fields[2].value,
                                                                 "round trip, a value longer than the 7-bit prefix");
                                                   checks.expect(hpackEncode(std::span{fields}.subspan(1, 1)).front() == '\x10',
                                                                 "authorization is never indexed");
                                                   checks.expect(ten == "\x0a", "RFC 7541 C.1.1: 10 on a 5-bit prefix");
                                                   checks.expect(large == "\x1f\x9a\x0a", "RFC 7541 C.1.2: 1337 on a 5-bit prefix");
                                                   checks.raise();
                                               })
                                         .Execute();
                                 }};

const speclab::Register malformed{"HPACK: malformed blocks", "unit,grpc", [] {
                                      return speclab::Test("HPACK-003")
                                          .Then("an index out of the tables, a truncated literal, bad Huffman padding or a late size update are errors",
                                                [] {
                                                    Checks checks;
                                                    checks.expect(!HpackDecoder{}.decode(fromHex("be")), "index 62 with an empty dynamic table");
                                                    checks.expect(!HpackDecoder{}.decode(fromHex("80")), "index 0");
                                                    checks.expect(!HpackDecoder{}.decode(fromHex("400a637573746f6d")), "a name shorter than its length");
                                                    checks.expect(!huffmanDecode(fromHex("00")), "padding of zeros");
                                                    checks.expect(!huffmanDecode(fromHex("ffffffff")), "the EOS symbol, or padding longer than 7 bits");
                                                    checks.expect(huffmanDecode(fromHex("f1e3c2e5f23a6ba0ab90f4ff")) == "www.example.com", "RFC 7541 C.4.1");
                                                    checks.expect(!HpackDecoder{}.decode(fromHex("8220")), "a table size update after a field");
                                                    checks.expect(!HpackDecoder{256}.decode(fromHex("3fe201")), "a table size update above the limit");
                                                    checks.raise();
                                                })
                                          .Execute();
                                  }};

}  // namespace
