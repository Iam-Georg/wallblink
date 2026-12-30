# Builds build\Wallblink.exe (statically linked, needs no further DLLs).
# Requires llvm-mingw: https://github.com/mstorsjo/llvm-mingw/releases
param([string]$Toolchain = "$env:USERPROFILE\Tools\llvm-mingw", [string[]]$Define = @())
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    New-Item -ItemType Directory -Force build | Out-Null
    & "$Toolchain\bin\x86_64-w64-mingw32-windres.exe" -I res res\app.rc -O coff -o build\app.res.o
    if ($LASTEXITCODE) { throw 'windres' }
    $src = (Get-ChildItem src\*.cpp).FullName
    & "$Toolchain\bin\x86_64-w64-mingw32-clang++.exe" -std=c++20 -O2 -flto -Wall -Wextra -municode -mwindows -static -s `
        -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A00000B @Define $src build\app.res.o -o build\Wallblink.exe `
        -ld3d11 -ldcomp -ldxgi -ld2d1 -ldwrite -ldwmapi -lwindowscodecs -lole32 -loleaut32 -luuid -lshell32 -lshlwapi -ladvapi32 -lgdi32 -luser32 -lbcrypt
    if ($LASTEXITCODE) { throw 'clang++' }
    Get-Item build\Wallblink.exe | Select-Object FullName, Length
} finally { Pop-Location }