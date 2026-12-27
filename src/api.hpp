#pragma once
#include <string_view>
#include <curl/curl.h>
#include <jansson.h>
#include <mbedtls/md5.h>
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
#include "lyrics.hpp"

using Json = std::unique_ptr<json_t, decltype(&json_decref)>;
inline Json jsonOwner(json_t* value) { return Json(value, json_decref); }
struct ApiError : std::runtime_error {
    std::string key, detail;
    explicit ApiError(std::string key, std::string detail = "")
        : std::runtime_error(key + (detail.empty() ? "" : ": " + detail)), key(std::move(key)), detail(std::move(detail)) {}
};
inline std::string field(json_t* object, const char* key) {
    auto value = json_string_value(json_object_get(object, key));
    if (!value) throw ApiError("missing_field", key);
    return value;
}
enum class EntryKind { Song, Album, Artist, Playlist };
struct Entry {
    std::string id, title, artist;
    long long duration = 0;
    std::string coverArt;
    EntryKind kind = EntryKind::Song;
    std::string created;
    std::string suffix;
    long long bitRate = 0, samplingRate = 0, bitDepth = 0, channelCount = 0, songCount = 0;
    std::string albumId{}, artistId{};
    bool starred = false, queuedManually = false;
};
struct Transfer {
    std::vector<char> bytes;
    size_t limit;
    bool overflow = false;
    FILE* file = nullptr;
    size_t written = 0;
    bool allocationFailed = false;
    // Receives the body instead of `bytes`; returning false aborts the transfer.
    std::function<bool(const char*, size_t, curl_off_t)> sink = nullptr;
    CURL* handle = nullptr;
    curl_off_t contentLength = -1;
    const std::atomic<bool>* apiCancelled = nullptr;
    const std::atomic<bool>* cancelled = nullptr;
    static int progress(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
        const auto& out = *static_cast<const Transfer*>(context);
        return out.apiCancelled->load() || (out.cancelled && out.cancelled->load()) ? 1 : 0;
    }
    static size_t write(char* data, size_t size, size_t count, void* context) {
        auto& out = *static_cast<Transfer*>(context);
        if (size && count > (out.limit - out.written) / size) {
            out.overflow = true;
            return 0;
        }
        if (out.sink) {
            if (!out.written) curl_easy_getinfo(out.handle, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &out.contentLength);
            if (!out.sink(data, size * count, out.contentLength)) return 0;
            out.written += size * count;
            return size * count;
        }
        if (out.file) {
            const auto bytes = std::fwrite(data, 1, size * count, out.file);
            out.written += bytes;
            return bytes;
        }
        try { out.bytes.insert(out.bytes.end(), data, data + size * count); }
        catch (...) { out.allocationFailed = true; return 0; }
        out.written += size * count;
        return size * count;
    }
};

class Api {
    std::string server, username, password;
    std::atomic<bool> cancelled{false};
    // libcurl can invoke the callbacks during share cleanup, so keep their locks alive.
    std::array<std::mutex, CURL_LOCK_DATA_LAST> locks;
    std::unique_ptr<CURLSH, decltype(&curl_share_cleanup)> share{curl_share_init(), curl_share_cleanup};
    struct EasyCleanup { void operator()(CURL* handle) const { curl_easy_cleanup(handle); } };
    mutable std::mutex idleMutex;
    // One private connection cache per easy handle. Each request owns its handle until it finishes.
    mutable std::array<std::unique_ptr<CURL, EasyCleanup>, 4> idleRequests;
    CURL* takeRequest() const {
        std::lock_guard<std::mutex> guard(idleMutex);
        for (auto& handle : idleRequests) if (handle) return handle.release();
        return curl_easy_init();
    }
    void returnRequest(CURL* handle) const {
        // Reset request callbacks, timeouts and credentials while retaining the private connection cache.
        curl_easy_reset(handle);
        std::lock_guard<std::mutex> guard(idleMutex);
        for (auto& slot : idleRequests) {
            if (!slot) { slot.reset(handle); return; }
        }
        curl_easy_cleanup(handle);
    }
    static void lock(CURL*, curl_lock_data data, curl_lock_access, void* context) {
        static_cast<Api*>(context)->locks[data].lock();
    }
    static void unlock(CURL*, curl_lock_data data, void* context) {
        static_cast<Api*>(context)->locks[data].unlock();
    }
    static CURL* escaper() {
#if LIBCURL_VERSION_NUM >= 0x075200
        return nullptr; // The handle argument is ignored since 7.82.0.
#else
        thread_local std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
        if (!handle) throw ApiError("http_client");
        return handle.get();
#endif
    }
    void perform(const std::string& endpoint, const std::vector<std::pair<std::string, std::string>>& params,
        const std::string& salt, Transfer& output, bool form = false) const {
        const auto url = authenticatedUrl(endpoint, form ? std::vector<std::pair<std::string, std::string>>{} : params, salt);
        std::string formBody;
        if (form) {
            for (const auto& [key, value] : params) {
                if (!formBody.empty()) formBody += '&';
                formBody += encode(escaper(), key) + "=" + encode(escaper(), value);
            }
        }
        auto recycle = [this](CURL* handle) { returnRequest(handle); };
        std::unique_ptr<CURL, decltype(recycle)> curl(takeRequest(), recycle);
        if (!curl) throw ApiError("http_client");
        output.handle = curl.get();
        output.apiCancelled = &cancelled;
        curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
        if (form) {
            curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(formBody.size()));
            curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, formBody.c_str());
        }
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "http,https");
#else
        curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
#endif
        // Redirects are deliberately rejected so authentication tokens stay on this server.
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 10L);
        if (endpoint == "stream") {
            // Playback reads while downloading, so a long track only fails when it stalls.
            curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 1L);
            curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 15L);
        } else curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 30L);
        // Stream offsets must match Content-Length. Other responses can use compression.
        curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, output.sink ? "identity" : "");
        if (share) curl_easy_setopt(curl.get(), CURLOPT_SHARE, share.get());
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, Transfer::progress);
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &output);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, Transfer::write);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &output);
        auto result = curl_easy_perform(curl.get());
        if (output.overflow) throw ApiError("response_limit");
        if (output.allocationFailed) throw ApiError("response_memory");
        if (result != CURLE_OK) throw ApiError("network", curl_easy_strerror(result));
        long status = 0;
        curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
        if (status != 200) throw ApiError("http_status", std::to_string(status));
    }
public:
    void cancel() { cancelled.store(true); }
    const std::string& serverUrl() const { return server; }
    const std::string& userName() const { return username; }
    explicit Api(json_t* config) : server(field(config, "server")),
        username(field(config, "username")), password(field(config, "password")) {
        while (!server.empty() && server.back() == '/') server.pop_back();
        if ((server.rfind("https://", 0) != 0 && server.rfind("http://", 0) != 0)
            || server.find_first_of("?#\r\n") != std::string::npos || server.find('@') != std::string::npos
            || username.empty() || password.empty())
            throw ApiError("invalid_config");
        if (share) {
            curl_share_setopt(share.get(), CURLSHOPT_LOCKFUNC, lock);
            curl_share_setopt(share.get(), CURLSHOPT_UNLOCKFUNC, unlock);
            curl_share_setopt(share.get(), CURLSHOPT_USERDATA, this);
            // Concurrent workers can share DNS and TLS sessions through these locks.
            for (auto data : {CURL_LOCK_DATA_DNS, CURL_LOCK_DATA_SSL_SESSION})
                curl_share_setopt(share.get(), CURLSHOPT_SHARE, data);
        }
    }
    static std::string encode(CURL* curl, const std::string& text) {
        char* encoded = curl_easy_escape(curl, text.c_str(), static_cast<int>(text.size()));
        if (!encoded) throw ApiError("encoding");
        std::string result(encoded);
        curl_free(encoded);
        return result;
    }
    std::string authenticatedUrl(const std::string& endpoint,
        const std::vector<std::pair<std::string, std::string>>& params,
        const std::string& salt) const {
        const auto curl = escaper();
        unsigned char digest[16];
        const auto input = password + salt;
        if (mbedtls_md5_ret(reinterpret_cast<const unsigned char*>(input.data()), input.size(), digest))
            throw ApiError("auth_hash");
        std::string token;
        for (auto byte : digest) {
            token += "0123456789abcdef"[byte >> 4];
            token += "0123456789abcdef"[byte & 15];
        }
        auto url = server + "/rest/" + endpoint + ".view?u=" + encode(curl, username)
            + "&t=" + token + "&s=" + encode(curl, salt) + "&v=1.16.1&c=NavidromeNX&f=json";
        for (const auto& param : params)
            url += "&" + encode(curl, param.first) + "=" + encode(curl, param.second);
        return url;
    }
    std::vector<char> request(const std::string& endpoint,
        const std::vector<std::pair<std::string, std::string>>& params,
        const std::string& salt, size_t limit = 4 * 1024 * 1024, FILE* file = nullptr) const {
        Transfer output{{}, limit, false, file};
        perform(endpoint, params, salt, output);
        return std::move(output.bytes);
    }
    void createPlaylist(const std::vector<std::pair<std::string, std::string>>& params, const std::string& salt) const {
        Transfer output{{}, 8 * 1024 * 1024};
        perform("createPlaylist", params, salt, output, true);
        response(output.bytes);
    }
    void updatePlaylist(const std::vector<std::pair<std::string, std::string>>& params, const std::string& salt) const {
        Transfer output{{}, 4 * 1024 * 1024};
        perform("updatePlaylist", params, salt, output, true);
        response(output.bytes);
    }
    // Hands the body to `sink` as it arrives; setting `stop` aborts the transfer.
    void download(const std::string& endpoint, const std::vector<std::pair<std::string, std::string>>& params,
        const std::string& salt, size_t limit, std::function<bool(const char*, size_t, curl_off_t)> sink,
        const std::atomic<bool>* stop = nullptr) const {
        Transfer output{{}, limit};
        output.sink = std::move(sink);
        output.cancelled = stop;
        perform(endpoint, params, salt, output);
    }
    static Json response(const std::vector<char>& bytes) {
        auto root = jsonOwner(json_loadb(bytes.data(), bytes.size(), JSON_REJECT_DUPLICATES, nullptr));
        auto body = json_object_get(root.get(), "subsonic-response");
        if (!body) throw ApiError("invalid_response");
        if (field(body, "status") != "ok") {
            auto error = json_object_get(body, "error");
            auto code = json_integer_value(json_object_get(error, "code"));
            throw ApiError("subsonic", std::to_string(code));
        }
        return jsonOwner(json_incref(body));
    }
    static Entry entry(json_t* value, EntryKind kind) {
        auto artist = json_string_value(json_object_get(value, "artist"));
        auto duration = json_integer_value(json_object_get(value, "duration"));
        auto cover = json_string_value(json_object_get(value, "coverArt"));
        auto created = json_string_value(json_object_get(value, "created"));
        const auto suffix = json_string_value(json_object_get(value, "suffix"));
        auto number = [value](const char* key) { return std::max<json_int_t>(0, json_integer_value(json_object_get(value, key))); };
        const auto string = [value](const char* key) {
            const auto text = json_string_value(json_object_get(value, key));
            return text ? text : "";
        };
        return {field(value, "id"), field(value, kind == EntryKind::Song ? "title" : "name"),
            artist ? artist : "", duration > 0 ? duration : 0, cover ? cover : "", kind, created ? created : "",
            suffix ? suffix : "", number("bitRate"), number("samplingRate"), number("bitDepth"), number("channelCount"),
            number("songCount"), string("albumId"), string("artistId"), json_is_string(json_object_get(value, "starred"))};
    }
    static std::vector<Entry> entries(json_t* body, const char* group, const char* item) {
        auto array = json_object_get(json_object_get(body, group), item);
        if (!array) return {};
        if (!json_is_array(array)) throw ApiError("invalid_library");
        std::vector<Entry> result;
        size_t index; json_t* value;
        json_array_foreach(array, index, value) {
            const auto name = std::string_view(item);
            const auto kind = name == "album" ? EntryKind::Album : name == "artist" ? EntryKind::Artist : name == "playlist" ? EntryKind::Playlist : EntryKind::Song;
            result.push_back(entry(value, kind));
        }
        return result;
    }
    static SongLyrics lyrics(json_t* body) {
        SongLyrics result;
        auto structured = json_object_get(json_object_get(body, "lyricsList"), "structuredLyrics");
        size_t index; json_t* track;
        json_array_foreach(structured, index, track) {
            result.offsetMs = json_integer_value(json_object_get(track, "offset"));
            result.synced = json_is_true(json_object_get(track, "synced"));
            long long previousStart = -1;
            auto lines = json_object_get(track, "line");
            size_t lineIndex; json_t* line;
            json_array_foreach(lines, lineIndex, line) {
                auto text = json_string_value(json_object_get(line, "value"));
                if (text) {
                    if (result.lines.size() >= 2000) throw ApiError("lyrics_limit");
                    auto timestamp = json_object_get(line, "start");
                    const long long start = json_is_integer(timestamp) ? json_integer_value(timestamp) : -1;
                    if (start < 0 || start < previousStart) result.synced = false;
                    previousStart = start;
                    result.lines.push_back({text, start});
                }
            }
            if (!result.empty()) return result; // Display the first available language/version.
        }
        auto value = json_string_value(json_object_get(json_object_get(body, "lyrics"), "value"));
        if (value) {
            std::string text(value);
            size_t start = 0;
            while (start < text.size()) {
                auto end = text.find('\n', start);
                auto line = text.substr(start, end == std::string::npos ? end : end - start);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (result.lines.size() >= 2000) throw ApiError("lyrics_limit");
                result.lines.push_back({line, -1});
                if (end == std::string::npos) break;
                start = end + 1;
            }
        }
        result.synced = false;
        result.offsetMs = 0;
        return result;
    }
};
