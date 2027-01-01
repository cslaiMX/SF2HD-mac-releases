#include "playback.h"
#include "training_text.h"
#include <algorithm>
#include <iomanip>
#include <iostream>

namespace sf2hd { extern double sf2hd_core_prof[8]; }
namespace {
render::Level playbackQuality(const Options& options) {
    if (options.settingsLoaded)
        return options.settings.quality == settings::Quality::Medium
            ? render::Level::Medium : render::Level::High;
    return options.light;
}
}

Playback::Playback(const Options& opts, Capture save, std::shared_ptr<render::MetalDevice> gpu)
    : options(opts), capture(std::move(save)), engine(opts.rom),
      device(gpu ? std::move(gpu) :
             (opts.hd && playbackQuality(opts) != render::Level::Off ? render::metalDevice(false, render::Timing::Frame) : nullptr)),
      presenter(opts.assets, opts.hd, !opts.shotAt.empty(), device ? playbackQuality(opts) : render::Level::Off, device),
      clock(engine.fps()),
      audio(engine.fps() * (engine.sound().size() / 2)) {
    for (auto& frame : frames) frame = std::make_shared<game::Snapshot>();
    moveStrengths = opts.settings.strengths;
    engine.forceStage(opts.forceStage);
    if (opts.settingsLoaded) presenter.setLight(opts.settings.light);
    requestedLight = presenter.lightEnabled();
    if (opts.trainingReset != game::TrainingReset::None) lastReset = opts.trainingReset;
    renderTimes.reserve(4096);
    composeTimes.reserve(4096);
}

Playback::~Playback() { stop(); }

void Playback::gpuStats(std::ostream& out) const {
    if (!device || !presenter.light()) return;
    device->waitIdle();
    out << "light_load_ms=" << presenter.light()->loadMs << " gpu=";
    device->stats(out);
    out << '\n';
}

void Playback::dropStats(std::ostream& out) {
    std::lock_guard lock(mutex);
    if (renderTimes.empty() && dropEvents.empty()) return;
    auto printQuantiles = [&](const char* label, std::vector<double> vals) {
        if (vals.empty()) return;
        std::sort(vals.begin(), vals.end());
        auto q = [&](int p) { return vals[(vals.size() * p + 99) / 100 - 1]; };
        out << label << "={p50:" << std::fixed << std::setprecision(2) << q(50)
            << ",p95:" << q(95) << ",p99:" << q(99) << ",max:" << vals.back() << "}";
    };
    out << "diag ";
    printQuantiles("render_ms", renderTimes);
    out << ' ';
    printQuantiles("compose_ms", composeTimes);
    if (!dropEvents.empty()) {
        out << " dropped_events=[";
        for (size_t i = 0; i < dropEvents.size(); ++i) {
            const auto& e = dropEvents[i];
            if (i) out << ',';
            out << "{f:" << e.droppedFrame << ",busy:" << e.renderingFrame
                << ",elapsed:" << std::fixed << std::setprecision(2) << e.inProgressMs
                << ",last_r:" << e.lastRenderMs << ",last_c:" << e.lastComposeMs << '}';
        }
        out << ']';
    }
    out << '\n';
}

void Playback::start() {
    rendering = std::thread(&Playback::render, this);
    simulation = std::thread(&Playback::simulate, this);
}

void Playback::stop() {
    {
        std::lock_guard lock(mutex);
        stopping = true;
    }
    tick.notify_one();
    available.notify_one();
    if (simulation.joinable()) simulation.join();
    if (rendering.joinable()) rendering.join();
}

bool Playback::paused() {
    std::lock_guard lock(mutex);
    return clock.paused();
}

bool Playback::toggleLight() {
    std::lock_guard lock(mutex);
    if (!presenter.light()) return false;
    bool enabled = !requestedLight.load();
    requestedLight.store(enabled);
    pausedRedraw = true;
    available.notify_one();
    return enabled;
}

void Playback::setLight(bool enabled) {
    std::lock_guard lock(mutex);
    if (!presenter.light()) return;
    requestedLight.store(enabled);
    pausedRedraw = true;
    available.notify_one();
}

void Playback::setPaused(bool value) {
    if (clock.paused() == value) return;
    audio.setPaused(value);
    resumeAt = FrameClock::Time::max();
    if (value) {
        clock.pause();
        resetMoves();
        pausedRedraw = static_cast<bool>(lastFrame) && pictureLight != requestedLight.load();
        // lastFrame owns the stopped frame even if its renderer has finished.
        if (pending) {
            scheduled.push_back({completed, std::move(frames[slot])});
            pending = nullptr;
        }
    } else {
        pausedRedraw = false;
        clock.resume(FrameClock::Clock::now());
    }
    tick.notify_one();
    if (value) available.notify_one();
}

game::MoveState Playback::moveState() const {
    std::lock_guard lock(mutex);
    return moveStatus;
}

void Playback::setMoveStrengths(const game::MoveStrengths& value) {
    std::lock_guard lock(mutex);
    moveStrengths = value;
}

void Playback::touchMove(int slot, bool held) {
    std::lock_guard lock(mutex);
    if (slot < 0 || slot >= 4) return;
    if (!held && heldMove == slot) heldMove = -1;
    if (held && !clock.paused() && moveStatus.available[slot] && heldMove != slot)
        pressedMove = heldMove = slot;
}

void Playback::resetMoves() {
    moves.clear();
    pressedMove = heldMove = -1;
    moveStatus.slot = -1;
    moveStatus.charge = 0;
}

void Playback::clearMoves() {
    std::lock_guard lock(mutex);
    resetMoves();
}

void Playback::pause() {
    std::lock_guard lock(mutex);
    resumeAt = FrameClock::Time::max();
    setPaused(true);
}

void Playback::togglePause(uint32_t keys) {
    std::lock_guard lock(mutex);
    inputs = keys;
    setPaused(!clock.paused());
}

void Playback::setTrainingEnabled(bool enabled) {
    auto value = training().settings();
    value.enabled = enabled;
    training().setSettings(value);
}

void Playback::toggleTraining() {
    setTrainingEnabled(!training().settings().enabled);
}

void Playback::requestTrainingReset(game::TrainingReset reset) {
    if (reset == game::TrainingReset::None) return;
    {
        std::lock_guard lock(trainingMutex);
        lastReset = reset;
    }
    training().requestReset(reset);
}

game::TrainingReset Playback::lastTrainingReset() const {
    std::lock_guard lock(trainingMutex);
    return lastReset;
}

void Playback::restoreTraining() {
    std::lock_guard lock(trainingMutex);
    training().setSettings(options.training);
    if (options.trainingReset != game::TrainingReset::None) {
        lastReset = options.trainingReset;
        training().requestReset(options.trainingReset);
    }
}

void Playback::request2PJoin() { joinRequested = true; }
bool Playback::joinInProgress() const { return joinActive.load(); }

void Playback::simulate() {
    using Clock = FrameClock::Clock;
    uint32_t scripted = 0;
    training_text::JoinSequence join;
    std::unique_lock lock(mutex);
    bool lightState = requestedLight.load();
    if (!clock.paused()) clock.resume(Clock::now());
    while (!stopping || (!completed && firstShots && !clock.paused())) {
        if (clock.paused()) {
            if (resumeAt == FrameClock::Time::max()) tick.wait(lock);
            else if (tick.wait_until(lock, resumeAt) == std::cv_status::timeout && Clock::now() >= resumeAt)
                setPaused(false);
            continue;
        }
        if (options.frames && completed == options.frames) break;
        if (!clock.due(Clock::now())) {
            tick.wait_until(lock, clock.deadline());
            continue;
        }
        int i = completed + 1;
        if (pending) {
            pending = nullptr;
            ++dropped;
            if (dropEvents.size() < 64) {
                double elapsed = renderingFrame ?
                    std::chrono::duration<double, std::milli>(Clock::now() - renderStart).count() : 0.0;
                dropEvents.push_back({completed, renderingFrame, elapsed, lastComposeMs, lastRenderMs});
            }
        } else if (completed && frames[slot]) {
            // The renderer took the previous frame. Use the other slot.
            slot = 1 - slot;
        }
        if (!frames[slot]) frames[slot] = std::make_shared<game::Snapshot>();
        auto* next = frames[slot].get();
        lastFrame = frames[slot];
        if (auto event = options.inputs.find(i); event != options.inputs.end()) scripted = event->second;
        if (auto light = options.lightAt.find(i); light != options.lightAt.end()) {
            lightState = light->second;
            requestedLight.store(lightState);
        } else {
            lightState = requestedLight.load();
        }
        next->lightEnabled = lightState;
        if (joinRequested.exchange(false) && !join.active()) {
            join.start();
            joinActive = true;
        }
        uint32_t joinKeys = 0;
        if (join.active()) {
            joinKeys = join.next();
            joinActive = join.active();
        } else {
            joinActive = false;
        }
        uint32_t keys = inputs.load() | scripted | joinKeys;
        const int scriptedPress = options.scriptedMove(i, moveStatus.character);
        if (training().view().resetPending) resetMoves();
        else if (scriptedPress >= 0) {
            heldMove = -1;
            keys = moves.next(game::p1Fighter(), keys, scriptedPress, false, moveStrengths);
        } else {
            int target = pressedMove >= 0 ? pressedMove : moves.slot();
            keys = moves.nextTouch(keys, pressedMove, heldMove >= 0 && heldMove == target, moveStrengths);
        }
        pressedMove = -1;
        engine.step(keys, options.hd ? next : nullptr);
        moveStatus = moves.state();
        if (audioEnabled) audio.push(engine.sound().data(), engine.sound().size() / 2);
        if (!options.hd) next->native = engine.image();
        // A snapshot contains pointers into itself. Transfer ownership without
        // moving its contents or letting the normal frame-drop path reuse it.
        if (options.shotAt.count(i) || firstShots) {
            scheduled.push_back({i, std::move(frames[slot])});
        } else {
            pending = next;
        }
        completed = i;
        clock.advance();
        if (auto pause = options.pauseAt.find(i); pause != options.pauseAt.end()) {
            setPaused(true);
            resumeAt = Clock::now() + pause->second;
            fprintf(stderr, "Paused at frame %d for %lld ms\n", i, pause->second.count());
        }
        available.notify_one();
    }
    simulationDone = true;
    lock.unlock();
    available.notify_one();
}

void Playback::render() {
    std::shared_ptr<game::Picture> output;
    while (true) {
        Scheduled shot{};
        game::Snapshot* frame = nullptr;
        bool redraw = false, pausedShot = false;
        {
            std::unique_lock lock(mutex);
            available.wait(lock, [&] {
                return simulationDone || pending || !scheduled.empty() ||
                    (clock.paused() && pausedRedraw && lastFrame);
            });
            if (!scheduled.empty()) {
                shot = std::move(scheduled.front());
                scheduled.pop_front();
                frame = shot.frame.get();
            } else if (pending) {
                if (stopping && !firstShots) return;
                shot.number = completed;
                shot.frame = frames[slot];
                frame = shot.frame ? shot.frame.get() : pending;
                pending = nullptr;
            } else if (clock.paused() && pausedRedraw && lastFrame) {
                shot.number = completed;
                shot.frame = lastFrame;
                frame = shot.frame.get();
                pausedRedraw = false;
                redraw = true;
            } else {
                return;
            }
            pausedShot = clock.paused() && shot.number == completed;
            renderingFrame = shot.number;
            renderStart = FrameClock::Clock::now();
        }
        // The window or a queued screenshot may still hold the previous output.
        if (!output || output.use_count() > 1) output = std::make_shared<game::Picture>();
        sf2hd::frame_result result;
        double profBefore = sf2hd::sf2hd_core_prof[0];
        auto start = FrameClock::Clock::now();
        try {
            presenter.setLight(shot.screenshot ? shot.lightEnabled :
                               pausedShot ? requestedLight.load() : frame->lightEnabled);
            result = presenter.render(*frame, *output);
        } catch (const std::exception& error) {
            fprintf(stderr, "Render frame %d: %s\n", shot.number, error.what());
            output->texture.reset();
            output->width = game::width;
            output->height = game::height;
            output->pixels = frame->native;
        }
        double renderMs = std::chrono::duration<double, std::milli>(FrameClock::Clock::now() - start).count();
        double composeMs = sf2hd::sf2hd_core_prof[0] - profBefore;
        if (result.presented) ++composed;
        if (shot.screenshot) capture(output, 0);
        else if (!redraw && options.shotAt.count(shot.number)) capture(output, shot.number);
        {
            std::lock_guard lock(mutex);
            renderingFrame = 0;
            lastRenderMs = renderMs;
            lastComposeMs = composeMs;
            if (result.presented) {
                renderTimes.push_back(renderMs);
                composeTimes.push_back(composeMs);
            }
            if (clock.paused() && shot.number == completed && shot.frame)
                lastFrame = shot.frame;
            if (!shot.screenshot) {
                for (; firstShots; --firstShots) capture(output, 0);
            }
            std::swap(output, picture);
            pictureFrame = shot.number;
            pictureLight = presenter.lightEnabled();
            ready = true;
        }
    }
}

std::shared_ptr<const game::Picture> Playback::takePicture() {
    std::lock_guard lock(mutex);
    if (!ready || (clock.paused() && (pictureFrame != completed ||
        pictureLight != requestedLight.load()))) return {};
    ready = false;
    return picture;
}

void Playback::shoot(std::shared_ptr<const game::Picture> current) {
    std::lock_guard lock(mutex);
    if (clock.paused() && completed) {
        if (picture && pictureFrame == completed && pictureLight == requestedLight.load()) {
            capture(picture, 0);
        } else {
            scheduled.push_back({completed, lastFrame, true, requestedLight.load()});
            available.notify_one();
        }
        return;
    }
    if (!current) current = picture;
    if (current) capture(current, 0);
    else ++firstShots;
}
