<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# AirPods HD Mic

This repository adds a microphone input for AirPods, "AirPods HD Mic". Upstream does not have this input. Back to the [README](../README.md).

## The problem

For the AirPods microphone, macOS asks for a voice link with AAC-ELD audio, and it permits only 2-EV5 packets. The WCN7860 Bluetooth chip does not have packets of three slots. It refuses the link with HCI status 0x11. Thus the usual AirPods input recorded silence before upstream 1.3.0.

Upstream 1.3.0 corrects the usual input: the driver reports a different chip (BCM4377), and macOS then asks for a link that the WCN7860 supports. Sound changes to call quality during a recording. The AirPods HD Mic does not use a voice link, and the music continues. Nobody recorded a test of the two inputs together.

## How it operates

The AirPods can also send the microphone audio on their accessory channel, next to the music.

1. The Bluetooth driver finds the accessory channel in the traffic of macOS. When a program records, the driver sends a start message.
2. The driver gives the AAC-ELD audio to one program at a time, through the `ErhaiAapMic` service. Only root and `_coreaudiod` can open it.
3. The plug-in `AirPodsMic.driver` decodes the audio and removes the background noise ([Voice Isolation](#voice-isolation)). macOS shows a 48 kHz mono input.
4. The agent `erhai-airpods-mic` returns the music to both ears after a recording. It also makes this input the default each time it appears, and replaces the input that was selected before. If you select a different input more than 10 seconds later, your selection stays until the next time.

| Path | Contents |
|---|---|
| `drivers/soc/bluetooth/AapMic.h` | The messages and the queue, with no kernel calls |
| `drivers/soc/bluetooth/AapMicService.{h,cpp}` | The IOKit service |
| `drivers/soc/bluetooth/ErhaiBtHciShim.h`, `Sm8750Bluetooth.cpp` | The connection to the Bluetooth driver |
| `userland/airpods-mic/` | The plug-in, the agent and the recording tool |

## Voice Isolation

The plug-in puts the Voice Isolation effect of macOS (`AUSoundIsolation`) on the audio before a program gets it. The effect keeps voices and removes other sounds. It is on by default and adds 56 ms of delay. If it fails, the microphone continues without it.

```sh
erhai-airpods-mic isolation        # Show the state
erhai-airpods-mic isolation off    # Set it to off, for example to record music. macOS keeps the setting
erhai-airpods-mic isolation on
```

## Install

- The driver is in the kernel collection. An official release does not have it. **Each official update removes the driver**, and you must build and install it again.
- `tools/build` builds the driver. It does not build or install the plug-in and the agent. `userland/airpods-mic/build.py` builds them.

## Check

```sh
ioreg -l -w0 | grep sm8750-bt-aap-reserved       # Yes: the driver is there
sudo /usr/local/bin/erhai-airpods-mic status     # "channel closed": connect the AirPods again
```

## Test results

| Test | Result |
|---|---|
| Record in an app | Operates on 0.16.0, 1.1.0 and 1.2.0 (user report). On 1.3.0 it is installed, and the result is not recorded yet |
| Voice Isolation, host test with synthetic speech and noise | The noise goes from -42 dB to -94 dB. The speech level changes by less than 1 dB |
| Voice Isolation on the tablet, 1.3.0 | macOS loads it in its audio process (56 ms of delay). **No recording with real AirPods and background noise is on record** |
| Start from sniff mode, with no sound before | One good run on a test build of 2026-12-26 |
| Quick stop and start with music, 10 minutes with music, connect again, a call, sleep and wake | **Not tested on 1.2.0 or 1.3.0** |

The driver still contains lab code: other forms of the voice link command, and a service call that sends a raw message.
