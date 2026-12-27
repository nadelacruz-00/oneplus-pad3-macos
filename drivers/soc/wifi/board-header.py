#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the WCN7860 board constants used by the two kexts."""
import argparse
import json
import re
import tomllib
from pathlib import Path


def digest(text):
    raw = bytes.fromhex(text)
    if len(raw) != 32:
        raise ValueError("expected a SHA-256 digest")
    return "{" + ", ".join(f"0x{v:02x}" for v in raw) + "}"


def generate(board):
    wifi = board["wifi"]
    lines = ["/* SPDX-License-Identifier: BSD-2-Clause-Patent */", "#pragma once"]
    for name in ("wlan_en", "sw_ctrl", "perst", "clkreq", "wake"):
        lines.append(f"#define ERHAI_WIFI_{name.upper()} {int(wifi[name])}")
    sid, gpio = wifi["bt_en"]
    lines.extend([f"#define ERHAI_WIFI_BT_SID {sid}",
                  f"#define ERHAI_WIFI_BT_PAGE {0x88 + gpio - 1}"])
    supplies = ("vddio", "vddio1p2", "vddaon", "vdddig", "vddrfa1p2", "vddrfa1p8", "vdda-phy", "vdda-pll")
    rails = {r["supply"]: r for r in wifi["rails"]}
    if len(rails) != len(supplies) or len(wifi["rails"]) != len(supplies):
        raise ValueError("expected six PMU and two PHY rails")
    rows = []
    for index, supply in enumerate(supplies):
        r = rails[supply]
        resource = r["resource"]
        match = re.fullmatch(r"(ldo|smp)([a-p])([1-9][0-9]*)", resource)
        if not match:
            raise ValueError(f"invalid cmd-db regulator name {resource}")
        kind, pmic, number = match.groups()
        sid = ord(pmic) - ord("a")
        order = index + 1 if index < 6 else 0
        fields = [json.dumps(supply), json.dumps(r["regulator"]), json.dumps(resource), sid,
                  number if kind == "smp" else 0, number if kind == "ldo" else 0,
                  order, r["min_mv"], r["max_mv"], {"lpm": 4, "hpm": 7}[r["initial_mode"]]]
        rows.append("    X(" + ", ".join(map(str, fields)) + ")")
    lines.append("#define ERHAI_WIFI_RAILS(X) " + "\\\n" + " \\\n".join(rows))
    if "firmware" not in wifi:   # A board whose Wi-Fi is not linked: the other drivers read the pins and rails above.
        return "\n".join(lines) + "\n"
    files = {f["name"]: f for f in wifi["firmware"]}
    required = {"amss20.bin", "phy_ucode20.elf", "aux_ucode20.elf", "bdwlan.elf", "regdb.bin", "qdss_trace_config_v2.cfg"}
    missing = required.difference(files)
    if missing:
        raise ValueError("missing WCN7860 firmware: " + ", ".join(sorted(missing)))
    if len(files) != len(wifi["firmware"]):
        raise ValueError("duplicate WCN7860 firmware member")
    # The first member is fragmented. The final upload carries all other board entries.
    names = ["amss20.bin", *(name for name in files if name != "amss20.bin")]
    lines.append(f"#define ERHAI_WIFI_AMSS_SIZE {files['amss20.bin']['size']}")
    lines.append("#define ERHAI_WIFI_AMSS_DIGEST " + digest(files["amss20.bin"]["sha256"]))
    lines.append("#define ERHAI_WIFI_SBL_DIGEST " + digest(files["amss20.bin"]["sbl_sha256"]))
    images = ["    {" + f'{json.dumps(n)}, {files[n]["size"]}, {digest(files[n]["sha256"])}' + "},"
              for n in names]
    lines.append("#define ERHAI_WIFI_IMAGES " + "\\\n" + " \\\n".join(images))
    # One driver serves every model: the files a model replaces, accepted in place of the board's of the same name.
    own = [f for v in board["variants"] for f in v.get("wifi_firmware", [])]
    for f in own:
        if f["name"] not in files or f["name"] == "amss20.bin" or f["size"] != files[f["name"]]["size"]:
            raise ValueError(f"{f['name']}: a model replaces a board file other than amss20.bin, of the same size")
    lines.append("#define ERHAI_WIFI_MODEL_IMAGES " + " ".join(
        "{" + f'{json.dumps(f["name"])}, {f["size"]}, {digest(f["sha256"])}' + "}," for f in own))
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    args.header.parent.mkdir(parents=True, exist_ok=True)
    args.header.write_text(generate(tomllib.loads(args.board.read_text())))
