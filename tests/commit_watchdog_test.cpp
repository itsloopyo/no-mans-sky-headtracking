// The November 2026 update put a front screen ahead of the save list, and the
// engine asks for the camera there, which the watchdog took for being in the
// world: 25 seconds on a menu logged an ERROR saying head tracking was dead.
#include "camera/commit_watchdog.h"

#include <cstdio>

using NMSHT::CommitWatchdog;
using Verdict = NMSHT::CommitWatchdog::Verdict;

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::printf("FAIL: %s\n", what);
}
}  // namespace

int main() {
    {
        CommitWatchdog w(25000);
        Verdict v = Verdict::Waiting;
        for (int i = 0; i < 4000; ++i) v = w.Tick(false, false, 250);
        Check(v == Verdict::Waiting, "any time on a menu is still waiting");
        for (int i = 0; i < 99; ++i) v = w.Tick(true, false, 250);
        Check(v == Verdict::Waiting, "under 25 seconds in the world is still waiting");
        v = w.Tick(true, false, 250);
        Check(v == Verdict::Stalled, "25 seconds in the world with no commit is a stall");
    }
    {
        CommitWatchdog w(25000);
        for (int i = 0; i < 60; ++i) w.Tick(true, false, 250);
        for (int i = 0; i < 400; ++i) w.Tick(false, false, 250);
        Verdict v = Verdict::Waiting;
        for (int i = 0; i < 39; ++i) v = w.Tick(true, false, 250);
        Check(v == Verdict::Waiting, "time on a menu between two spells in the world does not count");
        Check(w.Tick(true, false, 250) == Verdict::Stalled, "the two spells in the world add up");
    }
    {
        CommitWatchdog w(25000);
        Check(w.Tick(true, true, 250) == Verdict::Committed, "a commit ends the watch");
        Check(w.Tick(false, true, 250) == Verdict::Committed, "a commit ends the watch on a menu too");
    }
    if (failures == 0) std::printf("commit_watchdog_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
