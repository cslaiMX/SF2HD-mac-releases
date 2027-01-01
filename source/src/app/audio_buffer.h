#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>

// Single producer (simulation), single consumer (AudioQueue). All positions
// and lengths count complete stereo frames, including across the ring wrap.
class PcmBuffer {
    static constexpr size_t capacity = 16384;
    static constexpr size_t fade = 128;
    using Stereo = std::array<int16_t, 2>;
    std::array<Stereo, capacity> pcm{};
    const double sourceRate;
    const double ratio;
    const size_t target;
    std::atomic<uint64_t> readPos{0}, writePos{0}, staleThrough{0};
    std::atomic<bool> started{false}, paused{false};

    // Producer statistics. Read only after stopping both threads.
    size_t peak = 0;
    uint64_t startupOverflows = 0, steadyOverflows = 0;

    // Callback state and statistics.
    bool priming = true;
    double phase = 0, correction = 0;
    Stereo last{};
    uint64_t startupUnderflows = 0, steadyUnderflows = 0;
    uint64_t totalFill = 0, callbacks = 0;

    double sample(uint64_t pos, size_t channel, double fraction) const {
        double a = pcm[pos % capacity][channel];
        double b = pcm[(pos + 1) % capacity][channel];
        return a + (b - a) * fraction;
    }

public:
    static constexpr double outputRate = 48000;
    explicit PcmBuffer(double rate)
        : sourceRate(rate), ratio(rate / outputRate), target(size_t(rate * 0.055)) {}

    // Called between simulation frames. Even a pause shorter than one callback
    // must retire the old samples. Only the consumer advances readPos.
    void setPaused(bool value) {
        if (value) staleThrough.store(writePos.load(), std::memory_order_release);
        paused.store(value, std::memory_order_release);
    }

    void push(const int16_t* input, size_t frames) {
        const auto pos = writePos.load(std::memory_order_relaxed);
        const auto used = pos - readPos.load(std::memory_order_acquire);
        if (frames > capacity - used) {
            // A gap follows this block. Only the callback can retire it.
            staleThrough.store(pos, std::memory_order_release);
            if (started.load()) ++steadyOverflows;
            else ++startupOverflows;
            return;
        }
        for (size_t i = 0; i < frames; ++i)
            pcm[(pos + i) % capacity] = {input[2 * i], input[2 * i + 1]};
        peak = std::max<size_t>(peak, used + frames);
        writePos.store(pos + frames, std::memory_order_release);
    }

    void read(int16_t* output, size_t frames) {
        if (!frames) return;
        const bool silent = paused.load(std::memory_order_acquire);
        auto pos = readPos.load(std::memory_order_relaxed);
        const auto stale = staleThrough.load(std::memory_order_acquire);
        const auto end = writePos.load(std::memory_order_acquire);
        if (stale > pos) {
            pos = stale;
            priming = true;
        }
        const size_t available = end - pos;
        const size_t wanted = std::min(capacity - target, target + size_t(frames * ratio));
        // Leave room for a second callback before the next simulation tick.
        const size_t reserve = size_t(sourceRate * 0.007);
        const bool waiting = priming && available < wanted + reserve;
        const bool trim = available > wanted + size_t(sourceRate * 0.015);
        const auto oldPos = pos;
        if (trim) pos = end - wanted - reserve;

        // Smooth the fill error over half a second, so the simulation's
        // 805-frame bursts do not modulate the playback rate every callback.
        if (priming || trim) phase = correction = 0;
        double error = double(end - pos) - wanted;
        double adjust = std::clamp(error / (2 * sourceRate), -0.01, 0.01);
        correction += (adjust - correction) * frames / (frames + outputRate * 0.5);
        const double step = ratio * (1 + correction);
        size_t count = 0;
        if (!silent && !waiting && end - pos > 1)
            count = std::min(frames, size_t((end - pos - 1 - phase) / step));

        // Blend across a jump, fade in after priming, and fade out before
        // padding a short read. Both channels use the same phase and gain.
        const size_t ramp = std::min(fade, count);
        for (size_t i = 0; i < count; ++i) {
            for (size_t ch = 0; ch < 2; ++ch) {
                double value = sample(pos, ch, phase);
                if ((priming || trim) && i < ramp) {
                    double from = priming ? last[ch] : sample(oldPos + i, ch, 0);
                    value = from + (value - from) * (i + 1) / ramp;
                }
                if (count < frames && i >= count - ramp)
                    value *= double(count - i - 1) / ramp;
                output[2 * i + ch] = int16_t(value);
            }
            phase += step;
            const size_t advance = size_t(phase);
            pos += advance;
            phase -= advance;
        }
        if (count < frames) {
            if (!silent) {
                if (started.load()) ++steadyUnderflows;
                else ++startupUnderflows;
            }
            std::fill(output + 2 * count, output + 2 * frames, 0);
            if (!count) {
                const size_t tail = std::min(fade, frames);
                for (size_t i = 0; i < tail; ++i)
                    for (size_t ch = 0; ch < 2; ++ch)
                        output[2 * i + ch] = int16_t(last[ch] * double(tail - i - 1) / tail);
            }
        }
        last = {output[2 * frames - 2], output[2 * frames - 1]};
        if (count) started.store(true);
        priming = count < frames;
        if (!silent) {
            totalFill += end - pos;
            ++callbacks;
        }
        readPos.store(pos, std::memory_order_release);
    }

    double fillMs() const { return (writePos.load() - readPos.load()) * 1000 / sourceRate; }
    double averageMs() const { return callbacks ? totalFill * 1000.0 / callbacks / sourceRate : 0; }
    double peakMs() const { return peak * 1000 / sourceRate; }
    uint64_t underflows(bool startup) const { return startup ? startupUnderflows : steadyUnderflows; }
    uint64_t overflows(bool startup) const { return startup ? startupOverflows : steadyOverflows; }
};
