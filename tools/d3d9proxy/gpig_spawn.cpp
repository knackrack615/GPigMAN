// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN (proxy v9.5 spcore): the spawner. Runtime-verified lines:
// (message 0x75 on a never-spawned placed MO makes the body only, a killed MO answers r = 3, the parent chain TR_Distance -> squad
// decides its behaviour). Generated data: gpig_spawntab.h (included in THIS translation unit only).
//   * Spawn by class: CreateMonsterTrigger 0x42DBB0 (dynamic MO trigger, +0xF4 = 1e6) -> data / look / squad -> message 0x75 (the
//     engine's own body creation) -> the new body is focused. Variants come from the generated class table (defaults and
//     sentinels), the placed triggers of this level ("as placed #idx": a clean copy) and engine switch values (Blender liquid
//     0x53FFB0, Berserk +0x164 / +0x165).
//   * Duplicate (engine clone vt[15] 0x42E850) and Copy (clean) of the focused enemy; Copy here of a bodyless placed one.
//   * Placed enemies that have no body: a live replica of the MO wake vt[6] 0x42E970 names the first gate ("waiting: box", "killed",
//     "template" ...) with the generated enabler chain; Spawn now (0x75), Enable (0x22), Respawn (0xBB then 0x75: killed ones),
//     Open box (0x41080004), Wake squad (0x22), Start wave, Spawn group (anchored on the focus), Put back.
//   * Records (64): our own spawns and early spawns, re-validated every few frames; Despawn (0x21 + reap bits, never 0x79: it
//     respawns at once) and Put back (0x21, wait for the body, restore gf bit0 / bit14 and +0xF4); Despawn all, 4 per tick.
// Threads: the UI frame and the MCP handlers only READ and queue (GPSpawnRequest / SpQueue); every write and engine call runs in
// GPSpawnTick (TickBody after the core drain, flow 3, main thread, own SEH frame), at most one job step per tick, one message per
// trigger per tick through GPObjSendNow (hard gates, limiter, onmessage busy check, exact SendMessage 0x46D660 replica).
// Master switch [Spawn] Enabled (default 0): readouts always show, every action says "Settings > Spawn". A level epoch (flows 2 / 7 /
// 0xA / 0xB, a map change or a new Darwin item) drops every record and cancels the jobs (design 10 M5: a reload frees and reuses
// trigger addresses). Hard blocks are PROVEN crash sites only (gpig_spawntab.h evidenceVA, signatures SP_Crash*): ElectricShaver /
// Iron / AirFreshener without their squad parent, ZombieComputer without any parent, Duplicate of a SatelliteDish (dangling
// OB_Shield link, 0x42F6E4). Everything else is the two-click "Really?" with the reason.
// Labels: VERIFIED = engine VA / live read named in the design or memory; INFERRED = reasoned from verified facts; UNKNOWN = open,
// with the probe in the v9.5 spcore report. Not run in game when written.
#include "gpig_internal.h"
#include "gpig_rpc.h" // GPRpcEnqueueId / GPRpcClaim / GPRpcOnReqDone: the MCP call that queued a request
#include "gpig_imgui.h"
#include "gpig_trigtypes.h"
#include "gpig_spawntab.h" // generated: include in THIS translation unit only
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

static_assert(kGPSpBuildTs == 0x4A27C5EFu, "gpig_spawntab.h is for another exe build");
static_assert(kGPSpGenVer >= 1u, "gpig_spawntab.h gen ver 1 needed");

// ============================================================================================
// Engine addresses (2009-06-04 Steam build; gpig_sigs.h SP_* / JT_* / F_* entries, features GF_SPAWN*)
// ============================================================================================
static const DWORD kEnv = 0x00912AA8, kMapHash = 0x008FC8C4, kPlayerItem = 0x00912AA4, kDarwinItem = 0x009128DC;
static const DWORD kCamFocus = 0x0091256C;     // XApp focus (camera): 0x42E983 range test origin, 3 floats
static const DWORD kObjTable = 0x0091385C;     // object-state table {entries, count}; entry {u16 key, u16 value}
static const DWORD kTypeTable = 0x008F9578;    // 174 rows x 16 B: {family, subtype, ...} (design 3.2: live class check)
static const DWORD kEnvList = 0x00912B6C;      // XItemEnv trigger list: node = t+4
static const DWORD kPad = 0x009905CC;          // XGamePad: aim ray origin +0x2774, direction +0x2780 (the picker's ray)
static const DWORD kCutscene[3] = {0x00911B50, 0x00911B52, 0x00911B53}; // 0x42EA6C: [50] && ![52] && ![53] defers wakes
static const DWORD kGfmCut = 0x009159CC, kGfmTp = 0x009159D0;           // GFM idle: both 0 (as Jump to)
static const DWORD kMsgBase = 0x41080000;
static const DWORD M_SPAWN = 0x41080075, M_ENABLE = 0x41080022, M_DISABLE = 0x41080021, M_ALLOW = 0x410800BB, M_OPENBOX = 0x41080004;
static const DWORD kMoFamily = 0x1E000002, kSquadFamily = 0x1E00000E;
static const DWORD kCloneStd = 0x0042EB30, kCloneDish = 0x0042F680;     // MO vt[15] (SP_MOClone / SP_DishClone)
static const DWORD kVt1Std = 0x0042D830;                                // XTrigger vt[1] default asset request
static const float kBigR2 = 1.0e6f;                                     // +0xF4 of a dynamic trigger (0x42D8F0; OB_Cutscene 0x418E30)
enum { SP_MAXREC = 64, SP_MAXANC = 16 };

typedef DWORD(__cdecl* CreateMonster_t)(DWORD sub, const float* pos4, const float* rot4);                 // 0x42DBB0
typedef DWORD(__fastcall* TrigClone_t)(DWORD src, DWORD edx);                                             // vt[15], plain ret
typedef void(__fastcall* TrigSetV_t)(DWORD t, DWORD edx, const float* v4);                                // 0x4091A0 / 0x40E9F0, ret 4
typedef void*(__cdecl* GameNew_t)(DWORD size, DWORD flags);                                               // 0x6057A9
typedef void(__fastcall* ListAppend_t)(DWORD list, DWORD edx, void* node, DWORD obj);                     // 0x6147A6, ret 8
typedef void(__fastcall* ListRemove_t)(DWORD list, DWORD edx, DWORD node);                                // 0x61464F, ret 4
typedef void(__fastcall* TrigPreload_t)(DWORD t, DWORD edx, DWORD load);                                  // 0x41F000 thiscall(t; bool), ret 4
typedef bool(__fastcall* ZoneQ_t)(void* env, void* edx, DWORD zoneWord);                                  // 0x60D0EC / 0x60D07A, ret 4
typedef void(__fastcall* RayCtor_t)(void* buf, void* edx);                                                // 0x4B8220
typedef void(__fastcall* RayCast_t)(void* buf, void* edx, const float* start4, const float* disp4, DWORD flags, DWORD a4, DWORD a5,
                                    DWORD a6, DWORD a7, DWORD a8);                                        // 0x4B7F10, ret 0x20
typedef void(__fastcall* RayDtor_t)(void* buf, void* edx);                                                // 0x4B81A0
static const CreateMonster_t GameCreateMonster = (CreateMonster_t)0x0042DBB0;
static const TrigSetV_t GameSetPos = (TrigSetV_t)0x004091A0, GameSetRot = (TrigSetV_t)0x0040E9F0;
static const GameNew_t GameNew = (GameNew_t)0x006057A9;
static const ListAppend_t GameListAppend = (ListAppend_t)0x006147A6;
static const ListRemove_t GameListRemove = (ListRemove_t)0x0061464F;
static const ZoneQ_t GameZoneActive = (ZoneQ_t)0x0060D0EC, GameZoneLoaded = (ZoneQ_t)0x0060D07A;
static const TrigPreload_t GameTrigPreload = (TrigPreload_t)0x0041F000; // SP_TrigPreload
static const RayCtor_t GameRayCtor = (RayCtor_t)0x004B8220;
static const RayCast_t GameRayCast = (RayCast_t)0x004B7F10;
static const RayDtor_t GameRayDtor = (RayDtor_t)0x004B81A0;

static const ImVec4 kWarnC(1.0f, 0.82f, 0.30f, 1.0f), kBadC(1.0f, 0.45f, 0.40f, 1.0f), kGoodC(0.45f, 1.0f, 0.45f, 1.0f),
    kDimC(0.65f, 0.65f, 0.65f, 1.0f);

// ============================================================================================
// Pure readers. Callers hold an SEH frame (every Sp*SEH / job step below does).
// ============================================================================================
static inline BYTE Rb(DWORD a) { return *(const volatile BYTE*)a; }
static inline WORD Rw(DWORD a) { return *(const volatile WORD*)a; }
static inline float Rf(DWORD a) { return *(const volatile float*)a; }
static inline void Wd(DWORD a, DWORD v) { *(volatile DWORD*)a = v; }
static inline void Wf(DWORD a, float v) { *(volatile float*)a = v; }
static bool InText(DWORD p) { return p >= 0x00401000 && p < 0x006F2000; }
static bool KeyValid(DWORD key) { return (key & 0xFFFF0000) == 0x42000000 && (key & 0xFFFF) != 0; }
static int ObjStateRead(DWORD key) { // replica of 0x476CC0(key, 0)
    if (!KeyValid(key)) return -1;
    const DWORD entries = Rd(kObjTable), n = Rd(kObjTable + 4);
    if (!entries || n > 0x2000) return 0;
    for (DWORD i = 0; i < n; i++) if (Rw(entries + 4 * i) == (WORD)(key & 0xFFFF)) return Rw(entries + 4 * i + 2);
    return 0;
}
static int32_t ObjStateKeyVal(uint32_t key) { // GPSpGuardsHold callback: live state key value (0 when unset); own SEH (the UI frame calls it)
    __try {
        const DWORD entries = Rd(kObjTable), n = Rd(kObjTable + 4);
        if (!entries || n > 0x2000) return 0;
        for (DWORD i = 0; i < n; i++) if (Rw(entries + 4 * i) == (WORD)(key & 0xFFFF)) return (int32_t)Rw(entries + 4 * i + 2);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}
static bool SquadOk(DWORD t, DWORD sub) { // 0x540070 replica: parent [t+0x94] of family 0x1E00000E with that subtype
    const DWORD p = Rd(t + 0x94);
    return p >= 0x10000 && Rd(p + 0x100) == kSquadFamily && Rd(p + 0x104) == sub;
}
static bool BodyOf(DWORD t, DWORD* item) { // [t+0xE8] with its back pointer [item+0x14C] == t (as the Jump / focus code)
    const DWORD it = Rd(t + 0xE8);
    const bool ok = it >= 0x10000 && Rd(it + 0x14C) == t;
    if (item) *item = ok ? it : 0;
    return ok;
}

// ============================================================================================
// Session state (main thread only: the UI frame, the Present hook and the TICK run on the game's main thread)
// ============================================================================================
enum { SK_NONE = 0, SK_CLASS, SK_CLEAN, SK_EXACT, SK_PLACED, SK_GROUP };            // record kinds
enum { ROP_NONE = 0, ROP_DESPAWN, ROP_PUTBACK };                                     // pending record op
struct SpRec {
    bool used, gone, killed, started;      // started: the first body was seen (a spawn that never made one logs it once)
    int kind, cls, rop, ropPhase, ropTries;
    DWORD serial, t, tVt, sub, map, tBorn, tRop, item, bodyWait;
    WORD idx, srcIdx;
    DWORD gf0, st0; float r20;             // PLACED: gf / state / +0xF4 before the early spawn
    DWORD goneTick;
    char name[48], goneWhy[48], state[72]; float dist; bool frozen;
    DWORD rpcId; bool rpcClaimed; char opText[120]; // v9.5 spmcp: the MCP call that queued the pending op (claimed by the TICK), last op line
    bool opMcp;                            // v9.5 fix: the latest op was queued by an assistant call (Action log source of its later lines)
};
static SpRec g_rec[SP_MAXREC];
static DWORD g_recSerial = 0;
static DWORD g_epoch = 1, g_epochMap = 0, g_epochDarwin = 0;
static int g_lastFlow = -1;
static bool g_spInit = false;               // first-use init done (log line, class table check)
static DWORD g_spCurT = 0;                  // the trigger a step created / operates on: a step that faults reaps it (design 10 m7)
static bool g_spFault = false;              // a step faulted: the spawner is off for the rest of the session
static char g_lastText[200] = "";           // last job result line (Level section status)
static int g_lastKind = 0;                  // 0 info, 1 good, 2 warn, 3 bad

static bool SpOn() { return ProxyCfg()->spawnEnabled != 0; }
static void SpLast(int kind, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_lastText, sizeof(g_lastText), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_lastKind = kind;
    GPObjLogLineTag("spawn", "%s", g_lastText); // the Target tab's Action log + gforce_fix.log ("spawn: ..."), one line
    if (kind >= 2) GPLogFlush();
}

// ============================================================================================
// Generated tables: trust, live class checks
// ============================================================================================
// Fail closed (spgen interface 5.3): the generated verdicts rest on five evidence sites. Any mismatch = untrusted.
static bool SpVerdictsTrusted() {
    static int s = -1;
    if (s < 0) {
        s = (GPSigOk("SP_CrashShaver") && GPSigOk("SP_CrashIron") && GPSigOk("SP_CrashFreshener") && GPSigOk("SP_CrashZombie") &&
             GPSigOk("SP_GuardCPUFan")) ? 1 : 0;
    }
    return s == 1;
}
DWORD GPSpawnHardNeed(int typeIdx, bool* anyParent) {
    if (anyParent) *anyParent = false;
    if (!SpVerdictsTrusted()) { // untrusted tables: the conservative fallback list (squad-bound incl. CPUFan) + the Zombie parent
        switch (typeIdx) {
        case 126: return 0x1F0000FC;
        case 83: return 0x1F0000A2;
        case 72: return 0x1F0000BC;
        case 111: return 0x1F0000BF;
        case 133: if (anyParent) *anyParent = true; return 0x1F0000A2;
        }
        return 0;
    }
    const GPSpClass* c = GPSpClassByType(typeIdx);
    if (!c || !GPSpIsHardBlock(c)) return 0;
    if (anyParent) *anyParent = c->verdict == SPV_PARENT_BLOCK;
    return c->squadSub;
}
DWORD GPSpawnCrashVA(int typeIdx) { // ---- v9.5 fix ---- objact's wake gate text: the evidence VA (only while its signature matched)
    if (!SpVerdictsTrusted()) return 0;
    const GPSpClass* c = GPSpClassByType(typeIdx);
    return c && GPSpIsHardBlock(c) ? c->evidenceVA : 0;
}

static signed char g_clsOk[40];             // 1 = live class row matches the generated one, 0 = mismatch, -1 = not checked yet
static_assert(sizeof(g_clsOk) / sizeof(g_clsOk[0]) >= 40, "kGPSpClassN <= 40");
static bool SpClassLiveOkSEH(const GPSpClass& c) { // type-table row {0x1E000002, sub}, trigger vtable -> type index, vt[1] / [15] / [16]
    __try {
        const DWORD row = kTypeTable + 16u * c.typeIdx;
        if (Rd(row) != kMoFamily || Rd(row + 4) != c.sub) return false;
        if (GPTrigTypeFromVt(c.vt) != (int)c.typeIdx) return false;
        return Rd(c.vt + 4) == c.vt1 && Rd(c.vt + 15 * 4) == c.vt15 && Rd(c.vt + 16 * 4) == c.vt16;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static void SpInitOnce();
static bool SpClassOk(int cls) {
    if (cls < 0 || cls >= kGPSpClassN || cls >= 40) return false;
    SpInitOnce(); // fills g_clsOk with "not checked" before the first lookup
    if (g_clsOk[cls] < 0) {
        g_clsOk[cls] = SpClassLiveOkSEH(kGPSpClass[cls]) ? 1 : 0;
        if (!g_clsOk[cls]) GPLog("spawn: class %s: type-table row / trigger vtable / vt[1,15,16] do not match gpig_spawntab.h: not offered", kGPSpClass[cls].name);
    }
    return g_clsOk[cls] == 1;
}
static int SpClassOfVt(DWORD vt) {
    for (int i = 0; i < kGPSpClassN; i++) if (kGPSpClass[i].vt == vt) return i;
    return -1;
}
static const char* SpNice(const GPSpClass& c) { // msc_chrctr display name of a constant-charId class ("" = none)
    if (!c.charId) return "";
    const char* n = GPEnemyChrName(c.charId);
    return n ? n : "";
}
static void SpInitOnce() {
    if (g_spInit) return;
    g_spInit = true;
    memset(g_clsOk, 0xFF, sizeof(g_clsOk));
    const ProxyConfig* pc = ProxyCfg();
    GPLog("spawn: Enabled=%u Placement=%u MaxAlive=%u KeepWhenAreaUnloads=%u; tables gen ver %u (%d classes, %d placed rows); verdict evidence %s; core %s%s",
          pc->spawnEnabled, pc->spawnPlacement, pc->spawnMaxAlive, pc->spawnKeepZone, (unsigned)kGPSpGenVer, kGPSpClassN, kGPSpPendN,
          SpVerdictsTrusted() ? "ok" : "MISMATCH (spawner refuses; hard gates use the fallback list)",
          GPFeatureOk(GF_SPAWN) ? "ok" : "refused: ", GPFeatureOk(GF_SPAWN) ? "" : GPFeatureWhy(GF_SPAWN));
}

// ============================================================================================
// Live facts of one trigger (SEH inside; everything downstream is pure)
// ============================================================================================
struct SpAnc { DWORD t, fam, sub, state, gf; WORD idx; int type; bool container; };
struct SpFacts {
    bool ok;
    DWORD t, vt, sub, fam, state, gf, tf, item, parent, key; int type, cls; WORD idx, zone;
    bool body, dyn, dead, awake, isMO, tmpl, camOk, cutscene, zoneKnown, zoneAct, zoneLoad;
    int stored;                              // object-state table value under d3 (-1 = no key)
    float pos[3], r2, dCam2;
    int nAnc, firstAsleep;                   // firstAsleep: index of the first ancestor that is asleep / dead (-1 = none)
    SpAnc anc[SP_MAXANC];
    DWORD d[16];
    DWORD links[7];
};

static int SpTypeOf(DWORD vt) { return GPTrigTypeFromVt(vt); }
static bool IsAreaType(int ty) { return ty == 3 || ty == 43 || ty == 130 || ty == 30; } // TR_Distance / Action / Object / TR_Visible
static const char* AncKindName(const SpAnc& a) {
    if (a.fam == kSquadFamily) return "squad";
    if (a.container) return "box";
    if (IsAreaType(a.type)) return "area";
    return "parent";
}

static bool SpTemplate(DWORD t) { // 0x42EAC0: byte +0x144, or a child 0x1F0000DE (array +0x13C) / 0x1F00009C (array +0x164)
    if (Rb(t + 0x144)) return true;
    int guard = 0;
    for (DWORD node = Rd(t + 0x8C); node && guard < 64; node = Rd(node + 4), guard++) {
        const DWORD c = Rd(node + 8);
        if (c < 0x10000) continue;
        const DWORD sub = Rd(c + 0x104);
        if (sub == 0x1F0000DE || sub == 0x1F00009C) return true;
    }
    return false;
}

static int SpReadFacts(DWORD t, SpFacts* f) { // 1 = ok, 0 = unreadable / not a trigger, -1 = exception
    __try {
        memset(f, 0, sizeof(*f));
        f->firstAsleep = -1;
        if (t < 0x10000 || (t & 3)) return 0;
        f->t = t; f->vt = Rd(t);
        f->type = SpTypeOf(f->vt);
        if (f->type < 0) return 0;
        f->sub = Rd(t + 0x104); f->fam = Rd(t + 0x100); f->state = Rd(t + 0x110); f->gf = Rd(t + 0x10C); f->tf = Rd(t + 0x108);
        f->idx = Rw(t + 0x134); f->zone = Rw(t + 0xE4); f->parent = Rd(t + 0x94);
        f->dyn = (f->state & 0x80000) != 0; f->dead = (f->state & 2) != 0; f->awake = (f->state & 1) != 0;
        f->isMO = f->fam == kMoFamily && GPIsMOType(f->type);
        f->cls = f->isMO ? SpClassOfVt(f->vt) : -1;
        f->body = BodyOf(t, &f->item);
        f->key = Rd(t + 0x18);
        f->stored = KeyValid(f->key) ? ObjStateRead(f->key) : -1;
        for (int k = 0; k < 3; k++) f->pos[k] = Rf(t + 0xA4 + 4 * (DWORD)k);
        f->r2 = Rf(t + 0xF4);
        for (int k = 0; k < 16; k++) f->d[k] = Rd(t + 0x0C + 4 * (DWORD)k);
        for (int k = 0; k < 7; k++) f->links[k] = Rd(t + 0x6C + 4 * (DWORD)k);
        if (f->isMO) f->tmpl = SpTemplate(t);
        const float fx = Rf(kCamFocus), fy = Rf(kCamFocus + 4), fz = Rf(kCamFocus + 8);
        f->camOk = fx == fx && fy == fy && fz == fz;
        if (f->camOk) {
            const float dx = fx - f->pos[0], dy = fy - f->pos[1], dz = fz - f->pos[2];
            f->dCam2 = dx * dx + dy * dy + dz * dz;
        }
        f->cutscene = Rb(kCutscene[0]) && !Rb(kCutscene[1]) && !Rb(kCutscene[2]);
        f->zoneKnown = false;
        static signed char s_zoneSigs = -1;
        if (s_zoneSigs < 0) s_zoneSigs = (GPSigOk("JT_IsZoneActive") && GPSigOk("SP_ZoneLoaded")) ? 1 : 0;
        if (f->zone != 0xFFFF && s_zoneSigs == 1) {
            // Accepted deviation from "engine calls run in the TICK" (brief rule 5): SpReadFacts also runs in the overlay frame and the
            // MCP handlers (main thread, under the caller's SEH). Both helpers only read (VERIFIED 0x60D0EC..0x60D122, 0x60D07A..0x60D0B0,
            // 0x60CDF4..0x60CE19: zone group [[env+0x14] + (zone>>8)*16 + 0xC], flag bytes +0x6A / +0x6B of the zone's 0x88 record).
            f->zoneKnown = true;
            f->zoneAct = GameZoneActive((void*)kEnv, 0, f->zone);
            f->zoneLoad = GameZoneLoaded((void*)kEnv, 0, f->zone);
        }
        DWORD p = f->parent;
        for (int i = 0; p >= 0x10000 && !(p & 3) && i < SP_MAXANC; i++) {
            SpAnc& a = f->anc[f->nAnc];
            a.t = p; a.fam = Rd(p + 0x100); a.sub = Rd(p + 0x104); a.state = Rd(p + 0x110); a.gf = Rd(p + 0x10C); a.idx = Rw(p + 0x134);
            a.type = SpTypeOf(Rd(p));
            a.container = GPObjIsContainer(p);
            if (f->firstAsleep < 0 && (!(a.state & 1) || (a.state & 2))) f->firstAsleep = f->nAnc;
            f->nAnc++;
            p = Rd(p + 0x94);
        }
        f->ok = true;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        f->ok = false;
        return -1;
    }
}

// ============================================================================================
// Reason replica (design 1.3 / 3.9, engine order; the first failing gate is the primary reason)
// ============================================================================================
enum { SR_NA = 0, SR_DEADTRIG, SR_SPAWNED, SR_TEMPLATE, SR_ANCESTOR, SR_DISABLED, SR_RANGE, SR_ZONE, SR_KILLED, SR_CUTSCENE, SR_SAVED, SR_NEXT };
struct SpReason {
    int code;
    char shortText[40], longText[360];
    DWORD ancT; WORD ancIdx; int ancType; char ancKind[8]; bool ancDisabled; // SR_ANCESTOR: the first asleep ancestor
};

static void SpEnablerText(const SpFacts& f, char* buf, size_t cap); // below

static void SpReasonOf(const SpFacts& f, SpReason* r) {
    memset(r, 0, sizeof(*r));
    if (!f.ok || !f.isMO) { r->code = SR_NA; return; }
    if (f.dead) { r->code = SR_DEADTRIG; strcpy_s(r->shortText, sizeof(r->shortText), "dead trigger"); strcpy_s(r->longText, sizeof(r->longText), "state bit 1: messages to it are dropped (0x46D66D)"); return; }
    if (f.body) { r->code = SR_SPAWNED; strcpy_s(r->shortText, sizeof(r->shortText), "spawned"); return; }
    if (f.tmpl) {
        r->code = SR_TEMPLATE; strcpy_s(r->shortText, sizeof(r->shortText), "template");
        strcpy_s(r->longText, sizeof(r->longText), "spawn template: its AI_SpawnController / TableLamp child clones it; it never gets a body itself (0x42EAC0): use Start wave");
        return;
    }
    if (f.firstAsleep >= 0) {
        const SpAnc& a = f.anc[f.firstAsleep];
        r->code = SR_ANCESTOR; r->ancT = a.t; r->ancIdx = a.idx; r->ancType = a.type; r->ancDisabled = (a.gf & 1) != 0;
        strcpy_s(r->ancKind, sizeof(r->ancKind), AncKindName(a));
        _snprintf_s(r->shortText, sizeof(r->shortText), _TRUNCATE, "waiting: %s", AncKindName(a));
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "parent #%u %s is %s%s: children update only under an awake parent (0x4722A1)",
                    (unsigned)a.idx, GPTrigTypeName(a.type), (a.state & 2) ? "dead" : "asleep", (a.gf & 1) ? " and disabled" : "");
        return;
    }
    if (f.gf & 1) {
        r->code = SR_DISABLED; strcpy_s(r->shortText, sizeof(r->shortText), "waiting: disabled");
        char en[240];
        SpEnablerText(f, en, sizeof(en));
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "disabled (gf bit 0, 0x42E973)%s%s", en[0] ? ": " : "", en);
        return;
    }
    if (f.camOk && f.dCam2 >= f.r2 && f.r2 < 3.0e38f) {
        r->code = SR_RANGE; strcpy_s(r->shortText, sizeof(r->shortText), "waiting: range");
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "%.0f m from the camera, wakes within %.0f m (0x42E983: camera focus, not Darwin)", sqrtf(f.dCam2), sqrtf(f.r2));
        return;
    }
    if (f.zone == 0xFFFF || (f.zoneKnown && !(f.zoneAct && f.zoneLoad))) {
        r->code = SR_ZONE; strcpy_s(r->shortText, sizeof(r->shortText), "waiting: zone");
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "zone 0x%04X %s (0x42EA26: active + loaded)", (unsigned)f.zone, f.zone == 0xFFFF ? "is outside every zone" : "is not loaded");
        return;
    }
    if (f.state & 0x1800) {
        r->code = SR_KILLED; strcpy_s(r->shortText, sizeof(r->shortText), "killed");
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "killed or removed this visit (state 0x%X%s): message 0x75 answers 3; Respawn = 0xBB then 0x75%s",
                    (unsigned)(f.state & 0x1800), (f.state & 0x800) ? " incl. 0x800" : "", f.stored == 2 ? "; stored dead as well (it is cleared)" : "");
        return;
    }
    if (f.cutscene) {
        r->code = SR_CUTSCENE; strcpy_s(r->shortText, sizeof(r->shortText), "waiting: cutscene");
        strcpy_s(r->longText, sizeof(r->longText), "a cutscene plays: the wake defers (0x42EA6C); message 0x75 does not");
        return;
    }
    if (f.stored == 2) {
        r->code = SR_SAVED; strcpy_s(r->shortText, sizeof(r->shortText), "saved dead");
        _snprintf_s(r->longText, sizeof(r->longText), _TRUNCATE, "stored as dead under key 0x%08X (0x42EA8B); message 0x75 ignores it", f.key);
        return;
    }
    r->code = SR_NEXT; strcpy_s(r->shortText, sizeof(r->shortText), "spawns next frame");
    strcpy_s(r->longText, sizeof(r->longText), "every wake gate passes: the engine spawns it itself on the next update");
}

// ---- generated enabler chain with live guard values (kGPSpEn / kGPSpGuard) ----
static const GPSpMap* SpMapNow() { return GPSpFindMap(Rd(kMapHash)); }
static void SpGuardText(const GPSpEn& e, char* buf, size_t cap) {
    buf[0] = 0;
    const GPSpGuard* g = GPSpEnGuards(&e);
    size_t n = 0;
    for (int i = 0; i < e.gN && n + 40 < cap; i++) {
        if (g[i].kind == SPG_STATE) {
            const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s0x%04X %s %d (live %d)", i ? ", " : "", (unsigned)(g[i].key & 0xFFFF),
                                      GPSpCmpText(g[i].cmp), (int)g[i].val, (int)ObjStateKeyVal(g[i].key));
            if (w > 0) n += (size_t)w;
        } else {
            const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%smessage 0x%X %s", i ? ", " : "", (unsigned)(g[i].val & 0xFFFF), GPSpCmpText(g[i].cmp));
            if (w > 0) n += (size_t)w;
        }
    }
}
static const char* HowName(int how) { return how >= 1 && how <= 6 ? kGPSpHowName[how] : "?"; }
// The Pend row of a live placed trigger, or NULL (dynamic / not in the table / class differs = stale row)
static const GPSpPend* SpPendOf(const SpFacts& f, bool* stale) {
    if (stale) *stale = false;
    if (!f.ok || f.dyn || !f.isMO) return NULL;
    const GPSpMap* m = SpMapNow();
    const GPSpPend* p = GPSpFindPend(m, f.idx);
    if (!p) return NULL;
    if (f.cls >= 0 && (int)p->cls != f.cls) { if (stale) *stale = true; return NULL; }
    return p;
}
static void SpEnablerText(const SpFacts& f, char* buf, size_t cap) {
    buf[0] = 0;
    bool stale = false;
    const GPSpPend* p = SpPendOf(f, &stale);
    if (stale) { strcpy_s(buf, cap, "(generated row stale: the running map data differs from the campaign EDB)"); return; }
    if (!p) return;
    if (p->hz & SPH_NO_ENABLER) { strcpy_s(buf, cap, "nothing in the extracted data enables it (never enabled / cut?)"); return; }
    if (p->mech != SPM_DIS && p->mech != SPM_PDIS && p->mech != SPM_NOEN) return;
    const GPSpEn* e = GPSpPendEn(p);
    size_t n = 0;
    for (int i = 0; e && i < p->enN && i < 3 && n + 60 < cap; i++) {
        char gt[120];
        SpGuardText(e[i], gt, sizeof(gt));
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s#%u by #%u %s%s%s%s", i ? "; " : "enabled ", (unsigned)p->gate, (unsigned)e[i].src,
                                  HowName(e[i].how), gt[0] ? " when " : "", gt, (e[i].how == SPE_BOX) ? " (a box: Open box)" : "");
        if (w > 0) n += (size_t)w;
    }
    if (p->hz & SPH_ENABLER_UNKNOWN) _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s(enabler may be in an unextracted animscript)", n ? " " : "");
}

// Hazard text (generated hz bits + live), shared by the warning line and the two-click reasons
static void SpHazardText(const SpFacts& f, const GPSpPend* p, char* buf, size_t cap, bool* two) {
    buf[0] = 0;
    if (two) *two = false;
    size_t n = 0;
    const uint32_t hz = p ? p->hz : 0u; // the live notes below apply without a generated row too
    auto add = [&](const char* s) {
        if (n + 8 >= cap) return;
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s", n ? "; " : "", s);
        if (w > 0) n += (size_t)w;
        if (two) *two = true;
    };
    char tmp[200];
    if (hz & SPH_DEATH_COUNTER) {
        _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "its death feeds TR_Counter #%u%s", (unsigned)(p ? p->counter : 0),
                    (hz & SPH_COUNTER_EQ_GUARD) ? " (read with ==: a second kill or a reload past the target stops the next ambush)" : "");
        add(tmp);
    }
    if (hz & SPH_LOCK_ORDER) { _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "its death unlocks door #%u; the encounter locks it later: it can stay locked", (unsigned)(p ? p->door : 0)); add(tmp); }
    if (hz & SPH_DEATH_STEP) add("its ondeath writes the level step key (moves progress backwards on a re-kill)");
    if (hz & SPH_ONSPAWN_EXT) add("its oncreate sends to / writes something other than itself");
    if (hz & SPH_WAKEFIRE) add("wake-fire: its d15 output fires on spawn");
    if ((hz & SPH_DEATHFIRE) && !(hz & SPH_DEATH_COUNTER)) add("death-fire: its d15 output fires on death");
    if (hz & SPH_ONDEATH) add("its ondeath script runs when it dies");
    if (hz & SPH_ONMSG_ANY) add("its onmessage reacts to ANY message");
    if (hz & SPH_ONSUSPEND) add("its onsuspend runs on Put back / Despawn / zone unload (m_04a #466 closes door #450)");
    if (hz & SPH_CUTSCENE) add("a cutscene links it as an actor (killed early, it plays without it)");
    if (hz & SPH_BOXED) add("a box releases it (it appears inside the closed box)");
    if (hz & SPH_NO_ENABLER) add("never enabled in the extracted data (cut content?)");
    if (hz & SPH_SQUAD_CRASH) add("squad-bound class without its squad parent: crash site, blocked");
    if (hz & SPH_NO_PRELOAD) add("assets not preloaded (gf 0x800): hitch");
    if (hz & SPH_KEY) add("it has a persistent state key (d3): its death is saved");
    if (f.ok && f.nAnc && f.firstAsleep >= 0) add("an ancestor is asleep: it moves and fights but its trigger (death output, despawn) waits");
    if (f.ok && (f.zone == 0xFFFF || (f.zoneKnown && !f.zoneAct)))
        add("its zone is not loaded: the engine deletes the body at the next update and it then spawns by range BEFORE its encounter (Keep when area unloads helps)");
}

// ============================================================================================
// Live-list helpers
// ============================================================================================
struct FindCtx { WORD idx; DWORD fam, sub, found; int n; DWORD best; float bestD; const float* near3; };
static bool FindByIdxVisitor(DWORD t, void* ctx) { // caller holds SEH (GPWalkLiveTriggers)
    FindCtx* c = (FindCtx*)ctx;
    if (Rw(t + 0x134) != c->idx) return true;
    if (c->fam && Rd(t + 0x100) != c->fam) return true;
    if (c->sub && Rd(t + 0x104) != c->sub) return true;
    if (Rd(t + 0x110) & 0x80000) return true; // dynamic triggers are #0 and alias a placed #0
    c->found = t;
    return false;
}
static DWORD SpFindLiveByIdx(WORD idx, DWORD fam, DWORD sub) { // placed triggers only (the first match in the walk)
    FindCtx c;
    memset(&c, 0, sizeof(c));
    c.idx = idx; c.fam = fam; c.sub = sub;
    __try {
        GPWalkLiveTriggers(FindByIdxVisitor, &c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return c.found;
}

// A live AI_Squad of subtype sub for a spawn at dest: awake with every ancestor awake first, then the nearest (design 3.5)
struct SquadCtx { DWORD sub; int wantIdx; const float* dest; DWORD best; float bestScore; };
static bool SquadVisitor(DWORD t, void* ctx) {
    SquadCtx* c = (SquadCtx*)ctx;
    if (Rd(t + 0x100) != kSquadFamily || Rd(t + 0x104) != c->sub || (Rd(t + 0x110) & 2)) return true;
    if (c->wantIdx >= 0 && Rw(t + 0x134) != (WORD)c->wantIdx) return true;
    bool awake = (Rd(t + 0x110) & 1) != 0;
    DWORD p = Rd(t + 0x94);
    for (int i = 0; awake && p >= 0x10000 && i < SP_MAXANC; i++, p = Rd(p + 0x94)) awake = (Rd(p + 0x110) & 1) != 0;
    float d2 = 0.0f;
    if (c->dest) { const float dx = Rf(t + 0xA4) - c->dest[0], dy = Rf(t + 0xA8) - c->dest[1], dz = Rf(t + 0xAC) - c->dest[2]; d2 = dx * dx + dy * dy + dz * dz; }
    const float score = (awake ? 0.0f : 1.0e12f) + d2;
    if (!c->best || score < c->bestScore) { c->best = t; c->bestScore = score; }
    return true;
}
static DWORD SpPickSquad(DWORD sub, int wantIdx, const float* dest) { // 0 = none
    SquadCtx c;
    memset(&c, 0, sizeof(c));
    c.sub = sub; c.wantIdx = wantIdx; c.dest = dest;
    __try {
        GPWalkLiveTriggers(SquadVisitor, &c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return c.best;
}

// ============================================================================================
// Placement (design 1.5 / 3.8): crosshair ray, the ring around the focus, in front of the player; floor probe, zone, danger scan
// ============================================================================================
struct SpPlace { bool ok; float pos[4]; float yaw; DWORD zone; int danger; char dangerText[160]; char why[200]; char how[48]; };

static bool SpPlayer(float* pos4, float* yaw) { // controlled character (reads; caller holds SEH)
    const DWORD it = Rd(kPlayerItem);
    if (it < 0x10000) return false;
    for (int k = 0; k < 4; k++) pos4[k] = Rf(it + 0xE8 + 4 * (DWORD)k);
    *yaw = Rf(it + 0xCC);
    return pos4[0] == pos4[0] && pos4[1] == pos4[1] && pos4[2] == pos4[2] && *yaw == *yaw;
}
static bool SpAimRay(float* o, float* d) { // the picker's aim ray (pad+0x2774 origin, +0x2780 normalized direction)
    const DWORD pad = Rd(kPad);
    if (!pad || !Readable((void*)(pad + 0x2774), 0x18)) return false;
    for (int k = 0; k < 3; k++) { o[k] = Rf(pad + 0x2774 + 4 * (DWORD)k); d[k] = Rf(pad + 0x2780 + 4 * (DWORD)k); }
    const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    return l2 > 0.98f && l2 < 1.02f && o[0] == o[0] && o[1] == o[1] && o[2] == o[2];
}
// Engine raycast, the recipe of the engine's own floor drop (0x5A3A84..0x5A3AE5): ctor 0x4B8220, Cast 0x4B7F10(start*, disp*,
// flags 0xE, a4 0x10, a5 0, a6 1, a7 0, a8 0x80) ret 0x20, hit byte +0x130, point +0xD8, dtor 0x4B81A0 ALWAYS paired.
// VERIFIED: 8 stack args (ret 0x20); the Cast body reads only args 1-3, 7, 8 (args 4-6 are unread); the three engine sites 0x54A383 /
// 0x5A3AD8 / 0x4DE5F8 use flags 0xE / 0xBE and a8 0x80. UNKNOWN: which collision categories 0xE / 0x80 select (probe P1).
static int SpRaycastSEH(const float* start4, const float* disp4, float* hit3) { // 1 hit, 0 none, -1 exception
    alignas(16) BYTE buf[0x180];
    memset(buf, 0, sizeof(buf));
    int r = 0;
    GameRayCtor(buf, 0);
    __try {
        GameRayCast(buf, 0, start4, disp4, 0xE, 0x10, 0, 1, 0, 0x80);
        if (buf[0x130]) {
            const float* p = (const float*)(buf + 0xD8);
            if (p[0] == p[0] && p[1] == p[1] && p[2] == p[2]) { hit3[0] = p[0]; hit3[1] = p[1]; hit3[2] = p[2]; r = 1; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = -1;
    }
    GameRayDtor(buf, 0);
    return r;
}
// The same raycast for other units (declaration and contract: gpig_internal.h); -2 = the raycast signatures refused
int GPEngineRaycast(const float* start4, const float* disp4, float* hit3) {
    if (!start4 || !disp4 || !hit3 || GetCurrentThreadId() != g_mainTid || !GPFeatureOk(GF_SPAWN_AIM)) return -2;
    return SpRaycastSEH(start4, disp4, hit3);
}

static bool SpFloorNear(float x, float y, float z, float depth, float* fy) { return GPFloorProbe(x, y, z, depth, fy); }

// Ring around P (target position) for a body: k0 toward the player, then +-45 .. 180 degrees (as the Jump to plan)
static bool SpRing(const float* P, float R, const float* from, float* dest, float* yawOut, char* why, size_t cap) {
    const float depth = ProxyCfg()->jumpProbeDepth, maxStep = ProxyCfg()->jumpMaxStep, top = P[1] + 1.0f;
    float pFloor = 0.0f;
    const bool pHit = SpFloorNear(P[0], top, P[2], depth, &pFloor);
    float dx = from[0] - P[0], dz = from[2] - P[2];
    float l = sqrtf(dx * dx + dz * dz);
    if (l < 0.001f) { dx = 0.0f; dz = 1.0f; l = 1.0f; }
    dx /= l; dz /= l;
    static const float kOrder[8] = {0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f};
    int misses = 0, steps = 0, zones = 0;
    const int nCand = R > 0.0f ? 8 : 1;
    for (int k = 0; k < nCand; k++) {
        const float a = kOrder[k] * (3.14159265f / 180.0f), ca = cosf(a), sa = sinf(a);
        const float x = P[0] + R * (dx * ca - dz * sa), z = P[2] + R * (dx * sa + dz * ca);
        float fy;
        if (!SpFloorNear(x, top, z, depth, &fy)) { misses++; continue; }
        if (pHit && fabsf(fy - pFloor) > maxStep) { steps++; continue; }
        const float d4[4] = {x, fy + 0.05f, z, 1.0f};
        if (GPZoneOf(d4) == 0xFFFF) { zones++; continue; }
        dest[0] = x; dest[1] = fy + 0.05f; dest[2] = z;
        *yawOut = atan2f(from[0] - x, from[2] - z);
        return true;
    }
    _snprintf_s(why, cap, _TRUNCATE, "no safe floor near the spot (%d spots: %d without floor within %.1f m, %d with a step > %.1f m, %d outside every zone)",
                nCand, misses, depth, steps, maxStep, zones);
    return false;
}

static void SpPlaceFinish(SpPlace* p, const float* pl) { // zone + danger + facing (the spot is in p->pos)
    p->pos[3] = pl[3] > 0.0f ? pl[3] : 1.0f;
    p->yaw = atan2f(pl[0] - p->pos[0], pl[2] - p->pos[2]);
    p->zone = GPZoneOf(p->pos);
    if (p->zone == 0xFFFF) { strcpy_s(p->why, sizeof(p->why), "the spot is outside every zone: the engine would delete the body at its next update (0x430335)"); return; }
    if (GPSigOk("JT_IsZoneActive") && !GameZoneActive((void*)kEnv, 0, p->zone)) {
        _snprintf_s(p->why, sizeof(p->why), _TRUNCATE, "zone 0x%04X is not active (not loaded): the engine would delete the body at its next update (0x43027D -> 0x430335)", (unsigned)p->zone);
        return;
    }
    p->danger = GPDangerScan(p->pos, p->dangerText, sizeof(p->dangerText));
    p->ok = true;
}

// mode: SPPL_*; focusT = the Duplicate / Copy source or the focus (SPPL_FOCUS); caller holds an SEH frame (TICK)
static void SpPlaceNow(int mode, DWORD focusT, SpPlace* p) {
    memset(p, 0, sizeof(*p));
    float pl[4], plYaw = 0.0f;
    if (!SpPlayer(pl, &plYaw)) { strcpy_s(p->why, sizeof(p->why), "no controlled character"); return; }
    if (mode == SPPL_FOCUS && !focusT) mode = SPPL_FRONT;
    float spot[3] = {0, 0, 0};
    bool ok = false;
    if (mode == SPPL_CROSSHAIR) {
        float o[3], d[3];
        if (!SpAimRay(o, d)) { strcpy_s(p->why, sizeof(p->why), "no aim ray (Crosshair placement needs the game's aim ray: use In front)"); return; }
        const float range = ProxyCfg()->pickRange >= 5.0f ? ProxyCfg()->pickRange : 60.0f;
        float H[3] = {0, 0, 0};
        bool hit = false;
        if (GPFeatureOk(GF_SPAWN_AIM)) {
            const float s4[4] = {o[0], o[1], o[2], 1.0f}, d4[4] = {d[0] * range, d[1] * range, d[2] * range, 0.0f};
            int rr = SpRaycastSEH(s4, d4, H);
            if (rr == 1) { // a hit within 1.5 m of the player is the player's own body: cast again from just behind it
                const float dx = H[0] - pl[0], dy = H[1] - pl[1], dz = H[2] - pl[2];
                if (dx * dx + dy * dy + dz * dz < 2.25f) {
                    const float s5[4] = {H[0] + d[0] * 1.6f, H[1] + d[1] * 1.6f, H[2] + d[2] * 1.6f, 1.0f};
                    rr = SpRaycastSEH(s5, d4, H);
                }
            }
            if (rr == 1) { hit = true; strcpy_s(p->how, sizeof(p->how), "crosshair (ray)"); }
            else if (rr < 0) strcpy_s(p->how, sizeof(p->how), "crosshair (ray faulted: march)");
        }
        if (!hit) { // fallback: march floor probes along the ray (walls are not detected; the log says so)
            if (!p->how[0]) strcpy_s(p->how, sizeof(p->how), "crosshair (floor march: walls not detected)");
            for (float s = 2.0f; s <= range && !hit; s += 1.0f) {
                float fy;
                const float x = o[0] + d[0] * s, y = o[1] + d[1] * s, z = o[2] + d[2] * s;
                if (SpFloorNear(x, y + 0.5f, z, 1.0f, &fy)) { H[0] = x; H[1] = fy; H[2] = z; hit = true; }
            }
        }
        if (!hit) { _snprintf_s(p->why, sizeof(p->why), _TRUNCATE, "nothing under the crosshair within %.0f m", range); return; }
        for (int tries = 0; tries < 3 && !ok; tries++) {
            float fy;
            if (SpFloorNear(H[0], H[1] + 1.0f, H[2], 3.0f, &fy)) { spot[0] = H[0]; spot[1] = fy + 0.05f; spot[2] = H[2]; ok = true; }
            else { H[0] -= d[0] * 0.75f; H[1] -= d[1] * 0.75f; H[2] -= d[2] * 0.75f; }
        }
        if (!ok) { strcpy_s(p->why, sizeof(p->why), "no floor under the crosshair hit"); return; }
    } else if (mode == SPPL_FOCUS) {
        const DWORD item = Rd(focusT + 0xE8);
        const bool body = item >= 0x10000 && Rd(item + 0x14C) == focusT;
        const DWORD src = body ? item + 0xE8 : focusT + 0xA4;
        const float P[3] = {Rf(src), Rf(src + 4), Rf(src + 8)};
        float yw;
        if (!SpRing(P, ProxyCfg()->jumpRingRadius, pl, spot, &yw, p->why, sizeof(p->why))) return;
        strcpy_s(p->how, sizeof(p->how), "next to the focus");
        ok = true;
    } else {
        const float P[3] = {pl[0] + sinf(plYaw) * 4.0f, pl[1], pl[2] + cosf(plYaw) * 4.0f};
        float fy;
        if (SpFloorNear(P[0], P[1] + 1.5f, P[2], 5.0f, &fy)) { spot[0] = P[0]; spot[1] = fy + 0.05f; spot[2] = P[2]; ok = true; }
        else {
            float yw;
            ok = SpRing(P, 1.5f, pl, spot, &yw, p->why, sizeof(p->why));
            if (!ok) return;
        }
        strcpy_s(p->how, sizeof(p->how), "in front");
    }
    p->why[0] = 0;
    p->pos[0] = spot[0]; p->pos[1] = spot[1]; p->pos[2] = spot[2];
    SpPlaceFinish(p, pl);
}

// ============================================================================================
// Requests / jobs
// ============================================================================================
enum { SO_NONE = 0, SO_CLASS, SO_DUP, SO_COPY, SO_PLACED, SO_ENABLE, SO_RESPAWN, SO_BOX, SO_WAKEANC, SO_WAVE, SO_GROUP };
struct SpVar { int kind, slot; DWORD val; WORD srcIdx; char label[48]; };
struct SpReq {
    int op; bool confirmed, member, ui; DWORD when, rpcId, epoch; // member: a group member (not the focus); ui: a probe from the UI (no live-list walk)
    DWORD t, tVt, sub, map; WORD idx;       // the focus (Focus rule) for every op except SO_CLASS
    int cls, placement, look, squadIdx; bool allied, hold, keepZone;
    SpVar var;
    DWORD aux, auxVt; WORD auxIdx;          // SO_BOX: the box; SO_WAKEANC: the ancestor
    char name[56];
};
static SpReq g_req;                          // one pending request (op 0 = none), main thread
enum { JB_NONE = 0, JB_FOLLOW, JB_RESPAWN, JB_WAVE, JB_GROUP };
enum { SP_MAXGRP = 40 };
struct SpJob {
    bool active, allied, hold; int kind, phase, tries, n, i, done, skipped; DWORD t, tVt, sub, map, serial, tStart, tPhase, item; WORD idx;
    WORD gIdx[SP_MAXGRP]; char what[56];
    bool mcp; // v9.5 fix: started by an assistant call: its lines are src mcp, and [MCP] Server / AllowActions off stops it
};
static SpJob g_job;
static char g_jobDesc[160];
// v9.5 spmcp: an assistant request never arms the overlay's "Really?" button (its second click is the call's confirm:true)
static void SpArm(const SpReq& q, int key, DWORD t) { if (!q.rpcId) GPConfirmArm(key, t); }

static const char* SpJobPhaseText() {
    switch (g_job.kind) {
    case JB_FOLLOW: return "waiting for the handler (Allied / Hold)";
    case JB_RESPAWN: return g_job.phase == 0 ? "allow respawn (0xBB)" : "spawn now (0x75)";
    case JB_WAVE: return g_job.phase == 0 ? "enable the template" : "enable its controller";
    case JB_GROUP: return "spawning members";
    }
    return "?";
}
static void SpJobPhase(int p) { g_job.phase = p; g_job.tPhase = GetTickCount(); }
static void SpJobEnd(const char* fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    SpLast(strstr(line, "ABORT") || strstr(line, "BLOCK") || strstr(line, "STOPPED") ? 3 : 1, "%s #%u: %s (%.1f s)", g_job.what, (unsigned)g_job.idx, line,
           (GetTickCount() - g_job.tStart) / 1000.0f);
    g_job.active = false;
}

// ---- level epoch (design 10 M5): flows that reload / leave a level, a map change or a new Darwin item drop everything ----
static bool SpFlowResetsLevel(int flow) {
    switch (flow) {
    case 2: case 7: case 0xA: case 0xB: case 1: case 0x10: case 0x11: case 0x16: case 0x17: return true;
    }
    return false;
}
static void SpDropAll(const char* why) {
    int n = 0;
    for (int i = 0; i < SP_MAXREC; i++) {
        SpRec& r = g_rec[i];
        if (!r.used) continue;
        n++;
        if (r.rpcId && !r.rpcClaimed) GPRpcOnReqDone(r.rpcId, GPRD_DROPPED, 0, why); // v9.5 spmcp: an assistant op that never ran is answered
        memset(&r, 0, sizeof(r));
    }
    if (g_job.active) { g_job.active = false; GPLogNow("spawn: job %s on #%u dropped (%s)", g_job.what, (unsigned)g_job.idx, why); }
    if (g_req.op) {
        if (g_req.rpcId) GPRpcOnReqDone(g_req.rpcId, GPRD_DROPPED, 0, why);
        memset(&g_req, 0, sizeof(g_req));
    }
    if (n) {
        GPLog("spawn: %d records dropped (%s)", n, why);
        char ev[96];
        _snprintf_s(ev, sizeof(ev), _TRUNCATE, "%d records dropped: %s", n, why);
        GPRpcOnSpawnEvent("dropped", 0, "", 0, 0, NULL, ev); // v9.5 spmcp
    }
}

// ---- live record bookkeeping ----
static SpRec* SpRecBySerial(DWORD serial) { for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && g_rec[i].serial == serial) return &g_rec[i]; return NULL; }
static SpRec* SpRecByT(DWORD t) { for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && !g_rec[i].gone && g_rec[i].t == t) return &g_rec[i]; return NULL; }
static int SpAliveCount() { int n = 0; for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && !g_rec[i].gone) n++; return n; }
static bool SpRecRoom() { for (int i = 0; i < SP_MAXREC; i++) if (!g_rec[i].used || g_rec[i].gone) return true; return false; } // v9.5 spmcp: SpAddRec finds a slot
static SpRec* SpAddRec(int kind, DWORD t, int cls, WORD srcIdx, const char* name) {
    int slot = -1;
    for (int i = 0; i < SP_MAXREC && slot < 0; i++) if (!g_rec[i].used) slot = i;
    if (slot < 0) { // m8: reuse a gone record, oldest first
        DWORD oldest = 0xFFFFFFFFu;
        for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].gone && g_rec[i].goneTick - 1 < oldest) { oldest = g_rec[i].goneTick - 1; slot = i; }
    }
    if (slot < 0) return NULL;
    SpRec& r = g_rec[slot];
    memset(&r, 0, sizeof(r));
    r.used = true; r.kind = kind; r.cls = cls; r.serial = ++g_recSerial; r.t = t; r.tVt = Rd(t); r.sub = Rd(t + 0x104); r.map = Rd(kMapHash);
    r.idx = Rw(t + 0x134); r.srcIdx = srcIdx; r.tBorn = GetTickCount();
    strncpy_s(r.name, sizeof(r.name), name ? name : "", _TRUNCATE);
    strcpy_s(r.state, sizeof(r.state), "spawning");
    return &r;
}
static const char* RecKindText(const SpRec& r, char* buf, size_t cap) {
    switch (r.kind) {
    case SK_CLASS: strcpy_s(buf, cap, "class spawn"); break;
    case SK_CLEAN: _snprintf_s(buf, cap, _TRUNCATE, "copy of #%u", (unsigned)r.srcIdx); break;
    case SK_EXACT: _snprintf_s(buf, cap, _TRUNCATE, "clone of #%u", (unsigned)r.srcIdx); break;
    case SK_PLACED: _snprintf_s(buf, cap, _TRUNCATE, "placed #%u early", (unsigned)r.idx); break;
    case SK_GROUP: _snprintf_s(buf, cap, _TRUNCATE, "group member #%u", (unsigned)r.idx); break;
    default: strcpy_s(buf, cap, "?");
    }
    return buf;
}

// ---- v9.5 spmcp: spawner events (gpig_rpc.cpp, event kind "spawner") and the MCP call a record op belongs to ----
static void SpEvent(const char* what, const SpRec& r, const float* pos, const char* text) {
    GPRpcOnSpawnEvent(what, r.serial, (r.cls >= 0 && r.cls < kGPSpClassN) ? kGPSpClass[r.cls].name : "?", r.t, r.idx, pos, text);
}
static void SpRecGone(SpRec& r, const char* why) { // the one place a record turns gone (event + the Level tab text)
    r.gone = true; r.goneTick = GetTickCount();
    strncpy_s(r.goneWhy, sizeof(r.goneWhy), why, _TRUNCATE);
    SpEvent("gone", r, NULL, r.goneWhy);
}
// The pending record op ends without running (record gone, switch off, fault): an assistant call that did not start it is answered
// "dropped". A claimed call (the running TICK step) is answered by SpRecReport.
static void SpRecDropOp(SpRec& r, const char* why) {
    if (r.rpcId && !r.rpcClaimed) GPRpcOnReqDone(r.rpcId, GPRD_DROPPED, 0, why);
    r.rpcId = 0; r.rpcClaimed = false; r.rop = ROP_NONE;
}

// ============================================================================================
// Gates (design 3.1, section 10; refuse = proven crash site / precondition, confirm = two-click with the reason)
// ============================================================================================
struct SpGate { char refuse[260]; char confirm[480]; };
static void GateAddConfirm(SpGate* g, const char* fmt, ...) {
    char b[240];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    const size_t n = strlen(g->confirm);
    if (n + 4 < sizeof(g->confirm)) _snprintf_s(g->confirm + n, sizeof(g->confirm) - n, _TRUNCATE, "%s%s", n ? "; " : "", b);
}

// G0: the common gates. NULL = ok.
static const char* SpG0(char* buf, size_t cap, bool tick) {
    if (!SpOn()) return "the spawner is switched off: Settings > Spawn > Enabled";
    if (g_spFault) return "the spawner stopped after an exception in a spawn step (see gforce_fix.log): restart the game to use it again";
    if (!GPFeatureOk(GF_SPAWN)) { _snprintf_s(buf, cap, _TRUNCATE, "spawner refused: %s", GPFeatureWhy(GF_SPAWN)); return buf; }
    if (!SpVerdictsTrusted()) return "the generated verdicts are untrusted (a hard-block evidence signature mismatched): the spawner refuses";
    const int flow = GameFlowId();
    if (flow != 3) return "only while playing (game flow 3): close the menu / pause first";
    __try {
        if (*(const volatile BYTE*)kGfmCut != 0 || Rd(kGfmTp) != 0) return "a level change, teleport or cutscene is pending";
        if (Rd(kPlayerItem) < 0x10000) return "no controlled character";
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return "game state unreadable";
    }
    (void)tick;
    return NULL;
}
static bool SpCfgWait(char* buf, size_t cap) { // a pending request / job blocks a new one
    if (g_req.op || g_job.active) { _snprintf_s(buf, cap, _TRUNCATE, "another spawner job is running or waiting for the next tick"); return true; }
    return false;
}

// Squad requirement of a class for a spawn at dest. Returns the squad to attach (0 = none); *refuse = text when the class cannot
// spawn without one (SQUAD_BLOCK / PARENT_BLOCK = crash sites), *need = the squad subtype (0 = none), *inert = SQUAD_INERT w/o squad
static DWORD SpSquadFor(const GPSpClass& c, int squadIdx, const float* dest, char* refuse, size_t cap, bool* inert, bool* attachable) {
    if (inert) *inert = false;
    if (attachable) *attachable = false;
    refuse[0] = 0;
    const bool hard = GPSpIsHardBlock(&c);
    const bool optional = (c.flags & SPF_SQUAD_OPTIONAL) != 0 || c.verdict == SPV_SQUAD_INERT || (c.squadSub && !hard);
    if (!c.squadSub) return 0;
    if (squadIdx == -2) { // explicit "none"
        if (hard) _snprintf_s(refuse, cap, _TRUNCATE, "%s needs a parent AI_Squad (%s): without one the engine reads a NULL pointer (crash site 0x%08X)", c.name,
                              GPSpSquadBySub(c.squadSub) ? GPSpSquadBySub(c.squadSub)->name : "?", c.evidenceVA);
        else if (inert && c.verdict == SPV_SQUAD_INERT) *inert = true;
        return 0;
    }
    const DWORD s = SpPickSquad(c.squadSub, squadIdx, dest);
    if (s) { if (attachable) *attachable = true; return s; }
    if (hard) {
        _snprintf_s(refuse, cap, _TRUNCATE, "%s needs a parent AI_Squad %s and none exists in this level: the engine reads a NULL pointer without one (crash site 0x%08X)",
                    c.name, GPSpSquadBySub(c.squadSub) ? GPSpSquadBySub(c.squadSub)->name : "?", c.evidenceVA);
        return 0;
    }
    if (optional && inert && c.verdict == SPV_SQUAD_INERT) *inert = true;
    return 0;
}

// The parent-chain warning of a live trigger (rows report it, design brief (b) / (c)): text, empty = chain awake
static void SpChainText(const SpFacts& f, char* buf, size_t cap) {
    buf[0] = 0;
    if (!f.ok || f.firstAsleep < 0) return;
    size_t n = 0;
    for (int i = 0; i < f.nAnc && i < 6 && n + 48 < cap; i++) {
        const SpAnc& a = f.anc[i];
        const bool asleep = !(a.state & 1) || (a.state & 2);
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s#%u %s (%s%s)", i ? " <- " : "", (unsigned)a.idx, GPTrigTypeName(a.type),
                                  asleep ? "asleep" : "awake", (a.gf & 1) ? ", disabled" : "");
        if (w > 0) n += (size_t)w;
    }
}
// topmost asleep + gf-disabled ancestor, else the nearest asleep one (the wake target); -1 = none
static int SpWakeAnc(const SpFacts& f) {
    int top = -1;
    for (int i = 0; i < f.nAnc; i++) if ((!(f.anc[i].state & 1) || (f.anc[i].state & 2)) && (f.anc[i].gf & 1)) top = i;
    return top >= 0 ? top : f.firstAsleep;
}

// Why the chain sleeps when an area group is disabled (runtime-verified m_04a 2026-11-10: 0x21 on a TR_Distance puts its squads and
// scenery to sleep, 0x22 wakes the cascade); "" = no disabled area in the chain
static const char* SpChainNote(const SpFacts& f) {
    bool areaDis = false, squad = false;
    for (int i = 0; i < f.nAnc; i++) {
        if (IsAreaType(f.anc[i].type) && (f.anc[i].gf & 1)) areaDis = true;
        if (f.anc[i].fam == kSquadFamily) squad = true;
    }
    if (areaDis && squad) return "a disabled TR_Distance group (an unloaded area) puts its squads to sleep: Enable area (0x22) wakes the chain";
    if (areaDis) return "a disabled TR_Distance group (an unloaded area) puts everything under it to sleep: Enable area (0x22) wakes it";
    return "";
}
static bool SpChainAwake(DWORD t) { // a squad (or any trigger) and every ancestor awake (reads; caller holds SEH)
    bool awake = (Rd(t + 0x110) & 1) != 0;
    DWORD p = Rd(t + 0x94);
    for (int i = 0; awake && p >= 0x10000 && i < SP_MAXANC; i++, p = Rd(p + 0x94)) awake = (Rd(p + 0x110) & 1) != 0;
    return awake;
}

// SpWakeCrash: a bodyless placed MO whose wake / 0x75 would run a hard-block class without its parent (crash site)
static const char* SpWakeCrash(const SpFacts& f, char* buf, size_t cap) {
    if (!f.ok || !f.isMO) return NULL;
    bool anyParent = false;
    const DWORD need = GPSpawnHardNeed(f.type, &anyParent);
    if (!need) return NULL;
    if (!(anyParent ? f.parent < 0x10000 : !SquadOk(f.t, need))) return NULL;
    const GPSpClass* c = GPSpClassByType(f.type);
    const char* what = anyParent ? "a parent trigger" : (GPSpSquadBySub(need) ? GPSpSquadBySub(need)->name : "its squad parent");
    if (c && c->evidenceVA) _snprintf_s(buf, cap, _TRUNCATE, "BLOCKED: %s needs %s: the engine reads a NULL pointer without it (crash site 0x%08X)", GPTrigTypeName(f.type), what, c->evidenceVA);
    else _snprintf_s(buf, cap, _TRUNCATE, "BLOCKED: %s needs %s: the engine reads a NULL pointer without it", GPTrigTypeName(f.type), what);
    return buf;
}

// ============================================================================================
// Variants
// ============================================================================================
struct VarList { SpVar v[12]; char note[12][112]; bool current[12]; int n; };
static const DWORD kLiqSubImm = 0x0053FFB6, kLiqBaseImm = 0x0053FFC3;   // E_BlenderLiquidScan immediates (as gpig_objact.cpp)
static const DWORD kLiqScanImm[3] = {0x0053FFE2, 0x0053FFDB, 0x0053FFD4};
static const char* LiquidName(DWORD scan) {
    switch (scan) { case 0x422000BB: return "Oil"; case 0x422000BD: return "Radioactive"; case 0x422000BC: return "Glue"; }
    return NULL;
}
struct PlacedCtx { DWORD sub; DWORD sig[6]; WORD idx[6]; WORD n; int placed; };
static DWORD DataSig(DWORD t) { // data signature of a placed trigger: d0..d15 without d3 (key) / d15 (output) / d1 (path) / d10 / d14 sentinels
    DWORD h = 0x811C9DC5u;
    for (int k = 0; k < 16; k++) {
        if (k == 3 || k == 15) continue;
        h = (h ^ Rd(t + 0x0C + 4 * (DWORD)k)) * 16777619u;
    }
    return h;
}
static bool PlacedVisitor(DWORD t, void* ctx) {
    PlacedCtx* c = (PlacedCtx*)ctx;
    if (Rd(t + 0x100) != kMoFamily || Rd(t + 0x104) != c->sub || (Rd(t + 0x110) & 0x80000)) return true;
    c->placed++;
    const DWORD sig = DataSig(t);
    for (int k = 0; k < c->n; k++) if (c->sig[k] == sig) return true;
    if (c->n < 6) { c->sig[c->n] = sig; c->idx[c->n] = Rw(t + 0x134); c->n++; }
    return true;
}
struct CharCtx { DWORD id[4]; int n; };
static bool CharIdVisitor(DWORD t, void* ctx) { // placed MO_Enemy triggers: d0 = charId
    CharCtx* c = (CharCtx*)ctx;
    if (Rd(t + 0x100) != kMoFamily || Rd(t + 0x104) != 0x1F000012 || (Rd(t + 0x110) & 0x80000)) return true;
    const DWORD id = Rd(t + 0x0C);
    if ((id >> 24) != 0x79) return true;
    for (int k = 0; k < c->n; k++) if (c->id[k] == id) return true;
    if (c->n < 4) c->id[c->n++] = id;
    return true;
}
// Variants of class cls: 0 = class default; the placed signatures of this level; engine switch values (Blender liquid, Berserk,
// MO_Enemy / Dummy charId). Caller: main thread, own SEH inside. Returns the count.
static int SpBuildVariants(int cls, VarList* L) {
    memset(L, 0, sizeof(*L));
    if (cls < 0 || cls >= kGPSpClassN) return 0;
    const GPSpClass& c = kGPSpClass[cls];
    SpVar& d = L->v[L->n];
    d.kind = SPVAR_DEFAULT;
    strcpy_s(d.label, sizeof(d.label), "class default");
    strcpy_s(L->note[L->n], sizeof(L->note[0]), c.defMask ? "zero data plus the generated sentinels / defaults" : "zero data");
    L->n++;
    __try {
        PlacedCtx pc;
        memset(&pc, 0, sizeof(pc));
        pc.sub = c.sub;
        GPWalkLiveTriggers(PlacedVisitor, &pc);
        for (int k = 0; k < pc.n && L->n < 11; k++) {
            SpVar& v = L->v[L->n];
            v.kind = SPVAR_PLACED; v.srcIdx = pc.idx[k];
            _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "as placed #%u", (unsigned)pc.idx[k]);
            _snprintf_s(L->note[L->n], sizeof(L->note[0]), _TRUNCATE, "a clean copy of the placed #%u (data kept, outputs / key / script stripped); %d placed in this level",
                        (unsigned)pc.idx[k], pc.placed);
            L->n++;
        }
        if ((c.sub == Rd(kLiqSubImm)) && GPSigOk("E_BlenderLiquidScan")) { // Blender: the engine's own liquid switch (0x53FFB0)
            const DWORD base = Rd(kLiqBaseImm);
            for (int k = 0; k < 3 && L->n < 11; k++) {
                SpVar& v = L->v[L->n];
                v.kind = SPVAR_SLOT; v.slot = 6; v.val = base + (DWORD)k;
                const char* nm = LiquidName(Rd(kLiqScanImm[k]));
                _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "liquid %s", nm ? nm : "?");
                _snprintf_s(L->note[L->n], sizeof(L->note[0]), _TRUNCATE, "d6 = 0x%08X (scan 0x%08X), the engine's liquid switch", v.val, Rd(kLiqScanImm[k]));
                L->n++;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (c.sub == 0x1F0000DD && L->n < 11) { // MO_Berserk: hostile (+0x164) or allied (+0x165), the Microwave cook's two writes (0x507A50)
        for (int k = 0; k < 2 && L->n < 11; k++) {
            SpVar& v = L->v[L->n];
            v.kind = SPVAR_BERSERK; v.val = (DWORD)k;
            strcpy_s(v.label, sizeof(v.label), k ? "allied (+0x165)" : "hostile (+0x164)");
            strcpy_s(L->note[L->n], sizeof(L->note[0]), k ? "trig+0x165 = 1: fights for you after 0.7 s" : "trig+0x164 = 1: the default");
            L->n++;
        }
    }
    if ((c.flags & SPF_CHARID_D0) && L->n < 11) { // MO_Enemy / MO_Dummy: d0 = the msc_chrctr id (Security 0x79130028 is the level data's own value)
        DWORD ids[4];
        int ni = 0;
        ids[ni++] = 0x79130028u;
        __try {
            CharCtx cc;
            memset(&cc, 0, sizeof(cc));
            GPWalkLiveTriggers(CharIdVisitor, &cc);
            for (int k = 0; k < cc.n && ni < 4; k++) { bool dup = false; for (int m = 0; m < ni; m++) if (ids[m] == cc.id[k]) dup = true; if (!dup) ids[ni++] = cc.id[k]; }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        for (int k = 0; k < ni && L->n < 11; k++) {
            SpVar& v = L->v[L->n];
            v.kind = SPVAR_CHARID; v.slot = 0; v.val = ids[k];
            const char* nm = nullptr;
            __try { nm = GPEnemyChrName(ids[k]); } __except (EXCEPTION_EXECUTE_HANDLER) { nm = nullptr; }
            _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "charId %08X%s%s", ids[k], nm ? " " : "", nm ? nm : "");
            _snprintf_s(L->note[L->n], sizeof(L->note[0]), _TRUNCATE, "d0 = 0x%08X (msc_chrctr row; %s)", ids[k], ids[k] == 0x79130028u ? "the level data's Security" : "from a placed MO_Enemy of this level");
            L->n++;
        }
    }
    return L->n;
}

// ============================================================================================
// Attach to a squad (design 3.5: exact copy of 0x58BD2F..0x58BD61)
// ============================================================================================
static bool SpAttach(DWORD c, DWORD S, char* why, size_t cap) {
    if (Rd(c + 0x94) != 0) { strcpy_s(why, cap, "it already has a parent (M7: would sit in two child lists)"); return false; }
    void* n = GameNew(0xC, 0);
    if (!n) { strcpy_s(why, cap, "allocation of the child-list node failed"); return false; }
    Wd(c + 0x10C, Rd(c + 0x10C) | 0x8000);
    Wd(c + 0x94, S);
    GameListAppend(S + 0x8C, 0, n, c);
    GameListRemove(kEnvList, 0, c + 4);
    return true;
}

// ============================================================================================
// Request gates
// ============================================================================================
static bool SpLiveHas(DWORD t) { __try { return GPLiveListContains(t); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

static const char* SpResolveFocus(const SpReq& q, SpFacts* f) { // Focus rule + fingerprint; NULL = ok
    if (!q.t) return "no focus: focus the target first";
    if (!q.member && !GPLockIs(q.t, q.tVt, q.sub, q.idx)) return "the trigger is not the focused target (focus it first)"; // Focus rule (group members: the group's single two-click)
    if (SpReadFacts(q.t, f) != 1) return "the focused trigger is unreadable";
    if (!q.ui && !SpLiveHas(q.t)) return "the focused trigger has left the live list";
    if (f->vt != q.tVt || f->sub != q.sub || f->idx != q.idx || Rd(kMapHash) != q.map) return "the focused trigger changed (freed or reused)";
    return NULL;
}

// outputs of a live trigger that a Duplicate would copy (two-click text); empty = none
static void SpOutputsText(const SpFacts& f, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    auto add = [&](const char* s) { if (n + 8 < cap) { const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s", n ? ", " : "", s); if (w > 0) n += (size_t)w; } };
    if (((f.gf & 2) || (f.gf & 4)) && f.d[15] != kMsgBase) add((f.gf & 2) ? "wake-fire d15" : "death-fire d15");
    for (int k = 0; k < 7; k++) if (f.links[k] >= 0x10000) { char s[16]; _snprintf_s(s, sizeof(s), _TRUNCATE, "link L%d", k); add(s); }
    if (f.tf & 0x4000000) add("gamescript");
    GPLLInfo li;
    if (!f.dyn && GPLevelLogicOf(f.t, &li) && li.tier != GPLL_NONE) add("level-logic device");
}

static void SpMaxAliveConfirm(SpGate* g) {
    const int alive = SpAliveCount();
    const UINT mx = ProxyCfg()->spawnMaxAlive >= 4 && ProxyCfg()->spawnMaxAlive <= 64 ? ProxyCfg()->spawnMaxAlive : 24;
    if (alive >= (int)mx) GateAddConfirm(g, "%d spawned already (MaxAlive %u): performance", alive, (unsigned)mx);
    // v9.5 spmcp: the engine has no cap, so this is a two-click, not a block: the spawn happens but is not listed (cannot be despawned again)
    if (!SpRecRoom()) GateAddConfirm(g, "the spawned list holds %d live records: this spawn would not be listed and could not be despawned again (a level reload removes it)", (int)SP_MAXREC);
}

static bool SpVarMatch(const SpVar& a, const SpVar& b) { return a.kind == b.kind && a.slot == b.slot && a.val == b.val && a.srcIdx == b.srcIdx; }

// returns NULL = allowed (g->confirm = two-click text, empty = one click) or g->refuse. SpGateOp = the same under SEH (gates read
// the game's memory; the UI frame calls it).
static const char* SpGateOpRaw(const SpReq& q, SpGate* g, SpFacts* fOut);
static const char* SpGateOp(const SpReq& q, SpGate* g, SpFacts* fOut);
static const char* SpGateOpRaw(const SpReq& q, SpGate* g, SpFacts* fOut) {
    memset(g, 0, sizeof(*g));
    char b[240];
    const char* r = SpG0(b, sizeof(b), true);
    if (r) { strncpy_s(g->refuse, sizeof(g->refuse), r, _TRUNCATE); return g->refuse; }
    if (q.epoch != g_epoch) { strcpy_s(g->refuse, sizeof(g->refuse), "the level changed since the click"); return g->refuse; }
#define SP_REFUSE(...) do { _snprintf_s(g->refuse, sizeof(g->refuse), _TRUNCATE, __VA_ARGS__); return g->refuse; } while (0)
    SpFacts lf;
    SpFacts* f = fOut ? fOut : &lf;
    switch (q.op) {
    case SO_CLASS: {
        if (q.cls < 0 || q.cls >= kGPSpClassN || !SpClassOk(q.cls)) SP_REFUSE("that class is not available (its type-table row / vtable does not match gpig_spawntab.h)");
        const GPSpClass& c = kGPSpClass[q.cls];
        if ((c.flags & SPF_EXPERIMENTAL) && !ProxyCfg()->experimentalActions)
            SP_REFUSE("%s is offered only with Settings > Target > ExperimentalActions (a charId pick; the engine never places it)", c.name);
        const int pm = (q.placement >= 0 && q.placement < SPPL_COUNT) ? q.placement : (int)ProxyCfg()->spawnPlacement;
        if (pm == SPPL_FOCUS) { // the ring is built around the focus: it must be the live focused trigger
            if (!q.t) SP_REFUSE("placement 'next to the focus' needs a focus");
            if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("placement 'next to the focus': %s", r);
        }
        char sr[260];
        bool inert = false;
        if (q.squadIdx >= 0) { // an explicit squad #idx must be a live squad of this class (spawn.list squads[] lists every class's squads)
            const GPSpSquad* sqn = c.squadSub ? GPSpSquadBySub(c.squadSub) : NULL;
            if (!c.squadSub) SP_REFUSE("squad #%d: %s takes no squad parent (auto / none only)", q.squadIdx, c.name);
            if (!SpPickSquad(c.squadSub, q.squadIdx, NULL)) SP_REFUSE("squad #%d is not a live %s (spawn.list squads[])", q.squadIdx, sqn ? sqn->name : "squad of this class");
        }
        const DWORD S0 = SpSquadFor(c, q.squadIdx, NULL, sr, sizeof(sr), &inert, NULL);
        if (sr[0]) SP_REFUSE("%s", sr);
        if (S0 && !GPFeatureOk(GF_SPAWN_SQUAD)) // the TICK refuses the attach too: say it before the click
            SP_REFUSE("squad attach unavailable: %s%s", GPFeatureWhy(GF_SPAWN_SQUAD), GPSpIsHardBlock(&c) ? "" : " (squad: none spawns it without one)");
        if (S0 && !SpChainAwake(S0))
            GateAddConfirm(g, "the squad #%u is asleep (its area is unloaded or disabled): the new enemy is frozen, it moves and fights but its trigger work waits until the chain wakes",
                           (unsigned)Rw(S0 + 0x134));
        if (c.verdict == SPV_TWO_CLICK) GateAddConfirm(g, "%s", c.why);
        if (inert) GateAddConfirm(g, "%s", c.why);
        if (q.look == SPLOOK_DORMANT && (c.flags & SPF_REWEAPONISES)) GateAddConfirm(g, "the engine re-Saberlizes this class: the dormant look does not stick");
        SpMaxAliveConfirm(g);
        return NULL;
    }
    case SO_DUP: case SO_COPY: {
        if (q.op == SO_DUP && !GPFeatureOk(GF_SPAWN_CLONE)) SP_REFUSE("Duplicate refused: %s", GPFeatureWhy(GF_SPAWN_CLONE));
        if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("%s", r);
        if (!f->isMO || f->cls < 0 || !SpClassOk(f->cls)) SP_REFUSE("the focus is not one of the 40 MO classes of the generated table");
        if (f->dead) SP_REFUSE("the focused trigger is dead");
        const GPSpClass& c = kGPSpClass[f->cls];
        if (Rd(kPlayerItem) == f->item && f->item) SP_REFUSE("that is the player");
        char sr[260];
        bool inert = false, attachable = false;
        const DWORD need = GPSpawnHardNeed(f->type, NULL);
        if (q.op == SO_DUP) {
            const DWORD fn = Rd(f->vt + 0x3C);
            if (c.flags & SPF_DUP_BLOCK) SP_REFUSE("BLOCKED: Duplicate of %s re-points its OB_Shield link to the clone (0x42F6E4), dangling after the clone is reaped (0x58EE98..0x58EEAD): use Copy (clean)", c.name);
            if (fn != kCloneStd && fn != kCloneDish) SP_REFUSE("vt[15] is 0x%08X: not an engine clone function", fn);
            if (need) { // the clone copies the parent: a NULL parent crashes the same way
                bool anyParent = false;
                GPSpawnHardNeed(f->type, &anyParent);
                if (anyParent ? f->parent < 0x10000 : !SquadOk(f->t, need)) SP_REFUSE("BLOCKED: %s without its parent: the clone copies the missing parent (crash site 0x%08X)", c.name, c.evidenceVA);
            }
            char ot[160];
            SpOutputsText(*f, ot, sizeof(ot));
            if (ot[0]) GateAddConfirm(g, "the clone copies its outputs: %s", ot);
            if (f->tmpl) GateAddConfirm(g, "spawn template (it would carry the template's controller link)");
            if (f->firstAsleep >= 0) GateAddConfirm(g, "an ancestor of the source is asleep: the clone is frozen under the same parent");
        } else {
            const DWORD S1 = SpSquadFor(c, SquadOk(f->t, c.squadSub) ? (int)Rw(f->parent + 0x134) : -1, NULL, sr, sizeof(sr), &inert, &attachable);
            if (sr[0]) SP_REFUSE("%s", sr);
            if (S1 && !GPFeatureOk(GF_SPAWN_SQUAD)) SP_REFUSE("squad attach unavailable: %s", GPFeatureWhy(GF_SPAWN_SQUAD)); // as the TICK
            if (c.verdict == SPV_TWO_CLICK) GateAddConfirm(g, "%s", c.why);
            if (inert) GateAddConfirm(g, "%s", c.why);
        }
        SpMaxAliveConfirm(g);
        return NULL;
    }
    case SO_PLACED: case SO_ENABLE: case SO_RESPAWN: case SO_WAVE: {
        if (!GPFeatureOk(GF_SPAWN_PLACED)) SP_REFUSE("placed-enemy actions refused: %s", GPFeatureWhy(GF_SPAWN_PLACED));
        if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("%s", r);
        if (!f->isMO || f->cls < 0) SP_REFUSE("the focus is not a placed MO_ trigger of the generated table");
        if (f->dead) SP_REFUSE("the focused trigger is dead (messages are dropped, 0x46D66D)");
        if (f->dyn) SP_REFUSE("runtime-created trigger: once bodyless it is reaped, never respawned (0x4301A7): use Copy / a class spawn");
        if (f->body) SP_REFUSE("it has a body: this action is for enemies without one");
        if ((r = SpWakeCrash(*f, b, sizeof(b))) != NULL) SP_REFUSE("%s", r);
        bool stale = false;
        const GPSpPend* p = SpPendOf(*f, &stale);
        char hz[320];
        bool two = false;
        SpHazardText(*f, p, hz, sizeof(hz), &two);
        if (q.op == SO_WAVE) {
            if (!f->tmpl) SP_REFUSE("it is not a spawn template");
            return NULL;
        }
        if (q.op == SO_PLACED) {
            if (f->tmpl) SP_REFUSE("spawn template: it never gets a body itself (0x42EAC0, the wave never starts): use Start wave");
            if (f->awake) SP_REFUSE("awake without a body: the engine ignores 0x75 then (0x42FD82)");
            if (f->state & 0x800) SP_REFUSE("killed this visit (state 0x800): message 0x75 answers 3: use Respawn");
            if (two) GateAddConfirm(g, "%s", hz);
            if (f->stored == 2) GateAddConfirm(g, "saved as dead (stored 2): its death outputs may fire again when it dies");
            if (f->cutscene) GateAddConfirm(g, "a cutscene plays");
            SpMaxAliveConfirm(g);
        } else if (q.op == SO_ENABLE) {
            if (f->tmpl) SP_REFUSE("spawn template: Start wave enables the template and its controller");
            if (!(f->gf & 1)) SP_REFUSE("it is not disabled (gf bit 0 clear): nothing to enable");
            if (two) GateAddConfirm(g, "%s", hz);
        } else { // SO_RESPAWN
            if (f->tmpl) SP_REFUSE("spawn template: use Start wave");
            if (!(f->state & 0x1800)) SP_REFUSE("it was not killed this visit (state has no 0x800 / 0x1000): use Spawn now / Enable");
            if (g_job.active) SP_REFUSE("another spawner job is running");
            if (p && (p->hz & (SPH_DEATH_COUNTER | SPH_DEATHFIRE | SPH_ONDEATH | SPH_DEATH_STEP | SPH_LOCK_ORDER))) GateAddConfirm(g, "its death outputs fire again when it dies once more: %s", hz[0] ? hz : "counters / doors");
            if (f->stored == 2) GateAddConfirm(g, "stored as dead (stored 2): it is cleared (like Revive)");
        }
        if (stale) GateAddConfirm(g, "the generated row is stale (patched map): hazards unknown");
        return NULL;
    }
    case SO_BOX: {
        if (!GPFeatureOk(GF_SPAWN_PLACED)) SP_REFUSE("%s", GPFeatureWhy(GF_SPAWN_PLACED));
        if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("%s", r);
        SpFacts bf;
        if (!q.aux || SpReadFacts(q.aux, &bf) != 1 || bf.vt != q.auxVt || bf.idx != q.auxIdx || !SpLiveHas(q.aux)) SP_REFUSE("the box has left the live list");
        if (bf.dead) SP_REFUSE("the box is dead");
        return NULL;
    }
    case SO_WAKEANC: {
        if (!GPFeatureOk(GF_SPAWN_PLACED)) SP_REFUSE("%s", GPFeatureWhy(GF_SPAWN_PLACED));
        if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("%s", r);
        bool inChain = false;
        for (int i = 0; i < f->nAnc; i++) if (f->anc[i].t == q.aux && f->anc[i].idx == q.auxIdx) inChain = true;
        if (!inChain) SP_REFUSE("that parent is not in the focus's chain");
        if (SpReadFacts(q.aux, &lf) != 1 || lf.dead) SP_REFUSE("the parent is dead or unreadable");
        GateAddConfirm(g, "message 0x22 to %s #%u replays the encounter's enable for everything under it (it enables the whole group; its other members spawn too)",
                       GPTrigTypeName(lf.type), (unsigned)lf.idx);
        return NULL;
    }
    case SO_GROUP: {
        if (!GPFeatureOk(GF_SPAWN_PLACED)) SP_REFUSE("%s", GPFeatureWhy(GF_SPAWN_PLACED));
        if ((r = SpResolveFocus(q, f)) != NULL) SP_REFUSE("%s", r);
        return NULL; // member list / confirm text: SpGroupGate (UI / tick)
    }
    }
#undef SP_REFUSE
    strcpy_s(g->refuse, sizeof(g->refuse), "unknown spawner operation");
    return g->refuse;
}

// ============================================================================================
// Spawn core: S1 class / S2 Duplicate / S3 Copy (design 3.2 .. 3.4). TICK, caller holds SEH. Returns SPO_*; out = the line.
// ============================================================================================
static void SpMarkReap(DWORD t) { // a created trigger that must not live (failed step): gf bit0 (never woken) + reap bits (0x4730F3 -> 0x46D4C0)
    Wd(t + 0x10C, Rd(t + 0x10C) | 1);
    Wd(t + 0x110, Rd(t + 0x110) | 0x1000 | 0x100000);
}
static void SpFmtPos(const float* p, char* b, size_t cap) { _snprintf_s(b, cap, _TRUNCATE, "(%.2f, %.2f, %.2f)", p[0], p[1], p[2]); }

// look bit: d4 bit0 = chrctr row +0x60 XOR wanted (spawn rule 0x430701; VERIFIED in the design)
static DWORD SpLookBit(const GPSpClass& c, int look) { return look == SPLOOK_DORMANT ? c.rowWeap : look == SPLOOK_SABERLIZED ? (c.rowWeap ^ 1u) : 0u; }

static void SpQueueFollow(const SpReq& q, DWORD t, WORD idx) { // Allied / Hold after the body exists (shared enemy ops)
    if (!q.allied && !q.hold) return;
    memset(&g_job, 0, sizeof(g_job));
    g_job.active = true; g_job.kind = JB_FOLLOW; g_job.t = t; g_job.tVt = Rd(t); g_job.sub = Rd(t + 0x104); g_job.idx = idx; g_job.map = Rd(kMapHash);
    g_job.allied = q.allied; g_job.hold = q.hold; g_job.tStart = GetTickCount(); g_job.tPhase = g_job.tStart;
    strcpy_s(g_job.what, sizeof(g_job.what), "spawn follow-up");
    g_job.mcp = q.rpcId != 0;
    GPRpcJobState(true); // v9.5 fix: the claimed spawn.create call answers "started" (the Allied / Hold step runs on a later tick)
}

// XItemHandler_Enemy weaponised flag h+0x695 (class info 0x70BF80 somewhere in the handler's chain, as gpig_objact.cpp); false = not an enemy handler
static DWORD SpCIOfVt(DWORD vt) { // vt[0] = 'mov eax, imm32; ret' (class-info getter)
    if (vt < 0x00401000 || vt >= 0x00B78000) return 0;
    const DWORD f = Rd(vt);
    if (!InText(f) || Rb(f) != 0xB8 || Rb(f + 5) != 0xC3) return 0;
    return Rd(f + 1);
}
static bool SpHandlerWeap(DWORD h, bool* weap) {
    if (h < 0x10000) return false;
    DWORD ci = SpCIOfVt(Rd(h));
    for (int i = 0; ci && i < 16; i++, ci = Rd(ci)) if (ci == 0x0070BF80) { *weap = Rb(h + 0x695) != 0; return true; }
    return false;
}
static const char* SpSendSpawn(DWORD t, int* r) { // message 0x75 through the Messages path (hard gates, limiter): NULL = sent
    const char* why = "";
    if (GPObjSendNow(t, M_SPAWN, r, &why) != 0) return why[0] ? why : "refused";
    return NULL;
}

static int SpDoSpawn(const SpReq& q, char* out, size_t cap) {
    SpGate g;
    SpFacts sf;
    const char* why = SpGateOp(q, &g, &sf);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    if (g.confirm[0] && !q.confirmed) {
        SpArm(q, q.op == SO_CLASS ? GPKEY_SPAWN_GO : q.op == SO_DUP ? GPKEY_SPAWN_DUPLICATE : GPKEY_SPAWN_COPY, q.op == SO_CLASS ? 0 : q.t);
        _snprintf_s(out, cap, _TRUNCATE, "needs the second click: %s", g.confirm);
        return SPO_ARMED;
    }
    const int cls = q.op == SO_CLASS ? q.cls : sf.cls;
    const GPSpClass& c = kGPSpClass[cls];
    DWORD srcT = q.t; // the focus: the Duplicate / Copy source, or the ring centre of a class spawn
    // the placed source of an "as placed" variant: found live by idx (data only), same class
    DWORD varSrc = 0;
    if (q.op == SO_CLASS && q.var.kind == SPVAR_PLACED) {
        varSrc = SpFindLiveByIdx(q.var.srcIdx, kMoFamily, c.sub);
        if (!varSrc) { _snprintf_s(out, cap, _TRUNCATE, "refused: the placed #%u of this variant is not in the live list any more", (unsigned)q.var.srcIdx); return SPO_REFUSED; }
    }
    // placement
    SpPlace pl;
    int mode = q.placement;
    if (mode < 0 || mode >= SPPL_COUNT) mode = (int)ProxyCfg()->spawnPlacement < SPPL_COUNT ? (int)ProxyCfg()->spawnPlacement : SPPL_CROSSHAIR;
    if (q.op != SO_CLASS && q.placement < 0) mode = SPPL_FOCUS; // Duplicate / Copy: next to the source by default (design 1.5)
    SpPlaceNow(mode, srcT, &pl);
    if (!pl.ok) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", pl.why); return SPO_REFUSED; }
    if (pl.danger == 2 && !q.confirmed) {
        SpArm(q, q.op == SO_CLASS ? GPKEY_SPAWN_GO : q.op == SO_DUP ? GPKEY_SPAWN_DUPLICATE : GPKEY_SPAWN_COPY, q.op == SO_CLASS ? 0 : q.t);
        _snprintf_s(out, cap, _TRUNCATE, "the spot is inside %s: click again within 3 s to spawn anyway", pl.dangerText);
        return SPO_ARMED;
    }
    // squad (before 0x75: the controller init reads it)
    char sr[260];
    bool inert = false, attachable = false;
    DWORD S = 0;
    if (q.op == SO_DUP) {
        S = 0; // the clone copies the parent itself (0x42E8C6..0x42E8EE)
    } else {
        int want = q.squadIdx;
        if (q.op == SO_COPY && sf.parent >= 0x10000 && c.squadSub && SquadOk(sf.t, c.squadSub)) want = (int)Rw(sf.parent + 0x134);
        S = SpSquadFor(c, want, pl.pos, sr, sizeof(sr), &inert, &attachable);
        if (sr[0]) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", sr); return SPO_REFUSED; }
        if (S && !GPFeatureOk(GF_SPAWN_SQUAD)) { _snprintf_s(out, cap, _TRUNCATE, "refused: squad attach unavailable: %s", GPFeatureWhy(GF_SPAWN_SQUAD)); return SPO_REFUSED; }
    }
    const float rot[4] = {0.0f, pl.yaw, 0.0f, 0.0f};
    DWORD t = 0;
    char note[200] = "";
    if (q.op == SO_DUP) {
        const TrigClone_t fn = (TrigClone_t)Rd(sf.vt + 0x3C);
        t = fn(q.t, 0);
        if (!t) { strcpy_s(out, cap, "the engine clone returned NULL"); return SPO_REFUSED; }
        g_spCurT = t;
        Wd(t + 0x18, 0); // d3: the shared persistence key would make the ORIGINAL refuse to wake after the copy dies (0x42EA8B)
        GameSetPos(t, 0, pl.pos);
        GameSetRot(t, 0, rot);
        Wf(t + 0xF4, 1.0e8f); // the controller's own clone step (0x42940E)
        const WORD nz = (WORD)GPZoneOf(pl.pos);
        if (nz != 0xFFFF && (nz >> 8) == (Rw(t + 0xE4) >> 8)) *(volatile WORD*)(t + 0xE4) = nz; // m4: recompute only the zone byte
        if (sf.body) { // copy the live look through the spawn rule
            bool w = false;
            if (SpHandlerWeap(Rd(sf.item + 0x144), &w)) Wd(t + 0x1C, (Rd(t + 0x1C) & ~1u) | (c.rowWeap ^ (w ? 1u : 0u)));
        }
        if (q.keepZone) Wd(t + 0x10C, Rd(t + 0x10C) | 0x4000);
    } else {
        t = GameCreateMonster(c.sub, pl.pos, rot);
        if (!t) { strcpy_s(out, cap, "CreateMonsterTrigger returned NULL"); return SPO_REFUSED; }
        g_spCurT = t;
        // ---- from here on every failure must reap the new trigger ----
        const DWORD srcData = q.op == SO_COPY ? q.t : varSrc;
        if (srcData) { // clean copy: data only (d3 = none key, d15 = no output), no links / script
            for (int k = 0; k < 16; k++) Wd(t + 0x0C + 4 * (DWORD)k, Rd(srcData + 0x0C + 4 * (DWORD)k));
            Wd(t + 0x18, 0); Wd(t + 0x48, kMsgBase);
            float r2 = Rf(srcData + 0xF4);
            Wf(t + 0xF4, r2 > kBigR2 ? r2 : kBigR2);
            Wd(t + 0x10C, (Rd(srcData + 0x10C) & ~0x8017u));
            if (c.sub == 0x1F0000DD && c.trigSize > 0x166) { *(volatile BYTE*)(t + 0x164) = Rb(srcData + 0x164); *(volatile BYTE*)(t + 0x165) = Rb(srcData + 0x165); }
            if (q.op == SO_COPY && sf.body) { // the live look of the source (spawn rule 0x430701)
                bool w = false;
                if (SpHandlerWeap(Rd(sf.item + 0x144), &w)) Wd(t + 0x1C, (Rd(t + 0x1C) & ~1u) | (c.rowWeap ^ (w ? 1u : 0u)));
            }
        } else {
            for (int k = 0; k < 16; k++) if ((c.defMask >> k) & 1) Wd(t + 0x0C + 4 * (DWORD)k, c.defVal[k]);
            Wd(t + 0x18, 0);
            Wd(t + 0x1C, c.d4Mode & ~1u); // the most common placed d4 without the look bit
            if (c.sub == 0x1F0000DD && c.trigSize > 0x166) *(volatile BYTE*)(t + 0x164) = 1; // hostile by default
        }
        if (q.var.kind == SPVAR_SLOT && q.var.slot >= 0 && q.var.slot < 16 && q.var.slot != 3) Wd(t + 0x0C + 4 * (DWORD)q.var.slot, q.var.val);
        if (q.var.kind == SPVAR_CHARID) Wd(t + 0x0C, q.var.val);
        if (q.var.kind == SPVAR_BERSERK && c.trigSize > 0x166) { *(volatile BYTE*)(t + 0x164) = q.var.val ? 0 : 1; *(volatile BYTE*)(t + 0x165) = q.var.val ? 1 : 0; }
        if (q.look != SPLOOK_DEFAULT) Wd(t + 0x1C, (Rd(t + 0x1C) & ~1u) | SpLookBit(c, q.look));
        if (q.keepZone) Wd(t + 0x10C, Rd(t + 0x10C) | 0x4000);
        if (S) {
            char aw[120];
            if (!SpAttach(t, S, aw, sizeof(aw))) { SpMarkReap(t); _snprintf_s(out, cap, _TRUNCATE, "refused: squad attach failed: %s", aw); return SPO_REFUSED; }
            _snprintf_s(note, sizeof(note), _TRUNCATE, " | squad #%u %s", (unsigned)Rw(S + 0x134), GPTrigTypeName(SpTypeOf(Rd(S))));
        }
        // XTrigger::Init tail 0x42385C (gf 0x800 / +0xA0 tests as there), done by the engine's own helper 0x41F000(t, true) = the
        // runtime preload of message 0x11E (0x4218C1): vt[1] builds the extra-file request (skin / anim / IO_Haz) at +0xA0, then
        // 0x4796C0(0x9138A8, t) queues it with the loader when it has entries (VERIFIED 0x41F000..0x41F036). The trigger dtor
        // nulls +0xA0 and takes t off that list (0x420EC7 -> 0x479100), so a reap stays safe. The loader's walk reads only the request
        // (+0xA0, its owner's zone byte +0xE4; 0x47A040..0x47A110, VERIFIED): no trigger call. When it serves the files: UNKNOWN.
        if (c.vt1 != kVt1Std && Rd(Rd(t) + 4) == c.vt1 && !(Rd(t + 0x10C) & 0x800) && !Rd(t + 0xA0)) GameTrigPreload(t, 0, 1);
    }
    // the engine's own body creation
    int r = 0;
    const char* sw = SpSendSpawn(t, &r);
    if (sw) { SpMarkReap(t); _snprintf_s(out, cap, _TRUNCATE, "0x75 refused: %s (the new trigger is reaped)", sw); return SPO_REFUSED; }
    DWORD item = 0;
    const bool body = BodyOf(t, &item);
    SpRec* rec = SpAddRec(q.op == SO_CLASS ? SK_CLASS : q.op == SO_COPY ? SK_CLEAN : SK_EXACT, t, cls, q.op == SO_CLASS ? q.var.srcIdx : q.idx, c.name);
    char pos[48], label[64];
    SpFmtPos(pl.pos, pos, sizeof(pos));
    const char* nice = body ? GPEnemyNiceName(t) : NULL;
    _snprintf_s(label, sizeof(label), _TRUNCATE, "%s%s%s", c.name, nice ? " " : "", nice ? nice : "");
    if (rec) { strncpy_s(rec->name, sizeof(rec->name), nice ? nice : c.name, _TRUNCATE); rec->item = item; rec->started = body; }
    if (!rec) { // 64 records: the spawn happened (it cannot be taken back), it just is not listed
        GPLog("spawn: record table full: the new trigger 0x%08X is not listed", t);
    }
    if (!body) {
        // 0x75 returned but no body (design m1: unreachable except the engine refusing): the engine reaps it
        SpMarkReap(t);
        _snprintf_s(out, cap, _TRUNCATE, "sp#%u %s: 0x75 r=%d but no body (the class refused; the trigger is reaped)", rec ? rec->serial : 0, label, r);
        if (rec) SpRecGone(*rec, "no body");
        return SPO_REFUSED;
    }
    GPLockSet(t, nice);
    if (rec) SpEvent("spawned", *rec, pl.pos, q.op == SO_CLASS ? "class spawn" : q.op == SO_COPY ? "copy (clean)" : "clone"); // v9.5 spmcp
    const DWORD d4 = Rd(t + 0x1C);
    _snprintf_s(out, cap, _TRUNCATE, "sp#%u %s %s at %s zone 0x%04X yaw %.0f (%s): t 0x%08X d4 0x%08X (row60 %u ^ %u)%s | 0x75 r=%d body 0x%08X%s", rec ? rec->serial : 0,
                q.op == SO_CLASS ? "Spawn" : q.op == SO_COPY ? "Copy" : "Duplicate", label, pos, (unsigned)pl.zone, pl.yaw * 57.29578f, pl.how, t, d4, (unsigned)c.rowWeap,
                (unsigned)(d4 & 1), note, r, item, "");
    if (pl.danger >= 0 && pl.dangerText[0]) { const size_t n = strlen(out); _snprintf_s(out + n, cap - n, _TRUNCATE, " | at the spot: %s", pl.dangerText); }
    SpQueueFollow(q, t, 0);
    return SPO_RAN;
}

// ============================================================================================
// Placed enemies: Spawn now (design 3.6, with the section 10 fixes: +0xF4 = 1e6 always, record gf / state / +0xF4)
// ============================================================================================
static int SpDoPlaced(const SpReq& q, char* out, size_t cap, bool group) {
    SpGate g;
    SpFacts f;
    const char* why = SpGateOp(q, &g, &f);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    if (g.confirm[0] && !q.confirmed && !group) {
        SpArm(q, GPKEY_SPAWN_NOW, q.t);
        _snprintf_s(out, cap, _TRUNCATE, "needs the second click: %s", g.confirm);
        return SPO_ARMED;
    }
    SpRec* rec = SpAddRec(group ? SK_GROUP : SK_PLACED, q.t, f.cls, 0, GPTrigTypeName(f.type));
    if (!rec) { strcpy_s(out, cap, "refused: the record table is full (64): Despawn some first"); return SPO_REFUSED; }
    rec->gf0 = f.gf; rec->st0 = f.state; rec->r20 = f.r2;
    if (ProxyCfg()->spawnKeepZone || q.keepZone) Wd(q.t + 0x10C, Rd(q.t + 0x10C) | 0x4000);
    Wf(q.t + 0xF4, kBigR2); // what OB_Cutscene does before its 0x75 (0x418E30); M2: without it the body fades / is killed out of range
    int r = 0;
    const char* sw = SpSendSpawn(q.t, &r);
    if (sw) {
        Wd(q.t + 0x10C, f.gf); Wf(q.t + 0xF4, f.r2); // nothing was sent: put the two writes back
        memset(rec, 0, sizeof(*rec));
        _snprintf_s(out, cap, _TRUNCATE, "0x75 refused: %s", sw);
        return SPO_REFUSED;
    }
    DWORD item = 0;
    const bool body = BodyOf(q.t, &item);
    rec->item = item; rec->started = body;
    const char* nice = body ? GPEnemyNiceName(q.t) : NULL;
    if (nice) strncpy_s(rec->name, sizeof(rec->name), nice, _TRUNCATE);
    _snprintf_s(out, cap, _TRUNCATE, "sp#%u %s #%u %s: before \"%s\", gf 0x%X -> 0x%X, state 0x%X -> 0x%X, +0xF4 %.0f -> 1e6 | 0x75 r=%d %s", rec->serial,
                group ? "Group spawn" : "Spawn now", (unsigned)f.idx, GPTrigTypeName(f.type), "waiting", f.gf, Rd(q.t + 0x10C), f.state, Rd(q.t + 0x110), f.r2, r,
                body ? "body ok" : "no body yet (checked again for 2.5 s)");
    if (body && !group) GPLockSet(q.t, nice); // a group keeps the focus where it is
    SpEvent("spawned", *rec, f.pos, body ? (group ? "group member, body ok" : "placed early, body ok") : (group ? "group member, no body yet" : "placed early, no body yet")); // v9.5 spmcp
    return SPO_RAN;
}

// ---- message ops: Enable, Open box, Wake squad / area (one message, one tick) ----
static int SpDoMessage(const SpReq& q, char* out, size_t cap) {
    SpGate g;
    SpFacts f;
    const char* why = SpGateOp(q, &g, &f);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    const int key = q.op == SO_ENABLE ? GPKEY_SPAWN_ENABLE : q.op == SO_BOX ? GPKEY_SPAWN_BOX : GPKEY_SPAWN_WAKE_PARENT;
    if (g.confirm[0] && !q.confirmed) { SpArm(q, key, q.t); _snprintf_s(out, cap, _TRUNCATE, "needs the second click: %s", g.confirm); return SPO_ARMED; }
    const DWORD target = q.op == SO_ENABLE ? q.t : q.aux;
    const DWORD msg = q.op == SO_BOX ? M_OPENBOX : M_ENABLE;
    int r = 0;
    const char* w2 = "";
    if (GPObjSendNow(target, msg, &r, &w2) != 0) { _snprintf_s(out, cap, _TRUNCATE, "send refused: %s", w2); return SPO_REFUSED; }
    const char* nm = q.op == SO_ENABLE ? "Enable" : q.op == SO_BOX ? "Open box" : "Wake";
    _snprintf_s(out, cap, _TRUNCATE, "%s #%u (0x%08X -> %s #%u): r=%d; the enemy #%u then spawns under the engine's range / zone / parent rules (gf 0x%X, state 0x%X)", nm,
                (unsigned)f.idx, msg, GPTrigTypeName(SpTypeOf(Rd(target))), (unsigned)Rw(target + 0x134), r, (unsigned)f.idx, Rd(q.t + 0x10C), Rd(q.t + 0x110));
    return SPO_RAN;
}

// ============================================================================================
// Spawn group (design 1.3): the members of the focus's generated group that are statically and live safe, one per tick
// ============================================================================================
struct IdxT { WORD idx; DWORD t; };
static IdxT g_moList[2048];
static int g_moListN = 0;
static bool MoListVisitor(DWORD t, void* ctx) {
    (void)ctx;
    if (g_moListN >= 2048) return false;
    if (Rd(t + 0x100) != kMoFamily || (Rd(t + 0x110) & 0x80000)) return true;
    g_moList[g_moListN].idx = Rw(t + 0x134);
    g_moList[g_moListN].t = t;
    g_moListN++;
    return true;
}
static void SpMoListBuild() {
    g_moListN = 0;
    __try { GPWalkLiveTriggers(MoListVisitor, NULL); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static DWORD SpMoByIdx(WORD idx) { for (int i = 0; i < g_moListN; i++) if (g_moList[i].idx == idx) return g_moList[i].t; return 0; }

struct SpGroup { int total, nSafe, nStatic, skipped; WORD idx[SP_MAXGRP]; char skipText[200]; bool ok; WORD anchor; };
static void SpGroupCollect(const SpFacts& lf, SpGroup* G) {
    memset(G, 0, sizeof(*G));
    bool stale = false;
    const GPSpPend* p = SpPendOf(lf, &stale);
    if (!p) { strcpy_s(G->skipText, sizeof(G->skipText), stale ? "generated row stale (patched map)" : "no generated row for this trigger"); return; }
    if (p->group == 0xFFFF) { strcpy_s(G->skipText, sizeof(G->skipText), "it has no spawn group (nothing gates it, or only unknown enablers)"); return; }
    G->anchor = p->group;
    const GPSpMap* m = SpMapNow();
    const GPSpPend* q0 = GPSpMapPend(m);
    SpMoListBuild();
    int nReason[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; m && i < (int)m->pN; i++) {
        const GPSpPend& q = q0[i];
        if (q.group != p->group) continue;
        G->total++;
        const bool st = (q.mech == SPM_DIS || q.mech == SPM_PDIS || q.mech == SPM_ZONE || q.mech == SPM_SQUAD || q.mech == SPM_CHILD) && !(q.hz & kGPSpGroupExcludeMask);
        if (!st) { nReason[0]++; continue; }
        G->nStatic++;
        const DWORD t = SpMoByIdx(q.idx);
        SpFacts f;
        if (!t || SpReadFacts(t, &f) != 1 || !f.isMO || f.dyn) { nReason[1]++; continue; }          // not resident
        if (f.body || f.dead || f.awake || (f.state & 0x1800) || f.stored == 2) { nReason[2]++; continue; } // has a body / dead / killed / saved dead
        if (f.tmpl) { nReason[0]++; continue; }
        char b[160];
        if (SpWakeCrash(f, b, sizeof(b))) { nReason[3]++; continue; }
        if (f.zone == 0xFFFF || (f.zoneKnown && !(f.zoneAct && f.zoneLoad))) { nReason[4]++; continue; } // zone not loaded
        if (G->nSafe < SP_MAXGRP) G->idx[G->nSafe++] = q.idx; else nReason[5]++;
    }
    G->skipped = G->total - G->nSafe;
    _snprintf_s(G->skipText, sizeof(G->skipText), _TRUNCATE, "%d skipped: %d by hazard bits / template, %d not resident, %d with a body / killed / saved dead, %d would crash, %d zone not loaded%s",
                G->skipped, nReason[0], nReason[1], nReason[2], nReason[3], nReason[4], nReason[5] ? ", rest over the cap" : "");
    G->ok = true;
}

// ============================================================================================
// Jobs (one at a time, one step per tick): follow-up, Respawn, Start wave, group
// ============================================================================================
typedef DWORD(__fastcall* ObjSet_t)(void* tab, void* edx, DWORD key, DWORD v);                   // 0x476CE0 ret 8 (E_ObjStateSet)
static const ObjSet_t GameObjStateSet = (ObjSet_t)0x00476CE0;
static const DWORD kIdxDeathTask = 0x00915634;                                                   // motor task index global (as gpig_objact.cpp)

static bool SpDying(DWORD item) { // the body has a Death task (a kill is running)
    const DWORD h = Rd(item + 0x144), tasks = h >= 0x10000 ? Rd(h + 0x4EC) : 0, di = Rd(kIdxDeathTask);
    return tasks && di < 256 && Rd(tasks + 4 * di) != 0;
}

static void SpStartJobFor(const SpReq& q, const SpFacts& f, int kind, const char* what) {
    memset(&g_job, 0, sizeof(g_job));
    g_job.active = true; g_job.kind = kind; g_job.t = q.t; g_job.tVt = q.tVt; g_job.sub = q.sub; g_job.idx = q.idx; g_job.map = q.map;
    g_job.tStart = GetTickCount(); g_job.tPhase = g_job.tStart;
    strncpy_s(g_job.what, sizeof(g_job.what), what, _TRUNCATE);
    g_job.mcp = q.rpcId != 0; // v9.5 fix
    (void)f;
}

static int SpStartRespawn(const SpReq& q, char* out, size_t cap) {
    SpGate g;
    SpFacts f;
    const char* why = SpGateOp(q, &g, &f);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    if (g.confirm[0] && !q.confirmed) { SpArm(q, GPKEY_SPAWN_RESPAWN, q.t); _snprintf_s(out, cap, _TRUNCATE, "needs the second click: %s", g.confirm); return SPO_ARMED; }
    SpRec* rec = SpAddRec(SK_PLACED, q.t, f.cls, 0, GPTrigTypeName(f.type));
    if (!rec) { strcpy_s(out, cap, "refused: the record table is full (64)"); return SPO_REFUSED; }
    rec->gf0 = f.gf; rec->st0 = f.state; rec->r20 = f.r2;
    SpStartJobFor(q, f, JB_RESPAWN, "Respawn");
    g_job.serial = rec->serial;
    SpJobPhase(0);
    _snprintf_s(out, cap, _TRUNCATE, "Respawn #%u started: %sstate 0x%X -> 0xBB -> 0x75 (sp#%u)", (unsigned)f.idx, f.stored == 2 ? "stored dead cleared -> " : "", f.state, rec->serial);
    return SPO_RAN;
}
static int SpStartWave(const SpReq& q, char* out, size_t cap) {
    SpGate g;
    SpFacts f;
    const char* why = SpGateOp(q, &g, &f);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    SpStartJobFor(q, f, JB_WAVE, "Start wave");
    SpJobPhase(0);
    _snprintf_s(out, cap, _TRUNCATE, "Start wave #%u started: template %s -> controller %s", (unsigned)f.idx, (f.gf & 1) ? "0x22" : "already enabled", "0x22 if disabled");
    return SPO_RAN;
}
static int SpStartGroup(const SpReq& q, char* out, size_t cap) {
    SpGate g;
    SpFacts f;
    const char* why = SpGateOp(q, &g, &f);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return SPO_REFUSED; }
    SpGroup G;
    SpGroupCollect(f, &G);
    if (!G.ok || !G.nSafe) { _snprintf_s(out, cap, _TRUNCATE, "refused: no safe member in the group (%s)", G.skipText); return SPO_REFUSED; }
    if (!q.confirmed) {
        SpArm(q, GPKEY_SPAWN_GROUP, q.t);
        _snprintf_s(out, cap, _TRUNCATE, "needs the second click: %d of %d members spawn early, %s", G.nSafe, G.total, G.skipText);
        return SPO_ARMED;
    }
    SpStartJobFor(q, f, JB_GROUP, "Spawn group");
    g_job.n = G.nSafe;
    for (int k = 0; k < G.nSafe; k++) g_job.gIdx[k] = G.idx[k];
    SpJobPhase(0);
    _snprintf_s(out, cap, _TRUNCATE, "Spawn group (anchor #%u): %d of %d members, one per tick; %s", (unsigned)G.anchor, G.nSafe, G.total, G.skipText);
    return SPO_RAN;
}

static bool SpFollowEnemy(DWORD t, WORD idx) { // Allied / Hold through the shared enemy ops (the new body is focused: Focus rule)
    GPEnemyRef ref;
    memset(&ref, 0, sizeof(ref));
    ref.t = t; ref.tVt = Rd(t); ref.sub = Rd(t + 0x104); ref.idx = idx;
    bool ok = true;
    if (g_job.allied) ok = GPQueueEnemy(ref, EOP_ALLY, 0, 0.0f) && ok;
    if (g_job.hold) ok = GPQueueEnemy(ref, EOP_HOLD, 1, 0.0f) && ok;
    return ok;
}

static void SpJobStep() { // caller holds SEH
    SpJob& j = g_job;
    if (!SpOn()) { SpJobEnd("STOPPED: switched off (Settings > Spawn)"); return; }
    if (j.mcp && !GPRpcActionsOn()) { SpJobEnd("STOPPED: the assistant's job: [MCP] Server / AllowActions is off"); return; } // v9.5 fix: kill switch
    if (j.map != Rd(kMapHash)) { SpJobEnd("ABORTED: the level changed"); return; }
    if (GetTickCount() - j.tStart > 20000) { SpJobEnd("ABORTED: 20 s safety limit in phase %s", SpJobPhaseText()); return; }
    SpFacts f;
    if (SpReadFacts(j.t, &f) != 1 || !SpLiveHas(j.t) || f.vt != j.tVt || f.sub != j.sub) { SpJobEnd("ABORTED: the trigger left the live list (reaped / unloaded)"); return; }
    switch (j.kind) {
    case JB_FOLLOW: {
        if (!f.body) { if (GetTickCount() - j.tPhase > 2500) SpJobEnd("no body after 2.5 s: Allied / Hold not applied"); return; }
        const DWORD h = Rd(f.item + 0x144);
        if (h < 0x10000) { if (GetTickCount() - j.tPhase > 2500) SpJobEnd("no handler: Allied / Hold not applied"); return; }
        const bool ok = SpFollowEnemy(j.t, j.idx);
        SpJobEnd("%s%s%s queued as enemy ops%s", j.allied ? "Allied" : "", j.allied && j.hold ? " + " : "", j.hold ? "Hold" : "", ok ? "" : " (a gate refused one: see the log)");
        return;
    }
    case JB_RESPAWN: {
        SpRec* rec = SpRecBySerial(j.serial);
        if (j.phase == 0) {
            const DWORD key = f.key;
            if (KeyValid(key)) {
                const int sv = ObjStateRead(key);
                if (sv == 2) { GameObjStateSet((void*)kObjTable, 0, key, 0); GPObjLogLine("   sp: stored state (key 0x%08X) 2 -> %d", key, ObjStateRead(key)); }
            }
            Wf(j.t + 0xF4, kBigR2); // M2: always 1e6 (the cutscene precedent)
            int r = 0;
            const char* w = "";
            if (GPObjSendNow(j.t, M_ALLOW, &r, &w) != 0) { if (GetTickCount() - j.tPhase > 3000) SpJobEnd("ABORTED: 0xBB not sent: %s", w); return; }
            GPObjLogLine("   sp: 0xBB allow respawn -> r=%d; state 0x%X gf 0x%X", r, Rd(j.t + 0x110), Rd(j.t + 0x10C));
            SpJobPhase(1);
            return;
        }
        if (j.phase == 1) {
            if (f.body) { if (rec) { rec->item = f.item; rec->started = true; SpEvent("spawned", *rec, f.pos, "respawn"); } GPLockSet(j.t, GPEnemyNiceName(j.t)); SpJobEnd("done: spawned by its own wake (vt[6]) after 0xBB: body 0x%08X", f.item); return; }
            if (f.state & 0x800) { if (++j.tries > 3) { SpJobEnd("ABORTED: the no-spawn latch 0x800 keeps coming back"); return; } SpJobPhase(0); return; }
            if (f.state & 1) { if (GetTickCount() - j.tPhase > 1500) SpJobEnd("ABORTED: awake without a body: the engine ignores 0x75 then (0x42FD82)"); return; }
            int r = 0;
            const char* sw = SpSendSpawn(j.t, &r);
            if (sw) { if (GetTickCount() - j.tPhase > 3000) SpJobEnd("ABORTED: 0x75 not sent: %s", sw); return; }
            GPObjLogLine("   sp: 0x75 spawn now -> r=%d", r);
            SpJobPhase(2);
            return;
        }
        if (f.body) { if (rec) { rec->item = f.item; rec->started = true; SpEvent("spawned", *rec, f.pos, "respawn"); } GPLockSet(j.t, GPEnemyNiceName(j.t)); SpJobEnd("done: body 0x%08X, stored %d", f.item, f.stored); return; }
        if (GetTickCount() - j.tPhase > 2500) SpJobEnd("no body 2.5 s after 0x75: out of range / zone, or the class refused to spawn");
        return;
    }
    case JB_WAVE: {
        int r = 0;
        const char* w = "";
        if (j.phase == 0) {
            if (f.gf & 1) {
                if (GPObjSendNow(j.t, M_ENABLE, &r, &w) != 0) { if (GetTickCount() - j.tPhase > 3000) SpJobEnd("ABORTED: 0x22 to the template not sent: %s", w); return; }
                GPObjLogLine("   sp: template #%u 0x22 -> r=%d (gf 0x%X)", (unsigned)f.idx, r, Rd(j.t + 0x10C));
            }
            SpJobPhase(1);
            return;
        }
        DWORD ctl = 0;
        int guard = 0;
        for (DWORD node = Rd(j.t + 0x8C); node && guard < 64; node = Rd(node + 4), guard++) {
            const DWORD c = Rd(node + 8);
            if (c >= 0x10000 && (Rd(c + 0x104) == 0x1F0000DE || Rd(c + 0x104) == 0x1F00009C)) { ctl = c; break; }
        }
        if (!ctl) { SpJobEnd("done: no spawn controller child found (template alone)"); return; }
        if (Rd(ctl + 0x10C) & 1) {
            if (GPObjSendNow(ctl, M_ENABLE, &r, &w) != 0) { if (GetTickCount() - j.tPhase > 3000) SpJobEnd("ABORTED: 0x22 to the controller not sent: %s", w); return; }
            GPObjLogLine("   sp: controller #%u 0x22 -> r=%d", (unsigned)Rw(ctl + 0x134), r);
        }
        if (Rd(ctl + 0x104) == 0x1F0000DE)
            SpJobEnd("done: controller #%u alive %d / d0 %d, total %d / d1 %d, timer %.1f s (INFERRED offsets +0x150 / +0x158 / +0x138); the player must be inside the template's radius",
                     (unsigned)Rw(ctl + 0x134), (int)Rd(ctl + 0x150), (int)Rd(ctl + 0x0C), (int)Rd(ctl + 0x158), (int)Rd(ctl + 0x10), Rf(ctl + 0x138));
        else SpJobEnd("done: controller #%u enabled", (unsigned)Rw(ctl + 0x134));
        return;
    }
    case JB_GROUP: {
        if (j.i >= j.n) { SpJobEnd("done: %d spawned early, %d skipped at their turn", j.done, j.skipped); return; }
        const WORD idx = j.gIdx[j.i++];
        SpMoListBuild();
        const DWORD t = SpMoByIdx(idx);
        SpFacts mf;
        if (!t || SpReadFacts(t, &mf) != 1) { j.skipped++; GPObjLogLine("   sp: group member #%u not resident any more: skipped", (unsigned)idx); return; }
        SpReq mq;
        memset(&mq, 0, sizeof(mq));
        mq.op = SO_PLACED; mq.member = true; mq.confirmed = true; mq.when = GetTickCount(); mq.epoch = g_epoch;
        mq.t = t; mq.tVt = mf.vt; mq.sub = mf.sub; mq.idx = mf.idx; mq.map = Rd(kMapHash);
        char out[300];
        const int po = SpDoPlaced(mq, out, sizeof(out), true);
        GPObjLogLine("%s", out);
        if (po == SPO_RAN) j.done++; else j.skipped++;
        return;
    }
    }
    SpJobEnd("ABORTED: job kind %d", j.kind);
}

// ============================================================================================
// Records: despawn / put back (design 3.7 with the BLOCKER B1 fix: 0x21, never 0x79) and per-frame validation
// ============================================================================================
static void SpRecLog(SpRec& r, const char* fmt, ...) {
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    strncpy_s(r.opText, sizeof(r.opText), b, _TRUNCATE); // v9.5 spmcp: the last line is the text of an MCP call's answer
    char kt[48];
    const int o = r.opMcp ? GPObjLogSource(1) : -2; // v9.5 fix: lines of an assistant's op (also on later ticks / frames) are src mcp
    GPObjLogLine("sp#%u %s #%u %s: %s", r.serial, r.name, (unsigned)r.idx, RecKindText(r, kt, sizeof(kt)), b);
    if (o != -2) GPObjLogSource(o);
}

static void SpRecOp(SpRec& r) { // one step of a pending record op; caller holds SEH
    SpFacts f;
    if (SpReadFacts(r.t, &f) != 1 || !SpLiveHas(r.t) || f.vt != r.tVt || f.sub != r.sub) { // gone: the frame validator logs it
        strcpy_s(r.opText, sizeof(r.opText), "the trigger left the live list (gone)");
        r.rop = ROP_NONE;
        return;
    }
    const bool dyn = r.kind == SK_CLASS || r.kind == SK_CLEAN || r.kind == SK_EXACT;
    if (r.rop == ROP_DESPAWN) {
        if (r.ropPhase == 0) {
            if (f.body) {
                int rr = 0;
                const char* w = "";
                if (GPObjSendNow(r.t, M_DISABLE, &rr, &w) != 0) { if (GetTickCount() - r.tRop > 3000) { SpRecLog(r, "Despawn refused: %s", w); r.rop = ROP_NONE; } return; }
                SpRecLog(r, "0x21 despawn -> r=%d, gf 0x%X", rr, Rd(r.t + 0x10C));
            } else {
                Wd(r.t + 0x10C, Rd(r.t + 0x10C) | 1);
                SpRecLog(r, "bodyless: gf bit0 set");
            }
            Wd(r.t + 0x110, Rd(r.t + 0x110) | 0x1000 | 0x100000); // reaped on the first UpdateTriggers after the body sweep (0x4730F3 -> 0x46D4C0)
            r.ropPhase = 1; r.tRop = GetTickCount();
            return;
        }
        if (GetTickCount() - r.tRop > 10000) { SpRecLog(r, "10 s after the reap bits it is in the live list (frozen under a sleeping parent?): it is reaped when the parent wakes"); r.rop = ROP_NONE; }
        return;
    }
    if (r.rop != ROP_PUTBACK || dyn) { strcpy_s(r.opText, sizeof(r.opText), "not a put-back record"); r.rop = ROP_NONE; return; }
    if (r.killed && r.ropPhase == 0) { SpRecLog(r, "killed after the early spawn: nothing to undo"); r.rop = ROP_NONE; return; }
    if (r.ropPhase == 0) { // body away through 0x21 (gf bit0 set first: never Deactivate a bodied trigger without it)
        if (f.body) {
            if (SpDying(f.item)) { r.killed = true; SpRecLog(r, "killed while putting back: nothing to undo"); r.rop = ROP_NONE; return; }
            int rr = 0;
            const char* w = "";
            if (GPObjSendNow(r.t, M_DISABLE, &rr, &w) != 0) { if (GetTickCount() - r.tRop > 3000) { SpRecLog(r, "Put back refused: %s", w); r.rop = ROP_NONE; } return; }
            SpRecLog(r, "0x21 -> r=%d, gf 0x%X", rr, Rd(r.t + 0x10C));
        }
        r.ropPhase = 1; r.tRop = GetTickCount();
        return;
    }
    if (r.ropPhase == 1) { // wait for the sweep to free the body (0x60BE55 after UpdateTriggers)
        if (f.body) {
            if (SpDying(f.item)) { r.killed = true; SpRecLog(r, "killed while putting back: nothing to undo"); r.rop = ROP_NONE; return; }
            if (GetTickCount() - r.tRop > 10000) { SpRecLog(r, "Put back aborted: the body exists 10 s after 0x21"); r.rop = ROP_NONE; }
            return;
        }
        if ((f.state & 0x1800) && !(r.st0 & 0x1800)) { // a latch appeared (0xBB clears it, one message per tick)
            int rr = 0;
            const char* w = "";
            if (GPObjSendNow(r.t, M_ALLOW, &rr, &w) != 0) { if (GetTickCount() - r.tRop > 3000) { SpRecLog(r, "Put back: 0xBB refused: %s", w); r.rop = ROP_NONE; } return; }
            SpRecLog(r, "0xBB cleared the latch (state 0x%X)", Rd(r.t + 0x110));
        }
        // restore in ONE drain (B1): gf bit0 / bit14 and the radius, so this tick's UpdateTriggers sees the waiting state again
        const DWORD gfNow = Rd(r.t + 0x10C);
        Wd(r.t + 0x10C, (gfNow & ~0x4001u) | (r.gf0 & 0x4001u));
        Wf(r.t + 0xF4, r.r20);
        SpRecLog(r, "restored: gf 0x%X -> 0x%X, +0xF4 -> %.0f, state 0x%X%s", gfNow, Rd(r.t + 0x10C), r.r20, Rd(r.t + 0x110),
                 (r.gf0 & 1) ? " (waiting again: progression spawns it later)" : " (reset to home: the engine's range rule may spawn it again)");
        r.ropPhase = 2; r.tRop = GetTickCount();
        return;
    }
    // phase 2: verify
    const bool ok = !f.body;
    SpRecLog(r, "put back %s: body %s, state 0x%X, gf 0x%X", ok ? "done" : "INCOMPLETE", f.body ? "present" : "gone", Rd(r.t + 0x110), Rd(r.t + 0x10C));
    r.rop = ROP_NONE;
    SpRecGone(r, "put back");
}

// v9.5 spmcp: the first TICK step of an op queued by an MCP call: the call answers "started" (the op goes on over several ticks;
// its end is the Action log and the "spawner" events), or refused when the op ended at once. A claimed call cannot stay open
// across ticks (the RPC janitor would answer it as lost), so this is the only report.
static void SpRecReport(SpRec& r) {
    if (!r.rpcClaimed) return;
    const DWORD id = r.rpcId;
    r.rpcId = 0; r.rpcClaimed = false;
    const char* what = (r.kind == SK_PLACED || r.kind == SK_GROUP) ? "put back" : "despawn";
    char t[240];
    if (r.rop) {
        _snprintf_s(t, sizeof(t), _TRUNCATE, "%s started: %s", what, r.opText[0] ? r.opText : "the message slot was busy, retried each tick for up to 3 s");
        GPRpcOnReqDone(id, GPRD_RAN, 0, t);
    } else {
        _snprintf_s(t, sizeof(t), _TRUNCATE, "%s did not run: %s", what, r.opText[0] ? r.opText : "it ended at once (see the Action log)");
        GPRpcOnReqDone(id, GPRD_RAN, -32006, t);
    }
}
static void SpRecOpsTick() { // up to 4 steps per tick
    int steps = 0;
    for (int i = 0; i < SP_MAXREC && steps < 4; i++) {
        SpRec& r = g_rec[i];
        if (!r.used || r.gone || !r.rop) continue;
        if (r.rpcId && !r.rpcClaimed) { // v9.5 spmcp: a cancelled / timed-out / killed assistant call never runs its op
            if (!GPRpcClaim(r.rpcId)) { GPLog("spawn: [MCP] #%u record op skipped: the call was cancelled or timed out", (unsigned)r.rpcId); r.rpcId = 0; r.rop = ROP_NONE; continue; }
            r.rpcClaimed = true;
        }
        r.opText[0] = 0;
        const int o = GPObjLogSource(r.opMcp ? 1 : 0); // v9.5 fix: every line of this step (incl. the send path's) has the op's source
        SpRecOp(r);
        GPObjLogSource(o);
        steps++;
        SpRecReport(r);
    }
}

// ---- frame validation: ONE live-list walk marks the records whose trigger is in the list ----
static DWORD g_seen[256];
static bool SeenVisitor(DWORD t, void* ctx) { // hash set of the live triggers that match a record
    (void)ctx;
    for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && !g_rec[i].gone && g_rec[i].t == t) { for (unsigned h = (t >> 4) & 255; ; h = (h + 1) & 255) { if (!g_seen[h] || g_seen[h] == t) { g_seen[h] = t; break; } } return true; }
    return true;
}
static bool SeenHas(DWORD t) { for (unsigned h = (t >> 4) & 255, k = 0; k < 256; h = (h + 1) & 255, k++) { if (!g_seen[h]) return false; if (g_seen[h] == t) return true; } return false; }

static void SpRecRefreshOne(SpRec& r, const float* pl, bool plOk) { // caller holds SEH; the trigger is in the live list
    SpFacts f;
    if (SpReadFacts(r.t, &f) != 1 || f.vt != r.tVt || f.sub != r.sub || f.idx != r.idx) {
        SpRecDropOp(r, "the record's trigger changed");
        SpRecGone(r, "trigger changed");
        SpRecLog(r, "gone: the trigger at that address is another object (freed and reused)");
        return;
    }
    r.item = f.item;
    if (f.body && !r.started) { r.started = true; }
    r.frozen = f.firstAsleep >= 0;
    r.dist = plOk ? sqrtf((f.pos[0] - pl[0]) * (f.pos[0] - pl[0]) + (f.pos[1] - pl[1]) * (f.pos[1] - pl[1]) + (f.pos[2] - pl[2]) * (f.pos[2] - pl[2])) : -1.0f;
    char st[48] = "";
    int kind = -1;
    if (f.body) kind = GPEnemyStateTag(r.t, f.type, st, sizeof(st));
    if (kind < 0) strcpy_s(st, sizeof(st), f.body ? "body" : (f.state & 0x1800) ? "killed" : "no body");
    if (!f.body && r.started && !r.killed && (f.state & 0x1800)) { r.killed = true; SpRecLog(r, "killed after %.1f s", (GetTickCount() - r.tBorn) / 1000.0f); }
    const bool dynRec = r.kind == SK_CLASS || r.kind == SK_CLEAN || r.kind == SK_EXACT;
    if (dynRec && !f.body && r.started && !f.awake && !(f.state & 0x1800) && f.parent < 0x10000) // M1: area unloaded: asleep, bodyless, unlatched
        strcpy_s(st, sizeof(st), "area unloaded: returns when it reloads");
    if (r.frozen) _snprintf_s(r.state, sizeof(r.state), _TRUNCATE, "%s, frozen (parent #%u asleep)", st, (unsigned)f.anc[f.firstAsleep].idx);
    else strncpy_s(r.state, sizeof(r.state), st, _TRUNCATE);
}

static void SpRecordsFrame(int frame) {
    bool any = false;
    for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && !g_rec[i].gone) any = true;
    if (!any || (frame & 7) != 0) return;
    memset(g_seen, 0, sizeof(g_seen));
    __try { GPWalkLiveTriggers(SeenVisitor, NULL); } __except (EXCEPTION_EXECUTE_HANDLER) { return; } // exception: leave the records alone this time
    float pl[4], yaw;
    bool plOk = false;
    __try { plOk = SpPlayer(pl, &yaw); } __except (EXCEPTION_EXECUTE_HANDLER) { plOk = false; }
    for (int i = 0; i < SP_MAXREC; i++) {
        SpRec& r = g_rec[i];
        if (!r.used || r.gone) continue;
        if (!SeenHas(r.t)) {
            const char* why = r.rop == ROP_DESPAWN ? "despawned" : r.killed ? "killed, then reaped" : "reaped / unloaded";
            SpRecDropOp(r, "the record's trigger was reaped");
            SpRecGone(r, why);
            SpRecLog(r, "%s after %.1f s", r.goneWhy, (GetTickCount() - r.tBorn) / 1000.0f);
            continue;
        }
        __try { SpRecRefreshOne(r, pl, plOk); } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(r.state, sizeof(r.state), "?"); }
        if (!r.started && r.kind != SK_CLASS && GetTickCount() - r.tBorn > 2500 && !r.killed) { // an early spawn that never got a body
            r.started = true; // log once
            SpRecLog(r, "no body 2.5 s after 0x75: out of range / zone, or the class refused to spawn");
        }
    }
}

void GPSpawnFrame() {
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    SpInitOnce();
    __try {
        const int flow = GameFlowId();
        const DWORD map = Rd(kMapHash), darwin = Rd(kDarwinItem);
        bool reset = SpFlowResetsLevel(flow) && g_lastFlow != flow;
        if (map != g_epochMap && g_epochMap) reset = true;
        if (darwin != g_epochDarwin && g_epochDarwin && darwin && flow == 3) reset = true;
        if (reset) { g_epoch++; SpDropAll(SpFlowResetsLevel(flow) ? "level load / unload" : "map or player changed"); }
        g_lastFlow = flow;
        g_epochMap = map; if (darwin) g_epochDarwin = darwin;
        static int s_frame = 0;
        if (flow == 3 || flow == 4) SpRecordsFrame(++s_frame);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ============================================================================================
// TICK
// ============================================================================================
static void SpReport(const SpReq& q, int po, const char* text) {
    if (q.rpcId) GPRpcOnReqDone(q.rpcId, po == SPO_EXPIRED ? GPRD_EXPIRED : GPRD_RAN, po == SPO_ARMED ? -32002 : po == SPO_REFUSED ? -32006 : 0, text);
}
static void SpRunReq() { // caller holds SEH
    const SpReq q = g_req;
    memset(&g_req, 0, sizeof(g_req));
    if (q.rpcId && !GPRpcClaim(q.rpcId)) { GPLog("spawn: [MCP] #%u request skipped: the call was cancelled or timed out", q.rpcId); return; }
    char out[420];
    int po = SPO_REFUSED;
    if (GetTickCount() - q.when > 3000) { po = SPO_EXPIRED; strcpy_s(out, sizeof(out), "expired: not run within 3 s"); }
    else if (q.epoch != g_epoch) { strcpy_s(out, sizeof(out), "refused: the level changed since the click"); }
    else {
        g_spCurT = 0;
        switch (q.op) {
        case SO_CLASS: case SO_DUP: case SO_COPY: po = SpDoSpawn(q, out, sizeof(out)); break;
        case SO_PLACED: po = SpDoPlaced(q, out, sizeof(out), false); break;
        case SO_ENABLE: case SO_BOX: case SO_WAKEANC: po = SpDoMessage(q, out, sizeof(out)); break;
        case SO_RESPAWN: po = SpStartRespawn(q, out, sizeof(out)); break;
        case SO_WAVE: po = SpStartWave(q, out, sizeof(out)); break;
        case SO_GROUP: po = SpStartGroup(q, out, sizeof(out)); break;
        default: strcpy_s(out, sizeof(out), "refused: unknown operation");
        }
    }
    g_spCurT = 0;
    SpLast(po == SPO_RAN ? 1 : po == SPO_ARMED ? 2 : 3, "%s", out);
    SpReport(q, po, out);
}

static void SpTickBody() {
    if (!SpOn()) { // switched off: a running job stops, a waiting request is refused (readouts keep working)
        if (g_job.active) { const int o = GPObjLogSource(g_job.mcp ? 1 : 0); SpJobEnd("STOPPED: switched off (Settings > Spawn)"); GPObjLogSource(o); }
        if (g_req.op) {
            const SpReq q = g_req;
            memset(&g_req, 0, sizeof(g_req));
            if (!q.rpcId || GPRpcClaim(q.rpcId)) SpReport(q, SPO_REFUSED, "refused: the spawner is switched off: Settings > Spawn > Enabled"); // v9.5 spmcp: the call is claimed before it is answered
        }
        for (int i = 0; i < SP_MAXREC; i++) SpRecDropOp(g_rec[i], "the spawner was switched off: Settings > Spawn > Enabled"); // v9.5 spmcp
        return;
    }
    bool ran = false;
    if (g_req.op && !g_job.active) { SpRunReq(); ran = true; }
    else if (g_req.op && GetTickCount() - g_req.when > 3000) { SpRunReq(); ran = true; } // expiry report
    if (!ran && g_job.active) { // v9.5 fix: the job's lines carry its origin (the call that started it has been answered)
        const int o = GPObjLogSource(g_job.mcp ? 1 : 0);
        SpJobStep();
        GPObjLogSource(o);
    }
    SpRecOpsTick();
}
void GPSpawnTick() {
    if (!g_gpActive) return;
    SpInitOnce();
    __try {
        SpTickBody();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPObjLogSource(-1); // v9.5 fix: a step that faulted inside a source scope does not leave it set
        GPLogNow("spawn: the TICK step raised an exception: jobs and record ops stopped, the spawner is off for this session");
        const DWORD t = g_spCurT;
        g_spCurT = 0;
        if (t) { // the trigger of the faulting step must not live: never woken, reaped (the fault may have left it half set up)
            __try { SpMarkReap(t); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        g_spFault = true;
        GPRpcOnFault("spawner TICK step exception"); // v9.5 spmcp: event + the claimed assistant call is answered "exception"
        GPSpawnCancelAll("exception");
    }
}
void GPSpawnCancelAll(const char* why) {
    if (g_job.active) { g_job.active = false; GPLogNow("spawn: job %s on #%u cancelled (%s)", g_job.what, (unsigned)g_job.idx, why ? why : "?"); }
    if (g_req.op) { if (g_req.rpcId) GPRpcOnReqDone(g_req.rpcId, GPRD_DROPPED, 0, why ? why : "cancelled"); memset(&g_req, 0, sizeof(g_req)); }
    for (int i = 0; i < SP_MAXREC; i++) {
        SpRec& r = g_rec[i];
        if (r.rpcClaimed) { r.rpcId = 0; r.rpcClaimed = false; r.rop = ROP_NONE; continue; } // the fault path answers the claimed call (GPRpcOnFault)
        SpRecDropOp(r, why ? why : "cancelled"); // v9.5 spmcp: an assistant op that never started is answered "dropped"
    }
}

// ============================================================================================
// Queue / API (main thread: UI frame, MCP handlers)
// ============================================================================================
static const char* SpGateOp(const SpReq& q, SpGate* g, SpFacts* fOut) {
    __try {
        return SpGateOpRaw(q, g, fOut);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(g, 0, sizeof(*g));
        strcpy_s(g->refuse, sizeof(g->refuse), "game state unreadable while checking the gates");
        return g->refuse;
    }
}

// Queue one request: SPO_REFUSED (text = why), SPO_ARMED (text = the two-click reason; nothing queued), SPO_RAN (queued).
// dry (v9.5 spmcp, GPSpawnCheck): the same gates, nothing queued (SPO_RAN = it would queue).
static int SpQueue(SpReq q, char* text, size_t cap, bool dry = false) {
    if (GetCurrentThreadId() != g_mainTid) { strcpy_s(text, cap, "not on the main thread"); return SPO_REFUSED; }
    if (g_req.op || g_job.active) { strcpy_s(text, cap, "another spawner job is running or waiting for the next game tick"); return SPO_REFUSED; }
    q.when = GetTickCount();
    q.epoch = g_epoch;
    q.ui = true;
    SpGate g;
    const char* why = SpGateOp(q, &g, NULL);
    q.ui = false;
    if (why) { strncpy_s(text, cap, why, _TRUNCATE); return SPO_REFUSED; }
    if (g.confirm[0] && !q.confirmed) { strncpy_s(text, cap, g.confirm, _TRUNCATE); return SPO_ARMED; }
    if (dry) { strcpy_s(text, cap, g.confirm[0] ? "ok (two-click confirmed)" : "ok"); return SPO_RAN; }
    q.rpcId = GPRpcEnqueueId();
    g_req = q;
    strcpy_s(text, cap, "queued: runs in the next game tick");
    return SPO_RAN;
}
static void SpFocusReq(SpReq* q, const GPLock& lk) {
    memset(q, 0, sizeof(*q));
    q->t = lk.t; q->tVt = lk.tVt; q->sub = lk.sub; q->idx = lk.idx; q->map = lk.map;
    strncpy_s(q->name, sizeof(q->name), lk.name, _TRUNCATE);
    q->placement = -1; q->squadIdx = -1;
}

// ---- level census: class counts, live squads, bodyless placed enemies (cached, refreshed while the Level section is open) ----
struct WaitRow { DWORD t; WORD idx; int type, code; float dist; char text[40]; };
struct Census {
    DWORD tick, epoch, map; bool ok;
    int placed[40], living[40];
    struct { DWORD t, sub; WORD idx; } squad[16]; int nSquad;
    WaitRow wait[12]; int nWait, nWaitAll, byCode[12];
};
static Census g_cen;
static DWORD g_cenHoldTick = 0; // the "Not spawned yet" rows were hovered: the list keeps its order (no re-sort under the mouse)
static bool CensusVisitor(DWORD t, void* ctx) {
    (void)ctx;
    const DWORD fam = Rd(t + 0x100);
    if (fam == kSquadFamily) {
        if (g_cen.nSquad < 16 && !(Rd(t + 0x110) & 2)) { g_cen.squad[g_cen.nSquad].t = t; g_cen.squad[g_cen.nSquad].sub = Rd(t + 0x104); g_cen.squad[g_cen.nSquad].idx = Rw(t + 0x134); g_cen.nSquad++; }
        return true;
    }
    if (fam != kMoFamily) return true;
    const int cls = SpClassOfVt(Rd(t));
    if (cls < 0 || cls >= 40) return true;
    const bool dyn = (Rd(t + 0x110) & 0x80000) != 0;
    if (!dyn) g_cen.placed[cls]++;
    if (!dyn && !(Rd(t + 0x110) & 2) && !BodyOf(t, NULL)) {
        SpFacts f;
        if (SpReadFacts(t, &f) == 1) {
            SpReason r;
            SpReasonOf(f, &r);
            if (r.code >= SR_TEMPLATE && r.code <= SR_SAVED) {
                g_cen.nWaitAll++; g_cen.byCode[r.code]++;
                float pl[4], yaw;
                float d = 0.0f;
                if (SpPlayer(pl, &yaw)) d = sqrtf((f.pos[0] - pl[0]) * (f.pos[0] - pl[0]) + (f.pos[1] - pl[1]) * (f.pos[1] - pl[1]) + (f.pos[2] - pl[2]) * (f.pos[2] - pl[2]));
                // keep the 12 nearest
                int pos = g_cen.nWait;
                if (pos >= 12) { if (d >= g_cen.wait[11].dist) return true; pos = 11; }
                else g_cen.nWait++;
                while (pos > 0 && g_cen.wait[pos - 1].dist > d) { g_cen.wait[pos] = g_cen.wait[pos - 1]; pos--; }
                WaitRow& w = g_cen.wait[pos];
                w.t = t; w.idx = f.idx; w.type = f.type; w.code = r.code; w.dist = d;
                strncpy_s(w.text, sizeof(w.text), r.shortText, _TRUNCATE);
            }
        }
    }
    return true;
}
static void CensusRefresh(bool force) {
    const DWORD tNow = GetTickCount();
    if (!force && g_cen.ok && g_cen.epoch == g_epoch && g_cen.map == Rd(kMapHash) && (tNow - g_cen.tick < 1000 || tNow - g_cenHoldTick < 500)) return;
    memset(&g_cen, 0, sizeof(g_cen));
    g_cen.tick = tNow; g_cen.epoch = g_epoch; g_cen.map = Rd(kMapHash);
    __try {
        GPWalkLiveTriggers(CensusVisitor, NULL);
        g_cen.ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_cen.ok = false;
    }
}
static bool CensusSquad(DWORD sub, int* n) {
    int c = 0;
    for (int i = 0; i < g_cen.nSquad; i++) if (g_cen.squad[i].sub == sub) c++;
    if (n) *n = c;
    return c > 0;
}

int GPSpawnClassCount() { return kGPSpClassN; }
bool GPSpawnClassGet(int cls, GPSpawnClassView* o) {
    if (cls < 0 || cls >= kGPSpClassN || cls >= 40) return false;
    SpInitOnce();
    const int flowNow = GameFlowId();
    const bool inLevel = flowNow == 3 || flowNow == 4; // v9.5 spmcp: the census walks the live trigger list: only in a level
    if (inLevel) CensusRefresh(false);
    const GPSpClass& c = kGPSpClass[cls];
    memset(o, 0, sizeof(*o));
    o->live = inLevel;
    o->cls = cls; o->sub = c.sub; o->typeIdx = c.typeIdx;
    strncpy_s(o->name, sizeof(o->name), c.name, _TRUNCATE);
    __try { strncpy_s(o->nice, sizeof(o->nice), SpNice(c), _TRUNCATE); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    o->verdict = c.verdict; o->verdictName = kGPSpVerdictName[c.verdict]; o->why = c.why;
    o->gate = (c.verdict == SPV_TWO_CLICK || c.verdict == SPV_SQUAD_INERT) ? "two_click" : GPSpIsHardBlock(&c) ? "hard_block" : "ok"; // v9.5 spmcp
    o->placedHere = inLevel ? g_cen.placed[cls] : 0; o->inLevel = o->placedHere > 0;
    o->experimental = (c.flags & SPF_EXPERIMENTAL) != 0;
    o->squadSub = c.squadSub;
    o->needsSquad = GPSpIsHardBlock(&c) || c.verdict == SPV_SQUAD_INERT;
    int sn = 0;
    o->squadAvail = (inLevel && c.squadSub) ? CensusSquad(c.squadSub, &sn) : false;
    if (!SpVerdictsTrusted()) o->blocked = "the generated verdicts are untrusted (a hard-block evidence signature mismatched)";
    else if (!SpClassOk(cls)) o->blocked = "the type-table row / trigger vtable does not match gpig_spawntab.h";
    else if (o->experimental && !ProxyCfg()->experimentalActions) o->blocked = "needs Settings > Target > ExperimentalActions";
    else if (inLevel && GPSpIsHardBlock(&c) && !o->squadAvail) o->blocked = "needs a parent AI_Squad that this level does not have (crash site without one)";
    else if (GPSpIsHardBlock(&c) && !GPFeatureOk(GF_SPAWN_SQUAD)) o->blocked = "needs a parent AI_Squad, and the squad attach is refused (signature: see the log / status)";
    return true;
}
int GPSpawnVariantsOf(int cls, GPSpawnVariantView* out, int max) {
    static VarList L;
    const int n = SpBuildVariants(cls, &L);
    int k = 0;
    for (int i = 0; i < n && k < max; i++, k++) {
        GPSpawnVariantView& v = out[k];
        memset(&v, 0, sizeof(v));
        v.idx = i; v.kind = L.v[i].kind; v.slot = L.v[i].slot; v.val = L.v[i].val; v.srcIdx = L.v[i].srcIdx;
        strncpy_s(v.label, sizeof(v.label), L.v[i].label, _TRUNCATE);
        strncpy_s(v.note, sizeof(v.note), L.note[i], _TRUNCATE);
    }
    return k;
}
static int SpRequestEx(const GPSpawnReq& rq, bool dry, char* text, size_t cap) {
    if (rq.cls < 0 || rq.cls >= kGPSpClassN) { strcpy_s(text, cap, "no such class"); return SPO_REFUSED; }
    static VarList L;
    const int n = SpBuildVariants(rq.cls, &L);
    if (rq.variant < 0 || rq.variant >= n) { strcpy_s(text, cap, "no such variant (see the class's variant list)"); return SPO_REFUSED; }
    SpReq q;
    memset(&q, 0, sizeof(q));
    q.op = SO_CLASS; q.cls = rq.cls; q.var = L.v[rq.variant]; q.look = rq.look; q.placement = rq.placement;
    q.allied = rq.allied; q.hold = rq.hold; q.keepZone = rq.keepZone || ProxyCfg()->spawnKeepZone; q.squadIdx = rq.squadIdx;
    q.confirmed = rq.confirm;
    GPLock lk;
    if (GPLockGet(&lk)) { q.t = lk.t; q.tVt = lk.tVt; q.sub = lk.sub; q.idx = lk.idx; q.map = lk.map; }
    strncpy_s(q.name, sizeof(q.name), kGPSpClass[rq.cls].name, _TRUNCATE);
    return SpQueue(q, text, cap, dry);
}
int GPSpawnRequest(const GPSpawnReq& rq, char* text, size_t cap) { return SpRequestEx(rq, false, text, cap); }
int GPSpawnCheck(const GPSpawnReq& rq, char* text, size_t cap) { return SpRequestEx(rq, true, text, cap); } // v9.5 spmcp: spawn.create dry_run

int GPSpawnList(GPSpawnRecView* out, int max) {
    int k = 0;
    for (int i = 0; i < SP_MAXREC && k < max; i++) {
        const SpRec& r = g_rec[i];
        if (!r.used) continue;
        GPSpawnRecView& v = out[k++];
        memset(&v, 0, sizeof(v));
        v.serial = r.serial; v.kind = r.kind; v.t = r.t; v.idx = r.idx; v.srcIdx = r.srcIdx; v.dist = r.dist; v.live = !r.gone; v.gone = r.gone; v.busy = r.rop != 0;
        v.tVt = r.tVt; v.sub = r.sub; v.map = r.map; v.placed = r.kind == SK_PLACED || r.kind == SK_GROUP; // v9.5 spmcp
        strncpy_s(v.cls, sizeof(v.cls), (r.cls >= 0 && r.cls < kGPSpClassN) ? kGPSpClass[r.cls].name : "?", _TRUNCATE);
        strncpy_s(v.name, sizeof(v.name), r.name, _TRUNCATE);
        RecKindText(r, v.kindText, sizeof(v.kindText));
        strncpy_s(v.state, sizeof(v.state), r.state, _TRUNCATE);
        strncpy_s(v.goneWhy, sizeof(v.goneWhy), r.goneWhy, _TRUNCATE);
    }
    return k;
}
static const char* SpRecOpGate(const SpRec& r, bool* two, char* why, size_t cap) { // NULL = ok
    if (two) *two = false;
    char b[200];
    const char* g0 = SpG0(b, sizeof(b), false);
    if (g0 && strstr(g0, "only while playing") == NULL) { strncpy_s(why, cap, g0, _TRUNCATE); return why; } // the op itself waits for flow 3
    if (r.gone) return "it is already gone";
    if (r.rop) return "a despawn / put back is already running";
    if (r.killed && (r.kind == SK_PLACED || r.kind == SK_GROUP)) return "it was killed after the early spawn: nothing to undo (its death outputs already fired; Respawn brings it back)";
    if (r.kind == SK_PLACED || r.kind == SK_GROUP) {
        SpFacts f;
        __try {
            if (SpReadFacts(r.t, &f) == 1) {
                bool stale;
                const GPSpPend* p = SpPendOf(f, &stale);
                if (p && (p->hz & (SPH_ONSUSPEND | SPH_ONMSG_ANY | SPH_ONSPAWN_EXT)) && two) *two = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return NULL;
}
// v9.5 spmcp: want = GPSPR_*: the MCP method says which kind it means (spawn.despawn = our own spawns, spawn.putback = placed enemies
// spawned early); the overlay's buttons use GPSPR_ANY (Put back on a placed record, Despawn on the others). dry = gates only.
int GPSpawnRecordOp(DWORD serial, int want, bool confirm, bool dry, char* text, size_t cap) {
    SpRec* r = SpRecBySerial(serial);
    if (!r) { strcpy_s(text, cap, "no such record (see the spawned list)"); return SPO_REFUSED; }
    const bool placed = r->kind == SK_PLACED || r->kind == SK_GROUP;
    if (want == GPSPR_SPAWNED && placed) { _snprintf_s(text, cap, _TRUNCATE, "sp#%u is a placed enemy spawned early: use spawn.putback (it goes back to waiting)", (unsigned)r->serial); return SPO_REFUSED; }
    if (want == GPSPR_PLACED && !placed) { _snprintf_s(text, cap, _TRUNCATE, "sp#%u is an enemy the spawner created: use spawn.despawn", (unsigned)r->serial); return SPO_REFUSED; }
    bool two = false;
    const char* why = SpRecOpGate(*r, &two, text, cap);
    if (why) { if (why != text) strncpy_s(text, cap, why, _TRUNCATE); return SPO_REFUSED; }
    if (two && !confirm) {
        strncpy_s(text, cap, "its onsuspend / onmessage / oncreate may react to the 0x21 / 0xBB (m_04a #466 closes door #450 on suspend)", _TRUNCATE);
        return SPO_ARMED;
    }
    if (dry) { strcpy_s(text, cap, "ok"); return SPO_RAN; }
    r->rop = placed ? ROP_PUTBACK : ROP_DESPAWN;
    r->ropPhase = 0; r->tRop = GetTickCount();
    r->rpcId = GPRpcEnqueueId(); r->rpcClaimed = false; // v9.5 spmcp: 0 from the UI; an assistant call is claimed by the TICK before the first step
    r->opMcp = r->rpcId != 0; // v9.5 fix
    strcpy_s(text, cap, r->rop == ROP_PUTBACK ? "put back queued: runs in the next game tick" : "despawn queued: runs in the next game tick");
    return SPO_RAN;
}
int GPSpawnDespawn(DWORD serial, bool confirm, char* text, size_t cap) { return GPSpawnRecordOp(serial, GPSPR_ANY, confirm, false, text, cap); }
DWORD GPSpawnRecordOf(DWORD t) { const SpRec* r = SpRecByT(t); return r ? r->serial : 0; } // v9.5 spmcp
int GPSpawnDespawnAll(bool confirm, char* text, size_t cap) {
    int n = 0;
    for (int i = 0; i < SP_MAXREC; i++) if (g_rec[i].used && !g_rec[i].gone && !g_rec[i].rop) n++;
    if (!n) { strcpy_s(text, cap, "no live record to remove"); return SPO_REFUSED; }
    char b[200];
    const char* g0 = SpG0(b, sizeof(b), false);
    if (g0 && strstr(g0, "only while playing") == NULL) { strncpy_s(text, cap, g0, _TRUNCATE); return SPO_REFUSED; }
    if (!confirm) { _snprintf_s(text, cap, _TRUNCATE, "removes %d spawned enemies (our spawns are despawned, placed ones put back), 4 per tick", n); return SPO_ARMED; }
    int k = 0;
    for (int i = 0; i < SP_MAXREC; i++) {
        SpRec& r = g_rec[i];
        if (!r.used || r.gone || r.rop) continue;
        r.rop = (r.kind == SK_PLACED || r.kind == SK_GROUP) ? ROP_PUTBACK : ROP_DESPAWN;
        r.ropPhase = 0; r.tRop = GetTickCount();
        k++;
    }
    _snprintf_s(text, cap, _TRUNCATE, "despawn all: %d records queued, 4 per tick", k);
    GPLogNow("spawn: %s", text);
    return SPO_RAN;
}
const char* GPSpawnStatus() {
    static char b[160];
    if (!SpOn()) return "off (Settings > Spawn > Enabled)";
    _snprintf_s(b, sizeof(b), _TRUNCATE, "%d alive / %u", SpAliveCount(), (unsigned)ProxyCfg()->spawnMaxAlive);
    return b;
}
// ---- v9.5 spmcp: read-only views for the MCP method spawn.list (main thread) ----
int GPSpawnSquads(GPSpawnSquadView* out, int max) {
    const int flowNow = GameFlowId();
    if (flowNow != 3 && flowNow != 4) return 0; // the census walks the live trigger list: only in a level
    CensusRefresh(false);
    int k = 0;
    for (int i = 0; i < g_cen.nSquad && k < max; i++) {
        GPSpawnSquadView& v = out[k++];
        memset(&v, 0, sizeof(v));
        v.t = g_cen.squad[i].t; v.sub = g_cen.squad[i].sub; v.idx = g_cen.squad[i].idx;
        const GPSpSquad* sq = GPSpSquadBySub(v.sub);
        strncpy_s(v.name, sizeof(v.name), sq ? sq->name : "AI_Squad", _TRUNCATE);
        __try { v.awake = SpChainAwake(v.t); } __except (EXCEPTION_EXECUTE_HANDLER) { v.awake = false; } // the census is up to 1 s old: guarded
    }
    return k;
}
void GPSpawnStateGet(GPSpawnStateView* o) {
    memset(o, 0, sizeof(*o));
    SpInitOnce();
    o->on = SpOn();
    o->fault = g_spFault;
    o->trusted = SpVerdictsTrusted();
    o->alive = SpAliveCount();
    const UINT mx = ProxyCfg()->spawnMaxAlive;
    o->maxAlive = (int)((mx >= 4 && mx <= 64) ? mx : 24);
    strncpy_s(o->status, sizeof(o->status), GPSpawnStatus(), _TRUNCATE);
    o->jobActive = g_job.active || g_req.op != 0;
    if (g_job.active)
        _snprintf_s(o->job, sizeof(o->job), _TRUNCATE, "%s on #%u: %s (%.1f s)", g_job.what, (unsigned)g_job.idx, SpJobPhaseText(), (float)(GetTickCount() - g_job.tStart) / 1000.0f);
    strncpy_s(o->last, sizeof(o->last), g_lastText, _TRUNCATE);
    o->lastKind = g_lastKind;
}

// ============================================================================================
// Picker helpers (gpig_core.cpp)
// ============================================================================================
int GPSpawnStateShort(DWORD t, int type, char* buf, size_t cap) {
    if (cap) buf[0] = 0;
    if (!cap || !GPIsMOType(type)) return -1;
    SpFacts f;
    if (SpReadFacts(t, &f) != 1 || !f.isMO || f.dyn || f.body) return -1;
    SpReason r;
    SpReasonOf(f, &r);
    if (r.code < SR_DEADTRIG || r.code == SR_SPAWNED) return -1;
    strncpy_s(buf, cap, r.shortText, _TRUNCATE);
    switch (r.code) {
    case SR_KILLED: case SR_DEADTRIG: case SR_SAVED: return GPST_DEAD;
    case SR_TEMPLATE: return GPST_TRANSIENT;
    }
    return GPST_NOTSPAWNED;
}
bool GPSpawnIsNotSpawned(DWORD t) { // caller holds SEH: placed MO_ family, no body, not a dead trigger
    if (Rd(t + 0x100) != kMoFamily) return false;
    const DWORD st = Rd(t + 0x110);
    if ((st & 0x80000) || (st & 2)) return false;
    return !BodyOf(t, NULL);
}
void GPSpawnTagName(DWORD t, char* name, size_t cap) {
    const SpRec* r = SpRecByT(t);
    if (!r || !cap) return;
    char tmp[64];
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "sp#%u %s", r->serial, name);
    strncpy_s(name, cap, tmp, _TRUNCATE);
}

// ============================================================================================
// UI: row gates of the focus (cached for 8 frames; every click re-runs the gate in SpQueue and again in the TICK)
// ============================================================================================
struct SpRows {
    bool valid; DWORD lockT, lockSerial, epoch; int frame;
    SpFacts f; SpReason reason; const GPSpPend* pend; bool stale; char hz[320]; bool hzTwo; char chain[260];
    SpGate g[SO_GROUP + 1]; const char* refuse[SO_GROUP + 1];
    SpGroup grp; DWORD boxT; WORD boxIdx; DWORD boxVt; int wakeAnc; char dupWhy[8];
};
static SpRows g_rows;

static void SpRowsRefresh(const GPLock* lk) {
    const int frame = ImGui::GetFrameCount();
    if (g_rows.valid && g_rows.lockT == lk->t && g_rows.lockSerial == lk->serial && g_rows.epoch == g_epoch && frame - g_rows.frame < 8 && frame >= g_rows.frame) return;
    g_rows.valid = false;
    g_rows.lockT = lk->t; g_rows.lockSerial = lk->serial; g_rows.epoch = g_epoch; g_rows.frame = frame;
    __try {
        if (SpReadFacts(lk->t, &g_rows.f) != 1) return;
        SpReasonOf(g_rows.f, &g_rows.reason);
        g_rows.pend = SpPendOf(g_rows.f, &g_rows.stale);
        SpHazardText(g_rows.f, g_rows.pend, g_rows.hz, sizeof(g_rows.hz), &g_rows.hzTwo);
        SpChainText(g_rows.f, g_rows.chain, sizeof(g_rows.chain));
        g_rows.wakeAnc = SpWakeAnc(g_rows.f);
        g_rows.boxT = 0; g_rows.boxIdx = 0; g_rows.boxVt = 0;
        if (g_rows.pend && g_rows.f.isMO && !g_rows.f.body) { // a box enabler (generated BOX rows of the gate): the live box
            const GPSpEn* e = GPSpPendEn(g_rows.pend);
            for (int i = 0; e && i < g_rows.pend->enN && !g_rows.boxT; i++) {
                if (e[i].how != SPE_BOX) continue;
                const DWORD b = SpFindLiveByIdx(e[i].src, 0, 0);
                if (b && GPObjIsContainer(b)) { g_rows.boxT = b; g_rows.boxIdx = e[i].src; g_rows.boxVt = Rd(b); }
            }
        }
        for (int op = SO_CLASS; op <= SO_GROUP; op++) {
            SpReq q;
            SpFocusReq(&q, *lk);
            q.op = op; q.ui = true; q.epoch = g_epoch; q.when = GetTickCount();
            q.placement = SPPL_FOCUS;
            if (op == SO_BOX) { q.aux = g_rows.boxT; q.auxVt = g_rows.boxVt; q.auxIdx = g_rows.boxIdx; }
            if (op == SO_WAKEANC && g_rows.wakeAnc >= 0) { q.aux = g_rows.f.anc[g_rows.wakeAnc].t; q.auxIdx = g_rows.f.anc[g_rows.wakeAnc].idx; }
            if (op == SO_CLASS) { g_rows.refuse[op] = "n/a"; continue; }
            const char* rr = SpGateOp(q, &g_rows.g[op], NULL);
            g_rows.refuse[op] = rr ? rr : "";
        }
        if (g_rows.f.isMO && !g_rows.f.body && !g_rows.f.dyn) SpGroupCollect(g_rows.f, &g_rows.grp);
        else memset(&g_rows.grp, 0, sizeof(g_rows.grp));
        g_rows.valid = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_rows.valid = false;
    }
}

static int g_tgtPlace = SPPL_FOCUS; // Duplicate / Copy placement (session only): next to the source by default
static const char* PlaceName(int p) { return p == SPPL_FOCUS ? "Next to the focus" : p == SPPL_FRONT ? "In front of you" : "Crosshair"; }

static bool PlaceCombo(const char* id, int* v, float w) {
    bool ch = false;
    ImGui::SetNextItemWidth(w);
    if (ImGui::BeginCombo(id, PlaceName(*v))) {
        for (int i = 0; i < SPPL_COUNT; i++) {
            char l[64];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "%s###spp%d", PlaceName(i), i);
            if (ImGui::Selectable(l, *v == i)) { *v = i; ch = true; }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Crosshair: the game's aim ray (with the menu open on keyboard + mouse the ray follows the mouse cursor).\n"
                          "Next to the focus: the Jump-to ring around the focused target. In front of you: 4 m ahead of the player.\n"
                          "Settings > Spawn > Placement is the default of the Level tab's combo.");
    return ch;
}

// key = the row's button: a live two-click reason newer than the cached row gate arms it here (the second click then confirms)
static void SpOpRequest(const GPLock& lk, int op, bool confirmed, int key, DWORD aux = 0, DWORD auxVt = 0, WORD auxIdx = 0) {
    SpReq q;
    SpFocusReq(&q, lk);
    q.op = op; q.confirmed = confirmed; q.aux = aux; q.auxVt = auxVt; q.auxIdx = auxIdx;
    q.placement = (op == SO_DUP || op == SO_COPY) ? g_tgtPlace : -1;
    q.keepZone = ProxyCfg()->spawnKeepZone != 0;
    char text[400];
    const int po = SpQueue(q, text, sizeof(text));
    if (po == SPO_ARMED) GPConfirmArm(key, lk.t);
    if (po != SPO_RAN) SpLast(po == SPO_ARMED ? 2 : 3, "%s%s", po == SPO_ARMED ? "needs the second click: " : "refused: ", text);
}

// one button cell: label, disabled reason (refuse or "" ), two-click text. The Jump-button pattern: *confirmed is true only when the
// cached gate asks the second click or the TICK armed this key after its own checks (SpArm: a level exit / killzone at the spot, a
// reason newer than the 8-frame cache); a plain first click goes unconfirmed, so the TICK can ask "Really?".
static bool RowButton(const char* label, const char* id, int key, DWORD t, const char* refuse, const char* confirm, float w, bool* confirmed) {
    char lbl[96];
    _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s###%s", label, id);
    const char* why = refuse && refuse[0] ? refuse : "";
    const bool two = (confirm && confirm[0]) || GPConfirmArmedOp(t) == key;
    *confirmed = two;
    return GPConfirmButton(lbl, why, key, t, two, w);
}
static void RowExplain(const char* text, const char* tip, bool dim) {
    if (dim) ImGui::TextColored(kDimC, "%s", text); else ImGui::TextUnformatted(text);
    if (tip && tip[0] && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
}

int GPSpawnDrawActionRows(const GPLock* lk) {
    if (!lk || !lk->mo) return 0;
    SpInitOnce();
    SpRowsRefresh(lk);
    if (!g_rows.valid || !g_rows.f.ok || !g_rows.f.isMO) return 0;
    const SpFacts& f = g_rows.f;
    const float sc = GPOverlayScaleNow(), w0 = 150.0f * sc;
    const char* off = SpOn() ? "" : "Settings > Spawn > Enabled";
    SpRec* rec = SpRecByT(lk->t);
    int rows = 0;
    bool cf = false; // RowButton: this click confirms (see there)
    ImGui::PushID("spawn");
    if (f.body) {
        // ---- live enemy: Duplicate / Copy (design 1.2), Put back / Despawn of a record ----
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        const char* rd = off[0] ? off : g_rows.refuse[SO_DUP];
        if (RowButton("Duplicate", "spdup", GPKEY_SPAWN_DUPLICATE, lk->t, rd, g_rows.g[SO_DUP].confirm, w0, &cf)) SpOpRequest(*lk, SO_DUP, cf, GPKEY_SPAWN_DUPLICATE);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Engine clone (vt[15] 0x42E850, what AI_SpawnController does): data, parent, zone, game flags, links, script, oncreate.\n%s%s",
                              g_rows.g[SO_DUP].confirm[0] ? "Two clicks: " : "", g_rows.g[SO_DUP].confirm);
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_REPLAY);
        ImGui::TableSetColumnIndex(3);
        PlaceCombo("###spdplace", &g_tgtPlace, 150.0f * sc);
        ImGui::SameLine();
        RowExplain(rd[0] ? rd : "engine clone, copies outputs", rd, rd[0] != 0);

        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        rd = off[0] ? off : g_rows.refuse[SO_COPY];
        if (RowButton("Copy (clean)", "spcopy", GPKEY_SPAWN_COPY, lk->t, rd, g_rows.g[SO_COPY].confirm, w0, &cf)) SpOpRequest(*lk, SO_COPY, cf, GPKEY_SPAWN_COPY);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("CreateMonsterTrigger + the data of this enemy: no outputs, key, links or script (it cannot touch progression).\n%s%s",
                              g_rows.g[SO_COPY].confirm[0] ? "Two clicks: " : "", g_rows.g[SO_COPY].confirm);
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_REPLAY);
        ImGui::TableSetColumnIndex(3);
        RowExplain(rd[0] ? rd : "data only, no outputs (place: the combo above)", rd, rd[0] != 0);
    } else if (!f.dyn) {
        // ---- placed enemy without a body: the reason, then the engine routes (design 1.3) ----
        const SpReason& r = g_rows.reason;
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        const char* rd = off[0] ? off : g_rows.refuse[SO_PLACED];
        if (RowButton("Spawn now (0x75)", "spnow", GPKEY_SPAWN_NOW, lk->t, rd, g_rows.g[SO_PLACED].confirm, w0, &cf)) SpOpRequest(*lk, SO_PLACED, cf, GPKEY_SPAWN_NOW);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("The engine's own body creation (message 0x41080075, the one OB_Cutscene sends placed actors): the body appears at its placed spot,\n"
                              "skipping range, zone and cutscene. 0x75 makes the BODY only: its behaviour needs its parent chain (area -> squad) awake and enabled.\n%s%s",
                              g_rows.g[SO_PLACED].confirm[0] ? "Two clicks: " : "", g_rows.g[SO_PLACED].confirm);
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        RowExplain(rd[0] ? rd : r.shortText, r.longText, rd[0] != 0);

        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        rd = off[0] ? off : g_rows.refuse[SO_ENABLE];
        if (RowButton("Enable (0x22)", "spen", GPKEY_SPAWN_ENABLE, lk->t, rd, g_rows.g[SO_ENABLE].confirm, w0, &cf)) SpOpRequest(*lk, SO_ENABLE, cf, GPKEY_SPAWN_ENABLE);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("What its enabler sends. Any message clears the disabled bit; it then wakes under the engine's range / zone / parent rules.%s%s",
                              g_rows.g[SO_ENABLE].confirm[0] ? "\nTwo clicks: " : "", g_rows.g[SO_ENABLE].confirm);
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        RowExplain(rd[0] ? rd : "it then spawns by the engine's wake rules", rd, rd[0] != 0);

        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        rd = off[0] ? off : g_rows.refuse[SO_RESPAWN];
        if (RowButton("Respawn (BB + 75)", "sprsp", GPKEY_SPAWN_RESPAWN, lk->t, rd, g_rows.g[SO_RESPAWN].confirm, w0, &cf)) SpOpRequest(*lk, SO_RESPAWN, cf, GPKEY_SPAWN_RESPAWN);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Killed this visit (state 0x1840, no body: 0x75 answers 3): clear the stored dead state, 0xBB (clears the latches and the\n"
                              "disabled bit), then 0x75. The enemy comes back at its home, dormant if its row says so.%s%s",
                              g_rows.g[SO_RESPAWN].confirm[0] ? "\nTwo clicks: " : "", g_rows.g[SO_RESPAWN].confirm);
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        RowExplain(rd[0] ? rd : "killed: clear stored state, 0xBB, 0x75", rd, rd[0] != 0);

        // Open box / parent / Start wave: always drawn (disabled with the reason when they do not apply), so the rows below never move
        // and no button turns into another one under the mouse
        {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
            char lb[64];
            if (g_rows.boxT) _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Open box #%u (04)", (unsigned)g_rows.boxIdx);
            else strcpy_s(lb, sizeof(lb), "Open box (04)");
            rd = off[0] ? off : !g_rows.boxT ? "no live box releases it (no box enabler row in the generated table)" : g_rows.refuse[SO_BOX];
            if (RowButton(lb, "spbox", GPKEY_SPAWN_BOX, lk->t, rd, g_rows.g[SO_BOX].confirm, w0, &cf) && g_rows.boxT)
                SpOpRequest(*lk, SO_BOX, cf, GPKEY_SPAWN_BOX, g_rows.boxT, g_rows.boxVt, g_rows.boxIdx);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("The box's own cue (0x41080004): its script releases the enemy with 0x22. A sleeping box stores the cue and plays it when it wakes.");
            ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            RowExplain(rd[0] ? rd : "the box that releases it (generated enabler rows)", rd, rd[0] != 0);
        }
        {
            const SpAnc* a = g_rows.wakeAnc >= 0 ? &f.anc[g_rows.wakeAnc] : NULL;
            const bool squad = a && a->fam == kSquadFamily;
            const bool disabled = a && (a->gf & 1) != 0;
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
            char lb[72];
            if (a && (squad || disabled)) _snprintf_s(lb, sizeof(lb), _TRUNCATE, "%s #%u (22)", squad ? "Wake squad" : "Enable area", (unsigned)a->idx);
            else if (a) _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Wake parent #%u (22)", (unsigned)a->idx);
            else strcpy_s(lb, sizeof(lb), "Wake parent (22)");
            const char* na = !a ? "the parent chain is awake: nothing to wake"
                             : !(squad || disabled) ? "the area is enabled but asleep: the player is not inside it (Focus parent, then Jump to)" : NULL;
            rd = off[0] ? off : na ? na : g_rows.refuse[SO_WAKEANC];
            if (RowButton(lb, "sppar", GPKEY_SPAWN_WAKE_PARENT, lk->t, rd, g_rows.g[SO_WAKEANC].confirm, w0, &cf) && a && !na)
                SpOpRequest(*lk, SO_WAKEANC, cf, GPKEY_SPAWN_WAKE_PARENT, a->t, 0, a->idx);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Chain: %s\nMessage 0x22 re-enables the parent; the engine's cascade (area -> squad -> members) then wakes the rest.\n"
                                  "%s%s%s%s", g_rows.chain[0] ? g_rows.chain : "awake", SpChainNote(f)[0] ? "\n" : "", SpChainNote(f),
                                  g_rows.g[SO_WAKEANC].confirm[0] ? "\nTwo clicks: " : "", g_rows.g[SO_WAKEANC].confirm);
            ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            if (a && !(squad || disabled)) { // a plain focus change, not the two-click action: its own small button in the text column
                if (GPOpButton("Focus parent###sppfoc", "", 0.0f)) GPLockSet(a->t, NULL);
                ImGui::SameLine();
            }
            RowExplain(rd[0] ? rd : g_rows.chain, g_rows.chain, rd[0] != 0);
        }
        {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
            rd = off[0] ? off : g_rows.refuse[SO_WAVE];
            if (RowButton("Start wave", "spwave", GPKEY_SPAWN_WAVE, lk->t, rd, g_rows.g[SO_WAVE].confirm, w0, &cf) && f.tmpl) SpOpRequest(*lk, SO_WAVE, cf, GPKEY_SPAWN_WAVE);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("0x22 to the template if it is disabled, then 0x22 to its controller. The player must be inside the template's radius.");
            ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            RowExplain(rd[0] ? rd : "spawn template: enable it and its controller", rd, rd[0] != 0);
        }
        // group
        {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
            char lb[64];
            _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Spawn group (%d of %d)", g_rows.grp.nSafe, g_rows.grp.total);
            rd = off[0] ? off : g_rows.refuse[SO_GROUP][0] ? g_rows.refuse[SO_GROUP] : (!g_rows.grp.ok || !g_rows.grp.nSafe) ? g_rows.grp.skipText : "";
            if (RowButton(lb, "spgrp", GPKEY_SPAWN_GROUP, lk->t, rd, "group", w0, &cf)) SpOpRequest(*lk, SO_GROUP, cf, GPKEY_SPAWN_GROUP);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Every member of this enemy's generated group (its gating area / squad / box, or its first enabler) that is safe to spawn early:\n"
                                  "no hazard bit (counters, doors, death / wake outputs, boxes, cutscene actors, ...), resident, no body, zone loaded.\n"
                                  "One per tick, always two clicks, Put back works per member. %s", g_rows.grp.skipText);
            ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            RowExplain(rd[0] ? rd : "the safe members of its group, one per tick", rd, rd[0] != 0);
        }
        // copy here
        {
            ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
            rd = off[0] ? off : g_rows.refuse[SO_COPY];
            if (RowButton("Copy here (clean)", "spcopyh", GPKEY_SPAWN_COPY, lk->t, rd, g_rows.g[SO_COPY].confirm, w0, &cf)) SpOpRequest(*lk, SO_COPY, cf, GPKEY_SPAWN_COPY);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("A new enemy of this class with this trigger's data and NO outputs; the placed one stays waiting.\n"
                                  "Placement: the combo in this row (default: next to the focused trigger; In front of you = 4 m ahead of the player).");
            ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_REPLAY);
            ImGui::TableSetColumnIndex(3);
            PlaceCombo("###spcplace", &g_tgtPlace, 150.0f * sc);
            ImGui::SameLine();
            RowExplain(rd[0] ? rd : "data only, no outputs", rd, rd[0] != 0);
        }
    }
    // ---- the record of this trigger: Put back / Despawn ----
    {
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); rows++;
        const bool placed = rec && (rec->kind == SK_PLACED || rec->kind == SK_GROUP);
        const bool haveRec = rec != NULL && !rec->gone;
        bool two = false;
        char why[200] = "";
        if (haveRec) { const char* g = SpRecOpGate(*rec, &two, why, sizeof(why)); if (g && g != why) strncpy_s(why, sizeof(why), g, _TRUNCATE); }
        const char* rd = off[0] ? off : haveRec ? why : "not spawned by GPigMAN (no record)";
        const bool pb = placed || (!rec && !f.dyn);
        if (RowButton(pb ? "Put back" : "Despawn", pb ? "spback" : "spdesp", pb ? GPKEY_SPAWN_PUTBACK : GPKEY_SPAWN_DESPAWN, lk->t, rd, two ? "onsuspend" : "", w0, &cf) && haveRec) {
            char text[300];
            const int po = GPSpawnDespawn(rec->serial, true, text, sizeof(text));
            if (po != SPO_RAN) SpLast(3, "%s", text);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Put back (placed enemy spawned early): 0x21 (body away), wait for the body to go, restore gf bit0 / bit14 and the radius: it waits again and\n"
                              "progression spawns it normally later. Despawn (our own spawns): 0x21 + the engine's reap bits. Never 0x79: the engine respawns that at once.%s",
                              two ? "\nTwo clicks: its onsuspend / onmessage may react." : "");
        ImGui::TableSetColumnIndex(2); GPTierTag(GPTIER_REPLAY);
        ImGui::TableSetColumnIndex(3);
        RowExplain(rd[0] ? rd : (placed ? "back to waiting (restores gf and the radius)" : "0x21 + reap bits"), rd, rd[0] != 0);
    }
    ImGui::PopID();
    return rows;
}

int GPSpawnStateLine(const GPLock* lk, char* buf, size_t cap) {
    if (!lk || !lk->mo || !cap) return 0;
    SpRowsRefresh(lk);
    if (!g_rows.valid || !g_rows.f.ok || !g_rows.f.isMO) return 0;
    const SpFacts& f = g_rows.f;
    if (f.body) return 0; // the enemy readout owns live enemies (a record's chain warning goes to the warning line)
    if (f.dyn) { _snprintf_s(buf, cap, _TRUNCATE, "runtime-created, no body (it is reaped by the engine)"); return 1; }
    const SpReason& r = g_rows.reason;
    char grp[80] = "";
    if (g_rows.grp.ok) _snprintf_s(grp, sizeof(grp), _TRUNCATE, " | group #%u: %d of %d safe", (unsigned)g_rows.grp.anchor, g_rows.grp.nSafe, g_rows.grp.total);
    _snprintf_s(buf, cap, _TRUNCATE, "Not spawned | %s | stored %d%s", r.shortText, f.stored, grp);
    return 1;
}
int GPSpawnWarningLine(const GPLock* lk, char* buf, size_t cap) {
    if (!lk || !lk->mo || !cap) return 0;
    SpRowsRefresh(lk);
    if (!g_rows.valid || !g_rows.f.ok || !g_rows.f.isMO) return 0;
    const SpFacts& f = g_rows.f;
    const SpRec* rec = SpRecByT(lk->t);
    if (f.body) {
        if (!rec) return 0;
        if (g_rows.chain[0]) { _snprintf_s(buf, cap, _TRUNCATE, "sp#%u: it moves and fights, but its trigger (death output, despawn) waits: %s", rec->serial, g_rows.chain); return 2; }
        return 0;
    }
    if (g_rows.hz[0]) { _snprintf_s(buf, cap, _TRUNCATE, "%.230s", g_rows.hz); return 2; }
    if (g_rows.chain[0]) { _snprintf_s(buf, cap, _TRUNCATE, "parent chain: %s", g_rows.chain); return 2; }
    _snprintf_s(buf, cap, _TRUNCATE, "%s", g_rows.reason.longText[0] ? g_rows.reason.longText : "(no hazard bits)");
    return 1;
}

void GPSpawnDrawWhyChain(const GPLock* lk) {
    if (!lk || !lk->mo) return;
    SpRowsRefresh(lk);
    if (!g_rows.valid || !g_rows.f.ok || !g_rows.f.isMO || g_rows.f.body) return;
    if (!ImGui::CollapsingHeader("Why not spawned###spwhy", ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::PushID("spwhy");
    const SpReason& r = g_rows.reason;
    ImGui::TextColored(r.code == SR_KILLED || r.code == SR_DEADTRIG ? kBadC : kWarnC, "%s", r.shortText);
    ImGui::TextWrapped("%s", r.longText);
    if (g_rows.chain[0]) ImGui::TextColored(kDimC, "parent chain: %s", g_rows.chain);
    if (SpChainNote(g_rows.f)[0]) ImGui::TextColored(kWarnC, "%s", SpChainNote(g_rows.f));
    if (g_rows.hz[0]) ImGui::TextColored(kWarnC, "early-spawn hazards: %s", g_rows.hz);
    const GPSpPend* p = g_rows.pend;
    if (p && (p->mech == SPM_DIS || p->mech == SPM_PDIS || p->mech == SPM_NOEN) && p->enN) {
        ImGui::TextColored(kDimC, "enablers of #%u (generated, live guard values):", (unsigned)p->gate);
        const GPSpEn* e = GPSpPendEn(p);
        const GPSpMap* m = SpMapNow();
        int shown = 0;
        for (int i = 0; e && i < p->enN && shown < 6; i++, shown++) {
            char gt[160];
            SpGuardText(e[i], gt, sizeof(gt));
            char l[200];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "#%u %s%s%s###sw%d", (unsigned)e[i].src, HowName(e[i].how), gt[0] ? " when " : "", gt, i);
            if (ImGui::Selectable(l)) { const DWORD t = SpFindLiveByIdx(e[i].src, 0, 0); if (t) GPLockSet(t, NULL); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click: focus #%u (if it is in the live list).", (unsigned)e[i].src);
            int n2 = 0;
            const GPSpEn* e2 = GPSpEnOf(m, e[i].src, &n2);
            for (int k = 0; e2 && k < n2 && k < 2; k++) {
                char g2[160];
                SpGuardText(e2[k], g2, sizeof(g2));
                char l2[200];
                _snprintf_s(l2, sizeof(l2), _TRUNCATE, "    <- #%u %s%s%s###sw%d_%d", (unsigned)e2[k].src, HowName(e2[k].how), g2[0] ? " when " : "", g2, i, k);
                if (ImGui::Selectable(l2)) { const DWORD t = SpFindLiveByIdx(e2[k].src, 0, 0); if (t) GPLockSet(t, NULL); }
            }
        }
    }
    ImGui::PopID();
}

// ============================================================================================
// UI: Level tab section "Spawner" (design 4.3)
// ============================================================================================
static int g_uiCls = 0, g_uiLook = SPLOOK_DEFAULT, g_uiPlace = -1, g_uiSquad = -1;
static bool g_uiAllied = false, g_uiHold = false, g_uiKeep = false;
static int g_uiPlaceFrom = -1, g_uiKeepFrom = -1; // the [Spawn] Placement / KeepWhenAreaUnloads values the combo / box were last synced from
static struct { bool open; int n, frame, cls; WORD idx[16]; } g_uiSq; // squad combo: its list is frozen while the popup is open
static SpVar g_uiVarSel;
static VarList g_uiVars;
static int g_uiVarsCls = -1;
static DWORD g_uiVarsEpoch = 0, g_uiVarsTick = 0;
static bool g_uiVarOpen = false; // the variant combo's popup was open in this frame (the list is never rebuilt under it)
static struct { int frame, cls, var, look, place, squad; bool allied, hold, keep; bool valid; char refuse[260]; char confirm[480]; } g_uiGate;

static int UiVarIndex() {
    for (int i = 0; i < g_uiVars.n; i++) if (SpVarMatch(g_uiVars.v[i], g_uiVarSel)) return i;
    return 0;
}
static void UiVarsRefresh(bool popupOpen) {
    const DWORD tNow = GetTickCount();
    const bool stale = g_uiVarsCls != g_uiCls || g_uiVarsEpoch != g_epoch || (!popupOpen && tNow - g_uiVarsTick > 2000);
    if (!stale) return;
    if (popupOpen && g_uiVarsCls == g_uiCls && g_uiVarsEpoch == g_epoch) return; // never rebuilt while the popup is open
    const bool classChanged = g_uiVarsCls != g_uiCls;
    SpBuildVariants(g_uiCls, &g_uiVars);
    g_uiVarsCls = g_uiCls; g_uiVarsEpoch = g_epoch; g_uiVarsTick = tNow;
    if (classChanged || g_uiVars.n == 0) { g_uiVarSel = g_uiVars.v[0]; }
}
static SpReq UiBuildReq() {
    SpReq q;
    memset(&q, 0, sizeof(q));
    q.op = SO_CLASS; q.cls = g_uiCls; q.var = g_uiVars.v[UiVarIndex()]; q.look = g_uiLook; q.placement = g_uiPlace; q.allied = g_uiAllied; q.hold = g_uiHold;
    q.keepZone = g_uiKeep; q.squadIdx = g_uiSquad;
    GPLock lk;
    if (GPLockGet(&lk)) { q.t = lk.t; q.tVt = lk.tVt; q.sub = lk.sub; q.idx = lk.idx; q.map = lk.map; }
    strncpy_s(q.name, sizeof(q.name), kGPSpClass[g_uiCls].name, _TRUNCATE);
    return q;
}
static void UiGateRefresh() {
    const int frame = ImGui::GetFrameCount();
    const int vi = UiVarIndex();
    if (g_uiGate.valid && frame - g_uiGate.frame < 8 && frame >= g_uiGate.frame && g_uiGate.cls == g_uiCls && g_uiGate.var == vi && g_uiGate.look == g_uiLook &&
        g_uiGate.place == g_uiPlace && g_uiGate.squad == g_uiSquad && g_uiGate.allied == g_uiAllied && g_uiGate.hold == g_uiHold && g_uiGate.keep == g_uiKeep)
        return;
    g_uiGate.valid = true; g_uiGate.frame = frame; g_uiGate.cls = g_uiCls; g_uiGate.var = vi; g_uiGate.look = g_uiLook; g_uiGate.place = g_uiPlace;
    g_uiGate.squad = g_uiSquad; g_uiGate.allied = g_uiAllied; g_uiGate.hold = g_uiHold; g_uiGate.keep = g_uiKeep;
    SpReq q = UiBuildReq();
    q.ui = true; q.epoch = g_epoch; q.when = GetTickCount();
    SpGate g;
    const char* why = SpGateOp(q, &g, NULL);
    strncpy_s(g_uiGate.refuse, sizeof(g_uiGate.refuse), why ? why : "", _TRUNCATE);
    strncpy_s(g_uiGate.confirm, sizeof(g_uiGate.confirm), g.confirm, _TRUNCATE);
    if (g_req.op || g_job.active) strcpy_s(g_uiGate.refuse, sizeof(g_uiGate.refuse), "another spawner job is running");
}

static const char* VerdictLine(const GPSpawnClassView& cv, char* b, size_t cap) {
    const GPSpClass& c = kGPSpClass[cv.cls];
    int maps = 0;
    for (uint32_t m = c.mapsMask; m; m >>= 1) maps += (int)(m & 1u);
    _snprintf_s(b, cap, _TRUNCATE, "verdict %s | row +0x60 = %u (%s by default)%s%s%s | placed in this level: %d, in %d campaign maps%s", cv.verdictName, (unsigned)c.rowWeap,
                c.rowWeap ? "Saberlized" : "dormant", (c.flags & SPF_NO_DORMANT_FORM) ? " | no separate dormant form" : "",
                (c.flags & SPF_REWEAPONISES) ? " | the engine re-Saberlizes it" : "", (c.flags & SPF_EXTRA_FILES) ? " | extra files: queued with the loader at spawn (0x41F000)" : "", cv.placedHere, maps,
                cv.inLevel ? "" : " | not in this level: its assets load at spawn (sounds may be silent)");
    if (c.squadSub && !GPSpIsHardBlock(&c)) { // message 0x75 makes the body only: the behaviour needs the parent chain awake
        const size_t n = strlen(b);
        _snprintf_s(b + n, cap - n, _TRUNCATE, " | behaviour needs its squad chain (TR_Distance -> squad) awake: %s", cv.squadAvail ? "a squad exists here" : "no squad in this level");
    }
    return b;
}

void GPSpawnDrawLevelSection() {
    SpInitOnce();
    const float sc = GPOverlayScaleNow();
    char hdr[96];
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Spawner  [%s]###lspawn", GPSpawnStatus());
    if (!ImGui::CollapsingHeader(hdr)) return;
    { // the Settings rows are live: a change there (or Reset to defaults) re-syncs the session choice; a Level-tab pick holds until then
        const int cfgKeep = ProxyCfg()->spawnKeepZone != 0 ? 1 : 0;
        const int cfgPlace = (int)ProxyCfg()->spawnPlacement < SPPL_COUNT ? (int)ProxyCfg()->spawnPlacement : SPPL_CROSSHAIR;
        if (cfgKeep != g_uiKeepFrom) { g_uiKeepFrom = cfgKeep; g_uiKeep = cfgKeep != 0; }
        if (cfgPlace != g_uiPlaceFrom) { g_uiPlaceFrom = cfgPlace; g_uiPlace = cfgPlace; }
    }
    if (!SpOn()) ImGui::TextColored(kWarnC, "Switched off: Settings > Spawn > Enabled. The readouts below work; every action is disabled.");
    if (!GPFeatureOk(GF_SPAWN)) ImGui::TextColored(kBadC, "Spawner refused: %s", GPFeatureWhy(GF_SPAWN));
    CensusRefresh(false);
    ImGui::PushID("spawner");
    // ---- class ----
    GPSpawnClassView cv;
    if (g_uiCls < 0 || g_uiCls >= kGPSpClassN) g_uiCls = 0;
    GPSpawnClassGet(g_uiCls, &cv);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Class");
    ImGui::SameLine();
    char prev[140];
    _snprintf_s(prev, sizeof(prev), _TRUNCATE, "%s%s%s%s", cv.name, cv.nice[0] ? "  \"" : "", cv.nice, cv.nice[0] ? "\"" : "");
    ImGui::SetNextItemWidth(300.0f * sc);
    const bool clsOpen = ImGui::BeginCombo("###spcls", prev);
    if (clsOpen) {
        for (int i = 0; i < kGPSpClassN && i < 40; i++) {
            GPSpawnClassView c2;
            GPSpawnClassGet(i, &c2);
            char l[200];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "%s%s%s%s  %s%s###spc%d", c2.name, c2.nice[0] ? " \"" : "", c2.nice, c2.nice[0] ? "\"" : "",
                        c2.inLevel ? "in this level" : "", c2.blocked ? (c2.needsSquad && !c2.squadAvail ? "  (needs squad: none here)" : "  (not offered)") : "", i);
            if (ImGui::Selectable(l, i == g_uiCls)) { g_uiCls = i; g_uiSquad = -1; g_uiAllied = g_uiHold = false; g_uiLook = SPLOOK_DEFAULT; }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The 40 MO classes of the engine's type table (generated verdicts). The name is the msc_chrctr row of the class.");
    ImGui::SameLine();
    // ---- variant ----
    GPSpawnClassGet(g_uiCls, &cv);
    UiVarsRefresh(clsOpen || g_uiVarOpen);
    ImGui::TextUnformatted("Variant");
    ImGui::SameLine();
    const int vi = UiVarIndex();
    ImGui::SetNextItemWidth(240.0f * sc);
    g_uiVarOpen = false;
    if (ImGui::BeginCombo("###spvar", g_uiVars.v[vi].label)) {
        g_uiVarOpen = true;
        for (int i = 0; i < g_uiVars.n; i++) {
            char l[96];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "%s###spv%d", g_uiVars.v[i].label, i);
            if (ImGui::Selectable(l, i == vi)) g_uiVarSel = g_uiVars.v[i];
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g_uiVars.note[i]);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g_uiVars.note[vi]);
    // ---- look / options ----
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Look");
    ImGui::SameLine();
    if (ImGui::RadioButton("class default###splook0", g_uiLook == SPLOOK_DEFAULT)) g_uiLook = SPLOOK_DEFAULT;
    ImGui::SameLine();
    if (ImGui::RadioButton("dormant###splook1", g_uiLook == SPLOOK_DORMANT)) g_uiLook = SPLOOK_DORMANT;
    ImGui::SameLine();
    if (ImGui::RadioButton("Saberlized###splook2", g_uiLook == SPLOOK_SABERLIZED)) g_uiLook = SPLOOK_SABERLIZED;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Written as d4 bit 0 = the class row's weaponised byte (+0x60) XOR wanted: the engine's own spawn rule (0x430701).\n"
                          "Classes whose controller re-Saberlizes them do not keep the dormant look.");
    ImGui::SameLine();
    ImGui::Checkbox("Allied###spally", &g_uiAllied);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("After the body exists: the shared Ally operation (the same as the Target tab's Ally row).");
    ImGui::SameLine();
    ImGui::Checkbox("Hold###sphold", &g_uiHold);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("After the body exists: Freeze AI (hold flag 697).");
    ImGui::SameLine();
    ImGui::Checkbox("Keep when area unloads###spkeep", &g_uiKeep);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("gf bit 14 (0x4000): the body stays frozen when its area unloads instead of being deleted (0x4302BE).");
    // ---- placement / squad / go ----
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Place");
    ImGui::SameLine();
    PlaceCombo("###spplace", &g_uiPlace, 150.0f * sc);
    if (kGPSpClass[g_uiCls].squadSub) {
        ImGui::SameLine();
        ImGui::TextUnformatted("squad");
        ImGui::SameLine();
        char sp[80];
        if (g_uiSquad == -1) strcpy_s(sp, sizeof(sp), "auto");
        else if (g_uiSquad == -2) strcpy_s(sp, sizeof(sp), "none");
        else _snprintf_s(sp, sizeof(sp), _TRUNCATE, "#%d", g_uiSquad);
        ImGui::SetNextItemWidth(130.0f * sc);
        if (ImGui::BeginCombo("###spsquad", sp)) {
            const int fr = ImGui::GetFrameCount();
            if (!g_uiSq.open || fr - g_uiSq.frame > 1 || g_uiSq.cls != g_uiCls) { // the list of this popup: taken once when it opens
                g_uiSq.open = true; g_uiSq.cls = g_uiCls; g_uiSq.n = 0;      // (the 1 s census never rebuilds it under the mouse)
                for (int i = 0; i < g_cen.nSquad && g_uiSq.n < 16; i++)
                    if (g_cen.squad[i].sub == kGPSpClass[g_uiCls].squadSub) g_uiSq.idx[g_uiSq.n++] = g_cen.squad[i].idx;
            }
            g_uiSq.frame = fr;
            if (ImGui::Selectable("auto (awake, nearest)###sps0", g_uiSquad == -1)) g_uiSquad = -1;
            if (ImGui::Selectable("none###sps1", g_uiSquad == -2)) g_uiSquad = -2;
            for (int i = 0; i < g_uiSq.n; i++) {
                char l[64];
                _snprintf_s(l, sizeof(l), _TRUNCATE, "#%u###spsq%d", (unsigned)g_uiSq.idx[i], i);
                if (ImGui::Selectable(l, g_uiSquad == (int)g_uiSq.idx[i])) g_uiSquad = (int)g_uiSq.idx[i];
            }
            ImGui::EndCombo();
        } else {
            g_uiSq.open = false;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The parent AI_Squad (%s) the new enemy is attached to BEFORE its body is made (the engine's own attach, 0x58BD2F).\n"
                              "ElectricShaver / Iron / AirFreshener / ZombieComputer crash without one; CPU Fan does not move; Alarm Clock does not need it.",
                              GPSpSquadBySub(kGPSpClass[g_uiCls].squadSub) ? GPSpSquadBySub(kGPSpClass[g_uiCls].squadSub)->name : "?");
    }
    ImGui::SameLine();
    UiGateRefresh();
    const char* why = !SpOn() ? "Settings > Spawn > Enabled" : cv.blocked ? cv.blocked : g_uiGate.refuse;
    // the Jump-button pattern (as RowButton): confirmed only after the cached gate's two clicks or when the TICK armed it (a level exit /
    // killzone at the crosshair spot, a reason newer than the 8-frame gate cache)
    const bool goTwo = g_uiGate.confirm[0] != 0 || GPConfirmArmedOp(0) == GPKEY_SPAWN_GO;
    if (GPConfirmButton("Spawn###spgo", why, GPKEY_SPAWN_GO, 0, goTwo, 100.0f * sc)) {
        SpReq q = UiBuildReq();
        q.confirmed = goTwo;
        char text[300];
        const int po = SpQueue(q, text, sizeof(text));
        if (po == SPO_ARMED) GPConfirmArm(GPKEY_SPAWN_GO, 0);
        if (po != SPO_RAN) SpLast(po == SPO_ARMED ? 2 : 3, "%s%s", po == SPO_ARMED ? "needs the second click: " : "refused: ", text);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Creates a new enemy of this class with the engine's own path (CreateMonsterTrigger + message 0x75), focuses it, and logs the steps.%s%s",
                          g_uiGate.confirm[0] ? "\nTwo clicks: " : "", g_uiGate.confirm);
    char vb[400];
    ImGui::TextColored(kDimC, "%.360s", VerdictLine(cv, vb, sizeof(vb)));
    // the class line, "last:" and "job:" are always drawn (dim placeholders), so the lists below never move under the mouse
    if (cv.blocked) ImGui::TextColored(kBadC, "%s", cv.blocked);
    else if (kGPSpClass[g_uiCls].why && kGPSpClass[g_uiCls].verdict != SPV_OK) ImGui::TextColored(kWarnC, "%s", kGPSpClass[g_uiCls].why);
    else ImGui::TextColored(kDimC, "class verdict: %s", cv.verdictName);
    if (g_lastText[0]) {
        ImGui::TextColored(g_lastKind >= 3 ? kBadC : g_lastKind == 2 ? kWarnC : g_lastKind == 1 ? kGoodC : kDimC, "last: %.330s", g_lastText);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", g_lastText);
    } else {
        ImGui::TextColored(kDimC, "last: -");
    }
    if (g_job.active) {
        _snprintf_s(g_jobDesc, sizeof(g_jobDesc), _TRUNCATE, "job: %s on #%u: %s (%.1f s)", g_job.what, (unsigned)g_job.idx, SpJobPhaseText(), (GetTickCount() - g_job.tStart) / 1000.0f);
        ImGui::TextColored(kWarnC, "%s", g_jobDesc);
    } else {
        ImGui::TextColored(kDimC, "job: -");
    }

    // ---- spawned list (design 1.7) ----
    static GPSpawnRecView rv[SP_MAXREC];
    const int nRec = GPSpawnList(rv, SP_MAXREC);
    int nLive = 0;
    for (int i = 0; i < nRec; i++) if (rv[i].live) nLive++;
    char th[80];
    _snprintf_s(th, sizeof(th), _TRUNCATE, "Spawned by %s (%d)###splist", GPIG_NAME, nLive);
    if (ImGui::TreeNode(th)) {
        const char* dw = !SpOn() ? "Settings > Spawn > Enabled" : nLive ? "" : "nothing spawned";
        if (GPConfirmButton("Despawn all###spall", dw, GPKEY_SPAWN_DESPAWN_ALL, 0, true, 110.0f * sc)) {
            char text[240];
            const int po = GPSpawnDespawnAll(true, text, sizeof(text));
            if (po != SPO_RAN) SpLast(3, "%s", text);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Every live record: our own spawns are despawned (0x21 + reap bits), placed enemies spawned early are put back. 4 per tick.");
        const float rowH = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
        if (ImGui::BeginTable("##splistt", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit, ImVec2(0.0f, rowH * 7.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("sp#", ImGuiTableColumnFlags_WidthFixed, 56.0f * sc);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 170.0f * sc);
            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 130.0f * sc);
            ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 58.0f * sc);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 96.0f * sc);
            ImGui::TableHeadersRow();
            for (int i = 0; i < nRec; i++) {
                const GPSpawnRecView& v = rv[i];
                ImGui::PushID((int)v.serial);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                char l[32];
                _snprintf_s(l, sizeof(l), _TRUNCATE, "sp#%u###sprow", v.serial);
                if (v.gone) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                // AllowOverlap: the row's own Put back / Despawn button (column 5, submitted later) takes the hover and the click
                if (ImGui::Selectable(l, false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap) && v.live) GPLockSet(v.t, NULL);
                ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(v.name);
                ImGui::TableSetColumnIndex(2); ImGui::TextUnformatted(v.kindText);
                ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(v.gone ? v.goneWhy : v.state);
                ImGui::TableSetColumnIndex(4);
                if (v.live && v.dist >= 0.0f) ImGui::Text("%.0f m", v.dist); else ImGui::TextUnformatted("-");
                if (v.gone) ImGui::PopStyleColor();
                ImGui::TableSetColumnIndex(5);
                if (v.live) {
                    const SpRec* r = SpRecBySerial(v.serial);
                    bool two = false;
                    char w2[160] = "";
                    const char* wg = r ? SpRecOpGate(*r, &two, w2, sizeof(w2)) : "gone";
                    const bool pb = r && (r->kind == SK_PLACED || r->kind == SK_GROUP);
                    if (GPConfirmButton(pb ? "Put back###sprb" : "Despawn###sprb", !SpOn() ? "Settings > Spawn > Enabled" : (wg ? wg : ""), GPKEY_SPAWN_REC_DESPAWN + (DWORD)(r ? (r - g_rec) : 0), v.t, two, 90.0f * sc)) {
                        char text[240];
                        const int po = GPSpawnDespawn(v.serial, true, text, sizeof(text));
                        if (po != SPO_RAN) SpLast(3, "%s", text);
                    }
                }
                ImGui::PopID();
            }
            if (!nRec) { ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0); ImGui::TextDisabled("none"); }
            ImGui::EndTable();
        }
        ImGui::TreePop();
    }
    // ---- placed enemies that have no body (design 1.3) ----
    char wh[96];
    _snprintf_s(wh, sizeof(wh), _TRUNCATE, "Not spawned yet (%d)###spwait", g_cen.nWaitAll);
    if (ImGui::TreeNode(wh)) {
        ImGui::TextColored(kDimC, "disabled %d . parent asleep %d . range %d . zone %d . killed %d . template %d . saved dead %d . cutscene %d", g_cen.byCode[SR_DISABLED],
                           g_cen.byCode[SR_ANCESTOR], g_cen.byCode[SR_RANGE], g_cen.byCode[SR_ZONE], g_cen.byCode[SR_KILLED], g_cen.byCode[SR_TEMPLATE], g_cen.byCode[SR_SAVED],
                           g_cen.byCode[SR_CUTSCENE]);
        for (int i = 0; i < g_cen.nWait; i++) {
            const WaitRow& w = g_cen.wait[i];
            char l[160];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "#%u %s  %s  %.0f m###spw%d", (unsigned)w.idx, GPTrigTypeName(w.type), w.text, w.dist, i);
            if (ImGui::Selectable(l)) GPLockSet(w.t, NULL);
            if (ImGui::IsItemHovered()) g_cenHoldTick = GetTickCount();
        }
        if (g_cen.nWaitAll > g_cen.nWait) ImGui::TextDisabled("(%d nearest of %d; the Target tab's Filter 'Not spawned' lists them in range)", g_cen.nWait, g_cen.nWaitAll);
        ImGui::TextDisabled("A click focuses the enemy; every action is in the Target tab.");
        ImGui::TreePop();
    }
    ImGui::PopID();
}
