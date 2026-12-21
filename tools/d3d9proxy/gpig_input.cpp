// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN input capture/block.
//   * GForce.exe IAT hooks, installed from Direct3DCreate9 (0x614043), i.e. before the game calls
//     DirectInput8Create (0x614067): DirectInput8Create -> IDirectInput8::CreateDevice ->
//     device GetDeviceState/GetDeviceData (data zeroed while blocked), XInputGetState (Gamepad zeroed),
//     GetAsyncKeyState (0 while blocked), GetCursorPos (frozen while blocked), SetCursor/ShowCursor
//     (game calls ignored while the overlay is open; ImGui draws its own cursor), ClipCursor (NULL instead of the game's
//     rectangle while VR is on and another window is in front: gpig_vr_loop.cpp VrWndClipFree).
//   * WndProc subclass of the device window: hotkeys (menu / pin / grab, gpig_hotkey.cpp), ImGui message feed, swallow
//     input messages while blocked (button/key releases are still forwarded so the game never sees a stuck button).
//   * v9.2: with the menu closed or pinned nothing is blocked; only a held hotkey's own key is hidden from the game
//     (its DIK byte in the keyboard GetDeviceState(256) at 0x6991CD, and GetAsyncKeyState for it).
//   * v9.3b: the XInput hook keeps each pad's raw wButtons (before any blocking) for the noclip up/down/boost buttons.
// Only the game's own import slots are patched; ImGui and the proxy call user32 through their own IAT.
#include "gpig_internal.h"
#include "gpig_vr.h"
#include <string.h>

HWND g_gpWnd = NULL;
static WNDPROC g_origWndProc = NULL;
static POINT g_frozenCursor = {0, 0};
static char g_inputStatus[160] = "not installed";

// ---- typedefs (no dinput.h/xinput.h needed: only slot indices and plain structs are used) ----
typedef HRESULT(WINAPI* DI8Create_t)(HINSTANCE, DWORD, const GUID&, void**, IUnknown*);
typedef HRESULT(STDMETHODCALLTYPE* DICreateDevice_t)(void* self, const GUID& g, void** out, IUnknown* outer);
typedef HRESULT(STDMETHODCALLTYPE* DIGetState_t)(void* self, DWORD cb, void* data);
typedef HRESULT(STDMETHODCALLTYPE* DIGetData_t)(void* self, DWORD cbObj, void* rgdod, DWORD* inOut, DWORD flags);
typedef DWORD(WINAPI* XIGetState_t)(DWORD idx, void* state);
typedef SHORT(WINAPI* GetAsyncKeyState_t)(int);
typedef BOOL(WINAPI* GetCursorPos_t)(LPPOINT);
typedef HCURSOR(WINAPI* SetCursor_t)(HCURSOR);
typedef int(WINAPI* ShowCursor_t)(BOOL);
typedef BOOL(WINAPI* ClipCursor_t)(const RECT*);

static DI8Create_t o_DI8Create;
static DICreateDevice_t o_DICreateDevice;
static XIGetState_t o_XIGetState;
static GetAsyncKeyState_t o_GetAsyncKeyState;
static GetCursorPos_t o_GetCursorPos;
static SetCursor_t o_SetCursor;
static ShowCursor_t o_ShowCursor;
static ClipCursor_t o_ClipCursor;

// Device vtables may differ per device class: keep the originals per vtable.
struct DevVt { void** vt; DIGetState_t gs; DIGetData_t gd; };
static DevVt g_devVt[8];
static int g_devVtN = 0;

static DevVt* FindDevVt(void* self) {
    void** vt = *(void***)self;
    for (int i = 0; i < g_devVtN; i++) if (g_devVt[i].vt == vt) return &g_devVt[i];
    return NULL;
}

static HRESULT STDMETHODCALLTYPE Hook_GetDeviceState(void* self, DWORD cb, void* data) {
    DevVt* v = FindDevVt(self);
    if (!v) return E_FAIL; // cannot happen: the slot is only patched together with its table entry
    HRESULT hr = v->gs(self, cb, data);
    if (g_gpBlock && SUCCEEDED(hr) && data && cb) {
        memset(data, 0, cb);
        if ((cb == 0x50 || cb == 0x110)) { // DIJOYSTATE/DIJOYSTATE2: rgdwPOV[4] at 0x20, centred = 0xFFFFFFFF
            DWORD* pov = (DWORD*)((BYTE*)data + 0x20);
            pov[0] = pov[1] = pov[2] = pov[3] = 0xFFFFFFFF;
        }
    } else if (SUCCEEDED(hr) && data && cb == 256) {
        GPHotkey_FilterKeyboard((BYTE*)data); // v9.2: keyboard (DIK array): hide a held hotkey's key from the game
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_GetDeviceData(void* self, DWORD cbObj, void* rgdod, DWORD* inOut, DWORD flags) {
    DevVt* v = FindDevVt(self);
    if (!v) return E_FAIL;
    HRESULT hr = v->gd(self, cbObj, rgdod, inOut, flags);
    if (g_gpBlock && SUCCEEDED(hr) && inOut) *inOut = 0; // buffered events were consumed; report none
    return hr;
}

static void HookDevVtable(void* dev) {
    void** vt = *(void***)dev;
    if (FindDevVt(dev)) return;
    if (g_devVtN >= 8) { GPLog("input: too many DirectInput device vtables"); return; }
    DevVt e = {vt, NULL, NULL};
    void* gs = NULL; void* gd = NULL;
    bool ok1 = PatchSlot(vt, 9, (void*)Hook_GetDeviceState, &gs);   // IDirectInputDevice8::GetDeviceState
    bool ok2 = PatchSlot(vt, 10, (void*)Hook_GetDeviceData, &gd);   // IDirectInputDevice8::GetDeviceData
    if (!ok1 || !ok2) { GPLog("input: DI device vtable %p patch failed", vt); return; }
    e.gs = (DIGetState_t)gs;
    e.gd = (DIGetData_t)gd;
    g_devVt[g_devVtN++] = e;
    GPLog("input: DI device vtable %p hooked (GetDeviceState %p, GetDeviceData %p)", vt, gs, gd);
}

static HRESULT STDMETHODCALLTYPE Hook_DICreateDevice(void* self, const GUID& g, void** out, IUnknown* outer) {
    HRESULT hr = o_DICreateDevice(self, g, out, outer);
    if (SUCCEEDED(hr) && out && *out) HookDevVtable(*out);
    return hr;
}

static HRESULT WINAPI Hook_DI8Create(HINSTANCE inst, DWORD ver, const GUID& iid, void** out, IUnknown* outer) {
    HRESULT hr = o_DI8Create(inst, ver, iid, out, outer);
    if (SUCCEEDED(hr) && out && *out) {
        void* di = *out;
        void* orig = NULL;
        if (PatchSlot(*(void***)di, 3, (void*)Hook_DICreateDevice, &orig)) { // IDirectInput8::CreateDevice
            if (orig) o_DICreateDevice = (DICreateDevice_t)orig; // NULL when the shared vtable was already hooked
            GPLog("input: DirectInput8Create(ver 0x%X) -> IDirectInput8 CreateDevice hooked", ver);
        }
    }
    return hr;
}

static volatile LONG g_xiButtons[4]; // v9.3b: raw XINPUT_GAMEPAD.wButtons per pad (0 = not connected)

WORD GPInput_PadButtons() {
    return (WORD)(g_xiButtons[0] | g_xiButtons[1] | g_xiButtons[2] | g_xiButtons[3]);
}

static DWORD WINAPI Hook_XInputGetState(DWORD idx, void* st) {
    DWORD r = o_XIGetState(idx, st);
    if (idx < 4) InterlockedExchange(&g_xiButtons[idx], (r == 0 && st) ? (LONG) * (const WORD*)((const BYTE*)st + 4) : 0);
    if (g_gpBlock && r == 0 && st) {
        DWORD* pkt = (DWORD*)st;
        *pkt ^= 0x80000000u;                  // distinct packet numbers while blocked and after
        memset((BYTE*)st + 4, 0, 12);         // XINPUT_GAMEPAD: buttons, triggers, thumbs = idle
    }
    return r; // connected pads stay connected (the game has disconnect detection)
}

static SHORT WINAPI Hook_GetAsyncKeyState(int vk) {
    if (g_gpBlock || GPHotkey_MaskAsync(vk)) return 0; // the game polls VK_PAUSE at 0x6990E1
    return o_GetAsyncKeyState(vk);
}

static BOOL WINAPI Hook_GetCursorPos(LPPOINT p) {
    if (g_gpBlock && p) { *p = g_frozenCursor; return TRUE; }
    return o_GetCursorPos(p);
}

static HCURSOR WINAPI Hook_SetCursor(HCURSOR c) {
    if (g_gpOpen) return GetCursor();
    return o_SetCursor(c);
}

static int WINAPI Hook_ShowCursor(BOOL show) {
    if (g_gpOpen) return show ? 0 : -1;
    return o_ShowCursor(show);
}

// The game confines the cursor to its client area on every tick (0x654F27); with VR on it keeps ticking while another
// window is in front, and the cursor goes free then
static BOOL WINAPI Hook_ClipCursor(const RECT* r) {
    if (r && VrWndClipFree()) return o_ClipCursor(NULL);
    return o_ClipCursor(r);
}

// Verify that `slot` is GForce.exe's import slot for dll!name (or ordinal) via the import directory,
// then swap it. Returns false (and patches nothing) if the slot does not match.
static bool PatchImport(DWORD slot, const char* dll, const char* name, WORD ordinal, void* hook, void** orig) {
    BYTE* base = (BYTE*)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    bool verified = false;
    for (IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
        if (_stricmp((const char*)(base + imp->Name), dll) != 0) continue;
        IMAGE_THUNK_DATA* iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        IMAGE_THUNK_DATA* intab = imp->OriginalFirstThunk ? (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk) : NULL;
        for (int i = 0; iat[i].u1.Function; i++) {
            if ((DWORD)&iat[i] != slot) continue;
            if (intab) {
                DWORD v = intab[i].u1.AddressOfData;
                if (IMAGE_SNAP_BY_ORDINAL(v)) verified = ordinal && IMAGE_ORDINAL(v) == ordinal;
                else verified = name && strcmp((const char*)((IMAGE_IMPORT_BY_NAME*)(base + v))->Name, name) == 0;
            } else {
                HMODULE m = GetModuleHandleA(dll);
                FARPROC f = m ? GetProcAddress(m, ordinal ? (LPCSTR)(ULONG_PTR)ordinal : name) : NULL;
                verified = f && (FARPROC)iat[i].u1.Function == f;
            }
            break;
        }
        if (verified) break;
    }
    if (!verified) { GPLog("input: IAT slot 0x%08X is not %s!%s - not hooked", slot, dll, name ? name : "#ord"); return false; }
    DWORD old;
    if (!VirtualProtect((void*)slot, 4, PAGE_READWRITE, &old)) return false;
    *orig = *(void**)slot;
    InterlockedExchange((volatile LONG*)slot, (LONG)(DWORD)hook);
    VirtualProtect((void*)slot, 4, old, &old);
    return true;
}

void GPInput_InstallIAT() {
    static bool done = false;
    if (done) return;
    done = true;
    int ok = 0;
    char* s = g_inputStatus;
    size_t cap = sizeof(g_inputStatus);
    s[0] = 0;
#define GP_IAT(slot, dll, name, ord, hook, orig, label)                                                          \
    if (PatchImport(slot, dll, name, ord, (void*)hook, (void**)&orig)) { ok++; strcat_s(s, cap, label " "); }
    GP_IAT(0x006F2000, "DINPUT8.dll", "DirectInput8Create", 0, Hook_DI8Create, o_DI8Create, "DI8")
    GP_IAT(0x006F2290, "XINPUT1_3.dll", NULL, 2, Hook_XInputGetState, o_XIGetState, "XInput")
    GP_IAT(0x006F21C4, "USER32.dll", "GetAsyncKeyState", 0, Hook_GetAsyncKeyState, o_GetAsyncKeyState, "GetAsyncKeyState")
    GP_IAT(0x006F21D0, "USER32.dll", "GetCursorPos", 0, Hook_GetCursorPos, o_GetCursorPos, "GetCursorPos")
    GP_IAT(0x006F2240, "USER32.dll", "SetCursor", 0, Hook_SetCursor, o_SetCursor, "SetCursor")
    GP_IAT(0x006F21D8, "USER32.dll", "ShowCursor", 0, Hook_ShowCursor, o_ShowCursor, "ShowCursor")
    GP_IAT(0x006F2258, "USER32.dll", "ClipCursor", 0, Hook_ClipCursor, o_ClipCursor, "ClipCursor")
#undef GP_IAT
    GPLog("input: %d/7 IAT hooks installed: %s", ok, s);
}

const char* GPInput_Status() { return g_inputStatus; }

const char* GPInput_VrHooksWhy() {
    if (!g_gpWnd || !g_origWndProc)
        return "VR needs the GPigMAN window hook (focus filter, session end at game exit): [Overlay] Enabled=1 with its "
               "signatures matching";
    if (!o_ClipCursor)
        return "VR needs the GPigMAN hook of the game's ClipCursor import (see the \"input: ... IAT hooks\" log line)";
    return NULL;
}

void GPInput_SetOpen(bool open) {
    if (open) {
        GetCursorPos(&g_frozenCursor); // the proxy's own import: the real cursor position
        InterlockedExchange(&g_gpBlock, g_gp.blockInput ? 1 : 0);
        InterlockedExchange(&g_gpOpen, 1);
        GPOverlay_OnOpened();
    } else {
        InterlockedExchange(&g_gpOpen, 0);
        InterlockedExchange(&g_gpBlock, 0);
        InterlockedExchange(&g_gpTextInput, 0);
        GPHotkeyCaptureCancel(); // v9.2: a pending "Rebind" ends with the menu
        if (g_gpWnd && GetCapture() == g_gpWnd) ReleaseCapture(); // ImGui may hold mouse capture
    }
}

static bool IsSwallowedWhileBlocked(UINT m) {
    switch (m) {
    case WM_KEYDOWN: case WM_CHAR: case WM_DEADCHAR: case WM_UNICHAR:
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
    case WM_XBUTTONDOWN: case WM_XBUTTONDBLCLK:
        return true;
    }
    return false; // key/button releases, WM_SYS* (Alt+F4, Alt+Enter) and everything else reach the game
}

static LRESULT CALLBACK GP_WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!g_tidWndProc) g_tidWndProc = GetCurrentThreadId();
    if (g_gpFault && (g_gpOpen || g_gpBlock)) GPInput_SetOpen(false); // latched off: never keep the game blocked
    // v9.2: menu / pin / grab hotkeys and "Rebind" capture. Consumed = WM_KEYDOWN, auto-repeat and WM_KEYUP of a
    // hotkey (as the v9 toggle key did); WM_SYSKEYDOWN/UP go on to the game. Also called after an overlay fault: it then
    // only finishes the key-up bookkeeping of held hotkeys (no hidden key stays stuck) and lets every press through.
    if (GPHotkey_OnMsg(m, w, l)) return 0;
    if (GPHotkey_OnMouseMsg(m, w, l)) return TRUE; // Rebind of the missile key: Mouse 4 / Mouse 5 (WM_XBUTTONDOWN wants TRUE)
    if (m == WM_KILLFOCUS || (m == WM_ACTIVATEAPP && !w)) GPHotkey_ReleaseAll(); // key-ups may never arrive
    if (g_gpOpen && !g_gpFault) {
        GPOverlay_OnMsg(h, m, w, l);
        if (m == WM_SETCURSOR && LOWORD(l) == HTCLIENT) return TRUE;
        if (g_gpBlock && IsSwallowedWhileBlocked(m)) return m == WM_XBUTTONDOWN || m == WM_XBUTTONDBLCLK ? TRUE : 0;
    }
    // VR on: the game stays active (gpig_vr_loop.cpp F4); the overlay feed above gets the focus loss too (ImGui key state)
    if (VrWndFilter(h, m, w, l)) return DefWindowProcA(h, m, w, l);
    return CallWindowProcA(g_origWndProc, h, m, w, l);
}

void GPInput_Subclass(HWND wnd) {
    if (!wnd || wnd == g_gpWnd) return;
    if (g_gpWnd && g_origWndProc) { // device moved to another window: undo the old subclass if still ours
        if ((WNDPROC)GetWindowLongPtrA(g_gpWnd, GWLP_WNDPROC) == GP_WndProc)
            SetWindowLongPtrA(g_gpWnd, GWLP_WNDPROC, (LONG_PTR)g_origWndProc);
    }
    WNDPROC prev = (WNDPROC)SetWindowLongPtrA(wnd, GWLP_WNDPROC, (LONG_PTR)GP_WndProc);
    if (!prev) { GPLog("input: WndProc subclass of %p failed (%u)", wnd, GetLastError()); return; }
    g_origWndProc = prev;
    g_gpWnd = wnd;
    GPLog("input: WndProc of window %p subclassed (original %p, unicode %d)", wnd, prev, (int)IsWindowUnicode(wnd));
}
