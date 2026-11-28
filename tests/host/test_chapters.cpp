// Chapter navigation rules (chapters.h): tidying a server's list, and where Next / Previous land.
#include "check.h"
#include "chapters.h"
#include "seek.h"

using namespace chapters;

static List make(std::initializer_list<double> starts) {
    List l;
    int i = 1;
    for (double s : starts) l.push_back({s, "Ch " + std::to_string(i++)});
    return l;
}

int main() {
    // --- tidy ---
    {
        List l = make({300, 0, 600, 150});
        tidy(l, 1800);
        CHECK_EQ((int)l.size(), 4);
        CHECK_NEAR(l[0].startSeconds, 0, 1e-9);
        CHECK_NEAR(l[1].startSeconds, 150, 1e-9);
        CHECK_NEAR(l[2].startSeconds, 300, 1e-9);
        CHECK_NEAR(l[3].startSeconds, 600, 1e-9);
        CHECK_STR(l[1].name, "Ch 4"); // names travel with their chapters when sorted
    }
    {   // bad entries are dropped, near-duplicates merged (the earlier one wins, keeping a name if it had none)
        List l = {{0, ""}, {0.4, "Named dup"}, {-5, "neg"}, {NAN, "nan"}, {INFINITY, "inf"}, {100, "A"}, {2000, "past end"}, {1798, "in end guard"}};
        tidy(l, 1800);
        CHECK_EQ((int)l.size(), 2);
        CHECK_STR(l[0].name, "Named dup");
        CHECK_NEAR(l[1].startSeconds, 100, 1e-9);
    }
    {   // unknown duration: nothing is cut off at the end
        List l = make({0, 100, 99999});
        tidy(l, 0);
        CHECK_EQ((int)l.size(), 3);
    }
    {   // empty stays empty and is not navigable; so is a single chapter
        List l;
        tidy(l, 100);
        CHECK(!navigable(l));
        List one = make({0});
        tidy(one, 100);
        CHECK(!navigable(one));
        CHECK(navigable(make({0, 60})));
    }

    // --- next ---
    const List c = make({0, 100, 200, 300}); // a 400 s item
    double t = -1;
    CHECK(nextStart(c, 0, t));    CHECK_NEAR(t, 100, 1e-9);
    CHECK(nextStart(c, 50, t));   CHECK_NEAR(t, 100, 1e-9);  // inside a chapter: the following one
    CHECK(nextStart(c, 100, t));  CHECK_NEAR(t, 200, 1e-9);  // exactly on a start: still the following one
    CHECK(nextStart(c, 199.5, t)); CHECK_NEAR(t, 300, 1e-9); // within the slack of 200: counts as on it (see below)
    CHECK(nextStart(c, 250, t));  CHECK_NEAR(t, 300, 1e-9);
    t = -1;
    CHECK(!nextStart(c, 300, t)); CHECK_NEAR(t, -1, 1e-9);   // last chapter: nothing, `out` untouched
    CHECK(!nextStart(c, 390, t));
    // Landing a hair before / after a chapter start after a transcode restart must not make Next repeat it.
    CHECK(nextStart(c, 99.8, t));  CHECK_NEAR(t, 200, 1e-9); // landed 0.2 s early on chapter 2
    CHECK(nextStart(c, 100.4, t)); CHECK_NEAR(t, 200, 1e-9); // landed 0.4 s late
    // A list that does not start at 0: before its first marker, Next goes to the first one.
    {
        const List late = make({30, 100});
        CHECK(nextStart(late, 0, t)); CHECK_NEAR(t, 30, 1e-9);
        CHECK(nextStart(late, 10, t)); CHECK_NEAR(t, 30, 1e-9);
    }

    // --- previous ---
    CHECK_NEAR(previousStart(c, 250), 200, 1e-9); // deep in a chapter: restart it
    CHECK_NEAR(previousStart(c, 203.5), 200, 1e-9);
    CHECK_NEAR(previousStart(c, 202.9), 100, 1e-9); // within 3 s of its start: the chapter before
    CHECK_NEAR(previousStart(c, 200), 100, 1e-9);
    CHECK_NEAR(previousStart(c, 199.6), 100, 1e-9); // landed just before 200 -> counts as chapter 3 -> chapter 2
    CHECK_NEAR(previousStart(c, 150), 100, 1e-9);
    CHECK_NEAR(previousStart(c, 105), 100, 1e-9);
    CHECK_NEAR(previousStart(c, 2), 0, 1e-9);     // first chapter: its start
    CHECK_NEAR(previousStart(c, 50), 0, 1e-9);
    CHECK_NEAR(previousStart(c, 0), 0, 1e-9);
    CHECK_NEAR(previousStart(make({30, 100}), 10), 0, 1e-9); // before the first marker: the beginning
    CHECK_NEAR(previousStart(make({30, 100}), 31), 30, 1e-9);

    // Hopping repeatedly from a pending target (as PlaybackControl does) steps one chapter at a time.
    {
        double pos = 250;
        for (double expect : {300.0}) { CHECK(nextStart(c, pos, t)); CHECK_NEAR(t, expect, 1e-9); pos = t; }
        CHECK(!nextStart(c, pos, t));
        pos = 250;
        for (double expect : {200.0, 100.0, 0.0, 0.0}) { pos = previousStart(c, pos); CHECK_NEAR(pos, expect, 1e-9); }
    }

    // Every chapter start tidy() lets through is a place clampSeek() leaves alone, so a hop lands exactly there.
    {
        List l = make({0, 100, 1790, 1796});
        tidy(l, 1800);
        for (const Chapter& ch : l) CHECK_NEAR(clampSeek(ch.startSeconds, 0.0, 1800), ch.startSeconds, 1e-9);
        CHECK_EQ((int)l.size(), 3); // 1796 is inside the last 5 s: not offered
    }

    // --- HopCollector: presses are collected, then become one seek ---
    {
        HopCollector h;
        double tgt = -1;
        CHECK(!h.pending());
        CHECK(!h.due(1e9, 600)); // nothing collected: never due

        // Three Next presses 100 ms apart from position 50 -> chapters 100, 200, 300, committed once, 600 ms after the last.
        CHECK(h.hop(c, 1, 50, 1000, tgt)); CHECK_NEAR(tgt, 100, 1e-9);
        CHECK(h.hop(c, 1, 55 /* position is ignored while collecting */, 1100, tgt)); CHECK_NEAR(tgt, 200, 1e-9);
        CHECK(h.hop(c, 1, 60, 1200, tgt)); CHECK_NEAR(tgt, 300, 1e-9);
        CHECK(h.pending());
        CHECK(!h.due(1799, 600));
        CHECK(h.due(1800, 600));
        CHECK_NEAR(h.take(), 300, 1e-9);
        CHECK(!h.pending());
        CHECK(!h.due(5000, 600)); // consumed: no second seek from the same presses
        // A fourth Next while collecting at the last chapter says no and keeps the target.
        CHECK(h.hop(c, 1, 250, 0, tgt));
        CHECK(!h.hop(c, 1, 250, 10, tgt)); // 300 is last
        CHECK(h.pending()); CHECK_NEAR(h.take(), 300, 1e-9);

        // Next in the last chapter with nothing collected: refused, nothing pending (no accidental seek).
        CHECK(!h.hop(c, 1, 350, 0, tgt));
        CHECK(!h.pending());

        // Previous presses chain back one chapter at a time, then stop at the start.
        CHECK(h.hop(c, -1, 250, 0, tgt)); CHECK_NEAR(tgt, 200, 1e-9);
        CHECK(h.hop(c, -1, 250, 50, tgt)); CHECK_NEAR(tgt, 100, 1e-9);
        CHECK(h.hop(c, -1, 250, 100, tgt)); CHECK_NEAR(tgt, 0, 1e-9);
        CHECK(h.hop(c, -1, 250, 150, tgt)); CHECK_NEAR(tgt, 0, 1e-9);
        // Next after Previous reverses from the collected target, not the position.
        CHECK(h.hop(c, 1, 250, 200, tgt)); CHECK_NEAR(tgt, 100, 1e-9);
        // A skip pressed meanwhile cancels the collected hops.
        h.cancel();
        CHECK(!h.pending());
        CHECK(!h.due(1e9, 600));
        // The wait restarts with every press (a slow third press is not committed early).
        CHECK(h.hop(c, 1, 0, 0, tgt));
        CHECK(h.hop(c, 1, 0, 500, tgt));
        CHECK(!h.due(1000, 600));
        CHECK(h.due(1100, 600));
    }

    // --- label ---
    CHECK_STR(label(c, 1), "Chapter 2 / 4  Ch 2");
    CHECK_STR(label(List{{0, ""}, {10, ""}}, 0), "Chapter 1 / 2");
    CHECK_STR(label(c, -1), "");
    CHECK_STR(label(c, 4), "");
    CHECK_EQ(indexAt(c, 100), 1);
    CHECK_EQ(indexAt(c, 99.5), 1);
    CHECK_EQ(indexAt(c, 98.9), 0);
    CHECK_EQ(indexAt(List{}, 5), -1);

    return check::finish("test_chapters");
}
