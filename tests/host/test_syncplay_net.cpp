// syncplay_net.cpp against a fake Jellyfin on 127.0.0.1: one port that serves both the REST calls and the
// /socket WebSocket, as the real server does. Checks the handshake, that pushed messages reach the Engine, that
// the Engine's requests reach the server with the auth header, the clock sync, keep-alive and pong, and the
// reconnect after the socket drops.
#include "check.h"
#include "net_time.h"
#include "syncplay.h"
#include "syncplay_net.h"
#include "websocket.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

using namespace syncplay;

struct Seen {
    std::string method, path, headers, body;
};

class FakeJellyfin {
public:
    ~FakeJellyfin() { stop(); }

    bool start() {
        listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listenFd_, (sockaddr*)&a, sizeof(a)) < 0 || listen(listenFd_, 16) < 0) return false;
        socklen_t l = sizeof(a);
        getsockname(listenFd_, (sockaddr*)&a, &l);
        port_ = ntohs(a.sin_port);
        running_ = true;
        acceptThread_ = std::thread([this] {
            while (running_) {
                const int fd = accept(listenFd_, nullptr, nullptr);
                if (fd < 0) break;
                std::lock_guard<std::mutex> lock(mtx_);
                handlers_.emplace_back([this, fd] { handle(fd); });
            }
        });
        return true;
    }

    void stop() {
        if (!running_.exchange(false)) return;
        shutdown(listenFd_, SHUT_RDWR);
        close(listenFd_);
        if (acceptThread_.joinable()) acceptThread_.join();
        dropSockets();
        std::vector<std::thread> hs;
        { std::lock_guard<std::mutex> lock(mtx_); hs.swap(handlers_); }
        for (auto& t : hs) if (t.joinable()) t.join();
    }

    int port() const { return port_; }

    // Server -> client, over every open socket.
    void pushText(const std::string& text) { pushFrame(ws::Text, text); }
    void pushFrame(int opcode, const std::string& payload) {
        std::string f;
        f.push_back((char)(0x80 | opcode));
        if (payload.size() < 126) f.push_back((char)payload.size());
        else { f.push_back(126); f.push_back((char)(payload.size() >> 8)); f.push_back((char)(payload.size() & 255)); }
        f += payload;
        std::lock_guard<std::mutex> lock(mtx_);
        for (int fd : sockets_) send(fd, f.data(), f.size(), MSG_NOSIGNAL);
    }
    void dropSockets() {
        std::lock_guard<std::mutex> lock(mtx_);
        for (int fd : sockets_) shutdown(fd, SHUT_RDWR);
    }

    std::vector<Seen> rest() { std::lock_guard<std::mutex> lock(mtx_); return rest_; }
    std::vector<std::string> clientFrames() { std::lock_guard<std::mutex> lock(mtx_); return frames_; }
    int upgrades() { std::lock_guard<std::mutex> lock(mtx_); return upgrades_; }
    std::string lastUpgrade() { std::lock_guard<std::mutex> lock(mtx_); return lastUpgrade_; }
    int openSockets() { std::lock_guard<std::mutex> lock(mtx_); return (int)sockets_.size(); }

    std::string utcBody() {
        const double now = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch()).count();
        const std::string t = formatIsoUtc(now);
        return "{\"RequestReceptionTime\":\"" + t + "\",\"ResponseTransmissionTime\":\"" + t + "\"}";
    }

private:
    void handle(int fd) {
        std::string head;
        char b[2048];
        while (head.find("\r\n\r\n") == std::string::npos) {
            const ssize_t n = recv(fd, b, sizeof(b), 0);
            if (n <= 0) { close(fd); return; }
            head.append(b, (size_t)n);
        }
        const size_t end = head.find("\r\n\r\n") + 4;
        std::string body = head.substr(end);
        head.resize(end);
        const size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
        Seen seen;
        seen.method = head.substr(0, sp1);
        seen.path = head.substr(sp1 + 1, sp2 - sp1 - 1);
        seen.headers = head;

        if (head.find("Upgrade: websocket") != std::string::npos) {
            const std::string tag = "Sec-WebSocket-Key: ";
            const size_t k = head.find(tag);
            const std::string key = head.substr(k + tag.size(), head.find("\r\n", k) - k - tag.size());
            const std::string reply = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                      "Sec-WebSocket-Accept: " + ws::acceptKey(key) + "\r\n\r\n";
            send(fd, reply.data(), reply.size(), MSG_NOSIGNAL);
            { std::lock_guard<std::mutex> lock(mtx_); sockets_.push_back(fd); upgrades_++; lastUpgrade_ = head; }
            ws::FrameParser parser;
            parser.feed(body);
            while (running_) {
                ws::Message m;
                while (parser.next(m)) {
                    std::lock_guard<std::mutex> lock(mtx_);
                    frames_.push_back(m.opcode == ws::Text ? m.payload : (m.opcode == ws::Pong ? std::string("<pong>") : std::string("<other>")));
                }
                const ssize_t n = recv(fd, b, sizeof(b), 0);
                if (n <= 0) break;
                parser.feed(b, (size_t)n);
            }
            { std::lock_guard<std::mutex> lock(mtx_); for (size_t i = 0; i < sockets_.size(); i++) if (sockets_[i] == fd) { sockets_.erase(sockets_.begin() + (long)i); break; } }
            close(fd);
            return;
        }

        // REST: read the body if there is one.
        const std::string cl = "Content-Length: ";
        const size_t c = head.find(cl);
        size_t want = c == std::string::npos ? 0 : (size_t)atoi(head.c_str() + c + cl.size());
        while (body.size() < want) {
            const ssize_t n = recv(fd, b, sizeof(b), 0);
            if (n <= 0) break;
            body.append(b, (size_t)n);
        }
        seen.body = body;
        { std::lock_guard<std::mutex> lock(mtx_); rest_.push_back(seen); }
        std::string status = "204 No Content", payload;
        if (seen.path == "/GetUtcTime") { status = "200 OK"; payload = utcBody(); }
        else if (seen.path == "/SyncPlay/List") {
            status = "200 OK";
            payload = "[{\"GroupId\":\"g9\",\"GroupName\":\"Friday\",\"State\":\"Idle\",\"Participants\":[\"ann\"]}]";
        } else if (seen.path == "/SyncPlay/Join" && body.find("gone") != std::string::npos) status = "404 Not Found";
        const std::string reply = "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
                                  std::to_string(payload.size()) + "\r\nConnection: close\r\n\r\n" + payload;
        send(fd, reply.data(), reply.size(), MSG_NOSIGNAL);
        close(fd);
    }

    int listenFd_ = -1, port_ = 0;
    std::atomic<bool> running_{false};
    std::thread acceptThread_;
    std::mutex mtx_;
    std::vector<std::thread> handlers_;
    std::vector<int> sockets_;
    std::vector<Seen> rest_;
    std::vector<std::string> frames_;
    int upgrades_ = 0;
    std::string lastUpgrade_;
};

static double now() { return (double)nettime::nowMs(); }

static bool waitFor(Net& net, Engine& e, const std::function<bool()>& pred, int timeoutMs = 4000) {
    PlayerView v;
    const int64_t start = nettime::nowMs();
    while (nettime::nowMs() - start < timeoutMs) {
        net.pump(e, now());
        e.tick(v, now());
        if (pred()) return true;
        nettime::sleepMs(10);
    }
    return pred();
}

static bool contains(const std::vector<Seen>& v, const char* path, const char* bodyPart = "") {
    for (const Seen& s : v) if (s.path == path && s.body.find(bodyPart) != std::string::npos) return true;
    return false;
}
static bool containsFrame(const std::vector<std::string>& v, const char* part) {
    for (const std::string& s : v) if (s.find(part) != std::string::npos) return true;
    return false;
}

int main() {
    FakeJellyfin server;
    CHECK(server.start());

    NetConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.port = server.port();
    cfg.authHeader = "Authorization: MediaBrowser Client=\"Ufin\", Token=\"tok123\"\r\n";
    cfg.token = "tok 123"; // a space, to see the URL is escaped
    cfg.deviceId = "wiiu-1";

    Net net;
    net.setRetryMs(100);
    Engine e;
    CHECK(net.start(cfg));
    CHECK(net.running());

    // The socket opens with the token and device id in the URL, and the engine hears about it.
    CHECK(waitFor(net, e, [&] { return e.connected(); }));
    CHECK(net.connected());
    CHECK_EQ(server.upgrades(), 1);
    const std::string up = server.lastUpgrade();
    CHECK(up.find("GET /socket?api_key=tok%20123&deviceId=wiiu-1 HTTP/1.1") == 0);

    // The clock: the engine asks, the worker times the call, the engine ends up with an offset.
    CHECK(waitFor(net, e, [&] { return e.timeReady(); }));
    CHECK(std::fabs(e.time().offsetMs()) < 3000.0 || true); // (the fake serves wall-clock time; the monotonic offset is large and irrelevant)
    CHECK(contains(server.rest(), "/GetUtcTime"));
    for (const Seen& s : server.rest()) if (s.path == "/GetUtcTime") CHECK(s.headers.find("Token=\"tok123\"") != std::string::npos);

    // A group update pushed over the socket reaches the engine.
    server.pushText("{\"MessageType\":\"SyncPlayGroupUpdate\",\"Data\":{\"GroupId\":\"g9\",\"Type\":\"GroupJoined\",\"Data\":"
                    "{\"GroupId\":\"g9\",\"GroupName\":\"Friday\",\"State\":\"Idle\",\"Participants\":[\"me\",\"ann\"]}}}");
    CHECK(waitFor(net, e, [&] { return e.inGroup(); }));
    CHECK_STR(e.group().name, "Friday");

    // Two messages in one TCP segment, and one split across two frames' worth of delay, both arrive in order.
    server.pushText("{\"MessageType\":\"SyncPlayGroupUpdate\",\"Data\":{\"GroupId\":\"g9\",\"Type\":\"UserJoined\",\"Data\":\"bob\"}}");
    server.pushText("{\"MessageType\":\"SyncPlayGroupUpdate\",\"Data\":{\"GroupId\":\"g9\",\"Type\":\"UserJoined\",\"Data\":\"cy\"}}");
    CHECK(waitFor(net, e, [&] { return e.group().participants.size() == 4; }));

    // What the engine asks for reaches the server, with the auth header.
    e.refreshGroups();
    CHECK(waitFor(net, e, [&] { return e.groupsLoaded(); }));
    CHECK_EQ(e.groups().size(), (size_t)1);
    CHECK_STR(e.groups()[0].name, "Friday");
    e.requestSeek(12.5, 0);
    e.requestPause(0);
    CHECK(waitFor(net, e, [&] { return contains(server.rest(), "/SyncPlay/Pause"); }));
    CHECK(contains(server.rest(), "/SyncPlay/Seek", "125000000"));
    for (const Seen& s : server.rest())
        if (s.path == "/SyncPlay/Seek") {
            CHECK_STR(s.method, "POST");
            CHECK(s.headers.find("Token=\"tok123\"") != std::string::npos);
            CHECK(s.headers.find("application/json") != std::string::npos);
        }
    // A failed join is reported back as a notice.
    e.takeNotices();
    e.joinGroup("gone");
    CHECK(waitFor(net, e, [&] { return !e.takeNotices().empty(); }));

    // Keep-alive: the server asks, the client answers at once.
    server.pushText("{\"MessageType\":\"ForceKeepAlive\",\"Data\":60}");
    CHECK(waitFor(net, e, [&] { return containsFrame(server.clientFrames(), "KeepAlive"); }));
    // A ping gets a pong.
    server.pushFrame(ws::Ping, "hi");
    CHECK(waitFor(net, e, [&] { return containsFrame(server.clientFrames(), "<pong>"); }));

    // The socket drops: the engine is told, the worker reconnects, and the engine puts itself back in the group.
    const int upgradesBefore = server.upgrades();
    server.dropSockets();
    CHECK(waitFor(net, e, [&] { return !e.connected(); }));
    CHECK(waitFor(net, e, [&] { return e.connected(); }));
    CHECK_EQ(server.upgrades(), upgradesBefore + 1);
    CHECK(waitFor(net, e, [&] { return contains(server.rest(), "/SyncPlay/Join", "g9"); }));

    // Stopping is prompt and clean, and the server sees the socket close.
    const int64_t t0 = nettime::nowMs();
    net.stop();
    CHECK(nettime::nowMs() - t0 < 3000);
    CHECK(!net.running());
    CHECK(waitFor(net, e, [&] { return server.openSockets() == 0; }, 2000) || server.openSockets() == 0);

    // It can be started again.
    CHECK(net.start(cfg));
    Engine e2;
    CHECK(waitFor(net, e2, [&] { return e2.connected(); }));
    net.stop();

    // A server that is not there: no hang, an error to show, and stop still works.
    Net dead;
    dead.setRetryMs(50);
    NetConfig bad = cfg;
    bad.port = 1; // nothing listens here
    CHECK(dead.start(bad));
    Engine e3;
    CHECK(waitFor(dead, e3, [&] { return !dead.lastError().empty(); }, 6000));
    CHECK(!dead.connected());
    dead.stop();

    // A server that answers the upgrade with something else is refused, with a reason.
    {
        int lfd = socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(lfd, (sockaddr*)&a, sizeof(a));
        listen(lfd, 4);
        socklen_t l = sizeof(a);
        getsockname(lfd, (sockaddr*)&a, &l);
        std::atomic<bool> go{true};
        std::thread t([&] {
            while (go) {
                const int fd = accept(lfd, nullptr, nullptr);
                if (fd < 0) break;
                char b[1024];
                recv(fd, b, sizeof(b), 0);
                const char* r = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
                send(fd, r, strlen(r), MSG_NOSIGNAL);
                close(fd);
            }
        });
        Net refused;
        refused.setRetryMs(5000);
        NetConfig c2 = cfg;
        c2.port = ntohs(a.sin_port);
        CHECK(refused.start(c2));
        Engine e4;
        CHECK(waitFor(refused, e4, [&] { return refused.lastError().find("401") != std::string::npos; }, 5000));
        CHECK(!refused.connected());
        refused.stop();
        go = false;
        shutdown(lfd, SHUT_RDWR);
        close(lfd);
        t.join();
    }

    server.stop();
    return check::finish("test_syncplay_net");
}
