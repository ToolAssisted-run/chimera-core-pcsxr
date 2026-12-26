#!/bin/sh
# Applies patches/*.patch to the pristine extern/pcsxr submodule working tree.
# Idempotent: checks a marker unique to the patch series before applying.
set -eu
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/.." && pwd)"
sub="$root/extern/pcsxr"

# Make sure the submodule is actually checked out so git apply never touches
# the parent repository by accident.
sub_top="$(git -C "$sub" rev-parse --show-toplevel 2>/dev/null || true)"
sub_real="$(cd "$sub" 2>/dev/null && pwd || true)"
if [ -z "$sub_top" ] || [ "$sub_top" != "$sub_real" ]; then
	echo "extern/pcsxr submodule is not initialized; run: git submodule update --init --recursive" >&2
	exit 1
fi

marker="pcsxr_notify_drive_activity"
if grep -q "$marker" "$sub/libpcsxcore/cdriso.c" 2>/dev/null; then
	exit 0
fi

for p in "$root"/patches/*.patch; do
	git -C "$sub" apply "$p"
	echo "applied $(basename "$p")"
done
