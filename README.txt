NativePad - native DualSense and DualShock 4 support
====================================================

Play with a PS5 DualSense or PS4 DualShock 4 controller, over USB or Bluetooth,
without DS4Windows, DSX, Steam Input or any other controller emulator.

INSTALL
  Copy these three files into the game's Binaries\Win32 folder (next to BatmanAC.exe):
    xinput1_3.dll
    SDL3.dll
    NativePad.ini
  Connect your controller and start the game.

UNINSTALL
  Delete xinput1_3.dll, SDL3.dll, NativePad.ini (and NativePad.log) from Binaries\Win32.

BUTTONS
  Cross / Circle / Square / Triangle  = A / B / X / Y
  L1 / R1, L2 / R2, L3 / R3           = LB / RB, LT / RT, stick clicks
  Options                             = Start (pause menu)
  Create/Share or touchpad click      = Back (map)
  PS button                           = Guide

FEATURES
  - DualSense (PS5) and DualShock 4 (PS4), USB and Bluetooth, up to 4 controllers
  - Rumble (DualSense uses its haptic motors), adjustable strength
  - Lightbar colour and player LEDs
  - Xbox controllers keep working: they are passed to Windows' own XInput
  - Settings in NativePad.ini
  - Experimental borderless option (Borderless=1). Not recommended for Arkham City:
    use Fullscreen instead (with DXVK it behaves like borderless).

TROUBLESHOOTING
  - Close DS4Windows, DSX or similar tools before playing, otherwise the game may
    see the controller twice.
  - If the game is launched through Steam, turn off Steam Input for it
    (Properties > Controller > Disable Steam Input).
  - Check NativePad.log in Binaries\Win32: it lists the controllers that were found.

HOW IT WORKS
  The game asks xinput1_3.dll for controller input. This replacement reads
  PlayStation controllers directly through SDL3 (zlib licence, libsdl.org) and
  answers as if they were Xbox controllers. Everything else is forwarded to the
  real xinput1_3.dll in Windows.

BUILDING
  src\nativepad.cpp, src\xinput1_3.def, build.ps1 (LLVM-MinGW + SDL3 mingw devel package).
