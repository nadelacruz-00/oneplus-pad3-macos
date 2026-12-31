/* SPDX-License-Identifier: MIT */
#include "Sm8750Rpmh.h"
#include "Sm8750RpmhVote.h"

int Sm8750RpmhResourcesParse(const uint8_t *db, Sm8750RpmhResources *out)
{
    static const char *const arcs[] = {"gfx.lvl", "mx.lvl", "cx.lvl", "gmxc.lvl", "gbx.lvl"};
    static const char *const bcms[] = {"SH0", "MC0", "ACV", "CN0"};
    if (!out)
        return Sm8750RpmhArgument;
    *out = (Sm8750RpmhResources){0};
    Sm8750CmdDbArc *arc[] = {&out->gfx, &out->mx, &out->cx, &out->gmxc, &out->gbx};
    Sm8750CmdDbBcm *bcm[] = {&out->sh0, &out->mc0, &out->acv, &out->cn0};
    for (unsigned i = 0; i < 5; i++) {
        int rc = sm8750_cmd_db_arc(db, arcs[i], arc[i]);
        int optional = i >= 3 && (rc == Sm8750CmdDbNotFound || rc == Sm8750CmdDbNoLevel);
        /* One ARC under two names is malformed (the author's PKX110 build refused mx == cx). */
        for (unsigned j = 0; !rc && j < i; j++)
            if (arc[j]->addr == arc[i]->addr)
                rc = Sm8750CmdDbCorrupt;
        if (rc && !optional) {
            out->failed = Sm8750RpmhResGfx + i;
            return rc;
        }
    }
    for (unsigned i = 0; i < 4; i++) {
        int rc = sm8750_cmd_db_bcm(db, bcms[i], bcm[i]);
        if (!rc && ((i < 3 && !bcm[i]->unit) || (i < 2 && !bcm[i]->width)))
            rc = Sm8750CmdDbCorrupt;
        for (unsigned j = 0; !rc && j < i; j++)
            if (bcm[j]->addr == bcm[i]->addr)
                rc = Sm8750CmdDbCorrupt;
        if (rc) {
            out->failed = Sm8750RpmhResSh0 + i;
            return rc;
        }
    }
    return Sm8750RpmhOk;
}

/* --- levels and encoding ------------------------------------------------------------------ */

static int arc_usable(const Sm8750CmdDbArc *arc)
{
    return arc && arc->count && arc->count <= Sm8750CmdDbMaxLevels;
}

int Sm8750RpmhArcEnableLevel(const Sm8750CmdDbArc *arc, uint32_t *hlvl)
{
    if (!arc_usable(arc) || !hlvl)
        return Sm8750RpmhArgument;
    for (uint32_t h = 0; h < arc->count; h++) {
        if (arc->vlvl[h] && arc->vlvl[h] != Sm8750RpmhRetention) {
            *hlvl = h;
            return Sm8750RpmhOk;
        }
    }
    return Sm8750CmdDbNoLevel;
}

int Sm8750RpmhArcTop(const Sm8750CmdDbArc *arc, uint32_t *hlvl)
{
    uint32_t top = 0;
    if (!arc_usable(arc) || !hlvl)
        return Sm8750RpmhArgument;
    for (uint32_t h = 1; h < arc->count; h++)
        if (arc->vlvl[h] > arc->vlvl[top])
            top = h;
    if (!arc->vlvl[top])
        return Sm8750CmdDbNoLevel;
    *hlvl = top;
    return Sm8750RpmhOk;
}

uint32_t Sm8750BcmCommand(int commit, int valid, uint32_t x, uint32_t y)
{
    return (commit ? 1u << 30 : 0) | (valid ? 1u << 29 : 0) | (x & Sm8750RpmhBcmVoteMask) << 14 |
        (y & Sm8750RpmhBcmVoteMask);
}

int Sm8750RpmhRailRequest(const Sm8750RpmhResources *res, uint32_t mx_hlvl, uint32_t cx_hlvl, int raise,
    Sm8750RpmhRequest *out)
{
    if (!res || !out || !arc_usable(&res->mx) || !arc_usable(&res->cx) || mx_hlvl >= res->mx.count ||
        cx_hlvl >= res->cx.count)
        return Sm8750RpmhArgument;
    Sm8750RpmhCmd mx = {res->mx.addr, mx_hlvl}, cx = {res->cx.addr, cx_hlvl};
    *out = (Sm8750RpmhRequest){0};
    out->cmd[0] = raise ? mx : cx;          /* MX never below CX: raise MX first, lower CX first */
    out->cmd[1] = raise ? cx : mx;
    out->count = 2;
    out->wait_mask = 3;
    return Sm8750RpmhOk;
}

typedef enum { GmuTable, HostVote } BcmUse;

/* bcm-voter.c bcm_aggregate: a rate through a node of `bytes` width, in the BCM's units. */
static uint32_t bcm_vote(const Sm8750CmdDbBcm *bcm, uint64_t kbps, uint32_t bytes)
{
    uint64_t vote = kbps * bcm->width / bytes;
    if (kbps && !vote)                      /* qcom_bw_div: what is needed never rounds to nothing */
        vote = 1;
    if (vote) {
        vote = vote * 1000 / bcm->unit;
        if (!vote)
            vote = 1;
    }
    return vote > Sm8750RpmhBcmVoteMask ? Sm8750RpmhBcmVoteMask : (uint32_t)vote;
}

/* {SH0, MC0, ACV} for one bandwidth, in one of the two encodings of ARCHITECTURE 4.3.2. average: of all channels. */
static int ddr_request(const Sm8750RpmhResources *res, uint64_t average, uint32_t peak, BcmUse use, Sm8750RpmhRequest *out)
{
    if (!res || !out)
        return Sm8750RpmhArgument;
    const Sm8750CmdDbBcm *bcm[3] = {&res->sh0, &res->mc0, &res->acv};
    static const uint32_t buswidth[2] = {Sm8750RpmhSh0BusWidth, Sm8750RpmhMc0BusWidth};
    for (unsigned i = 0; i < 3; i++)
        if (!bcm[i]->addr || (i < 2 && !bcm[i]->unit))
            return Sm8750RpmhArgument;
    *out = (Sm8750RpmhRequest){0};
    for (unsigned i = 0; i < 3; i++) {
        int commit = i == 2 || bcm[i]->vcd != bcm[i + 1]->vcd;
        uint32_t data;
        if (i == 2) {                       /* ACV: a fixed BCM, an enable bit and no bandwidth */
            uint32_t bit = use == HostVote ? (uint32_t)Sm8750RpmhAcvHlosEnable :
                peak >= (uint32_t)Sm8750RpmhAcvPerfmodeKbps ? (uint32_t)Sm8750RpmhAcvGpuPerfmode : 0;
            data = average || peak ? Sm8750BcmCommand(commit, 1, 0, bit) : Sm8750BcmCommand(commit, 0, 0, 0);
        } else {
            uint32_t x = bcm_vote(bcm[i], average, buswidth[i] * Sm8750RpmhDdrChannels), y = bcm_vote(bcm[i], peak, buswidth[i]);
            if (!x && !y && use == HostVote)
                x = y = 1;                  /* keepalive */
            data = Sm8750BcmCommand(commit, x || y, x, y);
        }
        out->cmd[i].addr = bcm[i]->addr;
        out->cmd[i].data = data;
        if (commit)
            out->wait_mask |= 1u << i;
    }
    out->count = 3;
    return Sm8750RpmhOk;
}

int Sm8750RpmhGmuBwRequest(const Sm8750RpmhResources *res, uint32_t kbps, Sm8750RpmhRequest *out)
{
    return ddr_request(res, (uint64_t)kbps * Sm8750RpmhDdrChannels, kbps, GmuTable, out);
}

int Sm8750RpmhHostDdrRequest(const Sm8750RpmhResources *res, uint32_t average_kbps, uint32_t peak_kbps, Sm8750RpmhRequest *out)
{
    return ddr_request(res, average_kbps, peak_kbps, HostVote, out);
}

int Sm8750RpmhHostCn0Request(const Sm8750RpmhResources *res, Sm8750RpmhRequest *out)
{
    if (!res || !out || !res->cn0.addr)
        return Sm8750RpmhArgument;
    *out = (Sm8750RpmhRequest){0};
    out->cmd[0].addr = res->cn0.addr;
    out->cmd[0].data = Sm8750RpmhCn0On;
    out->count = 1;
    out->wait_mask = 1;
    return Sm8750RpmhOk;
}

/* --- apps RSC DRV-2 ----------------------------------------------------------------------- */

/* Values the RPMh accelerators accept from the apps DRV, as the PKX110-tested vote() checks them. */
static int command_ok(const Sm8750RpmhCmd *cmd)
{
    if (!cmd->addr || (cmd->addr & 3))
        return 0;
    switch (cmd->addr >> 16) {
    case Sm8750CmdDbSlaveArc:
        return cmd->data <= 0xff;
    case Sm8750CmdDbSlaveVrm:
        return cmd->data < 0x2000;
    case Sm8750CmdDbSlaveBcm:
        return !(cmd->data & 0x90000000u);
    default:
        return 0;
    }
}

int Sm8750RpmhWriteActive(const Sm8750RpmhIo *drv2, const Sm8750RpmhCmd *cmds, unsigned n,
    uint32_t wait_mask, Sm8750RpmhResult *result)
{
    if (!result)
        return Sm8750RpmhArgument;
    *result = (Sm8750RpmhResult){0};
    result->tcs = 0xffffffffu;
    if (!drv2 || !drv2->read || !drv2->write || !drv2->delay || !cmds || !n || n > Sm8750RpmhMaxCommands)
        return Sm8750RpmhArgument;
    if (!wait_mask || (wait_mask & ~((1u << n) - 1)))
        return Sm8750RpmhArgument;
    for (unsigned i = 0; i < n; i++)
        if (!command_ok(&cmds[i]))
            return Sm8750RpmhArgument;
    struct sm8750_rpmh_cmd batch[Sm8750RpmhMaxCommands];
    for (unsigned i = 0; i < n; i++) {
        batch[i].addr = cmds[i].addr;
        batch[i].data = cmds[i].data;
        batch[i].wait = (wait_mask >> i) & 1u;
    }
    result->step = Sm8750RpmhStepProgram;
    const int kr = sm8750_rpmh_write_batch(0u, batch, n);
    if (kr == 0) {
        result->step = Sm8750RpmhStepDone;
        return Sm8750RpmhOk;
    }
    if (kr == 49)
        return Sm8750RpmhTimeout;
    if (kr == 6)
        return Sm8750RpmhBusy;
    return Sm8750RpmhIoError;
}

int Sm8750RpmhSend(const Sm8750RpmhIo *drv2, const Sm8750RpmhRequest *request, Sm8750RpmhResult *result)
{
    if (!request)
        return Sm8750RpmhArgument;
    return Sm8750RpmhWriteActive(drv2, request->cmd, request->count, request->wait_mask, result);
}

/* --- votes held by this driver ------------------------------------------------------------ */

void Sm8750RpmhHostInit(Sm8750RpmhHost *host, const Sm8750RpmhIo *drv2, const Sm8750RpmhResources *res)
{
    if (!host)
        return;
    *host = (Sm8750RpmhHost){0};
    host->drv2 = drv2;
    host->res = res;
    host->last.tcs = 0xffffffffu;
}

static int host_send(Sm8750RpmhHost *host, const Sm8750RpmhRequest *request)
{
    host->request = *request;
    host->sent++;
    const int result=Sm8750RpmhSend(host->drv2, request, &host->last);
    if(result)host->failures++;
    return result;
}

int Sm8750RpmhHostGx(Sm8750RpmhHost *host, int on)
{
    uint32_t gfx = 0, gmxc = 0;
    Sm8750RpmhRequest request = {{{0, 0}}, 0, 0};
    int rc;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    const Sm8750RpmhResources *res = host->res;
    const int gmxc_present = arc_usable(&res->gmxc);
    if (host->gx_on == (uint32_t)!!on)
        return Sm8750RpmhOk;
    if (on && ((rc = Sm8750RpmhArcEnableLevel(&res->gfx, &gfx)) ||
               (gmxc_present && (rc = Sm8750RpmhArcEnableLevel(&res->gmxc, &gmxc)))))
        return rc;
    request.cmd[request.count++] = (Sm8750RpmhCmd){res->gfx.addr, gfx};
    if (gmxc_present)
        request.cmd[request.count++] = (Sm8750RpmhCmd){res->gmxc.addr, gmxc};
    request.wait_mask = (1u << request.count) - 1;
    if ((rc = host_send(host, &request)))
        return rc;
    host->gx_on = (uint32_t)!!on;
    host->gfx_hlvl = gfx;
    host->gmxc_hlvl = gmxc;
    return Sm8750RpmhOk;
}

int Sm8750RpmhHostRails(Sm8750RpmhHost *host, int highest)
{
    uint32_t mx = 0, cx = 0;
    Sm8750RpmhRequest request;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    const Sm8750RpmhResources *res = host->res;
    int rc = highest ? Sm8750RpmhArcTop(&res->mx, &mx) : sm8750_cmd_db_level(&res->mx, Sm8750RpmhLowSvs, &mx);
    if (!rc)
        rc = highest ? Sm8750RpmhArcTop(&res->cx, &cx) : sm8750_cmd_db_level(&res->cx, Sm8750RpmhLowSvs, &cx);
    if (rc)
        return rc;
    int held = (host->held & Sm8750RpmhHeldRails) != 0;
    if (held && mx == host->mx_hlvl && cx == host->cx_hlvl)
        return Sm8750RpmhOk;
    int raise = !held || mx > host->mx_hlvl || cx > host->cx_hlvl;
    if ((rc = Sm8750RpmhRailRequest(res, mx, cx, raise, &request)) || (rc = host_send(host, &request)))
        return rc;
    host->mx_hlvl = mx;
    host->cx_hlvl = cx;
    host->held |= Sm8750RpmhHeldRails;
    return Sm8750RpmhOk;
}

int Sm8750RpmhHostCn0(Sm8750RpmhHost *host)
{
    Sm8750RpmhRequest request;
    int rc;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    if (host->held & Sm8750RpmhHeldCn0)
        return Sm8750RpmhOk;
    if ((rc = Sm8750RpmhHostCn0Request(host->res, &request)) || (rc = host_send(host, &request)))
        return rc;
    host->held |= Sm8750RpmhHeldCn0;
    return Sm8750RpmhOk;
}

int Sm8750RpmhHostDdr(Sm8750RpmhHost *host, uint32_t average_kbps, uint32_t peak_kbps)
{
    Sm8750RpmhRequest request;
    int rc;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    if ((host->held & Sm8750RpmhHeldDdr) && host->ddr_average == average_kbps && host->ddr_peak == peak_kbps)
        return Sm8750RpmhOk;
    if ((rc = Sm8750RpmhHostDdrRequest(host->res, average_kbps, peak_kbps, &request)) || (rc = host_send(host, &request)))
        return rc;
    host->ddr_average = average_kbps;
    host->ddr_peak = peak_kbps;
    host->held |= Sm8750RpmhHeldDdr;
    return Sm8750RpmhOk;
}

static uint32_t idle_level(const Sm8750CmdDbArc *arc, uint32_t held, uint32_t vlvl)
{
    uint32_t h = 0;
    if (sm8750_cmd_db_level(arc, vlvl, &h) != Sm8750RpmhOk)
        return held;
    return h < held ? h : held;
}

int Sm8750RpmhHostRailsIdle(Sm8750RpmhHost *host, uint32_t mx_vlvl, uint32_t cx_vlvl)
{
    Sm8750RpmhRequest request;
    int rc;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    if (!(host->held & Sm8750RpmhHeldRails))
        return Sm8750RpmhOk;
    const uint32_t mx = idle_level(&host->res->mx, host->mx_hlvl, mx_vlvl);
    const uint32_t cx = idle_level(&host->res->cx, host->cx_hlvl, cx_vlvl);
    if (mx == host->mx_hlvl && cx == host->cx_hlvl)
        return Sm8750RpmhOk;
    if ((rc = Sm8750RpmhRailRequest(host->res, mx, cx, 0, &request)) || (rc = host_send(host, &request)))
        return rc;
    host->mx_hlvl = mx;
    host->cx_hlvl = cx;
    return Sm8750RpmhOk;
}

/* UniXNU-piano: the system suspend's rails (A830Suspend.h). */
int Sm8750RpmhHostRailsSet(Sm8750RpmhHost *host, uint32_t mx_hlvl, uint32_t cx_hlvl)
{
    Sm8750RpmhRequest request;
    int rc;
    if (!host || !host->res)
        return Sm8750RpmhArgument;
    if (!(host->held & Sm8750RpmhHeldRails))
        return Sm8750RpmhOk;
    if (mx_hlvl >= host->res->mx.count || cx_hlvl >= host->res->cx.count)
        return Sm8750RpmhArgument;
    if (mx_hlvl == host->mx_hlvl && cx_hlvl == host->cx_hlvl)
        return Sm8750RpmhOk;
    const int raise = mx_hlvl > host->mx_hlvl || cx_hlvl > host->cx_hlvl;
    if ((rc = Sm8750RpmhRailRequest(host->res, mx_hlvl, cx_hlvl, raise, &request)) || (rc = host_send(host, &request)))
        return rc;
    host->mx_hlvl = mx_hlvl;
    host->cx_hlvl = cx_hlvl;
    return Sm8750RpmhOk;
}
