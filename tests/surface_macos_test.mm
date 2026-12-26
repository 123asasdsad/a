// SPDX-License-Identifier: BSD-2-Clause-Patent
// The pixel buffers VtHost.cpp asks the guest for (VtSurface.h), made by the CoreVideo of the Mac this runs on: the surfaces a
// pool allocates from exactly that property list must be usable as the device's own buffers.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <initializer_list>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>

#include "../board/opd2515/package/qcom_iris/kernel/VtSurface.h"

using namespace vtwire;

// The pixel formats and colour keys a stream can ask for: video and full range, 8 and 10 bits, SDR and HDR (PQ, BT.2020).
struct Kind { const char *format; bool tenBit; const char *matrix, *primaries, *transfer; };
constexpr Kind Kinds[] = {
    {"420v", false, "ITU_R_709_2", nullptr, nullptr},
    {"420f", false, "ITU_R_709_2", "ITU_R_709_2", "ITU_R_709_2"},
    {"x420", true, "ITU_R_709_2", nullptr, nullptr},
    {"xf20", true, "ITU_R_2020", "ITU_R_2020", "SMPTE_ST_2084_PQ"},
};

static uint32_t fourcc(const char *s) { return uint32_t(s[0]) << 24 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 8 | uint32_t(s[3]); }

static bool fits(uint32_t width, uint32_t height, const Kind &kind) {
    const uint32_t rows = (height + 31) & ~31u;
    const SurfaceWish wish = {width, height, rows - height, fourcc(kind.format), kind.tenBit, true, kind.matrix, kind.primaries, kind.transfer, 0};
    static uint8_t bytes[1024];
    Plist *p = new Plist();
    const uint32_t n = p->write(surfaceAttributes(*p, wish), bytes, sizeof bytes);
    delete p;
    assert(n);
    NSDictionary *attributes = [NSPropertyListSerialization propertyListWithData:[NSData dataWithBytes:bytes length:n] options:0 format:nil error:nil];
    assert([attributes isKindOfClass:NSDictionary.class]);
    CVPixelBufferPoolRef pool = nullptr;
    CVPixelBufferRef buffer = nullptr;
    assert(CVPixelBufferPoolCreate(nullptr, nullptr, (__bridge CFDictionaryRef)attributes, &pool) == kCVReturnSuccess);
    assert(CVPixelBufferPoolCreatePixelBuffer(nullptr, pool, &buffer) == kCVReturnSuccess);
    IOSurfaceRef surface = CVPixelBufferGetIOSurface(buffer);
    assert(surface && IOSurfaceGetPlaneCount(surface) == 2 && IOSurfaceGetPixelFormat(surface) == fourcc(kind.format));
    SurfaceLayout s = {uint64_t(uintptr_t(IOSurfaceGetBaseAddress(surface))), IOSurfaceGetAllocSize(surface), {}, {}};
    for (size_t i = 0; i < 2; ++i) {
        s.offset[i] = uint64_t(uintptr_t(IOSurfaceGetBaseAddressOfPlane(surface, i))) - s.base;
        s.bytesPerRow[i] = IOSurfaceGetBytesPerRowOfPlane(surface, i);
    }
    const bool ok = deviceLayout(s, pictureStride(width, kind.tenBit), rows, pictureAllocation(width, height, kind.tenBit));
    if (!ok)
        std::printf("%ux%u %s: planes at %llu %llu, rows of %llu %llu, %llu bytes\n", width, height, kind.format, s.offset[0], s.offset[1],
                    s.bytesPerRow[0], s.bytesPerRow[1], s.size);
    CVPixelBufferRelease(buffer);
    CVPixelBufferPoolRelease(pool);
    return ok;
}

int main() {
    unsigned sizes = 0;
    for (const Kind &kind : Kinds)
        for (uint32_t step = 96; step <= 4096; step += step < 1300 ? 14 : 122)
            for (const uint32_t width : {step, step + 1})
                for (const uint32_t height : {96u, 240u, 241u, 360u, 426u, 479u, 480u, 540u, 720u, 1079u, 1080u, 1440u, 2160u, 2161u}) {
                    @autoreleasepool { assert(fits(width, height, kind)); }
                    ++sizes;
                }
    @autoreleasepool { for (const Kind &kind : Kinds) assert(fits(854, 480, kind)); }
    std::printf("PASS: surface_macos_test (%u pictures: sizes, odd ones too, in 420v/420f/x420/xf20: CoreVideo's surfaces hold the device's buffer)\n", sizes);
    return 0;
}
