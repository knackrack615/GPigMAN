// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.2 (proxy v9.2, backlog B3): ONE shared target lock + highlight of the LOCKED target.
// User decision 2026-11-09 "Glow only when locked": aiming never glows. A lock (picker list row click, "Lock aim
// target", the Home grab through GPLockSet) glows until Release (v1.5 name of Unlock), also with the menu closed. A target that dies (body
// removed), despawns, or a level change drops the lock silently (log line only).
// Static analysis only when written.
//   * Lock upkeep + native tint ("ghost"): Present hook after GPDrainFrame, main thread. Frame order (limiter 0x613751):
//     update 0x6137F0 (incl. TICK) -> Present 0x613804 -> render 0x613819, so data written here is what the next
//     render uses. Data writes only (item+0x4C colour, 16-bit flags +0x64), no code patch.
//   * Bounds: TICK (flow 3) through ScanBounds 0x49EBF0 with a fake node {0,0,t,0}: never ecx = NULL, the
//     0x100000B2 path reloads the node at 0x49F1AB and reads [node+8].
//   * Box/label/edge arrow: the ImGui frame (EndScene, Present fallback), background draw list. That frame also runs
//     with the menu closed (gpig_overlay.cpp: no window, no cursor, no input then).
// Every game read sits in a small SEH-only function without C++ objects: an exception drops the highlight (or this
// frame's box), it never reaches the overlay's GuardedCall (which would latch the whole overlay off).
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static const DWORD kMapHash = 0x008FC8C4;  // current map file hash
static const DWORD kPlayer = 0x00912AA4;   // controlled character item (+0xE8 position)
static const DWORD kGameWnd = 0x00912784;  // XGameWnd: +0x18 int rect, +0x3F8 world camera, +0x564 goggles byte
static const DWORD kScanMode = 0x0091550C; // scan visor mode, 0 = off (read by XItem vt[12] at 0x470F8A)
static const DWORD kCamItem = 0x00915750;  // main camera item, +0x144 = XItemHandler_CameraX (vt 0x70B7EC)
static const DWORD kDisplay = 0x0099B5EC;  // XDisplay: +0xA / +0xC u16 width / height (stores 0x653DDC / 0x653DF2)
static const DWORD VT_XITEM = 0x006F947C;  // XItem (vtable store 0x472A63; vt[12] 0x470E90)
static const DWORD VT_CAMH = 0x0070B7EC;
static const WORD kGhostBits = 0x3E;       // render record +0x64: 0x02 alpha list, 0x04 tint, 0x08 own colour,
                                           // 0x10 no z-write, 0x20 ZFUNC ALWAYS (0x6966D8 / 0x694702)

static bool Fin(float v) { return v == v && v < 3.0e38f && v > -3.0e38f; }
static float Clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static bool InLevelFlow(int f) { return f == 3 || f == 4 || f == 5 || f == 6 || f == 8 || f == 9; }

bool GPParseColor(const wchar_t* s, float* rgba) {
    if (!s) return false;
    float v[4];
    const wchar_t* p = s;
    for (int k = 0; k < 4; k++) {
        while (*p == L' ' || *p == L'\t' || (k > 0 && (*p == L',' || *p == L';'))) p++;
        wchar_t* e = NULL;
        const double d = wcstod(p, &e);
        if (e == p || !(d == d)) return false;
        v[k] = (float)(d < 0.0 ? 0.0 : d > 1.0 ? 1.0 : d);
        p = e;
    }
    for (int k = 0; k < 4; k++) rgba[k] = v[k];
    return true;
}

// ============================================================================================
// Lock
// ============================================================================================
static CRITICAL_SECTION g_lockCs;
static bool g_lockCsOk = false;
static GPLock g_lock;          // t == 0: no lock
static DWORD g_lockSerial = 0;

void GPHighlightInit() {
    if (g_lockCsOk) return;
    InitializeCriticalSection(&g_lockCs);
    memset(&g_lock, 0, sizeof(g_lock));
    g_lockCsOk = true;
}

// Live trigger: env-list walk (includes runtime-created triggers) or, without GF_LIVELIST, the Init registry
// [0x912B94] (count [0x912B90]; it can keep stale entries). Caller holds an SEH frame. The registry fallback is only
// good enough for reads (lock, box, label): the tint (GF_HL_GHOST lists the env-walk sigs) and the ScanBounds call
// (GPHighlightTick) require GF_LIVELIST.
static bool InLiveSet(DWORD t) {
    if (GPFeatureOk(GF_LIVELIST)) return GPLiveListContains(t);
    const DWORD n = Rd(0x00912B90), arr = Rd(0x00912B94);
    if (!arr || n > 20000) return false;
    for (DWORD i = 0; i < n; i++) if (Rd(arr + 4 * i) == t) return true;
    return false;
}

// Body = [t+0xE8] owned by t (item+0x14C) and not pending delete (item+0x10 bit 0x10). Caller holds an SEH frame.
static bool BodyOk(DWORD t, DWORD item) {
    return item >= 0x10000 && Rd(item + 0x14C) == t && !(*(const volatile WORD*)(item + 0x10) & 0x10);
}

static int LockProbeSEH(DWORD t, GPLock* o, const char** nice) {
    __try {
        int ty = -1;
        if (!InLiveSet(t) || !GPTrigValidEx(t, &ty)) return 0;
        o->t = t; o->tVt = Rd(t); o->sub = Rd(t + 0x104); o->idx = *(const volatile WORD*)(t + 0x134); o->type = ty;
        o->map = Rd(kMapHash);
        o->mo = GPIsMOType(ty) && Rd(t + 0x100) == 0x1E000002;
        const DWORD item = Rd(t + 0xE8);
        o->hadBody = BodyOk(t, item);
        o->item = o->hadBody ? item : 0;
        *nice = o->mo ? GPEnemyNiceName(t) : NULL;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

bool GPLockSet(DWORD t, const char* niceName) {
    if (!g_gpActive || !g_lockCsOk || !t) return false;
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) { GPLog("focus refused: only while playing or paused (flow %d)", flow); return false; }
    GPLock n;
    memset(&n, 0, sizeof(n));
    const char* nice = NULL;
    const int r = LockProbeSEH(t, &n, &nice);
    if (r != 1) { GPLog("focus refused: trigger 0x%08X is %s", t, r < 0 ? "unreadable" : "not a live trigger"); return false; }
    const char* base = (niceName && niceName[0]) ? niceName : nice ? nice : GPTrigTypeName(n.type);
    _snprintf_s(n.name, sizeof(n.name), _TRUNCATE, "%s #%u", base, (unsigned)n.idx);
    EnterCriticalSection(&g_lockCs);
    const bool same = g_lock.t == n.t && g_lock.tVt == n.tVt && g_lock.sub == n.sub && g_lock.idx == n.idx && g_lock.map == n.map;
    if (!same) { n.serial = ++g_lockSerial; g_lock = n; }
    LeaveCriticalSection(&g_lockCs);
    if (!same) GPLog("focus: %s (trigger 0x%08X, type %d %s%s)", n.name, t, n.type, GPTrigTypeName(n.type), n.hadBody ? "" : ", no body");
    return true;
}

static void DropLock(DWORD serial, bool any, const char* why) {
    if (!g_lockCsOk) return;
    char nm[64] = "";
    bool dropped = false;
    EnterCriticalSection(&g_lockCs);
    if (g_lock.t && (any || g_lock.serial == serial)) {
        strcpy_s(nm, sizeof(nm), g_lock.name);
        memset(&g_lock, 0, sizeof(g_lock));
        g_lock.serial = ++g_lockSerial;
        dropped = true;
    }
    LeaveCriticalSection(&g_lockCs);
    if (dropped) GPLog("focus dropped: %s (%s)", nm, why ? why : "released");
}

// v1.5 fix step (review): GPLockClear is the USER's Release (Target tab ###tlock, the grab key aimed at nothing). "Only the
// locked target is acted on" (user answer 1): the multi-tick jobs on the released trigger stop too (= Cancel jobs, logged).
// Engine drops (body gone, despawn, level change) go through DropLock(serial) and keep the jobs (Respawn re-locks).
int GPLockClear(const char* why) {
    GPLock old;
    const bool had = GPLockGet(&old);
    DropLock(0, true, why);
    if (!had) return 0;
    int n = GPEnemyCancelPending(old.t, "Release") ? 1 : 0;
    if (GPObjXCancel(old.t, "Release")) n++;
    return n;
}

bool GPLockGet(GPLock* out) {
    if (!g_lockCsOk) { memset(out, 0, sizeof(*out)); return false; }
    EnterCriticalSection(&g_lockCs);
    *out = g_lock;
    LeaveCriticalSection(&g_lockCs);
    return out->t != 0;
}

// v1.5 lock rule (user answer 2026-11-09: every action needs the lock): the queue and the TICK drain check requests with it
bool GPLockIs(DWORD t, DWORD tVt, DWORD sub, WORD idx) {
    GPLock lk;
    return t && GPLockGet(&lk) && lk.t == t && lk.tVt == tVt && lk.sub == sub && lk.idx == idx;
}

static void LockSetBody(DWORD serial, DWORD item) {
    EnterCriticalSection(&g_lockCs);
    if (g_lock.t && g_lock.serial == serial) { g_lock.hadBody = true; g_lock.item = item; }
    LeaveCriticalSection(&g_lockCs);
}

// Non-enemy targets: a box that breaks, or any OB_/CO_ trigger that goes to sleep out of range, frees its visual
// while the trigger lives on ("t+0xE8 == 0 does NOT mean broken"). Keep the lock and forget
// the old body; LockSetBody picks up the new one when the visual is re-created on wake.
static void LockForgetBody(DWORD serial) {
    EnterCriticalSection(&g_lockCs);
    if (g_lock.t && g_lock.serial == serial) { g_lock.hadBody = false; g_lock.item = 0; }
    LeaveCriticalSection(&g_lockCs);
}

// 1 = still the locked target (body/item filled), 0 = gone, -1 = exception.
static int LockCheckSEH(const GPLock* L, DWORD* item, int* body) {
    __try {
        const DWORD t = L->t;
        if (!InLiveSet(t)) return 0;
        if (Rd(t) != L->tVt || Rd(t + 0x104) != L->sub || *(const volatile WORD*)(t + 0x134) != L->idx) return 0;
        if (Rd(t + 0x110) & 2) return 0; // dead trigger
        const DWORD it = Rd(t + 0xE8);
        *body = BodyOk(t, it) ? 1 : 0;
        *item = *body ? it : 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void LockMaintain(int flow) {
    GPLock L;
    if (!GPLockGet(&L)) return;
    if (!InLevelFlow(flow)) { DropLock(L.serial, false, "left the level"); return; }
    if (Rd(kMapHash) != L.map) { DropLock(L.serial, false, "level changed"); return; }
    DWORD item = 0;
    int body = 0;
    const int r = LockCheckSEH(&L, &item, &body);
    if (r != 1) { DropLock(L.serial, false, r < 0 ? "exception while checking it" : "despawned, dead or freed"); return; }
    if (body) { if (!L.hadBody || L.item != item) LockSetBody(L.serial, item); }
    else if (L.hadBody) {
        // only for MO_ enemies does "body removed" mean dead: a placed MO's death sets state 0x1800 (sleep), not bit 2
        if (L.mo) DropLock(L.serial, false, "died (body removed)");
        else LockForgetBody(L.serial); // post-v9.2 fix: a broken / sleeping box keeps its lock
    }
}

// ============================================================================================
// Native tint ("ghost"): Present hook, main thread
// ============================================================================================
struct Ghost {
    bool active;                  // our colour and bits are in item+0x4C / +0x64
    DWORD serial, t, tVt, sub, map, item;
    float base[4]; WORD baseBits; // the game's colour and (flags & 0x3E), game writes adopted every frame
    float wrote[4];               // colour written last
};
static Ghost g_gh;                // main thread only
static int g_ghSettle = 0;        // frames to wait after a visor/goggles/cutscene suspend before capturing again
static const char* g_ghWhy = "";  // why the tint is not on (status line)
static bool g_ghExLogged = false;

// XItem body usable for the tint (recipe validation). Caller holds an SEH frame.
static bool GhostItemOk(DWORD t, DWORD item) { return BodyOk(t, item) && Rd(item) == VT_XITEM; }

// Game writes since our last write become the new baseline: a colour that differs from ours (trigger fade 0x420490
// writes (1,1,1,a) and toggles 0x2) -> baseline colour, bits by the engine idiom (0x4F4596: 0x2 if a != 1, 0x4 if
// rgb != 1); a bit of 0x3E the game cleared is cleared in the baseline. Caller holds an SEH frame.
static void GhostAdopt(Ghost* g) {
    const volatile float* c = (const volatile float*)(g->item + 0x4C);
    const float cur[4] = {c[0], c[1], c[2], c[3]};
    const WORD f = *(const volatile WORD*)(g->item + 0x64);
    if (memcmp(cur, g->wrote, sizeof(cur)) != 0) {
        memcpy(g->base, cur, sizeof(cur));
        int b = g->baseBits & ~6;
        if (cur[3] != 1.0f) b |= 2;
        if (cur[0] != 1.0f || cur[1] != 1.0f || cur[2] != 1.0f) b |= 4;
        g->baseBits = (WORD)b;
    }
    g->baseBits = (WORD)(g->baseBits & ~(kGhostBits & ~f));
}

// capture = first frame on this item: baseline = current colour and (flags & 0x3E). 1 = written, 0 = not valid.
static int GhostApplySEH(Ghost* g, bool capture, const float* col) {
    __try {
        if (Rd(kMapHash) != g->map || Rd(g->t + 0xE8) != g->item || !GhostItemOk(g->t, g->item)) return 0;
        volatile float* c = (volatile float*)(g->item + 0x4C);
        volatile WORD* f = (volatile WORD*)(g->item + 0x64);
        if (capture) {
            for (int k = 0; k < 4; k++) g->base[k] = c[k];
            g->baseBits = (WORD)(*f & kGhostBits);
        } else {
            GhostAdopt(g);
        }
        for (int k = 0; k < 4; k++) { c[k] = col[k]; g->wrote[k] = col[k]; }
        *f = (WORD)(*f | kGhostBits); // one 16-bit read-modify-write: 0x20 never without 0x10, +0x66/+0x67 untouched
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Restore only the item we wrote, and only while it is still the validated body of the same trigger on the same map.
static int GhostRestoreSEH(Ghost* g) {
    __try {
        if (Rd(kMapHash) != g->map || !InLiveSet(g->t)) return 0;
        if (Rd(g->t) != g->tVt || Rd(g->t + 0x104) != g->sub || (Rd(g->t + 0x110) & 2)) return 0;
        if (Rd(g->t + 0xE8) != g->item || !GhostItemOk(g->t, g->item)) return 0;
        GhostAdopt(g);
        volatile float* c = (volatile float*)(g->item + 0x4C);
        for (int k = 0; k < 4; k++) c[k] = g->base[k];
        volatile WORD* f = (volatile WORD*)(g->item + 0x64);
        *f = (WORD)((*f & ~kGhostBits) | g->baseBits);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// 1 = scan visor ([0x91550C], tint path 0x470F8A) or Gadget Goggles ([[0x912784]+0x564], 0x470EB4) active: XItem
// vt[12] rewrites colour and bits during the render then. An exception counts as active.
static int SuspendSEH() {
    __try {
        if (Rd(kScanMode) != 0) return 1;
        const DWORD w = Rd(kGameWnd);
        return (w && *(const volatile BYTE*)(w + 0x564)) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

static void GhostRelease() {
    if (!g_gh.active) return;
    const int r = GhostRestoreSEH(&g_gh);
    if (r < 0) GPLog("highlight: exception while restoring the tint of item 0x%08X (dropped)", g_gh.item);
    else if (r == 0) GPLog("highlight: item 0x%08X is no longer valid: tint dropped without a restore", g_gh.item);
    g_gh.active = false;
}

static void GhostStep(int flow, const GPLock* L) {
    bool want = L && g_gp.highlight && g_gp.hlGhost;
    g_ghWhy = !L ? "" : want ? "" : "off (Settings > Overlay)";
    if (want && g_gpFault) { want = false; g_ghWhy = "overlay fault"; }
    if (want && !GPFeatureOk(GF_HL_GHOST)) { want = false; g_ghWhy = GPFeatureWhy(GF_HL_GHOST); }
    if (want && flow != 3 && flow != 4) {
        want = false;
        g_ghWhy = flow == 6 ? "paused during cutscenes" : "only while playing";
        g_ghSettle = 2;
    }
    if (want && SuspendSEH()) {
        want = false;
        g_ghWhy = "paused while the scan visor or the goggles are up";
        g_ghSettle = 2; // the first render after the visor runs vt[12]'s cleanup (0x47121D); capture after it
    } else if (want && g_ghSettle > 0) {
        g_ghSettle--;
        want = false;
        g_ghWhy = "resuming";
    }
    if (want && !L->item) { want = false; g_ghWhy = "no body (box only)"; }

    if (g_gh.active) {
        const bool sameTarget = want && g_gh.serial == L->serial && g_gh.t == L->t;
        if (sameTarget && g_gh.item != L->item) g_gh.active = false; // new body: forget the old item, never write it
        else if (!sameTarget) GhostRelease();
    }
    if (!want) return;

    float col[4];
    for (int k = 0; k < 3; k++) col[k] = Clamp(g_gp.hlColor[k], 0.0f, 1.0f);
    col[3] = Clamp(g_gp.hlColor[3], 0.05f, 0.95f); // the through-wall pass is the alpha list: a < 1
    if (!g_gh.active) {
        memset(&g_gh, 0, sizeof(g_gh));
        g_gh.serial = L->serial; g_gh.t = L->t; g_gh.tVt = L->tVt; g_gh.sub = L->sub; g_gh.map = L->map; g_gh.item = L->item;
        const int r = GhostApplySEH(&g_gh, true, col);
        g_gh.active = r == 1;
        if (r == 1) GPLog("highlight: tint on item 0x%08X of %s (baseline flags 0x%02X)", g_gh.item, L->name, (unsigned)g_gh.baseBits);
        else if (r == 0) g_ghWhy = "no XItem model (box only)";
        else if (!g_ghExLogged) { g_ghExLogged = true; GPLog("highlight: exception while applying the tint (dropped)"); }
        return;
    }
    const int r = GhostApplySEH(&g_gh, false, col);
    if (r != 1) {
        g_gh.active = false;
        GPLog("highlight: tint of item 0x%08X dropped (%s)", g_gh.item, r < 0 ? "exception" : "no longer valid");
    }
}

void GPHighlightPresent() {
    if (!g_gpActive || !g_lockCsOk || GetCurrentThreadId() != g_mainTid) return;
    const int flow = GameFlowId();
    LockMaintain(flow);
    GPLock L;
    const bool have = GPLockGet(&L);
    GhostStep(flow, have ? &L : NULL);
}

// ============================================================================================
// Bounds: TICK (flow 3, main thread)
// ============================================================================================
struct Bounds { DWORD serial, item; float off[3]; float extA, extB; bool ok; };
static Bounds g_bd;              // main thread only: TICK writes, the ImGui frame reads
static DWORD g_bdBadSerial = 0;  // ScanBounds raised for this lock: marker only until the lock changes
static int g_sbSig = -1;         // HL_scanbounds + HL_scanbounds_ret matched

// thiscall(node, vec4* centre, float* extA (half-height), float* extB (max half-width), trig) ret 0x10, returns al
typedef bool(__fastcall* ScanBounds_t)(void* node, void* edx, float* centre, float* extA, float* extB, DWORD trig);
static const ScanBounds_t GameScanBounds = (ScanBounds_t)0x0049EBF0;

static int BoundsSEH(DWORD t, DWORD item, Bounds* b) {
    __try {
        // 0x49EC7A derefs [0x912AA4] without a null check (subtype 0x1F0000F6 path)
        if (!Rd(kPlayer) || !InLiveSet(t) || Rd(t + 0xE8) != item || !GhostItemOk(t, item)) return 0;
        DWORD node[4] = {0, 0, t, 0}; // fake scan node {prev, next, trig, flags}
        float c[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float ea = 0.0f, eb = 0.0f;
        if (!GameScanBounds(node, 0, c, &ea, &eb, t)) return 0;
        if (!Fin(c[0]) || !Fin(c[1]) || !Fin(c[2]) || !(ea > 0.01f && ea < 200.0f) || !(eb > 0.01f && eb < 200.0f)) return 0;
        // centre offset from the item translation (+0xB8) in item-row coordinates: follows rotation between ticks
        const volatile float* T = (const volatile float*)(item + 0xB8);
        const float d[3] = {c[0] - T[0], c[1] - T[1], c[2] - T[2]};
        for (int k = 0; k < 3; k++) {
            const volatile float* r = (const volatile float*)(item + 0x88 + 0x10 * k);
            const float l2 = r[0] * r[0] + r[1] * r[1] + r[2] * r[2];
            b->off[k] = l2 > 1e-8f ? (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / l2 : 0.0f;
        }
        b->extA = ea;
        b->extB = eb;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void GPHighlightTick() {
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    if (g_sbSig < 0) g_sbSig = (GPSigOk("HL_scanbounds") && GPSigOk("HL_scanbounds_ret")) ? 1 : 0;
    GPLock L;
    // GF_LIVELIST: never call the game on a trigger that only the stale-prone Init registry vouches for (marker only)
    if (!g_sbSig || !g_gp.highlight || !g_gp.hlBox || !GPFeatureOk(GF_HL_BOX) || !GPFeatureOk(GF_LIVELIST) || !GPLockGet(&L) ||
        !L.item || L.serial == g_bdBadSerial) {
        g_bd.ok = false;
        return;
    }
    Bounds b;
    memset(&b, 0, sizeof(b));
    const int r = BoundsSEH(L.t, L.item, &b);
    if (r == 1) {
        b.serial = L.serial; b.item = L.item; b.ok = true;
        g_bd = b;
        return;
    }
    g_bd.ok = false;
    if (r < 0) { g_bdBadSerial = L.serial; GPLog("highlight: exception in ScanBounds for %s: marker only", L.name); }
}

// ============================================================================================
// Box / label / edge arrow (ImGui frame, main thread).
// ============================================================================================
struct WorldCam {
    float vp[16];        // [[0x915750]+0x144]+0x9FC (0x52C940), row-major, clip = [x y z 1] * vp, clip.w = view depth
    float dispW, dispH;  // XDisplay size, display px
    float orgX, orgY;    // ints 0x99B5F0 / 0x99B5F4 (no store in .text: 0)
    float cx, cy;        // principal point: centre of the XGameWnd +0x18 int rect {x, y, w, h} (0x65E5A7)
};

static int CaptureWorldCamSEH(WorldCam* c) {
    __try {
        if (*(const volatile BYTE*)0x00912596 || *(const volatile BYTE*)0x00912518) return 0; // 0x46C050 skipped the world
        const DWORD camItem = Rd(kCamItem), disp = Rd(kDisplay), wnd = Rd(kGameWnd);
        if (!camItem || !disp || !wnd) return 0;
        const DWORD h = Rd(camItem + 0x144);
        if (!h || Rd(h) != VT_CAMH) return 0;
        const volatile float* m = (const volatile float*)(h + 0x9FC);
        for (int i = 0; i < 16; i++) { c->vp[i] = m[i]; if (!Fin(c->vp[i])) return 0; }
        c->dispW = (float)*(const volatile WORD*)(disp + 0xA);
        c->dispH = (float)*(const volatile WORD*)(disp + 0xC);
        c->orgX = (float)(int)Rd(0x0099B5F0);
        c->orgY = (float)(int)Rd(0x0099B5F4);
        const volatile int* r = (const volatile int*)(wnd + 0x18);
        c->cx = (float)r[0] + 0.5f * (float)r[2];
        c->cy = (float)r[1] + 0.5f * (float)r[3];
        // Stale-copy guard (ctor 0x52F708 = identity; a skipped builder leaves an old camera): VP column 3 must be the
        // world camera's unit forward = target (+0x2C) - eye (+0x1C) of [0x912784]+0x3F8.
        const volatile float* cam = (const volatile float*)(wnd + 0x3F8);
        const float f[3] = {cam[0x2C / 4] - cam[0x1C / 4], cam[0x30 / 4] - cam[0x20 / 4], cam[0x34 / 4] - cam[0x24 / 4]};
        const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        const float* v = c->vp;
        const float cl = sqrtf(v[3] * v[3] + v[7] * v[7] + v[11] * v[11]);
        if (!(fl > 1e-6f) || !(cl > 0.98f && cl < 1.02f)) return 0;
        if (!((v[3] * f[0] + v[7] * f[1] + v[11] * f[2]) / (fl * cl) > 0.995f)) return 0;
        return (c->dispW > 0.0f && c->dispH > 0.0f) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

struct Geom { float T[3]; float rows[3][3]; bool xitem; DWORD item; float pl[3]; bool plOk; };

// Position (and for an XItem body: raw matrix rows +0x88/+0x98/+0xA8, translation +0xB8) of the locked target.
static int ReadGeomSEH(const GPLock* L, Geom* g) {
    __try {
        const DWORD t = L->t;
        if (Rd(t) != L->tVt || Rd(t + 0x104) != L->sub) return 0;
        const DWORD item = Rd(t + 0xE8);
        const volatile float* p;
        if (item >= 0x10000 && Rd(item + 0x14C) == t && Rd(item) == VT_XITEM) {
            for (int r = 0; r < 3; r++) {
                const volatile float* row = (const volatile float*)(item + 0x88 + 0x10 * r);
                for (int k = 0; k < 3; k++) { g->rows[r][k] = row[k]; if (!Fin(g->rows[r][k])) return 0; }
            }
            p = (const volatile float*)(item + 0xB8);
            g->xitem = true;
            g->item = item;
        } else if (item >= 0x10000 && Rd(item + 0x14C) == t) {
            p = (const volatile float*)(item + 0xE8); // logic position (same as the picker)
        } else {
            p = (const volatile float*)(t + 0xA4);    // trigger position
        }
        for (int k = 0; k < 3; k++) g->T[k] = p[k];
        const DWORD pl = Rd(kPlayer);
        if (pl) {
            const volatile float* pp = (const volatile float*)(pl + 0xE8);
            for (int k = 0; k < 3; k++) g->pl[k] = pp[k];
            g->plOk = Fin(g->pl[0]) && Fin(g->pl[1]) && Fin(g->pl[2]);
        }
        return (Fin(g->T[0]) && Fin(g->T[1]) && Fin(g->T[2])) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

struct Clip { float x, y, w; };
static Clip ToClip(const WorldCam& c, const float* p) { // same expression as 0x52C970 (translation row added once)
    const float* m = c.vp;
    Clip k = {p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12], p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13],
              p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15]};
    return k;
}
// Display px -> ImGui coordinates. The DX9 backend draws 1:1 into render-target px, so map to the back-buffer size.
static ImVec2 ToOut(const WorldCam& c, float px, float py, float W, float H) {
    return ImVec2((px - c.orgX) * W / c.dispW, (py - c.orgY) * H / c.dispH);
}
static const float kNearW = 0.05f; // engine: w <= 0 ([0x8B742C]) is behind; keep a margin
static bool Project(const WorldCam& c, const float* p, float W, float H, ImVec2* out) {
    const Clip k = ToClip(c, p);
    if (!(k.w > kNearW)) return false;
    *out = ToOut(c, k.x / k.w, k.y / k.w, W, H);
    return Fin(out->x) && Fin(out->y);
}
// 3D segment clipped against w = kNearW in clip space (clip coordinates are linear along the segment).
static void Seg(ImDrawList* dl, const WorldCam& c, const float* a, const float* b, float W, float H, ImU32 col, float th) {
    Clip A = ToClip(c, a), B = ToClip(c, b);
    if (!(A.w > kNearW) && !(B.w > kNearW)) return;
    if (!(A.w > kNearW)) {
        const float t = (kNearW - A.w) / (B.w - A.w);
        A.x += t * (B.x - A.x); A.y += t * (B.y - A.y); A.w = kNearW;
    } else if (!(B.w > kNearW)) {
        const float t = (kNearW - B.w) / (A.w - B.w);
        B.x += t * (A.x - B.x); B.y += t * (A.y - B.y); B.w = kNearW;
    }
    const ImVec2 pa = ToOut(c, A.x / A.w, A.y / A.w, W, H), pb = ToOut(c, B.x / B.w, B.y / B.w, W, H);
    if (!Fin(pa.x) || !Fin(pa.y) || !Fin(pb.x) || !Fin(pb.y)) return;
    dl->AddLine(pa, pb, col, th);
}
// Oriented box: centre + 3 world half-axis vectors (raw item rows x ScanBounds half-extents).
static void DrawOBB(ImDrawList* dl, const WorldCam& c, const float* ctr, const float ax[3][3], float W, float H, ImU32 col, float th) {
    float v[8][3];
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 3; k++)
            v[i][k] = ctr[k] + ((i & 1) ? 1.0f : -1.0f) * ax[0][k] + ((i & 2) ? 1.0f : -1.0f) * ax[1][k] + ((i & 4) ? 1.0f : -1.0f) * ax[2][k];
    static const int E[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (int e = 0; e < 12; e++) Seg(dl, c, v[E[e][0]], v[E[e][1]], W, H, col, th);
}
// Direction from the principal point toward p in display px, valid for either sign of w (X - cx*w = fx * view x).
static bool EdgeDir(const WorldCam& c, const float* p, float* dx, float* dy) {
    const Clip k = ToClip(c, p);
    float x = k.x - c.cx * k.w, y = k.y - c.cy * k.w;
    const float l = sqrtf(x * x + y * y);
    if (!(l > 1e-6f)) return false;
    *dx = x / l;
    *dy = y / l;
    return true;
}

static ImU32 Col32(float r, float g, float b, float a) {
    return IM_COL32((int)(Clamp(r, 0, 1) * 255.0f + 0.5f), (int)(Clamp(g, 0, 1) * 255.0f + 0.5f), (int)(Clamp(b, 0, 1) * 255.0f + 0.5f),
                    (int)(Clamp(a, 0, 1) * 255.0f + 0.5f));
}

// Text with a dark plate at top-left (x, y), kept inside the screen.
static void Label(ImDrawList* dl, float x, float y, const ImVec2& ts, const char* txt, ImU32 col, float W, float H) {
    x = Clamp(x, 4.0f, W - ts.x - 4.0f);
    y = Clamp(y, 4.0f, H - ts.y - 4.0f);
    dl->AddRectFilled(ImVec2(x - 4.0f, y - 2.0f), ImVec2(x + ts.x + 4.0f, y + ts.y + 2.0f), IM_COL32(0, 0, 0, 150), 3.0f);
    dl->AddText(ImVec2(x, y), col, txt);
}

// v1.5 hover preview: the back-buffer size of the last overlay frame (GPHighlightDraw runs first in every frame)
static float g_prevBbW = 0.0f, g_prevBbH = 0.0f;

// ---- v9.5 vision begin ----
// Vision overlay (gpig_vision.cpp builds the polylines; menu open only, [Overlay] VisionShape): the focused enemy's range ring (kind 0, the exact
// CanSee range gate), cone (kind 1) and secondary cone (kind 2), projected with the same VP snapshot / clipping as the box. Reads only.
static void GPVisionDrawWorld(float bbW, float bbH) {
    if (!g_gpActive || !g_gpOpen || !g_gp.visionDraw || !GPFeatureOk(GF_VISION) || !GPFeatureOk(GF_HL_BOX)) return;
    GPLock L;
    if (!GPLockGet(&L) || !L.mo) return;
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4 && flow != 6) return;
    const GPVisionShape* sh = GPVisionShapeNow(L);
    if (!sh || sh->n <= 0) return;
    WorldCam cam;
    memset(&cam, 0, sizeof(cam));
    if (CaptureWorldCamSEH(&cam) != 1) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = bbW > 0.0f ? bbW : ds.x, H = bbH > 0.0f ? bbH : ds.y;
    if (!(W > 0.0f && H > 0.0f)) return;
    const float sc = GPOverlayScaleNow();
    const ImU32 shade = IM_COL32(0, 0, 0, 120);
    const ImU32 col[3] = {Col32(0.35f, 0.85f, 1.0f, 0.65f), Col32(0.45f, 1.0f, 0.45f, 0.95f), Col32(1.0f, 0.9f, 0.3f, 0.85f)};
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (int i = 0; i < sh->n; i++) Seg(dl, cam, sh->seg[i].a, sh->seg[i].b, W, H, shade, 3.5f * sc);
    for (int i = 0; i < sh->n; i++) Seg(dl, cam, sh->seg[i].a, sh->seg[i].b, W, H, col[sh->seg[i].kind > 2 ? 2 : sh->seg[i].kind], 1.5f * sc);
    ImVec2 pa;
    if (Project(cam, sh->apex, W, H, &pa)) {
        char txt[120];
        _snprintf_s(txt, sizeof(txt), _TRUNCATE, "Vision %.1f m  yaw %.0f  pitch %.0f deg%s%s", sh->range, sh->yaw, sh->pitch, sh->haveAxes ? "" : "  (ring only: no item axes)",
                    sh->match ? "" : "  (handler != controller)");
        const ImVec2 ts = ImGui::CalcTextSize(txt);
        Label(dl, pa.x - ts.x * 0.5f, pa.y + 10.0f * sc, ts, txt, col[1], W, H);
    }
}
// ---- v9.5 vision end ----

bool GPHighlightWantsFrame() {
    if (!g_gpActive || !g_lockCsOk || !g_gp.highlight || !g_gp.hlBox) return false;
    if (!*(volatile DWORD*)&g_lock.t) return false; // aligned DWORD read: a hint, GPHighlightDraw re-reads under the lock
    const int f = GameFlowId();
    return (f == 3 || f == 4 || f == 6) && GPFeatureOk(GF_HL_BOX);
}

void GPHighlightDraw(float bbW, float bbH) {
    g_prevBbW = bbW; g_prevBbH = bbH; // v1.5: the hover preview later in this frame projects with the same size
    GPVisionDrawWorld(bbW, bbH); // v9.5: menu open only, own gates (before the highlight's early returns)
    if (!g_gpActive || !g_gp.highlight || !g_gp.hlBox || !GPFeatureOk(GF_HL_BOX)) return;
    GPLock L;
    if (!GPLockGet(&L)) return;
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4 && flow != 6) return;
    WorldCam cam;
    memset(&cam, 0, sizeof(cam));
    if (CaptureWorldCamSEH(&cam) != 1) return;
    Geom g;
    memset(&g, 0, sizeof(g));
    if (ReadGeomSEH(&L, &g) != 1) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = bbW > 0.0f ? bbW : ds.x, H = bbH > 0.0f ? bbH : ds.y;
    if (!(W > 0.0f && H > 0.0f)) return;
    const float sc = GPOverlayScaleNow();
    const float th = 2.0f * sc;
    const ImU32 col = Col32(g_gp.hlColor[0], g_gp.hlColor[1], g_gp.hlColor[2], 1.0f), shade = IM_COL32(0, 0, 0, 150);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    float ctr[3] = {g.T[0], g.T[1], g.T[2]}, top[3] = {g.T[0], g.T[1], g.T[2]};
    bool boxed = false;
    if (g.xitem && g_bd.ok && g_bd.serial == L.serial && g_bd.item == g.item) {
        float ax[3][3];
        for (int k = 0; k < 3; k++) {
            ctr[k] = g.T[k] + g_bd.off[0] * g.rows[0][k] + g_bd.off[1] * g.rows[1][k] + g_bd.off[2] * g.rows[2][k];
            ax[0][k] = g.rows[0][k] * g_bd.extB;
            ax[1][k] = g.rows[1][k] * g_bd.extA;
            ax[2][k] = g.rows[2][k] * g_bd.extB;
        }
        for (int k = 0; k < 3; k++) top[k] = ctr[k] + ax[1][k];
        DrawOBB(dl, cam, ctr, ax, W, H, shade, th + 2.0f);
        DrawOBB(dl, cam, ctr, ax, W, H, col, th);
        boxed = true;
    }

    char txt[96];
    if (g.plOk) {
        const float dx = ctr[0] - g.pl[0], dy = ctr[1] - g.pl[1], dz = ctr[2] - g.pl[2];
        _snprintf_s(txt, sizeof(txt), _TRUNCATE, "%s  %.1f m", L.name, sqrtf(dx * dx + dy * dy + dz * dz));
    } else {
        _snprintf_s(txt, sizeof(txt), _TRUNCATE, "%s", L.name);
    }
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    const float m = 28.0f * sc; // screen margin for "on screen" and the edge arrow
    ImVec2 pc;
    if (Project(cam, ctr, W, H, &pc) && pc.x >= m && pc.x <= W - m && pc.y >= m && pc.y <= H - m) {
        if (!boxed) { // no bounds (itemless, non-XItem, bounds not ready): marker ring
            dl->AddCircle(pc, 9.0f * sc, shade, 0, th + 2.0f);
            dl->AddCircle(pc, 9.0f * sc, col, 0, th);
            dl->AddCircleFilled(pc, 2.5f * sc, col);
        }
        ImVec2 pt;
        if (!boxed || !Project(cam, top, W, H, &pt)) pt = ImVec2(pc.x, pc.y - 12.0f * sc);
        Label(dl, pt.x - ts.x * 0.5f, pt.y - 4.0f * sc - ts.y, ts, txt, col, W, H); // above the box top / marker
        return;
    }
    // Off screen or behind the camera: arrow on the screen edge, pointing toward the target.
    float dx = 0.0f, dy = 1.0f;
    if (!EdgeDir(cam, ctr, &dx, &dy)) { dx = 0.0f; dy = 1.0f; }
    dx *= W / cam.dispW;
    dy *= H / cam.dispH;
    const float l = sqrtf(dx * dx + dy * dy);
    if (!(l > 1e-6f)) { dx = 0.0f; dy = 1.0f; } else { dx /= l; dy /= l; }
    ImVec2 C = ToOut(cam, cam.cx, cam.cy, W, H);
    if (!Fin(C.x) || !Fin(C.y)) C = ImVec2(W * 0.5f, H * 0.5f);
    C.x = Clamp(C.x, m + 1.0f, W - m - 1.0f);
    C.y = Clamp(C.y, m + 1.0f, H - m - 1.0f);
    float t = 1.0e30f;
    if (dx > 1e-6f) t = (W - m - C.x) / dx; else if (dx < -1e-6f) t = (m - C.x) / dx;
    if (dy > 1e-6f) { const float ty = (H - m - C.y) / dy; if (ty < t) t = ty; }
    else if (dy < -1e-6f) { const float ty = (m - C.y) / dy; if (ty < t) t = ty; }
    if (!(t > 0.0f && t < 1.0e7f)) return;
    const ImVec2 tip(C.x + dx * t, C.y + dy * t);
    const float s = 20.0f * sc;
    const ImVec2 b(tip.x - dx * s, tip.y - dy * s);
    const ImVec2 p1(b.x - dy * s * 0.55f, b.y + dx * s * 0.55f), p2(b.x + dy * s * 0.55f, b.y - dx * s * 0.55f);
    dl->AddTriangleFilled(tip, p1, p2, col);
    dl->AddTriangle(tip, p1, p2, shade, 1.5f * sc);
    // label just inside the arrow base, shifted by half its size along the arrow so the plate never covers it
    const float lx = b.x - dx * (8.0f * sc + ts.x * 0.5f), ly = b.y - dy * (8.0f * sc + ts.y * 0.5f);
    Label(dl, lx - ts.x * 0.5f, ly - ts.y * 0.5f, ts, txt, col, W, H);
}

// ============================================================================================
// v1.5 hover preview ([Overlay] HoverPreview, user answer 2026-11-09 "ok"): while the menu is open, the entity of the
// hovered list / link / Level-logic row gets a thin cyan screen box for this frame. Reads only (own SEH), no native
// writes, no tint: the glow stays lock-only. Same projection as the lock box (VP snapshot handler+0x9FC, stale check).
// ============================================================================================
static int PreviewPosSEH(DWORD t, float* P) { // position: XItem matrix +0xB8, else item / trigger logic position
    __try {
        int ty = -1;
        if (!GPTrigValidEx(t, &ty)) return 0;
        const DWORD item = Rd(t + 0xE8);
        const volatile float* p = (const volatile float*)(t + 0xA4);
        if (item >= 0x10000 && Rd(item + 0x14C) == t) p = (const volatile float*)(Rd(item) == VT_XITEM ? item + 0xB8 : item + 0xE8);
        for (int k = 0; k < 3; k++) P[k] = p[k];
        return (Fin(P[0]) && Fin(P[1]) && Fin(P[2])) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void GPHighlightPreview(DWORD t) {
    if (!g_gpActive || !t || !g_gp.hoverPreview || !g_gpOpen || !GPFeatureOk(GF_HL_BOX)) return;
    static int s_frame = -1;
    static DWORD s_t = 0;
    const int fr = ImGui::GetFrameCount();
    if (s_frame == fr && s_t == t) return; // once per frame per entity (a row and its tooltip may both ask)
    s_frame = fr; s_t = t;
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4 && flow != 6) return;
    WorldCam cam;
    memset(&cam, 0, sizeof(cam));
    if (CaptureWorldCamSEH(&cam) != 1) return;
    float P[3];
    if (PreviewPosSEH(t, P) != 1) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = g_prevBbW > 0.0f ? g_prevBbW : ds.x, H = g_prevBbH > 0.0f ? g_prevBbH : ds.y;
    if (!(W > 0.0f && H > 0.0f)) return;
    const float sc = GPOverlayScaleNow();
    ImVec2 pc, pu;
    if (!Project(cam, P, W, H, &pc)) return; // behind the camera: no box (the row's distance / angle tooltip says where)
    const float up[3] = {P[0], P[1] + 1.0f, P[2]};
    float hs = 10.0f * sc; // half size: about 0.6 m at its distance, kept readable
    if (Project(cam, up, W, H, &pu)) hs = Clamp(fabsf(pu.y - pc.y) * 0.6f, 8.0f * sc, 160.0f * sc);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 a(pc.x - hs, pc.y - hs), b(pc.x + hs, pc.y + hs);
    dl->AddRect(a, b, IM_COL32(0, 0, 0, 140), 0.0f, 3.0f * sc);
    dl->AddRect(a, b, IM_COL32(90, 220, 255, 235), 0.0f, 1.0f * sc);
    dl->AddCircleFilled(pc, 2.0f * sc, IM_COL32(90, 220, 255, 235));
}

const char* GPHighlightStatus() {
    static char buf[200];
    GPLock L;
    if (!GPLockGet(&L)) return "no focus";
    if (!g_gp.highlight) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "focused: %s   highlight off (Settings > Overlay > Highlight)", L.name);
        return buf;
    }
    const char* tint = !g_gp.hlGhost ? "off" : (g_gh.active && g_gh.serial == L.serial) ? "on" : g_ghWhy[0] ? g_ghWhy : "pending";
    const char* box = !g_gp.hlBox ? "off" : !GPFeatureOk(GF_HL_BOX) ? GPFeatureWhy(GF_HL_BOX)
                      : (g_bd.ok && g_bd.serial == L.serial) ? "box" : "marker";
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "focused: %s   tint: %s   box: %s", L.name, tint, box);
    return buf;
}
