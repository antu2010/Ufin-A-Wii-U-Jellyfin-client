// syncplay.h -- SyncPlay ("watch together"): the protocol and the group state machine, with no sockets,
// threads, GX2 or Jellyfin client in it (same split as chapters.h / seek.h), so every rule below is tested on
// the host by feeding it the JSON the server would send. syncplay_net.* moves the bytes; main.cpp connects
// the Engine's player actions to the real Player.
//
// How SyncPlay works, as far as this file relies on it (Jellyfin's /SyncPlay API):
//   * Every member of a group watches the same play queue. Whoever presses play / pause / seek / next sends
//     that as a request (POST /SyncPlay/...); the server does not do it for them, it decides when the whole
//     group does it and pushes a SyncPlayCommand over the WebSocket: "at server time When, be at PositionTicks,
//     and Pause / Unpause" -- or "Seek" right now.
//   * A client that cannot keep up (still loading, rebuffering) says so (Buffering). The group then waits, and
//     the server sends the next Unpause only when every member has said Ready again. A slow Wii U therefore
//     holds the group briefly instead of falling behind -- which matters, because Ufin cannot change playback
//     speed to catch up and a seek restarts the transcode.
//   * Clients and server do not share a clock. The client estimates the offset with GET /GetUtcTime (the NTP
//     way: the sample with the shortest round trip is the most trustworthy) and turns "server time When" into
//     "local time" with it.
//
// Everything here uses one clock for "now": `nowMs`, local monotonic milliseconds (nettime::nowMs() on the
// console). The Engine is single-threaded: syncplay_net.cpp hands it whatever arrived on its worker thread,
// and main.cpp calls it from the main thread only.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

struct cJSON;

namespace syncplay {

// ---- time ------------------------------------------------------------------------------------------------

// "2026-11-16T19:19:00.1234567Z" (also without the fraction, or with a +hh:mm offset) -> milliseconds since the
// Unix epoch. false for anything else. The server writes 7 fractional digits; only the first 3 matter here.
bool parseIsoUtc(const std::string& text, double& epochMs);
// The format the server accepts back: "2026-11-16T19:19:00.123Z".
std::string formatIsoUtc(double epochMs);

// Server clock minus local clock, estimated from /GetUtcTime round trips.
class TimeSync {
public:
    // t0 = local time the request left, t3 = local time the answer arrived, t1 / t2 = server time it was
    // received / answered (epoch ms). Rejects samples that cannot be real (negative or huge round trips).
    void addSample(double t0, double t1, double t2, double t3);
    bool ready() const { return count_ > 0; }
    int samples() const { return count_; }
    double offsetMs() const; // 0 until ready()
    double rttMs() const;
    double serverNow(double localMs) const { return localMs + offsetMs(); }
    double toLocal(double serverMs) const { return serverMs - offsetMs(); }

private:
    static const int kKeep = 8;
    struct Sample { double offset; double rtt; };
    Sample s_[kKeep];
    int count_ = 0; // how many are stored (<= kKeep)
    int next_ = 0;  // where the next one goes (a ring)
    int best() const;
};

// ---- what the server tells us ----------------------------------------------------------------------------

enum class GroupState { Idle, Waiting, Paused, Playing };
const char* stateName(GroupState s);
GroupState parseState(const std::string& text); // unknown -> Idle

struct GroupInfo {
    std::string id;
    std::string name;
    GroupState state = GroupState::Idle;
    std::vector<std::string> participants; // user names
};

// GET /SyncPlay/List. false if the body is not a JSON array.
bool parseGroupList(const std::string& json, std::vector<GroupInfo>& out);

struct QueueEntry {
    std::string itemId;         // the library item
    std::string playlistItemId; // this entry of the queue (the same item twice has two)
};

struct PlayQueue {
    std::vector<QueueEntry> entries;
    int playingIndex = -1;           // -1 = nothing is current
    int64_t startPositionTicks = 0;  // where the current item starts (100 ns ticks)
    bool isPlaying = false;          // the group is playing (as opposed to paused) as the queue was set
    std::string shuffle = "Sorted";  // "Sorted" | "Shuffle"
    std::string repeat = "RepeatNone"; // "RepeatNone" | "RepeatAll" | "RepeatOne"
    std::string reason;              // why the server sent it (NewPlaylist, NextItem, ...)

    const QueueEntry* current() const {
        return (playingIndex >= 0 && (size_t)playingIndex < entries.size()) ? &entries[(size_t)playingIndex] : nullptr;
    }
};

// ---- what the Engine asks for ---------------------------------------------------------------------------

// A request for syncplay_net to make. `tag` says what it is for, so its answer can be matched (list, join,
// create, ...); "time" is the /GetUtcTime request, which the net layer times and reports through onUtcTime.
struct Request {
    std::string tag;
    std::string method; // "GET" | "POST"
    std::string path;   // "/SyncPlay/Ready"
    std::string body;   // JSON, "" for none
};

// What main.cpp should do to its Player.
struct PlayerAction {
    enum class Kind {
        Load,   // start this queue entry (itemId, seconds = where), held at the start until Resume
        Resume, // start / continue playing now
        Pause,  // hold now
        Seek,   // restart the stream at `seconds` (and hold there)
        Stop,   // leave the video: the group has nothing playing any more (or we left it)
    };
    Kind kind = Kind::Stop;
    std::string itemId;
    std::string playlistItemId;
    double seconds = 0.0;
};

// What main.cpp knows about its Player, handed in every frame.
struct PlayerView {
    bool watching = false;  // a Player is running for the group's current entry
    bool ready = false;     // that Player finished its startup / rebuffer (it can be resumed and has a position)
    bool paused = false;    // it is held now
    double positionSeconds = 0.0;
};

struct Settings {
    bool ignoreWait = false;        // "do not hold the group for me" (also forced on while we are not watching)
    double driftSeekSeconds = 0.0;  // 0 = never correct drift; otherwise restart the stream when this far off
    double leadMs = 0.0;            // resume this long before the server's time (compensates a slow output)
};

class Engine {
public:
    static constexpr double kResyncSeconds = 2.0;       // closer than this to the group: just start, no seek
    static constexpr double kDriftCooldownMs = 30000.0; // at most one drift correction per this long
    static constexpr double kPingEveryMs = 10000.0;
    static constexpr double kTimeSyncEveryMs = 60000.0;

    void configure(const Settings& s) { settings_ = s; }
    const Settings& settings() const { return settings_; }

    // ---- state, for the UI ----
    bool inGroup() const { return inGroup_; }
    const GroupInfo& group() const { return group_; }
    const std::vector<GroupInfo>& groups() const { return groups_; }
    bool groupsLoaded() const { return groupsLoaded_; }
    bool groupsLoading() const { return listPending_; }
    GroupState state() const { return state_; }
    const PlayQueue& queue() const { return queue_; }
    bool timeReady() const { return time_.ready(); }
    const TimeSync& time() const { return time_; }
    bool connected() const { return connected_; }
    // The group has a current entry (so "Rejoin the video" makes sense).
    bool wantsPlayback() const { return inGroup_ && queue_.current() != nullptr; }
    // Short line for a status row / the HUD: "Playing", "Waiting for everyone", ...
    std::string statusText() const;
    // The queue entry the player should be on (nullptr = none).
    const QueueEntry* currentEntry() const { return inGroup_ ? queue_.current() : nullptr; }
    const std::string& loadedPlaylistItemId() const { return loadedId_; }

    // ---- from the net layer ----
    void onConnection(bool up, double nowMs);
    void onSocketMessage(const std::string& json, double nowMs);
    void onRestDone(const std::string& tag, int status, const std::string& body, double nowMs);
    // The /GetUtcTime answer. t0 / t3: local times the request left / the answer arrived.
    void onUtcTime(const std::string& body, double t0, double t3);

    // ---- what the user asks for ----
    void refreshGroups();
    void createGroup(const std::string& name);
    void joinGroup(const std::string& groupId);
    void leaveGroup();
    // Plays these library items together, starting with entry `index` at `startSeconds`.
    void startQueue(const std::vector<std::string>& itemIds, int index, double startSeconds, double nowMs);
    void queueItems(const std::vector<std::string>& itemIds, bool next); // add to the end / right after the current one
    void requestPause(double nowMs);
    void requestUnpause(double nowMs);
    void requestSeek(double seconds, double nowMs);
    void requestNext();
    void requestPrevious();
    void requestSetItem(const std::string& playlistItemId);
    void requestStop();
    void requestRepeat(const std::string& mode);
    void requestShuffle(bool on);
    // Pause / play, whichever the group is not doing now.
    void requestTogglePause(double nowMs);
    // Go back to the video the group is on (after leaving the player with B), at the group's position.
    void rejoinCurrent(double nowMs);

    // ---- from the Player ----
    // The Player finished its startup (or a rebuffer): tell the group, which can then start together.
    void playerReady(const PlayerView& v, double nowMs);
    // The Player ran dry and is rebuffering: the group should wait for us.
    void playerBuffering(const PlayerView& v, double nowMs);
    // The Player restarts the stream on its own account (track / quality change): the next ready is not news to the group.
    void localRestart();
    // The current item played to its end.
    void playerEnded();
    // The Player was left (B / the stream failed) while the group is still on this item.
    void playerLeft();

    // Called every frame, also while not watching (then v.watching is false): due starts, drift, ping, clock.
    void tick(const PlayerView& v, double nowMs);

    // ---- outputs ----
    std::vector<Request> takeRequests();
    // `terminalOnly`: only Load / Stop are handed out, the player-control ones stay queued (for a caller that
    // cannot act on them yet, e.g. while the stream is still starting).
    bool nextAction(PlayerAction& out, bool terminalOnly = false);
    std::vector<std::string> takeNotices();
    // One line per thing the engine saw or decided (messages in, requests out, actions): for the log, so a session
    // that went wrong can be read afterwards. Capped; the caller drains it.
    std::vector<std::string> takeTrace();

private:
    struct Scheduled {
        enum class Kind { None, Resume, Pause } kind = Kind::None;
        double whenServerMs = 0.0;
        int64_t positionTicks = 0;
        bool seeked = false; // we already restarted the stream for this one
    };

    void queueRequest(const char* tag, const char* method, const std::string& path, const std::string& body = std::string());
    void notice(const std::string& text) { notices_.push_back(text); }
    void pushAction(PlayerAction::Kind kind, const std::string& itemId = std::string(), double seconds = 0.0);
    void handleGroupUpdate(const std::string& type, const cJSON* data, double nowMs);
    void handleCommand(const cJSON* data, double nowMs);
    void applyQueue(const cJSON* data);
    void clearGroup();
    void sendBufferingOrReady(const char* path, const PlayerView& v, double nowMs, bool isPlaying);
    // What Ready's "IsPlaying" says: whether the group means to be playing once everyone is ready (it is
    // playing now, or it is waiting / has just been given a queue to play). Kept in one place because it is the
    // one field of the handshake that could not be checked against a live server.
    bool readyIsPlaying() const { return state_ == GroupState::Playing || ((state_ == GroupState::Waiting || state_ == GroupState::Idle) && wasPlaying_); }
    void syncIgnoreWait(bool watching);

    Settings settings_;
    TimeSync time_;
    bool connected_ = false;
    bool inGroup_ = false;
    GroupInfo group_;
    GroupState state_ = GroupState::Idle;
    PlayQueue queue_;
    bool wasPlaying_ = false;       // the group was playing before it started waiting
    std::string loadedId_;          // playlistItemId the Player was told to load ("" = none)
    Scheduled scheduled_;
    std::string lastCommandKey_;
    double lastEmittedMs_ = 0.0;
    std::vector<std::string> trace_;
    void note(const std::string& line);
    double heldSinceMs_ = -1.0;     // since when the player has sat paused while the group plays (tick's safety net)
    bool quietReady_ = false;       // the next playerReady() is our own correction: no Ready for the group
    double seekIssuedAtMs_ = -1.0;
    double restartCostSeconds_ = 2.5; // how long a stream restart takes here (measured; starts as a guess)
    double lastDriftFixMs_ = -1e12;
    double refPositionTicks_ = 0.0; // the group's timeline: this position ...
    double refServerMs_ = 0.0;      // ... at this server time (while playing)
    bool refValid_ = false;
    bool rejoinAfterReconnect_ = false;
    bool restartPending_ = false;   // we asked the Player to restart its stream and it is not up again yet
    bool watching_ = false;         // from the last tick(): a Player is running
    // A Ready / Buffering that could not be sent yet because the clock offset was still unknown.
    struct Deferred {
        bool active = false;
        std::string path, playlistItemId;
        int64_t positionTicks = 0;
        bool isPlaying = false;
    } deferred_;

    double lastPingMs_ = -1e12, lastTimeReqMs_ = -1e12;
    bool timeReqPending_ = false;
    int timeBurst_ = 0;             // quick samples left to take after connecting
    bool listPending_ = false;
    bool groupsLoaded_ = false;
    std::vector<GroupInfo> groups_;
    int ignoreWaitSent_ = -1;       // what the server was last told (-1 = nothing yet)

    std::vector<Request> requests_;
    std::deque<PlayerAction> actions_;
    std::vector<std::string> notices_;
};

// JSON string literal for a request body ("..." with escapes).
std::string jsonQuote(const std::string& s);

} // namespace syncplay
