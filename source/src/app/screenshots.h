#pragma once
#import <Metal/Metal.h>
#include "presentation.h"

bool drawGame(id<MTLCommandBuffer> command, id<MTLRenderPipelineState> pipeline,
              id<MTLTexture> source, id<MTLTexture> target, MTLViewport viewport);

class Screenshots {
    dispatch_queue_t worker = dispatch_queue_create("sf2hd.screenshots", DISPATCH_QUEUE_SERIAL);
    id<MTLRenderPipelineState> pipeline;
    id<MTLCommandQueue> commands;
    id<MTLTexture> cachedSource, cachedTarget;
    id<MTLBuffer> cachedBuffer;
    NSString* directory;
    void (^notify)(bool);

public:
    Screenshots(id<MTLRenderPipelineState>, id<MTLCommandQueue>, NSString* directory, void (^notify)(bool));
    void save(std::shared_ptr<const game::Picture> picture, int frame);
    void finish();
};
