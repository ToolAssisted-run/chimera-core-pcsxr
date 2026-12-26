# chimera-core-pcsxr

PlayStation (PS1) emulator core for [Chimera](https://github.com/ToolAssisted-run/chimera), built from [PCSX-Reloaded](https://github.com/loathingKernel/pcsxr) (`libpcsxcore`, P.E.Op.S. Soft GPU `dfxvideo`, and P.E.Op.S. SPU `dfsound`) running inside Chimera's deterministic miniBox sandbox.

## Installing

Download `pcsxr.chimeraCore` for your CPU architecture (`x86_64` or `aarch64`) from [Releases](https://github.com/ToolAssisted-run/chimera-core-pcsxr/releases) and place it in Chimera's `Cores` folder.

## What you need

- **PlayStation disc image or executable**: `.cue` (with its `.bin` tracks), `.bin`, `.iso`, `.img`, `.mdf`, `.toc`, `.cbn`, `.pbp`, or standalone `.exe`/`.psexe` files. Up to 8 discs can be attached to a project for multi-disc games.
- **PlayStation BIOS (recommended)**: a 512 KiB (524,288 bytes) PlayStation BIOS dump (such as `SCPH-1001`, `SCPH-5501`, `SCPH-5502`, or `SCPH-7001`), configured in Chimera's Firmware window. You can also switch the **BIOS Mode** setting to **Built-in HLE** to boot without a BIOS file, though a real BIOS gives better game compatibility.

## Features

- Deterministic pure-C R3000A interpreter (`NOPSXREC`), single-threaded synchronous P.E.Op.S. Soft GPU and P.E.Op.S. SPU (44,100 Hz stereo), with no host clocks, host threads, or network code.
- Digital and DualShock controller support on Ports 1 and 2, plus multi-disc tray open/close and disc switching.
- Two RAM-backed 128 KiB PlayStation Memory Cards (`memcard1.mcd`, `memcard2.mcd`) with Save Data export and project re-import.
- Memory domains (`Main RAM`, `GPU VRAM`, `SPU RAM`, `Scratchpad`, `BIOS ROM`, `Memory Card 1`, `Memory Card 2`), 38 R3000A CPU registers, and read/write/execute memory callbacks with value replacement.
- Built-in Chimera **Export Save Data** and **CPU Registers** windows.

## Building and testing

See [docs/BUILDING.md](docs/BUILDING.md) for prerequisites, build commands, and how to run the core and frontend test scripts. Design notes and test status are kept in [docs/PLAN.md](docs/PLAN.md).

## License

The Chimera integration files in this repository are under the MIT License ([LICENSE](LICENSE)). The built `pcsxr.chimeraCore` package combines:

- **PCSX-Reloaded** (`libpcsxcore`, `dfxvideo`, `dfsound`): GPL-3.0-or-later
- **chimera-core-pcsxr** integration: MIT
- **miniz** (`tinfl` inflate helper for `.pbp`/`.cbn` disc images): MIT

Because PCSX-Reloaded is licensed under GPL-3.0-or-later, redistribution of the built package follows the GNU General Public License version 3 or later. All license texts are bundled inside `pcsxr.chimeraCore`.
