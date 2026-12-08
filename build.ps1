# Builds NativePad (32-bit xinput1_3.dll) and the padtest tool with LLVM-MinGW.
# Usage: .\build.ps1 -Toolchain <llvm-mingw root> -Sdl <SDL3 i686-w64-mingw32 dir>
param(
    [Parameter(Mandatory)] [string]$Toolchain,
    [Parameter(Mandatory)] [string]$Sdl
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out  = Join-Path $root 'build'
New-Item -ItemType Directory -Force $out | Out-Null
$cxx = Join-Path $Toolchain 'bin\i686-w64-mingw32-clang++.exe'
$inc = Join-Path $Sdl 'include'
$lib = Join-Path $Sdl 'lib\libSDL3.dll.a'

& $cxx -std=c++17 -O2 -Wall -Wno-unknown-pragmas -shared -static -fno-exceptions -fno-rtti `
    -I $inc -o (Join-Path $out 'xinput1_3.dll') `
    (Join-Path $root 'src\nativepad.cpp') (Join-Path $root 'src\xinput1_3.def') $lib `
    '-Wl,--enable-stdcall-fixup' '-Wl,--no-insert-timestamp' -s
if ($LASTEXITCODE) { throw "DLL build failed" }

& $cxx -std=c++17 -O2 -static -o (Join-Path $out 'padtest.exe') (Join-Path $root 'src\padtest.cpp') -s
if ($LASTEXITCODE) { throw "padtest build failed" }

Copy-Item (Join-Path $Sdl 'bin\SDL3.dll') $out -Force
"Built: $out"
