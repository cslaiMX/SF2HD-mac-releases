#include "presentation.h"
#include <algorithm>
#include <map>
#include <sstream>
#include <fstream>
#include <stdexcept>

namespace game {
namespace {
std::string filePath(void* user, const char* file) {
    std::string path(file);
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.empty() || path.front() == '/' || path.find("..") != std::string::npos) return {};
    return *static_cast<const std::string*>(user) + "/" + path;
}

template<class Buffer>
bool read(void* user, const char* file, Buffer& bytes, uint64_t offset = 0, size_t length = 0) {
    std::ifstream input(filePath(user, file), std::ios::binary | std::ios::ate);
    if (!input) return false;
    auto end = input.tellg();
    if (end < 0 || offset > uint64_t(end)) return false;
    size_t available = uint64_t(end) - offset;
    if (!length) length = available;
    if (length > available || length > 1024u * 1024 * 1024) return false;
    bytes.resize(length);
    input.seekg(offset);
    return bool(input.read(reinterpret_cast<char*>(bytes.data()), length));
}
}

Presenter::Presenter(std::string assets, bool enabled, bool deterministic, render::Level quality,
                     std::shared_ptr<render::Device> device) : root(std::move(assets)), hd(enabled) {
    if (!hd) return;
    sf2hd::host_api host;
    host.user = &root;
    host.read_file = [](void* p, const char* name, std::string& data) { return read(p, name, data); };
    host.read_blob = [](void* p, const char* name, std::vector<unsigned char>& data) { return read(p, name, data); };
    host.read_range = [](void* p, const char* name, uint64_t offset, size_t size, std::vector<unsigned char>& data) {
        return read(p, name, data, offset, size);
    };
    host.load_rgba = [](void* p, const char* name, Pixels& pixels, int& w, int& h) {
        return decodePNG(filePath(p, name), &pixels, w, h);
    };
    host.image_size = [](void* p, const char* name, int& w, int& h) {
        return decodePNG(filePath(p, name), nullptr, w, h);
    };
    host.log = [](void*, const char* msg) { fprintf(stderr, "%s\n", msg); };
    std::string ini;
    if (!read(&root, "sf2hd/sf2hd.ini", ini)) throw std::runtime_error("Missing sf2hd/sf2hd.ini");
    std::map<std::string, std::string> config;
    std::istringstream lines(ini);
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto pos = line.find('=');
        if (pos != std::string::npos && line.front() != ';') config[line.substr(0, pos)] = line.substr(pos + 1);
    }
    auto number = [&](const char* key, int fallback = 1) {
        return config.count(key) ? std::stoi(config.at(key)) : fallback;
    };
    compositor.set_residency(host, deterministic ? sf2hd::RESIDENCY_FIGHT_SYNC : sf2hd::RESIDENCY_FIGHT);
    compositor.set_lazy_screens(number("lazy_screens"));
    compositor.set_prune(number("prune"));
    compositor.set_early_load(number("early_load"));
    compositor.set_edge_optional(number("edge_optional"));
    compositor.set_stage_screens(number("stage_screens"));
    compositor.set_mirror_fix(number("mirror_fix"));
    compositor.set_scene_majority(number("scene_majority") ? number("scene_majority_pct", 60) : 0,
                                  number("scene_majority_single_pct", 85));
    if (number("pak")) compositor.use_paks(host, "sf2hd/paks/paks.idx");
    if (number("alt_por_programa", 0)) compositor.use_guides(host, "sf2hd/guias/guias.txt");
    if (!compositor.load_catalog(host, config.at("catalog").c_str(), config.at("combat_pack")))
        throw std::runtime_error("HD catalog does not match sf2hd.ini");
    if (quality != render::Level::Off && number("light_on"))
        lighting = std::make_unique<render::Lighting>(compositor, root, std::move(config), quality, deterministic, device);
}

void Presenter::setLight(bool enabled) {
    if (lighting) lightOn.store(enabled);
}

sf2hd::frame_result Presenter::render(const Snapshot& frame, Picture& output) {
    sf2hd::frame_result result;
    output.texture.reset();
    if (hd && frame.source.objs) {
        compositor.update_residency(frame.source);
        output.pixels.resize(sf2hd::HD_W * sf2hd::HD_H);
        if (lighting && lightOn.load()) result = lighting->compose(frame.source, output.pixels, output.texture);
        else compositor.compose(frame.source, output.pixels.data(), result);
        if (result.presented) {
            output.width = sf2hd::HD_W;
            output.height = sf2hd::HD_H;
            return result;
        }
    }
    output.width = width;
    output.height = height;
    output.pixels = frame.native;
    return result;
}
}
