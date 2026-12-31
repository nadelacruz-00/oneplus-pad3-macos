// SPDX-License-Identifier: BSD-2-Clause-Patent
// The display on the USB-C port (Sm8750DpClient.h) as IOMobileFramebuffer wants it told.
#pragma once
#include <Sm8750DpClient.h>
#include "../Sm8750Dpu/Sm8750DpuFlipClient.h"
#include "GopCompose.h"

namespace gopexternal {

// Published while nothing is plugged in.
inline Sm8750DpDisplay nothing(uint32_t firstTimingId)
{
    Sm8750DpDisplay d;
    d.count = 1;
    d.modes[0] = {{1920, 88, 44, 148, 1080, 4, 5, 36, 148500, false, false}, firstTimingId, 60u << 16};   // CTA-861's 1080p60
    return d;
}

constexpr uint32_t hertz(const Sm8750DpDisplay::Mode &m) { return (m.refresh + 0x8000) >> 16; }

// EDID's word for the vendor's three letters.
constexpr uint32_t vendorNumber(const char (&v)[4]) { return (v[0] & 31u) << 10 | (v[1] & 31u) << 5 | (v[2] & 31u); }

struct Size {
    uint32_t width = 0, height = 0;
    bool operator==(const Size &) const = default;
    constexpr Size with(Size o) const { return {width > o.width ? width : o.width, height > o.height ? height : o.height}; }
};
constexpr Size sizeOf(const Sm8750DpDisplay::Mode &m) { return {m.timing.width, m.timing.height}; }

// SkyLight (macOS 27.3) offers frames wider than 2048 only to a display of 3840 or more, but a HiDPI desktop of every other timing. So a
// smaller display's native modes are listed a second time at twice the size: the hardware stays in the mode, and the GPU halves the frame.
// A column less than twice: SkyLight picks the default desktop by its density, and of two equal ones the wider frame, which has to stay
// the native one. The desktop's own width it rounds up.
constexpr uint32_t kDoubled = 1u << 16;   // in the timing's ID, above all of Sm8750Dp's
constexpr bool doubles(const Sm8750DpDisplay &d, const Sm8750DpDisplay::Mode &m)
{
    return d.modes[0].timing.width < 3840 && sizeOf(m) == sizeOf(d.modes[0]);
}
// The mode an ID stands for, either way.
inline const Sm8750DpDisplay::Mode *findMode(const Sm8750DpDisplay &d, uint32_t id)
{
    for (uint32_t i = 0; i < d.count; ++i) {
        const Sm8750DpDisplay::Mode &m = d.modes[i];
        if (m.id == id || (doubles(d, m) && (m.id | kDoubled) == id)) return &m;
    }
    return nullptr;
}

// The size told of a mode under ID.
constexpr Size told(Size mode, uint32_t id) { return id & kDoubled ? Size{2 * mode.width - 1, 2 * mode.height} : mode; }
// The ID M is told under after the one before: a doubled desktop stays one.
constexpr uint32_t follow(const Sm8750DpDisplay &d, const Sm8750DpDisplay::Mode &m, uint32_t before)
{
    return m.id | (doubles(d, m) ? before & kDoubled : 0);
}

// The pipes of this output do not scale: a frame of another size than the mode's is drawn again by the GPU (Sm8750GpuScale.h). macOS makes
// up the desktops it offers from these limits. Beyond a half its filter of 2 x 2 pixels would leave some out; it enlarges as far as the
// panel's pipes do. 6400 x 3600 is a desktop of 3200 x 1800 in HiDPI. A smaller display's end at its doubled timings: SkyLight makes up
// the desktop of exactly twice the native size where they allow it, hides it, and then takes the doubled timing's for a duplicate.
constexpr uint32_t kShrink = 2, kEnlarge = 4;
constexpr Size sourceLimit(const Sm8750DpDisplay &d)
{
    Size limit = doubles(d, d.modes[0]) ? Size{} : Size{6400, 3600};
    for (uint32_t i = 0; i < d.count; ++i) limit = limit.with(told(sizeOf(d.modes[i]), doubles(d, d.modes[i]) ? kDoubled : 0));
    return limit;
}

// A frame of another size than the mode's, or of a format the pipes do not read, is flipped only as the picture the GPU drew of it.
constexpr bool needsPicture(bool sameSize, uint32_t plainFormat) { return !sameSize || !sm8750DpuReads(plainFormat); }
// What the picture is to the DPU, whose codes it has.
constexpr uint32_t pictureFormat(uint32_t plainFormat)
{
    return plainFormat == gopcompose::kFormatW30R || plainFormat == gopcompose::kFormatW40A ? gopcompose::kFormatW30R : gopcompose::kFormatBGRA;
}
enum class Picture : uint8_t { NotNeeded, Drawn, Later, Never };
// What becomes of a job. One not settled is brought again at the next tick (Pipeline::retryJob), and the frame before stays.
struct Fate {
    bool flips, settled;
};
constexpr Fate fate(bool scans, bool finished, Picture picture)
{
    if (!scans) return {false, true};   // the output's start brings the frame again
    if (!finished || picture == Picture::Later) return {false, false};
    return {picture != Picture::Never, picture == Picture::Never};
}
// Whether a job tells if a frame is still to come: the pointer alone, once shown, does not.
constexpr bool tells(bool pointerOnly, bool settled) { return !pointerOnly || !settled; }

// What the GPU draws those frames into: two in turn, as the display reads one until it has taken the next.
template <class Buffer> struct Pictures {
    Size size;
    Buffer *buffer[2] = {};
    unsigned next = 0;

    // The one nobody reads, or null when there is no memory. make(size): a new one, which holds a reference of the caller.
    template <class Make> Buffer *take(Size wanted, Make make)
    {
        if (!(size == wanted)) release();
        size = wanted;
        if (!buffer[next]) buffer[next] = make(wanted);
        return buffer[next];
    }
    // What became of it. The hardware may still take one whose latch was missed, so nobody draws into that memory again.
    void offered(uint32_t result)
    {
        if (result == kSm8750DpuFlipShown) next ^= 1;
        else if (result == kSm8750DpuFlipLatch) drop(buffer[next]);
    }
    void release()
    {
        for (Buffer *&b : buffer) drop(b);
        size = {};
    }

private:
    static void drop(Buffer *&b)
    {
        if (b) b->release();
        b = nullptr;
    }
};

// WindowServer keeps a display's arrangement and mode under its UUID; Apple's drivers too make it of the EDID's identity.
inline void uuid(const Sm8750DpDisplay &d, char (&out)[37])
{
    const uint32_t vendor = vendorNumber(d.vendor), size = uint32_t(d.widthMm) << 16 | d.heightMm;
    const uint32_t words[4] = {vendor << 16 | d.product, d.serial, uint32_t(d.week) << 24 | uint32_t(d.year) << 8, size};
    char *c = out;
    for (unsigned i = 0; i < 32; ++i) {
        if (i == 8 || i == 12 || i == 16 || i == 20) *c++ = '-';
        *c++ = "0123456789ABCDEF"[words[i / 8] >> (28 - 4 * (i % 8)) & 15];
    }
    *c = 0;
}

}  // namespace gopexternal
