# AGENTS.md - chimera-core-pcsxr

PlayStation (PS1) core for Chimera, built from upstream PCSX-Reloaded
(`loathingKernel/pcsxr`, pinned as submodule `extern/pcsxr`).

## Layout

- `extern/pcsxr/` - upstream PCSX-Reloaded submodule (never commit edits directly inside it; export changes into `patches/`).
- `patches/` - numbered patches applied to `extern/pcsxr/` by `waterbox/apply-patches.sh`:
  - `0001-libpcsxcore-determinism-and-hooks.patch` - deterministic lid state, static plugin hooks, `.cue` loader fixes, RAM-only memory cards, lazy PGXP memory allocation, memory callback hooks, and BIOS bootstrap safety cap.
  - `0002-dfxvideo-headless.patch` - strips X11/GTK and wall-clock calls from P.E.Op.S. Soft GPU under `PCSXR_HEADLESS`.
  - `0003-dfsound-headless.patch` - strips pthreads/wall-clock calls from P.E.Op.S. SPU under `PCSXR_HEADLESS` and outputs audio synchronously every frame.
- `waterbox/` - miniBox adapter (`cinterface.c`, `pcsxr_video.c`, `pcsxr_audio.c`, `pcsxr_pad.c`, `pcsxr_plugins.c`), vendored MIT `miniz` (`waterbox/miniz/`), native and sandbox test harnesses (`run-native.c`, `run-wbx.c`, `gate-harness.h`), build and packaging scripts (`apply-patches.sh`, `setup-guest.sh`, `build-package.sh`), package declarations (`waterbox.config`, `file_slots.json`, `default_keybinds.json`, `package-licenses.json`), 26 translation tables (`languages/*.json`), and test scripts (`run-gate.sh`, `tests/run-frontend.sh`, `tests/gen-test-exe.py`).
- `meson.build`, `meson_options.txt` - builds both the native drivers (`run-native`, `run-wbx`) and the sandboxed guest (`core.wbx`).
- `docs/BUILDING.md`, `docs/PLAN.md` - build instructions and design log.

## Build and test commands (in order)

Assuming a built Chimera checkout at `$CHIMERA` (with miniBox built under `$CHIMERA/extern/chimera-common-minibox/build/meson-linux`):

```sh
git submodule update --init --recursive
./waterbox/apply-patches.sh

# 1. Build native reference and sandbox drivers
meson setup build/meson-native -Dminibox_dir="$CHIMERA/extern/chimera-common-minibox"
ninja -C build/meson-native

# 2. Build sandboxed guest core.wbx and verify sandbox constraints
MINIBOX_DIR="$CHIMERA/extern/chimera-common-minibox" ./waterbox/setup-guest.sh
ninja -C build/meson-guest
python3 "$CHIMERA/extern/chimera-common-minibox/source/guest/wbx-tp-rewrite.py" build/meson-guest/core.wbx
sh "$CHIMERA/extern/chimera-common-minibox/source/guest/check-wbx.sh" build/meson-guest/core.wbx waterbox/waterbox.config

# 3. Run the core test script (native == sandbox == rerecord == turbo == settings == savedata)
./waterbox/run-gate.sh

# 4. Package pcsxr.chimeraCore into $CHIMERA/build/Cores/
./waterbox/build-package.sh -m "$CHIMERA/extern/chimera-common-minibox" -r "$CHIMERA"

# 5. Run the frontend test script (headless Chimera, chimera-run --check-turbo-states, contract tests)
./waterbox/tests/run-frontend.sh --chimera-root "$CHIMERA"
```

To also test a local commercial PlayStation disc and real BIOS (never commit these files):

```sh
CHIMERA_PS1_BIOS=/path/to/scph5501.bin CHIMERA_PS1_DISC=/path/to/game.cue ./waterbox/run-gate.sh
```

## Rules

- Keep upstream changes in `patches/` and verify `./waterbox/apply-patches.sh` stays idempotent. Never leave uncommitted changes inside `extern/pcsxr/` when committing.
- No absolute paths and no reliance on `$HOME` in build or packaging scripts.
- No host clocks, threads, disk writes, or network code in the guest.
- Write prose in plain language using ASCII only.
- Commit format: `type(scope): summary`, body opens with a `For TASers:` line and an `Impact:` line (`none`, `minor`, `major`, or `breaking`) for nightly release notes, followed by what changed and what tests ran. Stage explicit paths only; no amending or force pushing.
