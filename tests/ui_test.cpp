#define NAVIDROME_UI_TEST
#include "../src/main.cpp"
#include <aurore/test/harness.hpp>
#include <filesystem>
#include <iostream>
#include <regex>
#include <unistd.h>

AURORE_TEST(all_app_screens) {
    const auto work = std::filesystem::path("/tmp/navidrome-aurore-ui-" + std::to_string(getpid()));
    std::filesystem::remove_all(work); std::filesystem::create_directories(work / "sdmc:/switch/navidrome_nx");
    std::filesystem::current_path(work);
    preferences = {}; preferences.background = 4; preferences.showClock = false; preferences.bubbleSpeed = 0;
    configureMusicUi();
    aurore::test::Options options; options.locale = std::getenv("NAVIDROME_UI_LANG") ? std::getenv("NAVIDROME_UI_LANG") : "en-US";
    const auto pictures = std::filesystem::path("/app/build.ui/screenshots") / options.locale;
    std::filesystem::create_directories(pictures);
    aurore::test::Harness h(options); loadMusicUiAssets();
    AURORE_CHECK(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    auto metrics = new aurore::Box(aurore::Axis::COLUMN);
    auto fixedText = new aurore::Label(); fixedText->setDimensions(100, 40); fixedText->setFontSize(20); fixedText->setSingleLine(true); fixedText->setText("A long fixed-size label must stay within its width"); metrics->addView(fixedText);
    auto metricsScreen = new aurore::Activity(metrics); h.push(metricsScreen); h.step(40);
    AURORE_CHECK(fixedText->isTruncated());
    fixedText->setText("Short"); h.step(); AURORE_CHECK(!fixedText->isTruncated());
    auto app = new App(); h.push(app);
    auto pump = [&](int count = 8) { for (int i = 0; i < count; ++i) { h.step(); app->poll(); std::this_thread::sleep_for(std::chrono::milliseconds(2)); } };
    auto wait = [&](std::function<bool()> ready) { for (int i = 0; i < 1000; ++i) { pump(1); if (ready()) { pump(); return true; } } return false; };
    auto image = [&](const char* name) { AURORE_CHECK(h.screenshot().savePng((pictures / (std::string(name) + ".png")).string())); };
    auto tap = [&](const std::string& id) { auto view = h.find(id); AURORE_CHECK(view); if (view) { aurore::Application::giveFocus(view); pump(4); AURORE_CHECK(h.tapView(view)); pump(); } };
    auto idle = [&] { return wait([&] { return !app->isBusy(); }); };
    auto hasItem = [&](const std::string& id) { return wait([&] { return h.find("library/item/" + id) != nullptr && !app->isBusy(); }); };
    auto setting = [&](const char* key) {
        auto label = h.findText(aurore::getStr(key)); AURORE_CHECK(label);
        if (label) { auto button = label->getParent()->getChildren().back(); aurore::Application::giveFocus(button); pump(5); AURORE_CHECK(h.tapView(button)); pump(); }
    };

    AURORE_CHECK(wait([&] { return dynamic_cast<LoginScreen*>(h.top()) != nullptr; }));
    AURORE_CHECK(static_cast<MusicButton*>(h.find("login/save"))->getState() == aurore::ButtonState::DISABLED);
    pump(40); image("login");
    const char* fields[] = {std::getenv("NAVIDROME_UI_SERVER"), "test-user", "test-secret"};
    for (int i = 0; i < 3; ++i) { h.setKeyboardAnswer(fields[i]); tap("login/field/" + std::to_string(i)); }
    image("login-filled"); tap("login/test");
    AURORE_CHECK(wait([&] { auto save = dynamic_cast<MusicButton*>(h.find("login/save")); return save && save->getState() == aurore::ButtonState::ENABLED; }));
    if (static_cast<MusicButton*>(h.find("login/save"))->getState() != aurore::ButtonState::ENABLED) { image("login-failed"); return; }
    tap("login/save"); AURORE_CHECK(wait([&] { return h.top() == app && !app->isBusy(); }));
    AURORE_CHECK(h.hasText(aurore::getStr("app/most_played"))); image("home");

    for (const auto& section : {std::string("artists"), std::string("albums"), std::string("songs"), std::string("playlists"), std::string("nav_favorite_songs")}) {
        tap("app/" + section); AURORE_CHECK(idle());
        image(("library-" + section).c_str());
        for (int i = 0; i < 3; ++i) { tap("library/view"); AURORE_CHECK(idle()); image((section + "-view-" + std::to_string(i)).c_str()); }
    }
    tap("app/albums"); AURORE_CHECK(hasItem("album-0"));
    tap("library/next_page"); AURORE_CHECK(hasItem("album-50"));
    tap("library/previous_page"); AURORE_CHECK(hasItem("album-0"));
    tap("app/artists"); AURORE_CHECK(hasItem("artist-0"));
    h.setKeyboardAnswer("Artist 1"); tap("library/search"); AURORE_CHECK(hasItem("artist-1")); AURORE_CHECK(!h.find("library/item/artist-0"));
    tap("library/clear_search"); AURORE_CHECK(hasItem("artist-0"));
    tap("library/order"); AURORE_CHECK(idle()); AURORE_CHECK(aurore::Application::getCurrentFocus() == h.find("library/order"));
    tap("library/item/artist-0"); AURORE_CHECK(hasItem("album-0")); image("artist-albums");
    tap("library/item/album-0"); AURORE_CHECK(hasItem("song-0")); image("album-tracks");
    tap("library/item/song-0"); AURORE_CHECK(idle());
    AURORE_CHECK(Mix_PlayingMusic());
    tap("player/pause"); AURORE_CHECK(wait([] { return Mix_PausedMusic(); }));
    tap("player/lyrics"); AURORE_CHECK(wait([&] { return dynamic_cast<LyricsScreen*>(h.top()) != nullptr && !app->isBusy(); }));
    pump(30); image("lyrics");
    auto pane = dynamic_cast<LyricsPane*>(h.find("lyrics/pane")); AURORE_CHECK(pane && !pane->manual);
    if (pane) {
        const auto selected = pane->selected;
        h.swipe(pane->getX()+80, pane->getY()+120, pane->getX()+80, pane->getY()+30, 300); pump();
        AURORE_CHECK(!pane->manual && pane->selected == selected);
        tap("lyrics/manual"); AURORE_CHECK(pane->manual);
        h.swipe(pane->getX()+80, pane->getY()+220, pane->getX()+80, pane->getY()+80, 300); pump();
        AURORE_CHECK(pane->selected > selected);
        const auto swiped = pane->selected; h.tap(aurore::BUTTON_DOWN); pump(); AURORE_CHECK(pane->selected > swiped);
        h.tap(aurore::BUTTON_B); pump(); AURORE_CHECK(!pane->manual && pane->follow);
    }
    h.tap(aurore::BUTTON_B); pump(30); AURORE_CHECK(h.top() == app);
    auto press = [&](const char* id) {
        auto view = h.find(id);
        if (!view) return false;
        const auto action = view->getAction(aurore::BUTTON_A);
        return action != view->getActions().end() && (*action)->isAvailable() &&
            (*action)->getActionListener()(view);
    };
    AURORE_CHECK(press("library/item/song-1"));
    const auto playingState = aurore::getStr("app/playing") + " · " + aurore::getStr("app/playback_mp3", StreamBitRate);
    const auto pausedState = aurore::getStr("app/paused") + " · " + aurore::getStr("app/playback_mp3", StreamBitRate);
    const auto playbackFailure = aurore::getStr("app/playback_error", aurore::getStr("app/error/network", curl_easy_strerror(CURLE_PARTIAL_FILE)));
    AURORE_CHECK(wait([&] { return h.hasText(playingState); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(850));
    const auto pauseStart = std::chrono::steady_clock::now();
    AURORE_CHECK(press("player/pause"));
    AURORE_CHECK(std::chrono::steady_clock::now() - pauseStart < std::chrono::milliseconds(750));
    AURORE_CHECK(h.hasText(pausedState));
    AURORE_CHECK(press("player/pause"));
    auto endStall = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>(curl_easy_init(), curl_easy_cleanup);
    const auto endStallUrl = std::string(fields[0]) + "/end-stalled-stream";
    curl_easy_setopt(endStall.get(), CURLOPT_URL, endStallUrl.c_str());
    curl_easy_setopt(endStall.get(), CURLOPT_TIMEOUT_MS, 1000L);
    AURORE_CHECK(curl_easy_perform(endStall.get()) == CURLE_OK);
    AURORE_CHECK(wait([&] { return h.hasText(playbackFailure); }));
    AURORE_CHECK(press("player/pause"));
    AURORE_CHECK(wait([&] { return h.hasText(playingState); }));
    tap("player/stop");
    AURORE_CHECK(!Mix_PlayingMusic());
    AURORE_CHECK(press("player/pause"));
    AURORE_CHECK(idle() && Mix_PlayingMusic());
    tap("player/stop");
    preferences.cacheSongs = true;
    AURORE_CHECK(press("library/item/song-3"));
    AURORE_CHECK(idle() && !Mix_PlayingMusic());
    AURORE_CHECK(SongCache().downloads().empty());
    AURORE_CHECK(press("player/pause"));
    AURORE_CHECK(idle() && Mix_PlayingMusic());
    AURORE_CHECK(wait([] { return !SongCache().downloads().empty(); }));
    tap("player/stop");
    preferences.cacheSongs = false;
    for (const auto& item : SongCache().downloads()) SongCache().eraseDownload(item.filename);
    tap("app/playlists"); AURORE_CHECK(hasItem("playlist-0")); tap("library/item/playlist-0"); AURORE_CHECK(hasItem("song-0")); image("playlist-tracks");
    tap("library/view"); // List to Grid.
    auto showPlaylistCover = [&](int index) {
        auto card = dynamic_cast<aurore::Box*>(h.find("library/item/song-" + std::to_string(index)));
        auto cover = card ? dynamic_cast<aurore::Image*>(card->getChildren().front()) : nullptr;
        AURORE_CHECK(cover);
        if (!cover) return;
        auto parent = card->getParent();
        while (parent && !dynamic_cast<aurore::ScrollingFrame*>(parent)) parent = parent->getParent();
        auto scroll = dynamic_cast<aurore::ScrollingFrame*>(parent);
        AURORE_CHECK(scroll);
        if (!scroll) return;
        scroll->setContentOffsetY(scroll->getContentOffsetY() + card->getY() - scroll->getY(), false);
        AURORE_CHECK(wait([&] { return cover->getTexture() != 0; }));
        AURORE_CHECK(app->cachedCoverCount() <= 64);
    };
    for (int i = 0; i < 72; ++i) showPlaylistCover(i);
    AURORE_CHECK(app->cachedCoverCount() == 64);
    for (int i = 0; i < 3; ++i) tap("library/view"); // Rebuild the grid and discard its textures.
    showPlaylistCover(70);
    showPlaylistCover(0);
    tap("library/view"); image("playlist-tracks-coverflow");
    auto flow = h.find("library/coverflow"); AURORE_CHECK(flow);
    if (flow) {
        aurore::Application::giveFocus(flow); h.tap(aurore::BUTTON_RIGHT); pump();
        auto caption = static_cast<aurore::Label*>(h.find("coverflow/title")); AURORE_CHECK(caption->getFullText() == "Track 01");
        h.swipe(flow->getX()+500, flow->getY()+70, flow->getX()+330, flow->getY()+70, 350); pump();
        AURORE_CHECK(caption->getFullText() != "Track 01");
    }
    AURORE_CHECK(h.find("app/home")->getCornerRadius() == 8);
    tap("sidebar/collapse"); AURORE_CHECK(preferences.sidebarCollapsed);
    AURORE_CHECK(h.find("app/home")->getCornerRadius() == 8);
    tap("sidebar/collapse"); AURORE_CHECK(!preferences.sidebarCollapsed);
    AURORE_CHECK(h.find("app/home")->getCornerRadius() == 8);

    tap("app/settings"); AURORE_CHECK(dynamic_cast<SettingsScreen*>(h.top())); image("settings-appearance");
    setting("app/background"); AURORE_CHECK(preferences.background == 5); image("settings-rainbow");
    setting("app/background"); AURORE_CHECK(preferences.background == 6); image("settings-warp");
    setting("app/background"); AURORE_CHECK(preferences.background == 0); image("settings-bubbles");
    setting("app/background_style"); AURORE_CHECK(preferences.backgroundStyle == 1); image("settings-xmb");
    h.tap(aurore::BUTTON_RB); pump(); AURORE_CHECK(h.hasText(aurore::getStr("app/visualizer"))); image("settings-layout");
    setting("app/visualizer"); AURORE_CHECK(preferences.visualizer == 1);
    setting("app/visualizer"); AURORE_CHECK(preferences.visualizer == 2);
    h.tap(aurore::BUTTON_RB); pump(); image("settings-remote");
    setting("app/web_remote"); pump(25); AURORE_CHECK(preferences.remoteEnabled); image("settings-remote-paired");
    const auto remoteAddress = dynamic_cast<aurore::Label*>(h.find("settings/remote-address"));
    AURORE_CHECK(remoteAddress);
    const auto pairing = remoteAddress ? remoteAddress->getFullText() : "";
    h.tap(aurore::BUTTON_RB); pump(); AURORE_CHECK(h.hasText("test-user"));
    AURORE_CHECK(h.hasText(aurore::getStr("app/update_check"))); image("settings-account");
    h.tap(aurore::BUTTON_RB); pump(); AURORE_CHECK(h.find("settings/tab/4") == aurore::Application::getCurrentFocus());
    AURORE_CHECK(h.hasText(aurore::getStr("app/equalizer"))); image("settings-audio");
    setting("app/eq_bass"); AURORE_CHECK(loadSettings().equalizer[0] == 1);
    setting("app/eq_treble"); AURORE_CHECK(loadSettings().equalizer[2] == 1);
    tap("settings/eq_reset"); AURORE_CHECK(loadSettings().equalizer == EqualizerGains{});
    auto config = loadLoginConfig();
    Api cacheAccount(config.get());
    SongCache downloads;
    for (const char* title : {"Download One", "Download Two", "Download Three"}) {
        Entry entry; entry.id = title; entry.title = title;
        downloads.save(cacheAccount, entry.id, {'m', 'p', '3'});
        downloads.describe(cacheAccount, entry);
    }
    h.tap(aurore::BUTTON_RB); pump(); image("settings-downloads");
    const auto stored = downloads.downloads();
    AURORE_CHECK(stored.size() == 3);
    if (stored.size() == 3) {
        tap("download/" + stored[0].filename);
        tap("download/" + stored[1].filename);
        tap("settings/delete-downloads");
        pump(40); // Let the dialog finish opening before sending confirmation input.
        auto confirm = h.findText(aurore::getStr("app/download_confirm_action"));
        AURORE_CHECK(confirm);
        if (confirm) {
            aurore::Application::giveFocus(confirm->getParent());
            AURORE_CHECK(h.tapView(confirm->getParent())); pump(40);
        }
        AURORE_CHECK(downloads.downloads().size() == 1);
        AURORE_CHECK(downloads.load(cacheAccount, stored[2].title).size() == 3);
    }
    h.tap(aurore::BUTTON_RB); pump(); AURORE_CHECK(h.find("settings/tab/0") == aurore::Application::getCurrentFocus());
    tap("settings/back"); pump(30); AURORE_CHECK(h.top() == app);
    AURORE_CHECK(loadSettings().visualizer == 2);
    image("final-player");

    std::smatch remoteUrl, pairingCode;
    const bool paired = std::regex_search(pairing, remoteUrl, std::regex(R"(http://127\.0\.0\.1:[0-9]+)")) &&
        std::regex_search(pairing, pairingCode, std::regex(R"(\b[0-9]{6}\b)"));
    AURORE_CHECK(paired);
    if (paired) {
        std::string token;
        auto request = [&](const std::string& path, const char* payload = nullptr) {
            std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
            const auto url = remoteUrl.str() + path;
            const auto auth = "Authorization: Bearer " + token;
            auto list = token.empty() ? nullptr : curl_slist_append(nullptr, auth.c_str());
            if (payload) list = curl_slist_append(list, "Content-Type: application/json");
            std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(list, curl_slist_free_all);
            curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
            curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 1000L);
            if (payload) curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, payload);
            std::string body;
            curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body);
            curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* context) {
                static_cast<std::string*>(context)->append(data, size * count);
                return size * count;
            });
            AURORE_CHECK(curl_easy_perform(curl.get()) == CURLE_OK);
            return jsonOwner(json_loadb(body.data(), body.size(), 0, nullptr));
        };
        const auto credentials = jsonOwner(json_pack("{s:s}", "code", pairingCode.str().c_str()));
        std::unique_ptr<char, decltype(&std::free)> payload(json_dumps(credentials.get(), JSON_COMPACT), std::free);
        const auto pairingResponse = request("/api/pair", payload.get());
        const auto issued = json_string_value(json_object_get(pairingResponse.get(), "token"));
        AURORE_CHECK(issued && std::string_view(issued).size() == 32);
        if (!issued) { app->shutdown(); return; }
        token = issued;
        auto send = [&](const char* payload) {
            const auto result = request("/api/command", payload);
            AURORE_CHECK(json_is_true(json_object_get(result.get(), "accepted")));
        };
        auto complete = [&](const char* receipt, std::string_view expected = "") {
            AURORE_CHECK(wait([&] {
                const auto state = request("/api/state");
                const auto value = json_string_value(json_object_get(json_object_get(state.get(), "receipts"), receipt));
                return value && expected == value;
            }));
        };
        auto queueCommand = [&](const char* action, json_int_t revision, const char* receipt, const char* name = nullptr) {
            const auto body = jsonOwner(json_pack("{s:s,s:I,s:s}", "action", action, "revision", revision, "receipt", receipt));
            if (name) json_object_set_new(body.get(), "name", json_string(name));
            std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(body.get(), JSON_COMPACT), std::free);
            send(encoded.get());
        };
        auto trackId = [](json_t* tracks, size_t index) -> std::string_view {
            const auto id = json_string_value(json_object_get(json_array_get(tracks, index), "id"));
            return id ? id : "";
        };
        auto trackPlaying = [&](bool expected) {
            const auto state = request("/api/state");
            const auto track = json_object_get(state.get(), "current");
            const char* id = json_string_value(json_object_get(track, "id"));
            const auto playing = json_object_get(state.get(), "playing");
            return id && std::string(id) == "song-11" && json_is_boolean(playing) &&
                bool(json_is_true(playing)) == expected;
        };
        send(R"({"action":"search","query":"Track 11"})");
        AURORE_CHECK(wait([&] {
            const auto state = request("/api/state");
            const auto songs = json_object_get(state.get(), "songs");
            const char* id = json_string_value(json_object_get(json_array_get(songs, 0), "id"));
            return json_array_size(songs) == 1 && id && std::string(id) == "song-11";
        }));
        send(R"({"action":"play","id":"song-11"})");
        AURORE_CHECK(wait([&] { return trackPlaying(true); }));
        send(R"({"action":"stop"})");
        AURORE_CHECK(wait([&] { return trackPlaying(false); }));
        send(R"({"action":"toggle"})");
        AURORE_CHECK(wait([&] { return trackPlaying(true); }));
        AURORE_CHECK(wait([&] { return trackPlaying(false); })); // A one-song queue ends naturally.
        send(R"({"action":"toggle"})");
        AURORE_CHECK(wait([&] { return trackPlaying(true); }));

        send(R"({"action":"favorites"})");
        std::string favoritesPath;
        AURORE_CHECK(wait([&] {
            const auto state = request("/api/state");
            const auto favorites = json_object_get(state.get(), "favorites");
            const auto path = json_string_value(json_object_get(favorites, "path"));
            if (!path) return false;
            favoritesPath = path;
            const auto songs = json_object_get(state.get(), "songs");
            const auto id = json_string_value(json_object_get(json_array_get(songs, 0), "id"));
            return json_integer_value(json_object_get(favorites, "pages")) == 2
                && json_array_size(songs) == 1 && id && std::string_view(id) == "song-11";
        }));
        if (!favoritesPath.empty()) {
            for (size_t page = 0; page < 2; ++page) {
                const auto songs = request(favoritesPath + std::to_string(page));
                const size_t count = page == 0 ? 50 : 22;
                AURORE_CHECK(json_array_size(songs.get()) == count);
                for (size_t i = 0; i < count; ++i) {
                    const auto id = json_string_value(json_object_get(json_array_get(songs.get(), i), "id"));
                    AURORE_CHECK(id && id == "song-" + std::to_string(page * 50 + i));
                }
            }
            const auto pastEnd = request(favoritesPath + "2");
            AURORE_CHECK(json_is_true(json_object_get(pastEnd.get(), "error")));
            send(R"({"action":"play_favorite","id":"song-71"})");
            AURORE_CHECK(wait([&] {
                const auto state = request("/api/state");
                const auto id = json_string_value(json_object_get(json_object_get(state.get(), "current"), "id"));
                return id && std::string(id) == "song-71" && json_is_true(json_object_get(state.get(), "playing"));
            }));
        }

        auto firstResult = [&](const char* list, const char* expected, bool canGoBack) {
            const auto state = request("/api/state");
            const auto id = json_string_value(json_object_get(json_array_get(json_object_get(state.get(), list), 0), "id"));
            return id && std::string_view(id) == expected && json_is_true(json_object_get(state.get(), "canBrowseBack")) == canGoBack;
        };
        send(R"({"action":"search","type":"album","query":"Album 00"})");
        AURORE_CHECK(wait([&] { return firstResult("collections", "album-0", false); }));
        send(R"({"action":"open","id":"album-0"})");
        AURORE_CHECK(wait([&] { return firstResult("songs", "song-0", true); }));
        send(R"({"action":"browse_back"})");
        AURORE_CHECK(wait([&] { return firstResult("collections", "album-0", false); }));

        send(R"({"action":"search","type":"artist","query":"Artist 0"})");
        AURORE_CHECK(wait([&] { return firstResult("collections", "artist-0", false); }));
        send(R"({"action":"open","id":"artist-0"})");
        AURORE_CHECK(wait([&] { return firstResult("collections", "album-0", true); }));
        send(R"({"action":"open","id":"album-0"})");
        AURORE_CHECK(wait([&] { return firstResult("songs", "song-0", true); }));
        send(R"({"action":"play","id":"song-0"})");
        AURORE_CHECK(wait([&] {
            const auto state = request("/api/state");
            const auto id = json_string_value(json_object_get(json_object_get(state.get(), "current"), "id"));
            return id && std::string_view(id) == "song-0" && json_is_true(json_object_get(state.get(), "playing"));
        }));

        auto checkLyrics = [&](bool synced, size_t count, const char* firstLine) {
            std::string lyricsPath;
            AURORE_CHECK(wait([&] {
                const auto state = request("/api/state");
                const auto lyrics = json_object_get(state.get(), "lyrics");
                const auto path = json_string_value(json_object_get(lyrics, "path"));
                const auto line = json_integer_value(json_object_get(lyrics, "activeLine"));
                if (!path || (synced ? line < 1 : line != -1)) return false;
                lyricsPath = path;
                return true;
            }));
            if (lyricsPath.empty()) return;
            const auto lines = request(lyricsPath);
            AURORE_CHECK(json_array_size(lines.get()) == count);
            const auto first = json_string_value(json_array_get(lines.get(), 0));
            AURORE_CHECK(first && std::string_view(first) == firstLine);
        };
        send(R"({"action":"lyrics","id":"song-0"})");
        checkLyrics(true, 24, "Lyrics line 1");

        send(R"({"action":"play","id":"song-2"})");
        AURORE_CHECK(wait([&] {
            const auto state = request("/api/state");
            const auto id = json_string_value(json_object_get(json_object_get(state.get(), "current"), "id"));
            return id && std::string_view(id) == "song-2" && !json_object_get(state.get(), "lyrics");
        }));
        send(R"({"action":"lyrics","id":"song-2"})");
        checkLyrics(false, 2, "Plain line one");

        send(R"({"action":"search","type":"all","query":"","receipt":"grouped-search"})");
        send(R"({"action":"library","kind":"playlist","receipt":"playlist-library"})");
        complete("playlist-library");
        const auto searchResult = request("/api/result/grouped-search");
        const auto searchSongs = json_object_get(searchResult.get(), "songs");
        const auto searchCollections = json_object_get(searchResult.get(), "collections");
        AURORE_CHECK(json_array_size(searchSongs) == 12);
        AURORE_CHECK(json_array_size(searchCollections) == 53);
        AURORE_CHECK(trackId(searchCollections, 0) == "artist-0");
        AURORE_CHECK(trackId(searchCollections, 3) == "album-0");
        const auto library = request("/api/result/playlist-library");
        AURORE_CHECK(trackId(json_object_get(library.get(), "collections"), 0) == "playlist-0");

        auto queueEdit = [&](const char* action, json_int_t revision, int position) {
            const auto body = jsonOwner(json_pack("{s:s,s:I,s:i}", "action", action, "revision", revision, "position", position));
            std::unique_ptr<char, decltype(&std::free)> encoded(json_dumps(body.get(), JSON_COMPACT), std::free);
            send(encoded.get());
        };
        auto queueState = [&](int count, int position, const char* currentId, json_int_t after = 0, bool playing = true) {
            Json snapshot = jsonOwner(nullptr);
            AURORE_CHECK(wait([&] {
                const auto state = request("/api/state");
                const auto id = json_string_value(json_object_get(json_object_get(state.get(), "current"), "id"));
                const auto queue = json_object_get(state.get(), "queue");
                if (!id || std::string_view(id) != currentId || json_is_true(json_object_get(state.get(), "playing")) != playing
                    || json_integer_value(json_object_get(queue, "count")) != count
                    || json_integer_value(json_object_get(queue, "position")) != position
                    || json_integer_value(json_object_get(queue, "revision")) <= after) return false;
                snapshot = jsonOwner(json_incref(queue));
                return true;
            }));
            return snapshot;
        };
        const auto queueRevision = [](const Json& queue) { return json_integer_value(json_object_get(queue.get(), "revision")); };
        const auto initial = queueState(6, 2, "song-2");
        if (initial) {
            queueEdit("queue_down", queueRevision(initial), 1);
            const auto moved = queueState(6, 1, "song-2", queueRevision(initial));
            if (moved) {
                queueEdit("queue_remove", queueRevision(initial), 0);
                AURORE_CHECK(wait([&] {
                    const auto state = request("/api/state");
                    const auto notice = json_string_value(json_object_get(state.get(), "notice"));
                    return notice && std::string_view(notice) == aurore::getStr("app/remote_queue_changed");
                }));
                queueEdit("queue_remove", queueRevision(moved), 0);
                const auto removed = queueState(5, 0, "song-2", queueRevision(moved));
                send(R"({"action":"enqueue","id":"song-0"})");
                const auto added = queueState(6, 0, "song-2", queueRevision(removed));
                if (added) {
                    const auto path = json_string_value(json_object_get(added.get(), "path"));
                    const auto tracks = request(path ? path : "");
                    const auto last = json_string_value(json_object_get(json_array_get(tracks.get(), 5), "id"));
                    AURORE_CHECK(last && std::string_view(last) == "song-0");
                    queueEdit("queue_play", queueRevision(added), 5);
                    queueState(6, 5, "song-0", queueRevision(removed));
                }
            }
        }
        auto tracksForQueue = [&](const Json& queue) {
            const auto path = json_string_value(json_object_get(queue.get(), "path"));
            return path ? request(path) : jsonOwner(nullptr);
        };
        send(R"({"action":"play_next","id":"song-3","receipt":"insert-next"})");
        complete("insert-next");
        auto next = queueState(7, 5, "song-0");
        if (next) {
            auto tracks = tracksForQueue(next);
            AURORE_CHECK(trackId(tracks.get(), 6) == "song-3");
            AURORE_CHECK(json_is_true(json_object_get(next.get(), "manual")));
            AURORE_CHECK(json_is_true(json_object_get(next.get(), "undo")));

            send(R"({"action":"play_now","id":"song-4","receipt":"single-track-now"})");
            complete("single-track-now");
            auto selected = queueState(8, 6, "song-4", queueRevision(next));
            if (selected) {
                tracks = tracksForQueue(selected);
                AURORE_CHECK(trackId(tracks.get(), 7) == "song-3");

                send(R"({"action":"collection","kind":"playlist","mode":"append","id":"playlist-0","receipt":"append-playlist"})");
                complete("append-playlist");
                auto appended = queueState(80, 6, "song-4", queueRevision(selected));
                if (appended) {
                    tracks = tracksForQueue(appended);
                    AURORE_CHECK(trackId(tracks.get(), 8) == "song-0");
                    AURORE_CHECK(trackId(tracks.get(), 79) == "song-71");

                    queueCommand("queue_clear", queueRevision(selected), "stale-clear");
                    complete("stale-clear", aurore::getStr("app/remote_queue_changed"));
                    queueCommand("queue_clear", queueRevision(appended), "clear-upcoming");
                    complete("clear-upcoming");
                    auto cleared = queueState(7, 6, "song-4", queueRevision(appended));
                    if (cleared) {
                        queueCommand("queue_undo", queueRevision(cleared), "undo-clear");
                        complete("undo-clear");
                        auto restored = queueState(80, 6, "song-4", queueRevision(cleared));
                        if (restored) {
                            queueCommand("queue_save", queueRevision(restored), "save-queue", "Late & Live");
                            complete("save-queue");
                            send(R"({"action":"open","kind":"playlist","id":"saved-playlist-0","receipt":"view-saved"})");
                            complete("view-saved");
                            const auto saved = request("/api/result/view-saved");
                            const auto title = json_string_value(json_object_get(json_object_get(saved.get(), "detail"), "title"));
                            AURORE_CHECK(title && std::string_view(title) == "Late & Live");
                            const auto savedTracks = json_object_get(saved.get(), "songs");
                            AURORE_CHECK(json_array_size(savedTracks) == 80);
                            AURORE_CHECK(trackId(savedTracks, 7) == "song-3");
                            AURORE_CHECK(trackId(savedTracks, 79) == "song-71");
                        }
                    }
                }
            }
        }
        send(R"({"action":"stop","receipt":"before-session-options"})");
        complete("before-session-options");
        tap("app/playlists");
        AURORE_CHECK(hasItem("saved-playlist-0"));
        const auto beforeBatch = request("/api/state");
        const auto queueBeforeBatch = json_object_get(beforeBatch.get(), "queue");
        const auto beforeCount = json_integer_value(json_object_get(queueBeforeBatch, "count"));
        const auto beforePosition = json_integer_value(json_object_get(queueBeforeBatch, "position"));
        const auto playingId = json_string_value(json_object_get(json_object_get(beforeBatch.get(), "current"), "id"));
        AURORE_CHECK(playingId != nullptr);

        send(R"({"action":"enqueue_batch","mode":"next","ids":["song-71","song-70"],"receipt":"batch-next"})");
        complete("batch-next");
        const auto inserted = playingId ? queueState(beforeCount + 2, beforePosition, playingId, 0, false) : jsonOwner(nullptr);
        if (inserted) {
            auto tracks = tracksForQueue(inserted);
            AURORE_CHECK(trackId(tracks.get(), beforePosition + 1) == "song-71");
            AURORE_CHECK(trackId(tracks.get(), beforePosition + 2) == "song-70");
            queueCommand("shuffle_upcoming", queueRevision(inserted), "shuffle-tail");
            complete("shuffle-tail");
            const auto shuffled = queueState(beforeCount + 2, beforePosition, playingId, queueRevision(inserted), false);
            if (shuffled) {
                const auto updated = tracksForQueue(shuffled);
                auto upcoming = [&](const Json& list) {
                    std::multiset<std::string> ids;
                    for (size_t i = beforePosition + 1; i < json_array_size(list.get()); ++i) ids.emplace(trackId(list.get(), i));
                    return ids;
                };
                AURORE_CHECK(upcoming(tracks) == upcoming(updated));
            }
        }
        send(R"({"action":"repeat","mode":"one","receipt":"repeat-one"})");
        complete("repeat-one");
        send(R"({"action":"sleep_timer","mode":"minutes","minutes":15,"receipt":"sleep-fifteen"})");
        complete("sleep-fifteen");
        send(R"({"action":"volume","percent":37,"receipt":"volume-level"})");
        complete("volume-level");
        send(R"({"action":"mute","muted":true,"receipt":"mute-output"})");
        complete("mute-output");
        const auto optionsState = request("/api/state");
        const auto repeated = json_string_value(json_object_get(optionsState.get(), "repeat"));
        AURORE_CHECK(repeated && std::string_view(repeated) == "one");
        AURORE_CHECK(json_integer_value(json_object_get(json_object_get(optionsState.get(), "sleep"), "remaining")) > 0);
        AURORE_CHECK(json_integer_value(json_object_get(optionsState.get(), "volume")) == 37);
        AURORE_CHECK(json_is_true(json_object_get(optionsState.get(), "muted")));
        send(R"({"action":"mute","muted":false,"receipt":"unmute-output"})");
        complete("unmute-output");

        send(R"({"action":"playlist_reorder","id":"partial","position":1,"destination":0,"sourceId":"song-1","targetId":"song-0","receipt":"partial-reorder"})");
        complete("partial-reorder", aurore::getStr("app/remote_playlist_changed"));
        send(R"({"action":"playlist_append","id":"saved-playlist-0","ids":["song-12","song-13"],"receipt":"playlist-add-selected"})");
        complete("playlist-add-selected");
        send(R"({"action":"playlist_rename","id":"saved-playlist-0","name":"Evening set & extras","receipt":"playlist-rename"})");
        complete("playlist-rename");
        send(R"({"action":"playlist_reorder","id":"saved-playlist-0","position":81,"destination":80,"sourceId":"song-13","targetId":"song-12","receipt":"playlist-swap"})");
        complete("playlist-swap");
        send(R"({"action":"open","kind":"playlist","id":"saved-playlist-0","receipt":"check-edited-playlist"})");
        complete("check-edited-playlist");
        const auto edited = request("/api/result/check-edited-playlist");
        const auto editedName = json_string_value(json_object_get(json_object_get(edited.get(), "detail"), "title"));
        AURORE_CHECK(editedName && std::string_view(editedName) == "Evening set & extras");
        const auto editedTracks = json_object_get(edited.get(), "songs");
        AURORE_CHECK(json_array_size(editedTracks) == 82);
        AURORE_CHECK(trackId(editedTracks, 80) == "song-13");
        AURORE_CHECK(trackId(editedTracks, 81) == "song-12");

        const auto beforeRadio = request("/api/state");
        const auto radio = jsonOwner(json_pack("{s:s,s:s,s:I,s:s}", "action", "song_radio", "id", "song-0",
            "revision", json_integer_value(json_object_get(json_object_get(beforeRadio.get(), "queue"), "revision")),
            "receipt", "start-radio"));
        const std::unique_ptr<char, decltype(&std::free)> radioBody(json_dumps(radio.get(), JSON_COMPACT), std::free);
        send(radioBody.get());
        complete("start-radio");
        const auto radioQueue = queueState(3, 0, "song-0");
        if (radioQueue) {
            const auto tracks = tracksForQueue(radioQueue);
            AURORE_CHECK(trackId(tracks.get(), 1) == "song-3" && trackId(tracks.get(), 2) == "song-6");
        }

        send(R"({"action":"guest_enable","receipt":"guest-activate"})");
        complete("guest-activate");
        const auto invite = request("/api/guest");
        const auto guestUrl = json_string_value(json_object_get(invite.get(), "url"));
        std::smatch guestCode;
        const auto guestLink = std::string(guestUrl ? guestUrl : "");
        const bool invited = std::regex_search(guestLink, guestCode, std::regex(R"(#guest=([0-9a-f]{32})$)"));
        AURORE_CHECK(invited);
        if (invited) {
            const auto owner = token;
            token = guestCode[1];
            const auto denied = request("/api/command", R"({"action":"stop"})");
            AURORE_CHECK(json_is_true(json_object_get(denied.get(), "error")));
            send(R"({"action":"enqueue","id":"song-11","receipt":"guest-add"})");
            complete("guest-add");
            const auto withGuest = queueState(4, 0, "song-0");
            if (withGuest) {
                const auto tracks = tracksForQueue(withGuest);
                AURORE_CHECK(trackId(tracks.get(), 3) == "song-11");
            }
            token = owner;
            send(R"({"action":"guest_disable","receipt":"guest-close"})");
            complete("guest-close");
            token = guestCode[1];
            const auto revoked = request("/api/state");
            AURORE_CHECK(json_is_true(json_object_get(revoked.get(), "error")));
            token = owner;
        }
    }
    app->shutdown();
}
int main(int argc, char** argv) { return aurore::test::runTests(argc, argv); }
