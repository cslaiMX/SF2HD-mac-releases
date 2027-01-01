#include "options.h"
#include "moves.h"
#include "input.h"
#include "presentation.h"
#include <ImageIO/ImageIO.h>
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace sf2hd { extern double sf2hd_core_prof[8]; }
namespace {
using namespace game;
using Clock = std::chrono::steady_clock;

void savePNG(const std::string& path, const Pixels& pixels, int width, int height) {
    auto url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.data()), path.size(), false);
    auto destination = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    CFRelease(url);
    if (!destination) throw std::runtime_error("Cannot create " + path);
    auto provider = CGDataProviderCreateWithData(nullptr, pixels.data(), pixels.size() * 4, nullptr);
    auto color = CGColorSpaceCreateDeviceRGB();
    auto image = CGImageCreate(width, height, 8, 32, width * 4, color,
        kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst, provider, nullptr, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(color);
    if (image) CGImageDestinationAddImage(destination, image, nullptr);
    bool ok = image && CGImageDestinationFinalize(destination);
    if (image) CGImageRelease(image);
    CFRelease(destination);
    if (!ok) throw std::runtime_error("Cannot write " + path);
}

template<class T>
std::string hash(const std::vector<T>& pixels) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(pixels.data(), pixels.size() * sizeof(T), digest);
    const char hex[] = "0123456789abcdef";
    std::string text;
    for (auto byte : digest) {
        text += hex[byte >> 4];
        text += hex[byte & 15];
    }
    return text;
}

void summary(std::ostream& out, std::vector<double>& times) {
    std::sort(times.begin(), times.end());
    auto quantile = [&](int p) { return times[(times.size() * p + 99) / 100 - 1]; };
    out << "{\"p50\":" << quantile(50) << ",\"p95\":" << quantile(95) << ",\"max\":" << times.back() << "}";
}
}

void runHeadless(const Options& options) {
    using namespace game;
    Engine engine(options.rom);
    engine.forceStage(options.forceStage);
    auto device = options.gpu ? render::metalDevice(true, render::Timing::Frame) : nullptr;
    Presenter presenter(options.assets, options.hd, true, device ? options.light : render::Level::Off, device);
    Snapshot frame;
    Picture picture;
    if (!options.dumps.empty()) std::filesystem::create_directories(options.out);
    std::ofstream file;
    if (!options.stats.empty()) {
        auto parent = std::filesystem::path(options.stats).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent);
        file.open(options.stats);
        if (!file) throw std::runtime_error("Cannot open " + options.stats);
    }
    auto& out = options.stats.empty() ? std::cout : file;
    out << std::boolalpha << "{\"fps\":" << engine.fps() << ",\"hd\":" << options.hd
        << ",\"samples_per_frame\":" << engine.sound().size() / 2 << ",\"frames\":[\n";
    Moves moves;
    uint32_t keys = 0;
    std::vector<double> compose, render, capture;
    int both = 0, audible = 0;
    for (int i = 1; i <= options.frames; ++i) {
        if (auto event = options.inputs.find(i); event != options.inputs.end()) keys = event->second;
        if (auto light = options.lightAt.find(i); light != options.lightAt.end())
            presenter.setLight(light->second);
        auto fighter = p1Fighter();
        int pressed = options.scriptedMove(i, fighter.character);
        uint32_t input = keys;
        if (engine.training().view().resetPending) moves.clear();
        else input = moves.next(fighter, keys, pressed, false, options.settings.strengths);
        engine.step(input, options.hd ? &frame : nullptr);
        sf2hd::frame_result result;
        double elapsed = 0, ms = 0;
        if (options.hd) {
            auto start = Clock::now();
            double before = sf2hd::sf2hd_core_prof[0];
            result = presenter.render(frame, picture);
            ms = sf2hd::sf2hd_core_prof[0] - before;
            elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (frame.source.objs) compose.push_back(ms);
            render.push_back(elapsed);
            capture.push_back(frame.captureMs);
        }
        bool actors = result.presented && result.actor_reason[0] == 0 && result.actor_reason[1] == 0;
        both += actors;
        int peak = 0;
        for (int sample : engine.sound()) peak = std::max(peak, std::abs(sample));
        audible += peak != 0;
        if (options.dumps.count(i)) {
            std::string name = options.out + "/" + std::to_string(i);
            savePNG(name + "-native.png", engine.image(), width, height);
            if (options.hd) {
                if (picture.width == width) {
                    picture.pixels.resize(sf2hd::HD_W * sf2hd::HD_H);
                    for (int y = 0; y < sf2hd::HD_H; ++y)
                        for (int x = 0; x < sf2hd::HD_W; ++x)
                            picture.pixels[y * sf2hd::HD_W + x] = engine.image()[y / scale * width + x / scale];
                }
                if (device) {
                    auto texture = picture.texture ? picture.texture : device->copy(picture.pixels);
                    picture.pixels = render::readback(texture);
                }
                savePNG(name + "-hd.png", picture.pixels, sf2hd::HD_W, sf2hd::HD_H);
            }
        }
        if (i > 1) out << ",\n";
        int stage = options.hd && frame.source.ram8 ? int(frame.source.ram8(frame.source.user, 0xff89bf)) : -1;
        out << "{\"frame\":" << i << ",\"stage\":" << stage << ",\"sha256\":\"" << hash(engine.image()) << "\",\"audio_sha256\":\"" << hash(engine.sound()) << "\",\"audio_peak\":" << peak
            << ",\"presented\":" << result.presented << ",\"actor_reason\":[" << result.actor_reason[0] << ',' << result.actor_reason[1]
            << "],\"actor_pose\":[" << result.actor_pose[0] << ',' << result.actor_pose[1]
            << "],\"scene_regions\":" << result.scene_regions << ",\"scene_props\":" << result.scene_props
            << ",\"planes_rendered\":" << result.planes_rendered << ",\"lit\":" << bool(picture.texture)
            << ",\"compose_ms\":" << ms
            << ",\"capture_ms\":" << (options.hd ? frame.captureMs : 0) << ",\"render_ms\":" << elapsed << '}';
        if (auto pause = options.pauseAt.find(i); pause != options.pauseAt.end())
            std::this_thread::sleep_for(pause->second);
    }
    out << "\n],\"both_hd_frames\":" << both << ",\"nonzero_audio_frames\":" << audible
        << ",\"compose_ms\":";
    if (compose.empty()) out << "null";
    else summary(out, compose);
    out << ",\"render_ms\":";
    if (render.empty()) out << "null";
    else summary(out, render);
    out << ",\"capture_ms\":";
    if (capture.empty()) out << "null";
    else summary(out, capture);
    const char* scopes[] = {"compose", "lock", "scene", "actor", "prop", "native", "raster_and_paint", "plane"};
    out << ",\"profile_ms\":{";
    for (int i = 0; i < 8; ++i)
        out << (i ? "," : "") << '"' << scopes[i] << "\":" << sf2hd::sf2hd_core_prof[i];
    out << "},\"light_load_ms\":" << (presenter.light() ? presenter.light()->loadMs : 0) << ",\"gpu\":";
    if (device) {
        device->waitIdle();
        device->stats(out);
    } else out << "null";
    out << "}\n";
    out.flush();
    if (!out) throw std::runtime_error("Cannot write stats");
}

void checkGPU(const Options& options) {
    using namespace game;
    auto device = render::metalDevice(true, render::Timing::Passes);
    device->check();
    struct StageCase {
        std::string label;
        std::map<int, uint32_t> inputs;
        int frame;
        int expectedStage;
        int forceStage;
        bool expectRefl;
        bool expectSea;
        bool expectFx = false;
    };
    std::vector<StageCase> cases;
    if (options.inputs.empty()) {
        cases.push_back({"ryu", inputScript("tests/stages/ryu.txt"), 2125, 0, -1, true, false});
        cases.push_back({"ken", inputScript("tests/stages/ken.txt"), 2125, 4, -1, true, true});
        cases.push_back({"chunli", inputScript("tests/stages/stage-05.txt"), 2045, 5, -1, false, false});
        cases.push_back({"zangief", inputScript("tests/stages/stage-06.txt"), 2055, 6, -1, true, false});
        cases.push_back({"honda", inputScript("tests/stages/stage-01.txt"), 2070, 1, -1, true, false});
        cases.push_back({"blanka", inputScript("tests/stages/stage-02.txt"), 2085, 2, -1, false, false});
        cases.push_back({"dhalsim", inputScript("tests/stages/stage-07.txt"), 2145, 7, -1, true, false});
        cases.push_back({"balrog", inputScript("tests/stages/stage-10.txt"), 2115, 10, 10, true, false});
        cases.push_back({"vega", inputScript("tests/stages/stage-11.txt"), 2115, 11, 11, true, false});
        cases.push_back({"sagat", inputScript("tests/stages/stage-09.txt"), 2115, 9, 9, false, false});
        cases.push_back({"guile", inputScript("tests/stages/stage-03.txt"), 2025, 3, -1, false, false});
        cases.push_back({"bison", inputScript("tests/stages/stage-08.txt"), 2115, 8, 8, true, false});
        cases.push_back({"ryu-fx", inputScript("tests/stages/stage-00.txt"), 2138, 0, -1, true, false, true});
        cases.push_back({"guile-fx", inputScript("tests/stages/stage-03.txt"), 2054, 3, -1, false, false, true});
        cases.push_back({"bison-fx", inputScript("tests/stages/stage-08.txt"), 2138, 8, 8, true, false, true});
    } else {
        cases.push_back({"custom", options.inputs, options.frames, -1, options.forceStage, false, false});
    }
    for (const auto& stageCase : cases) {
        Engine engine(options.rom);
        engine.forceStage(stageCase.forceStage);
        Snapshot frame;
        uint32_t keys = 0;
        for (int i = 1; i <= stageCase.frame; ++i) {
            if (auto event = stageCase.inputs.find(i); event != stageCase.inputs.end()) keys = event->second;
            engine.step(keys, i == stageCase.frame ? &frame : nullptr);
        }
        int stageId = int(frame.source.ram8(frame.source.user, 0xff89bf));
        if (stageCase.expectedStage >= 0 && stageId != stageCase.expectedStage)
            throw std::runtime_error("Stage check " + stageCase.label + ": expected stage " +
                                     std::to_string(stageCase.expectedStage) + ", got " + std::to_string(stageId));
        Pixels high;
        for (auto quality : {render::Level::High, render::Level::Medium}) {
            auto name = quality == render::Level::High ? "high" : "medium";
            try {
                Presenter presenter(options.assets, true, true, quality, device);
                Picture image;
                auto result = presenter.render(frame, image);
                const auto* lighting = presenter.light();
                if (!result.presented || !image.texture || !lighting)
                    throw std::runtime_error("Expected lit frame");
                if (stageCase.expectRefl && stageCase.expectedStage != 8 && !lighting->data().gpu.refl_on)
                    throw std::runtime_error("Expected planar reflection enabled");
                if (stageCase.expectedStage == 8 && quality == render::Level::High && lighting->data().gpu.c[3][1] <= 0.f)
                    throw std::runtime_error("Expected Bison reflection strength > 0 on high");
                if (stageCase.expectedStage == 8 && quality == render::Level::Medium && lighting->data().gpu.c[3][1] != 0.f)
                    throw std::runtime_error("Expected Bison reflection strength == 0 on medium");
                auto pixels = render::readback(image.texture);
                auto& data = lighting->data();
                if (stageCase.expectSea && (!data.gpu.rays_on || data.gpu.rays[4][3] <= 2.5f))
                    throw std::runtime_error("Expected rays sea shader enabled");
                if (stageCase.expectFx && data.gpu.fx_n <= 0)
                    throw std::runtime_error("Expected active fx particles");
                int opaque = 0, changed = 0, seaChanged = 0;
                int floorY = int(data.gpu.refl[0][1]);
                for (size_t i = 0; i < pixels.size(); ++i) {
                    if (data.hud[i] >> 24 == 255) {
                        ++opaque;
                        if (pixels[i] != data.hud[i]) throw std::runtime_error("Opaque HUD mismatch");
                    }
                    int mat = data.aux[i] >> 24;
                    if (pixels[i] != image.pixels[i]) {
                        if (mat == 2 || mat == 3) ++changed;
                        if (mat == 6 && int(i / sf2hd::HD_W) < floorY) ++seaChanged;
                    }
                }
                if (!opaque || !changed || data.packet.fighters_with_maps != 2 || (!stageCase.expectFx && !data.packet.nlights))
                    throw std::runtime_error("Missing HUD, fighter shading, normals or projectile");
                if (stageCase.expectSea && !seaChanged)
                    throw std::runtime_error("Expected animated sea pixels to change");
                if (quality == render::Level::High) high = std::move(pixels);
                else if (stageCase.expectRefl && pixels == high) throw std::runtime_error("High and medium are identical");
                else if (!stageCase.expectRefl && stageCase.expectedStage >= 0 && pixels != high)
                    throw std::runtime_error("High and medium should match without planar reflection");
                std::cerr << "stage " << data.packet.pack << " (" << stageCase.label << ") " << name
                          << " OK frame " << stageCase.frame << ", shaded fighter pixels " << changed
                          << ", sea pixels " << seaChanged << ", fx quads " << data.gpu.fx_n
                          << ", opaque HUD pixels " << opaque << '\n';
            } catch (const std::exception& error) {
                throw std::runtime_error("Stage check " + stageCase.label + " " + name + ": " + error.what());
            }
        }
    }
    device->stats(std::cout);
    std::cout << '\n';
}
