#pragma once
#include "api.hpp"
#include "atomic_file.hpp"
#include <filesystem>
#include <optional>

struct ListeningSession {
    std::vector<Entry> tracks;
    size_t position = 0;
    long long elapsedMs = 0;
};

class ListeningSessionStore {
    static constexpr size_t MaxTracks = 50000;
    static constexpr size_t MaxBytes = 16 * 1024 * 1024;
public:
    static std::filesystem::path path(const Api& api,
        std::filesystem::path root = "sdmc:/switch/navidrome_nx/playback-sessions") {
        const auto account = std::to_string(api.serverUrl().size()) + ":" + api.serverUrl() + api.userName();
        unsigned char hash[16];
        if (mbedtls_md5_ret(reinterpret_cast<const unsigned char*>(account.data()), account.size(), hash))
            throw std::runtime_error("session_key");
        std::string name;
        for (auto value : hash) { name += "0123456789abcdef"[value >> 4]; name += "0123456789abcdef"[value & 15]; }
        return root / (name + ".json");
    }

    static std::optional<ListeningSession> load(const std::filesystem::path& file) {
        std::error_code error;
        auto source = file;
        auto size = std::filesystem::file_size(source, error);
        if (error == std::errc::no_such_file_or_directory) {
            source += ".bak";
            size = std::filesystem::file_size(source, error);
        }
        if (error || !size || size > MaxBytes) return {};
        const auto root = jsonOwner(json_load_file(source.c_str(), JSON_REJECT_DUPLICATES, nullptr));
        const auto savedPosition = json_object_get(root.get(), "position");
        const auto savedElapsed = json_object_get(root.get(), "elapsedMs");
        if (!json_is_integer(savedPosition) || !json_is_integer(savedElapsed)) return {};
        const auto position = json_integer_value(savedPosition);
        const auto elapsed = json_integer_value(savedElapsed);
        const auto tracks = json_object_get(root.get(), "tracks");
        const auto count = json_array_size(tracks);
        if (json_integer_value(json_object_get(root.get(), "version")) != 1
            || !count || count > MaxTracks || position < 0 || static_cast<size_t>(position) >= count || elapsed < 0)
            return {};
        ListeningSession result;
        result.position = static_cast<size_t>(position);
        result.elapsedMs = elapsed;
        result.tracks.reserve(count);
        size_t index;
        json_t* value;
        json_array_foreach(tracks, index, value) {
            if (!json_is_string(json_object_get(value, "id")) || !json_is_string(json_object_get(value, "title"))) return {};
            auto track = Api::entry(value, EntryKind::Song);
            if (track.id.empty()) return {};
            track.queuedManually = json_is_true(json_object_get(value, "queuedManually"));
            result.tracks.push_back(std::move(track));
        }
        const auto duration = result.tracks[result.position].duration;
        if (duration > 0 && elapsed / 1000 >= duration) result.elapsedMs = 0;
        return result;
    }

    static void save(const std::filesystem::path& file, const ListeningSession& session) {
        if (session.tracks.empty() || session.tracks.size() > MaxTracks || session.position >= session.tracks.size())
            throw std::runtime_error("session_write");
        auto tracks = jsonOwner(json_array());
        for (const auto& track : session.tracks) {
            auto row = json_pack("{s:s,s:s,s:s,s:s,s:s,s:s,s:s,s:s,s:I,s:I,s:I,s:I,s:I,s:b}",
                "id", track.id.c_str(), "title", track.title.c_str(), "artist", track.artist.c_str(),
                "coverArt", track.coverArt.c_str(), "created", track.created.c_str(), "suffix", track.suffix.c_str(),
                "albumId", track.albumId.c_str(), "artistId", track.artistId.c_str(),
                "duration", static_cast<json_int_t>(track.duration), "bitRate", static_cast<json_int_t>(track.bitRate),
                "samplingRate", static_cast<json_int_t>(track.samplingRate), "bitDepth", static_cast<json_int_t>(track.bitDepth),
                "channelCount", static_cast<json_int_t>(track.channelCount), "queuedManually", track.queuedManually);
            if (json_array_append_new(tracks.get(), row) != 0) throw std::runtime_error("session_write");
            if (track.starred && json_object_set_new(row, "starred", json_string("saved")) != 0)
                throw std::runtime_error("session_write");
        }
        const auto root = jsonOwner(json_pack("{s:i,s:I,s:I,s:o}", "version", 1,
            "position", static_cast<json_int_t>(session.position),
            "elapsedMs", static_cast<json_int_t>(session.elapsedMs), "tracks", tracks.release()));
        const std::unique_ptr<char, decltype(&std::free)> encoded(root ? json_dumps(root.get(), JSON_COMPACT) : nullptr, std::free);
        if (!encoded || std::char_traits<char>::length(encoded.get()) > MaxBytes) throw std::runtime_error("session_write");
        std::filesystem::create_directories(file.parent_path());
        writeAtomicFile(file.string(), encoded.get());
    }
    static void clear(const std::filesystem::path& file) {
        std::filesystem::remove(file.string() + ".bak");
        std::filesystem::remove(file);
    }
};
