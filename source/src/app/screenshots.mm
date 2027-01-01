#include "screenshots.h"
#include "metal.h"
#import <ImageIO/ImageIO.h>
#include <TargetConditionals.h>
#include <stdexcept>

bool drawGame(id<MTLCommandBuffer> command, id<MTLRenderPipelineState> pipeline,
              id<MTLTexture> source, id<MTLTexture> target, MTLViewport viewport) {
    auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
    auto color = pass.colorAttachments[0];
    color.texture = target;
    color.loadAction = MTLLoadActionClear;
    color.clearColor = MTLClearColorMake(0, 0, 0, 1);
    color.storeAction = MTLStoreActionStore;
    auto encoder = [command renderCommandEncoderWithDescriptor:pass];
    if (!encoder) return false;
    [encoder setViewport:viewport];
    [encoder setRenderPipelineState:pipeline];
    [encoder setFragmentTexture:source atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    [encoder endEncoding];
    return true;
}

namespace {
constexpr int width = sf2hd::HD_W, height = sf2hd::HD_H;
constexpr size_t stride = width * 4, bytes = stride * height;

id<MTLBuffer> readMetal(id<MTLCommandQueue> queue, id<MTLRenderPipelineState> pipeline,
                        __strong id<MTLTexture>& source, __strong id<MTLTexture>& target,
                        __strong id<MTLBuffer>& buffer, const game::Picture& picture) {
    auto device = pipeline.device;
    if (!source || source.width != NSUInteger(picture.width) || source.height != NSUInteger(picture.height)) {
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:picture.width height:picture.height mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
#if TARGET_OS_OSX
        if (![device supportsFamily:MTLGPUFamilyApple1]) desc.storageMode = MTLStorageModeManaged;
#endif
        desc.usage = MTLTextureUsageShaderRead;
        source = [device newTextureWithDescriptor:desc];
    }
    if (!target) {
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:width height:height mipmapped:NO];
        desc.storageMode = MTLStorageModePrivate;
        desc.usage = MTLTextureUsageRenderTarget;
        target = [device newTextureWithDescriptor:desc];
    }
    if (!buffer) buffer = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    auto command = [queue commandBuffer];
    if (!source || !target || !buffer || !command)
        throw std::runtime_error("Cannot allocate Metal screenshot resources");
    [source replaceRegion:MTLRegionMake2D(0, 0, picture.width, picture.height) mipmapLevel:0
        withBytes:picture.pixels.data() bytesPerRow:picture.width * 4];
    if (!drawGame(command, pipeline, source, target, {0, 0, width, height, 0, 1}))
        throw std::runtime_error("Cannot encode Metal screenshot");
    auto blit = [command blitCommandEncoder];
    if (!blit) throw std::runtime_error("Cannot create screenshot readback encoder");
    [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
        sourceSize:MTLSizeMake(width, height, 1) toBuffer:buffer destinationOffset:0
        destinationBytesPerRow:stride destinationBytesPerImage:bytes];
    [blit endEncoding];
    [command commit];
    [command waitUntilCompleted];
    if (command.status != MTLCommandBufferStatusCompleted)
        throw std::runtime_error(command.error.localizedDescription.UTF8String ?: "Metal screenshot failed");
    return buffer;
}

NSData* encodePNG(const void* pixels) {
    auto provider = CGDataProviderCreateWithData(nullptr, pixels, bytes, nullptr);
    auto color = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    auto image = CGImageCreate(width, height, 8, 32, stride, color,
        kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst, provider, nullptr, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(color);
    if (!image) throw std::runtime_error("Cannot create screenshot image");
    auto data = [NSMutableData data];
    auto destination = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data, CFSTR("public.png"), 1, nullptr);
    if (destination) CGImageDestinationAddImage(destination, image, nullptr);
    bool ok = destination && CGImageDestinationFinalize(destination);
    if (destination) CFRelease(destination);
    CGImageRelease(image);
    if (!ok) throw std::runtime_error("Cannot encode screenshot PNG");
    return data;
}

NSData* fallbackPNG(const game::Picture& picture) {
    if (picture.width == width) return encodePNG(picture.pixels.data());
    game::Pixels expanded(width * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            expanded[y * width + x] = picture.pixels[y / game::scale * game::width + x / game::scale];
    return encodePNG(expanded.data());
}

NSString* writePNG(NSData* data, NSString* directory, NSDate* time, int frame) {
    NSError* error = nil;
    if (![NSFileManager.defaultManager createDirectoryAtPath:directory withIntermediateDirectories:YES
        attributes:nil error:&error])
        throw std::runtime_error(error.localizedDescription.UTF8String);
    auto formatter = [NSDateFormatter new];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyyyMMdd-HHmmss";
    auto stem = [formatter stringFromDate:time];
    if (frame) stem = [stem stringByAppendingFormat:@"-frame%d", frame];
    for (unsigned i = 0; ; ++i) {
        auto name = i ? [stem stringByAppendingFormat:@"-%u.png", i] : [stem stringByAppendingString:@".png"];
        auto path = [directory stringByAppendingPathComponent:name];
        if ([data writeToFile:path options:NSDataWritingWithoutOverwriting error:&error]) return path;
        if (![error.domain isEqualToString:NSCocoaErrorDomain] || error.code != NSFileWriteFileExistsError)
            throw std::runtime_error(error.localizedDescription.UTF8String);
    }
}
}

Screenshots::Screenshots(id<MTLRenderPipelineState> state, id<MTLCommandQueue> queue,
                         NSString* path, void (^callback)(bool))
    : pipeline(state), commands(queue ?: [state.device newCommandQueue]), directory(path), notify(callback) {}

void Screenshots::save(std::shared_ptr<const game::Picture> picture, int frame) {
    auto time = [NSDate date];
    auto status = notify;
    dispatch_async(worker, ^{
        @autoreleasepool {
            bool ok = false;
            try {
                NSData* data;
                if (picture->texture) {
                    auto pixels = render::readback(picture->texture);
                    data = encodePNG(pixels.data());
                } else if (pipeline) {
                    __attribute__((objc_precise_lifetime)) id<MTLBuffer> buffer =
                        readMetal(commands, pipeline, cachedSource, cachedTarget, cachedBuffer, *picture);
                    data = encodePNG(buffer.contents);
                } else {
                    fprintf(stderr, "Screenshot: AppKit fallback (not Metal output)\n");
                    data = fallbackPNG(*picture);
                }
                auto path = writePNG(data, directory, time, frame);
                fprintf(stderr, "Screenshot saved: %s\n", path.fileSystemRepresentation);
                ok = true;
            } catch (const std::exception& error) {
                fprintf(stderr, "Screenshot failed (%s): %s\n", directory.fileSystemRepresentation, error.what());
            }
            dispatch_async(dispatch_get_main_queue(), ^{ status(ok); });
        }
    });
}

void Screenshots::finish() {
    dispatch_sync(worker, ^{});
}
