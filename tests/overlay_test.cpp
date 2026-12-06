#include "../overlay/source/playback_files.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

int main(int argc, char** argv) {
    assert(argc == 2);
    auto config = jsonOwner(json_pack("{s:s,s:s,s:s}", "server", argv[1], "username", "a user+&", "password", "s3cret"));
    Api api(config.get());
    auto root = std::filesystem::temp_directory_path() / ("navidrome-overlay-" + std::to_string(getpid()));
    std::filesystem::remove_all(root); std::filesystem::create_directory(root);
    std::set<std::string> protectedFiles;
    Entry entry; entry.id = "../../track /&"; entry.title = "Song / á"; entry.artist = "Artist"; entry.coverArt = "cover /&";
    auto path = overlay::cacheTrack(api, entry, protectedFiles, root.string());
    assert(std::filesystem::path(path).parent_path() == root);
    assert(overlay::cacheName(std::filesystem::path(path).filename()));
    assert(!overlay::cacheName("../../track.mp3") && !overlay::cacheName(std::string(32, 'G') + ".mp3"));
    assert(protectedFiles.count(path));
    std::ifstream file(path); std::string bytes((std::istreambuf_iterator<char>(file)), {});
    assert(bytes == "fake mp3");
    auto metadata = overlay::readMetadata(path, root.string());
    assert(metadata.id == entry.id && metadata.title == entry.title && metadata.coverArt == entry.coverArt);
    auto downloads = overlay::downloadedPage(api, {}, root.string());
    assert(downloads.items.size() == 1 && downloads.items.front().id == entry.id);
    assert(overlay::downloadedTrack(api, entry, root.string()) == path);
    Api offline(config.get()); offline.cancel();
    assert(overlay::downloadedPage(offline, {}, root.string()).items.size() == 1);
    assert(overlay::downloadedTrack(offline, entry, root.string()) == path);
    const auto streamPath = overlay::prepareStream(api, entry, root.string());
    const auto streamed = loadStreamTrack(streamPath.c_str(), api);
    assert(streamed.id == entry.id && streamed.title == entry.title);
    std::ifstream descriptor(streamPath); const std::string descriptorText((std::istreambuf_iterator<char>(descriptor)), {});
    assert(descriptorText.find("s3cret") == std::string::npos && descriptorText.find("/rest/") == std::string::npos);
    assert(isStreamTrack((std::string("/switch/navidrome_nx/overlay-streams/") + std::string(32, 'a') + ".nxstream").c_str()));
    assert(!isStreamTrack("/tmp/test.nxstream"));
    assert(overlay::readMetadata(root.string() + "/../secret.mp3", root.string()).id.empty());
    assert(overlay::readMetadata("/etc/passwd", root.string()).id.empty());
    auto samePath = overlay::cacheTrack(api, entry, protectedFiles, root.string());
    assert(samePath == path);
    auto originalKey = overlay::cacheKey(api, entry.id);
    json_object_set_new(config.get(), "username", json_string("other")); Api other(config.get());
    assert(overlay::cacheKey(other, entry.id) != originalKey);
    assert(overlay::downloadedPage(other, {}, root.string()).items.empty());
    bool wrongAccount = false;
    try { loadStreamTrack(streamPath.c_str(), other); } catch (const ApiError&) { wrongAccount = true; }
    assert(wrongAccount);
    bool full = false;
    try { overlay::reserveCache(root.string(), protectedFiles, overlay::CacheLimit); } catch (...) { full = true; }
    assert(full && std::filesystem::exists(path));
    std::ofstream(root / "keep.txt") << "unrelated";
    std::ofstream(path + ".part") << "interrupted download";
    overlay::reserveCache(root.string(), {}, overlay::CacheLimit);
    assert(!std::filesystem::exists(path + ".part"));
    assert(!std::filesystem::exists(path) && !std::filesystem::exists(path + ".json"));
    assert(std::filesystem::exists(root / "keep.txt"));
    api.cancel(); bool cancelled = false;
    try { overlay::cacheTrack(api, entry, protectedFiles, root.string()); } catch (...) { cancelled = true; }
    assert(cancelled && !std::filesystem::exists(path) && !std::filesystem::exists(path + ".part"));
    json_object_set_new(config.get(), "username", json_string("a user+&")); Api library(config.get());
    overlay::Page page; page.collection = overlay::Collection::Favorites;
    const auto favoritesPath = (root / "favorites.tmp").string();
    auto favorites = overlay::browse(library, page, favoritesPath.c_str());
    assert(favorites.items.size() == 1 && favorites.items[0].id == "favorite-track" && !favorites.more);
    assert(!std::filesystem::exists(favoritesPath));
    json_object_set_new(config.get(), "username", json_string("large-favorites"));
    Api largeLibrary(config.get()); page.offset = 4995;
    const auto largeFavorites = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(largeFavorites.items.size() == 5 && !largeFavorites.more && largeFavorites.items.front().id == "favorite-4995");
    assert(!std::filesystem::exists(favoritesPath));
    page.collection = overlay::Collection::Artists; page.offset = 995;
    auto spanningIndices = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(spanningIndices.items.size() == 10 && spanningIndices.more);
    assert(spanningIndices.items.front().id == "artist-995" && spanningIndices.items.back().id == "artist-1004");
    assert(spanningIndices.items.front().kind == EntryKind::Artist && spanningIndices.items.front().title == "Artist 995");
    page.offset = 4995;
    auto lastArtists = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(lastArtists.items.size() == 5 && !lastArtists.more);
    page.collection = overlay::Collection::ArtistAlbums; page.id = "artist /&";
    auto lastAlbums = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(lastAlbums.items.size() == 5 && !lastAlbums.more && lastAlbums.items.front().id == "album-4995");
    assert(lastAlbums.items.front().kind == EntryKind::Album && lastAlbums.items.front().artist == "Artist");
    assert(!std::filesystem::exists(favoritesPath));
    page.collection = overlay::Collection::Albums; page.offset = 10;
    auto albumPage = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(albumPage.items.size() == 10 && albumPage.more && albumPage.items.front().id == "album-10");
    page.offset = 20; albumPage = overlay::browse(largeLibrary, page, favoritesPath.c_str());
    assert(albumPage.items.size() == 1 && !albumPage.more && albumPage.items.front().id == "album-20");
    page.collection = overlay::Collection::Favorites;
    largeLibrary.cancel(); bool favoritesCancelled = false;
    try { overlay::browse(largeLibrary, page, favoritesPath.c_str()); }
    catch (const ApiError&) { favoritesCancelled = true; }
    assert(favoritesCancelled && !std::filesystem::exists(favoritesPath));
    page.offset = 0;
    auto readFavorites = [](FILE* input, size_t offset, size_t count, bool& more) {
        return overlay::readLibraryPage(input, {"", "subsonic-response", "starred2", "song", "#"}, EntryKind::Song, offset, count, more);
    };
    // A response much larger than the old 512 KiB cap must retain only a page.
    auto large = std::unique_ptr<FILE, decltype(&std::fclose)>(std::tmpfile(), std::fclose);
    assert(large);
    std::fputs("{\"subsonic-response\":{\"status\":\"ok\",\"starred2\":{\"album\":[{\"id\":\"ignored\"}],\"song\":[", large.get());
    const std::string padding(1024, 'x');
    for (int i = 0; i < 5000; ++i)
        std::fprintf(large.get(), "%s{\"id\":\"song-%d\",\"title\":\"Title %d\",\"artist\":\"Artist\",\"duration\":123,\"ignored\":\"%s\"}", i ? "," : "", i, i, padding.c_str());
    std::fputs("]}}}", large.get());
    std::rewind(large.get()); bool largeMore = false;
    auto largePage = readFavorites(large.get(), 4980, 10, largeMore);
    assert(largePage.size() == 10 && largeMore && largePage.front().id == "song-4980" && largePage.back().id == "song-4989");
    assert(largePage.front().duration == 123 && largePage.front().artist == "Artist");
    std::rewind(large.get());
    auto lastPage = readFavorites(large.get(), 4995, 10, largeMore);
    assert(lastPage.size() == 5 && !largeMore && lastPage.front().id == "song-4995");
    auto invalid = std::unique_ptr<FILE, decltype(&std::fclose)>(std::tmpfile(), std::fclose);
    std::fputs("{\"subsonic-response\":{\"status\":\"failed\",\"error\":{\"code\":40}}}", invalid.get());
    std::rewind(invalid.get()); bool denied = false;
    try { readFavorites(invalid.get(), 0, 10, largeMore); }
    catch (const ApiError& error) { denied = error.key == "subsonic" && error.detail == "40"; }
    assert(denied);
    page.collection = overlay::Collection::Albums;
    assert(overlay::browse(library, page, favoritesPath.c_str()).items[0].id == "id /&");
    page.collection = overlay::Collection::Artists;
    auto artists = overlay::browse(library, page, favoritesPath.c_str());
    assert(artists.items.size() == 10 && artists.more && artists.items[0].kind == EntryKind::Artist);
    page.offset = 10; auto second = overlay::browse(library, page, favoritesPath.c_str());
    assert(second.items.size() == 3 && !second.more && second.items[0].id == "artist-10");
    page = {}; page.collection = overlay::Collection::ArtistAlbums; page.id = "artist /&";
    assert(overlay::browse(library, page, favoritesPath.c_str()).items[0].kind == EntryKind::Album);
    page.collection = overlay::Collection::AlbumSongs; page.id = "id /&"; page.cover = "fallback-cover";
    auto songs = overlay::browse(library, page, favoritesPath.c_str());
    assert(songs.items[0].id == "track" && songs.items[0].coverArt == "fallback-cover");
    bool more = false; assert(overlay::slice(songs.items, SIZE_MAX, more).empty() && !more);
    assert(overlay::elapsed(44100 * 65, 44100) == "1:05" && overlay::elapsed(4000, 0) == "0:00");
    std::filesystem::remove_all(root);
    std::cout << "Overlay browsing, cache, account separation and cancellation checks passed\n";
}
