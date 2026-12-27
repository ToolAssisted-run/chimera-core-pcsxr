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

# Check if the final patch is already applied (the whole series is in place).
count=0
last=""
for p in "$root"/patches/*.patch; do
	count=$((count + 1))
	last="$p"
done
if [ -n "$last" ] && git -C "$sub" apply --reverse --check "$last" 2>/dev/null; then
	echo "already applied: all $count patches"
	exit 0
fi

# Apply cleanly from pristine tree (or apply only missing tail patches).
for p in "$root"/patches/*.patch; do
	if git -C "$sub" apply --check "$p" 2>/dev/null; then
		git -C "$sub" apply "$p"
		echo "applied $(basename "$p")"
	fi
done
