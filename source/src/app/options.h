#pragma once
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <cstdint>
#include "metal.h"
#include "settings.h"
#include "training.h"

struct Options {
    bool headless = false, hd = true, newMusic = true;
    bool gpu = false, gpuCheck = false;
    render::Level light = render::Level::High;
    bool lightExplicit = false, musicExplicit = false;
    bool settingsLoaded = false, settingsReadOnly = false;
    settings::Settings settings;
    std::string settingsPath;
    std::string assets, rom, out, stats, shots, wav;
    int frames = 0;
    std::map<int, uint32_t> inputs;
    std::set<int> dumps, shotAt, shoryukenAt;
    std::map<int, std::chrono::milliseconds> pauseAt;
    std::map<int, int> moveAt;
    std::map<int, bool> lightAt;
    std::string trainingLog; // Debug: one JSON line per frame.
    game::TrainingSettings training;
    game::TrainingReset trainingReset = game::TrainingReset::None;
    int scriptedMove(int frame, int character) const {
        if (auto it = moveAt.find(frame); it != moveAt.end()) return it->second;
        if (shoryukenAt.count(frame) && (character == 0 || character == 4 || character == 9)) return 0;
        return -1;
    }
    int forceStage = -1; // Debug: force stage byte 0xff89bf to 0..11; < 0 = off.
};
void runHeadless(const Options&);
void runWindow(Options&);
void checkGPU(const Options&);
