// SPDX-License-Identifier: BSD-2-Clause-Patent
#define GPU_HOST_TEST 1
#include "A830PowerFakes.h"

/* The kernel's side of Sm8750Rpmh.c, which nothing here votes through. */
extern "C" {
int sm8750_rpmh_write_batch(uint32_t,const struct sm8750_rpmh_cmd *,unsigned) {return 1;}
}
#include "A830RsccSnap.h"
#include "tests/CmdDbImage.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::vector<uint8_t> makeCmdDb()
{
    static const CmdDbImageEntry arc[] = {{"cx.lvl", 0x30000u, nullptr, 0}, {"gmxc.lvl", 0x300d0u, nullptr, 0}};
    static const CmdDbImageEntry vrm[] = {{"ldod2", 0x42e00u, nullptr, 0}, {"smpd4", 0x40400u, nullptr, 0}};
    static const CmdDbImageEntry bcm[] = {{"MC0", 0x50000u, nullptr, 0}, {"SH0", 0x50004u, nullptr, 0}, {"ACV", 0x50068u, nullptr, 0}};
    std::vector<uint8_t> db(Sm8750CmdDbBytes);
    cmd_db_image_slave(db.data(), Sm8750CmdDbSlaveArc, arc, 2);
    cmd_db_image_slave(db.data(), Sm8750CmdDbSlaveVrm, vrm, 2);
    cmd_db_image_slave(db.data(), Sm8750CmdDbSlaveBcm, bcm, 3);
    return db;
}

static void testDecode()
{
    const std::vector<uint8_t> db = makeCmdDb();
    const auto named = [](const uint8_t *from, uint32_t addr, const char *expected) {
        char name[13];
        a830_rscc_fmt::resourceName(from, addr, name);
        return std::strcmp(name, expected) == 0;
    };
    CHECK(named(db.data(), 0x30000u, "cx.lvl") && named(db.data(), 0x30004u, "?"));
    CHECK(named(db.data(), 0x300d0u, "gmxc.lvl"));
    CHECK(named(db.data(), 0x50000u, "MC0"));
    CHECK(named(db.data(), 0x42e00u, "ldod2") && named(db.data(), 0x42e04u, "ldod2+0x4"));
    CHECK(named(db.data(), 0x42e08u, "ldod2+0x8") && named(db.data(), 0x42e10u, "?"));
    CHECK(named(db.data(), 0x59999u, "?") && named(nullptr, 0x30000u, "?"));
}

static void testSlumberCaptureOrderingAndFormatting()
{
    resetAll();
    // Seed GPU RSCC v3.0 (ver 3.0 -> 0x00030000), 10 TCSes, 8 cmds/TCS.
    gHw.at(A830PowerWinRscc, 0x0000u) = 0x00030000u;
    gHw.at(A830PowerWinRscc, 0x0004u) = 0x01000001u;
    gHw.at(A830PowerWinRscc, 0x000Cu) = (8u << 27) | 10u;
    gHw.at(A830PowerWinRscc, R(A8XX_RSCC_RSC_STATUS0_DRV0)) = A830_RSCC_SLEEP_DONE;
    gHw.at(A830PowerWinRscc, R(A8XX_RSCC_SEQ_BUSY_DRV0)) = 0u;
    gHw.at(A830PowerWinRscc, 0x0D00u) = 0x7u;
    gHw.at(A830PowerWinRscc, 0x0D04u) = 0x0u;

    // Populate TCS0 (3 slots) and TCS1 (2 slots) + TCS2..9 empty; enough slots to force line wrapping.
    const uint32_t stride = A830_RSCC_REG_BYTE(A8XX_RSCC_TCS_STRIDE);
    const uint32_t addrs[8] = {0x30000u, 0x300d0u, 0x50000u, 0x50004u, 0x50068u, 0x42e00u, 0x42e04u, 0x40400u};
    const uint32_t datas[8] = {0x3u, 0x0u, 0x60004001u, 0x40000000u, 0x40000004u, 0x370u, 0x1u, 0x36cu};
    for (uint32_t t = 0; t < 4; ++t) {
        const uint32_t tb = 0x0D00u + stride * t;
        gHw.at(A830PowerWinRscc, tb + 0x24u) = 0x1010000u; // AMC TCS: disabled slots must not appear in sleep-dis
        gHw.at(A830PowerWinRscc, tb + 0x28u) = 1u;
        gHw.at(A830PowerWinRscc, tb + 0x2Cu) = (t < 3) ? 0xffu : 0x3u;
        for (uint32_t c = 0; c < 8; ++c) {
            const uint32_t cb = tb + 24u * c;
            gHw.at(A830PowerWinRscc, cb + 0x34u) = 0x00010108u;
            gHw.at(A830PowerWinRscc, cb + 0x38u) = addrs[c];
            gHw.at(A830PowerWinRscc, cb + 0x3Cu) = datas[c];
            gHw.at(A830PowerWinRscc, cb + 0x40u) = 0x00010100u;
        }
    }
    // Non-AMC TCS5 (e=0x0) with one programmed disabled slot at c=1 (cx.lvl=0x0) -> captured in sleep-dis.
    {
        const uint32_t tb5 = 0x0D00u + stride * 5u;
        gHw.at(A830PowerWinRscc, tb5 + 0x24u) = 0u;
        gHw.at(A830PowerWinRscc, tb5 + 0x28u) = 1u;
        gHw.at(A830PowerWinRscc, tb5 + 0x2Cu) = 0u;
        const uint32_t cb1 = tb5 + 24u * 1u;
        gHw.at(A830PowerWinRscc, cb1 + 0x38u) = 0x30000u;
        gHw.at(A830PowerWinRscc, cb1 + 0x3Cu) = 0x0u;
    }

    // Track exact log index of rsccSleep and cxPowerOff to verify capture happens strictly between them.
    size_t hwAtRsccSleep = size_t(-1);
    size_t hwAtCxPowerOff = size_t(-1);
    gOps.during = [&](const std::string &op) {
        if (op == "rsccSleep") hwAtRsccSleep = gHw.log.size();
        else if (op == "cxPowerOff") hwAtCxPowerOff = gHw.log.size();
    };

    A830PowerState power;
    A830PowerConfig cfg;
    cfg.slumber = A830SlumberFull;
    CHECK(power.init(cfg, gIo, gPowerEnv, gPowerOps) == kIOReturnSuccess);
    power.start(2, 2);

    A830PowerState::SuspendInfo info{};
    CHECK(power.suspend(&info) == kIOReturnSuccess);
    CHECK(hwAtRsccSleep != size_t(-1) && hwAtCxPowerOff != size_t(-1) && hwAtRsccSleep < hwAtCxPowerOff);

    bool sawPrepZero = false, sawPrepNonzero = false;
    for (const auto &c : gOps.calls) {
        if (c == "hfi:33:00000000:00000000") sawPrepZero = true;
        if (c == "hfi:33:ffff0002:00000002") sawPrepNonzero = true;
    }
    CHECK(sawPrepZero && !sawPrepNonzero);

    // Ensure capture reads occurred after rsccSleep and ZERO RSCC reads occurred after cxPowerOff.
    bool sawDrvIdBetween = false;
    for (size_t i = hwAtRsccSleep; i < hwAtCxPowerOff; ++i) {
        if (!gHw.log[i].write && gHw.log[i].window == A830PowerWinRscc && gHw.log[i].offset == 0x0000u)
            sawDrvIdBetween = true;
    }
    CHECK(sawDrvIdBetween);
    for (size_t i = hwAtCxPowerOff; i < gHw.log.size(); ++i) {
        CHECK(gHw.log[i].window != A830PowerWinRscc);
    }

    const A830RsccSnap &snap = power.lastRsccSnap();
    CHECK(snap.valid);
    CHECK(snap.ver_major == 3 && snap.ver_minor == 0);
    CHECK(snap.tcs_count == 10 && snap.ncpt == 8);
    CHECK(snap.slot_count == 26); // 3*8 + 2
    CHECK(snap.slots[0].addr == 0x30000u && snap.slots[0].data == 0x3u);
    CHECK(snap.slots[2].addr == 0x50000u && snap.slots[2].data == 0x60004001u);
    CHECK(snap.disabled_slot_count == 1u);
    CHECK(snap.disabled_slots[0].tcs == 5u && snap.disabled_slots[0].cmd == 1u);
    CHECK(snap.disabled_slots[0].addr == 0x30000u && snap.disabled_slots[0].data == 0x0u);

    const std::vector<uint8_t> db = makeCmdDb();
    std::vector<std::string> lines;
    a830FormatRsccSnap(&snap, db.data(), 1, A830RsccMaxNoteBody,
                       [](void *ctx, const char *line) {
                           static_cast<std::vector<std::string> *>(ctx)->emplace_back(line);
                       },
                       &lines);
    CHECK(lines.size() >= 6);
    bool sawCx = false, sawMc0 = false, sawVrm = false, sawDis = false, sawAmcDis = false;
    for (const auto &l : lines) {
        // Every console line with "Sm8750Gpu: " prefix (11 bytes) must stay <= 254 bytes.
        CHECK(11u + l.size() <= 254u);
        if (l.find("cx.lvl(0x30000)=0x3") != std::string::npos) sawCx = true;
        if (l.find("MC0(0x50000)=0x60004001") != std::string::npos) sawMc0 = true;
        if (l.find("ldod2+0x4(0x42e04)=0x1") != std::string::npos) sawVrm = true;
        if (l.find("gpu-rsc suspend 1 sleep-dis (1.0): tcs5[1] cx.lvl(0x30000)=0x0") != std::string::npos) sawDis = true;
        if (l.find("sleep-dis") != std::string::npos && l.find("tcs3[") != std::string::npos) sawAmcDis = true;
    }
    CHECK(sawCx && sawMc0 && sawVrm && sawDis && !sawAmcDis);
}

int main()
{
    testDecode();
    testSlumberCaptureOrderingAndFormatting();
    std::printf("gpu rscc-dump host tests: %u checks passed\n", gChecks);
    return 0;
}
