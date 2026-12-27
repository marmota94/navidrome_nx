#pragma once
#include "api.hpp"
#include "playback_clock.hpp"
#include <cerrno>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <thread>
#include <unistd.h>

// One track downloading in the background. Playback reads from the start while the
// download appends; reads past the downloaded end wait for more data.
class StreamBuffer {
    static constexpr size_t ChunkSize = 64 * 1024;
    mutable std::mutex mutex;
    mutable std::condition_variable changed;
    std::vector<std::unique_ptr<char[]>> chunks;
    size_t length = 0;
    curl_off_t contentLength = -1;
    bool complete = false, failed = false;
    bool playbackStarted = false, playbackPaused = true, waitingForData = false;
    PlaybackClock playbackClock;
    std::exception_ptr error;
    std::atomic<bool> stopped{false}, exited{false}, completionFailed{false};
    std::thread worker;
    bool append(const char* data, size_t size, curl_off_t total) {
        if (stopped) return false;
        std::lock_guard<std::mutex> guard(mutex);
        contentLength = total;
        try {
            while (size) {
                if (length == chunks.size() * ChunkSize) chunks.emplace_back(new char[ChunkSize]);
                const auto offset = length % ChunkSize, amount = std::min(size, ChunkSize - offset);
                std::memcpy(chunks.back().get() + offset, data, amount);
                data += amount; size -= amount; length += amount;
            }
        } catch (const std::bad_alloc&) { return false; }
        changed.notify_all();
        return true;
    }
public:
    // Only cache a complete download after the mixer accepts it. API errors can arrive with HTTP 200.
    StreamBuffer(const Api& api, std::vector<std::pair<std::string, std::string>> params, std::string salt,
        size_t limit, std::function<bool(const StreamBuffer&)> completed = {}) {
        worker = std::thread([this, &api, params = std::move(params), salt = std::move(salt), limit, completed = std::move(completed)] {
            try {
                api.download("stream", params, salt, limit, [this](const char* data, size_t size, curl_off_t total) {
                    return append(data, size, total);
                }, &stopped);
                { std::lock_guard<std::mutex> guard(mutex); complete = true; }
                changed.notify_all();
                if (completed) {
                    std::unique_lock<std::mutex> guard(mutex);
                    changed.wait(guard, [this] { return playbackStarted || stopped; });
                    if (playbackStarted) {
                        guard.unlock();
                        try { if (!completed(*this)) completionFailed = true; }
                        catch (...) { completionFailed = true; }
                    }
                }
            } catch (...) {
                { std::lock_guard<std::mutex> guard(mutex); failed = true; error = std::current_exception(); }
                changed.notify_all();
            }
            exited = true;
        });
    }
    ~StreamBuffer() { cancel(); worker.join(); }
    StreamBuffer(const StreamBuffer&) = delete;
    StreamBuffer& operator=(const StreamBuffer&) = delete;
    // Aborts the download and wakes any waiting reader; the thread exits within about a second.
    void cancel() {
        { std::lock_guard<std::mutex> guard(mutex); stopped = true; }
        changed.notify_all();
    }
    bool finished() const { return exited; }
    bool takeCompletionFailure() { return completionFailed.exchange(false); }
    bool waitForDownload() {
        std::unique_lock<std::mutex> guard(mutex);
        changed.wait(guard, [this] { return complete || failed || stopped; });
        return complete && !stopped;
    }
    void setPlaybackPaused(bool paused) {
        std::lock_guard<std::mutex> guard(mutex);
        playbackPaused = paused;
        if (!paused && !playbackStarted) {
            playbackStarted = true;
            changed.notify_all();
        }
        if (paused) playbackClock.pause();
        else if (!waitingForData) playbackClock.resume();
    }
    void seekPlaybackClock(long long milliseconds) {
        std::lock_guard<std::mutex> guard(mutex);
        playbackClock.seek(milliseconds);
    }
    long long playbackMilliseconds() const {
        std::lock_guard<std::mutex> guard(mutex);
        return playbackClock.milliseconds();
    }
    // Blocks until bytes past `position` exist or the download ends; returns 0 at the end.
    size_t read(size_t position, char* output, size_t size) {
        std::unique_lock<std::mutex> guard(mutex);
        // A decoder probing beyond the final byte must not wait for the whole track.
        const auto ready = [&] { return length > position || complete || failed || stopped
            || (position > length && contentLength >= 0 && position >= static_cast<size_t>(contentLength)); };
        if (!ready()) {
            waitingForData = true;
            playbackClock.pause();
            changed.wait(guard, ready);
            waitingForData = false;
            if (!playbackPaused && position < length && !stopped) playbackClock.resume();
        }
        if (stopped || position >= length) return 0;
        size = std::min(size, length - position);
        for (size_t copied = 0; copied < size;) {
            const auto offset = (position + copied) % ChunkSize, amount = std::min(size - copied, ChunkSize - offset);
            std::memcpy(output + copied, chunks[(position + copied) / ChunkSize].get() + offset, amount);
            copied += amount;
        }
        return size;
    }
    // Total size once the download has completed, otherwise -1.
    long long size() const {
        std::lock_guard<std::mutex> guard(mutex);
        return complete ? static_cast<long long>(length) : -1;
    }
    // Rethrows the download failure, if any.
    void check() const {
        std::lock_guard<std::mutex> guard(mutex);
        if (error) std::rethrow_exception(error);
    }
    // Only valid after completion, when the chunks no longer change.
    bool writeTo(int fd) const {
        for (size_t offset = 0; offset < length;) {
            const auto count = ::write(fd, chunks[offset / ChunkSize].get() + offset % ChunkSize,
                std::min(length - offset, ChunkSize - offset % ChunkSize));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return false;
            offset += count;
        }
        return true;
    }
};
