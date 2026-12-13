#pragma once
#include <jansson.h>
#include <cctype>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

struct HttpError { int status; };
inline constexpr size_t RemoteCommandBodyLimit = 80 * 1024;
struct RemoteRequest {
    std::string method, path, body;
    std::map<std::string, std::string> headers;
};
inline bool parseRemoteRequest(const std::string& wire, RemoteRequest& request) {
    const auto end = wire.find("\r\n\r\n");
    if (end == std::string::npos) { if (wire.size() > 8192) throw HttpError{413}; return false; }
    if (end > 8192) throw HttpError{413};
    const auto first = wire.find("\r\n");
    const auto space = wire.find(' '), second = wire.find(' ', space + 1);
    if (first == std::string::npos || space == std::string::npos || second == std::string::npos || second > first)
        throw HttpError{400};
    const auto version = wire.substr(second + 1, first - second - 1);
    if (version != "HTTP/1.1" && version != "HTTP/1.0") throw HttpError{400};
    request = {};
    request.method = wire.substr(0, space); request.path = wire.substr(space + 1, second - space - 1);
    if (request.path.empty() || request.path[0] != '/' || request.path.size() > 256) throw HttpError{400};
    for (size_t start = first + 2; start < end;) {
        const auto next = wire.find("\r\n", start);
        const auto colon = wire.find(':', start);
        if (next == std::string::npos || colon == std::string::npos || colon >= next || colon == start) throw HttpError{400};
        auto name = wire.substr(start, colon - start);
        for (auto& c : name) {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') throw HttpError{400};
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        auto value = wire.substr(colon + 1, next - colon - 1);
        const auto a = value.find_first_not_of(" \t"), b = value.find_last_not_of(" \t");
        value = a == std::string::npos ? "" : value.substr(a, b - a + 1);
        for (auto c : value) if (static_cast<unsigned char>(c) < 32 && c != '\t') throw HttpError{400};
        if (!request.headers.emplace(name, value).second) throw HttpError{400};
        start = next + 2;
    }
    if (request.headers.count("transfer-encoding")) throw HttpError{400};
    size_t length = 0;
    auto cl = request.headers.find("content-length");
    if (cl != request.headers.end()) {
        if (cl->second.empty()) throw HttpError{400};
        for (char c : cl->second) {
            if (c < '0' || c > '9') throw HttpError{400};
            length = length * 10 + static_cast<size_t>(c - '0');
            if (length > (request.path == "/api/command" ? RemoteCommandBodyLimit : 2048)) throw HttpError{413};
        }
    }
    if (request.method == "POST" && cl == request.headers.end()) throw HttpError{411};
    if (wire.size() < end + 4 + length) return false;
    if (wire.size() != end + 4 + length) throw HttpError{400};
    request.body = wire.substr(end + 4, length);
    return true;
}
inline bool remoteSameOrigin(const RemoteRequest& request, const std::string& host) {
    const auto h = request.headers.find("host");
    const auto origin = request.headers.find("origin");
    return h != request.headers.end() && h->second == host
        && (origin == request.headers.end() || origin->second == "http://" + host);
}
inline bool remotePairingCodeValid(const std::string& code) {
    return code.size() == 6 && code.find_first_not_of("0123456789") == std::string::npos;
}
inline std::string parseRemotePairingCode(const std::string& body) {
    auto root = json_loadb(body.data(), body.size(), JSON_REJECT_DUPLICATES, nullptr);
    const auto value = json_object_get(root, "code");
    const auto text = json_string_value(value);
    const std::string code = text ? std::string(text, json_string_length(value)) : "";
    json_decref(root);
    if (!remotePairingCodeValid(code)) throw HttpError{400};
    return code;
}
inline bool remoteCredentialsEqual(const std::string& actual, const std::string& expected) {
    if (actual.size() != expected.size()) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < expected.size(); ++i) difference |= static_cast<unsigned char>(actual[i] ^ expected[i]);
    return difference == 0;
}
inline bool remoteAuthorized(const RemoteRequest& request, const std::string& token, const std::string& host) {
    if (!remoteSameOrigin(request, host)) return false;
    const auto auth = request.headers.find("authorization");
    return auth != request.headers.end() && remoteCredentialsEqual(auth->second, "Bearer " + token);
}

struct RemoteCommand {
    std::string action, value, searchType = "song";
    json_int_t revision = 0, position = 0, destination = 0;
    std::string receipt{}, kind{}, mode{}, name{}, sourceId{}, targetId{};
    std::vector<std::string> ids{};
    unsigned minutes = 0, percent = 0;
    bool checkedRevision = false, muted = false, guest = false;
};
inline RemoteCommand parseRemoteCommand(const std::string& body) {
    if (body.size() > RemoteCommandBodyLimit) throw HttpError{413};
    auto root = json_loadb(body.data(), body.size(), JSON_REJECT_DUPLICATES, nullptr);
    if (!json_is_object(root)) { json_decref(root); throw HttpError{400}; }
    auto action = json_string_value(json_object_get(root, "action"));
    RemoteCommand command{action ? action : "", ""};
    if (action && json_string_length(json_object_get(root, "action")) != command.action.size()) { json_decref(root); throw HttpError{400}; }
    auto reject = [&] { json_decref(root); throw HttpError{400}; };
    auto field = [&](const char* name, size_t limit, bool required = false) {
        const auto item = json_object_get(root, name);
        if (!item && !required) return std::string{};
        const auto value = json_string_value(item);
        if (!value || json_string_length(item) > limit || json_string_length(item) != std::string(value).size()
            || (required && !*value)) reject();
        return std::string(value);
    };
    auto number = [&](const char* name) {
        auto item = json_object_get(root, name);
        if (!json_is_integer(item) || json_integer_value(item) < 0) reject();
        return json_integer_value(item);
    };
    command.receipt = field("receipt", 64);
    for (const auto c : command.receipt)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') reject();
    command.kind = field("kind", 16);
    command.mode = field("mode", 16);
    if (!command.kind.empty() && command.kind != "album" && command.kind != "artist" && command.kind != "playlist") reject();
    const bool hasBatch = command.action == "enqueue_batch" || command.action == "playlist_append";
    if (!hasBatch && body.size() > 2048) { json_decref(root); throw HttpError{413}; }
    if (hasBatch) {
        const auto list = json_object_get(root, "ids");
        if (!json_is_array(list) || !json_array_size(list) || json_array_size(list) > 50) reject();
        size_t index;
        json_t* item;
        json_array_foreach(list, index, item) {
            const auto id = json_string_value(item);
            if (!id || !*id || json_string_length(item) > 256 || std::string(id).size() != json_string_length(item)) reject();
            command.ids.emplace_back(id);
        }
    }
    if (json_object_get(root, "revision")) {
        command.checkedRevision = true;
        command.revision = number("revision");
    }
    if (command.action == "enqueue_batch") {
        if (command.mode != "next" && command.mode != "append") reject();
    } else if (command.action == "playlist_append" || command.action == "playlist_rename" || command.action == "playlist_reorder") {
        command.value = field("id", 256, true);
        if (command.action == "playlist_rename") command.name = field("name", 128, true);
        if (command.action == "playlist_reorder") {
            command.position = number("position");
            command.destination = number("destination");
            command.sourceId = field("sourceId", 256, true);
            command.targetId = field("targetId", 256, true);
        }
    } else if (command.action == "song_radio" || command.action == "shuffle_upcoming") {
        if (!command.checkedRevision) reject();
        if (command.action == "song_radio") command.value = field("id", 256, true);
    } else if (command.action == "repeat") {
        if (command.mode != "off" && command.mode != "one" && command.mode != "queue") reject();
    } else if (command.action == "sleep_timer") {
        if (command.mode == "minutes") {
            const auto minutes = number("minutes");
            if (minutes != 15 && minutes != 30 && minutes != 60) reject();
            command.minutes = static_cast<unsigned>(minutes);
        } else if (command.mode != "off" && command.mode != "track" && command.mode != "queue") reject();
    } else if (command.action == "volume") {
        const auto percent = number("percent");
        if (percent > 100) reject();
        command.percent = static_cast<unsigned>(percent);
    } else if (command.action == "mute") {
        const auto muted = json_object_get(root, "muted");
        if (!json_is_boolean(muted)) reject();
        command.muted = json_is_true(muted);
    } else if (command.action == "queue_play" || command.action == "queue_remove" || command.action == "queue_up"
        || command.action == "queue_down" || command.action == "queue_move") {
        if (!command.checkedRevision) reject();
        command.position = number("position");
        if (command.action == "queue_move") command.destination = number("destination");
    } else if (command.action == "queue_clear" || command.action == "queue_undo" || command.action == "queue_save") {
        if (!command.checkedRevision) reject();
        if (command.action == "queue_save") command.value = field("name", 128, true);
    } else if (command.action == "seek") {
        command.position = number("position");
        command.value = field("id", 256, true);
    } else if (command.action == "search") {
        command.value = field("query", 512);
        if (!json_object_get(root, "query")) reject();
        if (json_object_get(root, "type")) command.searchType = field("type", 16, true);
        if (command.searchType != "song" && command.searchType != "artist"
            && command.searchType != "album" && command.searchType != "all") reject();
    } else if (command.action == "play" || command.action == "open" || command.action == "lyrics"
        || command.action == "enqueue" || command.action == "play_favorite" || command.action == "play_now"
        || command.action == "play_next" || command.action == "collection" || command.action == "star"
        || command.action == "unstar") {
        command.value = field("id", 256, true);
        if (command.action == "collection" && ((command.kind != "album" && command.kind != "playlist")
            || (command.mode != "play" && command.mode != "shuffle" && command.mode != "next" && command.mode != "append"))) reject();
    } else if (command.action == "library") {
        if (command.kind.empty()) reject();
        if (json_object_get(root, "position")) command.position = number("position");
        if (command.position > 50000) reject();
    } else if (command.action != "previous" && command.action != "next" && command.action != "toggle"
        && command.action != "stop" && command.action != "favorites" && command.action != "shuffle"
        && command.action != "browse_back" && command.action != "home" && command.action != "resume_listening"
        && command.action != "guest_enable" && command.action != "guest_disable") {
        reject();
    }
    json_decref(root);
    return command;
}

inline bool remoteGuestCanRun(const RemoteCommand& command) {
    return command.action == "search" || command.action == "library" || command.action == "open"
        || command.action == "home" || command.action == "favorites" || command.action == "enqueue"
        || (command.action == "enqueue_batch" && command.mode == "append");
}
