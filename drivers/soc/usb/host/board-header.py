#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the board facts of the USB host driver: the port's switch and the reset trace."""
import argparse
from pathlib import Path
import tomllib


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    board = tomllib.loads(args.board.read_text())
    host = board["usb"]["host"]
    stage0 = board["boot"]["stage0"]
    trace = host.get("trace_sdam_offset", 0)   # 0: no trace
    taken = {
        "boot mailbox": (stage0.get("sdam_offset"), 8),
        "boot stage": (stage0.get("sdam_stage_offset"), 2),
        "sleep forensics": (board.get("sleep", {}).get("sdam_poll_offset"), 8),   # the reset cause shares its byte +6
        "RTC offset": (board.get("rtc", {}).get("sdam_offset"), 4),
        "restart reason": (board["boot"]["menu"]["reboot_reason_offset"], 1),
    }
    if trace and not 0x45 <= trace <= 0x7f - 3:
        raise SystemExit(f"trace_sdam_offset {trace:#x}: 4 bytes inside SDAM2 0x45..0x7f")
    for name, (first, count) in taken.items():
        if trace and first is not None and first < trace + 4 and trace < first + count:
            raise SystemExit(f"trace_sdam_offset {trace:#x}..{trace + 3:#x} overlaps the {name} at {first:#x}")
    args.output.write_text("\n".join([
        "// SPDX-License-Identifier: BSD-2-Clause-Patent",
        "#pragma once",
        "#include <stdint.h>",
        "namespace erhaiusb {",
        "constexpr unsigned usbssPins[2] = {%d, %d};" % tuple(host["sbu_i2c_pins"]),
        f"constexpr uint8_t usbssAddress = {host['sbu_i2c_address']:#x};",
        f"constexpr int orientationGpio = {host.get('orientation_gpio', -1)};   // high for the reverse; -1: none",
        f"constexpr uint16_t traceSdamPpid = {stage0['sdam_ppid']:#x};",
        f"constexpr uint8_t traceSdamOffset = {trace:#x};",
        f"constexpr uint16_t ponLogPpids[] = {{{', '.join(f'{v:#x}' for v in host['pon_log_ppids'])}}};",
        "}", "",
    ]))


if __name__ == "__main__":
    main()
