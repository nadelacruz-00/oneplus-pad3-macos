// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cstdlib>

static void check(bool pass, const char *message) {
    if (pass) return;
    fprintf(stderr, "%s\n", message);
    std::exit(1);
}

static void checkEncoding(Class cls, Protocol *protocol, SEL sel) {
    Method method = class_getInstanceMethod(cls, sel);
    const char *expected = protocol_getMethodDescription(protocol, sel, YES, YES).types;
    if (!expected) expected = protocol_getMethodDescription(protocol, sel, NO, YES).types;
    check(expected && method && !strcmp(expected, method_getTypeEncoding(method)), sel_getName(sel));
}

int main() {
    @autoreleasepool {
        Class cls = objc_allocateClassPair(QueryFixture.class, "NativeMetalQueryFixture", 0);
        check(cls != Nil, "device test class allocation");
        installAnswers(cls);
        objc_registerClassPair(cls);
        id device = [cls new];
        checkEncoding(cls, @protocol(MTLDevice), @selector(supportsFamily:));
        checkEncoding(cls, @protocol(MTLDevice), @selector(supportsTextureSampleCount:));
        checkEncoding(cls, @protocol(MTLDevice), @selector(supportsCounterSampling:));
        checkEncoding(cls, objc_getProtocol("MTLDeviceSPI"), sel_registerName("supportsTextureWriteRoundingMode:"));
        checkEncoding(cls, objc_getProtocol("MTLDeviceSPI"), sel_registerName("newSharedEventWithOptions:"));
        checkEncoding(cls, @protocol(MTLDevice), sel_registerName("supportsPlacementSparse"));
        check([device supportsFamily:MTLGPUFamilyApple3] && ![device supportsFamily:MTLGPUFamilyApple4], "family answers");
        check([device supportsTextureSampleCount:4] && ![device supportsTextureSampleCount:2], "sample-count answers");
        SEL rounding = sel_registerName("supportsTextureWriteRoundingMode:");
        auto roundingMode = (BOOL (*)(id, SEL, NSInteger))class_getMethodImplementation(cls, rounding);
        check(roundingMode(device, rounding, -1) && !roundingMode(device, rounding, 0), "signed argument forwarding");
        for (auto point : {MTLCounterSamplingPointAtStageBoundary, MTLCounterSamplingPointAtDrawBoundary,
                           MTLCounterSamplingPointAtDispatchBoundary, MTLCounterSamplingPointAtTileDispatchBoundary,
                           MTLCounterSamplingPointAtBlitBoundary})
            check(![device supportsCounterSampling:point], "counter sampling requires an implementation");
        SEL sparse = sel_registerName("supportsPlacementSparse");
        auto placementSparse = (BOOL (*)(id, SEL))class_getMethodImplementation(cls, sparse);
        check(!placementSparse(device, sparse), "placement sparse requires an implementation");
    }
}
