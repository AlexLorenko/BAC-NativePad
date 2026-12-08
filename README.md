# NativePad

Native DualSense (PS5) and DualShock 4 (PS4) support for **Batman: Arkham City GOTY** on PC, over USB or Bluetooth, without DS4Windows, DSX or Steam Input. It also includes an optional installer that switches the on-screen prompts to black & white PlayStation icons.

Players: download the release from Nexus Mods and follow `HOW TO INSTALL.txt`.

## What's in the release, and where it comes from

| File | Source |
|---|---|
| `xinput1_3.dll` | built from `src/` with `build.ps1` (32-bit, reproducible) |
| `SDL3.dll` | unmodified official SDL 3.4.22 binary from `SDL3-devel-3.4.22-mingw.zip` ([libsdl-org/SDL releases](https://github.com/libsdl-org/SDL/releases)) |
| `Install PS Prompts.exe` | `prompts/ps_prompts.py` packed with PyInstaller by `prompts/build_exe.ps1` |
| `NativePad.ini`, `HOW TO INSTALL.txt` | in this repo |
| `SDL3-LICENSE.txt` | SDL's `LICENSE.txt` |

The release contains **no game files**. The prompt installer edits the player's own installed game packages and keeps a backup of every file it changes.

SHA-256 of the release files:

```
81bebd531c02f5a422a8d4fcddce68a0b1974c88cd0f05b2259447610b23bd29  xinput1_3.dll
7edca2cb5de04f788dff650791f28d2f47c3e9dd55a8eaf847254a0a3dbbb13c  SDL3.dll
96eba0d380f566b5a94ae541cc7dcf9a6f2f3a2d8db4f47f33008e688677bda1  Install PS Prompts.exe
```

## How it works

**Controller (`src/nativepad.cpp`).** The game loads `xinput1_3.dll` from its own folder before the system one. This replacement exports the same functions (ordinals set in `src/xinput1_3.def`, including #100 `XInputGetStateEx`). A worker thread uses SDL3's HIDAPI drivers to read PS4/PS5 controllers and presents them to the game as XInput pads. Rumble, lightbar and player LEDs are sent back through SDL. Every other call and any real Xbox controller are forwarded to Windows' `xinput1_3.dll` in `System32`. The mod makes no network connections and writes only `NativePad.log` next to itself.

**Prompts (`prompts/`).** The HUD and menu Scaleform movies inside the game's Unreal Engine 3 packages already contain both Xbox (`mXbox_*`) and PS3 (`mPS3_*`) button artwork. `patch.py` swaps the export names of each pair so the Xbox slots show the PlayStation art, and recolours the coloured PlayStation symbols to white. The movie is recompressed into its original space, and only the changed LZO blocks are rewritten, so the package layout and every offset stay the same. Each patched package is re-read and verified before it replaces the original. Modules:

- `upk.py`: UE3 package reader (including a pure-Python LZO1X decompressor)
- `swf.py`, `icons.py`: SWF/GFX tag and shape parsing
- `patch.py`: the patch itself
- `ps_prompts.py`: installer and restorer UI. Backups go to `<game>\PSPrompts_Backup`.

## Building

Requirements: Windows, PowerShell, [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw/releases) (built with `llvm-mingw-20261202-ucrt-x86_64`), [SDL 3.4.22 MinGW devel package](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22), Python 3.12.

**DLL:**

```powershell
.\build.ps1 -Toolchain C:\path\llvm-mingw-20261202-ucrt-x86_64 -Sdl C:\path\SDL3-3.4.22\i686-w64-mingw32
# -> build\xinput1_3.dll, build\SDL3.dll, build\padtest.exe
```

The build is reproducible (`--no-insert-timestamp`): with the same toolchain it gives the exact SHA-256 above. `padtest.exe` is a small console tool that loads the DLL and prints controller input, for testing without the game.

**Prompt installer:**

```powershell
.\prompts\build_exe.ps1
# -> prompts\dist\Install PS Prompts.exe   (PyInstaller 6.22.3)
```

PyInstaller output isn't byte-reproducible, so to check the exe without trusting it, run the script directly. It does the same thing:

```powershell
python prompts\ps_prompts.py "C:\path\to\Batman Arkham City GOTY"
```

## License

NativePad: MIT (see `LICENSE`). SDL3: zlib licence.
Batman: Arkham City and its artwork belong to Warner Bros. Games / Rocksteady Studios. This project is not affiliated with them.
