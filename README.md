# MemDuct

A small, open-source Windows memory monitor and working-set trimmer with a compact dark GUI.

MemDuct shows your real in-use memory, lets you reclaim RAM from idle processes and the standby list with one button, and stays out of the way. Written in C++ with the native Win32 API, statically linked, with no installer and no runtime dependencies.

## Download

**[Download MemDuct for Windows from the Releases page](https://github.com/syedalisaleem/MemDuct/releases/latest)**

Download `MemDuctPacked.exe` from the latest release and run it. That is the whole app in one file.

- Windows 10 or Windows 11 (64-bit)
- Administrator privileges (Windows will show a UAC prompt)
- No installer, no background service, no account, no network access

## What it does

- **Live memory readout** — shows current memory in use and total physical memory.
- **One-button optimize** — trims working sets of running processes, flushes cached file data, and purges the standby list to free memory.
- **Memory bar** — breaks down active and standby memory at a glance.
- **Simple status line** — reports when it is working and when it is done.
- **No clutter** — one readout, one button, one status line.

## Privacy

MemDuct is a local system utility. The released app:

- does **not** connect to the internet
- does **not** collect or send telemetry
- does **not** read, store, or transmit personal files or credentials
- only uses standard Windows memory-management APIs

Everything it does is visible in `main.cpp` in this repository.

## Build from source

Requires `clang++` (LLVM-MinGW or MinGW-w64) and `windres` in `PATH`.

```powershell
.\build.ps1
```

This produces `MemDuct.exe`. The packed single-file build is published on the Releases page. The packing stub is not part of this repository.

To run the unpacked build, launch `MemDuct.exe` as administrator.

## Project layout

| File | Purpose |
| --- | --- |
| `main.cpp` | Win32 GUI, memory telemetry, working-set trim and standby purge routines |
| `obf.h`, `obf_key.h` | Small helper header used to store internal window/class strings |
| `memduct.ico`, `memduct.rc`, `memduct.manifest` | Application icon, resources and manifest |
| `build.ps1` | Reproducible build script |

## How it works

MemDuct uses documented and standard Windows APIs:

- `GlobalMemoryStatusEx` and `GetPerformanceInfo` for memory figures
- `EnumProcesses`, `OpenProcess` and `EmptyWorkingSet` to trim process working sets
- `NtSetSystemInformation` with `SystemMemoryListInformation` to purge the standby list

Optimization requires administrator rights and enables `SeProfileSingleProcessPrivilege` and `SeIncreaseQuotaPrivilege` for the current process only.

## Notes

- The app is currently distributed as an unsigned executable. Windows SmartScreen may show a warning for unsigned apps; choose **More info → Run anyway**, or build it yourself from source.
- Trimming working sets can make other applications reload from disk on their next use. This is normal and expected behavior for a memory trimmer.
- No files or settings are modified by the app.

## License

MIT
