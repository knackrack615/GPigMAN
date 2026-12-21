// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN d3d9.dll proxy for G-Force (2009, Eurocom EngineX), PC/Steam build.
//
// Problem it fixes: in exclusive fullscreen the game requests the LOWEST refresh rate the
// display offers at the chosen resolution (e.g. 23.976 Hz on 4K TVs/KVMs that list TV modes)
// with vsync on, so it runs at ~24 fps even though its own frame limiter targets 60.
//
// What it does:
//   * forwards every d3d9.dll export to the real system d3d9.dll
//   * hooks IDirect3D9::CreateDevice and IDirect3DDevice9::Reset (vtable slots) and, for
//     fullscreen, sets FullScreen_RefreshRateInHz to the highest (or configured) refresh rate
//     available at the game's resolution. Vsync stays on by default, so the game's own 60 fps
//     limiter paces it. If the driver rejects the change, it retries with the game's original values.
//   * logs everything to gforce_fix.log next to GForce.exe, plus a read-only probe that checks
//     whether this exe matches the build targeted by siva1danil/G-Force-FPS-Unlock.
//   * v2: logs d3dx9_38!D3DXMatrixPerspectiveFovLH projections (log-only since v3/v4).
//   * v4: gameplay-only FOV (hook at 0x46C0EF in XGameWnd::Render, gated on the world camera,
//     main camera handler, non-cutscene mode and game-flow allow-list; HUD/menus/cutscenes stock).
//   * v4: level-load + game-flow logger thread; optional New Game start map override.
//   * v2: frame-limiter support. Logs every `mov dword ptr [.data], 60` candidate; once the right
//     address is pinned in the ini (FPSLimitAddr), writes FPSLimit there and patches its initializer.
//   * v2: optional dump of the decrypted in-memory GForce.exe image (SteamStub removed) for RE.
//   * v9: GPigMAN in-game manipulation/debug overlay (gpig_*.cpp, Dear ImGui 1.93.0), off unless
//     [Overlay] Enabled=1. With it off, v9 behaves exactly like v8.1 (v8 + the scan-readout HUD inset).
//   * v9.1: merges the deployed v8.2/v8.3 120 fps timing fixes ([Display] FixTiming, HitchPeriods) unchanged,
//     adds live appliers for the GPigMAN master settings panel and the F15 enemy state switcher (gpig_enemy*.cpp).
//     With [Overlay] Enabled=0, v9.1 behaves exactly like the installed v8.3.
//   * v9.2: third-person camera distance ([Display] CamDistScale, [Debug] CamDistModeMask): caves at 0x51A23C
//     (collision probe length) and 0x52DC67 (eye radius), installed only when the scale is not 1.0; with the overlay
//     the live value eases toward the target in the GPigMAN Present hook.
//   * v9.3: GPigMAN v1.3 Target tab (gpig_objact.cpp): engine-driven Object actions panel for any locked trigger; no new
//     proxy patches or ini keys.
//   * v9.3b (part 1): GPigMAN v1.4 Jump to + Noclip (gpig_player.cpp): new [Player] ini
//     section; its patches (two trigger vtable slots, the rel32 at 0x458A73) exist only while noclip is on and are
//     restored on exit, death / level load and at DLL detach (DllMain DLL_PROCESS_DETACH -> GPig_OnDetach).
//   * v9.3b (part 1): 120 fps physics fixes R1-R6 (proxy_phys.cpp): [Display] FixRopes,
//     FixKnockback, FixRotator, FixCloth, FixPhysDamping, FixCamEase, all default 0. A fix's patch exists only while its
//     key is 1 and acts only while FixTiming is on above 60 fps (gates set from the per-tick rate hook below); works
//     without the overlay; original bytes back on key 0 and at DLL detach.
//   * v9.3b (part 1): GPigMAN v1.4 Target tab: data-driven Level logic badge/readout (gpig_levellogic.cpp, generated
//     gpig_levellogic.h) and [Target] ExperimentalActions (default 0): composed Revive / Respawn as variant / Instant
//     weaponise / Berserk variant (gpig_objact.cpp, gpig_enemy.cpp). No proxy patches.
//   * v9.3c: GPigMAN v1.5 unified Target tab: [Target] PickSource / PickFilter / PickRange / PickConeDeg / PickRows /
//     PreferScanTarget (picker, gpig_core.cpp; names parsed by GPig_ParsePick*) and TraceModes; the Level tab's Section
//     warp (gpig_player.cpp) has no keys. No proxy patches.
//   * v9.4 (GPigMAN v1.6; the v9.3c.1 step, proxy_levelselect.cpp):
//     [Levels] LevelSelectDevLevels (default 0): Level Select also lists the developers' test levels whose map file ships
//     (engine file check EXFileSys::GetFileInfo 0x64DD91, "[DEV]" labels; rel32 at 0x5ECF01 / 0x5ECF3F, fully live);
//     [Levels] LevelSelectInPause (default 0): "Select Level" in the Pause Menu (0x5EFDC9) with an in-game difficulty Back
//     (0x5EF8FE) and the 0x9125F4 restore on pause exit (0x5A7458); LevelSelectButton's v6 stub at 0x5EEC32 became a bound
//     button. Both buttons are added at startup (menus are built once per launch) and shown / hidden live by their keys.
//   * v9.4: GPigMAN v1.6 Respawn / Respawn as variant despawn with msg 0x21 (was 0x79, which the engine respawns at once).
//   * v9.4: MCP link for the assistant (gpig_rpc.cpp + the tools/gpigmcp bridge): [MCP] Server 0 /
//     AllowActions 1 / RawWrite 0 / MessageTap 0 / BridgeAutoStart 0 (defaults kDefMcp* in proxy_shared.h, read by
//     ReadMcpConfig below, all live Settings rows); needs [Overlay] Enabled=1. Named pipe; advapi32 is loaded at run time.
//   * v9.5 (GPigMAN v1.7): spawner (gpig_spawn.cpp, generated gpig_spawntab.h; [Spawn] Enabled 0 / Placement Crosshair /
//     MaxAlive 24 / KeepWhenAreaUnloads 0, defaults kDefSpawn* in proxy_shared.h, read by ReadSpawnConfig below, all live
//     Settings rows; MCP spawn.list / spawn.create / spawn.despawn / spawn.putback), Vision rows (gpig_vision.cpp, generated
//     gpig_vision.h; [Overlay] VisionShape 1), Doorway block (gpig_doorway.cpp, generated gpig_doortab.h), the msc_leveld
//     map-name cache for developer maps (proxy_mapnames.cpp, read by MapName), Force stun + the stun-task readout (generated
//     gpig_stuntab.h) and the Target tab's catalog message rows over MCP (entity.actions keys 0xF0000..). No code patches.
//   * [VR] (gpig_vr_*.cpp, gpig_vr.h): Enabled=1 runs the game on a Direct3D 9Ex device (MANAGED -> DEFAULT remap, lock-pitch
//     shim, forced windowed), the native-size lock ([VR] Resolution, Settings "Apply size") and the OpenXR probe ([VR] Mode=Probe).
//     Stereo ([VR] Stereo, gpig_vr_render.cpp): the engine's dual-eye loop into a shared eye texture; its culling fov uses the
//     0x46C0EF hook (ProxyVrFovHook).
//     Headset (Settings > VR "Enter VR", [VR] Mode=Auto): an OpenXR session (gpig_vr_xr.cpp) shows the eye texture in the
//     headset; the VR limiter (gpig_vr_loop.cpp) replaces the adaptive-limiter call at 0x6142FF while VR is on and sets each
//     tick's rate through ProxySetRate (the per-tick rate hook below, so it needs [Display] FixTiming=1).
//     Enabled=0 (default): none of it runs.
//
// Install: copy d3d9.dll (+ optional gforce_fix.ini) next to GForce.exe. Uninstall: delete them.
// Build (x86!): build_imgui.cmd (the 6 gpig_imgui_*.cpp wrappers), then build_gpig.cmd (the other 20 .cpp files of this
// folder = the proxy / GPigMAN TUs incl. gpig_rpc.cpp, the MCP link, + the 6 ImGui objects, user32.lib gdi32.lib).
// The DLL's import table must stay USER32 + KERNEL32.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <intrin.h>
#include "proxy_shared.h"
#include "gpigman.h"
#include "gpig_vr.h"

#if !defined(_M_IX86)
#error "Build this as 32-bit (x86): GForce.exe is a 32-bit process."
#endif

// --------------------------------------------------------------------------------------------
// Config + logging
// --------------------------------------------------------------------------------------------
// The settings struct is ProxyConfig in proxy_shared.h (shared with the GPigMAN settings panel, v9.1).
// v8.2/v8.3 added fixTiming (1 = 120 fps timing fixes) and hitchPeriods (0 = auto 3*FPSLimit/60; stock 3).
typedef ProxyConfig Config;
static Config g_cfg = {0, 1, 1, 1.0f, 0, 0, 0, 0, 1, 1, kDefLevelSelectButton, 1.0f, 1.0f, 0, 1, 0, 1.0f, kCamDistDefaultMask,
                       1.5f, 5.0f, 1.5f, 1.5f, 1, 8.0f, 4.0f, 1, 1, 1, // v9.3b [Player] (same values as ReadPlayerConfig)
                       kDefFixRopes, kDefFixKnockback, kDefFixRotator, kDefFixCloth, kDefFixPhysDamping,
                       kDefFixCamEase, // v9.3b FixRopes .. FixCamEase (proxy_shared.h, same as ReadPhysConfig)
                       kDefExperimentalActions, // v9.3b [Target] ExperimentalActions (same as ReadTargetConfig)
                       kDefPickSource, kDefPickFilter, kDefPickRange, kDefPickConeDeg, kDefPickRows,
                       kDefPreferScanTarget, // v9.3c [Target] picker keys (proxy_shared.h, same as ReadTargetConfig)
                       kDefTraceModes,       // v9.3c [Target] TraceModes (proxy_shared.h, same as ReadTargetConfig)
                       kDefLevelSelectInPause, kDefLevelSelectDevLevels, // v9.4 [Levels] (same as InitPathsAndConfig)
                       kDefMcpServer, kDefMcpAllowActions, kDefMcpRawWrite, kDefMcpMessageTap,
                       kDefMcpBridgeAutoStart, // v9.4 [MCP] (proxy_shared.h, same as ReadMcpConfig)
                       // ---- v9.5 spcore begin ---- [Spawn] (proxy_shared.h kDefSpawn*, same as ReadSpawnConfig)
                       kDefSpawnEnabled, kDefSpawnPlacement, kDefSpawnMaxAlive, kDefSpawnKeepZone};
                       // ---- v9.5 spcore end ----
static wchar_t g_logPath[MAX_PATH];
static wchar_t g_iniPath[MAX_PATH];
static wchar_t g_dumpPath[MAX_PATH];

void Log(const char* fmt, ...) {
    if (!g_cfg.log || !g_logPath[0]) return;
    char buf[2048];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE, "[%02u:%02u:%02u.%03u] ",
                        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (n < 0) n = 0;
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf + n, sizeof(buf) - n, _TRUNCATE, fmt, ap);
    va_end(ap);
    strcat_s(buf, sizeof(buf), "\r\n");
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(h, buf, (DWORD)strlen(buf), &written, NULL);
    CloseHandle(h);
}

void LogWriteRaw(const char* text, DWORD len) {
    if (!g_cfg.log || !g_logPath[0] || !len) return;
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(h, text, len, &written, NULL);
    CloseHandle(h);
}

const wchar_t* ProxyIniPath() { return g_iniPath; }
ProxyConfig* ProxyCfg() { return &g_cfg; }
const wchar_t* ProxyDumpPath() { return g_dumpPath; }

// v9.3b [Player] keys (GPigMAN Jump to + Noclip). Missing or out-of-range = the default (= the g_cfg initializer and the
// Settings tab's kDefaults). The noclip KEYS ([Player] NoclipKey / NoclipUpKey / NoclipDownKey / NoclipBoostKey) are
// read by GPHotkeyLoadIni (gpig_hotkey.cpp) like [Overlay] ToggleKey.
static float IniFloat(const wchar_t* sect, const wchar_t* key, float def, float lo, float hi) {
    wchar_t tmp[64];
    GetPrivateProfileStringW(sect, key, L"", tmp, 64, g_iniPath);
    if (!tmp[0]) return def;
    const float v = (float)_wtof(tmp);
    return (v >= lo && v <= hi) ? v : def;
}

static void ReadPlayerConfig() {
    g_cfg.jumpRingRadius = IniFloat(L"Player", L"JumpRingRadius", 1.5f, 0.5f, 5.0f);
    g_cfg.jumpProbeDepth = IniFloat(L"Player", L"JumpProbeDepth", 5.0f, 1.0f, 30.0f);
    g_cfg.jumpMaxStep = IniFloat(L"Player", L"JumpMaxStep", 1.5f, 0.25f, 10.0f);
    g_cfg.jumpGrace = IniFloat(L"Player", L"JumpGrace", 1.5f, 0.0f, 10.0f);
    g_cfg.jumpConfirmDanger = GetPrivateProfileIntW(L"Player", L"JumpConfirmDanger", 1, g_iniPath) != 0;
    g_cfg.noclipSpeed = IniFloat(L"Player", L"NoclipSpeed", 8.0f, 1.0f, 50.0f);
    g_cfg.noclipBoost = IniFloat(L"Player", L"NoclipBoost", 4.0f, 1.0f, 10.0f);
    g_cfg.noclipExit = GetPrivateProfileIntW(L"Player", L"NoclipExit", 1, g_iniPath) != 0;
    g_cfg.noclipBlockExits = GetPrivateProfileIntW(L"Player", L"NoclipBlockExits", 1, g_iniPath) != 0;
    g_cfg.noclipBlockKillzones = GetPrivateProfileIntW(L"Player", L"NoclipBlockKillzones", 1, g_iniPath) != 0;
}

// v9.3b [Display] 120 fps physics fixes R1-R6 (proxy_phys.cpp). Missing key = kDefFix* (proxy_shared.h, all 0 = off;
// = the g_cfg initializer and the Settings tab's kDefaults); any non-zero value = 1.
static void ReadPhysConfig() {
    g_cfg.fixRopes = GetPrivateProfileIntW(L"Display", L"FixRopes", kDefFixRopes, g_iniPath) != 0;
    g_cfg.fixKnockback = GetPrivateProfileIntW(L"Display", L"FixKnockback", kDefFixKnockback, g_iniPath) != 0;
    g_cfg.fixRotator = GetPrivateProfileIntW(L"Display", L"FixRotator", kDefFixRotator, g_iniPath) != 0;
    g_cfg.fixCloth = GetPrivateProfileIntW(L"Display", L"FixCloth", kDefFixCloth, g_iniPath) != 0;
    g_cfg.fixPhysDamping = GetPrivateProfileIntW(L"Display", L"FixPhysDamping", kDefFixPhysDamping, g_iniPath) != 0;
    g_cfg.fixCamEase = GetPrivateProfileIntW(L"Display", L"FixCamEase", kDefFixCamEase, g_iniPath) != 0;
}

// v9.3b [Target] (GPigMAN Target tab). Missing key = kDefExperimentalActions (proxy_shared.h, 0 = off; = the g_cfg
// initializer and the Settings tab's kDefaults); any non-zero value = 1.
// v9.3c picker keys: names for PickSource / PickFilter (GPig_Parse*, gpig_core.cpp), numbers out of range = the default.
static void ReadTargetConfig() {
    g_cfg.experimentalActions = GetPrivateProfileIntW(L"Target", L"ExperimentalActions", kDefExperimentalActions, g_iniPath) != 0;
    wchar_t v[96];
    GetPrivateProfileStringW(L"Target", L"PickSource", L"", v, 96, g_iniPath);
    g_cfg.pickSource = GPig_ParsePickSource(v, kDefPickSource);
    GetPrivateProfileStringW(L"Target", L"PickFilter", L"", v, 96, g_iniPath);
    g_cfg.pickFilter = GPig_ParsePickFilter(v, kDefPickFilter);
    GetPrivateProfileStringW(L"Target", L"PickRange", L"", v, 96, g_iniPath);
    float f = v[0] ? (float)_wtof(v) : kDefPickRange;
    g_cfg.pickRange = (f >= 5.0f && f <= 200.0f) ? f : kDefPickRange;
    GetPrivateProfileStringW(L"Target", L"PickConeDeg", L"", v, 96, g_iniPath);
    f = v[0] ? (float)_wtof(v) : kDefPickConeDeg;
    g_cfg.pickConeDeg = (f >= 2.0f && f <= 45.0f) ? f : kDefPickConeDeg;
    const UINT rows = GetPrivateProfileIntW(L"Target", L"PickRows", kDefPickRows, g_iniPath);
    g_cfg.pickRows = (rows >= 4 && rows <= 12) ? rows : kDefPickRows;
    g_cfg.preferScanTarget = GetPrivateProfileIntW(L"Target", L"PreferScanTarget", kDefPreferScanTarget, g_iniPath) != 0;
    g_cfg.traceModes = GetPrivateProfileIntW(L"Target", L"TraceModes", kDefTraceModes, g_iniPath) != 0; // v9.3c: non-zero = 1
}

// v9.4 [MCP] (GPigMAN link for an AI assistant, gpig_rpc.cpp). Missing key = kDefMcp* (proxy_shared.h; = the g_cfg
// initializer and the Settings tab's kDefaults); any non-zero value = 1. Applied by GPRpcInit (needs the overlay).
static void ReadMcpConfig() {
    g_cfg.mcpServer = GetPrivateProfileIntW(L"MCP", L"Server", kDefMcpServer, g_iniPath) != 0;
    g_cfg.mcpAllowActions = GetPrivateProfileIntW(L"MCP", L"AllowActions", kDefMcpAllowActions, g_iniPath) != 0;
    g_cfg.mcpRawWrite = GetPrivateProfileIntW(L"MCP", L"RawWrite", kDefMcpRawWrite, g_iniPath) != 0;
    g_cfg.mcpMessageTap = GetPrivateProfileIntW(L"MCP", L"MessageTap", kDefMcpMessageTap, g_iniPath) != 0;
    g_cfg.mcpBridgeAutoStart = GetPrivateProfileIntW(L"MCP", L"BridgeAutoStart", kDefMcpBridgeAutoStart, g_iniPath) != 0;
}

// ---- v9.5 spcore begin ----
// [Spawn] (GPigMAN spawner, gpig_spawn.cpp). Missing key = kDefSpawn* (proxy_shared.h; = the g_cfg initializer and the Settings
// tab's kDefaults). Enabled: any non-zero value = 1. Placement: "Crosshair" / "Focus" / "InFront" (also "Front"
// and 0 / 1 / 2), anything else = the default. MaxAlive outside 4 .. 64 = the default.
static void ReadSpawnConfig() {
    g_cfg.spawnEnabled = GetPrivateProfileIntW(L"Spawn", L"Enabled", kDefSpawnEnabled, g_iniPath) != 0;
    wchar_t v[64];
    GetPrivateProfileStringW(L"Spawn", L"Placement", L"", v, 64, g_iniPath);
    wchar_t* e = v + wcslen(v);
    while (e > v && (e[-1] == L' ' || e[-1] == L'\t')) *--e = 0;
    wchar_t* s = v;
    while (*s == L' ' || *s == L'\t') s++;
    UINT pl = kDefSpawnPlacement;
    if (!_wcsicmp(s, L"Crosshair") || !wcscmp(s, L"0")) pl = 0;
    else if (!_wcsicmp(s, L"Focus") || !wcscmp(s, L"1")) pl = 1;
    else if (!_wcsicmp(s, L"InFront") || !_wcsicmp(s, L"Front") || !wcscmp(s, L"2")) pl = 2;
    g_cfg.spawnPlacement = pl;
    const UINT mx = GetPrivateProfileIntW(L"Spawn", L"MaxAlive", kDefSpawnMaxAlive, g_iniPath);
    g_cfg.spawnMaxAlive = (mx >= 4 && mx <= 64) ? mx : kDefSpawnMaxAlive;
    g_cfg.spawnKeepZone = GetPrivateProfileIntW(L"Spawn", L"KeepWhenAreaUnloads", kDefSpawnKeepZone, g_iniPath) != 0;
}
// ---- v9.5 spcore end ----

static void InitPathsAndConfig() {
    wchar_t exe[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!len || len >= MAX_PATH) return;
    wchar_t* slash = wcsrchr(exe, L'\\');
    if (!slash) return;
    slash[1] = 0;
    swprintf_s(g_logPath, MAX_PATH, L"%sgforce_fix.log", exe);
    swprintf_s(g_iniPath, MAX_PATH, L"%sgforce_fix.ini", exe);
    g_cfg.refresh = GetPrivateProfileIntW(L"Display", L"RefreshRate", 0, g_iniPath);
    g_cfg.vsync = GetPrivateProfileIntW(L"Display", L"VSync", 1, g_iniPath);
    g_cfg.log = GetPrivateProfileIntW(L"Debug", L"Log", 1, g_iniPath);
    wchar_t tmp[MAX_PATH];
    GetPrivateProfileStringW(L"Display", L"FOVScale", L"1.0", tmp, MAX_PATH, g_iniPath);
    g_cfg.fovScale = (float)_wtof(tmp);
    if (!(g_cfg.fovScale >= 0.5f && g_cfg.fovScale <= 2.0f)) g_cfg.fovScale = 1.0f;
    g_cfg.fpsLimit = GetPrivateProfileIntW(L"Display", L"FPSLimit", 0, g_iniPath);
    if (g_cfg.fpsLimit && (g_cfg.fpsLimit < 30 || g_cfg.fpsLimit > 360)) g_cfg.fpsLimit = 0;
    GetPrivateProfileStringW(L"Display", L"FPSLimitAddr", L"", tmp, MAX_PATH, g_iniPath);
    g_cfg.fpsAddr = (DWORD)wcstoul(tmp, NULL, 0);
    g_cfg.dump = GetPrivateProfileIntW(L"Debug", L"DumpImage", 0, g_iniPath);
    g_cfg.hudTreeLog = GetPrivateProfileIntW(L"Debug", L"HudTreeLog", 0, g_iniPath);
    g_cfg.fixTiming = GetPrivateProfileIntW(L"Display", L"FixTiming", 1, g_iniPath);
    g_cfg.hitchPeriods = GetPrivateProfileIntW(L"Display", L"HitchPeriods", 0, g_iniPath);
    GetPrivateProfileStringW(L"Levels", L"NewGameMap", L"", tmp, MAX_PATH, g_iniPath);
    g_cfg.newGameMap = (DWORD)wcstoul(tmp, NULL, 0);
    if (g_cfg.newGameMap && (g_cfg.newGameMap >> 24) != 0x01) g_cfg.newGameMap = 0; // must be a file hash
    g_cfg.newGameEntrance = GetPrivateProfileIntW(L"Levels", L"NewGameEntrance", 1, g_iniPath);
    g_cfg.logLevels = GetPrivateProfileIntW(L"Levels", L"Log", 1, g_iniPath);
    // v9.4: Level Select keys (missing key = kDefLevelSelect*, proxy_shared.h; any non-zero value = 1)
    g_cfg.levelSelectButton = GetPrivateProfileIntW(L"Levels", L"LevelSelectButton", kDefLevelSelectButton, g_iniPath) != 0;
    g_cfg.levelSelectInPause = GetPrivateProfileIntW(L"Levels", L"LevelSelectInPause", kDefLevelSelectInPause, g_iniPath) != 0;
    g_cfg.levelSelectDevLevels = GetPrivateProfileIntW(L"Levels", L"LevelSelectDevLevels", kDefLevelSelectDevLevels, g_iniPath) != 0;
    GetPrivateProfileStringW(L"Display", L"HUDScale", L"1.0", tmp, MAX_PATH, g_iniPath);
    g_cfg.hudScale = (float)_wtof(tmp);
    if (!(g_cfg.hudScale >= 0.5f && g_cfg.hudScale <= 1.0f)) g_cfg.hudScale = 1.0f;
    GetPrivateProfileStringW(L"Display", L"MenuScale", L"1.0", tmp, MAX_PATH, g_iniPath);
    g_cfg.menuScale = (float)_wtof(tmp);
    if (!(g_cfg.menuScale >= 0.5f && g_cfg.menuScale <= 1.0f)) g_cfg.menuScale = 1.0f;
    // v9.2 camera distance: missing keys = stock 1.0 and the default mode mask; forbidden modes are always removed
    GetPrivateProfileStringW(L"Display", L"CamDistScale", L"1.0", tmp, MAX_PATH, g_iniPath);
    g_cfg.camDistScale = (float)_wtof(tmp);
    if (!(g_cfg.camDistScale >= 0.5f && g_cfg.camDistScale <= 3.0f)) g_cfg.camDistScale = 1.0f;
    GetPrivateProfileStringW(L"Debug", L"CamDistModeMask", L"", tmp, MAX_PATH, g_iniPath);
    g_cfg.camDistMask = (tmp[0] ? (DWORD)wcstoul(tmp, NULL, 16) : kCamDistDefaultMask) & ~kCamDistForbiddenMask;
    ReadPlayerConfig(); // v9.3b
    ReadPhysConfig();   // v9.3b
    ReadTargetConfig(); // v9.3b
    ReadMcpConfig();    // v9.4
    ReadSpawnConfig();  // v9.5 spcore
    VrCoreReadIni(g_iniPath); // [VR] keys into g_vr.cfg (gpig_vr_core.cpp): values only, no log, no thread
    GetPrivateProfileStringW(L"Debug", L"DumpPath", L"", g_dumpPath, MAX_PATH, g_iniPath);
    if (!g_dumpPath[0]) swprintf_s(g_dumpPath, MAX_PATH, L"%sGForce_memdump.exe", exe);
    if (g_cfg.log) { // start a fresh log each launch
        HANDLE h = CreateFileW(g_logPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
}

// --------------------------------------------------------------------------------------------
// Real d3d9.dll + export forwarding
// --------------------------------------------------------------------------------------------
static HMODULE g_real;
static FARPROC p_Direct3DCreate9;

// Every other named export of d3d9.dll is forwarded verbatim via a naked jmp thunk.
#define D3D9_FORWARDS(X)                                                                       \
    X(Direct3DCreate9Ex) X(Direct3DShaderValidatorCreate9) X(D3DPERF_BeginEvent)               \
    X(D3DPERF_EndEvent) X(D3DPERF_GetStatus) X(D3DPERF_QueryRepeatFrame) X(D3DPERF_SetMarker)  \
    X(D3DPERF_SetOptions) X(D3DPERF_SetRegion) X(DebugSetLevel) X(DebugSetMute)                 \
    X(Direct3D9EnableMaximizedWindowedModeShim) X(PSGPError) X(PSGPSampleTexture)

#define DECLARE_PTR(n) static FARPROC p_##n;
D3D9_FORWARDS(DECLARE_PTR)

#define DEFINE_THUNK(n)                                                                        \
    extern "C" __declspec(naked) void Thunk_##n() { __asm { jmp dword ptr [p_##n] } }          \
    __pragma(comment(linker, "/EXPORT:" #n "=_Thunk_" #n))
D3D9_FORWARDS(DEFINE_THUNK)

static bool LoadRealD3D9() {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH); // SysWOW64 for this 32-bit process
    if (!n || n >= MAX_PATH - 12) return false;
    wcscat_s(path, MAX_PATH, L"\\d3d9.dll");
    g_real = LoadLibraryW(path);
    if (!g_real) return false;
    p_Direct3DCreate9 = GetProcAddress(g_real, "Direct3DCreate9");
#define LOAD_PTR(n) p_##n = GetProcAddress(g_real, #n);
    D3D9_FORWARDS(LOAD_PTR)
    return p_Direct3DCreate9 != NULL;
}

// --------------------------------------------------------------------------------------------
// Read-only probe: does this exe match the build siva1danil/G-Force-FPS-Unlock targets?
// (That tool checks `mov dword ptr [0x90C290], 60` at 0x4586BC; 0x90C290 = frame limiter target.)
// --------------------------------------------------------------------------------------------
bool Readable(const void* p, SIZE_T size) {
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (const BYTE*)p + size <= (const BYTE*)mbi.BaseAddress + mbi.RegionSize;
}

// Region cache for the SEH-guarded per-frame game reads (first person, Mooch steering): one VirtualQuery per region and
// frame instead of one per read (VirtualQuery is a kernel call; per-read queries cost the VR frame ~10 ms). Only the
// thread that called ReadableFastFrame (the device thread, at each Present) uses the cache; other threads take Readable.
// A region freed after its query in the same frame is caught by the caller's __try, which calls ReadableFastDrop.
struct RcEnt { ULONG_PTR lo, hi; };
static const UINT kRcCap = 16;
static RcEnt s_rc[kRcCap];
static UINT s_rcN, s_rcNext;
static volatile DWORD s_rcTid;

void ReadableFastFrame() {
    s_rcTid = GetCurrentThreadId();
    s_rcN = 0;
}

void ReadableFastDrop() {
    if (GetCurrentThreadId() == s_rcTid) s_rcN = 0;
}

bool ReadableFast(const void* p, SIZE_T size) {
    if (GetCurrentThreadId() != s_rcTid) return Readable(p, size);
    const ULONG_PTR lo = (ULONG_PTR)p, hi = lo + size;
    if (hi < lo) return false;
    for (UINT i = 0; i < s_rcN; i++)
        if (lo >= s_rc[i].lo && hi <= s_rc[i].hi) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    const ULONG_PTR rlo = (ULONG_PTR)mbi.BaseAddress, rhi = rlo + mbi.RegionSize;
    RcEnt& e = s_rc[s_rcN < kRcCap ? s_rcN++ : (s_rcNext++ % kRcCap)];
    e.lo = rlo;
    e.hi = rhi;
    return hi <= rhi;
}

static void ProbeKnownBuilds() {
    static bool done = false;
    if (done) return;
    done = true;
    HMODULE exe = GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)exe;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const BYTE*)exe + dos->e_lfanew);
    Log("probe: exe base=%p timestamp=0x%08X sizeOfImage=0x%X", exe, nt->FileHeader.TimeDateStamp,
        nt->OptionalHeader.SizeOfImage);
    static const BYTE sig[] = {0xC7, 0x05, 0x90, 0xC2, 0x90, 0x00, 0x3C, 0x00, 0x00, 0x00};
    const BYTE* at = (const BYTE*)0x4586BC;
    if (!Readable(at, sizeof(sig))) { Log("probe: 0x4586BC not readable"); return; }
    char hex[64] = {0};
    for (int i = 0; i < (int)sizeof(sig); i++) sprintf_s(hex + i * 3, sizeof(hex) - i * 3, "%02X ", at[i]);
    bool match = memcmp(at, sig, sizeof(sig)) == 0;
    Log("probe: FPS-Unlock build signature @0x4586BC: %s (bytes: %s)", match ? "MATCH" : "no match", hex);
    if (match && Readable((const void*)0x90C290, 4))
        Log("probe: frame limiter target @0x90C290 = %u", *(const DWORD*)0x90C290);
}

// --------------------------------------------------------------------------------------------
// GForce.exe image helpers (sections, dump, frame limiter)
// --------------------------------------------------------------------------------------------
struct Range { BYTE* lo; BYTE* hi; };

static IMAGE_NT_HEADERS* ExeHeaders(BYTE** baseOut) {
    BYTE* base = (BYTE*)GetModuleHandleW(NULL);
    if (baseOut) *baseOut = base;
    return (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
}

static Range Section(const char* name) {
    BYTE* base;
    IMAGE_NT_HEADERS* nt = ExeHeaders(&base);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (strncmp((const char*)s->Name, name, IMAGE_SIZEOF_SHORT_NAME) == 0) {
            DWORD size = s->Misc.VirtualSize ? s->Misc.VirtualSize : s->SizeOfRawData;
            Range r = {base + s->VirtualAddress, base + s->VirtualAddress + size};
            return r;
        }
    }
    Range none = {0, 0};
    return none;
}

// Copies the live image (with SteamStub's decryption already done) to a file. Section headers
// are rewritten so raw offsets == virtual addresses, which makes the dump load as a normal PE
// in Ghidra/IDA at image base 0x400000.
static void DumpImage() {
    static bool done = false;
    if (done || !g_cfg.dump) return;
    done = true;
    BYTE* base;
    IMAGE_NT_HEADERS* nt = ExeHeaders(&base);
    DWORD size = nt->OptionalHeader.SizeOfImage;
    BYTE* buf = (BYTE*)VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) { Log("dump: out of memory"); return; }
    DWORD copied = 0;
    for (DWORD off = 0; off < size;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(base + off, &mbi, sizeof(mbi))) break;
        DWORD end = (DWORD)((BYTE*)mbi.BaseAddress + mbi.RegionSize - base);
        if (end > size) end = size;
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            memcpy(buf + off, base + off, end - off);
            copied += end - off;
        }
        off = end;
    }
    IMAGE_NT_HEADERS* nt2 = (IMAGE_NT_HEADERS*)(buf + ((IMAGE_DOS_HEADER*)buf)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt2);
    WORD count = nt2->FileHeader.NumberOfSections;
    for (WORD i = 0; i < count; i++) {
        DWORD next = (i + 1 < count) ? s[i + 1].VirtualAddress : size;
        s[i].PointerToRawData = s[i].VirtualAddress;
        s[i].SizeOfRawData = next - s[i].VirtualAddress;
    }
    HANDLE h = CreateFileW(g_dumpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        Log("dump: cannot create file (error %u)", GetLastError());
    } else {
        DWORD written = 0;
        WriteFile(h, buf, size, &written, NULL);
        CloseHandle(h);
        Log("dump: wrote %u of %u bytes (%u readable) to %S", written, size, copied, g_dumpPath);
    }
    VirtualFree(buf, 0, MEM_RELEASE);
}

static bool InRange(Range r, DWORD a, DWORD len) {
    return r.lo && (BYTE*)a >= r.lo && (BYTE*)a + len <= r.hi;
}

// Logs every `C7 05 <imm32 addr in .data> 3C 00 00 00` (mov dword ptr [addr], 60). One of them
// initializes the frame limiter; the right one is pinned via FPSLimitAddr after analysis.
static void ScanFrameLimiterCandidates() {
    static bool done = false;
    if (done) return;
    done = true;
    Range text = Section(".text"), data = Section(".data");
    if (!text.lo || !data.lo) { Log("fps-scan: .text/.data not found"); return; }
    int n = 0;
    for (BYTE* p = text.lo; p + 10 <= text.hi; p++) {
        if (p[0] != 0xC7 || p[1] != 0x05 || *(DWORD*)(p + 6) != 60) continue;
        DWORD a = *(DWORD*)(p + 2);
        if (!InRange(data, a, 4)) continue;
        if (n < 64)
            Log("fps-scan: candidate instr %p -> [0x%08X] value now %u", p, a,
                Readable((void*)a, 4) ? *(DWORD*)a : 0xFFFFFFFF);
        n++;
    }
    Log("fps-scan: %d candidates (.text %p-%p, .data %p-%p)", n, text.lo, text.hi, data.lo, data.hi);
}

static DWORD g_fpsSites[16];   // imm32 addresses of the patched `mov [FPSLimitAddr], N` initializers
static int g_fpsSiteN = 0;
static bool g_fpsSitesKnown = false;

static void ApplyFrameLimit() {
    if (!g_cfg.fpsLimit || !g_cfg.fpsAddr) return;
    Range text = Section(".text"), data = Section(".data");
    if (!InRange(data, g_cfg.fpsAddr, 4)) {
        Log("fps: FPSLimitAddr 0x%08X is not inside .data, ignoring", g_cfg.fpsAddr);
        return;
    }
    DWORD* var = (DWORD*)g_cfg.fpsAddr;
    int patched = 0;
    for (BYTE* p = text.lo; p + 10 <= text.hi; p++) {
        if (p[0] == 0xC7 && p[1] == 0x05 && *(DWORD*)(p + 2) == g_cfg.fpsAddr && *(DWORD*)(p + 6) == 60) {
            DWORD old;
            if (VirtualProtect(p + 6, 4, PAGE_EXECUTE_READWRITE, &old)) {
                *(DWORD*)(p + 6) = g_cfg.fpsLimit;
                VirtualProtect(p + 6, 4, old, &old);
                FlushInstructionCache(GetCurrentProcess(), p + 6, 4);
                patched++;
                if (g_fpsSiteN < 16) g_fpsSites[g_fpsSiteN++] = (DWORD)(p + 6);
            }
        }
    }
    g_fpsSitesKnown = true;
    DWORD before = *var;
    *var = g_cfg.fpsLimit;
    Log("fps: limiter [0x%08X] %u -> %u, %d initializer(s) patched", g_cfg.fpsAddr, before, g_cfg.fpsLimit, patched);
}

// --------------------------------------------------------------------------------------------
// FOV: redirect GForce.exe's IAT entry for d3dx9_38!D3DXMatrixPerspectiveFovLH
// --------------------------------------------------------------------------------------------
typedef void*(WINAPI* PerspFovLH_t)(void* out, float fovy, float aspect, float zn, float zf);
static PerspFovLH_t o_PerspFovLH;
struct FovSeen { float fovy, aspect, zn, zf; };
static FovSeen g_fovSeen[32];
static int g_fovSeenCount;
static unsigned g_fovCalls;

// Log-only since v3: the gameplay camera does not use D3DX (see the GetFOV redirect below);
// the single D3DX projection caller (0x6B2407) is a special-purpose camera.
static void* WINAPI Hook_PerspFovLH(void* out, float fovy, float aspect, float zn, float zf) {
    g_fovCalls++;
    bool apply = false;
    float used = fovy;
    int i = 0;
    for (; i < g_fovSeenCount; i++)
        if (fabsf(g_fovSeen[i].fovy - fovy) < 1e-4f && fabsf(g_fovSeen[i].aspect - aspect) < 1e-3f) break;
    if (i == g_fovSeenCount && g_fovSeenCount < 32) {
        FovSeen f = {fovy, aspect, zn, zf};
        g_fovSeen[g_fovSeenCount++] = f;
        Log("fov: projection fovy=%.2f deg aspect=%.4f zn=%.3f zf=%.1f -> %s (%.2f deg) [call %u]",
            fovy * 57.29578f, aspect, zn, zf, apply ? "scaled" : "unchanged", used * 57.29578f, g_fovCalls);
    }
    return o_PerspFovLH(out, used, aspect, zn, zf);
}

static void InstallFovHook() {
    static bool done = false;
    if (done) return;
    done = true;
    HMODULE d3dx = GetModuleHandleW(L"d3dx9_38.dll");
    FARPROC target = d3dx ? GetProcAddress(d3dx, "D3DXMatrixPerspectiveFovLH") : NULL;
    if (!target) { Log("fov: d3dx9_38!D3DXMatrixPerspectiveFovLH not found"); return; }
    BYTE* base;
    IMAGE_NT_HEADERS* nt = ExeHeaders(&base);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) { Log("fov: exe has no import directory"); return; }
    for (IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
        for (IMAGE_THUNK_DATA* t = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk); t->u1.Function; t++) {
            if ((FARPROC)t->u1.Function != target) continue;
            DWORD old;
            if (!VirtualProtect(&t->u1.Function, sizeof(DWORD_PTR), PAGE_READWRITE, &old)) {
                Log("fov: VirtualProtect on IAT failed (%u)", GetLastError());
                return;
            }
            o_PerspFovLH = (PerspFovLH_t)t->u1.Function;
            t->u1.Function = (DWORD_PTR)Hook_PerspFovLH;
            VirtualProtect(&t->u1.Function, sizeof(DWORD_PTR), old, &old);
            Log("fov: IAT hook installed (%s, FOVScale=%.3f)", (const char*)(base + imp->Name), g_cfg.fovScale);
            return;
        }
    }
    Log("fov: IAT entry for D3DXMatrixPerspectiveFovLH not found");
}

// --------------------------------------------------------------------------------------------
// Build check for the address-based features below (2009-06-04 Steam build, memdump-verified).
// --------------------------------------------------------------------------------------------
bool BytesAt(DWORD addr, const char* hex) {
    // hex: "8B 41 1C ..." (spaces between bytes)
    const BYTE* p = (const BYTE*)addr;
    size_t n = (strlen(hex) + 1) / 3;
    if (!Readable(p, n)) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf_s(hex + i * 3, "%2x", &v) != 1 || p[i] != (BYTE)v) return false;
    }
    return true;
}

bool IsKnownBuild() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    BYTE* base;
    IMAGE_NT_HEADERS* nt = ExeHeaders(&base);
    bool ok = (DWORD)base == 0x00400000 && nt->FileHeader.TimeDateStamp == 0x4A27C5EF &&
              nt->OptionalHeader.SizeOfImage == 0x778000 &&
              BytesAt(0x0046C0E4, "8D 43 38 F3 0F 11 04 24 50 8B CE E8 DC B5 FF FF") &&
              BytesAt(0x004676D0, "83 EC 10 8B 44 24 14 D9 44 24 18 F3 0F 2A 00 F3 0F 11 04 24 F3 0F 2A 40 04") &&
              BytesAt(0x00467716, "C2 08 00") &&
              BytesAt(0x0065F961, "55 8B EC 56 8B F1 57 8B 7D 08 D9 07 51 D9 5E 04") &&
              BytesAt(0x004B6FC0, "8B 41 1C 85 C0 75 04 83 C8 FF C3 8B 40 08 C3") &&
              BytesAt(0x00515BA0, "8B 41 18 85 C0 74 07 8B 80 44 01 00 00 C3 33 C0 C3") &&
              BytesAt(0x0052F6E2, "A1 84 27 91 00 3B C3 74 12 8D 88 F8 03 00 00 89 8E 80 04 00 00 89 86 7C 04 00 00") &&
              Rd(0x006F922C) == 0x0046BFD0 && Rd(0x006F9274) == 0x0046C050 && Rd(0x007225E8) == 0x0065DCD4 &&
              Rd(0x007225EC) == 0x0065DCF6 && Rd(0x0070B7EC) == 0x0052F7D0 && Rd(0x0070A9F8) == 0x00518F70;
    cached = ok ? 1 : 0;
    Log("build: %s (timestamp 0x%08X)", ok ? "2009-06-04 Steam build recognised" : "NOT recognised - address features off",
        nt->FileHeader.TimeDateStamp);
    return ok;
}

// Game flow state: XGameFlowManager static @0x9159A8 (vtable 0x717468), current mode @0x9159C4, id @+8.
int GameFlowId() {
    if (Rd(0x009159A8) != 0x00717468) return -1;
    DWORD cur = Rd(0x009159C4);
    return cur ? (int)Rd(cur + 8) : -1;
}
static const char* FlowName(int f) {
    switch (f) {
    case 2: return "Loading?"; case 3: return "Game"; case 4: return "Pause"; case 5: return "Teleporting";
    case 6: return "Cutscene"; case 7: return "Movie"; case 8: return "WaitZone"; case 9: return "CameraCutWaitZone";
    case 0xA: return "Loading?"; case 0x10: return "FrontEnd"; case 0x11: return "LevelSelect"; case 0x17: return "Loading?";
    default: return "?";
    }
}

// --------------------------------------------------------------------------------------------
// FOV v4: gameplay camera only. Hook the E8 at 0x46C0EF in XGameWnd::Render (vtable slot 18,
// 0x46C050): the only per-frame writer of the gameplay FOV into the world camera
// ([0x912784]+0x3F8) via 0x4676D0 -> EXCamera::SetViewport 0x65F961, which keeps fov (+0x18)
// and projection distance (+0x14) consistent, so projection/culling/HUD markers all follow.
// HUD (XHUDWnd+0x3F4, 1.43 deg), aux/PIP cameras, front end and cutscenes never pass here.
// Gate: world-camera identity + main camera handler invariant + not Cutscene mode + flow allow-list.
// --------------------------------------------------------------------------------------------
typedef void(__fastcall* SetVpInt_t)(void* cam, void* edx, const int* rect, float fovRad); // real: __thiscall, ret 8
static const SetVpInt_t o_SetVpInt = (SetVpInt_t)0x004676D0;

static bool FlowAllowsWiden(int f) { return f == 3 || f == 4 || f == 5 || f == 8 || f == 9; }

static bool IsHandlerDrivenWorldCam(DWORD cam) {
    DWORD gw = Rd(0x00912784); // XGameWnd*
    if (!gw || Rd(gw) != 0x006F922C) return false;
    if (cam != gw + 0x3F8 || Rd(cam) != 0x007225E8) return false; // embedded EXCamera
    if (Rd(0x00915738) != 0x0070A500) return false;                 // static XCameraManager
    DWORD item = Rd(0x00915750);
    DWORD h = item ? Rd(item + 0x144) : 0;                           // GetCameraHandler 0x515BA0
    if (!h || Rd(h) != 0x0070B7EC) return false;                     // XItemHandler_CameraX
    if (Rd(h + 0x480) != cam) return false;
    DWORD mode = Rd(h + 0x4B4);
    if (!mode || Rd(mode + 8) == 0x44110003) return false;          // XCameraMode_Cutscene
    return true;
}

static void __fastcall Hook_GameplaySetVp(void* cam, void* edx, const int* rect, float fovRad) {
    float out = fovRad;
    if (VrRenderCullFov((DWORD)cam, fovRad, &out)) { // [VR] stereo: culling fov covering both eyes (FOVScale not applied)
        o_SetVpInt(cam, edx, rect, out);
        return;
    }
    int flow = -2;
    bool world = false;
    const float k = g_cfg.fovScale;
    if (k != 1.0f && fovRad > 0.05f && fovRad < 2.5f) {
        world = IsHandlerDrivenWorldCam((DWORD)cam);
        flow = GameFlowId();
        if (world && FlowAllowsWiden(flow)) {
            float w = 2.0f * atanf(tanf(0.5f * fovRad) * k);
            if (w > 0.05f && w < 2.8f) out = w;
        }
    }
    static int lastFlow = -99, lastWorld = -1;
    static float lastDeg = -1.0f;
    float deg = fovRad * 57.29578f;
    if (flow != lastFlow || (int)world != lastWorld || fabsf(deg - lastDeg) > 2.0f) {
        Log("fov: flow=%d(%s) world=%d camFOV=%.2f deg -> %.2f deg", flow, FlowName(flow), (int)world, deg, out * 57.29578f);
        lastFlow = flow; lastWorld = (int)world; lastDeg = deg;
    }
    o_SetVpInt(cam, edx, rect, out);
}

static bool g_fovHooked = false;

static bool PatchFovSite() {
    BYTE* site = (BYTE*)0x0046C0EF;
    DWORD old;
    if (!VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) { Log("fov: VirtualProtect failed"); return false; }
    InterlockedExchange((volatile LONG*)(site + 1), (LONG)((DWORD)&Hook_GameplaySetVp - 0x0046C0F4));
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    g_fovHooked = true;
    return true;
}

static bool g_fovHookByVr = false; // [VR] the hook is in place for the stereo culling fov only

// [VR] put the stock call 0x4676D0 back at 0x46C0EF when it holds Hook_GameplaySetVp
static bool UnpatchFovSite() {
    BYTE* site = (BYTE*)0x0046C0EF;
    if (site[0] != 0xE8 || *(LONG*)(site + 1) != (LONG)((DWORD)&Hook_GameplaySetVp - 0x0046C0F4)) return false;
    DWORD old;
    if (!VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(site + 1), (LONG)(0x004676D0 - 0x0046C0F4));
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    g_fovHooked = false;
    return true;
}

static void InstallGameplayFov() {
    static bool done = false;
    if (done) return;
    done = true;
    if (g_cfg.fovScale == 1.0f) { Log("fov: FOVScale=1.0, gameplay FOV hook not installed"); return; }
    if (!IsKnownBuild()) return;
    if (!PatchFovSite()) return;
    Log("fov: gameplay-only FOV hook installed at 0x46C0EF (FOVScale=%.3f)", g_cfg.fovScale);
}

// --------------------------------------------------------------------------------------------
// New Game start map override: 0x5EEA60 = push 0x12; mov [0x9125F8], <map>; mov [0x9125FC], <entrance>; ...
// --------------------------------------------------------------------------------------------
static bool g_newGamePatched = false;

static void ApplyNewGameOverride() {
    static bool done = false;
    if (done || !g_cfg.newGameMap) return;
    done = true;
    if (!IsKnownBuild() || !BytesAt(0x005EEA60, "6A 12 C7 05 F8 25 91 00 5D 00 01 01 C7 05 FC 25 91 00 01 00 00 00")) {
        Log("newgame: New Game code not recognised, override skipped");
        return;
    }
    DWORD old;
    if (!VirtualProtect((void*)0x005EEA68, 16, PAGE_EXECUTE_READWRITE, &old)) return;
    *(DWORD*)0x005EEA68 = g_cfg.newGameMap;
    *(DWORD*)0x005EEA72 = g_cfg.newGameEntrance ? g_cfg.newGameEntrance : 1;
    VirtualProtect((void*)0x005EEA68, 16, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x005EEA60, 0x23);
    g_newGamePatched = true;
    Log("newgame: New Game now starts in 0x%08X entrance %u", g_cfg.newGameMap, *(DWORD*)0x005EEA72);
}

// Hidden Level Select as an EXTRA main-menu button (Credits stays), plus (v9.4) the same button in the Pause Menu and the
// developers' test levels in its list: proxy_levelselect.cpp. v9.4 replaced the v6 LevelSelectButtonStub at 0x5EEC32 with
// LsMainBtnThunk at the same site and guards (the button now carries the engine's visibility binding, so the key shows /
// hides it live after the one build per launch).

// --------------------------------------------------------------------------------------------
// HUD safe area. The HUD is a widget tree (XWidget: +0x04 flags, bit 1 = rect relative to parent;
// +0x34 parent; +0x4C rect x,y,w,h). XWidget::GetRect 0x5C3AB0 (thiscall this, float out[4]; ret 4;
// returns out) recurses up to the root XWContainer [[0x915A54]+0x3F0], whose rect is the screen.
// Every HUD view embeds a (0,0,1,1) container under the root; full-screen overlays (Mooch frame,
// low-health vignette, menu backdrops) are XWIcon/XWPane drawables at (0,0,1,1).
// The stock PC root is the full screen, so edge widgets (health, gadget wheel) run off it.
// Hook: during gameplay flows the root rect is inset by (1-HUDScale)/2 per side (console-style
// title-safe area); in other flows by (1-MenuScale)/2. Exceptions that get the STOCK rect:
//   - full-screen drawables (every rect up to the root is relative (0,0,1,1)),
//   - the per-frame viewport sync in XHUDWnd::Update 0x5C1D60 (return address 0x5C1D7F), so the
//     HUD viewport stays full-screen (no clipping, no double scaling).
// Verified live 2026-11-09 by poking the root rect + disabling the sync: in-game HUD fits.
// --------------------------------------------------------------------------------------------
static const DWORD kVtXWIcon = 0x007185C4, kVtXWPane = 0x007186B4, kVtXWScript = 0x007187F4;
static const DWORD kXWViewPortAdjust = 0x005C9BD0; // XWViewPort vt[9]: child rect -= GetRect(viewport).xy
static int g_hudBypass = 0;

static __declspec(naked) void Tramp_GetRect() {
    __asm {
        sub esp, 0x10       // original 0x5C3AB0 prologue (6 bytes)
        push esi
        mov esi, ecx
        mov eax, 0x005C3AB6 // eax is free here: the original overwrites it before reading
        jmp eax
    }
}
typedef float*(__fastcall* GetRect_t)(void* w, void* edx, float* out); // real: __thiscall, ret 4
static const GetRect_t o_GetRect = (GetRect_t)&Tramp_GetRect;

static float* StockRect(void* w, float* out) {
    ++g_hudBypass;
    float* r = o_GetRect(w, 0, out);
    --g_hudBypass;
    return r;
}

// Full-screen art (Mooch frame: XWScript flags 5 (0,0,1,1); loading backdrop: XWScript at 101%;
// low-health vignette: XWIcon (0,0,1,1)): a graphic widget at >= 99% of its parent whose STOCK
// rect covers the whole screen keeps the stock rect (verified from the v7.1 HudTreeLog, 2026-11-09).
static bool IsOverlayCandidate(DWORD w) {
    DWORD vt = Rd(w);
    if (vt != kVtXWIcon && vt != kVtXWPane && vt != kVtXWScript) return false;
    const float* r = (const float*)(w + 0x4C);
    return r[2] >= 0.99f && r[3] >= 0.99f;
}

static bool CoversScreen(const float* o) {
    DWORD vc = Rd(0x0099B5EC);
    if (!vc) return false;
    const float W = (float)*(const WORD*)(vc + 0x0A), H = (float)*(const WORD*)(vc + 0x0C);
    return W > 0 && H > 0 && o[0] <= 2.0f && o[1] <= 2.0f && o[0] + o[2] >= W - 2.0f && o[1] + o[3] >= H - 2.0f;
}

static void LogOverlayOnce(DWORD w) {
    static DWORD seen[32];
    static int n = 0;
    for (int i = 0; i < n; ++i) if (seen[i] == w) return;
    if (n >= 32) return;
    seen[n++] = w;
    DWORD p = Rd(w + 0x34);
    const DWORD vt = Rd(w);
    Log("hud: full-screen %s 0x%08X (parent 0x%08X vt 0x%08X) kept at stock size",
        vt == kVtXWIcon ? "XWIcon" : vt == kVtXWPane ? "XWPane" : "XWScript", w, p, p ? Rd(p) : 0);
}

// Debug: [Debug] HudTreeLog=1 logs every HUD widget the first time GetRect lays it out, and again
// (up to 4 times) when its relative rect changes (slide-in animations), with the caller address.
struct HudSeen { DWORD w; float rx, ry, rw, rh; int n; };
static HudSeen g_hudSeen[8192];
static int g_hudTreeLines = 0;

static void HudTreeLog(DWORD w, const float* out, DWORD ret) {
    if (g_hudTreeLines >= 30000 || !w) return;
    const float* rel = (const float*)(w + 0x4C);
    DWORD i = (w >> 3) & 8191;
    for (int probe = 0; probe < 8192; ++probe, i = (i + 1) & 8191) {
        HudSeen& s = g_hudSeen[i];
        if (s.w == w) {
            if (s.n >= 4 || (fabsf(s.rx - rel[0]) < 0.02f && fabsf(s.ry - rel[1]) < 0.02f &&
                             fabsf(s.rw - rel[2]) < 0.02f && fabsf(s.rh - rel[3]) < 0.02f)) return;
            break;
        }
        if (s.w == 0) { s.w = w; s.n = 0; break; }
    }
    if (g_hudSeen[i].w != w) return; // table full
    HudSeen& s = g_hudSeen[i];
    s.rx = rel[0]; s.ry = rel[1]; s.rw = rel[2]; s.rh = rel[3]; ++s.n;
    ++g_hudTreeLines;
    const BYTE* al = (const BYTE*)(w + 0x48);
    Log("hudtree: w=%08X vt=%08X fl=%08X rel=(%.4f,%.4f,%.4f,%.4f) al=%02X,%02X,%02X par=%08X ret=%08X out=(%.1f,%.1f,%.1f,%.1f) flow=%d",
        w, Rd(w), Rd(w + 4), rel[0], rel[1], rel[2], rel[3], al[0], al[1], al[2], Rd(w + 0x34), ret,
        out[0], out[1], out[2], out[3], GameFlowId());
}

static float HudInsetScale() {
    int f = GameFlowId();
    // Game, Cutscene (not 5/8: teleport loading screens are full-screen art). Flow 4 (Pause) is also
    // used for the frozen Saberlizer scan readout: there the HUD menu manager [0x915A84] (vt 0x71ACCC)
    // still has menu 1 (in-game HUD) at +0x44, while the real pause menu is 5 (verified live 2026-11-09).
    // (v8.1 change, user-confirmed; merged into v9 by the GPigMAN review.)
    const DWORD mgr = Rd(0x00915A84);
    const int menu = (mgr && Rd(mgr) == 0x0071ACCC) ? (int)Rd(mgr + 0x44) : -1;
    bool play = f == 3 || f == 6 || (f == 4 && menu == 1);
    return play ? g_cfg.hudScale : g_cfg.menuScale;
}

static float* GetRectImpl(void* w, void* edx, float* out, DWORD ret) {
    if (g_hudBypass) return o_GetRect(w, edx, out);
    const float k = HudInsetScale();
    if (k == 1.0f) return o_GetRect(w, edx, out);
    // Window sync (XHUDWnd and every XWViewPort window): keep windows at their stock rect so nothing
    // is clipped at the safe-area edge or scaled twice.
    if (ret == 0x005C1D7F) return StockRect(w, out);
    if (IsOverlayCandidate((DWORD)w)) {
        float st[4];
        StockRect(w, st);
        if (CoversScreen(st)) { LogOverlayOnce((DWORD)w); memcpy(out, st, sizeof(st)); return out; }
    }
    float* r = o_GetRect(w, edx, out);
    const DWORD par = Rd((DWORD)w + 0x34);
    DWORD hud = Rd(0x00915A54);
    if (hud && (DWORD)w == Rd(hud + 0x3F0) && par == 0) {
        const float m = 0.5f * (1.0f - k);
        r[0] += r[2] * m; r[1] += r[3] * m; r[2] *= k; r[3] *= k;
    } else if (par && Rd(Rd(par) + 0x24) == kXWViewPortAdjust) {
        // Children of a viewport are local to GetRect(viewport) (inset), but the viewport's window is
        // kept at its stock rect: add back the difference so they land on the safe-area layout.
        float vi[4], vs[4];
        ((GetRect_t)0x005C3AB0)((void*)par, 0, vi); // same (hooked) call AdjustChildRect made: inset
        StockRect((void*)par, vs);
        r[0] += vi[0] - vs[0];
        r[1] += vi[1] - vs[1];
    }
    return r;
}

static float* __fastcall Hook_GetRect(void* w, void* edx, float* out) {
    const DWORD ret = (DWORD)_ReturnAddress();
    const bool top = g_hudBypass == 0;
    float* r = GetRectImpl(w, edx, out, ret);
    if (g_cfg.hudTreeLog && top) HudTreeLog((DWORD)w, r, ret);
    return r;
}

static bool g_hudHooked = false;

static bool HudSiteOk() {
    return IsKnownBuild() && BytesAt(0x005C3AB0, "83 EC 10 56 8B F1 D9 46 4C 57 8B 7C 24 1C D9 1F") &&
           BytesAt(0x005C1D7A, "E8 31 1D 00 00") && Rd(0x00718534) != 0 && Rd(kVtXWIcon) != 0 && Rd(kVtXWPane) != 0;
}

static void InstallHudSafeArea() {
    static bool done = false;
    if (done) return;
    done = true;
    if (g_cfg.hudScale == 1.0f && g_cfg.menuScale == 1.0f && !g_cfg.hudTreeLog) { Log("hud: HUDScale=MenuScale=1.0, safe-area hook not installed"); return; }
    if (!HudSiteOk()) {
        Log("hud: GetRect code not recognised, safe-area hook skipped");
        return;
    }
    BYTE patch[5] = { 0xE9 };
    *(LONG*)(patch + 1) = (LONG)((DWORD)&Hook_GetRect - (0x005C3AB0 + 5));
    DWORD old;
    if (!VirtualProtect((void*)0x005C3AB0, 5, PAGE_EXECUTE_READWRITE, &old)) { Log("hud: VirtualProtect failed"); return; }
    memcpy((void*)0x005C3AB0, patch, 5); // runs on the game thread (CreateDevice), HUD not ticking
    VirtualProtect((void*)0x005C3AB0, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x005C3AB0, 5);
    g_hudHooked = true;
    Log("hud: safe-area hook installed at 0x5C3AB0 (HUDScale=%.3f in gameplay, MenuScale=%.3f elsewhere)",
        g_cfg.hudScale, g_cfg.menuScale);
}

// --------------------------------------------------------------------------------------------
// Level / game-flow logger (read-only polling thread).
//   0x9125EC/0x9125F0: target map + entrance written by TR_LoadLevel (action 0x4428B0)
//   0x9125F8/0x9125FC: map + entrance used by New Game (0x5EEA60) and the loader
// --------------------------------------------------------------------------------------------
struct MapRow { DWORD h; const char* n; };
static const MapRow kMaps[] = { // campaign order (same names as the v4 switch)
    {0x0101005D, "m_00 BIO Training"}, {0x01010020, "m_01 Saber Mansion"},
    {0x01010028, "m_02a Exfiltration"}, {0x01010029, "m_02b Basement"},
    {0x0101002A, "m_02c Design Offices"}, {0x0101002B, "m_02d Saberling Offices"},
    {0x0101002C, "m_02e Computer Center"}, {0x0101003A, "m_rdv1 Maintenance Tunnel"},
    {0x0101002D, "m_03a Packing & Shipping"}, {0x0101005F, "m_03a_pt2 Packing & Shipping"},
    {0x0101002E, "m_03b Assembly Lines"}, {0x0101005E, "m_03b_pt2 Shipping"},
    {0x01010031, "m_03e Machine Processing"}, {0x0101002F, "m_03c Chip Manufacturing"},
    {0x01010030, "m_03d Power Generator"}, {0x01010049, "m_rdv2 Maintenance Tunnel 2"},
    {0x01010034, "m_04a FBI HQ"}, {0x01010035, "m_04b FBI Forensics"},
    {0x01010058, "m_04b_pt2 Courtyard"}, {0x01010036, "m_04c FBI Computer Labs"},
    {0x01010037, "m_04d FBI Armory"}, {0x01010038, "m_04e FBI Rooftop"},
    {0x01010045, "m_05a Satellite Basement"}, {0x01010046, "m_05b Satellite Security"},
    {0x01010048, "m_05d Satellite Control"}, {0x01010047, "m_05c Satellite Dish"},
    {0x01010016, "m_06 Inside Clusterstorm"},
};
static const int kMapCount = (int)(sizeof(kMaps) / sizeof(kMaps[0]));

// ---- v9.5 misc begin ---- campaign labels carry the map file id (m_03a ...); every other msc_leveld row is named by the
// cache of proxy_mapnames.cpp (engine name text, any thread); "?" = a hash that is in neither
const char* ProxyMapCampaignLabel(DWORD h) {
    for (int i = 0; i < kMapCount; i++)
        if (kMaps[i].h == h) return kMaps[i].n;
    return NULL;
}
bool ProxyMapIsCampaign(DWORD h) { return ProxyMapCampaignLabel(h) != NULL; }
const char* MapName(DWORD h) {
    if (h == 0) return "-";
    if (const char* n = ProxyMapCampaignLabel(h)) return n;
    if (const char* n = ProxyMapCacheLabel(h)) return n;
    return "?";
}
// ---- v9.5 misc end ----
int ProxyMapCount() { return kMapCount; }
DWORD ProxyMapHash(int i) { return (i >= 0 && i < kMapCount) ? kMaps[i].h : 0; }
const char* ProxyMapLabel(int i) { return (i >= 0 && i < kMapCount) ? kMaps[i].n : "?"; }

static DWORD WINAPI LevelLoggerThread(LPVOID) {
    DWORD pReq = 0xFFFFFFFF, pReqE = 0xFFFFFFFF, pMap = 0xFFFFFFFF, pMapE = 0xFFFFFFFF;
    int pFlow = -99;
    for (;;) {
        DWORD req = Rd(0x009125EC), reqE = Rd(0x009125F0), map = Rd(0x009125F8), mapE = Rd(0x009125FC);
        int flow = GameFlowId();
        const bool on = g_cfg.logLevels != 0; // v9.1: the settings panel can switch it off/on live
        if (req != pReq || reqE != pReqE) {
            if (on) Log("level: TR_LoadLevel request -> 0x%08X (%s) entrance %u", req, MapName(req), reqE);
            pReq = req; pReqE = reqE;
        }
        if (map != pMap || mapE != pMapE) { // v9.4: a non-campaign map (Level Select [DEV] row) gets the save warning
            if (on) Log("level: load slot -> 0x%08X (%s) entrance %u%s", map, MapName(map), mapE,
                        ((map >> 24) == 0x01 && !ProxyMapIsCampaign(map)) ? " (dev map: not a campaign level; don't save here)" : ""); // v9.5 misc: not "name is ?" (dev maps have names)
            pMap = map; pMapE = mapE;
        }
        if (flow != pFlow) {
            if (on) Log("flow: %d (%s)", flow, FlowName(flow));
            pFlow = flow;
        }
        Sleep(50);
    }
}

static volatile LONG g_levelThread = 0;

static void StartLevelLogger() {
    static bool done = false;
    if (done || !g_cfg.logLevels) return;
    done = true;
    if (!IsKnownBuild()) return;
    if (InterlockedExchange(&g_levelThread, 1)) return;
    HANDLE h = CreateThread(NULL, 0, LevelLoggerThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
    Log("level: logger thread started");
}

// --------------------------------------------------------------------------------------------
// 120 fps timing fixes (research workflow gforce-120fps-hud-re, adversarially verified 2026-11-09).
// The live limiter 0x6140FD runs one update per tick at an adaptive rate (15..[0x90C290]) and reports
// the rate via 0x60B137(rate) (cdecl). Everything below falls back to EXACT stock values at <= 60 Hz.
//  a) per-tick rate hook: rel32 of the two calls to 0x60B137 (0x6141B0 hitch reset, 0x6142D5 per tick)
//  b) gamescript line budget: RunProc 0x40D7B0 loads 5 lines/tick (movsx ebx,[proc+0xF4] at 0x40D7FD);
//     scaled to 300 lines/s (2/3 alternating at 120 Hz). Fixes wait-free WHILE ramps running 2x fast.
//  c) animscript event lengths divided by the TARGET fps ([0x90C290]) -> constant 60 ([0x90C284]).
//  d) XEnemyMoveVerticalMode_Move smoothing k=0.5 per tick -> 1-0.5^(60/rate).
//  e) (v8.3) limiter hitch threshold imm8 at 0x614152 = HitchPeriods (0 = auto 3*FPSLimit/60).
// Merged unchanged from the deployed v8.2/v8.3 (build-v82/d3d9proxy_v83.cpp) into v9.1. v9.1 additions for
// the GPigMAN settings panel only: g_timingOn (off = exact stock values: budget 5, k 0.5, animscript
// lengths / [0x90C290], hitch N 3) and a first live enable that installs the same patches from the game's
// main thread (none of the patched instructions can be mid-execution there; see ProxyApplyFixTiming).
// The GPigMAN TICK hook (rel32 at 0x458A3A) and every GPigMAN signature are elsewhere: no overlap.
// --------------------------------------------------------------------------------------------
typedef void(__cdecl* SetRate_t)(int rate);
static const SetRate_t o_SetRate = (SetRate_t)0x0060B137;
static volatile LONG g_scriptBudget = 5;
static LONG g_budgetAcc = 0;
__declspec(align(8)) static double g_kVert = 0.5;
static DWORD g_runProcLoop = 0x0040D804;
static volatile LONG g_timingOn = 0;   // v9.1: 1 while the installed fixes are active
static bool g_tCoreDone = false, g_tRate = false, g_tBudget = false, g_tAnim = false, g_tVert = false, g_tHitchSite = false;
static UINT g_hitchNow = 3;

static void OnRateTick(int rate) {
    ProxyPhysOnRate(rate, g_timingOn != 0); // v9.3b physics R1-R6 gates (FixTiming on and rate > 60), every tick
    if (rate <= 60 || !g_timingOn) { g_scriptBudget = 5; g_budgetAcc = 0; g_kVert = 0.5; return; }
    g_budgetAcc += 5 * 60;
    LONG n = g_budgetAcc / rate;
    g_budgetAcc -= n * rate;
    g_scriptBudget = n < 1 ? 1 : (n > 5 ? 5 : n); // never 0: RunProc's `sub ebx,1; ... ja` would wrap
    g_kVert = 1.0 - pow(0.5, 60.0 / (double)rate);
}
static void __cdecl Hook_SetRate(int rate) { o_SetRate(rate); OnRateTick(rate); }

static __declspec(naked) void Cave_ScriptBudget() { // esi = proc in, ebx = budget out, esp unchanged
    __asm {
        movsx ebx, byte ptr [esi + 0xF4]   // original instruction
        cmp ebx, 5                         // rescale only the stock budget
        jne keep
        mov ebx, dword ptr [g_scriptBudget]
    keep:
        jmp dword ptr [g_runProcLoop]      // 0x40D804 loop head
    }
}

static bool PatchRel32Call(DWORD site, const void* target) {
    DWORD old;
    if (!VirtualProtect((void*)(site + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(site + 1), (LONG)((DWORD)target - (site + 5)));
    VirtualProtect((void*)(site + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}
static bool PatchDword(DWORD addr, DWORD value) {
    DWORD old;
    if (!VirtualProtect((void*)addr, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)addr, (LONG)value);
    VirtualProtect((void*)addr, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, 4);
    return true;
}

static UINT HitchTarget() { // v8.3 rule
    UINT n = g_cfg.hitchPeriods;
    if (n == 0) { const UINT fps = (g_cfg.fpsLimit && g_cfg.fpsAddr) ? g_cfg.fpsLimit : 60; n = (3 * fps + 30) / 60; }
    if (n < 3) n = 3;
    if (n > 60) n = 60;
    return n;
}
static bool WriteHitch(UINT n) {
    DWORD old;
    if (!VirtualProtect((void*)0x00614152, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
    *(volatile BYTE*)0x00614152 = (BYTE)n;
    VirtualProtect((void*)0x00614152, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)0x0061414F, 11);
    g_hitchNow = n;
    return true;
}

static void InstallTimingCore() { // the v8.3 InstallTimingFixes body (after its FixTiming/IsKnownBuild checks)
    if (g_tCoreDone) return;
    g_tCoreDone = true;
    // a) rate hook (foundation for b and d)
    bool rateOk = BytesAt(0x006141B0, "E8 82 6F FF FF 59 C6 46 7E 00") && BytesAt(0x006142D5, "E8 5D 6E FF FF 59 5F 5E B0 01") &&
                  BytesAt(0x0060B137, "55 8B EC 8B 45 08 85 C0 89 45 08 DB 45 08 A3 94 C2 90 00");
    // v9.1 review: explicit casts (same code as v8.3; the implicit function-pointer -> void* conversion is an MSVC
    // extension that /permissive- or a non-MSVC syntax check rejects)
    if (rateOk && PatchRel32Call(0x006141B0, (const void*)&Hook_SetRate) && PatchRel32Call(0x006142D5, (const void*)&Hook_SetRate))
        Log("timing: per-tick rate hook installed (0x6141B0, 0x6142D5)");
    else { Log("timing: rate hook sites not recognised, script/vertical-move fixes skipped"); rateOk = false; }
    g_tRate = rateOk;
    // b) gamescript line budget cave
    if (rateOk && BytesAt(0x0040D7FC, "53 0F BE 9E F4 00 00 00 6A 00 56 8D 4C 24 18 51 8B CF E8 3D 3D FF FF") &&
        BytesAt(0x0040D826, "83 EB 01 3C 15 74 0C 3C F8 74 04 85 DB 77 CF")) {
        BYTE patch[7] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90 };
        *(LONG*)(patch + 1) = (LONG)((DWORD)&Cave_ScriptBudget - (0x0040D7FD + 5));
        DWORD old;
        if (VirtualProtect((void*)0x0040D7FD, 7, PAGE_EXECUTE_READWRITE, &old)) {
            memcpy((void*)0x0040D7FD, patch, 7); // game thread at CreateDevice; RunProc not running
            VirtualProtect((void*)0x0040D7FD, 7, old, &old);
            FlushInstructionCache(GetCurrentProcess(), (void*)0x0040D7FD, 7);
            g_tBudget = true;
            Log("timing: gamescript line budget scaled to 300 lines/s (cave at 0x40D7FD)");
        }
    } else if (rateOk) Log("timing: RunProc budget site not recognised, skipped");
    // c) animscript event lengths: target fps -> constant 60
    if (Rd(0x0090C284) == 60 && BytesAt(0x0045A801, "DB 05 90 C2 90 00") && BytesAt(0x0045A7F5, "8B 15 90 C2 90 00") &&
        BytesAt(0x0045A2BC, "F7 35 90 C2 90 00") && BytesAt(0x0045A2EC, "F7 35 90 C2 90 00")) {
        bool ok = PatchDword(0x0045A803, 0x0090C284) && PatchDword(0x0045A7F7, 0x0090C284) &&
                  PatchDword(0x0045A2BE, 0x0090C284) && PatchDword(0x0045A2EE, 0x0090C284);
        g_tAnim = ok;
        Log("timing: animscript slow-motion/audio event lengths use constant 60 (%s)", ok ? "ok" : "FAILED");
    } else Log("timing: animscript event length sites not recognised, skipped");
    // d) enemy vertical-move smoother
    if (rateOk && BytesAt(0x0050A63C, "F2 0F 59 0D 08 27 6F 00") && Rd(0x00708B10) == 0x0050A600) {
        if (PatchDword(0x0050A640, (DWORD)&g_kVert)) { g_tVert = true; Log("timing: enemy vertical-move smoothing made frame-rate independent"); }
    } else if (rateOk) Log("timing: vertical-move site not recognised, skipped");
    // e) hitch threshold: the adaptive limiter drops to 15 Hz (and climbs back ~2 s) after a hitch longer
    //    than N periods: push imm8 at 0x614152 into _allmul(period, N). Stock N=3 = 50 ms at 60 Hz but
    //    only 25 ms at 120 Hz; auto N = 3*FPSLimit/60 keeps the stock 50 ms.
    if (BytesAt(0x0061414F, "6A 00 6A 03 52 50 E8 D6 64 0A 00")) {
        g_tHitchSite = true;
        UINT n = HitchTarget();
        if (n != 3) WriteHitch(n);
        Log("timing: limiter hitch reset after %u frame periods (stock 3)", n);
    } else Log("timing: hitch threshold site not recognised, skipped");
    InterlockedExchange(&g_timingOn, 1);
}

static void InstallTimingFixes() {
    static bool done = false;
    if (done) return;
    done = true;
    if (!g_cfg.fixTiming) { Log("timing: FixTiming=0, 120 fps timing fixes not installed"); return; }
    if (!IsKnownBuild()) return;
    InstallTimingCore();
}

// --------------------------------------------------------------------------------------------
// v9.1 live appliers for the GPigMAN master settings panel (gpig_settings.cpp). They run on the game's
// main thread only (overlay UI in EndScene/Present): every patched site below executes on that thread too,
// so none can be mid-execution while it is rewritten; multi-byte code rewrites are atomic regardless.
// Every site is re-checked (BytesAt / current rel32 destination) before it is touched.
// --------------------------------------------------------------------------------------------
static DWORD g_devTid = 0; // thread that created the device = the game's main thread (set in Hook_CreateDevice)

static bool OnMainThreadOnly() { return g_devTid && GetCurrentThreadId() == g_devTid; }
bool ProxyOnMainThread() { return OnMainThreadOnly(); } // v9.3b: for the live appliers in proxy_phys.cpp

// [VR] the VR limiter (gpig_vr_loop.cpp) sets each XR frame's tick rate through the same path as the stock limiter's two
// 0x60B137 calls: the game's rate setter plus the timing fixes' per-tick gates (OnRateTick). Needs the rate hook
// (InstallTimingCore, [Display] FixTiming).
bool ProxySetRate(int rate) {
    if (!g_tRate || !OnMainThreadOnly()) return false;
    Hook_SetRate(rate);
    return true;
}
const char* ProxyVrRateWhy() {
    if (!g_tRate) return "the timing rate hook is not installed: [Display] FixTiming=1 (or turned on in Settings) is needed for VR pacing";
    return NULL;
}

const char* ProxyApplyFovScale(float k) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (!(k >= 0.5f && k <= 2.0f)) return "out of range (0.5 .. 2.0)";
    g_cfg.fovScale = k; // Hook_GameplaySetVp reads it every frame
    if (k == 1.0f || g_fovHooked) return NULL;
    if (!IsKnownBuild()) return "build not recognised";
    if (!BytesAt(0x0046C0EF, "E8 DC B5 FF FF")) return "call site 0x46C0EF not as expected";
    if (!PatchFovSite()) return "VirtualProtect failed";
    Log("fov: gameplay-only FOV hook installed live at 0x46C0EF (FOVScale=%.3f)", k);
    return NULL;
}

const char* ProxyVrFovHook(bool on) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (on) {
        if (g_fovHooked) return NULL;
        if (!IsKnownBuild()) return "build not recognised";
        if (!BytesAt(0x0046C0EF, "E8 DC B5 FF FF")) return "call site 0x46C0EF not as expected";
        if (!PatchFovSite()) return "VirtualProtect failed";
        g_fovHookByVr = true;
        Log("fov: gameplay FOV hook installed at 0x46C0EF for the VR stereo culling fov");
        return NULL;
    }
    if (!g_fovHooked || !g_fovHookByVr) return NULL;
    if (g_cfg.fovScale != 1.0f) { g_fovHookByVr = false; return NULL; } // FOVScale uses it: it stays
    g_fovHookByVr = false;
    if (!UnpatchFovSite()) return "call site 0x46C0EF holds other bytes";
    Log("fov: stock call back at 0x46C0EF (VR stereo off, FOVScale=1.0)");
    return NULL;
}

const char* ProxyApplyHudScales(float hud, float menu, UINT treeLog) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (!(hud >= 0.5f && hud <= 1.0f) || !(menu >= 0.5f && menu <= 1.0f)) return "out of range (0.5 .. 1.0)";
    g_cfg.hudScale = hud; g_cfg.menuScale = menu; g_cfg.hudTreeLog = treeLog ? 1 : 0; // read per GetRect call
    if (g_hudHooked || (hud == 1.0f && menu == 1.0f && !treeLog)) return NULL;
    if (!HudSiteOk()) return "GetRect code not recognised";
    // 0x5C3AB0 is 16-byte aligned: swap the first 8 bytes atomically (E9 rel32 + original bytes 5..7).
    volatile LONGLONG* p = (volatile LONGLONG*)0x005C3AB0;
    LONGLONG oldv = *p;
    BYTE nb[8];
    memcpy(nb, (const void*)&oldv, 8);
    nb[0] = 0xE9;
    *(LONG*)(nb + 1) = (LONG)((DWORD)&Hook_GetRect - (0x005C3AB0 + 5));
    LONGLONG newv;
    memcpy(&newv, nb, 8);
    DWORD old;
    if (!VirtualProtect((void*)p, 8, PAGE_EXECUTE_READWRITE, &old)) return "VirtualProtect failed";
    bool ok = InterlockedCompareExchange64(p, newv, oldv) == oldv;
    VirtualProtect((void*)p, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)p, 8);
    if (!ok) return "GetRect entry changed while patching";
    g_hudHooked = true;
    Log("hud: safe-area hook installed live at 0x5C3AB0 (HUDScale=%.3f, MenuScale=%.3f)", hud, menu);
    return NULL;
}

const char* ProxyApplyHitchPeriods(UINT n) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (n > 60) return "out of range (0 = auto, 3 .. 60)";
    g_cfg.hitchPeriods = n;
    if (!g_tCoreDone || !g_timingOn) return NULL; // takes effect when FixTiming is on (stock 3 while off)
    if (!g_tHitchSite) return "hitch site 0x614152 not recognised";
    UINT t = HitchTarget();
    if (t != g_hitchNow && !WriteHitch(t)) return "VirtualProtect failed";
    Log("timing: limiter hitch reset after %u frame periods (live)", g_hitchNow);
    return NULL;
}

const char* ProxyApplyFixTiming(UINT on) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    g_cfg.fixTiming = on ? 1 : 0;
    if (!g_tCoreDone) {
        if (!on) return NULL; // never installed: the game is already stock
        if (!IsKnownBuild()) return "build not recognised";
        InstallTimingCore(); // same checks and patches as at startup
        Log("timing: 120 fps timing fixes installed live (settings panel)");
        return (g_tRate || g_tAnim || g_tHitchSite) ? NULL : "timing sites not recognised";
    }
    InterlockedExchange(&g_timingOn, on ? 1 : 0); // OnRateTick falls back to stock values next tick
    bool animOk = true;
    if (g_tAnim) {
        static const DWORD sites[4] = {0x0045A803, 0x0045A7F7, 0x0045A2BE, 0x0045A2EE};
        const DWORD v = on ? 0x0090C284 : 0x0090C290;
        for (int i = 0; i < 4; i++) {
            DWORD cur = Rd(sites[i]);
            if (cur != 0x0090C284 && cur != 0x0090C290) { animOk = false; continue; }
            if (cur != v && !PatchDword(sites[i], v)) animOk = false;
        }
    }
    if (g_tHitchSite) WriteHitch(on ? HitchTarget() : 3);
    Log("timing: 120 fps timing fixes switched %s live (animscript lengths %s, hitch N %u)", on ? "ON" : "OFF (stock)",
        g_tAnim ? (animOk ? (on ? "/60" : "/target") : "UNEXPECTED BYTES") : "n/a", g_hitchNow);
    return animOk ? NULL : "animscript sites changed unexpectedly";
}

const char* ProxyApplyFpsLimit(UINT fps) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (fps && (fps < 30 || fps > 360)) return "out of range (30 .. 360, 0 = stock 60)";
    if (!g_cfg.fpsAddr) return "FPSLimitAddr is not pinned in gforce_fix.ini";
    Range text = Section(".text"), data = Section(".data");
    if (!text.lo || !InRange(data, g_cfg.fpsAddr, 4)) return "FPSLimitAddr is not inside .data";
    if (!g_fpsSitesKnown) { // the startup patch did not run (FPSLimit was 0): the initializers still hold 60
        for (BYTE* p = text.lo; p + 10 <= text.hi; p++)
            if (p[0] == 0xC7 && p[1] == 0x05 && *(DWORD*)(p + 2) == g_cfg.fpsAddr && *(DWORD*)(p + 6) == 60 && g_fpsSiteN < 16)
                g_fpsSites[g_fpsSiteN++] = (DWORD)(p + 6);
        g_fpsSitesKnown = true;
    }
    const UINT v = fps ? fps : 60;
    int n = 0;
    for (int i = 0; i < g_fpsSiteN; i++) {
        const BYTE* ins = (const BYTE*)(g_fpsSites[i] - 6);
        if (ins[0] != 0xC7 || ins[1] != 0x05 || *(const DWORD*)(ins + 2) != g_cfg.fpsAddr) continue;
        if (PatchDword(g_fpsSites[i], v)) n++;
    }
    DWORD before = Rd(g_cfg.fpsAddr);
    *(volatile DWORD*)g_cfg.fpsAddr = v;
    g_cfg.fpsLimit = fps;
    Log("fps: limiter [0x%08X] %u -> %u live, %d initializer(s) patched", g_cfg.fpsAddr, before, v, n);
    if (g_tCoreDone && g_timingOn && g_tHitchSite && g_cfg.hitchPeriods == 0) { // auto hitch follows the limit
        UINT t = HitchTarget();
        if (t != g_hitchNow) WriteHitch(t);
    }
    return NULL;
}

const char* ProxyApplyNewGame(DWORD map, UINT entrance) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (map && (map >> 24) != 0x01) return "not a map file hash (0x01xxxxxx)";
    if (entrance < 1 || entrance > 99) entrance = 1;
    if (!map && !g_newGamePatched) { // stock and staying stock: no code to touch
        g_cfg.newGameMap = 0;
        g_cfg.newGameEntrance = entrance;
        return NULL;
    }
    if (!IsKnownBuild()) return "build not recognised";
    const bool stock = BytesAt(0x005EEA60, "6A 12 C7 05 F8 25 91 00 5D 00 01 01 C7 05 FC 25 91 00 01 00 00 00");
    const bool shape = BytesAt(0x005EEA60, "6A 12 C7 05 F8 25 91 00") && BytesAt(0x005EEA6C, "C7 05 FC 25 91 00");
    if (!stock && !(shape && g_newGamePatched)) return "New Game code not recognised";
    const DWORD m = map ? map : 0x0101005D, e = map ? entrance : 1;
    if (!PatchDword(0x005EEA68, m) || !PatchDword(0x005EEA72, e)) return "VirtualProtect failed";
    g_cfg.newGameMap = map;
    g_cfg.newGameEntrance = entrance;
    g_newGamePatched = map != 0;
    Log("newgame: New Game now starts in 0x%08X (%s) entrance %u (live)", m, MapName(m), e);
    return NULL;
}

// v9.4: ProxyApplyLevelSelectButton / InPause / DevLevels live in proxy_levelselect.cpp (the v9.1 live retarget of
// 0x5EEC32 did nothing after the build: the menus are built once per launch).

const char* ProxyApplyLevelLog(UINT on) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    g_cfg.logLevels = on ? 1 : 0;
    if (on && !g_levelThread) {
        if (!IsKnownBuild()) return "build not recognised";
        if (!InterlockedExchange(&g_levelThread, 1)) {
            HANDLE h = CreateThread(NULL, 0, LevelLoggerThread, NULL, 0, NULL);
            if (h) CloseHandle(h);
            Log("level: logger thread started (live)");
        }
    }
    return NULL;
}

// --------------------------------------------------------------------------------------------
// v9.2 third-person camera distance (backlog B5; static RE of the
// memdump 2026-11-09). Main camera handler h = [[0x915750]+0x144] (vt 0x70B7EC); mode = [h+0x4B4], id = [mode+8].
// World eye radius R = h+0x8C8 (rig scale) * h+0x8BC (distance), formed only in the eye builder 0x52DB20
// (0x52DC67..0x52DC9D), which the handler update 0x530F20 calls at 0x5313CE. Third-derived modes cast collision
// probe 0 in 0x51A1A0 (vt+0x58) with total length [esp+0x0C] = mode+0x7C * h+0x8C8 + h+0x574; the pull-in 0x522570
// limits 0x8BC to mode+0x7C * hit fraction. Scaling BOTH the probe length (cave A') and R (cave B) by m keeps the
// stock clearance ratio, so walls still pull the camera in. Shooter-derived modes probe along the built eye.
//   cave A' 0x51A23C  D9 44 24 14 53  (fld [esp+0x14]; push ebx) -> E9 rel32, back to 0x51A241.
//                     eax = h live, flags and xmm0 dead (next xmm0 write 0x51A284; only CRT sin/cos in between).
//   cave B  0x52DC67  F3 0F 10 86 C8 08 00 00 (movss xmm0,[esi+0x8C8]) -> E9 rel32 + 3 NOPs, back to 0x52DC6F.
//                     esi = h; flags dead (next flag writer ucomiss 0x52DD32); xmm1..7 untouched (xmm4 is live).
// No branch lands inside either range (only on their first bytes: 0x51A21D, 0x52DB83, 0x52DB90), no call lies in
// them, and no dword in the image points into them (memdump scan).
// Both caves scale only for the MAIN handler and a mode whose id bit is set in the mask; m == 1.0f takes the stock
// path, so the caves are a bit-exact identity at 1.0 and are never removed. Installed at OnDeviceReady when the ini
// value is not 1.0, or live on the first non-1.0 value (main thread only: the camera update runs on it too).
// --------------------------------------------------------------------------------------------
static float g_camM = 1.0f;                    // live multiplier read by both caves
static DWORD g_camMask = kCamDistDefaultMask;  // effective mode mask read by both caves
static DWORD g_camRetA = 0x0051A241, g_camRetB = 0x0052DC6F;
static bool g_camInstalled = false, g_camRamp = false;
static char g_camWhy[96] = "";
// VR first person (ProxyCamDistVrOverride): the caves use g_camVrM with kCamDistVrMask while on
static bool g_camVrOn = false;
static float g_camVrM = 1.0f;
static const DWORD kCamDistVrMask = 0x01477E04; // 02 09 0A 0B 0C 0D 0E 10 11 12 16 18
static const BYTE kCamOrigA[5] = {0xD9, 0x44, 0x24, 0x14, 0x53};

// Gate (both caves, ecx = handler, ecx/edx free, flags dead): main handler [[0x915750]+0x144] == ecx,
// mode = [ecx+0x4B4], id = [mode+8] = 0x441100nn with n <= 31 and bit n set in g_camMask.
static __declspec(naked) void Cave_CamDistA() { // 0x51A23C: scale the total probe length [esp+0x0C]
    __asm {
        cmp dword ptr [g_camM], 0x3F800000   // m == 1.0f: stock path
        je a_stock
        push ecx
        push edx
        mov ecx, eax                         // h ([mode+0x14], loaded at 0x51A1A9 / 0x51A1D3)
        mov edx, 0x00915750                  // XCameraManager main item slot
        mov edx, dword ptr [edx]
        test edx, edx
        jz a_skip
        cmp ecx, dword ptr [edx + 0x144]     // main handler only (GetCameraHandler 0x515BA0)
        jne a_skip
        mov edx, dword ptr [ecx + 0x4B4]     // current mode
        test edx, edx
        jz a_skip
        mov edx, dword ptr [edx + 8]         // mode id 0x441100nn
        mov ecx, edx
        and ecx, 0xFFFFFF00
        cmp ecx, 0x44110000
        jne a_skip
        and edx, 0xFF
        cmp edx, 31
        ja a_skip
        mov ecx, dword ptr [g_camMask]
        bt ecx, edx
        jnc a_skip
        movss xmm0, dword ptr [esp + 0x14]   // site [esp+0x0C] (+8 for the two pushes)
        mulss xmm0, dword ptr [g_camM]
        movss dword ptr [esp + 0x14], xmm0
    a_skip:
        pop edx
        pop ecx
    a_stock:
        fld dword ptr [esp + 0x14]           // replayed D9 44 24 14
        push ebx                             // replayed 53
        jmp dword ptr [g_camRetA]            // 0x51A241
    }
}

static __declspec(naked) void Cave_CamDistB() { // 0x52DC67: scale the rig scale used for R only
    __asm {
        movss xmm0, dword ptr [esi + 0x8C8]  // replayed F3 0F 10 86 C8 08 00 00
        cmp dword ptr [g_camM], 0x3F800000
        je b_stock
        push ecx
        push edx
        mov ecx, esi                         // h (this of the eye builder 0x52DB20)
        mov edx, 0x00915750
        mov edx, dword ptr [edx]
        test edx, edx
        jz b_skip
        cmp ecx, dword ptr [edx + 0x144]
        jne b_skip
        mov edx, dword ptr [ecx + 0x4B4]
        test edx, edx
        jz b_skip
        mov edx, dword ptr [edx + 8]
        mov ecx, edx
        and ecx, 0xFFFFFF00
        cmp ecx, 0x44110000
        jne b_skip
        and edx, 0xFF
        cmp edx, 31
        ja b_skip
        mov ecx, dword ptr [g_camMask]
        bt ecx, edx
        jnc b_skip
        mulss xmm0, dword ptr [g_camM]
    b_skip:
        pop edx
        pop ecx
    b_stock:
        jmp dword ptr [g_camRetB]            // 0x52DC6F
    }
}

static bool WriteCode(DWORD addr, const BYTE* bytes, SIZE_T n) {
    DWORD old;
    if (!VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)addr, bytes, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
    return true;
}

// Order A' then B; if B cannot be written, A' is restored. Returns NULL or the reason (also kept in g_camWhy).
static const char* InstallCamDist(const char* how) {
    if (g_camInstalled) return NULL;
    if (!IsKnownBuild()) { strcpy_s(g_camWhy, sizeof(g_camWhy), "build not recognised"); return g_camWhy; }
    static const char* const kSigs[] = {"C_CamProbeLenStore", "C_CamProbeLenSite", "C_CamEyeRadiusSite",
                                        "C_CamEyeBuilderCall", "D_CamHandlerVt50", "D_CamThirdProbeVt22"};
    for (int i = 0; i < 6; i++) {
        if (GPig_SigCheckNow(kSigs[i])) continue;
        _snprintf_s(g_camWhy, sizeof(g_camWhy), _TRUNCATE, "camera code not recognised (%s)", kSigs[i]);
        Log("camdist: %s, caves not installed", g_camWhy);
        return g_camWhy;
    }
    BYTE a[5] = {0xE9, 0, 0, 0, 0};
    *(LONG*)(a + 1) = (LONG)((DWORD)&Cave_CamDistA - (0x0051A23C + 5));
    BYTE b[8] = {0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
    *(LONG*)(b + 1) = (LONG)((DWORD)&Cave_CamDistB - (0x0052DC67 + 5));
    if (!WriteCode(0x0051A23C, a, 5)) {
        strcpy_s(g_camWhy, sizeof(g_camWhy), "VirtualProtect failed at 0x51A23C");
        Log("camdist: %s", g_camWhy);
        return g_camWhy;
    }
    if (!WriteCode(0x0052DC67, b, 8)) {
        const bool back = WriteCode(0x0051A23C, kCamOrigA, 5);
        _snprintf_s(g_camWhy, sizeof(g_camWhy), _TRUNCATE, "VirtualProtect failed at 0x52DC67 (0x51A23C %s)",
                    back ? "restored" : "NOT restored");
        Log("camdist: %s", g_camWhy);
        return g_camWhy;
    }
    g_camInstalled = true;
    g_camWhy[0] = 0;
    Log("camdist: caves installed (%s): 0x51A23C probe length, 0x52DC67 eye radius, mode mask 0x%08X", how, g_camMask);
    return NULL;
}

static void InstallCamDistAtStart() { // OnDeviceReady (CreateDevice, game thread): no level is running yet
    static bool done = false;
    if (done) return;
    done = true;
    g_camMask = g_cfg.camDistMask;
    if (g_cfg.camDistScale == 1.0f) { Log("camdist: CamDistScale=1.0, camera distance caves not installed"); return; }
    if (InstallCamDist("startup")) return; // logged; the camera stays stock
    g_camM = g_cfg.camDistScale;            // applied directly (nothing to ease from before the first level)
    Log("camdist: third-person camera distance x%.3f", g_camM);
}

const char* ProxyApplyCamDistScale(float k) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (!(k >= 0.5f && k <= 3.0f)) return "out of range (0.5 .. 3.0)";
    if (!g_camInstalled && k != 1.0f) {
        const char* why = InstallCamDist("live");
        if (why) return why;
    }
    g_cfg.camDistScale = k;                  // target; ProxyCamDistFrame eases g_camM toward it
    if ((!g_camRamp || !g_camInstalled) && !g_camVrOn) g_camM = k; // VR first person: applies after it
    return NULL;
}

const char* ProxyApplyCamDistMask(DWORD mask) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    const DWORD eff = mask & ~kCamDistForbiddenMask;
    if (eff != mask) Log("camdist: mode mask 0x%08X -> 0x%08X (forbidden modes 0x%08X removed)", mask, eff, kCamDistForbiddenMask);
    g_cfg.camDistMask = eff;
    if (!g_camVrOn) g_camMask = eff; // the next camera update uses it (a masked/unmasked switch pops by the factor m)
    return NULL;
}

// VR first person (gpig_vr_fp.cpp at Present): the rig shrink. On: the caves (installed here when needed) scale the
// gameplay modes of kCamDistVrMask by m, no ramp. Off: the user's mask and CamDistScale back at once (first person blinks
// over the cut; the ramp eases only the user's own changes and holds outside gameplay, where a cutscene would keep the
// shrunk distance).
const char* ProxyCamDistVrOverride(float m, bool on) {
    if (!OnMainThreadOnly()) return "not on the main thread";
    if (on) {
        if (!(m >= 0.02f && m <= 1.0f)) return "out of range (0.02 .. 1.0)";
        if (!g_camInstalled) {
            const char* why = InstallCamDist("vr");
            if (why) return why;
        }
        if (!g_camVrOn) Log("camdist: VR first person: rig x%.3f on modes 0x%08X", m, kCamDistVrMask);
        g_camVrOn = true;
        g_camVrM = m;
        g_camMask = kCamDistVrMask & ~kCamDistForbiddenMask;
        g_camM = m;
        return NULL;
    }
    if (!g_camVrOn) return NULL;
    g_camVrOn = false;
    g_camMask = g_cfg.camDistMask;
    g_camM = g_cfg.camDistScale;
    Log("camdist: VR first person off: back to x%.3f (mode mask 0x%08X)", g_cfg.camDistScale, g_cfg.camDistMask);
    return NULL;
}

static int CamRampInputs(float* dt, int* flow) { // static .data + the game-flow mode object
    __try {
        *dt = *(const volatile float*)0x0090C29C; // 1/rate, written by 0x60B137
        *flow = GameFlowId();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void ProxyCamDistFrame() {
    if (!OnMainThreadOnly()) return;
    g_camRamp = true;
    const float t = g_cfg.camDistScale;
    if (!g_camInstalled || g_camM == t || g_camVrOn) return; // VR first person holds its own multiplier
    float dt = 0.0f;
    int flow = -1;
    if (!CamRampInputs(&dt, &flow) || flow != 3) return; // hold outside gameplay
    if (!(dt > 0.0f) || dt > 1.0f / 60.0f) dt = 1.0f / 60.0f;
    const float f = expf(5.72f * dt); // <= x1.1 per update (x1.049 at 120 Hz)
    float m = g_camM;
    if (m < t) { m *= f; if (m > t) m = t; }
    else { m /= f; if (m < t) m = t; }
    g_camM = m;
}

void ProxyCamDistGet(ProxyCamDist* o) {
    o->installed = g_camInstalled;
    o->ramp = g_camRamp;
    o->target = g_cfg.camDistScale;
    o->now = g_camM;
    o->mask = g_camMask;
    o->why = g_camWhy;
    o->vr = g_camVrOn;
    o->vrM = g_camVrM;
}

void ProxyGetRuntime(ProxyRuntime* o) {
    memset(o, 0, sizeof(*o));
    o->fovHooked = g_fovHooked; o->hudHooked = g_hudHooked;
    o->timingRate = g_tRate; o->timingBudget = g_tBudget; o->timingAnim = g_tAnim; o->timingVert = g_tVert;
    o->timingOn = g_tCoreDone && g_timingOn != 0;
    o->hitchSite = g_tHitchSite; o->hitchNow = g_hitchNow;
    o->fpsSites = g_fpsSiteN;
    o->fpsNow = (g_cfg.fpsAddr && Readable((const void*)g_cfg.fpsAddr, 4)) ? Rd(g_cfg.fpsAddr) : 0;
    ProxyLevelSelect ls;
    ProxyLevelSelectGet(&ls);
    o->newGamePatched = g_newGamePatched; o->levelSelectPatched = ls.mainPatched; o->levelLogThread = g_levelThread != 0;
    o->camDist = g_camInstalled; o->camDistNow = g_camM;
}

static void OnDeviceReady() {
    ProxyLevelSelectInstallAtStart(); // v9.4: buttons before LoadHUD builds the menus (once per launch) + dev levels
    InstallFovHook();
    InstallGameplayFov();
    InstallHudSafeArea();
    ApplyNewGameOverride();
    StartLevelLogger();
    ScanFrameLimiterCandidates();
    ApplyFrameLimit();
    InstallTimingFixes(); // v8.2/v8.3 (same position as in v8.3: after ApplyFrameLimit)
    ProxyPhysInstallAtStart(); // v9.3b: physics R1-R6, only the keys that are 1 (all default 0)
    InstallCamDistAtStart(); // v9.2: patches only when CamDistScale != 1.0
    DumpImage();
    GPig_OnDeviceReady();
    VrCoreOnDeviceReady(); // [VR] Mode=Probe: the startup probe thread (Enabled=1 only)
}

// --------------------------------------------------------------------------------------------
// Refresh-rate fix
// --------------------------------------------------------------------------------------------
static void FixPresentParams(IDirect3D9* d3d, UINT adapter, D3DPRESENT_PARAMETERS* pp, const char* where) {
    if (!pp) return;
    Log("%s: %ux%u fmt=%d windowed=%d refresh=%u interval=0x%X backbuffers=%u", where,
        pp->BackBufferWidth, pp->BackBufferHeight, (int)pp->BackBufferFormat, pp->Windowed,
        pp->FullScreen_RefreshRateInHz, pp->PresentationInterval, pp->BackBufferCount);
    if (pp->Windowed) return;

    D3DFORMAT fmt = pp->BackBufferFormat;
    if (fmt == D3DFMT_UNKNOWN || fmt == D3DFMT_A8R8G8B8) fmt = D3DFMT_X8R8G8B8; // display format
    UINT count = d3d->GetAdapterModeCount(adapter, fmt);
    UINT best = 0;
    char list[512] = {0};
    size_t used = 0;
    for (UINT i = 0; i < count; i++) {
        D3DDISPLAYMODE m;
        if (FAILED(d3d->EnumAdapterModes(adapter, fmt, i, &m))) continue;
        if (m.Width != pp->BackBufferWidth || m.Height != pp->BackBufferHeight) continue;
        if (used < sizeof(list) - 8) {
            int w = _snprintf_s(list + used, sizeof(list) - used, _TRUNCATE, "%u ", m.RefreshRate);
            if (w > 0) used += (size_t)w;
        }
        if (g_cfg.refresh) {
            if (m.RefreshRate == g_cfg.refresh) best = m.RefreshRate;
        } else if (m.RefreshRate > best) {
            best = m.RefreshRate;
        }
    }
    Log("%s: modes at %ux%u (fmt %d): %s", where, pp->BackBufferWidth, pp->BackBufferHeight, (int)fmt,
        used ? list : "(none)");

    if (best && best != pp->FullScreen_RefreshRateInHz) {
        Log("%s: refresh %u -> %u Hz", where, pp->FullScreen_RefreshRateInHz, best);
        pp->FullScreen_RefreshRateInHz = best;
    } else if (!best) {
        Log("%s: no matching mode%s; leaving refresh as is", where, g_cfg.refresh ? " for configured Hz" : "");
    }
    if (!g_cfg.vsync && pp->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE) {
        Log("%s: vsync off (interval 0x%X -> IMMEDIATE)", where, pp->PresentationInterval);
        pp->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    }
}

// --------------------------------------------------------------------------------------------
// vtable hooks
// IDirect3D9 slot 16 = CreateDevice; IDirect3DDevice9 slot 16 = Reset (d3d9.h declaration order).
// --------------------------------------------------------------------------------------------
typedef HRESULT(STDMETHODCALLTYPE* CreateDevice_t)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                    D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef HRESULT(STDMETHODCALLTYPE* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
static CreateDevice_t o_CreateDevice;
static Reset_t o_Reset;

bool PatchSlot(void** vtbl, int idx, void* hook, void** orig) {
    if (vtbl[idx] == hook) return true; // already hooked (vtables are shared per class)
    DWORD old;
    if (!VirtualProtect(&vtbl[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) return false;
    *orig = vtbl[idx];
    vtbl[idx] = hook;
    VirtualProtect(&vtbl[idx], sizeof(void*), old, &old);
    return true;
}

static HRESULT STDMETHODCALLTYPE Hook_Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    D3DPRESENT_PARAMETERS orig = {};
    if (pp) orig = *pp;
    IDirect3D9* d3d = NULL;
    if (SUCCEEDED(dev->GetDirect3D(&d3d)) && d3d) {
        D3DDEVICE_CREATION_PARAMETERS cp = {};
        dev->GetCreationParameters(&cp);
        FixPresentParams(d3d, cp.AdapterOrdinal, pp, "Reset");
        d3d->Release();
    }
    if (VrD3d9OwnsDevice(dev)) return VrD3d9Reset(dev, pp, o_Reset); // [VR] D5 + S2 + S4 on the Ex device (own pre/post reset)
    GPig_PreReset(dev);
    HRESULT hr = o_Reset(dev, pp);
    Log("Reset -> 0x%08X", (unsigned)hr);
    if (FAILED(hr) && pp && memcmp(&orig, pp, sizeof(orig)) != 0) {
        *pp = orig;
        hr = o_Reset(dev, pp);
        Log("Reset retry with original params -> 0x%08X", (unsigned)hr);
    }
    GPig_PostReset(dev, hr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_CreateDevice(IDirect3D9* self, UINT adapter, D3DDEVTYPE type,
                                                   HWND wnd, DWORD flags, D3DPRESENT_PARAMETERS* pp,
                                                   IDirect3DDevice9** out) {
    ProbeKnownBuilds();
    D3DPRESENT_PARAMETERS orig = {};
    if (pp) orig = *pp;
    FixPresentParams(self, adapter, pp, "CreateDevice");
    flags = GPig_AdjustCreateFlags(flags); // unchanged unless the GPigMAN overlay is enabled
    HRESULT hr;
    if (VrD3d9IsExObject(self)) { // [VR] D1 + S1: CreateDeviceEx, size lock, fallback chain (no original-parameter retry)
        hr = VrD3d9CreateDevice(self, adapter, type, wnd, flags, pp, &orig, out, o_CreateDevice, p_Direct3DCreate9);
    } else {
        hr = o_CreateDevice(self, adapter, type, wnd, flags, pp, out);
        Log("CreateDevice(adapter %u, flags 0x%X) -> 0x%08X", adapter, flags, (unsigned)hr);
        if (FAILED(hr) && pp && memcmp(&orig, pp, sizeof(orig)) != 0) {
            *pp = orig;
            hr = o_CreateDevice(self, adapter, type, wnd, flags, pp, out);
            Log("CreateDevice retry with original params -> 0x%08X", (unsigned)hr);
        }
    }
    if (SUCCEEDED(hr) && out && *out) {
        if (!g_devTid) g_devTid = GetCurrentThreadId();
        bool ok = PatchSlot(*(void***)*out, 16, (void*)Hook_Reset, (void**)&o_Reset);
        Log("Reset hook %s", ok ? "installed" : "FAILED");
        VrD3d9OnDeviceCreated(*out); // [VR] Ex device status; its Present / Create* hooks are in already, so the overlay chains onto them
        GPig_OnDeviceCreated(*out, wnd ? wnd : (pp ? pp->hDeviceWindow : NULL));
        OnDeviceReady();
    }
    return hr;
}

extern "C" IDirect3D9* WINAPI Proxy_Direct3DCreate9(UINT sdk) {
    typedef IDirect3D9*(WINAPI * fn_t)(UINT);
    if (!p_Direct3DCreate9) { Log("FATAL: real Direct3DCreate9 not available"); return NULL; }
    IDirect3D9* d3d = VrD3d9Create(sdk, p_Direct3DCreate9Ex); // [VR] Enabled=1: the IDirect3D9Ex (D0); else NULL
    if (!d3d) d3d = ((fn_t)p_Direct3DCreate9)(sdk);
    Log("Direct3DCreate9(%u) -> %p", sdk, d3d);
    if (d3d) {
        bool ok = PatchSlot(*(void***)d3d, 16, (void*)Hook_CreateDevice, (void**)&o_CreateDevice);
        Log("CreateDevice hook %s", ok ? "installed" : "FAILED");
        GPig_OnDirect3DCreate9();
    }
    return d3d;
}
#pragma comment(linker, "/EXPORT:Direct3DCreate9=_Proxy_Direct3DCreate9@4")

// --------------------------------------------------------------------------------------------
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitPathsAndConfig();
        Log("GPigMAN d3d9 proxy v9.5 loaded (RefreshRate=%u VSync=%u FOVScale=%.3f HUDScale=%.3f MenuScale=%.3f FPSLimit=%u FPSLimitAddr=0x%08X DumpImage=%u FixTiming=%u HitchPeriods=%u CamDistScale=%.3f CamDistModeMask=0x%08X LevelSelectButton=%u LevelSelectInPause=%u LevelSelectDevLevels=%u VR=%u)",
            g_cfg.refresh, g_cfg.vsync, g_cfg.fovScale, g_cfg.hudScale, g_cfg.menuScale, g_cfg.fpsLimit, g_cfg.fpsAddr, g_cfg.dump,
            g_cfg.fixTiming, g_cfg.hitchPeriods, g_cfg.camDistScale, g_cfg.camDistMask, g_cfg.levelSelectButton,
            g_cfg.levelSelectInPause, g_cfg.levelSelectDevLevels, g_vr.cfg.enabled);
        VrCoreLogConfig(); // [VR] one "vr:" config line, only with Enabled=1
        if (!LoadRealD3D9()) {
            Log("FATAL: could not load system d3d9.dll");
            return FALSE;
        }
        GPig_EarlyInit();
#define LOG_MISSING(n) if (!p_##n) Log("note: system d3d9.dll has no export %s", #n);
        D3D9_FORWARDS(LOG_MISSING)
    } else if (reason == DLL_PROCESS_DETACH) {
        GPig_OnDetach(); // v9.3b: noclip slot stubs + pre-physics rel32 back to the game's values (memory writes only)
        ProxyPhysOnDetach(); // v9.3b: physics R1-R6 original bytes back where ours still are (memory writes only)
        ProxyLevelSelectOnDetach(); // v9.4: Level Select A1 / A2 / P3 stock calls back where ours (memory writes only)
        VrD3d9OnDetach(); // [VR] F1 call, stereo patch bytes, eye separation, noise bit, builder / timing / S7 slots back where ours (memory writes only)
    }
    return TRUE;
}
