#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail

FLAGS="-std=c++20 -O1 -Wall -Wextra -Werror ${SAN_FLAGS--fsanitize=address,undefined -fno-sanitize-recover=all}"
FLAGS="$FLAGS -Idrivers/soc/gpu -Idrivers/common/include"
D=drivers/soc/display
DPU="-I$OUT -I$D/Sm8750Dpu"
COMMAND="-I$OUT/command-panel -I$D/Sm8750Dpu"
GOP="-I$D/NativeGopDisplay"

python3 $D/dpu/board-header.py boards/erhai/board.toml "$OUT/ErhaiDpuBoard.h"
mkdir -p "$OUT/command-panel"
python3 $D/dpu/board-header.py $D/tests/command-panel/board.toml "$OUT/command-panel/ErhaiDpuBoard.h"
python3 $D/tests/board-limits.py "$OUT/ErhaiDpuBoard.h"

# Compiling takes most of the time, so the programs are compiled and run side by side, one per processor.
names=()
program() {  # NAME SOURCE OPTION...
  local name=$1
  shift
  names+=("$name")
  while (($(jobs -rp | wc -l) >= $(nproc))); do wait -n || true; done
  { ${CXX:-c++} $FLAGS "$@" -o "$OUT/$name" && "$OUT/$name" && touch "$OUT/$name.passed"; } > "$OUT/$name.log" 2>&1 &
}

# The longest first.
export ASAN_OPTIONS=detect_leaks=0
program dpu_flip_host $D/Sm8750Dpu/tests/dpu_flip_host.cpp $DPU
program panel_writes $D/Sm8750Dpu/tests/panel_writes.cpp $DPU
program external_host $D/Sm8750Dpu/tests/external_host.cpp $DPU
unset ASAN_OPTIONS
program gop_host $D/NativeGopDisplay/tests/gop_host.cpp -I"$TURNIPMETAL_SOURCE" $GOP
program dpu_host $D/Sm8750Dpu/tests/dpu_host.cpp $DPU
program dpu_command_host $D/Sm8750Dpu/tests/dpu_command_host.cpp $COMMAND
program cold-path $D/tests/cold-path.cpp $DPU
program cold-path-command $D/tests/cold-path.cpp $COMMAND
program dpu_pcc_host $D/Sm8750Dpu/tests/dpu_pcc_host.cpp $DPU
program swap-timeline $D/tests/swap-timeline.cpp -pthread -I$D
program density $D/tests/density.cpp $GOP
program scaling $D/tests/scaling.cpp $DPU
program scanout-state $D/tests/scanout-state.cpp $DPU
program sleep-scanout $D/tests/sleep-scanout.cpp -I$D/dpu
program cold-link $D/tests/cold-link.cpp $DPU
program scale-policy $D/tests/scale-policy.cpp $GOP
program flip-boot-back $D/tests/flip-boot-back.cpp $GOP
program dpu_clean_host $D/Sm8750Dpu/tests/dpu_clean_host.cpp $DPU
program dpu_refresh_host $D/Sm8750Dpu/tests/dpu_refresh_host.cpp $DPU
wait

failed=
for name in "${names[@]}"; do
  if [ -e "$OUT/$name.passed" ]; then cat "$OUT/$name.log"; else failed+=" $name"; fi
done
for name in $failed; do
  cat "$OUT/$name.log"
  echo "$name: FAILED"
done
[ -z "$failed" ]
