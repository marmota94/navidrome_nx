#pragma once
#include <curl/curl.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>

// Pull-driven network reader. Pausing curl bounds memory even when playback is
// paused; no audio is written to SD and no overlay process is needed to feed it.
class HttpAudioStream {
    std::array<char, 128 * 1024> buffer{};
    size_t begin = 0, size = 0;
    CURL* easy = nullptr;
    CURLM* multi = nullptr;
    bool paused = false, ended = false, failed = false;
    bool (*cancelled)() = nullptr;
    static size_t write(char* data, size_t unit, size_t count, void* context) {
        auto& self = *static_cast<HttpAudioStream*>(context);
        const auto length = unit * count;
        long status = 0; curl_easy_getinfo(self.easy, CURLINFO_RESPONSE_CODE, &status);
        if (status != 200) { self.failed = true; return 0; }
        if (length > self.buffer.size() - self.size) { self.paused = true; return CURL_WRITEFUNC_PAUSE; }
        const auto tail = (self.begin + self.size) % self.buffer.size();
        const auto first = std::min(length, self.buffer.size() - tail);
        std::memcpy(self.buffer.data() + tail, data, first);
        std::memcpy(self.buffer.data(), data + first, length - first);
        self.size += length;
        return length;
    }
    // Runs curl without blocking; returns false once the transfer has failed.
    bool pump() {
        if (paused) {
            paused = false;
            if (curl_easy_pause(easy, CURLPAUSE_CONT) != CURLE_OK) { failed = true; return false; }
        }
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK) { failed = true; return false; }
        int pending = 0;
        while (auto message = curl_multi_info_read(multi, &pending)) {
            if (message->msg == CURLMSG_DONE) {
                ended = true;
                long status = 0; curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
                failed = message->data.result != CURLE_OK || status != 200;
            }
        }
        return !failed;
    }
public:
    explicit HttpAudioStream(const std::string& url, bool (*cancel)() = nullptr) : cancelled(cancel) {
        easy = curl_easy_init(); multi = curl_multi_init();
        if (!easy || !multi) { failed = true; return; }
        curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
#else
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, write);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
        if (curl_multi_add_handle(multi, easy) != CURLM_OK) failed = true;
    }
    ~HttpAudioStream() {
        if (multi && easy) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
    }
    HttpAudioStream(const HttpAudioStream&) = delete;
    HttpAudioStream& operator=(const HttpAudioStream&) = delete;
    size_t read(void* output, size_t requested) {
        size_t copied = 0;
        auto lastData = std::chrono::steady_clock::now();
        while (copied < requested && !failed) {
            if (cancelled && cancelled()) { failed = true; break; }
            // Refill before the buffer drains so a network stall starts with data in hand.
            if (!ended && size < buffer.size() / 2 && !pump()) break;
            if (size) {
                const auto amount = std::min({size, requested - copied, buffer.size() - begin});
                std::memcpy(static_cast<char*>(output) + copied, buffer.data() + begin, amount);
                begin = (begin + amount) % buffer.size(); size -= amount; copied += amount;
                lastData = std::chrono::steady_clock::now();
                continue;
            }
            if (ended) break;
            if (std::chrono::steady_clock::now() - lastData > std::chrono::seconds(15)) { failed = true; break; }
            int ready = 0;
            if (curl_multi_poll(multi, nullptr, 0, 100, &ready) != CURLM_OK) { failed = true; break; }
        }
        return copied;
    }
    bool error() const { return failed; }
};
