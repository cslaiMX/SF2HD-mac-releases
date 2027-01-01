#include "../src/app/audio_buffer.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>

namespace {
constexpr double fps = 59.63;
constexpr size_t block = 805;
constexpr double rate = fps * block;
constexpr int hz = 48000;

struct Simulation {
    PcmBuffer audio{rate};
    std::array<int16_t, 2 * block> input{};
    std::array<int16_t, 2 * 4096> output{};
    int now = 0, produced = 0, previous = 0, maxStep = 0;

    void produce() {
        while (produced * (hz / fps) <= now) {
            for (size_t i = 0; i < block; ++i) {
                // A continuous triangle wave with opposing stereo channels.
                int t = (produced * block + i) % 800;
                input[2 * i] = 12000 - 60 * std::abs(t - 400);
                input[2 * i + 1] = -input[2 * i];
            }
            audio.push(input.data(), block);
            ++produced;
        }
    }

    void callback(int frames = 512) {
        audio.read(output.data(), frames);
        for (int i = 0; i < frames; ++i) {
            int left = output[2 * i];
            assert(left == -output[2 * i + 1]);
            maxStep = std::max(maxStep, std::abs(left - previous));
            previous = left;
        }
        assert(maxStep < 300);
        now += frames;
    }

    void recover(const char* name) {
        double low = 100, high = 0, total = 0;
        for (int i = 0; i < 200; ++i) {
            produce();
            callback();
            double fill = audio.fillMs();
            if (i < 20) continue;
            if (fill < 40 || fill > 70) {
                fprintf(stderr, "%s: callback %d, fill %.2f ms\n", name, i, fill);
                std::abort();
            }
            low = std::min(low, fill);
            high = std::max(high, fill);
            total += fill;
        }
        printf("%s: after %.1f ms, fill %.2f..%.2f ms, mean %.2f ms\n",
               name, 1000.0 * 20 * 512 / hz, low, high, total / 180);
    }
};
}

int main() {
    Simulation sim;
    sim.now = hz / 2;
    sim.produce();
    assert(sim.audio.overflows(true) > 0);
    sim.callback();
    assert(sim.audio.fillMs() == 0);
    assert(std::all_of(sim.output.begin(), sim.output.begin() + 1024, [](int16_t v) { return v == 0; }));
    sim.recover("device delayed 500 ms");

    sim.produce();
    sim.callback(4096);
    assert(sim.audio.underflows(false) > 0);
    sim.recover("4096-frame callback");

    auto before = sim.audio.underflows(false);
    const int resume = sim.now + hz / 10;
    while (sim.now < resume) sim.callback(std::min(512, resume - sim.now));
    assert(sim.audio.underflows(false) > before);
    sim.recover("simulation paused 100 ms, then caught up");

    sim.now += hz / 2;
    sim.produce();
    assert(sim.audio.overflows(false) > 0);
    sim.recover("callback paused 500 ms");
    printf("startup underflows=%llu overflows=%llu, steady underflows=%llu overflows=%llu\n",
           sim.audio.underflows(true), sim.audio.overflows(true),
           sim.audio.underflows(false), sim.audio.overflows(false));
    printf("mean=%.2f ms peak=%.2f ms, stereo OK, max step=%d\n",
           sim.audio.averageMs(), sim.audio.peakMs(), sim.maxStep);

    Simulation drift;
    drift.recover("normal startup");
    double low = 100, high = 0;
    for (int i = 0; i < 300 * hz / 512; ++i) {
        drift.produce();
        drift.callback();
        low = std::min(low, drift.audio.fillMs());
        high = std::max(high, drift.audio.fillMs());
    }
    assert(low >= 40 && high <= 70);
    assert(!drift.audio.underflows(false) && !drift.audio.overflows(false));
    printf("300 s at %.2f -> %d Hz: fill %.2f..%.2f ms, no steady errors, stereo OK\n",
           rate, hz, low, high);
}
