// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Remote.cppm
 * @brief Client of a remote cache: Bazel's HTTP caching protocol, or the gRPC interface of the
 * Remote Execution API.
 *
 * The server stores blobs under two paths: `/ac/<sha256>` for action results and `/cas/<sha256>`
 * for content. That is the layout bazel-remote, Bazel's `--remote_cache=http://…` and ccache's
 * `http` storage with `layout=bazel` use, so the keys and the ActionResult messages are those of
 * the Remote Execution API even though the transport is HTTP.
 *
 * Over `https://` the server is authenticated with the Web PKI. Credentials come from the
 * environment or from files, never from the URL, and no message repeats them.
 *
 * Content blobs are asked for zstd-compressed (`Accept-Encoding: zstd`), which bazel-remote
 * answers from what it stores compressed anyway; a server that ignores the header sends them as
 * they are. Uploads are compressed only when asked to (`Content-Encoding: zstd` with the
 * `X-Digest-SizeBytes` header, as bazel-remote takes them), since a server that does not
 * understand the encoding would store the compressed bytes under the digest of the content.
 *
 * With a `grpc://` or `grpcs://` URL the same operations become calls of the Remote Execution API:
 * ActionCache.GetActionResult and UpdateActionResult, ContentAddressableStorage.FindMissingBlobs,
 * BatchReadBlobs and BatchUpdateBlobs for small blobs, ByteStream.Read and Write for large ones.
 * Consecutive operations of one kind go in one call. Blobs travel uncompressed there.
 */
module;

#include "Compression.hpp"
#include "RemoteTransport.hpp"

export module cppmcache.remote;

import std;
import cppmcache.grpc;
import cppmcache.http;
import cppmcache.proto;

export namespace cppmcache {

// Looks up an environment variable: nothing when it is unset or empty.
using EnvironmentLookup = std::function<std::optional<std::string>(const char*)>;

namespace detail {

// The secret named `name`: the value of that variable, or the content of the file named by
// `name`_FILE without its final line break. Nothing when neither is set. An error never
// repeats the secret.
std::expected<std::optional<std::string>, std::string> secret(const EnvironmentLookup& lookup, const std::string& name) {
    const std::string fileName = name + "_FILE";
    const auto        value    = lookup(name.c_str());
    const auto        file     = lookup(fileName.c_str());
    if (value && file) {
        return std::unexpected(std::format("set {} or {}, not both", name, fileName));
    }
    if (!value && !file) {
        return std::optional<std::string>{};
    }
    std::string text;
    if (value) {
        text = *value;
    } else {
        std::ifstream input{std::filesystem::path{*file}, std::ios::binary};
        if (!input) {
            return std::unexpected(std::format("cannot read the file named by {}", fileName));
        }
        text.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
        if (input.bad()) {
            return std::unexpected(std::format("cannot read the file named by {}", fileName));
        }
        // One line break, as an editor or `echo` leaves it: a space may belong to a password.
        if (text.ends_with("\r\n")) {
            text.resize(text.size() - 2);
        } else if (text.ends_with('\n')) {
            text.pop_back();
        }
    }
    if (text.empty()) {
        return std::unexpected(std::format("{} is empty", value ? name : fileName));
    }
    // A line break would end the header and let the value inject another one.
    if (std::ranges::any_of(text, [](char c) {
            return static_cast<unsigned char>(c) < 0x20 || c == 0x7F;
        })) {
        return std::unexpected(std::format("{} holds a control character", value ? name : fileName));
    }
    return std::optional<std::string>{std::move(text)};
}

}  // namespace detail

// The value of the Authorization header that the environment asks for, empty without credentials:
// a bearer token (CPPMCACHE_REMOTE_TOKEN), or a user name and a password for Basic authentication
// (CPPMCACHE_REMOTE_USER, CPPMCACHE_REMOTE_PASSWORD). Each secret may instead be read from the
// file that the same name followed by _FILE gives. An error never repeats a secret.
std::expected<std::string, std::string> remoteAuthorization(const EnvironmentLookup& lookup) {
    const auto token = detail::secret(lookup, "CPPMCACHE_REMOTE_TOKEN");
    if (!token) {
        return std::unexpected(token.error());
    }
    const auto password = detail::secret(lookup, "CPPMCACHE_REMOTE_PASSWORD");
    if (!password) {
        return std::unexpected(password.error());
    }
    const auto user = lookup("CPPMCACHE_REMOTE_USER");
    if (*token && (user || *password)) {
        return std::unexpected("set either CPPMCACHE_REMOTE_TOKEN or CPPMCACHE_REMOTE_USER and CPPMCACHE_REMOTE_PASSWORD, not both");
    }
    if (*token) {
        return "Bearer " + **token;
    }
    if (user.has_value() != password->has_value()) {
        return std::unexpected("CPPMCACHE_REMOTE_USER and CPPMCACHE_REMOTE_PASSWORD go together");
    }
    if (!user) {
        return std::string{};
    }
    // RFC 7617: the user name cannot hold a colon, which separates it from the password.
    if (user->contains(':') || std::ranges::any_of(*user, [](char c) {
            return static_cast<unsigned char>(c) < 0x20 || c == 0x7F;
        })) {
        return std::unexpected("CPPMCACHE_REMOTE_USER holds a colon or a control character");
    }
    return "Basic " + base64(*user + ":" + **password);
}

class RemoteCache {
public:
    // `authorization`: the value of the Authorization header, empty for none. `authorities`: a PEM
    // file of the only roots to trust over https, empty for the system's.
    // `compressUploads`: send content blobs zstd-compressed.
    RemoteCache(HttpUrl url, int timeoutMilliseconds, std::string authorization = {}, std::string authorities = {}, bool compressUploads = false)
        : url_(std::move(url)),
          timeout_(timeoutMilliseconds),
          authorization_(std::move(authorization)),
          authorities_(std::move(authorities)),
          compressUploads_(compressUploads && compression::available()) {
        if (url_.grpc) {
            grpc_ = std::make_unique<GrpcChannel>(url_.host, url_.port, url_.secure, url_.authority(), timeout_, authorization_, authorities_);
        }
    }
    RemoteCache(const RemoteCache&)            = delete;
    RemoteCache& operator=(const RemoteCache&) = delete;
    ~RemoteCache() {
        disconnect();
    }

    // Whether this build contains a network transport.
    static bool available() {
        return transport::available();
    }

    // Whether this build can reach an https:// server.
    static bool secureAvailable() {
        return transport::secureAvailable();
    }

    // One request of a batch, and what it found.
    struct Operation {
        enum class Kind { get, has, put };
        Kind             what;
        std::string      kind;       // "ac" or "cas"
        std::string      hash;
        std::string_view body{};     // the content of a put; it must outlive the batch
        std::int64_t     size = -1;  // the size in the digest: of a content blob, of an action

        bool        found = false;   // get, has: the server holds it; put: it was stored
        std::string content{};       // get: what the server holds
    };

    static Operation getting(std::string_view kind, std::string_view hash, std::int64_t size = -1) {
        return {Operation::Kind::get, std::string{kind}, std::string{hash}, {}, size};
    }
    static Operation checking(std::string_view kind, std::string_view hash, std::int64_t size = -1) {
        return {Operation::Kind::has, std::string{kind}, std::string{hash}, {}, size};
    }
    // `size`: that of the digest; a content blob's is the size of its content.
    static Operation putting(std::string_view kind, std::string_view hash, std::string_view content, std::int64_t size = -1) {
        return {Operation::Kind::put, std::string{kind}, std::string{hash}, content, kind == "cas" ? static_cast<std::int64_t>(content.size()) : size};
    }

    // Runs the operations in order. They are written one after the other on the connection without
    // waiting for the answers (HTTP/1.1 pipelining), so a batch costs one round trip instead of one
    // per request; the server still handles them in order. Only the last operation of a batch
    // should expect a large answer: the others are answered while the client is still sending.
    void run(std::span<Operation> operations) {
        if (grpc_) {
            runGrpc(operations);
            return;
        }
        std::vector<std::string> messages;
        messages.reserve(operations.size());
        for (const auto& operation : operations) {
            messages.push_back(request(operation));
        }
        std::vector<std::optional<HttpResponse>> responses(operations.size());
        transmit(operations, messages, responses);
        for (std::size_t i = 0; i < operations.size(); ++i) {
            if (responses[i]) {
                interpret(operations[i], *responses[i]);
            }
        }
    }

    // Content stored under kind/hash, or nothing if it is absent or the server cannot be reached.
    // `size`: that of a content blob, when it is known.
    std::optional<std::string> get(std::string_view kind, std::string_view hash, std::int64_t size = -1) {
        std::array operation{getting(kind, hash, size)};
        run(operation);
        return operation[0].found ? std::optional{std::move(operation[0].content)} : std::nullopt;
    }

    // `size`: that of the content blob, which the gRPC interface needs.
    bool has(std::string_view kind, std::string_view hash, std::int64_t size = -1) {
        std::array operation{checking(kind, hash, size)};
        run(operation);
        return operation[0].found;
    }

    bool put(std::string_view kind, std::string_view hash, std::string_view content, std::int64_t size = -1) {
        std::array operation{putting(kind, hash, content, size)};
        run(operation);
        return operation[0].found;
    }

    // The message of every request that failed, in order.
    const std::vector<std::string>& errors() const {
        return errors_;
    }

private:
    static std::string target(std::string_view kind, std::string_view hash) {
        return std::format("/{}/{}", kind, hash);
    }

    void fail(std::string message) {
        errors_.push_back(std::move(message));
    }

    void disconnect() {
        if (connection_ != nullptr) {
            transport::close(connection_);
            connection_ = nullptr;
        }
    }

    bool connect() {
        if (connection_ != nullptr) {
            return true;
        }
        std::array<char, 256> error{};
        // Connecting to a server that is down must not cost a whole operation timeout per compilation.
        // A TLS handshake is part of connecting, and costs at least one more round trip.
        connection_ = transport::open(url_.host.c_str(),
                                      url_.port,
                                      url_.secure,
                                      "http/1.1",
                                      authorities_.empty() ? nullptr : authorities_.c_str(),
                                      std::min(timeout_, url_.secure ? 5000 : 2000),
                                      error.data(),
                                      error.size());
        if (connection_ == nullptr) {
            fail(std::format("cannot connect to {}: {}", url_.authority(), error.data()));
            unreachable_ = true;
            return false;
        }
        return true;
    }

    // The request of one operation. Content blobs of known size travel compressed when they can.
    std::string request(const Operation& operation) const {
        const auto path = target(operation.kind, operation.hash);
        const bool blob = operation.kind == "cas" && operation.size >= 0;
        if (blob && operation.what == Operation::Kind::get) {
            return formatHttpRequest("GET", url_, path, {}, authorization_, "Accept-Encoding: zstd\r\n");
        }
        if (blob && operation.what == Operation::Kind::put && compressUploads_) {
            if (const auto packed = zstd(operation.body)) {
                return formatHttpRequest("PUT",
                                         url_,
                                         path,
                                         *packed,
                                         authorization_,
                                         std::format("Content-Encoding: zstd\r\nX-Digest-SizeBytes: {}\r\n", operation.size));
            }
        }
        return formatHttpRequest(method(operation), url_, path, operation.body, authorization_);
    }

    static std::string_view method(const Operation& operation) {
        switch (operation.what) {
            case Operation::Kind::get:
                return "GET";
            case Operation::Kind::has:
                return "HEAD";
            case Operation::Kind::put:
                break;
        }
        return "PUT";
    }

    // Sends the messages from `first` on in one go (only the first one once pipelining has been
    // given up), then reads their responses in order. Returns the index of the first message left
    // without a response: all of them, unless the transport failed (`error` says how) or the server
    // announced the end of the connection, in which case the rest has to be sent again on a new one.
    // A server may answer and close before the whole batch is sent: the answers that arrived count.
    std::size_t exchange(std::span<const Operation>             operations,
                         std::span<const std::string>           messages,
                         std::span<std::optional<HttpResponse>> responses,
                         std::size_t                            first,
                         std::string&                           error) {
        std::array<char, 256> detail{};
        const std::size_t     last = pipelined_ ? messages.size() : first + 1;
        // One message after the other, without waiting for the answers: no copy of the batch.
        for (std::size_t i = first; i < last; ++i) {
            if (!transport::sendAll(connection_, messages[i].data(), messages[i].size(), timeout_, detail.data(), detail.size())) {
                error = std::format("send: {}", detail.data());
                break;
            }
        }
        std::string       pending;  // bytes of the next response, received with the previous one
        std::vector<char> buffer(std::size_t{64} * 1024);
        for (std::size_t i = first; i < last; ++i) {
            HttpResponseReader reader{operations[i].what == Operation::Kind::has};
            reader.feed(pending);
            while (!reader.complete() && !reader.failed()) {
                const long long received = transport::receiveSome(connection_, buffer.data(), buffer.size(), timeout_, detail.data(), detail.size());
                if (received < 0) {
                    if (error.empty()) {
                        error = std::format("receive: {}", detail.data());
                    }
                    return i;
                }
                if (received == 0) {
                    reader.endOfStream();
                    break;
                }
                reader.feed(std::string_view{buffer.data(), static_cast<std::size_t>(received)});
            }
            if (!reader.complete()) {
                if (error.empty()) {
                    error = "malformed or truncated response";
                }
                return i;
            }
            responses[i] = reader.response();
            pending      = reader.remainder();
            if (!responses[i]->keepAlive) {
                disconnect();
                return i + 1;
            }
        }
        return last;
    }

    // Obtains a response to every message, on as many connections as needed.
    void transmit(std::span<const Operation> operations, std::span<const std::string> messages, std::span<std::optional<HttpResponse>> responses) {
        std::size_t next = 0;
        while (next < messages.size() && !unreachable_) {
            // A kept-alive connection may have been closed by the server in the meantime: a retry
            // on a fresh connection tells that apart from a server that is really failing.
            const bool reused = connection_ != nullptr;
            if (!connect()) {
                return;
            }
            std::string       error;
            const std::size_t reached  = exchange(operations, messages, responses, next, error);
            const bool        progress = reached > next;
            next                       = reached;
            if (next == messages.size() || error.empty()) {
                continue;
            }
            disconnect();
            if (!progress && !reused && pipelined_ && messages.size() - next > 1) {
                // A batch that fails on a fresh connection before any answer may be a server or a
                // proxy that does not take pipelined requests: one at a time from now on.
                pipelined_ = false;
                continue;
            }
            if (!progress && !reused) {
                // After a failed exchange the server is left alone for the rest of this process.
                fail(std::format("{} {}: {}", method(operations[next]), target(operations[next].kind, operations[next].hash), error));
                unreachable_ = true;
            }
        }
    }

    void interpret(Operation& operation, HttpResponse& response) {
        const auto path = target(operation.kind, operation.hash);
        // Refused credentials would be refused again: the server is left alone.
        if (response.status == 401 || response.status == 403) {
            if (!unreachable_) {
                fail(std::format("{} {}: HTTP status {}, the credentials were refused", method(operation), path, response.status));
                unreachable_ = true;
            }
            return;
        }
        if (unreachable_) {
            return;
        }
        switch (operation.what) {
            case Operation::Kind::get:
                if (response.status == 200) {
                    if (response.contentEncoding.empty() || response.contentEncoding == "identity") {
                        operation.found   = true;
                        operation.content = std::move(response.body);
                    } else if (auto content = response.contentEncoding == "zstd" ? unzstd(response.body, operation.size) : std::nullopt) {
                        operation.found   = true;
                        operation.content = std::move(*content);
                    } else {
                        fail(std::format("GET {}: content encoding {} not understood", path, response.contentEncoding));
                    }
                } else if (response.status != 404) {
                    fail(std::format("GET {}: HTTP status {}", path, response.status));
                }
                break;
            case Operation::Kind::has:
                operation.found = response.status == 200;
                break;
            case Operation::Kind::put:
                operation.found = response.status >= 200 && response.status < 300;
                if (!operation.found) {
                    fail(std::format("PUT {}: HTTP status {}", path, response.status));
                }
                break;
        }
    }

    // Blobs above this size go through ByteStream, and a batch of blobs stays below it: servers
    // refuse messages above 4 MiB by default.
    static constexpr std::int64_t grpcBatchLimit = std::int64_t{3} << 20;
    static constexpr std::size_t  grpcChunk      = std::size_t{1} << 20;

    static std::string digestMessage(const Operation& operation) {
        ProtoWriter writer;
        writer.bytes(1, operation.hash);
        writer.varint(2, static_cast<std::uint64_t>(std::max<std::int64_t>(operation.size, 0)));
        return writer.take();
    }

    // The hash of an encoded Digest.
    static std::string digestHash(std::string_view encoded) {
        ProtoReader reader{encoded};
        while (const auto field = reader.next()) {
            if (field->number == 1 && field->wire == 2) {
                return std::string{field->data};
            }
        }
        return {};
    }

    // The fields `number` of a message.
    static std::vector<std::string_view> fields(std::string_view message, int number) {
        std::vector<std::string_view> found;
        ProtoReader                   reader{message};
        while (const auto field = reader.next()) {
            if (field->number == number && field->wire == 2) {
                found.push_back(field->data);
            }
        }
        return found;
    }

    // The code of an encoded google.rpc.Status: 0 for OK.
    static std::uint64_t statusCode(std::string_view encoded) {
        ProtoReader reader{encoded};
        while (const auto field = reader.next()) {
            if (field->number == 1 && field->wire == 0) {
                return field->value;
            }
        }
        return 0;
    }

    // One call. Nothing if it failed, the failure recorded; NOT_FOUND is an answer. For a batch,
    // INVALID_ARGUMENT and RESOURCE_EXHAUSTED are answers too: the server's limit on the size of a
    // batch may be below the client's, and the caller then moves the blobs to ByteStream.
    std::optional<GrpcReply> invoke(std::string_view method, std::span<const std::string> requests, bool batch = false) {
        if (unreachable_) {
            return std::nullopt;
        }
        auto reply = grpc_->call(method, requests);
        if (reply.status == -1) {
            fail(std::format("{}: {}", method, reply.message));
            unreachable_ = true;
            return std::nullopt;
        }
        // UNAUTHENTICATED or PERMISSION_DENIED would be answered again: the server is left alone.
        if (reply.status == 16 || reply.status == 7) {
            fail(std::format("{}: gRPC status {}, the credentials were refused", method, reply.status));
            unreachable_ = true;
            return std::nullopt;
        }
        if (batch && refusedBatch(reply)) {
            return reply;
        }
        if (reply.status != GrpcStatus::ok && reply.status != GrpcStatus::notFound) {
            fail(std::format("{}: gRPC status {} {}", method, reply.status, reply.message));
            return std::nullopt;
        }
        return reply;
    }

    std::optional<GrpcReply> invoke(std::string_view method, std::string request, bool batch = false) {
        const std::array requests{std::move(request)};
        return invoke(method, requests, batch);
    }

    static bool refusedBatch(const GrpcReply& reply) {
        return reply.status == 3 || reply.status == 8;
    }

    void runGrpc(std::span<Operation> operations) {
        std::size_t begin = 0;
        while (begin < operations.size() && !unreachable_) {
            std::size_t end = begin + 1;
            while (end < operations.size() && operations[end].what == operations[begin].what && operations[end].kind == operations[begin].kind) {
                ++end;
            }
            const auto group = operations.subspan(begin, end - begin);
            if (group.front().kind == "ac") {
                for (auto& operation : group) {
                    actionCache(operation);
                }
            } else if (group.front().what == Operation::Kind::has) {
                findMissing(group);
            } else if (group.front().what == Operation::Kind::get) {
                readBlobs(group);
            } else {
                writeBlobs(group);
            }
            begin = end;
        }
    }

    void actionCache(Operation& operation) {
        ProtoWriter request;
        request.bytes(1, url_.instance());
        request.message(2, digestMessage(operation));
        if (operation.what == Operation::Kind::get) {
            const auto reply = invoke("/build.bazel.remote.execution.v2.ActionCache/GetActionResult", request.take());
            if (reply && reply->status == GrpcStatus::ok && reply->responses.size() == 1) {
                operation.found   = true;
                operation.content = reply->responses.front();
            }
        } else if (operation.what == Operation::Kind::put) {
            request.message(3, operation.body);
            const auto reply = invoke("/build.bazel.remote.execution.v2.ActionCache/UpdateActionResult", request.take());
            operation.found  = reply && reply->status == GrpcStatus::ok;
        }
    }

    void findMissing(std::span<Operation> group) {
        ProtoWriter request;
        request.bytes(1, url_.instance());
        for (const auto& operation : group) {
            request.message(2, digestMessage(operation));
        }
        const auto reply = invoke("/build.bazel.remote.execution.v2.ContentAddressableStorage/FindMissingBlobs", request.take());
        if (!reply || reply->status != GrpcStatus::ok || reply->responses.size() != 1) {
            return;
        }
        std::set<std::string> missing;
        // FindMissingBlobsResponse.missing_blob_digests
        for (const auto digest : fields(reply->responses.front(), 2)) {
            missing.insert(digestHash(digest));
        }
        for (auto& operation : group) {
            operation.found = !missing.contains(operation.hash);
        }
    }

    // `instance/blobs/hash/size`, the resource ByteStream reads.
    std::string resource(const Operation& operation) const {
        const auto instance = url_.instance();
        return std::format("{}blobs/{}/{}", instance.empty() ? "" : instance + "/", operation.hash, std::max<std::int64_t>(operation.size, 0));
    }

    void readBlobs(std::span<Operation> group) {
        std::vector<Operation*> batch;
        std::int64_t            batchSize = 0;
        const auto              flush     = [&] {
            if (batch.empty()) {
                return;
            }
            ProtoWriter request;
            request.bytes(1, url_.instance());
            for (const auto* operation : batch) {
                request.message(2, digestMessage(*operation));
            }
            const auto reply = invoke("/build.bazel.remote.execution.v2.ContentAddressableStorage/BatchReadBlobs", request.take(), true);
            if (reply && refusedBatch(*reply)) {
                for (auto* operation : batch) {
                    readStream(*operation);
                }
            } else if (reply && reply->status == GrpcStatus::ok && reply->responses.size() == 1) {
                for (const auto response : fields(reply->responses.front(), 1)) {
                    std::string hash;
                    std::string data;
                    bool        ok = true;
                    ProtoReader reader{response};
                    while (const auto field = reader.next()) {
                        if (field->number == 1 && field->wire == 2) {
                            hash = digestHash(field->data);
                        } else if (field->number == 2 && field->wire == 2) {
                            data = field->data;
                        } else if (field->number == 3 && field->wire == 2) {
                            ok = statusCode(field->data) == 0;
                        }
                    }
                    for (auto* operation : batch) {
                        if (ok && operation->hash == hash && !operation->found) {
                            operation->found   = true;
                            operation->content = data;
                        }
                    }
                }
            }
            batch.clear();
            batchSize = 0;
        };
        for (auto& operation : group) {
            if (operation.size > grpcBatchLimit) {
                readStream(operation);
                continue;
            }
            if (batchSize + operation.size > grpcBatchLimit) {
                flush();
            }
            batch.push_back(&operation);
            batchSize += std::max<std::int64_t>(operation.size, 0);
        }
        flush();
    }

    void writeBlobs(std::span<Operation> group) {
        std::vector<Operation*> batch;
        std::int64_t            batchSize = 0;
        const auto              flush     = [&] {
            if (batch.empty()) {
                return;
            }
            ProtoWriter request;
            request.bytes(1, url_.instance());
            for (const auto* operation : batch) {
                ProtoWriter blob;
                blob.message(1, digestMessage(*operation));
                blob.bytes(2, operation->body);
                request.message(2, blob.take());
            }
            const auto reply = invoke("/build.bazel.remote.execution.v2.ContentAddressableStorage/BatchUpdateBlobs", request.take(), true);
            if (reply && refusedBatch(*reply)) {
                for (auto* operation : batch) {
                    writeStream(*operation);
                }
            } else if (reply && reply->status == GrpcStatus::ok && reply->responses.size() == 1) {
                for (const auto response : fields(reply->responses.front(), 1)) {
                    std::string hash;
                    bool        ok = true;
                    ProtoReader reader{response};
                    while (const auto field = reader.next()) {
                        if (field->number == 1 && field->wire == 2) {
                            hash = digestHash(field->data);
                        } else if (field->number == 2 && field->wire == 2) {
                            ok = statusCode(field->data) == 0;
                        }
                    }
                    for (auto* operation : batch) {
                        if (operation->hash == hash) {
                            operation->found = ok;
                        }
                    }
                }
            }
            batch.clear();
            batchSize = 0;
        };
        for (auto& operation : group) {
            if (operation.size > grpcBatchLimit) {
                writeStream(operation);
                continue;
            }
            if (batchSize + operation.size > grpcBatchLimit) {
                flush();
            }
            batch.push_back(&operation);
            batchSize += operation.size;
        }
        flush();
    }

    // ByteStream.Read of one blob.
    void readStream(Operation& operation) {
        ProtoWriter request;
        request.bytes(1, resource(operation));
        const auto reply = invoke("/google.bytestream.ByteStream/Read", request.take());
        if (reply && reply->status == GrpcStatus::ok) {
            operation.found = true;
            for (const auto& response : reply->responses) {
                for (const auto data : fields(response, 10)) {
                    operation.content += data;
                }
            }
        }
    }

    // ByteStream.Write of one blob, in chunks of 1 MiB.
    void writeStream(Operation& operation) {
        std::random_device       random;
        const auto               instance = url_.instance();
        const auto               name     = std::format("{}uploads/{:08x}-{:04x}-4{:03x}-a{:03x}-{:08x}{:04x}/blobs/{}/{}",
                                      instance.empty() ? "" : instance + "/",
                                      random(),
                                      random() & 0xFFFF,
                                      random() & 0xFFF,
                                      random() & 0xFFF,
                                      random(),
                                      random() & 0xFFFF,
                                      operation.hash,
                                      operation.size);
        std::vector<std::string> requests;
        std::size_t              offset = 0;
        do {
            const auto  piece = operation.body.substr(offset, grpcChunk);
            ProtoWriter request;
            if (offset == 0) {
                request.bytes(1, name);
            }
            request.varint(2, offset);
            offset += piece.size();
            request.varint(3, offset >= operation.body.size() ? 1 : 0);
            request.bytes(10, piece);
            requests.push_back(request.take());
        } while (offset < operation.body.size());
        const auto reply = invoke("/google.bytestream.ByteStream/Write", requests);
        operation.found  = reply && reply->status == GrpcStatus::ok;
    }

    // The content compressed, or nothing if compressing does not make it smaller.
    static std::optional<std::string> zstd(std::string_view content) {
        std::string packed(static_cast<std::size_t>(compression::bound(content.size())), '\0');
        const auto  size = compression::compress(content.data(), content.size(), packed.data(), packed.size(), 3);
        if (size < 0 || static_cast<std::size_t>(size) >= content.size()) {
            return std::nullopt;
        }
        packed.resize(static_cast<std::size_t>(size));
        return packed;
    }

    // Content of `expected` bytes from zstd frames, or nothing.
    static std::optional<std::string> unzstd(std::string_view packed, std::int64_t expected) {
        if (expected < 0) {
            return std::nullopt;
        }
        // The expected size comes from the server: the buffer grows with what really decompresses,
        // and an allocation that fails is a failed download, not a failed compilation.
        std::string content;
        const auto  grow = [](void* owner, unsigned long long size) noexcept -> char* {
            try {
                auto& buffer = *static_cast<std::string*>(owner);
                buffer.resize(static_cast<std::size_t>(size));
                return buffer.data();
            } catch (...) {
                return nullptr;
            }
        };
        const auto size = compression::decompress(packed.data(), packed.size(), static_cast<unsigned long long>(expected), grow, &content);
        if (size != expected) {
            return std::nullopt;
        }
        content.resize(static_cast<std::size_t>(size));
        return content;
    }

    HttpUrl                      url_;
    int                          timeout_;
    std::string                  authorization_;
    std::string                  authorities_;
    bool                         compressUploads_;
    std::unique_ptr<GrpcChannel> grpc_;
    transport::Connection*       connection_  = nullptr;
    bool                         unreachable_ = false;
    bool                         pipelined_   = true;
    std::vector<std::string>     errors_;
};

}  // namespace cppmcache
