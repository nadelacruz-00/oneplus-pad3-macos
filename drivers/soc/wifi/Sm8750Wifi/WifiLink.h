// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sm8750Wifi level 6, the ladder: the copy engine (WifiCe.h), the host transport (WifiHtc.h) and the firmware's message interface
// (WifiWmi.h) as one step machine the owner steps with a clock, so that a host test drives exactly what the kext drives (tests/
// wmi_host.cpp, against a model of the copy engine and a firmware that speaks the transport and the message interface). New code
// for this repository.
//
// The steps, each with its own deadline (LinkOptions::timeoutMs, and scanWaitMs for the scan itself):
//   601 the transport's ready       <- the firmware speaks first: its credits and its credit size
//   602 the message interface       -> connect that service, and take the endpoint its answer gives
//   603 set-up complete             -> the handshake's last control message
//   604 the chip's capability       <- the service-ready event (radio chains, bands, how much memory it wants: none here) and
//                                      the one or two extended ones behind it, which this firmware's own host waits for too
//   605 the host's initialisation   -> the resource configuration
//   606 the firmware is ready       <- the ready event, with the chip's own MAC address
//   607 a station virtual device    -> created, never started (a scan needs no started device on this chip)
//   608 a passive scan              -> the channel list of WifiHw.h; left out when the owner looks for a network itself
//   609 the scan's results          <- started, one management frame per beacon or probe answer, completed
//   610 the teardown                -> the scan stopped if it still runs, the virtual device deleted, the rings disabled
// Level 6 ends there: no association, no keys and no data path (levels 7 and 8).
//
// Every command the machine wants to send is written down as the one command outstanding and sent by the next turn, because a
// command of the firmware's message interface costs credits and a turn may find none left: a credit wait is not a failure, and
// the step's deadline is what decides. Nothing here allocates, maps or sleeps.
#pragma once
#include <stdint.h>
#include "WifiAssoc.h"
#include "WifiCe.h"
#include "WifiHtc.h"
#include "WifiHtt.h"
#include "WifiWmi.h"

namespace sm8750wifi {

enum LinkStep : int {
  kLinkIdle = 600, kLinkTransport = 601, kLinkConnect = 602, kLinkSetup = 603, kLinkCapability = 604, kLinkInit = 605,
  kLinkReadyWait = 606, kLinkVdev = 607, kLinkScanStart = 608, kLinkScanning = 609, kLinkTeardown = 610, kLinkDone = 611,
  kLinkStopped = 612,
  // The radio's set-up between the firmware's ready event and the virtual device, in this order; their numbers are above the
  // ladder's so that 601-612 keep their meaning.
  kLinkHwMode = 620, kLinkPdevParams = 621, kLinkRegWait = 622, kLinkChanList = 623,
  // The receive buffers: the data interface connected before the message interface; its version and the receive rings between
  // the hardware mode and the parameters, as ath12k_core_start and ath12k_core_pdev_create have them. The radio keeps no frame
  // without them.
  kLinkConnectHtt = 625, kLinkHttVersion = 627, kLinkRxRings = 628,
  // Level 7 (WifiSta.h): the scan is done or left out and the virtual device is kept; the transport keeps running and every
  // event goes to the owner's hook first. The level's teardown is then the owner's, after its join.
  kLinkHandOff = 629,
  // The country of sm8750-wifi-country: after the regulatory wait and before the channel list, which is then built from the
  // domain the firmware confirmed (its number is above the ladder's; afterPre places it).
  kLinkCountry = 630,
};

enum LinkError : int {
  kLinkErrNone = 0, kLinkErrNoBuffer = -1, kLinkErrSend = -2, kLinkErrMessage = -3, kLinkErrTransport = -4,
  kLinkErrRefused = -5, kLinkErrMemory = -6, kLinkErrScan = -7, kLinkErrTimeout = -8, kLinkErrState = -9, kLinkErrBuild = -10,
};

// What the machine still has to send. One at a time: the firmware answers each before the next is due.
enum LinkPending : uint32_t {
  kLinkSendNothing = 0, kLinkSendMacConfig, kLinkSendConnect, kLinkSendSetup, kLinkSendInit, kLinkSendVdev, kLinkSendScan, kLinkSendStopScan,
  kLinkSendDeleteVdev, kLinkSendHwMode, kLinkSendPdevParam, kLinkSendChanList, kLinkSendConnectHtt, kLinkSendHttVersion,
  kLinkSendSrng, kLinkSendCountry,
};

// The country: where a change stands, and how it ended. A change is done only when the firmware's regulatory event says
// the domain is that country's and the channel list of that domain went out; a refusal, or no answer, leaves the radio in the
// domain the firmware last confirmed (Link::reg), whose channel list is the one the firmware has.
enum LinkCountryState : uint32_t { kCountryIdle = 0, kCountrySend, kCountryWait, kCountryList };
enum LinkCountryResult : int {
  kCountryNone = 0, kCountrySet = 1, kCountryAlready = 2, kCountryRefused = -1, kCountryTimeout = -2,
};

inline const char *linkCountryResultName(int result)
{
  switch (result) {
  case kCountrySet: return "confirmed by the firmware's regulatory event";
  case kCountryAlready: return "already the firmware's domain";
  case kCountryRefused: return "refused by the firmware";
  case kCountryTimeout: return "not answered in time";
  default: return "not asked";
  }
}

inline const char *linkStepName(int step)
{
  switch (step) {
  case kLinkIdle: return "idle";
  case kLinkTransport: return "waiting for the transport's ready";
  case kLinkConnect: return "connecting the firmware's message interface";
  case kLinkSetup: return "the transport's set-up complete";
  case kLinkCapability: return "waiting for the chip's capability";
  case kLinkInit: return "the host's initialisation";
  case kLinkReadyWait: return "waiting for the firmware to be ready";
  case kLinkVdev: return "a station virtual device";
  case kLinkScanStart: return "a passive scan";
  case kLinkScanning: return "the scan's results";
  case kLinkTeardown: return "the teardown";
  case kLinkDone: return "done";
  case kLinkHwMode: return "the radio's hardware mode";
  case kLinkPdevParams: return "the radio's parameters";
  case kLinkRegWait: return "waiting for the regulatory event";
  case kLinkChanList: return "the channel list";
  case kLinkConnectHtt: return "connecting the firmware's data interface";
  case kLinkHttVersion: return "the data interface's version";
  case kLinkRxRings: return "the receive rings";
  case kLinkHandOff: return "the scan is done: the virtual device stays for level 7";
  case kLinkCountry: return "setting the country (sm8750-wifi-country)";
  default: return "stopped";
  }
}

inline const char *linkErrorName(int error)
{
  switch (error) {
  case kLinkErrNone: return "none";
  case kLinkErrNoBuffer: return "no transport buffer was free";
  case kLinkErrSend: return "the copy engine refused the message";
  case kLinkErrMessage: return "a message did not parse";
  case kLinkErrTransport: return "the transport's handshake did not work";
  case kLinkErrRefused: return "the firmware refused the service";
  case kLinkErrMemory: return "the firmware asked for memory this level does not hand out";
  case kLinkErrScan: return "the scan did not run";
  case kLinkErrTimeout: return "a step timed out";
  case kLinkErrState: return "a message arrived in the wrong step";
  default: return "a message could not be built";
  }
}

struct LinkOptions {
  uint32_t timeoutMs = kWmiTimeoutMs;
  uint32_t scanWaitMs = kScanWaitMsDefault;
  uint32_t vdevId = 0;
  uint32_t settleMs = 100;        // between the virtual device and the scan, as this firmware's own host leaves it
  uint32_t extWaitMs = 500;       // after the chip's capability, for the extended ones that follow it (step 604)
  uint32_t regWaitMs = 2000;      // for the firmware's regulatory event, which it sends after the initialisation; our choice
  // The receive rings the owner planned and filled (null: no room for them), and how long the data interface's version is
  // waited for.
  HttRx *htt = nullptr;
  uint32_t httVersionWaitMs = 2000;
  bool scan = true;               // false: the owner joins a network it knows, and scans for it itself (WifiSta.h planScan)
  // The station's own address (set before the virtual device is created): it wins over every other source.
  bool ownMacSet = false;
  uint8_t ownMac[6] = {};
  const char *ownMacFrom = "the owner";
  // The country the radio is put in before its channel list (two capital letters; none keeps the firmware's own domain),
  // and how long the firmware's answer is waited for (here and for level 7's changes).
  char country[3] = {};
  uint32_t countryWaitMs = kCountryWaitMsDefault;
};

struct EventCount {
  uint32_t id = 0, count = 0;
};

struct Link {
  Ce *ce = nullptr;
  ChipIo io;
  Htc htc;
  LinkOptions options;
  WmiServiceReady caps;
  WmiReady ready;
  WmiScanRequest request;
  ScanList scan;
  int step = kLinkIdle, error = kLinkErrNone, failedStep = 0;
  int endpoint = -1;                               // the endpoint the firmware's message interface got
  uint32_t pending = kLinkSendNothing;
  uint64_t deadline = 0, settle = 0, extSettle = 0, began = 0;
  bool macConfigSeen = false, macConfigSent = false;
  uint32_t concurrentScanConfig = 0, firmwareModeConfig = 0;
  bool ext2Seen = false;          // the second extended capability event: the last the firmware sends before it waits
  bool scanStarted = false, scanCompleted = false, scanTimedOut = false, stopped = false, deleted = false;
  uint32_t scanReason = 0, scanChannels = 0, scanEventsSeen = 0;
  // the radio's set-up (P22, §10.27). reg: the last regulatory event whose status says the domain is set (the firmware's domain
  // now); regEvent: the last one as it came, a refusal included. regApplied: the accepted events the channel list sent covers.
  RegDomain reg, regEvent;
  uint32_t regEvents = 0, regAccepted = 0, regRefused = 0, regApplied = 0, chanListsSent = 0;
  // The country asked for (sm8750-wifi-country at step 630, or level 7's linkSetCountry), the firmware's status of a refusal
  char countryAsked[3] = {};
  uint32_t countryState = kCountryIdle, countryStatus = 0, countryMark = 0;
  int countryResult = kCountryNone;
  uint64_t countryDeadline = 0, countrySentAt = 0, countryDoneAt = 0;
  ChanList chanList;
  uint32_t paramsSent = 0, hwModeStatus = 0, chanListChannels = 0;
  bool hwModeSent = false, hwModeAnswered = false, chanListSent = false, chanListFromEvent = false;
  uint64_t regDeadline = 0;
  uint8_t vdevMac[6] = {};
  const char *vdevMacFrom = "the firmware's ready event";
  // counters for the log
  uint32_t commands = 0, events = 0, unexpected = 0, mgmtFrames = 0, controlMessages = 0, creditWaits = 0,
           badMessages = 0, extEvents = 0;
  uint32_t lastEvent = 0;
  // every event this level knows nothing about, so that a log names them instead of a count alone
  uint32_t unknownEvent[8] = {};
  uint32_t unknownEvents = 0;
  int lastCommandStep = 0;        // the step whose command went out last: what a firmware death comes after
  // The data interface's endpoint, every event identifier with its count
  int httEndpoint = -1;
  bool httRefused = false, httVersionSent = false;
  uint32_t srngSent = 0, httMessages = 0;
  uint64_t httDeadline = 0;
  EventCount eventCount[24];
  uint32_t eventKinds = 0, eventKindsDropped = 0;
  void (*note)(void *ctx, int step, const char *what) = nullptr;
  void *noteCtx = nullptr;
  // Level 7's hook: every event of the message interface goes to it first, and one it takes (returns true) goes nowhere else.
  bool (*hook)(void *ctx, uint32_t id, const uint8_t *payload, uint32_t length, uint64_t nowMs) = nullptr;
  void *hookCtx = nullptr;
  uint32_t hooked = 0;
};

namespace linkdetail {

// The chain mask the resource configuration and a virtual device take, out of the chain count the firmware reported: a count
// that is not between one and eight is not believed (it would shift a word off its end), and the chip's two chains are what
// the mask falls back to.
inline uint32_t chainMaskOf(uint32_t chains)
{
  if (!chains || chains > 8) return 0x3u;
  return (1u << chains) - 1u;
}

inline uint32_t chainCountOf(uint32_t chains) { return (!chains || chains > 8) ? 2u : chains; }

inline int fail(Link &link, int error)
{
  link.failedStep = link.step;
  link.error = error;
  link.step = kLinkStopped;
  link.pending = kLinkSendNothing;
  return link.error;
}

inline void enter(Link &link, int step, uint64_t nowMs)
{
  link.step = step;
  link.deadline = nowMs + (step == kLinkScanning ? link.options.scanWaitMs
                           : step == kLinkRegWait ? link.options.regWaitMs + link.options.timeoutMs
                           : step == kLinkCountry ? link.options.countryWaitMs + link.options.timeoutMs
                                                  : link.options.timeoutMs);
  if (link.note) link.note(link.noteCtx, step, linkStepName(step));
}

// The address the virtual device is created with: the owner's, then the firmware's own when it reports one, then the address
// its ready event carries behind it, and last a locally administered one: this firmware's own host never creates a device with
// an all-zero address. The address itself is never logged here: only where it came from.
inline void chooseVdevMac(Link &link)
{
  const uint8_t *from = kLocalMac;
  if (link.options.ownMacSet && wmiMacUsable(link.options.ownMac)) {
    from = link.options.ownMac;
    link.vdevMacFrom = link.options.ownMacFrom;
  } else if (wmiMacUsable(link.ready.mac)) {
    from = link.ready.mac;
    link.vdevMacFrom = "the firmware's ready event";
  } else if (link.ready.extraMacSeen) {
    from = link.ready.extraMac;
    link.vdevMacFrom = "the address behind the ready event";
  } else {
    link.vdevMacFrom = "a locally administered address of this driver's (the firmware reported none)";
  }
  for (unsigned i = 0; i < 6; ++i) link.vdevMac[i] = from[i];
}

inline void afterPre(Link &link, int from, uint64_t nowMs);

// The pipes a service uses are not negotiated: they are the entries level 5 sent the firmware (WifiHw.h kCeServices).
inline bool pipesOf(uint32_t service, uint8_t &ulPipe, uint8_t &dlPipe)
{
  bool haveOut = false, haveIn = false;
  for (const CeServiceConfig &entry : kCeServices) {
    if (entry.service != service) continue;
    if (entry.dir == kCeDirOut) {
      ulPipe = uint8_t(entry.pipe);
      haveOut = true;
    } else if (entry.dir == kCeDirIn) {
      dlPipe = uint8_t(entry.pipe);
      haveIn = true;
    }
  }
  return haveOut && haveIn;
}

// One message out on an endpoint: a claimed buffer, the message built after the transport's header, the credits taken (an
// endpoint under credit flow control), the header written and one descriptor on the endpoint's outbound pipe.
// Returns 1 sent, 0 "not now" (no credits, no buffer of ours free), -1 failed for good.
template <class Build>
inline int send(Link &link, uint8_t endpoint, Build build)
{
  if (endpoint >= kHtcEndpoints || !link.htc.ep[endpoint].used) return fail(link, kLinkErrState), -1;
  const int buffer = ceClaim(*link.ce);
  if (buffer < 0) {
    ++link.creditWaits;
    return 0;                      // every send buffer is in flight: the next turn frees one
  }
  uint8_t *va = link.ce->tx[buffer].va;
  const uint32_t capacity = link.ce->tx[buffer].bytes - kHtcHeaderBytes;
  const uint32_t payload = build(va + kHtcHeaderBytes, capacity);
  if (!payload) {
    ceRelease(*link.ce, uint32_t(buffer));
    return fail(link, kLinkErrBuild), -1;
  }
  if (!htcTakeCredits(link.htc, endpoint, payload + kHtcHeaderBytes)) {
    ceRelease(*link.ce, uint32_t(buffer));
    ++link.creditWaits;
    return 0;                      // the firmware gives credits back in the trailer of what it sends
  }
  const uint32_t total = htcPrepare(link.htc, endpoint, va, payload);
  const int pipe = ceIndexOf(link.htc.ep[endpoint].ulPipe);
  // The descriptor's own identifier is the endpoint, which is what the firmware's host puts there and what comes back in the
  // completion's status entry.
  if (pipe < 0 || !ceSend(*link.ce, link.io, unsigned(pipe), unsigned(buffer), total, endpoint)) {
    ceRelease(*link.ce, uint32_t(buffer));
    return fail(link, kLinkErrSend), -1;
  }
  if (endpoint == 0) ++link.controlMessages;
  else ++link.commands;
  return 1;
}

// WMI_SET_CURRENT_COUNTRY for the country asked; once it is out, the firmware's next regulatory events are what answers it.
inline int sendCountry(Link &link, uint64_t nowMs)
{
  const char *alpha2 = link.countryAsked;
  const int rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
    WmiWriter w;
    return assocBuildSetCountry(w, at, capacity, alpha2);
  });
  if (rc == 1) {
    link.countryState = kCountryWait;
    link.countryMark = link.regEvents;
    link.countrySentAt = nowMs;
    link.countryDeadline = nowMs + link.options.countryWaitMs;
  }
  return rc;
}

// The answer to a country sent: a refusal ends the change (the firmware keeps its domain, Link::reg); an accepted event of the
// country asked confirms it (kCountryList: its channel list goes out next); an accepted event of another country (an earlier
// domain's, arriving late) is not the answer, and the wait goes on until its deadline.
inline void countryCheck(Link &link, uint64_t nowMs)
{
  if (link.countryState != kCountryWait) return;
  if (link.regEvents != link.countryMark) {
    link.countryMark = link.regEvents;
    if (link.regEvent.status != kRegStatusPass) {
      link.countryStatus = link.regEvent.status;
      link.countryResult = kCountryRefused;
      link.countryState = kCountryIdle;
      link.countryDoneAt = nowMs;
      return;
    }
    if (regIsCountry(link.reg, link.countryAsked)) {
      link.countryState = kCountryList;
      return;
    }
  }
  if (nowMs >= link.countryDeadline) {
    link.countryResult = kCountryTimeout;
    link.countryState = kCountryIdle;
    link.countryDoneAt = nowMs;
  }
}

// The channel list of the firmware's domain (Link::reg), or this driver's static one when the firmware has said none; with the
// domain's own list the scans visit every channel it allows (P23b).
inline void chanListFromReg(Link &link)
{
  link.chanListFromEvent = false;
  if (link.reg.seen) chanListBuild(link.chanList, link.reg);
  if (link.reg.seen && link.chanList.count) link.chanListFromEvent = true;
  else chanListFallback(link.chanList);
  link.chanListChannels = link.chanList.count;
  // P23b: the scan visits every channel the firmware's own domain allows — its radar channels too, which a passive scan may
  // listen on (the 10:40 boot missed a network the static 22 left out) — instead of the static table. Only a list that came
  // from the regulatory event is used this way: the fallback names channels the domain may not allow.
  if (link.chanListFromEvent && link.chanList.count) {
    link.request.channelCount = 0;
    for (uint32_t i = 0; i < link.chanList.count && i < sizeof link.request.channels / sizeof link.request.channels[0]; ++i)
      link.request.channels[link.request.channelCount++] = link.chanList.entry[i].freq;
  }
}

// The one command outstanding, if the turn can send it. Returns true when it went out.
inline bool sendPending(Link &link, uint64_t nowMs)
{
  const WmiScanRequest &request = link.request;   // by reference: the request is a few hundred bytes
  const uint32_t vdevId = link.options.vdevId;
  int rc = 0;
  switch (link.pending) {
  case kLinkSendConnect: {
    const uint32_t credits = htcAllocatable(link.htc.credits);   // the connection flags carry one byte of them
    rc = send(link, 0, [&](uint8_t *at, uint32_t capacity) {
      return htcBuildConnect(at, capacity, uint16_t(kSvcWmiControl), credits, true);
    });
    break;
  }
  case kLinkSendSetup:
    rc = send(link, 0, [](uint8_t *at, uint32_t capacity) { return htcBuildSetupComplete(at, capacity); });
    if (rc == 1) enter(link, kLinkCapability, nowMs);
    break;
  case kLinkSendMacConfig:
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      // SET_MAC_CONFIG directly follows SET_HW_MODE in the WCN7860 command and tag tables.
      wmiBegin(w, at, capacity, kWmiCmdPdevSetHwMode + 1);
      auto *cmd = wmiStruct(w, kWmiTagPdevSetHwModeCmd + 1, 3);
      if (cmd) {
        wmiPut(cmd, 0, kWmiPdevIdSoc);
        wmiPut(cmd, 1, link.concurrentScanConfig);
        wmiPut(cmd, 2, link.firmwareModeConfig & ~(1u << 26));  // ASYNC_SBS
      }
      return wmiEnd(w);
    });
    if (rc != 1) return false;
    link.macConfigSent = true;
    link.pending = kLinkSendNothing;
    afterPre(link, kLinkHwMode, nowMs);
    return true;
  case kLinkSendInit: {
    const uint32_t chains = chainMaskOf(link.caps.rfChains);
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return wmiBuildInit(w, at, capacity, chains);
    });
    if (rc == 1) enter(link, kLinkReadyWait, nowMs);
    break;
  }
  case kLinkSendVdev: {
    const uint32_t chains = chainCountOf(link.caps.rfChains);
    const uint8_t *mac = link.vdevMac;
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return wmiBuildVdevCreate(w, at, capacity, vdevId, mac, kWmiPdevIdSoc, chains);
    });
    // A virtual device is answered by no event of its own: the scan follows a settle time later.
    if (rc == 1) link.settle = nowMs + link.options.settleMs;
    break;
  }
  case kLinkSendConnectHtt:
    // The data interface: no credit flow control and no receive credits, as this chip's own host connects it.
    rc = send(link, 0, [](uint8_t *at, uint32_t capacity) {
      return htcBuildConnect(at, capacity, uint16_t(kSvcHttData), 0, false);
    });
    break;
  case kLinkSendHttVersion:
    rc = send(link, uint8_t(link.httEndpoint), [](uint8_t *at, uint32_t capacity) { return httBuildVersionReq(at, capacity); });
    if (rc == 1) {
      link.httVersionSent = true;
      ++link.httMessages;
    }
    break;
  case kLinkSendSrng: {
    HttRx *rx = link.options.htt;
    if (!rx || link.srngSent >= kHttRings) {
      link.pending = kLinkSendNothing;
      return false;
    }
    const HttRing ring = rx->ring[link.srngSent];
    rc = send(link, uint8_t(link.httEndpoint), [&](uint8_t *at, uint32_t capacity) {
      return httBuildSrngSetup(at, capacity, ring);
    });
    if (rc == 1) {
      rx->ring[link.srngSent].announced = true;
      ++rx->announced;
      ++link.srngSent;
      ++link.httMessages;
      if (link.srngSent < kHttRings) {
        link.pending = kLinkSendSrng;   // the next ring on a later turn
        link.lastCommandStep = link.step;
        return true;
      }
    }
    break;
  }
  case kLinkSendHwMode:
    rc = send(link, uint8_t(link.endpoint), [](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return assocBuildSetHwMode(w, at, capacity, kWmiHwModeDbs);
    });
    if (rc == 1) link.hwModeSent = true;
    break;
  case kLinkSendPdevParam: {
    PdevParam plan[kPdevParamCount];
    const uint32_t count = pdevParamPlan(plan, kPdevParamCount, chainMaskOf(link.caps.rfChains));
    if (link.paramsSent >= count) {
      link.pending = kLinkSendNothing;
      return false;
    }
    const PdevParam one = plan[link.paramsSent];
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return assocBuildPdevSetParam(w, at, capacity, one.param, one.value);
    });
    if (rc == 1) {
      ++link.paramsSent;
      if (link.paramsSent < count) {
        link.pending = kLinkSendPdevParam;   // the next one on a later turn
        link.lastCommandStep = link.step;
        return true;
      }
    }
    break;
  }
  case kLinkSendChanList: {
    const ChanList list = link.chanList;
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return assocBuildChanList(w, at, capacity, list, false);
    });
    if (rc == 1) {
      link.chanListSent = true;
      ++link.chanListsSent;
    }
    break;
  }
  case kLinkSendScan:
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return wmiBuildStartScan(w, at, capacity, request);
    });
    if (rc == 1) enter(link, kLinkScanning, nowMs);
    break;
  case kLinkSendCountry:
    rc = sendCountry(link, nowMs);
    break;
  case kLinkSendStopScan:
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return wmiBuildStopScan(w, at, capacity, request);
    });
    if (rc == 1) link.stopped = true;
    break;
  case kLinkSendDeleteVdev:
    rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return wmiBuildVdevDelete(w, at, capacity, vdevId);
    });
    if (rc == 1) link.deleted = true;
    break;
  default:
    return false;
  }
  if (rc == 1) {
    link.pending = kLinkSendNothing;
    link.lastCommandStep = link.step;
  }
  return rc == 1;
}

// The order of the radio's set-up: the hardware mode, the receive rings, the parameters, the regulatory event, the channel
// list, and then the virtual device.
inline void afterPre(Link &link, int from, uint64_t nowMs)
{
  // The country (630) runs between the regulatory wait (622) and the channel list (623): after it the ladder goes on as after
  // the wait, the country left out.
  const bool pastCountry = from == kLinkCountry;
  if (pastCountry) from = kLinkRegWait;
  // ath12k configures DBS first, then applies the firmware's MAC policy.
  if (from == kLinkHwMode && link.macConfigSeen && !link.macConfigSent) {
    link.pending = kLinkSendMacConfig;
    return;
  }
  if (from == kLinkHwMode && link.httEndpoint > 0) {
    enter(link, kLinkHttVersion, nowMs);
    link.httDeadline = nowMs + link.options.httVersionWaitMs;
    link.pending = kLinkSendHttVersion;
    return;
  }
  if (from == kLinkRxRings) from = kLinkHwMode;
  if (from < kLinkPdevParams) {
    enter(link, kLinkPdevParams, nowMs);
    link.pending = kLinkSendPdevParam;
    return;
  }
  if (from < kLinkRegWait && !link.reg.seen) {
    enter(link, kLinkRegWait, nowMs);
    link.regDeadline = nowMs + link.options.regWaitMs;
    return;
  }
  // The country of sm8750-wifi-country, unless the firmware's domain already is that country's. Whatever its answer, the
  // channel list below is built from the domain the firmware last confirmed.
  if (!pastCountry && from < kLinkChanList && countryValid(link.options.country)) {
    link.countryAsked[0] = link.options.country[0];
    link.countryAsked[1] = link.options.country[1];
    link.countryAsked[2] = 0;
    if (regIsCountry(link.reg, link.countryAsked)) {
      link.countryResult = kCountryAlready;
    } else {
      enter(link, kLinkCountry, nowMs);
      link.countryState = kCountrySend;
      link.pending = kLinkSendCountry;
      return;
    }
  }
  if (from < kLinkChanList) {
    // The firmware's own domain when its event arrived, and the static list of WifiHw.h when it did not.
    chanListFromReg(link);
    link.regApplied = link.regAccepted;
    enter(link, kLinkChanList, nowMs);
    link.pending = kLinkSendChanList;
    return;
  }
  chooseVdevMac(link);
  enter(link, kLinkVdev, nowMs);
  link.pending = kLinkSendVdev;
}

// Every event identifier with its count (P23): the first 24 kinds are kept, the rest counted together.
inline void countEvent(Link &link, uint32_t id)
{
  for (uint32_t i = 0; i < link.eventKinds; ++i)
    if (link.eventCount[i].id == id) {
      ++link.eventCount[i].count;
      return;
    }
  if (link.eventKinds < sizeof link.eventCount / sizeof link.eventCount[0]) {
    link.eventCount[link.eventKinds].id = id;
    link.eventCount[link.eventKinds].count = 1;
    ++link.eventKinds;
    return;
  }
  ++link.eventKindsDropped;
}

inline void onControl(Link &link, const HtcRx &rx, uint64_t nowMs)
{
  switch (rx.message) {
  case kHtcMsgReady: {
    if (link.step != kLinkTransport) {
      ++link.unexpected;
      return;
    }
    if (!htcParseReady(link.htc, rx.payload, rx.length)) {
      fail(link, kLinkErrTransport);
      return;
    }
    uint8_t ul = 0, dl = 0;
    if (!pipesOf(kSvcWmiControl, ul, dl)) {
      fail(link, kLinkErrState);
      return;
    }
    // The data interface is connected before the message interface, as this chip's own host does, when the owner planned the
    // receive buffers (and pipe 4 with them).
    if (link.options.htt) {
      enter(link, kLinkConnectHtt, nowMs);
      link.pending = kLinkSendConnectHtt;
      return;
    }
    enter(link, kLinkConnect, nowMs);
    link.pending = kLinkSendConnect;
    return;
  }
  case kHtcMsgConnectServiceResp: {
    if (link.step == kLinkConnectHtt) {
      // The data interface's answer. A refusal is not the level's failure: the receive buffers are then left out and the
      // message interface is connected as before.
      HtcConnect answer;
      uint8_t ul = 0, dl = 0;
      if (htcParseConnectResp(link.htc, rx.payload, rx.length, answer) && answer.service == kSvcHttData &&
          pipesOf(answer.service, ul, dl) && htcEndpointOpen(link.htc, answer, ul, dl, false, 0))
        link.httEndpoint = int(answer.endpoint);
      else
        link.httRefused = true;
      enter(link, kLinkConnect, nowMs);
      link.pending = kLinkSendConnect;
      return;
    }
    if (link.step != kLinkConnect) {
      ++link.unexpected;
      return;
    }
    HtcConnect answer;
    if (!htcParseConnectResp(link.htc, rx.payload, rx.length, answer)) {
      fail(link, answer.refused ? kLinkErrRefused : kLinkErrTransport);
      return;
    }
    uint8_t ul = 0, dl = 0;
    if (!pipesOf(answer.service, ul, dl) ||
        !htcEndpointOpen(link.htc, answer, ul, dl, true, htcAllocatable(link.htc.credits))) {
      fail(link, kLinkErrTransport);
      return;
    }
    link.endpoint = int(answer.endpoint);
    enter(link, kLinkSetup, nowMs);
    link.pending = kLinkSendSetup;
    return;
  }
  default:
    ++link.unexpected;
    return;
  }
}

inline void onEvent(Link &link, const uint8_t *message, uint32_t length, uint64_t nowMs)
{
  const uint32_t id = wmiEventId(message, length);
  const uint8_t *payload = message + kWmiCmdHeaderBytes;
  const uint32_t payloadLength = length - kWmiCmdHeaderBytes;
  ++link.events;
  link.lastEvent = id;
  countEvent(link, id);
  if (link.hook && link.hook(link.hookCtx, id, payload, payloadLength, nowMs)) {
    ++link.hooked;
    return;
  }
  switch (id) {
  case kWmiEvtServiceReady:
    if (link.step != kLinkCapability) {
      ++link.unexpected;
      return;
    }
    if (!wmiParseServiceReady(link.caps, payload, payloadLength)) {
      fail(link, kLinkErrMessage);
      return;
    }
    if (link.caps.memRequests) {   // this chip's firmware asks for none; one that does is not answered at this level
      fail(link, kLinkErrMemory);
      return;
    }
    // The firmware sends one or two extended capability events after this one, and its own host sends the initialisation only
    // once they are in. The step stands until the second of them arrives or the short wait of the options runs out.
    link.extSettle = nowMs + link.options.extWaitMs;
    return;
  case kWmiEvtReady:
    if (link.step != kLinkReadyWait) {
      ++link.unexpected;
      return;
    }
    if (!wmiParseReady(link.ready, payload, payloadLength)) {
      fail(link, kLinkErrMessage);
      return;
    }
    enter(link, kLinkHwMode, nowMs);
    link.pending = kLinkSendHwMode;
    return;
  case kWmiEvtScan: {
    WmiScanEvent ev;
    if (!wmiParseScanEvent(ev, payload, payloadLength)) {
      ++link.unexpected;
      return;
    }
    if (ev.scanId != link.request.scanId) {
      ++link.unexpected;
      return;
    }
    ++link.scanEventsSeen;
    if (ev.type & kWmiScanEvStarted) link.scanStarted = true;
    if (ev.type & (kWmiScanEvForeignChannel | kWmiScanEvBssChannel)) ++link.scanChannels;
    if (ev.type & kWmiScanEvStartFailed) {
      link.scanReason = ev.reason;
      fail(link, kLinkErrScan);
      return;
    }
    if (ev.type & (kWmiScanEvCompleted | kWmiScanEvDequeued)) {
      link.scanCompleted = true;
      link.scanReason = ev.reason;
      if (link.step == kLinkScanning) enter(link, kLinkHandOff, nowMs);   // the teardown may be running (it asked for the stop)
    }
    return;
  }
  case kWmiEvtMgmtRx: {
    WmiMgmtRx rx;
    if (!wmiParseMgmtRx(rx, payload, payloadLength)) {
      ++link.unexpected;
      return;
    }
    ++link.mgmtFrames;
    (void)scanAdd(link.scan, rx);
    return;
  }
  case kWmiEvtServiceReadyExt: {
    uint32_t size = 0;
    const auto *ext = wmiFind(payload, payloadLength, kWmiTagServiceReadyExtEvent, &size);
    if (!ext || size < 8) { fail(link, kLinkErrMessage); return; }
    link.concurrentScanConfig = wmiGet(ext, 0);
    link.firmwareModeConfig = wmiGet(ext, 1);
    link.macConfigSeen = true;
    (void)wmiParseServiceReadyExt(link.caps, payload, payloadLength);
    ++link.extEvents;
    return;
  }
  case kWmiEvtServiceReadyExt2:
    ++link.extEvents;
    if (id == uint32_t(kWmiEvtServiceReadyExt2)) link.ext2Seen = true;
    return;
  case kWmiEvtRegChanListCc:
  case kWmiEvtRegChanListCcExt:
    // The firmware sends its regulatory domain by itself after the initialisation: it is what the channel list is built from
    // (P22, §10.27). A later one replaces it when its status says the domain is set (a country change, ours or the firmware's);
    // one that refuses a change describes no domain the firmware is in, and only answers that change (countryCheck).
    if (!regParse(link.regEvent, payload, payloadLength, id == uint32_t(kWmiEvtRegChanListCcExt))) {
      ++link.badMessages;
      return;
    }
    ++link.regEvents;
    if (link.regEvent.status == kRegStatusPass) {
      link.reg = link.regEvent;
      ++link.regAccepted;
    } else {
      ++link.regRefused;
    }
    return;
  case kWmiEvtPdevSetHwModeResp: {
    link.hwModeAnswered = true;
    uint32_t size = 0;
    const uint8_t *ev = wmiFind(payload, payloadLength, kWmiTagPdevSetHwModeResp, &size);
    if (ev && size >= 4) link.hwModeStatus = wmiGet(ev, 0);
    return;
  }
  case kWmiEvtServiceAvailable:
    (void)wmiParseServiceAvailable(link.caps, payload, payloadLength);
    return;
  case kWmiEvtVdevDeleteResp:
  case kWmiEvtDebugMessage:
  case kWmiEvtDiag:
  case kWmiEvtChanInfo:
  case kWmiEvtUpdateStats:
    return;                     // read and counted, acted on by no step of this level
  default:
    ++link.unexpected;
    // The identifier of an event this level knows nothing about: a count alone said nothing about the three the first level 6
    // boot saw (§10.27), so the first eight are kept for the log.
    if (link.unknownEvents < sizeof link.unknownEvent / sizeof link.unknownEvent[0])
      link.unknownEvent[link.unknownEvents] = id;
    ++link.unknownEvents;
    return;
  }
}

}  // namespace linkdetail

// The ladder begins: the copy engine's rings must already run (the owner planned and programmed them, and posted the receive
// buffers), and the firmware speaks first, so this only sets the step and its deadline.
// A link made fresh, all but the scan list's storage, which is the owner's (WifiWmi.h ScanList).
inline void linkReset(Link &link)
{
  ScanEntry *const entries = link.scan.entries;
  const uint32_t capacity = link.scan.capacity;
  renew(link);
  link.scan.entries = entries;
  link.scan.capacity = capacity;
}

inline void linkBegin(Link &link, Ce &ce, const ChipIo &io, const LinkOptions &options, uint64_t nowMs)
{
  const auto note = link.note;
  void *const ctx = link.noteCtx;
  const auto hook = link.hook;
  void *const hookCtx = link.hookCtx;
  linkReset(link);
  link.ce = &ce;
  link.io = io;
  link.options = options;
  link.note = note;
  link.noteCtx = ctx;
  link.hook = hook;
  link.hookCtx = hookCtx;
  link.began = nowMs;
  htcBegin(link.htc);
  link.request.scanId = kWmiScanId;
  link.request.requestorId = kWmiScanRequestorId;
  link.request.vdevId = options.vdevId;
  link.request.passive = true;
  wmiScanChannels(link.request);
  linkdetail::enter(link, kLinkTransport, nowMs);
}

// One message out of a receive buffer, through the transport and into the step machine. The transport's part runs whatever step
// the machine is in, because the credits a message carries back are what lets the teardown's own commands go out.
inline void linkReceive(Link &link, const uint8_t *data, uint32_t length, uint64_t nowMs)
{
  using namespace linkdetail;
  const HtcRx rx = htcReceive(link.htc, data, length);
  if (link.step == kLinkDone || link.step == kLinkStopped) return;
  switch (rx.kind) {
  case kHtcControl:
    onControl(link, rx, nowMs);
    return;
  case kHtcPayload:
    if (link.httEndpoint > 0 && int(rx.endpoint) == link.httEndpoint) {
      if (link.options.htt) httReceive(*link.options.htt, rx.payload, rx.length);
      return;
    }
    if (int(rx.endpoint) != link.endpoint || rx.length < kWmiCmdHeaderBytes) {
      ++link.unexpected;
      return;
    }
    onEvent(link, rx.payload, rx.length, nowMs);
    return;
  case kHtcBad:
    // A message the transport cannot read is dropped and counted, never acted on and never fatal: this firmware's own host
    // does the same, and a link that only ever sends rubbish runs into the step's deadline anyway.
    ++link.badMessages;
    return;
  default:
    return;
  }
}

// The transport's own turn: the copy engine's events (each message through the transport and into the step machine or the
// hook), the buffers given back, the receive rings kept from running dry.
inline void linkPump(Link &link, uint64_t nowMs)
{
  if (!link.ce) return;
  cePoll(*link.ce, link.io, [&](uint32_t kind, uint32_t, uint8_t *va, uint32_t length, uint32_t) {
    if (kind == kCeReceived) linkReceive(link, va, length, nowMs);
  });
  for (unsigned i = 0; i < kCeHostPipeCount; ++i) cePostRx(*link.ce, link.io, i);
  // The receive rings the hardware consumes, kept from running dry (P23), every turn once they are announced.
  if (link.options.htt && link.options.htt->announced) httTurn(*link.options.htt);
}

// A message of the owner's (level 7's commands, already built with their WMI header) on the message interface's endpoint.
// Returns 1 sent, 0 "not now" (no credits or no transport buffer: the next turn tries again), -1 failed for good.
inline int linkSendWmi(Link &link, const uint8_t *message, uint32_t length)
{
  if (link.endpoint <= 0 || !message || !length) return -1;
  const int rc = linkdetail::send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) -> uint32_t {
    if (length > capacity) return 0;
    for (uint32_t i = 0; i < length; ++i) at[i] = message[i];
    return length;
  });
  return rc;
}

// A message of the owner's on the data interface's endpoint (level 8's receive ring selection): the same contract.
inline int linkSendHtt(Link &link, const uint8_t *message, uint32_t length)
{
  if (link.httEndpoint <= 0 || !message || !length) return -1;
  const int rc = linkdetail::send(link, uint8_t(link.httEndpoint), [&](uint8_t *at, uint32_t capacity) -> uint32_t {
    if (length > capacity) return 0;
    for (uint32_t i = 0; i < length; ++i) at[i] = message[i];
    return length;
  });
  if (rc == 1) ++link.httMessages;
  return rc;
}

// Level 7's share of the ladder, each hand-off turn: a country asked (linkSetCountry) goes out and its answer is read;
// and whenever the firmware has set a domain whose channel list it does not have yet — the country asked, or one it changed
// to by itself, or an answer that came after its wait — that list goes out, and the scans' channels follow it. A change is
// confirmed (kCountrySet) only once its list is out.
inline void handOffTurn(Link &link, uint64_t nowMs)
{
  using namespace linkdetail;
  if (link.countryState == kCountrySend && sendCountry(link, nowMs) < 0) return;   // a refused send stopped the link
  countryCheck(link, nowMs);
  if (link.regAccepted != link.regApplied) {
    const uint32_t accepted = link.regAccepted;
    chanListFromReg(link);
    const ChanList *list = &link.chanList;
    const int rc = send(link, uint8_t(link.endpoint), [&](uint8_t *at, uint32_t capacity) {
      WmiWriter w;
      return assocBuildChanList(w, at, capacity, *list, false);
    });
    if (rc < 0) return;
    if (rc == 1) {
      link.regApplied = accepted;
      link.chanListSent = true;
      ++link.chanListsSent;
    }
  }
  if (link.countryState == kCountryList && link.regApplied == link.regAccepted) {
    link.countryResult = kCountrySet;
    link.countryState = kCountryIdle;
    link.countryDoneAt = nowMs;
  }
}

// A country change at level 7: taken only on the hand-off and when no other change runs. Returns false when not taken;
// a country that already is the firmware's domain is done at once (kCountryAlready). The result is Link::countryResult.
inline bool linkSetCountry(Link &link, const char *alpha2, uint64_t nowMs)
{
  if (link.step != kLinkHandOff || !countryValid(alpha2) || link.countryState != kCountryIdle) return false;
  link.countryAsked[0] = alpha2[0];
  link.countryAsked[1] = alpha2[1];
  link.countryAsked[2] = 0;
  link.countryResult = kCountryNone;
  link.countryStatus = 0;
  link.countrySentAt = link.countryDoneAt = 0;
  if (regIsCountry(link.reg, alpha2)) {
    link.countryResult = kCountryAlready;
    link.countryDoneAt = nowMs;
    return true;
  }
  link.countryState = kCountrySend;   // the next hand-off turn sends it
  return true;
}

// One turn of the ladder: the copy engine's events, the buffers given back, the one command outstanding if it can go out, the
// steps that move by themselves (the scan after its settle time, the teardown), then the step's deadline. Returns the step.
inline int linkRun(Link &link, uint64_t nowMs)
{
  using namespace linkdetail;
  if (!link.ce || link.step == kLinkDone || link.step == kLinkStopped) return link.step;
  linkPump(link, nowMs);
  if (link.step == kLinkHandOff) {   // level 7's: the transport, and a country change or a new domain's channel list
    handOffTurn(link, nowMs);
    return link.step;
  }
  if (link.step == kLinkDone || link.step == kLinkStopped) return link.step;
  if (link.pending != kLinkSendNothing) {
    sendPending(link, nowMs);
    if (link.step == kLinkStopped) return link.step;
  }
  // The data interface's version answered (or not): the rings follow, one per turn.
  if (link.step == kLinkHttVersion && link.pending == kLinkSendNothing &&
      (link.options.htt->versionSeen || nowMs >= link.httDeadline)) {
    enter(link, kLinkRxRings, nowMs);
    link.pending = kLinkSendSrng;
    sendPending(link, nowMs);
    return link.step;
  }
  // The initialisation follows the chip's capability once its extended events are in (or the short wait is over).
  if (link.step == kLinkCapability && link.caps.seen && link.pending == kLinkSendNothing && link.extSettle &&
      (link.ext2Seen || nowMs >= link.extSettle)) {
    link.extSettle = 0;
    enter(link, kLinkInit, nowMs);
    link.pending = kLinkSendInit;
    sendPending(link, nowMs);
    return link.step;
  }
  // The radio's set-up: each piece moves on once its commands are out.
  if (link.pending == kLinkSendNothing && (link.step == kLinkHwMode || link.step == kLinkRxRings ||
                                           link.step == kLinkPdevParams || link.step == kLinkChanList)) {
    afterPre(link, link.step, nowMs);
    sendPending(link, nowMs);
    return link.step;
  }
  // The regulatory event, or the wait for it running out.
  if (link.step == kLinkRegWait && link.pending == kLinkSendNothing && (link.reg.seen || nowMs >= link.regDeadline)) {
    afterPre(link, kLinkRegWait, nowMs);
    sendPending(link, nowMs);
    return link.step;
  }
  // The firmware's answer to the country, or its wait running out; the channel list follows either way.
  if (link.step == kLinkCountry && link.pending == kLinkSendNothing) {
    countryCheck(link, nowMs);
    if (link.countryState == kCountryList) link.countryResult = kCountrySet;   // the list is the next step
    if (link.countryResult != kCountryNone) {
      link.countryState = kCountryIdle;
      if (!link.countryDoneAt) link.countryDoneAt = nowMs;
      afterPre(link, kLinkCountry, nowMs);
      sendPending(link, nowMs);
    }
    return link.step;
  }
  // The scan follows the virtual device once the settle time has passed.
  if (link.step == kLinkVdev && link.pending == kLinkSendNothing && link.settle && nowMs >= link.settle) {
    link.settle = 0;
    if (!link.options.scan) {
      enter(link, kLinkHandOff, nowMs);
      return link.step;
    }
    enter(link, kLinkScanStart, nowMs);
    link.pending = kLinkSendScan;
    sendPending(link, nowMs);
    return link.step;
  }
  if (link.step == kLinkTeardown && link.pending == kLinkSendNothing) {
    if (!link.stopped) {
      link.pending = kLinkSendStopScan;
      sendPending(link, nowMs);
      return link.step;
    }
    if (!link.deleted) {
      link.pending = kLinkSendDeleteVdev;
      sendPending(link, nowMs);
      return link.step;
    }
    link.step = kLinkDone;
    if (link.note) link.note(link.noteCtx, kLinkDone, linkStepName(kLinkDone));
    return link.step;
  }
  if (nowMs > link.deadline) {
    // A scan that started and then stopped answering is not a failure of the level: what it found stands and the teardown
    // runs. Anything else at a deadline is.
    if (link.step == kLinkScanning && link.scanStarted) {
      link.scanTimedOut = true;
      enter(link, kLinkTeardown, nowMs);
      return link.step;
    }
    return fail(link, kLinkErrTimeout);
  }
  return link.step;
}

// What the owner calls when it gives up on the ladder, or when the radio must stop (a suspend): the scan stopped and the
// virtual device deleted. One turn each, so that the owner's loop stays bounded; true when there is nothing left to send and
// the chip has taken everything that was sent — only then may the rings be disabled, because a ring disabled with a descriptor
// the chip has not read yet loses that message.
inline bool linkStopRequest(Link &link, uint64_t nowMs)
{
  using namespace linkdetail;
  if (!link.ce) return true;
  cePoll(*link.ce, link.io, [&](uint32_t kind, uint32_t, uint8_t *va, uint32_t length, uint32_t) {
    if (kind == kCeReceived) linkReceive(link, va, length, nowMs);
  });
  for (unsigned i = 0; i < kCeHostPipeCount; ++i) cePostRx(*link.ce, link.io, i);
  if (link.endpoint > 0) {
    if (link.scanStarted && !link.scanCompleted && !link.stopped) {
      link.pending = kLinkSendStopScan;
      sendPending(link, nowMs);
      return false;
    }
    if (link.ready.seen && !link.deleted) {
      link.pending = kLinkSendDeleteVdev;
      sendPending(link, nowMs);
      return false;
    }
  }
  link.pending = kLinkSendNothing;
  return ceIdle(*link.ce);
}

// The rings disabled, after linkStopRequest said there is nothing in flight (or after the owner's bounded wait gave up on it).
// The window itself is never freed (wifi.md section 10.10): only a reset guarantees the chip has stopped reading it.
inline void linkDisable(Link &link)
{
  if (!link.ce) return;
  link.pending = kLinkSendNothing;
  ceStop(*link.ce, link.io);
}


}  // namespace sm8750wifi
