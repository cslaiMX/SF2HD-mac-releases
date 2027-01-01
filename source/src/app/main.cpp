#include "program.h"
#include "input.h"
#include <charconv>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <tuple>

#ifndef SF2HD_VERSION
#define SF2HD_VERSION "unknown"
#endif

namespace {
Options parse(int argc, char** argv, bool allowSetup) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--gpu-check") {
            options.gpuCheck = true;
            options.headless = true;
            options.gpu = true;
            continue;
        }
        if (arg == "--headless") {
            options.headless = true;
            continue;
        }
        if (++i >= argc) throw std::runtime_error("Missing value for " + arg);
        std::string value = argv[i];
        if (arg == "--settings") {
            if (value.empty()) throw std::runtime_error("Expected --settings <file>");
            options.settingsPath = value;
        }
        else if (arg == "--rom") options.rom = value;
        else if (arg == "--assets") options.assets = value;
        else if (arg == "--frames") options.frames = positive(value);
        else if (arg == "--stats") options.stats = value;
        else if (arg == "--out") options.out = value;
        else if (arg == "--input") options.inputs = inputScript(value);
        else if (arg == "--music" && (value == "new" || value == "arcade")) {
            options.newMusic = value == "new";
            options.musicExplicit = true;
        }
        else if (arg == "--wav" && !value.empty()) options.wav = value;
        else if (arg == "--gpu" && (value == "on" || value == "off")) options.gpu = value == "on";
        else if (arg == "--light" && value == "high") {
            options.light = render::Level::High;
            options.lightExplicit = true;
        }
        else if (arg == "--light" && value == "medium") {
            options.light = render::Level::Medium;
            options.lightExplicit = true;
        }
        else if (arg == "--light" && value == "off") {
            options.light = render::Level::Off;
            options.lightExplicit = true;
        }
        else if (arg == "--hd" && (value == "on" || value == "off")) options.hd = value == "on";
        else if (arg == "--shots" && !value.empty()) options.shots = value;
        else if (arg == "--pause-at") {
            auto colon = value.find(':');
            if (colon == std::string::npos)
                throw std::runtime_error("Expected --pause-at <frame>:<milliseconds>");
            int frame = positive(value.substr(0, colon));
            int ms = positive(value.substr(colon + 1));
            if (!options.pauseAt.emplace(frame, std::chrono::milliseconds(ms)).second)
                throw std::runtime_error("Duplicate --pause-at frame: " + std::to_string(frame));
        }
        else if (arg == "--move-at") parseMoveFrames(options.moveAt, value);
        else if (arg == "--shoryuken-at") parseShoryukenFrames(options.shoryukenAt, value);
        else if (arg == "--light-at") {
            auto colon = value.find(':');
            if (colon == std::string::npos)
                throw std::runtime_error("Expected --light-at <frame>:on|off");
            int frame = positive(value.substr(0, colon));
            std::string state = value.substr(colon + 1);
            if (state != "on" && state != "off")
                throw std::runtime_error("Expected --light-at <frame>:on|off");
            if (!options.lightAt.emplace(frame, state == "on").second)
                throw std::runtime_error("Duplicate --light-at frame: " + std::to_string(frame));
        }
        else if (arg == "--training") std::tie(options.training, options.trainingReset) = game::Training::parse(value);
        else if (arg == "--training-log" && !value.empty()) options.trainingLog = value;
        else if (arg == "--force-stage") {
            int stage = 0;
            auto end = value.data() + value.size();
            auto result = std::from_chars(value.data(), end, stage);
            if (result.ptr != end || result.ec != std::errc{} || stage < 0 || stage > 11)
                throw std::runtime_error("Expected --force-stage <0-11>");
            options.forceStage = stage;
        }
        else if (arg == "--dump" || arg == "--shot-at") {
            auto& frames = arg == "--dump" ? options.dumps : options.shotAt;
            if (arg == "--shot-at" && (value.empty() || value.back() == ','))
                throw std::runtime_error("Invalid frame list for " + arg);
            std::istringstream list(value);
            for (std::string number; std::getline(list, number, ',');) frames.insert(positive(number));
        } else throw std::runtime_error("Invalid option: " + arg + " " + value);
    }
    if (options.forceStage >= 0 && !options.headless && !options.frames)
        throw std::runtime_error("--force-stage requires --headless or --frames");
    if (!options.trainingLog.empty() && (options.gpuCheck || !options.frames))
        throw std::runtime_error("--training-log requires --frames and cannot be used with --gpu-check");
    // A window launch may use --training for the new UI.  Headless and GPU
    // checks retain the core's existing frame-mode requirement.
    if (options.training.enabled && (options.gpuCheck || (options.headless && !options.frames)))
        throw std::runtime_error("--training requires --frames in headless or GPU-check mode");
    if (options.gpuCheck) {
        if (options.assets.empty()) options.assets = "upstream/sf2hd-1.0.6/SF2HD";
        if (options.rom.empty()) options.rom = "roms/sf2ce.zip";
        if (!options.frames) options.frames = 2125;
        options.gpu = options.hd = true;
    }
    const bool missingPaths = options.rom.empty() || (options.hd && options.assets.empty());
    const bool canUseAppSetup = allowSetup && options.rom.empty() && options.assets.empty() &&
        !options.headless && !options.gpuCheck && !options.frames;
    if (missingPaths && !canUseAppSetup)
        throw std::runtime_error("Usage: sf2hd-mac --rom <zip> --assets <SF2HD> [--hd on|off] [--light high|medium|off] [--music new|arcade] [--gpu-check] [--pause-at frame:ms] [--light-at frame:on|off] [--move-at frame:slot[,frame:slot...]] [--shoryuken-at frame[,frame...]] [--force-stage N] [--training p1life=keep,... --training-log <file>] [--shots <dir> --shot-at 1,2] [--headless --gpu on|off --frames N --input <script> --dump 1,2 --out <dir> --stats <json> --wav <file>]");
    if (!options.wav.empty() && !options.headless)
        throw std::runtime_error("--wav requires --headless");
    if (options.headless && (!options.shots.empty() || !options.shotAt.empty()))
        throw std::runtime_error("--shots and --shot-at require window mode");
    if (options.frames && !options.shotAt.empty() && *options.shotAt.rbegin() > options.frames)
        throw std::runtime_error("--shot-at must be within 1..N when using --frames N");
    if (options.frames && !options.pauseAt.empty() && options.pauseAt.rbegin()->first > options.frames)
        throw std::runtime_error("--pause-at must be within 1..N when using --frames N");
    if (options.frames && !options.moveAt.empty() && options.moveAt.rbegin()->first > options.frames)
        throw std::runtime_error("--move-at exceeds frame limit");
    for (int frame : options.shoryukenAt)
        if (options.moveAt.count(frame)) throw std::runtime_error("Conflicting move shortcuts");
    if (options.frames && !options.shoryukenAt.empty() && *options.shoryukenAt.rbegin() > options.frames)
        throw std::runtime_error("--shoryuken-at must be within 1..N when using --frames N");
    if (options.frames && !options.lightAt.empty() && options.lightAt.rbegin()->first > options.frames)
        throw std::runtime_error("--light-at must be within 1..N when using --frames N");
    if (options.headless && (!options.frames || (!options.dumps.empty() && options.out.empty()) ||
        (!options.dumps.empty() && *options.dumps.rbegin() > options.frames)))
        throw std::runtime_error("Headless mode requires --frames N and --out for dumps within 1..N");
    return options;
}
}

int SF2HDProgramMain(int argc, char** argv, SF2HDPathSetup setup, std::string* error) {
    if (error) error->clear();
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--version") {
            std::cout << "SF2HD " << SF2HD_VERSION << '\n';
            return 0;
        }
    }
    try {
        auto options = parse(argc, argv, setup != nullptr);
        // App setup is only for a window launch with no explicit ROM/assets.
        // In particular, headless, GPU-check and frame modes never call it.
        if (setup && options.rom.empty() && options.assets.empty() &&
            !options.headless && !options.gpuCheck && !options.frames) {
            std::string setupError;
            if (!setup(options, setupError)) {
                if (!setupError.empty()) throw std::runtime_error(setupError);
                return 0; // The user cancelled the setup window.
            }
        }
        // Scripted moves can read an explicitly supplied file without modifying it.
        if (options.frames && !options.settingsPath.empty() &&
            (!options.moveAt.empty() || !options.shoryukenAt.empty()))
            options.settings.read(options.settingsPath);
        if (!options.headless && !options.gpuCheck && !options.frames) {
            options.settingsLoaded = true;
            options.settingsReadOnly = options.lightExplicit || options.musicExplicit;
            const auto path = options.settingsPath.empty() ? settings::Settings::defaultPath()
                                                           : std::filesystem::path(options.settingsPath);
            options.settings.load(path);
            if (options.lightExplicit) {
                if (options.light == render::Level::Off) {
                    options.settings.light = false;
                } else {
                    options.settings.light = true;
                    options.settings.quality = options.light == render::Level::Medium
                        ? settings::Quality::Medium : settings::Quality::High;
                }
            }
            if (options.musicExplicit)
                options.settings.music = options.newMusic ? settings::Music::New : settings::Music::Arcade;
            options.newMusic = options.settings.music == settings::Music::New;
        }
        game::music::Config music;
        music.assets = options.assets;
        music.mode = options.newMusic ? game::music::Mode::New : game::music::Mode::Arcade;
        music.deterministic = options.headless;
        music.wav = options.wav;
        game::music::configure(music);
        game::Training::configure(options.training, options.trainingReset, options.trainingLog);
        if (options.newMusic && options.assets.empty())
            std::cerr << "No --assets folder: playing the arcade music\n";
        if (options.gpuCheck) checkGPU(options);
        else if (options.headless) runHeadless(options);
        else runWindow(options);
        return 0;
    } catch (const std::exception& exception) {
        if (error) *error = exception.what();
        else std::cerr << exception.what() << '\n';
        return 1;
    }
}
