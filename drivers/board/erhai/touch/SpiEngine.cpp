// SPDX-License-Identifier: BSD-2-Clause-Patent
// The SPI registers and their order follow spi-geni-qcom.c and qcom-geni-se.c in Linux 658c139dd9f3f51acd019545febb65f7a7956be2.
// That the FIFO is off, the 12 MHz (48 MHz by 4) and the stream were found on an OPD2413 by stmtc233 (#1130, #1172).
#include "SpiEngine.h"
#include <IOKit/IOService.h>

namespace erhaitouch {
namespace {
using namespace geni;
namespace board = sm8750touchboard;

constexpr unsigned kProtoSpi = 1;
constexpr unsigned kSpiCpha = 0x224, kSpiLoopback = 0x22c, kSpiCpol = 0x230, kSpiCsInvert = 0x24c, kSpiCs = 0x250, kSpiTransCfg = 0x25c,
                   kSpiWordLen = 0x268, kSpiTxLen = 0x26c, kSpiRxLen = 0x270, kSpiCmdDelay = 0x274, kSpiWordDelay = 0x278;
constexpr unsigned kSpiTx = 1, kSpiRx = 2;
// geni_se_config_packing(8 bits, 4 words, most significant bit first).
constexpr unsigned kPack0 = 0x7f8fe, kPack1 = 0xffefe;
// Overrun, illegal and failed command, FIFO read and write errors.
constexpr unsigned kMainErrors = 0xeu | 1u << 24 | 1u << 25 | 1u << 28 | 1u << 29;
constexpr unsigned kFrameUs = 20000;   // the longest one, 1025 bytes, takes 0.7 ms

// The fastest clock up to maxHz.
bool clockFor(const unsigned (&rates)[8], unsigned maxHz, unsigned &level, unsigned &divider) {
    unsigned best = 0;
    for (unsigned i = 0; i < 8; ++i) {
        const unsigned div = (rates[i] + maxHz - 1) / maxHz;
        if (!div || div > kClkDivMax || rates[i] / div <= best) continue;
        best = rates[i] / div;
        level = i;
        divider = div;
    }
    return best;
}
}  // namespace

int EngineBus::frame(touch_spi *bus, uint8_t first, const uint8_t *tx, uint8_t *rx, unsigned size) {
    auto &self = *static_cast<EngineBus *>(bus);
    ++self.frames;
    // A byte that is only clocked out precedes the answer.
    const unsigned head = rx ? 2 : 1;
    if (head + size > qupdma::txSize || !self.start()) return 0;
    uint8_t *out = self.dma.tx();
    bzero(out, head + size);
    out[0] = first;
    if (tx) memcpy(out + head, tx, size);
    if (!self.transfer(head + size, rx)) return 0;
    if (rx) self.dma.fetchRx(rx, head, size);
    return 1;
}

bool EngineBus::transfer(unsigned size, bool receive) {
    dma.sendTx(size);
    if (receive) dma.armRx();
    se.set(kMIrqClear, ~0u);
    se.set(kDmaTxIrqClr, ~0u);
    se.set(kDmaRxIrqClr, ~0u);
    se.set(kSpiTxLen, size);
    se.set(kSpiRxLen, receive ? size : 0);
    se.set(kMCmd0, (receive ? kSpiTx | kSpiRx : kSpiTx) << kOpcodeShift);
    if (receive) submitDma(se, false, qupdma::rxBus, size);
    submitDma(se, true, qupdma::txBus, size);
    // Polled: a report takes 45 us on the wire, and an interrupt would cost two switches of the thread.
    const uint64_t end = micros() + kFrameUs;
    for (bool late = false;; late = micros() >= end) {
        const unsigned sent = se.get(kDmaTxIrqStat), got = receive ? se.get(kDmaRxIrqStat) : unsigned(kDmaDone);
        if (((sent | got) & kDmaBusError) || (se.get(kMIrqStatus) & kMainErrors) || late) break;
        if (!(sent & got & kDmaDone) || (se.get(kGeniStatus) & kMCmdActive)) continue;
        if (receive && se.get(kDmaRxLenIn) != size) break;
        return true;
    }
    ++errors;
    char why[120];
    snprintf(why, sizeof(why), "%u bytes: main %#x, tx %#x, rx %#x, status %#x", size, se.get(kMIrqStatus), se.get(kDmaTxIrqStat),
             se.get(kDmaRxIrqStat), se.get(kGeniStatus));
    IOLog("ErhaiTouch: SPI engine: %s\n", why);
    owner->setProperty("TouchSpiEngine", why);
    dma.publishFault(owner);
    stop();
    failed = true;
    return false;
}

bool EngineBus::quiesce() {
    se.set(kSeIrqEn, 0);
    if (!cancel(se, kMCmdActive, kMCmdCtrl, kMIrqStatus, kMIrqClear)) return false;
    const unsigned active = se.get(kDmaDebug);
    return (!(active & kDmaTxActive) || resetDma(se, true)) && (!(active & kDmaRxActive) || resetDma(se, false));
}

void EngineBus::route(bool toEngine) {
    for (unsigned i = 0; i < 4; ++i)
        pin[i].regs[0] = touch_tlmm_gpio(pin[i].control, drive(i), !toEngine && i != TOUCH_SPI_MISO) | (toEngine ? 1u << 2 : 0);
    __builtin_arm_dsb(0xf);
}

bool EngineBus::start() {
    if (running || failed) return running;
    if (!se.open(board::engine, 0x4000) || !gcc.open(board::gcc, 0x60000)) return !(failed = true);
    const char *why = votes.set(gcc, true) ? setUp() : "no clock vote";
    owner->setProperty("TouchSpiEngine", why ? why : "running");
    if (why) {
        IOLog("ErhaiTouch: SPI engine: %s; the pins do it\n", why);
        votes.set(gcc, false);
        return !(failed = true);
    }
    route(true);
    return running = true;
}

const char *EngineBus::setUp() {
    unsigned off, rates[8], level = 0, divider = 0;
    if (!branchesOn(gcc, board::branches, off)) return "clock branch off";
    if (decodeFwRevision(se.get(kFwRevision)).protocol != kProtoSpi) return "not an SPI engine";
    if (!sourceRates(gcc, board::engine_rcg, rates) || !clockFor(rates, board::spiMaxHz, level, divider)) return "no source clock";
    if (!quiesce()) return "busy";
    if (!dma.prepare(owner, {board::smmu, board::smmu_size, board::wrapper_sid})) return "no DMA";
    const unsigned clock = kSerClkEnable | divider << kClkDivShift;
    const struct { unsigned offset, value; } writes[] = {
        {kGsiEventEn, 0}, {kCgcCtrl, se.get(kCgcCtrl) | kDefaultCgc}, {kDmaGeneralCfg, se.get(kDmaGeneralCfg) | kDmaCgcOn},
        {kOutputCtrl, kDefaultOutputCtrl}, {kForceDefault, 1}, {kMIrqEn, kMCommonIrqs}, {kSIrqEn, 0},
        {kDmaModeEn, se.get(kDmaModeEn) | kDmaModeOn}, {kTxPack0, kPack0}, {kTxPack1, kPack1}, {kRxPack0, kPack0}, {kRxPack1, kPack1},
        {kByteGran, 0}, {kSpiCpha, 0}, {kSpiCpol, 0}, {kSpiLoopback, 0}, {kSpiCsInvert, 0}, {kSpiCs, 0}, {kSpiTransCfg, 0},
        {kSpiWordLen, 8 - 4}, {kSpiCmdDelay, 0}, {kSpiWordDelay, 0}, {kClkSel, level}, {kSerMClkCfg, clock},
    };
    for (const auto &w : writes) se.set(w.offset, w.value);
    if (!(se.get(kDmaModeEn) & kDmaModeOn) || (se.get(kClkSel) & 7) != level || se.get(kSerMClkCfg) != clock) return "setup did not hold";
    return nullptr;
}

void EngineBus::stop() {
    failed = false;
    if (!running) return;
    running = false;
    route(false);
    // A DMA that does not end keeps its clocks; its memory is never given back.
    if (quiesce()) votes.set(gcc, false);
    else IOLog("ErhaiTouch: SPI engine: a DMA did not end\n");
}

}  // namespace erhaitouch
