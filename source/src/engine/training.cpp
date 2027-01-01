#include "training.h"
#include "moves.h"
#include "engine.h"
#include "cps.h"
#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace game {
namespace {
using Life = TrainingSettings::Life;
using Dummy = TrainingSettings::Dummy;

// Addresses were checked against running frames; see REPORT-03B.md.
constexpr uint32_t base[] = {0xff83be, 0xff86be};
enum Field { State = 3, Phase = 4, X = 6, Y = 10, Facing = 0x12, Animation = 0x1a, Life_ = 0x2a, LifeBar = 0x2c,
             Boxes = 0x34, Reaction = 0x4b, Dizzy = 0x5f, Held = 0x63,
             DrawnLife = 0x1bc, Human_ = 0x28e };
enum States { Standing = 0, Crouching = 2, Jumping = 4, Guarding = 8, Normal = 10, Special = 12, Hurt = 14, Thrown = 20 };
constexpr uint32_t clockAddress = 0xff8abe, camera = 0xff8bc4;
constexpr uint32_t shots = 0xff9376, shotSize = 0xc0, shotCount = 8;
constexpr int fullLife = 144, ground = 40;
constexpr int startX[] = {552, 728}, leftWall = 293, rightWall = 986, cornerGap = 100;
constexpr int turnDistance = 25, refillDelay = 30, provokedFor = 60;

int byte(uint32_t address) { return CpsRamFF[(address & 0xffff) ^ 1]; }
int word(uint32_t address) { return byte(address) << 8 | byte(address + 1); }
int number(uint32_t address) { return int16_t(word(address)); }
uint32_t pointer(uint32_t address) { return uint32_t(word(address)) << 16 | word(address + 2); }
void putByte(uint32_t address, int value) { CpsRamFF[(address & 0xffff) ^ 1] = uint8_t(value); }
void putWord(uint32_t address, int value) {
    putByte(address, value >> 8);
    putByte(address + 1, value);
}
int rom(uint32_t address) { return address < nCpsRomLen ? CpsRom[address ^ 1] : 0; }

constexpr uint32_t key(int player, int button) { return 1u << (button + player * buttons); }
constexpr uint32_t moves(int player) {
    return (key(player, HK + 1) - 1) & ~(key(player, Up) - 1);
}

// A round is running. The mode numbers stay the same after a knockout or time over, so check those too.
bool fighting() {
    return word(0xff8000) == 2 && word(0xff8004) == 4 && word(0xff8008) == 10 && !byte(0xff82d6) && word(clockAddress) != 0 &&
        number(base[0] + Life_) >= 0 && number(base[1] + Life_) >= 0;
}
bool airborne(int player) { return number(base[player] + Y) > ground; }
// The victim side of a throw or of a hold such as a bite; the state may still say standing.
bool held(int player) { return byte(base[player] + Held) == 0xff || byte(base[player] + State) == Thrown; }
bool idle(int player) {
    int state = byte(base[player] + State);
    return (state == Standing || state == Crouching) && !airborne(player) && !held(player);
}
bool guardReaction(int player) {
    int reaction = byte(base[player] + Reaction);
    return reaction == 6 || reaction == 8;
}
// State 8 is the guard pose. An attack that was blocked puts P2 in the hurt state with a guard reaction.
bool guarding(int player) {
    int state = byte(base[player] + State);
    return !held(player) && (state == Guarding || (state == Hurt && guardReaction(player)));
}
// The victim cannot act: hit, dizzy, knocked down, held or thrown.
bool stunned(int player) {
    return held(player) || (byte(base[player] + State) == Hurt && !guardReaction(player)) ||
        number(base[player] + Life_) < 0;
}

// The attack boxes from the current animation frame on.
struct Box {
    bool found = false;
    bool jump = false;              // the first one must be blocked standing
    int bottom = 255;               // lowest, above the attacker's feet
    int reach = 0;                  // farthest, from the attacker's centre
};
Box attack(uint32_t object, bool loops) {
    Box box;
    uint32_t cell = pointer(object + Animation), table = pointer(object + Boxes);
    for (int i = 0; i < 16 && cell + 28 <= nCpsRomLen; ++i) {
        if (int id = rom(cell + 12)) {
            uint32_t entry = table + int16_t(rom(table + 8) << 8 | rom(table + 9)) + id * 12;
            if (entry + 12 > nCpsRomLen) break;
            int x = rom(entry + 5) >= 0x80 ? rom(entry + 5) : std::abs(int8_t(rom(entry)));
            if (!box.found) box.jump = rom(entry + 7) == 2;
            box.found = true;
            box.bottom = std::min(box.bottom, int8_t(rom(entry + 1)) - rom(entry + 3));
            box.reach = std::max(box.reach, x + rom(entry + 2));
        }
        // Rapid slaps and similar moves alternate between high and low boxes in a loop.
        const bool last = rom(cell + 2) & 0x80;
        if (last && !loops) break;
        cell = last ? uint32_t(rom(cell + 25)) << 16 | rom(cell + 26) << 8 | rom(cell + 27) : cell + 24;
    }
    return box;
}
struct Threat {
    bool any = false, low = false;
};
// Legs end about 30 pixels up: block whatever reaches them low, and unknown attacks as well.
bool low(const Box& box, int height) { return !box.jump && (!box.found || box.bottom + height < 36); }

Threat threat() {
    const uint32_t p1 = base[0];
    const int state = byte(p1 + State), x = number(base[1] + X);
    const int distance = std::abs(number(p1 + X) - x), height = number(p1 + Y) - number(base[1] + Y);
    if (state == Jumping) {
        if (byte(p1 + Phase) == 6 && distance <= 200) return {true, false};
    } else if (state == Normal || state == Special) {
        auto box = attack(p1, state == Special);
        int range = state == Special ? 260 : box.found ? box.reach + 72 : 160;
        // Specials that come down, such as a stomp or a dive, hit a crouching guard.
        if (distance <= range) return {true, height <= 0 && low(box, height)};
    }
    for (uint32_t i = 0; i < shotCount; ++i) {
        uint32_t shot = shots + i * shotSize;
        if (word(shot) != 0x0101 || uint32_t(word(shot + 0x26)) != (p1 & 0xffff)) continue;
        if (std::abs(number(shot + X) - x) > 120) continue;
        auto box = attack(shot, false);
        if (box.found) return {true, low(box, number(shot + Y) - number(base[1] + Y))};
    }
    return {};
}

struct Startup {
    TrainingSettings settings;
    TrainingReset reset = TrainingReset::None;
    std::string log;
} startup;
}

int visibleCharacter() {
    if (!CpsRamFF || word(0xff8000) != 2 || word(0xff8004) != 4 || byte(0xff82d6) ||
        byte(0xff89bf) >= 12) return -1;
    int id = byte(0xff864f);
    return movesFor(id) ? id : -1;
}

Fighter p1Fighter() {
    int id = visibleCharacter();
    if (id < 0 || !fighting()) return {};
    const int distance = std::abs(number(base[0] + X) - number(base[1] + X));
    const int state = byte(base[1] + State);
    const bool canThrow = distance <= 145 && !airborne(1) && !held(1) &&
        (state == Standing || state == Crouching || state == Normal || state == Guarding);
    return {true, idle(0), byte(base[0] + Facing) != 0, byte(base[0] + State) == Special, id, canThrow};
}

Training::Training() : wanted(startup.settings), requested(startup.reset) {
    if (startup.log.empty()) return;
    log.open(startup.log);
    if (!log) throw std::runtime_error("Cannot open " + startup.log);
}

void Training::configure(const TrainingSettings& settings, TrainingReset reset, const std::string& path) {
    startup = {settings, reset, path};
}

void Training::setSettings(const TrainingSettings& settings) {
    std::lock_guard lock(mutex);
    wanted = settings;
}
TrainingSettings Training::settings() const {
    std::lock_guard lock(mutex);
    return wanted;
}
void Training::requestReset(TrainingReset reset) {
    std::lock_guard lock(mutex);
    requested = reset;
}
void Training::clearCombos() {
    std::lock_guard lock(mutex);
    clearRequested = true;
}
TrainingView Training::view() const {
    std::lock_guard lock(mutex);
    auto view = shown;
    view.resetPending = resetting || requested != TrainingReset::None;
    return view;
}

std::pair<TrainingSettings, TrainingReset> Training::parse(const std::string& text) {
    TrainingSettings settings;
    settings.enabled = true;
    auto reset = TrainingReset::None;
    auto fail = [&](const std::string& item) -> std::runtime_error {
        return std::runtime_error("Invalid --training item \"" + item + "\". Use p1life|p2life=normal|keep|refill, "
            "timer=run|stop, dizzy=on|off, dummy=human|stand|crouch|jump|block|block-after-hit, reset=start|left|right");
    };
    if (text.empty() || text.back() == ',') throw fail("");
    std::istringstream list(text);
    for (std::string item; std::getline(list, item, ',');) {
        auto choose = [&](auto& result, auto choices) {
            for (const auto& [name, value] : choices)
                if (item.substr(item.find('=') + 1) == name) {
                    result = value;
                    return;
                }
            throw fail(item);
        };
        using Bools = std::array<std::pair<const char*, bool>, 2>;
        auto name = item.substr(0, item.find('='));
        if (name == "p1life" || name == "p2life")
            choose(settings.life[name[1] - '1'], std::array<std::pair<const char*, Life>, 3>{{
                {"normal", Life::Normal}, {"keep", Life::Keep}, {"refill", Life::Refill}}});
        else if (name == "timer") choose(settings.stopTimer, Bools{{{"run", false}, {"stop", true}}});
        else if (name == "dizzy") choose(settings.noDizzy, Bools{{{"on", false}, {"off", true}}});
        else if (name == "dummy")
            choose(settings.dummy, std::array<std::pair<const char*, Dummy>, 6>{{
                {"human", Dummy::Human}, {"stand", Dummy::Stand}, {"crouch", Dummy::Crouch}, {"jump", Dummy::Jump},
                {"block", Dummy::Block}, {"block-after-hit", Dummy::BlockAfterHit}}});
        else if (name == "reset")
            choose(reset, std::array<std::pair<const char*, TrainingReset>, 3>{{
                {"start", TrainingReset::Start}, {"left", TrainingReset::Left}, {"right", TrainingReset::Right}}});
        else throw fail(item);
    }
    return {settings, reset};
}

uint32_t Training::dummy(uint32_t keys) {
    if (now.dummy == Dummy::Human) return keys;
    keys &= ~moves(1);
    next.guarding = next.guardLow = false;
    if (target != TrainingReset::None) return keys;     // let P2 come to rest
    if (now.dummy == Dummy::Crouch) return keys | key(1, Down);
    if (now.dummy == Dummy::Jump) return keys | key(1, Up);
    if (now.dummy == Dummy::Stand) return keys;

    auto danger = threat();
    if (now.dummy == Dummy::BlockAfterHit) {
        if (stunned(1)) {
            provoked = true;
            quiet = 0;
            // Hold back early so that a loose follow-up is blocked on the first possible frame.
            if (!danger.any) danger = {true, true};
        } else if (danger.any || guarding(1)) quiet = 0;
        else if (++quiet > provokedFor) provoked = false;
        if (!provoked) return keys;
    }
    if (!danger.any) return keys;
    next.guarding = true;
    next.guardLow = danger.low;
    // Back is away from P1. When P1 jumps over, P2 turns only once P1 is some 25 pixels past, and until
    // then the game still takes "back" from the side P2 faces. A stunned P2 turns as it recovers.
    const int distance = number(base[0] + X) - number(base[1] + X);
    const bool facing = std::abs(distance) < turnDistance && !stunned(1);
    const bool left = facing || !distance ? byte(base[1] + Facing) != 0 : distance > 0;
    keys |= key(1, left ? Left : Right);
    return danger.low ? keys | key(1, Down) : keys;
}

// Hold both players at the target until the camera, which scrolls six pixels a frame, has followed.
uint32_t Training::place(uint32_t keys) {
    if (target == TrainingReset::None) return keys;
    if (!placed) {
        if (!idle(0) || !idle(1)) return keys;
        for (uint32_t i = 0; i < shotCount; ++i)
            if (byte(shots + i * shotSize)) return keys;
    }
    const int place[2] = {
        target == TrainingReset::Start ? startX[0] : target == TrainingReset::Left ? leftWall + cornerGap : rightWall - cornerGap,
        target == TrainingReset::Start ? startX[1] : target == TrainingReset::Left ? leftWall : rightWall};
    const int current[3] = {number(base[0] + X), number(base[1] + X), number(camera)};
    steady = placed && std::equal(current, current + 3, previousX) ? steady + 1 : 0;
    std::copy(current, current + 3, previousX);
    if (steady >= 4 || ++placed > 120) {
        target = TrainingReset::None;
        return keys;
    }
    for (int i = 0; i < 2; ++i) putWord(base[i] + X, place[i]);
    return keys & ~(moves(0) | moves(1));
}

void Training::history(uint32_t keys) {
    auto held = [&](Button button) { return int((keys >> button) & 1); };
    int x = held(Right) - held(Left), y = held(Up) - held(Down);
    uint8_t direction = uint8_t(5 + x + 3 * y), pressed = uint8_t(keys >> LP & 0x3f);
    auto& list = next.inputs;
    if (!next.inputCount || list[0].direction != direction || list[0].buttons != pressed) {
        std::move_backward(list.begin(), list.end() - 1, list.end());
        list[0] = {direction, pressed, 0};
        next.inputCount = std::min<int>(next.inputCount + 1, list.size());
    }
    ++list[0].frames;
}

uint32_t Training::begin(uint32_t keys) {
    bool clear;
    {
        std::lock_guard lock(mutex);
        now = wanted;
        if (requested != TrainingReset::None) {
            target = requested;
            placed = 0;
            requested = TrainingReset::None;
        }
        if (!now.enabled) target = TrainingReset::None;
        resetting = target != TrainingReset::None;
        clear = std::exchange(clearRequested, false);
    }
    bool active = now.enabled && CpsRamFF && fighting();
    if (!now.enabled && next.inputCount) next = {};
    if (clear) next.combos = {};
    next.guarding = next.guardLow = false;
    if (!active) {
        next.active = false;
        for (auto& combo : next.combos) combo.running = false;
        placed = 0;
        return keys;
    }
    if (!next.active) {
        next.active = true;
        tracks = {};
        provoked = false;
        for (auto& combo : next.combos) combo.running = false;
    }
    history(keys);
    for (int i = 0; i < 2; ++i) {
        auto& track = tracks[i];
        // After a projectile hit the game starts the hit reaction one frame later, when it finds that the
        // life differs from the life bar. Refilling before that would swallow the reaction.
        const bool settled = number(base[i] + Life_) == number(base[i] + LifeBar);
        if (settled && (now.life[i] == Life::Keep || (now.life[i] == Life::Refill && track.calm >= refillDelay))) {
            putWord(base[i] + Life_, fullLife);
            putWord(base[i] + LifeBar, fullLife);
            // The bar on the screen counts down by one until it equals the life. Left below a refilled
            // life it would never meet it and would run empty. The game redraws the bar from this value.
            putWord(base[i] + DrawnLife, fullLife);
        }
        if (now.noDizzy) putByte(base[i] + Dizzy, 0);
        track.life = number(base[i] + Life_);
    }
    if (now.stopTimer) putWord(clockAddress, 0x9928);   // BCD seconds, then frames counted down from 0x28
    return place(dummy(keys));
}

void Training::combo(int victim) {
    auto& track = tracks[victim];
    auto& combo = next.combos[1 - victim];
    const int damage = track.life - std::max(number(base[victim] + Life_), 0);
    // Damage with a guard reaction is chip damage, not a hit.
    const bool hit = damage > 0 && (held(victim) || !guardReaction(victim));
    if (hit) {
        if (!combo.running) combo.hits = combo.damage = 0;
        ++combo.hits;
        combo.damage += damage;
        combo.last = damage;
        combo.best = std::max(combo.best, combo.hits);
        combo.running = true;
    }
    // A projectile changes the state only on the frame after its damage.
    const bool helpless = hit || stunned(victim);
    if (!helpless) combo.running = false;
    track.calm = helpless || guarding(victim) || damage > 0 ? 0 : track.calm + 1;
}

void Training::end() {
    if (next.active) {
        for (int i = 0; i < 2; ++i) {
            combo(i);
            next.players[i] = {number(base[i] + Life_), number(base[i] + X), number(base[i] + Y),
                byte(base[i] + State), byte(base[i] + Human_) != 0};
        }
        int seconds = byte(clockAddress);
        next.timer = (seconds >> 4) * 10 + (seconds & 15);
    }
    ++frame;
    if (log.is_open()) write();
    std::lock_guard lock(mutex);
    resetting = target != TrainingReset::None;
    shown = next;
}

void Training::write() {
    const auto& v = next;
    auto pair = [&](const char* name, auto get) {
        log << ",\"" << name << "\":[" << get(0) << ',' << get(1) << ']';
    };
    log << std::boolalpha << "{\"frame\":" << frame << ",\"active\":" << v.active;
    if (v.active) {
        log << ",\"timer\":" << v.timer;
        pair("life", [&](int i) { return v.players[i].life; });
        pair("x", [&](int i) { return v.players[i].x; });
        pair("y", [&](int i) { return v.players[i].y; });
        pair("state", [&](int i) { return v.players[i].state; });
        pair("hits", [&](int i) { return v.combos[i].hits; });
        pair("damage", [&](int i) { return v.combos[i].damage; });
        pair("last", [&](int i) { return v.combos[i].last; });
        pair("best", [&](int i) { return v.combos[i].best; });
        pair("combo", [&](int i) { return v.combos[i].running; });
        log << ",\"guard\":\"" << (v.guarding ? v.guardLow ? "low" : "high" : "none") << "\",\"resetting\":"
            << (target != TrainingReset::None);
    }
    log << "}\n";
}
}
