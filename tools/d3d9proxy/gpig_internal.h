// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN internals shared by the gpig_*.cpp files.
#pragma once
#include "proxy_shared.h"
#include <d3d9.h>

#define GPIG_NAME "GPigMAN"            // display name: rename the utility here only
#define GPIG_VERSION "v1.8 (d3d9 proxy v9.6)"
#define GPIG_PICKER_V15 1 // gpig_rpc.cpp: build against the unified picker (v9.3c+)

struct GPigConfig {
    int enabled;     // [Overlay] Enabled
    int toggleKey;   // [Overlay] ToggleKey: hotkey code (vk | GPHK_* modifiers, gpig_hotkey.cpp), default Insert
    int blockInput;  // [Overlay] BlockInput (1 = the game gets no input while the overlay is open)
    float scale;     // [Overlay] Scale (0 = auto from the window height, 1080p = 1.0)
    // v9.2 highlight of the LOCKED target (gpig_highlight.cpp); all live, read on the main thread only
    int highlight;     // [Overlay] Highlight (master, default 1)
    int hlGhost;       // [Overlay] HighlightGhost: native through-wall tint (item+0x4C colour, +0x64 flags), default 1
    int hlBox;         // [Overlay] HighlightBox: ImGui box/label/edge arrow, default 1
    float hlColor[4];  // [Overlay] HighlightColor "R,G,B,A" floats 0..1, default 1,0.45,0.1,0.6
    // v9.2 hotkeys (gpig_hotkey.cpp), same code format as toggleKey; 0 = no key. Read by the WndProc on every key message.
    int pinKey;        // [Overlay] PinKey, default Ctrl+Insert
    int grabKey;       // [Overlay] GrabKey, default Home
    // v1.4 (proxy v9.3b) [Player] keys (gpig_hotkey.cpp, same code format). noclipKey is a hotkey (swallowed like the
    // others, unbound by default); the three noclip move keys are HELD keys: read with GetAsyncKeyState while noclip
    // is on, never swallowed or hidden, no modifiers, and a modifier key alone is allowed (Left Ctrl, Left Shift).
    int noclipKey;     // [Player] NoclipKey, default none
    int ncUpKey;       // [Player] NoclipUpKey, default Space
    int ncDownKey;     // [Player] NoclipDownKey, default Left Ctrl
    int ncBoostKey;    // [Player] NoclipBoostKey, default Left Shift
    // v1.5 (proxy v9.3c) unified Target tab, [Overlay] keys (defaults kDefPinnedCompact / kDefHoverPreview, proxy_shared.h);
    // both live, read on the main thread by the overlay frame
    int pinnedCompact; // [Overlay] PinnedCompact: pinning while the Target tab is selected shows the 5-line ###gpigpin view
    int hoverPreview;  // [Overlay] HoverPreview: thin ImGui box on the entity of the hovered list / link / logic row (menu open)
    // ---- v9.5 vision begin ----
    int visionDraw;    // [Overlay] VisionShape: range ring + cone of the focused enemy while the menu is open (kDefVisionShape, proxy_shared.h)
    // ---- v9.5 vision end ----
    // Missiles on foot (gpig_missile.cpp), [Player] keys read by GPHotkeyLoadIni; both live, main thread. Last members: the
    // g_gp initializer (gpig_core.cpp) leaves them 0 = the defaults.
    int missileKey;     // [Player] MissileKey: hotkey code without modifiers (keyboard key, or VK 0x05 / 0x06 = Mouse 4 / 5), default none
    int missileLockAny; // [Player] MissileLockAny: 1 = lock any object the aim ray finds, 0 = living enemies only (default)
};
extern GPigConfig g_gp;
extern bool g_gpActive;             // enabled + recognised build + overlay signatures OK
extern DWORD g_mainTid;             // CreateDevice thread = game main thread
extern volatile LONG g_gpOpen;      // overlay visible (interactive menu)
extern volatile LONG g_gpPinned;    // v9.2: panels drawn non-interactive while the menu is closed (session only)
extern volatile LONG g_gpTextInput; // v9.2: menu open and an ImGui text field has the keyboard
extern volatile LONG g_gpBlock;     // game input blocked
extern volatile LONG g_gpFault;     // overlay latched off after an ImGui assert/exception
extern DWORD g_tidPresent, g_tidEndScene, g_tidTick, g_tidWndProc, g_tidCreateDevice;
extern bool g_tickHooked;

// ---- log (lock-protected ring, flushed by the gpig log thread) ----
void GPLog(const char* fmt, ...);
void GPLogNow(const char* fmt, ...); // also flushes immediately: actions/errors only, never per frame
void GPLogFlush();
int GPLogTail(char (*lines)[192], int max);

// ---- signatures / features ----
enum GPigFeature {
    GF_OVERLAY, GF_TICK, GF_LEVELSELECT, GF_HEALTH, GF_GOD, GF_GIVE, GF_LIVES,
    GF_PANEL_INV, GF_PANEL_TRIG, GF_PANEL_PLAYER,
    GF_LIVELIST,     // v1.1: env-list walk [0x912B6C] (runtime-created triggers are pickable)
    GF_ENEMY_PANEL,  // v1.1: F15 picker + readout (read-only)
    GF_ENEMY_OPS,    // v1.1: F15 state operations (TICK); v1.3a: dormant v2 / Hold v2
    GF_ENEMY_MODES,  // v1.3a: generic Modes section (registered modes x gpig_modetab.h, ctrl vt[8])
    GF_ENEMY_STUN,   // v1.3a: engine stun / unstun (XMotorTask_Stun 0x42F980 / 0x40CC40)
    GF_CAMDIST,      // v1.2: third-person camera distance (caves installed by the proxy; Player tab + Settings)
    GF_HL_BOX,       // v1.2: locked-target box/label/arrow (VP snapshot handler+0x9FC); bounds also need HL_scanbounds*
    GF_HL_GHOST,     // v1.2: locked-target native through-wall tint (XItem render record +0x4C/+0x64)
    // v1.3 Object actions panel (gpig_objact.cpp); all need GF_OBJ_PANEL + gpig_objcat.h check
    GF_OBJ_PANEL,    // readout: header, catalog rows, instance script, links (read-only)
    GF_OBJ_DATA,     // d0..d15 Data editor writes (TICK)
    GF_OBJ_MSGS,     // message sends: exact SendMessage 0x46D660 replica (TICK)
    GF_OBJ_PROCS,    // gamescript procs: RunScript 0x403010, KillThread 0x4012B0, op 0x26-0x28 replicas (TICK)
    GF_OBJ_LIFE,     // Wake / Sleep / Restart script / Fire output / Kill / Broadcast (TICK)
    GF_OBJ_VISUAL,   // BaseScript visual: remove body / reset label / hit poke / drop loot (TICK)
    // v1.4 (proxy v9.3b) Jump to + Noclip (gpig_player.cpp)
    GF_JUMPTO,       // Jump to (lock / #idx) + undo: JumpApply, floor probe, danger scan (TICK)
    GF_NOCLIP,       // noclip: phys bits, control lock, slot stubs (TICK); also needs GF_JUMPTO (exit placement)
    // v1.4 (proxy v9.3b) 120 fps physics fixes R1-R6 (proxy_phys.cpp). Proxy-level patches:
    // the proxy checks these lists itself with GPig_FeatSigsNow (works with [Overlay] Enabled=0); CheckSignatures logs them.
    GF_PHYS_ROPES,     // R1 [Display] FixRopes: OB_Rope Verlet step cave at 0x4828C3
    GF_PHYS_KNOCKBACK, // R2 [Display] FixKnockback: ExtMove decay disp32 0x4C03BF
    GF_PHYS_ROTATOR,   // R3 [Display] FixRotator: Rotator coast / spin-up disp32 0x44F50A / 0x44F3E6
    GF_PHYS_CLOTH,     // R4 [Display] FixCloth: cloth integrator caves 0x640A07 / 0x640A2D
    GF_PHYS_DAMPING,   // R5 [Display] FixPhysDamping: EX6D rigid-body damping caves 0x669A9F / 0x669EFC
    GF_PHYS_CAMEASE,   // R6 [Display] FixCamEase: camera ease factor cave 0x5311A6
    // v1.4 (proxy v9.3b) Level logic badge + readout (gpig_levellogic.cpp, generated gpig_levellogic.h): read-only
    GF_LEVELLOGIC,
    // v1.4 (proxy v9.3b) Experimental composed actions (Settings [Target] ExperimentalActions, default off): Revive /
    // Respawn (as variant) / Instant weaponise / Berserk variant. Built on GF_OBJ_MSGS + GF_ENEMY_OPS (GPFeatureOk).
    GF_EXP_ACTIONS,
    // v1.4 (proxy v9.3b part 1, stun fix after the user test 2026-11-09): the engine's timed stun MODE (Security 75 Hit/Stunned
    // = the Mooch hit + gamescript op 0x85 setter, generated gpig_stuntab.h). Built on GF_ENEMY_STUN + GF_ENEMY_MODES; without
    // it Stun uses the task route (damage stun + flash-path blind), which also stops camera detection.
    GF_ENEMY_STUN_MODE,
    // v1.5 (proxy v9.3c) Section warp (gpig_player.cpp, Level tab): the engine's in-map teleport to any PL_StartPoint of the
    // map, through a dev-hub alcove's own TR_LoadLevel message 0x10 or the GFM teleport request [0x9159D0] (sigs SW_*).
    // Built on GF_JUMPTO (gates, undo) + GF_LIVELIST (env-list walk); the alcove path also needs GF_OBJ_MSGS.
    GF_SECWARP,
    // v1.6 (proxy v9.4, the v9.3c.1 step) Level Select (proxy_levelselect.cpp). Proxy-level
    // patches like GF_PHYS_*: the proxy checks these lists itself with GPig_FeatSigsNow (works with [Overlay] Enabled=0) before
    // it patches; the lists contain its own sites, so CheckSignatures (before any proxy patch) logs the pre-patch state.
    GF_LS_DEVROWS,   // [Levels] LevelSelectDevLevels: populate GetRow rel32 0x5ECF01, GetFileInfo 0x64DD91 file check
    GF_LS_DEVLABEL,  // the [DEV] labels: populate name rel32 0x5ECF3F, text lookup 0x4902C0, wide string ctor 0x63962E
    GF_LS_BUTTONS,   // "Select Level" buttons: main menu 0x5EEC32 / Pause Menu 0x5EFDC9, bool binding, menu prologues
    GF_LS_PAUSE,     // [Levels] LevelSelectInPause: difficulty Back rel32 0x5EF8FE, Pause::Exit rel32 0x5A7458 (0x9125F4)
    // v1.6 (proxy v9.4) MCP link (gpig_rpc.cpp): engine trigger-message tap = thunks in vt slot 7 of the 155 trigger vtables
    // (observe only, [MCP] MessageTap, default 0). Dispatcher call sites + gpig_rpc.cpp GPTapTablesOk (155 slots, 33
    // prologues, generated).
    GF_MSGTAP,
    // kFeatSigs[] / kFeatNames[] (gpig_core.cpp) are positional: a new feature goes at the end of this enum and gets its entries
    // at the end of both lists, in the same order.
    // ---- v9.5 spcore begin ---- (positional: kFeatSigs[] / kFeatNames[] in gpig_core.cpp get the same entries at their end)
    // Spawner (gpig_spawn.cpp): GF_SPAWN = the core (create + 0x75 + despawn + records,
    // also needs GF_OBJ_MSGS); the others are sub-gates a feature checks with GF_SPAWN: clone (Duplicate), squad (attach),
    // aim (raycast placement, optional: the ray march replaces it), placed (placed-but-unspawned reasons and actions).
    GF_SPAWN, GF_SPAWN_CLONE, GF_SPAWN_SQUAD, GF_SPAWN_AIM, GF_SPAWN_PLACED,
    // ---- v9.5 spcore end ----
    // ---- v9.5 vision begin ----
    // v1.7 (proxy v9.5) Vision rows (gpig_vision.cpp, generated gpig_vision.h): handler+0x568 XCharacterVision + controller +0xCC.. fields.
    // Built on the enemy panel (class tables, TICK executor); the overlay shape also needs GF_HL_BOX (world projection).
    GF_VISION,
    // ---- v9.5 vision end ----
    // ---- v9.5 misc begin ----
    // msc_leveld name cache (proxy_mapnames.cpp): text lookup 0x4902C0 + EXFileSys::GetFileInfo 0x64DD91, read-only; checked by
    // the proxy with GPig_FeatSigsNow before each build. Without it MapName knows the campaign maps only.
    GF_MAPNAMES,
    // ---- v9.5 misc end ----
    GF_COUNT
};
bool GPFeatureOk(int f);
const char* GPFeatureName(int f);
const char* GPFeatureWhy(int f);
int GPSigsMatched();
int GPSigsTotal();

// ---- executor (actions run on the game thread only) ----
enum GPigAction {
    ACT_NONE, ACT_LEVELSELECT, ACT_HP_REFILL, ACT_HP_SET, ACT_GIVE_GADGETS, ACT_GIVE_UPGRADES,
    ACT_REFILL_AMMO, ACT_LIVES_SET, ACT_GOD_OFF, ACT_ENEMY,
    ACT_OBJ // v1.3: Object actions panel request (GPQueueObj)
};
bool GPQueue(int action, int a0, int a1);
bool GPSigOk(const char* name);     // one named signature from gpig_sigs.h matched at startup
const char* GPActionName(int a);
void GPDrainFrame();                // Present hook (front-end actions)
bool GPInstallTick();               // rel32 at 0x458A3A -> Hook_Tick -> 0x4730A0
extern volatile LONG g_godMode, g_infLives;

// ---- read-only game snapshot (filled under SEH on the main thread, drawn by the UI) ----
struct GPItem { DWORD hash; int count, max, cat; };
// v1.5 (proxy v9.3c): the Crosshair tab's trigger cone walk (GPCand / GPTrig / sel) is gone: the unified picker
// (GPGatherPick below) walks the live list once per frame, only while its list is drawn.
struct GPSnap {
    int flow; DWORD map; DWORD menuMgr, menuCur, menuReq; bool menuOk;
    bool playerOk; DWORD ent, darwin, mooch; bool entIsMooch; float pos[3]; float yawDeg;
    bool hpOk[2]; float hp[2], hpMax[2], block[2]; int hpItem[2], hpItemMax[2];
    bool livesOk; int lives, livesMax, difficulty;
    bool invOk; int nItems; GPItem items[192];
};
void GPGather(GPSnap* s);
const char* GPItemName(DWORD hash);
const char* GPFlowName(int f);
const char* GPTrigTypeName(int type);

// ---- live trigger list + type lookup (gpig_core.cpp, v1.1 picker fix) ----
// Type index from the trigger's vtable (reverse lookup over kGfTrigTypes). Dynamic (runtime-created)
// triggers have +0xFC = 0, so +0xFC alone cannot validate them. Returns -1 if the vtable is unknown.
int GPTrigTypeFromVt(DWORD vt);
// A live trigger: known vtable, +0xFC == type (placed) or +0xFC == 0 with MO family (dynamic), not dead.
bool GPTrigValidEx(DWORD t, int* typeOut); // caller holds an SEH frame
bool GPIsMOType(int type);
// Walks the env list [0x912B6C] (node = t+4, next = [t+8]) plus each child list [t+0x8C] (node {prev, next +4,
// trig +8}; depth <= 8, <= 20000 nodes). fn returns false to stop. Caller holds an SEH frame.
typedef bool (*GPTrigVisitor)(DWORD t, void* ctx);
int GPWalkLiveTriggers(GPTrigVisitor fn, void* ctx);
bool GPLiveListContains(DWORD t);           // caller holds an SEH frame

// ---- F15 enemy state switcher (gpig_enemy.cpp + gpig_enemy_ui.cpp) ----
// v1.3a (proxy v9.3a): actions come from the engine (registered modes x the generated
// gpig_modetab.h, motor functions, engine stun); no per-class groups. gpig_modetab.h / gpig_tags.h data is only
// included by gpig_enemy.cpp: the UI gets it through the GPEnemyMode* accessors below.
struct GPLock; // gpig_highlight.cpp (below)
struct GPEnemyRef { DWORD t, tVt, sub, item, h, hVt, ctrl, cVt; WORD idx; };
enum GPEnemyOp {
    EOP_NONE, EOP_WEAPONISE, EOP_DORMANT, EOP_HOLD, EOP_ALLY, EOP_UNALLY, EOP_KILL,
    // v1.5: EOP_CLEAR_STORED is gone (Advanced > More "Clear stored state" = OOP_CLEAR_STORED, any class with a key slot)
    EOP_EGG_WALK, EOP_BLENDER_LIVE, EOP_COFFEE_ARM, EOP_IRON_F5, // v1.3: d6 pokes (EggFan radius, Mouse roam) -> Data editor
    EOP_SETMODE,   // v1.3a: ia = mode id (registered + in the table; MotionSensor 5B redirects to 4C)
    EOP_STUN,      // v1.3a: fa = seconds (0 = engine/class default); ia = GPSTUN_* bits. v1.4 stun fix: engine route (mode / task)
    EOP_UNSTUN,    // v1.3a: 0x40CC40; v1.4 stun fix: mode route op 0x85(1, 0) / class end-stun message / 0x40CC40; ia = GPSTUN_*
    // v1.4 (proxy v9.3b) Experimental actions (GF_EXP_ACTIONS + [Target] ExperimentalActions); ia bit1 = confirmed (two clicks)
    EOP_INSTANT_WEAPONISE, // the engine's instant path 0x412719: Xf task want = is = 1, SetWeaponised(1), ctrl vt[8](4C)
    EOP_BERSERK_VARIANT,   // ia bit0: 1 = allied (trig+0x165 = 1, +0x164 = 0, ctrl+0xF4 = ally delay), 0 = hostile
    // v1.5 engine entry (generated kGPMEntries kind VT61 = gamescript op 0x85's setter ctrl vt[61], Security classes):
    // ia bit0 = power (0 = op 0x85(0): power off + vt[8](75), 1 = op 0x85(1, 0): power on, the mode's update leaves now);
    // ia bit1 = confirmed (two clicks). Feature GF_ENEMY_STUN_MODE (its signatures cover the setter + the 75 cycle).
    EOP_DEVICE_POWER,
    // ---- v9.5 vision begin ----
    EOP_VISION,    // v1.7: ia = GPVIS_* field (range / yaw / pitch / reset), fa = value (m / deg); gpig_vision.cpp, feature GF_VISION
    // ---- v9.5 vision end ----
    // ---- v9.5 enemy begin: F13 Force stun ----
    // the class's own Stunned mode entered directly (vt[8], + the stun task when that mode waits on it); ia bit0 = confirmed
    // (always two clicks), fa = seconds (0 = class default). Gates: GF_ENEMY_STUN + GF_ENEMY_MODES + the Modes row's ModeGate.
    EOP_FORCE_STUN,
    // ---- v9.5 enemy end ----
    EOP_COUNT
};
enum { GPDORM_STICKY = 1, GPDORM_CONFIRMED = 2 }; // EOP_DORMANT ia bits
enum { GPSTUN_CONFIRMED = 1, GPSTUN_BLIND = 2 };  // EOP_STUN / EOP_UNSTUN ia bits (bit0 keeps its v9.3a meaning)
// v1.4 stun fix: engine facts for Stun / Unstun, filled by the full
// readout (GPGatherEnemy) and re-derived from live memory in the TICK. route: GPSTUN_ROUTE_MODE = the class's timed stun
// mode (Security 75 = the Mooch hit), GPSTUN_ROUTE_TASK = the damage stun (task + class reaction vt[21]) + flash-path blind.
enum { GPSTUN_ROUTE_TASK = 0, GPSTUN_ROUTE_MODE = 1 };
struct GPStunFacts {
    bool ok;                         // facts readable (tables ok, controller known)
    BYTE w695; bool modeFeat;        // h+0x695 (weaponised); GF_ENEMY_STUN_MODE ok and gpig_stuntab.h matches the exe
    int route; short smRow, reactRow; // gpig_stuntab.h rows (-1 = none)
    bool smOn; BYTE power; float smTimer, engDur; bool engDurKnown; DWORD stunModeId;
    const char* noModeWhy;           // smRow >= 0 but the mode route is not used: why ("" = used / n.a.)
    bool softMode; const char* softWhy; // route M: ModeGate soft-lock (0x37 / res-1 owner CutScene, GameScript, Carried)
    bool koMode, restunMode;         // current mode creates a FLT_MAX stun once (KO) / every update (RESTUN)
    bool task; float taskSecs; bool fltMax, hasFn; BYTE retrig;
    BYTE react; bool pathOk, srcOk;  // GPSR_* of ctrl vt[21]; SpeakerWall path present; player handler valid
    bool awOk; float blind, ownBlind; BYTE vision; // aw+0xC now / GPigMAN's remaining share; vision 0xFF = no type-1 sense
    int senses;                      // v1.5: sense count aw+0x3C (0x539D70 loop), -1 = n/a (the per-sense on flag is UNKNOWN)
    bool flashImmune;                // trig d4 bit3 (0x5B1CE5): the engine flash never blinds/stuns it
    WORD endMsg; bool prog;          // class end-stun message (0 = none); a Level-logic gate device (self or live link)
    bool shieldFltMax; int shieldOthers; bool shieldLink; // Dish vt[21] 0x575A00: trig+0x2C != 0, other dishes on the shield
    DWORD vt20Mode, vt20Site, vt20Fn; // ctrl vt[20] override (damage-path stun decision) and the mode it tests (0 = none)
    DWORD attackSite;                // current mode attacks without a stun / sense check (0 = n.a.)
    bool watch; float watchLeft;     // GPigMAN deletes an orphan task (no Stunned function) after watchLeft s
    // ---- v9.5 enemy begin: F13 (gpig_stuntab.h kGPSReads = which mode code looks at the stun task; class Stunned mode) ----
    bool rdTabOk;                    // the current mode is in the table and kGPSReads matched the exe
    int rdRow;                       // kGPSReads row of the current mode (the 'present / gone -> mode' one first), -1 = none:
                                     // the mode's own code never looks at the stun task (static; the controller-level code and
                                     // the Stunned motor function are not covered)
    DWORD rdSite, rdTo;              // read site VA, mode it switches to (0 = the read is not of that shape)
    BYTE rdWhen;                     // GPRDW_*: switches while the task is present / once it is gone / 0 = n/a
    DWORD rdReader;                  // rdRow < 0: a mode this one hands over to directly (generated transition column) whose code reads the
                                     // stun task (0 = none)
    DWORD forceMode;                 // the class's Stunned mode registered on this controller (generated), 0 = none
    BYTE forceKind;                  // GPFS_*: 1 task mode (needs the task), 2 timed stun mode, 3 knock-out, 4 re-stun
    // ---- v9.5 enemy end ----
};
enum { GPFS_NONE = 0, GPFS_TASKMODE = 1, GPFS_TIMED = 2, GPFS_KO = 3, GPFS_RESTUN = 4 }; // GPStunFacts.forceKind
enum { GPRDW_NONE = 0, GPRDW_PRESENT = 1, GPRDW_ABSENT = 2 };                              // GPStunFacts.rdWhen (= GPSRW_* of gpig_stuntab.h)
// Short state tag for the candidate lists (v9.1.1, user request 2026-11-09): kind picks the colour.
enum { GPST_NA = 0, GPST_DORMANT, GPST_WEAPONISED, GPST_ALLIED, GPST_TRANSIENT, GPST_DEAD, GPST_NOTSPAWNED, GPST_UNKNOWN };
// mode categories / flags as in gpig_modetab.h (static_assert'ed in gpig_enemy.cpp)
enum { GPMCAT_FREE = 0, GPMCAT_STICKY = 1, GPMCAT_CONFIRM = 2, GPMCAT_BLOCK = 3 };
enum { GPMM_OK = 0, GPMM_NOTAB, GPMM_MISMATCH, GPMM_BADOBJ }; // live mode vs table row
struct GPEnemyMode { DWORD id; short row; BYTE match; BYTE pad; };
struct GPEnemyFn { DWORD fn, vptr, mode, mask, prio; short tab; BYTE kind; BYTE stunned; }; // motor function (h+0x4C0 list)
enum { GPPH_NONE = 0, GPPH_ROBOT, GPPH_LANDING, GPPH_REVERTING, GPPH_BLOCKED, GPPH_APPLIANCE, GPPH_ANIMATING, GPPH_NOOWNER };
struct GPEnemy {
    GPEnemyRef ref;
    int type; char trigClass[48]; DWORD sub, state, gflags, d4, d6; WORD idx; bool isTemplate, isDynamic;
    float pos[3]; float dist;
    bool hasBody; WORD itemFlags;
    bool isEnemy; char handlerClass[48]; DWORD hSize;
    int ctrlRow; const char* ctrlName; DWORD cSize; int route; int ctrlFlags; // kGPMCtrls row, GPMR_* route, GPMC_* flags
    DWORD charId; bool rowOk; const char* niceName; int rowHack; float rowAllySecs; int rowSpawnWeap;
    DWORD rowScanPlain, rowScanWeap; bool rowScanOk;
    bool modeOk; DWORD mode, prevMode; int curRow; int nModes; GPEnemyMode modes[32];
    BYTE b694, b695, b697; bool xfOk; BYTE want, is; bool dying;
    float hp, hpMax; DWORD ctrlB0, ctrlB4, ctrlB8, ctrlBC; float allyT;
    DWORD scanId; int scanKind;           // 0 none, 1 plain (row+0x58), 2 weaponised (row+0x5C), 3 Blender liquid, 4 other
    DWORD key; bool keyValid; int stored;  // object-state table 0x91385C (0 none, 1 weaponised, 2 dead)
    bool parentOk, ironSquadOk;            // leave rules: trig+0x94 != 0 (A7 exit 0x58CFCF); 0x540070(0x1F0000BF) replica
    // motor functions (v1.3a, full readout only)
    bool motorOk; int nFns; GPEnemyFn fns[24]; int owner[4]; // owner[L] = fns index holding resource bit 1<<L, -1 = none
    int fnXf, fnStun, fnFly;               // first function of that kind, -1 = none
    DWORD xfMode; bool moveTask; float moveSpeed; bool flyTask; BYTE flyLand; bool idleTask; DWORD idleAnim; bool airborne;
    bool stunTask; float stunSecs, stunElapsed; BYTE stunRetrig; bool stunned; float stunDefault; bool msensorDur;
    GPStunFacts sf;                        // v1.4 stun fix (full readout only)
    int phase; char phaseText[96];         // GPPH_* (dormant animation readout)
    BYTE eggWalk; bool eggOk; BYTE ironF5; bool ironOk; DWORD blenderLive; bool blenderOk; BYTE coffeeArm; bool coffeeOk;
    BYTE berserk164, berserk165;
    char label[64]; char mods[128]; char variant[200];
};
// v1.5 (proxy v9.3c, user answer 2026-11-09 "lock required"): the readout is the LOCK only (no candidate walk, no unlocked
// scan target / aim pick: the unified picker lists candidates, and every action needs the lock).
struct GPEnemySnap {
    int flow; bool inGame;
    bool selOk; GPEnemy sel; char why[96]; // sel = the locked MO_ trigger
};
void GPGatherEnemy(GPEnemySnap* s, const GPEnemyRef* locked); // Present/EndScene, SEH inside; locked NULL = nothing
bool GPQueueEnemy(const GPEnemyRef& ref, int op, int ia, float fa);
const char* GPEnemyOpName(int op);
int GPEnemyOpFeature(int op);             // GF_ENEMY_OPS / _MODES / _STUN
void GPEnemyRunOp(const GPEnemyRef& ref, int op, int ia, float fa); // TICK drain only (called by RunAction)
void GPEnemyTick();                       // TICK body (flow 3): dormant v2 job + trace
void GPEnemySetTrace(const GPEnemyRef* ref); // continuous trace of one target (NULL = off); main thread
bool GPEnemyTablesOk(const char** why);   // controller / motor-fn tables vs the exe (run once from CheckSignatures)
const char* GPEnemyPending();             // description of the running dormant job (or "")
bool GPEnemyCancelPending(DWORD t = 0, const char* by = "the user"); // main thread: stop the dormant job (t = 0: any; else only on that
                                          // trigger) (logged); false = none
DWORD GPEnemyPendingTrig();               // trigger of the running dormant job, 0 = none
const char* GPEnemyModeName(DWORD ctrlVt, DWORD mode, char* buf, size_t cap); // table name or hex
int GPEnemyStateTag(DWORD t, int type, char* buf, size_t cap); // overlay frame: GPST_* for a live MO_ trigger, -1 = n/a
void GPEnemyStateText(int kind, const char* text);               // gpig_enemy_ui.cpp: coloured tag (ImGui)
// v1.5 action tiers: engine = the engine's own entry; replay = a replayed multi-step engine sequence;
// raw = one step / poke the engine may undo (Advanced only). gpig_enemy_ui.cpp: coloured tag text (ImGui).
enum { GPTIER_ENGINE = 0, GPTIER_REPLAY = 1, GPTIER_RAW = 2 };
void GPTierTag(int tier);
void GPEnemyCancelAll();                  // drop the dormant job + trace (exception path)
const char* GPEnemyNiceName(DWORD t);     // msc_chrctr display name of an MO_ trigger, or NULL; caller holds an SEH frame
// v1.3a UI helpers (gpig_enemy.cpp owns gpig_modetab.h). Mode view = the same gates the TICK op re-checks.
struct GPEnemyModeView {
    DWORD id; int cat; bool current, confirm, redirect; const char* why; // why = disabled reason (NULL = enabled)
    const char* confirmWhy;                                              // non-NULL: extra two-click reason (not a crash)
    char name[48]; char tags[160]; char tip[1400]; char whyBuf[160];
};
void GPEnemyModeViewOf(const GPEnemy& e, int i, GPEnemyModeView* v); // i = index into e.modes
const char* GPEnemyRouteText(const GPEnemy& e);                       // dormant route (table) in words
const char* GPEnemyDormantWhy(const GPEnemy& e, char* buf, size_t cap, bool* confirm); // "" = enabled
const char* GPEnemyHoldNote(const GPEnemy& e);                         // "" or why Hold also switches to 5C
// v1.4 stun fix: "" = enabled; *confirm = two clicks with *confirmWhy (the same gates the TICK re-derives)
const char* GPEnemyStunWhy(const GPEnemy& e, bool* confirm, const char** confirmWhy);
const char* GPEnemyUnstunWhy(const GPEnemy& e, bool* confirm, const char** confirmWhy);
const char* GPEnemyStunReactName(const GPEnemy& e);                    // class stun reaction (ctrl vt[21]) in words
// ---- v9.5 enemy begin: F13 / F12 ----
// Force stun (EOP_FORCE_STUN): "" = enabled; *confirmWhy = what the two clicks acknowledge ("" none). The row exists only
// when GPEnemyForceStunMode(e) != 0 (the controller has a Stunned mode in the generated tables).
const char* GPEnemyForceStunWhy(const GPEnemy& e, const char** confirmWhy);
DWORD GPEnemyForceStunMode(const GPEnemy& e);
// what the current mode's own code does with the stun task (generated kGPSReads), in words, for the Stun row / tooltips
void GPEnemyStunReadText(const GPEnemy& e, char* buf, size_t cap);
// "" or a note for the Saberlize / Freeze rows: the current mode's update reads none of the flags 694 / 695 / 697 (generated
// derive kind), so the flag alone does not change its AI mode
const char* GPEnemyFlagNote(const GPEnemy& e);
// Job events (EventsPresent): the running phase (no elapsed time, so it changes only when the phase does) and the result of
// the last ended job, with a sequence number that rises when a job ends (also a job that started and ended in one tick).
struct GPJobInfo { bool active; DWORD endSeq; char phase[120]; char result[160]; };
void GPEnemyJobInfo(GPJobInfo* o);        // the Make dormant job (main thread)
void GPObjXJobInfo(GPJobInfo* o);         // the experimental Revive / Respawn job (main thread)
// ---- v9.5 enemy end ----
const char* GPEnemyFnName(const GPEnemyFn& f);                         // motor function class name
// v1.5 (unified tab spec 5.3) follow-up prediction: what the engine does after this controller is switched into `target`,
// simulated over the live 694 / 695 / 697 / Transform is with the VERIFIED base decision trees (gen ver 3 derive): Inactive
// 0x5B0C30, 4B 0x5B0C80, 4C 0x5B0CD0, 5C 0x5B0D20, Transform 0x5B17B0; owner modes hold; at most 4 steps. entering = false:
// the controller is already in `target` (no enter side effect). Text e.g. "-> 20 -> 4C (<= 2 updates)". Returns GPPRED_*.
enum { GPPRED_STAYS = 0, GPPRED_MOVES = 1, GPPRED_UNKNOWN = 2 };
int GPEnemyPredictAfter(const GPEnemy& e, DWORD target, bool entering, char* buf, size_t cap, DWORD* firstNext = NULL);
// v1.5 generated engine entries into a mode (gpig_modetab.h kGPMEntries) of the enemy's controller: kind = GPENT_* (= GPME_*)
enum { GPENT_ONDAMAGE = 1, GPENT_VT19 = 2, GPENT_VT22 = 3, GPENT_VT61 = 4, GPENT_MSG = 5 };
struct GPEnemyEntryView { DWORD mode; int kind; WORD msg; DWORD fn, site; bool inferred; int modeIdx; const char* label; };
int GPEnemyEntriesOf(const GPEnemy& e, GPEnemyEntryView* out, int max); // modeIdx = index into e.modes (-1 = not registered)
void GPEnemyFrame();                      // GPDrainFrame (Present): [Target] TraceModes = continuous trace of the locked enemy
// v1.5 unified Target tab widgets (gpig_enemy_ui.cpp, ImGui) for the LOCKED enemy (snap = GPGatherEnemy of the lock).
// Rows of the caller's 4-column Actions table (col 0 primary 150*s, col 1 secondary 110*s, col 2 tier, col 3 params +
// one line): Saberlize, Make dormant (+ sticky), Freeze AI / Unfreeze, Stun / Unstun (+ seconds, Blind), Ally / Un-ally,
// Kill, then the generated engine entries of this controller. The row set depends only on the controller: it never
// changes while locked; a refused row stays, disabled, with the reason. Returns the row count.
int GPEnemyDrawActionRows(const GPEnemySnap& snap, const GPLock* lk);
void GPEnemyStateLineText(const GPEnemy& e, char* buf, size_t cap); // "Saberlized 0 | AI Dormant (4B) | Look 0/0 | ..."
int GPEnemyWarningText(const GPEnemy& e, char* buf, size_t cap);    // one line; 0 = "(state consistent)", 1 = warning
void GPEnemyDrawRawModes(const GPEnemySnap& snap); // Advanced: TreeNode "Controller modes###emodes" (safety tag + follow-up)
void GPEnemyDrawFields(const GPEnemySnap& snap);   // Advanced: TreeNode "Fields###efields" (size-checked pokes), if any match
void GPEnemyDrawDetails(const GPEnemy& e, bool keyShown = false); // keyShown: object Details has the key line. Details: TreeNodes "Enemy readout###edet", "Stun###estund", "Motor functions###emotorfns"
// v1.4 experimental variants (engine data): class files of an MO_ trigger vtable = vt[18] charId getter (constant only)
// -> msc_chrctr row (0x5352E0 replica) +8 skin, +0xC anim. false = no constant charId or no row. Caller holds an SEH frame.
bool GPEnemyVtFiles(DWORD trigVt, DWORD* charId, DWORD* skin, DWORD* anim);
const char* GPEnemyChrName(DWORD charId); // msc_chrctr display name or NULL
// v1.5 unified "Target" tab (gpig_target_ui.cpp): fixed block (banner, picker,
// lock row, identity, state, warning, jobs / last result) + the scrolling body ##tbody. pinned = the full window is pinned
// (NoInputs): the body child is NoInputs + NoScrollbar too.
void DrawTargetTab(bool pinned);
// The compact pinned view (Ctrl+Insert while the Target tab is selected, [Overlay] PinnedCompact=1): a separate small
// window ###gpigpin at (x, y) with 5 lines (lock, state, warning, job / last result, what is in the aim). Overlay frame.
void GPTargetDrawPinnedCompact(float x, float y);
// Two-click "Really?" buttons shared by the Target tab sections (gpig_enemy_ui.cpp): one armed button at a time APP-WIDE;
// key = (op, trigger). need = false: plain button with the same ImGui ID. why != "" disables it with that tooltip.
// v9.3b review fix: a two-click button is always as wide as the wider of its label and "Really?" (or minW, if wider), so
// it neither shrinks under the mouse after the first click nor pushes its neighbours. GPOpButton: width 0 = auto.
bool GPOpButton(const char* label, const char* why, float width = 0.0f);
bool GPConfirmButton(const char* label, const char* why, int op, DWORD t, bool need = true, float minW = 0.0f);
int GPConfirmArmedOp(DWORD t);            // the op armed for trigger t (3 s window), 0 = none
void GPConfirmKeep(DWORD t);              // disarm a button armed for another trigger (the Undo jump key is not target-bound)
// v1.5: the Jump buttons share the one armed slot (the TICK arms it after its danger scan; main thread only)
void GPConfirmArm(int op, DWORD t);       // arm (op, t) now: the button shows "Really?" for 3 s
void GPConfirmDisarm(int op);             // disarm if op is the armed one (0 = whatever is armed)
enum { GPKEY_JUMP_FORCE = 0xA0000, GPKEY_JUMP = 0xA0001, GPKEY_JUMP_UNDO = 0xA0002 }; // Jump keys (t: the lock / 0 for Undo)
enum { GPKEY_SECWARP = 0xA0003 }; // v1.5 Level tab Section warp rows (t: the PL_StartPoint)
// op key ranges: EOP_* (enemy state), 0x1000 + mode (Modes; mode ids end below 0x100) and 0x1100..0x1102 (enemy device power /
// Force stun), 0x10000.. (Object actions, gpig_objact.cpp), 0xA0000.. Jump / Section warp, 0xD0000..0xDFFFF spawner,
// 0xE0000..0xEFFFF Doorway block, 0xF1000 Unload area, 0xC00000 + 16-bit hash (Respawn as variant)

// ---- Object actions panel (gpig_objact.cpp, v1.3 / proxy v9.3) ----
// ONE engine-driven panel for ANY locked trigger: header + d0..d15 Data editor, quick actions, Messages (catalog rows
// from the generated gpig_objcat.h + the live onmessage script), Visual / animscript, Script procs, Lifecycle,
// Links & contents (OB_Container), action Log with a 60-tick watch. gpig_objcat.h is included by gpig_objact.cpp only.
struct GPObjRef { DWORD t, tVt, sub, map; WORD idx; WORD pad; }; // fingerprint {t, [t], +0x104, [0x8FC8C4], +0x134}
enum GPObjOp {
    OOP_NONE, OOP_SEND, OOP_SETDATA, OOP_RUNPROC, OOP_STOPPROC, OOP_PAUSEPROC, OOP_RESUMEPROC, OOP_RESTARTPROC,
    OOP_WAKE, OOP_SLEEP, OOP_RESTART_SCRIPT, OOP_FIRE, OOP_KILL, OOP_BROADCAST,
    OOP_BS_REMOVEBODY, OOP_BS_RESETLABEL, OOP_BS_HITPOKE, OOP_DROPLOOT, OOP_SPAWN_CONTENTS,
    // v1.4 (proxy v9.3b) Experimental actions (GF_EXP_ACTIONS): start a multi-tick job (GPObjTick), one at a time
    OOP_XREVIVE,   // placed MO_: clear stored -> (body gone) -> 0xBB -> 0x75
    OOP_XRESPAWN,  // placed MO_: 0x21 -> body gone -> variant write (a = GPXV_*) -> stored 2 cleared -> 0xBB -> 0x75
                   // (v1.6: 0x21, not 0x79: the engine's wake respawns a 0x79-despawned MO_ in the same frame)
    OOP_CLEAR_STORED, // v1.5: object-state table entry of the class's labelled KEY slot -> 0 (0x476CE0; only if non-zero)
    OOP_COUNT
};
// OOP_XRESPAWN variant (GPObjReq.a): GPXV_SLOT: b = value, args[0] = d-slot; GPXV_CLASS: b = trigger vtable, args[0] = type
// index (+0xFC), args[1] = subtype (+0x104). name = label. Re-derived and re-checked in the TICK before the write.
enum { GPXV_NONE = 0, GPXV_SLOT = 1, GPXV_CLASS = 2 };
enum { GPOQ_CONFIRMED = 1, GPOQ_RAW = 2 }; // GPObjReq.flags
struct GPObjReq {
    GPObjRef ref; int op; int flags;
    DWORD via;               // v1.5 lock rule: the LOCKED trigger this request was issued from (= ref.t, or the lock whose
                             // parent / link ref is, e.g. "Enable parent"); GPQueueObj and the core drain refuse it otherwise
    DWORD a, b;              // SEND: a = msg; SETDATA: a = slot, b = value; procs: a = proc, b = entry id (0 = none);
                             // BROADCAST: a = msg; HITPOKE / DROPLOOT: a = mask; RUNPROC: b = id, args below
    DWORD item, h, s;        // body / handler / script object captured by the UI (re-checked in the TICK)
    int args[3]; DWORD v7;   // RUNPROC: proc arg values (args with var 0 skipped), v7 for an onmessage run
    char name[16];           // RUNPROC..RESTARTPROC: proc name (fingerprint, NUL-terminated)
};
bool GPQueueObj(const GPObjReq& r);       // UI thread: feature gate + queue (TICK drain)
const char* GPObjOpName(int op);
int GPObjOpFeature(int op);
int GPObjRunOp(const GPObjReq& r);        // TICK drain only (RunAction): 0 done / refused, 2 = retry next tick
void GPObjTickBegin();                    // TICK body start: per-tick message limiter
void GPObjTick();                         // TICK body after the drain: 60-tick watch, asleep-script lookup
void GPObjCancelAll();                    // exception path: drop the watch
void GPObjExpired(const GPObjReq& r);     // core Drain: an ACT_OBJ request expired (3 s): panel log line
bool GPObjTablesOk(const char** why);     // gpig_objcat.h vs the exe (handlers, classes), from CheckSignatures
struct GPLock;
// v1.5 (proxy v9.3c) section exports for the unified Target tab. Each
// draws one section of the LOCKED trigger lk (NULL or an unreadable snapshot = nothing / the reason), from one snapshot per
// ImGui frame, inside its own PushID scope; headers keep their ### IDs. Order and default-open state = the caller's.
const char* GPObjSnapWhy(const GPLock* lk);   // "" = the sections can draw; else why not (gate / level / gone)
// Rows of the caller's 4-column Actions table (col 0 primary button 150*s, col 1 secondary 110*s, col 2 tier tag 56*s,
// col 3 params + one-line explanation): Quick rows (catalog + visual-keyed Open), Drop loot, Spawn contents, Enable
// parent. The set of rows depends only on the class / visual file / parent, so it never changes while locked. Returns
// the row count.
int GPObjDrawActionRows(const GPLock* lk);
void GPObjDrawStateLine(const GPLock* lk);    // one line: awake | gf | last msg | slot-bit names (door d6) | key = stored
void GPObjDrawMessages(const GPLock* lk);     // "Messages (n)###omsgs" (non-MO, open) / "###omsgsmo" (MO, closed); cue rows too
void GPObjDrawScript(const GPLock* lk);       // "Script procedures###oscript"
void GPObjDrawLifecycle(const GPLock* lk);    // "Lifecycle###olife": Wake, Sleep, Restart script, Fire output, Kill (non-MO),
                                              // Remove body / Reset label (BaseScript)
void GPObjDrawLinks(const GPLock* lk);        // "Links & contents###olinks": a click on a link locks it
void GPObjDrawDetails(const GPLock* lk);      // content of the caller's Details header: identity, state bits, persistence,
                                              // body / handler, position / family / pointers, TreeNode "Visual###ovis"
bool GPObjDetailsHasKey(const GPLock* lk);   // fix step: GPObjDrawDetails prints the persistence key line (the enemy readout skips its own)
void GPObjDrawData(const GPLock* lk);         // TreeNode "Data d0..d15###odata" / "###odatamo" (Advanced)
void GPObjDrawRaw(const GPLock* lk);          // TreeNodes "Raw message###oraw" (id field, Send raw, Broadcast to links) and
                                              // "More###omore" (Kill trigger only (MO), Clear stored state, Hit poke)
void GPObjDrawExperimental(const GPLock* lk); // "Experimental###oexp" (closed), nothing while [Target] ExperimentalActions = 0
void GPObjDrawLog();                          // "Action log###olog" (open, fixed-height child)
// v1.5: a message Send button with the Messages section's gates / two-click rule / key (0x20000 + id) for the lock, e.g.
// a generated engine entry routed through a message (TableLamp DA / DB). Tooltip = the catalog row. Returns true if queued.
bool GPObjDrawSendButton(const GPLock* lk, DWORD msg, const char* label, float minW);
// v1.5 fixed "last:" line (F8) and the pinned compact view: the latest Action log result ("#n op ...: result | +k: diff"),
// "" = none yet. Main thread.
const char* GPObjLastResult();
// v1.5 (TICK only): the state before an enemy op; the next GPObjWatchStart on the same trigger then logs the before -> after
// diff ("now: ...") like an Object action does.
void GPObjWatchBefore(DWORD t, DWORD tVt, DWORD sub, WORD idx);
// v1.5 engine-data accessors for the picker (gpig_objcat.h stays in gpig_objact.cpp). Callers hold an SEH frame.
enum { GPFAMF_THING = 1, GPFAMF_ENEMY = 2 };      // = GPOCF_* (static_assert'ed)
int GPObjFamilyFlags(DWORD fam, const char** name); // generated family table: GPFAMF_* bits, -1 = family not in the table
bool GPObjIsContainer(DWORD t);                    // class OB_Container (GPOCC_CONTAINER) or IO_Container visual t+0x11C
int GPObjStateText(DWORD t, int type, char* buf, size_t cap); // non-MO state tag: awake/asleep/dead/disabled + first
                                                   // GPSB_STATE bit name (door LOCKED/OPEN) / box opened; returns GPST_*
void GPObjLogLine(const char* fmt, ...);  // v1.4: one Action log line (main thread; also GPLog), e.g. from an enemy op
// ---- v9.5 misc begin ----
void GPObjLogAudit(const char* fmt, ...); // gpig_rpc.cpp: the MCP link's own "[MCP] #N method {...}" line: Action log + event src mcp, not GPLog'd again
// ---- v9.5 misc end ----
// v1.5 (TICK only): start the Action log's 60-tick watch on a trigger after an action outside GPObjRunOp (enemy ops): it logs
// the state diff incl. the enemy parts (695, AI mode, Look want/is, stored, stun task) and the observed AI mode at +1 / +10.
void GPObjWatchStart(DWORD t, DWORD tVt, DWORD sub, WORD idx, const char* what);
// v1.4 stun fix (TICK only): send a class message through the Messages section's path (hard gates, one message per
// trigger per tick, onmessage-busy check, exact 0x46D660 replica). 0 = sent (*r), else refused with *why.
int GPObjSendNow(DWORD t, DWORD msg, int* r, const char** why);
const char* GPObjXPending();              // v1.4: running experimental job ("" = none), main thread
bool GPObjXCancel(DWORD t = 0, const char* by = "the user"); // v1.4: stop the experimental job (t = 0: any; else only on that
                                          // trigger) (logged); false = none
// ---- v9.5 object begin ----
// MCP parity with the Target tab's catalog message rows (entity.actions / entity.invoke). One row per message id of the
// target's class (0x4108xxxx ids only; other full ids stay reachable through the raw send), built by the same code as the tab
// (ViewSend: feature, flow, catalog block, hard gates, two-click tags). Keys: GPOK_MSG + (msg & 0xFFF) for a message row,
// GPOK_AREA_* for the parent rows. The Disable / Enable rows are the message rows 0x21 / 0x22 (key GPOK_MSG + 0x21 / 0x22).
enum { GPOK_MSG = 0xF0000, GPOK_MSG_END = 0xF1000, GPOK_AREA_UNLOAD = 0xF1000, GPOK_AREA_ENABLE = 0xF1001, GPOK_END = 0x100000 };
enum { GPOG_ACTIONS = 1, GPOG_MESSAGES = 2 };                  // GPObjActRow.group: the tab's Actions table / Messages table
struct GPObjActRow {
    DWORD key; int group;
    char label[80], note[400], why[240], confirmWhy[480];      // why "" = enabled; confirmWhy only when confirm
    bool confirm, raw, toParent;                               // toParent: the request goes to the slot-7 parent, via = the focus
    DWORD msg;
    GPObjRef target;                                           // where the TICK sends the message (the trigger itself or its parent)
};
// The notes of two lifecycle rows: Sleep of an enabled child of an awake parent is re-woken by the update loop, and RemoveBody
// skips the engine's body release (statics / doors keep their collision + shadow caster).
struct GPObjLifeNotes {
    bool sleepWarn, removeWarn;
    char sleep[560];        // long text (tooltip / confirm reason); sleepWarn = the row must warn
    char removeShort[200];  // one line
    char removeLong[900];   // tooltip / confirm reason
};
// Main thread only (overlay frame or the RPC drain at Present); reads game memory under SEH. Returns the row count; *why is
// "" or the reason no row could be built (not in a level, target gone). life may be NULL.
int GPObjActionRows(const GPObjRef& ref, GPObjActRow* out, int max, GPObjLifeNotes* life, const char** why);
bool GPObjActionRowOf(const GPObjRef& ref, DWORD key, GPObjActRow* out, const char** why); // false: no such row / unreadable (*why)
bool GPObjLifeNotesOf(const GPObjRef& ref, GPObjLifeNotes* out);
// ---- v9.5 object end ----

// ---- Level logic (gpig_levellogic.cpp, v1.4 / proxy v9.3b; generated gpig_levellogic.h) ----
// Static per-map tables for the 27 campaign maps, keyed by (map file hash [0x8FC8C4], trigger record index u16 t+0x134).
// Runtime-created clones (t+0xFC = 0) show their spawn template's entry when the table marks it TEMPLATE. Read-only:
// overlay frame (main thread), own SEH. Tiers (= GPLT_* in the generated header, static_assert'ed):
enum { GPLL_NONE = 0, GPLL_GATE, GPLL_STEP, GPLL_PHYS, GPLL_TUTORIAL, GPLL_PUZZLE, GPLL_EFFECT };
struct GPLLInfo {
    int tier, role; DWORD flags; WORD idx; bool viaTemplate, swapUnsafe;
    const char* tierName; const char* roleName; const char* reason; const char* audit; // static strings
};
bool GPLevelLogicOf(DWORD t, GPLLInfo* out);  // false = no table for this map or no entry for this trigger
bool GPLevelLogicProgression(DWORD t);        // tier GATE / STEP / PHYS / PUZZLE (replaces the hand-made device list)
void GPLevelLogicBadge(DWORD t);              // ImGui: coloured tier tag ("-" = no entry) + tooltip (reason, flags)
void GPLevelLogicDraw(const GPLock* lk);      // Target tab "Level logic" section: chain with live values, in/out edges

// ---- shared target lock + highlight of the locked target (gpig_highlight.cpp, v1.2 / proxy v9.2) ----
// ONE lock for the Target tab (v1.5: the Crosshair tab is gone), its readouts/ops and the Home grab. User decision
// 2026-11-09 "Glow only when locked": only the locked target glows, also with the menu closed, until Release; an ENEMY
// that dies (body removed), any trigger that despawns/dies/is freed, or a level change drops the lock silently (checked
// every Present). Non-enemy targets keep the lock when their visual goes away (box broken / asleep out of range).
struct GPLock {
    DWORD t, tVt, sub, map; WORD idx; int type; // identity at lock time: trigger, vtable, +0x104, +0x134, [0x8FC8C4]
    bool mo;                                    // MO_ type with family 0x1E000002 (drives the Target tab's Enemy section)
    bool hadBody; DWORD item;                   // body [t+0xE8] seen while locked; going away = died (MO_ only)
    DWORD serial;                               // changes on every set/clear
    char name[64];                              // label: chrctr name or trigger class, plus " #idx"
};
bool GPLockSet(DWORD t, const char* niceName); // flow 3/4, any live trigger; reads under SEH only; false = refused (logged)
int GPLockClear(const char* why);              // USER Release: drop + cancel the jobs on it (returns how many); the ghost is restored by
                                               // the next Present (main thread)
bool GPLockGet(GPLock* out);                   // false = no lock
// v1.5 lock rule (user answer 2026-11-09: every action needs the LOCK): true when the current lock is this identity
bool GPLockIs(DWORD t, DWORD tVt, DWORD sub, WORD idx);
void GPHighlightInit();                        // GPig_OnDirect3DCreate9, before g_gpActive
void GPHighlightPresent();                     // Present hook after GPDrainFrame: lock upkeep + native ghost writes
void GPHighlightTick();                        // TICK body (flow 3): ScanBounds of the locked target (own SEH)
bool GPHighlightWantsFrame();                  // run the ImGui frame although the menu is closed (box drawable)
void GPHighlightDraw(float bbW, float bbH);    // inside the ImGui frame: box/label/edge arrow (background draw list)
// v1.5 hover preview ([Overlay] HoverPreview, user answer 2026-11-09): a thin cyan ImGui box around trigger t for THIS frame
// only (background draw list). Reads only (own SEH; t must be a live trigger); no game writes, no glow (the glow stays
// lock-only). Called by the Target tab while the menu is open and a list / Links / Level-logic row is hovered.
void GPHighlightPreview(DWORD t);
const char* GPHighlightStatus();               // one-line state for the UI (main thread)
bool GPParseColor(const wchar_t* s, float* rgba); // "R,G,B,A" floats 0..1 (clamped); false = keep the old value

// ---- hotkeys, pinned mode, grab, toast (gpig_hotkey.cpp, v1.2 / proxy v9.2) ----
// v1.4: GPHK_NOCLIP is a hotkey; GPHK_NC_UP .. GPHK_NC_BOOST are HELD keys (GPHotkeyIsHeld): never matched as hotkeys.
// GPHK_MISSILE and GPHK_VR_FOURS ([VR] FoursKey, first-person Darwin's all-fours key) are hotkeys whose press raises
// nothing: each is swallowed and hidden from the game while held, and gpig_missile.cpp / gpig_vr_fp.cpp poll the real key
// in the TICK (no modifiers; Mouse 4 / Mouse 5 allowed for these two slots only).
enum { GPHK_TOGGLE = 0, GPHK_PIN, GPHK_GRAB, GPHK_NOCLIP, GPHK_MISSILE, GPHK_VR_FOURS, GPHK_NC_UP, GPHK_NC_DOWN, GPHK_NC_BOOST,
       GPHK_COUNT };
enum { GPHK_FIRST_HELD = GPHK_NC_UP };
enum { GPHK_VKMASK = 0xFF, GPHK_CTRL = 0x100, GPHK_SHIFT = 0x200, GPHK_ALT = 0x400, GPHK_MODS = 0x700 };
enum { GPCAP_IDLE = 0, GPCAP_WAIT, GPCAP_DONE };
enum { GPTOAST_INFO = 0, GPTOAST_GOOD, GPTOAST_BAD };
int GPHotkeyDefault(int which);                        // Insert / Ctrl+Insert / Home / none / Space / Left Ctrl / Left Shift
bool GPHotkeyIsHeld(int which);                        // v1.4: noclip move keys (held, never swallowed)
int GPHotkeyGet(int which);
const char* GPHotkeyLabel(int which);                  // "Menu" / "Pin" / "Grab" / "Noclip" / "Noclip up" ...
const char* GPHotkeySet(int which, int code);          // reserved keys + conflicts refused; NULL = applied (main thread)
void GPHotkeyName(int code, char* buf, size_t cap);    // display: "Ctrl+Insert", "Numpad 0", "(none)" (not in DllMain)
void GPHotkeyIniName(int code, wchar_t* buf, size_t cap); // ini: "Ctrl+Insert", "None"
bool GPHotkeyParse(const wchar_t* s, int* out);         // ini text -> code (also the v9.1 "0x2D" form); pure
void GPHotkeyLoadIni(const wchar_t* ini);               // GPig_EarlyInit: [Overlay] Toggle/Pin/GrabKey, [Player] Noclip*Key
void GPHotkeyHint(char* buf, size_t cap);               // "Insert: menu   Ctrl+Insert: pin   Home: grab target"
int GPHotkeyModsNow();                                  // GPHK_* modifiers held now (GetKeyState)
void GPHotkeyCaptureStart(int which);                   // Settings "Rebind": the next key press (Esc cancels)
void GPHotkeyCaptureCancel();
int GPHotkeyCapturePoll(int which, int* code);          // GPCAP_*; GPCAP_DONE hands out the code once
bool GPHotkey_OnMsg(UINT m, WPARAM w, LPARAM l);        // WndProc: true = message consumed
bool GPHotkey_OnMouseMsg(UINT m, WPARAM w, LPARAM l);   // WndProc WM_XBUTTONDOWN: a Rebind of the missile / all-fours key takes Mouse 4 / 5
void GPHotkey_ReleaseAll();                             // WndProc focus loss: forget held hotkey keys
void GPHotkey_FilterKeyboard(BYTE* dik256);             // DI keyboard GetDeviceState: hide held hotkey keys
bool GPHotkey_MaskAsync(int vk);                        // GetAsyncKeyState hook: hotkey key held
bool GPHotkeyMissileHeld();                             // the missile key (keyboard) is down and its press matched the missile slot
bool GPHotkeyFoursHeld();                               // the all-fours key (keyboard) is down and its press matched its slot
void GPPinSet(bool on);                                 // pin (closes the menu if open) / unpin
void GPHotkeyPresent();                                 // Present hook, main thread: grab request + pin toasts
void GPToast(int kind, const char* fmt, ...);           // main thread; about 2 s
bool GPToastActive();                                   // a toast shows, or the missile HUD wants the frame (GPMissileWantsFrame)
void GPToastDraw(float bbW, float bbH);                 // inside the ImGui frame (background draw list): missile HUD, then the toast
DWORD GPEnemyAimPick();                  // gpig_enemy.cpp: best MO_ candidate in the aim cone (picker score, filter Enemies)
void GPGrabNow();                        // v1.5: the grab (Home) right now: scan target -> aimed enemy -> aim pick (PickFilter)

// ---- candidate lists: rows hold still under the mouse (gpig_overlay.cpp, v9.2 review of the user report "a moving
// entity is not selectable in the list") ----
// The picker list is re-sorted by live aim score, so a moving entity changes rank and rows would swap under the
// cursor (a press then locks the neighbour). While the mouse was over the table in the previous frame, rows keep their
// places: rows still present keep their slot, new candidates are appended, and a row whose entity left the cone stays
// as a placeholder that can still be locked (GPLockSet re-validates the trigger). Otherwise plain score order.
enum { GP_STABLE_MAX = 16 };
struct GPRowKey { DWORD t; int type, idx; };
struct GPStableRows { GPRowKey key[GP_STABLE_MAX]; int n; bool hovered; int frame; };
// cur = this frame's candidates in score order. row[r] = index into cur, or -1 = placeholder (L->key[r]). Returns the
// row count. ImGui frame (main thread).
int GPStableRowsOrder(GPStableRows* L, const GPRowKey* cur, int nCur, int* row);
void GPStableRowsEnd(GPStableRows* L, bool tableDrawn); // right after EndTable: is the mouse over the table?

// ---- unified picker (gpig_core.cpp gather, gpig_target_ui.cpp widgets; v1.5 / proxy v9.3c) ----
// ONE live-list walk per frame (env [0x912B6C] + children +0x8C), only while a picker list is drawn; flows 3 and 4.
// Sources: Aim cone (camera ray, cone PickConeDeg or a perpendicular miss < 1.2 m, 0.25 .. PickRange m, aim score),
// Nearby (sphere PickRange around the controlled character, by distance; works in Pause), #idx (typed: every live trigger
// with that record index, any sub-map, by distance; the filter does not apply). Filters come from engine data: family
// [t+0x100] (generated kGPOCFamilies), the data-driven Level logic tier, the container class / visual, or one class.
// With PreferScanTarget the visor's target (expr 0x471075) is pinned as row 0 ([scan]) whatever the source / filter.
enum { GPPS_AIM = 0, GPPS_NEARBY = 1, GPPS_COMBO_N = 2, GPPS_IDX = 2 }; // PickSource (#idx: typed, not in the combo)
enum { GPPF_THINGS = 0, GPPF_ENEMIES, GPPF_LOGIC, GPPF_PROGRESSION, GPPF_CONTAINERS, GPPF_ALL,
       GPPF_NOTSPAWNED, /* v9.5 spcore: placed MO_ triggers without a body (gpig_spawn.cpp GPSpawnIsNotSpawned) */ GPPF_FIXED_N,
       GPPF_CLASS = 1000 };                                              // PickFilter; GPPF_CLASS + type index = Class:<name>
struct GPPickCfg {
    int source, filter; float range, coneDeg; bool preferScan;
    int idx;      // GPPS_IDX: record index t+0x134 to list (>= 0)
    bool freeze;  // rows keep their order (mouse over the list / a "Really?" armed): new rows append, gone rows drop
    bool detached; // v1.6 fix: a gather for a non-UI caller (MCP triggers.near): plain score order; it never reads or writes
                   // the list's order state (PickOrder), the per-frame cache or the Class: choices (rows hold still)
};
struct GPPickCand {
    DWORD t, tVt, sub, fam; int type; WORD idx; BYTE subMap; bool isScan, isEnemy, body;
    float dist, ang, score;           // dist: along the ray (Aim) / from the character (Nearby, #idx); ang: off the aim (deg)
    int stateKind; char state[40];    // GPST_* + text (enemy state tag, or the object's state tag)
    char name[48];                    // msc_chrctr display name (MO_), else "" (the list shows the class)
};
struct GPPickSnap {
    int flow; bool ok; char why[96];  // ok = gathered this frame; why = not gathered (flow, gate, no ray)
    int source, filter, idx; bool rayOk; int nLive, nAccepted;
    int n; GPPickCand c[GP_STABLE_MAX];
    int frame;                        // (fix step: the unread per-frame Class: snapshot is gone; GPPickFilterChoices serves the combos)
};
void GPPickCfgNow(GPPickCfg* cfg, int source, int filter, int idx); // the [Target] keys + overrides (-1 = the key)
void GPGatherPick(GPPickSnap* s, const GPPickCfg& cfg, int frame); // overlay frame; cached per frame + cfg; SEH inside
float GPPickScore(float tanA, float along);                         // aim score: tan(off-axis) + 0.002 * distance
bool GPPickFilterAccepts(int filter, DWORD t, int type);            // caller holds an SEH frame
const char* GPPickFilterName(int filter, char* buf, size_t cap);    // "Things (MO/OB/CO)", "Class:CO_Door", ...
const char* GPPickSourceName(int source);
int GPPickFilter();                                                 // [Target] PickFilter in effect (validated)
int GPPickFilterChoices(int* out, int max);                         // fixed filters, the current class, recent classes
DWORD GPAimPickTrigger(int filter);      // grab: best aim-cone candidate (PickRange / PickConeDeg) for a filter, 0 = none
DWORD GPScanTarget();                    // the visor's scan target (expr 0x471075), 0 = none / visor down; main thread
// gpig_target_ui.cpp (ImGui): toolbar Source###tpsrc / Filter###tpflt / #idx###tpidx + the fixed-height list ##tpick (rows
// ###tp%08X; a press locks the row and disarms any "Really?"; a hovered row gets the hover preview box); the match count sits
// at the end of the toolbar line. Gathers once per frame; returns the snapshot.
const GPPickSnap* GPPickerDraw(const GPLock* lk);

// ---- master settings panel (gpig_settings.cpp) ----
void DrawSettingsTab();
void GPSettingsInit();                    // load staged values from the running config (main thread)
float GPOverlayScaleNow();                // UI scale in effect
void GPOverlayRequestRescale(float scale);// 0 = auto; applied before the next ImGui frame

// ---- input (gpig_input.cpp) ----
void GPInput_InstallIAT();
void GPInput_Subclass(HWND wnd);
void GPInput_SetOpen(bool open);
const char* GPInput_Status();
WORD GPInput_PadButtons();                // v1.4: XInput wButtons of all pads, raw (cached in the hook before any blocking)
extern HWND g_gpWnd;

// ---- overlay (gpig_overlay.cpp) ----
void GPOverlay_OnMsg(HWND h, UINT m, WPARAM w, LPARAM l);
void GPOverlay_InstallDeviceHooks(IDirect3DDevice9* dev);
void GPOverlay_PreReset();
void GPOverlay_PostReset(HRESULT hr);
void GPOverlay_DeviceCreated(IDirect3DDevice9* dev);
void GPOverlay_OnOpened();

// ---- Jump to + Noclip (gpig_player.cpp, v1.4 / proxy v9.3b part 1) ----
// UI frame: reads + requests only. TICK (flow 3, after the core drain): every write / engine call. Present: epochs.
void GPPlayerTick();                       // TickBody after Drain: noclip upkeep, noclip / jump requests, post-jump watch
void GPPlayerOnFault();                    // Hook_Tick exception path: drop the jump request, schedule the noclip exit
void GPPlayerFrame();                      // GPDrainFrame (Present): lock + undo epochs, stubs restored on a lock reset
void GPPlayerDetach();                     // DllMain DLL_PROCESS_DETACH: slot stubs + pre-physics rel32 restored
void GPPlayerHotkeyNoclip();               // gpig_hotkey.cpp Present step: NoclipKey pressed
// Target tab lock row (after Release / Lock aim target, same line): Jump to (disabled without a lock), Undo jump (also
// unlocked), Force (slot always reserved, enabled only after "no safe floor"); fixed widths, shared two-click slot.
void GPJumpDrawLockRow(const GPLock* lk);
void GPJumpDrawStatusInline();             // Target tab identity line: "jump: ..." (same line, no newline of its own)
void GPPlayerDrawSection();                // Player tab: Noclip (v1.5: Jump to / Undo live in the Target tab's lock row)
void GPSectionWarpDraw();                  // v1.5 Level tab: every PL_StartPoint + dev-hub alcoves, two-click Warp (TICK)
// Drive RDV attach gate shared with Jump to / noclip: the Jump-to gate set (flow 3, GFM idle, Darwin on the ground in the
// normal camera, no RDV / Death task, HP) plus noclip off and no jump / warp / noclip request waiting. NULL = allowed;
// buf = room for a formatted reason. Main thread, reads only.
const char* GPPlayerRdvGate(char* buf, size_t cap);
// Leave gate for the game's own RDV (gpig_rdv.cpp): flow 3, GFM idle, no control lock, no jump / warp / noclip request
// waiting. NULL = allowed. Main thread, reads only.
const char* GPPlayerRdvLeaveGate();
// Missiles on foot gate (gpig_missile.cpp): flow 3, no Drive RDV request / attach / leave, GFM idle, Darwin controlled (not
// Mooch), physics and motor tasks, no RDV / Death task, HP, no control lock count, noclip off, no jump / warp / noclip
// request waiting (no grounded / camera-mode test: the RDV paint has none). NULL = allowed. Main thread, reads only.
const char* GPPlayerMissileGate(char* buf, size_t cap);

// ---- Drive RDV (gpig_rdv.cpp): Darwin drives the RDV vehicle on any map, in memory only; Leave also leaves the game's own RDV ----
// Every write / engine call runs in GPRdvTick (TICK, flow 3) after the file's own signature table matched.
void GPRdvTick();                          // GPPlayerTick: kept IO_RDV release, attach verify / upkeep / leave, queued request
void GPRdvFrame();                         // GPPlayerFrame (Present): level change -> session forgotten, request dropped
void GPRdvDrawSection();                   // Player tab, after Noclip: Drive RDV / Leave RDV, back-in-the-RDV-after-a-death, status line
const char* GPRdvBlockWhy();               // GateWhy (Jump to / noclip): non-NULL while a request waits or the RDV attaches / leaves
// want 1 = drive, 2 = leave (the drive of this feature, else the game's own RDV), 0 = toggle; keepOnDeath = the respawn
// recreates the RDV (drive: h+0x26D0 = 1; leaving the game's RDV: h+0x26D0 left, else written 0); dryRun = gates only.
// NULL = queued (or allowed for dryRun), else why not. Main thread (UI / MCP drain); carries GPRpcEnqueueId().
const char* GPRdvRequest(int want, bool keepOnDeath, bool dryRun);
void GPRdvStatus(const char** state, const char** status); // main thread: "off" / "requested" / "attaching" / "on" / "leaving" / "ending" + last line
const char* GPRdvLeaveTarget();            // main thread: what a leave acts on: "drive_rdv" / "game" (the game's own RDV) / "none"

// ---- Missiles on foot (gpig_missile.cpp): the RDV's homing launcher fired by Darwin on foot, on [Player] MissileKey ----
// Every write / engine call runs in GPMissileTick (TICK, flow 3) after the file's own signature table matched.
void GPMissileTick();                      // GPPlayerTick, after GPRdvTick: key / MCP hold, equip, paint, fire, put away
void GPMissileFrame();                     // GPPlayerFrame (Present): level change -> session and MCP hold dropped
void GPMissileDrawSection();               // Player tab, after Drive RDV: state, locks, ammo, launcher + helmet modes, buttons
const char* GPMissileBlockWhy();           // GPPlayerRdvGate: non-NULL while painting or firing
bool GPMissileWantsFrame();                // the HUD wants the overlay frame although the menu is closed (flows 3 / 4)
void GPMissileDraw(float bbW, float bbH);  // inside the ImGui frame (background draw list): lock rings, aim cross, status text
// MCP missiles.hold: on = the missile key held by the assistant (ORed with the real key); off = released (the next tick
// fires at the locks). The hold ends without firing 5 s after the last on:true, with the kill switch (GPRpcActionsOn) or
// the Player tab's Cancel. dryRun = gates only. *holding = the assistant's hold is on when the call arrives. NULL = done,
// else why not. Main thread.
const char* GPMissileHold(bool on, bool dryRun, bool* holding);
const char* GPMissileAmmoRequest(bool mcp); // "+50 missile ammo" in the next TICK; NULL = queued. Main thread.
struct GPMissileLockView { DWORD handle, item; float pos[3]; bool enemy; char name[48]; };
struct GPMissileView {
    const char* state;                     // "off" / "painting" / "firing" / "ready"
    bool sigsOk, read, mcpHold, owned, lockAny;
    int locks, maxLocks, ammo, ammoMax, firstActive, launcherIdx, keyCode;
    GPMissileLockView lock[8];
    DWORD launcher, lMode, lPrevMode, lItem, lJoint; int s658, s67C, s720, s754; float cooldown; // launcher L (+0x658 ...)
    DWORD goggle, gMode, gItem;            // the helmet (GadgetGoggle)
    char keyName[48];
    char why[200];                         // a press would be refused: why ("" = it would start painting)
    char last[320];                        // last status line
};
void GPMissileGetView(GPMissileView* v);   // main thread (UI, MCP missiles.state); reads only
// Readouts of gpig_missile.cpp's own state (main thread, no game reads): lock i's verdict label ("" = none, e.g. "deflects
// from the front"); the deflect guard (windowLeft = seconds it keeps walking after the last volley, watched = missiles in
// its table, the counts since the window opened; false = its signatures did not match, all zero).
const char* GPMissileLockVerdict(int i);
bool GPMissileDeflectStats(float* windowLeft, int* watched, int* tracked, int* deflected, int* released, int* expired);
// [Player] MissileSounds: off = the game's ids everywhere (silent on maps without an RDV bank); standin = ids of the same role
// that every level bank holds, on maps without an RDV bank; graft = the RDV's own four sfx added to the resident speech
// bank (gpig_sndgraft.cpp), with the stand-ins while the graft is not installed.
enum { GPMSND_OFF = 0, GPMSND_STANDIN = 1, GPMSND_GRAFT = 2 };
struct GPMissileSoundView {
    bool ok;                               // the sound signatures matched and the sound step runs
    int mode;                              // GPMSND_*
    int rdvBank;                           // 1 = an RDV bank is loaded on this map, 0 = none, -1 = not decided yet
    bool graftActive, standins;            // the graft is installed / the stand-in ids are in use on this map
    DWORD lock, fire, boom, flight;        // ids that play on this map (lock 0 = no beep)
    int scriptsSet, scriptsFound;          // effect-script commands holding the explosion id / found in the last pass
};
bool GPMissileSoundGet(GPMissileSoundView* v); // main thread; false = sound step off (signatures / fault)
// Tuning rows ([Player] keys, read from gforce_fix.ini by gpig_missile.cpp on first use; main thread). Set refuses values
// outside the row's range (NULL = applied).
enum { GPMT_LOCK_IMMUNE = 0, GPMT_DEFL_BOUNCES, GPMT_DEFL_HOMING, GPMT_DEFL_LIFE, GPMT_SOUNDS, GPMT_SND_LOCK, GPMT_SND_FIRE,
       GPMT_SND_BOOM, GPMT_SND_FLIGHT, GPMT_COUNT };
double GPMissileTuneGet(int key);
const char* GPMissileTuneSet(int key, double v);
// Missing-key defaults of those keys, in one place: the gpig_missile.cpp ini reader, gpig_settings.cpp kDefaults and the
// commented lines in the sample gforce_fix.ini.
static const int kDefMissileLockImmune = 1, kDefMissileDeflectBounces = 3, kDefMissileSounds = GPMSND_GRAFT;
static const float kDefMissileDeflectHoming = 1.0f, kDefMissileDeflectLife = 3.0f;
static const DWORD kDefMissileSoundLock = 0x2D700048, kDefMissileSoundFire = 0x2D700040, kDefMissileSoundBoom = 0x2D700294,
                   kDefMissileSoundFlight = 0;

// ---- Missile sound graft (gpig_sndgraft.cpp): the RDV missile's four sfx added to the resident speech bank 0x2D500069 ----
// GPSndGraftFrame runs in GPMissileFrame (Present, main thread, every flow): want = [Player] MissileSounds is graft. It starts
// the source reader thread once, then installs (FrontEnd / Game / Pause flows), keeps or removes the graft by
// compare-and-swap of the speech node's header pointer.
void GPSndGraftFrame(bool want);
bool GPSndGraftActive();                   // the graft is installed (as of the last GPSndGraftFrame)
struct GPSndGraftView {
    bool sigsOk, want, installed;
    const char* state;                     // "off" / "reading" / "waiting" / "installed" / "removed" / "refused"
    const char* srcState;                  // "idle" / "reading" / "ready" / "refused"
    DWORD node, curHdr;                    // the speech node and its header in the last walk
    DWORD origHdr, newHdr, origSize, newSize; int rows, builds; // the engine header copied / the grafted one (0 = none yet)
    DWORD srcBank; int sfx, elements, waves; DWORD bytes, buf, bufBytes; // source: File_COM bank, sample buffer
    char why[200];                         // reason of a refusal, or of a wait for the front end
};
void GPSndGraftGet(GPSndGraftView* v);     // main thread
struct GPSndBankRow { DWORD node, bank, slot, state, base, hdr, dataSize, hdrSize; int sfx, voices; float gain; bool graft; };
// The engine's sound bank list (reads only, main thread): rows in list order; returns the count, -1 = unreadable.
int GPSndBanks(GPSndBankRow* rows, int max, DWORD* bm, int* enabled, int* active);

// ---- v9.5 spcore begin ----
// ---- Spawner (gpig_spawn.cpp; the generated gpig_spawntab.h is included by
// gpig_spawn.cpp ONLY). Master switch: [Spawn] Enabled (default 0): readouts and reasons always show, every action is refused
// with "Settings > Spawn" while it is off. All writes / engine calls run in the TICK (GPSpawnTick), one job step per tick.
// Action keys 0xD0000..0xDFFFF (two-click slot, GPConfirmButton op) belong to the spawner; t = the focus / 0 for the Level tab.
enum { GPKEY_SPAWN_BASE = 0xD0000, GPKEY_SPAWN_GO = 0xD0001, GPKEY_SPAWN_DESPAWN_ALL = 0xD0002, GPKEY_SPAWN_NOW = 0xD0010,
       GPKEY_SPAWN_ENABLE = 0xD0011, GPKEY_SPAWN_RESPAWN = 0xD0012, GPKEY_SPAWN_BOX = 0xD0013, GPKEY_SPAWN_WAKE_PARENT = 0xD0014,
       GPKEY_SPAWN_WAVE = 0xD0015, GPKEY_SPAWN_GROUP = 0xD0016, GPKEY_SPAWN_COPY_HERE = 0xD0017, GPKEY_SPAWN_PUTBACK = 0xD0018,
       GPKEY_SPAWN_DUPLICATE = 0xD0019, GPKEY_SPAWN_COPY = 0xD001A, GPKEY_SPAWN_DESPAWN = 0xD001B,
       GPKEY_SPAWN_REC_DESPAWN = 0xD0100 /* + record slot (0..63) */, GPKEY_SPAWN_LAST = 0xDFFFF };
// Result of a spawner request, same meaning as PO_* in gpig_player.cpp: SPO_RAN = accepted (the job runs in the next TICK; its
// result goes to the Action log / the MCP call), SPO_ARMED = needs the second click / confirm (text = the reason),
// SPO_REFUSED = a gate said no (text = why), SPO_EXPIRED = a queued request was not run within 3 s (reported by the TICK).
enum { SPO_RAN = 0, SPO_ARMED, SPO_REFUSED, SPO_EXPIRED };
enum { SPPL_CROSSHAIR = 0, SPPL_FOCUS = 1, SPPL_FRONT = 2, SPPL_COUNT };           // [Spawn] Placement
enum { SPLOOK_DEFAULT = 0, SPLOOK_DORMANT = 1, SPLOOK_SABERLIZED = 2 };            // spawn look (d4 bit0 = chrctr row +0x60 XOR wanted)
enum { SPVAR_DEFAULT = 0, SPVAR_PLACED, SPVAR_SLOT, SPVAR_BERSERK, SPVAR_CHARID }; // GPSpawnVariantView.kind
struct GPSpawnClassView {
    int cls;                       // row of the generated class table (type-table order) = GPSpawnReq.cls
    DWORD sub; int typeIdx; char name[40]; char nice[48]; // "MO_Mouse", msc_chrctr name ("" = unknown)
    int verdict; const char* verdictName; const char* why; // generated verdict + its reason
    bool inLevel; int placedHere; bool experimental;       // live: any trigger of the class in this level (count of placed ones)
    bool needsSquad; DWORD squadSub; bool squadAvail;      // squad-bound / squad-optional classes: a live squad of that subtype exists
    const char* blocked;           // NULL = spawnable (before the master switch), else why not (hard block / table untrusted / ...)
    bool live;                     // v9.5 spmcp: false = not in a level (flow 3 / 4 only): inLevel / placedHere / squadAvail are not measured
    const char* gate;              // v9.5 spmcp: the generated verdict as the assistant sees it: "ok" | "two_click" | "hard_block"
};
struct GPSpawnVariantView {
    int idx; int kind; char label[48]; char note[112]; WORD srcIdx; int slot; DWORD val; bool current;
    const char* blocked;           // NULL = usable
};
struct GPSpawnReq {
    int cls, variant;              // class row; variant = index into GPSpawnVariantsOf(cls) (0 = the class default)
    int placement;                 // SPPL_*; -1 = [Spawn] Placement
    int look;                      // SPLOOK_*
    bool allied, hold, keepZone;   // keepZone: gf 0x4000 (the body stays frozen when its area unloads)
    int squadIdx;                  // -1 = pick one automatically (squad-bound / optional classes), -2 = none, >= 0 = record index of a live squad
    bool confirm;                  // the second click / "confirm": true
};
// Main thread only (UI frame / MCP handler): every function reads under SEH.
int GPSpawnClassCount();
bool GPSpawnClassGet(int cls, GPSpawnClassView* out);
int GPSpawnVariantsOf(int cls, GPSpawnVariantView* out, int max);
// Queue a spawn by class (job in the next TICK). Returns SPO_*; text = the gate's reason or "queued". The request carries
// GPRpcEnqueueId(); the TICK reports its outcome through GPRpcOnReqDone (SPO_ARMED answers confirm_required: nothing queued).
int GPSpawnRequest(const GPSpawnReq& rq, char* text, size_t cap);
struct GPSpawnRecView {
    DWORD serial; int kind; DWORD t; WORD idx, srcIdx; char name[48]; char kindText[48]; char state[72];
    float dist; bool live, gone, busy; char goneWhy[48]; // busy = a despawn / put back is running
    DWORD tVt, sub, map; bool placed; char cls[40];      // v9.5 spmcp: fingerprint (focus.set {t, fp}), placed = Put back (else Despawn), class name
};
int GPSpawnList(GPSpawnRecView* out, int max);                                  // snapshot of the records (<= 64)
int GPSpawnDespawn(DWORD serial, bool confirm, char* text, size_t cap);         // Despawn (dynamic) / Put back (placed early) by serial
int GPSpawnDespawnAll(bool confirm, char* text, size_t cap);                    // every live record, 4 per tick; two-click
const char* GPSpawnStatus();                                                    // one line: "3 alive / 24" or why it is off
// lifecycle (gpig_core.cpp)
void GPSpawnFrame();                                  // GPDrainFrame (Present, main thread): level epoch, record validation
void GPSpawnTick();                                   // TickBody after the drain (flow 3): jobs, record ops, own SEH frame
void GPSpawnCancelAll(const char* why);               // Hook_Tick fault path: stop every job and record op (logged)
// The spawner's engine raycast for other units (gpig_vr_fp.cpp eye casts): TICK only (main thread, flow 3). start4 = the
// start point (w 1), disp4 = the displacement (w 0); hit3 = the hit point. 1 = hit, 0 = none, -1 = an exception inside the
// engine's cast (caught there; the destructor runs), -2 = refused (GF_SPAWN_AIM: the raycast signatures).
int GPEngineRaycast(const float* start4, const float* disp4, float* hit3);
// UI (overlay frame)
void GPSpawnDrawLevelSection();                       // Level tab: collapsing section "Spawner###lspawn"
int GPSpawnDrawActionRows(const GPLock* lk);          // Target tab Actions table rows (PushID "spawn"): returns the row count
int GPSpawnStateLine(const GPLock* lk, char* buf, size_t cap);   // F6 line of a focus without a body / a spawner record; 0 = not mine
int GPSpawnWarningLine(const GPLock* lk, char* buf, size_t cap); // F7 line; 0 = not mine, 1 = text (no warning), 2 = warning
void GPSpawnDrawWhyChain(const GPLock* lk);           // Target tab: "Why not spawned###spwhy" (enabler chain with live guard values)
// picker (gpig_core.cpp)
int GPSpawnStateShort(DWORD t, int type, char* buf, size_t cap); // bodyless placed MO_: "waiting: box" ...; returns GPST_*, -1 = not applicable
bool GPSpawnIsNotSpawned(DWORD t);                    // filter "Not spawned": placed MO_ family without a body, not dead (caller holds SEH)
void GPSpawnTagName(DWORD t, char* name, size_t cap); // spawner record: "sp#3 " prefix (cap = sizeof name), else unchanged
// objact hard gate (generated verdicts): the parent AI_Squad subtype a class needs BEFORE message 0x75 / its wake (SQUAD_BLOCK and
// PARENT_BLOCK classes: proven crash sites), 0 = none. *anyParent = PARENT_BLOCK (any parent will do, ZombieComputer). When the five
// evidence signatures do not all match, the conservative fallback list (squad-bound classes incl. CPUFan + ZombieComputer) answers.
DWORD GPSpawnHardNeed(int typeIdx, bool* anyParent);
// placement helpers exported by gpig_player.cpp (TICK / own SEH inside)
bool GPFloorProbe(float x, float top, float z, float depth, float* floorY); // JT_Floor* (the respawn point's own probe)
DWORD GPZoneOf(const float* pos4);                                           // zone word at pos (0xFFFF = outside every zone)
int GPDangerScan(const float* d4, char* text, size_t cap);                   // worst hazard level at the spot (2 two-click, 1 warn, 0 note, -1 none)
// ---- v9.5 spcore end ----
// ---- v9.5 spmcp begin ----
// MCP surface of the spawner (gpig_rpc.cpp spawn.list / spawn.create / spawn.despawn / spawn.putback). Main thread only; the writes
// and engine calls stay in the TICK (GPSpawnTick). Every request carries GPRpcEnqueueId(); the TICK claims the call (GPRpcClaim)
// before its first step, so a timed-out / cancelled / killed call never runs later. Events: gpig_rpc.h GPRpcOnSpawnEvent.
// Dry-run twin of GPSpawnRequest: the same gates, nothing queued (SPO_RAN = it would queue, text = "ok").
int GPSpawnCheck(const GPSpawnReq& rq, char* text, size_t cap);
// Despawn (our own spawns) / Put back (placed enemies spawned early) of ONE record. want = the kind the caller means (GPSPR_*): a
// mismatch is refused with the other method's name. dry = gates only. The op runs over several ticks; an MCP call is answered
// "started" after its first step, the rest goes to the Action log and the spawner events. GPSpawnDespawn = GPSPR_ANY, not dry.
enum { GPSPR_ANY = 0, GPSPR_SPAWNED = 1, GPSPR_PLACED = 2 };
int GPSpawnRecordOp(DWORD serial, int want, bool confirm, bool dry, char* text, size_t cap);
DWORD GPSpawnRecordOf(DWORD t);                      // live (not gone) record of trigger t, 0 = none
struct GPSpawnSquadView { DWORD t, sub; WORD idx; char name[24]; bool awake; };
int GPSpawnSquads(GPSpawnSquadView* out, int max);   // live AI_Squad triggers of the level census (the squad values of spawn.create)
struct GPSpawnStateView { bool on, fault, trusted, jobActive; int alive, maxAlive; char status[96], job[160], last[200]; int lastKind; };
void GPSpawnStateGet(GPSpawnStateView* out);         // master switch, records alive, running job, last result line (kind 0 info .. 3 bad)
// ---- v9.5 spmcp end ----

// ---- v9.5 vision begin ----
// Vision rows (gpig_vision.cpp; generated gpig_vision.h,
// included by gpig_vision.cpp only). Engine data, no hand lists: the handler embeds XCharacterVision at +0x568 (XItemHandler_Character ctor
// 0x538F50), the enemy controller (*(h+0x510)) holds the authored range m / yaw deg / pitch deg at +0xCC / +0xD0 / +0xD4 (+ the secondary cone
// +0xD8 / +0xDC / +0xE0); class defaults come from ctrl vt[44], gamescript op 0xA5 / 0xA6 overwrite them at oncreate.
enum { GPVIS_RANGE = 0, GPVIS_YAW = 1, GPVIS_PITCH = 2, GPVIS_RESET = 3, GPVIS_NFIELDS = 4 }; // EOP_VISION ia
enum { GPVIS_KEY = 0xC0000 }; // entity.actions keys 0xC0000 + field (range value = metres, yaw / pitch = degrees)
struct GPVScriptRow { WORD idx; BYTE kind, flags; WORD entry, line; int p1, p2, p3; char proc[16]; }; // copy of a generated gamescript row
struct GPVisionFacts {
    bool ok; char why[112];             // ok = every class / pointer check passed; why = the first that failed
    DWORD t, item, h, ctrl; char hName[40], cName[40]; // class names from the live class-info chain
    float hv[6], cv[6], dv[6];          // [range m, yaw deg, pitch deg, range2 m, yaw2 deg, pitch2 deg]: handler struct / controller / class default
    DWORD id, dTable; bool dflOk;       // ctrl+0xC8, the class default table (ctrl vt[44])
    bool match;                         // handler struct == controller within the 0x5B1060 conversion
    bool placed, mapOk; int nRows; GPVScriptRow rows[8]; // generated op 0xA5 / 0xA6 rows of (map, idx)
    bool aOk; float av[3]; char src[300]; // authored range / yaw / pitch (class default overlaid with unconditional oncreate op 0xA5) + source text
    bool xitem, posOk; float pos[3]; float ax[3][3]; // item logic position (+0xE8, the range gate) and XItem matrix rows (+0x88 / +0x98 / +0xA8)
};
int GPVisionRead(DWORD t, DWORD tVt, DWORD sub, WORD idx, GPVisionFacts* f); // SEH inside; 1 = ok (f->ok), else f->why
const char* GPVisionCheckValue(int field, float v);   // NULL = valid; else the bound that failed (range 0..1000 m, angles 0..360 deg)
void GPVisionRunOp(const GPEnemyRef& r, int field, float v); // TICK drain only (GPEnemyRunOp): re-derives everything, writes handler + controller
bool GPVisionTablesOk(const char** why);                // gpig_vision.h vs the exe (class-infos, default tables), from CheckSignatures
void GPVisionDrawBlock(const GPLock* lk, const GPEnemyRef& ref); // ImGui: Vision###evision of the Target tab body (enemy focus)
// overlay shape: polylines in world space (range ring kind 0, cone 1, secondary cone 2), drawn by gpig_highlight.cpp while the menu is open
enum { GPVS_MAX = 640 };
struct GPVisionSeg { float a[3], b[3]; BYTE kind; };
struct GPVisionShape { bool ok, haveAxes, match; int n; float apex[3], range, yaw, pitch, range2; GPVisionSeg seg[GPVS_MAX]; };
const GPVisionShape* GPVisionShapeNow(const GPLock& lk); // overlay frame (own SEH); NULL = nothing to draw. Valid until the next call
struct GPVisionRowView { DWORD key; char label[72]; char note[260]; char why[112]; const char* value; };
int GPVisionRows(DWORD t, DWORD tVt, DWORD sub, WORD idx, int flow, GPVisionRowView* out, int max); // entity.actions rows (GPVIS_NFIELDS)
// ---- v9.5 vision end ----

// ---- v9.5 door begin ----
// ---- Doorway block (gpig_doorway.cpp, v9.5 task "door"; generated gpig_doortab.h) ----
// Target tab section for the focused trigger when it is a door, a door-shaped static, a door panel or a door's slab / linker partner:
// class (SEALED / FORGOTTEN / CUTSCENE_PROP / LEFTOVER / FACADE / NORMAL), reason, live partners (a click focuses one) and the
// suggested fix as two-click message rows queued through GPQueueObj (OOP_SEND, via = the focus). Draws nothing for any other
// trigger. Overlay frame only (reads under SEH); keys 0xE0000..0xEFFFF are this block's two-click ops.
void GPDoorwayDraw(const GPLock* lk);
// ---- v9.5 door end ----

// ---- v9.5 fix begin ----
// objact hard gate text: the crash-site VA of a hard-block class (gpig_spawntab.h evidenceVA), 0 = none / verdicts untrusted
DWORD GPSpawnCrashVA(int typeIdx);
// Action log (gpig_objact.cpp, main thread): one line like GPObjLogLine, mirrored to gforce_fix.log as "<tag>: <line>" (one line)
void GPObjLogLineTag(const char* tag, const char* fmt, ...);
// Source of the Action log lines written after this call: -1 = decided per line (the running MCP call, else the latest action line),
// 0 = ui, 1 = mcp (a later-tick step of an op the assistant queued). Returns the previous value; the caller restores it.
int GPObjLogSource(int src);
// ---- v9.5 fix end ----
