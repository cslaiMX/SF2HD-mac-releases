#include "presentation.h"
#include "input.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>

extern unsigned char* CpsRamFF;
namespace sf2hd { extern double sf2hd_core_prof[8]; }

namespace {
bool checkSeaPng(const std::string& root) {
    std::string path = root + "/sf2hd/h170-ken-mar-luz-v2-filo/mapas/mar.png";
    game::Pixels raw, premul;
    int w = 0, h = 0, pw = 0, ph = 0;
    if (!game::decodePNGData(path, &raw, w, h) || w != 1024 || h != 768) {
        fprintf(stderr, "decodePNGData failed for %s (%dx%d)\n", path.c_str(), w, h);
        return false;
    }
    if (!game::decodePNG(path, &premul, pw, ph) || pw != w || ph != h) {
        fprintf(stderr, "decodePNG failed for %s\n", path.c_str());
        return false;
    }
    int rawA0Rgb = 0, premulA0Rgb = 0;
    for (size_t i = 0; i < raw.size(); ++i) {
        if ((raw[i] >> 24) == 0 && (raw[i] & 0xffffffu) != 0) ++rawA0Rgb;
        if ((premul[i] >> 24) == 0 && (premul[i] & 0xffffffu) != 0) ++premulA0Rgb;
    }
    printf("mar.png %dx%d: decodePNGData a=0&rgb!=0 pixels=%d (decodePNG negative control=%d)\n",
           w, h, rawA0Rgb, premulA0Rgb);
    if (rawA0Rgb != 127534 || premulA0Rgb != 0) {
        fprintf(stderr, "Unexpected straight-alpha pixel counts: raw=%d premul=%d\n", rawA0Rgb, premulA0Rgb);
        return false;
    }
    std::string hondaPath = root + "/sf2hd/h129-honda-cubeta-v1/mapas/agua-rayos.png";
    game::Pixels hRaw, hPremul;
    int hw = 0, hh = 0, hpw = 0, hph = 0;
    if (!game::decodePNGData(hondaPath, &hRaw, hw, hh) || hw != 1024 || hh != 1024 ||
        !game::decodePNG(hondaPath, &hPremul, hpw, hph) || hpw != hw || hph != hh) {
        fprintf(stderr, "decodePNGData/decodePNG failed for %s (%dx%d)\n", hondaPath.c_str(), hw, hh);
        return false;
    }
    int hRawA0Rgb = 0, hPremulA0Rgb = 0;
    for (size_t i = 0; i < hRaw.size(); ++i) {
        if ((hRaw[i] >> 24) == 0 && (hRaw[i] & 0xffffffu) != 0) ++hRawA0Rgb;
        if ((hPremul[i] >> 24) == 0 && (hPremul[i] & 0xffffffu) != 0) ++hPremulA0Rgb;
    }
    printf("agua-rayos.png %dx%d: decodePNGData a=0&rgb!=0 pixels=%d (decodePNG negative control=%d)\n",
           hw, hh, hRawA0Rgb, hPremulA0Rgb);
    if (hRawA0Rgb <= 0 || hPremulA0Rgb != 0) {
        fprintf(stderr, "Unexpected agua-rayos straight-alpha counts: raw=%d premul=%d\n", hRawA0Rgb, hPremulA0Rgb);
        return false;
    }
    return true;
}

bool verifyHudDirtyRows(const game::Pixels& hud, const std::array<unsigned char, sf2hd::HD_H>& rows, int& dirtyOut) {
    int dirty = 0;
    for (int y = 0; y < sf2hd::HD_H; ++y) {
        if (rows[y]) { ++dirty; continue; }
        const uint32_t* row = hud.data() + size_t(y) * sf2hd::HD_W;
        for (int x = 0; x < sf2hd::HD_W; ++x)
            if (row[x] != 0) return false;
    }
    dirtyOut = dirty;
    return dirty > 0 && dirty < sf2hd::HD_H / 2;
}

bool checkSeaScale(const Sf2hdGpuLight& g, float scale, float highlights, float brightness) {
    return g.rays[2][0] == 0.21f * scale && g.rays[2][1] == highlights * scale &&
           std::fabs(g.rays[4][1] - brightness * scale) < 1e-6f;
}

struct FailingDevice : render::Device {
    int attempts = 0;
    std::shared_ptr<render::Surface> prepare(const render::StageMaps&, render::Level) override {
        ++attempts;
        throw std::runtime_error("injected load failure");
    }
};

bool checkBonus(const char* rom, const char* assets) {
    game::Engine engine(rom);
    game::Presenter presenter(assets, true, true, render::Level::High);
    auto device = std::make_shared<FailingDevice>();
    game::Presenter failing(assets, true, true, render::Level::High, device);
    game::Presenter plain(assets, true, true);
    game::Snapshot capture;
    game::Picture picture, fallback, reference;
    const auto input = inputScript("tests/stages/stage-00.txt");
    auto ram = [](int addr) -> unsigned char& { return CpsRamFF[(addr & 0xffff) ^ 1]; };
    int keys = 0;
    // Play the single-player route. Shorten rounds without changing the stage or sprites.
    const std::map<int, int> samples = {{10320, 12}, {10350, 12}, {20120, 13}, {31550, 14}};
    for (int i = 1; i <= samples.rbegin()->first; ++i) {
        if (input.count(i)) keys = input.at(i) & ((1 << game::buttons) - 1);
        int stage = ram(0xff89bf);
        if (ram(0xff8005) == 4 && ram(0xff8009) == 10) {
            if (stage < 12 && i % 100 == 0) {
                ram(0xff86e9) = 1;
                ram(0xff8abe) = ram(0xff8abf) = 1;
            } else if (stage >= 12 && ram(0xff8abe) > 1) {
                ram(0xff8abe) = ram(0xff8abf) = 1;
            }
        }
        const auto sample = samples.find(i);
        engine.step(keys, sample != samples.end() ? &capture : nullptr);
        if (sample == samples.end()) continue;
        const int expected = sample->second;
        const bool fade = i == 10320;
        auto result = presenter.render(capture, picture);
        const auto& frame = presenter.light()->data();
        const auto& g = frame.gpu;
        const auto path = presenter.light()->packPath();
        const bool car = expected == 12;
        const float scale = float(15 + 2 * frame.packet.level) / 45.f;
        const auto sea = std::count_if(frame.aux.begin(), frame.aux.end(), [](auto pixel) { return pixel >> 24 == 6; });
        printf("Bonus %d frame=%d pack=%s lit=%d maps=%d actors=%d,%d level=%d scale=%.9g "
               "dir=(%.6f,%.6f,%.6f) intensity=%.2f sea=%td rays=%.1f values=(%.6f,%.6f,%.6f)\n",
               stage, i, path.c_str(), frame.valid, frame.packet.fighters_with_maps,
               frame.packet.actor_on[0], frame.packet.actor_on[1], frame.packet.level, scale,
               g.c[2][0], g.c[2][1], g.c[2][2], g.c[2][3], sea, g.rays[4][3],
               g.rays[2][0], g.rays[2][1], g.rays[4][1]);
        if (stage != expected || !result.presented || !frame.valid ||
            path != (car ? "sf2hd/h162-bonus-coche-mar-luz-v1/luz.json" : "sf2hd/h45-luz-luchadores-v3/luz.json") ||
            frame.packet.fighters_with_maps != 1 || !frame.packet.actor_on[0] || frame.packet.actor_on[1] ||
            frame.packet.level != (fade ? 4 : 15) || (!fade && scale != 1.f) ||
            g.c[2][0] != 0 || std::fabs(g.c[2][1] - std::sqrt(0.5f)) > 1e-6f ||
            g.c[2][1] != g.c[2][2] || g.c[2][3] != 0.25f || g.c[1][0] != 0.6f ||
            g.c[1][1] != 0.6f || g.c[1][2] != 0.6f || g.c[3][3] != 0.f) return false;
        if (car) {
            if (!sea || !g.rays_on || g.rays[4][3] != 3.5f || g.rays[2][2] != 1640 || g.rays[2][3] != 448 ||
                !g.refl_on || g.refl[4][0] != 1536 || g.refl[4][1] != 224 || frame.packet.refl_ys != sf2hd::HD_H ||
                g.refl[0][3] != 0 || g.refl[2][2] != 0 || g.c[8][1] != 5 || g.c[5][0] != -2 || g.c[5][1] != -3 ||
                g.lights[0][2] != 0 || g.extra[1][3] != -0.16f || !checkSeaScale(g, scale, 0.4f, 0.95f)) return false;
            if (fade) {
                auto altered = g;
                altered.rays[4][1] = 0.95f;
                if (checkSeaScale(altered, scale, 0.4f, 0.95f)) return false;
                printf("Negative control: rejected unscaled sea brightness at level 4\n");
            }
        } else if (g.rays_on || g.refl_on || g.c[8][1] != 0 || sea) return false;

        if (!failing.render(capture, fallback).presented || failing.light()->data().valid ||
            !plain.render(capture, reference).presented || fallback.pixels != reference.pixels ||
            device->attempts != stage - 11) return false;
        printf("Bonus %d fallback pixels identical, attempts=%d\n", stage, device->attempts);
    }
    return true;
}

bool checkStage(const char* rom, const char* assets, const char* scriptPath,
                int expectedStage, int expectedLamps, bool expectRays) {
    game::Engine engine(rom);
    game::Presenter presenter(assets, true, true, render::Level::High);
    game::Snapshot capture;
    game::Picture picture;
    const auto input = inputScript(scriptPath);
    int keys = 0;
    float rayTick2100 = -1, rayTick2125 = -1;
    int hp2134 = 999;
    // Ken's palette is still fading in at frame 1910.
    for (int i = 1; i <= 2230; ++i) {
        if (input.count(i)) keys = input.at(i);
        bool fadeProbe = expectRays && i == 1910;
        bool inspect = fadeProbe || i == 2100 || i == 2118 || i == 2125 || i == 2134 || i == 2230;
        engine.step(keys, inspect ? &capture : nullptr);
        if (!inspect) continue;
        auto result = presenter.render(capture, picture);
        auto& frame = presenter.light()->data();
        auto& g = frame.gpu;
        auto ram = [&](int a) { return capture.source.ram8(capture.source.user, a); };
        if (fadeProbe) {
            if (!frame.valid || frame.packet.level != 3 || g.rays[4][3] != 3.f ||
                !checkSeaScale(g, 1.f, 0.7f, 0.9f)) return false;
            printf("Ken frame=%d nivel=3 level=%d values=(%.6f,%.6f,%.6f)\n",
                   i, frame.packet.level, g.rays[2][0], g.rays[2][1], g.rays[4][1]);
            continue;
        }
        int hp = ram(0xff86e8) * 256 + ram(0xff86e9);
        int hud = 0, fx = 0, stage = 0, fighters = 0, flat = 0, sea = 0;
        int floorY = int(g.refl[0][1]);
        for (size_t j = 0; j < frame.aux.size(); ++j) {
            int mat = frame.aux[j] >> 24;
            hud += frame.hud[j] != 0;
            fx += mat == 5;
            stage += (mat == 6 || mat == 7) && (frame.aux[j] & 0xffffff) != 0x8080b3;
            fighters += mat == 2 || mat == 3;
            flat += (mat == 2 || mat == 3) && (frame.aux[j] & 0xffffff) == 0x8080b3;
            sea += mat == 6 && int(j / sf2hd::HD_W) < floorY;
        }
        // Verify dirty-row HUD tracking: every untouched row must be all zeros.
        if (!frame.hudRowsValid) {
            fprintf(stderr, "%s: hudRowsValid should be true at frame %d\n", scriptPath, i);
            return false;
        }
        int dirtyRows = 0;
        if (!verifyHudDirtyRows(frame.hud, frame.hudRows, dirtyRows)) {
            fprintf(stderr, "%s: HUD dirty row check failed at frame %d (dirty=%d)\n", scriptPath, i, dirtyRows);
            return false;
        }
        if (i == 2100) {
            // Negative control: corrupt an untouched row and confirm verifyHudDirtyRows rejects it.
            auto badHud = frame.hud;
            int cleanY = -1;
            for (int y = 0; y < sf2hd::HD_H; ++y) if (!frame.hudRows[y]) { cleanY = y; break; }
            if (cleanY < 0) { fprintf(stderr, "%s: no untouched HUD row found\n", scriptPath); return false; }
            badHud[size_t(cleanY) * sf2hd::HD_W] = 0xffffffffu;
            int dummy = 0;
            if (verifyHudDirtyRows(badHud, frame.hudRows, dummy)) {
                fprintf(stderr, "%s: HUD dirty-row negative control FAILED\n", scriptPath);
                return false;
            }
            printf("[%s] HUD dirty rows=%d/%d (negative control rejected untouched nonzero row)\n",
                   scriptPath, dirtyRows, sf2hd::HD_H);
        }
        printf("[%s] %d stage=%d hp=%d lit=%d maps=%d fighters=%d flat=%d stageNormals=%d sea=%d hud=%d fx=%d lamps=%d powers=%d rays=%d(%.1f,t=%.0f) floor=%.0f ground=%.1f\n",
               scriptPath, i, ram(0xff89bf), hp, frame.valid, frame.packet.fighters_with_maps, fighters, flat,
               stage, sea, hud, fx, int(g.c[8][1]), frame.packet.nlights, g.rays_on, g.rays[4][3], g.rays[1][0],
               g.refl[0][1], g.refl[7][0]);
        if (i == 2100) {
            rayTick2100 = g.rays[1][0];
            game::Presenter async(assets, true, false, render::Level::High);
            game::Picture pending;
            async.render(capture, pending);
            if (async.light()->data().valid) {
                fprintf(stderr, "%s: async should fallback on first frame\n", scriptPath);
                return false;
            }
            auto start = std::chrono::steady_clock::now();
            auto deadline = start + std::chrono::seconds(30);
            int polls = 0;
            while (!async.light()->data().valid && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                async.render(capture, pending);
                ++polls;
            }
            if (!async.light()->data().valid || pending.pixels != picture.pixels) {
                fprintf(stderr, "%s: async lit world mismatch (valid=%d polls=%d)\n",
                        scriptPath, async.light()->data().valid, polls);
                return false;
            }
            double waitedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            printf("[%s] Async: fallback first, then matching lit world (polls=%d, %.1f ms)\n",
                   scriptPath, polls, waitedMs);
        }
        if (i == 2125) rayTick2125 = g.rays[1][0];
        if (i == 2134) hp2134 = hp;
        if (i == 2118 && (ram(0xff98b6) != 1 || ram(0xff98b8) != 2)) {
            fprintf(stderr, "%s: expected Hadouken active at 2118\n", scriptPath);
            return false;
        }
        if (ram(0xff89bf) != expectedStage || ram(0xff864f) != 0 || ram(0xff894f) != 4 ||
            !result.presented || !frame.valid || !g.refl_on || !hud || !fighters ||
            int(g.c[8][1]) != expectedLamps || frame.packet.fighters_with_maps != 2 ||
            (i == 2125 && (!stage || !fx || !frame.packet.nlights)) ||
            (i == 2134 && hp >= 144) || (i == 2230 && hp >= hp2134)) {
            fprintf(stderr, "%s: check failed at frame %d (stage=%d hp=%d hp2134=%d lamps=%d)\n",
                    scriptPath, i, ram(0xff89bf), hp, hp2134, int(g.c[8][1]));
            return false;
        }
        if (expectRays) {
            if (!g.rays_on || std::fabs(g.rays[4][3] - 3.f) > 1e-5f || !sea ||
                std::fabs(g.refl[1][2] - 0.9f) > 1e-5f || std::fabs(g.refl[2][1] - 0.35f) > 1e-5f ||
                std::fabs(g.refl[2][0] - 0.6f) > 1e-5f || g.refl[3][3] != 0.f ||
                g.top[0][0] != 0.f || g.top[0][1] != 0.f || g.top[0][2] != 0.f || g.top[0][3] != 1.f ||
                g.c[5][0] != -2.f || g.c[6][0] != 0.6f || g.c[7][0] != 404.5f || g.c[8][0] != 2.1f ||
                g.lights[0][2] != 0.f || g.rays[2][2] != 1024.f || g.rays[2][3] != 768.f) {
                fprintf(stderr, "%s: Ken sea/reflection constants check failed at frame %d\n", scriptPath, i);
                return false;
            }
        } else {
            if (g.rays_on || g.refl[1][2] != 0.f || g.refl[2][1] != 1.f || std::fabs(g.refl[3][3] - 1.21f) > 1e-5f) {
                fprintf(stderr, "%s: Ryu constants check failed at frame %d\n", scriptPath, i);
                return false;
            }
        }
    }
    if (expectRays && rayTick2100 == rayTick2125) {
        fprintf(stderr, "%s: ROM frame counter for sea animation did not advance\n", scriptPath);
        return false;
    }
    return true;
}

struct StageSpec {
    const char* script;
    int stageId;
    int forceStageId;
    int idleFrame;
    int flyFrame;
    int hitFrame;
    int fxFrame;
    int expectedLamps;
    bool expectRefl;
    bool expectZone;
    bool expectDh;
    bool expectSun;
    float expectedRaysLevel; // 0 = no rays, 1 = Blanka, 2 = Honda, 3 = Ken
};

bool checkPackStage(const char* rom, const char* assets, const StageSpec& s) {
    game::Engine engine(rom);
    engine.forceStage(s.forceStageId);
    game::Presenter presenter(assets, true, true, render::Level::High);
    game::Snapshot capture;
    game::Picture picture;
    const auto input = inputScript(s.script);
    uint32_t keys = 0;
    int lastFrame = std::max({s.idleFrame, s.flyFrame, s.hitFrame, s.fxFrame});
    float tickIdle = -1, tickFly = -1;
    int hpIdle = -1, hpHit = 999;
    int fxQuadsAtHit = 0;
    for (int i = 1; i <= lastFrame; ++i) {
        if (input.count(i)) keys = input.at(i);
        bool inspect = i == s.idleFrame || i == s.flyFrame || i == s.hitFrame || i == s.fxFrame;
        engine.step(keys, inspect ? &capture : nullptr);
        if (!inspect) continue;
        auto result = presenter.render(capture, picture);
        auto& frame = presenter.light()->data();
        auto& g = frame.gpu;
        auto ram = [&](int a) { return capture.source.ram8(capture.source.user, a); };
        int stage = ram(0xff89bf);
        int hp = ram(0xff86e8) * 256 + ram(0xff86e9);
        int hud = 0, fx = 0, stageNorm = 0, fighters = 0, flat = 0;
        for (size_t j = 0; j < frame.aux.size(); ++j) {
            int mat = frame.aux[j] >> 24;
            hud += frame.hud[j] != 0;
            fx += mat == 5;
            stageNorm += (mat == 4 || mat == 6 || mat == 7) && (frame.aux[j] & 0xffffff) != 0x8080b3;
            fighters += mat == 2 || mat == 3;
            flat += (mat == 2 || mat == 3) && (frame.aux[j] & 0xffffff) == 0x8080b3;
        }
        int dirtyRows = 0;
        if (!frame.hudRowsValid || !verifyHudDirtyRows(frame.hud, frame.hudRows, dirtyRows)) {
            fprintf(stderr, "%s: HUD dirty row check failed at frame %d\n", s.script, i);
            return false;
        }
        printf("[%s] %d stage=%d p2hp=%d lit=%d maps=%d fighters=%d flat=%d stageNorm=%d fx=%d lamps=%d powers=%d fxq=%d fxd=%d fxnl=%d fxm=%.0f refl=%d(y=%.0f,puddle=%.3f) zone(s=%.2f,%.2f side=%.0f,%.0f) sun=%d(%.1f,%.1f r=%.2f) rays=%d(%.1f,t=%.0f)\n",
               s.script, i, stage, hp, frame.valid, frame.packet.fighters_with_maps, fighters, flat, stageNorm,
               fx, int(g.c[8][1]), frame.packet.nlights, g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3],
               g.refl_on, g.refl[0][1], g.refl[2][0],
               g.zone[0][0], g.zone[0][1], g.zone[3][0], g.zone[3][1], g.sun_on, g.sun[0][1], g.sun[0][2], g.sun[0][3],
               g.rays_on, g.rays[4][3], g.rays[1][0]);
        if (stage != s.stageId || !result.presented || !frame.valid || !hud || !fighters ||
            frame.packet.fighters_with_maps != 2 || int(g.c[8][1]) != s.expectedLamps ||
            bool(g.refl_on) != s.expectRefl) {
            fprintf(stderr, "%s: basic check failed at frame %d (stage=%d lit=%d lamps=%d refl=%d)\n",
                    s.script, i, stage, frame.valid, int(g.c[8][1]), g.refl_on);
            return false;
        }
        if (s.expectDh && std::fabs(g.refl[2][0] - 0.777f) > 1e-4f) {
            fprintf(stderr, "%s: expected dh_corrige marker 0.777, got %.4f\n", s.script, g.refl[2][0]);
            return false;
        }
        if (s.expectZone) {
            if (g.zone[1][0] <= 0.f && g.zone[1][1] <= 0.f && g.zone[1][2] <= 0.f) {
                fprintf(stderr, "%s: expected zona_sombra constants populated\n", s.script);
                return false;
            }
        } else {
            if (g.zone[0][0] != 0.f || g.zone[0][1] != 0.f || g.zone[0][2] != 0.f) {
                fprintf(stderr, "%s: unexpected zona_sombra constants on non-zone stage\n", s.script);
                return false;
            }
        }
        if (s.expectSun) {
            if (!g.sun_on || g.sun[0][0] != 1.f || g.sun[1][2] != 2484.f || g.sun[1][3] != 944.f || std::fabs(g.sun[0][3] - 32.88f) > 1e-3f) {
                fprintf(stderr, "%s: expected Sagat sun constants, got on=%d size=%.0fx%.0f r=%.2f\n",
                        s.script, g.sun_on, g.sun[1][2], g.sun[1][3], g.sun[0][3]);
                return false;
            }
        } else if (g.sun_on) {
            fprintf(stderr, "%s: unexpected sun_on\n", s.script);
            return false;
        }
        if (s.expectedRaysLevel > 0.f) {
            if (!g.rays_on || std::fabs(g.rays[4][3] - s.expectedRaysLevel) > 1e-4f) {
                fprintf(stderr, "%s: expected rays level %.1f, got on=%d level=%.2f\n",
                        s.script, s.expectedRaysLevel, g.rays_on, g.rays[4][3]);
                return false;
            }
        } else if (g.rays_on) {
            fprintf(stderr, "%s: unexpected rays_on\n", s.script);
            return false;
        }
        if (s.stageId == 10) {
            if (!(g.c[2][1] == g.c[2][2] && g.c[1][2] > g.c[1][0])) {
                fprintf(stderr, "%s: expected Balrog v26d condition (cMain.y==cMain.z && cAmb.b>cAmb.r)\n", s.script);
                return false;
            }
        } else if (g.c[2][1] == g.c[2][2] && g.c[1][2] > g.c[1][0]) {
            fprintf(stderr, "%s: unexpected Balrog v26d condition on stage %d\n", s.script, s.stageId);
            return false;
        }
        if (i == s.idleFrame) {
            tickIdle = g.rays[1][0];
            hpIdle = hp;
            if (frame.packet.fx.nquads != 0 || frame.packet.fx.ndips != 0 || g.fx_n != 0 || g.fx_ndips != 0) {
                fprintf(stderr, "%s: expected 0 fx quads/dips on idle frame %d (got q=%d d=%d)\n",
                        s.script, i, g.fx_n, g.fx_ndips);
                return false;
            }
        }
        if (i == s.flyFrame) {
            tickFly = g.rays[1][0];
            if (!frame.packet.nlights || !fx || !stageNorm) {
                fprintf(stderr, "%s: expected projectile/stageNorm at fly frame %d (nlights=%d fx=%d stageNorm=%d)\n",
                        s.script, i, frame.packet.nlights, fx, stageNorm);
                return false;
            }
        }
        if (i == s.hitFrame) hpHit = hp;
        if (i == s.fxFrame) {
            fxQuadsAtHit = frame.packet.fx.nquads;
            float expectMode = s.expectRefl ? 1.f : 0.f;
            if (g.fx_n <= 0 || g.fx_n != frame.packet.fx.nquads || !g.fx_quads ||
                g.fx_ndips <= 0 || frame.packet.fx_nl <= 0 || g.fx_par[3] != expectMode) {
                fprintf(stderr, "%s: expected active fx after hit at frame %d (q=%d d=%d nl=%d mode=%.0f expect=%.0f)\n",
                        s.script, i, g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3], expectMode);
                return false;
            }
        }
    }
    if (s.expectedRaysLevel > 0.f && tickIdle == tickFly) {
        fprintf(stderr, "%s: rays frame counter did not advance\n", s.script);
        return false;
    }
    if (hpHit >= hpIdle) {
        fprintf(stderr, "%s: expected Hadouken hit damage (hpIdle=%d hpHit=%d)\n", s.script, hpIdle, hpHit);
        return false;
    }
    if (fxQuadsAtHit <= 0) {
        fprintf(stderr, "%s: missing fx quads after hit\n", s.script);
        return false;
    }
    return true;
}

bool checkGuileStage(const char* rom, const char* assets) {
    game::Engine engine(rom);
    game::Presenter presenter(assets, true, true, render::Level::High);
    game::Snapshot capture;
    game::Picture picture;
    const auto input = inputScript("tests/stages/stage-03.txt");
    uint32_t keys = 0;
    int hpIdle = -1, hpHit = 999;
    for (int i = 1; i <= 2054; ++i) {
        if (input.count(i)) keys = input.at(i);
        bool inspect = i == 1990 || i == 2025 || i == 2040 || i == 2054;
        engine.step(keys, inspect ? &capture : nullptr);
        if (!inspect) continue;
        auto result = presenter.render(capture, picture);
        auto& frame = presenter.light()->data();
        auto& g = frame.gpu;
        auto ram = [&](int a) { return capture.source.ram8(capture.source.user, a); };
        int stage = ram(0xff89bf);
        int hp = ram(0xff86e8) * 256 + ram(0xff86e9);
        int hud = 0, fx = 0, props = 0, fighters = 0, transparentBg = 0;
        for (size_t j = 0; j < frame.aux.size(); ++j) {
            int mat = frame.aux[j] >> 24;
            hud += frame.hud[j] != 0;
            fx += mat == 5;
            props += mat == 4;
            fighters += mat == 2 || mat == 3;
            transparentBg += (picture.pixels[j] >> 24) == 0;
        }
        int dirtyRows = 0;
        if (!frame.hudRowsValid || !verifyHudDirtyRows(frame.hud, frame.hudRows, dirtyRows)) {
            fprintf(stderr, "guile: HUD dirty row check failed at frame %d\n", i);
            return false;
        }
        printf("[tests/stages/stage-03.txt] %d stage=%d p2hp=%d lit=%d maps=%d fighters=%d props=%d fx=%d transpBg=%d powers=%d fxq=%d fxd=%d fxnl=%d fxm=%.0f sun=(%.1f,%.1f) flare=(%.1f,%.0f,%.0f) amb0=(%.2f,%.2f,%.2f)\n",
               i, stage, hp, frame.valid, frame.packet.fighters_with_maps, fighters, props, fx, transparentBg,
               frame.packet.nlights, g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3],
               g.c[2][0], g.c[2][1], g.c[9][0], g.c[9][1], g.c[9][2],
               g.c[4][0], g.c[4][1], g.c[4][2]);
        if (stage != 3 || !result.presented || !frame.valid || !hud || !fighters || !props || !transparentBg ||
            frame.packet.fighters_with_maps != 2 || std::fabs(g.c[9][0] - 2.5f) > 1e-4f ||
            std::fabs(g.c[9][1] - 8.f) > 1e-4f || std::fabs(g.c[9][2] - 900.f) > 1e-4f ||
            g.top[2][1] != 0.f || std::fabs(g.top[0][3] - 0.65f) > 1e-4f) {
            fprintf(stderr, "guile: check failed at frame %d\n", i);
            return false;
        }
        if (i == 1990) {
            hpIdle = hp;
            if (g.fx_n != 0 || g.fx_ndips != 0) {
                fprintf(stderr, "guile: expected 0 fx at idle frame 1990\n");
                return false;
            }
        }
        if (i == 2025 && (!frame.packet.nlights || !fx || g.c[7][0] <= 0.f)) {
            fprintf(stderr, "guile: expected Hadouken active and floor pool at frame 2025 (nlights=%d fx=%d pool=%.2f)\n",
                    frame.packet.nlights, fx, g.c[7][0]);
            return false;
        }
        if (i == 2040) hpHit = hp;
        if (i == 2054 && (g.fx_n <= 0 || g.fx_ndips <= 0 || frame.packet.fx_nl <= 0 || g.fx_par[3] != 0.f)) {
            fprintf(stderr, "guile: expected fx quads after hit at frame 2054 (q=%d d=%d nl=%d m=%.0f)\n",
                    g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3]);
            return false;
        }
    }
    if (hpHit >= hpIdle) {
        fprintf(stderr, "guile: expected Hadouken hit damage (hpIdle=%d hpHit=%d)\n", hpIdle, hpHit);
        return false;
    }
    return true;
}

bool checkBisonStage(const char* rom, const char* assets) {
    game::Engine engine(rom);
    engine.forceStage(8);
    game::Presenter presenter(assets, true, true, render::Level::High);
    game::Presenter medPresenter(assets, true, true, render::Level::Medium);
    game::Snapshot capture;
    game::Picture picture, medPic;
    const auto input = inputScript("tests/stages/stage-08.txt");
    uint32_t keys = 0;
    int hpIdle = -1, hpHit = 999;
    for (int i = 1; i <= 2138; ++i) {
        if (input.count(i)) keys = input.at(i);
        bool inspect = i == 2060 || i == 2115 || i == 2124 || i == 2138;
        engine.step(keys, inspect ? &capture : nullptr);
        if (!inspect) continue;
        auto result = presenter.render(capture, picture);
        auto medRes = medPresenter.render(capture, medPic);
        auto& frame = presenter.light()->data();
        auto& medFrame = medPresenter.light()->data();
        auto& g = frame.gpu;
        auto ram = [&](int a) { return capture.source.ram8(capture.source.user, a); };
        int stage = ram(0xff89bf);
        int hp = ram(0xff86e8) * 256 + ram(0xff86e9);
        int hud = 0, fx = 0, stageObj = 0, fighters = 0, transparentBg = 0;
        for (size_t j = 0; j < frame.aux.size(); ++j) {
            int mat = frame.aux[j] >> 24;
            hud += frame.hud[j] != 0;
            fx += mat == 5;
            stageObj += (mat == 4 || mat == 6 || mat == 7);
            fighters += mat == 2 || mat == 3;
            transparentBg += (picture.pixels[j] >> 24) == 0;
        }
        int dirtyRows = 0;
        if (!frame.hudRowsValid || !verifyHudDirtyRows(frame.hud, frame.hudRows, dirtyRows)) {
            fprintf(stderr, "bison: HUD dirty row check failed at frame %d\n", i);
            return false;
        }
        printf("[tests/stages/stage-08.txt] %d stage=%d p2hp=%d lit=%d maps=%d fighters=%d stageObj=%d fx=%d transpBg=%d lamps=%.0f powers=%d fxq=%d fxd=%d fxnl=%d fxm=(%.0f/%.0f) refl=(%.2f/%.2f) ground=%.1f\n",
               i, stage, hp, frame.valid, frame.packet.fighters_with_maps, fighters, stageObj, fx, transparentBg,
               g.c[4][2], frame.packet.nlights, g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3], medFrame.gpu.fx_par[3],
               g.c[3][1], medFrame.gpu.c[3][1], g.c[4][3]);
        if (stage != 8 || !result.presented || !medRes.presented || !frame.valid || !medFrame.valid ||
            !hud || !fighters || !stageObj || !transparentBg || frame.packet.fighters_with_maps != 2 ||
            int(g.c[4][2]) != 7 || std::fabs(g.c[3][1] - 0.68f) > 1e-4f || medFrame.gpu.c[3][1] != 0.f ||
            std::fabs(g.top[0][3] - 1.f) > 1e-4f || std::fabs(g.top[2][1] - 1.5f) > 1e-4f) {
            fprintf(stderr, "bison: check failed at frame %d\n", i);
            return false;
        }
        if (i == 2060) {
            hpIdle = hp;
            if (g.fx_n != 0 || g.fx_ndips != 0 || medFrame.gpu.fx_n != 0 || medFrame.gpu.fx_ndips != 0) {
                fprintf(stderr, "bison: expected 0 fx at idle frame 2060\n");
                return false;
            }
        }
        if (i == 2115 && (!frame.packet.nlights || !fx)) {
            fprintf(stderr, "bison: expected Hadouken active at frame 2115\n");
            return false;
        }
        if (i == 2124) hpHit = hp;
        if (i == 2138 && (g.fx_n <= 0 || g.fx_ndips <= 0 || frame.packet.fx_nl <= 0 ||
                          g.fx_par[3] != 2.f || medFrame.gpu.fx_par[3] != 0.f)) {
            fprintf(stderr, "bison: expected fx quads and mode 2/0 at frame 2138 (q=%d d=%d nl=%d m=%.0f/%.0f)\n",
                    g.fx_n, g.fx_ndips, frame.packet.fx_nl, g.fx_par[3], medFrame.gpu.fx_par[3]);
            return false;
        }
    }
    if (hpHit >= hpIdle) {
        fprintf(stderr, "bison: expected Hadouken hit damage (hpIdle=%d hpHit=%d)\n", hpIdle, hpHit);
        return false;
    }
    return true;
}

bool gpuConstantsEqual(const Sf2hdGpuLight& a, const Sf2hdGpuLight& b) {
    auto eq = [](const void* x, const void* y, size_t n) { return std::memcmp(x, y, n) == 0; };
    return a.valid == b.valid && a.nlights == b.nlights && a.pack == b.pack &&
           a.refl_on == b.refl_on && a.sun_on == b.sun_on && a.rays_on == b.rays_on &&
           a.fx_n == b.fx_n && a.fx_ndips == b.fx_ndips && a.fx_s2y == b.fx_s2y &&
           eq(a.c, b.c, sizeof(a.c)) && eq(a.lights, b.lights, sizeof(a.lights)) &&
           eq(a.rows, b.rows, sizeof(a.rows)) && eq(a.extra, b.extra, sizeof(a.extra)) &&
           eq(a.top, b.top, sizeof(a.top)) && eq(a.zone, b.zone, sizeof(a.zone)) &&
           eq(a.refl, b.refl, sizeof(a.refl)) && eq(a.sun, b.sun, sizeof(a.sun)) &&
           eq(a.lcol, b.lcol, sizeof(a.lcol)) && eq(a.fx_dips, b.fx_dips, sizeof(a.fx_dips)) &&
           eq(a.fx_par, b.fx_par, sizeof(a.fx_par)) && eq(a.rays, b.rays, sizeof(a.rays));
}

bool checkFxInvariantsAndMoves(const char* rom, const char* assets) {
    // 1) Compare FX-enabled vs FX-disabled (baseline) on all three pipelines:
    //    - idle frame: GPU constants bit-identical
    //    - particle frame: 4 canvases (world, aux, behind, hud) bit-identical
    //    - paused light toggle (G): off -> no particles/plain match, on -> identical particles
    struct Case { const char* name; const char* script; int force; int idle; int fx; float modeHigh; };
    const Case cases[] = {
        {"ryu(fighters)", "tests/stages/stage-00.txt", -1, 2060, 2138, 1.f},
        {"guile", "tests/stages/stage-03.txt", -1, 1990, 2054, 0.f},
        {"bison", "tests/stages/stage-08.txt", 8, 2060, 2138, 2.f},
    };
    for (const auto& tc : cases) {
        game::Engine engine(rom);
        engine.forceStage(tc.force);
        unsetenv("SF2HD_FX_OFF");
        game::Presenter onHigh(assets, true, true, render::Level::High);
        game::Presenter onMed(assets, true, true, render::Level::Medium);
        game::Presenter plain(assets, true, true, render::Level::Off);
        game::Presenter offHigh(assets, true, true, render::Level::High);
        const auto input = inputScript(tc.script);
        uint32_t keys = 0;
        game::Snapshot snap;
        game::Picture pOn, pMed, pOff, pPlain;
        for (int i = 1; i <= tc.fx; ++i) {
            if (input.count(i)) keys = input.at(i);
            bool inspect = i == tc.idle || i == tc.fx;
            engine.step(keys, inspect ? &snap : nullptr);
            if (!inspect) continue;
            unsetenv("SF2HD_FX_OFF");
            onHigh.render(snap, pOn);
            onMed.render(snap, pMed);
            setenv("SF2HD_FX_OFF", "1", 1);
            offHigh.render(snap, pOff);
            unsetenv("SF2HD_FX_OFF");
            const auto& fOn = onHigh.light()->data();
            const auto& fMed = onMed.light()->data();
            const auto& fOff = offHigh.light()->data();
            if (!fOn.valid || !fMed.valid || !fOff.valid) {
                fprintf(stderr, "invariant %s: expected valid lit frames at %d\n", tc.name, i);
                return false;
            }
            if (i == tc.idle) {
                if (fOn.gpu.fx_n != 0 || fOn.gpu.fx_ndips != 0) {
                    fprintf(stderr, "invariant %s: non-zero fx at idle frame %d\n", tc.name, i);
                    return false;
                }
                if (!gpuConstantsEqual(fOn.gpu, fOff.gpu)) {
                    fprintf(stderr, "invariant %s: GPU constants differ on no-particle frame %d\n", tc.name, i);
                    return false;
                }
                auto mutated = fOff.gpu;
                mutated.c[1][0] += 0.001f;
                if (gpuConstantsEqual(fOn.gpu, mutated)) {
                    fprintf(stderr, "invariant %s: GPU constant negative control FAILED\n", tc.name);
                    return false;
                }
                printf("[invariant %s] idle %d: GPU constants bit-identical to pre-FX baseline (negative control rejected)\n", tc.name, i);
            } else {
                if (fOn.gpu.fx_n <= 0 || fOn.packet.fx_nl <= 0 || fOff.gpu.fx_n != 0 ||
                    fOn.gpu.fx_par[3] != tc.modeHigh || fMed.gpu.fx_par[3] != 0.f) {
                    fprintf(stderr, "invariant %s: fx mismatch at frame %d (on=%d off=%d nl=%d m=%.0f/%.0f)\n",
                            tc.name, i, fOn.gpu.fx_n, fOff.gpu.fx_n, fOn.packet.fx_nl, fOn.gpu.fx_par[3], fMed.gpu.fx_par[3]);
                    return false;
                }
                if (pOn.pixels != pOff.pixels || fOn.aux != fOff.aux ||
                    fOn.behind != fOff.behind || fOn.hud != fOff.hud) {
                    fprintf(stderr, "invariant %s: 4 canvases differ on particle frame %d\n", tc.name, i);
                    return false;
                }
                // Paused G toggle simulation on the same Snapshot: off -> plain identical; on -> identical particles.
                const sf2hd::fx::frame savedFx = fOn.packet.fx;
                onHigh.setLight(false);
                game::Picture pToggledOff, pToggledOn;
                onHigh.render(snap, pToggledOff);
                plain.render(snap, pPlain);
                if (pToggledOff.pixels != pPlain.pixels) {
                    fprintf(stderr, "invariant %s: light-off toggle did not match plain render\n", tc.name);
                    return false;
                }
                onHigh.setLight(true);
                onHigh.render(snap, pToggledOn);
                const auto& fAfter = onHigh.light()->data();
                if (!fAfter.valid || fAfter.packet.fx.nquads != savedFx.nquads ||
                    fAfter.packet.fx.ndips != savedFx.ndips ||
                    std::memcmp(fAfter.packet.fx.quads, savedFx.quads, size_t(savedFx.nquads) * sizeof(sf2hd::fx::quad)) != 0) {
                    fprintf(stderr, "invariant %s: paused G toggle lost/altered particles\n", tc.name);
                    return false;
                }
                printf("[invariant %s] fx %d: quads=%d dips=%d fx_nl=%d mode=(%.0f/%.0f), 4 canvases identical, paused G toggle OK\n",
                       tc.name, i, fOn.gpu.fx_n, fOn.gpu.fx_ndips, fOn.packet.fx_nl, fOn.gpu.fx_par[3], fMed.gpu.fx_par[3]);
            }
        }
    }

    // 2) Blocked Hadouken (proy_notas): verify EV_HADOUKEN|EV_BLOQUEO and sparks.
    {
        game::Engine engine(rom);
        game::Presenter presenter(assets, true, true, render::Level::High);
        const auto input = inputScript("tests/stages/fx-block.txt");
        uint32_t keys = 0;
        game::Snapshot snap;
        game::Picture pic;
        int bestFrame = 0, bestQuads = 0, bestDips = 0;
        bool sawBlock = false;
        for (int i = 1; i <= 2170; ++i) {
            if (input.count(i)) keys = input.at(i);
            bool inspect = i >= 2125 && i <= 2165;
            engine.step(keys, inspect ? &snap : nullptr);
            if (!inspect) continue;
            presenter.render(snap, pic);
            const auto& fx = presenter.light()->data().packet.fx;
            for (int k = 0; k < fx.ninfo; ++k)
                if (fx.info[k].tipo == (sf2hd::fx::EV_HADOUKEN | sf2hd::fx::EV_BLOQUEO)) sawBlock = true;
            if (fx.nquads > bestQuads) { bestQuads = fx.nquads; bestDips = fx.ndips; bestFrame = i; }
        }
        printf("[tests/stages/fx-block.txt] blocked Hadouken: sawBlock=%d peakFrame=%d quads=%d dips=%d\n",
               sawBlock, bestFrame, bestQuads, bestDips);
        if (!sawBlock || bestQuads <= 0 || bestDips <= 0) {
            fprintf(stderr, "fx-block.txt: expected blocked Hadouken sparks\n");
            return false;
        }
    }

    // 3) Zangief Double Lariat: verify EV_LARIAT motion trails (pl >= 10, front + behind-P1 layers).
    {
        game::Engine engine(rom);
        game::Presenter presenter(assets, true, true, render::Level::High);
        const auto input = inputScript("tests/stages/fx-lariat.txt");
        uint32_t keys = 0;
        game::Snapshot snap;
        game::Picture pic;
        int bestFrame = 0, bestQuads = 0, frontQuads = 0, behindQuads = 0;
        bool sawLariat = false;
        for (int i = 1; i <= 2160; ++i) {
            if (input.count(i)) keys = input.at(i);
            bool inspect = i >= 2100 && i <= 2155;
            engine.step(keys, inspect ? &snap : nullptr);
            if (!inspect) continue;
            presenter.render(snap, pic);
            const auto& fx = presenter.light()->data().packet.fx;
            for (int k = 0; k < fx.ninfo; ++k)
                if (fx.info[k].tipo == sf2hd::fx::EV_LARIAT) sawLariat = true;
            if (fx.nquads > bestQuads) {
                bestQuads = fx.nquads;
                bestFrame = i;
                frontQuads = behindQuads = 0;
                for (int q = 0; q < fx.nquads; ++q) {
                    if (fx.quads[q].pl < 9.5f) {
                        fprintf(stderr, "fx-lariat.txt: expected trail quad pl>=10, got %.1f\n", fx.quads[q].pl);
                        return false;
                    }
                    if (fx.quads[q].pl < 10.5f) ++frontQuads;
                    else ++behindQuads;
                }
            }
        }
        printf("[tests/stages/fx-lariat.txt] Double Lariat trail: sawLariat=%d peakFrame=%d quads=%d (front=%d behind=%d)\n",
               sawLariat, bestFrame, bestQuads, frontQuads, behindQuads);
        if (!sawLariat || bestQuads <= 0 || frontQuads <= 0 || behindQuads <= 0) {
            fprintf(stderr, "fx-lariat.txt: expected Double Lariat front and behind trails\n");
            return false;
        }
    }
    return true;
}

int benchStage(const char* rom, const char* assets, const char* scriptPath, int totalFrames) {
    game::Engine engine(rom);
    game::Presenter presenter(assets, true, true, render::Level::High);
    game::Snapshot capture;
    game::Picture picture;
    const auto input = inputScript(scriptPath);
    uint32_t keys = 0;
    std::vector<double> litCompose, hadoCompose;
    uint64_t worldHash = 14695981039346656037ULL;
    uint64_t auxHash = 14695981039346656037ULL;
    uint64_t behindHash = 14695981039346656037ULL;
    uint64_t hudHash = 14695981039346656037ULL;
    auto mix = [](uint64_t& h, const game::Pixels& p) {
        for (uint32_t v : p) h = (h ^ v) * 1099511628211ULL;
    };
    double startProf[8];
    std::memcpy(startProf, sf2hd::sf2hd_core_prof, sizeof(startProf));
    for (int i = 1; i <= totalFrames; ++i) {
        if (input.count(i)) keys = input.at(i);
        engine.step(keys, &capture);
        double before = sf2hd::sf2hd_core_prof[0];
        presenter.render(capture, picture);
        double ms = sf2hd::sf2hd_core_prof[0] - before;
        const auto* light = presenter.light();
        if (light && light->data().valid) {
            litCompose.push_back(ms);
            if (i >= 2120 && i <= 2136) hadoCompose.push_back(ms);
            if (i == 2100 || i == 2125 || i == 2134 || i == 2230 || i == 2235) {
                mix(worldHash, picture.pixels);
                mix(auxHash, light->data().aux);
                mix(behindHash, light->data().behind);
                mix(hudHash, light->data().hud);
            }
        }
    }
    if (litCompose.empty()) return 1;
    std::sort(litCompose.begin(), litCompose.end());
    auto q = [](const std::vector<double>& v, int p) { return v[(v.size() * p + 99) / 100 - 1]; };
    double hadoAvg = 0, hadoMax = 0;
    for (double x : hadoCompose) { hadoAvg += x; hadoMax = std::max(hadoMax, x); }
    if (!hadoCompose.empty()) hadoAvg /= hadoCompose.size();
    printf("BENCH %s lit=%zu compose_ms p50=%.3f p90=%.3f p95=%.3f p99=%.3f max=%.3f | hado(2120..2136) avg=%.3f max=%.3f\n",
           scriptPath, litCompose.size(), q(litCompose, 50), q(litCompose, 90), q(litCompose, 95),
           q(litCompose, 99), litCompose.back(), hadoAvg, hadoMax);
    printf("PROFILE scene=%.1f actor=%.1f prop=%.1f native=%.1f raster=%.1f total=%.1f\n",
           sf2hd::sf2hd_core_prof[2] - startProf[2], sf2hd::sf2hd_core_prof[3] - startProf[3],
           sf2hd::sf2hd_core_prof[4] - startProf[4], sf2hd::sf2hd_core_prof[5] - startProf[5],
           sf2hd::sf2hd_core_prof[6] - startProf[6], sf2hd::sf2hd_core_prof[0] - startProf[0]);
    printf("HASH world=%016llx aux=%016llx behind=%016llx hud=%016llx\n",
           (unsigned long long)worldHash, (unsigned long long)auxHash,
           (unsigned long long)behindHash, (unsigned long long)hudHash);
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc == 6 && std::strcmp(argv[1], "--bench") == 0)
        return benchStage(argv[2], argv[3], argv[4], std::stoi(argv[5]));
    if (argc != 3 && argc != 4 && argc != 5) return 2;
    if (argc == 4 || argc == 5) {
        game::Engine engine(argv[1]);
        if (argc == 5) engine.forceStage(std::stoi(argv[4]));
        game::Presenter presenter(argv[2], true, true, render::Level::High);
        game::Presenter plain(argv[2], true, true);
        game::Snapshot capture;
        game::Picture picture;
        const auto input = inputScript(argv[3]);
        int keys = 0;
        for (int i = 1; i <= 2230; ++i) {
            if (input.count(i)) keys = input.at(i);
            bool inspect = i == 2100 || i == 2118 || i == 2125 || i == 2134 || i == 2230;
            engine.step(keys, inspect ? &capture : nullptr);
            if (!inspect) continue;
            auto result = presenter.render(capture, picture);
            auto& frame = presenter.light()->data();
            game::Picture reference;
            plain.render(capture, reference);
            if (frame.valid || !result.presented || picture.pixels != reference.pixels) return 1;
            printf("%d stage=%d fallback pixels identical\n", i, capture.source.ram8(capture.source.user, 0xff89bf));
        }
        return 0;
    }
    if (!checkSeaPng(argv[2])) return 1;
    if (!checkBonus(argv[1], argv[2])) return 1;
    if (!checkStage(argv[1], argv[2], "tests/stages/ryu.txt", 0, 3, false)) return 1;
    if (!checkStage(argv[1], argv[2], "tests/stages/ken.txt", 4, 5, true)) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-00.txt", 0, -1, 2060, 2115, 2124, 2138, 3, true, false, false, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-04.txt", 4, -1, 2170, 2205, 2220, 2234, 5, true, false, false, false, 3.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-05.txt", 5, -1, 2000, 2045, 2055, 2069, 0, false, true, false, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-06.txt", 6, -1, 2000, 2055, 2070, 2084, 5, true, true, false, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-01.txt", 1, -1, 2030, 2070, 2085, 2099, 5, true, false, true, false, 2.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-02.txt", 2, -1, 2040, 2085, 2100, 2114, 1, false, true, false, false, 1.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-07.txt", 7, -1, 2100, 2145, 2160, 2174, 0, true, true, true, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-10.txt", 10, 10, 2060, 2115, 2124, 2138, 5, true, false, false, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-11.txt", 11, 11, 2060, 2115, 2124, 2138, 4, true, true, false, false, 0.f})) return 1;
    if (!checkPackStage(argv[1], argv[2], {"tests/stages/stage-09.txt", 9, 9, 2060, 2115, 2124, 2138, 0, false, false, false, true, 0.f})) return 1;
    if (!checkGuileStage(argv[1], argv[2])) return 1;
    if (!checkBisonStage(argv[1], argv[2])) return 1;
    if (!checkFxInvariantsAndMoves(argv[1], argv[2])) return 1;
    return 0;
}
