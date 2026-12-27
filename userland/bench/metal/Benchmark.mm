// SPDX-License-Identifier: BSD-2-Clause-Patent
// Where the time of Metal work goes, through the public API.
//
//   erhai-metal-bench [--driver BUNDLE] [submits | encoding | passes | memory | pipelines]...
//
// Without a section all of them run. --driver measures that driver bundle's device, loaded into this program only. A line has a name,
// the median, the 5th and 95th percentiles and the number of samples. Hold the GPU's clock still for numbers that are compared: the
// line "clock" times one fixed piece of arithmetic before and after each section, and moves when the clock does.
//
// Metal has no way to ask for the time of one render pass on a device without stage counters. "passes" therefore times command buffers
// of one and of five equal passes: each of the other four costs a quarter of the difference.
#import "MetalDevice.h"
#import <IOSurface/IOSurface.h>

#include <algorithm>
#include <array>
#include <spawn.h>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <vector>

extern char **environ;

namespace {

id<MTLDevice> device;
id<MTLCommandQueue> queue;

[[noreturn]] void quit(NSString *what, NSError *error = nil) {
    fprintf(stderr, "%s: %s\n", what.UTF8String, error.localizedDescription.UTF8String ?: "no reason given");
    exit(1);
}

double now() { return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) / 1e9; }     // the clock of GPUStartTime
double threadTime() { return double(clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)) / 1e9; }
double processTime() {
    rusage usage;
    getrusage(RUSAGE_SELF, &usage);
    auto seconds = [](timeval time) { return double(time.tv_sec) + double(time.tv_usec) / 1e6; };
    return seconds(usage.ru_utime) + seconds(usage.ru_stime);
}

class Samples {
public:
    void add(double value) { values.push_back(value); }
    double at(double part) {
        std::sort(values.begin(), values.end());
        return values[std::min(values.size() - 1, size_t(part * double(values.size())))];
    }
    double median() { return at(0.5); }
    void print(const std::string &name, double unit, const char *symbol) {
        printf("%-58s %10.2f %s   %10.2f %10.2f   n %zu\n", name.c_str(), median() * unit, symbol, at(0.05) * unit, at(0.95) * unit, values.size());
        fflush(stdout);
    }

private:
    std::vector<double> values;
};

NSString *const shaders = @R"metal(
#include <metal_stdlib>
using namespace metal;

constant uint seed [[function_constant(0)]];

kernel void touch(device uint *words [[buffer(0)]], uint at [[thread_position_in_grid]]) { words[at] += 1; }

// 256 bytes a thread. Nothing it reads adds up to the number it looks for, which the compiler does not know.
kernel void readAll(device const uint4 *words [[buffer(0)]], device uint *found [[buffer(1)]], uint at [[thread_position_in_grid]]) {
    uint4 sum = 0;
    for (uint i = 0; i < 16; i++) sum ^= words[at * 16 + i];
    if (all(sum == uint4(0x9e3779b9))) found[0] = at;
}
kernel void writeAll(device uint4 *words [[buffer(0)]], uint at [[thread_position_in_grid]]) {
    for (uint i = 0; i < 16; i++) words[at * 16 + i] = uint4(at);
}

kernel void arithmetic(device uint *words [[buffer(0)]], uint at [[thread_position_in_grid]]) {
    uint value = at;
    for (uint i = 0; i < 4096; i++) value = value * 1664525 + 1013904223;
    words[at] = value;
}

kernel void seededKernel(device float4 *values [[buffer(0)]], texture2d<float> image [[texture(0)]], uint at [[thread_position_in_grid]]) {
    float4 sum = values[at];
    for (uint i = 0; i < 16; i++) {
        sum = fma(sum, float4(seed & 255, 1, 2, 3), image.read(uint2(at + i, seed >> 20)));
        if (sum.x > float(i)) sum.yz = sin(sum.xy) + exp2(sum.wz);
    }
    values[at] = sum;
}

struct Varyings {
    float4 position [[position]];
    float2 place;
};
vertex Varyings sheet(uint id [[vertex_id]]) {
    float2 corner = float2(id == 1 ? 2 : 0, id == 2 ? 2 : 0);
    return {float4(corner.x * 2 - 1, 1 - corner.y * 2, 0, 1), corner};
}
vertex Varyings dot_(uint id [[vertex_id]], constant float4 *places [[buffer(0)]]) {
    float4 place = places[0];
    float2 corner = float2(id == 1 || id == 3, id >= 2);
    return {float4((place.xy + corner * place.zw) * 2 - 1, 0, 1), corner};
}
constexpr sampler closest(filter::nearest, address::clamp_to_edge);
constexpr sampler smooth(filter::linear, address::clamp_to_edge);

fragment float4 plain(constant float4 &color [[buffer(0)]]) { return color; }
fragment float4 textured(Varyings in [[stage_in]], texture2d<float> image [[texture(0)]], constant float4 &tint [[buffer(0)]]) {
    return image.sample(closest, in.place) * tint;
}
fragment float4 seeded(Varyings in [[stage_in]], texture2d<float> image [[texture(0)]]) {
    return image.sample(smooth, in.place + float2(float(seed & 1023) / 1024)) * float(seed >> 24);
}
fragment float4 over(Varyings in [[stage_in]], texture2d<float> image [[texture(0)]], constant float4 &tint [[buffer(0)]],
                     float4 below [[color(0)]]) {
    float4 above = image.sample(closest, in.place) * tint;
    return above + below * (1 - above.w);
}
fragment float4 blur(Varyings in [[stage_in]], texture2d<float> image [[texture(0)]], constant float4 &step [[buffer(0)]]) {
    const float weights[5] = {0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216};
    float4 sum = image.sample(smooth, in.place) * weights[0];
    for (int i = 1; i < 5; i++)
        sum += (image.sample(smooth, in.place + step.xy * i) + image.sample(smooth, in.place - step.xy * i)) * weights[i];
    return sum;
}
fragment float4 video(Varyings in [[stage_in]], texture2d<float> luma [[texture(0)]], texture2d<float> chroma [[texture(1)]]) {
    float y = 1.1644 * (luma.sample(smooth, in.place).x - 0.0627);
    float2 c = chroma.sample(smooth, in.place).xy - 0.502;
    return float4(y + 1.7927 * c.y, y - 0.2132 * c.x - 0.5329 * c.y, y + 2.1124 * c.x, 1);
}
)metal";

id<MTLLibrary> library() {
    static id<MTLLibrary> made;
    if (made) return made;
    NSError *error;
    made = [device newLibraryWithSource:shaders options:nil error:&error];
    if (!made) quit(@"the shaders do not compile", error);
    return made;
}

id<MTLFunction> function(NSString *name, uint32_t seed = 0) {
    NSError *error;
    MTLFunctionConstantValues *values = [MTLFunctionConstantValues new];
    [values setConstantValue:&seed type:MTLDataTypeUInt atIndex:0];
    id<MTLFunction> made = [library() newFunctionWithName:name constantValues:values error:&error];
    if (!made) quit(name, error);
    return made;
}

id<MTLComputePipelineState> computePipeline(id<MTLFunction> kernel) {
    NSError *error;
    id<MTLComputePipelineState> made = [device newComputePipelineStateWithFunction:kernel error:&error];
    if (!made) quit(kernel.name, error);
    return made;
}

struct Target {
    MTLPixelFormat format = MTLPixelFormatBGRA8Unorm;
    NSUInteger samples = 1;
    bool blends = false;
};
id<MTLRenderPipelineState> renderPipeline(id<MTLFunction> vertex, id<MTLFunction> fragment, Target target = {}) {
    MTLRenderPipelineDescriptor *descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = vertex;
    descriptor.fragmentFunction = fragment;
    descriptor.rasterSampleCount = target.samples;
    descriptor.colorAttachments[0].pixelFormat = target.format;
    descriptor.colorAttachments[0].blendingEnabled = target.blends;
    descriptor.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    descriptor.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    NSError *error;
    id<MTLRenderPipelineState> made = [device newRenderPipelineStateWithDescriptor:descriptor error:&error];
    if (!made) quit(fragment.name, error);
    return made;
}

id<MTLBuffer> buffer(NSUInteger bytes) { return [device newBufferWithLength:bytes options:MTLResourceStorageModeShared]; }

id<MTLTexture> image(NSUInteger width, NSUInteger height, MTLPixelFormat format = MTLPixelFormatBGRA8Unorm, NSUInteger samples = 1) {
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:width height:height mipmapped:NO];
    descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.sampleCount = samples;
    if (samples > 1) descriptor.textureType = MTLTextureType2DMultisample;
    id<MTLTexture> made = [device newTextureWithDescriptor:descriptor];
    if (!made) quit(@"no texture");
    return made;
}

// A picture as an application shares it with the compositor.
id<MTLTexture> surfaceImage(NSUInteger width, NSUInteger height) {
    NSDictionary *properties = @{(id)kIOSurfaceWidth: @(width), (id)kIOSurfaceHeight: @(height), (id)kIOSurfaceBytesPerElement: @4,
                                 (id)kIOSurfacePixelFormat: @(uint32_t('BGRA'))};
    IOSurfaceRef surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
    MTLTextureDescriptor *descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:width height:height
                                                                                      mipmapped:NO];
    descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    descriptor.storageMode = MTLStorageModeShared;
    id<MTLTexture> made = [device newTextureWithDescriptor:descriptor iosurface:surface plane:0];
    if (!made) quit(@"no texture of a surface");
    CFRelease(surface);
    return made;
}

void finish(id<MTLCommandBuffer> commands) {
    [commands commit];
    [commands waitUntilCompleted];
    if (commands.status != MTLCommandBufferStatusCompleted) quit(@"a command buffer failed", commands.error);
}

double gpuTime(id<MTLCommandBuffer> commands) { return commands.GPUEndTime - commands.GPUStartTime; }

void clockCheck() {
    static id<MTLComputePipelineState> state = computePipeline(function(@"arithmetic"));
    static id<MTLBuffer> words = buffer(65536 * 4);
    Samples times;
    for (int i = 0; i < 12; i++) {
        @autoreleasepool {
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
            [encoder setComputePipelineState:state];
            [encoder setBuffer:words offset:0 atIndex:0];
            [encoder dispatchThreads:MTLSizeMake(65536, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [encoder endEncoding];
            finish(commands);
            if (i >= 4) times.add(gpuTime(commands));      // the first ones wake the clock
        }
    }
    times.print("clock", 1e3, "ms");
}

// ---- submits: one small dispatch, committed and waited for

void submits() {
    id<MTLComputePipelineState> state = computePipeline(function(@"touch"));
    id<MTLBuffer> words = buffer(256);
    for (useconds_t pause : {0u, 8333u}) {                 // back to back, and once a frame at 120 Hz
        std::string rhythm = pause ? "submit once a frame, " : "submit back to back, ";
        Samples total, record, commit, start, busy, wake, cpu;
        double cpuBefore = processTime();
        const int rounds = pause ? 300 : 3000;
        for (int i = 0; i < rounds; i++) {
            @autoreleasepool {
                double began = now();
                id<MTLCommandBuffer> commands = [queue commandBuffer];
                id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
                [encoder setComputePipelineState:state];
                [encoder setBuffer:words offset:0 atIndex:0];
                [encoder dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                [encoder endEncoding];
                double recorded = now();
                [commands commit];
                double committed = now();
                [commands waitUntilCompleted];
                double ended = now();
                total.add(ended - began);
                record.add(recorded - began);
                commit.add(committed - recorded);
                start.add(commands.GPUStartTime - recorded);
                busy.add(gpuTime(commands));
                wake.add(ended - commands.GPUEndTime);
            }
            if (pause) usleep(pause);
        }
        cpu.add((processTime() - cpuBefore) / rounds);
        total.print(rhythm + "total", 1e6, "us");
        record.print(rhythm + "record", 1e6, "us");
        commit.print(rhythm + "commit returns", 1e6, "us");
        start.print(rhythm + "commit to GPU start", 1e6, "us");
        busy.print(rhythm + "GPU", 1e6, "us");
        wake.print(rhythm + "GPU end to return", 1e6, "us");
        cpu.print(rhythm + "CPU of the process", 1e6, "us");
    }
}

// ---- encoding: what one more draw or dispatch costs

void perCommand(const std::string &name, int count, void (^record)(id<MTLCommandBuffer>, int count)) {
    Samples recording, process, gpu;
    for (int i = 0; i < 25; i++) {
        @autoreleasepool {
            double cpuBefore = processTime(), before = threadTime();
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            record(commands, count);
            [commands commit];
            double recorded = threadTime() - before;
            [commands waitUntilCompleted];
            if (commands.status != MTLCommandBufferStatusCompleted) quit(@(name.c_str()), commands.error);
            if (i < 5) continue;
            recording.add(recorded / count);
            process.add((processTime() - cpuBefore) / count);
            gpu.add(gpuTime(commands) / count);
        }
    }
    recording.print(name + ", this thread", 1e6, "us");
    process.print(name + ", the process", 1e6, "us");
    gpu.print(name + ", GPU", 1e6, "us");
}

void encoding() {
    id<MTLRenderPipelineState> first = renderPipeline(function(@"dot_"), function(@"textured"));
    id<MTLRenderPipelineState> second = renderPipeline(function(@"dot_"), function(@"textured"), {.blends = true});
    id<MTLTexture> target = image(1024, 1024), one = image(64, 64), other = image(64, 64);
    id<MTLBuffer> places = buffer(4096 * 16);
    float *place = static_cast<float *>(places.contents);
    for (int i = 0; i < 4096; i++) {
        place[i * 4] = float(i % 64) / 64;
        place[i * 4 + 1] = float(i / 64) / 64;
        place[i * 4 + 2] = place[i * 4 + 3] = 1 / 128.f;
    }
    enum Change { Nothing, Offset, Bytes, Texture, Pipeline };
    const char *names[] = {"draw", "draw, new buffer offset", "draw, new bytes", "draw, new texture", "draw, new pipeline"};
    for (Change change : {Nothing, Offset, Bytes, Texture, Pipeline})
        perCommand(names[change], 4000, ^(id<MTLCommandBuffer> commands, int count) {
            MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
            pass.colorAttachments[0].texture = target;
            pass.colorAttachments[0].loadAction = MTLLoadActionClear;
            pass.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
            float tint[4] = {1, 1, 1, 1};
            [encoder setRenderPipelineState:first];
            [encoder setVertexBuffer:places offset:0 atIndex:0];
            [encoder setFragmentTexture:one atIndex:0];
            [encoder setFragmentBytes:tint length:16 atIndex:0];
            for (int i = 0; i < count; i++) {
                switch (change) {
                case Nothing: break;
                case Offset: [encoder setVertexBufferOffset:NSUInteger(i) * 16 atIndex:0]; break;
                case Bytes: tint[0] = float(i); [encoder setFragmentBytes:tint length:16 atIndex:0]; break;
                case Texture: [encoder setFragmentTexture:i % 2 ? one : other atIndex:0]; break;
                case Pipeline: [encoder setRenderPipelineState:i % 2 ? first : second]; break;
                }
                [encoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            }
            [encoder endEncoding];
        });

    id<MTLComputePipelineState> touch = computePipeline(function(@"touch"));
    id<MTLBuffer> words = buffer(256 * 256);
    for (bool dependent : {true, false})
        for (bool concurrent : {false, true}) {
            if (dependent && concurrent) continue;
            const char *name = dependent ? "dispatch on what the last one wrote" : concurrent ? "dispatch, concurrent" : "dispatch, independent";
            perCommand(name, 2000, ^(id<MTLCommandBuffer> commands, int count) {
                id<MTLComputeCommandEncoder> encoder =
                    [commands computeCommandEncoderWithDispatchType:concurrent ? MTLDispatchTypeConcurrent : MTLDispatchTypeSerial];
                [encoder setComputePipelineState:touch];
                [encoder setBuffer:words offset:0 atIndex:0];
                for (int i = 0; i < count; i++) {
                    if (!dependent) [encoder setBufferOffset:NSUInteger(i % 256) * 256 atIndex:0];
                    [encoder dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                }
                [encoder endEncoding];
            });
        }
}

// ---- passes: what one more render pass costs the GPU

struct Pass {
    id<MTLTexture> target;
    id<MTLRenderPipelineState> state = nil;
    id<MTLTexture> image = nil, second = nil;
    MTLLoadAction load = MTLLoadActionDontCare;
    int layers = 1;
    id<MTLTexture> resolve = nil;
    MTLScissorRect damage = {};
    std::array<float, 4> bytes = {0.5, 0.5, 0.5, 0.5};
};

void encode(id<MTLCommandBuffer> commands, const Pass &pass) {
    MTLRenderPassDescriptor *descriptor = [MTLRenderPassDescriptor renderPassDescriptor];
    descriptor.colorAttachments[0].texture = pass.target;
    descriptor.colorAttachments[0].loadAction = pass.load;
    descriptor.colorAttachments[0].storeAction = pass.resolve ? MTLStoreActionMultisampleResolve : MTLStoreActionStore;
    descriptor.colorAttachments[0].resolveTexture = pass.resolve;
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:descriptor];
    if (pass.state) {
        [encoder setRenderPipelineState:pass.state];
        if (pass.image) [encoder setFragmentTexture:pass.image atIndex:0];
        if (pass.second) [encoder setFragmentTexture:pass.second atIndex:1];
        [encoder setFragmentBytes:&pass.bytes length:16 atIndex:0];
        if (pass.damage.width) [encoder setScissorRect:pass.damage];
        for (int i = 0; i < pass.layers; i++) [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [encoder endEncoding];
}

void perPass(const std::string &name, const std::vector<Pass> &chain) {
    Samples one, alone;
    for (int i = 0; i < 25; i++) {
        double times[2];
        for (int several : {0, 1}) {
            @autoreleasepool {
                id<MTLCommandBuffer> commands = [queue commandBuffer];
                for (int copy = 0; copy < (several ? 5 : 1); copy++)
                    for (const Pass &pass : chain) encode(commands, pass);
                finish(commands);
                times[several] = gpuTime(commands);
            }
        }
        if (i < 5) continue;
        alone.add(times[0]);
        one.add((times[1] - times[0]) / 4);
    }
    one.print(name, 1e3, "ms");
    alone.print(name + ", in a buffer of its own", 1e3, "ms");
}

void passes() {
    constexpr NSUInteger width = 3392, height = 2400;      // the panel's
    id<MTLFunction> sheet = function(@"sheet"), textured = function(@"textured"), blur = function(@"blur");
    id<MTLRenderPipelineState> copying = renderPipeline(sheet, textured), blurring = renderPipeline(sheet, blur);
    id<MTLRenderPipelineState> blending = renderPipeline(sheet, textured, {.blends = true}), reading = renderPipeline(sheet, function(@"over"));
    id<MTLRenderPipelineState> smoothing = renderPipeline(sheet, textured, {.samples = 4});
    id<MTLRenderPipelineState> playing = renderPipeline(sheet, function(@"video"));
    id<MTLTexture> screen = image(width, height), surface = surfaceImage(width, height), picture = image(width, height);
    id<MTLTexture> shared = surfaceImage(width, height), half = image(width / 2, height / 2), halfToo = image(width / 2, height / 2);
    id<MTLTexture> quarter = image(width / 4, height / 4), quarterToo = image(width / 4, height / 4);
    id<MTLTexture> luma = image(1920, 1080, MTLPixelFormatR8Unorm), chroma = image(960, 540, MTLPixelFormatRG8Unorm);
    id<MTLCommandBuffer> clears = [queue commandBuffer];
    for (id<MTLTexture> used in @[screen, surface, picture, shared, half, halfToo, quarter, quarterToo, luma, chroma])
        encode(clears, {.target = used, .load = MTLLoadActionClear});
    finish(clears);

    perPass("clear and store", {{.target = screen, .load = MTLLoadActionClear}});
    perPass("load and store", {{.target = screen, .load = MTLLoadActionLoad}});
    perPass("clear and store, surface", {{.target = surface, .load = MTLLoadActionClear}});
    perPass("copy", {{.target = screen, .state = copying, .image = picture}});
    perPass("copy, from a surface", {{.target = screen, .state = copying, .image = shared}});
    perPass("copy, from a surface to a surface", {{.target = surface, .state = copying, .image = shared}});
    perPass("8 layers, blended", {{.target = surface, .state = blending, .image = picture, .load = MTLLoadActionClear, .layers = 8}});
    perPass("8 layers, reading the attachment", {{.target = surface, .state = reading, .image = picture, .load = MTLLoadActionClear, .layers = 8}});
    perPass("a tenth redrawn, surface", {{.target = surface, .state = blending, .image = picture, .load = MTLLoadActionLoad,
                                          .damage = {1000, 700, 1072, 758}}});
    perPass("1080p video scaled up, surface", {{.target = surface, .state = playing, .image = luma, .second = chroma}});
    perPass("9-tap blur, half size", {{.target = half, .state = blurring, .image = halfToo, .bytes = {2.f / width, 0, 0, 0}}});
    perPass("6-pass blur", {{.target = half, .state = blurring, .image = picture, .bytes = {1.f / width, 0, 0, 0}},
                            {.target = quarter, .state = blurring, .image = half, .bytes = {0, 2.f / height, 0, 0}},
                            {.target = quarterToo, .state = blurring, .image = quarter, .bytes = {4.f / width, 0, 0, 0}},
                            {.target = quarter, .state = blurring, .image = quarterToo, .bytes = {0, 4.f / height, 0, 0}},
                            {.target = halfToo, .state = blurring, .image = quarter, .bytes = {4.f / width, 4.f / height, 0, 0}},
                            {.target = screen, .state = blurring, .image = halfToo, .bytes = {2.f / width, 0, 0, 0}}});
    perPass("4 samples, resolved", {{.target = image(width / 2, height / 2, MTLPixelFormatBGRA8Unorm, 4), .state = smoothing, .image = picture,
                                     .load = MTLLoadActionClear, .resolve = half}});
}

// ---- memory: how fast the CPU and the GPU reach a large buffer in each storage mode

void memory() {
    constexpr NSUInteger bytes = 128 << 20;
    id<MTLComputePipelineState> reading = computePipeline(function(@"readAll")), writing = computePipeline(function(@"writeAll"));
    id<MTLBuffer> found = buffer(4);
    const auto run = [&](id<MTLComputePipelineState> state, id<MTLBuffer> words) {
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:state];
        [encoder setBuffer:words offset:0 atIndex:0];
        [encoder setBuffer:found offset:0 atIndex:1];
        [encoder dispatchThreads:MTLSizeMake(bytes / 256, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [encoder endEncoding];
        finish(commands);
        return bytes / gpuTime(commands);
    };
    const struct {
        const char *name;
        MTLResourceOptions options;
    } modes[] = {{"shared", MTLResourceStorageModeShared},
                 {"shared, write combined", MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined},
                 {"private", MTLResourceStorageModePrivate}};
    for (const auto &mode : modes) {
        id<MTLBuffer> words = [device newBufferWithLength:bytes options:mode.options];
        if (!words) quit(@"no buffer");
        Samples gpuReads, gpuWrites, cpuReads;
        for (int i = 0; i < 15; i++) {
            @autoreleasepool {
                const double wrote = run(writing, words), read = run(reading, words);
                if (i < 5) continue;                       // the first ones wake the clock
                gpuWrites.add(wrote);
                gpuReads.add(read);
                if (mode.options & MTLResourceStorageModePrivate) continue;
                const auto *word = static_cast<const uint64_t *>(words.contents);
                uint64_t sum = 0;
                const double began = now();
                for (size_t at = 0; at < bytes / sizeof *word; at++) sum += word[at];
                asm volatile("" : : "r"(sum));             // which somebody needs
                cpuReads.add(bytes / (now() - began));
            }
        }
        const std::string name = std::string("buffer, ") + mode.name;
        gpuReads.print(name + ": GPU reads", 1e-9, "GB/s");
        gpuWrites.print(name + ": GPU writes", 1e-9, "GB/s");
        if (!(mode.options & MTLResourceStorageModePrivate)) cpuReads.print(name + ": CPU reads what it wrote", 1e-9, "GB/s");
    }
}

// ---- pipelines: compiled for the first time, again in this process, and again in another one

void onePipeline(bool render, uint32_t seed, Samples &specializing, Samples &building) {
    @autoreleasepool {
        double began = now();
        id<MTLFunction> made = function(render ? @"seeded" : @"seededKernel", seed);
        double specialized = now();
        static id<MTLFunction> sheet = function(@"sheet");
        double ready = now();
        if (render) renderPipeline(sheet, made);
        else computePipeline(made);
        building.add(now() - ready);
        specializing.add(specialized - began);
    }
}

void pipelines(uint32_t seed, const std::string &when) {
    for (bool render : {false, true}) {
        std::string name = render ? "render pipeline, " : "compute pipeline, ";
        Samples specializing, building;
        for (uint32_t i = 0; i < 20; i++) onePipeline(render, seed + i, specializing, building);
        specializing.print(name + when + ", constants", 1e3, "ms");
        building.print(name + when + ", state", 1e3, "ms");
    }
}

void pipelinesHereAndElsewhere(const char *program, NSString *driver) {
    double began = now();
    library();
    Samples compiling;
    compiling.add(now() - began);
    compiling.print("library from source", 1e3, "ms");
    uint32_t seed = uint32_t(clock_gettime_nsec_np(CLOCK_REALTIME) / 1000);   // which nothing compiled before had
    pipelines(seed, "first");
    pipelines(seed, "again");
    std::string again = std::to_string(seed);
    std::vector<const char *> arguments = {program};
    if (driver) arguments.insert(arguments.end(), {"--driver", driver.UTF8String});
    arguments.insert(arguments.end(), {"--seed", again.c_str(), nullptr});
    pid_t process;
    int status, error = posix_spawn(&process, program, nullptr, nullptr, const_cast<char **>(arguments.data()), environ);
    if (error || waitpid(process, &status, 0) != process || status) quit(@"the second process failed");
}

}  // namespace

int main(int argc, char **argv) {
    @autoreleasepool {
        NSString *driver;
        std::vector<std::string> sections;
        const char *seed = nullptr;
        for (int i = 1; i < argc; i++) {
            std::string argument = argv[i];
            if (argument == "--driver" && i + 1 < argc) driver = @(argv[++i]);
            else if (argument == "--seed" && i + 1 < argc) seed = argv[++i];
            else sections.push_back(argument);
        }
        NSString *problem;
        device = openMetalDevice(driver, &problem);
        if (!device) quit(problem);
        queue = [device newCommandQueue];
        if (seed) {
            library();
            pipelines(uint32_t(strtoul(seed, nullptr, 10)), "another process");
            return 0;
        }
        if (sections.empty()) sections = {"submits", "encoding", "passes", "memory", "pipelines"};
        printf("device %s\n%-58s %10s      %10s %10s\n", device.name.UTF8String, "", "median", "5%", "95%");
        for (const std::string &section : sections) {
            clockCheck();
            if (section == "submits") submits();
            else if (section == "encoding") encoding();
            else if (section == "passes") passes();
            else if (section == "memory") memory();
            else if (section == "pipelines") pipelinesHereAndElsewhere(NSBundle.mainBundle.executablePath.UTF8String, driver);
            else quit([NSString stringWithFormat:@"there is no section %s", section.c_str()]);
        }
        clockCheck();
        return 0;
    }
}
