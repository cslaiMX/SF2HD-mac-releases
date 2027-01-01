#pragma once
#include "audio_buffer.h"
#include "frame_clock.h"
#include "options.h"
#include "moves.h"
#include "presentation.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

class Playback {
    using Capture = std::function<void(std::shared_ptr<const game::Picture>, int)>;
    const Options& options;
    Capture capture;
    game::Engine engine;
    std::shared_ptr<render::MetalDevice> device;
    game::Presenter presenter;
    std::atomic<bool> requestedLight{true};
    std::atomic<bool> stopping{false};
    std::thread simulation, rendering;
    mutable std::mutex mutex;
    mutable std::mutex trainingMutex;
    game::TrainingReset lastReset = game::TrainingReset::Start;
    std::atomic<bool> joinRequested{false}, joinActive{false};
    game::Moves moves;
    game::MoveStrengths moveStrengths;
    game::MoveState moveStatus;
    int pressedMove = -1, heldMove = -1;
    void resetMoves();
    std::condition_variable available, tick;
    FrameClock clock;
    FrameClock::Time resumeAt = FrameClock::Time::max();
    std::shared_ptr<game::Snapshot> frames[2];
    int slot = 0;
    game::Snapshot* pending = nullptr;
    struct Scheduled {
        int number;
        std::shared_ptr<game::Snapshot> frame;
        bool screenshot = false;
        bool lightEnabled = true;
    };
    std::deque<Scheduled> scheduled;
    std::shared_ptr<game::Snapshot> lastFrame;
    std::atomic<bool> pausedRedraw{false};
    std::shared_ptr<game::Picture> picture;
    int pictureFrame = 0;
    bool pictureLight = true;
    unsigned firstShots = 0;
    bool ready = false;
    struct DropEvent {
        int droppedFrame;
        int renderingFrame;
        double inProgressMs;
        double lastComposeMs;
        double lastRenderMs;
    };
    int renderingFrame = 0;
    FrameClock::Time renderStart{};
    double lastComposeMs = 0, lastRenderMs = 0;
    std::vector<double> renderTimes, composeTimes;
    std::vector<DropEvent> dropEvents;
    void setPaused(bool paused);
    void simulate();
    void render();

public:
    Playback(const Options&, Capture, std::shared_ptr<render::MetalDevice> = {});
    ~Playback();
    void start();
    game::Training& training() { return engine.training(); }
    void setTrainingEnabled(bool enabled);
    void toggleTraining();
    void requestTrainingReset(game::TrainingReset reset);
    game::TrainingReset lastTrainingReset() const;
    void restoreTraining();
    void request2PJoin();
    bool joinInProgress() const;
    std::atomic<bool> audioEnabled{true};
    void stop();
    void gpuStats(std::ostream&) const;
    void dropStats(std::ostream&);
    bool paused();
    bool lightAvailable() const { return presenter.light() != nullptr; }
    bool toggleLight();
    void setLight(bool enabled);
    game::MoveState moveState() const;
    void setMoveStrengths(const game::MoveStrengths& value);
    void touchMove(int slot, bool held);
    void clearMoves();
    void pause();
    void togglePause(uint32_t keys);
    std::atomic<bool> simulationDone{false};
    std::atomic<uint32_t> inputs{0};
    std::atomic<int> completed{0}, composed{0}, dropped{0};
    PcmBuffer audio;
    std::shared_ptr<const game::Picture> takePicture();
    void shoot(std::shared_ptr<const game::Picture> current);
};
