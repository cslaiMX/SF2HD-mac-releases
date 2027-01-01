#include <CoreGraphics/CoreGraphics.h>
#include <CoreFoundation/CoreFoundation.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

void roundedRect(CGContextRef context, double x, double y, double width, double height, double radius) {
    CGContextBeginPath(context);
    CGContextMoveToPoint(context, x + radius, y);
    CGContextAddLineToPoint(context, x + width - radius, y);
    CGContextAddArc(context, x + width - radius, y + radius, radius, -M_PI_2, 0, 0);
    CGContextAddLineToPoint(context, x + width, y + height - radius);
    CGContextAddArc(context, x + width - radius, y + height - radius, radius, 0, M_PI_2, 0);
    CGContextAddLineToPoint(context, x + radius, y + height);
    CGContextAddArc(context, x + radius, y + height - radius, radius, M_PI_2, M_PI, 0);
    CGContextAddLineToPoint(context, x, y + radius);
    CGContextAddArc(context, x + radius, y + radius, radius, M_PI, 3 * M_PI_2, 0);
    CGContextClosePath(context);
}

bool writePNG(CGImageRef image, const std::filesystem::path& path) {
    const std::string text = path.string();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr,
        reinterpret_cast<const UInt8*>(text.data()), text.size(), false);
    if (!url) return false;
    CGImageDestinationRef destination = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
    CFRelease(url);
    if (!destination) return false;
    CGImageDestinationAddImage(destination, image, nullptr);
    const bool ok = CGImageDestinationFinalize(destination);
    CFRelease(destination);
    return ok;
}

CGImageRef readImage(const std::string& path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr,
        reinterpret_cast<const UInt8*>(path.data()), path.size(), false);
    CGImageSourceRef source = url ? CGImageSourceCreateWithURL(url, nullptr) : nullptr;
    if (url) CFRelease(url);
    CGImageRef image = nullptr;
    if (source) {
        const auto type = CGImageSourceGetType(source);
        if (type && CFEqual(type, CFSTR("public.png"))) {
            image = CGImageSourceCreateImageAtIndex(source, 0, nullptr);
        }
        CFRelease(source);
    }
    if (!image) {
        std::cerr << "cannot read PNG: " << path << '\n';
        return nullptr;
    }
    const auto width = CGImageGetWidth(image);
    const auto height = CGImageGetHeight(image);
    if (width == height && width >= 1024) return image;
    std::cerr << path << ": " << width << 'x' << height
              << (width != height ? " is not square" : " is smaller than 1024x1024") << '\n';
    CGImageRelease(image);
    return nullptr;
}

void drawOrb(CGContextRef context, CGColorSpaceRef space, double s, bool fullBleed) {
    // Dark rounded foundation, with a subtle blue vertical gradient.
    CGContextSaveGState(context);
    if (!fullBleed) {
        roundedRect(context, 0, 0, s, s, s * 0.22);
        CGContextClip(context);
    }
    const CGFloat background[] = {0.012, 0.025, 0.075, 1, 0.025, 0.12, 0.28, 1};
    CGGradientRef gradient = CGGradientCreateWithColorComponents(space, background, nullptr, 2);
    CGContextDrawLinearGradient(context, gradient, CGPointMake(0, s), CGPointMake(0, 0), 0);
    CGGradientRelease(gradient);

    // Blue energy orb.  All pixels are generated here; no game or HD asset is read.
    const CGFloat orbColors[] = {
        0.92, 0.98, 1.00, 1.00,
        0.20, 0.78, 1.00, 1.00,
        0.015, 0.20, 0.78, 0.96,
        0.005, 0.025, 0.12, 0.00
    };
    const CGFloat locations[] = {0.0, 0.24, 0.72, 1.0};
    CGGradientRef orb = CGGradientCreateWithColorComponents(space, orbColors, locations, 4);
    const CGPoint center = CGPointMake(s * 0.51, s * 0.49);
    CGContextDrawRadialGradient(context, orb, center, 0, center, s * 0.37, 0);
    CGGradientRelease(orb);
    CGContextRestoreGState(context);

    // Energy rings and a small specular arc make the icon readable at 16 px.
    CGContextSaveGState(context);
    if (!fullBleed) {
        roundedRect(context, 0, 0, s, s, s * 0.22);
        CGContextClip(context);
    }
    CGContextSetLineWidth(context, std::max(1.0, s * 0.025));
    CGContextSetRGBStrokeColor(context, 0.20, 0.78, 1.0, 0.82);
    CGContextBeginPath(context);
    CGContextAddArc(context, center.x, center.y, s * 0.31, 0.15, 5.65, 0);
    CGContextStrokePath(context);
    CGContextSetRGBStrokeColor(context, 0.65, 0.95, 1.0, 0.9);
    CGContextSetLineWidth(context, std::max(1.0, s * 0.018));
    CGContextBeginPath(context);
    CGContextAddArc(context, center.x, center.y, s * 0.23, 3.65, 5.25, 0);
    CGContextStrokePath(context);
    CGContextSetRGBFillColor(context, 0.85, 0.98, 1.0, 0.85);
    CGContextFillEllipseInRect(context, CGRectMake(s * 0.36, s * 0.60, s * 0.10, s * 0.07));
    CGContextRestoreGState(context);

}

bool drawIcon(const std::filesystem::path& path, int size, bool fullBleed, CGImageRef custom) {
    CGColorSpaceRef space = custom ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB)
                                   : CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(nullptr, size, size, 8, size * 4,
        space, fullBleed ? kCGImageAlphaNoneSkipLast : kCGImageAlphaPremultipliedLast);
    if (!context) {
        CGColorSpaceRelease(space);
        return false;
    }
    const double s = size;
    CGContextSetAllowsAntialiasing(context, true);
    CGContextSetAllowsFontSmoothing(context, true);

    if (custom) {
        const double inset = fullBleed ? 0 : s * 100 / 1024;
        const double side = s - 2 * inset;
        if (fullBleed) {
            CGContextSetRGBFillColor(context, 1, 1, 1, 1);
            CGContextFillRect(context, CGRectMake(0, 0, s, s));
        } else {
            roundedRect(context, inset, inset, side, side, s * 185 / 1024);
            CGContextClip(context);
        }
        CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
        CGContextDrawImage(context, CGRectMake(inset, inset, side, side), custom);
    } else {
        drawOrb(context, space, s, fullBleed);
    }
    CGColorSpaceRelease(space);
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);
    if (!image) return false;
    const bool ok = writePNG(image, path);
    CGImageRelease(image);
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    std::unique_ptr<CGImage, decltype(&CGImageRelease)> custom(nullptr, CGImageRelease);
    if (argc >= 2 && std::string(argv[1]) == "--image") {
        if (argc < 3) {
            std::cerr << "--image requires a PNG path\n";
            return 2;
        }
        custom.reset(readImage(argv[2]));
        if (!custom) return 1;
        argc -= 2;
        argv += 2;
    }
    if (argc != 2) {
        std::cerr << "usage: make_icon [--image <png>] <output.iconset>\n";
        return 2;
    }
    const std::filesystem::path root = argv[1];
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error) {
        std::cerr << "cannot create " << root << ": " << error.message() << '\n';
        return 1;
    }
    const std::pair<const char*, int> sizes[] = {
        {"icon_16x16.png", 16}, {"icon_16x16@2x.png", 32},
        {"icon_32x32.png", 32}, {"icon_32x32@2x.png", 64},
        {"icon_128x128.png", 128}, {"icon_128x128@2x.png", 256},
        {"icon_256x256.png", 256}, {"icon_256x256@2x.png", 512},
        {"icon_512x512.png", 512}, {"icon_512x512@2x.png", 1024},
        {"icon_1024x1024.png", 1024},
    };
    for (const auto& item : sizes) {
        if (!drawIcon(root / item.first, item.second, false, custom.get())) {
            std::cerr << "failed to draw " << item.first << '\n';
            return 1;
        }
    }
    std::cout << "generated " << sizeof(sizes) / sizeof(sizes[0]) << " icon sizes in " << root << '\n';
    return 0;
}
