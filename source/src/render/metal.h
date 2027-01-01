#pragma once
#include "light.h"
#include <iosfwd>
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif

namespace render {
enum class Timing { Off, Frame, Passes };
class MetalDevice : public Device {
public:
    virtual void check() = 0;
    virtual std::shared_ptr<void> copy(const game::Pixels&) = 0;
    virtual void waitIdle() = 0;
    virtual void stats(std::ostream&) const = 0;
};
std::shared_ptr<MetalDevice> metalDevice(bool required, Timing timing = Timing::Off);
game::Pixels readback(const std::shared_ptr<void>& texture);
#ifdef __OBJC__
id<MTLTexture> metalTexture(const std::shared_ptr<void>&);
id<MTLDevice> metalNativeDevice(const std::shared_ptr<MetalDevice>&);
id<MTLCommandQueue> metalCommandQueue(const std::shared_ptr<MetalDevice>&);
#endif
}
