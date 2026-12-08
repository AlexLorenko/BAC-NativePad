// padtest - loads a built xinput1_3.dll and prints controller input for a few seconds.
// Usage: padtest.exe <path-to-xinput1_3.dll> [seconds] [rumble]
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

struct XPad   { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XState { DWORD dwPacketNumber; XPad Gamepad; };
struct XVib   { WORD l, r; };
struct XBatt  { BYTE type, level; };
typedef DWORD (WINAPI *GetState)(DWORD, XState*);
typedef DWORD (WINAPI *SetState)(DWORD, XVib*);
typedef DWORD (WINAPI *GetBatt)(DWORD, BYTE, XBatt*);

static void Buttons(WORD w, char* out)
{
    static const struct { WORD bit; const char* name; } map[] = {
        {0x1000,"Cross"},{0x2000,"Circle"},{0x4000,"Square"},{0x8000,"Triangle"},{0x0100,"L1"},{0x0200,"R1"},
        {0x0020,"Share/Touchpad"},{0x0010,"Options"},{0x0040,"L3"},{0x0080,"R3"},{0x0400,"PS"},
        {0x0001,"Up"},{0x0002,"Down"},{0x0004,"Left"},{0x0008,"Right"} };
    out[0] = 0;
    for (auto& m : map) if (w & m.bit) { strcat(out, m.name); strcat(out, " "); }
    if (!out[0]) strcpy(out, "-");
}

int main(int argc, char** argv)
{
    if (argc < 2) { printf("usage: padtest <xinput1_3.dll> [seconds] [rumble]\n"); return 2; }
    int seconds = argc > 2 ? atoi(argv[2]) : 10;
    bool rumble = argc > 3 && !strcmp(argv[3], "rumble");
    HMODULE m = LoadLibraryA(argv[1]);
    if (!m) { printf("LoadLibrary failed: %lu\n", GetLastError()); return 1; }
    auto gs  = (GetState)GetProcAddress(m, "XInputGetState");
    auto gsx = (GetState)GetProcAddress(m, (LPCSTR)100);
    auto ss  = (SetState)GetProcAddress(m, "XInputSetState");
    auto gb  = (GetBatt)GetProcAddress(m, "XInputGetBatteryInformation");
    printf("exports: GetState=%s GetStateEx(#100)=%s SetState=%s Battery=%s\n", gs?"ok":"MISSING", gsx?"ok":"MISSING", ss?"ok":"MISSING", gb?"ok":"MISSING");
    if (!gsx) return 1;

    for (DWORD i = 0; i < 4; i++) {
        XState s{}; DWORD r = gsx(i, &s);
        XBatt b{}; if (gb && r == 0) gb(i, 0, &b);
        printf("slot %lu: %s", i, r == 0 ? "CONNECTED" : "not connected");
        if (r == 0) printf("  (battery type %d level %d)", b.type, b.level);
        printf("\n");
    }
    if (rumble && ss) {
        XVib v{ 40000, 40000 }; ss(0, &v); printf("rumble on (slot 0)\n"); Sleep(700);
        v = { 0, 0 }; ss(0, &v); printf("rumble off\n");
    }

    DWORD last[4] = {0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF};
    DWORD end = GetTickCount() + seconds * 1000;
    while ((int)(end - GetTickCount()) > 0) {
        for (DWORD i = 0; i < 4; i++) {
            XState s{};
            if (gsx(i, &s) != 0 || s.dwPacketNumber == last[i]) continue;
            last[i] = s.dwPacketNumber;
            char b[256]; Buttons(s.Gamepad.wButtons, b);
            printf("slot %lu pkt %-6lu LS(%6d,%6d) RS(%6d,%6d) L2 %3u R2 %3u  %s\n", i, s.dwPacketNumber,
                   s.Gamepad.sThumbLX, s.Gamepad.sThumbLY, s.Gamepad.sThumbRX, s.Gamepad.sThumbRY,
                   s.Gamepad.bLeftTrigger, s.Gamepad.bRightTrigger, b);
            fflush(stdout);
        }
        Sleep(30);
    }
    printf("done\n");
    return 0;
}
