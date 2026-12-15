# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Ambroise Leclerc
"""A minimal gRPC server of the Remote Execution API, for the tests of the remote cache.

It keeps the CAS and the action cache in memory and implements what cppmcache calls:
ActionCache.GetActionResult and UpdateActionResult, ContentAddressableStorage.FindMissingBlobs,
BatchReadBlobs and BatchUpdateBlobs, and ByteStream.Read and Write. It speaks HTTP/2 with prior
knowledge (grpc://) or with ALPN h2 over TLS (grpcs://), by hand and with the standard library only,
so that it runs wherever the tests do: bazel-remote runs in CI on Linux only.

Unlike bazel-remote, it can be told to refuse a batch whose blobs add up to more than a limit, with
the status that servers use for it (INVALID_ARGUMENT or RESOURCE_EXHAUSTED): the client must then
move those blobs to ByteStream, which no real server of the tests does. It counts the calls it
serves, per method.

It understands the requests of cppmcache's client only: header fields must be literals without
Huffman coding, which is how that client writes them.
"""

from __future__ import annotations

import hashlib
import socket
import socketserver
import ssl
import struct
import threading

PREFACE = b"PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"

DATA, HEADERS, RST_STREAM, SETTINGS, PING, GOAWAY, WINDOW_UPDATE, CONTINUATION = 0, 1, 3, 4, 6, 7, 8, 9
END_STREAM, ACK, END_HEADERS, PADDED, PRIORITY = 0x1, 0x1, 0x4, 0x8, 0x20

LARGEST_WINDOW = 0x7FFF_FFFF
FRAME_SIZE = 16_384  # what a client that never sent SETTINGS_MAX_FRAME_SIZE accepts
MESSAGE_SIZE = 256 * 1024  # the size of the messages of a ByteStream.Read response

OK, INVALID_ARGUMENT, NOT_FOUND, PERMISSION_DENIED, RESOURCE_EXHAUSTED, UNIMPLEMENTED, UNAUTHENTICATED = 0, 3, 5, 7, 8, 12, 16

CAS = "/build.bazel.remote.execution.v2.ContentAddressableStorage/"
AC = "/build.bazel.remote.execution.v2.ActionCache/"
BYTESTREAM = "/google.bytestream.ByteStream/"


class ProtocolError(Exception):
    pass


def read_varint(data: bytes, position: int) -> tuple[int, int]:
    value = 0
    shift = 0
    while True:
        if position >= len(data):
            raise ProtocolError("truncated varint")
        byte = data[position]
        position += 1
        value |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, position
        shift += 7


def write_varint(value: int) -> bytes:
    output = bytearray()
    while value > 0x7F:
        output.append((value & 0x7F) | 0x80)
        value >>= 7
    output.append(value)
    return bytes(output)


def parse_message(data: bytes) -> list[tuple[int, int, int | bytes]]:
    """The fields of a protobuf message: (number, wire type, varint or bytes)."""
    fields: list[tuple[int, int, int | bytes]] = []
    position = 0
    while position < len(data):
        tag, position = read_varint(data, position)
        number, wire = tag >> 3, tag & 7
        if wire == 0:
            value, position = read_varint(data, position)
            fields.append((number, wire, value))
        elif wire == 2:
            length, position = read_varint(data, position)
            if position + length > len(data):
                raise ProtocolError("truncated field")
            fields.append((number, wire, data[position : position + length]))
            position += length
        else:
            raise ProtocolError(f"unsupported wire type {wire}")
    return fields


def blobs(data: bytes, number: int) -> list[bytes]:
    return [value for n, wire, value in parse_message(data) if n == number and wire == 2]  # type: ignore[misc]


def first(data: bytes, number: int, default: int | bytes = b"") -> int | bytes:
    for n, _, value in parse_message(data):
        if n == number:
            return value
    return default


def field(number: int, value: int | bytes) -> bytes:
    if isinstance(value, int):
        return write_varint(number << 3) + write_varint(value)
    return write_varint(number << 3 | 2) + write_varint(len(value)) + value


def digest(hash_: str, size: int) -> bytes:
    return field(1, hash_.encode()) + field(2, size)


def digest_of(message: bytes) -> tuple[str, int]:
    return bytes(first(message, 1)).decode(), int(first(message, 2, 0))  # type: ignore[arg-type]


def status(code: int, message: str = "") -> bytes:
    return (field(1, code) if code else b"") + (field(2, message.encode()) if message else b"")


def grpc_frame(messages: list[bytes]) -> bytes:
    return b"".join(b"\0" + struct.pack(">I", len(m)) + m for m in messages)


def grpc_unframe(body: bytes) -> list[bytes]:
    messages = []
    position = 0
    while position < len(body):
        if len(body) - position < 5 or body[position] != 0:
            raise ProtocolError("malformed or compressed gRPC message")
        (length,) = struct.unpack(">I", body[position + 1 : position + 5])
        position += 5
        if position + length > len(body):
            raise ProtocolError("truncated gRPC message")
        messages.append(body[position : position + length])
        position += length
    return messages


def hpack_integer(data: bytes, position: int, prefix: int) -> tuple[int, int]:
    limit = (1 << prefix) - 1
    value = data[position] & limit
    position += 1
    if value < limit:
        return value, position
    shift = 0
    while True:
        byte = data[position]
        position += 1
        value += (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, position
        shift += 7


def hpack_string(data: bytes, position: int) -> tuple[str, int]:
    if data[position] & 0x80:
        raise ProtocolError("Huffman-coded header field: cppmcache does not send any")
    length, position = hpack_integer(data, position, 7)
    return data[position : position + length].decode("latin-1"), position + length


def hpack_decode(block: bytes) -> dict[str, str]:
    """The fields of a header block of literals; a field name is always spelled out."""
    headers: dict[str, str] = {}
    position = 0
    while position < len(block):
        first_byte = block[position]
        if first_byte & 0x20 and not first_byte & 0xC0:  # dynamic table size update
            _, position = hpack_integer(block, position, 5)
            continue
        if first_byte & 0x80 or first_byte & 0x40:
            raise ProtocolError("indexed header field: cppmcache writes literals only")
        index, position = hpack_integer(block, position, 4)
        if index:
            raise ProtocolError("header name by index: cppmcache spells names out")
        name, position = hpack_string(block, position)
        value, position = hpack_string(block, position)
        headers[name] = value
    return headers


def hpack_encode(fields: list[tuple[str, str]]) -> bytes:
    output = bytearray()
    for name, value in fields:
        output.append(0)  # literal without indexing, a new name
        for text in (name, value):
            encoded = text.encode("latin-1")
            if len(encoded) >= 0x80:
                raise ProtocolError("header field too long for this encoder")
            output.append(len(encoded))
            output += encoded
    return bytes(output)


class Store:
    """The CAS and the action cache, shared by the connections of one server."""

    def __init__(self) -> None:
        self.cas: dict[str, bytes] = {}
        self.ac: dict[str, bytes] = {}
        self.calls: dict[str, int] = {}
        self.lock = threading.Lock()

    def count(self, method: str) -> None:
        with self.lock:
            self.calls[method] = self.calls.get(method, 0) + 1


class Refusal(Exception):
    """A call that ends with a gRPC status other than OK."""

    def __init__(self, code: int, message: str = "") -> None:
        super().__init__(message)
        self.code = code
        self.message = message


class Service:
    def __init__(self, store: Store, batch_limit: int | None, batch_refusal: int, authorization: str | None) -> None:
        self.store = store
        self.batch_limit = batch_limit
        self.batch_refusal = batch_refusal
        self.authorization = authorization

    def handle(self, path: str, headers: dict[str, str], requests: list[bytes]) -> list[bytes]:
        """The response messages of a call; raises Refusal for a status other than OK."""
        if self.authorization is not None and headers.get("authorization") != self.authorization:
            raise Refusal(UNAUTHENTICATED, "credentials required")
        service, _, method = path.rpartition("/")
        self.store.count(f"{service.rpartition('.')[2]}.{method}")  # ByteStream.Write, ContentAddressableStorage.FindMissingBlobs...
        if path == AC + "GetActionResult":
            return [self.get_action_result(requests)]
        if path == AC + "UpdateActionResult":
            return [self.update_action_result(requests)]
        if path == CAS + "FindMissingBlobs":
            return [self.find_missing(requests)]
        if path == CAS + "BatchReadBlobs":
            return [self.batch_read(requests)]
        if path == CAS + "BatchUpdateBlobs":
            return [self.batch_update(requests)]
        if path == BYTESTREAM + "Read":
            return self.read(requests)
        if path == BYTESTREAM + "Write":
            return [self.write(requests)]
        raise Refusal(UNIMPLEMENTED, f"{path} is not implemented")

    @staticmethod
    def single(requests: list[bytes]) -> bytes:
        if len(requests) != 1:
            raise Refusal(INVALID_ARGUMENT, "one request message expected")
        return requests[0]

    def get_action_result(self, requests: list[bytes]) -> bytes:
        hash_, _ = digest_of(bytes(first(self.single(requests), 2)))
        with self.store.lock:
            result = self.store.ac.get(hash_)
        if result is None:
            raise Refusal(NOT_FOUND, "action result not found")
        return result

    def update_action_result(self, requests: list[bytes]) -> bytes:
        request = self.single(requests)
        hash_, _ = digest_of(bytes(first(request, 2)))
        result = bytes(first(request, 3))
        with self.store.lock:
            self.store.ac[hash_] = result
        return result

    def find_missing(self, requests: list[bytes]) -> bytes:
        request = self.single(requests)
        missing = b""
        with self.store.lock:
            for message in blobs(request, 2):
                hash_, _ = digest_of(message)
                if hash_ not in self.store.cas:
                    missing += field(2, message)
        return missing

    def check_batch(self, size: int) -> None:
        if self.batch_limit is not None and size > self.batch_limit:
            raise Refusal(self.batch_refusal, f"a batch of {size} bytes is above the limit of {self.batch_limit}")

    def batch_read(self, requests: list[bytes]) -> bytes:
        request = self.single(requests)
        wanted = blobs(request, 2)
        self.check_batch(sum(digest_of(message)[1] for message in wanted))
        response = b""
        with self.store.lock:
            for message in wanted:
                hash_, _ = digest_of(message)
                content = self.store.cas.get(hash_)
                if content is None:
                    entry = field(1, message) + field(3, status(NOT_FOUND, "blob not found"))
                else:
                    entry = field(1, message) + field(2, content)
                response += field(1, entry)
        return response

    def batch_update(self, requests: list[bytes]) -> bytes:
        request = self.single(requests)
        entries = blobs(request, 2)
        self.check_batch(sum(len(bytes(first(entry, 2))) for entry in entries))
        response = b""
        with self.store.lock:
            for entry in entries:
                message = bytes(first(entry, 1))
                hash_, size = digest_of(message)
                data = bytes(first(entry, 2))
                if hashlib.sha256(data).hexdigest() != hash_ or len(data) != size:
                    outcome = status(INVALID_ARGUMENT, "the content does not match its digest")
                else:
                    self.store.cas[hash_] = data
                    outcome = b""
                response += field(1, field(1, message) + field(2, outcome))
        return response

    @staticmethod
    def blob_of(resource: str) -> tuple[str, int]:
        parts = resource.split("/")
        try:
            at = parts.index("blobs")
            return parts[at + 1], int(parts[at + 2])
        except (ValueError, IndexError) as error:
            raise Refusal(INVALID_ARGUMENT, f"unexpected resource name {resource}") from error

    def read(self, requests: list[bytes]) -> list[bytes]:
        hash_, _ = self.blob_of(bytes(first(self.single(requests), 1)).decode())
        with self.store.lock:
            content = self.store.cas.get(hash_)
        if content is None:
            raise Refusal(NOT_FOUND, "blob not found")
        return [field(10, content[at : at + MESSAGE_SIZE]) for at in range(0, len(content), MESSAGE_SIZE)] or [b""]

    def write(self, requests: list[bytes]) -> bytes:
        if not requests:
            raise Refusal(INVALID_ARGUMENT, "no request message")
        hash_, size = self.blob_of(bytes(first(requests[0], 1)).decode())
        data = b"".join(bytes(first(request, 10)) for request in requests)
        if len(data) != size or hashlib.sha256(data).hexdigest() != hash_:
            raise Refusal(INVALID_ARGUMENT, "the content does not match its digest")
        if not int(first(requests[-1], 3, 0)):  # type: ignore[arg-type]
            raise Refusal(INVALID_ARGUMENT, "the write was not finished")
        with self.store.lock:
            self.store.cas[hash_] = data
        return field(1, len(data))


class Connection(socketserver.BaseRequestHandler):
    service: Service
    context: ssl.SSLContext | None = None

    def setup(self) -> None:
        self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.write_lock = threading.Lock()
        self.streams: dict[int, dict] = {}
        self.pending: tuple[int, bytes, int] | None = None  # a header block being continued

    def send_frame(self, kind: int, flags: int, stream: int, payload: bytes = b"") -> None:
        header = struct.pack(">I", len(payload))[1:] + bytes([kind, flags]) + struct.pack(">I", stream & 0x7FFF_FFFF)
        with self.write_lock:
            self.sock.sendall(header + payload)

    def read_exactly(self, size: int) -> bytes:
        data = bytearray()
        while len(data) < size:
            piece = self.sock.recv(size - len(data))
            if not piece:
                raise EOFError
            data += piece
        return bytes(data)

    def handle(self) -> None:
        self.sock = self.request
        try:
            if self.context is not None:
                self.sock = self.context.wrap_socket(self.request, server_side=True)
            if self.read_exactly(len(PREFACE)) != PREFACE:
                return
            settings = struct.pack(">HI", 0x4, LARGEST_WINDOW) + struct.pack(">HI", 0x3, 100)
            self.send_frame(SETTINGS, 0, 0, settings)
            self.send_frame(WINDOW_UPDATE, 0, 0, struct.pack(">I", LARGEST_WINDOW - 65_535))
            while True:
                head = self.read_exactly(9)
                length = int.from_bytes(head[:3], "big")
                kind, flags = head[3], head[4]
                (stream,) = struct.unpack(">I", head[5:9])
                self.dispatch(kind, flags, stream & 0x7FFF_FFFF, self.read_exactly(length))
        except (EOFError, ConnectionError, ssl.SSLError, OSError, ProtocolError):
            pass
        finally:
            try:
                self.sock.close()
            except OSError:
                pass

    def dispatch(self, kind: int, flags: int, stream: int, payload: bytes) -> None:
        if kind == SETTINGS:
            if not flags & ACK:
                self.send_frame(SETTINGS, ACK, 0)
        elif kind == PING:
            if not flags & ACK:
                self.send_frame(PING, ACK, 0, payload)
        elif kind == GOAWAY:
            raise EOFError
        elif kind in (HEADERS, CONTINUATION):
            self.headers_frame(kind, flags, stream, payload)
        elif kind == DATA:
            if flags & PADDED:
                payload = payload[1 : len(payload) - payload[0]]
            call = self.streams.get(stream)
            if call is not None:
                call["body"] += payload
                if flags & END_STREAM:
                    self.complete(stream)
        elif kind == RST_STREAM:
            self.streams.pop(stream, None)

    def headers_frame(self, kind: int, flags: int, stream: int, payload: bytes) -> None:
        if kind == HEADERS:
            if flags & PADDED:
                payload = payload[1 : len(payload) - payload[0]]
            if flags & PRIORITY:
                payload = payload[5:]
            self.pending = (stream, b"", flags)
        if self.pending is None:
            raise ProtocolError("CONTINUATION without HEADERS")
        stream, block, opening = self.pending
        block += payload
        if not flags & END_HEADERS:
            self.pending = (stream, block, opening)
            return
        self.pending = None
        self.streams[stream] = {"headers": hpack_decode(block), "body": b""}
        if opening & END_STREAM:
            self.complete(stream)

    def complete(self, stream: int) -> None:
        call = self.streams.pop(stream)
        headers = call["headers"]
        path = headers.get(":path", "")
        try:
            requests = grpc_unframe(call["body"])
            responses = self.service.handle(path, headers, requests)
        except Refusal as refusal:
            self.respond(stream, [], refusal.code, refusal.message)
        except ProtocolError as error:
            self.respond(stream, [], INVALID_ARGUMENT, str(error))
        else:
            self.respond(stream, responses, OK, "")

    def respond(self, stream: int, messages: list[bytes], code: int, message: str) -> None:
        opening = hpack_encode([(":status", "200"), ("content-type", "application/grpc")])
        trailer_fields = [("grpc-status", str(code))]
        if message:
            trailer_fields.append(("grpc-message", message))
        trailers = hpack_encode(trailer_fields)
        if not messages:
            # Trailers only: the answer of a call that failed before it produced anything.
            self.send_frame(HEADERS, END_HEADERS | END_STREAM, stream, hpack_encode([(":status", "200"), ("content-type", "application/grpc")] + trailer_fields))
            return
        self.send_frame(HEADERS, END_HEADERS, stream, opening)
        body = grpc_frame(messages)
        for at in range(0, len(body), FRAME_SIZE):
            self.send_frame(DATA, 0, stream, body[at : at + FRAME_SIZE])
        self.send_frame(HEADERS, END_HEADERS | END_STREAM, stream, trailers)


class GrpcServer(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True
    request_queue_size = 128

    def __init__(
        self,
        port: int = 0,
        *,
        context: ssl.SSLContext | None = None,
        authorization: str | None = None,
        batch_limit: int | None = None,
        batch_refusal: int = RESOURCE_EXHAUSTED,
    ) -> None:
        self.store = Store()
        service = Service(self.store, batch_limit, batch_refusal, authorization)
        handler = type("BoundConnection", (Connection,), {"service": service, "context": context})
        super().__init__(("127.0.0.1", port), handler)
        if context is not None:
            context.set_alpn_protocols(["h2"])

    @property
    def calls(self) -> dict[str, int]:
        with self.store.lock:
            return dict(self.store.calls)
