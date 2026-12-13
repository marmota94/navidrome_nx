#include "listening_session.hpp"
#include "playback_options.hpp"
#include <cassert>
#include <iostream>

int main() {
    const auto config = [](const char* server, const char* user) {
        return jsonOwner(json_pack("{s:s,s:s,s:s}", "server", server, "username", user, "password", "test"));
    };
    const auto local = config("http://127.0.0.1:4533", "listener");
    const auto secondUser = config("http://127.0.0.1:4533", "other");
    const auto secondServer = config("http://127.0.0.1:4534", "listener");
    Api account(local.get()), other(secondUser.get()), remote(secondServer.get());
    auto temporary = (std::filesystem::temp_directory_path() / "navidrome-listening-XXXXXX").string();
    assert(mkdtemp(&temporary[0]));
    const auto path = ListeningSessionStore::path(account, temporary);
    assert(path != ListeningSessionStore::path(other, temporary));
    assert(path != ListeningSessionStore::path(remote, temporary));
    assert(!ListeningSessionStore::load(path));

    Entry first{}, next{};
    first.id = "first"; first.title = "Pista ñ"; first.artist = "Artist";
    first.coverArt = "cover"; first.duration = 200; first.suffix = "flac";
    first.albumId = "album"; first.artistId = "artist"; first.starred = true;
    first.channelCount = 2; first.bitDepth = 24; first.bitRate = 1400; first.samplingRate = 48000;
    next.id = "next"; next.title = "Next song"; next.queuedManually = true;
    ListeningSessionStore::save(path, {{next, first, next}, 1, 31675});
    const auto loaded = ListeningSessionStore::load(path);
    assert(loaded && loaded->position == 1 && loaded->elapsedMs == 31675 && loaded->tracks.size() == 3);
    assert(loaded->tracks[1].title == first.title && loaded->tracks[1].coverArt == first.coverArt);
    assert(loaded->tracks[1].albumId == first.albumId && loaded->tracks[1].artistId == first.artistId);
    assert(loaded->tracks[1].starred && loaded->tracks[2].queuedManually && loaded->tracks[0].id == loaded->tracks[2].id);
    std::filesystem::rename(path, path.string() + ".bak");
    assert(ListeningSessionStore::load(path)->elapsedMs == 31675);
    writeAtomicFile(path.string(), "{\"version\":1,\"position\":0,\"elapsedMs\":1,\"tracks\":[{}]}");
    assert(!ListeningSessionStore::load(path));
    std::filesystem::remove_all(temporary);

    PlaybackOptions options;
    const auto now = PlaybackOptions::Clock::time_point{};
    assert(options.following(0, 3) == 1 && !options.following(2, 3));
    options.repeat = RepeatMode::Queue;
    assert(options.following(2, 3) == 0);
    options.repeat = RepeatMode::One;
    assert(options.following(2, 3) == 2);
    options.setSleep(SleepMode::Queue, 0, now);
    assert(options.following(0, 3) == 1 && !options.following(2, 3));
    options.setSleep(SleepMode::Track, 0, now);
    assert(!options.following(0, 3));
    options.setSleep(SleepMode::Minutes, 15, now);
    assert(options.sleepRemaining(now + std::chrono::milliseconds(899900)) == 1);
    assert(!options.sleepElapsed(now + std::chrono::seconds(899)));
    assert(options.sleepElapsed(now + std::chrono::seconds(900)));
    std::cout << "Listening session persistence and playback options passed\n";
}
