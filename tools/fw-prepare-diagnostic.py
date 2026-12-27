#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Export verified source objects into a fresh board firmware build directory."""
import argparse
import hashlib
from pathlib import Path
import runpy
import subprocess
import sys
import tarfile
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("uefi", "secpart", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--unixnu", type=Path, help="UniXNU repository checkout for package/UniXNUPkg")
    parser.add_argument("--ext4", type=Path, help="edk2-platforms checkout for Features/Ext4Pkg/Ext4Dxe")
    args = parser.parse_args()
    pins = tomllib.loads((ROOT / "pins/firmware.lock.toml").read_text())
    # linux0922/UniXNU-erhai's board package (see NOTICE), and what the board changes in it.
    patches = runpy.run_path(str(ROOT / "tools/board.py"))["UEFI_PATCHES"]
    args.output.mkdir(parents=True, exist_ok=False)
    for tree in pins["tree"]:
        path = tree["path"]
        destination = args.output / path
        destination.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryFile(dir=args.output) as archive:
            subprocess.run(["git", "-C", args.uefi / path, "archive", "--format=tar", tree["commit"]],
                           stdout=archive, check=True)
            archive.seek(0)
            with tarfile.open(fileobj=archive, mode="r:") as tar:
                tar.extractall(destination, filter="data")
    for directory, diff in [(args.output, path.read_bytes()) for path in patches] + [
        (args.output / "Mu_Basecore", path.read_bytes()) for path in sorted(
            (args.output / "Resources/MuPatches").glob("*.patch"))]:
        subprocess.run(["patch", "--batch", "--forward", "--binary", "-s", "-p1"], cwd=directory, input=diff, check=True)
    if args.unixnu:
        with tempfile.TemporaryFile(dir=args.output) as archive:
            subprocess.run(["git", "-C", args.unixnu, "archive", "--format=tar", pins["unixnu"]["commit"],
                            "package/UniXNUPkg"], stdout=archive, check=True)
            archive.seek(0)
            with tarfile.open(fileobj=archive, mode="r:") as tar:
                tar.extractall(args.output, filter="data")
        bm_patch = (ROOT / "firmware/boot-manager/unixnu-boot-manager.patch").read_bytes()
        subprocess.run(["patch", "--batch", "--forward", "--fuzz=0", "-s", "-p1"],
                       cwd=args.output, input=bm_patch, check=True)
    if args.ext4:
        ext4 = pins["ext4"]
        with tempfile.TemporaryFile(dir=args.output) as archive:
            subprocess.run(["git", "-C", args.ext4, "archive", "--format=tar", ext4["commit"],
                            ext4["directory"]], stdout=archive, check=True)
            archive.seek(0)
            with tarfile.open(fileobj=archive, mode="r:") as tar:
                tar.extractall(args.output, filter="data")
        staged_dir = args.output / ext4["directory"]
        actual = {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in sorted(staged_dir.iterdir()) if p.is_file()}
        if actual != ext4["sha256"]:
            sys.exit(f'Staged {ext4["directory"]} files do not match pins/firmware.lock.toml')
    subprocess.run([sys.executable, ROOT / "tools/fw-stage-profile.py", args.output, ROOT / "firmware/diagnostic",
                    args.secpart], check=True)

if __name__ == "__main__":
    main()
