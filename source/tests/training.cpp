// Runs the real CPS1 core to a two-player fight, then forks one child per case so that every case
// starts from the same frame. Custom checks: the build defines NDEBUG.
#include "engine.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern unsigned char* CpsRamFF;

namespace {
using namespace game;
using Life = TrainingSettings::Life;
using Dummy = TrainingSettings::Dummy;
using Keys = std::function<uint32_t(int)>;

int failures = 0, checks = 0;
void check(bool ok, const std::string& what) {
    ++checks;
    if (ok) return;
    ++failures;
    printf("    FAIL %s\n", what.c_str());
}

int byte(uint32_t a) { return CpsRamFF[(a & 0xffff) ^ 1]; }
int number(uint32_t a) { return int16_t(byte(a) << 8 | byte(a + 1)); }
void put(uint32_t a, int v) { CpsRamFF[(a & 0xffff) ^ 1] = uint8_t(v); }
void put2(uint32_t a, int v) { put(a, v >> 8); put(a + 1, v); }
int state(int p) { return byte(0xff83c1 + p * 0x300); }
int life(int p) { return number(0xff83e8 + p * 0x300); }
int x(int p) { return number(0xff83c4 + p * 0x300); }
int y(int p) { return number(0xff83c8 + p * 0x300); }
uint32_t k(int player, int button) { return 1u << (button + player * buttons); }
uint32_t tap(int i, int from, uint32_t keys, int length = 4) { return i >= from && i < from + length ? keys : 0; }
Engine* engine;
// Yellow pixels of the life bar on the native picture: 144 when full, one per point of life.
int bar(int p) {
    int yellow = 0;
    for (int i = 0; i < 144; ++i) {
        uint32_t c = engine->image()[22 * width + (p ? 208 : 32) + i];
        yellow += (c >> 16 & 255) > 200 && (c >> 8 & 255) > 180 && (c & 255) < 90;
    }
    return yellow;
}
// The bar may lag behind a refill by a moment only: true while it stays empty although life is full.
struct BarWatch {
    int full[2]{}, stale[2]{}, least[2]{144, 144};
    void look() {
        for (int p = 0; p < 2; ++p) {
            full[p] = life(p) == 144 ? full[p] + 1 : 0;
            stale[p] += full[p] > 2 && bar(p) != 144;
            least[p] = std::min(least[p], bar(p));
        }
    }
};
constexpr int fightFrame = 2060;

// Characters by their place on the selection screen: 0..5 top row (Ryu first), 6..11 bottom row (Ken first).
uint32_t boot(int i, int p1 = 0, int p2 = 6) {
    uint32_t keys = tap(i, 240, k(0, Coin)) | tap(i, 260, k(1, Coin)) | tap(i, 1100, k(0, Start)) |
        tap(i, 1210, k(1, Start)) | tap(i, 1400, k(0, LP)) | tap(i, 1420, k(1, LP));
    for (int c = 0; c < p1 % 6; ++c) keys |= tap(i, 1290 + c * 16, k(0, Right));
    for (int c = 0; c < p2 % 6; ++c) keys |= tap(i, 1290 + c * 16, k(1, Right));
    if (p1 >= 6) keys |= tap(i, 1270, k(0, Down));
    if (p2 < 6) keys |= tap(i, 1270, k(1, Up));
    return keys;
}

void enter(int p1 = 0, int p2 = 6) {
    for (int i = 1; i <= fightFrame; ++i) engine->step(boot(i, p1, p2), nullptr);
}
void run(int frames, const Keys& keys, const std::function<void(int)>& after = {}) {
    for (int i = 0; i < frames; ++i) {
        engine->step(keys(i), nullptr);
        if (after) after(i);
    }
}
void idle(int frames) { run(frames, [](int) { return 0u; }); }
void separate(int gap) { put2(0xff83c4, 600); put2(0xff86c4, 600 + gap); }
TrainingSettings on() {
    TrainingSettings s;
    s.enabled = true;
    return s;
}
void dummy(Dummy d) {
    auto s = on();
    s.dummy = d;
    engine->training().setSettings(s);
}
Keys attack(int at, uint32_t keys) {
    return [=](int i) { return tap(i, at, keys); };
}
Keys hadouken(int at) {
    return [=](int i) {
        return tap(i, at, k(0, Down), 8) | tap(i, at + 4, k(0, Right), 9) | tap(i, at + 9, k(0, HP));
    };
}

int passed = 0, failed = 0, seed = 0;
void test(const char* name, const std::function<void()>& body) {
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
        try { body(); }
        catch (const std::exception& error) { check(false, error.what()); }
        if (!checks) check(false, "no checks ran");
        printf("%s %s (%d checks)\n", failures ? "FAILED" : "ok    ", name, checks);
        fflush(stdout);
        _exit(failures ? 1 : 0);
    }
    int status = 1;
    if (child < 0 || waitpid(child, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
        ++failed;
        if (child > 0 && WIFSIGNALED(status)) printf("FAILED %s: signal %d\n", name, WTERMSIG(status));
    } else ++passed;
}

uint64_t digest(uint64_t hash) {
    auto add = [&](const void* data, size_t size) {
        for (size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001b3ull;
    };
    add(engine->image().data(), engine->image().size() * 4);
    add(engine->sound().data(), engine->sound().size() * 2);
    return hash;
}

// Title, selection and introduction must run exactly as without training mode.
void boots() {
    auto s = on();
    s.life = {Life::Keep, Life::Refill};
    s.stopTimer = s.noDizzy = true;
    s.dummy = Dummy::Jump;
    auto play = [](const TrainingSettings& settings, bool reset, int frames, int* firstActive) {
        engine->training().setSettings(settings);
        if (reset) engine->training().requestReset(TrainingReset::Left);
        uint64_t hash = 0xcbf29ce484222325ull;
        for (int i = 1; i <= frames; ++i) {
            engine->step(boot(i), nullptr);
            hash = digest(hash);
            if (firstActive && !*firstActive && engine->training().view().active) *firstActive = i;
        }
        return hash;
    };
    // Children report through a pipe, because each one needs a freshly booted machine.
    auto child = [&](const TrainingSettings& settings, bool reset, int frames, int* firstActive) {
        int ends[2];
        if (pipe(ends)) throw std::runtime_error("pipe");
        uint64_t result[2]{};
        pid_t id = fork();
        if (!id) {
            int first = 0;
            result[0] = play(settings, reset, frames, &first);
            result[1] = uint64_t(first);
            ssize_t n = write(ends[1], result, sizeof result);
            _exit(n == sizeof result ? 0 : 1);
        }
        close(ends[1]);
        if (read(ends[0], result, sizeof result) != sizeof result) throw std::runtime_error("child failed");
        close(ends[0]);
        waitpid(id, nullptr, 0);
        if (firstActive) *firstActive = int(result[1]);
        return result[0];
    };
    test("title, selection and introduction are untouched; the fight is not", [&] {
        int first = 0;
        child(s, true, fightFrame, &first);
        check(first > 1900 && first < fightFrame, "active first on frame " + std::to_string(first));
        check(child({}, false, first - 1, nullptr) == child(s, true, first - 1, nullptr), "same image and sound before the fight");
        check(child({}, false, first + 60, nullptr) != child(s, true, first + 60, nullptr), "different once the fight runs");
    });
    test("disabled training changes nothing, whatever its other settings", [&] {
        auto off = s;
        off.enabled = false;
        check(child({}, false, 2400, nullptr) == child(off, true, 2400, nullptr), "same image and sound");
    });
}

// One attack by P1. Returns the life P2 lost before any refill.
struct Result {
    int damage = 0;
    bool low = false, high = false, guardState = false;
};
Result strike(int gap, int mode, int button, int at = 12) {
    separate(gap);
    Result result;
    int before = life(1);
    run(90, [&](int i) {
        return tap(i, at, k(0, button)) | (mode == 1 && i < 50 ? k(0, Down) : 0) | (mode == 2 ? tap(i, 5, k(0, Up)) : 0);
    }, [&](int) {
        result.damage = std::max(result.damage, before - life(1));
        auto v = engine->training().view();
        result.low |= v.guarding && v.guardLow;
        result.high |= v.guarding && !v.guardLow;
        result.guardState |= state(1) == 8;
    });
    return result;
}

void lifeCases() {
    test("life: normal keeps the damage", [] {
        engine->training().setSettings(on());
        int damage = strike(45, 0, HP).damage;
        check(damage > 10, "hit for " + std::to_string(damage));
        idle(120);
        check(life(1) == 144 - damage, "life stays down");
    });
    for (int victim = 0; victim < 2; ++victim)
        test(victim ? "life: P2 keep, hurt but never knocked out" : "life: P1 keep, hurt but never knocked out", [=] {
            auto s = on();
            s.life[victim] = Life::Keep;
            engine->training().setSettings(s);
            for (int round = 0; round < 12; ++round) {
                separate(45);
                bool hurt = false, dropped = false;
                run(80, attack(5, k(1 - victim, HP)), [&](int) {
                    hurt |= state(victim) == 14;
                    dropped |= life(victim) < 144;
                });
                check(hurt && dropped, "round " + std::to_string(round) + " has a hit reaction");
                check(life(victim) == 144, "full again");
            }
            check(engine->training().view().active, "round still runs after 12 heavy punches");
        });
    test("life: normal is knocked out by the same punches", [] {
        engine->training().setSettings(on());
        for (int round = 0; round < 12 && life(1) >= 0; ++round) {
            separate(45);
            run(80, attack(5, k(0, HP)));
        }
        check(life(1) < 0, "P2 life " + std::to_string(life(1)));
        check(!engine->training().view().active, "inactive after the knockout");
    });
    test("life: keep turned on at 1 point survives; other player unaffected", [] {
        auto s = on();
        s.life[1] = Life::Keep;
        put2(0xff86e8, 1); put2(0xff86ea, 1);
        put2(0xff83e8, 50); put2(0xff83ea, 50);
        engine->training().setSettings(s);
        strike(45, 0, HP);
        check(life(1) == 144 && life(0) == 50, "P2 full, P1 still 50");
    });
    for (auto mode : {Life::Keep, Life::Refill})
        test(mode == Life::Keep ? "life: keep has the same reactions as normal" : "life: refill has the same reactions as normal", [=] {
            // Six attacks, a hadouken, and the same against a guard: P2's state on every frame.
            for (auto pose : {Dummy::Stand, Dummy::Block}) for (int move = 0; move < 7; ++move) {
                std::vector<int> states[2];
                for (int pass = 0; pass < 2; ++pass) {
                    int ends[2];
                    if (pipe(ends)) throw std::runtime_error("pipe");
                    if (!fork()) {
                        auto s = on();
                        s.dummy = pose;
                        if (pass) s.life[1] = mode;
                        engine->training().setSettings(s);
                        separate(move == 6 ? 120 : 45);
                        int trace[110];
                        run(110, move == 6 ? hadouken(5) : attack(5, k(0, LP + move)), [&](int i) { trace[i] = state(1) * 1000 + x(1); });
                        _exit(write(ends[1], trace, sizeof trace) == sizeof trace ? 0 : 1);
                    }
                    close(ends[1]);
                    states[pass].resize(110);
                    check(read(ends[0], states[pass].data(), 440) == 440, "child");
                    close(ends[0]);
                    wait(nullptr);
                }
                bool reacted = std::any_of(states[1].begin(), states[1].end(), [](int s) { return s / 1000 == 14; });
                check(reacted && states[0] == states[1], "same states and positions, move " + std::to_string(move) + (pose == Dummy::Block ? " guarded" : ""));
            }
        });
    test("life: refill waits for the end of the combo", [] {
        auto s = on();
        s.life[1] = Life::Refill;
        engine->training().setSettings(s);
        separate(45);
        int early = 0, refilled = 0, damage = 0;
        run(160, attack(5, k(0, HP)), [&](int i) {
            damage = std::max(damage, 144 - life(1));
            if (damage && engine->training().view().combos[0].running && life(1) == 144) ++early;
            if (damage && !refilled && life(1) == 144) refilled = i;
        });
        check(damage > 10 && !early, "no refill while P2 is stunned");
        check(refilled > 40, "refilled on frame " + std::to_string(refilled));
    });
}

// The life bar on the screen, for every way of losing life.
void barCases() {
    const char* names[] = {"one punch", "combo", "hadouken", "throw", "chip damage", "eight punches in a row"};
    for (int victim = 0; victim < 2; ++victim) for (auto mode : {Life::Keep, Life::Refill}) for (int kind = 0; kind < 6; ++kind)
        test((std::string("life bar: P") + std::to_string(victim + 1) + (mode == Life::Keep ? " keep, " : " refill, ") + names[kind]).c_str(), [=] {
            auto s = on();
            s.life[victim] = mode;
            s.stopTimer = true;
            engine->training().setSettings(s);
            const int hitter = 1 - victim, ahead = victim ? Right : Left;
            separate(kind == 3 ? 24 : kind == 2 || kind == 4 ? 120 : 45);
            BarWatch watch;
            int previous = life(victim), hits = 0, lost = 0, last = 0, wrong = 0;
            const int length = kind == 5 ? 480 : 240;
            run(length + 760, [=](int i) {
                auto h = [=](int button) { return k(hitter, button); };
                switch (kind) {
                case 0: return tap(i, 5, h(HP));
                case 1: return tap(i, 2, h(Down), 11) | tap(i, 5, h(MK), 3) | tap(i, 9, h(ahead), 9) | tap(i, 13, h(HP));
                case 2: case 4:
                    return tap(i, 5, h(Down), 8) | tap(i, 9, h(ahead), 9) | tap(i, 14, h(HP)) |
                        (kind == 4 && i > 18 && i < 120 ? k(victim, ahead) | k(victim, Down) : 0);
                case 3: return tap(i, 2, h(ahead), 8) | tap(i, 6, h(HP));
                default: return i < length ? tap(i % 60, 2, h(HP)) | (i % 60 > 40 ? h(ahead) : 0) : 0;
                }
            }, [&](int i) {
                watch.look();
                int now = life(victim);
                if (now < previous) { ++hits; lost += previous - now; last = i; }
                previous = now;
                if (i > last + 200 && bar(victim) != 144) ++wrong;
                // While refill waits for the end of the combo, the bar goes down as usual.
                if (mode == Life::Refill && hits && now < 144 && i - last > 40) check(bar(victim) == now, "bar shows " + std::to_string(now));
            });
            check(kind == 1 ? hits == 2 : kind == 5 ? hits >= 3 : hits == 1, std::to_string(hits) + " hits");
            check(kind == 4 ? lost > 0 && lost < 6 : lost > 10, "lost " + std::to_string(lost));
            check(length + 760 - last > 800 && !wrong, "full for 600 frames; wrong on " + std::to_string(wrong));
            check(bar(victim) == 144 && bar(1 - victim) == 144, "bars at the end " + std::to_string(bar(0)) + ' ' + std::to_string(bar(1)));
            check(!watch.stale[0] && !watch.stale[1], "never red with full life; frames " + std::to_string(watch.stale[victim]));
            if (mode == Life::Keep) check(watch.least[victim] >= 142, "keep hardly moves the bar: " + std::to_string(watch.least[victim]));
            else check(watch.least[victim] < (kind == 4 ? 144 : 135), "refill shows the damage: " + std::to_string(watch.least[victim]));
        });
    for (auto mode : {Life::Normal, Life::Keep, Life::Refill})
        for (auto reset : {TrainingReset::Start, TrainingReset::Left, TrainingReset::Right})
            test(("life bar: reset " + std::to_string(int(reset)) + " after a hit, life mode " + std::to_string(int(mode))).c_str(), [=] {
                auto s = on();
                s.life = {mode, mode};
                s.stopTimer = true;
                engine->training().setSettings(s);
                BarWatch watch;
                separate(45);
                run(100, [](int i) { return tap(i, 5, k(0, HP)) | tap(i, 55, k(1, HP)); }, [&](int i) {
                    watch.look();
                    if (i == 80) engine->training().requestReset(reset);
                });
                run(200, [](int) { return 0u; }, [&](int) { watch.look(); });
                check(!engine->training().view().resetPending, "reset done");
                check(mode != Life::Normal || life(1) < 144, "normal keeps the damage");
                run(600, [](int) { return 0u; }, [&](int) {
                    check(bar(0) == life(0) && bar(1) == life(1), "bars show the life");
                    check(mode == Life::Normal || (life(0) == 144 && life(1) == 144), "full");
                });
                check(!watch.stale[0] && !watch.stale[1], "never red with full life");
            });
    test("life bar: keep turned on while the bar is still falling, then off again", [] {
        engine->training().setSettings(on());
        strike(45, 0, HP);
        separate(45);
        run(12, attack(1, k(0, HP)));
        auto s = on();
        s.life[1] = Life::Keep;
        engine->training().setSettings(s);
        BarWatch watch;
        run(300, [](int) { return 0u; }, [&](int) { watch.look(); });
        check(bar(1) == 144 && !watch.stale[1], "full");
        engine->training().setSettings({});
        run(300, [](int) { return 0u; }, [](int) { check(bar(1) == 144, "stays full when off"); });
        separate(45);
        run(120, attack(5, k(0, HP)));
        check(life(1) < 144 && bar(1) == life(1), "normal damage again");
    });
}

void clockAndDizzyCases() {
    for (bool stop : {false, true})
        test(stop ? "timer: stopped at 99" : "timer: runs when not stopped", [=] {
            auto s = on();
            s.stopTimer = stop;
            engine->training().setSettings(s);
            int lowest = 99;
            run(900, [](int) { return 0u; }, [&](int) {
                lowest = std::min(lowest, engine->training().view().timer);
                check(!stop || byte(0xff8abe) == 0x99, "BCD 99 in memory");
            });
            check(stop ? lowest == 99 : lowest < 85, "lowest " + std::to_string(lowest));
        });
    for (bool off : {false, true})
        for (int victim = 0; victim < 2; ++victim)
            test(((off ? "dizzy: prevented for P" : "dizzy: happens normally to P") + std::to_string(victim + 1)).c_str(), [=] {
                auto s = on();
                s.noDizzy = off;
                s.life = {Life::Keep, Life::Keep};
                engine->training().setSettings(s);
                int hits = 0;
                bool dizzy = false;
                // Repeated heavy punches; the dizzy pose is phase 8 of the hurt state.
                for (int round = 0; round < 25; ++round) {
                    separate(45);
                    run(54, attack(1, k(1 - victim, HP)), [&](int) {
                        dizzy |= state(victim) == 14 && byte(0xff83c2 + victim * 0x300) == 2 && byte(0xff83c3 + victim * 0x300) >= 8;
                    });
                    hits = engine->training().view().combos[1 - victim].last;
                }
                check(hits > 0, "punches land");
                check(dizzy == !off, dizzy ? "became dizzy" : "never dizzy");
            });
}

void poseCases() {
    test("dummy: human keeps the P2 keys", [] {
        engine->training().setSettings(on());
        int start = x(1);
        run(30, [](int) { return k(1, Left); });
        check(x(1) < start - 40, "P2 walked");
    });
    test("dummy: stand ignores the P2 keys", [] {
        dummy(Dummy::Stand);
        int start = x(1);
        run(60, [](int i) { return k(1, Left) | tap(i, 20, k(1, HP)) | k(1, Down); }, [](int) { check(state(1) == 0, "standing"); });
        check(x(1) == start, "P2 did not move");
    });
    test("dummy: crouch", [] {
        dummy(Dummy::Crouch);
        idle(10);
        run(100, [](int) { return 0u; }, [](int) { check(state(1) == 2, "crouching"); });
    });
    for (auto pose : {Dummy::Jump, Dummy::Stand})
        test(pose == Dummy::Jump ? "dummy: jump keeps jumping" : "dummy: stand never jumps", [=] {
            dummy(pose);
            int takeoffs = 0, last = 40;
            run(260, [](int) { return 0u; }, [&](int) {
                takeoffs += y(1) > 40 && last <= 40;
                last = y(1);
            });
            check(pose == Dummy::Jump ? takeoffs >= 5 : !takeoffs, std::to_string(takeoffs) + " jumps");
        });
}

void guardCases() {
    const char* names[] = {"LP", "MP", "HP", "LK", "MK", "HK"};
    const char* modes[] = {"standing", "crouching", "jumping"};
    // Frames at which a jump attack still reaches a standing opponent before landing.
    const int jumpAt[] = {28, 28, 38, 28, 34, 34};
    for (int mode = 0; mode < 3; ++mode)
        for (int button = LP; button <= HK; ++button) {
            const int gap = mode == 2 ? 60 : 45, at = mode == 2 ? jumpAt[button - LP] : 12;
            const bool kick = button >= LK, wantLow = mode == 1 && kick, wantHigh = mode == 2 || (mode == 1 && button == HP);
            test((std::string("block: ") + modes[mode] + ' ' + names[button - LP]).c_str(), [=] {
                dummy(Dummy::Block);
                auto r = strike(gap, mode, button, at);
                check(r.guardState && r.damage == 0, "guarded, damage " + std::to_string(r.damage));
                if (wantLow) check(r.low, "guarded low");
                if (wantHigh) check(r.high, "guarded high");
                if (mode == 2) check(!r.low, "never low against a jump");
            });
            test((std::string("  control, dummy stands: ") + modes[mode] + ' ' + names[button - LP]).c_str(), [=] {
                dummy(Dummy::Stand);
                int damage = strike(gap, mode, button, at).damage;
                check(damage > 0, "the same attack hits, damage " + std::to_string(damage));
            });
        }
    for (auto pose : {Dummy::Block, Dummy::Stand})
        for (int gap : {60, 176})
            test((std::string(pose == Dummy::Block ? "block: hadouken from " : "  control, dummy stands: hadouken from ") + std::to_string(gap)).c_str(), [=] {
                dummy(pose);
                separate(gap);
                int combo = 0, lost = 0, guarded = 0;
                run(130, hadouken(5), [&](int) {
                    combo = std::max(combo, engine->training().view().combos[0].hits);
                    lost = std::max(lost, 144 - life(1));
                    guarded += state(1) == 14 && (byte(0xff8709) == 6 || byte(0xff8709) == 8);
                });
                if (pose == Dummy::Block) check(guarded > 0 && !combo && lost < 6, "guarded; chip " + std::to_string(lost));
                else check(combo == 1 && lost >= 10 && !guarded, "hit for " + std::to_string(lost));
            });
    // P1 jumps over P2, then attacks from the other side.
    for (auto pose : {Dummy::Block, Dummy::Stand})
        test(pose == Dummy::Block ? "block: every ground attack after P1 changed sides" : "  control, dummy stands: attacks after P1 changed sides", [=] {
            for (int button : {LP, HP, LK, HK}) for (bool low : {false, true}) {
                dummy(pose);
                engine->training().clearCombos();
                put2(0xff86e8, 144); put2(0xff86ea, 144);
                separate(60);
                run(90, [](int i) { return tap(i, 5, k(0, Up) | k(0, Right), 8); });
                check(x(0) > x(1), "P1 is on the right");
                run(30, [](int) { return k(0, Left); });
                run(70, [=](int i) { return tap(i, 6, k(0, button)) | (low && i < 30 ? k(0, Down) : 0); });
                int hits = engine->training().view().combos[0].hits;
                check(pose == Dummy::Block ? !hits : hits >= 1, std::to_string(button) + (low ? " low" : " high") + " hits " + std::to_string(hits));
            }
        });
    // Jump kicks on the way over: P1 is on the far side when they connect.
    for (auto pose : {Dummy::Block, Dummy::Stand})
        test(pose == Dummy::Block ? "block: jump attacks while P1 changes sides" : "  control, dummy stands: jump attacks while P1 changes sides", [=] {
            int crossed = 0, reached = 0;
            for (int gap = 80; gap <= 116; gap += 4) for (int at = 24; at <= 40; at += 4) {
                dummy(pose);
                separate(gap);
                engine->training().clearCombos();
                run(90, [=](int i) { return tap(i, 5, k(0, Up) | k(0, Right), 8) | tap(i, at, k(0, HK)); }, [&](int) {
                    // Hit stop of the attacker: the attack made contact on this frame.
                    if (byte(0xff8405) >= 10 && state(0) == 4) { ++reached; crossed += x(0) > x(1); }
                });
                int hits = engine->training().view().combos[0].hits;
                if (pose == Dummy::Block) check(!hits, "gap " + std::to_string(gap) + " at " + std::to_string(at));
                idle(30);
            }
            check(reached > 0 && crossed > 0, std::to_string(crossed) + " contact frames behind P2");
        });
    for (auto pose : {Dummy::BlockAfterHit, Dummy::Stand, Dummy::Block})
        test(pose == Dummy::BlockAfterHit ? "block after hit: first lands, second is blocked, open again later" :
             pose == Dummy::Stand ? "  control, dummy stands: both land" : "  control, full block: neither lands", [=] {
            dummy(pose);
            auto punch = [](int rest) {
                separate(45);
                engine->training().clearCombos();
                run(50 + rest, attack(3, k(0, HP)));
                return engine->training().view().combos[0].hits;
            };
            int first = punch(0), second = punch(150), third = punch(0);
            bool after = pose == Dummy::BlockAfterHit;
            check(first == (pose != Dummy::Block), "first: " + std::to_string(first));
            check(second == (pose == Dummy::Stand), "second: " + std::to_string(second));
            check(third == (after || pose == Dummy::Stand), "third, after a pause: " + std::to_string(third));
        });
}

void resetCases() {
    struct Place { TrainingReset reset; const char* name; int p1, p2; };
    for (Place place : {Place{TrainingReset::Start, "start", 552, 728}, Place{TrainingReset::Left, "left corner", 393, 293},
                        Place{TrainingReset::Right, "right corner", 886, 986}})
        for (bool swapped : {false, true})
            test((std::string("reset: ") + place.name + (swapped ? ", from the other side" : "")).c_str(), [=] {
                engine->training().setSettings(on());
                if (swapped) { put2(0xff83c4, 800); put2(0xff86c4, 640); idle(5); }
                engine->training().requestReset(place.reset);
                check(engine->training().view().resetPending, "pending");
                int took = 0;
                run(150, [](int) { return 0u; }, [&](int i) { if (!took && !engine->training().view().resetPending) took = i; });
                check(took > 0 && took < 125, "took " + std::to_string(took) + " frames");
                check(std::abs(x(0) - place.p1) <= 6 && std::abs(x(1) - place.p2) <= 12, "x " + std::to_string(x(0)) + ' ' + std::to_string(x(1)));
                check(byte(0xff83d0) == (x(0) < x(1)) && byte(0xff86d0) == (x(1) < x(0)), "face each other");
                int camera = number(0xff8bc4);
                check(x(0) - camera > 20 && x(0) - camera < 364 && x(1) - camera > 20 && x(1) - camera < 364, "both on screen");
                run(30, [&](int) { return k(0, x(0) < x(1) ? Left : Right); });
                check(std::abs(x(0) - place.p1) > 30, "P1 can walk again");
            });
    test("reset: none requested, nobody moves", [] {
        engine->training().setSettings(on());
        idle(150);
        check(x(0) == 552 && x(1) == 728, "still at the start");
    });
    test("reset: waits for a jump and for a hit reaction", [] {
        engine->training().setSettings(on());
        run(20, [](int) { return k(0, Up); });
        check(y(0) > 40, "P1 is in the air");
        engine->training().requestReset(TrainingReset::Left);
        int held = 0;
        while (y(0) > 40 && held++ < 90) { idle(1); check(x(0) == 552 && x(1) == 728, "not moved in the air"); }
        idle(150);
        check(x(0) == 393, "moved after landing");
        separate(45);
        idle(70);
        separate(45);
        run(12, attack(1, k(0, HP)));
        check(state(1) == 14, "P2 is hurt");
        engine->training().requestReset(TrainingReset::Right);
        int stunned = 0;
        while (state(1) == 14 && stunned++ < 90) { idle(1); check(x(0) < 700, "not moved while hurt"); }
        idle(150);
        check(x(0) == 886, "moved afterwards");
    });
    test("reset: waits until a hadouken is gone", [] {
        engine->training().setSettings(on());
        run(30, hadouken(2));
        bool flying = false;
        for (int i = 0; i < 8; ++i) flying |= byte(0xff9376 + i * 0xc0) != 0;
        check(flying, "hadouken on screen");
        engine->training().requestReset(TrainingReset::Left);
        run(10, [](int) { return 0u; }, [](int) { check(x(0) == 552, "not moved"); });
        idle(250);
        check(x(0) == 393 && !engine->training().view().resetPending, "moved afterwards");
    });
    test("reset: a jumping dummy comes to rest first", [] {
        dummy(Dummy::Jump);
        idle(60);
        engine->training().requestReset(TrainingReset::Right);
        idle(200);
        check(!engine->training().view().resetPending && x(0) == 886, "done");
    });
    test("reset: turning training off drops the request", [] {
        engine->training().requestReset(TrainingReset::Left);
        idle(150);
        check(x(0) == 552 && !engine->training().view().resetPending, "not moved");
    });
}

void counterCases() {
    test("combo: two separate hits are two combos of one", [] {
        engine->training().setSettings(on());
        int first = strike(45, 0, HP).damage;
        idle(30);
        auto a = engine->training().view().combos[0];
        check(a.hits == 1 && a.damage == first && a.last == first && !a.running, "first");
        int before = life(1);
        strike(45, 0, LP);
        auto b = engine->training().view().combos[0];
        check(b.hits == 1 && b.last == before - life(1) && b.damage == b.last && b.best == 1, "second");
        check(!engine->training().view().combos[1].hits, "P2 has none");
    });
    for (auto mode : {Life::Normal, Life::Keep, Life::Refill})
        test(("combo: crouching MK into hadouken counts two, life mode " + std::to_string(int(mode))).c_str(), [=] {
            auto s = on();
            s.life[1] = mode;
            engine->training().setSettings(s);
            separate(45);
            int stunBroken = 0, lost = 0, previous = life(1), hits = 0;
            run(90, [](int i) {
                return tap(i, 2, k(0, Down), 11) | tap(i, 5, k(0, MK), 3) | tap(i, 9, k(0, Right), 9) | tap(i, 13, k(0, HP));
            }, [&](int) {
                int now = life(1);
                if (now < previous) { lost += previous - now; ++hits; }
                previous = now;
                if (hits == 1 && state(1) != 14) ++stunBroken;
            });
            auto c = engine->training().view().combos[0];
            check(hits == 2 && !stunBroken, "RAM: " + std::to_string(hits) + " hits without recovery");
            check(c.hits == 2 && c.best == 2 && c.damage == lost && c.last < lost, "view: " + std::to_string(c.hits) + " hits, " + std::to_string(c.damage));
            engine->training().clearCombos();
            idle(1);
            check(!engine->training().view().combos[0].best, "cleared");
        });
    test("combo: a throw counts once, when it does its damage", [] {
        engine->training().setSettings(on());
        separate(24);
        run(220, [](int i) { return tap(i, 2, k(0, Right), 8) | tap(i, 6, k(0, HP)); });
        auto c = engine->training().view().combos[0];
        check(c.hits == 1 && c.damage == 144 - life(1) && c.damage > 20, std::to_string(c.hits) + " hits, " + std::to_string(c.damage));
    });
    test("combo: a throw after an earlier combo starts at one", [] {
        engine->training().setSettings(on());
        strike(45, 0, HP);
        idle(30);
        separate(24);
        run(220, [](int i) { return tap(i, 2, k(0, Right), 8) | tap(i, 6, k(0, HP)); });
        check(engine->training().view().combos[0].hits == 1, "one hit");
    });
    test("time over: inactive, and a stopped timer does not revive the round", [] {
        engine->training().setSettings(on());
        put2(0xff8abe, 0x0105);
        idle(120);
        check(number(0xff8abe) == 0 && !engine->training().view().active, "inactive at zero");
        auto s = on();
        s.stopTimer = true;
        s.dummy = Dummy::Jump;
        engine->training().setSettings(s);
        idle(60);
        check(number(0xff8abe) == 0 && !engine->training().view().active, "still inactive");
    });
    test("combo: P2's hits are counted for P2; reading writes nothing", [] {
        engine->training().setSettings(on());
        separate(45);
        run(60, attack(3, k(1, HP)));
        auto v = engine->training().view();
        check(v.combos[1].hits == 1 && v.combos[1].damage == 144 - life(0) && !v.combos[0].hits, "P2 1 hit");
    });
    test("enabled with every option off: same image and sound as without", [] {
        uint64_t hashes[2];
        for (int pass = 0; pass < 2; ++pass) {
            int ends[2];
            if (pipe(ends)) throw std::runtime_error("pipe");
            if (!fork()) {
                if (pass) engine->training().setSettings(on());
                uint64_t hash = 1;
                run(300, [](int i) { return hadouken(5)(i) | tap(i, 100, k(0, Right), 40) | tap(i, 145, k(0, HP)) | tap(i, 200, k(1, HK)); },
                    [&](int) { hash = digest(hash); });
                _exit(write(ends[1], &hash, 8) == 8 ? 0 : 1);
            }
            close(ends[1]);
            check(read(ends[0], &hashes[pass], 8) == 8, "child");
            close(ends[0]);
            wait(nullptr);
        }
        check(hashes[0] == hashes[1], "same");
    });
}

void historyCases() {
    test("inputs: directions, buttons and durations", [] {
        engine->training().setSettings(on());
        idle(10);
        run(12, [](int i) { return i < 4 ? k(0, Down) : i < 7 ? k(0, Down) | k(0, Right) : k(0, Right) | k(0, HP) | (i >= 10 ? k(0, LK) : 0); });
        run(5, [](int) { return k(0, Left) | k(0, Right) | k(1, Up) | k(1, HP); });
        auto v = engine->training().view();
        const int want[][3] = {{5, 0, 5}, {6, 4 | 8, 2}, {6, 4, 3}, {3, 0, 3}, {2, 0, 4}, {5, 0, 10}};
        check(v.inputCount == 6, std::to_string(v.inputCount) + " entries");
        for (int i = 0; i < 6; ++i)
            check(v.inputs[i].direction == want[i][0] && v.inputs[i].buttons == want[i][1] && int(v.inputs[i].frames) == want[i][2], "entry " + std::to_string(i));
    });
    test("inputs: newest 16 only; nothing when off", [] {
        run(20, [](int i) { return i & 1 ? k(0, LP) : 0; });
        check(!engine->training().view().inputCount, "off: empty");
        engine->training().setSettings(on());
        run(40, [](int i) { return i & 1 ? k(0, LP) : k(0, MP); });
        auto v = engine->training().view();
        check(v.inputCount == 16 && v.inputs[0].buttons == 1 && v.inputs[15].buttons == 2, "16, newest first");
        engine->training().setSettings({});
        idle(1);
        check(!engine->training().view().inputCount && !engine->training().view().active, "cleared when turned off");
    });
}

void otherCases() {
    test("settings and view from another thread", [] {
        std::atomic<bool> stop{false}, torn{false};
        std::atomic<int> reads{0};
        std::thread ui([&] {
            for (int i = 0; !stop; ++i) {
                // Two self-consistent settings: a mixture would be a torn copy.
                auto s = on();
                if (i & 1) { s.life = {Life::Keep, Life::Keep}; s.stopTimer = true; s.dummy = Dummy::Block; }
                engine->training().setSettings(s);
                auto got = engine->training().settings();
                torn = torn || (got.stopTimer != (got.dummy == Dummy::Block));
                if (i % 50 == 0) engine->training().requestReset(TrainingReset(1 + i / 50 % 3));
                auto v = engine->training().view();
                torn = torn || v.inputCount < 0 || v.inputCount > 16 || v.combos[0].last > v.combos[0].damage;
                ++reads;
            }
        });
        run(1500, [](int i) { return tap(i % 60, 5, k(0, HP)) | (i % 200 < 40 ? k(0, Right) : 0); });
        stop = true;
        ui.join();
        check(!torn && reads > 100, std::to_string(reads) + " reads");
    });
    test("command line items", [] {
        auto [s, reset] = Training::parse("p1life=refill,p2life=keep,timer=stop,dizzy=off,dummy=block-after-hit,reset=right");
        check(s.enabled && s.life[0] == Life::Refill && s.life[1] == Life::Keep && s.stopTimer && s.noDizzy &&
              s.dummy == Dummy::BlockAfterHit && reset == TrainingReset::Right, "all items");
        for (const char* bad : {"", "p2life", "p2life=", "p2life=keep,", "p3life=keep", "dummy=blok", "timer=99", "keep", ",timer=stop"}) {
            bool thrown = false;
            try { Training::parse(bad); }
            catch (const std::runtime_error&) { thrown = true; }
            check(thrown, std::string("rejects \"") + bad + '"');
        }
    });
}

void cases() {
    lifeCases();
    barCases();
    clockAndDizzyCases();
    poseCases();
    guardCases();
    resetCases();
    counterCases();
    historyCases();
    otherCases();
}

// Every character attacks a blocking dummy with random moves and motions. Only throws may land.
void fuzz(const std::string& rom) {
    for (int c = 0; c < 12; ++c) {
        Engine game(rom);
        engine = &game;
        enter(c, (c * 5 + 7) % 12);
        const int who = byte(0xff864f), other = byte(0xff894f);
        for (auto pose : {Dummy::Block, Dummy::Stand})
            test((std::string(pose == Dummy::Block ? "random attacks, block" : "  control, stand") + ": character " + std::to_string(who) + " against " + std::to_string(other)).c_str(), [=] {
                auto s = on();
                s.dummy = pose;
                s.life = {Life::Keep, Life::Keep};
                s.stopTimer = s.noDizzy = true;
                engine->training().setSettings(s);
                srand(unsigned(seed * 100 + c));
                std::vector<uint32_t> plan;
                int hits = 0, throws = 0, guards = 0, chips = 0, specials = 0, recovering = 0, before = 0, last = 0, was = 0;
                BarWatch watch;
                auto hold = [&](uint32_t keys, int n) { plan.insert(plan.begin(), n, keys); };
                for (int i = 0; i < 5000; ++i) {
                    while (plan.empty()) {
                        const uint32_t ahead = k(0, x(0) < x(1) ? Right : Left), back = k(0, x(0) < x(1) ? Left : Right);
                        const uint32_t press = k(0, LP + rand() % 6), down = k(0, Down), up = k(0, Up);
                        // Built backwards: the last call comes first.
                        if (std::abs(x(0) - x(1)) > 150) { hold(ahead, 25); continue; }
                        if (rand() & 1) hold(0, 10);
                        switch (rand() % 10) {
                        case 0: hold(ahead | press, 4); hold(ahead | down, 4); hold(down, 4); break;            // 236
                        case 1: hold(back | press, 4); hold(back | down, 4); hold(down, 4); break;              // 214
                        case 2: hold(ahead | down | press, 4); hold(down, 4); hold(ahead, 4); break;            // 623
                        case 3: hold(ahead | press, 4); hold(back | (rand() & 1 ? down : 0), 70); break;        // charge
                        case 4: hold(up | press, 4); hold(down | back, 70); break;
                        case 5: for (int n = 0; n < 8; ++n) { hold(0, 2); hold(press, 2); } break;              // mash
                        case 6: hold(0, 20); hold(press, 4); hold(0, 14 + rand() % 14); hold(up | (rand() % 3 ? ahead : 0), 5); break;
                        case 7: hold(0, 12); hold(down | press, 4); hold(down, 3); break;
                        case 8: hold(ahead, 10 + rand() % 25); break;
                        default: hold(0, 12); hold(press | (rand() & 1 ? ahead : 0), 4); hold(ahead, 12); break;
                        }
                    }
                    uint32_t keys = plan.front();
                    plan.erase(plan.begin());
                    engine->step(keys, nullptr);
                    watch.look();
                    const int damage = 144 - life(1), now = state(1), reaction = byte(0xff8709);
                    specials += state(0) == 12 && last != 12;
                    last = state(0);
                    // +0x63 is 255 while P2 is held or thrown.
                    const bool held = now == 20 || byte(0xff8721) == 255;
                    const bool blocked = reaction == 6 || reaction == 8, guarded = now == 8 || (now == 14 && blocked);
                    guards += guarded && !before;
                    before = guarded;
                    if (damage > 0) {
                        if (held) ++throws;
                        else if (blocked) ++chips;
                        else if (was == 12) ++recovering;       // Vega cannot guard while flipping out of a throw
                        else {
                            ++hits;
                            if (pose == Dummy::Block)
                                printf("    frame %d: P1 state %d y %d dx %d, damage %d, P2 state %d reaction %d\n", i, state(0), y(0), x(0) - x(1), damage, now, reaction);
                        }
                    }
                    was = now;
                }
                printf("    specials %d, guards %d, chip %d, throws %d, hits %d, hits while recovering %d\n", specials, guards, chips, throws, hits, recovering);
                check(!watch.stale[0] && !watch.stale[1], "life bars never red with full life: " + std::to_string(watch.stale[0]) + ' ' + std::to_string(watch.stale[1]));
                check(pose == Dummy::Block ? !hits && guards > 20 : hits >= 5, "hits " + std::to_string(hits));
            });
    }
}

// Every character jumps over a blocking dummy. An attack must be blocked on whichever side it lands.
void cross(const std::string& rom) {
    for (int c = 0; c < 12; ++c) {
        Engine game(rom);
        engine = &game;
        enter(c);
        test(("jump over a blocking dummy: character " + std::to_string(byte(0xff864f))).c_str(), [] {
            const bool slow = byte(0xff864f) == 7;      // Dhalsim falls late and hits from far away
            int contacts = 0, behind = 0;
            for (int button : {HP, MK, HK}) for (int step = 0; step < 12; ++step) for (int at : slow ? std::array<int, 3>{46, 54, 62} : std::array<int, 3>{28, 34, 40}) {
                const int gap = (slow ? 130 : 50) + step * 9;
                auto s = on();
                s.dummy = Dummy::Block;
                s.stopTimer = true;     // the sweep is longer than a round
                engine->training().setSettings(s);
                put2(0xff86e8, 144); put2(0xff86ea, 144);
                put2(0xff83c4, 640); put2(0xff86c4, 640 + gap);
                engine->training().clearCombos();
                bool contact = false, far = false;
                run(110, [=](int i) { return tap(i, 5, k(0, Up) | k(0, Right), 8) | tap(i, at, k(0, button)); }, [&](int) {
                    if (byte(0xff8405) < 8 || state(0) != 4) return;    // P1's hit stop, in the air
                    contact = true;
                    far |= x(0) > x(1);
                });
                contacts += contact;
                behind += far;
                check(!engine->training().view().combos[0].hits, "button " + std::to_string(button) + " gap " + std::to_string(gap) + " at " + std::to_string(at));
            }
            printf("    contacts %d, on the far side %d\n", contacts, behind);
            check(contacts > 0, "attacks reach the dummy");
        });
    }
}
}

int main(int argc, char** argv) {
    std::string rom = "roms/sf2ce.zip", mode;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--rom") && i + 1 < argc) rom = argv[++i];
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = atoi(argv[++i]);
        else mode = argv[i];
    }
    if (!mode.empty() && mode != "--self-test-fail" && mode != "--fuzz" && mode != "--cross") {
        fprintf(stderr, "Usage: training-test [--rom <zip>] [--seed N] [--fuzz|--cross|--self-test-fail]\n");
        return 2;
    }
    music::Config music;
    music.mode = music::Mode::Arcade;
    music.deterministic = true;
    music::configure(music);
    try {
        if (mode == "--fuzz") fuzz(rom);
        else if (mode == "--cross") cross(rom);
        else {
            Engine game(rom);
            engine = &game;
            if (mode.empty()) boots();
            enter();
            if (mode == "--self-test-fail") test("deliberate failure", [] { check(life(0) == 1, "expected failure: P1 life is 144"); });
            else cases();
        }
    } catch (const std::exception& error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    printf("%d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
