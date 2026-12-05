// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN d3d9 proxy v9.3b: 120 fps physics fixes R1-R6 ([Display] FixRopes / FixKnockback / FixRotator / FixCloth /
// FixPhysDamping / FixCamEase). Static RE of the 2026-11-09
// memdump; every site, signature, branch-into range and EFLAGS liveness re-checked (31 signatures PH_* / D_*, gpig_sigs.h; features GF_PHYS_*).
//
// Model: the game runs one update per limiter tick at an adaptive rate (15 .. FPSLimit). A few physics/smoothing steps
// run once per TICK with fixed constants, so at 120 Hz they run twice as often per second as on the stock 60 Hz:
//   R1 ropes      XItemPhysics_Rope (OB_Rope) Verlet step, call 0x482100 at 0x4828C3: rope sways 2x fast.
//                 Cave_RopeStep accumulates 60/rate in the rope's unused RopeBase accumulator +0x2B8 and steps only when
//                 it reaches 1 (every other tick at 120 = 60 steps/s, like stock). The rope then animates at 60 Hz.
//   R2 knockback  XExtMoveMode_Active[12] decay vel *= 0.9 per tick (0x4C03BB): push/knockback slide is halved.
//                 disp32 0x4C03BF -> g_kExtDecay = 0.9^(60/rate). The 0.1 steer (0x4C0313) is NOT changed.
//   R3 rotator    XItemHandler_Rotator[3] released spin *= 0.98 per tick (0x44F506) and spin-up k 0.5 (0x44F3E2).
//                 disp32 0x44F50A -> 0.98^r, disp32 0x44F3E6 -> 1-(1-0.5)^r.
//   R4 cloth      cloth particle integrator 0x6409F9(h): A*h per call (should be A*h^2) and (1-d) per call.
//                 Cave_ClothA scales A*h by r, Cave_ClothB raises (1-d) to the power r: the stock-60 behaviour per second.
//   R5 damping    EX6DRigidBody[21] 0x669838 raw damping per substep (linear +0x128 at 0x669A9F, angular +0x1D8 at
//                 0x669EFC; the engine's own dt branch is never enabled). Caves raise d to the power r.
//   R6 cam ease   camera handler factor cam+0x1934 = clamp(timescale*60/rate, 1, 2) (0x5311A6): floored to 1 above 60 Hz.
//                 Cave_CamEase: clamp(timescale, 1, 2) * 60/rate instead. Only this half of the camera easing: 9 other
//                 fixed-k camera lerps stay per tick, so the camera feel ends up mixed (the user likes the stock 120 feel).
// r = [0x90C2A4] = 60/rate (written only by SetRate 0x60B137; signature PH_SetRate60).
//
// Gates: a fix ACTS only while its patch is installed, its ini key is 1, FixTiming is on and the rate is above 60 Hz
// (ProxyPhysOnRate from the proxy's per-tick rate hook). Otherwise every cave takes the exact stock instructions and the
// two disp32 targets hold the stock constants bit for bit, so 60 Hz and below (and the post-hitch ramp from 15 Hz) stay
// identical to the game. Without the rate hook (FixTiming never installed) the gates stay off.
// Patches exist only while the key is 1: on = signatures + original bytes checked, then written; off = our bytes
// checked, then the original bytes put back (exact stock). Both happen on the game's main thread (startup in
// CreateDevice, live from the Settings tab in EndScene/Present): none of these sites runs outside the update (vt+0x5C),
// so none can be mid-execution while it is rewritten. DLL detach puts back whatever is still installed.
#include "gpig_internal.h"
#include "gpigman.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ---- gates / redirect targets (read by the game's update; written on the main thread between ticks) ----
static volatile LONG g_gRope = 0, g_gCloth = 0, g_gDamp = 0, g_gCam = 0; // caves: 1 = act, 0 = stock path
static bool g_actKb = false, g_actRot = false;                         // R2 / R3 values currently non-stock
__declspec(align(8)) static double g_kExtDecay = 0.8999999761581421;    // R2 target of disp32 0x4C03BF (stock 0x6F5CA8)
__declspec(align(8)) static double g_kRotCoast = 0.9800000190734863;    // R3 target of disp32 0x44F50A (stock 0x6F8360)
__declspec(align(8)) static double g_kRotSpin = 0.5;                    // R3 target of disp32 0x44F3E6 (stock 0x6F2708)
static double g_stockExt = 0.8999999761581421, g_stockCoast = 0.9800000190734863, g_stockSpin = 0.5; // re-read at install
static float g_kOneF = 1.0f, g_kZeroF = 0.0f;
static DWORD g_pRopeStep = 0x00482100;   // rope step (thiscall, no stack args, plain ret)
static DWORD g_pCamEaseRet = 0x005311CB; // first instruction after the camera ease clamp block
static int g_physRate = 60;              // last rate seen by the per-tick rate hook
static bool g_physTiming = false;        // FixTiming active at that tick
static double g_physR = 1.0;             // [0x90C2A4] = 60/rate at that tick
// Runtime probe for the status line: cave entries during the current tick (R1 per rope, R4 per cloth particle, R5 per
// rigid body substep, R6 per camera update) and the snapshot of the last tick. The caves only `inc` them (EFLAGS are dead
// at every cave entry). R2/R3 are data redirects without a cave: not counted.
static volatile LONG g_nRope = 0, g_nCloth = 0, g_nDamp = 0, g_nCam = 0;
static int g_seen[PHYS_COUNT] = {-1, -1, -1, -1, -1, -1};

// st0 = x > 0 -> x ^ [0x90C2A4]. GPRs and the x87 registers below st0 are preserved; EFLAGS are not read.
// x87 depth: +3 over the caller's stack below x at the peak (r, y, 1.0).
static __declspec(naked) void PhysPowR() {
    __asm {
        push eax
        mov eax, 0x0090C2A4
        fld dword ptr [eax]        // r, x
        pop eax
        fxch st(1)                 // x, r
        fyl2x                      // y = r*log2(x)
        fld st(0)                  // y, y
        frndint                    // n, y
        fxch st(1)                 // y, n
        fsub st(0), st(1)          // f = y-n, n   (|f| < 1 under any rounding mode)
        f2xm1                      // 2^f-1, n
        fld1
        faddp st(1), st(0)         // 2^f, n
        fscale                     // 2^f * 2^n, n
        fstp st(1)                 // x^r
        ret
    }
}

// R1: replaces the target of `call 0x482100` at 0x4828C3 (ecx = rope, [esp] = 0x4828C8). 0x482100 clobbers eax/edx
// unconditionally and the caller reads neither after the call; xmm0 is saved for the skip path anyway.
static __declspec(naked) void Cave_RopeStep() {
    __asm {
        inc dword ptr [g_nRope]
        cmp dword ptr [g_gRope], 0
        je r_step
        sub esp, 4
        movss dword ptr [esp], xmm0
        mov eax, 0x0090C2A4
        movss xmm0, dword ptr [ecx + 0x2B8]  // RopeBase 1/30 accumulator: zeroed by the ctor, unused by Rope (vt[0] stub)
        addss xmm0, dword ptr [eax]          // += 60/rate
        comiss xmm0, dword ptr [g_kZeroF]
        jp r_reset                           // NaN: restart
        jb r_reset                           // negative: restart
        comiss xmm0, dword ptr [g_kOneF]
        jb r_skip                            // < 1: no step this tick
        subss xmm0, dword ptr [g_kOneF]
        comiss xmm0, dword ptr [g_kOneF]
        jb r_store                           // keep the remainder (never more than one step per tick)
    r_reset:
        xorps xmm0, xmm0
    r_store:
        movss dword ptr [ecx + 0x2B8], xmm0
        movss xmm0, dword ptr [esp]
        add esp, 4
    r_step:
        jmp dword ptr [g_pRopeStep]          // tail call: 0x482100 returns to 0x4828C8
    r_skip:
        movss dword ptr [ecx + 0x2B8], xmm0
        movss xmm0, dword ptr [esp]
        add esp, 4
        ret                                  // to 0x4828C8, rope not stepped
    }
}

// R4 A: call at 0x640A07 replaces `fld [ebp+8]; fld st0` (h, then a copy); back at 0x640A0C. x87: A.x below.
static __declspec(naked) void Cave_ClothA() {
    __asm {
        fld dword ptr [ebp + 8]              // h (ebp = the 0x6409F9 frame)
        cmp dword ptr [g_gCloth], 0
        je ca_dup
        push eax
        mov eax, 0x0090C2A4
        fmul dword ptr [eax]                 // h * 60/rate: A*h becomes the stock-60 A*h^2 per second
        pop eax
    ca_dup:
        fld st(0)
        ret
    }
}

// R4 B: call at 0x640A2D replaces `fld [ecx+0x30]; fld1; fsubrp st1,st0` (1-d), back at 0x640A32 (2 NOPs) -> 0x640A34
// fstp [ebp+8]. x87 stack empty on entry. 1-d > 0 <=> the float bits of d, as a signed int, are below 0x3F800000.
static __declspec(naked) void Cave_ClothB() {
    __asm {
        inc dword ptr [g_nCloth]
        fld1
        fsub dword ptr [ecx + 0x30]          // 1 - d (same IEEE operation as the replaced fsubrp)
        cmp dword ptr [g_gCloth], 0
        je cb_done
        cmp dword ptr [ecx + 0x30], 0x3F800000
        jge cb_done
        call PhysPowR                        // (1-d)^(60/rate)
    cb_done:
        ret
    }
}

// R5 linear: call at 0x669A9F replaces `fstp st0; fld [esi+0x128]`, back at 0x669AA4 (3 NOPs) -> 0x669AA7. ALL GPRs
// preserved (eax = 0x100 is re-tested at 0x669EC0); EFLAGS are dead up to 0x669EC0 (gen_phys.py).
static __declspec(naked) void Cave_DampLin() {
    __asm {
        inc dword ptr [g_nDamp]
        fstp st(0)
        fld dword ptr [esi + 0x128]
        cmp dword ptr [g_gDamp], 0
        je dl_done
        cmp dword ptr [esi + 0x128], 0       // d > 0 (float bits as a signed int)
        jle dl_done
        call PhysPowR                        // d^(60/rate)
    dl_done:
        ret
    }
}

// R5 angular: call at 0x669EFC replaces `fld [esi+0x1D8]`, back at 0x669F01 (1 NOP) -> 0x669F02. EFLAGS dead up to
// 0x66A07A.
static __declspec(naked) void Cave_DampAng() {
    __asm {
        fld dword ptr [esi + 0x1D8]
        cmp dword ptr [g_gDamp], 0
        je da_done
        cmp dword ptr [esi + 0x1D8], 0
        jle da_done
        call PhysPowR
    da_done:
        ret
    }
}

// R6: jmp at 0x5311A6 over the whole clamp block (0x5311A6 .. 0x5311CA); xmm0 = factor out, back at 0x5311CB.
// Gate off = the replaced block exactly (xmm1 = [0x90C2B8] as it leaves it). ecx is saved (it is dead at 0x5311CB).
static __declspec(naked) void Cave_CamEase() {
    __asm {
        inc dword ptr [g_nCam]
        push ecx
        mov ecx, 0x0090C2B8
        movss xmm1, dword ptr [ecx]          // timescale * 60/rate (stock input)
        cmp dword ptr [g_gCam], 0
        je ce_clamp
        mov ecx, 0x0090C2B0
        movss xmm1, dword ptr [ecx]          // gated: the input as it is at 60 Hz (timescale)
    ce_clamp:
        mov ecx, 0x006F2758
        movss xmm0, dword ptr [ecx]          // 2.0
        comiss xmm1, xmm0
        jae ce_scale
        mov ecx, 0x006F26A0
        movss xmm0, dword ptr [ecx]          // 1.0
        comiss xmm0, xmm1
        jae ce_scale
        movaps xmm0, xmm1
    ce_scale:
        cmp dword ptr [g_gCam], 0
        je ce_done
        mov ecx, 0x0090C2A4
        mulss xmm0, dword ptr [ecx]          // * 60/rate
        mov ecx, 0x0090C2B8
        movss xmm1, dword ptr [ecx]
    ce_done:
        pop ecx
        jmp dword ptr [g_pCamEaseRet]
    }
}

// ---- patch table ----
struct PhysSite {
    DWORD va; int n; const char* orig; // original bytes (also inside the fix's PH_ signatures)
    BYTE origB[8], want[8];            // filled at install
};
struct PhysFix {
    const char* key; const char* name; int feat; int nSites;
    PhysSite site[2];
    bool on;
    char why[112];
};
static PhysFix g_fix[PHYS_COUNT] = {
    {"FixRopes", "ropes (R1)", GF_PHYS_ROPES, 1, {{0x004828C3, 5, "E8 38 F8 FF FF"}}},
    {"FixKnockback", "knockback slide (R2)", GF_PHYS_KNOCKBACK, 1, {{0x004C03BF, 4, "A8 5C 6F 00"}}},
    {"FixRotator", "rotator spin (R3)", GF_PHYS_ROTATOR, 2, {{0x0044F50A, 4, "60 83 6F 00"}, {0x0044F3E6, 4, "08 27 6F 00"}}},
    {"FixCloth", "cloth (R4)", GF_PHYS_CLOTH, 2, {{0x00640A07, 5, "D9 45 08 D9 C0"}, {0x00640A2D, 7, "D9 41 30 D9 E8 DE E1"}}},
    {"FixPhysDamping", "rigid-body damping (R5)", GF_PHYS_DAMPING, 2,
     {{0x00669A9F, 8, "DD D8 D9 86 28 01 00 00"}, {0x00669EFC, 6, "D9 86 D8 01 00 00"}}},
    {"FixCamEase", "camera ease (R6)", GF_PHYS_CAMEASE, 1, {{0x005311A6, 8, "F3 0F 10 0D B8 C2 90 00"}}},
};

static UINT CfgOf(int id) {
    const ProxyConfig* c = ProxyCfg();
    switch (id) {
    case PHYS_ROPES: return c->fixRopes;
    case PHYS_KNOCKBACK: return c->fixKnockback;
    case PHYS_ROTATOR: return c->fixRotator;
    case PHYS_CLOTH: return c->fixCloth;
    case PHYS_DAMPING: return c->fixPhysDamping;
    case PHYS_CAMEASE: return c->fixCamEase;
    }
    return 0;
}
static void SetCfg(int id, UINT v) {
    ProxyConfig* c = ProxyCfg();
    switch (id) {
    case PHYS_ROPES: c->fixRopes = v; break;
    case PHYS_KNOCKBACK: c->fixKnockback = v; break;
    case PHYS_ROTATOR: c->fixRotator = v; break;
    case PHYS_CLOTH: c->fixCloth = v; break;
    case PHYS_DAMPING: c->fixPhysDamping = v; break;
    case PHYS_CAMEASE: c->fixCamEase = v; break;
    }
}

// Gates and the R2/R3 values from the last rate tick. A fix acts only when installed + key on + FixTiming + rate > 60.
static void PhysRecompute() {
    const bool fast = g_physTiming && g_physRate > 60 && g_physR > 0.0 && g_physR < 1.0;
    bool act[PHYS_COUNT];
    for (int i = 0; i < PHYS_COUNT; i++) act[i] = fast && g_fix[i].on && CfgOf(i) != 0;
    InterlockedExchange(&g_gRope, act[PHYS_ROPES] ? 1 : 0);
    InterlockedExchange(&g_gCloth, act[PHYS_CLOTH] ? 1 : 0);
    InterlockedExchange(&g_gDamp, act[PHYS_DAMPING] ? 1 : 0);
    InterlockedExchange(&g_gCam, act[PHYS_CAMEASE] ? 1 : 0);
    g_actKb = act[PHYS_KNOCKBACK];
    g_kExtDecay = g_actKb ? pow(g_stockExt, g_physR) : g_stockExt;
    g_actRot = act[PHYS_ROTATOR];
    g_kRotCoast = g_actRot ? pow(g_stockCoast, g_physR) : g_stockCoast;
    g_kRotSpin = g_actRot ? 1.0 - pow(1.0 - g_stockSpin, g_physR) : g_stockSpin;
}

void ProxyPhysOnRate(int rate, bool timingOn) { // per-tick rate hook (d3d9proxy.cpp OnRateTick), main thread
    g_physRate = rate;
    g_physTiming = timingOn;
    g_physR = (double)*(const volatile float*)0x0090C2A4; // just written by SetRate 0x60B137 for this rate
    g_seen[PHYS_ROPES] = g_fix[PHYS_ROPES].on ? (int)InterlockedExchange(&g_nRope, 0) : -1;
    g_seen[PHYS_CLOTH] = g_fix[PHYS_CLOTH].on ? (int)InterlockedExchange(&g_nCloth, 0) : -1;
    g_seen[PHYS_DAMPING] = g_fix[PHYS_DAMPING].on ? (int)InterlockedExchange(&g_nDamp, 0) : -1;
    g_seen[PHYS_CAMEASE] = g_fix[PHYS_CAMEASE].on ? (int)InterlockedExchange(&g_nCam, 0) : -1;
    for (int i = 0; i < PHYS_COUNT; i++)
        if (g_fix[i].on) { PhysRecompute(); return; }
}

static bool PhysWrite(DWORD va, const BYTE* b, int n) {
    DWORD old;
    if (!VirtualProtect((void*)va, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)va, b, n);
    VirtualProtect((void*)va, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)va, n);
    return true;
}

static void MkBranch(BYTE* w, BYTE op, DWORD site, const void* dest, int n) { // E8/E9 rel32, rest NOPs
    w[0] = op;
    const LONG rel = (LONG)((DWORD)dest - (site + 5));
    memcpy(w + 1, &rel, 4);
    for (int k = 5; k < n; k++) w[k] = 0x90;
}
static void MkDisp(BYTE* w, const void* target) {
    const DWORD a = (DWORD)target;
    memcpy(w, &a, 4);
}

static void BuildWant(int id) {
    PhysFix& f = g_fix[id];
    switch (id) {
    case PHYS_ROPES: MkBranch(f.site[0].want, 0xE8, f.site[0].va, (const void*)&Cave_RopeStep, 5); break;
    case PHYS_KNOCKBACK: MkDisp(f.site[0].want, &g_kExtDecay); break;
    case PHYS_ROTATOR: MkDisp(f.site[0].want, &g_kRotCoast); MkDisp(f.site[1].want, &g_kRotSpin); break;
    case PHYS_CLOTH:
        MkBranch(f.site[0].want, 0xE8, f.site[0].va, (const void*)&Cave_ClothA, 5);
        MkBranch(f.site[1].want, 0xE8, f.site[1].va, (const void*)&Cave_ClothB, 7);
        break;
    case PHYS_DAMPING:
        MkBranch(f.site[0].want, 0xE8, f.site[0].va, (const void*)&Cave_DampLin, 8);
        MkBranch(f.site[1].want, 0xE8, f.site[1].va, (const void*)&Cave_DampAng, 6);
        break;
    case PHYS_CAMEASE: MkBranch(f.site[0].want, 0xE9, f.site[0].va, (const void*)&Cave_CamEase, 8); break;
    }
}

enum { WHY_BUILD, WHY_SIGS, WHY_SITE, WHY_PROTECT, WHY_CHANGED };
static const char* SetWhy(PhysFix& f, int kind, const char* sig = "", DWORD va = 0) {
    switch (kind) {
    case WHY_BUILD: strcpy_s(f.why, sizeof(f.why), "build not recognised"); break;
    case WHY_SIGS: _snprintf_s(f.why, sizeof(f.why), _TRUNCATE, "code not recognised (%s)", sig); break;
    case WHY_SITE: _snprintf_s(f.why, sizeof(f.why), _TRUNCATE, "site 0x%08X not as expected", (unsigned)va); break;
    case WHY_PROTECT: _snprintf_s(f.why, sizeof(f.why), _TRUNCATE, "VirtualProtect failed at 0x%08X", (unsigned)va); break;
    default: _snprintf_s(f.why, sizeof(f.why), _TRUNCATE, "site 0x%08X changed by something else: left as it is", (unsigned)va);
    }
    return f.why;
}

// Checks (build, every GF_PHYS_* signature, every site's original bytes), then writes all sites of the fix; if one
// write fails the ones already written are put back. Main thread only. Returns NULL or the reason.
static const char* PhysInstall(int id, const char* how) {
    PhysFix& f = g_fix[id];
    if (f.on) return NULL;
    if (!IsKnownBuild()) {
        SetWhy(f, WHY_BUILD);
        Log("physics: %s NOT installed: %s", f.name, f.why);
        return f.why;
    }
    char sw[80];
    if (!GPig_FeatSigsNow(f.feat, sw, sizeof(sw))) {
        SetWhy(f, WHY_SIGS, sw);
        Log("physics: %s NOT installed: %s", f.name, f.why);
        return f.why;
    }
    for (int i = 0; i < f.nSites; i++)
        if (!BytesAt(f.site[i].va, f.site[i].orig)) {
            SetWhy(f, WHY_SITE, "", f.site[i].va);
            Log("physics: %s NOT installed: %s", f.name, f.why);
            return f.why;
        }
    if (id == PHYS_KNOCKBACK) { g_stockExt = *(const double*)0x006F5CA8; g_kExtDecay = g_stockExt; }
    if (id == PHYS_ROTATOR) {
        g_stockCoast = *(const double*)0x006F8360; g_kRotCoast = g_stockCoast;
        g_stockSpin = *(const double*)0x006F2708; g_kRotSpin = g_stockSpin;
    }
    BuildWant(id);
    for (int i = 0; i < f.nSites; i++) {
        PhysSite& s = f.site[i];
        memcpy(s.origB, (const void*)s.va, s.n);
        if (!PhysWrite(s.va, s.want, s.n)) {
            for (int k = i - 1; k >= 0; k--) PhysWrite(f.site[k].va, f.site[k].origB, f.site[k].n);
            SetWhy(f, WHY_PROTECT, "", s.va);
            Log("physics: %s NOT installed: %s", f.name, f.why);
            return f.why;
        }
    }
    f.on = true;
    f.why[0] = 0;
    PhysRecompute();
    Log("physics: %s installed (%s) at 0x%08X%s; acts while FixTiming is on above 60 fps", f.name, how, f.site[0].va,
        f.nSites > 1 ? " (+1 site)" : "");
    return NULL;
}

// Puts the original bytes back where our bytes still are; a site someone else changed is left alone (and reported).
static const char* PhysRevert(int id, bool quiet) {
    PhysFix& f = g_fix[id];
    if (!f.on) return NULL;
    const char* why = NULL;
    bool stuck = false;
    f.on = false;
    PhysRecompute(); // gates off / stock constants before the bytes change
    for (int i = f.nSites - 1; i >= 0; i--) {
        PhysSite& s = f.site[i];
        if (!memcmp((const void*)s.va, s.want, s.n)) {
            if (!PhysWrite(s.va, s.origB, s.n)) { stuck = true; if (!why) why = SetWhy(f, WHY_PROTECT, "", s.va); }
        } else if (memcmp((const void*)s.va, s.origB, s.n) && !why) {
            why = SetWhy(f, WHY_CHANGED, "", s.va);
        }
    }
    if (stuck) f.on = true; // our bytes are still there: keep owning them (stock path while the key is 0; detach retries)
    if (!quiet) Log("physics: %s %s", f.name, why ? why : "removed (original bytes back)");
    return why;
}

const char* ProxyApplyPhysFix(int id, UINT on) {
    if (id < 0 || id >= PHYS_COUNT) return "unknown fix";
    if (!ProxyOnMainThread()) return "not on the main thread";
    SetCfg(id, on ? 1 : 0); // the staged choice is kept (and saved) even when the patch cannot be installed
    const char* why = on ? PhysInstall(id, "live") : PhysRevert(id, false);
    PhysRecompute();
    return why;
}

void ProxyPhysInstallAtStart() { // OnDeviceReady (CreateDevice, game thread, no level running), after the timing fixes
    static bool done = false;
    if (done) return;
    done = true;
    const ProxyConfig* c = ProxyCfg();
    Log("physics: FixRopes=%u FixKnockback=%u FixRotator=%u FixCloth=%u FixPhysDamping=%u FixCamEase=%u (act only with "
        "FixTiming=%u above 60 fps)", c->fixRopes, c->fixKnockback, c->fixRotator, c->fixCloth, c->fixPhysDamping, c->fixCamEase,
        c->fixTiming);
    for (int i = 0; i < PHYS_COUNT; i++)
        if (CfgOf(i)) PhysInstall(i, "startup");
}

void ProxyPhysOnDetach() { // DllMain DLL_PROCESS_DETACH: memory writes only (no logging, no threads)
    InterlockedExchange(&g_gRope, 0);
    InterlockedExchange(&g_gCloth, 0);
    InterlockedExchange(&g_gDamp, 0);
    InterlockedExchange(&g_gCam, 0);
    for (int i = 0; i < PHYS_COUNT; i++) {
        PhysFix& f = g_fix[i];
        if (!f.on) continue;
        for (int k = f.nSites - 1; k >= 0; k--) {
            PhysSite& s = f.site[k];
            if (!memcmp((const void*)s.va, s.want, s.n)) PhysWrite(s.va, s.origB, s.n);
        }
        f.on = false;
    }
}

void ProxyPhysGet(ProxyPhys* o) {
    memset(o, 0, sizeof(*o));
    o->rate = g_physRate;
    o->timingOn = g_physTiming;
    for (int i = 0; i < PHYS_COUNT; i++) o->calls[i] = g_seen[i];
    for (int i = 0; i < PHYS_COUNT; i++) {
        o->installed[i] = g_fix[i].on;
        o->wanted[i] = CfgOf(i) != 0;
        o->why[i] = g_fix[i].why;
    }
    o->acting[PHYS_ROPES] = g_gRope != 0;
    o->acting[PHYS_KNOCKBACK] = g_actKb;
    o->acting[PHYS_ROTATOR] = g_actRot;
    o->acting[PHYS_CLOTH] = g_gCloth != 0;
    o->acting[PHYS_DAMPING] = g_gDamp != 0;
    o->acting[PHYS_CAMEASE] = g_gCam != 0;
}
