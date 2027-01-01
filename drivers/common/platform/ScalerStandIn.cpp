// SPDX-License-Identifier: BSD-2-Clause-Patent
// Stand-in for the three symbols of AppleM2ScalerCSCDriver that IOMobileGraphicsFamily refers to (26C91). The driver itself is for a
// scaler this SoC does not have; the class of its name that WindowServer looks for is the GPU driver's (Sm8750Mirror.h).
#include <IOKit/IOService.h>

// For IOAVHandler, which only Apple's display coprocessor makes: its init() fails without a scheduler, as without memory for one.
class IOAsynchronousScheduler {
public:
    static IOAsynchronousScheduler *ioAsynchronousScheduler(int (*)(void *, void *, void *, void *));
    IOReturn startThreadWithAction(int (*)(void *, void *, void *, void *), unsigned *, void *, void *, void *, void *);
};

IOAsynchronousScheduler *IOAsynchronousScheduler::ioAsynchronousScheduler(int (*)(void *, void *, void *, void *)) {return nullptr;}
IOReturn IOAsynchronousScheduler::startThreadWithAction(int (*)(void *, void *, void *, void *), unsigned *, void *, void *, void *, void *)
{
    return kIOReturnUnsupported;
}

// 32.32 fixed point, rounded towards zero: IOMFB::matrix_multiply's.
struct Fx64_t {
    int64_t value;
    Fx64_t multiply(Fx64_t) const;
};

Fx64_t Fx64_t::multiply(Fx64_t by) const {return {int64_t(__int128(value) * by.value / (__int128(1) << 32))};}
