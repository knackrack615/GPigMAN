// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.2 (proxy v9.2, backlog B1 + B2 + B4): hotkeys with Ctrl/Shift/Alt and key names, press-a-key rebinding,
// PINNED mode, the grab hotkey (lock what the player aims at) and the short toast line.
//   * Detection: the subclassed WndProc (gpig_input.cpp) hands every WM_(SYS)KEYDOWN/UP to GPHotkey_OnMsg; modifiers
//     come from GetKeyState. The required modifiers must be held, extra ones are allowed (Shift+Home still grabs while
//     Shift is held for the game) and the hotkey with more required modifiers wins (Ctrl+Insert = pin, Insert = menu).
//     While a text field of the open menu has the keyboard only the menu key counts, with exact modifiers, so Home and
//     Ctrl/Shift+Insert (copy/paste) stay with the field.
//   * Not leaking the key: the game reads its keyboard only through DirectInput GetDeviceState(256) at 0x6991CD
//     (EXKeyboard update 0x6991B3; DIK -> HID table 0x90E200) and its WndProc uses WM_KEYDOWN only for Esc. A hotkey's
//     WM_KEYDOWN/UP are swallowed and its DIK byte (scan code | 0x80 if extended; Pause 0xC5) is zeroed in that state until
//     the key is released (gpig_input.cpp Hook_GetDeviceState). WM_SYSKEYDOWN/UP (Alt combos, F10) go on to the game
//     unchanged. Modifiers are never hidden: the game binds Left Ctrl and Left Shift by default (0x48A4F0 / 0x48A4E6,
//     XGamePad remap slots +0x2680 / +0x269C), so they reach it while held.
//   * Threads: the WndProc only changes proxy state (menu open / pinned, as the v9 toggle did) or raises a request; the
//     grab runs in the Present hook on the main thread (game reads under SEH, lock through GPLockSet). Toasts are set and
//     drawn on the main thread (background draw list: no window, no input).
//   * v1.4 (proxy v9.3b): [Player] NoclipKey is a fourth hotkey (unbound by default; request -> Present ->
//     GPPlayerHotkeyNoclip). NoclipUpKey / NoclipDownKey / NoclipBoostKey are HELD keys (GPHotkeyIsHeld): same names,
//     ini format and Rebind, but never matched, swallowed or hidden (gpig_player.cpp polls GetAsyncKeyState while noclip
//     is on), no modifiers, and a modifier key alone is a valid held key (Left Ctrl, Right Shift ...).
//   * [Player] MissileKey (GPHK_MISSILE, unbound by default) is a hotkey whose press raises nothing: its key is swallowed
//     and hidden from the game like the others while it is held, and gpig_missile.cpp polls it in the TICK (hold = lock
//     on, release = fire) through GPHotkeyMissileHeld: down only while a press of the key matched the missile slot, so
//     a hotkey with modifiers on the same key (Ctrl+Insert next to Insert) does not fire missiles. No modifiers; besides
//     keyboard keys it takes Mouse 4 / Mouse 5 (VK 0x05 / 0x06, Rebind through GPHotkey_OnMouseMsg), which are polled
//     only (button state) and reach the game unchanged.
//   * [VR] FoursKey (GPHK_VR_FOURS, unbound by default): first-person Darwin's all-fours key, with the missile key's rules
//     (raises nothing, swallowed and hidden while held, no modifiers, Mouse 4 / Mouse 5 allowed); gpig_vr_fp.cpp polls it
//     in the TICK through GPHotkeyFoursHeld (toggle or hold).
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

volatile LONG g_gpPinned = 0;    // pinned panels (session only)
volatile LONG g_gpTextInput = 0; // menu open and an ImGui text field has the keyboard (overlay frame writes it)

static volatile LONG g_grabReq = 0;  // WndProc -> Present: run the grab
static volatile LONG g_noclipReq = 0; // v1.4: WndProc -> Present: NoclipKey pressed
static volatile LONG g_pinEvent = 0; // WndProc/UI -> Present: 1 pinned, 2 unpinned (toast)
static int g_vrFoursKey = 0;         // [VR] FoursKey (GPHK_VR_FOURS), same code format; read by the WndProc and the TICK

// ============================================================================================
// Codes and names. code = vk | GPHK_CTRL | GPHK_SHIFT | GPHK_ALT; 0 = no key.
// ============================================================================================
int GPHotkeyDefault(int which) {
    switch (which) {
    case GPHK_TOGGLE: return 0x2D;             // Insert
    case GPHK_PIN: return GPHK_CTRL | 0x2D;    // Ctrl+Insert (user-approved 2026-11-09)
    case GPHK_GRAB: return 0x24;               // Home (user-approved 2026-11-09)
    case GPHK_NOCLIP: return 0;                // v1.4: unbound
    case GPHK_MISSILE: return 0;               // unbound
    case GPHK_VR_FOURS: return 0;              // unbound
    case GPHK_NC_UP: return 0x20;              // Space
    case GPHK_NC_DOWN: return 0xA2;            // Left Ctrl
    case GPHK_NC_BOOST: return 0xA0;           // Left Shift
    }
    return 0;
}

bool GPHotkeyIsHeld(int which) { return which >= GPHK_FIRST_HELD && which < GPHK_COUNT; }

static int* Slot(int which) {
    switch (which) {
    case GPHK_TOGGLE: return &g_gp.toggleKey;
    case GPHK_PIN: return &g_gp.pinKey;
    case GPHK_GRAB: return &g_gp.grabKey;
    case GPHK_NOCLIP: return &g_gp.noclipKey;
    case GPHK_MISSILE: return &g_gp.missileKey;
    case GPHK_VR_FOURS: return &g_vrFoursKey;
    case GPHK_NC_UP: return &g_gp.ncUpKey;
    case GPHK_NC_DOWN: return &g_gp.ncDownKey;
    case GPHK_NC_BOOST: return &g_gp.ncBoostKey;
    }
    return NULL;
}

int GPHotkeyGet(int which) {
    const int* p = Slot(which);
    return p ? *(const volatile int*)p : 0;
}

const char* GPHotkeyLabel(int which) {
    switch (which) {
    case GPHK_TOGGLE: return "Menu";
    case GPHK_PIN: return "Pin";
    case GPHK_GRAB: return "Grab";
    case GPHK_NOCLIP: return "Noclip";
    case GPHK_MISSILE: return "Missiles";
    case GPHK_VR_FOURS: return "All fours";
    case GPHK_NC_UP: return "Noclip up";
    case GPHK_NC_DOWN: return "Noclip down";
    case GPHK_NC_BOOST: return "Noclip faster";
    }
    return "?";
}

struct KeyNm { int vk; const char* name; };
static const KeyNm kNames[] = {
    {0x05, "Mouse 4"}, {0x06, "Mouse 5"}, // the missile / all-fours keys only (ReservedPolled); Reserved() refuses them for the others
    {0x08, "Backspace"}, {0x09, "Tab"}, {0x0C, "Clear"}, {0x0D, "Enter"}, {0x10, "Shift"}, {0x11, "Ctrl"}, {0x12, "Alt"},
    {0x13, "Pause"}, {0x14, "Caps Lock"}, {0x1B, "Esc"}, {0x20, "Space"}, {0x21, "Page Up"}, {0x22, "Page Down"},
    {0x23, "End"}, {0x24, "Home"}, {0x25, "Left"}, {0x26, "Up"}, {0x27, "Right"}, {0x28, "Down"}, {0x2C, "Print Screen"},
    {0x2D, "Insert"}, {0x2E, "Delete"}, {0x5B, "Left Win"}, {0x5C, "Right Win"}, {0x5D, "Menu"},
    {0x6A, "Numpad *"}, {0x6B, "Numpad +"}, {0x6D, "Numpad -"}, {0x6E, "Numpad ."}, {0x6F, "Numpad /"},
    {0x90, "Num Lock"}, {0x91, "Scroll Lock"},
    // v1.4: left/right modifier keys, valid as HELD keys only (Reserved() refuses them for hotkeys)
    {0xA0, "Left Shift"}, {0xA1, "Right Shift"}, {0xA2, "Left Ctrl"}, {0xA3, "Right Ctrl"}, {0xA4, "Left Alt"}, {0xA5, "Right Alt"},
    // OEM keys: US-layout key caps (the display adds the current layout's cap when it differs)
    {0xBA, ";"}, {0xBB, "="}, {0xBC, ","}, {0xBD, "-"}, {0xBE, "."}, {0xBF, "/"}, {0xC0, "`"},
    {0xDB, "["}, {0xDC, "\\"}, {0xDD, "]"}, {0xDE, "'"}, {0xDF, "OEM 8"}, {0xE2, "OEM 102"},
};
static const KeyNm kAliases[] = { // accepted when reading the ini only
    {0x2D, "Ins"}, {0x2E, "Del"}, {0x21, "PgUp"}, {0x22, "PgDn"}, {0x21, "PageUp"}, {0x22, "PageDown"},
    {0x0D, "Return"}, {0x1B, "Escape"}, {0x13, "Break"}, {0x91, "ScrollLock"}, {0x2C, "PrintScreen"}, {0xC0, "Grave"},
    {0xA0, "LShift"}, {0xA1, "RShift"}, {0xA2, "LCtrl"}, {0xA3, "RCtrl"}, {0xA2, "LControl"}, {0xA3, "RControl"},
    {0xA4, "LAlt"}, {0xA5, "RAlt"},
    {0x05, "Mouse4"}, {0x06, "Mouse5"}, {0x05, "XButton1"}, {0x06, "XButton2"},
};

// Canonical name of a virtual key (ini, logs), NULL if it has none. Pure: no user32 calls (used from DllMain).
static const char* KeyCanon(int vk, char* tmp, size_t cap) {
    if ((vk >= 0x30 && vk <= 0x39) || (vk >= 0x41 && vk <= 0x5A)) { tmp[0] = (char)vk; tmp[1] = 0; return tmp; }
    if (vk >= 0x70 && vk <= 0x87) { _snprintf_s(tmp, cap, _TRUNCATE, "F%d", vk - 0x6F); return tmp; }
    if (vk >= 0x60 && vk <= 0x69) { _snprintf_s(tmp, cap, _TRUNCATE, "Numpad %d", vk - 0x60); return tmp; }
    for (size_t k = 0; k < sizeof(kNames) / sizeof(kNames[0]); k++)
        if (kNames[k].vk == vk) return kNames[k].name;
    return NULL;
}

static bool IsOemVk(int vk) { return (vk >= 0xBA && vk <= 0xC0) || (vk >= 0xDB && vk <= 0xDF) || vk == 0xE2; }
static bool IsModVk(int vk) { return vk == 0x10 || vk == 0x11 || vk == 0x12 || (vk >= 0xA0 && vk <= 0xA5); }

static void ModPrefix(int code, char* buf, size_t cap) {
    buf[0] = 0;
    if (code & GPHK_CTRL) strcat_s(buf, cap, "Ctrl+");
    if (code & GPHK_SHIFT) strcat_s(buf, cap, "Shift+");
    if (code & GPHK_ALT) strcat_s(buf, cap, "Alt+");
}

// "Ctrl+Insert", "Home", "Ctrl+0xE3", "None". ASCII only, no user32 calls.
static void Canon(int code, char* buf, size_t cap) {
    if (!code) { strcpy_s(buf, cap, "None"); return; }
    char pre[24], tmp[16];
    ModPrefix(code, pre, sizeof(pre));
    const char* n = KeyCanon(code & GPHK_VKMASK, tmp, sizeof(tmp));
    if (n) _snprintf_s(buf, cap, _TRUNCATE, "%s%s", pre, n);
    else _snprintf_s(buf, cap, _TRUNCATE, "%s0x%02X", pre, code & GPHK_VKMASK);
}

void GPHotkeyIniName(int code, wchar_t* buf, size_t cap) {
    char a[48];
    Canon(code, a, sizeof(a));
    if (!MultiByteToWideChar(CP_UTF8, 0, a, -1, buf, (int)cap) && cap) buf[0] = 0;
}

// Display name (UI, toasts, runtime logs): canonical name plus the current layout's key cap for OEM keys when it differs
// ("` (Ö)" on a German layout). Not for DllMain (MapVirtualKeyW / GetKeyNameTextW).
void GPHotkeyName(int code, char* buf, size_t cap) {
    if (!code) { strcpy_s(buf, cap, "(none)"); return; }
    const int vk = code & GPHK_VKMASK;
    char pre[24], tmp[16], lay[32] = "";
    ModPrefix(code, pre, sizeof(pre));
    const char* n = KeyCanon(vk, tmp, sizeof(tmp));
    if (!n || IsOemVk(vk)) {
        const UINT sc = MapVirtualKeyW((UINT)vk, 0); // MAPVK_VK_TO_VSC
        wchar_t w[24];
        if (sc && GetKeyNameTextW((LONG)(sc << 16), w, 24) > 0 &&
            !WideCharToMultiByte(CP_UTF8, 0, w, -1, lay, sizeof(lay), NULL, NULL))
            lay[0] = 0;
    }
    if (n && lay[0] && _stricmp(lay, n) != 0) _snprintf_s(buf, cap, _TRUNCATE, "%s%s (%s)", pre, n, lay);
    else if (n) _snprintf_s(buf, cap, _TRUNCATE, "%s%s", pre, n);
    else if (lay[0]) _snprintf_s(buf, cap, _TRUNCATE, "%s%s", pre, lay);
    else _snprintf_s(buf, cap, _TRUNCATE, "%sKey 0x%02X", pre, vk);
}

static bool NameToVk(const char* s, int* vk) {
    char tmp[16];
    for (int v = 1; v <= 0xFE; v++) {
        const char* n = KeyCanon(v, tmp, sizeof(tmp));
        if (n && _stricmp(n, s) == 0) { *vk = v; return true; }
    }
    for (size_t k = 0; k < sizeof(kAliases) / sizeof(kAliases[0]); k++)
        if (_stricmp(kAliases[k].name, s) == 0) { *vk = kAliases[k].vk; return true; }
    return false;
}

static char* TrimAscii(char* b) {
    while (*b == ' ' || *b == '\t') b++;
    size_t l = strlen(b);
    while (l && (b[l - 1] == ' ' || b[l - 1] == '\t' || b[l - 1] == '\r' || b[l - 1] == '\n')) b[--l] = 0;
    return b;
}

// Strict form on a trimmed ASCII string: "[Ctrl+][Shift+][Alt+]<name or number>" or "None"/"Off".
static bool ParseStrict(const char* b, int* out) {
    if (!*b) return false;
    if (!_stricmp(b, "None") || !_stricmp(b, "Off")) { *out = 0; return true; }
    static const struct { const char* w; int bit; } kMods[] = {
        {"Ctrl", GPHK_CTRL}, {"Control", GPHK_CTRL}, {"Shift", GPHK_SHIFT}, {"Alt", GPHK_ALT}};
    int mods = 0;
    for (bool hit = true; hit;) {
        hit = false;
        for (size_t k = 0; k < sizeof(kMods) / sizeof(kMods[0]) && !hit; k++) {
            const size_t len = strlen(kMods[k].w);
            if (_strnicmp(b, kMods[k].w, len) != 0) continue;
            const char* q = b + len;
            while (*q == ' ') q++;
            if (*q != '+') continue;
            q++;
            while (*q == ' ') q++;
            if (!*q) continue; // "Ctrl+" alone
            mods |= kMods[k].bit;
            b = q;
            hit = true;
        }
    }
    int vk = 0;
    if (!NameToVk(b, &vk)) {
        char* e = NULL;
        const unsigned long v = strtoul(b, &e, 0);
        if (e == b || *e || v < 1 || v > 0xFE) return false;
        vk = (int)v;
    }
    *out = vk | mods;
    return true;
}

// "Insert", "Ctrl+Insert", "Shift + F5", "Alt+Numpad +", "0x2D" (v9.1 format), "Ctrl+0x24", "None"/"Off" = 0.
// Names before numbers: a single digit is the digit key ("8" = the 8 key, as Save writes it; v9.1 read it as VK 8),
// so other virtual-key codes belong in hex (0x08). Pure: used by GPig_EarlyInit (DllMain).
// v9.2 review, hand-edited v9.1 inis (GetPrivateProfileString keeps inline comments): if the strict form fails,
// "<value> ;comment" is read as <value>, then the v9.1 rule (wcstoul base 0 prefix) with trailing text after
// whitespace or ';' ignored ("0x70 ; F1" = F1). Remaining difference: v9.1 read "0" as "invalid -> Insert".
bool GPHotkeyParse(const wchar_t* ws, int* out) {
    if (!ws) return false;
    char s[64];
    size_t n = 0;
    bool cut = false; // non-ASCII or too long: only the text before it is usable (comment rules below)
    for (const wchar_t* p = ws; *p; p++) {
        if (*p > 0x7E || n + 1 >= sizeof(s)) { cut = true; break; } // names and numbers are ASCII
        s[n++] = (char)*p;
    }
    s[n] = 0;
    char* b = TrimAscii(s);
    if (!*b) return false;
    if (!cut && ParseStrict(b, out)) return true;
    for (const char* q = b + 1; *q; q++) { // " ;comment"
        if (*q != ';' || (q[-1] != ' ' && q[-1] != '\t')) continue;
        char head[64];
        memcpy(head, b, (size_t)(q - b));
        head[q - b] = 0;
        if (ParseStrict(TrimAscii(head), out)) return true;
        break;
    }
    char* e = NULL; // v9.1 rule
    const unsigned long v = strtoul(b, &e, 0);
    if (e == b || (*e && *e != ' ' && *e != '\t' && *e != ';') || v < 1 || v > 0xFE) return false;
    *out = (int)v;
    return true;
}

// Keys that never become a hotkey. NULL = allowed.
static const char* Reserved(int code) {
    const int vk = code & GPHK_VKMASK;
    if (code & ~(GPHK_VKMASK | GPHK_MODS)) return "not a key code";
    if (vk < 0x08 || vk > 0xFE) return "not a keyboard key";
    if (IsModVk(vk)) return "Ctrl, Shift and Alt only work together with another key";
    if (vk == 0x1B) return "Esc is reserved (cancels rebinding; the game uses it)";
    if (vk == 0x5B || vk == 0x5C) return "the Windows key is reserved";
    if ((code & GPHK_ALT) && (vk == 0x73 || vk == 0x0D || vk == 0x20 || vk == 0x09))
        return "Alt+F4 / Alt+Enter / Alt+Space / Alt+Tab are reserved by Windows";
    return NULL;
}

// v1.4: held keys (noclip up / down / faster). No modifiers; Ctrl, Shift and Alt themselves are allowed.
static const char* ReservedHeld(int code) {
    const int vk = code & GPHK_VKMASK;
    if (code & ~GPHK_VKMASK) return "a held key takes no Ctrl/Shift/Alt (Left Ctrl, Left Shift ... work on their own)";
    if (vk < 0x08 || vk > 0xFE) return "not a keyboard key";
    if (vk == 0x1B) return "Esc is reserved (cancels rebinding; the game uses it)";
    if (vk == 0x5B || vk == 0x5C) return "the Windows key is reserved";
    return NULL;
}

// The missile key and the all-fours key (both polled in the TICK): one key without modifiers; a keyboard key, or Mouse 4 /
// Mouse 5.
static const char* ReservedPolled(int which, int code) {
    const bool msl = which == GPHK_MISSILE;
    const int vk = code & GPHK_VKMASK;
    if (code & ~GPHK_VKMASK)
        return msl ? "the missile key takes no Ctrl/Shift/Alt (it is held while aiming)" : "the all-fours key takes no Ctrl/Shift/Alt";
    if (vk == 0x05 || vk == 0x06) return NULL; // Mouse 4 / Mouse 5
    if (vk < 0x08 || vk > 0xFE) return "not a keyboard key (Mouse 4 / Mouse 5 are allowed)";
    if (IsModVk(vk))
        return msl ? "Ctrl, Shift and Alt cannot be the missile key (the game binds Left Ctrl and Left Shift)"
                   : "Ctrl, Shift and Alt cannot be the all-fours key (the game binds Left Ctrl and Left Shift)";
    if (vk == 0x1B) return "Esc is reserved (cancels rebinding; the game uses it)";
    if (vk == 0x5B || vk == 0x5C) return "the Windows key is reserved";
    return NULL;
}

static const char* ReservedFor(int which, int code) {
    if (which == GPHK_MISSILE || which == GPHK_VR_FOURS) return ReservedPolled(which, code);
    return GPHotkeyIsHeld(which) ? ReservedHeld(code) : Reserved(code);
}

static char g_setWhy[GPHK_COUNT][96]; // main thread (Settings tab)

const char* GPHotkeySet(int which, int code) {
    int* p = Slot(which);
    if (!p) return "bad hotkey slot";
    if (!code) {
        if (which == GPHK_TOGGLE) return "the menu key cannot be None";
        InterlockedExchange((volatile LONG*)p, 0);
        return NULL;
    }
    const char* r = ReservedFor(which, code);
    if (r) return r;
    for (int j = 0; j < GPHK_COUNT; j++) { // v1.4: across hotkeys and held keys (one key, one job)
        if (j == which || GPHotkeyGet(j) != code) continue;
        char nm[48];
        GPHotkeyName(code, nm, sizeof(nm));
        _snprintf_s(g_setWhy[which], sizeof(g_setWhy[which]), _TRUNCATE, "%s is already the %s key", nm, GPHotkeyLabel(j));
        return g_setWhy[which];
    }
    InterlockedExchange((volatile LONG*)p, code); // read by the WndProc on every key message
    return NULL;
}

// GPig_EarlyInit (DllMain): [Overlay] ToggleKey / PinKey / GrabKey, [Player] NoclipKey / NoclipUpKey / NoclipDownKey /
// NoclipBoostKey (v1.4) and MissileKey, [VR] FoursKey, plus [Player] MissileLockAny (the missile key's lock filter).
// Missing or empty = default; the v9.1 form "0x2D" reads as well. A key already taken by an earlier slot (menu, then pin,
// ...) makes the later one fall back to its default, else None.
void GPHotkeyLoadIni(const wchar_t* ini) {
    static const wchar_t* const kSect[GPHK_COUNT] = {L"Overlay", L"Overlay", L"Overlay", L"Player", L"Player", L"VR",
                                                     L"Player", L"Player", L"Player"};
    static const wchar_t* const kKey[GPHK_COUNT] = {L"ToggleKey", L"PinKey", L"GrabKey", L"NoclipKey", L"MissileKey", L"FoursKey",
                                                    L"NoclipUpKey", L"NoclipDownKey", L"NoclipBoostKey"};
    g_gp.missileLockAny = GetPrivateProfileIntW(L"Player", L"MissileLockAny", 0, ini) != 0;
    for (int w = 0; w < GPHK_COUNT; w++) {
        int code = GPHotkeyDefault(w);
        wchar_t tmp[64];
        GetPrivateProfileStringW(kSect[w], kKey[w], L"", tmp, 64, ini);
        if (tmp[0]) {
            int c = 0;
            if (!GPHotkeyParse(tmp, &c)) GPLog("hotkeys: [%S] %S=%S not understood: default", kSect[w], kKey[w], tmp);
            else if (!c && w == GPHK_TOGGLE) GPLog("hotkeys: [Overlay] ToggleKey cannot be None: default");
            else if (c && ReservedFor(w, c)) GPLog("hotkeys: [%S] %S=%S refused (%s): default", kSect[w], kKey[w], tmp, ReservedFor(w, c));
            else code = c;
        }
        for (int j = 0; j < w; j++) {
            if (!code || code != *Slot(j)) continue;
            const int def = GPHotkeyDefault(w);
            bool defFree = true;
            for (int k = 0; k < w; k++) if (def == *Slot(k)) defFree = false;
            char a[48], b[48];
            Canon(code, a, sizeof(a));
            code = defFree ? def : 0;
            Canon(code, b, sizeof(b));
            GPLog("hotkeys: [%S] %S %s is already the %s key: using %s", kSect[w], kKey[w], a, GPHotkeyLabel(j), b);
            break;
        }
        *Slot(w) = code;
    }
}

void GPHotkeyHint(char* buf, size_t cap) {
    char a[48], b[48], c[48], n[48];
    GPHotkeyName(g_gp.toggleKey, a, sizeof(a));
    GPHotkeyName(g_gp.pinKey, b, sizeof(b));
    GPHotkeyName(g_gp.grabKey, c, sizeof(c));
    GPHotkeyName(g_gp.noclipKey, n, sizeof(n));
    _snprintf_s(buf, cap, _TRUNCATE, "%s: menu   %s: %s   %s: grab target%s%s%s", a, g_gp.pinKey ? b : "(no key)",
                g_gpPinned ? "unpin" : "pin", g_gp.grabKey ? c : "(no key)", g_gp.noclipKey ? "   " : "", g_gp.noclipKey ? n : "",
                g_gp.noclipKey ? ": noclip" : "");
}

// ============================================================================================
// Press-a-key rebinding (Settings tab <-> WndProc)
// ============================================================================================
static volatile LONG g_capState = GPCAP_IDLE, g_capWhich = -1, g_capCode = 0;

static int ModsNow() {
    int m = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= GPHK_CTRL;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= GPHK_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) m |= GPHK_ALT;
    return m;
}
int GPHotkeyModsNow() { return ModsNow(); }

void GPHotkeyCaptureStart(int which) {
    InterlockedExchange(&g_capCode, 0);
    InterlockedExchange(&g_capWhich, which);
    InterlockedExchange(&g_capState, GPCAP_WAIT);
}

void GPHotkeyCaptureCancel() { InterlockedExchange(&g_capState, GPCAP_IDLE); }

int GPHotkeyCapturePoll(int which, int* code) {
    if (g_capWhich != which) return GPCAP_IDLE;
    const LONG st = g_capState;
    if (st != GPCAP_DONE) return (int)st;
    *code = (int)g_capCode; // written before the state (InterlockedExchange = full barrier)
    InterlockedExchange(&g_capState, GPCAP_IDLE);
    return GPCAP_DONE;
}

// ============================================================================================
// WndProc side: matching, key hiding, actions
// ============================================================================================
enum { HELD_NONE = 0, HELD_SWALLOW = 1, HELD_PASS = 2 };
static volatile BYTE g_held[256];   // hotkey key is down: how its messages are handled until WM_(SYS)KEYUP
static volatile BYTE g_supDik[256]; // DI keyboard byte hidden while down: 1 held, 2 key-up seen (cleared when DI reads up)
static volatile BYTE g_supVk[256];  // GetAsyncKeyState answers 0 while held
static volatile BYTE g_vkDik[256];
static volatile LONG g_supUsed = 0;
static volatile LONG g_missileVk = 0; // the VK of a press matched to GPHK_MISSILE until its key-up (0 = none)
static volatile LONG g_foursVk = 0;   // the same for GPHK_VR_FOURS

static int DikOf(int vk, LPARAM l) {
    if (vk == VK_PAUSE) return 0xC5;   // DIK_PAUSE (table 0x90E200 entry HID 0x48); lParam carries 0x45
    if (vk == VK_NUMLOCK) return 0x45; // DIK_NUMLOCK; lParam has the extended bit
    int sc = (int)((l >> 16) & 0xFF);
    if (!sc) sc = (int)MapVirtualKeyW((UINT)vk, 0);
    if (sc <= 0 || sc > 0x7F) return 0;
    return sc | ((l & 0x01000000) ? 0x80 : 0);
}

static void SupPress(int vk, LPARAM l) {
    const int dik = DikOf(vk, l);
    g_vkDik[vk] = (BYTE)dik;
    if (dik) g_supDik[dik] = 1;
    g_supVk[vk] = 1;
    InterlockedExchange(&g_supUsed, 1);
}

static void SupRelease(int vk) {
    const int dik = g_vkDik[vk];
    if (dik && g_supDik[dik]) g_supDik[dik] = 2;
    g_supVk[vk] = 0;
}

void GPHotkey_FilterKeyboard(BYTE* st) {
    if (!g_supUsed || !st) return;
    for (int i = 1; i < 256; i++) {
        const BYTE s = g_supDik[i];
        if (!s) continue;
        if (st[i] & 0x80) st[i] = 0;
        else if (s == 2) g_supDik[i] = 0;
    }
}

bool GPHotkey_MaskAsync(int vk) { return vk > 0 && vk < 256 && g_supVk[vk] != 0; }

void GPHotkey_ReleaseAll() {
    for (int i = 0; i < 256; i++) {
        g_held[i] = HELD_NONE;
        g_supVk[i] = 0;
        if (g_supDik[i]) g_supDik[i] = 2;
    }
    InterlockedExchange(&g_missileVk, 0);
    InterlockedExchange(&g_foursVk, 0);
}

// The missile key is down and the WndProc matched its press to GPHK_MISSILE (not to a hotkey with modifiers on that key).
bool GPHotkeyMissileHeld() {
    const LONG v = g_missileVk;
    return v != 0 && v == (g_gp.missileKey & GPHK_VKMASK);
}

// The all-fours key is down and the WndProc matched its press to GPHK_VR_FOURS.
bool GPHotkeyFoursHeld() {
    const LONG v = g_foursVk;
    return v != 0 && v == (g_vrFoursKey & GPHK_VKMASK);
}

static int Bits(int mods) { return ((mods & GPHK_CTRL) ? 1 : 0) + ((mods & GPHK_SHIFT) ? 1 : 0) + ((mods & GPHK_ALT) ? 1 : 0); }

static int Match(int vk, int held, bool exact) {
    int best = -1, bestN = -1;
    for (int w = 0; w < GPHK_FIRST_HELD; w++) { // v1.4: held keys (noclip move) are never hotkeys
        if (exact && w != GPHK_TOGGLE) continue;
        const int c = GPHotkeyGet(w);
        if (!c || (c & GPHK_VKMASK) != vk) continue;
        const int req = c & GPHK_MODS;
        if (exact ? req != held : (req & ~held) != 0) continue;
        const int n = Bits(req);
        if (n > bestN) { best = w; bestN = n; }
    }
    return best;
}

void GPPinSet(bool on) {
    if (on) {
        InterlockedExchange(&g_gpPinned, 1);
        if (g_gpOpen) GPInput_SetOpen(false);
    } else {
        InterlockedExchange(&g_gpPinned, 0);
    }
    InterlockedExchange(&g_pinEvent, on ? 1 : 2);
    GPLogNow("overlay %s (flow %d)", on ? "pinned" : "unpinned", GameFlowId());
}

bool GPHotkey_OnMsg(UINT m, WPARAM w, LPARAM l) {
    const bool down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN, up = m == WM_KEYUP || m == WM_SYSKEYUP;
    if (!down && !up) return false;
    const int vk = (int)(w & 0xFF);
    if (!vk) return false;
    // v9.2 review: release bookkeeping first, also during a Rebind capture and after an overlay fault (GP_WndProc calls
    // this even then), so a held hotkey's key never stays hidden from the game's DI state / GetAsyncKeyState.
    if (up) {
        if (g_missileVk == vk) InterlockedExchange(&g_missileVk, 0);
        if (g_foursVk == vk) InterlockedExchange(&g_foursVk, 0);
        const BYTE hs = g_held[vk];
        if (hs == HELD_NONE) return false; // other releases reach ImGui and the game (no stuck keys)
        g_held[vk] = HELD_NONE;
        SupRelease(vk);
        return hs == HELD_SWALLOW;
    }
    if (g_gpFault) return false; // overlay latched off: no hotkey acts, every press reaches the game
    if (g_capState == GPCAP_WAIT) {
        if (!g_gpOpen) InterlockedExchange(&g_capState, GPCAP_IDLE); // menu closed: no rebinding, keys work normally
        else {                                                       // key-downs only (releases handled above)
            const bool heldSlot = GPHotkeyIsHeld((int)g_capWhich);  // v1.4: a modifier alone is a valid held key
            if ((!heldSlot && IsModVk(vk)) || (l & 0x40000000)) return true; // wait for the main key
            if (vk == VK_ESCAPE) {
                InterlockedExchange(&g_capState, GPCAP_IDLE);
                GPLog("hotkeys: rebinding cancelled (Esc)");
                return true;
            }
            int cap = vk | ModsNow();
            if ((int)g_capWhich == GPHK_MISSILE || (int)g_capWhich == GPHK_VR_FOURS) cap = vk; // no modifiers on these keys
            if (heldSlot) { // left/right from the scan code / extended bit; no modifier bits on a held key
                const bool ext = (l & 0x01000000) != 0;
                cap = vk == VK_SHIFT ? (((l >> 16) & 0xFF) == 0x36 ? VK_RSHIFT : VK_LSHIFT)
                    : vk == VK_CONTROL ? (ext ? VK_RCONTROL : VK_LCONTROL)
                    : vk == VK_MENU ? (ext ? VK_RMENU : VK_LMENU)
                    : vk;
            }
            InterlockedExchange(&g_capCode, cap);
            InterlockedExchange(&g_capState, GPCAP_DONE);
            return true;
        }
    }
    if (l & 0x40000000) return g_held[vk] == HELD_SWALLOW; // auto-repeat of a held hotkey
    const int which = Match(vk, ModsNow(), g_gpOpen && g_gpTextInput);
    if (which < 0) return false;
    const bool sys = m == WM_SYSKEYDOWN;
    g_held[vk] = (BYTE)(sys ? HELD_PASS : HELD_SWALLOW);
    SupPress(vk, l);
    if (which == GPHK_TOGGLE) {
        const bool open = !g_gpOpen;
        GPInput_SetOpen(open);
        GPLogNow("overlay %s (flow %d)%s", open ? "opened" : "closed", GameFlowId(), (!open && g_gpPinned) ? ": back to pinned" : "");
    } else if (which == GPHK_PIN) {
        GPPinSet(g_gpOpen ? true : !g_gpPinned); // menu open: pin and close it; else toggle pinned
    } else if (which == GPHK_NOCLIP) {
        InterlockedExchange(&g_noclipReq, 1); // v1.4: gates, toast and the request run in the Present hook
    } else if (which == GPHK_MISSILE) {
        InterlockedExchange(&g_missileVk, vk); // no request: gpig_missile.cpp polls the key in the TICK (GPHotkeyMissileHeld)
    } else if (which == GPHK_VR_FOURS) {
        InterlockedExchange(&g_foursVk, vk); // no request: gpig_vr_fp.cpp polls the key in the TICK (GPHotkeyFoursHeld)
    } else {
        InterlockedExchange(&g_grabReq, 1);
    }
    return !sys;
}

// Rebind of the missile key or the all-fours key with a mouse side button: WM_XBUTTONDOWN (HIWORD(wParam) 1 = Mouse 4,
// 2 = Mouse 5) during its capture becomes VK 0x05 / 0x06 and is consumed. Every other X button message goes on (the game
// maps them itself).
bool GPHotkey_OnMouseMsg(UINT m, WPARAM w, LPARAM l) {
    (void)l;
    if (m != WM_XBUTTONDOWN && m != WM_XBUTTONDBLCLK) return false;
    if (g_gpFault || !g_gpOpen || g_capState != GPCAP_WAIT || (g_capWhich != GPHK_MISSILE && g_capWhich != GPHK_VR_FOURS))
        return false;
    const int b = (int)HIWORD(w);
    const int vk = b == 1 ? 0x05 : b == 2 ? 0x06 : 0;
    if (!vk) return false;
    InterlockedExchange(&g_capCode, vk);
    InterlockedExchange(&g_capState, GPCAP_DONE);
    return true;
}

// ============================================================================================
// Toast (main thread)
// ============================================================================================
static char g_toast[128];
static int g_toastKind = GPTOAST_INFO;
static DWORD g_toastT0 = 0;
static bool g_toastOn = false;
static const DWORD kToastMs = 2000;

void GPToast(int kind, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_toast, sizeof(g_toast), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_toastKind = kind;
    g_toastT0 = GetTickCount();
    g_toastOn = true;
}

static bool ToastOn() {
    if (g_toastOn && GetTickCount() - g_toastT0 >= kToastMs) g_toastOn = false;
    return g_toastOn && !g_gpFault;
}

// The missile HUD (gpig_missile.cpp) rides on the toast's closed-menu frame: GPToastActive also answers for it, and
// GPToastDraw draws it first (both background draw list).
bool GPToastActive() { return ToastOn() || GPMissileWantsFrame(); }

void GPToastDraw(float bbW, float bbH) {
    GPMissileDraw(bbW, bbH);
    if (!ToastOn()) return;
    const DWORD age = GetTickCount() - g_toastT0;
    if (age >= kToastMs) return; // the tick moved past the end since ToastOn (kToastMs - age would wrap)
    const float a = age + 400 > kToastMs ? (float)(kToastMs - age) / 400.0f : 1.0f; // fade over the last 0.4 s
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = bbW > 0.0f ? bbW : ds.x, H = bbH > 0.0f ? bbH : ds.y;
    if (!(W > 0.0f && H > 0.0f)) return;
    float c[3] = {0.92f, 0.92f, 0.92f}; // info: light grey; lock: the highlight colour; refusal: red
    if (g_toastKind == GPTOAST_GOOD) {
        for (int k = 0; k < 3; k++) c[k] = g_gp.hlColor[k] < 0.0f ? 0.0f : g_gp.hlColor[k] > 1.0f ? 1.0f : g_gp.hlColor[k];
    } else if (g_toastKind == GPTOAST_BAD) {
        c[0] = 1.0f; c[1] = 0.45f; c[2] = 0.4f;
    }
    const int R = (int)(c[0] * 255.0f + 0.5f), G = (int)(c[1] * 255.0f + 0.5f), B = (int)(c[2] * 255.0f + 0.5f);
    const float sc = GPOverlayScaleNow();
    const ImVec2 ts = ImGui::CalcTextSize(g_toast);
    const float x = (W - ts.x) * 0.5f, y = H * 0.12f;
    const ImVec2 p0(x - 12.0f * sc, y - 6.0f * sc), p1(x + ts.x + 12.0f * sc, y + ts.y + 6.0f * sc);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, (int)(170.0f * a)), 6.0f * sc);
    dl->AddRect(p0, p1, IM_COL32(R, G, B, (int)(200.0f * a)), 6.0f * sc, 1.5f * sc); // v1.93: (rounding, thickness, flags)
    dl->AddText(ImVec2(x, y), IM_COL32(R, G, B, (int)(255.0f * a)), g_toast);
}

// ============================================================================================
// Grab (Present hook, main thread)
// ============================================================================================
// v1.5: the game's scan target (expr 0x471075, sig E_ScanTargetExpr) is GPScanTarget() in gpig_core.cpp (shared with the picker).
static bool TryLock(DWORD t, const char* src) {
    if (!t || !GPLockSet(t, NULL)) return false;
    GPLock lk;
    if (!GPLockGet(&lk) || lk.t != t) return false;
    char base[64];
    strcpy_s(base, sizeof(base), lk.name); // "<label> #idx"
    char* h = strrchr(base, '#');
    if (h && h > base && h[-1] == ' ') h[-1] = 0;
    GPToast(GPTOAST_GOOD, "Focused #%u %s  (%s)", (unsigned)lk.idx, base, src);
    GPLog("grab: focused %s via %s", lk.name, src);
    return true;
}

static void DoGrab() {
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) {
        GPToast(GPTOAST_BAD, "Grab: only while playing");
        GPLog("grab: refused in flow %d", flow);
        return;
    }
    // order unchanged (unified-tab spec section 4): scan target (PreferScanTarget) -> aimed enemy -> aim pick with PickFilter
    if (ProxyCfg()->preferScanTarget && TryLock(GPScanTarget(), "scan target")) return;
    if (TryLock(GPEnemyAimPick(), "aimed enemy")) return;
    char src[96], fn[64];
    const int f = GPPickFilter();
    _snprintf_s(src, sizeof(src), _TRUNCATE, "aimed, filter %s", GPPickFilterName(f, fn, sizeof(fn)));
    if (TryLock(GPAimPickTrigger(f), src)) return;
    GPLock lk;
    if (GPLockGet(&lk)) {
        const int nj = GPLockClear("grab key: nothing under the aim"); // = Release: also cancels a running job on it
        GPToast(GPTOAST_INFO, nj ? "Focus released; its running job was cancelled" : "Focus released");
    } else {
        GPToast(GPTOAST_INFO, "Nothing under the aim");
        GPLog("grab: nothing under the aim");
    }
}

void GPGrabNow() { // v1.5: the Target tab's "Lock aim target" button = the grab key (main thread)
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    DoGrab();
}

void GPHotkeyPresent() {
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    const LONG pe = InterlockedExchange(&g_pinEvent, 0);
    if (pe == 1) {
        char a[48], b[48];
        GPHotkeyName(g_gp.toggleKey, a, sizeof(a));
        GPHotkeyName(g_gp.pinKey, b, sizeof(b));
        if (g_gp.pinKey) GPToast(GPTOAST_INFO, "Pinned: %s opens the menu, %s unpins", a, b);
        else GPToast(GPTOAST_INFO, "Pinned: %s opens the menu (Unpin in its header)", a);
    } else if (pe == 2) {
        GPToast(GPTOAST_INFO, "Unpinned");
    }
    if (InterlockedExchange(&g_grabReq, 0)) DoGrab();
    if (InterlockedExchange(&g_noclipReq, 0)) GPPlayerHotkeyNoclip(); // v1.4 (gpig_player.cpp)
}
