// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR limiter (contract: gpig_vr.h).
//   F1  0x6142FF call 0x6140FD (the game's adaptive limiter, called by the tick wrapper app vt+0x58 0x6142E2) ->
//       VrHook_Limiter from Enter VR to the end of the headset stint. With a running session one call = one XR frame = one
//       game tick:
//       xrWaitFrame (the only wait) paces the game, then the tick body the stock limiter runs (QPC stamp 0x69EBC8, frame
//       stamp 0x67A929, update app vt+0x5C, XDisplay Present 0x6510A5, render app vt+0x60 unless the game's device
//       recovery is pending), with xrBeginFrame between the Present and the render, the eye texture's GPU wait and the
//       frame submit after the render. Without a running session (bring-up, size switch, headset off, dashboard, lost
//       session) every call goes to the stock limiter.
//   F2  the tick rate of each XR frame from the predicted display times (a carried remainder keeps the game clock on the
//       display clock), set through the proxy's per-tick rate hook (ProxySetRate: 0x60B137 + the timing fixes' rate gates).
//   F3  after each XR frame the stock limiter's deadline [app+0x88/0x8C] = the current QPC and its rate [app+0x90] = the VR
//       rate, so a stock call after it ticks at once and from the same rate (no hitch, no ramp).
//   F4  VrWndFilter (called by the overlay's window procedure after the overlay's own message feed): while VR is on,
//       WM_ACTIVATEAPP(FALSE) and WM_KILLFOCUS are answered by DefWindowProcA, so the game stays active (its
//       WM_ACTIVATEAPP handler stops the tick loop, its WM_KILLFOCUS handler pauses movies); WM_DESTROY of the game window
//       ends the session at once. The game confines the cursor to its client area on every tick (0x457E20 -> 0x654F27 ->
//       ClipCursor, while [0x912159] is set: always with XD+0x90 == 0, which the eye size needs) and releases it only on
//       its deactivate path (0x457DC0(0) -> ClipCursor(NULL)), which F4 skips: VrWndClipFree tells the hook of the game's
//       ClipCursor import (gpig_input.cpp) to release the cursor instead while VR is on and another window is in front.
//       Enter VR needs both hooks (VrCoreEnterWhy).
//   D4  counter of desktop Presents that answered D3DERR_WASSTILLDRAWING (gpig_vr_d3d9.cpp drops them in XR frames).
// This file is the only caller of VrXrWaitFrame / VrXrBeginFrame / VrXrSubmit / VrRenderEyeWait / ProxySetRate: a
// different pacing (for example a fixed-step simulation with render-rate presentation) replaces this file's frame body
// and keeps the session, eye texture and mode-controller interfaces.
// Nothing here acts with [VR] Enabled=0 or before the first Enter VR (the site keeps the game's bytes).
// Threads: the device thread (the game's main thread) only. Game calls stay outside every __try here: an exception there
// reaches the tick wrapper's own handler as in the stock game.
#include "gpig_vr.h"
#include "gpig_internal.h"
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ============================================================================================
// L1. Engine addresses and typedefs (2009-06-04 Steam build; every use sits behind the F1 gate)
// ============================================================================================
static const DWORD kF1Site = 0x006142FF, kLimiter = 0x006140FD, kClock = 0x00AA75E8, kStamp = 0x00AA75F0,
                   kAppPtr = 0x0099033C, kXdPtr = 0x0099B5EC, kQpcStamp = 0x0069EBC8, kFrameStamp = 0x0067A929;
static const DWORD kAppVt = 0x006F86BC;        // XApp vtable (the app object [0x99033C])
static const DWORD kSlotTick = 0x006F8714, kTickWrapper = 0x006142E2;   // app vt+0x58 = the tick wrapper
static const DWORD kSlotXdPresent = 0x006F8500, kXdPresent = 0x006510A5; // XDisplay vt+0x34 = XDisplay::Present
static const UINT kOffUpdate = 0x5C, kOffRender = 0x60, kOffXdPresent = 0x34;
static const UINT kOffRecovery = 0x94;         // byte app+0x94: the game's device recovery is pending (no render)
static const UINT kOffDeadline = 0x88, kOffRate = 0x90; // stock limiter: next deadline (QPC, 64-bit) and rate
typedef char(__fastcall* VrLimiter_t)(void* app, void* edx);           // 0x6140FD thiscall app, AL = 1
typedef void(__fastcall* VrClock_t)(void* clk, void* edx);             // 0x69EBC8 thiscall 0xAA75E8, ret
typedef void(__fastcall* VrClockArg_t)(void* clk, void* edx, int one); // 0x67A929 thiscall 0xAA75E8, ret 4
typedef DWORD(__fastcall* VrThis_t)(void* self, void* edx);            // app vt+0x5C / +0x60, XD vt+0x34

static const int kRateMin = 15, kRateMax = 240;
static const DWORD kEyeWaitMs = 50;            // the eye texture's GPU wait per XR frame
static const DWORD kPanelWaitMs = 20;          // the HUD target's GPU wait per XR frame (after the eye wait)
static const double kStockPollMs = 1.0;        // stock pacing: at most one session poll / publish per millisecond

// ============================================================================================
// L2. Signatures (none covers the F1 rel32 0x614300..0x614303; each is unique in .text)
// ============================================================================================
struct VrLoopSig { const char* name; DWORD addr; const char* bytes; };
static const VrLoopSig kVrLoopSigs[] = {
    // the tick wrapper app vt+0x58 up to the F1 call's E8, the code after it (AL stored for the main loop)
    {"VR_F1_Head", 0x006142E2, "6A 0C 68 40 38 8F 00 E8 EE 64 0A 00 C6 45 E7 01 83 65 FC 00 80 3D 7A C2 90 00 00 74 07 E8"},
    {"VR_F1_After", 0x00614304, "EB 05 E8 46 F4 FF FF 88 45 E7"},
    // the stock limiter (thiscall app, its plain ret with AL = 1) and the two clock callees of the tick body
    {"VR_F1_Limiter", 0x006140FD, "55 8B EC 83 EC 10 53 56 57 8B F1 8D BE 80 00 00 00 57 FF 15 2C 20 6F 00"},
    {"VR_F1_LimiterRet", 0x006142DA, "59 5F 5E B0 01 5B C9 C3"},
    {"VR_F1_QpcStamp", 0x0069EBC8, "56 8B F1 E8 30 FF FF FF 89 46 20 89 56 24 5E C3"},
    {"VR_F1_FrameStamp", 0x0067A929, "FF 41 08 81 41 10 AA AA 10 00"},
    // the main loop's call of the tick wrapper ([app+0x7C] gate) and XDisplay::Present
    {"VR_F1_MainLoopTick", 0x00613AFC, "38 5E 7C 74 0D 8B 06 8B CE FF 50 58 84 C0 74 0D"},
    {"VR_F1_XdPresent", 0x006510A5, "55 8B EC 51 53 56 57 8B F1 33 DB 33 FF 38 5E 5C 74 1B"},
    // F4: the window procedure's WM_ACTIVATEAPP handler ([app+0x7C]) and WM_KILLFOCUS handler (movie pause)
    {"VR_F4_ActivateApp", 0x00613C1D, "80 7F 7D 00 74 59 85 DB 88 5F 7C 75 0B"},
    {"VR_F4_KillFocus", 0x00613BFB, "6A 00 E8 C0 13 04 00 A1 58 A2 AA 00 85 C0 59"},
};

static char __fastcall VrHook_Limiter(void* app, void* edx);

// ============================================================================================
// L3. File state (device thread only)
// ============================================================================================
static VrLoopStatus s_ls;              // published to g_vr.loop
static bool s_everArmed;               // F1 armed at least once in this run (detach restore, WM_DESTROY)
static bool s_inFrame;                 // between a successful VrXrWaitFrame and VrXrSubmit
static bool s_begun;                   // in that frame, VrXrBeginFrame succeeded (the render may write shared targets)
static long long s_display;            // predicted display time of the XR frame in progress
static DWORD s_frameStamp;             // frame stamp [0xAA75F0] of that frame (after the frame-stamp call)
static bool s_prevVr;                  // the last limiter call ran an XR frame (the display-time delta is valid)
static LONGLONG s_pollQpc;             // QPC of the last VrXrPoll (stock pacing: kStockPollMs apart)
static long long s_tPrev;              // display time of the last XR frame
static double s_carry;                 // F2 remainder (ns)
static bool s_rateMissingLogged, s_siteLogged;
static DWORD s_focusSwallowed, s_mirrorBusy; // F4 / D4 counts (also before an arm), published with the loop status
static LONGLONG s_qpcFreq;
// window sums (published about once per second) and the 10 s window
struct VrLoopAcc {
    double wait, update, present, render, eyeWait, submit, frame; DWORD n;
    long long dMin, dMax;      // display-time delta (ns) of the window
};
static VrLoopAcc s_acc1, s_acc10;
static LONGLONG s_pubQpc, s_sumQpc;
static VrLoopStatus s_sum;             // counters at the last 10 s line
static float s_pubHz;                  // hmdHz at the last publish (a change publishes at once)

// ============================================================================================
// L4. Helpers
// ============================================================================================
static void VrCopy(char* dst, size_t cap, const char* src) {
    if (dst && cap) _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : "");
}
static LONGLONG VrQpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
static double VrMs(LONGLONG d) { return s_qpcFreq > 0 ? (double)d * 1000.0 / (double)s_qpcFreq : 0.0; }

// SEH-guarded game memory access (no game call inside). 1 = done, 0 = not readable, -1 = exception.
static int VrRd32(DWORD a, DWORD* v) {
    __try {
        if (!Readable((const void*)a, 4)) return 0;
        *v = Rd(a);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// The frame stamp [0xAA75F0] (GForce.exe .data, mapped while the F1 gate holds): one read per stock call, no VirtualQuery
static bool VrStampRead(DWORD* v) {
    __try {
        *v = *(const volatile DWORD*)kStamp;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static int VrRd8(DWORD a, BYTE* v) {
    __try {
        if (!Readable((const void*)a, 1)) return 0;
        *v = *(const volatile BYTE*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// [app+0x90] = rate (F3 rate); with deadline, [app+0x88/0x8C] = deadline (F3 deadline)
static int VrWrApp(DWORD app, bool rate, int r, bool deadline, LONGLONG qpc) {
    __try {
        if (!Readable((const void*)app, kOffRate + 4)) return 0;
        if (rate) *(volatile DWORD*)(app + kOffRate) = (DWORD)r;
        if (deadline) {
            *(volatile DWORD*)(app + kOffDeadline) = (DWORD)(qpc & 0xFFFFFFFF);
            *(volatile DWORD*)(app + kOffDeadline + 4) = (DWORD)((unsigned long long)qpc >> 32);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// An exception in this file's own code: stock pacing from the next call, VR ends.
static void VrLoopFault(const char* where) {
    if (s_ls.faulted) return;
    s_ls.faulted = true;
    VrCopy(s_ls.faultWhere, sizeof(s_ls.faultWhere), where);
    VrLog("vr-loop: exception in %s: the stock limiter paces from the next tick", where);
    VrCoreExitVr("exception in the VR limiter");
}

// ============================================================================================
// L5. Gate and the F1 site
// ============================================================================================
enum { VRF1_STOCK = 0, VRF1_OURS = 1, VRF1_OTHER = 2 };
static int VrF1State(DWORD* dest) {
    __try {
        *dest = 0;
        if (!Readable((const void*)kF1Site, 5)) return VRF1_OTHER;
        const BYTE* p = (const BYTE*)kF1Site;
        if (p[0] != 0xE8) return VRF1_OTHER;
        LONG rel;
        memcpy(&rel, p + 1, 4);
        *dest = kF1Site + 5 + (DWORD)rel;
        if (*dest == kLimiter) return VRF1_STOCK;
        if (*dest == (DWORD)&VrHook_Limiter) return VRF1_OURS;
        return VRF1_OTHER;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return VRF1_OTHER;
    }
}

// The rel32 of the call (4-byte aligned at 0x614300): one interlocked store
static bool VrF1Write(bool ours) {
    const DWORD dest = ours ? (DWORD)&VrHook_Limiter : kLimiter;
    const LONG rel = (LONG)(dest - (kF1Site + 5));
    DWORD old;
    if (!VirtualProtect((void*)(kF1Site + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(kF1Site + 1), rel);
    VirtualProtect((void*)(kF1Site + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (const void*)kF1Site, 5);
    return true;
}

static void VrLoopPublish(bool now);

static void VrLoopEvalGate() {
    VrGate g;
    memset(&g, 0, sizeof(g));
    char sigWhy[96] = "";
    for (size_t i = 0; i < sizeof(kVrLoopSigs) / sizeof(kVrLoopSigs[0]); i++) {
        const VrLoopSig& s = kVrLoopSigs[i];
        if (BytesAt(s.addr, s.bytes)) continue;
        VrLog("vr-loop: sig MISMATCH %s @0x%08X", s.name, s.addr);
        if (!sigWhy[0]) _snprintf_s(sigWhy, sizeof(sigWhy), _TRUNCATE, "signature %s mismatch", s.name);
    }
    DWORD slotTick = 0, slotPresent = 0, app = 0, appVt = 0, dest = 0;
    const bool slotsOk = VrRd32(kSlotTick, &slotTick) > 0 && VrRd32(kSlotXdPresent, &slotPresent) > 0;
    const bool appOk = VrRd32(kAppPtr, &app) > 0 && app && VrRd32(app, &appVt) > 0;
    const int site = VrF1State(&dest);
    if (!IsKnownBuild()) VrCopy(g.why, sizeof(g.why), "build not recognised");
    else if (!g_vr.gate[VRG_TICK].ok) _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "gate TICK refused: %s", g_vr.gate[VRG_TICK].why);
    else if (sigWhy[0]) VrCopy(g.why, sizeof(g.why), sigWhy);
    else if (!slotsOk || slotTick != kTickWrapper)
        _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "app vtable slot 0x6F8714 = 0x%08X (not the tick wrapper)", slotTick);
    else if (slotPresent != kXdPresent)
        _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "XDisplay vtable slot 0x6F8500 = 0x%08X (not Present)", slotPresent);
    else if (!appOk || appVt != kAppVt)
        _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "app object [0x99033C] = 0x%08X, vtable 0x%08X (not XApp)", app, appVt);
    else if (site == VRF1_OTHER)
        _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "F1 site 0x6142FF calls 0x%08X (not the limiter)", dest);
    else g.ok = true;
    s_ls.gate = g;
    s_ls.gateDone = true;
    if (g.ok) VrLog("vr-loop: gate: F1 ok");
    else VrLog("vr-loop: gate: F1 REFUSED (%s)", g.why);
    VrLoopPublish(true);
}

const char* VrLoopGateWhy() {
    if (!s_ls.gateDone) VrLoopEvalGate();
    return s_ls.gate.ok ? NULL : s_ls.gate.why;
}

// Main thread, at a Present or a Settings button. The call at 0x6142FF is either in progress (its return address
// 0x614304 does not change) or not entered: the rel32 can change at any of those points.
bool VrLoopArm(bool on) {
    if (!g_vr.cfg.enabled) return !on;
    if (on && VrLoopGateWhy()) return false;
    DWORD dest = 0;
    const int st = VrF1State(&dest);
    const int want = on ? VRF1_OURS : VRF1_STOCK;
    if (st == want) { s_ls.armed = on; return true; }
    if (st == VRF1_OTHER) {
        if (!s_siteLogged) {
            s_siteLogged = true;
            VrLog("vr-loop: F1 site 0x6142FF holds other bytes (call 0x%08X): left as it is", dest);
        }
        s_ls.armed = false;
        VrLoopPublish(true);
        return false;
    }
    if (!VrF1Write(on)) {
        VrLog("vr-loop: F1 site 0x6142FF: VirtualProtect failed (%lu)", GetLastError());
        return false;
    }
    if (on) {
        s_everArmed = true;
        s_ls.faulted = false;
        s_ls.faultWhere[0] = 0;
        s_prevVr = false;
        s_carry = 0.0;
        s_rateMissingLogged = false;
    }
    s_ls.armed = on;
    VrLog("vr-loop: F1 %s at 0x6142FF", on ? "armed" : "disarmed");
    VrLoopPublish(true);
    return true;
}

void VrLoopOnDetach() {
    if (!s_everArmed) return;
    DWORD dest = 0;
    if (VrF1State(&dest) == VRF1_OURS) VrF1Write(false);
}

bool VrLoopInFrame() { return s_inFrame; }
bool VrLoopRenderWindow() { return s_inFrame && s_begun; }

bool VrLoopFrameTime(long long* displayTime, DWORD* stamp) {
    if (!s_inFrame) return false;
    if (displayTime) *displayTime = s_display;
    if (stamp) *stamp = s_frameStamp;
    return true;
}

void VrLoopNoteMirrorBusy() { s_mirrorBusy++; }

// ============================================================================================
// L6. F4: focus messages
// ============================================================================================
bool VrWndFilter(HWND h, UINT m, WPARAM w, LPARAM l) {
    (void)l;
    if (!g_vr.cfg.enabled) return false;
    if (m == WM_DESTROY) {
        if (s_everArmed) {
            const HWND gw = VrD3d9GameWindow();
            if (gw && h == gw) VrXrShutdown("game window destroyed");
        }
        return false; // the message goes on to the game
    }
    if (g_vr.mode.state == VRMODE_OFF) return false;
    if ((m == WM_ACTIVATEAPP && !w) || m == WM_KILLFOCUS) {
        s_focusSwallowed++;
        ClipCursor(NULL); // the release the game's deactivate path makes (the proxy's own import)
        return true;
    }
    return false;
}

// The game's ClipCursor import hook (gpig_input.cpp, game thread): true = pass NULL instead of the game's rectangle (VR is
// on and neither the game window nor the device window is the foreground window)
bool VrWndClipFree() {
    if (!g_vr.cfg.enabled || g_vr.mode.state == VRMODE_OFF) return false;
    const HWND fg = GetForegroundWindow();
    if (fg && fg == g_gpWnd) return false;
    const HWND gw = VrD3d9GameWindow();
    return !(fg && fg == gw);
}

// ============================================================================================
// L7. Publish and the 10 s line
// ============================================================================================
static void VrAccAdd(VrLoopAcc* a, double wait, double upd, double pres, double rend, double eye, double sub, double frame) {
    a->wait += wait;
    a->update += upd;
    a->present += pres;
    a->render += rend;
    a->eyeWait += eye;
    a->submit += sub;
    a->frame += frame;
    a->n++;
}
static void VrAccDelta(VrLoopAcc* a, long long d) {
    if (!a->dMin || d < a->dMin) a->dMin = d;
    if (d > a->dMax) a->dMax = d;
}

static void VrLoopPublish(bool now) {
    const LONGLONG q = VrQpc();
    if (!now && s_pubQpc && s_qpcFreq > 0 && q - s_pubQpc < s_qpcFreq) return;
    s_ls.focusSwallowed = s_focusSwallowed;
    s_ls.mirrorBusy = s_mirrorBusy;
    if (s_acc1.n) {
        const double n = (double)s_acc1.n;
        s_ls.waitMs = (float)(s_acc1.wait / n);
        s_ls.updateMs = (float)(s_acc1.update / n);
        s_ls.presentMs = (float)(s_acc1.present / n);
        s_ls.renderMs = (float)(s_acc1.render / n);
        s_ls.eyeWaitMs = (float)(s_acc1.eyeWait / n);
        s_ls.submitMs = (float)(s_acc1.submit / n);
        s_ls.frameMs = (float)(s_acc1.frame / n);
        s_ls.deltaMinMs = (float)((double)s_acc1.dMin / 1e6);
        s_ls.deltaMaxMs = (float)((double)s_acc1.dMax / 1e6);
    }
    if (!now || s_acc1.n >= 30) memset(&s_acc1, 0, sizeof(s_acc1)); // an immediate publish keeps a short window going
    s_pubHz = s_ls.hmdHz;
    VrLock();
    g_vr.loop = s_ls;
    VrUnlock();
    s_pubQpc = q;
}

static void VrLoopSummary() {
    const LONGLONG q = VrQpc();
    if (!s_sumQpc) {
        s_sumQpc = q;
        s_sum = s_ls;
        return;
    }
    if (s_qpcFreq <= 0 || q - s_sumQpc < 10 * s_qpcFreq) return;
    const VrLoopStatus& s = s_ls;
    const VrLoopStatus& b = s_sum;
    const VrLoopAcc& a = s_acc10;
    const DWORD vr = s.vrFrames - b.vrFrames, stock = s.stockFrames - b.stockFrames;
    if (g_vr.cfg.log >= 1 && (vr || stock)) {
        const double n = a.n ? (double)a.n : 1.0;
        VrLog("vr-loop: 10 s: %u VR frames (%u stock), rate %d at %.2f Hz (delta %.2f..%.2f ms, half rate %u, clamped %u) | "
              "ms per frame: wait %.2f update %.2f present %.2f render %.2f eye wait %.2f submit %.2f total %.2f | eye timeouts "
              "%u, no eyes %u, mirror busy %u, focus messages swallowed %u",
              (unsigned)vr, (unsigned)stock, s.rate, s.hmdHz, (double)a.dMin / 1e6, (double)a.dMax / 1e6, (unsigned)(s.halfRate - b.halfRate),
              (unsigned)(s.rateClamped - b.rateClamped), a.wait / n, a.update / n, a.present / n, a.render / n,
              a.eyeWait / n, a.submit / n, a.frame / n, (unsigned)(s.eyeTimeouts - b.eyeTimeouts),
              (unsigned)(s.eyesMissing - b.eyesMissing), (unsigned)(s_mirrorBusy - b.mirrorBusy),
              (unsigned)(s_focusSwallowed - b.focusSwallowed));
    }
    s_sumQpc = q;
    s_sum = s_ls;
    s_sum.mirrorBusy = s_mirrorBusy;
    s_sum.focusSwallowed = s_focusSwallowed;
    memset(&s_acc10, 0, sizeof(s_acc10));
}

// ============================================================================================
// L8. F2: the tick rate of an XR frame
// ============================================================================================
// d = the display-time delta (one period on the first frame of a session, after stock calls or a non-increasing time);
// rate = round(1e9 / (d + carry)) within 15 .. 240; the remainder carries into the next frame (0 after a clamp; kept
// within one period), so the game clock follows the display clock over time.
static int VrRateFor(const VrXrFrame& fs, long long* delta, bool* clamped) {
    const long long P = fs.period > 0 ? fs.period : 11111111;
    long long d = P;
    if (s_prevVr && fs.frame > 1 && fs.displayTime > s_tPrev) d = fs.displayTime - s_tPrev;
    s_tPrev = fs.displayTime;
    *delta = d;
    const double dp = (double)d + s_carry;
    int rate;
    *clamped = false;
    if (!(dp > 1e9 / (double)kRateMax)) { rate = kRateMax; *clamped = true; }
    else {
        const double r = (double)(int)(1e9 / dp + 0.5); // positive here (dp > 1e9 / 240): truncation rounds
        if (r < (double)kRateMin) { rate = kRateMin; *clamped = true; }
        else if (r > (double)kRateMax) { rate = kRateMax; *clamped = true; }
        else rate = (int)r;
    }
    if (*clamped) s_carry = 0.0;
    else {
        s_carry = dp - 1e9 / (double)rate;
        if (s_carry > (double)P) s_carry = (double)P;
        if (s_carry < -(double)P) s_carry = -(double)P;
    }
    return rate;
}

// ============================================================================================
// L9. F1: VrHook_Limiter
// ============================================================================================
// 1 = this call may run an XR frame (the game's app object, the Ex device alive), 0 = no, -1 = exception
static int VrLoopPre(void* app) {
    DWORD cur = 0;
    const int r = VrRd32(kAppPtr, &cur);
    if (r < 0) return -1;
    if (!r || cur != (DWORD)app) return 0;
    return VrExDeviceActive() ? 1 : 0;
}

static char __fastcall VrHook_Limiter(void* app, void* edx) {
    const VrLimiter_t stock = (VrLimiter_t)kLimiter;
    if (s_qpcFreq <= 0) {
        LARGE_INTEGER f;
        if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) s_qpcFreq = f.QuadPart;
    }
    if (s_inFrame) { // the last XR frame left through an exception in a game call: its views are not this frame's
        s_inFrame = false;
        s_begun = false;
        VrRenderFrameViews(NULL);
        VrBodyFrameEnd(); // the body unit's edits and masks back (backstop)
    }
    // 1. session events and state (also while this file is faulted, so an Exit VR completes). After an XR frame every
    //    call polls (xrWaitFrame paces them). Under stock pacing the main loop calls the limiter in a spin until its
    //    deadline passes (the stock limiter returns at once before that, 0x6141C3 / 0x6141D4, and the loop has no wait),
    //    so the poll and the publish run at most once per kStockPollMs there.
    const LONGLONG tCall = VrQpc();
    const bool pollDue = s_prevVr || !s_pollQpc || VrMs(tCall - s_pollQpc) >= kStockPollMs;
    int pre = 0;
    bool running = false;
    if (pollDue) {
        s_pollQpc = tCall;
        pre = s_ls.faulted ? 0 : VrLoopPre(app);
        if (pre < 0) { VrLoopFault("VrLoopPre"); pre = 0; }
        running = VrXrPoll(pre > 0 && VrCoreAllowBegin());
    }
    VrXrFrame fs;
    memset(&fs, 0, sizeof(fs));
    const LONGLONG t0 = VrQpc();
    // 2. xrWaitFrame: the only wait of an XR frame
    if (pre <= 0 || !running || !VrXrWaitFrame(&fs)) {
        s_prevVr = false;
        if (pollDue) {
            VrLoopPublish(false);
            VrLoopSummary();
        }
        // stock 0x6140FD: its own wait, tick and rate; a stock frame = a call that ticked (the frame stamp moved)
        DWORD s0 = 0, s1 = 0;
        const bool r0 = VrStampRead(&s0);
        const char al = stock(app, edx);
        if (r0 && VrStampRead(&s1) && s1 != s0) s_ls.stockFrames++;
        return al;
    }
    const LONGLONG tWait = VrQpc();
    // 3. rate (F2) and the stock limiter's rate (F3)
    long long delta = 0;
    bool clamped = false;
    const int rate = VrRateFor(fs, &delta, &clamped);
    if (!ProxySetRate(rate)) {
        if (!s_rateMissingLogged) {
            s_rateMissingLogged = true;
            VrLog("vr-loop: the timing rate hook is not installed: VR ends (the ticks keep the last rate)");
            VrCoreExitVr("the timing rate hook is missing");
        }
    }
    if (VrWrApp((DWORD)app, true, rate, false, 0) < 0) VrLoopFault("rate write");
    const long long P = fs.period > 0 ? fs.period : 0;
    s_ls.rate = rate;
    s_ls.hmdHz = P > 0 ? (float)(1e9 / (double)P) : 0.0f;
    if (P > 0 && delta * 2 >= P * 3) s_ls.halfRate++;
    if (clamped) s_ls.rateClamped++;
    VrAccDelta(&s_acc1, delta);
    VrAccDelta(&s_acc10, delta);
    // 4. early views: this frame's culling fov
    VrXrViews early;
    memset(&early, 0, sizeof(early));
    VrXrLocateViews(fs.displayTime, &early);
    VrRenderFrameViews(&early);
    // 5. the tick body up to the Present (game calls)
    s_display = fs.displayTime;
    s_inFrame = true;
    ((VrClock_t)kQpcStamp)((void*)kClock, NULL);         // stock 0x69EBC8
    ((VrClockArg_t)kFrameStamp)((void*)kClock, NULL, 1); // stock 0x67A929: the frame stamp
    DWORD stamp = 0;
    if (VrRd32(kStamp, &stamp) < 0) VrLoopFault("stamp read");
    s_frameStamp = stamp;
    DWORD vt = 0;
    if (VrRd32((DWORD)app, &vt) <= 0 || !vt) VrLoopFault("app vtable read");
    DWORD fnUpdate = 0, fnRender = 0;
    if (vt && (VrRd32(vt + kOffUpdate, &fnUpdate) <= 0 || VrRd32(vt + kOffRender, &fnRender) <= 0)) VrLoopFault("app vtable read");
    const LONGLONG tU0 = VrQpc();
    if (fnUpdate) {
        VrD3d9TickFromLoop();
        ((VrThis_t)fnUpdate)(app, NULL); // app vt+0x5C: update
    }
    const LONGLONG tU1 = VrQpc();
    DWORD xd = 0, xdVt = 0, fnPresent = 0;
    if (VrRd32(kXdPtr, &xd) > 0 && xd && VrRd32(xd, &xdVt) > 0 && xdVt) VrRd32(xdVt + kOffXdPresent, &fnPresent);
    if (fnPresent) ((VrThis_t)fnPresent)((void*)xd, NULL); // XDisplay vt+0x34 0x6510A5 -> the device Present (D4 there)
    const LONGLONG tP1 = VrQpc();
    // 6. xrBeginFrame (after the D3D11 copy of the last frame finished reading the eye texture)
    s_begun = VrXrBeginFrame();
    // 7. render, unless the game's device recovery is pending (as the stock tick body)
    DWORD appNow = 0;
    BYTE recovery = 1;
    if (VrRd32(kAppPtr, &appNow) > 0 && appNow) VrRd8(appNow + kOffRecovery, &recovery);
    const LONGLONG tR0 = VrQpc();
    const bool renderRan = !recovery && fnRender != 0;
    if (renderRan) ((VrThis_t)fnRender)(app, NULL); // app vt+0x60: render
    const LONGLONG tR1 = VrQpc();
    VrHudEndRender(stamp, renderRan); // the HUD target's event query (after its composite)
    // 8. the eye texture's GPU work (event query) and the views of its render
    VrXrSubmitIn in;
    memset(&in, 0, sizeof(in));
    const bool eyes = VrRenderEyeWait(stamp, kEyeWaitMs, &in);
    const LONGLONG tE1 = VrQpc();
    if (!eyes) {
        memset(&in, 0, sizeof(in));
        if (VrMs(tE1 - tR1) >= (double)kEyeWaitMs) s_ls.eyeTimeouts++;
        else s_ls.eyesMissing++;
    }
    if (!fs.shouldRender) in.eyes = false;
    // the HUD panel (its own GPU wait) and the head pose for world-locked placement
    in.renderRan = renderRan;
    in.head = early;
    in.projHoldMs = g_vr.cfg.projHoldMs;
    VrHudPanelState(stamp, renderRan, kPanelWaitMs, &in.hud);
    // 9. submit: the copy into the swapchain and xrEndFrame (projection layer, hold or none)
    VrXrSubmit(&in);
    const LONGLONG tS1 = VrQpc();
    // 10. end of the frame; F3: the stock limiter's deadline = the current QPC (a stock call after this ticks at once)
    s_inFrame = false;
    s_begun = false;
    VrRenderFrameViews(NULL);
    VrBodyFrameEnd(); // backstop: no body edit or mask survives into the next update
    if (VrWrApp((DWORD)app, false, 0, true, tS1) < 0) VrLoopFault("deadline write");
    s_prevVr = !s_ls.faulted;
    s_ls.vrFrames++;
    const double wait = VrMs(tWait - t0), upd = VrMs(tU1 - tU0), pres = VrMs(tP1 - tU1), rend = VrMs(tR1 - tR0),
                 eye = VrMs(tE1 - tR1), sub = VrMs(tS1 - tE1), frame = VrMs(tS1 - t0);
    VrAccAdd(&s_acc1, wait, upd, pres, rend, eye, sub, frame);
    VrAccAdd(&s_acc10, wait, upd, pres, rend, eye, sub, frame);
    const bool hzMoved = fabsf(s_ls.hmdHz - s_pubHz) > 0.5f; // the mode controller reads hmdHz for [0x90C290]
    VrLoopPublish(hzMoved);
    VrLoopSummary();
    return 1; // AL = 1 (as the stock limiter)
}
