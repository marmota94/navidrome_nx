#include "api.hpp"
#include "http_audio_stream.hpp"
#include "stream_buffer.hpp"
#include <cassert>
#include <atomic>
#include <thread>
#include <iostream>
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DRMP3_DATA_CHUNK_SIZE DRMP3_MIN_DATA_CHUNK_SIZE
#include "../vendor/sys-tune/sys-tune/source/impl/dr_mp3.h"
namespace { std::atomic<bool> cancelled{false}; bool cancel() { return cancelled.load(); } }
int main(int argc, char** argv) {
    assert(argc == 2);
    assert(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK);
    auto config = jsonOwner(json_pack("{s:s,s:s,s:s}", "server", argv[1], "username", "a user+&", "password", "s3cret"));
    Api api(config.get());
    const auto url = api.authenticatedUrl("stream", {{"id", "live-test"}}, "stream-test-salt");
    {
        HttpAudioStream stream(url);
        char buffer[8192];
        const auto start = std::chrono::steady_clock::now();
        assert(stream.read(buffer, 1024) == 1024);
        // Server sends a small prefix then waits a second before the rest.
        assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(800));
        size_t total = 1024, count;
        while ((count = stream.read(buffer, sizeof(buffer)))) {
            for (size_t i = 0; i < count; ++i) assert(buffer[i] == 'x');
            total += count;
        }
        assert(total == 4 * 1024 * 1024 && !stream.error());
    }
    {
        HttpAudioStream stream(url, cancel);
        std::array<char, 8192> buffer{};
        assert(stream.read(buffer.data(), buffer.size()) == buffer.size());
        std::thread stopper([] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); cancelled = true; });
        const auto start = std::chrono::steady_clock::now();
        assert(stream.read(buffer.data(), buffer.size()) == 0);
        stopper.join();
        assert(stream.error() && std::chrono::steady_clock::now() - start < std::chrono::milliseconds(700));
    }
    {
        HttpAudioStream stream(api.authenticatedUrl("stream", {{"id", "tone-test"}}, "salt"));
        drmp3 decoder{};
        auto read = [](void* context, void* data, size_t size) { return static_cast<HttpAudioStream*>(context)->read(data, size); };
        const auto start = std::chrono::steady_clock::now();
        assert(drmp3_init(&decoder, read, nullptr, nullptr, nullptr, &stream, nullptr));
        assert(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(800));
        assert(decoder.sampleRate == 44100 && decoder.channels == 2);
        std::array<drmp3_int16, 4096> samples{};
        size_t frames = 0; bool audible = false;
        while (const auto count = drmp3_read_pcm_frames_s16(&decoder, samples.size() / 2, samples.data())) {
            frames += count;
            for (size_t i = 0; i < count * 2; ++i) audible |= samples[i] > 500 || samples[i] < -500;
        }
        assert(frames >= 3 * 44100 && audible && !stream.error());
        drmp3_uninit(&decoder);
    }
    {
        HttpAudioStream redirect(api.authenticatedUrl("redirect", {}, "salt")); char byte;
        assert(redirect.read(&byte, 1) == 0 && redirect.error());
        HttpAudioStream denied(api.authenticatedUrl("httpError", {}, "salt"));
        assert(denied.read(&byte, 1) == 0 && denied.error());
    }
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
        while (const auto count = stream.read(total, buffer, sizeof(buffer))) {
            for (size_t i = 0; i < count; ++i) assert(buffer[i] == 'x');
            total += count;
        }
        assert(total == 4 * 1024 * 1024 && stream.size() == 4 * 1024 * 1024);
        stream.check();
        while (!stream.finished()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(completed && stream.takeCompletionFailure() && !stream.takeCompletionFailure());
    }
    {
        StreamBuffer stream(api, {{"id", "live-test"}}, "stream-test-salt", 64 * 1024 * 1024);
        char buffer[8192];
        assert(stream.read(0, buffer, sizeof(buffer)) > 0);
        std::thread stopper([&stream] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); stream.cancel(); });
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
    curl_global_cleanup();
    std::cout << "Streaming startup, bounded reads, cancellation and HTTP failure checks passed\n";
}
