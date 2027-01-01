#include "presentation.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <ImageIO/ImageIO.h>
#include <zlib.h>

namespace game {
bool decodePNG(const std::string& path, Pixels* pixels, int& w, int& h) {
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
    if (pixels && ok) {
        pixels->resize(size_t(w) * h);
        auto color = CGColorSpaceCreateDeviceRGB();
        auto context = CGBitmapContextCreate(pixels->data(), w, h, 8, w * 4, color,
            kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
        CGColorSpaceRelease(color);
        ok = context != nullptr;
        if (context) {
            CGContextSetBlendMode(context, kCGBlendModeCopy);
            CGContextDrawImage(context, CGRectMake(0, 0, w, h), image);
            CGContextRelease(context);
            // The core takes straight alpha and premultiplies during texture setup.
            for (auto& pixel : *pixels) {
                unsigned a = pixel >> 24;
                if (!a || a == 255) continue;
                uint32_t value = a << 24;
                for (int shift : {0, 8, 16}) {
                    unsigned channel = (pixel >> shift) & 255;
                    value |= std::min(255u, (channel * 255 + a / 2) / a) << shift;
                }
                pixel = value;
            }
        }
    }
    CGImageRelease(image);
    return ok;
}

namespace {
uint32_t read32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

int paeth(int left, int up, int corner) {
    int a = std::abs(up - corner);
    int b = std::abs(left - corner);
    int c = std::abs(left + up - 2 * corner);
    if (a <= b && a <= c) return left;
    return b <= c ? up : corner;
}
}

// Keep the original samples, including RGB under fully transparent pixels.
bool decodeRawPNG(const uint8_t* bytes, size_t size, Pixels& pixels, int& w, int& h) {
    if (size < 8 || std::memcmp(bytes, "\x89PNG\r\n\x1a\n", 8)) return false;
    unsigned width = 0, height = 0, channels = 0;
    bool ended = false, seenData = false, afterData = false, palette = false;
    std::vector<uint8_t> compressed;
    for (size_t pos = 8; pos < size;) {
        if (size - pos < 12) return false;
        uint32_t length = read32(bytes + pos);
        if (length > 0x7fffffffu || length > size - pos - 12) return false;
        const uint8_t* type = bytes + pos + 4;
        const uint8_t* data = type + 4;
        for (int i = 0; i < 4; ++i) {
            if ((type[i] < 'A' || type[i] > 'Z') && (type[i] < 'a' || type[i] > 'z')) return false;
        }
        if (type[2] & 32) return false;
        if (crc32(0, type, length + 4) != read32(data + length)) return false;
        pos += length + 12;
        if (!channels) {
            if (std::memcmp(type, "IHDR", 4) || length != 13) return false;
            width = read32(data);
            height = read32(data + 4);
            if (!width || width > 8192 || !height || height > 4096 ||
                data[8] != 8 || data[10] || data[11] || data[12]) return false;
            switch (data[9]) {
                case 0: channels = 1; break;
                case 2: channels = 3; break;
                case 6: channels = 4; break;
                default: return false;
            }
        } else if (!std::memcmp(type, "IDAT", 4)) {
            if (afterData) return false;
            seenData = true;
            compressed.insert(compressed.end(), data, data + length);
        } else if (!std::memcmp(type, "IEND", 4)) {
            if (length || pos != size) return false;
            ended = true;
        } else {
            // Unknown critical chunks and transparency keys need ImageIO.
            if (!std::memcmp(type, "PLTE", 4)) {
                if (palette || channels == 1 || !length || length > 768 || length % 3 ||
                    seenData) return false;
                palette = true;
            } else if (!(type[0] & 32) || !std::memcmp(type, "tRNS", 4)) {
                return false;
            }
            afterData = seenData;
        }
    }
    if (!ended || compressed.empty()) return false;
    const size_t stride = width * channels + 1;
    std::vector<uint8_t> rows(stride * height);
    uLongf output = rows.size();
    uLong input = compressed.size();
    if (uncompress2(rows.data(), &output, compressed.data(), &input) != Z_OK ||
        output != rows.size() || input != compressed.size()) return false;

    for (unsigned y = 0; y < height; ++y) {
        uint8_t* row = rows.data() + y * stride + 1;
        const uint8_t* previous = y ? row - stride : nullptr;
        unsigned filter = row[-1];
        if (filter > 4) return false;
        if (!filter) continue;
        for (size_t x = 0; x < stride - 1; ++x) {
            int left = x >= channels ? row[x - channels] : 0;
            int up = previous ? previous[x] : 0;
            int corner = previous && x >= channels ? previous[x - channels] : 0;
            switch (filter) {
                case 1: row[x] += left; break;
                case 2: row[x] += up; break;
                case 3: row[x] += (left + up) / 2; break;
                case 4: row[x] += paeth(left, up, corner); break;
            }
        }
    }
    pixels.resize(size_t(width) * height);
    for (unsigned y = 0; y < height; ++y) {
        const uint8_t* p = rows.data() + y * stride + 1;
        uint32_t* dst = pixels.data() + y * width;
        for (unsigned x = 0; x < width; ++x, p += channels) {
            uint32_t r = p[0], g = channels == 1 ? r : p[1], b = channels == 1 ? r : p[2];
            uint32_t a = channels == 4 ? p[3] : 255;
            dst[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    w = width;
    h = height;
    return true;
}

bool decodeRawPNGFile(const std::string& path, Pixels& pixels, int& w, int& h) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    auto size = file.tellg();
    if (size <= 0 || !file.seekg(0)) return false;
    std::vector<uint8_t> bytes(size);
    return file.read(reinterpret_cast<char*>(bytes.data()), size) &&
           decodeRawPNG(bytes.data(), bytes.size(), pixels, w, h);
}

bool decodePNGData(const std::string& path, Pixels* pixels, int& w, int& h) {
    if (pixels && decodeRawPNGFile(path, *pixels, w, h)) return true;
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
    return decodePNG(path, pixels, w, h);
}
}
