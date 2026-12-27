// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "../Gpu.h"
#include "../expect/Raster.h"

using expect::Triangle;

namespace {

std::vector<NSUInteger> sampleCounts() {
    std::vector<NSUInteger> counts;
    for (NSUInteger count : {2, 4, 8})
        if ([device supportsTextureSampleCount:count]) counts.push_back(count);
    return counts;
}

// Half floats, which every device takes several samples of; the values below are exact in them.
id<MTLTexture> multisampled(NSUInteger width, NSUInteger height, NSUInteger samples, MTLPixelFormat format = MTLPixelFormatRGBA16Float) {
    MTLTextureDescriptor *descriptor = textureDescriptor(format, width, height);
    descriptor.textureType = MTLTextureType2DMultisample;
    descriptor.sampleCount = samples;
    id<MTLTexture> made = texture(descriptor);
    require(made.sampleCount == samples, @"asked for %lu samples, got %lu", samples, made.sampleCount);
    return made;
}

std::vector<MTLSamplePosition> positions(NSUInteger samples) {
    std::vector<MTLSamplePosition> places(samples);
    [device getDefaultSamplePositions:places.data() count:samples];
    return places;
}

// Each sample of a texture, in rows of width * samples.
std::vector<Color> samplesOf(id<MTLTexture> texture) {
    id<MTLComputePipelineState> reader = kernel(@R"metal(
kernel void run(texture2d_ms<float> image [[texture(0)]], device float4 *out [[buffer(0)]], uint2 at [[thread_position_in_grid]]) {
    uint samples = image.get_num_samples();
    for (uint i = 0; i < samples; i++) out[(at.y * image.get_width() + at.x) * samples + i] = image.read(at, i);
}
)metal");
    size_t count = texture.width * texture.height * texture.sampleCount;
    id<MTLBuffer> out = buffer(count * 16);
    dispatch(reader, MTLSizeMake(texture.width, texture.height, 1), ^(id<MTLComputeCommandEncoder> encoder) {
        [encoder setTexture:texture atIndex:0];
        [encoder setBuffer:out offset:0 atIndex:0];
    });
    return {contents<Color>(out), contents<Color>(out) + count};
}

const Triangle shape = {{{3.25, 2.5}, {30, 7.75}, {9.5, 29.25}}};

NSString *const drawShape = @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float2 *points [[buffer(0)]]) { return place(points[id], 32); }
fragment float4 f() { return 1; }
)metal";

void drawTriangle(id<MTLRenderCommandEncoder> encoder, id<MTLRenderPipelineState> state) {
    Float2 points[3];
    for (size_t i = 0; i < 3; i++) points[i] = {float(shape[i].x), float(shape[i].y)};
    [encoder setRenderPipelineState:state];
    [encoder setVertexBytes:points length:sizeof points atIndex:0];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
}

id<MTLRenderPipelineState> sampling(NSString *source, NSUInteger samples, void (^configure)(MTLRenderPipelineDescriptor *) = nil) {
    return pipeline(source, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.rasterSampleCount = samples;
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
        if (configure) configure(descriptor);
    });
}

}  // namespace

CASE("msaa.counts") {
    // The Metal feature set tables give every GPU 1 and 4 samples; what the device names, count or format, it draws with.
    expect([device supportsTextureSampleCount:1] && [device supportsTextureSampleCount:4], @"1 or 4 samples are not supported");
    std::vector<MTLPixelFormat> formats = {MTLPixelFormatRGBA16Float};
    if (device.supports32BitMSAA) formats.push_back(MTLPixelFormatRGBA32Float);
    for (NSUInteger samples : sampleCounts())
        for (MTLPixelFormat format : formats) {
            id<MTLRenderPipelineState> state = sampling(drawShape, samples, ^(MTLRenderPipelineDescriptor *descriptor) {
                descriptor.colorAttachments[0].pixelFormat = format;
            });
            id<MTLTexture> image = multisampled(32, 32, samples, format);
            render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) { drawTriangle(encoder, state); });
            std::vector<Color> stored = samplesOf(image);
            expect(stored[(10 * 32 + 10) * samples + samples - 1][0] == 1 && stored[samples - 1][0] == 0, @"%lu samples of %s are not drawn",
                   samples, formatOf(format).name);
        }
}

CASE("msaa.coverage-and-resolve") {
    for (NSUInteger samples : sampleCounts()) {
        id<MTLRenderPipelineState> state = sampling(drawShape, samples);
        id<MTLTexture> image = multisampled(32, 32, samples), resolved = target(32, 32, MTLPixelFormatRGBA16Float);
        MTLRenderPassDescriptor *pass = passTo(image);
        pass.colorAttachments[0].storeAction = MTLStoreActionStoreAndMultisampleResolve;
        pass.colorAttachments[0].resolveTexture = resolved;
        render(pass, ^(id<MTLRenderCommandEncoder> encoder) { drawTriangle(encoder, state); });

        std::vector<MTLSamplePosition> places = positions(samples);
        std::vector<Color> stored = samplesOf(image);
        std::vector<float> coverage(32 * 32);
        int wrong = 0;
        for (size_t i = 0; i < stored.size(); i++) {
            size_t pixel = i / samples, sample = i % samples;
            bool want = covers(shape, {double(pixel % 32) + places[sample].x, double(pixel / 32) + places[sample].y});
            coverage[pixel] += float(want) / float(samples);
            wrong += stored[i][0] != float(want);
        }
        expect(!wrong, @"%lux: %d samples differ from the ones the triangle covers", samples, wrong);
        const std::vector<float> *share = &coverage;
        expectPixels(resolved, [NSString stringWithFormat:@"%lux resolved", samples], ^Color(int x, int y) {
            float c = (*share)[size_t(y * 32 + x)];
            return {c, c, c, c};
        }, 0.002f);
    }
}

CASE("msaa.resolve-only-what-is-asked") {
    // Resolving to one level and slice, with the samples thrown away.
    id<MTLRenderPipelineState> state = sampling(drawShape, 4);
    MTLTextureDescriptor *descriptor = textureDescriptor(MTLPixelFormatRGBA16Float, 64, 64);
    descriptor.textureType = MTLTextureType2DArray;
    descriptor.arrayLength = 2;
    descriptor.mipmapLevelCount = 2;
    id<MTLTexture> resolved = texture(descriptor);
    std::vector<std::array<__fp16, 4>> sevens(64 * 64, {7, 7, 7, 7});
    for (NSUInteger slice = 0; slice < 2; slice++)
        for (NSUInteger level = 0; level < 2; level++) fill(resolved, sevens.data(), 8, level, slice);
    MTLRenderPassDescriptor *pass = passTo(multisampled(32, 32, 4), MTLClearColorMake(2, 2, 2, 2));
    pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
    pass.colorAttachments[0].resolveTexture = resolved;
    pass.colorAttachments[0].resolveSlice = pass.colorAttachments[0].resolveLevel = 1;
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setScissorRect:{0, 0, 16, 32}];           // the right half is resolved too, from the clear
        drawTriangle(encoder, state);
    });
    std::vector<MTLSamplePosition> places = positions(4);
    const std::vector<MTLSamplePosition> *at = &places;
    expectPixels(colors(resolved, 1, 1), 32, @"the level asked for", ^Color(int x, int y) {
        float share = 0;
        for (MTLSamplePosition place : *at) share += x < 16 && covers(shape, {x + place.x, y + place.y}) ? 0.25f : 0;
        float value = 2 - share;
        return {value, value, value, value};
    }, 0.002f);
    for (NSUInteger other = 0; other < 3; other++)
        expectPixels(colors(resolved, other % 2, other / 2), other % 2 ? 32 : 64, @"another level", ^Color(int, int) { return {7, 7, 7, 7}; });
}

CASE("msaa.a-later-pass-loads-the-samples") {
    id<MTLRenderPipelineState> state = sampling(drawShape, 4);
    id<MTLTexture> image = multisampled(32, 32, 4), resolved = target(32, 32, MTLPixelFormatRGBA16Float);
    submit(^(id<MTLCommandBuffer> commands) {
        MTLRenderPassDescriptor *pass = passTo(image, MTLClearColorMake(0, 0, 0, 0));
        id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
        drawTriangle(encoder, state);
        [encoder endEncoding];
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        pass.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
        pass.colorAttachments[0].resolveTexture = resolved;
        [[commands renderCommandEncoderWithDescriptor:pass] endEncoding];
    });
    std::vector<MTLSamplePosition> places = positions(4);
    const std::vector<MTLSamplePosition> *at = &places;
    expectPixels(resolved, @"resolved by the second pass", ^Color(int x, int y) {
        float share = 0;
        for (MTLSamplePosition place : *at) share += covers(shape, {x + place.x, y + place.y}) ? 0.25f : 0;
        return {share, share, share, share};
    }, 0.002f);
}

CASE("msaa.sample-id-and-masks") {
    for (NSUInteger samples : sampleCounts()) {
        // One pipeline runs for each sample; the other keeps the samples its mask names.
        id<MTLRenderPipelineState> each = sampling(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
fragment float4 f(uint sample [[sample_id]]) { return float4(sample, 0, 0, 1); }
)metal", samples);
        id<MTLRenderPipelineState> masked = sampling(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
struct Out {
    float4 color [[color(0)]];
    uint mask [[sample_mask]];
};
fragment Out f(float4 position [[position]]) { return {float4(1), uint(position.x)}; }
)metal", samples, ^(MTLRenderPipelineDescriptor *descriptor) { descriptor.colorAttachments[0].writeMask = MTLColorWriteMaskGreen; });
        id<MTLTexture> image = multisampled(16, 2, samples);
        render(passTo(image, MTLClearColorMake(0, 0, 0, 0)), ^(id<MTLRenderCommandEncoder> encoder) {
            for (id<MTLRenderPipelineState> state in @[each, masked]) {
                [encoder setRenderPipelineState:state];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }
        });
        std::vector<Color> stored = samplesOf(image);
        for (size_t i = 0; i < stored.size(); i++) {
            size_t x = i / samples % 16, sample = i % samples;
            Color want = {float(sample), float(x >> sample & 1), 0, 1};
            if (stored[i] == want) continue;
            mismatch(@"%lux, sample %zu at x %zu is %@, not %@", samples, sample, x, text(stored[i]), text(want));
            break;
        }
    }
}

CASE("msaa.alpha-to-coverage-and-one") {
    id<MTLRenderPipelineState> state = sampling(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
fragment float4 f(float4 position [[position]]) { return float4(1, 1, 1, uint(position.x) / 8 / 16.0); }
)metal", 4, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.alphaToCoverageEnabled = YES;
        descriptor.alphaToOneEnabled = YES;
    });
    id<MTLTexture> image = multisampled(17 * 8, 8, 4);
    render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    std::vector<Color> stored = samplesOf(image);
    // Which alpha covers how many samples is the device's choice, and may differ from pixel to pixel, as long as it grows from none to
    // all over a square of pixels.
    float last = 0;
    for (size_t alpha = 0; alpha < 17; alpha++) {
        float covered = 0;
        for (size_t pixel = 0; pixel < 64; pixel++)
            for (size_t sample = 0; sample < 4; sample++) {
                Color value = stored[(pixel / 8 * 17 * 8 + alpha * 8 + pixel % 8) * 4 + sample];
                expect(value[3] == value[0], @"a covered sample has the alpha %g, not one", value[3]);
                covered += value[0];
            }
        expect(covered >= last, @"alpha %zu/16 covers %g of 256 samples, less than a lower alpha", alpha, covered);
        last = covered;
        if (alpha == 0) expect(covered == 0, @"alpha 0 covers %g samples", covered);
    }
    expect(last == 256, @"alpha 1 covers %g of 256 samples", last);
}

@protocol DepthResolving
- (BOOL)supportsMSAADepthResolveFilter;                // the system asks this of a driver; the public header only names families
@end

CASE("msaa.depth-resolve") {
    id<MTLRenderPipelineState> state = sampling(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
struct Out { float depth [[depth(any)]]; };
fragment Out f(uint sample [[sample_id]]) { return {(float(sample) + 1) / 16}; }
)metal", 4, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid;
        descriptor.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
    });
    id<MTLDepthStencilState> always = depthTest(MTLCompareFunctionAlways, true);
    struct {
        MTLMultisampleDepthResolveFilter filter;
        float want;
    } filters[] = {{MTLMultisampleDepthResolveFilterSample0, 1 / 16.f}, {MTLMultisampleDepthResolveFilterMin, 1 / 16.f},
                   {MTLMultisampleDepthResolveFilterMax, 4 / 16.f}};
    for (auto &tested : filters) {
        id<MTLTexture> resolved = target(20, 20, MTLPixelFormatDepth32Float);
        MTLRenderPassDescriptor *pass = withDepth([MTLRenderPassDescriptor renderPassDescriptor],
                                                  multisampled(20, 20, 4, MTLPixelFormatDepth32Float), 1);
        pass.depthAttachment.storeAction = MTLStoreActionMultisampleResolve;
        pass.depthAttachment.resolveTexture = resolved;
        pass.depthAttachment.depthResolveFilter = tested.filter;
        if (tested.filter != MTLMultisampleDepthResolveFilterSample0 && ![(id<DepthResolving>)device supportsMSAADepthResolveFilter]) {
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            [[commands renderCommandEncoderWithDescriptor:pass] endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            require(commands.error.localizedDescription.length, @"supportsMSAADepthResolveFilter is NO, yet filter %lu is no error", tested.filter);
            refused(@"%@", commands.error.localizedDescription);
        }
        render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder setDepthStencilState:always];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        for (float got : depths(resolved))
            require(got == tested.want, @"filter %lu gives %g, not %g", tested.filter, got, tested.want);
    }
}

CASE("msaa.positions-of-the-program") {
    if (!device.programmableSamplePositionsSupported) refused(@"programmableSamplePositionsSupported is NO");
    // On a grid of sixteenths, where every GPU can put a sample.
    std::vector<MTLSamplePosition> places = {MTLSamplePositionMake(0.0625, 0.0625), MTLSamplePositionMake(0.9375, 0.125),
                                             MTLSamplePositionMake(0.25, 0.875), MTLSamplePositionMake(0.8125, 0.6875)};
    id<MTLRenderPipelineState> state = sampling(drawShape, 4);
    id<MTLTexture> image = multisampled(32, 32, 4);
    MTLRenderPassDescriptor *pass = passTo(image);
    [pass setSamplePositions:places.data() count:4];
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) { drawTriangle(encoder, state); });
    std::vector<Color> stored = samplesOf(image);
    int wrong = 0;
    for (size_t i = 0; i < stored.size(); i++)
        wrong += stored[i][0] != float(covers(shape, {double(i / 4 % 32) + places[i % 4].x, double(i / 4 / 32) + places[i % 4].y}));
    expect(!wrong, @"%d of %zu samples are not where they were put", wrong, stored.size());
}
