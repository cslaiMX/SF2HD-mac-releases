#include "maps.h"
#include "presentation.h"
#include <CommonCrypto/CommonDigest.h>
#include <zlib.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace render {
const Json& field(const Json& obj, const char* key) {
    static const Json empty;
    auto item = obj.get(key);
    return item ? *item : empty;
}

std::string readFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open " + path);
    return {std::istreambuf_iterator<char>(input), {}};
}

Json parseJson(const std::string& bytes, const std::string& path) {
    Json doc;
    if (!sf2hd::json::parser::run(bytes, doc)) throw std::runtime_error("Invalid JSON " + path);
    return doc;
}

std::vector<std::string> paths(const std::string& list) {
    std::istringstream in(list);
    std::vector<std::string> result;
    for (std::string path; std::getline(in, path, ';');) {
        if (path.empty() || path.front() == '/' || path.find("..") != std::string::npos)
            throw std::runtime_error("Invalid asset path");
        result.push_back(path);
    }
    return result;
}

namespace {
using Map = std::shared_ptr<sf2hd::normal_map>;
using Maps = std::map<std::string, Map>;
using Override = std::shared_ptr<sf2hd::override_tex>;
using Overrides = std::map<std::string, Override>;

struct CacheData {
    Maps normals;
    Overrides overrides;
};

std::string folder(const std::string& path) {
    return path.substr(0, path.rfind('/') + 1);
}

// SF2HDLC2 stores downsampled ARGB normals (kind != 0) and straight-alpha override textures (kind == 0).
CacheData cache(const std::string& path, const std::string& source, const std::set<std::string>& wanted) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    auto read = [&](auto& value) {
        if (!input.read(reinterpret_cast<char*>(&value), sizeof(value)))
            throw std::runtime_error("Truncated " + path);
    };
    char magic[8];
    uint64_t size, hash;
    uint32_t count;
    read(magic);
    read(size);
    read(hash);
    read(count);
    uint64_t expected = 14695981039346656037ULL;
    for (unsigned char byte : source) expected = (expected ^ byte) * 1099511628211ULL;
    if (std::memcmp(magic, "SF2HDLC2", 8) || size != source.size() || hash != expected) return {};
    CacheData result;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t length;
        read(length);
        std::string key(length, 0);
        input.read(key.data(), length);
        uint32_t kind, w, h, compressed;
        read(kind);
        read(w);
        read(h);
        read(compressed);
        if (!w || !h || w > 8192 || h > 8192 || compressed > 256u * 1024 * 1024)
            throw std::runtime_error("Invalid map in " + path);
        if (!wanted.count(key)) {
            input.seekg(compressed, std::ios::cur);
            continue;
        }
        std::vector<Bytef> bytes(compressed);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), compressed))
            throw std::runtime_error("Truncated " + path);
        std::vector<uint32_t> px(size_t(w) * h);
        uLongf lengthOut = px.size() * 4;
        if (uncompress(reinterpret_cast<Bytef*>(px.data()), &lengthOut, bytes.data(), compressed) != Z_OK ||
            lengthOut != px.size() * 4)
            throw std::runtime_error("Invalid compressed map " + key);
        if (kind == 0) {
            auto ov = std::make_shared<sf2hd::override_tex>();
            ov->w = int(w);
            ov->h = int(h);
            ov->px.swap(px);
            result.overrides[key] = std::move(ov);
        } else {
            auto map = std::make_shared<sf2hd::normal_map>();
            map->w = int(w);
            map->h = int(h);
            map->px.swap(px);
            result.normals[key] = std::move(map);
        }
    }
    return result;
}

Override overrideFromPNG(const std::string& path) {
    game::Pixels px;
    int w = 0, h = 0;
    if (!game::decodePNG(path, &px, w, h)) return {};
    for (auto& q : px) if (!(q >> 24)) q = 0;
    auto ov = std::make_shared<sf2hd::override_tex>();
    ov->w = w;
    ov->h = h;
    ov->px.swap(px);
    return ov;
}

Map fromPNG(const std::string& path, const std::string& depth) {
    game::Pixels normals, depths;
    int w, h, dw = 0, dh = 0;
    if (!game::decodePNG(path, &normals, w, h)) return {};
    if (!depth.empty()) game::decodePNG(depth, &depths, dw, dh);
    int scale = w * h > 40000 ? 2 : 1;
    auto map = std::make_shared<sf2hd::normal_map>();
    map->w = (w + scale - 1) / scale;
    map->h = (h + scale - 1) / scale;
    map->px.resize(map->w * map->h);
    for (int y = 0; y < map->h; ++y) for (int x = 0; x < map->w; ++x) {
        unsigned sums[4]{}, count = 0;
        for (int v = y * scale; v < std::min(h, (y + 1) * scale); ++v)
            for (int u = x * scale; u < std::min(w, (x + 1) * scale); ++u) {
                auto pixel = normals[v * w + u];
                for (int i = 0; i < 3; ++i) sums[i] += (pixel >> (i * 8)) & 255;
                sums[3] += depth.empty() ? pixel >> 24 :
                    depths.empty() ? 179 : (depths[(v * dh / h) * dw + u * dw / w] >> 16) & 255;
                ++count;
            }
        for (int i = 0; i < 4; ++i) map->px[y * map->w + x] |= (sums[i] / count) << (i * 8);
    }
    return map;
}

bool matches(const std::string& path, const std::string& sha) {
    if (sha.empty()) return true;
    if (!std::filesystem::exists(path)) return false;
    auto bytes = readFile(path);
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes.data(), bytes.size(), digest);
    char hex[65]{};
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return sha == hex;
}

unsigned indexCharacters(const std::string& name) {
    static const char* fighters[] = {"ryu", "honda", "blanka", "guile", "ken", "chunli",
        "zangief", "dhalsim", "bison", "sagat", "balrog", "vega"};
    if (name.find("mapas-luz-ryu-ken-") == 0) return 17;
    for (int i = 0; i < 12; ++i)
        if (name.find(std::string("mapas-luz-") + fighters[i] + "-") == 0) return 1u << i;
    return 0xffff;
}

struct Ref {
    std::string texture, normal, depth, key;
    bool isOverride = false;
};

void install(const std::string& root, const std::string& path, const std::string& source,
             const std::vector<Ref>& refs, sf2hd::light_config& config) {
    std::set<std::string> wanted;
    for (const auto& ref : refs) wanted.insert(ref.key);
    if (wanted.empty()) return;
    auto name = std::filesystem::path(path).parent_path().filename().string();
    auto prefix = std::filesystem::path(path).filename() == "index.json" ? "luz-mapas-" : "luz-paquete-";
    auto cached = cache(root + "/sf2hd/cache/" + prefix + name + ".bin", source, wanted);
    for (const auto& ref : refs) {
        if (ref.isOverride) {
            auto& ov = cached.overrides[ref.key];
            if (!ov) ov = overrideFromPNG(root + "/" + ref.normal);
            if (!ov) throw std::runtime_error("Missing override texture " + ref.normal);
            config.overrides[ref.texture] = ov;
        } else {
            auto& map = cached.normals[ref.key];
            if (!map) map = fromPNG(root + "/" + ref.normal, ref.depth.empty() ? "" : root + "/" + ref.depth);
            if (!map) throw std::runtime_error("Missing normal map " + ref.normal);
            config.normals[ref.texture] = map;
        }
    }
}
}

void loadMaps(const std::string& root, const Settings& settings, const std::string& pack,
              const Json& doc, unsigned characters, const std::set<std::string>& skip, sf2hd::light_config& config) {
    std::vector<Ref> refs;
    for (const auto& item : field(doc, "overrides").items) {
        auto file = folder(pack) + field(item, "file").text;
        refs.push_back({sf2hd::light_key(field(item, "texture").text), file, {}, "0|" + file, true});
    }
    for (const auto& item : field(doc, "normals").items) {
        auto file = folder(pack) + field(item, "map").text;
        refs.push_back({sf2hd::light_key(field(item, "texture").text), file, {}, "1|" + file, false});
    }
    install(root, pack, readFile(root + "/" + pack), refs, config);
    for (auto& path : paths(settings.at("light_maps"))) {
        auto name = std::filesystem::path(path).parent_path().filename().string();
        if (!(characters & indexCharacters(name))) continue;
        auto bytes = readFile(root + "/" + path);
        auto index = parseJson(bytes, path);
        const auto& entries = index.type == Json::array_k ? index :
            index.get("entries") ? field(index, "entries") : field(index, "items");
        refs.clear();
        for (const auto& item : entries.items) {
            const auto& packName = field(item, "pack").text;
            const auto& png = field(item, "png").text;
            if (png.empty() || packName.empty() || field(item, "normal").text.empty()) continue;
            auto pathName = "sf2hd/" + (png.find(packName + "/") == 0 ? png : packName + "/" + png);
            auto texture = sf2hd::light_key(pathName);
            if (skip.count(texture) || !matches(root + "/" + pathName, field(item, "sha256").text)) continue;
            auto normal = folder(path) + field(item, "normal").text;
            auto depth = field(item, "depth").text;
            if (!depth.empty()) depth = folder(path) + depth;
            refs.push_back({texture, normal, depth, normal + "|" + depth});
        }
        install(root, path, bytes, refs, config);
    }
}
}
