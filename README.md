# BoxedWine core for Chimera

A deterministic 32-bit x86 Linux / Wine emulator core for [Chimera](https://github.com/ToolAssisted-run/chimera), built on [BoxedWine](https://github.com/danoon2/Boxedwine) (GPL-2.0-or-later).

## What it runs

- 32-bit Windows software via Wine with a user-supplied TinyCore Linux + Wine root filesystem `.zip` (2D/GDI software rendering, plus software OpenGL via OSMesa when built with guest Mesa)
- Standalone 32-bit x86 Linux static ELF executables
- Fully in-memory writable overlay filesystem (`overlay.zip` import and export via Save Data), so savestates and rewind capture every file change without touching the host disk
- Deterministic single-threaded cooperative CPU interpreter, virtual clock (`rtc_start`), and deterministic `/dev/urandom`

## Installation

1. Download `boxedwine.chimeraCore` from the [Releases](https://github.com/ToolAssisted-run/chimera-core-boxedwine/releases) page.
2. Place `boxedwine.chimeraCore` into Chimera's `Cores` folder.
3. For Windows games, supply a BoxedWine TinyCore Linux + Wine root filesystem `.zip` (from the BoxedWine project) in the **TinyCore + Wine Root Filesystem** slot alongside your Windows game file (`.exe`, `.bat`, `.zip`, `.iso`, or `.cue`).

No TinyCore Linux image, Wine binaries, or Windows games are included in this repository or its releases.

## Building and testing

See [docs/BUILDING.md](docs/BUILDING.md) and [docs/PLAN.md](docs/PLAN.md).

## Licence

This repository and upstream [BoxedWine](https://github.com/danoon2/Boxedwine) are licensed under GPL-2.0-or-later (see [LICENSE](LICENSE)).
