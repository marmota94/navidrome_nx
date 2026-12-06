// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "cache.hpp"
#include "stream_track.hpp"

namespace overlay {
inline constexpr const char* StreamRoot = "sdmc:/switch/navidrome_nx/overlay-streams";
inline std::string prepareStream(const Api& api, const Entry& entry, const std::string& root = StreamRoot) {
    ensureDirectory(root);
    const auto path = root + "/" + cacheKey(api, entry.id) + ".nxstream";
    auto object = jsonOwner(json_pack("{s:s,s:s,s:s,s:s,s:s,s:s,s:I}",
        "server", api.serverUrl().c_str(), "username", api.userName().c_str(),
        "id", entry.id.c_str(), "title", entry.title.c_str(), "artist", entry.artist.c_str(),
        "coverArt", entry.coverArt.c_str(), "duration", static_cast<json_int_t>(entry.duration)));
    if (!object) throw std::runtime_error("Cannot prepare stream");
    std::unique_ptr<char, decltype(&std::free)> text(json_dumps(object.get(), JSON_COMPACT), std::free);
    if (!text || std::strlen(text.get()) >= 8192) throw std::runtime_error("Stream metadata too large");
    writeAtomicFile(path, text.get()); return path;
}
inline std::string downloadedTrack(const Api& api, const Entry& entry, const std::string& root = CacheRoot) {
    const auto path = root + "/" + cacheKey(api, entry.id) + ".mp3";
    struct stat info{};
    if (::stat(path.c_str(), &info) || !S_ISREG(info.st_mode) || info.st_size <= 0 || static_cast<size_t>(info.st_size) > TrackLimit)
        throw std::runtime_error("Song is not downloaded");
    return path;
}
inline Page downloadedPage(const Api& api, Page page, const std::string& root = CacheRoot) {
    page.items.clear(); page.more = false;
    auto closeDirectory = [](DIR* dir) { closedir(dir); };
    std::unique_ptr<DIR, decltype(closeDirectory)> directory(opendir(root.c_str()), closeDirectory);
    if (!directory) {
        if (errno == ENOENT) return page;
        throw std::runtime_error("Cannot read downloaded songs");
    }
    // Cache enumeration order remains stable until downloads/eviction change it.
    size_t index = 0;
    while (auto file = readdir(directory.get())) {
        const std::string name = file->d_name;
        if (!cacheName(name)) continue;
        auto entry = readMetadata(root + "/" + name, root);
        if (entry.id.empty() || cacheKey(api, entry.id) + ".mp3" != name) continue;
        try { downloadedTrack(api, entry, root); } catch (...) { continue; }
        if (index++ < page.offset) continue;
        if (page.items.size() == PageSize) { page.more = true; break; }
        page.items.push_back(std::move(entry));
    }
    return page;
}
}
