// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN F15: enemy state switcher (look at an enemy or dormant appliance -> readout -> engine-driven operations).
// v1.3a (proxy v9.3a): actions are DERIVED FROM THE ENGINE, not hand-picked per class:
//   * Modes = the controller's registered modes (ctrl+0x10/+0x14) matched against the generated gpig_modetab.h
//     (en/up/ex fingerprint, category, tags, leave rules); switch through ctrl vt[8] 0x5BFA30.
//   * Make dormant v2: no base-mode
//     wait; hopper/flyer pre-phases, Move stop + drive-task cleanup + TransformBack through the Transform motor function
//     vt[8](0x61000050), SetWeaponised(0) + PersistState(0), then the table's controller route (vt[8](Inactive) = class
//     reset, forced 4B fallback), MotionSensor laser holster.
//   * Hold v2, engine stun / unstun (XMotorTask_Stun 0x42F980 / 0x40CC40), Weaponise / Ally / Kill as engine calls.
//   * v1.4 stun fix (user test 2026-11-09): Stun = the class's own engine stun (gpig_stuntab.h): the timed stun MODE
//     (Security 75 = the Mooch hit + op 0x85 setter) or the damage stun (task + class reaction vt[21] with the player as
//     the source) + the flash-path blind; Unstun = op 0x85(1, 0) / the class end-stun message / 0x40CC40.
// Removed in v1.3a: class groups A-D (+ CF_* flags), the base-mode list + 5 s latch, EggFan take-off/detonate buttons
// (now Modes rows B1/66), the Raw SetMode stub. v1.3 (step 3, cleanup rule): the d-slot pokes EggFan radius d6 and Mouse
// roam d6 are rows of the generic Data editor (gpig_objact.cpp, labels from gpig_objcat.h); only the size-checked field
// pokes (EggFan ctrl+0xF8, Coffee h+0x69C, Iron ctrl+0xF5) and the Food Processor live-liquid composite stay here. Every address is covered by gpig_sigs.h (GF_ENEMY_*) or the runtime
// table check in GPEnemyTablesOk(). Static analysis only: v1.3a had not run in game when it was written.
// v1.5 (proxy v9.3c, unified Target tab): GPEnemyPredictAfter (the VERIFIED base decision trees over gen ver 3 derive data:
// the Actions / Advanced follow-up text and the Action log's "flags 694/695/697 predict" line), GPEnemyEntriesOf (generated kGPMEntries),
// EOP_DEVICE_POWER (entry kind VT61 = gamescript op 0x85's setter: Disable / Enable), every op logs into the Action log
// (before -> after diff, 60-tick watch with the observed mode at +1 / +10), GPEnemyFrame ([Target] TraceModes follows the
// lock). Removed: EOP_CLEAR_STORED (the generic Advanced > More "Clear stored state" replaces it) and its 0x476CE0 pointer.
//
// v9.5 (F13 / F12): Stun reports what the current mode's own code does with the stun task (generated gpig_stuntab.h kGPSReads:
// which mode implementations read it, what they switch to) and a mode watch reports what the mode did (took it / ignored it /
// the engine consumed it); Force stun (EOP_FORCE_STUN) enters the class's own Stunned mode directly. The Action log says "ran"
// and quotes the flag-tree prediction only for the ops that change the flags or the mode. Make dormant's outcome and its job
// events follow its real state (running / finished in the op's own tick / refused).
//
// Threads:
//   * Readout of the lock (GPGatherEnemy; v1.5: the picker is gpig_core.cpp) runs in the overlay frame (EndScene/Present, main thread) and only READ memory.
//   * Every write and every engine call runs in the TICK drain (Hook_Tick at 0x458A3A, flow 3, main thread, right
//     before UpdateTriggers), after Resolve() re-validated the target fingerprint in that same tick.
#include "gpig_internal.h"
#include "gpig_rpc.h" // v9.5 F12: GPRpcJobState (the assistant call's outcome follows the job's real state)
#include "gpig_trigtypes.h"
#include "gpig_modetab.h" // generated (gen_modetab.py): include in THIS translation unit only
#include "gpig_stuntab.h" // generated (gen_stuntab.py, v1.4 stun fix): include in THIS translation unit only
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

static_assert(kGPMBuildTs == 0x4A27C5EFu, "gpig_modetab.h is for another exe build");
static_assert(kGPMGenVer >= 3u, "gpig_modetab.h gen ver 3 (derive + kGPMEntries, unified Target tab) needed: re-run gen_modetab.py");
// v1.4 stun fix: gpig_stuntab.h check result (StunTablesCheck, run from GPEnemyTablesOk)
static bool g_stOk = false;
static char g_stWhy[128] = "not checked";
static bool StunTablesCheck();
// v9.5 F13: gpig_stuntab.h kGPSReads (which mode code looks at the stun task) vs the exe; a mismatch only turns the stun-task
// words and Force stun's task mode off (g_srWhy), never the panel
static bool g_srOk = false;
static char g_srWhy[128] = "not checked";
static bool StunReadsCheck();
static_assert(GPMCAT_FREE == GPC_FREE && GPMCAT_STICKY == GPC_STICKY && GPMCAT_CONFIRM == GPC_CONFIRM &&
                  GPMCAT_BLOCK == GPC_BLOCK, "GPMCAT_* must match gpig_tags.h GPConfirm");

// ============================================================================================
// Engine addresses (2009-06-04 Steam build)
// ============================================================================================
static const DWORD kObjTable = 0x0091385C;      // object-state table {entries, count, cap}; entry {u16 key, u16 value}
static const DWORD kIdxDeathTask = 0x00915634;  // motor task slot index globals (tasks = [h+0x4EC])
static const DWORD kIdxXfTask = 0x00915648, kIdxStunTask = 0x00915630, kIdxMoveTask = 0x009155F4,
                   kIdxJumpTask = 0x009155F8, kIdxFlyTask = 0x00915658, kIdxIdleTask = 0x009156D8;
static const DWORD kChrCount = 0x00904DF0, kChrRows = 0x00904DF4; // msc_chrctr rows, stride 0x70 (0x5352E0)
static const DWORD kPlayer = 0x00912AA4; // v1.5: the scan target / aim ray reads moved to the picker (gpig_core.cpp)
static const DWORD kCI_Enemy = 0x0070BF80;      // XItemHandler_Enemy class-info (size 0x69C)
static const DWORD kVtSetMode = 0x005BFA30;     // vt[8] of all 41 enemy controllers and every motor function
static const DWORD kGroupBExit = 0x00572960;    // ctrl vt[36] (4C exit) of Shredder/Toaster = engine un-weaponise
static const DWORD kMSensorStunDur = 0x00571190; // MotionSensor ctrl vt[20]: stun seconds = trig+0x20 when > 0 (0x5711CE)
static const DWORD kLaserGuideVt = 0x0071607C;  // XItemHandler_WeaponLaserGuide; vt[60] = 0x590490 holster
static const DWORD kLaserHolsterFn = 0x00590490;

static const DWORD M_INACTIVE = 0x61000000, M_DORMANT = 0x6100004B, M_XFORM = 0x61000020, M_ACTIVE = 0x6100004C,
                   M_HOLD = 0x6100005C, M_SWEEP = 0x6100005B, M_XF_BACK = 0x61000050, M_FLY_LAND = 0x61000006;

// size-checked field pokes + readouts (v1.3: the d-slot pokes moved to the generic Data editor, gpig_objact.cpp)
static const DWORD VT_T_EGGFAN = 0x006F355C, VT_T_EGGFANMOVING = 0x006F35BC, VT_T_BLENDER = 0x006F2FF4,
                   VT_T_MOUSE = 0x006F3104, VT_T_BERSERK = 0x006F5E7C;
static const DWORD VT_C_EGGFAN = 0x0070E224, VT_C_IRON = 0x0070FADC;
// v1.4 experimental Berserk variant: controller 0x70D1A4 (size 0xFC: +0xF4 ally delay timer, E_BerserkCtrlInit /
// E_BerserkAllyTimer), ally delay float [0x6F2D68] = 0.7 (D_BerserkAllyDelay)
static const DWORD VT_C_BERSERK = 0x0070D1A4, kBerserkAllyDelay = 0x006F2D68;
static const DWORD VT_H_BLENDER = 0x0070D3AC, VT_H_COFFEE = 0x0070D84C, VT_H_CDPLAYER = 0x0070D66C;
static const DWORD SUB_BLENDER = 0x1F000092;

// Engine functions (thiscall, called through __fastcall with a dummy EDX; ret sizes verified)
typedef void(__fastcall* SetWeap_t)(void* h, void* edx, int on);                 // 0x53FF60 (u8) ret 4
typedef void(__fastcall* Persist_t)(void* h, void* edx, int v);                  // 0x540020 (int) ret 4
typedef BYTE*(__fastcall* GetTask_t)(void* motor, void* edx, int create);         // 0x411E40 / 0x40CB50 / 0x42F980 ret 4
typedef bool(__fastcall* SetMode_t)(void* obj, void* edx, DWORD id);              // vt[8] 0x5BFA30 ret 4
typedef void(__fastcall* SetAllied_t)(void* ctrl, void* edx, int on, float secs); // ctrl vt[43] ret 8 (5 variants)
typedef void(__fastcall* ThisVoid_t)(void* p, void* edx);                         // 0x552910, 0x40CC40, 0x590490: plain ret
typedef DWORD(__fastcall* FindWeap_t)(void* inv, void* edx, int id);              // 0x5711F0 ret 4 (ecx = *(h+0x514))
typedef float(__fastcall* GetYaw_t)(void* h, void* edx);                          // 0x534E50 plain ret, result in ST0
typedef void*(__fastcall* TaskDtor_t)(void* task, void* edx, int flags);          // task vt[0] deleting dtor, ret 4 (0x4BA940)
static const SetWeap_t GameSetWeaponised = (SetWeap_t)0x0053FF60;
static const Persist_t GamePersistState = (Persist_t)0x00540020;
static const GetTask_t GameGetTransformTask = (GetTask_t)0x00411E40;
static const GetTask_t GameGetDeathTask = (GetTask_t)0x0040CB50;
static const GetTask_t GameGetStunTask = (GetTask_t)0x0042F980;
static const ThisVoid_t GameUnstun = (ThisVoid_t)0x0040CC40;
static const ThisVoid_t GameBlenderTexture = (ThisVoid_t)0x00552910;
static const FindWeap_t GameInvFindWeapon = (FindWeap_t)0x005711F0;
static const GetYaw_t GameGetYaw = (GetYaw_t)0x00534E50;
static const DWORD kSetAlliedFns[5] = {0x005B1E10, 0x0056EE30, 0x00570F00, 0x00575C60, 0x0057F0D0};

// msc_chrctr display names (plain scan text of the rows that have one; chrctr_states.txt)
struct ChrName { DWORD id; const char* name; };
static const ChrName kChrNames[] = {
    {0x79130019, "Saberling Soda Cooler"}, {0x79130020, "Saberling Air Freshener"}, {0x79130027, "Berserk CPU Fan"},
    {0x7913000D, "Saberling Food Processor"}, {0x79130021, "Saberling Coffee Maker"}, {0x79130018, "Saberling CPU Fan"},
    {0x7913004C, "Saberling Desk Fan"}, {0x7913001B, "Saberling Alarm Clock"}, {0x79130015, "Saberling Electric Shaver"},
    {0x7913000F, "Saberling Extractor Fan"}, {0x79130010, "Saberling Fire Extinguisher"}, {0x7913005B, "Flying Egg Fan"},
    {0x79130008, "Saberling Vacuum Cleaner"}, {0x7913004E, "Saberling Cordless Headphones"}, {0x7913001D, "Saberling Steam Iron"},
    {0x79130009, "Saberling Microwave Oven"}, {0x7913003D, "Saberling Optical Mouse"}, {0x7913004D, "Saberling Personal CD Player"},
    {0x79130016, "Saberling Motion Sensor"}, {0x7913000C, "Saberling Paper Shredder"}, {0x7913002B, "RDV Target"},
    {0x79130011, "Saberling Satellite Dish"}, {0x7913001E, "Saberling Security Camera"}, {0x7913001F, "Saberling Security Turret"},
    {0x79130014, "Saberling Ceiling-Mounted Speaker"}, {0x79130013, "Saberling Wall-Mounted Speaker"},
    {0x79130017, "Saberling Table Lamp"}, {0x7913001C, "Saberling Torch"}, {0x79130007, "Saberling Toaster"},
    {0x79130012, "Saberling Automated Vacuum Cleaner"}, {0x7913000A, "Saberling Waffle Maker"},
    {0x7913000E, "Saberling Water Cooler"}, {0x79130050, "Saberling Radio Clock"}, {0x79130023, "Saberling Personal Computer"},
    {0x7913001A, "Human"}, {0x79130022, "Human (SWAT)"},
};

static const char* ChrNiceName(DWORD id) {
    for (size_t i = 0; i < sizeof(kChrNames) / sizeof(kChrNames[0]); i++) if (kChrNames[i].id == id) return kChrNames[i].name;
    return NULL;
}

static DWORD TrigCharId(DWORD t);
// v9.2 shared-lock label (gpig_highlight.cpp). Pure reads; caller holds an SEH frame.
const char* GPEnemyNiceName(DWORD t) { return ChrNiceName(TrigCharId(t)); }
const char* GPEnemyChrName(DWORD charId) { return ChrNiceName(charId); }

// ============================================================================================
// Pure readers (no engine calls). Callers hold an SEH frame.
// ============================================================================================
static bool InText(DWORD p) { return p >= 0x00401000 && p < 0x006F0000; }
static bool InRdata(DWORD p) { return p >= 0x006F2000 && p < 0x008F8028; }

// vt[0] of every handler / controller / motor-function class is `mov eax, imm32; ret` (class-info getter).
static DWORD ClassInfoOfVt(DWORD vt) {
    if (vt < 0x00401000 || vt >= 0x00B78000) return 0;
    const BYTE* f = (const BYTE*)Rd(vt);
    if (!InText((DWORD)f)) return 0;
    if (f[0] != 0xB8 || f[5] != 0xC3) return 0;
    return *(const DWORD*)(f + 1);
}

static bool CIIsKindOf(DWORD ci, DWORD target) {
    for (int i = 0; ci && i < 16; i++, ci = Rd(ci)) if (ci == target) return true;
    return false;
}

static void CIName(DWORD ci, char* out, size_t cap) {
    out[0] = 0;
    if (!ci) return;
    const char* n = (const char*)Rd(ci + 4);
    if ((DWORD)n < 0x00401000 || (DWORD)n >= 0x00B78000) return;
    size_t i = 0;
    while (i + 1 < cap && n[i] && (BYTE)n[i] >= 0x20 && (BYTE)n[i] < 0x7F) { out[i] = n[i]; i++; }
    out[i] = 0;
}

// MO trigger vt[18] = charId getter: `mov eax, imm32; ret` or `mov eax, [ecx+0xC]; ret` (MO_Enemy/Dummy, d0).
static DWORD TrigCharId(DWORD t) {
    const BYTE* f = (const BYTE*)Rd(Rd(t) + 18 * 4);
    if (!InText((DWORD)f)) return 0;
    if (f[0] == 0xB8 && f[5] == 0xC3) return *(const DWORD*)(f + 1);
    if (f[0] == 0x8B && f[1] == 0x41 && f[2] == 0x0C && f[3] == 0xC3) return Rd(t + 0x0C);
    return 0;
}

static DWORD ChrRow(DWORD charId) { // replica of 0x5352E0 (linear scan, stride 0x70)
    const DWORD n = Rd(kChrCount), rows = Rd(kChrRows);
    if (!rows || !charId || n > 4096) return 0;
    for (DWORD i = 0; i < n; i++) if (Rd(rows + i * 0x70) == charId) return rows + i * 0x70;
    return 0;
}

// v1.4 experimental variants (gpig_objact.cpp): the class's model files, from engine data only. Caller holds an SEH frame.
bool GPEnemyVtFiles(DWORD vt, DWORD* charId, DWORD* skin, DWORD* anim) {
    *charId = 0; *skin = 0; *anim = 0;
    if (vt < 0x00401000 || vt >= 0x00B78000) return false;
    const BYTE* f = (const BYTE*)Rd(vt + 18 * 4);
    if (!InText((DWORD)f) || f[0] != 0xB8 || f[5] != 0xC3) return false; // constant charId only (MO_Enemy / Dummy read d0)
    const DWORD id = *(const DWORD*)(f + 1), row = ChrRow(id);
    *charId = id;
    if (!row) return false;
    *skin = Rd(row + 8);
    *anim = Rd(row + 0xC);
    return true;
}

static bool ScanIdOk(DWORD id) { return (id & 0xFFFF0000) == 0x42200000; }
// SetWeaponised 0x53FF60 calls SetScanId(0) (= unscannable) unless the row's scan ids are 0x4220xxxx.
static bool RowScanOk(DWORD row) { return row && ScanIdOk(Rd(row + 0x58)) && ScanIdOk(Rd(row + 0x5C)); }

static bool KeyValid(DWORD key) { return (key & 0xFFFF0000) == 0x42000000 && (key & 0xFFFF) != 0; }

static int ObjStateRead(DWORD key) { // replica of 0x476CC0(key, 0) / find 0x476C70
    if (!KeyValid(key)) return -1;
    const DWORD entries = Rd(kObjTable), n = Rd(kObjTable + 4);
    if (!entries || n > 0x2000) return 0;
    const WORD k = (WORD)(key & 0xFFFF);
    for (DWORD i = 0; i < n; i++)
        if (*(const WORD*)(entries + 4 * i) == k) return *(const WORD*)(entries + 4 * i + 2);
    return 0;
}

static bool HandlerIsEnemy(DWORD h, DWORD* ciOut) {
    const DWORD ci = ClassInfoOfVt(Rd(h));
    if (ciOut) *ciOut = ci;
    return ci && CIIsKindOf(ci, kCI_Enemy);
}

static DWORD CtrlMode(DWORD ctrl) { const DWORD m = Rd(ctrl + 0x1C); return m ? Rd(m + 8) : 0xFFFFFFFF; }

static DWORD MotorTask(DWORD h, DWORD idxAddr) {
    const DWORD tasks = Rd(h + 0x4EC), idx = Rd(idxAddr);
    if (!tasks || idx > 255) return 0;
    return Rd(tasks + 4 * idx);
}

static bool IsEggFanTrig(DWORD t) { const DWORD v = Rd(t); return v == VT_T_EGGFAN || v == VT_T_EGGFANMOVING; }

// ---- generated tables (gpig_modetab.h) ----
static int CtrlRowOf(DWORD vt) {
    for (int i = 0; i < kGPMCtrlN; i++) if (kGPMCtrls[i].vt == vt) return i;
    return -1;
}

static const char* CtrlNameOf(int cr) { return cr >= 0 ? kGPMStr[kGPMCtrls[cr].name] : "?"; }

// Mode-object member (+0x20 enter / +0x24 update / +0x28 exit): direct code or MSVC vcall thunk
// '8B 01 FF 60 xx' / '8B 01 FF A0 imm32' -> [ctrlVt + disp] (same rule as gen_modetab.py resolve()).
static DWORD ResolveImpl(DWORD p, DWORD ctrlVt) {
    if (!InText(p)) return 0;
    const BYTE* b = (const BYTE*)p;
    if (b[0] == 0x8B && b[1] == 0x01 && b[2] == 0xFF && b[3] == 0x60) return Rd(ctrlVt + b[4]);
    if (b[0] == 0x8B && b[1] == 0x01 && b[2] == 0xFF && b[3] == 0xA0) return Rd(ctrlVt + *(const DWORD*)(b + 4));
    return p;
}

// Live mode object m (ctrl+0x14[i] or ctrl+0x1C) -> table row (design A: [m+4] == [m+0x1C] == ctrl, id [m+8], all 3
// implementations equal). -1 = no row; *match = GPMM_*.
static int MatchMode(DWORD ctrl, int cr, DWORD m, int* match) {
    *match = GPMM_BADOBJ;
    if (cr < 0 || !m || Rd(m + 4) != ctrl || Rd(m + 0x1C) != ctrl) return -1;
    const DWORD id = Rd(m + 8), cvt = kGPMCtrls[cr].vt;
    const GPMCtrl& c = kGPMCtrls[cr];
    *match = GPMM_NOTAB;
    for (int i = c.firstMode; i < c.firstMode + c.nModes && i < kGPMModeN; i++) {
        const GPMMode& r = kGPMModes[i];
        if (r.id != id) continue;
        if (ResolveImpl(Rd(m + 0x20), cvt) == r.en && ResolveImpl(Rd(m + 0x24), cvt) == r.up &&
            ResolveImpl(Rd(m + 0x28), cvt) == r.ex) { *match = GPMM_OK; return i; }
        *match = GPMM_MISMATCH;
        return -1;
    }
    return -1;
}

static DWORD FindModeObj(DWORD ctrl, DWORD id) {
    DWORD n = Rd(ctrl + 0x10);
    const DWORD arr = Rd(ctrl + 0x14);
    if (!arr || n > 64) return 0;
    for (DWORD i = 0; i < n; i++) { const DWORD m = Rd(arr + 4 * i); if (m && Rd(m + 8) == id) return m; }
    return 0;
}

static int CurModeRow(DWORD ctrl, int cr) { int mt; return MatchMode(ctrl, cr, Rd(ctrl + 0x1C), &mt); }

static const char* RowName(int row) { return row >= 0 ? kGPMStr[kGPMModes[row].name] : "?"; }

// ---- motor functions (h+0x4C0: +0x10 count, +0x14 array sorted by priority, +0x2C task slots) ----
static int MotorFnTab(DWORD vptr) {
    for (int i = 0; i < kGPMMotorFnN; i++) if (kGPMMotorFns[i].vptr == vptr) return i;
    return -1;
}
static int FnKind(DWORD fn) { const int k = MotorFnTab(Rd(fn)); return k >= 0 ? kGPMMotorFns[k].kind : GPMK_OTHER; }
static DWORD FnModeId(DWORD fn) { const DWORD m = Rd(fn + 0x1C); return m ? Rd(m + 8) : 0xFFFFFFFF; }
static const char* FnNameOf(DWORD fn) {
    const int k = fn ? MotorFnTab(Rd(fn)) : -1;
    return k >= 0 ? kGPMStr[kGPMMotorFns[k].name] : fn ? "unknown motor function" : "(none)";
}
static bool FnIsStunned(DWORD fn) { return CIIsKindOf(ClassInfoOfVt(Rd(fn)), kGPMStunnedCi); } // IsStunned 0x5B1590

static int MotorCount(DWORD M, DWORD* arr) {
    const int n = (int)Rd(M + 0x10);
    *arr = Rd(M + 0x14);
    if (!*arr || n < 0 || n > 64) return 0;
    return n;
}

// Replica of 0x5BFEE0(bit) with a NULL check on the current mode: first function (priority order) holding the bit.
static DWORD ResOwner(DWORD M, DWORD bit) {
    DWORD arr;
    const int n = MotorCount(M, &arr);
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i), cur = fn ? Rd(fn + 0x1C) : 0;
        if (cur && (Rd(cur + 0xC) & bit)) return fn;
    }
    return 0;
}

static DWORD FindFnKind(DWORD M, int kind) {
    DWORD arr;
    const int n = MotorCount(M, &arr);
    for (int i = 0; i < n; i++) { const DWORD fn = Rd(arr + 4 * i); if (fn && FnKind(fn) == kind) return fn; }
    return 0;
}

static DWORD FindStunnedFn(DWORD M) {
    DWORD arr;
    const int n = MotorCount(M, &arr);
    for (int i = 0; i < n; i++) { const DWORD fn = Rd(arr + 4 * i); if (fn && FnIsStunned(fn)) return fn; }
    return 0;
}

// first JUMP/FALL function not at Inactive (hoppers 0x56DBF0: Jump 470, Fall 450), 0 = landed
static DWORD HopperBusy(DWORD M) {
    DWORD arr;
    const int n = MotorCount(M, &arr);
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i);
        if (!fn) continue;
        const int k = FnKind(fn);
        if ((k == GPMK_JUMP || k == GPMK_FALL) && FnModeId(fn) != M_INACTIVE) return fn;
    }
    return 0;
}

static bool AllMoveInactive(DWORD M) {
    DWORD arr;
    const int n = MotorCount(M, &arr);
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i);
        if (fn && FnKind(fn) == GPMK_MOVE && FnModeId(fn) != M_INACTIVE) return false;
    }
    return true;
}

static DWORD PhysOf(DWORD item) { return item ? Rd(item + 0x148) : 0; } // GetPhys 0x4A2720
static bool PhysAirborne(DWORD item) { const DWORD p = PhysOf(item); return p && (*(const WORD*)(p + 8) & 1); }
static bool PhysGround(DWORD item) { const DWORD p = PhysOf(item); return p && (*(const WORD*)(p + 0xA) & 1); } // INFERRED

// 0x540070 replica: squad parent [t+0x94] with family 0x1E00000E and the given subtype
static bool SquadOk(DWORD t, DWORD sub) {
    const DWORD p = Rd(t + 0x94);
    return p && Rd(p + 0x100) == 0x1E00000E && Rd(p + 0x104) == sub;
}

static float StunDefaultSecs(DWORD t, DWORD h, DWORD ctrlVt) { // OnDamage 0x5B2840: [h+0x51C]+0x24; MotionSensor vt[20]
    const DWORD row = Rd(h + 0x51C);
    float s = row ? *(const float*)(row + 0x24) : 0.0f;
    if (Rd(ctrlVt + 20 * 4) == kMSensorStunDur && *(const float*)(t + 0x20) > 0.0f) s = *(const float*)(t + 0x20);
    if (!(s > 0.0f && s < 3600.0f)) s = 5.0f;
    return s;
}

const char* GPEnemyModeName(DWORD ctrlVt, DWORD mode, char* buf, size_t cap) {
    if (mode == 0xFFFFFFFF) return "(none)";
    const int cr = CtrlRowOf(ctrlVt);
    if (cr >= 0) {
        const GPMCtrl& c = kGPMCtrls[cr];
        for (int i = c.firstMode; i < c.firstMode + c.nModes && i < kGPMModeN; i++)
            if (kGPMModes[i].id == mode) { _snprintf_s(buf, cap, _TRUNCATE, "%s (%02X)", kGPMStr[kGPMModes[i].name], mode & 0xFFF); return buf; }
    }
    _snprintf_s(buf, cap, _TRUNCATE, "0x%08X", mode);
    return buf;
}

const char* GPEnemyFnName(const GPEnemyFn& f) { return f.tab >= 0 && f.tab < kGPMMotorFnN ? kGPMStr[kGPMMotorFns[f.tab].name] : "unknown motor function"; }

static void TagsText(GPTags tags, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    for (int b = 0; b < GPTB_COUNT && n + 1 < cap; b++) {
        if (!(tags & GPT(b))) continue;
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s", n ? " " : "", kGPTagName[b]);
        if (w < 0) break;
        n += (size_t)w;
    }
}

// ============================================================================================
// Runtime table check (once, from CheckSignatures at Direct3DCreate9)
// ============================================================================================
bool GPEnemyTablesOk(const char** why) {
    static char buf[128];
    __try {
        for (int i = 0; i < kGPMCtrlN; i++) {
            const GPMCtrl& c = kGPMCtrls[i];
            bool ok43 = false;
            for (int k = 0; k < 5; k++) ok43 |= c.vt43 == kSetAlliedFns[k];
            if (Rd(c.vt + 8 * 4) != kVtSetMode || Rd(c.vt + 43 * 4) != c.vt43 || !ok43 || Rd(c.vt + 36 * 4) != c.vt36 ||
                ClassInfoOfVt(c.vt) != c.ci || Rd(c.ci + 8) != c.size || c.firstMode + c.nModes > kGPMModeN) {
                _snprintf_s(buf, sizeof(buf), _TRUNCATE, "controller vtable 0x%08X (%s) does not match gpig_modetab.h", c.vt,
                            kGPMStr[c.name]);
                *why = buf;
                return false;
            }
        }
        for (int i = 0; i < kGPMMotorFnN; i++) {
            const GPMMotorFn& f = kGPMMotorFns[i];
            if (ClassInfoOfVt(f.vptr) != f.ci || Rd(f.vptr + 8 * 4) != kVtSetMode || Rd(f.ci + 8) != f.size) {
                _snprintf_s(buf, sizeof(buf), _TRUNCATE, "motor function vtable 0x%08X (%s) does not match", f.vptr, kGPMStr[f.name]);
                *why = buf;
                return false;
            }
        }
        struct HC { DWORD vt, ci, size; } hc[] = {{VT_H_BLENDER, 0x0070D298, 0x6A0}, {VT_H_COFFEE, 0x0070D824, 0x6A0},
                                               {VT_H_CDPLAYER, 0x0070D540, 0x6A0}};
        for (int i = 0; i < 3; i++)
            if (ClassInfoOfVt(hc[i].vt) != hc[i].ci || Rd(hc[i].ci + 8) != hc[i].size || !CIIsKindOf(hc[i].ci, kCI_Enemy)) {
                _snprintf_s(buf, sizeof(buf), _TRUNCATE, "handler class-info 0x%08X does not match", hc[i].ci);
                *why = buf;
                return false;
            }
        if (Rd(kCI_Enemy + 8) != 0x69C) { *why = "XItemHandler_Enemy size is not 0x69C"; return false; }
        // trigger vtables used by class-specific data pokes
        if (GPTrigTypeFromVt(VT_T_EGGFAN) != 108 || GPTrigTypeFromVt(VT_T_EGGFANMOVING) != 119 ||
            GPTrigTypeFromVt(VT_T_BLENDER) != 73 || GPTrigTypeFromVt(VT_T_MOUSE) != 147 || GPTrigTypeFromVt(VT_T_BERSERK) != 138) {
            *why = "trigger type table mismatch";
            return false;
        }
        // v1.4 stun fix: gpig_stuntab.h vs the exe. A mismatch only turns the stun extras off (logged), not the panel.
        g_stOk = StunTablesCheck();
        GPLog("enemy stun tables (gpig_stuntab.h gen %u): %s%s%s", (unsigned)kGPSGenVer, g_stOk ? "ok" : "OFF", g_stOk ? "" : ": ", g_stWhy);
        g_srOk = g_stOk && StunReadsCheck(); // v9.5 F13
        GPLog("enemy stun-task read table (kGPSReads, %d rows): %s%s%s", kGPSReadN, g_srOk ? "ok" : "OFF", g_srOk ? "" : ": ",
              g_stOk ? g_srWhy : "stun tables off");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *why = "exception while checking the tables";
        return false;
    }
    *why = "";
    return true;
}

const char* GPEnemyOpName(int op) {
    switch (op) {
    case EOP_WEAPONISE: return "Weaponise"; case EOP_DORMANT: return "MakeDormant"; case EOP_HOLD: return "Hold";
    case EOP_ALLY: return "Ally"; case EOP_UNALLY: return "UnAlly"; case EOP_KILL: return "Kill";
    case EOP_EGG_WALK: return "EggFanWalk"; case EOP_DEVICE_POWER: return "DevicePower";
    case EOP_BLENDER_LIVE: return "FoodProcessorLiveLiquid";
    case EOP_COFFEE_ARM: return "CoffeeMakerArm"; case EOP_IRON_F5: return "IronF5";
    case EOP_SETMODE: return "SetMode"; case EOP_STUN: return "Stun"; case EOP_UNSTUN: return "Unstun";
    case EOP_INSTANT_WEAPONISE: return "InstantWeaponise"; case EOP_BERSERK_VARIANT: return "BerserkVariant";
    // ---- v9.5 vision begin ----
    case EOP_VISION: return "Vision";
    // ---- v9.5 vision end ----
    case EOP_FORCE_STUN: return "ForceStun"; // v9.5 F13
    default: return "?";
    }
}

int GPEnemyOpFeature(int op) {
    if (op == EOP_INSTANT_WEAPONISE || op == EOP_BERSERK_VARIANT) return GF_EXP_ACTIONS; // v1.4 experimental
    if (op == EOP_SETMODE) return GF_ENEMY_MODES;
    if (op == EOP_STUN || op == EOP_UNSTUN || op == EOP_FORCE_STUN) return GF_ENEMY_STUN; // EOP_FORCE_STUN also needs GF_ENEMY_MODES (checked at the gates)
    if (op == EOP_DEVICE_POWER) return GF_ENEMY_STUN_MODE; // v1.5: the op 0x85 setter (E_SecSetPower, D_Sec*Vt61) + the 75 cycle
    if (op == EOP_VISION) return GF_VISION; // v9.5 (gpig_vision.cpp)
    return GF_ENEMY_OPS;
}

// ============================================================================================
// Mode switch gates (shared by the readout/UI and the TICK op: the TICK re-derives the facts from live memory)
// ============================================================================================
struct ModeFacts { DWORD cur; int curRow; bool parentOk, ironSquadOk; int ownerKind; };

static const WORD kLeaveConfirm = MF_LEAVE_SENDS_LINKS | MF_LEAVE_RELEASES_PLAYER | MF_LEAVE_UNWEAPONISES | MF_SPAWNS;

// NULL = allowed. id = the row's mode, target = the id vt[8] will get (MotionSensor 5B -> 4C redirect applied).
// *confirmWhy (may be NULL): extra two-click reason. Hard disables only for crashes, BLOCK rows and unmatched code
// (user rule); 0x37 and the CutScene / GameScript / Carried owner are soft (INFERRED) risks.
static const char* ModeGate(const ModeFacts& f, DWORD id, DWORD target, int row, int match, char* buf, size_t cap,
                            const char** confirmWhy) {
    if (confirmWhy) *confirmWhy = NULL;
    if (match != GPMM_OK || row < 0)
        return match == GPMM_MISMATCH ? "implementation differs from gpig_modetab.h: disabled"
             : match == GPMM_BADOBJ ? "mode object does not belong to this controller: disabled" : "not in table: disabled";
    const GPMMode& m = kGPMModes[row];
    if (m.cat == GPC_BLOCK) { _snprintf_s(buf, cap, _TRUNCATE, "blocked: %s", kGPMStr[m.why]); return buf; }
    if (target == f.cur) return target == id ? "current mode" : "already in 4C (this button enters through 4C; the engine goes on to 5B)";
    const char* soft = NULL;
    if ((f.cur & 0xFFF) == 0x37) soft = "leaves 0x37, the post-death AI-off mode (EggFan vt[41] 0x55D0D0 / 0x585120 / Torch 0x584D6B)";
    else if (f.ownerKind == GPMK_CUTSCENE || f.ownerKind == GPMK_GAMESCRIPT || f.ownerKind == GPMK_CARRIED)
        soft = "resource 1 is held by CutScene / GameScript / Carried: the switch may fight it (INFERRED soft-lock)";
    if (confirmWhy) *confirmWhy = soft;
    if (f.curRow < 0) return "current mode is not in the table (leave rules unknown)";
    const WORD cf = kGPMModes[f.curRow].flags;
    if ((cf & MF_LEAVE_NEEDS_PARENT) && !f.parentOk)
        return "leaving this mode without a parent trigger crashes (exit 0x58CF60 derefs trig+0x94 at 0x58CFCF)";
    if ((cf & MF_LEAVE_NEEDS_SQUAD) && target == M_SWEEP && !f.ironSquadOk)
        return "leaving to 5B without the squad parent crashes (exit 0x56B0E0 uses 0x540070(0x1F0000BF) unchecked)";
    return NULL;
}

// ============================================================================================
// Readout (overlay frame, read-only)
// ============================================================================================
static const char* LiquidName(DWORD v) {
    switch (v) { case 0x7D000000: return "Oil"; case 0x7D000001: return "Radioactive"; case 0x7D000002: return "Glue"; }
    return "invalid";
}

// Dormant v2 job (TICK, main thread); declared here for the readout phase tag
enum { DJ_NONE = 0, DJ_GROUPB, DJ_HOP, DJ_LAND, DJ_CORE, DJ_LASER, DJ_FLYFIX };
struct DormJob {
    GPEnemyRef ref; bool active; int phase, flags; DWORD tStart, tPhase;
    bool landStarted, ctrlDone, xfSaved, hadFly, skipTick; BYTE xfOld; char ctrlRes[112]; char coreRes[192];
};
static DormJob g_dj; // main thread only

// ============================================================================================
// v1.4 stun fix (user test 2026-11-09: "our stun plays the animation but doesn't actually produce the stun; the engine
// hit/stunned does work"). Root cause: v9.3a only created the stun task
// (+4 = seconds); nothing in the Security AI reads it (4C/72/5B/73 keep calling 0x53A1F0), so only the pose played.
// Now Stun replays what the engine itself does, picked from generated engine data (gpig_stuntab.h, gen_stuntab.py):
//   * route MODE: the class has a timed stun mode (Security 75): vt[8](75) exactly like the Mooch hit 0x578C24..0x578C30,
//     with the engine's own gates (h+0x695 != 0 at 0x578BFF, trigger vt[21]() > 0 at 0x578C22), then the op 0x85 setter
//     ctrl vt[61](1, N) (timer + power) and the enter's task refresh (0x579733..0x579758). The enter turns the senses off.
//   * route TASK: everyone else (and a dormant / zero-time Security device): the damage stun 0x5B2875..0x5B2896 (task,
//     +4, class reaction ctrl vt[21](task, source) with the player's handler as the source) plus the flash-path blind
//     aw+0xC (0x5B1D57; gate 0x5398B0 blocks sense types 1 and 3..6). GPigMAN deletes a task no Stunned function consumes.
// ============================================================================================
static_assert(kGPSBuildTs == 0x4A27C5EFu, "gpig_stuntab.h is for another exe build");
static_assert(kGPSGenVer >= 2u, "gpig_stuntab.h gen ver 2 (kGPSReads, v9.5 F13) needed: re-run gen_stuntab.py");
static_assert(GPRDW_NONE == GPSRW_NONE && GPRDW_PRESENT == GPSRW_PRESENT && GPRDW_ABSENT == GPSRW_ABSENT, "GPRDW_* must match gpig_stuntab.h GPSReadWhen");
static const DWORD kAwVt63 = 0x00538E40, kAwUpdBase = 0x00539FB0, kAwUpdSub = 0x0053B3C0; // E_AwVt63, D_AwVt
static const DWORD kDtA = 0x0090C2B0, kDtB = 0x0090C29C;   // engine scaled dt (0x576F00, 0x53A13C)
static const DWORD kUnstunFn = 0x0040CC40, kSpawnFn = 0x00492000, kShieldSub = 0x1F00008A;
typedef void(__fastcall* OnStunned_t)(void* ctrl, void* edx, void* task, void* src); // ctrl vt[21], ret 8
typedef void(__fastcall* SecPower_t)(void* ctrl, void* edx, int on, float secs);     // ctrl vt[61] 0x576EB0, ret 8
typedef float(__fastcall* TrigDur_t)(void* t, void* edx);                           // trigger vt[21], plain ret, ST0

static float F(DWORD a) { return *(const float*)a; }
static DWORD CallTarget(DWORD va) { return *(const BYTE*)va == 0xE8 ? va + 5 + (DWORD)*(const int*)(va + 1) : 0; }

// ---- generated table check (once, from GPEnemyTablesOk). A mismatch only switches the stun extras off (mode route,
// class reactions, end-stun message); the plain task route keeps working. g_stOk / g_stWhy are declared at the top. ----
static bool StunTablesCheck() {
    __try {
        for (int i = 0; i < kGPSStunModeN; i++) {
            const GPSStunMode& m = kGPSStunModes[i];
            const int cr = CtrlRowOf(m.ctrlVt);
            bool rowOk = false;
            if (cr >= 0)
                for (int k = kGPMCtrls[cr].firstMode; k < kGPMCtrls[cr].firstMode + kGPMCtrls[cr].nModes && k < kGPMModeN; k++)
                    rowOk |= kGPMModes[k].id == m.id && kGPMModes[k].en == m.en && kGPMModes[k].up == m.up && kGPMModes[k].ex == m.ex;
            const DWORD g = CallTarget(m.getVa);
            bool ok = rowOk && (g == 0x0042F980 || g == 0x0042FC00 || g == 0x004BA210);
            if (m.kind == GPSM_TIMED)
                ok = ok && Rd(m.ctrlVt + m.setterSlot * 4u) == m.setter && Rd(m.ctrlVt + m.moochSlot * 4u) == m.moochFn &&
                     m.durSlot == 21 && *(const BYTE*)m.gate695Va == 0x80 && *(const BYTE*)m.gateDurVa == 0x76 &&
                     *(const BYTE*)m.pushVa == 0x68 && Rd(m.pushVa + 1) == m.id;
            if (!ok) { _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "stun mode row %d (ctrl 0x%08X, %02X) does not match", i, m.ctrlVt, m.id & 0xFFF); return false; }
        }
        for (int i = 0; i < kGPMCtrlN; i++) {
            const DWORD fn = Rd(kGPMCtrls[i].vt + 21 * 4);
            bool found = false;
            for (int k = 0; k < kGPSReactN; k++) found |= kGPSReacts[k].fn == fn;
            if (!found) { _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "ctrl %s vt[21] 0x%08X not in gpig_stuntab.h", kGPMStr[kGPMCtrls[i].name], fn); return false; }
        }
        for (int i = 0; i < kGPSDurGetN; i++) {
            const GPSDurGet& g = kGPSDurGets[i];
            const BYTE* b = (const BYTE*)g.fn;
            const bool ok = g.kind == GPSD_FLD ? (b[0] == 0xD9 && b[1] == 0x41 && b[2] == g.disp && b[3] == 0xC3)
                                               : (b[0] == 0x56 && b[1] == 0x8B && b[2] == 0xF1 && b[0x20] == 0x3D && Rd(g.fn + 0x21) == g.ci);
            if (!ok) { _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "duration getter 0x%08X does not match", g.fn); return false; }
        }
        for (int i = 0; i < kGPSVt20N; i++)
            if (kGPSVt20[i].mode && (*(const BYTE*)kGPSVt20[i].site != 0x3D || Rd(kGPSVt20[i].site + 1) != kGPSVt20[i].mode)) {
                _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "vt[20] mode test 0x%08X does not match", kGPSVt20[i].site);
                return false;
            }
        for (int i = 0; i < kGPSAttackN; i++)
            if (CallTarget(kGPSAttacks[i].site) != kSpawnFn) { _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "attack site 0x%08X does not match", kGPSAttacks[i].site); return false; }
        for (int i = 0; i < kGPSEndStunN; i++)
            if (CallTarget(kGPSEndStun[i].callVa) != kUnstunFn || GPTrigTypeFromVt(kGPSEndStun[i].trigVt) < 0) {
                _snprintf_s(g_stWhy, sizeof(g_stWhy), _TRUNCATE, "end-stun case 0x%08X does not match", kGPSEndStun[i].caseVa);
                return false;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(g_stWhy, sizeof(g_stWhy), "exception while checking gpig_stuntab.h");
        return false;
    }
    g_stWhy[0] = 0;
    return true;
}

// ---- v9.5 F13: kGPSReads (gpig_stuntab.h) = which mode code looks at the stun task slot [0x915630] ----
// Each row is re-checked against the exe: the (controller, mode) row of gpig_modetab.h with the same implementation, the read
// site (inline slot reference / task getter call / IsStunned call) and, when the row names a mode it switches to, a
// 'push imm32' of that mode id behind the site.
static bool StunReadsCheck() {
    __try {
        for (int i = 0; i < kGPSReadN; i++) {
            const GPSRead& r = kGPSReads[i];
            const int cr = CtrlRowOf(r.ctrlVt);
            bool rowOk = false;
            if (cr >= 0)
                for (int k = kGPMCtrls[cr].firstMode; k < kGPMCtrls[cr].firstMode + kGPMCtrls[cr].nModes && k < kGPMModeN; k++) {
                    const GPMMode& m = kGPMModes[k];
                    const DWORD fn = r.part == GPSRP_EN ? m.en : r.part == GPSRP_UP ? m.up : m.ex;
                    rowOk |= m.id == r.id && fn == r.fnVa;
                }
            bool siteOk = false;
            if (r.kind == GPSRD_SLOT) siteOk = Rd(r.siteVa + 1) == 0x00915630u || Rd(r.siteVa + 2) == 0x00915630u; // A1 imm32 / 8B /r imm32
            else if (r.kind == GPSRD_GETTER) { const DWORD g = CallTarget(r.siteVa); siteOk = g == 0x0042F980 || g == 0x0042FC00; }
            else if (r.kind == GPSRD_ISSTUNNED) siteOk = CallTarget(r.siteVa) == 0x005B1590;
            bool toOk = r.toMode == 0;
            for (DWORD b = 0; !toOk && b < 64; b++) toOk = *(const BYTE*)(r.siteVa + b) == 0x68 && Rd(r.siteVa + b + 1) == r.toMode;
            if (!rowOk || !siteOk || !toOk) {
                _snprintf_s(g_srWhy, sizeof(g_srWhy), _TRUNCATE, "read row %d (ctrl 0x%08X, mode %02X, site 0x%06X) does not match", i, r.ctrlVt,
                            r.id & 0xFFF, r.siteVa);
                return false;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(g_srWhy, sizeof(g_srWhy), "exception while checking kGPSReads");
        return false;
    }
    g_srWhy[0] = 0;
    return true;
}

// the row to show for (controller, mode): the 'task present / gone -> switch to a mode' one first, else the first; -1 = none
static int StunReadIdx(DWORD ctrlVt, DWORD id) {
    int first = -1;
    for (int i = 0; i < kGPSReadN; i++) {
        if (kGPSReads[i].ctrlVt != ctrlVt || kGPSReads[i].id != id) continue;
        if (kGPSReads[i].when && kGPSReads[i].toMode) return i;
        if (first < 0) first = i;
    }
    return first;
}

// A mode without a read of its own may hand over (generated transition column kGPMModes.trans, one hop) to a mode whose code
// reads the stun task: the reaction then comes from that mode (MotionSensor A5 -> 5B, 4C -> 5B). 0 = none.
static DWORD StunReaderNext(int cr, int row) {
    if (cr < 0 || row < 0) return 0;
    const char* t = kGPMStr[kGPMModes[row].trans];
    while (*t) {
        while (*t == ' ') t++;
        int n = 0;
        DWORD v = 0;
        while ((*t >= '0' && *t <= '9') || (*t >= 'A' && *t <= 'F') || (*t >= 'a' && *t <= 'f')) {
            v = v * 16 + (DWORD)(*t <= '9' ? *t - '0' : (*t | 0x20) - 'a' + 10);
            t++; n++;
        }
        if (n >= 1 && n <= 3 && (*t == ' ' || *t == 0)) {
            const DWORD id = 0x61000000u | v;
            if (id != kGPMModes[row].id && StunReadIdx(kGPMCtrls[cr].vt, id) >= 0) return id;
        }
        while (*t && *t != ' ') t++;
    }
    return 0;
}

// The controller's own Stunned mode (engine data): a mode of the stun-mode table (TIMED / KO / RESTUN), else the mode a stun-task
// read switches to while the task exists (MotionSensor 5B / 56 -> 31). 0 = the generated tables name none.
static DWORD ClassStunMode(DWORD ctrlVt, int* kind) {
    for (int i = 0; i < kGPSStunModeN; i++)
        if (kGPSStunModes[i].ctrlVt == ctrlVt) {
            *kind = kGPSStunModes[i].kind == GPSM_TIMED ? GPFS_TIMED : kGPSStunModes[i].kind == GPSM_KO ? GPFS_KO : GPFS_RESTUN;
            return kGPSStunModes[i].id;
        }
    for (int i = 0; i < kGPSReadN; i++)
        if (kGPSReads[i].ctrlVt == ctrlVt && kGPSReads[i].when == GPSRW_PRESENT && kGPSReads[i].toMode) { *kind = GPFS_TASKMODE; return kGPSReads[i].toMode; }
    return 0;
}

// ---- pure readers (caller holds an SEH frame) ----
static DWORD AwOf(DWORD h) { // handler vt[63] = lea eax,[ecx+0x648] (0x538E40); awareness vt[3] = update 0x539FB0 (or the subclass)
    if (Rd(Rd(h) + 63 * 4) != kAwVt63) return 0;
    const DWORD aw = h + 0x648, vt = Rd(aw);
    if (!InRdata(vt)) return 0;
    const DWORD up = Rd(vt + 3 * 4);
    return (up == kAwUpdBase || up == kAwUpdSub) ? aw : 0;
}
static BYTE VisionOf(DWORD aw) { // senses aw+0x3C count / +0x40 array (0x539D70); type +4 (0x5398C0); enabled +0x44 (0x53A03E)
    const int n = (int)Rd(aw + 0x3C);
    const DWORD arr = Rd(aw + 0x40);
    if (!arr || n <= 0 || n > 16) return 0xFF;
    for (int i = 0; i < n; i++) {
        const DWORD s = Rd(arr + 4 * i);
        if (s && *(const BYTE*)(s + 4) == 1) return *(const BYTE*)(s + 0x44) ? 1 : 0;
    }
    return 0xFF;
}

// Exact walk of SpeakerWall vt[21] 0x57BF59..0x57BF71: [ctrl+0x4C][0..[ctrl+0x48]) in order, vt[0]() == pathCi. The engine
// calls every element's vt[0] without a NULL check, so the replica stops (false = skip vt[21]) at the first element it
// cannot prove: NULL, vtable outside .rdata or a vt[0] that is not 'mov eax, imm32; ret'.
static bool FollowPathOf(DWORD ctrl, DWORD pathCi) {
    const int n = (int)Rd(ctrl + 0x48);
    const DWORD arr = Rd(ctrl + 0x4C);
    if (!arr || n <= 0 || n > 64) return false;
    for (int i = 0; i < n; i++) {
        const DWORD e = Rd(arr + 4 * i);
        if (!e || !InRdata(Rd(e))) return false;
        const DWORD ci = ClassInfoOfVt(Rd(e));
        if (!ci) return false;
        if (ci == pathCi) return true;
    }
    return false;
}

// Stands in for the projectile / attacker handler of OnDamage 0x5B24A6 (never NULL there): the controlled character's
// handler [[0x912AA4]+0x144], validated like the engine uses it (Iron vt[21] calls src->vt[0]() and reads [src+4]+0xCC).
static DWORD PlayerSrcHandler() {
    const DWORD item = Rd(kPlayer);
    if (!item) return 0;
    const DWORD h = Rd(item + 0x144);
    return (h && Rd(h + 4) == item && ClassInfoOfVt(Rd(h))) ? h : 0;
}

static int ReactRowOf(DWORD fn) { for (int i = 0; i < kGPSReactN; i++) if (kGPSReacts[i].fn == fn) return i; return -1; }
static const GPSDurGet* DurGetOf(DWORD fn) { for (int i = 0; i < kGPSDurGetN; i++) if (kGPSDurGets[i].fn == fn) return &kGPSDurGets[i]; return NULL; }

// Trigger vt[21] (the stun time of the TIMED enter 0x5796B6 and the Mooch gate 0x578C18). tick = call the engine's own
// getter (pure: generated set), else the replica from the generated data (overlay frame: reads only).
static bool StunDurOf(DWORD t, int slot, bool tick, float* out) {
    const DWORD fn = Rd(Rd(t) + (DWORD)slot * 4);
    const GPSDurGet* g = DurGetOf(fn);
    if (!g) return false;
    if (g->kind == GPSD_ROWCI) { // 0x42F720 reads [vt[2]() = t+0xE8]+0x144 unchecked and the turret row [h+0x51C] unchecked
        const DWORD item = Rd(t + 0xE8), h = item ? Rd(item + 0x144) : 0;
        if (!item) return false;
        const bool turret = h && CIIsKindOf(ClassInfoOfVt(Rd(h)), g->ci);
        if (turret && !Rd(h + 0x51C)) return false;
        if (!tick) { *out = turret ? F(Rd(h + 0x51C) + g->row) : F(t + g->disp); return true; }
    } else if (!tick) { *out = F(t + g->disp); return true; }
    *out = ((TrigDur_t)fn)((void*)t, 0);
    return true;
}

static WORD EndStunMsgOf(DWORD t) { // the class's own message case that calls Unstun 0x40CC40 (gpig_stuntab.h)
    if (!g_stOk) return 0;
    for (int i = 0; i < kGPSEndStunN; i++) if (kGPSEndStun[i].trigVt == Rd(t)) return kGPSEndStun[i].msg;
    return 0;
}

static bool StunProg(DWORD t) { // a Level-logic gate device itself or on a live link (same rule as Object actions' Broadcast)
    if (GPLevelLogicProgression(t)) return true;
    for (int k = 0; k < 7; k++) {
        const DWORD lt = Rd(t + 0x6C + 4 * k);
        int ty;
        if (lt >= 0x10000 && GPTrigValidEx(lt, &ty) && GPLevelLogicProgression(lt)) return true;
    }
    return false;
}

// ---- GPigMAN stun watch: our blind share + the expiry of a task no Stunned function consumes (main thread only) ----
struct StunWatch {
    GPEnemyRef ref; bool active;
    bool taskWatch; DWORD task; float taskSecs, taskLeft; // orphan task we created: delete after taskLeft s (0x40CC40)
    bool blind; float blindLeft, engLeft;                // aw+0xC we raised to blindLeft (counts down like the engine);
};                                                        // engLeft = the blind the engine had before (counts down too)
static StunWatch g_sw[8];
static int WatchOf(DWORD t) { for (int i = 0; i < 8; i++) if (g_sw[i].active && g_sw[i].ref.t == t) return i; return -1; }

// ---- facts (pure reads; the TICK passes tick = true and re-derives everything from live memory) ----
static char g_sfWhyBuf[160];

static void StunFactsOf(DWORD t, DWORD h, DWORD ctrl, int cr, bool tick, GPStunFacts* f) {
    memset(f, 0, sizeof(*f));
    f->smRow = f->reactRow = -1; f->vision = 0xFF; f->noModeWhy = ""; f->softWhy = ""; f->senses = -1;
    if (cr < 0 || !ctrl) return;
    const DWORD cVt = Rd(ctrl), cur = CtrlMode(ctrl), M = h + 0x4C0;
    f->w695 = *(const BYTE*)(h + 0x695);
    f->modeFeat = g_stOk && GPFeatureOk(GF_ENEMY_STUN_MODE);
    if (g_stOk) {
        for (int i = 0; i < kGPSStunModeN; i++) {
            const GPSStunMode& sm = kGPSStunModes[i];
            if (sm.ctrlVt != cVt) continue;
            const DWORD mobj = FindModeObj(ctrl, sm.id);
            int match = GPMM_BADOBJ;
            const int row = mobj ? MatchMode(ctrl, cr, mobj, &match) : -1;
            if (row < 0 || match != GPMM_OK) continue;
            if (sm.kind == GPSM_TIMED) {
                if (Rd(cVt + sm.setterSlot * 4u) != sm.setter) continue;
                f->smRow = (short)i; f->stunModeId = sm.id; f->smOn = cur == sm.id;
                f->power = *(const BYTE*)(ctrl + sm.gateOff); f->smTimer = F(ctrl + sm.durOff);
                f->engDurKnown = StunDurOf(t, sm.durSlot, tick, &f->engDur);
            } else if (cur == sm.id) {
                if (sm.kind == GPSM_KO) f->koMode = true;
                if (sm.kind == GPSM_RESTUN) f->restunMode = true;
            }
        }
    }
    // route: the Mooch-hit gates of the generated site (0x578BFF h+0x695, 0x578C22 time > 0); a re-stun inside the mode
    // re-arms it. The Mooch-source check (0x578BF0) is the one engine gate we bypass on purpose (the player clicked Stun).
    if (f->smRow >= 0) {
        if (!f->modeFeat) f->noModeWhy = g_stOk ? GPFeatureWhy(GF_ENEMY_STUN_MODE) : g_stWhy;
        else if (!f->smOn && !f->w695) f->noModeWhy = "dormant (h+0x695 = 0): the Mooch hit ignores it (0x578BFF); task route = the flash path";
        else if (!f->smOn && !(f->engDurKnown && f->engDur > 0.0f))
            f->noModeWhy = f->engDurKnown ? "stun time 0 (trigger vt[21] <= 0): the Mooch hit ignores it (0x578C22); task route = the flash path"
                                          : "trigger vt[21] is not a known getter: task route";
        else if (!f->smOn) { // the switch itself: ModeGate's hard rules (unmatched current mode, leave crashes) + soft-locks
            ModeFacts mf;
            mf.cur = cur; mf.curRow = CurModeRow(ctrl, cr); mf.parentOk = Rd(t + 0x94) != 0; mf.ironSquadOk = SquadOk(t, 0x1F0000BF);
            const DWORD own = ResOwner(M, 1);
            mf.ownerKind = own ? FnKind(own) : -1;
            const DWORD mobj = FindModeObj(ctrl, f->stunModeId);
            int match = GPMM_BADOBJ;
            const int row = MatchMode(ctrl, cr, mobj, &match);
            const char* soft = NULL;
            const char* hard = ModeGate(mf, f->stunModeId, f->stunModeId, row, match, g_sfWhyBuf, sizeof(g_sfWhyBuf), &soft);
            if (hard) f->noModeWhy = hard;
            else if (soft) { f->softMode = true; f->softWhy = soft; }
        }
        if (!f->noModeWhy[0]) f->route = GPSTUN_ROUTE_MODE;
    }
    f->task = MotorTask(h, kIdxStunTask) != 0;
    if (f->task) { f->taskSecs = F(MotorTask(h, kIdxStunTask) + 4); f->fltMax = f->taskSecs >= 1.0e30f; }
    const DWORD sfn = FindStunnedFn(M);
    f->hasFn = sfn != 0;
    f->retrig = sfn ? *(const BYTE*)(sfn + 0x39) : 0;
    f->reactRow = g_stOk ? (short)ReactRowOf(Rd(cVt + 21 * 4)) : -1;
    f->react = f->reactRow >= 0 ? kGPSReacts[f->reactRow].kind : 0;
    f->pathOk = f->react == GPSR_PATH && FollowPathOf(ctrl, kGPSReacts[f->reactRow].pathCi);
    f->srcOk = PlayerSrcHandler() != 0;
    const DWORD aw = AwOf(h);
    if (aw) {
        f->awOk = true; f->blind = F(aw + 0xC); f->vision = VisionOf(aw);
        const int ns = (int)Rd(aw + 0x3C); // v1.5 state line: sense count (0x539D70 loops [aw+0x40][0..[aw+0x3C]))
        f->senses = (ns >= 0 && ns <= 16) ? ns : -1;
    }
    const int w = WatchOf(t);
    if (w >= 0) {
        if (g_sw[w].blind) f->ownBlind = g_sw[w].blindLeft;
        f->watch = g_sw[w].taskWatch; f->watchLeft = g_sw[w].taskLeft;
    }
    f->flashImmune = (Rd(t + 0x1C) & 8) != 0;
    f->endMsg = EndStunMsgOf(t);
    f->prog = StunProg(t);
    if (f->react == GPSR_SHIELD) { // 0x575A00: link0 OB_Shield 0x1F00008A; trig+0x2C != 0 -> FLT_MAX; other dishes must be down
        const DWORD sh = Rd(t + 0x6C);
        int ty;
        f->shieldLink = sh >= 0x10000 && GPTrigValidEx(sh, &ty) && Rd(sh + 0x104) == kShieldSub;
        f->shieldFltMax = Rd(t + 0x2C) != 0;
        if (f->shieldLink)
            for (int k = 0; k < 4; k++) {
                const DWORD lt = Rd(sh + 0x6C + 4 * k);
                if (lt < 0x10000 || !GPTrigValidEx(lt, &ty)) continue;
                const DWORD it = Rd(lt + 0xE8), h2 = it ? Rd(it + 0x144) : 0, c2 = h2 ? Rd(h2 + 0x510) : 0;
                if (c2 && c2 != ctrl) f->shieldOthers++;
            }
    }
    const DWORD fn20 = Rd(cVt + 20 * 4);
    for (int i = 0; g_stOk && i < kGPSVt20N; i++) {
        if (kGPSVt20[i].fn != fn20) continue;
        f->vt20Fn = fn20;
        if (kGPSVt20[i].mode && kGPSVt20[i].mode == cur) { f->vt20Mode = cur; f->vt20Site = kGPSVt20[i].site; }
    }
    for (int i = 0; g_stOk && i < kGPSAttackN; i++)
        if (kGPSAttacks[i].ctrlVt == cVt && kGPSAttacks[i].id == cur) f->attackSite = kGPSAttacks[i].site;
    // ---- v9.5 F13: what the current mode's own code does with the stun task, and the class's Stunned mode ----
    f->rdRow = -1;
    if (g_stOk && g_srOk) {
        const int cm = CurModeRow(ctrl, cr);
        if (cm >= 0) {
            f->rdTabOk = true;
            const int k = StunReadIdx(cVt, kGPMModes[cm].id);
            if (k >= 0) { f->rdRow = k; f->rdSite = kGPSReads[k].siteVa; f->rdTo = kGPSReads[k].toMode; f->rdWhen = kGPSReads[k].when; }
            else f->rdReader = StunReaderNext(cr, cm);
        }
        int fk = 0;
        const DWORD fm = ClassStunMode(cVt, &fk);
        if (fm && FindModeObj(ctrl, fm)) { // registered on THIS controller and matched against the table
            int mt = GPMM_BADOBJ;
            if (MatchMode(ctrl, cr, FindModeObj(ctrl, fm), &mt) >= 0 && mt == GPMM_OK) { f->forceMode = fm; f->forceKind = (BYTE)fk; }
        }
    }
    f->ok = true;
}

// Words for what the current mode's own code does with the stun task (static: kGPSReads covers the mode implementation and the
// tail calls into other mode implementations; the controller-level code and the Stunned motor function are not covered).
static void StunReadWords(const GPStunFacts& f, DWORD cVt, DWORD cur, char* buf, size_t cap) {
    char nb[64];
    GPEnemyModeName(cVt, cur, nb, sizeof(nb));
    if (!g_stOk || !g_srOk) _snprintf_s(buf, cap, _TRUNCATE, "%s: stun-task table off (%s)", nb, !g_stOk ? g_stWhy : g_srWhy);
    else if (!f.rdTabOk) _snprintf_s(buf, cap, _TRUNCATE, "%s is not in the table: whether its code reads the stun task is unknown", nb);
    else if (f.rdRow < 0 && f.rdReader) {
        char rb[64];
        GPEnemyModeName(cVt, f.rdReader, rb, sizeof(rb));
        _snprintf_s(buf, cap, _TRUNCATE, "%s: its own code never reads the stun task; it hands over to %s, whose code does", nb, rb);
    }
    else if (f.rdRow < 0) _snprintf_s(buf, cap, _TRUNCATE, "%s: its own code never reads the stun task, so it ignores the stun (engine behaviour)", nb);
    else if (f.rdWhen == GPSRW_PRESENT && f.rdTo)
        _snprintf_s(buf, cap, _TRUNCATE, "%s: its update reads the stun task (0x%06X) and switches to %02X while it exists", nb, f.rdSite, f.rdTo & 0xFFF);
    else if (f.rdWhen == GPSRW_ABSENT && f.rdTo)
        _snprintf_s(buf, cap, _TRUNCATE, "%s: its update reads the stun task (0x%06X) and switches to %02X once it is gone", nb, f.rdSite, f.rdTo & 0xFFF);
    else _snprintf_s(buf, cap, _TRUNCATE, "%s: its code looks at the stun task (0x%06X; what it does with it is not decoded)", nb, f.rdSite);
}

// ---- gates: shared by the UI (GPEnemyStunWhy / GPEnemyUnstunWhy) and the TICK. NULL = enabled. Hard refusals only for
// real crash sites or a provable no-op; everything the engine itself can do is at most a two-click confirm. ----
static char g_sgBuf[224];
static const char* StunGate(const GPStunFacts& f, bool* conf, const char** cw) {
    *conf = false; *cw = "";
    if (!f.ok) return "stun facts unreadable (controller not in the tables)";
    if (f.route == GPSTUN_ROUTE_MODE) {
        if (f.smOn && f.power == 0)
            return "already off: the level script powered it down (op 0x85, +0x109 = 0); a Mooch hit does nothing here either (0x4B7122)";
        if (!f.smOn && f.power == 0) { *conf = true; *cw = "its power byte is 0 (level script op 0x85): this stun re-arms it (+0x109 = 1)"; }
        else if (f.softMode) { *conf = true; *cw = f.softWhy; }
        else if (f.prog && !f.smOn) { *conf = true; *cw = "a live link is a Level-logic gate device: the stun sends it 0x410800C2, the end sends 0x4108011A"; }
        return NULL;
    }
    if (f.restunMode) return "already knocked out: mode 31 re-creates a FLT_MAX stun every update (0x54A599)";
    if (f.koMode) { *conf = true; *cw = "knock-out mode 31 (FLT_MAX task, 0x56A2B0): a timed stun ends the knock-out early (the damage path 0x5B2888 does the same)"; }
    else if (f.fltMax) { *conf = true; *cw = "a FLT_MAX stun is running (level message such as Dish 0x10, or a knock-out): the new time ends it early (the damage path does the same)"; }
    else if (!f.hasFn) { *conf = true; *cw = "no Stunned motor function: no stun pose; only some AIs read the task (Berserk: senses off); GPigMAN deletes it after the time (0x40CC40)"; }
    else if (f.react == GPSR_SHIELD && f.shieldLink && (f.shieldFltMax || f.prog)) {
        *conf = true;
        _snprintf_s(g_sgBuf, sizeof(g_sgBuf), _TRUNCATE, "the Dish reaction 0x575A00 drops its linked OB_Shield%s%s",
                    f.shieldFltMax ? " with no time limit (trig+0x2C != 0: FLT_MAX, shield +0x5FE = 1)" : " for the stun time",
                    f.prog ? "; the dish is a Level-logic gate" : "");
        *cw = g_sgBuf;
    }
    return NULL;
}

static const char* UnstunGate(const GPStunFacts& f, bool* conf, const char** cw) {
    *conf = false; *cw = "";
    if (!f.ok) return "stun facts unreadable (controller not in the tables)";
    if (f.smOn) {
        if (f.modeFeat) {
            if (!f.w695) { *conf = true; *cw = "the device is dormant: leaving 75 goes through one 4C detection check (0x578C59) that can raise the alarm (72, message 0x10) before the base update drops it to 4B"; }
            else if (f.power == 0) { *conf = true; *cw = "the level script powered it off (op 0x85): Unstun powers it back on (= op 0x85(1, 0))"; }
            else if (f.prog) { *conf = true; *cw = "a live link is a Level-logic gate device: leaving 75 sends it 0x4108011A"; }
            return NULL;
        }
        if (!f.task) return "in stun mode 75 but the stun-mode feature is refused: it stays in 75 until its own timer runs out";
    }
    if (!f.task && !(f.ownBlind > 0.0f)) return "not stunned (no stun task, no GPigMAN blind)";
    if (f.restunMode) return "no lasting effect: mode 31 re-creates the stun every update (0x54A599); leave 31 with Modes";
    if (f.koMode) { *conf = true; *cw = "knock-out mode 31: the task goes but the controller stays in 31 (Modes unstuns after the switch)"; }
    else if (f.fltMax) { *conf = true; *cw = "this FLT_MAX stun is a level message (Dish 0x10 'dish off') or a knock-out, not a hit"; }
    else if (f.task && f.endMsg && f.prog) {
        *conf = true;
        _snprintf_s(g_sgBuf, sizeof(g_sgBuf), _TRUNCATE, "sends class message 0x%03X (the class's own end-stun) to a Level-logic gate device", f.endMsg);
        *cw = g_sgBuf;
    }
    return NULL;
}

static void FillMotor(GPEnemy* e, DWORD t, DWORD h, DWORD item) { // caller holds an SEH frame
    const DWORD M = h + 0x4C0;
    for (int L = 0; L < 4; L++) e->owner[L] = -1;
    e->fnXf = e->fnStun = e->fnFly = -1;
    DWORD arr;
    int n = MotorCount(M, &arr);
    if (!arr) return;
    e->motorOk = true;
    if (n > 24) n = 24;
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i);
        if (!fn) continue;
        GPEnemyFn& f = e->fns[e->nFns];
        f.fn = fn; f.vptr = Rd(fn); f.tab = (short)MotorFnTab(f.vptr);
        f.kind = (BYTE)(f.tab >= 0 ? kGPMMotorFns[f.tab].kind : GPMK_OTHER);
        const DWORD cur = Rd(fn + 0x1C);
        f.mode = cur ? Rd(cur + 8) : 0xFFFFFFFF; f.mask = cur ? Rd(cur + 0xC) : 0; f.prio = Rd(fn + 0x28);
        f.stunned = FnIsStunned(fn) ? 1 : 0;
        for (int L = 0; L < 4; L++) if (e->owner[L] < 0 && (f.mask & (1u << L))) e->owner[L] = e->nFns;
        if (f.kind == GPMK_XF && e->fnXf < 0) e->fnXf = e->nFns;
        if (f.stunned && e->fnStun < 0) e->fnStun = e->nFns;
        if (f.kind == GPMK_FLY && e->fnFly < 0) e->fnFly = e->nFns;
        e->nFns++;
    }
    e->xfMode = e->fnXf >= 0 ? e->fns[e->fnXf].mode : 0xFFFFFFFF;
    const DWORD mv = MotorTask(h, kIdxMoveTask);
    if (mv) { e->moveTask = true; e->moveSpeed = *(const float*)(mv + 8); }
    const DWORD fl = MotorTask(h, kIdxFlyTask);
    if (fl) { e->flyTask = true; e->flyLand = *(const BYTE*)(fl + 0x28); }
    const DWORD id = MotorTask(h, kIdxIdleTask);
    if (id) { e->idleTask = true; e->idleAnim = Rd(id + 4); }
    e->airborne = PhysAirborne(item);
    const DWORD st = MotorTask(h, kIdxStunTask);
    if (st) { e->stunTask = true; e->stunSecs = *(const float*)(st + 4); e->stunElapsed = *(const float*)(st + 8); }
    if (e->fnStun >= 0) e->stunRetrig = *(const BYTE*)(e->fns[e->fnStun].fn + 0x39);
    e->stunned = e->owner[0] >= 0 && e->fns[e->owner[0]].stunned;
    e->stunDefault = StunDefaultSecs(t, h, e->ref.cVt);
    e->msensorDur = Rd(e->ref.cVt + 20 * 4) == kMSensorStunDur;
    StunFactsOf(t, h, e->ref.ctrl, e->ctrlRow, false, &e->sf); // v1.4 stun fix (read-only replica of the TICK facts)
    // ---- dormant animation phase ----
    const int o = e->owner[0];
    const GPEnemyFn* of = o >= 0 ? &e->fns[o] : NULL;
    const char* on = of ? GPEnemyFnName(*of) : "(none)";
    const DWORD xfPrio = e->fnXf >= 0 ? e->fns[e->fnXf].prio : 500;
    if (g_dj.active && g_dj.ref.t == t && g_dj.phase == DJ_LAND && g_dj.landStarted) {
        e->phase = GPPH_LANDING;
        strcpy_s(e->phaseText, sizeof(e->phaseText), "landing (dormant v2 pre-phase)");
    } else if (e->xfMode == M_XF_BACK) {
        e->phase = GPPH_REVERTING;
        strcpy_s(e->phaseText, sizeof(e->phaseText), "reverting (TransformBack 0x9000644)");
    } else if (e->b695) {
        e->phase = GPPH_ROBOT;
        _snprintf_s(e->phaseText, sizeof(e->phaseText), _TRUNCATE, "weaponised; resource 1: %s", on);
    } else if (e->xfOk && !e->want && e->is && e->xfMode == M_INACTIVE && of && o != e->fnXf && of->prio >= xfPrio) {
        e->phase = GPPH_BLOCKED;
        _snprintf_s(e->phaseText, sizeof(e->phaseText), _TRUNCATE, "TransformBack blocked by %s (prio %u)", on, of->prio);
    } else if (of && of->kind == GPMK_IDLE && (!e->xfOk || !e->is)) {
        e->phase = GPPH_APPLIANCE;
        strcpy_s(e->phaseText, sizeof(e->phaseText), "appliance (Idle owns resource 1)");
    } else if (of && of->kind != GPMK_IDLE && o != e->fnXf) {
        e->phase = GPPH_ANIMATING;
        _snprintf_s(e->phaseText, sizeof(e->phaseText), _TRUNCATE, "dormant flag but animating: %s", on);
    } else if (!of) {
        e->phase = GPPH_NOOWNER;
        strcpy_s(e->phaseText, sizeof(e->phaseText), "dormant; nothing owns resource 1");
    } else {
        e->phase = GPPH_NONE;
        _snprintf_s(e->phaseText, sizeof(e->phaseText), _TRUNCATE, "dormant; resource 1: %s, transform is = %u", on, e->is);
    }
}

static void FillEnemy(GPEnemy* e, DWORD t, int ty, bool full) { // caller holds an SEH frame
    memset(e, 0, sizeof(*e));
    e->ref.t = t; e->ref.tVt = Rd(t); e->ref.sub = Rd(t + 0x104); e->ref.idx = *(const WORD*)(t + 0x134);
    e->type = ty; e->ctrlRow = -1; e->curRow = -1; e->stored = -1; e->scanKind = 0; e->route = GPMR_NONE;
    e->fnXf = e->fnStun = e->fnFly = -1;
    for (int L = 0; L < 4; L++) e->owner[L] = -1;
    strcpy_s(e->trigClass, sizeof(e->trigClass), GPTrigTypeName(ty));
    e->sub = e->ref.sub; e->idx = e->ref.idx;
    e->state = Rd(t + 0x110); e->gflags = Rd(t + 0x10C); e->d4 = Rd(t + 0x1C); e->d6 = Rd(t + 0x24);
    e->isTemplate = *(const BYTE*)(t + 0x144) != 0;
    e->isDynamic = (e->state & 0x80400) != 0 || Rd(t + 0xFC) == 0;
    e->scanId = Rd(t + 0x124);
    e->key = Rd(t + 0x18);
    e->keyValid = KeyValid(e->key);
    e->stored = ObjStateRead(e->key);
    e->charId = TrigCharId(t);
    e->parentOk = Rd(t + 0x94) != 0;
    e->ironSquadOk = SquadOk(t, 0x1F0000BF);
    const DWORD row = ChrRow(e->charId);
    e->niceName = ChrNiceName(e->charId);
    if (row) {
        e->rowOk = true;
        e->rowHack = *(const BYTE*)(row + 0x3C);
        e->rowAllySecs = *(const float*)(row + 0x38);
        e->rowSpawnWeap = *(const BYTE*)(row + 0x60);
        e->rowScanPlain = Rd(row + 0x58);
        e->rowScanWeap = Rd(row + 0x5C);
        e->rowScanOk = RowScanOk(row);
    }
    if (e->scanId) {
        if (e->sub == SUB_BLENDER && e->scanId >= 0x422000BB && e->scanId <= 0x422000BD) e->scanKind = 3;
        else if (row && e->scanId == e->rowScanWeap && e->rowScanWeap != e->rowScanPlain) e->scanKind = 2;
        else if (row && e->scanId == e->rowScanPlain) e->scanKind = 1;
        else e->scanKind = 4;
    }
    const DWORD item = Rd(t + 0xE8);
    const float* pos = (const float*)(item >= 0x10000 ? item + 0xE8 : t + 0xA4);
    e->pos[0] = pos[0]; e->pos[1] = pos[1]; e->pos[2] = pos[2];
    const DWORD pl = Rd(kPlayer);
    if (pl) {
        const float* pp = (const float*)(pl + 0xE8);
        const float dx = e->pos[0] - pp[0], dy = e->pos[1] - pp[1], dz = e->pos[2] - pp[2];
        e->dist = sqrtf(dx * dx + dy * dy + dz * dz);
    }
    const bool egg = IsEggFanTrig(t);
    if (ty == 138) { e->berserk164 = *(const BYTE*)(t + 0x164); e->berserk165 = *(const BYTE*)(t + 0x165); }
    if (item >= 0x10000 && Rd(item + 0x14C) == t) {
        e->hasBody = true;
        e->ref.item = item;
        e->itemFlags = *(const WORD*)(item + 0x10);
        const DWORD h = Rd(item + 0x144);
        DWORD hci = 0;
        if (h && HandlerIsEnemy(h, &hci) && Rd(h + 4) == item) {
            e->isEnemy = true;
            e->ref.h = h; e->ref.hVt = Rd(h);
            CIName(hci, e->handlerClass, sizeof(e->handlerClass));
            e->hSize = Rd(hci + 8);
            e->b694 = *(const BYTE*)(h + 0x694); e->b695 = *(const BYTE*)(h + 0x695); e->b697 = *(const BYTE*)(h + 0x697);
            e->hp = *(const float*)(h + 0x5A4); e->hpMax = *(const float*)(h + 0x5B0);
            e->dying = MotorTask(h, kIdxDeathTask) != 0;
            const DWORD xf = MotorTask(h, kIdxXfTask);
            if (xf) { e->xfOk = true; e->want = *(const BYTE*)(xf + 4); e->is = *(const BYTE*)(xf + 5); }
            const DWORD ctrl = Rd(h + 0x510);
            if (ctrl && Rd(ctrl + 0x18) == h) {
                const int cr = CtrlRowOf(Rd(ctrl));
                if (cr >= 0) {
                    const GPMCtrl& c = kGPMCtrls[cr];
                    e->ref.ctrl = ctrl; e->ref.cVt = Rd(ctrl);
                    e->ctrlRow = cr; e->ctrlName = kGPMStr[c.name]; e->cSize = c.size; e->route = c.route; e->ctrlFlags = c.flags;
                    e->modeOk = true;
                    e->mode = CtrlMode(ctrl);
                    e->prevMode = Rd(ctrl + 0x20);
                    e->curRow = CurModeRow(ctrl, cr);
                    if (full) {
                        DWORD n = Rd(ctrl + 0x10);
                        const DWORD arr = Rd(ctrl + 0x14);
                        if (n > 32) n = 32;
                        for (DWORD i = 0; arr && i < n; i++) {
                            const DWORD m = Rd(arr + 4 * i);
                            GPEnemyMode& md = e->modes[e->nModes++];
                            int mt = GPMM_BADOBJ;
                            md.id = m ? Rd(m + 8) : 0;
                            md.row = (short)MatchMode(ctrl, cr, m, &mt);
                            md.match = (BYTE)mt;
                        }
                    }
                    e->ctrlB0 = Rd(ctrl + 0xB0); e->ctrlB4 = Rd(ctrl + 0xB4); e->ctrlB8 = Rd(ctrl + 0xB8);
                    e->ctrlBC = Rd(ctrl + 0xBC);
                    e->allyT = *(const float*)(ctrl + 0xC0);
                    if (Rd(ctrl) == VT_C_EGGFAN && c.size >= 0xFC) { e->eggOk = true; e->eggWalk = *(const BYTE*)(ctrl + 0xF8); }
                    if (Rd(ctrl) == VT_C_IRON && c.size >= 0x104) { e->ironOk = true; e->ironF5 = *(const BYTE*)(ctrl + 0xF5); }
                    if (full) FillMotor(e, t, h, item);
                }
            }
            if (e->ref.hVt == VT_H_BLENDER && e->hSize >= 0x6A0) { e->blenderOk = true; e->blenderLive = Rd(h + 0x69C); }
            if (e->ref.hVt == VT_H_COFFEE && e->hSize >= 0x6A0) { e->coffeeOk = true; e->coffeeArm = *(const BYTE*)(h + 0x69C); }
            if (e->ref.hVt == VT_H_CDPLAYER && e->hSize >= 0x6A0) _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE,
                                                                             "CD Player runtime mode h+0x69C = %u", Rd(h + 0x69C));
        }
    }
    // ---- state label ----
    const GPMMode* cm = e->curRow >= 0 ? &kGPMModes[e->curRow] : NULL;
    if (!e->hasBody) {
        _snprintf_s(e->label, sizeof(e->label), _TRUNCATE, "not spawned%s%s", (e->state & 0x800) ? " [no-spawn 0x800]" : "",
                    (e->state & 0x1000) ? " [no-wake 0x1000]" : "");
    } else if (!e->isEnemy || !e->modeOk) {
        strcpy_s(e->label, sizeof(e->label), "not an XItemHandler_Enemy / unknown controller");
    } else if (e->dying || e->hp <= 0.0f) {
        strcpy_s(e->label, sizeof(e->label), "dying / dead");
    } else if (cm && (cm->flags & MF_NO_DORMANT_FROM)) { // table: EggFan B1/B2/66, TableLamp 95, 0x37
        _snprintf_s(e->label, sizeof(e->label), _TRUNCATE, "%s%s", kGPMStr[cm->name], (cm->tags & GPT_KILLS) ? " (kill run)" : "");
    } else if (e->b695 == 0) {
        const bool ready = (e->ctrlBC & 0x1000) && !(e->itemFlags & 0x1000) && (e->mode == M_INACTIVE || e->mode == M_DORMANT);
        _snprintf_s(e->label, sizeof(e->label), _TRUNCATE, "dormant%s", ready ? " (Saberlizer-ready)" : " (not Saberlizable now)");
    } else if (e->mode == M_XFORM || (e->xfOk && e->want && !e->is)) {
        strcpy_s(e->label, sizeof(e->label), "transforming");
    } else {
        strcpy_s(e->label, sizeof(e->label), "weaponised / active");
    }
    if (e->hasBody && e->isEnemy && e->modeOk) {
        _snprintf_s(e->mods, sizeof(e->mods), _TRUNCATE, "%s%s%s%s", (e->b697 || e->mode == M_HOLD) ? "held  " : "",
                    e->allyT > 0.0f ? "allied  " : "", (e->b694 && e->mode == M_INACTIVE) ? "inactive latch  " : "",
                    e->isTemplate ? "template  " : "");
    }
    // ---- variant line ----
    if (!e->variant[0]) {
        if (egg) {
            const int r = (int)e->d6;
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "placed as %s; walking (ctrl+0xF8) = %s; self-destruct radius %.1f m",
                        Rd(t) == VT_T_EGGFANMOVING ? "EggFanMoving (119)" : "EggFan (108, stationary)",
                        e->eggOk ? (e->eggWalk ? "yes" : "no") : "n/a", r > 0 ? r * 0.1f : 1.0f);
        } else if (ty == 73) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "liquid d6 = %s (0x%08X)%s%s%s", LiquidName(e->d6), e->d6,
                        e->blenderOk && e->blenderLive != e->d6 ? "; live copy h+0x69C STALE = " : "",
                        e->blenderOk && e->blenderLive != e->d6 ? LiquidName(e->blenderLive) : "",
                        e->hasBody && e->b695 == 0 ? "; \"regular\" (dormant)" : "");
        } else if (ty == 138) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "Berserk: +0x165 allied-at-spawn = %u, +0x164 drop mask 0x8040 = %u",
                        e->berserk165, e->berserk164);
        } else if (ty == 127) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "Coffee Maker arm broken (h+0x69C) = %s",
                        e->coffeeOk ? (e->coffeeArm ? "yes" : "no") : "n/a");
        } else if (ty == 111) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "Iron ctrl+0xF5 = %s (meaning unknown)",
                        e->ironOk ? (e->ironF5 ? "1" : "0") : "n/a");
        } else if (ty == 147) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "Mouse roaming (d6 == 1) = %s", e->d6 == 1 ? "yes" : "no");
        } else if (ty == 156) {
            strcpy_s(e->variant, sizeof(e->variant), "Desk Fan: \"(Electrified)\" is class-wide (no toggle)");
        } else if (ty == 166) {
            _snprintf_s(e->variant, sizeof(e->variant), _TRUNCATE, "Flying Egg Fan: d1 path 0x%08X, d6 %.2f, d8 %.2f", Rd(t + 0x10),
                        *(const float*)(t + 0x24), *(const float*)(t + 0x2C));
        }
    }
}

// ---- short state tag (candidate lists) ----
// v9.1.1 (user request 2026-11-09): every list row shows its state (weaponised / dormant / held / allied ...). It reuses
// the read-only FillEnemy (light: no mode list / motor walk) on a static scratch record (overlay frame, main thread only),
// so the tag always agrees with the readout. Own SEH frame per row: one freed candidate cannot blank the rest of the list.
static GPEnemy g_tagScratch;

static int TagFromEnemy(const GPEnemy& e, char* buf, size_t cap) {
    const char* p; int kind;
    const GPMMode* cm = e.curRow >= 0 ? &kGPMModes[e.curRow] : NULL;
    char run[48];
    if (!e.hasBody) {
        p = e.stored == 2 ? "dead (stored)" : "not spawned"; kind = e.stored == 2 ? GPST_DEAD : GPST_NOTSPAWNED;
    } else if (!e.isEnemy || !e.modeOk) {
        p = "-"; kind = GPST_UNKNOWN;
    } else if (e.dying || e.hp <= 0.0f) {
        p = "dead"; kind = GPST_DEAD;
    } else if (cm && (cm->flags & MF_NO_DORMANT_FROM)) {
        _snprintf_s(run, sizeof(run), _TRUNCATE, "%s", kGPMStr[cm->name]);
        p = run; kind = GPST_TRANSIENT;
    } else if (e.b695 == 0) {
        p = "dormant"; kind = GPST_DORMANT;
    } else if (e.mode == M_XFORM || (e.xfOk && e.want && !e.is)) {
        p = "transforming"; kind = GPST_TRANSIENT;
    } else {
        p = "weaponised"; kind = GPST_WEAPONISED;
    }
    char ally[24] = "";
    const bool alive = e.hasBody && e.isEnemy && e.modeOk && kind != GPST_DEAD;
    if (alive && e.allyT > 0.0f) { _snprintf_s(ally, sizeof(ally), _TRUNCATE, ", allied %.0fs", e.allyT); kind = GPST_ALLIED; }
    _snprintf_s(buf, cap, _TRUNCATE, "%s%s%s", p, alive && (e.b697 || e.mode == M_HOLD) ? ", held" : "", ally);
    return kind;
}

static int StateTagSEH(DWORD t, int ty, char* buf, size_t cap) {
    __try {
        FillEnemy(&g_tagScratch, t, ty, false);
        return TagFromEnemy(g_tagScratch, buf, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(buf, cap, "?");
        return GPST_UNKNOWN;
    }
}

static bool ValidMO(DWORD t, int* ty);

int GPEnemyStateTag(DWORD t, int type, char* buf, size_t cap) {
    if (cap) buf[0] = 0;
    if (!t || !cap || !GPFeatureOk(GF_ENEMY_PANEL) || !GPIsMOType(type)) return -1;
    int ty = -1;
    __try {
        if (!ValidMO(t, &ty)) return -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
    return StateTagSEH(t, ty, buf, cap);
}

static bool ValidMO(DWORD t, int* ty) { // caller holds an SEH frame
    return t && GPTrigValidEx(t, ty) && GPIsMOType(*ty) && Rd(t + 0x100) == 0x1E000002;
}

// v1.5 (proxy v9.3c, lock rule): the readout is the LOCK only. Candidates come from the unified picker (gpig_core.cpp
// GPGatherPick, one walk per frame); the unlocked scan target / aim pick no longer feeds the Enemy section.
static int GatherEnemySEH(GPEnemySnap* s, const GPEnemyRef* locked) {
    __try {
        int ty = -1;
        if (!GPLiveListContains(locked->t) || Rd(locked->t) != locked->tVt || Rd(locked->t + 0x104) != locked->sub || !ValidMO(locked->t, &ty)) {
            strcpy_s(s->why, sizeof(s->why), "focused target is gone (despawned, dead or freed)");
            return 1;
        }
        FillEnemy(&s->sel, locked->t, ty, true);
        s->selOk = true;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// v9.2 grab hotkey (gpig_hotkey.cpp): the best MO_ in the aim cone, now the picker's own walk / cone / score with the
// Enemies filter (family 0x1E000002 from the generated family table). Main thread (Present), flow 3/4.
DWORD GPEnemyAimPick() {
    if (!GPFeatureOk(GF_ENEMY_PANEL)) return 0;
    const int flow = GameFlowId();
    if ((flow != 3 && flow != 4) || !Rd(kPlayer)) return 0;
    return GPAimPickTrigger(GPPF_ENEMIES);
}

void GPGatherEnemy(GPEnemySnap* s, const GPEnemyRef* locked) {
    memset(s, 0, sizeof(*s));
    s->flow = GameFlowId();
    if (!GPFeatureOk(GF_ENEMY_PANEL)) { strcpy_s(s->why, sizeof(s->why), GPFeatureWhy(GF_ENEMY_PANEL)); return; }
    s->inGame = (s->flow == 3 || s->flow == 4) && Rd(kPlayer) != 0;
    if (!s->inGame) { strcpy_s(s->why, sizeof(s->why), "only in a level (game flow 3 or 4 with a player)"); return; }
    if (!locked || !locked->t) { strcpy_s(s->why, sizeof(s->why), "no focus"); return; }
    if (!GatherEnemySEH(s, locked)) {
        s->selOk = false;
        strcpy_s(s->why, sizeof(s->why), "exception while reading the target (it was probably freed)");
    }
}

// ============================================================================================
// UI helpers (pure functions of the snapshot; the TICK op re-checks everything from live memory)
// ============================================================================================
static const char* BodyWhy(const GPEnemy& e) {
    if (!e.hasBody) return "not spawned (no body)";
    if (!e.isEnemy || !e.modeOk) return "not an XItemHandler_Enemy with a known controller";
    if (e.itemFlags & 0x10) return "body pending delete";
    if (e.itemFlags & 0x1000) return "item flag 0x1000 set (meaning unknown: refused)";
    if (e.dying) return "dying (Death task exists)";
    return NULL;
}

static ModeFacts FactsOf(const GPEnemy& e) {
    ModeFacts f;
    f.cur = e.mode; f.curRow = e.curRow; f.parentOk = e.parentOk; f.ironSquadOk = e.ironSquadOk;
    f.ownerKind = e.owner[0] >= 0 ? e.fns[e.owner[0]].kind : -1;
    return f;
}

void GPEnemyModeViewOf(const GPEnemy& e, int i, GPEnemyModeView* v) {
    memset(v, 0, sizeof(*v));
    if (i < 0 || i >= e.nModes) { v->why = "?"; return; }
    const GPEnemyMode& md = e.modes[i];
    v->id = md.id;
    v->current = md.id == e.mode;
    v->cat = GPMCAT_BLOCK;
    const GPMMode* m = md.row >= 0 ? &kGPMModes[md.row] : NULL;
    if (m) {
        v->cat = m->cat;
        v->redirect = (m->flags & MF_REDIRECT_4C) != 0;
        _snprintf_s(v->name, sizeof(v->name), _TRUNCATE, "%s", kGPMStr[m->name]);
        TagsText(m->tags, v->tags, sizeof(v->tags));
        // "Registered by": Member<XController_EnemyX> from the mode object's RTTI, in words (base / Melee / class)
        char reg[96];
        {
            const char* r = kGPMStr[m->rtti];
            const char* a = strstr(r, "@V");
            const char* z = a ? strstr(a + 2, "@@") : NULL;
            char cn[64];
            cn[0] = 0;
            if (a && z && z > a + 2) _snprintf_s(cn, sizeof(cn), _TRUNCATE, "%.*s", (int)(z - (a + 2)), a + 2);
            if (!cn[0]) _snprintf_s(reg, sizeof(reg), _TRUNCATE, "%s", r[0] ? r : "-");
            else if (!strcmp(cn, "XController_Enemy")) _snprintf_s(reg, sizeof(reg), _TRUNCATE, "base enemy controller (%s)", cn);
            else if (!strcmp(cn, "XController_EnemyMelee")) _snprintf_s(reg, sizeof(reg), _TRUNCATE, "Melee base controller (%s)", cn);
            else _snprintf_s(reg, sizeof(reg), _TRUNCATE, "this class (%s)", cn);
        }
        char td[600];
        size_t tn = 0;
        td[0] = 0;
        for (int b = 0; b < GPTB_COUNT && tn + 8 < sizeof(td); b++) {
            if (!(m->tags & GPT(b))) continue;
            const int w = _snprintf_s(td + tn, sizeof(td) - tn, _TRUNCATE, "\n  %s: %s", kGPTagName[b], kGPTagDesc[b]);
            if (w < 0) break;
            tn += (size_t)w;
        }
        char fl[160];
        _snprintf_s(fl, sizeof(fl), _TRUNCATE, "%s%s%s%s%s%s%s", (m->flags & MF_NAME_VERIFIED) ? "" : "name INFERRED; ",
                    (m->flags & MF_PREV_DEP) ? "enter/exit depend on the previous/next mode; " : "",
                    (m->flags & MF_MASK_GATE) ? "resource mask 3: vt[8] may refuse; " : "",
                    (m->flags & MF_NESTS_4B) ? "enter reaches 4B in the same tick; " : "",
                    (m->flags & MF_NESTS_5B) ? "enter goes on to 5B at once; " : "",
                    (m->flags & MF_HOLD_CLOSED) ? "this cycle never reads the Hold byte; " : "",
                    v->redirect ? "button switches to 4C (5B arms the laser only from 4C, 0x570E70); " : "");
        _snprintf_s(v->tip, sizeof(v->tip), _TRUNCATE, "%s%s%s\nTransitions to: %s\nRegistered by: %s%s%s\n%s\n"
                    "en 0x%06X  up 0x%06X  ex 0x%06X\nStatic-analysis tokens: %s", kGPMStr[m->why], kGPMStr[m->why][0] ? "\n" : "",
                    m->cat == GPC_CONFIRM ? "Two clicks (Really?)." : m->cat == GPC_STICKY ? "Stays until switched." : "",
                    kGPMStr[m->trans][0] ? kGPMStr[m->trans] : "-", reg, td[0] ? "\nTags:" : "", td, fl,
                    m->en, m->up, m->ex, kGPMStr[m->fx][0] ? kGPMStr[m->fx] : "-");
        if (g_srOk) { // v9.5 F13: what this mode's own code does with the stun task (generated kGPSReads)
            const int k = StunReadIdx(e.ref.cVt, md.id);
            const size_t tn = strlen(v->tip);
            if (k < 0) {
                const DWORD rn = StunReaderNext(e.ctrlRow, md.row);
                if (rn) _snprintf_s(v->tip + tn, sizeof(v->tip) - tn, _TRUNCATE, "\nStun task: this mode's own code never reads it; it hands over to %02X, whose code does.", (unsigned)(rn & 0xFFF));
                else _snprintf_s(v->tip + tn, sizeof(v->tip) - tn, _TRUNCATE, "\nStun task: this mode's own code never reads it (a stun is ignored here; engine behaviour).");
            }
            else if (kGPSReads[k].toMode && kGPSReads[k].when)
                _snprintf_s(v->tip + tn, sizeof(v->tip) - tn, _TRUNCATE, "\nStun task: its code reads it (0x%06X) and switches to %02X %s.", kGPSReads[k].siteVa,
                            kGPSReads[k].toMode & 0xFFF, kGPSReads[k].when == GPSRW_PRESENT ? "while it exists" : "once it is gone");
            else _snprintf_s(v->tip + tn, sizeof(v->tip) - tn, _TRUNCATE, "\nStun task: its code looks at it (0x%06X; what it does with it is not decoded).", kGPSReads[k].siteVa);
        }
    } else {
        _snprintf_s(v->name, sizeof(v->name), _TRUNCATE, "mode_%02X", md.id & 0xFFF);
        strcpy_s(v->tip, sizeof(v->tip), "Not matched against gpig_modetab.h: disabled.");
    }
    const char* bw = BodyWhy(e);
    if (bw) { v->why = bw; return; }
    const ModeFacts f = FactsOf(e);
    v->why = ModeGate(f, md.id, v->redirect ? M_ACTIVE : md.id, md.row, md.match, v->whyBuf, sizeof(v->whyBuf), &v->confirmWhy);
    const WORD cf = e.curRow >= 0 ? kGPMModes[e.curRow].flags : 0;
    v->confirm = v->cat == GPC_CONFIRM || (cf & kLeaveConfirm) != 0 || v->confirmWhy != NULL;
}

const char* GPEnemyRouteText(const GPEnemy& e) {
    if (e.ctrlRow < 0) return "-";
    const bool b = (e.ctrlFlags & GPMC_GROUPB) != 0;
    switch (e.route) {
    case GPMR_INACTIVE:
        return b ? "engine Inactive (class reset); 4C exit 0x572960 is the engine un-weaponise, the 4B update 0x57F1B0 can re-weaponise"
                 : "engine Inactive (class reset), then the base update reaches 4B; forced 4B only if vt[8] refuses";
    case GPMR_FORCE4B_CONFIRM: return "forced 4B behind a confirm: the Inactive enter 0x55CC40 re-weaponises (engine never does this)";
    case GPMR_HOLD_ONLY: return "none: the 4B enter 0x564D60 re-weaponises; use Hold";
    }
    return "none (no engine Inactive route in the table)";
}

const char* GPEnemyDormantWhy(const GPEnemy& e, char* buf, size_t cap, bool* confirm) {
    *confirm = false;
    const char* bw = BodyWhy(e);
    if (bw) return bw;
    if (GPEnemyPendingTrig() == e.ref.t) return "running (see the job line at the top)";
    if (e.route == GPMR_NONE) return "no engine Inactive route for this controller in the table";
    if (e.route == GPMR_HOLD_ONLY) return "the engine's own 4B enter 0x564D60 re-weaponises it: use Hold instead";
    if (!(e.ctrlBC & 0x1000)) return "not Saberlizable (ctrl+0xBC bit 0x1000 clear)";
    if (!e.rowScanOk) return "chrctr scan ids are not 0x4220xxxx (SetWeaponised would strip scannability)";
    if (e.rowScanPlain == e.rowScanWeap) return "no dormant form (plain and weaponised scan names are equal)";
    if (e.allyT > 0.0f) return "allied: un-ally or wait for the timer first";
    if (e.curRow < 0) return "current mode is not in the table (leave rules unknown)";
    const GPMMode& m = kGPMModes[e.curRow];
    if (m.flags & MF_NO_DORMANT_FROM) {
        _snprintf_s(buf, cap, _TRUNCATE, "current mode %s (%02X): %s", kGPMStr[m.name], e.mode & 0xFFF,
                    (m.tags & GPT_KILLS) ? "kill run in progress" : "AI off");
        return buf;
    }
    if ((m.flags & MF_LEAVE_NEEDS_PARENT) && !e.parentOk) return "leaving the current mode without a parent crashes (0x58CFCF)";
    if (e.b695 == 0 && (e.mode == M_INACTIVE || e.mode == M_DORMANT) &&
        (e.phase == GPPH_APPLIANCE || e.phase == GPPH_REVERTING || e.phase == GPPH_NOOWNER))
        return "already dormant";
    *confirm = e.route == GPMR_FORCE4B_CONFIRM;
    return "";
}

const char* GPEnemyHoldNote(const GPEnemy& e) {
    if (e.curRow < 0 || !(kGPMModes[e.curRow].flags & MF_HOLD_CLOSED)) return "";
    const WORD f = kGPMModes[e.curRow].flags;
    if ((e.mode & 0xFFF) == 0x37 || (f & (MF_NO_DORMANT_FROM | MF_LEAVE_UNSTUN)))
        return "current mode never reads the Hold byte (kill run / AI off / knocked out: byte only)";
    return "current mode cycle never reads the Hold byte: Hold also switches to 5C";
}

const char* GPEnemyStunWhy(const GPEnemy& e, bool* confirm, const char** confirmWhy) {
    *confirm = false; *confirmWhy = "";
    const char* bw = BodyWhy(e);
    if (bw) return bw;
    if (!e.motorOk) return "motor function list unreadable";
    const char* g = StunGate(e.sf, confirm, confirmWhy);
    return g ? g : "";
}

const char* GPEnemyUnstunWhy(const GPEnemy& e, bool* confirm, const char** confirmWhy) {
    *confirm = false; *confirmWhy = "";
    const char* bw = BodyWhy(e);
    if (bw) return bw;
    if (!e.motorOk) return "motor function list unreadable";
    const char* g = UnstunGate(e.sf, confirm, confirmWhy);
    return g ? g : "";
}

// ---- v1.5 follow-up prediction (unified tab spec 5.3; gen ver 3 GPMMode.derive) ----
// The base decision trees (text.asm, VERIFIED): Inactive 0x5B0C30: 694 stay / 695 -> 20 / 697 -> 5C / else 4B; 4B 0x5B0C80:
// 694 -> 00 / 697 -> 5C / 695 -> 20 / stay; 4C 0x5B0CD0: 694 -> 00 / 697 -> 5C / !695 -> 4B / stay; 5C 0x5B0D20: 697 stay /
// 695 -> 4C / else 4B; Transform 0x20 0x5B17B0: 4C once the Transform task's is != 0 (want = 1 from its enter 0x5B1730).
// Enter side effect from the table: a mode whose static tokens carry INACT_LATCH_W clears 694 (Inactive enter 0x57F1A0).
static int ModeRowIn(int cr, DWORD id) { // the controller's table row for a mode id, -1 = not registered
    if (cr < 0 || cr >= kGPMCtrlN) return -1;
    const GPMCtrl& c = kGPMCtrls[cr];
    for (int i = c.firstMode; i < c.firstMode + c.nModes && i < kGPMModeN; i++) if (kGPMModes[i].id == id) return i;
    return -1;
}
static bool LatchClears(int row) { return row >= 0 && strstr(kGPMStr[kGPMModes[row].fx], "INACT_LATCH_W") != NULL; }

static int PredictCore(int cr, DWORD target, bool entering, BYTE b694, BYTE b695, BYTE b697, int is, char* buf, size_t cap,
                       DWORD* firstNext) {
    if (firstNext) *firstNext = 0xFFFFFFFF;
    buf[0] = 0;
    int row = ModeRowIn(cr, target);
    if (row < 0) { strcpy_s(buf, cap, "not in the table: follow-up unknown"); return GPPRED_UNKNOWN; }
    if (entering && LatchClears(row)) b694 = 0;
    size_t n = 0;
    bool inferred = false, looked = false;
    DWORD cur = target;
    int upd = 0, res = GPPRED_STAYS;
    const char* tail = "";
    for (int step = 0; step < 4; step++) {
        const GPMMode& m = kGPMModes[row];
        if (m.derive & GPMDV_VIA_CLASS) inferred = true; // class code runs before the base tree (CORRECTED rows are UNKNOWN kind)
        DWORD next = cur;
        bool wait = false;
        switch (m.derive & GPMDV_KIND) {
        case GPMDV_OWNER: // v9.5: says what the table knows (the update reads none of the flags), not that nothing else can switch it
            tail = upd ? ", then no flag follow-up" : "no flag follow-up (its update never reads 694/695/697; its own logic decides)"; break;
        case GPMDV_UNKNOWN: tail = upd ? ", then unknown" : "follow-up unknown (own flag logic)"; res = GPPRED_UNKNOWN; break;
        case GPMDV_TRANSFORM: next = M_ACTIVE; wait = is != 1; break;
        case GPMDV_FOLLOWS_IN: next = b694 ? cur : b695 ? M_XFORM : b697 ? M_HOLD : M_DORMANT; break;
        case GPMDV_FOLLOWS_4B: next = b694 ? M_INACTIVE : b697 ? M_HOLD : b695 ? M_XFORM : cur; break;
        case GPMDV_FOLLOWS_4C: next = b694 ? M_INACTIVE : b697 ? M_HOLD : !b695 ? M_DORMANT : cur; break;
        case GPMDV_FOLLOWS_5C: next = b697 ? cur : b695 ? M_ACTIVE : M_DORMANT; break;
        }
        if (tail[0]) break;
        if (next == cur) { tail = upd ? ", then stays" : "stays (the flags agree)"; break; }
        if (firstNext && !upd) *firstNext = next;
        res = GPPRED_MOVES;
        upd++;
        const int nr = ModeRowIn(cr, next);
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s-> %02X%s", n ? " " : "", next & 0xFFF, wait ? " (after the look)" : "");
        if (w > 0) n += (size_t)w;
        if (nr < 0) { tail = " (not registered: unknown)"; res = GPPRED_UNKNOWN; break; }
        if (wait) { is = 1; looked = true; }
        if (LatchClears(nr)) b694 = 0;
        cur = next;
        row = nr;
        if (step == 3) tail = ", ...";
    }
    char cnt[48] = "";
    if (upd) _snprintf_s(cnt, sizeof(cnt), _TRUNCATE, " (%s%d update%s)", looked ? "look + " : "<= ", upd, upd == 1 ? "" : "s");
    const size_t used = strlen(buf);
    _snprintf_s(buf + used, cap - used, _TRUNCATE, "%s%s%s", upd ? cnt : "", tail, inferred ? " [INFERRED: class code runs first]" : "");
    return res;
}

int GPEnemyPredictAfter(const GPEnemy& e, DWORD target, bool entering, char* buf, size_t cap, DWORD* firstNext) {
    if (!cap) return GPPRED_UNKNOWN;
    if (e.ctrlRow < 0) { strcpy_s(buf, cap, "controller not in the table"); if (firstNext) *firstNext = 0xFFFFFFFF; return GPPRED_UNKNOWN; }
    return PredictCore(e.ctrlRow, target, entering, e.b694, e.b695, e.b697, e.xfOk ? (int)e.is : -1, buf, cap, firstNext);
}

// ---- v1.5 generated engine entries (kGPMEntries) of the enemy's controller ----
static_assert((int)GPENT_ONDAMAGE == (int)GPME_ONDAMAGE && (int)GPENT_VT19 == (int)GPME_VT19 && (int)GPENT_VT22 == (int)GPME_VT22 &&
              (int)GPENT_VT61 == (int)GPME_VT61 && (int)GPENT_MSG == (int)GPME_MSG, "GPENT_* = GPME_* (gpig_modetab.h)");
int GPEnemyEntriesOf(const GPEnemy& e, GPEnemyEntryView* out, int max) {
    int n = 0;
    if (e.ctrlRow < 0) return 0;
    for (int i = 0; i < kGPMEntryN && n < max; i++) {
        const GPMEntry& en = kGPMEntries[i];
        if (en.ctrlVt != kGPMCtrls[e.ctrlRow].vt) continue;
        GPEnemyEntryView& v = out[n++];
        v.mode = en.mode; v.kind = en.kind; v.msg = en.msgId; v.fn = en.fnVa; v.site = en.siteVa;
        v.inferred = (en.flags & GPMEF_INFERRED) != 0;
        v.label = kGPMStr[en.label];
        v.modeIdx = -1;
        for (int k = 0; k < e.nModes; k++) if (e.modes[k].id == en.mode) { v.modeIdx = k; break; }
    }
    return n;
}

// ---- v9.5 F13: Force stun + the stun-task words for the Target tab / MCP rows ----
DWORD GPEnemyForceStunMode(const GPEnemy& e) { return e.sf.ok ? e.sf.forceMode : 0; }

void GPEnemyStunReadText(const GPEnemy& e, char* buf, size_t cap) {
    if (!cap) return;
    buf[0] = 0;
    if (e.sf.ok) StunReadWords(e.sf, e.ref.cVt, e.mode, buf, cap);
}

const char* GPEnemyFlagNote(const GPEnemy& e) {
    if (e.curRow < 0 || (kGPMModes[e.curRow].derive & GPMDV_KIND) != GPMDV_OWNER) return "";
    return "the current mode's update never reads the flags 694 / 695 / 697: a flag alone does not change its AI mode (engine behaviour)";
}

const char* GPEnemyForceStunWhy(const GPEnemy& e, const char** confirmWhy) {
    static char buf[224], cbuf[320];
    *confirmWhy = "";
    if (!GPFeatureOk(GF_ENEMY_STUN)) return GPFeatureWhy(GF_ENEMY_STUN);
    if (!GPFeatureOk(GF_ENEMY_MODES)) return GPFeatureWhy(GF_ENEMY_MODES);
    const char* bw = BodyWhy(e);
    if (bw) return bw;
    if (!e.sf.ok || !e.sf.forceMode) return "this controller has no Stunned mode in the generated tables";
    int idx = -1;
    for (int i = 0; i < e.nModes; i++) if (e.modes[i].id == e.sf.forceMode) { idx = i; break; }
    if (idx < 0) return "the Stunned mode is not registered on this controller";
    GPEnemyModeView v;
    GPEnemyModeViewOf(e, idx, &v);
    if (v.why) { _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s", v.why); return buf; } // v.why may point into the local view
    const char* kind = e.sf.forceKind == GPFS_KO ? "knock-out mode: it creates a stun with no time limit; Unstun + a mode switch end it"
                     : e.sf.forceKind == GPFS_RESTUN ? "re-stun mode: it re-creates a stun with no time limit every update; switch it out with Modes"
                     : e.sf.forceKind == GPFS_TIMED ? "the Mooch hit's mode route: senses off, link messages 0xC2 / 0x11A, ends on its own timer"
                     : "stun task + vt[8](Stunned mode): the mode's own update keeps it until the task is gone";
    _snprintf_s(cbuf, sizeof(cbuf), _TRUNCATE, "%s%s%s%s", kind, v.confirmWhy ? "; " : "", v.confirmWhy ? v.confirmWhy : "",
                // v9.5 fix: the timed route runs the op 0x85 setter (StunViaMode), as the Stun row's two-click says
                (e.sf.forceKind == GPFS_TIMED && e.sf.power == 0) ? "; its power byte is 0 (level script op 0x85): this re-arms it (+0x109 = 1)" : "");
    *confirmWhy = cbuf;
    return "";
}

const char* GPEnemyStunReactName(const GPEnemy& e) {
    if (!g_stOk) return "skipped (gpig_stuntab.h does not match the exe)";
    if (e.sf.reactRow < 0 || e.sf.reactRow >= kGPSReactN) return "unknown";
    if (e.sf.react == GPSR_PATH && !e.sf.pathOk) return "SpeakerWall path reversal: skipped, no Steer_FollowPath (crash site 0x57BF84)";
    if (e.sf.react == GPSR_SRC && !e.sf.srcOk) return "Iron heading: skipped, no valid player handler as the source";
    return kGPSReacts[e.sf.reactRow].name;
}

// ============================================================================================
// TICK side: Resolve + operations + dormant v2 job + trace
// ============================================================================================
struct RS { DWORD t, item, h, ctrl, row, mode; int cr, ty; };

// Recipe section 1 "Resolve(ref, needBody)": every TICK op re-validates its target first.
static const char* Resolve(const GPEnemyRef& r, bool needBody, bool allowDying, RS* o) {
    memset(o, 0, sizeof(*o));
    o->cr = -1;
    const DWORD t = r.t;
    if (!t || !GPLiveListContains(t)) return "trigger is no longer in the live list";
    if (Rd(t) != r.tVt || Rd(t + 0x100) != 0x1E000002 || Rd(t + 0x104) != r.sub) return "trigger changed (freed or reused)";
    if (*(const WORD*)(t + 0x134) != r.idx) return "trigger index changed (freed or reused)";
    if (Rd(t + 0x110) & 2) return "trigger is dead";
    int ty = -1;
    if (!GPTrigValidEx(t, &ty) || !GPIsMOType(ty)) return "not an MO_ trigger";
    o->t = t; o->ty = ty;
    o->row = ChrRow(TrigCharId(t));
    if (!needBody) return NULL;
    const DWORD item = Rd(t + 0xE8);
    if (!item) return "not spawned (no body)";
    if (item != r.item) return "body changed since it was picked (re-pick)";
    if (Rd(item + 0x14C) != t) return "body owner mismatch";
    const WORD f = *(const WORD*)(item + 0x10);
    if (f & 0x10) return "body is pending delete";
    if (f & 0x1000) return "body has item flag 0x1000 (meaning unknown: refused)";
    const DWORD h = Rd(item + 0x144);
    if (!h || h != r.h || Rd(h) != r.hVt || Rd(h + 4) != item) return "handler changed";
    if (!HandlerIsEnemy(h, NULL)) return "handler is not an XItemHandler_Enemy";
    const DWORD ctrl = Rd(h + 0x510);
    if (!ctrl || ctrl != r.ctrl || Rd(ctrl) != r.cVt || Rd(ctrl + 0x18) != h) return "controller changed";
    const int cr = CtrlRowOf(r.cVt);
    if (cr < 0) return "controller vtable not in gpig_modetab.h";
    if (!allowDying && MotorTask(h, kIdxDeathTask)) return "dying (Death task exists)";
    o->item = item; o->h = h; o->ctrl = ctrl; o->cr = cr; o->mode = CtrlMode(ctrl);
    return NULL;
}

static bool CallSetMode(DWORD obj, DWORD id) { // ctrl or motor function vt[8] (checked == 0x5BFA30)
    const SetMode_t fn = (SetMode_t)Rd(Rd(obj) + 8 * 4);
    if ((DWORD)fn != kVtSetMode) return false;
    return fn((void*)obj, 0, id);
}

static bool CallSetAllied(DWORD ctrl, int cr, int on, float secs) {
    const DWORD fn = Rd(Rd(ctrl) + 43 * 4);
    if (cr < 0 || fn != kGPMCtrls[cr].vt43) return false; // one of the 5 known functions (GPEnemyTablesOk)
    ((SetAllied_t)fn)((void*)ctrl, 0, on, secs);
    return true;
}

// Engine idiom 0x57299F: t->vt[0](1); slot = 0. Task vtables live in .rdata; the dtor is a thiscall ret 4.
static bool TaskDelete(DWORD h, DWORD idxAddr) {
    const DWORD tasks = Rd(h + 0x4EC), idx = Rd(idxAddr);
    if (!tasks || idx > 255) return false;
    const DWORD t = Rd(tasks + 4 * idx);
    if (!t) return false;
    const DWORD vt = Rd(t), f = InRdata(vt) ? Rd(vt) : 0;
    if (!InText(f)) return false;
    ((TaskDtor_t)f)((void*)t, 0, 1);
    *(volatile DWORD*)(tasks + 4 * idx) = 0;
    return true;
}

// Engine stop idiom (CutScene 0x4BF555, Shredder AI 0x5731CA): speed 0, desired/current heading = yaw, Jump +4 = 0.
static void MoveStop(DWORD h) {
    const DWORD mv = MotorTask(h, kIdxMoveTask);
    if (mv) {
        const float yaw = GameGetYaw((void*)h, 0); // 0x534E50 = the yaw the Move compare uses (0x4C7DBA)
        *(volatile float*)(mv + 0x08) = 0.0f;
        *(volatile float*)(mv + 0x0C) = yaw;
        *(volatile float*)(mv + 0x10) = yaw;
        *(volatile float*)(mv + 0x18) = yaw;
        *(volatile float*)(mv + 0x14) = 0.0f;
    }
    const DWORD jp = MotorTask(h, kIdxJumpTask);
    if (jp) *(volatile BYTE*)(jp + 4) = 0; // 0x4BF5C5
}

static void LiveFacts(const RS& s, ModeFacts* f) {
    f->cur = s.mode;
    f->curRow = CurModeRow(s.ctrl, s.cr);
    f->parentOk = Rd(s.t + 0x94) != 0;
    f->ironSquadOk = SquadOk(s.t, 0x1F0000BF);
    const DWORD own = ResOwner(s.h + 0x4C0, 1);
    f->ownerKind = own ? FnKind(own) : -1;
}

// After a switch away from a mode with MF_LEAVE_UNSTUN (Human/SWAT 31: FLT_MAX stun): Unstun 0x40CC40.
static const char* AfterLeave(const RS& s, int curRow, DWORD before) {
    if (curRow < 0 || !(kGPMModes[curRow].flags & MF_LEAVE_UNSTUN) || CtrlMode(s.ctrl) == before) return "";
    GameUnstun((void*)(s.h + 0x4C0), 0);
    return "; left the knocked-out mode: Unstun 0x40CC40";
}

// ---- trace (recipe "Mode trace"): logs one line per change, buffered (GPLog) ----
struct TraceState { DWORD item, cVt, mode, prev, scan, owner; BYTE b694, b695, b697, want, is, vision; bool xf, ally, dying, stun, blind; int stored; };
struct TraceSlot { GPEnemyRef ref; DWORD until; bool active, cont, have; TraceState last; };
static TraceSlot g_trOp, g_trCont; // main thread only

static void TraceRead(DWORD t, TraceState* s) { // caller holds an SEH frame
    memset(s, 0, sizeof(*s));
    s->mode = 0xFFFFFFFF;
    s->stored = ObjStateRead(Rd(t + 0x18));
    s->scan = Rd(t + 0x124);
    const DWORD item = Rd(t + 0xE8);
    s->item = item;
    if (!item || Rd(item + 0x14C) != t) return;
    const DWORD h = Rd(item + 0x144);
    if (!h || !HandlerIsEnemy(h, NULL)) return;
    s->b694 = *(const BYTE*)(h + 0x694); s->b695 = *(const BYTE*)(h + 0x695); s->b697 = *(const BYTE*)(h + 0x697);
    s->dying = MotorTask(h, kIdxDeathTask) != 0;
    s->stun = MotorTask(h, kIdxStunTask) != 0;
    const DWORD aw = AwOf(h); // v1.4 stun fix: vision sense on/off (Security 75 turns it off) and the aw+0xC blind
    s->vision = aw ? VisionOf(aw) : 0xFF;
    s->blind = aw && F(aw + 0xC) > 0.0f;
    s->owner = ResOwner(h + 0x4C0, 1);
    const DWORD xf = MotorTask(h, kIdxXfTask);
    if (xf) { s->xf = true; s->want = *(const BYTE*)(xf + 4); s->is = *(const BYTE*)(xf + 5); }
    const DWORD ctrl = Rd(h + 0x510);
    if (ctrl && Rd(ctrl + 0x18) == h && CtrlRowOf(Rd(ctrl)) >= 0) {
        s->cVt = Rd(ctrl);
        s->mode = CtrlMode(ctrl);
        s->prev = Rd(ctrl + 0x20);
        s->ally = *(const float*)(ctrl + 0xC0) > 0.0f;
    }
}

static void TraceStep(TraceSlot* sl, const char* tag) {
    if (!sl->active) return;
    if (!sl->cont && GetTickCount() - sl->until < 0x80000000u) { sl->active = false; GPLog("trace[%s] trigger 0x%08X: end", tag, sl->ref.t); return; }
    __try {
        if (!GPLiveListContains(sl->ref.t) || Rd(sl->ref.t) != sl->ref.tVt) {
            GPLog("trace[%s] trigger 0x%08X left the live list: trace stopped", tag, sl->ref.t);
            sl->active = false;
            return;
        }
        TraceState s;
        TraceRead(sl->ref.t, &s);
        if (sl->have && memcmp(&s, &sl->last, sizeof(s)) == 0) return;
        char mb[64], pb[64];
        const char* mn = GPEnemyModeName(s.cVt, s.mode, mb, sizeof(mb));
        const char* pn = GPEnemyModeName(s.cVt, s.prev, pb, sizeof(pb));
        GPLog("trace[%s] #%u mode %s (prev %s) 694/695/697=%u/%u/%u xf want/is=%s%u/%u res1=%s stun=%d vision=%s blind=%d ally=%d "
              "dying=%d item=0x%08X stored=%d scan=0x%08X", tag, (unsigned)sl->ref.idx, mn, pn, s.b694, s.b695, s.b697,
              s.xf ? "" : "(none)", s.want, s.is, FnNameOf(s.owner), (int)s.stun, s.vision == 0xFF ? "-" : s.vision ? "1" : "0",
              (int)s.blind, (int)s.ally, (int)s.dying, s.item, s.stored, s.scan);
        sl->last = s;
        sl->have = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        sl->active = false;
        GPLog("trace[%s]: exception, trace stopped", tag);
    }
}

static void TraceAfterOp(const GPEnemyRef& r) {
    g_trOp.ref = r; g_trOp.until = GetTickCount() + 10000; g_trOp.active = true; g_trOp.cont = false; g_trOp.have = false;
}

// v9.1 review: called every overlay frame while "Trace" is ticked; an aim-picked target can change every frame, so
// log through the buffered ring (GPLog), never GPLogNow (file open/close per call).
void GPEnemySetTrace(const GPEnemyRef* r) {
    if (!r) { if (g_trCont.active) GPLog("trace: continuous trace off"); g_trCont.active = false; return; }
    if (g_trCont.active && g_trCont.ref.t == r->t) return;
    g_trCont.ref = *r; g_trCont.active = true; g_trCont.cont = true; g_trCont.have = false;
    GPLog("trace: continuous trace on trigger 0x%08X #%u", r->t, (unsigned)r->idx);
}

enum { OPR_DONE = 0, OPR_REFUSED = 1, OPR_RETRY = 2 };

// v1.4 experimental ops: the Settings toggle and the gate are re-checked in the TICK (the UI may be a frame old)
static bool ExpOn(const char** why) {
    if (!ProxyCfg()->experimentalActions) { *why = "Experimental actions are off (Settings > Target)"; return false; }
    if (!GPFeatureOk(GF_EXP_ACTIONS)) { *why = GPFeatureWhy(GF_EXP_ACTIONS); return false; }
    return true;
}

// ============================================================================================
// Make dormant v2 (multi-tick job). Order
//   1 hopper/flyer pre-phases -> 2 anim-fix core (Move stop, Fly task, want = 0, TransformBack, drive tasks)
//   -> 3 SetWeaponised(0) -> 4 PersistState(0) -> 5 controller route (table) -> 6 MotionSensor laser -> 7 flyer follow-up
// ============================================================================================
static char g_pendDesc[128];

static const char* DormPhaseName(int p) {
    switch (p) {
    case DJ_GROUPB: return "waiting for Active (group B engine path)"; case DJ_HOP: return "waiting for the hop to land";
    case DJ_LAND: return "landing"; case DJ_CORE: return "TransformBack"; case DJ_LASER: return "holstering the laser";
    case DJ_FLYFIX: return "flyer follow-up";
    }
    return "?";
}

static void DormSetPhase(int p) { g_dj.phase = p; g_dj.tPhase = GetTickCount(); }
static DWORD DormElapsed() { return GetTickCount() - g_dj.tPhase; }

// v9.5 F12: every end of the job records its result (g_djResult, short) and raises g_djEndSeq, so the job event of a job that
// started and ended in one tick (instant) exists and carries what happened (the text is never empty).
static DWORD g_djEndSeq = 0;
static char g_djResult[160] = "";
static void DormEnd(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_djResult, sizeof(g_djResult), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_djEndSeq++;
    g_dj.active = false;
}

static void DormFinish(const char* how) {
    GPLogNow("enemy MakeDormant #%u done (%s, %.1f s): %s | %s", (unsigned)g_dj.ref.idx, how,
             (GetTickCount() - g_dj.tStart) / 1000.0f, g_dj.coreRes, g_dj.ctrlRes);
    TraceAfterOp(g_dj.ref);
    DormEnd("done (%s, %.1f s): %.80s", how, (GetTickCount() - g_dj.tStart) / 1000.0f, g_dj.ctrlRes);
}

// Gates re-run every tick (design B "Gates", engine data only). first = also the one-time "already dormant" check.
static const char* DormGates(const RS& s, bool first, char* buf, size_t cap) {
    const GPMCtrl& c = kGPMCtrls[s.cr];
    if (c.route == GPMR_NONE) return "no engine Inactive route for this controller in the table";
    if (c.route == GPMR_HOLD_ONLY) return "the 4B enter 0x564D60 re-weaponises (FlyingEggFan): use Hold";
    if (c.route == GPMR_FORCE4B_CONFIRM && !(g_dj.flags & GPDORM_CONFIRMED)) return "forced 4B needs the two-click confirm";
    if (!(Rd(s.ctrl + 0xBC) & 0x1000)) return "not Saberlizable (ctrl+0xBC bit 0x1000 clear, 0x5B3378)";
    if (!RowScanOk(s.row)) return "chrctr row scan ids are not 0x4220xxxx (SetWeaponised would strip scannability)";
    if (Rd(s.row + 0x58) == Rd(s.row + 0x5C)) return "no dormant form (plain and weaponised scan names are equal)";
    if (*(const float*)(s.ctrl + 0xC0) > 0.0f) return "allied (ctrl+0xC0 > 0)";
    if (!first && g_dj.ctrlDone && *(const BYTE*)(s.h + 0x695)) return "weaponised again meanwhile";
    const int cur = CurModeRow(s.ctrl, s.cr);
    if (cur < 0) return "current mode is not in the table (leave rules unknown)";
    const GPMMode& m = kGPMModes[cur];
    if (m.flags & MF_NO_DORMANT_FROM) {
        _snprintf_s(buf, cap, _TRUNCATE, "current mode %s (%02X) is a kill run / AI-off mode", kGPMStr[m.name], s.mode & 0xFFF);
        return buf;
    }
    if ((m.flags & MF_LEAVE_NEEDS_PARENT) && !Rd(s.t + 0x94)) return "leaving the current mode without a parent crashes (0x58CFCF)";
    if (first && !*(const BYTE*)(s.h + 0x695) && (s.mode == M_INACTIVE || s.mode == M_DORMANT)) {
        const DWORD own = ResOwner(s.h + 0x4C0, 1), xf = MotorTask(s.h, kIdxXfTask);
        const int k = own ? FnKind(own) : -1;
        if (!own || k == GPMK_XF || (k == GPMK_IDLE && (!xf || !*(const BYTE*)(xf + 5))))
            return "already dormant (695 = 0, mode 00/4B, appliance pose or TransformBack running)";
    }
    return NULL;
}

// Step 5: the controller route from the table (design B "Controller step").
static void CtrlStepDormant(const RS& s) {
    const int route = kGPMCtrls[s.cr].route;
    const DWORD cur = CtrlMode(s.ctrl);
    const int curRow = CurModeRow(s.ctrl, s.cr);
    char nb[64];
    if (route == GPMR_FORCE4B_CONFIRM) {
        const bool ok = CallSetMode(s.ctrl, M_DORMANT);
        const char* lv = ok ? AfterLeave(s, curRow, cur) : "";
        _snprintf_s(g_dj.ctrlRes, sizeof(g_dj.ctrlRes), _TRUNCATE, "forced 4B (confirmed; the next Inactive re-weaponises) -> %d, now %s%s",
                    (int)ok, GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)), lv);
        return;
    }
    if (cur == M_INACTIVE || cur == M_DORMANT) {
        _snprintf_s(g_dj.ctrlRes, sizeof(g_dj.ctrlRes), _TRUNCATE, "controller already in %s (no switch)",
                    GPEnemyModeName(Rd(s.ctrl), cur, nb, sizeof(nb)));
        return;
    }
    bool ok = CallSetMode(s.ctrl, M_INACTIVE); // class enter = the class's own reset (senses off, 694 = 0, ...)
    const char* how = "vt[8](Inactive)";
    if (!ok) { ok = CallSetMode(s.ctrl, M_DORMANT); how = "vt[8](Inactive) refused; forced 4B fallback"; }
    const DWORD now = CtrlMode(s.ctrl);
    const char* lv = ok ? AfterLeave(s, curRow, cur) : "";
    _snprintf_s(g_dj.ctrlRes, sizeof(g_dj.ctrlRes), _TRUNCATE, "%s -> %d, now %s%s%s%s", how, (int)ok,
                GPEnemyModeName(Rd(s.ctrl), now, nb, sizeof(nb)),
                (now == M_INACTIVE && *(const BYTE*)(s.h + 0x694)) ? "; parked in Inactive with 694 = 1 (AI idle, 695 = 0)" : "",
                (kGPMCtrls[s.cr].flags & GPMC_GROUPB) ? "; group B: the 4B update 0x57F1B0 can re-weaponise" : "", lv);
}

// Step 6, MotionSensor (GPMC_LASER_HOLSTER): after the switch (the 31 exit 0x570EE0 re-equips). 0 = done/n.a., 1 = busy.
static int LaserHolster(const RS& s) {
    if (!(kGPMCtrls[s.cr].flags & GPMC_LASER_HOLSTER)) return 0;
    if (!GPSigOk("E_InvFindWeapon") || !GPSigOk("E_LaserHolster") || !GPSigOk("D_LaserGuideVt60") || !GPSigOk("E_MSensorLaserBusy")) {
        GPLogNow("enemy MakeDormant #%u: laser holster skipped (signature mismatch)", (unsigned)g_dj.ref.idx);
        return 0;
    }
    const DWORD inv = Rd(s.h + 0x514); // the inventory POINTER (0x571456), never the address h+0x514
    if (!inv) return 0;
    const DWORD L = GameInvFindWeapon((void*)inv, 0, -1);
    if (!L || Rd(L) != kLaserGuideVt) {
        GPLogNow("enemy MakeDormant #%u: no laser guide weapon (0x%08X)", (unsigned)g_dj.ref.idx, L);
        return 0;
    }
    if (*(const BYTE*)(L + 0x6F4)) return 1; // firing (0x571467): the game never holsters mid-fire
    const DWORD fn = Rd(Rd(L) + 60 * 4);
    if (fn != kLaserHolsterFn) return 0;
    ((ThisVoid_t)fn)((void*)L, 0); // weapon mode 0x61000049
    GPLogNow("enemy MakeDormant #%u: MotionSensor laser holstered (vt[60] 0x590490)", (unsigned)g_dj.ref.idx);
    return 0;
}

// Step 2 (anim fix core, one tick). Returns OPR_DONE (next phase set), OPR_RETRY (group B: TransformBack blocked).
static int DormCore(const RS& s) {
    const DWORD h = s.h, M = h + 0x4C0;
    const bool groupB = (kGPMCtrls[s.cr].flags & GPMC_GROUPB) && Rd(Rd(s.ctrl) + 36 * 4) == kGroupBExit;
    MoveStop(h);                                     // 1. stop Move (engine idiom)
    if (TaskDelete(h, kIdxFlyTask)) g_dj.hadFly = true; // 2. Fly flag: else 0x503940 takes off again
    BYTE* xf = GameGetTransformTask((void*)M, 0, 0);  // 3. want = 0 always (a forward Transform exit 0x50D200 sets is = 1)
    if (xf) { if (!g_dj.xfSaved) { g_dj.xfOld = xf[4]; g_dj.xfSaved = true; } xf[4] = 0; }
    const DWORD xfFn = FindFnKind(M, GPMK_XF);
    char tb[112];
    bool blocked = false;
    if (xf && xfFn && (xf[5] == 1 || FnModeId(xfFn) == M_XFORM)) { // 4. TransformBack now (same request as 0x50D1F0)
        const bool ok = CallSetMode(xfFn, M_XF_BACK);
        if (ok) {
            const DWORD xm = FnModeId(xfFn);
            _snprintf_s(tb, sizeof(tb), _TRUNCATE, "%s", xm == M_XF_BACK ? "reverting (TransformBack 0x9000644)"
                                                           : !xf[5] ? "instant (no reverse animation)" : "TransformBack accepted");
        } else {
            const DWORD own = ResOwner(M, 1);
            if (groupB) { // exit 0x572960 deletes the transform task: only switch once TransformBack runs
                xf[4] = g_dj.xfOld;
                if (DormElapsed() < 5000) return OPR_RETRY;
                GPLogNow("enemy MakeDormant #%u aborted: TransformBack blocked by %s for 5 s (group B; nothing switched)",
                         (unsigned)g_dj.ref.idx, FnNameOf(own));
                DormEnd("aborted: TransformBack blocked by %s for 5 s (group B; nothing switched)", FnNameOf(own));
                return OPR_REFUSED;
            }
            blocked = true; // group A: want stays 0, the engine retries every frame (0x50D1F0)
            _snprintf_s(tb, sizeof(tb), _TRUNCATE, "blocked by %s (want stays 0: the engine retries)", FnNameOf(own));
        }
    } else {
        _snprintf_s(tb, sizeof(tb), _TRUNCATE, xf ? "no TransformBack needed (is = %u)" : "no transform task", xf ? xf[5] : 0);
    }
    // 5. drive tasks (kGPMTaskSlots policy; engine precedents 0x55DD53, 0x572990..0x572A1C, 0x552093)
    const bool moveIn = AllMoveInactive(M);
    char del[80] = "";
    size_t dn = 0;
    for (int i = 0; i < (int)(sizeof(kGPMTaskSlots) / sizeof(kGPMTaskSlots[0])); i++) {
        const GPMTaskSlot& ts = kGPMTaskSlots[i];
        bool go = false;
        if (ts.policy == GPMT_DEL) go = true;
        else if (ts.policy == GPMT_DEL_IF_MOVE_INACTIVE) go = moveIn && !blocked; // else it stays stopped
        else if (ts.policy == GPMT_DEL_IF_OVERRIDE) { const DWORD it = MotorTask(h, ts.idxGlobal); go = it && Rd(it + 4) != 0xFFFFFFFF; }
        if (go && TaskDelete(h, ts.idxGlobal) && dn + 1 < sizeof(del)) {
            const int w = _snprintf_s(del + dn, sizeof(del) - dn, _TRUNCATE, "%s%s", dn ? "/" : "", kGPMStr[ts.name]);
            if (w > 0) dn += (size_t)w;
        }
    }
    GameSetWeaponised((void*)h, 0, 0); // 3./4. of design B
    GamePersistState((void*)h, 0, 0);
    if (!g_dj.ctrlDone) { CtrlStepDormant(s); g_dj.ctrlDone = true; }
    char sticky[48] = "";
    if ((g_dj.flags & GPDORM_STICKY) && !(Rd(s.t + 0x110) & 0x80400) && s.row) { // placed: respawn dormant until reload
        const DWORD d4 = Rd(s.t + 0x1C), bit = *(const BYTE*)(s.row + 0x60) ? 1u : 0u;
        *(volatile DWORD*)(s.t + 0x1C) = (d4 & ~1u) | bit;
        _snprintf_s(sticky, sizeof(sticky), _TRUNCATE, "; sticky d4 0x%08X -> 0x%08X", d4, (d4 & ~1u) | bit);
    }
    _snprintf_s(g_dj.coreRes, sizeof(g_dj.coreRes), _TRUNCATE, "%s; deleted %s%s; 695 = %u, stored %d%s", tb, dn ? del : "nothing",
                (!moveIn || blocked) && MotorTask(h, kIdxMoveTask) ? " (Move kept, stopped)" : "", *(const BYTE*)(h + 0x695),
                ObjStateRead(Rd(s.t + 0x18)), sticky);
    DormSetPhase(DJ_LASER);
    return OPR_DONE;
}

static int DormStep(bool first) {
    RS s;
    char gb[160];
    const char* why = Resolve(g_dj.ref, true, false, &s);
    if (!why) why = DormGates(s, first, gb, sizeof(gb));
    if (why) {
        GPLogNow("enemy MakeDormant #%u %s: %s", (unsigned)g_dj.ref.idx, first ? "refused" : "aborted", why);
        DormEnd("%s", why);
        return OPR_REFUSED;
    }
    if (GetTickCount() - g_dj.tStart > 30000) { // all phases have their own limits; this is a safety net
        GPLogNow("enemy MakeDormant #%u aborted after 30 s in phase %s", (unsigned)g_dj.ref.idx, DormPhaseName(g_dj.phase));
        DormEnd("aborted after 30 s in phase %s", DormPhaseName(g_dj.phase));
        return OPR_REFUSED;
    }
    const DWORD h = s.h, M = h + 0x4C0;
    char nb[64];
    for (int guard = 0; guard < 8; guard++) {
        switch (g_dj.phase) {
        case DJ_GROUPB: { // Shredder/Toaster: prefer the engine path from Active (exit 0x572960 un-weaponises)
            const bool groupB = (kGPMCtrls[s.cr].flags & GPMC_GROUPB) != 0;
            if (!groupB || s.mode == M_ACTIVE) { DormSetPhase(DJ_HOP); continue; }
            if (DormElapsed() > 5000) {
                GPLogNow("enemy MakeDormant #%u: group B not in Active (4C) after 5 s (%s): continuing (a Toaster may keep the "
                         "robot idle while its transform task exists)", (unsigned)g_dj.ref.idx, GPEnemyModeName(Rd(s.ctrl), s.mode, nb, sizeof(nb)));
                DormSetPhase(DJ_HOP);
                continue;
            }
            return OPR_RETRY;
        }
        case DJ_HOP: { // hoppers (EnemyJump 470 / Fall 450): wait until both are Inactive
            const DWORD busy = HopperBusy(M);
            if (!busy) { DormSetPhase(DJ_LAND); continue; }
            if (DormElapsed() > 4000) {
                GPLogNow("enemy MakeDormant #%u: %s still active after 4 s: continuing", (unsigned)g_dj.ref.idx, FnNameOf(busy));
                DormSetPhase(DJ_LAND);
                continue;
            }
            return OPR_RETRY;
        }
        case DJ_LAND: { // flyers (anim fix F): stop the AI, request Land (Fly task +0x28, 0x504E0B), poll <= 4 s
            const DWORD fly = FindFnKind(M, GPMK_FLY), ft = MotorTask(h, kIdxFlyTask);
            if (!g_dj.landStarted) {
                if (!fly || !ft || FnModeId(fly) == M_INACTIVE) { DormSetPhase(DJ_CORE); continue; }
                GameSetWeaponised((void*)h, 0, 0);
                GamePersistState((void*)h, 0, 0);
                CtrlStepDormant(s);
                g_dj.ctrlDone = true;
                MoveStop(h);
                const DWORD ft2 = MotorTask(h, kIdxFlyTask); // the controller exit may have replaced it
                if (ft2) *(volatile BYTE*)(ft2 + 0x28) = 1;
                g_dj.landStarted = true; g_dj.hadFly = true;
                g_dj.tPhase = GetTickCount();
                GPLogNow("enemy MakeDormant #%u: flyer: SetWeaponised(0), PersistState(0), %s; Move stopped, Land requested",
                         (unsigned)g_dj.ref.idx, g_dj.ctrlRes);
                return OPR_RETRY;
            }
            const DWORD fm = fly ? FnModeId(fly) : M_INACTIVE;
            const bool ground = PhysGround(s.item);
            if (!ft || fm == M_INACTIVE || (fm == M_FLY_LAND && ground) || DormElapsed() > 4000) {
                GPLog("enemy MakeDormant #%u: landing ended after %.1f s (fly mode 0x%08X, ground %d, task %s)", (unsigned)g_dj.ref.idx,
                      DormElapsed() / 1000.0f, fm, (int)ground, ft ? "yes" : "gone");
                DormSetPhase(DJ_CORE);
                continue;
            }
            return OPR_RETRY;
        }
        case DJ_CORE: {
            const int r = DormCore(s);
            if (r != OPR_DONE) return r;
            continue;
        }
        case DJ_LASER: {
            if (LaserHolster(s) == 1) {
                if (DormElapsed() < 2000) return OPR_RETRY;
                GPLogNow("enemy MakeDormant #%u: laser still firing after 2 s: not holstered", (unsigned)g_dj.ref.idx);
            }
            if (!g_dj.hadFly) { DormFinish("ok"); return OPR_DONE; }
            DormSetPhase(DJ_FLYFIX);
            continue;
        }
        case DJ_FLYFIX: { // anim fix step 7 (INFERRED): Fly Inactive but still airborne -> clear like 0x504D62
            const DWORD fly = FindFnKind(M, GPMK_FLY);
            if (fly && FnModeId(fly) == M_INACTIVE && PhysAirborne(s.item)) {
                const DWORD p = PhysOf(s.item);
                *(volatile WORD*)(p + 8) = (WORD)(*(const WORD*)(p + 8) & 0xFFFE);
                GPLogNow("enemy MakeDormant #%u: airborne bit cleared (phys+8, as Land exit 0x504D62)", (unsigned)g_dj.ref.idx);
                DormFinish("ok, flyer");
                return OPR_DONE;
            }
            if (DormElapsed() > 1000) { DormFinish("ok, flyer"); return OPR_DONE; }
            return OPR_RETRY;
        }
        default:
            DormFinish("?");
            return OPR_DONE;
        }
    }
    return OPR_RETRY;
}

static int DormStepSEH(bool first) {
    __try {
        return DormStep(first);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPLogNow("enemy MakeDormant on 0x%08X raised an exception in phase %s and was aborted", g_dj.ref.t, DormPhaseName(g_dj.phase));
        DormEnd("aborted: exception in phase %s", DormPhaseName(g_dj.phase));
        return OPR_REFUSED;
    }
}

const char* GPEnemyPending() {
    if (!g_dj.active) return "";
    _snprintf_s(g_pendDesc, sizeof(g_pendDesc), _TRUNCATE, "MakeDormant on #%u: %s (%.1f s)", (unsigned)g_dj.ref.idx,
                DormPhaseName(g_dj.phase), (GetTickCount() - g_dj.tStart) / 1000.0f);
    return g_pendDesc;
}

DWORD GPEnemyPendingTrig() { return g_dj.active ? g_dj.ref.t : 0; }

// v9.5 F12 job events: the phase without the elapsed time (an event only when the phase changes) + the last result
void GPEnemyJobInfo(GPJobInfo* o) {
    memset(o, 0, sizeof(*o));
    o->active = g_dj.active;
    o->endSeq = g_djEndSeq;
    if (g_dj.active) _snprintf_s(o->phase, sizeof(o->phase), _TRUNCATE, "MakeDormant on #%u: %s", (unsigned)g_dj.ref.idx, DormPhaseName(g_dj.phase));
    _snprintf_s(o->result, sizeof(o->result), _TRUNCATE, "MakeDormant on #%u: %s", (unsigned)g_dj.ref.idx, g_djResult);
}

bool GPEnemyCancelPending(DWORD t, const char* by) { // t = 0: any job; else only a job on that trigger (Release)
    if (GetCurrentThreadId() != g_mainTid || !g_dj.active || (t && g_dj.ref.t != t)) return false;
    GPLogNow("enemy MakeDormant #%u cancelled by %s in phase %s", (unsigned)g_dj.ref.idx, by ? by : "the user", DormPhaseName(g_dj.phase));
    GPObjLogLine("Make dormant #%u cancelled (%s) in phase %s", (unsigned)g_dj.ref.idx, by ? by : "the user", DormPhaseName(g_dj.phase));
    DormEnd("cancelled by %s in phase %s", by ? by : "the user", DormPhaseName(g_dj.phase));
    return true;
}

static void ObsClearAll(); // v9.5 F13 (defined with the mode watch below)
void GPEnemyCancelAll() {
    if (g_dj.active) DormEnd("cancelled: the TICK body raised an exception");
    ObsClearAll(); // v9.5 F13: mode watches
    memset(g_sw, 0, sizeof(g_sw)); // v1.4 stun fix: GPigMAN stun watch
    g_trOp.active = false;
    g_trCont.active = false;
}

// ============================================================================================
// v1.4 stun fix: Stun / Unstun (TICK). Every step is logged (gforce_fix.log) and one line goes to the Action log.
// ============================================================================================
static int StunWatchSlot(const GPEnemyRef& r) {
    int k = WatchOf(r.t);
    for (int i = 0; k < 0 && i < 8; i++) if (!g_sw[i].active) k = i;
    if (k < 0) { k = 0; GPLog("enemy Stun: watch table full, slot 0 (#%u) reused", (unsigned)g_sw[0].ref.idx); memset(&g_sw[0], 0, sizeof(g_sw[0])); }
    if (!g_sw[k].active || g_sw[k].ref.t != r.t) { memset(&g_sw[k], 0, sizeof(g_sw[k])); g_sw[k].ref = r; }
    g_sw[k].active = true;
    return k;
}
static void StunWatchDrop(DWORD t) { for (int i = 0; i < 8; i++) if (g_sw[i].ref.t == t) g_sw[i].active = false; }

static void StunWatchStep() { // GPEnemyTick (flow 3, after the drain): engine dt * timescale like 0x53A0F6 / 0x576F00
    const float dt = F(kDtA) * F(kDtB);
    for (int i = 0; i < 8; i++) {
        StunWatch& w = g_sw[i];
        if (!w.active) continue;
        RS s;
        const char* rw = Resolve(w.ref, true, true, &s);
        if (rw) { GPLog("enemy Stun #%u: watch dropped: %s", (unsigned)w.ref.idx, rw); w.active = false; continue; }
        if (w.taskWatch) {
            const DWORD cur = MotorTask(s.h, kIdxStunTask);
            if (cur != w.task || F(cur + 4) != w.taskSecs) { // replaced or deleted by the engine (ally 0x5B1E8B, hit, flash, op 0xB7)
                GPLog("enemy Stun #%u %s: the stun task was replaced or deleted by the engine: GPigMAN expiry dropped", (unsigned)w.ref.idx, CtrlNameOf(s.cr));
                w.taskWatch = false;
            } else if ((w.taskLeft -= dt) <= 0.0f) {
                GameUnstun((void*)(s.h + 0x4C0), 0);
                GPLogNow("enemy Stun #%u %s: time up: task deleted (0x40CC40; no Stunned function consumes it); task now %s", (unsigned)w.ref.idx,
                         CtrlNameOf(s.cr), MotorTask(s.h, kIdxStunTask) ? "still there?" : "gone");
                GPObjLogLine("Stun #%u %s: time up, GPigMAN deleted the orphan stun task (0x40CC40)", (unsigned)w.ref.idx, CtrlNameOf(s.cr));
                w.taskWatch = false;
            }
        }
        if (w.blind) {
            w.blindLeft -= dt; w.engLeft -= dt;
            if (w.blindLeft <= 0.0f) w.blind = false;
        }
        if (!w.taskWatch && !w.blind) w.active = false;
    }
}
static void StunWatchStepSEH() {
    __try {
        StunWatchStep();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(g_sw, 0, sizeof(g_sw));
        GPLogNow("enemy Stun watch raised an exception and was cleared");
    }
}

// ---- v9.5 F13: the after-the-fact verdict. Whether a mode takes the stun task is established from the generated table and from
// observation, never from names: the TICK watches the controller mode after Stun / Unstun and reports what happened (ticks are
// counted like the Action log's "+N" lines: tick 1 = the op's own tick). Stun: the class's Stunned mode reached = it took the stun; no mode change for kObsQuiet ticks = the mode
// ignored the task (engine behaviour); the task gone first = the engine consumed it. Unstun (current mode waits for the task
// to go, per the table): the expected mode reached or not. One indented follow-up line into the Action log (+ the "action" event) per verdict. ----
enum { OBS_STUN = 1, OBS_UNSTUN = 2, kObsQuiet = 6, kObsMax = 60 };
struct ModeObs {
    bool active; int kind; GPEnemyRef ref;
    int ticks, quiet, changes;
    DWORD ctrlVt, startMode, last, stunMode, expectTo, rdSite;
    BYTE rdWhen; bool tabOk, hasRead, hasFn;
    DWORD reader;
    char trail[112];
};
static ModeObs g_obs[4]; // main thread only
static char g_opWhat[176]; // the running op's own words for the Action log line (WatchAfterOp); "" = the op-generic text

static void ObsStart(int kind, const GPEnemyRef& r, const RS& s, const GPStunFacts& f) {
    int k = -1;
    for (int i = 0; i < 4; i++) if (g_obs[i].active && g_obs[i].ref.t == r.t) k = i;   // same target: restart
    for (int i = 0; k < 0 && i < 4; i++) if (!g_obs[i].active) k = i;
    if (k < 0) { k = 0; GPLog("enemy: mode watch table full, slot 0 (#%u) reused", (unsigned)g_obs[0].ref.idx); }
    ModeObs& o = g_obs[k];
    memset(&o, 0, sizeof(o));
    o.active = true; o.kind = kind; o.ref = r; o.ctrlVt = Rd(s.ctrl);
    o.startMode = o.last = s.mode;
    o.stunMode = f.forceMode; o.expectTo = f.rdTo;
    o.rdSite = f.rdSite; o.rdWhen = f.rdWhen; o.tabOk = f.rdTabOk; o.hasRead = f.rdRow >= 0; o.hasFn = f.hasFn; o.reader = f.rdReader;
}

static void ObsFinish(ModeObs& o, const RS& s, const char* verdict) {
    char nm[64];
    const char* ctrl = CtrlNameOf(s.cr);
    GPEnemyModeName(o.ctrlVt, o.startMode, nm, sizeof(nm));
    char line[200];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "%s #%u %s (from %s): %s", o.kind == OBS_STUN ? "Stun" : "Unstun", (unsigned)o.ref.idx, ctrl, nm, verdict);
    GPLogNow("enemy %s", line);
    GPObjLogLine("   verdict: %s", line); // an indented follow-up: it groups under its Stun / Unstun action line and keeps that line's source
    o.active = false;
}

static void ObsStep() { // GPEnemyTick (flow 3, after the drain)
    for (int i = 0; i < 4; i++) {
        ModeObs& o = g_obs[i];
        if (!o.active) continue;
        RS s;
        const char* rw = Resolve(o.ref, true, true, &s);
        if (rw) { GPLog("enemy %s #%u: mode watch dropped: %s", o.kind == OBS_STUN ? "Stun" : "Unstun", (unsigned)o.ref.idx, rw); o.active = false; continue; }
        o.ticks++;
        const DWORD cur = CtrlMode(s.ctrl);
        const bool task = MotorTask(s.h, kIdxStunTask) != 0;
        char nb[64], v[176];
        if (cur != o.last) {
            GPEnemyModeName(o.ctrlVt, cur, nb, sizeof(nb));
            const size_t n = strlen(o.trail);
            _snprintf_s(o.trail + n, sizeof(o.trail) - n, _TRUNCATE, "%s%s at tick %d", n ? ", " : "", nb, o.ticks);
            o.changes++; o.last = cur; o.quiet = 0;
        } else {
            o.quiet++;
        }
        if (o.kind == OBS_STUN) {
            if (o.stunMode && cur == o.stunMode && o.changes) {
                _snprintf_s(v, sizeof(v), _TRUNCATE, "the mode took the stun: %s", o.trail);
                ObsFinish(o, s, v);
            } else if (!task) { // the engine consumed / deleted the task before the mode reacted
                if (o.changes) _snprintf_s(v, sizeof(v), _TRUNCATE, "the stun task was consumed after %d ticks; mode changes: %s", o.ticks, o.trail);
                else _snprintf_s(v, sizeof(v), _TRUNCATE, "the stun task was consumed after %d ticks (%s), the AI mode did not change", o.ticks,
                                 o.hasFn ? "Stunned motor function" : "no Stunned motor function: GPigMAN's timer or the engine deleted it");
                ObsFinish(o, s, v);
            } else if (o.quiet >= kObsQuiet || o.ticks >= kObsMax) {
                char tail[96] = "";
                if (o.stunMode) _snprintf_s(tail, sizeof(tail), _TRUNCATE, "; Force stun switches to %02X", o.stunMode & 0xFFF);
                if (!o.changes) {
                    if (o.hasRead) { // the table says the mode's update reads the task: log the live facts that answer why it did not act
                        const DWORD tk = MotorTask(s.h, kIdxStunTask), mo = Rd(s.ctrl + 0x1C);
                        GPLogNow("enemy Stun #%u mode watch diag: the table says %s reads the stun task at 0x%06X (%s), the mode did not change in %d ticks: "
                                 "task 0x%08X +4 %.2f +8 %.2f +0xD %u, mode object 0x%08X update impl 0x%06X, ctrl+0xC0 ally %.2f, 697 %u, Stunned function %s",
                                 (unsigned)o.ref.idx, GPEnemyModeName(o.ctrlVt, cur, nb, sizeof(nb)), o.rdSite,
                                 o.rdWhen == GPRDW_PRESENT ? "switches while the task exists" : o.rdWhen == GPRDW_ABSENT ? "switches once it is gone" : "use not decoded",
                                 o.quiet, tk, tk ? F(tk + 4) : 0.0f, tk ? F(tk + 8) : 0.0f, tk ? (unsigned)*(const BYTE*)(tk + 0xD) : 0u, mo,
                                 mo ? ResolveImpl(Rd(mo + 0x24), o.ctrlVt) : 0u, F(s.ctrl + 0xC0), (unsigned)*(const BYTE*)(s.h + 0x697),
                                 o.hasFn ? "yes" : "none");
                    }
                    _snprintf_s(v, sizeof(v), _TRUNCATE, "ignored the stun task: no mode change in %d ticks (engine behaviour%s)%s", o.quiet,
                                o.hasRead ? "; UNKNOWN why: the table says its code reads the stun task"
                                          : o.reader ? "; it reacts only after it hands over to a mode that reads the task" : "", tail);
                }
                else if (o.stunMode)
                    _snprintf_s(v, sizeof(v), _TRUNCATE, "mode changed (%s) but did not reach the stun mode within %d ticks%s", o.trail, o.ticks, tail);
                else
                    _snprintf_s(v, sizeof(v), _TRUNCATE, "mode changed after the stun task: %s (no stun mode in the table for this class)", o.trail);
                ObsFinish(o, s, v);
            }
        } else { // OBS_UNSTUN: the current mode's update waits for the task to go (table): did it leave?
            if (cur != o.startMode) {
                _snprintf_s(v, sizeof(v), _TRUNCATE, "left the mode after %d tick%s: %s%s", o.ticks, o.ticks == 1 ? "" : "s", o.trail,
                            o.expectTo && cur == o.expectTo ? " (as the table says)" : "");
                ObsFinish(o, s, v);
            } else if (o.quiet >= kObsQuiet || o.ticks >= kObsMax) {
                _snprintf_s(v, sizeof(v), _TRUNCATE, "stayed in the mode for %d ticks%s", o.quiet,
                            task ? " (a stun task exists again)" : "; its update did not leave although the stun task is gone (UNKNOWN why)");
                ObsFinish(o, s, v);
            }
        }
    }
}
static void ObsClearAll() { memset(g_obs, 0, sizeof(g_obs)); }
static void ObsStepSEH() {
    __try {
        ObsStep();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(g_obs, 0, sizeof(g_obs));
        GPLogNow("enemy mode watch raised an exception and was cleared");
    }
}

static void TraceAfterOpFor(const GPEnemyRef& r, float secs) { // the trace shows the natural end of the stun
    TraceAfterOp(r);
    const DWORD ms = (DWORD)(secs * 1000.0f) + 3000;
    g_trOp.until = GetTickCount() + (ms < 10000 ? 10000 : ms > 70000 ? 70000 : ms);
}

// ctrl vt[21](task, src) exactly as OnDamage 0x5B2896 calls it; skipped (logged) only where it would crash
static void StunReact(const RS& s, BYTE* task, const GPStunFacts& f, char* out, size_t cap) {
    if (!g_stOk) { _snprintf_s(out, cap, _TRUNCATE, "class reaction vt[21] skipped (%s)", g_stWhy); return; }
    const DWORD fn = Rd(Rd(s.ctrl) + 21 * 4);
    const int k = ReactRowOf(fn);
    if (k < 0) { _snprintf_s(out, cap, _TRUNCATE, "vt[21] 0x%08X not in gpig_stuntab.h: skipped", fn); return; }
    const GPSReact& R = kGPSReacts[k];
    if (R.kind == GPSR_NOOP) { _snprintf_s(out, cap, _TRUNCATE, "vt[21] base no-op 0x%06X", fn); return; }
    if (!task) { _snprintf_s(out, cap, _TRUNCATE, "vt[21] skipped: no task (the engine would pass NULL at 0x5B287E)"); return; }
    if (R.kind == GPSR_PATH && !FollowPathOf(s.ctrl, R.pathCi)) {
        _snprintf_s(out, cap, _TRUNCATE, "vt[21] 0x%06X skipped: no Steer_FollowPath found by the exact walk (0x57BF84 would call 0x5AADE0 with ECX = 0)", fn);
        return;
    }
    const DWORD src = PlayerSrcHandler();
    if (!src) { _snprintf_s(out, cap, _TRUNCATE, "vt[21] 0x%06X skipped: no valid player handler for the source ([0x912AA4])", fn); return; }
    ((OnStunned_t)fn)((void*)s.ctrl, 0, task, (void*)src);
    _snprintf_s(out, cap, _TRUNCATE, "vt[21] 0x%06X %s (source = player handler 0x%08X)", fn, R.name, src);
    (void)f;
}

// ---- route MODE: the Mooch hit 0x578C24..0x578C30 + the op 0x85 setter ----
static const char* StunViaMode(const GPEnemyRef& r, RS& s, const GPStunFacts& f, float want) {
    const GPSStunMode& sm = kGPSStunModes[f.smRow];
    char nb[64];
    if (g_dj.active && g_dj.ref.t == r.t) { // its controller step would leave 75 at once (exit sends 0x11A)
        GPLogNow("enemy: MakeDormant job on #%u (%s) cancelled by Stun (mode route)", (unsigned)g_dj.ref.idx, DormPhaseName(g_dj.phase));
        DormEnd("cancelled by Stun (mode route) in phase %s", DormPhaseName(g_dj.phase));
    }
    const DWORD before = s.mode;
    const float t0 = F(s.ctrl + sm.durOff);
    const BYTE p0 = *(const BYTE*)(s.ctrl + sm.gateOff);
    const bool entered = before != sm.id; // same id: 0x4B7122 returns without re-entering (a Mooch re-hit does nothing)
    if (entered) {
        if (!CallSetMode(s.ctrl, sm.id) || CtrlMode(s.ctrl) != sm.id) return "vt[8](stun mode) failed: the controller is not in it";
        RS s2; // the enter broadcast 0x410800C2 ran link vt[7] synchronously: re-validate before the next writes
        const char* rw = Resolve(r, true, false, &s2);
        if (rw) { GPLogNow("enemy Stun #%u: target changed during the 0xC2 broadcast (%s): stopped after vt[8]", (unsigned)r.idx, rw); return "target changed during the 0xC2 broadcast"; }
        if (CtrlMode(s2.ctrl) != sm.id) return "the controller left the stun mode during its enter broadcast";
        s = s2;
    }
    float secs = want;
    const char* src = "your value";
    if (!(secs > 0.0f)) {
        secs = entered ? F(s.ctrl + sm.durOff) : f.engDur; // the enter wrote trigger vt[21]() (0x5796B8)
        src = "engine (trigger vt[21])";
        if (!(secs > 0.0f)) { secs = StunDefaultSecs(s.t, s.h, Rd(s.ctrl)); src = "class default (chrctr row+0x24)"; }
    }
    const DWORD setter = Rd(Rd(s.ctrl) + sm.setterSlot * 4u);
    if (setter != sm.setter) return "ctrl vt[61] is not the generated setter 0x576EB0";
    ((SecPower_t)setter)((void*)s.ctrl, 0, 1, secs);          // +0x109 = 1, +0x100 = secs (0x576ED3)
    BYTE* task = GameGetStunTask((void*)(s.h + 0x4C0), 0, 1); // = 0x579733
    if (task) {
        *(volatile float*)(task + 4) = (float)((double)secs - *(const double*)sm.leadVa); // 0x579747
        *(volatile BYTE*)(task + 0xD) = 1;                                                  // 0x579758
    }
    const DWORD aw = AwOf(s.h);
    GPLogNow("enemy Stun #%u %s: mode route (Mooch hit, source check 0x578BF0 bypassed): %s -> vt[8](%02X)%s; SetPower vt[%u](1, %.1f s, %s): "
             "+0x%X %.1f -> %.1f, +0x%X %u -> %u; task %p +4 = %.2f s (+0xD = 1); vision sense %s; %s", (unsigned)r.idx, CtrlNameOf(s.cr),
             GPEnemyModeName(Rd(s.ctrl), before, nb, sizeof(nb)), sm.id & 0xFFF, entered ? "" : " (already in it: re-armed only)",
             (unsigned)sm.setterSlot, secs, src, (unsigned)sm.durOff, t0, F(s.ctrl + sm.durOff), (unsigned)sm.gateOff, p0,
             *(const BYTE*)(s.ctrl + sm.gateOff), task, task ? F((DWORD)task + 4) : 0.0f,
             aw ? (VisionOf(aw) == 0 ? "OFF (0x579718)" : VisionOf(aw) == 1 ? "ON (unexpected)" : "n/a") : "n/a",
             entered ? "links got 0x410800C2" : "no link message (no re-enter)");
    GPObjLogLine("Stun #%u %s: mode %02X (Mooch hit) for %.1f s (%s), senses off; ends by itself: 4C, message 0x11A, senses on",
                 (unsigned)r.idx, CtrlNameOf(s.cr), sm.id & 0xFFF, secs, src);
    _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Stun: Mooch hit vt[8](%02X) for %.1f s%s; now %s", sm.id & 0xFFF, secs,
                entered ? "" : " (already in it: re-armed)", GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)));
    TraceAfterOpFor(r, secs);
    return NULL;
}

// ---- route TASK: OnDamage 0x5B2875..0x5B2896 + the flash-path blind 0x5B1D57 ----
static const char* StunViaTask(const GPEnemyRef& r, const RS& s, const GPStunFacts& f, float want, bool blind) {
    const DWORD M = s.h + 0x4C0;
    const float secs = want > 0.0f ? want : StunDefaultSecs(s.t, s.h, Rd(s.ctrl));
    const DWORD old = MotorTask(s.h, kIdxStunTask);
    const float oldSecs = old ? F(old + 4) : 0.0f;
    BYTE* task = GameGetStunTask((void*)M, 0, 1); // = 0x42FC00(ctrl, 1) at 0x5B2879
    if (!task) return "stun task getter 0x42F980 returned NULL";
    *(volatile float*)(task + 4) = secs;          // 0x5B2888
    if (old) *(volatile BYTE*)(task + 0xD) = 1;   // a re-stun restarts the pose when Stunned +0x39 != 0 (0x4D52A2)
    char rx[176], bx[176] = "no blind (unticked)";
    StunReact(s, task, f, rx, sizeof(rx));
    const int w = StunWatchSlot(r);
    if (blind) {
        const DWORD aw = AwOf(s.h);
        if (!aw) strcpy_s(bx, sizeof(bx), "blind skipped: awareness h+0x648 not recognised");
        else {
            const float b0 = F(aw + 0xC);
            if (b0 < secs) { // max(): an engine blind (Vacuum grace 0x5879FA, flash) is never shortened
                *(volatile float*)(aw + 0xC) = secs;
                if (!g_sw[w].blind) g_sw[w].engLeft = b0; // what the engine had: Unstun restores at most this (counted down)
                g_sw[w].blind = true;
                g_sw[w].blindLeft = secs;
            }
            _snprintf_s(bx, sizeof(bx), _TRUNCATE, "flash-path blind aw+0xC %.1f -> %.1f s (GPigMAN extension: the engine flash writes <= 5 s; "
                        "blocks sense types 1, 3..6 at 0x5398B0)%s", b0, F(aw + 0xC), f.flashImmune ? "; note: flash-immune class (d4 bit3)" : "");
        }
    }
    if (!f.hasFn) {
        g_sw[w].taskWatch = true; g_sw[w].task = (DWORD)task; g_sw[w].taskSecs = secs; g_sw[w].taskLeft = secs;
    }
    if (!g_sw[w].taskWatch && !g_sw[w].blind) g_sw[w].active = false;
    const DWORD sfn = FindStunnedFn(M);
    GPLogNow("enemy Stun #%u %s: task route (damage stun 0x5B2875 + flash-path blind): task %p %s = %.1f s%s; %s; %s; Stunned function %s%s%s",
             (unsigned)r.idx, CtrlNameOf(s.cr), task, old ? "refreshed" : "created", secs,
             old ? (sfn && !*(const BYTE*)(sfn + 0x39) ? " (+0xD set, but this class ignores re-stuns: the pose keeps its time)" : " (+0xD retrigger)") : "",
             rx, bx, sfn ? FnNameOf(sfn) : "NONE", sfn ? "" : "; GPigMAN deletes the task when the time is up (0x40CC40)",
             old && oldSecs >= 1.0e30f ? "; replaced a FLT_MAX stun (confirmed)" : "");
    GPObjLogLine("Stun #%u %s: task %.1f s, %s, %s", (unsigned)r.idx, CtrlNameOf(s.cr), secs, rx, blind ? bx : "no blind");
    // v9.5 F13: say what the current mode's code does with the task (generated table), then watch what the mode did
    char words[160];
    StunReadWords(f, Rd(s.ctrl), s.mode, words, sizeof(words));
    if (f.forceMode && s.mode == f.forceMode) { // already in the class's Stunned mode: the task only re-arms its timer, nothing to wait for
        _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Stun task %.1f s %s; already in the Stunned mode (%s)", secs, old ? "refreshed" : "set", words);
    } else {
        _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Stun task %.1f s set; %s; watching %d ticks", secs, words, (int)kObsQuiet);
        ObsStart(OBS_STUN, r, s, f);
    }
    TraceAfterOpFor(r, secs);
    return NULL;
}

// ---- Unstun: mode route = op 0x85(1, 0) (the device leaves 75 itself); task route = the class end-stun message or 0x40CC40 ----
static const char* UnstunRun(const GPEnemyRef& r, const RS& s, const GPStunFacts& f) {
    char how[200] = "";
    const DWORD M = s.h + 0x4C0;
    const bool hadTask = MotorTask(s.h, kIdxStunTask) != 0;
    if (f.smOn && f.modeFeat) {
        const GPSStunMode& sm = kGPSStunModes[f.smRow];
        const DWORD setter = Rd(Rd(s.ctrl) + sm.setterSlot * 4u);
        if (setter != sm.setter) return "ctrl vt[61] is not the generated setter 0x576EB0";
        const float t0 = F(s.ctrl + sm.durOff);
        const BYTE p0 = *(const BYTE*)(s.ctrl + sm.gateOff);
        ((SecPower_t)setter)((void*)s.ctrl, 0, 1, 0.0f); // = op 0x85(1, 0): +0x109 = 1, +0x100 = 0
        if (hadTask) GameUnstun((void*)M, 0);            // ends the pose now (the engine ends it at +0x100 - 1.2)
        _snprintf_s(how, sizeof(how), _TRUNCATE, "mode route: SetPower vt[%u](1, 0): +0x%X %.1f -> 0, +0x%X %u -> 1; task %s; leaves %02X for 4C "
                    "in this frame's update (exit 0x576F60 sends 0x4108011A, 4C enter 0x576FD3 turns the senses on)", (unsigned)sm.setterSlot,
                    (unsigned)sm.durOff, t0, (unsigned)sm.gateOff, p0, hadTask ? "deleted (0x40CC40)" : "none", sm.id & 0xFFF);
    } else if (hadTask && f.endMsg) {
        int rr = 0;
        const char* sw = "";
        if (GPObjSendNow(s.t, 0x41080000u | f.endMsg, &rr, &sw) != 0) {
            static char b[224];
            _snprintf_s(b, sizeof(b), _TRUNCATE, "class end-stun message 0x%03X not sent: %s", f.endMsg, sw);
            return b;
        }
        _snprintf_s(how, sizeof(how), _TRUNCATE, "task route: class end-stun message 0x4108%04X (gpig_stuntab.h: its case calls 0x40CC40) -> r = %d",
                    f.endMsg, rr);
    } else if (hadTask) {
        GameUnstun((void*)M, 0);
        strcpy_s(how, sizeof(how), "task route: 0x40CC40 (= gamescript op 0xB7)");
    } else {
        strcpy_s(how, sizeof(how), "no stun task");
    }
    // blind: lower aw+0xC only by GPigMAN's share; a newer / larger engine blind (flash, Vacuum grace) stays
    char bx[160] = "no GPigMAN blind";
    const int w = WatchOf(r.t);
    const DWORD aw = AwOf(s.h);
    if (w >= 0 && g_sw[w].blind && aw) {
        const float cur = F(aw + 0xC), eng = g_sw[w].engLeft > 0.0f ? g_sw[w].engLeft : 0.0f;
        if (cur <= g_sw[w].blindLeft + 0.05f) {
            const float nv = cur < eng ? cur : eng;
            *(volatile float*)(aw + 0xC) = nv;
            _snprintf_s(bx, sizeof(bx), _TRUNCATE, "blind aw+0xC %.1f -> %.1f s (%s)", cur, nv, nv > 0.0f ? "the engine's own blind remains" : "cleared");
        } else {
            _snprintf_s(bx, sizeof(bx), _TRUNCATE, "blind aw+0xC %.1f s kept: the engine wrote a newer blind after ours", cur);
        }
    }
    StunWatchDrop(r.t);
    {   // v9.5 F13: the words follow the generated table; the mode watch confirms a leave the table expects
        char nb[64];
        GPEnemyModeName(Rd(s.ctrl), s.mode, nb, sizeof(nb));
        if (f.smOn && f.modeFeat)
            _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Unstun: op 0x85(1, 0): the device leaves %02X for 4C in this frame's update", f.stunModeId & 0xFFF);
        else if (hadTask && f.rdWhen == GPSRW_ABSENT && f.rdTo) {
            char to[64];
            GPEnemyModeName(Rd(s.ctrl), f.rdTo, to, sizeof(to));
            _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Unstun: stun task deleted; %s waits for it to go (0x%06X) and leaves for %s; watching %d ticks", nb,
                        f.rdSite, to, (int)kObsQuiet);
            ObsStart(OBS_UNSTUN, r, s, f);
        } else
            _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Unstun: %s; %s does not wait for the stun task to go (no AI mode change expected)",
                        hadTask ? "stun task deleted" : "no stun task", nb);
    }
    GPLogNow("enemy Unstun #%u %s: %s; task now %s; %s%s%s", (unsigned)r.idx, CtrlNameOf(s.cr), how,
             MotorTask(s.h, kIdxStunTask) ? "still there" : "gone", bx,
             f.smOn && !f.modeFeat ? "; still in 75 until its own timer runs out (stun-mode feature refused)" : "",
             f.restunMode ? "; mode 31 re-creates it next update" : f.koMode ? "; the controller stays in 31 (use Modes)" : "");
    GPObjLogLine("Unstun #%u %s: %s; %s", (unsigned)r.idx, CtrlNameOf(s.cr), how, bx);
    TraceAfterOp(r);
    return NULL;
}

// ============================================================================================
// Single-tick operations
// ============================================================================================
static int RunOpCore(const GPEnemyRef& r, int op, int ia, float fa) {
    RS s;
    const char* why = NULL;
    char gb[160];
    char nb[64], nb2[64];
    const char* name = GPEnemyOpName(op);
    switch (op) {
    case EOP_WEAPONISE: { // engine Saberlizer path 0x5B251F: 695 == 0, item flag 0x1000 clear, ctrl+0xBC & 0x1000; no mode gate
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (!(Rd(s.ctrl + 0xBC) & 0x1000)) { why = "not Saberlizable (ctrl+0xBC bit 0x1000 clear)"; break; }
        if (!RowScanOk(s.row)) { why = "chrctr row scan ids are not 0x4220xxxx (SetWeaponised would strip scannability)"; break; }
        if (*(const BYTE*)(s.h + 0x695)) { why = "already weaponised (h+0x695 = 1)"; break; }
        if (*(const BYTE*)(s.h + 0x694) && s.mode == M_INACTIVE)
            GPLogNow("enemy Weaponise: warning: inactive latch set (h+0x694): the class waits for its own trigger");
        GameSetWeaponised((void*)s.h, 0, 1);
        GPLogNow("enemy Weaponise #%u %s: SetWeaponised(1); 695 = %u, scan 0x%08X, mode %s (base chain: 4B -> 0x20 -> 4C, stored 1)",
                 (unsigned)r.idx, CtrlNameOf(s.cr), *(const BYTE*)(s.h + 0x695), Rd(s.t + 0x124),
                 GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)));
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_HOLD: { // v2: h+0x697 like gamescript ops 0x62/0x63; a cycle that never reads it also gets vt[8](5C)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        const BYTE before = *(const BYTE*)(s.h + 0x697);
        *(volatile BYTE*)(s.h + 0x697) = ia ? 1 : 0;
        char extra[160] = "";
        if (ia) {
            const int cur = CurModeRow(s.ctrl, s.cr);
            const WORD cf = cur >= 0 ? kGPMModes[cur].flags : 0;
            if (cf & MF_HOLD_CLOSED) {
                if ((s.mode & 0xFFF) == 0x37 || (cf & (MF_NO_DORMANT_FROM | MF_LEAVE_UNSTUN))) { // leaving 31 would wake a Human
                    _snprintf_s(extra, sizeof(extra), _TRUNCATE, "; byte only: %s is a kill run / AI-off / knocked-out mode", RowName(cur));
                } else if ((cf & MF_LEAVE_NEEDS_PARENT) && !Rd(s.t + 0x94)) {
                    strcpy_s(extra, sizeof(extra), "; byte only: leaving the current mode without a parent crashes (0x58CFCF)");
                } else {
                    const bool ok = CallSetMode(s.ctrl, M_HOLD);
                    const char* lv = ok ? AfterLeave(s, cur, s.mode) : "";
                    _snprintf_s(extra, sizeof(extra), _TRUNCATE, "; %s never reads 697: vt[8](5C) -> %d, now %s%s", RowName(cur), (int)ok,
                                GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)), lv);
                }
            }
        }
        GPLogNow("enemy Hold #%u %s: h+0x697 %u -> %u (mode %s)%s", (unsigned)r.idx, CtrlNameOf(s.cr), before, ia ? 1 : 0,
                 GPEnemyModeName(Rd(s.ctrl), s.mode, nb2, sizeof(nb2)), extra);
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_ALLY: { // recipe 4E: vt[43](1, row+0x38); then SetWeaponised(1) if ctrl+0xBC != 0 (engine 0x5B270D)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        float secs = s.row ? *(const float*)(s.row + 0x38) : 20.0f;
        if (!(secs >= 1.0f && secs <= 600.0f)) secs = 20.0f;
        const float before = *(const float*)(s.ctrl + 0xC0);
        if (!CallSetAllied(s.ctrl, s.cr, 1, secs)) { why = "SetAllied vtable slot is not the table's vt[43]"; break; }
        const char* weap = "skipped (ctrl+0xBC = 0)";
        if (Rd(s.ctrl + 0xBC)) {
            if (RowScanOk(s.row)) { GameSetWeaponised((void*)s.h, 0, 1); weap = "SetWeaponised(1)"; }
            else weap = "SetWeaponised skipped (row scan ids not 0x4220xxxx)";
        }
        GPLogNow("enemy Ally #%u %s: SetAllied(1, %.1f s) (timer %.1f -> %.1f), %s; an existing stun task is deleted (0x5B1E8B)",
                 (unsigned)r.idx, CtrlNameOf(s.cr), secs, before, *(const float*)(s.ctrl + 0xC0), weap);
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_UNALLY: { // only while allied: ctrl+0xC4 (saved team) is uninitialised before the first ally
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        const float tmr = *(const float*)(s.ctrl + 0xC0);
        if (!(tmr > 0.0f)) { why = "not allied (ctrl+0xC0 <= 0): SetAllied(0) would restore an uninitialised team"; break; }
        if (!CallSetAllied(s.ctrl, s.cr, 0, 0.0f)) { why = "SetAllied vtable slot is not the table's vt[43]"; break; }
        GPLogNow("enemy UnAlly #%u %s: SetAllied(0) (timer %.1f -> %.1f)", (unsigned)r.idx, CtrlNameOf(s.cr), tmr, *(const float*)(s.ctrl + 0xC0));
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_KILL: { // recipe 4F: the engine's XMotorTask_Death; DeathMode_Wait then stores 2
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        BYTE* task = GameGetDeathTask((void*)(s.h + 0x4C0), 0, 1);
        GPLogNow("enemy Kill #%u %s: Death task %p created (stored state will become 2 and persists into checkpoints/saves)",
                 (unsigned)r.idx, CtrlNameOf(s.cr), task);
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_DEVICE_POWER: { // v1.5 generated engine entry kind VT61: gamescript op 0x85's setter ctrl vt[61] 0x576EB0
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        const GPMEntry* en = NULL;
        for (int i = 0; i < kGPMEntryN && !en; i++)
            if (kGPMEntries[i].ctrlVt == Rd(s.ctrl) && kGPMEntries[i].kind == GPME_VT61) en = &kGPMEntries[i];
        if (!en) { why = "this controller has no op 0x85 setter (no VT61 entry in gpig_modetab.h)"; break; }
        const DWORD fn = Rd(Rd(s.ctrl) + (DWORD)en->slot * 4u);
        if (fn != en->fnVa) { why = "ctrl vt[61] is not the generated setter"; break; }
        const BYTE p0 = *(const BYTE*)(s.ctrl + 0x109); // power byte (0x576EC1 / 0x576ED3)
        char nb3[64];
        if (ia & 1) { // op 0x85(1, 0): power on, timer 0: the mode's own update leaves it this frame (0x576F3D: 0x11A, senses on)
            // fix step (review): the setter has no mode test (0x576ECD); refuse only the provable no-op (on, outside the mode)
            const bool inMode = s.mode == en->mode;
            if (!inMode && p0) { why = "already on (power +0x109 = 1) outside that mode: nothing to switch on"; break; }
            ((SecPower_t)fn)((void*)s.ctrl, 0, 1, 0.0f);
            if (inMode)
                GPLogNow("enemy DevicePower #%u %s: op 0x85(1, 0) = vt[%u](1, 0): +0x109 %u -> %u; the %02X update leaves to 4C (message 0x11A, senses on)",
                         (unsigned)r.idx, CtrlNameOf(s.cr), (unsigned)en->slot, p0, *(const BYTE*)(s.ctrl + 0x109), en->mode & 0xFFF);
            else
                GPLogNow("enemy DevicePower #%u %s: op 0x85(1, 0) = vt[%u](1, 0) outside %02X (in %s): +0x109 %u -> %u (re-armed: the next %02X ends on its timer)",
                         (unsigned)r.idx, CtrlNameOf(s.cr), (unsigned)en->slot, en->mode & 0xFFF, GPEnemyModeName(Rd(s.ctrl), s.mode, nb3, sizeof(nb3)),
                         p0, *(const BYTE*)(s.ctrl + 0x109), en->mode & 0xFFF);
        } else { // op 0x85(0): power off + vt[8](mode) (0x576EB7..0x576EC8): the device stays in the mode until powered on
            if (s.mode != en->mode) { // entering: the same gates and two-click rule as a switch into that mode
                const DWORD mobj = FindModeObj(s.ctrl, en->mode);
                if (!mobj) { why = "mode is not registered on this controller"; break; }
                int match;
                const int mrow = MatchMode(s.ctrl, s.cr, mobj, &match);
                ModeFacts f;
                LiveFacts(s, &f);
                const char* soft = NULL;
                if ((why = ModeGate(f, en->mode, en->mode, mrow, match, gb, sizeof(gb), &soft)) != NULL) break;
                const bool needConf = kGPMModes[mrow].cat == GPC_CONFIRM || soft || (f.curRow >= 0 && (kGPMModes[f.curRow].flags & kLeaveConfirm) != 0);
                if (needConf && !(ia & 2)) { why = soft ? soft : "this switch needs the two-click confirm"; break; }
            } else if (!p0) { why = "already off (power +0x109 = 0)"; break; }
            const DWORD before = s.mode;
            ((SecPower_t)fn)((void*)s.ctrl, 0, 0, 0.0f);
            GPLogNow("enemy DevicePower #%u %s: op 0x85(0) = vt[%u](0): +0x109 %u -> %u, %s -> %s%s", (unsigned)r.idx, CtrlNameOf(s.cr),
                     (unsigned)en->slot, p0, *(const BYTE*)(s.ctrl + 0x109), GPEnemyModeName(Rd(s.ctrl), before, nb, sizeof(nb)),
                     GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb3, sizeof(nb3)), before != en->mode ? " (enter: senses off, links 0xC2)" : "");
        }
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_SETMODE: { // v1.3a Modes: registered + matched row, gates of ModeGate(), then ctrl vt[8]
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        const DWORD id = (DWORD)ia;
        const DWORD mobj = FindModeObj(s.ctrl, id);
        if (!mobj) { why = "mode is not registered on this controller"; break; }
        int match;
        const int row = MatchMode(s.ctrl, s.cr, mobj, &match);
        const DWORD target = (row >= 0 && (kGPMModes[row].flags & MF_REDIRECT_4C)) ? M_ACTIVE : id;
        ModeFacts f;
        LiveFacts(s, &f);
        const char* soft = NULL;
        if ((why = ModeGate(f, id, target, row, match, gb, sizeof(gb), &soft)) != NULL) break;
        const bool needConf = kGPMModes[row].cat == GPC_CONFIRM || soft ||
                              (f.curRow >= 0 && (kGPMModes[f.curRow].flags & kLeaveConfirm) != 0);
        if (needConf && fa < 0.5f) { why = soft ? soft : "this switch needs the two-click confirm"; break; }
        const bool ok = CallSetMode(s.ctrl, target);
        const char* lv = ok ? AfterLeave(s, f.curRow, f.cur) : "";
        GPLogNow("enemy SetMode #%u %s: %s -> vt[8](%s)%s = %d, now %s%s", (unsigned)r.idx, CtrlNameOf(s.cr),
                 GPEnemyModeName(Rd(s.ctrl), f.cur, nb, sizeof(nb)), RowName(row), target != id ? " redirected to 4C" : "", (int)ok,
                 GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb2, sizeof(nb2)), lv);
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_STUN: { // v1.4 stun fix: the engine's own stun for this class (route MODE / TASK, gpig_stuntab.h)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        GPStunFacts f;
        StunFactsOf(s.t, s.h, s.ctrl, s.cr, true, &f);
        bool conf = false;
        const char* cw = "";
        if ((why = StunGate(f, &conf, &cw)) != NULL) break;
        if (conf && !(ia & GPSTUN_CONFIRMED)) { _snprintf_s(gb, sizeof(gb), _TRUNCATE, "needs the two-click confirm: %s", cw); why = gb; break; }
        const float want = fa > 0.0f ? (fa < 0.1f ? 0.1f : fa > 3600.0f ? 3600.0f : fa) : 0.0f;
        if (f.smRow >= 0 && f.route != GPSTUN_ROUTE_MODE)
            GPLog("enemy Stun #%u %s: stun mode not used: %s", (unsigned)r.idx, CtrlNameOf(s.cr), f.noModeWhy);
        why = f.route == GPSTUN_ROUTE_MODE ? StunViaMode(r, s, f, want) : StunViaTask(r, s, f, want, (ia & GPSTUN_BLIND) != 0);
        if (why) break;
        return OPR_DONE;
    }
    case EOP_UNSTUN: { // v1.4 stun fix: mode route op 0x85(1, 0) / class end-stun message / 0x40CC40; GPigMAN blind share
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        GPStunFacts f;
        StunFactsOf(s.t, s.h, s.ctrl, s.cr, true, &f);
        bool conf = false;
        const char* cw = "";
        if ((why = UnstunGate(f, &conf, &cw)) != NULL) break;
        if (conf && !(ia & GPSTUN_CONFIRMED)) { _snprintf_s(gb, sizeof(gb), _TRUNCATE, "needs the two-click confirm: %s", cw); why = gb; break; }
        if ((why = UnstunRun(r, s, f)) != NULL) break;
        return OPR_DONE;
    }
    case EOP_FORCE_STUN: { // v9.5 F13: the override for a mode that ignores the stun task: the class's own Stunned mode, entered directly
        if (!(ia & GPSTUN_CONFIRMED)) { why = "Force stun is always two clicks (confirm first)"; break; }
        if (!GPFeatureOk(GF_ENEMY_MODES)) { why = GPFeatureWhy(GF_ENEMY_MODES); break; }
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        GPStunFacts f;
        StunFactsOf(s.t, s.h, s.ctrl, s.cr, true, &f);
        if (!f.ok || !f.forceMode) { why = "this controller has no Stunned mode in the generated tables (gpig_stuntab.h)"; break; }
        const DWORD id = f.forceMode;
        const DWORD mobj = FindModeObj(s.ctrl, id);
        if (!mobj) { why = "mode is not registered on this controller"; break; }
        int match;
        const int row = MatchMode(s.ctrl, s.cr, mobj, &match);
        ModeFacts mf;
        LiveFacts(s, &mf);
        const char* soft = NULL;
        // the same gates as the raw Modes row (crashes, BLOCK rows, unmatched code, "current mode"); soft risks and CONFIRM
        // categories are what the two clicks acknowledge
        if ((why = ModeGate(mf, id, id, row, match, gb, sizeof(gb), &soft)) != NULL) break;
        const float want = fa > 0.0f ? (fa < 0.1f ? 0.1f : fa > 3600.0f ? 3600.0f : fa) : 0.0f;
        if (f.forceKind == GPFS_TIMED) { // Security 75: the Mooch hit's own mode route (vt[8](75) + the op 0x85 setter), bypassing its 695 / time gates
            if (f.smRow < 0 || !f.modeFeat) { why = f.smRow < 0 ? "the stun-mode row does not match (gpig_stuntab.h)" : f.noModeWhy; break; }
            if (f.power == 0) GPLogNow("enemy ForceStun #%u: power byte +0x109 is 0 (level script op 0x85): the stun re-arms it", (unsigned)r.idx);
            if ((why = StunViaMode(r, s, f, want)) != NULL) break;
            return OPR_DONE;
        }
        const DWORD M = s.h + 0x4C0, oldTask = MotorTask(s.h, kIdxStunTask);
        const DWORD before = s.mode;
        BYTE* task = NULL;
        float secs = 0.0f;
        if (f.forceKind == GPFS_TASKMODE) { // that mode's update waits for the stun task (kGPSReads): create it first, like the engine's hit does
            secs = want > 0.0f ? want : StunDefaultSecs(s.t, s.h, Rd(s.ctrl));
            task = GameGetStunTask((void*)M, 0, 1);
            if (!task) { why = "stun task getter 0x42F980 returned NULL"; break; }
            *(volatile float*)(task + 4) = secs;
            if (oldTask) *(volatile BYTE*)(task + 0xD) = 1;
        }
        const bool ok = CallSetMode(s.ctrl, id);
        if (!ok || CtrlMode(s.ctrl) != id) {
            if (task && !oldTask) GameUnstun((void*)M, 0); // do not leave the task we created behind
            why = "vt[8](stun mode) failed: the controller is not in it";
            break;
        }
        const char* lv = AfterLeave(s, mf.curRow, before);
        if (task && !f.hasFn) { // no Stunned motor function: nobody else deletes the task
            const int w = StunWatchSlot(r);
            g_sw[w].taskWatch = true; g_sw[w].task = (DWORD)task; g_sw[w].taskSecs = secs; g_sw[w].taskLeft = secs;
        }
        char to[64] = "";
        for (int i = 0; i < kGPSReadN; i++) // what the engine data says ends the stun in that mode
            if (kGPSReads[i].ctrlVt == Rd(s.ctrl) && kGPSReads[i].id == id && kGPSReads[i].when == GPSRW_ABSENT && kGPSReads[i].toMode)
                GPEnemyModeName(Rd(s.ctrl), kGPSReads[i].toMode, to, sizeof(to));
        const char* kindText = f.forceKind == GPFS_KO ? "knock-out mode: it creates a stun with no time limit; Unstun + a mode switch end it"
                             : f.forceKind == GPFS_RESTUN ? "re-stun mode: it re-creates a stun with no time limit every update; switch it out with Modes"
                             : to[0] ? to : "the mode's own logic ends it";
        GPLogNow("enemy ForceStun #%u %s: %s%svt[8](%s) = %d, now %s%s; %s", (unsigned)r.idx, CtrlNameOf(s.cr),
                 task ? "stun task " : "", task ? (oldTask ? "refreshed " : "created ") : "", RowName(row), (int)ok,
                 GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)), lv, kindText);
        _snprintf_s(g_opWhat, sizeof(g_opWhat), _TRUNCATE, "Force stun: %s%svt[8](%02X) from %s; now %s; %s%s", task ? "stun task " : "",
                    task ? "set + " : "", id & 0xFFF, GPEnemyModeName(Rd(s.ctrl), before, nb2, sizeof(nb2)),
                    GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb, sizeof(nb)), f.forceKind == GPFS_TASKMODE && to[0] ? "leaves for " : "", kindText);
        TraceAfterOpFor(r, secs);
        return OPR_DONE;
    }
    case EOP_EGG_WALK: { // LIVE: u8 ctrl+0xF8 (EggFan controller only, size 0xFC)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (!IsEggFanTrig(s.t) || Rd(s.ctrl) != VT_C_EGGFAN || kGPMCtrls[s.cr].size < 0xFC) { why = "not an EggFan controller (0x70E224, size 0xFC)"; break; }
        const BYTE before = *(const BYTE*)(s.ctrl + 0xF8);
        *(volatile BYTE*)(s.ctrl + 0xF8) = ia ? 1 : 0;
        GPLogNow("enemy EggFanWalk #%u: ctrl+0xF8 %u -> %u (takes effect at the next Active update; a running chase continues)",
                 (unsigned)r.idx, before, ia ? 1 : 0);
        return OPR_DONE;
    }
    case EOP_BLENDER_LIVE: { // recipe 4I "Live liquid (partial)": texture + scan only; attacks keep the old liquid
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (Rd(s.t) != VT_T_BLENDER || Rd(s.t + 0x104) != SUB_BLENDER || Rd(s.h) != VT_H_BLENDER) { why = "not a Food Processor (MO_Blender)"; break; }
        DWORD hci = 0;
        if (!HandlerIsEnemy(s.h, &hci) || Rd(hci + 8) < 0x6A0) { why = "handler class size < 0x6A0 (h+0x69C would be out of bounds)"; break; }
        if (!RowScanOk(s.row) || !Rd(s.h + 0x51C)) { why = "chrctr row missing or scan ids not 0x4220xxxx"; break; }
        if (ia < 0 || ia > 2) { why = "liquid must be 0 Oil, 1 Radioactive or 2 Glue"; break; }
        const DWORD v = 0x7D000000u + (DWORD)ia, beforeT = Rd(s.t + 0x24), beforeH = Rd(s.h + 0x69C);
        *(volatile DWORD*)(s.t + 0x24) = v;
        *(volatile DWORD*)(s.h + 0x69C) = v;
        GameBlenderTexture((void*)s.h, 0);
        GameSetWeaponised((void*)s.h, 0, *(const BYTE*)(s.h + 0x695)); // refresh the scan id only
        GPLogNow("enemy FoodProcessorLiveLiquid #%u: d6 0x%08X -> 0x%08X, h+0x69C 0x%08X -> 0x%08X, texture + scan refreshed "
                 "(scan 0x%08X); attacks/puddles keep the old liquid until a respawn", (unsigned)r.idx, beforeT, v, beforeH, v, Rd(s.t + 0x124));
        return OPR_DONE;
    }
    case EOP_COFFEE_ARM: { // recipe 4J (experimental, AI side only)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        DWORD hci = 0;
        if (Rd(s.h) != VT_H_COFFEE || !HandlerIsEnemy(s.h, &hci) || Rd(hci + 8) < 0x6A0) { why = "not a Coffee Maker handler (0x70D84C, size 0x6A0)"; break; }
        const BYTE before = *(const BYTE*)(s.h + 0x69C);
        *(volatile BYTE*)(s.h + 0x69C) = ia ? 1 : 0;
        GPLogNow("enemy CoffeeMakerArm #%u: h+0x69C %u -> %u (attack gate only; the arm mesh does not change)", (unsigned)r.idx, before, ia ? 1 : 0);
        return OPR_DONE;
    }
    case EOP_IRON_F5: { // recipe 4J (experimental, meaning unknown)
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (Rd(s.ctrl) != VT_C_IRON || kGPMCtrls[s.cr].size < 0x104) { why = "not an Iron controller (0x70FADC, size 0x104)"; break; }
        const BYTE before = *(const BYTE*)(s.ctrl + 0xF5);
        *(volatile BYTE*)(s.ctrl + 0xF5) = ia ? 1 : 0;
        GPLogNow("enemy IronF5 #%u: ctrl+0xF5 %u -> %u", (unsigned)r.idx, before, ia ? 1 : 0);
        return OPR_DONE;
    }
    case EOP_INSTANT_WEAPONISE: { // v1.4 experimental: exact replica of the engine's instant path 0x412705..0x41274A
        if (!ExpOn(&why)) break;
        if (!(ia & 2)) { why = "needs the two-click confirm"; break; }
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (s.mode == M_ACTIVE) { why = "already Active (4C): the engine path skips it too (0x412712)"; break; }
        const BYTE b695 = *(const BYTE*)(s.h + 0x695);
        const DWORD before = s.mode;
        BYTE* xf = GameGetTransformTask((void*)(s.h + 0x4C0), 0, 1); // 0x412721: create = 1
        if (xf) { *(volatile BYTE*)(xf + 4) = 1; *(volatile BYTE*)(xf + 5) = 1; } // want = is = 1 (0x41272A)
        GameSetWeaponised((void*)s.h, 0, 1);                                    // 0x412736
        const bool ok = CallSetMode(s.ctrl, M_ACTIVE);                          // ctrl vt[8](0x6100004C), 0x412748
        GPLogNow("enemy InstantWeaponise #%u %s: Xf task %p want/is 1/1, SetWeaponised(1) (695 %u -> %u, scan 0x%08X), vt[8](4C) = %d, "
                 "mode %s -> %s; stored state not written (0x412719 does not either)", (unsigned)r.idx, CtrlNameOf(s.cr), xf, b695,
                 *(const BYTE*)(s.h + 0x695), Rd(s.t + 0x124), (int)ok, GPEnemyModeName(Rd(s.ctrl), before, nb, sizeof(nb)),
                 GPEnemyModeName(Rd(s.ctrl), CtrlMode(s.ctrl), nb2, sizeof(nb2)));
        GPObjLogLine("Instant weaponise #%u %s: Xf want/is 1/1%s, SetWeaponised(1) 695 %u -> %u, vt[8](4C) = %d, now %s (no stored 1)",
                     (unsigned)r.idx, CtrlNameOf(s.cr), xf ? "" : " (no task)", b695, *(const BYTE*)(s.h + 0x695), (int)ok, nb2);
        TraceAfterOp(r);
        return OPR_DONE;
    }
    case EOP_BERSERK_VARIANT: { // v1.4 experimental: the cooked-Berserk variant fields (0x507A50 sets them), set live
        if (!ExpOn(&why)) break;
        if (!(ia & 2)) { why = "needs the two-click confirm"; break; }
        if ((why = Resolve(r, true, false, &s)) != NULL) break;
        if (Rd(s.t) != VT_T_BERSERK) { why = "not an MO_Berserk trigger (0x6F5E7C, size 0x168)"; break; }
        if (Rd(s.ctrl) != VT_C_BERSERK || kGPMCtrls[s.cr].size < 0xFC) { why = "not the Berserk controller (0x70D1A4, size 0xFC)"; break; }
        if (!GPSigOk("E_BerserkCtrlInit") || !GPSigOk("E_BerserkAllyTimer") || !GPSigOk("E_BerserkDropMask") || !GPSigOk("D_BerserkAllyDelay")) {
            why = "Berserk signatures do not match";
            break;
        }
        const BYTE o164 = *(const BYTE*)(s.t + 0x164), o165 = *(const BYTE*)(s.t + 0x165);
        const float oF4 = *(const float*)(s.ctrl + 0xF4), tmr = *(const float*)(s.ctrl + 0xC0);
        if (ia & 1) { // allied: +0x165 = 1 and the engine's own 0.7 s delay; its update 0x551D90 then calls vt[43](1, row+0x38)
            *(volatile BYTE*)(s.t + 0x165) = 1;
            *(volatile BYTE*)(s.t + 0x164) = 0;
            *(volatile float*)(s.ctrl + 0xF4) = *(const float*)kBerserkAllyDelay;
            GPLogNow("enemy BerserkVariant #%u allied: +0x165 %u -> 1, +0x164 %u -> 0 (drops: d13 / chips), ctrl+0xF4 %.2f -> %.2f s "
                     "(the Berserk update allies it when it runs out)", (unsigned)r.idx, o165, o164, oF4, *(const float*)(s.ctrl + 0xF4));
            GPObjLogLine("Berserk #%u -> allied: +0x165 = 1, +0x164 = 0, ally delay %.2f s (its own update calls SetAllied)", (unsigned)r.idx,
                         *(const float*)(s.ctrl + 0xF4));
        } else { // hostile: +0x164 = 1 (drop mask 0x8040), pending delay cancelled, an active alliance ended like Un-ally
            *(volatile BYTE*)(s.t + 0x165) = 0;
            *(volatile BYTE*)(s.t + 0x164) = 1;
            *(volatile float*)(s.ctrl + 0xF4) = 0.0f;
            const bool un = tmr > 0.0f && CallSetAllied(s.ctrl, s.cr, 0, 0.0f); // ctrl+0xC4 is valid only after an ally
            GPLogNow("enemy BerserkVariant #%u hostile: +0x165 %u -> 0, +0x164 %u -> 1 (drop mask 0x8040), ctrl+0xF4 %.2f -> 0, %s",
                     (unsigned)r.idx, o165, o164, oF4, un ? "SetAllied(0)" : tmr > 0.0f ? "SetAllied(0) FAILED (vt[43] not the table's)" : "was not allied");
            GPObjLogLine("Berserk #%u -> hostile: +0x165 = 0, +0x164 = 1 (drop mask 0x8040), delay cancelled, %s", (unsigned)r.idx,
                         un ? "un-allied" : "was not allied");
        }
        TraceAfterOp(r);
        return OPR_DONE;
    }
    default:
        why = "unknown operation";
    }
    GPLogNow("enemy %s on #%u refused: %s", name, (unsigned)r.idx, why ? why : "?");
    GPObjLogLine("%s #%u refused: %s", name, (unsigned)r.idx, why ? why : "?"); // v1.5: every op (the fixed "last:" line shows it)
    return OPR_REFUSED;
}

static int RunOpSEH(const GPEnemyRef& r, int op, int ia, float fa) {
    __try {
        return RunOpCore(r, op, ia, fa);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPLogNow("enemy %s on 0x%08X raised an exception and was aborted", GPEnemyOpName(op), r.t);
        return OPR_REFUSED;
    }
}

// v1.5 (unified tab spec 5.4): what the base decision trees say the engine does next from the LIVE flags after an op (Action
// log line "flags 694/695/697 predict: ..."; the watch then logs the observed mode at +1 / +10 ticks). Caller holds an SEH frame.
static void PredictLive(const GPEnemyRef& r, char* buf, size_t cap) {
    RS s;
    buf[0] = 0;
    if (Resolve(r, true, true, &s)) return;
    const DWORD xf = MotorTask(s.h, kIdxXfTask);
    PredictCore(s.cr, s.mode, false, *(const BYTE*)(s.h + 0x694), *(const BYTE*)(s.h + 0x695), *(const BYTE*)(s.h + 0x697),
                xf ? (int)*(const BYTE*)(xf + 5) : -1, buf, cap, NULL);
}
static void PredictLiveSEH(const GPEnemyRef& r, char* buf, size_t cap) {
    __try {
        PredictLive(r, buf, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        buf[0] = 0;
    }
}
static void WatchAfterOp(const GPEnemyRef& r, int op) { // Action log: before -> after diff + 60-tick watch (gpig_objact.cpp)
    char pred[160], what[200];
    pred[0] = 0;
    if (op == EOP_WEAPONISE || op == EOP_INSTANT_WEAPONISE || op == EOP_HOLD || op == EOP_SETMODE) PredictLiveSEH(r, pred, sizeof(pred));
    char mb[48] = "";
    {
        RS s;
        __try {
            if (!Resolve(r, true, true, &s)) GPEnemyModeName(Rd(s.ctrl), s.mode, mb, sizeof(mb));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            mb[0] = 0;
        }
    }
    // v9.5: "ran", not "ok", and the flag-tree prediction only where the op changes the flags / the mode. Stun / Unstun / Force
    // stun bring their own words (g_opWhat: what the current mode's code does with the stun task); Kill, Ally and the field
    // pokes make no AI-mode claim.
    switch (op) {
    case EOP_WEAPONISE: case EOP_INSTANT_WEAPONISE: case EOP_HOLD: case EOP_SETMODE:
        _snprintf_s(what, sizeof(what), _TRUNCATE, "%s ran; now %s; flags 694/695/697 predict: %s", GPEnemyOpName(op), mb[0] ? mb : "?", pred[0] ? pred : "-");
        break;
    case EOP_KILL:
        _snprintf_s(what, sizeof(what), _TRUNCATE, "Kill ran: Death task created; the Death motor function takes over (stored state becomes 2); now %s", mb[0] ? mb : "?");
        break;
    default:
        _snprintf_s(what, sizeof(what), _TRUNCATE, "%s ran; now %s", GPEnemyOpName(op), mb[0] ? mb : "?");
    }
    if (g_opWhat[0]) { strcpy_s(what, sizeof(what), g_opWhat); g_opWhat[0] = 0; }
    GPObjWatchStart(r.t, r.tVt, r.sub, r.idx, what);
}

void GPEnemyRunOp(const GPEnemyRef& r, int op, int ia, float fa) {
    if (GetCurrentThreadId() != g_mainTid || GameFlowId() != 3) { GPLogNow("enemy %s refused: not in the TICK drain", GPEnemyOpName(op)); return; }
    // ---- v9.5 vision begin ----
    if (op == EOP_VISION) { GPVisionRunOp(r, ia, fa); return; } // gpig_vision.cpp: own re-derivation, own SEH, Action log line
    // ---- v9.5 vision end ----
    if (g_dj.active && (op == EOP_DORMANT || (g_dj.ref.t == r.t && (op == EOP_WEAPONISE || op == EOP_ALLY || op == EOP_KILL ||
                                                                     op == EOP_SETMODE || op == EOP_INSTANT_WEAPONISE ||
                                                                     op == EOP_BERSERK_VARIANT || op == EOP_DEVICE_POWER ||
                                                                     op == EOP_FORCE_STUN)))) {
        GPLogNow("enemy: MakeDormant job on #%u (%s) %s by %s", (unsigned)g_dj.ref.idx, DormPhaseName(g_dj.phase),
                 op == EOP_DORMANT ? "replaced" : "cancelled", GPEnemyOpName(op));
        DormEnd("%s by %s in phase %s", op == EOP_DORMANT ? "replaced" : "cancelled", GPEnemyOpName(op), DormPhaseName(g_dj.phase));
    }
    g_opWhat[0] = 0;
    if (op == EOP_DORMANT) {
        memset(&g_dj, 0, sizeof(g_dj));
        g_dj.ref = r; g_dj.flags = ia; g_dj.active = true; g_dj.tStart = GetTickCount();
        GPObjWatchBefore(r.t, r.tVt, r.sub, r.idx);
        DormSetPhase(DJ_GROUPB);
        const int dr = DormStepSEH(true);
        // v9.5 F12: the outcome and the Action log say what the first step did: running / finished in this tick / refused
        char what[200];
        if (g_dj.active) {
            g_dj.skipTick = true; // GPEnemyTick runs right after the drain: next step in the next tick
            _snprintf_s(what, sizeof(what), _TRUNCATE, "MakeDormant job started: %s (replay of the go-home chain; see the job line)", DormPhaseName(g_dj.phase));
            GPRpcJobState(true);
            GPObjWatchStart(r.t, r.tVt, r.sub, r.idx, what);
        } else if (dr == OPR_DONE) {
            _snprintf_s(what, sizeof(what), _TRUNCATE, "MakeDormant %s (finished in the op's own tick: no job to follow)", g_djResult);
            GPRpcJobState(false);
            GPObjWatchStart(r.t, r.tVt, r.sub, r.idx, what);
        } else {
            GPObjLogLine("MakeDormant #%u refused: %s", (unsigned)r.idx, g_djResult); // the reason is also in the log (DormStep)
            GPRpcJobState(false);
        }
        return;
    }
    GPObjWatchBefore(r.t, r.tVt, r.sub, r.idx); // v1.5: the Action log shows the state parts before -> after
    if (RunOpSEH(r, op, ia, fa) == OPR_DONE) WatchAfterOp(r, op);
    g_opWhat[0] = 0;
}

// v1.5 [Target] TraceModes (Settings / the Target tab's Advanced checkbox): the continuous trace follows the LOCKED enemy,
// also with the menu closed. GPDrainFrame (Present), main thread.
void GPEnemyFrame() {
    if (GetCurrentThreadId() != g_mainTid) return;
    GPLock L;
    if (ProxyCfg()->traceModes && GPFeatureOk(GF_ENEMY_PANEL) && GPLockGet(&L) && L.mo) {
        GPEnemyRef r;
        memset(&r, 0, sizeof(r));
        r.t = L.t; r.tVt = L.tVt; r.sub = L.sub; r.idx = L.idx;
        GPEnemySetTrace(&r);
    } else if (g_trCont.active) {
        GPEnemySetTrace(NULL);
    }
}

void GPEnemyTick() {
    if (GetCurrentThreadId() != g_mainTid) return;
    if (g_dj.active) {
        if (g_dj.skipTick) g_dj.skipTick = false;
        else DormStepSEH(false);
    }
    StunWatchStepSEH(); // v1.4 stun fix: orphan-task expiry + GPigMAN blind share
    ObsStepSEH();       // v9.5 F13: the stun / unstun verdicts
    TraceStep(&g_trOp, "op");
    TraceStep(&g_trCont, "cont");
}
