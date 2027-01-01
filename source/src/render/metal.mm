#include "metal.h"
#include "compare.h"
#include "light_source.h"
#include <TargetConditionals.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>

namespace render {
namespace {
using Texture = id<MTLTexture>;
using Command = id<MTLCommandBuffer>;
using Pipeline = id<MTLRenderPipelineState>;
using Clock = std::chrono::steady_clock;
constexpr int width = sf2hd::HD_W, height = sf2hd::HD_H;
constexpr int maxInFlight = 3;
constexpr auto bgra = MTLPixelFormatBGRA8Unorm;
constexpr auto fp16 = MTLPixelFormatRGBA16Float;
constexpr auto fp32 = MTLPixelFormatRGBA32Float;

void require(bool ok, const std::string& operation, NSError* error = nil) {
    if (!ok) throw std::runtime_error(operation + ": " + (error.localizedDescription.UTF8String ?: "Metal resource unavailable"));
}

void finish(Command command) {
    [command commit];
    [command waitUntilCompleted];
    require(command.status == MTLCommandBufferStatusCompleted, command.label.UTF8String ?: "GPU", command.error);
}

Texture allocate(id<MTLDevice> device, int w, int h, MTLPixelFormat format, bool upload) {
    auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:w height:h mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    if (upload) {
        desc.storageMode = MTLStorageModeShared;
#if TARGET_OS_OSX
        if (![device supportsFamily:MTLGPUFamilyApple1]) desc.storageMode = MTLStorageModeManaged;
#endif
    } else {
        desc.storageMode = MTLStorageModePrivate;
        desc.usage |= MTLTextureUsageRenderTarget;
    }
    auto tex = [device newTextureWithDescriptor:desc];
    require(tex != nil, "Texture " + std::to_string(w) + "x" + std::to_string(h));
    return tex;
}

void upload(Texture texture, const void* data, int stride) {
    [texture replaceRegion:MTLRegionMake2D(0,0,texture.width,texture.height)
               mipmapLevel:0 withBytes:data bytesPerRow:stride];
}

void uploadRows(Texture texture, const uint32_t* pixels, int y0, int y1) {
    [texture replaceRegion:MTLRegionMake2D(0,y0,width,y1-y0)
               mipmapLevel:0 withBytes:pixels+size_t(y0)*width bytesPerRow:width*4];
}

struct Pipelines {
    id<MTLCommandQueue> queue;
    id<MTLLibrary> library, guileLibrary, bisonLibrary, particlesLibrary;
    id<MTLFunction> vertex, guileVertex, bisonVertex, fxVertex, fxCompVertex;
    Pipeline axis, blur, hud, solSrc, solVis, solRays;
    Pipeline guileSunvis, guileGlint, guileGlq, guileGlqh, guileGlqv, guileMain;
    Pipeline bisonCompose, bisonAxis, bisonBlurH, bisonBlurV, bisonMain;
    Pipeline fxAcc0, fxAcc1Rgb, fxAcc1Alpha, fxComp;
    id<MTLComputePipelineState> math, fxMath;
    std::mutex variantMutex;
    std::map<uint32_t, Pipeline> mirrorVariants, lightVariants;
    double ms = 0;

    static MTLFunctionConstantValues* makeConstants(const StageFeatures& f) {
        auto values = [MTLFunctionConstantValues new];
        bool flags[7] = {f.blanka, f.ken, f.honda, f.refl, f.dhCorrige, f.zone, f.sun};
        for (int i = 0; i < 7; ++i)
            [values setConstantValue:&flags[i] type:MTLDataTypeBool atIndex:i];
        return values;
    }

    Pipeline makePipelineFrom(id<MTLLibrary> lib, id<MTLFunction> vs, NSString* name, MTLPixelFormat format,
                              int attachments = 1, MTLFunctionConstantValues* constants = nil) {
        NSError* error = nil;
        auto fn = constants ? [lib newFunctionWithName:name constantValues:constants error:&error]
                            : [lib newFunctionWithName:name];
        require(fn != nil, name.UTF8String, error);
        auto desc = [MTLRenderPipelineDescriptor new];
        desc.label = name;
        desc.vertexFunction = vs;
        desc.fragmentFunction = fn;
        for (int i = 0; i < attachments; ++i) desc.colorAttachments[i].pixelFormat = format;
        NSError* failure = nil;
        auto state = [queue.device newRenderPipelineStateWithDescriptor:desc error:&failure];
        require(state != nil, name.UTF8String, failure);
        return state;
    }

    Pipeline makePipeline(NSString* name, MTLPixelFormat format, bool pair, MTLFunctionConstantValues* constants = nil) {
        return makePipelineFrom(library, vertex, name, format, pair ? 2 : 1, constants);
    }

    Pipeline mirrorFor(const StageFeatures& f) {
        uint32_t key = (uint32_t(f.blanka) << 0) | (uint32_t(f.zone) << 1);
        std::lock_guard lock(variantMutex);
        auto& slot = mirrorVariants[key];
        if (!slot) slot = makePipeline(@"mirrorPass", fp16, true, makeConstants(f));
        return slot;
    }

    Pipeline lightFor(const StageFeatures& f) {
        uint32_t key = f.key();
        std::lock_guard lock(variantMutex);
        auto& slot = lightVariants[key];
        if (!slot) slot = makePipeline(@"lightPass", bgra, false, makeConstants(f));
        return slot;
    }

    Pipelines(id<MTLDevice> device, id<MTLCommandQueue> sharedQueue) : queue(sharedQueue) {
        auto start = Clock::now();
        require(queue != nil, "Command queue");
        NSError* error = nil;
        auto options = [MTLCompileOptions new];
        // Strict maths is up to five times slower on older AMD GPUs and changes most pixels by at most one level.
        options.fastMathEnabled = YES;
        library = [device newLibraryWithSource:[NSString stringWithUTF8String:lightSource]
                                       options:options error:&error];
        require(library != nil, "light.metal", error);
        vertex = [library newFunctionWithName:@"fullscreen"];
        require(vertex != nil, "fullscreen");
        axis = makePipeline(@"axisPass", fp16, false);
        blur = makePipeline(@"blurPass", fp16, true);
        hud = makePipeline(@"hudPass", bgra, false);
        solSrc = makePipeline(@"solSrcPass", fp16, false);
        solVis = makePipeline(@"solVisPass", fp16, false);
        solRays = makePipeline(@"solRaysPass", fp16, false);

        guileLibrary = [device newLibraryWithSource:[NSString stringWithUTF8String:guileSource]
                                            options:options error:&error];
        require(guileLibrary != nil, "guile.metal", error);
        guileVertex = [guileLibrary newFunctionWithName:@"fullscreen"];
        require(guileVertex != nil, "guile fullscreen");
        guileSunvis = makePipelineFrom(guileLibrary, guileVertex, @"sunvisPass", fp16);
        guileGlint = makePipelineFrom(guileLibrary, guileVertex, @"glintPass", fp16);
        guileGlq = makePipelineFrom(guileLibrary, guileVertex, @"glqPass", fp16);
        guileGlqh = makePipelineFrom(guileLibrary, guileVertex, @"glqhPass", fp16);
        guileGlqv = makePipelineFrom(guileLibrary, guileVertex, @"glqvPass", fp16);
        guileMain = makePipelineFrom(guileLibrary, guileVertex, @"guileMainPass", bgra);

        bisonLibrary = [device newLibraryWithSource:[NSString stringWithUTF8String:bisonSource]
                                            options:options error:&error];
        require(bisonLibrary != nil, "bison.metal", error);
        bisonVertex = [bisonLibrary newFunctionWithName:@"fullscreen"];
        require(bisonVertex != nil, "bison fullscreen");
        bisonCompose = makePipelineFrom(bisonLibrary, bisonVertex, @"composePass", fp16, 3);
        bisonAxis = makePipelineFrom(bisonLibrary, bisonVertex, @"axisPass", fp16, 1);
        bisonBlurH = makePipelineFrom(bisonLibrary, bisonVertex, @"cascadaHPass", fp16, 3);
        bisonBlurV = makePipelineFrom(bisonLibrary, bisonVertex, @"cascadaVPass", fp16, 3);
        bisonMain = makePipelineFrom(bisonLibrary, bisonVertex, @"bisonMainPass", bgra, 1);

        particlesLibrary = [device newLibraryWithSource:[NSString stringWithUTF8String:particlesSource]
                                                options:options error:&error];
        require(particlesLibrary != nil, "particles.metal", error);
        fxVertex = [particlesLibrary newFunctionWithName:@"fx_vs"];
        require(fxVertex != nil, "fx_vs");
        fxCompVertex = [particlesLibrary newFunctionWithName:@"fx_comp_vs"];
        require(fxCompVertex != nil, "fx_comp_vs");
        auto makeFxAdd = [&](NSString* name, MTLColorWriteMask mask) {
            auto fn = [particlesLibrary newFunctionWithName:name];
            require(fn != nil, name.UTF8String);
            auto desc = [MTLRenderPipelineDescriptor new];
            desc.label = name;
            desc.vertexFunction = fxVertex;
            desc.fragmentFunction = fn;
            auto att = desc.colorAttachments[0];
            att.pixelFormat = fp16;
            att.blendingEnabled = YES;
            att.rgbBlendOperation = MTLBlendOperationAdd;
            att.alphaBlendOperation = MTLBlendOperationAdd;
            att.sourceRGBBlendFactor = MTLBlendFactorOne;
            att.destinationRGBBlendFactor = MTLBlendFactorOne;
            att.sourceAlphaBlendFactor = MTLBlendFactorOne;
            att.destinationAlphaBlendFactor = MTLBlendFactorOne;
            att.writeMask = mask;
            NSError* failure = nil;
            auto state = [queue.device newRenderPipelineStateWithDescriptor:desc error:&failure];
            require(state != nil, name.UTF8String, failure);
            return state;
        };
        fxAcc0 = makeFxAdd(@"fx_ps", MTLColorWriteMaskAll);
        fxAcc1Rgb = makeFxAdd(@"fx_ps", MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue);
        fxAcc1Alpha = makeFxAdd(@"fxb_ps", MTLColorWriteMaskAlpha);
        fxComp = makePipelineFrom(particlesLibrary, fxCompVertex, @"comp_ps", bgra, 1);

        auto mathFn = [library newFunctionWithName:@"checkMath"];
        require(mathFn != nil, "checkMath");
        math = [device newComputePipelineStateWithFunction:mathFn error:&error];
        require(math != nil, "checkMath", error);
        auto fxMathFn = [particlesLibrary newFunctionWithName:@"checkFxMath"];
        require(fxMathFn != nil, "checkFxMath");
        fxMath = [device newComputePipelineStateWithFunction:fxMathFn error:&error];
        require(fxMath != nil, "checkFxMath", error);
        ms = std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
};

struct ReadbackCache {
    std::mutex mutex;
    id<MTLBuffer> buffer;
    size_t size = 0;
};

struct Metrics {
    mutable std::mutex mutex;
    std::condition_variable idle;
    std::map<std::string,std::vector<double>> passes;
    std::string error;
    size_t peak = 0;
    int inFlight = 0;
    Timing timing = Timing::Off;

    void recordTime(const char* name, double ms) {
        std::lock_guard lock(mutex);
        auto& v = passes[name];
        if (v.empty()) v.reserve(2048);
        v.push_back(ms);
    }
    void recordError(NSString* label, NSError* err) {
        std::lock_guard lock(mutex);
        if (error.empty()) {
            std::string op = label ? label.UTF8String : "GPU";
            error = op + ": " + (err.localizedDescription.UTF8String ?: "Metal command failed");
        }
    }
    void checkError() {
        std::lock_guard lock(mutex);
        if (!error.empty()) {
            auto msg = std::move(error);
            error.clear();
            throw std::runtime_error(msg);
        }
    }
    void beginFlight() {
        std::lock_guard lock(mutex);
        ++inFlight;
    }
    void endFlight() {
        std::lock_guard lock(mutex);
        if (--inFlight == 0) idle.notify_all();
    }
    void waitAll() {
        std::unique_lock lock(mutex);
        idle.wait(lock, [&] { return inFlight == 0; });
    }
};

struct FlightState {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    std::string error;
    void complete(NSString* label, NSError* err, bool failed) {
        std::lock_guard lock(mutex);
        if (failed) {
            std::string op = label ? label.UTF8String : "GPU";
            error = op + ": " + (err.localizedDescription.UTF8String ?: "Metal command failed");
        }
        done = true;
        cv.notify_all();
    }
    void wait() {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return done; });
        if (!error.empty()) throw std::runtime_error(error);
    }
};

struct Image {
    Texture texture;
    id<MTLCommandQueue> queue;
    std::shared_ptr<FlightState> flight;
    std::shared_ptr<ReadbackCache> readback;
};

struct Constants {
    float c[96][4]{};
    explicit Constants(const Sf2hdGpuLight& g) {
        std::memcpy(c, g.c, sizeof(g.c));
        std::memcpy(c[10], g.lights, sizeof(g.lights));
        std::memcpy(c[26], g.top, sizeof(g.top));
        std::memcpy(c[30], g.extra, sizeof(g.extra));
        std::memcpy(c[46], g.zone, sizeof(g.zone));
        std::memcpy(c[56], g.refl, sizeof(g.refl));
        std::memcpy(c[64], g.sun, sizeof(g.sun));
        std::memcpy(c[70], g.lcol, sizeof(g.lcol));
        std::memcpy(c[86], g.rays, sizeof(g.rays));
    }
};
static_assert(sizeof(Constants) == 1536);

struct Pair { Texture stage, actors; };

struct UploadSlot {
    Texture fg, aux, behind, hud, rows;
    std::array<unsigned char, height> hudDirty{};
    bool hudReady = false;
};

struct FxInstance {
    float rect[4];
    float a[4];
    float b[4];
    float c[4];
};
static_assert(sizeof(FxInstance) == 64);

struct FxCompUniforms {
    float par[4];
    float map[4];
    float dip[4][4];
    float rect[4];
};
static_assert(sizeof(FxCompUniforms) == 112);

constexpr int maxFxInstances = sf2hd::fx::MAX_QUADS * 3;

struct FxRenderer {
    Texture acc0, acc1, litCopy, dummyTex;
    id<MTLBuffer> instances[maxInFlight];

    explicit FxRenderer(id<MTLDevice> device) {
        acc0 = allocate(device, width, height, fp16, false);
        acc1 = allocate(device, width, height, fp16, false);
        litCopy = allocate(device, width, height, bgra, false);
        dummyTex = allocate(device, 1, 1, bgra, true);
        uint32_t zero = 0;
        upload(dummyTex, &zero, 4);
        for (auto& buf : instances) {
            buf = [device newBufferWithLength:sizeof(FxInstance) * maxFxInstances
                                      options:MTLResourceStorageModeShared];
            require(buf != nil, "FX instance buffer");
        }
    }

    void encode(const Pipelines& pipes, const Sf2hdGpuLight& g, int slotIdx,
                Texture lit, Texture aux, Texture rows, Texture map,
                float mapW, float mapH, float mapZ, float floorY,
                bool splitPasses, Command singleCommand, std::vector<Command>& splitCommands) const {
        if (g.fx_n <= 0 && g.fx_ndips <= 0) return;
        const int mode = (rows && map) ? int(g.fx_par[3] + 0.5f) : 0;
        const float gain = g.fx_par[0];
        const float reflFactor = g.fx_par[1];
        auto* dst = static_cast<FxInstance*>(instances[slotIdx].contents);
        int cnt[3] = {0, 0, 0};
        int total = 0;
        float bx0 = float(width), by0 = float(height), bx1 = 0.f, by1 = 0.f;
        auto grow = [&](float a, float b, float c, float d) {
            bx0 = std::min(bx0, a); by0 = std::min(by0, b);
            bx1 = std::max(bx1, c); by1 = std::max(by1, d);
        };
        auto put = [&](float x1, float y1, float x0, float y0, float r, float I, float pl,
                       float hq, float cr, float cg, float cb, float w, float R, float expandY) {
            if (total >= maxFxInstances) return false;
            float ax = std::min(x0, x1) - R, bx = std::max(x0, x1) + R;
            float ay = std::min(y0, y1) - R, by = std::max(y0, y1) + R;
            if (bx <= 0.f || ax >= float(width) || by <= 0.f || ay >= float(height)) return false;
            ax = std::max(0.f, ax); bx = std::min(float(width), bx);
            ay = std::max(0.f, ay); by = std::min(float(height), by);
            dst[total++] = {{ax, ay, bx, by}, {x1, y1, x0, y0}, {r, I, pl, hq}, {cr, cg, cb, w}};
            grow(ax, ay - expandY, bx, by + expandY);
            return true;
        };
        for (int pass = 0; pass < 3; ++pass) {
            if (pass == 1 && !mode) continue;
            for (int i = 0; i < g.fx_n; ++i) {
                const float* q = g.fx_quads + i * 13;
                float I = q[5] * gain;
                float r = q[4] < 0.6f ? 0.6f : q[4];
                if (I <= 0.004f) continue;
                const bool estela = q[10] >= 9.5f;
                if (estela && pass) continue;
                if (estela) {
                    if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 2.7f + 3.0f, 0.f))
                        ++cnt[0];
                } else if (pass == 0) {
                    if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 8.28f + 3.0f, 0.f))
                        ++cnt[0];
                } else if (pass == 1) {
                    float s = q[9], d = s - 0.5f * (q[1] + q[3]);
                    if (d < 0.f) d = 0.f;
                    float Ir = I * std::exp(-d / 150.f) * reflFactor;
                    if (Ir < 0.01f) continue;
                    if (put(q[0], 2.f * s - q[1], q[2], 2.f * s - q[3], r, Ir, q[10], q[12], q[6], q[7], q[8], q[11], r * 8.28f + 3.0f, 9.f))
                        ++cnt[1];
                } else if (q[11] > 0.f) {
                    if (put(q[0], q[1], q[2], q[3], r, I, q[10], q[12], q[6], q[7], q[8], q[11], r * 1.7f + 2.0f, 0.f))
                        ++cnt[2];
                }
            }
        }
        const int ndips = std::min(g.fx_ndips, 4);
        for (int k = 0; k < ndips; ++k) {
            float R = 2.5f * std::max(1.f, g.fx_dips[k][3]);
            grow(g.fx_dips[k][0] - R, g.fx_dips[k][1] - R, g.fx_dips[k][0] + R, g.fx_dips[k][1] + R);
        }
        int ix0 = std::clamp(int(std::floor(bx0)), 0, width);
        int iy0 = std::clamp(int(std::floor(by0)), 0, height);
        int ix1 = std::clamp(int(std::ceil(bx1)), 0, width);
        int iy1 = std::clamp(int(std::ceil(by1)), 0, height);
        if ((total == 0 && ndips == 0) || ix0 >= ix1 || iy0 >= iy1) return;

        auto nextCmd = [&](NSString* label) {
            Command command = splitPasses ? [pipes.queue commandBuffer] : singleCommand;
            require(command != nil, label.UTF8String);
            if (splitPasses) command.label = label;
            return command;
        };

        if (cnt[0] > 0) {
            Command command = nextCmd(@"fx_acc0");
            auto desc = [MTLRenderPassDescriptor renderPassDescriptor];
            auto att = desc.colorAttachments[0];
            att.texture = acc0;
            att.loadAction = MTLLoadActionClear;
            att.clearColor = MTLClearColorMake(0, 0, 0, 0);
            att.storeAction = MTLStoreActionStore;
            auto enc = [command renderCommandEncoderWithDescriptor:desc];
            require(enc != nil, "fx_acc0");
            enc.label = @"fx_acc0";
            [enc setRenderPipelineState:pipes.fxAcc0];
            [enc setVertexBuffer:instances[slotIdx] offset:0 atIndex:0];
            [enc setFragmentTexture:aux atIndex:0];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4
                  instanceCount:NSUInteger(cnt[0]) baseInstance:0];
            [enc endEncoding];
            if (splitPasses) splitCommands.push_back(command);
        }

        if (cnt[1] > 0 || cnt[2] > 0) {
            Command command = nextCmd(@"fx_acc1");
            auto desc = [MTLRenderPassDescriptor renderPassDescriptor];
            auto att = desc.colorAttachments[0];
            att.texture = acc1;
            att.loadAction = MTLLoadActionClear;
            att.clearColor = MTLClearColorMake(0, 0, 0, 0);
            att.storeAction = MTLStoreActionStore;
            auto enc = [command renderCommandEncoderWithDescriptor:desc];
            require(enc != nil, "fx_acc1");
            enc.label = @"fx_acc1";
            [enc setVertexBuffer:instances[slotIdx] offset:0 atIndex:0];
            if (cnt[1] > 0) {
                [enc setRenderPipelineState:pipes.fxAcc1Rgb];
                [enc setFragmentTexture:aux atIndex:0];
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4
                      instanceCount:NSUInteger(cnt[1]) baseInstance:NSUInteger(cnt[0])];
            }
            if (cnt[2] > 0) {
                [enc setRenderPipelineState:pipes.fxAcc1Alpha];
                [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4
                      instanceCount:NSUInteger(cnt[2]) baseInstance:NSUInteger(cnt[0] + cnt[1])];
            }
            [enc endEncoding];
            if (splitPasses) splitCommands.push_back(command);
        }

        {
            Command command = nextCmd(@"fx_blit");
            auto blit = [command blitCommandEncoder];
            require(blit != nil, "fx_blit");
            blit.label = @"fx_blit";
            [blit copyFromTexture:lit sourceSlice:0 sourceLevel:0
                     sourceOrigin:MTLOriginMake(NSUInteger(ix0), NSUInteger(iy0), 0)
                       sourceSize:MTLSizeMake(NSUInteger(ix1 - ix0), NSUInteger(iy1 - iy0), 1)
                        toTexture:litCopy destinationSlice:0 destinationLevel:0
                destinationOrigin:MTLOriginMake(NSUInteger(ix0), NSUInteger(iy0), 0)];
            [blit endEncoding];
            if (splitPasses) splitCommands.push_back(command);
        }

        {
            FxCompUniforms u{};
            const int activeMode = cnt[1] > 0 ? mode : 0;
            const int flags = (cnt[0] > 0 ? 1 : 0) | (cnt[1] > 0 ? 2 : 0) | (cnt[2] > 0 ? 4 : 0);
            u.par[0] = floorY;
            u.par[1] = float(activeMode);
            u.par[2] = 1.0f;
            u.par[3] = float(ndips);
            u.map[0] = mapW;
            u.map[1] = mapH;
            u.map[2] = mapZ;
            u.map[3] = float(flags);
            for (int k = 0; k < 4; ++k) {
                float rad = g.fx_dips[k][3] > 1.f ? g.fx_dips[k][3] : 1.f;
                u.dip[k][0] = g.fx_dips[k][0];
                u.dip[k][1] = g.fx_dips[k][1];
                u.dip[k][2] = k < ndips ? g.fx_dips[k][2] : 0.f;
                u.dip[k][3] = 1.f / (rad * rad);
            }
            u.rect[0] = float(ix0);
            u.rect[1] = float(iy0);
            u.rect[2] = float(ix1);
            u.rect[3] = float(iy1);

            Command command = nextCmd(@"fx_comp");
            auto desc = [MTLRenderPassDescriptor renderPassDescriptor];
            auto att = desc.colorAttachments[0];
            att.texture = lit;
            att.loadAction = MTLLoadActionLoad;
            att.storeAction = MTLStoreActionStore;
            auto enc = [command renderCommandEncoderWithDescriptor:desc];
            require(enc != nil, "fx_comp");
            enc.label = @"fx_comp";
            [enc setRenderPipelineState:pipes.fxComp];
            [enc setScissorRect:{NSUInteger(ix0), NSUInteger(iy0), NSUInteger(ix1 - ix0), NSUInteger(iy1 - iy0)}];
            [enc setVertexBytes:&u length:sizeof(u) atIndex:0];
            [enc setFragmentBytes:&u length:sizeof(u) atIndex:0];
            [enc setFragmentTexture:litCopy atIndex:0];
            [enc setFragmentTexture:acc0 atIndex:1];
            [enc setFragmentTexture:acc1 atIndex:2];
            [enc setFragmentTexture:(rows ?: dummyTex) atIndex:3];
            [enc setFragmentTexture:(map ?: dummyTex) atIndex:4];
            [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            [enc endEncoding];
            if (splitPasses) splitCommands.push_back(command);
        }
    }
};

class Targets final : public Surface {
    std::shared_ptr<Pipelines> pipes;
    std::shared_ptr<Metrics> metrics;
    std::shared_ptr<ReadbackCache> readbackCache;
    Pipeline mirrorPipe, lightPipe;
    UploadSlot uploads[maxInFlight];
    unsigned nextUpload = 0;
    dispatch_semaphore_t inFlight = dispatch_semaphore_create(maxInFlight);
    Texture mask, ray, axis, lit;
    Texture sunMap, sunLut, sunSrc, sunVis, sunRays;
    Pair mirror, temp[2], levels[3];
    FxRenderer fx;
    std::vector<std::shared_ptr<Image>> outputs;
    bool high;
    bool hasRefl;
    bool hasSun;

    std::shared_ptr<Image> allocateOutput() {
        auto image = std::make_shared<Image>();
        image->queue = pipes->queue;
        image->texture = allocate(pipes->queue.device,width,height,bgra,false);
        image->readback = readbackCache;
        outputs.push_back(image);
        return image;
    }

    std::shared_ptr<Image> acquire() {
        for (auto& image : outputs) if (image.use_count() == 1) {
            image->flight.reset();
            return image;
        }
        return allocateOutput();
    }

    static Texture uploadMap(id<MTLDevice> device, const Mask& map) {
        if (map.width > 0 && map.height > 0 && !map.pixels.empty()) {
            auto tex = allocate(device,map.width,map.height,bgra,true);
            upload(tex,map.pixels.data(),map.width*4);
            return tex;
        }
        auto tex = allocate(device,1,1,bgra,true);
        uint32_t zero = 0;
        upload(tex,&zero,4);
        return tex;
    }

    static void uploadHud(UploadSlot& slot, const Frame& frame) {
        if (!slot.hudReady || !frame.hudRowsValid) {
            upload(slot.hud, frame.hud.data(), width * 4);
            if (frame.hudRowsValid) slot.hudDirty = frame.hudRows;
            else slot.hudDirty.fill(1);
            slot.hudReady = true;
            return;
        }
        int y = 0;
        while (y < height) {
            while (y < height && !slot.hudDirty[y] && !frame.hudRows[y]) ++y;
            if (y >= height) break;
            int y0 = y;
            while (y < height && (slot.hudDirty[y] || frame.hudRows[y])) ++y;
            uploadRows(slot.hud, frame.hud.data(), y0, y);
        }
        slot.hudDirty = frame.hudRows;
    }

public:
    Targets(std::shared_ptr<Pipelines> p, std::shared_ptr<Metrics> m, std::shared_ptr<ReadbackCache> rb,
            const StageMaps& maps, Level quality)
        : pipes(std::move(p)), metrics(std::move(m)), readbackCache(std::move(rb)),
          fx(pipes->queue.device), high(quality == Level::High), hasRefl(maps.features.refl), hasSun(maps.features.sun) {
        auto device = pipes->queue.device;
        lightPipe = pipes->lightFor(maps.features);
        const bool needMirror = high && hasRefl;
        if (needMirror) mirrorPipe = pipes->mirrorFor(maps.features);
        for (auto& slot : uploads) {
            slot.fg = allocate(device,width,height,bgra,true);
            slot.aux = allocate(device,width,height,bgra,true);
            slot.behind = hasRefl ? allocate(device,width,height,bgra,true) : uploadMap(device, {});
            slot.hud = allocate(device,width,height,bgra,true);
            slot.rows = allocate(device,256,1,fp32,true);
        }
        mask = uploadMap(device,maps.reflection);
        ray = uploadMap(device,maps.rays);
        if (hasSun) {
            sunMap = uploadMap(device, maps.sunMap);
            sunLut = uploadMap(device, maps.sunLut);
            sunSrc = allocate(device, width / 4, height / 4, fp16, false);
            sunRays = allocate(device, width / 4, height / 4, fp16, false);
            sunVis = allocate(device, 1, 1, fp16, false);
        }
        lit = allocate(device,width,height,bgra,false);
        axis = needMirror ? allocate(device,width,1,fp16,false) : allocate(device,1,1,fp16,false);
        auto pair = [&](int divisor) {
            return Pair{allocate(device,width/divisor,height/divisor,fp16,false),
                        allocate(device,width/divisor,height/divisor,fp16,false)};
        };
        if (needMirror) {
            mirror = pair(1);
            temp[0] = pair(2);
            temp[1] = pair(4);
            for (int i = 0; i < 3; ++i) levels[i] = pair(i == 0 ? 2 : 4);
        } else {
            // All declared texture slots must be bound, even on a branch that skips the mirror.
            auto placeholder = allocate(device,1,1,fp16,false);
            mirror = {placeholder,placeholder};
            for (auto& pair : levels) pair = mirror;
        }
        // Keep enough output textures for 3 in-flight frames plus 1 currently displayed.
        for (int i = 0; i < maxInFlight + 1; ++i) allocateOutput();
        std::lock_guard lock(metrics->mutex);
        metrics->peak = std::max(metrics->peak, size_t(device.currentAllocatedSize));
    }

    ~Targets() override {
        // Drain all in-flight command buffers and restore initial semaphore count before release.
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_signal(inFlight);
    }

    std::shared_ptr<void> draw(const Frame& frame, const game::Pixels& world) override {
        @autoreleasepool {
            metrics->checkError();
            dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
            bool committed = false;
            struct Guard {
                dispatch_semaphore_t sema;
                bool& committed;
                ~Guard() { if (!committed) dispatch_semaphore_signal(sema); }
            } guard{inFlight, committed};

            const int slotIdx = int(nextUpload);
            auto& slot = uploads[slotIdx];
            nextUpload = (nextUpload + 1) % maxInFlight;
            auto image = acquire();

            upload(slot.fg,world.data(),width*4);
            upload(slot.aux,frame.aux.data(),width*4);
            if (hasRefl && frame.gpu.refl_on) upload(slot.behind,frame.behind.data(),width*4);
            uploadHud(slot, frame);
            upload(slot.rows,frame.gpu.rows,256*16);
            Constants constants(frame.gpu);

            const bool splitPasses = metrics->timing == Timing::Passes;
            std::vector<Command> splitCommands;
            Command singleCommand = nil;
            if (!splitPasses) {
                singleCommand = [pipes->queue commandBuffer];
                require(singleCommand != nil, "frame");
                singleCommand.label = @"frame";
            }

            auto pass = [&](NSString* name, Pipeline pipeline, Texture first, Texture second,
                            int startRow, std::initializer_list<Texture> inputs, int offset = 0) {
                Command command = splitPasses ? [pipes->queue commandBuffer] : singleCommand;
                require(command != nil, name.UTF8String);
                if (splitPasses) command.label = name;
                auto descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
                const bool needClear = startRow > 0;
                for (int i = 0; i < (second ? 2 : 1); ++i) {
                    auto attachment = descriptor.colorAttachments[i];
                    attachment.texture = i ? second : first;
                    attachment.loadAction = needClear ? MTLLoadActionClear : MTLLoadActionDontCare;
                    if (needClear) attachment.clearColor = MTLClearColorMake(0,0,0,0);
                    attachment.storeAction = MTLStoreActionStore;
                }
                auto encoder = [command renderCommandEncoderWithDescriptor:descriptor];
                require(encoder != nil, name.UTF8String);
                encoder.label = name;
                [encoder setRenderPipelineState:pipeline];
                [encoder setFragmentBytes:&constants length:sizeof(constants) atIndex:0];
                for (auto input : inputs) [encoder setFragmentTexture:input atIndex:offset++];
                if (startRow > 0) [encoder setScissorRect:{0,NSUInteger(startRow),first.width,first.height-startRow}];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [encoder endEncoding];
                if (splitPasses) splitCommands.push_back(command);
            };

            if (hasSun && frame.gpu.sun_on) {
                pass(@"solSrc", pipes->solSrc, sunSrc, nil, 0, {slot.aux, sunMap, sunLut});
                pass(@"solVis", pipes->solVis, sunVis, nil, 0, {slot.aux, sunMap});
                pass(@"solRays", pipes->solRays, sunRays, nil, 0, {sunLut, sunSrc});
            }
            if (high && hasRefl && frame.gpu.refl_on) {
                int start = std::clamp(int(frame.gpu.refl[0][1])-256,0,height-1);
                pass(@"axis",pipes->axis,axis,nil,0,{slot.aux},1);
                pass(@"mirror",mirrorPipe,mirror.stage,mirror.actors,start,{slot.fg,slot.aux,slot.behind,slot.rows,mask,axis});
                constexpr float sigma[][2] = {{0,0},{1.12f,8},{1.76f,22.4f},{2.56f,51.2f}};
                constexpr float step[] = {4,11,26};
                for (int i = 0; i < 3; ++i) {
                    int scale = i ? 4 : 2;
                    auto input = i ? levels[i-1] : mirror;
                    auto scratch = temp[i ? 1 : 0];
                    for (int direction = 0; direction < 2; ++direction) {
                        auto output = direction ? levels[i] : scratch;
                        auto& b = constants.c[54];
                        b[0] = float(1-direction);
                        b[1] = float(direction);
                        b[2] = direction ? step[i] : i == 2 ? 4 : 2;
                        b[3] = direction ? (i == 2 ? 4 : 5) : 1;
                        auto& params = constants.c[55];
                        params[0] = std::sqrt(square(sigma[i+1][direction])-square(sigma[i][direction]));
                        params[1] = float(input.stage.width)/width;
                        params[2] = float(scale);
                        auto name = [NSString stringWithFormat:@"blur%d_%c",i+1,direction ? 'v' : 'h'];
                        pass(name,pipes->blur,output.stage,output.actors,start/scale,{input.stage,input.actors},14);
                        input = output;
                    }
                }
            }
            pass(@"light",lightPipe,lit,nil,0,{slot.fg,slot.aux,slot.behind,slot.rows,mask,axis,mirror.stage,mirror.actors,
                hasSun ? sunMap : levels[0].stage, hasSun ? sunRays : levels[0].actors,
                hasSun ? sunVis : levels[1].stage, hasSun ? sunLut : levels[1].actors,
                hasSun ? sunSrc : levels[2].stage, levels[2].actors, ray});
            const bool fxRefl = high && hasRefl && frame.gpu.refl_on;
            fx.encode(*pipes, frame.gpu, slotIdx, lit, slot.aux,
                      fxRefl ? slot.rows : nil, fxRefl ? mask : nil,
                      fxRefl ? float(mask.width) : 0.f, fxRefl ? float(mask.height) : 0.f,
                      fxRefl ? frame.gpu.refl[0][2] : 0.f, fxRefl ? frame.gpu.refl[0][1] : 0.f,
                      splitPasses, singleCommand, splitCommands);
            pass(@"hud",pipes->hud,image->texture,nil,0,{lit,slot.hud});

            if (splitPasses) {
                for (auto command : splitCommands) [command commit];
                [splitCommands.back() waitUntilCompleted];
                for (auto command : splitCommands) {
                    require(command.status == MTLCommandBufferStatusCompleted, command.label.UTF8String, command.error);
                    if (command.GPUStartTime > 0 && command.GPUEndTime >= command.GPUStartTime)
                        metrics->recordTime(command.label.UTF8String, (command.GPUEndTime-command.GPUStartTime)*1000);
                }
                {
                    std::lock_guard lock(metrics->mutex);
                    metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
                }
                return image;
            }

            auto flight = std::make_shared<FlightState>();
            image->flight = flight;
            auto sema = inFlight;
            auto m = metrics;
            auto keepImage = image;
            m->beginFlight();
            [singleCommand addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                bool failed = cb.status != MTLCommandBufferStatusCompleted;
                if (failed)
                    m->recordError(cb.label, cb.error);
                else if (m->timing == Timing::Frame && cb.GPUStartTime > 0 && cb.GPUEndTime >= cb.GPUStartTime)
                    m->recordTime("frame", (cb.GPUEndTime - cb.GPUStartTime) * 1000);
                flight->complete(cb.label, cb.error, failed);
                (void)keepImage;
                dispatch_semaphore_signal(sema);
                m->endFlight();
            }];
            committed = true;
            [singleCommand commit];
            {
                std::lock_guard lock(metrics->mutex);
                metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
            }
            return image;
        }
    }
};

class GuileTargets final : public Surface {
    std::shared_ptr<Pipelines> pipes;
    std::shared_ptr<Metrics> metrics;
    std::shared_ptr<ReadbackCache> readbackCache;
    UploadSlot uploads[maxInFlight];
    unsigned nextUpload = 0;
    dispatch_semaphore_t inFlight = dispatch_semaphore_create(maxInFlight);
    Texture layer[10];
    Texture sunVis, glint, glq[3], lit;
    FxRenderer fx;
    std::vector<std::shared_ptr<Image>> outputs;

    std::shared_ptr<Image> allocateOutput() {
        auto image = std::make_shared<Image>();
        image->queue = pipes->queue;
        image->texture = allocate(pipes->queue.device, width, height, bgra, false);
        image->readback = readbackCache;
        outputs.push_back(image);
        return image;
    }

    std::shared_ptr<Image> acquire() {
        for (auto& image : outputs) if (image.use_count() == 1) {
            image->flight.reset();
            return image;
        }
        return allocateOutput();
    }

    static Texture uploadMap(id<MTLDevice> device, const Mask& map) {
        if (map.width > 0 && map.height > 0 && !map.pixels.empty()) {
            auto tex = allocate(device, map.width, map.height, bgra, true);
            upload(tex, map.pixels.data(), map.width * 4);
            return tex;
        }
        auto tex = allocate(device, 1, 1, bgra, true);
        uint32_t zero = 0;
        upload(tex, &zero, 4);
        return tex;
    }

    static void uploadHud(UploadSlot& slot, const Frame& frame) {
        if (!slot.hudReady || !frame.hudRowsValid) {
            upload(slot.hud, frame.hud.data(), width * 4);
            if (frame.hudRowsValid) slot.hudDirty = frame.hudRows;
            else slot.hudDirty.fill(1);
            slot.hudReady = true;
            return;
        }
        int y = 0;
        while (y < height) {
            while (y < height && !slot.hudDirty[y] && !frame.hudRows[y]) ++y;
            if (y >= height) break;
            int y0 = y;
            while (y < height && (slot.hudDirty[y] || frame.hudRows[y])) ++y;
            uploadRows(slot.hud, frame.hud.data(), y0, y);
        }
        slot.hudDirty = frame.hudRows;
    }

public:
    GuileTargets(std::shared_ptr<Pipelines> p, std::shared_ptr<Metrics> m, std::shared_ptr<ReadbackCache> rb,
                 const StageMaps& maps)
        : pipes(std::move(p)), metrics(std::move(m)), readbackCache(std::move(rb)),
          fx(pipes->queue.device) {
        auto device = pipes->queue.device;
        require(maps.layers.size() == 10, "Guile layer count");
        for (int i = 0; i < 10; ++i) layer[i] = uploadMap(device, maps.layers[i]);
        for (auto& slot : uploads) {
            slot.fg = allocate(device, width, height, bgra, true);
            slot.aux = allocate(device, width, height, bgra, true);
            slot.hud = allocate(device, width, height, bgra, true);
            slot.rows = allocate(device, 256, 1, fp32, true);
        }
        sunVis = allocate(device, 1, 1, fp16, false);
        glint = allocate(device, width, height, fp16, false);
        for (int i = 0; i < 3; ++i) glq[i] = allocate(device, width / 4, height / 4, fp16, false);
        lit = allocate(device, width, height, bgra, false);
        for (int i = 0; i < maxInFlight + 1; ++i) allocateOutput();
        std::lock_guard lock(metrics->mutex);
        metrics->peak = std::max(metrics->peak, size_t(device.currentAllocatedSize));
    }

    ~GuileTargets() override {
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_signal(inFlight);
    }

    std::shared_ptr<void> draw(const Frame& frame, const game::Pixels& world) override {
        @autoreleasepool {
            metrics->checkError();
            dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
            bool committed = false;
            struct Guard {
                dispatch_semaphore_t sema;
                bool& committed;
                ~Guard() { if (!committed) dispatch_semaphore_signal(sema); }
            } guard{inFlight, committed};

            const int slotIdx = int(nextUpload);
            auto& slot = uploads[slotIdx];
            nextUpload = (nextUpload + 1) % maxInFlight;
            auto image = acquire();

            upload(slot.fg, world.data(), width * 4);
            upload(slot.aux, frame.aux.data(), width * 4);
            uploadHud(slot, frame);
            upload(slot.rows, frame.gpu.rows, 256 * 16);
            Constants constants(frame.gpu);

            const bool splitPasses = metrics->timing == Timing::Passes;
            std::vector<Command> splitCommands;
            Command singleCommand = nil;
            if (!splitPasses) {
                singleCommand = [pipes->queue commandBuffer];
                require(singleCommand != nil, "guile");
                singleCommand.label = @"guile";
            }

            auto pass = [&](NSString* name, Pipeline pipeline, Texture target, std::initializer_list<Texture> inputs) {
                Command command = splitPasses ? [pipes->queue commandBuffer] : singleCommand;
                require(command != nil, name.UTF8String);
                if (splitPasses) command.label = name;
                auto descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
                auto attachment = descriptor.colorAttachments[0];
                attachment.texture = target;
                attachment.loadAction = MTLLoadActionDontCare;
                attachment.storeAction = MTLStoreActionStore;
                auto encoder = [command renderCommandEncoderWithDescriptor:descriptor];
                require(encoder != nil, name.UTF8String);
                encoder.label = name;
                [encoder setRenderPipelineState:pipeline];
                [encoder setFragmentBytes:&constants length:sizeof(constants) atIndex:0];
                int idx = 0;
                for (auto input : inputs) [encoder setFragmentTexture:input atIndex:idx++];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [encoder endEncoding];
                if (splitPasses) splitCommands.push_back(command);
            };

            pass(@"guile_sunvis", pipes->guileSunvis, sunVis, {slot.rows, layer[1], layer[4], layer[7]});
            pass(@"guile_glint", pipes->guileGlint, glint, {layer[4], layer[6], layer[7]});
            pass(@"guile_glq", pipes->guileGlq, glq[0], {glint});
            pass(@"guile_glqh", pipes->guileGlqh, glq[1], {glq[0]});
            pass(@"guile_glqv", pipes->guileGlqv, glq[2], {glq[1]});
            pass(@"guile_main", pipes->guileMain, lit,
                 {slot.fg, slot.aux, slot.rows, layer[0], layer[1], layer[2], layer[3],
                  layer[4], layer[5], layer[6], layer[7], layer[8], layer[9], sunVis, glq[2]});
            fx.encode(*pipes, frame.gpu, slotIdx, lit, slot.aux,
                      nil, nil, 0.f, 0.f, 0.f, 0.f,
                      splitPasses, singleCommand, splitCommands);
            pass(@"hud", pipes->hud, image->texture, {lit, slot.hud});

            if (splitPasses) {
                for (auto command : splitCommands) [command commit];
                [splitCommands.back() waitUntilCompleted];
                for (auto command : splitCommands) {
                    require(command.status == MTLCommandBufferStatusCompleted, command.label.UTF8String, command.error);
                    if (command.GPUStartTime > 0 && command.GPUEndTime >= command.GPUStartTime)
                        metrics->recordTime(command.label.UTF8String, (command.GPUEndTime - command.GPUStartTime) * 1000);
                }
                {
                    std::lock_guard lock(metrics->mutex);
                    metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
                }
                return image;
            }

            auto flight = std::make_shared<FlightState>();
            image->flight = flight;
            auto sema = inFlight;
            auto m = metrics;
            auto keepImage = image;
            m->beginFlight();
            [singleCommand addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                bool failed = cb.status != MTLCommandBufferStatusCompleted;
                if (failed)
                    m->recordError(cb.label, cb.error);
                else if (m->timing == Timing::Frame && cb.GPUStartTime > 0 && cb.GPUEndTime >= cb.GPUStartTime)
                    m->recordTime("frame", (cb.GPUEndTime - cb.GPUStartTime) * 1000);
                flight->complete(cb.label, cb.error, failed);
                (void)keepImage;
                dispatch_semaphore_signal(sema);
                m->endFlight();
            }];
            committed = true;
            [singleCommand commit];
            {
                std::lock_guard lock(metrics->mutex);
                metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
            }
            return image;
        }
    }
};

class BisonTargets final : public Surface {
    struct Triple { Texture scene, bg, obj; };
    std::shared_ptr<Pipelines> pipes;
    std::shared_ptr<Metrics> metrics;
    std::shared_ptr<ReadbackCache> readbackCache;
    UploadSlot uploads[maxInFlight];
    unsigned nextUpload = 0;
    dispatch_semaphore_t inFlight = dispatch_semaphore_create(maxInFlight);
    Texture s2Tex, reflTex, axisTex, lit;
    Triple full, tmpHalf, tmpQtr, levels[3];
    FxRenderer fx;
    std::vector<std::shared_ptr<Image>> outputs;
    bool high;

    std::shared_ptr<Image> allocateOutput() {
        auto image = std::make_shared<Image>();
        image->queue = pipes->queue;
        image->texture = allocate(pipes->queue.device, width, height, bgra, false);
        image->readback = readbackCache;
        outputs.push_back(image);
        return image;
    }

    std::shared_ptr<Image> acquire() {
        for (auto& image : outputs) if (image.use_count() == 1) {
            image->flight.reset();
            return image;
        }
        return allocateOutput();
    }

    static Texture uploadMap(id<MTLDevice> device, const Mask& map) {
        if (map.width > 0 && map.height > 0 && !map.pixels.empty()) {
            auto tex = allocate(device, map.width, map.height, bgra, true);
            upload(tex, map.pixels.data(), map.width * 4);
            return tex;
        }
        auto tex = allocate(device, 1, 1, bgra, true);
        uint32_t zero = 0;
        upload(tex, &zero, 4);
        return tex;
    }

    static void uploadHud(UploadSlot& slot, const Frame& frame) {
        if (!slot.hudReady || !frame.hudRowsValid) {
            upload(slot.hud, frame.hud.data(), width * 4);
            if (frame.hudRowsValid) slot.hudDirty = frame.hudRows;
            else slot.hudDirty.fill(1);
            slot.hudReady = true;
            return;
        }
        int y = 0;
        while (y < height) {
            while (y < height && !slot.hudDirty[y] && !frame.hudRows[y]) ++y;
            if (y >= height) break;
            int y0 = y;
            while (y < height && (slot.hudDirty[y] || frame.hudRows[y])) ++y;
            uploadRows(slot.hud, frame.hud.data(), y0, y);
        }
        slot.hudDirty = frame.hudRows;
    }

public:
    BisonTargets(std::shared_ptr<Pipelines> p, std::shared_ptr<Metrics> m, std::shared_ptr<ReadbackCache> rb,
                 const StageMaps& maps, Level quality)
        : pipes(std::move(p)), metrics(std::move(m)), readbackCache(std::move(rb)),
          fx(pipes->queue.device), high(quality == Level::High) {
        auto device = pipes->queue.device;
        require(maps.layers.size() == 2, "Bison layer count");
        s2Tex = uploadMap(device, maps.layers[0]);
        reflTex = uploadMap(device, maps.layers[1]);
        for (auto& slot : uploads) {
            slot.fg = allocate(device, width, height, bgra, true);
            slot.aux = allocate(device, width, height, bgra, true);
            slot.hud = allocate(device, width, height, bgra, true);
            slot.rows = allocate(device, 256, 1, fp32, true);
        }
        auto makeTriple = [&](int divisor) {
            return Triple{allocate(device, width / divisor, height / divisor, fp16, false),
                          allocate(device, width / divisor, height / divisor, fp16, false),
                          allocate(device, width / divisor, height / divisor, fp16, false)};
        };
        full = makeTriple(1);
        lit = allocate(device, width, height, bgra, false);
        if (high) {
            axisTex = allocate(device, width, 2, fp16, false);
            tmpHalf = makeTriple(2);
            tmpQtr = makeTriple(4);
            levels[0] = makeTriple(2);
            levels[1] = makeTriple(4);
            levels[2] = makeTriple(4);
        } else {
            auto placeholder = allocate(device, 1, 1, fp16, false);
            axisTex = placeholder;
            Triple empty{placeholder, placeholder, placeholder};
            tmpHalf = tmpQtr = empty;
            for (auto& l : levels) l = empty;
        }
        for (int i = 0; i < maxInFlight + 1; ++i) allocateOutput();
        std::lock_guard lock(metrics->mutex);
        metrics->peak = std::max(metrics->peak, size_t(device.currentAllocatedSize));
    }

    ~BisonTargets() override {
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
        for (int i = 0; i < maxInFlight; ++i) dispatch_semaphore_signal(inFlight);
    }

    std::shared_ptr<void> draw(const Frame& frame, const game::Pixels& world) override {
        @autoreleasepool {
            metrics->checkError();
            dispatch_semaphore_wait(inFlight, DISPATCH_TIME_FOREVER);
            bool committed = false;
            struct Guard {
                dispatch_semaphore_t sema;
                bool& committed;
                ~Guard() { if (!committed) dispatch_semaphore_signal(sema); }
            } guard{inFlight, committed};

            const int slotIdx = int(nextUpload);
            auto& slot = uploads[slotIdx];
            nextUpload = (nextUpload + 1) % maxInFlight;
            auto image = acquire();

            upload(slot.fg, world.data(), width * 4);
            upload(slot.aux, frame.aux.data(), width * 4);
            uploadHud(slot, frame);
            upload(slot.rows, frame.gpu.rows, 256 * 16);
            Constants constants(frame.gpu);

            const bool splitPasses = metrics->timing == Timing::Passes;
            std::vector<Command> splitCommands;
            Command singleCommand = nil;
            if (!splitPasses) {
                singleCommand = [pipes->queue commandBuffer];
                require(singleCommand != nil, "bison");
                singleCommand.label = @"bison";
            }

            auto pass = [&](NSString* name, Pipeline pipeline, std::initializer_list<Texture> targets,
                            int startRow, std::initializer_list<Texture> inputs) {
                Command command = splitPasses ? [pipes->queue commandBuffer] : singleCommand;
                require(command != nil, name.UTF8String);
                if (splitPasses) command.label = name;
                auto descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
                const bool needClear = startRow > 0;
                int tIdx = 0;
                Texture first = nil;
                for (auto tex : targets) {
                    if (!first) first = tex;
                    auto attachment = descriptor.colorAttachments[tIdx++];
                    attachment.texture = tex;
                    attachment.loadAction = needClear ? MTLLoadActionClear : MTLLoadActionDontCare;
                    if (needClear) attachment.clearColor = MTLClearColorMake(0, 0, 0, 0);
                    attachment.storeAction = MTLStoreActionStore;
                }
                auto encoder = [command renderCommandEncoderWithDescriptor:descriptor];
                require(encoder != nil, name.UTF8String);
                encoder.label = name;
                [encoder setRenderPipelineState:pipeline];
                [encoder setFragmentBytes:&constants length:sizeof(constants) atIndex:0];
                int iIdx = 0;
                for (auto input : inputs) [encoder setFragmentTexture:input atIndex:iIdx++];
                if (startRow > 0) [encoder setScissorRect:{0, NSUInteger(startRow), first.width, first.height - startRow}];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [encoder endEncoding];
                if (splitPasses) splitCommands.push_back(command);
            };

            pass(@"bison_compose", pipes->bisonCompose, {full.scene, full.bg, full.obj}, 0,
                 {slot.fg, slot.aux, slot.rows, s2Tex});
            if (high) {
                pass(@"bison_axis", pipes->bisonAxis, {axisTex}, 0, {slot.rows, reflTex, full.obj});
                // v30f cascade blur parameters: {sigma, step, N, mode}
                constexpr float pq[6][4] = {
                    {1.6f, 2.f, 2.f, 1.f}, {1.95f, 1.f, 5.f, 0.f},
                    {1.83f, 1.5f, 3.f, 2.f}, {2.615f, 1.f, 6.f, 3.f},
                    {1.73f, 1.f, 4.f, 3.f}, {6.2f, 2.5f, 6.f, 3.f},
                };
                constexpr int startRows[6] = {70, 112, 35, 56, 35, 56};
                for (int e = 0; e < 6; ++e) {
                    int k = e / 2;
                    bool vert = (e & 1) != 0;
                    std::copy_n(pq[e], 4, constants.c[5]);
                    const Triple& scratch = k == 0 ? tmpHalf : tmpQtr;
                    const Triple& src = vert ? scratch : (k == 0 ? full : levels[k - 1]);
                    const Triple& dst = vert ? levels[k] : scratch;
                    auto name = [NSString stringWithFormat:@"bison_blur%d_%c", k + 1, vert ? 'v' : 'h'];
                    pass(name, vert ? pipes->bisonBlurV : pipes->bisonBlurH,
                         {dst.scene, dst.bg, dst.obj}, startRows[e], {src.scene, src.bg, src.obj});
                }
            }
            pass(@"bison_main", pipes->bisonMain, {lit}, 0,
                 {slot.fg, slot.aux, slot.rows, levels[0].bg, reflTex, full.scene, axisTex,
                  levels[0].scene, levels[1].scene, levels[2].scene,
                  full.obj, levels[0].obj, levels[1].obj, levels[2].obj,
                  levels[1].bg, levels[2].bg});
            fx.encode(*pipes, frame.gpu, slotIdx, lit, slot.aux,
                      high ? slot.rows : nil, high ? reflTex : nil,
                      high ? float(reflTex.width) : 0.f, high ? float(reflTex.height) : 0.f,
                      high ? frame.gpu.fx_s2y : 0.f, high ? 640.f : 0.f,
                      splitPasses, singleCommand, splitCommands);
            pass(@"hud", pipes->hud, {image->texture}, 0, {lit, slot.hud});

            if (splitPasses) {
                for (auto command : splitCommands) [command commit];
                [splitCommands.back() waitUntilCompleted];
                for (auto command : splitCommands) {
                    require(command.status == MTLCommandBufferStatusCompleted, command.label.UTF8String, command.error);
                    if (command.GPUStartTime > 0 && command.GPUEndTime >= command.GPUStartTime)
                        metrics->recordTime(command.label.UTF8String, (command.GPUEndTime - command.GPUStartTime) * 1000);
                }
                {
                    std::lock_guard lock(metrics->mutex);
                    metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
                }
                return image;
            }

            auto flight = std::make_shared<FlightState>();
            image->flight = flight;
            auto sema = inFlight;
            auto m = metrics;
            auto keepImage = image;
            m->beginFlight();
            [singleCommand addCompletedHandler:^(id<MTLCommandBuffer> cb) {
                bool failed = cb.status != MTLCommandBufferStatusCompleted;
                if (failed)
                    m->recordError(cb.label, cb.error);
                else if (m->timing == Timing::Frame && cb.GPUStartTime > 0 && cb.GPUEndTime >= cb.GPUStartTime)
                    m->recordTime("frame", (cb.GPUEndTime - cb.GPUStartTime) * 1000);
                flight->complete(cb.label, cb.error, failed);
                (void)keepImage;
                dispatch_semaphore_signal(sema);
                m->endFlight();
            }];
            committed = true;
            [singleCommand commit];
            {
                std::lock_guard lock(metrics->mutex);
                metrics->peak = std::max(metrics->peak, size_t(pipes->queue.device.currentAllocatedSize));
            }
            return image;
        }
    }
};

class Metal final : public MetalDevice {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    std::shared_ptr<Metrics> metrics = std::make_shared<Metrics>();
    std::shared_ptr<ReadbackCache> readbackCache = std::make_shared<ReadbackCache>();
    std::shared_future<std::shared_ptr<Pipelines>> loading;
    std::mutex copyMutex;
    Texture copyStaging;
    std::vector<std::shared_ptr<Image>> copyOutputs;
public:
    Metal(id<MTLDevice> gpu, Timing timing) : device(gpu), queue([gpu newCommandQueue]) {
        require(queue != nil, "Command queue");
        metrics->timing = timing;
        id<MTLCommandQueue> sharedQueue = queue;
        loading = std::async(std::launch::async,[gpu, sharedQueue] {
            @autoreleasepool { return std::make_shared<Pipelines>(gpu, sharedQueue); }
        }).share();
    }
    id<MTLDevice> nativeDevice() const { return device; }
    id<MTLCommandQueue> commandQueue() const { return queue; }

    std::shared_ptr<Surface> prepare(const StageMaps& maps, Level quality) override {
        @autoreleasepool {
            if (maps.kind == PipelineKind::Guile)
                return std::make_shared<GuileTargets>(loading.get(), metrics, readbackCache, maps);
            if (maps.kind == PipelineKind::Bison)
                return std::make_shared<BisonTargets>(loading.get(), metrics, readbackCache, maps, quality);
            return std::make_shared<Targets>(loading.get(), metrics, readbackCache, maps, quality);
        }
    }
    std::shared_ptr<void> copy(const game::Pixels& pixels) override {
        @autoreleasepool {
            std::lock_guard lock(copyMutex);
            if (!copyStaging) copyStaging = allocate(device,width,height,bgra,true);
            std::shared_ptr<Image> image;
            for (auto& candidate : copyOutputs) if (candidate.use_count() == 1) {
                image = candidate;
                image->flight.reset();
                break;
            }
            if (!image) {
                image = std::make_shared<Image>();
                image->queue = queue;
                image->texture = allocate(device,width,height,bgra,false);
                image->readback = readbackCache;
                copyOutputs.push_back(image);
            }
            upload(copyStaging,pixels.data(),width*4);
            auto command = [queue commandBuffer];
            command.label = @"copy";
            auto blit = [command blitCommandEncoder];
            require(blit != nil,"Copy");
            [blit copyFromTexture:copyStaging toTexture:image->texture];
            [blit endEncoding];
            finish(command);
            if (metrics->timing != Timing::Off && command.GPUStartTime > 0 && command.GPUEndTime >= command.GPUStartTime)
                metrics->recordTime("copy", (command.GPUEndTime-command.GPUStartTime)*1000);
            {
                std::lock_guard mlock(metrics->mutex);
                metrics->peak = std::max(metrics->peak,size_t(device.currentAllocatedSize));
            }
            return image;
        }
    }
    void waitIdle() override {
        @autoreleasepool {
            metrics->waitAll();
            metrics->checkError();
        }
    }
    void check() override {
        @autoreleasepool {
            auto pipelines = loading.get();
            auto input = probes();
            auto in = [device newBufferWithBytes:input.data() length:sizeof(input) options:MTLResourceStorageModeShared];
            auto out = [device newBufferWithLength:sizeof(Result)*input.size() options:MTLResourceStorageModeShared];
            auto command = [pipelines->queue commandBuffer];
            command.label = @"checkMath";
            auto encoder = [command computeCommandEncoder];
            require(in && out && encoder,"checkMath resources");
            [encoder setComputePipelineState:pipelines->math];
            [encoder setBuffer:in offset:0 atIndex:0];
            [encoder setBuffer:out offset:0 atIndex:1];
            [encoder dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(input.size(),1,1)];
            [encoder endEncoding];
            finish(command);
            auto error = compare(static_cast<const Result*>(out.contents));
            auto fxInput = fxProbes();
            auto fxIn = [device newBufferWithBytes:fxInput.data() length:sizeof(fxInput) options:MTLResourceStorageModeShared];
            auto fxOut = [device newBufferWithLength:sizeof(FxResult) * fxInput.size() options:MTLResourceStorageModeShared];
            auto fxCmd = [pipelines->queue commandBuffer];
            fxCmd.label = @"checkFxMath";
            auto fxEnc = [fxCmd computeCommandEncoder];
            require(fxIn && fxOut && fxEnc, "checkFxMath resources");
            [fxEnc setComputePipelineState:pipelines->fxMath];
            [fxEnc setBuffer:fxIn offset:0 atIndex:0];
            [fxEnc setBuffer:fxOut offset:0 atIndex:1];
            [fxEnc dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(fxInput.size(), 1, 1)];
            [fxEnc endEncoding];
            finish(fxCmd);
            auto fxError = compareFx(static_cast<const FxResult*>(fxOut.contents));
            std::cerr << "Metal " << device.name.UTF8String << " pipelines OK, checkMath max error " << error
                      << ", checkFxMath max error " << fxError << '\n';
        }
    }
    void stats(std::ostream& out) const override {
        std::lock_guard lock(metrics->mutex);
        out << "{\"pipeline_ms\":" << loading.get()->ms << ",\"peak_bytes\":" << metrics->peak
            << ",\"allocated_bytes\":" << device.currentAllocatedSize << ",\"passes_ms\":{";
        bool first = true;
        for (auto& entry : metrics->passes) {
            auto& times = entry.second;
            if (times.empty()) continue;
            std::sort(times.begin(),times.end());
            auto percentile = [&](int p) { return times[(times.size()*p+99)/100-1]; };
            out << (first ? "" : ",") << '"' << entry.first << "\":{\"count\":" << times.size()
                << ",\"p50\":" << percentile(50) << ",\"p95\":" << percentile(95)
                << ",\"max\":" << times.back() << "}";
            first = false;
        }
        out << "}}";
    }
};
}

std::shared_ptr<MetalDevice> metalDevice(bool required, Timing timing) {
    auto device = MTLCreateSystemDefaultDevice();
    if (!device && required) throw std::runtime_error("Metal unavailable: MTLCreateSystemDefaultDevice returned nil");
    return device ? std::make_shared<Metal>(device,timing) : nullptr;
}

id<MTLTexture> metalTexture(const std::shared_ptr<void>& texture) {
    return texture ? std::static_pointer_cast<Image>(texture)->texture : nil;
}

id<MTLDevice> metalNativeDevice(const std::shared_ptr<MetalDevice>& device) {
    return device ? std::static_pointer_cast<Metal>(device)->nativeDevice() : nil;
}

id<MTLCommandQueue> metalCommandQueue(const std::shared_ptr<MetalDevice>& device) {
    return device ? std::static_pointer_cast<Metal>(device)->commandQueue() : nil;
}

game::Pixels readback(const std::shared_ptr<void>& texture) {
    @autoreleasepool {
        auto image = std::static_pointer_cast<Image>(texture);
        if (image->flight) image->flight->wait();
        auto tex = image->texture;
        size_t stride = tex.width*4, size = stride*tex.height;
        auto runCopy = [&](id<MTLBuffer> buffer) {
            auto command = [image->queue commandBuffer];
            command.label = @"readback";
            auto blit = [command blitCommandEncoder];
            require(buffer && blit,"Readback");
            [blit copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                       sourceSize:MTLSizeMake(tex.width,tex.height,1) toBuffer:buffer destinationOffset:0
                       destinationBytesPerRow:stride destinationBytesPerImage:size];
            [blit endEncoding];
            finish(command);
            game::Pixels pixels(size/4);
            std::memcpy(pixels.data(),buffer.contents,size);
            return pixels;
        };
        if (image->readback) {
            std::lock_guard lock(image->readback->mutex);
            if (!image->readback->buffer || image->readback->size < size) {
                image->readback->buffer = [tex.device newBufferWithLength:size options:MTLResourceStorageModeShared];
                image->readback->size = size;
            }
            return runCopy(image->readback->buffer);
        }
        auto buffer = [tex.device newBufferWithLength:size options:MTLResourceStorageModeShared];
        return runCopy(buffer);
    }
}
}
