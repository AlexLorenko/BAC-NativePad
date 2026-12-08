// NativePad - native DualSense / DualShock 4 support for XInput games.
//
// Built as a drop-in replacement for xinput1_3.dll. PlayStation controllers are
// read directly over USB or Bluetooth through SDL3's HIDAPI drivers and presented
// to the game as standard XInput gamepads. Any other XInput device (Xbox pads)
// is passed straight through to the real system xinput DLL.
//
// Slot layout: PlayStation pads take the first XInput slots, real XInput pads
// fill the slots after them.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <cstdarg>

// ---------------------------------------------------------------------------
// XInput types (declared here instead of including xinput.h, whose dllimport
// declarations would clash with the functions this DLL exports).
// ---------------------------------------------------------------------------
struct XPad   { WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY; };
struct XState { DWORD dwPacketNumber; XPad Gamepad; };
struct XVib   { WORD wLeftMotorSpeed, wRightMotorSpeed; };
struct XCaps  { BYTE Type, SubType; WORD Flags; XPad Gamepad; XVib Vibration; };
struct XBatt  { BYTE BatteryType, BatteryLevel; };
struct XKey   { WORD VirtualKey; WCHAR Unicode; WORD Flags; BYTE UserIndex, HidCode; };

enum : WORD {
    XB_DPAD_UP = 0x0001, XB_DPAD_DOWN = 0x0002, XB_DPAD_LEFT = 0x0004, XB_DPAD_RIGHT = 0x0008,
    XB_START = 0x0010, XB_BACK = 0x0020, XB_LTHUMB = 0x0040, XB_RTHUMB = 0x0080,
    XB_LB = 0x0100, XB_RB = 0x0200, XB_GUIDE = 0x0400,
    XB_A = 0x1000, XB_B = 0x2000, XB_X = 0x4000, XB_Y = 0x8000,
};
constexpr DWORD XUSER_MAX = 4;
constexpr DWORD ERR_EMPTY = 4306; // ERROR_EMPTY

typedef DWORD (WINAPI *PFN_GetState)(DWORD, XState*);
typedef DWORD (WINAPI *PFN_SetState)(DWORD, XVib*);
typedef DWORD (WINAPI *PFN_GetCaps)(DWORD, DWORD, XCaps*);
typedef void  (WINAPI *PFN_Enable)(BOOL);
typedef DWORD (WINAPI *PFN_GetGuids)(DWORD, GUID*, GUID*);
typedef DWORD (WINAPI *PFN_GetBatt)(DWORD, BYTE, XBatt*);
typedef DWORD (WINAPI *PFN_GetKey)(DWORD, DWORD, XKey*);

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HMODULE g_self;
static wchar_t g_dir[MAX_PATH];

static struct {
    HMODULE      mod;
    PFN_GetState GetState, GetStateEx;
    PFN_SetState SetState;
    PFN_GetCaps  GetCaps;
    PFN_Enable   Enable;
    PFN_GetGuids GetGuids;
    PFN_GetBatt  GetBatt;
    PFN_GetKey   GetKey;
} real;

static struct {
    bool enabled = true;
    int  ledR = 0, ledG = 30, ledB = 90;
    bool playerLed = true;
    bool touchpadAsBack = true;
    int  rumblePercent = 100;
    bool log = true;
} cfg;

struct Slot {
    XPad  pad;          // includes XB_GUIDE; stripped for plain XInputGetState
    DWORD packet;
    BYTE  battType, battLevel;
};

static CRITICAL_SECTION g_lock;
static Slot   g_slots[XUSER_MAX];
static int    g_count;                     // connected PlayStation pads (compacted, slots 0..g_count-1)
static XVib   g_rumble[XUSER_MAX];
static bool   g_rumbleDirty[XUSER_MAX];
static volatile LONG g_xinputEnabled = 1;

static INIT_ONCE g_initOnce = INIT_ONCE_STATIC_INIT;
static HANDLE    g_readyEvent;
static FILE*     g_log;

// ---------------------------------------------------------------------------
// Logging / config
// ---------------------------------------------------------------------------
static void Log(const char* fmt, ...)
{
    if (!g_log) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fputc('\n', g_log); fflush(g_log);
}

static int IniInt(const wchar_t* ini, const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"NativePad", key, def, ini);
}

static void LoadConfig()
{
    wchar_t ini[MAX_PATH];
    swprintf(ini, MAX_PATH, L"%ls\\NativePad.ini", g_dir);
    cfg.enabled        = IniInt(ini, L"Enabled", 1) != 0;
    cfg.ledR           = IniInt(ini, L"LightbarR", cfg.ledR);
    cfg.ledG           = IniInt(ini, L"LightbarG", cfg.ledG);
    cfg.ledB           = IniInt(ini, L"LightbarB", cfg.ledB);
    cfg.playerLed      = IniInt(ini, L"PlayerLED", 1) != 0;
    cfg.touchpadAsBack = IniInt(ini, L"TouchpadAsBack", 1) != 0;
    cfg.rumblePercent  = IniInt(ini, L"RumbleStrength", 100);
    cfg.log            = IniInt(ini, L"Log", 1) != 0;
    if (cfg.rumblePercent < 0) cfg.rumblePercent = 0;
    if (cfg.rumblePercent > 100) cfg.rumblePercent = 100;

    if (cfg.log) {
        wchar_t path[MAX_PATH];
        swprintf(path, MAX_PATH, L"%ls\\NativePad.log", g_dir);
        g_log = _wfopen(path, L"w");
    }
}

// ---------------------------------------------------------------------------
// Real xinput
// ---------------------------------------------------------------------------
static void LoadRealXInput()
{
    const wchar_t* names[] = { L"xinput1_3.dll", L"xinput1_4.dll", L"xinput9_1_0.dll" };
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    for (const wchar_t* name : names) {
        wchar_t path[MAX_PATH];
        swprintf(path, MAX_PATH, L"%ls\\%ls", sys, name);
        HMODULE m = LoadLibraryW(path);
        if (!m) continue;
        if (m == g_self) { FreeLibrary(m); continue; }
        real.mod = m;
        real.GetState   = (PFN_GetState)GetProcAddress(m, "XInputGetState");
        real.GetStateEx = (PFN_GetState)GetProcAddress(m, (LPCSTR)(ULONG_PTR)100);
        real.SetState   = (PFN_SetState)GetProcAddress(m, "XInputSetState");
        real.GetCaps    = (PFN_GetCaps)GetProcAddress(m, "XInputGetCapabilities");
        real.Enable     = (PFN_Enable)GetProcAddress(m, "XInputEnable");
        real.GetGuids   = (PFN_GetGuids)GetProcAddress(m, "XInputGetDSoundAudioDeviceGuids");
        real.GetBatt    = (PFN_GetBatt)GetProcAddress(m, "XInputGetBatteryInformation");
        real.GetKey     = (PFN_GetKey)GetProcAddress(m, "XInputGetKeystroke");
        char narrow[MAX_PATH]; WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, MAX_PATH, nullptr, nullptr);
        Log("Real XInput: %s", narrow);
        return;
    }
    Log("Real XInput: none found (Xbox controllers will not be passed through)");
}

// ---------------------------------------------------------------------------
// SDL worker thread
// ---------------------------------------------------------------------------
static SHORT InvertY(Sint16 v) { int r = -(int)v; if (r > 32767) r = 32767; return (SHORT)r; }
static BYTE  Trigger(Sint16 v) { int r = ((int)v * 255 + 16383) / 32767; if (r < 0) r = 0; if (r > 255) r = 255; return (BYTE)r; }

static void ReadPad(SDL_Gamepad* gp, Slot& s)
{
    auto btn = [gp](SDL_GamepadButton b) { return SDL_GetGamepadButton(gp, b); };
    WORD w = 0;
    if (btn(SDL_GAMEPAD_BUTTON_SOUTH))          w |= XB_A;
    if (btn(SDL_GAMEPAD_BUTTON_EAST))           w |= XB_B;
    if (btn(SDL_GAMEPAD_BUTTON_WEST))           w |= XB_X;
    if (btn(SDL_GAMEPAD_BUTTON_NORTH))          w |= XB_Y;
    if (btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))  w |= XB_LB;
    if (btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) w |= XB_RB;
    if (btn(SDL_GAMEPAD_BUTTON_BACK))           w |= XB_BACK;
    if (btn(SDL_GAMEPAD_BUTTON_START))          w |= XB_START;
    if (btn(SDL_GAMEPAD_BUTTON_LEFT_STICK))     w |= XB_LTHUMB;
    if (btn(SDL_GAMEPAD_BUTTON_RIGHT_STICK))    w |= XB_RTHUMB;
    if (btn(SDL_GAMEPAD_BUTTON_DPAD_UP))        w |= XB_DPAD_UP;
    if (btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN))      w |= XB_DPAD_DOWN;
    if (btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT))      w |= XB_DPAD_LEFT;
    if (btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT))     w |= XB_DPAD_RIGHT;
    if (btn(SDL_GAMEPAD_BUTTON_GUIDE))          w |= XB_GUIDE;
    if (cfg.touchpadAsBack && btn(SDL_GAMEPAD_BUTTON_TOUCHPAD)) w |= XB_BACK;

    XPad p;
    p.wButtons      = w;
    p.bLeftTrigger  = Trigger(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    p.bRightTrigger = Trigger(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    p.sThumbLX      = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX);
    p.sThumbLY      = InvertY(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTY));
    p.sThumbRX      = SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTX);
    p.sThumbRY      = InvertY(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTY));

    if (memcmp(&p, &s.pad, sizeof p) != 0) { s.pad = p; s.packet++; }

    int pct = -1;
    SDL_PowerState ps = SDL_GetGamepadPowerInfo(gp, &pct);
    if (ps == SDL_POWERSTATE_ON_BATTERY) {
        s.battType  = 3; // BATTERY_TYPE_NIMH
        s.battLevel = pct < 0 ? 2 : pct <= 10 ? 0 : pct < 40 ? 1 : pct < 70 ? 2 : 3;
    } else {
        s.battType  = 1; // BATTERY_TYPE_WIRED
        s.battLevel = 3;
    }
}

static const char* TypeName(SDL_GamepadType t)
{
    return t == SDL_GAMEPAD_TYPE_PS5 ? "DualSense" : t == SDL_GAMEPAD_TYPE_PS4 ? "DualShock 4" : "other";
}

static DWORD WINAPI Worker(LPVOID)
{
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    // Only SDL's HIDAPI PlayStation drivers. In particular SDL's own XInput backend
    // must stay off: it would load xinput1_3.dll, which is this DLL.
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED, cfg.playerLed ? "1" : "0");
    const char* off[] = {
        SDL_HINT_JOYSTICK_HIDAPI_XBOX, SDL_HINT_JOYSTICK_HIDAPI_XBOX_360, SDL_HINT_JOYSTICK_HIDAPI_XBOX_360_WIRELESS,
        SDL_HINT_JOYSTICK_HIDAPI_XBOX_ONE, SDL_HINT_JOYSTICK_HIDAPI_GIP, SDL_HINT_JOYSTICK_HIDAPI_SWITCH,
        SDL_HINT_JOYSTICK_HIDAPI_SWITCH2, SDL_HINT_JOYSTICK_HIDAPI_JOY_CONS, SDL_HINT_JOYSTICK_HIDAPI_GAMECUBE,
        SDL_HINT_JOYSTICK_HIDAPI_LUNA, SDL_HINT_JOYSTICK_HIDAPI_STADIA, SDL_HINT_JOYSTICK_HIDAPI_STEAM,
        SDL_HINT_JOYSTICK_HIDAPI_STEAMDECK, SDL_HINT_JOYSTICK_HIDAPI_STEAM_HORI, SDL_HINT_JOYSTICK_HIDAPI_SHIELD,
        SDL_HINT_JOYSTICK_HIDAPI_WII, SDL_HINT_JOYSTICK_HIDAPI_PS3, SDL_HINT_JOYSTICK_HIDAPI_8BITDO,
        SDL_HINT_JOYSTICK_HIDAPI_FLYDIGI, SDL_HINT_JOYSTICK_HIDAPI_SINPUT, SDL_HINT_JOYSTICK_HIDAPI_ZUIKI,
        SDL_HINT_JOYSTICK_HIDAPI_LG4FF, SDL_HINT_JOYSTICK_HIDAPI_NINTENDO_CLASSIC,
    };
    for (const char* h : off) SDL_SetHint(h, "0");

    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        Log("SDL_Init failed: %s", SDL_GetError());
        SetEvent(g_readyEvent);
        return 0;
    }
    Log("SDL %d.%d.%d initialised", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION);

    SDL_Gamepad* pads[XUSER_MAX] = {};
    Slot  local[XUSER_MAX] = {};
    XVib  applied[XUSER_MAX] = {};
    Uint64 lastRumble[XUSER_MAX] = {};
    int   n = 0;
    Uint64 lastScan = 0;
    bool  firstScanDone = false;

    for (;;) {
        SDL_PumpEvents();                                  // updates devices + gamepad state
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);  // nobody reads the queue
        Uint64 now = SDL_GetTicks();

        // Drop disconnected pads, keeping the rest compacted in connection order.
        for (int i = 0; i < n; ) {
            if (SDL_GamepadConnected(pads[i])) { i++; continue; }
            Log("Slot %d: controller disconnected", i);
            SDL_CloseGamepad(pads[i]);
            for (int j = i; j < n - 1; j++) { pads[j] = pads[j + 1]; local[j] = local[j + 1]; applied[j] = applied[j + 1]; lastRumble[j] = lastRumble[j + 1]; }
            n--;
            pads[n] = nullptr; local[n] = Slot{}; applied[n] = XVib{}; lastRumble[n] = 0;
            EnterCriticalSection(&g_lock);
            for (int j = i; j < (int)XUSER_MAX - 1; j++) { g_rumble[j] = g_rumble[j + 1]; g_rumbleDirty[j] = true; }
            g_rumble[XUSER_MAX - 1] = XVib{};
            LeaveCriticalSection(&g_lock);
        }

        // Look for new PlayStation pads.
        if (!firstScanDone || now - lastScan >= 250) {
            lastScan = now;
            int cnt = 0;
            SDL_JoystickID* ids = SDL_GetGamepads(&cnt);
            for (int k = 0; ids && k < cnt && n < (int)XUSER_MAX; k++) {
                bool open = false;
                for (int i = 0; i < n; i++) if (SDL_GetGamepadID(pads[i]) == ids[k]) open = true;
                if (open) continue;
                SDL_GamepadType t = SDL_GetGamepadTypeForID(ids[k]);
                if (t != SDL_GAMEPAD_TYPE_PS4 && t != SDL_GAMEPAD_TYPE_PS5) continue;
                SDL_Gamepad* gp = SDL_OpenGamepad(ids[k]);
                if (!gp) { Log("Open failed: %s", SDL_GetError()); continue; }
                SDL_SetGamepadLED(gp, (Uint8)cfg.ledR, (Uint8)cfg.ledG, (Uint8)cfg.ledB);
                SDL_SetGamepadPlayerIndex(gp, n);
                const char* conn = SDL_GetGamepadConnectionState(gp) == SDL_JOYSTICK_CONNECTION_WIRELESS ? "Bluetooth" : "USB";
                Log("Slot %d: %s connected via %s (%s)", n, TypeName(t), conn, SDL_GetGamepadName(gp));
                pads[n] = gp; local[n] = Slot{}; applied[n] = XVib{}; lastRumble[n] = 0;
                n++;
            }
            SDL_free(ids);
        }

        for (int i = 0; i < n; i++) ReadPad(pads[i], local[i]);

        XVib want[XUSER_MAX]; bool dirty[XUSER_MAX];
        EnterCriticalSection(&g_lock);
        for (int i = 0; i < (int)XUSER_MAX; i++) {
            if (i < n) g_slots[i] = local[i];
            want[i] = g_rumble[i]; dirty[i] = g_rumbleDirty[i]; g_rumbleDirty[i] = false;
        }
        g_count = n;
        LeaveCriticalSection(&g_lock);

        // Rumble: XInput motors stay on until changed; SDL rumble needs a duration,
        // so active rumble is re-sent before it expires.
        bool on = g_xinputEnabled != 0;
        for (int i = 0; i < n; i++) {
            XVib v = on ? want[i] : XVib{};
            bool active = v.wLeftMotorSpeed || v.wRightMotorSpeed;
            bool changed = dirty[i] || v.wLeftMotorSpeed != applied[i].wLeftMotorSpeed || v.wRightMotorSpeed != applied[i].wRightMotorSpeed;
            if (changed || (active && now - lastRumble[i] >= 1000)) {
                Uint16 lo = (Uint16)(v.wLeftMotorSpeed  * cfg.rumblePercent / 100);
                Uint16 hi = (Uint16)(v.wRightMotorSpeed * cfg.rumblePercent / 100);
                SDL_RumbleGamepad(pads[i], lo, hi, active ? 2000 : 0);
                applied[i] = v; lastRumble[i] = now;
            }
        }

        if (!firstScanDone) { firstScanDone = true; SetEvent(g_readyEvent); }
        SDL_DelayNS(1000000); // ~1 kHz polling
    }
}

static BOOL CALLBACK InitOnce(PINIT_ONCE, PVOID, PVOID*)
{
    LoadConfig();
    Log("NativePad starting (Enabled=%d)", cfg.enabled ? 1 : 0);
    LoadRealXInput();
    if (cfg.enabled) {
        g_readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE th = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (th) {
            CloseHandle(th);
            // Give the first device scan a moment so a pad that is already
            // plugged in is visible on the game's very first poll.
            WaitForSingleObject(g_readyEvent, 1500);
        } else {
            Log("CreateThread failed (%lu)", GetLastError());
        }
    }
    return TRUE;
}

static inline void EnsureInit() { InitOnceExecuteOnce(&g_initOnce, InitOnce, nullptr, nullptr); }

// Returns true and fills *out if user index maps to a PlayStation pad.
// Otherwise sets *realIndex to the index to query on the real xinput DLL.
static bool LookupSlot(DWORD idx, Slot* out, DWORD* realIndex)
{
    EnterCriticalSection(&g_lock);
    int n = g_count;
    bool mine = (int)idx < n;
    if (mine && out) *out = g_slots[idx];
    LeaveCriticalSection(&g_lock);
    if (!mine && realIndex) *realIndex = idx - (DWORD)n;
    return mine;
}

// ---------------------------------------------------------------------------
// Exports
// ---------------------------------------------------------------------------
static DWORD GetStateCommon(DWORD idx, XState* st, bool ex)
{
    EnsureInit();
    if (idx >= XUSER_MAX || !st) return ERROR_BAD_ARGUMENTS;
    Slot s; DWORD ri;
    if (LookupSlot(idx, &s, &ri)) {
        st->dwPacketNumber = s.packet;
        st->Gamepad = s.pad;
        if (!ex) st->Gamepad.wButtons &= ~XB_GUIDE;
        if (!g_xinputEnabled) { st->Gamepad = XPad{}; }
        return ERROR_SUCCESS;
    }
    PFN_GetState fn = (ex && real.GetStateEx) ? real.GetStateEx : real.GetState;
    if (!fn) return ERROR_DEVICE_NOT_CONNECTED;
    return fn(ri, st);
}

extern "C" {

DWORD WINAPI XInputGetState(DWORD idx, XState* st)   { return GetStateCommon(idx, st, false); }
DWORD WINAPI XInputGetStateEx(DWORD idx, XState* st)                        { return GetStateCommon(idx, st, true); }

DWORD WINAPI XInputSetState(DWORD idx, XVib* vib)
{
    EnsureInit();
    if (idx >= XUSER_MAX || !vib) return ERROR_BAD_ARGUMENTS;
    DWORD ri;
    EnterCriticalSection(&g_lock);
    bool mine = (int)idx < g_count;
    if (mine) { g_rumble[idx] = *vib; g_rumbleDirty[idx] = true; }
    LeaveCriticalSection(&g_lock);
    if (mine) return ERROR_SUCCESS;
    LookupSlot(idx, nullptr, &ri);
    return real.SetState ? real.SetState(ri, vib) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetCapabilities(DWORD idx, DWORD flags, XCaps* caps)
{
    EnsureInit();
    if (idx >= XUSER_MAX || !caps) return ERROR_BAD_ARGUMENTS;
    DWORD ri;
    if (LookupSlot(idx, nullptr, &ri)) {
        memset(caps, 0, sizeof *caps);
        caps->Type = 1;     // XINPUT_DEVTYPE_GAMEPAD
        caps->SubType = 1;  // XINPUT_DEVSUBTYPE_GAMEPAD
        caps->Gamepad.wButtons = 0xF3FF;
        caps->Gamepad.bLeftTrigger = caps->Gamepad.bRightTrigger = 0xFF;
        caps->Gamepad.sThumbLX = caps->Gamepad.sThumbLY = (SHORT)0xFFC0;
        caps->Gamepad.sThumbRX = caps->Gamepad.sThumbRY = (SHORT)0xFFC0;
        caps->Vibration.wLeftMotorSpeed = caps->Vibration.wRightMotorSpeed = 0xFFFF;
        return ERROR_SUCCESS;
    }
    return real.GetCaps ? real.GetCaps(ri, flags, caps) : ERROR_DEVICE_NOT_CONNECTED;
}

void WINAPI XInputEnable(BOOL enable)
{
    EnsureInit();
    InterlockedExchange(&g_xinputEnabled, enable ? 1 : 0);
    EnterCriticalSection(&g_lock);
    for (DWORD i = 0; i < XUSER_MAX; i++) g_rumbleDirty[i] = true;
    LeaveCriticalSection(&g_lock);
    if (real.Enable) real.Enable(enable);
}

DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD idx, GUID* render, GUID* capture)
{
    EnsureInit();
    if (idx >= XUSER_MAX) return ERROR_BAD_ARGUMENTS;
    DWORD ri;
    if (LookupSlot(idx, nullptr, &ri)) {
        if (render)  memset(render, 0, sizeof *render);
        if (capture) memset(capture, 0, sizeof *capture);
        return ERROR_SUCCESS;
    }
    return real.GetGuids ? real.GetGuids(ri, render, capture) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetBatteryInformation(DWORD idx, BYTE devType, XBatt* batt)
{
    EnsureInit();
    if (idx >= XUSER_MAX || !batt) return ERROR_BAD_ARGUMENTS;
    Slot s; DWORD ri;
    if (LookupSlot(idx, &s, &ri)) {
        if (devType == 0) { batt->BatteryType = s.battType; batt->BatteryLevel = s.battLevel; }
        else              { batt->BatteryType = 0; batt->BatteryLevel = 0; } // no headset
        return ERROR_SUCCESS;
    }
    return real.GetBatt ? real.GetBatt(ri, devType, batt) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetKeystroke(DWORD idx, DWORD reserved, XKey* key)
{
    EnsureInit();
    if (idx == 0xFF) return real.GetKey ? real.GetKey(idx, reserved, key) : ERR_EMPTY; // XUSER_INDEX_ANY
    if (idx >= XUSER_MAX) return ERROR_BAD_ARGUMENTS;
    DWORD ri;
    if (LookupSlot(idx, nullptr, &ri)) return ERR_EMPTY;
    return real.GetKey ? real.GetKey(ri, reserved, key) : ERROR_DEVICE_NOT_CONNECTED;
}

} // extern "C"

// ---------------------------------------------------------------------------
// Optional borderless window (Borderless=1 in NativePad.ini). Many older games
// have no borderless mode: run them windowed and this strips the title bar and
// frame from the game's main window and fits it to its monitor.
// ---------------------------------------------------------------------------
struct FindCtx { DWORD pid; HWND best; LONG bestArea; };

static BOOL CALLBACK FindGameWindow(HWND h, LPARAM lp)
{
    FindCtx* c = (FindCtx*)lp;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != c->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    wchar_t cls[64]; GetClassNameW(h, cls, 64);
    if (!wcscmp(cls, L"#32770")) return TRUE;                 // message boxes / dialogs
    RECT r; GetClientRect(h, &r);
    LONG w = r.right - r.left, hgt = r.bottom - r.top;
    if (w < 640 || hgt < 480) return TRUE;                    // splash screens, small windows
    if (w * hgt > c->bestArea) { c->bestArea = w * hgt; c->best = h; }
    return TRUE;
}

// The game re-applies its own window style and size whenever it resizes its
// viewport, and DXVK subclasses/restores the window procedure when it rebuilds
// its swapchain, so neither fixing the window afterwards nor subclassing it holds.
// A WH_CALLWNDPROC hook on the window's thread sees WM_STYLECHANGING and
// WM_WINDOWPOSCHANGING before the window procedure and corrects them in place;
// nothing else can unhook it. A watchdog re-applies the state if anything slips.
static const LONG kFrame   = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
static const LONG kExFrame = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE;
static volatile HWND g_gameWnd;
static HHOOK g_wndHook;

static RECT MonitorRect(HWND h)
{
    MONITORINFO mi{ sizeof mi };
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi.rcMonitor;
}

static LRESULT CALLBACK CallWndHook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        CWPSTRUCT* c = (CWPSTRUCT*)lp;
        if (c->hwnd == g_gameWnd) {
            if (c->message == WM_STYLECHANGING) {
                STYLESTRUCT* s = (STYLESTRUCT*)c->lParam;
                if (c->wParam == (WPARAM)GWL_STYLE)        s->styleNew = (s->styleNew & ~kFrame) | WS_POPUP;
                else if (c->wParam == (WPARAM)GWL_EXSTYLE) s->styleNew &= ~kExFrame;
            } else if (c->message == WM_WINDOWPOSCHANGING) {
                WINDOWPOS* pos = (WINDOWPOS*)c->lParam;
                if (!IsIconic(c->hwnd)) {
                    RECT m = MonitorRect(c->hwnd);
                    pos->x = m.left; pos->y = m.top;
                    pos->cx = m.right - m.left; pos->cy = m.bottom - m.top;
                    pos->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
                }
            }
        }
    }
    return CallNextHookEx(g_wndHook, code, wp, lp);
}

static bool NeedsFix(HWND h)
{
    if (IsIconic(h)) return false;
    RECT r, m = MonitorRect(h);
    GetWindowRect(h, &r);
    return (GetWindowLongW(h, GWL_STYLE) & (WS_CAPTION | WS_THICKFRAME)) ||
           r.left != m.left || r.top != m.top || r.right != m.right || r.bottom != m.bottom;
}

static void ApplyBorderless(HWND h)
{
    SetWindowLongW(h, GWL_STYLE, (GetWindowLongW(h, GWL_STYLE) & ~kFrame) | WS_POPUP);
    SetWindowLongW(h, GWL_EXSTYLE, GetWindowLongW(h, GWL_EXSTYLE) & ~kExFrame);
    RECT m = MonitorRect(h);
    SetWindowPos(h, nullptr, m.left, m.top, m.right - m.left, m.bottom - m.top,
                 SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

static DWORD WINAPI BorderlessThread(LPVOID)
{
    wchar_t ini[MAX_PATH];
    swprintf(ini, MAX_PATH, L"%ls\\NativePad.ini", g_dir);
    if (!GetPrivateProfileIntW(L"NativePad", L"Borderless", 0, ini)) return 0;
    EnsureInit();   // opens NativePad.log so borderless events are logged too

    int fixes = 0;
    for (;;) {
        HWND h = g_gameWnd;
        if (!h || !IsWindow(h)) {
            FindCtx c{ GetCurrentProcessId(), nullptr, 0 };
            EnumWindows(FindGameWindow, (LPARAM)&c);
            if (c.best) {
                if (g_wndHook) { UnhookWindowsHookEx(g_wndHook); g_wndHook = nullptr; }
                g_gameWnd = c.best;
                DWORD tid = GetWindowThreadProcessId(c.best, nullptr);
                g_wndHook = SetWindowsHookExW(WH_CALLWNDPROC, CallWndHook, nullptr, tid);
                ApplyBorderless(c.best);
                Log("Borderless: hooked game window (hook %s)", g_wndHook ? "ok" : "FAILED");
            }
        } else if (NeedsFix(h)) {
            ApplyBorderless(h);
            if (++fixes <= 20) Log("Borderless: watchdog re-applied (%d)", fixes);
        }
        Sleep(250);
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_lock);
        GetModuleFileNameW(inst, g_dir, MAX_PATH);
        wchar_t* slash = wcsrchr(g_dir, L'\\');
        if (slash) *slash = 0;
        // Runs once the loader lock is released; exits at once if Borderless=0.
        HANDLE th = CreateThread(nullptr, 0, BorderlessThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    }
    return TRUE;
}
