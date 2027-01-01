// Headless, device-free tests for SF2HD replacement music (TASK-02B / TASK-02B2).
// Covers:
//  1. Character select -> VS -> battle track switching, round continuity,
//     last-round critical switching (0.10 s) & round-restore switchback (0.65 s
//     with retained cursor continuity), and untouched sound effects / video.
//  2. Loop seam verification on real looping MP3 tracks (no injected silence or clicks,
//     exact seek(0) repeatability, non-zero loopStart seek accuracy).
//  3. Pause / resume: cursor does not advance while paused; resumed PCM matches
//     unpaused reference bit-for-bit; PcmBuffer fade-out/silence/resume check.
//  4. Missing / partial / tampered MP3 fallback to arcade music using a temp assets
//     directory under out/ (upstream/ is never touched).
//  5. Runtime new <-> arcade mode switching (New -> Arcade -> New with retained
//     cursor resume, plus Arcade -> New deferred worker startup).
//  6. Realtime mode (deterministic = false): simulation thread is never blocked
//     while MP3 files are opened or decoded on the background thread.
#include "engine.h"
#include "music.h"
#include "../src/app/audio_buffer.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

// Always-active check macro (never disabled by -DNDEBUG in Release builds).
#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            std::fflush(stderr);                                                              \
            std::exit(1);                                                                     \
        }                                                                                     \
    } while (0)

namespace {
using Digest = std::array<unsigned char, CC_SHA256_DIGEST_LENGTH>;
using Clock = std::chrono::steady_clock;

template <class T>
Digest sha256Of(const std::vector<T>& data) {
    Digest d{};
    CC_SHA256(data.data(), (CC_LONG)(data.size() * sizeof(T)), d.data());
    return d;
}

struct FrameDigest {
    Digest image;
    Digest audio;
    int peak = 0;
};

using InputMap = std::map<int, uint32_t>;

// Build a deterministic 2P input timeline matching fight.txt through character select / battle
// start, plus an optional extended fight that produces R1 KO -> R2 critical -> P2 comeback -> R3.
InputMap makeScript(bool fullCriticalMatch) {
    struct Ev {
        int frame;
        int player; // 0 = P1, 1 = P2
        game::Button btn;
        bool down;
    };
    std::vector<Ev> evs = {
        {240, 0, game::Coin, true},   {244, 0, game::Coin, false},
        {260, 1, game::Coin, true},   {264, 1, game::Coin, false},
        {1100, 0, game::Start, true}, {1104, 0, game::Start, false},
        {1210, 1, game::Start, true}, {1214, 1, game::Start, false},
        {1400, 0, game::LP, true},    {1404, 0, game::LP, false},
        {1420, 1, game::LP, true},    {1424, 1, game::LP, false},
    };
    if (!fullCriticalMatch) {
        evs.push_back({2100, 0, game::Right, true});
        evs.push_back({2100, 1, game::Left, true});
        evs.push_back({2128, 0, game::Right, false});
        evs.push_back({2128, 1, game::Left, false});
        evs.push_back({2130, 0, game::HP, true});
        evs.push_back({2135, 0, game::HP, false});
    } else {
        // R1: P2 walks into P1 while P1 spams HP -> KO around frame 3251.
        evs.push_back({2040, 1, game::Left, true});
        int f = 2070;
        for (int i = 0; i < 47; ++i) {
            evs.push_back({f, 0, game::HP, true});
            evs.push_back({f + 4, 0, game::HP, false});
            f += 26;
        }
        evs.push_back({f, 1, game::Left, false});
        // R2: P1 drops P2 to <= 0x30 (triggers last_round_critical around frame 4586).
        f = 3950;
        evs.push_back({f, 1, game::Left, true});
        f += 30;
        for (int i = 0; i < 32; ++i) {
            evs.push_back({f, 0, game::HP, true});
            evs.push_back({f + 4, 0, game::HP, false});
            f += 26;
        }
        evs.push_back({f, 1, game::Left, false});
        // Hold briefly in critical, then P2 comes back to win R2 -> R3 (round_restore around frame 6387).
        f += 100;
        evs.push_back({f, 0, game::Right, true});
        f += 20;
        for (int i = 0; i < 55; ++i) {
            evs.push_back({f, 1, game::HP, true});
            evs.push_back({f + 4, 1, game::HP, false});
            f += 26;
        }
        evs.push_back({f, 0, game::Right, false});
    }
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.frame < b.frame; });
    InputMap out;
    uint32_t mask = 0;
    for (const auto& e : evs) {
        uint32_t bit = 1u << (e.btn + (e.player ? game::buttons : 0));
        if (e.down) mask |= bit;
        else mask &= ~bit;
        out[e.frame] = mask;
    }
    return out;
}

struct TraceRow {
    std::string kind;
    std::vector<long long> nums;
};

std::vector<TraceRow> readTrace(const std::string& path) {
    std::vector<TraceRow> rows;
    std::ifstream in(path);
    bool opened = in.is_open();
    CHECK(opened);
    for (std::string line; std::getline(in, line);) {
        if (line.empty()) continue;
        std::istringstream ss(line);
        TraceRow r;
        if (!std::getline(ss, r.kind, ',')) continue;
        for (std::string tok; std::getline(ss, tok, ',');) {
            r.nums.push_back(std::stoll(tok));
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<FrameDigest> runFrames(const std::string& rom, const game::music::Config& cfg,
                                   const InputMap& inputs, int frames,
                                   const std::map<int, int>& pauseMs = {},
                                   const std::map<int, game::music::Mode>& switchAt = {}) {
    game::music::configure(cfg);
    game::Engine engine(rom);
    std::vector<FrameDigest> out;
    out.reserve(frames);
    uint32_t keys = 0;
    for (int f = 1; f <= frames; ++f) {
        if (auto it = inputs.find(f); it != inputs.end()) keys = it->second;
        if (auto sw = switchAt.find(f); sw != switchAt.end()) game::Engine::setMusic(sw->second);
        engine.step(keys, nullptr);
        int peak = 0;
        for (int16_t s : engine.sound()) peak = std::max(peak, std::abs((int)s));
        out.push_back({sha256Of(engine.image()), sha256Of(engine.sound()), peak});
        if (auto p = pauseMs.find(f); p != pauseMs.end()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(p->second));
        }
    }
    return out;
}

// -----------------------------------------------------------------------------
// Test 1: Selection -> VS -> Battle -> Round continuity -> Critical -> Restore
void testSelectionBattleAndCritical(const std::string& rom, const std::string& assets,
                                    const fs::path& tmpDir,
                                    std::vector<FrameDigest>& arcadeRef2500) {
    printf("[1/6] Selection -> Battle -> Critical -> Round-restore ...\n");
    fflush(stdout);
    setenv("SF2HD_MUSIC_CURSOR", "1", 1);

    const auto basicScript = makeScript(false);
    const auto critScript = makeScript(true);

    // Reference arcade run (2500 frames) for reuse across tests.
    {
        game::music::Config cfg;
        cfg.assets = assets;
        cfg.mode = game::music::Mode::Arcade;
        cfg.deterministic = true;
        arcadeRef2500 = runFrames(rom, cfg, basicScript, 2500);
        CHECK(arcadeRef2500.size() == 2500);
    }

    // Full 6600-frame critical & comeback match in Mode::New.
    const std::string tracePath = (tmpDir / "critical-trace.csv").string();
    std::vector<FrameDigest> newRun;
    {
        game::music::Config cfg;
        cfg.assets = assets;
        cfg.mode = game::music::Mode::New;
        cfg.deterministic = true;
        cfg.trace = tracePath;
        newRun = runFrames(rom, cfg, critScript, 6600);
        CHECK(newRun.size() == 6600);
    }

    // Compare frames 1..2039 (identical inputs before round 1 attacks diverge) against arcade ref.
    int sfxSame = 0, selDiff = 0, battleDiff = 0, imgDiff = 0;
    for (int f = 1; f <= 2039; ++f) {
        if (newRun[f - 1].image != arcadeRef2500[f - 1].image) ++imgDiff;
        bool audioSame = (newRun[f - 1].audio == arcadeRef2500[f - 1].audio);
        // Coin sound region (before character select music starts at frame 1173): SFX must match bit-for-bit.
        if (f >= 240 && f <= 350 && audioSame) ++sfxSame;
        if (f >= 1175 && f <= 1640 && !audioSame) ++selDiff;
        if (f >= 1880 && f <= 2039 && !audioSame) ++battleDiff;
    }
    CHECK(imgDiff == 0);
    CHECK(sfxSame == 111);
    CHECK(selDiff > 400);
    CHECK(battleDiff > 150);

    auto rows = readTrace(tracePath);
    bool sawSelectFile = false, sawVsFile = false, sawBattleFile = false, sawCritFile = false;
    bool sawMatchNew = false, sawCritEvent = false, sawCritTransition = false;
    bool sawRestoreAfterCrit = false, sawRestoreTransition = false;
    int sawGateSelect = 0, sawGateBattle = 0, sawGateCrit = 0, sawGateRestore = 0;
    long long critBlock = -1, restoreBlock = -1;
    long long underruns = -1;

    long long slot1BeforeCritEnd = -1;
    long long slot1DuringCritMoves = 0;
    long long slot1AfterRestoreBegin = -1;

    for (const auto& r : rows) {
        if (r.kind == "file_bytes" && r.nums.size() >= 2) {
            if (r.nums[0] == 14) sawSelectFile = true;
            if (r.nums[0] == 15) sawVsFile = true;
            if (r.nums[0] == 2) sawBattleFile = true;
            if (r.nums[0] == 122) sawCritFile = true;
        } else if (r.kind == "match_new") {
            sawMatchNew = true;
        } else if (r.kind == "last_round_critical" && r.nums.size() >= 3 && r.nums[0] == 122) {
            sawCritEvent = true;
            critBlock = r.nums[2];
        } else if (r.kind == "round_restore" && r.nums.size() >= 3 && r.nums[0] == 2) {
            if (sawCritEvent && !sawRestoreAfterCrit) {
                sawRestoreAfterCrit = true;
                restoreBlock = r.nums[2];
            }
        } else if (r.kind == "transition" && r.nums.size() >= 3) {
            if (sawCritEvent && !sawRestoreAfterCrit && r.nums[0] == 2 && r.nums[1] == 4800)
                sawCritTransition = true;
            if (sawRestoreAfterCrit && r.nums[0] == 1 && r.nums[1] == 31200)
                sawRestoreTransition = true;
        } else if (r.kind == "gate" && r.nums.size() >= 5) {
            int id = (int)r.nums[0];
            if (id == 14 && !sawGateSelect) sawGateSelect = (int)r.nums[4];
            if (id == 2 && sawMatchNew && !sawGateBattle) sawGateBattle = (int)r.nums[4];
            if (id == 122 && sawCritEvent && !sawGateCrit) sawGateCrit = (int)r.nums[4];
            if (id == 2 && sawRestoreAfterCrit && !sawGateRestore) sawGateRestore = (int)r.nums[4];
        } else if (r.kind == "flow" && r.nums.size() >= 7 && r.nums[0] == 1 && r.nums[1] == 2) {
            long long begin = r.nums[2], end = r.nums[3], blk = r.nums[6];
            if (critBlock > 0 && blk > critBlock + 300 && (restoreBlock < 0 || blk < restoreBlock)) {
                ++slot1DuringCritMoves;
            }
            if (restoreBlock < 0) {
                slot1BeforeCritEnd = end;
            } else if (blk >= restoreBlock && slot1AfterRestoreBegin < 0) {
                slot1AfterRestoreBegin = begin;
            }
        } else if (r.kind == "exit_underruns" && !r.nums.empty()) {
            underruns = r.nums[0];
        }
    }

    CHECK(sawSelectFile && sawVsFile && sawBattleFile && sawCritFile);
    CHECK(sawMatchNew && sawCritEvent && sawCritTransition);
    CHECK(sawRestoreAfterCrit && sawRestoreTransition);
    CHECK(sawGateSelect > 0 && sawGateBattle > sawGateSelect &&
          sawGateCrit > sawGateBattle && sawGateRestore > sawGateCrit);
    CHECK(slot1DuringCritMoves == 0);
    CHECK(slot1BeforeCritEnd > 0 && slot1AfterRestoreBegin == slot1BeforeCritEnd);
    CHECK(underruns == 0);

    printf("  PASS: select(frame %d, id 14) -> battle(frame %d, id 2) -> critical(frame %d, id 122, 0.10s) -> restore(frame %d, id 2, 0.65s)\n",
           sawGateSelect, sawGateBattle, sawGateCrit, sawGateRestore);
    printf("  PASS: retained normal cursor frozen during critical and resumed at exact sample %lld; video diff=0, coin SFX diff=0, underruns=0\n",
           slot1AfterRestoreBegin);
    fflush(stdout);
}

// -----------------------------------------------------------------------------
// Test 2: Loop seam verification on real looping MP3 tracks
void testLoopSeam(const std::string& assets) {
    printf("[2/6] Loop seam verification ...\n");
    fflush(stdout);
    struct Case {
        const char* file;
        bool checkZeroGapAtStart;
        double midSeekSec;
    };
    const Case cases[] = {
        {"01-seleccion-personaje.mp3", true, 10.0},
        {"02-ryu-japon.mp3", true, 12.5},
        {"23-ryu-japon-critico.mp3", true, 8.0},
        {"15-continue.mp3", false, 5.0}, // 15-continue.mp3 naturally begins/ends with silence in the MP3 itself
    };

    for (const auto& c : cases) {
        std::string path = assets + "/sf2hd/musica/" + c.file;
        std::vector<uint8_t> bytes;
        bool readOk = game::music::readWhole(path, bytes);
        CHECK(readOk);
        CHECK(!bytes.empty());

        game::music::Decoder dec;
        bool openOk = dec.open(path, bytes, 48000);
        CHECK(openOk);
        CHECK(dec.isOpen());

        std::vector<int16_t> buf(4096 * 2);
        std::vector<int16_t> firstHead, lastTail;
        long total = 0;
        int maxTrackStep = 0;
        int16_t prevL = 0, prevR = 0;
        bool hasPrev = false;

        while (true) {
            long got = dec.read(buf.data(), 4096);
            CHECK(got >= 0);
            if (got <= 0) break;
            for (long i = 0; i < got; ++i) {
                int16_t l = buf[2 * i], r = buf[2 * i + 1];
                if (hasPrev) {
                    maxTrackStep = std::max(maxTrackStep, std::abs((int)l - (int)prevL));
                    maxTrackStep = std::max(maxTrackStep, std::abs((int)r - (int)prevR));
                }
                prevL = l;
                prevR = r;
                hasPrev = true;
            }
            if (firstHead.size() < 4096 * 2) {
                size_t need = std::min<size_t>((size_t)got * 2, 4096 * 2 - firstHead.size());
                firstHead.insert(firstHead.end(), buf.begin(), buf.begin() + need);
            }
            lastTail.insert(lastTail.end(), buf.begin(), buf.begin() + got * 2);
            if (lastTail.size() > 4096 * 2) {
                lastTail.erase(lastTail.begin(), lastTail.end() - 4096 * 2);
            }
            total += got;
        }
        CHECK(total > 48000 * 30);
        CHECK(firstHead.size() == 4096 * 2 && lastTail.size() == 4096 * 2);

        // Seek back to 0.0 (same call as decodeWorker when .loop.txt is absent).
        bool seek0Ok = dec.seek(0.0);
        CHECK(seek0Ok);
        std::vector<int16_t> afterSeek;
        while (afterSeek.size() < 4096 * 2) {
            long got = dec.read(buf.data(), 4096);
            CHECK(got > 0);
            if (got <= 0) break;
            size_t need = std::min<size_t>((size_t)got * 2, 4096 * 2 - afterSeek.size());
            afterSeek.insert(afterSeek.end(), buf.begin(), buf.begin() + need);
        }
        CHECK(afterSeek.size() == 4096 * 2);
        // Seek(0) output must be bit-identical to initial decode (no extra priming silence or transient).
        CHECK(afterSeek == firstHead);

        int trailZeros = 0;
        for (int i = (int)lastTail.size() / 2 - 1; i >= 0; --i) {
            if (lastTail[2 * i] == 0 && lastTail[2 * i + 1] == 0) ++trailZeros;
            else break;
        }
        int seekLeadZeros = 0;
        for (int i = 0; i < (int)afterSeek.size() / 2; ++i) {
            if (afterSeek[2 * i] == 0 && afterSeek[2 * i + 1] == 0) ++seekLeadZeros;
            else break;
        }
        int seamL = std::abs((int)afterSeek[0] - (int)lastTail[lastTail.size() - 2]);
        int seamR = std::abs((int)afterSeek[1] - (int)lastTail[lastTail.size() - 1]);
        int seamStep = std::max(seamL, seamR);

        if (c.checkZeroGapAtStart) {
            CHECK(trailZeros <= 4);
            CHECK(seekLeadZeros == 0);
        }
        CHECK(seamStep <= maxTrackStep);

        // Also test non-zero seek (loopStart from .loop.txt).
        bool seekMidOk = dec.seek(c.midSeekSec);
        CHECK(seekMidOk);
        std::vector<int16_t> seekMid;
        while (seekMid.size() < 1024 * 2) {
            long got = dec.read(buf.data(), 4096);
            CHECK(got > 0);
            if (got <= 0) break;
            size_t need = std::min<size_t>((size_t)got * 2, 1024 * 2 - seekMid.size());
            seekMid.insert(seekMid.end(), buf.begin(), buf.begin() + need);
        }
        CHECK(seekMid.size() == 1024 * 2);
        int midLeadZeros = 0;
        for (int i = 0; i < (int)seekMid.size() / 2; ++i) {
            if (seekMid[2 * i] == 0 && seekMid[2 * i + 1] == 0) ++midLeadZeros;
            else break;
        }
        long long energy = 0;
        for (int16_t s : seekMid) energy += std::abs((int)s);
        CHECK(midLeadZeros < 8 && energy > 100000);

        printf("  PASS: %-28s total=%8ld seek0_exact=yes trailZ=%4d leadZ=%4d seamStep=%4d(max=%5d) seek(%.1fs)LeadZ=%d\n",
               c.file, total, trailZeros, seekLeadZeros, seamStep, maxTrackStep, c.midSeekSec, midLeadZeros);
        fflush(stdout);
    }
}

// -----------------------------------------------------------------------------
// Test 3: Pause / resume (position does not advance while paused)
void testPauseResume(const std::string& rom, const std::string& assets, const fs::path& tmpDir) {
    printf("[3/6] Pause / resume cursor hold ...\n");
    fflush(stdout);
    setenv("SF2HD_MUSIC_CURSOR", "1", 1);
    const auto script = makeScript(false);
    const std::string traceA = (tmpDir / "pause-ref.csv").string();
    const std::string traceB = (tmpDir / "pause-held.csv").string();

    game::music::Config cfgA;
    cfgA.assets = assets;
    cfgA.mode = game::music::Mode::New;
    cfgA.deterministic = true;
    cfgA.trace = traceA;
    auto runA = runFrames(rom, cfgA, script, 2200);

    game::music::Config cfgB = cfgA;
    cfgB.trace = traceB;
    std::map<int, int> pauses = {{1300, 300}, {2000, 300}};
    auto runB = runFrames(rom, cfgB, script, 2200, pauses);

    CHECK(runA.size() == 2200 && runB.size() == 2200);
    for (size_t i = 0; i < runA.size(); ++i) {
        CHECK(runA[i].image == runB[i].image);
        CHECK(runA[i].audio == runB[i].audio);
    }

    auto rowsA = readTrace(traceA);
    auto rowsB = readTrace(traceB);
    std::vector<std::vector<long long>> flowA, flowB;
    for (const auto& r : rowsA) if (r.kind == "flow") flowA.push_back(r.nums);
    for (const auto& r : rowsB) if (r.kind == "flow") flowB.push_back(r.nums);
    CHECK(!flowA.empty() && flowA == flowB);

    // Also verify PcmBuffer pause/resume with live replacement-music PCM from Engine.
    game::music::Config cfgC;
    cfgC.assets = assets;
    cfgC.mode = game::music::Mode::New;
    cfgC.deterministic = true;
    game::music::configure(cfgC);
    game::Engine engine(rom);
    PcmBuffer pcm(engine.fps() * (engine.sound().size() / 2));
    uint32_t keys = 0;
    for (int f = 1; f <= 1920; ++f) {
        if (auto it = script.find(f); it != script.end()) keys = it->second;
        engine.step(keys, nullptr);
        if (f >= 1910) pcm.push(engine.sound().data(), engine.sound().size() / 2);
    }
    std::array<int16_t, 512 * 2> out{};
    pcm.read(out.data(), 512);
    int peakBefore = 0;
    for (int16_t s : out) peakBefore = std::max(peakBefore, std::abs((int)s));
    CHECK(peakBefore > 500);

    pcm.setPaused(true);
    pcm.read(out.data(), 512);
    for (int i = 128; i < 512; ++i) CHECK(out[2 * i] == 0 && out[2 * i + 1] == 0);
    for (int b = 0; b < 10; ++b) {
        pcm.read(out.data(), 512);
        for (int16_t s : out) CHECK(s == 0);
    }
    CHECK(pcm.underflows(false) == 0);

    pcm.setPaused(false);
    for (int f = 1921; f <= 1930; ++f) {
        if (auto it = script.find(f); it != script.end()) keys = it->second;
        engine.step(keys, nullptr);
        pcm.push(engine.sound().data(), engine.sound().size() / 2);
    }
    pcm.read(out.data(), 512);
    int peakAfter = 0;
    for (int16_t s : out) peakAfter = std::max(peakAfter, std::abs((int)s));
    CHECK(peakAfter > 500);

    printf("  PASS: 2200 frames with 2 x 300 ms pauses -> image diff=0, PCM diff=0, flow rows identical (%zu entries)\n",
           flowA.size());
    printf("  PASS: PcmBuffer fade-out/silence/resume with live new-music PCM OK (peak before=%d after=%d)\n",
           peakBefore, peakAfter);
    fflush(stdout);
}

// -----------------------------------------------------------------------------
// Test 4: Missing / partial / tampered MP3 fallback (temp assets folder only)
void testFallback(const std::string& rom, const std::string& assets, const fs::path& tmpDir,
                  const std::vector<FrameDigest>& arcadeRef2500) {
    printf("[4/6] Missing / partial / tampered MP3 fallback ...\n");
    fflush(stdout);
    const auto script = makeScript(false);

    auto makeTempAssets = [&](const std::string& name) {
        fs::path root = tmpDir / name;
        fs::remove_all(root);
        fs::create_directories(root / "sf2hd" / "musica");
        fs::copy_file(fs::path(assets) / "sf2hd" / "sf2hd.ini", root / "sf2hd" / "sf2hd.ini",
                      fs::copy_options::overwrite_existing);
        return root;
    };

    // 4a. Empty musica/ folder -> every frame must match arcade bit-for-bit.
    {
        fs::path root = makeTempAssets("fallback-empty");
        game::music::Config cfg;
        cfg.assets = root.string();
        cfg.mode = game::music::Mode::New;
        cfg.deterministic = true;
        auto run = runFrames(rom, cfg, script, 2200);
        CHECK(run.size() == 2200);
        for (int f = 1; f <= 2200; ++f) {
            CHECK(run[f - 1].image == arcadeRef2500[f - 1].image);
            CHECK(run[f - 1].audio == arcadeRef2500[f - 1].audio);
        }
        printf("  PASS: empty musica/ -> 2200/2200 frames match arcade audio (0 diff)\n");
    }

    // 4b. Only character-select MP3 present, battle MP3 missing -> select uses new, battle falls back to arcade.
    {
        fs::path root = makeTempAssets("fallback-partial");
        fs::create_symlink(fs::absolute(fs::path(assets) / "sf2hd" / "musica" / "01-seleccion-personaje.mp3"),
                           root / "sf2hd" / "musica" / "01-seleccion-personaje.mp3");
        game::music::Config cfg;
        cfg.assets = root.string();
        cfg.mode = game::music::Mode::New;
        cfg.deterministic = true;
        auto run = runFrames(rom, cfg, script, 2200);
        CHECK(run.size() == 2200);
        int selDiff = 0, battleDiff = 0;
        for (int f = 1; f <= 2200; ++f) {
            CHECK(run[f - 1].image == arcadeRef2500[f - 1].image);
            bool same = (run[f - 1].audio == arcadeRef2500[f - 1].audio);
            if (f >= 1175 && f <= 1640 && !same) ++selDiff;
            if (f >= 1880 && f <= 2200 && !same) ++battleDiff;
        }
        CHECK(selDiff > 400);
        CHECK(battleDiff == 0);
        printf("  PASS: partial musica/ -> select uses MP3 (%d diff frames), missing battle MP3 falls back to arcade (0 diff)\n",
               selDiff);
    }

    // 4c. Tampered MP3 (1 byte flipped) -> rejected by SHA-256 check, falls back to arcade.
    {
        fs::path root = makeTempAssets("fallback-tampered");
        fs::path dst = root / "sf2hd" / "musica" / "01-seleccion-personaje.mp3";
        std::vector<uint8_t> bytes;
        bool readOk = game::music::readWhole(
            (fs::path(assets) / "sf2hd" / "musica" / "01-seleccion-personaje.mp3").string(), bytes);
        CHECK(readOk);
        CHECK(!bytes.empty());
        bytes.back() ^= 0x01;
        {
            std::ofstream out(dst, std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()), (std::streamsize)bytes.size());
            bool writeOk = (bool)out;
            CHECK(writeOk);
        }
        std::string tracePath = (tmpDir / "tampered-trace.csv").string();
        game::music::Config cfg;
        cfg.assets = root.string();
        cfg.mode = game::music::Mode::New;
        cfg.deterministic = true;
        cfg.trace = tracePath;
        auto run = runFrames(rom, cfg, script, 1600);
        CHECK(run.size() == 1600);
        for (int f = 1; f <= 1600; ++f) {
            CHECK(run[f - 1].image == arcadeRef2500[f - 1].image);
            CHECK(run[f - 1].audio == arcadeRef2500[f - 1].audio);
        }
        auto rows = readTrace(tracePath);
        bool sawChanged = false;
        for (const auto& r : rows) {
            if (r.kind == "file_changed" && !r.nums.empty() && r.nums[0] == 14) sawChanged = true;
        }
        CHECK(sawChanged);
        printf("  PASS: tampered MP3 -> rejected (file_changed,14), 1600/1600 frames fall back to arcade (0 diff)\n");
    }
    fflush(stdout);
}

// -----------------------------------------------------------------------------
// Test 5: Runtime new <-> arcade switching
void testRuntimeModeSwitch(const std::string& rom, const std::string& assets, const fs::path& tmpDir,
                           const std::vector<FrameDigest>& arcadeRef2500) {
    printf("[5/6] Runtime new <-> arcade switching ...\n");
    fflush(stdout);
    setenv("SF2HD_MUSIC_CURSOR", "1", 1);
    const auto script = makeScript(false);

    // 5a: New (1..1950) -> Arcade (1951..2150) -> New (2151..2500)
    {
        const std::string tracePath = (tmpDir / "switch-nan.csv").string();
        game::music::Config cfg;
        cfg.assets = assets;
        cfg.mode = game::music::Mode::New;
        cfg.deterministic = true;
        cfg.trace = tracePath;
        std::map<int, game::music::Mode> sw = {
            {1951, game::music::Mode::Arcade},
            {2151, game::music::Mode::New},
        };
        auto run = runFrames(rom, cfg, script, 2500, {}, sw);
        CHECK(run.size() == 2500);
        int seg1Diff = 0, seg2Diff = 0, seg3Diff = 0;
        for (int f = 1; f <= 2500; ++f) {
            CHECK(run[f - 1].image == arcadeRef2500[f - 1].image);
            bool same = (run[f - 1].audio == arcadeRef2500[f - 1].audio);
            if (f >= 1880 && f <= 1950 && !same) ++seg1Diff;
            if (f >= 1951 && f <= 2150 && !same) ++seg2Diff;
            if (f >= 2160 && f <= 2500 && !same) ++seg3Diff;
        }
        CHECK(seg1Diff > 60);
        CHECK(seg2Diff == 0);
        CHECK(seg3Diff > 300);

        auto rows = readTrace(tracePath);
        long long modeOffBlock = -1, modeOnBlock = -1;
        long long cursorBeforeOff = -1, cursorAfterOn = -1;
        int flowDuringOff = 0;
        for (const auto& r : rows) {
            if (r.kind == "mode" && r.nums.size() >= 3) {
                if (r.nums[0] == 0 && modeOffBlock < 0) modeOffBlock = r.nums[2];
                else if (r.nums[0] == 1 && modeOffBlock > 0 && modeOnBlock < 0) modeOnBlock = r.nums[2];
            } else if (r.kind == "flow" && r.nums.size() >= 7 && r.nums[0] == 1 && r.nums[1] == 2) {
                long long begin = r.nums[2], end = r.nums[3];
                if (modeOffBlock < 0) cursorBeforeOff = end;
                else if (modeOnBlock < 0) ++flowDuringOff;
                else if (cursorAfterOn < 0) cursorAfterOn = begin;
            }
        }
        CHECK(modeOffBlock > 0 && modeOnBlock > modeOffBlock);
        CHECK(flowDuringOff == 0);
        CHECK(cursorBeforeOff > 0 && cursorAfterOn == cursorBeforeOff);
        printf("  PASS: New -> Arcade -> New: Arcade window (1951..2150) diff=0 vs arcade; slot 1 resumed at exact sample %lld\n",
               cursorAfterOn);
    }

    // 5b: Start in Arcade (worker not started), switch to New mid-battle (frame 1951) -> worker starts & plays.
    {
        game::music::Config cfg;
        cfg.assets = assets;
        cfg.mode = game::music::Mode::Arcade;
        cfg.deterministic = true;
        std::map<int, game::music::Mode> sw = {{1951, game::music::Mode::New}};
        auto run = runFrames(rom, cfg, script, 2200, {}, sw);
        CHECK(run.size() == 2200);
        int beforeDiff = 0, afterDiff = 0;
        for (int f = 1; f <= 2200; ++f) {
            CHECK(run[f - 1].image == arcadeRef2500[f - 1].image);
            bool same = (run[f - 1].audio == arcadeRef2500[f - 1].audio);
            if (f <= 1950 && !same) ++beforeDiff;
            if (f >= 1960 && f <= 2200 && !same) ++afterDiff;
        }
        CHECK(beforeDiff == 0);
        CHECK(afterDiff > 200);
        printf("  PASS: Arcade -> New at frame 1951: 1..1950 diff=0 vs arcade, 1960..2200 switched to MP3 (%d diff frames)\n",
               afterDiff);
    }
    fflush(stdout);
}

// -----------------------------------------------------------------------------
// Test 6: Realtime mode (deterministic = false) never blocks simulation thread
void testRealtimeNonBlocking(const std::string& rom, const std::string& assets, const fs::path& tmpDir) {
    printf("[6/6] Realtime mode (deterministic = false) non-blocking check ...\n");
    fflush(stdout);
    const auto script = makeScript(false);
    const std::string tracePath = (tmpDir / "realtime-trace.csv").string();

    game::music::Config cfg;
    cfg.assets = assets;
    cfg.mode = game::music::Mode::New;
    cfg.deterministic = false; // realtime: Sf2MusicPrepare must NEVER wait on decoder
    cfg.trace = tracePath;
    game::music::configure(cfg);
    game::Engine engine(rom);

    std::vector<double> stepMs;
    stepMs.reserve(2100);
    double maxAll = 0, maxAtSwitch = 0;
    int maxFrame = 0;
    uint32_t keys = 0;

    // Run as fast as possible with zero sleeps so track switches at frames 1173, 1648, 1878
    // intentionally outpace the background MP3 loader/decoder.
    for (int f = 1; f <= 2100; ++f) {
        if (auto it = script.find(f); it != script.end()) keys = it->second;
        auto t0 = Clock::now();
        engine.step(keys, nullptr);
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        stepMs.push_back(ms);
        if (ms > maxAll) {
            maxAll = ms;
            maxFrame = f;
        }
        if ((f >= 1170 && f <= 1185) || (f >= 1645 && f <= 1660) || (f >= 1875 && f <= 1890)) {
            maxAtSwitch = std::max(maxAtSwitch, ms);
        }
    }

    // Give the background decoder time to finish opening track 2, then verify it engages cleanly.
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    int audibleAfterReady = 0;
    for (int f = 2101; f <= 2130; ++f) {
        engine.step(keys, nullptr);
        int peak = 0;
        for (int16_t s : engine.sound()) peak = std::max(peak, std::abs((int)s));
        if (peak > 500) ++audibleAfterReady;
    }

    auto sorted = stepMs;
    std::sort(sorted.begin(), sorted.end());
    double p50 = sorted[sorted.size() / 2];
    double p99 = sorted[(sorted.size() * 99) / 100];

    auto rows = readTrace(tracePath);
    bool sawGate2 = false;
    for (const auto& r : rows) {
        if (r.kind == "gate" && !r.nums.empty() && r.nums[0] == 2) sawGate2 = true;
    }

    // Frame budget is 16.77 ms (59.63 Hz). Simulation must stay below that even at track-switch frames.
    CHECK(p99 < 10.0);
    CHECK(maxAtSwitch < 16.77);
    CHECK(maxAll < 16.77);
    CHECK(sawGate2 && audibleAfterReady > 20);

    printf("  PASS: 2100 unthrottled frames: step p50=%.3f ms, p99=%.3f ms, max=%.3f ms (frame %d), maxAtTrackSwitch=%.3f ms\n",
           p50, p99, maxAll, maxFrame, maxAtSwitch);
    printf("  PASS: decoder caught up asynchronously and engaged battle track 2 (%d/30 audible frames)\n",
           audibleAfterReady);
    fflush(stdout);
}
} // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--self-test-fail") == 0) {
            printf("Running intentional CHECK failure self-test...\n");
            fflush(stdout);
            int expectedZero = 1;
            CHECK(expectedZero == 0);
            return 0; // unreachable
        }
    }

    std::string rom = argc > 1 ? argv[1] : "roms/sf2ce.zip";
    std::string assets = argc > 2 ? argv[2] : "upstream/sf2hd-1.0.6/SF2HD";
    fs::path tmpDir = argc > 3 ? fs::path(argv[3]) : fs::path("out/music-test");
    fs::create_directories(tmpDir);

    auto t0 = Clock::now();
    std::vector<FrameDigest> arcadeRef2500;
    testSelectionBattleAndCritical(rom, assets, tmpDir, arcadeRef2500);
    testLoopSeam(assets);
    testPauseResume(rom, assets, tmpDir);
    testFallback(rom, assets, tmpDir, arcadeRef2500);
    testRuntimeModeSwitch(rom, assets, tmpDir, arcadeRef2500);
    testRealtimeNonBlocking(rom, assets, tmpDir);

    double elapsedSec = std::chrono::duration<double>(Clock::now() - t0).count();
    printf("ALL 6 MUSIC TESTS PASSED (%.2f s).\n", elapsedSec);
    return 0;
}
