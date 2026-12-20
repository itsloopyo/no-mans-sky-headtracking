#pragma once

namespace NMSHT {

// Times how long the game has been simulating the world without one camera
// commit reaching the mod. Only time spent in the simulation state counts: the
// engine commits no camera on the front screen or the save list, and a player
// can sit on either for as long as they like.
class CommitWatchdog {
public:
    enum class Verdict { Waiting, Committed, Stalled };

    explicit CommitWatchdog(int limitMs) : limitMs_(limitMs) {}

    // One poll, `stepMs` after the last.
    Verdict Tick(bool simulating, bool committed, int stepMs) {
        if (committed) return Verdict::Committed;
        if (!simulating) return Verdict::Waiting;
        elapsedMs_ += stepMs;
        return elapsedMs_ >= limitMs_ ? Verdict::Stalled : Verdict::Waiting;
    }

private:
    int limitMs_;
    int elapsedMs_ = 0;
};

}  // namespace NMSHT
