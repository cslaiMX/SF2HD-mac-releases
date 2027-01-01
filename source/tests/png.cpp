#include "presentation.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <ImageIO/ImageIO.h>
#include <zlib.h>

namespace game {
bool decodeRawPNG(const uint8_t*, size_t, Pixels&, int&, int&);
bool decodeRawPNGFile(const std::string&, Pixels&, int&, int&);
}

namespace {
using game::Pixels;
using Bytes = std::vector<uint8_t>;

// Reference path from decodePNGData before the raw PNG reader.
bool imageIO(const std::string& path, Pixels* pixels, int& w, int& h) {
    auto url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.data()), path.size(), false);
    if (!url) return false;
    auto imageSource = CGImageSourceCreateWithURL(url, nullptr);
    CFRelease(url);
    if (!imageSource) return false;
    auto image = CGImageSourceCreateImageAtIndex(imageSource, 0, nullptr);
    CFRelease(imageSource);
    if (!image) return false;
    w = int(CGImageGetWidth(image));
    h = int(CGImageGetHeight(image));
    bool ok = w > 0 && h > 0 && w <= 8192 && h <= 4096;
    if (!pixels || !ok) {
        CGImageRelease(image);
        return ok;
    }
    size_t bpc = CGImageGetBitsPerComponent(image);
    size_t bpp = CGImageGetBitsPerPixel(image);
    size_t bpr = CGImageGetBytesPerRow(image);
    auto alpha = CGImageGetAlphaInfo(image);
    auto info = CGImageGetBitmapInfo(image);
    auto order = info & kCGBitmapByteOrderMask;
    auto cs = CGImageGetColorSpace(image);
    bool rawRgb = bpc == 8 && !(info & kCGBitmapFloatComponents) && cs &&
                  CGColorSpaceGetModel(cs) == kCGColorSpaceModelRGB &&
                  (order == kCGBitmapByteOrderDefault || order == kCGBitmapByteOrder32Big || order == kCGBitmapByteOrder32Little) &&
                  ((bpp == 32 && (alpha == kCGImageAlphaLast || alpha == kCGImageAlphaNoneSkipLast ||
                                  alpha == kCGImageAlphaFirst || alpha == kCGImageAlphaNoneSkipFirst)) ||
                   (bpp == 24 && alpha == kCGImageAlphaNone));
    bool rawGray = bpc == 8 && !(info & kCGBitmapFloatComponents) && cs &&
                   CGColorSpaceGetModel(cs) == kCGColorSpaceModelMonochrome &&
                   ((bpp == 8 && alpha == kCGImageAlphaNone) ||
                    (bpp == 16 && (alpha == kCGImageAlphaLast || alpha == kCGImageAlphaNoneSkipLast)));
    if (rawRgb || rawGray) {
        auto data = CGDataProviderCopyData(CGImageGetDataProvider(image));
        if (data && size_t(CFDataGetLength(data)) >= size_t(h - 1) * bpr + size_t(w) * (bpp / 8)) {
            const uint8_t* bytes = CFDataGetBytePtr(data);
            pixels->resize(size_t(w) * h);
            bool little = order == kCGBitmapByteOrder32Little;
            for (int y = 0; y < h; ++y) {
                const uint8_t* row = bytes + size_t(y) * bpr;
                uint32_t* dst = pixels->data() + size_t(y) * w;
                if (rawGray) {
                    size_t step = bpp / 8;
                    for (int x = 0; x < w; ++x) {
                        uint8_t v = row[x * step];
                        uint8_t a = alpha == kCGImageAlphaLast ? row[x * step + 1] : 255;
                        dst[x] = (uint32_t(a) << 24) | (uint32_t(v) << 16) | (uint32_t(v) << 8) | v;
                    }
                } else if (bpp == 24) {
                    for (int x = 0; x < w; ++x) {
                        const uint8_t* p = row + x * 3;
                        dst[x] = 0xff000000u | (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
                    }
                } else {
                    bool first = alpha == kCGImageAlphaFirst || alpha == kCGImageAlphaNoneSkipFirst;
                    bool hasAlpha = alpha == kCGImageAlphaFirst || alpha == kCGImageAlphaLast;
                    for (int x = 0; x < w; ++x) {
                        const uint8_t* p = row + x * 4;
                        uint8_t r, g, b, a;
                        if (little) {
                            if (first) { b = p[0]; g = p[1]; r = p[2]; a = hasAlpha ? p[3] : 255; }
                            else { a = hasAlpha ? p[0] : 255; b = p[1]; g = p[2]; r = p[3]; }
                        } else {
                            if (first) { a = hasAlpha ? p[0] : 255; r = p[1]; g = p[2]; b = p[3]; }
                            else { r = p[0]; g = p[1]; b = p[2]; a = hasAlpha ? p[3] : 255; }
                        }
                        dst[x] = (uint32_t(a) << 24) | (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
                    }
                }
            }
            CFRelease(data);
            CGImageRelease(image);
            return true;
        }
        if (data) CFRelease(data);
    }
    CGImageRelease(image);
    return game::decodePNG(path, pixels, w, h);
}

void append32(Bytes& bytes, uint32_t value) {
    for (int shift : {24, 16, 8, 0}) bytes.push_back(uint8_t(value >> shift));
}

void chunk(Bytes& png, const char* type, const Bytes& payload) {
    append32(png, uint32_t(payload.size()));
    size_t offset = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), payload.begin(), payload.end());
    append32(png, uint32_t(crc32(0, png.data() + offset, 4 + payload.size())));
}

Bytes fixture(uint32_t width, const Bytes& row, uint32_t height = 1) {
    Bytes png{137, 80, 78, 71, 13, 10, 26, 10};
    Bytes header;
    append32(header, width);
    append32(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    chunk(png, "IHDR", header);
    uLongf size = compressBound(row.size());
    Bytes compressed(size);
    if (compress(compressed.data(), &size, row.data(), row.size()) != Z_OK) return {};
    compressed.resize(size);
    chunk(png, "IDAT", compressed);
    chunk(png, "IEND", {});
    return png;
}

bool checkInvalid(bool injectError) {
    Bytes row{0, 1, 2, 3, 0, 4, 5, 6, 1};
    Bytes valid = fixture(2, row);
    Pixels pixels;
    int w = 0, h = 0;
    auto decode = [&](const Bytes& png) {
        return game::decodeRawPNG(png.data(), png.size(), pixels, w, h);
    };
    if (!decode(valid) || w != 2 || h != 1) return false;
    if (injectError) pixels[0] ^= 1;
    if (pixels != Pixels{0x00010203, 0x01040506}) {
        fprintf(stderr, "Fixture pixel mismatch\n");
        return false;
    }
    for (size_t length = 0; length < valid.size(); ++length) {
        if (game::decodeRawPNG(valid.data(), length, pixels, w, h)) return false;
    }
    Bytes badCRC = valid;
    badCRC[valid.size() - 13] ^= 1;
    Bytes badLength = valid;
    badLength[33] = 0xff;
    Bytes badFilter = row;
    badFilter[0] = 5;
    Bytes shortRow = row;
    shortRow.pop_back();
    Bytes longRow = row;
    longRow.push_back(0);
    if (decode(badCRC) || decode(badLength) || decode(fixture(3, row)) ||
        decode(fixture(0, row)) || decode(fixture(8193, row)) ||
        decode(fixture(2, row, 0)) || decode(fixture(2, row, 4097)) ||
        decode(fixture(2, badFilter)) || decode(fixture(2, shortRow)) ||
        decode(fixture(2, longRow))) return false;
    puts("Malformed PNG checks passed (truncation, CRC, length, dimensions, filter, short/long IDAT)");
    return true;
}
}

int main(int argc, char** argv) {
    bool injectError = false;
    const char* root = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--self-test-fail")) injectError = true;
        else if (!root) root = argv[i];
        else return 2;
    }
    if (!root && !injectError) {
        fprintf(stderr, "Usage: png-test <directory> [--self-test-fail]\n");
        return 2;
    }
    if (!checkInvalid(!root && injectError)) return 1;
    if (!root) return 0;

    using Clock = std::chrono::steady_clock;
    std::chrono::duration<double, std::milli> rawTime{}, imageTime{};
    size_t count = 0, different = 0, fallback = 0;
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(root, error), end;
    for (; !error && it != end; it.increment(error)) {
        if (!it->is_regular_file(error)) continue;
        auto ext = it->path().extension().string();
        if (strcasecmp(ext.c_str(), ".png")) continue;
        auto path = it->path().string();
        Pixels raw, reference;
        int w = 0, h = 0, rw = 0, rh = 0;
        auto start = Clock::now();
        bool ok = game::decodeRawPNGFile(path, raw, w, h);
        if (!ok) {
            ++fallback;
            ok = game::decodePNGData(path, &raw, w, h);
        }
        auto middle = Clock::now();
        bool refOK = imageIO(path, &reference, rw, rh);
        auto finish = Clock::now();
        rawTime += middle - start;
        imageTime += finish - middle;
        if (injectError && !raw.empty()) {
            raw[0] ^= 1;
            injectError = false;
        }
        ++count;
        if (!ok || !refOK || w != rw || h != rh || raw != reference) {
            ++different;
            fprintf(stderr, "Mismatch: %s\n", path.c_str());
        }
    }
    if (error) {
        fprintf(stderr, "%s\n", error.message().c_str());
        return 2;
    }
    printf("Files: %zu, identical: %zu, different: %zu, fallback: %zu\n",
           count, count - different, different, fallback);
    printf("Raw PNG: %.3f ms, ImageIO: %.3f ms\n", rawTime.count(), imageTime.count());
    return !count || different || injectError ? 1 : 0;
}
