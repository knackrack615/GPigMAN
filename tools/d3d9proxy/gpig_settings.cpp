// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN master settings panel (v1.1 / proxy v9.1, + v9.2 camera distance): every gforce_fix.ini option in one table of descriptors.
// To add a future option: add one OptDesc row (section, key, label, kind, when, range, help, getter, applier).
// v9.2: K_COLOR rows (locked-target HighlightColor) use getCol/applyCol instead of get/apply. K_HOTKEY rows (ToggleKey,
// PinKey, GrabKey; lo = GPHK_* slot) show key names and rebind by capturing the next key press (gpig_hotkey.cpp).
// v9.3b: [Player] section (Jump to + Noclip, gpig_player.cpp): ProxyConfig fields read by d3d9proxy.cpp ReadPlayerConfig,
// plus four K_HOTKEY rows (NoclipKey, and the held keys NoclipUpKey / NoclipDownKey / NoclipBoostKey).
// [Player] MissileKey (K_HOTKEY, slot GPHK_MISSILE) and MissileLockAny: missiles on foot (gpig_missile.cpp), both live;
// the missile tuning rows MissileLockImmune, MissileDeflectBounces / Homing / Life, MissileSounds (K_CHOICE graft / standin
// / off) and the stand-in ids MissileSoundLock / Fire / Boom / Flight (K_HEX), live through GPMissileTuneSet.
// v9.3b: six [Display] 120 fps physics rows (FixRopes .. FixCamEase, proxy_phys.cpp), live, default 0, + a status line.
// v9.3b: [Target] ExperimentalActions (Target tab composed actions, gpig_objact.cpp / gpig_enemy.cpp), live, default 0.
// v9.3c: [Target] picker rows (PickSource / PickFilter as K_CHOICE combos with names, PickRange, PickConeDeg, PickRows,
// PreferScanTarget), live; defaults kDefPick* in proxy_shared.h. Unified tab: [Target] TraceModes, [Overlay] PinnedCompact
// and HoverPreview (defaults kDefTraceModes / kDefPinnedCompact / kDefHoverPreview), live.
// v9.4: [Levels] LevelSelectInPause and LevelSelectDevLevels (proxy_levelselect.cpp, defaults kDefLevelSelect* in
// proxy_shared.h), LevelSelectButton is W_LIVE (was the wrong "[MAIN MENU]": menus are built once per launch); the three rows
// show LevelSelRowWhy after the badge (restart needed / not installed / last dev list).
// v9.4 (impl-3, MCP link): [MCP] section (AI assistant link, gpig_rpc.cpp): Server / AllowActions / RawWrite / MessageTap /
// BridgeAutoStart, all live, defaults kDefMcp* (proxy_shared.h); status lines + "Disconnect client" under the rows. Row
// access for the MCP methods settings.get / settings.set (GPSettingsRow*, GPSettingsSetLive: allowlisted live rows only
// (McpWhy, kMcpRows), never saves), and every logged change also goes to the MCP event stream (GPRpcOnSetting). The row
// arrays hold kOptMax (224) rows.
// [VR] section (gpig_vr_core.cpp / gpig_vr_d3d9.cpp / gpig_vr_render.cpp / gpig_vr_xr.cpp): Enabled, Mode, Runtime,
// ProbeSecondRuntime, Resolution, RenderScale, FollowRuntimeResolution, AllowAboveRuntimeMax, Space, MirrorWindow,
// ForceWindowed, Log, and the stereo rows Stereo, MirrorMode, MirrorFps, TestFovLeft, TestFovRight, TestFovUp, TestFovDown, TestIpdMm,
// CullMarginDeg, WorldScale, the Mooch steering rows MoochSteer .. MoochLeanSettleSec, the first-person rows FirstPerson ..
// FpStanceFlatTest (gpig_vr_fp.cpp; FoursKey is a K_HOTKEY row, slot GPHK_VR_FOURS), the body rows FpBody ..
// FpBodyDebugBone (gpig_vr_body.cpp), the HUD panel rows Panels .. PanelFlatTest (gpig_vr_hud.cpp), NoiseInVR, GlowEyeFix, PolyEyeFix, RefractEyeFix, FlaresInVR, FlareAlphaVR, ProjEyeFix,
// FadeEyeFix; user-only rows except the stereo tuning rows (the per-eye fixes and the flare strength; NoiseInVR and
// FlaresInVR stay user-only), WorldScale, the Mooch tuning rows (all but MoochSteer and MoochView), the first-person tuning
// rows, the body's eye forward and debug rows and the HUD panel geometry rows, ProjHoldMs and HudMarkerScale on
// kMcpRows; status block + Enter VR / Exit VR, Recenter, Builder log, Apply size, Run probe and Stereo buttons under the
// last row.
//   * W_LIVE options are applied immediately on the game's main thread (the overlay UI runs there) through the
//     proxy's ProxyApply* functions, which re-check every patch site before touching it.
//   * Other options only change the staged value; the badge says when it takes effect.
//   * "Save" writes every option with WritePrivateProfileStringW (Windows keeps the other keys and comments).
#include "gpig_internal.h"
#include "gpig_rpc.h" // v9.4: [MCP] appliers, settings event, the GPSettingRow export
#include "gpig_vr.h"  // [VR] rows: g_vr.cfg, VrLock, VrSizeText, VrCoreDrawSettingsStatus
#include "gpig_imgui.h"
#include "gpigman.h" // v9.3c: GPig_PickFilterIni
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

enum OptKind { K_BOOL, K_UINT, K_FLOAT, K_MAP, K_HOTKEY, K_TEXT, K_RO_HEX, K_HEX, K_COLOR, // K_COLOR: v9.2, "R,G,B,A" floats
               K_CHOICE }; // v9.3c: a value from a list with names (combo); the ini holds the name (choiceIni)
enum OptWhen { W_LIVE, W_RESET, W_NEWGAME, W_MENU, W_RESTART }; // v9.4: W_MENU unused (kept so the numbers stay stable)
enum {
    OF_ON_RELEASE = 1, // apply when the slider is released (appliers that log or patch code)
    OF_SYNC = 2,       // v9.2: staged value re-read from the getter every frame while the widget is not being edited
                       // (something else also writes the option, e.g. MCP settings.set CamDistScale)
    OF_ZERO_OFF = 4,   // v9.3b: K_FLOAT slider shows 0 as "0 (off)" instead of "0 (auto)"
};

struct OptDesc {
    const wchar_t* sect;
    const wchar_t* key;
    const char* label;
    int kind, when, flags;
    float lo, hi;
    const char* help;
    double (*get)();                 // value in effect now
    const char* (*apply)(double v);  // W_LIVE / W_RESET / W_NEWGAME / W_MENU: applier (NULL = restart only)
    void (*getCol)(float* rgba);              // K_COLOR only (v9.2): value in effect now
    const char* (*applyCol)(const float* rgba); // K_COLOR only: live applier
    int (*choices)(int* out, int max);                          // K_CHOICE only (v9.3c): values offered by the combo
    const char* (*choiceName)(int v, char* buf, size_t cap);    // K_CHOICE: display name
    void (*choiceIni)(int v, wchar_t* buf, size_t cap);         // K_CHOICE: ini text (the loader parses it back)
};

// ---- getters / appliers ----
static ProxyConfig* C() { return ProxyCfg(); }
static double G_Refresh() { return C()->refresh; }
static const char* A_Refresh(double v) { C()->refresh = (UINT)v; return NULL; }   // read by FixPresentParams at the next Reset
static double G_VSync() { return C()->vsync; }
static const char* A_VSync(double v) { C()->vsync = v != 0 ? 1 : 0; return NULL; }
static double G_Fov() { return C()->fovScale; }
static const char* A_Fov(double v) { return ProxyApplyFovScale((float)v); }
static double G_Hud() { return C()->hudScale; }
static const char* A_Hud(double v) { return ProxyApplyHudScales((float)v, C()->menuScale, C()->hudTreeLog); }
static double G_Menu() { return C()->menuScale; }
static const char* A_Menu(double v) { return ProxyApplyHudScales(C()->hudScale, (float)v, C()->hudTreeLog); }
static double G_Fps() { return C()->fpsLimit; }
static const char* A_Fps(double v) { return ProxyApplyFpsLimit((UINT)v); }
static double G_FpsAddr() { return C()->fpsAddr; }
static double G_FixTiming() { return C()->fixTiming; }
static const char* A_FixTiming(double v) { return ProxyApplyFixTiming(v != 0 ? 1 : 0); }
static double G_Hitch() { return C()->hitchPeriods; }
static const char* A_Hitch(double v) { return ProxyApplyHitchPeriods((UINT)v); }
// v9.3b 120 fps physics fixes R1-R6 (proxy_phys.cpp): live; the applier installs / removes the patch on the main thread
static double G_PhRopes() { return C()->fixRopes; }
static const char* A_PhRopes(double v) { return ProxyApplyPhysFix(PHYS_ROPES, v != 0 ? 1 : 0); }
static double G_PhKnock() { return C()->fixKnockback; }
static const char* A_PhKnock(double v) { return ProxyApplyPhysFix(PHYS_KNOCKBACK, v != 0 ? 1 : 0); }
static double G_PhRot() { return C()->fixRotator; }
static const char* A_PhRot(double v) { return ProxyApplyPhysFix(PHYS_ROTATOR, v != 0 ? 1 : 0); }
static double G_PhCloth() { return C()->fixCloth; }
static const char* A_PhCloth(double v) { return ProxyApplyPhysFix(PHYS_CLOTH, v != 0 ? 1 : 0); }
static double G_PhDamp() { return C()->fixPhysDamping; }
static const char* A_PhDamp(double v) { return ProxyApplyPhysFix(PHYS_DAMPING, v != 0 ? 1 : 0); }
static double G_PhCam() { return C()->fixCamEase; }
static const char* A_PhCam(double v) { return ProxyApplyPhysFix(PHYS_CAMEASE, v != 0 ? 1 : 0); }
// v9.3b review fix: a physics row whose patch was refused outside the live applier (startup install at OnDeviceReady,
// or a removal that left someone else's bytes) shows the reason on its row, like an applier error. NULL = nothing to say.
static const char* PhysRowWhy(const OptDesc& o) {
    static const char* (*const kAp[PHYS_COUNT])(double) = {A_PhRopes, A_PhKnock, A_PhRot, A_PhCloth, A_PhDamp, A_PhCam};
    int id = -1;
    for (int k = 0; k < PHYS_COUNT; k++) if (o.apply == kAp[k]) id = k;
    if (id < 0) return NULL;
    ProxyPhys ph;
    ProxyPhysGet(&ph);
    const bool hasWhy = ph.why[id] && ph.why[id][0];
    static char buf[PHYS_COUNT][140];
    if (ph.wanted[id] && !ph.installed[id]) // e.g. refused at startup (signatures / site bytes)
        _snprintf_s(buf[id], sizeof(buf[id]), _TRUNCATE, "not installed: %s", hasWhy ? ph.why[id] : "see the log");
    else if (!ph.wanted[id] && ph.installed[id] && hasWhy) // removal refused: the stock path runs while the key is 0
        _snprintf_s(buf[id], sizeof(buf[id]), _TRUNCATE, "still patched: %s", ph.why[id]);
    else
        return NULL;
    return buf[id];
}
static double G_LvlLog() { return C()->logLevels; }
static const char* A_LvlLog(double v) { return ProxyApplyLevelLog(v != 0 ? 1 : 0); }
static double G_NgMap() { return C()->newGameMap; }
static const char* A_NgMap(double v) { return ProxyApplyNewGame((DWORD)v, C()->newGameEntrance); }
static double G_NgEnt() { return C()->newGameEntrance; }
static const char* A_NgEnt(double v) { return ProxyApplyNewGame(C()->newGameMap, (UINT)v); }
// v9.4 Level Select (proxy_levelselect.cpp): the two buttons are added at startup (menus are built once per launch), then
// the key shows / hides them live; dev levels install / remove their two rel32 patches live
static double G_LvlSel() { return C()->levelSelectButton; }
static const char* A_LvlSel(double v) { return ProxyApplyLevelSelectButton(v != 0 ? 1 : 0); }
static double G_LvlSelPause() { return C()->levelSelectInPause; }
static const char* A_LvlSelPause(double v) { return ProxyApplyLevelSelectInPause(v != 0 ? 1 : 0); }
static double G_LvlSelDev() { return C()->levelSelectDevLevels; }
static const char* A_LvlSelDev(double v) { return ProxyApplyLevelSelectDevLevels(v != 0 ? 1 : 0); }
// v9.4: status after the badge of the three Level Select rows (like PhysRowWhy). NULL = nothing to say. *col: amber =
// restart needed, red = not installed, grey = information.
static const char* LevelSelRowWhy(const OptDesc& o, ImVec4* col) {
    if (o.apply != A_LvlSel && o.apply != A_LvlSelPause && o.apply != A_LvlSelDev) return NULL;
    ProxyLevelSelect ls;
    ProxyLevelSelectGet(&ls);
    static char buf[3][200];
    const ImVec4 amber(1.0f, 0.82f, 0.3f, 1.0f), red(1.0f, 0.45f, 0.4f, 1.0f), grey(0.6f, 0.6f, 0.6f, 1.0f);
    if (o.apply == A_LvlSel || o.apply == A_LvlSelPause) {
        const bool main = o.apply == A_LvlSel;
        const bool on = main ? C()->levelSelectButton != 0 : C()->levelSelectInPause != 0;
        const bool patched = main ? ls.mainPatched : ls.pausePatched;
        const char* why = main ? ls.mainWhy : ls.pauseWhy;
        char* b = buf[main ? 0 : 1];
        if (!on || patched) return NULL; // off, or added at startup: the key shows / hides it live
        if (why && why[0]) { *col = red; _snprintf_s(b, sizeof(buf[0]), _TRUNCATE, "not installed: %s", why); return b; }
        *col = amber;
        return "restart needed: the menus are built once at startup (Save, then restart)";
    }
    if (!C()->levelSelectDevLevels) return NULL;
    if (!ls.devOn) {
        *col = red;
        _snprintf_s(buf[2], sizeof(buf[2]), _TRUNCATE, "not installed: %s", ls.devWhy && ls.devWhy[0] ? ls.devWhy : "see the log");
        return buf[2];
    }
    *col = grey;
    char lab[140] = "";
    if (!ls.labelOn)
        _snprintf_s(lab, sizeof(lab), _TRUNCATE, "; [DEV] labels off: %s", ls.labelWhy && ls.labelWhy[0] ? ls.labelWhy : "see the log");
    if (!ls.devScanned) _snprintf_s(buf[2], sizeof(buf[2]), _TRUNCATE, "applies the next time Level Select opens%s", lab);
    else _snprintf_s(buf[2], sizeof(buf[2]), _TRUNCATE, "last list: %d dev levels (K=0x%02X), %d hidden: no map file%s", ls.devShown,
                     (unsigned)ls.devK, ls.devNoFile, lab);
    return buf[2];
}
static double G_Enabled() { return g_gp.enabled; }
// v9.2 hotkeys: GPHotkeySet refuses reserved keys and keys already used by another hotkey (the row shows why)
static double G_KeyToggle() { return GPHotkeyGet(GPHK_TOGGLE); }
static const char* A_KeyToggle(double v) { return GPHotkeySet(GPHK_TOGGLE, (int)v); }
static double G_KeyPin() { return GPHotkeyGet(GPHK_PIN); }
static const char* A_KeyPin(double v) { return GPHotkeySet(GPHK_PIN, (int)v); }
static double G_KeyGrab() { return GPHotkeyGet(GPHK_GRAB); }
static const char* A_KeyGrab(double v) { return GPHotkeySet(GPHK_GRAB, (int)v); }
static double G_Block() { return g_gp.blockInput; }
static const char* A_Block(double v) {
    g_gp.blockInput = v != 0 ? 1 : 0;
    if (g_gpOpen) InterlockedExchange(&g_gpBlock, g_gp.blockInput ? 1 : 0);
    return NULL;
}
static double G_Scale() { return g_gp.scale; }
static const char* A_Scale(double v) {
    float s = (float)v;
    if (s != 0.0f && !(s >= 0.5f && s <= 4.0f)) return "0 (auto) or 0.5 .. 4.0";
    g_gp.scale = s;
    GPOverlayRequestRescale(s);
    return NULL;
}
static double G_DbgLog() { return C()->log; }
static const char* A_DbgLog(double v) { C()->log = v != 0 ? 1 : 0; return NULL; } // read by every Log() call
static double G_Dump() { return C()->dump; }
static double G_Tree() { return C()->hudTreeLog; }
static const char* A_Tree(double v) { return ProxyApplyHudScales(C()->hudScale, C()->menuScale, v != 0 ? 1 : 0); }
static double G_CamDist() { return C()->camDistScale; }
static const char* A_CamDist(double v) { return ProxyApplyCamDistScale((float)v); }
static double G_CamMask() { return C()->camDistMask; }
static const char* A_CamMask(double v) { return ProxyApplyCamDistMask((DWORD)v); }
// v9.2 locked-target highlight: the Present/TICK/EndScene steps read these every frame (main thread); turning a part
// off restores the tint at the next Present.
static double G_Hl() { return g_gp.highlight; }
static const char* A_Hl(double v) { g_gp.highlight = v != 0 ? 1 : 0; return NULL; }
static double G_HlGhost() { return g_gp.hlGhost; }
static const char* A_HlGhost(double v) { g_gp.hlGhost = v != 0 ? 1 : 0; return NULL; }
static double G_HlBox() { return g_gp.hlBox; }
static const char* A_HlBox(double v) { g_gp.hlBox = v != 0 ? 1 : 0; return NULL; }
// v9.3b [Player]: Jump to + Noclip (gpig_player.cpp reads these on the main thread at use time: all live)
static const char* SetF(float* dst, double v, float lo, float hi, const char* range) {
    if (!(v >= lo && v <= hi)) return range;
    *dst = (float)v;
    return NULL;
}
static double G_JRing() { return C()->jumpRingRadius; }
static const char* A_JRing(double v) { return SetF(&C()->jumpRingRadius, v, 0.5f, 5.0f, "0.5 .. 5.0"); }
static double G_JDepth() { return C()->jumpProbeDepth; }
static const char* A_JDepth(double v) { return SetF(&C()->jumpProbeDepth, v, 1.0f, 30.0f, "1 .. 30"); }
static double G_JStep() { return C()->jumpMaxStep; }
static const char* A_JStep(double v) { return SetF(&C()->jumpMaxStep, v, 0.25f, 10.0f, "0.25 .. 10"); }
static double G_JGrace() { return C()->jumpGrace; }
static const char* A_JGrace(double v) { return SetF(&C()->jumpGrace, v, 0.0f, 10.0f, "0 (off) .. 10"); }
static double G_JConfirm() { return C()->jumpConfirmDanger; }
static const char* A_JConfirm(double v) { C()->jumpConfirmDanger = v != 0 ? 1 : 0; return NULL; }
static double G_NcSpeed() { return C()->noclipSpeed; }
static const char* A_NcSpeed(double v) { return SetF(&C()->noclipSpeed, v, 1.0f, 50.0f, "1 .. 50"); }
static double G_NcBoost() { return C()->noclipBoost; }
static const char* A_NcBoost(double v) { return SetF(&C()->noclipBoost, v, 1.0f, 10.0f, "1 .. 10"); }
static double G_NcExit() { return C()->noclipExit; }
static const char* A_NcExit(double v) { C()->noclipExit = v != 0 ? 1 : 0; return NULL; }
static double G_NcExits() { return C()->noclipBlockExits; }
static const char* A_NcExits(double v) { C()->noclipBlockExits = v != 0 ? 1 : 0; return NULL; }
static double G_NcKill() { return C()->noclipBlockKillzones; }
static const char* A_NcKill(double v) { C()->noclipBlockKillzones = v != 0 ? 1 : 0; return NULL; }
// v9.3b [Target]: read by the Target tab every frame and by every TICK step of a running experimental job (0 stops it)
static double G_ExpAct() { return C()->experimentalActions; }
static const char* A_ExpAct(double v) { C()->experimentalActions = v != 0 ? 1 : 0; return NULL; }
// v9.3c [Target] picker (gpig_core.cpp GPGatherPick / GPAimPickTrigger read them every frame / grab)
static double G_PickSrc() { return C()->pickSource; }
static const char* A_PickSrc(double v) { C()->pickSource = v == GPPS_NEARBY ? GPPS_NEARBY : GPPS_AIM; return NULL; }
static int Ch_PickSrc(int* out, int max) { int n = 0; for (int i = 0; i < GPPS_COMBO_N && n < max; i++) out[n++] = i; return n; }
static const char* Nm_PickSrc(int v, char* buf, size_t cap) { strcpy_s(buf, cap, GPPickSourceName(v)); return buf; }
static void Ini_PickSrc(int v, wchar_t* buf, size_t cap) { wcscpy_s(buf, cap, v == GPPS_NEARBY ? L"Nearby" : L"Aim cone"); }
static double G_PickFlt() { return C()->pickFilter; }
static const char* A_PickFlt(double v) {
    const int f = (int)v;
    if (!((f >= 0 && f < GPPF_FIXED_N) || (f >= GPPF_CLASS && f < GPPF_CLASS + 174))) return "unknown filter";
    C()->pickFilter = (UINT)f;
    return NULL;
}
static void Ini_PickFlt(int v, wchar_t* buf, size_t cap) { GPig_PickFilterIni((UINT)v, buf, cap); }
static double G_PickRange() { return C()->pickRange; }
static const char* A_PickRange(double v) {
    if (!(v >= 5.0 && v <= 200.0)) return "5 .. 200 m";
    C()->pickRange = (float)v;
    return NULL;
}
static double G_PickCone() { return C()->pickConeDeg; }
static const char* A_PickCone(double v) {
    if (!(v >= 2.0 && v <= 45.0)) return "2 .. 45 degrees";
    C()->pickConeDeg = (float)v;
    return NULL;
}
static double G_PickRows() { return C()->pickRows; }
static const char* A_PickRows(double v) {
    if (!(v >= 4 && v <= 12)) return "4 .. 12 lines";
    C()->pickRows = (UINT)v;
    return NULL;
}
static double G_PreferScan() { return C()->preferScanTarget; }
static const char* A_PreferScan(double v) { C()->preferScanTarget = v != 0 ? 1 : 0; return NULL; }
// v9.3c [Target] TraceModes (GPEnemyFrame reads it every Present; the Target tab's Advanced checkbox writes it too: OF_SYNC)
static double G_TraceModes() { return C()->traceModes; }
static const char* A_TraceModes(double v) { C()->traceModes = v != 0 ? 1 : 0; return NULL; }
// v9.3c [Overlay] unified Target tab: the overlay frame reads both every frame (main thread)
static double G_PinCompact() { return g_gp.pinnedCompact; }
static const char* A_PinCompact(double v) { g_gp.pinnedCompact = v != 0 ? 1 : 0; return NULL; }
static double G_HoverPrev() { return g_gp.hoverPreview; }
static const char* A_HoverPrev(double v) { g_gp.hoverPreview = v != 0 ? 1 : 0; return NULL; }
// ---- v9.5 vision begin ----
static double G_VisionShape() { return g_gp.visionDraw; } // [Overlay] VisionShape: read by the overlay frame; the Target tab checkbox writes it too (OF_SYNC)
static const char* A_VisionShape(double v) { g_gp.visionDraw = v != 0 ? 1 : 0; return NULL; }
// ---- v9.5 vision end ----
// v9.4 [MCP]: the key keeps the chosen value (Save writes it); the applier answers why it could not act (e.g. no overlay)
static double G_McpServer() { return C()->mcpServer; }
static const char* A_McpServer(double v) { C()->mcpServer = v != 0 ? 1 : 0; return GPRpcApplyServer((int)C()->mcpServer); }
static double G_McpActions() { return C()->mcpAllowActions; }
static const char* A_McpActions(double v) { C()->mcpAllowActions = v != 0 ? 1 : 0; return GPRpcApplyAllowActions((int)C()->mcpAllowActions); }
static double G_McpRaw() { return C()->mcpRawWrite; }
static const char* A_McpRaw(double v) { C()->mcpRawWrite = v != 0 ? 1 : 0; return GPRpcApplyRawWrite((int)C()->mcpRawWrite); }
static double G_McpTap() { return C()->mcpMessageTap; }
static const char* A_McpTap(double v) { C()->mcpMessageTap = v != 0 ? 1 : 0; return GPRpcApplyMessageTap((int)C()->mcpMessageTap); }
static double G_McpAuto() { return C()->mcpBridgeAutoStart; }
static const char* A_McpAuto(double v) { C()->mcpBridgeAutoStart = v != 0 ? 1 : 0; return GPRpcApplyBridgeAutoStart((int)C()->mcpBridgeAutoStart); }
// ---- v9.5 spcore begin ---- [Spawn] (gpig_spawn.cpp reads the fields every frame / tick: all live)
static double G_SpEnabled() { return C()->spawnEnabled; }
static const char* A_SpEnabled(double v) { C()->spawnEnabled = v != 0 ? 1 : 0; return NULL; } // a running job stops at its next tick
static double G_SpPlace() { return C()->spawnPlacement; }
static const char* A_SpPlace(double v) { C()->spawnPlacement = (v >= 0 && v < SPPL_COUNT) ? (UINT)v : 0; return NULL; }
static int Ch_SpPlace(int* out, int max) { int n = 0; for (int i = 0; i < SPPL_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_SpPlace(int v, char* buf, size_t cap) { strcpy_s(buf, cap, v == SPPL_FOCUS ? "Next to the focus" : v == SPPL_FRONT ? "In front of you" : "Crosshair"); return buf; }
static void Ini_SpPlace(int v, wchar_t* buf, size_t cap) { wcscpy_s(buf, cap, v == SPPL_FOCUS ? L"Focus" : v == SPPL_FRONT ? L"InFront" : L"Crosshair"); }
static double G_SpMax() { return C()->spawnMaxAlive; }
static const char* A_SpMax(double v) {
    if (!(v >= 4 && v <= 64)) return "4 .. 64";
    C()->spawnMaxAlive = (UINT)v;
    return NULL;
}
static double G_SpKeep() { return C()->spawnKeepZone; }
static const char* A_SpKeep(double v) { C()->spawnKeepZone = v != 0 ? 1 : 0; return NULL; }
// ---- v9.5 spcore end ----
// [VR] (gpig_vr_core.cpp reads the keys into g_vr.cfg at launch; user-only rows except the stereo tuning rows and WorldScale
// on kMcpRows, McpWhy). The appliers run on the main thread and only store the value under VrLock: Runtime /
// ProbeSecondRuntime are read by the next probe or Enter VR, Space by the next Enter VR, Resolution / RenderScale / FollowRuntimeResolution /
// AllowAboveRuntimeMax by the VR mode controller while VR runs, else by the next Enter VR, "Apply size" or launch,
// MirrorWindow by the next Present (gpig_vr_d3d9.cpp), the stereo keys and WorldScale by gpig_vr_render.cpp at the next
// Present and in its render thunks. Enabled, Mode and ForceWindowed are restart rows (Mode is read once, when the game's
// device is ready).
static const char* VrStoreU(UINT* dst, UINT v) { VrLock(); *dst = v; VrUnlock(); return NULL; }
static const char* VrStoreI(int* dst, int v) { VrLock(); *dst = v; VrUnlock(); return NULL; }
static const char* VrStoreF(float* dst, double v) { VrLock(); *dst = (float)v; VrUnlock(); return NULL; }
static void VrAsciiIni(const char* t, wchar_t* buf, size_t cap) { // ASCII name -> ini text
    size_t k = 0;
    for (; t[k] && k + 1 < cap; k++) buf[k] = (wchar_t)(unsigned char)t[k];
    if (cap) buf[k] = 0;
}
// a size code is valid when its ini text parses back to the same code (one place for the range rules: VrParseSize)
static bool VrSizeValid(int code, bool resolutionKey) {
    char t[24];
    wchar_t w[24];
    VrSizeText(code, resolutionKey, t, sizeof(t));
    int k = 0;
    for (; t[k] && k < 23; k++) w[k] = (wchar_t)(unsigned char)t[k];
    w[k] = 0;
    int back = -1;
    return VrParseSize(w, resolutionKey, &back) && back == code;
}
static void VrSizeIni(int code, bool resolutionKey, wchar_t* buf, size_t cap) {
    char t[24];
    VrSizeText(code, resolutionKey, t, sizeof(t));
    size_t k = 0;
    for (; t[k] && k + 1 < cap; k++) buf[k] = (wchar_t)(unsigned char)t[k];
    if (cap) buf[k] = 0;
}
static double G_VrEnabled() { return g_vr.cfg.enabled; }
static double G_VrFw() { return g_vr.cfg.forceWindowed; }
static double G_VrMode() { return g_vr.cfg.mode; }
static int Ch_VrMode(int* out, int max) { int n = 0; for (int i = 0; i < VRM_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMode(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRM_PROBE ? "Probe" : v == VRM_AUTO ? "Auto" : "On demand", _TRUNCATE);
    return buf;
}
static void Ini_VrMode(int v, wchar_t* buf, size_t cap) { wcsncpy_s(buf, cap, v == VRM_PROBE ? L"Probe" : v == VRM_AUTO ? L"Auto" : L"OnDemand", _TRUNCATE); }
static double G_VrRuntime() { return g_vr.cfg.runtime; }
static const char* A_VrRuntime(double v) {
    if (!(v >= 0 && v < VRR_COUNT)) return "unknown runtime choice";
    if ((UINT)v == VRR_PATH && !g_vr.cfg.runtimePath[0]) return "no runtime path in gforce_fix.ini";
    return VrStoreU(&g_vr.cfg.runtime, (UINT)v);
}
static int Ch_VrRuntime(int* out, int max) { // "path" only when the ini named one (it is set in gforce_fix.ini)
    int n = 0;
    for (int i = 0; i < VRR_COUNT && n < max; i++)
        if (i != VRR_PATH || g_vr.cfg.runtimePath[0]) out[n++] = i;
    return n;
}
static const char* Nm_VrRuntime(int v, char* buf, size_t cap) {
    if (v == VRR_PATH) { // the manifest's file name
        const wchar_t* p = g_vr.cfg.runtimePath;
        const wchar_t* f = p;
        for (const wchar_t* q = p; *q; q++) if (*q == L'\\' || *q == L'/') f = q + 1;
        char name[MAX_PATH * 3];
        if (!f[0] || !WideCharToMultiByte(CP_UTF8, 0, f, -1, name, sizeof(name), NULL, NULL)) strncpy_s(name, sizeof(name), "(none)", _TRUNCATE);
        _snprintf_s(buf, cap, _TRUNCATE, "path: %s", name);
        return buf;
    }
    strncpy_s(buf, cap, v == VRR_STEAMVR ? "SteamVR" : v == VRR_ACTIVE ? "registry ActiveRuntime" : "auto (SteamVR when running, else the registry)",
              _TRUNCATE);
    return buf;
}
static void Ini_VrRuntime(int v, wchar_t* buf, size_t cap) {
    if (v == VRR_PATH) wcsncpy_s(buf, cap, g_vr.cfg.runtimePath, _TRUNCATE);
    else wcsncpy_s(buf, cap, v == VRR_STEAMVR ? L"steamvr" : v == VRR_ACTIVE ? L"active" : L"auto", _TRUNCATE);
}
static double G_VrProbe2() { return g_vr.cfg.probeSecond; }
static const char* A_VrProbe2(double v) { return VrStoreU(&g_vr.cfg.probeSecond, v != 0 ? 1 : 0); }
static double G_VrRes() { return g_vr.cfg.resolution; }
static const char* A_VrRes(double v) { return VrSizeValid((int)v, true) ? VrStoreI(&g_vr.cfg.resolution, (int)v) : "auto, game or WxH (512 .. 8192)"; }
static int Ch_VrRes(int* out, int max) { // auto, game, four eye sizes, + the current value when it is another WxH
    static const UINT kSizes[4][2] = {{1728, 1824}, {2016, 2112}, {2496, 2592}, {3072, 3216}};
    const int cur = g_vr.cfg.resolution;
    int n = 0;
    bool listed = !VrSizeIsWxH(cur);
    if (n < max) out[n++] = VRSZ_AUTO;
    if (n < max) out[n++] = VRSZ_GAME;
    for (int k = 0; k < 4 && n < max; k++) {
        out[n++] = VrSizeCode(kSizes[k][0], kSizes[k][1]);
        if (out[n - 1] == cur) listed = true;
    }
    if (!listed && n < max) out[n++] = cur;
    return n;
}
static const char* Nm_VrRes(int v, char* buf, size_t cap) {
    if (v == VRSZ_AUTO) strncpy_s(buf, cap, "auto (runtime recommended)", _TRUNCATE);
    else if (v == VRSZ_GAME) strncpy_s(buf, cap, "game (no lock)", _TRUNCATE);
    else VrSizeText(v, true, buf, cap);
    return buf;
}
static void Ini_VrRes(int v, wchar_t* buf, size_t cap) { VrSizeIni(v, true, buf, cap); }
static double G_VrScale() { return g_vr.cfg.renderScale100 / 100.0; }
static const char* A_VrScale(double v) { return (v >= 0.5 && v <= 2.0) ? VrStoreU(&g_vr.cfg.renderScale100, (UINT)(v * 100.0 + 0.5)) : "0.5 .. 2.0"; }
static double G_VrMirror() { return g_vr.cfg.mirror; }
static const char* A_VrMirror(double v) { return VrSizeValid((int)v, false) ? VrStoreI(&g_vr.cfg.mirror, (int)v) : "fit, keep or WxH (at least 320x240)"; }
static int Ch_VrMirror(int* out, int max) { // fit, keep, + the current client size when the ini set one
    int n = 0;
    if (n < max) out[n++] = VRSZ_FIT;
    if (n < max) out[n++] = VRSZ_KEEP;
    if (VrSizeIsWxH(g_vr.cfg.mirror) && n < max) out[n++] = g_vr.cfg.mirror;
    return n;
}
static const char* Nm_VrMirror(int v, char* buf, size_t cap) {
    if (v == VRSZ_FIT) strncpy_s(buf, cap, "fit (eye aspect, 90 % height)", _TRUNCATE);
    else VrSizeText(v, false, buf, cap);
    return buf;
}
static void Ini_VrMirror(int v, wchar_t* buf, size_t cap) { VrSizeIni(v, false, buf, cap); }
static double G_VrLog() { return g_vr.cfg.log; }
static const char* A_VrLog(double v) { return (v >= 0 && v <= 2) ? VrStoreU(&g_vr.cfg.log, (UINT)v) : "0 .. 2"; }
// stereo rows (gpig_vr_render.cpp): Stereo is also written by the Settings > VR "Stereo on / off" button (OF_SYNC)
static double G_VrStereo() { return g_vr.cfg.stereo; }
static const char* A_VrStereo(double v) { return VrStoreU(&g_vr.cfg.stereo, v != 0 ? 1 : 0); }
static double G_VrMirrorMode() { return g_vr.cfg.mirrorMode; }
static const char* A_VrMirrorMode(double v) {
    return (v >= 0 && v < VRMM_COUNT) ? VrStoreU(&g_vr.cfg.mirrorMode, (UINT)v) : "right, left, sbs or off";
}
static int Ch_VrMirrorMode(int* out, int max) { int n = 0; for (int i = 0; i < VRMM_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMirrorMode(int v, char* buf, size_t cap) {
    const char* n = v == VRMM_LEFT ? "left eye" : v == VRMM_SBS ? "both eyes side by side" : v == VRMM_OFF ? "off (no desktop Present)" : "right eye";
    strncpy_s(buf, cap, n, _TRUNCATE);
    return buf;
}
static void Ini_VrMirrorMode(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrMirrorModeName((UINT)v), buf, cap); }
static double G_VrMirrorFps() { return g_vr.cfg.mirrorFps; }
static const char* A_VrMirrorFps(double v) {
    return (v >= 0 && v <= kVrMirrorFpsMax) ? VrStoreU(&g_vr.cfg.mirrorFps, (UINT)v) : "0 .. 120 (0 = every frame)";
}
static const char* VrFovStore(int k, double v) {
    return (v >= kVrTestFovMinDeg && v <= kVrTestFovMaxDeg) ? VrStoreF(&g_vr.cfg.testFovDeg[k], v) : "10 .. 80 degrees";
}
static double G_VrFovL() { return g_vr.cfg.testFovDeg[VRFOV_LEFT]; }
static const char* A_VrFovL(double v) { return VrFovStore(VRFOV_LEFT, v); }
static double G_VrFovR() { return g_vr.cfg.testFovDeg[VRFOV_RIGHT]; }
static const char* A_VrFovR(double v) { return VrFovStore(VRFOV_RIGHT, v); }
static double G_VrFovU() { return g_vr.cfg.testFovDeg[VRFOV_UP]; }
static const char* A_VrFovU(double v) { return VrFovStore(VRFOV_UP, v); }
static double G_VrFovD() { return g_vr.cfg.testFovDeg[VRFOV_DOWN]; }
static const char* A_VrFovD(double v) { return VrFovStore(VRFOV_DOWN, v); }
static double G_VrIpd() { return g_vr.cfg.testIpdMm; }
static const char* A_VrIpd(double v) { return (v >= 0 && v <= kVrTestIpdMaxMm) ? VrStoreF(&g_vr.cfg.testIpdMm, v) : "0 .. 80 mm"; }
static double G_VrCull() { return g_vr.cfg.cullMarginDeg; }
static const char* A_VrCull(double v) {
    return (v >= 0 && v <= kVrCullMarginMaxDeg) ? VrStoreF(&g_vr.cfg.cullMarginDeg, v) : "0 .. 20 degrees";
}
static double G_VrNoise() { return g_vr.cfg.noise; }
static const char* A_VrNoise(double v) { return (v >= 0 && v < VRN_COUNT) ? VrStoreU(&g_vr.cfg.noise, (UINT)v) : "sync, off or stock"; }
static int Ch_VrNoise(int* out, int max) { int n = 0; for (int i = 0; i < VRN_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrNoise(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRN_OFF ? "off" : v == VRN_STOCK ? "engine (differs per eye)" : "same in both eyes", _TRUNCATE);
    return buf;
}
static void Ini_VrNoise(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrNoiseName((UINT)v), buf, cap); }
static double G_VrGlow() { return g_vr.cfg.glowFix; }
static const char* A_VrGlow(double v) { return VrStoreU(&g_vr.cfg.glowFix, v != 0 ? 1 : 0); }
static double G_VrPoly() { return g_vr.cfg.polyFix; }
static const char* A_VrPoly(double v) { return VrStoreU(&g_vr.cfg.polyFix, v != 0 ? 1 : 0); }
static double G_VrRefr() { return g_vr.cfg.refrFix; }
static const char* A_VrRefr(double v) { return VrStoreU(&g_vr.cfg.refrFix, v != 0 ? 1 : 0); }
static double G_VrFlares() { return g_vr.cfg.flares; }
static const char* A_VrFlares(double v) { return (v >= 0 && v < (double)VRFL_COUNT) ? VrStoreU(&g_vr.cfg.flares, (UINT)v) : "eye, off or stock"; }
static int Ch_VrFlares(int* out, int max) { int n = 0; for (int i = 0; i < VRFL_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFlares(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFL_OFF ? "off" : v == VRFL_STOCK ? "engine (same screen spot in both eyes)" : "in each eye", _TRUNCATE);
    return buf;
}
static void Ini_VrFlares(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFlaresName((UINT)v), buf, cap); }
static double G_VrFlareAlpha() { return g_vr.cfg.flareAlpha; }
static const char* A_VrFlareAlpha(double v) { return (v >= 0 && v <= 1) ? VrStoreF(&g_vr.cfg.flareAlpha, v) : "0 .. 1"; }
static double G_VrProj() { return g_vr.cfg.projFix; }
static const char* A_VrProj(double v) { return VrStoreU(&g_vr.cfg.projFix, v != 0 ? 1 : 0); }
static double G_VrFade() { return g_vr.cfg.fadeFix; }
static const char* A_VrFade(double v) { return VrStoreU(&g_vr.cfg.fadeFix, v != 0 ? 1 : 0); }
// headset rows (gpig_vr_render.cpp reads WorldScale at every head pose and R6; gpig_vr_core.cpp / gpig_vr_d3d9.cpp read the
// two size rows at each eye-size decision)
static double G_VrWorldScale() { return g_vr.cfg.worldScale; }
static const char* A_VrWorldScale(double v) {
    return (v >= kVrWorldScaleMin && v <= kVrWorldScaleMax) ? VrStoreF(&g_vr.cfg.worldScale, v) : "0.05 .. 1.0";
}
static double G_VrFollowRes() { return g_vr.cfg.followRuntimeRes; }
static const char* A_VrFollowRes(double v) { return VrStoreU(&g_vr.cfg.followRuntimeRes, v != 0 ? 1 : 0); }
static double G_VrAboveMax() { return g_vr.cfg.allowAboveMax; }
static const char* A_VrAboveMax(double v) { return VrStoreU(&g_vr.cfg.allowAboveMax, v != 0 ? 1 : 0); }
static double G_VrSpace() { return g_vr.cfg.space; }
static const char* A_VrSpace(double v) { return (v >= 0 && v < (double)VRSP_COUNT) ? VrStoreU(&g_vr.cfg.space, (UINT)v) : "auto, local or stage"; }
static int Ch_VrSpace(int* out, int max) { int n = 0; for (int i = 0; i < VRSP_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrSpace(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRSP_LOCAL ? "LOCAL" : v == VRSP_STAGE ? "STAGE" : "auto (STAGE when LOCAL is tilted)", _TRUNCATE);
    return buf;
}
static void Ini_VrSpace(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrSpaceSelName((UINT)v), buf, cap); }
// Mooch steering rows (gpig_vr_mooch.cpp reads them at every Present and in its view step: all live). MoochSteer and
// MoochView are user-only; the tuning rows (the two shape choices included) are on kMcpRows.
static const char* VrRangeF(float* dst, double v, float lo, float hi, const char* why) {
    return (v >= lo && v <= hi) ? VrStoreF(dst, v) : why;
}
static double G_VrMSteer() { return g_vr.cfg.moochSteer; }
static const char* A_VrMSteer(double v) {
    return (v >= 0 && v < (double)VRMS_COUNT) ? VrStoreU(&g_vr.cfg.moochSteer, (UINT)v) : "head_pitch, look, mouse or off";
}
static int Ch_VrMSteer(int* out, int max) { int n = 0; for (int i = 0; i < VRMS_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMSteer(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRMS_LOOK ? "look (head yaw turns too)" : v == VRMS_MOUSE ? "mouse (X turns, Y climbs)"
                        : v == VRMS_OFF ? "off (the game's steering)" : "head pitch (mouse X turns)", _TRUNCATE);
    return buf;
}
static void Ini_VrMSteer(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrMoochSteerName((UINT)v), buf, cap); }
static double G_VrMView() { return g_vr.cfg.moochView; }
static const char* A_VrMView(double v) { return (v >= 0 && v < (double)VRMV_COUNT) ? VrStoreU(&g_vr.cfg.moochView, (UINT)v) : "chase or rig"; }
static int Ch_VrMView(int* out, int max) { int n = 0; for (int i = 0; i < VRMV_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMView(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRMV_RIG ? "rig (the game camera's eye)" : "chase (level eye behind Mooch)", _TRUNCATE);
    return buf;
}
static void Ini_VrMView(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrMoochViewName((UINT)v), buf, cap); }
static double G_VrMShape() { return g_vr.cfg.moochShape; }
static const char* A_VrMShape(double v) { return (v >= 0 && v < (double)VRMP_COUNT) ? VrStoreU(&g_vr.cfg.moochShape, (UINT)v) : "0 catchup or 1 offset"; }
static int Ch_VrMShape(int* out, int max) { int n = 0; for (int i = 0; i < VRMP_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMShape(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRMP_OFFSET ? "offset (dead zone flatter than the gaze)" : "catch-up (flies at the gaze)", _TRUNCATE);
    return buf;
}
static void Ini_VrMShape(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrMoochShapeName((UINT)v), buf, cap); }
static double G_VrMChaseYaw() { return g_vr.cfg.moochChaseYaw; }
static const char* A_VrMChaseYaw(double v) {
    return (v >= 0 && v < (double)VRMY_COUNT) ? VrStoreU(&g_vr.cfg.moochChaseYaw, (UINT)v) : "0 view or 1 flight";
}
static int Ch_VrMChaseYaw(int* out, int max) { int n = 0; for (int i = 0; i < VRMY_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrMChaseYaw(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRMY_FLIGHT ? "flight (trails his heading)" : "view (Mooch stays centred)", _TRUNCATE);
    return buf;
}
static void Ini_VrMChaseYaw(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrMoochChaseYawName((UINT)v), buf, cap); }
static double G_VrMDz() { return g_vr.cfg.moochPitchDzDeg; }
static const char* A_VrMDz(double v) { return VrRangeF(&g_vr.cfg.moochPitchDzDeg, v, kVrMoochPitchDzMin, kVrMoochPitchDzMax, "2 .. 30 degrees"); }
static double G_VrMGain() { return g_vr.cfg.moochPitchGain; }
static const char* A_VrMGain(double v) { return VrRangeF(&g_vr.cfg.moochPitchGain, v, kVrMoochPitchGainMin, kVrMoochPitchGainMax, "0.5 .. 2.0"); }
static double G_VrMClimb() { return g_vr.cfg.moochMaxClimbDeg; }
static const char* A_VrMClimb(double v) { return VrRangeF(&g_vr.cfg.moochMaxClimbDeg, v, kVrMoochMaxClimbMin, kVrMoochMaxClimbMax, "10 .. 81 degrees"); }
static double G_VrMEngage() { return g_vr.cfg.moochEngage; }
static const char* A_VrMEngage(double v) { return VrStoreU(&g_vr.cfg.moochEngage, v != 0 ? 1 : 0); }
static double G_VrMYawLim() { return g_vr.cfg.moochYawLimitDeg; }
static const char* A_VrMYawLim(double v) { return VrRangeF(&g_vr.cfg.moochYawLimitDeg, v, kVrMoochYawLimitMin, kVrMoochYawLimitMax, "35 .. 180 degrees"); }
static double G_VrMYawDz() { return g_vr.cfg.moochYawDzDeg; }
static const char* A_VrMYawDz(double v) { return VrRangeF(&g_vr.cfg.moochYawDzDeg, v, kVrMoochYawDzMin, kVrMoochYawDzMax, "2 .. 45 degrees"); }
static double G_VrMTurn() { return g_vr.cfg.moochTurnGain; }
static const char* A_VrMTurn(double v) { return VrRangeF(&g_vr.cfg.moochTurnGain, v, kVrMoochTurnGainMin, kVrMoochTurnGainMax, "0 .. 3"); }
static double G_VrMMoving() { return g_vr.cfg.moochOnlyMoving; }
static const char* A_VrMMoving(double v) { return VrStoreU(&g_vr.cfg.moochOnlyMoving, v != 0 ? 1 : 0); }
static double G_VrMDist() { return g_vr.cfg.moochChaseDist; }
static const char* A_VrMDist(double v) { return VrRangeF(&g_vr.cfg.moochChaseDist, v, kVrMoochChaseDistMin, kVrMoochChaseDistMax, "0.05 .. 1.0 world units"); }
static double G_VrMRaise() { return g_vr.cfg.moochRaiseDeg; }
static const char* A_VrMRaise(double v) { return VrRangeF(&g_vr.cfg.moochRaiseDeg, v, kVrMoochRaiseMin, kVrMoochRaiseMax, "0 .. 20 degrees"); }
static double G_VrMPar() { return g_vr.cfg.moochParallaxDeg; }
static const char* A_VrMPar(double v) { return VrRangeF(&g_vr.cfg.moochParallaxDeg, v, kVrMoochParallaxMin, kVrMoochParallaxMax, "0 .. 10 degrees"); }
static double G_VrMLean() { return g_vr.cfg.moochLeanMax; }
static const char* A_VrMLean(double v) { return VrRangeF(&g_vr.cfg.moochLeanMax, v, kVrMoochLeanMaxMin, kVrMoochLeanMaxMax, "0.01 .. 1.0 world units"); }
static double G_VrMSettle() { return g_vr.cfg.moochSettleSec; }
static const char* A_VrMSettle(double v) { return VrRangeF(&g_vr.cfg.moochSettleSec, v, kVrMoochSettleMin, kVrMoochSettleMax, "0 .. 30 seconds"); }
// First-person rows (gpig_vr_fp.cpp reads them in the TICK, at every Present and in its view step: all live). The tuning
// rows (heights, forward offsets, easing, filter, lean bounds, blink, turn gain, rig shrink, Mooch hide distance, auto
// stand-up) are on kMcpRows; FirstPerson, FpUpright, the choices, FpFoursClearOnBoost, FpPostBoostRun, FpStanceFlatTest
// and FoursKey are user-only.
static double G_VrFp() { return g_vr.cfg.firstPerson; }
static const char* A_VrFp(double v) { return VrStoreU(&g_vr.cfg.firstPerson, v != 0 ? 1 : 0); }
static double G_VrFpUp() { return g_vr.cfg.fpUpright; }
static const char* A_VrFpUp(double v) { return VrStoreU(&g_vr.cfg.fpUpright, v != 0 ? 1 : 0); }
static double G_VrFpMethod() { return g_vr.cfg.fpMethod; }
static const char* A_VrFpMethod(double v) {
    return (v >= 0 && v < (double)VRFM_COUNT) ? VrStoreU(&g_vr.cfg.fpMethod, (UINT)v) : "darwin or tunables";
}
static int Ch_VrFpMethod(int* out, int max) { int n = 0; for (int i = 0; i < VRFM_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpMethod(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFM_TUNABLES ? "tunables (every GPigMove, global)" : "darwin (Darwin only)", _TRUNCATE);
    return buf;
}
static void Ini_VrFpMethod(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpMethodName((UINT)v), buf, cap); }
static double G_VrFpFours() { return g_vr.cfg.fpFoursMode; }
static const char* A_VrFpFours(double v) {
    return (v >= 0 && v < (double)VRF4_COUNT) ? VrStoreU(&g_vr.cfg.fpFoursMode, (UINT)v) : "toggle or hold";
}
static int Ch_VrFpFours(int* out, int max) { int n = 0; for (int i = 0; i < VRF4_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpFours(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRF4_HOLD ? "hold (all fours while held)" : "toggle (press on, press off)", _TRUNCATE);
    return buf;
}
static void Ini_VrFpFours(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpFoursModeName((UINT)v), buf, cap); }
static double G_VrFpAutoUp() { return g_vr.cfg.fpAutoUpSec; }
static const char* A_VrFpAutoUp(double v) { return VrRangeF(&g_vr.cfg.fpAutoUpSec, v, kVrFpAutoUpMin, kVrFpAutoUpMax, "0 .. 10 seconds"); }
static double G_VrFpStay() { return g_vr.cfg.fpStayStopped; }
static const char* A_VrFpStay(double v) {
    return (v >= 0 && v < (double)VRFT_COUNT) ? VrStoreU(&g_vr.cfg.fpStayStopped, (UINT)v) : "off, stop or run";
}
static int Ch_VrFpStay(int* out, int max) { int n = 0; for (int i = 0; i < VRFT_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpStay(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFT_STOP ? "stop (the all-fours stop, then that pose)"
                        : v == VRFT_RUN ? "run (keep the run mode: test, he may keep moving)"
                                        : "off (he stands up)", _TRUNCATE);
    return buf;
}
static void Ini_VrFpStay(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpStayStoppedName((UINT)v), buf, cap); }
static double G_VrFpBoostClr() { return g_vr.cfg.fpClearOnBoost; }
static const char* A_VrFpBoostClr(double v) { return VrStoreU(&g_vr.cfg.fpClearOnBoost, v != 0 ? 1 : 0); }
static double G_VrFpPost() { return g_vr.cfg.fpPostBoostRun; }
static const char* A_VrFpPost(double v) { return VrStoreU(&g_vr.cfg.fpPostBoostRun, v != 0 ? 1 : 0); }
static double G_VrFpSrc() { return g_vr.cfg.fpEyeSource; }
static const char* A_VrFpSrc(double v) {
    return (v >= 0 && v < (double)VRFE_COUNT) ? VrStoreU(&g_vr.cfg.fpEyeSource, (UINT)v) : "button, body or fixed";
}
static int Ch_VrFpSrc(int* out, int max) { int n = 0; for (int i = 0; i < VRFE_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpSrc(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFE_BODY ? "body (follows Darwin's pose)" : v == VRFE_FIXED ? "fixed (always upright height)"
                                                                         : "button (follows the all-fours key)", _TRUNCATE);
    return buf;
}
static void Ini_VrFpSrc(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpEyeSourceName((UINT)v), buf, cap); }
static double G_VrFpEyeH() { return g_vr.cfg.fpEyeH; }
static const char* A_VrFpEyeH(double v) { return VrRangeF(&g_vr.cfg.fpEyeH, v, kVrFpEyeHMin, kVrFpEyeHMax, "0.10 .. 0.30 world units"); }
static double G_VrFpFoursH() { return g_vr.cfg.fpFoursH; }
static const char* A_VrFpFoursH(double v) { return VrRangeF(&g_vr.cfg.fpFoursH, v, kVrFpFoursHMin, kVrFpFoursHMax, "0.03 .. 0.15 world units"); }
static double G_VrFpEyeF() { return g_vr.cfg.fpEyeF; }
static const char* A_VrFpEyeF(double v) { return VrRangeF(&g_vr.cfg.fpEyeF, v, kVrFpEyeFMin, kVrFpEyeFMax, "-0.05 .. 0.10 world units"); }
static double G_VrFpFoursF() { return g_vr.cfg.fpFoursF; }
static const char* A_VrFpFoursF(double v) { return VrRangeF(&g_vr.cfg.fpFoursF, v, kVrFpFoursFMin, kVrFpFoursFMax, "0 .. 0.20 world units"); }
static double G_VrFpEase() { return g_vr.cfg.fpEaseSec; }
static const char* A_VrFpEase(double v) { return VrRangeF(&g_vr.cfg.fpEaseSec, v, kVrFpEaseMin, kVrFpEaseMax, "0 .. 1 seconds"); }
static double G_VrFpSmooth() { return g_vr.cfg.fpSmoothSec; }
static const char* A_VrFpSmooth(double v) { return VrRangeF(&g_vr.cfg.fpSmoothSec, v, kVrFpSmoothMin, kVrFpSmoothMax, "0 .. 0.3 seconds"); }
static double G_VrFpLean() { return g_vr.cfg.fpLeanMax; }
static const char* A_VrFpLean(double v) { return VrRangeF(&g_vr.cfg.fpLeanMax, v, kVrFpLeanMaxMin, kVrFpLeanMaxMax, "0.05 .. 1.0 world units"); }
static double G_VrFpLeanUp() { return g_vr.cfg.fpLeanUp; }
static const char* A_VrFpLeanUp(double v) { return VrRangeF(&g_vr.cfg.fpLeanUp, v, kVrFpLeanUpMin, kVrFpLeanUpMax, "0.05 .. 0.5 world units"); }
static double G_VrFpBlink() { return g_vr.cfg.fpBlinkMs; }
static const char* A_VrFpBlink(double v) {
    return (v >= 0 && v <= (double)kVrFpBlinkMsMax) ? VrStoreU(&g_vr.cfg.fpBlinkMs, (UINT)v) : "0 .. 500 ms";
}
static double G_VrFpJump() { return g_vr.cfg.fpBlinkJump; }
static const char* A_VrFpJump(double v) { return VrRangeF(&g_vr.cfg.fpBlinkJump, v, kVrFpBlinkJumpMin, kVrFpBlinkJumpMax, "0.1 .. 2.0 world units"); }
static double G_VrFpDir() { return g_vr.cfg.fpMoveDir; }
static const char* A_VrFpDir(double v) {
    return (v >= 0 && v < (double)VRFD_COUNT) ? VrStoreU(&g_vr.cfg.fpMoveDir, (UINT)v) : "head or body";
}
static int Ch_VrFpDir(int* out, int max) { int n = 0; for (int i = 0; i < VRFD_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpDir(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFD_BODY ? "body (along the body yaw)" : "head (where you look)", _TRUNCATE);
    return buf;
}
static void Ini_VrFpDir(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpMoveDirName((UINT)v), buf, cap); }
static double G_VrFpTurn() { return g_vr.cfg.fpTurnGain; }
static const char* A_VrFpTurn(double v) { return VrRangeF(&g_vr.cfg.fpTurnGain, v, kVrFpTurnGainMin, kVrFpTurnGainMax, "0.25 .. 4"); }
static double G_VrFpShrink() { return g_vr.cfg.fpRigShrink; }
static const char* A_VrFpShrink(double v) {
    if (v == 0) return VrStoreF(&g_vr.cfg.fpRigShrink, 0.0);
    return VrRangeF(&g_vr.cfg.fpRigShrink, v, kVrFpRigShrinkMin, kVrFpRigShrinkMax, "0 (off) or 0.02 .. 1.0");
}
static double G_VrFpHide() { return g_vr.cfg.fpHide; }
static const char* A_VrFpHide(double v) {
    return (v >= 0 && v < (double)VRFH_COUNT) ? VrStoreU(&g_vr.cfg.fpHide, (UINT)v) : "all, body or none";
}
static int Ch_VrFpHide(int* out, int max) { int n = 0; for (int i = 0; i < VRFH_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrFpHide(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFH_BODY ? "body (Darwin only)" : v == VRFH_NONE ? "none" : "all (Darwin, gadgets, Mooch near the eye)",
              _TRUNCATE);
    return buf;
}
static void Ini_VrFpHide(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrFpHideName((UINT)v), buf, cap); }
static double G_VrFpMHide() { return g_vr.cfg.fpMoochHide; }
static const char* A_VrFpMHide(double v) { return VrRangeF(&g_vr.cfg.fpMoochHide, v, kVrFpMoochHideMin, kVrFpMoochHideMax, "0 .. 0.3 world units"); }
static double G_VrFpFlat() { return g_vr.cfg.fpFlatTest; }
static const char* A_VrFpFlat(double v) { return VrStoreU(&g_vr.cfg.fpFlatTest, v != 0 ? 1 : 0); }
// Body rows (gpig_vr_body.cpp reads them at every Present and in its render thunks: all live). FpBodyEyeForward and the
// two debug rows are on kMcpRows; FpBody, FpShadow, FpBodyJetpack and FpBodyFlatTest are user-only.
static double G_VrBody() { return g_vr.cfg.fpBody; }
static const char* A_VrBody(double v) {
    return (v >= 0 && v < (double)VRFB_COUNT) ? VrStoreU(&g_vr.cfg.fpBody, (UINT)v) : "off, hands or headless";
}
static int Ch_VrBody(int* out, int max) { int n = 0; for (int i = 0; i < VRFB_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrBody(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFB_HANDS ? "hands (only his two hands)" : v == VRFB_HEADLESS ? "headless (his body without the head)"
                                                                       : "off (hidden as the hide row says)", _TRUNCATE);
    return buf;
}
static void Ini_VrBody(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrBodyModeName((UINT)v), buf, cap); }
static double G_VrBodyEyeF() { return g_vr.cfg.fpBodyEyeF; }
static const char* A_VrBodyEyeF(double v) { return VrRangeF(&g_vr.cfg.fpBodyEyeF, v, kVrFpEyeFMin, kVrFpEyeFMax, "-0.05 .. 0.10 world units"); }
static double G_VrShadow() { return g_vr.cfg.fpShadow; }
static const char* A_VrShadow(double v) {
    return (v >= 0 && v < (double)VRFSH_COUNT) ? VrStoreU(&g_vr.cfg.fpShadow, (UINT)v) : "auto or stock";
}
static int Ch_VrShadow(int* out, int max) { int n = 0; for (int i = 0; i < VRFSH_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrShadow(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRFSH_AUTO ? "auto (no shadow while his body is hidden)" : "stock (the game's shadow)", _TRUNCATE);
    return buf;
}
static void Ini_VrShadow(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrBodyShadowName((UINT)v), buf, cap); }
static double G_VrBodyJet() { return g_vr.cfg.fpBodyJetpack; }
static const char* A_VrBodyJet(double v) { return VrStoreU(&g_vr.cfg.fpBodyJetpack, v != 0 ? 1 : 0); }
static double G_VrBodyFlat() { return g_vr.cfg.fpBodyFlat; }
static const char* A_VrBodyFlat(double v) { return VrStoreU(&g_vr.cfg.fpBodyFlat, v != 0 ? 1 : 0); }
static double G_VrBodyDbgMask() { return g_vr.cfg.fpBodyDbgMask; }
static const char* A_VrBodyDbgMask(double v) {
    return (v >= 0 && v <= (double)kVrFpBodyDbgMaskMax) ? VrStoreU(&g_vr.cfg.fpBodyDbgMask, (UINT)v) : "0 .. 63";
}
static double G_VrBodyDbgBone() { return g_vr.cfg.fpBodyDbgBone; }
static const char* A_VrBodyDbgBone(double v) {
    return ((v >= 0 && v <= (double)kVrFpBodyDbgBoneMax) || v == 255) ? VrStoreU(&g_vr.cfg.fpBodyDbgBone, (UINT)v)
                                                                       : "0 .. 34, or 255 = off";
}
// panel rows (gpig_vr_hud.cpp reads them at every Present and in its render hooks; F1 copies the HUD geometry and
// ProjHoldMs into each XR frame's submit). Panels, HudLock, Hud2dAlphaFix, FadeInEyes, BrightnessInEyes, HudMarkersInEyes and
// PanelFlatTest are user-only (code patches and what the user sees); the geometry rows, ProjHoldMs and HudMarkerScale
// are on kMcpRows.
static double G_VrPanels() { return g_vr.cfg.panels; }
static const char* A_VrPanels(double v) { return VrStoreU(&g_vr.cfg.panels, v != 0 ? 1 : 0); }
static double G_VrHudLock() { return g_vr.cfg.hudLock; }
static const char* A_VrHudLock(double v) { return (v >= 0 && v < (double)VRPL_COUNT) ? VrStoreU(&g_vr.cfg.hudLock, (UINT)v) : "world or head"; }
static int Ch_VrHudLock(int* out, int max) { int n = 0; for (int i = 0; i < VRPL_COUNT && n < max; i++) out[n++] = i; return n; }
static const char* Nm_VrHudLock(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == VRPL_HEAD ? "head (always in view)" : "world (placed in front of you)", _TRUNCATE);
    return buf;
}
static void Ini_VrHudLock(int v, wchar_t* buf, size_t cap) { VrAsciiIni(VrHudLockName((UINT)v), buf, cap); }
static double G_VrHudDist() { return g_vr.cfg.hudDist; }
static const char* A_VrHudDist(double v) { return (v >= kVrHudDistMin && v <= kVrHudDistMax) ? VrStoreF(&g_vr.cfg.hudDist, v) : "0.3 .. 5"; }
static double G_VrHudWidth() { return g_vr.cfg.hudWidth; }
static const char* A_VrHudWidth(double v) { return (v >= kVrHudWidthMin && v <= kVrHudWidthMax) ? VrStoreF(&g_vr.cfg.hudWidth, v) : "0.2 .. 5"; }
static double G_VrHudDown() { return g_vr.cfg.hudDown; }
static const char* A_VrHudDown(double v) { return (v >= kVrHudDownMin && v <= kVrHudDownMax) ? VrStoreF(&g_vr.cfg.hudDown, v) : "-1 .. 1"; }
static double G_VrProjHold() { return g_vr.cfg.projHoldMs; }
static const char* A_VrProjHold(double v) { return (v >= 0 && v <= (double)kVrProjHoldMsMax) ? VrStoreU(&g_vr.cfg.projHoldMs, (UINT)v) : "0 .. 2000"; }
static double G_VrHudAlpha() { return g_vr.cfg.hudAlphaFix; }
static const char* A_VrHudAlpha(double v) { return VrStoreU(&g_vr.cfg.hudAlphaFix, v != 0 ? 1 : 0); }
static double G_VrFadeEyes() { return g_vr.cfg.fadeInEyes; }
static const char* A_VrFadeEyes(double v) { return VrStoreU(&g_vr.cfg.fadeInEyes, v != 0 ? 1 : 0); }
static double G_VrBrightEyes() { return g_vr.cfg.brightInEyes; }
static const char* A_VrBrightEyes(double v) { return VrStoreU(&g_vr.cfg.brightInEyes, v != 0 ? 1 : 0); }
static double G_VrPanelFlat() { return g_vr.cfg.panelFlatTest; }
static const char* A_VrPanelFlat(double v) { return VrStoreU(&g_vr.cfg.panelFlatTest, v != 0 ? 1 : 0); }
static double G_VrHudMkScale() { return g_vr.cfg.hudMarkerScale; }
static const char* A_VrHudMkScale(double v) {
    return (v >= kVrHudMarkerScaleMin && v <= kVrHudMarkerScaleMax) ? VrStoreF(&g_vr.cfg.hudMarkerScale, v) : "0.25 .. 4";
}
static double G_VrHudMarkers() { return g_vr.cfg.hudMarkersInEyes; }
static const char* A_VrHudMarkers(double v) { return VrStoreU(&g_vr.cfg.hudMarkersInEyes, v != 0 ? 1 : 0); }
static double G_KeyFours() { return GPHotkeyGet(GPHK_VR_FOURS); }
static const char* A_KeyFours(double v) { return GPHotkeySet(GPHK_VR_FOURS, (int)v); }
static double G_KeyNoclip() { return GPHotkeyGet(GPHK_NOCLIP); }
static const char* A_KeyNoclip(double v) { return GPHotkeySet(GPHK_NOCLIP, (int)v); }
static double G_KeyNcUp() { return GPHotkeyGet(GPHK_NC_UP); }
static const char* A_KeyNcUp(double v) { return GPHotkeySet(GPHK_NC_UP, (int)v); }
static double G_KeyNcDown() { return GPHotkeyGet(GPHK_NC_DOWN); }
static const char* A_KeyNcDown(double v) { return GPHotkeySet(GPHK_NC_DOWN, (int)v); }
static double G_KeyNcBoost() { return GPHotkeyGet(GPHK_NC_BOOST); }
static const char* A_KeyNcBoost(double v) { return GPHotkeySet(GPHK_NC_BOOST, (int)v); }
// [Player] missiles on foot (gpig_missile.cpp reads both in the TICK: live)
static double G_KeyMissile() { return GPHotkeyGet(GPHK_MISSILE); }
static const char* A_KeyMissile(double v) { return GPHotkeySet(GPHK_MISSILE, (int)v); }
static double G_MissileAny() { return g_gp.missileLockAny; }
static const char* A_MissileAny(double v) { g_gp.missileLockAny = v != 0 ? 1 : 0; return NULL; }
// [Player] missile tuning (gpig_missile.cpp reads the keys on first use and keeps them; the appliers check the ranges)
static double G_MslImmune() { return GPMissileTuneGet(GPMT_LOCK_IMMUNE); }
static const char* A_MslImmune(double v) { return GPMissileTuneSet(GPMT_LOCK_IMMUNE, v); }
static double G_MslBounces() { return GPMissileTuneGet(GPMT_DEFL_BOUNCES); }
static const char* A_MslBounces(double v) { return GPMissileTuneSet(GPMT_DEFL_BOUNCES, v); }
static double G_MslHoming() { return GPMissileTuneGet(GPMT_DEFL_HOMING); }
static const char* A_MslHoming(double v) { return GPMissileTuneSet(GPMT_DEFL_HOMING, v); }
static double G_MslLife() { return GPMissileTuneGet(GPMT_DEFL_LIFE); }
static const char* A_MslLife(double v) { return GPMissileTuneSet(GPMT_DEFL_LIFE, v); }
static double G_MslSounds() { return GPMissileTuneGet(GPMT_SOUNDS); }
static const char* A_MslSounds(double v) { return GPMissileTuneSet(GPMT_SOUNDS, v); }
static int Ch_MslSounds(int* out, int max) {
    static const int k[3] = {GPMSND_GRAFT, GPMSND_STANDIN, GPMSND_OFF};
    int n = 0;
    for (int i = 0; i < 3 && n < max; i++) out[n++] = k[i];
    return n;
}
static const char* Nm_MslSounds(int v, char* buf, size_t cap) {
    strncpy_s(buf, cap, v == GPMSND_GRAFT ? "graft (the RDV's own sounds)" : v == GPMSND_STANDIN ? "standin (sounds of the same role)"
                                                                           : "off (the game's ids)", _TRUNCATE);
    return buf;
}
static void Ini_MslSounds(int v, wchar_t* buf, size_t cap) {
    wcsncpy_s(buf, cap, v == GPMSND_GRAFT ? L"graft" : v == GPMSND_STANDIN ? L"standin" : L"off", _TRUNCATE);
}
static double G_MslSndLock() { return GPMissileTuneGet(GPMT_SND_LOCK); }
static const char* A_MslSndLock(double v) { return GPMissileTuneSet(GPMT_SND_LOCK, v); }
static double G_MslSndFire() { return GPMissileTuneGet(GPMT_SND_FIRE); }
static const char* A_MslSndFire(double v) { return GPMissileTuneSet(GPMT_SND_FIRE, v); }
static double G_MslSndBoom() { return GPMissileTuneGet(GPMT_SND_BOOM); }
static const char* A_MslSndBoom(double v) { return GPMissileTuneSet(GPMT_SND_BOOM, v); }
static double G_MslSndFlight() { return GPMissileTuneGet(GPMT_SND_FLIGHT); }
static const char* A_MslSndFlight(double v) { return GPMissileTuneSet(GPMT_SND_FLIGHT, v); }
static void GC_HlColor(float* c) { for (int k = 0; k < 4; k++) c[k] = g_gp.hlColor[k]; }
static const char* AC_HlColor(const float* c) {
    for (int k = 0; k < 4; k++) g_gp.hlColor[k] = c[k] < 0.0f ? 0.0f : c[k] > 1.0f ? 1.0f : c[k];
    return NULL;
}

static const OptDesc kOpts[] = {
    // ---- [Display] ----
    {L"Display", L"RefreshRate", "Refresh rate (Hz, 0 = highest)", K_UINT, W_RESET, 0, 0, 240,
     "Fullscreen refresh rate requested at CreateDevice/Reset. 0 = the highest the display offers at the game's resolution.",
     G_Refresh, A_Refresh},
    {L"Display", L"VSync", "VSync", K_BOOL, W_RESET, 0, 0, 1,
     "1 = keep the game's present interval (recommended; the game's limiter paces it). 0 = immediate.", G_VSync, A_VSync},
    {L"Display", L"FOVScale", "Gameplay FOV scale", K_FLOAT, W_LIVE, 0, 0.5f, 2.0f,
     "World camera only (HUD, menus and cutscenes stay stock). 1.0 = stock. Installs the 0x46C0EF hook on first use.", G_Fov, A_Fov},
    {L"Display", L"HUDScale", "HUD safe area (gameplay)", K_FLOAT, W_LIVE, 0, 0.5f, 1.0f,
     "1.0 = stock (edge widgets run off the screen); 0.92 = 4% margin per side.", G_Hud, A_Hud},
    {L"Display", L"MenuScale", "Menu safe area (front end / pause)", K_FLOAT, W_LIVE, 0, 0.5f, 1.0f, "1.0 = stock.", G_Menu, A_Menu},
    {L"Display", L"FPSLimit", "Frame limit (0 = stock 60)", K_UINT, W_LIVE, OF_ON_RELEASE, 0, 360,
     "Writes the limiter target [FPSLimitAddr] and its initializers. Needs FPSLimitAddr pinned. 30 .. 360, 0 = stock 60.", G_Fps, A_Fps},
    {L"Display", L"FPSLimitAddr", "Frame limiter address", K_RO_HEX, W_RESTART, 0, 0, 0,
     "0x0090C290 on this build. Read-only here: edit gforce_fix.ini to change it.", G_FpsAddr, NULL},
    {L"Display", L"FixTiming", "120 fps timing fixes", K_BOOL, W_LIVE, 0, 0, 1,
     "v8.2: gamescript line budget, animscript event lengths, enemy vertical-move smoothing, per-tick rate hook. Off = exact stock "
     "values. Switching it on live installs the same patches as at startup. The six '120 fps physics' rows below act only "
     "while this is on.", G_FixTiming, A_FixTiming},
    {L"Display", L"HitchPeriods", "Limiter hitch threshold (periods, 0 = auto)", K_UINT, W_LIVE, OF_ON_RELEASE, 0, 60,
     "v8.3: the limiter drops to 15 Hz after a hitch longer than N frame periods. 0 = auto 3*FPSLimit/60 (6 at 120). Stock 3. "
     "Only while FixTiming is on.", G_Hitch, A_Hitch},
    // v9.3b 120 fps physics fixes (R1-R6). Common rules in every help text.
#define GP_PHYS_RULES " Acts only while FixTiming is on and the game runs above 60 fps; at 60 fps and below (also while the " \
    "limiter ramps back up after a hitch) the game's own code runs unchanged. Off = the original bytes are put back."
    {L"Display", L"FixRopes", "  120 fps physics: ropes", K_BOOL, W_LIVE, 0, 0, 1,
     "R1: swinging ropes (OB_Rope) step their simulation once per frame with a fixed 1/30 s step, so at 120 fps they sway "
     "twice as fast. On: the rope steps 60 times per second like the stock game (it then moves in 60 Hz steps). No campaign "
     "map places an OB_Rope trigger: 'ropes xN' in the status line above shows whether any rope runs here." GP_PHYS_RULES,
     G_PhRopes, A_PhRopes},
    {L"Display", L"FixKnockback", "  120 fps physics: push / knockback slide", K_BOOL, W_LIVE, 0, 0, 1,
     "R2: after a push (fan, vacuum, Mooch trap, RDV bump, damage areas) the slide slows by 10% per frame, so at 120 fps it "
     "is half as long. On: it slows by the same amount per second as at 60 fps. The push itself is unchanged." GP_PHYS_RULES,
     G_PhKnock, A_PhKnock},
    {L"Display", L"FixRotator", "  120 fps physics: spinning objects", K_BOOL, W_LIVE, 0, 0, 1,
     "R3: rotating objects (OB_Rotator) lose 2% of their spin per frame when let go, so at 120 fps they coast half as "
     "long; their spin-up smoothing is per frame too. On: both per second like at 60 fps." GP_PHYS_RULES, G_PhRot, A_PhRot},
    {L"Display", L"FixCloth", "  120 fps physics: cloth", K_BOOL, W_LIVE, 0, 0, 1,
     "R4 (cosmetic): cloth (flags, curtains) gets twice the gravity/wind push and twice the damping per second at 120 fps "
     "(sways faster, settles sooner). On: the 60 fps motion per second. No campaign map places a Phs_Cloth trigger (cloth "
     "attached to models may exist): 'cloth xN' in the status line above shows whether any runs here." GP_PHYS_RULES,
     G_PhCloth, A_PhCloth},
    {L"Display", L"FixPhysDamping", "  120 fps physics: rigid-body damping", K_BOOL, W_LIVE, 0, 0, 1,
     "R5: physics props (knocked or spawned dynamic objects) lose their slide/spin speed per frame, twice as fast per "
     "second at 120 fps. Only visible for props with high drag. On: the 60 fps damping per second." GP_PHYS_RULES,
     G_PhDamp, A_PhDamp},
    {L"Display", L"FixCamEase", "  120 fps: camera ease (partial)", K_BOOL, W_LIVE, 0, 0, 1,
     "R6: the gameplay camera's main ease factor is clamped to 1 per frame, so at 120 fps it follows twice as fast per "
     "second. On: the 60 fps rate per second for that part only; nine other camera smoothers stay per frame, so the "
     "camera feel ends up mixed (try it, the stock 120 feel may be nicer)." GP_PHYS_RULES, G_PhCam, A_PhCam},
#undef GP_PHYS_RULES
    {L"Display", L"CamDistScale", "Third-person camera distance", K_FLOAT, W_LIVE, OF_SYNC, 0.5f, 3.0f,
     "v9.2: zoom-out multiplier for the gameplay camera (1.0 = stock, 0.5 .. 3.0). Scales the eye distance and the collision "
     "probe together, so walls still pull the camera in. Cutscene, ViewObject, Tracking, Scan and RDVInside cameras stay stock "
     "(modes: Debug > CamDistModeMask). While playing, changes ease in over a fraction of a second. Installs two code caves "
     "(0x51A23C, 0x52DC67) on the first value other than 1.0.", G_CamDist, A_CamDist},
    // ---- [Levels] ----
    {L"Levels", L"Log", "Log level loads and game-flow changes", K_BOOL, W_LIVE, 0, 0, 1, "Writes level/flow lines to gforce_fix.log.",
     G_LvlLog, A_LvlLog},
    {L"Levels", L"NewGameMap", "New Game start map", K_MAP, W_NEWGAME, 0, 0, 0,
     "Map New Game starts in (stock = m_00 BIO Training). Takes effect the next time New Game is chosen.", G_NgMap, A_NgMap},
    {L"Levels", L"NewGameEntrance", "New Game entrance", K_UINT, W_NEWGAME, OF_ON_RELEASE, 1, 20,
     "PL_StartPoint d0 of the start map (used only with a custom start map).", G_NgEnt, A_NgEnt},
    // v9.4: the button rows were W_MENU ("[MAIN MENU]") in v9.1..v9.3c, which was wrong: the menus are built once per launch
    {L"Levels", L"LevelSelectButton", "'Select Level' main-menu button", K_BOOL, W_LIVE, 0, 0, 1,
     "Adds the hidden Level Select (menu 0x0E) to the main menu, after Credits. Added when the game starts (the menus are built "
     "once); after that this toggle shows or hides it live. Not added if another mod (e.g. select_level.asi) already hooks the "
     "menu code. Level Select is keyboard/gamepad only.", G_LvlSel, A_LvlSel},
    {L"Levels", L"LevelSelectInPause", "'Select Level' in the Pause Menu", K_BOOL, W_LIVE, 0, 0, 1,
     "Adds 'Select Level' to the Pause Menu, above Quit Game. Starting a level from there abandons the current one like Load "
     "Game: progress since your last save is lost, and lives reset for the chosen difficulty. Backing out of the difficulty "
     "prompt returns to the Pause Menu (and the 'started from Level Select' flag goes back to its value before the pause). "
     "Added when the game starts; after that this toggle shows or hides it live. Not added if another mod (e.g. "
     "select_level.asi) already hooks the menu code.", G_LvlSelPause, A_LvlSelPause},
    {L"Levels", L"LevelSelectDevLevels", "Level Select: show dev levels", K_BOOL, W_LIVE, 0, 0, 1,
     "Lists the developers' test levels that ship with the game in Level Select, marked [DEV] and sorted after the story "
     "levels. A level is listed only if its map file is in the game's own file list; there is no fixed list (the log names "
     "every shown and hidden one). These are unfinished test maps: they may have no start point, sound, music, objectives or "
     "exit, and may be unstable. Don't save in them (a save would record a test level): use a throwaway slot. You start with "
     "the New Game inventory. Applies the next time Level Select opens. Level Select is keyboard/gamepad only.",
     G_LvlSelDev, A_LvlSelDev},
    // ---- [Player] (v9.3b: Jump to + Noclip; Player tab and the Target tab's lock row) ----
    {L"Player", L"JumpRingRadius", "Jump: landing distance from a target (m)", K_FLOAT, W_LIVE, 0, 0.5f, 5.0f,
     "Jump to lands on the first good spot of a ring this far around a target that has a body (enemies, NPCs, objects), "
     "facing it; the spot toward you is tried first, then every 45 degrees. Volume triggers (TR_/PL_) are landed on directly; "
     "level exits, killzones, hurt zones and liquid hazards are landed just outside their volume. Default 1.5.", G_JRing, A_JRing},
    {L"Player", L"JumpProbeDepth", "Jump: floor search depth (m)", K_FLOAT, W_LIVE, 0, 1.0f, 30.0f,
     "How far below (target height + 1 m) the game's floor probe looks for ground at each ring spot. Default 5.0.", G_JDepth, A_JDepth},
    {L"Player", L"JumpMaxStep", "Jump: max floor step to the target (m)", K_FLOAT, W_LIVE, 0, 0.25f, 10.0f,
     "A ring spot whose floor is more than this above or below the floor under the target is skipped (ledges, pits). "
     "Default 1.5.", G_JStep, A_JStep},
    {L"Player", L"JumpGrace", "Jump: no-damage time after a jump (s)", K_FLOAT, W_LIVE, OF_ZERO_OFF, 0.0f, 10.0f,
     "Raises Darwin's damage-block timer to this many seconds after each jump (the game's own timer, raise-only; falls and "
     "kill volumes still kill). 0 = off. Default 1.5.", G_JGrace, A_JGrace},
    {L"Player", L"JumpConfirmDanger", "Jump: two clicks into a level exit / killzone", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = when the landing spot is inside a level exit (TR_LoadLevel) or a killzone, Jump to turns into a red 'Really?' button "
     "that needs a second click. 0 = jump at once (it still names them). Hurt zones, liquid hazards, cutscene and distance "
     "triggers, checkpoints and save points are only named. Section warp (Level tab) uses it too: a start inside a level exit "
     "or killzone asks once more (the warp also moves the respawn point there). Default 1.", G_JConfirm, A_JConfirm},
    {L"Player", L"NoclipKey", "Noclip key (on / off)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_NOCLIP, 0,
     "Starts / stops noclip while playing, also with the menu closed (default: no key). Same rules as the other hotkeys: "
     "the game does not see it while it is held.", G_KeyNoclip, A_KeyNoclip},
    {L"Player", L"NoclipUpKey", "  Noclip up (held key)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_NC_UP, 0,
     "Held while flying: rise (default Space; gamepad: RB). A held key, not a hotkey: the game still sees it, no Ctrl/Shift/"
     "Alt combinations, but Left Ctrl, Left Shift etc. work on their own. Clear = gamepad only.", G_KeyNcUp, A_KeyNcUp},
    {L"Player", L"NoclipDownKey", "  Noclip down (held key)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_NC_DOWN, 0,
     "Held while flying: sink (default Left Ctrl; gamepad: LB).", G_KeyNcDown, A_KeyNcDown},
    {L"Player", L"NoclipBoostKey", "  Noclip faster (held key)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_NC_BOOST, 0,
     "Held while flying: NoclipBoost times faster (default Left Shift; gamepad: left stick click).", G_KeyNcBoost, A_KeyNcBoost},
    {L"Player", L"NoclipSpeed", "Noclip speed (m/s)", K_FLOAT, W_LIVE, 0, 1.0f, 50.0f,
     "Flying speed; the same at any frame rate (scaled by the game's frame time). Default 8.0.", G_NcSpeed, A_NcSpeed},
    {L"Player", L"NoclipBoost", "Noclip faster factor", K_FLOAT, W_LIVE, 0, 1.0f, 10.0f,
     "Speed multiplier while the faster key is held. Default 4.0.", G_NcBoost, A_NcBoost},
    {L"Player", L"NoclipExit", "Noclip exit: drop where you are", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = leaving noclip puts Darwin on the floor below (up to 30 m down, not into a level exit or killzone), else back "
     "where noclip started. 0 = always back where it started. Default 1.", G_NcExit, A_NcExit},
    {L"Player", L"NoclipBlockExits", "Noclip: level exits do not trigger", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while flying, level-exit volumes (TR_LoadLevel) do not start a level change (scripted messages still do). "
     "Default 1.", G_NcExits, A_NcExits},
    {L"Player", L"NoclipBlockKillzones", "Noclip: killzones do not kill", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while flying, killzones kill nobody (enemies included); one already counting down finishes. Every other volume "
     "(checkpoints, cutscenes, ambushes, doors, pickups) still fires when you fly through it. Default 1.", G_NcKill, A_NcKill},
    {L"Player", L"MissileKey", "Missiles key (hold = lock on, release = fire)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_MISSILE, 0,
     "Missiles on foot: hold to lock on to up to 4 enemies under the aim, release to fire the RDV's homing missiles (Darwin "
     "only; default: no key). The game does not see the key while it is held, so pick one the game does not use. No "
     "Ctrl/Shift/Alt; Mouse 4 / Mouse 5 work too (Rebind, then press the side button; they also reach the game, so leave them "
     "unbound in the game's controls). Needs missile ammo: Player tab '+50 missile ammo' (Drive RDV gives 50 too).",
     G_KeyMissile, A_KeyMissile},
    {L"Player", L"MissileLockAny", "  Missiles: lock on to any object", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the missile key locks on to any object the aim ray finds (as the RDV does: doors, props); 0 = living enemies only. "
     "Default 0.", G_MissileAny, A_MissileAny},
    {L"Player", L"MissileLockImmune", "  Missiles: lock on to immune enemies", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = enemies whose lock label reads 'immune: deflects' (every missile hit deflects off them) can be locked too; the label "
     "and the Action log line say so. 0 = such picks are refused (the log names the reason). Default 1.", G_MslImmune, A_MslImmune},
    {L"Player", L"MissileDeflectBounces", "  Missiles: deflected missile homes for (bounces)", K_UINT, W_LIVE, 0, 0, 20,
     "A missile an enemy deflects keeps homing on its target. After this many bounces it drops the target and flies on until it "
     "explodes on scenery; 0 or 1 = at the first deflect. Default 3.", G_MslBounces, A_MslBounces},
    {L"Player", L"MissileDeflectHoming", "  Missiles: deflected missile homes for (s)", K_FLOAT, W_LIVE, 0, 0.1f, 10.0f,
     "... or after this many seconds of the missile's own age since its first deflect, whichever comes first. Default 1.0.",
     G_MslHoming, A_MslHoming},
    {L"Player", L"MissileDeflectLife", "  Missiles: deflected missile ends after (s)", K_FLOAT, W_LIVE, 0, 0.2f, 15.0f,
     "A deflected missile that flies on this many seconds after its first deflect ends there (its own lifetime end). At least "
     "the homing time + 0.1 s. Default 3.0.", G_MslLife, A_MslLife},
    {L"Player", L"MissileSounds", "  Missiles: sounds", K_CHOICE, W_LIVE, 0, 0, 0,
     "Missile sounds on maps without an RDV level. graft: the RDV missile's own lock, fire, flight and explosion sounds. "
     "GPigMAN reads their samples from the game's data\\File_COM.000 and adds the four sounds to the game's resident speech "
     "sound bank (a private copy of its sound table in memory; nothing is written to disk), so the game plays them itself. "
     "standin: sounds of the same role that every level has (the MissileSound ids below). off: the game's own ids (silent on "
     "most maps). graft plays the stand-ins while it is not installed (state in the Player tab); it is set up in the main "
     "menu, so a first switch to graft inside a level takes effect after the next main menu. Default graft.",
     G_MslSounds, A_MslSounds, NULL, NULL, Ch_MslSounds, Nm_MslSounds, Ini_MslSounds},
    {L"Player", L"MissileSoundLock", "  Missile stand-in: lock beep (sfx id)", K_HEX, W_LIVE, 0, 0, 0,
     "Stand-in lock beep, an sfx id 0x2D7xxxxx (0 = no beep). Plays with MissileSounds standin, and with graft while the graft is "
     "not installed. Default 0x2D700048 (the scan visor's new-target cue).", G_MslSndLock, A_MslSndLock},
    {L"Player", L"MissileSoundFire", "  Missile stand-in: fire (sfx id)", K_HEX, W_LIVE, 0, 0, 0,
     "Stand-in fire sound (0 = the game's id kept). Default 0x2D700040 (Mooch's weapon fire).", G_MslSndFire, A_MslSndFire},
    {L"Player", L"MissileSoundBoom", "  Missile stand-in: explosion (sfx id)", K_HEX, W_LIVE, 0, 0, 0,
     "Stand-in explosion sound (0 = the game's id kept). Default 0x2D700294 (the Shot Bolter bolt's impact).", G_MslSndBoom,
     A_MslSndBoom},
    {L"Player", L"MissileSoundFlight", "  Missile stand-in: flight (sfx id)", K_HEX, W_LIVE, 0, 0, 0,
     "Stand-in sound of the flying missile (0 = the game's id kept, the default).", G_MslSndFlight, A_MslSndFlight},
    // ---- [Target] (v9.3b: Target tab) ----
    {L"Target", L"ExperimentalActions", "Experimental actions (Target tab)", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the Target tab offers an Experimental section with composed actions that are not runtime-tested yet, each a two-click "
     "'Really?' button with every step in the Action log: Revive (placed enemies: clear the stored state, then the engine's "
     "own 0xBB 'allow respawn' and 0x75 'spawn now' messages), Respawn and Respawn as variant (0x21 despawn, wait for the "
     "body to go, write the variant, 0xBB, 0x75; variants come from engine data: Food Processor liquids, egg fan classes "
     "with the same model, skins other humans of this level use), Instant weaponise (the engine's own instant path "
     "0x412719) and Berserk allied / hostile. Crash sites stay blocked. Turning it off stops a running action. "
     "Default 0. Back up your save first.", G_ExpAct, A_ExpAct},
    // v9.3c unified Target tab picker (gpig_core.cpp): all live; the list re-reads them every frame
    {L"Target", L"PickSource", "Picker source", K_CHOICE, W_LIVE, OF_SYNC, 0, 0,
     "Where the Target tab's list looks: Aim cone (along the camera ray, best aimed first) or Nearby (around your "
     "character, nearest first; also works in Pause). Typing a number in the list's #idx field lists that trigger number "
     "instead. The list's own combo writes this option too. Default Aim cone.", G_PickSrc, A_PickSrc, NULL, NULL,
     Ch_PickSrc, Nm_PickSrc, Ini_PickSrc},
    {L"Target", L"PickFilter", "Picker filter", K_CHOICE, W_LIVE, OF_SYNC, 0, 0,
     "What the list shows, from engine data: Things (enemies, objects, doors: the MO_ / OB_ / CO_ families), Enemies (MO_), "
     "Triggers & logic (every other family), Progression (Level logic gate / step tiers; campaign maps only), Containers "
     "(OB_Container or the IO_Container visual), All, or one Class: seen in range. Also the grab key's last fallback. "
     "Default Things.", G_PickFlt, A_PickFlt, NULL, NULL, GPPickFilterChoices, GPPickFilterName, Ini_PickFlt},
    {L"Target", L"PickRange", "Picker range (m)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 5.0f, 200.0f,
     "Aim cone length and Nearby radius of the list, and the grab key's aim range, in metres. Default 60.", G_PickRange, A_PickRange},
    {L"Target", L"PickConeDeg", "Picker aim cone (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 2.0f, 45.0f,
     "Half-angle of the aim cone; a target within 1.2 m of the ray also counts. Default 10.", G_PickCone, A_PickCone},
    {L"Target", L"PickRows", "Picker visible lines", K_UINT, W_LIVE, 0, 4, 12,
     "Visible lines of the list (it keeps a fixed height and scrolls for more, up to 16 rows). Default 8.", G_PickRows, A_PickRows},
    {L"Target", L"PreferScanTarget", "Scan target first", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while the scan visor has a target it is the list's first row ([scan]), whatever the source and filter, and the "
     "grab key's first pick. Default 1.", G_PreferScan, A_PreferScan},
    {L"Target", L"TraceModes", "Trace the focused enemy to the log", K_BOOL, W_LIVE, OF_SYNC, 0, 1,
     "1 = every change of the FOCUSED enemy's state parts (AI mode, flags 694/695/697, look want/is, resource owner, stun, "
     "senses, stored state) is written to gforce_fix.log, one line per change, also with the menu closed. For checking "
     "what the engine does after an action (the Action log shows the first 60 ticks). Same switch as the Target tab's "
     "Advanced checkbox. Default 0.", G_TraceModes, A_TraceModes},
    // ---- [Overlay] ----
    {L"Overlay", L"Enabled", "Overlay enabled", K_BOOL, W_RESTART, 0, 0, 1,
     "0 = no overlay at the next launch. The proxy-only fixes (display, FOV, HUD, frame limit, timing, levels and the v9.2 "
     "CamDistScale) still apply. Re-enable by editing gforce_fix.ini.",
     G_Enabled, NULL},
    {L"Overlay", L"ToggleKey", "Menu key (open / close)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_TOGGLE, 0,
     "Opens and closes this interactive menu (default Insert). Rebind, then press the key or combination (Ctrl, Shift, Alt "
     "allowed); Esc cancels. Keys used by another hotkey, Esc, the Windows keys and Alt+F4/Enter/Space/Tab are refused. "
     "Extra modifiers do not stop a hotkey; when two share a key the one with more modifiers wins (Ctrl+Insert = pin). "
     "The game does not see a hotkey's key while it is held (Ctrl/Shift/Alt themselves still reach it).",
     G_KeyToggle, A_KeyToggle},
    {L"Overlay", L"PinKey", "Pin key (panels stay, input to game)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_PIN, 0,
     "PINNED mode (default Ctrl+Insert): the panels stay on screen, dimmed and non-interactive, readouts stay live, and all "
     "input goes to the game exactly as without the menu. The menu key still opens the full menu; closing it returns to "
     "the pinned panels. Pressed while the menu is open it pins and closes the menu; pressed again it unpins. The pinned "
     "state lasts for this session only. Clear = no key (the menu header has Pin / Unpin).",
     G_KeyPin, A_KeyPin},
    {L"Overlay", L"GrabKey", "Grab key (focus the aimed target)", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_GRAB, 0,
     "Focuses what you aim at, also with the menu closed or pinned (default Home): the scan visor's target if the visor is "
     "up (Target > PreferScanTarget), else the best enemy/appliance in the aim cone, else the best aimed trigger for "
     "Target > PickFilter. The focus glows (Highlight below) and is what the Target tab acts on. Nothing under the "
     "aim clears the focus. A short message confirms it. Ignored while you type in a text field of this menu.",
     G_KeyGrab, A_KeyGrab},
    {L"Overlay", L"BlockInput", "Block game input while open", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the game receives no keyboard/mouse/gamepad input while the overlay is open (it keeps running).", G_Block, A_Block},
    {L"Overlay", L"Scale", "UI scale (0 = auto)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.0f, 4.0f,
     "0 = window height / 1080. Applied before the next overlay frame.", G_Scale, A_Scale},
    {L"Overlay", L"Highlight", "Highlight the focused target", K_BOOL, W_LIVE, 0, 0, 1,
     "v9.2: the FOCUSED target glows (focus = click a row in the Target tab's list, 'Focus aim target', or "
     "the Grab key while playing). "
     "Aiming alone never glows. It stays while this overlay is closed, until Release, or until the target dies, despawns "
     "or the level changes. Master switch for the two options below.", G_Hl, A_Hl},
    {L"Overlay", L"HighlightGhost", "  Through-wall tint (native)", K_BOOL, W_LIVE, 0, 0, 1,
     "The game draws the focused model in the highlight colour on top of walls (its own per-item render flags, data only). "
     "Restored exactly when the focus is released. Paused while the scan visor or the goggles are up and during cutscenes. Needs a visible "
     "model: doors and other triggers without one get the box only.", G_HlGhost, A_HlGhost},
    {L"Overlay", L"HighlightBox", "  Box, name + distance, edge arrow", K_BOOL, W_LIVE, 0, 0, 1,
     "Drawn by this overlay: a 3D box around the focused target (a ring when it has no model or no bounds), its name and "
     "distance, and an arrow at the screen edge when it is off screen or behind the camera.", G_HlBox, A_HlBox},
    {L"Overlay", L"HighlightColor", "  Highlight colour", K_COLOR, W_LIVE, 0, 0, 1,
     "R,G,B,A, each 0..1 (default orange 1.0,0.45,0.1,0.6). The tint uses A as its opacity (kept within 0.05 .. 0.95); "
     "the box and the label use the colour at full opacity.", NULL, NULL, GC_HlColor, AC_HlColor},
    {L"Overlay", L"PinnedCompact", "Compact pinned view (Target tab)", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = pinning (Pin key) while the Target tab is selected shows a small 5-line panel instead of the whole menu: the "
     "focus, its state, a warning, the running job / last result and what is in the aim. Other tabs pin the whole menu as "
     "before. 0 = always the whole menu. Default 1.", G_PinCompact, A_PinCompact},
    {L"Overlay", L"HoverPreview", "Hover preview box", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while the menu is open, hovering a row of the Target tab's list, a link, a Level logic node or a Section warp "
     "start (Level tab) draws a thin cyan box on that entity (this overlay only: nothing is written to the game, and it is not the glow, which stays on the "
     "focus). Default 1.", G_HoverPrev, A_HoverPrev},
    // ---- v9.5 vision begin ----
    {L"Overlay", L"VisionShape", "Vision range ring + cone", K_BOOL, W_LIVE, OF_SYNC, 0, 1,
     "1 = while the menu is open the focused enemy's vision is drawn: the range ring (the exact CanSee range gate, 3D distance between the "
     "item positions) and the yaw / pitch cone (axes = the owner item's matrix, INFERRED). Overlay only: nothing is written to the game. "
     "Also a checkbox in the Target tab's Vision block. Default 1.", G_VisionShape, A_VisionShape},
    // ---- v9.5 vision end ----
    // ---- [MCP] (v9.4: AI assistant link, gpig_rpc.cpp + the gpigmcp bridge; everything off by default; user-only rows) ----
    {L"MCP", L"Server", "MCP server (AI assistant link)", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = serve \\\\.\\pipe\\gpigman (this Windows user + SYSTEM only, local processes only) for the gpigmcp bridge, which "
     "offers " GPIG_NAME " to an AI assistant (MCP client) on this PC or the LAN. 0 = off: the assistant is disconnected at once and its "
     "queued actions are dropped. The network side (address, port, allowed PC, token) is gpigmcp\\gpigmcp.ini. Needs "
     "[Overlay] Enabled=1. Default 0.",
     G_McpServer, A_McpServer},
    {L"MCP", L"AllowActions", "  MCP: allow actions", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the assistant may run actions (focus, messages, modes, enemy ops, jump, noclip, live settings) through the same "
     "gates, focus rule and two-click rules as these menus (its 'confirm' = your second click; every action on an entity needs "
     "the focus, the glowing target). 0 = observe only. Default 1.",
     G_McpActions, A_McpActions},
    {L"MCP", L"RawWrite", "  MCP: allow raw memory writes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the assistant may write game memory (mem.write, at most 256 bytes, never the proxy DLL or system modules; still "
     "needs confirm). Every write is logged with the bytes before and after. Default 0: leave it off.", G_McpRaw, A_McpRaw},
    {L"MCP", L"MessageTap", "  MCP: engine message tap (observe)", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = record every engine trigger message (vtable slot 7 of the 155 trigger classes is pointed at a recorder that calls "
     "the original): the assistant can read them (msgs.poll). Observe only, nothing is dropped or changed. Installed at the "
     "next frame; 0 puts the original entries back. Default 0.", G_McpTap, A_McpTap},
    {L"MCP", L"BridgeAutoStart", "  MCP: start the bridge with the server", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = start gpigmcp\\gpigmcp.exe (next to GForce.exe) when the server runs; it closes with the game and when Server is "
     "switched off (job object). 0 = run the bridge yourself. Default 0.", G_McpAuto, A_McpAuto},
    // ---- [Debug] ----
    {L"Debug", L"Log", "Write gforce_fix.log", K_BOOL, W_LIVE, 0, 0, 1, "The proxy log next to GForce.exe.", G_DbgLog, A_DbgLog},
    {L"Debug", L"HudTreeLog", "Log the HUD widget layout", K_BOOL, W_LIVE, 0, 0, 1,
     "Diagnostics only: makes the log large. Installs the HUD hook if it is not installed.", G_Tree, A_Tree},
    {L"Debug", L"CamDistModeMask", "Camera distance: camera modes (hex)", K_HEX, W_LIVE, OF_SYNC | OF_ON_RELEASE, 0, 0,
     "v9.2: bit n = camera mode 0x441100nn gets the CamDistScale multiplier. Default 01477E94 = Third 02, Conversation 04, "
     "Fly 07, Climb 09, ClimbRotate 0A, Jetpack 0B, ThirdShooter 0C, ThirdScan 0D, ThirdPassive 0E, ThirdStrafe 10, Vacuum 11, "
     "GrappleFly 12, Dash 16, VacuumAim 18. Optional: RDV 13 (00080000). ViewObject 00, Initialise 01, Cutscene 03, Scan 05, "
     "SecondPad 06, Tracking 14 and RDVInside 17 (0090006B) are always removed. Applied when you press Enter or leave the field.",
     G_CamMask, A_CamMask},
    {L"Debug", L"DumpImage", "Dump the decrypted exe at launch", K_BOOL, W_RESTART, 0, 0, 1, "Writes the in-memory GForce.exe once per launch.",
     G_Dump, NULL},
    {L"Debug", L"DumpPath", "Dump path", K_TEXT, W_RESTART, 0, 0, 0, "Empty = GForce_memdump.exe next to GForce.exe.", NULL, NULL},
    // ---- v9.5 spcore begin ---- [Spawn] (GPigMAN spawner: Level tab "Spawner" section, Target tab rows; user-only rows for the assistant)
    {L"Spawn", L"Enabled", "Spawner enabled (master switch)", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the spawner may run: spawn any of the 40 MO classes, Duplicate / Copy the focused enemy, spawn placed enemies that have "
     "no body yet (Spawn now, Enable, Respawn, Open box, Wake squad, Start wave, Spawn group), Despawn / Put back. 0 = off: the "
     "readouts (the reason an enemy has not spawned, the picker text and filter, the lists) show, every action is disabled "
     "with 'Settings > Spawn', and a running job stops. Everything the spawner changes is reset by reloading the level. The "
     "assistant's spawn.create / spawn.despawn / spawn.putback (MCP) need this switch too; only the user can turn it on "
     "(settings.set refuses the [Spawn] rows). Default 0.",
     G_SpEnabled, A_SpEnabled},
    {L"Spawn", L"Placement", "Spawn placement (default)", K_CHOICE, W_LIVE, 0, 0, 0,
     "Where a class spawn goes: Crosshair (the game's aim ray, engine raycast; with the menu open on keyboard + mouse the ray follows "
     "the mouse cursor), Next to the focus (the Jump-to ring around the focused target), In front of you (4 m ahead). Always on a floor "
     "found by the respawn point's own probe, in an active zone, facing you; a level exit / killzone at the spot is two-click. "
     "The Level tab's combo overrides it per session. Default Crosshair.",
     G_SpPlace, A_SpPlace, NULL, NULL, Ch_SpPlace, Nm_SpPlace, Ini_SpPlace},
    {L"Spawn", L"MaxAlive", "Spawned enemies before 'Really?'", K_UINT, W_LIVE, 0, 4, 64,
     "Soft cap of live spawner records (4 .. 64): above it every spawn is a two-click ('performance'). The engine has no cap; the "
     "list holds 64. Default 24.", G_SpMax, A_SpMax},
    {L"Spawn", L"KeepWhenAreaUnloads", "Keep spawns when their area unloads", K_BOOL, W_LIVE, 0, 0, 1,
     "Default of the Level tab's 'Keep when area unloads' option: game flag 14 (0x4000), the one 30 placed enemies use: the body stays "
     "frozen when its area unloads instead of being deleted (a deleted dynamic spawn comes back when the area reloads). Default 0.",
     G_SpKeep, A_SpKeep},
    // ---- v9.5 spcore end ----
    // ---- [VR] (gpig_vr_*.cpp: Direct3D 9Ex device, native-size lock, OpenXR probe, stereo; user-only rows except the stereo
    // tuning rows on kMcpRows; status block + buttons below) ----
    {L"VR", L"Enabled", "VR enabled (Direct3D 9Ex device)", K_BOOL, W_RESTART, 0, 0, 1,
     "1 = at the next launch the game runs on a Direct3D 9Ex device in a window, with the size lock and the OpenXR probe. "
     "0 = off (default): no VR code runs.", G_VrEnabled, NULL},
    {L"VR", L"Mode", "VR mode", K_CHOICE, W_RESTART, 0, 0, 0,
     "On demand = 'Enter VR' below starts a headset session. Auto = Enter VR runs once, at the first level, while SteamVR "
     "runs (Runtime=auto or steamvr). Probe = after the game creates its device, load the OpenXR runtime once, log what it "
     "offers (runtime, extensions, eye sizes, D3D11 adapter) and test the shared texture formats ('Enter VR' works too). "
     "Read at launch; 'Run probe' below probes at any time. Default On demand.",
     G_VrMode, NULL, NULL, NULL, Ch_VrMode, Nm_VrMode, Ini_VrMode},
    {L"VR", L"Runtime", "OpenXR runtime", K_CHOICE, W_LIVE, 0, 0, 0,
     "auto = SteamVR's runtime while SteamVR runs, else the registry's active runtime. The system's OpenXR setting is never "
     "changed. A runtime manifest path (.json) is set in gforce_fix.ini. Used by the next probe and the next Enter VR. "
     "Default auto.",
     G_VrRuntime, A_VrRuntime, NULL, NULL, Ch_VrRuntime, Nm_VrRuntime, Ini_VrRuntime},
    {L"VR", L"ProbeSecondRuntime", "  Probe: also the registry runtime", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = with Runtime=auto and SteamVR running, the probe also loads the registry's active runtime afterwards, in a second "
     "instance (logged as pass 1). 0 = one runtime per probe, so a running SteamVR / Virtual Desktop session never sees a "
     "second runtime. Read when a probe starts. Default 0.", G_VrProbe2, A_VrProbe2},
    {L"VR", L"Resolution", "Eye size (back buffer)", K_CHOICE, W_LIVE, 0, 0, 0,
     "Back-buffer (eye) size of the size lock. WxH: the lock starts at launch and 'Apply size' switches it on and off; auto: "
     "the headset runtime's recommended eye size (from the VR session, else the last probe) x RenderScale; game: no lock. "
     "Stored at once; takes effect at Enter VR, at once while VR runs, or at the next 'Apply size' or launch (a Reset the game "
     "starts keeps the current lock size). Default auto.",
     G_VrRes, A_VrRes, NULL, NULL, Ch_VrRes, Nm_VrRes, Ini_VrRes},
    {L"VR", L"RenderScale", "  Eye size scale (Resolution=auto)", K_FLOAT, W_LIVE, 0, 0.5f, 2.0f,
     "Resolution=auto only: the eye size is the runtime's recommended size (from the VR session, else the last probe) times "
     "this factor, aligned to 8 and clamped to the device and runtime limits. While VR runs a change switches the eye size "
     "after it has held for half a second (one dropped frame); else it is used at the next Enter VR or 'Apply size'. "
     "0.5 .. 2.0, default 1.0.", G_VrScale, A_VrScale},
    {L"VR", L"FollowRuntimeResolution", "  Follow the runtime's resolution", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while VR runs with Resolution=auto, a new recommended size from the runtime (SteamVR per-app resolution, Virtual "
     "Desktop quality preset; needs the runtime's view-change event) switches the eye size. 0 = it applies at the next Enter "
     "VR. Default 1.", G_VrFollowRes, A_VrFollowRes},
    {L"VR", L"AllowAboveRuntimeMax", "  Allow eye sizes above the runtime's maximum", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = an eye size above the runtime's maximum image size is not clamped (tests; the session falls back to two swapchains "
     "or ends when the runtime refuses it). 0 = clamped to it. Used at the next eye-size decision. Default 0.",
     G_VrAboveMax, A_VrAboveMax},
    {L"VR", L"Space", "  Headset reference space", K_CHOICE, W_LIVE, 0, 0, 0,
     "The OpenXR space the headset's views and image use. auto = LOCAL, or STAGE when LOCAL is tilted against STAGE (some "
     "runtimes, e.g. SteamVR with a Quest through Virtual Desktop, give a LOCAL space that is upside down; the check runs "
     "when the session starts and after the runtime moves either space). LOCAL / STAGE = that space (STAGE without one = "
     "LOCAL). The system recentre re-takes forward in either space. Settings > VR shows the space in use and the "
     "measured tilt. Used at the next Enter VR. Default auto.",
     G_VrSpace, A_VrSpace, NULL, NULL, Ch_VrSpace, Nm_VrSpace, Ini_VrSpace},
    {L"VR", L"MirrorWindow", "Desktop window", K_CHOICE, W_LIVE, 0, 0, 0,
     "While the lock is on, the game window is resized to the eye aspect (fit), left as is (keep) or given a client size "
     "(WxH, set in gforce_fix.ini); restored when the lock goes off. Default fit.",
     G_VrMirror, A_VrMirror, NULL, NULL, Ch_VrMirror, Nm_VrMirror, Ini_VrMirror},
    {L"VR", L"ForceWindowed", "Windowed VR device", K_BOOL, W_RESTART, 0, 0, 1,
     "1 (default) = the VR device is windowed (needed for the size lock). 0 = the game's own choice: fullscreen is an Ex "
     "device at the game's resolution with the adapter's display mode (no size lock; stereo arms on it as on the windowed "
     "device, the eyes are the back-buffer size; a display mode change, e.g. after Alt-Tab, requests the game's own device "
     "recovery).", G_VrFw, NULL},
    {L"VR", L"Log", "VR log detail", K_UINT, W_LIVE, 0, 0, 2,
     "0 = events only, 1 = summaries (default; incl. a 'vr-tick' line every 10 s: ms per tick for update, render, Present "
     "and the texture remap / lock hooks), 2 = every resource and window (large log).", G_VrLog, A_VrLog},
    // stereo (gpig_vr_render.cpp): the engine's own dual-eye loop into one shared eye texture; read at every frame
    {L"VR", L"Stereo", "Stereo (both eyes, shared eye texture)", K_BOOL, W_LIVE, OF_SYNC, 0, 1,
     "1 = render both eyes through the engine's own dual-eye loop and copy them into one shared eye texture (left | right, "
     "each the back-buffer size), in every flow in which the game window renders. Arms at the next frame when every gate "
     "allows it (the Stereo line below says why not); patches the engine's eye loop (7 sites), restored when off or when a "
     "gate fails. Needs Enabled=1. Also the Stereo button below. VR keeps stereo on while a headset session runs, whatever "
     "this setting. Default 0.",
     G_VrStereo, A_VrStereo},
    {L"VR", L"MirrorMode", "Desktop shows (stereo)", K_CHOICE, W_LIVE, 0, 0, 0,
     "What the desktop window shows while stereo is on: right eye (as rendered), left eye (copied back over it), both eyes "
     "side by side (letterboxed), or off (no desktop Present for frames whose eyes reached the eye texture: the window keeps "
     "its last picture; movies, loading screens, window resizes and this menu keep showing). The HUD and this overlay draw "
     "on top. off needs this menu (it brings the desktop back): without the overlay it shows the right eye. Default right eye.",
     G_VrMirrorMode, A_VrMirrorMode, NULL, NULL, Ch_VrMirrorMode, Nm_VrMirrorMode, Ini_VrMirrorMode},
    {L"VR", L"MirrorFps", "  Desktop Presents per second (0 = all)", K_UINT, W_LIVE, 0, 0, 120,
     "While stereo is on with right / left / sbs: real desktop Presents per second (1 .. 120); the frames in between skip the "
     "desktop Present like off. 0 = every frame (default).", G_VrMirrorFps, A_VrMirrorFps},
    {L"VR", L"TestFovLeft", "  Test fov: left (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 10.0f, 80.0f,
     "Test projection of the left eye: half-angle from its view axis to the left edge (10 .. 80). The right eye mirrors left "
     "and right. Also widens the culling fov while stereo is on. Used while no headset session runs (in VR the headset's "
     "fovs apply). Default 45.75 (with up / down 30 the game's own 60 degree view on a 16:9 eye: atan(tan 30 x 16 / 9)).",
     G_VrFovL, A_VrFovL},
    {L"VR", L"TestFovRight", "  Test fov: right (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 10.0f, 80.0f,
     "Test projection of the left eye: half-angle to the right edge (10 .. 80); the right eye uses it for its left edge. "
     "Used while no headset session runs. Default 45.75.", G_VrFovR, A_VrFovR},
    {L"VR", L"TestFovUp", "  Test fov: up (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 10.0f, 80.0f,
     "Test projection: half-angle to the top edge, both eyes (10 .. 80). Used while no headset session runs. Default 30 "
     "(half the game's 60 degree view).",
     G_VrFovU, A_VrFovU},
    {L"VR", L"TestFovDown", "  Test fov: down (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 10.0f, 80.0f,
     "Test projection: half-angle to the bottom edge, both eyes (10 .. 80). Used while no headset session runs. Default 30.",
     G_VrFovD, A_VrFovD},
    {L"VR", L"TestIpdMm", "  Test eye distance (mm)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 80.0f,
     "Eye distance in real millimetres (0 .. 80) at the World scale row: each eye sits WorldScale x IPD / 2000 world units "
     "beside the camera. 0 = both eyes identical. Used while no headset session runs (in VR the headset's IPD applies). "
     "Default 64.", G_VrIpd, A_VrIpd},
    {L"VR", L"CullMarginDeg", "  Culling margin (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 20.0f,
     "Degrees added to each side of the culling field of view while stereo is on (0 .. 20), so objects at the edges of the "
     "eye images are not culled. Default 5.", G_VrCull, A_VrCull},
    {L"VR", L"WorldScale", "  World scale (units per metre)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.05f, 1.0f,
     "Head movement and eye distance in the game world per real metre (0.05 .. 1.0; 0.46 = guinea-pig size). Applies at the "
     "next frame. Default 0.46.", G_VrWorldScale, A_VrWorldScale},
    {L"VR", L"MoochSteer", "Mooch steering in VR", K_CHOICE, W_LIVE, 0, 0, 0,
     "How Mooch is steered while he flies in VR. head pitch = look up / down to climb / dive, the mouse X turns him and the "
     "view, the head yaw looks around; look = the same, plus a head turn beyond the yaw dead zone turns him; mouse = mouse X "
     "turns, mouse Y climbs (Darwin's gain and invert option), the head looks around; off = the game's own steering. "
     "Changing it mid-flight hands Mooch back to the game's steering, flying level. Default head pitch.",
     G_VrMSteer, A_VrMSteer, NULL, NULL, Ch_VrMSteer, Nm_VrMSteer, Ini_VrMSteer},
    {L"VR", L"MoochView", "  Mooch: view", K_CHOICE, W_LIVE, 0, 0, 0,
     "chase = a level eye a fixed distance behind Mooch: his place in the view does not depend on his climb, so looking at "
     "him flies level and looking at a place flies there (no collision: it can enter walls). rig = the game camera's eye "
     "(collision-checked); its depression is measured and added to the head pitch, the response is offset-only with a gain "
     "of at most 1. Default chase.",
     G_VrMView, A_VrMView, NULL, NULL, Ch_VrMView, Nm_VrMView, Ini_VrMView},
    {L"VR", L"MoochPitchShape", "  Mooch: pitch shape", K_CHOICE, W_LIVE, 0, 0, 0,
     "0 catch-up = no climb inside the dead zone, from twice the dead zone Mooch flies at your gaze, a ramp between. "
     "1 offset = he flies the dead zone flatter than your gaze. MoochView=rig always uses offset. Default catch-up.",
     G_VrMShape, A_VrMShape, NULL, NULL, Ch_VrMShape, Nm_VrMShape, Ini_VrMShape},
    {L"VR", L"MoochPitchDeadzoneDeg", "  Mooch: pitch dead zone (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 2.0f, 30.0f,
     "Head pitch band around the neutral (a little below the horizon) with no climb (2 .. 30). It also bounds the chase "
     "eye's effective raise (at most 2 x (dead zone - 1)) and the lean parallax (at most dead zone - raise / 2 - 1), so "
     "looking at Mooch stays inside it. Default 8.", G_VrMDz, A_VrMDz},
    {L"VR", L"MoochPitchGain", "  Mooch: pitch gain", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.5f, 2.0f,
     "Climb angle per degree of shaped head pitch (0.5 .. 2; rig: at most 1). Default 1.", G_VrMGain, A_VrMGain},
    {L"VR", L"MoochMaxClimbDeg", "  Mooch: max climb / dive (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 10.0f, 81.0f,
     "Largest climb or dive the head (or the mouse in mouse mode) asks for (10 .. 81; the game's own limit is 81). "
     "Default 60.", G_VrMClimb, A_VrMClimb},
    {L"VR", L"MoochPitchEngage", "  Mooch: pitch waits for a level head", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = at each steering start (launch, after a pause or a gate) and after a loss of head tracking, the head pitch steers only "
     "once your head has passed the level band: launching while looking down at Darwin does not dive. Default 1.",
     G_VrMEngage, A_VrMEngage},
    {L"VR", L"MoochPitchYawLimitDeg", "  Mooch: pitch fade by head yaw (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 35.0f, 180.0f,
     "head pitch mode: full pitch steering while the head yaw is within 30 degrees of Mooch's heading, fading to none at "
     "this yaw, so looking down to the side does not dive (35 .. 180; 180 = no fade). Default 75.", G_VrMYawLim, A_VrMYawLim},
    {L"VR", L"MoochYawDeadzoneDeg", "  Mooch: head yaw dead zone (deg, look)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 2.0f, 45.0f,
     "look mode: head yaw that does not turn Mooch (2 .. 45); beyond it the extra yaw turns him. Use the mouse for large "
     "turns. Default 10.", G_VrMYawDz, A_VrMYawDz},
    {L"VR", L"MoochTurnGain", "  Mooch: mouse turn gain", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.0f, 3.0f,
     "Mouse X turn of Mooch and the view, as a factor of Darwin's own mouse turn (0 .. 3; 0 = no mouse turn). Default 1.",
     G_VrMTurn, A_VrMTurn},
    {L"VR", L"MoochSteerOnlyMoving", "  Mooch: head steers only while moving", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the head pitch (and look mode's head yaw) changes Mooch's targets only while a move key is held and 0.3 s after; "
     "otherwise the last targets stay. Default 0.", G_VrMMoving, A_VrMMoving},
    {L"VR", L"MoochChaseDist", "  Mooch: chase distance (world units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.05f, 1.0f,
     "chase view: horizontal distance of the eye behind Mooch (0.05 .. 1.0; 0.2 = about 43 cm at WorldScale 0.46). Lower "
     "it if the eye enters walls. Default 0.2.", G_VrMDist, A_VrMDist},
    {L"VR", L"MoochChaseRaiseDeg", "  Mooch: chase eye raise (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.0f, 20.0f,
     "chase view: the eye sits this angle above Mooch, so he appears this far below the view centre (0 .. 20; effective "
     "at most 2 x (dead zone - 1)). Default 5.", G_VrMRaise, A_VrMRaise},
    {L"VR", L"MoochChaseYaw", "  Mooch: chase eye follows", K_CHOICE, W_LIVE, 0, 0, 0,
     "0 view = the chase eye sits behind Mooch along the view yaw (he stays centred while turning); 1 flight = along his "
     "actual heading (a trailing camera: he swings off-centre in turns). Default view.",
     G_VrMChaseYaw, A_VrMChaseYaw, NULL, NULL, Ch_VrMChaseYaw, Nm_VrMChaseYaw, Ini_VrMChaseYaw},
    {L"VR", L"MoochParallaxMaxDeg", "  Mooch: lean parallax limit (deg)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 10.0f,
     "chase view: how far a vertical head lean may move Mooch in the view (0 .. 10; effective at most dead zone - raise / 2 "
     "- 1), so posture changes cannot steer. Default 4.", G_VrMPar, A_VrMPar},
    {L"VR", L"MoochLeanMax", "  Mooch: head lean limit (world units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.01f, 1.0f,
     "Largest head lean of the eye while Mooch flies (0.01 .. 1.0; effective at most 0.4 x the chase distance, so a lean "
     "never reaches him). Default 0.05.", G_VrMLean, A_VrMLean},
    {L"VR", L"MoochLeanSettleSec", "  Mooch: lean settle time (s)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 30.0f,
     "A held vertical posture change (sitting up, slouching) becomes the new neutral over about this time; quick head "
     "motion passes through (0 .. 30; 0 = the reference is taken at launch and kept). Default 4.", G_VrMSettle, A_VrMSettle},
    {L"VR", L"FirstPerson", "First person in VR", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = in VR your eye sits at Darwin's head (his body and drawn gadgets are hidden, the mouse X turns him, he walks where "
     "you look); climbing, ledges, the grapple, death, the RDV and cutscenes use the head-on-boom camera, and a short black "
     "blink covers each switch. 0 = the head-on-boom camera throughout. Default 1.", G_VrFp, A_VrFp},
    {L"VR", L"FpUpright", "  First person: Darwin stays upright", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = in first person Darwin walks upright instead of dropping to all fours after 1.5 s of full-speed walking; the "
     "all-fours key puts him on all fours. The Left Shift boost works upright. 0 = the game's own stance (only the eye "
     "follows the key). Default 1.", G_VrFpUp, A_VrFpUp},
    {L"VR", L"FoursKey", "  First person: all-fours key", K_HOTKEY, W_LIVE, OF_SYNC, GPHK_VR_FOURS, 0,
     "Puts Darwin on all fours (and the eye low) in first person; default: no key. Free in the game's default keyboard "
     "scheme: C, X, Z, V, Mouse 4, Mouse 5 (your own remaps are not checked). The game does not see a keyboard key while it "
     "is held; Mouse 4 / Mouse 5 reach the game too (Rebind, then press the side button). No Ctrl/Shift/Alt.",
     G_KeyFours, A_KeyFours},
    {L"VR", L"FpFoursMode", "  First person: all-fours key mode", K_CHOICE, W_LIVE, 0, 0, 0,
     "toggle = press for all fours, press again to stand; hold = all fours while the key is held. Default toggle.",
     G_VrFpFours, A_VrFpFours, NULL, NULL, Ch_VrFpFours, Nm_VrFpFours, Ini_VrFpFours},
    {L"VR", L"FpFoursAutoUpSec", "  First person: stand up when idle for (s)", K_FLOAT, W_LIVE,
     OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 10.0f,
     "toggle mode: this many seconds without movement end all fours (0 .. 10; 0 = never). Default 0.", G_VrFpAutoUp, A_VrFpAutoUp},
    {L"VR", L"FpFoursStayStopped", "  First person: on all fours when stopped", K_CHOICE, W_LIVE, 0, 0, 0,
     "While all fours is on and you let go of the movement keys: stop = Darwin plays the game's own all-fours stop and "
     "stays in it until you move, jump, draw the weapon, boost or turn all fours off (the game has no all-fours idle; "
     "whether the stop ends in an all-fours pose is for the in-game test); run = he stays in the all-fours run "
     "(a test: he is expected to keep moving forward on his own); off = he stands up. Default stop.",
     G_VrFpStay, A_VrFpStay, NULL, NULL, Ch_VrFpStay, Nm_VrFpStay, Ini_VrFpStay},
    {L"VR", L"FpFoursClearOnBoost", "  First person: a boost ends all fours", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = a Left Shift boost started while the all-fours toggle is on turns the toggle off, so Darwin is upright once the "
     "boost ends (with FpEyeSource=button the eye stays low through the boost); pressing the all-fours key "
     "during the boost keeps your choice. 0 = all fours stays on after the boost. Default 1.",
     G_VrFpBoostClr, A_VrFpBoostClr},
    {L"VR", L"FpPostBoostRun", "  First person: keep the run after a boost", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = after a Left Shift boost Darwin keeps the game's own all-fours run while you hold full speed, then stands (the "
     "run is as fast as the upright walk: no speed gain; only the held boost is faster); 0 = he stands up right after the "
     "boost. Default 0.", G_VrFpPost, A_VrFpPost},
    {L"VR", L"FpStanceMethod", "  First person: stance method", K_CHOICE, W_LIVE, 0, 0, 0,
     "darwin = per-frame writes on Darwin's walking function plus the game's own stand-up request (Darwin only); tunables = "
     "the game's global walk tunables (every character that walks like Darwin), put back when first person ends. Default "
     "darwin.", G_VrFpMethod, A_VrFpMethod, NULL, NULL, Ch_VrFpMethod, Nm_VrFpMethod, Ini_VrFpMethod},
    {L"VR", L"FpEyeSource", "  First person: eye height follows", K_CHOICE, W_LIVE, 0, 0, 0,
     "button = the eye goes low only with the all-fours key (a boost or a drawn weapon does not move it); body = the eye "
     "follows Darwin's pose (the boost lowers it); fixed = always the upright height. Default button.",
     G_VrFpSrc, A_VrFpSrc, NULL, NULL, Ch_VrFpSrc, Nm_VrFpSrc, Ini_VrFpSrc},
    {L"VR", L"FpEyeHeight", "  First person: upright eye height (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.10f, 0.30f,
     "Eye height above Darwin's feet while upright (0.10 .. 0.30 world units; 0.20 = about 43 cm at WorldScale 0.46). "
     "Default 0.20.", G_VrFpEyeH, A_VrFpEyeH},
    {L"VR", L"FpFoursEyeHeight", "  First person: all-fours eye height (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.03f, 0.15f,
     "Eye height above Darwin's feet on all fours (0.03 .. 0.15). Default 0.065.", G_VrFpFoursH, A_VrFpFoursH},
    {L"VR", L"FpEyeForward", "  First person: upright eye forward (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, -0.05f, 0.10f,
     "Eye offset ahead of Darwin's feet along his body yaw while upright (-0.05 .. 0.10). Default 0.03.", G_VrFpEyeF,
     A_VrFpEyeF},
    {L"VR", L"FpFoursEyeForward", "  First person: all-fours eye forward (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.0f, 0.20f,
     "Eye offset ahead on all fours (0 .. 0.20; smaller swings the eye less when you turn). Default 0.10.", G_VrFpFoursF,
     A_VrFpFoursF},
    {L"VR", L"FpStanceEaseSec", "  First person: height change time (s)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f,
     1.0f, "Seconds the eye takes between the upright and the all-fours height (0 .. 1; 0 = instant). Default 0.25.",
     G_VrFpEase, A_VrFpEase},
    {L"VR", L"FpEyeSmoothSec", "  First person: step smoothing (s)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 0.3f,
     "Smooths the eye height over steps and bumps (0 .. 0.3; the eye never lags more than 0.05 units, so jumps and falls "
     "are not delayed; 0 = off). Default 0.08.", G_VrFpSmooth, A_VrFpSmooth},
    {L"VR", L"FpLeanMax", "  First person: head lean limit (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.05f, 1.0f,
     "Largest sideways / forward head movement of the eye (0.05 .. 1.0 world units; a bound against tracking glitches, "
     "walls limit it too). Default 0.30.", G_VrFpLean, A_VrFpLean},
    {L"VR", L"FpLeanMaxUp", "  First person: head rise limit (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.05f, 0.5f,
     "Largest upward head movement of the eye (0.05 .. 0.5; downward the eye stays above Darwin's feet). Default 0.15.",
     G_VrFpLeanUp, A_VrFpLeanUp},
    {L"VR", L"FpBlinkMs", "  First person: blink on view cuts (ms)", K_UINT, W_LIVE, OF_ON_RELEASE, 0, 500,
     "Both eyes go black this long when the view cuts (first person <-> head-on-boom, Mooch, a teleport or respawn turn, "
     "a jump of the eye) (0 .. 500; 0 = hard cuts). Default 150.", G_VrFpBlink, A_VrFpBlink},
    {L"VR", L"FpBlinkJump", "  First person: blink on an eye jump (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.1f, 2.0f,
     "An eye jump longer than this between two frames blinks (0.1 .. 2). Default 0.3.", G_VrFpJump, A_VrFpJump},
    {L"VR", L"FpMoveDir", "  First person: walk direction", K_CHOICE, W_LIVE, 0, 0, 0,
     "head = Darwin walks where you look; body = along his body yaw (the mouse), the head looks around freely (a test "
     "option: its effect depends on the game's camera update). Default head.",
     G_VrFpDir, A_VrFpDir, NULL, NULL, Ch_VrFpDir, Nm_VrFpDir, Ini_VrFpDir},
    {L"VR", L"FpTurnGain", "  First person: mouse turn gain", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.25f, 4.0f,
     "Mouse X turn of Darwin's body yaw as a factor of his own mouse turn (0.25 .. 4). Default 1.", G_VrFpTurn, A_VrFpTurn},
    {L"VR", L"FpRigShrink", "  First person: game camera distance", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f, 1.0f,
     "The game camera's distance factor while first person owns the view, so its zone, aim and scanner rays start near "
     "Darwin's head (0 = off, 0.02 .. 1). Default 0.05.", G_VrFpShrink, A_VrFpShrink},
    {L"VR", L"FpHide", "  First person: hide", K_CHOICE, W_LIVE, 0, 0, 0,
     "all = Darwin, his drawn gadget items (helmet, jetpack, weapon) and Mooch when he is within the distance below of the "
     "eye; body = Darwin only; none = nothing hidden. Default all.",
     G_VrFpHide, A_VrFpHide, NULL, NULL, Ch_VrFpHide, Nm_VrFpHide, Ini_VrFpHide},
    {L"VR", L"FpMoochHideDist", "  First person: hide Mooch within (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE | OF_ZERO_OFF, 0.0f,
     0.3f, "Mooch is hidden while he is this close to the eye (0 .. 0.3; 0 = never). Default 0.06.", G_VrFpMHide, A_VrFpMHide},
    {L"VR", L"FpStanceFlatTest", "  First person: stance flat test", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the stance rules (upright, all-fours key, boost run) run without a headset, also with VR off ([VR] Enabled=0), "
     "for a test on the desktop; the view stays the game's. Default 0.", G_VrFpFlat, A_VrFpFlat},
    {L"VR", L"FpBody", "  First person: my body", K_CHOICE, W_LIVE, 0, 0, 0,
     "What you see of Darwin in first person: off = hidden (as the hide row says); hands = only his two hands, swinging with "
     "his animation; headless = his body, arms and legs without the head (the eye sits at his face front, see the row "
     "below). On all fours the whole body is hidden in headless. With a body shown and the hide row at all, the weapon in "
     "his hand stays drawn, the helmet is hidden and the jetpack follows its row; with the hide row at body every gadget "
     "(helmet included) stays drawn. His shadow keeps its head. Default off.",
     G_VrBody, A_VrBody, NULL, NULL, Ch_VrBody, Nm_VrBody, Ini_VrBody},
    {L"VR", L"FpBodyEyeForward", "  First person: eye forward with a headless body (units)", K_FLOAT, W_LIVE, OF_ON_RELEASE,
     -0.05f, 0.10f,
     "Eye offset ahead of Darwin's feet while upright with FpBody=headless (-0.05 .. 0.10; his eyes sit 0.053 .. 0.07 ahead, "
     "so the neck and the chest stay below and behind the eye). Default 0.065.", G_VrBodyEyeF, A_VrBodyEyeF},
    {L"VR", L"FpShadow", "  First person: Darwin's shadow", K_CHOICE, W_LIVE, 0, 0, 0,
     "stock = the game's shadow, also while his body is hidden (a shadow without a body); auto = no shadow of Darwin and his "
     "hidden gadgets while his body is hidden for the whole frame (FpBody=off, or all fours with headless) in stereo. A "
     "visible body keeps its full shadow either way. Default stock.",
     G_VrShadow, A_VrShadow, NULL, NULL, Ch_VrShadow, Nm_VrShadow, Ini_VrShadow},
    {L"VR", L"FpBodyJetpack", "  First person: show the jetpack with the body", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the jetpack on Darwin's back stays drawn while his body is shown with the hide row at all (it sits behind and below "
     "the eye); with the hide row at body it is drawn either way. Default 0.",
     G_VrBodyJet, A_VrBodyJet},
    {L"VR", L"FpBodyFlatTest", "  First person: body flat test", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while VR is not running ([VR] Enabled=1), the body row's mask and head collapse and the two debug rows below act on "
     "the desktop third-person view, so they can be checked without the headset (the collapse needs [Overlay] Enabled=1 and "
     "game play; the helmet floats at the head's place). Default 0.", G_VrBodyFlat, A_VrBodyFlat},
    {L"VR", L"FpBodyDebugMask", "  First person: body debug mesh mask", K_UINT, W_LIVE, 0, 0, 63,
     "Darwin's mesh pieces hidden in addition (bit 1 = body with head, 2 = head-region piece, 4 / 8 = hand pieces, 16 = piece "
     "above the eyes, 32 = torso piece; 0 .. 63), for the flat test. Default 0.", G_VrBodyDbgMask, A_VrBodyDbgMask},
    {L"VR", L"FpBodyDebugBone", "  First person: body debug bone (255 = off)", K_UINT, W_LIVE, 0, 0, 255,
     "This bone (0 .. 34) collapsed onto its own origin, to see which part of the mesh it moves (flat test); 255 = off. "
     "Default 255.", G_VrBodyDbgBone, A_VrBodyDbgBone},
    {L"VR", L"Panels", "  HUD panel in the headset", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the game's HUD and menus (health, gadgets, pause and options menus, help text, loading screens) are drawn into "
     "their own picture and shown in the headset as a flat panel; the desktop shows the same HUD as before. The screen "
     "fades and the brightness setting then reach the 3D view too. 0 = the HUD stays on the desktop only. Default 1.",
     G_VrPanels, A_VrPanels},
    {L"VR", L"HudLock", "  HUD panel: lock", K_CHOICE, W_LIVE, 0, 0, 0,
     "head = the HUD panel stays in front of your eyes as you look around; world = it is placed in the room in front of "
     "you (when it first shows, after it was hidden for a second, after a recentre) and you turn your head to look at it. "
     "Default head.", G_VrHudLock, A_VrHudLock, NULL, NULL, Ch_VrHudLock, Nm_VrHudLock, Ini_VrHudLock},
    {L"VR", L"HudDistance", "  HUD panel: distance (m)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.3f, 5.0f,
     "How far the HUD panel is from your eyes, in metres (0.3 .. 5). Default 2.0.", G_VrHudDist, A_VrHudDist},
    {L"VR", L"HudWidth", "  HUD panel: width (m)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.2f, 5.0f,
     "The HUD panel's width in metres (0.2 .. 5); its height follows the game picture's shape. Default 1.6.", G_VrHudWidth,
     A_VrHudWidth},
    {L"VR", L"HudDown", "  HUD panel: below eye height (m)", K_FLOAT, W_LIVE, OF_ON_RELEASE, -1.0f, 1.0f,
     "How far the HUD panel's centre sits below your eye height, in metres (-1 .. 1; negative = above). Default 0.1.",
     G_VrHudDown, A_VrHudDown},
    {L"VR", L"ProjHoldMs", "  HUD panel: world hold without new frames (ms)", K_UINT, W_LIVE, OF_ON_RELEASE, 0, 2000,
     "While the HUD panel shows and the game draws no world (loading screens), the last world picture stays this long, "
     "then the panel stands over black (0 .. 2000 ms). Default 250.", G_VrProjHold, A_VrProjHold},
    {L"VR", L"Hud2dAlphaFix", "  HUD panel: exact transparency", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = while the HUD draws into its panel picture, the transparency of each element is recorded exactly (so "
     "translucent parts look as on the desktop). 0 = the game's own blending only (for comparison). Default 1.",
     G_VrHudAlpha, A_VrHudAlpha},
    {L"VR", L"FadeInEyes", "  HUD panel: screen fades in the 3D view", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the game's screen fades (death, level change) darken the 3D view in the headset together with the HUD panel. "
     "Default 1.", G_VrFadeEyes, A_VrFadeEyes},
    {L"VR", L"BrightnessInEyes", "  HUD panel: brightness setting in the 3D view", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the brightness setting of the game's options also applies to the 3D view in the headset. Default 1.",
     G_VrBrightEyes, A_VrBrightEyes},
    {L"VR", L"HudMarkersInEyes", "  HUD panel: markers in the 3D view", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the HUD elements the game places on a point in the world (target reticle, scanner box, object labels) are drawn "
     "into each eye at that point, so they line up with the world and with your aim; the rest of the HUD stays on the "
     "panel. 0 = everything on the panel. Default 1.", G_VrHudMarkers, A_VrHudMarkers},
    {L"VR", L"HudMarkerScale", "  HUD panel: marker size in the 3D view", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.25f, 4.0f,
     "Size of the markers drawn into the 3D view (0.25 .. 4): 1 = the size they have on the HUD panel; the "
     "scanner box's corners follow the scanned object. Default 1.",
     G_VrHudMkScale, A_VrHudMkScale},
    {L"VR", L"PanelFlatTest", "  HUD panel: flat test", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the HUD panel's picture and its desktop composite run without a headset (the desktop should look the same; the "
     "MCP vr.capture part=hud shows the panel picture). Default 0.", G_VrPanelFlat, A_VrPanelFlat},
    {L"VR", L"NoiseInVR", "  Noise overlay in stereo", K_CHOICE, W_LIVE, 0, 0, 0,
     "The screen noise overlay while stereo is on: same in both eyes (the engine's random state is put back for the right "
     "eye), off (the noise flag is cleared for the eye loop; the engine's random state is the same in both eyes), or engine "
     "(the engine's own noise, different in each eye). Default same in both eyes.",
     G_VrNoise, A_VrNoise, NULL, NULL, Ch_VrNoise, Nm_VrNoise, Ini_VrNoise},
    {L"VR", L"GlowEyeFix", "  Glow in both eyes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the glow count that the left eye can use up is put back for the right eye, so both eyes render their own glow. "
     "With either value the right eye composites only a glow it renders itself. Default 1.", G_VrGlow, A_VrGlow},
    {L"VR", L"PolyEyeFix", "  Sign text in both eyes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the polygon list that the left eye draws and empties (scrolling sign text, other world quads) is put back for "
     "the right eye, so both eyes draw it. Default 1.", G_VrPoly, A_VrPoly},
    {L"VR", L"RefractEyeFix", "  Refraction in both eyes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the refraction list that the left eye uses up is put back for the right eye (the engine runs its refraction "
     "pass only with some display settings). Default 1.", G_VrRefr, A_VrRefr},
    {L"VR", L"FlaresInVR", "  Lens flares in stereo", K_CHOICE, W_LIVE, 0, 0, 0,
     "Lens flares while stereo is on: in each eye (each eye draws the glow at its own view of the light; the engine's "
     "visibility, fade and size stay as they are), off (no lens flares while stereo is on), or engine (the engine's flares "
     "at the same screen spot in both eyes, the reference for a comparison). Default in each eye.",
     G_VrFlares, A_VrFlares, NULL, NULL, Ch_VrFlares, Nm_VrFlares, Ini_VrFlares},
    {L"VR", L"FlareAlphaVR", "  Lens flare strength (eye mode)", K_FLOAT, W_LIVE, OF_ON_RELEASE, 0.0f, 1.0f,
     "Strength of the lens flares with lens flares in each eye (eye mode only: off and engine ignore it) (0 .. 1). "
     "Default 1.", G_VrFlareAlpha, A_VrFlareAlpha},
    {L"VR", L"ProjEyeFix", "  Projected decals in both eyes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = the projector / decal list that the left eye uses up is put back for the right eye (the engine draws that list "
     "only when the game window asks for it). Default 1.", G_VrProj, A_VrProj},
    {L"VR", L"FadeEyeFix", "  Same clear in both eyes", K_BOOL, W_LIVE, 0, 0, 1,
     "1 = when the game clears no colour (its fade-previous-frame mode or no clear at all), the left eye is cleared with "
     "the colour the right eye gets, so neither eye shows an old picture. Default 1.", G_VrFade, A_VrFade},
};
static const int kOptN = (int)(sizeof(kOpts) / sizeof(kOpts[0]));
// 174 rows (92 of them [VR]); every per-row array is sized by kOptMax

enum { kOptMax = 224 };
static_assert(sizeof(kOpts) / sizeof(kOpts[0]) <= kOptMax, "g_val/g_err/... hold kOptMax rows: raise kOptMax");

static double g_val[kOptMax];         // staged value
static double g_startVal[kOptMax];    // value at launch (for restart-only options)
static const char* g_err[kOptMax];    // last applier error
static char g_text[kOptMax][MAX_PATH];// K_TEXT staged (UTF-8)
static bool g_textDirty[kOptMax];
static float g_col[kOptMax][4];       // K_COLOR staged (v9.2)
static bool g_inited = false;
static char g_saveMsg[160] = "";

static bool FindDefault(const OptDesc& o, double* v);

void GPSettingsInit() {
    if (g_inited) return;
    g_inited = true;
    for (int i = 0; i < kOptN; i++) { // v9.3b: kDefaults key rows must match GPHotkeyDefault (Default button, ini loader)
        double dv;
        if (kOpts[i].kind == K_HOTKEY && FindDefault(kOpts[i], &dv) && (int)dv != GPHotkeyDefault((int)kOpts[i].lo))
            GPLog("settings: kDefaults %S.%S = 0x%X differs from GPHotkeyDefault 0x%X", kOpts[i].sect, kOpts[i].key, (int)dv,
                  GPHotkeyDefault((int)kOpts[i].lo));
    }
    for (int i = 0; i < kOptN && i < kOptMax; i++) {
        g_val[i] = kOpts[i].get ? kOpts[i].get() : 0.0;
        g_startVal[i] = g_val[i];
        g_err[i] = NULL;
        if (kOpts[i].kind == K_TEXT) {
            const wchar_t* w = ProxyDumpPath(); // the only text option so far
            WideCharToMultiByte(CP_UTF8, 0, w ? w : L"", -1, g_text[i], MAX_PATH, NULL, NULL);
        }
        if (kOpts[i].kind == K_COLOR && kOpts[i].getCol) kOpts[i].getCol(g_col[i]);
    }
}

static const char* WhenBadge(int w) {
    switch (w) {
    case W_LIVE: return "[LIVE]"; case W_RESET: return "[NEXT DISPLAY RESET]"; case W_NEWGAME: return "[NEXT NEW GAME]";
    case W_MENU: return "[MAIN MENU]"; default: return "[RESTART]";
    }
}

static void FormatFloat(double v, wchar_t* out, size_t cap) {
    swprintf_s(out, cap, L"%.3f", v);
    size_t n = wcslen(out); // trim trailing zeros, keep one decimal ("1.0", "0.92")
    while (n > 3 && out[n - 1] == L'0' && out[n - 2] != L'.') out[--n] = 0;
}

static void FormatValue(int i, wchar_t* out, size_t cap) {
    const OptDesc& o = kOpts[i];
    const double v = g_val[i];
    switch (o.kind) {
    case K_BOOL: swprintf_s(out, cap, L"%d", v != 0 ? 1 : 0); break;
    case K_UINT: swprintf_s(out, cap, L"%u", (unsigned)v); break;
    case K_HOTKEY: GPHotkeyIniName((int)v, out, cap); break; // "Ctrl+Insert", "Home", "None"
    case K_HEX: swprintf_s(out, cap, L"0x%08X", (unsigned)v); break;
    case K_MAP: if (v == 0) out[0] = 0; else swprintf_s(out, cap, L"0x%08X", (unsigned)v); break;
    case K_FLOAT: {
        if (v == 0) { swprintf_s(out, cap, L"0"); break; }
        FormatFloat(v, out, cap);
        break;
    }
    case K_COLOR: { // "R,G,B,A" (v9.2, [Overlay] HighlightColor)
        wchar_t p[4][24];
        for (int k = 0; k < 4; k++) FormatFloat(g_col[i][k], p[k], 24);
        swprintf_s(out, cap, L"%ls,%ls,%ls,%ls", p[0], p[1], p[2], p[3]);
        break;
    }
    case K_TEXT: MultiByteToWideChar(CP_UTF8, 0, g_text[i], -1, out, (int)cap); break;
    case K_CHOICE: if (o.choiceIni) o.choiceIni((int)v, out, cap); else out[0] = 0; break; // v9.3c: the name
    default: out[0] = 0;
    }
}

static void SaveAll() {
    const wchar_t* ini = ProxyIniPath();
    if (!ini || !ini[0]) { strcpy_s(g_saveMsg, sizeof(g_saveMsg), "no ini path"); return; }
    int ok = 0, fail = 0;
    DWORD lastErr = 0;
    for (int i = 0; i < kOptN; i++) {
        const OptDesc& o = kOpts[i];
        if (o.kind == K_RO_HEX) continue;
        if (o.kind == K_TEXT && !g_textDirty[i]) continue; // keep an empty DumpPath empty unless edited
        wchar_t v[MAX_PATH];
        FormatValue(i, v, MAX_PATH);
        if (WritePrivateProfileStringW(o.sect, o.key, v, ini)) ok++;
        else { fail++; lastErr = GetLastError(); }
    }
    WritePrivateProfileStringW(NULL, NULL, NULL, ini); // flush the profile cache
    if (fail) _snprintf_s(g_saveMsg, sizeof(g_saveMsg), _TRUNCATE, "saved %d keys, %d FAILED (error %u)", ok, fail, lastErr);
    else _snprintf_s(g_saveMsg, sizeof(g_saveMsg), _TRUNCATE, "saved %d keys to gforce_fix.ini", ok);
    GPLogNow("settings: %s", g_saveMsg);
}

enum { DW_APPLY = 1, DW_LOG = 2 };

static void ApplyIfLive(int i, int how) {
    const OptDesc& o = kOpts[i];
    if (o.kind == K_COLOR) {
        if (!o.applyCol) return;
        if (how & DW_APPLY) g_err[i] = o.applyCol(g_col[i]);
        if (how & DW_LOG)
            GPLog("settings: %S.%S = %.3f,%.3f,%.3f,%.3f %s", o.sect, o.key, g_col[i][0], g_col[i][1], g_col[i][2], g_col[i][3],
                  g_err[i] ? g_err[i] : "applied");
        return;
    }
    if (!o.apply) return;
    if (how & DW_APPLY) g_err[i] = o.apply(g_val[i]);
    if (!(how & DW_LOG)) return; // continuous slider drag: log once on release
    GPRpcOnSetting(o.sect, o.key, g_val[i], g_err[i]); // v9.4: MCP "settings" event (source ui / mcp)
    if (o.kind == K_HOTKEY) {    // v9.2: log the key name, not the code
        char nm[48];
        GPHotkeyName((int)g_val[i], nm, sizeof(nm));
        if (g_err[i]) GPLogNow("settings: %S.%S = %s refused: %s", o.sect, o.key, nm, g_err[i]);
        else GPLog("settings: %S.%S = %s applied", o.sect, o.key, nm);
        return;
    }
    if (o.kind == K_CHOICE && o.choiceName) { // v9.3c: log the name
        char nm[64];
        o.choiceName((int)g_val[i], nm, sizeof(nm));
        if (g_err[i]) GPLogNow("settings: %S.%S = %s refused: %s", o.sect, o.key, nm, g_err[i]);
        else GPLog("settings: %S.%S = %s applied", o.sect, o.key, nm);
        return;
    }
    if (o.kind == K_HEX) { // v9.2 review: a mask, logged in hex (the generic %g path printed 2.14627e+07)
        if (g_err[i]) GPLogNow("settings: %S.%S = 0x%08X refused: %s", o.sect, o.key, (unsigned)g_val[i], g_err[i]);
        else GPLog("settings: %S.%S = 0x%08X applied (%s)", o.sect, o.key, (unsigned)g_val[i], WhenBadge(o.when));
        return;
    }
    if (g_err[i]) GPLogNow("settings: %S.%S = %g refused: %s", o.sect, o.key, g_val[i], g_err[i]);
    else GPLog("settings: %S.%S = %g applied (%s)", o.sect, o.key, g_val[i], WhenBadge(o.when));
}

static int DrawWidget(int i) { // returns DW_APPLY / DW_LOG flags
    const OptDesc& o = kOpts[i];
    char id[64];
    _snprintf_s(id, sizeof(id), _TRUNCATE, "##opt%d", i);
    const float w = 220 * GPOverlayScaleNow();
    switch (o.kind) {
    case K_BOOL: {
        bool b = g_val[i] != 0;
        if (ImGui::Checkbox(id, &b)) { g_val[i] = b ? 1 : 0; return DW_APPLY | DW_LOG; }
        return 0;
    }
    case K_UINT: {
        int v = (int)g_val[i];
        ImGui::SetNextItemWidth(w);
        const char* zero = o.get == G_VrMirrorFps ? "0 (every frame)" : o.get == G_MslBounces ? "0 (first deflect)" : o.get != G_VrLog ? "0 (auto/stock)" : "%d";
        bool ch = ImGui::SliderInt(id, &v, (int)o.lo, (int)o.hi, v == 0 && o.lo == 0 ? zero : "%d");
        if (ch) {
            if (o.get == G_Fps && v > 0 && v < 30) v = 30; // FPSLimit: 0 or 30..360
            if (o.get == G_Hitch && v > 0 && v < 3) v = 3; // HitchPeriods: 0 or 3..60
            g_val[i] = v;
        }
        const bool rel = ImGui::IsItemDeactivatedAfterEdit();
        if (o.flags & OF_ON_RELEASE) return rel ? DW_APPLY | DW_LOG : 0;
        return (ch ? DW_APPLY : 0) | (rel ? DW_LOG : 0);
    }
    case K_FLOAT: {
        float v = (float)g_val[i];
        ImGui::SetNextItemWidth(w);
        bool ch = ImGui::SliderFloat(id, &v, o.lo, o.hi, (v == 0.0f && o.lo == 0.0f) ? ((o.flags & OF_ZERO_OFF) ? "0 (off)" : "0 (auto)") : "%.3f");
        if (ch) {
            if (o.get == G_Scale && v > 0.0f && v < 0.5f) v = v < 0.25f ? 0.0f : 0.5f;
            g_val[i] = v;
        }
        const bool rel = ImGui::IsItemDeactivatedAfterEdit();
        if (o.flags & OF_ON_RELEASE) return rel ? DW_APPLY | DW_LOG : 0;
        return (ch ? DW_APPLY : 0) | (rel ? DW_LOG : 0);
    }
    case K_MAP: {
        const DWORD cur = (DWORD)g_val[i];
        char preview[96];
        if (!cur) strcpy_s(preview, sizeof(preview), "(stock) m_00 BIO Training");
        else _snprintf_s(preview, sizeof(preview), _TRUNCATE, "0x%08X %s", cur, MapName(cur));
        ImGui::SetNextItemWidth(w * 1.5f);
        bool ch = false;
        if (ImGui::BeginCombo(id, preview)) {
            if (ImGui::Selectable("(stock) m_00 BIO Training", cur == 0)) { g_val[i] = 0; ch = true; }
            for (int k = 0; k < ProxyMapCount(); k++) {
                char l[96];
                _snprintf_s(l, sizeof(l), _TRUNCATE, "0x%08X %s", ProxyMapHash(k), ProxyMapLabel(k));
                if (ImGui::Selectable(l, cur == ProxyMapHash(k))) { g_val[i] = ProxyMapHash(k); ch = true; }
            }
            ImGui::EndCombo();
        }
        return ch ? DW_APPLY | DW_LOG : 0;
    }
    case K_HOTKEY: { // v9.2: key name + Rebind (press-a-key capture in the WndProc) / Default / Clear; IDs are "###"
        const int which = (int)o.lo;
        int code = 0;
        const int st = GPHotkeyCapturePoll(which, &code);
        if (st == GPCAP_DONE) { g_val[i] = code; return DW_APPLY | DW_LOG; } // the applier refuses conflicts
        if (st == GPCAP_WAIT) {
            char held[32];
            const int mods = GPHotkeyModsNow();
            _snprintf_s(held, sizeof(held), _TRUNCATE, "%s%s%s", (mods & GPHK_CTRL) ? "Ctrl+" : "", (mods & GPHK_SHIFT) ? "Shift+" : "",
                        (mods & GPHK_ALT) ? "Alt+" : "");
            ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.3f, 1.0f), "Press a key%s%s ... (Esc cancels)", held[0] ? ": " : "", held);
            ImGui::SameLine();
            if (ImGui::Button("Cancel###hkcancel")) GPHotkeyCaptureCancel();
            return 0;
        }
        char nm[64];
        GPHotkeyName((int)g_val[i], nm, sizeof(nm));
        ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s", nm);
        const float tw = ImGui::CalcTextSize(nm).x, col = 130.0f * GPOverlayScaleNow();
        ImGui::SameLine(0.0f, (tw < col ? col - tw : 0.0f) + ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button("Rebind###hkrb")) { GPHotkeyCaptureStart(which); g_err[i] = NULL; }
        ImGui::SameLine();
        if (ImGui::Button("Default###hkdef")) { g_val[i] = GPHotkeyDefault(which); return DW_APPLY | DW_LOG; }
        if (which != GPHK_TOGGLE) {
            ImGui::SameLine();
            if (ImGui::Button("Clear###hkclr")) { g_val[i] = 0; return DW_APPLY | DW_LOG; }
        }
        return 0;
    }
    case K_TEXT: {
        ImGui::SetNextItemWidth(w * 2.0f);
        if (ImGui::InputText(id, g_text[i], MAX_PATH)) g_textDirty[i] = true;
        return 0;
    }
    case K_RO_HEX:
        ImGui::Text("0x%08X", (unsigned)g_val[i]);
        return 0;
    case K_HEX: { // v9.2: hex DWORD, applied when the field is left or Enter is pressed
        ImU32 v = (ImU32)g_val[i];
        ImGui::SetNextItemWidth(w * 0.6f);
        if (ImGui::InputScalar(id, ImGuiDataType_U32, &v, NULL, NULL, "%08X", ImGuiInputTextFlags_CharsHexadecimal)) g_val[i] = v;
        return ImGui::IsItemDeactivatedAfterEdit() ? DW_APPLY | DW_LOG : 0;
    }
    case K_CHOICE: { // v9.3c: combo of named values; item IDs are the values
        if (!o.choices || !o.choiceName) return 0;
        char cur[64];
        o.choiceName((int)g_val[i], cur, sizeof(cur));
        ImGui::SetNextItemWidth(w * 1.2f);
        bool ch = false;
        if (ImGui::BeginCombo(id, cur)) {
            // fix step (review): one snapshot per opened popup (one popup at a time), so a growing choice list (the
            // picker's Class: entries) never moves the rows under the mouse
            static int vals[48];
            static int n = 0;
            static int owner = -1;
            if (ImGui::IsWindowAppearing() || owner != i) { n = o.choices(vals, 48); owner = i; }
            for (int k = 0; k < n; k++) {
                char nm[64], lbl[96];
                o.choiceName(vals[k], nm, sizeof(nm));
                _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s###ch%d", nm, vals[k]);
                if (ImGui::Selectable(lbl, (int)g_val[i] == vals[k])) { g_val[i] = vals[k]; ch = true; }
            }
            ImGui::EndCombo();
        }
        return ch ? DW_APPLY | DW_LOG : 0;
    }
    case K_COLOR: { // v9.2: RGBA 0..1, live while editing (label is the constant "##optN")
        ImGui::SetNextItemWidth(w * 1.5f);
        const bool ch = ImGui::ColorEdit4(id, g_col[i], ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar);
        const bool rel = ImGui::IsItemDeactivatedAfterEdit();
        return (ch ? DW_APPLY : 0) | (rel ? DW_LOG : 0);
    }
    }
    return 0;
}

static int g_syncActive = -1; // OF_SYNC row currently being edited (its staged value is not re-read)

// ---- "Reset to defaults" (user request 2026-11-09) ----
// Defaults = what the loaders use when a key is MISSING from gforce_fix.ini, i.e. stock game behaviour plus the
// utility's own defaults: d3d9proxy.cpp ReadConfig (g_cfg initializer), gpig_core.cpp (g_gp initializer + [Overlay]
// reader), GPHotkeyDefault. Keep this table in step with them when an option is added.
struct OptDefault { const wchar_t* sect; const wchar_t* key; double v; };
static const OptDefault kDefaults[] = {
    {L"Display", L"RefreshRate", 0},   {L"Display", L"VSync", 1},          {L"Display", L"FOVScale", 1.0},
    {L"Display", L"HUDScale", 1.0},    {L"Display", L"MenuScale", 1.0},    {L"Display", L"FPSLimit", 0},
    {L"Display", L"FixTiming", 1},     {L"Display", L"HitchPeriods", 0},   {L"Display", L"CamDistScale", 1.0},
    // v9.3b 120 fps physics fixes: kDefFix* (proxy_shared.h) = ReadPhysConfig fallbacks = the g_cfg initializer (all 0)
    {L"Display", L"FixRopes", kDefFixRopes},       {L"Display", L"FixKnockback", kDefFixKnockback},
    {L"Display", L"FixRotator", kDefFixRotator},   {L"Display", L"FixCloth", kDefFixCloth},
    {L"Display", L"FixPhysDamping", kDefFixPhysDamping}, {L"Display", L"FixCamEase", kDefFixCamEase},
    {L"Levels", L"Log", 1},            {L"Levels", L"NewGameMap", 0},      {L"Levels", L"NewGameEntrance", 1},
    // v9.4: kDefLevelSelect* (proxy_shared.h) = InitPathsAndConfig fallbacks = the g_cfg initializer (all 0)
    {L"Levels", L"LevelSelectButton", kDefLevelSelectButton}, {L"Levels", L"LevelSelectInPause", kDefLevelSelectInPause},
    {L"Levels", L"LevelSelectDevLevels", kDefLevelSelectDevLevels},
    {L"Overlay", L"BlockInput", 1},    {L"Overlay", L"Scale", 0},          {L"Overlay", L"Highlight", 1},
    {L"Overlay", L"HighlightGhost", 1}, {L"Overlay", L"HighlightBox", 1},
    {L"Debug", L"Log", 1},             {L"Debug", L"DumpImage", 0},        {L"Debug", L"HudTreeLog", 0},
    {L"Debug", L"CamDistModeMask", (double)kCamDistDefaultMask},
    // v9.3b [Player]: ReadPlayerConfig fallbacks (d3d9proxy.cpp) = the g_cfg initializer; the four keys = GPHotkeyDefault
    {L"Player", L"JumpRingRadius", 1.5}, {L"Player", L"JumpProbeDepth", 5.0}, {L"Player", L"JumpMaxStep", 1.5},
    {L"Player", L"JumpGrace", 1.5},      {L"Player", L"JumpConfirmDanger", 1}, {L"Player", L"NoclipSpeed", 8.0},
    {L"Player", L"NoclipBoost", 4.0},    {L"Player", L"NoclipExit", 1},       {L"Player", L"NoclipBlockExits", 1},
    {L"Player", L"NoclipBlockKillzones", 1},
    {L"Player", L"NoclipKey", 0},        {L"Player", L"NoclipUpKey", 0x20},   {L"Player", L"NoclipDownKey", 0xA2},
    {L"Player", L"NoclipBoostKey", 0xA0},
    // [Player] missiles on foot: MissileKey = GPHotkeyDefault (none), MissileLockAny = the GPHotkeyLoadIni fallback (0)
    {L"Player", L"MissileKey", 0},       {L"Player", L"MissileLockAny", 0},
    // missile tuning: kDefMissile* (gpig_internal.h) = the gpig_missile.cpp ini reader's fallbacks
    {L"Player", L"MissileLockImmune", kDefMissileLockImmune}, {L"Player", L"MissileDeflectBounces", kDefMissileDeflectBounces},
    {L"Player", L"MissileDeflectHoming", kDefMissileDeflectHoming}, {L"Player", L"MissileDeflectLife", kDefMissileDeflectLife},
    {L"Player", L"MissileSounds", kDefMissileSounds},          {L"Player", L"MissileSoundLock", (double)kDefMissileSoundLock},
    {L"Player", L"MissileSoundFire", (double)kDefMissileSoundFire}, {L"Player", L"MissileSoundBoom", (double)kDefMissileSoundBoom},
    {L"Player", L"MissileSoundFlight", (double)kDefMissileSoundFlight},
    // v9.3b [Target]: kDefExperimentalActions (proxy_shared.h) = ReadTargetConfig fallback = the g_cfg initializer (0)
    {L"Target", L"ExperimentalActions", kDefExperimentalActions},
    // v9.3c [Target] picker: kDefPick* (proxy_shared.h) = ReadTargetConfig fallbacks = the g_cfg initializer
    {L"Target", L"PickSource", kDefPickSource},     {L"Target", L"PickFilter", kDefPickFilter},
    {L"Target", L"PickRange", kDefPickRange},       {L"Target", L"PickConeDeg", kDefPickConeDeg},
    {L"Target", L"PickRows", kDefPickRows},         {L"Target", L"PreferScanTarget", kDefPreferScanTarget},
    // v9.3c unified tab: kDefTraceModes = ReadTargetConfig fallback = the g_cfg initializer; kDefPinnedCompact /
    // kDefHoverPreview = GPig_EarlyInit fallbacks = the g_gp initializer (all in proxy_shared.h)
    {L"Target", L"TraceModes", kDefTraceModes},
    {L"Overlay", L"PinnedCompact", kDefPinnedCompact}, {L"Overlay", L"HoverPreview", kDefHoverPreview},
    // ---- v9.5 vision begin ----
    {L"Overlay", L"VisionShape", kDefVisionShape}, // kDefVisionShape = GPig_EarlyInit fallback = the g_gp initializer (proxy_shared.h)
    // ---- v9.5 vision end ----
    // v9.4 [MCP]: kDefMcp* (proxy_shared.h) = ReadMcpConfig fallbacks = the g_cfg initializer (Reset also stops the server)
    {L"MCP", L"Server", kDefMcpServer},           {L"MCP", L"AllowActions", kDefMcpAllowActions},
    {L"MCP", L"RawWrite", kDefMcpRawWrite},       {L"MCP", L"MessageTap", kDefMcpMessageTap},
    {L"MCP", L"BridgeAutoStart", kDefMcpBridgeAutoStart},
    // ---- v9.5 spcore begin ---- [Spawn]: kDefSpawn* (proxy_shared.h) = ReadSpawnConfig fallbacks = the g_cfg initializer
    {L"Spawn", L"Enabled", kDefSpawnEnabled},     {L"Spawn", L"Placement", kDefSpawnPlacement},
    {L"Spawn", L"MaxAlive", kDefSpawnMaxAlive},   {L"Spawn", L"KeepWhenAreaUnloads", kDefSpawnKeepZone},
    // ---- v9.5 spcore end ----
    // [VR]: kDefVr* (gpig_vr.h) = the VrCoreReadIni fallbacks (RenderScale is stored x 100 there, a factor in this row).
    // Resolution's applier only stores: Reset starts no size switch.
    {L"VR", L"Enabled", kDefVrEnabled},           {L"VR", L"Mode", kDefVrMode},
    {L"VR", L"Runtime", kDefVrRuntime},           {L"VR", L"ProbeSecondRuntime", kDefVrProbeSecond},
    {L"VR", L"Resolution", kDefVrResolution},     {L"VR", L"RenderScale", kDefVrRenderScale100 / 100.0},
    {L"VR", L"MirrorWindow", kDefVrMirror},       {L"VR", L"ForceWindowed", kDefVrForceWindowed},
    {L"VR", L"Log", kDefVrLog},
    {L"VR", L"Stereo", kDefVrStereo},             {L"VR", L"MirrorMode", kDefVrMirrorMode},
    {L"VR", L"MirrorFps", kDefVrMirrorFps},
    {L"VR", L"TestFovLeft", kDefVrTestFovSideDeg},  {L"VR", L"TestFovRight", kDefVrTestFovSideDeg},
    {L"VR", L"TestFovUp", kDefVrTestFovUpDownDeg},  {L"VR", L"TestFovDown", kDefVrTestFovUpDownDeg},
    {L"VR", L"TestIpdMm", kDefVrTestIpdMm},       {L"VR", L"CullMarginDeg", kDefVrCullMarginDeg},
    {L"VR", L"NoiseInVR", kDefVrNoise},           {L"VR", L"GlowEyeFix", kDefVrGlowFix},
    {L"VR", L"PolyEyeFix", kDefVrPolyFix},        {L"VR", L"RefractEyeFix", kDefVrRefrFix},
    {L"VR", L"FlaresInVR", kDefVrFlares},         {L"VR", L"FlareAlphaVR", kDefVrFlareAlpha},
    {L"VR", L"ProjEyeFix", kDefVrProjFix},        {L"VR", L"FadeEyeFix", kDefVrFadeFix},
    {L"VR", L"WorldScale", kDefVrWorldScale},     {L"VR", L"FollowRuntimeResolution", kDefVrFollowRes},
    {L"VR", L"AllowAboveRuntimeMax", kDefVrAllowAboveMax}, {L"VR", L"Space", kDefVrSpace},
    {L"VR", L"MoochSteer", kDefVrMoochSteer},     {L"VR", L"MoochView", kDefVrMoochView},
    {L"VR", L"MoochPitchShape", kDefVrMoochShape}, {L"VR", L"MoochPitchDeadzoneDeg", kDefVrMoochPitchDz},
    {L"VR", L"MoochPitchGain", kDefVrMoochPitchGain}, {L"VR", L"MoochMaxClimbDeg", kDefVrMoochMaxClimb},
    {L"VR", L"MoochPitchEngage", kDefVrMoochEngage}, {L"VR", L"MoochPitchYawLimitDeg", kDefVrMoochYawLimit},
    {L"VR", L"MoochYawDeadzoneDeg", kDefVrMoochYawDz}, {L"VR", L"MoochTurnGain", kDefVrMoochTurnGain},
    {L"VR", L"MoochSteerOnlyMoving", kDefVrMoochOnlyMoving}, {L"VR", L"MoochChaseDist", kDefVrMoochChaseDist},
    {L"VR", L"MoochChaseRaiseDeg", kDefVrMoochRaise}, {L"VR", L"MoochChaseYaw", kDefVrMoochChaseYaw},
    {L"VR", L"MoochParallaxMaxDeg", kDefVrMoochParallax}, {L"VR", L"MoochLeanMax", kDefVrMoochLeanMax},
    {L"VR", L"MoochLeanSettleSec", kDefVrMoochSettle},
    // first person: kDefVrFp* (gpig_vr.h); FoursKey = GPHotkeyDefault (none)
    {L"VR", L"FirstPerson", kDefVrFirstPerson},   {L"VR", L"FpUpright", kDefVrFpUpright},
    {L"VR", L"FoursKey", 0},                      {L"VR", L"FpFoursMode", kDefVrFpFoursMode},
    {L"VR", L"FpFoursAutoUpSec", kDefVrFpAutoUp}, {L"VR", L"FpFoursStayStopped", kDefVrFpStayStopped},
    {L"VR", L"FpFoursClearOnBoost", kDefVrFpClearOnBoost}, {L"VR", L"FpPostBoostRun", kDefVrFpPostBoostRun},
    {L"VR", L"FpStanceMethod", kDefVrFpMethod},   {L"VR", L"FpEyeSource", kDefVrFpEyeSource},
    {L"VR", L"FpEyeHeight", kDefVrFpEyeH},        {L"VR", L"FpFoursEyeHeight", kDefVrFpFoursH},
    {L"VR", L"FpEyeForward", kDefVrFpEyeF},       {L"VR", L"FpFoursEyeForward", kDefVrFpFoursF},
    {L"VR", L"FpStanceEaseSec", kDefVrFpEase},    {L"VR", L"FpEyeSmoothSec", kDefVrFpSmooth},
    {L"VR", L"FpLeanMax", kDefVrFpLeanMax},       {L"VR", L"FpLeanMaxUp", kDefVrFpLeanUp},
    {L"VR", L"FpBlinkMs", kDefVrFpBlinkMs},       {L"VR", L"FpBlinkJump", kDefVrFpBlinkJump},
    {L"VR", L"FpMoveDir", kDefVrFpMoveDir},       {L"VR", L"FpTurnGain", kDefVrFpTurnGain},
    {L"VR", L"FpRigShrink", kDefVrFpRigShrink},   {L"VR", L"FpHide", kDefVrFpHide},
    {L"VR", L"FpMoochHideDist", kDefVrFpMoochHide}, {L"VR", L"FpStanceFlatTest", kDefVrFpFlatTest},
    {L"VR", L"FpBody", kDefVrFpBody},             {L"VR", L"FpBodyEyeForward", kDefVrFpBodyEyeF},
    {L"VR", L"FpShadow", kDefVrFpShadow},         {L"VR", L"FpBodyJetpack", kDefVrFpBodyJetpack},
    {L"VR", L"FpBodyFlatTest", kDefVrFpBodyFlat}, {L"VR", L"FpBodyDebugMask", kDefVrFpBodyDbgMask},
    {L"VR", L"FpBodyDebugBone", kDefVrFpBodyDbgBone},
    // panels: kDefVr* (gpig_vr.h)
    {L"VR", L"Panels", kDefVrPanels},             {L"VR", L"HudLock", kDefVrHudLock},
    {L"VR", L"HudDistance", kDefVrHudDist},       {L"VR", L"HudWidth", kDefVrHudWidth},
    {L"VR", L"HudDown", kDefVrHudDown},           {L"VR", L"ProjHoldMs", kDefVrProjHoldMs},
    {L"VR", L"Hud2dAlphaFix", kDefVrHudAlphaFix}, {L"VR", L"FadeInEyes", kDefVrFadeInEyes},
    {L"VR", L"BrightnessInEyes", kDefVrBrightInEyes}, {L"VR", L"PanelFlatTest", kDefVrPanelFlatTest},
    {L"VR", L"HudMarkersInEyes", kDefVrHudMarkersInEyes}, {L"VR", L"HudMarkerScale", kDefVrHudMarkerScale},
};
static const float kDefaultHlColor[4] = {1.0f, 0.45f, 0.1f, 0.6f}; // g_gp initializer (gpig_core.cpp)

static bool FindDefault(const OptDesc& o, double* v) {
    for (size_t k = 0; k < sizeof(kDefaults) / sizeof(kDefaults[0]); k++)
        if (!wcscmp(kDefaults[k].sect, o.sect) && !wcscmp(kDefaults[k].key, o.key)) { *v = kDefaults[k].v; return true; }
    return false;
}

// Applies every default the same way an edit would (live rows through their appliers, the rest staged with the usual
// badge). NOT reset: [Overlay] Enabled (a 0 would hide this menu after the next restart) and the read-only
// FPSLimitAddr. Nothing is written to the ini until Save, so a restart without Save brings the saved values back.
static void ResetToDefaults() {
    int n = 0;
    // hotkeys: clear Pin/Grab first so the defaults cannot collide with the current bindings during the switch
    for (int i = 0; i < kOptN; i++)
        if (kOpts[i].kind == K_HOTKEY && (int)kOpts[i].lo != GPHK_TOGGLE) { g_val[i] = 0; ApplyIfLive(i, DW_APPLY); }
    for (int pass = 0; pass < 2; pass++) { // pass 0: Menu key, pass 1: Pin/Grab
        for (int i = 0; i < kOptN; i++) {
            const OptDesc& o = kOpts[i];
            if (o.kind != K_HOTKEY || (((int)o.lo == GPHK_TOGGLE) != (pass == 0))) continue;
            double dv;
            g_val[i] = FindDefault(o, &dv) ? dv : GPHotkeyDefault((int)o.lo); // v9.3b: [Player] keys have kDefaults rows
            ApplyIfLive(i, DW_APPLY | DW_LOG);
            n++;
        }
    }
    for (int i = 0; i < kOptN; i++) {
        const OptDesc& o = kOpts[i];
        if (o.kind == K_HOTKEY || o.kind == K_RO_HEX) continue;
        if (!wcscmp(o.sect, L"Overlay") && !wcscmp(o.key, L"Enabled")) continue;
        if (o.kind == K_TEXT) { g_text[i][0] = 0; g_textDirty[i] = true; n++; continue; } // DumpPath "" (restart)
        if (o.kind == K_COLOR) {
            for (int k = 0; k < 4; k++) g_col[i][k] = kDefaultHlColor[k];
            ApplyIfLive(i, DW_APPLY | DW_LOG);
            n++;
            continue;
        }
        double v;
        if (!FindDefault(o, &v)) { GPLog("settings: no default known for %S.%S (left as is)", o.sect, o.key); continue; }
        g_val[i] = v;
        ApplyIfLive(i, DW_APPLY | DW_LOG);
        n++;
    }
    _snprintf_s(g_saveMsg, sizeof(g_saveMsg), _TRUNCATE, "reset %d options to defaults (not saved yet)", n);
    GPLogNow("settings: %s", g_saveMsg);
}

static bool g_resetArmed = false;
static DWORD g_resetArmTick = 0;

void DrawSettingsTab() {
    GPSettingsInit();
    // v9.2 review: re-read every OF_SYNC row here, also in collapsed sections, so Save never writes a stale value
    // (MCP settings.set can write CamDistScale while [Display] is collapsed).
    for (int i = 0; i < kOptN && i < kOptMax; i++)
        if ((kOpts[i].flags & OF_SYNC) && kOpts[i].get && g_syncActive != i) g_val[i] = kOpts[i].get();
    if (ImGui::Button("Save to gforce_fix.ini")) SaveAll();
    if (ImGui::IsItemHovered()) {
        char path[MAX_PATH * 3];
        WideCharToMultiByte(CP_UTF8, 0, ProxyIniPath() ? ProxyIniPath() : L"", -1, path, sizeof(path), NULL, NULL);
        ImGui::SetTooltip("%s", path);
    }
    ImGui::SameLine();
    if (ImGui::Button("Revert unsaved restart-only changes")) {
        for (int i = 0; i < kOptN; i++) {
            if (kOpts[i].apply || kOpts[i].applyCol) continue; // live options have nothing pending
            if (kOpts[i].kind != K_TEXT) { g_val[i] = g_startVal[i]; continue; }
            const wchar_t* w = ProxyDumpPath(); // v9.1 review: the text option (DumpPath) is reverted too
            WideCharToMultiByte(CP_UTF8, 0, w ? w : L"", -1, g_text[i], MAX_PATH, NULL, NULL);
            g_textDirty[i] = false;
        }
    }
    ImGui::SameLine();
    { // two-click confirm, same pattern as the Target tab: first click arms ("Really?", red), second within 3 s runs it
        const bool armed = g_resetArmed && (GetTickCount() - g_resetArmTick) < 3000;
        if (!armed) g_resetArmed = false;
        if (armed) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.14f, 0.12f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.20f, 0.16f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.00f, 0.25f, 0.20f, 1.0f));
        }
        const bool pressed = ImGui::Button(armed ? "Really?###rstdef" : "Reset to defaults###rstdef");
        if (armed) ImGui::PopStyleColor(3);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every option back to its built-in default (stock game behaviour: 60 fps limit, FOV/HUD/menu 1.0,\n"
                              "camera distance 1.0, Level Select buttons and dev levels off, default keys Insert / Ctrl+Insert / Home, ...).\n"
                              "Live options change now; the others show when they apply. Overlay 'Enabled' is kept. The MCP server goes\n"
                              "off (a connected assistant is disconnected).\n"
                              "Nothing is written until you press Save: restarting without saving brings back your saved values. Click twice.");
        if (pressed) {
            if (armed) { g_resetArmed = false; ResetToDefaults(); }
            else { g_resetArmed = true; g_resetArmTick = GetTickCount(); }
        }
    }
    if (g_saveMsg[0]) { ImGui::SameLine(); ImGui::TextUnformatted(g_saveMsg); }
    ImGui::TextDisabled("[LIVE] options apply immediately; the others take effect where the badge says. Save makes them permanent.");

    ProxyRuntime rt;
    ProxyGetRuntime(&rt);
    ProxyLevelSelect ls; // v9.4: main / Pause Menu buttons (added at startup) + dev levels (A1 / A2)
    ProxyLevelSelectGet(&ls);
    ImGui::TextDisabled("hooks: FOV %s, HUD %s, timing %s (rate %d budget %d anim %d vmove %d), hitch N %u, limiter %u (%d init sites), "
                        "New Game %s, Level Select buttons main %s / pause %s, dev levels %s, camera distance %s (x%.3f now)",
                        rt.fovHooked ? "on" : "off", rt.hudHooked ? "on" : "off", rt.timingOn ? "ON" : "off", (int)rt.timingRate,
                        (int)rt.timingBudget, (int)rt.timingAnim, (int)rt.timingVert, rt.hitchNow, rt.fpsNow, rt.fpsSites,
                        rt.newGamePatched ? "patched" : "stock", ls.mainBuilt ? "built" : ls.mainPatched ? "added" : "off",
                        ls.pauseBuilt ? "built" : ls.pausePatched ? "added" : "off",
                        ls.devOn ? (ls.labelOn ? "on" : "on (no labels)") : "off", rt.camDist ? "on" : "off", rt.camDistNow);
    { // v9.3b physics R1-R6: off / on (idle) / ACTING, plus the probe count (cave entries last tick: 0 = nothing of that
      // kind on this map right now); idle reason first
        ProxyPhys ph;
        ProxyPhysGet(&ph);
        static const char* const kPh[PHYS_COUNT] = {"ropes", "knockback", "rotator", "cloth", "damping", "cam ease"};
        char line[384];
        int n = _snprintf_s(line, sizeof(line), _TRUNCATE, "physics @120 (%s):",
                            !rt.timingRate ? "idle: FixTiming never installed, no rate hook"
                            : !ph.timingOn ? "idle: FixTiming off"
                            : ph.rate <= 60 ? "idle: 60 fps or less now" : "above 60 fps");
        bool failed = false;
        for (int k = 0; k < PHYS_COUNT && n > 0 && n < (int)sizeof(line); k++) {
            char cnt[24] = "";
            if (ph.installed[k] && ph.calls[k] >= 0) _snprintf_s(cnt, sizeof(cnt), _TRUNCATE, " x%d", ph.calls[k]);
            // v9.3b review fix: key on but not installed (e.g. refused at startup) = FAILED, reason on its row + tooltip
            const bool fail = ph.wanted[k] && !ph.installed[k];
            failed |= fail || (ph.why[k] && ph.why[k][0]);
            const int w = _snprintf_s(line + n, sizeof(line) - n, _TRUNCATE, "%s %s %s%s", k ? "," : "", kPh[k],
                                      ph.acting[k] ? "ACTING" : ph.installed[k] ? "on" : fail ? "FAILED" : "off", cnt);
            if (w < 0) break;
            n += w;
        }
        if (failed) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", line);
        else ImGui::TextDisabled("%s", line);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("120 fps physics fixes (rows under FixTiming). ACTING = changing the game right now; on = installed but\n"
                                   "idle (FixTiming off or 60 fps or less: the game's own code runs). FAILED = the key is 1 but the\n"
                                   "patch is not installed (reason below and on its row). xN = how often the fix's code ran in the last\n"
                                   "frame (ropes, cloth particles, physics bodies, camera updates); x0 = nothing of that kind here right\n"
                                   "now. Knockback and rotator are data changes and are not counted.");
            for (int k = 0; k < PHYS_COUNT; k++)
                if (ph.why[k] && ph.why[k][0])
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s: %s", kPh[k], ph.why[k]);
            ImGui::EndTooltip();
        }
    }

    const wchar_t* lastSect = NULL;
    bool open = false, syncSeen = false;
    for (int i = 0; i < kOptN; i++) {
        const OptDesc& o = kOpts[i];
        if (!lastSect || wcscmp(lastSect, o.sect) != 0) {
            lastSect = o.sect;
            char hdr[32];
            WideCharToMultiByte(CP_UTF8, 0, o.sect, -1, hdr, sizeof(hdr), NULL, NULL);
            open = ImGui::CollapsingHeader(hdr, ImGuiTreeNodeFlags_DefaultOpen);
        }
        if (!open) continue;
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(o.label);
        if (ImGui::IsItemHovered() && o.help) ImGui::SetTooltip("%s", o.help);
        ImGui::SameLine(300 * GPOverlayScaleNow());
        const int how = DrawWidget(i); // OF_SYNC rows were re-read at the top of the tab
        if (o.flags & OF_SYNC) {
            if (ImGui::IsItemActive()) { g_syncActive = i; syncSeen = true; }
            else if (g_syncActive == i) g_syncActive = -1;
        }
        if (how) ApplyIfLive(i, how);
        ImGui::SameLine();
        ImGui::TextColored(o.when == W_LIVE ? ImVec4(0.45f, 1.0f, 0.45f, 1.0f) : ImVec4(0.75f, 0.75f, 0.75f, 1.0f), "%s", WhenBadge(o.when));
        if (!o.apply && o.kind != K_RO_HEX && o.kind != K_TEXT && o.kind != K_COLOR && g_val[i] != g_startVal[i]) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.3f, 1.0f), "(restart pending)");
        }
        if (o.kind == K_TEXT && g_textDirty[i]) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.3f, 1.0f), "(restart pending)"); }
        if (g_err[i]) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", g_err[i]); }
        else if (const char* pw = PhysRowWhy(o)) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", pw); }
        else {
            ImVec4 lc(0.6f, 0.6f, 0.6f, 1.0f);
            if (const char* lw = LevelSelRowWhy(o, &lc)) { ImGui::SameLine(); ImGui::TextColored(lc, "%s", lw); } // v9.4
        }
        ImGui::PopID();
        // v9.4: status lines + "Disconnect client" under the last [MCP] row
        if (!wcscmp(o.sect, L"MCP") && (i + 1 >= kOptN || wcscmp(kOpts[i + 1].sect, L"MCP") != 0)) GPRpcDrawSettingsStatus();
        if (!wcscmp(o.sect, L"VR") && (i + 1 >= kOptN || wcscmp(kOpts[i + 1].sect, L"VR") != 0)) VrCoreDrawSettingsStatus(); // [VR]
    }
    if (!syncSeen) g_syncActive = -1; // the edited row was not drawn (section collapsed): sync it again
}

// ============================================================================================
// v9.4 MCP row access (gpig_rpc.cpp settings.get / settings.set; main thread)
// ============================================================================================
int GPSettingsRowCount() { return kOptN; }
const char* GPSettingsKindName(int kind) { // = OptKind order
    static const char* const k[] = {"bool", "uint", "float", "map", "hotkey", "text", "ro_hex", "hex", "color", "choice"};
    static_assert(sizeof(k) / sizeof(k[0]) == K_CHOICE + 1, "GPSettingsKindName: one name per OptKind");
    return (kind >= 0 && kind < (int)(sizeof(k) / sizeof(k[0]))) ? k[kind] : "?";
}
const char* GPSettingsWhenName(int when) { // = OptWhen order
    static const char* const k[] = {"live", "reset", "newgame", "menu", "restart"};
    static_assert(sizeof(k) / sizeof(k[0]) == W_RESTART + 1, "GPSettingsWhenName: one name per OptWhen");
    return (when >= 0 && when < (int)(sizeof(k) / sizeof(k[0]))) ? k[when] : "?";
}
// The assistant (settings.set) may change only these rows: tuning that the user can see and undo, nothing that weakens a
// safety gate, the audit log or the user's own controls (review 2026-11-10: an allowlist, so a row added later is user-only
// until it is listed here). Everything else answers why it is user-only. v9.4: the v9.3c picker / pinned / hover rows and
// the Level Select rows stay user-only (not listed: fail closed).
static const wchar_t* const kMcpRows[][2] = {
    {L"Display", L"FOVScale"}, {L"Display", L"HUDScale"}, {L"Display", L"MenuScale"}, {L"Display", L"FPSLimit"},
    {L"Display", L"FixTiming"}, {L"Display", L"HitchPeriods"}, {L"Display", L"FixRopes"}, {L"Display", L"FixKnockback"},
    {L"Display", L"FixRotator"}, {L"Display", L"FixCloth"}, {L"Display", L"FixPhysDamping"}, {L"Display", L"FixCamEase"},
    {L"Display", L"CamDistScale"},
    {L"Player", L"JumpRingRadius"}, {L"Player", L"JumpProbeDepth"}, {L"Player", L"JumpMaxStep"}, {L"Player", L"JumpGrace"},
    {L"Player", L"NoclipSpeed"}, {L"Player", L"NoclipBoost"}, {L"Player", L"NoclipExit"},
    // missiles: the deflect guard's limits and the stand-in sound ids (MissileLockImmune is a lock filter like MissileLockAny
    // and MissileSounds decides whether the speech bank's header is grafted: both user-only)
    {L"Player", L"MissileDeflectBounces"}, {L"Player", L"MissileDeflectHoming"}, {L"Player", L"MissileDeflectLife"},
    {L"Player", L"MissileSoundLock"}, {L"Player", L"MissileSoundFire"}, {L"Player", L"MissileSoundBoom"},
    {L"Player", L"MissileSoundFlight"},
    {L"Overlay", L"Scale"}, {L"Overlay", L"Highlight"}, {L"Overlay", L"HighlightGhost"}, {L"Overlay", L"HighlightBox"},
    // [VR] stereo tuning: the test projection, eye distance, culling margin, the glow / polygon list / refraction /
    // projector / fade fixes and the lens flare strength (Stereo itself, MirrorMode, MirrorFps, NoiseInVR and FlaresInVR
    // stay user-only: code patches and the user's own view, each eye / off / the engine's picture of one effect)
    {L"VR", L"TestFovLeft"}, {L"VR", L"TestFovRight"}, {L"VR", L"TestFovUp"}, {L"VR", L"TestFovDown"},
    {L"VR", L"TestIpdMm"}, {L"VR", L"CullMarginDeg"}, {L"VR", L"GlowEyeFix"}, {L"VR", L"PolyEyeFix"},
    {L"VR", L"RefractEyeFix"}, {L"VR", L"ProjEyeFix"}, {L"VR", L"FadeEyeFix"}, {L"VR", L"FlareAlphaVR"},
    {L"VR", L"WorldScale"}, // the head-movement and eye-distance scale (no size switch, no patch)
    // [VR] Mooch steering tuning (data writes of Mooch's flight targets, no patch; MoochSteer and MoochView stay user-only:
    // they decide whether the steering owns Mooch and which eye the user sees). The two shape choices are choice rows the
    // assistant may set by number (McpWhy)
    {L"VR", L"MoochPitchShape"}, {L"VR", L"MoochPitchDeadzoneDeg"}, {L"VR", L"MoochPitchGain"}, {L"VR", L"MoochMaxClimbDeg"},
    {L"VR", L"MoochPitchEngage"}, {L"VR", L"MoochPitchYawLimitDeg"}, {L"VR", L"MoochYawDeadzoneDeg"},
    {L"VR", L"MoochTurnGain"}, {L"VR", L"MoochSteerOnlyMoving"}, {L"VR", L"MoochChaseDist"}, {L"VR", L"MoochChaseRaiseDeg"},
    {L"VR", L"MoochChaseYaw"}, {L"VR", L"MoochParallaxMaxDeg"}, {L"VR", L"MoochLeanMax"}, {L"VR", L"MoochLeanSettleSec"},
    // [VR] first-person tuning (the eye's geometry and comfort, data only; FirstPerson, FpUpright, the choices,
    // FpFoursClearOnBoost, FpPostBoostRun, FpStanceFlatTest and FoursKey stay user-only: they decide who owns the view
    // and Darwin's stance)
    {L"VR", L"FpFoursAutoUpSec"}, {L"VR", L"FpEyeHeight"}, {L"VR", L"FpFoursEyeHeight"}, {L"VR", L"FpEyeForward"},
    {L"VR", L"FpFoursEyeForward"}, {L"VR", L"FpStanceEaseSec"}, {L"VR", L"FpEyeSmoothSec"}, {L"VR", L"FpLeanMax"},
    {L"VR", L"FpLeanMaxUp"}, {L"VR", L"FpBlinkMs"}, {L"VR", L"FpBlinkJump"}, {L"VR", L"FpTurnGain"}, {L"VR", L"FpRigShrink"},
    {L"VR", L"FpMoochHideDist"},
    // [VR] body tuning: the headless eye forward and the two debug rows (they act in the flat test only; FpBody, FpShadow,
    // FpBodyJetpack and FpBodyFlatTest stay user-only: they decide what the user sees of Darwin and arm patch sites)
    {L"VR", L"FpBodyEyeForward"}, {L"VR", L"FpBodyDebugMask"}, {L"VR", L"FpBodyDebugBone"},
    // [VR] HUD panel geometry and the world hold (no patch; Panels, HudLock and the fixes stay user-only)
    {L"VR", L"HudDistance"}, {L"VR", L"HudWidth"}, {L"VR", L"HudDown"}, {L"VR", L"ProjHoldMs"},
    {L"VR", L"HudMarkerScale"},
};
static bool McpListed(const OptDesc& o) {
    for (size_t k = 0; k < sizeof(kMcpRows) / sizeof(kMcpRows[0]); k++)
        if (!_wcsicmp(o.sect, kMcpRows[k][0]) && !_wcsicmp(o.key, kMcpRows[k][1])) return true;
    return false;
}
static const char* McpWhy(const OptDesc& o) { // NULL = the assistant may set it
    if (!_wcsicmp(o.sect, L"VR") && !McpListed(o))
        return "the [VR] rows are user-only: they change the game's device, its back-buffer size, the engine's eye loop or "
               "what the desktop shows, or load a VR runtime";
    if (!_wcsicmp(o.sect, L"MCP")) return "the [MCP] rows are user-only";
    if (!_wcsicmp(o.sect, L"Debug")) return "[Debug] rows are user-only (Log is the audit log)";
    if (!_wcsicmp(o.sect, L"Spawn")) return "the [Spawn] rows are user-only: Enabled is the master switch of the assistant's spawn.* actions"; // v9.5 spmcp
    if (o.when != W_LIVE || !o.apply) return "not a live option (restart / reset only)";
    if (o.kind == K_CHOICE && McpListed(o)) return NULL; // a listed choice row: its applier checks the value
    if (o.kind != K_BOOL && o.kind != K_UINT && o.kind != K_FLOAT && o.kind != K_HEX) return "keys, text, colours and choice lists are user-only";
    if (McpListed(o)) return NULL;
    return "user-only: a safety / logging / control option, or not on the assistant list";
}
bool GPSettingsRowGet(int i, GPSettingRow* out) {
    if (i < 0 || i >= kOptN) return false;
    GPSettingsInit();
    const OptDesc& o = kOpts[i];
    memset(out, 0, sizeof(*out));
    out->sect = o.sect; out->key = o.key; out->label = o.label; out->help = o.help;
    out->kind = o.kind; out->when = o.when; out->lo = o.lo; out->hi = o.hi;
    out->live = o.when == W_LIVE && (o.apply != NULL || o.applyCol != NULL);
    out->value = o.get ? o.get() : g_val[i];
    out->staged = g_val[i];
    out->hasDef = FindDefault(o, &out->def);
    out->err = g_err[i];
    out->mcpWhy = McpWhy(o);
    return true;
}
// One live row, exactly like an edit in this tab (stage + applier + log). Refused: every row off the assistant allowlist
// (McpWhy: [MCP], [Debug], safety gates, keys, text, colours, choices, restart / reset rows) and values outside the row's range.
const char* GPSettingsSetLive(const wchar_t* sect, const wchar_t* key, double v) {
    GPSettingsInit();
    for (int i = 0; i < kOptN; i++) {
        const OptDesc& o = kOpts[i];
        if (_wcsicmp(o.sect, sect) || _wcsicmp(o.key, key)) continue;
        if (const char* why = McpWhy(o)) return why;
        if (o.kind == K_BOOL) v = v != 0 ? 1 : 0;
        else if (o.hi > o.lo && (v < o.lo || v > o.hi) && !(v == 0 && (o.flags & OF_ZERO_OFF))) return "value outside the row's range";
        if (o.kind == K_UINT || o.kind == K_HEX) { if (v < 0 || v > 4294967295.0) return "value outside 0 .. 0xFFFFFFFF"; v = floor(v); }
        g_val[i] = v;
        ApplyIfLive(i, DW_APPLY | DW_LOG);
        return g_err[i];
    }
    return "no such option (see settings.get)";
}
