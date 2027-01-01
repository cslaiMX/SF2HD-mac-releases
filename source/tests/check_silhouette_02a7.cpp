// Repeatable 12-stage Blanka silhouette check for TASK-02A7 (frames 2170, 2172, 2174, 2176).
// Build:
//   clang++ -std=c++17 -O2 -Wall -Wextra -Isrc/engine -Isrc/render -Isrc/app \
//     -Ibuild/fbneo/src/sf2hd -Ibuild/fbneo/src/sf2hd/core \
//     tests/check_silhouette_02a7.cpp src/app/png.cpp \
//     -framework ImageIO -framework CoreGraphics -framework CoreFoundation -o build/check-silhouette-02a7
// Usage:
//   build/check-silhouette-02a7 <lit_dir> <off_dir> [--exact]
#include "presentation.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
const char* kStageNames[12] = {
    "ryu", "honda", "blanka", "guile", "ken", "chunli",
    "zangief", "dhalsim", "bison", "sagat", "balrog", "vega"
};
const int kFrames[4] = {2170, 2172, 2174, 2176};

struct FrameStats {
    int silTotal = 0;
    int silOk = 0;
    int elecOk = 0;
    int corrupted = 0;
    int floorSilTotal = 0;
    int floorSilOk = 0;
    int worstR = 0, worstG = 0, worstB = 0;
};

bool checkFrame(const std::string& litPath, const std::string& offPath, bool exact, FrameStats& st) {
    game::Pixels lit, off;
    int wl = 0, hl = 0, wo = 0, ho = 0;
    if (!game::decodePNGData(litPath, &lit, wl, hl) || !game::decodePNGData(offPath, &off, wo, ho)) {
        fprintf(stderr, "Failed to load %s or %s\n", litPath.c_str(), offPath.c_str());
        return false;
    }
    if (wl != wo || hl != ho) return false;
    // Blanka silhouette bounding box during blanka-electric.txt (frames 2170..2176)
    for (int y = 500; y < 860 && y < hl; ++y) {
        const size_t row = size_t(y) * size_t(wl);
        for (int x = 430; x < 900 && x < wl; ++x) {
            const uint32_t po = off[row + x];
            const int ro = int((po >> 16) & 255), go = int((po >> 8) & 255), bo = int(po & 255);
            if (ro != 18 || go != 18 || bo != 24) continue;
            ++st.silTotal;
            const bool inFloor = y >= 700;
            if (inFloor) ++st.floorSilTotal;
            const uint32_t pl = lit[row + x];
            const int r = int((pl >> 16) & 255), g = int((pl >> 8) & 255), b = int(pl & 255);
            if (exact) {
                if (r == 18 && g == 18 && b == 24) {
                    ++st.silOk;
                    if (inFloor) ++st.floorSilOk;
                } else {
                    ++st.corrupted;
                    if (std::max({r, g, b}) > std::max({st.worstR, st.worstG, st.worstB})) {
                        st.worstR = r; st.worstG = g; st.worstB = b;
                    }
                }
                continue;
            }
            // Silhouette color (RGB 18,18,24, optionally darkened slightly by particle dip)
            if (r <= 26 && g <= 26 && b <= 28) {
                ++st.silOk;
                if (inFloor) ++st.floorSilOk;
            } else if (r >= 24 && g >= 20 && g * 100 >= r * 72 && b <= g + 4 &&
                       (r - b >= 3 || (r >= 150 && g >= 150))) {
                // Foreground yellow/white electric arc from Blanka particles
                ++st.elecOk;
            } else {
                ++st.corrupted;
                if (std::max({r, g, b}) > std::max({st.worstR, st.worstG, st.worstB})) {
                    st.worstR = r; st.worstG = g; st.worstB = b;
                }
            }
        }
    }
    return true;
}
}

int main(int argc, char** argv) {
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "Usage: %s <lit_dir> <off_dir> [--exact]\n", argv[0]);
        return 2;
    }
    const std::string litRoot = argv[1], offRoot = argv[2];
    const bool exact = (argc == 4 && std::strcmp(argv[3], "--exact") == 0);
    int failures = 0;
    for (int s = 0; s < 12; ++s) {
        int totalBad = 0, minSil = 1 << 30, minElec = 1 << 30;
        double minFloorRatio = 1.0;
        int wR = 0, wG = 0, wB = 0;
        std::string detail;
        for (int fr : kFrames) {
            FrameStats st;
            std::string lp = litRoot + "/s" + std::to_string(s) + "/" + std::to_string(fr) + "-hd.png";
            std::string op = offRoot + "/s" + std::to_string(s) + "/" + std::to_string(fr) + "-hd.png";
            if (!checkFrame(lp, op, exact, st)) return 2;
            totalBad += st.corrupted;
            minSil = std::min(minSil, st.silTotal);
            minElec = std::min(minElec, st.elecOk);
            double fratio = st.floorSilTotal > 0 ? double(st.floorSilOk) / double(st.floorSilTotal) : 1.0;
            minFloorRatio = std::min(minFloorRatio, fratio);
            if (std::max({st.worstR, st.worstG, st.worstB}) > std::max({wR, wG, wB})) {
                wR = st.worstR; wG = st.worstG; wB = st.worstB;
            }
            char buf[64];
            std::snprintf(buf, sizeof(buf), " %d:bad=%d/flr=%.0f%%/el=%d",
                          fr, st.corrupted, fratio * 100.0, st.elecOk);
            detail += buf;
        }
        bool ok = exact
            ? (minSil >= 40000 && totalBad == 0)
            : (minSil >= 40000 && minElec >= 2000 && totalBad == 0 && minFloorRatio >= 0.35);
        if (!ok) ++failures;
        printf("[%s] s%02d %-7s bad=%6d minFlr=%4.1f%% worst=(%3d,%3d,%3d) |%s\n",
               ok ? "PASS" : "FAIL", s, kStageNames[s], totalBad, minFloorRatio * 100.0,
               wR, wG, wB, detail.c_str());
    }
    printf("Summary: %d/12 stages passed (%d failed)\n", 12 - failures, failures);
    return failures == 0 ? 0 : 1;
}
