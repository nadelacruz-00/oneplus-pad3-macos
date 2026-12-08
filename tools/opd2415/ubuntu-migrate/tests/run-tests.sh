#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Offline test run for the erhai-migrate kit (never touches the live system or the tablet).
#   ERHAI_MIGRATE_REF=<extracted reference root> tests/run-tests.sh
set -eu
kit=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
for f in "$kit/payload/etc/kernel/postinst.d/zz-erhai-uefi" "$kit/payload/etc/kernel/postrm.d/zz-erhai-uefi" \
	"$kit/tools/snapshot-port.sh" "$kit/tools/restore-partitions.sh" "$0"; do
	sh -n "$f"
done
if command -v shellcheck >/dev/null 2>&1; then
	shellcheck -s sh "$kit/payload/etc/kernel/postinst.d/zz-erhai-uefi" "$kit/payload/etc/kernel/postrm.d/zz-erhai-uefi" \
		"$kit/tools/snapshot-port.sh" "$kit/tools/restore-partitions.sh" "$0"
else
	echo "run-tests: shellcheck not installed; sh -n syntax checks only"
fi
python3 -B -c 'import ast, sys
for f in sys.argv[1:]:
    ast.parse(open(f).read(), f)' "$kit/erhai-migrate" "$kit/payload/usr/lib/erhai-migrate/erhai-uefi" \
	"$kit/tests/test_kit.py"
(cd "$kit/port" && sha256sum -c --quiet SHA256SUMS)
exec python3 -B "$kit/tests/test_kit.py" "$@"
