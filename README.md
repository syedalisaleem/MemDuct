# MemDuct 2.2

Windows memory monitor / working-set trimmer with a compact dark GUI. Built with the MinGW-w64 (LLVM-MinGW) toolchain, static, no runtime dependencies.

## Download

**Download the ready-to-run packed exe from the [Releases page](https://github.com/syedalisaleem/MemDuct/releases).**

Grab `MemDuctPacked.exe` from the latest release. Only the app is distributed — no extra tooling.

## Build

Requires `clang++` (or `g++`) and `windres` in `PATH`.

```powershell
.\build.ps1
```

Produces `MemDuct.exe`. A packed build is attached to **Releases**; its stub is not part of this repository.

## Files

- `main.cpp` — compact UI, memory telemetry, trim/purge routines
- `obf.h`, `obf_key.h` — compile-time string obfuscation helper
- `memduct.ico`, `memduct.rc`, `memduct.manifest` — resources; manifest requests administrator elevation
- `build.ps1` — build script

## Notes

- The manifest requests elevation; a UAC prompt appears on launch.
