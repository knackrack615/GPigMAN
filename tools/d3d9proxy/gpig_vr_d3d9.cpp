// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR, Direct3D 9 side (contract: gpig_vr.h). Nothing here runs with [VR] Enabled=0: VrD3d9Create returns NULL
// before any work, so s_ex / s_dev / s_plain stay NULL, no vtable is hooked, nothing is patched and no window is moved.
//   D0  Direct3DCreate9 answers with the IDirect3D9Ex object (gates: kVrSigs[] + IsKnownBuild).
//   D1  CreateDevice on that object: CreateDeviceEx with the forced windowed pp (ForceWindowed=0: fullscreen with the
//       adapter's display mode for the pp), adapter / LUID / caps log, retries at the previous back-buffer size and at the
//       game size, last resort a plain IDirect3D9 device for the rest of the run.
//   D2  MANAGED -> DEFAULT (+DYNAMIC for textures) on every create of the Ex device (device vtable slots 23..27).
//       [VR] LockMode for the texture loader's creates (EXTexture vt[7] 0x6B5411; private loader gate): upload = DEFAULT
//       without DYNAMIC, the loader's per-level locks go to a pooled D3DPOOL_SYSTEMMEM texture of the same description and
//       one UpdateTexture after the last level's unlock copies it on the GPU timeline; dynamic = DEFAULT + DYNAMIC with the
//       game's locks as they are; discard = dynamic + D3DLOCK_DISCARD on the loader's first level-0 lock.
//   D3  lock-pitch shim (texture vtable slots 19 / 20): the two game writers that ignore the pitch (the 8x8 white fill and
//       the loader's DXT copy, known by their return addresses) get a tight staging buffer, copied row by row on unlock.
//   Lock attribution: the device vtable slot 23 holds a naked entry thunk that records the device thread's caller frame,
//   so a loader create knows its EXTexture and the vt[7] caller (Animate / Bind / SetFrame / SetImage); per lock return
//   address, creator, mip level and first lock of a tick, published with the tick window and in a 10 s log line.
//   D4  Present codes: OCCLUDED / MODE_CHANGED -> S_OK; HUNG / REMOVED mark the device dead (VR and the overlay stop);
//       MODE_CHANGED on the fullscreen Ex device requests the game's own device recovery (S3 byte, VrFsModeFrame). In an XR
//       frame of the VR limiter the desktop Present goes through the swap chain with D3DPRESENT_DONOTWAIT: a busy GPU
//       answers D3DERR_WASSTILLDRAWING, that desktop frame is dropped (S_OK to the game), so the desktop mirror never
//       blocks the headset's frame loop.
//   D5  Reset: pp rewrite + size lock on every call, fallback chain target -> previous size -> game size; a fullscreen pp
//       goes through ResetEx with the adapter's display mode.
//   D6  a device recreate runs through D1 again.
//   S1 / S2  XD size fields written at CreateDevice / Reset while the size lock is on; S3 runtime switch through the
//       game's own lost-device recovery (byte [[0x99033C]+0x94]); S4 window rect fix-ups after a size change; S5 mirror
//       window; S7 Options-resolution block (XD vtable slot 3 -> VrStub_SetMode while the lock is on).
//   The device side of the probe's share test (g_vr.share, serviced in the Present hook).
//   Tick timing (g_vr.tick): QPC around the game's update / render (app vtable slots 0x6F8718 / 0x6F871C, gate TICK), the
//   runtime's Present, the rest of the Present hook, the D2 texture remap, Release of remapped textures and the D3 hooks.
//   A tick is an update call from the stock tick body or from the VR limiter (gpig_vr_loop.cpp, VrD3d9TickFromLoop).
//   The VR mode controller (gpig_vr_core.cpp VrCoreVrFrame), the Mooch steering (gpig_vr_mooch.cpp VrMoochFrame), first
//   person (gpig_vr_fp.cpp VrFpFrame), the visible body (gpig_vr_body.cpp VrBodyFrame) and stereo (gpig_vr_render.cpp)
//   run in the Present hook
//   (VrRenderFrame, VrRenderSkipPresent); stereo follows every Reset, recreate and dead device (VrRenderPreReset,
//   VrRenderOnDeviceGone). Resolution=auto takes the recommended size of the headset session while it runs or starts,
//   else the last probe's.
// Threads: everything runs on the device thread (the game's main thread), except the D2 / D3 hooks, which handle calls
// from any thread (counted). This file makes no VR runtime call; gpig_vr_xr.cpp owns those.
#include "gpig_vr.h"
#include "gpigman.h"
#include <d3d9.h>
#include <intrin.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ---- game addresses (2009-06-04 Steam build; every use sits behind the kVrSigs gates) ----
static const DWORD kXdPtr = 0x0099B5EC;      // XDisplay object pointer (XD)
static const UINT kXdSize = 0x11D8;          // XDisplay object size
static const DWORD kAppPtr = 0x0099033C;     // app object pointer; byte app+0x94 = the game's lost-device flag (S3)
static const DWORD kMoviePtr = 0x00AAA258;   // movie player object, 0 = no movie
static const DWORD kMapHash = 0x008FC8C4;    // current map file hash
static const DWORD kGameWndPtr = 0x00912784; // XGameWnd
static const DWORD kS7Slot = 0x006F84D8;     // XD vtable 0x6F84CC slot 3
static const DWORD kSetMode = 0x006545A0;    // XDisplay::SetMode, the stock value of that slot
static const DWORD kRetWhiteLock = 0x00651166; // return address of the white-texture lock (memset ignores the pitch)
static const DWORD kRetDxtLock = 0x006B55ED;   // return address of the loader's lock (its DXT copy ignores the pitch)
// Texture loader EXTexture vt[7] 0x6B5411 (thiscall, arg = force byte; every use behind the loader gate): CreateTexture
// MANAGED at two calls (return addresses below; in its frame the return-address slot is ebp - 0x70 at both, the EXTexture
// at [ebp-0x14], the vt[7] caller at [ebp+4], the force byte at [ebp+8]), then for level 0 .. levels-1 in order:
// GetLevelDesc, LockRect(level, NULL rect, flags 0) (return kRetDxtLock), the copy, UnlockRect (return 0x6B5722); the
// texture goes into the EXTexture only after the loop, and a failed lock Releases it.
static const DWORD kRetLoadCreate1 = 0x006B54E6, kRetLoadCreate2 = 0x006B5538;
static const DWORD kTexInnerVt = 0x008AA380; // EXTexture inner vtable (the vt[7] this)
// vt[7] callers (their return addresses) named in the attribution
static const DWORD kRetAnimate = 0x006B590D, kRetBind = 0x006B5755, kRetSetFrame = 0x00658DAC, kRetSetImage = 0x00658DDC,
                   kRetAnimEvent = 0x0045A967; // SetFrame's caller: the animscript event SetTextureAnimFrame 0x45A930
// Tick timing: XApp vtable 0x6F86BC (the app object 0x912170 = [0x99033C]) slots 23 / 24, called by the tick body as
// `call [eax+0x5C]` (0x6141F3, update) and `call [eax+0x60]` (0x614213, render); both thiscall, no arguments
static const DWORD kSlotUpdate = 0x006F8718, kSlotRender = 0x006F871C;
static const DWORD kAppUpdate = 0x00458D10, kAppRender = 0x0060AF4F;
static const DWORD kRetTickUpdate = 0x006141F6; // return address of the tick body's update call: one per tick
static const DWORD kRateFloor = 0x0090C28C, kRateCeil = 0x0090C290, kRate = 0x0090C294; // limiter floor / ceiling / rate

// ---- Present / device HRESULTs (d3d9.h 9Ex values) ----
static const HRESULT kHrOccluded = (HRESULT)0x08760878L, kHrModeChanged = (HRESULT)0x08760877L;
static const HRESULT kHrHung = (HRESULT)0x88760874L, kHrRemoved = (HRESULT)0x88760870L;

// ---- hooked method types (d3d9.h parameter lists) ----
typedef HRESULT(STDMETHODCALLTYPE* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(STDMETHODCALLTYPE* CreateTexture_t)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                     IDirect3DTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateVolumeTexture_t)(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT,
                                                           D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateCubeTexture_t)(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                         IDirect3DCubeTexture9**, HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateVB_t)(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer9**,
                                                HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* CreateIB_t)(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**,
                                                HANDLE*);
typedef HRESULT(STDMETHODCALLTYPE* LockRect_t)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* UnlockRect_t)(IDirect3DTexture9*, UINT);
typedef ULONG(STDMETHODCALLTYPE* Release_t)(IDirect3DTexture9*);
typedef DWORD(__fastcall* AppFn_t)(void* app, void* edx); // XApp update / render (thiscall, no arguments)

// ---- private state ----
static IDirect3D9Ex* s_ex;      // D0 object (the game's IDirect3D9)
static IDirect3DDevice9* s_dev; // the Ex device (not AddRef'd: the game owns it); NULL when there is none
static IDirect3D9* s_plain;     // plain IDirect3D9 of the fallback path, kept for the rest of the run
// One entry per hooked device vtable: the hooks find theirs through *(void***)self, so a second vtable keeps its own
// originals and a device recreate (same vtable) never hooks twice.
struct VrDevVt {
    void** vt;
    Present_t oPresent;
    CreateTexture_t oTex;
    CreateVolumeTexture_t oVol;
    CreateCubeTexture_t oCube;
    CreateVB_t oVb;
    CreateIB_t oIb;
};
static VrDevVt s_devVt[4];
struct VrTexVt { void** vt; LockRect_t oLock; UnlockRect_t oUnlock; Release_t oRelease; };
// Entries are never cleared: the hooks in a texture vtable call the originals stored here for the rest of the process, and
// PatchSlot leaves *orig unwritten when a slot already holds the hook, so a cleared entry could not get them back.
static VrTexVt s_texVt[8];

// D2 tag on every remapped texture (SetPrivateData): the D3 shim acts only on tagged textures. ret = the create's return
// address; mode = the VRLM_* of the texture's create (dynamic for every create but the loader's); for loader creates
// with a readable game frame: caller = the vt[7] caller's return address, next = the return address one frame further,
// obj = the EXTexture, frames / fps = its image header, force = the vt[7] argument (0 when not read)
struct VrRemapTag {
    DWORD magic; DWORD fmt; UINT w, h, levels; DWORD ret;
    DWORD caller, next, obj; BYTE mode, frames, fps, force;
};
static const DWORD kVrTagMagic = 0x5652524D; // "VRRM"
static const GUID kVrRemapGuid = {0x6d2b4e1a, 0x93f7, 0x4c58, {0xa1, 0x0e, 0x5b, 0x7c, 0x22, 0x91, 0xd4, 0x3f}};
static DWORD s_siteBase[VRSITE_N]; // module base of g_vr.d3d.managedSites[i]

// D3 staged locks waiting for their unlock (keyed by the game's texture t; target = the texture whose lock holds the real
// bits: t itself, or the upload texture of a loader fill in upload mode)
struct VrPend {
    IDirect3DTexture9* t; UINT level;
    IDirect3DTexture9* target; UnlockRect_t oUnlock;
    BYTE* staging; BYTE* real;
    UINT realPitch, tight, rows;
    DWORD fmt; UINT w, h;
};
static VrPend s_pend[16];
static volatile LONG s_nPend;
static CRITICAL_SECTION s_shimCs;
static bool s_shimCsInit;

// A7 saved game state (valid while g_vr.size.gameXdSaved)
static DWORD s_sv11D0, s_sv11D4;
static float s_sv1100, s_sv1104;
static UINT s_svW, s_svH;

// S5 mirror window
static bool s_s5Pending;
static int s_s5Mirror = -1;
static bool s_s5LockSeen;
static bool s_s5Saved, s_s5Topmost;
static RECT s_s5Rect;
static bool s_s5NoWndLogged;

// S7
static bool s_s7On;

// Share test objects
static IDirect3DTexture9* s_shTex;
static IDirect3DQuery9* s_shQ;
static HANDLE s_shHandle;
static bool s_shWaiting;
static DWORD s_shFillTick;

// The runtime's sizes for the size lock: the headset session's (g_vr.xr while it starts or runs and has reported them),
// else the probe's pass-0 summary (copied under VrLock; the probe thread / the session own those structs). maxW / maxH =
// the larger view's maxImageRect (the clamp unless AllowAboveRuntimeMax); fromSession = the session's values.
struct VrSizeHint {
    bool recOk; UINT recW, recH; bool maxSwapOk; UINT maxSwapW, maxSwapH; bool maxOk; UINT maxW, maxH; bool fromSession;
};
static VrSizeHint s_hint;
static bool s_loopTick; // VrD3d9TickFromLoop: the next update call is the VR limiter's tick

// Misc
static bool s_x90Logged;    // "XD+0x90 ... lock dropped" once per lock stint
static UINT s_failRun;      // consecutive Reset calls where every attempt failed (log rate limit)
static bool s_d2SumPending; // D2 summary line at the next Present (after a size switch)
static bool s_inCreateEx;   // CreateDeviceEx is running (main thread)
static bool s_loadSeen;     // set by a loading flow, cleared by the next "level load" sample
static DWORD s_lastMap;

// Tick timing (device thread only; QPC, no allocation). Totals since the first Present on the Ex device; a window is the
// difference of two marks.
static LONGLONG s_tkFreq;          // QPC frequency; 0 until the first Present (nothing is counted before it)
static LONGLONG s_tkQ[VRTK_N];     // QPC ticks per part
static DWORD s_tkN[VRTK_N];        // calls per part
static DWORD s_tkTicks;            // update calls from the tick body
static DWORD s_tkFinal;            // remapped-texture Releases that returned 0
struct VrTkMark { LONGLONG at; LONGLONG q[VRTK_N]; DWORD n[VRTK_N]; DWORD ticks, finals; };
static VrTkMark s_tkWin, s_tk10;   // start of the published window / of the 10 s log window
static bool s_tkTried, s_tkHooked, s_tkRelHooked, s_tkRelFailed;
static char s_tkWhy[96];
static UINT s_tkWindows;

static inline LONGLONG VrTkNow() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
// Start of a timed call: 0 (not counted) off the device thread or before the first Present
static inline LONGLONG VrTkStart() { return (s_tkFreq && GetCurrentThreadId() == g_vr.d3d.devTid) ? VrTkNow() : 0; }
static inline void VrTkEnd(int k, LONGLONG t0) {
    if (!t0) return;
    s_tkQ[k] += VrTkNow() - t0;
    s_tkN[k]++;
}
static inline void VrTkAdd(int k, LONGLONG d) {
    s_tkQ[k] += d;
    s_tkN[k]++;
}

// LockMode (device thread only).
// Pool: upload textures (D3DPOOL_SYSTEMMEM) by description, each with an event query issued after its UpdateTexture. An
// entry is taken for a fill when it is not in one and its query answered S_OK to GetData(NULL, 0, 0) (no flush, never
// waits); with no such entry a new one is created while the pool is under VRUP_POOL entries and kVrUpPoolMaxBytes, else a
// one-shot upload texture serves that fill and is Released right after its UpdateTexture.
enum { VRUP_POOL = 32, VRUP_FLIGHT = 16, VRUP_REFUSED = 16, VRFRESH_N = 16 };
static const DWORD kVrUpPoolMaxBytes = 8u << 20;
struct VrUpEntry {
    IDirect3DTexture9* u; IDirect3DQuery9* done; DWORD fmt; UINT w, h, levels; DWORD bytes, lastUse; bool inFill, issued;
};
static VrUpEntry s_up[VRUP_POOL];
static DWORD s_upBytes;
// Flights: upload-mode textures between their create and the UpdateTexture after the last level's unlock (pool = the
// pool entry of u, -1 = one-shot; lockMask = levels in a lock, doneMask = levels unlocked)
struct VrFlight { IDirect3DTexture9* t; IDirect3DTexture9* u; int pool; DWORD fmt; UINT w, h, levels; DWORD lockMask, doneMask; };
static VrFlight s_fl[VRUP_FLIGHT];
static UINT s_flN;
// Descriptions whose UpdateTexture failed: their later creates are dynamic
struct VrUpDesc { DWORD fmt; UINT w, h, levels; };
static VrUpDesc s_upRefused[VRUP_REFUSED];
static UINT s_upRefusedN;
// Remapped textures created on the device thread that have not been locked yet (first lock of a texture)
static IDirect3DTexture9* s_fresh[VRFRESH_N];
static UINT s_freshNext;
static UINT s_lmLast = 0xFFFFFFFFu; // the LockMode of the last loader create (log on change)
// Loader gate (kVrLoadSigs + the EXTexture vtable data; evaluated with the gates)
static bool s_ldOk;
static char s_ldWhy[96];
// Attribution capture: the naked entry thunk in device slot 23 records ebp and esp (= the return-address slot) of
// CreateTexture calls made on s_crTid (the device thread); the hook reads and clears them.
static DWORD s_crTid, s_crEbp, s_crEsp;

// Lock attribution accumulators (device thread, QPC): [0] = the published window (about 1 s), [1] = the 10 s log window
enum { VRLK_SITE_SLOTS = 32, VRLK_CR_SLOTS = 32 };
struct VrLkSite { DWORD ret, n, firstN; LONGLONG q, maxQ, firstQ; };
struct VrLkCr {
    DWORD caller, next, creates, locks, firstN, finals; LONGLONG createQ, lockQ, firstQ;
    DWORD fmt; UINT w, h, levels; BYTE frames, fps; DWORD obj;
};
struct VrLkAcc {
    VrLkSite site[VRLK_SITE_SLOTS];
    VrLkCr cr[VRLK_CR_SLOTS];
    DWORD levelN[VRLK_LEVELS]; LONGLONG levelQ[VRLK_LEVELS];
    DWORD tickFirstN, restN; LONGLONG tickFirstQ, restQ;
    DWORD uploads; LONGLONG uploadQ;
    DWORD uploadFails, oneShots, fallbacks, lateRefused, discards, attribMiss;
};
static VrLkAcc s_lk[2];
static DWORD s_lkTick; // s_tkTicks at the last timed texture lock (a different value = the first lock of a tick)

// ============================================================================================
// Small helpers
// ============================================================================================
static void VrCopy(char* dst, size_t cap, const char* src) { _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : ""); }

// String fields of g_vr are written under VrLock (other threads copy them through VrSnapshot).
static void VrSetText(char* field, size_t cap, const char* text) {
    VrLock();
    VrCopy(field, cap, text);
    VrUnlock();
}

static UINT VrAlignUp(UINT v) { return (v + (kVrAlign - 1)) & ~(kVrAlign - 1); }

static bool VrReadDword(DWORD addr, DWORD* out) {
    __try {
        if (!Readable((const void*)addr, 4)) return false;
        *out = Rd(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool VrReadByte(DWORD addr, BYTE* out) {
    __try {
        if (!Readable((const void*)addr, 1)) return false;
        *out = *(const volatile BYTE*)addr;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool VrXdBase(DWORD* xd) {
    DWORD x = 0;
    if (!VrReadDword(kXdPtr, &x) || !x || !Readable((const void*)x, kXdSize)) return false;
    *xd = x;
    return true;
}

static bool VrReadXd90(BYTE* b) {
    DWORD xd = 0;
    return VrXdBase(&xd) && VrReadByte(xd + 0x90, b);
}

// XD u16 +0x0A / +0x0C = the size the game's consumers read
static bool VrXdSize(UINT* w, UINT* h) {
    DWORD xd = 0;
    if (!VrXdBase(&xd)) return false;
    __try {
        *w = *(const volatile WORD*)(xd + 0x0A);
        *h = *(const volatile WORD*)(xd + 0x0C);
        return *w && *h;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// S3 byte [[0x99033C]+0x94]; *at = its address
static bool VrReadS3(BYTE* b, DWORD* at) {
    DWORD app = 0;
    if (!VrReadDword(kAppPtr, &app) || !app) return false;
    *at = app + 0x94;
    return VrReadByte(*at, b);
}

static bool VrWriteS3(DWORD at) {
    __try {
        if (!Readable((const void*)at, 1)) return false;
        *(volatile BYTE*)at = 1;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static int VrFlowRaw() {
    __try {
        return GameFlowId();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// "<module>+0x<offset>" for a code address (module base name; "?" outside any module)
static void VrModuleOf(DWORD addr, char* name, size_t cap, DWORD* base) {
    HMODULE m = NULL;
    wchar_t path[MAX_PATH];
    *base = 0;
    VrCopy(name, cap, "?");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)addr, &m) || !m)
        return;
    *base = (DWORD)m;
    const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    const wchar_t* slash = wcsrchr(path, L'\\');
    const wchar_t* file = slash ? slash + 1 : path;
    if (!WideCharToMultiByte(CP_UTF8, 0, file, -1, name, (int)cap, NULL, NULL)) VrCopy(name, cap, "?");
    name[cap - 1] = 0;
}

static void VrCallerText(DWORD ret, char* buf, size_t cap) {
    char mod[32];
    DWORD base = 0;
    VrModuleOf(ret, mod, sizeof(mod), &base);
    if (base) _snprintf_s(buf, cap, _TRUNCATE, "%s+0x%X", mod, ret - base);
    else _snprintf_s(buf, cap, _TRUNCATE, "0x%08X", ret);
}

static void VrSlotWrite(void** vt, int idx, void* val) {
    DWORD old;
    if (!VirtualProtect(&vt[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return;
    vt[idx] = val;
    VirtualProtect(&vt[idx], sizeof(void*), old, &old);
}

// Swap a dword only if it holds `expect` (*cur = the value found)
static bool VrSwapDword(DWORD addr, DWORD expect, DWORD val, DWORD* cur) {
    DWORD old;
    *cur = 0;
    if (!VirtualProtect((void*)addr, 4, PAGE_READWRITE, &old)) return false;
    const LONG prev = InterlockedCompareExchange((volatile LONG*)addr, (LONG)val, (LONG)expect);
    VirtualProtect((void*)addr, 4, old, &old);
    *cur = (DWORD)prev;
    return (DWORD)prev == expect;
}

static void VrHintCopy() {
    VrSizeHint h;
    memset(&h, 0, sizeof(h));
    VrLock();
    const VrXrStatus& x = g_vr.xr;
    if (x.sizeKnown && (x.phase == VRXP_BRINGUP || x.phase == VRXP_SESSION)) {
        h.fromSession = true;
        h.recOk = x.recW && x.recH;
        h.recW = x.recW;
        h.recH = x.recH;
        h.maxSwapOk = x.maxSwapW && x.maxSwapH;
        h.maxSwapW = x.maxSwapW;
        h.maxSwapH = x.maxSwapH;
        h.maxOk = x.maxW && x.maxH;
        h.maxW = x.maxW;
        h.maxH = x.maxH;
    } else {
        const VrProbeStatus& p = g_vr.probe;
        h.recOk = p.recOk;
        h.recW = p.recW;
        h.recH = p.recH;
        h.maxSwapOk = p.maxSwapOk;
        h.maxSwapW = p.maxSwapW;
        h.maxSwapH = p.maxSwapH;
        const VrProbePass& q = p.pass[0];
        const int nv = q.nViews < VRVIEW_N ? q.nViews : VRVIEW_N;
        for (int i = 0; i < nv && q.systemOk; i++) { // the larger of the views
            if (q.views[i].maxW > h.maxW) h.maxW = q.views[i].maxW;
            if (q.views[i].maxH > h.maxH) h.maxH = q.views[i].maxH;
        }
        h.maxOk = h.maxW && h.maxH;
    }
    VrUnlock();
    s_hint = h;
}

// ============================================================================================
// A1. Signatures and gates
// ============================================================================================
struct VrSig { const char* name; DWORD addr; const char* bytes; int gate; };
static const VrSig kVrSigs[] = {
    {"VR_D0_Create9Call", 0x00614041, "6A 20 E8 B2 D0 0B 00", VRG_EX},
    {"VR_D1_EntryCalc", 0x00653C24, "8B F1 8B BE 10 11 00 00 69 FF F0 05 00 00 03 BE 0C 11 00 00 89 45 F8", VRG_EX},
    {"VR_D1_PpLea", 0x00653CFA, "8D 9F AC 05 00 00 BF C8 B6 99 00", VRG_EX},
    {"VR_D1_CreateCall", 0x00653D16, "FF B6 10 11 00 00 50 FF 51 40 50 89 45 F4 E8 68 E4 00 00", VRG_EX},
    {"VR_D1_CreateRetry", 0x00653D49, "FF B6 10 11 00 00 50 FF 51 40 50 89 45 F4 E8 35 E4 00 00", VRG_EX},
    {"VR_D6_OldRelease", 0x00653C3B, "A1 C8 B6 99 00 85 C0 74 14 8B 08 50 FF 51 08", VRG_EX},
    {"VR_D4_PresentTest", 0x006510F5, "FF 51 44 8B F8 81 FF 68 08 76 88 75 15", VRG_EX},
    {"VR_D5_RecoveryReset", 0x00652FE3,
     "8B 86 10 11 00 00 8B 0D C8 B6 99 00 69 C0 F0 05 00 00 03 86 0C 11 00 00 8B 11 05 AC 05 00 00 50 51 FF 52 40", VRG_EX},
    {"VR_D5_WindowedReset", 0x00653FA1, "81 C7 AC 05 00 00 57 50 FF 51 40", VRG_EX},
    {"VR_D2_Tex65114B", 0x0065113B, "6A 01 6A 19 56 6A 01 6A 08 6A 08 8B F9 8B 08 50 FF 51 5C", VRG_EX},
    {"VR_D2_Tex6526E7", 0x006526CF, "6A 01 6A 19 57 6A 01 BE 00 01 00 00 56 68 80 00 00 00 89 4D EC 8B 08 50 FF 51 5C", VRG_EX},
    {"VR_D2_Tex69EC6D", 0x0069EC5A, "57 68 5C A2 AA 00 6A 01 6A 15 57 6A 01 FF 76 04 FF 36 50 FF 51 5C", VRG_EX},
    {"VR_D2_Tex6B54E3", 0x006B54DD, "FF 35 C8 B6 99 00 FF 52 5C", VRG_EX},
    {"VR_D2_Tex6B5535", 0x006B551F, "53 6A 01 FF 34 8D B4 01 91", VRG_EX},
    {"VR_D2_Ib692F7E", 0x00692F74, "6A 01 6A 65 6A 08 03 D2 52 50 FF 51 6C", VRG_EX},
    {"VR_D2_Ib6AFED5", 0x006AFEC9, "6A 01 6A 65 6A 08 68 90 5F 01 00 56 FF 50 6C", VRG_EX},
    {"VR_D3_WhiteLock", 0x0065115B, "56 56 8D 55 F4 52 56 50 FF 51 4C 85 C0 74 0B 8B 45 FC", VRG_EX},
    {"VR_D3_WhiteFill", 0x00651175, "68 80 00 00 00 68 FF 00 00 00 FF 75 F8 E8", VRG_EX},
    {"VR_D3_DxtLock", 0x006B55DE, "6A 00 6A 00 8D 55 E4 52 FF 75 FC 50 FF 51 4C 85 C0 0F 85 42 01 00 00", VRG_EX},
    {"VR_D3_DxtCopy", 0x006B5695, "8B 45 E0 0F AF 45 DC 80 3D A1 05 99 00 01", VRG_EX},
    {"VR_S1_PostCreateCopy", 0x00653DA5, "8B 86 A8 11 00 00 80 F9 01 66 89 46 04", VRG_LOCK},
    {"VR_S2_SetModeHead", 0x006545A0, "55 8B EC 8B 45 08 53 56 57 8B D9 80 BB 90 00 00 00 01", VRG_LOCK},
    {"VR_S4_SetRect", 0x006217B1, "8B 44 24 04 8B 10 89 51 18 8B 50 04 89 51 1C 8B 50 08 89 51 20 8B 40 0C 89 41 24", VRG_LOCK},
    {"VR_S4_GameWndCentre", 0x005A90AA,
     "F3 0F 2A 46 20 F3 0F 2A 56 24 F3 0F 5A C8 F2 0F 10 05 08 27 6F 00 C7 46 78 00 00 00 80 F2 0F 59 C8 F3 0F 5A D2 "
     "F2 0F 59 D0 F2 0F 5A C9 F2 0F 5A C2 F3 0F 11 4E 68 F3 0F 11 46 6C", VRG_LOCK},
    {"VR_S4_ListWalk", 0x00638FD0, "56 8B F1 8B 4E 1C 85 C9 74 0C 6A 00 68 EB 8A 63 00 E8 CD B5 FD FF", VRG_LOCK},
    {"VR_S4_ListIter", 0x006145B3, "85 C9 56 74 18 FF 74 24 0C 8B 71 04 51 FF 54 24 10", VRG_LOCK},
    {"VR_S3_LoopFlag", 0x00613ADE, "8D BE 94 00 00 00 80 3F 01 75 13 8B 0D EC B5 99 00 E8 01 F4 03 00 3C 01 75 1C 88 1F", VRG_SWITCH},
    {"VR_S3_RecoveryTCL", 0x00652EF5, "A1 C8 B6 99 00 53 56 57 8B F1 8B 08 50 33 FF FF 51 0C", VRG_SWITCH},
    {"VR_S3_PresentWriter", 0x00651102, "A1 3C 03 99 00 C6 80 94 00 00 00 01", VRG_SWITCH},
    {"VR_S3_MovieCtor", 0x0069ECDE, "8B F1 89 35 58 A2 AA 00", VRG_SWITCH},
    {"VR_S7_Caller", 0x0045872E,
     "8B 06 8D 4C 24 18 33 DB 66 89 54 24 1C 66 89 54 24 22 8B 50 0C 51 8B CE C6 44 24 30 01 88 5C 24 31 66 C7 44 24 28 "
     "18 00 66 C7 44 24 2A 01 00 89 5C 24 2C FF D2", VRG_S7},
    {"VR_T_TickBody", 0x006141DA,
     "BB E8 75 AA 00 8B CB E8 E2 A9 08 00 6A 01 8B CB E8 3A 67 06 00 8B 06 8B CE FF 50 5C 8B 0D EC B5 99 00 8B 01 FF 50 34 "
     "A1 3C 03 99 00 80 B8 94 00 00 00 00 75 07 8B 06 8B CE FF 50 60", VRG_TICK},
    {"VR_T_Update", 0x00458D10, "56 8B F1 E8 30 21 1B 00 80 7E 6C 00 5E 75 05 E8 2C D5 05 00 A1 84 27 91 00", VRG_TICK},
    {"VR_T_UpdateRet", 0x00458D42, "80 B8 2D 0A 00 00 00 74 07 C6 80 2D 0A 00 00 00 C3", VRG_TICK},
    {"VR_T_Render", 0x0060AF4F, "56 8B 35 EC B5 99 00 8B 06 8B CE FF 50 2C 8B CE E8 6C E0 02 00 8B 06 8B CE 5E FF 60 30", VRG_TICK},
    {"VR_T_RateSet", 0x0060B137, "55 8B EC 8B 45 08 85 C0 89 45 08 DB 45 08 A3 94 C2 90 00", VRG_TICK},
    {"VR_T_RateFloor", 0x00614180, "8B 0D 8C C2 90 00 6A 00 8B D9 53", VRG_TICK},
};

// Loader gate (LockMode upload / discard and the lock attribution; not a VRG_* gate): VRG_EX + these signatures + the
// EXTexture vtable data. Entry / PushEbx / PushEdi / Create1 / Create2 = the frame that puts the return-address slot at
// ebp - 0x70 at both creates and the EXTexture at [ebp-0x14]; FillHead / LevelDesc / UnlockLoop = every level 0..n-1
// locked once in order, the texture stored after the loop; the call sites name the vt[7] callers.
struct VrLoadSig { const char* name; DWORD addr; const char* bytes; };
static const VrLoadSig kVrLoadSigs[] = {
    {"VR_L_Entry", 0x006B5411, "55 8B EC 83 EC 3C A1 EC B5 99 00 80 B8 B4 0A 00 00 00 56 8B F1 89 75 EC 0F 85 8A 01 00 00"},
    {"VR_L_PushEbx", 0x006B542F,
     "53 33 DB 39 1D C8 B6 99 00 0F 84 7A 01 00 00 39 5E 2C 74 11 38 5D 08 0F 84 6C 01 00 00 8D 4E F4 8B 01 FF 50 04"},
    {"VR_L_PushEdi", 0x006B5478,
     "8B 76 04 3B F3 0F 84 35 01 00 00 57 8B 7E 0C 3B FB 89 7D F4 0F 84 25 01 00 00 83 7F 1C FF 75 04 8B F7 EB 09 8B CF "
     "E8 BF 26 00 00 8B F0"},
    {"VR_L_Create1", 0x006B54A5,
     "3B F3 0F 84 0A 01 00 00 0F B6 46 13 0F B6 4E 12 53 8B 15 C8 B6 99 00 8B 12 8D 5D 08 53 6A 01 FF 34 85 B4 01 91 00 "
     "0F B7 46 02 6A 00 0F B7 C0 51 50 0F B7 06 0F B7 C0 50 FF 35 C8 B6 99 00 FF 52 5C 85 C0"},
    {"VR_L_Create2", 0x006B550F,
     "0F B6 4E 13 A1 C8 B6 99 00 8B 38 6A 00 8D 5D 08 53 6A 01 FF 34 8D B4 01 91 00 0F B6 4E 12 6A 00 51 FF 75 F0 52 50 "
     "FF 57 5C 85 C0"},
    {"VR_L_FillHead", 0x006B55A7, "83 65 FC 00 80 7E 12 00 77 10 8B 45 08 89 43 2C"},
    {"VR_L_LevelDesc", 0x006B55C1, "8B 45 08 8B 08 8D 55 C4 52 FF 75 FC 50 FF 51 44 85 C0 8B 45 08 8B 08 0F 85 5E 01 00 00"},
    {"VR_L_UnlockLoop", 0x006B5716, "8B 45 08 FF 75 FC 8B 08 50 FF 51 50 0F B6 46 12 FF 45 FC 39 45 FC 0F 82 8C FE FF FF"},
    {"VR_L_AnimateCall", 0x006B58F5, "FE 46 10 8A 46 10 3A 47 0C 72 04 C6 46 10 00 8B 06 6A 01 8B CE FF 50 1C"},
    {"VR_L_BindCall", 0x006B5745, "56 8B F1 83 7E 2C 00 75 07 8B 06 6A 00 FF 50 1C FF 76 2C 8B 0D EC B5 99 00 E8 40 BA F9 FF"},
    {"VR_L_SetFrameCall", 0x00658DA5, "8B 01 6A 01 FF 50 1C 5E 5F C9 C2 04 00"},
    {"VR_L_SetImageCall", 0x00658DB2,
     "56 57 8B 7C 24 0C 85 FF 75 04 33 F6 EB 03 8B 77 0C 39 71 08 89 79 04 0F 95 C0 08 44 24 10 FF 74 24 10 8B 01 89 71 08 "
     "FF 50 1C 5F 5E C2 08 00"},
    {"VR_L_AnimEvent", 0x0045A959, "F3 0F 2C 4E 1C 51 8D 48 0C E8 A9 E3 1F 00"},
};
// EXTexture vtable data the gate checks: inner vtable 0x8AA380 slots 3 (Bind), 4 (Animate), 7 (the loader); outer vtable
// 0x8AA3A4 slot 1 (releases the D3D texture)
static const DWORD kLoadVtData[4][2] = {
    {0x008AA38C, 0x006B5745}, {0x008AA390, 0x006B5788}, {0x008AA39C, 0x006B5411}, {0x008AA3A8, 0x006B52C1}};

// Main thread, from VrEvalGates: s_ldOk / s_ldWhy, published as g_vr.d3d.loaderGateOk / loaderGateWhy, one log line
static void VrLoaderGateEval(const VrGate& ex) {
    char why[96] = "";
    if (!ex.ok) _snprintf_s(why, sizeof(why), _TRUNCATE, "gate EX refused (%s)", ex.why);
    for (size_t i = 0; i < sizeof(kVrLoadSigs) / sizeof(kVrLoadSigs[0]); i++) {
        const VrLoadSig& s = kVrLoadSigs[i];
        if (BytesAt(s.addr, s.bytes)) continue;
        VrLog("vr-d3d9: sig MISMATCH %s @0x%08X", s.name, s.addr);
        if (!why[0]) _snprintf_s(why, sizeof(why), _TRUNCATE, "signature %s mismatch", s.name);
    }
    for (int i = 0; i < 4 && !why[0]; i++) {
        DWORD v = 0;
        if (!VrReadDword(kLoadVtData[i][0], &v) || v != kLoadVtData[i][1])
            _snprintf_s(why, sizeof(why), _TRUNCATE, "EXTexture vtable dword 0x%08X = 0x%08X (not 0x%08X)", kLoadVtData[i][0],
                        v, kLoadVtData[i][1]);
    }
    s_ldOk = !why[0];
    VrCopy(s_ldWhy, sizeof(s_ldWhy), why);
    VrLock();
    g_vr.d3d.loaderGateOk = s_ldOk;
    VrCopy(g_vr.d3d.loaderGateWhy, sizeof(g_vr.d3d.loaderGateWhy), why);
    VrUnlock();
    if (s_ldOk) VrLog("vr-d3d9: loader gate (LockMode, lock attribution): ok");
    else VrLog("vr-d3d9: loader gate (LockMode, lock attribution): REFUSED (%s): every texture dynamic, no attribution", why);
}

static DWORD __fastcall VrHook_AppUpdate(void* app, void* edx);
static DWORD __fastcall VrHook_AppRender(void* app, void* edx);

static char __fastcall VrStub_SetMode(void* xd, void* edx, const BYTE* mode);

// Main thread, once in VrD3d9Create. EX = known build + EX sigs; LOCK = EX + LOCK sigs; SWITCH = LOCK + SWITCH sigs + app
// pointer; S7 = S7 sig + the slot holds SetMode or the stub; TICK = EX + TICK sigs + the app vtable slots hold update /
// render or the timing hooks.
static void VrEvalGates() {
    VrGate g[VRG_COUNT];
    memset(g, 0, sizeof(g));
    bool sigOk[VRG_COUNT];
    for (int i = 0; i < VRG_COUNT; i++) sigOk[i] = true;
    char sigWhy[VRG_COUNT][96];
    memset(sigWhy, 0, sizeof(sigWhy));
    for (size_t i = 0; i < sizeof(kVrSigs) / sizeof(kVrSigs[0]); i++) {
        const VrSig& s = kVrSigs[i];
        if (BytesAt(s.addr, s.bytes)) continue;
        VrLog("vr-d3d9: sig MISMATCH %s @0x%08X", s.name, s.addr);
        if (sigOk[s.gate]) _snprintf_s(sigWhy[s.gate], 96, _TRUNCATE, "signature %s mismatch", s.name);
        sigOk[s.gate] = false;
    }
    if (!IsKnownBuild()) VrCopy(g[VRG_EX].why, 96, "build not recognised");
    else if (!sigOk[VRG_EX]) VrCopy(g[VRG_EX].why, 96, sigWhy[VRG_EX]);
    else g[VRG_EX].ok = true;
    if (!g[VRG_EX].ok) VrCopy(g[VRG_LOCK].why, 96, g[VRG_EX].why);
    else if (!sigOk[VRG_LOCK]) VrCopy(g[VRG_LOCK].why, 96, sigWhy[VRG_LOCK]);
    else g[VRG_LOCK].ok = true;
    DWORD app = 0;
    if (!g[VRG_LOCK].ok) VrCopy(g[VRG_SWITCH].why, 96, g[VRG_LOCK].why);
    else if (!sigOk[VRG_SWITCH]) VrCopy(g[VRG_SWITCH].why, 96, sigWhy[VRG_SWITCH]);
    else if (!VrReadDword(kAppPtr, &app) || !app) VrCopy(g[VRG_SWITCH].why, 96, "app pointer [0x99033C] unreadable");
    else g[VRG_SWITCH].ok = true;
    DWORD slot = 0;
    const bool slotOk = VrReadDword(kS7Slot, &slot) && (slot == kSetMode || slot == (DWORD)&VrStub_SetMode);
    if (!sigOk[VRG_S7]) VrCopy(g[VRG_S7].why, 96, sigWhy[VRG_S7]);
    else if (!slotOk) _snprintf_s(g[VRG_S7].why, 96, _TRUNCATE, "XD vt[3] slot 0x6F84D8 = 0x%08X (not SetMode)", slot);
    else g[VRG_S7].ok = true;
    DWORD su = 0, sr = 0;
    const bool upOk = VrReadDword(kSlotUpdate, &su) && (su == kAppUpdate || su == (DWORD)&VrHook_AppUpdate);
    const bool rdOk = VrReadDword(kSlotRender, &sr) && (sr == kAppRender || sr == (DWORD)&VrHook_AppRender);
    if (!g[VRG_EX].ok) VrCopy(g[VRG_TICK].why, 96, g[VRG_EX].why);
    else if (!sigOk[VRG_TICK]) VrCopy(g[VRG_TICK].why, 96, sigWhy[VRG_TICK]);
    else if (!upOk) _snprintf_s(g[VRG_TICK].why, 96, _TRUNCATE, "app vtable slot 0x6F8718 = 0x%08X (not update)", su);
    else if (!rdOk) _snprintf_s(g[VRG_TICK].why, 96, _TRUNCATE, "app vtable slot 0x6F871C = 0x%08X (not render)", sr);
    else g[VRG_TICK].ok = true;
    VrLock();
    memcpy(g_vr.gate, g, sizeof(g));
    VrUnlock();
    char t[VRG_COUNT][112];
    for (int i = 0; i < VRG_COUNT; i++) {
        if (g[i].ok) VrCopy(t[i], sizeof(t[i]), "ok");
        else _snprintf_s(t[i], sizeof(t[i]), _TRUNCATE, "REFUSED (%s)", g[i].why);
    }
    VrLog("vr-d3d9: gates: EX %s, LOCK %s, SWITCH %s, S7 %s, TICK %s", t[VRG_EX], t[VRG_LOCK], t[VRG_SWITCH], t[VRG_S7],
          t[VRG_TICK]);
    VrLoaderGateEval(g[VRG_EX]);
}

// ============================================================================================
// A2. D0: the IDirect3D9Ex object
// ============================================================================================
IDirect3D9* VrD3d9Create(UINT sdk, FARPROC create9Ex) {
    if (!g_vr.cfg.enabled) return NULL;
    if (s_ex) { // only the game's own call (0x614041) gets the Ex object
        VrLog("vr-d3d9: D0 another Direct3DCreate9(%u) call: plain object for that caller", sdk);
        return NULL;
    }
    if (!s_shimCsInit) {
        InitializeCriticalSection(&s_shimCs);
        s_shimCsInit = true;
    }
    VrEvalGates();
    char why[128];
    if (!g_vr.gate[VRG_EX].ok) {
        _snprintf_s(why, sizeof(why), _TRUNCATE, "Ex conversion refused: %s", g_vr.gate[VRG_EX].why);
        VrSetText(g_vr.d3d.exWhy, sizeof(g_vr.d3d.exWhy), why);
        VrLog("vr-d3d9: D0 refused: %s (plain Direct3DCreate9, VR off this run)", why);
        return NULL;
    }
    if (!create9Ex) {
        VrSetText(g_vr.d3d.exWhy, sizeof(g_vr.d3d.exWhy), "d3d9.dll has no Direct3DCreate9Ex");
        VrLog("vr-d3d9: D0 refused: d3d9.dll has no Direct3DCreate9Ex");
        return NULL;
    }
    IDirect3D9Ex* ex = NULL;
    const HRESULT hr = ((HRESULT(WINAPI*)(UINT, IDirect3D9Ex**))create9Ex)(sdk, &ex);
    VrLog("vr-d3d9: D0 Direct3DCreate9Ex(%u) -> 0x%08X (%p)", sdk, (unsigned)hr, ex);
    if (FAILED(hr) || !ex) {
        _snprintf_s(why, sizeof(why), _TRUNCATE, "Direct3DCreate9Ex failed (0x%08X): plain Direct3DCreate9", (unsigned)hr);
        VrSetText(g_vr.d3d.exWhy, sizeof(g_vr.d3d.exWhy), why);
        return NULL;
    }
    s_ex = ex;
    const UINT n = ex->GetAdapterCount();
    VrLock();
    g_vr.d3d.exObject = true;
    g_vr.d3d.adapterCount = n;
    g_vr.d3d.exWhy[0] = 0;
    VrUnlock();
    return (IDirect3D9*)ex;
}

bool VrD3d9IsExObject(IDirect3D9* d3d) { return s_ex && d3d == (IDirect3D9*)s_ex; }
bool VrD3d9OwnsDevice(IDirect3DDevice9* dev) { return s_dev && dev == s_dev; }

// ============================================================================================
// A7. XD size fields: save / restore / lock writes / snapshot
// ============================================================================================
struct VrXdVals { DWORD d11A8, d11AC, d11D0, d11D4; float f1100, f1104; bool u16; WORD w, h; };
struct VrXdSnap { bool ok; WORD x04, x06, x0A, x0C; DWORD d11A8, d11AC, d11D0, d11D4; float f1100, f1104; BYTE b90; };

// 1 = written, 0 = XD unreadable, -1 = byte XD+0x90 != 0 with check90 (nothing written; *b90 = the byte)
static int VrXdWrite(const VrXdVals* v, bool check90, BYTE* b90) {
    __try {
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)xd, kXdSize)) return 0;
        const BYTE b = *(const volatile BYTE*)(xd + 0x90);
        if (b90) *b90 = b;
        if (check90 && b != 0) return -1;
        *(volatile DWORD*)(xd + 0x11A8) = v->d11A8;
        *(volatile DWORD*)(xd + 0x11AC) = v->d11AC;
        *(volatile DWORD*)(xd + 0x11D0) = v->d11D0;
        *(volatile DWORD*)(xd + 0x11D4) = v->d11D4;
        *(volatile float*)(xd + 0x1100) = v->f1100;
        *(volatile float*)(xd + 0x1104) = v->f1104;
        if (v->u16) {
            *(volatile WORD*)(xd + 0x04) = v->w;
            *(volatile WORD*)(xd + 0x0A) = v->w;
            *(volatile WORD*)(xd + 0x06) = v->h;
            *(volatile WORD*)(xd + 0x0C) = v->h;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void VrXdRead(VrXdSnap* s) {
    memset(s, 0, sizeof(*s));
    __try {
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)xd, kXdSize)) return;
        s->x04 = *(const volatile WORD*)(xd + 0x04);
        s->x06 = *(const volatile WORD*)(xd + 0x06);
        s->x0A = *(const volatile WORD*)(xd + 0x0A);
        s->x0C = *(const volatile WORD*)(xd + 0x0C);
        s->d11A8 = Rd(xd + 0x11A8);
        s->d11AC = Rd(xd + 0x11AC);
        s->d11D0 = Rd(xd + 0x11D0);
        s->d11D4 = Rd(xd + 0x11D4);
        s->f1100 = *(const volatile float*)(xd + 0x1100);
        s->f1104 = *(const volatile float*)(xd + 0x1104);
        s->b90 = *(const volatile BYTE*)(xd + 0x90);
        s->ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s->ok = false;
    }
}

// Size-lock writes: XD+0x11A8/+0x11AC and +0x11D0/+0x11D4 = w/h, floats +0x1100/+0x1104 = w/2, h/2, and with u16too the
// words +0x04/+0x0A = w, +0x06/+0x0C = h (Reset path: the recovery runs no post-create copy). Refused (false, nothing
// written) while byte XD+0x90 != 0: the game's windowed mode reads other size fields, so the lock is never half-applied.
static bool VrWriteXdLock(UINT w, UINT h, bool u16too) {
    VrXdVals v = {w, h, w, h, w * 0.5f, h * 0.5f, u16too, (WORD)w, (WORD)h};
    BYTE b90 = 0;
    const int r = VrXdWrite(&v, true, &b90);
    if (r == 1) return true;
    if (r == 0) VrLog("vr-size: XD [0x99B5EC] unreadable: lock write skipped");
    else VrLog("vr-size: XD+0x90 = %u (game windowed mode): lock write skipped", b90);
    return false;
}

// Unlocked -> locked transition: the game's own values of the fields the lock overwrites
static bool VrSaveGameState() {
    VrXdSnap s;
    VrXdRead(&s);
    if (!s.ok) {
        VrLog("vr-size: XD [0x99B5EC] unreadable: save skipped");
        return false;
    }
    s_sv11D0 = s.d11D0;
    s_sv11D4 = s.d11D4;
    s_sv1100 = s.f1100;
    s_sv1104 = s.f1104;
    s_svW = g_vr.size.gameW;
    s_svH = g_vr.size.gameH;
    VrLock();
    g_vr.size.gameXdSaved = true;
    VrUnlock();
    return true;
}

// An attempt that leaves a lock stint: the saved values back (sizes = the game size)
static bool VrRestoreGameXd() {
    if (!g_vr.size.gameXdSaved) return false;
    VrXdVals v = {s_svW, s_svH, s_sv11D0, s_sv11D4, s_sv1100, s_sv1104, true, (WORD)s_svW, (WORD)s_svH};
    if (VrXdWrite(&v, false, NULL) == 1) return true;
    VrLog("vr-size: XD [0x99B5EC] unreadable: restore skipped");
    return false;
}

// D1 pass 2a (a recreate with the lock off retries the previous back-buffer size): the game's SetMode stored the size that
// failed in XD+0x11A8/+0x11AC (read by the post-create copy 0x653DA5) and +0x1100/+0x1104, and its Options caller sizes
// XGameWnd from +0x11D0/+0x11D4 after the create (0x458794). Those fields get the retry size, so every XD consumer matches
// the back buffer. *undo = the values before the write. false = nothing written: XD unreadable, or byte XD+0x90 != 0 (the
// game's windowed mode reads other size fields).
static bool VrXdRetryWrite(UINT w, UINT h, VrXdVals* undo) {
    VrXdSnap s;
    VrXdRead(&s);
    const VrXdVals v = {w, h, w, h, w * 0.5f, h * 0.5f, false, 0, 0};
    BYTE b90 = 0;
    const int r = s.ok ? VrXdWrite(&v, true, &b90) : 0;
    if (r == 0) VrLog("vr-d3d9: D1 retry at the previous size skipped: XD [0x99B5EC] unreadable");
    else if (r < 0) VrLog("vr-d3d9: D1 retry at the previous size skipped: XD+0x90 = %u (game windowed mode)", b90);
    if (r != 1) return false;
    const VrXdVals u = {s.d11A8, s.d11AC, s.d11D0, s.d11D4, s.f1100, s.f1104, false, 0, 0};
    *undo = u;
    return true;
}

static void VrXdRetryUndo(const VrXdVals* undo) {
    if (VrXdWrite(undo, false, NULL) != 1) VrLog("vr-d3d9: D1 XD size fields not restored: XD [0x99B5EC] unreadable");
}

static void VrReadXd() {
    VrXdSnap s;
    VrXdRead(&s);
    VrLock();
    g_vr.size.xdOk = s.ok;
    g_vr.size.xd04 = s.x04;
    g_vr.size.xd06 = s.x06;
    g_vr.size.xd0A = s.x0A;
    g_vr.size.xd0C = s.x0C;
    g_vr.size.xd11A8 = s.d11A8;
    g_vr.size.xd11AC = s.d11AC;
    g_vr.size.xd11D0 = s.d11D0;
    g_vr.size.xd11D4 = s.d11D4;
    g_vr.size.xd1100 = s.f1100;
    g_vr.size.xd1104 = s.f1104;
    g_vr.size.xd90 = s.b90;
    VrUnlock();
}

// ============================================================================================
// A10. S7 Options-resolution block
// ============================================================================================
// Replaces XDisplay::SetMode (XD vt[3]) while the size lock is on: thiscall(mode*) with `ret 4` and AL = 1, as the
// caller 0x458761 expects. The mode stays as it is; XD+0x11D0/+0x11D4 get the lock size, so the caller's SetRect that
// follows (0x458794) keeps the lock size.
static bool VrS7Body(const BYTE* mode, WORD* w, WORD* h) {
    __try {
        *w = *(const volatile WORD*)(mode + 6);
        *h = *(const volatile WORD*)(mode + 8);
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)xd, kXdSize)) return false;
        *(volatile DWORD*)(xd + 0x11D0) = g_vr.size.lockW;
        *(volatile DWORD*)(xd + 0x11D4) = g_vr.size.lockH;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static char __fastcall VrStub_SetMode(void* xd, void* edx, const BYTE* mode) {
    (void)xd;
    (void)edx;
    WORD w = 0, h = 0;
    const bool ok = VrS7Body(mode, &w, &h);
    VrLock();
    g_vr.size.s7Blocked++;
    g_vr.size.s7LastW = w;
    g_vr.size.s7LastH = h;
    VrUnlock();
    VrLog("vr-size: S7 blocked Options resolution %ux%u (lock %ux%u; GForce.ini keeps it only if confirmed in the game's "
          "keep / revert prompt)%s", w, h, g_vr.size.lockW, g_vr.size.lockH, ok ? "" : " (XD write failed)");
    return 1;
}

static void VrS7Set(bool on) {
    if (on == s_s7On) return;
    const DWORD stub = (DWORD)&VrStub_SetMode;
    if (on && !g_vr.gate[VRG_S7].ok) {
        VrLog("vr-size: S7 refused (%s): the Options resolution change is not blocked while the lock is on",
              g_vr.gate[VRG_S7].why);
        return;
    }
    const DWORD expect = on ? kSetMode : stub;
    DWORD cur = 0;
    if (!VrSwapDword(kS7Slot, expect, on ? stub : kSetMode, &cur)) {
        VrLog("vr-size: S7 slot 0x6F84D8 = 0x%08X (expected 0x%08X): left as it is", cur, expect);
        if (!on) s_s7On = false; // the slot is not ours any more
    } else {
        s_s7On = on;
        VrLog(on ? "vr-size: S7 Options resolution block on (XD vt[3] 0x6F84D8 -> stub)"
                 : "vr-size: S7 Options resolution block off");
    }
    VrLock();
    g_vr.size.s7On = s_s7On;
    VrUnlock();
}

static void VrS7Follow() { VrS7Set(g_vr.size.lock); }

void VrD3d9OnDetach() {
    VrLoopOnDetach();   // the F1 call back where ours (memory write only)
    VrMoochOnDetach();  // Mooch steering: rig levelled, cursor centred and the pin dropped while held (memory writes)
    VrFpOnDetach();     // first person: hidden items and the XGameWnd tunables back where ours (memory writes)
    VrBodyOnDetach();   // visible body: bone edits, masks and patch sites back where ours (memory writes)
    VrHudOnDetach();    // HUD panel: the walker callback and EndFrame slot back where ours, the fade alpha back
    VrRenderOnDetach(); // stereo patch bytes, the eye separation, the noise bit, the builder slot back where ours
    DWORD cur = 0;
    if (s_tkHooked) { // the app vtable slots back where they hold the timing hooks
        VrSwapDword(kSlotUpdate, (DWORD)&VrHook_AppUpdate, kAppUpdate, &cur);
        VrSwapDword(kSlotRender, (DWORD)&VrHook_AppRender, kAppRender, &cur);
        s_tkHooked = false;
    }
    if (!s_s7On) return;
    VrSwapDword(kS7Slot, (DWORD)&VrStub_SetMode, kSetMode, &cur);
    s_s7On = false;
}

// Lock off (create paths): the saved game values back, saved state cleared, S7 off
static void VrDropLock() {
    if (g_vr.size.gameXdSaved) VrRestoreGameXd();
    VrLock();
    g_vr.size.lock = false;
    g_vr.size.gameXdSaved = false;
    VrUnlock();
    VrS7Follow();
}

// ============================================================================================
// A11. Size clamp
// ============================================================================================
// Align up to 8; W in [512, min(8192, caps W / 2, runtime max W / 2)], H in [512, min(8192, caps H, runtime max H)]; unless
// [VR] AllowAboveRuntimeMax, also W <= the runtime's maxImageRectWidth and H <= maxImageRectHeight (the larger view; aligned
// down to 8).
static void VrClampSize(UINT* w, UINT* h, bool log) {
    VrHintCopy();
    UINT maxW = kVrMaxSide, maxH = kVrMaxSide;
    if (g_vr.d3d.capsOk && g_vr.d3d.capsMaxTexW && g_vr.d3d.capsMaxTexH) {
        if (g_vr.d3d.capsMaxTexW / 2 < maxW) maxW = g_vr.d3d.capsMaxTexW / 2;
        if (g_vr.d3d.capsMaxTexH < maxH) maxH = g_vr.d3d.capsMaxTexH;
    }
    if (s_hint.maxSwapOk && s_hint.maxSwapW && s_hint.maxSwapH) {
        if (s_hint.maxSwapW / 2 < maxW) maxW = s_hint.maxSwapW / 2;
        if (s_hint.maxSwapH < maxH) maxH = s_hint.maxSwapH;
    }
    const bool imageCap = !g_vr.cfg.allowAboveMax && s_hint.maxOk;
    if (imageCap) {
        if (s_hint.maxW < maxW) maxW = s_hint.maxW;
        if (s_hint.maxH < maxH) maxH = s_hint.maxH;
    }
    maxW &= ~(kVrAlign - 1);
    maxH &= ~(kVrAlign - 1);
    if (maxW < kVrMinSide) maxW = kVrMinSide;
    if (maxH < kVrMinSide) maxH = kVrMinSide;
    const UINT w0 = *w, h0 = *h;
    UINT nw = VrAlignUp(w0), nh = VrAlignUp(h0);
    if (nw < kVrMinSide) nw = kVrMinSide;
    if (nh < kVrMinSide) nh = kVrMinSide;
    if (nw > maxW) nw = maxW;
    if (nh > maxH) nh = maxH;
    *w = nw;
    *h = nh;
    if (!log || (nw == w0 && nh == h0)) return;
    char rt[32], img[48];
    if (s_hint.maxSwapOk) _snprintf_s(rt, sizeof(rt), _TRUNCATE, "%ux%u", s_hint.maxSwapW, s_hint.maxSwapH);
    else VrCopy(rt, sizeof(rt), "unknown (no session or probe)");
    if (!s_hint.maxOk) VrCopy(img, sizeof(img), "unknown");
    else if (imageCap) _snprintf_s(img, sizeof(img), _TRUNCATE, "%ux%u", s_hint.maxW, s_hint.maxH);
    else _snprintf_s(img, sizeof(img), _TRUNCATE, "%ux%u, AllowAboveRuntimeMax=1", s_hint.maxW, s_hint.maxH);
    VrLog("vr-size: %ux%u clamped to %ux%u (caps %ux%u, runtime max swapchain %s, runtime max image %s)", w0, h0, nw, nh,
          g_vr.d3d.capsMaxTexW, g_vr.d3d.capsMaxTexH, rt, img);
}

// ============================================================================================
// A3. D1 + S1 + D6: CreateDevice on the Ex object
// ============================================================================================
static void VrApplyPp(D3DPRESENT_PARAMETERS* pp, UINT w, UINT h) {
    pp->BackBufferWidth = w;
    pp->BackBufferHeight = h;
    if (!g_vr.cfg.forceWindowed) return;
    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
}

static void VrShareDrop(const char* why);
static void VrUpReleaseAll(const char* why);

// Step 1: the game released its device (0x653C3B) and creates a new one
static void VrOnRecreate() {
    VrLog("vr-d3d9: D6 device recreate (lock %s)", g_vr.size.lock ? "on" : "off");
    VrShareDrop("device recreate");
    VrRenderOnDeviceGone("device recreate"); // stereo disarmed, eye texture released (re-arms on the new device)
    VrHudOnDeviceGone("device recreate");    // HUD panel disarmed, target released (re-arms on the new device)
    VrUpReleaseAll("device recreate");       // upload pool and flights (their textures hold the old device)
    s_dev = NULL;
    bool dropped = false;
    VrLock();
    g_vr.d3d.exDevice = false;
    if (g_vr.size.state == VRSW_PENDING) { // the create path clears the S3 byte: no Reset will consume the switch
        g_vr.size.state = VRSW_IDLE;
        VrCopy(g_vr.size.lastResult, sizeof(g_vr.size.lastResult), "device recreated during the switch: dropped");
        if (!g_vr.size.lock) g_vr.size.gameXdSaved = false; // no lock stint started
        dropped = true;
    }
    VrUnlock();
    if (dropped) VrLog("vr-size: device recreate during a switch: switch dropped");
}

// Step 2: adapters, LUIDs, the game's adapter table, caps (every create; no adapter switch)
static BYTE VrXdUsable(DWORD xd, UINT i) {
    __try {
        const DWORD entries = Rd(xd + 0x110C);
        const DWORD at = entries + i * 0x5F0 + 0x5EC;
        if (!entries || !Readable((const void*)at, 1)) return 0xFF;
        return *(const volatile BYTE*)at;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xFF;
    }
}

static void VrLogAdapters(UINT adapter, D3DDEVTYPE type) {
    const UINT n = s_ex->GetAdapterCount();
    DWORD xd = 0, xdAdapter = 0, xdCount = 0;
    const bool xdOk = VrXdBase(&xd) && VrReadDword(xd + 0x1110, &xdAdapter) && VrReadDword(xd + 0x1108, &xdCount);
    LUID gameLuid = {};
    bool gameLuidOk = false;
    char gameDesc[128] = "";
    for (UINT i = 0; i < n && i < 16; i++) {
        LUID l = {};
        const bool lok = SUCCEEDED(s_ex->GetAdapterLUID(i, &l));
        D3DADAPTER_IDENTIFIER9 id;
        memset(&id, 0, sizeof(id));
        if (FAILED(s_ex->GetAdapterIdentifier(i, 0, &id))) VrCopy(id.Description, sizeof(id.Description), "?");
        const int usable = (xdOk && i < xdCount) ? (int)VrXdUsable(xd, i) : -1;
        VrLog("vr-d3d9: adapter %u LUID %08X:%08X \"%s\" usable=%d%s", i, (unsigned)l.HighPart, (unsigned)l.LowPart,
              id.Description, usable == 0xFF ? -1 : usable, i == adapter ? "  <- game" : "");
        if (i == adapter) {
            gameLuid = l;
            gameLuidOk = lok;
            VrCopy(gameDesc, sizeof(gameDesc), id.Description);
        }
    }
    if (xdOk && adapter != xdAdapter) VrLog("vr-d3d9: D1 adapter %u differs from XD+0x1110 %u", adapter, xdAdapter);
    D3DCAPS9 caps;
    memset(&caps, 0, sizeof(caps));
    const HRESULT ch = s_ex->GetDeviceCaps(adapter, type, &caps);
    if (SUCCEEDED(ch)) VrLog("vr-d3d9: caps MaxTextureWidth %u MaxTextureHeight %u", caps.MaxTextureWidth, caps.MaxTextureHeight);
    else VrLog("vr-d3d9: caps GetDeviceCaps(adapter %u) -> 0x%08X", adapter, (unsigned)ch);
    VrLock();
    g_vr.d3d.adapter = adapter;
    g_vr.d3d.adapterCount = n;
    g_vr.d3d.luid = gameLuid;
    g_vr.d3d.luidOk = gameLuidOk;
    VrCopy(g_vr.d3d.adapterDesc, sizeof(g_vr.d3d.adapterDesc), gameDesc);
    g_vr.d3d.xdAdapter = xdAdapter;
    g_vr.d3d.xdAdapterCount = xdCount;
    g_vr.d3d.xdAdapterOk = xdOk;
    g_vr.d3d.capsOk = SUCCEEDED(ch);
    g_vr.d3d.capsMaxTexW = SUCCEEDED(ch) ? caps.MaxTextureWidth : 0;
    g_vr.d3d.capsMaxTexH = SUCCEEDED(ch) ? caps.MaxTextureHeight : 0;
    VrUnlock();
}

// Step 4 (first create only): Resolution=WxH starts the lock when the gates, ForceWindowed and XD+0x90 allow it
static void VrStartupLock() {
    const int res = g_vr.cfg.resolution;
    if (!VrSizeIsWxH(res)) return;
    char why[128] = "";
    BYTE b90 = 0;
    if (!g_vr.gate[VRG_LOCK].ok) _snprintf_s(why, sizeof(why), _TRUNCATE, "gate LOCK refused: %s", g_vr.gate[VRG_LOCK].why);
    else if (!g_vr.cfg.forceWindowed) VrCopy(why, sizeof(why), "ForceWindowed=0: the size lock needs the windowed device");
    else if (!VrReadXd90(&b90)) VrCopy(why, sizeof(why), "XD [0x99B5EC] unreadable");
    else if (b90 != 0)
        _snprintf_s(why, sizeof(why), _TRUNCATE, "game windowed mode (XD+0x90 = %u): size lock refused", b90);
    if (why[0]) {
        VrLog("vr-size: lock refused: %s", why);
        return;
    }
    UINT w = VrSizeW(res), h = VrSizeH(res);
    VrClampSize(&w, &h, true);
    if (!VrSaveGameState()) {
        VrLog("vr-size: lock refused: XD [0x99B5EC] unreadable");
        return;
    }
    VrLock();
    g_vr.size.lock = true;
    g_vr.size.lockW = w;
    g_vr.size.lockH = h;
    VrUnlock();
    s_x90Logged = false;
    char rt[32];
    VrSizeText(res, true, rt, sizeof(rt));
    VrLog("vr-size: lock %ux%u at CreateDevice (Resolution=%s)", w, h, rt);
}

// ---- Fullscreen Ex device ([VR] ForceWindowed=0) ----
// CreateDeviceEx / ResetEx take the fullscreen display mode as a D3DDISPLAYMODEEX next to the pp; its size must equal the
// back-buffer size. The mode comes from the adapter's own list (EnumAdapterModesEx, display format, progressive) with the
// pp's size and refresh, so the refresh and the scanline order are values the adapter reports. Format: the back-buffer
// format first (the form the D3D9Ex runtime accepts with an A8R8G8B8 back buffer), the display format after
// D3DERR_INVALIDCALL, then both formats again with refresh 0 (the adapter's default) in pp and mode and the scanline
// order unknown.
static D3DFORMAT VrDisplayFmt(D3DFORMAT bb) {
    if (bb == D3DFMT_A8R8G8B8 || bb == D3DFMT_UNKNOWN) return D3DFMT_X8R8G8B8;
    if (bb == D3DFMT_A1R5G5B5) return D3DFMT_X1R5G5B5;
    return bb;
}
static const char* VrScanName(DWORD s) {
    if (s == D3DSCANLINEORDERING_PROGRESSIVE) return "progressive";
    return s == D3DSCANLINEORDERING_INTERLACED ? "interlaced" : "unknown";
}
static VrModeInfo VrModeOf(const D3DDISPLAYMODEEX& m) {
    VrModeInfo i = {true, m.Width, m.Height, m.RefreshRate, (DWORD)m.Format, (DWORD)m.ScanLineOrdering};
    return i;
}

// Main thread: the desktop mode (status + log) and the adapter's mode for pp. *fs = that mode with Format = the
// back-buffer format; false = no enumerated mode has pp's size and refresh (fs then holds pp's own size / refresh, scanline
// unknown).
static bool VrFsMode(UINT adapter, const D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* fs, const char* what, bool quiet) {
    D3DDISPLAYMODEEX desk;
    memset(&desk, 0, sizeof(desk));
    desk.Size = sizeof(desk);
    D3DDISPLAYROTATION rot = D3DDISPLAYROTATION_IDENTITY;
    VrModeInfo deskInfo;
    memset(&deskInfo, 0, sizeof(deskInfo));
    if (SUCCEEDED(s_ex->GetAdapterDisplayModeEx(adapter, &desk, &rot))) deskInfo = VrModeOf(desk);
    const D3DFORMAT dfmt = VrDisplayFmt(pp->BackBufferFormat);
    D3DDISPLAYMODEFILTER f;
    memset(&f, 0, sizeof(f));
    f.Size = sizeof(f);
    f.Format = dfmt;
    f.ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    const UINT n = s_ex->GetAdapterModeCountEx(adapter, &f);
    UINT sameSize = 0;
    bool found = false;
    char rates[96] = "";
    size_t used = 0;
    for (UINT i = 0; i < n; i++) {
        D3DDISPLAYMODEEX m;
        memset(&m, 0, sizeof(m));
        m.Size = sizeof(m);
        if (FAILED(s_ex->EnumAdapterModesEx(adapter, &f, i, &m))) continue;
        if (m.Width != pp->BackBufferWidth || m.Height != pp->BackBufferHeight) continue;
        sameSize++;
        if (used < sizeof(rates) - 8) {
            const int k = _snprintf_s(rates + used, sizeof(rates) - used, _TRUNCATE, used ? " %u" : "%u", m.RefreshRate);
            if (k > 0) used += (size_t)k;
        }
        if (!found && m.RefreshRate == pp->FullScreen_RefreshRateInHz) {
            *fs = m;
            found = true;
        }
    }
    if (!found) {
        memset(fs, 0, sizeof(*fs));
        fs->Width = pp->BackBufferWidth;
        fs->Height = pp->BackBufferHeight;
        fs->RefreshRate = pp->FullScreen_RefreshRateInHz;
        fs->ScanLineOrdering = D3DSCANLINEORDERING_UNKNOWN;
    }
    fs->Size = sizeof(*fs);
    fs->Format = pp->BackBufferFormat;
    VrLock();
    g_vr.d3d.desktopMode = deskInfo;
    VrUnlock();
    if (!quiet)
        VrLog("vr-d3d9: %s fullscreen: desktop %ux%u @%u Hz fmt %d %s (rotation %d); adapter modes at %ux%u fmt %d "
              "progressive: %u (Hz: %s); %s",
              what, deskInfo.w, deskInfo.h, deskInfo.refresh, (int)deskInfo.fmt, VrScanName(deskInfo.scan), (int)rot,
              pp->BackBufferWidth, pp->BackBufferHeight, (int)dfmt, sameSize, used ? rates : "none",
              found ? "the mode with the pp's refresh is used" : "no mode with the pp's refresh: the pp's values are used");
    return found;
}

// The fullscreen attempts of one create or Reset (see above); pp is put back to its entry values before each attempt and
// carries the refresh of the mode it is passed with. Attempts: 1 = back-buffer format, 2 = display format, 3 / 4 = the
// same with refresh 0 and the scanline order unknown; an attempt equal to an earlier one is skipped. Returns the last hr;
// only D3DERR_INVALIDCALL moves on. When no attempt succeeds, pp holds its entry values again and the status keeps the
// last successful mode and attempt.
typedef HRESULT (*VrFsCall)(void* ctx, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* fs);
static HRESULT VrFsAttempts(UINT adapter, D3DPRESENT_PARAMETERS* pp, const char* what, bool quiet, VrFsCall call, void* ctx) {
    const D3DPRESENT_PARAMETERS entry = *pp;
    D3DDISPLAYMODEEX base;
    memset(&base, 0, sizeof(base));
    VrFsMode(adapter, pp, &base, what, quiet);
    const D3DFORMAT dfmt = VrDisplayFmt(entry.BackBufferFormat);
    const bool sameFmt = dfmt == entry.BackBufferFormat;
    const bool defRefresh = !base.RefreshRate && base.ScanLineOrdering == D3DSCANLINEORDERING_UNKNOWN; // 3 / 4 = 1 / 2
    HRESULT hr = D3DERR_INVALIDCALL;
    int okAt = 0;
    D3DDISPLAYMODEEX used;
    memset(&used, 0, sizeof(used));
    for (int a = 1; a <= 4; a++) {
        if ((a == 2 || a == 4) && sameFmt) continue;
        if (a >= 3 && defRefresh) continue;
        D3DDISPLAYMODEEX fs = base;
        if (a == 2 || a == 4) fs.Format = dfmt;
        if (a >= 3) {
            fs.RefreshRate = 0;
            fs.ScanLineOrdering = D3DSCANLINEORDERING_UNKNOWN;
        }
        *pp = entry;
        pp->FullScreen_RefreshRateInHz = fs.RefreshRate;
        hr = call(ctx, pp, &fs);
        if (!quiet || SUCCEEDED(hr))
            VrLog("vr-d3d9: %s fullscreen attempt %d: mode %ux%u @%u Hz fmt %d %s, pp fmt %d refresh %u -> 0x%08X", what, a,
                  fs.Width, fs.Height, fs.RefreshRate, (int)fs.Format, VrScanName(fs.ScanLineOrdering),
                  (int)entry.BackBufferFormat, pp->FullScreen_RefreshRateInHz, (unsigned)hr);
        if (SUCCEEDED(hr)) {
            okAt = a;
            used = fs;
        }
        if (hr != D3DERR_INVALIDCALL) break;
    }
    if (!okAt) {
        *pp = entry;
        return hr;
    }
    VrLock();
    g_vr.d3d.fullscreenAttempt = (UINT)okAt;
    g_vr.d3d.fullscreenMode = VrModeOf(used);
    VrUnlock();
    return hr;
}

struct VrCreateCtx { UINT adapter; D3DDEVTYPE type; HWND wnd; DWORD flags; IDirect3DDevice9Ex** dev; };
static HRESULT VrCreateCall(void* ctx, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* fs) {
    const VrCreateCtx* c = (const VrCreateCtx*)ctx;
    *c->dev = NULL;
    s_inCreateEx = true;
    const HRESULT hr = s_ex->CreateDeviceEx(c->adapter, c->type, c->wnd, c->flags, pp, fs, c->dev);
    s_inCreateEx = false;
    return hr;
}

static HRESULT VrCreateEx(UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags, D3DPRESENT_PARAMETERS* pp, UINT w, UINT h,
                          IDirect3DDevice9Ex** dev) {
    VrApplyPp(pp, w, h);
    VrCreateCtx c = {adapter, type, wnd, flags, dev};
    VrLock();
    g_vr.d3d.fullscreenAttempt = 0; // a new device: set again by a fullscreen attempt that succeeds
    VrUnlock();
    if (pp->Windowed) return VrCreateCall(&c, pp, NULL); // windowed: no display mode
    return VrFsAttempts(adapter, pp, "D1 CreateDeviceEx", false, VrCreateCall, &c);
}

// D5 on the Ex device: a fullscreen pp goes through ResetEx with the adapter's mode (the fullscreen attempts above), the
// runtime's Reset only when every ResetEx attempt returns D3DERR_INVALIDCALL; a windowed pp through the runtime's Reset.
// On the fullscreen Ex device the game's Reset comes from its own device recovery (VrFsModeFrame requests it after
// S_PRESENT_MODE_CHANGED); an Options resolution change recreates the device instead (D6, then the D1 attempts).
static HRESULT VrResetExCall(void* ctx, D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* fs) {
    return ((IDirect3DDevice9Ex*)ctx)->ResetEx(pp, fs);
}
static HRESULT VrResetDevice(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp, VrResetFn oReset, bool quiet) {
    if (pp->Windowed) return oReset(dev, pp);
    HRESULT hr = VrFsAttempts(g_vr.d3d.adapter, pp, "D5 ResetEx", quiet, VrResetExCall, (void*)dev);
    if (hr != D3DERR_INVALIDCALL) return hr;
    hr = oReset(dev, pp); // pp holds its entry values again
    if (SUCCEEDED(hr)) {
        VrLock();
        g_vr.d3d.fullscreenPlainResets++;
        VrUnlock();
    }
    if (!quiet) VrLog("vr-d3d9: D5 ResetEx refused every mode: the runtime's Reset -> 0x%08X", (unsigned)hr);
    return hr;
}

// A4: device hooks once per device vtable. NULL = installed (or already), else why not.
static HRESULT STDMETHODCALLTYPE VrHook_Present(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
static HRESULT STDMETHODCALLTYPE VrHook_CreateTexture(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                      IDirect3DTexture9**, HANDLE*);
static HRESULT STDMETHODCALLTYPE VrHook_CreateVolumeTexture(IDirect3DDevice9*, UINT, UINT, UINT, UINT, DWORD, D3DFORMAT,
                                                            D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*);
static HRESULT STDMETHODCALLTYPE VrHook_CreateCubeTexture(IDirect3DDevice9*, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                          IDirect3DCubeTexture9**, HANDLE*);
static HRESULT STDMETHODCALLTYPE VrHook_CreateVertexBuffer(IDirect3DDevice9*, UINT, DWORD, DWORD, D3DPOOL,
                                                           IDirect3DVertexBuffer9**, HANDLE*);
static HRESULT STDMETHODCALLTYPE VrHook_CreateIndexBuffer(IDirect3DDevice9*, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                          IDirect3DIndexBuffer9**, HANDLE*);

// Device slot 23 (CreateTexture) entry: on the device thread (TEB ClientId.UniqueThread fs:[0x24] == s_crTid) the
// caller's ebp and esp (= the return-address slot) go to s_crEbp / s_crEsp, then a jump to VrHook_CreateTexture with the
// stack as the caller left it. eax and the flags are free at the entry of a stdcall method.
static void* s_crHook = (void*)&VrHook_CreateTexture;
static __declspec(naked) void VrNaked_CreateTexture() {
    __asm {
        mov eax, dword ptr fs:[0x24]
        cmp eax, dword ptr [s_crTid]
        jne crgo
        mov dword ptr [s_crEbp], ebp
        mov dword ptr [s_crEsp], esp
    crgo:
        jmp dword ptr [s_crHook]
    }
}

static const char* VrInstallDevHooks(IDirect3DDevice9* dev) {
    void** vt = *(void***)dev;
    int slot = -1;
    for (int i = 0; i < 4; i++) {
        if (s_devVt[i].vt == vt) return NULL;
        if (!s_devVt[i].vt && slot < 0) slot = i;
    }
    if (slot < 0) return "device vtable table full";
    VrDevVt& e = s_devVt[slot];
    e.vt = vt;
    static const int kSlots[6] = {17, 23, 24, 25, 26, 27};
    void* hooks[6] = {(void*)VrHook_Present, (void*)VrNaked_CreateTexture, (void*)VrHook_CreateVolumeTexture,
                      (void*)VrHook_CreateCubeTexture, (void*)VrHook_CreateVertexBuffer, (void*)VrHook_CreateIndexBuffer};
    void** origs[6] = {(void**)&e.oPresent, (void**)&e.oTex, (void**)&e.oVol, (void**)&e.oCube, (void**)&e.oVb,
                       (void**)&e.oIb};
    int done = 0;
    while (done < 6 && PatchSlot(vt, kSlots[done], hooks[done], origs[done])) done++;
    VrLog("vr-d3d9: D2/D4 hooks on device vtable %p (entry %d): Present %s, Create* %s", vt, slot,
          done >= 1 ? "ok" : "FAILED", done == 6 ? "ok" : "FAILED");
    if (done == 6) return NULL;
    for (int i = 0; i < done; i++) VrSlotWrite(vt, kSlots[i], *origs[i]); // restore the slots patched so far
    memset(&e, 0, sizeof(e));
    return "PatchSlot failed";
}

// Step 8: plain IDirect3D9 device with the game's parameters (today's non-VR path); sticky for the rest of the run.
static HRESULT VrPlainCreate(UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags, D3DPRESENT_PARAMETERS* pp,
                             const D3DPRESENT_PARAMETERS* fixedPp, const D3DPRESENT_PARAMETERS* gamePp,
                             IDirect3DDevice9** out, VrCreateDeviceFn oCreate, FARPROC create9, const char* firstWhy) {
    if (g_vr.size.lock || g_vr.size.gameXdSaved) VrDropLock();
    s_dev = NULL;
    if (!s_plain && create9) s_plain = ((IDirect3D9*(WINAPI*)(UINT))create9)(32);
    if (!s_plain) {
        VrLog("vr-d3d9: D1 plain Direct3DCreate9 failed: no device");
        return D3DERR_NOTAVAILABLE;
    }
    // Never through Hook_CreateDevice: when slot 16 of the plain vtable holds the same hook as the Ex vtable (one shared
    // vtable, or the proxy hooked the plain vtable for another Direct3DCreate9 caller), oCreate is the saved original.
    void** vt = *(void***)s_plain;
    const VrCreateDeviceFn fn = (s_ex && vt[16] == (*(void***)s_ex)[16]) ? oCreate : (VrCreateDeviceFn)vt[16];
    *pp = *fixedPp;
    HRESULT hr = fn(s_plain, adapter, type, wnd, flags, pp, out);
    if (FAILED(hr) && memcmp(fixedPp, gamePp, sizeof(*fixedPp)) != 0) {
        *pp = *gamePp;
        hr = fn(s_plain, adapter, type, wnd, flags, pp, out);
        VrLog("vr-d3d9: D1 plain device retry with the game's original parameters -> 0x%08X", (unsigned)hr);
    }
    const bool first = !g_vr.d3d.plainFallback;
    VrLock();
    g_vr.d3d.plainFallback = true;
    g_vr.d3d.exDevice = false;
    g_vr.d3d.windowed = pp->Windowed != FALSE;
    if (first && firstWhy) VrCopy(g_vr.d3d.exWhy, sizeof(g_vr.d3d.exWhy), firstWhy);
    VrUnlock();
    if (first) VrLog("vr-d3d9: D1 CreateDeviceEx failed: plain device with the game's parameters -> 0x%08X (VR off this run)",
                     (unsigned)hr);
    else VrLog("vr-d3d9: D1 plain device (VR off this run) -> 0x%08X", (unsigned)hr);
    return hr;
}

HRESULT VrD3d9CreateDevice(IDirect3D9* self, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
                           D3DPRESENT_PARAMETERS* pp, const D3DPRESENT_PARAMETERS* gamePp, IDirect3DDevice9** out,
                           VrCreateDeviceFn oCreate, FARPROC create9) {
    // A CreateDevice call made from inside CreateDeviceEx (runtime or another hooker) goes straight to the original.
    if (s_inCreateEx) return oCreate(self, adapter, type, wnd, flags, pp, out);
    if (!pp || !gamePp || !out || !s_ex) return D3DERR_INVALIDCALL;
    const D3DPRESENT_PARAMETERS fixedPp = *pp; // the game's pp with the proxy's refresh / VSync fix
    const DWORD flagsIn = flags;
    if (g_vr.d3d.plainFallback) return VrPlainCreate(adapter, type, wnd, flagsIn, pp, &fixedPp, gamePp, out, oCreate, create9, NULL);
    const bool recreate = g_vr.d3d.creates > 0;
    if (recreate) VrOnRecreate();
    VrLogAdapters(adapter, type);
    if (!g_vr.size.lock) {
        VrLock();
        g_vr.size.gameW = gamePp->BackBufferWidth;
        g_vr.size.gameH = gamePp->BackBufferHeight;
        VrUnlock();
    }
    if (!recreate) VrStartupLock();
    if (flags & D3DCREATE_PUREDEVICE) {
        static bool logged = false;
        if (!logged) VrLog("vr-d3d9: D1 PUREDEVICE stripped (flags 0x%X -> 0x%X)", flags, flags & ~(DWORD)D3DCREATE_PUREDEVICE);
        logged = true;
        flags &= ~(DWORD)D3DCREATE_PUREDEVICE;
    }
    // Pass 1: the lock size or the game size
    UINT w = g_vr.size.lock ? g_vr.size.lockW : g_vr.size.gameW, h = g_vr.size.lock ? g_vr.size.lockH : g_vr.size.gameH;
    if (g_vr.size.lock && !VrWriteXdLock(w, h, false)) {
        VrDropLock();
        w = g_vr.size.gameW;
        h = g_vr.size.gameH;
    }
    IDirect3DDevice9Ex* devEx = NULL;
    HRESULT hr = VrCreateEx(adapter, type, wnd, flags, pp, w, h, &devEx);
    VrLog("vr-d3d9: D1 CreateDeviceEx(adapter %u, flags 0x%X, %ux%u fmt %d windowed %d refresh %u interval 0x%X) -> 0x%08X",
          adapter, flags, w, h, (int)pp->BackBufferFormat, pp->Windowed, pp->FullScreen_RefreshRateInHz,
          pp->PresentationInterval, (unsigned)hr);
    UINT triedW[2] = {w, 0}, triedH[2] = {h, 0};
    // Pass 2a: a recreate with the lock off retries the previous back-buffer size, with the XD size fields set to it
    // (put back when the retry fails or its device is not kept)
    const UINT bw = g_vr.d3d.bbW, bh = g_vr.d3d.bbH;
    VrXdVals xdUndo;
    memset(&xdUndo, 0, sizeof(xdUndo));
    bool xdRetry = false;
    if (FAILED(hr) && recreate && !g_vr.size.lock && bw && bh && !(bw == w && bh == h) && VrXdRetryWrite(bw, bh, &xdUndo)) {
        hr = VrCreateEx(adapter, type, wnd, flags, pp, bw, bh, &devEx);
        xdRetry = SUCCEEDED(hr) && devEx;
        VrLog("vr-d3d9: D1 retry at the previous size %ux%u (XD size fields %s) -> 0x%08X", bw, bh,
              xdRetry ? "set to it" : "put back", (unsigned)hr);
        if (!xdRetry) VrXdRetryUndo(&xdUndo);
        triedW[1] = bw;
        triedH[1] = bh;
    }
    // Pass 2b: the game size, lock off (never the game's own fullscreen pp)
    if (FAILED(hr)) {
        if (g_vr.size.lock) VrDropLock();
        const UINT gw = g_vr.size.gameW, gh = g_vr.size.gameH;
        const bool tried = (gw == triedW[0] && gh == triedH[0]) || (gw == triedW[1] && gh == triedH[1]);
        if (!tried && gw && gh) {
            hr = VrCreateEx(adapter, type, wnd, flags, pp, gw, gh, &devEx);
            VrLog("vr-d3d9: D1 retry at the game size %ux%u -> 0x%08X", gw, gh, (unsigned)hr);
        }
    }
    char why[128];
    if (FAILED(hr) || !devEx) {
        _snprintf_s(why, sizeof(why), _TRUNCATE, "CreateDeviceEx failed (0x%08X): plain device, VR off this run", (unsigned)hr);
        return VrPlainCreate(adapter, type, wnd, flagsIn, pp, &fixedPp, gamePp, out, oCreate, create9, why);
    }
    // Step 9: an Ex device never runs without the D2 remap
    const char* hookWhy = VrInstallDevHooks(devEx);
    if (hookWhy) {
        VrLog("vr-d3d9: device vtable %p: hooks not installed (%s): Ex device released", *(void***)devEx, hookWhy);
        devEx->Release();
        if (xdRetry) VrXdRetryUndo(&xdUndo); // the plain device gets the game's own size
        return VrPlainCreate(adapter, type, wnd, flagsIn, pp, &fixedPp, gamePp, out, oCreate, create9,
                             "device hooks not installed: plain device, VR off this run");
    }
    s_dev = devEx;
    *out = devEx;
    VrLock();
    if (xdRetry) { // the size that works is the game size from here on (unlocked Resets target it)
        g_vr.size.gameW = bw;
        g_vr.size.gameH = bh;
    }
    g_vr.d3d.devTid = GetCurrentThreadId();
    s_crTid = g_vr.d3d.devTid; // the CreateTexture entry thunk records frames of this thread
    g_vr.d3d.exDevice = true;
    g_vr.d3d.windowed = pp->Windowed != FALSE; // ForceWindowed=0 keeps the game's own choice
    g_vr.d3d.creates++;
    VrUnlock();
    VrS7Follow(); // the only S7 install at create time
    if (g_vr.size.lock) {
        s_s5Pending = true;
        VrLog("vr-size: S1 XD written %ux%u", g_vr.size.lockW, g_vr.size.lockH);
    }
    return hr;
}

// ============================================================================================
// A4. After the create: status, back buffer, XD snapshot, VA
// ============================================================================================
static void VrReadBackBuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9* s = NULL;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &s)) || !s) return;
    D3DSURFACE_DESC d;
    memset(&d, 0, sizeof(d));
    if (SUCCEEDED(s->GetDesc(&d))) {
        VrLock();
        g_vr.d3d.bbW = d.Width;
        g_vr.d3d.bbH = d.Height;
        VrUnlock();
    }
    s->Release();
}

void VrD3d9OnDeviceCreated(IDirect3DDevice9* dev) {
    if (!dev || dev != s_dev) return;
    VrLock();
    g_vr.d3d.devTid = GetCurrentThreadId();
    s_crTid = g_vr.d3d.devTid;
    VrUnlock();
    VrReadBackBuffer(dev);
    VrReadXd();
    VrVaLog("device create");
}

// ============================================================================================
// A4. D2 MANAGED -> DEFAULT
// ============================================================================================
static const char* const kCrName[VRCR_N] = {"tex", "vol", "cube", "vb", "ib"};

// The hooks sit only in vtables of s_devVt, so the lookup finds the entry; entry 0 is the fallback.
static VrDevVt* VrDevEntry(void* self) {
    void** vt = *(void***)self;
    for (int i = 0; i < 4; i++)
        if (s_devVt[i].vt == vt) return &s_devVt[i];
    return &s_devVt[0];
}

static void VrCountCreate(int k, D3DPOOL pool, UINT w, UINT h) {
    g_vr.d3d.pools[k][(DWORD)pool & 3]++;
    const DWORD tid = GetCurrentThreadId();
    if (tid == g_vr.d3d.devTid) return;
    const DWORD n = ++g_vr.d3d.foreignThread;
    g_vr.d3d.foreignTid = tid;
    if (n <= 8)
        VrLog("vr-d3d9: D2 create on thread %u (device thread %u): %s %ux%u pool %d", tid, g_vr.d3d.devTid, kCrName[k], w, h,
              (int)pool);
}

// Records the return address of a MANAGED create (distinct sites, count, module); returns the module text + offset.
static bool VrNoteSite(DWORD ret, char* mod, size_t cap, DWORD* off) {
    for (int i = 0; i < g_vr.d3d.nManagedSites; i++) {
        VrSiteCount& s = g_vr.d3d.managedSites[i];
        if (s.ret != ret) continue;
        s.n++;
        VrCopy(mod, cap, s.module);
        *off = ret - s_siteBase[i];
        return s_siteBase[i] != (DWORD)GetModuleHandleW(NULL);
    }
    DWORD base = 0;
    VrModuleOf(ret, mod, cap, &base);
    *off = ret - base;
    const int n = g_vr.d3d.nManagedSites;
    if (n < VRSITE_N) {
        s_siteBase[n] = base;
        VrLock();
        g_vr.d3d.managedSites[n].ret = ret;
        g_vr.d3d.managedSites[n].n = 1;
        VrCopy(g_vr.d3d.managedSites[n].module, sizeof(g_vr.d3d.managedSites[n].module), mod);
        g_vr.d3d.nManagedSites = n + 1;
        VrUnlock();
    }
    return base != (DWORD)GetModuleHandleW(NULL);
}

static void VrAfterRemap(int k, HRESULT hr, DWORD ret, UINT w, UINT h, UINT levels, DWORD usage, DWORD fmt) {
    static UINT s_failLogs, s_remapLogs, s_foreignLogs, s_volLogs;
    char mod[32];
    DWORD off = 0;
    const bool foreign = VrNoteSite(ret, mod, sizeof(mod), &off);
    const char* dyn = (usage & D3DUSAGE_DYNAMIC) ? "+DYNAMIC" : ""; // upload-mode textures and buffers are plain DEFAULT
    if (FAILED(hr)) {
        g_vr.d3d.remapFailed[k]++;
        if (s_failLogs++ < 32)
            VrLog("vr-d3d9: D2 MANAGED %s %ux%u lv %u usage 0x%X fmt %d -> DEFAULT%s FAILED 0x%08X (caller %s+0x%X)", kCrName[k],
                  w, h, levels, usage, (int)fmt, dyn, (unsigned)hr, mod, off);
        return;
    }
    g_vr.d3d.remapped[k]++;
    if (g_vr.cfg.log >= 2 && s_remapLogs < 256) {
        s_remapLogs++;
        VrLog("vr-d3d9: D2 MANAGED %s %ux%u lv %u usage 0x%X fmt %d -> DEFAULT%s (caller %s+0x%X)", kCrName[k], w, h, levels,
              usage, (int)fmt, dyn, mod, off);
    } else if (foreign && s_foreignLogs < 16) {
        s_foreignLogs++;
        VrLog("vr-d3d9: D2 MANAGED %s from %s+0x%X -> DEFAULT", kCrName[k], mod, off);
    } else if ((k == VRCR_VOL || k == VRCR_CUBE) && s_volLogs < 16) { // the game has no such site: always worth a line
        s_volLogs++;
        VrLog("vr-d3d9: D2 MANAGED %s %ux%u lv %u fmt %d -> DEFAULT+DYNAMIC, no pitch shim (caller %s+0x%X)", kCrName[k], w, h,
              levels, (int)fmt, mod, off);
    }
}

static void VrInstallTexShim(IDirect3DTexture9* t);
static bool VrTexShimmed(IDirect3DTexture9* t);
static bool VrReadTag(IDirect3DTexture9* t, VrRemapTag* tag);
static void VrLkName(DWORD caller, DWORD next, char* buf, size_t cap);
static bool VrTightLayout(D3DFORMAT f, UINT w, UINT h, UINT* rowBytes, UINT* rows, bool* dxt);

static void VrTagTexture(IDirect3DTexture9* t, const VrRemapTag& tag) {
    t->SetPrivateData(kVrRemapGuid, &tag, sizeof(tag), 0);
    VrInstallTexShim(t);
}

// "DXT5" for a FOURCC format, else the number
static void VrFmtText(DWORD f, char* buf, size_t cap) {
    if (f > 0xFF) {
        const char c[5] = {(char)(f & 0xFF), (char)((f >> 8) & 0xFF), (char)((f >> 16) & 0xFF), (char)(f >> 24), 0};
        bool printable = true;
        for (int i = 0; i < 4; i++) printable = printable && c[i] >= 0x20 && c[i] < 0x7F;
        if (printable) { _snprintf_s(buf, cap, _TRUNCATE, "%s", c); return; }
    }
    _snprintf_s(buf, cap, _TRUNCATE, "%u", f);
}

// ============================================================================================
// A4b. Lock attribution accumulators (device thread). Timed values (creates, locks, finals) count while VrTkStart times
// (device thread, after the first Present); the event counters of VrLkCount count always.
// ============================================================================================
static DWORD VrLkKey(const VrRemapTag& t) { return t.caller ? t.caller : t.ret; }

// The creator entry of a key (entries fill in order and are cleared with the whole window; NULL = table full)
static VrLkCr* VrLkCrFind(VrLkAcc& a, DWORD key) {
    for (int i = 0; i < VRLK_CR_SLOTS; i++) {
        if (a.cr[i].caller == key) return &a.cr[i];
        if (!a.cr[i].caller) {
            a.cr[i].caller = key;
            return &a.cr[i];
        }
    }
    return NULL;
}

static void VrLkCreate(const VrRemapTag& t, LONGLONG d) {
    for (int k = 0; k < 2; k++) {
        VrLkCr* c = VrLkCrFind(s_lk[k], VrLkKey(t));
        if (!c) continue;
        c->creates++;
        c->createQ += d;
        c->next = t.next;
        c->fmt = t.fmt;
        c->w = t.w;
        c->h = t.h;
        c->levels = t.levels;
        c->frames = t.frames;
        c->fps = t.fps;
        c->obj = t.obj;
    }
}

static void VrLkFinal(const VrRemapTag& t) {
    for (int k = 0; k < 2; k++) {
        VrLkCr* c = VrLkCrFind(s_lk[k], VrLkKey(t));
        if (c) c->finals++;
    }
}

// One timed texture lock: tagged = a remapped texture (creator / level known), first = its first lock since the create
struct VrLockInfo { bool tagged, first; DWORD creator; UINT level; };
static void VrLkLock(DWORD ret, LONGLONG d, const VrLockInfo& li) {
    const bool tickFirst = s_tkTicks != s_lkTick;
    s_lkTick = s_tkTicks;
    for (int k = 0; k < 2; k++) {
        VrLkAcc& a = s_lk[k];
        for (int i = 0; i < VRLK_SITE_SLOTS; i++) {
            VrLkSite& s = a.site[i];
            if (s.ret && s.ret != ret) continue;
            s.ret = ret;
            s.n++;
            s.q += d;
            if (d > s.maxQ) s.maxQ = d;
            if (li.first) {
                s.firstN++;
                s.firstQ += d;
            }
            break;
        }
        if (tickFirst) {
            a.tickFirstN++;
            a.tickFirstQ += d;
        } else {
            a.restN++;
            a.restQ += d;
        }
        if (!li.tagged) continue;
        if (li.level < VRLK_LEVELS) {
            a.levelN[li.level]++;
            a.levelQ[li.level] += d;
        }
        VrLkCr* c = VrLkCrFind(a, li.creator);
        if (!c) continue;
        c->locks++;
        c->lockQ += d;
        if (li.first) {
            c->firstN++;
            c->firstQ += d;
        }
    }
}

// An event counter of both windows plus its total in g_vr.d3d
static void VrLkCount(DWORD VrLkAcc::*f, DWORD* total) {
    s_lk[0].*f += 1;
    s_lk[1].*f += 1;
    (*total)++;
}

// ============================================================================================
// A4c. LockMode: first-lock table, upload pool, flights, the loader's frame
// ============================================================================================
static void VrFreshAdd(IDirect3DTexture9* t) {
    for (int i = 0; i < VRFRESH_N; i++)
        if (s_fresh[i] == t) return;
    s_fresh[s_freshNext] = t;
    s_freshNext = (s_freshNext + 1) % VRFRESH_N;
}

static bool VrFreshTake(IDirect3DTexture9* t) {
    for (int i = 0; i < VRFRESH_N; i++)
        if (s_fresh[i] == t) {
            s_fresh[i] = NULL;
            return true;
        }
    return false;
}

static DWORD VrUpBytes(D3DFORMAT fmt, UINT w, UINT h, UINT levels) {
    DWORD sum = 0;
    for (UINT l = 0; l < levels && l < 16; l++) {
        const UINT lw = (w >> l) ? (w >> l) : 1, lh = (h >> l) ? (h >> l) : 1;
        UINT rb = 0, rows = 0;
        bool dxt = false;
        sum += VrTightLayout(fmt, lw, lh, &rb, &rows, &dxt) ? rb * rows : lw * lh * 4;
    }
    return sum;
}

// Pool numbers into g_vr.d3d (device thread; plain counters like the shim's)
static void VrUpStatus() {
    UINT n = 0, busy = 0;
    for (int i = 0; i < VRUP_POOL; i++) {
        if (!s_up[i].u) continue;
        n++;
        if (s_up[i].inFill || s_up[i].issued) busy++;
    }
    g_vr.d3d.poolEntries = n;
    g_vr.d3d.poolBusy = busy;
    g_vr.d3d.poolBytes = s_upBytes;
}

static void VrUpDrop(int i) {
    VrUpEntry& p = s_up[i];
    if (p.done) p.done->Release();
    if (p.u) p.u->Release();
    s_upBytes -= p.bytes;
    memset(&p, 0, sizeof(p));
}

// Entry i is outside a fill and its GPU copy is done (or not issued). Its query is read with GetData(NULL, 0, 0):
// no flush, never waits. A query that answers with a failure drops the entry (false).
static bool VrUpIdle(int i) {
    VrUpEntry& p = s_up[i];
    if (!p.u || p.inFill) return false;
    if (!p.issued) return true;
    const HRESULT q = p.done->GetData(NULL, 0, 0);
    if (q == S_FALSE) return false;
    if (FAILED(q)) {
        VrUpDrop(i);
        return false;
    }
    p.issued = false;
    return true;
}

static DWORD s_upClock; // pool use order (least recently used entry = the one an eviction drops)

// An upload texture of this description, marked in a fill: an idle pool entry, a new pool entry (a free slot, else the
// least recently used idle entry of another description dropped), else a one-shot. Returns the pool index, -1 = one-shot
// (*u NULL: no system-memory texture could be created).
static int VrUpTake(const VrDevVt* e, IDirect3DDevice9* dev, D3DFORMAT fmt, UINT w, UINT h, UINT levels,
                    IDirect3DTexture9** u) {
    *u = NULL;
    int freeSlot = -1;
    for (int i = 0; i < VRUP_POOL; i++) {
        VrUpEntry& p = s_up[i];
        if (!p.u) {
            if (freeSlot < 0) freeSlot = i;
            continue;
        }
        if (p.fmt != (DWORD)fmt || p.w != w || p.h != h || p.levels != levels || !VrUpIdle(i)) continue;
        p.inFill = true;
        p.lastUse = ++s_upClock;
        *u = p.u;
        return i;
    }
    const DWORD bytes = VrUpBytes(fmt, w, h, levels);
    if (bytes > kVrUpPoolMaxBytes) freeSlot = -2; // never pooled
    while (freeSlot != -2 && (freeSlot < 0 || s_upBytes + bytes > kVrUpPoolMaxBytes)) {
        int lru = -1;
        for (int i = 0; i < VRUP_POOL; i++)
            if (s_up[i].u && (lru < 0 || s_up[i].lastUse < s_up[lru].lastUse) && VrUpIdle(i)) lru = i;
        if (lru < 0) {
            freeSlot = -2;
            break;
        }
        VrUpDrop(lru);
        if (freeSlot < 0) freeSlot = lru;
    }
    IDirect3DTexture9* nu = NULL;
    if (FAILED(e->oTex(dev, w, h, levels, 0, fmt, D3DPOOL_SYSTEMMEM, &nu, NULL)) || !nu) return -1;
    if (freeSlot >= 0) {
        IDirect3DQuery9* q = NULL;
        if (SUCCEEDED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &q)) && q) {
            VrUpEntry& p = s_up[freeSlot];
            p.u = nu;
            p.done = q;
            p.fmt = (DWORD)fmt;
            p.w = w;
            p.h = h;
            p.levels = levels;
            p.bytes = bytes;
            p.inFill = true;
            p.issued = false;
            p.lastUse = ++s_upClock;
            s_upBytes += bytes;
            *u = nu;
            return freeSlot;
        }
    }
    VrLkCount(&VrLkAcc::oneShots, &g_vr.d3d.oneShots);
    *u = nu;
    return -1;
}

// The upload texture back without an upload: a pool entry leaves its fill (nothing pending on it), a one-shot is Released
static void VrUpGiveBack(int pool, IDirect3DTexture9* u) {
    if (pool >= 0) s_up[pool].inFill = false;
    else if (u) u->Release();
}

static int VrFlightFind(IDirect3DTexture9* t) {
    if (!s_flN) return -1;
    for (int i = 0; i < VRUP_FLIGHT; i++)
        if (s_fl[i].t == t) return i;
    return -1;
}

static void VrFlightDrop(int i) {
    VrUpGiveBack(s_fl[i].pool, s_fl[i].u);
    memset(&s_fl[i], 0, sizeof(s_fl[i]));
    s_flN--;
}

// At a loader create on the device thread: a flight left from an earlier create is a fill that ended without its last
// unlock and without a final Release (the loader fills before it returns; on a null frame-data pointer it returns after
// the create without the fill and without releasing the texture): its upload texture goes back, the texture stays as the
// game left it (no content; its locks are refused)
static void VrFlightsAbandon() {
    if (!s_flN) return;
    for (int i = 0; i < VRUP_FLIGHT; i++) {
        if (!s_fl[i].t) continue;
        const UINT levels = s_fl[i].levels;
        UINT done = 0;
        for (DWORD m = s_fl[i].doneMask; m; m &= m - 1) done++;
        VrFlightDrop(i);
        g_vr.d3d.abandonedFills++;
        static UINT s_logs;
        if (s_logs < 8) {
            s_logs++;
            VrLog("vr-d3d9: LockMode upload: a fill ended after %u of %u levels without the upload (abandoned %u)",
                  done, levels, (unsigned)g_vr.d3d.abandonedFills);
        }
    }
}

static bool VrUpRefusedHas(DWORD fmt, UINT w, UINT h, UINT levels) {
    for (UINT i = 0; i < s_upRefusedN; i++) {
        const VrUpDesc& d = s_upRefused[i];
        if (d.fmt == fmt && d.w == w && d.h == h && d.levels == levels) return true;
    }
    return false;
}

// The fill's levels one by one with UpdateSurface (the path after a failed UpdateTexture). UpdateSurface takes a
// SYSTEMMEM source and a DEFAULT destination, neither locked, not multisampled, of the same format; a NULL rect and point
// copy the whole surface. U and T share their description and neither holds a lock here. Returns the first failure
// (*badLevel).
static HRESULT VrUpBySurface(IDirect3DTexture9* u, IDirect3DTexture9* t, UINT levels, UINT* badLevel) {
    *badLevel = 0;
    if (!s_dev || !u || !t) return D3DERR_INVALIDCALL;
    for (UINT l = 0; l < levels; l++) {
        IDirect3DSurface9* su = NULL;
        IDirect3DSurface9* st = NULL;
        HRESULT hr = u->GetSurfaceLevel(l, &su);
        if (SUCCEEDED(hr)) hr = t->GetSurfaceLevel(l, &st);
        if (SUCCEEDED(hr)) hr = (su && st) ? s_dev->UpdateSurface(su, NULL, st, NULL) : E_POINTER;
        if (st) st->Release();
        if (su) su->Release();
        if (FAILED(hr)) {
            *badLevel = l;
            return hr;
        }
    }
    return S_OK;
}

// After the unlock of a fill's last level: UpdateTexture(upload texture -> the game's texture), the pool entry's event
// query issued (the entry is reused once it answers S_OK), a one-shot Released. The game binds the texture only after
// the loader's loop, so its first draw comes after the copy in the device's command order. A failed UpdateTexture
// refuses the description for later creates and copies this fill level by level (VrUpBySurface); the log line names
// the texture's creator, and whether T got its content.
static void VrUpFinish(int i) {
    const VrFlight f = s_fl[i];
    memset(&s_fl[i], 0, sizeof(s_fl[i]));
    s_flN--;
    const LONGLONG q0 = VrTkNow();
    const HRESULT hr = s_dev ? s_dev->UpdateTexture(f.u, f.t) : D3DERR_INVALIDCALL;
    const LONGLONG dq = VrTkNow() - q0;
    bool copied = SUCCEEDED(hr);
    if (copied) {
        g_vr.d3d.uploads++;
        for (int k = 0; k < 2; k++) {
            s_lk[k].uploads++;
            s_lk[k].uploadQ += dq;
        }
    } else {
        VrLkCount(&VrLkAcc::uploadFails, &g_vr.d3d.uploadFails);
        if (!VrUpRefusedHas(f.fmt, f.w, f.h, f.levels) && s_upRefusedN < VRUP_REFUSED) {
            VrUpDesc d = {f.fmt, f.w, f.h, f.levels};
            s_upRefused[s_upRefusedN++] = d;
            g_vr.d3d.refusedDescs = s_upRefusedN;
        }
        UINT bad = 0;
        const HRESULT hs = VrUpBySurface(f.u, f.t, f.levels, &bad);
        copied = SUCCEEDED(hs);
        static UINT s_logs;
        if (s_logs < 8) {
            s_logs++;
            char fm[16], who[48], how[96];
            VrFmtText(f.fmt, fm, sizeof(fm));
            VrRemapTag tag;
            if (VrReadTag(f.t, &tag)) VrLkName(VrLkKey(tag), tag.next, who, sizeof(who));
            else VrCopy(who, sizeof(who), "unknown");
            if (copied) VrCopy(how, sizeof(how), "levels copied with UpdateSurface");
            else _snprintf_s(how, sizeof(how), _TRUNCATE, "UpdateSurface level %u -> 0x%08X: the texture has no content", bad,
                             (unsigned)hs);
            VrLog("vr-d3d9: LockMode upload: UpdateTexture fmt %s %ux%u lv %u -> 0x%08X (creator %s): %s; this description is "
                  "created dynamic from here on", fm, f.w, f.h, f.levels, (unsigned)hr, who, how);
        }
    }
    if (f.pool >= 0) {
        VrUpEntry& p = s_up[f.pool];
        p.inFill = false;
        if (copied) {
            if (SUCCEEDED(p.done->Issue(D3DISSUE_END))) p.issued = true;
            else VrUpDrop(f.pool); // no completion signal: the entry is not reused
        }
    } else if (f.u) {
        f.u->Release();
    }
}

// Device events (Reset entry, device recreate): every flight and pool entry released
static void VrUpReleaseAll(const char* why) {
    UINT nf = 0, np = 0;
    for (int i = 0; i < VRUP_FLIGHT; i++) {
        if (!s_fl[i].t) continue;
        if (s_fl[i].pool < 0 && s_fl[i].u) s_fl[i].u->Release();
        memset(&s_fl[i], 0, sizeof(s_fl[i]));
        nf++;
    }
    s_flN = 0;
    for (int i = 0; i < VRUP_POOL; i++)
        if (s_up[i].u) {
            VrUpDrop(i);
            np++;
        }
    s_upBytes = 0;
    memset(s_fresh, 0, sizeof(s_fresh));
    VrUpStatus();
    if (nf || np) VrLog("vr-d3d9: upload pool released (%s): %u upload textures, %u fills dropped", why, np, nf);
}

static const char* const kLmName[VRLM_COUNT] = {"dynamic", "upload", "discard"};

// The mode for a loader create: [VR] LockMode at this create (values above discard act as upload). Leaving upload
// drops the idle pool entries.
static UINT VrLockModeNow() {
    const UINT raw = g_vr.cfg.lockMode;
    const UINT m = raw < VRLM_COUNT ? raw : (UINT)VRLM_UPLOAD;
    if (m == s_lmLast) return m;
    if (s_lmLast == VRLM_UPLOAD)
        for (int i = 0; i < VRUP_POOL; i++)
            if (VrUpIdle(i)) VrUpDrop(i);
    s_lmLast = m;
    g_vr.d3d.lockMode = m;
    VrUpStatus();
    VrLog("vr-d3d9: LockMode=%u (%s) for the texture loader's creates from here on", raw, kLmName[m]);
    return m;
}

// Upload-mode create (device thread, a loader create): T = DEFAULT without DYNAMIC and an upload texture U of the same
// description (pool or one-shot) in a new flight. Only the D3 hooks can fill T (a DEFAULT texture locks only when it is
// dynamic; the hooks send its locks to U by its tag), so T is kept only with the hooks in its vtable and the tag (mode
// upload) stored on it. false = the caller creates the dynamic texture (not a candidate: no levels, a usage, more than
// 16 levels; or a fallback, counted and logged).
static bool VrUpCreate(const VrDevVt* e, IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt,
                       const VrRemapTag& tag, IDirect3DTexture9** tex, HANDLE* shared, HRESULT* hrOut) {
    if (!tex || !levels || levels > 16 || usage) return false;
    const char* why = VrUpRefusedHas((DWORD)fmt, w, h, levels) ? "UpdateTexture refused this description"
                      : s_flN >= VRUP_FLIGHT                   ? "flight table full"
                                                               : NULL;
    IDirect3DTexture9* u = NULL;
    int pool = -1;
    if (!why) {
        pool = VrUpTake(e, dev, fmt, w, h, levels, &u);
        if (!u) why = "system-memory texture not created";
    }
    IDirect3DTexture9* t = NULL;
    HRESULT hr = S_OK;
    if (!why) {
        hr = e->oTex(dev, w, h, levels, 0, fmt, D3DPOOL_DEFAULT, &t, shared);
        if (FAILED(hr) || !t) {
            why = "DEFAULT create failed";
        } else {
            if (t->GetLevelCount() != levels) {
                why = "level count differs";
            } else {
                VrInstallTexShim(t);
                if (!VrTexShimmed(t)) why = "D3 lock hooks not in this texture's vtable";
                else if (FAILED(t->SetPrivateData(kVrRemapGuid, &tag, sizeof(tag), 0))) why = "tag not stored";
            }
            if (why) {
                t->Release();
                t = NULL;
            }
        }
    }
    if (why) {
        if (u) VrUpGiveBack(pool, u);
        VrLkCount(&VrLkAcc::fallbacks, &g_vr.d3d.fallbacks);
        static UINT s_logs;
        if (s_logs < 8) {
            s_logs++;
            char fm[16];
            VrFmtText((DWORD)fmt, fm, sizeof(fm));
            VrLog("vr-d3d9: LockMode upload: fmt %s %ux%u lv %u created dynamic (%s, hr 0x%08X)", fm, w, h, levels, why,
                  (unsigned)hr);
        }
        return false;
    }
    for (int i = 0; i < VRUP_FLIGHT; i++) // a flight left by a texture destroyed off the device thread: dropped
        if (s_fl[i].t == t) VrFlightDrop(i);
    for (int i = 0; i < VRUP_FLIGHT; i++) {
        if (s_fl[i].t) continue;
        VrFlight f = {t, u, pool, (DWORD)fmt, w, h, levels, 0, 0};
        s_fl[i] = f;
        s_flN++;
        break;
    }
    *tex = t;
    *hrOut = hr;
    return true;
}

// The loader's frame at a create (the entry thunk recorded ebp / esp): the return-address slot must sit at ebp - 0x70 and
// [ebp-0x14] must be an EXTexture (inner vtable); then the vt[7] caller, the force byte, the next return address (only
// when the saved ebp lies inside this thread's stack above ebp) and the image header's frame count / fps. Reads only.
static bool VrAttribRead(DWORD ebp, VrRemapTag* tag) {
    __try {
        if (!Readable((const void*)(ebp - 0x14), 0x20)) return false;
        const DWORD obj = Rd(ebp - 0x14);
        if (!obj || !Readable((const void*)obj, 0x34) || Rd(obj) != kTexInnerVt) return false;
        tag->obj = obj;
        tag->caller = Rd(ebp + 4);
        tag->force = *(const volatile BYTE*)(ebp + 8);
        const NT_TIB* tib = (const NT_TIB*)NtCurrentTeb();
        const DWORD base = (DWORD)tib->StackBase, limit = (DWORD)tib->StackLimit;
        const DWORD up = Rd(ebp);
        if (up > ebp && up >= limit && up + 8 <= base) tag->next = Rd(up + 4);
        const DWORD hdr = Rd(obj + 8);
        if (hdr && Readable((const void*)hdr, 0x10)) {
            tag->frames = *(const volatile BYTE*)(hdr + 0xC);
            tag->fps = *(const volatile BYTE*)(hdr + 0xE);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void VrAttrib(VrRemapTag* tag) {
    const DWORD ebp = s_crEbp, esp = s_crEsp;
    s_crEbp = s_crEsp = 0;
    if (ebp && ebp == esp + 0x70 && VrAttribRead(ebp, tag)) return;
    tag->caller = tag->next = tag->obj = 0;
    tag->frames = tag->fps = tag->force = 0;
    VrLkCount(&VrLkAcc::attribMiss, &g_vr.d3d.attribMiss);
}

static HRESULT STDMETHODCALLTYPE VrHook_CreateTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage,
                                                      D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** tex, HANDLE* shared) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oTex(dev, w, h, levels, usage, fmt, pool, tex, shared);
    VrCountCreate(VRCR_TEX, pool, w, h);
    if (pool != D3DPOOL_MANAGED) return e->oTex(dev, w, h, levels, usage, fmt, pool, tex, shared);
    const LONGLONG t0 = VrTkStart();
    const DWORD ret = (DWORD)_ReturnAddress();
    VrRemapTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.magic = kVrTagMagic;
    tag.fmt = (DWORD)fmt;
    tag.w = w;
    tag.h = h;
    tag.levels = levels;
    tag.ret = ret;
    const bool onDev = GetCurrentThreadId() == g_vr.d3d.devTid;
    UINT mode = VRLM_DYNAMIC;
    if (onDev && s_ldOk && (ret == kRetLoadCreate1 || ret == kRetLoadCreate2)) {
        VrFlightsAbandon();
        VrAttrib(&tag);
        mode = VrLockModeNow();
    }
    DWORD usage2 = usage | D3DUSAGE_DYNAMIC;
    HRESULT hr = E_FAIL;
    bool up = false;
    if (mode == VRLM_UPLOAD) {
        tag.mode = VRLM_UPLOAD;
        up = VrUpCreate(e, dev, w, h, levels, usage, fmt, tag, tex, shared, &hr);
    }
    if (up) {
        usage2 = usage;
    } else {
        hr = e->oTex(dev, w, h, levels, usage2, fmt, D3DPOOL_DEFAULT, tex, shared);
        tag.mode = (BYTE)(mode == VRLM_DISCARD ? VRLM_DISCARD : VRLM_DYNAMIC);
    }
    if (SUCCEEDED(hr) && tex && *tex) {
        if (!up) VrTagTexture(*tex, tag); // VrUpCreate tags and shims an upload texture itself
        if (onDev) VrFreshAdd(*tex);
    }
    VrAfterRemap(VRCR_TEX, hr, ret, w, h, levels, usage2, (DWORD)fmt);
    if (t0) {
        const LONGLONG d = VrTkNow() - t0;
        VrTkAdd(VRTK_TEXCREATE, d);
        if (SUCCEEDED(hr)) VrLkCreate(tag, d);
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE VrHook_CreateVolumeTexture(IDirect3DDevice9* dev, UINT w, UINT h, UINT depth, UINT levels,
                                                            DWORD usage, D3DFORMAT fmt, D3DPOOL pool,
                                                            IDirect3DVolumeTexture9** tex, HANDLE* shared) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oVol(dev, w, h, depth, levels, usage, fmt, pool, tex, shared);
    VrCountCreate(VRCR_VOL, pool, w, h);
    if (pool != D3DPOOL_MANAGED) return e->oVol(dev, w, h, depth, levels, usage, fmt, pool, tex, shared);
    const DWORD ret = (DWORD)_ReturnAddress();
    const DWORD usage2 = usage | D3DUSAGE_DYNAMIC;
    const HRESULT hr = e->oVol(dev, w, h, depth, levels, usage2, fmt, D3DPOOL_DEFAULT, tex, shared);
    VrAfterRemap(VRCR_VOL, hr, ret, w, h, levels, usage2, (DWORD)fmt);
    return hr;
}

static HRESULT STDMETHODCALLTYPE VrHook_CreateCubeTexture(IDirect3DDevice9* dev, UINT edge, UINT levels, DWORD usage,
                                                          D3DFORMAT fmt, D3DPOOL pool, IDirect3DCubeTexture9** tex,
                                                          HANDLE* shared) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oCube(dev, edge, levels, usage, fmt, pool, tex, shared);
    VrCountCreate(VRCR_CUBE, pool, edge, edge);
    if (pool != D3DPOOL_MANAGED) return e->oCube(dev, edge, levels, usage, fmt, pool, tex, shared);
    const DWORD ret = (DWORD)_ReturnAddress();
    const DWORD usage2 = usage | D3DUSAGE_DYNAMIC;
    const HRESULT hr = e->oCube(dev, edge, levels, usage2, fmt, D3DPOOL_DEFAULT, tex, shared);
    VrAfterRemap(VRCR_CUBE, hr, ret, edge, edge, levels, usage2, (DWORD)fmt);
    return hr;
}

static HRESULT STDMETHODCALLTYPE VrHook_CreateVertexBuffer(IDirect3DDevice9* dev, UINT len, DWORD usage, DWORD fvf,
                                                           D3DPOOL pool, IDirect3DVertexBuffer9** vb, HANDLE* shared) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oVb(dev, len, usage, fvf, pool, vb, shared);
    VrCountCreate(VRCR_VB, pool, len, 1);
    if (pool != D3DPOOL_MANAGED) return e->oVb(dev, len, usage, fvf, pool, vb, shared);
    const DWORD ret = (DWORD)_ReturnAddress();
    const HRESULT hr = e->oVb(dev, len, usage, fvf, D3DPOOL_DEFAULT, vb, shared);
    VrAfterRemap(VRCR_VB, hr, ret, len, 1, 1, usage, fvf);
    return hr;
}

static HRESULT STDMETHODCALLTYPE VrHook_CreateIndexBuffer(IDirect3DDevice9* dev, UINT len, DWORD usage, D3DFORMAT fmt,
                                                          D3DPOOL pool, IDirect3DIndexBuffer9** ib, HANDLE* shared) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oIb(dev, len, usage, fmt, pool, ib, shared);
    VrCountCreate(VRCR_IB, pool, len, 1);
    if (pool != D3DPOOL_MANAGED) return e->oIb(dev, len, usage, fmt, pool, ib, shared);
    const DWORD ret = (DWORD)_ReturnAddress();
    const HRESULT hr = e->oIb(dev, len, usage, fmt, D3DPOOL_DEFAULT, ib, shared);
    VrAfterRemap(VRCR_IB, hr, ret, len, 1, 1, usage, (DWORD)fmt);
    return hr;
}

// D2 summary (Log >= 1): create histogram, remaps, foreign threads, the top MANAGED callers
static void VrD2Summary() {
    if (g_vr.cfg.log < 1) return;
    const VrD3d9Status& d = g_vr.d3d;
    char groups[320];
    size_t used = 0;
    DWORD remapped = 0, failed = 0;
    for (int k = 0; k < VRCR_N; k++) {
        const int n = _snprintf_s(groups + used, sizeof(groups) - used, _TRUNCATE, "%s%s D%u M%u S%u X%u", k ? ", " : "",
                                  kCrName[k], d.pools[k][0], d.pools[k][1], d.pools[k][2], d.pools[k][3]);
        if (n > 0) used += (size_t)n;
        remapped += d.remapped[k];
        failed += d.remapFailed[k];
    }
    int order[VRSITE_N];
    const int ns = d.nManagedSites;
    for (int i = 0; i < ns; i++) order[i] = i;
    for (int i = 0; i < ns; i++) // selection sort by count, descending
        for (int j = i + 1; j < ns; j++)
            if (d.managedSites[order[j]].n > d.managedSites[order[i]].n) {
                const int t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
    char callers[384] = "none";
    used = 0;
    for (int i = 0; i < ns && i < 7; i++) {
        const VrSiteCount& s = d.managedSites[order[i]];
        const int n = _snprintf_s(callers + used, sizeof(callers) - used, _TRUNCATE, "%s%s+0x%X x%u", i ? ", " : "", s.module,
                                  s.ret - s_siteBase[order[i]], s.n);
        if (n > 0) used += (size_t)n;
    }
    VrLog("vr-d3d9: D2 creates: %s; remapped %u (failed %u); foreign-thread %u; MANAGED callers: %s", groups, remapped, failed,
          d.foreignThread, callers);
    VrUpStatus();
    VrLog("vr-d3d9: D2 LockMode %s (loader gate %s): uploads %u (fails %u, refused descriptions %u), one-shot %u, "
          "fallback %u, abandoned fills %u, late locks refused %u, discards %u, attribution misses %u | pool %u (%u KB)",
          kLmName[d.lockMode < VRLM_COUNT ? d.lockMode : 0], s_ldOk ? "ok" : "refused", d.uploads, d.uploadFails,
          d.refusedDescs, d.oneShots, d.fallbacks, d.abandonedFills, d.lateRefused, d.discards, d.attribMiss, d.poolEntries,
          d.poolBytes / 1024);
}

// ============================================================================================
// A5. D3 lock-pitch shim
// ============================================================================================
static HRESULT STDMETHODCALLTYPE VrHook_LockRect(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
static HRESULT STDMETHODCALLTYPE VrHook_UnlockRect(IDirect3DTexture9*, UINT);
static ULONG STDMETHODCALLTYPE VrHook_TexRelease(IDirect3DTexture9*);

// Release (slot 2) of a texture vtable that holds the shim: timing of Release calls on remapped textures (no state change)
static void VrInstallTexRelease(VrTexVt& e) {
    if (PatchSlot(e.vt, 2, (void*)VrHook_TexRelease, (void**)&e.oRelease) && e.oRelease) {
        s_tkRelHooked = true;
        return;
    }
    e.oRelease = NULL;
    s_tkRelFailed = true;
    VrLog("vr-d3d9: Release timing hook on texture vtable %p FAILED (slot 2): texture Releases not measured", e.vt);
}

static void VrInstallTexShim(IDirect3DTexture9* t) {
    void** vt = *(void***)t;
    int slot = -1;
    for (int i = 0; i < 8; i++) {
        if (s_texVt[i].vt == vt) return;
        if (!s_texVt[i].vt && slot < 0) slot = i;
    }
    if (slot < 0) {
        static bool logged = false;
        if (!logged) VrLog("vr-d3d9: D3 texture vtable table full: %p not shimmed", vt);
        logged = true;
        return;
    }
    VrTexVt& e = s_texVt[slot];
    e.vt = vt;
    if (!PatchSlot(vt, 19, (void*)VrHook_LockRect, (void**)&e.oLock)) {
        memset(&e, 0, sizeof(e));
        VrLog("vr-d3d9: D3 shim on texture vtable %p FAILED (slot 19)", vt);
        return;
    }
    if (!PatchSlot(vt, 20, (void*)VrHook_UnlockRect, (void**)&e.oUnlock)) {
        VrSlotWrite(vt, 19, (void*)e.oLock); // a staged lock needs its unlock hook
        memset(&e, 0, sizeof(e));
        VrLog("vr-d3d9: D3 shim on texture vtable %p FAILED (slot 20)", vt);
        return;
    }
    VrInstallTexRelease(e);
    VrLog("vr-d3d9: D3 shim on texture vtable %p (Release timing %s)", vt, e.oRelease ? "on" : "off");
}

// The D3 hooks serve t: its vtable has an entry with the runtime's LockRect / UnlockRect, and slots 19 / 20 hold the hooks
static bool VrTexShimmed(IDirect3DTexture9* t) {
    void** vt = *(void***)t;
    for (int i = 0; i < 8; i++)
        if (s_texVt[i].vt == vt)
            return s_texVt[i].oLock && s_texVt[i].oUnlock && vt[19] == (void*)VrHook_LockRect &&
                   vt[20] == (void*)VrHook_UnlockRect;
    return false;
}

static VrTexVt* VrTexEntry(void* self) {
    void** vt = *(void***)self;
    for (int i = 0; i < 8; i++)
        if (s_texVt[i].vt == vt) return &s_texVt[i];
    return &s_texVt[0];
}

static UINT VrBytesPerTexel(D3DFORMAT f) {
    switch (f) {
    case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_A2B10G10R10:
    case D3DFMT_A2R10G10B10: case D3DFMT_G16R16: case D3DFMT_R32F: case D3DFMT_G16R16F:
        return 4;
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
    case D3DFMT_A8R3G3B2: case D3DFMT_A8L8: case D3DFMT_L16: case D3DFMT_V8U8: case D3DFMT_R16F:
        return 2;
    case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: case D3DFMT_A4L4: case D3DFMT_R3G3B2:
        return 1;
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F:
        return 8;
    case D3DFMT_A32B32G32R32F:
        return 16;
    case D3DFMT_R8G8B8:
        return 3;
    default:
        return 0;
    }
}

// Tight layout of one level: bytes per row and rows (DXT: rows of 4x4 blocks). false = format not in the table.
static bool VrTightLayout(D3DFORMAT f, UINT w, UINT h, UINT* rowBytes, UINT* rows, bool* dxt) {
    *dxt = f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5;
    if (*dxt) {
        const UINT block = f == D3DFMT_DXT1 ? 8 : 16;
        const UINT bw = (w + 3) / 4, bh = (h + 3) / 4;
        *rowBytes = (bw ? bw : 1) * block;
        *rows = bh ? bh : 1;
        return true;
    }
    const UINT bpt = VrBytesPerTexel(f);
    if (!bpt) return false;
    *rowBytes = w * bpt;
    *rows = h;
    return true;
}

static void VrNotePitch(DWORD fmt, UINT w, UINT tight, UINT real, DWORD ret, bool staged) {
    const int n = g_vr.d3d.nPitches;
    for (int i = 0; i < n; i++)
        if (g_vr.d3d.pitches[i].fmt == fmt && g_vr.d3d.pitches[i].w == w) return;
    if (n >= VRPITCH_N) return;
    VrPitchPair p = {fmt, w, tight, real, ret, staged};
    VrLock();
    g_vr.d3d.pitches[n] = p;
    g_vr.d3d.nPitches = n + 1;
    VrUnlock();
    char caller[48];
    VrCallerText(ret, caller, sizeof(caller));
    VrLog("vr-d3d9: D3 pitch fmt %d width %u: tight %u, real %u, caller %s%s", (int)fmt, w, tight, real, caller,
          staged ? " (staged)" : "");
}

static bool VrReadTag(IDirect3DTexture9* t, VrRemapTag* tag) {
    DWORD sz = sizeof(*tag);
    return SUCCEEDED(t->GetPrivateData(kVrRemapGuid, tag, &sz)) && sz == sizeof(*tag) && tag->magic == kVrTagMagic;
}

// The runtime's own LockRect / UnlockRect for a texture (the saved originals when the D3 hooks sit in its vtable)
static void VrOrigTex(IDirect3DTexture9* t, LockRect_t* lk, UnlockRect_t* un) {
    void** vt = *(void***)t;
    for (int i = 0; i < 8; i++)
        if (s_texVt[i].vt == vt && s_texVt[i].oLock && s_texVt[i].oUnlock) {
            *lk = s_texVt[i].oLock;
            *un = s_texVt[i].oUnlock;
            return;
        }
    *lk = (LockRect_t)vt[19];
    *un = (UnlockRect_t)vt[20];
}

// Step 8: stage the lock in a tight, zero-filled buffer (+64 bytes 0xCD canary); the unlock copies it row by row into the
// real lock, which belongs to target (the game's texture t, or its upload texture).
static HRESULT VrStageLock(IDirect3DTexture9* target, UnlockRect_t oUnlock, IDirect3DTexture9* t, UINT level,
                           D3DLOCKED_RECT* lr, const D3DLOCKED_RECT* real, UINT tight, UINT rows, const D3DSURFACE_DESC* d) {
    const SIZE_T size = (SIZE_T)tight * rows;
    BYTE* st = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 64);
    if (!st) {
        static bool logged = false;
        if (!logged) VrLog("vr-d3d9: D3 staging allocation of %u bytes failed: lock passed through", (unsigned)size);
        logged = true;
        g_vr.d3d.shimPassThrough++;
        *lr = *real;
        return S_OK;
    }
    memset(st + size, 0xCD, 64);
    int slot = -1;
    EnterCriticalSection(&s_shimCs);
    for (int i = 0; i < 16; i++)
        if (!s_pend[i].t) { slot = i; break; }
    if (slot >= 0) {
        VrPend& p = s_pend[slot];
        p.t = t;
        p.level = level;
        p.target = target;
        p.oUnlock = oUnlock;
        p.staging = st;
        p.real = (BYTE*)real->pBits;
        p.realPitch = (UINT)real->Pitch;
        p.tight = tight;
        p.rows = rows;
        p.fmt = (DWORD)d->Format;
        p.w = d->Width;
        p.h = d->Height;
        InterlockedIncrement(&s_nPend);
    }
    LeaveCriticalSection(&s_shimCs);
    if (slot < 0) {
        HeapFree(GetProcessHeap(), 0, st);
        oUnlock(target, level);
        VrLog("vr-d3d9: D3 staging table full: lock of texture %p level %u refused", t, level);
        return D3DERR_INVALIDCALL;
    }
    lr->pBits = st;
    lr->Pitch = (INT)tight;
    g_vr.d3d.shimLocks++;
    return S_OK;
}

// A lock of an upload-mode texture that is not part of its fill (or a second lock of a level, or a read-only lock): the
// texture is DEFAULT without DYNAMIC and has no lockable copy, so the answer is D3DERR_INVALIDCALL (counted, logged)
static HRESULT VrLateRefuse(IDirect3DTexture9* t, UINT level, DWORD flags, DWORD ret, const char* what) {
    VrLkCount(&VrLkAcc::lateRefused, &g_vr.d3d.lateRefused);
    static UINT s_logs;
    if (s_logs < 8) {
        s_logs++;
        char caller[48];
        VrCallerText(ret, caller, sizeof(caller));
        VrLog("vr-d3d9: LockMode upload: lock of texture %p level %u flags 0x%X refused (%s; caller %s)", t, level, flags,
              what, caller);
    }
    return D3DERR_INVALIDCALL;
}

static HRESULT VrLockRect(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* lr, const RECT* rect, DWORD flags, DWORD ret,
                          VrLockInfo* li) {
    const VrTexVt* e = VrTexEntry(t);
    VrRemapTag tag;
    if (!lr || !VrReadTag(t, &tag)) return e->oLock(t, level, lr, rect, flags);
    const bool onDev = GetCurrentThreadId() == g_vr.d3d.devTid;
    li->tagged = true;
    li->level = level;
    li->creator = VrLkKey(tag);
    li->first = onDev && VrFreshTake(t);
    // the lock target: the upload texture of this texture's fill (upload mode), else the texture itself
    IDirect3DTexture9* target = t;
    LockRect_t oLock = e->oLock;
    UnlockRect_t oUnlock = e->oUnlock;
    int fi = -1;
    const DWORD bit = level < 32 ? 1u << level : 0;
    if (tag.mode == VRLM_UPLOAD) {
        fi = onDev ? VrFlightFind(t) : -1;
        if (fi < 0) return VrLateRefuse(t, level, flags, ret, "outside its fill");
        if (!bit || level >= s_fl[fi].levels || (s_fl[fi].lockMask & bit))
            return VrLateRefuse(t, level, flags, ret, "level already locked or out of range");
        if (flags & D3DLOCK_READONLY) return VrLateRefuse(t, level, flags, ret, "read-only");
        target = s_fl[fi].u;
        VrOrigTex(target, &oLock, &oUnlock);
        flags &= ~(DWORD)D3DLOCK_DISCARD;
    } else if (tag.mode == VRLM_DISCARD && li->first && ret == kRetDxtLock && level == 0 && !rect && flags == 0) {
        flags |= D3DLOCK_DISCARD; // dynamic texture, top level, whole level: discards every level
        VrLkCount(&VrLkAcc::discards, &g_vr.d3d.discards);
    }
    static bool logRect = false, logRo = false, logFmt = false;
    if (rect || (flags & D3DLOCK_READONLY)) {
        g_vr.d3d.shimPassThrough++;
        bool& once = rect ? logRect : logRo;
        if (!once) VrLog("vr-d3d9: D3 pass-through: %s", rect ? "lock with a rectangle" : "read-only lock");
        once = true;
        const HRESULT hr = oLock(target, level, lr, rect, flags);
        if (fi >= 0 && SUCCEEDED(hr)) s_fl[fi].lockMask |= bit;
        return hr;
    }
    D3DSURFACE_DESC d;
    memset(&d, 0, sizeof(d));
    UINT tight = 0, rows = 0;
    bool dxt = false;
    if (FAILED(t->GetLevelDesc(level, &d)) || !VrTightLayout(d.Format, d.Width, d.Height, &tight, &rows, &dxt)) {
        g_vr.d3d.shimPassThrough++;
        if (!logFmt) VrLog("vr-d3d9: D3 pass-through: format %d not in the table", (int)d.Format);
        logFmt = true;
        const HRESULT hr = oLock(target, level, lr, rect, flags);
        if (fi >= 0 && SUCCEEDED(hr)) s_fl[fi].lockMask |= bit;
        return hr;
    }
    const bool stage = ret == kRetWhiteLock || (ret == kRetDxtLock && dxt);
    D3DLOCKED_RECT real;
    memset(&real, 0, sizeof(real));
    const HRESULT hr = oLock(target, level, &real, NULL, flags);
    if (FAILED(hr)) return hr;
    if (fi >= 0) s_fl[fi].lockMask |= bit;
    const bool differs = (UINT)real.Pitch != tight;
    VrNotePitch((DWORD)d.Format, d.Width, tight, (UINT)real.Pitch, ret, stage && differs);
    if (!stage) {
        if (differs) g_vr.d3d.shimOtherPitch++;
        g_vr.d3d.shimPassThrough++;
        *lr = real;
        return hr;
    }
    if (!differs) {
        g_vr.d3d.shimTight++;
        *lr = real;
        return hr;
    }
    const HRESULT hs = VrStageLock(target, oUnlock, t, level, lr, &real, tight, rows, &d);
    if (FAILED(hs) && fi >= 0) s_fl[fi].lockMask &= ~bit; // the staging path unlocked the target
    return hs;
}

static HRESULT STDMETHODCALLTYPE VrHook_LockRect(IDirect3DTexture9* t, UINT level, D3DLOCKED_RECT* lr, const RECT* rect,
                                                 DWORD flags) {
    const LONGLONG t0 = VrTkStart();
    const DWORD ret = (DWORD)_ReturnAddress();
    VrLockInfo li = {false, false, 0, 0};
    const HRESULT hr = VrLockRect(t, level, lr, rect, flags, ret, &li);
    if (t0) {
        const LONGLONG d = VrTkNow() - t0;
        VrTkAdd(VRTK_LOCK, d);
        VrLkLock(ret, d, li);
    }
    return hr;
}

static bool VrTakePending(IDirect3DTexture9* t, UINT level, VrPend* out) {
    if (!s_nPend) return false;
    bool found = false;
    EnterCriticalSection(&s_shimCs);
    for (int i = 0; i < 16; i++) {
        if (s_pend[i].t != t || s_pend[i].level != level) continue;
        *out = s_pend[i];
        memset(&s_pend[i], 0, sizeof(s_pend[i]));
        InterlockedDecrement(&s_nPend);
        found = true;
        break;
    }
    LeaveCriticalSection(&s_shimCs);
    return found;
}

// Rows of the staging buffer into the real lock; false on an exception (bad pointer)
static bool VrCopyRows(const VrPend* p) {
    const UINT n = p->tight < p->realPitch ? p->tight : p->realPitch;
    __try {
        for (UINT r = 0; r < p->rows; r++) memcpy(p->real + (SIZE_T)r * p->realPitch, p->staging + (SIZE_T)r * p->tight, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool VrCanaryOk(const VrPend* p) {
    const BYTE* c = p->staging + (SIZE_T)p->tight * p->rows;
    for (int i = 0; i < 64; i++)
        if (c[i] != 0xCD) return false;
    return true;
}

// Unlock: a staged lock is copied into its target's lock and the target unlocked; a level of a fill unlocks the upload
// texture (the game's texture holds no lock), and the last level's unlock runs the upload (VrUpFinish)
static HRESULT STDMETHODCALLTYPE VrHook_UnlockRect(IDirect3DTexture9* t, UINT level) {
    const LONGLONG t0 = VrTkStart();
    const VrTexVt* e = VrTexEntry(t);
    const int fi = (s_flN && GetCurrentThreadId() == g_vr.d3d.devTid) ? VrFlightFind(t) : -1;
    const DWORD bit = level < 32 ? 1u << level : 0;
    const bool fill = fi >= 0 && bit && (s_fl[fi].lockMask & bit);
    VrPend p;
    HRESULT hr;
    if (VrTakePending(t, level, &p)) {
        if (!VrCopyRows(&p)) VrLog("vr-d3d9: D3 shim copy faulted on texture %p level %u", t, level);
        if (!VrCanaryOk(&p)) {
            g_vr.d3d.shimOverruns++;
            VrLog("vr-d3d9: D3 shim overrun on texture %p level %u (fmt %d %ux%u)", t, level, (int)p.fmt, p.w, p.h);
        }
        HeapFree(GetProcessHeap(), 0, p.staging);
        hr = p.oUnlock(p.target, level);
    } else if (fill) {
        LockRect_t lk;
        UnlockRect_t un;
        VrOrigTex(s_fl[fi].u, &lk, &un);
        hr = un(s_fl[fi].u, level);
    } else {
        hr = e->oUnlock(t, level);
    }
    if (fill) {
        VrFlight& f = s_fl[fi];
        f.lockMask &= ~bit;
        f.doneMask |= bit;
        const DWORD all = f.levels >= 32 ? 0xFFFFFFFFu : (1u << f.levels) - 1u;
        if ((f.doneMask & all) == all) VrUpFinish(fi);
    }
    VrTkEnd(VRTK_UNLOCK, t0);
    return hr;
}

// Release on a hooked texture vtable: timed for remapped textures on the device thread (the tag is read before the
// release; the texture is not touched after it). A result of 0 = the release destroyed the texture: its creator's count,
// and a texture destroyed during its fill (the loader's failed-lock path) gives its upload texture back.
static ULONG STDMETHODCALLTYPE VrHook_TexRelease(IDirect3DTexture9* t) {
    const VrTexVt* e = VrTexEntry(t);
    const LONGLONG t0 = VrTkStart();
    const int fi = (s_flN && GetCurrentThreadId() == g_vr.d3d.devTid) ? VrFlightFind(t) : -1;
    VrRemapTag tag;
    if ((!t0 && fi < 0) || !VrReadTag(t, &tag)) return e->oRelease(t);
    const ULONG n = e->oRelease(t);
    if (t0) VrTkEnd(VRTK_TEXRELEASE, t0);
    if (!n) {
        if (t0) {
            s_tkFinal++;
            VrLkFinal(tag);
        }
        if (fi >= 0 && s_fl[fi].t == t) VrFlightDrop(fi);
    }
    return n;
}

// ============================================================================================
// A12. Share test, device side (g_vr.share protocol in gpig_vr.h; never blocks)
// ============================================================================================
static bool VrShareCas(LONG from, LONG to) { return InterlockedCompareExchange(&g_vr.share.state, to, from) == from; }

static const char* VrFmtName(DWORD f) {
    switch (f) {
    case D3DFMT_A8R8G8B8: return "A8R8G8B8";
    case D3DFMT_A8B8G8R8: return "A8B8G8R8";
    case D3DFMT_A2B10G10R10: return "A2B10G10R10";
    case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
    default: return "other format";
    }
}

static void VrShareRelease() {
    if (s_shQ) { s_shQ->Release(); s_shQ = NULL; }
    if (s_shTex) { s_shTex->Release(); s_shTex = NULL; }
    s_shWaiting = false;
    s_shHandle = NULL;
}

// CREATE -> to, with the slot fields written first; one log line per request
static void VrShareAnswer(LONG to, const char* why) {
    VrShareSlot& sl = g_vr.share;
    if (why) VrCopy(sl.why, sizeof(sl.why), why);
    if (to == VRSH_FAILED) VrShareRelease();
    sl.doneTick = GetTickCount();
    s_shWaiting = false;
    const bool ok = VrShareCas(VRSH_CREATE, to);
    if (g_vr.cfg.log >= 1)
        VrLog("vr-d3d9: share %s: check 0x%08X create 0x%08X fill 0x%08X handle %p -> %s%s", VrFmtName(sl.d3dFmt),
              (unsigned)sl.checkHr, (unsigned)sl.createHr, (unsigned)sl.fillHr, sl.handle,
              to == VRSH_READY ? "READY" : "FAILED", ok ? "" : " (the probe moved the slot)");
}

static void VrShareCreate(IDirect3DDevice9* dev) {
    VrShareSlot& sl = g_vr.share;
    sl.checkHr = sl.createHr = sl.fillHr = S_OK;
    sl.handle = NULL;
    sl.why[0] = 0;
    if (g_vr.d3d.deviceDead) { VrShareAnswer(VRSH_FAILED, "device lost (hung / removed)"); return; }
    const D3DFORMAT fmt = (D3DFORMAT)sl.d3dFmt;
    sl.checkHr = s_ex->CheckDeviceFormat(g_vr.d3d.adapter, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET,
                                         D3DRTYPE_TEXTURE, fmt);
    if (FAILED(sl.checkHr)) { VrShareAnswer(VRSH_FAILED, "CheckDeviceFormat (render target texture) failed"); return; }
    HANDLE h = NULL;
    sl.createHr = dev->CreateTexture(sl.w, sl.h, 1, D3DUSAGE_RENDERTARGET, fmt, D3DPOOL_DEFAULT, &s_shTex, &h);
    if (FAILED(sl.createHr) || !h) {
        VrShareAnswer(VRSH_FAILED, FAILED(sl.createHr) ? "CreateTexture failed" : "CreateTexture gave no shared handle");
        return;
    }
    IDirect3DSurface9* surf = NULL;
    HRESULT fill = s_shTex->GetSurfaceLevel(0, &surf);
    if (SUCCEEDED(fill) && surf) {
        fill = dev->ColorFill(surf, NULL, (D3DCOLOR)sl.fill);
        surf->Release();
    }
    s_shHandle = h;
    if (FAILED(fill)) { // the texture exists: the probe opens it anyway, without the texel check
        sl.fillHr = fill;
        sl.handle = h;
        VrShareAnswer(VRSH_READY, NULL);
        return;
    }
    HRESULT q = dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_shQ);
    if (SUCCEEDED(q) && s_shQ) q = s_shQ->Issue(D3DISSUE_END);
    if (FAILED(q)) {
        sl.fillHr = q;
        sl.handle = h;
        VrShareAnswer(VRSH_READY, NULL);
        return;
    }
    s_shWaiting = true;
    s_shFillTick = GetTickCount();
}

// One event-query poll per Present; 1 s without an answer = fill not confirmed
static void VrSharePoll() {
    VrShareSlot& sl = g_vr.share;
    const HRESULT r = s_shQ ? s_shQ->GetData(NULL, 0, D3DGETDATA_FLUSH) : S_OK;
    if (r == S_FALSE && GetTickCount() - s_shFillTick <= 1000) return;
    if (r == S_FALSE) sl.fillHr = D3DERR_WASSTILLDRAWING;
    else if (r != S_OK) sl.fillHr = r;
    sl.handle = s_shHandle;
    VrShareAnswer(VRSH_READY, NULL);
}

static void VrShareService(IDirect3DDevice9* dev) {
    const LONG s = g_vr.share.state;
    if (s == VRSH_IDLE) return;
    if (s == VRSH_FAILED) { // the probe copies the results and sets IDLE; bounded like READY when it never does
        if (GetTickCount() - g_vr.share.doneTick <= 30000) return;
        if (VrShareCas(VRSH_FAILED, VRSH_IDLE)) VrLog("vr-d3d9: share: device-side timeout, FAILED slot back to IDLE");
        return;
    }
    if (s == VRSH_CREATE) {
        if (s_shWaiting) { VrSharePoll(); return; }
        if (s_shTex) VrShareRelease(); // left over from an earlier request
        VrShareCreate(dev);
        return;
    }
    if (s == VRSH_READY) {
        if (GetTickCount() - g_vr.share.doneTick <= 30000) return;
        VrShareRelease();
        VrCopy(g_vr.share.why, sizeof(g_vr.share.why), "device-side timeout");
        if (VrShareCas(VRSH_READY, VRSH_IDLE)) VrLog("vr-d3d9: share: device-side timeout, texture released");
        return;
    }
    if (s == VRSH_RELEASE || s == VRSH_ABORT) {
        VrShareRelease();
        VrShareCas(s, VRSH_IDLE);
    }
}

// Reset, device recreate, dead device: release the objects; a CREATE / READY slot becomes FAILED
static void VrShareDrop(const char* why) {
    VrShareRelease();
    const LONG s = g_vr.share.state;
    if (s != VRSH_READY && s != VRSH_CREATE) return;
    VrCopy(g_vr.share.why, sizeof(g_vr.share.why), why);
    g_vr.share.doneTick = GetTickCount();
    VrShareCas(s, VRSH_FAILED);
}

// ============================================================================================
// A8. S4 window fix-ups (after a successful size change, inside the Reset hook)
// ============================================================================================
struct VrWndHit { DWORD wnd, vt; int rect[4]; BYTE what; }; // what: 0 left, 1 rewritten, 2 rewritten (+0x58 left)

static int VrWindowsWalk(UINT oldW, UINT oldH, UINT W, UINT H, VrWndHit* hits, int cap, DWORD* gameWnd) {
    int n = 0;
    __try {
        *gameWnd = Rd(kGameWndPtr);
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)xd, kXdSize)) return 0;
        DWORD node = Rd(xd + 0x1C);
        for (int i = 0; node && i < 64 && n < cap; i++) {
            const DWORD wnd = node - 4;
            if (!Readable((const void*)wnd, 0x70)) break;
            const DWORD next = Rd(node + 4);
            int* r = (int*)(wnd + 0x18);
            int* f = (int*)(wnd + 0x58);
            VrWndHit* h = &hits[n++];
            h->wnd = wnd;
            h->vt = Rd(wnd);
            memcpy(h->rect, r, sizeof(h->rect));
            h->what = 0;
            if (r[0] == 0 && r[1] == 0 && r[2] == (int)oldW && r[3] == (int)oldH) {
                r[2] = (int)W;
                r[3] = (int)H;
                h->what = 2;
                if (f[0] == 0 && f[1] == 0 && f[2] == (int)oldW && f[3] == (int)oldH) {
                    f[2] = (int)W;
                    f[3] = (int)H;
                    h->what = 1;
                }
                *(volatile float*)(wnd + 0x68) = W * 0.5f;
                *(volatile float*)(wnd + 0x6C) = H * 0.5f;
            }
            node = next;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}

static const char* VrWndClass(DWORD vt) {
    if (vt == 0x006F922C) return "XGameWnd";
    if (vt == 0x00718334) return "XHUDWnd";
    if (vt == 0x006FA14C) return "XMoviePlayer";
    return "?";
}

static UINT VrWindowsFixup(UINT oldW, UINT oldH, UINT W, UINT H) {
    VrWndHit hits[64];
    DWORD gameWnd = 0;
    const int n = VrWindowsWalk(oldW, oldH, W, H, hits, 64, &gameWnd);
    UINT rewritten = 0;
    bool gameAmong = false;
    for (int i = 0; i < n; i++) {
        const VrWndHit& h = hits[i];
        if (h.what) {
            rewritten++;
            if (h.wnd == gameWnd) gameAmong = true;
            if (g_vr.cfg.log >= 1)
                VrLog("vr-size: S4 window 0x%08X vt 0x%08X (%s): %dx%d -> %dx%d%s", h.wnd, h.vt, VrWndClass(h.vt), h.rect[2],
                      h.rect[3], (int)W, (int)H, h.what == 2 ? " (first-rect +0x58 left as is)" : "");
        } else if (g_vr.cfg.log >= 2) {
            VrLog("vr-size: S4 window 0x%08X vt 0x%08X rect %d,%d,%d,%d left as is", h.wnd, h.vt, h.rect[0], h.rect[1],
                  h.rect[2], h.rect[3]);
        }
    }
    VrLog("vr-size: S4 %u windows rewritten (XGameWnd [0x912784] = 0x%08X %s)", rewritten, gameWnd,
          gameAmong ? "among them" : "not among them");
    return rewritten;
}

// ============================================================================================
// A6. D5 + S2 + S4: Reset on the Ex device
// ============================================================================================
struct VrAttempt { UINT w, h; bool lock; UINT level; };

// S2 writes for one attempt: pp, then the XD fields (lock) or the saved game values (leaving a lock stint)
static void VrPrepare(D3DPRESENT_PARAMETERS* pp, VrAttempt* a, const char* label, bool quiet) {
    BYTE b90 = 0;
    if (a->lock && (!VrReadXd90(&b90) || b90 != 0)) {
        if (!s_x90Logged) VrLog("vr-size: XD+0x90 = %u (game windowed mode): lock dropped, game size", b90);
        s_x90Logged = true;
        a->lock = false;
        a->w = g_vr.size.gameW;
        a->h = g_vr.size.gameH;
    }
    if (a->lock && !VrWriteXdLock(a->w, a->h, true)) {
        a->lock = false;
        a->w = g_vr.size.gameW;
        a->h = g_vr.size.gameH;
    }
    VrApplyPp(pp, a->w, a->h);
    if (!a->lock && g_vr.size.gameXdSaved) VrRestoreGameXd();
    if (!quiet) VrLog("vr-size: S2 Reset target %ux%u (%s)", a->w, a->h, label ? label : (a->lock ? "lock" : "game size"));
}

static void VrPpLog(const D3DPRESENT_PARAMETERS* pp, HRESULT hr, bool quiet) {
    VrLock();
    g_vr.d3d.ppAfterReset = *pp;
    g_vr.d3d.lastResetHr = hr;
    g_vr.d3d.ppValid = true;
    VrUnlock();
    if (quiet) return;
    VrLog("vr-size: pp after Reset: %ux%u fmt %d count %u ms %d swap %d windowed %d ds %d flags 0x%X refresh %u interval 0x%X "
          "-> 0x%08X", pp->BackBufferWidth, pp->BackBufferHeight, (int)pp->BackBufferFormat, pp->BackBufferCount,
          (int)pp->MultiSampleType, (int)pp->SwapEffect, pp->Windowed, (int)pp->AutoDepthStencilFormat, pp->Flags,
          pp->FullScreen_RefreshRateInHz, pp->PresentationInterval, (unsigned)hr);
}

static const char* VrLevelName(UINT level) { return level == 1 ? "previous size" : "game size"; }

// Step 2: the target, from proxy state only (never re-read from the game's pp)
static VrAttempt VrResetTarget() {
    VrAttempt a = {g_vr.size.gameW, g_vr.size.gameH, false, 0};
    if (g_vr.size.state == VRSW_PENDING) {
        if (g_vr.size.reqLock) { a.w = g_vr.size.reqW; a.h = g_vr.size.reqH; a.lock = true; }
    } else if (g_vr.size.lock) {
        a.w = g_vr.size.lockW;
        a.h = g_vr.size.lockH;
        a.lock = true;
    }
    return a;
}

// Step 6, switch part: the result of a pending switch
static void VrSwitchResult(int level, UINT w, UINT h, HRESULT firstHr) {
    char res[160];
    if (level == 0) _snprintf_s(res, sizeof(res), _TRUNCATE, "%ux%u ok", w, h);
    else if (level > 0) _snprintf_s(res, sizeof(res), _TRUNCATE, "fallback to the %s %ux%u (target failed 0x%08X)",
                                    VrLevelName((UINT)level), w, h, (unsigned)firstHr);
    else VrCopy(res, sizeof(res), "every attempt failed");
    VrLock();
    g_vr.size.state = VRSW_IDLE;
    if (level == 0) g_vr.size.switches++;
    else g_vr.size.switchFails++;
    g_vr.size.fallbackLevel = level < 0 ? 3 : (UINT)level;
    g_vr.size.lastSwitchTick = GetTickCount();
    VrCopy(g_vr.size.lastResult, sizeof(g_vr.size.lastResult), res);
    VrUnlock();
    if (level >= 0) VrLog("vr-size: switch done: %ux%u (%s)", w, h, res);
}

HRESULT VrD3d9Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp, VrResetFn oReset) {
    if (!pp) {
        VrRenderPreReset();
        VrHudPreReset();
        GPig_PreReset(dev);
        const HRESULT hr0 = oReset(dev, pp);
        GPig_PostReset(dev, hr0);
        return hr0;
    }
    UINT oldW = 0, oldH = 0;
    if (!VrXdSize(&oldW, &oldH)) { oldW = g_vr.d3d.bbW; oldH = g_vr.d3d.bbH; }
    const bool wasLock = g_vr.size.lock;
    const bool switching = g_vr.size.state == VRSW_PENDING;
    const bool quiet = s_failRun >= 5 && (s_failRun + 1) % 100 != 0; // a recovery loop that keeps failing
    // Attempts: target, previous size (old lock state), game size (lock off); a size already tried is skipped
    VrAttempt att[3];
    int n = 0;
    att[n++] = VrResetTarget();
    if (oldW && oldH && !(oldW == att[0].w && oldH == att[0].h)) {
        VrAttempt p = {oldW, oldH, wasLock, 1};
        att[n++] = p;
    }
    bool gameTried = !g_vr.size.gameW || !g_vr.size.gameH;
    for (int i = 0; i < n; i++) gameTried = gameTried || (att[i].w == g_vr.size.gameW && att[i].h == g_vr.size.gameH);
    if (!gameTried) {
        VrAttempt g = {g_vr.size.gameW, g_vr.size.gameH, false, 2};
        att[n++] = g;
    }
    VrShareDrop("Reset");
    VrUpReleaseAll("Reset"); // upload pool (system-memory textures + event queries) and flights
    VrRenderPreReset(); // eye texture and queries released; the next Present recreates them at the new size
    VrHudPreReset();    // HUD target, its query and state block released (recreated at the next Present)
    GPig_PreReset(dev);
    HRESULT hr = E_FAIL, firstHr = S_OK;
    int okAt = -1;
    for (int i = 0; i < n; i++) {
        VrPrepare(pp, &att[i], (i == 0 && switching) ? "switch" : NULL, quiet);
        hr = VrResetDevice(dev, pp, oReset, quiet);
        if (i == 0) firstHr = hr;
        VrPpLog(pp, hr, quiet);
        if (SUCCEEDED(hr)) { okAt = i; break; }
        if (!quiet && i + 1 < n)
            VrLog("vr-size: Reset at %ux%u failed (0x%08X): fallback %s %ux%u", att[i].w, att[i].h, (unsigned)hr,
                  VrLevelName(att[i + 1].level), att[i + 1].w, att[i + 1].h);
    }
    const bool finalLock = okAt >= 0 && att[okAt].lock;
    if (okAt < 0) { // level 3: the game repeats its recovery with no tick; each call retries the game size
        if (g_vr.size.gameXdSaved) VrRestoreGameXd();
        s_failRun++;
        if (!quiet) VrLog("vr-size: switch FAILED: every Reset attempt failed; the game repeats its recovery without a tick (hang rule)");
    } else {
        s_failRun = 0;
    }
    VrLock();
    g_vr.size.lock = finalLock;
    if (finalLock) { g_vr.size.lockW = att[okAt].w; g_vr.size.lockH = att[okAt].h; }
    else g_vr.size.gameXdSaved = false; // the locked -> unlocked transition is complete
    VrUnlock();
    VrS7Follow();
    if (okAt >= 0) {
        const UINT W = att[okAt].w, H = att[okAt].h;
        VrReadBackBuffer(dev);
        VrLock();
        g_vr.d3d.resets++;
        g_vr.d3d.windowed = pp->Windowed != FALSE;
        VrUnlock();
        VrReadXd();
        if (W != oldW || H != oldH) {
            const UINT nw = VrWindowsFixup(oldW, oldH, W, H);
            VrLock();
            g_vr.size.s4Windows = nw;
            VrUnlock();
            s_s5Pending = true;
            s_d2SumPending = true;
            VrVaLog("size switch");
        }
    }
    if (switching) VrSwitchResult(okAt < 0 ? -1 : (int)att[okAt].level, okAt < 0 ? 0 : att[okAt].w, okAt < 0 ? 0 : att[okAt].h,
                                  firstHr);
    GPig_PostReset(dev, hr);
    return hr;
}

// ============================================================================================
// A9. S5 mirror window (Present hook, main thread)
// ============================================================================================
static HWND VrGameHwnd() {
    DWORD xd = 0, h = 0;
    if (!VrXdBase(&xd) || !VrReadDword(xd + 0x88, &h) || !h || !IsWindow((HWND)h)) return NULL;
    return (HWND)h;
}

IDirect3DDevice9* VrD3d9ExDevice() { return s_dev; }
IDirect3D9* VrD3d9ExObject() { return (IDirect3D9*)s_ex; }
HWND VrD3d9GameWindow() { return VrGameHwnd(); }

static void VrMirrorApply(HWND hwnd, int mirror) {
    if (!s_s5Saved) {
        GetWindowRect(hwnd, &s_s5Rect);
        const LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
        s_s5Topmost = (ex & WS_EX_TOPMOST) != 0;
        s_s5Saved = true;
    }
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT wa = mi.rcWork;
    const int workW = wa.right - wa.left, workH = wa.bottom - wa.top;
    const double lw = g_vr.size.lockW, lh = g_vr.size.lockH;
    int cw, ch;
    if (mirror == VRSZ_FIT) {
        double h = 0.9 * workH, w = h * lw / lh;
        if (w > 0.95 * workW) { w = 0.95 * workW; h = w * lh / lw; }
        cw = (int)w;
        ch = (int)h;
    } else {
        cw = (int)VrSizeW(mirror);
        ch = (int)VrSizeH(mirror);
    }
    RECT rc = {0, 0, cw, ch};
    AdjustWindowRectEx(&rc, (DWORD)GetWindowLongW(hwnd, GWL_STYLE), FALSE, (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE));
    const int cx = rc.right - rc.left, cy = rc.bottom - rc.top;
    const int x = wa.left + (workW - cx) / 2;
    int y = wa.top + (workH - cy) / 2;
    if (y < wa.top) y = wa.top;
    SetWindowPos(hwnd, HWND_NOTOPMOST, x, y, cx, cy, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    char mt[32];
    VrSizeText(mirror, false, mt, sizeof(mt));
    VrLog("vr-size: S5 mirror window client %dx%d at %d,%d (MirrorWindow=%s)", cw, ch, x, y, mt);
    const RECT mr = {x, y, x + cx, y + cy};
    VrLock();
    g_vr.size.mirrorApplied = true;
    g_vr.size.mirrorRect = mr;
    VrUnlock();
}

static void VrMirrorRestore(HWND hwnd) {
    const RECT r = s_s5Rect;
    SetWindowPos(hwnd, s_s5Topmost ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE);
    VrLog("vr-size: S5 window restored %d,%d %dx%d", r.left, r.top, r.right - r.left, r.bottom - r.top);
    s_s5Saved = false;
    VrLock();
    g_vr.size.mirrorApplied = false;
    VrUnlock();
}

static void VrMirrorFrame() {
    const bool lock = g_vr.size.lock;
    const int mirror = g_vr.cfg.mirror;
    if (!s_s5Pending && mirror == s_s5Mirror && lock == s_s5LockSeen) return;
    const HWND hwnd = VrGameHwnd();
    if (!hwnd) { // stays pending
        if (!s_s5NoWndLogged) VrLog("vr-size: S5 game window [XD+0x88] not available");
        s_s5NoWndLogged = true;
        return;
    }
    s_s5Pending = false;
    s_s5Mirror = mirror;
    s_s5LockSeen = lock;
    if (lock && mirror != VRSZ_KEEP) VrMirrorApply(hwnd, mirror);
    else if (!lock && s_s5Saved) VrMirrorRestore(hwnd);
}

// ============================================================================================
// A11. Size requests and the S3 switch
// ============================================================================================
// The static checks of a request; NULL = it would queue (*w x *h, *lockReq). logClamp: the clamp line (requests only).
static const char* VrSizeVerdict(int what, UINT* w, UINT* h, bool* lockReq, bool logClamp, char* buf, size_t cap) {
    if (!g_vr.cfg.enabled) return "[VR] Enabled=0 for this run";
    if (!g_vr.d3d.exDevice) {
        _snprintf_s(buf, cap, _TRUNCATE, "no Ex device: %s", g_vr.d3d.exWhy[0] ? g_vr.d3d.exWhy : "none created");
        return buf;
    }
    if (g_vr.d3d.deviceDead) return "the device is lost (hung / removed): restart the game";
    if (!g_vr.gate[VRG_SWITCH].ok) {
        _snprintf_s(buf, cap, _TRUNCATE, "gate SWITCH refused: %s", g_vr.gate[VRG_SWITCH].why);
        return buf;
    }
    if (!g_vr.cfg.forceWindowed) return "ForceWindowed=0: the size lock needs the windowed device";
    const bool lockOn = g_vr.size.lock;
    const int act = what == VRREQ_TOGGLE ? (lockOn ? VRREQ_UNLOCK : VRREQ_LOCK) : what;
    if (act == VRREQ_LOCK) {
        BYTE b90 = 0;
        if (!VrReadXd90(&b90)) return "XD [0x99B5EC] unreadable: size lock refused";
        if (b90 != 0) {
            _snprintf_s(buf, cap, _TRUNCATE, "game windowed mode (XD+0x90 = %u): size lock refused", b90);
            return buf;
        }
    }
    if (g_vr.size.state == VRSW_WAITING) return "a size switch is waiting";
    if (g_vr.size.state == VRSW_PENDING) return "a size switch is running";
    UINT tw = 0, th = 0;
    if (act == VRREQ_LOCK) {
        const int res = g_vr.cfg.resolution;
        if (res == VRSZ_GAME) return "Resolution=game: no size lock";
        if (res == VRSZ_AUTO) {
            VrHintCopy();
            if (!s_hint.recOk || !s_hint.recW || !s_hint.recH)
                return "Resolution=auto needs the runtime's recommended size (Enter VR or Run probe)";
            UINT scale = g_vr.cfg.renderScale100;
            if (scale < 50 || scale > 200) scale = 100;
            tw = s_hint.recW * scale / 100;
            th = s_hint.recH * scale / 100;
        } else {
            tw = VrSizeW(res);
            th = VrSizeH(res);
        }
        VrClampSize(&tw, &th, logClamp);
        if (lockOn && tw == g_vr.size.lockW && th == g_vr.size.lockH) {
            _snprintf_s(buf, cap, _TRUNCATE, "already locked at %ux%u", tw, th);
            return buf;
        }
    } else {
        if (!lockOn) return "the size lock is off";
        tw = g_vr.size.gameW;
        th = g_vr.size.gameH;
    }
    if (w) *w = tw;
    if (h) *h = th;
    if (lockReq) *lockReq = act == VRREQ_LOCK;
    return NULL;
}

const char* VrD3d9SizeWhy(int what, UINT* w, UINT* h) {
    static char buf[160];
    return VrSizeVerdict(what, w, h, NULL, false, buf, sizeof(buf));
}

const char* VrD3d9RequestSize(int what) {
    static char buf[160];
    UINT w = 0, h = 0;
    bool lockReq = false;
    const char* why = VrSizeVerdict(what, &w, &h, &lockReq, true, buf, sizeof(buf));
    if (why) {
        VrLog("vr-size: request refused: %s", why);
        return why;
    }
    VrLock();
    g_vr.size.state = VRSW_WAITING;
    g_vr.size.reqLock = lockReq;
    g_vr.size.reqW = w;
    g_vr.size.reqH = h;
    g_vr.size.waitWhy[0] = 0;
    VrUnlock();
    VrLog("vr-size: request %s %ux%u queued", lockReq ? "lock" : "game size", w, h);
    return NULL;
}

// A queued / pending switch ends without a Reset: with the lock off no lock stint started, so the saved state goes too
static void VrSwitchDrop(const char* result) {
    VrLock();
    g_vr.size.state = VRSW_IDLE;
    VrCopy(g_vr.size.lastResult, sizeof(g_vr.size.lastResult), result);
    if (!g_vr.size.lock) g_vr.size.gameXdSaved = false;
    VrUnlock();
}

bool VrD3d9DropQueuedSize(const char* why) {
    if (g_vr.size.state != VRSW_WAITING) return false;
    const bool lockReq = g_vr.size.reqLock;
    const UINT w = g_vr.size.reqW, h = g_vr.size.reqH;
    char r[96];
    _snprintf_s(r, sizeof(r), _TRUNCATE, "queued request dropped: %s", why ? why : "?");
    VrSwitchDrop(r);
    VrLog("vr-size: queued request %s %ux%u dropped (%s)", lockReq ? "lock" : "game size", w, h, why ? why : "?");
    return true;
}

// PENDING at a Present: no Reset has consumed the switch yet
static void VrSizePending() {
    BYTE b = 0;
    DWORD at = 0;
    const bool ok = VrReadS3(&b, &at);
    if (ok && b == 1) { // the recovery has not run yet (a Present outside the main loop's flag test)
        VrLock();
        const UINT n = ++g_vr.size.pendingPresents;
        VrUnlock();
        if (n == 1) VrLog("vr-size: Present while the S3 flag is set: the switch stays pending");
        return;
    }
    VrSwitchDrop("S3 flag cleared without a Reset: dropped");
    VrLog("vr-size: S3 flag cleared without a Reset (flag 0x%02X): switch dropped", ok ? b : 0xFF);
}

// WAITING: the dynamic gates in order; the first failing one holds the request (logged on change)
static void VrSizeWaiting() {
    char why[96] = "";
    const int flow = VrFlowRaw();
    DWORD movie = 0, at = 0;
    BYTE s3 = 0, b90 = 0;
    if (flow != 3 && flow != 4) _snprintf_s(why, sizeof(why), _TRUNCATE, "game flow %d (switches run in flows 3 and 4)", flow);
    else if (!VrReadDword(kMoviePtr, &movie)) VrCopy(why, sizeof(why), "movie pointer [0xAAA258] unreadable");
    else if (movie) VrCopy(why, sizeof(why), "a movie plays");
    else if (!VrReadS3(&s3, &at)) VrCopy(why, sizeof(why), "app pointer [0x99033C] unreadable");
    else if (s3 != 0) VrCopy(why, sizeof(why), "the game's own device recovery is pending");
    else if (GetTickCount() - g_vr.size.lastSwitchTick < 1000) VrCopy(why, sizeof(why), "at most one switch per second");
    else if (g_vr.share.state != VRSH_IDLE) VrCopy(why, sizeof(why), "the probe's share test holds a texture");
    else if (g_vr.size.reqLock && (!VrReadXd90(&b90) || b90 != 0))
        _snprintf_s(why, sizeof(why), _TRUNCATE, "game windowed mode (XD+0x90 = %u)", b90);
    if (why[0]) {
        if (strcmp(why, g_vr.size.waitWhy) != 0) {
            VrSetText(g_vr.size.waitWhy, sizeof(g_vr.size.waitWhy), why);
            VrLog("vr-size: waiting: %s", why);
        }
        return;
    }
    if (g_vr.size.reqLock && !g_vr.size.lock) { // unlocked -> locked transition
        if (!VrSaveGameState()) {
            VrSwitchDrop("XD unreadable: request dropped");
            VrLog("vr-size: XD [0x99B5EC] unreadable: request dropped");
            return;
        }
        s_x90Logged = false;
    }
    VrLock();
    g_vr.size.state = VRSW_PENDING;
    g_vr.size.pendingPresents = 0;
    g_vr.size.waitWhy[0] = 0;
    VrUnlock();
    if (!VrWriteS3(at)) {
        VrSwitchDrop("S3 flag write failed: request dropped");
        VrLog("vr-size: S3 flag [0x%08X] write failed: request dropped", at);
        return;
    }
    VrLog("vr-size: S3 switch %ux%u -> %ux%u (flag [0x%08X] = 1)", g_vr.d3d.bbW, g_vr.d3d.bbH, g_vr.size.reqW, g_vr.size.reqH,
          at);
}

static void VrSizeFrame() {
    if (g_vr.size.state == VRSW_PENDING) VrSizePending();
    else if (g_vr.size.state == VRSW_WAITING) VrSizeWaiting();
}

// ---- Fullscreen Ex device: display mode changes (D4) ----
// A D3D9Ex device is never lost; its Present returns S_PRESENT_MODE_CHANGED when the display mode differs from the swap
// chain's and keeps returning it until a Reset. The game resets only after D3DERR_DEVICELOST, so on the fullscreen Ex
// device that code requests the game's own device recovery (the S3 byte): its Reset reaches VrResetDevice, which passes
// the adapter's mode to ResetEx. Gates (the first failing one holds the request, logged on change): SWITCH, game flow 3 /
// 4, no movie, the game's flag clear, no size switch queued or running, the probe's share slot idle, the game window in
// the foreground and not minimized, one request per second, three per episode. An episode ends at a Present that
// returns S_OK. S_PRESENT_OCCLUDED (minimized) maps to S_OK for the game without a request.
static UINT s_fsReqs;             // requests in this episode
static DWORD s_fsReqTick;         // GetTickCount of the last request
static bool s_fsCapLogged;

static void VrFsWait(const char* why) {
    if (strcmp(why, g_vr.d3d.fullscreenWait) == 0) return;
    VrSetText(g_vr.d3d.fullscreenWait, sizeof(g_vr.d3d.fullscreenWait), why);
    if (why[0]) VrLog("vr-d3d9: D4 S_PRESENT_MODE_CHANGED: device recovery waiting: %s", why);
}

// Main thread, after every real Present on the Ex device (raw = the runtime's result)
static void VrFsModeFrame(HRESULT raw) {
    if (raw == S_OK) {
        if (s_fsReqs) VrLog("vr-d3d9: D4 Present S_OK again after %u device recover%s", s_fsReqs, s_fsReqs == 1 ? "y" : "ies");
        s_fsReqs = 0;
        s_fsCapLogged = false;
        if (g_vr.d3d.fullscreenWait[0]) VrFsWait("");
        return;
    }
    if (raw != kHrModeChanged || g_vr.d3d.windowed) return;
    if (s_fsReqs >= 3) {
        if (!s_fsCapLogged) VrLog("vr-d3d9: D4 S_PRESENT_MODE_CHANGED after 3 device recoveries: no further request until a "
                                  "Present returns S_OK");
        s_fsCapLogged = true;
        VrFsWait("3 recoveries in this episode");
        return;
    }
    char why[96] = "";
    const int flow = VrFlowRaw();
    DWORD movie = 0, at = 0;
    BYTE s3 = 0;
    const HWND gw = VrGameHwnd();
    if (!g_vr.gate[VRG_SWITCH].ok) _snprintf_s(why, sizeof(why), _TRUNCATE, "gate SWITCH refused: %s", g_vr.gate[VRG_SWITCH].why);
    else if (flow != 3 && flow != 4) _snprintf_s(why, sizeof(why), _TRUNCATE, "game flow %d (recoveries run in flows 3 and 4)", flow);
    else if (!VrReadDword(kMoviePtr, &movie)) VrCopy(why, sizeof(why), "movie pointer [0xAAA258] unreadable");
    else if (movie) VrCopy(why, sizeof(why), "a movie plays");
    else if (!VrReadS3(&s3, &at)) VrCopy(why, sizeof(why), "app pointer [0x99033C] unreadable");
    else if (s3 != 0) VrCopy(why, sizeof(why), "the game's own device recovery is pending");
    else if (g_vr.size.state != VRSW_IDLE) VrCopy(why, sizeof(why), "a size switch is queued or running");
    else if (g_vr.share.state != VRSH_IDLE) VrCopy(why, sizeof(why), "the probe's share test holds a texture");
    else if (!gw || GetForegroundWindow() != gw || IsIconic(gw)) VrCopy(why, sizeof(why), "the game window is not active");
    else if (s_fsReqTick && GetTickCount() - s_fsReqTick < 1000) VrCopy(why, sizeof(why), "at most one request per second");
    if (why[0]) {
        VrFsWait(why);
        return;
    }
    if (!VrWriteS3(at)) {
        VrFsWait("S3 flag write failed");
        return;
    }
    s_fsReqs++;
    s_fsReqTick = GetTickCount();
    VrLock();
    g_vr.d3d.fullscreenRecoveries++;
    g_vr.d3d.fullscreenWait[0] = 0;
    VrUnlock();
    VrLog("vr-d3d9: D4 S_PRESENT_MODE_CHANGED on the fullscreen Ex device: the game's device recovery requested (flag "
          "[0x%08X] = 1, request %u of this episode)", at, s_fsReqs);
}

// ============================================================================================
// Tick timing: update / render hooks, window publish, 10 s line
// ============================================================================================
// XApp vt[23] / vt[24] (thiscall, no arguments; the stock function is called directly: the slot held it when the hook
// went in). Every call is timed; an update call from the stock tick body or the VR limiter's tick counts one tick.
static DWORD __fastcall VrHook_AppUpdate(void* app, void* edx) {
    const DWORD ret = (DWORD)_ReturnAddress();
    const bool loopTick = s_loopTick;
    s_loopTick = false;
    const LONGLONG t0 = VrTkStart();
    const DWORD r = ((AppFn_t)kAppUpdate)(app, edx);
    VrTkEnd(VRTK_UPDATE, t0);
    if (t0 && (ret == kRetTickUpdate || loopTick)) s_tkTicks++;
    return r;
}
void VrD3d9TickFromLoop() { s_loopTick = true; }
static DWORD __fastcall VrHook_AppRender(void* app, void* edx) {
    const LONGLONG t0 = VrTkStart();
    const DWORD r = ((AppFn_t)kAppRender)(app, edx);
    VrTkEnd(VRTK_RENDER, t0);
    return r;
}

// Once, at the first Present on the Ex device (main thread): both slots swapped only while they hold the stock functions.
static void VrTickInstall() {
    s_tkTried = true;
    s_tkWhy[0] = 0;
    DWORD cur = 0;
    const DWORD hookU = (DWORD)&VrHook_AppUpdate, hookR = (DWORD)&VrHook_AppRender;
    if (!g_vr.gate[VRG_TICK].ok) {
        _snprintf_s(s_tkWhy, sizeof(s_tkWhy), _TRUNCATE, "gate TICK refused: %s", g_vr.gate[VRG_TICK].why);
    } else if (!VrSwapDword(kSlotUpdate, kAppUpdate, hookU, &cur) && cur != hookU) {
        _snprintf_s(s_tkWhy, sizeof(s_tkWhy), _TRUNCATE, "app vtable slot 0x6F8718 = 0x%08X (not update)", cur);
    } else if (!VrSwapDword(kSlotRender, kAppRender, hookR, &cur) && cur != hookR) {
        _snprintf_s(s_tkWhy, sizeof(s_tkWhy), _TRUNCATE, "app vtable slot 0x6F871C = 0x%08X (not render)", cur);
        VrSwapDword(kSlotUpdate, hookU, kAppUpdate, &cur); // both or neither
    }
    s_tkHooked = !s_tkWhy[0];
    if (s_tkHooked) VrLog("vr-tick: update / render timing hooks in the app vtable (0x6F8718 / 0x6F871C)");
    else VrLog("vr-tick: update / render timing hooks not installed (%s): ticks, update and render not measured", s_tkWhy);
}

static void VrTkMarkNow(VrTkMark* m, LONGLONG now) {
    m->at = now;
    memcpy(m->q, s_tkQ, sizeof(s_tkQ));
    memcpy(m->n, s_tkN, sizeof(s_tkN));
    m->ticks = s_tkTicks;
    m->finals = s_tkFinal;
}

// Window statistics from mark m to the QPC value of the second argument
static void VrTkFill(const VrTkMark& m, LONGLONG now, VrTickStatus* o) {
    memset(o, 0, sizeof(*o));
    const double secs = (double)(now - m.at) / (double)s_tkFreq;
    if (!(secs > 0.0)) return;
    o->hooked = s_tkHooked;
    VrCopy(o->why, sizeof(o->why), s_tkWhy);
    o->releaseHooked = s_tkRelHooked && !s_tkRelFailed;
    o->windowS = (float)secs;
    const UINT ticks = s_tkTicks - m.ticks;
    o->ticks = ticks;
    o->tickHz = (float)(ticks / secs);
    o->tickMs = ticks ? (float)(secs * 1000.0 / ticks) : 0.0f;
    o->finalReleases = s_tkFinal - m.finals;
    double known = 0.0;
    for (int k = 0; k < VRTK_N; k++) {
        const DWORD n = s_tkN[k] - m.n[k];
        const double ms = (double)(s_tkQ[k] - m.q[k]) * 1000.0 / (double)s_tkFreq;
        VrTickPart& p = o->part[k];
        p.callsPerSec = (float)(n / secs);
        p.msPerSec = (float)(ms / secs);
        p.msPerCall = n ? (float)(ms / n) : 0.0f;
        p.callsPerTick = ticks ? (float)((double)n / ticks) : 0.0f;
        p.msPerTick = ticks ? (float)(ms / ticks) : 0.0f;
        if (k <= VRTK_PROXY) known += p.msPerTick;
    }
    o->otherMsPerTick = (ticks && o->tickMs > known) ? (float)(o->tickMs - known) : 0.0f;
    DWORD fl = 0, ce = 0, ra = 0;
    o->rateOk = g_vr.gate[VRG_TICK].ok && VrReadDword(kRateFloor, &fl) && VrReadDword(kRateCeil, &ce) &&
                VrReadDword(kRate, &ra);
    if (o->rateOk) {
        o->rateFloor = (int)fl;
        o->rateCeil = (int)ce;
        o->rate = (int)ra;
    }
}

static void VrTickLog10(const VrTickStatus& t) {
    const VrTickPart* p = t.part;
    char head[256];
    if (t.ticks)
        _snprintf_s(head, sizeof(head), _TRUNCATE,
                    "%.1f ticks/s (%.2f ms per tick: update %.2f render %.2f present %.2f proxy %.2f other %.2f)", t.tickHz,
                    t.tickMs, p[VRTK_UPDATE].msPerTick, p[VRTK_RENDER].msPerTick, p[VRTK_PRESENT].msPerTick,
                    p[VRTK_PROXY].msPerTick, t.otherMsPerTick);
    else
        _snprintf_s(head, sizeof(head), _TRUNCATE, "ticks not measured (%s); per second: present %.1f x %.2f ms, proxy %.2f ms",
                    t.why[0] ? t.why : "no tick in the window", p[VRTK_PRESENT].callsPerSec, p[VRTK_PRESENT].msPerCall,
                    p[VRTK_PROXY].msPerSec);
    char rate[48];
    if (t.rateOk) _snprintf_s(rate, sizeof(rate), _TRUNCATE, "%d (%d..%d)", t.rate, t.rateFloor, t.rateCeil);
    else VrCopy(rate, sizeof(rate), "n/a");
    VrLog("vr-tick: 10 s: %s | limiter rate %s | per second: D2 create %.1f x %.3f ms, release %.1f x %.3f ms "
          "(%u destroyed), D3 lock %.1f x %.3f ms, unlock %.1f x %.3f ms | ms per tick: D2 create %.2f release %.2f, "
          "D3 lock %.2f unlock %.2f",
          head, rate, p[VRTK_TEXCREATE].callsPerSec, p[VRTK_TEXCREATE].msPerCall, p[VRTK_TEXRELEASE].callsPerSec,
          p[VRTK_TEXRELEASE].msPerCall, t.finalReleases, p[VRTK_LOCK].callsPerSec, p[VRTK_LOCK].msPerCall,
          p[VRTK_UNLOCK].callsPerSec, p[VRTK_UNLOCK].msPerCall, p[VRTK_TEXCREATE].msPerTick, p[VRTK_TEXRELEASE].msPerTick,
          p[VRTK_LOCK].msPerTick, p[VRTK_UNLOCK].msPerTick);
}

// ---- lock attribution: window statistics and the 10 s lines ----
static double VrLkMs(LONGLONG q) { return s_tkFreq ? (double)q * 1000.0 / (double)s_tkFreq : 0.0; }

static void VrLkName(DWORD caller, DWORD next, char* buf, size_t cap) {
    if (caller == kRetAnimate) VrCopy(buf, cap, "Animate");
    else if (caller == kRetBind) VrCopy(buf, cap, "Bind");
    else if (caller == kRetSetImage) VrCopy(buf, cap, "SetImage");
    else if (caller == kRetSetFrame && next == kRetAnimEvent) VrCopy(buf, cap, "SetFrame<SetTextureAnimFrame");
    else if (caller == kRetSetFrame) _snprintf_s(buf, cap, _TRUNCATE, "SetFrame<0x%06X", next);
    else _snprintf_s(buf, cap, _TRUNCATE, "0x%06X", caller);
}

// The window's statistics (secs = its length): top lock callers by time, top creators by creates, levels, first lock of
// a tick, upload counts, pool
static void VrLkFill(const VrLkAcc& a, double secs, VrLockWindow* o) {
    memset(o, 0, sizeof(*o));
    const UINT cfg = g_vr.cfg.lockMode < VRLM_COUNT ? g_vr.cfg.lockMode : (UINT)VRLM_UPLOAD;
    o->mode = s_ldOk ? (s_lmLast < VRLM_COUNT ? s_lmLast : cfg) : (UINT)VRLM_DYNAMIC;
    o->modeOk = s_ldOk;
    VrCopy(o->modeWhy, sizeof(o->modeWhy), s_ldWhy);
    VrUpStatus();
    o->poolEntries = g_vr.d3d.poolEntries;
    o->poolBusy = g_vr.d3d.poolBusy;
    o->poolBytes = g_vr.d3d.poolBytes;
    o->uploadFails = a.uploadFails;
    o->oneShots = a.oneShots;
    o->fallbacks = a.fallbacks;
    o->lateRefused = a.lateRefused;
    o->discards = a.discards;
    o->attribMiss = a.attribMiss;
    if (!(secs > 0.0)) return;
    bool used[VRLK_CR_SLOTS > VRLK_SITE_SLOTS ? VRLK_CR_SLOTS : VRLK_SITE_SLOTS];
    memset(used, 0, sizeof(used));
    while (o->nSite < VRLK_SITES) {
        int best = -1;
        for (int i = 0; i < VRLK_SITE_SLOTS; i++)
            if (a.site[i].n && !used[i] && (best < 0 || a.site[i].q > a.site[best].q)) best = i;
        if (best < 0) break;
        used[best] = true;
        const VrLkSite& s = a.site[best];
        VrLockSiteStat& d = o->site[o->nSite++];
        d.ret = s.ret;
        d.perSec = (float)(s.n / secs);
        d.msPerCall = (float)(VrLkMs(s.q) / s.n);
        d.msPerSec = (float)(VrLkMs(s.q) / secs);
        d.maxMs = (float)VrLkMs(s.maxQ);
        d.firstPerSec = (float)(s.firstN / secs);
        d.firstMsPerCall = s.firstN ? (float)(VrLkMs(s.firstQ) / s.firstN) : 0.0f;
    }
    memset(used, 0, sizeof(used));
    while (o->nCreator < VRLK_CREATORS) {
        int best = -1;
        for (int i = 0; i < VRLK_CR_SLOTS; i++) {
            const VrLkCr& c = a.cr[i];
            if (!c.caller || used[i] || !(c.creates || c.locks)) continue;
            if (best < 0 || c.creates > a.cr[best].creates || (c.creates == a.cr[best].creates && c.locks > a.cr[best].locks))
                best = i;
        }
        if (best < 0) break;
        used[best] = true;
        const VrLkCr& c = a.cr[best];
        VrLockCreatorStat& d = o->creator[o->nCreator++];
        d.caller = c.caller;
        d.next = c.next;
        d.createsPerSec = (float)(c.creates / secs);
        d.createMsPerCall = c.creates ? (float)(VrLkMs(c.createQ) / c.creates) : 0.0f;
        d.locksPerSec = (float)(c.locks / secs);
        d.lockMsPerSec = (float)(VrLkMs(c.lockQ) / secs);
        d.firstLockMsPerCall = c.firstN ? (float)(VrLkMs(c.firstQ) / c.firstN) : 0.0f;
        d.finalsPerSec = (float)(c.finals / secs);
        d.fmt = c.fmt;
        d.w = c.w;
        d.h = c.h;
        d.levels = c.levels;
        d.frames = c.frames;
        d.fps = c.fps;
        d.obj = c.obj;
    }
    for (int l = 0; l < VRLK_LEVELS; l++) {
        o->levelPerSec[l] = (float)(a.levelN[l] / secs);
        o->levelMsPerCall[l] = a.levelN[l] ? (float)(VrLkMs(a.levelQ[l]) / a.levelN[l]) : 0.0f;
    }
    o->tickFirstPerSec = (float)(a.tickFirstN / secs);
    o->tickFirstMsPerCall = a.tickFirstN ? (float)(VrLkMs(a.tickFirstQ) / a.tickFirstN) : 0.0f;
    o->tickRestMsPerCall = a.restN ? (float)(VrLkMs(a.restQ) / a.restN) : 0.0f;
    o->uploadsPerSec = (float)(a.uploads / secs);
    o->uploadMsPerCall = a.uploads ? (float)(VrLkMs(a.uploadQ) / a.uploads) : 0.0f;
}

static void VrCat(char* buf, size_t cap, const char* fmt, ...) {
    const size_t at = strlen(buf);
    if (at + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf + at, cap - at, _TRUNCATE, fmt, ap);
    va_end(ap);
}

// [VR] Log >= 1, every 10 s after the vr-tick line: the lock callers, levels, upload path and pool; then the creators
static void VrLkLog10(const VrLockWindow& w) {
    char line[960];
    line[0] = 0;
    VrCat(line, sizeof(line), "vr-tick: 10 s locks: LockMode %s", kLmName[w.mode < VRLM_COUNT ? w.mode : 0]);
    if (!w.modeOk) VrCat(line, sizeof(line), " (loader gate refused: %s)", w.modeWhy);
    VrCat(line, sizeof(line), " | by caller:");
    for (int i = 0; i < w.nSite && i < 4; i++) {
        const VrLockSiteStat& s = w.site[i];
        VrCat(line, sizeof(line), "%s 0x%06X %.1f/s x %.3f ms (max %.2f", i ? "," : "", s.ret, s.perSec, s.msPerCall, s.maxMs);
        if (s.firstPerSec > 0.0f)
            VrCat(line, sizeof(line), "; first of texture %.1f/s x %.3f ms", s.firstPerSec, s.firstMsPerCall);
        VrCat(line, sizeof(line), ")");
    }
    if (!w.nSite) VrCat(line, sizeof(line), " none");
    VrCat(line, sizeof(line), " | first of tick %.1f/s x %.3f ms, the rest %.3f ms | ms per lock by level:", w.tickFirstPerSec,
          w.tickFirstMsPerCall, w.tickRestMsPerCall);
    for (int l = 0; l < VRLK_LEVELS; l++)
        if (w.levelPerSec[l] > 0.0f) VrCat(line, sizeof(line), " L%d %.3f", l, w.levelMsPerCall[l]);
    VrCat(line, sizeof(line), " | upload %.1f/s x %.3f ms, fails %u, one-shot %u, fallback %u, late refused %u, discard %u, "
          "attribution miss %u | pool %u (%u KB, busy %u)", w.uploadsPerSec, w.uploadMsPerCall, w.uploadFails, w.oneShots,
          w.fallbacks, w.lateRefused, w.discards, w.attribMiss, w.poolEntries, w.poolBytes / 1024, w.poolBusy);
    VrLog("%s", line);
    line[0] = 0;
    VrCat(line, sizeof(line), "vr-tick: 10 s creators:");
    for (int i = 0; i < w.nCreator && i < 5; i++) {
        const VrLockCreatorStat& c = w.creator[i];
        char name[48], fm[16];
        VrLkName(c.caller, c.next, name, sizeof(name));
        VrFmtText(c.fmt, fm, sizeof(fm));
        const float lpc = c.createsPerSec > 0.0f ? c.locksPerSec / c.createsPerSec : 0.0f;
        VrCat(line, sizeof(line), "%s %s %.1f/s (create %.3f ms, %.1f locks each, locks %.2f ms/s, first %.3f ms, destroyed "
              "%.1f/s; %s %ux%u lv %u frames %u fps %u)", i ? "," : "", name, c.createsPerSec, c.createMsPerCall, lpc,
              c.lockMsPerSec, c.firstLockMsPerCall, c.finalsPerSec, fm, c.w, c.h, c.levels, (unsigned)c.frames,
              (unsigned)c.fps);
    }
    if (!w.nCreator) VrCat(line, sizeof(line), " none");
    VrLog("%s", line);
}

// Every Present on the Ex device (main thread, device alive): start of the counting at the first one, the hooks once,
// the window publish about once per second, the 10 s line ([VR] Log >= 1)
static void VrTickFrame() {
    const LONGLONG now = VrTkNow();
    if (!s_tkFreq) {
        LARGE_INTEGER f;
        if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return;
        s_tkFreq = f.QuadPart;
        VrTkMarkNow(&s_tkWin, now);
        VrTkMarkNow(&s_tk10, now);
    }
    if (!s_tkTried) VrTickInstall();
    if (now - s_tkWin.at >= s_tkFreq) {
        VrTickStatus t;
        VrTkFill(s_tkWin, now, &t);
        VrLkFill(s_lk[0], (double)(now - s_tkWin.at) / (double)s_tkFreq, &t.lock);
        memset(&s_lk[0], 0, sizeof(s_lk[0]));
        t.windows = ++s_tkWindows;
        VrLock();
        g_vr.tick = t;
        VrUnlock();
        VrTkMarkNow(&s_tkWin, now);
    }
    if (now - s_tk10.at >= 10 * s_tkFreq) {
        if (g_vr.cfg.log >= 1) {
            VrTickStatus t;
            VrTkFill(s_tk10, now, &t);
            VrTickLog10(t);
            VrLkFill(s_lk[1], (double)(now - s_tk10.at) / (double)s_tkFreq, &t.lock);
            VrLkLog10(t.lock);
        }
        memset(&s_lk[1], 0, sizeof(s_lk[1]));
        VrTkMarkNow(&s_tk10, now);
    }
}

// ============================================================================================
// A13. Present hook (D4 codes, per-frame order)
// ============================================================================================
// VA sample + D2 summary at each level load (flow 3 after a loading flow, or a new map hash) and after a size switch
static void VrLevelVa() {
    if (s_d2SumPending) {
        s_d2SumPending = false;
        VrD2Summary();
    }
    const int flow = VrFlowRaw();
    if (flow == 2 || flow == 0xA || flow == 0x17) {
        s_loadSeen = true;
        return;
    }
    if (flow != 3) return;
    DWORD map = 0;
    VrReadDword(kMapHash, &map);
    if (!s_loadSeen && map == s_lastMap) return;
    s_loadSeen = false;
    s_lastMap = map;
    VrVaLog("level load");
    VrD2Summary();
}

static HRESULT VrMapPresent(HRESULT hr, bool onMain) {
    if (hr == kHrOccluded) { g_vr.d3d.presentOccluded++; return S_OK; }
    if (hr == kHrModeChanged) { g_vr.d3d.presentModeChanged++; return S_OK; }
    if (hr == D3DERR_DEVICELOST) { g_vr.d3d.presentLost++; return hr; } // the game's own recovery runs; Hook_Reset rewrites
    if (hr != kHrHung && hr != kHrRemoved) return hr;
    if (hr == kHrHung) g_vr.d3d.presentHung++;
    else g_vr.d3d.presentRemoved++;
    if (g_vr.d3d.deviceDead) return hr;
    VrLock();
    g_vr.d3d.deviceDead = true;
    VrUnlock();
    VrLog("vr-d3d9: D4 Present -> 0x%08X (%s): VR off, overlay drawing off; restart the game", (unsigned)hr,
          hr == kHrHung ? "DEVICEHUNG" : "DEVICEREMOVED");
    if (onMain) {
        VrShareDrop("device lost (hung / removed)");
        VrRenderOnDeviceGone("device lost (hung / removed)");
        VrHudOnDeviceGone("device lost (hung / removed)");
    }
    return hr; // the game ignores it (only DEVICELOST is tested)
}

// The desktop Present. In an XR frame of the VR limiter (D4): swap chain 0 with D3DPRESENT_DONOTWAIT; a busy GPU answers
// D3DERR_WASSTILLDRAWING and that desktop frame is dropped (S_OK, counted); no swap chain = the device Present.
static const HRESULT kHrStillDrawing = (HRESULT)0x8876021CL; // D3DERR_WASSTILLDRAWING
static HRESULT VrDeskPresent(const VrDevVt* e, IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd,
                             const RGNDATA* dirty, bool onMain) {
    if (!onMain || !VrLoopInFrame()) return e->oPresent(dev, src, dst, wnd, dirty);
    IDirect3DSwapChain9* sc = NULL;
    if (FAILED(dev->GetSwapChain(0, &sc)) || !sc) return e->oPresent(dev, src, dst, wnd, dirty);
    HRESULT hr = sc->Present(src, dst, wnd, dirty, D3DPRESENT_DONOTWAIT);
    sc->Release();
    if (hr == kHrStillDrawing) {
        VrLoopNoteMirrorBusy();
        hr = S_OK;
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE VrHook_Present(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd,
                                                const RGNDATA* dirty) {
    const VrDevVt* e = VrDevEntry(dev);
    if (dev != s_dev) return e->oPresent(dev, src, dst, wnd, dirty);
    const bool onMain = GetCurrentThreadId() == g_vr.d3d.devTid;
    const LONGLONG tIn = onMain ? VrTkNow() : 0; // the hook's own time = total minus the runtime's Present
    if (onMain) ReadableFastFrame(); // the per-frame region cache of the guarded game reads starts empty
    if (onMain) VrShareService(dev); // also with a dead device: answers FAILED, releases
    if (onMain && !g_vr.d3d.deviceDead) {
        VrTickFrame(); // tick timing: hooks once, window publish, 10 s line
        VrMirrorFrame();
        VrLevelVa();
        VrCoreVrFrame(dev); // the VR mode controller: Enter / Exit VR stint, eye size, [0x90C290]
        VrMoochFrame();     // Mooch steering: gates, flight-target writes, release (VR on or off)
        VrFpFrame();        // first person: view state, B, rig writes, eye anchor, body plan, hide list, blink
        VrBodyFrame();      // visible body: restores, flat test, patch sites, status
        VrRenderFrame(dev); // stereo: arm / disarm, eye texture, timings, status
        VrHudFrame(dev);    // HUD panel: gate, sites, target (headset session or PanelFlatTest)
    }
    HRESULT hr = S_OK;
    LONGLONG tPresent = 0;
    bool presented = false;
    if (onMain && !g_vr.d3d.deviceDead && VrRenderSkipPresent(dev)) {
        // MirrorMode=off / MirrorFps: this frame's eyes are in the eye texture; the desktop keeps its last picture
    } else {
        const LONGLONG t0 = VrTkStart();
        hr = VrDeskPresent(e, dev, src, dst, wnd, dirty, onMain);
        if (t0) {
            tPresent = VrTkNow() - t0;
            VrTkAdd(VRTK_PRESENT, tPresent);
        }
        g_vr.d3d.presents++;
        presented = true;
    }
    const HRESULT raw = hr;
    hr = VrMapPresent(hr, onMain);
    if (onMain && !g_vr.d3d.deviceDead) {
        if (presented) VrFsModeFrame(raw); // fullscreen: S_PRESENT_MODE_CHANGED -> the game's device recovery
        VrSizeFrame();
    }
    if (tIn && s_tkFreq) VrTkAdd(VRTK_PROXY, VrTkNow() - tIn - tPresent);
    return hr;
}
