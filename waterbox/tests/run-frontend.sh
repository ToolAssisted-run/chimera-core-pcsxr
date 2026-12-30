#!/bin/bash
# Frontend test script for PCSX-Reloaded: loads pcsxr.chimeraCore inside
# headless Chimera (no display needed) and chimera-run, and verifies:
#  1. Standalone PS-X EXE under HLE BIOS matches run-native byte-for-byte
#     (Main RAM + SPU RAM), polls input (lag < 10), and exposes CPU registers.
#  2. Multi-file Mode 2 .bin/.cue project booted with a 512 KiB BIOS through
#     Chimera's firmware channel matches run-native byte-for-byte.
#  3. Turbo seeking (--check-turbo-states) produces byte-identical savestates
#     whether frames were drawn or not.
#  4. Project settings (region=pal) arrive in the guest and match native PAL.
#  5. Memory callbacks (write + exec watches via Lua) fire during execution.
#  6. Default keybinds (digital + DualShock axes) are adopted by Chimera.
#  7. Package contract tests (test-packages) and translation coverage pass.
#
# Usage: ./run-frontend.sh [--chimera-root <path>] [--frames N]
set -u

here="$(cd "$(dirname "$0")" && pwd)"
wb="$(cd "$here/.." && pwd)"
root="$(cd "$wb/.." && pwd)"
frames=120
chimera_root=""
while [ $# -gt 0 ]; do
	case "$1" in
		--chimera-root) chimera_root="$2"; shift ;;
		--frames) frames="$2"; shift ;;
		-*) echo "unknown option: $1" >&2; exit 2 ;;
		*) break ;;
	esac
	shift
done

if [ -z "$chimera_root" ]; then
	for candidate in "$root/../chimera" "$HOME/chimera"; do
		[ -d "$candidate" ] && { chimera_root="$candidate"; break; }
	done
fi
[ -n "$chimera_root" ] && [ -d "$chimera_root" ] || {
	echo "chimera checkout not found; pass --chimera-root <path>" >&2; exit 1; }
chimera_root="$(cd "$chimera_root" && pwd)"

chimera_exe="$chimera_root/build/meson-linux/source/ui/chimera"
crun="$chimera_root/build/dll/chimera-run"
test_pkgs="$chimera_root/build/meson-linux/source/ui/test-packages"
package="$chimera_root/build/Cores/pcsxr.chimeraCore"
rn="$root/build/meson-native/run-native"

[ -x "$chimera_exe" ] || { echo "Chimera not built: $chimera_exe" >&2; exit 1; }
[ -x "$crun" ] || { echo "chimera-run not built: $crun" >&2; exit 1; }
[ -f "$package" ] || { echo "package not installed: $package (run ../build-package.sh)" >&2; exit 1; }
[ -x "$rn" ] || { echo "native reference not built: $rn" >&2; exit 1; }

work="$here/work"
rm -rf "$work"
mkdir -p "$work"

rom="$work/test.exe"
disc="$work/game.cue"
bios="$work/test_bios.bin"
python3 "$here/gen-test-exe.py" "$rom" --disc "$disc" --bios "$bios"

export ALSOFT_DRIVERS=null \
	CHIMERA_CORES_DIR="$work/cores" \
	CHIMERA_QT_CACHE="$work/qt-cache" \
	CHIMERA_QT_RECOVERY="$work/qt-recovery" \
	CHIMERA_QT_HASHES="$work/qt-file-hashes.txt" \
	CHIMERA_QT_CHIMERA_SETTINGS="$work/no-chimera-config.ini"

mkdir -p "$work/cores"
ln -sf "$package" "$work/cores/pcsxr.chimeraCore"

ok=0
failed=0
report() { printf "%-28s %-9s %s\n" "$1" "$2" "$3"; case "$2" in PASS) ok=$((ok+1)) ;; *) failed=$((failed+1)) ;; esac; }
printf "%-28s %-9s %s\n" "Check" "Result" "Detail"
printf "%-28s %-9s %s\n" "-----" "------" "------"

declare -A settings_of firmware_of
settings_config() {
	python3 "$here/settings-config.py" "$1" "$2" "${3:-}"
	settings_of["$1"]="$2"
	firmware_of["$1"]="${3:-}"
}

game_project() {
	local tag="$1" cfg="$2" pkg="$3" game="$4"
	local dir="$work/projects"
	local settings="${settings_of[$cfg]:-}"
	local firmware="${firmware_of[$cfg]:-}"
	local fw=()
	if [ -n "$firmware" ]; then
		mapfile -t fw < <(python3 -c 'import json,sys
for k, v in json.loads(sys.argv[1]).items():
    print("--firmware"); print(k + "=" + v)' "$firmware")
	fi
	mkdir -p "$dir"
	local copy="$dir/$(basename "$game")"
	cp -f "$game" "$copy"
	if [ "${game##*.}" = "cue" ]; then
		cp -f "${game%.cue}.bin" "$dir/$(basename "${game%.cue}.bin")"
	fi
	"$crun" --new-project "$dir/$tag.chimeraProject" "$pkg" "$copy" \
		--settings "${settings:-"{}"}" "${fw[@]}" > "$dir/$tag.make.log" 2>&1 && echo "$dir/$tag.chimeraProject"
}

run_frontend() {
	local tag="$1" cfg="$2" nframes="$3" shot="${4:-}" game="${5:-$rom}" watch="${6:-0}"
	local job="$work/job.$tag.txt"
	local out="$work/$tag.ram.bin"
	local spu_out="$work/$tag.spu.bin"
	[ "${lua_script:-}" = dump-controls.lua ] && out="$work/$tag.controls.json" && spu_out=""
	{
		echo "frames=$nframes"
		echo "out=$out"
		[ -n "$spu_out" ] && echo "spu_out=$spu_out"
		echo "meta=$work/$tag.meta.txt"
		echo "shot=$shot"
		echo "watch=$watch"
	} > "$job"
	rm -f "$work/$tag.ram.bin" "$work/$tag.spu.bin" "$work/$tag.meta.txt"
	[ -n "$shot" ] && rm -f "$shot"
	local project
	project="$(game_project "$tag" "$cfg" "$package" "$game")" || {
		cp "$work/projects/$tag.make.log" "$work/$tag.log"
		return 1
	}
	( cd "$chimera_root" && env -u DISPLAY MINIHAWK_JOB="$job" timeout 600 "$chimera_exe" --headless \
		"--config=$cfg" "--core=$package" \
		"--lua=$here/${lua_script:-frontend-ram.lua}" "--project=$project" ) > "$work/$tag.log" 2>&1
	[ -f "$work/$tag.meta.txt" ] && grep -q "^status=OK" "$work/$tag.meta.txt"
}

native_dump() {
	local tag="$1" settings="$2" nframes="${3:-$frames}" game="${4:-$rom}" use_bios="${5:-0}"
	local wd="$work/native.$tag"
	rm -rf "$wd"
	mkdir -p "$wd"
	cp "$game" "$wd/"
	if [ "${game##*.}" = "cue" ]; then
		cp "${game%.cue}.bin" "$wd/"
	fi
	[ "$use_bios" = "1" ] && cp "$bios" "$wd/bios"
	printf '{"disc":["%s"]}\n' "$(basename "$game")" > "$wd/slots"
	printf '%s\n' "$settings" > "$wd/settings"
	"$rn" "$wd" --frames "$nframes" \
		--dump-domain "Main RAM" "$work/native.$tag.ram.bin" \
		--dump-domain "SPU RAM" "$work/native.$tag.spu.bin" \
		> "$work/native.$tag.txt" 2>&1
}

# ---- 1. Headless Chimera matches native build byte-for-byte (PS-EXE) ----
settings_config "$work/settings.base.json" '{"bios_mode":"hle"}'
if ! native_dump "base" '{"bios_mode":"hle"}'; then
	report "exe:frontend" FAIL "native runner error (see tests/work/native.base.txt)"
elif ! run_frontend "base" "$work/settings.base.json" "$frames" "$work/base.png"; then
	report "exe:frontend" FAIL "no OK meta (see tests/work/base.log)"
elif ! cmp -s "$work/native.base.ram.bin" "$work/base.ram.bin"; then
	report "exe:frontend" FAIL "Main RAM differs from native reference"
elif ! cmp -s "$work/native.base.spu.bin" "$work/base.spu.bin"; then
	report "exe:frontend" FAIL "SPU RAM differs from native reference"
else
	lag="$(sed -n 's/^lag=//p' "$work/base.meta.txt")"
	pc="$(sed -n 's/^pc=//p' "$work/base.meta.txt")"
	if [ -z "$lag" ] || [ "$lag" -ge 10 ]; then
		report "exe:frontend" FAIL "unexpected lag count: ${lag:-missing}"
	elif [ -z "$pc" ] || [ "$pc" = "0" ]; then
		report "exe:frontend" FAIL "CPU PC register did not report a live address"
	else
		report "exe:frontend" PASS "$frames frames, Main RAM + SPU RAM identical to native (lag=$lag)"
	fi
fi

# ---- 2. Multi-file .bin/.cue + Real BIOS firmware channel through Chimera ----
fw_json="{\"bios\": \"$bios\"}"
settings_config "$work/settings.disc.json" '{"bios_mode":"real"}' "$fw_json"
if ! native_dump "disc" '{"bios_mode":"real"}' 60 "$disc" 1; then
	report "disc:cue-frontend" FAIL "native disc runner error (see tests/work/native.disc.txt)"
elif ! run_frontend "disc" "$work/settings.disc.json" 60 "" "$disc"; then
	report "disc:cue-frontend" FAIL "disc run did not report OK (see tests/work/disc.log)"
elif ! cmp -s "$work/native.disc.ram.bin" "$work/disc.ram.bin"; then
	report "disc:cue-frontend" FAIL "disc Main RAM differs from native reference"
elif ! cmp -s "$work/native.disc.spu.bin" "$work/disc.spu.bin"; then
	report "disc:cue-frontend" FAIL "disc SPU RAM differs from native reference"
else
	report "disc:cue-frontend" PASS "60 frames of .bin/.cue + Real BIOS via firmware channel match native"
fi

# ---- 3. Turbo states: drawn vs undrawn savestates are byte-identical ----
if "$crun" --project "$work/projects/base.chimeraProject" "$package" \
		--frames "$frames" --record "$work/turbo.movie.txt" > "$work/turbo.log" 2>&1 &&
	"$crun" --new-project "$work/projects/turbo.chimeraProject" "$package" \
		"$work/projects/test.exe" "$work/turbo.movie.txt" \
		--settings '{"bios_mode":"hle"}' >> "$work/turbo.log" 2>&1 &&
	"$crun" --project "$work/projects/turbo.chimeraProject" "$package" \
		--check-turbo-states 40,80,120 >> "$work/turbo.log" 2>&1; then
	report "turbo-states" PASS "states at frames 40, 80, and 120 are byte-identical drawn or undrawn"
else
	report "turbo-states" FAIL "$(grep -m1 'differs\|^chimera-run' "$work/turbo.log") (see tests/work/turbo.log)"
fi

# ---- 4. Settings reach the core through Chimera (PAL changes machine state) ----
settings_config "$work/settings.pal.json" '{"bios_mode":"hle","region":"pal"}'
if ! native_dump "pal" '{"bios_mode":"hle","region":"pal"}'; then
	report "settings:region" FAIL "native PAL runner error (see tests/work/native.pal.txt)"
elif ! run_frontend "pal" "$work/settings.pal.json" "$frames"; then
	report "settings:region" FAIL "PAL run did not report OK (see tests/work/pal.log)"
elif ! cmp -s "$work/native.pal.ram.bin" "$work/pal.ram.bin"; then
	report "settings:region" FAIL "PAL Main RAM differs from native PAL reference"
elif ! cmp -s "$work/native.pal.spu.bin" "$work/pal.spu.bin"; then
	report "settings:region" FAIL "PAL SPU RAM differs from native PAL reference"
elif cmp -s "$work/base.spu.bin" "$work/pal.spu.bin"; then
	report "settings:region" FAIL "PAL run matched NTSC SPU RAM - region setting did not take effect"
else
	report "settings:region" PASS "region=pal arrived via Chimera, matches native PAL and differs from NTSC"
fi

# ---- 4b. CPU Emulation setting (dynarec on x86_64) arrives through Chimera ----
if [ "$(uname -m)" = "x86_64" ]; then
	settings_config "$work/settings.dyn.json" '{"bios_mode":"hle","cpu":"dynarec"}'
	if ! native_dump "dyn" '{"bios_mode":"hle","cpu":"dynarec"}' 60; then
		report "settings:cpu-dynarec" FAIL "native dynarec runner error (see tests/work/native.dyn.txt)"
	elif ! run_frontend "dyn" "$work/settings.dyn.json" 60; then
		report "settings:cpu-dynarec" FAIL "dynarec run did not report OK (see tests/work/dyn.log)"
	elif ! cmp -s "$work/native.dyn.ram.bin" "$work/dyn.ram.bin"; then
		report "settings:cpu-dynarec" FAIL "dynarec Main RAM differs from native dynarec reference"
	elif ! cmp -s "$work/native.dyn.spu.bin" "$work/dyn.spu.bin"; then
		report "settings:cpu-dynarec" FAIL "dynarec SPU RAM differs from native dynarec reference"
	else
		report "settings:cpu-dynarec" PASS "cpu=dynarec arrived via Chimera and matches native dynarec byte-for-byte"
	fi
fi

# ---- 5. Memory callbacks (write + exec watches via Lua) ----
settings_config "$work/settings.watch.json" '{"bios_mode":"hle"}'
if ! run_frontend "watch" "$work/settings.watch.json" 10 "" "$rom" 1; then
	report "callbacks:memory" FAIL "callback run did not report OK (see tests/work/watch.log)"
else
	whits="$(sed -n 's/^write_hits=//p' "$work/watch.meta.txt")"
	ehits="$(sed -n 's/^exec_hits=//p' "$work/watch.meta.txt")"
	if [ -z "$whits" ] || [ "$whits" -lt 8 ]; then
		report "callbacks:memory" FAIL "expected >= 8 write callback hits at 0x20000, got ${whits:-0}"
	elif [ -z "$ehits" ] || [ "$ehits" -lt 1 ]; then
		report "callbacks:memory" FAIL "expected >= 1 exec callback hit at 0x10000, got ${ehits:-0}"
	else
		report "callbacks:memory" PASS "Main RAM write ($whits hits) and exec ($ehits hits) callbacks fired"
	fi
fi

# ---- 6. Shipped keybinds become Chimera defaults ----
lua_script=dump-controls.lua
settings_config "$work/settings.keys.json" '{"bios_mode":"hle"}'
if run_frontend "keys" "$work/settings.keys.json" 1; then
	lua_script=
	if python3 "$here/check-keybinds.py" "$work/keys.controls.json" \
		"$wb/default_keybinds.json" "PlayStation Controllers" > "$work/keys.txt" 2>&1; then
		report "keybinds" PASS "$(cat "$work/keys.txt")"
	else
		report "keybinds" FAIL "$(head -1 "$work/keys.txt")"
	fi
else
	lua_script=
	report "keybinds" FAIL "run did not report OK (see tests/work/keys.log)"
fi

# ---- 7. Package contract tests and translation coverage ----
if [ -x "$test_pkgs" ]; then
	if env -u DISPLAY "$test_pkgs" "$work/cores" > "$work/contract.log" 2>&1; then
		report "contract:package" PASS "all test-packages contract checks passed"
	else
		report "contract:package" FAIL "$(grep -m1 '^FAIL' "$work/contract.log" || tail -n 1 "$work/contract.log")"
	fi
fi
if [ -f "$chimera_root/tools/check-core-texts.py" ]; then
	if python3 "$chimera_root/tools/check-core-texts.py" "$wb" > "$work/texts.log" 2>&1; then
		report "contract:texts" PASS "$(cat "$work/texts.log")"
	else
		report "contract:texts" FAIL "$(head -1 "$work/texts.log")"
	fi
fi

echo
echo "$ok ok, $failed failed"
[ "$failed" -eq 0 ]
