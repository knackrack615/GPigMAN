// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.3 (proxy v9.3 step 3): ONE engine-driven "Object actions" panel for ANY locked trigger.
// Rows come from the generated gpig_objcat.h (gen_objcat.py gen ver 2) and the trigger's live
// gamescript; nothing is hand-picked per class.
//   * Readout (Gather) runs in the overlay frame (main thread) and only READS game memory, inside SEH.
//   * Every write / engine call / message runs in the TICK drain (Hook_Tick 0x458A3A, flow 3, before UpdateTriggers
//     0x4730A0) after Resolve() re-checked {t, [t], +0x104, +0x134, map [0x8FC8C4]} (+ body / handler / script object
//     when used) in that same tick.
//   * Send = exact copy of SendMessage 0x46D660: dead -> dropped; r = vt[7](msg); r == 1 -> 0x46D5E0, r == 2 -> 0x46D610.
//   * Rate limits: one message per trigger per tick; nothing while the trigger's own onmessage proc has a thread (v7 would
//     be overwritten and the engine's 0x115 relay lost): such requests wait (<= 3 s, GPReq expiry).
//   * Two clicks for every U2 tag (kGPTagsTwoClick), the runtime tags (persists with a valid key, replays, relay-any,
//     progression, MO template mass, counter +1), raw ids and destructive lifecycle actions. Hard blocks only where the
//     engine itself would crash: row gates NULLHANDLER / SQUADBOUND / SOCKETONLY / PLAYERBODY on the target, on every
//     template clone (0x42FC3E) and, for Fire output / Broadcast, on every live link (0x46FC90 / 0x46D6D0); RMV stubs,
//     ids > 0x11E, raw 0x10C, sync self-sleep.
// v1.4 (proxy v9.3b part 1): the header's "Progression:" line (class flag + link tags) is replaced by the data-driven
// Level logic line and section (gpig_levellogic.cpp); the Links table shows each link's tier badge. Experimental actions
// (Settings [Target] ExperimentalActions; v1.5: its own Experimental section): Revive / Respawn (as variant) jobs that replay
// the engine's own MO messages 0x21 (v1.4-v1.5: 0x79) / 0xBB / 0x75 through the same SendMessage copy and hard gates, one step per tick,
// every step in the Action log; variants from engine data only (liquid switch in SetWeaponised, the MO_Human d8 skin
// preloader, classes with the same chrctr model files and trigger size).
// v1.4 stun fix (2026-11-09): GPObjSendNow lets the enemy Unstun send the class's own end-stun message (SatelliteDish
// 0x11, found by gen_stuntab.py) through this file's send path: hard gates, limiter, busy check, 0x46D660 replica.
// v1.5 (proxy v9.3c, unified Target tab step 1): the panel is split into section exports (GPObjDraw* in gpig_internal.h)
// that the unified tab composes; Visual "cue n" buttons became Messages rows, the A-dupes (Object header Level logic line)
// are gone, Broadcast / MO Kill / hit poke moved to Advanced (Raw message, More), Remove body / Reset label to Lifecycle,
// Clear stored state is a generic object op (OOP_CLEAR_STORED, the class's labelled key slot). Every request carries the
// lock it came from (GPObjReq.via; core refuses others). The 60-tick watch also follows an enemy's 695 / AI mode / Look
// want/is / stored / stun task and logs the observed mode at +1 and +10 ticks. Engine-data accessors for the picker
// (family flags, container, state text with the generated slot-bit names). gpig_objcat.h gen ver 5.
// v1.5 step 2 (unified tab UI): gpig_target_ui.cpp composes the sections; the interim GPObjDraw(lk, part) wrapper is
// gone. New: GPObjDrawSendButton (generated engine entries routed through a message), GPObjLastResult (the tab's fixed
// "last:" line and the pinned compact view), GPObjWatchBefore (enemy ops log their before -> after diff), hover preview on
// Links rows ([Overlay] HoverPreview), the Data tree is closed by default for every lock (it lives under Advanced).
// v1.6 (proxy v9.4 impl-2, msg 0x79 fix): the Experimental Respawn job despawns with MO message 0x21, not 0x79. 0x79 sets
// no disable bit and no latch, and the MO wake vt[6] 0x42E970 never checks for a body, so the same frame's UpdateTriggers
// spawned a fresh full-HP body of the OLD variant at once (the job then waited 10 s and aborted). 0x21 leaves gf bit0 set
// (0x42FD07, after the every-id clear 0x42FCD3): asleep and bodyless until the job's own 0xBB. A job stopped in between
// logs how to bring the enemy back. The Messages rows for 0x21 / 0x79 state the real effect (gpig_objcat.h gen ver 6).
// v1.6 (proxy v9.4 impl-3, MCP link): Action-log lines of an assistant call carry "[MCP] " and go to the event stream,
// SendNow accepts the message tap's thunk in vt[7], GPObjRunOp reports its refusal / result to the MCP call.
// Static analysis only when written (2026-11-09); not run in game.
// ---- v9.5 object begin ----
// v9.5 (object): the Actions table carries first-class Disable (0x21) / Enable (0x22) rows taken from the class's catalog rows (tags
// DISABLES / ENABLES) and, under a TR_Distance parent, a secondary "Unload area" row (0x21 to the parent) whose text lists the awake
// descendants it hides. Lifecycle: Sleep says when the update loop re-wakes the trigger (enabled + parent chain awake); Remove body on a
// static / door / box class warns that it skips the engine's body release 0x422090 (two clicks, no hard block: not a crash site).
// The MCP link exports the same rows (GPObjActionRows / GPObjActionRowOf / GPObjLifeNotesOf, keys 0xF0000..0xFFFFF) from a snapshot of
// the asked trigger, built by the tab's own code.
// ---- v9.5 object end ----
#include "gpig_internal.h"
#include "gpig_rpc.h" // v9.4 MCP link: Action log source "[MCP]" + events, tap-aware SendNow, refusal outcome
#include "gpig_imgui.h"
#include "gpig_trigtypes.h"
#include "gpig_objcat.h" // generated (gen_objcat.py): include in THIS translation unit only
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

int GPSehCapture(EXCEPTION_POINTERS* ep, DWORD* rec);        // gpig_core.cpp: __except filter, rec[4] = {code, address, kind, data}
void GPSehDescribe(const DWORD* rec, char* buf, size_t cap); // gpig_core.cpp: "code 0x... at module+0x... (va)[, read of 0x...]"

static_assert(kGPOCBuildTs == 0x4A27C5EFu, "gpig_objcat.h is for another exe build");
static_assert(kGPOCGenVer >= 6u, "gpig_objcat.h gen ver 6 (row notes, slot-bit names, families, Dish effect labels, MO "
                                 "0x21 / 0x79 despawn wake labels) needed: re-run gen_objcat.py");
static_assert(GPTB_COUNT <= 64, "tag bits");

// ============================================================================================
// Engine addresses (2009-06-04 Steam build)
// ============================================================================================
static const DWORD kEnv = 0x00912AA8;          // XItemEnv: 0x46D610 / 0x46D5E0 / 0x60D05B thiscall (ecx unused for the first two)
static const DWORD kMapHash = 0x008FC8C4;
static const DWORD kPlayerItem = 0x00912AA4, kDarwinItem = 0x009128DC; // row gate PLAYERBODY (0x42FD1C)
static const DWORD kRangeOrigin = 0x0091256C;  // 0x4219F0: dist^2 from t+0xA4 vs t+0xF4
static const DWORD kObjTable = 0x0091385C;     // object-state table {entries, count}; entry {u16 key, u16 value}
static const DWORD kCI_BaseScript = 0x006F88AC, kCI_Enemy = 0x0070BF80;
static const DWORD kScriptVt = 0x006F2764;     // XGameScriptMain (ctor 0x408C1B)
static const DWORD kVisContainer = 0x0106003A; // IO_Container visual file (t+0x11C)
static const DWORD kBSRemoveBody = 0x0045B160, kBSResetLabel = 0x00459CC0; // BaseScript vt[50] / vt[51]
static const DWORD kMsg = 0x41080000;          // message base; also the d15 "no output" sentinel (0x46FC96)
static const DWORD kSocketHMin = 0x600;        // 0x438BCC reads handler+0x5FC
static const DWORD kHMO = 0x0042FC30, kHSocket = 0x00438BA0; // handlers looked up in kGPOCHandlers
static const DWORD kHCounter = 0x00440EA0;     // TR_Counter vt[7]: count byte +0x137, 0x53 = -1, 0x64 = reset, else +1

typedef int(__fastcall* Vt7_t)(void* t, void* edx, DWORD msg);                  // XTrigger vt[7] ret 4
typedef void(__fastcall* EnvTrig_t)(void* env, void* edx, void* t);              // 0x46D610 / 0x46D5E0 ret 4
typedef void(__fastcall* TrigBits_t)(void* t, void* edx, DWORD bits);            // 0x420BF0 ret 4
typedef void(__fastcall* ThisV_t)(void* p, void* edx);                           // 0x41F2E0 plain ret
typedef int(__fastcall* ThisI_t)(void* p, void* edx);                            // BaseScript vt[50] / vt[51] plain ret
typedef DWORD(__fastcall* RunScript_t)(void* s, void* edx, DWORD id, DWORD force); // 0x403010 ret 8
typedef void(__fastcall* KillThread_t)(void* s, void* edx, DWORD slot);          // 0x4012B0 ret 4
typedef void(__fastcall* DropLoot_t)(void* h, void* edx, void* params);          // 0x45F5E0 ret 4
typedef DWORD(__fastcall* EntryLookup_t)(void* env, void* edx, DWORD e4, DWORD idx); // 0x60D05B ret 8
typedef void(__cdecl* Broadcast_t)(void* t, DWORD msg);                          // 0x41E960 cdecl
typedef DWORD(__fastcall* ObjSet_t)(void* tab, void* edx, DWORD key, DWORD v);    // 0x476CE0 ret 8 (E_ObjStateSet)
static const EnvTrig_t GameActivate = (EnvTrig_t)0x0046D610;
static const EnvTrig_t GameDeactivate = (EnvTrig_t)0x0046D5E0;
static const TrigBits_t GameSetStateBits = (TrigBits_t)0x00420BF0;
static const ThisV_t GameCreateGameScript = (ThisV_t)0x0041F2E0;
static const RunScript_t GameRunScript = (RunScript_t)0x00403010;
static const KillThread_t GameKillThread = (KillThread_t)0x004012B0;
static const DropLoot_t GameDropLoot = (DropLoot_t)0x0045F5E0;
static const EntryLookup_t GameEntryLookup = (EntryLookup_t)0x0060D05B;
static const Broadcast_t GameBroadcast = (Broadcast_t)0x0041E960;
static const ObjSet_t GameObjStateSet = (ObjSet_t)0x00476CE0;     // v1.4 experimental: Revive clears the stored state
static const DWORD kIdxDeathTask = 0x00915634;                  // motor task index global (tasks = [h+0x4EC]), Death
static const DWORD kIdxXfTask = 0x00915648, kIdxStunTask = 0x00915630; // v1.5 watch: Transform (+4 want, +5 is) / Stun (+4 secs)
static const DWORD M_ACTIVE = 0x6100004C;                       // enemy controller Active mode (instant weaponise gate)

// Squad-bound MO classes (hard blocks = proven crash sites, generated verdicts in gpig_spawntab.h, evidence VAs + signatures
// SP_Crash*): ElectricShaver 0x56085B, Iron 0x56B0BC, AirFreshener 0x54B719 (GetSquadOfType 0x540070 result used unchecked) and
// ZombieComputer without any parent (0x58BA19). CPUFan without its squad does not move (guard 0x55B4B6): not a block. The
// verdicts come from GPSpawnHardNeed (gpig_spawn.cpp), which uses a conservative fallback list when the evidence
// signatures do not all match. Row gate SQUADBOUND on MO 0x75.

static const ImVec4 kWarn(1.0f, 0.82f, 0.30f, 1.0f), kBad(1.0f, 0.45f, 0.40f, 1.0f), kGood(0.45f, 1.0f, 0.45f, 1.0f),
    kDim(0.65f, 0.65f, 0.65f, 1.0f), kInfo(0.45f, 0.85f, 1.0f, 1.0f);

// ============================================================================================
// Pure readers (no engine calls). Callers hold an SEH frame.
// ============================================================================================
static inline BYTE Rb(DWORD a) { return *(const volatile BYTE*)a; }
static inline WORD Rw(DWORD a) { return *(const volatile WORD*)a; }
static inline float Rf(DWORD a) { return *(const volatile float*)a; }
static bool InText(DWORD p) { return p >= 0x00401000 && p < 0x006F2000; }
static bool KeyValid(DWORD key) { return (key & 0xFFFF0000) == 0x42000000 && (key & 0xFFFF) != 0; }

static DWORD CIOfVt(DWORD vt) { // vt[0] = 'mov eax, imm32; ret' (class-info getter)
    if (vt < 0x00401000 || vt >= 0x00B78000) return 0;
    const DWORD f = Rd(vt);
    if (!InText(f) || Rb(f) != 0xB8 || Rb(f + 5) != 0xC3) return 0;
    return Rd(f + 1);
}
static bool CIKindOf(DWORD ci, DWORD target) {
    for (int i = 0; ci && i < 16; i++, ci = Rd(ci)) if (ci == target) return true;
    return false;
}
static void CIName(DWORD ci, char* out, size_t cap) {
    out[0] = 0;
    if (!ci) return;
    const DWORD n = Rd(ci + 4);
    if (n < 0x00401000 || n >= 0x00B78000) return;
    size_t i = 0;
    while (i + 1 < cap) { const BYTE c = Rb(n + (DWORD)i); if (c < 0x20 || c >= 0x7F) break; out[i] = (char)c; i++; }
    out[i] = 0;
}
static int ObjStateRead(DWORD key) { // replica of 0x476CC0(key, 0) / find 0x476C70
    if (!KeyValid(key)) return -1;
    const DWORD entries = Rd(kObjTable), n = Rd(kObjTable + 4);
    if (!entries || n > 0x2000) return 0;
    for (DWORD i = 0; i < n; i++)
        if (Rw(entries + 4 * i) == (WORD)(key & 0xFFFF)) return Rw(entries + 4 * i + 2);
    return 0;
}
static DWORD HandlerSize(DWORD h) { const DWORD ci = CIOfVt(Rd(h)); return ci ? Rd(ci + 8) : 0; }
static bool SquadOk(DWORD t, DWORD sub) { // 0x540070 replica: parent [t+0x94] family 0x1E00000E with that subtype
    const DWORD p = Rd(t + 0x94);
    return p && Rd(p + 0x100) == 0x1E00000E && Rd(p + 0x104) == sub;
}
static DWORD SquadNeedOf(int type) { return GPSpawnHardNeed(type, NULL); }
static bool ParentGateBad(DWORD t, int type) { // hard-block verdict class without its squad parent (or, ZombieComputer, any parent)
    bool anyParent = false;
    const DWORD need = GPSpawnHardNeed(type, &anyParent);
    return need && (anyParent ? Rd(t + 0x94) < 0x10000 : !SquadOk(t, need));
}

// ============================================================================================
// Generated tables: lookups + runtime check (once, from CheckSignatures)
// ============================================================================================
static bool g_hOk[64], g_cOk[192];
static bool g_csCodeOk = false; // OB_Cutscene readiness: the engine code whose layouts CsFactsOf reads matches (CsCodeOk)
static bool CsCodeOk();
static int g_hMO = -1, g_hSocket = -1, g_hCounter = -1;
static_assert(sizeof(kGPOCHandlers) / sizeof(kGPOCHandlers[0]) <= 64 && sizeof(kGPOCClasses) / sizeof(kGPOCClasses[0]) <= 192,
              "raise g_hOk / g_cOk");

static int ClassOfVt(DWORD vt) {
    for (int i = 0; i < kGPOCClassN; i++) if (kGPOCClasses[i].vt == vt) return i;
    return -1;
}
static bool ClassHasHandler(int cls, int h) {
    if (cls < 0 || h < 0) return false;
    for (int k = 0; k < 4; k++) if (kGPOCClasses[cls].chain[k] == h) return true;
    return false;
}
static const char* Str(int i) { return (i >= 0 && i < kGPOCStrN) ? kGPOCStr[i] : ""; }

static DWORD CrcUpd(DWORD c, DWORD p, DWORD n) { // zlib crc32 (0xEDB88320), state form; caller holds an SEH frame
    for (DWORD i = 0; i < n; i++) {
        c ^= Rb(p + i);
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return c;
}

bool GPObjTablesOk(const char** why) {
    static char buf[96];
    int hBad = 0, cBad = 0;
    __try {
        for (int i = 0; i < kGPOCHandlerN; i++) {
            const GPOCHandler& h = kGPOCHandlers[i];
            bool ok = true;
            for (int k = 0; k < 16 && ok; k++) ok = Rb(h.va + (DWORD)k) == h.sig[k];
            if (ok && h.jtVa[0]) {
                DWORD c = CrcUpd(0xFFFFFFFFu, h.jtVa[0], h.jtLen[0]);
                if (h.jtVa[1]) c = CrcUpd(c, h.jtVa[1], h.jtLen[1]);
                ok = (~c) == h.jtCrc;
            }
            g_hOk[i] = ok;
            if (!ok) { hBad++; GPLog("object tables: handler 0x%08X (%s) bytes/jump table MISMATCH: its rows are raw-send only", h.va, Str(h.name)); }
            if (h.va == kHMO) g_hMO = i;
            if (h.va == kHSocket) g_hSocket = i;
            if (h.va == kHCounter) g_hCounter = i;
        }
        if (!g_hOk[0] || !g_hOk[1]) { *why = "base handlers 0x421500 / 0x421670 do not match gpig_objcat.h"; return false; }
        for (int i = 0; i < kGPOCClassN; i++) {
            const GPOCClass& c = kGPOCClasses[i];
            bool ok = Rd(c.vt + 7 * 4) == c.slot[0] && Rd(c.vt + 9 * 4) == c.slot[1] && Rd(c.vt + 12 * 4) == c.slot[4] &&
                      Rd(c.vt + 13 * 4) == c.slot[5] && GPTrigTypeFromVt(c.vt) == (int)c.typeIdx;
            for (int k = 0; k < 4 && ok; k++) if (c.chain[k] != 255) ok = c.chain[k] < kGPOCHandlerN && g_hOk[c.chain[k]];
            g_cOk[i] = ok;
            if (!ok) cBad++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *why = "exception while checking gpig_objcat.h";
        return false;
    }
    if (g_hMO < 0 || g_hSocket < 0) { *why = "gpig_objcat.h lacks the MO / socket handlers"; return false; }
    g_csCodeOk = CsCodeOk();
    if (!g_csCodeOk) GPLog("object tables: cutscene readiness code (0x479CE0 / 0x6128C7 / 0x4795E0 / 0x624803) MISMATCH: "
                           "OB_Cutscene 0x00 / 0x22 / Wake starts are refused");
    if (cBad * 2 > kGPOCClassN) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d of %d classes do not match gpig_objcat.h", cBad, kGPOCClassN);
        *why = buf;
        return false;
    }
    GPLog("object tables: %d handlers (%d mismatched), %d classes (%d mismatched: raw send only), %d rows, gen ver %u",
          kGPOCHandlerN, hBad, kGPOCClassN, cBad, (int)(sizeof(kGPOCRows) / sizeof(kGPOCRows[0])), (unsigned)kGPOCGenVer);
    *why = "";
    return true;
}

static int RowOf(int cls, DWORD id16) { // class row for a message id (low16), -1 = none
    if (cls < 0) return -1;
    const GPOCClass& c = kGPOCClasses[cls];
    for (int r = c.firstRow; r < c.firstRow + c.nRows; r++) if (kGPOCRows[r].id == id16) return r;
    return -1;
}
static bool RowCanSleep(int cls, DWORD msg) { // class case can return 1 (sleep: frees the script inside RunSync)
    if ((msg >> 16) != 0x4108) return false;
    const int r = RowOf(cls, msg & 0xFFFF);
    return r >= 0 && (kGPOCRows[r].retMask & 0x2) != 0;
}
static const GPOCSlotLabel* SlotLabel(int cls, int type, int slot) { // class row first, then every MO_, then every class
    const GPOCSlotLabel* mo = NULL;
    const GPOCSlotLabel* any = NULL;
    for (size_t i = 0; i < sizeof(kGPOCSlotLabels) / sizeof(kGPOCSlotLabels[0]); i++) {
        const GPOCSlotLabel& l = kGPOCSlotLabels[i];
        if (l.slot != slot) continue;
        if (cls >= 0 && l.cls == kGPOCClasses[cls].typeIdx) return &l;
        if (l.cls == 0xFFFE && GPIsMOType(type)) mo = &l;
        if (l.cls == 0xFFFF) any = &l;
    }
    return mo ? mo : any;
}
// Data editor two-click rule (TICK re-checks it): keys, hashes, messages, unlabelled slots, table flags
static bool DataNeedsConfirm(const GPOCSlotLabel* l, DWORD oldV, DWORD newV) {
    if (!l) return true;
    if (l->kind == GPSK_KEY || l->kind == GPSK_HASH || l->kind == GPSK_MSG) return true;
    if (l->flags & GPSL_CONFIRM) return true;
    if ((l->flags & GPSL_CONFIRM_RAISE) && (int)newV > ((int)oldV > 0 ? (int)oldV : 10)) return true; // <= 0 reads as 1.0 m (0x55D8B0)
    return false;
}

// ============================================================================================
// Hard gates (design "Hard gate"): only sites where the engine itself would crash. One fact set per send target, read
// from live memory (TICK) or in Gather (snapshot for the UI). Caller holds an SEH frame.
// ============================================================================================
// ---- OB_Cutscene start readiness ----
// Start path (VERIFIED in the memdump): vt[7] 0x435D00 calls vt[5] 0x43C300 for ids 0x00 / 0x22 at once (also asleep);
// with no body, d1 bit19 / bit16 clear and no movie id in d10 (0x4210xxxx, low16 != 0) vt[5] calls vt[15] 0x43C5D0, which
// builds the cutscene item and reads the cutscene data through 0x41ACB0 -> 0x625E0E -> XCutScene vt[6] 0x417900 ->
// 0x63718A. No check on that path asks whether the data is resident. The engine's own resident test is the trigger
// preloader's poll 0x479C90: entry +0x19 is set once the file resource (+0x10) and, for a named entry, the entry
// resource (+0x14) report loaded (vt[1]); the loader 0x479950 releases +0x10 / +0x14 under its memory budget (0x4789E0)
// and re-requests them asynchronously (0x478900, flag 1) without touching +0x19, and the poll skips entries with +0x19
// set. So +0x19 alone does not say "loaded": CsFactsOf re-runs vt[1] of both resources itself (read-only copies of
// 0x624803 / 0x6249F6 below). The trigger gets its preload object [t+0xA0] at creation (0x423862) unless gf bit 0x800 is
// set; then only message 0x11E creates it (0x4218C1, nothing while +0xA0 exists). The file header the start path
// dereferences is the handle object's +0x24 (IsLoaded 0x624803, handle lookup 0x6128C7).
static const DWORD kCsVt7 = 0x00435D00;                          // OB_Cutscene / AI_Anchor vt[7]
static const DWORD kPreloadVt = 0x006F9984;                      // trigger preload object (ctor 0x4795E0, 0x1C bytes)
static const DWORD kResHandleN = 0x0090C474, kResHandleTab = 0x0090C478; // sorted {key, handle object} pairs (0x6128C7)
static const DWORD kResFileVt = 0x00720D64, kResEntryVt = 0x00720DA4; // the two resource classes (vt[1] 0x624803 / 0x6249F6)
enum { CS_READY = 1, CS_NOREQ, CS_EMPTY, CS_BADPRE, CS_NOOWN, CS_LOADING, CS_RELOADING, CS_RELEASED, CS_RESUNK, CS_NOHEADER, CS_UNVERIFIED };
// The code whose layouts CsFactsOf / ResHandleObj read (unique in .text of the memdump): the poll's entry-flag tests
// +0x1A / +0x19, the handle-table search (count 0x90C474, pairs 0x90C478), the preload object's vtable store, IsLoaded's
// state +0x18 / header +0x24 test; plus every function the resource-loaded copies below replicate (each pattern unique
// in .text) and the two vt[1] slots. Checked once from GPObjTablesOk (reads the exe image only).
static bool CsHexAt(DWORD va, const char* hex) {
    for (DWORD j = 0; hex[2 * j] && hex[2 * j + 1]; j++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            const char c = hex[2 * j + k];
            v = v * 16 + (unsigned)(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 0);
        }
        if (Rb(va + j) != (BYTE)v) return false;
    }
    return true;
}
static bool CsCodeOk() {
    static const struct { DWORD va; const char* hex; } kx[] = {
        {0x0062468F, "ff7108e830e2feff85c05974048b4024c333c0c3"}, // file header of a resource ([res+8] key -> handle +0x24)
        {0x006249F6, "568bf1e891fcffff85c074146a01ff76308bc8e8d0d0feff83f8030f94c05ec332c05ec3"}, // entry resource vt[1]
        {0x00611ADE, "53578b7c240cf7c7000000ff8bd974116a108d43405057e8720f010083c40c8bf885ff75056a0358eb408d4b400fbf013bf856733257"
                     "e89772e4ff8b700c85f67425807c2414007418807e1803751257568bcbe8daf6ffff84c075056a0258eb080fb64618eb0233c05e5f5bc20800"},
        {0x00611210, "558bec518b450880781803894dfc740432c0eb505333db3858297404b001eb438b401483c0088b083bcb565774318d34013bf3742a"
                     "66391e76258d7e020fb7073b450c74108b4dfc6a0150e87e08000083f80375130fb7064347473bd87cdeb0015f5e5bc9c2080032c0ebf5"},
        {0x00622A6C, "538b5c24088bc325000000fff7d81bc08bcb40c1e91f0bc174098bc325ffffff00eb0383c8ff85c07c108b4c240c0fbf093bc17c7e83"
                     "c8ff5bc38b44240c0fbf480285c97e10ff7424105053e80cfcffff83c40c5bc38b500485d2750433c0eb048d440204568d3488f7d983"
                     "f903577e2d33ff498d4101eb173bc774313bd376068bc833c0eb058bf833c04003c103c7992bc2d1f88b14863bd375ddeb1333c085c9"
                     "7e0a3b1c867408403bc17cf683c8ff5f5e5bc3"},
        {0x006226C9, "558bec8b450c0fbf480283f9038b500456577e4185d2750433f6eb048d74020433ff498d4101eb183bc774463b550876068bc833c0eb"
                     "058bf833c04003c103c7992bc2d1f88bd00faf55108b14323b550875d5eb2085d274048d54020433c085c97e0f8b75083b32740b0355"
                     "10403bc17cf183c8ff5f5e5dc3"},
        {0x00458DB0, "8b410485c0750e8b44240433c9c1e00403c1c204008d4c08048b442404c1e00403c1c20400"},
        {0x00479D01, "8b063bc30f84da00000083f8ff0f84d1000000395e100f84c80000008b4e108b118b4204ffd084c00f84b6000000807e1800752883c8"
                     "ff3946047505394608741b395e140f849a0000008b4e148b118b4204ffd084c00f8488000000"}, // the poll's vt[1] calls
    };
    for (size_t i = 0; i < sizeof(kx) / sizeof(kx[0]); i++) if (!CsHexAt(kx[i].va, kx[i].hex)) return false;
    if (Rd(kResFileVt + 4) != 0x00624803 || Rd(kResEntryVt + 4) != 0x006249F6) return false;
    static const struct { DWORD va; BYTE n; BYTE b[32]; } k[] = {
        {0x00479CE0, 32, {0x8B, 0x47, 0x10, 0x80, 0x7C, 0x28, 0x1A, 0x00, 0x8D, 0x34, 0x28, 0x74, 0x0A, 0xC6, 0x44, 0x24,
                          0x17, 0x01, 0xE9, 0xEE, 0x00, 0x00, 0x00, 0x80, 0x7E, 0x19, 0x00, 0x0F, 0x85, 0xE4, 0x00, 0x00}},
        {0x006128C7, 23, {0x8B, 0x0D, 0x78, 0xC4, 0x90, 0x00, 0x85, 0xC9, 0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x57, 0x74,
                          0x37, 0x8B, 0x35, 0x74, 0xC4, 0x90, 0x00}},
        {0x004795E0, 10, {0x8B, 0xC1, 0x33, 0xC9, 0xC7, 0x00, 0x84, 0x99, 0x6F, 0x00}},
        {0x00624803, 26, {0xFF, 0x71, 0x08, 0xE8, 0xBC, 0xE0, 0xFE, 0xFF, 0x85, 0xC0, 0x59, 0x74, 0x0E, 0x80, 0x78, 0x18,
                          0x04, 0x74, 0x08, 0x83, 0x78, 0x24, 0x00, 0x0F, 0x95, 0xC0}},
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        for (BYTE j = 0; j < k[i].n; j++) if (Rb(k[i].va + j) != k[i].b[j]) return false;
    return true;
}
static DWORD ResHandleObj(DWORD key) { // read-only replica of the table search in 0x6128C7; 0 = no handle (the engine would create one)
    const DWORD n = Rd(kResHandleN), tab = Rd(kResHandleTab);
    if (!tab || !n || n > 0x100000) return 0;
    DWORD lo = 0, hi = n;
    for (int guard = 0; lo < hi && guard < 32; guard++) {
        const DWORD mid = lo + (hi - lo) / 2, k = Rd(tab + 8 * mid);
        if (k == key) return Rd(tab + 8 * mid + 4);
        if (k < key) lo = mid + 1; else hi = mid;
    }
    return 0;
}

// ---- read-only copies of the engine's resource-loaded tests (CsCodeOk compares every copied function byte for byte) ----
// 0x6226C9 (stride 0x10) / the inline search at 0x622AD1 (stride 4): index of id among m sorted keys, -1 = absent.
static int CsSearch(DWORD id, DWORD keys, int m, DWORD stride) {
    if (!keys || m <= 0) return -1; // a zero base: the engine would read from address 0 + i * stride
    if (m <= 3) {
        for (int i = 0; i < m; i++) if (Rd(keys + stride * (DWORD)i) == id) return i;
        return -1;
    }
    int lo = 0, hi = m - 1, a = m;
    for (int guard = 0; guard < 64; guard++) {
        const int mid = a / 2;
        const DWORD k = Rd(keys + stride * (DWORD)mid);
        if (k == id) return mid;
        if (mid == lo) return -1;
        if (k > id) { hi = mid; a = lo + hi; } else { lo = mid; a = 1 + hi + lo; }
    }
    return -1;
}
// 0x622A6C(id, tab = header + 0x40, 0x10): {+0 short count, +2 short n, +4 self-relative offset of the key table}
static int CsEntryIndex(DWORD id, DWORD tab) {
    if (!(id & 0xFF000000) || (id & 0x80000000)) { const int ix = (int)(id & 0xFFFFFF); return ix < (int)(short)Rw(tab) ? ix : -1; }
    const int n = (int)(short)Rw(tab + 2);
    const DWORD rel = Rd(tab + 4), base = rel ? tab + rel + 4 : 0;
    if (!base) return -1;
    if (n > 0) return CsSearch(id, base, n, 0x10);
    return CsSearch(id, base + 4 * (DWORD)n, -n, 4); // n <= 0: the keys sit |n| dwords before the base (0x622AD2)
}
// 0x611ADE(header, id, 1): entry state, 3 = loaded; with state 3 the entry's dependencies must be loaded too (0x611210,
// else 2). -1 = not decidable here (walk budget / depth spent, zero record offset): callers treat it as not loaded.
static int CsEntryState(DWORD hdr, DWORD id, int depth, int* budget) {
    if (--*budget < 0 || depth > 8) return -1;
    const DWORD ix = (id & 0xFF000000) ? (DWORD)CsEntryIndex(id, hdr + 0x40) : id;
    if (ix == 0) return 3;
    if (ix >= (DWORD)(int)(short)Rw(hdr + 0x40)) return 0;
    const DWORD rel = Rd(hdr + 0x44); // 0x458DB0: record = header + 0x40 + rel + 4 + ix * 0x10
    if (!rel) return -1;
    const DWORD e = Rd(hdr + 0x40 + rel + 4 + 0x10 * ix + 0xC);
    if (!e) return 0;
    const int st = Rb(e + 0x18);
    if (st != 3 || Rb(e + 0x29)) return st;
    const DWORD p = Rd(e + 0x14) + 8, c = Rd(p);
    if (!c || !(c + p)) return 3;
    const DWORD list = c + p, nd = Rw(list);
    for (DWORD k = 0; k < nd; k++) {
        const DWORD dep = Rw(list + 2 + 2 * k);
        if (dep == ix) continue;
        const int ds = CsEntryState(hdr, dep, depth + 1, budget);
        if (ds < 0) return -1;
        if (ds != 3) return 2;
    }
    return 3;
}
// vt[1] of a preload resource: 1 = loaded, 0 = not (yet), -1 = unknown class or not decidable.
static int CsResLoaded(DWORD res, int* budget) {
    const DWORD vt = Rd(res);
    if (vt == kResFileVt) { // 0x624803: handle exists, state != 4, file header present
        const DWORD h = ResHandleObj(Rd(res + 8));
        return h && Rb(h + 0x18) != 4 && Rd(h + 0x24) ? 1 : 0;
    }
    if (vt == kResEntryVt) { // 0x6249F6: file header (0x62468F), then the entry state 3
        const DWORD h = ResHandleObj(Rd(res + 8)), hdr = h ? Rd(h + 0x24) : 0;
        if (!hdr) return 0;
        const int st = CsEntryState(hdr, Rd(res + 0x30), 0, budget);
        return st < 0 ? -1 : st == 3 ? 1 : 0;
    }
    return -1;
}

struct GateFacts {
    bool noHandler, squadBad, sockSmall, player, wakeCrash; DWORD crashVA;
    bool csClass, csStarts; BYTE csState, csDone, csTotal; DWORD csFile; // OB_Cutscene: vt[7] 0x435D00 class, start path builds the item, readiness
};
// Readiness of the data the start path reads (CS_READY = resident). Caller holds an SEH frame.
static void CsFactsOf(DWORD t, int cls, GateFacts* f) {
    if (cls < 0 || kGPOCClasses[cls].slot[0] != kCsVt7) return;
    f->csClass = true;
    if (!g_csCodeOk) { f->csState = CS_UNVERIFIED; } // csStarts below decides whether the gate applies
    const DWORD d1 = Rd(t + 0x10), d10 = Rd(t + 0x34), entry = Rd(t + 0x120);
    const bool movie = (d10 & 0xFFFF0000) == 0x42100000 && (d10 & 0xFFFF) != 0;
    // d1 bit16 (set by the natural end 0x4184D1 and by a movie request): vt[5] skips the build; with d1 bit18 and bit0
    // clear it clears bit16 (0x43C51E) and the next update of the woken trigger builds the item
    const bool played = (d1 & 0x10000) != 0, rearms = played && !(d1 & 0x40000) && !(d1 & 1);
    f->csStarts = Rd(t + 0xE8) == 0 && !(d1 & 0x80000) && (!played || rearms) && !movie && (entry & 0x7F000000) == 0x04000000;
    if (f->csState == CS_UNVERIFIED) return;
    const bool ownFile = (Rd(t + 0x108) & 0x2000000) != 0; // tf bit25: file t+0x11C (0x41ACBF), else the zone's file
    const DWORD P = Rd(t + 0xA0);
    if (!P) { f->csState = CS_NOREQ; return; }
    if (Rd(P) != kPreloadVt) { f->csState = CS_BADPRE; return; }
    const int n = (int)Rd(P + 0xC);
    const DWORD arr = Rd(P + 0x10);
    if (n <= 0) { f->csState = CS_EMPTY; return; }
    if (n > 256 || !arr) { f->csState = CS_BADPRE; return; }
    int own = -1, total = 0, done = 0, budget = 4096;
    bool released = false, reloading = false, unknown = false;
    for (int i = 0; i < n; i++) {
        const DWORD e = arr + 0x1C * (DWORD)i;
        if (Rb(e + 0x1A)) continue; // dropped entry (0x4788D6), skipped by the poll (0x479CE3)
        total++;
        if (own < 0 && Rd(e + 8) == entry && (!ownFile || Rd(e) == Rd(t + 0x11C))) own = i;
        if (!Rb(e + 0x19)) continue; // the poll has not seen it loaded yet
        // the poll's own test (0x479D14..0x479D57): vt[1] of +0x10, and of +0x14 for a named entry with +0x18 clear
        const bool needEntry = !Rb(e + 0x18) && (Rd(e + 4) != 0xFFFFFFFF || Rd(e + 8) != 0xFFFFFFFF);
        const DWORD r10 = Rd(e + 0x10), r14 = Rd(e + 0x14);
        if (!r10 || (needEntry && !r14)) { released = true; continue; } // released by the budget (0x4789E0)
        const int a = CsResLoaded(r10, &budget), b = needEntry ? CsResLoaded(r14, &budget) : 1;
        if (a < 0 || b < 0) unknown = true;
        else if (a && b) done++;
        else reloading = true; // re-requested asynchronously (0x478900): +0x19 stays set while the load runs
    }
    f->csDone = (BYTE)(done > 255 ? 255 : done);
    f->csTotal = (BYTE)(total > 255 ? 255 : total);
    if (own < 0) { f->csState = CS_NOOWN; return; }
    f->csFile = Rd(arr + 0x1C * (DWORD)own);
    if (done < total) { f->csState = unknown ? CS_RESUNK : released ? CS_RELEASED : reloading ? CS_RELOADING : CS_LOADING; return; }
    const DWORD h = ResHandleObj(f->csFile);
    if (!h || Rb(h + 0x18) == 4 || !Rd(h + 0x24)) { f->csState = CS_NOHEADER; return; }
    f->csState = CS_READY;
}
// Why the start would read data that is not resident (NULL = resident). Short texts: they end up in "BLOCKED: ..." lines.
static const char* CsWhy(const GateFacts& f, char* buf, size_t cap) {
    switch (f.csState) {
    case CS_READY: return NULL;
    case CS_NOREQ: return "data not requested (+0xA0 = 0): send Request assets (11E), wait for 'cutscene data: resident'";
    case CS_EMPTY: return "preload list empty (no data file named): not checkable";
    case CS_BADPRE: return "preload object +0xA0 unreadable: not checkable";
    case CS_NOOWN: return "preload list lacks this cutscene's entry: not checkable";
    case CS_LOADING:
        _snprintf_s(buf, cap, _TRUNCATE, "data loading (%u/%u preload entries): wait for 'cutscene data: resident'", (unsigned)f.csDone, (unsigned)f.csTotal);
        return buf;
    case CS_RELOADING:
        _snprintf_s(buf, cap, _TRUNCATE, "data reloading after a preloader budget release (%u/%u loaded): wait for 'cutscene data: resident'",
                    (unsigned)f.csDone, (unsigned)f.csTotal);
        return buf;
    case CS_RESUNK:
        _snprintf_s(buf, cap, _TRUNCATE, "load state of a preload resource not decidable (%u/%u loaded): not checkable", (unsigned)f.csDone, (unsigned)f.csTotal);
        return buf;
    case CS_RELEASED:
        _snprintf_s(buf, cap, _TRUNCATE, "data released by the preloader budget (%u/%u): reloads near its zone; 11E does nothing while +0xA0 exists",
                    (unsigned)f.csDone, (unsigned)f.csTotal);
        return buf;
    case CS_NOHEADER:
        _snprintf_s(buf, cap, _TRUNCATE, "file 0x%08X header not resident: wait for 'cutscene data: resident'", f.csFile);
        return buf;
    case CS_UNVERIFIED: return "preloader / handle-table code differs from the known build: not checkable";
    }
    return "readiness unknown: not checkable";
}
static bool CsStartId(DWORD msg) { const DWORD id = msg & 0xFFFF; return id == 0x00 || id == 0x22; } // vt[7] 0x435D86: low16 only

static void GateFactsOf(DWORD t, GateFacts* f) {
    memset(f, 0, sizeof(*f));
    const DWORD vt = Rd(t), item = Rd(t + 0xE8);
    const int ty = GPTrigTypeFromVt(vt), cls = ClassOfVt(vt);
    CsFactsOf(t, cls, f);
    const DWORD h = item >= 0x10000 ? Rd(item + 0x144) : 0;
    f->noHandler = item && !h;                                                // 0x4215FE / 0x42175B / 0x42177C
    f->squadBad = GPIsMOType(ty) && ParentGateBad(t, ty);                     // 0x540070 result used unchecked / no parent (Zombie)
    f->sockSmall = ClassHasHandler(cls, g_hSocket) && item && h && HandlerSize(h) < kSocketHMin; // 0x438BCC
    f->player = ClassHasHandler(cls, g_hMO) && item && (item == Rd(kPlayerItem) || item == Rd(kDarwinItem));
    // ---- v9.5 fix begin ---- bodyless + disabled (gf bit0) + squad-bound without its squad: the MO receiver clears gf bit0 for every
    // id except 0x11D / 0x11E (0x42FCD3; case 0x21 0x42FD01 sets it again), and the engine's own wake vt[6] 0x42E970 (first gate gf
    // bit0, 0x42E973) then builds the body without the squad (VERIFIED in the memdump)
    f->wakeCrash = f->squadBad && item < 0x10000 && (Rd(t + 0x10C) & 1) != 0;
    f->crashVA = f->wakeCrash ? GPSpawnCrashVA(ty) : 0;
    // ---- v9.5 fix end ----
}
static bool GatedId(DWORD msg) { // ids with a crash gate below
    const DWORD id = msg & 0xFFFF;
    return (id >= 3 && id <= 12) || id == 0x76 || id == 0x77 || id == 0x75 || id == 0x116 || id == 0x21 || id == 0x79;
}
static const char* GateCheck(const GateFacts& f, DWORD msg) { // NULL = allowed
    const DWORD id = msg & 0xFFFF;
    if (((id >= 3 && id <= 12) || id == 0x76 || id == 0x77) && f.noHandler)
        return "body without a handler: [item+0x144] is dereferenced unchecked (0x4215FE / 0x42175B / 0x42177C)";
    if (id == 0x75 && f.squadBad) return "squad-bound class without its squad parent: 0x540070 result used unchecked";
    if (f.wakeCrash && id != 0x21 && id != 0x11D && id != 0x11E) { // ---- v9.5 fix ---- (callers copy the text before the next GateCheck)
        static char s_wake[200];
        if (f.crashVA)
            _snprintf_s(s_wake, sizeof(s_wake), _TRUNCATE, "squad-bound, no squad parent, disabled, no body: any message but 0x21/0x11D/0x11E clears gf bit0 "
                        "(0x42FCD3); the wake vt[6] 0x42E970 then builds it without its squad (crash 0x%08X)", f.crashVA);
        else
            _snprintf_s(s_wake, sizeof(s_wake), _TRUNCATE, "squad-bound, no squad parent, disabled, no body: any message but 0x21/0x11D/0x11E clears gf bit0 "
                        "(0x42FCD3); the wake vt[6] 0x42E970 then builds it without its squad (0x540070 unchecked)");
        return s_wake;
    }
    if (id == 0x116 && f.sockSmall) return "0x116 on a non-socket handler reads handler+0x5FC (0x438BCC)";
    if ((id == 0x21 || id == 0x79) && f.player) return "would delete the player body ([0x912AA4] / [0x9128DC])";
    if (CsStartId(msg) && f.csStarts && f.csState != CS_READY) { // callers copy the text before the next GateCheck
        static char s_cs[224];
        char w[160];
        _snprintf_s(s_cs, sizeof(s_cs), _TRUNCATE, "cutscene start would read missing data: %s", CsWhy(f, w, sizeof(w)));
        return s_cs;
    }
    return NULL;
}
// MO template (byte +0x144): 0x42FC3E walks the child list +0x8C for the first spawn controller 0x1F0000DE (array +0x13C)
// or 0x1F00009C (array +0x164); 0x42FC87 then sends the message to every clone {+0x14 count, +0x18 ptrs} via 0x41E940.
enum { OS_MAXCLONE = 256 };
static int CloneArray(DWORD t, DWORD* arr, int* total) { // clones to check (capped), *arr = pointer array
    *arr = 0; *total = 0;
    if (!Rb(t + 0x144) || !ClassHasHandler(ClassOfVt(Rd(t)), g_hMO)) return 0;
    DWORD base = 0;
    int guard = 0;
    for (DWORD node = Rd(t + 0x8C); node && guard < 256; node = Rd(node + 4), guard++) {
        const DWORD c = Rd(node + 8);
        if (!c) continue;
        const DWORD sub = Rd(c + 0x104);
        if (sub == 0x1F0000DE) { base = c + 0x13C; break; }
        if (sub == 0x1F00009C) { base = c + 0x164; break; }
    }
    if (!base) return 0;
    const int n = (int)Rd(base + 0x14);
    *arr = Rd(base + 0x18);
    if (n <= 0 || !*arr) return 0;
    *total = n;
    return n > OS_MAXCLONE ? OS_MAXCLONE : n;
}
// ---- engine-abort latch (main thread) ----
// An exception caught while engine code runs leaves that code cut off mid-way (locks, counters, half-built objects): the
// latch then refuses every further engine send / object action of this file (GPObjSendNow, RunCore, the experimental
// job) until the level reloads (GPObjAbortEpoch, every frame: map hash change or a loading / front-end flow).
// g_chkDepth > 0 marks GPigMAN's own read-only gate checks: a fault there ran no engine code and does not latch.
static bool g_abortOn = false;
static DWORD g_abortMap = 0;
static char g_abortWhat[160];
static int g_chkDepth = 0;
void GPObjAbortNote(const char* what) {
    if (GetCurrentThreadId() != g_mainTid) return;
    if (!g_abortOn) GPLogNow("engine sends and object actions refused until a level reload: %s", what);
    g_abortOn = true;
    g_abortMap = Rd(kMapHash);
    strncpy_s(g_abortWhat, sizeof(g_abortWhat), what, _TRUNCATE);
}
void GPObjAbortEpoch(int flow) {
    if (!g_abortOn || GetCurrentThreadId() != g_mainTid) return;
    const bool loadFlow = flow == 1 || flow == 2 || flow == 0xA || flow == 0x10 || flow == 0x11 || flow == 0x16;
    if (!loadFlow && Rd(kMapHash) == g_abortMap) return;
    g_abortOn = false;
    GPLogNow("engine sends and object actions allowed again (level reload seen: flow %d, map 0x%08X)", flow, Rd(kMapHash));
}
static const char* AbortWhy(char* buf, size_t cap) { // NULL = no abort latched
    if (!g_abortOn) return NULL;
    _snprintf_s(buf, cap, _TRUNCATE, "an engine call was aborted on this level (%s): reload the level", g_abortWhat);
    return buf;
}

// The target itself, then every live clone the MO handler re-sends to. buf receives the clone wording.
static const char* LiveGateAllBody(DWORD t, DWORD msg, char* buf, size_t cap) {
    GateFacts f;
    GateFactsOf(t, &f);
    const char* g = GateCheck(f, msg);
    if (g) { strncpy_s(buf, cap, g, _TRUNCATE); return buf; } // v9.5 fix: GateCheck may answer from its own static buffer
    DWORD arr;
    int total;
    const int n = CloneArray(t, &arr, &total);
    if (total > OS_MAXCLONE && GatedId(msg)) { _snprintf_s(buf, cap, _TRUNCATE, "template with %d clones (> %d): clones not checked", total, (int)OS_MAXCLONE); return buf; }
    for (int i = 0; i < n; i++) {
        const DWORD c = Rd(arr + 4 * (DWORD)i);
        if (c < 0x10000 || c == t || ((Rd(c + 0x110) >> 1) & 1)) continue; // 0x42FC93 skips self; SendMessage drops dead ones
        GateFactsOf(c, &f);
        if ((g = GateCheck(f, msg)) != NULL) {
            _snprintf_s(buf, cap, _TRUNCATE, "template clone #%u: %s", (unsigned)Rw(c + 0x134), g);
            return buf;
        }
    }
    return NULL;
}
static const char* LiveGateAll(DWORD t, DWORD msg, char* buf, size_t cap) { // read-only: an exception inside skips the decrement
    g_chkDepth++;                                                              // (the SEH handlers read and reset it)
    const char* g = LiveGateAllBody(t, msg, buf, cap);
    g_chkDepth--;
    return g;
}
// Fire output 0x46FC90 / Broadcast 0x46D6D0: vt[7] on every link L0..L6 ([t+0x6C+4k], 0x420C80), dead bit only.
static const char* LinksGate(DWORD t, DWORD msg, char* buf, size_t cap) {
    for (int k = 0; k < 7; k++) {
        const DWORD lt = Rd(t + 0x6C + 4 * (DWORD)k);
        if (lt < 0x10000 || (lt & 3) || ((Rd(lt + 0x110) >> 1) & 1)) continue;
        char b2[160];
        const char* g = LiveGateAll(lt, msg, b2, sizeof(b2));
        if (g) {
            _snprintf_s(buf, cap, _TRUNCATE, "L%d %s#%u: %s", k, GPTrigTypeName(GPTrigTypeFromVt(Rd(lt))), (unsigned)Rw(lt + 0x134), g);
            return buf;
        }
    }
    return NULL;
}

static void Cat(char* buf, size_t cap, size_t* n, const char* fmt, ...);
static void TagsText(GPTags t, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    for (int b = 0; b < GPTB_COUNT && n + 1 < cap; b++) {
        if (!(t & GPT(b))) continue;
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s", n ? " " : "", kGPTagName[b]);
        if (w < 0) break;
        n += (size_t)w;
    }
}
static void TagLines(GPTags t, const ImVec4& col) { // tooltip: "tag: plain words" (gpig_tags.h kGPTagDesc)
    for (int b = 0; b < GPTB_COUNT; b++) if (t & GPT(b)) ImGui::TextColored(col, "  %s: %s", kGPTagName[b], kGPTagDesc[b]);
}

// ============================================================================================
// Script analysis (catalog.py analyse_blob / msg_dispatch, ported). Caller holds an SEH frame.
// ============================================================================================
enum { OS_MAXP = 64, OS_MAXCASE = 40, OS_MAXLINES = 16384, OS_MAXSEND = 8 };
struct OLine { BYTE op, b1, b2, b3; int d4, d8, dc; };
static void ReadLine(DWORD lines, int i, OLine* l) {
    const DWORD a = lines + 16u * (DWORD)i;
    l->op = Rb(a); l->b1 = Rb(a + 1); l->b2 = Rb(a + 2); l->b3 = Rb(a + 3);
    l->d4 = (int)Rd(a + 4); l->d8 = (int)Rd(a + 8); l->dc = (int)Rd(a + 12);
}
struct OProc {
    char name[13]; WORD start, end; BYTE excl, f0F, args[3]; bool removed; int entryK;
    unsigned long long callK, startK; GPTags direct; bool dWait, dLoop, dBack, dAtomic;
    int nSend; DWORD sMsg[OS_MAXSEND]; BYTE sSlot[OS_MAXSEND];
    GPTags tags; bool yields, loops, backj, atomic, threads, selfSleep; char sends[112];
};
struct OCase { DWORD msg; bool any, relays; GPTags tags; char text[200]; };
struct AnCtx { int cls; int ltype[7]; WORD lidx[7]; }; // ltype -1 = no link
struct OAnal {
    DWORD key[7]; bool valid;
    int nProcs, nProcsAll, nLines, nGlob, nVars, onmsg; BYTE entry[32]; bool truncated;
    OProc p[OS_MAXP]; OCase c[OS_MAXCASE]; int nCases; bool relayAny;
};

static GPTags TargetTags(const AnCtx* x, int slot) { // SEND slot: 0 = self, k = link k-1
    if (slot <= 0 || slot > 7) return 0;
    const int ty = x->ltype[slot - 1];
    return (ty >= 0 && ty < 174) ? kGPOCTargetTags[ty] : 0;
}
static void SlotName(const AnCtx* x, int slot, char* buf, size_t cap) {
    if (slot == 0) { strcpy_s(buf, cap, "self"); return; }
    if (slot < 0 || slot > 7 || x->ltype[slot - 1] < 0) { _snprintf_s(buf, cap, _TRUNCATE, "L%d (none)", slot - 1); return; }
    _snprintf_s(buf, cap, _TRUNCATE, "L%d %s#%u", slot - 1, GPTrigTypeName(x->ltype[slot - 1]), (unsigned)x->lidx[slot - 1]);
}
static unsigned long long Closure(const OAnal* A, int k, bool withStart) {
    unsigned long long seen = 1ull << k, fr = seen;
    while (fr) {
        unsigned long long nx = 0;
        for (int i = 0; i < A->nProcs; i++)
            if ((fr >> i) & 1) nx |= A->p[i].callK | (withStart ? A->p[i].startK : 0);
        nx &= ~seen;
        seen |= nx;
        fr = nx;
    }
    return seen;
}
static void AddSend(OProc* P, DWORD msg, int slot) {
    if (P->nSend >= OS_MAXSEND) return;
    P->sMsg[P->nSend] = msg; P->sSlot[P->nSend] = (BYTE)(slot < 0 || slot > 7 ? 7 : slot); P->nSend++;
}

static OCase* CaseFor(OAnal* A, bool any, DWORD msg) {
    for (int i = 0; i < A->nCases; i++) if (A->c[i].any == any && (any || A->c[i].msg == msg)) return &A->c[i];
    if (A->nCases >= OS_MAXCASE) return NULL;
    OCase* c = &A->c[A->nCases++];
    memset(c, 0, sizeof(*c));
    c->any = any; c->msg = any ? 0 : msg;
    return c;
}
static void CaseAdd(OCase* c, const char* s, GPTags tags, bool relay) {
    if (!c) return;
    const size_t n = strlen(c->text);
    if (!strstr(c->text, s) && n + 4 < sizeof(c->text))
        _snprintf_s(c->text + n, sizeof(c->text) - n, _TRUNCATE, "%s%s", n ? "; " : "", s);
    c->tags |= tags;
    c->relays |= relay;
}
static bool MvHas(const BYTE* mv, int v) { return (mv[(v & 0xFF) >> 3] >> (v & 7)) & 1; }
static void MvSet(BYTE* mv, int v) { mv[(v & 0xFF) >> 3] |= (BYTE)(1 << (v & 7)); }

// onmessage dispatch: msg const -> actions; follows CALL(arg = msg var) into callees (catalog.py _disp)
static void Disp(OAnal* A, const AnCtx* x, DWORD lines, int p, const BYTE* mvIn, bool hasCtx, DWORD ctx, int depth) {
    BYTE mv[32];
    memcpy(mv, mvIn, sizeof(mv));
    struct Blk { bool has; DWORD v; int end; } st[48];
    int ns = 0, sw[16], nsw = 0;
    const OProc& P = A->p[p];
    for (int i = P.start; i < P.end; i++) {
        int w = 0;
        for (int k = 0; k < ns; k++) if (st[k].end > i) st[w++] = st[k];
        ns = w;
        w = 0;
        for (int k = 0; k < nsw; k++) if (sw[k] > i) sw[w++] = sw[k];
        nsw = w;
        OLine l;
        ReadLine(lines, i, &l);
        bool haveCur = false;
        DWORD cur = 0;
        for (int k = ns - 1; k >= 0; k--) if (st[k].has) { haveCur = true; cur = st[k].v; break; }
        if (l.op == 0x0B && l.b2 == 0 && l.d4 == 0 && MvHas(mv, l.b1)) MvSet(mv, l.d8 & 0xFF);
        if (l.op == 0x02 || l.op == 0x06) {
            if (ns < 48) { st[ns].has = MvHas(mv, l.b1) && (l.b2 & 0xF7) == 1 && l.b3; st[ns].v = (DWORD)l.d4; st[ns].end = i + l.d8; ns++; }
            continue;
        }
        if (l.op == 0x1E && MvHas(mv, l.b1)) { if (nsw < 16) sw[nsw++] = 1 << 30; continue; }
        if (l.op == 0x20 && nsw) { nsw--; continue; }
        if (l.op == 0x1D && nsw) { if (ns < 48) { st[ns].has = true; st[ns].v = (DWORD)l.d4; st[ns].end = i + l.d8; ns++; } continue; }
        const bool any = !haveCur && !hasCtx;
        const DWORD m = haveCur ? cur : ctx;
        if (l.op == 0x19 && l.b1 < A->nProcs && depth < 4) {
            const OProc& cal = A->p[l.b1];
            const int vals[3] = {l.d4, l.d8, l.dc};
            int k = -1;
            for (int j = 0; j < 3 && k < 0; j++)
                if (!((l.b3 >> j) & 1) && MvHas(mv, vals[j] & 0xFF) && cal.args[j]) k = j;
            if (k >= 0) {
                BYTE mv2[32];
                memset(mv2, 0, sizeof(mv2));
                MvSet(mv2, cal.args[k]);
                MvSet(mv2, 7);
                Disp(A, x, lines, l.b1, mv2, !any, m, depth + 1);
                continue;
            }
        }
        char tb[96];
        if ((l.op == 0x19 || l.op == 0x1A) && l.b1 < A->nProcs) {
            _snprintf_s(tb, sizeof(tb), _TRUNCATE, "%s %s", l.op == 0x19 ? "CALL" : "START", A->p[l.b1].name);
            CaseAdd(CaseFor(A, any, m), tb, A->p[l.b1].tags, true);
        } else if (l.op == 0x43 || l.op == 0x40 || l.op == 0x41) {
            const DWORD msg = l.op == 0x43 ? (DWORD)l.d4 : l.op == 0x40 ? 0x41080022u : 0x41080021u;
            char sn[48];
            SlotName(x, l.d8, sn, sizeof(sn));
            _snprintf_s(tb, sizeof(tb), _TRUNCATE, "SEND 0x%08X>%s", msg, sn);
            CaseAdd(CaseFor(A, any, m), tb, GPT_LINKS | TargetTags(x, l.d8), true);
        } else if (l.op >= 0x34) {
            _snprintf_s(tb, sizeof(tb), _TRUNCATE, "OP %s", Str(kGPOCOps[l.op].name));
            CaseAdd(CaseFor(A, any, m), tb, kGPOCOps[l.op].tags, false);
        } else if (l.op == 0x22 || l.op == 0x23 || l.op == 0x0F) {
            CaseAdd(CaseFor(A, any, m), "WAIT", GPT_YIELDS, false);
        }
    }
}

static void Analyse(OAnal* A, const AnCtx* x, DWORD procs, DWORD lines, DWORD entryPtr, int nP, int nL, int nG, int nV) {
    memset(A, 0, sizeof(*A));
    A->nProcsAll = nP;
    if (nP > OS_MAXP) { nP = OS_MAXP; A->truncated = true; }
    if (nL > OS_MAXLINES) { nL = OS_MAXLINES; A->truncated = true; }
    A->nProcs = nP; A->nLines = nL; A->nGlob = nG; A->nVars = nV; A->onmsg = -1;
    for (int k = 0; k < 32; k++) A->entry[k] = Rb(entryPtr + (DWORD)k);
    for (int p = 0; p < nP; p++) {
        OProc& P = A->p[p];
        const DWORD pe = procs + 0x14u * (DWORD)p;
        P.start = Rw(pe);
        for (int k = 0; k < 12; k++) { const BYTE c = Rb(pe + 2 + (DWORD)k); P.name[k] = (c >= 0x20 && c < 0x7F) ? (char)c : 0; if (!c) break; }
        P.excl = Rb(pe + 0xE); P.f0F = Rb(pe + 0xF);
        for (int k = 0; k < 3; k++) P.args[k] = Rb(pe + 0x11 + (DWORD)k);
        P.removed = P.start >= nL || P.excl == 0xFF; // RMV stubs: stale start line
        P.entryK = -1;
        for (int k = 0; k < 32; k++) if (A->entry[k] == p) { P.entryK = k; break; }
    }
    for (int p = 0; p < nP; p++) {
        OProc& P = A->p[p];
        if (P.removed) { P.end = P.start; continue; }
        int end = nL;
        for (int q = 0; q < nP; q++) if (!A->p[q].removed && A->p[q].start > P.start && A->p[q].start < end) end = A->p[q].start;
        P.end = (WORD)end;
        for (int i = P.start; i < end; i++) {
            OLine l;
            ReadLine(lines, i, &l);
            const GPOCOp& o = kGPOCOps[l.op];
            P.direct |= o.tags;
            if (l.op == 0x19 && l.b1 < nP) P.callK |= 1ull << l.b1;
            if (l.op == 0x1A && l.b1 < nP) P.startK |= 1ull << l.b1;
            if (l.op == 0x43) AddSend(&P, (DWORD)l.d4, l.d8);
            if (l.op == 0x40) AddSend(&P, 0x41080022u, l.d8);
            if (l.op == 0x41) AddSend(&P, 0x41080021u, l.d8);
            if (o.flags & GPOP_WAIT) P.dWait = true;
            if (o.flags & GPOP_LOOP) P.dLoop = true;
            if ((o.flags & GPOP_BACKJ_ALWAYS) || ((o.flags & GPOP_BACKJ_D4) && l.d4 <= i) || ((o.flags & GPOP_BACKJ_D8) && l.d8 <= 0))
                P.dBack = P.dLoop = true;
            if (o.flags & GPOP_ATOMIC) P.dAtomic = true;
        }
    }
    for (int p = 0; p < nP; p++) {
        OProc& P = A->p[p];
        const unsigned long long full = Closure(A, p, true), same = Closure(A, p, false);
        size_t sn = 0;
        for (int q = 0; q < nP; q++) {
            if (!((full >> q) & 1)) continue;
            const OProc& Q = A->p[q];
            P.tags |= Q.direct;
            for (int k = 0; k < Q.nSend; k++) {
                P.tags |= GPT_LINKS | TargetTags(x, Q.sSlot[k]);
                if (sn + 24 < sizeof(P.sends)) {
                    char nm[48];
                    SlotName(x, Q.sSlot[k], nm, sizeof(nm));
                    const int w = _snprintf_s(P.sends + sn, sizeof(P.sends) - sn, _TRUNCATE, "%s%X>%s", sn ? " " : "", Q.sMsg[k] & 0xFFFF, nm);
                    if (w > 0) sn += (size_t)w;
                }
            }
            if ((same >> q) & 1) {
                P.yields |= Q.dWait; P.loops |= Q.dLoop; P.backj |= Q.dBack; P.atomic |= Q.dAtomic;
                for (int k = 0; k < Q.nSend; k++) if (Q.sSlot[k] == 0 && RowCanSleep(x->cls, Q.sMsg[k])) P.selfSleep = true;
            }
        }
        P.threads = (full & ~same) != 0;
        if (P.yields) P.tags |= GPT_YIELDS;
        if (P.loops) P.tags |= GPT_LOOPS;
        if (P.threads) P.tags |= GPT_THREADS;
    }
    if (A->entry[5] < nP) A->onmsg = A->entry[5]; // entry 0x104 onmessage
    if (A->onmsg >= 0 && !A->p[A->onmsg].removed) {
        BYTE mv[32];
        memset(mv, 0, sizeof(mv));
        MvSet(mv, 7);
        Disp(A, x, lines, A->onmsg, mv, false, 0, 0);
    }
    for (int i = 0; i < A->nCases; i++) if (A->c[i].any && A->c[i].relays) A->relayAny = true;
    A->valid = true;
}

// ============================================================================================
// Snapshot (overlay frame)
// ============================================================================================
enum { OS_MAXMEM = 16 };
struct OLink {
    DWORD t, vt; int type; WORD idx; DWORD st, gf, item, fam, sub; bool body, mo, enemy; BYTE b695; int stored;
    int nMem, nMemMO; DWORD mem[OS_MAXMEM]; WORD memIdx[OS_MAXMEM]; int memType[OS_MAXMEM]; bool memBody[OS_MAXMEM];
};
struct OLive { int n, slot; WORD pc; int wait; float secs; bool thPaused, procPaused; };
// ---- v9.5 object begin ----
// F9 area summary: the awake descendants of the slot-7 parent TR_Distance (what its disable shuts down) by class. F8 body facts:
// what the engine's own body release 0x422090 would do for this trigger (RemoveBody 0x45B160 skips all of it).
enum { OS_AREA_TYPES = 10, OS_AREA_NODES = 1024, OS_AREA_DEPTH = 8, OS_ATT_MAX = 64 };
struct OArea { bool ok, trunc; int nAwake, nTypes, nOther; int type[OS_AREA_TYPES], cnt[OS_AREA_TYPES]; };
struct OBodyFacts { bool ok, tfHandle; int attached, awakeKids; };
// ---- v9.5 object end ----
struct OSnap {
    bool ok; char why[96]; int flow;
    GPObjRef ref; int type, cls; bool clsOk;
    DWORD fam, st, gf, tf, last; BYTE b137, b144; DWORD d[16]; DWORD lp[8]; int li[8]; DWORD parent;
    float pos[3]; float dist; bool inRange; float rd2, rr; bool chainAwake; WORD sleeperIdx; int sleeperType;
    DWORD item, itemVt; bool body; WORD itemFlags; DWORD h, hVt, hSize; char hName[48]; bool isBS, isEnemy, playerBody;
    DWORD visual, k124, k128, v120; bool container; // v120 = visual entry t+0x120
    int keySlot; DWORD key; bool keyValid; int stored;
    DWORD bs494, bs420, bs4A0, cue[10], loopType[4], loopMsg[4];
    DWORD s; bool scriptLive, hasScriptFlag, blobOk; DWORD blob; int gsIdx;
    int nThreads; OLive live[OS_MAXP]; bool onmsgBusy; int onmsgSlot;
    OLink links[8], par;
    bool blobAsked;
    bool progClass, progLinks;    // Level logic tier of this trigger / of a live link (v9.3b) for the two-click 'progression' tag
    DWORD fc; bool placed;        // v1.4: t+0xFC; placed = +0xFC == type and not runtime-created (state 0x80000)
    DWORD ctrl, cVt, cMode; bool dying; // v1.4: enemy controller (h+0x510, back pointer checked), its mode, Death task
    DWORD squadNeed; bool squadOk;
    GateFacts gSelf, gClones; int nClones; bool clonesUnchecked, gatesErr; // hard-gate facts: target + OR over its template clones
    bool counter; // class chain has TR_Counter vt[7] 0x440EA0
    DWORD bcMsg; char fireGate[200], bcGate[200]; // link gates for Fire output (d15) / Broadcast (raw id field); "" = ok
    // ---- v9.5 object begin ----
    OArea area; OBodyFacts bf; DWORD vt8;          // F9 area summary (parent TR_Distance), F8 body-release facts, class vt[8]
    // ---- v9.5 object end ----
};
static OSnap g_os;  // main thread only (overlay frame)
static DWORD g_raw = 0x41080004; // Messages raw id field (also the Broadcast id)
static DWORD RawMsg() { return g_raw <= 0xFFFF ? (kMsg | g_raw) : g_raw; }
static OAnal g_oa;  // script analysis, cached by key
static int g_osFrame = -1;
static DWORD g_osSerial = 0xFFFFFFFF;

// asleep script: the blob is only reachable through 0x60D05B (engine call -> TICK); the UI asks, GPObjTick answers
static GPObjRef g_blobWant, g_blobRef;
static DWORD g_blobPtr = 0;
static bool g_blobDone = false;

static bool RefEq(const GPObjRef& a, const GPObjRef& b) {
    return a.t == b.t && a.tVt == b.tVt && a.sub == b.sub && a.map == b.map && a.idx == b.idx;
}

static void ReadLink(OLink* L, DWORD lt) { // caller holds an SEH frame
    memset(L, 0, sizeof(*L));
    L->type = -1;
    if (lt < 0x10000 || (lt & 3)) return;
    const int ty = GPTrigTypeFromVt(Rd(lt));
    if (ty < 0) return;
    L->t = lt; L->vt = Rd(lt); L->type = ty; L->idx = Rw(lt + 0x134);
    L->st = Rd(lt + 0x110); L->gf = Rd(lt + 0x10C); L->fam = Rd(lt + 0x100); L->sub = Rd(lt + 0x104);
    L->item = Rd(lt + 0xE8);
    L->body = L->item >= 0x10000 && Rd(L->item + 0x14C) == lt && !(Rw(L->item + 0x10) & 0x10);
    L->mo = GPIsMOType(ty);
    L->stored = L->mo ? ObjStateRead(Rd(lt + 0x18)) : -1;
    if (L->body) {
        const DWORD h = Rd(L->item + 0x144);
        if (h && CIKindOf(CIOfVt(Rd(h)), kCI_Enemy)) { L->enemy = true; L->b695 = Rb(h + 0x695); }
    }
    if (L->fam == 0x1E00000E) { // AI_Squad*: members on the child list +0x8C (node {prev, next +4, trig +8})
        int n = 0, guard = 0;
        for (DWORD node = Rd(lt + 0x8C); node && n < OS_MAXMEM && guard < 256; node = Rd(node + 4), guard++) {
            const DWORD m = Rd(node + 8);
            if (!m) continue;
            const int mt = GPTrigTypeFromVt(Rd(m));
            L->mem[n] = m; L->memType[n] = mt; L->memIdx[n] = Rw(m + 0x134);
            const DWORD mi = Rd(m + 0xE8);
            L->memBody[n] = mi >= 0x10000 && Rd(mi + 0x14C) == m;
            if (GPIsMOType(mt)) L->nMemMO++;
            n++;
        }
        L->nMem = n;
    }
}

// hard-gate facts (same GateFactsOf / LinksGate as the TICK): the target, its template clones, the links for Fire /
// Broadcast. Own SEH frame: a bad link or clone pointer marks the gates unknown instead of blanking the panel.
static void GatherGatesSEH(OSnap* o, DWORD t) {
    __try {
        GateFactsOf(t, &o->gSelf);
        DWORD arr;
        const int n = CloneArray(t, &arr, &o->nClones);
        o->clonesUnchecked = o->nClones > OS_MAXCLONE;
        for (int i = 0; i < n; i++) {
            const DWORD c = Rd(arr + 4 * (DWORD)i);
            if (c < 0x10000 || c == t || ((Rd(c + 0x110) >> 1) & 1)) continue;
            GateFacts f;
            GateFactsOf(c, &f);
            o->gClones.noHandler |= f.noHandler; o->gClones.squadBad |= f.squadBad;
            o->gClones.sockSmall |= f.sockSmall; o->gClones.player |= f.player;
            if (f.wakeCrash && !o->gClones.wakeCrash) { o->gClones.wakeCrash = true; o->gClones.crashVA = f.crashVA; } // v9.5 fix
        }
        if (o->d[15] != kMsg && LinksGate(t, o->d[15], o->fireGate, sizeof(o->fireGate)) == NULL) o->fireGate[0] = 0;
        o->bcMsg = RawMsg();
        if (LinksGate(t, o->bcMsg, o->bcGate, sizeof(o->bcGate)) == NULL) o->bcGate[0] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        o->gatesErr = true;
        strcpy_s(o->fireGate, sizeof(o->fireGate), "gate facts unreadable (exception)");
        strcpy_s(o->bcGate, sizeof(o->bcGate), "gate facts unreadable (exception)");
        o->bcMsg = RawMsg();
    }
}

// ---- v9.5 object begin ----
static bool IsDistanceType(int ty) { return ty >= 0 && strcmp(GPTrigTypeName(ty), "TR_Distance") == 0; } // the level's area-group class
// Awake descendants of root through the child lists (+0x8C, node {+4 next, +8 trigger}); only awake children are entered: the
// engine's release 0x422090 shuts down awake children only (VERIFIED, 0x42219A test [child+0x110],1). Caller holds an SEH frame.
static void AreaWalk(OArea* A, DWORD root) {
    DWORD stack[OS_AREA_DEPTH];
    int sp = 0, guard = 0;
    DWORD node = Rd(root + 0x8C);
    for (;;) {
        while (node >= 0x10000 && !(node & 3) && guard < OS_AREA_NODES) {
            guard++;
            const DWORD m = Rd(node + 8), nxt = Rd(node + 4);
            if (m >= 0x10000 && !(m & 3) && (Rd(m + 0x110) & 1)) {
                const int ty = GPTrigTypeFromVt(Rd(m));
                if (ty >= 0) {
                    A->nAwake++;
                    int k = 0;
                    while (k < A->nTypes && A->type[k] != ty) k++;
                    if (k < A->nTypes) A->cnt[k]++;
                    else if (A->nTypes < OS_AREA_TYPES) { A->type[A->nTypes] = ty; A->cnt[A->nTypes] = 1; A->nTypes++; }
                    else A->nOther++;
                    const DWORD kids = Rd(m + 0x8C);
                    if (kids && sp < OS_AREA_DEPTH) { stack[sp++] = nxt; node = kids; continue; }
                    if (kids) A->trunc = true; // nested deeper than OS_AREA_DEPTH: not entered
                }
            }
            node = nxt;
        }
        if (!sp || guard >= OS_AREA_NODES) break;
        node = stack[--sp];
    }
    if (guard >= OS_AREA_NODES) A->trunc = true;
}
// F8 facts: the three things the engine's body release 0x422090 does besides the item flag. tf bit25 -> handle t+0x9C released
// through [0x8FC8BC] (0x4220A2); attached items on the body (item+0x168 list, {+4 next, +8 item}) detached (0x422123); awake
// child triggers shut down (0x422181). Own SEH frame: a bad pointer marks the facts unknown.
static void GatherAreaSEH(OSnap* o, DWORD t) {
    memset(&o->area, 0, sizeof(o->area));
    memset(&o->bf, 0, sizeof(o->bf));
    __try {
        o->vt8 = Rd(Rd(t) + 0x20);
        if (o->par.type >= 0 && IsDistanceType(o->par.type)) { AreaWalk(&o->area, o->par.t); o->area.ok = true; }
        o->bf.tfHandle = (o->tf & 0x2000000) != 0;
        if (o->item >= 0x10000) {
            int guard = 0;
            for (DWORD n = Rd(o->item + 0x168); n >= 0x10000 && !(n & 3) && guard < OS_ATT_MAX; n = Rd(n + 4), guard++) o->bf.attached++;
        }
        int guard = 0;
        for (DWORD n = Rd(t + 0x8C); n >= 0x10000 && !(n & 3) && guard < OS_AREA_NODES; n = Rd(n + 4), guard++) {
            const DWORD m = Rd(n + 8);
            if (m >= 0x10000 && !(m & 3) && (Rd(m + 0x110) & 1)) o->bf.awakeKids++;
        }
        o->bf.ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        o->area.ok = false;
        o->bf.ok = false;
    }
}
// ---- v9.5 object end ----

static void Gather(OSnap* o, const GPLock* lk) { // caller holds an SEH frame
    const DWORD t = lk->t;
    o->ref.t = t; o->ref.tVt = lk->tVt; o->ref.sub = lk->sub; o->ref.map = lk->map; o->ref.idx = lk->idx;
    if (!GPLiveListContains(t)) { strcpy_s(o->why, sizeof(o->why), "focused trigger is no longer in the live list"); return; }
    if (Rd(t) != lk->tVt || Rd(t + 0x104) != lk->sub || Rw(t + 0x134) != lk->idx) { strcpy_s(o->why, sizeof(o->why), "focused trigger changed"); return; }
    o->type = GPTrigTypeFromVt(lk->tVt);
    o->cls = ClassOfVt(lk->tVt);
    o->clsOk = o->cls >= 0 && g_cOk[o->cls];
    o->fam = Rd(t + 0x100); o->st = Rd(t + 0x110); o->gf = Rd(t + 0x10C); o->tf = Rd(t + 0x108); o->last = Rd(t + 0x118);
    o->b137 = Rb(t + 0x137); o->b144 = Rb(t + 0x144);
    for (int k = 0; k < 16; k++) o->d[k] = Rd(t + 0x0C + 4 * k);
    for (int k = 0; k < 8; k++) { o->li[k] = (int)Rd(t + 0x4C + 4 * k); o->lp[k] = Rd(t + 0x6C + 4 * k); }
    o->parent = Rd(t + 0x94);
    o->visual = Rd(t + 0x11C); o->k124 = Rd(t + 0x124); o->k128 = Rd(t + 0x128); o->v120 = Rd(t + 0x120);
    o->container = o->visual == kVisContainer;
    // in range: first test of 0x4219F0 (dist^2 from t+0xA4 to [0x91256C] vs t+0xF4), readout only
    const float dx = Rf(t + 0xA4) - Rf(kRangeOrigin), dy = Rf(t + 0xA8) - Rf(kRangeOrigin + 4), dz = Rf(t + 0xAC) - Rf(kRangeOrigin + 8);
    o->rd2 = dx * dx + dy * dy + dz * dz;
    o->rr = Rf(t + 0xF4);
    o->inRange = o->rd2 <= o->rr;
    o->chainAwake = true;
    o->sleeperType = -1;
    DWORD pc = o->parent;
    for (int i = 0; pc && i < 16; i++, pc = Rd(pc + 0x94)) {
        if (!(Rd(pc + 0x110) & 1)) { o->chainAwake = false; o->sleeperIdx = Rw(pc + 0x134); o->sleeperType = GPTrigTypeFromVt(Rd(pc)); break; }
    }
    // body + visual handler
    o->item = Rd(t + 0xE8);
    const DWORD it = o->item;
    o->body = it >= 0x10000 && Rd(it + 0x14C) == t;
    const float* pp = (const float*)(o->body ? it + 0xE8 : t + 0xA4);
    o->pos[0] = pp[0]; o->pos[1] = pp[1]; o->pos[2] = pp[2];
    const DWORD pl = Rd(kPlayerItem);
    if (pl) { const float ex = o->pos[0] - Rf(pl + 0xE8), ey = o->pos[1] - Rf(pl + 0xEC), ez = o->pos[2] - Rf(pl + 0xF0); o->dist = sqrtf(ex * ex + ey * ey + ez * ez); }
    if (it >= 0x10000) {
        o->itemVt = Rd(it);
        o->itemFlags = Rw(it + 0x10);
        o->playerBody = it == Rd(kPlayerItem) || it == Rd(kDarwinItem);
        const DWORD h = Rd(it + 0x144);
        o->h = h;
        if (h && Rd(h + 4) == it) {
            o->hVt = Rd(h);
            const DWORD ci = CIOfVt(o->hVt);
            CIName(ci, o->hName, sizeof(o->hName));
            o->hSize = ci ? Rd(ci + 8) : 0;
            o->isBS = CIKindOf(ci, kCI_BaseScript);
            o->isEnemy = CIKindOf(ci, kCI_Enemy);
            if (o->isBS) { // BaseScript readouts (0x421542 waits / loops; cue table h+0x4AC; h+0x494 bit0; hit flags h+0x420)
                o->bs494 = Rd(h + 0x494); o->bs420 = Rd(h + 0x420); o->bs4A0 = Rd(h + 0x4A0);
                for (int n = 0; n < 10; n++) o->cue[n] = Rd(h + 0x4AC + 4 * n);
                for (int k = 0; k < 4; k++) { o->loopType[k] = Rd(h + 0x4E0 + 0x1C * k); o->loopMsg[k] = Rd(h + 0x4E4 + 0x1C * k); }
            }
        }
    }
    // persistence key: the class's labelled KEY slot (OB/counter d1, MO d3)
    o->keySlot = -1;
    for (int k = 0; k < 16 && o->keySlot < 0; k++) { const GPOCSlotLabel* l = SlotLabel(o->cls, o->type, k); if (l && l->kind == GPSK_KEY) o->keySlot = k; }
    if (o->keySlot >= 0) { o->key = o->d[o->keySlot]; o->keyValid = KeyValid(o->key); o->stored = ObjStateRead(o->key); }
    // links (L0..L6 + L7 = parent slot in the data)
    AnCtx x;
    x.cls = o->cls;
    for (int k = 0; k < 8; k++) {
        ReadLink(&o->links[k], o->lp[k]);
        if (k < 7) { x.ltype[k] = o->links[k].type; x.lidx[k] = o->links[k].idx; }
    }
    ReadLink(&o->par, o->parent);
    o->squadNeed = GPIsMOType(o->type) ? SquadNeedOf(o->type) : 0;
    o->squadOk = o->squadNeed ? SquadOk(t, o->squadNeed) : true;
    o->counter = ClassHasHandler(o->cls, g_hCounter);
    GatherGatesSEH(o, t);
    GatherAreaSEH(o, t); // v9.5 object: area summary + body-release facts
    // two-click 'progression' tag. v9.3b review fix: from the data-driven Level logic tier (GATE / STEP / PHYS / PUZZLE,
    // gpig_levellogic.cpp) of this trigger and of its live links; the hand-made class list (gen_objcat.py PROG_CLASSES,
    // GPOCC_PROGRESSION / target-tag 'progression') is gone (gen ver 4). No table for this map (non-campaign) = no tag.
    o->progClass = GPLevelLogicProgression(t);
    for (int k = 0; k < 7; k++) {
        const OLink& L = o->links[k];
        if (L.t && L.type >= 0 && GPLevelLogicProgression(L.t)) o->progLinks = true;
    }
    // v1.4 experimental actions: placed / controller / dying (plain reads)
    o->fc = Rd(t + 0xFC);
    o->placed = o->fc == (DWORD)o->type && !(o->st & 0x80000);
    if (o->body && o->isEnemy && o->h) {
        const DWORD c = Rd(o->h + 0x510);
        if (c && Rd(c + 0x18) == o->h) { o->ctrl = c; o->cVt = Rd(c); const DWORD m = Rd(c + 0x1C); o->cMode = m ? Rd(m + 8) : 0xFFFFFFFF; }
        const DWORD tasks = Rd(o->h + 0x4EC), di = Rd(kIdxDeathTask);
        o->dying = tasks && di < 256 && Rd(tasks + 4 * di) != 0;
    }
    // gamescript: live object [t+0x98] (exists only while awake) or the asleep blob (0x60D05B through the TICK)
    o->hasScriptFlag = (o->tf & 0x4000000) != 0;
    o->gsIdx = (int)Rd(t + 0x130);
    o->s = Rd(t + 0x98);
    DWORD procs = 0, lines = 0, entryPtr = 0;
    int nP = 0, nL = 0, nG = 0, nV = 0;
    if (o->s && Rd(o->s) == kScriptVt) {
        o->scriptLive = true;
        procs = Rd(o->s + 0x120); lines = Rd(o->s + 0x11C); entryPtr = Rd(o->s + 0x12C);
        nP = Rb(o->s + 0x150); nL = Rw(o->s + 0x14C); nG = Rb(o->s + 0x14F); nV = Rb(o->s + 0x14E);
    } else if (o->hasScriptFlag && o->gsIdx >= 0) {
        o->blobAsked = RefEq(g_blobRef, o->ref) && g_blobDone;
        if (!o->blobAsked) g_blobWant = o->ref;
        else if (g_blobPtr && Rb(g_blobPtr + 0x30) == 0x3B) {
            o->blob = g_blobPtr; o->blobOk = true;
            nP = Rb(o->blob + 0x2F); nL = Rw(o->blob + 0x24); nV = Rb(o->blob + 0x2D); nG = Rb(o->blob + 0x2E);
            procs = o->blob + 0x34; lines = procs + 0x14u * (DWORD)nP; entryPtr = o->blob + 4;
        }
    }
    if (procs && lines && entryPtr) {
        const DWORD key[7] = {t, procs, lines, (DWORD)nP, (DWORD)nL, (DWORD)o->cls, o->lp[0] ^ o->lp[1] ^ o->lp[2]};
        if (!g_oa.valid || memcmp(key, g_oa.key, sizeof(key)) != 0) {
            Analyse(&g_oa, &x, procs, lines, entryPtr, nP, nL, nG, nV);
            memcpy(g_oa.key, key, sizeof(key));
        }
    } else {
        g_oa.valid = false;
    }
    if (o->scriptLive && g_oa.valid) { // live threads: 16 slots s+0x158 (+0x04 wait, +0x08 secs, +0xD8 PC, +0xF2 proc, +0xF3 paused)
        const DWORD paused = Rd(o->s + 0x134);
        for (int p = 0; p < g_oa.nProcs; p++) { o->live[p].slot = -1; o->live[p].procPaused = paused && Rb(paused + (DWORD)p) != 0; }
        for (int i = 0; i < 16; i++) {
            const DWORD th = Rd(o->s + 0x158 + 4 * i);
            if (!th) continue;
            o->nThreads++;
            const int p = Rb(th + 0xF2);
            if (p >= g_oa.nProcs) continue;
            OLive& L = o->live[p];
            if (L.n++ == 0) { L.slot = i; L.pc = Rw(th + 0xD8); L.wait = (int)Rd(th + 4); L.secs = Rf(th + 8); L.thPaused = Rb(th + 0xF3) != 0; }
            if (p == g_oa.onmsg && !o->onmsgBusy) { o->onmsgBusy = true; o->onmsgSlot = i; }
        }
    }
    o->ok = true;
}

static int GatherSEH(OSnap* o, const GPLock* lk) {
    __try {
        Gather(o, lk);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static const OSnap* Snap(const GPLock* lk) {
    const int fr = ImGui::GetFrameCount();
    if (fr == g_osFrame && lk->serial == g_osSerial) return &g_os;
    g_osFrame = fr;
    g_osSerial = lk->serial;
    memset(&g_os, 0, sizeof(g_os));
    g_os.flow = GameFlowId();
    if (g_os.flow != 3 && g_os.flow != 4) { strcpy_s(g_os.why, sizeof(g_os.why), "only in a level (game flow 3 or 4)"); return &g_os; }
    if (!GatherSEH(&g_os, lk)) {
        g_os.ok = false;
        g_oa.valid = false;
        strcpy_s(g_os.why, sizeof(g_os.why), "exception while reading the target (it was probably freed)");
    }
    return &g_os;
}

// ============================================================================================
// Panel log + 60-tick watch (main thread: written by the TICK, read by the UI)
// ============================================================================================
enum { OLOG_N = 96 };
static char g_olog[OLOG_N][200];
static int g_ologN = 0; // total lines written (ring index = n % OLOG_N)
// v1.5 fixed "last:" line (F8) / pinned compact view: the latest action line and the latest follow-up ("   ..." indented
// lines: now / +k / observed / watch end) after it
static char g_lastAct[200] = "", g_lastFollow[200] = "", g_lastRes[408] = "";
static int g_lastResN = -1;

// ---- v9.5 misc begin ----
// Source of the latest action line, for the "action" event (src mcp / ui). An action line written while an assistant call
// runs is the assistant's; the indented follow-up lines of its watch / job ("   +1: ...", "   +1 observed: ...", "   watch
// end", "   x: ...") come on later ticks, when no call runs, and inherit the source of the latest action line (the panel
// groups them under it the same way: g_lastAct / g_lastFollow). Only an overlapping UI action line during a watch window
// can mis-attribute the follow-ups that remain.
static bool g_olMcp = false;
// ---- v9.5 misc end ----
// ---- v9.5 fix begin ---- the source of the lines being written, set by the owner of a later-tick step (GPObjLogSource): -1 = per line
// (above), 0 = ui, 1 = mcp. The spawner sets it around its job steps and record ops (their origin is kept on the job / record).
static int g_olSrc = -1;
int GPObjLogSource(int src) { const int old = g_olSrc; g_olSrc = src < 0 ? -1 : src ? 1 : 0; return old; }
// ---- v9.5 fix end ----

// audit = a line of the MCP link itself ("[MCP] #N method {...}", GPObjLogAudit): Action log + event only. gforce_fix.log has
// the arrival line of every call, so it is not mirrored again (one log line per call); it never changes the follow-up source.
static void OLogPut(const char* text, bool audit, const char* tag = "object") {
    char line[200];
    // v1.6 MCP link: an action line written while an assistant call runs on the main thread carries the source "[MCP] "
    // (also in the "last:" line). Indented follow-up lines ("   now: ...") keep their indent: it is what marks them.
    strcpy_s(line, sizeof(line), text);
    const bool mcpNow = g_olSrc >= 0 ? g_olSrc == 1 : GPRpcCurrentId() != 0; // v9.5 fix: a step owner's source wins
    if (!audit) {
        if (g_olSrc >= 0) g_olMcp = g_olSrc == 1;
        else if (mcpNow) g_olMcp = true;
        else if (line[0] != ' ') g_olMcp = false;
    }
    if (!audit && line[0] != ' ' && mcpNow) {
        char raw[sizeof(line)];
        memcpy(raw, line, sizeof(raw));
        _snprintf_s(line, sizeof(line), _TRUNCATE, "[MCP] %s", raw);
    }
    strcpy_s(g_olog[g_ologN % OLOG_N], sizeof(g_olog[0]), line);
    g_ologN++;
    if (line[0] == ' ') { const char* p = line; while (*p == ' ') p++; strcpy_s(g_lastFollow, sizeof(g_lastFollow), p); }
    else { strcpy_s(g_lastAct, sizeof(g_lastAct), line); g_lastFollow[0] = 0; }
    if (!audit) GPLog("%s: %s", tag, line);
    GPRpcOnActionLine(line, audit || g_olMcp); // v1.6: MCP "action" event
}

static void OLog(const char* fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OLogPut(line, false);
}

const char* GPObjLastResult() {
    if (g_lastResN != g_ologN) {
        g_lastResN = g_ologN;
        _snprintf_s(g_lastRes, sizeof(g_lastRes), _TRUNCATE, "%s%s%s", g_lastAct, g_lastFollow[0] ? " | " : "", g_lastFollow);
    }
    return g_lastRes;
}

// v1.5: + the enemy state parts (unified-tab spec 5.4): 695, AI mode (ctrl+0x1C id), Transform task want/is, stored state,
// Stun task seconds (-1 = none). Plain reads (the watch runs in the TICK body under SEH).
struct WState { DWORD st, gf, last, e8; WORD itemFlags; BYTE b137; int threads; DWORD lgf[7], le8[7];
                bool enemy; BYTE e695, want, is; DWORD mode; int stored; float stun; };
struct Watch { GPObjRef ref; bool active; int left, age; WState prev; };
static Watch g_watch;
static DWORD g_tickSerial = 0;
struct MsgMark { DWORD t, serial; };
static MsgMark g_msgMark[32];
static int g_msgMarkN = 0;
struct SendRes { DWORD t, msg; int r; };
static SendRes g_sendRes[16];
static int g_sendResN = 0;
static char g_deferWhy[96] = "";
static DWORD g_deferT = 0, g_deferA = 0;
static int g_opSerial = 0;

static void ReadW(DWORD t, WState* w) { // caller holds an SEH frame
    memset(w, 0, sizeof(*w));
    w->st = Rd(t + 0x110); w->gf = Rd(t + 0x10C); w->last = Rd(t + 0x118); w->b137 = Rb(t + 0x137);
    w->e8 = Rd(t + 0xE8);
    if (w->e8 >= 0x10000) w->itemFlags = Rw(w->e8 + 0x10);
    const DWORD s = Rd(t + 0x98);
    if (s && Rd(s) == kScriptVt) for (int i = 0; i < 16; i++) if (Rd(s + 0x158 + 4 * i)) w->threads++;
    for (int k = 0; k < 7; k++) {
        const DWORD lt = Rd(t + 0x6C + 4 * k);
        if (lt >= 0x10000 && GPTrigTypeFromVt(Rd(lt)) >= 0) { w->lgf[k] = Rd(lt + 0x10C); w->le8[k] = Rd(lt + 0xE8); }
    }
    w->mode = 0xFFFFFFFF; w->want = w->is = 0xFF; w->stored = -1; w->stun = -1.0f;
    const DWORD it = w->e8;
    if (it >= 0x10000 && Rd(it + 0x14C) == t) {
        const DWORD h = Rd(it + 0x144);
        if (h && Rd(h + 4) == it && CIKindOf(CIOfVt(Rd(h)), kCI_Enemy)) {
            w->enemy = true;
            w->e695 = Rb(h + 0x695);
            const DWORD c = Rd(h + 0x510);
            if (c && Rd(c + 0x18) == h) { const DWORD m = Rd(c + 0x1C); if (m) w->mode = Rd(m + 8); }
            const DWORD tasks = Rd(h + 0x4EC), xi = Rd(kIdxXfTask), si = Rd(kIdxStunTask);
            if (tasks) {
                const DWORD xt = xi < 256 ? Rd(tasks + 4 * xi) : 0;
                if (xt) { w->want = Rb(xt + 4); w->is = Rb(xt + 5); }
                const DWORD stt = si < 256 ? Rd(tasks + 4 * si) : 0;
                if (stt) w->stun = Rf(stt + 4);
            }
        }
    }
    if (GPIsMOType(GPTrigTypeFromVt(Rd(t)))) { const DWORD key = Rd(t + 0x18); if (KeyValid(key)) w->stored = ObjStateRead(key); }
}

static void Cat(char* buf, size_t cap, size_t* n, const char* fmt, ...) {
    if (*n + 2 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = _vsnprintf_s(buf + *n, cap - *n, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (w > 0) *n += (size_t)w; else *n = strlen(buf);
}

static bool DiffW(const WState& a, const WState& b, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    if (a.st != b.st) Cat(buf, cap, &n, "st %X->%X ", a.st, b.st);
    if (a.gf != b.gf) Cat(buf, cap, &n, "gf %X->%X ", a.gf, b.gf);
    if (a.last != b.last) Cat(buf, cap, &n, "+118 %08X->%08X ", a.last, b.last);
    if (a.b137 != b.b137) Cat(buf, cap, &n, "+137 %u->%u ", a.b137, b.b137);
    if (a.e8 != b.e8) Cat(buf, cap, &n, "body %08X->%08X ", a.e8, b.e8);
    else if (a.itemFlags != b.itemFlags) Cat(buf, cap, &n, "item+10 %04X->%04X ", a.itemFlags, b.itemFlags);
    if (a.threads != b.threads) Cat(buf, cap, &n, "threads %d->%d ", a.threads, b.threads);
    for (int k = 0; k < 7; k++) {
        if ((a.lgf[k] & 1) != (b.lgf[k] & 1)) Cat(buf, cap, &n, "L%d %s ", k, (b.lgf[k] & 1) ? "disabled" : "enabled");
        if ((a.le8[k] != 0) != (b.le8[k] != 0)) Cat(buf, cap, &n, "L%d body %s ", k, b.le8[k] ? "spawned" : "gone");
    }
    if (a.enemy || b.enemy) { // v1.5 enemy state parts
        if (a.e695 != b.e695) Cat(buf, cap, &n, "695 %u->%u ", a.e695, b.e695);
        if (a.mode != b.mode) Cat(buf, cap, &n, "AI %02X->%02X ", a.mode == 0xFFFFFFFF ? 0xFFu : a.mode & 0xFFF, b.mode == 0xFFFFFFFF ? 0xFFu : b.mode & 0xFFF);
        if (a.want != b.want || a.is != b.is) Cat(buf, cap, &n, "look %d/%d->%d/%d ", a.want == 0xFF ? -1 : a.want, a.is == 0xFF ? -1 : a.is,
                                                  b.want == 0xFF ? -1 : b.want, b.is == 0xFF ? -1 : b.is);
        if ((a.stun < 0.0f) != (b.stun < 0.0f)) Cat(buf, cap, &n, "stun %s ", b.stun < 0.0f ? "task gone" : "task created");
    }
    if (a.stored != b.stored) Cat(buf, cap, &n, "stored %d->%d ", a.stored, b.stored);
    return n > 0;
}

static DWORD g_watchMode = 0xFFFFFFFF; // v1.5: the enemy AI mode seen by the last watch step (observed +1 / +10 lines)
static bool g_watchEnemy = false;
static int WatchStepSEH(char* buf, size_t cap) { // 1 = changed (buf), 0 = same, -1 = target gone
    __try {
        const GPObjRef& r = g_watch.ref;
        if (Rd(r.t) != r.tVt || Rd(r.t + 0x104) != r.sub || Rw(r.t + 0x134) != r.idx || Rd(kMapHash) != r.map) return -1;
        WState w;
        ReadW(r.t, &w);
        const bool ch = DiffW(g_watch.prev, w, buf, cap);
        g_watch.prev = w;
        g_watchEnemy = w.enemy;
        g_watchMode = w.mode;
        return ch ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static int BlobLookupSEH(const GPObjRef& r, DWORD* out) { // TICK only: 0x60D05B (engine lookup, no side effects seen)
    __try {
        *out = 0;
        if (!GPLiveListContains(r.t) || Rd(r.t) != r.tVt || Rd(r.t + 0x104) != r.sub || Rw(r.t + 0x134) != r.idx) return 0;
        if (!(Rd(r.t + 0x108) & 0x4000000) || (int)Rd(r.t + 0x130) < 0) return 0;
        const DWORD e = GameEntryLookup((void*)kEnv, 0, Rw(r.t + 0xE4), Rd(r.t + 0x130)); // as CreateGameScript 0x41F336
        if (e && Rd(e)) { const DWORD b = e + Rd(e); if (Rb(b + 0x30) == 0x3B) *out = b; }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static bool XActive();   // v1.4 experimental job (defined after GPObjRunOp)
static void XStepSEH();
static void XStop();
static void XStopAbort(); // the engine-abort latch is on: end the job without another step

void GPObjTickBegin() { g_tickSerial++; }

void GPObjTick() {
    if (GetCurrentThreadId() != g_mainTid) return;
    if (g_watch.active) {
        char buf[176];
        const int r = WatchStepSEH(buf, sizeof(buf));
        g_watch.age++;
        if (r < 0) { OLog("   watch: target gone after %d ticks", g_watch.age); g_watch.active = false; }
        else {
            if (r > 0) OLog("   +%d: %s", g_watch.age, buf);
            if (g_watchEnemy && (g_watch.age == 1 || g_watch.age == 10)) // v1.5: observed mode (predicted vs observed, spec 5.4)
                OLog("   +%d observed: AI %02X", g_watch.age, g_watchMode == 0xFFFFFFFF ? 0xFFu : (unsigned)(g_watchMode & 0xFFF));
            if (--g_watch.left <= 0) { OLog("   watch end (60 ticks)"); g_watch.active = false; }
        }
    }
    if (g_blobWant.t) {
        const GPObjRef w = g_blobWant;
        memset(&g_blobWant, 0, sizeof(g_blobWant));
        DWORD b = 0;
        if (BlobLookupSEH(w, &b) >= 0) { g_blobRef = w; g_blobPtr = b; g_blobDone = true; }
    }
    if (XActive()) { if (g_abortOn) XStopAbort(); else XStepSEH(); } // v1.4 experimental Revive / Respawn job: one step per tick (own SEH frame)
}

void GPObjCancelAll() {
    g_watch.active = false;
    XStop();
    memset(&g_blobWant, 0, sizeof(g_blobWant));
}

// ============================================================================================
// TICK side
// ============================================================================================
const char* GPObjOpName(int op) {
    switch (op) {
    case OOP_SEND: return "Send"; case OOP_SETDATA: return "SetData"; case OOP_RUNPROC: return "RunProc";
    case OOP_STOPPROC: return "StopProc"; case OOP_PAUSEPROC: return "PauseProc"; case OOP_RESUMEPROC: return "ResumeProc";
    case OOP_RESTARTPROC: return "RestartProc"; case OOP_WAKE: return "Wake"; case OOP_SLEEP: return "Sleep";
    case OOP_RESTART_SCRIPT: return "RestartScript"; case OOP_FIRE: return "FireOutput"; case OOP_KILL: return "KillTrigger";
    case OOP_BROADCAST: return "Broadcast"; case OOP_BS_REMOVEBODY: return "RemoveBody"; case OOP_BS_RESETLABEL: return "ResetLabel";
    case OOP_BS_HITPOKE: return "HitPoke"; case OOP_DROPLOOT: return "DropLoot"; case OOP_SPAWN_CONTENTS: return "SpawnContents";
    case OOP_XREVIVE: return "XRevive"; case OOP_XRESPAWN: return "XRespawn"; case OOP_CLEAR_STORED: return "ClearStoredState";
    }
    return "?";
}

int GPObjOpFeature(int op) {
    switch (op) {
    case OOP_SEND: case OOP_SPAWN_CONTENTS: return GF_OBJ_MSGS;
    case OOP_SETDATA: case OOP_CLEAR_STORED: return GF_OBJ_DATA; // v1.5: clear = a data write (object-state table)
    case OOP_RUNPROC: case OOP_STOPPROC: case OOP_PAUSEPROC: case OOP_RESUMEPROC: case OOP_RESTARTPROC: return GF_OBJ_PROCS;
    case OOP_WAKE: case OOP_SLEEP: case OOP_RESTART_SCRIPT: case OOP_FIRE: case OOP_KILL: case OOP_BROADCAST: return GF_OBJ_LIFE;
    case OOP_BS_REMOVEBODY: case OOP_BS_RESETLABEL: case OOP_BS_HITPOKE: case OOP_DROPLOOT: return GF_OBJ_VISUAL;
    case OOP_XREVIVE: case OOP_XRESPAWN: return GF_EXP_ACTIONS; // v1.4
    }
    return -1;
}

static const char* Resolve(const GPObjRef& r, bool allowDead, int* ty) { // caller holds an SEH frame
    if (!r.t || !GPLiveListContains(r.t)) return "trigger is no longer in the live list";
    if (Rd(r.t) != r.tVt || Rd(r.t + 0x104) != r.sub || Rw(r.t + 0x134) != r.idx) return "trigger changed (freed or reused)";
    if (Rd(kMapHash) != r.map) return "level changed";
    const int tt = GPTrigTypeFromVt(r.tVt);
    if (tt < 0) return "unknown trigger vtable";
    const DWORD fc = Rd(r.t + 0xFC);
    if (fc != (DWORD)tt && !(fc == 0 && GPIsMOType(tt) && Rd(r.t + 0x100) == 0x1E000002)) return "trigger type index mismatch";
    if (!allowDead && (Rd(r.t + 0x110) & 2)) return "trigger is dead";
    *ty = tt;
    return NULL;
}

static bool MsgTaken(DWORD t) {
    for (int i = 0; i < g_msgMarkN; i++) if (g_msgMark[i].t == t && g_msgMark[i].serial == g_tickSerial) return true;
    return false;
}
static void MsgTake(DWORD t) {
    int w = 0;
    for (int i = 0; i < g_msgMarkN; i++) if (g_msgMark[i].serial == g_tickSerial) g_msgMark[w++] = g_msgMark[i];
    g_msgMarkN = w;
    if (g_msgMarkN < 32) { g_msgMark[g_msgMarkN].t = t; g_msgMark[g_msgMarkN].serial = g_tickSerial; g_msgMarkN++; }
}
static int OnMsgBusy(DWORD t) { // slot + 1 of a thread of the onmessage proc (entry 0x104), 0 = none
    const DWORD s = Rd(t + 0x98);
    if (!s || Rd(s) != kScriptVt) return 0;
    const DWORD em = Rd(s + 0x12C);
    const BYTE p = em ? Rb(em + 5) : 0xFF;
    if (p == 0xFF) return 0;
    for (int i = 0; i < 16; i++) { const DWORD th = Rd(s + 0x158 + 4 * i); if (th && Rb(th + 0xF2) == p) return i + 1; }
    return 0;
}

// exact copy of SendMessage 0x46D660 (X_SendMsgTail): 0 = sent (*r), 1 = dropped (dead), 2 = vt[7] not code
static int SendNow(DWORD t, DWORD msg, int* r) {
    if ((Rd(t + 0x110) >> 1) & 1) return 1;
    const DWORD fn = Rd(Rd(t) + 7 * 4);
    // v9.4: with [MCP] MessageTap on, the slot holds the tap's thunk (code in this DLL that calls the original): call it
    // through the slot, so our own sends are recorded too (path "gpig")
    if (!InText(fn) && !GPTapIsThunk(fn)) return 2;
    *r = ((Vt7_t)fn)((void*)t, 0, msg);
    if (*r == 1) GameDeactivate((void*)kEnv, 0, (void*)t);  // same dead / awake re-check as the inline path 0x46D699
    else if (*r == 2) GameActivate((void*)kEnv, 0, (void*)t);
    return 0;
}
static void NoteSend(DWORD t, DWORD msg, int r) {
    g_sendRes[g_sendResN % 16].t = t; g_sendRes[g_sendResN % 16].msg = msg; g_sendRes[g_sendResN % 16].r = r;
    g_sendResN++;
}
static const char* RText(int r) { return r == 1 ? "1 sleep" : r == 2 ? "2 wake" : r == 3 ? "3 handled" : "other"; }

static DWORD g_runSeh[4]; // main thread: the record of the last RunCoreSEH / GPObjSendNow / XStepSEH abort (GPSehCapture)

// v1.4 stun fix: the OOP_SEND path for gpig_enemy.cpp (TICK only): same hard gates (target + live clones), one message
// per trigger per tick, no send while the onmessage proc has a thread, exact SendMessage 0x46D660 copy. 0 = sent, 1 = not
// sent (refused / deferred; *why says which), 3 = the engine call raised an exception and was cut off mid-way: not
// recovered, and every further send is refused until a level reload (GPObjAbortNote).
int GPObjSendNow(DWORD t, DWORD msg, int* r, const char** why) {
    static char buf[224];
    *r = 0;
    *why = "";
    if (GetCurrentThreadId() != g_mainTid) { *why = "not on the main thread"; return 1; }
    if (!GPFeatureOk(GF_OBJ_MSGS)) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, "messages refused: %s", GPFeatureWhy(GF_OBJ_MSGS)); *why = buf; return 1; }
    char ab[200];
    if (AbortWhy(ab, sizeof(ab))) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, "refused: %s", ab); *why = buf; return 1; }
    g_chkDepth = 0;
    __try {
        char gb[200];
        const char* g = LiveGateAll(t, msg, gb, sizeof(gb));
        if (g) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, "BLOCKED: %s", g); *why = buf; return 1; }
        if (MsgTaken(t)) { *why = "another message reached this trigger in this tick (one per tick): click again"; return 1; }
        const int busy = OnMsgBusy(t);
        if (busy) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, "onmessage thread in slot %d still pending/running: click again", busy - 1); *why = buf; return 1; }
        const int sr = SendNow(t, msg, r);
        if (sr == 1) { *why = "dropped: trigger is dead (0x46D66D)"; return 1; }
        if (sr == 2) { *why = "vt[7] is not code"; return 1; }
        MsgTake(t);
        NoteSend(t, msg, *r);
        return 0;
    } __except (GPSehCapture(GetExceptionInformation(), g_runSeh)) {
        const bool own = g_chkDepth > 0;
        g_chkDepth = 0;
        char ex[160];
        GPSehDescribe(g_runSeh, ex, sizeof(ex));
        if (own) {
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "EXCEPTION in GPigMAN's own read-only checks (%s), no engine call in progress: nothing sent", ex);
            *why = buf;
            return 1;
        }
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "EXCEPTION while sending, aborted mid-call, not recovered (%s): reload the level", ex);
        GPObjAbortNote(buf);
        *why = buf;
        return 3;
    }
}

static bool Defer(const GPObjReq& q, const char* why) { // first deferral of a request goes to the panel log
    if (g_deferT != q.ref.t || g_deferA != q.a || strcmp(g_deferWhy, why) != 0) {
        g_deferT = q.ref.t; g_deferA = q.a;
        strcpy_s(g_deferWhy, sizeof(g_deferWhy), why);
        OLog("%s %s#%u waiting: %s (retries each tick for up to 3 s)", GPObjOpName(q.op), GPTrigTypeName(GPTrigTypeFromVt(q.ref.tVt)),
             (unsigned)q.ref.idx, why);
    }
    return true;
}

// core Drain: an ACT_OBJ request expired (3 s) before it could run (deferred, or the game left flow 3)
void GPObjExpired(const GPObjReq& q) {
    if (GetCurrentThreadId() != g_mainTid) return;
    const bool deferred = g_deferT == q.ref.t && g_deferA == q.a && g_deferWhy[0];
    OLog("%s %s#%u EXPIRED: not run within 3 s (%s)", GPObjOpName(q.op), GPTrigTypeName(GPTrigTypeFromVt(q.ref.tVt)),
         (unsigned)q.ref.idx, deferred ? g_deferWhy : "game not in flow 3");
    if (deferred) { g_deferT = 0; g_deferWhy[0] = 0; }
}

static bool ScriptOf(const GPObjReq& q, DWORD t, const char** why) { // script object + proc fingerprint
    const DWORD s = Rd(t + 0x98);
    if (!s || Rd(s) != kScriptVt) { *why = "no script object (asleep: Wake first)"; return false; }
    if (s != q.s) { *why = "script object changed (re-created)"; return false; }
    if (q.a >= Rb(s + 0x150)) { *why = "proc index out of range"; return false; }
    const DWORD pe = Rd(s + 0x120) + 0x14 * q.a;
    for (int k = 0; k < 12; k++) {
        const BYTE c = Rb(pe + 2 + (DWORD)k);
        if (c != (BYTE)q.name[k]) { *why = "proc name changed"; return false; }
        if (!c) break;
    }
    return true;
}

static int XStart(const GPObjReq& q, int ty, int cls, char* out, size_t cap); // v1.4 experimental job start
static bool BodyReleaseKnown(DWORD vt8); // v9.5 object (F8): classes whose vt[8] reaches 0x422BE0

static int RunCore(const GPObjReq& q, char* out, size_t cap) { // 0 done / refused, 2 = retry
    int ty = -1;
    const char* why = Resolve(q.ref, q.op == OOP_SEND, &ty);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return 0; }
    const DWORD t = q.ref.t;
    const int cls = ClassOfVt(q.ref.tVt);
    const bool conf = (q.flags & GPOQ_CONFIRMED) != 0;
    switch (q.op) {
    case OOP_SEND: {
        const DWORD msg = q.a;
        if (((msg >> 16) != 0x4108 || (q.flags & GPOQ_RAW)) && !conf) { strcpy_s(out, cap, "refused: raw ids need the confirm"); return 0; }
        if (Rb(t + 0x144) && ClassHasHandler(cls, g_hMO) && !conf) { strcpy_s(out, cap, "refused: MO template (re-sent to every clone, 0x42FC3E) needs the confirm"); return 0; }
        char gb[200];
        if ((why = LiveGateAll(t, msg, gb, sizeof(gb))) != NULL) { _snprintf_s(out, cap, _TRUNCATE, "BLOCKED: %s", why); return 0; }
        if (MsgTaken(t)) { Defer(q, "one message per trigger per tick"); return 2; }
        const int busy = OnMsgBusy(t);
        if (busy) { char b[96]; _snprintf_s(b, sizeof(b), _TRUNCATE, "onmessage thread in slot %d still pending/running", busy - 1); Defer(q, b); return 2; }
        int r = 0;
        const int sr = SendNow(t, msg, &r);
        if (sr == 1) { _snprintf_s(out, cap, _TRUNCATE, "0x%08X dropped: trigger is dead (0x46D66D)", msg); return 0; }
        if (sr == 2) { strcpy_s(out, cap, "refused: vt[7] is not code"); return 0; }
        MsgTake(t);
        NoteSend(t, msg, r);
        const int row = (msg >> 16) == 0x4108 ? RowOf(cls, msg & 0xFFFF) : -1;
        _snprintf_s(out, cap, _TRUNCATE, "0x%08X -> r = %d (%s)%s%s", msg, r, RText(r), row >= 0 ? ", catalog predicts " : "",
                    row >= 0 ? (kGPOCRows[row].retMask == 0x4 ? "2" : kGPOCRows[row].retMask == 0x8 ? "3" : kGPOCRows[row].retMask == 0x2 ? "1"
                                : kGPOCRows[row].retMask ? "several" : "unknown") : "");
        return 0;
    }
    case OOP_SPAWN_CONTENTS: { // MO 0x75 per MO link + per MO member of an AI_Squad link; own guards apply (0x42FD63) + hard gates
        if (!conf) { strcpy_s(out, cap, "refused: needs the confirm"); return 0; }
        size_t n = 0;
        int seen = 0;
        out[0] = 0;
        for (int k = 0; k < 7; k++) {
            const DWORD lt = Rd(t + 0x6C + 4 * k);
            const int lty = lt >= 0x10000 ? GPTrigTypeFromVt(Rd(lt)) : -1;
            if (lty < 0) continue;
            DWORD tg[1 + OS_MAXMEM];
            int nt = 0;
            if (GPIsMOType(lty)) tg[nt++] = lt;
            else if (Rd(lt + 0x100) == 0x1E00000E) { // AI_Squad*: members on the child list +0x8C (same walk as ReadLink)
                int guard = 0;
                for (DWORD node = Rd(lt + 0x8C); node && nt < 1 + OS_MAXMEM && guard < 256; node = Rd(node + 4), guard++) {
                    const DWORD m = Rd(node + 8);
                    if (m && GPIsMOType(GPTrigTypeFromVt(Rd(m)))) tg[nt++] = m;
                }
            }
            for (int j = 0; j < nt; j++) {
                const DWORD mt = tg[j];
                const unsigned mi = (unsigned)Rw(mt + 0x134);
                seen++;
                char gb[200];
                const char* g = LiveGateAll(mt, kMsg | 0x75, gb, sizeof(gb));
                if (g) { Cat(out, cap, &n, "L%d #%u blocked (%s); ", k, mi, g); continue; }
                if (MsgTaken(mt)) { Cat(out, cap, &n, "L%d #%u busy this tick; ", k, mi); continue; }
                int r = 0;
                const int sr = SendNow(mt, kMsg | 0x75, &r);
                if (sr == 0) { MsgTake(mt); NoteSend(mt, kMsg | 0x75, r); Cat(out, cap, &n, "L%d #%u r=%d; ", k, mi, r); }
                else Cat(out, cap, &n, "L%d #%u %s; ", k, mi, sr == 1 ? "dead" : "bad vt7");
            }
        }
        if (!seen) strcpy_s(out, cap, "no MO_ link (direct or in an AI_Squad link)");
        return 0;
    }
    case OOP_SETDATA: {
        if (q.a > 15) { strcpy_s(out, cap, "refused: slot"); return 0; }
        const DWORD a = t + 0x0C + 4 * q.a, old = Rd(a);
        if (DataNeedsConfirm(SlotLabel(cls, ty, (int)q.a), old, q.b) && !conf) { strcpy_s(out, cap, "refused: needs the confirm"); return 0; }
        *(volatile DWORD*)a = q.b;
        _snprintf_s(out, cap, _TRUNCATE, "d%u 0x%08X -> 0x%08X (%d -> %d)", (unsigned)q.a, old, Rd(a), (int)old, (int)Rd(a));
        return 0;
    }
    case OOP_RUNPROC: {
        if (!(Rd(t + 0x110) & 1)) { strcpy_s(out, cap, "refused: asleep (no script object): Wake first"); return 0; }
        if (!ScriptOf(q, t, &why)) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return 0; }
        const DWORD s = q.s;
        // same analysis as the readout, from live memory (hard blocks + hang risk re-checked here)
        static OAnal A; // TICK scratch (main thread)
        AnCtx x;
        x.cls = cls;
        for (int k = 0; k < 7; k++) {
            const DWORD lt = Rd(t + 0x6C + 4 * k);
            x.ltype[k] = lt >= 0x10000 ? GPTrigTypeFromVt(Rd(lt)) : -1;
            x.lidx[k] = (WORD)(x.ltype[k] >= 0 ? Rw(lt + 0x134) : 0);
        }
        Analyse(&A, &x, Rd(s + 0x120), Rd(s + 0x11C), Rd(s + 0x12C), Rb(s + 0x150), Rw(s + 0x14C), Rb(s + 0x14F), Rb(s + 0x14E));
        if ((int)q.a >= A.nProcs) { strcpy_s(out, cap, "refused: proc beyond the analysed range"); return 0; }
        const OProc& P = A.p[q.a];
        const DWORD id = q.b ? q.b : q.a;
        if (P.removed) { strcpy_s(out, cap, "BLOCKED: RMV stub / start past the code"); return 0; }
        if (q.b && (q.b < 0xFF || q.b > kGPOCEntryMax || A.entry[q.b - 0xFF] != q.a)) { strcpy_s(out, cap, "BLOCKED: entry id"); return 0; }
        if (id == 0x10C) { strcpy_s(out, cap, "BLOCKED: onreaction 0x10C needs the engine's reaction block"); return 0; }
        const bool force = id == 0x112 || id == 0x113;
        const bool plGate = id == 0x100 && cls >= 0 && kGPOCClasses[cls].typeHash == 0x1E000003; // 0x40C930: forced sync when it passes
        const bool sync = P.excl != 0 || id == 0x101 || id == 0x10A || id == 0x10B || id == 0x10C || force || plGate;
        if (sync && P.selfSleep) { strcpy_s(out, cap, "BLOCKED: sync run would free its own script (self-send whose case returns 1)"); return 0; }
        if (sync && P.backj && !conf) { strcpy_s(out, cap, "refused: sync run with a backward jump needs the confirm"); return 0; }
        if (MsgTaken(t)) { Defer(q, "one action per trigger per tick"); return 2; }
        if (id == 0x104) {
            const int busy = OnMsgBusy(t);
            if (busy) { Defer(q, "onmessage thread still pending/running"); return 2; }
        }
        const int nG = Rb(s + 0x14F), nV = Rb(s + 0x14E);
        const DWORD glob = Rd(s + 0x118);
        if (id == 0x104 && glob && nG > 7) *(volatile DWORD*)(glob + 4 * 7) = q.v7; // v7 = message (not SetVar: [s+0x1A0] unchecked)
        for (int k = 0; k < 3; k++) { // proc args are vars proc+0x11..13 (X_SetVarLocals: var >= globals -> locals[var - globals])
            const int v = P.args[k];
            if (!v) continue;
            if (v < nG) { if (glob) *(volatile DWORD*)(glob + 4 * v) = (DWORD)q.args[k]; }
            else if (sync && v < nV) { const DWORD loc = Rd(s + 0x24); if (loc) *(volatile DWORD*)(loc + 4 * (v - nG)) = (DWORD)q.args[k]; }
        }
        const DWORD saveCur = Rd(s + 0x1A0);
        const DWORD ret = GameRunScript((void*)s, 0, id, force ? 1 : 0);
        // a relay inside the run can put the trigger to sleep: Deactivate frees [t+0x98] and zeroes it (0x41A8DC)
        const bool sameScript = Rd(t + 0x98) == s && Rd(s) == kScriptVt;
        if (sameScript) *(volatile DWORD*)(s + 0x1A0) = saveCur;
        MsgTake(t);
        if (!sameScript) {
            _snprintf_s(out, cap, _TRUNCATE, "%s (id 0x%X): ran; the script object was freed by the run (trigger went to sleep)", P.name, id);
            return 0;
        }
        if ((ret & 0xFF) == 0xFF) {
            _snprintf_s(out, cap, _TRUNCATE, "%s (id 0x%X): rejected by engine (running / paused / 16 threads / PL oncreate gate)", P.name, id);
            return 0;
        }
        if (!sync && ret < 16) {
            const DWORD th = Rd(s + 0x158 + 4 * ret);
            if (th && Rb(th + 0xF2) == q.a) { // the thread RunScript just started for this proc
                const DWORD loc = Rd(th + 0x10);
                for (int k = 0; k < 3; k++) { const int v = P.args[k]; if (v >= nG && v < nV && loc) *(volatile DWORD*)(loc + 4 * (v - nG)) = (DWORD)q.args[k]; }
            }
            _snprintf_s(out, cap, _TRUNCATE, "%s (id 0x%X): async thread slot %u%s", P.name, id, ret,
                        Rd(t + 0x110) & 1 ? "" : " (trigger went to sleep: the thread dies)");
        } else {
            _snprintf_s(out, cap, _TRUNCATE, "%s (id 0x%X): sync run done (WAITs ignored)", P.name, id);
        }
        return 0;
    }
    case OOP_STOPPROC: case OOP_PAUSEPROC: case OOP_RESUMEPROC: case OOP_RESTARTPROC: {
        if (!ScriptOf(q, t, &why)) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return 0; }
        const DWORD s = q.s, p = q.a, paused = Rd(s + 0x134);
        int n = 0;
        for (int i = 0; i < 16; i++) {
            const DWORD th = Rd(s + 0x158 + 4 * i);
            if (!th || Rb(th + 0xF2) != p) continue;
            n++;
            if (q.op == OOP_STOPPROC) GameKillThread((void*)s, 0, (DWORD)i);      // vt[5]; slot checked non-NULL above
            else if (q.op == OOP_PAUSEPROC) *(volatile BYTE*)(th + 0xF3) = 1;     // op 0x26 0x4023F5
            else if (q.op == OOP_RESUMEPROC) { *(volatile BYTE*)(th + 0xF3) = 0; *(volatile DWORD*)(th + 4) = 0; } // op 0x27
            else { // op 0x28 0x402574: PC = proc start, nesting bytes +0xEA..+0xEE, paused, +0x0C cleared
                *(volatile WORD*)(th + 0xD8) = Rw(Rd(s + 0x120) + 0x14 * p);
                *(volatile BYTE*)(th + 0xF3) = 0;
                for (DWORD o = 0xEA; o <= 0xEE; o++) *(volatile BYTE*)(th + o) = 0;
                *(volatile DWORD*)(th + 0x0C) = 0;
            }
        }
        if (paused && q.op != OOP_STOPPROC) *(volatile BYTE*)(paused + p) = q.op == OOP_PAUSEPROC ? 1 : 0; // s+0x134[p]
        _snprintf_s(out, cap, _TRUNCATE, "%s: %d thread(s)%s", q.name, n,
                    q.op == OOP_PAUSEPROC ? "; proc marked paused (Run is rejected until Resume)" : "");
        return 0;
    }
    case OOP_XREVIVE: case OOP_XRESPAWN: return XStart(q, ty, cls, out, cap); // v1.4: the job runs from GPObjTick
    case OOP_CLEAR_STORED: { // v1.5 (Advanced > More): the class's labelled key slot (OB / counter d1, MO d3), as EOP_CLEAR_STORED
        if (!conf) { strcpy_s(out, cap, "refused: needs the confirm (persists)"); return 0; }
        int ks = -1;
        for (int k = 0; k < 16 && ks < 0; k++) { const GPOCSlotLabel* l = SlotLabel(cls, ty, k); if (l && l->kind == GPSK_KEY) ks = k; }
        if (ks < 0) { strcpy_s(out, cap, "refused: this class has no persistence key slot"); return 0; }
        const DWORD key = Rd(t + 0x0C + 4 * (DWORD)ks);
        if (!KeyValid(key)) { _snprintf_s(out, cap, _TRUNCATE, "refused: d%d 0x%08X is not a persistence key", ks, key); return 0; }
        const int cur = ObjStateRead(key);
        if (cur == 0) { strcpy_s(out, cap, "nothing stored (state already 0)"); return 0; }
        GameObjStateSet((void*)kObjTable, 0, key, 0); // 0x476CE0 (only an existing entry is non-zero: no insert)
        _snprintf_s(out, cap, _TRUNCATE, "key d%d 0x%08X stored %d -> %d", ks, key, cur, ObjStateRead(key));
        return 0;
    }
    case OOP_WAKE: {
        // an awake OB_Cutscene runs vt[5] in every update: waking a bodyless one starts it (the same item build as 0x22)
        GateFacts f;
        g_chkDepth++;
        GateFactsOf(t, &f);
        g_chkDepth--;
        char w[160];
        if (f.csStarts && !(Rd(t + 0x110) & 1) && f.csState != CS_READY) {
            _snprintf_s(out, cap, _TRUNCATE, "BLOCKED: Wake starts this cutscene, which would read missing data: %s", CsWhy(f, w, sizeof(w)));
            return 0;
        }
        GameActivate((void*)kEnv, 0, (void*)t);
        strcpy_s(out, cap, "Activate 0x46D610");
        return 0;
    }
    case OOP_SLEEP: GameDeactivate((void*)kEnv, 0, (void*)t); strcpy_s(out, cap, "Deactivate 0x46D5E0"); return 0;
    case OOP_RESTART_SCRIPT: {
        if (!(Rd(t + 0x108) & 0x4000000)) { strcpy_s(out, cap, "refused: no gamescript (tf bit26 clear)"); return 0; }
        if (!(Rd(t + 0x110) & 1)) { strcpy_s(out, cap, "refused: asleep (Wake instead)"); return 0; }
        if (MsgTaken(t)) { Defer(q, "one action per trigger per tick"); return 2; }
        GameCreateGameScript((void*)t, 0); // direct 0x41F2E0 (vt[12] is 0x42CDB0 on FS_PrecachePriority)
        MsgTake(t);
        _snprintf_s(out, cap, _TRUNCATE, "CreateGameScript 0x41F2E0: script 0x%08X", Rd(t + 0x98));
        return 0;
    }
    case OOP_FIRE: { // 0x46FC90 sends d15 to every live link next update: same hard gates per link (and template clone)
        const DWORD d15 = Rd(t + 0x48);
        char gb[200];
        if (d15 != kMsg && (why = LinksGate(t, d15, gb, sizeof(gb))) != NULL) { _snprintf_s(out, cap, _TRUNCATE, "BLOCKED: d15 0x%08X to %s", d15, why); return 0; }
        GameSetStateBits((void*)t, 0, 4);
        _snprintf_s(out, cap, _TRUNCATE, "state |= 4: FireOutput 0x46FC90 sends d15 0x%08X in this update%s", d15, d15 == kMsg ? " (none: sentinel)" : "");
        return 0;
    }
    case OOP_KILL: {
        if (!conf) { strcpy_s(out, cap, "refused: needs the confirm"); return 0; }
        const DWORD it = Rd(t + 0xE8);
        if (it && (it == Rd(kPlayerItem) || it == Rd(kDarwinItem))) { strcpy_s(out, cap, "BLOCKED: player body"); return 0; }
        GameDeactivate((void*)kEnv, 0, (void*)t);
        GameSetStateBits((void*)t, 0, 2);
        strcpy_s(out, cap, "Deactivate + state |= 2 (dead; irreversible)");
        return 0;
    }
    case OOP_BROADCAST: {
        if (!conf) { strcpy_s(out, cap, "refused: needs the confirm"); return 0; }
        char gb[200];
        if ((why = LinksGate(t, q.a, gb, sizeof(gb))) != NULL) { _snprintf_s(out, cap, _TRUNCATE, "BLOCKED: 0x%08X to %s", q.a, why); return 0; }
        if (MsgTaken(t)) { Defer(q, "one action per trigger per tick"); return 2; }
        GameBroadcast((void*)t, q.a);
        MsgTake(t);
        _snprintf_s(out, cap, _TRUNCATE, "0x41E960(t, 0x%08X) to L0..L6", q.a);
        return 0;
    }
    case OOP_BS_REMOVEBODY: case OOP_BS_RESETLABEL: case OOP_BS_HITPOKE: case OOP_DROPLOOT: {
        const DWORD it = Rd(t + 0xE8);
        if (!it || it != q.item || Rd(it + 0x14C) != t) { strcpy_s(out, cap, "refused: body changed (re-focus)"); return 0; }
        const DWORD h = Rd(it + 0x144);
        if (!h || h != q.h || Rd(h + 4) != it || !CIKindOf(CIOfVt(Rd(h)), kCI_BaseScript)) { strcpy_s(out, cap, "refused: not a BaseScript handler"); return 0; }
        if (it == Rd(kPlayerItem) || it == Rd(kDarwinItem)) { strcpy_s(out, cap, "BLOCKED: player body"); return 0; }
        if (q.op != OOP_BS_RESETLABEL && !conf) { strcpy_s(out, cap, "refused: needs the confirm"); return 0; }
        if (q.op == OOP_BS_REMOVEBODY || q.op == OOP_BS_RESETLABEL) {
            const DWORD fn = Rd(Rd(h) + (q.op == OOP_BS_REMOVEBODY ? 50 : 51) * 4);
            if (fn != (q.op == OOP_BS_REMOVEBODY ? kBSRemoveBody : kBSResetLabel)) { strcpy_s(out, cap, "refused: vt[50]/vt[51] not the BaseScript ones"); return 0; }
            ((ThisI_t)fn)((void*)h, 0);
            _snprintf_s(out, cap, _TRUNCATE, "%s: item+0x10 = 0x%04X, +0x137 = %u", q.op == OOP_BS_REMOVEBODY ? "vt[50] 0x45B160" : "vt[51] 0x459CC0",
                        Rw(it + 0x10), Rb(t + 0x137));
            // v9.5 object (F8): the engine's body release 0x422090 was skipped (RemoveBodyNote): say so in the log
            if (q.op == OOP_BS_REMOVEBODY && cls >= 0 && ((kGPOCClasses[cls].flags & (GPOCC_OB | GPOCC_CO)) != 0 || BodyReleaseKnown(Rd(q.ref.tVt + 0x20)))) {
                size_t n = strlen(out);
                Cat(out, cap, &n, "; 0x422090 skipped: collision / shadow may stay (a level restart clears it); use Disable (21)");
            }
        } else if (q.op == OOP_BS_HITPOKE) {
            *(volatile DWORD*)(h + 0x420) |= q.a;
            *(volatile WORD*)(it + 0x10) &= (WORD)~0x400;
            _snprintf_s(out, cap, _TRUNCATE, "h+0x420 |= 0x%X -> 0x%X, item+0x10 0x400 cleared", q.a, Rd(h + 0x420));
        } else {
            DWORD params[8];
            memset(params, 0, sizeof(params));
            params[5] = q.a; // +0x14 mask (OB_Container uses d3 unless it is 0: X_DropLootMask 0x45F682)
            GameDropLoot((void*)h, 0, params);
            _snprintf_s(out, cap, _TRUNCATE, "0x45F5E0(h, mask 0x%X)%s", q.a, Rd(t + 0x104) == 0x1F0000CA && Rd(t + 0x18) ? " (OB_Container: its d3 wins)" : "");
        }
        return 0;
    }
    }
    strcpy_s(out, cap, "unknown op");
    return 0;
}

static int ReadWSEH(const GPObjRef& r, WState* w) { // 1 = read
    __try {
        int ty = -1;
        if (Resolve(r, true, &ty)) return 0;
        ReadW(r.t, w);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int RunCoreSEH(const GPObjReq& q, char* out, size_t cap) {
    char ab[200];
    if (AbortWhy(ab, sizeof(ab))) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", ab); return 0; }
    g_chkDepth = 0;
    __try {
        return RunCore(q, out, cap);
    } __except (GPSehCapture(GetExceptionInformation(), g_runSeh)) {
        const bool own = g_chkDepth > 0;
        g_chkDepth = 0;
        char ex[160];
        GPSehDescribe(g_runSeh, ex, sizeof(ex));
        if (own) {
            _snprintf_s(out, cap, _TRUNCATE, "EXCEPTION in GPigMAN's own read-only checks (%s), no engine call in progress: aborted before sending", ex);
            return 0;
        }
        _snprintf_s(out, cap, _TRUNCATE, "EXCEPTION, aborted mid-call, not recovered (%s): reload the level", ex);
        GPObjAbortNote(out);
        return 0;
    }
}

// v1.5: start the 60-tick watch on a trigger after an action that did not go through GPObjRunOp (the enemy ops, TICK
// only). The Action log then shows the before -> after diff (GPObjWatchBefore), the state parts and the observed AI mode
// at +1 / +10 ticks.
static GPObjRef g_wbRef;   // GPObjWatchBefore: state before an enemy op (TICK, main thread)
static WState g_wbState;
static bool g_wbOk = false;

void GPObjWatchBefore(DWORD t, DWORD tVt, DWORD sub, WORD idx) {
    g_wbOk = false;
    if (GetCurrentThreadId() != g_mainTid || !t) return;
    memset(&g_wbRef, 0, sizeof(g_wbRef));
    g_wbRef.t = t; g_wbRef.tVt = tVt; g_wbRef.sub = sub; g_wbRef.idx = idx; g_wbRef.map = Rd(kMapHash);
    g_wbOk = ReadWSEH(g_wbRef, &g_wbState) != 0;
}

void GPObjWatchStart(DWORD t, DWORD tVt, DWORD sub, WORD idx, const char* what) {
    if (GetCurrentThreadId() != g_mainTid || !t) return;
    GPObjRef r;
    memset(&r, 0, sizeof(r));
    r.t = t; r.tVt = tVt; r.sub = sub; r.idx = idx; r.map = Rd(kMapHash);
    WState a;
    const bool before = g_wbOk && RefEq(g_wbRef, r);
    g_wbOk = false;
    if (!ReadWSEH(r, &a)) return;
    if (what && what[0]) OLog("#%d %s#%u: %s", ++g_opSerial, GPTrigTypeName(GPTrigTypeFromVt(tVt)), (unsigned)idx, what);
    char d[176];
    if (before && DiffW(g_wbState, a, d, sizeof(d))) OLog("   now: %s", d);
    g_watch.ref = r; g_watch.prev = a; g_watch.left = 60; g_watch.age = 0; g_watch.active = true;
}

int GPObjRunOp(const GPObjReq& q) {
    if (GetCurrentThreadId() != g_mainTid || GameFlowId() != 3) { GPLogNow("object %s refused: not in the TICK drain", GPObjOpName(q.op)); return 0; }
    char out[176];
    WState b, a;
    const bool haveB = ReadWSEH(q.ref, &b) != 0;
    const int r = RunCoreSEH(q, out, sizeof(out));
    if (r == 2) return 2;
    const bool haveA = haveB && ReadWSEH(q.ref, &a) != 0;
    const int n = ++g_opSerial;
    OLog("#%d %s %s#%u: %s", n, GPObjOpName(q.op), GPTrigTypeName(GPTrigTypeFromVt(q.ref.tVt)), (unsigned)q.ref.idx, out);
    GPLogFlush();
    // v9.4: the MCP caller's structured outcome (RunCore's refusal texts start with "refused" / "BLOCKED"; v1.6: the TICK's
    // own two-click re-check "refused: ... needs the confirm" = confirm_required -32002, like an unconfirmed button click)
    const bool refusedRun = !strncmp(out, "refused", 7) || !strncmp(out, "BLOCKED", 7) || strstr(out, " dropped: ") || strstr(out, "aborted");
    GPRpcSetOutcome(!refusedRun ? 0 : (!strncmp(out, "refused", 7) && strstr(out, "needs the confirm")) ? -32002 : -32006, out);
    if (haveA) {
        char d[176];
        if (DiffW(b, a, d, sizeof(d))) OLog("   now: %s", d);
        g_watch.ref = q.ref; g_watch.prev = a; g_watch.left = 60; g_watch.age = 0; g_watch.active = true;
    }
    g_deferT = 0;
    return 0;
}

// ============================================================================================
// v1.4 Experimental actions (Settings [Target] ExperimentalActions, off by default). Not runtime-tested.
//   * Revive / Respawn are one multi-tick job (g_xj, one at a time) stepped by GPObjTick after the drain: each step
//     re-resolves the trigger, re-checks the toggle, the gate and the hard gates from live memory, and sends at most one
//     message per tick through the same SendMessage copy (SendNow) and limiter as the Messages section.
//   * Variants come from engine data only, re-derived in the TICK before the write (XVariants):
//     - liquids: the switch SetWeaponised uses (0x53FFB0: subtype imm32, base 0x7D000000 + 0/1/2, scan ids), d6;
//     - skins: classes whose vt[1] is the d8 skin preloader 0x42F8A0 (MO_Human); values = 0 (class skin) and the d8 of
//       the other placed triggers of that class in this level (preloaded by them, so no load hitch);
//     - classes: MO_ classes with the same trigger size and the same msc_chrctr skin + anim files (vt[18] charId), e.g.
//       EggFan / EggFanMoving / FlyingEggFan. The swap writes [t], +0xFC, +0x104 while the trigger has no body; slots
//       that the new class labels differently (gpig_objcat.h slot labels) are reset to 0 = its default.
//   * Hard blocks (crash sites only): the GateCheck rows for 0x75 / 0x21 (squad-bound class without its squad, also
//     for the class a swap would spawn, and every id but 0x21 / 0x11D / 0x11E while it is disabled without a body: the
//     id clears gf bit0 and the engine's own wake builds the body; player body), dead / runtime-created / template triggers (the messages would
//     not reach this one trigger), the engine's own 0x75 guards are waited for, not forced.
//   * v1.6 (msg 0x79 fix, verified static 2026-11-10): Respawn = 0x21 (body deleted, gf bit0 set: the wake 0x42E970 returns
//     3, nothing respawns, nothing stored) -> body gone (sweep 0x60BE55 runs after UpdateTriggers, same frame) -> write ->
//     stored 2 cleared -> 0xBB (clears gf bit0 via 0x42FCD3 + latch 0x1800: the same frame's wake spawns the new variant)
//     -> 0x75 only if that wake did not (out of range / zone). Was 0x79, which the engine undoes at once (see the header).
// ============================================================================================
static const DWORD kHumanVt1 = 0x0042F8A0;                              // MO_Human vt[1] (D_HumanVt1): d8 skin preload
static const DWORD kLiqSubImm = 0x0053FFB6, kLiqBaseImm = 0x0053FFC3;   // E_BlenderLiquidScan immediates
static const DWORD kLiqScanImm[3] = {0x0053FFE2, 0x0053FFDB, 0x0053FFD4}; // scan id of liquid base + 0 / + 1 / + 2
struct XVar { int kind; DWORD val; int arg0; DWORD arg1; bool current; const char* why; char label[48]; char note[112]; };
enum { XV_MAX = 16 };

static bool SkinValid(DWORD v) { return (v & 0xFFFF0000) == 0x01C00000 && (v & 0xFFFF) != 0; } // 0x42E6C0
static const char* LiquidName(DWORD scan) { // display names of the scan ids the engine picks (msc_scan texts)
    switch (scan) { case 0x422000BB: return "Oil"; case 0x422000BD: return "Radioactive"; case 0x422000BC: return "Glue"; }
    return NULL;
}
struct SkinCtx { DWORD skin[8]; WORD idx[8]; int n; };
static bool SkinVisitor(DWORD x, void* ctx) { // caller holds SEH (GPWalkLiveTriggers)
    SkinCtx* c = (SkinCtx*)ctx;
    const int ty = GPTrigTypeFromVt(Rd(x));
    if (ty < 0 || Rd(x + 0xFC) != (DWORD)ty || Rd(Rd(x) + 4) != kHumanVt1) return true;
    const DWORD d8 = Rd(x + 0x2C);
    if (!SkinValid(d8)) return true;
    for (int k = 0; k < c->n; k++) if (c->skin[k] == d8) return true;
    c->skin[c->n] = d8; c->idx[c->n] = Rw(x + 0x134); c->n++;
    return c->n < 8;
}
static const GPOCSlotLabel* ClassSlotLabel(DWORD typeIdx, int slot) { // the class's own label rows only
    for (size_t i = 0; i < sizeof(kGPOCSlotLabels) / sizeof(kGPOCSlotLabels[0]); i++)
        if (kGPOCSlotLabels[i].cls == typeIdx && kGPOCSlotLabels[i].slot == slot) return &kGPOCSlotLabels[i];
    return NULL;
}

// Variants of trigger t (type ty, gpig_objcat.h class cls). Caller holds an SEH frame. why = hard block (crash site).
static int XVariants(DWORD t, int ty, int cls, XVar* out, int max) {
    int n = 0;
    if (!GPIsMOType(ty) || cls < 0) return 0;
    const DWORD vt = Rd(t), sub = Rd(t + 0x104);
    // 1. liquid: the engine's own switch in SetWeaponised (subtype compare, base, three scan ids)
    if (GPSigOk("E_BlenderLiquidScan") && sub == Rd(kLiqSubImm)) {
        const DWORD base = Rd(kLiqBaseImm), cur = Rd(t + 0x24);
        for (int k = 0; k < 3 && n < max; k++) {
            XVar& v = out[n++];
            memset(&v, 0, sizeof(v));
            v.kind = GPXV_SLOT; v.arg0 = 6; v.val = base + (DWORD)k; v.current = cur == v.val;
            const DWORD scan = Rd(kLiqScanImm[k]);
            const char* nm = LiquidName(scan);
            if (nm) _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "%s", nm); // <= 15 chars: GPObjReq.name
            else _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "liquid %d", k);
            _snprintf_s(v.note, sizeof(v.note), _TRUNCATE, "liquid d6 = 0x%08X (scan 0x%08X); attacks and puddles follow it after the respawn", v.val, scan);
        }
    }
    // 2. skin override d8: classes whose vt[1] is the d8 preloader; values from the other placed ones of this level
    if (GPSigOk("D_HumanVt1") && GPSigOk("E_HumanSkinGet") && GPSigOk("E_HumanSkinLoad") && Rd(vt + 4) == kHumanVt1 && n < max) {
        const DWORD cur = Rd(t + 0x2C);
        XVar& v = out[n++];
        memset(&v, 0, sizeof(v));
        v.kind = GPXV_SLOT; v.arg0 = 8; v.val = 0; v.current = !SkinValid(cur);
        strcpy_s(v.label, sizeof(v.label), "class skin");
        strcpy_s(v.note, sizeof(v.note), "d8 = 0: the skin of its msc_chrctr row");
        SkinCtx c;
        memset(&c, 0, sizeof(c));
        GPWalkLiveTriggers(SkinVisitor, &c);
        for (int k = 0; k < c.n && n < max; k++) {
            XVar& w = out[n++];
            memset(&w, 0, sizeof(w));
            w.kind = GPXV_SLOT; w.arg0 = 8; w.val = c.skin[k]; w.current = cur == c.skin[k];
            _snprintf_s(w.label, sizeof(w.label), _TRUNCATE, "skin %08X", c.skin[k]);
            _snprintf_s(w.note, sizeof(w.note), _TRUNCATE, "d8 = 0x%08X, as #%u in this level (already loaded)", c.skin[k], (unsigned)c.idx[k]);
        }
    }
    // 3. classes with the same model files and trigger size (the spawn path reads vt[17] / vt[18], 0x42D9C0)
    DWORD cid, skin, anim;
    if (GPEnemyVtFiles(vt, &cid, &skin, &anim) && skin) {
        const WORD size = kGPOCClasses[cls].size;
        for (int i = 0; i < kGPOCClassN && n < max; i++) {
            const GPOCClass& c = kGPOCClasses[i];
            if (c.vt == vt || !(c.flags & GPOCC_MO) || c.typeHash != 0x1E000002u || c.size != size || !GPIsMOType((int)c.typeIdx)) continue;
            DWORD c2, s2, a2;
            if (!GPEnemyVtFiles(c.vt, &c2, &s2, &a2) || s2 != skin || a2 != anim) continue;
            XVar& v = out[n++];
            memset(&v, 0, sizeof(v));
            v.kind = GPXV_CLASS; v.val = c.vt; v.arg0 = (int)c.typeIdx; v.arg1 = c.subHash;
            _snprintf_s(v.label, sizeof(v.label), _TRUNCATE, "%s", Str(c.name));
            const char* nice = GPEnemyChrName(c2);
            _snprintf_s(v.note, sizeof(v.note), _TRUNCATE, "%s%sclass swap (same model files 0x%08X / 0x%08X); the level reload restores it",
                        nice ? nice : "", nice ? ": " : "", skin, anim);
            if (!g_cOk[i]) v.why = "handler bytes of that class differ from gpig_objcat.h";
            else if (!GPSigOk("E_SpawnCharacter")) v.why = "signature E_SpawnCharacter mismatch";
            else if (ParentGateBad(t, (int)c.typeIdx)) v.why = "squad-bound class without its squad parent (or Zombie without a parent): unchecked pointer (crash)";
        }
    }
    return n;
}

// TICK: the requested variant must still be derivable, not blocked, and (unless 'none') not the current one
static const char* XVariantCheck(const GPObjReq& q, DWORD t, int ty, int cls, bool allowCurrent) {
    if (q.a == GPXV_NONE) return NULL;
    static XVar v[XV_MAX]; // TICK scratch (main thread)
    const int n = XVariants(t, ty, cls, v, XV_MAX);
    for (int i = 0; i < n; i++) {
        if (v[i].kind != (int)q.a || v[i].val != q.b || v[i].arg0 != q.args[0] || (q.a == GPXV_CLASS && v[i].arg1 != (DWORD)q.args[1])) continue;
        if (v[i].why) return v[i].why;
        if (v[i].current && !allowCurrent) return "it is already that variant";
        return NULL;
    }
    return "variant no longer derivable from engine data (class, files or signatures changed)";
}

enum { XK_REVIVE = 1, XK_RESPAWN };
enum { XP_DESPAWN = 1, XP_WAITGONE, XP_WRITE, XP_CLEAR, XP_BB, XP_SPAWN, XP_VERIFY };
// lockSerial: GPLock.serial when the job started (fix step: XEnd re-takes the lock only after exactly one change since,
// the engine dropping it with the body; a user Release cancels the job, a user re-lock elsewhere keeps the new lock)
// v1.6: disabled = our 0x21 left gf bit0 set and no 0xBB has cleared it yet (a job that ends then strands the enemy:
// XStranded logs how to bring it back); oldBody = the body 0x21 deleted (only it may still be there, pending delete).
struct XJob { bool active, relock, disabled; int kind, phase, serial, tries; GPObjReq q; DWORD tStart, tPhase, lockSerial, oldBody; char what[64]; };
static XJob g_xj;
static char g_xjDesc[160];
// ---- v9.5 enemy begin: F12 job events carry what happened ----
// Every end of the job (XEnd, cancel, exception, stop) records its result and raises g_xjEndSeq (GPObjXJobInfo, EventsPresent).
static DWORD g_xjEndSeq = 0;
static char g_xjResult[160] = "";
static void XRecordEnd(const char* what) {
    _snprintf_s(g_xjResult, sizeof(g_xjResult), _TRUNCATE, "x#%d %s on #%u: %s", g_xj.serial, g_xj.what, (unsigned)g_xj.q.ref.idx, what);
    g_xjEndSeq++;
}
// ---- v9.5 enemy end ----

static const char* XPhaseName(int p) {
    switch (p) {
    case XP_DESPAWN: return "despawn (0x21)"; case XP_WAITGONE: return "waiting for the body to go"; case XP_WRITE: return "variant write";
    case XP_CLEAR: return "stored state"; case XP_BB: return "allow respawn (0xBB)"; case XP_SPAWN: return "spawn now (0x75)";
    case XP_VERIFY: return "waiting for the body";
    }
    return "?";
}
static void XPhase(int p) { g_xj.phase = p; g_xj.tPhase = GetTickCount(); }
static DWORD XElapsed() { return GetTickCount() - g_xj.tPhase; }

// v1.6: the job ends after its 0x21 and before its 0xBB: the enemy stays despawned and disabled (gf bit0; the wake
// 0x42E970 refuses it) until something re-enables it. Log line only (no engine write outside the TICK steps).
static void XStranded() {
    if (!g_xj.disabled) return;
    g_xj.disabled = false;
    OLog("   x: #%u stays despawned and disabled (0x21 set gf bit0, nothing stored): Messages 0xBB or 0x22 lets the wake "
         "spawn it again (in range), Revive also clears its stored state; a level reload restores it", (unsigned)g_xj.q.ref.idx);
}

static void XEnd(bool relock, const char* fmt, ...) {
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OLog("x#%d %s %s#%u: %s (%.1f s)", g_xj.serial, g_xj.what, GPTrigTypeName(GPTrigTypeFromVt(g_xj.q.ref.tVt)), (unsigned)g_xj.q.ref.idx, line,
         (GetTickCount() - g_xj.tStart) / 1000.0f);
    XStranded();
    GPLogFlush();
    XRecordEnd(line); // v9.5 F12
    g_xj.active = false;
    if (relock && g_xj.relock) { // the MO lock drops while the body is gone (gpig_highlight.cpp): take it back
        GPLock lk;                // (only that engine drop: never after a user Release or a user lock elsewhere)
        const bool have = GPLockGet(&lk);
        if (have ? lk.t == g_xj.q.ref.t : lk.serial == g_xj.lockSerial + 1) GPLockSet(g_xj.q.ref.t, NULL);
    }
}

static bool XSendStep(DWORD t, DWORD msg, int* r, const char* what) { // false = wait (or the job ended)
    char gb[200];
    const char* why = LiveGateAll(t, msg, gb, sizeof(gb));
    if (why) { XEnd(true, "BLOCKED before %s: %s", what, why); return false; }
    if (MsgTaken(t) || OnMsgBusy(t)) {
        if (XElapsed() > 3000) XEnd(true, "ABORTED: %s not sent for 3 s (this tick's message slot / onmessage thread busy)", what);
        return false;
    }
    const int sr = SendNow(t, msg, r);
    if (sr) { XEnd(true, "ABORTED at %s: %s", what, sr == 1 ? "trigger dead (dropped, 0x46D66D)" : "vt[7] is not code"); return false; }
    MsgTake(t);
    NoteSend(t, msg, *r);
    return true;
}

static void XWriteVariant(DWORD t, int ty, int cls) { // XP_WRITE (no body): may end the job
    const GPObjReq& q = g_xj.q;
    if (q.a == GPXV_NONE) { OLog("   x: no variant (same class and data)"); return; }
    const char* why = XVariantCheck(q, t, ty, cls, true);
    if (why) { XEnd(true, "ABORTED before the write: %s", why); return; }
    if (q.a == GPXV_SLOT) {
        if (q.args[0] < 0 || q.args[0] > 15) { XEnd(true, "ABORTED: slot"); return; }
        const DWORD a = t + 0x0C + 4 * (DWORD)q.args[0], old = Rd(a);
        *(volatile DWORD*)a = q.b;
        OLog("   x: %s: d%d 0x%08X -> 0x%08X", q.name, q.args[0], old, Rd(a));
        return;
    }
    // class swap: slots the new class labels differently are reset to 0 (its default), then vtable / type / subtype
    const int ncls = ClassOfVt(q.b);
    if (ncls < 0) { XEnd(true, "ABORTED: class not in gpig_objcat.h"); return; }
    const DWORD oldType = kGPOCClasses[cls].typeIdx, newType = kGPOCClasses[ncls].typeIdx;
    for (int k = 0; k < 16; k++) {
        const GPOCSlotLabel* ln = ClassSlotLabel(newType, k);
        const GPOCSlotLabel* lo = ClassSlotLabel(oldType, k);
        if (!ln || (lo && lo->kind == ln->kind)) continue;
        const DWORD a = t + 0x0C + 4 * (DWORD)k, old = Rd(a);
        if (!old) continue;
        *(volatile DWORD*)a = 0;
        OLog("   x: d%d 0x%08X -> 0 (%s reads it as %s)", k, old, Str(kGPOCClasses[ncls].name), Str(ln->label));
    }
    const DWORD oVt = Rd(t), oFc = Rd(t + 0xFC), oSub = Rd(t + 0x104);
    *(volatile DWORD*)(t + 0x104) = (DWORD)q.args[1];
    *(volatile DWORD*)(t + 0xFC) = newType;
    *(volatile DWORD*)t = q.b;
    g_xj.q.ref.tVt = q.b; g_xj.q.ref.sub = (DWORD)q.args[1]; // the job's fingerprint follows the swap
    if (g_watch.active && g_watch.ref.t == t) { g_watch.ref.tVt = q.b; g_watch.ref.sub = (DWORD)q.args[1]; } // and the 60-tick watch
    OLog("   x: class %s -> %s (vtable 0x%08X -> 0x%08X, +0xFC %u -> %u, +0x104 0x%08X -> 0x%08X)", Str(kGPOCClasses[cls].name),
         Str(kGPOCClasses[ncls].name), oVt, Rd(t), oFc, Rd(t + 0xFC), oSub, Rd(t + 0x104));
}

static void XStep() { // caller holds SEH; TICK body after the drain (GPObjTick)
    int ty = -1;
    const char* why;
    if (!ProxyCfg()->experimentalActions) { XEnd(true, "STOPPED: Experimental actions switched off"); return; }
    if (!GPFeatureOk(GF_EXP_ACTIONS)) { XEnd(true, "STOPPED: %s", GPFeatureWhy(GF_EXP_ACTIONS)); return; }
    if ((why = Resolve(g_xj.q.ref, false, &ty)) != NULL) { g_xj.disabled = false; XEnd(false, "ABORTED: %s", why); return; } // trigger gone: nothing stranded
    if (GetTickCount() - g_xj.tStart > 20000) { XEnd(true, "ABORTED: 20 s safety limit in phase %s", XPhaseName(g_xj.phase)); return; }
    const DWORD t = g_xj.q.ref.t;
    const int cls = ClassOfVt(Rd(t));
    for (int guard = 0; guard < 8 && g_xj.active; guard++) {
        switch (g_xj.phase) {
        case XP_DESPAWN: { // v1.6: 0x21, not 0x79 (0x79 leaves gf bit0 clear: the same frame's wake respawns the old variant)
            const DWORD body = Rd(t + 0xE8);
            if (!body) { XPhase(XP_WAITGONE); continue; }
            int r = 0;
            if (!XSendStep(t, kMsg | 0x21, &r, "0x21")) return;
            g_xj.disabled = (Rd(t + 0x10C) & 1) != 0; // 0x42FD07; the wake 0x42E970 refuses it until our 0xBB
            g_xj.oldBody = body;
            OLog("   x: 0x21 despawn -> r = %d (%s), gf 0x%X (bit0 %s), state 0x%08X; waiting for the body to go", r, RText(r),
                 Rd(t + 0x10C), g_xj.disabled ? "set: stays asleep" : "CLEAR: the wake may respawn it", Rd(t + 0x110));
            XPhase(XP_WAITGONE);
            return; // the deferred-delete sweep (0x60BE55, after UpdateTriggers) frees the body later this frame
        }
        case XP_WAITGONE: {
            const DWORD it = Rd(t + 0xE8);
            if (!it) { OLog("   x: body gone after %.1f s", XElapsed() / 1000.0f); XPhase(g_xj.kind == XK_RESPAWN ? XP_WRITE : XP_CLEAR); continue; }
            // v1.6: after our 0x21 the only body that may still be here is the old one, pending delete (item+0x10 bit 0x10).
            // Any other body = something re-enabled the trigger (every message clears gf bit0, 0x42FCD3) and its wake
            // spawned a new one: the variant must not be written under it.
            if (g_xj.oldBody && (it != g_xj.oldBody || !(Rw(it + 0x10) & 0x10))) {
                g_xj.disabled = false; // enabled again by whoever sent that message
                XEnd(true, "ABORTED: a new body 0x%08X replaced 0x%08X before the write (another message re-enabled it, gf 0x%X): "
                           "nothing written", it, g_xj.oldBody, Rd(t + 0x10C));
                return;
            }
            if (XElapsed() > 10000) { XEnd(true, "ABORTED: the body is still there after 10 s (item+0x10 = 0x%04X)", Rw(it + 0x10)); return; }
            return;
        }
        case XP_WRITE:
            XWriteVariant(t, ty, cls);
            if (!g_xj.active) return;
            XPhase(XP_CLEAR);
            continue;
        case XP_CLEAR: { // Revive: any stored value -> 0; Respawn: only 2 (dead), a weaponised 1 is kept
            const DWORD key = Rd(t + 0x18);
            if (!KeyValid(key)) OLog("   x: no persistence key (d3 0x%08X): nothing stored", key);
            else {
                const int sv = ObjStateRead(key);
                if (sv > 0 && (g_xj.kind == XK_REVIVE || sv == 2)) {
                    GameObjStateSet((void*)kObjTable, 0, key, 0);
                    OLog("   x: stored state (key 0x%08X) %d -> %d", key, sv, ObjStateRead(key));
                } else OLog("   x: stored state (key 0x%08X) %d kept", key, sv);
            }
            XPhase(XP_BB);
            continue;
        }
        case XP_BB: {
            int r = 0;
            if (!XSendStep(t, kMsg | 0xBB, &r, "0xBB")) return;
            g_xj.disabled = false; // 0xBB cleared gf bit0 too (0x42FCD3): this frame's wake may spawn it
            OLog("   x: 0xBB allow respawn -> r = %d; state 0x%08X, gf 0x%X", r, Rd(t + 0x110), Rd(t + 0x10C));
            XPhase(XP_SPAWN);
            return;
        }
        case XP_SPAWN: { // the engine's own 0x75 guards (0x42FD63): no 0x800, no body, asleep
            const DWORD st = Rd(t + 0x110);
            if (Rd(t + 0xE8)) { OLog("   x: spawned by its own wake (vt[6]) before 0x75"); XPhase(XP_VERIFY); continue; }
            if (st & 0x800) {
                if (++g_xj.tries > 3) { XEnd(true, "ABORTED: the no-spawn latch 0x800 keeps coming back"); return; }
                XPhase(XP_BB);
                return;
            }
            if (st & 1) {
                if (XElapsed() > 1500) XEnd(true, "ABORTED: awake without a body: the engine ignores 0x75 then (0x42FD82)");
                return;
            }
            int r = 0;
            if (!XSendStep(t, kMsg | 0x75, &r, "0x75")) return;
            OLog("   x: 0x75 spawn now -> r = %d (%s)", r, RText(r));
            XPhase(XP_VERIFY);
            return;
        }
        case XP_VERIFY: {
            const DWORD it = Rd(t + 0xE8);
            if (it >= 0x10000 && Rd(it + 0x14C) == t) {
                const DWORD h = Rd(it + 0x144);
                const bool en = h && CIKindOf(CIOfVt(Rd(h)), kCI_Enemy);
                const DWORD key = Rd(t + 0x18);
                if (en) XEnd(true, "done: body 0x%08X, weaponised h+0x695 = %u, stored %d", it, Rb(h + 0x695), KeyValid(key) ? ObjStateRead(key) : -1);
                else XEnd(true, "done: body 0x%08X, stored %d", it, KeyValid(key) ? ObjStateRead(key) : -1);
                return;
            }
            if (XElapsed() > 2500) { XEnd(true, "no body 2.5 s after 0x75: out of range / zone, or the class refused to spawn"); return; }
            return;
        }
        default:
            XEnd(true, "ABORTED: phase %d", g_xj.phase);
            return;
        }
    }
}

static void XStepSEH() {
    g_chkDepth = 0;
    __try {
        XStep();
    } __except (GPSehCapture(GetExceptionInformation(), g_runSeh)) {
        XRecordEnd("aborted: exception"); // v9.5 F12
        g_xj.active = false;
        char ex[160], b[240];
        GPSehDescribe(g_runSeh, ex, sizeof(ex));
        const bool own = g_chkDepth > 0;
        g_chkDepth = 0;
        _snprintf_s(b, sizeof(b), _TRUNCATE, "x#%d %s #%u raised an exception in phase %s and was aborted (%s)%s", g_xj.serial, g_xj.what,
                    (unsigned)g_xj.q.ref.idx, XPhaseName(g_xj.phase), ex,
                    own ? ": in GPigMAN's own read-only checks, no engine call in progress" : ": not recovered, reload the level");
        OLog("%s", b);
        if (!own) GPObjAbortNote(b);
        XStranded();
        GPLogFlush();
    }
}

// RunCore OOP_XREVIVE / OOP_XRESPAWN (TICK, caller holds SEH): every start rule from live memory, then the job
static int XStart(const GPObjReq& q, int ty, int cls, char* out, size_t cap) {
    const DWORD t = q.ref.t;
    char gb[200];
    const char* why = NULL;
    const DWORD st = Rd(t + 0x110), it = Rd(t + 0xE8);
    if (!ProxyCfg()->experimentalActions) why = "Experimental actions are off (Settings > Target)";
    else if (!GPFeatureOk(GF_EXP_ACTIONS)) why = GPFeatureWhy(GF_EXP_ACTIONS);
    else if (!(q.flags & GPOQ_CONFIRMED)) why = "needs the two-click confirm";
    else if (g_xj.active) why = "another experimental action is running";
    else if (!ClassHasHandler(cls, g_hMO) || !GPIsMOType(ty)) why = "MO_ triggers only (0x21 / 0xBB / 0x75 are MO message cases)";
    else if (Rd(t + 0xFC) != (DWORD)ty || (st & 0x80000)) why = "runtime-created: once bodyless it is reaped (0x46D4C0), never respawned";
    else if (Rb(t + 0x144)) why = "spawn template: the messages would go to all its clones (0x42FC3E)";
    else if (q.op == OOP_XREVIVE && it >= 0x10000 && !(Rw(it + 0x10) & 0x10)) {
        const DWORD h = Rd(it + 0x144), tasks = h ? Rd(h + 0x4EC) : 0, di = Rd(kIdxDeathTask);
        if (!(tasks && di < 256 && Rd(tasks + 4 * di))) why = "it is alive (has a body): use Respawn";
    }
    if (!why && q.op == OOP_XRESPAWN && it) why = LiveGateAll(t, kMsg | 0x21, gb, sizeof(gb)); // v1.6: the despawn is 0x21
    if (!why && q.a != GPXV_CLASS) why = LiveGateAll(t, kMsg | 0x75, gb, sizeof(gb)); // a class swap is re-gated at its write
    if (!why && q.op == OOP_XRESPAWN) why = XVariantCheck(q, t, ty, cls, false);
    if (why) { _snprintf_s(out, cap, _TRUNCATE, "refused: %s", why); return 0; }
    memset(&g_xj, 0, sizeof(g_xj));
    g_xj.q = q;
    g_xj.kind = q.op == OOP_XREVIVE ? XK_REVIVE : XK_RESPAWN;
    g_xj.serial = g_opSerial + 1; // the request's own log line gets this number (GPObjRunOp)
    g_xj.tStart = GetTickCount();
    GPLock lk;
    g_xj.relock = GPLockGet(&lk) && lk.t == t;
    g_xj.lockSerial = lk.serial;
    if (g_xj.kind == XK_REVIVE) strcpy_s(g_xj.what, sizeof(g_xj.what), "Revive");
    else if (q.a == GPXV_NONE) strcpy_s(g_xj.what, sizeof(g_xj.what), "Respawn");
    else _snprintf_s(g_xj.what, sizeof(g_xj.what), _TRUNCATE, "Respawn as %.40s", q.name);
    XPhase(g_xj.kind == XK_REVIVE ? XP_WAITGONE : XP_DESPAWN);
    g_xj.active = true;
    _snprintf_s(out, cap, _TRUNCATE, "x#%d %s started: %s", g_xj.serial, g_xj.what,
                g_xj.kind == XK_REVIVE ? "(body gone) -> stored -> 0xBB -> 0x75" : "0x21 -> body gone -> write -> stored 2 -> 0xBB -> 0x75");
    return 0;
}

const char* GPObjXPending() {
    if (!g_xj.active) return "";
    _snprintf_s(g_xjDesc, sizeof(g_xjDesc), _TRUNCATE, "x#%d %s on #%u: %s (%.1f s)", g_xj.serial, g_xj.what, (unsigned)g_xj.q.ref.idx,
                XPhaseName(g_xj.phase), (GetTickCount() - g_xj.tStart) / 1000.0f);
    return g_xjDesc;
}

// v9.5 F12 job events: the running phase without the elapsed time + the last result (EventsPresent)
void GPObjXJobInfo(GPJobInfo* o) {
    memset(o, 0, sizeof(*o));
    o->active = g_xj.active;
    o->endSeq = g_xjEndSeq;
    if (g_xj.active) _snprintf_s(o->phase, sizeof(o->phase), _TRUNCATE, "x#%d %s on #%u: %s", g_xj.serial, g_xj.what, (unsigned)g_xj.q.ref.idx, XPhaseName(g_xj.phase));
    strcpy_s(o->result, sizeof(o->result), g_xjResult);
}

bool GPObjXCancel(DWORD t, const char* by) { // t = 0: any job; else only a job on that trigger (Release)
    if (GetCurrentThreadId() != g_mainTid || !g_xj.active || (t && g_xj.q.ref.t != t)) return false;
    OLog("x#%d %s #%u cancelled by %s in phase %s", g_xj.serial, g_xj.what, (unsigned)g_xj.q.ref.idx, by ? by : "the user", XPhaseName(g_xj.phase));
    XStranded(); // v1.6: cancelled between its 0x21 and its 0xBB
    GPLogFlush();
    { char cb[100]; _snprintf_s(cb, sizeof(cb), _TRUNCATE, "cancelled by %s in phase %s", by ? by : "the user", XPhaseName(g_xj.phase)); XRecordEnd(cb); } // v9.5 F12
    g_xj.active = false;
    return true;
}

void GPObjLogLine(const char* fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OLog("%s", line);
}
// ---- v9.5 fix begin ---- the same with the gforce_fix.log tag of the caller ("spawn: ..."): one log line per Action log line
void GPObjLogLineTag(const char* tag, const char* fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OLogPut(line, false, tag && tag[0] ? tag : "object");
}
// ---- v9.5 fix end ----

// ---- v9.5 misc begin ---- gpig_rpc.cpp: the MCP link's own audit lines (source mcp, not mirrored to gforce_fix.log)
void GPObjLogAudit(const char* fmt, ...) {
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    OLogPut(line, true);
}
// ---- v9.5 misc end ----

static bool XActive() { return g_xj.active; }
static void XStopAbort() {
    if (!g_xj.active) return;
    XStranded();
    XRecordEnd("stopped: an engine call was aborted on this level");
    g_xj.active = false;
    OLog("x#%d %s #%u stopped: an engine call was aborted on this level (reload the level)", g_xj.serial, g_xj.what, (unsigned)g_xj.q.ref.idx);
}
static void XStop() { if (g_xj.active) { XStranded(); XRecordEnd("stopped: the TICK body raised an exception"); } g_xj.active = false; } // v1.6: the stranded note on the fault path too; v9.5 F12: the result

// ============================================================================================
// UI (overlay frame). Reads only the snapshot; every button queues a GPObjReq.
// ============================================================================================
static const char* FeatWhy(const OSnap& o, int f) {
    if (!GPFeatureOk(f)) return GPFeatureWhy(f);
    if (o.flow != 3) return "only while playing (game flow 3): close the visor / pause";
    return "";
}
static void ReqInit(GPObjReq* q, const OSnap& o, int op) {
    memset(q, 0, sizeof(*q));
    q->ref = o.ref; q->op = op; q->item = o.item; q->h = o.h; q->s = o.s;
    q->via = o.ref.t; // v1.5 lock rule: requests come from the locked trigger's panel
}
static int LastR(DWORD t, DWORD msg) {
    for (int i = g_sendResN - 1; i >= 0 && i >= g_sendResN - 16; i--) { const SendRes& r = g_sendRes[i % 16]; if (r.t == t && r.msg == msg) return r.r; }
    return -100;
}
static const char* PredR(BYTE m) {
    switch (m) { case 0: return "?"; case 0x2: return "1"; case 0x4: return "2"; case 0x8: return "3"; case 0x6: return "1/2"; case 0xA: return "1/3"; case 0xC: return "2/3"; }
    return "1/2/3";
}

// Snapshot copy of LiveGateAll (same GateFactsOf / GateCheck; UI disables, the TICK re-checks from live memory).
static bool IsTemplateMO(const OSnap& o) { return o.b144 && ClassHasHandler(o.cls, g_hMO); } // 0x42FC34
static const char* SnapGate(const OSnap& o, DWORD msg, char* buf, size_t cap) {
    if (AbortWhy(buf, cap)) return buf;
    if (o.gatesErr && (GatedId(msg) || (CsStartId(msg) && o.cls >= 0 && kGPOCClasses[o.cls].slot[0] == kCsVt7))) { strcpy_s(buf, cap, "hard-gate facts unreadable this frame (exception)"); return buf; }
    const char* g = GateCheck(o.gSelf, msg);
    if (g) { _snprintf_s(buf, cap, _TRUNCATE, "hard-blocked: %s", g); return buf; }
    if (o.clonesUnchecked && GatedId(msg)) { _snprintf_s(buf, cap, _TRUNCATE, "hard-blocked: template with %d clones (too many to check)", o.nClones); return buf; }
    if ((g = GateCheck(o.gClones, msg)) != NULL) { _snprintf_s(buf, cap, _TRUNCATE, "hard-blocked (a template clone, 0x42FC9D): %s", g); return buf; }
    return NULL;
}
static const OCase* CaseOf(DWORD msg) {
    if (!g_oa.valid) return NULL;
    for (int i = 0; i < g_oa.nCases; i++) if (!g_oa.c[i].any && g_oa.c[i].msg == msg) return &g_oa.c[i];
    return NULL;
}
static const OCase* CaseAny() {
    if (!g_oa.valid) return NULL;
    for (int i = 0; i < g_oa.nCases; i++) if (g_oa.c[i].any) return &g_oa.c[i];
    return NULL;
}
// tags that make this send two-click on this instance (design "Tags -> UI"), incl. the runtime ones
static GPTags ConfirmHits(const OSnap& o, GPTags tags, DWORD id16) {
    GPTags hit = tags & kGPTagsTwoClick;
    if ((tags & GPT_PERSISTS) && o.keyValid) hit |= GPT_PERSISTS;
    if ((tags & GPT_CUE) && o.keyValid) hit |= GPT_PERSISTS;
    if (id16 >= 3 && id16 <= 12 && o.b137 != 0 && (o.isBS || (o.cls >= 0 && (kGPOCClasses[o.cls].flags & GPOCC_CUES)))) hit |= GPT_REPLAYS;
    if ((tags & GPT_REPLAYS) && o.b137 != 0) hit |= GPT_REPLAYS;
    if (g_oa.valid && g_oa.relayAny && !(tags & GPT_NOBASE)) hit |= GPT_RELAY_ANY;
    if ((tags & GPT_PROGRESSION) || (o.progClass && !(tags & (GPT_QUERY | GPT_NOP)))) hit |= GPT_PROGRESSION;
    if (o.progLinks && ((tags & GPT_LINKS) || (g_oa.valid && g_oa.relayAny))) hit |= GPT_PROGRESSION; // relays to a gate tier
    if (IsTemplateMO(o)) hit |= GPT_MASS;                                       // 0x42FC87: re-sent to every clone
    if (o.counter && id16 != 0x53 && id16 != 0x64) hit |= GPT_COUNTS;           // 0x440EA0: any other id counts +1
    return hit;
}

struct SendView { DWORD msg; int row; const char* label; GPTags tags, hitBits; int conf; const char* block; bool need, counts; char gate[240]; char hits[200]; };
static void ViewSend(const OSnap& o, DWORD msg, int row, const char* labelOverride, SendView* v) {
    memset(v, 0, sizeof(*v));
    v->msg = msg; v->row = row;
    const DWORD id16 = msg & 0xFFFF;
    const GPOCRow* R = row >= 0 ? &kGPOCRows[row] : NULL;
    v->label = labelOverride ? labelOverride : R ? Str(R->label) : "";
    v->tags = R ? R->tags : 0;
    v->conf = R ? R->conf : GPC_CONFIRM;
    const OCase* c = (msg >> 16) == 0x4108 ? CaseOf(msg) : NULL;
    if (c) v->tags |= c->tags;
    if (!R) v->tags |= GPT_RAW;
    const char* fw = FeatWhy(o, GF_OBJ_MSGS);
    if (fw[0]) v->block = fw;
    else if (o.cls >= 0 && !o.clsOk && R) v->block = "handler bytes differ from gpig_objcat.h: use the raw send";
    else if (R && R->conf == GPC_BLOCK) v->block = "blocked by the catalog";
    else v->block = SnapGate(o, msg, v->gate, sizeof(v->gate));
    const GPTags hits = ConfirmHits(o, v->tags, id16) | (R ? 0 : GPT_RAW);
    v->hitBits = hits;
    v->counts = (hits & GPT_COUNTS) != 0;
    v->need = v->conf == GPC_CONFIRM || hits != 0;
    TagsText(hits, v->hits, sizeof(v->hits));
}
static void SendTooltip(const OSnap& o, const SendView& v) {
    const GPOCRow* R = v.row >= 0 ? &kGPOCRows[v.row] : NULL;
    char tg[200];
    TagsText(v.tags, tg, sizeof(tg));
    const OCase* c = CaseOf(v.msg);
    const OCase* ca = CaseAny();
    const int lr = LastR(o.ref.t, v.msg);
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
    ImGui::Text("0x%08X  %s", v.msg, v.label);
    if (v.block) ImGui::TextColored(kBad, "%s", v.block);
    if (R) {
        ImGui::Text("status %c   predicted r %s%s", R->status ? R->status : '?', PredR(R->retMask), (R->flags & GPOCR_SCRIPT) ? "   runs onmessage" : "");
        for (int k = 0; k < R->nEff; k++) {
            const GPOCEff& e = kGPOCEff[kGPOCRowEff[R->firstEff + k]];
            static const char* const kLay[] = {"?", "base", "vt9", "class", "ctrl", "data", "note"};
            ImGui::BulletText("%s%s 0x%06X: %s", kLay[e.layer < 7 ? e.layer : 0], e.status == 'I' ? " (inferred)" : "", e.caseVa, Str(e.label));
        }
    } else ImGui::TextColored(kWarn, "Not in this class's catalog rows: raw send (two clicks).");
    if (tg[0]) ImGui::TextColored(kDim, "tags: %s", tg);
    if (c) ImGui::TextColored(kInfo, "instance script: %s", c->text);
    else if (ca && ca->relays) ImGui::TextColored(kWarn, "instance script relays on ANY message: %s", ca->text);
    if (v.counts) ImGui::TextColored(kWarn, "TR_Counter (0x440EA0): this message counts +1 (count +0x137 = %u, fires at d0 = %d; 0x53 = -1, "
                                          "0x64 = reset; nothing while disabled)%s", o.b137, (int)o.d[0], (o.gf & 1) ? ". Disabled now." : "");
    if (IsTemplateMO(o)) ImGui::TextColored(kWarn, "MO template: also re-sent to its %d clone(s) (0x42FC3E)", o.nClones);
    if (v.need) {
        ImGui::TextColored(kWarn, "Two clicks:%s", v.conf == GPC_CONFIRM ? " catalog confirm row" : "");
        TagLines(v.hitBits, kWarn);
    }
    if (o.st & 2) ImGui::TextColored(kDim, "dead: the engine drops it");
    else if (o.cls >= 0 && (kGPOCClasses[o.cls].flags & GPOCC_OB) && !(o.st & 1)) ImGui::TextColored(kDim, "asleep: no script / visual, only the latch");
    if (ClassHasHandler(o.cls, g_hMO) && (v.msg & 0xFFFF) != 0x11D && (v.msg & 0xFFFF) != 0x11E) ImGui::TextColored(kDim, "MO: any message clears the disabled bit (0x42FCD3)");
    if (lr != -100) ImGui::Text("last send: r = %d (%s)", lr, RText(lr));
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
static bool SendButton(const OSnap& o, const SendView& v, const char* label, int key) {
    const bool pressed = GPConfirmButton(label, v.block ? v.block : "", key, o.ref.t, v.need);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) SendTooltip(o, v);
    if (!pressed) return false;
    GPObjReq q;
    ReqInit(&q, o, OOP_SEND);
    q.a = v.msg;
    q.flags = (v.need ? GPOQ_CONFIRMED : 0) | (v.row < 0 ? GPOQ_RAW : 0);
    GPQueueObj(q);
    return true;
}

static void QueueSimple(const OSnap& o, int op, DWORD a, bool confirmed) {
    GPObjReq q;
    ReqInit(&q, o, op);
    q.a = a;
    q.flags = confirmed ? GPOQ_CONFIRMED : 0;
    GPQueueObj(q);
}

// ---- Data editor (v1.5: under Advanced) ----
static int g_edSlot = -1;
static DWORD g_edT = 0, g_edVal = 0;
static float g_edF = 0.0f;
static int g_edI = 0;

static void ValueText(const GPOCSlotLabel* l, DWORD v, const OSnap& o, char* buf, size_t cap) {
    float f;
    memcpy(&f, &v, 4);
    if (!l) { _snprintf_s(buf, cap, _TRUNCATE, "0x%08X", v); return; }
    switch (l->kind) {
    case GPSK_INT: _snprintf_s(buf, cap, _TRUNCATE, "%d", (int)v); break;
    case GPSK_X10M: _snprintf_s(buf, cap, _TRUNCATE, "%d (%.1f m)", (int)v, (int)v * 0.1f); break;
    case GPSK_FLOAT: _snprintf_s(buf, cap, _TRUNCATE, "%g", f); break;
    case GPSK_MSG: _snprintf_s(buf, cap, _TRUNCATE, "0x%08X%s", v, v == kMsg ? " (none)" : ""); break;
    case GPSK_KEY: _snprintf_s(buf, cap, _TRUNCATE, "0x%08X (%s%s)", v, KeyValid(v) ? "valid, stored " : "no persistence",
                               KeyValid(v) ? (o.stored < 0 ? "?" : o.stored == 0 ? "0" : o.stored == 1 ? "1" : o.stored == 2 ? "2" : "n") : ""); break;
    default: _snprintf_s(buf, cap, _TRUNCATE, "0x%08X", v); break;
    }
}

static void DrawData(const OSnap& o) {
    // v1.5: under Advanced, closed by default (design section 3, B9 children closed); one ID per lock kind (MO / other) so
    // each kind keeps its own open state within the session
    const bool mo = GPIsMOType(o.type);
    if (!ImGui::TreeNodeEx(mo ? "Data d0..d15###odatamo" : "Data d0..d15###odata", 0)) return;
    if (g_edT != o.ref.t) g_edSlot = -1;
    if (ImGui::BeginTable("##odatat", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (int k = 0; k < 16; k++) {
            const GPOCSlotLabel* l = SlotLabel(o.cls, o.type, k);
            char vb[64];
            ValueText(l, o.d[k], o, vb, sizeof(vb));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("d%-2d", k);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%s", vb);
            ImGui::TableSetColumnIndex(2);
            char eb[32];
            _snprintf_s(eb, sizeof(eb), _TRUNCATE, "Edit###oed%d", k);
            if (ImGui::SmallButton(eb)) {
                g_edSlot = k; g_edT = o.ref.t; g_edVal = o.d[k]; g_edI = (int)o.d[k];
                memcpy(&g_edF, &o.d[k], 4);
                if (l && l->kind == GPSK_X10M) g_edF = (int)o.d[k] * 0.1f;
            }
            ImGui::TableSetColumnIndex(3);
            if (l) ImGui::TextColored(l->status == 'I' ? kWarn : kDim, "%s%s", Str(l->label), l->status == 'I' ? " (inferred)" : "");
            else ImGui::TextDisabled("-");
        }
        ImGui::EndTable();
    }
    if (g_edSlot >= 0 && g_edT == o.ref.t) {
        const GPOCSlotLabel* l = SlotLabel(o.cls, o.type, g_edSlot);
        const int kind = l ? l->kind : GPSK_HEX;
        ImGui::Text("d%d %s", g_edSlot, l ? Str(l->label) : "(no label: raw)");
        ImGui::SetNextItemWidth(200 * GPOverlayScaleNow());
        DWORD nv = g_edVal;
        if (kind == GPSK_INT) { ImGui::InputInt("##oedi", &g_edI); nv = (DWORD)g_edI; }
        else if (kind == GPSK_X10M) { ImGui::InputFloat("##oedm", &g_edF, 0.1f, 1.0f, "%.1f m"); nv = (DWORD)(int)floorf(g_edF * 10.0f + 0.5f); }
        else if (kind == GPSK_FLOAT) { ImGui::InputFloat("##oedf", &g_edF, 0.0f, 0.0f, "%g"); memcpy(&nv, &g_edF, 4); }
        else { ImGui::InputScalar("##oedh", ImGuiDataType_U32, &g_edVal, NULL, NULL, "%08X", ImGuiInputTextFlags_CharsHexadecimal); nv = g_edVal; }
        ImGui::SameLine();
        const bool need = DataNeedsConfirm(l, o.d[g_edSlot], nv);
        if (GPConfirmButton("Write", FeatWhy(o, GF_OBJ_DATA), 0x50000 + g_edSlot, o.ref.t, need)) {
            GPObjReq q;
            ReqInit(&q, o, OOP_SETDATA);
            q.a = (DWORD)g_edSlot; q.b = nv; q.flags = need ? GPOQ_CONFIRMED : 0;
            GPQueueObj(q);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Writes t+0x%X = 0x%08X in the next in-game tick.%s%s", 0x0C + 4 * g_edSlot, nv,
                              need ? "\nTwo clicks: " : "", need ? (!l ? "unlabelled slot" : (l->flags & GPSL_CONFIRM_RAISE) ? "a larger value (table flag)"
                                                                   : "key / hash / message slot") : "");
        ImGui::SameLine();
        if (ImGui::SmallButton("Close###oedx")) g_edSlot = -1;
    }
    ImGui::TreePop();
}

// ---- Details (v1.5: content of the unified tab's Details header; was the Object header + the Visual readout + the
// Crosshair tab's raw fields). The Level logic line is gone here: the badge sits on the lock row, the chain in Level logic.
static void DrawDetails(const OSnap& o) {
    const char* cn = o.cls >= 0 ? Str(kGPOCClasses[o.cls].name) : GPTrigTypeName(o.type);
    ImGui::Text("%s #%u  type %d  @0x%08X  %.1f m%s", cn, (unsigned)o.ref.idx, o.type, o.ref.t, o.dist,
                o.cls < 0 ? "  (not in gpig_objcat.h)" : !o.clsOk ? "  (handler bytes differ: raw send only)" : "");
    ImGui::Text("state %08X [%s%s%s%s%s%s%s]  gf %08X [%s%s%s%s%s]  last msg %08X", o.st, (o.st & 1) ? "awake" : "asleep",
                (o.st & 2) ? " DEAD" : "", (o.st & 4) ? " output" : "", (o.st & 0x10) ? " on" : "", (o.st & 0x20) ? " off" : "",
                (o.st & 0x800) ? " no-spawn" : "", (o.st & 0x4000) ? " wait-done" : "", o.gf, (o.gf & 1) ? "disabled" : "enabled",
                (o.gf & 2) ? " wake-fire" : "", (o.gf & 4) ? " death-fire" : "", (o.gf & 8) ? " hit-fire" : "", (o.gf & 0x8000) ? " child" : "", o.last);
    ImGui::Text("family %08X  subtype %08X  trig_flags %08X  type index +0xFC %u%s", o.fam, o.ref.sub, o.tf, o.fc,
                o.placed ? "" : "  (runtime-created)");
    ImGui::Text("pos (%.2f, %.2f, %.2f)  parent %08X  gamescript %08X", o.pos[0], o.pos[1], o.pos[2], o.parent, o.s);
    if (o.keySlot >= 0) { // the ONE persistence line of Details (fix step: the enemy readout no longer repeats it)
        const bool moK = GPIsMOType(o.type); // MO_ values: 1 = Saberlized / allied, 2 = dead (DeathMode_Wait)
        ImGui::TextColored(o.keyValid ? kWarn : kDim, "persistence key d%d 0x%08X: %s%s", o.keySlot, o.key,
                           o.keyValid ? "valid, stored " : "none (0x4200xxxx with low16 != 0 needed)",
                           !o.keyValid ? "" : o.stored == 0 ? (moK ? "0 none" : "0") : o.stored == 1 ? (moK ? "1 SABERLIZED" : "1")
                                            : o.stored == 2 ? (moK ? "2 DEAD" : "2") : "?");
    }
    ImGui::TextColored(kDim, "in range %s (d^2 %.1f vs +0xF4 %.1f, first test of 0x4219F0)   parent chain %s", o.inRange ? "yes" : "no", o.rd2, o.rr,
                       o.parent ? (o.chainAwake ? "awake" : "ASLEEP") : "(no parent)");
    if (!o.chainAwake && o.sleeperType >= 0) { ImGui::SameLine(); ImGui::TextColored(kWarn, "at %s #%u: threads do not run", GPTrigTypeName(o.sleeperType), (unsigned)o.sleeperIdx); }
    if (o.body) ImGui::Text("body 0x%08X vt %08X flags 0x%04X  handler %s 0x%08X vt %08X (0x%X)%s%s%s", o.item, o.itemVt, o.itemFlags,
                            o.hName[0] ? o.hName : "?", o.h, o.hVt, o.hSize, o.isBS ? " [BaseScript]" : "", o.isEnemy ? " [Enemy]" : "",
                            o.container ? " [IO_Container]" : "");
    else ImGui::TextColored(kDim, "no body / visual (asleep, out of range, broken or not spawned)%s", o.container ? "  [IO_Container visual]" : "");
    if (IsTemplateMO(o))
        ImGui::TextColored(kWarn, "MO template (+0x144): every message is re-sent to its %d clone(s) (0x42FC3E): two clicks (mass)", o.nClones);
    if (o.counter)
        ImGui::TextColored(kWarn, "TR_Counter: count +0x137 = %u, fires at d0 = %d. Every message counts +1 except 0x53 (-1) and 0x64 (reset); "
                                  "none while disabled (0x440EA0).%s", o.b137, (int)o.d[0], (o.gf & 1) ? " DISABLED now." : "");
    if (o.isBS && ImGui::TreeNode("Visual / animscript###ovis")) { // readout only (v1.5: cues are Messages rows, buttons elsewhere)
        ImGui::Text("label +0x137 = %u   cues %s (h+0x494 bit0)   hit flags h+0x420 = 0x%X   kind +0x124/+0x128 = %08X/%08X", o.b137,
                    (o.bs494 & 1) ? "jump the timeline" : "only set +0x137 and persist", o.bs420, o.k124, o.k128);
        ImGui::Text("wait h+0x4A0 = 0x%08X%s   item+0x10 = 0x%04X%s", o.bs4A0, (o.bs4A0 == 0 || o.bs4A0 == 0xFFFFFFFF || o.bs4A0 == kMsg) ? " (no specific message)" : "",
                    o.itemFlags, (o.itemFlags & 0x400) ? " (script asleep 0x400)" : "");
        for (int k = 0; k < 4; k++) if (o.loopType[k] == 3) ImGui::TextColored(kDim, "RepeatLoop slot %d waits for 0x%08X (h+0x%X)", k, o.loopMsg[k], 0x4E0 + 0x1C * k);
        char cl[96];
        size_t n = 0;
        cl[0] = 0;
        for (int c = 1; c < 10; c++) if (o.cue[c]) Cat(cl, sizeof(cl), &n, "%s%d", n ? " " : "", c);
        ImGui::TextColored(kDim, "defined cue labels: %s (undefined ones jump to time 0; 0x45D560 fills slots 1..9)", n ? cl : "none");
        ImGui::TreePop();
    }
}

// ---- state line (v1.5, F6 for a non-enemy lock): awake | gf | last msg | slot-bit names | opened | key = stored ----
// Bit names of a labelled flags slot (generated kGPOCSlotBits, e.g. CO_Door d6 0x42BB34): set bits by their 'on' name,
// clear ones by their 'off' name if they have one; stateOnly = only GPSB_STATE bits (the picker's State column).
static bool SlotBitMatch(const GPOCSlotBit& b, int cls, int type) {
    return (cls >= 0 && b.cls == kGPOCClasses[cls].typeIdx) || (b.cls == 0xFFFE && GPIsMOType(type)) || b.cls == 0xFFFF;
}
static int SlotBitsText(int cls, int type, const DWORD* d, bool stateOnly, char* buf, size_t cap, size_t* n) {
    int out = 0, lastSlot = -1;
    for (int i = 0; i < kGPOCSlotBitN; i++) {
        const GPOCSlotBit& b = kGPOCSlotBits[i];
        if (!SlotBitMatch(b, cls, type) || (stateOnly && !(b.flags & GPSB_STATE))) continue;
        const bool on = ((d[b.slot] >> b.bit) & 1) != 0;
        const char* nm = on ? Str(b.on) : b.off ? Str(b.off) : "";
        if (!nm[0]) continue;
        if (stateOnly) Cat(buf, cap, n, "%s%s", *n ? ", " : "", nm);
        else if (b.slot != lastSlot) Cat(buf, cap, n, "%sd%u: %s", *n ? " | " : "", (unsigned)b.slot, nm);
        else Cat(buf, cap, n, ", %s", nm);
        lastSlot = b.slot;
        out++;
    }
    return out;
}

// OB_Cutscene / AI_Anchor (vt[7] 0x435D00): residency of the data the start path reads and what 22 / 00 / Wake do with it.
// The same facts gate those sends in the TICK (GateCheck) and the Wake button (RunCore OOP_WAKE).
static void DrawCutsceneLine(const OSnap& o) {
    const GateFacts& f = o.gSelf;
    char w[160], b[320];
    size_t n = 0;
    b[0] = 0;
    if (o.gatesErr) Cat(b, sizeof(b), &n, "cutscene data: unreadable this frame");
    else if (f.csState == CS_READY) Cat(b, sizeof(b), &n, "cutscene data: resident (%u/%u preload entries, file 0x%08X)", (unsigned)f.csDone, (unsigned)f.csTotal, f.csFile);
    else Cat(b, sizeof(b), &n, "cutscene data: %s", CsWhy(f, w, sizeof(w)));
    if (o.gf & 0x800) Cat(b, sizeof(b), &n, " | gf 0x800: no preload at level start (0x423862)");
    const DWORD d1 = o.d[1];
    if (o.item) Cat(b, sizeof(b), &n, " | running (body): 22 / 00 update it, 9C fast-forwards it, Disable (21) ends it");
    else if (f.csStarts) Cat(b, sizeof(b), &n, " | 22 / 00 / Wake start it%s", f.csState == CS_READY ? "" : " (blocked until resident)");
    else if (d1 & 0x80000) Cat(b, sizeof(b), &n, " | d1 bit19: vt[5] takes the camera branch, no cutscene item");
    else if ((o.d[10] & 0xFFFF0000) == 0x42100000 && (o.d[10] & 0xFFFF)) Cat(b, sizeof(b), &n, " | movie id d10 0x%08X: 22 requests the movie, no cutscene item", o.d[10]);
    else if (d1 & 0x10000) Cat(b, sizeof(b), &n, " | played (d1 bit16, kept: d1 bit18 or bit0 set): 22 / 00 do not start it");
    else Cat(b, sizeof(b), &n, " | visual 0x%08X is not a cutscene entry: no item", o.v120);
    ImGui::TextColored(o.gatesErr ? kDim : f.csState == CS_READY ? kGood : f.csStarts ? kWarn : kDim, "%s", b);
}

static void DrawStateLine(const OSnap& o) {
    char b[320];
    size_t n = 0;
    b[0] = 0;
    Cat(b, sizeof(b), &n, "%s%s | gf %08X | last msg ", (o.st & 2) ? "DEAD" : (o.st & 1) ? "awake" : "asleep", (o.gf & 1) ? ", disabled" : "", o.gf);
    if ((o.last >> 16) == 0x4108) Cat(b, sizeof(b), &n, "%02X", (unsigned)(o.last & 0xFFFF));
    else if (o.last) Cat(b, sizeof(b), &n, "%08X", o.last);
    else Cat(b, sizeof(b), &n, "-");
    char bits[160];
    size_t bn = 0;
    bits[0] = 0;
    if (SlotBitsText(o.cls, o.type, o.d, false, bits, sizeof(bits), &bn)) Cat(b, sizeof(b), &n, " | %s", bits);
    if (o.container) Cat(b, sizeof(b), &n, " | %s", o.b137 ? "opened (label != 0)" : "not opened");
    if (o.keyValid) Cat(b, sizeof(b), &n, " | key 0x%08X = %d", o.key, o.stored);
    ImGui::TextColored((o.st & 2) ? kDim : (o.gf & 1) ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", b);
    if (o.gSelf.csClass) DrawCutsceneLine(o);
}

// ---- Actions (quick rows) helpers ----
static DWORD g_lootMask = 0x1FF;

// visual-keyed rows (IO_Container visual 0x0106003A, any owner class) win over a class row with the same kind + id, so
// OB_Static boxes show "Open" instead of the class's generic "cue 1"
static const int kVisQuickN = (int)(sizeof(kGPOCVisQuick) / sizeof(kGPOCVisQuick[0]));
static bool VisRowOn(const OSnap& o, int i) { return o.container && kGPOCVisQuick[i].visual == o.visual; }
static bool VisOverrides(const OSnap& o, const GPOCQuick& q) {
    for (int i = 0; i < kVisQuickN; i++) if (VisRowOn(o, i) && kGPOCVisQuick[i].kind == q.kind && kGPOCVisQuick[i].id == q.id) return true;
    return false;
}

// ---- Actions rows (v1.5: rows of the unified tab's 4-column Actions table; was "Quick actions") ----
// col 0 primary button (150*s), col 1 secondary (110*s, empty here), col 2 tier tag, col 3 parameters + explanation. The
// row set depends only on the class, the visual file and the parent link, so no row appears or vanishes while locked; a
// refused row stays, disabled, with the reason as its tooltip.
static float ColW(float w) { return w * GPOverlayScaleNow(); }

// button text from a catalog label: up to the first ':' / " (" / " -", at most 20 characters (cut at a word when longer)
static void ShortLabel(const char* s, char* out, size_t cap) { // "Open: cue 1 ..." -> "Open"; "unlock (level data 3x)" -> "unlock"
    size_t n = 0;
    while (s[n] && s[n] != ':' && !(s[n] == ' ' && (s[n + 1] == '(' || s[n + 1] == '-')) && n < 20 && n + 1 < cap) { out[n] = s[n]; n++; }
    const bool cut = n >= 20 && s[n] && s[n] != ':' && s[n] != ' ';
    out[n] = 0;
    if (cut) { char* sp = strrchr(out, ' '); if (sp && sp - out >= 8) *sp = 0; }
    if (!out[0]) strcpy_s(out, cap, "Send");
}

static bool SendButtonW(const OSnap& o, const SendView& v, const char* label, int key, float minW) {
    const bool pressed = GPConfirmButton(label, v.block ? v.block : "", key, o.ref.t, v.need, minW);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) SendTooltip(o, v);
    if (!pressed) return false;
    GPObjReq q;
    ReqInit(&q, o, OOP_SEND);
    q.a = v.msg;
    q.flags = (v.need ? GPOQ_CONFIRMED : 0) | (v.row < 0 ? GPOQ_RAW : 0);
    GPQueueObj(q);
    return true;
}

// ---- v9.5 object begin ----
// F7 / F8 / F9 helpers shared by the tab (DrawActionRows, DrawLifecycle) and the MCP export (GPObjActionRows).
// Truncating copy (a CRT strcpy_s that does not fit terminates the game): every string of the v9.5 rows goes through it.
static void Put(char* dst, size_t cap, const char* src) { strncpy_s(dst, cap, src ? src : "", _TRUNCATE); }

// F7: Sleep (0x46D5E0) on a trigger the update loop keeps polling. UpdateTrigger 0x472210 (called per root trigger from
// UpdateTriggers 0x4730A0 and, recursively, for the children of an AWAKE parent at 0x4722AA) polls an asleep trigger through vt[6];
// OB_Static / OB_Container / OB_Tilt / OB_Collision (vt[6] 0x434A10) return "wake" (-> Activate 0x46D610 at 0x47227F) when gf bit0 is
// clear and the trigger is in range; CO_* (vt[6] 0x42B920) additionally needs 0x420130 (UNKNOWN meaning); both stay asleep when the
// trigger is disabled (0x434A71 / 0x42BA40, VERIFIED returns 3). VERIFIED
// live 2026-11-10: m_04a OB_Static #266 (child of the awake TR_Distance #101) was re-woken at once. INFERRED: other classes, and a
// root trigger (parentless) being polled every tick (UpdateTriggers iterates the env list +0xC4).
// Returns true when Sleep is undone by the update loop (the row must warn); shortTxt = one line, longTxt = tooltip / confirm reason.
static bool SleepNote(const OSnap& o, char* shortTxt, size_t capS, char* longTxt, size_t capL) {
    shortTxt[0] = 0; longTxt[0] = 0;
    if (o.st & 2) {
        Put(shortTxt, capS, "dead trigger: the engine never updates it");
        Put(longTxt, capL, "dead trigger (state bit 1): nothing re-wakes it");
        return false;
    }
    if (o.gf & 1) {
        Put(shortTxt, capS, "stays asleep: this trigger is disabled (gf bit0)");
        Put(longTxt, capL, "Stays asleep: this trigger is disabled (game_flags bit0): the update poll leaves a disabled trigger asleep (OB 0x434A71, CO 0x42BA40).");
        return false;
    }
    if (!o.chainAwake) {
        _snprintf_s(shortTxt, capS, _TRUNCATE, "stays asleep: its parent chain is asleep (%s #%u)", o.sleeperType >= 0 ? GPTrigTypeName(o.sleeperType) : "?", (unsigned)o.sleeperIdx);
        _snprintf_s(longTxt, capL, _TRUNCATE, "Stays asleep: an ancestor (%s #%u) is asleep, and a child is only updated by an awake parent (UpdateTrigger 0x4722AA).",
                    o.sleeperType >= 0 ? GPTrigTypeName(o.sleeperType) : "?", (unsigned)o.sleeperIdx);
        return false;
    }
    char who[96];
    if (o.par.type >= 0) _snprintf_s(who, sizeof(who), _TRUNCATE, "its parent %s #%u is awake", GPTrigTypeName(o.par.type), (unsigned)o.par.idx);
    else Put(who, sizeof(who), "it has no parent (a root trigger is polled by UpdateTriggers 0x4730A0)");
    _snprintf_s(shortTxt, capS, _TRUNCATE, "undone next tick: enabled + %s: use Disable (21) to remove it for good", o.par.type >= 0 ? "parent awake" : "no parent");
    _snprintf_s(longTxt, capL, _TRUNCATE,
                "Re-woken on the next update: this trigger is enabled (game_flags bit0 clear) and %s. UpdateTrigger 0x472210 polls an asleep trigger every tick "
                "through vt[6]: OB 0x434A10 returns wake when it is in range (%s), CO 0x42B920 also needs 0x420130; a wake runs Activate 0x46D610. "
                "For a removal that lasts send msg 0x21 (Disable; Actions row Disable (21), entity.actions key 0xF0021): a disabled trigger is not re-woken.",
                who, o.inRange ? "in range" : "out of range: it wakes once you are near");
    return true;
}

// F8: RemoveBody (BaseScript vt[50] 0x45B160) = `or word [item+0x10], 0x10` and nothing else (VERIFIED 0x45B160..0x45B168). The engine's own
// body release for a trigger class is vt[8]: OB_Static / OB_Tilt / OB_Rotator / OB_Container / OB_Collision 0x4349C0, CO_* 0x42BAA0,
// OB sockets 0x433CD0, OB_Path 0x4346A0 all end in 0x422BE0, which first runs 0x422090 (VERIFIED, disassembly) and then sets the same
// flag (0x422BF2). 0x422090 releases the trigger's t+0x9C handle when tf bit25 is set, detaches the attached items and shuts down the
// awake child triggers. A RemoveBody on m_04a OB_Static #266 left its collision and shadow caster behind (invisible wall, dark striped
// player until a level restart; user-verified 2026-11-10). INFERRED: that the orphan is the t+0x9C handle (UNKNOWN:
// tf bit25 of #266: probe = read tflags of a static before RemoveBody). Not a crash site: two clicks with this warning, no hard block.
static bool BodyReleaseKnown(DWORD vt8) { return vt8 == 0x0042BAA0 || vt8 == 0x004349C0 || vt8 == 0x00433CD0 || vt8 == 0x004346A0 || vt8 == 0x00422BE0; }
static bool OrphanClass(const OSnap& o) { return o.cls >= 0 && ((kGPOCClasses[o.cls].flags & (GPOCC_OB | GPOCC_CO)) != 0 || BodyReleaseKnown(o.vt8)); }
// true = warn (a static / door / box class): the row stays two-click. shortTxt = one line, longTxt = tooltip / confirm reason.
static bool RemoveBodyNote(const OSnap& o, char* shortTxt, size_t capS, char* longTxt, size_t capL) {
    shortTxt[0] = 0; longTxt[0] = 0;
    if (!OrphanClass(o) || !o.isBS) { // the row needs a BaseScript body; without one it is disabled anyway
        Put(shortTxt, capS, "despawns the body only (transient: a wake re-creates it)");
        Put(longTxt, capL, Str(kGPOCLife[GPLA_BS_REMOVEBODY].label));
        return false;
    }
    Put(shortTxt, capS, "skips the engine's body release 0x422090: statics / doors can keep an invisible wall + shadow. Use Disable (21)");
    char facts[160] = "facts unreadable";
    if (o.bf.ok) _snprintf_s(facts, sizeof(facts), _TRUNCATE, "here: t+0x9C handle (tf bit25) %s, %d attached item(s), %d awake child trigger(s)",
                             o.bf.tfHandle ? "set" : "clear", o.bf.attached, o.bf.awakeKids);
    _snprintf_s(longTxt, capL, _TRUNCATE,
                "RemoveBody (vt[50] 0x45B160) only sets item+0x10 |= 0x10. This class's own body release (vt[8] 0x%06X%s -> 0x422BE0) first runs 0x422090: it releases the "
                "trigger's t+0x9C handle, detaches attached items and shuts down awake child triggers (%s). Skipping that left the collision and the shadow caster of "
                "m_04a OB_Static #266 behind (invisible wall, dark striped player until a level restart; user-verified 2026-11-10). Use Disable (msg 0x21; Actions row "
                "Disable (21), entity.actions key 0xF0021) instead: the engine path that removes body, collision and shadow, and is not re-woken.",
                (unsigned)(o.vt8 & 0xFFFFFF), BodyReleaseKnown(o.vt8) ? "" : " (not decoded: INFERRED)", facts);
    return true;
}

// F9: the first-class Disable / Enable rows are the class's own catalog rows 0x21 / 0x22 when their tags say disable / enable (engine
// data): classes whose 0x21 / 0x22 mean something else (OB_Cutscene start / end, audio play, ...) keep their own Quick rows.
static bool FirstClass(const OSnap& o, DWORD id16) {
    const int r = RowOf(o.cls, id16);
    return r >= 0 && (kGPOCRows[r].tags & (id16 == 0x21 ? GPT_DISABLES : GPT_ENABLES)) != 0;
}
// "9 OB_Static, 3 CO_Door, 2 AI_Squad (+4 other)": what the parent's disable shuts down (awake descendants by class)
static void AreaList(const OSnap& o, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    int ord[OS_AREA_TYPES];
    for (int i = 0; i < o.area.nTypes; i++) ord[i] = i;
    for (int i = 1; i < o.area.nTypes; i++) { // by count, descending (insertion sort)
        const int v = ord[i];
        int j = i;
        while (j > 0 && o.area.cnt[ord[j - 1]] < o.area.cnt[v]) { ord[j] = ord[j - 1]; j--; }
        ord[j] = v;
    }
    for (int i = 0; i < o.area.nTypes; i++) Cat(buf, cap, &n, "%s%d %s", i ? ", " : "", o.area.cnt[ord[i]], GPTrigTypeName(o.area.type[ord[i]]));
    if (o.area.nOther) Cat(buf, cap, &n, "%s+%d of other classes", o.area.nTypes ? ", " : "", o.area.nOther);
    if (o.area.trunc) Cat(buf, cap, &n, " (list cut: more than %d triggers)", (int)OS_AREA_NODES);
    if (!n) Put(buf, cap, "nothing awake");
}
// F9 Unload area = msg 0x21 to the slot-7 parent TR_Distance (the level's own area unload). NULL = allowed, else the reason.
static const char* AreaBlock(const OSnap& o) {
    const char* fw = FeatWhy(o, GF_OBJ_MSGS);
    if (fw[0]) return fw;
    const OLink& P = o.par;
    if (P.st & 2) return "the parent TR_Distance is dead";
    if (P.gf & 1) return "the area is already unloaded (parent disabled): Enable parent (22) reloads it";
    // v9.5 fix: an asleep parent is not refused (no crash site, and 0x21 sets its gf bit0 there too): AreaTexts says what it does
    return NULL;
}
static void AreaTexts(const OSnap& o, char* shortTxt, size_t capS, char* longTxt, size_t capL) {
    char list[240];
    AreaList(o, list, sizeof(list));
    if (!(o.par.st & 1)) { // v9.5 fix: asleep parent (the player is elsewhere): the disable keeps the area unloaded (INFERRED from the verified
        // TR_Distance behaviour: disabled groups are not re-woken; not traced for an asleep group)
        _snprintf_s(shortTxt, capS, _TRUNCATE, "AREA UNLOAD of TR_Distance #%u (asleep: its area is not loaded): it stays unloaded when you get there", (unsigned)o.par.idx);
        _snprintf_s(longTxt, capL, _TRUNCATE,
                    "Area unload, not a single object: msg 0x21 (disable) to TR_Distance #%u (slot-7 parent). The area is not loaded (the parent is "
                    "asleep, the player is elsewhere); after this it stays unloaded when you get there (INFERRED: a disabled group is not re-woken) "
                    "until Enable parent (22). To remove one object only, use its own Disable (21).", (unsigned)o.par.idx);
        return;
    }
    _snprintf_s(shortTxt, capS, _TRUNCATE, "AREA UNLOAD of TR_Distance #%u: hides %d awake trigger(s): %s", (unsigned)o.par.idx, o.area.nAwake, list);
    _snprintf_s(longTxt, capL, _TRUNCATE,
                "Area unload, not a single object: msg 0x21 (disable) to TR_Distance #%u (slot-7 parent, the level's own way to unload an area). Its next update "
                "(vt[5] 0x442770 with game_flags bit0 -> vt[8] 0x422BE0 -> 0x422090) shuts down every awake descendant, recursively: %d awake trigger(s): %s. "
                "On m_04a this hid the area's scenery, doors, panels and stopped its squads and alarm controllers (verified live). Restore with Enable parent (22). "
                "To remove one object only, use its own Disable (21).",
                (unsigned)o.par.idx, o.area.nAwake, list);
}

// Two-click reason text of a Send view (= the tab's tooltip block "Two clicks": catalog confirm row + every tag that hit, in plain words)
static void ConfirmText(const OSnap& o, const SendView& v, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    Cat(buf, cap, &n, "Two clicks:%s", v.conf == GPC_CONFIRM ? " catalog confirm row;" : "");
    for (int b = 0; b < GPTB_COUNT; b++) if (v.hitBits & GPT(b)) Cat(buf, cap, &n, " %s (%s);", kGPTagName[b], kGPTagDesc[b]);
    if (v.counts) Cat(buf, cap, &n, " TR_Counter: counts +1 (count %u, fires at d0 = %d);", (unsigned)o.b137, (int)o.d[0]);
    if (IsTemplateMO(o)) Cat(buf, cap, &n, " MO template: also re-sent to its %d clone(s);", o.nClones);
    if (n + 1 >= cap) buf[cap - 1] = 0;
}
// The explanation line of a Send view (= the tab's column 3 / tooltip): label, row note, instance script, predicted r, state
static void NoteText(const OSnap& o, const SendView& v, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    const GPOCRow* R = v.row >= 0 ? &kGPOCRows[v.row] : NULL;
    Cat(buf, cap, &n, "%s%s", v.counts ? "+1 count; " : "", v.label[0] ? v.label : "(no catalog row)");
    if (R && R->note) Cat(buf, cap, &n, "; %s", Str(R->note));
    if (R) Cat(buf, cap, &n, " [status %c, predicted r %s%s]", R->status ? R->status : '?', PredR(R->retMask), (R->flags & GPOCR_SCRIPT) ? ", runs onmessage" : "");
    else Cat(buf, cap, &n, " [not in this class's catalog rows: raw send]");
    const OCase* c = CaseOf(v.msg);
    const OCase* ca = CaseAny();
    if (c) Cat(buf, cap, &n, " [instance script: %s]", c->text);
    else if (ca && ca->relays) Cat(buf, cap, &n, " [instance script relays on ANY message: %s]", ca->text);
    if (o.st & 2) Cat(buf, cap, &n, " [dead: the engine drops it]");
    else if (o.cls >= 0 && (kGPOCClasses[o.cls].flags & GPOCC_OB) && !(o.st & 1)) Cat(buf, cap, &n, " [asleep: no script / visual, only the latch]");
    if (ClassHasHandler(o.cls, g_hMO) && (v.msg & 0xFFFF) != 0x11D && (v.msg & 0xFFFF) != 0x11E) Cat(buf, cap, &n, " [MO: any message clears the disabled bit 0x42FCD3]");
    if (n + 1 >= cap) buf[cap - 1] = 0;
}
// ---- v9.5 object end ----

static int DrawActionRows(const OSnap& o) {
    const GPOCClass* C = o.cls >= 0 ? &kGPOCClasses[o.cls] : NULL;
    const float w0 = ColW(150.0f);
    int rows = 0;
    for (int pass = 0; pass < 2; pass++) {
        const int cnt = pass == 0 ? (C ? C->nQuick : 0) : kVisQuickN;
        for (int i = 0; i < cnt; i++) {
            const GPOCQuick& qk = pass == 0 ? kGPOCQuick[C->firstQuick + i] : kGPOCVisQuick[i];
            if (pass == 0 ? VisOverrides(o, qk) : !VisRowOn(o, i)) continue;
            // v9.5 object (F9): the first-class Disable / Enable rows below replace a Quick row of the same id
            if (qk.kind == GPOCQ_MSG && (qk.id == 0x21 || qk.id == 0x22) && FirstClass(o, qk.id)) continue;
            const int key = 0x40000 + pass * 0x100 + i;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            rows++;
            if (qk.kind == GPOCQ_MSG) {
                SendView v;
                ViewSend(o, kMsg | qk.id, RowOf(o.cls, qk.id), Str(qk.label), &v);
                char sl[32], lbl[48];
                ShortLabel(Str(qk.label), sl, sizeof(sl));
                _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s (%02X)", sl, (unsigned)qk.id);
                SendButtonW(o, v, lbl, key, w0);
                ImGui::TableSetColumnIndex(2);
                GPTierTag(GPTIER_ENGINE);
                ImGui::TableSetColumnIndex(3);
                const GPOCRow* R = v.row >= 0 ? &kGPOCRows[v.row] : NULL;
                ImGui::TextColored(v.block ? kDim : v.need ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s%s%s%s",
                                   v.counts ? "+1 count; " : "", Str(qk.label), R && R->note ? "; " : "", R && R->note ? Str(R->note) : "");
                if (ImGui::IsItemHovered()) SendTooltip(o, v);
            } else if (qk.kind == GPOCQ_DROPLOOT) {
                const bool c121 = o.ref.sub == 0x1F0000CA && o.d[3]; // 0x45F682: OB_Container uses its d3 unless 0
                const char* why = FeatWhy(o, GF_OBJ_VISUAL);
                if (!why[0] && !o.isBS) why = "no BaseScript visual (asleep, out of range or broken)";
                if (GPConfirmButton("Drop loot", why, key, o.ref.t, true, w0)) QueueSimple(o, OOP_DROPLOOT, c121 ? o.d[3] : g_lootMask, true);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%s0x45F5E0(h, params +0x14 = mask) like event 0x160001AD, out of its context. Two clicks: it duplicates loot.\n"
                                      "Mask: %s 0x%X. OB_Container uses its d3 unless d3 is 0 (0x45F682).", why, why[0] ? "\n" : "",
                                      c121 ? "d3" : "the field", c121 ? o.d[3] : g_lootMask);
                ImGui::TableSetColumnIndex(2);
                GPTierTag(GPTIER_REPLAY);
                ImGui::TableSetColumnIndex(3);
                if (!c121) {
                    ImGui::SetNextItemWidth(ColW(90.0f));
                    ImGui::InputScalar("###olootm", ImGuiDataType_U32, &g_lootMask, NULL, NULL, "%X", ImGuiInputTextFlags_CharsHexadecimal);
                    ImGui::SameLine();
                    ImGui::TextColored(kDim, "mask; 0x45F5E0 out of context: Really?");
                } else {
                    ImGui::TextColored(kDim, "d3 mask 0x%X; 0x45F5E0 out of context: Really?", o.d[3]);
                }
            } else if (qk.kind == GPOCQ_SPAWNCONTENTS) {
                const char* why = FeatWhy(o, GF_OBJ_MSGS);
                int nmo = 0, nsq = 0;
                for (int k = 0; k < 7; k++) { if (o.links[k].mo) nmo++; else if (o.links[k].nMemMO) { nmo += o.links[k].nMemMO; nsq++; } }
                if (!why[0] && !nmo) why = "no MO_ link (direct or as an AI_Squad member)";
                if (GPConfirmButton("Spawn contents", why, key, o.ref.t, true, w0)) QueueSimple(o, OOP_SPAWN_CONTENTS, 0, true);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%sSends 0x41080075 to each MO_ link and each MO_ member of an AI_Squad link (%d, %d squad link(s)).\n"
                                      "Its own guards apply (0x42FD63: state 0x800, body present, awake -> no-op); hard-gated ones\n"
                                      "(squad-bound without its squad) are skipped. Two clicks: spawns / mass.%s", why, why[0] ? "\n" : "", nmo, nsq,
                                      o.chainAwake ? "" : "\nThis box's parent chain is asleep: spawned enemies may stay frozen.");
                ImGui::TableSetColumnIndex(2);
                GPTierTag(GPTIER_REPLAY);
                ImGui::TableSetColumnIndex(3);
                ImGui::TextColored(kDim, "MO 0x75 per link (%d)%s: Really?", nmo, o.chainAwake ? "" : "; parent asleep: they stay frozen");
            }
        }
    }
    // ---- v9.5 object begin ----
    // F9 first-class Disable (0x21) / Enable (0x22): the class's own catalog rows (tags DISABLES / ENABLES), one per object. msg 0x21 on
    // OB_Static m_04a #266 is the verified clean removal of a blocker (body, collision and shadow go; the parent stays awake, so the
    // area stays loaded). Two clicks from the catalog row (confirm + tags). The row set depends on the class only.
    for (int e = 0; e < 2; e++) {
        const DWORD id16 = e == 0 ? 0x21 : 0x22;
        if (!FirstClass(o, id16)) continue;
        SendView v;
        ViewSend(o, kMsg | id16, RowOf(o.cls, id16), NULL, &v);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        rows++;
        SendButtonW(o, v, e == 0 ? "Disable (21)" : "Enable (22)", (int)(GPOK_MSG + id16), w0);
        ImGui::TableSetColumnIndex(2);
        GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        const GPOCRow* R = &kGPOCRows[v.row];
        ImGui::TextColored(v.block ? kDim : v.need ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s%s%s%s%s", v.counts ? "+1 count; " : "", v.label,
                           R->note ? "; " : "", R->note ? Str(R->note) : "",
                           (e == 0 && o.par.type >= 0) ? "  [this object only: its parent stays awake]" : "");
        if (ImGui::IsItemHovered()) SendTooltip(o, v);
    }
    // F9 Unload area: secondary, labelled as what it is (the slot-7 parent TR_Distance's disable), with the children it hides listed
    // in the row's text. The row exists whenever the parent is a TR_Distance (parent link, never changes while focused).
    if (o.par.type >= 0 && IsDistanceType(o.par.type)) {
        const char* awp = AreaBlock(o);
        const char* aw = awp ? awp : "";
        char st[420], lt[900];
        AreaTexts(o, st, sizeof(st), lt, sizeof(lt));
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        rows++;
        if (GPConfirmButton("Unload area (21)", aw, (int)GPOK_AREA_UNLOAD, o.ref.t, true, w0)) {
            GPObjReq q;
            memset(&q, 0, sizeof(q));
            q.ref.t = o.par.t; q.ref.tVt = o.par.vt; q.ref.sub = o.par.sub; q.ref.map = o.ref.map; q.ref.idx = o.par.idx;
            q.via = o.ref.t; // v1.5 Focus rule: issued from the focused child
            q.op = OOP_SEND; q.a = kMsg | 0x21; q.flags = GPOQ_CONFIRMED;
            GPQueueObj(q);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            if (aw[0]) ImGui::TextColored(kBad, "%s", aw);
            ImGui::TextUnformatted(lt);
            ImGui::TextColored(kWarn, "Two clicks: hides everything listed.");
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::TableSetColumnIndex(2);
        GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        ImGui::TextColored(aw[0] ? kDim : kWarn, "%s", st);
    }
    // ---- v9.5 object end ----
    // Enable parent: whenever the lock has a live parent (the row stays; disabled while the parent is enabled)
    if (o.par.type >= 0) {
        const OLink& P = o.par;
        const char* fw = FeatWhy(o, GF_OBJ_MSGS);
        const char* why = fw[0] ? fw : !(P.gf & 1) ? "the parent is enabled" : "";
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        rows++;
        if (GPConfirmButton("Enable parent (22)", why, 0x90002, o.ref.t, true, w0)) {
            GPObjReq q;
            memset(&q, 0, sizeof(q));
            q.ref.t = P.t; q.ref.tVt = P.vt; q.ref.sub = P.sub; q.ref.map = o.ref.map; q.ref.idx = P.idx;
            q.via = o.ref.t; // v1.5 lock rule: issued from the locked child
            q.op = OOP_SEND; q.a = kMsg | 0x22; q.flags = GPOQ_CONFIRMED;
            GPQueueObj(q);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%sSends 0x41080022 (enable) to the disabled parent through the same SendMessage copy. Two clicks:\n"
                              "an enabled squad / spawn controller runs its own logic.", why, why[0] ? "\n" : "");
        ImGui::TableSetColumnIndex(2);
        GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        ImGui::TextColored((P.gf & 1) ? kWarn : kDim, "parent %s #%u: %s%s", GPTrigTypeName(P.type), (unsigned)P.idx, (P.st & 1) ? "awake" : "ASLEEP",
                           (P.gf & 1) ? ", disabled: contents stay frozen" : ", enabled");
    }
    return rows;
}

// ---- Messages (v1.5: + the animscript cue rows 3..12; the raw id field moved to Advanced > Raw message) ----

// ---- v9.5 object begin ----
// The union of message ids of the Messages table (class rows, instance-script ids, animscript cue rows, live BaseScript waits), shared
// by the tab's table and the MCP export (GPObjActionRows): rows[] = catalog row or -1, cueOf[] = cue number or -1.
struct MsgUnion { DWORD ids[160]; int rows[160]; int cueOf[160]; DWORD waits[5]; int n, nw; };
static void BuildMsgUnion(const OSnap& o, MsgUnion* U) {
    const GPOCClass* C = o.cls >= 0 ? &kGPOCClasses[o.cls] : NULL;
    // union: class rows, then instance-script ids, then the cue rows, then live BaseScript waits (deduped by id)
    DWORD* ids = U->ids;
    int* rows = U->rows;
    int n = 0;
    if (C) for (int r = C->firstRow; r < C->firstRow + C->nRows && n < 160; r++) { ids[n] = kMsg | kGPOCRows[r].id; rows[n] = r; n++; }
    if (g_oa.valid)
        for (int i = 0; i < g_oa.nCases && n < 160; i++) {
            if (g_oa.c[i].any) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) if (ids[k] == g_oa.c[i].msg) dup = true;
            if (!dup) { ids[n] = g_oa.c[i].msg; rows[n] = (g_oa.c[i].msg >> 16) == 0x4108 ? RowOf(o.cls, g_oa.c[i].msg & 0xFFFF) : -1; n++; }
        }
    // v1.5: animscript cue rows 3..12 for a BaseScript visual / cue class (were the Visual section's "cue n" buttons; one
    // row per id, so a cue and a message with the same id share one row and one two-click key). Fix step (review): BEFORE
    // the live BaseScript waits, which come and go as the animscript advances: only the tail of the table changes, so no
    // Send button above a wait row moves under the mouse.
    int* cueOf = U->cueOf;
    for (int i = 0; i < 160; i++) cueOf[i] = -1;
    if (o.isBS || (C && (C->flags & GPOCC_CUES)))
        for (int c = 0; c < 10; c++) {
            const DWORD id = kMsg | (DWORD)(3 + c);
            int k = 0;
            while (k < n && ids[k] != id) k++;
            if (k == n) { if (n >= 160) break; ids[n] = id; rows[n] = RowOf(o.cls, (DWORD)(3 + c)); n++; }
            cueOf[k] = c;
        }
    DWORD* waits = U->waits;
    int nw = 0;
    if (o.isBS) {
        if (o.bs4A0 && o.bs4A0 != 0xFFFFFFFF && o.bs4A0 != kMsg) waits[nw++] = o.bs4A0;
        for (int k = 0; k < 4; k++) if (o.loopType[k] == 3 && o.loopMsg[k]) waits[nw++] = o.loopMsg[k];
    }
    for (int w = 0; w < nw && n < 160; w++) { // last: a wait that is also a class / script / cue id only tags that row
        bool dup = false;
        for (int k = 0; k < n; k++) if (ids[k] == waits[w]) dup = true;
        if (!dup) { ids[n] = waits[w]; rows[n] = (waits[w] >> 16) == 0x4108 ? RowOf(o.cls, waits[w] & 0xFFFF) : -1; n++; }
    }
    U->n = n;
    U->nw = nw;
}
// ---- v9.5 object end ----

static void DrawMessages(const OSnap& o) {
    const GPOCClass* C = o.cls >= 0 ? &kGPOCClasses[o.cls] : NULL;
    MsgUnion U; // v9.5 object: built by BuildMsgUnion (shared with the MCP export)
    BuildMsgUnion(o, &U);
    DWORD* ids = U.ids;
    int* rows = U.rows;
    int* cueOf = U.cueOf;
    DWORD* waits = U.waits;
    const int n = U.n, nw = U.nw;
    char hdr[64];
    // non-MO locks: open by default (doors: A9 / 22 within two clicks of the lock); MO: closed (own ID per kind)
    const bool mo = GPIsMOType(o.type);
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, mo ? "Messages (%d)###omsgsmo" : "Messages (%d)###omsgs", n);
    if (!ImGui::CollapsingHeader(hdr, mo ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) return;
    // always one line (fix step, review): it comes and goes right after a Send that starts the onmessage thread, which
    // would shift every Send button below it by one row
    if (o.onmsgBusy) ImGui::TextColored(kWarn, "onmessage thread in slot %d is pending/running: sends wait for it (v7 / 0x115 relay hazard)", o.onmsgSlot);
    else ImGui::TextColored(kDim, "onmessage thread: idle");
    const OCase* ca = CaseAny();
    if (ca) ImGui::TextColored(ca->relays ? kWarn : kDim, "instance script on ANY message: %s", ca->text);
    if (C && !o.clsOk) ImGui::TextColored(kBad, "This class's handler bytes differ from gpig_objcat.h: rows are raw-send only.");
    if (ImGui::BeginTable("##omsgt", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (int i = 0; i < n; i++) {
            SendView v;
            const int cue = cueOf[i];
            ViewSend(o, ids[i], rows[i], (cue >= 0 && rows[i] < 0) ? Str(kGPOCCues[cue].label) : NULL, &v); // no class row: raw (two clicks)
            const bool undef = cue > 0 && !o.cue[cue];
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // key: low16 for 0x4108 ids; a hash of the full id for others (two ids sharing a low16 must not share an armed state)
            const DWORD fid = ids[i];
            if (undef) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            SendButton(o, v, "Send", (fid >> 16) == 0x4108 ? 0x20000 + (int)(fid & 0xFFFF) : 0x30000 + (int)(((fid >> 16) * 0x9E37u + fid) & 0xFFFF));
            if (undef) ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(1);
            const int lr = LastR(o.ref.t, ids[i]);
            if ((ids[i] >> 16) == 0x4108) ImGui::Text("%02X", (unsigned)(ids[i] & 0xFFFF)); else ImGui::Text("%08X", ids[i]);
            if (lr != -100) { ImGui::SameLine(); ImGui::TextColored(kInfo, "r%d", lr); }
            ImGui::TableSetColumnIndex(2);
            // level usage
            int sends = -1, tests = -1;
            if (C && (ids[i] >> 16) == 0x4108)
                for (int u = C->firstUse; u < C->firstUse + C->nUse; u++) if (kGPOCUsage[u].id == (ids[i] & 0xFFFF)) { sends = kGPOCUsage[u].sends; tests = kGPOCUsage[u].tests; }
            if (sends >= 0) ImGui::TextColored(kDim, "%ux/%ux", (unsigned)sends, (unsigned)tests);
            else ImGui::TextColored(kDim, "-");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sends >= 0 ? "level data (5 maps): sent N x / tested N x" : "engine-supported, unused by data");
            ImGui::TableSetColumnIndex(3);
            const OCase* c = CaseOf(ids[i]);
            bool isWait = false;
            for (int w = 0; w < nw; w++) if (waits[w] == ids[i]) isWait = true;
            const ImVec4& col = v.block ? kBad : v.need ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text);
            char cueTag[24] = "";
            if (cue >= 0) _snprintf_s(cueTag, sizeof(cueTag), _TRUNCATE, "  [cue %d%s]", cue, undef ? " undefined" : "");
            const char* note = v.row >= 0 && kGPOCRows[v.row].note ? Str(kGPOCRows[v.row].note) : ""; // gen ver 5 row note
            ImGui::TextColored(undef ? kDim : col, "%s%.90s%s%s%s%s%s%s", v.counts ? "+1 count; " : "", v.label[0] ? v.label : c ? "(instance script only)" : "(no catalog row)",
                               c ? "  [script]" : "", isWait ? "  [BaseScript wait]" : "", (v.row >= 0 && (kGPOCRows[v.row].tags & GPT_NOBASE)) ? "  [no base]" : "",
                               cueTag, note[0] ? "  -- " : "", note);
            if (ImGui::IsItemHovered()) SendTooltip(o, v);
        }
        ImGui::EndTable();
    }
    if (o.isBS) ImGui::TextColored(kDim, "Cue rows: undefined labels jump to time 0. Asleep: only +0x137 is set; the cue plays on wake.");
}

// ---- 5. script procs ----
static int g_args[3] = {0, 0, 0};
static DWORD g_v7 = 0;

static const char* EntryName(int k) {
    const DWORD id = 0xFF + (DWORD)k;
    for (size_t i = 0; i < sizeof(kGPOCEntries) / sizeof(kGPOCEntries[0]); i++) if (kGPOCEntries[i].id == id) return Str(kGPOCEntries[i].name);
    return "entry";
}

static void DrawScript(const OSnap& o) {
    char hdr[64];
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Script procedures (%d procs, %d threads running)###oscript", g_oa.valid ? g_oa.nProcsAll : 0, o.nThreads);
    if (!ImGui::CollapsingHeader(hdr)) return;
    if (!o.hasScriptFlag) { ImGui::TextDisabled("No gamescript (tf bit26 clear)."); return; }
    if (!g_oa.valid) {
        ImGui::TextDisabled("%s", o.scriptLive ? "Script object unreadable." : o.blobAsked ? "Asleep: the script blob was not found (0x60D05B)."
                                                                                          : "Asleep: script not instantiated (looking the blob up in the next tick).");
        return;
    }
    if (!o.scriptLive) ImGui::TextColored(kWarn, "Asleep: read-only listing of the blob (0x60D05B). Wake first to run procs.");
    ImGui::TextColored(kDim, "lines %d  vars %d  globals %d%s   Run = RunScript 0x403010 (entry targets as 0xFF+k); sync = exclusive / forced entry",
                       g_oa.nLines, g_oa.nVars, g_oa.nGlob, g_oa.truncated ? "  (analysis truncated)" : "");
    ImGui::SetNextItemWidth(90 * GPOverlayScaleNow());
    ImGui::InputInt("arg1###oa1", &g_args[0], 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * GPOverlayScaleNow());
    ImGui::InputInt("arg2###oa2", &g_args[1], 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90 * GPOverlayScaleNow());
    ImGui::InputInt("arg3###oa3", &g_args[2], 0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * GPOverlayScaleNow());
    ImGui::InputScalar("v7 (onmessage)###ov7", ImGuiDataType_U32, &g_v7, NULL, NULL, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
    const char* pw = FeatWhy(o, GF_OBJ_PROCS);
    const bool isOB = o.cls >= 0 && (kGPOCClasses[o.cls].flags & GPOCC_OB);
    // fixed-width columns for everything that changes per tick or per click (live text, "Really?", Pause/Resume), and every
    // thread control in its own column: the buttons never move under the mouse (v9.2 rule)
    const ImGuiStyle& sty = ImGui::GetStyle();
    float bw = 0.0f;
    static const char* const kBtn[] = {"Run", "Stop", "Restart", "Pause", "Resume", "Really?"};
    for (int k = 0; k < 6; k++) { const float w = ImGui::CalcTextSize(kBtn[k]).x; if (w > bw) bw = w; }
    bw += sty.FramePadding.x * 2.0f;
    if (!ImGui::BeginTable("##oproct", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("run", ImGuiTableColumnFlags_WidthFixed, bw);
    ImGui::TableSetupColumn("proc");
    ImGui::TableSetupColumn("kind");
    ImGui::TableSetupColumn("live", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("slot 15 pc 65535 wait -2147483648 PAUSED +more").x);
    ImGui::TableSetupColumn("stop", ImGuiTableColumnFlags_WidthFixed, bw);
    ImGui::TableSetupColumn("restart", ImGuiTableColumnFlags_WidthFixed, bw);
    ImGui::TableSetupColumn("pause", ImGuiTableColumnFlags_WidthFixed, bw);
    ImGui::TableSetupColumn("tags");
    for (int p = 0; p < g_oa.nProcs; p++) {
        const OProc& P = g_oa.p[p];
        const OLive& L = o.live[p];
        const DWORD id = P.entryK >= 0 ? 0xFF + (DWORD)P.entryK : (DWORD)p;
        const bool force = id == 0x112 || id == 0x113;
        const bool sync = P.excl != 0 || id == 0x101 || id == 0x10A || id == 0x10B || id == 0x10C || force;
        const bool plGate = id == 0x100 && o.cls >= 0 && kGPOCClasses[o.cls].typeHash == 0x1E000003;
        const bool hang = (sync || plGate) && P.backj;
        const char* block = P.removed ? "RMV stub (excl 0xFF) or start past the code: hard-blocked"
                            : id > kGPOCEntryMax ? "id > 0x11E: hard-blocked"
                            : id == 0x10C ? "onreaction 0x10C needs the engine's reaction block: hard-blocked"
                            : ((sync || plGate) && P.selfSleep) ? "sync run would free its own script (self-send whose class case returns 1): hard-blocked"
                            : NULL;
        char tg[200];
        TagsText(P.tags, tg, sizeof(tg));
        const GPTags hits = (P.tags & kGPTagsTwoClick) | (hang ? GPT_HANG_RISK : 0);
        ImGui::PushID(p);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const char* rw = pw[0] ? pw : !o.scriptLive ? "asleep: Wake first" : block ? block : "";
        if (GPConfirmButton("Run", rw, 0x60000 + (p << 4), o.ref.t, hits != 0)) {
            GPObjReq q;
            ReqInit(&q, o, OOP_RUNPROC);
            q.a = (DWORD)p; q.b = P.entryK >= 0 ? id : 0; q.v7 = g_v7;
            for (int k = 0; k < 3; k++) q.args[k] = g_args[k];
            memcpy(q.name, P.name, 12);
            q.flags = hits ? GPOQ_CONFIRMED : 0;
            GPQueueObj(q);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            if (rw[0]) ImGui::TextColored(kBad, "%s", rw);
            ImGui::Text("%s (id 0x%X)", sync ? "sync: runs to completion now, WAITs are no-ops"
                                          : plGate ? "PL oncreate: engine-gated on the current entrance, then forced sync"
                                                   : "async thread: polled in this frame's 0x4090C0 while the parent chain is awake", id);
            if (!sync && !o.chainAwake) ImGui::TextColored(kWarn, "parent chain asleep: the thread waits");
            if (!sync && isOB && !o.inRange) ImGui::TextColored(kWarn, "OB out of range: sleeps again this update (queued / will die)");
            if (L.n && !sync) ImGui::TextColored(kDim, "already running: the engine rejects a second thread (0xFF)");
            if (L.procPaused) ImGui::TextColored(kDim, "proc paused: the engine rejects Run until Resume");
            if (id == 0x104) ImGui::TextColored(kDim, "onmessage: v7 = the v7 field (global 7, written directly); prefer sending the message");
            if (hits) { ImGui::TextColored(kWarn, "Two clicks:"); TagLines(hits, kWarn); }
            ImGui::EndTooltip();
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%-11s #%d", P.name, p);
        if (P.entryK >= 0) { ImGui::SameLine(); ImGui::TextColored(kInfo, "%s", EntryName(P.entryK)); }
        ImGui::TableSetColumnIndex(2);
        ImGui::TextColored(sync ? kWarn : kDim, "%s%s%s%s%s%s", sync ? "sync" : "async", P.yields ? " Y" : "", P.loops ? " L" : "",
                           P.atomic ? " A" : "", P.threads ? " T" : "", (P.args[0] | P.args[1] | P.args[2]) ? " args" : "");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Y yields/waits, L loops, A atomic (0x33), T starts threads; args = vars %u %u %u\nstart %u end %u excl %u\nsends: %s",
                              P.args[0], P.args[1], P.args[2], P.start, P.end, P.excl, P.sends[0] ? P.sends : "-");
        ImGui::TableSetColumnIndex(3);
        if (L.n) ImGui::TextColored(kGood, "slot %d pc %u wait %d%s%s", L.slot, L.pc, L.wait, L.thPaused ? " PAUSED" : "", L.n > 1 ? " +more" : "");
        else ImGui::TextColored(L.procPaused ? kWarn : kDim, "%s", L.procPaused ? "paused" : "-");
        const GPTags stopHits = P.tags & (kGPTagsTwoClick | GPT_GLOBAL_LOCK);
        const char* tw = pw[0] ? pw : !o.scriptLive ? "asleep" : "";
        const char* tws = tw[0] ? tw : !L.n ? "no thread of this proc" : ""; // Stop / Restart: always drawn, disabled without a thread
        ImGui::TableSetColumnIndex(4);
        if (GPConfirmButton("Stop", tws, 0x60000 + (p << 4) + 1, o.ref.t, stopHits != 0))
            { GPObjReq q; ReqInit(&q, o, OOP_STOPPROC); q.a = (DWORD)p; memcpy(q.name, P.name, 12); q.flags = GPOQ_CONFIRMED; GPQueueObj(q); }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%sKillThread 0x4012B0 on each thread of this proc. Stopping between GLOBAL_LOCK (0x5C), hold 0x62/0x63 or\n"
                              "cutscene/HUD ops leaks that state.%s", tws, tws[0] ? "\n" : "", stopHits ? "\nTwo clicks (the proc's tags)." : "");
        ImGui::TableSetColumnIndex(5);
        if (GPConfirmButton("Restart", tws, 0x60000 + (p << 4) + 4, o.ref.t, stopHits != 0))
            { GPObjReq q; ReqInit(&q, o, OOP_RESTARTPROC); q.a = (DWORD)p; memcpy(q.name, P.name, 12); q.flags = GPOQ_CONFIRMED; GPQueueObj(q); }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%sCopy of op 0x28 (0x402574): PC = proc start.", tws, tws[0] ? "\n" : "");
        ImGui::TableSetColumnIndex(6);
        if (!L.procPaused) {
            if (GPConfirmButton("Pause", tw, 0x60000 + (p << 4) + 2, o.ref.t, stopHits != 0))
                { GPObjReq q; ReqInit(&q, o, OOP_PAUSEPROC); q.a = (DWORD)p; memcpy(q.name, P.name, 12); q.flags = GPOQ_CONFIRMED; GPQueueObj(q); }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Copy of op 0x26 (0x4023F5): threads +0xF3 = 1, s+0x134[proc] = 1.");
        } else {
            if (GPConfirmButton("Resume", tw, 0x60000 + (p << 4) + 3, o.ref.t, false))
                { GPObjReq q; ReqInit(&q, o, OOP_RESUMEPROC); q.a = (DWORD)p; memcpy(q.name, P.name, 12); GPQueueObj(q); }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Copy of op 0x27 (0x402491): +0xF3 = 0, wait +0x04 = 0, s+0x134[proc] = 0.");
        }
        ImGui::TableSetColumnIndex(7);
        ImGui::TextColored(hits ? kWarn : kDim, "%.70s", tg[0] ? tg : "-");
        if (ImGui::IsItemHovered() && tg[0]) { ImGui::BeginTooltip(); TagLines(P.tags, kDim); ImGui::EndTooltip(); }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// ---- Lifecycle (v1.5: Broadcast moved to Advanced > Raw message; MO Kill moved to Advanced > More as "Kill trigger only";
// the BaseScript Remove body / Reset label moved here from the old Visual section and are always drawn) ----
static void DrawLifecycle(const OSnap& o) {
    if (!ImGui::CollapsingHeader("Lifecycle###olife")) return;
    const char* lw = FeatWhy(o, GF_OBJ_LIFE);
    const char* dead = (o.st & 2) ? "dead trigger" : "";
    const bool mo = ClassHasHandler(o.cls, g_hMO) && GPIsMOType(o.type);
    struct LB { int act, op; const char* name; const char* why; };
    char fg[220];
    _snprintf_s(fg, sizeof(fg), _TRUNCATE, "%s%s", o.fireGate[0] ? "hard-blocked: d15 to " : "", o.fireGate);
    char csw[224] = "", csb[160];
    if (o.gSelf.csStarts && !(o.st & 1) && o.gSelf.csState != CS_READY) // an awake OB_Cutscene runs vt[5]: Wake starts it (TICK re-checks)
        _snprintf_s(csw, sizeof(csw), _TRUNCATE, "hard-blocked: Wake starts this cutscene, which would read missing data: %s", CsWhy(o.gSelf, csb, sizeof(csb)));
    const LB b[] = {
        {GPLA_WAKE, OOP_WAKE, "Wake", lw[0] ? lw : dead[0] ? dead : csw},
        {GPLA_SLEEP, OOP_SLEEP, "Sleep", lw[0] ? lw : dead},
        {GPLA_RESTART, OOP_RESTART_SCRIPT, "Restart script", lw[0] ? lw : !o.hasScriptFlag ? "no gamescript (tf bit26)" : !(o.st & 1) ? "asleep (Wake runs oncreate)" : dead},
        {GPLA_FIRE, OOP_FIRE, "Fire output", lw[0] ? lw : dead[0] ? dead : fg},
        {GPLA_KILL, OOP_KILL, "Kill trigger", lw[0] ? lw : o.playerBody ? "player body: hard-blocked" : dead},
    };
    const int nb = mo ? 4 : 5; // MO: Kill trigger only (no death) is under Advanced > More
    // v9.5 object (F7): Sleep of an enabled trigger whose parent chain is awake is undone by the update loop (one line, always drawn below)
    char sleepShort[200], sleepLong[560];
    const bool sleepWarn = SleepNote(o, sleepShort, sizeof(sleepShort), sleepLong, sizeof(sleepLong));
    for (int i = 0; i < nb; i++) {
        const GPOCLife& L = kGPOCLife[b[i].act];
        const bool need = L.conf == GPC_CONFIRM || (L.tags & kGPTagsTwoClick) != 0 || (o.progLinks && (L.tags & GPT_LINKS));
        if (GPConfirmButton(b[i].name, b[i].why, 0x70000 + b[i].act, o.ref.t, need)) QueueSimple(o, b[i].op, 0, need);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            if (b[i].why[0]) ImGui::TextColored(kBad, "%s", b[i].why);
            ImGui::TextUnformatted(Str(L.label));
            if (b[i].op == OOP_SLEEP) ImGui::TextColored(sleepWarn ? kWarn : kDim, "%s", sleepLong); // v9.5 object (F7)
            if (b[i].op == OOP_FIRE) ImGui::Text("d15 = 0x%08X%s", o.d[15], o.d[15] == kMsg ? ": the 'no output' sentinel, nothing is sent" : ", sent to every live link");
            if (need) ImGui::TextColored(kWarn, "Two clicks.");
            ImGui::TextColored(kDim, "tags:");
            TagLines(L.tags, kDim);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();
    ImGui::TextColored(sleepWarn ? kWarn : kDim, "Sleep: %.150s", sleepShort); // v9.5 object (F7): always one line
    // BaseScript visual: always drawn (disabled without one), so nothing moves when the visual comes and goes
    const char* fw = FeatWhy(o, GF_OBJ_VISUAL);
    const char* vw = fw[0] ? fw : !o.isBS ? "no BaseScript visual (asleep, out of range, broken, or not a BaseScript object)"
                                : o.playerBody ? "player body: hard-blocked" : "";
    // v9.5 object (F8): statics / doors / boxes: two clicks as before, with the body-release warning (RemoveBodyNote) and the engine path
    char rbShort[200], rbLong[900];
    const bool rbWarn = RemoveBodyNote(o, rbShort, sizeof(rbShort), rbLong, sizeof(rbLong));
    const float rbW = ImGui::CalcTextSize("Remove body (raw)").x + 2.0f * ImGui::GetStyle().FramePadding.x; // v9.5 fix: one width for both labels
    if (GPConfirmButton(rbWarn ? "Remove body (raw)" : "Remove body", vw, 0x80000, o.ref.t, true, rbW)) QueueSimple(o, OOP_BS_REMOVEBODY, 0, true);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        if (vw[0]) ImGui::TextColored(kBad, "%s", vw);
        ImGui::TextColored(rbWarn ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", rbLong);
        ImGui::TextColored(kWarn, "Two clicks.");
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    const char* rw = fw[0] ? fw : !o.isBS ? vw : "";
    if (GPConfirmButton("Reset label", rw, 0x80001, o.ref.t, false)) QueueSimple(o, OOP_BS_RESETLABEL, 0, false);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s%s%s", rw, rw[0] ? "\n" : "", Str(kGPOCLife[GPLA_BS_RESETLABEL].label));
    ImGui::TextColored(rbWarn ? kWarn : kDim, "Remove body: %.170s", rbShort); // v9.5 object (F8): always one line
    ImGui::TextColored(kDim, "Use (CO vt[14]) stays probe-gated (oncontext 0x105 is in Script procedures). Never called: vt 0/1/3/4/5/6/8, direct 7/9/13.");
}

// ---- Advanced: raw message + more (v1.5; raw rows keep their generated safety: the raw send and Broadcast are two-click) ----
static DWORD g_hitMask = 1;

static void DrawRaw(const OSnap& o) {
    if (ImGui::TreeNode("Raw message###oraw")) {
        // low16 -> 0x4108xxxx; a full dword with another high word is allowed with a warning; always two clicks
        ImGui::SetNextItemWidth(ColW(130.0f));
        ImGui::InputScalar("id###orawid", ImGuiDataType_U32, &g_raw, NULL, NULL, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
        const DWORD rm = RawMsg();
        SendView v;
        ViewSend(o, rm, (rm >> 16) == 0x4108 ? RowOf(o.cls, rm & 0xFFFF) : -1, NULL, &v);
        v.need = true;
        v.row = -1; // raw: always flagged raw + two clicks
        ImGui::SameLine();
        SendButtonW(o, v, "Send raw", 0x48000, 0.0f);
        ImGui::SameLine();
        // Broadcast: own key, the id field above (0x46D6D0 calls vt[7] on every live link: link gates from the snapshot)
        const char* lw = FeatWhy(o, GF_OBJ_LIFE);
        char bg[220];
        _snprintf_s(bg, sizeof(bg), _TRUNCATE, "%s%s", (o.bcMsg == rm && o.bcGate[0]) ? "hard-blocked: to " : "", o.bcMsg == rm ? o.bcGate : "");
        const char* bw = lw[0] ? lw : (o.st & 2) ? "dead trigger" : bg;
        const GPOCLife& L = kGPOCLife[GPLA_BROADCAST];
        if (GPConfirmButton("Broadcast to links", bw, 0x70000 + GPLA_BROADCAST, o.ref.t, true)) QueueSimple(o, OOP_BROADCAST, rm, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%s%s\nSends 0x%08X to every live link L0..L6 (0x46D6D0). Two clicks (mass).", bw, bw[0] ? "\n" : "", Str(L.label), rm);
        if ((rm >> 16) != 0x4108) ImGui::TextColored(kWarn, "0x%08X: high word is not 0x4108", rm);
        else ImGui::TextColored(kDim, "-> 0x%08X %.70s", rm, RowOf(o.cls, rm & 0xFFFF) >= 0 ? Str(kGPOCRows[RowOf(o.cls, rm & 0xFFFF)].label) : "(no catalog row)");
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("More###omore")) {
        const bool mo = ClassHasHandler(o.cls, g_hMO) && GPIsMOType(o.type);
        if (mo) { // MO: no death outputs, no ondeath (Lifecycle keeps Kill for the other families)
            const char* lw = FeatWhy(o, GF_OBJ_LIFE);
            const char* kw = lw[0] ? lw : o.playerBody ? "player body: hard-blocked" : (o.st & 2) ? "dead trigger" : "";
            if (GPConfirmButton("Kill trigger only (no death)", kw, 0x70000 + GPLA_KILL, o.ref.t, true)) QueueSimple(o, OOP_KILL, 0, true);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%s%s\nNot the enemy's death (no Death task, no death links, nothing stored): use Kill in Actions for that.",
                                  kw, kw[0] ? "\n" : "", Str(kGPOCLife[GPLA_KILL].label));
            ImGui::SameLine();
        }
        const char* dw = FeatWhy(o, GF_OBJ_DATA);
        char cw[96] = "";
        if (dw[0]) strcpy_s(cw, sizeof(cw), dw);
        else if (o.keySlot < 0) strcpy_s(cw, sizeof(cw), "this class has no persistence key slot");
        else if (!o.keyValid) _snprintf_s(cw, sizeof(cw), _TRUNCATE, "no persistence key (d%d 0x%08X)", o.keySlot, o.key);
        else if (o.stored == 0) strcpy_s(cw, sizeof(cw), "nothing stored (0)");
        if (GPConfirmButton("Clear stored state", cw, 0x50100, o.ref.t, true)) QueueSimple(o, OOP_CLEAR_STORED, 0, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%sObject-state table entry of the persistence key -> 0 (0x476CE0; only when non-zero, no insert). Do it\n"
                              "before the next checkpoint / save: a checkpoint already taken keeps the old value. Two clicks (persists).",
                              cw, cw[0] ? "\n" : "");
        ImGui::SameLine();
        const char* fw = FeatWhy(o, GF_OBJ_VISUAL);
        const char* hw = fw[0] ? fw : !o.isBS ? "no BaseScript visual" : "";
        ImGui::SetNextItemWidth(ColW(90.0f));
        ImGui::InputScalar("###ohitm", ImGuiDataType_U32, &g_hitMask, NULL, NULL, "%X", ImGuiInputTextFlags_CharsHexadecimal);
        ImGui::SameLine();
        if (GPConfirmButton("Hit poke", hw, 0x80002, o.ref.t)) QueueSimple(o, OOP_BS_HITPOKE, g_hitMask, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s%s%s\nWaits 0x16000109 / 0x1600003A test these bits. No synthetic OnDamage (its struct is full of pointers).",
                              hw, hw[0] ? "\n" : "", Str(kGPOCLife[GPLA_BS_HITPOKE].label));
        ImGui::TreePop();
    }
}

// ---- 8. links & contents ----
static void D3Text(DWORD m, char* buf, size_t cap) { // OB_Container d3 drop mask (0x4AB940)
    buf[0] = 0;
    size_t n = 0;
    static const char* const kB[] = {"chips25", "chips50", "chips10", "health-s", "health-l", "upgrade", "b6", "b7", "all ammo",
                                     "ammo9", "ammo10", "ammo11", "ammo12", "ammo13", "ammo14", "list(0x8000)", "ammo16"};
    for (int b = 0; b < 17; b++) if (m & (1u << b)) Cat(buf, cap, &n, "%s%s", n ? " " : "", kB[b]);
    if (!n) strcpy_s(buf, cap, "nothing");
}

static void DrawLinks(const OSnap& o) {
    if (!ImGui::CollapsingHeader("Links & contents###olinks", o.container ? ImGuiTreeNodeFlags_DefaultOpen : 0)) return;
    ImGui::Text("d15 output 0x%08X%s   gf wake-fire %u death-fire %u hit-fire %u", o.d[15], o.d[15] == kMsg ? " (none)" : "", (o.gf >> 1) & 1, (o.gf >> 2) & 1, (o.gf >> 3) & 1);
    if (ImGui::BeginTable("##olinkt", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        for (int k = 0; k < 8; k++) {
            const OLink& L = o.links[k];
            if (!o.lp[k] && o.li[k] < 0) continue;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("L%d%s", k, k == 7 ? " (parent)" : "");
            ImGui::TableSetColumnIndex(1);
            if (L.type < 0) { ImGui::TextDisabled("#%d -> 0x%08X (not a live trigger)", o.li[k], o.lp[k]); continue; }
            char ll[64]; // v1.5: a click locks the link (the lock is the only target actions act on)
            _snprintf_s(ll, sizeof(ll), _TRUNCATE, "%s #%u###olk%d", GPTrigTypeName(L.type), (unsigned)L.idx, k);
            if (ImGui::Selectable(ll, false, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize(ll, NULL, true).x, 0.0f))) {
                GPLockSet(L.t, NULL);
                GPConfirmKeep(0);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Click to focus this link.");
                if (g_gp.hoverPreview && g_gpOpen) GPHighlightPreview(L.t); // v1.5: thin box only (no glow, no game writes)
            }
            ImGui::TableSetColumnIndex(2);
            GPLevelLogicBadge(L.t); // v1.4: the link's own level-logic tier (was: class tag colour)
            ImGui::TableSetColumnIndex(3);
            ImGui::TextColored(kDim, "%s%s%s%s", (L.st & 1) ? "awake" : "asleep", (L.st & 2) ? " DEAD" : "", (L.gf & 1) ? " disabled" : "",
                               L.body ? " body" : " no body");
            if (L.mo) { ImGui::SameLine(); ImGui::TextColored(kDim, "695=%u stored %d", L.b695, L.stored); }
            if (L.nMem) {
                ImGui::SameLine();
                ImGui::TextColored(kDim, "members:");
                for (int m = 0; m < L.nMem; m++) {
                    ImGui::SameLine();
                    ImGui::TextColored(L.memBody[m] ? kGood : kDim, "%s#%u", L.memType[m] >= 0 ? GPTrigTypeName(L.memType[m]) : "?", (unsigned)L.memIdx[m]);
                }
            }
        }
        ImGui::EndTable();
    }
    if (o.container || (o.cls >= 0 && (kGPOCClasses[o.cls].flags & GPOCC_CONTAINER))) {
        char d3[200];
        D3Text(o.d[3], d3, sizeof(d3));
        float sc;
        memcpy(&sc, &o.d[7], 4);
        ImGui::SeparatorText("Container (IO_Container visual)");
        if (o.ref.sub == 0x1F0000CA) // 0x45F682: only an OB_Container owner supplies d3 (mask, 0 = field) + count/scatter getters
            ImGui::Text("d3 drop mask 0x%X: %s%s   d6 count %d   d7 scatter %g", o.d[3], d3, o.d[3] ? "" : " (0: the Drop loot mask field)", (int)o.d[6], sc);
        else
            ImGui::TextColored(kDim, "Drop loot here: mask from the field, count 1, scatter 0.1 (0x45F6E2); d3/d6/d7 are read only for OB_Container (0x45F682).");
        ImGui::Text("opened? %s", o.b137 ? "label +0x137 != 0 (cued/broken; a re-Open replays)" : (o.st & 1) ? "label 0, awake" : "label 0, asleep (an Open now only sets +0x137)");
        if (g_oa.valid) {
            for (int i = 0; i < g_oa.nCases; i++) {
                const OCase& c = g_oa.c[i];
                if (!c.relays) continue;
                if (c.any) ImGui::TextColored(kWarn, "relay on ANY message: %s", c.text);
                else ImGui::TextColored(kInfo, "relay on 0x%08X: %s", c.msg, c.text);
            }
        }
        if (!o.chainAwake) ImGui::TextColored(kWarn, "Parent chain asleep: released enemies stay frozen until it wakes.");
    }
    if (o.par.type >= 0) {
        const OLink& P = o.par;
        ImGui::Text("parent %s #%u: %s%s", GPTrigTypeName(P.type), (unsigned)P.idx, (P.st & 1) ? "awake" : "ASLEEP", (P.gf & 1) ? ", disabled" : "");
    }
}

// ---- 7b. Experimental actions (v1.4; v1.5: the unified tab's Experimental section, closed, only while the option is on) ----
static XVar g_xv[XV_MAX];
static int g_xvKey[XV_MAX]; // v9.3b review fix: confirm key per variant IDENTITY (not list position)
static int g_xvN = 0, g_xvFrame = -1000;
static DWORD g_xvT = 0, g_xvVt = 0;
static bool g_xtHover = false; // the experimental table was under the mouse in frame g_xtHoverFrame
static int g_xtHoverFrame = -1000;
static const int kXVarKeyBase = 0xC00000; // 0xC00000 + 16-bit identity hash (other op keys stay below 0x100000)

static int XVarsSEH(const OSnap& o, XVar* out) {
    __try {
        return XVariants(o.ref.t, o.type, o.cls, out, XV_MAX);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int XVarHashKey(const XVar& v) { // FNV-1a over (kind, value, slot or type index, subtype hash)
    const DWORD parts[4] = {(DWORD)v.kind, v.val, (DWORD)v.arg0, v.arg1};
    DWORD h = 2166136261u;
    for (int k = 0; k < 4; k++)
        for (int b = 0; b < 4; b++) { h ^= (parts[k] >> (8 * b)) & 0xFF; h *= 16777619u; }
    return kXVarKeyBase + (int)((h ^ (h >> 16)) & 0xFFFF);
}
// v1.6 (proxy v9.4 impl-3, MCP link): the "Respawn as" rows of trigger t for gpig_rpc.cpp, derived exactly like this section
// (XVariants: engine data only) with the same 16-bit identity hash (no clash probe: the caller refuses a key that two
// variants share). Main thread (the RPC drain), reads only, own SEH. The job itself stays OOP_XRESPAWN (0x21 since v1.6).
int GPObjXVariantsOf(DWORD t, GPXVarView* out, int max) {
    static XVar v[XV_MAX];
    int n = 0;
    __try {
        const DWORD vt = Rd(t);
        n = XVariants(t, GPTrigTypeFromVt(vt), ClassOfVt(vt), v, XV_MAX);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    int k = 0;
    for (int i = 0; i < n && k < max; i++, k++) {
        GPXVarView& o = out[k];
        memset(&o, 0, sizeof(o));
        o.kind = v[i].kind; o.val = v[i].val; o.arg0 = v[i].arg0; o.arg1 = v[i].arg1; o.current = v[i].current; o.why = v[i].why;
        strcpy_s(o.label, sizeof(o.label), v[i].label);
        strcpy_s(o.note, sizeof(o.note), v[i].note);
        o.key = (WORD)(XVarHashKey(v[i]) - kXVarKeyBase);
    }
    return k;
}
// The human-skin list walks the live triggers: at most every 60 frames, and never while the table is under the mouse or
// one of its variant rows is armed ("Really?"), so rows do not move under the mouse between the two clicks.
static void XRefreshVariants(const OSnap& o) {
    const int fr = ImGui::GetFrameCount();
    const bool same = g_xvT == o.ref.t && g_xvVt == o.ref.tVt;
    if (same && fr >= g_xvFrame && fr - g_xvFrame < 60) return;
    const int armed = GPConfirmArmedOp(o.ref.t);
    if (same && ((g_xtHover && g_xtHoverFrame == fr - 1) || (armed >= kXVarKeyBase && armed <= kXVarKeyBase + 0xFFFF))) return;
    g_xvT = o.ref.t; g_xvVt = o.ref.tVt; g_xvFrame = fr;
    g_xvN = XVarsSEH(o, g_xv);
    for (int i = 0; i < g_xvN; i++) { // identity key; the (rare) clash with an earlier row probes on
        int k = XVarHashKey(g_xv[i]);
        for (bool clash = true; clash;) {
            clash = false;
            for (int j = 0; j < i; j++)
                if (g_xvKey[j] == k) { clash = true; k = kXVarKeyBase + ((k - kXVarKeyBase + 1) & 0xFFFF); break; }
        }
        g_xvKey[i] = k;
    }
}
static bool XRow(const char* label, const char* why, int key, DWORD t, const char* note) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const bool pressed = GPConfirmButton(label, why, key, t, true); // always two clicks; disabled with the reason as tooltip
    ImGui::TableSetColumnIndex(1);
    if (why[0]) ImGui::TextDisabled("%s", note);
    else ImGui::TextUnformatted(note);
    if (why[0] && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", why);
    return pressed;
}
static void QueueX(const OSnap& o, int op, int vkind, DWORD val, int arg0, DWORD arg1, const char* name) {
    GPObjReq q;
    ReqInit(&q, o, op);
    q.flags = GPOQ_CONFIRMED;
    q.a = (DWORD)vkind; q.b = val; q.args[0] = arg0; q.args[1] = (int)arg1;
    strncpy_s(q.name, sizeof(q.name), name ? name : "", _TRUNCATE);
    GPQueueObj(q);
}
static GPEnemyRef ERefOf(const OSnap& o) { // the enemy ops' fingerprint (gpig_enemy.cpp Resolve re-checks every field)
    GPEnemyRef r;
    memset(&r, 0, sizeof(r));
    r.t = o.ref.t; r.tVt = o.ref.tVt; r.sub = o.ref.sub; r.idx = o.ref.idx;
    r.item = o.item; r.h = o.h; r.hVt = o.hVt; r.ctrl = o.ctrl; r.cVt = o.cVt;
    return r;
}

static void DrawExperimental(const OSnap& o) {
    if (!ProxyCfg()->experimentalActions) return; // v1.5: the section exists only while the option is on (closed by default)
    if (!ImGui::CollapsingHeader("Experimental (composed actions, untested)###oexp")) return;
    ImGui::TextColored(kWarn, "Not runtime-tested yet: two clicks each, every step in the Action log. Back up your save first.");
    const bool mo = ClassHasHandler(o.cls, g_hMO) && GPIsMOType(o.type);
    const char* fw = !GPFeatureOk(GF_EXP_ACTIONS) ? GPFeatureWhy(GF_EXP_ACTIONS)
                     : o.flow != 3                ? "only while playing (game flow 3): close the visor / pause"
                     : g_xj.active                ? "another experimental action is running (the job line at the top)"
                                                  : "";
    const char* base = fw[0] ? fw
                       : !mo ? "MO_ triggers only (0x21 / 0xBB / 0x75 are MO message cases)"
                       : !o.placed ? "runtime-created: once bodyless it is reaped (0x46D4C0), never respawned"
                       : (o.st & 2) ? "dead trigger (state bit 1): the engine drops every message"
                       : IsTemplateMO(o) ? "spawn template: the messages would go to all its clones (0x42FC3E); use Messages"
                                         : "";
    char g75b[240], g21b[240];
    const char* g75 = SnapGate(o, kMsg | 0x75, g75b, sizeof(g75b));
    const char* g21 = o.body ? SnapGate(o, kMsg | 0x21, g21b, sizeof(g21b)) : NULL; // v1.6: Respawn despawns with 0x21
    const bool alive = o.body && !(o.itemFlags & 0x10) && !o.dying;
    const char* revWhy = base[0] ? base : alive ? "it is alive (has a body): use Respawn" : g75 ? g75 : "";
    const char* resWhy = base[0] ? base : g21 ? g21 : "";          // class swaps: 0x75 is gated for the new class
    const char* res75 = resWhy[0] ? resWhy : g75 ? g75 : "";      // same class / slot variants
    GPLLInfo ll;
    const bool swapUnsafe = GPLevelLogicOf(o.ref.t, &ll) && ll.swapUnsafe;
    char note[256];
    if (!ImGui::BeginTable("##oxt", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthFixed, 230.0f * GPOverlayScaleNow()); // buttons never move
    ImGui::TableSetupColumn("what");
    const char* stored = !o.keyValid ? "no persistence key" : o.stored == 2 ? "stored 2 dead" : o.stored == 1 ? "stored 1 weaponised" : "stored 0";
    _snprintf_s(note, sizeof(note), _TRUNCATE, "(waits for a dying body to go; also undoes a 0x21 despawn) clears the stored state (%s) "
                "-> 0xBB allow respawn -> 0x75 spawn now", stored);
    if (XRow("Revive", revWhy, 0xB0000, o.ref.t, note)) QueueX(o, OOP_XREVIVE, GPXV_NONE, 0, 0, 0, "");
    // v1.6: 0x21 (stays gone until our 0xBB), not 0x79 (the engine respawns the old variant in the same frame)
    _snprintf_s(note, sizeof(note), _TRUNCATE, "0x21 despawn (stays gone) -> body gone -> stored 2 cleared (1 kept) -> 0xBB -> 0x75 (%s)", stored);
    if (XRow("Respawn", res75, 0xB0001, o.ref.t, note)) QueueX(o, OOP_XRESPAWN, GPXV_NONE, 0, 0, 0, "");
    if (mo) {
        XRefreshVariants(o);
        for (int i = 0; i < g_xvN; i++) {
            const XVar& v = g_xv[i];
            const char* rw = v.kind == GPXV_CLASS ? resWhy : res75;
            const char* why = rw[0] ? rw : v.current ? "this is the current variant" : v.why ? v.why : "";
            char lbl[64];
            _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "Respawn as %s", v.label);
            _snprintf_s(note, sizeof(note), _TRUNCATE, "%s%s", v.note, v.kind == GPXV_CLASS && swapUnsafe ? "; Level logic: SWAP UNSAFE here" : "");
            if (XRow(lbl, why, g_xvKey[i], o.ref.t, note)) QueueX(o, OOP_XRESPAWN, v.kind, v.val, v.arg0, v.arg1, v.label);
        }
    }
    const char* ew = fw[0] ? fw
                     : !(o.body && o.isEnemy && o.ctrl) ? "needs a spawned enemy body (XItemHandler_Enemy with its controller)"
                     : (o.itemFlags & 0x10)             ? "body pending delete"
                     : (o.itemFlags & 0x1000)           ? "item flag 0x1000 set (refused like every enemy op)"
                     : o.dying                          ? "dying (Death task)"
                                                        : "";
    const char* iw = ew[0] ? ew : o.cMode == M_ACTIVE ? "already Active (4C): the engine path skips it too (0x412712)" : "";
    if (XRow("Instant weaponise", iw, 0xB0100, o.ref.t,
             "the engine's instant path 0x412719: Xf want/is = 1, SetWeaponised(1), vt[8](4C); no Transform animation, no stored 1"))
        GPQueueEnemy(ERefOf(o), EOP_INSTANT_WEAPONISE, 2, 0.0f);
    if (o.type == 138) { // MO_Berserk (gpig_trigtypes.h): the fields the Microwave cook sets (0x507A50), live
        if (XRow("Berserk: allied", ew, 0xB0201, o.ref.t, "+0x165 = 1, +0x164 = 0, ally delay 0.7 s: its own update then calls SetAllied (0x551D90)"))
            GPQueueEnemy(ERefOf(o), EOP_BERSERK_VARIANT, 3, 0.0f);
        if (XRow("Berserk: hostile", ew, 0xB0200, o.ref.t, "+0x165 = 0, +0x164 = 1 (death drop mask 0x8040), delay cancelled, un-allied if allied"))
            GPQueueEnemy(ERefOf(o), EOP_BERSERK_VARIANT, 2, 0.0f);
    }
    ImGui::EndTable();
    g_xtHoverFrame = ImGui::GetFrameCount(); // EndTable's ItemAdd(OuterRect) is the last item (as GPStableRowsEnd)
    g_xtHover = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
}

// ---- 9. log ----
static void DrawLog() {
    if (!ImGui::CollapsingHeader("Action log###olog", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const int n = g_ologN < OLOG_N ? g_ologN : OLOG_N;
    if (!n) { ImGui::TextDisabled("No object action yet. Each action logs its result, the state diff and 60 ticks of changes."); return; }
    ImGui::BeginChild("##ologc", ImVec2(0, 160 * GPOverlayScaleNow()), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = g_ologN - n; i < g_ologN; i++) ImGui::TextUnformatted(g_olog[i % OLOG_N]);
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
    if (ImGui::SmallButton("Clear###ologclr")) g_ologN = 0;
    if (g_watch.active) { ImGui::SameLine(); ImGui::TextColored(kInfo, "watching %d more ticks", g_watch.left); }
}

// ============================================================================================
// v1.5 section exports (unified Target tab)
// ============================================================================================
static const OSnap* SnapOk(const GPLock* lk) {
    if (!lk || !lk->t || !GPFeatureOk(GF_OBJ_PANEL)) return NULL;
    const OSnap* o = Snap(lk);
    return o->ok ? o : NULL;
}

const char* GPObjSnapWhy(const GPLock* lk) {
    if (!lk || !lk->t) return "no focus";
    if (!GPFeatureOk(GF_OBJ_PANEL)) return GPFeatureWhy(GF_OBJ_PANEL);
    const OSnap* o = Snap(lk);
    return o->ok ? "" : o->why;
}

int GPObjDrawActionRows(const GPLock* lk) {
    const OSnap* o = SnapOk(lk);
    if (!o) return 0;
    ImGui::PushID("oquick");
    const int n = DrawActionRows(*o);
    ImGui::PopID();
    return n;
}
void GPObjDrawStateLine(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (o) DrawStateLine(*o); }
void GPObjDrawMessages(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("omsgs"); DrawMessages(*o); ImGui::PopID(); }
void GPObjDrawScript(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("oscript"); DrawScript(*o); ImGui::PopID(); }
void GPObjDrawLifecycle(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("olife"); DrawLifecycle(*o); ImGui::PopID(); }
void GPObjDrawLinks(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("olinks"); DrawLinks(*o); ImGui::PopID(); }
void GPObjDrawDetails(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("ohdr"); DrawDetails(*o); ImGui::PopID(); }
bool GPObjDetailsHasKey(const GPLock* lk) { const OSnap* o = SnapOk(lk); return o && o->keySlot >= 0; } // its persistence key line
void GPObjDrawData(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("odata"); DrawData(*o); ImGui::PopID(); }
void GPObjDrawRaw(const GPLock* lk) { const OSnap* o = SnapOk(lk); if (!o) return; ImGui::PushID("oraw"); DrawRaw(*o); ImGui::PopID(); }
void GPObjDrawExperimental(const GPLock* lk) {
    if (!ProxyCfg()->experimentalActions) return; // the section exists only while the option is on
    if (!lk || !lk->t) return;
    if (!GPFeatureOk(GF_OBJ_PANEL)) { ImGui::TextColored(kBad, "Experimental actions refused: %s", GPFeatureWhy(GF_OBJ_PANEL)); return; }
    const OSnap* o = SnapOk(lk);
    if (!o) return;
    ImGui::PushID("oexp");
    DrawExperimental(*o);
    ImGui::PopID();
}
void GPObjDrawLog() { DrawLog(); }

// v1.5: a message Send button for the lock with the Messages section's gates (catalog row, hard gates, two-click rule) and
// its key (0x20000 + id: the same armed state as that id's Messages row). Used by the generated engine entries that the
// engine reaches through a message case (e.g. TableLamp DA / DB). Disabled with the reason when the panel cannot draw.
bool GPObjDrawSendButton(const GPLock* lk, DWORD msg, const char* label, float minW) {
    const OSnap* o = SnapOk(lk);
    if (!o) { GPOpButton(label, GPObjSnapWhy(lk)[0] ? GPObjSnapWhy(lk) : "object panel unavailable", minW); return false; }
    SendView v;
    ViewSend(*o, msg, (msg >> 16) == 0x4108 ? RowOf(o->cls, msg & 0xFFFF) : -1, NULL, &v);
    const int key = (msg >> 16) == 0x4108 ? 0x20000 + (int)(msg & 0xFFFF) : 0x30000 + (int)(((msg >> 16) * 0x9E37u + msg) & 0xFFFF);
    return SendButtonW(*o, v, label, key, minW);
}

// ============================================================================================
// v1.5 engine-data accessors for the picker (gpig_core.cpp); callers hold an SEH frame
// ============================================================================================
static_assert((int)GPOCF_THING == (int)GPFAMF_THING && (int)GPOCF_ENEMY == (int)GPFAMF_ENEMY, "family flags");

int GPObjFamilyFlags(DWORD fam, const char** name) {
    for (int i = 0; i < kGPOCFamilyN; i++)
        if (kGPOCFamilies[i].fam == fam) { if (name) *name = Str(kGPOCFamilies[i].name); return kGPOCFamilies[i].flags; }
    if (name) *name = "?";
    return -1;
}

bool GPObjIsContainer(DWORD t) { // class OB_Container (generated GPOCC_CONTAINER) or the IO_Container visual file
    const int cls = ClassOfVt(Rd(t));
    if (cls >= 0 && (kGPOCClasses[cls].flags & GPOCC_CONTAINER)) return true;
    return Rd(t + 0x11C) == kVisContainer;
}

int GPObjStateText(DWORD t, int type, char* buf, size_t cap) {
    if (!cap) return GPST_NA;
    buf[0] = 0;
    size_t n = 0;
    const DWORD st = Rd(t + 0x110), gf = Rd(t + 0x10C);
    Cat(buf, cap, &n, "%s%s", (st & 2) ? "dead" : (st & 1) ? "awake" : "asleep", (gf & 1) ? ", disabled" : "");
    DWORD d[16];
    for (int k = 0; k < 16; k++) d[k] = Rd(t + 0x0C + 4 * k);
    const int cls = ClassOfVt(Rd(t));
    char bits[64];
    size_t bn = 0;
    bits[0] = 0;
    if (SlotBitsText(cls, type, d, true, bits, sizeof(bits), &bn)) Cat(buf, cap, &n, ", %s", bits);
    bool stateSet = false; // a set GPSB_STATE bit (door LOCKED / OPEN) colours the tag like a transient state
    for (int i = 0; i < kGPOCSlotBitN; i++) {
        const GPOCSlotBit& b = kGPOCSlotBits[i];
        if ((b.flags & GPSB_STATE) && SlotBitMatch(b, cls, type) && ((d[b.slot] >> b.bit) & 1)) stateSet = true;
    }
    if (GPObjIsContainer(t) && Rb(t + 0x137)) Cat(buf, cap, &n, ", opened");
    return (st & 2) ? GPST_DEAD : ((gf & 1) || stateSet) ? GPST_TRANSIENT : GPST_NA;
}

// ---- v9.5 object begin ----
// ============================================================================================
// MCP export of the Target tab's catalog message rows (entity.actions / entity.invoke keys 0xF0000..0xFFFFF; F5)
// ============================================================================================
// The RPC drain runs on the main thread at Present, between overlay frames. The rows are built by the tab's own code (Gather,
// ViewSend, FirstClass, AreaBlock ...) on a snapshot of the ASKED trigger, which may differ from the overlay's focus: the overlay's
// analysis cache (g_oa) and asleep-script request (g_blobWant) are saved around the call and restored, so the overlay sees nothing.
static OSnap g_osR;          // the RPC snapshot (main thread)
static OAnal g_oaSave;
static GPObjRef g_blobWantSave;

static void RpcEnd() {
    memcpy(&g_oa, &g_oaSave, sizeof(g_oa));
    g_blobWant = g_blobWantSave;
}
static bool RpcBegin(const GPObjRef& ref, const char** why) {
    *why = "";
    if (GetCurrentThreadId() != g_mainTid) { *why = "not on the main thread"; return false; }
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) { *why = "only in a level (game flow 3 or 4)"; return false; }
    if (!GPFeatureOk(GF_OBJ_PANEL)) { *why = GPFeatureWhy(GF_OBJ_PANEL); return false; }
    memcpy(&g_oaSave, &g_oa, sizeof(g_oa));
    g_blobWantSave = g_blobWant;
    memset(&g_osR, 0, sizeof(g_osR));
    g_osR.flow = flow;
    GPLock lk;
    memset(&lk, 0, sizeof(lk));
    lk.t = ref.t; lk.tVt = ref.tVt; lk.sub = ref.sub; lk.map = ref.map; lk.idx = ref.idx;
    if (!GatherSEH(&g_osR, &lk)) { g_osR.ok = false; Put(g_osR.why, sizeof(g_osR.why), "exception while reading the target (it was probably freed)"); }
    if (!g_osR.ok) {
        static char w[96];
        Put(w, sizeof(w), g_osR.why[0] ? g_osR.why : "target not readable");
        *why = w;
        RpcEnd();
        return false;
    }
    return true;
}

struct RowSink { GPObjActRow* out; int max, n; DWORD want; bool found; };
static bool SinkTake(RowSink* S, const GPObjActRow& R) { // true = stored (or, in want mode, matched: stop building)
    if (S->want) {
        if (R.key != S->want || S->found) return false;
        *S->out = R;
        S->found = true;
        S->n = 1;
        return true;
    }
    if (S->n >= S->max) return false;
    S->out[S->n++] = R;
    return true;
}
static bool SinkWants(const RowSink* S, DWORD key) { return !S->want || (S->want == key && !S->found); }

// One catalog message row = the tab's Send view of (class row, label) with its block reason, two-click rule and explanation.
static void MsgRow(const OSnap& o, RowSink* S, DWORD id16, int catRow, const char* labelOverride, const char* button, int group, const char* extraNote) {
    const DWORD key = GPOK_MSG + (id16 & 0xFFF);
    if (!SinkWants(S, key)) return;
    SendView v;
    ViewSend(o, kMsg | id16, catRow, labelOverride, &v);
    GPObjActRow R;
    memset(&R, 0, sizeof(R));
    R.key = key; R.group = group; R.msg = kMsg | id16; R.target = o.ref;
    R.raw = v.row < 0;
    if (v.block) Put(R.why, sizeof(R.why), v.block);
    R.confirm = v.need;
    if (v.need) ConfirmText(o, v, R.confirmWhy, sizeof(R.confirmWhy));
    NoteText(o, v, R.note, sizeof(R.note));
    if (extraNote && extraNote[0]) { size_t n = strlen(R.note); Cat(R.note, sizeof(R.note), &n, "%s", extraNote); }
    if (button) Put(R.label, sizeof(R.label), button);
    else _snprintf_s(R.label, sizeof(R.label), _TRUNCATE, "Message %02X: %.60s", (unsigned)id16, v.label[0] ? v.label : "(no catalog row)");
    SinkTake(S, R);
}
static void ParentRef(const OSnap& o, GPObjRef* r) {
    memset(r, 0, sizeof(*r));
    r->t = o.par.t; r->tVt = o.par.vt; r->sub = o.par.sub; r->map = o.ref.map; r->idx = o.par.idx;
}
static void AreaRows(const OSnap& o, RowSink* S) {
    if (o.par.type < 0) return;
    GPObjActRow R;
    if (IsDistanceType(o.par.type) && SinkWants(S, GPOK_AREA_UNLOAD)) {
        const char* aw = AreaBlock(o);
        char st[420], lt[900];
        AreaTexts(o, st, sizeof(st), lt, sizeof(lt));
        memset(&R, 0, sizeof(R));
        R.key = GPOK_AREA_UNLOAD; R.group = GPOG_ACTIONS; R.msg = kMsg | 0x21; R.toParent = true; R.confirm = true;
        ParentRef(o, &R.target);
        Put(R.label, sizeof(R.label), "Unload area (21)");
        Put(R.note, sizeof(R.note), st);
        if (aw) Put(R.why, sizeof(R.why), aw);
        _snprintf_s(R.confirmWhy, sizeof(R.confirmWhy), _TRUNCATE, "Two clicks: hides everything listed. %s", lt);
        SinkTake(S, R);
    }
    if (SinkWants(S, GPOK_AREA_ENABLE)) {
        const OLink& P = o.par;
        const char* fw = FeatWhy(o, GF_OBJ_MSGS);
        memset(&R, 0, sizeof(R));
        R.key = GPOK_AREA_ENABLE; R.group = GPOG_ACTIONS; R.msg = kMsg | 0x22; R.toParent = true; R.confirm = true;
        ParentRef(o, &R.target);
        Put(R.label, sizeof(R.label), "Enable parent (22)");
        Put(R.why, sizeof(R.why), fw[0] ? fw : !(P.gf & 1) ? "the parent is enabled" : "");
        _snprintf_s(R.note, sizeof(R.note), _TRUNCATE, "parent %s #%u: %s%s; msg 0x22 (enable) reloads an unloaded area", GPTrigTypeName(P.type), (unsigned)P.idx,
                    (P.st & 1) ? "awake" : "ASLEEP", (P.gf & 1) ? ", disabled: contents stay frozen" : ", enabled");
        Put(R.confirmWhy, sizeof(R.confirmWhy), "Two clicks: msg 0x22 to the disabled parent; an enabled squad / spawn controller runs its own logic.");
        SinkTake(S, R);
    }
}
static void BuildRows(const OSnap& o, RowSink* S) {
    const GPOCClass* C = o.cls >= 0 ? &kGPOCClasses[o.cls] : NULL;
    bool used[0x1000];
    memset(used, 0, sizeof(used));
    // Actions table: Quick rows (class + visual-keyed), as DrawActionRows draws them. Drop loot / Spawn contents are the existing
    // AK_VIS / AK_LIFE rows; the 0x21 / 0x22 Quick rows are replaced by the first-class Disable / Enable rows below.
    for (int pass = 0; pass < 2; pass++) {
        const int cnt = pass == 0 ? (C ? C->nQuick : 0) : kVisQuickN;
        for (int i = 0; i < cnt; i++) {
            const GPOCQuick& qk = pass == 0 ? kGPOCQuick[C->firstQuick + i] : kGPOCVisQuick[i];
            if (pass == 0 ? VisOverrides(o, qk) : !VisRowOn(o, i)) continue;
            if (qk.kind != GPOCQ_MSG || qk.id >= 0x1000 || used[qk.id]) continue;
            if ((qk.id == 0x21 || qk.id == 0x22) && FirstClass(o, qk.id)) continue;
            used[qk.id] = true;
            char sl[32], lbl[48];
            ShortLabel(Str(qk.label), sl, sizeof(sl));
            _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s (%02X)", sl, (unsigned)qk.id);
            MsgRow(o, S, qk.id, RowOf(o.cls, qk.id), Str(qk.label), lbl, GPOG_ACTIONS, NULL);
        }
    }
    for (int e = 0; e < 2; e++) {
        const DWORD id16 = e == 0 ? 0x21 : 0x22;
        if (!FirstClass(o, id16)) continue;
        used[id16] = true;
        MsgRow(o, S, id16, RowOf(o.cls, id16), NULL, e == 0 ? "Disable (21)" : "Enable (22)", GPOG_ACTIONS,
               (e == 0 && o.par.type >= 0) ? " [this object only: its parent stays awake, the area stays loaded]" : "");
    }
    AreaRows(o, S);
    // Messages table: class rows, instance-script ids, cue rows, live waits (0x4108 ids; other full ids go through the raw send)
    MsgUnion U;
    BuildMsgUnion(o, &U);
    for (int i = 0; i < U.n; i++) {
        if ((U.ids[i] >> 16) != 0x4108) continue;
        const DWORD id16 = U.ids[i] & 0xFFFF;
        if (id16 >= 0x1000 || used[id16]) continue;
        used[id16] = true;
        const int cue = U.cueOf[i];
        char tag[96] = "";
        size_t tn = 0;
        if (cue >= 0) Cat(tag, sizeof(tag), &tn, " [cue %d%s]", cue, (cue > 0 && !o.cue[cue]) ? " undefined: jumps to time 0" : "");
        bool isWait = false;
        for (int w = 0; w < U.nw; w++) if (U.waits[w] == U.ids[i]) isWait = true;
        if (isWait) Cat(tag, sizeof(tag), &tn, " [BaseScript wait]");
        MsgRow(o, S, id16, U.rows[i], (cue >= 0 && U.rows[i] < 0) ? Str(kGPOCCues[cue].label) : NULL, NULL, GPOG_MESSAGES, tag);
    }
}
static void FillLife(const OSnap& o, GPObjLifeNotes* L) {
    memset(L, 0, sizeof(*L));
    char shortTxt[200];
    L->sleepWarn = SleepNote(o, shortTxt, sizeof(shortTxt), L->sleep, sizeof(L->sleep));
    L->removeWarn = RemoveBodyNote(o, L->removeShort, sizeof(L->removeShort), L->removeLong, sizeof(L->removeLong));
}

int GPObjActionRows(const GPObjRef& ref, GPObjActRow* out, int max, GPObjLifeNotes* life, const char** why) {
    if (!RpcBegin(ref, why)) return 0;
    RowSink S;
    S.out = out; S.max = max; S.n = 0; S.want = 0; S.found = false;
    BuildRows(g_osR, &S);
    if (life) FillLife(g_osR, life);
    RpcEnd();
    return S.n;
}
bool GPObjActionRowOf(const GPObjRef& ref, DWORD key, GPObjActRow* out, const char** why) {
    if (!RpcBegin(ref, why)) return false;
    RowSink S;
    S.out = out; S.max = 1; S.n = 0; S.want = key; S.found = false;
    BuildRows(g_osR, &S);
    RpcEnd();
    if (!S.found) *why = "no such row for this trigger's class (entity.actions lists the rows)";
    return S.found;
}
bool GPObjLifeNotesOf(const GPObjRef& ref, GPObjLifeNotes* out) {
    const char* why;
    if (!RpcBegin(ref, &why)) return false;
    FillLife(g_osR, out);
    RpcEnd();
    return true;
}
// ---- v9.5 object end ----
