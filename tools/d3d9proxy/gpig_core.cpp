// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN core: config, buffered log, signature gates, game-thread executor (TICK + FRAME drains),
// low-risk actions (synthesis F1/F7/F8/F11) and the read-only game snapshot used by the panels.
// v1.1 (proxy v9.1): live trigger list (env-list walk + vtable reverse lookup, so runtime-created triggers are
// pickable), ACT_ENEMY requests for the F15 enemy state switcher (gpig_enemy.cpp), three new feature gates.
// v1.2 (proxy v9.2): camera-distance gate, highlight gates GF_HL_BOX/GF_HL_GHOST + [Overlay] Highlight* keys, TICK
// calls GPHighlightTick (gpig_highlight.cpp); hotkeys read by GPHotkeyLoadIni, GPAimPickTrigger for the grab hotkey
// (gpig_hotkey.cpp).
// v1.3a (proxy v9.3a step 2): GF_ENEMY_MODES / GF_ENEMY_STUN gates, per-op feature (GPEnemyOpFeature), dormant v2
// sigs on GF_ENEMY_OPS, g_sigOk sized by kGPigSigMax (gpig_sigs.h).
// v1.3 (proxy v9.3 step 3): Object actions panel gates GF_OBJ_* + gpig_objcat.h check (GPObjTablesOk), ACT_OBJ requests
// (GPQueueObj) with a retry-next-tick result (per-trigger message limiter / busy onmessage thread), GPObjTickBegin/Tick.
// v1.4 (proxy v9.3b part 1): GF_JUMPTO / GF_NOCLIP gates (gpig_player.cpp), GPPlayerTick in the TICK body after the
// drain, GPPlayerFrame (generation counter) in the Present drain, [Player] keys in the start log, GPig_OnDetach.
// v1.4 physics: GF_PHYS_* signature lists (logged by CheckSignatures) + GPig_FeatSigsNow, which the proxy's physics fixes
// (proxy_phys.cpp) use to check a list live, with or without the overlay.
// v1.4 level logic + experimental actions: GF_LEVELLOGIC (read-only readout, gpig_levellogic.cpp) and GF_EXP_ACTIONS
// (composed actions, built on GF_OBJ_MSGS + GF_ENEMY_OPS; the Settings toggle [Target] ExperimentalActions is checked
// by the UI and again by every TICK step).
// v1.4 stun fix (after the user test 2026-11-09): GF_ENEMY_STUN lists
// the damage-stun / flash-blind / reaction sites; new GF_ENEMY_STUN_MODE (Security stun mode 75 + op 0x85 setter, built
// on GF_ENEMY_STUN + GF_ENEMY_MODES).
// v1.5 (proxy v9.3c, unified Target tab): the Crosshair tab's cone walk (GatherTriggers, IsDoorish / PickModeAccepts,
// TrigValid, the "Doors & gates" filter) is gone. The unified picker (GPGatherPick) walks the live list once per frame while
// its list is drawn: sources Aim cone / Nearby / #idx, filters from engine data ([Target] PickSource / PickFilter / PickRange /
// PickConeDeg / PickRows / PreferScanTarget). Lock rule: every enemy / object request must target the lock (queue + drain).
// [Overlay] PinnedCompact / HoverPreview in g_gp (GPig_EarlyInit), GPEnemyFrame in the FRAME drain ([Target] TraceModes),
// GF_ENEMY_OPS no longer lists E_ObjStateSet (the enemy Clear stored op is gone: the generic OOP_CLEAR_STORED needs it
// through GF_OBJ_DATA). New feature GF_SECWARP (Level tab Section warp, gpig_player.cpp; on GF_JUMPTO + GF_LIVELIST).
// v1.6 (proxy v9.4, the v9.3c.1 step): GF_LS_DEVROWS / GF_LS_DEVLABEL / GF_LS_BUTTONS / GF_LS_PAUSE signature lists (62 new
// gpig_sigs.h rows) for the proxy's Level Select patches (proxy_levelselect.cpp, GPig_FeatSigsNow; logged by CheckSignatures).
// v1.6 (proxy v9.4) MCP link (gpig_rpc.cpp): GPReq.rpcId (the assistant's call serial, 0 = the UI) with claim / done hooks in
// Drain, a purge for the [MCP] Server / AllowActions rows, the "[MCP] #id" log tag + log.tail ring feed in GPLogV, GF_MSGTAP
// (the message tap's dispatcher sites + generated slot tables), tap depth reset per TICK, RPC init / reset / detach hooks.
// Addresses are for the 2009-06-04 Steam GForce.exe (PE ts 0x4A27C5EF) only; every feature is
// gated on IsKnownBuild() plus its byte signatures (gpig_sigs.h).
#include "gpig_internal.h"
#include "gpig_rpc.h"
#include "gpigman.h"
#include "gpig_sigs.h"
#include "gpig_trigtypes.h"
#include "gpig_vr.h" // VrFpTick (TickBody), VrBodyTick (Hook_Tick)
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <ctype.h>
#include <wchar.h>
#include <wctype.h>

GPigConfig g_gp = {0, 0x2D, 1, 0.0f, 1, 1, 1, {1.0f, 0.45f, 0.1f, 0.6f}, GPHK_CTRL | 0x2D, 0x24,
                   0, 0x20, 0xA2, 0xA0, // v1.4 [Player] NoclipKey none, NoclipUp/Down/BoostKey Space / Left Ctrl / Left Shift
                   (int)kDefPinnedCompact, (int)kDefHoverPreview, // v1.5 [Overlay] (proxy_shared.h, same as GPig_EarlyInit)
                   // ---- v9.5 vision begin ----
                   (int)kDefVisionShape}; // v9.5 [Overlay] VisionShape (proxy_shared.h, same as GPig_EarlyInit)
                   // ---- v9.5 vision end ----
bool g_gpActive = false;
DWORD g_mainTid = 0;
volatile LONG g_gpOpen = 0, g_gpBlock = 0, g_gpFault = 0;
DWORD g_tidPresent = 0, g_tidEndScene = 0, g_tidTick = 0, g_tidWndProc = 0, g_tidCreateDevice = 0;
bool g_tickHooked = false;
volatile LONG g_godMode = 0, g_infLives = 0;

// ============================================================================================
// Log ring
// ============================================================================================
static CRITICAL_SECTION g_logCs;
static bool g_logCsInit = false;
enum { kLogLines = 512, kLogLen = 192 };
static char g_logRing[kLogLines][kLogLen];
static unsigned g_logHead = 0;     // next write slot (monotonic)
static unsigned g_logFlushed = 0;  // everything below this index is on disk

static void LogCsInit() {
    if (!g_logCsInit) { InitializeCriticalSection(&g_logCs); g_logCsInit = true; }
}

static void GPLogV(const char* fmt, va_list ap) {
    if (!g_logCsInit) return;
    char line[kLogLen];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02u:%02u:%02u.%03u] gpig: ", st.wHour, st.wMinute,
                        st.wSecond, st.wMilliseconds);
    if (n < 0) n = 0;
    n += GPRpcLogTag(line + n, sizeof(line) - n); // v9.4: "[MCP] #id " while an assistant call runs on the main thread
    _vsnprintf_s(line + n, sizeof(line) - n, _TRUNCATE, fmt, ap);
    EnterCriticalSection(&g_logCs);
    if (g_logHead - g_logFlushed >= kLogLines) g_logFlushed = g_logHead - kLogLines + 1; // drop oldest unflushed
    strcpy_s(g_logRing[g_logHead % kLogLines], kLogLen, line);
    g_logHead++;
    LeaveCriticalSection(&g_logCs);
    GPRpcOnLogLine(line); // v9.4: log.tail ring + the running call's captured lines (outside g_logCs)
}

void GPLog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    GPLogV(fmt, ap);
    va_end(ap);
}

void GPLogFlush() {
    if (!g_logCsInit) return;
    static char buf[kLogLines * (kLogLen + 2)];
    DWORD len = 0;
    EnterCriticalSection(&g_logCs);
    while (g_logFlushed != g_logHead) {
        const char* s = g_logRing[g_logFlushed % kLogLines];
        size_t l = strlen(s);
        memcpy(buf + len, s, l);
        len += (DWORD)l;
        buf[len++] = '\r';
        buf[len++] = '\n';
        g_logFlushed++;
    }
    if (len) LogWriteRaw(buf, len); // inside the lock: keeps file order == ring order
    LeaveCriticalSection(&g_logCs);
}

void GPLogNow(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    GPLogV(fmt, ap);
    va_end(ap);
    GPLogFlush();
}

int GPLogTail(char (*lines)[192], int max) {
    if (!g_logCsInit) return 0;
    EnterCriticalSection(&g_logCs);
    unsigned avail = g_logHead < kLogLines ? g_logHead : kLogLines;
    unsigned n = (unsigned)max < avail ? (unsigned)max : avail;
    for (unsigned i = 0; i < n; i++) strcpy_s(lines[i], 192, g_logRing[(g_logHead - n + i) % kLogLines]);
    LeaveCriticalSection(&g_logCs);
    return (int)n;
}

static DWORD WINAPI GPLogThread(LPVOID) {
    for (;;) {
        Sleep(250);
        GPLogFlush();
    }
}

// ============================================================================================
// Config
// ============================================================================================
void GPig_EarlyInit() {
    LogCsInit();
    const wchar_t* ini = ProxyIniPath();
    if (!ini || !ini[0]) return;
    wchar_t tmp[64];
    g_gp.enabled = GetPrivateProfileIntW(L"Overlay", L"Enabled", 0, ini);
    GPHotkeyLoadIni(ini); // v9.2: ToggleKey / PinKey / GrabKey as names with modifiers; v9.1 "ToggleKey=0x2D" still reads
    g_gp.blockInput = GetPrivateProfileIntW(L"Overlay", L"BlockInput", 1, ini);
    GetPrivateProfileStringW(L"Overlay", L"Scale", L"0", tmp, 64, ini);
    g_gp.scale = (float)_wtof(tmp);
    if (!(g_gp.scale >= 0.5f && g_gp.scale <= 4.0f)) g_gp.scale = 0.0f;
    // v9.2 locked-target highlight (missing keys = defaults: all on, orange)
    g_gp.highlight = GetPrivateProfileIntW(L"Overlay", L"Highlight", 1, ini) != 0;
    g_gp.hlGhost = GetPrivateProfileIntW(L"Overlay", L"HighlightGhost", 1, ini) != 0;
    g_gp.hlBox = GetPrivateProfileIntW(L"Overlay", L"HighlightBox", 1, ini) != 0;
    GetPrivateProfileStringW(L"Overlay", L"HighlightColor", L"", tmp, 64, ini);
    if (tmp[0]) GPParseColor(tmp, g_gp.hlColor); // keeps the default unless it reads 4 numbers
    // v1.5 unified Target tab (missing key = kDef*, proxy_shared.h; any non-zero value = 1)
    g_gp.pinnedCompact = GetPrivateProfileIntW(L"Overlay", L"PinnedCompact", kDefPinnedCompact, ini) != 0;
    g_gp.hoverPreview = GetPrivateProfileIntW(L"Overlay", L"HoverPreview", kDefHoverPreview, ini) != 0;
    // ---- v9.5 vision begin ----
    g_gp.visionDraw = GetPrivateProfileIntW(L"Overlay", L"VisionShape", kDefVisionShape, ini) != 0; // range ring + cone of the focused enemy (menu open)
    // ---- v9.5 vision end ----
    // v1.6 MCP design D14: the MCP server lives in the overlay's Present hook and Settings tab
    if (!g_gp.enabled && ProxyCfg()->mcpServer) Log("[MCP] Server=1 ignored: it needs [Overlay] Enabled=1");
}

// ============================================================================================
// Signatures -> features
// ============================================================================================
static bool g_sigOk[kGPigSigMax];
static int g_sigMatched = 0;
static bool g_featOk[GF_COUNT];
static char g_featWhy[GF_COUNT][96];

static const char* const kFeatSigs[GF_COUNT] = {
    /* GF_OVERLAY      */ "X_PresentSite X_EndSceneSite X_MouseCoop X_CursorPolicy",
    /* GF_TICK         */ "H_tick_UpdateTriggers H_tick_context",
    /* GF_LEVELSELECT  */ "F_MenuReqProcess F_MenuIsActive F_LvlSelOnSelect D_MenuMgrVt0 D_MenuMgrVt7",
    /* GF_HEALTH       */ "F_AddItem F_IsAllowed F_RefillToMax F_HealthMirror X_HealthBindGPig X_GPigHandlerCtor X_FindItem",
    /* GF_GOD          */ "F_HealthSetBlock F_HealthMirror X_HealthBindGPig",
    /* GF_GIVE         */ "F_AddItem F_IsAllowed F_GetCount F_RefillToMax F_StoreSnapshot X_CheatBypass X_FindItem",
    /* GF_LIVES        */ "X_DeathDecrement X_LivesMaxRead D_LivesMaxTable",
    /* GF_PANEL_INV    */ "X_FindItem F_GetCount",
    // v1.5: the unified picker (live walk / Init-registry fallback + the aim ray); the CO_Door rows (D_CODoorVt0 / Vt7,
    // D_TypeRow61) were for the deleted Crosshair door decode and "Doors & gates" list
    /* GF_PANEL_TRIG   */ "X_TrigInitAppend X_TrigWalk X_TrigInit H_ray_call X_RayBuilder X_RayDirStore X_PadGlobalStore",
    /* GF_PANEL_PLAYER */ "X_PlayerStore F_HealthMirror",
    /* GF_LIVELIST     */ "E_EnvListWalk E_ChildListWalk E_ItemDtorClearTrig",
    /* GF_ENEMY_PANEL  */ "E_EnvListWalk E_ChildListWalk E_ItemDtorClearTrig E_ScanTargetExpr E_ChrRowLookup E_ObjStateGet "
                          "E_ObjStateFind E_ModeMachineGetMode E_ModeMachineSetMode E_GetTransformTask E_GetDeathTask "
                          "E_SetWeaponised D_EnemyHSize D_EnemyHVt0 X_RayBuilder X_RayDirStore X_PadGlobalStore X_PlayerStore",
    /* GF_ENEMY_OPS    */ "H_tick_UpdateTriggers H_tick_context E_SetWeaponised E_PersistState E_GetTransformTask E_GetDeathTask "
                          "E_ObjStateGet E_ObjStateFind E_CtrlSetMode_vt8 E_ModeMachineSetMode E_ResGate_5BFE10 "
                          "E_SetAllied_5B1E10 E_SetAllied_56EE30 E_SetAllied_570F00 E_SetAllied_575C60 E_SetAllied_57F0D0 "
                          "E_CtrlUpdate_5B2270 E_HoldUpdate_5B0D20 E_BlenderTexture E_SpawnXorD4 E_EggFanActive "
                          "E_ShredderActiveExit D_CtrlBaseVt8 D_CtrlBaseVt43 "
                          "D_CtrlBaseUpdate D_EggFanCtrlVt35 D_BlenderHVt59 D_EnemyHSize D_EnemyHVt0 D_BlenderHSize "
                          "D_CoffeeHSize D_CDPlayerHSize D_EggFanCtrlSize D_IronCtrlSize D_TypeRow73Blender D_TypeRow147Mouse "
                          // v9.3a dormant v2 + Hold v2 (anim fix core, flyer landing, laser holster post-hook)
                          "E_GetYaw E_GetPhys E_ResOwnerGet D_XfFnVt8 D_IdleFnVt8 E_TaskDeleteIdiom E_MoveStopIdiom "
                          "E_FlyLandReq E_FlyLandExit E_XfInactiveUpd "
                          // v9.3a fix pass: the dormant job's controller step calls Unstun 0x40CC40 after leaving Human/SWAT 31
                          "E_Unstun",
    // v9.3a: generic Modes section (gpig_modetab.h rows, vt[8], leave rules) and engine stun / unstun
    /* GF_ENEMY_MODES  */ "E_CtrlSetMode_vt8 E_ModeMachineSetMode E_ModeMachineGetMode E_ResGate_5BFE10 E_ResOwnerGet "
                          "E_Unstun E_SquadBound_540070 E_IronSquadExit E_ZombieA7Exit",
    /* GF_ENEMY_STUN   */ "E_StunTaskGet E_Unstun E_IsStunned E_ResOwnerGet E_StunnedRetrig E_StunDurRow D_StunnedFnVt8 "
                          "D_CI_Stunned "
                          // v1.4 stun fix: damage stun replay (task + class reaction vt[21] with a validated source),
                          // flash-path blind (aw+0xC), knock-out / re-stun modes, Dish end-stun message + shield rules
                          "E_DmgStunCall E_DmgSrcH E_StunnedEnterCopy E_IronVt21 E_SpkWallVt21 E_DishVt21 D_BaseCtrlVt21 "
                          "D_IronVt21 D_DishVt21 D_SpkWallVt21 D_FollowPathGetter E_FlashBlind E_SenseGate E_AwCountdown "
                          "E_AwVt63 D_AwVt E_AwEnable E_PlayerItemWrite E_SetAlliedUnstun E_HumanKoEnter E_AirConRestun "
                          "E_DishMsg11 E_DishShieldDrop E_DishShieldOthers",
    /* GF_CAMDIST      */ "C_CamProbeLenStore C_CamProbeLenSite C_CamEyeRadiusSite C_CamEyeBuilderCall D_CamHandlerVt50 "
                          "D_CamThirdProbeVt22",
    /* GF_HL_BOX       */ "HL_vpcopy HL_render_skip HL_dispsize X_PlayerStore",
    // v9.2 review: the tint writes need the live env walk (the Init registry [0x912B94] keeps stale entries)
    /* GF_HL_GHOST     */ "HL_vt12_head HL_vt12_visor HL_vt12_tint HL_vt12_clean HL_zfunc_sh HL_zfunc_ff HL_combine "
                          "HL_item_ctor D_XItemVt12 E_EnvListWalk E_ChildListWalk E_ItemDtorClearTrig",
    // v1.3 Object actions panel: readout reads the script object / BaseScript waits by
    // the layouts these sites prove; every TICK feature below also needs GF_OBJ_PANEL (GPFeatureOk)
    /* GF_OBJ_PANEL    */ "E_EnvListWalk E_ChildListWalk E_ItemDtorClearTrig F_TrigInRange F_StateGet D_CI_BaseScript D_CI_Object "
                          "D_EnemyHSize X_ScriptCtorCounts X_ScriptCtorPtrs X_ScriptVtStore X_BSWaitSlots X_ScriptLookupArgs "
                          "F_ScriptEntryLookup F_BaseReceiveMessage F_Vt9AnimMsg F_MO_ReceiveMessage F_OBStaticMsg D_TypeInfoColPtr",
    /* GF_OBJ_DATA     */ "H_tick_UpdateTriggers H_tick_context E_ObjStateSet E_ObjStateFind", // v1.5: + Clear stored state (0x476CE0)
    /* GF_OBJ_MSGS     */ "H_tick_UpdateTriggers H_tick_context F_SendMessage X_SendMsgTail F_Activate F_Deactivate F_ClearStateBits "
                          "E_SquadBound_540070 X_Socket116 F_MO_case75",
    /* GF_OBJ_PROCS    */ "H_tick_UpdateTriggers H_tick_context F_RunScript X_RunScriptRet X_RunSyncThread F_KillThread X_OpPause "
                          "X_OpResume X_OpRestart X_SetVarLocals D_GameScriptVt",
    /* GF_OBJ_LIFE     */ "H_tick_UpdateTriggers H_tick_context F_Activate F_Deactivate F_SetStateBits F_CreateGameScript "
                          "F_BroadcastLinks F_FireOutput",
    /* GF_OBJ_VISUAL   */ "H_tick_UpdateTriggers H_tick_context F_BSRemoveBody F_BSResetLabel D_BaseScriptVt50 D_ObjectVt50 "
                          "F_ReleasePickups X_DropLootMask D_CI_BaseScript",
    // v1.4 Jump to + Noclip. NC_PrePhysSite is not
    // listed: without it noclip runs with the TICK-only re-assert (the pre-physics hook is optional).
    /* GF_JUMPTO       */ "H_tick_UpdateTriggers H_tick_context JT_ResetHistory JT_ZeroVelocity JT_IsZoneActive JT_CamHandler "
                          "JT_SetOrbit JT_SnapFrames JT_MoochRecall JT_MoochRecallCond JT_TpMoveTaskYaw JT_FloorQCtor JT_FloorQInit "
                          "JT_FloorQuery JT_FloorUseRespawn JT_TrigVolume JT_ContactCoarse F_GetZoneWord F_HealthSetBlock "
                          "X_GPigHandlerCtor X_PlayerStore E_GetDeathTask E_GetPhys X_GfmRequestInit X_GfmUpdateReqs X_RdvTaskSlot "
                          "X_PhysAttachedGate X_ZoneWordStore X_CamModeIdGet X_CamModeThirdCmp X_TpCamPivot X_TrigInitAppend X_TrigWalk "
                          "D_XItemPhysVt0 NC_GravityGate NC_CollisionGate NC_ShouldFallGround NC_FallDeath",
    /* GF_NOCLIP       */ "H_tick_UpdateTriggers H_tick_context NC_ControlLock NC_LockReset NC_CollisionGate NC_GravityGate "
                          "NC_ShouldFallGround NC_GetAxis NC_KillzoneUpd NC_LoadLevelWake NC_PhysUpdate NC_BaseActiveMove NC_FallDeath "
                          "NC_DispConsume D_KillzoneVt5 D_LoadLevelVt6 D_XItemPhysVt0 D_XItemPhysVt4 JT_CamYaw JT_CamHandler X_TdtIdiom "
                          "X_PadIdxAxis X_PadGlobalStore NC_CamZonePoint NC_CamZoneWait9 X_PreLoadLockReset X_RespawnLockReset",
    // v1.4 120 fps physics fixes R1-R6 (proxy_phys.cpp). Each list covers the patched bytes
    // (stock), the code they run in, the vtable slot that reaches it and PH_SetRate60 ([0x90C2A4] = 60/rate, the exponent).
    /* GF_PHYS_ROPES   */ "PH_SetRate60 PH_RopeStepSite PH_RopeStepFn PH_RopeStepTail PH_RopeSlot25 PH_RopeCtor PH_RopeAccZero "
                          "PH_RopeVt0Stub D_RopeVt0 D_RopeVt25",
    /* GF_PHYS_KNOCKBACK */ "PH_SetRate60 PH_ExtDecay PH_ExtSteer PH_ExtDisp D_ExtActiveVt12 D_ExtDecayK",
    /* GF_PHYS_ROTATOR */ "PH_SetRate60 PH_RotSpin PH_RotCoast D_RotatorVt3 D_RotCoastK",
    /* GF_PHYS_CLOTH   */ "PH_SetRate60 PH_ClothVerletA PH_ClothVerletB PH_ClothCall PH_ClothH",
    /* GF_PHYS_DAMPING */ "PH_SetRate60 PH_RBDampLin PH_RBDampLinSite PH_RBDampAng PH_RBDampAngSite D_RBVt21",
    /* GF_PHYS_CAMEASE */ "PH_SetRate60 PH_CamEaseClamp PH_TimeDerived PH_TimescaleSet",
    // v1.4 level logic (gpig_levellogic.h key = [0x8FC8C4] map file hash + u16 t+0x134; live idx walk)
    /* GF_LEVELLOGIC   */ "LL_MapHashSet LL_MapHashInit LL_TrigIdxInit E_EnvListWalk E_ChildListWalk E_ObjStateGet E_ObjStateFind "
                          "D_CODoorVt0",
    // v1.4 experimental actions: the MO message cases the jobs replay (0x21 / 0xBB / 0x75 + jump tables), the spawn path,
    // the stored-state setter and the instant-weaponise sequence. Variant-specific sites (E_BlenderLiquidScan,
    // E_HumanSkin*, D_HumanVt1, E_Berserk*) are checked per variant row with GPSigOk.
    // v1.6 (proxy v9.4 impl-2): Respawn despawns with 0x21 (F_MO_case21 + D_MOJumpIdx21; gf bit0 stays set, SP_WakeGf keeps
    // it asleep) instead of 0x79 (F_MO_case79 gone: no disable bit, the same frame's wake respawned it); 0xBB / 0x75
    // re-enable it through the every-id gf clear SP_GfClear.
    /* GF_EXP_ACTIONS  */ "H_tick_UpdateTriggers H_tick_context F_SendMessage X_SendMsgTail F_MO_ReceiveMessage F_MO_case75 "
                          "F_MO_case21 F_MO_caseBB D_MOJumpTab D_MOJumpTab2 D_MOJumpIdx D_MOJumpIdxBB D_MOJumpIdx21 SP_GfClear "
                          "SP_WakeGf E_SpawnCharacter E_ObjStateSet X_InstWeapSeq E_GetTransformTask E_SetWeaponised "
                          "E_CtrlSetMode_vt8 E_ModeMachineGetMode",
    // v1.4 stun fix: Security stun mode 75 (enter / update / exit / 4C enter), op 0x85 setter vt[61], the Mooch-hit gates
    // (h+0x695, trigger vt[21]() > 0), trigger duration getters, SetMode same-id rule
    /* GF_ENEMY_STUN_MODE */ "E_CtrlSetMode_vt8 E_ModeMachineSetMode E_SecStunEnter E_SecSensesOff E_SecStunTask E_SecStunUpd "
                          "E_SecStunUpdGate E_SecStunExit E_SecSetPower E_SecSensesOn E_SecMoochGate E_SecMoochDurGate "
                          "E_TurretStunUpd E_TrigDurCam E_TrigDurTurret E_SetModeSame D_Lead12 D_SecCamVt61 D_SecDevVt61 "
                          "D_SecTurVt61",
    // v1.5 (proxy v9.3c) Section warp: TR_LoadLevel message 0x10 -> DoLoad (life / reload / same-map / refill flags, the
    // same-map tail's [0x9159D0] write and its entrance search), the map-slot chain it compares, the GFM teleport cycle and
    // TeleportTo's SetRespawnPoint (commit 0) + onteleporting script
    /* GF_SECWARP      */ "H_tick_UpdateTriggers H_tick_context SW_LLMsg10 SW_LLMsg10Call D_LoadLevelVt7 SW_DoLoadLife SW_DoLoadSound "
                          "SW_DoLoadReload SW_DoLoadMapCmp SW_DoLoadBanks SW_DoLoadRefill SW_DoLoadSameMap SW_MapSlotLookup "
                          "SW_TrigTargetMap SW_EntranceMatch SW_EntranceFind SW_TpRespawnCall SW_TpScript SW_TpUpdateCall "
                          "SW_RespawnCommitGate X_GfmRequestInit X_GfmUpdateReqs E_EnvListWalk E_ChildListWalk F_GetZoneWord",
    // v1.6 (proxy v9.4, the v9.3c.1 step) Level Select (proxy_levelselect.cpp).
    // Checked by the proxy with GPig_FeatSigsNow before it patches (the lists contain its own sites: LD_PopulateGetRow A1,
    // LD_PopulateName A2, F_MainCreditsAdd M1, LP_PauseSaveAdd P1, LP_DiffBack P2, LP_PauseExit P3). GF_LS_BUTTONS also holds
    // the 0x5E8F00 / 0x5C4790 / 0x5E8990 prologues: another mod's MinHook there (select_level.asi) skips our buttons.
    /* GF_LS_DEVROWS   */ "LD_PopulateGetRow LD_GetRow LD_GetCount LD_PopulateInsert LD_PopulateCall_vt15 LD_PopulateCall_vt9 LD_Loader "
                          "FS_GetFileInfo FS_GetFileInfoList FS_SetSingleton FS_PCLevelCheck LL_MapLoadFail LS_StartGame F_LvlSelOnSelect",
    /* GF_LS_DEVLABEL  */ "LD_PopulateName LD_PopulateNameTmpDtor LD_NameBuilder LD_NameBuilderOk TX_Lookup TX_LookupNullOut ST_FromWide "
                          "ST_FromWideRet",
    /* GF_LS_BUTTONS   */ "F_MainCreditsAdd LS_MainOptionsBtn LP_PauseTitle LP_PauseSaveBtn LP_PauseSaveAdd F_CreateButton F_AddToListPro "
                          "F_MenuListBuild F_EngineAllocPro F_SetVisBinding F_BindInvoke D_BoolBindVt F_WidgetUpdBinding F_WidgetUpdHidden "
                          "F_LayoutSkipHidden F_FocusSkipHidden F_BtnPress F_MenuRequest F_HudRegMenuMgr F_HudRegPause F_LoadHudOnce",
    /* GF_LS_PAUSE     */ "LP_DiffBack LP_LsBack LP_OptBackFE LP_OptBackFEPred LP_OptBackPause LP_OptBackPausePred F_CreateFooterBtn "
                          "F_FooterBtnRet F_FlowIsFrontEnd F_FlowNotFrontEnd LP_PauseExit D_PauseFlowVtExit F_UnpauseWorld F_SetModeExitCall "
                          "F_LsOnSelectFlag F_OpLsFlag F_LsStartSetMode F_LoadSetMode F_PauseUpdPending F_ChangeLevelGfm",
    // v1.6 (proxy v9.4) MCP message tap: the three dispatchers' vt[7] call sites (return address = path label); the slot
    // tables themselves are checked by GPTapTablesOk (gpig_rpc.cpp, generated by gen_vt7.py) in CheckSignatures
    /* GF_MSGTAP       */ "X_SendMsgTail X_BcastVt7Site X_FireVt7Site F_SendMessage",
    // ---- v9.5 spcore begin ---- spawner (gpig_spawn.cpp; SP_* rows + the existing engine calls). GF_SPAWN also needs
    // GF_OBJ_MSGS (GPFeatureOk). Any mismatch of the five SP_Crash* / SP_GuardCPUFan rows also makes the generated verdicts untrusted
    // (gpig_spawn.cpp SpVerdictsTrusted): the spawner refuses and the hard gates use the conservative fallback list.
    /* GF_SPAWN        */ "H_tick_UpdateTriggers H_tick_context F_CreateMonsterTrigger F_SendMessage F_SendTrigMsg_cdecl F_MO_ReceiveMessage "
                          "F_MO_case75 F_MO_case21 F_MO_caseBB D_MOJumpIdx21 SP_GfClear SP_WakeGf F_Activate F_Deactivate F_SetStateBits "
                          "F_GetZoneWord E_SpawnCharacter JT_IsZoneActive JT_FloorQCtor JT_FloorQInit JT_FloorQuery JT_TrigVolume "
                          "JT_ContactCoarse E_SquadBound_540070 E_ObjStateGet E_ObjStateSet F_MO_PersistKey SP_SetPos SP_SetRot SP_SpawnWeapRule "
                          "SP_SpawnWeapXf SP_UpdNoBody SP_UpdReapDyn SP_UpdFreeze SP_UpdZoneDel SP_ReapLoop SP_Reap SP_ReapParent SP_Case75Full "
                          "SP_InitVt1 SP_CtlClone SP_CrashShaver SP_CrashIron SP_CrashFreshener SP_CrashZombie SP_GuardCPUFan "
                          "SP_TrigPreload", // v9.5 fix: the class spawn's Init-tail preload helper 0x41F000
    /* GF_SPAWN_CLONE  */ "SP_MOClone SP_CloneCore SP_CloneCopyD SP_DishClone SP_DishRelink SP_ShieldLinkRead",
    /* GF_SPAWN_SQUAD  */ "SP_New SP_ListAppend SP_ListRemove SP_SquadAttach SP_FanSpawn SP_GetSquadOwn",
    /* GF_SPAWN_AIM    */ "SP_RayCtor SP_RayCast SP_RayDtor",
    /* GF_SPAWN_PLACED */ "SP_ZoneLoaded SP_WakeGf SP_WakeRange SP_WakeZone SP_WakeCutscene SP_WakeSaved SP_WakeTemplate SP_ChildGate SP_GfClear "
                          "SP_CutsceneSpawn",
    // ---- v9.5 spcore end ----
    // ---- v9.5 vision begin ----
    // v1.7 Vision rows: the handler ctor that embeds XCharacterVision at +0x568, the 0x5B1060 copy (ctrl -> handler struct) and its
    // degree constant, CanSee gates 1-3, the cone test, gamescript op 0xA5 / 0xA6 and the controller Init that applies the class table
    /* GF_VISION       */ "H_tick_UpdateTriggers H_tick_context V_HandlerCtorVision V_Apply5B1060 V_DegToRad V_CanSeeHead V_CanSeeRange "
                          "V_ConeHead V_ConeWedge V_OpA5 V_OpA6 V_CtrlInitTable",
    // ---- v9.5 vision end ----
    // ---- v9.5 misc begin ----
    /* GF_MAPNAMES     */ "TX_Lookup TX_LookupNullOut FS_GetFileInfo FS_GetFileInfoList FS_SetSingleton",
    // ---- v9.5 misc end ----
};
static const char* const kFeatNames[GF_COUNT] = {
    "overlay", "tick executor", "open level select", "health", "god mode", "give items", "lives",
    "inventory panel", "target picker", "player panel", "live trigger list", "enemy panel (F15)", "enemy ops (F15)",
    "enemy modes (F15)", "enemy stun (F15)", "camera distance", "highlight box", "highlight tint",
    "object panel", "object data editor", "object messages", "object script procs", "object lifecycle", "object visual",
    "jump to", "noclip",
    "physics ropes", "physics knockback", "physics rotator", "physics cloth", "physics damping", "physics cam ease",
    "level logic", "experimental actions", "enemy stun mode (F15)", "section warp",
    "level select dev rows", "level select [DEV] labels", "level select buttons", "level select in pause",
    "message tap (MCP)",
    // ---- v9.5 spcore begin ----
    "spawner", "spawner: clone (Duplicate)", "spawner: squad attach", "spawner: aim raycast", "spawner: placed enemies",
    // ---- v9.5 spcore end ----
    // ---- v9.5 vision begin ----
    "vision rows",
    // ---- v9.5 vision end ----
    // ---- v9.5 misc begin ----
    "level map names",
    // ---- v9.5 misc end ----
};
static char g_enemyTablesWhy[96] = "";
static bool g_enemyTablesOk = false;
static char g_objTablesWhy[96] = "";
static bool g_objTablesOk = false;
static char g_tapTablesWhy[96] = ""; // v1.6 MCP message tap (GPTapTablesOk)
static bool g_tapTablesOk = false;
// ---- v9.5 vision begin ----
static char g_visTablesWhy[96] = ""; // gpig_vision.h vs the exe (GPVisionTablesOk)
static bool g_visTablesOk = false;
// ---- v9.5 vision end ----

static int SigIndex(const char* name, size_t len) {
    for (int i = 0; i < kGPigSigCount; i++)
        if (strlen(kGPigSigs[i].name) == len && strncmp(kGPigSigs[i].name, name, len) == 0) return i;
    return -1;
}

static void CheckSignatures() {
    g_sigMatched = 0;
    for (int i = 0; i < kGPigSigCount && i < kGPigSigMax; i++) {
        g_sigOk[i] = BytesAt(kGPigSigs[i].addr, kGPigSigs[i].bytes);
        if (g_sigOk[i]) g_sigMatched++;
        else GPLog("sig MISMATCH %s @0x%08X (expected %s)", kGPigSigs[i].name, kGPigSigs[i].addr, kGPigSigs[i].bytes);
    }
    GPLog("signatures: %d/%d match", g_sigMatched, kGPigSigCount);
    for (int f = 0; f < GF_COUNT; f++) {
        g_featOk[f] = true;
        g_featWhy[f][0] = 0;
        const char* p = kFeatSigs[f];
        while (*p) {
            while (*p == ' ') p++;
            const char* e = p;
            while (*e && *e != ' ') e++;
            if (e > p) {
                int i = SigIndex(p, (size_t)(e - p));
                if (i < 0 || !g_sigOk[i]) {
                    if (g_featOk[f]) _snprintf_s(g_featWhy[f], sizeof(g_featWhy[f]), _TRUNCATE, "signature %.*s %s",
                                                 (int)(e - p), p, i < 0 ? "unknown" : "mismatch");
                    g_featOk[f] = false;
                }
            }
            p = e;
        }
        GPLog("feature %-17s %s%s%s", kFeatNames[f], g_featOk[f] ? "ok" : "REFUSED", g_featOk[f] ? "" : ": ",
              g_featWhy[f]);
    }
    // F15 runtime tables (41 controller vtables: vt[8], vt[43], class-info + size; handler class-infos)
    const char* why = "";
    g_enemyTablesOk = GPEnemyTablesOk(&why);
    strcpy_s(g_enemyTablesWhy, sizeof(g_enemyTablesWhy), why ? why : "");
    GPLog("enemy tables: %s%s%s", g_enemyTablesOk ? "ok" : "REFUSED", g_enemyTablesOk ? "" : ": ", g_enemyTablesWhy);
    // v1.3 gpig_objcat.h (handler entry bytes + jump-table CRCs, class vt[7]/vt[9]); per-handler mismatches only drop
    // that handler's rows to "raw send only", a global failure refuses every GF_OBJ_* feature
    why = "";
    g_objTablesOk = GPObjTablesOk(&why);
    strcpy_s(g_objTablesWhy, sizeof(g_objTablesWhy), why ? why : "");
    GPLog("object tables: %s%s%s", g_objTablesOk ? "ok" : "REFUSED", g_objTablesOk ? "" : ": ", g_objTablesWhy);
    // v9.4 MCP message tap: 155 slot-7 entries + 33 function prologues as generated (before any patch is installed)
    why = "";
    g_tapTablesOk = GPTapTablesOk(&why);
    strcpy_s(g_tapTablesWhy, sizeof(g_tapTablesWhy), why ? why : "");
    GPLog("message tap tables: %s%s%s", g_tapTablesOk ? "ok" : "REFUSED", g_tapTablesOk ? "" : ": ", g_tapTablesWhy);
    // ---- v9.5 vision begin ----
    why = "";
    g_visTablesOk = GPVisionTablesOk(&why); // class-infos + default tables of gpig_vision.h vs the live exe
    strcpy_s(g_visTablesWhy, sizeof(g_visTablesWhy), why ? why : "");
    GPLog("vision tables (gpig_vision.h gen %u): %s%s%s", (unsigned)1, g_visTablesOk ? "ok" : "REFUSED", g_visTablesOk ? "" : ": ", g_visTablesWhy);
    // ---- v9.5 vision end ----
}

bool GPSigOk(const char* name) {
    int i = SigIndex(name, strlen(name));
    return i >= 0 && i < kGPigSigMax && g_sigOk[i];
}

bool GPig_SigCheckNow(const char* name) { // v9.2: no dependency on [Overlay] Enabled or CheckSignatures
    int i = SigIndex(name, strlen(name));
    return i >= 0 && BytesAt(kGPigSigs[i].addr, kGPigSigs[i].bytes);
}

bool GPig_FeatSigsNow(int f, char* why, size_t cap) { // v9.3b: proxy-level patches (physics fixes), same list as the gate
    if (why && cap) why[0] = 0;
    if (f < 0 || f >= GF_COUNT) {
        if (why && cap) strcpy_s(why, cap, "unknown feature");
        return false;
    }
    const char* p = kFeatSigs[f];
    while (*p) {
        while (*p == ' ') p++;
        const char* e = p;
        while (*e && *e != ' ') e++;
        if (e > p) {
            const int i = SigIndex(p, (size_t)(e - p));
            if (i < 0 || !BytesAt(kGPigSigs[i].addr, kGPigSigs[i].bytes)) {
                if (why && cap)
                    _snprintf_s(why, cap, _TRUNCATE, "signature %.*s %s", (int)(e - p), p, i < 0 ? "unknown" : "mismatch");
                return false;
            }
        }
        p = e;
    }
    return true;
}

static bool NeedsTick(int f) {
    return f == GF_HEALTH || f == GF_GOD || f == GF_GIVE || f == GF_LIVES || f == GF_ENEMY_OPS || f == GF_ENEMY_MODES ||
           f == GF_ENEMY_STUN || f == GF_OBJ_DATA || f == GF_OBJ_MSGS || f == GF_OBJ_PROCS || f == GF_OBJ_LIFE || f == GF_OBJ_VISUAL ||
           f == GF_JUMPTO || f == GF_NOCLIP || f == GF_EXP_ACTIONS || f == GF_ENEMY_STUN_MODE || f == GF_SECWARP ||
           f == GF_SPAWN || // v9.5 spcore: the spawner's actions run in the TICK
           f == GF_VISION;  // v9.5 vision
}
static bool IsEnemyFeat(int f) {
    return f == GF_ENEMY_PANEL || f == GF_ENEMY_OPS || f == GF_ENEMY_MODES || f == GF_ENEMY_STUN || f == GF_ENEMY_STUN_MODE ||
           f == GF_VISION; // v9.5: the Vision rows sit on the enemy panel (class tables, picked enemy)
}
static bool IsObjFeat(int f) { return f >= GF_OBJ_PANEL && f <= GF_OBJ_VISUAL; }

bool GPFeatureOk(int f) {
    if (f < 0 || f >= GF_COUNT || !g_gpActive) return false;
    if (!g_featOk[f]) return false;
    // in-game actions also need the TICK executor
    if (NeedsTick(f) && !(g_featOk[GF_TICK] && g_tickHooked)) return false;
    if (IsEnemyFeat(f) && !g_enemyTablesOk) return false;
    if (f != GF_ENEMY_PANEL && IsEnemyFeat(f) && !g_featOk[GF_ENEMY_PANEL]) return false;
    if ((f == GF_ENEMY_MODES || f == GF_ENEMY_STUN || f == GF_ENEMY_STUN_MODE) && !g_featOk[GF_ENEMY_OPS]) return false; // v9.3a: ops gate
    if (f == GF_ENEMY_STUN_MODE && !(g_featOk[GF_ENEMY_STUN] && g_featOk[GF_ENEMY_MODES])) return false; // v9.3b stun fix
    if (IsObjFeat(f) && (!g_objTablesOk || !g_featOk[GF_OBJ_PANEL])) return false;             // v9.3: on the panel gate
    if (f == GF_NOCLIP && !g_featOk[GF_JUMPTO]) return false;                                  // v9.3b: exit = JumpApply
    if (f == GF_EXP_ACTIONS && !(GPFeatureOk(GF_OBJ_MSGS) && GPFeatureOk(GF_ENEMY_OPS))) return false; // v9.3b: built on both
    if (f == GF_SECWARP && !(g_featOk[GF_JUMPTO] && g_featOk[GF_LIVELIST])) return false;          // v9.3c: gates, undo, walk
    if (f == GF_MSGTAP && !g_tapTablesOk) return false;                                        // v9.4: generated slot tables
    if (f == GF_SPAWN && !GPFeatureOk(GF_OBJ_MSGS)) return false;                              // v9.5 spcore: 0x75 / 0x21 / 0xBB / 0x22 sends
    if (f == GF_VISION && !g_visTablesOk) return false;                                        // v9.5: generated class / default tables
    return true;
}
const char* GPFeatureName(int f) { return (f >= 0 && f < GF_COUNT) ? kFeatNames[f] : "?"; }
const char* GPFeatureWhy(int f) {
    if (f < 0 || f >= GF_COUNT) return "?";
    if (!g_gpActive) return "GPigMAN inactive";
    if (!g_featOk[f]) return g_featWhy[f];
    if (NeedsTick(f) && !(g_featOk[GF_TICK] && g_tickHooked)) return "tick executor not installed";
    if (IsEnemyFeat(f) && !g_enemyTablesOk) return g_enemyTablesWhy;
    if (f != GF_ENEMY_PANEL && IsEnemyFeat(f) && !g_featOk[GF_ENEMY_PANEL]) return g_featWhy[GF_ENEMY_PANEL];
    if ((f == GF_ENEMY_MODES || f == GF_ENEMY_STUN || f == GF_ENEMY_STUN_MODE) && !g_featOk[GF_ENEMY_OPS]) return g_featWhy[GF_ENEMY_OPS];
    if (f == GF_ENEMY_STUN_MODE && !g_featOk[GF_ENEMY_STUN]) return g_featWhy[GF_ENEMY_STUN];
    if (f == GF_ENEMY_STUN_MODE && !g_featOk[GF_ENEMY_MODES]) return g_featWhy[GF_ENEMY_MODES];
    if (IsObjFeat(f) && !g_objTablesOk) return g_objTablesWhy;
    if (IsObjFeat(f) && !g_featOk[GF_OBJ_PANEL]) return g_featWhy[GF_OBJ_PANEL];
    if (f == GF_NOCLIP && !g_featOk[GF_JUMPTO]) return g_featWhy[GF_JUMPTO];
    if (f == GF_EXP_ACTIONS && !GPFeatureOk(GF_OBJ_MSGS)) return GPFeatureWhy(GF_OBJ_MSGS);
    if (f == GF_EXP_ACTIONS && !GPFeatureOk(GF_ENEMY_OPS)) return GPFeatureWhy(GF_ENEMY_OPS);
    if (f == GF_SECWARP && !g_featOk[GF_JUMPTO]) return g_featWhy[GF_JUMPTO];
    if (f == GF_SECWARP && !g_featOk[GF_LIVELIST]) return g_featWhy[GF_LIVELIST];
    if (f == GF_MSGTAP && !g_tapTablesOk) return g_tapTablesWhy;
    if (f == GF_SPAWN && !GPFeatureOk(GF_OBJ_MSGS)) return GPFeatureWhy(GF_OBJ_MSGS);
    if (f == GF_VISION && !g_visTablesOk) return g_visTablesWhy; // v9.5
    return "";
}
int GPSigsMatched() { return g_sigMatched; }
int GPSigsTotal() { return kGPigSigCount; }

// ============================================================================================
// Names
// ============================================================================================
const char* GPFlowName(int f) {
    switch (f) {
    case 1: return "Boot"; case 2: return "Loading"; case 3: return "Game"; case 4: return "Pause";
    case 5: return "Teleporting"; case 6: return "Cutscene"; case 7: return "Movie"; case 8: return "WaitZone";
    case 9: return "CameraCutWaitZone"; case 0xA: return "PreLoading"; case 0xB: return "PostGame";
    case 0x10: return "FrontEnd"; case 0x11: return "LevelSelect"; case 0x16: return "PreBoot";
    case 0x17: return "LoadHUD"; case -1: return "-";
    default: return "?";
    }
}

const char* GPTrigTypeName(int type) {
    return (type >= 0 && type < 174) ? kGfTrigTypes[type].name : "?";
}

const char* GPItemName(DWORD h) {
    switch (h) {
    case 0x40050001: return "Electro-Whip"; case 0x40050002: return "Plasma Gun";
    case 0x40050003: return "Mooch Transmitter"; case 0x40050004: return "gadget 04 (always owned)";
    case 0x40050005: return "Magnetic Grapple"; case 0x40050006: return "gadget 06 (always owned)";
    case 0x40050007: return "Saberlizer"; case 0x40050008: return "NanoHacker";
    case 0x40050009: return "Freeze Gun"; case 0x4005000A: return "Flame Thrower";
    case 0x4005000B: return "Shot Bolter"; case 0x4005000C: return "Cluster Rifle";
    case 0x4005000D: return "Upg: Plasma ammo cap"; case 0x4005000E: return "Upg: Cluster ammo cap";
    case 0x4005000F: return "Upg: Shot Bolter ammo cap"; case 0x40050010: return "Upg: Flame fuel cap";
    case 0x40050011: return "Upg: Freeze ammo cap"; case 0x40050012: return "Upg: NanoHacker ammo cap";
    case 0x40050013: return "Upg: Mooch time"; case 0x40050014: return "Upg: Darwin health";
    case 0x40050015: return "Upg: Mooch health"; case 0x40050016: return "Darwin HP (mirror)";
    case 0x40050017: return "Mooch HP (mirror)";
    case 0x40130001: return "Ammo: Plasma"; case 0x40130002: return "SaberSense chips";
    case 0x40130003: return "Ammo: NanoHacker"; case 0x40130004: return "Ammo: Freeze";
    case 0x40130005: return "Ammo: Fuel"; case 0x40130006: return "Ammo: Shot Bolts";
    case 0x40130007: return "Ammo: Cluster";
    default: return "";
    }
}

// ============================================================================================
// Game access helpers (all callers run on the main thread)
// ============================================================================================
#define INV_ADDR 0x00915458u
typedef int(__fastcall* AddItem_t)(void* inv, void* edx, DWORD hash, int count, int max, int absCount, int absMax); // 0x49D430 ret 0x14
typedef int(__fastcall* GetCount_t)(void* inv, void* edx, DWORD hash);  // 0x49CFD0 ret 4
typedef void(__fastcall* Refill_t)(void* inv, void* edx, DWORD hash);   // 0x49D560 ret 4
typedef void(__fastcall* Store_t)(void* inv, void* edx, DWORD block);   // 0x49D080 ret 4 (0 = progress block)
typedef void(__fastcall* UpdTrig_t)(void* env, void* edx);              // 0x4730A0 thiscall, no args
static const AddItem_t GameAddItem = (AddItem_t)0x0049D430;
static const GetCount_t GameGetCount = (GetCount_t)0x0049CFD0;
static const Refill_t GameRefill = (Refill_t)0x0049D560;
static const Store_t GameStoreSnapshot = (Store_t)0x0049D080;
static const UpdTrig_t GameUpdateTriggers = (UpdTrig_t)0x004730A0;

static DWORD HealthComp(int who) { // who 0 = Darwin [0x9128DC] (item 0x40050016), 1 = Mooch [0x9128E8] (0x40050017)
    DWORD e = Rd(who ? 0x009128E8 : 0x009128DC);
    if (!e || !Readable((void*)e, 0x150)) return 0;
    DWORD h = Rd(e + 0x144);
    if (!h || !Readable((void*)h, 0x630)) return 0;
    DWORD c = h + 0x5A0;
    if (Rd(c + 0x88) != (who ? 0x40050017u : 0x40050016u)) return 0;
    return c;
}

static DWORD FindInvItem(DWORD hash) { // replica of FindItem 0x49D030: six arrays at INV+4+k*0x18
    for (int k = 0; k < 6; k++) {
        DWORD arr = INV_ADDR + 4 + k * 0x18;
        DWORD n = Rd(arr + 0x0C), data = Rd(arr + 0x10);
        if (!data || n > 1000) continue;
        for (DWORD i = 0; i < n; i++)
            if (Rd(data + i * 0x14 + 8) == hash) return data + i * 0x14;
    }
    return 0;
}

static int LivesMax() {
    BYTE d = *(const volatile BYTE*)0x008FC7F8;
    return (int)Rd(0x008FC80C + 4 * (d > 3 ? 3 : d));
}

static bool InvLoaded() { return Rd(0x009144FC) != 0 && Rd(0x00914500) != 0; }

// ============================================================================================
// Executor
// ============================================================================================
enum { DRAIN_TICK = 0, DRAIN_FRAME = 1 };
struct GPReq {
    int action, a0, a1, drain, flow; DWORD when;
    int op; float fa; GPEnemyRef ref; // ACT_ENEMY only (v1.1)
    GPObjReq obj;                     // ACT_OBJ only (v1.3)
    DWORD rpcId;                      // v9.4: MCP call serial (GPRpcEnqueueId at queue time), 0 = the overlay UI
};
static CRITICAL_SECTION g_qCs;
static GPReq g_q[32];
static int g_qn = 0;

const char* GPActionName(int a) {
    switch (a) {
    case ACT_LEVELSELECT: return "OpenLevelSelect"; case ACT_HP_REFILL: return "RefillHP";
    case ACT_HP_SET: return "SetHP"; case ACT_GIVE_GADGETS: return "GiveWeaponsGadgets";
    case ACT_GIVE_UPGRADES: return "GiveUpgrades"; case ACT_REFILL_AMMO: return "RefillAmmo";
    case ACT_LIVES_SET: return "SetLives"; case ACT_GOD_OFF: return "GodModeOff";
    case ACT_ENEMY: return "Enemy"; case ACT_OBJ: return "Object";
    default: return "?";
    }
}

static int ActionFeature(int a) {
    switch (a) {
    case ACT_LEVELSELECT: return GF_LEVELSELECT;
    case ACT_HP_REFILL: case ACT_HP_SET: return GF_HEALTH;
    case ACT_GOD_OFF: return GF_GOD;
    case ACT_GIVE_GADGETS: case ACT_GIVE_UPGRADES: case ACT_REFILL_AMMO: return GF_GIVE;
    case ACT_LIVES_SET: return GF_LIVES;
    case ACT_ENEMY: return GF_ENEMY_OPS;
    case ACT_OBJ: return GF_OBJ_PANEL;
    default: return -1;
    }
}

// v1.5 lock rule (user answer 2026-11-09 "every action requires a LOCK"): an object request acts on the locked trigger, or
// on a trigger the lock's own panel names (via = the lock: its parent for "Enable parent"). Checked when queued and again
// in the TICK drain (an Unlock / Release in between drops the request). NULL = allowed.
static const char* ObjLockRule(const GPObjReq& o) {
    if (!o.via || o.via == o.ref.t)
        return GPLockIs(o.ref.t, o.ref.tVt, o.ref.sub, o.ref.idx) ? NULL : "the trigger is not the focused target (focus it first)";
    GPLock lk;
    return (GPLockGet(&lk) && lk.t == o.via) ? NULL : "issued from a focus that is gone";
}

bool GPQueue(int action, int a0, int a1) {
    int f = ActionFeature(action);
    if (f < 0 || !GPFeatureOk(f)) { GPLogNow("action %s refused: %s", GPActionName(action), GPFeatureWhy(f)); return false; }
    if (action == ACT_ENEMY || action == ACT_OBJ) { GPLogNow("action %s refused: use GPQueueEnemy / GPQueueObj", GPActionName(action)); return false; }
    GPReq r;
    memset(&r, 0, sizeof(r));
    r.action = action; r.a0 = a0; r.a1 = a1;
    r.drain = action == ACT_LEVELSELECT ? DRAIN_FRAME : DRAIN_TICK;
    r.flow = action == ACT_LEVELSELECT ? 0x10 : 3;
    r.when = GetTickCount();
    r.rpcId = GPRpcEnqueueId();
    bool ok = false;
    EnterCriticalSection(&g_qCs);
    if (g_qn < 32) { g_q[g_qn++] = r; ok = true; }
    LeaveCriticalSection(&g_qCs);
    GPLog("queued %s(%d,%d)%s", GPActionName(action), a0, a1, ok ? "" : " - queue full, dropped");
    return ok;
}

bool GPQueueEnemy(const GPEnemyRef& ref, int op, int ia, float fa) {
    const int feat = GPEnemyOpFeature(op); // v9.3a: Modes / Stun ops have their own gates
    if (!GPFeatureOk(feat)) { GPLogNow("enemy %s refused: %s", GPEnemyOpName(op), GPFeatureWhy(feat)); return false; }
    if (op <= EOP_NONE || op >= EOP_COUNT || !ref.t) { GPLogNow("enemy op %d refused: bad request", op); return false; }
    if (!GPLockIs(ref.t, ref.tVt, ref.sub, ref.idx)) { // v1.5 lock rule (user answer 2026-11-09): only the locked target
        GPLogNow("enemy %s refused: trigger 0x%08X #%u is not the focused target (focus it first)", GPEnemyOpName(op), ref.t, (unsigned)ref.idx);
        return false;
    }
    GPReq r;
    memset(&r, 0, sizeof(r));
    r.action = ACT_ENEMY; r.a0 = ia; r.a1 = 0; r.drain = DRAIN_TICK; r.flow = 3; r.when = GetTickCount();
    r.op = op; r.fa = fa; r.ref = ref;
    r.rpcId = GPRpcEnqueueId();
    bool ok = false;
    EnterCriticalSection(&g_qCs);
    if (g_qn < 32) { g_q[g_qn++] = r; ok = true; }
    LeaveCriticalSection(&g_qCs);
    GPLog("queued enemy %s(%d, %.2f) on trigger 0x%08X #%u%s", GPEnemyOpName(op), ia, fa, ref.t, (unsigned)ref.idx,
          ok ? "" : " - queue full, dropped");
    return ok;
}

bool GPQueueObj(const GPObjReq& o) {
    const int feat = GPObjOpFeature(o.op);
    if (feat < 0 || !GPFeatureOk(feat)) { GPLogNow("object %s refused: %s", GPObjOpName(o.op), feat < 0 ? "bad request" : GPFeatureWhy(feat)); return false; }
    if (o.op <= OOP_NONE || o.op >= OOP_COUNT || !o.ref.t) { GPLogNow("object op %d refused: bad request", o.op); return false; }
    const char* lw = ObjLockRule(o);
    if (lw) { GPLogNow("object %s refused: %s", GPObjOpName(o.op), lw); return false; }
    GPReq r;
    memset(&r, 0, sizeof(r));
    r.action = ACT_OBJ; r.drain = DRAIN_TICK; r.flow = 3; r.when = GetTickCount(); r.obj = o;
    r.rpcId = GPRpcEnqueueId();
    bool ok = false;
    EnterCriticalSection(&g_qCs);
    if (g_qn < 32) { g_q[g_qn++] = r; ok = true; }
    LeaveCriticalSection(&g_qCs);
    GPLog("queued object %s(0x%X, 0x%X) on trigger 0x%08X #%u%s", GPObjOpName(o.op), o.a, o.b, o.ref.t, (unsigned)o.ref.idx,
          ok ? "" : " - queue full, dropped");
    return ok;
}

static int TakeRequests(int drain, GPReq* out, int max) {
    int n = 0;
    EnterCriticalSection(&g_qCs);
    int w = 0;
    for (int i = 0; i < g_qn; i++) {
        if (g_q[i].drain == drain && n < max) out[n++] = g_q[i];
        else g_q[w++] = g_q[i];
    }
    g_qn = w;
    LeaveCriticalSection(&g_qCs);
    return n;
}

// v9.4 MCP: [MCP] Server / AllowActions switched off -> every queued request of the assistant goes (main thread; the
// overlay's own requests stay). gpig_rpc.cpp answers the calls "not run".
void GPQueuePurgeRpc() {
    if (!g_gpActive) return;
    int n = 0;
    EnterCriticalSection(&g_qCs);
    int w = 0;
    for (int i = 0; i < g_qn; i++) {
        if (g_q[i].rpcId) n++;
        else g_q[w++] = g_q[i];
    }
    g_qn = w;
    LeaveCriticalSection(&g_qCs);
    if (n) GPLogNow("[MCP] %d queued assistant request(s) dropped", n);
}
int GPQueueRpcCount() { // gpig_rpc.cpp keeps at most 8 of the 32 slots for the assistant
    if (!g_gpActive) return 0;
    int n = 0;
    EnterCriticalSection(&g_qCs);
    for (int i = 0; i < g_qn; i++) if (g_q[i].rpcId) n++;
    LeaveCriticalSection(&g_qCs);
    return n;
}

// ---- actions (main thread, inside a drain, flow already checked) ----
static void DoGive(const DWORD* hashes, const int* levels, int n, const char* what) {
    void* inv = (void*)INV_ADDR;
    volatile BYTE* bypass = (volatile BYTE*)0x009154EC; // IsAllowed bypass (the engine uses it too, 0x4606F7)
    BYTE sv = *bypass;
    *bypass = 1;
    int changed = 0;
    for (int i = 0; i < n; i++) {
        int before = GameGetCount(inv, 0, hashes[i]);
        if (before < levels[i]) {
            GameAddItem(inv, 0, hashes[i], 0, levels[i], 0, 1);          // max := level (absolute)
            GameAddItem(inv, 0, hashes[i], levels[i], 0, 1, 0);          // count := level (absolute)
            int after = GameGetCount(inv, 0, hashes[i]);
            GPLog("  %s 0x%08X %s: %d -> %d", what, hashes[i], GPItemName(hashes[i]), before, after);
            changed++;
        }
    }
    *bypass = sv;
    GPLogNow("%s: %d of %d items raised", what, changed, n);
}

static void RefillList(const DWORD* hashes, int n) {
    void* inv = (void*)INV_ADDR;
    volatile BYTE* bypass = (volatile BYTE*)0x009154EC;
    BYTE sv = *bypass;
    *bypass = 1;
    for (int i = 0; i < n; i++)
        if (FindInvItem(hashes[i])) GameRefill(inv, 0, hashes[i]);
    *bypass = sv;
}

static void MaybeCommit(int commit) {
    if (!commit) return;
    if (!Rd(0x00913878)) { GPLogNow("commit skipped: no progress block [0x913878]"); return; } // 0x49D080(0) derefs it
    GameStoreSnapshot((void*)INV_ADDR, 0, 0);
    GPLogNow("inventory snapshot stored (StoreSnapshot 0x49D080(0)): survives respawn/warp and goes into the next save");
}

static int RunAction(const GPReq& r) { // 2 = run again next tick (ACT_OBJ only), else 0
    const DWORD inv = INV_ADDR;
    switch (r.action) {
    case ACT_LEVELSELECT: {
        DWORD mgr = Rd(0x00915A84);
        if (!mgr || Rd(mgr) != 0x0071ACCC) { GPLogNow("OpenLevelSelect: menu manager not found"); return 0; }
        DWORD cur = Rd(mgr + 0x44), req = Rd(mgr + 0x4C);
        if (cur != 0x0F || req != 0) { GPLogNow("OpenLevelSelect refused: current menu 0x%X, pending 0x%X (needs the main menu 0xF)", cur, req); return 0; }
        *(volatile DWORD*)(mgr + 0x4C) = 0x0E;
        GPLogNow("OpenLevelSelect: [mgr 0x%08X +0x4C] = 0x0E (hidden Level Select requested from main menu)", mgr);
        return 0;
    }
    case ACT_HP_REFILL: case ACT_HP_SET: {
        int who = r.a0 ? 1 : 0;
        DWORD hash = who ? 0x40050017 : 0x40050016;
        if (!HealthComp(who)) { GPLogNow("%s: %s not spawned / health component not found", GPActionName(r.action), who ? "Mooch" : "Darwin"); return 0; }
        DWORD it = FindInvItem(hash);
        if (!it) { GPLogNow("%s: inventory item 0x%08X missing", GPActionName(r.action), hash); return 0; }
        int before = (int)Rd(it + 0x0C), mx = (int)Rd(it + 0x10);
        if (r.action == ACT_HP_REFILL) GameRefill((void*)inv, 0, hash);
        else {
            int v = r.a1 < 1 ? 1 : (r.a1 > mx ? mx : r.a1);
            GameAddItem((void*)inv, 0, hash, v, 0, 1, 0); // count := v, max unchanged
        }
        GPLogNow("%s %s: HP %d -> %d (max %d)", GPActionName(r.action), who ? "Mooch" : "Darwin", before, (int)Rd(it + 0x0C), mx);
        return 0;
    }
    case ACT_GOD_OFF: {
        for (int who = 0; who < 2; who++) {
            DWORD c = HealthComp(who);
            if (c) *(volatile float*)(c + 0x4C) = 0.0f;
        }
        GPLogNow("god mode off: damage-block timers cleared");
        return 0;
    }
    case ACT_GIVE_GADGETS: {
        if (!InvLoaded()) { GPLogNow("GiveWeaponsGadgets: msc_invitm not loaded"); return 0; }
        static const DWORD h[] = {0x40050001, 0x40050002, 0x40050003, 0x40050004, 0x40050005, 0x40050006,
                                  0x40050007, 0x40050008, 0x40050009, 0x4005000A, 0x4005000B, 0x4005000C};
        static const int l[] = {2, 1, 1, 1, 1, 1, 2, 2, 1, 1, 1, 2};
        DoGive(h, l, 12, "GiveWeaponsGadgets");
        static const DWORD ammo[] = {0x40130001, 0x40130003, 0x40130004, 0x40130005, 0x40130006, 0x40130007};
        RefillList(ammo, 6);
        MaybeCommit(r.a0);
        return 0;
    }
    case ACT_GIVE_UPGRADES: {
        if (!InvLoaded()) { GPLogNow("GiveUpgrades: msc_invitm not loaded"); return 0; }
        static const DWORD h[] = {0x4005000D, 0x4005000E, 0x4005000F, 0x40050010, 0x40050011, 0x40050012,
                                  0x40050013, 0x40050014, 0x40050015};
        static const int l[] = {6, 6, 6, 6, 6, 6, 6, 5, 3};
        DoGive(h, l, 9, "GiveUpgrades");
        static const DWORD refill[] = {0x40130001, 0x40130003, 0x40130004, 0x40130005, 0x40130006, 0x40130007,
                                       0x40050016, 0x40050017};
        RefillList(refill, 8);
        MaybeCommit(r.a0);
        return 0;
    }
    case ACT_REFILL_AMMO: {
        if (!InvLoaded()) { GPLogNow("RefillAmmo: msc_invitm not loaded"); return 0; }
        static const DWORD ammo[] = {0x40130001, 0x40130003, 0x40130004, 0x40130005, 0x40130006, 0x40130007};
        RefillList(ammo, 6);
        GPLogNow("RefillAmmo: Plasma/NanoHacker/Freeze/Fuel/ShotBolts/Cluster refilled to max");
        MaybeCommit(r.a0);
        return 0;
    }
    case ACT_LIVES_SET: {
        int v = r.a0 < 0 ? 0 : (r.a0 > 99 ? 99 : r.a0);
        int before = (int)Rd(inv);
        *(volatile DWORD*)inv = (DWORD)v;
        GPLogNow("SetLives: %d -> %d (difficulty max %d)", before, v, LivesMax());
        return 0;
    }
    case ACT_ENEMY:
        GPEnemyRunOp(r.ref, r.op, r.a0, r.fa); // TICK drain, flow 3; re-resolves the target itself
        return 0;
    case ACT_OBJ:
        return GPObjRunOp(r.obj); // TICK drain, flow 3; own SEH + fingerprint check; 2 = retry next tick
    }
    return 0;
}

// ---- exception record for the "aborted" log lines (main thread) ----
// GPSehCapture is the __except filter: it copies code, faulting address and, for an access violation, the access kind and
// the data address into rec[4] = {code, address, kind, data} and answers EXCEPTION_EXECUTE_HANDLER. GPSehDescribe formats
// that record as "code 0xC0000005 at GForce.exe+0x15D00 (0x00415D00), read of 0x00000068". The handler that catches it
// has unwound engine code in the middle of its work (locks, counters, half-built objects stay as they were): nothing
// after such an abort counts as recovered.
int GPSehCapture(EXCEPTION_POINTERS* ep, DWORD* rec) {
    rec[0] = rec[1] = rec[2] = rec[3] = 0;
    if (ep && ep->ExceptionRecord) {
        const EXCEPTION_RECORD* er = ep->ExceptionRecord;
        rec[0] = er->ExceptionCode;
        rec[1] = (DWORD)(ULONG_PTR)er->ExceptionAddress;
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            rec[2] = (DWORD)er->ExceptionInformation[0] + 1; // 1 read, 2 write, 9 execute (DEP)
            rec[3] = (DWORD)er->ExceptionInformation[1];
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void GPSehDescribe(const DWORD* rec, char* buf, size_t cap) {
    char mod[64] = "";
    DWORD off = 0;
    HMODULE hm = NULL;
    if (rec[1] && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     (LPCSTR)(ULONG_PTR)rec[1], &hm) && hm) {
        char path[MAX_PATH];
        const DWORD n = GetModuleFileNameA(hm, path, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            const char* base = path;
            for (const char* p = path; *p; p++) if (*p == '\\' || *p == '/') base = p + 1;
            strncpy_s(mod, sizeof(mod), base, _TRUNCATE);
            off = rec[1] - (DWORD)(ULONG_PTR)hm;
        }
    }
    const char* kind = rec[2] == 1 ? "read of" : rec[2] == 2 ? "write to" : rec[2] == 9 ? "execute at" : rec[2] ? "access to" : "";
    char at[96];
    if (mod[0]) _snprintf_s(at, sizeof(at), _TRUNCATE, "%s+0x%X (0x%08X)", mod, off, rec[1]);
    else _snprintf_s(at, sizeof(at), _TRUNCATE, "0x%08X (no module)", rec[1]);
    if (kind[0]) _snprintf_s(buf, cap, _TRUNCATE, "code 0x%08X at %s, %s 0x%08X", rec[0], at, kind, rec[3]);
    else _snprintf_s(buf, cap, _TRUNCATE, "code 0x%08X at %s", rec[0], at);
}

static DWORD g_actSeh[4]; // main thread: the record of the last RunActionSEH abort
// gpig_objact.cpp: engine-abort latch (refuses its engine sends / object actions until a level reload) and its per-frame reset
void GPObjAbortNote(const char* what);
void GPObjAbortEpoch(int flow);

static int RunActionSEH(const GPReq* r, int* res) { // 1 = ran (*res = RunAction result), 0 = exception (g_actSeh)
    __try {
        *res = RunAction(*r);
        return 1;
    } __except (GPSehCapture(GetExceptionInformation(), g_actSeh)) {
        return 0;
    }
}

static void Drain(int drain, int flow) {
    GPReq reqs[32];
    int n = TakeRequests(drain, reqs, 32);
    DWORD now = GetTickCount();
    for (int i = 0; i < n; i++) {
        const GPReq& r = reqs[i];
        if (now - r.when > 3000) {
            if (r.action == ACT_OBJ) GPObjExpired(r.obj); // v9.3a fix pass: also in the Target tab's Action log
            GPLogNow("%s expired (not run within 3 s)", GPActionName(r.action));
            if (r.rpcId) GPRpcOnReqDone(r.rpcId, GPRD_EXPIRED, 0, ""); // v9.4: the assistant gets "expired, not run"
            continue;
        }
        if (flow != r.flow) { // not the right state yet: keep it until it expires
            EnterCriticalSection(&g_qCs);
            if (g_qn < 32) g_q[g_qn++] = r;
            LeaveCriticalSection(&g_qCs);
            continue;
        }
        // v1.5 lock rule, re-checked in the drain: Release / another lock since the click drops the request
        const char* lw = r.action == ACT_ENEMY ? (GPLockIs(r.ref.t, r.ref.tVt, r.ref.sub, r.ref.idx) ? NULL : "the target is no longer focused")
                         : r.action == ACT_OBJ ? ObjLockRule(r.obj) : NULL;
        if (lw) {
            if (r.action == ACT_OBJ) GPObjExpired(r.obj);
            GPLogNow("%s %s dropped: %s", GPActionName(r.action), r.action == ACT_ENEMY ? GPEnemyOpName(r.op) : GPObjOpName(r.obj.op), lw);
            if (r.rpcId) GPRpcOnReqDone(r.rpcId, GPRD_DROPPED, 0, lw); // v9.4: the assistant gets "not run: <lock rule>"
            continue;
        }
        // v9.4: an assistant request runs only if its call is still waiting (a timed-out / cancelled call never runs late)
        if (r.rpcId && !GPRpcClaim(r.rpcId)) { GPLog("[MCP] #%u %s skipped: the call was cancelled or timed out", r.rpcId, GPActionName(r.action)); continue; }
        int res = 0;
        if (!RunActionSEH(&r, &res)) {
            char ex[160];
            GPSehDescribe(g_actSeh, ex, sizeof(ex));
            GPLogNow("%s raised an exception and was aborted (%s): the engine call stopped mid-way, not recovered; "
                     "the game may be unstable until a level reload", GPActionName(r.action), ex);
            char ab[200];
            _snprintf_s(ab, sizeof(ab), _TRUNCATE, "%s aborted (%s)", GPActionName(r.action), ex);
            GPObjAbortNote(ab);
            if (r.rpcId) GPRpcOnReqDone(r.rpcId, GPRD_EXCEPTION, 0, "");
        } else if (res == 2) { // v1.3: ACT_OBJ deferred (one message per trigger per tick / onmessage thread busy)
            EnterCriticalSection(&g_qCs);
            if (g_qn < 32) g_q[g_qn++] = r;
            LeaveCriticalSection(&g_qCs);
            if (r.rpcId) GPRpcOnReqDone(r.rpcId, GPRD_DEFERRED, 0, ""); // waits again (claimed again next tick)
        } else if (r.rpcId) {
            GPRpcOnReqDone(r.rpcId, GPRD_RAN, 0, ""); // result = GPRpcSetOutcome of the run, else its captured log lines
        }
    }
}

// Per-tick continuous effects (god mode, infinite lives), plus queued TICK actions.
static bool g_godApplied = false; // main thread only: timers were raised and must be cleared on OFF

static void TickBody() {
    GPTapTickBegin();                                // v9.4: MCP message tap nesting depth back to 0
    GPObjTickBegin();                                // v1.3: per-tick message limiter (Object actions panel)
    Drain(DRAIN_TICK, 3);
    GPPlayerTick();                                  // v1.4: noclip upkeep, noclip / jump requests, jump watch (own SEH frame)
    VrFpTick();                                      // VR first person: all-fours key, stance rules, eye casts (gpig_vr_fp.cpp)
    GPSpawnTick();                                   // v9.5 spcore: spawner jobs / record ops (own SEH frame, one step per tick)
    if (GPFeatureOk(GF_OBJ_PANEL)) GPObjTick();      // v1.3: 60-tick watch after an object action (own SEH frame)
    if (GPFeatureOk(GF_ENEMY_PANEL)) GPEnemyTick(); // F15 pending latch + trace (own SEH frame)
    GPHighlightTick();                               // v9.2: bounds of the locked target (own SEH frame)
    if (g_godMode && GPFeatureOk(GF_GOD)) {
        for (int who = 0; who < 2; who++) {
            DWORD c = HealthComp(who);
            if (c) *(volatile float*)(c + 0x4C) = 1.0e6f; // slot-0 damage-block timer (Set 0x53EB30 checks it)
        }
        g_godApplied = true;
    } else if (g_godApplied) {
        // OFF: clear on the first flow-3 tick after the switch (a queued request could expire in pause/cutscene
        // flows and leave a 1e6 s timer behind = permanent invulnerability; review fix).
        for (int who = 0; who < 2; who++) {
            DWORD c = HealthComp(who);
            if (c) *(volatile float*)(c + 0x4C) = 0.0f;
        }
        g_godApplied = false;
        GPLogNow("god mode off: damage-block timers cleared");
    }
    if (g_infLives && GPFeatureOk(GF_LIVES)) {
        int mx = LivesMax();
        if ((int)Rd(INV_ADDR) < mx) *(volatile DWORD*)INV_ADDR = (DWORD)mx;
    }
}

static DWORD g_tickSeh[4]; // main thread: the record of the last TickBodySEH abort

static int TickBodySEH() {
    __try {
        TickBody();
        return 1;
    } __except (GPSehCapture(GetExceptionInformation(), g_tickSeh)) {
        return 0;
    }
}

static void __fastcall Hook_Tick(void* env, void* edx) {
    DWORD tid = GetCurrentThreadId();
    if (!g_tidTick) { g_tidTick = tid; GPLog("thread: first TICK on tid %u (main %u)", tid, g_mainTid); }
    if (tid == g_mainTid) {
        // VR body (gpig_vr_body.cpp): the flat test's restore, in VR a backstop. First and in every flow, so neither a flow
        // change since Present nor an exception in TickBody leaves the edits in place for this update (memory writes in
        // the unit's own SEH blocks, no game call)
        VrBodyTick();
        if (GameFlowId() == 3 && !TickBodySEH()) {
            InterlockedExchange(&g_godMode, 0);
            InterlockedExchange(&g_infLives, 0);
            GPEnemyCancelAll();
            GPObjCancelAll();
            GPPlayerOnFault(); // v1.4: jump request dropped; noclip leaves (placed) in the next good flow-3 tick
            GPSpawnCancelAll("TICK exception"); // v9.5 spcore
            char ex[160];
            GPSehDescribe(g_tickSeh, ex, sizeof(ex));
            GPLogNow("TICK body raised an exception (%s): god mode / infinite lives / enemy trace / object watch switched off; "
                     "engine code may have stopped mid-way, the game may be unstable until a level reload", ex);
            char ab[200];
            _snprintf_s(ab, sizeof(ab), _TRUNCATE, "TICK body aborted (%s)", ex);
            GPObjAbortNote(ab);
            GPRpcOnFault("TICK body exception"); // v9.4: event + a claimed assistant call is answered "exception"
        }
    } else {
        static bool warned = false;
        if (!warned) { warned = true; GPLogNow("TICK on tid %u != main %u: actions disabled on this thread", tid, g_mainTid); }
    }
    GameUpdateTriggers(env, edx);
}

void GPDrainFrame() {
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    __try {
        GPObjAbortEpoch(GameFlowId()); // engine-abort latch: cleared once a level reload is seen
        Drain(DRAIN_FRAME, GameFlowId());
        GPPlayerFrame(); // v1.4: lock epoch (reset flows / map / death) + undo epoch; noclip patches removed on a lock reset
        GPEnemyFrame();  // v1.5: [Target] TraceModes follows the lock (also with the menu closed)
        GPSpawnFrame();  // v9.5 spcore: level epoch + spawner record validation
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPLogNow("FRAME drain raised an exception");
    }
}

void GPig_OnDetach() { // v9.3b: DllMain DLL_PROCESS_DETACH (no-op unless noclip patched something)
    GPPlayerDetach();
    GPRpcDetach(); // v9.4: MCP message-tap slots back to the original functions (memory writes only)
}

static bool PatchRel32(DWORD site, void* hook, DWORD expectDest) {
    BYTE* p = (BYTE*)site;
    if (!Readable(p, 5) || p[0] != 0xE8) return false;
    DWORD dest = site + 5 + *(LONG*)(p + 1);
    if (dest != expectDest) return false;
    DWORD old;
    if (!VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(p + 1), (LONG)((DWORD)hook - (site + 5)));
    VirtualProtect(p + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

bool GPInstallTick() {
    if (g_tickHooked) return true;
    if (!g_featOk[GF_TICK]) { GPLogNow("TICK hook refused: %s", g_featWhy[GF_TICK]); return false; }
    // Re-check right before patching (the sig check ran at Direct3DCreate9).
    if (!BytesAt(0x00458A35, "B9 A8 2A 91 00 E8 61 A6 01 00") || !PatchRel32(0x00458A3A, (void*)&Hook_Tick, 0x004730A0)) {
        GPLogNow("TICK hook: call site 0x458A3A not as expected, executor off");
        return false;
    }
    g_tickHooked = true;
    GPLogNow("TICK hook installed: 0x458A3A call UpdateTriggers -> Hook_Tick -> 0x4730A0");
    return true;
}

// ============================================================================================
// Read-only snapshot for the panels
// ============================================================================================

// v1.1 picker fix (F15 synthesis): dynamic triggers (CreateMonsterTrigger 0x42DBB0: Microwave Berserks, our
// spawns) have +0xFC = 0, so the old check (vtable == kGfTrigTypes[+0xFC].vtable) compared them against
// OB_Static's vtable and rejected them. Now: reverse-look-up the vtable (all 155 constructed types have unique
// vtables, checked against the memdump) and accept +0xFC == type, or +0xFC == 0 for MO_ types of family 0x1E000002.
struct VtIdx { DWORD vt; int ty; };
static VtIdx g_vtIdx[174];
static int g_vtIdxN = -1;

static void BuildVtIndex() {
    int n = 0;
    for (int i = 0; i < 174; i++) {
        if (!kGfTrigTypes[i].vtable) continue;
        VtIdx e = {kGfTrigTypes[i].vtable, i};
        int k = n++;
        while (k > 0 && g_vtIdx[k - 1].vt > e.vt) { g_vtIdx[k] = g_vtIdx[k - 1]; k--; }
        g_vtIdx[k] = e;
    }
    g_vtIdxN = n;
}

int GPTrigTypeFromVt(DWORD vt) {
    if (g_vtIdxN < 0) BuildVtIndex();
    int lo = 0, hi = g_vtIdxN - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_vtIdx[mid].vt == vt) return g_vtIdx[mid].ty;
        if (g_vtIdx[mid].vt < vt) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

bool GPIsMOType(int ty) {
    if (ty < 0 || ty >= 174) return false;
    const char* n = kGfTrigTypes[ty].name;
    return n[0] == 'M' && n[1] == 'O' && n[2] == '_';
}

bool GPTrigValidEx(DWORD t, int* tyOut) { // caller holds an SEH frame
    if (t < 0x10000 || (t & 3)) return false;
    const int ty = GPTrigTypeFromVt(Rd(t));
    if (ty < 0) return false;
    const DWORD fc = Rd(t + 0xFC);
    if (fc != (DWORD)ty && !(fc == 0 && GPIsMOType(ty) && Rd(t + 0x100) == 0x1E000002)) return false;
    if (Rd(t + 0x110) & 2) return false; // dead
    *tyOut = ty;
    return true;
}

// Env list [0x912B6C] (walk pattern 0x42CA87) + child lists [t+0x8C] (0x42FC3E). Caller holds an SEH frame.
struct WalkState { GPTrigVisitor fn; void* ctx; int n; bool stop; };

static void WalkChildren(DWORD t, WalkState* w, int depth) {
    if (depth > 8) return;
    for (DWORD node = Rd(t + 0x8C); node && !w->stop && w->n < 20000; node = Rd(node + 4)) {
        const DWORD c = Rd(node + 8);
        if (!c) continue;
        w->n++;
        if (!w->fn(c, w->ctx)) { w->stop = true; return; }
        WalkChildren(c, w, depth + 1);
    }
}

int GPWalkLiveTriggers(GPTrigVisitor fn, void* ctx) {
    WalkState w = {fn, ctx, 0, false};
    DWORD node = Rd(0x00912B6C);
    while (node && !w.stop && w.n < 20000) {
        const DWORD t = node - 4;
        w.n++;
        if (!fn(t, ctx)) break;
        WalkChildren(t, &w, 0);
        node = Rd(t + 8);
    }
    return w.n;
}

static bool FindVisitor(DWORD t, void* ctx) {
    DWORD* want = (DWORD*)ctx;
    if (t == want[0]) { want[1] = 1; return false; }
    return true;
}

bool GPLiveListContains(DWORD t) {
    DWORD ctx[2] = {t, 0};
    GPWalkLiveTriggers(FindVisitor, ctx);
    return ctx[1] != 0;
}

static void TrigPos(DWORD t, float* p) { // caller holds an SEH frame
    DWORD item = Rd(t + 0xE8);
    const float* src = (item >= 0x10000) ? (const float*)(item + 0xE8) : (const float*)(t + 0xA4);
    p[0] = src[0]; p[1] = src[1]; p[2] = src[2];
}

static void GatherPlayer(GPSnap* s) {
    DWORD e = Rd(0x00912AA4);
    s->ent = e; s->darwin = Rd(0x009128DC); s->mooch = Rd(0x009128E8);
    if (e && Readable((void*)e, 0x150)) {
        const float* p = (const float*)(e + 0xE8);
        s->pos[0] = p[0]; s->pos[1] = p[1]; s->pos[2] = p[2];
        s->yawDeg = *(const float*)(e + 0xCC) * 57.29578f;
        s->entIsMooch = e == s->mooch;
        s->playerOk = true;
    }
    for (int who = 0; who < 2; who++) {
        DWORD c = HealthComp(who);
        if (!c) continue;
        s->hpOk[who] = true;
        s->hp[who] = *(const float*)(c + 0x04);
        s->hpMax[who] = *(const float*)(c + 0x10);
        s->block[who] = *(const float*)(c + 0x4C);
        DWORD it = FindInvItem(who ? 0x40050017 : 0x40050016);
        s->hpItem[who] = it ? (int)Rd(it + 0x0C) : -1;
        s->hpItemMax[who] = it ? (int)Rd(it + 0x10) : -1;
    }
}

static void GatherInventory(GPSnap* s) {
    s->lives = (int)Rd(INV_ADDR);
    s->difficulty = *(const volatile BYTE*)0x008FC7F8;
    s->livesMax = LivesMax();
    s->livesOk = true;
    int n = 0;
    for (int k = 0; k < 6; k++) {
        DWORD arr = INV_ADDR + 4 + k * 0x18;
        DWORD cnt = Rd(arr + 0x0C), data = Rd(arr + 0x10);
        if (!data || cnt > 200 || !Readable((void*)data, cnt * 0x14)) continue;
        for (DWORD i = 0; i < cnt && n < 192; i++) {
            DWORD it = data + i * 0x14;
            s->items[n].hash = Rd(it + 8); s->items[n].count = (int)Rd(it + 0x0C);
            s->items[n].max = (int)Rd(it + 0x10); s->items[n].cat = k;
            n++;
        }
    }
    s->nItems = n;
    s->invOk = true;
}

// ============================================================================================
// v1.5 (proxy v9.3c) unified picker: one live-list walk per frame, three sources, engine-data filters
// Overlay frame / Present only (main thread), reads under SEH.
// ============================================================================================
static const DWORD kPickPad = 0x009905CC, kPickPlayer = 0x00912AA4;           // aim ray pad+0x2774 / +0x2780; controlled item
static const DWORD kScanModeG = 0x0091550C, kScanHoverG = 0x009154F8, kScanNodeG = 0x00915500; // expr 0x471075

float GPPickScore(float tanA, float along) { return tanA + 0.002f * along; } // aim score (cone list, grab, enemy pick)

static const char* const kPickFilterNames[GPPF_FIXED_N] = {"Things (MO/OB/CO)", "Enemies (MO)", "Triggers & logic",
                                                          "Progression", "Containers", "All", "Not spawned"}; // v9.5 spcore: + Not spawned
static const wchar_t* const kPickFilterIni[GPPF_FIXED_N] = {L"Things", L"Enemies", L"Triggers", L"Progression", L"Containers", L"All", L"NotSpawned"};
static const char* const kPickSourceNames[GPPS_COMBO_N] = {"Aim cone", "Nearby"};

static bool PickClassOk(int f) { return f >= GPPF_CLASS && f < GPPF_CLASS + 174 && kGfTrigTypes[f - GPPF_CLASS].vtable != 0; }
static int PickFilterValid(int f) { return (f >= 0 && f < GPPF_FIXED_N) || PickClassOk(f) ? f : GPPF_THINGS; }
int GPPickFilter() { return PickFilterValid((int)ProxyCfg()->pickFilter); }
const char* GPPickSourceName(int src) { return src == GPPS_IDX ? "#idx" : kPickSourceNames[src == GPPS_NEARBY ? 1 : 0]; }

const char* GPPickFilterName(int f, char* buf, size_t cap) {
    f = PickFilterValid(f);
    if (f < GPPF_FIXED_N) strcpy_s(buf, cap, kPickFilterNames[f]);
    else _snprintf_s(buf, cap, _TRUNCATE, "Class:%s", kGfTrigTypes[f - GPPF_CLASS].name);
    return buf;
}

// ini text (gforce_fix.ini [Target] PickFilter): "Things", "Enemies", "Triggers", "Progression", "Containers", "All",
// "Class:<name>"; the display names read too. Settings writes these through GPig_PickFilterIni.
void GPig_PickFilterIni(UINT f, wchar_t* buf, size_t cap) {
    const int v = PickFilterValid((int)f);
    if (v < GPPF_FIXED_N) wcscpy_s(buf, cap, kPickFilterIni[v]);
    else swprintf_s(buf, cap, L"Class:%S", kGfTrigTypes[v - GPPF_CLASS].name);
}

static bool PickNameEq(const wchar_t* s, const char* a) { // ASCII, case-insensitive, whole string
    for (; *s && *a; s++, a++) if (towlower(*s) != (wchar_t)tolower((unsigned char)*a)) return false;
    return !*s && !*a;
}

static void PickTrim(const wchar_t* s, wchar_t* out, size_t cap) { // drops " ; comment" and outer blanks
    while (*s == L' ' || *s == L'\t') s++;
    size_t n = 0;
    for (; s[n] && s[n] != L';' && n + 1 < cap; n++) out[n] = s[n];
    while (n && (out[n - 1] == L' ' || out[n - 1] == L'\t')) n--;
    out[n] = 0;
}

UINT GPig_ParsePickFilter(const wchar_t* s, UINT def) {
    wchar_t t[96];
    PickTrim(s ? s : L"", t, 96);
    if (!t[0]) return def;
    for (int i = 0; i < GPPF_FIXED_N; i++) {
        char a[48];
        WideCharToMultiByte(CP_ACP, 0, kPickFilterIni[i], -1, a, sizeof(a), NULL, NULL);
        if (PickNameEq(t, a) || PickNameEq(t, kPickFilterNames[i])) return (UINT)i;
    }
    if (PickNameEq(t, "Triggers & logic")) return GPPF_LOGIC;
    if (_wcsnicmp(t, L"Class:", 6) == 0) {
        const wchar_t* n = t + 6;
        while (*n == L' ') n++;
        for (int i = 0; i < 174; i++)
            if (kGfTrigTypes[i].vtable && PickNameEq(n, kGfTrigTypes[i].name)) return (UINT)(GPPF_CLASS + i);
    }
    return def;
}

UINT GPig_ParsePickSource(const wchar_t* s, UINT def) {
    wchar_t t[48];
    PickTrim(s ? s : L"", t, 48);
    if (PickNameEq(t, "Aim cone") || PickNameEq(t, "Aim") || PickNameEq(t, "0")) return GPPS_AIM;
    if (PickNameEq(t, "Nearby") || PickNameEq(t, "1")) return GPPS_NEARBY;
    return def;
}

// Filter rule for one live trigger (caller holds an SEH frame). Engine data only: the generated family table (OB / MO /
// CO = things, MO = enemies), the Level logic tier, the container class / visual file, or one exact class.
bool GPPickFilterAccepts(int f, DWORD t, int ty) {
    switch (f) {
    case GPPF_ALL: return true;
    case GPPF_THINGS: case GPPF_ENEMIES: case GPPF_LOGIC: {
        const int ff = GPObjFamilyFlags(Rd(t + 0x100), NULL);
        if (f == GPPF_THINGS) return ff > 0 && (ff & GPFAMF_THING);
        if (f == GPPF_ENEMIES) return ff > 0 && (ff & GPFAMF_ENEMY);
        return ff < 0 || !(ff & GPFAMF_THING); // unknown family = logic
    }
    case GPPF_PROGRESSION: return GPLevelLogicProgression(t);
    case GPPF_CONTAINERS: return GPObjIsContainer(t);
    case GPPF_NOTSPAWNED: return GPSpawnIsNotSpawned(t); // v9.5 spcore: placed MO_ family without a body, not dead
    }
    return PickClassOk(f) && ty == f - GPPF_CLASS;
}

void GPPickCfgNow(GPPickCfg* c, int source, int filter, int idx) {
    const ProxyConfig* pc = ProxyCfg();
    memset(c, 0, sizeof(*c));
    c->source = source >= 0 ? source : (pc->pickSource == GPPS_NEARBY ? GPPS_NEARBY : GPPS_AIM);
    c->filter = PickFilterValid(filter >= 0 ? filter : (int)pc->pickFilter);
    c->range = pc->pickRange >= 5.0f && pc->pickRange <= 200.0f ? pc->pickRange : kDefPickRange;
    c->coneDeg = pc->pickConeDeg >= 2.0f && pc->pickConeDeg <= 45.0f ? pc->pickConeDeg : kDefPickConeDeg;
    c->preferScan = pc->preferScanTarget != 0;
    c->idx = idx;
}

static int ScanTargetSEH(DWORD* out) {
    __try {
        *out = 0;
        if (Rd(kScanModeG) == 0) return 0;
        DWORD t = Rd(kScanHoverG);
        if (!t) {
            const DWORD n = Rd(kScanNodeG);
            t = n ? Rd(n + 8) : 0;
        }
        *out = t;
        return t ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

DWORD GPScanTarget() { // the game's own scan target (what the visor highlights and the Saberlizer aims at)
    if (!GPSigOk("E_ScanTargetExpr")) return 0;
    DWORD t = 0;
    return ScanTargetSEH(&t) == 1 ? t : 0;
}

struct PickCtx {
    int src, filter, idx; bool ray, porgOk; float o[3], d[3], porg[3]; float tanMax, range;
    GPPickCand best[GP_STABLE_MAX]; int nb, nLive, nAcc;
    WORD clsN[174];
};
static PickCtx g_pk; // main thread only (large: off the game's stack)

static void PickInsert(PickCtx* g, const GPPickCand& c) {
    for (int k = 0; k < g->nb; k++) if (g->best[k].t == c.t) return; // listed twice (child + env list)
    int pos = g->nb;
    while (pos > 0 && g->best[pos - 1].score > c.score) pos--;
    if (pos >= GP_STABLE_MAX) return;
    const int last = g->nb < GP_STABLE_MAX ? g->nb : GP_STABLE_MAX - 1;
    for (int k = last; k > pos; k--) g->best[k] = g->best[k - 1];
    g->best[pos] = c;
    if (g->nb < GP_STABLE_MAX) g->nb++;
}

static float AimAngle(const PickCtx* g, const float* p) { // degrees off the aim ray (0 without a ray)
    if (!g->ray) return 0.0f;
    const float v[3] = {p[0] - g->o[0], p[1] - g->o[1], p[2] - g->o[2]};
    const float along = v[0] * g->d[0] + v[1] * g->d[1] + v[2] * g->d[2];
    const float l2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    const float perp = sqrtf(l2 - along * along > 0.0f ? l2 - along * along : 0.0f);
    return atan2f(perp, along) * 57.29578f;
}

// One trigger: own SEH frame, so one stale pointer cannot abort the walk. Geometry first (cheap), then the class count
// (Class: choices = classes in range of the source), then the filter (the #idx source lists every hit).
static void PickProbe(PickCtx* g, DWORD t) {
    __try {
        int ty;
        if (!GPTrigValidEx(t, &ty)) return;
        g->nLive++;
        if (g->src == GPPS_IDX && *(const WORD*)(t + 0x134) != (WORD)g->idx) return;
        float p[3];
        TrigPos(t, p);
        GPPickCand c;
        memset(&c, 0, sizeof(c));
        if (g->src == GPPS_AIM) {
            if (!g->ray) return;
            const float v[3] = {p[0] - g->o[0], p[1] - g->o[1], p[2] - g->o[2]};
            const float along = v[0] * g->d[0] + v[1] * g->d[1] + v[2] * g->d[2];
            if (along < 0.25f || along > g->range) return;
            const float perp2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2] - along * along;
            const float perp = sqrtf(perp2 > 0.0f ? perp2 : 0.0f);
            const float tanA = perp / along;
            if (tanA > g->tanMax && perp > 1.2f) return; // cone, or a close miss (door investigator's PickAimed)
            c.dist = along;
            c.ang = atanf(tanA) * 57.29578f;
            c.score = GPPickScore(tanA, along);
        } else {
            if (g->porgOk) {
                const float dx = p[0] - g->porg[0], dy = p[1] - g->porg[1], dz = p[2] - g->porg[2];
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (g->src == GPPS_NEARBY && d2 > g->range * g->range) return;
                c.dist = sqrtf(d2);
            } else if (g->src == GPPS_NEARBY) {
                return;
            }
            c.ang = AimAngle(g, p);
            c.score = c.dist;
        }
        if (g->clsN[ty] < 0xFFFF) g->clsN[ty]++;
        if (g->src != GPPS_IDX && !GPPickFilterAccepts(g->filter, t, ty)) return;
        g->nAcc++;
        c.t = t; c.tVt = Rd(t); c.sub = Rd(t + 0x104); c.fam = Rd(t + 0x100); c.type = ty;
        c.idx = *(const WORD*)(t + 0x134);
        c.subMap = (BYTE)(*(const WORD*)(t + 0xE4) >> 8); // sub-map slot (multi-sub-map record numbers)
        const DWORD item = Rd(t + 0xE8);
        c.body = item >= 0x10000 && Rd(item + 0x14C) == t;
        const int ff = GPObjFamilyFlags(c.fam, NULL);
        c.isEnemy = ff > 0 && (ff & GPFAMF_ENEMY) != 0;
        PickInsert(g, c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static bool PickVisitor(DWORD t, void* ctx) { PickProbe((PickCtx*)ctx, t); return true; }

static int PickSetupSEH(PickCtx* g) { // aim ray + character position; 0 = no live data
    __try {
        const DWORD pad = Rd(kPickPad);
        if (pad && Readable((void*)(pad + 0x2774), 0x18)) {
            const float* o = (const float*)(pad + 0x2774);
            const float* d = (const float*)(pad + 0x2780);
            const float l2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
            if (l2 > 0.98f && l2 < 1.02f) {
                for (int i = 0; i < 3; i++) { g->o[i] = o[i]; g->d[i] = d[i]; }
                g->ray = true;
            }
        }
        const DWORD pl = Rd(kPickPlayer);
        if (pl && Readable((void*)(pl + 0xE8), 12)) {
            const float* p = (const float*)(pl + 0xE8);
            g->porg[0] = p[0]; g->porg[1] = p[1]; g->porg[2] = p[2];
            g->porgOk = true;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int PickWalkSEH(PickCtx* g) {
    __try {
        if (GPFeatureOk(GF_LIVELIST)) {
            GPWalkLiveTriggers(PickVisitor, g); // also runtime-created triggers (the Init registry misses them)
        } else {
            const DWORD n = Rd(0x00912B90), arr = Rd(0x00912B94);
            if (!arr || n == 0 || n > 20000 || !Readable((void*)arr, n * 4)) return 0;
            for (DWORD i = 0; i < n; i++) PickProbe(g, Rd(arr + 4 * i));
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void PickInit(PickCtx* g, const GPPickCfg& cfg) {
    memset(g, 0, sizeof(*g));
    g->src = cfg.source == GPPS_NEARBY || cfg.source == GPPS_IDX ? cfg.source : GPPS_AIM;
    g->filter = PickFilterValid(cfg.filter);
    g->idx = cfg.idx;
    g->range = cfg.range >= 5.0f && cfg.range <= 200.0f ? cfg.range : kDefPickRange;
    const float cone = cfg.coneDeg >= 2.0f && cfg.coneDeg <= 45.0f ? cfg.coneDeg : kDefPickConeDeg;
    g->tanMax = tanf(cone * 0.017453293f);
}

static void NiceNameSEH(DWORD t, char* buf, size_t cap) {
    buf[0] = 0;
    __try {
        const char* n = GPEnemyNiceName(t);
        if (n) strncpy_s(buf, cap, n, _TRUNCATE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        buf[0] = 0;
    }
}

static int ObjStateSEH(DWORD t, int ty, char* buf, size_t cap) {
    __try {
        return GPObjStateText(t, ty, buf, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(buf, cap, "?");
        return GPST_UNKNOWN;
    }
}

static int CandFromTrigSEH(DWORD t, const PickCtx* g, GPPickCand* c) { // the pinned scan target: same fields as the walk
    __try {
        int ty;
        if (!GPTrigValidEx(t, &ty)) return 0;
        float p[3];
        TrigPos(t, p);
        memset(c, 0, sizeof(*c));
        c->t = t; c->tVt = Rd(t); c->sub = Rd(t + 0x104); c->fam = Rd(t + 0x100); c->type = ty;
        c->idx = *(const WORD*)(t + 0x134);
        c->subMap = (BYTE)(*(const WORD*)(t + 0xE4) >> 8);
        const DWORD item = Rd(t + 0xE8);
        c->body = item >= 0x10000 && Rd(item + 0x14C) == t;
        const int ff = GPObjFamilyFlags(c->fam, NULL);
        c->isEnemy = ff > 0 && (ff & GPFAMF_ENEMY) != 0;
        if (g->porgOk) {
            const float dx = p[0] - g->porg[0], dy = p[1] - g->porg[1], dz = p[2] - g->porg[2];
            c->dist = sqrtf(dx * dx + dy * dy + dz * dz);
        }
        c->ang = AimAngle(g, p);
        c->isScan = true;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Order: score order, re-sorted at most every 250 ms; while cfg.freeze (mouse over the list, a "Really?" armed) rows that
// are still there keep their order, new ones append, gone ones drop (the list widget keeps greyed placeholders). The
// pinned scan target is always row 0.
static DWORD g_pkOrd[GP_STABLE_MAX];
static int g_pkOrdN = 0, g_pkOrdSrc = -1, g_pkOrdFilter = -1, g_pkOrdIdx = -1;
static DWORD g_pkSortTick = 0;

static void PickOrder(PickCtx* g, const GPPickCfg& cfg) {
    const DWORD now = GetTickCount();
    const bool same = g_pkOrdSrc == g->src && g_pkOrdFilter == g->filter && g_pkOrdIdx == g->idx;
    if (same && (cfg.freeze || now - g_pkSortTick < 250)) {
        GPPickCand out[GP_STABLE_MAX];
        bool used[GP_STABLE_MAX] = {};
        int n = 0;
        for (int r = 0; r < g_pkOrdN; r++)
            for (int k = 0; k < g->nb; k++)
                if (!used[k] && g->best[k].t == g_pkOrd[r]) { out[n++] = g->best[k]; used[k] = true; break; }
        for (int k = 0; k < g->nb && n < GP_STABLE_MAX; k++) if (!used[k]) out[n++] = g->best[k];
        memcpy(g->best, out, sizeof(GPPickCand) * (size_t)n);
        g->nb = n;
    } else {
        g_pkSortTick = now;
    }
    g_pkOrdN = g->nb;
    for (int k = 0; k < g->nb; k++) g_pkOrd[k] = g->best[k].t;
    g_pkOrdSrc = g->src; g_pkOrdFilter = g->filter; g_pkOrdIdx = g->idx;
}

static GPPickSnap g_pkCache;
static GPPickCfg g_pkCacheCfg;
static bool g_pkCacheOk = false;
static short g_pkRecentCls[32]; // Class: choices seen in range (a set; the oldest is dropped when full)
static int g_pkRecentN = 0;

static bool PickCfgEq(const GPPickCfg& a, const GPPickCfg& b) {
    return a.source == b.source && a.filter == b.filter && a.range == b.range && a.coneDeg == b.coneDeg &&
           a.preferScan == b.preferScan && a.idx == b.idx && a.freeze == b.freeze && a.detached == b.detached;
}

void GPGatherPick(GPPickSnap* s, const GPPickCfg& cfgIn, int frame) {
    GPPickCfg cfg = cfgIn;
    cfg.filter = PickFilterValid(cfg.filter);
    // v1.6 fix (review 2026-11-10): a detached gather (MCP triggers.near) is invisible to the Target tab's list: no cache,
    // no PickOrder (its idx / source / filter would break the hovered list's freeze), no Class: choices
    const bool ui = !cfg.detached;
    if (ui && g_pkCacheOk && g_pkCache.frame == frame && PickCfgEq(cfg, g_pkCacheCfg)) { // one walk per frame
        if (s != &g_pkCache) memcpy(s, &g_pkCache, sizeof(*s));
        return;
    }
    memset(s, 0, sizeof(*s));
    s->frame = frame;
    s->flow = GameFlowId();
    s->source = cfg.source; s->filter = cfg.filter; s->idx = cfg.idx;
    PickCtx* g = &g_pk;
    PickInit(g, cfg);
    if (!GPFeatureOk(GF_PANEL_TRIG)) strcpy_s(s->why, sizeof(s->why), GPFeatureWhy(GF_PANEL_TRIG));
    else if (s->flow != 3 && s->flow != 4) strcpy_s(s->why, sizeof(s->why), "only in a level (game flow 3 or 4)");
    else if (!PickSetupSEH(g)) strcpy_s(s->why, sizeof(s->why), "aim ray / character unreadable");
    else if (g->src == GPPS_AIM && !g->ray) strcpy_s(s->why, sizeof(s->why), "no aim ray (use Nearby)");
    else if (g->src == GPPS_NEARBY && !g->porgOk) strcpy_s(s->why, sizeof(s->why), "no controlled character");
    else if (g->src == GPPS_IDX && (cfg.idx < 0 || cfg.idx > 0xFFFF)) strcpy_s(s->why, sizeof(s->why), "type a record number");
    else if (!PickWalkSEH(g)) strcpy_s(s->why, sizeof(s->why), "exception while walking the trigger list");
    else s->ok = true;
    s->rayOk = g->ray;
    if (s->ok) {
        if (ui) PickOrder(g, cfg); // detached: plain score order (PickInsert)
        // the visor's scan target pinned as row 0 (whatever source / filter)
        DWORD st = cfg.preferScan ? GPScanTarget() : 0;
        GPPickCand sc;
        if (st && CandFromTrigSEH(st, g, &sc)) {
            int k = 0;
            while (k < g->nb && g->best[k].t != st) k++;
            if (k == g->nb && g->nb == GP_STABLE_MAX) k = GP_STABLE_MAX - 1; // drop the last row
            else if (k == g->nb) g->nb++;
            for (int j = k; j > 0; j--) g->best[j] = g->best[j - 1];
            g->best[0] = sc;
        }
        s->n = g->nb;
        memcpy(s->c, g->best, sizeof(GPPickCand) * (size_t)g->nb);
        s->nLive = g->nLive; s->nAccepted = g->nAcc;
        for (int k = 0; k < s->n; k++) { // state tags for the listed rows only (<= GP_STABLE_MAX)
            GPPickCand& c = s->c[k];
            c.stateKind = GPIsMOType(c.type) ? GPEnemyStateTag(c.t, c.type, c.state, sizeof(c.state)) : -1;
            if (c.stateKind < 0) c.stateKind = ObjStateSEH(c.t, c.type, c.state, sizeof(c.state));
            if (GPIsMOType(c.type) && !c.body) { // v9.5 spcore: a placed enemy without a body shows why ("waiting: box", "killed", ...)
                char sb[40];
                const int sk = GPSpawnStateShort(c.t, c.type, sb, sizeof(sb));
                if (sk >= 0) { c.stateKind = sk; strcpy_s(c.state, sizeof(c.state), sb); }
            }
            if (GPIsMOType(c.type)) NiceNameSEH(c.t, c.name, sizeof(c.name));
            if (GPIsMOType(c.type)) GPSpawnTagName(c.t, c.name, sizeof(c.name)); // v9.5 spcore: "sp#3 " + the name of a spawner record
        }
        // classes in range: remembered for the Filter combos' Class: choices (GPPickFilterChoices sorts them; the combos
        // snapshot the list when their popup opens, so rows hold still while it is open)
        for (int ty = 0; ui && ty < 174; ty++) {
            if (!g->clsN[ty]) continue;
            int r = 0;
            while (r < g_pkRecentN && g_pkRecentCls[r] != ty) r++;
            if (r == g_pkRecentN) {
                if (g_pkRecentN == 32) { memmove(g_pkRecentCls, g_pkRecentCls + 1, sizeof(short) * 31); g_pkRecentN--; }
                g_pkRecentCls[g_pkRecentN++] = (short)ty;
            }
        }
    }
    if (!ui) return;
    if (s != &g_pkCache) memcpy(&g_pkCache, s, sizeof(*s));
    g_pkCacheCfg = cfg;
    g_pkCacheOk = true;
}

// Filter choices for the combos (picker toolbar, Settings): the fixed filters, then the classes the gathers saw in range
// plus the current class filter, sorted by name. The list grows while gathers run: callers snapshot it when their popup
// appears (ImGui::IsWindowAppearing) so the rows never move under the mouse.
int GPPickFilterChoices(int* out, int max) {
    int n = 0;
    for (int i = 0; i < GPPF_FIXED_N && n < max; i++) out[n++] = i;
    const int first = n, cur = GPPickFilter();
    for (int r = -1; r < g_pkRecentN && n < max; r++) {
        const int f = r < 0 ? cur : GPPF_CLASS + g_pkRecentCls[r];
        if (f < GPPF_CLASS) continue;
        bool dup = false;
        for (int k = first; k < n; k++) if (out[k] == f) dup = true;
        if (dup) continue;
        int pos = n++;
        while (pos > first && strcmp(kGfTrigTypes[out[pos - 1] - GPPF_CLASS].name, kGfTrigTypes[f - GPPF_CLASS].name) > 0) {
            out[pos] = out[pos - 1];
            pos--;
        }
        out[pos] = f;
    }
    return n;
}

// v9.2 grab hotkey / v1.5 enemy aim pick: the best aim-cone candidate for a filter (same walk, cone and score as the list;
// PickRange / PickConeDeg). Main thread (Present / overlay frame), flow 3/4.
DWORD GPAimPickTrigger(int filter) {
    if (!GPFeatureOk(GF_PANEL_TRIG)) return 0;
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) return 0;
    GPPickCfg cfg;
    GPPickCfgNow(&cfg, GPPS_AIM, filter, 0);
    static PickCtx g; // main thread only; separate from the list's context
    PickInit(&g, cfg);
    if (!PickSetupSEH(&g) || !g.ray || !PickWalkSEH(&g)) return 0;
    return g.nb > 0 ? g.best[0].t : 0;
}

static int GatherSEH(GPSnap* s, int part) {
    __try {
        if (part == 0) GatherPlayer(s);
        else GatherInventory(s);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void GPGather(GPSnap* s) { // v1.5: no trigger walk here (the unified picker walks only while its list is drawn)
    memset(s, 0, sizeof(*s));
    s->flow = GameFlowId();
    s->map = Rd(0x008FC8C4);
    DWORD mgr = Rd(0x00915A84);
    if (mgr && Readable((void*)mgr, 0x50) && Rd(mgr) == 0x0071ACCC) {
        s->menuMgr = mgr; s->menuCur = Rd(mgr + 0x44); s->menuReq = Rd(mgr + 0x4C); s->menuOk = true;
    }
    bool inLevel = s->flow == 3 || s->flow == 4 || s->flow == 5 || s->flow == 6 || s->flow == 8 || s->flow == 9;
    if (inLevel && GPFeatureOk(GF_PANEL_PLAYER)) {
        if (!GatherSEH(s, 0)) { s->playerOk = false; s->hpOk[0] = s->hpOk[1] = false; }
    }
    if (inLevel && GPFeatureOk(GF_PANEL_INV) && !GatherSEH(s, 1)) { s->invOk = false; s->livesOk = false; }
}

// ============================================================================================
// Integration entry points
// ============================================================================================
void GPig_OnDirect3DCreate9() {
    static bool done = false;
    if (done) return;
    done = true;
    if (!g_gp.enabled) return;
    InitializeCriticalSection(&g_qCs);
    GPHighlightInit(); // lock critical section, before g_gpActive
    char kt[48], kp[48], kg[48];
    GPHotkeyName(g_gp.toggleKey, kt, sizeof(kt));
    GPHotkeyName(g_gp.pinKey, kp, sizeof(kp));
    GPHotkeyName(g_gp.grabKey, kg, sizeof(kg));
    GPLog("%s %s: [Overlay] Enabled=1 ToggleKey=%s PinKey=%s GrabKey=%s BlockInput=%d Scale=%.2f", GPIG_NAME, GPIG_VERSION,
          kt, kp, kg, g_gp.blockInput, g_gp.scale);
    GPLog("highlight: Highlight=%d HighlightGhost=%d HighlightBox=%d HighlightColor=%.3f,%.3f,%.3f,%.3f PinnedCompact=%d HoverPreview=%d",
          g_gp.highlight, g_gp.hlGhost, g_gp.hlBox, g_gp.hlColor[0], g_gp.hlColor[1], g_gp.hlColor[2], g_gp.hlColor[3],
          g_gp.pinnedCompact, g_gp.hoverPreview);
    GPLog("vision: [Overlay] VisionShape=%d", g_gp.visionDraw); // v9.5
    { // v1.4 [Player]
        const ProxyConfig* pc = ProxyCfg();
        char kn[48], ku[48], kd[48], kb[48];
        GPHotkeyName(g_gp.noclipKey, kn, sizeof(kn));
        GPHotkeyName(g_gp.ncUpKey, ku, sizeof(ku));
        GPHotkeyName(g_gp.ncDownKey, kd, sizeof(kd));
        GPHotkeyName(g_gp.ncBoostKey, kb, sizeof(kb));
        GPLog("player: JumpRingRadius=%.2f JumpProbeDepth=%.2f JumpMaxStep=%.2f JumpGrace=%.2f JumpConfirmDanger=%u NoclipSpeed=%.2f "
              "NoclipBoost=%.2f NoclipExit=%u NoclipBlockExits=%u NoclipBlockKillzones=%u NoclipKey=%s Up=%s Down=%s Boost=%s",
              pc->jumpRingRadius, pc->jumpProbeDepth, pc->jumpMaxStep, pc->jumpGrace, pc->jumpConfirmDanger, pc->noclipSpeed,
              pc->noclipBoost, pc->noclipExit, pc->noclipBlockExits, pc->noclipBlockKillzones, kn, ku, kd, kb);
        char pf[64];
        GPLog("target: ExperimentalActions=%u PickSource=%s PickFilter=%s PickRange=%.1f PickConeDeg=%.1f PickRows=%u PreferScanTarget=%u "
              "TraceModes=%u", pc->experimentalActions, GPPickSourceName((int)pc->pickSource), GPPickFilterName(GPPickFilter(), pf, sizeof(pf)),
              pc->pickRange, pc->pickConeDeg, pc->pickRows, pc->preferScanTarget, pc->traceModes); // v1.4 / v1.5 [Target]
    }
    if (!IsKnownBuild()) { GPLogNow("%s off: GForce.exe build not recognised", GPIG_NAME); return; }
    CheckSignatures(); // before any proxy patch is applied (0x46C0EF FOV hook overlaps H_fov_existing)
    if (!g_featOk[GF_OVERLAY]) { GPLogNow("%s off: overlay signatures do not match", GPIG_NAME); return; }
    g_gpActive = true;
    GPInput_InstallIAT();
    GPLogNow("%s active (input hooks: %s)", GPIG_NAME, GPInput_Status());
}

DWORD GPig_AdjustCreateFlags(DWORD flags) {
    if (!g_gpActive) return flags;
    if (flags & D3DCREATE_PUREDEVICE) {
        GPLogNow("CreateDevice: stripping D3DCREATE_PUREDEVICE (flags 0x%X -> 0x%X) so the overlay can save/restore state",
                 flags, flags & ~(DWORD)D3DCREATE_PUREDEVICE);
        flags &= ~(DWORD)D3DCREATE_PUREDEVICE;
    }
    return flags;
}

void GPig_OnDeviceCreated(IDirect3DDevice9* dev, HWND wnd) {
    if (!g_gpActive || !dev) return;
    DWORD tid = GetCurrentThreadId();
    if (!g_mainTid) g_mainTid = tid;
    g_tidCreateDevice = tid;
    DWORD gameWnd = 0;
    DWORD vc = Rd(0x0099B5EC);
    if (vc && Readable((void*)(vc + 0x88), 4)) gameWnd = Rd(vc + 0x88);
    GPLog("thread: CreateDevice on tid %u; device %p, window %p (game [[0x99B5EC]+0x88] = 0x%08X)", tid, dev, wnd, gameWnd);
    GPOverlay_DeviceCreated(dev);
    GPOverlay_InstallDeviceHooks(dev);
    if (wnd) GPInput_Subclass(wnd);
    GPLogFlush();
}

void GPig_OnDeviceReady() {
    static bool done = false;
    if (done || !g_gpActive) return;
    done = true;
    GPInstallTick();
    HANDLE h = CreateThread(NULL, 0, GPLogThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    char hint[160];
    GPHotkeyHint(hint, sizeof(hint));
    GPLogNow("ready: hotkeys %s", hint);
    GPRpcInit(); // v9.4 MCP link: heap, pipe thread (idle), registry self-test; starts the server if [MCP] Server=1
}

void GPig_PreReset(IDirect3DDevice9* dev) {
    (void)dev;
    if (g_gpActive) { GPOverlay_PreReset(); GPRpcPreReset(); } // v9.4: frame.capture's D3DPOOL_DEFAULT targets + query
}

void GPig_PostReset(IDirect3DDevice9* dev, HRESULT hr) {
    (void)dev;
    if (g_gpActive) { GPOverlay_PostReset(hr); GPRpcPostReset(hr); }
}
