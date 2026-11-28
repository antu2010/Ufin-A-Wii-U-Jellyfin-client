#include "syncplay.h"

#include "vendor/cJSON.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace syncplay {

static const double kTicksPerSecond = 10000000.0;

// ---- dates -----------------------------------------------------------------------------------------------

// Days since 1970-01-01 of a civil date (Howard Hinnant's algorithm), and back.
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civilFromDays(int64_t z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t yy = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    y = (int)(yy + (m <= 2));
}

static bool readDigits(const std::string& s, size_t pos, size_t n, int& out) {
    if (pos + n > s.size()) return false;
    int v = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = s[pos + i];
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

bool parseIsoUtc(const std::string& s, double& epochMs) {
    int Y, M, D, h, mi, sec;
    if (s.size() < 19) return false;
    if (!readDigits(s, 0, 4, Y) || s[4] != '-' || !readDigits(s, 5, 2, M) || s[7] != '-' || !readDigits(s, 8, 2, D))
        return false;
    if ((s[10] != 'T' && s[10] != ' ') || !readDigits(s, 11, 2, h) || s[13] != ':' || !readDigits(s, 14, 2, mi) ||
        s[16] != ':' || !readDigits(s, 17, 2, sec))
        return false;
    if (M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || sec > 60) return false;
    size_t pos = 19;
    int ms = 0;
    if (pos < s.size() && s[pos] == '.') {
        pos++;
        int digits = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (digits < 3) ms = ms * 10 + (s[pos] - '0');
            digits++;
            pos++;
        }
        if (digits == 0) return false;
        for (int i = digits; i < 3; i++) ms *= 10;
    }
    int offsetMinutes = 0;
    if (pos < s.size()) {
        if (s[pos] == 'Z' || s[pos] == 'z') {
            pos++;
        } else if (s[pos] == '+' || s[pos] == '-') {
            const int sign = s[pos] == '-' ? -1 : 1;
            int oh = 0, om = 0;
            if (!readDigits(s, pos + 1, 2, oh)) return false;
            size_t at = pos + 3;
            if (at < s.size() && s[at] == ':') at++;
            if (!readDigits(s, at, 2, om)) return false;
            offsetMinutes = sign * (oh * 60 + om);
            pos = at + 2;
        }
        if (pos != s.size()) return false;
    }
    const int64_t days = daysFromCivil(Y, (unsigned)M, (unsigned)D);
    epochMs = (double)days * 86400000.0 + ((double)h * 3600.0 + (double)mi * 60.0 + (double)sec) * 1000.0 + (double)ms -
              (double)offsetMinutes * 60000.0;
    return true;
}

std::string formatIsoUtc(double epochMs) {
    if (!std::isfinite(epochMs)) epochMs = 0.0;
    const double flooredDays = std::floor(epochMs / 86400000.0);
    double rem = epochMs - flooredDays * 86400000.0;
    int y;
    unsigned m, d;
    civilFromDays((int64_t)flooredDays, y, m, d);
    const int msOfDay = (int)rem;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ", y, m, d, msOfDay / 3600000,
                  (msOfDay / 60000) % 60, (msOfDay / 1000) % 60, msOfDay % 1000);
    return buf;
}

// ---- time sync -------------------------------------------------------------------------------------------

void TimeSync::addSample(double t0, double t1, double t2, double t3) {
    if (!std::isfinite(t0) || !std::isfinite(t1) || !std::isfinite(t2) || !std::isfinite(t3)) return;
    double rtt = (t3 - t0) - (t2 - t1);
    if (rtt < -20.0 || rtt > 15000.0) return; // not a real round trip (a clock jump, a hung request)
    if (rtt < 0.0) rtt = 0.0;
    Sample s;
    s.offset = ((t1 - t0) + (t2 - t3)) / 2.0;
    s.rtt = rtt;
    s_[next_] = s;
    next_ = (next_ + 1) % kKeep;
    if (count_ < kKeep) count_++;
}

int TimeSync::best() const {
    int b = 0;
    for (int i = 1; i < count_; i++)
        if (s_[i].rtt < s_[b].rtt) b = i;
    return b;
}

double TimeSync::offsetMs() const { return count_ ? s_[best()].offset : 0.0; }
double TimeSync::rttMs() const { return count_ ? s_[best()].rtt : 0.0; }

// ---- JSON helpers ----------------------------------------------------------------------------------------

std::string jsonQuote(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    out += "\"";
    return out;
}

static std::string str(const cJSON* obj, const char* name) {
    const cJSON* f = cJSON_GetObjectItemCaseSensitive(obj, name);
    return (cJSON_IsString(f) && f->valuestring) ? std::string(f->valuestring) : std::string();
}

static double num(const cJSON* obj, const char* name, double fallback = 0.0) {
    const cJSON* f = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsNumber(f) ? f->valuedouble : fallback;
}

static std::string ticks(int64_t t) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", (long long)t);
    return buf;
}

static int64_t secondsToTicks(double s) { return s <= 0.0 ? 0 : (int64_t)std::llround(s * kTicksPerSecond); }

const char* stateName(GroupState s) {
    switch (s) {
        case GroupState::Waiting: return "Waiting";
        case GroupState::Paused: return "Paused";
        case GroupState::Playing: return "Playing";
        default: return "Idle";
    }
}

GroupState parseState(const std::string& t) {
    if (t == "Waiting") return GroupState::Waiting;
    if (t == "Paused") return GroupState::Paused;
    if (t == "Playing") return GroupState::Playing;
    return GroupState::Idle;
}

static GroupInfo parseGroup(const cJSON* o) {
    GroupInfo g;
    g.id = str(o, "GroupId");
    g.name = str(o, "GroupName");
    g.state = parseState(str(o, "State"));
    const cJSON* parts = cJSON_GetObjectItemCaseSensitive(o, "Participants");
    const cJSON* p = nullptr;
    if (cJSON_IsArray(parts))
        cJSON_ArrayForEach(p, parts) if (cJSON_IsString(p) && p->valuestring) g.participants.push_back(p->valuestring);
    return g;
}

bool parseGroupList(const std::string& json, std::vector<GroupInfo>& out) {
    cJSON* root = cJSON_Parse(json.c_str());
    if (!root) return false;
    bool ok = cJSON_IsArray(root);
    if (ok) {
        out.clear();
        const cJSON* g = nullptr;
        cJSON_ArrayForEach(g, root) {
            if (!cJSON_IsObject(g)) continue;
            GroupInfo info = parseGroup(g);
            if (!info.id.empty()) out.push_back(std::move(info));
        }
    }
    cJSON_Delete(root);
    return ok;
}

// ---- Engine: small things --------------------------------------------------------------------------------

std::string Engine::statusText() const {
    if (!inGroup_) return "Not in a group";
    switch (state_) {
        case GroupState::Waiting: return "Waiting for everyone";
        case GroupState::Paused: return "Paused";
        case GroupState::Playing: return "Playing";
        default: return queue_.current() ? "Ready" : "Nothing playing yet";
    }
}

void Engine::queueRequest(const char* tag, const char* method, const std::string& path, const std::string& body) {
    Request r;
    r.tag = tag;
    r.method = method;
    r.path = path;
    r.body = body;
    if (path != "/SyncPlay/Ping" && path != "/GetUtcTime") note("send " + path + " " + body.substr(0, 160));
    requests_.push_back(std::move(r));
}

void Engine::note(const std::string& line) {
    if (trace_.size() < 300) trace_.push_back(line);
}

std::vector<std::string> Engine::takeTrace() {
    std::vector<std::string> out;
    out.swap(trace_);
    return out;
}

void Engine::pushAction(PlayerAction::Kind kind, const std::string& itemId, double seconds) {
    {
        static const char* names[] = {"Load", "Resume", "Pause", "Seek", "Stop"};
        const int k = (int)kind;
        note(std::string("action ") + (k >= 0 && k < 5 ? names[k] : "?") + " " + std::to_string(seconds) + (watching_ ? "" : " (not watching)"));
    }
    const bool terminal = (kind == PlayerAction::Kind::Load || kind == PlayerAction::Kind::Stop);
    if (!terminal && !watching_) return; // nothing is playing, so there is nothing to pause / resume / seek
    PlayerAction a;
    a.kind = kind;
    a.itemId = itemId;
    a.seconds = seconds;
    if (const QueueEntry* cur = queue_.current()) a.playlistItemId = cur->playlistItemId;
    if (terminal) {
        // A new load or a stop makes whatever player control was still queued meaningless.
        for (size_t i = actions_.size(); i-- > 0;)
            if (actions_[i].kind != PlayerAction::Kind::Load && actions_[i].kind != PlayerAction::Kind::Stop)
                actions_.erase(actions_.begin() + (long)i);
    }
    actions_.push_back(std::move(a));
}

std::vector<Request> Engine::takeRequests() {
    std::vector<Request> out;
    out.swap(requests_);
    return out;
}

std::vector<std::string> Engine::takeNotices() {
    std::vector<std::string> out;
    out.swap(notices_);
    return out;
}

bool Engine::nextAction(PlayerAction& out, bool terminalOnly) {
    for (size_t i = 0; i < actions_.size(); i++) {
        const PlayerAction::Kind k = actions_[i].kind;
        if (terminalOnly && k != PlayerAction::Kind::Load && k != PlayerAction::Kind::Stop) continue;
        out = actions_[i];
        actions_.erase(actions_.begin() + (long)i);
        return true;
    }
    return false;
}

void Engine::clearGroup() {
    inGroup_ = false;
    group_ = GroupInfo();
    state_ = GroupState::Idle;
    queue_ = PlayQueue();
    loadedId_.clear();
    scheduled_ = Scheduled();
    refValid_ = false;
    wasPlaying_ = false;
    ignoreWaitSent_ = -1;
    restartPending_ = false;
    quietReady_ = false;
    seekIssuedAtMs_ = -1.0;
    deferred_.active = false;
    lastCommandKey_.clear();
    lastEmittedMs_ = 0.0;
}

// ---- Engine: from the net layer --------------------------------------------------------------------------

void Engine::onConnection(bool up, double /*nowMs*/) {
    if (up == connected_) return;
    connected_ = up;
    if (up) {
        timeBurst_ = 3;            // a few quick samples first: the best of them is the clock offset
        lastTimeReqMs_ = -1e12;
        timeReqPending_ = false;
        if (rejoinAfterReconnect_ && !group_.id.empty()) {
            // The server forgets a session whose socket dropped; join the same group again.
            queueRequest("join", "POST", "/SyncPlay/Join", "{\"GroupId\":" + jsonQuote(group_.id) + "}");
            notice("Reconnected, rejoining the group");
            ignoreWaitSent_ = -1;
        }
        rejoinAfterReconnect_ = false;
    } else {
        timeReqPending_ = false;
        if (inGroup_) {
            rejoinAfterReconnect_ = true;
            notice("Lost the connection to the server");
        }
    }
}

void Engine::onSocketMessage(const std::string& json, double nowMs) {
    cJSON* root = cJSON_Parse(json.c_str());
    if (!root) return;
    const std::string type = str(root, "MessageType");
    const cJSON* data = cJSON_GetObjectItemCaseSensitive(root, "Data");
    if (type == "SyncPlayCommand" || type == "SyncPlayGroupUpdate") note("recv " + json.substr(0, 200));
    if (type == "SyncPlayCommand" && cJSON_IsObject(data)) {
        handleCommand(data, nowMs);
    } else if (type == "SyncPlayGroupUpdate" && cJSON_IsObject(data)) {
        handleGroupUpdate(str(data, "Type"), cJSON_GetObjectItemCaseSensitive(data, "Data"), nowMs);
    }
    cJSON_Delete(root);
}

void Engine::handleGroupUpdate(const std::string& type, const cJSON* data, double /*nowMs*/) {
    auto asString = [&]() { return (cJSON_IsString(data) && data->valuestring) ? std::string(data->valuestring) : std::string(); };
    if (type == "GroupJoined" && cJSON_IsObject(data)) {
        clearGroup();
        group_ = parseGroup(data);
        inGroup_ = true;
        state_ = group_.state;
        notice("Joined \"" + group_.name + "\"");
    } else if (type == "GroupLeft") {
        const bool was = inGroup_;
        clearGroup();
        if (was) notice("Left the group");
        pushAction(PlayerAction::Kind::Stop);
    } else if (type == "UserJoined") {
        const std::string name = asString();
        if (!name.empty() && std::find(group_.participants.begin(), group_.participants.end(), name) == group_.participants.end())
            group_.participants.push_back(name);
        if (!name.empty()) notice(name + " joined");
    } else if (type == "UserLeft") {
        const std::string name = asString();
        auto it = std::find(group_.participants.begin(), group_.participants.end(), name);
        if (it != group_.participants.end()) group_.participants.erase(it);
        if (!name.empty()) notice(name + " left");
    } else if (type == "StateUpdate" && cJSON_IsObject(data)) {
        if (!inGroup_) return;
        state_ = parseState(str(data, "State"));
        group_.state = state_;
        if (state_ == GroupState::Playing) wasPlaying_ = true;
        else if (state_ == GroupState::Paused) wasPlaying_ = false;
        else if (state_ == GroupState::Idle) { refValid_ = false; scheduled_ = Scheduled(); }
    } else if (type == "PlayQueue" && cJSON_IsObject(data)) {
        if (inGroup_) applyQueue(data);
    } else if (type == "NotInGroup") {
        if (inGroup_) {
            clearGroup();
            pushAction(PlayerAction::Kind::Stop);
        }
        notice("The server says you are not in a group");
    } else if (type == "GroupDoesNotExist") {
        notice("That group does not exist any more");
        refreshGroups();
    } else if (type == "CreateGroupDenied") {
        notice("This user is not allowed to create groups");
    } else if (type == "JoinGroupDenied") {
        notice("This user is not allowed to join groups");
    } else if (type == "LibraryAccessDenied") {
        notice("This user cannot access everything in the group's queue");
    }
}

void Engine::applyQueue(const cJSON* data) {
    PlayQueue q;
    q.reason = str(data, "Reason");
    const cJSON* list = cJSON_GetObjectItemCaseSensitive(data, "Playlist");
    const cJSON* e = nullptr;
    if (cJSON_IsArray(list)) {
        cJSON_ArrayForEach(e, list) {
            if (!cJSON_IsObject(e)) continue;
            QueueEntry qe;
            qe.itemId = str(e, "ItemId");
            qe.playlistItemId = str(e, "PlaylistItemId");
            if (!qe.itemId.empty()) q.entries.push_back(std::move(qe));
        }
    }
    q.playingIndex = (int)num(data, "PlayingItemIndex", -1.0);
    q.startPositionTicks = (int64_t)num(data, "StartPositionTicks", 0.0);
    q.isPlaying = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data, "IsPlaying"));
    if (!str(data, "ShuffleMode").empty()) q.shuffle = str(data, "ShuffleMode");
    if (!str(data, "RepeatMode").empty()) q.repeat = str(data, "RepeatMode");

    queue_ = q;
    const QueueEntry* cur = queue_.current();
    if (!cur) {
        // Nothing is current any more (the queue ended, or was emptied).
        if (!loadedId_.empty()) pushAction(PlayerAction::Kind::Stop);
        loadedId_.clear();
        scheduled_ = Scheduled();
        refValid_ = false;
        return;
    }
    if (cur->playlistItemId != loadedId_) {
        loadedId_ = cur->playlistItemId;
        scheduled_ = Scheduled();
        refValid_ = false;
        restartPending_ = false;
        quietReady_ = false;
        seekIssuedAtMs_ = -1.0;
        lastCommandKey_.clear();
        wasPlaying_ = q.isPlaying;
        pushAction(PlayerAction::Kind::Load, cur->itemId, (double)q.startPositionTicks / kTicksPerSecond);
    }
}

void Engine::handleCommand(const cJSON* data, double nowMs) {
    if (!inGroup_) return;
    if (str(data, "GroupId") != group_.id) return;
    const std::string command = str(data, "Command");
    const std::string plid = str(data, "PlaylistItemId");
    const double posTicks = num(data, "PositionTicks", 0.0);
    const std::string whenText = str(data, "When");
    double when = 0.0;
    if (!parseIsoUtc(whenText, when)) when = time_.serverNow(nowMs);
    double emitted = 0.0;
    if (!parseIsoUtc(str(data, "EmittedAt"), emitted)) emitted = 0.0;

    // The same command can arrive twice (the server also sends it to the session that asked), and a command can
    // be overtaken by a newer one: neither may be acted on again.
    char keyBuf[64];
    std::snprintf(keyBuf, sizeof(keyBuf), "|%.0f|%.0f", when, posTicks);
    const std::string key = command + keyBuf;
    if (key == lastCommandKey_) return;
    if (emitted > 0.0 && emitted < lastEmittedMs_) return;

    // A command is about one queue entry. One for an entry we are not on is stale (the queue moved on), except
    // Stop, which ends everything.
    const QueueEntry* cur = queue_.current();
    if (command != "Stop" && (!cur || plid != cur->playlistItemId)) return;

    lastCommandKey_ = key;
    if (emitted > 0.0) lastEmittedMs_ = emitted;

    if (command == "Unpause") {
        state_ = GroupState::Playing;
        group_.state = state_;
        wasPlaying_ = true;
        refPositionTicks_ = posTicks;
        refServerMs_ = when;
        refValid_ = true;
        scheduled_ = Scheduled();
        scheduled_.kind = Scheduled::Kind::Resume;
        scheduled_.whenServerMs = when;
        scheduled_.positionTicks = (int64_t)posTicks;
    } else if (command == "Pause") {
        state_ = GroupState::Paused;
        group_.state = state_;
        wasPlaying_ = false;
        refValid_ = false;
        scheduled_ = Scheduled();
        scheduled_.kind = Scheduled::Kind::Pause;
        scheduled_.whenServerMs = when;
        scheduled_.positionTicks = (int64_t)posTicks;
    } else if (command == "Seek") {
        state_ = GroupState::Waiting;
        group_.state = state_;
        refValid_ = false;
        scheduled_ = Scheduled();
        queue_.startPositionTicks = (int64_t)posTicks; // a player that starts later begins here
        if (!loadedId_.empty()) {
            pushAction(PlayerAction::Kind::Seek, std::string(), posTicks / kTicksPerSecond);
            restartPending_ = true;
            quietReady_ = false; // the group is waiting for this one: say Ready when the stream is up
            seekIssuedAtMs_ = nowMs;
        }
    } else if (command == "Stop") {
        state_ = GroupState::Idle;
        group_.state = state_;
        refValid_ = false;
        scheduled_ = Scheduled();
        loadedId_.clear();
        pushAction(PlayerAction::Kind::Stop);
    }
}

void Engine::onRestDone(const std::string& tag, int status, const std::string& body, double /*nowMs*/) {
    const bool ok = status >= 200 && status < 300;
    if (tag == "list") {
        listPending_ = false;
        if (ok && parseGroupList(body, groups_)) {
            groupsLoaded_ = true;
        } else if (status == 401 || status == 403) {
            notice("This user is not allowed to use SyncPlay");
        } else {
            notice(status == 0 ? "Could not reach the server" : "Could not load the groups (" + std::to_string(status) + ")");
        }
    } else if (tag == "create") {
        if (!ok) notice(status == 403 ? "This user is not allowed to create groups" : "Could not create the group (" + std::to_string(status) + ")");
    } else if (tag == "join") {
        if (!ok) {
            notice(status == 404 ? "That group does not exist any more" : status == 403 ? "This user is not allowed to join groups"
                                                                                          : "Could not join the group (" + std::to_string(status) + ")");
            if (status == 404) refreshGroups();
        }
    } else if (tag == "queue") {
        if (!ok) notice("The group did not accept that (" + std::to_string(status) + ")");
    }
}

void Engine::onUtcTime(const std::string& body, double t0, double t3) {
    timeReqPending_ = false;
    if (body.empty()) return;
    cJSON* root = cJSON_Parse(body.c_str());
    if (!root) return;
    double t1 = 0.0, t2 = 0.0;
    if (parseIsoUtc(str(root, "RequestReceptionTime"), t1) && parseIsoUtc(str(root, "ResponseTransmissionTime"), t2)) {
        time_.addSample(t0, t1, t2, t3);
        if (deferred_.active && time_.ready()) {
            deferred_.active = false;
            queueRequest("cmd", "POST", deferred_.path,
                         "{\"When\":" + jsonQuote(formatIsoUtc(time_.serverNow(t3))) + ",\"PositionTicks\":" + ticks(deferred_.positionTicks) +
                             ",\"IsPlaying\":" + (deferred_.isPlaying ? "true" : "false") + ",\"PlaylistItemId\":" + jsonQuote(deferred_.playlistItemId) + "}");
        }
    }
    cJSON_Delete(root);
}

// ---- Engine: what the user asks for ----------------------------------------------------------------------

void Engine::refreshGroups() {
    queueRequest("list", "GET", "/SyncPlay/List");
    listPending_ = true;
}

void Engine::createGroup(const std::string& name) {
    queueRequest("create", "POST", "/SyncPlay/New", "{\"GroupName\":" + jsonQuote(name) + "}");
}

void Engine::joinGroup(const std::string& groupId) {
    queueRequest("join", "POST", "/SyncPlay/Join", "{\"GroupId\":" + jsonQuote(groupId) + "}");
}

void Engine::leaveGroup() {
    if (!inGroup_) return;
    queueRequest("leave", "POST", "/SyncPlay/Leave");
    clearGroup();
    pushAction(PlayerAction::Kind::Stop);
    rejoinAfterReconnect_ = false;
}

void Engine::startQueue(const std::vector<std::string>& itemIds, int index, double startSeconds, double /*nowMs*/) {
    if (!inGroup_ || itemIds.empty()) return;
    if (index < 0 || (size_t)index >= itemIds.size()) index = 0;
    std::string ids;
    for (size_t i = 0; i < itemIds.size(); i++) ids += (i ? "," : "") + jsonQuote(itemIds[i]);
    queueRequest("queue", "POST", "/SyncPlay/SetNewQueue",
                 "{\"PlayingQueue\":[" + ids + "],\"PlayingItemPosition\":" + std::to_string(index) +
                     ",\"StartPositionTicks\":" + ticks(secondsToTicks(startSeconds)) + "}");
}

void Engine::queueItems(const std::vector<std::string>& itemIds, bool next) {
    if (!inGroup_ || itemIds.empty()) return;
    std::string ids;
    for (size_t i = 0; i < itemIds.size(); i++) ids += (i ? "," : "") + jsonQuote(itemIds[i]);
    queueRequest("queue", "POST", "/SyncPlay/Queue",
                 "{\"ItemIds\":[" + ids + "],\"Mode\":" + jsonQuote(next ? "QueueNext" : "Queue") + "}");
}

void Engine::requestPause(double) { if (inGroup_) queueRequest("cmd", "POST", "/SyncPlay/Pause"); }
void Engine::requestUnpause(double) { if (inGroup_) queueRequest("cmd", "POST", "/SyncPlay/Unpause"); }
void Engine::requestStop() { if (inGroup_) queueRequest("cmd", "POST", "/SyncPlay/Stop"); }

void Engine::requestTogglePause(double nowMs) {
    if (state_ == GroupState::Playing) requestPause(nowMs);
    else requestUnpause(nowMs);
}

void Engine::requestSeek(double seconds, double) {
    if (!inGroup_) return;
    queueRequest("cmd", "POST", "/SyncPlay/Seek", "{\"PositionTicks\":" + ticks(secondsToTicks(seconds)) + "}");
}

void Engine::requestNext() {
    const QueueEntry* cur = queue_.current();
    if (!inGroup_ || !cur) return;
    queueRequest("cmd", "POST", "/SyncPlay/NextItem", "{\"PlaylistItemId\":" + jsonQuote(cur->playlistItemId) + "}");
}

void Engine::requestPrevious() {
    const QueueEntry* cur = queue_.current();
    if (!inGroup_ || !cur) return;
    queueRequest("cmd", "POST", "/SyncPlay/PreviousItem", "{\"PlaylistItemId\":" + jsonQuote(cur->playlistItemId) + "}");
}

void Engine::requestSetItem(const std::string& playlistItemId) {
    if (!inGroup_) return;
    queueRequest("cmd", "POST", "/SyncPlay/SetPlaylistItem", "{\"PlaylistItemId\":" + jsonQuote(playlistItemId) + "}");
}

void Engine::requestRepeat(const std::string& mode) {
    if (inGroup_) queueRequest("cmd", "POST", "/SyncPlay/SetRepeatMode", "{\"Mode\":" + jsonQuote(mode) + "}");
}

void Engine::requestShuffle(bool on) {
    if (inGroup_) queueRequest("cmd", "POST", "/SyncPlay/SetShuffleMode", std::string("{\"Mode\":") + (on ? "\"Shuffle\"" : "\"Sorted\"") + "}");
}

void Engine::rejoinCurrent(double nowMs) {
    const QueueEntry* cur = queue_.current();
    if (!inGroup_ || !cur) return;
    double seconds = (double)queue_.startPositionTicks / kTicksPerSecond;
    if (state_ == GroupState::Playing && refValid_)
        seconds = refPositionTicks_ / kTicksPerSecond + std::max(0.0, time_.serverNow(nowMs) - refServerMs_) / 1000.0;
    loadedId_ = cur->playlistItemId;
    scheduled_ = Scheduled();
    restartPending_ = false;
    quietReady_ = false;
    seekIssuedAtMs_ = -1.0;
    wasPlaying_ = (state_ == GroupState::Playing) || queue_.isPlaying;
    pushAction(PlayerAction::Kind::Load, cur->itemId, seconds);
}

// ---- Engine: from the Player -----------------------------------------------------------------------------

void Engine::sendBufferingOrReady(const char* path, const PlayerView& v, double nowMs, bool isPlaying) {
    const int64_t pos = secondsToTicks(v.positionSeconds);
    if (!time_.ready()) {
        // The request carries a server time; without a clock offset it would be wrong. Send it as soon as we have one.
        deferred_.active = true;
        deferred_.path = path;
        deferred_.positionTicks = pos;
        deferred_.isPlaying = isPlaying;
        deferred_.playlistItemId = loadedId_;
        return;
    }
    queueRequest("cmd", "POST", path,
                 "{\"When\":" + jsonQuote(formatIsoUtc(time_.serverNow(nowMs))) + ",\"PositionTicks\":" + ticks(pos) +
                     ",\"IsPlaying\":" + (isPlaying ? "true" : "false") + ",\"PlaylistItemId\":" + jsonQuote(loadedId_) + "}");
}

void Engine::playerReady(const PlayerView& v, double nowMs) {
    if (!inGroup_ || loadedId_.empty()) return;
    restartPending_ = false;
    if (seekIssuedAtMs_ >= 0.0) {
        // How long a restart really takes here: used to aim a correction a little ahead of the group.
        const double took = (nowMs - seekIssuedAtMs_) / 1000.0;
        restartCostSeconds_ = std::max(0.5, std::min(10.0, 0.5 * restartCostSeconds_ + 0.5 * took));
        seekIssuedAtMs_ = -1.0;
    }
    // A rebuffer recovers by itself and would start playing at once; unless the group is already playing,
    // keep holding until it says go.
    if (state_ != GroupState::Playing) pushAction(PlayerAction::Kind::Pause);
    note(std::string("ready: state=") + stateName(state_) + (quietReady_ ? " quiet" : "") + (scheduled_.kind != Scheduled::Kind::None ? " scheduled" : ""));
    if (quietReady_) { // our own correction: the group is not waiting for it
        quietReady_ = false;
        // ...unless it is waiting after all (somebody seeked or buffered meanwhile): then this member may be the one
        // it waits for, and staying silent would hold everybody up for good.
        if (state_ == GroupState::Waiting) {
            sendBufferingOrReady("/SyncPlay/Ready", v, nowMs, readyIsPlaying());
            return;
        }
        // A local restart (track or quality change) comes back held at the start; with nothing scheduled the
        // group is simply playing, so carry on. Engine corrections always leave a Resume scheduled.
        if (state_ == GroupState::Playing && scheduled_.kind == Scheduled::Kind::None) pushAction(PlayerAction::Kind::Resume);
        return;
    }
    sendBufferingOrReady("/SyncPlay/Ready", v, nowMs, readyIsPlaying());
}

void Engine::localRestart() {
    // The stream is restarted for a reason of the user's own (audio track, subtitles, quality): the group is not
    // waiting for it, so the next playerReady() must not report Ready.
    if (inGroup_ && !loadedId_.empty()) quietReady_ = true;
}

void Engine::playerBuffering(const PlayerView& v, double nowMs) {
    if (!inGroup_ || loadedId_.empty()) return;
    // Only a Player that was running makes the group wait; one that is held at the start is already being waited for.
    if (state_ != GroupState::Playing) return;
    sendBufferingOrReady("/SyncPlay/Buffering", v, nowMs, true);
}

void Engine::playerEnded() {
    if (!inGroup_ || loadedId_.empty()) return;
    // Every member sends this; the server only acts on the first, because the id names the entry that ended.
    queueRequest("cmd", "POST", "/SyncPlay/NextItem", "{\"PlaylistItemId\":" + jsonQuote(loadedId_) + "}");
}

void Engine::playerLeft() {
    loadedId_.clear();
    scheduled_ = Scheduled();
    restartPending_ = false;
    quietReady_ = false;
    seekIssuedAtMs_ = -1.0;
    watching_ = false;
    for (size_t i = actions_.size(); i-- > 0;)
        if (actions_[i].kind != PlayerAction::Kind::Load && actions_[i].kind != PlayerAction::Kind::Stop)
            actions_.erase(actions_.begin() + (long)i);
}

void Engine::syncIgnoreWait(bool /*watching*/) {
    if (!inGroup_) return;
    // Not on the item (browsing, or still loading it): never hold the group up for us.
    const bool want = settings_.ignoreWait || loadedId_.empty();
    if ((int)want == ignoreWaitSent_) return;
    ignoreWaitSent_ = (int)want;
    queueRequest("cmd", "POST", "/SyncPlay/SetIgnoreWait", std::string("{\"IgnoreWait\":") + (want ? "true" : "false") + "}");
}

void Engine::tick(const PlayerView& v, double nowMs) {
    watching_ = v.watching;

    if (connected_ && !timeReqPending_ && nowMs - lastTimeReqMs_ >= (timeBurst_ > 0 ? 400.0 : kTimeSyncEveryMs)) {
        queueRequest("time", "GET", "/GetUtcTime");
        timeReqPending_ = true;
        lastTimeReqMs_ = nowMs;
        if (timeBurst_ > 0) timeBurst_--;
    }
    if (inGroup_ && time_.ready() && nowMs - lastPingMs_ >= kPingEveryMs) {
        lastPingMs_ = nowMs;
        queueRequest("cmd", "POST", "/SyncPlay/Ping", "{\"Ping\":" + std::to_string((long long)std::llround(time_.rttMs() / 2.0)) + "}");
    }
    syncIgnoreWait(v.watching);

    if (!inGroup_ || !v.watching || loadedId_.empty() || restartPending_) return;
    const double serverNow = time_.serverNow(nowMs);

    if (scheduled_.kind != Scheduled::Kind::None && v.ready) {
        const double due = scheduled_.whenServerMs - settings_.leadMs;
        if (serverNow >= due) {
            const double posSeconds = (double)scheduled_.positionTicks / kTicksPerSecond;
            if (scheduled_.kind == Scheduled::Kind::Resume) {
                // Where the group is by now: its position at `when`, plus however long ago `when` was.
                const double expected = posSeconds + std::max(0.0, serverNow - scheduled_.whenServerMs) / 1000.0;
                if (!scheduled_.seeked && std::fabs(expected - v.positionSeconds) > kResyncSeconds) {
                    // Too far from the group to just start: restart the stream a little ahead of it (it takes a
                    // while to come up), then start. Once per command, so this can never loop.
                    pushAction(PlayerAction::Kind::Seek, std::string(), expected + restartCostSeconds_);
                    scheduled_.seeked = true;
                    quietReady_ = true;
                    restartPending_ = true;
                    seekIssuedAtMs_ = nowMs;
                    return;
                }
                pushAction(PlayerAction::Kind::Resume);
            } else { // Pause
                pushAction(PlayerAction::Kind::Pause);
                if (std::fabs(posSeconds - v.positionSeconds) > kResyncSeconds) {
                    pushAction(PlayerAction::Kind::Seek, std::string(), posSeconds);
                    quietReady_ = true;
                    restartPending_ = true;
                    seekIssuedAtMs_ = nowMs;
                }
            }
            scheduled_ = Scheduled();
        }
        return;
    }

    // Safety net: the group plays but this player sits held with nothing scheduled to start it (a command that was
    // overtaken, a Resume lost to a restart). Waiting for one that is not coming would leave it frozen for good.
    if (state_ == GroupState::Playing && scheduled_.kind == Scheduled::Kind::None && v.ready && v.paused) {
        if (heldSinceMs_ < 0.0) heldSinceMs_ = nowMs;
        if (nowMs - heldSinceMs_ >= 1500.0) {
            heldSinceMs_ = -1.0;
            note("held while the group plays: starting");
            if (refValid_) {
                const double expected = refPositionTicks_ / kTicksPerSecond + std::max(0.0, serverNow - refServerMs_) / 1000.0;
                if (std::fabs(expected - v.positionSeconds) > kResyncSeconds) {
                    pushAction(PlayerAction::Kind::Seek, std::string(), expected + restartCostSeconds_);
                    scheduled_ = Scheduled();
                    scheduled_.kind = Scheduled::Kind::Resume;
                    scheduled_.whenServerMs = serverNow;
                    scheduled_.positionTicks = secondsToTicks(expected);
                    scheduled_.seeked = true;
                    quietReady_ = true;
                    restartPending_ = true;
                    seekIssuedAtMs_ = nowMs;
                    return;
                }
            }
            pushAction(PlayerAction::Kind::Resume);
        }
    } else {
        heldSinceMs_ = -1.0;
    }

    // Drift: while the group plays, the position should follow the group's timeline.
    if (settings_.driftSeekSeconds > 0.0 && state_ == GroupState::Playing && refValid_ && scheduled_.kind == Scheduled::Kind::None &&
        v.ready && !v.paused && nowMs - lastDriftFixMs_ >= kDriftCooldownMs) {
        const double expected = refPositionTicks_ / kTicksPerSecond + std::max(0.0, serverNow - refServerMs_) / 1000.0;
        if (std::fabs(expected - v.positionSeconds) > settings_.driftSeekSeconds) {
            lastDriftFixMs_ = nowMs;
            pushAction(PlayerAction::Kind::Seek, std::string(), expected + restartCostSeconds_);
            scheduled_ = Scheduled();
            scheduled_.kind = Scheduled::Kind::Resume;
            scheduled_.whenServerMs = serverNow;
            scheduled_.positionTicks = secondsToTicks(expected);
            scheduled_.seeked = true; // start as soon as the stream is back, without a second restart
            quietReady_ = true;
            restartPending_ = true;
            seekIssuedAtMs_ = nowMs;
        }
    }
}

} // namespace syncplay
