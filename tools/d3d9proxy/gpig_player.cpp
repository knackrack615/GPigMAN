// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.4 (proxy v9.3b part 1): "Jump to" (the locked target; v1.5: a typed #idx is the Target tab picker's #idx field,
// then lock + Jump to; 8-deep undo) and
// Noclip. v1.5 (unified Target tab): the Jump buttons live only in the Target tab's lock row (Jump to off without a
// lock, Undo jump also unlocked, Force slot always reserved); the Player tab keeps Noclip; the danger two-click uses the
// app-wide armed slot (GPConfirmArm / GPKEY_JUMP*, still armed by the TICK after its danger scan).
// v1.5 (proxy v9.3c) Section warp (Level tab, GF_SECWARP): every PL_StartPoint of the map and the dev-hub alcoves; the warp
// is the engine's own in-map teleport (the alcove's TR_LoadLevel message 0x10, or the GFM teleport request [0x9159D0] =
// the start), pushes an Undo jump entry first and moves the respawn point (TeleportTo does). See "Section warp" below.
// Every address below was re-read in the memdump for this step.
//   * NEVER calls TeleportTo 0x46BC30, OnCommand 0x46B120 or SetRespawnPoint 0x544F90. JumpApply replays the GPig half of
//     TeleportTo (rotation, position, transform cache, ResetHistory, Move task yaw, zone word, camera orbit + pivot + snap,
//     Mooch recall) without the respawn point, the RDV / buddy part and the onteleporting script; plus ZeroVelocity and a
//     raise-only damage-block grace.
//   * Threads: the overlay frame only READS (gates) and raises requests. Every write and engine call runs in
//     the TICK (Hook_Tick 0x458A3A, flow 3, main thread) through GPPlayerTick, right after the core TICK drain and before
//     UpdateTriggers (so trigger volumes see the new position in the same tick). The lock / undo epochs run in the
//     Present hook (GPDrainFrame -> GPPlayerFrame). Every game read sits in a small SEH-only function.
//   * Noclip (Darwin only): phys word +8 |= 3 (bit0 no gravity 0x4AE052, bit1 no world collision 0x60BEDC; climb/ledge/
//     melee set 0x303 the same way), grounded latch +0x0A |= 1 every tick (no Fall mode, no 30 m fall death), control
//     lock 0x4582B0(1, -1) (controller Inactive, idle pose), movement = raw displacement phys+0x14 scaled by T*dt.
//     The Inactive update 0x5B7BE0 refreshes only the camera target / pivot / left stick (0x5B0260) and then ZEROES the
//     camera turn input hc+0x91C/+0x920 (0x5B7C24); Default feeds it through 0x5B04E0 (0x5BD370). So while noclip
//     holds the lock, the Inactive vtable slot 0x718050 runs Hook_InactiveUpd: the stock update, then 0x5B04E0 (mouse x
//     the game's sensitivity, or the right stick; invert + turn speed stay in the camera mode, 0x52C770 / 0x521FF0),
//     only with our lock alone, flow 3, menu not blocking input (g_gpBlock: menu open AND [Overlay] BlockInput) and,
//     in eye-orbit camera modes, the eye's neighbourhood not in an unloaded sub-map (zone 0xFFFF). That guard is cheap
//     but NOT a proven flow-9 protection (a valid zone that never activates is UNKNOWN): GPPlayerFrame logs flow-9 waits.
//     While on: TR_Killzone vt5 / TR_LoadLevel vt6 slot stubs (old values signature-checked)
//     and the pre-physics re-assert hook (rel32 at 0x458A73 -> 0x46FDE0); all are removed on exit, when the engine
//     resets the control lock (level load / reload, Darwin dying: g_lockEpoch) and at DLL detach. Teleporting (5),
//     WaitZone (8), CameraCutWaitZone (9), Pause and Cutscene keep the lock: noclip holds still and goes on. Exit only in
//     a flow-3 tick with the control-lock count back to ours: Drop here (floor probe 30 m down + danger scan), else Return
//     to the entry point; bits are only cleared in place after a lock reset (new level, or after the respawn teleport).
//     No step may leave every zone (the camera would wait in flow 9 forever).
// v1.6 (proxy v9.4 impl-3) MCP link (gpig_rpc.cpp): GPPlayerJumpRequest / GPPlayerNoclipRequest = the lock-row Jump to /
// Force / Undo and the Noclip button with their gates (Jump to / Force on the LOCKED target only, Force only while offered);
// ProcessJump / ProcessNoclipReq claim the assistant's request and report it (a danger arm = confirm_required); every UI /
// hotkey writer of a request and every drop path answers a pending assistant request "not run" first.
#include "gpig_internal.h"
#include "gpig_rpc.h" // v9.4 MCP link: GPPlayerJumpRequest / GPPlayerNoclipRequest, claim + report of the assistant's requests
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

// ============================================================================================
// Engine addresses (2009-06-04 Steam build; gpig_sigs.h JT_* / NC_* / X_* entries, GF_JUMPTO / GF_NOCLIP)
// ============================================================================================
static const DWORD kPlayer = 0x00912AA4, kDarwin = 0x009128DC, kMooch = 0x009128E8, kGameWnd = 0x00912784;
static const DWORD kMapHash = 0x008FC8C4, kEnv = 0x00912AA8, kCamOwner = 0x00915738, kApp = 0x00912170;
static const DWORD kLockCount = 0x00912454, kPad = 0x009905CC;
static const DWORD kGfmCut = 0x009159CC, kGfmTp = 0x009159D0, kGfmB = 0x009159D4, kGfmMovie = 0x009159E0; // X_GfmRequestInit
static const DWORD kIdxMoveTask = 0x009155F4, kIdxDeathTask = 0x00915634, kIdxRdvTask = 0x0091568C;   // [[h+0x4EC]+4*idx]
static const DWORD kTimeScale = 0x0090C2B0, kDt = 0x0090C29C;                                           // X_TdtIdiom
static const DWORD kRegCount = 0x00912B90, kRegArr = 0x00912B94;                                        // Init registry
static const DWORD VT_GPIG_H = 0x0070C31C, VT_FLY_H = 0x0070C0F4, VT_PHYS = 0x006FB1C4;
static const DWORD kSlotKill = 0x006F4B40, kOrigKill = 0x00443070;  // TR_Killzone vtable 0x6F4B2C slot 5
static const DWORD kSlotLoad = 0x006F4C04, kOrigLoad = 0x00441070;  // TR_LoadLevel vtable 0x6F4BEC slot 6
static const DWORD kPrePhysCall = 0x00458A73, kPrePhysFn = 0x0046FDE0;
// Noclip camera turn (2026-11-09): XControllerMode_GPig_Inactive vtable 0x718044 slot 3 = update 0x5B7BE0
// (its only reference); lock mask [0x912450] (every engine reader only tests != 0); camera turn input 0x5B04E0.
static const DWORD kSlotInactUpd = 0x00718050, kOrigInactUpd = 0x005B7BE0, kLockMask = 0x00912450;
static const WORD kPadUp = 0x0200, kPadDown = 0x0100, kPadBoost = 0x0040; // XInput RB / LB / left stick click

// Engine functions: thiscall through __fastcall with a dummy EDX; ret sizes verified in the memdump.
typedef void(__fastcall* ThisVoid_t)(void* p, void* edx);                                   // 0x4AE3F0, 0x4AD0F0: plain ret
typedef void*(__fastcall* QCtor_t)(void* q, void* edx);                                     // 0x4708F0 plain ret
typedef void(__fastcall* QInit_t)(void* q, void* edx, const float* pos, float minY, float maxY, DWORD a4, DWORD a5); // 0x63338E ret 0x14
typedef void(__fastcall* QRun_t)(void* env, void* edx, void* q, DWORD a, DWORD b);           // 0x4725B0 ret 0xC
typedef WORD*(__fastcall* GetZone_t)(void* env, void* edx, WORD* out, const float* pos);     // 0x60BCC2 ret 8
typedef bool(__fastcall* ZoneActive_t)(void* env, void* edx, DWORD zone);                   // 0x60D0EC ret 4 (WORD)
typedef DWORD(__fastcall* CamH_t)(void* owner, void* edx);                                  // 0x515BA0 plain ret
typedef void(__fastcall* SetOrbit_t)(void* hc, void* edx, float yaw);                       // 0x52ADE0 ret 4
typedef void(__fastcall* Snap_t)(void* hc, void* edx, DWORD on);                            // 0x52AF00 ret 4 (byte)
typedef float(__fastcall* CamYaw_t)(void* hc, void* edx);                                   // 0x52ACC0 -> ST0
typedef void(__cdecl* Recall_t)(void);                                                      // 0x540FF0: no args, no ecx
typedef bool(__fastcall* Vol_t)(void* t, void* edx, const float* pos);                      // 0x41F4B0 ret 4 -> al
typedef void(__fastcall* Lock_t)(void* app, void* edx, DWORD on, DWORD mask);               // 0x4582B0 ret 8 (byte on)
typedef float(__fastcall* Axis_t)(void* pad, void* edx, DWORD idx, DWORD axis, DWORD mask); // 0x48AFA0 ret 0xC -> ST0
typedef void(__fastcall* Block_t)(void* comp, void* edx, float secs);                       // 0x53EA70 ret 4 (raise-only)
typedef int(__fastcall* TrigVt_t)(DWORD t, DWORD edx);                                      // trigger vt5 / vt6: plain ret
static const ThisVoid_t GameResetHistory = (ThisVoid_t)0x004AE3F0;
static const ThisVoid_t GameZeroVelocity = (ThisVoid_t)0x004AD0F0;
static const QCtor_t GameFloorQCtor = (QCtor_t)0x004708F0;
static const QInit_t GameFloorQInit = (QInit_t)0x0063338E;
static const QRun_t GameFloorQuery = (QRun_t)0x004725B0;
static const GetZone_t GameGetZoneWord = (GetZone_t)0x0060BCC2;
static const ZoneActive_t GameIsZoneActive = (ZoneActive_t)0x0060D0EC;
static const CamH_t GameCamHandler = (CamH_t)0x00515BA0;
static const SetOrbit_t GameSetOrbit = (SetOrbit_t)0x0052ADE0;
static const Snap_t GameSnapFrames = (Snap_t)0x0052AF00;
static const CamYaw_t GameCamYaw = (CamYaw_t)0x0052ACC0;
static const Recall_t GameMoochRecall = (Recall_t)0x00540FF0;
static const Vol_t GameTrigVolume = (Vol_t)0x0041F4B0;
static const Lock_t GameControlLock = (Lock_t)0x004582B0;
static const Axis_t GameGetAxis = (Axis_t)0x0048AFA0;
static const Block_t GameHealthBlock = (Block_t)0x0053EA70;
typedef void(__fastcall* EnvVoid_t)(void* env, void* edx);                                  // 0x46FDE0 plain ret (only caller 0x458A73)
static const EnvVoid_t GamePrePhys = (EnvVoid_t)0x0046FDE0;
typedef void(__fastcall* ModeUpd_t)(DWORD mode, DWORD edx);                                 // 0x5B7BE0 controller-mode update, plain ret
typedef void(__fastcall* CamInput_t)(void* ctrl, void* edx);                                // 0x5B04E0 thiscall(controller), plain ret
static const CamInput_t GameCamInput = (CamInput_t)0x005B04E0;

static float F(DWORD a) { return *(const volatile float*)a; }
static void WF(DWORD a, float v) { *(volatile float*)a = v; }
static WORD RW(DWORD a) { return *(const volatile WORD*)a; }
static ProxyConfig* C() { return ProxyCfg(); }
static const float kPi = 3.14159265f;
static float WrapPi(float a) {
    if (!(a == a) || a > 1.0e4f || a < -1.0e4f) return 0.0f;
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

// ============================================================================================
// State (main thread only: the UI, the Present hook and the TICK all run on the game's main thread)
// ============================================================================================
// v9.3b review fix: two epochs instead of one generation that treated every flow other than 3/4/6 as a lock reset.
// Engine facts (memdump): the control-lock count [0x912454] is zeroed only by 0x458300, called from level load 0x469FCC
// (Loading 2), PreLoading enter 0x5A9B25 (0xA), the unload helper 0x5A9780 (Loading 2 / Movie 7 / PostGame 0xB; Movie from
// gameplay always goes on to PreLoading, 0x5A9C83) and the death respawn exit 0x4E1740 -> 0x5467F0. Teleporting (5),
// WaitZone (8), CameraCutWaitZone (9, entered by the camera update 0x5314D7..0x531528 whenever the camera point's zone
// is not active), Pause (4) and Cutscene (6) keep it.
//   g_lockEpoch: ++ on a lock-resetting flow (2/7/0xA/0xB and the out-of-level flows 1/0x10/0x11/0x16/0x17), a map change
//                or the controlled Darwin starting to die (the respawn exit resets the count later). Noclip compares it.
//   g_gen:       undo / jump watch / pending requests: g_lockEpoch events plus a change of the controlled character.
static DWORD g_gen = 1;
static DWORD g_lockEpoch = 1;
static DWORD g_genMap = 0, g_genItem = 0;
static bool g_wasDying = false;
static bool FlowResetsLock(int flow) {
    switch (flow) {
    case 2: case 7: case 0xA: case 0xB:               // Loading, Movie, PreLoading, PostGame: 0x458300 reached
    case 1: case 0x10: case 0x11: case 0x16: case 0x17: // Boot, FrontEnd, LevelSelect, PreBoot, LoadHUD: no level
        return true;
    }
    // 3/4/5/6/8/9 keep the lock; unregistered or unknown ids (and -1 = no manager yet) are not reset sites either
    // (0x458300 has exactly the four callers above), and any way back into a level passes Loading / PreLoading.
    return false;
}

enum { MK_INFO = 0, MK_GOOD, MK_WARN, MK_BAD };
static char g_jmsg[200] = "", g_nmsg[200] = "";
static int g_jmsgKind = MK_INFO, g_nmsgKind = MK_INFO;

struct UndoEnt { DWORD map, item, gen; float pos[4]; float yaw; };
static UndoEnt g_undo[8];
static int g_undoN = 0;

enum { JK_NONE = 0, JK_TARGET, JK_FORCE, JK_UNDO };
struct JumpReq { int kind; DWORD t, tVt, sub, map; WORD idx; bool confirmed; DWORD when; char name[64]; DWORD rpcId; }; // v9.4 rpcId
static JumpReq g_jr;                                   // pending request (kind 0 = none), one at a time
// v1.5: the danger two-click uses the ONE app-wide armed slot (gpig_enemy_ui.cpp GPConfirmArm, keys GPKEY_JUMP*); the
// TICK still decides when it arms (after its danger scan). Undo is keyed to trigger 0 (not target-bound).
static DWORD g_forceT = 0, g_forceTick = 0;                          // "no safe floor" for this target: Force offered

// f9 = Present frames spent in CameraCutWaitZone (flow 9) after the jump: the TICK does not run there (0x5A79A0)
struct Watch { bool on; int ticks, f9; float dest[3]; DWORD item, gen; DWORD zone; bool zoneWait, warned, flying, f9Logged; };
static Watch g_watch;

enum { NC_OFF = 0, NC_ON, NC_EXIT, NC_LOST };
// lockEpoch = g_lockEpoch at enter; lostTick = when NC_LOST began (death: wait for the respawn, at most 20 s);
// edgeLog = last "edge of the level" message (rate limit)
struct Noclip { int state; DWORD lockEpoch, item, phys, map; float entry[4]; float entryYaw; bool lockHeld; int faults; DWORD waitLog, lostTick, edgeLog; };
static Noclip g_nc;
static int g_ncReq = 0;                // 1 = enter, 2 = leave (UI / hotkey -> TICK)
static DWORD g_ncReqTick = 0;
static DWORD g_ncReqRpc = 0;           // v9.4: MCP call serial of the pending noclip request (0 = UI / hotkey)
// v9.4: a pending request of the assistant that is dropped before it runs (death, load, fault) or is replaced by the
// user's own button / hotkey request is answered "not run", and its serial is cleared (review 2026-11-10: a stale
// g_ncReqRpc made ProcessNoclipReq skip the user's request, or report it as the assistant's result)
static void DropRpcRequests(bool jump, bool noclip, const char* why) {
    if (jump && g_jr.kind && g_jr.rpcId) { GPRpcOnReqDone(g_jr.rpcId, GPRD_DROPPED, 0, why); g_jr.rpcId = 0; }
    if (noclip && g_ncReqRpc) { GPRpcOnReqDone(g_ncReqRpc, GPRD_DROPPED, 0, why); g_ncReqRpc = 0; }
}
static volatile LONG g_ncBits = 0;     // the pre-physics hook re-asserts the bits while set
static bool g_prePhysOn = false;

static void SetMsg(char* buf, int* kind, int k, bool toast, const char* fmt, va_list ap) {
    _vsnprintf_s(buf, 200, _TRUNCATE, fmt, ap);
    *kind = k;
    if (k == MK_BAD || k == MK_GOOD || k == MK_WARN) GPLogNow("player: %s", buf); else GPLog("player: %s", buf);
    if (toast) GPToast(k == MK_BAD || k == MK_WARN ? GPTOAST_BAD : k == MK_GOOD ? GPTOAST_GOOD : GPTOAST_INFO, "%s", buf);
}
static void JMsg(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsg(g_jmsg, &g_jmsgKind, k, toast, fmt, ap); va_end(ap); }
static void NMsg(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsg(g_nmsg, &g_nmsgKind, k, toast, fmt, ap); va_end(ap); }

// ============================================================================================
// Player context + gates (shared by the UI and the TICK: same reads, same rules)
// ============================================================================================
// ctrlItem = the controlled character [0x912AA4]; item = the one read (the controlled one, or Darwin's noclip item);
// controlled = item is the controlled character (camera and Mooch steps of JumpApply only then)
struct PCtx {
    int flow; DWORD map; bool gfmIdle; DWORD wnd, item, ctrlItem, h, hVt, phys, hc, camMode, pad, lockCount, tasks;
    bool controlled, physOk, attached, rdv, death; WORD physBits, physLatch; float pos[4]; float yaw, hp;
};

static int ReadCtxSEH(PCtx* c, DWORD itemOverride = 0) { // 1 = player found, 0 = none, -1 = exception
    __try {
        memset(c, 0, sizeof(*c));
        c->flow = GameFlowId();
        c->map = Rd(kMapHash);
        c->gfmIdle = *(const volatile BYTE*)kGfmCut == 0 && Rd(kGfmTp) == 0 && Rd(kGfmB) == 0xFFFFFFFF && Rd(kGfmMovie) == 0xFFFFFFFF;
        c->wnd = Rd(kGameWnd);
        c->pad = Rd(kPad);
        c->lockCount = Rd(kLockCount);
        c->camMode = 0xFFFFFFFF;
        const DWORD camItem = Rd(kCamOwner + 0x18); // replica of 0x515BA0 (JT_CamHandler)
        c->hc = camItem ? Rd(camItem + 0x144) : 0;
        if (c->hc) { const DWORD mode = Rd(c->hc + 0x4B4); c->camMode = mode ? Rd(mode + 8) : 0xFFFFFFFF; } // 0x4B6FC0
        c->ctrlItem = Rd(kPlayer);
        const DWORD item = itemOverride ? itemOverride : c->ctrlItem;
        c->item = item;
        c->controlled = item != 0 && item == c->ctrlItem;
        if (!item) return 0;
        for (int k = 0; k < 4; k++) c->pos[k] = F(item + 0xE8 + 4 * k);
        c->yaw = F(item + 0xCC);
        c->attached = Rd(item + 0x170) != 0; // 0x46FE00: attached items skip physics
        c->h = Rd(item + 0x144);
        c->phys = Rd(item + 0x148);
        if (c->phys && Rd(c->phys) == VT_PHYS) { c->physOk = true; c->physBits = RW(c->phys + 8); c->physLatch = RW(c->phys + 0x0A); }
        if (c->h) {
            c->hVt = Rd(c->h);
            if (c->hVt == VT_GPIG_H) {
                c->tasks = Rd(c->h + 0x4EC);
                if (c->tasks) {
                    c->rdv = Rd(c->tasks + 4 * Rd(kIdxRdvTask)) != 0;
                    c->death = Rd(c->tasks + 4 * Rd(kIdxDeathTask)) != 0;
                }
                c->hp = F(c->h + 0x5A0 + 4);
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static const char* CamModeName(DWORD id) {
    static const char* const k[25] = {"ViewObject", "Initialise", "Third", "Cutscene", "Conversation", "Scan", "SecondPad",
                                      "Fly", NULL, "Climb", "ClimbRotate", "Jetpack", "ThirdShooter", "ThirdScan",
                                      "ThirdPassive", NULL, "ThirdStrafe", "Vacuum", "GrappleFly", "RDV", "Tracking", NULL,
                                      "Dash", "RDVInside", "VacuumAim"};
    if ((id & 0xFFFFFF00) != 0x44110000) return "?";
    const unsigned n = id & 0xFF;
    return (n < 25 && k[n]) ? k[n] : "?";
}
static bool CamModeOk(DWORD id) { return id == 0x44110002 || id == 0x4411000C || id == 0x4411000E || id == 0x44110010; }

enum { G_JUMP = 0, G_JUMP_FLYING, G_NOCLIP, G_MISSILE };
// NULL = allowed. buf: room for the camera-mode text. G_MISSILE (missiles on foot) stops after the HP test plus the control
// lock count: the RDV paint it replicates has no attach / grounded / physics-flag / camera-mode test.
static const char* GateWhy(const PCtx& c, int g, char* buf, size_t cap) {
    if (c.flow != 3) return "only while playing (game flow 3)";
    if (const char* r = GPRdvBlockWhy()) return r; // Drive RDV request / attach / leave in progress (gpig_rdv.cpp)
    if (!c.gfmIdle) return "a level change, teleport, cutscene or movie is pending";
    if (!c.wnd || !c.item) return "no controlled character";
    if (c.hVt == VT_FLY_H) return "playing as Mooch: Darwin only";
    if (c.hVt != VT_GPIG_H) return "the controlled character is not Darwin";
    if (!c.physOk) return "player physics (item+0x148) not found";
    if (c.attached && g != G_MISSILE) return "attached to something (carried or riding)";
    if (!c.tasks) return "player motor tasks not found";
    if (c.rdv) return "inside an RDV";
    if (c.death) return "dying";
    if (!(c.hp > 0.0f)) return "dead";
    if (g == G_MISSILE) return c.lockCount ? "the game holds the player controls (cutscene or script)" : NULL;
    if (g != G_JUMP_FLYING) {
        if (c.physBits & 3) return "busy: scanner, melee, wheel, climb, stairs or ledge (physics flags 0x3 set)";
        if (!(c.physLatch & 1)) return "in the air: land first (a jump from the air keeps the fall height: 30 m kills)";
    }
    if (!CamModeOk(c.camMode)) {
        _snprintf_s(buf, cap, _TRUNCATE, "camera is in %s mode: only in the normal third-person camera", CamModeName(c.camMode));
        return buf;
    }
    if (g == G_NOCLIP) {
        if (c.lockCount) return "the game holds the player controls (cutscene or script)";
        if (!c.pad) return "game pad object missing";
    }
    return NULL;
}

// ============================================================================================
// Targets
// ============================================================================================
struct TCtx { DWORD t; int type; WORD idx; DWORD item; bool body; float P[3]; float r2; };

static bool InLiveSet(DWORD t) { // caller holds an SEH frame
    if (GPFeatureOk(GF_LIVELIST)) return GPLiveListContains(t);
    const DWORD n = Rd(kRegCount), arr = Rd(kRegArr);
    if (!arr || n > 20000) return false;
    for (DWORD i = 0; i < n; i++) if (Rd(arr + 4 * i) == t) return true;
    return false;
}

static void TargetPos(DWORD t, DWORD* itemOut, float* P) { // caller holds an SEH frame
    const DWORD item = Rd(t + 0xE8);
    const bool body = item >= 0x10000 && Rd(item + 0x14C) == t;
    const DWORD src = body ? item + 0xE8 : t + 0xA4;
    *itemOut = body ? item : 0;
    for (int k = 0; k < 3; k++) P[k] = F(src + 4 * k);
}

static int ReadTargetSEH(const JumpReq& r, TCtx* o) { // 1 = live and matching, 0 = gone, -1 = exception
    __try {
        memset(o, 0, sizeof(*o));
        int ty = -1;
        if (!GPTrigValidEx(r.t, &ty)) return 0;
        if (Rd(r.t) != r.tVt || Rd(r.t + 0x104) != r.sub || RW(r.t + 0x134) != r.idx || Rd(kMapHash) != r.map) return 0;
        if (!InLiveSet(r.t)) return 0;
        o->t = r.t; o->type = ty; o->idx = r.idx;
        TargetPos(r.t, &o->item, o->P);
        o->body = o->item != 0;
        o->r2 = F(r.t + 0xF4);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// ---- Init registry [0x912B94] (danger scan). v1.5: the #idx search moved to the unified picker (gpig_core.cpp source #idx,
// the live list incl. every sub-map); the Player tab's #idx field + list are gone (Target tab: #idx, click the row, Jump to). ----
static int RegistrySEH(DWORD* n, DWORD* arr) {
    __try {
        *n = Rd(kRegCount);
        *arr = Rd(kRegArr);
        if (!*arr || *n > 20000 || !Readable((void*)*arr, *n * 4)) return 0;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ============================================================================================
// Engine queries (TICK only; caller holds an SEH frame)
// ============================================================================================
// Floor below (x, top, z) within depth: XItemEnv floor query (the respawn point's own probe, 0x545024).
static bool FloorProbe(float x, float top, float z, float depth, float* floorY) {
    alignas(16) BYTE q[0x180]; // engine object: 0x164 bytes (0x4725B0 local), no destructor
    memset(q, 0, sizeof(q));
    GameFloorQCtor(q, 0);
    const float pos[4] = {x, top, z, 1.0f};
    GameFloorQInit(q, 0, pos, top - depth, top, 0, 0x400);
    GameFloorQuery((void*)kEnv, 0, q, 1, 1);
    if (!(q[0x160] & 1)) return false;
    const float y = *(const float*)(q + 0x60);
    if (!(y == y) || y > top + 0.01f || y < top - depth - 0.01f) return false;
    *floorY = y;
    return true;
}

static DWORD ZoneOf(const float* pos4) { // 0xFFFF = outside every zone
    WORD w = 0xFFFF;
    GameGetZoneWord((void*)kEnv, 0, &w, pos4);
    return w;
}

// Danger scan of a landing spot: placed triggers whose volume holds the point (coarse sphere |p - t+0xC4|^2 < t+0xF4,
// then the engine's own volume test 0x41F4B0). Level 2 = two clicks, 1 = warning, 0 = note.
static int DangerLevel(int ty) {
    switch (ty) {
    case 13: case 23: return 2;                 // TR_LoadLevel (level exit), TR_Killzone
    case 20: case 105: case 2: case 3: return 1; // TR_Hurtzone, OB_LiquidHazard, OB_Cutscene, TR_Distance
    case 131: case 27: return 0;                // PL_CheckPoint, TR_SavePoint
    }
    return -1;
}
static const char* DangerWord(int ty) {
    switch (ty) {
    case 13: return "level exit"; case 23: return "killzone"; case 20: return "hurt zone"; case 105: return "liquid hazard";
    case 2: return "cutscene"; case 3: return "distance trigger"; case 131: return "checkpoint"; case 27: return "save point";
    }
    return "?";
}
// v9.5 misc: text = whole entries only ("TR_Killzone #12 (killzone), ... +N more"), at most kDangerTextMax characters. The longest
// user is the noclip exit line "Noclip off: back to where noclip started (the floor below is inside <text>)" = 69 + text, and
// its MCP "job" event keeps 150 characters (gpig_rpc.cpp EventsPresent): 69 + 80 = 149, so nothing is cut mid-word anywhere.
enum { kDangerTextMax = 80 };
struct DangerRes { int worst; int n; int ty[6]; WORD idx[6]; char text[160]; int total; }; // total = every hazard found (n / ty / idx keep the first 6)

static int DangerProbeSEH(DWORD t, const float* d4, int* ty, WORD* idx) {
    __try {
        if (!GPTrigValidEx(t, ty)) return -1;
        const int lv = DangerLevel(*ty);
        if (lv < 0 || (Rd(t + 0x10C) & 1)) return -1; // not a hazard type, or disabled
        const float dx = d4[0] - F(t + 0xC4), dy = d4[1] - F(t + 0xC8), dz = d4[2] - F(t + 0xCC);
        if (!(dx * dx + dy * dy + dz * dz < F(t + 0xF4))) return -1;
        if (!GameTrigVolume((void*)t, 0, d4)) return -1;
        *idx = RW(t + 0x134);
        return lv;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void DangerScan(const float* d4, DangerRes* r) {
    memset(r, 0, sizeof(*r));
    r->worst = -1;
    DWORD n = 0, arr = 0;
    if (!RegistrySEH(&n, &arr)) return;
    size_t len = 0;
    size_t endOff[16]; // end offset of each listed entry (a trailing entry is dropped again to make room for "+N more")
    int listed = 0;
    bool full = false;
    for (DWORD i = 0; i < n; i++) {
        int ty = -1;
        WORD idx = 0;
        const int lv = DangerProbeSEH(*(const volatile DWORD*)(arr + 4 * i), d4, &ty, &idx);
        if (lv < 0) continue;
        if (lv > r->worst) r->worst = lv;
        r->total++;
        if (r->n < 6) { r->ty[r->n] = ty; r->idx[r->n] = idx; r->n++; }
        if (full || listed >= 16) { full = true; continue; }
        char ent[64];
        const int w = _snprintf_s(ent, sizeof(ent), _TRUNCATE, "%s%s #%u (%s)", listed ? ", " : "", GPTrigTypeName(ty), (unsigned)idx,
                                  DangerWord(ty));
        if (w > 0 && len + (size_t)w <= (size_t)kDangerTextMax) {
            memcpy(r->text + len, ent, (size_t)w + 1);
            len += (size_t)w;
            endOff[listed++] = len;
        } else full = true;
    }
    if (r->total > listed) { // "+N more" (N = hazards not listed); drop trailing entries until the marker fits
        char more[16];
        int mw;
        for (;;) {
            mw = _snprintf_s(more, sizeof(more), _TRUNCATE, "%s+%d more", len ? " " : "", r->total - listed);
            if (len + (size_t)mw <= (size_t)kDangerTextMax || listed == 0) break;
            listed--;
            len = listed ? endOff[listed - 1] : 0;
        }
        if (mw > 0) { memcpy(r->text + len, more, (size_t)mw + 1); len += (size_t)mw; }
    }
    r->text[len < sizeof(r->text) ? len : sizeof(r->text) - 1] = 0;
}

// ============================================================================================
// JumpApply (recipe: shared helper; TICK, flow 3, gates re-checked this tick; caller holds an SEH frame)
// ============================================================================================
static void JumpApply(const PCtx& c, const float* dest, float yaw) {
    const DWORD item = c.item, h = c.h, phys = c.phys;
    yaw = WrapPi(yaw);
    WF(item + 0xCC, yaw);                                  // 1. rotation (Euler y), transform cache dirty
    *(volatile BYTE*)(item + 0x7E) = 0;
    WF(item + 0xE8, dest[0]); WF(item + 0xEC, dest[1]); WF(item + 0xF0, dest[2]); // keep +0xF4
    *(volatile BYTE*)(item + 0x7E) = 0;
    GameResetHistory((void*)phys, 0);                     // 2. previous pos/rot = current (no swept move from the old spot)
    GameZeroVelocity((void*)phys, 0);
    const DWORD mt = Rd(Rd(h + 0x4EC) + 4 * Rd(kIdxMoveTask)); // 3. Move task yaw (= 0x46BDAB)
    if (mt) WF(mt + 0x18, yaw);
    WORD zw = 0xFFFF;                                      // 4. zone word (WaitZone enter 0x5A7734 does the same)
    GameGetZoneWord((void*)kEnv, 0, &zw, (const float*)(item + 0xE8));
    *(volatile WORD*)(item + 0x154) = zw;
    if (!c.controlled) return; // noclip exit after the game switched to another character: no camera / Mooch / grace steps
    const DWORD hc = GameCamHandler((void*)kCamOwner, 0);  // 5. camera: orbit behind, pivot, snap (no vt[3])
    if (hc) {
        GameSetOrbit((void*)hc, 0, -yaw);
        for (int k = 0; k < 4; k++) WF(hc + 0x940 + 4 * k, F(item + 0xE8 + 4 * k));
        GameSnapFrames((void*)hc, 0, 1);
    }
    const DWORD m = Rd(kMooch);                            // 6. Mooch recall, only when TeleportTo would (0x46BE71)
    if (m && item == Rd(kDarwin)) {
        const DWORD mh = Rd(m + 0x144);
        if (mh && F(mh + 0x68C) == 0.0f) GameMoochRecall(); // positions Mooch from Darwin's new position
    }
    const float grace = C()->jumpGrace;                    // 7. optional raise-only damage-block timer
    if (grace > 0.0f) GameHealthBlock((void*)(h + 0x5A0), 0, grace);
}

// ============================================================================================
// Noclip slot stubs + pre-physics hook (installed only while noclip is on)
// ============================================================================================
static volatile LONG g_stubsOn = 0;

static int __fastcall Stub_KillzoneVt5(DWORD t, DWORD edx) {
    // recipe: no kill while on unless a countdown (bits 30/31 of t+0x18) already runs; also stops killzones for enemies
    if (g_stubsOn && C()->noclipBlockKillzones && !(*(const volatile DWORD*)(t + 0x18) & 0xC0000000)) return 3;
    return ((TrigVt_t)kOrigKill)(t, edx);
}
static int __fastcall Stub_LoadLevelWake(DWORD t, DWORD edx) {
    if (g_stubsOn && C()->noclipBlockExits) return 3; // stay asleep (message wakes still pass)
    return ((TrigVt_t)kOrigLoad)(t, edx);
}

struct SlotPatch { DWORD slot, orig; const char* sig; const char* fnSig; const char* what; bool on; };
static SlotPatch g_slots[2] = {
    {kSlotKill, kOrigKill, "D_KillzoneVt5", "NC_KillzoneUpd", "TR_Killzone vt5", false},
    {kSlotLoad, kOrigLoad, "D_LoadLevelVt6", "NC_LoadLevelWake", "TR_LoadLevel vt6", false},
};
static DWORD StubOf(int i) { return i == 0 ? (DWORD)&Stub_KillzoneVt5 : (DWORD)&Stub_LoadLevelWake; }

static bool SwapDword(DWORD addr, DWORD expect, DWORD val) { // only if the slot still holds `expect`
    DWORD old;
    if (!VirtualProtect((void*)addr, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    const LONG prev = InterlockedCompareExchange((volatile LONG*)addr, (LONG)val, (LONG)expect);
    VirtualProtect((void*)addr, 4, old, &old);
    return (DWORD)prev == expect;
}

static int InstallStubs() { // TICK; returns how many are in place
    int n = 0;
    for (int i = 0; i < 2; i++) {
        SlotPatch& s = g_slots[i];
        if (!s.on) {
            if (!GPSigOk(s.sig) || !GPSigOk(s.fnSig) || Rd(s.slot) != s.orig) {
                GPLogNow("noclip: %s slot 0x%08X = 0x%08X (expected 0x%08X): stub NOT installed", s.what, s.slot, Rd(s.slot), s.orig);
                continue;
            }
            s.on = SwapDword(s.slot, s.orig, StubOf(i));
            GPLog("noclip: %s stub %s", s.what, s.on ? "installed" : "FAILED");
        }
        if (s.on) n++;
    }
    InterlockedExchange(&g_stubsOn, n ? 1 : 0);
    return n;
}

static void RestoreStubs(bool quiet) {
    InterlockedExchange(&g_stubsOn, 0);
    for (int i = 0; i < 2; i++) {
        SlotPatch& s = g_slots[i];
        if (!s.on) continue;
        const bool ok = SwapDword(s.slot, StubOf(i), s.orig);
        s.on = false;
        if (!quiet) {
            if (ok) GPLog("noclip: %s restored (0x%08X)", s.what, s.orig);
            else GPLogNow("noclip: %s slot changed by someone else: left as it is", s.what);
        }
    }
}

static bool PatchCall(DWORD site, DWORD expectDest, DWORD newDest) {
    BYTE* p = (BYTE*)site;
    if (!Readable(p, 5) || p[0] != 0xE8) return false;
    if (site + 5 + *(const LONG*)(p + 1) != expectDest) return false;
    DWORD old;
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(p + 1), (LONG)(newDest - (site + 5)));
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

static void PrePhysAssertSEH() {
    __try {
        const DWORD item = Rd(kPlayer);
        if (item != g_nc.item || Rd(item + 0x148) != g_nc.phys || Rd(g_nc.phys) != VT_PHYS) return;
        *(volatile WORD*)(g_nc.phys + 8) |= 3;
        *(volatile WORD*)(g_nc.phys + 0x0A) |= 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// rel32 at 0x458A73 (UpdateGame, after the item updates, right before XItem vt11 -> phys update 0x4ADF40): engine paths
// that clear the bits mid-tick (conveyor 0x43CC3F, Stunned 0x4D4B7C, Frozen 0x4C18AD) cannot open a one-tick window.
static void __fastcall Hook_PrePhys(void* env, void* edx) {
    if (g_ncBits && GetCurrentThreadId() == g_mainTid) PrePhysAssertSEH();
    GamePrePhys(env, edx);
}

static void InstallPrePhys() { // TICK (inside the 0x458A3A call: 0x458A73 is not executing)
    if (g_prePhysOn) return;
    if (!GPSigOk("NC_PrePhysSite") || !BytesAt(0x00458A6E, "B9 A8 2A 91 00 E8 68 73 01 00")) {
        GPLog("noclip: pre-physics site 0x458A73 not as expected: TICK-only re-assert");
        return;
    }
    g_prePhysOn = PatchCall(kPrePhysCall, kPrePhysFn, (DWORD)&Hook_PrePhys);
    GPLog("noclip: pre-physics hook %s", g_prePhysOn ? "installed (0x458A73 -> Hook_PrePhys -> 0x46FDE0)" : "FAILED");
}

static void RestorePrePhys(bool quiet) {
    if (!g_prePhysOn) return;
    const bool ok = PatchCall(kPrePhysCall, (DWORD)&Hook_PrePhys, kPrePhysFn);
    g_prePhysOn = false;
    if (!quiet) GPLog("noclip: pre-physics hook %s", ok ? "removed" : "was changed by someone else: left as it is");
}

// --------------------------------------------------------------------------------------------
// Noclip camera turn (2026-11-09, static). Why the camera froze: the lock sends the GPig controller to
// Inactive (BaseActive 0x5B8BFA); Inactive's update 0x5B7BE0 calls only 0x5B0260 (follow target, pivot hc+0x940, left
// stick hc+0x900/+0x904) and then writes 0 to hc+0x91C / +0x920 (0x5B7C24..0x5B7C2F). Those two floats are the turn
// input that Third-family modes read in slot 34 0x521FF0 (x [0x915778] / [0x91577C], invert 0x52C770 with the saved
// flags [0x915855] / [0x915856]) and turn hc+0x8B4 / +0x8B8; Default fills them every tick through 0x5BCDB0 ->
// 0x5B04E0 (0x5BD370): KB/M = mouse delta x sensitivity [[0x912784]+0xD7C], clamped to +-100*s, x 0.01; pad =
// GetAxis(idx, 2 / 3, 2) with dead zones hc+0x9A8 / +0x9AC. The camera update 0x530F20 clears only +0x91C (0x53149F),
// so both floats must be written every tick (or zeroed: the stock update does it before we run).
// Fix: while noclip holds the lock, the Inactive vtable slot runs the stock update, then 0x5B04E0 on the same
// controller: the same producer, the same tick position as Default, so the item order of the camera does not matter.
// No 0x5B03B0 (camera buttons: re-centre / look; action 6 = Left Ctrl in keyboard scheme 2 0x48A4F0, Right Alt in
// scheme 1 0x48A3D4, and Left Ctrl is our default down key; the camera update clears the other button bytes itself).
// Known stock-like effects (review 2026-11-09): hc+0x9A0 (requested camera mode) is never cleared, so the mode chosen at
// entry (e.g. Shooter 0x0C / Strafe 0x10 when entered while aiming) stays for the flight; flow 9 re-runs the camera
// via vt[3] (0x5A79D4) and re-applies a non-zero +0x920 from the last fed tick (INFERRED, same as Default play); an
// unpaired script unlock + new script lock in one tick (count 1, mask -1) would let us feed under a script's lock (rare).
static bool g_camSlotOn = false;
static volatile LONG g_camFeed = 0;   // the hook feeds only while set (noclip on)
static DWORD g_camEdgeLog = 0;
static DWORD g_camFeeds = 0, g_camHeld = 0; // statistics for the log

// Turning must not carry the eye out of every zone: the camera update tests the zone word of the eye (0x5310EA ->
// 0x531131, stored in camItem+0x154) and switches to CameraCutWaitZone (9, 0x531528); flow 9 (0x5A79A0) re-runs only
// the camera and leaves when that zone is active, and IsZoneActive(0xFFFF) is always false (0x60D0EC) = forever.
// (0x60BCC2 gives 0xFFFF when the point's map has no zone data: 0x60BC62 picks the sub-map whose box holds the point,
// else sub-map 0; 0x403660 = null for a sub-map that is not loaded. Same test as the step guard StepOk.)
// Rotation keeps the eye on a sphere around the look-at point; sample a sphere around the pivot hc+0x940 (written by
// 0x5B0260 in this same Inactive update) and hold the turn when any sample gets 0xFFFF. Radius: the eye as it is now,
// or as far as it can swing back out when collision pulled it in (eye builder 0x52DB20: radius hc+0x8C8 x hc+0x8BC,
// 0x8BC eases toward the target hc+0x8CC; CamDist cave B multiplies it), plus the look-at offset |hc+0x4D0 - pivot|;
// x 1.25 + 0.1 (one tick of turn moves the eye far less). Caller holds the SEH frame.
// Review 2026-11-09: because of the sub-map-0 fallback and maps loading only at level load, 0xFFFF is probably almost
// unreachable inside a loaded level (INFERRED), so this guard is cheap insurance, not a proven flow-9 protection; the
// real hang condition (eye in a valid zone that never becomes active, 0x6107F9 -> 0x60FA4E) is UNKNOWN. GPPlayerFrame
// logs flow-9 waits during noclip (read only). Only eye-orbit modes are guarded (kCamGuardMask); far-eye modes such as
// Tracking 0x14 / ViewObject 0x00 just get the input (the turn does not move their eye around Darwin).
static bool CamTurnSafe(DWORD hc) {
    float pv[4], e[4], la[3];
    for (int k = 0; k < 4; k++) { pv[k] = F(hc + 0x940 + 4 * k); e[k] = F(hc + 0x4C0 + 4 * k); }
    for (int k = 0; k < 3; k++) la[k] = F(hc + 0x4D0 + 4 * k);
    for (int k = 0; k < 3; k++) if (!(pv[k] == pv[k]) || !(e[k] == e[k]) || !(la[k] == la[k])) return false;
    float dx = e[0] - pv[0], dy = e[1] - pv[1], dz = e[2] - pv[2];
    const float rEye = sqrtf(dx * dx + dy * dy + dz * dz);
    dx = la[0] - pv[0]; dy = la[1] - pv[1]; dz = la[2] - pv[2];
    const float off = sqrtf(dx * dx + dy * dy + dz * dz);
    ProxyCamDist cd;
    ProxyCamDistGet(&cd);
    const float m = cd.installed ? (cd.now > cd.target ? cd.now : cd.target) : 1.0f;
    const float rig = F(hc + 0x8C8), cur = F(hc + 0x8BC), tgt = F(hc + 0x8CC);
    const float rOut = rig * (cur > tgt ? cur : tgt) * m + off;
    float r = rEye > rOut ? rEye : rOut;
    if (!(r == r) || !(r >= 0.0f) || r > 50.0f) return false;
    r = r * 1.25f + 0.1f;
    static const float kDir[18][3] = {
        {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0.7071f, 0, 0.7071f}, {-0.7071f, 0, 0.7071f}, {0.7071f, 0, -0.7071f},
        {-0.7071f, 0, -0.7071f},                                                          // ring at the pivot height
        {0.6124f, 0.5f, 0.6124f}, {-0.6124f, 0.5f, 0.6124f}, {0.6124f, 0.5f, -0.6124f}, {-0.6124f, 0.5f, -0.6124f}, // +30 deg
        {0.6124f, -0.5f, 0.6124f}, {-0.6124f, -0.5f, 0.6124f}, {0.6124f, -0.5f, -0.6124f}, {-0.6124f, -0.5f, -0.6124f}, // -30
        {0, 1, 0}, {0, -1, 0}};                                                         // straight up / down
    for (int i = 0; i < 18; i++) {
        const float p[4] = {pv[0] + r * kDir[i][0], pv[1] + r * kDir[i][1], pv[2] + r * kDir[i][2], e[3]};
        if (ZoneOf(p) == 0xFFFF) return false;
    }
    return true;
}

static void CamZeroSEH(DWORD hc) {
    __try {
        WF(hc + 0x91C, 0.0f);
        WF(hc + 0x920, 0.0f);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Camera modes 0x441100nn whose eye orbits the pivot (bit n): Third 02, Climb 09, ClimbRotate 0A, Jetpack 0B,
// ThirdShooter 0C, ThirdScan 0D, ThirdPassive 0E, ThirdStrafe 10, Vacuum 11, GrappleFly 12, Dash 16, VacuumAim 18.
static const DWORD kCamGuardMask = 0x01477E04;
static bool CamGuarded(DWORD hc) {
    const DWORD mo = Rd(hc + 0x4B4);
    const DWORD id = mo ? Rd(mo + 8) : 0;
    if ((id & 0xFFFFFF00) != 0x44110000 || (id & 0xFF) > 31) return false;
    return ((kCamGuardMask >> (id & 0xFF)) & 1) != 0;
}

static void CamFeedSEH(DWORD mode) {
    volatile DWORD fed = 0; // camera handler whose turn input we produced this tick (zeroed again if anything raises)
    __try {
        if (g_nc.state != NC_ON || !g_nc.lockHeld) return;
        if (Rd(kLockMask) == 0 || Rd(kLockCount) != 1) return; // cutscene / CA_Highlight / script locks: stock behaviour
        if (GameFlowId() != 3 || g_gpBlock || g_gpTextInput) return; // g_gpBlock = menu open AND BlockInput (=0: turns, like Default)
        const DWORD ctrl = Rd(mode + 4);
        if (!ctrl) return;
        const DWORD h = Rd(ctrl + 0x18), item = Rd(kPlayer); // 0x5B7BE6..0x5B7BEE: [[mode+4]+0x18] -> 0x426600 = [h+4]
        if (!h || !item || item != g_nc.item || Rd(h + 4) != item || Rd(item + 0x144) != h || Rd(h) != VT_GPIG_H) return;
        if (!Rd(kPad)) return;
        const DWORD camItem = Rd(kCamOwner + 0x18);          // replica of 0x515BA0
        const DWORD hc = camItem ? Rd(camItem + 0x144) : 0;
        if (!hc || *(const volatile BYTE*)(hc + 0x1AB4)) return; // CA_Highlight owns the camera (0x42A1B3)
        fed = hc;                                             // before the call: a fault inside it may leave a half write
        GameCamInput((void*)ctrl, 0);                         // the game's producer: writes hc+0x91C / +0x920 (0 = no turn)
        if (F(hc + 0x91C) == 0.0f && F(hc + 0x920) == 0.0f) return; // no turn asked: no zone samples, no message
        if (CamGuarded(hc) && !CamTurnSafe(hc)) {             // back to the stock 0 (what 0x5B7C24 wrote before us)
            WF(hc + 0x91C, 0.0f);
            WF(hc + 0x920, 0.0f);
            g_camHeld++;
            if (GetTickCount() - g_camEdgeLog > 3000) {       // MK_INFO = buffered GPLog: no file flush inside the item loop
                g_camEdgeLog = GetTickCount();
                NMsg(MK_INFO, false, "Noclip: camera turn held (the camera would reach an unloaded area; move back in to turn)");
            }
            return;
        }
        g_camFeeds++;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (fed) CamZeroSEH(fed);
    }
}

static void __fastcall Hook_InactiveUpd(DWORD mode, DWORD edx) {
    ((ModeUpd_t)kOrigInactUpd)(mode, edx);                    // stock: Default when unlocked, 0x5B0260, turn input = 0
    if (g_camFeed && GetCurrentThreadId() == g_mainTid) CamFeedSEH(mode);
}

static void InstallCamFeed() { // TICK (the item updates, and so 0x5B7BE0, are not running)
    if (!g_camSlotOn) {
        if (!GPSigOk("D_GPigInactiveVt3") || !GPSigOk("NC_InactiveUpd") || !GPSigOk("NC_InactiveCamZero") ||
            !GPSigOk("NC_CamInput") || !GPSigOk("NC_CamInputMouse") || !GPSigOk("NC_CamInputMouseSt") ||
            !GPSigOk("NC_CamInputPad") || Rd(kSlotInactUpd) != kOrigInactUpd) {
            GPLog("noclip: camera turn hook NOT installed (signatures / slot 0x%08X = 0x%08X): the camera stays still",
                  kSlotInactUpd, Rd(kSlotInactUpd));
            return;
        }
        g_camSlotOn = SwapDword(kSlotInactUpd, kOrigInactUpd, (DWORD)&Hook_InactiveUpd);
        GPLog("noclip: camera turn hook %s", g_camSlotOn ? "installed (Inactive vt 0x718050 -> stock + 0x5B04E0)" : "FAILED");
    }
    g_camFeeds = g_camHeld = 0;
    InterlockedExchange(&g_camFeed, g_camSlotOn ? 1 : 0);
}

static void RestoreCamFeed(bool quiet) {
    InterlockedExchange(&g_camFeed, 0);
    if (!g_camSlotOn) return;
    const bool ok = SwapDword(kSlotInactUpd, (DWORD)&Hook_InactiveUpd, kOrigInactUpd);
    g_camSlotOn = false;
    if (!quiet) GPLog("noclip: camera turn hook %s (%u fed ticks, %u held)", ok ? "removed" :
                      "slot changed by someone else: left as it is", g_camFeeds, g_camHeld);
}

static void RestoreAll(bool quiet) {
    InterlockedExchange(&g_ncBits, 0);
    RestoreStubs(quiet);
    RestorePrePhys(quiet);
    RestoreCamFeed(quiet);
}

// ============================================================================================
// Jump planning + request processing (TICK)
// ============================================================================================
struct Plan { bool ok, needForce; float dest[4]; float yaw; float R; char why[160]; };

static bool IsTRorPL(int ty) {
    const char* n = GPTrigTypeName(ty);
    return (n[0] == 'T' && n[1] == 'R' && n[2] == '_') || (n[0] == 'P' && n[1] == 'L' && n[2] == '_');
}

static void PlanTarget(const PCtx& c, const TCtx& tg, bool flying, bool force, Plan* p) {
    memset(p, 0, sizeof(*p));
    p->dest[3] = c.pos[3];
    p->yaw = c.yaw;
    if (flying || force) { // noclip: straight above the target; Force: P + (0,1,0) (no floor found)
        p->dest[0] = tg.P[0]; p->dest[1] = tg.P[1] + (flying ? 1.5f : 1.0f); p->dest[2] = tg.P[2];
        if (ZoneOf(p->dest) == 0xFFFF) { strcpy_s(p->why, sizeof(p->why), "the spot above the target is outside every zone"); return; }
        p->ok = true;
        return;
    }
    // ring radius: hazards land outside their coarse sphere, non-solid TR_/PL_ on the spot, bodies on a ring
    float R = 0.0f;
    const int ty = tg.type;
    if (ty == 13 || ty == 23 || ty == 20 || ty == 105) R = sqrtf(tg.r2 > 0.0f ? tg.r2 : 0.0f) + 1.0f;
    else if (!IsTRorPL(ty) && tg.body) R = C()->jumpRingRadius;
    p->R = R;
    const float top = tg.P[1] + 1.0f, depth = C()->jumpProbeDepth, maxStep = C()->jumpMaxStep;
    float pFloor = 0.0f;
    const bool pHit = FloorProbe(tg.P[0], top, tg.P[2], depth, &pFloor);
    // k0 = from the target toward the player (xz), then +-45, +-90, +-135, 180 degrees
    float dx = c.pos[0] - tg.P[0], dz = c.pos[2] - tg.P[2];
    float l = sqrtf(dx * dx + dz * dz);
    if (l < 0.001f) { dx = 0.0f; dz = 1.0f; l = 1.0f; }
    dx /= l; dz /= l;
    static const float kOrder[8] = {0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f};
    const int nCand = R > 0.0f ? 8 : 1;
    int misses = 0, steps = 0, zones = 0;
    for (int k = 0; k < nCand; k++) {
        const float a = kOrder[k] * (kPi / 180.0f), ca = cosf(a), sa = sinf(a);
        const float ux = dx * ca - dz * sa, uz = dx * sa + dz * ca;
        const float x = tg.P[0] + R * ux, z = tg.P[2] + R * uz;
        float fy;
        if (!FloorProbe(x, top, z, depth, &fy)) { misses++; continue; }
        if (pHit && fabsf(fy - pFloor) > maxStep) { steps++; continue; }
        const float d4[4] = {x, fy + 0.05f, z, c.pos[3]};
        if (ZoneOf(d4) == 0xFFFF) { zones++; continue; }
        memcpy(p->dest, d4, sizeof(d4));
        const float fx = tg.P[0] - x, fz = tg.P[2] - z;
        if (fx * fx + fz * fz > 0.0001f) p->yaw = atan2f(fx, fz); // face the target
        p->ok = true;
        return;
    }
    p->needForce = true;
    _snprintf_s(p->why, sizeof(p->why), _TRUNCATE, "no safe floor next to it (%d spots: %d without floor within %.1f m, %d with a step > %.1f m, "
                "%d outside every zone)", nCand, misses, depth, steps, maxStep, zones);
}

static int JumpKey(int kind) { return kind == JK_UNDO ? GPKEY_JUMP_UNDO : kind == JK_FORCE ? GPKEY_JUMP_FORCE : GPKEY_JUMP; }
static bool Armed(int kind, DWORD t) { return GPConfirmArmedOp(kind == JK_UNDO ? 0 : t) == JumpKey(kind); }
static void DisarmJump() { GPConfirmDisarm(GPKEY_JUMP); GPConfirmDisarm(GPKEY_JUMP_UNDO); } // Force is a plain two-click

static void PushUndo(const PCtx& c) {
    if (g_undoN == 8) { memmove(&g_undo[0], &g_undo[1], sizeof(UndoEnt) * 7); g_undoN = 7; }
    UndoEnt& u = g_undo[g_undoN++];
    u.map = c.map; u.item = c.item; u.gen = g_gen; memcpy(u.pos, c.pos, sizeof(u.pos)); u.yaw = c.yaw;
}

// v1.6 fix (review 2026-11-10): a player request reports HOW it ended (the MCP result). The old wrapper inferred it from
// "did g_jmsg change": a repeated danger arm (same target, same spot = the same text as the user's earlier click or the
// assistant's earlier unconfirmed call) was answered "done" while nothing jumped and the button stood armed.
enum { PO_RAN = 0, PO_ARMED, PO_REFUSED, PO_EXPIRED };
static int PoCode(int po) { return po == PO_ARMED ? -32002 : po == PO_REFUSED ? -32006 : 0; } // confirm_required / refused
static int ProcessJumpReq(const JumpReq& r); // v9.4: the request itself; ProcessJump adds the MCP claim + report
static void ProcessJump() {
    if (!g_jr.kind) return;
    const JumpReq r = g_jr;
    g_jr.kind = JK_NONE;
    if (r.rpcId && !GPRpcClaim(r.rpcId)) { GPLog("player: [MCP] #%u jump skipped: the call was cancelled or timed out", r.rpcId); return; }
    const int po = ProcessJumpReq(r);
    if (r.rpcId) { // danger at the landing spot = the button's "Really?" (PO_ARMED) = confirm_required for the assistant
        if (po == PO_EXPIRED) GPRpcOnReqDone(r.rpcId, GPRD_EXPIRED, 0, g_jmsg);
        else GPRpcOnReqDone(r.rpcId, GPRD_RAN, PoCode(po), g_jmsg);
    }
}
static int ProcessJumpReq(const JumpReq& r) { // PO_*: every path sets g_jmsg first
    if (GetTickCount() - r.when > 3000) { JMsg(MK_BAD, true, "Jump expired: not back in gameplay within 3 s"); return PO_EXPIRED; }
    if (!GPFeatureOk(GF_JUMPTO)) { JMsg(MK_BAD, true, "Jump refused: %s", GPFeatureWhy(GF_JUMPTO)); return PO_REFUSED; }
    if (g_nc.state == NC_EXIT || g_nc.state == NC_LOST) { JMsg(MK_BAD, true, "Jump refused: noclip is ending, jump after it"); return PO_REFUSED; }
    const bool flying = g_nc.state == NC_ON;
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    char gb[96];
    const char* why = rc < 0 ? "player unreadable" : rc == 0 ? "no controlled character" : GateWhy(c, flying ? G_JUMP_FLYING : G_JUMP, gb, sizeof(gb));
    if (why) { JMsg(MK_BAD, true, "Jump refused: %s", why); return PO_REFUSED; }
    Plan p;
    memset(&p, 0, sizeof(p));
    char what[96];
    if (r.kind == JK_UNDO) {
        if (!g_undoN) { JMsg(MK_BAD, true, "Undo jump: nothing to undo"); return PO_REFUSED; }
        const UndoEnt& u = g_undo[g_undoN - 1];
        if (u.map != c.map || u.item != c.item || u.gen != g_gen) {
            g_undoN = 0;
            JMsg(MK_BAD, true, "Undo jump refused: the level, the character or the game state changed since (death, load)");
            return PO_REFUSED;
        }
        memcpy(p.dest, u.pos, sizeof(p.dest));
        p.yaw = u.yaw;
        if (ZoneOf(p.dest) == 0xFFFF) { JMsg(MK_BAD, true, "Undo jump refused: the old spot is outside every zone now"); return PO_REFUSED; }
        p.ok = true;
        strcpy_s(what, sizeof(what), "back to the previous spot");
    } else {
        TCtx tg;
        const int tr = ReadTargetSEH(r, &tg);
        if (tr != 1) { JMsg(MK_BAD, true, "Jump refused: %s is %s", r.name, tr < 0 ? "unreadable" : "gone (unloaded, dead or freed)"); return PO_REFUSED; }
        if (tg.item && tg.item == c.item) { JMsg(MK_BAD, true, "Jump refused: that target is the player"); return PO_REFUSED; }
        PlanTarget(c, tg, flying, r.kind == JK_FORCE, &p);
        if (!p.ok) {
            if (p.needForce) { g_forceT = r.t; g_forceTick = GetTickCount(); }
            JMsg(MK_BAD, true, "Jump to %s refused: %s%s", r.name, p.why, p.needForce ? " (Force: two clicks)" : "");
            return PO_REFUSED;
        }
        _snprintf_s(what, sizeof(what), _TRUNCATE, "to %s%s", r.name, r.kind == JK_FORCE ? " (forced, 1 m above it)" : flying ? " (above it, noclip)" : "");
    }
    DangerRes dr;
    DangerScan(p.dest, &dr);
    if (dr.worst == 2 && C()->jumpConfirmDanger && !r.confirmed) {
        GPConfirmArm(JumpKey(r.kind), r.kind == JK_UNDO ? 0 : r.t); // the button turns into "Really?" (3 s)
        JMsg(MK_WARN, true, "Landing spot is inside %s: click again within 3 s to jump anyway", dr.text);
        return PO_ARMED;
    }
    DisarmJump();
    if (r.kind == JK_UNDO) g_undoN--;
    else PushUndo(c);
    JumpApply(c, p.dest, p.yaw);
    memset(&g_watch, 0, sizeof(g_watch));
    g_watch.on = true; g_watch.item = c.item; g_watch.gen = g_gen; g_watch.flying = flying;
    memcpy(g_watch.dest, p.dest, sizeof(g_watch.dest));
    g_watch.zone = RW(c.item + 0x154);
    g_watch.zoneWait = g_watch.zone != 0xFFFF && !GameIsZoneActive((void*)kEnv, 0, g_watch.zone);
    if (dr.worst >= 0) JMsg(dr.worst >= 1 ? MK_WARN : MK_GOOD, true, "Jumped %s; at the landing spot: %s", what, dr.text);
    else JMsg(MK_GOOD, true, "Jumped %s", what);
    GPLog("jump: dest (%.2f, %.2f, %.2f) yaw %.1f deg ring %.2f, undo depth %d, zone 0x%04X%s", p.dest[0], p.dest[1], p.dest[2],
          p.yaw * 57.29578f, p.R, g_undoN, g_watch.zone, g_watch.zoneWait ? " (loading)" : "");
    return PO_RAN;
}

static void WatchTick(const PCtx& c) {
    if (!g_watch.on) return;
    if (c.item != g_watch.item || g_gen != g_watch.gen) { g_watch.on = false; return; }
    g_watch.ticks++;
    if (g_watch.f9 && !g_watch.f9Logged) { // the camera update waited in CameraCutWaitZone (9) before this tick
        g_watch.f9Logged = true;
        GPLog("jump: the game waited %d frames for the camera's zone to load (flow 9) before the first tick after the jump", g_watch.f9);
    }
    if (g_watch.ticks <= 3 && !g_watch.warned) {
        const float dx = c.pos[0] - g_watch.dest[0], dy = c.pos[1] - g_watch.dest[1], dz = c.pos[2] - g_watch.dest[2];
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d > 2.0f) { g_watch.warned = true; JMsg(MK_WARN, true, "Moved %.1f m away from the landing spot right after the jump: Undo is available", d); }
        else if (g_watch.ticks == 3 && !g_watch.flying && !(c.physLatch & 1)) {
            g_watch.warned = true;
            JMsg(MK_WARN, true, "Not standing on ground after the jump: Undo is available");
        }
    }
    if (g_watch.zoneWait) {
        if (GameIsZoneActive((void*)kEnv, 0, g_watch.zone)) {
            g_watch.zoneWait = false;
            GPLog("jump: landing zone 0x%04X active after %d ticks (+%d frames in flow 9)", g_watch.zone, g_watch.ticks, g_watch.f9);
        } else if (g_watch.ticks > 1200) {
            g_watch.zoneWait = false;
            GPLogNow("jump: landing zone 0x%04X still not active after 1200 ticks", g_watch.zone);
        }
    }
    if (g_watch.ticks > 3 && !g_watch.zoneWait) g_watch.on = false;
}

// ============================================================================================
// Section warp (v1.5 / proxy v9.3c, Level tab; GF_SECWARP, sigs SW_*; every site below re-read)
// ============================================================================================
// The list = every PL_StartPoint of the current map from the live env list (entrance = d0; no d0 = entrance 0, the dev-hub
// start), plus the dev-hub alcoves: same-sub-map TR_LoadLevel within 6 m of an entrance-0 start, 3 or more of them (the rule
// of the dev hubs: 18 of 27 campaign maps). The warp is the engine's own in-map teleport, in the TICK (flow 3, GFM idle):
//   * TR_LoadLevel vt[7] 0x444930: base handler 0x421670 (+0x118 = msg; forwards to a gamescript if trig_flags bit26;
//     state |= 0x10), then low16 0x10 -> DoLoad 0x4428B0 at once; its result 1 makes SendMessage sleep the alcove (0x46D699).
//   * DoLoad before its branch: d3 bit10 (0x400) costs a life (lives - 1, the alcove disables itself; at 0 lives the 0x4772B0
//     restore path); a sound pair on the current leveld row +0x2C (0xFFFFFFFF in all 128 msc_leveld rows: no effect, INFERRED);
//     wnd+0x6A8 = map file of the alcove's sub-map (no reader found in XGameWnd); 0x458260 records 0x9125EC/F0 only for the
//     m_06 / RDV special files. d3 bit4 / bit6 force a reload ([0x8FC8C4] = -1, load branch); bit2 forces the same-map
//     branch; else same map iff 0x440710(d1) == file of [[[0x60CDF4(env, sub-map)]+0x1C]+0x24]+4. Then bit3 = sound banks of
//     d1 (0x467600), bit5 = health refill (0x53EFD0).
//   * Load branch (never taken here): inventory snapshot store 0x49D080, bit7 lives = max + checkpoint commit 0x4774F0,
//     RequestLevel 0x467050 (sets wnd+0x69C).
//   * Same-map tail 0x442C86: [0x9159D0] = 0x43ECF0(-1, d2) = the FIRST family-0x1E000003 trigger (start or checkpoint)
//     with d0 == d2 in env-list pre-order (= GPWalkLiveTriggers order), re-enabled if it was disabled.
//   * GFM 0x5A9395: [0x9159D0] -> Teleporting (5) -> TeleportTo 0x46BC30 (only caller 0x5A9BC2) -> WaitZone (8) -> 3.
//     TeleportTo (GPig) ALWAYS calls SetRespawnPoint 0x544F90(start, !(d1 bit2), commit 0): the respawn point moves to the
//     start (commit 0 = no checkpoint save, 0x545104); then Move task yaw, camera orbit + pivot + snap, Mooch recall, RDV /
//     buddies, and the start's onteleporting proc 0x112 if it has a gamescript.
// Path per row: "alcove" = send 0x41080010 to a SAFE alcove (same map by the engine's own test, d3 & 0x450 == 0, enabled,
// no gamescript, and the engine's entrance search picks this very start) through GPObjSendNow (the Messages send path);
// "start" = the same [0x9159D0] write as the DoLoad tail (and the death respawn 0x4E1656) for every other row.
// Never calls TeleportTo 0x46BC30, OnCommand 0x46B120 or SetRespawnPoint 0x544F90. Undo jump (Target tab) gets an entry first.
// A start inside a level exit / killzone volume (exact DangerScan) needs one more click, as Jump to does (JumpConfirmDanger).
enum { SW_MAXROW = 96, SW_MAXLL = 192, SW_MAXPL = 256, SW_MAXOTHER = 12, SW_MAXHZ = 160 };
enum { SWA_OK = 0, SWA_LIFE, SWA_RELOAD, SWA_OTHERMAP, SWA_DISABLED, SWA_SCRIPT, SWA_PICK };
static const int kTyLoadLevel = 13, kTyStartPoint = 44;                  // gpig_trigtypes.h (checked by name in SwScan)
static const DWORD kFamPL = 0x1E000003, kMsgDoLoad = 0x41080010, kWndReqLevel = 0x69C; // wnd+0x69C: RequestLevel 0x46707A
static const float kHubR2 = 36.0f;                                        // 6 m around the entrance-0 start
static const int kHubMin = 3;

struct SwRow {
    DWORD t, tVt, sub, entr; WORD idx, pickIdx; BYTE slot; bool disabled, script, hub, pick; int dup; float pos[3];
    DWORD al, alVt, alSub, alD3; WORD alIdx; int alWhy, alN; // al = a hub alcove targeting this entrance (0 = none)
    int hzN; int hzTy[3]; WORD hzIdx[3];                      // coarse spheres holding the start (DangerLevel types)
};
struct SwOther { WORD idx, entr; DWORD map; bool noStart; };     // hub alcoves this list cannot offer (info line)
struct SwList {
    DWORD map, built; int n, nHub, nAlc, nOther; bool trunc; WORD hubIdx; int hubAlc; float hubPos[3]; char why[96];
    SwRow r[SW_MAXROW]; SwOther o[SW_MAXOTHER];
};
struct SwLL { DWORD t, d1v, d2, d3, gf, file; WORD idx; BYTE slot; bool fileOk, script; float pos[3]; };
struct SwHz { int ty; WORD idx; float c[3], r2; }; // enabled DangerLevel-type trigger: coarse sphere (t+0xC4, t+0xF4)
struct SwWalk {
    int nPL, nLL, nRow, nHz; bool trunc; DWORD plT[SW_MAXPL], plD0[SW_MAXPL]; SwLL ll[SW_MAXLL]; SwHz hz[SW_MAXHZ]; SwRow* rows;
};
static SwWalk s_sww; // scratch (main thread: the Level tab and the TICK never interleave)

// 0x440710 (SW_TrigTargetMap): a TR_LoadLevel's d1 when it is a map file hash, else 0
static DWORD SwTargetMap(DWORD d1) { return ((d1 & 0xFF000000u) == 0x01000000u && (d1 & 0xFFFFu)) ? d1 : 0; }
// map file of a sub-map slot (0x60CDF4 SW_MapSlotLookup + DoLoad's +0x1C / +0x24 / +4 chain). Caller holds an SEH frame.
static bool SwMapFileOfSlot(BYTE slotByte, DWORD* file) {
    const int s = (int)(signed char)slotByte;
    DWORD e;
    if (s > 0) e = Rd(Rd(kEnv + 0x14) + (DWORD)s * 16u + 0x0C);
    else { const DWORD p = Rd(kEnv + 0x28); e = p ? Rd(p) : 0; }
    const DWORD m = e ? Rd(e + 0x1C) : 0;
    const DWORD obj = m ? Rd(m + 0x24) : 0;
    if (!obj) return false; // DoLoad takes the load branch here
    *file = Rd(obj + 4);
    return true;
}
static bool SwHasScript(DWORD t) { return Rd(t + 0x98) != 0 && ((Rd(t + 0x108) >> 26) & 1) != 0; } // 0x4216A3 / 0x46BFA2

static bool SwVisit(DWORD t, void* ctx) { // GPWalkLiveTriggers visitor; caller holds an SEH frame
    SwWalk* w = (SwWalk*)ctx;
    if (t < 0x10000 || (t & 3)) return true;
    if (Rd(t + 0x100) == kFamPL) { // raw, as the engine's entrance search 0x43E980 sees them (no dead / type test)
        if (w->nPL < SW_MAXPL) { w->plT[w->nPL] = t; w->plD0[w->nPL] = Rd(t + 0x0C); w->nPL++; }
        else w->trunc = true;
    }
    int ty = -1;
    if (!GPTrigValidEx(t, &ty)) return true;
    if (DangerLevel(ty) >= 0 && !(Rd(t + 0x10C) & 1) && w->nHz < SW_MAXHZ) { // read-only coarse test for the list's "!" note
        SwHz& z = w->hz[w->nHz++];
        z.ty = ty; z.idx = RW(t + 0x134); z.r2 = F(t + 0xF4);
        for (int k = 0; k < 3; k++) z.c[k] = F(t + 0xC4 + 4 * k);
    }
    if (ty == kTyStartPoint) {
        if (w->nRow >= SW_MAXROW) { w->trunc = true; return true; }
        SwRow& r = w->rows[w->nRow++];
        memset(&r, 0, sizeof(r));
        r.t = t; r.tVt = Rd(t); r.sub = Rd(t + 0x104); r.idx = RW(t + 0x134); r.slot = (BYTE)(RW(t + 0xE4) >> 8);
        r.entr = Rd(t + 0x0C);
        for (int k = 0; k < 3; k++) r.pos[k] = F(t + 0xA4 + 4 * k);
        r.disabled = (Rd(t + 0x10C) & 1) != 0;
        r.script = SwHasScript(t);
    } else if (ty == kTyLoadLevel) {
        if (w->nLL >= SW_MAXLL) { w->trunc = true; return true; }
        SwLL& l = w->ll[w->nLL++];
        memset(&l, 0, sizeof(l));
        l.t = t; l.idx = RW(t + 0x134); l.slot = (BYTE)(RW(t + 0xE4) >> 8);
        for (int k = 0; k < 3; k++) l.pos[k] = F(t + 0xA4 + 4 * k);
        l.d1v = SwTargetMap(Rd(t + 0x10)); l.d2 = Rd(t + 0x14); l.d3 = Rd(t + 0x18); l.gf = Rd(t + 0x10C);
        l.script = SwHasScript(t);
        l.fileOk = SwMapFileOfSlot(l.slot, &l.file);
    }
    return true;
}

static int SwAlcoveWhy(const SwLL& l, bool pick) {
    if (l.d3 & 0x400) return SWA_LIFE;
    if (l.d3 & 0x50) return SWA_RELOAD;
    if (!(l.d3 & 4) && !(l.fileOk && l.d1v && l.d1v == l.file)) return SWA_OTHERMAP;
    if (l.gf & 1) return SWA_DISABLED;
    if (l.script) return SWA_SCRIPT;
    if (!pick) return SWA_PICK;
    return SWA_OK;
}

static void SwAddOther(SwList* L, const SwLL& l, bool noStart) {
    for (int i = 0; i < L->nOther; i++) if (L->o[i].idx == l.idx && L->o[i].entr == (WORD)l.d2) return;
    if (L->nOther >= SW_MAXOTHER) return; // info line only
    SwOther& o = L->o[L->nOther++];
    o.idx = l.idx; o.entr = (WORD)l.d2; o.map = l.d1v; o.noStart = noStart;
}

// One live walk + the hub / alcove / engine-pick derivation. Caller holds an SEH frame. false = L->why.
static bool SwScan(SwList* L) {
    memset(L, 0, sizeof(*L));
    L->map = Rd(kMapHash);
    if (strcmp(GPTrigTypeName(kTyStartPoint), "PL_StartPoint") != 0 || strcmp(GPTrigTypeName(kTyLoadLevel), "TR_LoadLevel") != 0) {
        strcpy_s(L->why, sizeof(L->why), "trigger type table mismatch (PL_StartPoint / TR_LoadLevel)");
        return false;
    }
    SwWalk* w = &s_sww;
    w->nPL = w->nLL = w->nRow = w->nHz = 0;
    w->trunc = false;
    w->rows = L->r;
    GPWalkLiveTriggers(SwVisit, w);
    L->n = w->nRow;
    L->trunc = w->trunc;
    for (int i = 0; i < L->n; i++) { // the engine's pick for this entrance (first match in pre-order) + duplicates
        SwRow& r = L->r[i];
        DWORD first = 0;
        int cnt = 0;
        for (int k = 0; k < w->nPL; k++) if (w->plD0[k] == r.entr) { if (!first) first = w->plT[k]; cnt++; }
        r.pick = !w->trunc && first == r.t;
        r.pickIdx = first ? RW(first + 0x134) : 0;
        r.dup = cnt > 1 ? cnt - 1 : 0;
        for (int k = 0; k < w->nHz; k++) { // the TICK repeats it exactly (DangerScan: sphere + volume test 0x41F4B0)
            const SwHz& z = w->hz[k];
            const float dx = r.pos[0] - z.c[0], dy = r.pos[1] - z.c[1], dz = r.pos[2] - z.c[2];
            if (!(dx * dx + dy * dy + dz * dz < z.r2)) continue;
            if (r.hzN < 3) { r.hzTy[r.hzN] = z.ty; r.hzIdx[r.hzN] = z.idx; }
            r.hzN++;
        }
    }
    for (int h = 0; h < L->n; h++) { // dev hubs
        SwRow& hr = L->r[h];
        if (hr.entr != 0) continue;
        int nearK[SW_MAXLL], nn = 0;
        for (int k = 0; k < w->nLL; k++) {
            const SwLL& l = w->ll[k];
            const float dx = l.pos[0] - hr.pos[0], dy = l.pos[1] - hr.pos[1], dz = l.pos[2] - hr.pos[2];
            if (l.slot == hr.slot && dx * dx + dy * dy + dz * dz < kHubR2) nearK[nn++] = k;
        }
        if (nn < kHubMin) continue;
        hr.hub = true;
        if (!L->nHub++) { L->hubIdx = hr.idx; L->hubAlc = nn; memcpy(L->hubPos, hr.pos, sizeof(L->hubPos)); }
        for (int j = 0; j < nn; j++) {
            const SwLL& l = w->ll[nearK[j]];
            const bool same = (l.d3 & 4) || (l.fileOk && l.d1v && l.d1v == l.file);
            if (!same) { SwAddOther(L, l, false); continue; }
            bool any = false;
            for (int i = 0; i < L->n; i++) {
                SwRow& r = L->r[i];
                if (r.entr != l.d2) continue;
                any = true;
                r.alN++;
                const int why = SwAlcoveWhy(l, r.pick);
                if (!r.al || (r.alWhy != SWA_OK && why == SWA_OK)) {
                    r.al = l.t; r.alVt = Rd(l.t); r.alSub = Rd(l.t + 0x104); r.alIdx = l.idx; r.alD3 = l.d3; r.alWhy = why;
                }
            }
            if (any) L->nAlc++;
            else SwAddOther(L, l, true); // alcove to an entrance without a live PL_StartPoint (info only)
        }
    }
    for (int i = 1; i < L->n; i++) { // entrance, then record number (insertion sort, n <= 96)
        SwRow x = L->r[i];
        int j = i - 1;
        while (j >= 0 && (L->r[j].entr > x.entr || (L->r[j].entr == x.entr && L->r[j].idx > x.idx))) { L->r[j + 1] = L->r[j]; j--; }
        L->r[j + 1] = x;
    }
    return true;
}
static int SwScanSEH(SwList* L) { // 1 = ok, 0 = refused (L->why), -1 = exception
    __try {
        return SwScan(L) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        L->n = 0;
        strcpy_s(L->why, sizeof(L->why), "exception while walking the triggers");
        return -1;
    }
}

static const char* SwAlcoveWhyText(int why) {
    switch (why) {
    case SWA_OK: return "safe: the engine's own in-map teleport";
    case SWA_LIFE: return "the alcove costs a life (d3 bit 0x400)";
    case SWA_RELOAD: return "the alcove reloads the level (d3 bit 0x10 / 0x40)";
    case SWA_OTHERMAP: return "the alcove targets another map file (a level load)";
    case SWA_DISABLED: return "the alcove is disabled (game flags bit 0)";
    case SWA_SCRIPT: return "the alcove has a gamescript (the message would reach it too)";
    case SWA_PICK: return "the engine's entrance search would pick another start";
    }
    return "?";
}

// ---- request (UI -> TICK), result line, arrival watch ----
// confirmedDanger: the click that sent it was on the "Really?" the TICK armed after its danger scan (fix step: the
// Jump-to rule, ProcessJump; g_swDangerT / g_swDangerTick = that TICK arm, so a plain two-click never counts as it)
struct SecReq { bool on; DWORD t, tVt, sub, map, entr, when; WORD idx; bool viaAl, confirmedDanger; char name[48]; };
static SecReq g_sr;
static DWORD g_swDangerT = 0, g_swDangerTick = 0;
struct SecWatch { bool on, left; DWORD item, gen; int ticks; float dest[3]; char name[48]; char note[168]; };
static SecWatch g_secw;
static char g_smsg[200] = "";
static int g_smsgKind = MK_INFO;
static void SMsg(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsg(g_smsg, &g_smsgKind, k, toast, fmt, ap); va_end(ap); }

static SwList g_swTick; // the TICK's own fresh scan (never the UI's cached one)
static int SwFindLiveSEH(const SecReq& r, SwRow* out) { // 1 = the requested start, live and unchanged; 0 = gone; -1 = exception
    __try {
        if (!SwScan(&g_swTick) || g_swTick.map != r.map) return 0;
        for (int i = 0; i < g_swTick.n; i++) {
            const SwRow& x = g_swTick.r[i];
            if (x.t == r.t && x.tVt == r.tVt && x.sub == r.sub && x.idx == r.idx && x.entr == r.entr) { *out = x; return 1; }
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void ProcessSection() {
    if (!g_sr.on) return;
    const SecReq r = g_sr;
    g_sr.on = false;
    if (GetTickCount() - r.when > 3000) { SMsg(MK_BAD, true, "Warp expired: not back in gameplay within 3 s"); return; }
    if (!GPFeatureOk(GF_SECWARP)) { SMsg(MK_BAD, true, "Warp refused: %s", GPFeatureWhy(GF_SECWARP)); return; }
    if (g_nc.state != NC_OFF) { SMsg(MK_BAD, true, "Warp refused: noclip is on (stop it first, Player tab)"); return; }
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    char gb[96];
    const char* why = rc < 0 ? "player unreadable" : rc == 0 ? "no controlled character" : GateWhy(c, G_JUMP, gb, sizeof(gb));
    if (why) { SMsg(MK_BAD, true, "Warp refused: %s", why); return; }
    if (Rd(c.wnd + kWndReqLevel)) { SMsg(MK_BAD, true, "Warp refused: a level change is pending (XGameWnd+0x69C)"); return; }
    SwRow row;
    const int fr = SwFindLiveSEH(r, &row);
    if (fr != 1) { SMsg(MK_BAD, true, "Warp to %s refused: %s", r.name, fr < 0 ? "trigger walk raised" : "the start point is gone or changed"); return; }
    const float d4[4] = {row.pos[0], row.pos[1], row.pos[2], 1.0f};
    if (ZoneOf(d4) == 0xFFFF) { SMsg(MK_BAD, true, "Warp to %s refused: the start is outside every zone (the game would wait for it forever)", r.name); return; }
    DangerRes dr;
    DangerScan(d4, &dr);
    // fix step (review): the Jump-to danger rule (ProcessJump), worse here: TeleportTo moves the RESPAWN POINT onto the start,
    // so a killzone there repeats on every respawn and a level exit starts a full level load (0x49D080 inventory snapshot,
    // d3 bit 0x80: lives = max + checkpoint commit 0x4774F0). One more click (the TICK arms the row's "Really?").
    if (dr.worst == 2 && C()->jumpConfirmDanger && !r.confirmedDanger) {
        g_swDangerT = r.t;
        g_swDangerTick = GetTickCount();
        GPConfirmArm(GPKEY_SECWARP, r.t);
        SMsg(MK_WARN, true, "Start #%u is inside %s: the respawn point would move there. Click Really? within 3 s to warp anyway",
             (unsigned)row.idx, dr.text);
        return;
    }
    g_swDangerT = 0;
    PushUndo(c);
    char how[160];
    bool sent = false;
    DWORD dest = row.t;
    const char* alNote = !row.al ? "" : row.alWhy != SWA_OK ? SwAlcoveWhyText(row.alWhy)
                       : !GPFeatureOk(GF_OBJ_MSGS) ? "object messages refused" : "";
    if (row.al && !alNote[0]) { // the alcove's own message: DoLoad's same-map branch
        int rr = 0;
        const char* sw = "";
        if (GPObjSendNow(row.al, kMsgDoLoad, &rr, &sw) == 0) {
            const DWORD req = Rd(kGfmTp);
            if (Rd(c.wnd + kWndReqLevel)) { // the replica said same map: never expected
                g_undoN--;
                SMsg(MK_BAD, true, "Warp: alcove #%u requested a LEVEL LOAD (unexpected; see the log)", (unsigned)row.alIdx);
                GPLogNow("warp: alcove #%u d3 0x%X: DoLoad took the load branch (wnd+0x69C 0x%08X): same-map replica disagrees",
                         (unsigned)row.alIdx, (unsigned)row.alD3, (unsigned)Rd(c.wnd + kWndReqLevel));
                return;
            }
            if (req) {
                sent = true;
                dest = req;
                if (req == row.t) _snprintf_s(how, sizeof(how), _TRUNCATE, "via alcove #%u (its message 0x10)", (unsigned)row.alIdx);
                else _snprintf_s(how, sizeof(how), _TRUNCATE, "via alcove #%u: the engine picked trigger 0x%08X", (unsigned)row.alIdx, (unsigned)req);
            } else {
                alNote = "its message made no teleport request";
            }
        } else {
            alNote = sw && sw[0] ? sw : "message refused";
        }
    }
    if (!sent) { // the DoLoad tail's own write (0x442C98)
        *(volatile DWORD*)kGfmTp = row.t;
        if (alNote[0]) _snprintf_s(how, sizeof(how), _TRUNCATE, "by start-point request (alcove #%u not used: %s)", (unsigned)row.alIdx, alNote);
        else strcpy_s(how, sizeof(how), "by start-point request");
    }
    memset(&g_secw, 0, sizeof(g_secw));
    g_secw.on = true; g_secw.item = c.item; g_secw.gen = g_gen;
    for (int k = 0; k < 3; k++) g_secw.dest[k] = F(dest + 0xA4 + 4 * k); // TeleportTo puts Darwin on the trigger's +0xA4
    strcpy_s(g_secw.name, sizeof(g_secw.name), r.name);
    if (dr.worst >= 0) _snprintf_s(g_secw.note, sizeof(g_secw.note), _TRUNCATE, "; at the start: %s", dr.text);
    SMsg(dr.worst >= 1 ? MK_WARN : MK_INFO, false, "Warping to %s %s%s", r.name, how, g_secw.note);
    GPLog("warp: e%u start #%u (0x%08X) at (%.2f, %.2f, %.2f) %s, alcove %s#%u, undo depth %d", (unsigned)row.entr, (unsigned)row.idx, (unsigned)row.t,
          row.pos[0], row.pos[1], row.pos[2], how, row.al ? SwAlcoveWhyText(row.alWhy) : "none ", (unsigned)row.alIdx, g_undoN);
}

static void SecWatchTick(const PCtx& c) { // arrival check after Teleporting (5) / WaitZone (8)
    if (!g_secw.on) return;
    if (c.item != g_secw.item || g_gen != g_secw.gen) { g_secw.on = false; return; }
    g_secw.ticks++;
    if (c.flow != 3) { g_secw.left = true; return; }
    const float dx = c.pos[0] - g_secw.dest[0], dy = c.pos[1] - g_secw.dest[1], dz = c.pos[2] - g_secw.dest[2];
    const float d = sqrtf(dx * dx + dz * dz);
    if (d < 3.0f && fabsf(dy) < 4.0f) {
        g_secw.on = false;
        SMsg(MK_GOOD, true, "Arrived at %s: your respawn point is there now; Undo jump (Target tab) goes back%s", g_secw.name, g_secw.note);
    } else if (g_secw.ticks > 600) {
        g_secw.on = false;
        SMsg(MK_WARN, true, "Warp: not at %s after 600 ticks (%.1f m away%s)", g_secw.name, d, g_secw.left ? "" : ", no teleport seen");
    }
}

// ============================================================================================
// Noclip (TICK)
// ============================================================================================
static bool KeyDown(int code) {
    const int vk = code & GPHK_VKMASK;
    return vk && (GetAsyncKeyState(vk) & 0x8000) != 0; // the proxy's own import: the real state (only the game's IAT is hooked)
}

static void NoclipEnter(const PCtx& c) {
    memset(&g_nc, 0, sizeof(g_nc));
    g_nc.item = c.item; g_nc.phys = c.phys; g_nc.lockEpoch = g_lockEpoch; g_nc.map = c.map;
    memcpy(g_nc.entry, c.pos, sizeof(g_nc.entry));
    g_nc.entryYaw = c.yaw;
    const DWORD before = Rd(kLockCount);
    GameControlLock((void*)kApp, 0, 1, 0xFFFFFFFF);
    g_nc.lockHeld = Rd(kLockCount) == before + 1;
    *(volatile WORD*)(c.phys + 8) |= 3;
    *(volatile WORD*)(c.phys + 0x0A) |= 1;
    GameZeroVelocity((void*)c.phys, 0);
    const int stubs = InstallStubs();
    InstallPrePhys();
    InterlockedExchange(&g_ncBits, 1);
    g_nc.state = NC_ON;
    InstallCamFeed(); // after NC_ON: the hook checks g_nc (the first fed tick is this tick's item update)
    char k[48];
    GPHotkeyName(g_gp.noclipKey, k, sizeof(k));
    NMsg(MK_GOOD, true, "Noclip ON: move with WASD / stick, %s to leave%s", g_gp.noclipKey ? k : "the Player tab",
         stubs == 2 ? "" : " (WARNING: level exits / killzones are NOT blocked)");
    GPLog("noclip: on at (%.2f, %.2f, %.2f), control lock %u -> %u%s, stubs %d/2, pre-physics %s, camera turn %s", c.pos[0],
          c.pos[1], c.pos[2], before, Rd(kLockCount), g_nc.lockHeld ? "" : " (NOT ours)", stubs, g_prePhysOn ? "on" : "off",
          g_camSlotOn ? "on" : "off");
}

// v9.3b review fix: no step may carry Darwin, or the camera point the camera update tests (handler+0x4C0, 0x5310EA ->
// 0x531131), out of every zone. With the camera point outside every zone the camera update switches to CameraCutWaitZone
// (9, 0x531528) and IsZoneActive(0xFFFF) is always false (0x60D0EC), so the game would wait there forever and the TICK
// (and noclip) would never run again. A point that is already outside may move freely (the way back in). Hard block:
// the only alternative is a soft-locked game. (Camera rotation: CamTurnSafe in the Inactive hook.)
static bool StepOk(const float* from, const float* d) { // caller holds an SEH frame (TICK)
    const float to[4] = {from[0] + d[0], from[1] + d[1], from[2] + d[2], from[3]};
    return ZoneOf(to) != 0xFFFF || ZoneOf(from) == 0xFFFF;
}
static bool StepSafe(const PCtx& c, const float* d) {
    if (!StepOk(c.pos, d)) return false;
    if (c.hc) {
        float cam[4];
        for (int k = 0; k < 4; k++) cam[k] = F(c.hc + 0x4C0 + 4 * k);
        if (cam[0] == cam[0] && cam[1] == cam[1] && cam[2] == cam[2] && !StepOk(cam, d)) return false;
    }
    return true;
}
static void EdgeGuard(const PCtx& c, float* d) {
    if (StepSafe(c, d)) return;
    const float hz[3] = {d[0], 0.0f, d[2]}, vt[3] = {0.0f, d[1], 0.0f};
    if ((hz[0] != 0.0f || hz[2] != 0.0f) && StepSafe(c, hz)) d[1] = 0.0f;     // slide: keep the horizontal part
    else if (vt[1] != 0.0f && StepSafe(c, vt)) { d[0] = 0.0f; d[2] = 0.0f; } // or the vertical part
    else { d[0] = 0.0f; d[1] = 0.0f; d[2] = 0.0f; }
    if (GetTickCount() - g_nc.edgeLog > 3000) {
        g_nc.edgeLog = GetTickCount();
        NMsg(MK_WARN, false, "Noclip: edge of the level (outside every zone the game would wait forever): step blocked");
    }
}

static void NoclipMove(const PCtx& c) {
    const DWORD idx = c.wnd ? Rd(c.wnd + 0x674) & 0xFF : 0; // pad index (0x5B8C4B)
    const float ax = GameGetAxis((void*)c.pad, 0, idx, 0, 1);
    const float ay = -GameGetAxis((void*)c.pad, 0, idx, 1, 1);
    const float mag = sqrtf(ax * ax + ay * ay);
    const bool fg = g_gpWnd && GetForegroundWindow() == g_gpWnd;
    const WORD pb = GPInput_PadButtons();
    const int up = ((fg && KeyDown(g_gp.ncUpKey)) || (pb & kPadUp)) ? 1 : 0;
    const int dn = ((fg && KeyDown(g_gp.ncDownKey)) || (pb & kPadDown)) ? 1 : 0;
    const bool boost = (fg && KeyDown(g_gp.ncBoostKey)) || (pb & kPadBoost);
    float s = F(kTimeScale) * F(kDt);
    if (!(s > 0.0f)) s = 0.0f;
    if (s > 0.1f) s = 0.1f;
    const float v = C()->noclipSpeed * (boost ? C()->noclipBoost : 1.0f);
    float d[3] = {0.0f, 0.0f, 0.0f};
    if (mag > 0.05f && c.hc) {
        const float hd = WrapPi(GameCamYaw((void*)c.hc, 0) + atan2f(ax, ay)); // engine heading (0x5B8D88)
        const float m = mag > 1.0f ? 1.0f : mag;
        d[0] = sinf(hd) * m * v * s;
        d[2] = cosf(hd) * m * v * s;
        WF(c.item + 0xCC, hd); // face the move
        *(volatile BYTE*)(c.item + 0x7E) = 0;
    }
    d[1] = (float)(up - dn) * v * s;
    if (d[0] != 0.0f || d[1] != 0.0f || d[2] != 0.0f) EdgeGuard(c, d);
    WF(c.phys + 0x14, d[0]); WF(c.phys + 0x18, d[1]); WF(c.phys + 0x1C, d[2]); WF(c.phys + 0x20, 0.0f); // added RAW (0x4AE0ED)
}

static void NoclipFinish(const char* how, int kind) {
    RestoreAll(false);
    g_nc.state = NC_OFF;
    NMsg(kind, true, "Noclip off: %s", how);
}

static void NoclipTryExit(const PCtx& c, DWORD count) {
    if (g_nc.lockHeld && count != 1) {
        if (GetTickCount() - g_nc.waitLog > 5000) {
            g_nc.waitLog = GetTickCount();
            NMsg(MK_WARN, false, "Leaving noclip: waiting until the game releases its own control lock (count %u)", count);
        }
        return;
    }
    float dest[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float yaw = c.yaw;
    char how[160] = "";
    bool placed = false;
    const char* fallback = "";
    char fb[160] = "";
    if (C()->noclipExit) { // B: drop here
        float fy;
        if (!FloorProbe(c.pos[0], c.pos[1] + 0.5f, c.pos[2], 30.5f, &fy)) fallback = "no floor within 30 m below";
        else {
            dest[0] = c.pos[0]; dest[1] = fy + 0.05f; dest[2] = c.pos[2]; dest[3] = c.pos[3];
            if (ZoneOf(dest) == 0xFFFF) fallback = "the floor below is outside every zone";
            else {
                DangerRes dr;
                DangerScan(dest, &dr);
                if (dr.worst == 2) { _snprintf_s(fb, sizeof(fb), _TRUNCATE, "the floor below is inside %s", dr.text); fallback = fb; }
                else {
                    placed = true;
                    if (c.controlled && c.hc) { // face where the camera looks (the user may have turned it): no swing
                        const float cy = GameCamYaw((void*)c.hc, 0); // on exit (SetOrbit(-yaw) = behind Darwin, as at entry)
                        if (cy == cy && cy > -100.0f && cy < 100.0f) yaw = cy;
                    }
                    if (dr.worst >= 0) _snprintf_s(how, sizeof(how), _TRUNCATE, "dropped to the floor below (inside %s)", dr.text);
                    else strcpy_s(how, sizeof(how), "dropped to the floor below");
                }
            }
        }
    }
    if (!placed) { // A: return to the entry point
        memcpy(dest, g_nc.entry, sizeof(dest));
        yaw = g_nc.entryYaw;
        if (fallback[0]) _snprintf_s(how, sizeof(how), _TRUNCATE, "back to where noclip started (%s)", fallback);
        else strcpy_s(how, sizeof(how), "back to where noclip started");
    }
    JumpApply(c, dest, yaw);
    *(volatile WORD*)(c.phys + 8) &= (WORD)~3;
    GameZeroVelocity((void*)c.phys, 0);
    if (g_nc.lockHeld && g_lockEpoch == g_nc.lockEpoch && Rd(kLockCount) >= 1) GameControlLock((void*)kApp, 0, 0, 0xFFFFFFFF);
    GPLog("noclip: exit at (%.2f, %.2f, %.2f), control lock now %u", dest[0], dest[1], dest[2], Rd(kLockCount));
    NoclipFinish(how, placed || !fallback[0] ? MK_GOOD : MK_WARN);
}

static bool Dying(const PCtx& c) { return c.hVt == VT_GPIG_H && c.tasks && (c.death || !(c.hp > 0.0f)); }

// The engine reset (or, for a death, will reset at the respawn exit) the control lock: never unlock; stubs / hook off.
static void NoclipLost(const char* why) {
    RestoreAll(false);
    g_nc.state = NC_LOST;
    g_nc.lockHeld = false;
    g_nc.lostTick = GetTickCount();
    NMsg(MK_WARN, true, "Noclip ended: %s (the game resets the controls itself)", why);
}

static void NoclipTick() {
    if (g_nc.state == NC_OFF) return;
    PCtx c; // Darwin's own context (the noclip item), also while the game controls another character
    if (ReadCtxSEH(&c, g_nc.item) != 1) return;
    const bool darwin = c.phys == g_nc.phys && c.physOk && c.hVt == VT_GPIG_H && Rd(kDarwin) == g_nc.item && c.map == g_nc.map;
    if (g_nc.state == NC_LOST) { // after a lock reset: clear our bits in the first flow-3 tick, never unlock
        if (c.flow != 3) return;
        if (darwin) {
            // death: keep him where he is until the engine's respawn teleport has placed him (Death task gone, HP back)
            if (Dying(c) && GetTickCount() - g_nc.lostTick < 20000) return;
            *(volatile WORD*)(c.phys + 8) &= (WORD)~3;
        }
        g_nc.state = NC_OFF;
        GPLog("noclip: cleaned up after the lock reset (%s)", darwin ? "same character: flags cleared" : "character gone");
        return;
    }
    if (g_nc.lockEpoch != g_lockEpoch) { NoclipLost("level change, death or respawn"); return; } // Present normally sees it first
    if (!darwin) { // Darwin's item went away without a reset flow being seen: nothing left to place; never unlock
        RestoreAll(false);
        g_nc.state = NC_OFF;
        NMsg(MK_WARN, true, "Noclip ended: Darwin's character object changed");
        return;
    }
    if (Dying(c)) { g_lockEpoch++; g_gen++; NoclipLost("Darwin is dying"); return; } // the respawn exit 0x5467F0 resets the lock
    const DWORD count = c.lockCount;
    if (g_nc.lockHeld && count == 0) { // script unlock (0x40BBA4) or a reset: not ours any more, never unlock
        g_nc.lockHeld = false;
        if (g_nc.state == NC_ON) g_nc.state = NC_EXIT;
        NMsg(MK_WARN, true, "Noclip: the game released the player controls, leaving noclip");
    }
    *(volatile WORD*)(c.phys + 8) |= 3;    // re-assert (Stunned / Frozen / conveyor clear bit0 mid-tick)
    *(volatile WORD*)(c.phys + 0x0A) |= 1; // grounded latch: no Fall mode, no 30 m fall death
    GameZeroVelocity((void*)c.phys, 0);
    WF(c.phys + 0x14, 0.0f); WF(c.phys + 0x18, 0.0f); WF(c.phys + 0x1C, 0.0f); WF(c.phys + 0x20, 0.0f);
    // Teleporting / WaitZone (UpdateGame runs twice in 8) / Cutscene ticks: hold still, no move, no exit; noclip goes on
    // in the next flow-3 tick (the lock survives those flows)
    if (c.flow != 3) return;
    if (!c.controlled && g_nc.state == NC_ON) { // a script / volume switched the player to another character
        g_nc.state = NC_EXIT;
        g_nc.waitLog = 0;
        NMsg(MK_WARN, true, "Noclip: the game switched to another character, leaving noclip (Darwin is placed first)");
    }
    if (g_nc.state == NC_ON) {
        if (g_nc.lockHeld && count == 1 && !g_gpBlock && !g_gpTextInput) NoclipMove(c);
    } else if (g_nc.state == NC_EXIT) {
        NoclipTryExit(c, count);
    }
}

static int ProcessNoclipReqBody(int req, const char** text); // v9.4: the request itself; ProcessNoclipReq adds the MCP claim + report
static void ProcessNoclipReq() {
    if (!g_ncReq) return;
    const int req = g_ncReq;
    const DWORD rpc = g_ncReqRpc;
    g_ncReq = 0;
    g_ncReqRpc = 0;
    if (rpc && !GPRpcClaim(rpc)) { GPLog("player: [MCP] #%u noclip request skipped: the call was cancelled or timed out", rpc); return; }
    const char* text = NULL;
    const int po = ProcessNoclipReqBody(req, &text); // v1.6 fix: the outcome, not "did g_nmsg change" (same pattern as Jump)
    if (rpc) {
        if (po == PO_EXPIRED) GPRpcOnReqDone(rpc, GPRD_EXPIRED, 0, g_nmsg);
        else GPRpcOnReqDone(rpc, GPRD_RAN, PoCode(po), text ? text : g_nmsg);
    }
}
static int ProcessNoclipReqBody(int req, const char** text) { // PO_*; *text = the result line when it is not g_nmsg
    *text = NULL;
    if (req == 2) {
        if (g_nc.state == NC_ON) { g_nc.state = NC_EXIT; g_nc.waitLog = 0; }
        *text = "noclip: leaving (the exit runs over the next ticks)";
        return PO_RAN;
    }
    if (g_nc.state != NC_OFF) { *text = "noclip is already on (or still ending): nothing to do"; return PO_RAN; }
    if (GetTickCount() - g_ncReqTick > 3000) { NMsg(MK_BAD, true, "Noclip request expired: not back in gameplay within 3 s"); return PO_EXPIRED; }
    if (!GPFeatureOk(GF_NOCLIP)) { NMsg(MK_BAD, true, "Noclip refused: %s", GPFeatureWhy(GF_NOCLIP)); return PO_REFUSED; }
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    char gb[96];
    const char* why = rc < 0 ? "player unreadable" : rc == 0 ? "no controlled character" : GateWhy(c, G_NOCLIP, gb, sizeof(gb));
    if (why) { NMsg(MK_BAD, true, "Noclip refused: %s", why); return PO_REFUSED; }
    NoclipEnter(c);
    return PO_RAN;
}

static void TickBody() {
    GPRdvTick(); // Drive RDV first: a noclip / jump request of the same tick then sees its task (own SEH frame)
    GPMissileTick(); // missiles on foot, after Drive RDV: an RDV task of this tick drops its session (own SEH frame)
    PCtx c;
    if (ReadCtxSEH(&c) == 1) { WatchTick(c); SecWatchTick(c); } // count ticks after an apply (not the apply tick itself)
    NoclipTick();
    ProcessNoclipReq();
    ProcessJump();
    ProcessSection();
}

static int TickSEH() {
    __try {
        TickBody();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int EmergencySEH() { // after repeated faults: best effort, never strands the game in a locked state
    __try {
        const DWORD item = g_nc.item; // Darwin's noclip item, also when the game controls another character
        if (item && Rd(kDarwin) == item && Rd(item + 0x148) == g_nc.phys && Rd(g_nc.phys) == VT_PHYS) *(volatile WORD*)(g_nc.phys + 8) &= (WORD)~3;
        if (g_nc.lockHeld && g_lockEpoch == g_nc.lockEpoch && Rd(kLockCount) >= 1) GameControlLock((void*)kApp, 0, 0, 0xFFFFFFFF);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void GPPlayerTick() {
    if (!g_gpActive) return;
    if (TickSEH()) return;
    if (GPRpcCurrentId()) GPRpcOnReqDone(GPRpcCurrentId(), GPRD_EXCEPTION, 0, ""); // v9.4: the claimed MCP request faulted
    DropRpcRequests(true, false, "the Jump to / Noclip tick raised an exception");
    g_jr.kind = JK_NONE;
    g_watch.on = false;
    g_sr.on = false;
    g_secw.on = false;
    if (g_nc.state == NC_ON || g_nc.state == NC_EXIT) {
        g_nc.state = NC_EXIT;
        if (++g_nc.faults >= 3) {
            RestoreAll(false);
            const int ok = EmergencySEH();
            g_nc.state = NC_OFF;
            NMsg(MK_BAD, true, "Noclip switched off after repeated errors (%s): you may fall", ok ? "flags cleared" : "cleanup raised too");
            return;
        }
    }
    GPLogNow("player: the Jump to / Noclip tick raised an exception (request dropped%s)", g_nc.state == NC_EXIT ? ", leaving noclip" : "");
}

void GPPlayerOnFault() { // core Hook_Tick exception path (TickBody raised outside our own frame)
    DropRpcRequests(true, false, "the TICK body raised an exception"); // v9.4
    g_jr.kind = JK_NONE;
    g_watch.on = false;
    g_sr.on = false;
    g_secw.on = false;
    if (g_nc.state == NC_ON) g_nc.state = NC_EXIT; // placement happens in the next good flow-3 tick
}

// Noclip camera review M1 (2026-11-09): the flow-9 (CameraCutWaitZone) hang condition is not fully known, so while
// noclip is not off and the game sits in flow 9, log the zone word the camera waits for (camItem+0x154, written by the
// camera update 0x531131) and the eye hc+0x4C0 at ~60 and ~600 Present frames. Read only (allowed outside the TICK).
static int g_ncF9 = 0;
static void NoclipF9LogSEH(int frames) {
    __try {
        const DWORD camItem = Rd(kCamOwner + 0x18);
        const DWORD hc = camItem ? Rd(camItem + 0x144) : 0;
        const DWORD zone = camItem ? *(const volatile WORD*)(camItem + 0x154) : 0xFFFFFFFF;
        if (hc) GPLogNow("noclip: camera waiting for zone 0x%04X for %d frames (flow 9), eye (%.2f, %.2f, %.2f)", zone, frames,
                         F(hc + 0x4C0), F(hc + 0x4C4), F(hc + 0x4C8));
        else GPLogNow("noclip: camera waiting for zone 0x%04X for %d frames (flow 9), no camera handler", zone, frames);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPLogNow("noclip: flow 9 for %d frames (camera read raised)", frames);
    }
}

// Present hook (GPDrainFrame), main thread: the two epochs (see g_lockEpoch), slot restore on a lock reset.
void GPPlayerFrame() {
    if (!g_gpActive) return;
    const int flow = GameFlowId();
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    const DWORD map = Rd(kMapHash), item = Rd(kPlayer);
    const bool dying = rc == 1 && Dying(c);
    const bool died = dying && !g_wasDying; // the respawn exit (0x4E1740 -> 0x5467F0) will reset the lock count
    g_wasDying = dying;
    const bool lockReset = FlowResetsLock(flow) || map != g_genMap || died;
    if (lockReset) g_lockEpoch++;
    if (lockReset || item != g_genItem) {
        g_gen++;
        DropRpcRequests(true, g_ncReq == 1, "dropped before it ran: death / level load / character change"); // v9.4
        g_jr.kind = JK_NONE; // a request made before a death / load never runs in the next life / level
        g_sr.on = false;
        DisarmJump();
        GPConfirmDisarm(GPKEY_SECWARP);
        g_swDangerT = 0;
        if (g_ncReq == 1) g_ncReq = 0;
    } else if (flow == 5 || flow == 8) { // the engine teleports the player (level exit inside the map, a section warp):
        DropRpcRequests(true, g_ncReq == 1, "dropped before it ran: the engine is teleporting the player"); // v9.4
        g_jr.kind = JK_NONE;           // drop queued requests, keep undo, noclip and the warp's arrival watch (the lock
        g_sr.on = false;               // and g_gen survive Teleporting / WaitZone)
        DisarmJump();
        GPConfirmDisarm(GPKEY_SECWARP);
        g_swDangerT = 0;
        if (g_ncReq == 1) g_ncReq = 0;
    }
    g_genMap = map;
    g_genItem = item;
    if ((g_nc.state == NC_ON || g_nc.state == NC_EXIT) && g_nc.lockEpoch != g_lockEpoch)
        NoclipLost(died ? "Darwin is dying" : "level change or reload");
    while (g_undoN && g_undo[g_undoN - 1].gen != g_gen) g_undoN--; // a later entry is never older than an earlier one
    if (g_watch.on && g_watch.gen != g_gen) g_watch.on = false;
    if (g_secw.on && g_secw.gen != g_gen) g_secw.on = false;
    if (g_watch.on && flow == 9) g_watch.f9++; // CameraCutWaitZone: the TICK (WatchTick) does not run there
    if (g_nc.state != NC_OFF && flow == 9) {
        if (++g_ncF9 == 60 || g_ncF9 == 600) NoclipF9LogSEH(g_ncF9);
    } else {
        if (g_ncF9 >= 60) GPLog("noclip: flow 9 ended after %d frames", g_ncF9);
        g_ncF9 = 0;
    }
    GPRdvFrame(); // Drive RDV: level change -> session forgotten, waiting request dropped
    GPMissileFrame(); // missiles on foot: level change -> session and MCP hold dropped
}

void GPPlayerDetach() { // DllMain DLL_PROCESS_DETACH: no logging, memory writes only
    InterlockedExchange(&g_ncBits, 0);
    RestoreStubs(true);
    RestorePrePhys(true);
    RestoreCamFeed(true);
}

void GPPlayerHotkeyNoclip() { // Present hook (gpig_hotkey.cpp), main thread
    if (!GPFeatureOk(GF_NOCLIP)) { NMsg(MK_BAD, true, "Noclip unavailable: %s", GPFeatureWhy(GF_NOCLIP)); return; }
    if (g_nc.state == NC_ON) {
        DropRpcRequests(false, true, "superseded by the user's noclip key"); // v9.4
        g_ncReq = 2;
        NMsg(MK_INFO, true, "Noclip: leaving (%s)", C()->noclipExit ? "drop to the floor below" : "back to where it started");
        return;
    }
    if (g_nc.state != NC_OFF) { NMsg(MK_INFO, true, "Noclip is already ending"); return; }
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    char gb[96];
    const char* why = rc < 0 ? "player unreadable" : rc == 0 ? "no controlled character" : GateWhy(c, G_NOCLIP, gb, sizeof(gb));
    if (why) { NMsg(MK_BAD, true, "Noclip refused: %s", why); return; }
    DropRpcRequests(false, true, "superseded by the user's noclip key"); // v9.4
    g_ncReq = 1;
    g_ncReqTick = GetTickCount();
}

// ============================================================================================
// UI (overlay frame, main thread): Target tab lock row + Player tab section
// ============================================================================================
static const ImVec4 kWarnC(1.0f, 0.82f, 0.30f, 1.0f), kBadC(1.0f, 0.45f, 0.40f, 1.0f), kGoodC(0.45f, 1.0f, 0.45f, 1.0f),
    kDimC(0.65f, 0.65f, 0.65f, 1.0f);
static const ImVec4& KindColor(int k) { return k == MK_BAD ? kBadC : k == MK_WARN ? kWarnC : k == MK_GOOD ? kGoodC : kDimC; }

struct UiView { int frame; int rc; PCtx c; char jb[96], jfb[96], nb[96]; const char* jumpWhy; const char* noclipWhy; };
static UiView g_ui = {-1};

static const UiView& View() {
    const int f = ImGui::GetFrameCount();
    if (g_ui.frame == f) return g_ui;
    g_ui.frame = f;
    g_ui.rc = ReadCtxSEH(&g_ui.c);
    const bool flying = g_nc.state == NC_ON;
    if (!GPFeatureOk(GF_JUMPTO)) g_ui.jumpWhy = GPFeatureWhy(GF_JUMPTO);
    else if (g_nc.state == NC_EXIT || g_nc.state == NC_LOST) g_ui.jumpWhy = "noclip is ending";
    else if (g_jr.kind || g_sr.on) g_ui.jumpWhy = "a jump or section warp is waiting for the next game tick";
    else if (g_ui.rc != 1) g_ui.jumpWhy = g_ui.rc < 0 ? "player unreadable" : "no controlled character";
    else g_ui.jumpWhy = GateWhy(g_ui.c, flying ? G_JUMP_FLYING : G_JUMP, g_ui.jb, sizeof(g_ui.jb));
    if (!GPFeatureOk(GF_NOCLIP)) g_ui.noclipWhy = GPFeatureWhy(GF_NOCLIP);
    else if (g_ncReq) g_ui.noclipWhy = "waiting for the next game tick";
    else if (g_nc.state != NC_OFF) g_ui.noclipWhy = NULL; // Stop is always allowed
    else if (g_ui.rc != 1) g_ui.noclipWhy = g_ui.rc < 0 ? "player unreadable" : "no controlled character";
    else g_ui.noclipWhy = GateWhy(g_ui.c, G_NOCLIP, g_ui.nb, sizeof(g_ui.nb));
    if (g_ui.jumpWhy && !g_ui.jumpWhy[0]) g_ui.jumpWhy = NULL;
    if (g_ui.noclipWhy && !g_ui.noclipWhy[0]) g_ui.noclipWhy = NULL;
    return g_ui;
}

// Fixed width so neighbours never move when the label switches to "Really?" or the undo count changes.
static float BtnW(const char* widest) { return ImGui::CalcTextSize(widest).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

static bool JumpButton(const char* label, const char* id, const char* why, bool armed, float w, const char* tip) {
    char lbl[96];
    _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s###%s", armed ? "Really?" : label, id);
    if (armed) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.14f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.20f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.00f, 0.25f, 0.20f, 1.0f));
    }
    const bool en = !why;
    ImGui::BeginDisabled(!en);
    const bool pressed = ImGui::Button(lbl, ImVec2(w, 0.0f));
    ImGui::EndDisabled();
    if (armed) ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (!en) ImGui::SetTooltip("%s", why);
        else if (armed) ImGui::SetTooltip("Click again to jump anyway (see the line below).");
        else if (tip) ImGui::SetTooltip("%s", tip);
    }
    return pressed && en;
}

static void RequestJump(int kind, const GPLock* lk, bool confirmed) {
    DropRpcRequests(true, false, "superseded by the user's own jump request"); // v9.4 (GPPlayerJumpRequest never overwrites)
    memset(&g_jr, 0, sizeof(g_jr));
    g_jr.kind = kind;
    if (lk) {
        g_jr.t = lk->t; g_jr.tVt = lk->tVt; g_jr.sub = lk->sub; g_jr.map = lk->map; g_jr.idx = lk->idx;
        strcpy_s(g_jr.name, sizeof(g_jr.name), lk->name);
    } else {
        strcpy_s(g_jr.name, sizeof(g_jr.name), "the previous spot");
    }
    g_jr.confirmed = confirmed;
    g_jr.when = GetTickCount();
    if (confirmed) DisarmJump();
    GPLog("player: %s requested (%s)%s", kind == JK_UNDO ? "undo jump" : kind == JK_FORCE ? "forced jump" : "jump", g_jr.name,
          confirmed ? ", confirmed" : "");
}

static const char* UndoWhy(const UiView& v) {
    if (!g_undoN) return "nothing to undo";
    return v.jumpWhy;
}

static const char* kJumpTip =
    "Teleports Darwin next to the target, facing it: the first spot on a ring around it (Settings > Player > JumpRingRadius;\n"
    "volume triggers on the spot, hazards outside their volume) with floor below (JumpProbeDepth) and no big step (JumpMaxStep).\n"
    "Level exits and killzones at the landing spot need a second click. Undo jump goes back (8 deep).";

// v1.5 unified Target tab lock row (after Release / Lock aim target, same line). Fixed widths and every slot always drawn,
// so nothing moves on lock / release, when Force is offered or when a button turns into "Really?":
//   Jump to (disabled without a lock), Undo jump (also while unlocked), Force (reserved; enabled after "no safe floor").
void GPJumpDrawLockRow(const GPLock* lk) {
    const UiView& v = View();
    ImGui::SameLine();
    const bool ja = lk && Armed(JK_TARGET, lk->t);
    if (JumpButton("Jump to", "jlock", !lk ? "no focus: click a list row or press the grab key first" : v.jumpWhy, ja, BtnW("Jump to  "),
                   kJumpTip) && lk)
        RequestJump(JK_TARGET, lk, ja);
    ImGui::SameLine();
    char ul[32];
    _snprintf_s(ul, sizeof(ul), _TRUNCATE, "Undo jump (%d)", g_undoN);
    const bool ua = Armed(JK_UNDO, 0);
    if (JumpButton(ul, "jundo", UndoWhy(v), ua, BtnW("Undo jump (8)"), "Back to where you were before the last jump."))
        RequestJump(JK_UNDO, NULL, ua);
    ImGui::SameLine();
    // the two clicks also confirm a level exit / killzone at that spot (no third click; the jump line names it)
    const bool offer = lk && g_forceT == lk->t && GetTickCount() - g_forceTick < 15000;
    const char* fw = !offer ? "offered after Jump to found no safe floor next to the focus target (15 s)" : v.jumpWhy ? v.jumpWhy : "";
    if (GPConfirmButton("Force (no floor)", fw, GPKEY_JUMP_FORCE, lk ? lk->t : 0, true) && offer) RequestJump(JK_FORCE, lk, true);
    if (offer && ImGui::IsItemHovered())
        ImGui::SetTooltip("No safe floor was found next to it: put Darwin 1 m above its centre instead, even inside a level exit\n"
                          "or killzone volume. Two clicks.");
}

void GPJumpDrawStatusInline() { // identity line of the Target tab: "jump: ..." (always drawn: nothing below moves)
    if (g_watch.on && (g_watch.zoneWait || GameFlowId() == 9)) ImGui::TextColored(kWarnC, "jump: landing zone loading...");
    else if (g_jmsg[0]) ImGui::TextColored(KindColor(g_jmsgKind), "jump: %s", g_jmsg);
    else ImGui::TextColored(kDimC, "jump: -");
}

void GPPlayerDrawSection() { // Player tab (v1.5: Jump to / Undo jump live in the Target tab's lock row; #idx in its picker)
    const UiView& v = View();
    ImGui::SeparatorText("Noclip");
    if (!GPFeatureOk(GF_NOCLIP)) ImGui::TextColored(kBadC, "Noclip refused: %s", GPFeatureWhy(GF_NOCLIP));
    const bool on = g_nc.state != NC_OFF;
    const char* bWhy = g_nc.state == NC_EXIT ? "leaving: waits for a gameplay tick without other control locks"
                       : g_nc.state == NC_LOST ? "cleaning up after a level change / death" : v.noclipWhy;
    if (JumpButton(on ? "Stop noclip" : "Start noclip", "ncbtn", bWhy, false, BtnW("Start noclip"),
                   on ? "Leave noclip: drop to the floor below (Settings > Player > NoclipExit), else back to where it started."
                      : "Fly through walls and floors. Darwin only, from the ground, in the normal camera.")) {
        DropRpcRequests(false, true, "superseded by the user's Noclip button"); // v9.4
        g_ncReq = on ? 2 : 1;
        g_ncReqTick = GetTickCount();
    }
    ImGui::SameLine();
    static const char* const kSt[] = {"off", "ON", "leaving...", "cleaning up"};
    ImGui::TextColored(g_nc.state == NC_ON ? kGoodC : g_nc.state == NC_OFF ? kDimC : kWarnC, "%s", kSt[g_nc.state & 3]);
    if (g_nc.state == NC_ON) {
        ImGui::SameLine();
        ImGui::TextColored(kDimC, "(exits %s, killzones %s, pre-physics %s)", g_slots[1].on && C()->noclipBlockExits ? "blocked" : "NOT blocked",
                           g_slots[0].on && C()->noclipBlockKillzones ? "blocked" : "NOT blocked", g_prePhysOn ? "on" : "off");
    }
    char k[48], u[48], d[48], b[48];
    GPHotkeyName(g_gp.noclipKey, k, sizeof(k));
    GPHotkeyName(g_gp.ncUpKey, u, sizeof(u));
    GPHotkeyName(g_gp.ncDownKey, d, sizeof(d));
    GPHotkeyName(g_gp.ncBoostKey, b, sizeof(b));
    ImGui::TextColored(kDimC, "Key %s   move WASD / left stick (camera-relative)   up %s / RB   down %s / LB   faster %s / L3", g_gp.noclipKey ? k : "(none: Settings > Player)",
                       u, d, b);
    ImGui::TextColored(kWarnC, "Flying through trigger volumes still fires them (checkpoints, cutscenes, ambushes, doors).");
    if (g_nmsg[0]) ImGui::TextColored(KindColor(g_nmsgKind), "%s", g_nmsg);
    GPRdvDrawSection(); // Drive RDV (gpig_rdv.cpp)
    GPMissileDrawSection(); // missiles on foot (gpig_missile.cpp)
}

// ============================================================================================
// Level tab: Section warp (v1.5 / proxy v9.3c). Reads only; the warp itself runs in the TICK (ProcessSection).
// ============================================================================================
static SwList g_swUi;           // cached scan: rebuilt on a map change, else every 1.5 s while the list is not hovered
static bool g_swHover = false;  // the list was hovered in the last frame (rows hold still under the mouse)
static char g_swWhyBuf[96];

static const char* SwGateUi(const UiView& v) { // NULL = the Warp buttons are enabled (the TICK re-checks everything)
    if (g_nc.state != NC_OFF) return "noclip is on: stop it first (Player tab)";
    if (g_jr.kind || g_sr.on) return "a jump or section warp is waiting for the next game tick";
    if (v.rc != 1) return v.rc < 0 ? "player unreadable" : "no controlled character";
    return GateWhy(v.c, G_JUMP, g_swWhyBuf, sizeof(g_swWhyBuf));
}

static bool SwViaAlcove(const SwRow& r) { return r.al && r.alWhy == SWA_OK && GPFeatureOk(GF_OBJ_MSGS); }

static void SwRowTooltips(const SwRow& r, int col) {
    if (!ImGui::IsItemHovered()) return;
    if (col == 1) {
        ImGui::SetTooltip("Entrance %u: PL_StartPoint #%u, sub-map %u, at (%.2f, %.2f, %.2f)%s%s%s\n"
                          "The engine's entrance search (0x43ECF0, used by the alcoves) picks %s for entrance %u.%s",
                          (unsigned)r.entr, (unsigned)r.idx, (unsigned)r.slot, r.pos[0], r.pos[1], r.pos[2],
                          r.hub ? "\nDev hub: the entrance-0 start ringed by same-map teleport alcoves." : "",
                          r.disabled ? "\nThis start is disabled (game flags bit 0); the teleport still works." : "",
                          r.script ? "\nIt has a gamescript: the teleport runs its onteleporting proc (0x112), as the game does." : "",
                          r.pick ? "this start" : "another trigger", (unsigned)r.entr, r.dup ? "\nOther PL_ triggers share this entrance number." : "");
    } else if (col == 3) {
        if (!r.al) { ImGui::SetTooltip("No dev-hub alcove targets entrance %u.", (unsigned)r.entr); return; }
        ImGui::SetTooltip("Hub alcove TR_LoadLevel #%u -> entrance %u (%d alcove%s)\n%s\nd3 flags 0x%X%s%s%s", (unsigned)r.alIdx, (unsigned)r.entr, r.alN,
                          r.alN == 1 ? "" : "s", SwAlcoveWhyText(r.alWhy), (unsigned)r.alD3, (r.alD3 & 0x20) ? ": also refills health (0x20)" : "",
                          (r.alD3 & 0x08) ? ", sound banks of the target (0x08)" : "", (r.alD3 & 0x02) ? ", fade when walked into (0x02)" : "");
    } else if (col == 4) {
        if (SwViaAlcove(r))
            ImGui::SetTooltip("alcove: sends the alcove's own message 0x10 (TR_LoadLevel DoLoad, same-map branch), exactly what walking\n"
                              "into it does minus the fade-out. No life spent, no reload, no checkpoint commit.");
        else
            ImGui::SetTooltip("start: writes the game's teleport request [0x9159D0] = this start, the same write as the alcove's\n"
                              "DoLoad tail and the death respawn.%s%s", r.al ? " Alcove not used: " : "", r.al ? SwAlcoveWhyText(r.alWhy) : "");
    }
}

static void SwRequest(const SwRow& r, DWORD map, bool dangerOk) {
    memset(&g_sr, 0, sizeof(g_sr));
    g_sr.on = true;
    g_sr.t = r.t; g_sr.tVt = r.tVt; g_sr.sub = r.sub; g_sr.idx = r.idx; g_sr.entr = r.entr; g_sr.map = map;
    g_sr.viaAl = SwViaAlcove(r);
    g_sr.confirmedDanger = dangerOk;
    g_sr.when = GetTickCount();
    g_swDangerT = 0;
    _snprintf_s(g_sr.name, sizeof(g_sr.name), _TRUNCATE, "entrance %u (start #%u)", (unsigned)r.entr, (unsigned)r.idx);
    GPLog("player: section warp requested (%s, %s path), confirmed%s", g_sr.name, g_sr.viaAl ? "alcove" : "start",
          dangerOk ? " (also the level exit / killzone at the start)" : "");
}

void GPSectionWarpDraw() { // Level tab
    ImGui::SeparatorText("Section warp");
    if (!GPFeatureOk(GF_SECWARP)) { ImGui::TextColored(kBadC, "Section warp refused: %s", GPFeatureWhy(GF_SECWARP)); return; }
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) { ImGui::TextColored(kDimC, "Only in a level (playing or paused)."); return; }
    const UiView& v = View();
    const float sc = GPOverlayScaleNow();
    const DWORD now = GetTickCount(), map = Rd(kMapHash);
    if (g_swUi.map != map || !g_swUi.built || (!g_swHover && now - g_swUi.built > 1500)) {
        SwScanSEH(&g_swUi);
        g_swUi.map = map;
        g_swUi.built = now ? now : 1;
    }
    const SwList& L = g_swUi;
    if (L.nHub)
        ImGui::Text("Dev hub: start #%u at (%.1f, %.1f, %.1f), %d alcoves; %d lead to sections listed below%s", (unsigned)L.hubIdx,
                    L.hubPos[0], L.hubPos[1], L.hubPos[2], L.hubAlc, L.nAlc, L.nHub > 1 ? " (more hubs: see e0 rows)" : "");
    else
        ImGui::TextColored(kDimC, "No dev hub in this map (no entrance-0 start with %d+ teleports within 6 m): start-point warps only.", kHubMin);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Eurocom dev hubs: a white room at the entrance-0 start, ringed by teleport alcoves (same-map TR_LoadLevel)\n"
                          "to each section's start. 18 of the 27 campaign maps have one (m_04a 'Area 05 Roof' has no teleporter).");
    const char* gate = SwGateUi(v);
    GPLock lk;
    const bool haveLk = GPLockGet(&lk);
    const float rowH = ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
    const float h = rowH * 9.0f + ImGui::GetStyle().CellPadding.y * 2.0f; // header + 8 rows, fixed: nothing below moves
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    bool hov = false;
    if (ImGui::BeginTable("##swtab", 6, tf, ImVec2(0.0f, h))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("##sww", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Really?").x + ImGui::GetStyle().FramePadding.x * 2.0f);
        ImGui::TableSetupColumn("Entrance", ImGuiTableColumnFlags_WidthFixed, 80.0f * sc);
        ImGui::TableSetupColumn("Start", ImGuiTableColumnFlags_WidthFixed, 80.0f * sc);
        ImGui::TableSetupColumn("Alcove", ImGuiTableColumnFlags_WidthFixed, 64.0f * sc);
        ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthFixed, 56.0f * sc);
        ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (int i = 0; i < L.n; i++) {
            const SwRow& r = L.r[i];
            ImGui::PushID((int)(((DWORD)r.slot << 16) | r.idx)); // record identity: stable while the map is loaded
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // the TICK re-arms this row's "Really?" when the start lies in a level exit / killzone (ProcessSection): that click
            // confirms the danger too; a fresh first click (the user's own arm) never does
            const bool wasArmed = GPConfirmArmedOp(r.t) == GPKEY_SECWARP;
            const bool dangerArmed = wasArmed && g_swDangerT == r.t && GetTickCount() - g_swDangerTick < 3000;
            if (GPConfirmButton("Warp", gate ? gate : "", GPKEY_SECWARP, r.t)) SwRequest(r, L.map, dangerArmed);
            else if (!wasArmed && GPConfirmArmedOp(r.t) == GPKEY_SECWARP) g_swDangerT = 0;
            if (!gate && ImGui::IsItemHovered() && dangerArmed)
                ImGui::SetTooltip("The start is inside a level exit or killzone (the warp line names it). This click warps anyway, and the\n"
                                  "respawn point moves there with you.");
            else if (!gate && ImGui::IsItemHovered() && !wasArmed)
                ImGui::SetTooltip("Two clicks. The game's own teleport to this start: it also moves your RESPAWN POINT here (no save)\n"
                                  "and runs the start's onteleporting script, if any. Undo jump (Target tab) goes back, not the respawn point.\n"
                                  "A start inside a level exit or killzone asks once more (Settings > Player > JumpConfirmDanger).");
            ImGui::TableSetColumnIndex(1);
            if (r.hub) ImGui::TextColored(kGoodC, "e%u hub", (unsigned)r.entr);
            else if (r.dup) ImGui::Text("e%u (+%d)", (unsigned)r.entr, r.dup);
            else ImGui::Text("e%u", (unsigned)r.entr);
            SwRowTooltips(r, 1);
            ImGui::TableSetColumnIndex(2);
            char sl[32];
            _snprintf_s(sl, sizeof(sl), _TRUNCATE, "#%u%s###sws", (unsigned)r.idx, r.disabled ? " off" : "");
            if (ImGui::Selectable(sl, haveLk && lk.t == r.t, 0, ImVec2(52.0f * sc, 0.0f))) GPLockSet(r.t, NULL);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Click: focus this start (Target tab: Details, Jump to).");
                if (g_gp.hoverPreview && g_gpOpen) GPHighlightPreview(r.t);
            }
            if (r.hzN) {
                ImGui::SameLine();
                ImGui::TextColored(kWarnC, "!");
                if (ImGui::IsItemHovered()) {
                    char t[200];
                    size_t n = 0;
                    t[0] = 0;
                    for (int k = 0; k < r.hzN && k < 3; k++) {
                        const int w = _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, "%s%s #%u (%s)", k ? ", " : "", GPTrigTypeName(r.hzTy[k]),
                                                  (unsigned)r.hzIdx[k], DangerWord(r.hzTy[k]));
                        if (w > 0) n += (size_t)w;
                    }
                    ImGui::SetTooltip("The start lies in the outer sphere of: %s%s\nThat volume fires when you land (a checkpoint may save / set the "
                                      "respawn point). The warp's result line names what the exact volume test found.", t, r.hzN > 3 ? ", ..." : "");
                }
            }
            ImGui::TableSetColumnIndex(3);
            if (!r.al) ImGui::TextDisabled("-");
            else if (r.alWhy == SWA_OK) ImGui::TextColored(kGoodC, "#%u", (unsigned)r.alIdx);
            else ImGui::TextColored(kWarnC, "#%u no", (unsigned)r.alIdx);
            SwRowTooltips(r, 3);
            ImGui::TableSetColumnIndex(4);
            if (SwViaAlcove(r)) ImGui::TextColored(kGoodC, "alcove");
            else ImGui::TextUnformatted("start");
            SwRowTooltips(r, 4);
            ImGui::TableSetColumnIndex(5);
            if (v.rc == 1) {
                const float dx = r.pos[0] - v.c.pos[0], dy = r.pos[1] - v.c.pos[1], dz = r.pos[2] - v.c.pos[2];
                ImGui::Text("%6.1f m", sqrtf(dx * dx + dy * dy + dz * dz));
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::PopID();
        }
        if (!L.n) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            if (L.why[0]) ImGui::TextColored(kBadC, "%s", L.why);
            else ImGui::TextDisabled("No PL_StartPoint in the live trigger list.");
        }
        hov = ImGui::IsWindowHovered(); // the table's scrolling child
        ImGui::EndTable();
    }
    g_swHover = hov;
    if (L.nOther) { // one line, always the same height
        char t[256];
        size_t n = 0;
        t[0] = 0;
        for (int i = 0; i < L.nOther; i++) {
            const SwOther& o = L.o[i];
            const int w = o.noStart ? _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, "%s#%u -> e%u (no live start)", i ? ", " : "", (unsigned)o.idx, (unsigned)o.entr)
                                    : _snprintf_s(t + n, sizeof(t) - n, _TRUNCATE, "%s#%u -> 0x%08X e%u", i ? ", " : "", (unsigned)o.idx, (unsigned)o.map, (unsigned)o.entr);
            if (w <= 0) break;
            n += (size_t)w;
        }
        ImGui::TextColored(kDimC, "Hub alcoves not offered: %s", t);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("These alcoves lead to another map file (a full level load: inventory snapshot, maybe lives / checkpoint commit)\n"
                              "or to an entrance with no live start point. Section warp stays inside the loaded map.");
    } else {
        ImGui::TextColored(kDimC, "Hub alcoves not offered: -");
    }
    if (L.trunc) { ImGui::SameLine(); ImGui::TextColored(kWarnC, "(list capped: alcoves are not used)"); }
    if (g_secw.on) ImGui::TextColored(kWarnC, "warp: on the way to %s...", g_secw.name);
    else if (g_smsg[0]) ImGui::TextColored(KindColor(g_smsgKind), "warp: %s", g_smsg);
    else ImGui::TextColored(kDimC, "warp: -");
}

// ============================================================================================
// v1.6 (proxy v9.4) MCP link (gpig_rpc.cpp): the same requests as the Target tab's lock-row buttons (Jump to / Force /
// Undo jump) and the Player tab's Noclip button, with the buttons' gates (View() without ImGui) and the v1.5 lock rule:
// Jump to / Force act on the LOCKED target only, Force only while the lock row offers it (no safe floor, 15 s). One request
// at a time; the TICK runs it (ProcessJump / ProcessNoclipReq claim the MCP call and report). A danger at the landing spot
// arms the app-wide two-click slot (the button's "Really?") and is answered confirm_required. Main thread (the RPC drain).
// ============================================================================================
static_assert(GPJ_TARGET == JK_TARGET && GPJ_FORCE == JK_FORCE && GPJ_UNDO == JK_UNDO, "gpig_rpc.h GPJ_* must equal JK_*");
static const char* ApiJumpGate() { // = View().jumpWhy without the ImGui frame cache; NULL = allowed
    static char buf[160];
    if (!GPFeatureOk(GF_JUMPTO)) return GPFeatureWhy(GF_JUMPTO);
    if (g_nc.state == NC_EXIT || g_nc.state == NC_LOST) return "noclip is ending: jump after it";
    if (g_jr.kind || g_sr.on) return "a jump or section warp is waiting for the next game tick";
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    char gb[96];
    const char* why = GateWhy(c, g_nc.state == NC_ON ? G_JUMP_FLYING : G_JUMP, gb, sizeof(gb));
    if (!why || !why[0]) return NULL;
    strcpy_s(buf, sizeof(buf), why);
    return buf;
}
const char* GPPlayerJumpRequest(int kind, const GPLock* lk, bool confirmed) {
    if (GetCurrentThreadId() != g_mainTid) return "not on the main thread";
    if (kind != JK_TARGET && kind != JK_FORCE && kind != JK_UNDO) return "bad jump kind";
    if (kind == JK_UNDO && !g_undoN) return "nothing to undo";
    if (kind != JK_UNDO) {
        if (!lk || !lk->t) return "no focus: focus the target first (focus.set)";
        if (!GPLockIs(lk->t, lk->tVt, lk->sub, lk->idx)) return "the target is not the focused target (focus.set first)"; // v1.5 lock rule
        if (kind == JK_FORCE && !(g_forceT == lk->t && GetTickCount() - g_forceTick < 15000))
            return "Force is offered only after Jump to found no safe floor next to the focus target (15 s)";
        if (kind == JK_FORCE && !confirmed) return "Force is always two clicks (confirm)";
    }
    if (const char* why = ApiJumpGate()) return why;
    RequestJump(kind, kind == JK_UNDO ? NULL : lk, confirmed);
    g_jr.rpcId = GPRpcEnqueueId();
    return NULL;
}

const char* GPPlayerNoclipRequest(int want) {
    static char buf[160];
    if (GetCurrentThreadId() != g_mainTid) return "not on the main thread";
    if (!GPFeatureOk(GF_NOCLIP)) return GPFeatureWhy(GF_NOCLIP);
    if (g_ncReq) return "a noclip request is already waiting for the next game tick";
    const int w = want ? want : (g_nc.state == NC_ON ? 2 : 1);
    if (w == 2) {
        if (g_nc.state != NC_ON) return "noclip is not on";
        g_ncReq = 2;
        g_ncReqTick = GetTickCount();
        g_ncReqRpc = GPRpcEnqueueId();
        NMsg(MK_INFO, false, "Noclip: leaving (%s)", C()->noclipExit ? "drop to the floor below" : "back to where it started");
        return NULL;
    }
    if (g_nc.state != NC_OFF) return "noclip is already on or ending";
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    char gb[96];
    const char* why = rc < 0 ? "player unreadable" : rc == 0 ? "no controlled character" : GateWhy(c, G_NOCLIP, gb, sizeof(gb));
    if (why && why[0]) { strcpy_s(buf, sizeof(buf), why); return buf; }
    g_ncReq = 1;
    g_ncReqTick = GetTickCount();
    g_ncReqRpc = GPRpcEnqueueId();
    return NULL;
}

// Drive RDV (gpig_rdv.cpp) attach gate: the Jump-to gates plus the noclip control-lock check, noclip off, no jump / warp /
// noclip request waiting, and missiles on foot not painting or firing (the RDV paint would take the launcher).
const char* GPPlayerRdvGate(char* buf, size_t cap) {
    if (g_nc.state != NC_OFF) return "noclip is on: leave noclip first";
    if (const char* w = GPMissileBlockWhy()) return w;
    if (g_ncReq) return "a noclip request is waiting for the next game tick";
    if (g_jr.kind || g_sr.on) return "a jump or section warp is waiting for the next game tick";
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    const char* why = GateWhy(c, G_JUMP, buf, cap);
    if (why && why[0]) return why;
    if (c.lockCount) return "the game holds the player controls (cutscene or script)"; // = the G_NOCLIP lock gate
    return NULL;
}

// Leave the game's own RDV (gpig_rdv.cpp): flow 3, nothing pending in the game flow manager, no control lock, no jump /
// warp / noclip request waiting (the Jump-to gates refuse inside an RDV, so they do not apply).
const char* GPPlayerRdvLeaveGate() {
    if (g_ncReq) return "a noclip request is waiting for the next game tick";
    if (g_jr.kind || g_sr.on) return "a jump or section warp is waiting for the next game tick";
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    if (c.flow != 3) return "only while playing (game flow 3)";
    if (!c.gfmIdle) return "a level change, teleport, cutscene or movie is pending";
    if (c.lockCount) return "the game holds the player controls (cutscene or script)";
    return NULL;
}

// Missiles on foot (gpig_missile.cpp): GateWhy G_MISSILE plus noclip off and no jump / warp / noclip request waiting.
const char* GPPlayerMissileGate(char* buf, size_t cap) {
    if (g_nc.state != NC_OFF) return "noclip is on: leave noclip first";
    if (g_ncReq) return "a noclip request is waiting for the next game tick";
    if (g_jr.kind || g_sr.on) return "a jump or section warp is waiting for the next game tick";
    PCtx c;
    const int rc = ReadCtxSEH(&c);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    const char* why = GateWhy(c, G_MISSILE, buf, cap);
    return why && why[0] ? why : NULL;
}

void GPPlayerApiGet(GPPlayerApiState* out) {
    memset(out, 0, sizeof(*out));
    out->jumpPending = g_jr.kind != JK_NONE || g_sr.on; // v1.6: a section warp waiting blocks a jump too
    out->ncPending = g_ncReq != 0;
    out->undoN = g_undoN;
    out->ncState = g_nc.state;
    strcpy_s(out->jmsg, sizeof(out->jmsg), g_jmsg);
    strcpy_s(out->nmsg, sizeof(out->nmsg), g_nmsg);
    out->jmsgKind = g_jmsgKind;
    out->nmsgKind = g_nmsgKind;
}

// ---- v9.5 spcore begin ---- placement helpers for the spawner (gpig_spawn.cpp): the same floor probe, zone lookup and danger scan the
// Jump to plan uses; no behaviour change. TICK only (engine calls); each has its own SEH frame.
bool GPFloorProbe(float x, float top, float z, float depth, float* floorY) {
    __try {
        return FloorProbe(x, top, z, depth, floorY);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
DWORD GPZoneOf(const float* pos4) {
    __try {
        return ZoneOf(pos4);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xFFFF;
    }
}
int GPDangerScan(const float* d4, char* text, size_t cap) {
    if (cap) text[0] = 0;
    DangerRes dr;
    __try {
        DangerScan(d4, &dr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    if (cap) strncpy_s(text, cap, dr.text, _TRUNCATE);
    return dr.worst;
}
// ---- v9.5 spcore end ----
