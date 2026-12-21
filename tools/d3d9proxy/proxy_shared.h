// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Helpers defined in d3d9proxy.cpp and shared with the GPigMAN files (gpig_*.cpp).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void Log(const char* fmt, ...);                 // proxy log (opens/closes the file per call: not for hot paths)
void LogWriteRaw(const char* text, DWORD len);  // append pre-formatted text to gforce_fix.log
const wchar_t* ProxyIniPath();
bool Readable(const void* p, SIZE_T size);
bool ReadableFast(const void* p, SIZE_T size); // Readable with a per-frame region cache (device thread only)
void ReadableFastFrame();                       // device thread, each Present: empties the cache
void ReadableFastDrop();                        // after an exception in a guarded read
bool BytesAt(DWORD addr, const char* hex);
bool IsKnownBuild();
int GameFlowId();
const char* MapName(DWORD h);
bool PatchSlot(void** vtbl, int idx, void* hook, void** orig);
static inline DWORD Rd(DWORD a) { return *(const volatile DWORD*)a; }

// v9.3b 120 fps physics fixes: the missing-key default of each [Display] Fix* key, in ONE place. d3d9proxy.cpp
// (ReadPhysConfig + the g_cfg initializer) and gpig_settings.cpp (kDefaults, "Reset to defaults") all use these; flip one
// here (and its commented line in the sample gforce_fix.ini) to change a default. All 0 in the first build.
static const UINT kDefFixRopes = 0, kDefFixKnockback = 0, kDefFixRotator = 0, kDefFixCloth = 0, kDefFixPhysDamping = 0,
                  kDefFixCamEase = 0;
// v9.3b GPigMAN [Target] ExperimentalActions: missing-key default, same single-place rule (ReadTargetConfig, g_cfg
// initializer, gpig_settings.cpp kDefaults, the commented line in the sample gforce_fix.ini). 0 = off.
static const UINT kDefExperimentalActions = 0;
// v9.3c GPigMAN unified Target tab picker ([Target] keys): missing-key
// defaults, same single-place rule (ReadTargetConfig, the g_cfg initializer, gpig_settings.cpp kDefaults, gpig_core.cpp
// range checks, the commented lines in the sample gforce_fix.ini). PickSource 0 = Aim cone (1 = Nearby); PickFilter 0 =
// Things (MO/OB/CO) (1 Enemies, 2 Triggers & logic, 3 Progression, 4 Containers, 5 All, 1000 + type index = Class:<name>).
static const UINT kDefPickSource = 0, kDefPickFilter = 0, kDefPickRows = 8, kDefPreferScanTarget = 1;
static const float kDefPickRange = 60.0f, kDefPickConeDeg = 10.0f;
// v9.3c unified Target tab, same single-place rule: [Target] TraceModes (ReadTargetConfig +
// the g_cfg initializer) and [Overlay] PinnedCompact / HoverPreview (gpig_core.cpp GPig_EarlyInit + the g_gp initializer),
// gpig_settings.cpp kDefaults, the commented lines in the sample gforce_fix.ini. TraceModes 0 = off (1 = every change of
// the locked enemy's state parts goes to gforce_fix.log); PinnedCompact 1 = the 5-line pinned view on the Target tab;
// HoverPreview 1 = thin box on the hovered row's entity while the menu is open.
static const UINT kDefTraceModes = 0, kDefPinnedCompact = 1, kDefHoverPreview = 1;
// ---- v9.5 vision begin ----
// v9.5 [Overlay] VisionShape (same single-place rule: gpig_core.cpp GPig_EarlyInit + the g_gp initializer, gpig_settings.cpp kDefaults,
// the commented line in the sample gforce_fix.ini): 1 = while the menu is open the focused enemy's vision range ring + cone are drawn.
static const UINT kDefVisionShape = 1;
// ---- v9.5 vision end ----
// v9.4 [Levels] Level Select keys (proxy_levelselect.cpp), same single-place rule:
// InitPathsAndConfig + the g_cfg initializer (d3d9proxy.cpp), gpig_settings.cpp kDefaults, the sample gforce_fix.ini.
// LevelSelectButton / LevelSelectInPause 0 = no "Select Level" button (main menu / Pause Menu); LevelSelectDevLevels 0 =
// Level Select lists only the campaign rows.
static const UINT kDefLevelSelectButton = 0, kDefLevelSelectInPause = 0, kDefLevelSelectDevLevels = 0;
// v9.4 GPigMAN [MCP] link for an AI assistant (gpig_rpc.cpp + the gpigmcp bridge): missing-key defaults, same single-place
// rule (ReadMcpConfig, g_cfg initializer, gpig_settings.cpp kDefaults, the commented lines in the sample gforce_fix.ini).
// Everything off by default; AllowActions only matters while Server = 1.
static const UINT kDefMcpServer = 0, kDefMcpAllowActions = 1, kDefMcpRawWrite = 0, kDefMcpMessageTap = 0, kDefMcpBridgeAutoStart = 0;
// ---- v9.5 spcore begin ----
// v9.5 GPigMAN spawner ([Spawn] keys, gpig_spawn.cpp): missing-key defaults, same single-place rule (ReadSpawnConfig + the g_cfg
// initializer in d3d9proxy.cpp, gpig_settings.cpp kDefaults, the commented lines in the sample gforce_fix.ini). Enabled 0 = the
// whole spawner is off (readouts show, every action is refused); Placement 0 = Crosshair, 1 = Focus, 2 = InFront;
// MaxAlive 4..64 (above it a spawn is two-click); KeepWhenAreaUnloads = the default of the Level tab's checkbox (gf bit 14).
static const UINT kDefSpawnEnabled = 0, kDefSpawnPlacement = 0, kDefSpawnMaxAlive = 24, kDefSpawnKeepZone = 0;
// ---- v9.5 spcore end ----

// ---- proxy settings (gforce_fix.ini), v9.1 (+ v9.2 camera distance) ----
// Field order matters: d3d9proxy.cpp initialises g_cfg positionally.
struct ProxyConfig {
    UINT refresh;           // [Display] RefreshRate: 0 = highest at the game's resolution, else exact Hz
    UINT vsync;             // [Display] VSync: 1 = keep the game's present interval, 0 = immediate
    UINT log;               // [Debug] Log
    float fovScale;         // [Display] FOVScale (gameplay camera only)
    UINT fpsLimit;          // [Display] FPSLimit (0 = leave the limiter alone)
    DWORD fpsAddr;          // [Display] FPSLimitAddr (must be pinned; never guessed)
    UINT dump;              // [Debug] DumpImage
    DWORD newGameMap;       // [Levels] NewGameMap (0 = stock m_00)
    UINT newGameEntrance;   // [Levels] NewGameEntrance
    UINT logLevels;         // [Levels] Log
    UINT levelSelectButton; // [Levels] LevelSelectButton
    float hudScale;         // [Display] HUDScale
    float menuScale;        // [Display] MenuScale
    UINT hudTreeLog;        // [Debug] HudTreeLog
    UINT fixTiming;         // [Display] FixTiming (v8.2): 120 fps timing fixes
    UINT hitchPeriods;      // [Display] HitchPeriods (v8.3): 0 = auto 3*FPSLimit/60, stock 3
    // v9.2 (appended: keep new fields at the end, the initializer in d3d9proxy.cpp is positional)
    float camDistScale;     // [Display] CamDistScale: third-person camera distance multiplier, 0.5 .. 3.0, 1.0 = stock
    DWORD camDistMask;      // [Debug] CamDistModeMask: bit n = camera mode 0x441100nn is scaled (forbidden bits removed)
    // v9.3b [Player] (GPigMAN Jump to + Noclip, gpig_player.cpp; appended, all live from the Settings tab)
    float jumpRingRadius;   // [Player] JumpRingRadius: landing ring around a target with a body, 0.5 .. 5.0 m (1.5)
    float jumpProbeDepth;   // [Player] JumpProbeDepth: floor search below the target + 1 m, 1 .. 30 m (5.0)
    float jumpMaxStep;      // [Player] JumpMaxStep: max height difference landing floor vs target floor, 0.25 .. 10 m (1.5)
    float jumpGrace;        // [Player] JumpGrace: damage-block seconds after a jump, 0 = off .. 10 (1.5)
    UINT jumpConfirmDanger; // [Player] JumpConfirmDanger: level exit / killzone at the landing spot = two clicks (1)
    float noclipSpeed;      // [Player] NoclipSpeed: m/s, 1 .. 50 (8.0)
    float noclipBoost;      // [Player] NoclipBoost: speed factor while the boost key is held, 1 .. 10 (4.0)
    UINT noclipExit;        // [Player] NoclipExit: 1 = drop to the floor below (else / fallback: back to the start) (1)
    UINT noclipBlockExits;  // [Player] NoclipBlockExits: TR_LoadLevel volumes do not wake while flying (1)
    UINT noclipBlockKillzones; // [Player] NoclipBlockKillzones: TR_Killzone volumes do not kill while flying (1)
    // v9.3b 120 fps physics fixes R1-R6 (proxy_phys.cpp; appended, all live, default 0).
    // Each acts only while FixTiming is on and the rate is above 60 Hz; 0 = the game's original code (patch removed).
    UINT fixRopes;          // [Display] FixRopes: OB_Rope Verlet step at 60 steps/s (R1)
    UINT fixKnockback;      // [Display] FixKnockback: ExtMove push/knockback decay per second like 60 fps (R2)
    UINT fixRotator;        // [Display] FixRotator: OB_Rotator coast + spin-up per second like 60 fps (R3)
    UINT fixCloth;          // [Display] FixCloth: cloth gravity/wind A*h^2 and damping per second like 60 fps (R4)
    UINT fixPhysDamping;    // [Display] FixPhysDamping: EX6D rigid-body damping d^(60/rate) (R5)
    UINT fixCamEase;        // [Display] FixCamEase: camera ease factor cam+0x1934 scaled by 60/rate (R6, partial)
    // v9.3b GPigMAN Target tab (appended, live): 1 = the Experimental actions section (Revive / Respawn as variant /
    // Instant weaponise / Berserk variant, two clicks each) is offered; every TICK step re-checks it (0 stops a running job)
    UINT experimentalActions; // [Target] ExperimentalActions (default 0)
    // v9.3c GPigMAN unified picker (appended, all live; defaults kDefPick* above). The ini holds names: PickSource
    // "Aim cone" / "Nearby", PickFilter "Things" / "Enemies" / "Triggers" / "Progression" / "Containers" / "All" /
    // "Class:<name>" (parsed by GPig_ParsePickSource / GPig_ParsePickFilter, gpig_core.cpp).
    UINT pickSource;        // [Target] PickSource: 0 Aim cone, 1 Nearby
    UINT pickFilter;        // [Target] PickFilter: 0..5 fixed filters, 1000 + type index = Class:<name>
    float pickRange;        // [Target] PickRange: list / grab range, 5 .. 200 m (60)
    float pickConeDeg;      // [Target] PickConeDeg: aim cone half-angle, 2 .. 45 deg (10)
    UINT pickRows;          // [Target] PickRows: visible list lines, 4 .. 12 (8)
    UINT preferScanTarget;  // [Target] PreferScanTarget: the visor's target is row 0 of the list and the grab's first pick (1)
    // v9.3c (appended, live): 1 = continuous trace of the locked enemy (mode, 694/695/697, look, stun, senses, stored) to the
    // log, one line per change (gpig_enemy.cpp GPEnemyFrame); the Target tab's Advanced section has the same toggle
    UINT traceModes;        // [Target] TraceModes (default kDefTraceModes = 0)
    // v9.4 Level Select (appended; proxy_levelselect.cpp). Both buttons are added when the game starts (menus are built
    // once per launch), then shown / hidden live by the key; dev levels are fully live (next Level Select open).
    UINT levelSelectInPause;   // [Levels] LevelSelectInPause: "Select Level" in the Pause Menu (kDefLevelSelectInPause = 0)
    UINT levelSelectDevLevels; // [Levels] LevelSelectDevLevels: [DEV] rows in Level Select (kDefLevelSelectDevLevels = 0)
    // v9.4 [MCP] (appended after the Level Select fields, all live from the Settings tab; gpig_rpc.cpp). Needs [Overlay]
    // Enabled=1 (else ignored + logged).
    UINT mcpServer;          // [MCP] Server: serve \\.\pipe\gpigman for the gpigmcp bridge (off = immediate disconnect) (0)
    UINT mcpAllowActions;    // [MCP] AllowActions: 0 = the assistant may only observe (1)
    UINT mcpRawWrite;        // [MCP] RawWrite: the assistant may write game memory (mem.write, still confirm:true) (0)
    UINT mcpMessageTap;      // [MCP] MessageTap: record every trigger message (slot-7 thunks, observe only) (0)
    UINT mcpBridgeAutoStart; // [MCP] BridgeAutoStart: start gpigmcp\gpigmcp.exe with the server (job object) (0)
    // ---- v9.5 spcore begin ---- (appended; the initializer in d3d9proxy.cpp is positional)
    UINT spawnEnabled;       // [Spawn] Enabled: the spawner master switch (kDefSpawnEnabled = 0)
    UINT spawnPlacement;     // [Spawn] Placement: 0 Crosshair, 1 Focus, 2 InFront (names in the ini)
    UINT spawnMaxAlive;      // [Spawn] MaxAlive: soft cap of live spawner records, 4 .. 64 (24)
    UINT spawnKeepZone;      // [Spawn] KeepWhenAreaUnloads: default of the "Keep when area unloads" option (gf bit 14) (0)
    // ---- v9.5 spcore end ----
};
ProxyConfig* ProxyCfg();
bool ProxyOnMainThread(); // v9.3b: the CreateDevice thread (= the game's main thread); live appliers run only there

// Camera distance (v9.2). Mode ids 0x441100nn, bit n of the mask.
static const DWORD kCamDistDefaultMask = 0x01477E94;   // 02 04 07 09 0A 0B 0C 0D 0E 10 11 12 16 18
static const DWORD kCamDistForbiddenMask = 0x0090006B; // 00 ViewObject, 01 Initialise, 03 Cutscene, 05 Scan,
                                                       // 06 SecondPad, 14 Tracking, 17 RDVInside: never scaled
const wchar_t* ProxyDumpPath();

// Live appliers for the GPigMAN settings panel. Call ONLY on the game's main thread (the overlay UI and the
// Present/TICK drains run there). Each updates the running config and returns NULL on success or a short reason.
const char* ProxyApplyFovScale(float k);
const char* ProxyApplyHudScales(float hud, float menu, UINT treeLog);
const char* ProxyApplyFpsLimit(UINT fps);
const char* ProxyApplyFixTiming(UINT on);
const char* ProxyApplyHitchPeriods(UINT n);
const char* ProxyApplyNewGame(DWORD map, UINT entrance);
const char* ProxyApplyLevelSelectButton(UINT on);    // v9.4: shows / hides the built button (restart only to add it)
const char* ProxyApplyLevelSelectInPause(UINT on);   // v9.4: same for the Pause Menu button
const char* ProxyApplyLevelSelectDevLevels(UINT on); // v9.4: installs / removes A1 + A2 (applies at the next Level Select open)
const char* ProxyApplyLevelLog(UINT on);
const char* ProxyApplyCamDistScale(float k);  // v9.2: target multiplier; installs both caves on the first k != 1.0
const char* ProxyApplyCamDistMask(DWORD mask); // v9.2: forbidden bits are removed, never refused for them

// v9.2 camera distance: called once per IDirect3DDevice9::Present on the main thread by the GPigMAN Present hook.
// Moves the live multiplier toward the target by exp(5.72 * min(dt, 1/60)) per update (dt = [0x90C29C]), only
// while game flow == 3. Without the overlay this is never called and the target is applied directly.
void ProxyCamDistFrame();
// VR first person (gpig_vr_fp.cpp, main thread): on = both caves use m (0.02 .. 1.0) with the VR mask (the gameplay camera
// modes 02 09 0A 0B 0C 0D 0E 10 11 12 16 18; not Mooch's Fly mode 07, not mode 04), installing them if needed, with no
// ramp; off = the user's mask and CamDistScale back at once (first person blinks over the cut). [Display] CamDistScale / [Debug] CamDistModeMask changes while on are stored and apply after it. NULL = done.
const char* ProxyCamDistVrOverride(float m, bool on);
struct ProxyCamDist {
    bool installed;     // caves A' (0x51A23C) and B (0x52DC67) both in place
    bool ramp;          // the Present hook drives the ramp (else changes apply directly)
    float target, now;  // target multiplier ([Display] CamDistScale) and the live value the caves use
    DWORD mask;         // effective mode mask
    const char* why;    // last install failure ("" if none)
    bool vr; float vrM; // ProxyCamDistVrOverride on, its multiplier
};
void ProxyCamDistGet(ProxyCamDist* out);

struct ProxyRuntime {
    bool fovHooked, hudHooked;                                   // 0x46C0EF / 0x5C3AB0 installed
    bool timingRate, timingBudget, timingAnim, timingVert;       // v8.2 parts installed
    bool timingOn;                                               // fixes currently active
    bool hitchSite; UINT hitchNow;                               // 0x614152 recognised, current N
    int fpsSites; UINT fpsNow;                                   // patched initializers, current [FPSLimitAddr]
    bool newGamePatched, levelSelectPatched, levelLogThread;     // levelSelectPatched: v9.4 = the main-menu button site M1
    bool camDist; float camDistNow;                              // v9.2: caves 0x51A23C + 0x52DC67, live multiplier
};
void ProxyGetRuntime(ProxyRuntime* out);

// v9.4 Level Select (proxy_levelselect.cpp): dev rows (A1 0x5ECF01 + labels A2 0x5ECF3F) and "Select Level" buttons (main
// menu M1 0x5EEC32, Pause Menu P1 0x5EFDC9 + difficulty Back P2 0x5EF8FE + pause-exit flag guard P3 0x5A7458).
void ProxyLevelSelectInstallAtStart(); // d3d9proxy.cpp OnDeviceReady, FIRST (before LoadHUD builds the menus)
void ProxyLevelSelectOnDetach();       // DllMain DLL_PROCESS_DETACH: A1 / A2 / P3 back where ours (memory writes only)
struct ProxyLevelSelect {
    bool mainPatched, pausePatched;          // M1 / P1+P2+P3 installed at startup (the key then shows / hides the button live)
    bool mainBuilt, pauseBuilt, diffBuilt;   // the menu was built with our button / the in-game difficulty Back
    bool devOn, labelOn;                     // A1 / A2 installed now
    bool devScanned;                         // a Level Select populate ran with dev levels on since the install
    int devShown, devNoFile, devBadHash;     // last populate: listed dev rows, hidden (no map file), invalid map hashes
    BYTE devK;                               // order byte given to the dev rows (1 + highest campaign order)
    int flagRestores;                        // P3: 0x9125F4 restores this session
    const char* mainWhy;                     // why M1 is not installed ("" if none / not wanted at startup)
    const char* pauseWhy;                    // why P1..P3 are not installed
    const char* devWhy;                      // why A1 is not installed
    const char* labelWhy;                    // why A2 is not installed (dev rows still work, engine names)
};
void ProxyLevelSelectGet(ProxyLevelSelect* out);

// v9.3b 120 fps physics fixes (proxy_phys.cpp). Ids = the ProxyConfig fix* fields in order.
enum ProxyPhysId { PHYS_ROPES, PHYS_KNOCKBACK, PHYS_ROTATOR, PHYS_CLOTH, PHYS_DAMPING, PHYS_CAMEASE, PHYS_COUNT };
// Live applier (main thread): stores the key, then installs (signatures + original bytes checked) or removes (original
// bytes back) the fix's patch. Returns NULL or the reason (the key stays as chosen, so Save writes it).
const char* ProxyApplyPhysFix(int id, UINT on);
void ProxyPhysOnRate(int rate, bool timingOn); // d3d9proxy.cpp per-tick rate hook: gates (FixTiming on and rate > 60)
void ProxyPhysInstallAtStart();                // d3d9proxy.cpp OnDeviceReady, after the timing fixes
void ProxyPhysOnDetach();                      // DllMain DLL_PROCESS_DETACH: original bytes back (memory writes only)
struct ProxyPhys {
    bool installed[PHYS_COUNT]; // patch in place
    bool wanted[PHYS_COUNT];    // the key (ini / Settings row) is 1 (v9.3b review fix: wanted && !installed = FAILED + why)
    bool acting[PHYS_COUNT];    // non-stock this tick (installed, key on, FixTiming on, rate > 60)
    const char* why[PHYS_COUNT];// last install/remove problem ("" if none)
    int rate; bool timingOn;    // last per-tick rate and FixTiming state seen by the rate hook
    int calls[PHYS_COUNT];      // probe: cave entries in the last tick (ropes, cloth particles, rigid-body substeps, camera
                                // updates); -1 = not counted (not installed, no rate hook, or R2/R3 data redirects)
};
void ProxyPhysGet(ProxyPhys* out);

// Level table (msc_leveld campaign maps, file hashes) for pickers.
int ProxyMapCount();
DWORD ProxyMapHash(int i);
const char* ProxyMapLabel(int i);

// ---- v9.5 misc begin ---- msc_leveld name cache (proxy_mapnames.cpp)
// The rows the campaign table above does not know (dev / test maps), with the engine's own name text. Built on the main
// thread (ProxyMapNamesFrame, once per Present, only when the table / file system / text database changed) and published
// as an immutable snapshot that is never freed, so the logger and pipe threads read it without a lock.
// file: 0 = the map file is not in the mounted file lists (the Level Select hides the row), 1 = present, 2 = not checked.
struct ProxyMapRow { DWORD hash, level, entrance; BYTE order, file; char label[64]; };
struct ProxyMapSnap { int n, devNoFile; ProxyMapRow rows[1]; };
void ProxyMapNamesFrame();                     // main thread: (re)build the cache when needed
const ProxyMapSnap* ProxyMapSnapGet();         // NULL until the first build; any thread
const char* ProxyMapCacheLabel(DWORD h);       // "[DEV] <engine name>" or NULL (not a cached row); any thread
const char* ProxyMapCampaignLabel(DWORD h);    // the campaign table label or NULL
bool ProxyMapIsCampaign(DWORD h);
// ---- v9.5 misc end ----
