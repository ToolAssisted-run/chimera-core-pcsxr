# Design Plan - chimera-core-pcsxr

## 1. Request and feasibility (2026-12-26, ToolAssisted-run/chimera#884)

Requested in `ToolAssisted-run/chimera#884` for PlayStation (PS1) games and ROM hacks (such as *Yu-Gi-Oh! Forbidden Memories* mods) that rely on PCSX-Reloaded's emulation behavior where DuckStation, ares, or BizHawk diverge.

- **New core vs existing core**: PCSX-Reloaded (`libpcsxcore` + P.E.Op.S. Soft GPU `dfxvideo` + P.E.Op.S. SPU `dfsound`) is a separate PlayStation emulator with distinct CPU/CD/GPU/SPU behavior from DuckStation, Mednafen, and ares, so it lives in its own repository `ToolAssisted-run/chimera-core-pcsxr`.
- **Upstream version and license**: `https://github.com/loathingKernel/pcsxr.git` pinned at commit `62467b86` (`GPL-3.0-or-later`, verified in upstream `COPYING`). Integration code is `MIT`. Compressed `.pbp`/`.cbn` disc images use vendored `miniz` (`tinfl` inflate only, `MIT`). No licensing restrictions prevent modification or binary redistribution under GPL-3.0-or-later.
- **Single-threaded deterministic execution**:
  - CPU uses the pure-C R3000A interpreter (`-DNOPSXREC`), eliminating host-CPU JIT differences and working identically on `x86_64` and `aarch64`.
  - P.E.Op.S. Soft GPU (`dfxvideo`) renders directly into the 1 MiB PS1 VRAM array (`psxVuw`) with no GPU driver, X11, GTK, or wall-clock frame limiter.
  - P.E.Op.S. SPU (`dfsound`) runs synchronously via `SPUasync` (`iUseTimer = 2`, no worker thread, no `gettimeofday`, no 25 ms host latency buffer), flushing 44,100 Hz stereo PCM directly into an `ECL_INVISIBLE` output buffer every frame.
  - CD lid open/close timing uses virtual state (`cdOpenCaseTime < 0`) instead of `time(NULL)`.
  - Memory cards (`Mcd1Data`, `Mcd2Data`) are initialized and held purely in guest RAM, never written to host paths.
- **Memory layout**: `memoryLayoutMiB: [64, 4, 16, 4, 128]`. Moving PCSX-Reloaded's unused PGXP shadow array (`Mem[3 * 2048 * 1024 / 4]`, 42 MiB) to lazy allocation when `Config.PGXP_Mode != 0` reduced `.bss` from 45.2 MiB to 1.2 MiB (`0x136900` bytes), keeping savestates compact and fast. Output-only buffers (`g_videoOut`, `g_soundBuffer`, and ready-made window buffers) live in `.invis` (`ECL_INVISIBLE`), so drawing vs skipping frames in Turbo mode leaves visible savestate memory byte-identical.
- **Exact video/audio timing**:
  - `psxcounters.c` fires VBlank every `rcnts[3].target * HSyncTotal` CPU cycles at `PSXCLK = 33,868,800 Hz`:
    - NTSC: `2146 * 263 = 564,398` cycles/frame (`33868800 / 564398` = 60.0087 Hz).
    - PAL: `2164 * 313 = 677,332` cycles/frame (`33868800 / 677332` = 50.0032 Hz).
  - `dfsound/spu.c` steps `MAINThread` every `7680` CPU cycles (10 stereo samples at 44,100 Hz), yielding ~734.9 samples/frame NTSC and ~881.9 samples/frame PAL (88,170 stereo frames over 120 NTSC frames).
- **What the user brings**: a 512 KiB PlayStation BIOS file (optional if **BIOS Mode** is set to **Built-in HLE**) and a PlayStation disc image (`.cue`/`.bin`, `.iso`, `.img`, `.mdf`, `.toc`, `.cbn`, `.pbp`) or `.exe`/`.psexe`.

## 2. Upstream patches

All changes to `extern/pcsxr` are kept in `patches/` and applied by `waterbox/apply-patches.sh`:

1. `patches/0001-libpcsxcore-determinism-and-hooks.patch`:
   - Replaces `(s64)time(NULL)` in `plugins.c` `CDR__getStatus` with virtual lid state (`cdOpenCaseTime < 0`) and supports static plugins (`PCSXR_STATIC_PLUGINS`).
   - Fixes an upstream `parsecue` bug in `cdriso.c` where `cdHandle` opened an empty `filepath` string instead of `tmpb`, guards `parsetoc` against null dereference, supports case-insensitive `.cue` detection, and notifies CD drive activity (`pcsxr_notify_drive_activity()`).
   - Supports direct BIOS path loading and fast-path read/write memory watch hooks in `psxmem.c`, plus exec watch hook in `psxinterpreter.c`.
   - Makes `sio.c` memory cards RAM-only (`pcsxr_format_mcd`, no host file writes).
   - Lazily allocates PGXP `Mem` in `pgxp_mem.c` only when `Config.PGXP_Mode != 0` (cuts `.bss` by 42 MiB).
   - Replaces `exit(1)` with `return -1` in `misc.c` `SysInit`, removes `__DATE__` from `r3000a.c`, and adds an execution cap in `psxExecuteBios()`.
2. `patches/0002-dfxvideo-headless.patch`:
   - Compiles P.E.Op.S. Soft GPU (`dfxvideo`) without X11, GTK, `sys/time.h`, `getenv("HOME")`, or `time()` under `PCSXR_HEADLESS`.
3. `patches/0003-dfsound-headless.patch`:
   - Compiles P.E.Op.S. SPU (`dfsound`) without `pthread`, `gettimeofday`, or GTK config dialogs under `PCSXR_HEADLESS`, forcing synchronous `iUseTimer = 2` and immediate sample flushing per `MAINThread` call.
4. `patches/0004-sio-memcard-swap.patch`:
   - Exposes in-memory Memory Card presence control and drive-activity callbacks for live memory card eject, reinsert, and swap (`chimera#886`).
5. `patches/0005-cdrom-and-cue-boot-fixes.patch` (2026-12-29, `chimera#889`):
   - Fixes `CdlID` (`0x1A`) to return `Result[2] = 0x20` (CD-ROM XA disc type), real Sony region strings (`SCEI`/`SCEA`/`SCEE`) matching the disc instead of `"PCSX"`, and `DiskError` (`INT5`) when the ID error bit is set; fixes `CdlTest` `0x22`/`0x23`/`0x24` to copy the full response bytes (`"for Japan"` / `"for U/C"` / `"for Europe"` and all 8 bytes of `Test23`).
   - Fixes `cdriso.c` `ISOopen()` to reset `isMode1ISO`, populate default Track 1 (`DATA`) for metadata-less images (`.bin`, `.iso`, `.img`, `.pbp`, `.cbn`, `.ecm`) so `CdlID` no longer reports a missing disc, and fail cleanly when a `.cue`'s referenced track file cannot be opened.
   - Hardens `parsecue()` to accept tabs, CRLF, UTF-8 BOM, longer paths, and case-insensitive `.cue` keywords, trims trailing spaces/tabs in `SYSTEM.CNF` parsing (`misc.c`), and raises `psxExecuteBios()`'s block cap to `20000000` for compressed retail BIOSes.
   - Defaults `fast_boot` to `true` (`Config.SlowBoot = FALSE`), matching upstream PCSX-Reloaded and PCSX-ReARMed so cross-region discs (such as USA games on a Japanese BIOS) boot directly instead of hitting BIOS shell region locks.

## 3. Verification log (2026-12-26)

- **Package size**: `pcsxr.chimeraCore` = 433 KiB compressed (`core.wbx` `.bss` = 1.2 MiB).
- **Sandbox check**: `wbx-tp-rewrite.py` + `check-wbx.sh` clean (`no TLS symbols, no %fs accesses, nothing below rsp`).
- **Contract tests (`test-packages`)**: 28 PASS, 0 failed.
- **Translation coverage (`check-core-texts.py`)**: 68 keys across all 26 Chimera languages, every key used and translated.
- **Core test script (`waterbox/run-gate.sh`, Linux `x86_64`)**: 15 ok, 1 skipped, 0 failed:
  - `exe:equivalence`, `exe:turbo`, `exe:savestate`, `exe:executed` (`lagFrames=1`, `audioSamples=88170`), `exe:input`, `exe:session`, `exe:virtual-time` (300 ms stall), `disc:cue-hle`, `disc:real-bios` (slow vs `fast_boot`), `disc:bios-errors`, `disc:pal-auto`, `savedata:export`, `savedata:seeded`, `settings:region`, `settings:peripherals`.
  - Deliberate fault tests verified that `exe:input`, `exe:equivalence`, `exe:session`, `settings:region`, `settings:peripherals`, and `exe:frontend` fail when broken.
- **Frontend test script (`waterbox/tests/run-frontend.sh`, headless Chimera Linux `x86_64`)**: 8 ok, 0 failed:
  - `exe:frontend` (120 frames, Main RAM + SPU RAM byte-identical to native, `lag=1`), `disc:cue-frontend` (60 frames of multi-file `.bin`/`.cue` + Real BIOS through Chimera's firmware channel), `turbo-states` (frames 40, 80, 120 byte-identical drawn vs undrawn), `settings:region`, `callbacks:memory` (Main RAM write and exec callbacks fired), `keybinds` (38 digital + 8 analog bindings adopted), `contract:package`, `contract:texts`.
- **Clean environment packaging**: `env HOME=/tmp/empty ./waterbox/build-package.sh` succeeded cleanly with deterministic zip SHA-1 and zero hardcoded user paths.

## 4. Not yet proved locally

- Commercial PlayStation game discs and a real Sony BIOS dump were not available on the build host (`commercial:disc` skipped cleanly; the script runs it automatically when `CHIMERA_PS1_BIOS` and `CHIMERA_PS1_DISC` are provided).
- The requester's *Yu-Gi-Oh! Forbidden Memories* mods were not tested.
- Windows and macOS host runs were not tested locally (Linux `x86_64` and `aarch64` are verified by CI).
