// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Remote.cppm
 * @brief Client of a remote cache that speaks Bazel's HTTP caching protocol.
 *
 * The server stores blobs under two paths: `/ac/<sha256>` for action results and `/cas/<sha256>`
 * for content. That is the layout bazel-remote, Bazel's `--remote_cache=http://…` and ccache's
 * `http` storage with `layout=bazel` use, so the keys and the ActionResult messages are those of
 * the Remote Execution API even though the transport is HTTP.
 *
 * Over `https://` the server is authenticated with the Web PKI. Credentials come from the
 * environment or from files, never from the URL, and no message repeats them.
 */
module;

#include "RemoteTransport.hpp"

export module cppmcache.remote;

import std;
import cppmcache.http;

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
    RemoteCache(HttpUrl url, int timeoutMilliseconds, std::string authorization = {}, std::string authorities = {})
        : url_(std::move(url)), timeout_(timeoutMilliseconds), authorization_(std::move(authorization)), authorities_(std::move(authorities)) {}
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

    // Content stored under kind/hash, or nothing if it is absent or the server cannot be reached.
    std::optional<std::string> get(std::string_view kind, std::string_view hash) {
        const auto response = request("GET", target(kind, hash));
        if (!response || response->status == 404) {
            return std::nullopt;
        }
        if (response->status != 200) {
            fail(std::format("GET {}: HTTP status {}", target(kind, hash), response->status));
            return std::nullopt;
        }
        return response->body;
    }

    bool has(std::string_view kind, std::string_view hash) {
        const auto response = request("HEAD", target(kind, hash));
        return response && response->status == 200;
    }

    bool put(std::string_view kind, std::string_view hash, std::string_view content) {
        const auto response = request("PUT", target(kind, hash), content);
        if (!response) {
            return false;
        }
        if (response->status < 200 || response->status >= 300) {
            fail(std::format("PUT {}: HTTP status {}", target(kind, hash), response->status));
            return false;
        }
        return true;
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

    // One exchange on the current connection. Nothing is returned on a transport failure.
    std::optional<HttpResponse> exchange(std::string_view method, const std::string& message, std::string& error) {
        std::array<char, 256> detail{};
        if (!transport::sendAll(connection_, message.data(), message.size(), timeout_, detail.data(), detail.size())) {
            error = std::format("send: {}", detail.data());
            return std::nullopt;
        }
        HttpResponseReader reader{method == "HEAD"};
        std::vector<char>  buffer(std::size_t{64} * 1024);
        while (!reader.complete() && !reader.failed()) {
            const long long received = transport::receiveSome(connection_, buffer.data(), buffer.size(), timeout_, detail.data(), detail.size());
            if (received < 0) {
                error = std::format("receive: {}", detail.data());
                return std::nullopt;
            }
            if (received == 0) {
                reader.endOfStream();
                break;
            }
            reader.feed(std::string_view{buffer.data(), static_cast<std::size_t>(received)});
        }
        if (!reader.complete()) {
            error = "malformed or truncated response";
            return std::nullopt;
        }
        return reader.response();
    }

    std::optional<HttpResponse> request(std::string_view method, const std::string& path, std::string_view body = {}) {
        // After a failed connection the server is left alone for the rest of this process.
        if (unreachable_) {
            return std::nullopt;
        }
        const std::string message = formatHttpRequest(method, url_, path, body, authorization_);
        std::string       error;
        // A kept-alive connection may have been closed by the server in the meantime: one retry
        // on a fresh connection tells that apart from a server that is really failing.
        for (int attempt = 0; attempt < 2; ++attempt) {
            const bool reused = connection_ != nullptr;
            if (!connect()) {
                return std::nullopt;
            }
            auto response = exchange(method, message, error);
            if (response) {
                if (!response->keepAlive) {
                    disconnect();
                }
                // Refused credentials would be refused again: the server is left alone.
                if (response->status == 401 || response->status == 403) {
                    fail(std::format("{} {}: HTTP status {}, the credentials were refused", method, path, response->status));
                    unreachable_ = true;
                    return std::nullopt;
                }
                return response;
            }
            disconnect();
            if (!reused) {
                break;
            }
        }
        fail(std::format("{} {}: {}", method, path, error));
        unreachable_ = true;
        return std::nullopt;
    }

    HttpUrl                  url_;
    int                      timeout_;
    std::string              authorization_;
    std::string              authorities_;
    transport::Connection*   connection_  = nullptr;
    bool                     unreachable_ = false;
    std::vector<std::string> errors_;
};

}  // namespace cppmcache
