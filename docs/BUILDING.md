# Building chimera-core-pcsxr

This guide covers building the PCSX-Reloaded PlayStation core (`pcsxr.chimeraCore`) from a fresh clone on Linux (`x86_64` or `aarch64`). The same guest package runs on Windows, Linux, and macOS hosts of the same CPU architecture.

## Prerequisites

- Linux (`x86_64` or `aarch64`) with `gcc`, `meson`, `ninja`, `python3`, and `git`
- A built [Chimera](https://github.com/ToolAssisted-run/chimera) checkout (including its `extern/chimera-common-minibox` submodule)

Build miniBox's host library and guest C toolchain once inside your Chimera checkout:

```sh
mb="$CHIMERA/extern/chimera-common-minibox"
meson setup "$mb/build/meson-linux" "$mb"
meson compile -C "$mb/build/meson-linux"
```

## Step 1: Clone and patch upstream PCSX-Reloaded

```sh
git clone --recurse-submodules https://github.com/ToolAssisted-run/chimera-core-pcsxr.git
cd chimera-core-pcsxr
./waterbox/apply-patches.sh
```

`apply-patches.sh` checks out the pinned upstream submodule (`loathingKernel/pcsxr`) and applies the three patches under `patches/` idempotently.

## Step 2: Build the native reference and sandbox drivers

```sh
meson setup build/meson-native -Dminibox_dir="$CHIMERA/extern/chimera-common-minibox"
ninja -C build/meson-native
```

This produces:
- `build/meson-native/run-native` - runs `waterbox/cinterface.c` and PCSX-Reloaded natively on the host as the reference oracle.
- `build/meson-native/run-wbx` - loads `build/meson-guest/core.wbx` inside the miniBox sandbox host.

## Step 3: Build the sandboxed core (`core.wbx`)

```sh
MINIBOX_DIR="$CHIMERA/extern/chimera-common-minibox" ./waterbox/setup-guest.sh
ninja -C build/meson-guest
python3 "$CHIMERA/extern/chimera-common-minibox/source/guest/wbx-tp-rewrite.py" build/meson-guest/core.wbx
sh "$CHIMERA/extern/chimera-common-minibox/source/guest/check-wbx.sh" build/meson-guest/core.wbx waterbox/waterbox.config
```

`wbx-tp-rewrite.py` rewrites thread-pointer reads for `aarch64` and macOS `x86_64`, and `check-wbx.sh` verifies that `core.wbx` has no forbidden TLS accesses or red-zone stack references.

## Step 4: Run the core test script

```sh
./waterbox/run-gate.sh
```

This generates free deterministic PlayStation test images (a MIPS R3000A `PS-X EXE`, a Mode 2/2352 multi-track `.bin`/`.cue` disc image, and a 512 KiB synthetic BIOS stub) and verifies:

- native == sandboxed execution (video, audio, lag frames, and every memory domain),
- turbo rendering (first half of frames undrawn) leaves the machine state, audio, and second-half pictures identical,
- per-frame savestate save/load round-trips (`--rerecord`) and cross-process session reloads (`--save-state` / `--load-state`),
- virtual time (300 ms wall-clock stall mid-run changes nothing),
- controller input reaches the emulated hardware (`lagFrames` and visible RAM/video changes),
- Mode 2 `.bin`/`.cue` ISO9660 loading, PAL serial auto-detection, Real BIOS slow/fast boot, and BIOS validation errors,
- 128 KiB Memory Card save data export and project re-import,
- PAL region override and DualShock/P2/Memory Card 2 settings.

To also run the optional commercial disc check with your own BIOS and game dump:

```sh
CHIMERA_PS1_BIOS=/path/to/scph5501.bin CHIMERA_PS1_DISC=/path/to/game.cue ./waterbox/run-gate.sh
```

## Step 5: Package and run the frontend test script

```sh
./waterbox/build-package.sh -m "$CHIMERA/extern/chimera-common-minibox" -r "$CHIMERA"
./waterbox/tests/run-frontend.sh --chimera-root "$CHIMERA"
```

`build-package.sh` builds a deterministic `pcsxr.chimeraCore` archive under `$CHIMERA/build/Cores/`, bundling licenses, 26 language tables, and Chimera's built-in Save Data and CPU Registers windows. `run-frontend.sh` runs headless Chimera, `chimera-run --check-turbo-states`, Lua memory callback checks, keybind checks, `test-packages`, and `check-core-texts.py`.

## Continuous integration

`.github/workflows/chimera.yml` runs both `core-gate` and `frontend-gate` on `ubuntu-24.04` (`x86_64`) and `ubuntu-24.04-arm` (`aarch64`). Scheduled daily runs and manual workflow dispatches publish immutable `nightly-YYYY-MM-DD` releases carrying both architectures.

## Troubleshooting

- **`miniBox guest toolchain missing`**: ensure you built `$CHIMERA/extern/chimera-common-minibox/build/meson-linux` before running `setup-guest.sh`.
- **`error.no_bios` when loading a game**: either provide a 512 KiB PlayStation BIOS file in Chimera's Firmware settings, or change **BIOS Mode** to **Built-in HLE** in project settings.
- **Dirty `extern/pcsxr` submodule**: patches are applied into `extern/pcsxr/` for building; reset it with `git -C extern/pcsxr checkout -- .` before checking submodule status, then re-run `./waterbox/apply-patches.sh` before building.
