# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Write the process directory's functions of Mesa's disk_cache_os.c, with the series applied (argument: the Mesa tree), for
test_disk_cache_process_dir.c: disk_cache_set_process_dir, disk_cache_process_dir, disk_cache_generate_cache_dir and
disk_cache_enabled, which stand next to each other there."""
from pathlib import Path
import sys

source = (Path(sys.argv[1]) / 'src/util/disk_cache_os.c').read_text()
start = source.index('static char *process_dir;')
enabled = source.index('\ndisk_cache_enabled()', start)
sys.stdout.write(source[start:source.index('\n}\n', enabled) + 3])
