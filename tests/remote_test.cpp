#include "remote_server.hpp"
#include <cassert>
#include <iostream>

template<class F> void rejected(int status, F fn) {
    bool failed = false;
    try { fn(); } catch (const HttpError& error) { failed = error.status == status; }
    assert(failed);
}
std::string sendRequest(unsigned short port, const std::string& request) {
    const int client = socket(AF_INET, SOCK_STREAM, 0); assert(client >= 0);
    timeval limit{3, 0}; setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    sockaddr_in address{}; address.sin_family = AF_INET; address.sin_port = htons(port); address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    assert(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0);
    assert(send(client, request.data(), request.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(request.size()));
    std::string response; char buffer[4096]; ssize_t count;
    while ((count = recv(client, buffer, sizeof(buffer), 0)) > 0) response.append(buffer, static_cast<size_t>(count));
    close(client); return response;
}
int main() {
    RemoteRequest request;
    const std::string body = R"({"action":"search","query":"AC/DC & <test>"})";
    const auto wire = "POST /api/command HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    for (size_t i = 0; i < wire.size(); ++i) assert(!parseRemoteRequest(wire.substr(0, i), request));
    assert(parseRemoteRequest(wire, request));
    assert(parseRemoteCommand(request.body).value == "AC/DC & <test>");
    assert(parseRemoteCommand(request.body).searchType == "song");
    assert(parseRemoteCommand(R"({"action":"search","query":"Miles","type":"artist"})").searchType == "artist");
    assert(parseRemoteCommand(R"({"action":"search","query":"Kind of Blue","type":"album"})").searchType == "album");
    assert(parseRemoteCommand(R"({"action":"open","id":"album-1"})").value == "album-1");
    assert(parseRemoteCommand(R"({"action":"lyrics","id":"song-1"})").value == "song-1");
    assert(parseRemoteCommand(R"({"action":"enqueue","id":"song-1"})").value == "song-1");
    assert(parseRemoteCommand(R"({"action":"play_favorite","id":"song-1"})").value == "song-1");
    const auto move = parseRemoteCommand(R"({"action":"queue_up","revision":7,"position":2})");
    assert(move.revision == 7 && move.position == 2);
    const auto reorder = parseRemoteCommand(R"({"action":"queue_move","revision":7,"position":2,"destination":4,"receipt":"browser-1"})");
    assert(reorder.checkedRevision && reorder.destination == 4 && reorder.receipt == "browser-1");
    const auto save = parseRemoteCommand(R"({"action":"queue_save","revision":12,"name":"Late & Live"})");
    assert(save.revision == 12 && save.value == "Late & Live");
    const auto collection = parseRemoteCommand(R"({"action":"collection","kind":"playlist","mode":"next","id":"p"})");
    assert(collection.kind == "playlist" && collection.mode == "next" && collection.value == "p");
    rejected(400, [&] { parseRemoteCommand(R"({"action":"queue_move","revision":7,"position":2})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"queue_save","name":"Missing revision"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"collection","kind":"artist","mode":"append","id":"a"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"next","receipt":"bad/path"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"queue_remove","revision":7,"position":-1})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"queue_play","position":0})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"lyrics"})"); });
    assert(parseRemoteCommand(R"({"action":"browse_back"})").action == "browse_back");
    rejected(400, [&] { parseRemoteRequest("POST /api/command HTTP/1.1\r\nContent-Length: 0\r\nContent-Length: 0\r\n\r\n", request); });
    rejected(400, [&] { parseRemoteRequest("POST /api/command HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 0\r\n\r\n", request); });
    rejected(413, [&] { parseRemoteRequest("POST /api/command HTTP/1.1\r\nContent-Length: 99999999999999999999\r\n\r\n", request); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"shell"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"play","id":""})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"open","id":""})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"search","query":"Miles","type":"playlist"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"search","query":"Miles","type":null})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"next\u0000stop"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"play","id":"a\u0000b"})"); });
    rejected(400, [&] { parseRemoteCommand(R"({"action":"next","action":"stop"})"); });
    RemoteServer server;
    const std::string code = "004281";
    const std::string token = "0123456789abcdef0123456789abcdef";
    server.start(code, token, "127.0.0.1", "resources/remote", 0);
    assert(server.pairingCode() == code && server.pairingToken() == token);
    const auto host = "127.0.0.1:" + std::to_string(server.port());
    server.publish(R"({"busy":false,"current":{"title":"Test track"}})");
    auto get = [&](const std::string& path, const std::string& auth = "", const std::string& extra = "") {
        return sendRequest(server.port(), "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\n" + auth + extra + "\r\n");
    };
    assert(get("/").find("200 Response") != std::string::npos);
    assert(get("/../config.json").find("404 Response") != std::string::npos);
    assert(get("/api/state").find("401 Response") != std::string::npos);
    auto pair = [&](const std::string& payload, const std::string& headers = "") {
        return sendRequest(server.port(), "POST /api/pair HTTP/1.1\r\nHost: " + host
            + "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(payload.size()) + "\r\n"
            + headers + "\r\n" + payload);
    };
    assert(get("/api/pair").find("405 Response") != std::string::npos);
    assert(pair(R"({"code":4281})").find("400 Response") != std::string::npos);
    assert(pair(R"({"code":"4281"})").find("400 Response") != std::string::npos);
    assert(pair(R"({"code":"004281"})", "Origin: http://evil.example\r\n").find("403 Response") != std::string::npos);
    const auto paired = pair(R"({"code":"004281"})", "Origin: http://" + host + "\r\n");
    assert(paired.find("200 Response") != std::string::npos && paired.find(token) != std::string::npos);
    assert(get("/api/state", "Authorization: Bearer " + code + "\r\n").find("401 Response") != std::string::npos);
    for (int tries = 0; tries < 4; ++tries)
        assert(pair(R"({"code":"004280"})").find("401 Response") != std::string::npos);
    assert(pair(R"({"code":"004280"})").find("429 Response") != std::string::npos);
    assert(pair(R"({"code":"004281"})").find("429 Response") != std::string::npos);
    const auto auth = "Authorization: Bearer " + token + "\r\n";
    const auto state = get("/api/state", auth);
    assert(state.find("Test track") != std::string::npos && state.find("Content-Security-Policy") != std::string::npos);
    assert(get("/api/state", auth, "Origin: http://evil.example\r\n").find("401 Response") != std::string::npos);
    auto favorites = std::make_shared<RemoteFavoritePages>();
    favorites->path = "/api/favorites/1/";
    favorites->pages = {"[]", "[{\"id\":\"last-track\"}]"};
    server.publish("{}", favorites);
    assert(get(favorites->path + "1").find("401 Response") != std::string::npos);
    assert(get(favorites->path + "1", auth).find("last-track") != std::string::npos);
    assert(get(favorites->path + "2", auth).find("404 Response") != std::string::npos);
    auto lyrics = std::make_shared<RemoteDocument>(RemoteDocument{"/api/lyrics/1", R"(["First line"])"});
    auto queue = std::make_shared<RemoteDocument>(RemoteDocument{"/api/queue/7", R"([{"id":"song-1"}])"});
    auto result = std::make_shared<RemoteDocument>(RemoteDocument{"/api/result/search-1", R"({"songs":[{"id":"result-track"}]})"});
    auto artwork = std::make_shared<RemoteDocument>(RemoteDocument{"/api/art/1", std::string("fake\0image", 10), "image/png"});
    server.publish("{}", favorites, lyrics, queue, artwork, {}, {result});
    assert(get(lyrics->path).find("401 Response") != std::string::npos);
    assert(get(lyrics->path, auth).find("First line") != std::string::npos);
    assert(get("/api/lyrics/2", auth).find("404 Response") != std::string::npos);
    assert(get(queue->path).find("401 Response") != std::string::npos);
    assert(get(queue->path, auth).find("song-1") != std::string::npos);
    assert(get(result->path).find("401 Response") != std::string::npos);
    assert(get(result->path, auth).find("result-track") != std::string::npos);
    assert(get(artwork->path).find("401 Response") != std::string::npos);
    const auto image = get(artwork->path, auth);
    assert(image.find("Content-Type: image/png") != std::string::npos && image.find(artwork->body) != std::string::npos);
    server.publish("{}");
    assert(get(result->path, auth).find("404 Response") != std::string::npos);
    assert(get(favorites->path + "1", auth).find("404 Response") != std::string::npos);
    assert(get(lyrics->path, auth).find("404 Response") != std::string::npos);
    auto post = [&](const std::string& payload) {
        return sendRequest(server.port(), "POST /api/command HTTP/1.1\r\nHost: " + host + "\r\n" + auth + "Content-Type: application/json\r\nContent-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload);
    };
    assert(post(R"({"action":"next"})").find("202 Response") != std::string::npos);
    auto command = server.take(); assert(command && command->action == "next");
    for (int i = 0; i < 16; ++i) assert(post(R"({"action":"toggle"})").find("202 Response") != std::string::npos);
    assert(post(R"({"action":"toggle"})").find("429 Response") != std::string::npos);
    server.stop(); assert(!server.running());
    std::cout << "Remote protocol, authorization, server and queue checks passed\n";
}
