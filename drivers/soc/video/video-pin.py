#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the VPU reservation and firmware pin from the board and vendor firmware lock."""
from pathlib import Path
import json
import sys
import tomllib

board = tomllib.loads(Path(sys.argv[1]).read_text())["video"]
pins = tomllib.loads(Path(sys.argv[2]).read_text())["file"]
member = board["firmware_path"]
pin, = [entry for entry in pins if entry["path"] == member]
digest = bytes.fromhex(pin["sha256"])
if len(digest) != 32:
    raise ValueError("Expected a SHA-256 digest")
octets = ", ".join(f"0x{byte:02x}" for byte in digest)
Path(sys.argv[3]).write_text(f"""// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
namespace sm8750video {{
constexpr const char *kFirmwareFsPath = {json.dumps("/Library/Firmware/" + member)};
constexpr const char *kFirmwareName = {json.dumps(board["firmware_name"])};
constexpr uint32_t kFirmwareBytes = {pin["size"]};
constexpr uint8_t kFirmwareSha256[32] = {{{octets}}};
constexpr uint64_t kCarveout = {board["carveout_base"]:#x};
constexpr uint64_t kCarveoutBytes = {board["carveout_size"]:#x};
}}
""")
