#pragma once
#include <arpa/inet.h>
#include <algorithm>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <charconv>
#include <chrono>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include "remote_protocol.hpp"

struct RemoteFavoritePages {
    std::string path;
    std::vector<std::string> pages;
};

struct RemoteDocument {
    std::string path, body;
    std::string type = "application/json; charset=utf-8";
};

class RemoteServer {
    int listener = -1;
    unsigned short listenPort = 0;
    std::atomic<bool> active{false};
    std::thread worker;
    std::mutex mutex;
    std::deque<RemoteCommand> commands;
    std::string guestToken, guestCodeImage;
    json_int_t guestRevision = 0;
    std::string state = "{\"busy\":true}";
    std::string code, token, host, assets;
    unsigned failedPairings = 0;
    std::chrono::steady_clock::time_point pairAfter{};
    std::shared_ptr<const RemoteFavoritePages> favorites;
    std::shared_ptr<const RemoteDocument> lyrics, queue, playerArt, collectionArt;
    std::deque<std::shared_ptr<const RemoteDocument>> results;
    void respond(int client, int status, const std::string& type, const std::string& body) {
        auto response = "HTTP/1.1 " + std::to_string(status) + " Response\r\nContent-Type: " + type
            + "\r\nContent-Length: " + std::to_string(body.size())
            + "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff"
              "\r\nReferrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src blob:; frame-ancestors 'none'; base-uri 'none'\r\n\r\n" + body;
        const auto start = std::chrono::steady_clock::now();
        for (size_t sent = 0; sent < response.size();) {
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(2)) break;
#ifdef MSG_NOSIGNAL
            constexpr int sendFlags = MSG_NOSIGNAL;
#else
            constexpr int sendFlags = 0; // libnx sockets do not raise POSIX SIGPIPE.
#endif
            const auto count = ::send(client, response.data() + sent, response.size() - sent, sendFlags);
            if (count <= 0) break;
            sent += static_cast<size_t>(count);
        }
    }
    void pair(int client, const RemoteRequest& request) {
        if (request.method != "POST") throw HttpError{405};
        if (!remoteSameOrigin(request, host)) throw HttpError{403};
        const auto type = request.headers.find("content-type");
        if (type == request.headers.end() || type->second.substr(0, type->second.find(';')) != "application/json")
            throw HttpError{415};
        const auto entered = parseRemotePairingCode(request.body);
        const auto now = std::chrono::steady_clock::now();
        if (now < pairAfter) throw HttpError{429};
        if (!remoteCredentialsEqual(entered, code)) {
            if (++failedPairings == 5) {
                failedPairings = 0;
                pairAfter = now + std::chrono::seconds(30);
                throw HttpError{429};
            }
            throw HttpError{401};
        }
        failedPairings = 0;
        respond(client, 200, "application/json", "{\"token\":\"" + token + "\"}");
    }
    void handle(int client) {
        timeval timeout{1, 0};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        try {
            std::string wire;
            RemoteRequest request;
            const auto start = std::chrono::steady_clock::now();
            while (!parseRemoteRequest(wire, request)) {
                if (std::chrono::steady_clock::now() - start > std::chrono::seconds(2)) throw HttpError{408};
                char buffer[2048];
                const auto count = recv(client, buffer, sizeof(buffer), 0);
                if (count <= 0) throw HttpError{408};
                wire.append(buffer, static_cast<size_t>(count));
            }
            if (request.headers["host"] != host) throw HttpError{403};
            const bool guestInfo = request.path == "/api/guest";
            const bool guestQr = request.path.rfind("/api/guest-qr/", 0) == 0;
            const bool favoritesRequest = request.path.rfind("/api/favorites/", 0) == 0;
            const bool lyricsRequest = request.path.rfind("/api/lyrics/", 0) == 0;
            const bool queueRequest = request.path.rfind("/api/queue/", 0) == 0;
            const bool resultRequest = request.path.rfind("/api/result/", 0) == 0;
            const bool artRequest = request.path.rfind("/api/art/", 0) == 0;
            if (request.path == "/api/pair") {
                pair(client, request);
            } else if (request.path == "/api/state" || request.path == "/api/command" || favoritesRequest ||
                       lyricsRequest || queueRequest || artRequest || resultRequest || guestInfo || guestQr) {
                const bool owner = remoteAuthorized(request, token, host);
                bool guest = false;
                if (!owner) {
                    std::lock_guard<std::mutex> lock(mutex);
                    guest = !guestToken.empty() && remoteAuthorized(request, guestToken, host);
                }
                if (!owner && !guest) throw HttpError{401};
                if (guestInfo || guestQr) {
                    if (!owner) throw HttpError{403};
                    if (request.method != "GET") throw HttpError{405};
                    std::string body;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (guestToken.empty()) throw HttpError{404};
                        const auto imagePath = "/api/guest-qr/" + std::to_string(guestRevision);
                        if (guestQr && request.path != imagePath) throw HttpError{404};
                        body = guestQr ? guestCodeImage : "{\"url\":\"" + guestUrl(guestToken) + "\",\"qr\":\"" + imagePath + "\"}";
                    }
                    respond(client, 200, guestQr ? "image/svg+xml" : "application/json", body);
                } else if (request.path == "/api/state" && request.method == "GET") {
                    std::string snapshot;
                    { std::lock_guard<std::mutex> lock(mutex); snapshot = state; }
                    respond(client, 200, "application/json; charset=utf-8", snapshot);
                } else if (favoritesRequest && request.method == "GET") {
                    std::shared_ptr<const RemoteFavoritePages> snapshot;
                    { std::lock_guard<std::mutex> lock(mutex); snapshot = favorites; }
                    if (!snapshot || request.path.rfind(snapshot->path, 0) != 0) throw HttpError{404};
                    size_t index = 0;
                    const auto end = request.path.data() + request.path.size();
                    const auto parsed = std::from_chars(request.path.data() + snapshot->path.size(), end, index);
                    if (parsed.ec != std::errc{} || parsed.ptr != end || index >= snapshot->pages.size()) throw HttpError{404};
                    respond(client, 200, "application/json; charset=utf-8", snapshot->pages[index]);
                } else if ((lyricsRequest || queueRequest || artRequest || resultRequest) && request.method == "GET") {
                    std::shared_ptr<const RemoteDocument> snapshot;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (resultRequest) {
                            for (const auto& result : results) if (result->path == request.path) { snapshot = result; break; }
                        } else if (artRequest) snapshot = playerArt && playerArt->path == request.path ? playerArt : collectionArt;
                        else snapshot = lyricsRequest ? lyrics : queue;
                    }
                    if (!snapshot || request.path != snapshot->path) throw HttpError{404};
                    respond(client, 200, snapshot->type, snapshot->body);
                } else if (request.path == "/api/command" && request.method == "POST") {
                    if (request.headers["content-type"].rfind("application/json", 0) != 0) throw HttpError{415};
                    auto command = parseRemoteCommand(request.body);
                    if (guest && !remoteGuestCanRun(command)) throw HttpError{403};
                    command.guest = guest;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (guest && (guestToken.empty() || !remoteAuthorized(request, guestToken, host))) throw HttpError{401};
                        if (commands.size() >= (guest ? 12 : 16)) throw HttpError{429};
                        if (command.action == "guest_disable") commands.push_front(std::move(command));
                        else commands.push_back(std::move(command));
                    }
                    respond(client, 202, "application/json", "{\"accepted\":true}");
                } else throw HttpError{405};
            } else {
                if (request.method != "GET") throw HttpError{405};
                const std::string file = request.path == "/" ? "index.html" : request.path == "/app.js" ? "app.js" : request.path == "/style.css" ? "style.css" : "";
                if (file.empty()) throw HttpError{404};
                std::ifstream input(assets + "/" + file, std::ios::binary);
                if (!input) throw HttpError{404};
                std::string body((std::istreambuf_iterator<char>(input)), {});
                if (body.size() > 128 * 1024) throw HttpError{500};
                respond(client, 200, file == "app.js" ? "text/javascript; charset=utf-8" : file == "style.css" ? "text/css; charset=utf-8" : "text/html; charset=utf-8", body);
            }
        } catch (const HttpError& error) { respond(client, error.status, "application/json", "{\"error\":true}"); }
        catch (...) { respond(client, 500, "application/json", "{\"error\":true}"); }
        close(client);
    }
public:
    ~RemoteServer() { stop(); }
    void start(std::string pairingCode, std::string sessionToken, std::string address, std::string assetDirectory, unsigned short port = 8080) {
        stop();
        in_addr parsed;
        if (!remotePairingCodeValid(pairingCode) || sessionToken.size() != 32
            || sessionToken.find_first_not_of("0123456789abcdef") != std::string::npos || inet_pton(AF_INET, address.c_str(), &parsed) != 1 || parsed.s_addr == INADDR_ANY)
            throw std::runtime_error("remote_network");
        listener = socket(AF_INET, SOCK_STREAM, 0);
        if (listener < 0) throw std::runtime_error("remote_start_error");
        int reuse = 1; setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        sockaddr_in endpoint{}; endpoint.sin_family = AF_INET; endpoint.sin_port = htons(port); endpoint.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(listener, reinterpret_cast<sockaddr*>(&endpoint), sizeof(endpoint)) != 0 || listen(listener, 4) != 0) {
            close(listener); listener = -1; throw std::runtime_error("remote_start_error");
        }
        socklen_t length = sizeof(endpoint); getsockname(listener, reinterpret_cast<sockaddr*>(&endpoint), &length);
        listenPort = ntohs(endpoint.sin_port); host = address + ":" + std::to_string(listenPort);
        code = std::move(pairingCode);
        token = std::move(sessionToken);
        assets = std::move(assetDirectory);
        failedPairings = 0;
        pairAfter = {};
        { std::lock_guard<std::mutex> lock(mutex); commands.clear(); state = "{\"busy\":true}"; }
        active = true;
        try {
            worker = std::thread([this] {
                while (active) {
                    fd_set sockets; FD_ZERO(&sockets); FD_SET(listener, &sockets); timeval wait{0, 200000};
                    if (select(listener + 1, &sockets, nullptr, nullptr, &wait) <= 0) continue;
                    const int client = accept(listener, nullptr, nullptr);
                    if (client >= 0) handle(client);
                }
            });
        } catch (...) { active = false; close(listener); listener = -1; throw; }
    }
    void stop() {
        active = false;
        if (listener >= 0) shutdown(listener, SHUT_RDWR);
        if (worker.joinable()) worker.join();
        if (listener >= 0) close(listener);
        listener = -1;
        std::lock_guard<std::mutex> lock(mutex); commands.clear(); guestToken.clear(); guestCodeImage.clear(); favorites.reset(); lyrics.reset(); queue.reset(); playerArt.reset(); collectionArt.reset(); results.clear();
    }
    bool running() const { return active; }
    unsigned short port() const { return listenPort; }
    std::string url() const { return "http://" + host; }
    const std::string& pairingCode() const { return code; }
    const std::string& pairingToken() const { return token; }
    std::string guestUrl(const std::string& invite) const { return url() + "/#guest=" + invite; }
    bool guestEnabled() {
        std::lock_guard<std::mutex> lock(mutex);
        return !guestToken.empty();
    }
    json_int_t guestInviteRevision() {
        std::lock_guard<std::mutex> lock(mutex);
        return guestRevision;
    }
    void setGuestInvite(std::string invite, std::string image) {
        std::lock_guard<std::mutex> lock(mutex);
        ++guestRevision;
        guestToken = std::move(invite);
        guestCodeImage = std::move(image);
        commands.erase(std::remove_if(commands.begin(), commands.end(), [](const RemoteCommand& command) {
            return command.guest;
        }), commands.end());
    }
    void publish(std::string snapshot, std::shared_ptr<const RemoteFavoritePages> pages = {},
        std::shared_ptr<const RemoteDocument> lyricsDocument = {}, std::shared_ptr<const RemoteDocument> queueDocument = {},
        std::shared_ptr<const RemoteDocument> playerArtwork = {}, std::shared_ptr<const RemoteDocument> collectionArtwork = {},
        std::deque<std::shared_ptr<const RemoteDocument>> resultDocuments = {}) {
        std::lock_guard<std::mutex> lock(mutex);
        state = std::move(snapshot);
        favorites = std::move(pages);
        lyrics = std::move(lyricsDocument);
        queue = std::move(queueDocument);
        playerArt = std::move(playerArtwork);
        collectionArt = std::move(collectionArtwork);
        results = std::move(resultDocuments);
    }
    std::optional<RemoteCommand> take() {
        std::lock_guard<std::mutex> lock(mutex);
        if (commands.empty()) return {};
        auto command = std::move(commands.front()); commands.pop_front(); return command;
    }
};
