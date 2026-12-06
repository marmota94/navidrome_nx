#pragma once
#include <algorithm>
#include <cctype>
#include <random>
#include "api.hpp"

enum class LibraryMode { Home, Albums, Artists, Songs, Favorites, ArtistAlbums, AlbumTracks, Playlists, PlaylistTracks };
enum class LibraryView { List, Grid, CoverFlow };
inline size_t libraryViewSlot(LibraryMode mode, bool favoriteSongs) {
    return mode == LibraryMode::Favorites && !favoriteSongs ? 9 : static_cast<size_t>(mode);
}
inline bool isCollection(LibraryMode mode) {
    return mode == LibraryMode::Albums || mode == LibraryMode::Artists || mode == LibraryMode::Songs;
}
inline int compareNames(const std::string& a, const std::string& b) {
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        const auto left = std::tolower(static_cast<unsigned char>(a[i]));
        const auto right = std::tolower(static_cast<unsigned char>(b[i]));
        if (left != right) return left < right ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : a.size() < b.size() ? -1 : 1;
}
inline std::string lowered(const std::string& text) {
    std::string result(text);
    for (auto& c : result) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
}
// Lowercases each name once instead of on every comparison; catalogs reach 50,000 entries.
inline void sortEntries(std::vector<Entry>& entries, EntryKind kind, int order) {
    struct Key { std::string title, artist; size_t index; };
    std::vector<Key> keys;
    keys.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        keys.push_back({lowered(entries[i].title), kind == EntryKind::Artist ? std::string() : lowered(entries[i].artist), i});
    std::stable_sort(keys.begin(), keys.end(), [&entries, kind, order](const Key& a, const Key& b) {
        const auto& left = entries[a.index], & right = entries[b.index];
        if (kind == EntryKind::Artist) {
            const auto title = a.title.compare(b.title);
            if (title) return order == 1 ? title > 0 : title < 0;
        } else {
            const auto artist = a.artist.compare(b.artist);
            if (order == 1 && artist) return artist < 0;
            if (order == 2 && left.created != right.created) return left.created > right.created;
            const auto title = a.title.compare(b.title);
            if (title) return title < 0;
        }
        return left.id < right.id;
    });
    std::vector<Entry> sorted;
    sorted.reserve(entries.size());
    for (const auto& key : keys) sorted.push_back(std::move(entries[key.index]));
    entries = std::move(sorted);
}
inline void sortAlbums(std::vector<Entry>& entries, int order) { sortEntries(entries, EntryKind::Album, order); }
template<class Generator> std::vector<Entry> shuffledFavorites(std::vector<Entry> songs, Generator& generator) {
    std::shuffle(songs.begin(), songs.end(), generator);
    return songs;
}
