param([string]$Out = "MemDuct.exe")
$ErrorActionPreference = "Stop"
$cxx = Get-Command clang++ -ErrorAction SilentlyContinue
if (-not $cxx) { $cxx = Get-Command g++ -ErrorAction SilentlyContinue }
if (-not $cxx) { throw "No clang++/g++ found (LLVM-MinGW or MinGW-w64 required)" }
$res = Get-Command windres -ErrorAction SilentlyContinue
if (-not $res) { throw "windres not found" }

& windres memduct.rc -O coff -o memduct_res.o
if ($LASTEXITCODE -ne 0) { throw "windres failed" }
& $cxx.Source -O2 -std=c++17 -mwindows -static -I. main.cpp memduct_res.o `
    -o $Out -lgdi32 -ladvapi32 -luser32 -lcomctl32 -lpsapi
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "built $Out"
