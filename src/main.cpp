#ifdef __SWITCH__
#include <switch.h>
#else
#include <sys/random.h>
#endif
#include <aurore.hpp>
#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
#include <chrono>
#include <future>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <utility>
#include "api.hpp"
#include "playback_clock.hpp"
#include "music_surface.hpp"
#include "album_grid.hpp"
#include "lyrics_screen.hpp"
#include "settings_screen.hpp"
#include "library_logic.hpp"
#include "remote_server.hpp"
#include "home_rail.hpp"
#include "login_screen.hpp"
#include "waveform_view.hpp"
#include "audio_details.hpp"
#include "catalog.hpp"
#include "cover_flow.hpp"
#include "song_cache.hpp"
#include "stream_rwops.hpp"
#include "listening_session.hpp"
#include "playback_options.hpp"

static std::string localizedError(const std::exception& error) {
    if (const auto* api = dynamic_cast<const ApiError*>(&error))
        return aurore::getStr("app/error/" + api->key, api->detail);
    return error.what(); // Preserve technical details from SDL and the runtime.
}

static std::string artist(const Entry& entry) {
    return entry.artist.empty() ? aurore::getStr("app/unknown_artist") : entry.artist;
}

static const char* remoteKind(EntryKind kind) {
    switch (kind) {
        case EntryKind::Album: return "album";
        case EntryKind::Artist: return "artist";
        case EntryKind::Playlist: return "playlist";
        default: return "song";
    }
}

static json_t* remoteEntry(const Entry& entry, const std::string& unknownArtist) {
    return json_pack("{s:s,s:s,s:s,s:s,s:I,s:I,s:s,s:s,s:b}", "id", entry.id.c_str(), "title", entry.title.c_str(),
        "artist", (entry.kind == EntryKind::Song && entry.artist.empty() ? unknownArtist : entry.artist).c_str(),
        "kind", remoteKind(entry.kind), "duration", static_cast<json_int_t>(entry.duration),
        "count", static_cast<json_int_t>(entry.songCount), "albumId", entry.albumId.c_str(),
        "artistId", entry.artistId.c_str(), "starred", entry.starred);
}

static void fillRandomBytes(void* bytes, size_t size) {
#ifdef __SWITCH__
    randomGet(bytes, size);
#else
    size_t received = 0;
    while (received < size) {
        auto result = ::getrandom(static_cast<char*>(bytes) + received, size - received, 0);
        if (result < 0 && errno == EINTR) continue;
        if (result <= 0) throw std::runtime_error("random_source");
        received += result;
    }
#endif
}
// Set from the audio thread when a track ends, so polling never takes the mixer lock
// while a streamed read may be waiting for the network.
static std::atomic<bool> musicFinished{false};

static std::string salt() {
    unsigned char random[16];
    fillRandomBytes(random, sizeof(random));
    std::string text;
    for (auto byte : random) {
        text += "0123456789abcdef"[byte >> 4];
        text += "0123456789abcdef"[byte & 15];
    }
    return text;
}

static std::string makeRemotePairingCode() {
    // Discard the incomplete range so every six-digit code is equally likely.
    constexpr uint32_t options = 1000000;
    constexpr uint32_t limit = UINT32_MAX / options * options;
    uint32_t value;
    do { fillRandomBytes(&value, sizeof(value)); } while (value >= limit);
    return std::to_string(options + value % options).substr(1);
}

class App : public aurore::Activity {
    AppUpdater updater;
    std::unique_ptr<Api> api;
    aurore::Label* status = nullptr;
    aurore::ScrollingFrame* scroll = nullptr;
    MusicButton* reload = nullptr;
    MusicButton *back = nullptr, *pagePrevious = nullptr, *pageNext = nullptr;
    MusicButton *previous = nullptr, *pause = nullptr, *next = nullptr, *stopButton = nullptr;
    aurore::Label *heading = nullptr, *libraryInfo = nullptr, *playerState = nullptr;
    aurore::Label *trackTitle = nullptr, *trackArtist = nullptr, *queueInfo = nullptr, *time = nullptr;
    aurore::Rectangle* progress = nullptr;
    aurore::Label *sourceInfo = nullptr, *pageIndicator = nullptr;
    aurore::Box* pagination = nullptr;
    MusicButton* viewToggle = nullptr;
    Catalog artistCatalog, songCatalog;
    std::array<LibraryView, 10> libraryViews{{LibraryView::List, LibraryView::Grid, LibraryView::List, LibraryView::List,
        LibraryView::List, LibraryView::Grid, LibraryView::List, LibraryView::List, LibraryView::List, LibraryView::Grid}};
    std::array<std::string, 10> flowSelections{};
    int artistParentOffset = 0;
    std::string selectedArtistId;
    Entry openedAlbum, openedPlaylist;
    std::vector<Entry> playlists;
    bool playlistsLoaded = false;
    int playlistParentOffset = 0;
    MusicButton* playlistsNav = nullptr;
    aurore::Box* playerPanel = nullptr;
    MusicButton *favorites = nullptr, *favoriteKind = nullptr, *lyricsButton = nullptr;
    MusicButton *albumsNav = nullptr, *lyricsNav = nullptr;
    aurore::Image* playerCover = nullptr;
    std::vector<std::pair<std::string, aurore::Image*>> coverTargets;
    struct CachedCover { std::vector<char> bytes; size_t lastUsed; };
    std::map<std::string, CachedCover> coverCache;
    size_t coverAccess = 0;
    std::vector<std::future<std::pair<std::string, std::vector<char>>>> coverJobs;
    std::set<std::string> coverRequests;
    static constexpr size_t CoverJobLimit = 3, CoverDecodesPerFrame = 3, CoverCacheLimit = 64;
    std::string playerCoverId;
    LyricsScreen* lyricsScreen = nullptr;
    bool reloadLyrics = false, logoutRequested = false;
    std::future<SongLyrics> lyricsJob;
    std::string lyricsRequested, lyricsLoading, lyricsTrack, lyricsError;
    SongLyrics currentLyrics;
    std::shared_ptr<const RemoteDocument> remoteLyricsDocument;
    size_t remoteLyricsRevision = 0;
    SettingsScreen* settingsScreen = nullptr;
    LoginScreen* loginScreen = nullptr;
    bool loginRequested = false, loginSavedRequested = false;
    RemoteServer remote;
    std::string remoteError, remoteNotice;
    std::vector<Entry> remoteResults;
    std::vector<Entry> remoteFavoriteTracks;
    struct RemoteParent { std::vector<Entry> entries; std::string title; std::optional<Entry> detail; };
    std::optional<Entry> remoteDetail;
    std::shared_ptr<const RemoteDocument> remoteArt, remoteDetailArt;
    std::string remoteArtId, remoteDetailArtId;
    size_t remoteArtRevision = 0;
    std::vector<Entry> remoteRecent, remoteNewest;
    bool remoteHomeLoaded = false, remoteMore = false;
    json_int_t remoteOffset = 0;
    std::deque<std::pair<std::string, std::string>> remoteReceipts;
    std::string remoteReceipt, remoteReceiptAction;
    std::deque<std::shared_ptr<const RemoteDocument>> remoteResultDocuments;
    struct QueueUndo {
        std::vector<Entry> tracks;
        size_t position, expectedPosition;
        json_int_t revision;
    };
    std::optional<QueueUndo> queueUndo;
    std::map<std::string, bool> remoteStars;
    std::vector<RemoteParent> remoteParents;
    std::shared_ptr<const RemoteFavoritePages> remoteFavoritePages;
    size_t remoteFavoriteRevision = 0;
    bool remoteResultsSet = false, remoteInlineResults = true, suppressPlayback = false;
    std::string remoteView;
    std::chrono::steady_clock::time_point remotePublished{};
    aurore::Box *sidebar = nullptr, *library = nullptr;
    aurore::Label *clockLabel = nullptr, *brandTitle = nullptr, *tagline = nullptr;
    MusicButton *collapseButton = nullptr, *artistsNav = nullptr, *songsNav = nullptr, *settingsNav = nullptr;
    MusicButton *searchButton = nullptr, *orderButton = nullptr, *shuffleButton = nullptr, *clearSearch = nullptr;
    std::vector<std::pair<MusicButton*, std::pair<std::string, std::string>>> menuLabels;
    std::vector<Entry> displayEntries, searchAlbums, artistAlbums;
    MusicButton* homeNav = nullptr;
    HomeSections homeSections{};
    bool homeLoaded = false;
    size_t homeSelectedRow = 0, homeSelectedItem = 0;
    LibraryMode mode = LibraryMode::Home;
    LibraryMode returnMode = LibraryMode::Albums;
    int returnOffset = 0, albumOrder = 0;
    std::string albumQuery, selectedArtist;
    bool searchCacheValid = false, needsRerender = false;
    aurore::View* preserveFocus = nullptr;
    std::string lastClock;

    std::vector<Entry> favoriteAlbums, favoriteTracks;
    bool favoritesMode = false, favoriteSongs = false, lyricsView = false, favoritesLoaded = false;
    std::vector<Entry> cachedAlbums;
    std::vector<std::pair<std::string, aurore::Box*>> trackRows;
    std::string selectedAlbum;
    PlaybackClock clock;
    AudioWaveform waveform;
    AudioEqualizer equalizer;
    PlaybackOptions playbackOptions;
    unsigned playbackVolume = 100;
    bool playbackMuted = false;
    std::atomic<unsigned> outputVolume{100};
    std::optional<ListeningSession> savedListening;
    std::filesystem::path listeningFile;
    std::future<bool> listeningWrite;
    std::chrono::steady_clock::time_point nextListeningWrite{};
    bool listeningQueueTouched = false;
    json_int_t writtenQueueRevision = -1;
    size_t writtenTrack = 0;
    long long writtenElapsed = 0, stoppedElapsed = 0;
    std::string stoppedTrackId;

    static void postMix(void* context, Uint8* stream, int length) {
        auto& app = *static_cast<App*>(context);
        if (length <= 0) return;
        auto* samples = reinterpret_cast<int16_t*>(stream);
        const auto count = static_cast<size_t>(length) / sizeof(int16_t);
        app.equalizer.process(samples, count);
        const auto volume = static_cast<int>(app.outputVolume.load(std::memory_order_relaxed));
        if (!volume) std::fill_n(samples, count, 0);
        else if (volume < 100) for (size_t index = 0; index < count; ++index)
            samples[index] = static_cast<int16_t>(samples[index] * volume / 100);
        AudioWaveform::postMix(&app.waveform, stream, length);
    }
    long long lastSecond = -1;
    bool viewingAlbums = true, restoreAlbums = false, checkLayout = false;
    NVGcolor accent, muted, panel;
    std::future<std::function<void()>> job;
    std::vector<Entry> queue;
    json_int_t queueRevision = 0;
    std::shared_ptr<const RemoteDocument> remoteQueueDocument;
    Mix_Music* music = nullptr;
    std::shared_ptr<StreamBuffer> stream;
    std::future<void> pauseJob;
    bool paused = false, requestedMixerPause = false;
    bool streamFailed = false;
    // Cancelled downloads finish on their own thread; they are joined once done.
    std::vector<std::shared_ptr<StreamBuffer>> retiredStreams;
    size_t current = 0;
    int offset = 0;
    bool audioReady = false;

    aurore::Image* cover(aurore::Box* parent, float size) {
        auto image = new aurore::Image();
        image->setDimensions(size, size);
        image->setShrink(0);
        image->setMarginRight(12);
        image->setBackgroundColor(panel);
        parent->addView(image);
        return image;
    }
    void waitCoverJobs() {
        for (auto& cover : coverJobs) { cover.wait(); try { cover.get(); } catch (...) {} }
        coverJobs.clear(); coverRequests.clear();
    }
    void requestCover(const std::string& id, const std::string& key, bool hero) {
        if (!api || coverJobs.size() >= CoverJobLimit || !coverRequests.insert(key).second) return;
        coverJobs.push_back(std::async(std::launch::async, [this, id, key, hero] {
            std::vector<char> bytes;
            try { bytes = api->request("getCoverArt", {{"id", id}, {"size", hero ? "768" : "256"}}, salt(), 512 * 1024); }
            catch (const std::exception&) {}
            return std::make_pair(key, std::move(bytes));
        }));
    }
    void pollCovers() {
        for (auto cover = coverJobs.begin(); cover != coverJobs.end();) {
            if (cover->wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++cover; continue; }
            auto result = cover->get();
            cover = coverJobs.erase(cover);
            coverRequests.erase(result.first);
            if (coverCache.size() >= CoverCacheLimit && !coverCache.count(result.first)) {
                const auto playerKey = "768:" + playerCoverId;
                auto oldest = coverCache.end();
                for (auto candidate = coverCache.begin(); candidate != coverCache.end(); ++candidate) {
                    if (candidate->first != playerKey &&
                        (oldest == coverCache.end() || candidate->second.lastUsed < oldest->second.lastUsed))
                        oldest = candidate;
                }
                coverCache.erase(oldest);
            }
            coverCache.insert_or_assign(result.first, CachedCover{std::move(result.second), ++coverAccess});
        }
        size_t decoded = 0;
        // Decoding is capped per frame so a full Home screen does not stall one frame.
        auto visit = [&](const std::string& id, aurore::Image* image, bool hero) {
            if (id.empty() || image->getTexture()) return;
            if (!hero && (lyricsScreen || image->getY() + image->getHeight() < scroll->getY()
                || image->getY() > scroll->getY() + scroll->getHeight())) return;
            const auto key = std::string(hero ? "768:" : "256:") + id;
            auto cached = coverCache.find(key);
            if (cached != coverCache.end()) {
                auto& entry = cached->second;
                if (entry.bytes.empty()) return;
                if (decoded == CoverDecodesPerFrame) return;
                ++decoded;
                entry.lastUsed = ++coverAccess;
                if (!loadCover(image, reinterpret_cast<const unsigned char*>(entry.bytes.data()), static_cast<int>(entry.bytes.size())))
                    entry.bytes.clear();
                return;
            }
            requestCover(id, key, hero);
        };
        visit(playerCoverId, playerCover, true);
        for (const auto& target : coverTargets) visit(target.first, target.second, false);
    }
    void refreshLibrary() {
        if (job.valid()) return;
        preserveFocus = reload;
        if (mode == LibraryMode::Home) loadHome(true);
        else if (mode == LibraryMode::Favorites) loadFavorites(favoriteSongs, true);
        else if (mode == LibraryMode::Artists) { artistCatalog.loaded = false; loadArtists(offset); }
        else if (mode == LibraryMode::Songs) { songCatalog.loaded = false; loadSongs(offset); }
        else if (mode == LibraryMode::ArtistAlbums) { Entry entry; entry.id = selectedArtistId; entry.title = selectedArtist; loadArtist(entry); }
        else if (mode == LibraryMode::AlbumTracks) loadAlbum(openedAlbum);
        else if (mode == LibraryMode::Playlists) loadPlaylists(true);
        else if (mode == LibraryMode::PlaylistTracks) loadPlaylist(openedPlaylist);
        else { searchCacheValid = false; loadAlbums(offset); }
    }
    void updateNavigation() {
        const bool busy = job.valid();
        for (auto view : {homeNav, playlistsNav, reload, favorites, favoriteKind, albumsNav, artistsNav, songsNav, searchButton, clearSearch, orderButton, viewToggle, shuffleButton})
            if (view) enable(view, !busy);
        homeNav->setStyle(mode == LibraryMode::Home ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        albumsNav->setStyle(mode == LibraryMode::Albums || (mode == LibraryMode::AlbumTracks && returnMode != LibraryMode::ArtistAlbums) ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        artistsNav->setStyle(mode == LibraryMode::Artists || mode == LibraryMode::ArtistAlbums || (mode == LibraryMode::AlbumTracks && returnMode == LibraryMode::ArtistAlbums) ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        playlistsNav->setStyle(mode == LibraryMode::Playlists || mode == LibraryMode::PlaylistTracks ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        songsNav->setStyle(mode == LibraryMode::Songs ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        favorites->setStyle(mode == LibraryMode::Favorites ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        lyricsNav->setStyle(lyricsView ? &aurore::BUTTONSTYLE_PRIMARY : &aurore::BUTTONSTYLE_DEFAULT);
        const bool albumView = mode == LibraryMode::Albums;
        const bool collection = isCollection(mode);
        searchButton->setVisibility(collection ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        orderButton->setVisibility(collection ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        clearSearch->setVisibility(collection && !collectionQuery().empty() ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        viewToggle->setVisibility(mode != LibraryMode::Home ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        if (collection) orderButton->setText(aurore::getStr(orderCaption()));
        if (mode != LibraryMode::Home) {
            const char* captions[] = {"app/view_list", "app/view_grid", "app/view_coverflow"};
            const int view = static_cast<int>(libraryView());
            viewToggle->setText(aurore::getStr(captions[view]) + " ›");
            viewToggle->updateActionHint(aurore::BUTTON_A, aurore::getStr(captions[(view + 1) % 3]));
        }
        favoriteKind->setVisibility(mode == LibraryMode::Favorites ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        favoriteKind->setText(aurore::getStr(favoriteSongs ? "app/nav_favorite_albums" : "app/nav_favorite_songs"));
        shuffleButton->setVisibility(mode == LibraryMode::Favorites && favoriteSongs ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        enable(shuffleButton, !busy && !favoriteTracks.empty());
        const bool home = mode == LibraryMode::Home;
        back->setVisibility(home ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        enable(back, !busy && !home);
        const bool paged = mode != LibraryMode::AlbumTracks && mode != LibraryMode::PlaylistTracks && !home;
        pagination->setVisibility(paged ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        size_t total = 0;
        bool known = true;
        if (mode == LibraryMode::Playlists) total = playlists.size();
        else if (mode == LibraryMode::Favorites) total = favoriteSongs ? favoriteTracks.size() : favoriteAlbums.size();
        else if (mode == LibraryMode::ArtistAlbums) total = artistAlbums.size();
        else if (mode == LibraryMode::Artists || mode == LibraryMode::Songs) total = catalog(mode).entries.size();
        else if (albumView && !albumQuery.empty()) total = searchAlbums.size();
        else known = false;
        pageIndicator->setText(known ? aurore::getStr("app/page_of", offset / 50 + 1, std::max<size_t>(1, (total + 49) / 50))
            : aurore::getStr("app/page_number", offset / 50 + 1));
        const bool ready = (mode != LibraryMode::Artists && mode != LibraryMode::Songs) || catalog(mode).loaded;
        enable(pagePrevious, !busy && ready && paged && offset > 0);
        enable(pageNext, !busy && ready && paged && (known ? static_cast<size_t>(offset) + 50 < total : displayEntries.size() == 50));
    }
    void pageLibrary(int delta) {
        if (job.valid() || mode == LibraryMode::AlbumTracks || mode == LibraryMode::PlaylistTracks || mode == LibraryMode::Home) return;
        const int page = offset + delta;
        if (page < 0) return;
        preserveFocus = delta < 0 ? pagePrevious : pageNext;
        if (mode == LibraryMode::Playlists) showPlaylistPage(page);
        else if (mode == LibraryMode::Favorites) showFavoritePage(favoriteSongs, page);
        else if (mode == LibraryMode::Artists) loadArtists(page);
        else if (mode == LibraryMode::Songs) loadSongs(page);
        else if (mode == LibraryMode::ArtistAlbums) showArtistPage(page);
        else loadAlbums(page);
    }
    void showFavoritePage(bool songs, int page) {
        const auto& all = songs ? favoriteTracks : favoriteAlbums;
        if (page < 0 || (page > 0 && static_cast<size_t>(page) >= all.size())) return;
        mode = LibraryMode::Favorites; favoritesMode = true; favoriteSongs = songs; offset = page;
        const auto end = std::min(all.size(), static_cast<size_t>(page) + 50);
        std::vector<Entry> entries(all.begin() + page, all.begin() + end);
        if (!songs) cachedAlbums = entries;
        heading->setText(songs ? aurore::getStr("app/favorite_songs") : aurore::getStr("app/favorite_albums"));
        libraryInfo->setText(aurore::getStr("app/favorite_page", page / 50 + 1));
        show(entries, !songs, page);
        libraryInfo->setText(aurore::getStr("app/favorite_page", page / 50 + 1));
        if (entries.empty()) status->setText(aurore::getStr("app/no_favorites"));
    }

    aurore::Label* label(aurore::Box* box, const std::string& text, float size, float height) {
        auto result = new aurore::Label();
        result->setText(text);
        result->setFontSize(size);
        result->setHeight(height);
        result->setShrink(0);
        result->setSingleLine(true);
        box->addView(result);
        return result;
    }
    void enable(MusicButton* view, bool enabled) {
        view->setState(enabled ? aurore::ButtonState::ENABLED : aurore::ButtonState::DISABLED);
        view->setActionAvailable(aurore::BUTTON_A, enabled);
    }
    void refreshPlayer() {
        const bool busy = job.valid();
        const bool playing = music != nullptr;
        const bool canResume = !busy && queue.empty() && savedListening.has_value();
        waveform.setState(!playing ? WaveformState::Stopped : paused ? WaveformState::Paused : WaveformState::Playing);
        enable(previous, !busy && !queue.empty() && current > 0);
        enable(next, !busy && !queue.empty() && (current + 1 < queue.size() || playbackOptions.repeat == RepeatMode::Queue));
        enable(pause, playing || (!busy && streamFailed) || canResume);
        enable(stopButton, playing && !busy);
        enable(lyricsButton, !queue.empty() && !busy);
        enable(lyricsNav, !queue.empty() && !busy);
        pause->setText(playing && !paused ? "\ue034" : "\ue037");
        pause->updateActionHint(aurore::BUTTON_A, aurore::getStr(playing && !paused ? "app/pause" : "app/play"));
        playerState->setText(playing ? (paused ? aurore::getStr("app/paused") : aurore::getStr("app/playing")) : aurore::getStr("app/ready"));
        if (playing) playerState->setText(playerState->getFullText() + " · " + aurore::getStr("app/playback_mp3", StreamBitRate));
        sourceInfo->setText(queue.empty() ? "" : (audioDetails(queue[current]).empty() ? aurore::getStr("app/audio_source_unknown") : aurore::getStr("app/audio_source", audioDetails(queue[current]))));
        if (!queue.empty()) {
            trackTitle->setText(queue[current].title);
            trackArtist->setText(artist(queue[current]));
            queueInfo->setText(aurore::getStr("app/queue_position", current + 1, queue.size()));
        } else if (canResume) {
            const auto& track = savedListening->tracks[savedListening->position];
            trackTitle->setText(track.title);
            trackArtist->setText(artist(track));
            queueInfo->setText(aurore::getStr("app/queue_position", savedListening->position + 1, savedListening->tracks.size()));
            auto label = aurore::getStr("app/resume_listening");
            playerState->setText(label);
            pause->updateActionHint(aurore::BUTTON_A, label);
        } else {
            trackTitle->setText(aurore::getStr("app/choose_music"));
            trackArtist->setText(aurore::getStr("app/choose_track"));
            queueInfo->setText(aurore::getStr("app/no_track"));
        }
        for (const auto& row : trackRows) {
            const bool active = playing && row.first == queue[current].id;
            row.second->setLineLeft(active ? 4 : 0);
            row.second->setBackgroundColor(active ? panel : nvgRGBA(0, 0, 0, 0));
        }
        lastSecond = -1;
    }
    long long playbackMilliseconds() const {
        return stream ? stream->playbackMilliseconds() : clock.milliseconds();
    }
    void pollPause() {
        if (pauseJob.valid()) {
            if (pauseJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            pauseJob.get();
        }
        if (stream && requestedMixerPause != paused) {
            // A streamed decoder can hold the mixer lock until the next bytes arrive.
            pauseJob = std::async(std::launch::async, [shouldPause = paused] {
                if (shouldPause) Mix_PauseMusic(); else Mix_ResumeMusic();
            });
            requestedMixerPause = paused;
        }
    }
    void togglePause() {
        if (!music) {
            if (streamFailed) play(current);
            else if (savedListening && queue.empty() && !job.valid()) resumeListening();
            return;
        }
        paused = !paused;
        if (stream) {
            stream->setPlaybackPaused(paused);
            pollPause();
        } else if (paused) {
            Mix_PauseMusic(); clock.pause();
        } else {
            Mix_ResumeMusic(); clock.resume();
        }
        refreshPlayer();
    }
    void goBack() {
        if (job.valid()) return;
        if (mode == LibraryMode::PlaylistTracks) showPlaylistPage(playlistParentOffset);
        else if (mode == LibraryMode::AlbumTracks) {
            if (returnMode == LibraryMode::Home) showHome();
            else if (returnMode == LibraryMode::ArtistAlbums) showArtistPage(returnOffset);
            else if (returnMode == LibraryMode::Favorites) showFavoritePage(false, returnOffset);
            else { offset = returnOffset; mode = LibraryMode::Albums; favoritesMode = false; show(cachedAlbums, true, offset); }
        } else if (mode == LibraryMode::ArtistAlbums) loadArtists(artistParentOffset);
        else if (mode != LibraryMode::Home) loadHome();
    }

    MusicButton* button(aurore::Box* box, const std::string& title, std::function<void()> action) {
        auto result = new MusicButton();
        result->setText(title);
        result->setHeight(42);
        result->setPadding(8, 14, 8, 14);
        result->setShrink(0);
        result->setMarginRight(8);
        result->setCornerRadius(8);
        result->registerClickAction([action](aurore::View*) { action(); return true; });
        box->addView(result);
        return result;
    }
    void launch(std::function<std::function<void()>()> task, const std::string& message) {
        if (job.valid()) { status->setText(aurore::getStr("app/wait")); return; }
        status->setText(message);
        status->setTextColor(muted);
        job = std::async(std::launch::async, std::move(task));
        updateNavigation();
        refreshPlayer();
    }
    void show(const std::vector<Entry>& entries, bool albums, int page = 0, bool startAtTop = false) {
        const bool foreground = !lyricsScreen && !settingsScreen && !loginScreen;
        if (foreground) aurore::Application::giveFocus(preserveFocus ? preserveFocus : reload);
        displayEntries = entries;
        trackRows.clear();
        coverTargets.clear();
        lyricsView = false;
        viewingAlbums = albums;
        updateNavigation();
        const bool grid = gridView();
        auto list = new aurore::Box();
        list->setAxis(aurore::Axis::COLUMN);
        // ScrollingFrame detaches its content and only sets a maximum width.
        list->setWidth(scroll->getWidth());
        list->setPadding(8, 12, 12, 8);
        auto tracks = std::make_shared<const std::vector<Entry>>(entries);
        auto activate = [this, tracks](size_t i) {
            if (job.valid() || i >= tracks->size()) return;
            const auto entry = (*tracks)[i];
            if (entry.kind == EntryKind::Artist) loadArtist(entry);
            else if (entry.kind == EntryKind::Album) { selectedAlbum = entry.id; loadAlbum(entry); }
            else if (entry.kind == EntryKind::Playlist) loadPlaylist(entry);
            else { setQueue(*tracks); play(i); }
        };
        aurore::View* focus = nullptr;
        const bool flow = libraryView() == LibraryView::CoverFlow;
        if (flow) {
            const auto slot = libraryViewSlot(mode, favoriteSongs);
            size_t selected = 0;
            if (!startAtTop) for (size_t i = 0; i < entries.size(); ++i)
                if (entries[i].id == flowSelections[slot]) { selected = i; break; }
            auto view = new CoverFlow(tracks, selected, scroll->getHeight() - 20,
                [this](auto targets) { coverTargets = std::move(targets); },
                [this, slot, tracks](size_t index) { flowSelections[slot] = (*tracks)[index].id; }, activate);
            view->setCustomNavigationRoute(aurore::FocusDirection::UP, viewToggle);
            view->setCustomNavigationRoute(aurore::FocusDirection::DOWN,
                mode == LibraryMode::AlbumTracks || mode == LibraryMode::PlaylistTracks ? previous : pagePrevious);
            list->addView(view); focus = entries.empty() ? nullptr : view;
        }
        std::vector<aurore::Box*> cards;
        aurore::Box* gridRow = nullptr;
        const int columns = preferences.columns;
        const float cardWidth = albumCardWidth(scroll->getWidth(), columns);
        const float artSize = albumArtSize(scroll->getWidth(), scroll->getHeight(), columns);
        for (size_t i = 0; !flow && i < entries.size(); ++i) {
            const auto entry = entries[i];
            auto row = musicCard(grid ? aurore::Axis::COLUMN : aurore::Axis::ROW, true);
            row->setAxis(grid ? aurore::Axis::COLUMN : aurore::Axis::ROW);
            row->setHeight(grid ? artSize + 86 : 76);
            row->setShrink(0);
            row->setPadding(10, 14, 10, 14);
            row->setMarginBottom(10);
            row->setCornerRadius(12);
            row->setHighlightCornerRadius(12);
            row->setBackgroundColor(nvgRGBA(110, 115, 165, 28));
            row->setFocusable(true); row->setId("library/item/" + entry.id);
            row->setLineColor(accent);
            if (grid) {
                row->setPadding(10);
                if (i % columns == 0) {
                    gridRow = new aurore::Box(aurore::Axis::ROW);
                    list->addView(gridRow);
                }
                row->setWidth(cardWidth);
                row->setMarginRight(i % columns == static_cast<size_t>(columns - 1) ? 0 : AlbumGap);
                auto art = cover(row, artSize);
                art->setAlignSelf(aurore::AlignSelf::CENTER);
                art->setMarginRight(0);
                art->setMarginBottom(8);
                coverTargets.push_back({entry.coverArt, art});
                cards.push_back(row);
            }
            if (!grid && entry.kind != EntryKind::Song) coverTargets.push_back({entry.coverArt, cover(row, 56)});
            if (!grid && entry.kind == EntryKind::Song) {
                auto number = label(row, std::to_string(offset + i + 1), 19, 56);
                number->setTextColor(muted);
                number->setWidth(64);
                number->setMarginRight(14);
                number->setHorizontalAlign(aurore::HorizontalAlign::RIGHT);
                if (mode == LibraryMode::Favorites) coverTargets.push_back({entry.coverArt, cover(row, 56)});
            }
            auto text = new aurore::Box();
            text->setAxis(aurore::Axis::COLUMN);
            if (!grid) { text->setGrow(1); text->setWidth(0); text->setShrink(1); }
            label(text, entry.title, grid ? (columns == 6 ? 16 : columns == 5 ? 18 : 20) : 23, 28);
            label(text, entry.kind == EntryKind::Artist ? aurore::getStr("app/view_albums") : entry.kind == EntryKind::Playlist ? aurore::getStr("app/playlist_tracks", entry.songCount) : artist(entry), 17, 24)->setTextColor(muted);
            row->addView(text);
            if (!grid && entry.duration > 0) {
                auto duration = label(row, playbackTime(entry.duration), 18, 56);
                duration->setWidth(70);
                duration->setHorizontalAlign(aurore::HorizontalAlign::RIGHT);
                duration->setTextColor(muted);
            }
            row->registerClickAction([activate, i](aurore::View*) { activate(i); return true; });
            (grid ? gridRow : list)->addView(row);
            if (entry.kind == EntryKind::Song) trackRows.push_back({entry.id, row});
            if (!focus || (!startAtTop && ((entry.kind == EntryKind::Album && entry.id == selectedAlbum) || (entry.kind == EntryKind::Artist && entry.title == selectedArtist) || (entry.kind == EntryKind::Playlist && entry.id == openedPlaylist.id) || (entry.kind == EntryKind::Song && music && entry.id == queue[current].id)))) focus = row;
        }
        for (size_t i = 0; i < cards.size(); ++i) {
            const int up = albumVerticalNeighbor(i, cards.size(), -1, columns);
            const int down = albumVerticalNeighbor(i, cards.size(), 1, columns);
            if (up >= 0) cards[i]->setCustomNavigationRoute(aurore::FocusDirection::UP, cards[up]);
            if (down >= 0) cards[i]->setCustomNavigationRoute(aurore::FocusDirection::DOWN, cards[down]);
        }
        assert(!startAtTop || entries.empty() || focus == list->getDefaultFocus());
        scroll->setContentView(list);
        scroll->setContentOffsetY(0, false);
        if (albums && mode == LibraryMode::Albums) {
            heading->setText(favoritesMode ? aurore::getStr("app/favorite_albums") : aurore::getStr("app/your_albums"));
            libraryInfo->setText(favoritesMode ? aurore::getStr("app/starred") : aurore::getStr("app/album_page", page / 50 + 1));
        }
        updateNavigation();
        status->setText(entries.empty() ? aurore::getStr("app/empty_library")
            : aurore::getStr(albums ? (entries.size() == 1 ? "app/album_count_one" : "app/album_count") : (entries.size() == 1 ? "app/track_count_one" : "app/track_count"), entries.size()));
        if (mode == LibraryMode::Playlists) status->setText(aurore::getStr(entries.empty() ? "app/no_playlists" : "app/playlist_count", entries.size()));
        if (mode == LibraryMode::Artists && !entries.empty()) status->setText(aurore::getStr("app/artist_count", entries.size()));
        if (isCollection(mode) && !collectionQuery().empty() && entries.empty()) status->setText(aurore::getStr("app/no_search_results"));
        status->setTextColor(muted);
        refreshPlayer();
        if (foreground) {
            if (preserveFocus) aurore::Application::giveFocus(preserveFocus);
            else if (focus) aurore::Application::giveFocus(focus);
        }
        preserveFocus = nullptr;
        checkLayout = true;
    }
    void showHome() {
        const bool foreground = !lyricsScreen && !settingsScreen && !loginScreen;
        if (foreground) aurore::Application::giveFocus(preserveFocus ? preserveFocus : homeNav);
        mode = LibraryMode::Home; offset = 0; favoritesMode = false; favoriteSongs = false; lyricsView = false;
        viewingAlbums = false; trackRows.clear(); coverTargets.clear(); displayEntries.clear();
        updateNavigation();
        heading->setText(aurore::getStr("app/home"));
        libraryInfo->setText(aurore::getStr("app/home_hint"));
        auto content = new aurore::Box(aurore::Axis::COLUMN);
        content->setWidth(scroll->getWidth()); content->setPadding(8);
        std::array<std::vector<aurore::Box*>, 5> cards;
        for (size_t section = 0; section < homeSections.size(); ++section) {
            const auto& data = homeSections[section];
            auto title = label(content, aurore::getStr(data.title), 26, 38);
            title->setMarginTop(section ? 14 : 0);
            if (data.entries.empty()) {
                auto empty = label(content, aurore::getStr(data.unavailable ? "app/home_unavailable" : "app/home_empty"), 18, 60);
                empty->setTextColor(muted); continue;
            }
            auto rail = new HomeRail(data.entries.size()); content->addView(rail);
            auto tracks = std::make_shared<const std::vector<Entry>>(data.entries);
            for (size_t item = 0; item < data.entries.size(); ++item) {
                const auto entry = data.entries[item];
                auto card = musicCard(aurore::Axis::COLUMN, true);
                card->setWidth(HomeCardWidth); card->setHeight(240); card->setShrink(0); card->setPadding(8);
                card->setMarginRight(item + 1 < data.entries.size() ? HomeCardGap : 0);
                card->setCornerRadius(12); card->setHighlightCornerRadius(12);
                card->setBackgroundColor(nvgRGBA(110, 115, 165, 28)); card->setFocusable(true); card->setLineColor(accent);
                auto art = cover(card, HomeCardWidth - 16); art->setMarginRight(0); art->setMarginBottom(8);
                coverTargets.push_back({entry.coverArt, art});
                label(card, entry.title, 18, 24);
                label(card, artist(entry), 15, 20)->setTextColor(muted);
                card->registerClickAction([this, entry, tracks, section, item](aurore::View*) {
                    if (job.valid()) return true;
                    homeSelectedRow = section; homeSelectedItem = item;
                    if (entry.kind == EntryKind::Album) loadAlbum(entry);
                    else { setQueue(*tracks); play(item); }
                    return true;
                });
                rail->addCard(card); cards[section].push_back(card);
                if (entry.kind == EntryKind::Song) { trackRows.push_back({entry.id, card}); displayEntries.push_back(entry); }
            }
        }
        for (size_t section = 0; section < cards.size(); ++section) {
            for (size_t item = 0; item < cards[section].size(); ++item) {
                auto card = cards[section][item];
                card->setCustomNavigationRoute(aurore::FocusDirection::LEFT, item ? cards[section][item - 1] : homeNav);
                if (item + 1 < cards[section].size()) card->setCustomNavigationRoute(aurore::FocusDirection::RIGHT, cards[section][item + 1]);
                for (int direction : {-1, 1}) {
                    int nextSection = static_cast<int>(section) + direction;
                    while (nextSection >= 0 && nextSection < static_cast<int>(cards.size()) && cards[nextSection].empty()) nextSection += direction;
                    if (nextSection >= 0 && nextSection < static_cast<int>(cards.size())) {
                        auto target = cards[nextSection][std::min(item, cards[nextSection].size() - 1)];
                        card->setCustomNavigationRoute(direction < 0 ? aurore::FocusDirection::UP : aurore::FocusDirection::DOWN, target);
                    } else if (direction < 0) card->setCustomNavigationRoute(aurore::FocusDirection::UP, reload);
                }
            }
        }
        scroll->setContentView(content);
        updateNavigation(); refreshPlayer();
        const auto unavailable = std::count_if(homeSections.begin(), homeSections.end(), [](const auto& row) { return row.unavailable; });
        status->setText(aurore::getStr(unavailable ? "app/home_partial" : "app/home_controls"));
        status->setTextColor(muted);
        if (foreground) {
            if (preserveFocus) aurore::Application::giveFocus(preserveFocus);
            else if (homeSelectedRow < cards.size() && !cards[homeSelectedRow].empty())
                aurore::Application::giveFocus(cards[homeSelectedRow][std::min(homeSelectedItem, cards[homeSelectedRow].size() - 1)]);
            else aurore::Application::giveFocus(homeNav);
        }
        preserveFocus = nullptr; checkLayout = true;
    }
    void loadHome(bool refresh = false) {
        if (job.valid()) return;
        if (!api) { configure(); if (!api) return; }
        if (homeLoaded && !refresh) { showHome(); return; }
        launch([this] {
            std::optional<Starred> starred;
            auto rows = fetchHome(*api, salt, &starred);
            return [this, rows = std::move(rows), starred = std::move(starred)]() mutable {
                homeSections = std::move(rows); homeLoaded = true;
                if (starred) { favoriteAlbums = std::move(starred->albums); favoriteTracks = std::move(starred->songs); favoritesLoaded = true; }
                showHome();
            };
        }, aurore::getStr("app/loading_home"));
    }
    void showAlbumPage(const std::vector<Entry>& all, int page) {
        if (page < 0 || (page > 0 && static_cast<size_t>(page) >= all.size())) page = 0;
        const auto end = std::min(all.size(), static_cast<size_t>(page) + 50);
        cachedAlbums.assign(all.begin() + page, all.begin() + end);
        offset = page; mode = LibraryMode::Albums; favoritesMode = false; favoriteSongs = false;
        show(cachedAlbums, true, page);
        if (!albumQuery.empty()) libraryInfo->setText(aurore::getStr("app/search_results", albumQuery, page / 50 + 1));
    }
    void loadAlbums(int page) {
        if (job.valid()) return;
        if (!api) { configure(); if (!api) return; }
        if (!albumQuery.empty() && searchCacheValid) { showAlbumPage(searchAlbums, page); return; }
        const auto query = albumQuery;
        const auto order = albumOrder;
        launch([this, page, query, order] {
            if (!query.empty()) {
                std::vector<Entry> all;
                for (int start = 0;; start += 500) {
                    auto body = Api::response(api->request("search3", {{"query", query}, {"artistCount", "0"}, {"songCount", "0"}, {"albumCount", "500"}, {"albumOffset", std::to_string(start)}}, salt()));
                    auto part = Api::entries(body.get(), "searchResult3", "album");
                    if (all.size() + part.size() > 10000) throw ApiError("response_limit");
                    all.insert(all.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
                    if (part.size() < 500) break;
                }
                sortAlbums(all, order);
                return std::function<void()>([this, all = std::move(all), page]() mutable { searchAlbums = std::move(all); searchCacheValid = true; showAlbumPage(searchAlbums, page); });
            }
            const char* types[] = {"alphabeticalByName", "alphabeticalByArtist", "newest"};
            auto body = Api::response(api->request("getAlbumList2", {{"type", types[order]}, {"size", "50"}, {"offset", std::to_string(page)}}, salt()));
            auto entries = Api::entries(body.get(), "albumList2", "album");
            return std::function<void()>([this, entries = std::move(entries), page]() mutable { offset = page; mode = LibraryMode::Albums; favoritesMode = false; favoriteSongs = false; cachedAlbums = std::move(entries); show(cachedAlbums, true, page); });
        }, aurore::getStr("app/loading_albums"));
    }
    Catalog& catalog(LibraryMode target) { return target == LibraryMode::Artists ? artistCatalog : songCatalog; }
    std::string& collectionQuery() { return mode == LibraryMode::Albums ? albumQuery : catalog(mode).query; }
    int& collectionOrder() { return mode == LibraryMode::Albums ? albumOrder : catalog(mode).order; }
    LibraryView& libraryView() { return libraryViews[libraryViewSlot(mode, favoriteSongs)]; }
    bool gridView() const { return libraryViews[libraryViewSlot(mode, favoriteSongs)] == LibraryView::Grid; }
    const char* orderCaption() {
        if (mode == LibraryMode::Artists) return artistCatalog.order ? "app/order_name_desc" : "app/order_name_asc";
        const char* albums[] = {"app/order_name", "app/order_artist", "app/order_newest"};
        const char* songs[] = {"app/order_title", "app/order_artist", "app/order_newest"};
        return mode == LibraryMode::Songs ? songs[songCatalog.order] : albums[albumOrder];
    }
    void showCollectionPage(LibraryMode target, int page) {
        auto& data = catalog(target);
        if (page < 0 || (page > 0 && static_cast<size_t>(page) >= data.entries.size())) page = 0;
        const auto end = std::min(data.entries.size(), static_cast<size_t>(page) + 50);
        std::vector<Entry> entries(data.entries.begin() + page, data.entries.begin() + end);
        mode = target; favoritesMode = false; offset = page;
        heading->setText(aurore::getStr(target == LibraryMode::Artists ? "app/artists" : "app/songs"));
        libraryInfo->setText(data.query.empty() ? aurore::getStr("app/collection_count", data.entries.size())
            : aurore::getStr("app/search_results", data.query, page / 50 + 1));
        show(entries, false, page);
    }
    void loadCollection(LibraryMode target, int page) {
        if (job.valid()) return;
        if (!api) { configure(); if (!api) return; }
        auto& data = catalog(target);
        if (data.loaded) { showCollectionPage(target, page); return; }
        if (mode != target) {
            auto anchor = preserveFocus; mode = target; favoritesMode = false; offset = page;
            heading->setText(aurore::getStr(target == LibraryMode::Artists ? "app/artists" : "app/songs"));
            libraryInfo->setText(data.query.empty() ? aurore::getStr("app/collection_hint") : aurore::getStr("app/search_results", data.query, page / 50 + 1));
            show({}, false, page); preserveFocus = anchor;
        }
        const auto query = data.query; const auto order = data.order;
        launch([this, target, page, query, order] {
            const auto kind = target == LibraryMode::Artists ? EntryKind::Artist : EntryKind::Song;
            auto entries = fetchCatalog(*api, kind, query, salt); sortEntries(entries, kind, order);
            return [this, target, page, entries = std::move(entries)]() mutable {
                auto& data = catalog(target); data.entries = std::move(entries); data.loaded = true;
                showCollectionPage(target, page);
            };
        }, aurore::getStr(target == LibraryMode::Artists ? "app/loading_artists" : "app/loading_songs"));
    }
    void loadArtists(int page) { loadCollection(LibraryMode::Artists, page); }
    void loadSongs(int page) { loadCollection(LibraryMode::Songs, page); }
    void reloadCollection(int page) {
        if (mode == LibraryMode::Albums) loadAlbums(page);
        else loadCollection(mode, page);
    }
    void redrawCollection() {
        if (mode == LibraryMode::Artists || mode == LibraryMode::Songs) showCollectionPage(mode, offset);
        else {
            show(displayEntries, viewingAlbums, offset);
            if (mode == LibraryMode::Albums && !albumQuery.empty())
                libraryInfo->setText(aurore::getStr("app/search_results", albumQuery, offset / 50 + 1));
        }
    }
    void clearCollectionSearch() {
        if (job.valid() || !isCollection(mode)) return;
        collectionQuery().clear();
        if (mode == LibraryMode::Albums) searchCacheValid = false; else catalog(mode).loaded = false;
        preserveFocus = searchButton; reloadCollection(0);
    }
    void toggleCollectionView() {
        if (job.valid() || mode == LibraryMode::Home) return;
        libraryView() = static_cast<LibraryView>((static_cast<int>(libraryView()) + 1) % 3); preserveFocus = viewToggle;
        if (isCollection(mode) && mode != LibraryMode::Albums && !catalog(mode).loaded) reloadCollection(offset); else redrawCollection();
    }
    void showArtistPage(int page) {
        if (page < 0 || (page > 0 && static_cast<size_t>(page) >= artistAlbums.size())) return;
        const auto end = std::min(artistAlbums.size(), static_cast<size_t>(page) + 50);
        std::vector<Entry> entries(artistAlbums.begin() + page, artistAlbums.begin() + end);
        mode = LibraryMode::ArtistAlbums; favoritesMode = false; offset = page;
        heading->setText(selectedArtist); libraryInfo->setText(aurore::getStr("app/album_page", page / 50 + 1));
        show(entries, true, page);
    }
    void loadArtist(const Entry& entry) {
        if (mode == LibraryMode::Artists) artistParentOffset = offset;
        const int page = mode == LibraryMode::ArtistAlbums ? offset : 0;
        launch([this, entry, page] {
            auto body = Api::response(api->request("getArtist", {{"id", entry.id}}, salt()));
            auto albums = Api::entries(body.get(), "artist", "album");
            return [this, entry, albums = std::move(albums), page]() mutable { selectedArtist = entry.title; selectedArtistId = entry.id; artistAlbums = std::move(albums); showArtistPage(page < static_cast<int>(artistAlbums.size()) ? page : 0); };
        }, aurore::getStr("app/opening_album", entry.title));
    }
    void loadFavorites(bool songs, bool refresh = false) {
        if (job.valid()) return;
        if (!api) { configure(); if (!api) return; }
        if (favoritesLoaded && !refresh) { showFavoritePage(songs, 0); return; }
        launch([this, songs] {
            auto body = Api::response(api->request("getStarred2", {}, salt()));
            auto albums = Api::entries(body.get(), "starred2", "album");
            auto tracks = Api::entries(body.get(), "starred2", "song");
            return [this, songs, albums = std::move(albums), tracks = std::move(tracks)]() mutable {
                favoriteAlbums = std::move(albums); favoriteTracks = std::move(tracks); favoritesLoaded = true;
                showFavoritePage(songs, 0);
            };
        }, aurore::getStr("app/loading_favorites"));
    }
    void loadAlbum(const Entry& album) {
        if (mode != LibraryMode::AlbumTracks) { returnMode = mode; returnOffset = offset; }
        openedAlbum = album;
        launch([this, album] {
            auto body = Api::response(api->request("getAlbum", {{"id", album.id}}, salt()));
            auto tracks = Api::entries(body.get(), "album", "song");
            for (auto& track : tracks) if (track.coverArt.empty()) track.coverArt = album.coverArt;
            return [this, tracks = std::move(tracks), album] {
                mode = LibraryMode::AlbumTracks; offset = 0;
                heading->setText(album.title);
                libraryInfo->setText(artist(album));
                show(tracks, false, 0, true);
            };
        }, aurore::getStr("app/opening_album", album.title));
    }
    void showPlaylistPage(int page) {
        if (page < 0 || (page > 0 && static_cast<size_t>(page) >= playlists.size())) page = 0;
        const auto end = std::min(playlists.size(), static_cast<size_t>(page) + 50);
        std::vector<Entry> entries(playlists.begin() + page, playlists.begin() + end);
        mode = LibraryMode::Playlists; favoritesMode = false; offset = page;
        heading->setText(aurore::getStr("app/playlists")); libraryInfo->setText(aurore::getStr("app/playlist_count", playlists.size()));
        show(entries, false, page);
    }
    void loadPlaylists(bool refresh = false) {
        if (job.valid()) return;
        if (!api) { configure(); if (!api) return; }
        if (playlistsLoaded && !refresh) { showPlaylistPage(0); return; }
        const int page = mode == LibraryMode::Playlists ? offset : 0;
        launch([this, page] {
            auto body = Api::response(api->request("getPlaylists", {}, salt()));
            auto entries = Api::entries(body.get(), "playlists", "playlist"); sortEntries(entries, EntryKind::Playlist, 0);
            return [this, page, entries = std::move(entries)]() mutable { playlists = std::move(entries); playlistsLoaded = true; showPlaylistPage(page); };
        }, aurore::getStr("app/loading_playlists"));
    }
    void loadPlaylist(const Entry& playlist) {
        if (job.valid()) return;
        if (mode != LibraryMode::PlaylistTracks) playlistParentOffset = offset;
        openedPlaylist = playlist;
        launch([this, playlist] {
            auto body = Api::response(api->request("getPlaylist", {{"id", playlist.id}}, salt(), 8 * 1024 * 1024));
            auto tracks = Api::entries(body.get(), "playlist", "entry");
            for (auto& track : tracks) if (track.coverArt.empty()) track.coverArt = playlist.coverArt;
            return [this, playlist, tracks = std::move(tracks)] {
                mode = LibraryMode::PlaylistTracks; favoritesMode = false; offset = 0;
                heading->setText(playlist.title); libraryInfo->setText(aurore::getStr("app/playlist_tracks", tracks.size())); show(tracks, false, 0, true);
            };
        }, aurore::getStr("app/opening_playlist", playlist.title));
    }
    void requestLyrics(const std::string& id) {
        if (id == lyricsTrack && !lyricsError.empty()) lyricsTrack.clear();
        lyricsRequested = id;
    }
    void pollLyrics() {
        if (lyricsJob.valid() && lyricsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            SongLyrics result;
            std::string error;
            try { result = lyricsJob.get(); }
            catch (const std::exception& failure) { error = localizedError(failure); }
            if (current < queue.size() && queue[current].id == lyricsLoading) {
                lyricsTrack = lyricsLoading;
                currentLyrics = std::move(result);
                lyricsError = std::move(error);
                remoteLyricsDocument.reset();
                if (lyricsScreen) lyricsScreen->setLyrics(currentLyrics, lyricsError);
            }
        }
        if (!api || lyricsJob.valid() || current >= queue.size()) return;
        const auto& track = queue[current];
        if (lyricsRequested != track.id || lyricsTrack == track.id) return;
        lyricsLoading = track.id;
        lyricsJob = std::async(std::launch::async, [this, track] {
            SongLyrics lines;
            try { auto body = Api::response(api->request("getLyricsBySongId", {{"id", track.id}}, salt(), 256 * 1024)); lines = Api::lyrics(body.get()); }
            catch (const std::exception&) {} // Older servers may only support artist/title lookup.
            if (lines.empty()) {
                auto body = Api::response(api->request("getLyrics", {{"artist", track.artist}, {"title", track.title}}, salt(), 256 * 1024));
                lines = Api::lyrics(body.get());
            }
            return lines;
        });
    }
    void loadLyrics() {
        if (job.valid() || current >= queue.size()) return;
        const auto track = queue[current];
        if (!lyricsScreen) {
            lyricsScreen = new LyricsScreen([this] { togglePause(); },
                [this] { if (current > 0) play(current - 1); }, [this] { playNextTrack(); },
                [this] { lyricsScreen = nullptr; lyricsView = false; reloadLyrics = false; updateNavigation(); refreshPlayer(); });
            lyricsView = true;
            aurore::Application::pushActivity(lyricsScreen);
            lyricsScreen->focusLyrics();
        }
        lyricsScreen->setTrack(track);
        requestLyrics(track.id);
        if (lyricsTrack == track.id) lyricsScreen->setLyrics(currentLyrics, lyricsError);
    }
    void stop() {
        if (music && current < queue.size()) {
            stoppedElapsed = playbackMilliseconds();
            stoppedTrackId = queue[current].id;
        }
        waveform.setState(WaveformState::Stopped);
        // Cancel first so a read waiting for data returns before Mix_HaltMusic takes the mixer lock.
        if (stream) { stream->cancel(); retiredStreams.push_back(std::move(stream)); }
        if (pauseJob.valid()) pauseJob.get();
        if (music) { Mix_HaltMusic(); Mix_FreeMusic(music); music = nullptr; }
        musicFinished = false;
        paused = requestedMixerPause = false;
        streamFailed = false;
        clock.reset();
    }
    void queueChanged() {
        ++queueRevision;
        remoteQueueDocument.reset();
        if (!listeningFile.empty()) listeningQueueTouched = true;
        if (!queue.empty()) savedListening.reset();
    }
    void setQueue(std::vector<Entry> tracks) {
        if (playbackOptions.sleep == SleepMode::Track) playbackOptions.setSleep(SleepMode::Off, 0);
        queue = std::move(tracks);
        current = 0;
        stoppedElapsed = 0;
        stoppedTrackId.clear();
        queueChanged();
    }
    void play(size_t index, long long startMs = 0) {
        if (!audioReady) { status->setText(aurore::getStr("app/audio_error")); return; }
        if (index >= queue.size() || job.valid()) return;
        stop();
        if (playbackOptions.sleep == SleepMode::Track && index != current) playbackOptions.setSleep(SleepMode::Off, 0);
        remoteNotice.clear();
        suppressPlayback = false;
        current = index;
        stoppedElapsed = startMs;
        const auto track = queue[index];
        stoppedTrackId = track.id;
        if (lyricsScreen) lyricsScreen->setTrack(track);
        if (playerCoverId != track.coverArt) {
            playerCover->clear();
            playerCoverId = track.coverArt;
        }
        const bool cacheEnabled = preferences.cacheSongs;
        launch([this, track, cacheEnabled, startMs] {
            struct Loaded { Mix_Music* music = nullptr; ~Loaded() { if (music) Mix_FreeMusic(music); } };
            bool cacheFailed = false, cached = false;
            SDL_RWops* rw = nullptr;
            std::shared_ptr<StreamBuffer> download;
            if (cacheEnabled) {
                try {
                    SongCache cache;
                    const auto file = cache.find(*api, track.id);
                    if (!file.empty()) cached = (rw = SDL_RWFromFile(file.c_str(), "rb")) != nullptr;
                    if (cached) cache.describe(*api, track);
                } catch (...) { cacheFailed = true; }
            }
            if (!rw) {
                // Play while downloading; the finished download is written to the cache in the background.
                const auto* client = api.get();
                std::function<bool(const StreamBuffer&)> save;
                if (cacheEnabled) save = [client, track](const StreamBuffer& data) {
                    const auto size = data.size();
                    SongCache cache;
                    cache.save(*client, track.id, static_cast<size_t>(size), [&data](int fd) { return data.writeTo(fd); });
                    cache.describe(*client, track);
                    return true;
                };
                download = std::make_shared<StreamBuffer>(*api, std::vector<std::pair<std::string, std::string>>{
                    {"id", track.id}, {"format", "mp3"}, {"maxBitRate", std::to_string(StreamBitRate)}}, salt(), 64 * 1024 * 1024, std::move(save));
                // A precise restart position needs a seekable source before the decoder starts.
                if (startMs && !download->waitForDownload()) {
                    download->check();
                    throw std::runtime_error(aurore::getStr("app/remote_seek_error"));
                }
                rw = streamRWops(download);
            }
            if (!rw) throw std::runtime_error(aurore::getStr("app/playback_error", SDL_GetError()));
            auto loaded = std::make_shared<Loaded>();
#ifndef __SWITCH__
            const bool progressive = download && download->size() < 0;
#endif
            loaded->music = Mix_LoadMUS_RW(rw, 1); // Reads only the first frames; frees rw on failure.
#ifndef __SWITCH__
            // Newer desktop mixers can require a valid end seek to open an MP3.
            if (!loaded->music && progressive && download->waitForDownload()) {
                if (auto* completeStream = streamRWops(download)) loaded->music = Mix_LoadMUS_RW(completeStream, 1);
            }
#endif
            if (!loaded->music) {
                const std::string error = Mix_GetError();
                if (download) download->check();
                if (cached) { try { SongCache().erase(*api, track.id); } catch (...) {} }
                throw std::runtime_error(aurore::getStr("app/playback_error", error));
            }
            return [this, track, cached, cacheFailed, loaded, download, startMs]() mutable {
                if (suppressPlayback) {
                    if (download) { download->cancel(); retiredStreams.push_back(std::move(download)); }
                    refreshPlayer(); return;
                }
                music = std::exchange(loaded->music, nullptr);
                stream = std::move(download);
                musicFinished = false;
                const auto started = startMs ? Mix_FadeInMusicPos(music, 0, 0, startMs / 1000.0) : Mix_PlayMusic(music, 0);
                if (started < 0) {
                    const std::string error = Mix_GetError();
                    if (cached && !startMs) { try { SongCache().erase(*api, track.id); } catch (...) {} }
                    stop();
                    stoppedElapsed = startMs;
                    throw std::runtime_error(aurore::getStr("app/playback_error", error));
                }
                if (startMs) {
                    if (stream) stream->seekPlaybackClock(startMs); else clock.seek(startMs);
                }
                if (stream) stream->setPlaybackPaused(false); else clock.resume();
                if (lyricsScreen) reloadLyrics = true;
                status->setText(aurore::getStr(cacheFailed ? "app/playback_cache_error" : "app/playback_started"));
                refreshPlayer();
            };
        }, aurore::getStr("app/preparing_track", track.title));
        playerState->setText(aurore::getStr("app/buffering"));
        trackTitle->setText(track.title);
        trackArtist->setText(artist(track));
    }
    void loadListening() {
        listeningFile.clear();
        savedListening.reset();
        listeningQueueTouched = false;
        writtenQueueRevision = -1;
        nextListeningWrite = {};
        if (!api) return;
        try {
            listeningFile = ListeningSessionStore::path(*api);
            savedListening = ListeningSessionStore::load(listeningFile);
        } catch (const std::exception&) {
            aurore::Logger::warning("Could not read the saved listening session");
        }
        if (savedListening) refreshPlayer();
    }
    void persistListening(bool closing = false) {
        const auto now = std::chrono::steady_clock::now();
        if (listeningWrite.valid()) {
            if (!closing && listeningWrite.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            if (!listeningWrite.get()) {
                writtenQueueRevision = -1;
                aurore::Logger::warning("Could not save the listening session");
            }
        }
        if (!listeningQueueTouched || listeningFile.empty() || (!closing && now < nextListeningWrite)) return;
        const auto elapsed = music ? playbackMilliseconds()
            : current < queue.size() && queue[current].id == stoppedTrackId ? stoppedElapsed : 0;
        const auto elapsedChange = std::max(elapsed, writtenElapsed) - std::min(elapsed, writtenElapsed);
        if (writtenQueueRevision == queueRevision && writtenTrack == current && elapsedChange < (closing ? 1 : 15000)) return;
        auto write = [file = listeningFile, session = ListeningSession{queue, current, elapsed}] {
            try {
                if (session.tracks.empty()) ListeningSessionStore::clear(file);
                else ListeningSessionStore::save(file, session);
                return true;
            }
            catch (const std::exception&) { return false; }
        };
        if (closing) {
            if (!write()) aurore::Logger::warning("Could not save the listening session");
            return;
        }
        writtenQueueRevision = queueRevision;
        writtenTrack = current;
        writtenElapsed = elapsed;
        nextListeningWrite = now + std::chrono::seconds(5);
        listeningWrite = std::async(std::launch::async, std::move(write));
    }
    void resumeListening() {
        if (!savedListening || !queue.empty()) {
            remoteNotice = aurore::getStr("app/choose_music");
            return;
        }
        if (!audioReady) { remoteNotice = aurore::getStr("app/audio_error"); return; }
        auto recovery = std::move(*savedListening);
        setQueue(std::move(recovery.tracks));
        play(recovery.position, recovery.elapsedMs);
    }
    void shuffleUpcoming() {
        if (current + 2 >= queue.size()) return;
        rememberQueue();
        uint32_t seed; fillRandomBytes(&seed, sizeof(seed)); std::mt19937 generator(seed);
        std::shuffle(queue.begin() + current + 1, queue.end(), generator);
        queueChanged();
        refreshPlayer();
    }
    void setRepeat(const std::string& mode) {
        playbackOptions.repeat = mode == "one" ? RepeatMode::One : mode == "queue" ? RepeatMode::Queue : RepeatMode::Off;
        refreshPlayer();
    }
    void playNextTrack() {
        if (current + 1 < queue.size()) play(current + 1);
        else if (!queue.empty() && playbackOptions.repeat == RepeatMode::Queue) play(0);
    }
    void setSleepTimer(const std::string& mode, unsigned minutes) {
        const auto sleep = mode == "minutes" ? SleepMode::Minutes : mode == "track" ? SleepMode::Track
            : mode == "queue" ? SleepMode::Queue : SleepMode::Off;
        if (queue.empty() && (sleep == SleepMode::Track || sleep == SleepMode::Queue)) {
            remoteNotice = aurore::getStr("app/choose_music");
            return;
        }
        playbackOptions.setSleep(sleep, minutes);
    }
    void stopForSleepTimer() {
        playbackOptions.setSleep(SleepMode::Off, 0);
        suppressPlayback = true;
        stop();
        refreshPlayer();
    }
    void setPlaybackVolume(unsigned percent) {
        playbackVolume = std::min(percent, 100u);
        outputVolume.store(playbackMuted ? 0 : playbackVolume, std::memory_order_relaxed);
    }
    void setPlaybackMuted(bool muted) {
        playbackMuted = muted;
        outputVolume.store(playbackMuted ? 0 : playbackVolume, std::memory_order_relaxed);
    }
    void publishPlaybackOptions(json_t* root) const {
        const auto repeat = playbackOptions.repeat == RepeatMode::One ? "one" : playbackOptions.repeat == RepeatMode::Queue ? "queue" : "off";
        const auto sleep = playbackOptions.sleep == SleepMode::Minutes ? "minutes" : playbackOptions.sleep == SleepMode::Track ? "track"
            : playbackOptions.sleep == SleepMode::Queue ? "queue" : "off";
        json_object_set_new(root, "repeat", json_string(repeat));
        json_object_set_new(root, "sleep", json_pack("{s:s,s:I}", "mode", sleep,
            "remaining", static_cast<json_int_t>(playbackOptions.sleepRemaining())));
        json_object_set_new(root, "volume", json_integer(playbackVolume));
        json_object_set_new(root, "muted", json_boolean(playbackMuted));
        if (!savedListening || !queue.empty()) return;
        const auto& session = *savedListening;
        const auto& resume = session.tracks[session.position];
        json_object_set_new(root, "resume", json_pack("{s:s,s:s,s:I,s:I}", "title", resume.title.c_str(),
            "artist", artist(resume).c_str(), "elapsed", static_cast<json_int_t>(session.elapsedMs),
            "count", static_cast<json_int_t>(session.tracks.size())));
    }
    void shuffleFavorites() {
        if (job.valid() || favoriteTracks.empty()) return;
        uint32_t seed; fillRandomBytes(&seed, sizeof(seed)); std::mt19937 generator(seed);
        setQueue(shuffledFavorites(favoriteTracks, generator)); play(0);
    }
    void promptSearch() {
        if (job.valid() || !isCollection(mode)) return;
        aurore::Application::getPlatform()->getImeManager()->openForText([this](std::string value) {
            collectionQuery() = std::move(value);
            if (mode == LibraryMode::Albums) searchCacheValid = false; else catalog(mode).loaded = false;
            preserveFocus = searchButton; reloadCollection(0);
        }, aurore::getStr("app/search"), "", 128, collectionQuery());
    }

    void cycleOrder() {
        if (job.valid() || !isCollection(mode)) return;
        auto& order = collectionOrder(); order = (order + 1) % (mode == LibraryMode::Artists ? 2 : 3);
        preserveFocus = orderButton;
        if (mode == LibraryMode::Albums) { searchCacheValid = false; loadAlbums(0); }
        else {
            auto& data = catalog(mode);
            if (!data.loaded) { reloadCollection(0); return; }
            sortEntries(data.entries, mode == LibraryMode::Artists ? EntryKind::Artist : EntryKind::Song, data.order);
            showCollectionPage(mode, 0);
        }
    }
    void applySidebar() {
        const bool collapsed = preferences.sidebarCollapsed;
        sidebar->setWidth(collapsed ? 80 : 232); sidebar->setPadding(collapsed ? 10 : 14);
        brandTitle->setVisibility(collapsed ? aurore::Visibility::GONE : aurore::Visibility::VISIBLE);
        tagline->setVisibility(aurore::Visibility::GONE);
        collapseButton->setText(collapsed ? "\ue5d2" : "\ue5c4");
        collapseButton->setCornerRadius(8); collapseButton->setHighlightCornerRadius(8);
        collapseButton->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/collapse_menu"));
        for (const auto& item : menuLabels) {
            item.first->setId(item.second.second);
            item.first->setText(item.second.first + (collapsed ? "" : "  " + aurore::getStr(item.second.second)));
            item.first->setCornerRadius(8); item.first->setHighlightCornerRadius(8);
            item.first->setJustifyContent(collapsed ? aurore::JustifyContent::CENTER : aurore::JustifyContent::FLEX_START);
            item.first->applyXMLAttribute("textHorizontalAlign", collapsed ? "center" : "left");
        }
        clockLabel->setVisibility(preferences.showClock ? aurore::Visibility::VISIBLE : aurore::Visibility::GONE);
        needsRerender = true;
    }
    void toggleSidebar() {
        const auto before = preferences;
        preferences.sidebarCollapsed = !preferences.sidebarCollapsed;
        try { saveSettings(preferences); preserveFocus = collapseButton; applySidebar(); }
        catch (...) { preferences = before; status->setText(aurore::getStr("app/settings_save_error")); }
    }
    void applyRemote() {
        if (!preferences.remoteEnabled || !api) { remote.stop(); remoteError.clear(); return; }
        if (remote.running()) return;
        try {
#ifdef __SWITCH__
            if (R_FAILED(nifmInitialize(NifmServiceType_User))) throw std::runtime_error("remote_network");
            u32 address = 0; auto result = nifmGetCurrentIpAddress(&address); nifmExit();
            if (R_FAILED(result)) throw std::runtime_error("remote_network");
            in_addr ip{}; ip.s_addr = address; char text[16]{};
            if (!inet_ntop(AF_INET, &ip, text, sizeof(text))) throw std::runtime_error("remote_network");
            remote.start(makeRemotePairingCode(), salt(), text, AURORE_ASSET("remote"));
#else
            remote.start(makeRemotePairingCode(), salt(), "127.0.0.1", AURORE_ASSET("remote"));
#endif
 remoteError.clear();
        } catch (const std::exception& error) { remoteError = error.what(); }
    }
    std::string remoteInfo() {
        if (!api) return aurore::getStr("app/logout_remote_off");
        if (!preferences.remoteEnabled) return aurore::getStr("app/remote_off");
        if (!remote.running()) return aurore::getStr("app/" + (remoteError.empty() ? std::string("remote_start_error") : remoteError));
        return aurore::getStr("app/remote_info", remote.url(), remote.pairingCode());
    }
    void openSettings() {
        if (settingsScreen) return;
        settingsScreen = new SettingsScreen([this] { equalizer.setGains(preferences.equalizer); applyRemote(); needsRerender = true; }, [this] { return remoteInfo(); }, [this] { return remote.running() ? pairingUrl(remote.url(), remote.pairingToken()) : std::string(); },
            [this] { settingsScreen = nullptr; preserveFocus = settingsNav; needsRerender = true; },
            [this] { removeSavedLogin(); logoutRequested = true; }, api ? api->serverUrl() : "", api ? api->userName() : "", updater, [this] { return job.valid(); });
        aurore::Application::pushActivity(settingsScreen);
    }
    void rememberQueue() {
        queueUndo = QueueUndo{queue, current, current, queueRevision + 1};
    }
    bool canUndoQueue() const {
        return queueUndo && queueUndo->revision == queueRevision && queueUndo->expectedPosition == current
            && (!music || (current < queue.size() && queueUndo->position < queueUndo->tracks.size()
                && queue[current].id == queueUndo->tracks[queueUndo->position].id));
    }
    void restoreQueueCover() {
        const auto art = current < queue.size() ? queue[current].coverArt : "";
        if (playerCoverId != art) { playerCoverId = art; playerCover->clear(); }
    }
    void addRemoteTracks(std::vector<Entry> tracks, bool next) {
        if (tracks.empty()) return;
        rememberQueue();
        const auto offset = next && !queue.empty() ? current + 1 : queue.size();
        for (auto& track : tracks) track.queuedManually = true;
        queue.insert(queue.begin() + offset, std::make_move_iterator(tracks.begin()), std::make_move_iterator(tracks.end()));
        restoreQueueCover();
        queueChanged();
        refreshPlayer();
    }
    void applyRemoteSong(Entry track, const std::string& action) {
        if (action != "play_now") { addRemoteTracks({std::move(track)}, action == "play_next"); return; }
        if (!audioReady) { remoteNotice = aurore::getStr("app/audio_error"); return; }
        if (current < queue.size() && queue[current].id == track.id) { play(current); return; }
        const auto index = queue.empty() ? 0 : current + (music ? 1 : 0);
        queue.insert(queue.begin() + index, std::move(track));
        queueChanged();
        play(index);
    }
    std::optional<Entry> findRemoteSong(const std::string& id) const {
        for (const auto* source : {&remoteResults, &remoteFavoriteTracks, &queue, &displayEntries, &favoriteTracks}) {
            const auto found = std::find_if(source->begin(), source->end(), [&](const Entry& entry) {
                return entry.kind == EntryKind::Song && entry.id == id;
            });
            if (found != source->end()) return *found;
        }
        return std::nullopt;
    }
    Entry fetchRemoteSong(const std::string& id) const {
        const auto body = Api::response(api->request("getSong", {{"id", id}}, salt()));
        return Api::entry(json_object_get(body.get(), "song"), EntryKind::Song);
    }
    void enqueueRemoteBatch(const RemoteCommand& command) {
        std::vector<Entry> tracks;
        tracks.reserve(command.ids.size());
        std::vector<size_t> missing;
        for (const auto& id : command.ids) {
            if (auto track = findRemoteSong(id)) tracks.push_back(std::move(*track));
            else {
                missing.push_back(tracks.size());
                tracks.emplace_back();
                tracks.back().id = id;
            }
        }
        const bool next = command.mode == "next";
        if (missing.empty()) { addRemoteTracks(std::move(tracks), next); return; }

        // Resolve all missing tracks before committing the batch to the queue.
        launch([this, tracks = std::move(tracks), missing = std::move(missing), next]() mutable {
            std::map<std::string, Entry> lookedUp;
            for (const auto index : missing) {
                auto& track = tracks[index];
                auto found = lookedUp.find(track.id);
                if (found == lookedUp.end()) found = lookedUp.emplace(track.id, fetchRemoteSong(track.id)).first;
                track = found->second;
            }
            return [this, tracks = std::move(tracks), next]() mutable { addRemoteTracks(std::move(tracks), next); };
        }, aurore::getStr("app/wait"));
    }
    std::vector<Entry> remoteSimilarSongs(const Entry& seed) const {
        std::vector<Entry> tracks;
        const auto count = "25";
        try {
            const auto body = Api::response(api->request("getSimilarSongs2", {{"id", seed.id}, {"count", count}}, salt()));
            tracks = Api::entries(body.get(), "similarSongs2", "song");
        } catch (const ApiError& error) {
            if (error.key != "subsonic" && !(error.key == "http_status" && error.detail == "404")) throw;
        }
        const auto otherTrack = [&](const Entry& track) { return track.id != seed.id; };
        if (std::none_of(tracks.begin(), tracks.end(), otherTrack) && !seed.artist.empty()) {
            // Older servers may have no recommendation provider. Use the same artist's library tracks.
            const auto body = Api::response(api->request("search3", {{"query", seed.artist},
                {"songCount", count}, {"artistCount", "0"}, {"albumCount", "0"}}, salt()));
            tracks = Api::entries(body.get(), "searchResult3", "song");
            tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&](const Entry& track) {
                if (!seed.artistId.empty() && !track.artistId.empty()) return track.artistId != seed.artistId;
                return track.artist != seed.artist;
            }), tracks.end());
        }
        std::set<std::string> seen{seed.id};
        tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&](const Entry& track) {
            return !seen.insert(track.id).second;
        }), tracks.end());
        if (tracks.size() > 25) tracks.resize(25);
        return tracks;
    }
    void startRemoteRadio(const RemoteCommand& command) {
        if (!audioReady) { remoteNotice = aurore::getStr("app/audio_error"); return; }
        launch([this, id = command.value, revision = command.revision, known = findRemoteSong(command.value)]() mutable {
            auto seed = known ? std::move(*known) : fetchRemoteSong(id);
            auto tracks = remoteSimilarSongs(seed);
            if (!tracks.empty()) tracks.insert(tracks.begin(), std::move(seed));
            return [this, tracks = std::move(tracks), revision]() mutable {
                if (revision != queueRevision) { remoteNotice = aurore::getStr("app/remote_queue_changed"); return; }
                if (tracks.empty()) { remoteNotice = aurore::getStr("app/remote_no_similar_tracks"); return; }
                setQueue(std::move(tracks));
                play(0);
            };
        }, aurore::getStr("app/wait"));
    }
    void editRemotePlaylist(const RemoteCommand& command) {
        launch([this, command]() -> std::function<void()> {
            if (command.action == "playlist_reorder") {
                const auto body = Api::response(api->request("getPlaylist", {{"id", command.value}}, salt(), 8 * 1024 * 1024));
                auto tracks = Api::entries(body.get(), "playlist", "entry");
                const auto from = static_cast<size_t>(command.position), to = static_cast<size_t>(command.destination);
                if (from >= tracks.size() || to >= tracks.size() || tracks[from].id != command.sourceId
                    || tracks[to].id != command.targetId) {
                    return [this] { remoteNotice = aurore::getStr("app/remote_playlist_changed"); };
                }
                if (from == to) return [] {};
                if (from < to) std::rotate(tracks.begin() + from, tracks.begin() + from + 1, tracks.begin() + to + 1);
                else std::rotate(tracks.begin() + to, tracks.begin() + from, tracks.begin() + from + 1);
                std::vector<std::pair<std::string, std::string>> params{{"playlistId", command.value}};
                for (const auto& track : tracks) params.emplace_back("songId", track.id);
                api->createPlaylist(params, salt());
            } else {
                std::vector<std::pair<std::string, std::string>> params{{"playlistId", command.value}};
                if (command.action == "playlist_rename") params.emplace_back("name", command.name);
                else for (const auto& id : command.ids) params.emplace_back("songIdToAdd", id);
                api->updatePlaylist(params, salt());
            }
            return [this, id = command.value] {
                playlistsLoaded = false;
                // Collection playback fetches a fresh copy after an edit.
                if (remoteDetail && remoteDetail->kind == EntryKind::Playlist && remoteDetail->id == id) remoteDetail.reset();
            };
        }, aurore::getStr("app/playlists"));
    }
    bool handleRemoteLibrary(const RemoteCommand& command) {
        if (command.action == "enqueue_batch") enqueueRemoteBatch(command);
        else if (command.action == "song_radio") startRemoteRadio(command);
        else if (command.action == "playlist_append" || command.action == "playlist_rename"
            || command.action == "playlist_reorder") editRemotePlaylist(command);
        else return false;
        return true;
    }
    void completeRemoteReceipt() {
        if (remoteReceipt.empty()) return;
        if (remoteNotice.empty() && (remoteReceiptAction == "search" || remoteReceiptAction == "library" || remoteReceiptAction == "open")) {
            auto result = jsonOwner(json_object());
            publishRemoteResults(result.get());
            std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(result.get(), JSON_COMPACT), std::free);
            if (encoded) {
                remoteResultDocuments.push_back(std::make_shared<RemoteDocument>(RemoteDocument{
                    "/api/result/" + remoteReceipt, encoded.get()}));
                if (remoteResultDocuments.size() > 6) remoteResultDocuments.pop_front();
            }
        }
        remoteReceipts.emplace_back(std::move(remoteReceipt), remoteNotice);
        remoteReceipt.clear();
        if (remoteReceipts.size() > 32) remoteReceipts.pop_front();
    }
    void editQueue(const RemoteCommand& command) {
        if (command.revision != queueRevision || (queue.empty() && command.action != "queue_undo")) {
            remoteNotice = aurore::getStr("app/remote_queue_changed");
            return;
        }
        if (command.action == "queue_undo") {
            if (!canUndoQueue()) { remoteNotice = aurore::getStr("app/remote_queue_changed"); return; }
            const auto before = current < queue.size() ? queue[current].id : "";
            queue = std::move(queueUndo->tracks);
            current = queueUndo->position;
            if (lyricsScreen && current < queue.size() && queue[current].id != before) loadLyrics();
            queueUndo.reset();
            restoreQueueCover();
            queueChanged();
            refreshPlayer();
            return;
        }
        if (command.action == "queue_save") {
            std::vector<std::pair<std::string, std::string>> params{{"name", command.value}};
            for (const auto& track : queue) params.emplace_back("songId", track.id);
            launch([this, params = std::move(params)] {
                api->createPlaylist(params, salt());
                return [] {};
            }, aurore::getStr("app/playlists"));
            return;
        }
        if (command.action == "queue_clear") {
            if (current + 1 == queue.size()) return;
            rememberQueue();
            queue.erase(queue.begin() + current + 1, queue.end());
            queueChanged();
            refreshPlayer();
            return;
        }
        if (command.position >= static_cast<json_int_t>(queue.size())) {
            remoteNotice = aurore::getStr("app/remote_queue_changed");
            return;
        }
        const auto index = static_cast<size_t>(command.position);
        if (command.action == "queue_play") { play(index); return; }
        if (command.action == "queue_remove") {
            if (index == current && music) {
                remoteNotice = aurore::getStr("app/remote_queue_changed");
                return;
            }
            const bool removingCurrent = index == current;
            rememberQueue();
            queue.erase(queue.begin() + index);
            if (index < current || (removingCurrent && current > 0 && current == queue.size())) --current;
            if (removingCurrent) {
                playerCoverId = queue.empty() ? "" : queue[current].coverArt;
                playerCover->clear();
                if (lyricsScreen && queue.empty()) { lyricsScreen->setTrack({}); lyricsScreen->setLyrics({}); }
                else if (lyricsScreen) loadLyrics();
            }
        } else {
            const bool up = command.action == "queue_up";
            if (command.action != "queue_move" && ((up && index == 0) || (!up && index + 1 == queue.size()))) return;
            const auto destination = command.action == "queue_move" ? static_cast<size_t>(command.destination)
                : up ? index - 1 : index + 1;
            if (destination >= queue.size() || index == destination) return;
            rememberQueue();
            if (index < destination) std::rotate(queue.begin() + index, queue.begin() + index + 1, queue.begin() + destination + 1);
            else std::rotate(queue.begin() + destination, queue.begin() + index, queue.begin() + index + 1);
            if (current == index) current = destination;
            else if (index < current && current <= destination) --current;
            else if (destination <= current && current < index) ++current;
        }
        queueUndo->expectedPosition = current;
        queueChanged();
        refreshPlayer();
    }
    void handleRemote(const RemoteCommand& command) {
        if (command.action == "lyrics") {
            if (current < queue.size() && queue[current].id == command.value) requestLyrics(command.value);
            return;
        }
        remoteNotice.clear();
        if (command.action == "toggle") {
            if (music) togglePause();
            else if (api && current < queue.size()) play(current);
            return;
        }
        if (command.action == "stop") { suppressPlayback = true; stop(); refreshPlayer(); return; }
        if (command.action == "previous") { if (current > 0) play(current - 1); return; }
        if (command.action == "next") { playNextTrack(); return; }
        if (command.action == "browse_back") {
            if (!remoteParents.empty()) {
                remoteResults = std::move(remoteParents.back().entries);
                remoteView = std::move(remoteParents.back().title);
                remoteDetail = std::move(remoteParents.back().detail);
                remoteParents.pop_back();
            }
            return;
        }
        if (!api) { configure(); if (!api) return; }
        if (command.action.rfind("queue_", 0) == 0) { editQueue(command); return; }
        if (command.checkedRevision && command.revision != queueRevision) {
            remoteNotice = aurore::getStr("app/remote_queue_changed");
            return;
        }
        if (command.action == "guest_enable" || command.action == "guest_disable") {
            if (command.action == "guest_disable") remote.setGuestInvite({}, {});
            else if (!remote.guestEnabled()) {
                const auto invite = salt();
                auto image = pairingQrSvg(remote.guestUrl(invite));
                if (image.empty()) remoteNotice = aurore::getStr("app/remote_start_error");
                else remote.setGuestInvite(invite, std::move(image));
            }
            return;
        }
        if (command.action == "resume_listening") { resumeListening(); return; }
        if (command.action == "shuffle_upcoming") { shuffleUpcoming(); return; }
        if (command.action == "repeat") { setRepeat(command.mode); return; }
        if (command.action == "sleep_timer") { setSleepTimer(command.mode, command.minutes); return; }
        if (command.action == "volume") { setPlaybackVolume(command.percent); return; }
        if (command.action == "mute") { setPlaybackMuted(command.muted); return; }
        if (handleRemoteLibrary(command)) return;
        if (command.action == "seek") {
            if (!music || current >= queue.size() || queue[current].id != command.value
                || command.position / 1000 >= queue[current].duration || (stream && stream->size() < 0)
                || Mix_SetMusicPosition(command.position / 1000.0) != 0) {
                remoteNotice = aurore::getStr("app/remote_seek_error");
                return;
            }
            if (stream) stream->seekPlaybackClock(command.position); else clock.seek(command.position);
            return;
        }
        if (command.action == "star" || command.action == "unstar") {
            launch([this, command] {
                Api::response(api->request(command.action, {{"id", command.value}}, salt()));
                return [this, command] {
                    remoteStars[command.value] = command.action == "star";
                    remoteFavoritePages.reset();
                    favoritesLoaded = false;
                };
            }, aurore::getStr("app/starred"));
            return;
        }
        if (command.action == "home") {
            launch([this] {
                auto albums = [this](const char* type) {
                    auto body = Api::response(api->request("getAlbumList2", {{"type", type}, {"size", "12"}}, salt()));
                    return Api::entries(body.get(), "albumList2", "album");
                };
                auto recent = albums("recent");
                auto newest = albums("newest");
                return [this, recent = std::move(recent), newest = std::move(newest)]() mutable {
                    remoteRecent = std::move(recent);
                    remoteNewest = std::move(newest);
                    remoteHomeLoaded = true;
                };
            }, aurore::getStr("app/play_again"));
            return;
        }
        if (command.action == "library") {
            remoteInlineResults = command.receipt.empty();
            launch([this, command] {
                std::vector<Entry> entries;
                if (command.kind == "playlist") {
                    auto body = Api::response(api->request("getPlaylists", {}, salt()));
                    entries = Api::entries(body.get(), "playlists", "playlist");
                    sortEntries(entries, EntryKind::Playlist, 0);
                } else {
                    const bool albums = command.kind == "album";
                    auto body = Api::response(api->request(albums ? "getAlbumList2" : "search3", albums
                        ? std::vector<std::pair<std::string, std::string>>{{"type", "alphabeticalByName"}, {"size", "50"}, {"offset", std::to_string(command.position)}}
                        : std::vector<std::pair<std::string, std::string>>{{"query", ""}, {"artistCount", "50"}, {"artistOffset", std::to_string(command.position)}, {"albumCount", "0"}, {"songCount", "0"}}, salt()));
                    entries = Api::entries(body.get(), albums ? "albumList2" : "searchResult3", command.kind.c_str());
                }
                return [this, command, entries = std::move(entries)]() mutable {
                    remoteMore = command.kind != "playlist" && entries.size() == 50;
                    remoteOffset = command.position;
                    remoteResults = std::move(entries);
                    remoteView = aurore::getStr(command.kind == "album" ? "app/albums" : command.kind == "artist" ? "app/artists" : "app/playlists");
                    remoteResultsSet = true;
                    remoteDetail.reset();
                    remoteParents.clear();
                };
            }, aurore::getStr("app/wait"));
            return;
        }
        if (command.action == "collection") {
            auto apply = [this, command](std::vector<Entry> tracks) {
                if (command.checkedRevision && command.revision != queueRevision) {
                    remoteNotice = aurore::getStr("app/remote_queue_changed");
                    return;
                }
                if (command.mode == "next" || command.mode == "append") {
                    addRemoteTracks(std::move(tracks), command.mode == "next");
                } else if (!tracks.empty()) {
                    if (command.mode == "shuffle") {
                        uint32_t seed; fillRandomBytes(&seed, sizeof(seed)); std::mt19937 generator(seed);
                        tracks = shuffledFavorites(std::move(tracks), generator);
                    }
                    setQueue(std::move(tracks));
                    play(0);
                }
            };
            if (remoteDetail && remoteDetail->id == command.value && remoteKind(remoteDetail->kind) == command.kind) {
                apply(remoteResults);
            } else {
                launch([this, command, apply] {
                    const bool album = command.kind == "album";
                    auto body = Api::response(api->request(album ? "getAlbum" : "getPlaylist", {{"id", command.value}}, salt(), 8 * 1024 * 1024));
                    auto tracks = Api::entries(body.get(), album ? "album" : "playlist", album ? "song" : "entry");
                    return [apply, tracks = std::move(tracks)]() mutable { apply(std::move(tracks)); };
                }, aurore::getStr("app/wait"));
            }
            return;
        }
        if (command.action == "play_now" || command.action == "play_next" || command.action == "enqueue") {
            for (const auto* source : {&remoteResults, &remoteFavoriteTracks, &queue, &displayEntries, &favoriteTracks}) {
                const auto found = std::find_if(source->begin(), source->end(), [&](const Entry& entry) {
                    return entry.kind == EntryKind::Song && entry.id == command.value;
                });
                if (found != source->end()) { applyRemoteSong(*found, command.action); return; }
            }
            launch([this, command] {
                auto body = Api::response(api->request("getSong", {{"id", command.value}}, salt()));
                auto track = Api::entry(json_object_get(body.get(), "song"), EntryKind::Song);
                return [this, command, track = std::move(track)]() mutable { applyRemoteSong(std::move(track), command.action); };
            }, aurore::getStr("app/wait"));
            return;
        }
        if (command.action == "play" || command.action == "play_favorite") {
            const bool favorite = command.action == "play_favorite";
            for (const auto* source : {&remoteFavoriteTracks, &remoteResults, &displayEntries, &favoriteTracks, &queue}) {
                if (favorite && source != &remoteFavoriteTracks) break;
                if (command.action == "play" && source == &remoteFavoriteTracks) continue;
                const auto found = std::find_if(source->begin(), source->end(), [&](const Entry& entry) { return entry.kind == EntryKind::Song && entry.id == command.value; });
                if (found != source->end()) {
                    if (source == &queue) play(static_cast<size_t>(std::distance(queue.cbegin(), found)));
                    else {
                        std::vector<Entry> tracks;
                        std::copy_if(source->begin(), source->end(), std::back_inserter(tracks), [](const Entry& entry) { return entry.kind == EntryKind::Song; });
                        const auto selected = std::find_if(tracks.begin(), tracks.end(), [&](const Entry& entry) { return entry.id == command.value; });
                        const auto index = static_cast<size_t>(std::distance(tracks.begin(), selected));
                        setQueue(std::move(tracks));
                        play(index);
                    }
                    return;
                }
            }
            remoteNotice = aurore::getStr("app/remote_unknown_song"); return;
        }
        if (command.action == "search") {
            remoteInlineResults = command.receipt.empty();
            const auto query = command.value;
            const auto type = command.searchType;
            const auto loading = type == "artist" ? aurore::getStr("app/loading_artists")
                : type == "album" ? aurore::getStr("app/loading_albums") : aurore::getStr("app/loading_songs");
            launch([this, query, type] {
                auto body = Api::response(api->request("search3", {{"query", query},
                    {"artistCount", type == "artist" || type == "all" ? "50" : "0"},
                    {"albumCount", type == "album" || type == "all" ? "50" : "0"},
                    {"songCount", type == "song" || type == "all" ? "50" : "0"}}, salt()));
                std::vector<Entry> results;
                for (const auto* kind : {"song", "artist", "album"}) {
                    if (type != "all" && type != kind) continue;
                    auto entries = Api::entries(body.get(), "searchResult3", kind);
                    results.insert(results.end(), std::make_move_iterator(entries.begin()), std::make_move_iterator(entries.end()));
                }
                return [this, type, results = std::move(results)]() mutable {
                    remoteResults = std::move(results); remoteResultsSet = true;
                    remoteView = type == "artist" ? aurore::getStr("app/artists")
                        : type == "album" ? aurore::getStr("app/albums") : aurore::getStr("app/songs");
                    remoteDetail.reset();
                    remoteMore = false;
                    remoteOffset = 0;
                    remoteParents.clear();
                };
            }, loading);
        } else if (command.action == "open") {
            const auto found = std::find_if(remoteResults.begin(), remoteResults.end(), [&](const Entry& entry) {
                return entry.id == command.value && entry.kind != EntryKind::Song;
            });
            const auto kind = command.kind.empty() && found != remoteResults.end() ? std::string(remoteKind(found->kind)) : command.kind;
            if (kind.empty()) { remoteNotice = aurore::getStr("app/remote_unknown_song"); return; }
            const bool keepParent = command.receipt.empty();
            remoteInlineResults = keepParent;
            launch([this, id = command.value, kind, keepParent] {
                const bool isArtist = kind == "artist", isPlaylist = kind == "playlist";
                auto body = Api::response(api->request(isArtist ? "getArtist" : isPlaylist ? "getPlaylist" : "getAlbum",
                    {{"id", id}}, salt(), 8 * 1024 * 1024));
                auto info = Api::entry(json_object_get(body.get(), kind.c_str()),
                    isArtist ? EntryKind::Artist : isPlaylist ? EntryKind::Playlist : EntryKind::Album);
                auto results = Api::entries(body.get(), kind.c_str(), isArtist ? "album" : isPlaylist ? "entry" : "song");
                if (!isArtist) for (auto& track : results) if (track.coverArt.empty()) track.coverArt = info.coverArt;
                return [this, keepParent, info = std::move(info), results = std::move(results)]() mutable {
                    if (keepParent) remoteParents.push_back({std::move(remoteResults), std::move(remoteView), std::move(remoteDetail)});
                    remoteView = info.title;
                    remoteDetail = std::move(info);
                    remoteResults = std::move(results);
                    remoteResultsSet = true;
                };
            }, aurore::getStr("app/wait"));
        } else if (command.action == "favorites" || command.action == "shuffle") {
            const bool shuffle = command.action == "shuffle";
            const auto unknownArtist = aurore::getStr("app/unknown_artist");
            launch([this, shuffle, unknownArtist, command] {
                auto body = Api::response(api->request("getStarred2", {}, salt(), 8 * 1024 * 1024));
                auto tracks = Api::entries(body.get(), "starred2", "song");
                auto favorites = std::make_shared<RemoteFavoritePages>();
                constexpr size_t pageSize = 50;
                for (size_t start = 0; start < tracks.size(); start += pageSize) {
                    auto page = jsonOwner(json_array());
                    for (size_t i = start; i < std::min(start + pageSize, tracks.size()); ++i) {
                        if (json_array_append_new(page.get(), remoteEntry(tracks[i], unknownArtist)) != 0) throw std::bad_alloc();
                    }
                    std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(page.get(), JSON_COMPACT), std::free);
                    if (!encoded) throw std::bad_alloc();
                    favorites->pages.emplace_back(encoded.get());
                }
                return [this, tracks = std::move(tracks), favorites = std::move(favorites), shuffle, command]() mutable {
                    favoriteTracks = tracks; remoteFavoriteTracks = std::move(tracks);
                    favorites->path = "/api/favorites/" + std::to_string(++remoteFavoriteRevision) + "/";
                    if (!remoteFavoritePages || remoteFavoritePages->pages != favorites->pages)
                        remoteFavoritePages = std::move(favorites);
                    if (shuffle && command.checkedRevision && command.revision != queueRevision)
                        remoteNotice = aurore::getStr("app/remote_queue_changed");
                    else if (shuffle) shuffleFavorites();
                };
            }, aurore::getStr("app/loading_favorites"));
        }
    }
    void publishLyrics(json_t* state, const std::string& id, long long elapsedMs) {
        if (id != lyricsTrack) {
            if (id == lyricsRequested) json_object_set_new(state, "lyrics", json_pack("{s:s}", "status", "loading"));
            return;
        }
        if (currentLyrics.empty()) {
            json_object_set_new(state, "lyrics", json_pack("{s:s}", "status", lyricsError.empty() ? "unavailable" : "error"));
            return;
        }
        if (!remoteLyricsDocument) {
            auto lines = jsonOwner(json_array());
            for (const auto& line : currentLyrics.lines)
                json_array_append_new(lines.get(), json_string(line.text.c_str()));
            std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(lines.get(), JSON_COMPACT), std::free);
            if (!encoded) {
                json_object_set_new(state, "lyrics", json_pack("{s:s}", "status", "error"));
                return;
            }
            remoteLyricsDocument = std::make_shared<RemoteDocument>(RemoteDocument{
                "/api/lyrics/" + std::to_string(++remoteLyricsRevision), encoded.get()});
        }
        json_object_set_new(state, "lyrics", json_pack("{s:s,s:s,s:i}", "status", "ready",
            "path", remoteLyricsDocument->path.c_str(), "activeLine", music ? currentLyrics.activeLine(elapsedMs) : -1));
    }
    void publishQueue(json_t* state) {
        if (!queue.empty() && !remoteQueueDocument) {
            auto tracks = jsonOwner(json_array());
            const auto unknownArtist = aurore::getStr("app/unknown_artist");
            for (const auto& track : queue) json_array_append_new(tracks.get(), remoteEntry(track, unknownArtist));
            std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(tracks.get(), JSON_COMPACT), std::free);
            if (encoded) remoteQueueDocument = std::make_shared<RemoteDocument>(RemoteDocument{
                "/api/queue/" + std::to_string(queueRevision), encoded.get()});
        }
        const bool manual = current + 1 < queue.size() &&
            std::any_of(queue.begin() + current + 1, queue.end(), [](const Entry& entry) { return entry.queuedManually; });
        json_object_set_new(state, "queue", json_pack("{s:I,s:I,s:I,s:s,s:b,s:b}",
            "revision", queueRevision, "position", static_cast<json_int_t>(current),
            "count", static_cast<json_int_t>(queue.size()), "path", remoteQueueDocument ? remoteQueueDocument->path.c_str() : "",
            "manual", manual, "undo", canUndoQueue()));
    }
    void prepareRemoteArt(const std::string& id, bool hero, std::string& previous,
        std::shared_ptr<const RemoteDocument>& document) {
        if (previous != id) { previous = id; document.reset(); }
        if (id.empty() || document) return;
        const auto key = std::string(hero ? "768:" : "256:") + id;
        auto cached = coverCache.find(key);
        if (cached == coverCache.end()) { requestCover(id, key, hero); return; }
        const auto& bytes = cached->second.bytes;
        if (bytes.size() < 8) return;
        const auto* data = reinterpret_cast<const unsigned char*>(bytes.data());
        const char* type = data[0] == 0xff && data[1] == 0xd8 ? "image/jpeg"
            : data[0] == 0x89 && std::memcmp(data + 1, "PNG\r\n\x1a\n", 7) == 0 ? "image/png"
            : std::memcmp(data, "RIFF", 4) == 0 && bytes.size() >= 12 && std::memcmp(data + 8, "WEBP", 4) == 0 ? "image/webp" : nullptr;
        if (type) document = std::make_shared<RemoteDocument>(RemoteDocument{
            "/api/art/" + std::to_string(++remoteArtRevision), std::string(bytes.begin(), bytes.end()), type});
    }
    void publishRemoteResults(json_t* root, bool includeEntries = true) {
        const auto unknownArtist = aurore::getStr("app/unknown_artist");
        if (remoteDetail) {
            auto detail = remoteEntry(*remoteDetail, unknownArtist);
            if (remoteDetailArt && remoteDetailArtId == remoteDetail->coverArt)
                json_object_set_new(detail, "art", json_string(remoteDetailArt->path.c_str()));
            json_object_set_new(root, "detail", detail);
        }
        json_object_set_new(root, "offset", json_integer(remoteOffset));
        json_object_set_new(root, "more", json_boolean(remoteMore));
        if (!includeEntries) return;
        const auto& source = remoteResultsSet ? remoteResults : displayEntries;
        auto songs = json_array();
        auto collections = json_array();
        for (const auto& entry : source) {
            if (entry.kind == EntryKind::Song) json_array_append_new(songs, remoteEntry(entry, unknownArtist));
            else if (remoteResultsSet) json_array_append_new(collections, remoteEntry(entry, unknownArtist));
        }
        json_object_set_new(root, "songs", songs);
        json_object_set_new(root, "collections", collections);
    }
    void publishRemote() {
        if (!remote.running()) return;
        const auto now = std::chrono::steady_clock::now();
        if (now - remotePublished < std::chrono::milliseconds(500)) return;
        remotePublished = now;
        auto root = jsonOwner(json_object());
        json_object_set_new(root.get(), "busy", json_boolean(job.valid()));
        json_object_set_new(root.get(), "playing", json_boolean(music != nullptr));
        json_object_set_new(root.get(), "paused", json_boolean(music && paused));
        json_object_set_new(root.get(), "view", json_string((remoteResultsSet ? remoteView : heading->getFullText()).c_str()));
        json_object_set_new(root.get(), "notice", json_string(remoteNotice.c_str()));
        json_object_set_new(root.get(), "canBrowseBack", json_boolean(!remoteParents.empty()));
        json_object_set_new(root.get(), "empty", json_boolean(remoteResultsSet && remoteResults.empty()));
        json_object_set_new(root.get(), "songsLoaded", json_boolean(remoteResultsSet));
        publishQueue(root.get());
        publishPlaybackOptions(root.get());
        json_object_set_new(root.get(), "guestEnabled", json_boolean(remote.guestEnabled()));
        json_object_set_new(root.get(), "guestRevision", json_integer(remote.guestInviteRevision()));
        const auto unknownArtist = aurore::getStr("app/unknown_artist");
        auto asJson = [&](const std::vector<Entry>& entries) {
            auto array = json_array();
            for (const auto& entry : entries) json_array_append_new(array, remoteEntry(entry, unknownArtist));
            return array;
        };
        if (remoteHomeLoaded) json_object_set_new(root.get(), "home", json_pack("{s:o,s:o}",
            "recent", asJson(remoteRecent), "newest", asJson(remoteNewest)));
        prepareRemoteArt(remoteDetail ? remoteDetail->coverArt : "", false, remoteDetailArtId, remoteDetailArt);
        prepareRemoteArt(current < queue.size() ? queue[current].coverArt : "", true, remoteArtId, remoteArt);
        auto receipts = json_object();
        for (const auto& [id, error] : remoteReceipts)
            json_object_set_new(receipts, id.c_str(), json_string(error.c_str()));
        json_object_set_new(root.get(), "receipts", receipts);
        auto labels = json_object();
        for (const auto* key : {"previous", "next", "stop", "search", "favorite_songs", "shuffle_all", "play", "pause", "playing", "paused", "stopped", "choose_music"})
            json_object_set_new(labels, key, json_string(aurore::getStr(std::string("app/") + key).c_str()));
        json_object_set_new(root.get(), "labels", labels);
        if (current < queue.size()) {
            auto track = remoteEntry(queue[current], unknownArtist);
            if (remoteArt) json_object_set_new(track, "art", json_string(remoteArt->path.c_str()));
            if (auto star = remoteStars.find(queue[current].id); star != remoteStars.end())
                json_object_set_new(track, "starred", json_boolean(star->second));
            json_object_set_new(root.get(), "current", track);
            const auto elapsedMs = playbackMilliseconds();
            json_object_set_new(root.get(), "elapsed", json_integer(elapsedMs));
            json_object_set_new(root.get(), "seekable", json_boolean(music && (!stream || stream->size() >= 0)));
            const auto clockText = playbackTime(elapsedMs / 1000) + " / " + playbackTime(queue[current].duration);
            json_object_set_new(root.get(), "time", json_string(clockText.c_str()));
            publishLyrics(root.get(), queue[current].id, elapsedMs);
        }
        if (remoteFavoritePages) {
            json_object_set_new(root.get(), "favorites", json_pack("{s:s,s:I}", "path", remoteFavoritePages->path.c_str(),
                "pages", static_cast<json_int_t>(remoteFavoritePages->pages.size())));
        }
        publishRemoteResults(root.get(), remoteInlineResults);
        char* encoded = json_dumps(root.get(), JSON_COMPACT);
        if (encoded) {
            remote.publish(encoded, remoteFavoritePages,
                current < queue.size() && queue[current].id == lyricsTrack ? remoteLyricsDocument : nullptr, remoteQueueDocument, remoteArt, remoteDetailArt, remoteResultDocuments);
            std::free(encoded);
        }
    }
    void logout() {
        logoutRequested = false;
        persistListening(true);
        savedListening.reset();
        listeningFile.clear();
        playbackOptions = {};
        remote.stop(); suppressPlayback = true; stop();
        if (api) api->cancel();
        if (job.valid()) { job.wait(); try { job.get(); } catch (...) {} }
        if (lyricsJob.valid()) { try { lyricsJob.get(); } catch (...) {} }
        waitCoverJobs();
        retiredStreams.clear(); // Joins download threads before their Api goes away.
        api.reset();
        setQueue({});
        homeSections = {}; homeLoaded = false; homeSelectedRow = homeSelectedItem = 0;
        favoriteAlbums.clear(); favoriteTracks.clear(); favoritesLoaded = false; cachedAlbums.clear();
        playlists.clear(); playlistsLoaded = false; openedPlaylist = {}; playlistParentOffset = 0;
        searchAlbums.clear(); artistAlbums.clear(); albumQuery.clear(); artistCatalog = {}; songCatalog = {}; artistParentOffset = 0; selectedArtistId.clear(); openedAlbum = {}; selectedArtist.clear(); selectedAlbum.clear();
        searchCacheValid = false; albumOrder = 0; returnMode = LibraryMode::Home; returnOffset = 0;
        remoteResults.clear(); remoteResultsSet = false; remoteInlineResults = true; remoteView.clear(); remoteNotice.clear(); remoteError.clear();
        remoteDetail.reset(); remoteArt.reset(); remoteDetailArt.reset(); remoteRecent.clear(); remoteNewest.clear(); remoteHomeLoaded = remoteMore = false; remoteOffset = 0;
        remoteReceipts.clear(); remoteReceipt.clear(); remoteResultDocuments.clear(); remoteStars.clear(); queueUndo.reset();
        remoteFavoritePages.reset();
        remoteFavoriteTracks.clear();
        remoteParents.clear();
        lyricsRequested.clear(); lyricsLoading.clear(); lyricsTrack.clear(); lyricsError.clear();
        currentLyrics = {}; remoteLyricsDocument.reset();
        coverCache.clear(); playerCover->clear(); playerCoverId.clear();
        restoreAlbums = false; reloadLyrics = false;
        if (settingsScreen) aurore::Application::popActivity();
        mode = LibraryMode::Home; favoritesMode = false; favoriteSongs = false;
        preserveFocus = reload;
        show({}, false);
        heading->setText(aurore::getStr("app/signed_out"));
        libraryInfo->setText(aurore::getStr("app/logout_hint"));
        status->setText(aurore::getStr("app/login_required"));
        trackTitle->setText(aurore::getStr("app/choose_music"));
        trackArtist->setText(aurore::getStr("app/choose_track"));
        queueInfo->setText(aurore::getStr("app/no_track"));
        sourceInfo->setText("");
        playerState->setText(aurore::getStr("app/signed_out"));
        orderButton->setText(aurore::getStr("app/order_name"));
        needsRerender = false; loginRequested = true;
    }
    void openLogin() {
        if (loginScreen) return;
        loginRequested = false;
        loginScreen = new LoginScreen(salt, [this] { loginSavedRequested = true; },
            [this] { loginScreen = nullptr; preserveFocus = homeNav; needsRerender = true; });
        aurore::Application::pushActivity(loginScreen);
    }
    void configure() {
        try {
            auto config = loadLoginConfig();
            if (!config) { api.reset(); loginRequested = true; status->setText(aurore::getStr("app/login_required")); return; }
            api = std::make_unique<Api>(config.get()); loginRequested = false;
            loadListening();
            applyRemote();
        } catch (...) { api.reset(); loginRequested = true; status->setText(aurore::getStr("app/login_config_error")); }
    }

public:
    void checkForUpdates(bool installed) {
        updater.launchedFromInstallPath = installed;
        updater.start();
    }
    bool updateStaged() const { return updater.staged; }
    ~App() override { if (loginScreen) loginScreen->closed = {}; if (lyricsScreen) lyricsScreen->closed = {}; if (settingsScreen) settingsScreen->closed = {}; shutdown(); }
    aurore::View* createContentView() override {
        accent = nvgRGB(116, 220, 255);
        muted = nvgRGB(181, 190, 215);
        panel = nvgRGBA(73, 69, 116, 120);
        auto root = new MusicSurface();
        root->setPadding(20, 24, 10, 24);
        auto body = new aurore::Box(aurore::Axis::ROW);
        body->setHeight(0);
        body->setGrow(1);

        sidebar = new aurore::Box(aurore::Axis::COLUMN);
        sidebar->setWidth(232); sidebar->setShrink(0); sidebar->setPadding(16);
        sidebar->setMarginRight(24); sidebar->setCornerRadius(18);
        sidebar->setBackgroundColor(nvgRGBA(82, 91, 139, 28));
        clockLabel = label(sidebar, clockText(), 15, 24);
        clockLabel->setTextColor(muted);
        auto brand = new aurore::Box(aurore::Axis::ROW); brand->setHeight(44); brand->setShrink(0);
        auto logo = new aurore::Image(); logo->setDimensions(34, 34); logo->setMarginRight(8);
        logo->setImageFromRes("img/navidrome-logo.png"); brand->addView(logo);
        brandTitle = label(brand, "Navidrome NX", 19, 38); sidebar->addView(brand);
        tagline = label(sidebar, aurore::getStr("app/tagline"), 12, 20); tagline->setTextColor(muted);
        collapseButton = button(sidebar, "\ue5c4", [this] { toggleSidebar(); });
        collapseButton->setId("sidebar/collapse"); collapseButton->setHeight(36); collapseButton->setMarginRight(0);
        auto nav = new aurore::Box(aurore::Axis::COLUMN); nav->setMarginTop(6);
        homeNav = button(nav, "", [this] { if (!job.valid()) { preserveFocus = homeNav; loadHome(); } });
        artistsNav = button(nav, "", [this] { if (!job.valid()) { preserveFocus = artistsNav; loadArtists(0); } });
        albumsNav = button(nav, "", [this] { if (!job.valid()) { preserveFocus = albumsNav; loadAlbums(0); } });
        songsNav = button(nav, "", [this] { if (!job.valid()) { preserveFocus = songsNav; loadSongs(0); } });
        playlistsNav = button(nav, "", [this] { if (!job.valid()) { preserveFocus = playlistsNav; loadPlaylists(); } });
        favorites = button(nav, "", [this] { if (!job.valid()) { preserveFocus = favorites; loadFavorites(true); } });
        lyricsNav = button(nav, "", [this] { loadLyrics(); });
        settingsNav = button(nav, "", [this] { openSettings(); });
        menuLabels = {
            {homeNav, {"\ue88a", "app/home"}},
            {artistsNav, {"\ue7fd", "app/artists"}}, {albumsNav, {"\ue019", "app/albums"}},
            {playlistsNav, {"\ue05f", "app/playlists"}}, {songsNav, {"\ue03d", "app/songs"}}, {favorites, {"\ue87d", "app/nav_favorite_songs"}},
            {lyricsNav, {"\ue244", "app/lyrics"}}, {settingsNav, {"\ue8b8", "app/settings"}},
        };
        for (const auto& item : menuLabels) {
            item.first->setId(item.second.second);
            item.first->setJustifyContent(aurore::JustifyContent::FLEX_START);
            item.first->applyXMLAttribute("textHorizontalAlign", "left");
            item.first->applyXMLAttribute("fontSize", "16"); item.first->setPadding(6);
            item.first->setHeight(36); item.first->setMarginBottom(4); item.first->setMarginRight(0);
            item.first->setCornerRadius(8); item.first->setHighlightCornerRadius(8);
            item.first->updateActionHint(aurore::BUTTON_A, aurore::getStr(item.second.second));
        }
        sidebar->addView(nav); sidebar->addView(new aurore::Padding());
        body->addView(sidebar);

        library = new aurore::Box(aurore::Axis::COLUMN);
        library->setWidth(0);
        library->setGrow(1);
        auto libraryHeader = new aurore::Box(aurore::Axis::ROW); libraryHeader->setHeight(44); libraryHeader->setShrink(0);
        heading = label(libraryHeader, aurore::getStr("app/home"), 32, 40); heading->setWidth(0); heading->setGrow(1);
        reload = button(libraryHeader, "\ue5d5", [this] { refreshLibrary(); });
        reload->setWidth(44); reload->setPadding(6); reload->setMarginRight(0); reload->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/refresh"));
        library->addView(libraryHeader);
        libraryInfo = label(library, aurore::getStr("app/collection_hint"), 18, 26);
        libraryInfo->setTextColor(muted);
        auto toolbar = new aurore::Box(aurore::Axis::ROW);
        toolbar->setMarginTop(8); toolbar->setMarginBottom(6);
        back = button(toolbar, aurore::getStr("app/back"), [this] { goBack(); }); back->setId("library/back");
        searchButton = button(toolbar, aurore::getStr("app/search"), [this] { promptSearch(); }); searchButton->setId("library/search");
        clearSearch = button(toolbar, aurore::getStr("app/clear_search"), [this] { clearCollectionSearch(); }); clearSearch->setId("library/clear_search");
        orderButton = button(toolbar, aurore::getStr("app/order_name"), [this] { cycleOrder(); }); orderButton->setId("library/order");
        viewToggle = button(toolbar, "\ue8f0", [this] { toggleCollectionView(); }); viewToggle->setWidth(180); viewToggle->setPadding(6); viewToggle->applyXMLAttribute("fontSize", "16"); viewToggle->setId("library/view");
        favoriteKind = button(toolbar, aurore::getStr("app/nav_favorite_albums"), [this] { if (!job.valid()) { preserveFocus = favoriteKind; showFavoritePage(!favoriteSongs, 0); } }); favoriteKind->setId("library/favorites_kind");
        shuffleButton = button(toolbar, aurore::getStr("app/shuffle_all"), [this] { shuffleFavorites(); }); shuffleButton->setId("library/shuffle");
        library->addView(toolbar);
        status = label(library, aurore::getStr("app/connecting"), 16, 40);
        status->setSingleLine(false);
        status->setTextColor(muted);
        scroll = new aurore::ScrollingFrame();
        scroll->setHeight(0);
        scroll->setGrow(1);
        library->addView(scroll);
        pagination = new aurore::Box(aurore::Axis::ROW); pagination->setHeight(46); pagination->setShrink(0); pagination->setMarginTop(8);
        pagination->setJustifyContent(aurore::JustifyContent::CENTER);
        pagePrevious = button(pagination, "\ue5cb", [this] { pageLibrary(-50); }); pagePrevious->setWidth(52); pagePrevious->setPadding(6);
        pagePrevious->setId("library/previous_page"); pagePrevious->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/previous_page"));
        pageIndicator = label(pagination, "", 16, 42); pageIndicator->setWidth(180); pageIndicator->setHorizontalAlign(aurore::HorizontalAlign::CENTER);
        pageNext = button(pagination, "\ue5cc", [this] { pageLibrary(50); }); pageNext->setWidth(52); pageNext->setPadding(6); pageNext->setMarginRight(0);
        pageNext->setId("library/next_page"); pageNext->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/next_page")); library->addView(pagination);
        body->addView(library);
        root->addView(body);

        auto player = new aurore::Box(aurore::Axis::ROW);
        playerPanel = player;
        player->setHeight(122);
        player->setShrink(0);
        player->setPadding(14);
        player->setMarginTop(14);
        player->setCornerRadius(18);
        player->setBackgroundColor(nvgRGBA(100, 106, 151, 55));
        player->setBorderColor(nvgRGBA(179, 181, 235, 45));
        player->setBorderThickness(1);
        playerCover = cover(player, 80);
        auto metadata = new aurore::Box(aurore::Axis::COLUMN);
        metadata->setWidth(0);
        metadata->setGrow(1);
        metadata->setMarginRight(20);
        trackTitle = label(metadata, aurore::getStr("app/choose_music"), 22, 30);
        trackArtist = label(metadata, aurore::getStr("app/choose_track"), 17, 26);
        trackArtist->setTextColor(muted);
        sourceInfo = label(metadata, "", 12, 16); sourceInfo->setTextColor(muted);
        playerState = label(metadata, aurore::getStr("app/ready"), 13, 22);
        playerState->setTextColor(accent);
        player->addView(metadata);
        auto transport = new aurore::Box(aurore::Axis::COLUMN);
        transport->setWidth(450);
        transport->setShrink(0);
        transport->setMarginRight(20);
        auto controls = new aurore::Box(aurore::Axis::ROW);
        previous = button(controls, "\ue045", [this] { if (current > 0) play(current - 1); });
        pause = button(controls, "\ue037", [this] { togglePause(); });
        pause->setStyle(&aurore::BUTTONSTYLE_PRIMARY);
        next = button(controls, "\ue044", [this] { playNextTrack(); });
        stopButton = button(controls, "\ue047", [this] {
            if (job.valid()) return;
            stop(); refreshPlayer(); playerState->setText(aurore::getStr("app/stopped"));
        });
        lyricsButton = button(controls, "\ue244", [this] { loadLyrics(); });
        for (auto item : {previous, next, stopButton}) { item->setWidth(70); item->setPadding(6); }
        pause->setWidth(110);
        pause->setPadding(6);
        lyricsButton->setWidth(90);
        lyricsButton->setPadding(6);
        for (auto item : {previous, pause, next, stopButton, lyricsButton}) { item->applyXMLAttribute("fontSize", "26"); }
        previous->setId("player/previous"); next->setId("player/next"); pause->setId("player/pause"); stopButton->setId("player/stop"); lyricsButton->setId("player/lyrics");
        previous->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/previous"));
        next->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/next"));
        stopButton->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/stop"));
        lyricsButton->updateActionHint(aurore::BUTTON_A, aurore::getStr("app/lyrics"));
        transport->addView(controls);
        auto timeline = new aurore::Box(aurore::Axis::ROW);
        timeline->setHeight(5);
        timeline->setShrink(0);
        timeline->setMarginTop(10);
        timeline->setBackgroundColor(nvgRGBA(174, 182, 220, 65));
        progress = new aurore::Rectangle(nvgRGB(161, 117, 250));
        progress->setHeight(5);
        progress->setWidthPercentage(0);
        timeline->addView(progress);
        transport->addView(timeline);
        time = label(transport, "0:00", 15, 26);
        time->setTextColor(muted);
        player->addView(transport);
        auto queueSummary = new aurore::Box(aurore::Axis::COLUMN);
        queueSummary->setWidth(140);
        queueSummary->setShrink(0);
        label(queueSummary, aurore::getStr("app/now_playing"), 13, 28)->setTextColor(accent);
        queueInfo = label(queueSummary, aurore::getStr("app/no_track"), 15, 26);
        queueInfo->setTextColor(muted);
        queueSummary->addView(new WaveformView(waveform));
        player->addView(queueSummary);
        root->addView(player);
        auto footer = new aurore::Box(aurore::Axis::ROW);
        footer->setHeight(36);
        footer->setShrink(0);
        footer->setJustifyContent(aurore::JustifyContent::FLEX_END);
        label(footer, aurore::getStr("app/footer"), 16, 36)->setTextColor(muted);
        root->addView(footer);
        applySidebar();
        updateNavigation();
        refreshPlayer();
        return root;
    }
    void onContentAvailable() override {
        registerAction(aurore::getStr("app/back"), aurore::BUTTON_B, [this](aurore::View*) { goBack(); return true; });
        registerAction(aurore::getStr("app/pause"), aurore::BUTTON_X, [this](aurore::View*) { togglePause(); return true; });
        registerAction(aurore::getStr("app/previous"), aurore::BUTTON_LB, [this](aurore::View*) { if (current > 0) play(current - 1); return true; }, true);
        registerAction(aurore::getStr("app/next"), aurore::BUTTON_RB, [this](aurore::View*) { playNextTrack(); return true; }, true);
        registerAction(aurore::getStr("app/refresh"), aurore::BUTTON_Y, [this](aurore::View*) { refreshLibrary(); return true; });
        registerAction(aurore::getStr("app/lyrics"), aurore::BUTTON_RT, [this](aurore::View*) { loadLyrics(); return true; }, true);
        registerAction(aurore::getStr("app/collapse_menu"), aurore::BUTTON_BACK, [this](aurore::View*) { toggleSidebar(); return true; }, true);
        audioReady = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0
            && (Mix_Init(MIX_INIT_MP3) & MIX_INIT_MP3)
            && Mix_OpenAudio(48000, AUDIO_S16SYS, 2, 4096) == 0;
        if (audioReady) {
            int frequency = 0, channels = 0; Uint16 format = 0;
            if (Mix_QuerySpec(&frequency, &format, &channels) && format == AUDIO_S16SYS && channels > 0 && channels <= 8) {
                waveform.channels = channels;
                equalizer.setFormat(frequency, channels);
                equalizer.setGains(preferences.equalizer);
                Mix_SetPostMix(postMix, this);
            } else aurore::Logger::warning("Equalizer and waveform disabled: unsupported mixer output format");
            Mix_HookMusicFinished([] { musicFinished = true; });
        }
        configure();
        applyRemote();
        if (api) loadHome();
    }
    void poll() {
        if (updater.poll()) aurore::Application::notify(aurore::getStr("app/update_notification", updater.available->tag));
        if (logoutRequested) logout();
        if (playbackOptions.sleepElapsed()) stopForSleepTimer();
        if (loginScreen) loginScreen->poll();
        if (loginSavedRequested) {
            loginSavedRequested = false; configure();
            if (api) { aurore::Application::popActivity(); homeLoaded = false; loadHome(); }
            else if (loginScreen) loginScreen->showError(aurore::getStr("app/login_save_error"));
        }
        if (loginRequested && !loginScreen && !settingsScreen && !lyricsScreen && getContentView()->getAlpha() >= 0.999f) openLogin();
        pollCovers();
        const auto currentClock = preferences.showClock ? clockText() : "";
        if (currentClock != lastClock) { lastClock = currentClock; clockLabel->setText(currentClock); }
        if (settingsScreen) settingsScreen->poll();
        if (needsRerender && !settingsScreen && !lyricsScreen && !loginScreen && !job.valid()) {
            needsRerender = false;
            applySidebar(); needsRerender = false;
            if (mode == LibraryMode::Home && homeLoaded) showHome();
            else if (!displayEntries.empty() || api) redrawCollection();
        }
        if (remote.running() && !job.valid()) {
            if (auto command = remote.take()) {
                remoteReceipt = command->receipt;
                remoteReceiptAction = command->action;
                handleRemote(*command);
                if (!job.valid()) completeRemoteReceipt();
            }
        }
        pollLyrics();
        publishRemote();
        if (checkLayout) {
            checkLayout = false;
            aurore::Logger::info("UI layout: player {}x{}, library list {}x{}", playerPanel->getWidth(), playerPanel->getHeight(), scroll->getWidth(), scroll->getHeight());
            for (const auto& row : trackRows) {
                if (mode != LibraryMode::Home && !gridView() && row.second->getWidth() < scroll->getWidth() - 32)
                    aurore::Logger::error("Track row collapsed: width {}", row.second->getWidth());
            }
            for (auto child : playerPanel->getChildren()) {
                if (child->getY() - playerPanel->getY() + child->getHeight() > playerPanel->getHeight() + 1)
                    aurore::Logger::error("Player content exceeds available height");
            }
        }
        if (restoreAlbums && !job.valid()) {
            restoreAlbums = false;
            if (favoritesMode) showFavoritePage(false, favoriteSongs ? 0 : offset);
            else show(cachedAlbums, true, offset);
        }
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try { auto complete = job.get(); complete(); }
            catch (const std::exception& error) {
                status->setText(localizedError(error));
                remoteNotice = localizedError(error); preserveFocus = nullptr;
                status->setTextColor(aurore::Application::getThemeVariant() == aurore::ThemeVariant::DARK ? nvgRGB(255, 165, 155) : nvgRGB(165, 35, 28));
            }
            if (!job.valid()) completeRemoteReceipt();
            updateNavigation();
            refreshPlayer();
        }
        retiredStreams.erase(std::remove_if(retiredStreams.begin(), retiredStreams.end(), [](const auto& old) { return old->finished(); }), retiredStreams.end());
        if (stream && stream->takeCompletionFailure()) status->setText(aurore::getStr("app/playback_cache_error"));
        if (music && !job.valid() && musicFinished.exchange(false)) {
            std::string failure;
            if (stream) {
                try { stream->check(); }
                catch (const std::exception& error) { failure = aurore::getStr("app/playback_error", localizedError(error)); }
            }
            const bool sleep = playbackOptions.sleepAtTrackEnd(current, queue.size());
            const auto following = playbackOptions.following(current, queue.size());
            stop();
            stoppedElapsed = 0;
            if (sleep) playbackOptions.setSleep(SleepMode::Off, 0);
            if (!failure.empty()) {
                streamFailed = true;
                status->setText(failure);
                remoteNotice = failure;
                aurore::Application::notify(failure);
                refreshPlayer();
            } else if (following) play(*following);
            else { refreshPlayer(); playerState->setText(aurore::getStr("app/finished")); }
        }
        pollPause();
        persistListening();
        if (reloadLyrics && !job.valid() && lyricsScreen) { reloadLyrics = false; loadLyrics(); }
        const auto playbackTimeMs = playbackMilliseconds();
        if (lyricsScreen && !queue.empty()) {
            auto cached = coverCache.find("768:" + queue[current].coverArt);
            lyricsScreen->update(queue[current], playbackTimeMs, music != nullptr,
                music && paused, cached == coverCache.end() ? nullptr : &cached->second.bytes);
        }
        const auto elapsed = playbackTimeMs / 1000;
        if (elapsed != lastSecond) {
            lastSecond = elapsed;
            const auto duration = queue.empty() ? 0 : queue[current].duration;
            time->setText(playbackTime(elapsed) + (duration > 0 ? " / " + playbackTime(duration) : ""));
            progress->setWidthPercentage(duration > 0 ? std::min(100.0, 100.0 * elapsed / duration) : 0);
        }
    }
    bool isBusy() const { return job.valid() || lyricsJob.valid() || !coverJobs.empty(); }
#ifdef NAVIDROME_UI_TEST
    size_t cachedCoverCount() const { return coverCache.size(); }
#endif
    void shutdown() {
        remote.stop();
        persistListening(true);
        if (api) api->cancel();
        if (job.valid()) { job.wait(); try { job.get(); } catch (...) {} }
        if (lyricsJob.valid()) { try { lyricsJob.get(); } catch (...) {} }
        waitCoverJobs();
        stop();
        retiredStreams.clear();
        if (audioReady) { Mix_SetPostMix(nullptr, nullptr); Mix_HookMusicFinished(nullptr); }
        Mix_CloseAudio(); Mix_Quit(); SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
};

static void stopAppClock(bool ready) {
#ifdef __SWITCH__
    if (ready) timeExit();
#else
    (void)ready;
#endif
}
static void configureMusicUi() {
    static ui::Prefs look;
    look.theme = "dark"; look.text_size = "normal"; look.density = "comfortable"; look.glow = false;
    ui::use_prefs(look);
    ui::hooks::get().version = [] { return std::string(AppVersion); };
    ui::hooks::get().standalone_screen = [](aurore::View*) { return true; };
}
static void loadMusicUiAssets() {
    applyMusicTheme();
    if (!aurore::Application::loadFontFromFile("music", AURORE_ASSET("inter/NavidromeMusic.ttf"))) throw std::runtime_error("music_font");
    nvgAddFallbackFontId(aurore::Application::getNVGContext(), aurore::Application::getFont("music"), aurore::Application::getFont(aurore::FONT_MATERIAL_ICONS));
    if (!aurore::Application::loadFontFromFile("lyrics-bold", AURORE_ASSET("inter/NavidromeLyrics-Bold.ttf"))) throw std::runtime_error("lyrics_font");
    nvgAddFallbackFontId(aurore::Application::getNVGContext(), aurore::Application::getFont("lyrics-bold"), aurore::Application::getFont(aurore::FONT_REGULAR));
}
#ifndef NAVIDROME_UI_TEST
int main(int argc, char** argv) {
    // Aurore userAppInit/userAppExit own sockets, RomFS, and nxlink stdio.
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return EXIT_FAILURE;
#ifdef __SWITCH__
    const bool timeReady = R_SUCCEEDED(timeInitialize());
#else
    const bool timeReady = false;
#endif
    try { preferences = loadSettings(); }
    catch (const std::exception& error) { aurore::Logger::warning("Unable to load UI settings: {}", error.what()); }
    configureMusicUi();
    if (!aurore::Application::init()) { stopAppClock(timeReady); curl_global_cleanup(); return EXIT_FAILURE; }
    aurore::Application::createWindow("Navidrome NX");
    loadMusicUiAssets();
    aurore::Application::setGlobalQuit(true);
    auto app = new App();
    aurore::Application::pushActivity(app);
    const std::string_view launched = argc > 0 ? argv[0] : "";
    app->checkForUpdates(launched == AppInstallPath || launched == std::string_view(AppInstallPath).substr(5));
    [[maybe_unused]] bool applyUpdate = false;
    while (aurore::Application::mainLoop()) {
        app->poll();
        applyUpdate = app->updateStaged();
    }
#ifdef __SWITCH__
    if (applyUpdate) {
        // The ROM filesystem holds the running NRO open until it is unmounted.
        if (R_SUCCEEDED(romfsExit())) {
            try { replaceFileWithBackup(AppInstallPath, std::string(AppInstallPath) + ".update", true); }
            catch (...) { aurore::Logger::error("Could not replace the NRO with the verified update"); }
        } else {
            aurore::Logger::error("Could not close RomFS to apply the update");
        }
    }
#endif
    curl_global_cleanup();
    stopAppClock(timeReady);
    return EXIT_SUCCESS;
}

#endif
