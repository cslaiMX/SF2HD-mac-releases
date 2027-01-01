#pragma once
// Training mode core. Platform-neutral C++: no AppKit, UIKit or Metal.
#include <array>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>

namespace game {
struct TrainingSettings {
    enum class Life { Normal, Keep, Refill };   // Refill: full again once the combo is over
    enum class Dummy { Human, Stand, Crouch, Jump, Block, BlockAfterHit };
    bool enabled = false;
    std::array<Life, 2> life{Life::Normal, Life::Normal};   // P1, P2
    bool stopTimer = false;
    bool noDizzy = false;                       // both players
    Dummy dummy = Dummy::Human;                 // what P2 does
};
enum class TrainingReset { None, Start, Left, Right };      // Left, Right: P2 stands in that corner

// Everything a UI needs, copied as one consistent frame.
struct TrainingView {
    struct Input {
        uint8_t direction = 5;                  // numeric keypad notation: 5 neutral, 6 right, 2 down
        uint8_t buttons = 0;                    // bits 0..5: LP MP HP LK MK HK
        uint32_t frames = 0;
    };
    struct Player {
        int life = 0, x = 0, y = 0, state = 0;
        bool human = false;                     // the dummy cannot drive a CPU opponent
    };
    // The combo landed BY this player. Values stay after the combo ends, until the next one starts.
    struct Combo {
        int hits = 0, damage = 0, last = 0, best = 0;   // best: most hits
        bool running = false;
    };
    bool active = false;                        // enabled and a round is being fought
    bool resetPending = false;
    int timer = 0;                              // seconds on screen
    bool guarding = false, guardLow = false;    // what the dummy pressed for this frame
    std::array<Player, 2> players;
    std::array<Combo, 2> combos;                // [0]: P1's combo on P2
    std::array<Input, 16> inputs;               // newest first
    int inputCount = 0;
};

class Training {
public:
    // Any thread.
    void setSettings(const TrainingSettings&);
    TrainingSettings settings() const;
    void requestReset(TrainingReset);           // waits until both players are idle on the ground
    void clearCombos();
    TrainingView view() const;

    // "p2life=keep,timer=stop,dummy=block,reset=left"; throws std::runtime_error.
    static std::pair<TrainingSettings, TrainingReset> parse(const std::string&);
    // Applied by the next Engine. `log`: one JSON line per frame; empty = none. Call before Engine.
    static void configure(const TrainingSettings&, TrainingReset, const std::string& log);

    // Emulation thread, around each emulated frame. begin() returns the keys the game should see.
    Training();
    uint32_t begin(uint32_t keys);
    void end();

private:
    struct Track {                              // one player as the victim
        int life = 0, calm = 0;                 // life before this frame, frames since it could be hurt
    };
    mutable std::mutex mutex;                   // guards the next five members
    TrainingSettings wanted;
    TrainingReset requested = TrainingReset::None;
    bool clearRequested = false, resetting = false;
    TrainingView shown;

    // Emulation thread only.
    TrainingSettings now;
    TrainingView next;
    std::array<Track, 2> tracks;
    TrainingReset target = TrainingReset::None;
    int placed = 0, steady = 0, previousX[3]{};
    bool provoked = false;                      // BlockAfterHit: the first hit has landed
    int quiet = 0;
    uint64_t frame = 0;
    std::ofstream log;

    uint32_t dummy(uint32_t keys);
    uint32_t place(uint32_t keys);
    void history(uint32_t keys);
    void combo(int victim);
    void write();
};
}
