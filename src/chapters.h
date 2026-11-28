// chapters.h -- a video's chapter markers and where "previous / next chapter" lands.
//
// Pure logic with no wut/Jellyfin includes (same split as seek.h), so the rules
// are host-tested; JellyfinClient::getVideoInfo fills the list from the item's
// "Chapters" array and PlaybackControl (main.cpp) asks it where to seek. The
// seek itself is the ordinary PlayerCommand::SeekTo, which restarts the
// transcode at that position -- chapters add no seeking mechanism of their own.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace chapters {

struct Chapter {
    double startSeconds = 0.0;
    std::string name; // may be empty: many files have unnamed chapters
};

// Sorted by start, strictly increasing (see tidy()).
using List = std::vector<Chapter>;

// Pressing Previous more than this far into a chapter goes to that chapter's own
// start; within it, to the chapter before. The convention of music players and
// of "previous track" in Ufin's own music queue (3 s).
constexpr double kRestartWithinSeconds = 3.0;

// A restarted transcode does not land on the exact second asked for: the clock
// can start a fraction before or after the chapter's start. Positions this close
// to a chapter boundary count as being on it, so that after hopping to a
// chapter, Next does not pick the chapter just arrived at again and Previous does
// not treat "0.2 s before the start" as "the end of the chapter before".
constexpr double kBoundarySlackSeconds = 1.0;

// Chapters closer together than this are one marker (a duplicate from a
// malformed file); the earlier one wins.
constexpr double kMinSpacingSeconds = 1.0;

// Matches seek.h's clampSeek(): a seek never lands closer than this to the end.
// A chapter that starts in that last stretch cannot be reached, so it is not
// offered (otherwise Next would land on a place that is not a chapter).
constexpr double kEndGuardSeconds = 5.0;

// Puts a list read from the server into the shape the rest of this file relies
// on: drops negative / non-finite starts and chapters past the end, sorts by
// start, and merges near-duplicates. `durationSeconds` 0 = unknown (no upper
// limit). Servers are not trusted to send them in order.
inline void tidy(List& list, double durationSeconds) {
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const Chapter& c) {
                                  if (!std::isfinite(c.startSeconds) || c.startSeconds < 0.0) return true;
                                  return durationSeconds > 0.0 && c.startSeconds >= durationSeconds - kEndGuardSeconds;
                              }),
               list.end());
    std::stable_sort(list.begin(), list.end(),
                     [](const Chapter& a, const Chapter& b) { return a.startSeconds < b.startSeconds; });
    List out;
    for (Chapter& c : list) {
        if (!out.empty() && c.startSeconds - out.back().startSeconds < kMinSpacingSeconds) {
            if (out.back().name.empty()) out.back().name = c.name; // keep a name if only the duplicate had one
            continue;
        }
        out.push_back(std::move(c));
    }
    list = std::move(out);
}

// Chapter navigation needs at least two markers: a lone "chapter 1" gives
// nothing to hop between, so the controls stay hidden.
inline bool navigable(const List& list) { return list.size() >= 2; }

// Index of the chapter `position` is in (the last one starting at or before it,
// with kBoundarySlackSeconds of tolerance), or -1 before the first chapter.
inline int indexAt(const List& list, double position) {
    int found = -1;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].startSeconds <= position + kBoundarySlackSeconds) found = (int)i;
        else break;
    }
    return found;
}

// Where Next goes: the start of the following chapter. False when there is none
// (already in the last chapter), leaving `out` untouched.
inline bool nextStart(const List& list, double position, double& out) {
    const int cur = indexAt(list, position);
    if ((size_t)(cur + 1) >= list.size()) return false;
    out = list[(size_t)(cur + 1)].startSeconds;
    return true;
}

// Where Previous goes. Deep into a chapter it restarts that chapter; near its
// start it goes to the chapter before; in the first chapter it goes to its
// start (the beginning of the video, normally). Always has an answer.
inline double previousStart(const List& list, double position) {
    const int cur = indexAt(list, position);
    if (cur < 0) return 0.0; // before the first marker (it does not start at 0)
    const double start = list[(size_t)cur].startSeconds;
    if (position - start > kRestartWithinSeconds || cur == 0) return start;
    return list[(size_t)(cur - 1)].startSeconds;
}

// Collects chapter hops for a moment before they become one seek, the way the
// -10 / +30 skips are collected: pressing Next three times lands three chapters on
// with a single transcode restart instead of three, and every press is worked out
// from the chapter the previous press chose -- not from the playback position,
// which does not move until the stream restarts. Times are plain milliseconds
// from any monotonic clock, so this stays free of platform headers.
class HopCollector {
public:
    // One press. `dir` > 0 is Next, otherwise Previous. `position` is where playback is now (used only when
    // nothing is collected yet). Returns false -- and changes nothing -- when there is nowhere to go (Next in the
    // last chapter); otherwise sets `target` to the chapter start the hop is now aimed at.
    bool hop(const List& list, int dir, double position, double nowMs, double& target) {
        const double from = pending_ ? target_ : position;
        double to = 0.0;
        if (dir > 0) {
            if (!nextStart(list, from, to)) return false;
        } else {
            to = previousStart(list, from);
        }
        pending_ = true;
        target_ = to;
        lastPressMs_ = nowMs;
        target = to;
        return true;
    }

    bool pending() const { return pending_; }

    // True once `commitMs` have passed since the last press, i.e. the seek should be made now.
    bool due(double nowMs, double commitMs) const { return pending_ && nowMs - lastPressMs_ >= commitMs; }

    // Hands over the collected target and clears it (call when due()).
    double take() {
        pending_ = false;
        return target_;
    }

    // Forget what was collected (another kind of seek took over).
    void cancel() { pending_ = false; }

private:
    bool pending_ = false;
    double target_ = 0.0;
    double lastPressMs_ = 0.0;
};

// "Chapter 3 / 12  Opening" for the HUD; the name part is left out when the
// chapter has none. `index` is 0-based and must be valid.
inline std::string label(const List& list, int index) {
    if (index < 0 || (size_t)index >= list.size()) return std::string();
    std::string s = "Chapter " + std::to_string(index + 1) + " / " + std::to_string(list.size());
    if (!list[(size_t)index].name.empty()) s += "  " + list[(size_t)index].name;
    return s;
}

} // namespace chapters
