#include "api.hpp"
#include "stream_buffer.hpp"
#include <cassert>
#include <atomic>
#include <chrono>
#include <thread>
#include <iostream>
int main(int argc, char** argv) {
    assert(argc == 2);
    assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    auto config = jsonOwner(json_pack("{s:s,s:s,s:s}", "server", argv[1], "username", "a user+&", "password", "s3cret"));
    Api api(config.get());
    {
        // Playback reads the downloaded prefix while the server holds back the rest.
        std::atomic<bool> completed{false};
        const auto start = std::chrono::steady_clock::now();
        StreamBuffer stream(api, {{"id", "live-test"}}, "stream-test-salt", 64 * 1024 * 1024,
            [&](const StreamBuffer& data) { completed = data.size() == 4 * 1024 * 1024; return false; });
        char buffer[8192];
        size_t total = stream.read(0, buffer, sizeof(buffer));
        assert(total > 0 && std::chrono::steady_clock::now() - start < std::chrono::milliseconds(800));
        assert(stream.size() == -1);
        assert(stream.read(4 * 1024 * 1024, buffer, 1) == 0);
        assert(stream.size() == -1);
        while (const auto count = stream.read(total, buffer, sizeof(buffer))) {
            for (size_t i = 0; i < count; ++i) assert(buffer[i] == 'x');
            total += count;
        }
        assert(total == 4 * 1024 * 1024 && stream.size() == 4 * 1024 * 1024);
        stream.check();
        stream.setPlaybackPaused(false);
        while (!stream.finished()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(completed && stream.takeCompletionFailure() && !stream.takeCompletionFailure());
    }
    {
        StreamBuffer stream(api, {{"id", "live-test"}}, "stream-test-salt", 64 * 1024 * 1024);
        char buffer[8192];
        assert(stream.read(0, buffer, sizeof(buffer)) > 0);
        assert(stream.playbackMilliseconds() == 0);
        stream.setPlaybackPaused(false);
        std::thread stopper([&stream] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const auto stalled = stream.playbackMilliseconds();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            assert(stream.playbackMilliseconds() == stalled);
            stream.setPlaybackPaused(true);
            stream.cancel();
        });
        const auto start = std::chrono::steady_clock::now();
        assert(stream.read(1024 * 1024, buffer, sizeof(buffer)) == 0);
        stopper.join();
        assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(700));
    }
    {
        StreamBuffer limited(api, {}, "salt", 4);
        char byte;
        assert(limited.read(0, &byte, 1) == 0 && limited.size() == -1);
        bool rejected = false;
        try { limited.check(); } catch (const ApiError& error) { rejected = error.key == "response_limit"; }
        assert(rejected);
    }
    std::cout << "Streaming startup, underrun timing, cancellation and response limit checks passed\n";
}
