// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Ambroise Leclerc
/**
 * @file Run.cppm
 * @brief `cppmcache run`: any deterministic command, whose inputs and outputs the caller declares.
 *
 * Nothing is guessed, unlike for a compiler: what is not declared is not tracked.
 */
export module cppmcache.run;

import std;
import cppmcache.cache;
import cppmcache.files;
import cppmcache.hash;
import cppmcache.process;
import cppmcache.reapi;
import cppmcache.remote;
import cppmcache.store;

namespace cppmcache {

namespace fs = std::filesystem;

export struct RunRequest {
    std::vector<std::string> inputs;       // files the command reads
    std::vector<std::string> inputLists;   // files that name more of them, one per line
    std::vector<std::string> outputs;      // files it writes
    std::vector<std::string> environment;  // variables it reads
    std::vector<std::string> command;      // the program and its arguments
    bool                     check = false;
};

// Reads the arguments of `cppmcache run`. Nothing, and `problem` says why, if they cannot be.
export std::optional<RunRequest> parseRun(std::span<const std::string> arguments, std::string& problem) {
    RunRequest  request;
    std::size_t i = 0;
    for (; i < arguments.size() && arguments[i] != "--"; ++i) {
        const std::string& argument = arguments[i];
        if (argument == "--check") {
            request.check = true;
            continue;
        }
        std::vector<std::string>* values = argument == "--input"        ? &request.inputs
                                           : argument == "--input-list" ? &request.inputLists
                                           : argument == "--output"     ? &request.outputs
                                           : argument == "--env"        ? &request.environment
                                                                        : nullptr;
        if (values == nullptr) {
            problem = std::format("unknown option '{}' before --", argument);
            return std::nullopt;
        }
        if (i + 1 >= arguments.size() || arguments[i + 1] == "--") {
            problem = std::format("{} needs a value", argument);
            return std::nullopt;
        }
        values->push_back(arguments[++i]);
    }
    if (i + 1 >= arguments.size()) {
        problem = "no command after --";
        return std::nullopt;
    }
    request.command.assign(arguments.begin() + static_cast<std::ptrdiff_t>(i) + 1, arguments.end());
    return request;
}

namespace {

// The names a list declares: one per line, blank lines left out.
std::vector<std::string> linesOf(std::string_view text) {
    std::vector<std::string> lines;
    for (const auto part : std::views::split(text, '\n')) {
        std::string_view line{part.begin(), part.end()};
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (!line.empty()) {
            lines.emplace_back(line);
        }
    }
    return lines;
}

constexpr fs::perms executeBits = fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec;

// Sets outputs aside while others are written in their place, by the command or from the cache: those
// found afterwards are then the new ones. Those of which no new one is there are put back.
struct SetAside {
    std::vector<std::pair<fs::path, fs::path>> files;

    bool take(const fs::path& path) {
        std::error_code error;
        if (!fs::exists(fs::symlink_status(path, error))) {
            return true;
        }
        static std::mt19937_64 random{std::random_device{}()};
        fs::path               aside = path;
        aside                       += std::format(".cppmcache-{:016x}", random());
        fs::rename(path, aside, error);
        if (error) {
            return false;
        }
        files.emplace_back(path, aside);
        return true;
    }

    // Puts back every output that no file has taken the place of: before the command is run again,
    // and in any case at the end.
    void putBack() {
        for (const auto& [path, aside] : files) {
            std::error_code error;
            if (fs::exists(fs::symlink_status(path, error))) {
                fs::remove(aside, error);
            } else {
                fs::rename(aside, path, error);
            }
        }
        files.clear();
    }

    ~SetAside() {
        putBack();
    }
};

struct RunCall {
    Store&                                store;
    const Config&                         config;
    fs::path                              cwd;
    std::optional<RemoteCache>            remote{};
    std::string                           object{};  // what the log names the call by
    std::chrono::system_clock::time_point startedAt = std::chrono::system_clock::now();
    std::chrono::steady_clock::time_point started   = std::chrono::steady_clock::now();

    void log(std::string_view outcome, std::string_view detail) const {
        if (config.log.empty()) {
            return;
        }
        const double total = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        appendText(
            config.log,
            std::format("{:%FT%TZ}\t{}\t{}\t{}\ttotal={:.1f}\n", std::chrono::floor<std::chrono::milliseconds>(startedAt), outcome, object, detail, total));
    }

    fs::path absolute(const std::string& path) const {
        return (fs::path{path}.is_absolute() ? fs::path{path} : cwd / path).lexically_normal();
    }

    void finish() {
        if (remote) {
            for (const auto& message : remote->errors()) {
                store.count("remote_error");
                log("remote error", message);
            }
        }
        const auto eviction = store.enforceLimit(config.maxSize);
        if (eviction && eviction->entries > 0) {
            log("evicted", std::format("{} results", eviction->entries));
        }
    }

    // Makes the blob of an output usable, from the local CAS or else from the remote cache.
    bool fetch(const Digest& digest) {
        if (store.casUsable(digest, config.verifyBlobs)) {
            return true;
        }
        if (!remote) {
            return false;
        }
        const auto content = remote->get("cas", digest.hash, digest.size);
        if (!content || digestOf(*content) != digest) {
            return false;
        }
        store.casPut(*content, digest);
        return true;
    }

    // The result of an action, if it is one of this command: its outputs are those declared, and no
    // other, whatever the cache holds.
    std::optional<ActionResult> find(const Digest& action, const std::vector<std::string>& outputs, bool& fromRemote) {
        auto bytes = store.actionGet(action);
        fromRemote = false;
        if (!bytes && remote) {
            bytes      = remote->get("ac", action.hash, action.size);
            fromRemote = bytes.has_value();
            if (!bytes) {
                store.count("remote_miss");
            }
        }
        auto result = bytes ? ActionResult::decode(*bytes) : std::nullopt;
        if (!result || result->exitCode != 0 || result->outputFiles.size() != outputs.size()) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < outputs.size(); ++i) {
            if (result->outputFiles[i].path != outputs[i] || !fetch(result->outputFiles[i].digest)) {
                return std::nullopt;
            }
        }
        if (fromRemote) {
            store.actionPut(action, *bytes);
        }
        return result;
    }

    // Writes the outputs of a result, all of them or none: those that were there are set aside, and
    // come back if one cannot be written.
    bool restore(const ActionResult& result) {
        SetAside              former;
        std::vector<fs::path> written;
        bool                  whole = true;
        for (const auto& file : result.outputFiles) {
            const fs::path  destination = absolute(file.path);
            std::error_code error;
            if (fs::is_directory(destination, error) || !former.take(destination) || !store.casRestore(file.digest, destination, config.verifyBlobs)) {
                whole = false;
                break;
            }
            written.push_back(destination);
#ifndef _WIN32
            if (file.mode) {
                fs::permissions(destination, static_cast<fs::perms>(*file.mode) & fs::perms::all, fs::perm_options::replace, error);
            } else {
                fs::permissions(destination, executeBits, file.executable ? fs::perm_options::add : fs::perm_options::remove, error);
            }
            // With other permissions, this is not the output of the command.
            if (error) {
                whole = false;
                break;
            }
#endif
        }
        if (!whole) {
            for (const auto& path : written) {
                std::error_code error;
                fs::remove(path, error);
            }
        }
        return whole;
    }

    void upload(const Digest& action, const ActionResult& result) {
        std::vector<std::string>            contents;
        std::vector<RemoteCache::Operation> blobs;
        contents.reserve(result.outputFiles.size());
        for (const auto& file : result.outputFiles) {
            auto content = readFile(store.casPath(file.digest));
            if (!content || digestOf(*content) != file.digest) {
                return;
            }
            contents.push_back(std::move(*content));
            blobs.push_back(RemoteCache::putting("cas", file.digest.hash, contents.back()));
        }
        if (!blobs.empty()) {
            remote->run(blobs);
        }
        // The result is published last: one that names a blob the server lacks would be of no use.
        if (std::ranges::all_of(blobs, &RemoteCache::Operation::found) && remote->put("ac", action.hash, result.encode(), action.size)) {
            store.count("remote_store");
        }
    }
};

}  // namespace

export int runDeclared(const Config& config, const RunRequest& request) {
    useBinaryStandardStreams();
    if (config.disable) {
        return execute(request.command);
    }
    Store store{config.directory};
    store.replaceBlobs(config.recache);
    RunCall call{.store = store, .config = config, .cwd = fs::current_path()};
    call.object = request.outputs.empty() ? request.command.front() : request.outputs.front();

    // What prevents caching never costs the build the command.
    const auto bypass = [&](std::string category, std::string detail = {}) {
        const Reason reason{std::move(category), std::move(detail)};
        store.count("passthrough");
        store.countReason("passthrough", reason);
        const int exitCode = executeAndWait(request.command);
        call.log("passthrough", reason.text());
        call.finish();
        return exitCode;
    };
    if (const CacheCheck check = store.check(); check.state == CacheState::unusable) {
        std::println(std::cerr, "cppmcache: the cache directory {} cannot be used ({}): running without the cache", config.directory.string(), check.problem);
        return execute(request.command);
    }

    // Taken before anything is read: an input changed from here on is seen.
    const auto started = fs::file_time_type::clock::now();

    const auto program = findProgram(request.command.front());
    if (!program) {
        return bypass("program not found", request.command.front());
    }
    std::error_code error;
    const fs::path  real        = fs::canonical(*program, error);
    const auto      programInfo = error ? std::nullopt : store.fileInfo(real);
    if (!programInfo) {
        return bypass("unreadable program", request.command.front());
    }

    // A list is an input too: the command may read it, and the order of its lines with it.
    std::vector<std::string> inputs = request.inputs;
    std::ranges::copy(request.inputLists, std::back_inserter(inputs));
    for (const auto& list : request.inputLists) {
        const auto text = readFile(call.absolute(list));
        if (!text) {
            return bypass("unreadable input list", list);
        }
        std::ranges::copy(linesOf(*text), std::back_inserter(inputs));
    }
    const auto normal = [](std::vector<std::string> paths) {
        for (auto& path : paths) {
            path = fs::path{path}.lexically_normal().generic_string();
        }
        std::ranges::sort(paths);
        paths.erase(std::ranges::unique(paths).begin(), paths.end());
        return paths;
    };
    inputs             = normal(std::move(inputs));
    const auto outputs = normal(request.outputs);

    InputTree             tree;
    std::vector<fs::path> read;
    for (const auto& input : inputs) {
        const fs::path path = call.absolute(input);
        const auto     info = fs::is_regular_file(path, error) ? store.fileInfo(path) : std::nullopt;
        if (!info) {
            return bypass("an input is not a readable file", input);
        }
        tree.add("src/" + path.generic_string(), info->digest);
        read.push_back(path);
    }
    std::vector<fs::path> destinations;
    for (const auto& output : outputs) {
        const fs::path path   = call.absolute(output);
        const auto     status = fs::symlink_status(path, error);
        if (fs::exists(status) && !fs::is_regular_file(status)) {
            return bypass("an output is not a regular file", output);
        }
        // The same file under another name, through a link for instance, is that file.
        if (std::ranges::any_of(read, [&](const fs::path& input) {
                std::error_code absent;
                return input == path || fs::equivalent(input, path, absent);
            })) {
            return bypass("an output is also an input", output);
        }
        // The program would be set aside before it is started.
        std::error_code unrelated;
        if (fs::equivalent(real, path, unrelated)) {
            return bypass("an output is the program of the command", output);
        }
        // Two names of one file, through a linked directory for instance: one would replace the other.
        std::error_code unresolved;
        const fs::path  destination = fs::weakly_canonical(path, unresolved);
        if (std::ranges::any_of(destinations, [&](const fs::path& other) {
                std::error_code absent;
                return other == destination || fs::equivalent(other, destination, absent);
            })) {
            return bypass("two outputs are the same file", output);
        }
        destinations.push_back(unresolved ? path : destination);
    }

    Command command;
    command.arguments.push_back(real.filename().string());
    command.arguments.insert(command.arguments.end(), request.command.begin() + 1, request.command.end());
    // A program may behave according to the name it is called by and to where it lies: beside its
    // data, for instance.
    std::vector<NameValue> platform{
        {         "cppmcache.run",                       "1"},
        {         "cppmcache.cwd", call.cwd.generic_string()},
        {     "cppmcache.program",  programInfo->digest.hash},
        {"cppmcache.program.path",     real.generic_string()},
        {"cppmcache.program.name",   request.command.front()},
    };
    std::vector<std::string> variables = request.environment;
    std::ranges::sort(variables);
    variables.erase(std::ranges::unique(variables).begin(), variables.end());
    for (const auto& name : variables) {
        if (const auto value = environment(name.c_str())) {
            command.environment.emplace_back(name, *value);
        } else {
            platform.emplace_back("cppmcache.unset." + name, "1");
        }
    }
    command.outputPaths = outputs;
    const Action action{digestOf(command.encode()), tree.rootDigest(), platform};
    const Digest actionDigest = digestOf(action.encode());

    const std::string problem = openRemote(config, call.remote);
    if (!problem.empty()) {
        store.count("remote_error");
        call.log("remote error", problem);
    }

    bool       fromRemote = false;
    const auto known      = config.recache ? std::nullopt : call.find(actionDigest, outputs, fromRemote);
    // An input that changed since it was read: what was computed from it describes another command.
    const auto changedInput = [&]() -> std::optional<std::string> {
        std::error_code missing;
        if (fs::last_write_time(real, missing) >= started || missing) {
            return request.command.front();
        }
        for (std::size_t i = 0; i < read.size(); ++i) {
            std::error_code unreadable;
            if (fs::last_write_time(read[i], unreadable) >= started || unreadable) {
                return inputs[i];
            }
        }
        return std::nullopt;
    };
    if (known && !request.check && !changedInput() && call.restore(*known)) {
        std::cout.write(known->stdoutRaw.data(), static_cast<std::streamsize>(known->stdoutRaw.size()));
        std::cout.flush();
        std::cerr.write(known->stderrRaw.data(), static_cast<std::streamsize>(known->stderrRaw.size()));
        store.actionUsed(actionDigest);
        store.count("hit");
        if (fromRemote) {
            store.count("remote_hit");
        }
        call.log(fromRemote ? "remote hit" : "hit", actionDigest.hash);
        call.finish();
        return 0;
    }

    SetAside aside;
    for (const auto& output : outputs) {
        if (!aside.take(call.absolute(output))) {
            aside.putBack();
            return bypass("an output cannot be set aside", output);
        }
    }
    const fs::path capturedOutput = store.temporaryFile(".out");
    const fs::path capturedError  = store.temporaryFile(".err");
    std::string    captureProblem;
    const auto     exitCode = tryExecuteCaptured(request.command, capturedOutput, capturedError, captureProblem);
    if (!exitCode) {
        aside.putBack();
        return bypass("the cache directory could not hold the output of the command", captureProblem);
    }
    const std::string standardOutput = readFile(capturedOutput).value_or("");
    const std::string standardError  = readFile(capturedError).value_or("");
    fs::remove(capturedOutput, error);
    fs::remove(capturedError, error);
    std::cout.write(standardOutput.data(), static_cast<std::streamsize>(standardOutput.size()));
    std::cout.flush();
    std::cerr.write(standardError.data(), static_cast<std::streamsize>(standardError.size()));

    if (*exitCode != 0) {
        store.count("failed");
        call.log("failed", std::format("code {}", *exitCode));
        call.finish();
        return *exitCode;
    }

    // With --check and an entry: the command ran again, and must have written the same outputs.
    if (known && request.check) {
        std::vector<std::string> differing;
        for (const auto& file : known->outputFiles) {
            const auto content           = readFile(call.absolute(file.path));
            bool       permissionsDiffer = false;
#ifndef _WIN32
            if (file.mode) {
                const auto now    = fs::status(call.absolute(file.path), error).permissions() & fs::perms::all;
                permissionsDiffer = static_cast<std::uint32_t>(now) != *file.mode;
            }
#endif
            if (!content || digestOf(*content) != file.digest || permissionsDiffer) {
                differing.push_back(file.path);
            }
        }
        for (const auto& path : differing) {
            std::println(std::cerr, "cppmcache: check: {} differs from the cached output", path);
        }
        call.log(differing.empty() ? "check passed" : "check failed", actionDigest.hash);
        call.finish();
        return differing.empty() ? 0 : 1;
    }

    const auto uncacheable = [&](std::string category, std::string detail = {}) {
        const Reason reason{std::move(category), std::move(detail)};
        store.count("uncacheable");
        store.countReason("uncacheable", reason);
        call.log("uncacheable", reason.text());
        call.finish();
        return 0;
    };
    if (store.readOnly()) {
        return uncacheable("the cache directory is read-only");
    }
    if (const auto changed = changedInput()) {
        return uncacheable("input changed during the command", *changed);
    }
    ActionResult result;
    result.stdoutRaw = standardOutput;
    result.stderrRaw = standardError;
    for (const auto& output : outputs) {
        const fs::path path = call.absolute(output);
        // A hit would restore a plain file in the place of a link.
        if (fs::is_symlink(fs::symlink_status(path, error))) {
            return uncacheable("an output is a symbolic link", output);
        }
        const auto content = fs::is_regular_file(path, error) ? readFile(path) : std::nullopt;
        if (!content) {
            return uncacheable("a declared output was not written", output);
        }
        OutputFile file{output, store.casPut(*content)};
#ifndef _WIN32
        const fs::perms permissions = fs::status(path, error).permissions();
        file.executable             = (permissions & executeBits) != fs::perms::none;
        file.mode                   = static_cast<std::uint32_t>(permissions & fs::perms::all);
#endif
        result.outputFiles.push_back(std::move(file));
    }
    store.casPut(command.encode());
    store.casPut(action.encode());
    store.actionPut(actionDigest, result.encode());
    if (call.remote && !config.remoteReadOnly) {
        call.upload(actionDigest, result);
    }
    store.count("miss");
    call.log("miss", actionDigest.hash);
    call.finish();
    return 0;
}

}  // namespace cppmcache
