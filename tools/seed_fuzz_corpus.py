#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""Writes the seed corpus of the libFuzzer targets of fuzz/.

The inputs come from what the tests already feed the decoders: the examples of RFC 7541, responses
as bazel-remote and Buildbarn send them, the messages of the Remote Execution API, a dependency file
and a module map as GCC writes them. Run it again after a change to a format; the corpus that is
committed is what it wrote, and the fuzzers grow their own copy elsewhere.

    tools/seed_fuzz_corpus.py [--gcm FILE] [--manifest FILE] [--output fuzz/corpus]
"""

import argparse
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def varint(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def field(number, wire, payload):
    key = varint(number << 3 | wire)
    if wire == 0:
        return key + varint(payload)
    return key + varint(len(payload)) + payload


def digest(text, size):
    return field(1, 2, text.encode()) + field(2, 0, size)


def frame(kind, flags, stream, payload):
    return len(payload).to_bytes(3, "big") + bytes([kind, flags]) + stream.to_bytes(4, "big") + payload


def literal(name, value):
    # Literal header field without indexing, new name, no Huffman code.
    return b"\x00" + bytes([len(name)]) + name.encode() + bytes([len(value)]) + value.encode()


def write(directory, name, content):
    directory.mkdir(parents=True, exist_ok=True)
    (directory / name).write_bytes(content if isinstance(content, bytes) else content.encode())


def hpack(output):
    spec = (ROOT / "tests/spec/HpackSpec.cpp").read_text()
    for number, hexa in enumerate(re.findall(r'"((?:[0-9a-f]{2})+)"', spec)):
        write(output / "hpack", f"rfc7541-{number:02}", bytes.fromhex(hexa))
    # A dynamic table size update, then a field added to the table, then one that refers to it.
    write(output / "hpack", "table-update", bytes.fromhex("3fe11f") + bytes.fromhex("400161016200") + b"\xbe")


def http1(output):
    responses = {
        "length": b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello",
        "chunked": b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n",
        "chunk-trailer": b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3;x=y\r\nabc\r\n0\r\nX-Sum: 1\r\n\r\n",
        "until-close": b"HTTP/1.0 200 OK\r\nConnection: close\r\n\r\nbody until the end",
        "zstd": b"HTTP/1.1 200 OK\r\nContent-Encoding: zstd\r\nContent-Length: 3\r\n\r\n\x28\xb5\x2f",
        "not-found": b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n",
        "pipelined": b"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nAHTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nB",
        "head": b"HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\n",
    }
    for name, response in responses.items():
        write(output / "http1", name, bytes([0x06]) + response)  # an even first byte: not a HEAD
    write(output / "http1", "head-flag", bytes([0x01]) + responses["head"])
    write(output / "http1", "url", bytes([0x00]) + b"https://cache.example.com:8443/instance")


def http2(output):
    settings = frame(4, 0, 0, struct.pack(">HI", 4, 65535) + struct.pack(">HI", 5, 16384))
    headers_ok = frame(1, 4, 1, b"\x88" + literal("content-type", "application/grpc"))
    message = b"\x00" + (7).to_bytes(4, "big") + b"\x0a\x05hello"[:7].ljust(7, b"\x00")
    data = frame(0, 0, 1, message)
    trailers = frame(1, 5, 1, literal("grpc-status", "0"))
    write(output / "http2", "unary", settings + frame(4, 1, 0, b"") + headers_ok + data + trailers)
    write(output / "http2", "split-headers", settings + frame(1, 0, 1, b"\x88") + frame(9, 4, 1, literal("grpc-status", "5")))
    write(output / "http2", "ping-window", frame(6, 0, 0, b"12345678") + frame(8, 0, 0, (1000).to_bytes(4, "big")) + settings)
    write(output / "http2", "goaway", frame(7, 0, 0, b"\x00" * 8))
    write(output / "http2", "padded-data", settings + headers_ok + frame(0, 8, 1, b"\x03" + message + b"\x00\x00\x00") + trailers)
    write(output / "http2", "rst", settings + frame(3, 0, 1, (8).to_bytes(4, "big")))


def proto(output):
    directory = field(1, 2, digest("ab" * 32, 123))
    action_result = field(2, 2, field(1, 2, b"out/api.o") + field(2, 2, digest("cd" * 32, 40)) + field(3, 0, 1))
    action_result += field(3, 0, 0) + field(5, 2, digest("ef" * 32, 9)) + field(7, 2, digest("12" * 32, 5))
    write(output / "proto", "digest", digest("ab" * 32, 123))
    write(output / "proto", "action-result", action_result)
    write(output / "proto", "directory", directory)
    write(output / "proto", "fixed-widths", field(1, 1, b"\x00" * 8) + field(2, 5, b"\x00" * 4))
    write(output / "proto", "long-varint", b"\x08" + b"\xff" * 9 + b"\x01")


def json(output):
    samples = {
        "msvc-report": '{"Version":"1.2","Data":{"Source":"a.cpp","ProvidedModule":"m","Includes":["x.h"],"ImportedModules":[{"Name":"std","BMI":"std.ifc"}]}}',
        "nested": '{"a":[1,2.5e-3,-0,true,false,null,"s\\u00e9\\n"],"b":{"c":{}}}',
        "bom": "﻿[]",
        "deep": "[" * 70 + "]" * 70,
        "strings": '"\\ud83d\\ude00 \\uD800 \\\\ \\/ \\""',
    }
    for name, sample in samples.items():
        write(output / "json", name, sample)


def scanner(output):
    samples = {
        "has-include": '#if __has_include(<optional>) && __has_include("local.h")\n#endif\n',
        "next": "#if __has_include_next(<limits.h>)\n#endif\n",
        "computed": "#define HAS(h) __has_include(h)\n#if HAS(<x>)\n#endif\n",
        "ifdef": "#ifdef __has_include\n#endif\n#if defined(__has_include)\n#endif\n",
        "time": 'const char* d = __DATE__; // __TIME__\nconst char* s = "__TIMESTAMP__";\n',
        "splice": "#if __has_\\\ninclude(<a>)\n#endif\n",
        "raw": 'auto r = R"x(__has_include(<no>))x";\n',
        "paste": "#define P(a, b) a##b\nP(__DA, TE__)\n",
        "paste-chain": "#define MANY(a) " + "a ## " * 64 + "zz\n",
        "unterminated": "#if __has_include(<a",
    }
    for name, sample in samples.items():
        write(output / "scanner", name, sample)


def driver(output):
    samples = {
        "depfile": "out/main.o: main.cpp \\\n /usr/include/stdio.h \\\n dir\\ with\\ space/x.h\n",
        "depfile-modules": "out/main.o: main.cpp out/api.gcm\nout/main.o: | out/api.gcm\nCXX_IMPORTS += api\n.PHONY: out/main.o\n",
        "modmap": "$root /build\napi out/api.gcm\n<vector> /cache/vector.gcm\n",
        "module-file-info": "Module file: api.pcm\n  Input file: /src/api.cppm\n  Input file: /usr/include/c++/v1/vector [System]\n  Imports: std.pcm\n",
        "search-path": '#include "..." search starts here:\n#include <...> search starts here:\n /usr/include/c++/16\n /usr/include\nEnd of search list.\n',
        "native": '"/usr/lib/gcc/cc1plus" "-march=znver2" "-mtune=znver2" "--param" "l1-cache-size=32"\n"-target-cpu" "znver2" "-target-feature" "+avx2"\n',
    }
    for name, sample in samples.items():
        write(output / "driver", name, sample)


def zstd(output):
    tool = shutil.which("zstd")
    if tool is None:
        print("zstd is not installed: the corpus of the zstd target is left as it is", file=sys.stderr)
        return
    for name, content in {"text": b"hello cppmcache " * 200, "empty": b"", "zeros": bytes(100000)}.items():
        packed = subprocess.run([tool, "-q", "-c"], input=content, capture_output=True, check=True).stdout
        write(output / "zstd", name, packed)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "fuzz/corpus")
    parser.add_argument("--gcm", type=Path, help="a BMI written by GCC, for the target of the ELF reader")
    parser.add_argument("--manifest", type=Path, help="a manifest from a cache directory (manifest/<xx>/<key>)")
    arguments = parser.parse_args()
    for step in (hpack, http1, http2, proto, json, scanner, driver, zstd):
        step(arguments.output)
    if arguments.gcm:
        write(arguments.output / "bmi", "api.gcm", arguments.gcm.read_bytes())
        write(arguments.output / "bmi", "truncated", arguments.gcm.read_bytes()[:200])
    if arguments.manifest:
        write(arguments.output / "manifest", "entry", arguments.manifest.read_bytes())


if __name__ == "__main__":
    main()
