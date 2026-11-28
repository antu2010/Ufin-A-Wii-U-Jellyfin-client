#include "syncplay_net.h"

#include "http_client.h"
#include "net_conn.h"
#include "net_time.h"
#include "websocket.h"

#include <cstdio>
#include <cstring>
#include <memory>

#if defined(__WIIU__)
#include <coreinit/debug.h>
#define NET_LOG(...) OSReport(__VA_ARGS__)
#else
#define NET_LOG(...) ((void)0)
#endif

namespace syncplay {

// How often we tell the server the socket is alive, and the longest we wait for the socket to say something
// before looking at the request queue again (the worker polls; it never blocks on the socket).
static const int kKeepAliveMs = 25000;
static const int kIdleSleepMs = 15;

// A small non-cryptographic generator for the handshake key and the frame masks. A WebSocket mask only exists
// so a misbehaving proxy cannot be tricked into caching a frame; it needs to vary, not to be secret.
static uint32_t nextRandom() {
    static uint32_t s = 0x9E3779B9u;
    s ^= (uint32_t)nettime::nowMs() * 2654435761u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static std::string percentEncode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

// ---- thread plumbing ---------------------------------------------------------------------------------------

void Net::entry(Net* self) { self->workerMain(); }

#if defined(__WIIU__)
int Net::osEntry(int, const char** argv) {
    entry((Net*)argv);
    return 0;
}
#endif

bool Net::start(const NetConfig& config) {
    stop();
    config_ = config;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        inbound_.clear();
        outbound_.clear();
        lastError_.clear();
    }
    stopRequested_ = false;
    connected_ = false;
#if defined(__WIIU__)
    if (!OSCreateThread(&thread_, osEntry, 0, (char*)this, stack_ + sizeof(stack_), (uint32_t)sizeof(stack_), 20,
                        OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        NET_LOG("Ufin: SyncPlay: could not create the network thread\n");
        return false;
    }
    threadStarted_ = true;
    running_ = true;
    OSResumeThread(&thread_);
#else
    running_ = true;
    thread_ = std::thread([this] { entry(this); });
#endif
    return true;
}

void Net::stop() {
    if (!running_.load()) return;
    stopRequested_ = true;
#if defined(__WIIU__)
    if (threadStarted_) {
        int result = 0;
        OSJoinThread(&thread_, &result);
        threadStarted_ = false;
    }
#else
    if (thread_.joinable()) thread_.join();
#endif
    running_ = false;
    connected_ = false;
}

void Net::post(Inbound in) {
    std::lock_guard<std::mutex> lock(mutex_);
    inbound_.push_back(std::move(in));
}

void Net::send(const Request& r) {
    std::lock_guard<std::mutex> lock(mutex_);
    outbound_.push_back(r);
}

std::string Net::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastError_;
}

void Net::pump(Engine& engine, double nowMs) {
    std::deque<Inbound> got;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        got.swap(inbound_);
    }
    for (Inbound& in : got) {
        switch (in.kind) {
            case Inbound::Kind::Connection: engine.onConnection(in.up, nowMs); break;
            case Inbound::Kind::Message: engine.onSocketMessage(in.text, nowMs); break;
            case Inbound::Kind::Rest: engine.onRestDone(in.tag, in.status, in.text, nowMs); break;
            case Inbound::Kind::Time: engine.onUtcTime(in.text, in.t0, in.t3); break;
        }
    }
    for (const Request& r : engine.takeRequests()) send(r);
}

// ---- the worker --------------------------------------------------------------------------------------------

// Everything the worker holds for one open socket.
namespace {
struct Socket {
    net::Conn conn;
    ws::FrameParser parser;
    int64_t lastKeepAliveMs = 0;
};
} // namespace

static bool sendFrame(net::Conn& conn, int opcode, const std::string& payload) {
    unsigned char mask[4];
    const uint32_t r = nextRandom();
    std::memcpy(mask, &r, 4);
    const std::string frame = ws::encodeFrame(opcode, payload, mask);
    return conn.sendAll(frame.data(), frame.size());
}

void Net::workerMain() {
    std::unique_ptr<Socket> sock;
    int64_t nextAttemptMs = 0;
    bool announcedUp = false;

    auto dropSocket = [&](const std::string& why) {
        if (sock) sock->conn.close();
        sock.reset();
        connected_ = false;
        if (announcedUp) {
            Inbound in;
            in.kind = Inbound::Kind::Connection;
            in.up = false;
            post(std::move(in));
            announcedUp = false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lastError_ = why;
        }
        nextAttemptMs = nettime::nowMs() + retryMs_;
        NET_LOG("Ufin: SyncPlay: socket down: %s\n", why.c_str());
    };

    while (!stopRequested_.load()) {
        const int64_t now = nettime::nowMs();
        bool didWork = false;

        // 1. (Re)connect the socket.
        if (!sock && now >= nextAttemptMs) {
            std::unique_ptr<Socket> fresh(new Socket());
            std::string err;
            if (fresh->conn.open(config_.host, config_.port, 10, err)) {
                unsigned char rnd[16];
                for (int i = 0; i < 16; i += 4) {
                    const uint32_t r = nextRandom();
                    std::memcpy(rnd + i, &r, 4);
                }
                const std::string key = ws::makeKey(rnd);
                const std::string path = "/socket?api_key=" + percentEncode(config_.token) + "&deviceId=" + percentEncode(config_.deviceId);
                const std::string request = ws::buildRequest(config_.host, config_.port, path, key);
                std::string head;
                bool ok = fresh->conn.sendAll(request.data(), request.size());
                if (!ok) err = "could not send the request";
                while (ok && ws::responseHeadLength(head) == 0 && head.size() < 8192) {
                    char buf[1024];
                    const int n = fresh->conn.recv(buf, sizeof(buf), 10);
                    if (n <= 0) { ok = false; err = "no answer from the server"; break; }
                    head.append(buf, (size_t)n);
                }
                if (ok) {
                    const size_t len = ws::responseHeadLength(head);
                    if (len == 0) { ok = false; err = "the server's answer was too long"; }
                    else if (ws::checkResponse(head.substr(0, len), key, err)) fresh->parser.feed(head.substr(len)); // frames that came with it
                    else ok = false;
                }
                if (ok) {
                    fresh->lastKeepAliveMs = nettime::nowMs();
                    sock = std::move(fresh);
                    connected_ = true;
                    announcedUp = true;
                    Inbound in;
                    in.kind = Inbound::Kind::Connection;
                    in.up = true;
                    post(std::move(in));
                    NET_LOG("Ufin: SyncPlay: socket open\n");
                } else {
                    fresh->conn.close();
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        lastError_ = err;
                    }
                    nextAttemptMs = nettime::nowMs() + retryMs_;
                }
            } else {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    lastError_ = err;
                }
                nextAttemptMs = nettime::nowMs() + retryMs_;
            }
            didWork = true;
        }

        // 2. One REST request at a time (a slow one only delays the next, never the main thread).
        Request req;
        bool haveReq = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!outbound_.empty()) {
                req = outbound_.front();
                outbound_.pop_front();
                haveReq = true;
            }
        }
        if (haveReq) {
            didWork = true;
            const double t0 = (double)nettime::nowMs();
            HttpResponse resp;
            if (req.method == "GET") resp = http_get(config_.host, config_.port, req.path, config_.authHeader);
            else resp = http_post(config_.host, config_.port, req.path, req.body, "application/json", config_.authHeader);
            const double t3 = (double)nettime::nowMs();
            Inbound in;
            if (req.tag == "time") {
                in.kind = Inbound::Kind::Time;
                in.text = resp.success ? resp.body : std::string();
                in.t0 = t0;
                in.t3 = t3;
            } else {
                in.kind = Inbound::Kind::Rest;
                in.tag = req.tag;
                in.status = resp.status_code;
                in.text = resp.body;
            }
            post(std::move(in));
        }

        // 3. The socket: read what is there, answer pings, keep it alive.
        if (sock) {
            bool failed = false;
            std::string why;
            while (!failed && sock->conn.waitReadable(0)) {
                char buf[4096];
                const int n = sock->conn.recv(buf, sizeof(buf), 1);
                if (n > 0) {
                    sock->parser.feed(buf, (size_t)n);
                    didWork = true;
                } else if (n == net::Conn::Closed) {
                    failed = true;
                    why = "the server closed the connection";
                } else if (n != net::Conn::TimedOut) {
                    failed = true;
                    why = "the connection failed";
                }
                if (n <= 0) break;
            }
            ws::Message m;
            while (!failed && sock->parser.next(m)) {
                didWork = true;
                if (m.opcode == ws::Ping) {
                    sendFrame(sock->conn, ws::Pong, m.payload);
                } else if (m.opcode == ws::Close) {
                    sendFrame(sock->conn, ws::Close, std::string());
                    failed = true;
                    why = "the server closed the connection";
                } else if (m.opcode == ws::Text) {
                    if (m.payload.find("ForceKeepAlive") != std::string::npos) {
                        sendFrame(sock->conn, ws::Text, "{\"MessageType\":\"KeepAlive\"}");
                        sock->lastKeepAliveMs = nettime::nowMs();
                    }
                    Inbound in;
                    in.kind = Inbound::Kind::Message;
                    in.text = std::move(m.payload);
                    post(std::move(in));
                }
            }
            if (!failed && sock->parser.failed()) {
                failed = true;
                why = sock->parser.error();
            }
            if (!failed && nettime::nowMs() - sock->lastKeepAliveMs >= kKeepAliveMs) {
                if (!sendFrame(sock->conn, ws::Text, "{\"MessageType\":\"KeepAlive\"}")) {
                    failed = true;
                    why = "could not write to the connection";
                }
                sock->lastKeepAliveMs = nettime::nowMs();
            }
            if (failed) dropSocket(why);
        }

        if (!didWork) nettime::sleepMs(kIdleSleepMs);
    }

    if (sock) {
        sendFrame(sock->conn, ws::Close, std::string("\x03\xE8", 2)); // 1000: going away normally
        sock->conn.close();
    }
    connected_ = false;
}

} // namespace syncplay
