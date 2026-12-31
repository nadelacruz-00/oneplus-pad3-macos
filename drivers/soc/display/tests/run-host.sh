#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail

CC_BIN="${CC:-cc}"
CXX_BIN="${CXX:-c++}"
WARN="-Wall -Wextra -Werror"
SAN="${SAN_FLAGS--fsanitize=address,undefined -fno-sanitize-recover=all}"
FLAGS="$WARN $SAN -Idrivers/soc/gpu -Idrivers/common/include"

python3 drivers/soc/display/dpu/board-header.py boards/erhai/board.toml "$OUT/ErhaiDpuBoard.h"

if [ -f "drivers/soc/display/tests/board-limits.py" ]; then
  python3 drivers/soc/display/tests/board-limits.py "$OUT/ErhaiDpuBoard.h"
fi

$CXX_BIN -std=c++20 -O1 $FLAGS -I"drivers/soc/display/NativeGopDisplay" \
  drivers/soc/display/tests/density.cpp -o "$OUT/density"
"$OUT/density"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  drivers/soc/display/tests/scaling.cpp -o "$OUT/scaling"
"$OUT/scaling"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  drivers/soc/display/tests/scanout-state.cpp -o "$OUT/scanout-state"
"$OUT/scanout-state"

if [ -f "drivers/soc/display/tests/sleep-scanout.cpp" ]; then
  $CXX_BIN -std=c++20 -O1 $FLAGS -Idrivers/soc/display/dpu \
    drivers/soc/display/tests/sleep-scanout.cpp -o "$OUT/sleep-scanout"
  "$OUT/sleep-scanout"
fi

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  drivers/soc/display/tests/cold-link.cpp -o "$OUT/cold-link"
"$OUT/cold-link"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  drivers/soc/display/tests/cold-path.cpp -o "$OUT/cold-path"
"$OUT/cold-path"

if [ -f "drivers/soc/display/tests/scale-policy.cpp" ]; then
  $CXX_BIN -std=c++20 -O1 $FLAGS -I"drivers/soc/display/NativeGopDisplay" \
    drivers/soc/display/tests/scale-policy.cpp -o "$OUT/scale-policy"
  "$OUT/scale-policy"
fi

if [ -f "drivers/soc/display/tests/flip-boot-back.cpp" ]; then
  $CXX_BIN -std=c++20 -O1 $FLAGS -I"drivers/soc/display/NativeGopDisplay" \
    drivers/soc/display/tests/flip-boot-back.cpp -o "$OUT/flip-boot-back"
  "$OUT/flip-boot-back"
fi

$CXX_BIN -std=c++20 -O1 -pthread $FLAGS -Idrivers/soc/display \
  drivers/soc/display/tests/swap-timeline.cpp -o "$OUT/swap-timeline"
"$OUT/swap-timeline"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_clean_host.cpp" -o "$OUT/dpu_clean_host"
"$OUT/dpu_clean_host"

$CXX_BIN -std=c++20 -O2 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_flip_host.cpp" -o "$OUT/dpu_flip_host"
ASAN_OPTIONS=detect_leaks=0 "$OUT/dpu_flip_host"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/panel_writes.cpp" -o "$OUT/panel_writes"
ASAN_OPTIONS=detect_leaks=0 "$OUT/panel_writes"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/external_host.cpp" -o "$OUT/external_host"
ASAN_OPTIONS=detect_leaks=0 "$OUT/external_host"

mkdir -p "$OUT/command-panel"
python3 drivers/soc/display/dpu/board-header.py drivers/soc/display/tests/command-panel/board.toml "$OUT/command-panel/ErhaiDpuBoard.h"
$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT/command-panel" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_command_host.cpp" -o "$OUT/dpu_command_host"
"$OUT/dpu_command_host"
$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT/command-panel" -I"drivers/soc/display/Sm8750Dpu" \
  drivers/soc/display/tests/cold-path.cpp -o "$OUT/cold-path-command"
"$OUT/cold-path-command"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_refresh_host.cpp" -o "$OUT/dpu_refresh_host"
"$OUT/dpu_refresh_host"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_host.cpp" -o "$OUT/dpu_host"
"$OUT/dpu_host"

$CXX_BIN -std=c++20 -O1 $FLAGS -I"$OUT" -I"drivers/soc/display/Sm8750Dpu" \
  "drivers/soc/display/Sm8750Dpu/tests/dpu_pcc_host.cpp" -o "$OUT/dpu_pcc_host"
"$OUT/dpu_pcc_host"

$CXX_BIN -std=c++20 -O2 $FLAGS -I"$TURNIPMETAL_SOURCE" -Idrivers/common/include -I"drivers/soc/display/NativeGopDisplay" \
  "drivers/soc/display/NativeGopDisplay/tests/gop_host.cpp" -o "$OUT/gop_host"
"$OUT/gop_host"
