// SPDX-License-Identifier: BSD-2-Clause-Patent
// The serial engine behind the controller's pins, QUPv3_1 SE4. Its FIFO is off for good (GENI_IF_DISABLE_RO), so every frame is a
// DMA. A frame it does not take goes over the pins as GPIO, as in the boot menu.
#pragma once
#include "TouchBoard.h"
#include "TouchSpi.h"
#include "../../../soc/qup/QupDma.h"
#include "../../../soc/qup/QupEngine.h"

namespace erhaitouch {

struct EngineBus : sm8750touch::SpiBus {
    IOService *owner = nullptr;
    uint64_t frames = 0;      // asked for: the page a frame selected stays as long as no other frame follows
    uint32_t errors = 0;
    bool running = false;

    EngineBus() : SpiBus{} { engine = frame; }
    // For a system or display sleep: the pins are GPIO again and the clocks have no vote. The next frame starts it again.
    void stop();

private:
    geni::Region se{}, gcc{};
    qupdma::Domain dma{};
    geni::Votes votes{sm8750touchboard::vote_register, sm8750touchboard::wrapper_votes, sm8750touchboard::engine_vote,
                      sm8750touchboard::engine_votes, 0};
    bool failed = false;      // until the next stop()

    static int frame(touch_spi *bus, uint8_t first, const uint8_t *tx, uint8_t *rx, unsigned size);
    bool start();
    const char *setUp();
    bool transfer(unsigned size, bool receive);
    bool quiesce();
    void route(bool toEngine);
};

}  // namespace erhaitouch
