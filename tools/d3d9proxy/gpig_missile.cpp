// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Missiles on foot: Darwin fires the RDV's homing missiles without the RDV, on a key of his own ([Player] MissileKey:
// hold = lock on, release = fire; the game never sees that key), from the Player tab's status block, and through the MCP
// methods missiles.hold / missiles.state. The game's own fire button and weapons are not touched.
// Engine model (Steam GForce.exe PE ts 0x4A27C5EF; every address below comes from the memdump, and every site the code
// depends on is an entry of kSigs, kSigsMD or kSigsSnd):
//   * Launcher L = XItemHandler_WeaponMultiMissile (vt 0x7165E4), the first gadget of type 0x50000016 in Darwin's gadget
//     system gs = [h+0x514] (vt 0x7139FC, gs+4 = his item, count gs+0x14, array gs+0x18; gadget: owner item +0x5FC,
//     gs +0x600, type +0x604, joint +0x620 = head 0x0E000009, mode [[g+0x640]+8], previous mode +0x644, item [g+4]).
//     Every Darwin carries it (gadget builder); its item has no visible mesh.
//   * L fires by itself: its Active update (vt+0x130 0x59EE70, mode 0x61000002) enters Fire 0x6100002F when +0x658 == 2
//     and CanFire 0x59F310 passes (ammo mirror +0x67C: -1 skips the ammo test, else it needs >= 1; cooldown +0x698 >=
//     +0x684). The Fire enter 0x5A3920 needs L's item, fires +0x720 missiles (0x5A3F68) homing on the handles of the list
//     +0x748 (count +0x754), one inventory item 0x40130008 each, and resets the cooldown +0x698 = 0 (0x59EF30). A wall
//     between L's item and its muzzle sends it back to Active without a shot; +0x658 stays 2 and the next Active update
//     tries again. The Fire update 0x5A3D40 writes +0x658 = 0; the Fire exit clears the list (vt+0x148 0x5A4840). The item
//     update 0x59EA80 adds dt to the cooldown and copies the inventory count into +0x67C, so +0x67C is -1 until L has had
//     an item for one update.
//   * The RDV paint (RDV controller mode, 0x5BD450) only feeds L; this file replicates that feeding in the TICK (header
//     "Feeding" below the signatures): picker 0x4DE590 on Darwin's combat motor function (CombatFnOf) along the aim ray
//     [0x9905CC]+0x2774 (origin) / +0x2780 (unit direction) times 30.0 ([0x6F2A28]), radius 0.4 ([0x6F2DD8]), refine 1,
//     lock test 0 (0x4DE78E: the candidate is taken without 0x4DE1F0); lock upkeep: a lock goes when its handle stops
//     resolving (0x472A00) or the direction from Darwin to it leaves the aim by more than acos 0.8 ([0x6F3B78], 0x5BD7B5);
//     at most [0x908970] locks and no more than the ammo; a dead enemy (0x403480 IsA XItemHandler_Enemy 0x70BF80, then
//     0x53EA30 on handler+0x5A0) is not added; beep 0x455370(0x911CC0; 0x2D701CD5, h, 1) per new lock; AimAt
//     0x59EC80(L; item, 1.0) per lock, +0x720 = lock count, +0x658 = 1 while held / 2 on the release, launch speed
//     0x5A24F0(L; 0, [[0x912784]+0xBC0]). The paint itself has no grounded / camera-mode gate (0x5BC300: no Death task).
//   * The TICK runs before UpdateGame (Hook_Tick 0x458A3A), so L's Active update sees a written 2 in the same frame.
//   * Helmet: the "one gadget per joint" rule lives only in SetCurrent 0x593350 (the RDV paint selects L through 0x593640).
//     This file switches L on with its own Activate (vt+0xEC 0x590470 = SetMode Show 0x61000048: the Show enter 0x590690
//     creates its item at scale 0.1, the Show update grows it and enters Active after about 0.18 s) and off with its own
//     Deactivate (vt+0xF0 0x590490 = Hide 0x61000049), never SetCurrent: the GadgetGoggle on the same head joint (helmet,
//     vt 0x71337C) stays on, and with it the Saberlizer overlay and the Shift sprint (both test the active Goggle).
//   * Combat code takes "the weapon" as the first active XItemHandler_Weapon in array order (0x40CBD0(gs, -1)), and GPig
//     motor code writes +0x658 of the first active gadget (0x5934A0(gs, -1)). L is a Weapon behind the hand gadgets, so the
//     equip needs an active gadget and an active Weapon before L, and while L is on the weapon guard switches it off as
//     soon as either lookup would answer L.
//   * Ownership: an L found Inactive or Hidden at the equip belongs to this file, which switches it off kLinger seconds
//     after the last use; an L found Show / Active (left on by an RDV) is left as found.
//   * The game's RDV paint owns L while Darwin has an RDV task: the session is dropped without writes. Drive RDV refuses to
//     attach while this file paints or fires (GPPlayerRdvGate -> GPMissileBlockWhy).
//   * Never written: +0x620 (joint), the Goggle, h+0x26E0 (selected weapon), the controller mode, the game pad object.
//   * Deflects (engine): an enemy that refuses a missile hit does not remove the missile, it deflects it (projectile
//     vt+0xF8 0x59A790): the velocity is mirrored, the owner item+0x150 is cleared (item+0x10 |= 0x200), and the homing
//     target +0x674 and state +0x644 stay, so the missile turns back (up to 90 degrees per update) and hits again with
//     damage flags 0 (the flag function 0x4A7360 gives type 0x2C its bits 0x20000000 | 0x10000 only when the owner is the
//     player). Two paths: on contact the Iron (handler vt+0x6C 0x56D430, off its facing: its front) and the Coffee Maker
//     (0x557CD0, off the contact normal); in OnDamage 0x5B2480 every enemy controller (ctrl+0xA2 = 1) when the hit is
//     refused: AcceptDamage false (base 0x5B1A90: carried, a linked shield up, not transformed), or neither a direct pass
//     (mask stunned ? B8 : B0 == 0 ? B4 : none, then ApplyDamage ctrl vt+0x4C true) nor B0 (the stun path) has the flags.
//     ApplyDamage refuses on the Egg Fan outside its modes 4C / 5A / B2 and on the Water Cooler off its zones with bit 0.
//     VerdictOfH replicates those tests: each lock carries a label such as "deflects from the front" or "deflects unless
//     stunned".
//   * Deflect guard (GuardOne): for kGuardWindow seconds after a volley the TICK walks the item list of XItemEnv 0x912AA8
//     as UpdateGame's walk 0x46FD70 does (node = [[env+0xA4]], item = node - 4, next node = [item+8], items with +0x10 &
//     0x10 skipped) for Darwin's homing missiles (handler vt 0x7144C4, [h+4] = item, type +0x5FC 0x5200002C, owner =
//     Darwin's item or target = a handle of a volley). An owner gone to 0 marks a deflect. After the tuned number of
//     bounces (velocity [item+0x148]+0xAC reversed between two ticks) or seconds of the missile's own age it gets the
//     missile's own target drop (+0x674 = 0, +0x644 = 0, as its update writes at 0x59B194): it flies straight and its
//     physics Impact explodes it on scenery. Later its age +0x688 = its lifetime +0x638: its update calls vt+0x10C
//     0x597BD0 (deferred delete).
//   * Sounds: the lock beep 0x2D701CD5, the fire sound L+0x680 = 0x2D70029F, the explosion 0x2D7001BD (animscripts
//     0x04001C29 / 0x04001C2A of file 0x01060033, sound command at script+0x44) and the missile's model sound 0x2D701CD4
//     (script 0x04001BF2, command at +0xC4) exist only in the RDV level banks 0x2D500064 / 0x2D500065, and an id in no
//     loaded bank plays nothing. All level banks share one memory slot, so no bank is loaded here. [Player] MissileSounds:
//     graft (default): gpig_sndgraft.cpp adds those four sfx to the resident speech bank's header (GPSndGraftFrame from
//     GPMissileFrame), so the game's ids play on every map, and this file keeps every id at the game's value while the
//     graft is installed; standin: SoundSEH reads the bank manager's list ([0x98FDD0]+0x10: next node+0, state +8, bank
//     +0x18) and on maps without those banks writes ids of the same role that every level bank holds into L+0x680 and into
//     the resident sound commands (id at command+0x20); graft mode uses the stand-ins while the graft is not installed;
//     off: the game's ids everywhere. With an RDV bank present the game's ids are written back.
// Threads: the UI, the Present hook and the TICK all run on the game's main thread. Every write and engine call of this
// file runs in the TICK (flow 3) through GPMissileTick (GPPlayerTick, after GPRdvTick); GPMissileFrame (Present) drops
// state on a level change and runs the speech-bank graft (GPSndGraftFrame, every flow; gpig_sndgraft.cpp owns its
// header swap and its engine calls); the HUD (GPMissileDraw) draws the TICK's snapshot. Game reads sit in SEH-only functions. Engine calls
// run only after every kSigs entry matched (checked once; fail closed); the lock verdict and the deflect guard also need
// every kSigsMD entry, the sounds every kSigsSnd entry.
#include "gpig_internal.h"
#include "gpig_rpc.h" // GPRpcActionsOn: the kill switch of the assistant's hold
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>

// ============================================================================================
// Engine addresses
// ============================================================================================
static const DWORD kPlayer = 0x00912AA4, kDarwin = 0x009128DC, kMooch = 0x009128E8, kMapHash = 0x008FC8C4;
static const DWORD kInv = 0x00915458, kInvDefs = 0x009144FC, kInvDefCount = 0x00914500;
static const DWORD kIdxRdvTask = 0x0091568C, kIdxDeathTask = 0x00915634;
static const DWORD kCtrlMask = 0x00912450, kLockCount = 0x00912454, kPadObj = 0x009905CC, kGameWnd = 0x00912784;
static const DWORD kMaxLocksVar = 0x00908970, kSoundMgr = 0x00911CC0;
static const DWORD kTimeScale = 0x0090C2B0, kFrameDt = 0x0090C29C; // T * dt = seconds per tick
static const DWORD kRayLenD = 0x006F2A28, kPickRF = 0x006F2DD8, kConeD = 0x006F3B78; // double 30.0, float 0.4, double 0.8
static const DWORD VT_GPIG_H = 0x0070C31C, VT_CTRL_GPIG = 0x0070C4A4, VT_GS = 0x007139FC, VT_MM = 0x007165E4, VT_GOGGLE = 0x0071337C;
static const DWORD CI_ENEMY_H = 0x0070BF80; // XItemHandler_Enemy class info (paint add 0x5BD945)
static const DWORD kGadLauncher = 0x50000016, kGadGoggle = 0x7E100000, kAmmoMissile = 0x40130008;
static const DWORD kGadOff = 0x61000000, kGadShow = 0x61000048, kGadHide = 0x61000049, kGadOn = 0x61000002, kGadFire = 0x6100002F;
static const DWORD kModeDefault = 0x6100003B;
static const DWORD kBeepId = 0x2D701CD5;
static const DWORD kFnActivate = 0x00590470, kFnDeactivate = 0x00590490, kFnClearTargets = 0x005A4840; // vt+0xEC / +0xF0 / +0x148
// Session timing (seconds of game time, T * dt): a release waits this long for the shot; the launcher this file switched on
// goes off this long after the last use.
static const float kFireWait = 0.6f, kLinger = 3.0f;
static const int kMaxLocks = 8;        // array size; the engine's own maximum [0x908970] is 4
static const int kAmmoGive = 50, kAmmoMax = 100; // "+50 missile ammo": the same grant as Drive RDV
static const DWORD kMcpHoldMs = 5000;  // missiles.hold on:true holds the key this long after its last call
static const DWORD kFireShowMs = 300;  // HUD "FIRE" after a shot
// Deflects: missile handler / physics, damage flags of a player-owned missile (0x4A74C1 -> 0x4A750B), item env, enemy
// controller tests (OnDamage 0x5B2480 and its wrappers, base AcceptDamage, contact deflectors), task slot indices.
static const DWORD VT_MSL = 0x007144C4, VT_MSL_PHYS = 0x0071444C, kMslType = 0x5200002C, kMslFlags = 0x20010000;
static const DWORD kEnv = 0x00912AA8;
static const DWORD kFnOnDamage = 0x005B2480, kFnOdWrapFan = 0x00561600, kFnOdWrapB = 0x005635B0, kFnOdWrapC = 0x00578BD0;
static const DWORD kFnAcceptBase = 0x005B1A90, kFnIronContact = 0x0056D430, kFnCoffeeContact = 0x00557CD0;
// ApplyDamage (ctrl vt+0x4C): the base and three overrides that return 1 on every path, the Iron, the Egg Fan (mode ids:
// active 4C, chase 5A, take-off B1, flight B2) and the Water Cooler.
static const DWORD kFnApplyBase = 0x005B0E10, kFnApplyShred = 0x00571FB0, kFnApplyToast = 0x0057F3C0, kFnApplyDish = 0x00574C90;
static const DWORD kFnApplyIron = 0x0056CEB0, kFnApplyEgg = 0x0055D0E0, kFnApplyWc = 0x0058A660;
static const DWORD kEggActive = 0x6100004C, kEggChase = 0x6100005A, kEggTakeOff = 0x610000B1, kEggFlight = 0x610000B2;
static const DWORD CI_SHIELD_H = 0x00713050, CI_STUNNED_FN = 0x006FEBDC, kShieldHalf = 0x006F2754; // float 0.5
static const DWORD kIdxCarried = 0x009156C8, kIdxTransform = 0x00915648, kIdxStunTask = 0x00915630, kIdxHitTask = 0x0091561C;
static const float kGuardWindow = 16.0f; // the guard walks the item list this long (game seconds) after a volley
static const int kMslMax = 32, kVolleyMax = 16, kEnvNodeCap = 8192;
// Sounds: bank manager, RDV level banks, file info cache, the effects file and its three scripts, the game's ids.
static const DWORD kBankMgr = 0x0098FDD0, kRdvBank1 = 0x2D500064, kRdvBank2 = 0x2D500065;
static const DWORD kInfoCnt = 0x0090C474, kInfoArr = 0x0090C478, kGeoMagic = 0x47454F4D;
static const DWORD kFxFile = 0x01060033, kScrBoom1 = 0x04001C29, kScrBoom2 = 0x04001C2A, kScrModel = 0x04001BF2;
static const DWORD kCmdBoom = 0x44, kCmdModel = 0xC4; // sound command offset inside those scripts (id at command+0x20)
static const DWORD kSndFireStock = 0x2D70029F, kSndBoomStock = 0x2D7001BD, kSndModelStock = 0x2D701CD4;
static const int kSndStable = 30, kSndPoll = 120; // ticks: a bank answer counts after this many equal reads; script re-check period

// Tuning of the lock verdict, the deflect guard and the missile sounds: [Player] keys of gforce_fix.ini, read on first use
// (TuneLoad, main thread; a missing or out-of-range key takes its kDefMissile* default from gpig_internal.h) and changed
// live by the Settings rows (GPMissileTuneSet). TuneGet hands out the values in effect.
struct MTune {
    bool lockImmune;           // lock enemies whose verdict is "immune: deflects" (false: those picks are refused)
    int deflBounces;           // a deflected missile keeps homing for this many bounces (0 / 1: released at the first deflect)
    float deflHoming;          // ... or at most this many seconds of its own age after the first deflect
    float deflLife;            // it is expired this many seconds of its own age after the first deflect
    int soundMode;             // GPMSND_OFF / GPMSND_STANDIN / GPMSND_GRAFT ([Player] MissileSounds)
    DWORD sndLock, sndFire, sndBoom, sndFlight; // stand-in ids: lock 0 = no beep; fire / boom / flight 0 = the game's id kept
};
static bool SndIdOk(DWORD id) { return (id & 0xFFF00000) == 0x2D700000; } // class nibble 7 (sfx), project 0x2D
static MTune g_mt;
static bool g_mtLoaded = false;
// Stand-in ids (defaults): the scan visor's new-target cue (0x4A0FAD), Mooch's weapon fire sound (0x540B80), the Shot
// Bolter bolt's impact effects; no flight sound.
static void TuneDefaults(MTune* t) {
    t->lockImmune = kDefMissileLockImmune != 0;
    t->deflBounces = kDefMissileDeflectBounces;
    t->deflHoming = kDefMissileDeflectHoming;
    t->deflLife = kDefMissileDeflectLife;
    t->soundMode = kDefMissileSounds;
    t->sndLock = kDefMissileSoundLock;
    t->sndFire = kDefMissileSoundFire;
    t->sndBoom = kDefMissileSoundBoom;
    t->sndFlight = kDefMissileSoundFlight;
}
// "graft" / "standin" / "off" (also 2 / 1 / 0). -1 = not understood.
static int SoundModeParse(const wchar_t* s) {
    if (!_wcsicmp(s, L"graft") || !wcscmp(s, L"2")) return GPMSND_GRAFT;
    if (!_wcsicmp(s, L"standin") || !_wcsicmp(s, L"stand-in") || !_wcsicmp(s, L"standins") || !wcscmp(s, L"1")) return GPMSND_STANDIN;
    if (!_wcsicmp(s, L"off") || !wcscmp(s, L"0")) return GPMSND_OFF;
    return -1;
}
static void TuneLoad() {
    g_mtLoaded = true;
    TuneDefaults(&g_mt);
    const wchar_t* ini = ProxyIniPath();
    if (!ini || !ini[0]) return;
    wchar_t v[64];
    GetPrivateProfileStringW(L"Player", L"MissileLockImmune", L"", v, 64, ini);
    if (v[0]) g_mt.lockImmune = _wtoi(v) != 0;
    GetPrivateProfileStringW(L"Player", L"MissileDeflectBounces", L"", v, 64, ini);
    if (v[0]) {
        const int n = _wtoi(v);
        if (n >= 0 && n <= 20) g_mt.deflBounces = n;
        else GPLog("missile: [Player] MissileDeflectBounces=%S outside 0 .. 20: default %d", v, kDefMissileDeflectBounces);
    }
    GetPrivateProfileStringW(L"Player", L"MissileDeflectHoming", L"", v, 64, ini);
    if (v[0]) {
        const float f = (float)_wtof(v);
        if (f >= 0.1f && f <= 10.0f) g_mt.deflHoming = f;
        else GPLog("missile: [Player] MissileDeflectHoming=%S outside 0.1 .. 10: default", v);
    }
    GetPrivateProfileStringW(L"Player", L"MissileDeflectLife", L"", v, 64, ini);
    if (v[0]) {
        const float f = (float)_wtof(v);
        if (f >= 0.2f && f <= 15.0f) g_mt.deflLife = f;
        else GPLog("missile: [Player] MissileDeflectLife=%S outside 0.2 .. 15: default", v);
    }
    GetPrivateProfileStringW(L"Player", L"MissileSounds", L"", v, 64, ini);
    if (v[0]) {
        const int m = SoundModeParse(v);
        if (m >= 0) g_mt.soundMode = m;
        else GPLog("missile: [Player] MissileSounds=%S not understood (graft / standin / off): default", v);
    }
    static const wchar_t* const kKeys[4] = {L"MissileSoundLock", L"MissileSoundFire", L"MissileSoundBoom", L"MissileSoundFlight"};
    DWORD* const dst[4] = {&g_mt.sndLock, &g_mt.sndFire, &g_mt.sndBoom, &g_mt.sndFlight};
    for (int k = 0; k < 4; k++) {
        GetPrivateProfileStringW(L"Player", kKeys[k], L"", v, 64, ini);
        if (!v[0]) continue;
        const DWORD id = (DWORD)wcstoul(v, NULL, 0);
        if (!id || SndIdOk(id)) *dst[k] = id;
        else GPLog("missile: [Player] %S=%S is not an sfx id (0x2D7xxxxx): default", kKeys[k], v);
    }
    GPLog("missile: tuning: lock immune %d, deflect %d bounces / %.2f s / %.2f s, sounds %s, stand-ins 0x%08X 0x%08X 0x%08X 0x%08X",
          g_mt.lockImmune ? 1 : 0, g_mt.deflBounces, g_mt.deflHoming, g_mt.deflLife,
          g_mt.soundMode == GPMSND_GRAFT ? "graft" : g_mt.soundMode == GPMSND_STANDIN ? "standin" : "off", g_mt.sndLock, g_mt.sndFire,
          g_mt.sndBoom, g_mt.sndFlight);
}
static void TuneGet(MTune* t) { // main thread
    if (!g_mtLoaded) TuneLoad();
    *t = g_mt;
    if (t->deflBounces < 0) t->deflBounces = 0;
    if (t->deflBounces > 20) t->deflBounces = 20;
    if (!(t->deflHoming >= 0.1f)) t->deflHoming = 0.1f;
    if (t->deflHoming > 10.0f) t->deflHoming = 10.0f;
    if (!(t->deflLife >= t->deflHoming + 0.1f)) t->deflLife = t->deflHoming + 0.1f;
    if (t->deflLife > 15.0f) t->deflLife = 15.0f;
    if (t->soundMode < GPMSND_OFF || t->soundMode > GPMSND_GRAFT) t->soundMode = kDefMissileSounds;
}

struct V4 { float x, y, z, w; };
// Engine functions: thiscall through __fastcall with a dummy EDX (callee pops the stack arguments).
typedef void(__fastcall* GVoid_t)(void* g, void* edx);                                   // vt+0xEC / +0xF0 / +0x148, plain ret
typedef void(__fastcall* AimAt_t)(void* L, void* edx, DWORD item, float f);              // 0x59EC80 ret 8
typedef void(__fastcall* SetSpeed_t)(void* L, void* edx, DWORD a, float s);              // 0x5A24F0 ret 8
typedef DWORD(__fastcall* CombatFind_t)(void* motor, void* edx);                         // 0x5B8400 plain ret
typedef DWORD(__fastcall* Pick_t)(void* comb, void* edx, V4 org, V4 dir, float r, float* hitOut, DWORD refine, DWORD test); // 0x4DE590 ret 0x30
typedef DWORD(__cdecl* HandleItem_t)(DWORD handle);                                      // 0x472A00
typedef DWORD(__fastcall* IsA_t)(void* item, void* edx, DWORD classInfo);                // 0x403480 ret 4 -> handler / 0
typedef bool(__fastcall* IsDead_t)(void* hp, void* edx, DWORD* outSlot);                 // 0x53EA30 ret 4 -> al
typedef void(__fastcall* Beep_t)(void* snd, void* edx, DWORD id, DWORD src, DWORD one);  // 0x455370 ret 0xC
typedef DWORD(__fastcall* FirstWeapon_t)(void* gs, void* edx, DWORD joint);              // 0x40CBD0 ret 4
typedef int(__fastcall* AddItem_t)(void* inv, void* edx, DWORD hash, int count, int max, int absCount, int absMax); // 0x49D430 ret 0x14
static const AimAt_t GameAimAt = (AimAt_t)0x0059EC80;
static const SetSpeed_t GameSetSpeed = (SetSpeed_t)0x005A24F0;
static const CombatFind_t GameCombatFind = (CombatFind_t)0x005B8400;
static const Pick_t GamePick = (Pick_t)0x004DE590;
static const HandleItem_t GameHandleItem = (HandleItem_t)0x00472A00;
static const IsA_t GameIsA = (IsA_t)0x00403480;
static const IsDead_t GameIsDead = (IsDead_t)0x0053EA30;
static const Beep_t GameBeep = (Beep_t)0x00455370;
static const FirstWeapon_t GameFirstWeapon = (FirstWeapon_t)0x0040CBD0;
static const AddItem_t GameAddItem = (AddItem_t)0x0049D430;

static float F(DWORD a) { return *(const volatile float*)a; }
static double D(DWORD a) { return *(const volatile double*)a; }
static void WD(DWORD a, DWORD v) { *(volatile DWORD*)a = v; }
static bool Fin(float v) { return v == v && v < 3.0e38f && v > -3.0e38f; }

// ============================================================================================
// Signatures (each code entry unique in .text; data entries = constants / vtable slots / globals)
// ============================================================================================
struct MsSig { const char* name; DWORD addr; const char* bytes; };
static const MsSig kSigs[] = {
    {"MS_FindType", 0x00593310UL, "8B 51 14 53 56 33 C0 85 D2 57 7E 1D 8B 71 18 8B 7C 24 10 8B CE 8B 19 39"}, // find by type +0x604 (array walk, no writes)
    {"MS_Activate", 0x00590470UL, "8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 48 00 00 61 FF D2 C3"}, // Activate = SetMode(0x61000048, 0)
    {"MS_Deactivate", 0x00590490UL, "8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 49 00 00 61 FF D2 C3"}, // Deactivate = SetMode(0x61000049, 0)
    {"MS_ShowEnter", 0x00590690UL, "56 8B F1 83 7E 04 00 75 3B E8 12 FE FF FF 8B 46 04 F3 0F 10 05 E8 26 6F"}, // Show enter: item at scale 0.1 when [g+4] == 0
    {"MS_HideExit", 0x00590FF0UL, "81 7C 24 04 48 00 00 61 56 8B F1 74 23 8B 4E 04"}, // Hide exit: item kept only for a Show next
    {"MS_ActiveUpd", 0x0059EE70UL, "56 8B F1 8B 06 8B 90 38 01 00 00 FF D2 84 C0 74 73 80 BE 75 06 00 00 00 75 75 8B 06 8B 90 5C 01 00 00 8B CE FF D2 84 C0 75 65 38 86 74 06 00 00 74 23 83 BE 58 06 00 00 02 75 49 8B 86 24 06 00"}, // Active update: +0x658 == 2 -> Fire
    {"MS_CanFire", 0x0059F310UL, "8B 81 7C 06 00 00 83 F8 FF 74 2E F3 0F 10 89 8C 06 00 00 F2 0F 10 15 58"}, // CanFire: ammo mirror +0x67C, cooldown
    {"MS_FireCall", 0x0059EF30UL, "56 8B F1 8B 06 8B 90 84 01 00 00 FF D2 8B 86 80 06 00 00 85 C0 0F 57 C0 F3 0F 11 86 98 06 00 00"}, // Fire: vt+0x184 then cooldown +0x698 = 0
    {"MS_FireEnter", 0x005A3920UL, "6A FF 68 0B 5C 6E 00 64 A1 00 00 00 00 50 81 EC 70 01 00 00 53 56 57 A1 0C 03 91 00 33 C4 50 8D 84 24 80 01 00 00 64 A3 00 00 00 00 8B F1 8B 06 8B 7E 04 8B 90 40 01 00 00 68 B8 00 00 10 8D 4C"}, // Fire enter: [L+4] item, muzzle
    {"MS_FireUpd", 0x005A3D40UL, "33 C0 39 81 58 06 00 00 75 0E 38 81 1C 07 00 00 74 06 89 81 18 07 00 00 39 81 18 07 00 00 89 81 58 06 00 00 75 18 8B 91 24 06 00 00 81 C1 24 06"}, // Fire update: +0x658 = 0, burst
    {"MS_FireCount", 0x005A3F68UL, "DF 7C 24 18 8B 7C 24 18 03 BE 20 07 00 00"}, // missiles per volley += +0x720
    {"MS_AimAt", 0x0059EC80UL, "83 EC 20 56 8B 74 24 28 85 F6 57 8B F9 0F 84 EC 00 00 00 8B 8E 44 01 00 00 85 C9 0F 84 DE 00 00 00 8B 01 8B 80 BC 00 00"}, // AimAt(L; item, f) ret 8
    {"MS_SetTargetTail", 0x005A4803UL, "80 BE 2C 07 00 00 00 57 75 05 E8 8E FE FF FF 8B 7C 24 2C 85 FF 76 1A 8D 44 24 2C 50 8D 8E 48 07 00 00 E8 E6"}, // SetTarget: unique append to +0x748
    {"MS_ClearTargets", 0x005A4840UL, "56 8B F1 E8 58 FE FF FF 0F 57 C0 F3 0F 11 86 B4"}, // ClearTargets (vt+0x148), plain ret
    {"MS_SetSpeed", 0x005A24F0UL, "8B 44 24 04 85 C0 89 81 F0 06 00 00 75 0E F3 0F 10 44 24 08 F3 0F 11 81 EC 06 00 00 C2 08"}, // launch speed (L; a, s) ret 8
    {"MS_CombatFind", 0x005B8400UL, "56 57 8B F9 33 F6 39 77 10 7E 20 EB 03 8D 49 00 8B 47 14 8B 0C B0 8B 11 8B 02 FF D0 3D 5C FC 6F 00 74 0D 83 C6 01 3B 77"}, // GPigCombat motor function (h+0x4C0)
    {"MS_Pick", 0x004DE590UL, "6A FF 68 5B 98 6D 00 64 A1 00 00 00 00 50 81 EC 64 01 00 00 53 55 56 57"}, // picker (comb; org, dir, r, out, refine, test) ret 0x30
    {"MS_PickNoTest", 0x004DE78AUL, "85 ED 74 1C 84 DB 0F 84 4C 01 00 00 8B 4C 24 14"}, // test = 0 skips the lock test 0x4DE1F0
    {"MS_PickRet", 0x004DE8F6UL, "8B C5 8B 8C 24 78 01 00 00 64 89 0D 00 00 00 00 59 5F 5E 5D 5B 81 C4 70 01 00 00 C2"}, // picker epilogue ret 0x30
    {"MS_HandleItem", 0x00472A00UL, "8B 44 24 04 50 E8 F6 E3 FF FF 83 C4 04 83 F8 FF 74 13 3B 05 10 CB 8F 00 73 0B 8B 0D 14 CB 8F 00 8B 44 C1 04 C3 33 C0 C3"}, // handle -> item (cdecl)
    {"MS_IsA", 0x00403480UL, "56 8B F1 8B 8E 44 01 00 00 85 C9 74 14 8B 01 8B 10 FF D2 8B 4C 24 08 3B C1 74 0C 8B 00 85 C0 75"}, // item handler IsA class (item; ci) ret 4
    {"MS_IsDead", 0x0053EA30UL, "0F 57 C0 33 C0 83 C1 04 EB 06 8D 9B 00 00 00 00 F3 0F 10 49 0C 0F 2F C8 76 05 0F 2F 01 73 10 83"}, // health dead test (hp; out) ret 4
    {"MS_Beep", 0x00455370UL, "83 EC 34 A1 0C 03 91 00 33 C4 89 44 24 30 56 57"}, // sound (0x911CC0; id, src, 1) ret 0xC
    {"MS_FirstWeapon", 0x0040CBD0UL, "53 56 57 8B F9 33 F6 39 77 14 7E 4C 8B 5C 24 10 83 FB FF 74 0E 8B 47 18 8B 0C B0 39 99 20 06 00 00 75 2D 8B 57 18 8B 0C B2 8B 01 8B 90 E8 00 00 00 FF D2 84 C0 74 19 8B 47 18 8B 0C B0 8B 11 8B 02 FF D0 3D E0 53 71 00"}, // first active Weapon (gs; joint) ret 4
    {"MS_AmmoSync", 0x0059EA80UL, "F3 0F 10 05 9C C2 90 00 56 8B F1 F3 0F 10 8E 98 06 00 00 8B 86 C8 06 00 00 85 C0"}, // item update: cooldown += dt, +0x67C = inventory
    {"MS_GadgetUpd", 0x00593470UL, "56 57 8B F9 33 F6 39 77 14 7E 1D EB 03 8D 49 00 8B 47 18 8B 0C B0 8B 11 8B 82 F4 00 00 00 FF D0"}, // gadget system update: every gadget's vt+0xF4
    {"MS_FirstActive", 0x005934A0UL, "53 56 57 8B F9 33 F6 39 77 14 7E 33 8B 5C 24 10 83 FB FF 74 0E 8B 47 18 8B 0C B0 39 99 20 06 00 00 75 14 8B 57 18 8B 0C B2 8B 01 8B 90 E8 00 00"}, // first active gadget (gs; joint) ret 4 (replicated in C)
    {"MS_PaintInput", 0x005BD82BUL, "83 3D 50 24 91 00 00 0F 85 B4 00 00 00 A1 84 27 91 00 85 C0 74 06 8B 80 74 06 00 00 6A 01 68 16 00 00 10 50 8B CB E8 AA B1 EC FF 84 C0 74 1A 83"}, // paint input: lock mask, action 0x10000016
    {"MS_PaintAdd", 0x005BD945UL, "68 80 BF 70 00 8B CF E8 2F 5B E4 FF 85 C0 74 11 6A 00 8D 88 A0 05 00 00 E8 CE 10 F8 FF 84 C0 75 56 8B 97 60"}, // paint add: enemy dead test, handle +0x160
    {"MS_PaintHead", 0x005BD459UL, "53 8B 1D CC 05 99 00 55 56 8B F1 8B 46 04 57 8B 78 18 8B AF 14 05 00 00 89 5C 24 28 89 7C 24 20 89 6C 24 2C E8 7E EE FF"}, // paint: pad [0x9905CC], h = [[mode+4]+0x18], gs [h+0x514]
    {"MS_PaintGate", 0x005BC300UL, "8B 49 04 8B 15 34 56 91 00 56 8B 71 18 8B 86 EC 04 00 00 83 3C 90 00 75 3C 6A 00 6A 01 E8 7E 3C FF FF 50 E8 48 74 F0 FF 83 C4 0C 85 C0 74 09 81 78 04 00 00 00 7D 74 1D 8B 86 EC 04 00 00 8B 0D 8C 56 91 00 8B 04 88 85 C0 74 0A 83 78 5C 05 74 04 B0 01 5E C3"}, // paint gate: no Death task, RDV task state
    {"MS_PaintRay", 0x005BD4CEUL, "8B CF E8 2B AF FF FF D9 05 D8 2D 6F 00 F3 0F 10 83 80 27 00 00 F3 0F 10 AB 84 27 00 00 F3 0F 10 B3 88 27 00 00 F3 0F 10 8B 74 27 00 00 F3 0F 10 93 78 27 00 00 F3 0F 10 9B 7C 27 00 00 0F 57 FF"}, // paint: CombatFind(h+0x4C0), r 0.4, pad+0x2780 dir, pad+0x2774 origin
    {"MS_PaintPick", 0x005BD50EUL, "6A 00 6A 01 8D 4E 38 51 0F 5A E0 F3 0F 11 44 24 40 F2 0F 10 05 28 2A 6F 00 F3 0F 11 6C 24 44 F3 0F 11 74 24 48 83 EC 14 8B D4 D9 5C 24 10 F2 0F"}, // paint: picker args (0, 1, out), dir * 30.0
    {"MS_PaintDrop", 0x005BD7B5UL, "F2 0F 10 0D 78 3B 6F 00 F2 0F 58 C2 66 0F 5A C0 F3 0F 5A C0 66 0F 2F C8 76 45"}, // paint: lock dropped when dot(dir, aim) < 0.8
    {"MS_PaintBeep", 0x005BD999UL, "8D 4C 24 28 51 8D 4E 20 E8 6A 6D FE FF 8B 54 24 20 6A 01 52 68 D5 1C 70 2D B9 C0 1C 91 00 E8 B4 79 E9 FF"}, // paint: append + beep 0x2D701CD5 (0x911CC0; id, h, 1)
    {"MS_PaintFeed", 0x005BD9C3UL, "8B 46 30 8B 0C B8 8D 04 B8 51 E8 2E 50 EB FF 83 C4 04 85 C0 74 0E D9 E8 51 D9 1C 24 8B CD 50 E8 99 12 FE FF 83 C7 01 3B 7E 2C 7C D4 8B 76 2C 8B 54 24 14 F3 0F 5A 4C 24 1C 89 B5 20 07 00 00 89 95 58 06 00 00 A1 84 27 91 00 F3 0F 10 80 C0 0B 00 00 0F 5A C0 51 F2 0F 58 C1 66 0F 5A C0 F3 0F 11 04 24 6A 00 8B CD"}, // paint: AimAt(L; item, 1.0) per lock, +0x720 = count, +0x658 = state, speed
    {"MS_DarwinCtrl", 0x005CC0D0UL, "A1 DC 28 91 00 85 C0 74 11 8B 80 44 01 00 00 85 C0 74 07 8B 80 10 05 00 00 C3 33 C0 C3"}, // Darwin's controller [h+0x510]
    {"MS_CtrlCreate", 0x005453AFUL, "83 BE 10 05 00 00 00 75 5A 6A 00 68 98 00 00 00 E8 E5 03 0C 00 8B F8 83 C4 08 89 7C 24 0C 85 FF C7 44 24 18 00 00 00 00 74 11 8B CF E8 20 CD FF FF C7 07 A4 C4 70 00 8B C7 EB 02 33 C0 89 86 10 05 00 00 89 70 18 8B 86 10 05 00"}, // controller vt 0x70C4A4, ctrl+0x18 = h
    {"MS_SmModeId", 0x004B6FC0UL, "8B 41 1C 85 C0 75 04 83 C8 FF C3 8B 40 08 C3"}, // mode id = [[x+0x1C]+8]
    {"MS_AddItem", 0x0049D430UL, "83 EC 1C 55 56 8B 74 24 28 56 8B E9 E8 DF FA FF FF 84 C0 0F 84 03 01 00"}, // AddItem (inv; hash, count, max, absCount, absMax) ret 0x14
    {"MS_AddItemTail", 0x0049D4D2UL, "80 7C 24 40 00 74 06 8B 4C 24 38 EB 07 8B 4E 10 03 4C 24 38 80 7C 24 3C 00 89 4E 10 74 04 8B C7 EB 05 8B 46 0C 03 C7 3B C1 0F 4F C1 8B F8 2B 7E 0C 89 46 0C 8B 74 24 30"}, // AddItem count / max writes
    {"MS_AddItemRet", 0x0049D54AUL, "5F 5B 5E 5D 83 C4 1C C2 14 00"}, // AddItem epilogue ret 0x14
    {"MS_InvFindItem", 0x0049D030UL, "53 8B 5C 24 08 56 57 33 FF 8D 71 14 8D 64 24 00 8B 56 FC 33 C0 85 D2 76 15 8B 0E"}, // inventory FindItem (replicated in C)
    {"MS_D_MmVtE8", 0x007166CCUL, "F0 EB 59 00 70 04 59 00 90 04 59 00"}, // MultiMissile vt 0x7165E4 +0xE8 / +0xEC / +0xF0
    {"MS_D_MmVt130", 0x00716714UL, "70 EE 59 00"}, // MultiMissile vt+0x130 Active update
    {"MS_D_MmVt144", 0x00716728UL, "90 47 5A 00 40 48 5A 00"}, // MultiMissile vt+0x144 SetTarget / +0x148 ClearTargets
    {"MS_D_MmVt160", 0x00716744UL, "20 39 5A 00 40 3D 5A 00 80 EF 59 00"}, // MultiMissile Fire enter / update / exit
    {"MS_D_MmVt184", 0x00716768UL, "F0 3E 5A 00"}, // MultiMissile vt+0x184 Fire
    {"MS_D_GsVt", 0x007139FCUL, "E0 35 59 00 80 36 59 00 70 34 59 00"}, // XGadgetSystem vt
    {"MS_D_GogVtE8", 0x00713464UL, "E0 03 59 00 70 04 59 00 90 04 59 00"}, // Goggle vt 0x71337C +0xE8 / +0xEC / +0xF0
    {"MS_D_MaxLocks", 0x00908970UL, "04 00 00 00"}, // max locks (read at runtime)
    {"MS_D_Cone", 0x006F3B78UL, "00 00 00 A0 99 99 E9 3F"}, // double 0.8
    {"MS_D_Ray", 0x006F2A28UL, "00 00 00 00 00 00 3E 40"}, // double 30.0
    {"MS_D_PickR", 0x006F2DD8UL, "CD CC CC 3E"}, // float 0.4
};
static const int kSigN = (int)(sizeof(kSigs) / sizeof(kSigs[0]));
static int g_sigState = 0; // 0 = not checked, 1 = every entry matches, -1 = refused (g_sigWhy)
static char g_sigWhy[96] = "";
// Lock verdict + deflect guard (all of them or neither)
static const MsSig kSigsMD[] = {
    {"MD_MslUpdLife", 0x0059ADEDUL, "F3 0F 10 86 88 06 00 00 F3 0F 10 8E 38 06 00 00 0F 5A C0 0F 5A C9 66 0F 2F C1 72 0F 8B 06 8B 90 0C 01 00 00 8B CE FF D2 0F 57 DB"}, // missile update: age +0x688 >= lifetime +0x638 -> vt+0x10C
    {"MD_MslUpdTarget", 0x0059AF8EUL, "8B 86 44 06 00 00 83 C0 FF 83 F8 02 0F 87 00 02 00 00 8B 96 74 06 00 00 52 E8 54 7A ED FF 8B F8 83 C4 04 3B FD 0F"}, // missile update: homing state +0x644 1..3, target = HandleItem(+0x674)
    {"MD_MslDropTarget", 0x0059B194UL, "89 AE 74 06 00 00 89 AE 44 06 00 00"}, // missile update: its own target drop +0x674 = 0, +0x644 = 0
    {"MD_MslDeflOwner", 0x0059AB26UL, "74 18 8B 46 04 C7 80 50 01 00 00 00 00 00 00 8B 46 04 83 C0 10 66 81 08 00 02"}, // Deflect: clearOwner -> item+0x150 = 0, item+0x10 |= 0x200
    {"MD_MslDeflSound", 0x0059AB56UL, "80 BE 31 06 00 00 00 74 0C D9 86 88 06 00 00 D9 9E 40 06 00 00 8B 96 70 06 00 00 6A 01 56 52 B9 C0 1C 91 00 E8 F1 A7 EB FF 5F B0"}, // Deflect: +0x631 re-home, sound +0x670, ret 0xC
    {"MD_MslExpire", 0x00597BD0UL, "8B 41 04 85 C0 74 05 66 83 48 10 10 C3"}, // missile vt+0x10C: item+0x10 |= 0x10 (deferred delete)
    {"MD_D_MslVt0C", 0x007144D0UL, "00 AD 59 00"}, // missile vt+0x0C = 0x59AD00 update
    {"MD_D_MslVtF4", 0x007145B8UL, "80 86 59 00 90 A7 59 00"}, // missile vt+0xF4 Impact 0x598680 / +0xF8 Deflect 0x59A790
    {"MD_D_MslVt108", 0x007145CCUL, "10 8A 59 00 D0 7B 59 00"}, // missile vt+0x108 Launch 0x598A10 / +0x10C expire 0x597BD0
    {"MD_MslPhysGet", 0x004A2720UL, "8B 41 04 8B 80 48 01 00 00 C3"}, // projectile physics = [[h+4]+0x148]
    {"MD_MslPhysVel", 0x005982C0UL, "8B 44 24 04 D9 81 AC 00 00 00 D9 18 D9 81 B0 00 00 00 D9 58 04 D9 81 B4 00 00 00 D9 58 08 D9 81 B8 00 00 00 D9 58 0C C2 04 00"}, // missile physics vt+0x38: velocity phys+0xAC..+0xB8
    {"MD_D_MslPhysVt", 0x0071444CUL, "C0 A0 59 00"}, // missile physics vt 0x71444C [0] = 0x59A0C0 step
    {"MD_D_MslPhysVt38", 0x00714484UL, "C0 82 59 00"}, // missile physics vt+0x38 = 0x5982C0
    {"MD_EnvWalkCall", 0x00458A44UL, "B9 A8 2A 91 00 E8 22 73 01 00"}, // UpdateGame: ecx = XItemEnv 0x912AA8, walk 0x46FD70
    {"MD_EnvWalk", 0x0046FD70UL, "8B 81 A4 00 00 00 8B 00 85 C0 74 61 57 8D 78 FC 85 FF 74 58 56 0F B7 47 10 A8 10 75 42 A8 02 74 3E"}, // walk: head [[env+0xA4]], item = node - 4, next [item+8], skip +0x10&0x10
    {"MD_EnvInsert", 0x0060B2D8UL, "56 8B 74 24 08 57 8B C6 F7 D8 8B F9 8D 4E 04 1B C0 23 C1 8B 8F A4 00 00 00 50 E8 03 93 00 00"}, // env add (vt+0x24): item+4 into the list [env+0xA4]
    {"MD_OdMaskGate", 0x005B27D6UL, "8B CE E8 B3 ED FF FF 84 C0 74 08 85 BE B8 00 00 00 EB 0F 83 BE B0 00 00 00 00 75 2C 85 BE B4 00 00 00 0F 97 C0 84 C0 74 1F 8B 16 8B 52 4C 8D 44 24 1C 50 55 53 57 8B CE FF D2 84 C0 74 0A C6 44 24 12 01 E9 9D 00 00 00 85 BE B0 00 00 00"}, // OnDamage: stunned ? B8 : (B0 ? stun path : B4) & flags
    {"MD_OdStunPath", 0x005B281EUL, "85 BE B0 00 00 00 0F 84 24 03 00 00 8B CE E8 5F ED FF"}, // OnDamage: B0 & flags else rejected
    {"MD_OdA1", 0x005B289AUL, "80 BE A1 00 00 00 00 75 08 C7 44 24 1C 00 00 00 00"}, // OnDamage stun path: no stun and A1 (ctrl+0xA1) == 0 -> amount 0
    {"MD_OdGenDeflect", 0x005B2B4EUL, "85 BE BC 00 00 00 0F 85 18 01 00 00 F7 44 24 14 00 00 00 80 0F 85 0A 01 00 00 80 BE A2 00 00 00 00 8B 7C 24 18 74 11 57 8B CE E8 B3 E5 FF FF 84 C0 74 05 C6 44 24 13 00"}, // OnDamage rejected: !(BC & f), !(f & 0x80000000), ctrl+0xA2 -> deflect 0x5B1130, missile kept
    {"MD_GenDeflectTail", 0x005B128CUL, "8B CE E8 6D 53 E7 FF 8B 16 8B 92 F8 00 00 00 6A 01 8D 4C 24 0C 51 05 E8 00 00 00 50 8B CE FF D2 5F C6 86 60 06 00 00 00 B0 01 5E 83 C4 20"}, // generic deflect: Deflect(pos, dir away from the enemy, 1), +0x660 = 0
    {"MD_CtrlA2", 0x005B16FDUL, "F3 0F 11 86 A4 00 00 00 F3 0F 11 86 C0 00 00 00 C6 86 A2 00 00 00 01"}, // XController_Enemy ctor: ctrl+0xA2 = 1
    {"MD_AcceptBase", 0x005B1A90UL, "56 8B F1 E8 08 E5 FF FF 85 C0 74 15 8B CE E8 FD E4 FF FF 8B 40 2C 8B 0D C8 56 91 00 8B 04 88 EB 02 33 C0 85 C0 74 06 83 78 04 00 75 41 8B 4E 18 E8 2B 37 F8 FF 85 C0 74 13 8B 4E 18 E8 1F 37 F8 FF 8B C8 E8 C8 C5 FD FF 84 C0 75 22 8B CE E8 BD E4 FF FF 8B 50 2C A1 48 56 91 00 8B 04 82 85 C0 74 0C 80 78 05 00 74 06 B0 01 5E C2 08 00 32 C0 5E C2"}, // base AcceptDamage: carried task, linked shield, transform task +5
    {"MD_ShieldOf", 0x005351F0UL, "56 8B B1 5C 05 00 00 85 F6 74 22 8B 8E 44 01 00 00 85 C9 74 18 8B 01 8B 10 FF D2 EB 03 8D 49 00 3D 50 30 71 00 74 0A 8B 00 85 C0 75 F3 33 C0 5E C3 8B 86 44 01 00 00 5E C3"}, // linked shield: [h+0x55C] handler IsA XItemHandler_Shield 0x713050
    {"MD_ShieldUp", 0x0058E0A0UL, "80 B9 FC 05 00 00 00 75 03 32 C0 C3 F3 0F 10 05 54 27 6F 00 0F 2F 81 0C 06 00 00 77 EC B0 01 C3"}, // shield up: byte +0x5FC and +0x60C >= [0x6F2754]
    {"MD_D_ShieldHalf", 0x006F2754UL, "00 00 00 3F"}, // float 0.5
    {"MD_IsStunned", 0x005B1590UL, "E8 0B EA FF FF 8B C8 E8 74 7C F0 FF 85 C0 74 15 8B 10 8B C8 8B 02 FF D0 3D DC EB 6F 00 74 09 8B 00 85 C0 75 F3 32 C0 C3 B0 01 C3"}, // ctrl stunned: current motor function IsA XMotorFunction_Stunned 0x6FEBDC
    {"MD_CurMotor", 0x005BFEE0UL, "53 56 57 8B F9 33 F6 39 77 10 7E 21 8B 5C 24 10 8B 47 14 8B 0C B0 8D 04 B0 6A FF E8 60 72 EF FF 85 58 0C 75 10 83 C6 01 3B 77 10 7C E3"}, // current motor function: first fn whose mode [fn+0x1C] has +0xC & 1
    {"MD_ModeOf", 0x004B7160UL, "57 8B 7C 24 08 83 FF FF 75 07 8B 41 1C 5F"}, // mode lookup (-1 -> [fn+0x1C])
    {"MD_IronContact", 0x0056D430UL, "83 EC 18 53 8B 5C 24 20 56 8B 73 48 85 F6 57 8B F9 0F 84 22 04 00 00 8B 43 4C A9 00 80 00 00 74 60"}, // Iron handler vt+0x6C: contact deflect
    {"MD_IronZone", 0x0056D4B1UL, "A8 30 0F 84 B0 03 00 00 8B 87 EC 04 00 00 8B 15 30 56 91 00 83 3C 90 00 75 DB 8B 0D 1C 56 91 00 83 3C 88 00 75 CF"}, // Iron vt+0x6C: zone bits 0x30, no Stun task [0x915630], no Hit task [0x91561C]
    {"MD_IronDeflect", 0x0056D623UL, "E8 D8 8F EB FF 8B 16 8B 92 F8 00 00 00 6A 01 8D 4C 24 18 51 05 E8 00 00 00 50 8B CE FF D2"}, // Iron: projectile Deflect(pos, facing +-15 deg, 1)
    {"MD_D_IronVt6C", 0x0070FA08UL, "30 D4 56 00"}, // XItemHandler_EnemyIron vt+0x6C = 0x56D430
    {"MD_CoffeeDeflect", 0x00557F7AUL, "8B CE E8 7F E6 EC FF 8B 16 8B 92 F8 00 00 00 6A 01 8D 4C 24 10 51 05 E8 00 00 00 50 8B CE FF D2 84 C0"}, // Coffee Maker handler vt+0x6C: Deflect(pos, contact normal, 1)
    {"MD_D_CoffeeVt6C", 0x0070D8B8UL, "D0 7C 55 00"}, // XItemHandler_EnemyCoffeeMaker vt+0x6C = 0x557CD0
    {"MD_FlagPlayerTbl", 0x004A74C1UL, "8D 81 00 00 00 AE 83 F8 34 0F 87 92 00 00 00 0F B6 80 64 76 4A 00 FF 24 85 2C 76 4A 00"}, // damage flags: player-owned projectile -> table [0x4A7664 + type - 0x52000000]
    {"MD_FlagNonPlayer", 0x004A7523UL, "8D 81 FE FF FF AD 83 F8 18 77 34 0F B6 88 B4 76 4A 00 FF 24 8D 9C 76 4A 00"}, // damage flags: other owners -> types 0x52000002..0x5200001A only
    {"MD_Flag10000", 0x004A750BUL, "81 CB 00 00 01 00"}, // or ebx, 0x10000
    {"MD_FlagTblPlayer", 0x004A7664UL, "00 01 02 03 04 0D 0D 0D 0D 0D 0D 0D 00 0D 0D 0D 0D 0D 05 06 07 08 09 0A 0D 0D 0B 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 0D 06 06 0C 0D 0D 0D 0D 0D 0B 0B"}, // player type table: byte [0x2C] = 6
    {"MD_D_FlagJmp6", 0x004A7644UL, "0B 75 4A 00"}, // player jump table [6] = 0x4A750B
    {"MD_OdWrapFan", 0x0056162CUL, "00 00 57 8B CE E8 4A 0E 05 00"}, // OnDamage wrapper 0x561600 calls 0x5B2480
    {"MD_OdWrapB", 0x005635B0UL, "8B 44 24 04 56 50 8B F1 E8 C3 EE 04 00"}, // OnDamage wrapper 0x5635B0 calls 0x5B2480 first
    {"MD_OdWrapC", 0x00578C32UL, "57 8B CE E8 46 98 03 00 5F 5E C2"}, // OnDamage wrapper 0x578BD0 ends in 0x5B2480
    {"MD_ApplyBase", 0x005B0E10UL, "B0 01 C2 10 00 CC CC CC CC CC CC CC CC CC CC CC 83 EC 08 F7 44 24 0C 00 02 00 00"}, // base ApplyDamage: returns 1 (padding + ShouldStun head make it unique)
    {"MD_ApplyShred", 0x00571FB0UL, "F7 44 24 04 00 20 00 00 74 0A 8B 44 24 10 C7 00 C8 00 00 00 B0 01 C2 10 00"}, // Paper Shredder ApplyDamage: 0x2000 -> amount 200, returns 1
    {"MD_ApplyToast", 0x0057F3C0UL, "F7 44 24 04 00 02 00 00 74 0A 8B 44 24 10 C7 00 64 00 00 00 B0 01 C2 10 00"}, // Toaster ApplyDamage: 0x200 -> amount 100, returns 1
    {"MD_ApplyDish", 0x00574C90UL, "8B 44 24 0C 8B 54 24 04 56 8B 74 24 0C 57 8B 7C 24 18 57 50 56 52 E8 65 C1 03 00 84 C0 74 52 85 F6 74 13 8B CE E8 46 19 EB FF 85 C0 74 08 8B 80 50 01 00 00 EB 02 33 C0 85 C0 74 2E 8B 88 44 01 00 00 85 C9 74 24 8B 01 8B 10 FF D2 8D 64 24 00 3D 58 FF 70 00 74 0D 8B 00 85 C0 75 F3 5F B0 01 5E C2 10 00 C7 07 0F 27 00 00 5F B0 01 5E C2 10 00 5F 32 C0 5E C2 10 00"}, // Satellite Dish ApplyDamage: base, MotionSensor owner -> 9999, returns 1
    {"MD_ApplyIron", 0x0056CEB0UL, "8B 44 24 0C 8B 40 4C 8B 54 24 08 50 52 E8 5E FE FF FF 84 C0 0F 94 C0 C2 10 00"}, // Iron ApplyDamage: !0x56CD20(src, zone)
    {"MD_IronBlock", 0x0056CD20UL, "56 8B F1 E8 78 32 04 00 8B 40 2C 8B 0D 30 56 91 00 83 3C 88 00 75 4C 8B CE E8 62 32 04 00 8B 50 2C A1 1C 56 91 00 83 3C 82 00 75 37"}, // Iron block test 0x56CD20: Stun task [0x915630] or Hit task [0x91561C] -> 0 (no block)
    {"MD_ApplyEgg", 0x0055D0E0UL, "56 8B F1 E8 D8 9E F5 FF 3D 4C 00 00 61 74 13 3D 5A 00 00 61 74 0C 3D B2 00 00 61 0F 94 C0 5E C2 10 00 8B 06 8B 50 20 68 B1 00 00 61 8B CE FF D2 8B 44 24 14 C7 00 00 00 00 00 B0 01 5E C2 10 00"}, // Egg Fan ApplyDamage: mode 4C / 5A -> SetMode(B1), amount 0, 1; mode B2 -> 1; else 0
    {"MD_D_EggVt4C", 0x0070E270UL, "E0 D0 55 00"}, // XController_EnemyEggFan vt 0x70E224 +0x4C = 0x55D0E0
    {"MD_ApplyWc", 0x0058A660UL, "8B 4C 24 0C B0 01 84 41 4C 75 0C F7 44 24 04 00 00 00 80 75 02 32 C0 C2 10 00"}, // Water Cooler ApplyDamage: contact zone info+0x4C bit 0 or flags 0x80000000 -> 1, else 0
    {"MD_D_WcVt4C", 0x00712A98UL, "60 A6 58 00"}, // XController_EnemyWaterCooler vt 0x712A4C +0x4C = 0x58A660
};
// Missile sounds (all of them or neither)
static const MsSig kSigsSnd[] = {
    {"SND_CmdBank", 0x005F8614UL, "8B 44 24 08 8B 48 08 8B 50 04 8B 00 51 8B 0D D0 FD 98 00 52 50 E8 62 22 00 00"}, // audio thread cmd 0xC005 -> bank manager [0x98FDD0]
    {"SND_BmRequest", 0x005FA890UL, "53 56 8B F1 33 DB 38 9E 5C 03 00 00 74 54 66 83 7E 1E 14 7D 4D"}, // bank manager: enabled byte +0x35C, active count word +0x1E < 20
    {"SND_BmLookup", 0x005FA490UL, "53 56 8B 71 10 85 F6 57 8B 7C 24 18 74 1D 8B 5C 24 10 83 7E 08 04 75 0D"}, // bank list +0x10, next node+0, state node+8 == 4
    {"SND_BmSlot", 0x005FA770UL, "53 55 56 8B 74 24 10 8B 6E 1C 85 ED 57 75 4B 33 C0 39 81 60 03 00 00 7E 3E 8B B9 64 03 00 00 8B 76 18 81 E6 FF FF FF 00 8B D7 8D 9B 00 00 00 00"}, // bank node +0x18 bank, +0x1C slot
    {"SND_FirePlay", 0x0059EF3DUL, "8B 86 80 06 00 00 85 C0 0F 57 C0 F3 0F 11 86 98 06 00 00 74 0E 6A 01 56 50 B9 C0 1C 91 00 E8 10 64 EB FF"}, // Fire plays L+0x680 (0x911CC0; id, L, 1)
    {"SND_FireIdL", 0x00543133UL, "E8 98 18 06 00 89 9E 80 06 00 00 8B 8D 14 05 00 00 56 E8 A6 04 05 00 68 08 00 13 40"}, // gadget builder: launcher 0x50000016 +0x680 = ebx
    {"SND_FireIdDumb", 0x00542F99UL, "BB 9F 02 70 2D 89 9E 80 06 00 00 8B 8D 14 05 00 00 56 E8 40 06 05 00"}, // gadget builder: ebx = 0x2D70029F
    {"SND_TplModel", 0x00542FEEUL, "68 33 00 06 01 68 F2 1B 00 04 68 2C 00 00 52"}, // missile template: model script 0x04001BF2 of file 0x01060033
    {"SND_TplEffects", 0x00543032UL, "C7 86 4C 06 00 00 29 1C 00 04 C7 86 50 06 00 00 2A 1C 00 04"}, // missile template effects 0x04001C29 / 0x04001C2A
    {"SND_InfoCache", 0x006128C7UL, "8B 0D 78 C4 90 00 85 C9 53 8B 5C 24 08 56 57 74 37 8B 35 74 C4 90 00"}, // file info cache [0x90C478] rows {hash, info*}, count [0x90C474]
    {"SND_InfoGeo", 0x0062468FUL, "FF 71 08 E8 30 E2 FE FF 85 C0 59 74 04 8B 40 24 C3"}, // file info +0x24 = loaded image
    {"SND_GeoScript", 0x00415D40UL, "8B 44 24 04 56 8D 71 68 6A 10 56 50 E8 1B CD 20 00 83 C4 0C 85 C0 7C 12 8B 4E 04 85 C9 74 04 8D 4C 31 04 C1 E0 04 03 C1 75 06 33 C0 5E C2 04 00 8B 40 0C"}, // animscript list geo+0x68 (16-byte rows), row+0xC = resident script
    {"SND_AsSoundCmd", 0x006318A4UL, "8B 4C 96 20 8B 55 B0 8B 82 1C 01 00 00 85 C0 89 4D AC 74 15"}, // animscript sound command: id = [cmd+0x20+4k]
    {"SND_AsSoundCls", 0x006318CDUL, "8B C1 C1 E8 14 83 E0 0F 83 E8 07 8B F9 0F 84 87 00 00 00"}, // sound id class nibble 7 -> sfx
    {"SND_VisorCue", 0x004A0FADUL, "89 46 08 8B 0D C0 05 99 00 68 48 00 70 2D E8 4F 99 17 00"}, // scan visor new-target cue 0x2D700048
    {"SND_MoochFire", 0x00540B78UL, "E8 23 DE 05 00 57 8B CE C7 86 80 06 00 00 40 00 70 2D"}, // Mooch weapon fire sound 0x2D700040
};
static int g_sigMD = 0, g_sigSnd = 0; // as g_sigState, for kSigsMD / kSigsSnd
static char g_sigWhyMD[96] = "", g_sigWhySnd[96] = "";

static int HexNib(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}
static int SigMatchSEH(DWORD addr, const char* hex) { // 1 = match, 0 = mismatch, -1 = unreadable
    __try {
        const volatile BYTE* p = (const volatile BYTE*)addr;
        const char* s = hex;
        for (;;) {
            while (*s == ' ') s++;
            if (!*s) return 1;
            const int hi = HexNib(s[0]), lo = s[1] ? HexNib(s[1]) : -1;
            if (hi < 0 || lo < 0) return 0;
            if (*p != (BYTE)(hi * 16 + lo)) return 0;
            p++;
            s += 2;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int SigTableBad(const MsSig* t, int n, char* why, size_t cap) { // number of entries that do not match; why = the first
    int bad = 0;
    for (int i = 0; i < n; i++) {
        const int r = SigMatchSEH(t[i].addr, t[i].bytes);
        if (r == 1) continue;
        if (!bad) _snprintf_s(why, cap, _TRUNCATE, "signature %s %s", t[i].name, r < 0 ? "unreadable" : "mismatch");
        GPLog("missile: sig MISMATCH %s @0x%08X (expected %s)", t[i].name, t[i].addr, t[i].bytes);
        bad++;
    }
    return bad;
}
static bool SigsOk() { // main thread, once
    if (g_sigState == 0) {
        const int bad = SigTableBad(kSigs, kSigN, g_sigWhy, sizeof(g_sigWhy));
        g_sigState = bad ? -1 : 1;
        GPLogNow("missile: signatures %d/%d match%s%s", kSigN - bad, kSigN, bad ? ": missiles on foot refused, " : "", bad ? g_sigWhy : "");
    }
    return g_sigState == 1;
}
static bool DeflOk() { // lock verdict + deflect guard; main thread, once
    if (!SigsOk()) return false;
    if (g_sigMD == 0) {
        const int n = (int)(sizeof(kSigsMD) / sizeof(kSigsMD[0]));
        const int bad = SigTableBad(kSigsMD, n, g_sigWhyMD, sizeof(g_sigWhyMD));
        g_sigMD = bad ? -1 : 1;
        GPLogNow("missile: deflect signatures %d/%d match%s%s", n - bad, n, bad ? ": lock verdicts and the deflect guard off, " : "", bad ? g_sigWhyMD : "");
    }
    return g_sigMD == 1;
}
static bool SndOk() { // missile sounds; main thread, once
    if (!SigsOk()) return false;
    if (g_sigSnd == 0) {
        const int n = (int)(sizeof(kSigsSnd) / sizeof(kSigsSnd[0]));
        const int bad = SigTableBad(kSigsSnd, n, g_sigWhySnd, sizeof(g_sigWhySnd));
        g_sigSnd = bad ? -1 : 1;
        GPLogNow("missile: sound signatures %d/%d match%s%s", n - bad, n, bad ? ": the game's missile sounds are left as they are, " : "", bad ? g_sigWhySnd : "");
    }
    return g_sigSnd == 1;
}

// ============================================================================================
// State (main thread only)
// ============================================================================================
enum { MM_INFO = 0, MM_GOOD, MM_WARN, MM_BAD };             // status colours
enum { MS_OFF = 0, MS_PAINT, MS_FIRE, MS_LINGER };          // session state
static const char* const kStateName[] = {"off", "painting", "firing", "ready"};

// Lock verdict: what a missile hit does to the locked enemy (VerdictOfH, the engine's own OnDamage / contact tests)
enum { VD_NONE = 0, VD_FRONT, VD_CONTACT, VD_STUNONLY, VD_UNLESS_STUN, VD_WHILE_STUN, VD_DORMANT, VD_SHIELD, VD_CARRIED, VD_IMMUNE, VD_MAYBE,
       VD_TAKEOFF, VD_TAKINGOFF, VD_MODE, VD_ZONE, VD_COUNT };
static const char* const kVerdictText[VD_COUNT] = {"", "deflects from the front", "deflects on contact", "stuns only",
                                                   "deflects unless stunned", "deflects while stunned", "deflects (dormant)",
                                                   "deflects (shield up)", "deflects (carried)", "immune: deflects", "may deflect",
                                                   "no damage: takes off", "deflects while taking off", "deflects in this mode",
                                                   "deflects except on some zones"};
static const char* VerdictText(int v) { return v > VD_NONE && v < VD_COUNT ? kVerdictText[v] : ""; }

struct Lock { DWORD handle, item; float pos[3]; bool enemy; int verdict; char name[48]; };
// The session: Darwin's map / item / handler / gadget system / launcher (index Lidx) at the equip, owned = this file
// switched L on; locks; FIRE: written = +0x658 = 2 written, lastCd = cooldown of the last tick (it drops when L fires),
// a0 = ammo at the release, n0 = lock count at the release; t = seconds in FIRE / LINGER; mcp = the press came from
// missiles.hold (later lines carry the [MCP] source).
struct Sess {
    int state; DWORD map, item, h, gs, L; int Lidx; bool owned;
    Lock lock[kMaxLocks]; int n;
    bool written; float lastCd; int a0, n0; float t; bool mcp;
    char names[160];
};
static Sess g_s;
// HUD snapshot (TICK writes, Present reads)
struct Hud { int state, n, maxLocks, ammo; float pos[kMaxLocks][3]; int verdict[kMaxLocks]; bool hitOk; float hit[3]; DWORD firedT; int firedN; };
static Hud g_hud;
// Deflect guard (TICK only): Darwin's homing missiles seen in the item list while the window is open. h / item = the
// missile; age = its +0x688 in the last walk; ageDefl = its age when the deflect was seen; v = its velocity in the last walk.
struct Msl { DWORD h, item, tgt; float age, ageDefl, v[3]; int bounces; bool vOk, defl, released, expired; };
static Msl g_msl[kMslMax];
static int g_nMsl = 0;
static float g_guardLeft = 0.0f;         // seconds of the window left (game time)
static DWORD g_vh[kVolleyMax];           // target handles of recent volleys (ring)
static int g_nvh = 0, g_vhPos = 0;
struct GuardCnt { int tracked, deflected, released, expired; };
static GuardCnt g_gc;                    // since the window opened
static bool g_capLogged = false;
// Sounds (TICK only): per map. decision 1 = an RDV bank is in the bank list (the game's ids), 0 = none (stand-ins when
// SubWanted), -1 = not decided yet (kSndStable equal reads). *Last = the last substitute this file wrote into that place;
// g_sndSub = the stand-in choice of the last tick (-1 = none yet: a change runs the script pass at once).
static DWORD g_sndMap = 0;
static int g_sndDecision = -1, g_sndRaw = -1, g_sndRun = 0, g_sndPoll = 0, g_sndLog = 0, g_sndSub = -1;
static DWORD g_sndFireLast = 0, g_sndBoomLast = 0, g_sndFlightLast = 0;
static int g_sndBoomSet = 0, g_sndBoomFound = 0, g_sndFlightSet = 0; // after the last script pass: commands at the wanted id / found
static bool g_sndFault = false;
static bool g_wasDown = false;
// The assistant's hold (missiles.hold on:true). Only missiles.hold on:false releases it into a volley; the kill switch
// ([MCP] Server / AllowActions off, fault latch: GPRpcActionsOn), kMcpHoldMs without a call and the Player tab's Cancel
// end it without firing.
static bool g_mcpHold = false;
static DWORD g_mcpHoldT = 0;
static bool g_reqAmmo = false, g_reqAway = false, g_reqCancel = false, g_reqMcp = false; // UI / MCP -> TICK
static char g_msg[320] = "";
static int g_msgKind = MM_INFO;
static DWORD g_lastMap = 0;
static int g_faults = 0;

// Status line (+ toast). actionLog = also one Action log line (tag "missile", mirrored to gforce_fix.log), else only
// gforce_fix.log.
static void SetMsgV(int k, bool toast, bool actionLog, const char* fmt, va_list ap) {
    _vsnprintf_s(g_msg, sizeof(g_msg), _TRUNCATE, fmt, ap);
    g_msgKind = k;
    if (actionLog) GPObjLogLineTag("missile", "%s", g_msg);
    else if (k == MM_BAD || k == MM_WARN || k == MM_GOOD) GPLogNow("missile: %s", g_msg);
    else GPLog("missile: %s", g_msg);
    if (toast) GPToast(k == MM_BAD || k == MM_WARN ? GPTOAST_BAD : k == MM_GOOD ? GPTOAST_GOOD : GPTOAST_INFO, "%s", g_msg);
}
static void Step(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsgV(k, toast, true, fmt, ap); va_end(ap); }
static void Note(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsgV(k, toast, false, fmt, ap); va_end(ap); }

// ============================================================================================
// Reads (callers hold an SEH frame unless the name ends in SEH)
// ============================================================================================
static DWORD ModeIdOf(DWORD sm) { const DWORD m = Rd(sm + 0x1C); return m ? Rd(m + 8) : 0xFFFFFFFF; } // replica of 0x4B6FC0
static DWORD GadMode(DWORD g) { const DWORD m = Rd(g + 0x640); return m ? Rd(m + 8) : 0xFFFFFFFF; }  // [[g+0x624+0x1C]+8]
static bool ModeActive(DWORD id) { return id != kGadOff && id != kGadHide; }                         // replica of 0x5903E0
static const char* GadModeName(DWORD id) {
    switch (id) {
    case 0x61000000: return "Inactive"; case 0x61000048: return "Show"; case 0x61000002: return "Active";
    case 0x61000049: return "Hide"; case 0x6100002F: return "Fire"; case 0x61000082: return "Scan";
    }
    return "?";
}

// Inventory replica of FindItem 0x49D030: six arrays {.., count +0xC, data +0x10} from inv+4 (stride 0x18), entries of
// 0x14 bytes {hash +8, count +0xC, max +0x10}.
static DWORD FindInvItem(DWORD hash) {
    for (int k = 0; k < 6; k++) {
        const DWORD arr = kInv + 4 + k * 0x18;
        const DWORD n = Rd(arr + 0x0C), data = Rd(arr + 0x10);
        if (!data || n > 1000) continue;
        for (DWORD i = 0; i < n; i++)
            if (Rd(data + i * 0x14 + 8) == hash) return data + i * 0x14;
    }
    return 0;
}

// Context of one tick / UI frame. item / h = Darwin's ([0x9128DC]), also while the game controls Mooch.
struct MCtx {
    int flow; DWORD map, ctrlItem, item, mooch, h, hVt, ctrl, ctrlMode, tasks; bool rdv, death; float hp;
    DWORD lockMask, lockCount, pad; float org[3], dir[3]; bool rayOk; float speed;
    DWORD gs; int nGad; DWORD L; int Lidx; bool Lbad; DWORD Lmode, Lprev, Litem, Ljoint; int s658, s67C, s720, s754; float cd;
    DWORD gog, gogMode, gogItem; int firstActive;
    bool ammoFound; int ammo, ammoMax, maxLocks;
};
static int ReadSEH(MCtx* c) { // 1 = Darwin found, 0 = none, -1 = exception
    __try {
        memset(c, 0, sizeof(*c));
        c->ctrlMode = c->Lmode = c->Lprev = c->gogMode = 0xFFFFFFFF;
        c->Lidx = c->firstActive = -1;
        c->flow = GameFlowId();
        c->map = Rd(kMapHash);
        c->ctrlItem = Rd(kPlayer);
        c->item = Rd(kDarwin);
        c->mooch = Rd(kMooch);
        c->lockMask = Rd(kCtrlMask);
        c->lockCount = Rd(kLockCount);
        const int mx = (int)Rd(kMaxLocksVar);
        c->maxLocks = mx < 1 ? 1 : mx > kMaxLocks ? kMaxLocks : mx;
        const DWORD e = FindInvItem(kAmmoMissile);
        if (e) { c->ammoFound = true; c->ammo = (int)Rd(e + 0x0C); c->ammoMax = (int)Rd(e + 0x10); }
        const DWORD wnd = Rd(kGameWnd);
        c->speed = wnd ? F(wnd + 0xBC0) : 0.0f;
        c->pad = Rd(kPadObj);
        if (c->pad) {
            float l2 = 0.0f;
            for (int k = 0; k < 3; k++) { c->org[k] = F(c->pad + 0x2774 + 4 * k); c->dir[k] = F(c->pad + 0x2780 + 4 * k); l2 += c->dir[k] * c->dir[k]; }
            c->rayOk = Fin(c->org[0]) && Fin(c->org[1]) && Fin(c->org[2]) && l2 > 0.25f && l2 < 2.25f;
            if (c->rayOk) { const float l = sqrtf(l2); for (int k = 0; k < 3; k++) c->dir[k] /= l; }
        }
        if (!c->item) return 0;
        c->h = Rd(c->item + 0x144);
        c->hVt = c->h ? Rd(c->h) : 0;
        if (c->hVt != VT_GPIG_H) return 1;
        c->tasks = Rd(c->h + 0x4EC);
        const DWORD iR = Rd(kIdxRdvTask), iD = Rd(kIdxDeathTask);
        if (c->tasks && iR < 256 && iD < 256) {
            c->rdv = Rd(c->tasks + 4 * iR) != 0;
            c->death = Rd(c->tasks + 4 * iD) != 0;
        }
        c->hp = F(c->h + 0x5A0 + 4);
        const DWORD ctrl = Rd(c->h + 0x510); // Darwin's controller (0x5CC0D0), validated by vtable + back pointer
        if (ctrl && Rd(ctrl) == VT_CTRL_GPIG && Rd(ctrl + 0x18) == c->h) { c->ctrl = ctrl; c->ctrlMode = ModeIdOf(ctrl); }
        const DWORD gs = Rd(c->h + 0x514);
        if (!gs || Rd(gs) != VT_GS || Rd(gs + 4) != c->item) return 1;
        const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
        if (!arr || n < 1 || n > 32) return 1;
        c->gs = gs;
        c->nGad = (int)n;
        bool lSeen = false;
        for (DWORD i = 0; i < n; i++) {
            const DWORD g = Rd(arr + 4 * i);
            if (!g) continue;
            const DWORD id = GadMode(g);
            if (c->firstActive < 0 && ModeActive(id)) c->firstActive = (int)i; // C replica of 0x5934A0(gs, -1)
            const DWORD type = Rd(g + 0x604);
            if (type == kGadLauncher && !lSeen) { // the first of the type, as 0x593310
                lSeen = true;
                if (Rd(g) == VT_MM && Rd(g + 0x5FC) == c->item && Rd(g + 0x600) == gs) { c->L = g; c->Lidx = (int)i; }
                else c->Lbad = true;
            } else if (type == kGadGoggle && !c->gog && Rd(g) == VT_GOGGLE) {
                c->gog = g;
                c->gogMode = id;
                c->gogItem = Rd(g + 4);
            }
        }
        if (c->L) {
            const DWORD L = c->L;
            c->Lmode = GadMode(L);
            c->Lprev = Rd(L + 0x644);
            c->Litem = Rd(L + 4);
            c->Ljoint = Rd(L + 0x620);
            c->s658 = (int)Rd(L + 0x658);
            c->s67C = (int)Rd(L + 0x67C);
            c->s720 = (int)Rd(L + 0x720);
            c->s754 = (int)Rd(L + 0x754);
            c->cd = F(L + 0x698);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static int GadIndex(DWORD gs, DWORD g) { // caller holds an SEH frame
    const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
    for (DWORD i = 0; i < n && i < 32; i++) if (Rd(arr + 4 * i) == g) return (int)i;
    return -1;
}

// ============================================================================================
// Gates
// ============================================================================================
static bool FlowLeavesLevel(int flow) { // Loading, PreLoading, PostGame and the out-of-level flows (as gpig_rdv.cpp)
    switch (flow) {
    case 2: case 0xA: case 0xB: case 1: case 0x10: case 0x11: case 0x16: case 0x17: return true;
    }
    return false;
}

// Gate of every press and of each TICK of a session (also the UI and missiles.hold). c = this tick's read. NULL = allowed.
static const char* GateWhy(const MCtx& c, char* buf, size_t cap) {
    if (!SigsOk()) return g_sigWhy;
    // flow 3, no Drive RDV request / attach / leave, game flow manager idle, Darwin controlled (not Mooch), physics and motor
    // tasks, no RDV task, no Death task, HP, no control lock count, noclip off, no jump / warp / noclip request waiting
    if (const char* w = GPPlayerMissileGate(buf, cap)) return w;
    if (c.lockMask) return "the game holds the player controls (control lock)";
    if (c.hVt != VT_GPIG_H) return "Darwin's character not found";
    if (!c.ctrl) return "Darwin's controller ([h+0x510]) not found";
    if (c.ctrlMode != kModeDefault) {
        _snprintf_s(buf, cap, _TRUNCATE, "Darwin's controller is in mode 0x%08X: only in its Default mode 0x6100003B", c.ctrlMode);
        return buf;
    }
    if (!c.gs) return "Darwin's gadget system ([h+0x514]) not found";
    if (!c.L) return c.Lbad ? "the gadget of type 0x50000016 is not Darwin's homing launcher" : "Darwin has no homing launcher (gadget 0x50000016)";
    if (!c.rayOk) return "aim ray (game pad object) not available";
    return NULL;
}

// The launcher must not become "the weapon" (0x40CBD0) or "the first active gadget" (0x5934A0). lActive: L is on (guard),
// else the check before switching it on. TICK only (engine call), caller holds an SEH frame. NULL = fine.
static const char* WeaponWhy(const MCtx& c, bool lActive) {
    const DWORD w = GameFirstWeapon((void*)c.gs, 0, 0xFFFFFFFF);
    if (lActive) {
        if (c.firstActive == c.Lidx) return "the launcher is Darwin's first active gadget (no hand gadget out)";
        if (w == c.L) return "the launcher is Darwin's current weapon (no hand weapon out)";
        return NULL;
    }
    if (c.firstActive < 0 || c.firstActive > c.Lidx) return "no hand gadget is out: the launcher would become Darwin's first active gadget";
    const int wi = w ? GadIndex(c.gs, w) : -1;
    if (wi < 0 || wi > c.Lidx) return "no hand weapon is out: the launcher would become Darwin's current weapon";
    return NULL;
}

// ============================================================================================
// Steps (TICK, flow 3; callers hold an SEH frame)
// ============================================================================================
static bool LValid(const MCtx& c) { return c.L && c.L == g_s.L && Rd(c.L) == VT_MM; }
static void ClearTargets(DWORD L) {
    if (Rd(L) == VT_MM && Rd(VT_MM + 0x148) == kFnClearTargets) ((GVoid_t)kFnClearTargets)((void*)L, 0);
}
static void ResetFields(const MCtx& c) { // +0x658 / +0x720 back to 0 and the target list empty, unless L is firing
    if (!LValid(c) || c.Lmode == kGadFire) return;
    WD(c.L + 0x658, 0);
    WD(c.L + 0x720, 0);
    ClearTargets(c.L);
}
static void HudSync() {
    g_hud.state = g_s.state;
    g_hud.n = g_s.n;
    for (int i = 0; i < g_s.n && i < kMaxLocks; i++) {
        memcpy(g_hud.pos[i], g_s.lock[i].pos, sizeof(g_hud.pos[i]));
        g_hud.verdict[i] = g_s.lock[i].verdict;
    }
}
static void Forget(const char* why) { // no engine calls: the objects may be gone
    const bool active = g_s.state != MS_OFF;
    memset(&g_s, 0, sizeof(g_s));
    g_hud.state = MS_OFF;
    g_hud.n = 0;
    g_hud.hitOk = false;
    if (active) Step(MM_WARN, false, "Missiles: session dropped (%s); the launcher stays as the game has it", why);
}
static void ToLinger() {
    g_s.state = MS_LINGER;
    g_s.t = 0.0f;
    g_s.n = 0;
    g_s.written = false;
    g_hud.hitOk = false;
    HudSync();
}
static void Cancel(const MCtx& c, const char* why) {
    ResetFields(c);
    Step(MM_WARN, false, "Missiles: cancelled (%s)", why);
    ToLinger();
}
static bool PutAway(const MCtx& c) { // the launcher this file switched on, through its own Deactivate
    if (!LValid(c) || !g_s.owned || !ModeActive(c.Lmode) || c.Lmode == kGadFire) return false;
    if (Rd(VT_MM + 0xF0) != kFnDeactivate) return false;
    ((GVoid_t)kFnDeactivate)((void*)c.L, 0);
    return true;
}

// Stand-in ids on this map: MissileSounds standin, or graft while the graft is not installed; never while an RDV bank is
// loaded (decision 1) or before the map's banks are decided. Main thread.
static bool SubWanted(const MTune& t) {
    if (g_sndDecision != 0) return false;
    if (t.soundMode == GPMSND_STANDIN) return true;
    return t.soundMode == GPMSND_GRAFT && !GPSndGraftActive();
}
// Lock beep: the game's id 0x2D701CD5 unless stand-ins are in use on this map (SubWanted); then the tuned id (0 = no beep).
// With the graft installed the game's id plays from the speech bank's grafted rows. Main thread.
static DWORD LockBeepId() {
    MTune t;
    TuneGet(&t);
    if (!SndOk() || !SubWanted(t)) return kBeepId;
    return SndIdOk(t.sndLock) ? t.sndLock : 0;
}

static void LockName(DWORD item, char* out, size_t cap) {
    const DWORD t = Rd(item + 0x14C); // the trigger of a placed body (item = [t+0xE8])
    int ty = -1;
    if (t >= 0x10000 && GPTrigValidEx(t, &ty) && Rd(t + 0xE8) == item) {
        const char* nm = GPEnemyNiceName(t);
        _snprintf_s(out, cap, _TRUNCATE, "%s #%u", nm ? nm : GPTrigTypeName(ty), (unsigned)*(const volatile WORD*)(t + 0x134));
        return;
    }
    _snprintf_s(out, cap, _TRUNCATE, "item 0x%08X", item);
}

// An item of one of Darwin's gadgets (hand weapons, launcher, helmet ...). The gadget item builder 0x5904B0 creates it with
// +0x170 = 0 (0x590501) and makes the gadget its handler (0x628A4A: item+0x144 = g, g+4 = item), so the +0x170 test
// below does not catch it.
static bool DarwinGadgetItem(const MCtx& c, DWORD t) {
    if (!c.gs) return false;
    const DWORD h2 = Rd(t + 0x144), n = Rd(c.gs + 0x14), arr = Rd(c.gs + 0x18);
    for (DWORD i = 0; arr && i < n && i < 32; i++) {
        const DWORD g = Rd(arr + 4 * i);
        if (g && (g == h2 || Rd(g + 4) == t)) return true;
    }
    return false;
}

// Class test without calls: vt[0] of these engine objects (motor functions, item handlers) is GetClass = "mov eax, imm32;
// ret" (B8 imm32 C3), and class info +0 is the parent. 1 = obj's class is ci or derives from it, 0 = not, -1 = vt[0] is
// not that pattern. Reads only; the caller holds an SEH frame.
static int ObjDerives(DWORD obj, DWORD ci) {
    const DWORD vt = obj ? Rd(obj) : 0;
    const DWORD gc = vt ? Rd(vt) : 0;
    if (gc < 0x00401000 || gc >= 0x006F1818) return -1; // GetClass lives in .text
    const volatile BYTE* p = (const volatile BYTE*)gc;
    if (p[0] != 0xB8 || p[5] != 0xC3) return -1;
    DWORD k = Rd(gc + 1);
    for (int d = 0; d < 12 && k >= 0x006F1818 && k < 0x00800000; d++) {
        if (k == ci) return 1;
        k = Rd(k);
    }
    return 0;
}

// Replica of the controller's stunned test 0x5B1590 (reads only): the current motor function of the handler's motor list
// (h+0x4C0: count +0x10, array +0x14; 0x5BFEE0: the first function whose mode [fn+0x1C] has +0xC bit 0) is, or derives
// from, XMotorFunction_Stunned (class info 0x6FEBDC). The caller holds an SEH frame.
static bool IsStunnedC(DWORD eh) {
    const int n = (int)Rd(eh + 0x4C0 + 0x10);
    const DWORD arr = Rd(eh + 0x4C0 + 0x14);
    if (n <= 0 || n > 256 || !arr) return false;
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i);
        const DWORD mode = fn ? Rd(fn + 0x1C) : 0;
        if (!mode || !(Rd(mode + 0x0C) & 1)) continue;
        return ObjDerives(fn, CI_STUNNED_FN) == 1;
    }
    return false;
}

// What a hit of a player-owned missile (flags kMslFlags = 0x20010000) does to the enemy with handler eh (IsA
// XItemHandler_Enemy), from the engine's own tests in OnDamage 0x5B2480 order. Reads only; the caller holds an SEH frame.
//   1. Controller ctrl = [eh+0x510] with ctrl+0x18 == eh and OnDamage (ctrl vt+0x28) = 0x5B2480 or one of the wrappers that
//      run it (0x561600, 0x5635B0, 0x578BD0); else "may deflect".
//   2. AcceptDamage (ctrl vt+0x44): the base 0x5B1A90 is replicated: carried (task slot [0x9156C8], +4 set), a linked
//      shield up ([eh+0x55C] handler IsA XItemHandler_Shield, byte +0x5FC set, +0x60C >= 0.5), not transformed (task slot
//      [0x915648] missing or its +5 clear). Any other AcceptDamage: "may deflect" when the masks let the hit through.
//   3. Masks (0x5B27D6): stunned ? B8 : (B0 == 0 ? B4 : none) passes to ApplyDamage (ApplyOf); an ApplyDamage that answers
//      false, or no such mask bit, goes on to B0 (0x5B281E): B0 is the stun path (amount 0 while stunned, or with A1
//      ctrl+0xA1 == 0 when no stun starts); else the hit is refused and deflected (ctrl+0xA2).
//   4. Contact deflectors (handler vt+0x6C): the Iron (0x56D430) from its front while it has no Stun task (slot [0x915630])
//      and no Hit task (slot [0x91561C]) (0x56D4B1), the Coffee Maker (0x557CD0).
// The stun path counts as applied: of the ShouldStun functions (ctrl vt+0x50) only the base 0x5B0E20 for flags with 0x200
// and the Microwave's 0x56F310 in its mode 8D (its Init sets B0 = B4 = B8 = 0) clear the applied flag.
enum { AP_YES = 0, AP_NO, AP_TAKEOFF, AP_ZONE, AP_UNKNOWN };
// ApplyDamage (ctrl vt+0x4C) of a direct mask pass, from the code of each known function. mode = the controller mode the
// Egg Fan's answer depends on (0 for other classes). Reads only; the caller holds an SEH frame.
//   AP_YES     the base 0x5B0E10, the Paper Shredder 0x571FB0, the Toaster 0x57F3C0, the Satellite Dish 0x574C90 (1 on every
//              path); the Iron 0x56CEB0 (= !0x56CD20, which answers 0 while the Iron has a Stun or Hit task); the Egg Fan
//              0x55D0E0 in mode B2.
//   AP_TAKEOFF the Egg Fan in mode 4C / 5A: SetMode(B1) (its take-off), amount 0, true: the missile is used up, no damage.
//   AP_NO      the Egg Fan in any other mode.
//   AP_ZONE    the Water Cooler 0x58A660: true only on a contact zone with bit 0 (info+0x4C) or with flag 0x80000000.
//   AP_UNKNOWN any other function, and the Iron without a Stun or Hit task (0x56CD20 then tests its facing).
static int ApplyOf(DWORD ctrl, DWORD eh, DWORD* mode) {
    *mode = 0;
    const DWORD vt = Rd(ctrl);
    const DWORD ad = vt ? Rd(vt + 0x4C) : 0;
    if (ad == kFnApplyBase || ad == kFnApplyShred || ad == kFnApplyToast || ad == kFnApplyDish) return AP_YES;
    if (ad == kFnApplyEgg) {
        const DWORD m = ModeIdOf(ctrl); // 0x4B6FC0, as 0x55D0E3
        *mode = m;
        if (m == kEggActive || m == kEggChase) return AP_TAKEOFF;
        return m == kEggFlight ? AP_YES : AP_NO;
    }
    if (ad == kFnApplyWc) return AP_ZONE;
    if (ad == kFnApplyIron) {
        const DWORD tasks = Rd(eh + 0x4EC), iS = Rd(kIdxStunTask), iH = Rd(kIdxHitTask); // [0x5AFFA0(ctrl)+0x2C] = eh+0x4EC
        if (tasks && iS < 256 && iH < 256 && (Rd(tasks + 4 * iS) || Rd(tasks + 4 * iH))) return AP_YES;
    }
    return AP_UNKNOWN;
}

static int VerdictOfH(DWORD eh) {
    if (!eh || !DeflOk()) return VD_NONE;
    const DWORD ctrl = Rd(eh + 0x510);
    if (!ctrl || Rd(ctrl + 0x18) != eh) return VD_MAYBE;
    const DWORD vt = Rd(ctrl);
    const DWORD od = vt ? Rd(vt + 0x28) : 0;
    if (od != kFnOnDamage && od != kFnOdWrapFan && od != kFnOdWrapB && od != kFnOdWrapC) return VD_MAYBE;
    const bool acceptKnown = Rd(vt + 0x44) == kFnAcceptBase;
    if (acceptKnown) {
        const DWORD tasks = Rd(eh + 0x4EC), iC = Rd(kIdxCarried), iT = Rd(kIdxTransform);
        if (!tasks || iC >= 256 || iT >= 256) return VD_MAYBE;
        const DWORD carried = Rd(tasks + 4 * iC);
        if (carried && Rd(carried + 4)) return VD_CARRIED;
        const DWORD sItem = Rd(eh + 0x55C);
        const DWORD sh = sItem ? Rd(sItem + 0x144) : 0;
        if (sh) {
            const int isShield = ObjDerives(sh, CI_SHIELD_H);
            if (isShield < 0) return VD_MAYBE;
            if (isShield && *(const volatile BYTE*)(sh + 0x5FC) && !(F(kShieldHalf) > F(sh + 0x60C))) return VD_SHIELD;
        }
        const DWORD tr = Rd(tasks + 4 * iT);
        if (!tr || !*(const volatile BYTE*)(tr + 5)) return VD_DORMANT;
    }
    const DWORD B0 = Rd(ctrl + 0xB0), B4 = Rd(ctrl + 0xB4), B8 = Rd(ctrl + 0xB8);
    const bool A1 = *(const volatile BYTE*)(ctrl + 0xA1) != 0;
    const bool stunned = IsStunnedC(eh);
    const DWORD f = kMslFlags;
    const bool maskDirect = stunned ? (B8 & f) != 0 : (B0 == 0 && (B4 & f) != 0);
    DWORD mode = 0;
    const int ap = maskDirect ? ApplyOf(ctrl, eh, &mode) : AP_NO;
    const bool direct = ap != AP_NO;
    const bool stunPath = (B0 & f) != 0;
    if (!direct && !stunPath) {
        if (maskDirect) return mode == kEggTakeOff ? VD_TAKINGOFF : VD_MODE; // ApplyDamage refuses in the current mode
        const bool other = stunned ? (B0 == 0 && (B4 & f) != 0) : (B8 & f) != 0; // the hit passes in the other stun state
        return other ? (stunned ? VD_WHILE_STUN : VD_UNLESS_STUN) : VD_IMMUNE;
    }
    if (!direct && (stunned || !A1)) return VD_STUNONLY;
    if (ap == AP_TAKEOFF) return VD_TAKEOFF;
    if (ap == AP_ZONE) return stunPath ? VD_MAYBE : VD_ZONE; // off its zones the hit goes on to B0
    const DWORD hv = Rd(eh);
    const DWORD contact = hv ? Rd(hv + 0x6C) : 0;
    if (contact == kFnIronContact) {
        const DWORD tasks = Rd(eh + 0x4EC), iS = Rd(kIdxStunTask), iH = Rd(kIdxHitTask);
        if (!tasks || iS >= 256 || iH >= 256) return VD_FRONT;
        if (!Rd(tasks + 4 * iS) && !Rd(tasks + 4 * iH)) return VD_FRONT;
    }
    if (contact == kFnCoffeeContact) return VD_CONTACT;
    return acceptKnown && ap != AP_UNKNOWN ? VD_NONE : VD_MAYBE;
}

// Lock filter: not Darwin, Mooch, an item of Darwin's gadgets, an item attached to Darwin (+0x170), and a handler (AimAt
// reads it); a living enemy, or any object with [Player] MissileLockAny.
// verdict = VerdictOfH of a living enemy (VD_NONE for other objects); an enemy whose verdict is "immune: deflects" is
// refused when the tuning says so (*immune set).
static bool Lockable(const MCtx& c, DWORD t, bool* enemy, int* verdict, bool* immune) {
    *enemy = false;
    *verdict = VD_NONE;
    *immune = false;
    if (!t || t == c.item || t == c.mooch || t == c.Litem || (c.gogItem && t == c.gogItem)) return false;
    if (DarwinGadgetItem(c, t)) return false;
    if (Rd(t + 0x170) == c.item) return false;
    if (!Rd(t + 0x144)) return false;
    const DWORD eh = GameIsA((void*)t, 0, CI_ENEMY_H);
    if (eh) {
        *enemy = true;
        if (GameIsDead((void*)(eh + 0x5A0), 0, NULL)) return false;
        *verdict = VerdictOfH(eh);
        MTune tu;
        TuneGet(&tu);
        if (*verdict == VD_IMMUNE && !tu.lockImmune) { *immune = true; return false; }
        return true;
    }
    return g_gp.missileLockAny != 0;
}

static void Feed(const MCtx& c, int state) { // AimAt per lock, lock count, state, launch speed (the paint's tail 0x5BD9C3)
    for (int i = 0; i < g_s.n; i++) GameAimAt((void*)c.L, 0, g_s.lock[i].item, 1.0f);
    WD(c.L + 0x720, (DWORD)g_s.n);
    WD(c.L + 0x658, (DWORD)state);
    const float s = c.speed >= 1.0f && c.speed <= 200.0f ? c.speed : 30.0f;
    GameSetSpeed((void*)c.L, 0, 0, s);
}

// Lock upkeep: drop a lock whose handle does not resolve to its item, a dead enemy, and with inAim also one that left the
// aim (dot < 0.8). Every AimAt runs on the locks of an Upkeep of the same tick: the paint resolves each handle before
// its AimAt too (0x5BD9C3), as AimAt calls into the item's handler. Returns true when one went.
static bool Upkeep(const MCtx& c, bool inAim) {
    const float cone = (float)D(kConeD);
    const float* me = (const float*)(c.item + 0xE8);
    bool dropped = false;
    int k = 0;
    for (int i = 0; i < g_s.n; i++) {
        Lock& L = g_s.lock[i];
        const DWORD it = GameHandleItem(L.handle);
        bool keep = it != 0 && it == L.item;
        if (keep) {
            float v[3], l2 = 0.0f;
            for (int a = 0; a < 3; a++) { L.pos[a] = F(it + 0xE8 + 4 * a); v[a] = L.pos[a] - me[a]; l2 += v[a] * v[a]; }
            const float l = sqrtf(l2);
            if (inAim) keep = l > 1e-4f && (v[0] * c.dir[0] + v[1] * c.dir[1] + v[2] * c.dir[2]) / l >= cone;
        }
        if (keep && L.enemy) {
            const DWORD eh = GameIsA((void*)it, 0, CI_ENEMY_H);
            keep = eh && !GameIsDead((void*)(eh + 0x5A0), 0, NULL);
            if (keep) L.verdict = VerdictOfH(eh); // stun / transform / shield state changes it
        }
        if (keep) { if (k != i) g_s.lock[k] = L; k++; }
        else dropped = true;
    }
    g_s.n = k;
    return dropped;
}

// The 'this' handed to the picker 0x4DE590. With lock test 0 the picker and its sweep 0x4DE390 only store it for the
// test-guarded lock test 0x4DE1F0 (0x4DE78E / 0x4DE477), so the value matters only if that test is ever switched on; the
// RDV paint passes the result of 0x5B8400 unchecked. 0x5B8400 accepts only the exact class XMotorFunction_GPigCombat
// (class info 0x6FFC5C), which Darwin's motor list (h+0x4C0: count +0x10, array +0x14) does not hold; it holds
// XMotorFunction_GPigCombatStand (class info 0x70070C, parent 0x6FFC5C; the stock Stand modes run the picker on it with
// test 1). So the exact one is taken when present, else the first motor function whose class derives from GPigCombat.
// Classes are read without calls (ObjDerives; class info chain GPigCombatStand -> GPigCombat -> Aim -> XMotorFunction ->
// ... -> 0). Reads only; the caller runs inside TickSEH.
static const DWORD CI_GPIG_COMBAT = 0x006FFC5C;
static DWORD CombatFnOf(DWORD motors) {
    const DWORD exact = GameCombatFind((void*)motors, 0);
    if (exact) return exact;
    const int n = (int)Rd(motors + 0x10);
    const DWORD arr = Rd(motors + 0x14);
    if (n <= 0 || n > 256 || !arr) return 0;
    for (int i = 0; i < n; i++) {
        const DWORD fn = Rd(arr + 4 * i);
        if (fn && ObjDerives(fn, CI_GPIG_COMBAT) == 1) return fn;
    }
    return 0;
}

static void PaintStep(const MCtx& c) {
    const DWORD comb = CombatFnOf(c.h + 0x4C0);
    if (!comb) { Cancel(c, "no motor function of class GPigCombat (or derived) on Darwin"); return; }
    const float len = (float)D(kRayLenD), r = F(kPickRF);
    V4 org = {c.org[0], c.org[1], c.org[2], 0.0f};
    V4 dir = {c.dir[0] * len, c.dir[1] * len, c.dir[2] * len, 0.0f};
    float hit[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const DWORD tgt = GamePick((void*)comb, 0, org, dir, r, hit, 1, 0);
    if (Upkeep(c, true) && c.Lmode != kGadFire) ClearTargets(c.L); // the list holds only live locks (Feed re-adds them)
    const int maxL = c.maxLocks < c.ammo ? c.maxLocks : c.ammo;
    bool enemy = false, immune = false;
    int verdict = VD_NONE;
    const bool lockable = tgt && Lockable(c, tgt, &enemy, &verdict, &immune);
    if (tgt && !lockable) { // the pick found something that cannot be locked: one log line per new target, at most every 2 s
        static DWORD s_lastTgt, s_lastTick;
        const DWORD now = GetTickCount();
        if (tgt != s_lastTgt || now - s_lastTick >= 2000) {
            s_lastTgt = tgt;
            s_lastTick = now;
            char nm[48];
            LockName(tgt, nm, sizeof(nm));
            GPLog("missile: pick 0x%08X (%s) not lockable: %s", tgt, nm,
                  tgt == c.item ? "Darwin himself (the aim ray runs through him)"
                  : immune ? "immune to missiles (every hit deflects; locking such enemies is off)"
                  : enemy ? "a dead enemy"
                  : g_gp.missileLockAny ? "Darwin's own item, gadget or Mooch"
                                        : "not a living enemy (MissileLockAny = 0)");
        }
    }
    if (tgt && g_s.n < maxL && lockable) {
        const DWORD handle = Rd(tgt + 0x160);
        bool listed = !handle;
        for (int i = 0; i < g_s.n && !listed; i++) listed = g_s.lock[i].handle == handle;
        if (!listed && GameHandleItem(handle) == tgt) {
            Lock& L = g_s.lock[g_s.n++];
            memset(&L, 0, sizeof(L));
            L.handle = handle;
            L.item = tgt;
            L.enemy = enemy;
            L.verdict = verdict;
            for (int a = 0; a < 3; a++) L.pos[a] = F(tgt + 0xE8 + 4 * a);
            LockName(tgt, L.name, sizeof(L.name));
            const DWORD beep = LockBeepId();
            if (beep) GameBeep((void*)kSoundMgr, 0, beep, c.h, 1);
            Step(MM_INFO, false, "Missiles: lock %d/%d on %s (handle 0x%08X)%s%s", g_s.n, maxL, L.name, handle, verdict ? ": " : "",
                 VerdictText(verdict));
        }
    }
    Feed(c, 1);
    g_hud.hitOk = Fin(hit[0]) && Fin(hit[1]) && Fin(hit[2]);
    if (g_hud.hitOk) memcpy(g_hud.hit, hit, sizeof(g_hud.hit));
    HudSync();
}

static void LockNames(char* out, size_t cap) {
    out[0] = 0;
    for (int i = 0; i < g_s.n; i++) {
        if (i) strncat_s(out, cap, ", ", _TRUNCATE);
        strncat_s(out, cap, g_s.lock[i].name, _TRUNCATE);
    }
}

// Equip (OFF or LINGER, on a press that passed the gates): switch L on unless it is on, clear its fields, start painting.
static bool Equip(const MCtx& c, bool fromOff) {
    if (fromOff) {
        memset(&g_s, 0, sizeof(g_s));
        g_s.map = c.map; g_s.item = c.item; g_s.h = c.h; g_s.gs = c.gs; g_s.L = c.L; g_s.Lidx = c.Lidx;
        if (c.Lmode == kGadOff || c.Lmode == kGadHide) {
            if (const char* w = WeaponWhy(c, false)) {
                memset(&g_s, 0, sizeof(g_s));
                Step(MM_BAD, true, "Missiles refused: %s", w);
                return false;
            }
            if (Rd(VT_MM + 0xEC) != kFnActivate) { memset(&g_s, 0, sizeof(g_s)); Step(MM_BAD, true, "Missiles refused: launcher vtable slot +0xEC changed"); return false; }
            ((GVoid_t)kFnActivate)((void*)c.L, 0); // SetMode Show 0x61000048: the item appears, Active follows in ~0.18 s
            const DWORD m = GadMode(c.L);
            if (m != kGadShow && m != kGadOn) {
                memset(&g_s, 0, sizeof(g_s));
                Step(MM_BAD, true, "Missiles refused: the launcher did not switch on (mode 0x%08X)", m);
                return false;
            }
            g_s.owned = true;
            Step(MM_INFO, false, "Missiles: launcher 0x%08X equipped on joint 0x%08X (mode %s), helmet kept (Goggle %s)", c.L, c.Ljoint,
                 GadModeName(m), c.gog ? GadModeName(c.gogMode) : "not found");
        } else if (c.Lmode == kGadShow || c.Lmode == kGadOn) {
            g_s.owned = false;
            Step(MM_INFO, false, "Missiles: launcher 0x%08X already on (mode %s): used as found and left on afterwards", c.L, GadModeName(c.Lmode));
        } else {
            memset(&g_s, 0, sizeof(g_s));
            Step(MM_BAD, true, "Missiles refused: the launcher is busy (mode 0x%08X)", c.Lmode);
            return false;
        }
    }
    if (c.Lmode != kGadFire) { WD(c.L + 0x658, 0); WD(c.L + 0x720, 0); ClearTargets(c.L); }
    g_s.n = 0;
    g_s.written = false;
    g_s.t = 0.0f;
    g_s.state = MS_PAINT;
    return true;
}

static float TickSeconds() {
    float s = F(kTimeScale) * F(kFrameDt);
    if (!(s > 0.0f)) s = 0.0f;
    if (s > 0.1f) s = 0.1f;
    return s;
}

// ============================================================================================
// Deflect guard (TICK, flow 3; callers hold an SEH frame unless the name ends in SEH)
// ============================================================================================
static bool VolleyHandle(DWORD handle) {
    if (!handle) return false;
    for (int i = 0; i < g_nvh; i++) if (g_vh[i] == handle) return true;
    return false;
}
// A volley is on its way (the +0x658 = 2 write, and again when it left): the window opens for kGuardWindow seconds and
// the lock handles join the ring of volley targets.
static void GuardArm() {
    if (!DeflOk()) return;
    if (g_guardLeft <= 0.0f && !g_nMsl) memset(&g_gc, 0, sizeof(g_gc));
    g_guardLeft = kGuardWindow;
    for (int i = 0; i < g_s.n; i++) {
        const DWORD handle = g_s.lock[i].handle;
        if (!handle || VolleyHandle(handle)) continue;
        g_vh[g_vhPos] = handle;
        g_vhPos = (g_vhPos + 1) % kVolleyMax;
        if (g_nvh < kVolleyMax) g_nvh++;
    }
}
static void GuardReset() { // no engine calls: the missiles may be gone
    memset(g_msl, 0, sizeof(g_msl));
    g_nMsl = 0;
    g_guardLeft = 0.0f;
    g_nvh = g_vhPos = 0;
    memset(&g_gc, 0, sizeof(g_gc));
}

// One of Darwin's homing missiles of this walk (the caller checked: handler vt 0x7144C4, [h+4] == item, type 0x5200002C,
// item not deleted). Tracked when its owner is Darwin's item or its target is a volley handle. A deflect = the owner gone
// to 0 (Deflect 0x59A790 with clearOwner, the only owner clear of a Darwin template: its +0x664 age clear is 0); a bounce
// = the velocity reversed against the last walk. seen[i] = entry i belongs to a missile of this walk.
static void GuardOne(const MCtx& c, const MTune& t, DWORD h, DWORD item, bool* seen) {
    const DWORD owner = Rd(item + 0x150), tgt = Rd(h + 0x674), state = Rd(h + 0x644);
    const float age = F(h + 0x688);
    if (!Fin(age)) return;
    Msl* e = NULL;
    for (int i = 0; i < g_nMsl; i++)
        if (g_msl[i].h == h) { e = &g_msl[i]; break; }
    if (e && (e->item != item || age + 0.001f < e->age)) e->h = 0; // another missile at that address: checked as a new one
    if (!e || !e->h) {
        if (!((c.item && owner == c.item) || VolleyHandle(tgt))) return;
        if (!e) {
            if (g_nMsl >= kMslMax) return;
            e = &g_msl[g_nMsl++];
        }
        memset(e, 0, sizeof(*e));
        e->h = h;
        e->item = item;
        e->tgt = tgt;
        g_gc.tracked++;
    }
    seen[e - g_msl] = true;
    e->age = age;
    float v[3] = {0.0f, 0.0f, 0.0f};
    bool vOk = false;
    const DWORD phys = Rd(item + 0x148);
    if (phys && Rd(phys) == VT_MSL_PHYS) {
        for (int a = 0; a < 3; a++) v[a] = F(phys + 0xAC + 4 * a);
        vOk = Fin(v[0]) && Fin(v[1]) && Fin(v[2]);
    }
    if (!e->defl && owner == 0) {
        e->defl = true;
        e->ageDefl = age;
        e->bounces = 1;
        g_gc.deflected++;
        char nm[48] = "its target";
        const DWORD ti = tgt ? GameHandleItem(tgt) : 0;
        if (ti) LockName(ti, nm, sizeof(nm));
        GPLog("missile: deflected by %s (owner cleared; missile 0x%08X, homing state %u)", nm, h, state);
    } else if (e->defl && vOk && e->vOk && v[0] * e->v[0] + v[1] * e->v[1] + v[2] * e->v[2] < 0.0f) {
        e->bounces++;
    }
    memcpy(e->v, v, sizeof(e->v));
    e->vOk = vOk;
    if (!e->defl) return;
    const float since = age - e->ageDefl;
    const int need = t.deflBounces < 1 ? 1 : t.deflBounces;
    if (!e->released && (e->bounces >= need || since >= t.deflHoming)) {
        e->released = true;
        g_gc.released++;
        if (state >= 1 && state <= 3) { // the missile's own target drop (its update, 0x59B194)
            WD(h + 0x674, 0);
            WD(h + 0x644, 0);
        }
        GPLog("missile: released after %d bounce%s, %.2f s of deflects (missile 0x%08X: target dropped, it flies straight)", e->bounces,
              e->bounces == 1 ? "" : "s", since, h);
    }
    if (!e->expired && since >= t.deflLife) {
        e->expired = true;
        g_gc.expired++;
        const float life = F(h + 0x638);
        if (Fin(life) && life > age) *(volatile float*)(h + 0x688) = life; // its update expires it (vt+0x10C) in this frame
        GPLog("missile: expired after %.2f s of deflects (missile 0x%08X, lifetime %.1f s)", since, h, life);
    }
}

// The walk of UpdateGame's 0x46FD70 over XItemEnv 0x912AA8 ([env+0xA4] list: node = [list], item = node - 4, next node
// = [item+8]; deleted items, +0x10 & 0x10, skipped), at most kEnvNodeCap nodes. 1 = done, -1 = exception.
static int GuardSEH(const MCtx& c, float dt) {
    __try {
        MTune t;
        TuneGet(&t);
        if (g_guardLeft > 0.0f) g_guardLeft -= dt;
        bool seen[kMslMax];
        memset(seen, 0, sizeof(seen));
        const DWORD list = Rd(kEnv + 0xA4);
        DWORD node = list ? Rd(list) : 0;
        int nodes = 0;
        while (node && nodes < kEnvNodeCap) {
            nodes++;
            const DWORD item = node - 4;
            if (!(*(const volatile WORD*)(item + 0x10) & 0x10)) {
                const DWORD h = Rd(item + 0x144);
                if (h && Rd(h) == VT_MSL && Rd(h + 4) == item && Rd(h + 0x5FC) == kMslType) GuardOne(c, t, h, item, seen);
            }
            node = Rd(item + 8);
        }
        if (node && !g_capLogged) {
            g_capLogged = true;
            GPLog("missile: deflect guard: the item list holds more than %d items; the rest is not checked", kEnvNodeCap);
        }
        int k = 0;
        for (int i = 0; i < g_nMsl; i++)
            if (seen[i] && g_msl[i].h) {
                if (k != i) g_msl[k] = g_msl[i];
                k++;
            }
        g_nMsl = k;
        if (g_guardLeft <= 0.0f && !g_nMsl) { // window closed, nothing left to watch
            g_guardLeft = 0.0f;
            if (g_gc.deflected)
                Step(MM_INFO, false, "Missiles: %d of %d missiles deflected (%d released, %d expired)", g_gc.deflected, g_gc.tracked,
                     g_gc.released, g_gc.expired);
            memset(&g_gc, 0, sizeof(g_gc));
            g_nvh = g_vhPos = 0;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// ============================================================================================
// Sounds (TICK, flow 3; callers hold an SEH frame unless the name ends in SEH)
// ============================================================================================
// 1 = an RDV level bank is in the bank manager's list, loading or loaded (state 0..4), 0 = none, -1 = not readable this
// tick (no manager, disabled, an active count above 20, a list longer than 32 nodes). The audio thread owns the list;
// its nodes come from a pool that lives for the whole run, so a read that races a change gives one wrong answer at most
// (a decision needs kSndStable equal answers).
static int RdvBankSEH() {
    __try {
        const DWORD bm = Rd(kBankMgr);
        if (!bm || *(const volatile BYTE*)(bm + 0x35C) != 1) return -1;
        const int active = *(const volatile short*)(bm + 0x1E);
        if (active < 0 || active > 20) return -1;
        DWORD n = Rd(bm + 0x10);
        for (int i = 0; i < 32 && n; i++) {
            const DWORD bank = Rd(n + 0x18), st = Rd(n + 8);
            if ((bank == kRdvBank1 || bank == kRdvBank2) && st <= 4) return 1;
            n = Rd(n);
        }
        return n ? -1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The resident image of file 0x01060033 (reads only): the engine's sorted file info cache [0x90C478] (rows {hash, info*},
// ascending, count [0x90C474]; 0x6128C7 searches it the same way), info+0x20 = the hash, image = info+0x24 with "GEOM"
// and the hash at +0 / +4. 0 = not in the cache or not loaded.
static DWORD FxImage() {
    const DWORD arr = Rd(kInfoArr);
    const int cnt = (int)Rd(kInfoCnt);
    if (!arr || cnt <= 0 || cnt > 0x40000) return 0;
    int lo = 0, hi = cnt - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const DWORD hash = Rd(arr + 8 * mid);
        if (hash == kFxFile) {
            const DWORD info = Rd(arr + 8 * mid + 4);
            if (!info || Rd(info + 0x20) != kFxFile) return 0;
            const DWORD geo = Rd(info + 0x24);
            return geo && Rd(geo) == kGeoMagic && Rd(geo + 4) == kFxFile ? geo : 0;
        }
        if (hash < kFxFile) lo = mid + 1;
        else hi = mid - 1;
    }
    return 0;
}
// The resident animscript hash of image geo (reads only; 0x415D40): list at geo+0x68 = word count, i32 rel at +0x6C,
// rows of 16 bytes at geo+0x6C+rel {hash, word, word, offset, script}; the script must be geo + its offset. 0 = none.
static DWORD FxScript(DWORD geo, DWORD hash) {
    const int n = *(const volatile short*)(geo + 0x68);
    const int rel = (int)Rd(geo + 0x6C);
    if (n <= 0 || n > 4096 || rel <= 0 || rel > 0x1000000) return 0;
    const DWORD rows = geo + 0x6C + (DWORD)rel;
    for (int i = 0; i < n; i++) {
        const DWORD r = rows + 16 * i;
        if (Rd(r) != hash) continue;
        const DWORD off = Rd(r + 8), rt = Rd(r + 0xC);
        return off && off < 0x4000000 && rt == geo + off ? rt : 0;
    }
    return 0;
}
// The sound command at rt+off (handler 0x6318A4): kind 0x05, size 0x24, one id (byte +0x14), id at +0x20 equal to the
// game's id, the last substitute or want. Writes want when it differs. 1 = holds want, 0 = holds another id (left
// alone), -1 = no such command.
static int FxCmdSet(DWORD rt, DWORD off, DWORD stock, DWORD last, DWORD want) {
    if (!rt) return -1;
    const DWORD cmd = rt + off;
    const volatile BYTE* b = (const volatile BYTE*)cmd;
    if (b[0] != 0x05 || b[1] != 0x24 || b[0x14] != 1) return -1;
    const DWORD cur = Rd(cmd + 0x20);
    if (cur == want) return 1;
    if (cur != stock && !(last && cur == last)) return 0;
    WD(cmd + 0x20, want);
    return 1;
}
// Explosion (both effect scripts) and model sound (only with a tuned flight id) of the resident file, resolved again on
// every pass. sub = substitutes wanted.
static void FxPass(bool sub, const MTune& t) {
    g_sndBoomFound = g_sndBoomSet = g_sndFlightSet = 0;
    const DWORD geo = FxImage();
    if (!geo) return;
    const DWORD boom = sub && SndIdOk(t.sndBoom) ? t.sndBoom : kSndBoomStock;
    const DWORD flight = sub && SndIdOk(t.sndFlight) ? t.sndFlight : kSndModelStock;
    const DWORD scr[2] = {FxScript(geo, kScrBoom1), FxScript(geo, kScrBoom2)};
    for (int i = 0; i < 2; i++) {
        const int r = FxCmdSet(scr[i], kCmdBoom, kSndBoomStock, g_sndBoomLast, boom);
        if (r >= 0) g_sndBoomFound++;
        if (r == 1) g_sndBoomSet++;
    }
    if (boom != kSndBoomStock && g_sndBoomSet) g_sndBoomLast = boom;
    const int r = FxCmdSet(FxScript(geo, kScrModel), kCmdModel, kSndModelStock, g_sndFlightLast, flight);
    g_sndFlightSet = r == 1 && flight != kSndModelStock;
    if (flight != kSndModelStock && r == 1) g_sndFlightLast = flight;
}
// Fire sound L+0x680 (Fire 0x59EF3D plays it): the tuned stand-in id while stand-ins are in use (sub), else the game's id;
// only over the game's id or this file's last substitute.
static void FireIdSet(const MCtx& c, bool sub, const MTune& t) {
    if (!c.L || Rd(c.L) != VT_MM) return;
    const DWORD want = sub && SndIdOk(t.sndFire) ? t.sndFire : kSndFireStock;
    const DWORD cur = Rd(c.L + 0x680);
    if (cur == want || (cur != kSndFireStock && !(g_sndFireLast && cur == g_sndFireLast))) return;
    WD(c.L + 0x680, want);
    if (want != kSndFireStock) g_sndFireLast = want;
}
static void SndMapReset(DWORD map) {
    g_sndMap = map;
    g_sndDecision = g_sndRaw = -1;
    g_sndRun = g_sndPoll = g_sndLog = 0;
    g_sndSub = -1;
    g_sndBoomSet = g_sndBoomFound = g_sndFlightSet = 0;
}
// 1 = done, -1 = exception.
static int SoundSEH(const MCtx& c) {
    __try {
        if (c.map != g_sndMap) SndMapReset(c.map);
        const int raw = RdvBankSEH();
        if (raw >= 0) {
            if (raw == g_sndRaw) { if (g_sndRun < kSndStable) g_sndRun++; }
            else { g_sndRaw = raw; g_sndRun = 1; }
        }
        bool changed = false;
        if (g_sndRaw >= 0 && g_sndRun >= kSndStable && g_sndRaw != g_sndDecision) {
            g_sndDecision = g_sndRaw;
            changed = true;
        }
        if (g_sndDecision < 0) return 1;
        MTune t;
        TuneGet(&t);
        const bool sub = SubWanted(t); // stand-ins, or the game's ids (RDV bank, graft installed, mode off)
        const bool subChanged = g_sndSub >= 0 && (g_sndSub != 0) != sub;
        g_sndSub = sub ? 1 : 0;
        FireIdSet(c, sub, t);
        if (changed || subChanged || ++g_sndPoll >= kSndPoll) {
            g_sndPoll = 0;
            FxPass(sub, t);
        }
        if (changed || subChanged) {
            if (g_sndDecision) GPLog("missile: sounds: RDV bank loaded: the game's missile sounds");
            else if (!sub && GPSndGraftActive()) GPLog("missile: sounds: no RDV bank: the game's missile sounds from the speech-bank graft");
            else if (!sub) GPLog("missile: sounds: no RDV bank; MissileSounds off: the game's ids (silent on this map)");
            else
                GPLog("missile: sounds: no RDV bank, %s: lock 0x%08X, fire 0x%08X, explosion 0x%08X, flight 0x%08X (effect scripts %s)",
                      t.soundMode == GPMSND_GRAFT ? "graft not installed, stand-ins" : "stand-ins", SndIdOk(t.sndLock) ? t.sndLock : 0,
                      SndIdOk(t.sndFire) ? t.sndFire : kSndFireStock, SndIdOk(t.sndBoom) ? t.sndBoom : kSndBoomStock,
                      SndIdOk(t.sndFlight) ? t.sndFlight : kSndModelStock, g_sndBoomFound ? "resident" : "not resident yet");
        }
        if (g_sndBoomFound && !(g_sndLog & 2)) {
            g_sndLog |= 2;
            GPLog("missile: sounds: explosion id 0x%08X in %d of %d effect scripts of file 0x01060033",
                  sub && SndIdOk(t.sndBoom) ? t.sndBoom : kSndBoomStock, g_sndBoomSet, g_sndBoomFound);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Deflect guard and sounds, after the session's tick (own reads, own SEH frames).
static void SideTick() {
    MCtx c;
    if (ReadSEH(&c) < 0 || c.flow != 3) return;
    if ((g_guardLeft > 0.0f || g_nMsl > 0) && DeflOk() && GuardSEH(c, TickSeconds()) < 0) {
        GuardReset();
        GPLogNow("missile: the deflect guard raised an exception: its table is cleared");
    }
    if (!g_sndFault && SndOk() && SoundSEH(c) < 0) {
        g_sndFault = true;
        GPLogNow("missile: the sound step raised an exception: sounds stay as they are until the next map");
    }
}

// FIRE (after a release with locks). The shot is written once: in the release tick, or in the first tick the ammo mirror
// +0x67C is synced. Then each tick: fired (the cooldown dropped: 0x59EF30 resets it, or the ammo went down) -> LINGER;
// else the locks are aimed again (a wall bounce clears the list, 0x59EF80, and the next Active update retries); no shot
// within kFireWait -> fields back, LINGER. why = this tick's gate verdict: a failing gate cancels a shot that has not left.
// Outside the Fire mode every tick first keeps only the live locks (Upkeep without the aim test: a released lock stays when
// Darwin turns); when one went the list is rebuilt from the rest (+0x720 = their count), and with none left nothing fires.
static void FireStep(const MCtx& c, const char* why) {
    if (g_s.written) {
        const bool fired = c.cd < g_s.lastCd || (c.ammoFound && c.ammo < g_s.a0);
        g_s.lastCd = c.cd;
        if (fired) {
            GuardArm(); // the window runs from the shot
            Step(MM_GOOD, false, "Missiles: fired %d at %s (ammo %d -> %d)", g_s.n0, g_s.names, g_s.a0, c.ammo);
            g_hud.firedT = GetTickCount();
            g_hud.firedN = g_s.n0;
            ToLinger();
            return;
        }
    }
    if (why) { Cancel(c, why); return; }
    bool dropped = false;
    if (c.Lmode != kGadFire && Upkeep(c, false)) {
        dropped = true;
        if (!g_s.n) {
            ResetFields(c);
            Step(MM_WARN, true, "Missiles: not fired (no locked target is left)");
            ToLinger();
            return;
        }
        ClearTargets(c.L); // Feed below re-adds the live locks
        g_s.n0 = g_s.n;
        LockNames(g_s.names, sizeof(g_s.names));
        HudSync();
    }
    if (!g_s.written) {
        if (c.s67C >= 1 && c.Litem && (c.Lmode == kGadShow || c.Lmode == kGadOn)) {
            g_s.lastCd = c.cd;
            Feed(c, 2); // L's Active update fires later in this frame (a Show-mode L keeps the 2 until it is Active)
            g_s.written = true;
            GuardArm();
            return;
        }
        if (c.s67C == 0) { // synced and empty
            ResetFields(c);
            Step(MM_WARN, true, "Missiles: not fired (the launcher has no ammo, +0x67C = 0)");
            ToLinger();
            return;
        }
    } else if (c.Lmode != kGadFire) {
        if (dropped) Feed(c, 2); // the rebuilt list and its count
        else for (int i = 0; i < g_s.n; i++) GameAimAt((void*)c.L, 0, g_s.lock[i].item, 1.0f);
    }
    g_s.t += TickSeconds();
    if (g_s.t > kFireWait) {
        ResetFields(c);
        Step(MM_WARN, true, "Missiles: not fired within %.1f s (launcher %s, +0x67C %d, cooldown %.2f / %.2f)", kFireWait, GadModeName(c.Lmode),
             c.s67C, c.cd, F(c.L + 0x684));
        ToLinger();
    }
}

static void Release(const MCtx& c) {
    Upkeep(c, true);
    if (g_s.n > 0 && (c.Lmode == kGadShow || c.Lmode == kGadOn) && c.Litem && c.ammo > 0) {
        g_s.a0 = c.ammo;
        g_s.n0 = g_s.n;
        LockNames(g_s.names, sizeof(g_s.names));
        g_s.state = MS_FIRE;
        g_s.t = 0.0f;
        g_s.written = false;
        ClearTargets(c.L); // Feed re-adds exactly the live locks
        FireStep(c, NULL);
        HudSync();
        return;
    }
    ResetFields(c);
    if (g_s.n == 0) Note(MM_INFO, false, "Missiles: released without a lock: nothing fired");
    else Step(MM_WARN, false, "Missiles: not fired (launcher %s, item 0x%08X, ammo %d)", GadModeName(c.Lmode), c.Litem, c.ammo);
    ToLinger();
}

// "+50 missile ammo". AddItem 0x49D430 (count, max, absCount, absMax): a new item gets count = 50, max = max(50, 100); an
// existing one max := max(its max, 100) and count += 50, clamped to the max (0x49D4D2).
static void AmmoGrant() {
    if (!Rd(kInvDefs) || !Rd(kInvDefCount)) { Step(MM_WARN, true, "Missiles: ammo not given (inventory definitions not loaded)"); return; }
    DWORD e = FindInvItem(kAmmoMissile);
    const int c0 = e ? (int)Rd(e + 0x0C) : 0, m0 = e ? (int)Rd(e + 0x10) : 0;
    if (!e) GameAddItem((void*)kInv, 0, kAmmoMissile, kAmmoGive, kAmmoMax, 1, 1);
    else GameAddItem((void*)kInv, 0, kAmmoMissile, kAmmoGive, m0 > kAmmoMax ? m0 : kAmmoMax, 0, 1);
    e = FindInvItem(kAmmoMissile);
    if (!e) { Step(MM_WARN, true, "Missiles: ammo 0x40130008 not added (no inventory definition)"); return; }
    Step(MM_INFO, false, "Missiles: ammo 0x40130008 %d -> %d (max %d)", c0, (int)Rd(e + 0x0C), (int)Rd(e + 0x10));
}

static void EndSession() { memset(&g_s, 0, sizeof(g_s)); HudSync(); }

static void ProcessReqs(const MCtx& c) {
    if (g_reqAmmo) {
        g_reqAmmo = false;
        const int src = GPObjLogSource(g_reqMcp ? 1 : 0);
        if (c.flow == 3) AmmoGrant();
        GPObjLogSource(src);
    }
    if (g_reqCancel) { // Player tab "Cancel" (TickBody has dropped the assistant's hold already)
        g_reqCancel = false;
        if (g_s.state == MS_PAINT || (g_s.state == MS_FIRE && c.Lmode != kGadFire)) Cancel(c, "Cancel in the Player tab: nothing fired");
        else if (g_s.state == MS_FIRE) Note(MM_WARN, true, "Missiles: the volley is leaving: nothing to cancel");
        else Note(MM_INFO, true, "Missiles: nothing to cancel");
    }
    if (g_reqAway) {
        g_reqAway = false;
        if (g_s.state == MS_PAINT || g_s.state == MS_FIRE) Note(MM_WARN, true, "Missiles: busy painting / firing: release the key first");
        else if (g_s.state == MS_OFF || !g_s.owned) Note(MM_INFO, true, "Missiles: this feature did not switch the launcher on");
        else if (!LValid(c)) Note(MM_WARN, true, "Missiles: the launcher changed: nothing put away");
        else if (PutAway(c)) { Step(MM_INFO, false, "Missiles: launcher put away"); EndSession(); }
        else Note(MM_WARN, true, "Missiles: the launcher is not active (mode %s)", GadModeName(c.Lmode));
    }
}

// The real key: game window in front, menu closed, overlay not latched off. *blocked = one of those holds the key up.
// A keyboard key counts only while the WndProc matched its press to the missile slot (GPHotkeyMissileHeld): a hotkey
// with Ctrl / Shift / Alt on the same key (Ctrl+Insert = Pin next to MissileKey = Insert) wins that match and leaves
// the missiles alone. Mouse 4 / Mouse 5 have no key messages and no other slot: the button state alone.
static bool KeyHeld(bool* blocked) {
    const int vk = g_gp.missileKey & GPHK_VKMASK;
    *blocked = g_gpOpen || g_gpFault || !g_gpWnd || GetForegroundWindow() != g_gpWnd;
    if (!vk || *blocked) return false;
    if (vk != 0x05 && vk != 0x06 && !GPHotkeyMissileHeld()) return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0; // the proxy's own import: the real state (only the game's IAT is hooked)
}

// A press that passed the gates from OFF (or a LINGER whose launcher went off): equip, then the first paint step.
static void StartPaint(bool mcp) {
    MCtx c;
    if (ReadSEH(&c) != 1) return;
    if (!Equip(c, true)) return;
    g_s.mcp = mcp;
    MCtx c2; // after Activate: the launcher's mode and item
    if (ReadSEH(&c2) == 1) PaintStep(c2);
}

static void TickBody() {
    MCtx c;
    const int rc = ReadSEH(&c);
    if (rc < 0) return;
    // The assistant's hold ends without a release (mcpEnd): an assistant session painting then cancels, nothing fires.
    // mcpOff: the kill switch is on for an assistant session (also after its on:false): its shot is not written / sent.
    const bool actionsOn = GPRpcActionsOn();
    const char* mcpEnd = NULL;
    if (g_mcpHold) {
        if (!actionsOn) mcpEnd = "[MCP] Server / AllowActions is off";
        else if (g_reqCancel) mcpEnd = "Cancel in the Player tab";
        else if (GetTickCount() - g_mcpHoldT > kMcpHoldMs) mcpEnd = "no missiles.hold call for 5 s";
        if (mcpEnd) { g_mcpHold = false; Note(MM_INFO, false, "Missiles: [MCP] hold dropped (%s): nothing fires", mcpEnd); }
    }
    const bool mcpOff = g_s.mcp && !actionsOn;
    bool blocked = false;
    const bool real = KeyHeld(&blocked);
    const bool down = real || g_mcpHold;
    const bool press = down && !g_wasDown;
    g_wasDown = down;
    if (g_s.state != MS_OFF) {
        if (rc != 1 || c.map != g_s.map || c.item != g_s.item || c.h != g_s.h || c.gs != g_s.gs || c.L != g_s.L) { Forget("Darwin's objects changed"); return; }
        if (c.rdv) { Forget("the RDV uses the launcher"); return; }
    }
    ProcessReqs(c);
    if (press && g_s.state == MS_LINGER) g_s.mcp = !real;
    const int src = GPObjLogSource(press && g_s.state == MS_OFF ? (real ? 0 : 1) : g_s.mcp ? 1 : 0);
    char gb[200];
    const char* why = rc == 1 ? GateWhy(c, gb, sizeof(gb)) : "Darwin not found";
    // weapon guard: while this session has the launcher on (not mid-volley), it must never be the weapon / first gadget
    if ((g_s.state == MS_PAINT || g_s.state == MS_LINGER) && (c.Lmode == kGadShow || c.Lmode == kGadOn)) {
        if (const char* w = WeaponWhy(c, true)) {
            ResetFields(c);
            const bool away = PutAway(c);
            Step(MM_WARN, true, "Missiles: %s: %s", w, away ? "launcher put away" : "session ended (the launcher is not this feature's)");
            EndSession();
            GPObjLogSource(src);
            return;
        }
    }
    switch (g_s.state) {
    case MS_OFF:
        if (!press) break;
        if (why) { Step(MM_BAD, true, "Missiles refused: %s", why); break; }
        if (c.ammo <= 0) { Step(MM_BAD, true, "Missiles refused: no missile ammo (inventory 0x40130008 = 0; Player tab: +50 missile ammo)"); break; }
        StartPaint(!real);
        break;
    case MS_PAINT:
        if (why) { Cancel(c, why); break; }
        if (c.Lmode != kGadShow && c.Lmode != kGadOn) { Cancel(c, "the game put the launcher away"); break; }
        if (g_s.mcp && (mcpEnd || mcpOff)) { Cancel(c, mcpEnd ? mcpEnd : "[MCP] Server / AllowActions is off"); break; }
        if (down) PaintStep(c);
        else if (blocked && !g_s.mcp) Cancel(c, "menu opened or game window in the background: nothing fired");
        else Release(c);
        break;
    case MS_FIRE: // presses are ignored until the volley left or timed out; a volley in the Fire mode is not stopped
        FireStep(c, why ? why : mcpOff && c.Lmode != kGadFire ? "[MCP] Server / AllowActions is off" : NULL);
        break;
    case MS_LINGER:
        if (press) {
            if (why) { Step(MM_BAD, true, "Missiles refused: %s", why); break; }
            if (c.ammo <= 0) { Step(MM_BAD, true, "Missiles refused: no missile ammo (inventory 0x40130008 = 0)"); break; }
            if (c.Lmode != kGadShow && c.Lmode != kGadOn) { EndSession(); StartPaint(!real); break; } // the game switched it off
            Equip(c, false);
            PaintStep(c);
            break;
        }
        g_s.t += TickSeconds();
        if (g_s.t > kLinger && !why) { // with the gates failing (cutscene, Mooch, death) the launcher waits for them
            if (g_s.owned && PutAway(c)) Step(MM_INFO, false, "Missiles: launcher put away (%.0f s after the last use)", kLinger);
            EndSession();
        }
        break;
    }
    GPObjLogSource(src);
    g_hud.ammo = c.ammo;
    g_hud.maxLocks = c.maxLocks;
}

static int TickSEH() {
    __try {
        TickBody();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ============================================================================================
// Entry points
// ============================================================================================
void GPMissileTick() { // GPPlayerTick body after GPRdvTick (flow 3, main thread)
    if (!g_gpActive || !SigsOk()) return;
    if (TickSEH()) {
        g_faults = 0;
    } else {
        GPObjLogSource(-1);
        if (++g_faults >= 3 && g_s.state != MS_OFF) {
            memset(&g_s, 0, sizeof(g_s));
            g_mcpHold = false;
            HudSync();
            Note(MM_BAD, true, "Missiles: stopped after repeated errors (the launcher stays as the game has it)");
        } else {
            GPLogNow("missile: the missiles tick raised an exception");
        }
    }
    SideTick();
}

void GPMissileFrame() { // GPPlayerFrame (Present, main thread): level change -> session and MCP hold dropped
    if (!g_gpActive) return;
    const int flow = GameFlowId();
    const DWORD map = Rd(kMapHash);
    const bool levelChange = FlowLeavesLevel(flow) || (g_lastMap && map != g_lastMap);
    g_lastMap = map;
    if (levelChange || flow == 5 || flow == 8) { // 5 / 8: the engine teleports the player
        if (g_mcpHold) { g_mcpHold = false; Note(MM_INFO, false, "Missiles: [MCP] hold dropped (level change or engine teleport)"); }
        g_reqAmmo = g_reqAway = g_reqCancel = false;
    }
    if (levelChange && g_s.state != MS_OFF) Forget("level change or reload"); // the load rebuilds Darwin
    if (levelChange) { // the load deletes the missiles and may reload the effects file: no writes until re-read
        GuardReset();
        SndMapReset(0);
        g_sndFault = false;
    }
    MTune t;
    TuneGet(&t);
    GPSndGraftFrame(t.soundMode == GPMSND_GRAFT); // every flow: builds in the front end, removes / re-installs anywhere
}

const char* GPMissileBlockWhy() { // Drive RDV attach gate (GPPlayerRdvGate)
    if (g_s.state == MS_PAINT) return "missiles on foot are painting targets: release the missile key first";
    if (g_s.state == MS_FIRE) return "missiles on foot are firing: wait for the volley";
    return NULL;
}

// Gate of a press from the UI / MCP side (reads only). NULL = a press would start painting.
static const char* PressWhy(char* buf, size_t cap) {
    if (!g_gpActive) return "GPigMAN is not active";
    if (!SigsOk()) return g_sigWhy;
    if (g_s.state == MS_FIRE) return "firing: wait for the volley";
    MCtx c;
    const int rc = ReadSEH(&c);
    if (rc != 1) return rc < 0 ? "player unreadable" : "Darwin not found";
    if (const char* w = GateWhy(c, buf, cap)) return w;
    if (g_s.state == MS_PAINT) return NULL;
    if (c.ammo <= 0) return "no missile ammo (inventory 0x40130008 = 0)";
    return NULL;
}

const char* GPMissileHold(bool on, bool dryRun, bool* holding) {
    static char buf[200];
    if (holding) *holding = g_mcpHold;
    if (GetCurrentThreadId() != g_mainTid) return "not on the main thread";
    if (!on) {
        if (!dryRun && g_mcpHold) {
            g_mcpHold = false;
            if (g_s.state == MS_PAINT)
                Note(MM_INFO, false, "Missiles: [MCP] hold released (%d lock%s): the next game tick fires at them", g_s.n, g_s.n == 1 ? "" : "s");
            else Note(MM_INFO, false, "Missiles: [MCP] hold released (state %s): no new volley", kStateName[g_s.state >= 0 && g_s.state <= MS_LINGER ? g_s.state : 0]);
        }
        return NULL;
    }
    char gb[200];
    const char* why = PressWhy(gb, sizeof(gb));
    if (why) { strncpy_s(buf, sizeof(buf), why, _TRUNCATE); return buf; }
    if (dryRun) return NULL;
    if (!g_mcpHold) Note(MM_INFO, false, "Missiles: [MCP] hold set (the next game ticks paint; dropped without firing after %u s without a call)", kMcpHoldMs / 1000);
    g_mcpHold = true;
    g_mcpHoldT = GetTickCount();
    return NULL;
}

const char* GPMissileAmmoRequest(bool mcp) {
    if (!g_gpActive) return "GPigMAN is not active";
    if (!SigsOk()) return g_sigWhy;
    if (GameFlowId() != 3) return "only while playing (game flow 3)";
    g_reqAmmo = true;
    g_reqMcp = mcp;
    return NULL;
}

void GPMissileGetView(GPMissileView* v) {
    memset(v, 0, sizeof(*v));
    v->sigsOk = g_gpActive && SigsOk();
    v->state = kStateName[g_s.state >= 0 && g_s.state <= MS_LINGER ? g_s.state : 0];
    v->mcpHold = g_mcpHold;
    v->owned = g_s.owned;
    v->locks = g_s.n;
    for (int i = 0; i < g_s.n && i < kMaxLocks; i++) {
        v->lock[i].handle = g_s.lock[i].handle;
        v->lock[i].item = g_s.lock[i].item;
        memcpy(v->lock[i].pos, g_s.lock[i].pos, sizeof(v->lock[i].pos));
        v->lock[i].enemy = g_s.lock[i].enemy;
        strncpy_s(v->lock[i].name, sizeof(v->lock[i].name), g_s.lock[i].name, _TRUNCATE);
    }
    v->keyCode = g_gp.missileKey;
    GPHotkeyName(g_gp.missileKey, v->keyName, sizeof(v->keyName));
    v->lockAny = g_gp.missileLockAny != 0;
    strncpy_s(v->last, sizeof(v->last), g_msg, _TRUNCATE);
    MCtx c;
    v->read = ReadSEH(&c) == 1;
    if (v->read) {
        v->ammo = c.ammo; v->ammoMax = c.ammoMax; v->maxLocks = c.maxLocks; v->firstActive = c.firstActive; v->launcherIdx = c.Lidx;
        v->launcher = c.L; v->lMode = c.Lmode; v->lPrevMode = c.Lprev; v->lItem = c.Litem; v->lJoint = c.Ljoint;
        v->s658 = c.s658; v->s67C = c.s67C; v->s720 = c.s720; v->s754 = c.s754; v->cooldown = c.cd;
        v->goggle = c.gog; v->gMode = c.gogMode; v->gItem = c.gogItem;
    }
    char gb[200];
    const char* why = PressWhy(gb, sizeof(gb));
    if (why) strncpy_s(v->why, sizeof(v->why), why, _TRUNCATE);
}

// Readouts of the lock verdicts, the deflect guard and the sounds (main thread; this file's state only, no game reads).
const char* GPMissileLockVerdict(int i) { // "" = none
    return i >= 0 && i < g_s.n && i < kMaxLocks ? VerdictText(g_s.lock[i].verdict) : "";
}
// windowLeft = seconds the guard keeps walking after the last volley; watched = missiles in its table; the counts run
// since the window opened. Returns false when its signatures did not match (all zero).
bool GPMissileDeflectStats(float* windowLeft, int* watched, int* tracked, int* deflected, int* released, int* expired) {
    const bool ok = g_gpActive && DeflOk();
    *windowLeft = ok && g_guardLeft > 0.0f ? g_guardLeft : 0.0f;
    *watched = ok ? g_nMsl : 0;
    *tracked = ok ? g_gc.tracked : 0;
    *deflected = ok ? g_gc.deflected : 0;
    *released = ok ? g_gc.released : 0;
    *expired = ok ? g_gc.expired : 0;
    return ok;
}
// Sounds on this map (GPMissileSoundView, gpig_internal.h): mode, RDV bank decision, graft installed, stand-ins in use, the
// ids that play (lock 0 = no beep), the effect-script commands of the last pass. Returns false when the sound signatures
// did not match or the sound step stopped (ids then as the game has them).
bool GPMissileSoundGet(GPMissileSoundView* v) {
    memset(v, 0, sizeof(*v));
    MTune t;
    TuneGet(&t);
    const bool ok = g_gpActive && SndOk() && !g_sndFault;
    const bool sub = ok && SubWanted(t);
    v->ok = ok;
    v->mode = t.soundMode;
    v->rdvBank = ok ? g_sndDecision : -1;
    v->graftActive = GPSndGraftActive();
    v->standins = sub;
    v->lock = ok ? LockBeepId() : kBeepId;
    v->fire = sub && SndIdOk(t.sndFire) ? t.sndFire : kSndFireStock;
    v->boom = sub && SndIdOk(t.sndBoom) ? t.sndBoom : kSndBoomStock;
    v->flight = sub && SndIdOk(t.sndFlight) ? t.sndFlight : kSndModelStock;
    v->scriptsSet = ok ? g_sndBoomSet : 0;
    v->scriptsFound = ok ? g_sndBoomFound : 0;
    return ok;
}

// Tuning rows (Settings, main thread): the stored values (TuneGet clamps the deflect times against each other).
double GPMissileTuneGet(int key) {
    if (!g_mtLoaded) TuneLoad();
    switch (key) {
    case GPMT_LOCK_IMMUNE: return g_mt.lockImmune ? 1.0 : 0.0;
    case GPMT_DEFL_BOUNCES: return g_mt.deflBounces;
    case GPMT_DEFL_HOMING: return g_mt.deflHoming;
    case GPMT_DEFL_LIFE: return g_mt.deflLife;
    case GPMT_SOUNDS: return g_mt.soundMode;
    case GPMT_SND_LOCK: return g_mt.sndLock;
    case GPMT_SND_FIRE: return g_mt.sndFire;
    case GPMT_SND_BOOM: return g_mt.sndBoom;
    case GPMT_SND_FLIGHT: return g_mt.sndFlight;
    }
    return 0.0;
}
const char* GPMissileTuneSet(int key, double v) {
    if (!g_mtLoaded) TuneLoad();
    if (!(v == v)) return "not a number";
    switch (key) {
    case GPMT_LOCK_IMMUNE: g_mt.lockImmune = v != 0; return NULL;
    case GPMT_DEFL_BOUNCES:
        if (v < 0 || v > 20) return "0 .. 20";
        g_mt.deflBounces = (int)v;
        return NULL;
    case GPMT_DEFL_HOMING:
        if (v < 0.1 || v > 10.0) return "0.1 .. 10 s";
        g_mt.deflHoming = (float)v;
        return NULL;
    case GPMT_DEFL_LIFE:
        if (v < 0.2 || v > 15.0) return "0.2 .. 15 s";
        g_mt.deflLife = (float)v;
        return NULL;
    case GPMT_SOUNDS: {
        const int m = v >= 0.0 && v <= 2.0 ? (int)v : -1;
        if (m < 0 || (double)m != v) return "off (0), standin (1) or graft (2)";
        g_mt.soundMode = m;
        return NULL;
    }
    case GPMT_SND_LOCK: case GPMT_SND_FIRE: case GPMT_SND_BOOM: case GPMT_SND_FLIGHT: {
        if (v < 0 || v > 4294967295.0) return "0 or an sfx id 0x2D7xxxxx";
        const DWORD id = (DWORD)v;
        if (id && !SndIdOk(id)) return "0 or an sfx id 0x2D7xxxxx (class 7: sfx)";
        DWORD* const dst = key == GPMT_SND_LOCK ? &g_mt.sndLock : key == GPMT_SND_FIRE ? &g_mt.sndFire : key == GPMT_SND_BOOM ? &g_mt.sndBoom : &g_mt.sndFlight;
        *dst = id;
        return NULL;
    }
    }
    return "unknown missile tuning key";
}

// ============================================================================================
// HUD (closed menu included: background draw list; positions from the TICK snapshot, no handle lookups here)
// ============================================================================================
static const DWORD kCamItem = 0x00915750, kDisplay = 0x0099B5EC, VT_CAMH = 0x0070B7EC; // = gpig_highlight.cpp (GF_HL_BOX)
struct WorldCam { float vp[16], dispW, dispH, orgX, orgY; };
// The world camera's view-projection snapshot [[0x915750]+0x144]+0x9FC (row-major, clip = [x y z 1] * vp), the same reads
// and stale-copy guard as the focus highlight (gpig_highlight.cpp); its sites belong to the GF_HL_BOX signatures.
static int CaptureWorldCamSEH(WorldCam* c) {
    __try {
        if (*(const volatile BYTE*)0x00912596 || *(const volatile BYTE*)0x00912518) return 0; // the world is not drawn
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
static bool Project(const WorldCam& c, const float* p, float W, float H, ImVec2* out) {
    const float* m = c.vp;
    const float x = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12], y = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13],
                w = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
    if (!(w > 0.05f)) return false;
    *out = ImVec2((x / w - c.orgX) * W / c.dispW, (y / w - c.orgY) * H / c.dispH);
    return Fin(out->x) && Fin(out->y) && out->x > -W && out->x < 2.0f * W && out->y > -H && out->y < 2.0f * H;
}

// The HUD shows while painting / firing and for kFireShowMs after a volley; the "ready" wait after a use (the launcher
// on until it is put away) draws nothing.
bool GPMissileWantsFrame() {
    if (!g_gpActive || g_gpFault) return false;
    const bool flash = GetTickCount() - g_hud.firedT < kFireShowMs;
    if (g_hud.state != MS_PAINT && g_hud.state != MS_FIRE && !flash) return false;
    const int f = GameFlowId();
    return f == 3 || f == 4;
}

void GPMissileDraw(float bbW, float bbH) {
    if (!GPMissileWantsFrame()) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    const float W = bbW > 0.0f ? bbW : ds.x, H = bbH > 0.0f ? bbH : ds.y;
    if (!(W > 0.0f && H > 0.0f)) return;
    const float sc = GPOverlayScaleNow();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImU32 ring = IM_COL32(255, 96, 64, 235), shade = IM_COL32(0, 0, 0, 150), aim = IM_COL32(255, 220, 120, 220);
    const ImU32 deflC = IM_COL32(255, 210, 90, 240); // lock label with a verdict (deflect, stun only, no damage)
    const bool markers = GPFeatureOk(GF_HL_BOX);
    WorldCam cam;
    memset(&cam, 0, sizeof(cam));
    const bool camOk = markers && CaptureWorldCamSEH(&cam) == 1;
    if (camOk) {
        for (int i = 0; i < g_hud.n && i < kMaxLocks; i++) {
            ImVec2 p;
            if (!Project(cam, g_hud.pos[i], W, H, &p)) continue;
            const float r = 14.0f * sc;
            dl->AddCircle(p, r + 1.5f * sc, shade, 24, 4.0f * sc);
            dl->AddCircle(p, r, ring, 24, 2.0f * sc);
            char t[48];
            const int vd = g_hud.verdict[i];
            _snprintf_s(t, sizeof(t), _TRUNCATE, "%d%s%s", i + 1, vd ? "  " : "", VerdictText(vd));
            dl->AddText(ImVec2(p.x + r + 3.0f * sc, p.y - r), vd ? deflC : ring, t);
        }
        if (g_hud.state == MS_PAINT) {
            ImVec2 p(W * 0.5f, H * 0.5f);
            if (g_hud.hitOk) { ImVec2 q; if (Project(cam, g_hud.hit, W, H, &q)) p = q; }
            const float a = 6.0f * sc;
            dl->AddLine(ImVec2(p.x - a, p.y), ImVec2(p.x + a, p.y), aim, 1.5f * sc);
            dl->AddLine(ImVec2(p.x, p.y - a), ImVec2(p.x, p.y + a), aim, 1.5f * sc);
        }
    }
    char txt[96];
    const bool fireShow = GetTickCount() - g_hud.firedT < kFireShowMs;
    if (fireShow) _snprintf_s(txt, sizeof(txt), _TRUNCATE, "FIRE  %d missile%s", g_hud.firedN, g_hud.firedN == 1 ? "" : "s");
    else _snprintf_s(txt, sizeof(txt), _TRUNCATE, "Missiles  locks %d/%d  ammo %d%s", g_hud.n, g_hud.maxLocks, g_hud.ammo,
                     markers ? "" : "  (no lock markers: world projection unavailable)");
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    const float x = (W - ts.x) * 0.5f, y = H * 0.84f;
    dl->AddRectFilled(ImVec2(x - 10.0f * sc, y - 4.0f * sc), ImVec2(x + ts.x + 10.0f * sc, y + ts.y + 4.0f * sc), IM_COL32(0, 0, 0, 150), 5.0f * sc);
    dl->AddText(ImVec2(x, y), fireShow ? ring : IM_COL32(235, 235, 235, 255), txt);
}

// ============================================================================================
// UI (Player tab, after Drive RDV)
// ============================================================================================
static const ImVec4 kWarnC(1.0f, 0.82f, 0.30f, 1.0f), kBadC(1.0f, 0.45f, 0.40f, 1.0f), kGoodC(0.45f, 1.0f, 0.45f, 1.0f),
    kDimC(0.65f, 0.65f, 0.65f, 1.0f); // = gpig_player.cpp
void GPMissileDrawSection() {
    ImGui::SeparatorText("Missiles on foot");
    if (!SigsOk()) { ImGui::TextColored(kBadC, "Missiles on foot refused: %s", g_sigWhy); return; }
    GPMissileView v;
    GPMissileGetView(&v);
    const int st = g_s.state >= 0 && g_s.state <= MS_LINGER ? g_s.state : 0;
    ImGui::TextColored(st == MS_OFF ? kDimC : st == MS_LINGER ? kGoodC : kWarnC, "%s", v.state);
    ImGui::SameLine();
    if (v.read) {
        ImGui::Text("locks %d / %d   ammo %d (max %d)   launcher %s   helmet %s", v.locks, v.maxLocks, v.ammo, v.ammoMax,
                    v.launcher ? GadModeName(v.lMode) : "not found", v.goggle ? GadModeName(v.gMode) : "not found");
    } else {
        ImGui::TextColored(kDimC, "Darwin not found");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Launcher = the RDV's homing launcher on Darwin's head joint (gadget 0x50000016, mode Inactive / Show /\n"
                          "Active / Fire / Hide); helmet = the Goggle gadget, which stays on while the launcher is used.");
    ImGui::BeginDisabled(!v.read || GameFlowId() != 3);
    if (ImGui::Button("+50 missile ammo###msammo")) {
        const char* r = GPMissileAmmoRequest(false);
        if (r) Note(MM_BAD, true, "Missiles: ammo refused: %s", r);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Adds 50 missile ammo (inventory item 0x40130008, maximum 100) in the next game tick.");
    ImGui::SameLine();
    const bool canAway = v.owned && (st == MS_LINGER) && ModeActive(v.lMode);
    ImGui::BeginDisabled(!canAway);
    if (ImGui::Button("Put the launcher away###msaway")) g_reqAway = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Switches the launcher off at once (its own Deactivate). It goes off by itself %.0f s after the last use,\n"
                          "or later, as soon as nothing refuses missiles (noclip, a cutscene, Mooch and dying make it wait);\n"
                          "a launcher found on at the first press (left on by an RDV) stays on.", kLinger);
    ImGui::SameLine();
    const bool canCancel = st == MS_PAINT || st == MS_FIRE || v.mcpHold;
    ImGui::BeginDisabled(!canCancel);
    if (ImGui::Button("Cancel###mscancel")) g_reqCancel = true;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Drops the locks without firing in the next game tick, and ends the assistant's missile hold\n"
                          "(missiles.hold). A volley the launcher is already firing is not stopped.");
    char k[48];
    GPHotkeyName(g_gp.missileKey, k, sizeof(k));
    ImGui::TextColored(kDimC, "Key %s: hold to lock on (aim at enemies, up to %d), release to fire.%s", g_gp.missileKey ? k : "(none: Settings > Player > MissileKey)",
                       v.maxLocks ? v.maxLocks : 4, g_gp.missileLockAny ? " Any object locks ([Player] MissileLockAny)." : "");
    if (v.why[0] && st == MS_OFF) ImGui::TextColored(kDimC, "Not available: %s", v.why);
    for (int i = 0; i < g_s.n && i < kMaxLocks; i++)
        ImGui::TextColored(g_s.lock[i].verdict ? kWarnC : kDimC, "Lock %d: %s%s%s", i + 1, g_s.lock[i].name, g_s.lock[i].verdict ? ": " : "",
                           VerdictText(g_s.lock[i].verdict));
    if (!DeflOk()) {
        ImGui::TextColored(kWarnC, "Lock verdicts and the deflect guard off: %s", g_sigWhyMD);
    } else {
        MTune tu;
        TuneGet(&tu);
        if (g_guardLeft > 0.0f || g_nMsl)
            ImGui::TextColored(kDimC, "Deflect guard: %d missile%s watched, %d deflected, %d released, %d expired (window %.0f s)", g_nMsl,
                               g_nMsl == 1 ? "" : "s", g_gc.deflected, g_gc.released, g_gc.expired, g_guardLeft > 0.0f ? g_guardLeft : 0.0f);
        else
            ImGui::TextColored(kDimC, "Deflect guard: idle (after a volley a deflected missile homes %d bounce%s / %.1f s, then flies off; gone after %.1f s)",
                               tu.deflBounces < 1 ? 1 : tu.deflBounces, tu.deflBounces > 1 ? "s" : "", tu.deflHoming, tu.deflLife);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Enemies that refuse a missile hit deflect it; a deflected missile loses its owner (its hits do no damage)\n"
                              "but keeps homing on its target. After the bounces / seconds above the missile drops its target (it flies on\n"
                              "and explodes on scenery); a deflected missile left flying after that ends through its own lifetime.");
    }
    {
        MTune tu;
        TuneGet(&tu);
        GPSndGraftView gv;
        GPSndGraftGet(&gv);
        const char* modeName = tu.soundMode == GPMSND_GRAFT ? "graft" : tu.soundMode == GPMSND_STANDIN ? "stand-ins" : "off";
        if (tu.soundMode == GPMSND_GRAFT) {
            const char* fallback = SndOk() ? "stand-ins play" : "stand-ins unavailable, the game's ids play";
            if (gv.installed)
                ImGui::TextColored(kGoodC, "Missile sounds (graft): the RDV's own sounds, grafted into the speech bank (header 0x%08X, %d waves)",
                                   (unsigned)gv.newHdr, gv.waves);
            else if (!strcmp(gv.state, "refused"))
                ImGui::TextColored(kWarnC, "Missile sounds (graft): refused (%s); %s", gv.why, fallback);
            else if (gv.why[0])
                ImGui::TextColored(kDimC, "Missile sounds (graft): %s (%s); %s until it is installed", gv.state, gv.why, fallback);
            else ImGui::TextColored(kDimC, "Missile sounds (graft): %s; %s until it is installed", gv.state, fallback);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The missile's own four sounds exist only in the RDV levels' sound banks. The graft adds them to the\n"
                                  "game's resident speech bank (a private copy of its sound table) and reads their samples from your\n"
                                  "game's data\\File_COM.000, so the game plays them itself on every map. No bank is loaded.\n"
                                  "Settings > Player > MissileSounds: graft / standin / off.");
        }
        if (!SndOk()) {
            ImGui::TextColored(kWarnC, "Missile stand-ins unavailable: %s", g_sigWhySnd);
        } else if (g_sndFault) {
            ImGui::TextColored(kWarnC, "Missile sounds: the sound step stopped on this map after an exception");
        } else if (tu.soundMode != GPMSND_GRAFT || !gv.installed) {
            if (g_sndDecision < 0) ImGui::TextColored(kDimC, "Missile sounds (%s): reading the map's sound banks", modeName);
            else if (g_sndDecision == 1) ImGui::TextColored(kDimC, "Missile sounds (%s): RDV bank loaded: the game's sounds", modeName);
            else if (tu.soundMode == GPMSND_OFF) ImGui::TextColored(kDimC, "Missile sounds (off): no RDV bank on this map: silent");
            else
                ImGui::TextColored(kDimC, "Missile stand-ins: lock 0x%08X, fire 0x%08X, explosion 0x%08X (%s)",
                                   (unsigned)(SndIdOk(tu.sndLock) ? tu.sndLock : 0), (unsigned)(SndIdOk(tu.sndFire) ? tu.sndFire : kSndFireStock),
                                   (unsigned)(SndIdOk(tu.sndBoom) ? tu.sndBoom : kSndBoomStock),
                                   g_sndBoomFound ? (g_sndBoomSet == g_sndBoomFound ? "effect scripts set" : "effect scripts partly set")
                                                  : "effect scripts not resident yet");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Stand-ins: on maps without an RDV bank the lock, fire and explosion use sounds of the same role that\n"
                                  "every level bank has ([Player] MissileSoundLock / Fire / Boom / Flight).");
        }
    }
    if (!GPFeatureOk(GF_HL_BOX)) ImGui::TextColored(kWarnC, "No lock rings on screen: world projection unavailable (%s)", GPFeatureWhy(GF_HL_BOX));
    if (g_msg[0])
        ImGui::TextColored(g_msgKind == MM_BAD ? kBadC : g_msgKind == MM_WARN ? kWarnC : g_msgKind == MM_GOOD ? kGoodC : kDimC, "%s", g_msg);
}
