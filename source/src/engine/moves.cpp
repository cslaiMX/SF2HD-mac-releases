#include "moves.h"
#include <algorithm>

namespace game {
namespace {
constexpr uint32_t down = 1u << Down, up = 1u << Up;
constexpr uint32_t attacks = 0xfc0, punches = 0x1c0, controls = 0xffc;
constexpr int minTurn = 31;
uint32_t forward(bool right) { return 1u << (right ? Right : Left); }
uint32_t back(bool right) { return forward(!right); }
}

void Moves::stop() {
    move = nullptr;
    waiting = attempt = phase = release = 0;
    finished = false;
    attack = 0;
}

MoveState Moves::state() const {
    MoveState result;
    result.character = visibleCharacter();
    const auto* list = movesFor(result.character);
    if (!list) return result;
    auto fighter = p1Fighter();
    for (const auto& item : list->moves)
        if (item.key) result.available[item.slot] = item.motion != Motion::Spin || fighter.canThrow;
    if (move && character == result.character && (fighter.supported || waiting) &&
        !(finished && fighter.special)) {
        result.slot = slot();
        if (move->charge) {
            int frames = move->motion == Motion::Up ? downFrames : backFrames;
            result.charge = phase ? 1.f : std::min(1.f, float(frames) / move->charge);
        }
    }
    return result;
}

uint32_t Moves::nextTouch(uint32_t keys, int pressed, bool held, const MoveStrengths& strengths) {
    auto fighter = p1Fighter();
    if (fighter.supported) {
        if (waiting && !attack && pressed < 0) {
            if (held) pressed = slot();
            else stop();
        }
        return next(fighter, keys, pressed, held, strengths);
    }
    const int id = visibleCharacter();
    // Only a new touch held across the intro can start a command.
    const int deferred = pressed >= 0 ? pressed : waiting && character == id ? slot() : -1;
    clear();
    if (held && deferred >= 0 && movesFor(id)) {
        character = id;
        move = movesFor(id)->find(deferred);
        waiting = 20;
    }
    return keys;
}

uint32_t Moves::next(Fighter fighter, uint32_t keys, int pressed, bool held, const MoveStrengths& strengths) {
    const auto* list = movesFor(fighter.character);
    if (!fighter.supported || !list) {
        clear();
        return keys;
    }
    if (character != fighter.character) {
        clear();
        character = fighter.character;
    }
    if (facingRight != fighter.facingRight) {
        backFrames = downFrames = 0;
        facingRight = fighter.facingRight;
        if (move && move->charge && !finished) phase = 0;
    }
    if (pressed >= 0) {
        stop();
        move = list->find(pressed);
        if (move) {
            waiting = 20;
            int button = (move->kick ? LK : LP) + int(strengths.values[character][pressed]);
            attack = move->hasStrength() ? 1u << button : punches;
        }
    }
    if (move && ((move->charge && (keys & attacks)) ||
                 (move->motion == Motion::Spin && !fighter.canThrow))) stop();
    uint32_t input = move ? command(fighter, keys, held) : keys;
    backFrames = input & back(facingRight) ? std::min(100, backFrames + 1) : 0;
    downFrames = input & down ? std::min(100, downFrames + 1) : 0;
    return input;
}

uint32_t Moves::command(Fighter fighter, uint32_t keys, bool held) {
    const uint32_t other = keys & ~controls;
    const uint32_t f = forward(facingRight), b = back(facingRight);
    const auto motion = move->motion;
    if (move->charge) {
        if (!attempt) attempt = 1;
        const int frames = motion == Motion::Up ? downFrames : backFrames;
        if (!phase && (frames < move->charge || !fighter.ready)) return other | down | b;
        waiting = 0;
    }
    if (waiting) {
        if (!fighter.ready) {
            if (!held && !--waiting) stop();
            return keys;
        }
        waiting = 0;
        attempt = 1;
    }
    if (move->rapid()) {
        // Remember a successful burst even if the animation ends before release.
        finished |= fighter.special;
        if (!held && (finished || phase >= 80)) {
            stop();
            return keys;
        }
        const bool press = phase % 4 < 2;
        ++phase;
        return other | (press ? attack : 0);
    }
    if (finished) {
        if (fighter.special || ++attempt > 3) {
            stop();
            return keys;
        }
        finished = false;
        phase = 0;
        // Let the previous diagonal expire before trying again.
        release = move->charge ? 0 : 16;
        if (move->charge) return other | down | b;
    }
    if (release) {
        --release;
        return other;
    }
    if (!phase && !fighter.ready) return other;
    if (motion == Motion::Turn) {
        if (held || phase < minTurn) {
            ++phase;
            return (keys & ~attacks) | punches;
        }
        finished = true;
        return keys & ~attacks;
    }

    // One frame per direction except for the full circle.
    const uint32_t dragon[] = {f, down, down | f};
    const uint32_t quarter[] = {down, down | f, f};
    const uint32_t reverse[] = {down, down | b, b};
    const uint32_t half[] = {b, b | down, down, down | f, f};
    const uint32_t knee[] = {down, down | f, f, f | up};
    const uint32_t spin[] = {f, f | down, down, down | b, b, b | up, up};
    auto send = [&](const auto& sequence, int duration = 1) {
        uint32_t direction = sequence[phase / duration];
        finished = ++phase == int(std::size(sequence)) * duration;
        return other | direction | (finished ? attack : 0);
    };
    switch (motion) {
        case Motion::Dragon: return send(dragon);
        case Motion::Quarter: return send(quarter);
        case Motion::Reverse: return send(reverse);
        case Motion::Half: return send(half);
        case Motion::Knee: return send(knee);
        case Motion::Spin: return send(spin, 2);
        case Motion::Back:
        case Motion::Up:
            finished = ++phase == 2;
            return other | (motion == Motion::Up ? up : f) | (finished ? attack : 0);
        case Motion::Triple:
            finished = true;
            return other | punches;
        default: return keys;
    }
}
}
