// syncplay.h / syncplay.cpp: dates, the clock offset, parsing, and the group state machine, driven by the JSON
// the server would send. No sockets, no threads.
#include "check.h"
#include "syncplay.h"
#include "vendor/cJSON.h"

using namespace syncplay;

// ---- helpers ----------------------------------------------------------------------------------------------

static const double kOffset = 1.7e12; // server epoch ms minus local monotonic ms in these tests

static double serverOf(double localMs) { return localMs + kOffset; }
static std::string iso(double localMs) { return formatIsoUtc(serverOf(localMs)); }

static std::string cmdMsg(const char* group, const char* plid, const char* command, double whenLocal, double posSeconds,
                          double emittedLocal) {
    char buf[600];
    snprintf(buf, sizeof(buf),
             "{\"MessageType\":\"SyncPlayCommand\",\"Data\":{\"GroupId\":\"%s\",\"PlaylistItemId\":\"%s\",\"When\":\"%s\","
             "\"PositionTicks\":%lld,\"Command\":\"%s\",\"EmittedAt\":\"%s\"}}",
             group, plid, iso(whenLocal).c_str(), (long long)(posSeconds * 1e7), command, iso(emittedLocal).c_str());
    return buf;
}

static std::string updateMsg(const char* group, const char* type, const std::string& dataJson) {
    return std::string("{\"MessageType\":\"SyncPlayGroupUpdate\",\"Data\":{\"GroupId\":\"") + group + "\",\"Type\":\"" + type +
           "\",\"Data\":" + dataJson + "}}";
}

static std::string joinedMsg(const char* group, const char* name) {
    return updateMsg(group, "GroupJoined", std::string("{\"GroupId\":\"") + group + "\",\"GroupName\":\"" + name +
                                               "\",\"State\":\"Idle\",\"Participants\":[\"me\"],\"LastUpdatedAt\":\"2026-01-01T00:00:00Z\"}");
}

static std::string queueMsg(const char* group, const char* reason, const std::vector<std::pair<std::string, std::string>>& entries,
                            int index, double startSeconds, bool isPlaying) {
    std::string list;
    for (size_t i = 0; i < entries.size(); i++)
        list += std::string(i ? "," : "") + "{\"ItemId\":\"" + entries[i].first + "\",\"PlaylistItemId\":\"" + entries[i].second + "\"}";
    char buf[1200];
    snprintf(buf, sizeof(buf),
             "{\"Reason\":\"%s\",\"LastUpdate\":\"%s\",\"Playlist\":[%s],\"PlayingItemIndex\":%d,\"StartPositionTicks\":%lld,"
             "\"IsPlaying\":%s,\"ShuffleMode\":\"Sorted\",\"RepeatMode\":\"RepeatNone\"}",
             reason, iso(0).c_str(), list.c_str(), index, (long long)(startSeconds * 1e7), isPlaying ? "true" : "false");
    return updateMsg(group, "PlayQueue", buf);
}

static std::string stateMsg(const char* group, const char* state) {
    return updateMsg(group, "StateUpdate", std::string("{\"State\":\"") + state + "\",\"Reason\":\"x\"}");
}

// A /GetUtcTime answer for a request that left at local t0 and came back at t3, answered in the middle.
static void giveTime(Engine& e, double t0, double t3) {
    const double mid = (t0 + t3) / 2.0;
    const std::string body = "{\"RequestReceptionTime\":\"" + iso(mid) + "\",\"ResponseTransmissionTime\":\"" + iso(mid) + "\"}";
    e.onUtcTime(body, t0, t3);
}

static const Request* find(const std::vector<Request>& rs, const char* path) {
    for (const Request& r : rs) if (r.path == path) return &r;
    return nullptr;
}
static int count(const std::vector<Request>& rs, const char* path) {
    int n = 0;
    for (const Request& r : rs) if (r.path == path) n++;
    return n;
}

static double jnum(const std::string& body, const char* key) {
    cJSON* j = cJSON_Parse(body.c_str());
    double v = -1;
    if (j) { cJSON* f = cJSON_GetObjectItemCaseSensitive(j, key); if (cJSON_IsNumber(f)) v = f->valuedouble; cJSON_Delete(j); }
    return v;
}
static std::string jstr(const std::string& body, const char* key) {
    cJSON* j = cJSON_Parse(body.c_str());
    std::string v;
    if (j) { cJSON* f = cJSON_GetObjectItemCaseSensitive(j, key); if (cJSON_IsString(f)) v = f->valuestring; cJSON_Delete(j); }
    return v;
}
static int jbool(const std::string& body, const char* key) {
    cJSON* j = cJSON_Parse(body.c_str());
    int v = -1;
    if (j) { cJSON* f = cJSON_GetObjectItemCaseSensitive(j, key); if (cJSON_IsBool(f)) v = cJSON_IsTrue(f); cJSON_Delete(j); }
    return v;
}

// An engine that is connected, has a clock offset, and is in group "g1".
static void inGroup(Engine& e, double now = 1000.0) {
    e.onConnection(true, now);
    giveTime(e, now, now + 40);
    e.onSocketMessage(joinedMsg("g1", "Movie night"), now);
    e.takeRequests();
    e.takeNotices();
}

// Group on a one-entry queue: the Load is consumed, the player is up and ready.
static PlayerView startWatching(Engine& e, double now, double startSeconds = 0.0) {
    e.onSocketMessage(queueMsg("g1", "NewPlaylist", {{"item1", "p1"}}, 0, startSeconds, true), now);
    PlayerAction a;
    CHECK(e.nextAction(a));
    CHECK(a.kind == PlayerAction::Kind::Load);
    PlayerView v;
    v.watching = true;
    v.ready = true;
    v.paused = true;
    v.positionSeconds = startSeconds;
    e.tick(v, now);
    e.playerReady(v, now);
    return v;
}

int main() {
    // ---- dates ----
    {
        double ms = 0;
        CHECK(parseIsoUtc("1970-01-01T00:00:00Z", ms)); CHECK_NEAR(ms, 0.0, 0.5);
        CHECK(parseIsoUtc("2000-03-01T00:00:00Z", ms)); CHECK_NEAR(ms, 951868800000.0, 0.5);
        CHECK(parseIsoUtc("2024-02-29T12:34:56.789Z", ms)); CHECK_NEAR(ms, 1709210096789.0, 0.5);
        CHECK(parseIsoUtc("2024-02-29T12:34:56.1234567Z", ms)); CHECK_NEAR(ms, 1709210096123.0, 0.5); // 7 digits, as the server sends
        CHECK(parseIsoUtc("2024-02-29T12:34:56.5Z", ms)); CHECK_NEAR(ms, 1709210096500.0, 0.5);
        CHECK(parseIsoUtc("2024-02-29T12:34:56", ms)); CHECK_NEAR(ms, 1709210096000.0, 0.5);        // no zone = UTC
        CHECK(parseIsoUtc("2024-02-29T13:34:56+01:00", ms)); CHECK_NEAR(ms, 1709210096000.0, 0.5);
        CHECK(parseIsoUtc("2024-02-29T07:34:56-0500", ms)); CHECK_NEAR(ms, 1709210096000.0, 0.5);
        CHECK(parseIsoUtc("1969-12-31T23:59:59Z", ms)); CHECK_NEAR(ms, -1000.0, 0.5);
        CHECK(!parseIsoUtc("", ms));
        CHECK(!parseIsoUtc("tomorrow", ms));
        CHECK(!parseIsoUtc("2024-13-01T00:00:00Z", ms));
        CHECK(!parseIsoUtc("2024-02-29T25:00:00Z", ms));
        CHECK(!parseIsoUtc("2024-02-29T12:34:56Zjunk", ms));
        CHECK(!parseIsoUtc("2024-02-29T12:34:56.Z", ms));
        CHECK_STR(formatIsoUtc(1709210096789.0), "2024-02-29T12:34:56.789Z");
        CHECK_STR(formatIsoUtc(0), "1970-01-01T00:00:00.000Z");
        CHECK_STR(formatIsoUtc(-1000), "1969-12-31T23:59:59.000Z");
        // round trip over a stretch of years, awkward ones included
        for (double t = 946684800123.0; t < 4102444800000.0; t += 86400000.0 * 97.0 + 3601001.0) {
            double back = 0;
            CHECK(parseIsoUtc(formatIsoUtc(t), back));
            CHECK_NEAR(back, std::floor(t), 0.5);
        }
    }

    // ---- clock offset ----
    {
        TimeSync t;
        CHECK(!t.ready());
        CHECK_NEAR(t.offsetMs(), 0.0, 1e-9);
        // local 1000..1100, server answered in the middle at server time 1.7e12+1050 => offset 1.7e12
        t.addSample(1000, kOffset + 1050, kOffset + 1050, 1100);
        CHECK(t.ready());
        CHECK_NEAR(t.offsetMs(), kOffset, 0.5);
        CHECK_NEAR(t.rttMs(), 100.0, 0.5);
        // A sample with a shorter round trip wins, even if it disagrees by a few ms.
        t.addSample(2000, kOffset + 2010 + 5, kOffset + 2010 + 5, 2020);
        CHECK_NEAR(t.rttMs(), 20.0, 0.5);
        CHECK_NEAR(t.offsetMs(), kOffset + 5.0, 0.5);
        // ... and a worse one later does not replace it.
        t.addSample(3000, kOffset + 3200, kOffset + 3200, 3400);
        CHECK_NEAR(t.rttMs(), 20.0, 0.5);
        CHECK_NEAR(t.serverNow(10.0), kOffset + 15.0, 0.5);
        CHECK_NEAR(t.toLocal(kOffset + 15.0), 10.0, 0.5);
        // Server time spent working counts out: 100 ms away, 60 ms of it the server thinking.
        TimeSync u;
        u.addSample(0, kOffset + 20, kOffset + 80, 100);
        CHECK_NEAR(u.rttMs(), 40.0, 0.5);
        CHECK_NEAR(u.offsetMs(), kOffset, 0.5);
        // Nonsense is refused.
        TimeSync bad;
        bad.addSample(100, 5, 5, 50);          // arrives before it left
        bad.addSample(0, 1, 1, 60000);         // a minute: a hung request
        bad.addSample(NAN, 1, 1, 2);
        CHECK(!bad.ready());
        // After more than the ring holds, the oldest are forgotten.
        TimeSync ring;
        ring.addSample(0, kOffset, kOffset, 10); // rtt 10, the best
        for (int i = 1; i <= 8; i++) ring.addSample(i * 100.0, kOffset + i * 100.0 + 25, kOffset + i * 100.0 + 25, i * 100.0 + 50);
        CHECK_NEAR(ring.rttMs(), 50.0, 0.5);
    }

    // ---- group list ----
    {
        std::vector<GroupInfo> g;
        CHECK(parseGroupList("[{\"GroupId\":\"a\",\"GroupName\":\"One\",\"State\":\"Playing\",\"Participants\":[\"x\",\"y\"]},"
                             "{\"GroupId\":\"b\",\"GroupName\":\"Two\",\"State\":\"Weird\",\"Participants\":[]},{\"GroupName\":\"no id\"},7]", g));
        CHECK_EQ(g.size(), (size_t)2);
        CHECK_STR(g[0].name, "One");
        CHECK(g[0].state == GroupState::Playing);
        CHECK_EQ(g[0].participants.size(), (size_t)2);
        CHECK(g[1].state == GroupState::Idle);
        CHECK(parseGroupList("[]", g));
        CHECK(g.empty());
        CHECK(!parseGroupList("{\"x\":1}", g));
        CHECK(!parseGroupList("not json", g));
        CHECK_STR(jsonQuote("a\"b\\c\n\x01"), "\"a\\\"b\\\\c\\n\\u0001\"");
    }

    // ---- joining, and the queue ----
    {
        Engine e;
        e.onConnection(true, 0);
        CHECK(!e.inGroup());
        e.onSocketMessage(joinedMsg("g1", "Movie night"), 10);
        CHECK(e.inGroup());
        CHECK_STR(e.group().name, "Movie night");
        CHECK_EQ(e.group().participants.size(), (size_t)1);
        auto notes = e.takeNotices();
        CHECK(!notes.empty() && notes[0].find("Movie night") != std::string::npos);
        e.onSocketMessage(updateMsg("g1", "UserJoined", "\"Ann\""), 20);
        e.onSocketMessage(updateMsg("g1", "UserJoined", "\"Ann\""), 20); // a repeat does not duplicate
        CHECK_EQ(e.group().participants.size(), (size_t)2);
        e.onSocketMessage(updateMsg("g1", "UserLeft", "\"Ann\""), 30);
        CHECK_EQ(e.group().participants.size(), (size_t)1);

        // A play queue makes the engine ask for the current entry to be loaded, held at its start.
        e.onSocketMessage(queueMsg("g1", "NewPlaylist", {{"item1", "p1"}, {"item2", "p2"}}, 0, 42.5, true), 40);
        PlayerAction a;
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Load);
        CHECK_STR(a.itemId, "item1");
        CHECK_STR(a.playlistItemId, "p1");
        CHECK_NEAR(a.seconds, 42.5, 1e-6);
        CHECK(!e.nextAction(a));
        CHECK_EQ(e.queue().entries.size(), (size_t)2);
        // The same entry again (a queue change that leaves the current one) does not reload.
        e.onSocketMessage(queueMsg("g1", "Queue", {{"item1", "p1"}, {"item2", "p2"}, {"item3", "p3"}}, 0, 0, true), 50);
        CHECK(!e.nextAction(a));
        CHECK_EQ(e.queue().entries.size(), (size_t)3);
        // A different current entry does.
        e.onSocketMessage(queueMsg("g1", "NextItem", {{"item1", "p1"}, {"item2", "p2"}}, 1, 0, true), 60);
        CHECK(e.nextAction(a));
        CHECK_STR(a.itemId, "item2");
        // The queue ending stops the player.
        e.onSocketMessage(queueMsg("g1", "NextItem", {{"item1", "p1"}, {"item2", "p2"}}, -1, 0, false), 70);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Stop);
        // A message for no group we are in changes nothing.
        e.onSocketMessage(queueMsg("other", "NewPlaylist", {{"z", "pz"}}, 0, 0, true), 80);
        // (queue updates carry the group id in the envelope; the engine is in exactly one group, so it acts on its own)
        e.onSocketMessage("garbage", 90);
        e.onSocketMessage("{\"MessageType\":\"Nonsense\"}", 90);
    }

    // ---- messages: leaving, denials, state ----
    {
        Engine e;
        inGroup(e);
        e.onSocketMessage(stateMsg("g1", "Playing"), 1100);
        CHECK(e.state() == GroupState::Playing);
        CHECK_STR(e.statusText(), "Playing");
        e.onSocketMessage(stateMsg("g1", "Waiting"), 1100);
        CHECK_STR(e.statusText(), "Waiting for everyone");
        e.onSocketMessage(stateMsg("g1", "Paused"), 1100);
        CHECK_STR(e.statusText(), "Paused");
        e.onSocketMessage(updateMsg("g1", "GroupLeft", "\"g1\""), 1200);
        CHECK(!e.inGroup());
        CHECK_STR(e.statusText(), "Not in a group");
        PlayerAction a;
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Stop);
        e.takeNotices();
        e.onSocketMessage(updateMsg("g1", "CreateGroupDenied", "null"), 1300);
        e.onSocketMessage(updateMsg("g1", "JoinGroupDenied", "null"), 1300);
        e.onSocketMessage(updateMsg("g1", "LibraryAccessDenied", "null"), 1300);
        e.onSocketMessage(updateMsg("g1", "NotInGroup", "null"), 1300);
        CHECK_EQ(e.takeNotices().size(), (size_t)4);
    }

    // ---- the user's requests ----
    {
        Engine e;
        inGroup(e);
        e.refreshGroups();
        e.createGroup("Anna's \"party\"");
        e.joinGroup("abc");
        auto rs = e.takeRequests();
        CHECK_EQ(rs.size(), (size_t)3);
        CHECK_STR(rs[0].path, "/SyncPlay/List"); CHECK_STR(rs[0].method, "GET"); CHECK_STR(rs[0].tag, "list");
        CHECK_STR(rs[1].path, "/SyncPlay/New");
        CHECK_STR(jstr(rs[1].body, "GroupName"), "Anna's \"party\"");
        CHECK_STR(rs[2].path, "/SyncPlay/Join");
        CHECK_STR(jstr(rs[2].body, "GroupId"), "abc");
        CHECK(e.groupsLoading());
        e.onRestDone("list", 200, "[{\"GroupId\":\"a\",\"GroupName\":\"One\",\"State\":\"Idle\",\"Participants\":[]}]", 1);
        CHECK(!e.groupsLoading());
        CHECK(e.groupsLoaded());
        CHECK_EQ(e.groups().size(), (size_t)1);
        e.onRestDone("list", 403, "", 2);
        CHECK(!e.takeNotices().empty());

        e.startQueue({"i1", "i2", "i3"}, 1, 90.5, 0);
        rs = e.takeRequests();
        CHECK_EQ(rs.size(), (size_t)1);
        CHECK_STR(rs[0].path, "/SyncPlay/SetNewQueue");
        CHECK_NEAR(jnum(rs[0].body, "PlayingItemPosition"), 1, 0);
        CHECK_NEAR(jnum(rs[0].body, "StartPositionTicks"), 905000000.0, 0.5);
        {
            cJSON* j = cJSON_Parse(rs[0].body.c_str());
            cJSON* q = cJSON_GetObjectItemCaseSensitive(j, "PlayingQueue");
            CHECK(cJSON_IsArray(q));
            CHECK_EQ(cJSON_GetArraySize(q), 3);
            CHECK_STR(cJSON_GetArrayItem(q, 2)->valuestring, "i3");
            cJSON_Delete(j);
        }
        e.startQueue({"i1"}, 9, 0, 0); // a bad index falls back to the first
        CHECK_NEAR(jnum(e.takeRequests()[0].body, "PlayingItemPosition"), 0, 0);
        e.queueItems({"x"}, true);
        e.queueItems({"y"}, false);
        rs = e.takeRequests();
        CHECK_STR(jstr(rs[0].body, "Mode"), "QueueNext");
        CHECK_STR(jstr(rs[1].body, "Mode"), "Queue");

        e.requestPause(0); e.requestUnpause(0); e.requestStop();
        e.requestSeek(75.25, 0);
        e.requestRepeat("RepeatAll");
        e.requestShuffle(true);
        e.requestShuffle(false);
        rs = e.takeRequests();
        CHECK_EQ(rs.size(), (size_t)7);
        CHECK_STR(rs[0].path, "/SyncPlay/Pause");
        CHECK_STR(rs[1].path, "/SyncPlay/Unpause");
        CHECK_STR(rs[2].path, "/SyncPlay/Stop");
        CHECK_NEAR(jnum(rs[3].body, "PositionTicks"), 752500000.0, 0.5);
        CHECK_STR(jstr(rs[4].body, "Mode"), "RepeatAll");
        CHECK_STR(jstr(rs[5].body, "Mode"), "Shuffle");
        CHECK_STR(jstr(rs[6].body, "Mode"), "Sorted");

        // Next / Previous / SetItem name the entry they act on (needs a queue).
        e.requestNext();
        CHECK(e.takeRequests().empty());
        e.onSocketMessage(queueMsg("g1", "NewPlaylist", {{"item1", "p1"}, {"item2", "p2"}}, 0, 0, true), 10);
        e.requestNext(); e.requestPrevious(); e.requestSetItem("p2");
        rs = e.takeRequests();
        CHECK_EQ(rs.size(), (size_t)3);
        CHECK_STR(rs[0].path, "/SyncPlay/NextItem");
        CHECK_STR(jstr(rs[0].body, "PlaylistItemId"), "p1");
        CHECK_STR(rs[1].path, "/SyncPlay/PreviousItem");
        CHECK_STR(jstr(rs[2].body, "PlaylistItemId"), "p2");

        // Toggle asks for the opposite of what the group is doing.
        e.onSocketMessage(stateMsg("g1", "Playing"), 20);
        e.requestTogglePause(0);
        CHECK_STR(e.takeRequests()[0].path, "/SyncPlay/Pause");
        e.onSocketMessage(stateMsg("g1", "Paused"), 20);
        e.requestTogglePause(0);
        CHECK_STR(e.takeRequests()[0].path, "/SyncPlay/Unpause");

        // Nothing is sent when not in a group.
        e.leaveGroup();
        auto leave = e.takeRequests();
        CHECK_EQ(leave.size(), (size_t)1);
        CHECK_STR(leave[0].path, "/SyncPlay/Leave");
        CHECK(!e.inGroup());
        e.requestPause(0); e.requestSeek(1, 0); e.startQueue({"a"}, 0, 0, 0); e.leaveGroup();
        CHECK(e.takeRequests().empty());

        // Failed joins say so; a vanished group refreshes the list.
        e.onRestDone("join", 404, "", 0);
        CHECK(!e.takeNotices().empty());
        CHECK_STR(e.takeRequests()[0].path, "/SyncPlay/List");
        e.onRestDone("join", 403, "", 0);
        e.onRestDone("create", 403, "", 0);
        e.onRestDone("create", 500, "", 0);
        CHECK_EQ(e.takeNotices().size(), (size_t)3);
        e.onRestDone("join", 204, "", 0);
        CHECK(e.takeNotices().empty());
    }

    // ---- the clock: requests, and Ready needing it ----
    {
        Engine e;
        PlayerView none;
        e.tick(none, 0);
        CHECK(e.takeRequests().empty()); // not connected: no time requests
        e.onConnection(true, 0);
        e.tick(none, 0);
        auto rs = e.takeRequests();
        CHECK_EQ(count(rs, "/GetUtcTime"), 1);
        CHECK_STR(rs[0].tag, "time");
        e.tick(none, 100);
        CHECK(e.takeRequests().empty()); // one at a time
        giveTime(e, 0, 40);
        CHECK(e.timeReady());
        e.tick(none, 100);
        CHECK(e.takeRequests().empty());  // the quick burst is spaced out
        e.tick(none, 450);
        CHECK_EQ(count(e.takeRequests(), "/GetUtcTime"), 1);
        e.onUtcTime("", 450, 500); // a failed one frees the slot
        e.tick(none, 1000);
        CHECK_EQ(count(e.takeRequests(), "/GetUtcTime"), 1);
        e.onUtcTime("", 0, 0);
        giveTime(e, 1000, 1030);
        e.tick(none, 2000);
        e.tick(none, 3000);
        // after the burst: once a minute
        Engine f;
        f.onConnection(true, 0);
        for (int i = 0; i < 3; i++) { f.tick(none, i * 500.0); f.takeRequests(); giveTime(f, i * 500.0, i * 500.0 + 30); }
        f.tick(none, 1600); CHECK(f.takeRequests().empty());
        f.tick(none, 61000); CHECK_EQ(count(f.takeRequests(), "/GetUtcTime"), 1);
    }
    {
        // Ready before the clock offset is known waits for it.
        Engine e;
        e.onConnection(true, 0);
        e.onSocketMessage(joinedMsg("g1", "n"), 0);
        e.onSocketMessage(queueMsg("g1", "NewPlaylist", {{"item1", "p1"}}, 0, 10, true), 0);
        PlayerAction a; e.nextAction(a);
        e.takeRequests();
        PlayerView v; v.watching = true; v.ready = true; v.positionSeconds = 10;
        e.playerReady(v, 5);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") == nullptr);
        giveTime(e, 100, 140);
        auto rs = e.takeRequests();
        const Request* r = find(rs, "/SyncPlay/Ready");
        CHECK(r != nullptr);
        if (r) CHECK_STR(jstr(r->body, "PlaylistItemId"), "p1");
    }

    // ---- Ready / Buffering bodies ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 12.5);
        auto rs = e.takeRequests();
        const Request* ready = find(rs, "/SyncPlay/Ready");
        CHECK(ready != nullptr);
        if (ready) {
            CHECK_STR(jstr(ready->body, "PlaylistItemId"), "p1");
            CHECK_NEAR(jnum(ready->body, "PositionTicks"), 125000000.0, 0.5);
            CHECK_EQ(jbool(ready->body, "IsPlaying"), 1);             // a new queue that was set playing: the group means to play
            double when = 0;
            CHECK(parseIsoUtc(jstr(ready->body, "When"), when));
            CHECK_NEAR(when, serverOf(2000), 5.0);                   // stamped in the server's time, not ours
        }
        // Held until the group says go: a Pause is pushed (idempotent for a player already held).
        PlayerAction a;
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Pause);

        // Buffering only matters while the group is playing.
        e.playerBuffering(v, 2100);
        CHECK(e.takeRequests().empty());
        e.onSocketMessage(stateMsg("g1", "Playing"), 2200);
        e.playerBuffering(v, 2300);
        rs = e.takeRequests();
        const Request* b = find(rs, "/SyncPlay/Buffering");
        CHECK(b != nullptr);
        if (b) CHECK_EQ(jbool(b->body, "IsPlaying"), 1);
        // When the group is paused, Ready says the player is not playing.
        e.onSocketMessage(stateMsg("g1", "Paused"), 2400);
        e.playerReady(v, 2500);
        rs = e.takeRequests();
        CHECK(find(rs, "/SyncPlay/Ready") != nullptr);
        CHECK_EQ(jbool(find(rs, "/SyncPlay/Ready")->body, "IsPlaying"), 0);
    }

    // ---- Unpause: start together at When ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        e.takeRequests();
        PlayerAction a;
        while (e.nextAction(a)) {}
        // The server schedules the start 500 ms ahead.
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 3000, 0.0, 2500), 2500);
        e.tick(v, 2600);
        CHECK(!e.nextAction(a));            // not yet
        e.tick(v, 2990);
        CHECK(!e.nextAction(a));
        e.tick(v, 3000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Resume);
        e.tick(v, 3100);
        CHECK(!e.nextAction(a));            // only once
        // The same command again (it is also sent to the sender) is ignored.
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 3000, 0.0, 2500), 3200);
        e.tick(v, 3300);
        CHECK(!e.nextAction(a));
        // One for another entry is stale.
        e.onSocketMessage(cmdMsg("g1", "pOLD", "Pause", 3400, 5.0, 3400), 3400);
        e.tick(v, 3500);
        CHECK(!e.nextAction(a));
        // One for another group is not ours.
        e.onSocketMessage(cmdMsg("g2", "p1", "Pause", 3400, 5.0, 3400), 3400);
        e.tick(v, 3500);
        CHECK(!e.nextAction(a));
    }
    {
        // A player that is not ready yet is not started; it starts the moment it is.
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 2500, 0.0, 2400), 2400);
        v.ready = false;
        e.tick(v, 2600);
        CHECK(!e.nextAction(a));
        v.ready = true;
        v.positionSeconds = 0.1;
        e.tick(v, 2700);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Resume);   // 200 ms late is within the tolerance: no seek
    }
    {
        // Far behind the group when it is time: restart the stream ahead of it, once, then start.
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.takeRequests();
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 3000, 100.0, 2900), 2900);
        v.positionSeconds = 0.0;                         // we loaded the wrong place
        e.tick(v, 3000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Seek);
        CHECK(a.seconds >= 100.0 && a.seconds < 106.0);  // the group's position plus a restart allowance
        e.tick(v, 3010);                                  // while the stream restarts nothing else is decided
        CHECK(!e.nextAction(a));
        // The restarted stream comes up: no Ready for the group (it is not waiting for us), and then it starts.
        v.positionSeconds = a.seconds;
        e.playerReady(v, 6000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") == nullptr);
        e.tick(v, 6010);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Resume);
        CHECK(!e.nextAction(a));
    }
    {
        // Late by a little, not a lot: start, do not seek.
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 50.0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 3000, 50.0, 2900), 2900);
        v.positionSeconds = 50.0;
        e.tick(v, 4000);                                  // 1 s after When: the group is at 51 s, we at 50 s
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Resume);
    }

    // ---- Pause, Seek, Stop ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.onSocketMessage(cmdMsg("g1", "p1", "Pause", 5000, 30.0, 5000), 5000);
        v.positionSeconds = 30.3;
        e.tick(v, 5000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Pause);
        CHECK(!e.nextAction(a));                          // 0.3 s off: close enough
        CHECK(e.state() == GroupState::Paused);
        // Pausing while far off the group's position also moves there.
        e.onSocketMessage(cmdMsg("g1", "p1", "Pause", 6000, 80.0, 6000), 6000);
        v.positionSeconds = 30.0;
        e.tick(v, 6000);
        CHECK(e.nextAction(a)); CHECK(a.kind == PlayerAction::Kind::Pause);
        CHECK(e.nextAction(a)); CHECK(a.kind == PlayerAction::Kind::Seek); CHECK_NEAR(a.seconds, 80.0, 1e-6);
        e.takeRequests();
        e.playerReady(v, 8000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") == nullptr); // a correction while paused is not announced
        while (e.nextAction(a)) {}

        // A Seek command: everyone seeks now, and the group waits for each to say Ready.
        e.onSocketMessage(cmdMsg("g1", "p1", "Seek", 9000, 200.0, 9000), 9000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Seek);
        CHECK_NEAR(a.seconds, 200.0, 1e-6);
        CHECK(e.state() == GroupState::Waiting);
        v.positionSeconds = 200.0;
        e.takeRequests();
        e.playerReady(v, 11500);
        auto rs = e.takeRequests();
        CHECK(find(rs, "/SyncPlay/Ready") != nullptr);
        if (find(rs, "/SyncPlay/Ready")) CHECK_NEAR(jnum(find(rs, "/SyncPlay/Ready")->body, "PositionTicks"), 2000000000.0, 0.5);
        CHECK(e.nextAction(a)); CHECK(a.kind == PlayerAction::Kind::Pause); // held until the group starts

        // An older command that arrives late is ignored.
        e.onSocketMessage(cmdMsg("g1", "p1", "Pause", 100, 1.0, 100), 11600);
        e.tick(v, 11700);
        CHECK(!e.nextAction(a));

        // Stop ends the video.
        e.onSocketMessage(cmdMsg("g1", "p1", "Stop", 12000, 0.0, 12000), 12000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Stop);
        CHECK(e.loadedPlaylistItemId().empty());
    }

    // ---- not watching: nothing to control, but a later load starts at the right place ----
    {
        Engine e;
        inGroup(e);
        e.onSocketMessage(queueMsg("g1", "NewPlaylist", {{"item1", "p1"}}, 0, 5, true), 2000);
        PlayerAction a;
        CHECK(e.nextAction(a));                            // Load
        e.playerLeft();                                    // the user backed out of the player instead
        PlayerView idle;
        e.onSocketMessage(cmdMsg("g1", "p1", "Seek", 3000, 77.0, 3000), 3000);
        e.tick(idle, 3100);
        CHECK(!e.nextAction(a));                           // no Seek is queued for a player that is not there
        e.onSocketMessage(stateMsg("g1", "Playing"), 3200);
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 3300, 77.0, 3200), 3200);
        e.rejoinCurrent(4300);                             // "Rejoin the video" a second after the group started
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Load);
        CHECK_STR(a.itemId, "item1");
        // Hmm: the engine is not told its player is gone for the command, so the group position is what counts.
        CHECK(a.seconds >= 77.0 && a.seconds < 79.0);
        // Leaving the player puts the engine in "do not wait for me" mode.
        Engine f;
        inGroup(f);
        f.tick(idle, 1500);
        auto rs = f.takeRequests();
        const Request* iw = find(rs, "/SyncPlay/SetIgnoreWait");
        CHECK(iw != nullptr);
        if (iw) CHECK_EQ(jbool(iw->body, "IgnoreWait"), 1);
        f.tick(idle, 1600);
        CHECK(find(f.takeRequests(), "/SyncPlay/SetIgnoreWait") == nullptr);    // told once
        PlayerView up = startWatching(f, 1700);
        f.tick(up, 1800);
        rs = f.takeRequests();
        iw = find(rs, "/SyncPlay/SetIgnoreWait");
        CHECK(iw != nullptr);
        if (iw) CHECK_EQ(jbool(iw->body, "IgnoreWait"), 0);                     // watching: the group may wait for us again
        Settings st; st.ignoreWait = true;
        f.configure(st);
        f.tick(up, 1900);
        iw = find(f.takeRequests(), "/SyncPlay/SetIgnoreWait");
        CHECK(iw != nullptr);
    }

    // ---- end of an item ----
    {
        Engine e;
        inGroup(e);
        startWatching(e, 2000);
        e.takeRequests();
        e.playerEnded();
        auto rs = e.takeRequests();
        CHECK_EQ(rs.size(), (size_t)1);
        CHECK_STR(rs[0].path, "/SyncPlay/NextItem");
        CHECK_STR(jstr(rs[0].body, "PlaylistItemId"), "p1"); // names the entry that ended, so a late duplicate does nothing
    }

    // ---- drift ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.takeRequests();
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 2100, 10.0, 2000), 2000);
        v.positionSeconds = 10.0;
        v.paused = true;
        e.tick(v, 2100);
        CHECK(e.nextAction(a)); CHECK(a.kind == PlayerAction::Kind::Resume);
        v.paused = false;
        // Drift correction is off by default: even far off, nothing happens.
        v.positionSeconds = 10.0 + 20.0; // 20 s of playing, but the position says we are 5 s behind the group's 30+... (group at 10+30=40 at t=32100)
        e.tick(v, 32100);
        CHECK(!e.nextAction(a));
        Settings s; s.driftSeekSeconds = 5.0;
        e.configure(s);
        v.positionSeconds = 33.0;                          // the group is at 40 s: 7 s ahead of us
        e.tick(v, 32200);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Seek);
        CHECK(a.seconds > 39.5 && a.seconds < 46.0);
        e.takeRequests();
        // The correction is ours alone: no Ready for the group, then it plays on.
        v.ready = true;
        e.playerReady(v, 35000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") == nullptr);
        e.tick(v, 35010);
        CHECK(e.nextAction(a)); CHECK(a.kind == PlayerAction::Kind::Resume);
        // And not again for a while, however far off.
        v.positionSeconds = 1.0;
        e.tick(v, 36000);
        CHECK(!e.nextAction(a));
        e.tick(v, 70000);
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Seek);
    }
    {
        // Within the threshold: left alone. A paused group has no drift to speak of.
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        Settings s; s.driftSeekSeconds = 5.0; e.configure(s);
        e.onSocketMessage(cmdMsg("g1", "p1", "Unpause", 2100, 0.0, 2000), 2000);
        v.paused = true; e.tick(v, 2100); e.nextAction(a);
        v.paused = false;
        v.positionSeconds = 8.0;
        e.tick(v, 12100);                                  // the group is at 10 s: 2 s off
        CHECK(!e.nextAction(a));
        e.onSocketMessage(cmdMsg("g1", "p1", "Pause", 12200, 10.0, 12200), 12200);
        v.positionSeconds = 10.0;
        e.tick(v, 12300);
        e.nextAction(a);
        v.positionSeconds = 90.0;
        e.tick(v, 90000);
        CHECK(!e.nextAction(a));
    }

    // ---- ping ----
    {
        Engine e;
        inGroup(e);
        PlayerView v;
        e.tick(v, 1000);
        auto rs = e.takeRequests();
        const Request* p = find(rs, "/SyncPlay/Ping");
        CHECK(p != nullptr);
        if (p) CHECK_NEAR(jnum(p->body, "Ping"), 20.0, 1.0);   // half the 40 ms round trip
        e.tick(v, 5000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ping") == nullptr);
        e.tick(v, 11500);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ping") != nullptr);
    }

    // ---- connection loss ----
    {
        Engine e;
        inGroup(e);
        e.onConnection(false, 5000);
        CHECK(!e.takeNotices().empty());
        e.onConnection(true, 8000);
        auto rs = e.takeRequests();
        const Request* j = find(rs, "/SyncPlay/Join");
        CHECK(j != nullptr);
        if (j) CHECK_STR(jstr(j->body, "GroupId"), "g1");   // back into the same group
        e.onConnection(false, 9000);
        e.onConnection(true, 9500);
        // Leaving on purpose does not rejoin.
        Engine f;
        inGroup(f);
        f.onConnection(false, 5000);
        f.leaveGroup();
        f.takeRequests();
        f.onConnection(true, 6000);
        CHECK(find(f.takeRequests(), "/SyncPlay/Join") == nullptr);
    }

    // ---- leaving ----
    {
        Engine e;
        inGroup(e);
        startWatching(e, 2000);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.leaveGroup();
        CHECK(e.nextAction(a));
        CHECK(a.kind == PlayerAction::Kind::Stop);
        CHECK(!e.inGroup());
        CHECK(e.currentEntry() == nullptr);
    }

    // ---- a local restart (track / quality change) resumes the group's playback ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 5);
        e.onSocketMessage(stateMsg("g1", "Playing"), 2100);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.takeRequests();
        e.localRestart();
        e.playerReady(v, 3000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") == nullptr);   // not news to the group
        bool resumed = false;
        while (e.nextAction(a)) if (a.kind == PlayerAction::Kind::Resume) resumed = true;
        CHECK(resumed);
        // Held group: the restart stays held.
        Engine f;
        inGroup(f);
        v = startWatching(f, 2000, 5);
        while (f.nextAction(a)) {}
        f.takeRequests();
        f.localRestart();
        f.playerReady(v, 3000);
        CHECK(find(f.takeRequests(), "/SyncPlay/Ready") == nullptr);
        resumed = false;
        while (f.nextAction(a)) if (a.kind == PlayerAction::Kind::Resume) resumed = true;
        CHECK(!resumed);
    }

    // ---- safety net: held while the group plays, nothing scheduled -> start after a moment ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0.0);
        e.onSocketMessage(stateMsg("g1", "Playing"), 2100);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.tick(v, 2200);
        CHECK(!e.nextAction(a));          // not yet: a command may still be on its way
        e.tick(v, 4000);
        bool resumed = false;
        while (e.nextAction(a)) if (a.kind == PlayerAction::Kind::Resume) resumed = true;
        CHECK(resumed);
        // A group that is paused is left alone.
        Engine f;
        inGroup(f);
        v = startWatching(f, 2000, 0.0);
        f.onSocketMessage(stateMsg("g1", "Paused"), 2100);
        while (f.nextAction(a)) {}
        f.tick(v, 2200);
        f.tick(v, 9000);
        resumed = false;
        while (f.nextAction(a)) if (a.kind == PlayerAction::Kind::Resume) resumed = true;
        CHECK(!resumed);
    }

    // ---- our own correction restarts while the group is Waiting: say Ready, or it may wait for us forever ----
    {
        Engine e;
        inGroup(e);
        PlayerView v = startWatching(e, 2000, 0.0);
        PlayerAction a;
        while (e.nextAction(a)) {}
        e.takeRequests();
        e.onSocketMessage(stateMsg("g1", "Waiting"), 2100);
        e.localRestart();                 // (any quiet restart)
        e.playerReady(v, 3000);
        CHECK(find(e.takeRequests(), "/SyncPlay/Ready") != nullptr);
    }

    return check::finish("test_syncplay");
}
