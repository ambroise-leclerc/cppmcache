// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file HashSpec.cpp
 * @brief Scenarios for the cppmcache.hash module.
 */
import std;
import speclab;
import cppmcache.hash;

namespace {

using namespace cppmcache;
using speclab::core::Assertions;
using speclab::core::Checks;

const speclab::Register publishedVectors{
    "SHA-256: published test vectors",
    "unit,hash",
    [] {
        return speclab::Test("HASH-001")
            .Then("the digests are the NIST ones",
                  [] {
                      Checks checks;
                      checks.expect(digestOf("").hash == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "empty message");
                      checks.expect(digestOf("abc").hash == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "abc");
                      checks.expect(digestOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq").hash
                                        == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
                                    "message spanning two blocks");
                      checks.expect(digestOf("abc").size == 3, "the size accompanies the hash");
                      checks.raise();
                  })
            .Execute();
    }};

struct Chunked {
    Sha256      hasher;
    std::string hex;
};

const speclab::Register irregularChunks{"SHA-256: one million 'a' supplied in irregular chunks", "unit,hash", [] {
                                            return speclab::Test<Chunked>("HASH-002")
                                                .When("the message arrives in chunks of 977 bytes",
                                                      [](Chunked& state) {
                                                          const std::string chunk(977, 'a');
                                                          std::size_t       remaining = 1'000'000;
                                                          while (remaining > 0) {
                                                              const std::size_t take = std::min(remaining, chunk.size());
                                                              state.hasher.update(std::string_view{chunk}.substr(0, take));
                                                              remaining -= take;
                                                          }
                                                          state.hex = state.hasher.finishHex();
                                                      })
                                                .Then("the digest is that of the whole message",
                                                      [](const Chunked& state) {
                                                          Assertions::assertEqual("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
                                                                                  state.hex);
                                                      })
                                                .Execute();
                                        }};

const speclab::Register fieldBoundaries{"KeyHasher: the split into fields matters", "unit,hash", [] {
                                            return speclab::Test("HASH-003")
                                                .Then("two splits of the same text give two keys",
                                                      [] {
                                                          const std::string joined = KeyHasher{}.field("ab").field("c").finishHex();
                                                          const std::string split  = KeyHasher{}.field("a").field("bc").finishHex();
                                                          Assertions::assertTrue(joined != split, "'ab|c' and 'a|bc' must differ");
                                                      })
                                                .Execute();
                                        }};

// The processor's SHA instructions, where this build uses them, must give the digests of the
// portable implementation: every length around the block boundaries, then in irregular chunks.
const speclab::Register acceleratedAgrees{
    "SHA-256: the accelerated and the portable implementations agree",
    "unit,hash",
    [] {
        return speclab::Test("HASH-004")
            .Then("every length up to five blocks, whole or in chunks, gives the same digest",
                  [] {
                      std::mt19937 random{42};
                      std::string  message(320 + 4096, '\0');
                      for (auto& byte : message) {
                          byte = static_cast<char>(random());
                      }
                      Checks checks;
                      for (std::size_t length = 0; length <= message.size(); length += length < 320 ? 1 : 512) {
                          const std::string_view part      = std::string_view{message}.substr(0, length);
                          const std::string      reference = Sha256::portable().update(part).finishHex();
                          checks.expect(Sha256{}.update(part).finishHex() == reference, std::format("{} bytes at once", length));
                          Sha256 chunked;
                          for (std::size_t offset = 0; offset < length; offset += 67) {
                              chunked.update(part.substr(offset, 67));
                          }
                          checks.expect(chunked.finishHex() == reference, std::format("{} bytes in chunks of 67", length));
                      }
                      checks.expect(Sha256::portable().update("abc").finishHex() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                                    "the portable implementation on a published vector");
                      checks.raise();
                  })
            .Execute();
    }};

}  // namespace
