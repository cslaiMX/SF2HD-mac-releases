#pragma once
#include "engine.h"
#include "move_table.h"

namespace game {
struct Fighter {
    bool supported = false;
    bool ready = false;
    bool facingRight = false;
    bool special = false;
    int character = 0;
    bool canThrow = false;
};

struct MoveState {
    int character = -1;
    int slot = -1;
    float charge = 0;
    std::array<bool, 4> available{};
};

// Read only on the simulation thread, between frames.
Fighter p1Fighter();
int visibleCharacter();

class Moves {
    const Move* move = nullptr;
    int character = -1;
    int waiting = 0, attempt = 0, phase = 0, release = 0;
    int backFrames = 0, downFrames = 0;
    bool facingRight = false, finished = false;
    uint32_t attack = 0;

    void stop();
    uint32_t command(Fighter fighter, uint32_t keys, bool held);

public:
    void clear() { *this = {}; }
    bool active() const { return move != nullptr; }
    int slot() const { return move ? move->slot : -1; }
    MoveState state() const;
    uint32_t next(Fighter fighter, uint32_t keys, int pressed, bool held,
                  const MoveStrengths& strengths);
    uint32_t nextTouch(uint32_t keys, int pressed, bool held, const MoveStrengths& strengths);
};
}
