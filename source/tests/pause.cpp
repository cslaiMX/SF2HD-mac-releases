#include "../src/app/playback.h"
#include <CommonCrypto/CommonDigest.h>
#include <cassert>
#include <cstdio>

using namespace std::chrono_literals;

namespace {
using Digest = std::array<unsigned char, CC_SHA256_DIGEST_LENGTH>;
struct Hashes {
    Digest image, audio;
};

template<class T>
Digest hash(const std::vector<T>& data) {
    Digest result;
    CC_SHA256(data.data(), data.size() * sizeof(T), result.data());
    return result;
}

// Run the real CPS1 core on a simulated monotonic clock. Compare every
// completed frame, including the PCM before resampling and fading.
void replay(const std::string& rom, std::vector<Hashes>& reference) {
    game::Engine engine(rom);
    FrameClock clock(engine.fps());
    FrameClock::Time now{};
    clock.resume(now);
    const bool pausedRun = !reference.empty();
    int pauses = 0;
    for (int frame = 1; frame <= 3000; ++frame) {
        now = clock.deadline();
        assert(clock.due(now));
        uint32_t keys = 0;
        if (frame >= 240 && frame < 244) keys |= 1u << game::Coin;
        if (frame >= 1100 && frame < 1104) keys |= 1u << game::Start;
        if (frame >= 1400 && frame < 1404) keys |= 1u << game::LP;
        if (frame >= 2100 && frame < 2128) keys |= 1u << game::Right;
        if (frame >= 2130 && frame < 2135) keys |= 1u << game::HP;
        engine.step(keys, nullptr);
        clock.advance();
        assert(!clock.due(now + 16ms) && clock.due(now + 17ms));
        Hashes actual{hash(engine.image()), hash(engine.sound())};
        if (!pausedRun) reference.push_back(actual);
        else {
            assert(actual.image == reference.at(frame - 1).image);
            assert(actual.audio == reference.at(frame - 1).audio);
        }
        if (pausedRun && (frame == 1 || frame == 240 || frame == 2100 || frame == 2130)) {
            clock.pause();
            for (int i = 0; i < 500; ++i) {
                now += 10ms;
                assert(!clock.due(now));
            }
            clock.resume(now);
            assert(clock.due(now));
            assert(clock.deadline() == now);
            ++pauses;
        }
    }
    if (pausedRun) {
        assert(pauses == 4);
        printf("3000 frames: image SHA-256 differences=0, PCM SHA-256 differences=0\n");
        printf("4 x 5000 ms: no ticks while paused, no catch-up ticks\n");
    }
}

void audioTest() {
    constexpr double rate = 805 * 59.63;
    PcmBuffer audio(rate);
    std::array<int16_t, 805 * 2> input;
    std::array<int16_t, 512 * 2> output;
    auto push = [&](int16_t value) {
        for (size_t i = 0; i < input.size(); i += 2) {
            input[i] = value;
            input[i + 1] = -value;
        }
        audio.push(input.data(), 805);
    };
    for (int i = 0; i < 5; ++i) push(12000);
    audio.read(output.data(), 512);
    assert(output[1022] == 12000);
    audio.setPaused(true);
    for (int block = 0; block < 100; ++block) {
        audio.read(output.data(), 512);
        for (int i = 0; i < 512; ++i) {
            int expected = block == 0 && i < 128 ? 12000 * (127 - i) / 128 : 0;
            assert(output[2 * i] == expected && output[2 * i + 1] == -expected);
        }
        assert(audio.fillMs() == 0);
    }
    assert(audio.underflows(false) == 0);
    audio.setPaused(false);
    double low = 100, high = 0;
    int produced = 0;
    for (int callback = 0; callback < 500; ++callback) {
        while (produced * (48000 / 59.63) <= callback * 512) {
            push(-9000);
            ++produced;
        }
        audio.read(output.data(), 512);
        for (int i = 0; i < 512; ++i) {
            assert(output[2 * i] <= 0 && output[2 * i] == -output[2 * i + 1]);
        }
        if (callback < 20) continue;
        assert(output[1022] == -9000);
        low = std::min(low, audio.fillMs());
        high = std::max(high, audio.fillMs());
    }
    assert(low >= 40 && high <= 70);
    // A pause and resume between callbacks must also retire all old PCM.
    audio.setPaused(true);
    audio.setPaused(false);
    push(6000);
    audio.read(output.data(), 512);
    assert(audio.fillMs() == 805 * 1000 / rate);
    assert(output[0] > -9000 && output[254] == 0 && output[1022] == 0);
    printf("PCM: 128-sample fade, silence, no stale samples, stereo OK, fill %.2f..%.2f ms\n", low, high);
}

void playbackTest(const std::string& rom) {
    Options options;
    options.hd = false;
    options.rom = rom;
    options.pauseAt[3] = 300ms;
    options.frames = 12;
    std::array<FrameClock::Time, 13> times{};
    for (int i = 1; i <= options.frames; ++i) options.shotAt.insert(i);
    Playback playback(options, [&](auto, int frame) { times.at(frame) = FrameClock::Clock::now(); });
    playback.start();
    auto limit = FrameClock::Clock::now() + 5s;
    while (!playback.simulationDone) {
        assert(FrameClock::Clock::now() < limit);
        std::this_thread::sleep_for(1ms);
    }
    playback.stop();
    auto pause = times[4] - times[3];
    auto running = times[12] - times[4];
    assert(pause >= 280ms && running >= 120ms && running < 250ms);
    printf("Playback: frame 3 -> 4 %.2f ms, frame 4 -> 12 %.2f ms\n",
           std::chrono::duration<double, std::milli>(pause).count(),
           std::chrono::duration<double, std::milli>(running).count());
}

void frozenShotTest(const std::string& rom, const std::vector<Hashes>& reference) {
    Options options;
    options.hd = false;
    options.rom = rom;
    options.pauseAt[239] = 100ms;
    options.pauseAt[244] = 10s;
    std::vector<Digest> shots;
    Playback playback(options, [&](auto picture, int frame) {
        assert(frame == 0);
        shots.push_back(hash(picture->pixels));
    });
    playback.start();
    auto waitForPause = [&](int frame) {
        auto limit = FrameClock::Clock::now() + 6s;
        while (!playback.paused() || playback.completed != frame) {
            assert(FrameClock::Clock::now() < limit);
            std::this_thread::sleep_for(1ms);
        }
    };
    waitForPause(239);
    playback.pause(); // Loss of focus cancels the scheduled resume.
    std::this_thread::sleep_for(150ms);
    assert(playback.paused() && playback.completed == 239);
    auto stale = std::make_shared<game::Picture>();
    playback.shoot(stale);
    playback.togglePause(1u << game::Coin);
    auto limit = FrameClock::Clock::now() + 1s;
    while (playback.completed < 243) {
        assert(FrameClock::Clock::now() < limit);
        std::this_thread::sleep_for(1ms);
    }
    playback.inputs = 0;
    waitForPause(244);
    playback.shoot(stale);
    playback.stop();
    assert(playback.completed == 244 && shots.size() == 2);
    assert(shots[0] == reference[238].image && shots[1] == reference[243].image);
    printf("Playback: manual pause, held input, frozen shots 239 and 244, close at 244 OK\n");
}
}

int main(int argc, char** argv) {
    assert(argc == 2);
    std::vector<Hashes> reference;
    replay(argv[1], reference);
    replay(argv[1], reference);
    audioTest();
    playbackTest(argv[1]);
    frozenShotTest(argv[1], reference);
}
