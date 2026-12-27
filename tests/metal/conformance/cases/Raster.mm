// SPDX-License-Identifier: BSD-2-Clause-Patent
// The fixed steps between the vertex and the fragment function.
#import "../Gpu.h"
#include "../expect/Raster.h"

using expect::centre;
using expect::Triangle;

namespace {

NSString *const plain = @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float2 *points [[buffer(0)]]) { return place(points[id], 64); }
fragment float4 f(bool front [[front_facing]]) { return front ? float4(1, 0, 0, 1) : float4(0, 1, 0, 1); }
)metal";

NSString *const sheet = @R"metal(
vertex float4 v(uint id [[vertex_id]], constant float &depth [[buffer(0)]]) { return cover(id, depth); }
fragment float4 f(constant float4 &color [[buffer(0)]]) { return color; }
)metal";

MTLRenderPassDescriptor *depthPass(id<MTLTexture> depth, double clear) {
    return withDepth([MTLRenderPassDescriptor renderPassDescriptor], depth, clear);
}

id<MTLRenderPipelineState> depthOnly(NSString *source) {
    return pipeline(source, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatInvalid;
        descriptor.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
        descriptor.fragmentFunction = nil;
    });
}

}  // namespace

CASE("raster.cull-and-winding") {
    id<MTLRenderPipelineState> state = pipeline(plain);
    // The left triangle turns clockwise on the screen, the right one the other way.
    std::vector<Float2> points = {{4, 4}, {28, 4}, {4, 60}, {36, 4}, {36, 60}, {60, 4}};
    id<MTLBuffer> vertices = buffer(points);
    for (MTLWinding front : {MTLWindingClockwise, MTLWindingCounterClockwise})
        for (MTLCullMode cull : {MTLCullModeNone, MTLCullModeFront, MTLCullModeBack}) {
            id<MTLTexture> image = target(64, 64);
            render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) {
                [encoder setRenderPipelineState:state];
                [encoder setFrontFacingWinding:front];
                [encoder setCullMode:cull];
                [encoder setVertexBuffer:vertices offset:0 atIndex:0];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
            });
            std::vector<Color> drawn = colors(image);
            for (bool left : {true, false}) {
                bool isFront = left == (front == MTLWindingClockwise);
                bool isGone = cull != MTLCullModeNone && isFront == (cull == MTLCullModeFront);
                Color want = isGone ? Color{0, 0, 0, 0} : isFront ? Color{1, 0, 0, 1} : Color{0, 1, 0, 1};
                Color got = drawn[left ? 64 * 10 + 8 : 64 * 10 + 40];
                expect(got == want, @"winding %lu, cull mode %lu, %s triangle: %@, not %@", front, cull,
                       left ? "clockwise" : "counterclockwise", text(got), text(want));
            }
        }
}

CASE("raster.fill-lines") {
    id<MTLRenderPipelineState> state = pipeline(plain);
    std::vector<Float2> points = {{4.5, 4.5}, {58.5, 4.5}, {4.5, 58.5}};
    id<MTLBuffer> vertices = buffer(points);
    id<MTLTexture> image = target(64, 64);
    render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setTriangleFillMode:MTLTriangleFillModeLines];
        [encoder setVertexBuffer:vertices offset:0 atIndex:0];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    std::vector<Color> drawn = colors(image);
    for (int i = 8; i < 50; i++) {
        expect(drawn[size_t(4 * 64 + i)][3] == 1, @"the top edge is broken at x %d", i);
        expect(drawn[size_t(i * 64 + 4)][3] == 1, @"the left edge is broken at y %d", i);
    }
    expect(drawn[20 * 64 + 20][3] == 0, @"the inside is filled");
}

CASE("raster.scissor") {
    id<MTLRenderPipelineState> state = pipeline(sheet);
    MTLScissorRect rects[] = {{0, 0, 64, 64}, {3, 5, 40, 30}, {63, 63, 1, 1}, {10, 60, 54, 4}};
    __block std::vector<MTLScissorRect> used(rects, rects + 4);
    id<MTLTexture> image = target(64, 64);
    render(passTo(image, MTLClearColorMake(9, 9, 9, 9)), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        float depth = 0;
        [encoder setVertexBytes:&depth length:4 atIndex:0];
        for (size_t i = 0; i < used.size(); i++) {
            Color color = {float(i), 0, 0, 1};
            [encoder setScissorRect:used[i]];
            [encoder setFragmentBytes:&color length:16 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    });
    expectPixels(image, @"scissors", ^Color(int x, int y) {
        Color color{};
        for (size_t i = 0; i < used.size(); i++) {
            const MTLScissorRect &r = used[i];
            if (NSUInteger(x) >= r.x && NSUInteger(x) < r.x + r.width && NSUInteger(y) >= r.y && NSUInteger(y) < r.y + r.height)
                color = {float(i), 0, 0, 1};
        }
        return color;
    });
}

CASE("raster.viewport-and-depth-range") {
    id<MTLRenderPipelineState> state = depthOnly(sheet);
    id<MTLDepthStencilState> always = depthTest(MTLCompareFunctionAlways, true);
    MTLViewport viewports[] = {{0, 0, 32, 64, 0, 1}, {32, 0, 32, 32, 0.25, 0.75}, {32, 32, 16, 32, 1, 0}, {50, 40, 5, 7, 0.5, 0.5}};
    __block std::vector<MTLViewport> used(viewports, viewports + 4);
    id<MTLTexture> depth = target(64, 64, MTLPixelFormatDepth32Float);
    const float z = 0.25;
    render(depthPass(depth, 0.875), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setDepthStencilState:always];
        [encoder setVertexBytes:&z length:4 atIndex:0];
        for (const MTLViewport &viewport : used) {
            [encoder setViewport:viewport];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        }
    });
    std::vector<float> drawn = depths(depth);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            double want = 0.875;
            for (const MTLViewport &v : used)
                if (x >= v.originX && x < v.originX + v.width && y >= v.originY && y < v.originY + v.height)
                    want = v.znear + (v.zfar - v.znear) * z;
            float got = drawn[size_t(y * 64 + x)];
            require(fabs(got - want) < 1e-6, @"the depth at (%d, %d) is %g, not %g", x, y, got, want);
        }
}

CASE("raster.viewport-array") {
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
struct Out {
    float4 position [[position]];
    uint viewport [[viewport_array_index]];
    float which [[flat]];
};
vertex Out v(uint id [[vertex_id]], uint instance [[instance_id]]) { return {cover(id), instance, float(instance)}; }
fragment float4 f(Out in [[stage_in]]) { return float4(in.which, in.viewport, 0, 1); }
)metal", ^(MTLRenderPipelineDescriptor *descriptor) { descriptor.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle; });
    __block std::vector<MTLViewport> viewports;
    __block std::vector<MTLScissorRect> scissors;
    for (NSUInteger i = 0; i < 16; i++) {
        viewports.push_back({double(i % 4 * 16), double(i / 4 * 16), 16, 16, 0, 1});
        scissors.push_back({i % 4 * 16 + 1, i / 4 * 16, 15, 16 - i});
    }
    id<MTLTexture> image = target(64, 64);
    render(passTo(image, MTLClearColorMake(99, 0, 0, 0)), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder setViewports:viewports.data() count:16];
        [encoder setScissorRects:scissors.data() count:16];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3 instanceCount:16];
    });
    expectPixels(image, @"sixteen viewports", ^Color(int x, int y) {
        int i = y / 16 * 4 + x / 16;
        if (x % 16 == 0 || y % 16 >= 16 - i) return {99, 0, 0, 0};
        return {float(i), float(i), 0, 1};
    });
}

namespace {

NSString *const layered = @R"metal(
struct Out {
    float4 position [[position]];
    uint layer [[render_target_array_index]];
    float which [[flat]];
};
vertex Out v(uint id [[vertex_id]], uint instance [[instance_id]]) { return {cover(id), instance, float(instance + 1)}; }
fragment float4 f(Out in [[stage_in]]) { return float4(in.which, in.layer, 0, 1); }
)metal";

}  // namespace

CASE("raster.layers") {
    id<MTLRenderPipelineState> state = pipeline(layered, ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
    });
    struct {
        MTLTextureType type;
        NSUInteger layers;
        const char *name;
    } kinds[] = {{MTLTextureType2DArray, 5, "2D array"}, {MTLTextureTypeCube, 6, "cube"}, {MTLTextureType3D, 7, "3D"}};
    for (auto &kind : kinds) {
        MTLTextureDescriptor *descriptor = textureDescriptor(MTLPixelFormatRGBA32Float, 16, 16);
        descriptor.textureType = kind.type;
        if (kind.type == MTLTextureType2DArray) descriptor.arrayLength = kind.layers;
        if (kind.type == MTLTextureType3D) descriptor.depth = kind.layers;
        id<MTLTexture> image = texture(descriptor);
        MTLRenderPassDescriptor *pass = passTo(image, MTLClearColorMake(50, 0, 0, 0));
        pass.renderTargetArrayLength = kind.layers;
        NSUInteger drawn = kind.layers - 1;                // the last layer is only cleared
        render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3 instanceCount:drawn];
        });
        bool volume = kind.type == MTLTextureType3D;
        std::vector<Color> planes = volume ? colors(image) : std::vector<Color>();
        for (NSUInteger layer = 0; layer < kind.layers; layer++) {
            std::vector<Color> pixels = volume ? std::vector<Color>(planes.begin() + layer * 256, planes.begin() + (layer + 1) * 256)
                                               : colors(image, 0, layer);
            expectPixels(pixels, 16, [NSString stringWithFormat:@"%s, layer %lu", kind.name, layer], ^Color(int, int) {
                if (layer == drawn) return {50, 0, 0, 0};
                return {float(layer + 1), float(layer), 0, 1};
            });
        }
    }
}

CASE("raster.vertex-amplification") {
    if (![device supportsVertexAmplificationCount:2]) refused(@"supportsVertexAmplificationCount:2 is NO");
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
struct Out {
    float4 position [[position]];
    uint layer [[render_target_array_index]];
    float view [[flat]];
    float shared [[flat]];
};
vertex Out v(uint id [[vertex_id]], ushort view [[amplification_id]], ushort views [[amplification_count]]) {
    float4 position = cover(id);
    return {position, 0, float(view), float(views)};
}
fragment float4 f(Out in [[stage_in]]) { return float4(in.view, in.layer, in.shared, 1); }
)metal", ^(MTLRenderPipelineDescriptor *descriptor) {
        descriptor.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
        descriptor.maxVertexAmplificationCount = 2;
    });
    MTLTextureDescriptor *descriptor = textureDescriptor(MTLPixelFormatRGBA32Float, 16, 16);
    descriptor.textureType = MTLTextureType2DArray;
    descriptor.arrayLength = 3;
    id<MTLTexture> image = texture(descriptor);
    MTLRenderPassDescriptor *pass = passTo(image, MTLClearColorMake(50, 50, 50, 50));
    pass.renderTargetArrayLength = 3;
    render(pass, ^(id<MTLRenderCommandEncoder> encoder) {
        MTLVertexAmplificationViewMapping mappings[] = {{0, 2}, {0, 0}};
        [encoder setRenderPipelineState:state];
        [encoder setVertexAmplificationCount:2 viewMappings:mappings];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    Color wanted[] = {{1, 0, 2, 1}, {50, 50, 50, 50}, {0, 2, 2, 1}};
    for (NSUInteger layer = 0; layer < 3; layer++) {
        Color want = wanted[layer];
        expectPixels(colors(image, 0, layer), 16, [NSString stringWithFormat:@"layer %lu", layer], ^Color(int, int) { return want; });
    }
}

CASE("raster.clip-distances") {
    id<MTLRenderPipelineState> state = pipeline(@R"metal(
struct Out {
    float4 position [[position]];
    float distances [[clip_distance]][3];
};
vertex Out v(uint id [[vertex_id]]) {
    float2 pixel = float2(id == 1 ? 128 : 0, id == 2 ? 128 : 0);
    return {place(pixel, 64), {pixel.x - 10.25f, 50.25f - pixel.y, 90.25f - pixel.x - pixel.y}};
}
fragment float4 f() { return 1; }
)metal");
    id<MTLTexture> image = target(64, 64);
    render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) {
        [encoder setRenderPipelineState:state];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    });
    expectPixels(image, @"three planes", ^Color(int x, int y) {
        double cx = x + 0.5, cy = y + 0.5;
        float kept = cx >= 10.25 && cy <= 50.25 && cx + cy <= 90.25;
        return {kept, kept, kept, kept};
    });
}

namespace {

// Depth runs from -0.5 at the left edge of the image to 1.5 at the right.
NSString *const ramp = @R"metal(
vertex float4 v(uint id [[vertex_id]]) {
    float2 pixel = float2(id == 1 ? 128 : 0, id == 2 ? 128 : 0);
    return place(pixel, 64, pixel.x / 32 - 0.5);
}
)metal";

}  // namespace

CASE("raster.depth-clip-and-clamp") {
    id<MTLRenderPipelineState> state = depthOnly(ramp);
    id<MTLDepthStencilState> always = depthTest(MTLCompareFunctionAlways, true);
    for (MTLDepthClipMode mode : {MTLDepthClipModeClip, MTLDepthClipModeClamp}) {
        id<MTLTexture> depth = target(64, 64, MTLPixelFormatDepth32Float);
        render(depthPass(depth, 0.5), ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder setDepthStencilState:always];
            [encoder setDepthClipMode:mode];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        std::vector<float> drawn = depths(depth);
        for (int x = 0; x < 64; x++) {
            double z = (x + 0.5) / 32 - 0.5;
            double want = z >= 0 && z <= 1 ? z : mode == MTLDepthClipModeClamp ? fmin(fmax(z, 0), 1) : 0.5;
            float got = drawn[size_t(20 * 64 + x)];
            expect(fabs(got - want) < 1e-5, @"%s: the depth at x %d is %g, not %g", mode == MTLDepthClipModeClip ? "clip" : "clamp", x, got,
                   want);
        }
    }
}

CASE("raster.depth-bias") {
    id<MTLRenderPipelineState> level = depthOnly(sheet), slope = depthOnly(ramp);
    id<MTLDepthStencilState> always = depthTest(MTLCompareFunctionAlways, true);
    struct {
        bool sloped;
        float constant, slope, clamp;
        double added;
    } biases[] = {
        {false, 4096, 0, 0, 4096 * 0x1p-25},               // a unit is the last place of the depth 0.25
        {false, -4096, 0, 0, -4096 * 0x1p-25},
        {true, 0, 2, 0, 2 / 32.},
        {true, 0, 2, 0.01f, 0.01},
        {true, 0, -2, -0.01f, -0.01},
    };
    for (auto &bias : biases) {
        id<MTLTexture> depth = target(64, 64, MTLPixelFormatDepth32Float);
        id<MTLRenderPipelineState> state = bias.sloped ? slope : level;
        float constant = bias.constant, scale = bias.slope, clamp = bias.clamp, z = 0.25;
        render(depthPass(depth, 0), ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder setDepthStencilState:always];
            [encoder setVertexBytes:&z length:4 atIndex:0];
            [encoder setDepthBias:constant slopeScale:scale clamp:clamp];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        int x = 24;                                        // where the ramp is at 0.265625
        double want = (bias.sloped ? (x + 0.5) / 32 - 0.5 : z) + bias.added;
        float got = depths(depth)[size_t(10 * 64 + x)];
        expect(fabs(got - want) < 2e-6, @"bias %g, slope scale %g, clamp %g: the depth is %.7g, not %.7g", constant, scale, clamp, got, want);
    }
}

CASE("raster.guard-band") {
    // Triangles that reach far outside the image, by an amount that still has exact edges in it.
    id<MTLRenderPipelineState> state = pipeline(plain);
    for (double reach : {1024., 8192., 32768.}) {
        Triangle triangle = {{{-reach, 32.25}, {reach, 32.25}, {32.25, -reach}}};
        std::vector<Float2> points;
        for (expect::Position point : triangle) points.push_back({float(point.x), float(point.y)});
        id<MTLBuffer> vertices = buffer(points);
        id<MTLTexture> image = target(64, 64);
        render(passTo(image), ^(id<MTLRenderCommandEncoder> encoder) {
            [encoder setRenderPipelineState:state];
            [encoder setVertexBuffer:vertices offset:0 atIndex:0];
            [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        });
        std::vector<Color> drawn = colors(image);
        for (int i = 0; i < 64 * 64; i++) {
            bool want = covers(triangle, centre(i % 64, i / 64)), got = drawn[size_t(i)][3] == 1;
            if (want == got) continue;
            mismatch(@"corners %g away: (%d, %d) is %s", reach, i % 64, i / 64, got ? "drawn" : "missing");
            break;
        }
    }
}
