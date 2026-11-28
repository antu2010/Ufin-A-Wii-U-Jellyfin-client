// syncplay_net.h -- the network side of SyncPlay: one worker thread that keeps Jellyfin's /socket WebSocket
// open (the server pushes group commands over it) and makes the REST calls the Engine asks for, so the main
// thread never waits on the network. It moves bytes and nothing else: what a message means is the Engine's
// business (syncplay.h), and the framing is websocket.h.
//
// Threading: the worker is a coreinit OS thread on the console (std::thread froze Cemu, see net_time.h and the
// update check in main.cpp) and a std::thread on a PC (the host tests). The two sides share one mutex-guarded
// pair of queues and nothing else.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>

#if defined(__WIIU__)
#include <coreinit/thread.h>
#else
#include <thread>
#endif

#include "syncplay.h"

namespace syncplay {

struct NetConfig {
    std::string host;
    int port = 0;
    std::string authHeader; // "Authorization: MediaBrowser ...\r\n", as JellyfinClient builds it
    std::string token;      // for the socket URL's api_key
    std::string deviceId;
};

class Net {
public:
    Net() = default;
    ~Net() { stop(); }
    Net(const Net&) = delete;
    Net& operator=(const Net&) = delete;

    // Starts the worker (connects the socket in the background). False if the thread could not be created.
    bool start(const NetConfig& config);
    // Stops it and waits for it to finish -- up to one HTTP request's timeout if it is in the middle of one.
    void stop();
    bool running() const { return running_.load(); }
    // The socket is up right now.
    bool connected() const { return connected_.load(); }

    // Main thread, once a frame: hands everything that arrived to `engine`, and sends what the engine wants sent.
    void pump(Engine& engine, double nowMs);

    // Queues one REST call for the worker.
    void send(const Request& r);

    // Why the socket is down, in words, "" when it is up or was never tried.
    std::string lastError() const;

    // Tests only: how long the worker waits before connecting again after a failure.
    void setRetryMs(int ms) { retryMs_ = ms; }

private:
    struct Inbound {
        enum class Kind { Connection, Message, Rest, Time } kind = Kind::Message;
        bool up = false;
        std::string tag, text;
        int status = 0;
        double t0 = 0.0, t3 = 0.0;
    };

    void workerMain();
    void post(Inbound in);
    static void entry(Net* self);
#if defined(__WIIU__)
    static int osEntry(int, const char** argv);
#endif

    NetConfig config_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> connected_{false};
    int retryMs_ = 4000;

    mutable std::mutex mutex_;
    std::deque<Inbound> inbound_;
    std::deque<Request> outbound_;
    std::string lastError_;

#if defined(__WIIU__)
    OSThread thread_;
    alignas(16) uint8_t stack_[192 * 1024]; // the TLS handshake wants a roomy stack (same as the update worker)
    bool threadStarted_ = false;
#else
    std::thread thread_;
#endif
};

} // namespace syncplay
