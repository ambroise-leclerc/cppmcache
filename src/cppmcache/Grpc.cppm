// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Grpc.cppm
 * @brief A gRPC client over HTTP/2 (RFC 9113), with only what calls to a cache server need.
 *
 * One connection, one call at a time, on the calling thread. The client opens the connection with
 * prior knowledge of HTTP/2 (`grpc://`) or negotiates `h2` with ALPN over TLS (`grpcs://`). It
 * advertises the largest flow-control windows, so that it never has to grant more while
 * receiving, and honours the server's windows and frame size while sending. Server push is
 * refused, priorities are ignored, and a server that ends the connection (GOAWAY) ends the calls.
 */
module;

#include "RemoteTransport.hpp"

export module cppmcache.grpc;

import std;
import cppmcache.hpack;

namespace cppmcache {

enum class FrameType : std::uint8_t {
    data         = 0x0,
    headers      = 0x1,
    priority     = 0x2,
    rstStream    = 0x3,
    settings     = 0x4,
    pushPromise  = 0x5,
    ping         = 0x6,
    goaway       = 0x7,
    windowUpdate = 0x8,
    continuation = 0x9,
};

constexpr std::uint8_t endStream  = 0x1;
constexpr std::uint8_t ack        = 0x1;
constexpr std::uint8_t endHeaders = 0x4;
constexpr std::uint8_t padded     = 0x8;
constexpr std::uint8_t priority   = 0x20;

constexpr std::uint32_t largestWindow = 0x7FFF'FFFF;
constexpr std::uint32_t defaultWindow = 65'535;
constexpr std::size_t   ourFrameSize  = 16'384;  // SETTINGS_MAX_FRAME_SIZE left at its default

struct Frame {
    FrameType     type{};
    std::uint8_t  flags  = 0;
    std::uint32_t stream = 0;
    std::string   payload;
};

std::uint32_t bigEndian32(std::string_view bytes) {
    return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[0])) << 24) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[1])) << 16)
           | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[2])) << 8) | static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[3]));
}

void appendBigEndian(std::string& output, std::uint64_t value, int bytes) {
    for (int shift = 8 * (bytes - 1); shift >= 0; shift -= 8) {
        output.push_back(static_cast<char>((value >> shift) & 0xFF));
    }
}

}  // namespace cppmcache

export namespace cppmcache {

// Frames gRPC messages: a flag byte (0: not compressed), a 32-bit length, the message.
std::string grpcFrame(std::span<const std::string> messages) {
    std::string body;
    for (const auto& message : messages) {
        body.push_back('\0');
        appendBigEndian(body, message.size(), 4);
        body += message;
    }
    return body;
}

// The messages of a gRPC body, or nothing if it is malformed or compressed.
std::optional<std::vector<std::string>> grpcUnframe(std::string_view body) {
    std::vector<std::string> messages;
    while (!body.empty()) {
        if (body.size() < 5 || body[0] != '\0') {
            return std::nullopt;
        }
        const auto length = bigEndian32(body.substr(1, 4));
        if (length > body.size() - 5) {
            return std::nullopt;
        }
        messages.emplace_back(body.substr(5, length));
        body.remove_prefix(5 + static_cast<std::size_t>(length));
    }
    return messages;
}

// gRPC status codes that the cache client tells apart.
struct GrpcStatus {
    static constexpr int ok       = 0;
    static constexpr int notFound = 5;
};

struct GrpcReply {
    // The gRPC status, or -1 when the call did not complete (transport, HTTP/2 or HTTP failure).
    int                      status = -1;
    std::string              message;  // grpc-message, or what went wrong
    std::vector<std::string> responses;
};

class GrpcChannel {
public:
    // `secure`: TLS with ALPN h2; `authorities`: a PEM file of the only roots to trust, empty for the
    // system's. `authorization`: the value of the authorization metadata, empty for none.
    GrpcChannel(std::string   host,
                std::uint16_t port,
                bool          secure,
                std::string   authority,
                int           timeoutMilliseconds,
                std::string   authorization,
                std::string   authorities)
        : host_(std::move(host)),
          port_(port),
          secure_(secure),
          authority_(std::move(authority)),
          timeout_(timeoutMilliseconds),
          authorization_(std::move(authorization)),
          authorities_(std::move(authorities)) {}
    GrpcChannel(const GrpcChannel&)            = delete;
    GrpcChannel& operator=(const GrpcChannel&) = delete;
    ~GrpcChannel() {
        disconnect();
    }

    // Calls `path` (`/package.Service/Method`) with the request messages, which a unary call has
    // exactly one of, and returns the response messages and the status.
    GrpcReply call(std::string_view path, std::span<const std::string> requests) {
        GrpcReply   reply;
        std::string error;
        Stream      stream;
        // A connection kept from an earlier call may have been closed by the server since: the
        // call is made again once on a fresh one. Every call of the cache client may be repeated.
        for (int attempt = 0;; ++attempt) {
            const bool reused = connection_ != nullptr;
            if (!reused && !connect(error)) {
                reply.message = std::move(error);
                return reply;
            }
            stream        = {};
            stream.id     = nextStream_;
            stream.window = peerInitialWindow_;
            nextStream_  += 2;
            if (sendHeaders(stream.id, path, error) && sendBody(stream, grpcFrame(requests), error) && receive(stream, error)) {
                break;
            }
            disconnect();
            if (!reused || attempt > 0) {
                reply.message = std::move(error);
                return reply;
            }
            error.clear();
        }
        if (stream.httpStatus != 200) {
            reply.message = std::format("HTTP status {}", stream.httpStatus);
            return reply;
        }
        if (!stream.grpcStatus) {
            reply.message = "the response has no grpc-status";
            return reply;
        }
        auto messages = grpcUnframe(stream.body);
        if (!messages) {
            reply.message = "malformed or compressed gRPC message";
            return reply;
        }
        reply.status    = *stream.grpcStatus;
        reply.message   = std::move(stream.grpcMessage);
        reply.responses = std::move(*messages);
        return reply;
    }

private:
    struct Stream {
        std::uint32_t      id         = 0;
        std::uint64_t      received   = 0;  // DATA received since the stream's window was last widened
        std::int64_t       window     = 0;  // what the server still accepts on this stream
        bool               ended      = false;
        int                httpStatus = 0;
        std::optional<int> grpcStatus;
        std::string        grpcMessage;
        std::string        body;
    };

    bool connect(std::string& error) {
        std::array<char, 256> detail{};
        connection_ = transport::open(host_.c_str(),
                                      port_,
                                      secure_,
                                      "h2",
                                      authorities_.empty() ? nullptr : authorities_.c_str(),
                                      std::min(timeout_, secure_ ? 5000 : 2000),
                                      detail.data(),
                                      detail.size());
        if (connection_ == nullptr) {
            error = std::format("cannot connect to {}: {}", authority_, detail.data());
            return false;
        }
        inbox_.clear();
        decoder_           = HpackDecoder{};
        sendWindow_        = defaultWindow;
        peerInitialWindow_ = defaultWindow;
        peerFrameSize_     = ourFrameSize;
        nextStream_        = 1;
        received_          = 0;
        // The preface, our settings (no push, the largest stream window), and the largest
        // connection window.
        std::string opening = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
        std::string settings;
        appendBigEndian(settings, 0x2, 2);  // SETTINGS_ENABLE_PUSH
        appendBigEndian(settings, 0, 4);
        appendBigEndian(settings, 0x4, 2);  // SETTINGS_INITIAL_WINDOW_SIZE
        appendBigEndian(settings, largestWindow, 4);
        frame(opening, FrameType::settings, 0, 0, settings);
        std::string increment;
        appendBigEndian(increment, largestWindow - defaultWindow, 4);
        frame(opening, FrameType::windowUpdate, 0, 0, increment);
        if (!send(opening, error)) {
            disconnect();
            return false;
        }
        return true;
    }

    void disconnect() {
        if (connection_ != nullptr) {
            transport::close(connection_);
            connection_ = nullptr;
        }
    }

    static void frame(std::string& output, FrameType type, std::uint8_t flags, std::uint32_t stream, std::string_view payload) {
        appendBigEndian(output, payload.size(), 3);
        output.push_back(static_cast<char>(type));
        output.push_back(static_cast<char>(flags));
        appendBigEndian(output, stream & 0x7FFF'FFFF, 4);
        output += payload;
    }

    bool send(std::string_view bytes, std::string& error) {
        std::array<char, 256> detail{};
        if (!transport::sendAll(connection_, bytes.data(), bytes.size(), timeout_, detail.data(), detail.size())) {
            error = std::format("send: {}", detail.data());
            return false;
        }
        return true;
    }

    bool sendHeaders(std::uint32_t stream, std::string_view path, std::string& error) {
        std::vector<HeaderField> fields{
            {     ":method",                     "POST"},
            {     ":scheme", secure_ ? "https" : "http"},
            {       ":path",          std::string{path}},
            {  ":authority",                 authority_},
            {"content-type",         "application/grpc"},
            {          "te",                 "trailers"},
            {  "user-agent",                "cppmcache"},
        };
        if (!authorization_.empty()) {
            fields.push_back({"authorization", authorization_});
        }
        const std::string block = hpackEncode(fields);
        std::string       output;
        std::size_t       offset = 0;
        do {
            const auto piece = std::string_view{block}.substr(offset, peerFrameSize_);
            offset          += piece.size();
            const bool last  = offset >= block.size();
            frame(output, piece.data() == block.data() ? FrameType::headers : FrameType::continuation, last ? endHeaders : 0, stream, piece);
        } while (offset < block.size());
        return send(output, error);
    }

    // Sends the body in DATA frames within the server's windows, the last one ending the stream.
    // While a window is closed, frames from the server are handled until it opens again.
    bool sendBody(Stream& stream, std::string_view body, std::string& error) {
        std::size_t offset = 0;
        for (;;) {
            if (stream.ended) {
                // The server answered before the end of the request, which it then ignores.
                return true;
            }
            const auto allowed = std::min<std::int64_t>(
                {static_cast<std::int64_t>(body.size() - offset), static_cast<std::int64_t>(peerFrameSize_), sendWindow_, stream.window});
            const bool last = offset + static_cast<std::size_t>(std::max<std::int64_t>(allowed, 0)) == body.size();
            if (allowed > 0 || last) {
                const auto  piece = body.substr(offset, static_cast<std::size_t>(std::max<std::int64_t>(allowed, 0)));
                std::string output;
                frame(output, FrameType::data, last ? endStream : 0, stream.id, piece);
                if (!send(output, error)) {
                    return false;
                }
                offset        += piece.size();
                sendWindow_   -= static_cast<std::int64_t>(piece.size());
                stream.window -= static_cast<std::int64_t>(piece.size());
                if (last) {
                    return true;
                }
                continue;
            }
            Frame incoming;
            if (!readFrame(incoming, error) || !handle(incoming, stream, error)) {
                return false;
            }
        }
    }

    bool receive(Stream& stream, std::string& error) {
        while (!stream.ended) {
            Frame incoming;
            if (!readFrame(incoming, error) || !handle(incoming, stream, error)) {
                return false;
            }
        }
        return true;
    }

    bool readFrame(Frame& result, std::string& error) {
        std::array<char, 256> detail{};
        const auto            need = [&](std::size_t size) {
            while (inbox_.size() < size) {
                const long long received = transport::receiveSome(connection_, buffer_.data(), buffer_.size(), timeout_, detail.data(), detail.size());
                if (received <= 0) {
                    error = received < 0 ? std::format("receive: {}", detail.data()) : "the server closed the connection";
                    return false;
                }
                inbox_.append(buffer_.data(), static_cast<std::size_t>(received));
            }
            return true;
        };
        if (!need(9)) {
            return false;
        }
        const std::size_t length = (static_cast<std::size_t>(static_cast<std::uint8_t>(inbox_[0])) << 16)
                                   | (static_cast<std::size_t>(static_cast<std::uint8_t>(inbox_[1])) << 8) | static_cast<std::uint8_t>(inbox_[2]);
        if (length > ourFrameSize) {
            error = "HTTP/2 frame larger than allowed";
            return false;
        }
        if (!need(9 + length)) {
            return false;
        }
        result.type    = static_cast<FrameType>(inbox_[3]);
        result.flags   = static_cast<std::uint8_t>(inbox_[4]);
        result.stream  = bigEndian32(std::string_view{inbox_}.substr(5, 4)) & 0x7FFF'FFFF;
        result.payload = inbox_.substr(9, length);
        inbox_.erase(0, 9 + length);
        return true;
    }

    // The payload of a DATA or HEADERS frame without its padding (and priority), or nothing.
    static std::optional<std::string_view> content(const Frame& incoming) {
        std::string_view payload = incoming.payload;
        std::size_t      padding = 0;
        if ((incoming.flags & padded) != 0) {
            if (payload.empty()) {
                return std::nullopt;
            }
            padding = static_cast<std::uint8_t>(payload[0]);
            payload.remove_prefix(1);
        }
        if (incoming.type == FrameType::headers && (incoming.flags & priority) != 0) {
            if (payload.size() < 5) {
                return std::nullopt;
            }
            payload.remove_prefix(5);
        }
        if (padding > payload.size()) {
            return std::nullopt;
        }
        payload.remove_suffix(padding);
        return payload;
    }

    bool handle(const Frame& incoming, Stream& stream, std::string& error) {
        switch (incoming.type) {
            case FrameType::settings:
                return settings(incoming, stream, error);
            case FrameType::ping:
                if ((incoming.flags & ack) == 0 && incoming.payload.size() == 8) {
                    std::string output;
                    frame(output, FrameType::ping, ack, 0, incoming.payload);
                    return send(output, error);
                }
                return true;
            case FrameType::windowUpdate: {
                if (incoming.payload.size() != 4) {
                    error = "malformed WINDOW_UPDATE";
                    return false;
                }
                const auto increment = bigEndian32(incoming.payload) & 0x7FFF'FFFF;
                // An increment of zero, or a window beyond 2^31 - 1, is a protocol error (RFC 9113 §6.9).
                std::int64_t* window = incoming.stream == 0 ? &sendWindow_ : incoming.stream == stream.id ? &stream.window : nullptr;
                if (increment == 0 || (window != nullptr && *window + increment > largestWindow)) {
                    error = "invalid WINDOW_UPDATE";
                    return false;
                }
                if (window != nullptr) {
                    *window += increment;
                }
                return true;
            }
            case FrameType::goaway:
                error = "the server ended the connection (GOAWAY)";
                return false;
            case FrameType::pushPromise:
                error = "the server pushed a stream, which was refused";
                return false;
            case FrameType::rstStream:
                if (incoming.stream == stream.id) {
                    error = std::format("the server reset the stream (error {})", incoming.payload.size() == 4 ? bigEndian32(incoming.payload) : 0);
                    return false;
                }
                return true;
            case FrameType::data:
                if (incoming.stream == stream.id) {
                    const auto payload = content(incoming);
                    if (!payload) {
                        error = "malformed DATA frame";
                        return false;
                    }
                    stream.body     += *payload;
                    stream.ended     = (incoming.flags & endStream) != 0;
                    stream.received += incoming.payload.size();
                }
                // The whole frame counts against the windows, padding included.
                received_ += incoming.payload.size();
                return replenish(stream, error);
            case FrameType::headers:
            case FrameType::continuation:
                return headers(incoming, stream, error);
            case FrameType::priority:
                return true;
        }
        // Frames of unknown types are ignored (RFC 9113 §5.5).
        return true;
    }

    // Widens the receive windows, which start at their largest, once half of either is used: a
    // long connection, or a large download, would otherwise exhaust them and stall.
    bool replenish(Stream& stream, std::string& error) {
        std::string output;
        if (received_ >= largestWindow / 2) {
            std::string increment;
            appendBigEndian(increment, received_, 4);
            frame(output, FrameType::windowUpdate, 0, 0, increment);
            received_ = 0;
        }
        if (stream.received >= largestWindow / 2 && !stream.ended) {
            std::string increment;
            appendBigEndian(increment, stream.received, 4);
            frame(output, FrameType::windowUpdate, 0, stream.id, increment);
            stream.received = 0;
        }
        return output.empty() || send(output, error);
    }

    bool settings(const Frame& incoming, Stream& stream, std::string& error) {
        if ((incoming.flags & ack) != 0) {
            return true;
        }
        if (incoming.payload.size() % 6 != 0) {
            error = "malformed SETTINGS";
            return false;
        }
        for (std::size_t offset = 0; offset < incoming.payload.size(); offset += 6) {
            const auto identifier = (static_cast<unsigned>(static_cast<std::uint8_t>(incoming.payload[offset])) << 8)
                                    | static_cast<std::uint8_t>(incoming.payload[offset + 1]);
            const auto value = bigEndian32(std::string_view{incoming.payload}.substr(offset + 2, 4));
            if (identifier == 0x4) {
                if (value > largestWindow) {
                    error = "invalid SETTINGS_INITIAL_WINDOW_SIZE";
                    return false;
                }
                // The change applies to the open stream too (RFC 9113 §6.9.2).
                stream.window     += static_cast<std::int64_t>(value) - peerInitialWindow_;
                peerInitialWindow_ = value;
            } else if (identifier == 0x5) {
                if (value < 16'384 || value > 0xFF'FFFF) {
                    error = "invalid SETTINGS_MAX_FRAME_SIZE";
                    return false;
                }
                peerFrameSize_ = value;
            }
        }
        std::string output;
        frame(output, FrameType::settings, ack, 0, {});
        return send(output, error);
    }

    bool headers(const Frame& incoming, Stream& stream, std::string& error) {
        // Header blocks of other streams still go through the decoder, whose table they change.
        if (incoming.type == FrameType::headers) {
            const auto payload = content(incoming);
            if (!payload) {
                error = "malformed HEADERS frame";
                return false;
            }
            pending_       = *payload;
            pendingFlags_  = incoming.flags;
            pendingStream_ = incoming.stream;
        } else {
            if (incoming.stream != pendingStream_) {
                error = "unexpected CONTINUATION frame";
                return false;
            }
            pending_ += incoming.payload;
        }
        if ((incoming.flags & endHeaders) == 0) {
            return true;
        }
        const auto fields = decoder_.decode(pending_);
        if (!fields) {
            error = "HPACK decoding error";
            return false;
        }
        if (pendingStream_ != stream.id) {
            return true;
        }
        for (const auto& field : *fields) {
            if (field.name == ":status") {
                std::from_chars(field.value.data(), field.value.data() + field.value.size(), stream.httpStatus);
            } else if (field.name == "grpc-status") {
                int status = 0;
                if (std::from_chars(field.value.data(), field.value.data() + field.value.size(), status).ec == std::errc{}) {
                    stream.grpcStatus = status;
                }
            } else if (field.name == "grpc-message") {
                stream.grpcMessage = field.value;
            }
        }
        stream.ended = (pendingFlags_ & endStream) != 0;
        return true;
    }

    std::string            host_;
    std::uint16_t          port_;
    bool                   secure_;
    std::string            authority_;
    int                    timeout_;
    std::string            authorization_;
    std::string            authorities_;
    transport::Connection* connection_ = nullptr;
    std::string            inbox_;
    std::vector<char>      buffer_ = std::vector<char>(std::size_t{64} * 1024);  // reused by every read
    HpackDecoder           decoder_;
    std::int64_t           sendWindow_        = defaultWindow;
    std::int64_t           peerInitialWindow_ = defaultWindow;
    std::size_t            peerFrameSize_     = ourFrameSize;
    std::uint32_t          nextStream_        = 1;
    std::uint64_t          received_          = 0;  // DATA received since the connection's window was last widened
    std::string            pending_;
    std::uint8_t           pendingFlags_  = 0;
    std::uint32_t          pendingStream_ = 0;
};

}  // namespace cppmcache
