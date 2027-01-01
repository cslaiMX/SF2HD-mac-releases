#include "moves.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern unsigned char* CpsRamFF;

namespace {
using namespace game;
constexpr uint32_t moves = 0xffc, punch = 1u << HP, down = 1u << Down;
constexpr uint32_t right = 1u << Right, left = 1u << Left, up = 1u << Up;
constexpr int samples = 120;
bool broken = false;

void check(bool ok, const char* message) {
    if (ok) return;
    fprintf(stderr, "FAIL %s\n", message);
    std::exit(255);
}

int byte(int address) { return CpsRamFF[(address & 0xffff) ^ 1]; }
int word(int address) { return byte(address) << 8 | byte(address + 1); }
int heightAboveGround() { return (byte(0xff83c8) << 8 | byte(0xff83c9)) - 40; }

void advance(Engine& engine, int frames, uint32_t keys = 0) {
    while (frames--) engine.step(keys, nullptr);
}

uint32_t selectionKeys(int i, int choice, bool twoPlayers) {
    uint32_t keys = 0;
    auto tap = [&](int at, uint32_t key) {
        if (i >= at && i < at + 4) keys |= key;
    };
    tap(240, 1);
    tap(260, 1 << buttons);
    tap(1100, 2);
    if (twoPlayers) {
        tap(1210, 2 << buttons);
        tap(1420, 1 << (buttons + LP));
    }
    tap(1400, 1 << LP);
    if (choice >= 6) tap(1270, down);
    for (int c = 0; c < choice % 6; ++c) tap(1290 + c * 16, right);
    return keys;
}

void boot(Engine& engine, int choice) {
    for (int i = 1; i < 2170; ++i) engine.step(selectionKeys(i, choice, true), nullptr);
}

// Fork at the starting frame to keep the original game running for the next case.
template<class Case>
int isolated(Case run) {
    fflush(stdout);
    const pid_t child = fork();
    check(child >= 0, "fork");
    if (!child) {
        const int result = run();
        fflush(stdout);
        _exit(result);
    }
    int status;
    check(waitpid(child, &status, 0) == child && WIFEXITED(status), "child process");
    check(WEXITSTATUS(status) != 255, "child assertion");
    return WEXITSTATUS(status);
}

void opening(Engine& engine, bool hold) {
    Moves move;
    int ready = 0, inputs = 0;
    for (int frame = 1; frame <= 600; ++frame) {
        const auto fighter = p1Fighter();
        const bool held = hold || frame <= 4;
        const auto input = move.nextTouch(0, frame == 1 ? 0 : -1, held, {});
        if (fighter.ready && !ready) ready = frame;
        if (!hold || !ready) check(!input, "opening sent input");
        else if (frame == ready) check(input == right, "first ready frame");
        inputs += input != 0;
        engine.step(input, nullptr);
        if (hold && p1Fighter().special) {
            check(ready && frame == ready + 2 && inputs == 3, "opening special");
            printf("PASS intro hold: ready +%d, special +%d\n", ready, frame);
            return;
        }
    }
    check(!hold && ready > 4 && !move.active(), "intro tap");
    printf("PASS intro tap: %d frames, %d inputs\n", 600, inputs);
}

void visibility(Engine& engine, bool twoPlayers) {
    int start = 0, rounds = 0, between = 0;
    bool fighting = false;
    for (int frame = 1; frame <= 10000; ++frame) {
        auto keys = selectionKeys(frame, 6, twoPlayers);
        if (twoPlayers && frame > 2100)
            keys |= (left | (frame % 24 < 6 ? punch : 0)) << buttons;
        engine.step(keys, nullptr);
        const bool match = word(0xff8000) == 2 && word(0xff8004) == 4;
        if (!start && match) {
            start = frame;
            check(byte(0xff864f) == 4 && !p1Fighter().supported, "Ken intro");
            if (!twoPlayers) {
                for (bool hold : {false, true})
                    check(!isolated([&] { opening(engine, hold); return 0; }), "opening");
            }
        }
        const bool visible = (visibleCharacter() >= 0);
        if (start && (!match || (twoPlayers && word(0xff8008) == 18))) {
            check(rounds == 2 && between > 0, "complete match");
            check(visible == (match && byte(0xff864f) == 0), "match exit");
            printf("PASS %s Ken: frames %d-%d, %d rounds, %d between rounds, 0 gaps\n",
                   twoPlayers ? "2P" : "1P", start, frame - 1, rounds, between);
            return;
        }
        check(visible == match && (!match || byte(0xff864f) == 4), "match visibility");
        if (word(0xff8004) == 12) check(visibleCharacter() == -1, "selection hidden");
        const bool running = p1Fighter().supported;
        if (running && !fighting) ++rounds;
        if (!running && rounds == 1) ++between;
        fighting = running;
    }
    check(false, "match timeout");
}

void join(Engine& engine) {
    for (int i = 1; i < 2200; ++i) engine.step(selectionKeys(i, 6, false), nullptr);
    check(visibleCharacter() == 4 && p1Fighter().supported, "before join");
    advance(engine, 6, 1 << (buttons + Coin));
    advance(engine, 20);
    advance(engine, 6, 1 << (buttons + Start));
    check(word(0xff8004) == 12, "challenger selection");
    int hidden = 0;
    while (word(0xff8004) == 12 && hidden < 1000) {
        check(visibleCharacter() == -1, "selection visibility");
        engine.step(hidden >= 280 && hidden < 284 ? 1 << (buttons + LP) : 0, nullptr);
        ++hidden;
    }
    check(visibleCharacter() == 4, "after join");
    // The incumbent keeps Ken in this run. Substitute a new P1 at scene entry.
    auto& character = CpsRamFF[0x864f ^ 1];
    character = 1;
    check(visibleCharacter() == 1, "new Honda P1");
    character = 9;
    check(visibleCharacter() == 9, "new Sagat P1");
    printf("PASS 2P join: %d selection frames hidden, P1 4 -> 1 -> 9: on/on/on\n", hidden);
}

void visibilityCases() {
    Engine engine("roms/sf2ce.zip");
    check(!isolated([&] { visibility(engine, false); return 0; }), "1P");
    check(!isolated([&] { visibility(engine, true); return 0; }), "2P");
    check(!isolated([&] { join(engine); return 0; }), "join");
    advance(engine, 1182);
    check(word(0xff8004) == 4 && byte(0xff82d6) && visibleCharacter() == -1, "attract");
    auto& demo = CpsRamFF[0x82d6 ^ 1];
    demo = 0;
    check(visibleCharacter() >= 0, "attract control");
    auto& stage = CpsRamFF[0x89bf ^ 1];
    stage = 11;
    check(visibleCharacter() >= 0, "last battle stage");
    stage = 12;
    check(visibleCharacter() == -1, "bonus");
    puts("PASS attract, stage 11, bonus stage 12");
}

int trial(Engine& engine, int index, bool facingRight) {
    const uint32_t forward = facingRight ? right : left;
    const uint32_t before[] = {0, forward, forward ^ (left | right), down, 0};
    advance(engine, 5, before[index % 5]);
    check(p1Fighter().ready && p1Fighter().facingRight == facingRight, "starting pose");
    check(byte(0xff83c1) == (index % 5 == 3 ? 2 : 0), "standing or crouching");
    Moves move;
    int fire = -1, attempts = 0;
    for (int i = 0; i < 180; ++i) {
        const uint32_t noise = index % 5 == 4 ? ((i * 137 + index) << 2) & moves : 0;
        const uint32_t keys = noise | (i & 3) | ((i * 37u & 0xfff) << buttons);
        uint32_t input = move.next(p1Fighter(), keys, i ? -1 : 0, false, {});
        check((input & ~moves) == (keys & ~moves), "P2, coin, start");
        if (!move.active()) check(input == keys, "restored player input");
        const bool striking = move.active() && (input & punch);
        if (striking) {
            ++attempts;
            if (broken) input &= ~punch;
        }
        engine.step(input, nullptr);
        if (striking && byte(0xff83c1) == 12) fire = i;
        if (fire >= 0 && heightAboveGround() > 0 && !move.active())
            return 1 + fire + (attempts > 1 ? 180 : 0);
        if (!move.active() && fire < 0) break;
    }
    return 0;
}

void jump(Engine& engine, bool held) {
    advance(engine, 8, up);
    check(byte(0xff83c1) == 4, "jump");
    if (!held) advance(engine, 37);
    Moves move;
    int landing = -1, special = -1;
    for (int i = 0; i < 100; ++i) {
        const auto fighter = p1Fighter();
        if (fighter.ready && landing < 0) landing = i;
        const auto input = move.next(fighter, 0, i ? -1 : 0, held, {});
        if (landing < 0) check(!input, "waiting in air");
        engine.step(input, nullptr);
        if (p1Fighter().special && special < 0) {
            special = i;
            check(landing >= 0 && i - landing <= 20, "after landing");
            check(!held || landing > 20, "held beyond buffer");
            printf("jump %s: ready +%d, special +%d\n", held ? "hold" : "tap", landing, i);
        }
        if (special >= 0 && heightAboveGround() > 0) return;
    }
    check(false, "jump command");
}

void retry(Engine& engine) {
    Moves move;
    int punches = 0;
    for (int i = 0; i < 100; ++i) {
        auto input = move.next(p1Fighter(), 0, i ? -1 : 0, false, {});
        if ((input & punch) && ++punches < 3) input &= ~punch;
        engine.step(input, nullptr);
        if (p1Fighter().special && heightAboveGround() > 0) {
            check(punches == 3 && !move.active(), "third attempt");
            puts("PASS core retry after two missed punches");
            return;
        }
    }
    check(false, "retry");
}

constexpr int choices[] = {0,1,2,3,6,7,8,9,11,10,4,5};

void testCharacter(int choice, int id, const char* name) {
    Engine engine("roms/sf2ce.zip");
    boot(engine, choice);
    check(byte(0xff864f) == id, "character selection");
    check(visibleCharacter() == id, "supported character");
    if (!id) {
        check(!isolated([&] { retry(engine); return 0; }), "retry case");
        for (bool held : {false, true})
            check(!isolated([&] { jump(engine, held); return 0; }), "jump case");
    }
    std::vector<int> times;
    int first = 0;
    for (int i = 0; i < samples; ++i) {
        if (i == samples / 2) {
            advance(engine, 25, left << buttons);
            advance(engine, 6, (left | up) << buttons);
            advance(engine, 64);
        }
        const int result = isolated([&] { return trial(engine, i, i < samples / 2); });
        if (result) {
            first += result <= 180;
            times.push_back((result - 1) % 180);
        }
        advance(engine, 1);
    }
    std::sort(times.begin(), times.end());
    printf("%s: %d trials, first %d, total %zu", name, samples, first, times.size());
    if (!times.empty())
        printf(", delay min/median/max %d/%g/%d", times.front(),
               (times[(times.size() - 1) / 2] + times[times.size() / 2]) / 2., times.back());
    puts("");
    fflush(stdout);
    if (first * 100 < samples * 99 || times.size() != samples) {
        fprintf(stderr, "FAIL success rate\n");
        std::exit(1);
    }
}

void boundaries() {
    Moves move;
    Fighter fighter{true, false, true, false};
    for (int i = 0; i < 20; ++i) {
        check(move.next(fighter, left, i ? -1 : 0, false, {}) == left, "buffer pass-through");
        check(move.active() == (i < 19), "20 frame timeout");
    }
    fighter.ready = true;
    int punches = 0;
    for (int i = 0; i < 42; ++i) {
        const auto input = move.next(fighter, left, i ? -1 : 0, false, {});
        punches += !!(input & punch);
        if (i == 41) check(input == left && !move.active(), "retry limit");
    }
    check(punches == 3, "three attempts");
    move.next(fighter, 0, 0, false, {});
    move.clear();
    check(move.next(fighter, left, -1, false, {}) == left, "clear");
    move.next(fighter, 0, 0, false, {});
    check(move.next({}, left, -1, false, {}) == left && !move.active(), "round end");
    puts("PASS timeout, retries, clear, round end");
}

void unsupported() {
    Engine engine("roms/sf2ce.zip");
    boot(engine, 1);
    check(visibleCharacter() == 1, "Honda");
    Moves move;
    for (int i = 0; i < 120; ++i) {
        const uint32_t keys = (i * 17u) & 0xffffff;
        const auto input = move.next(p1Fighter(), keys, i % 4 == 0 ? 3 : -1, true, {});
        check(keys == input && !move.active(), "unsupported pass-through");
        engine.step(input, nullptr);
    }
    puts("PASS unsupported slot, 120 frames");
}

int exercise(Engine& engine, const Move& item, int strength, int manual = 0) {
    Moves moves;
    MoveStrengths settings;
    auto fighter = p1Fighter();
    check(fighter.ready, "initial pose");
    settings.values[fighter.character][item.slot] = Strength(strength);
    uint32_t expected = item.hasStrength() ? 1u << ((item.kick ? LK : LP) + strength) : 0x1c0;
    for (int i = 0; i < manual; ++i) {
        uint32_t keys = down | (fighter.facingRight ? left : right);
        check(moves.next(p1Fighter(), keys, -1, false, settings) == keys, "manual input");
        engine.step(keys, nullptr);
    }
    const int life = byte(0xff86e9);
    int strikes = 0, delay = -1;
    for (int frame = 0; frame < 240; ++frame) {
        const uint32_t keys = moves.next(p1Fighter(), 0, frame ? -1 : item.slot, false, settings);
        if (keys & 0xfc0) {
            check((keys & 0xfc0) == expected, "attack button");
            ++strikes;
        }
        engine.step(keys, nullptr);
        if (p1Fighter().special && delay < 0) {
            check(strikes > 0, "special without attack");
            delay = frame;
            if (item.motion == Motion::Spin) {
                advance(engine, 110);
                if (byte(0xff86e9) == life) return 0;
            }
            if (item.charge) check(delay == std::max(0, item.charge - manual) + 1, "charge delay");
            return delay + 1 + (!item.rapid() && item.motion != Motion::Turn && strikes > 1 ? 120 : 0);
        }
        if (!moves.active()) break;
    }
    return 0;
}

void chargeCases(Engine& engine) {
    Moves moves;
    auto fighter = p1Fighter();
    for (int button = LP; button <= HK; ++button) {
        check(moves.next(fighter, right, 0, false, {}) == (down | left), "auto guard");
        uint32_t keys = right | (1u << button);
        check(moves.next(fighter, keys, -1, false, {}) == keys && !moves.active(), "cancel attack");
    }
    moves.next(fighter, 0, 0, false, {});
    check(moves.next(fighter, 0, 1, false, {}) == (1u << MP) && moves.slot() == 1, "cancel shortcut");
    puts("PASS charge cancellation: six buttons and another shortcut");
    isolated([&] {
        Moves charge;
        advance(engine, 20, right);
        advance(engine, 5);
        int turned = -1;
        for (int frame = 0; frame < 160; ++frame) {
            fighter = p1Fighter();
            if (!fighter.facingRight && turned < 0) turned = frame;
            uint32_t keys = frame < 12 ? left : frame < 18 ? up | left : 0;
            auto input = charge.next(fighter, right | (keys << buttons), frame ? -1 : 0, false, {});
            if (turned == frame) check(input == (down | right), "new back");
            engine.step(input, nullptr);
            if (p1Fighter().special) {
                check(turned > 0 && frame - turned == 64, "charge restarted");
                printf("PASS side change +%d, special +%d\n", turned, frame);
                return 0;
            }
        }
        check(false, "side change timeout");
        return 1;
    });
    isolated([&] {
        Moves charge;
        bool blocked = false;
        for (int frame = 0; frame < 160; ++frame) {
            uint32_t keys = frame < 38 ? left : frame == 38 ? down | (1u << HK) : 0;
            uint32_t input = charge.next(p1Fighter(), keys << buttons, frame ? -1 : 0, false, {});
            engine.step(input, nullptr);
            blocked |= byte(0xff83c1) == 14 && (byte(0xff8409) == 6 || byte(0xff8409) == 8);
            if (p1Fighter().special) {
                check(blocked, "blocked attack");
                printf("PASS guarded hit, special +%d\n", frame);
                return 0;
            }
        }
        check(false, "guard timeout");
        return 1;
    });
}

void heldCases() {
    Fighter fighter{true, true, true, false, 1};
    Moves moves;
    MoveStrengths strengths;
    for (int i = 0; i < 100; ++i) {
        fighter.special = i >= 20;
        auto keys = moves.next(fighter, 0, i ? -1 : 1, true, strengths);
        check(keys == (i % 4 < 2 ? 1u << MP : 0), "held mash");
    }
    fighter.special = false;
    check(!moves.next(fighter, 0, -1, false, strengths) && !moves.active(), "release after special ended");
    fighter.special = false;
    for (int i = 0; i < 12; ++i)
        moves.next(fighter, 0, i ? -1 : 1, true, strengths);
    check(moves.next(fighter, 0, -1, false, strengths) == (1u << MP), "continue after release");
    fighter.special = true;
    check(!moves.next(fighter, 0, -1, false, strengths) && !moves.active(), "stop on success");
    fighter.special = false;
    for (int i = 0; i < 80; ++i)
        moves.next(fighter, 0, i ? -1 : 1, false, strengths);
    check(!moves.next(fighter, 0, -1, false, strengths) && !moves.active(), "mash limit");
    fighter.character = 10;
    for (int i = 0; i < 70; ++i) {
        uint32_t keys = i % 2 ? left : down;
        check(moves.next(fighter, keys, i ? -1 : 1, true, strengths) == (keys | 0x1c0), "held turn");
    }
    check(moves.next(fighter, left, -1, false, strengths) == left, "turn release");
    moves.clear();
    fighter.character = 0;
    for (int level = 0; level < 3; ++level) {
        strengths.values[0][0] = Strength(level);
        moves.next(fighter, 0, 0, false, strengths);
        strengths.values[0][0] = Strength::Heavy;
        moves.next(fighter, 0, -1, false, strengths);
        check(moves.next(fighter, 0, -1, false, strengths) == (down | right | (1u << (LP + level))),
              "strength captured at press");
        moves.clear();
    }
    puts("PASS mash hold/release/limit, turn hold/release, strength changes");
}

void matrix(int id) {
    Engine engine("roms/sf2ce.zip");
    boot(engine, choices[id]);
    check(visibleCharacter() == id, "visible character");
    printf("PASS visible %d %s\n", id, moveTable[id].key);
    if (id == 1) chargeCases(engine);
    const auto& list = *movesFor(id);
    Moves moves;
    for (int slot = 0; slot < 4; ++slot)
        check(moves.state().available[slot] == (list.find(slot) && !(id == 6 && slot == 0)),
              "slot availability");
    if (id == 6) {
        int sent = 0;
        for (int i = 0; i < 20; ++i)
            sent += moves.next(p1Fighter(), 0, i ? -1 : 0, false, {}) != 0;
        check(!sent && !moves.active(), "far throw");
        puts("PASS distant throw: 0 inputs");
        isolated([&] {
            advance(engine, 12, right);
            advance(engine, 20);
            check(!moves.state().available[0], "throw outside range");
            advance(engine, 1, right);
            advance(engine, 20);
            check(moves.state().available[0] && exercise(engine, *list.find(0), 2), "throw at edge");
            return 0;
        });
        advance(engine, 30, right);
        advance(engine, 20);
        check(moves.state().available[0], "near throw");
        isolated([&] {
            advance(engine, 10, up << buttons);
            check(!moves.state().available[0] && !moves.next(p1Fighter(), 0, 0, false, {}), "air throw");
            return 0;
        });
    }
    for (bool facing : {true, false}) {
        if (!facing) {
            advance(engine, id == 6 ? 0 : 25, left << buttons);
            advance(engine, 6, (left | up) << buttons);
            advance(engine, 64);
            if (id == 6) {
                advance(engine, 20, left);
                advance(engine, 10);
            }
        }
        check(p1Fighter().facingRight == facing, "facing");
        for (const auto& item : list.moves) {
            if (!item.key) continue;
            for (int level = 0; level < (item.hasStrength() ? 3 : 1); ++level) {
                int first = 0, total = 0, low = 240, high = 0;
                for (int offset = 0; offset < 10; ++offset) {
                    int result = isolated([&] { return exercise(engine, item, level); });
                    if (result) {
                        ++total;
                        first += result <= 120;
                        int delay = (result - 1) % 120;
                        low = std::min(low, delay);
                        high = std::max(high, delay);
                    }
                    advance(engine, 1);
                }
                printf("%s.%s %c %c first %d/10 total %d/10 delay %d-%d\n", list.key, item.key,
                       facing ? 'R' : 'L', item.hasStrength() ? "LMH"[level] : '-', first, total,
                       total ? low : -1, total ? high : -1);
                if (total != 10) broken = true;
            }
            if (item.rapid() && facing) {
                for (int duration : {1, 3, 6, 9, 15, 30, 60}) {
                    int result = isolated([&] {
                        Moves moves;
                        bool success = false;
                        for (int frame = 0; frame <= 80; ++frame) {
                            const auto keys = moves.next(p1Fighter(), 0, frame ? -1 : item.slot,
                                                         frame < duration, {});
                            if (frame >= duration && success)
                                return int(!keys && !moves.active());
                            engine.step(keys, nullptr);
                            success |= p1Fighter().special;
                        }
                        return 0;
                    });
                    check(result == 1, "mash succeeds and stops after release");
                }
                printf("PASS %s mash holds 1, 3, 6, 9, 15, 30, 60\n", list.key);
            }
            if (item.charge && facing) {
                for (int frames : {item.charge - 4, item.charge - 3}) {
                    isolated([&] {
                        advance(engine, frames, down | left);
                        uint32_t direction = item.motion == Motion::Up ? up : right;
                        advance(engine, 1, direction);
                        advance(engine, 1, direction | (1u << (item.kick ? HK : HP)));
                        check(p1Fighter().special == (frames == item.charge - 3), "charge threshold");
                        return 0;
                    });
                }
                printf("charge %s", item.key);
                for (int manual : {0, item.charge / 2, item.charge}) {
                    int result = isolated([&] { return exercise(engine, item, 2, manual); });
                    check(result && result <= 120, "charge success");
                    printf(" %d:%d", manual, result - 1);
                }
                puts("");
            }
        }
    }
}
}

int main(int argc, char** argv) {
    music::Config config;
    config.mode = music::Mode::Arcade;
    config.deterministic = true;
    music::configure(config);
    int id = -1;
    if (argc == 3 && !strcmp(argv[1], "--character")) {
        char* end;
        id = int(strtol(argv[2], &end, 10));
        if (end == argv[2] || *end || !movesFor(id)) return 2;
    } else if (argc == 2 && !strcmp(argv[1], "--break-punch")) {
        broken = true;
        testCharacter(0, 0, "Ryu");
        return 1;
    } else if (argc != 1) return 2;
    if (id <= 0) {
        boundaries();
        heldCases();
        visibilityCases();
        unsupported();
    }
    for (int i = 0; i < 12; ++i) {
        if (id >= 0 && id != i) continue;
        if (i == 0 || i == 4 || i == 9) testCharacter(choices[i], i, moveTable[i].key);
        matrix(i);
    }
    return broken ? 1 : 0;
}
