#pragma once
#include <chrono>

// The first frame of each running interval is due immediately. Count only
// frames in that interval so time spent paused never becomes frame debt.
class FrameClock {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    explicit FrameClock(double fps) : fps(fps) {}

    void pause() { stopped = true; }
    void resume(Time now) {
        start = now;
        frames = 0;
        stopped = false;
    }
    bool paused() const { return stopped; }
    bool due(Time now) const { return !stopped && now >= deadline(); }
    void advance() { ++frames; }
    Time deadline() const {
        auto offset = std::chrono::duration<double>(frames / fps);
        return start + std::chrono::duration_cast<Clock::duration>(offset);
    }

private:
    const double fps;
    Time start{};
    int frames = 0;
    bool stopped = false;
};
