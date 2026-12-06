// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "api.hpp"
#include "library_response.hpp"
#include <chrono>
#include <unistd.h>

namespace overlay {
constexpr size_t PageSize = 10;
enum class Collection { Favorites, Albums, Artists, ArtistAlbums, AlbumSongs, Downloaded };
struct Page {
    Collection collection = Collection::Albums;
    std::string id, title, cover;
    size_t offset = 0, focus = 0;
    bool more = false;
    std::vector<Entry> items;
};
inline std::string salt() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}
inline std::vector<Entry> slice(const std::vector<Entry>& entries, size_t offset, bool& more) {
    more = offset < entries.size() && entries.size() - offset > PageSize;
    if (offset >= entries.size()) return {};
    return {entries.begin() + offset, entries.begin() + std::min(entries.size(), offset + PageSize)};
}
inline Page browse(const Api& api, Page page, const char* responsePath = "sdmc:/switch/navidrome_nx/overlay-library.tmp") {
    const auto token = salt();
    auto get = [&](const char* endpoint, std::vector<std::string> entryPath, EntryKind kind,
                   size_t localOffset, std::vector<std::pair<std::string, std::string>> params = {}) {
        auto cleanup = [responsePath](FILE* file) { std::fclose(file); ::unlink(responsePath); };
        std::unique_ptr<FILE, decltype(cleanup)> file(std::fopen(responsePath, "w+b"), cleanup);
        if (!file) throw std::runtime_error("Cannot write temporary library response");
        api.request(endpoint, params, token, 8 * 1024 * 1024, file.get());
        if (std::fflush(file.get()) || std::fseek(file.get(), 0, SEEK_SET))
            throw std::runtime_error("Cannot read temporary library response");
        page.items = readLibraryPage(file.get(), std::move(entryPath), kind, localOffset, PageSize, page.more);
    };
    switch (page.collection) {
        case Collection::Downloaded: throw std::runtime_error("Downloaded songs use the local cache");
        case Collection::Favorites: {
            get("getStarred2", {"", "subsonic-response", "starred2", "song", "#"}, EntryKind::Song, page.offset);
            break;
        }
        case Collection::Albums: {
            get("getAlbumList2", {"", "subsonic-response", "albumList2", "album", "#"}, EntryKind::Album, 0,
                {{"type", "alphabeticalByName"}, {"size", std::to_string(PageSize + 1)}, {"offset", std::to_string(page.offset)}});
            break;
        }
        case Collection::Artists: {
            get("getArtists", {"", "subsonic-response", "artists", "index", "#", "artist", "#"}, EntryKind::Artist, page.offset);
            break;
        }
        case Collection::ArtistAlbums: {
            get("getArtist", {"", "subsonic-response", "artist", "album", "#"}, EntryKind::Album, page.offset, {{"id", page.id}});
            break;
        }
        case Collection::AlbumSongs: {
            get("getAlbum", {"", "subsonic-response", "album", "song", "#"}, EntryKind::Song, page.offset, {{"id", page.id}});
            for (auto& item : page.items) if (item.coverArt.empty()) item.coverArt = page.cover;
            break;
        }
    }
    return page;
}
inline std::string elapsed(uint32_t frames, uint32_t rate) {
    const auto seconds = rate ? frames / rate : 0;
    return std::to_string(seconds / 60) + ":" + (seconds % 60 < 10 ? "0" : "") + std::to_string(seconds % 60);
}
}
