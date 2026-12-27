// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "../Gpu.h"
#include "../expect/OutputMerger.h"

static_assert(MTLBlendFactorOneMinusSource1Alpha == expect::blendFactors - 1 && MTLBlendOperationMax == expect::blendOperations - 1);

namespace {

// One column of the image for each pair of source and destination.
const expect::BlendInput inputs[] = {
    {{0.2, 0.4, 0.6, 0.8}, {0.1, 0.9, 0.5, 0.3}, {0.4, 0.2, 1, 0.6}, {}},
    {{1, 0, 0.2, 0.4}, {1, 1, 0, 0.6}, {0, 1, 0.8, 0.2}, {}},
    {{0.6, 0.6, 0.6, 0}, {0.2, 0.4, 0.8, 1}, {0.2, 0.4, 0.6, 1}, {}},
    {{0.8, 1, 0, 1}, {0, 0.2, 0.4, 0}, {1, 0.8, 0.2, 0}, {}},
};
constexpr std::array<double, 4> constantColor = {0.4, 0.8, 0.2, 0.6};
constexpr NSUInteger columns = std::size(inputs);

NSString *const sources = @R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
struct Out {
    float4 color [[color(0), index(0)]];
    float4 second [[color(0), index(1)]];
};
fragment Out f(float4 position [[position]], constant float4 *colors [[buffer(0)]]) {
    uint column = position.x;
    return {colors[column * 2], colors[column * 2 + 1]};
}
)metal";

void apply(const expect::BlendState &state, MTLRenderPipelineColorAttachmentDescriptor *color) {
    color.blendingEnabled = YES;
    color.sourceRGBBlendFactor = MTLBlendFactor(state.sourceColor);
    color.destinationRGBBlendFactor = MTLBlendFactor(state.destinationColor);
    color.rgbBlendOperation = MTLBlendOperation(state.colorOperation);
    color.sourceAlphaBlendFactor = MTLBlendFactor(state.sourceAlpha);
    color.destinationAlphaBlendFactor = MTLBlendFactor(state.destinationAlpha);
    color.alphaBlendOperation = MTLBlendOperation(state.alphaOperation);
}

// Every factor on either side, every operation, and alpha apart from colour.
std::vector<expect::BlendState> sampledStates() {
    std::vector<expect::BlendState> states;
    for (unsigned factor = 0; factor < expect::blendFactors; factor++) {
        unsigned other = (factor * 7 + 3) % expect::blendFactors;
        states.push_back({factor, 1, 0, factor, 1, 0});
        states.push_back({0, factor, 0, 0, factor, 0});
        states.push_back({factor, other, factor % 3, other, factor, (factor + 1) % 3});
    }
    for (unsigned operation = 0; operation < expect::blendOperations; operation++) {
        states.push_back({4, 5, operation, 1, 5, operation});
        states.push_back({1, 1, operation, 1, 1, (operation + 1) % expect::blendOperations});
    }
    return states;
}

void expectBlending(MTLPixelFormat format, double tolerance) {
    std::vector<float> shaded;
    for (const expect::BlendInput &input : inputs) {
        shaded.insert(shaded.end(), input.source.begin(), input.source.end());
        shaded.insert(shaded.end(), input.source1.begin(), input.source1.end());
    }
    id<MTLBuffer> source = buffer(shaded);
    const expect::Format &layout = formatOf(format);
    std::vector<uint8_t> destination(columns * layout.bytes);
    for (size_t i = 0; i < columns; i++) {
        expect::Texel texel = inputs[i].destination;
        if (layout.kind == expect::Kind::Float)            // to values a half holds
            for (double &channel : texel) channel = std::round(channel * 1024) / 1024;
        encode(layout, texel, &destination[i * layout.bytes]);
    }
    id<MTLLibrary> functions = library(sources);
    for (const expect::BlendState &state : sampledStates()) {
        MTLRenderPipelineDescriptor *descriptor = renderDescriptor(functions);
        descriptor.colorAttachments[0].pixelFormat = format;
        apply(state, descriptor.colorAttachments[0]);
        id<MTLRenderPipelineState> blending = pipeline(descriptor);
        id<MTLTexture> image = target(columns, 1, format);
        fill(image, destination.data(), layout.bytes);
        MTLRenderPassDescriptor *pass = passTo(image);
        pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
        render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:blending];
            [encoder setBlendColorRed:float(constantColor[0]) green:float(constantColor[1]) blue:float(constantColor[2])
                                alpha:float(constantColor[3])];
            [encoder setFragmentBuffer:source offset:0 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        std::vector<Color> drawn = colors(image);
        for (size_t i = 0; i < columns; i++) {
            expect::BlendInput input = inputs[i];
            input.constant = constantColor;
            input.destination = decode(layout, &destination[i * layout.bytes]);
            std::array<double, 4> want = blend(state, input);
            Color expected;
            for (size_t c = 0; c < 4; c++)
                expected[c] = float(layout.kind == expect::Kind::Unorm ? std::clamp(want[c], 0., 1.) : want[c]);
            if (near(drawn[i], expected, float(tolerance))) continue;
            mismatch(@"%s, factors %u %u / %u %u, operations %u %u: %@, not %@", layout.name, state.sourceColor, state.destinationColor,
                     state.sourceAlpha, state.destinationAlpha, state.colorOperation, state.alphaOperation, text(drawn[i]), text(expected));
            break;
        }
    }
}

}  // namespace

CASE("blend.factors-unorm", 90) { expectBlending(MTLPixelFormatRGBA8Unorm, 1.51 / 255); }
CASE("blend.factors-float", 90) { expectBlending(MTLPixelFormatRGBA16Float, 0.003); }

CASE("blend.write-masks") {
    id<MTLLibrary> functions = library(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
fragment float4 f() { return float4(1, 2, 3, 4); }
)metal");
    for (NSUInteger mask = 0; mask < 16; mask++) {
        MTLRenderPipelineDescriptor *descriptor = renderDescriptor(functions);
        descriptor.colorAttachments[0].writeMask = MTLColorWriteMask(mask);
        id<MTLRenderPipelineState> state = pipeline(descriptor);
        id<MTLTexture> image = target(2, 2);
        render(passTo(image, MTLClearColorMake(9, 9, 9, 9)), ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        expectPixels(image, [NSString stringWithFormat:@"mask %#lx", mask], ^Color(int, int) {
            return {mask & MTLColorWriteMaskRed ? 1.f : 9, mask & MTLColorWriteMaskGreen ? 2.f : 9, mask & MTLColorWriteMaskBlue ? 3.f : 9,
                    mask & MTLColorWriteMaskAlpha ? 4.f : 9};
        });
    }
}

CASE("blend.srgb-is-linear") {
    // Blending into an sRGB image mixes the light, not the stored numbers.
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
fragment float4 f() { return float4(1, 0, 0.5, 0.5); }
)metal", ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm_sRGB;
        apply({4, 5, 0, 1, 0, 0}, descriptor.colorAttachments[0]);
    });
    id<MTLTexture> image = target(4, 4, MTLPixelFormatRGBA8Unorm_sRGB);
    render(passTo(image, MTLClearColorMake(0, 1, 0.25, 1)), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    expectPixels(image, @"half and half", ^Color(int, int) { return {0.5, 0.5, 0.375, 0.5}; }, 0.006f);
}

CASE("blend.eight-attachments") {
    struct {
        MTLPixelFormat format;
        expect::BlendState blend;
        MTLColorWriteMask mask;
        Color want;
    } targets[] = {
        {MTLPixelFormatRGBA8Unorm, {1, 1, 0, 1, 1, 0}, MTLColorWriteMaskAll, {0.6f, 0.6f, 0.6f, 0.6f}},
        {MTLPixelFormatBGRA8Unorm, {1, 0, 0, 1, 0, 0}, MTLColorWriteMaskAll, {0.4f, 0.4f, 0.4f, 0.4f}},
        {MTLPixelFormatRGBA16Float, {0, 1, 0, 0, 1, 0}, MTLColorWriteMaskAll, {0.2f, 0.2f, 0.2f, 0.2f}},
        {MTLPixelFormatR32Float, {1, 1, 2, 1, 1, 2}, MTLColorWriteMaskAll, {-0.2f, 0, 0, 1}},
        {MTLPixelFormatRG16Float, {1, 1, 0, 1, 1, 0}, MTLColorWriteMaskRed, {0.6f, 0.2f, 0, 1}},
        {MTLPixelFormatRGB10A2Unorm, {1, 1, 4, 1, 1, 3}, MTLColorWriteMaskAll, {0.4f, 0.4f, 0.4f, 1 / 3.f}},
        {MTLPixelFormatRGBA32Float, {1, 1, 0, 1, 1, 0}, MTLColorWriteMaskBlue, {0.2f, 0.2f, 0.6f, 0.2f}},
        {MTLPixelFormatR8Unorm, {1, 1, 0, 1, 1, 0}, MTLColorWriteMaskNone, {0.2f, 0, 0, 1}},
    };
    NSMutableString *source = [NSMutableString stringWithString:@"vertex float4 v(uint id [[vertex_id]]) { return cover(id); }\nstruct Out {\n"];
    for (int i = 0; i < 8; i++) [source appendFormat:@"float4 c%d [[color(%d)]];\n", i, i];
    [source appendString:@"};\nfragment Out f() { float4 c = 0.4; return {c, c, c, c, c, c, c, c}; }\n"];
    MTLRenderPipelineDescriptor *descriptor = renderDescriptor(library(source));
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    std::vector<id<MTLTexture>> images;
    for (NSUInteger i = 0; i < 8; i++) {
        descriptor.colorAttachments[i].pixelFormat = targets[i].format;
        descriptor.colorAttachments[i].writeMask = targets[i].mask;
        apply(targets[i].blend, descriptor.colorAttachments[i]);
        images.push_back(target(20, 12, targets[i].format));
        pass.colorAttachments[i].texture = images[i];
        pass.colorAttachments[i].loadAction = MTLLoadActionClear;
        pass.colorAttachments[i].storeAction = MTLStoreActionStore;
        pass.colorAttachments[i].clearColor = MTLClearColorMake(0.2, 0.2, 0.2, 0.2);
    }
    id<MTLRenderPipelineState> state = pipeline(descriptor);
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    for (size_t i = 0; i < 8; i++) {
        Color want = targets[i].want;
        expectPixels(images[i], [NSString stringWithFormat:@"attachment %zu, %s", i, formatOf(targets[i].format).name],
                     ^Color(int, int) { return want; }, 0.005f);
    }
}

CASE("blend.read-the-attachment") {
    // A fragment function that takes [[color(n)]] sees what earlier draws of the pass left, in order, also within one draw.
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id % 3); }
struct Pixel {
    float4 a [[color(0)]];
    float4 b [[color(1)]];
};
fragment Pixel f(Pixel old, constant float &added [[buffer(0)]]) { return {old.a * 2 + added, float4(old.a.x, old.b.xyz)}; }
)metal", ^(MTLRenderPipelineDescriptor *descriptor) { descriptor.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA32Float; });
    id<MTLTexture> a = target(33, 17), b = target(33, 17);
    MTLRenderPassDescriptor *pass = passTo(a, MTLClearColorMake(1, 2, 3, 4));
    pass.colorAttachments[1].texture = b;
    pass.colorAttachments[1].loadAction = MTLLoadActionClear;
    pass.colorAttachments[1].storeAction = MTLStoreActionStore;
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        for (float added : {1.f, 10.f}) {
            [encoder setFragmentBytes:&added length:4 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
        }
    });
    // Four layers: x -> 2x + 1, twice, then 2x + 10, twice.
    expectPixels(a, @"values", ^Color(int, int) { return {16 + 12 + 30, 32 + 12 + 30, 48 + 12 + 30, 64 + 12 + 30}; });
    expectPixels(b, @"history", ^Color(int, int) { return {24, 7, 3, 1}; });
}

CASE("blend.read-what-another-pipeline-drew") {
    // How paths are drawn: their triangles add up in one attachment, and a function that takes it as [[color(n)]] moves the sum on to
    // another and clears it for the next path.
    NSString *const triangles = @R"metal(
vertex float4 v(uint id [[vertex_id]], constant uint &first [[buffer(0)]]) {
    return float4(fract(float(first + id) * float2(0.7548777, 0.5698403)) * 3 - 1.5, 0, 1);   // spread evenly
}
fragment float4 f() { return 1; }
)metal";
    NSString *const collect = @R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id); }
struct Pixel {
    float4 coverage [[color(0)]];
    float4 sum [[color(1)]];
};
fragment Pixel f(Pixel old) { return {float4(0), old.sum + old.coverage}; }
)metal";
    constexpr uint32_t size = 160, paths = 100, vertices = 20 * 3;   // no sum past 2000, where a half ends to count
    void (^configure)(MTLRenderPipelineDescriptor *, bool) = ^(MTLRenderPipelineDescriptor *descriptor, bool adds) {
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatR16Float;
        descriptor.colorAttachments[1].pixelFormat = MTLPixelFormatRGBA32Float;
        if (!adds) return;
        descriptor.colorAttachments[0].blendingEnabled = YES;
        descriptor.colorAttachments[0].sourceRGBBlendFactor = descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOne;
        descriptor.colorAttachments[1].writeMask = MTLColorWriteMaskNone;
    };
    id<MTLRenderPipelineState> path = pipeline(triangles, ^(MTLRenderPipelineDescriptor *descriptor) { configure(descriptor, true); });
    id<MTLRenderPipelineState> next = pipeline(collect, ^(MTLRenderPipelineDescriptor *descriptor) { configure(descriptor, false); });
    // Moved on after every path, and once after all of them.
    std::vector<Color> sums[2];
    for (bool once : {false, true}) {
        id<MTLTexture> coverage = target(size, size, MTLPixelFormatR16Float), sum = target(size, size);
        MTLRenderPassDescriptor *pass = passTo(coverage);
        pass.colorAttachments[1].texture = sum;
        pass.colorAttachments[1].loadAction = MTLLoadActionClear;
        pass.colorAttachments[1].storeAction = MTLStoreActionStore;
        pass.colorAttachments[1].clearColor = MTLClearColorMake(0, 0, 0, 0);
        // Again and again, because a pass moves to tile memory once a few of its kind have shown how much they draw.
        for (int turn = 0; turn < 10; turn++) render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
            for (uint32_t i = 0; i < paths; i++) {
                const uint32_t first = i * vertices;
                [encoder setRenderPipelineState:path];
                [encoder setVertexBytes:&first length:4 atIndex:0];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:vertices];
                if (once && i + 1 < paths) continue;
                [encoder setRenderPipelineState:next];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            }
        });
        sums[once] = colors(sum);
    }
    size_t wrong = 0;
    for (size_t i = 0; i < sums[0].size(); i++) wrong += sums[0][i][0] != sums[1][i][0];
    require(!wrong, @"%zu of %zu pixels miss some of what was drawn before the function read them", wrong, sums[0].size());
    require(std::ranges::any_of(sums[1], [](const Color &color) { return color[0] > paths; }), @"nothing overlaps");
}

CASE("blend.raster-order") {
    if (!device.rasterOrderGroupsSupported) refused(@"rasterOrderGroupsSupported is NO");
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
vertex float4 v(uint id [[vertex_id]]) { return cover(id % 3); }
fragment void f(float4 position [[position]], uint primitive [[primitive_id]],
                texture2d<uint, access::read_write> history [[texture(0), raster_order_group(0)]]) {
    uint2 at = uint2(position.xy);
    history.write(uint4(history.read(at).x * 3 + primitive), at);
}
)metal", ^(MTLRenderPipelineDescriptor *descriptor) { descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid; });
    id<MTLTexture> history = texture(textureDescriptor(MTLPixelFormatR32Uint, 64, 64, anyUse));
    std::vector<uint32_t> ones(64 * 64, 1);
    fill(history, ones.data(), 4);
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.renderTargetWidth = pass.renderTargetHeight = 64;
    pass.defaultRasterSampleCount = 1;
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setFragmentTexture:history atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:10 * 3];
    });
    uint32_t want = 1;
    for (uint32_t i = 0; i < 10; i++) want = want * 3 + i;
    std::vector<uint32_t> left = read<uint32_t>(history);
    for (size_t i = 0; i < left.size(); i++)
        require(left[i] == want, @"(%zu, %zu) is %u, not %u: overlapping primitives ran out of order", i % 64, i / 64, left[i], want);
}
