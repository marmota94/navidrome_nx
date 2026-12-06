#pragma once
#include "api.hpp"
#include <cstdio>
#include <cstring>

inline bool isStreamTrack(const char* path) {
    constexpr const char* prefix = "/switch/navidrome_nx/overlay-streams/";
    const size_t length = std::strlen(prefix);
    if (std::strncmp(path, prefix, length)) return false;
    const std::string name(path + length);
    return name.size() == 41 && name.substr(32) == ".nxstream"
        && name.find_first_not_of("0123456789abcdef") == 32;
}
inline Entry loadStreamTrack(const char* path, const Api& api) {
    auto file = std::unique_ptr<FILE, decltype(&std::fclose)>(std::fopen(path, "rb"), std::fclose);
    if (!file) throw ApiError("invalid_stream_track");
    char bytes[8193]; const auto count = std::fread(bytes, 1, sizeof(bytes), file.get());
    if (count == sizeof(bytes)) throw ApiError("invalid_stream_track");
    auto root = jsonOwner(json_loadb(bytes, count, JSON_REJECT_DUPLICATES, nullptr));
    if (field(root.get(), "server") != api.serverUrl() || field(root.get(), "username") != api.userName())
        throw ApiError("stream_account_changed");
    Entry entry; entry.id = field(root.get(), "id"); entry.title = field(root.get(), "title");
    const auto artist = json_string_value(json_object_get(root.get(), "artist"));
    const auto cover = json_string_value(json_object_get(root.get(), "coverArt"));
    entry.artist = artist ? artist : ""; entry.coverArt = cover ? cover : "";
    entry.duration = std::max<json_int_t>(0, json_integer_value(json_object_get(root.get(), "duration")));
    return entry;
}
