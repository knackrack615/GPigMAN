// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR: first-person Darwin (contract: gpig_vr.h).
// Stance (TICK, VrFpTick from gpig_core.cpp TickBody after GPPlayerTick; flow 3, before UpdateGame, so every write is seen by
// the same frame's motor update). Darwin goes on all fours only through GPigMove's switch Move 0x61000001 -> Sprint
// 0x61000038: the Move update 0x4F25E0 adds T x dt to the Move mode's timer (+0x10) while the eased throttle (Move task
// +0x14) is above XGameWnd+0xC44 and requests Sprint once the timer passes +0xC3C (or 0.3 s with task flag 0x08 = dash
// Charging / Dash). The Sprint update 0x4F2F00 keeps +0x10 = +0xC40 at full stick and exits after it runs out. Rules
// (FpStanceMethod=darwin, Darwin only, FpUpright=1):
//   upright  R1 Move mode +0x10 = 0 while flag 0x08 is clear (the timer never reaches +0xC3C); R2 a Sprint at full stick
//            that is not a dash (flag 0x08) and not the stock run after a dash (FpPostBoostRun=1) for 2 ticks -> GPigMove
//            vt[8] 0x5BFA30(Move), the request the Sprint update makes itself at 0x4F2FD0; at most once per tick, after a
//            refusal at most every 10 ticks.
//   fours    F1 Move mode +0x10 = +0xC3C + 1 unless CombatStand / Strafe is active (weapon drawn): Sprint in the same
//            update while the stick is above 0 or task flag 0x04 / 0x08 is set (at zero stick without them the Move update
//            requests MoveToIdle 0x6100000B before its compare, 0x4F2768); F2 Sprint mode +0x10 = +0xC40 while the stick
//            is applied (the Sprint holds at any tilt).
//   stopped  (FpFoursStayStopped, stick released) stop: the Sprint runs out (0.1 s) into GPigMove's own all-fours stop
//            SprintToIdle 0x61000039 (clip 0x900061F), whose update 0x4F32B0 requests Inactive (the upright idle) once
//            the clip-end byte mode+0x10 is set (slot 8 0x4F1500, from message 0x16000164 = a clip without the loop bit
//            ended); S1 writes that byte back to 0 each tick while the stick stays at 0, so GPigMove stays in the stop.
//            The stick, a jump, the weapon, the dash itself or a hit leave it through the engine (stick -> Move at
//            0x4F3374; a higher-priority function whose mode mask shares a bit with the stop's 0x03 preempts GPigMove,
//            the Dash 0xA283 among them); the dash charge (mask 0xA000, no shared bit, no preemption) ends it through
//            S1's boost release (task flag 0x08); the boost release, the key back, a gate drop or Exit VR put the byte
//            back (compare-before-write) and the engine stands him up. run (an A/B test): S2 = F2 at zero stick too, so
//            the Sprint never runs out; Sprint picks no clip and feeds no throttle to the animation and the step is the
//            clip's root motion, so he is predicted to keep running.
//   boost    B1 (FpFoursClearOnBoost) a dash (GPigDash Dash 0x6100007A) that starts while the toggle is on turns the
//            toggle off when the dash ends; a key press clears that latch, so a stance chosen with the key during the
//            dash stays after it.
// FpStanceMethod=tunables writes XGameWnd+0xC3C / +0xC44 instead (upright: C44 = 1000; fours: C3C = 0, C44 = 0.05; every
// GPigMove) and puts the saved values back where the fields hold ours when the gate drops. The all-fours key
// ([VR] FoursKey, gpig_hotkey.cpp) is polled here (toggle or hold). Gate: FirstPerson, FpUpright, the view state ACTIVE at
// the last Present or FpStanceFlatTest=1 (works with [VR] Enabled=0), the signature gate, controlled == Darwin and his
// controller in its walking Default mode 0x6100003B. Collision casts for the eye run here too (engine raycast
// GPEngineRaycast, the spawner's paired ctor / cast / dtor recipe).
// View (Present, VrFpFrame after VrMoochFrame): the state from Darwin's motor functions and the camera mode (ACTIVE /
// BUSY / FROZEN own the view; BOOM / CUTSCENE / LOADING / MOOCH leave it to the head-on-boom camera), the body yaw B
// (turned by the raw mouse X with Darwin's own gain, adopted after engine yaw jumps), the rig writes (h+0x8B4 = -(B + head
// yaw), h+0x190C the same or -B for FpMoveDir=body, byte h+0x1914 = 0, h+0x8B8 = the head pitch within the live limits) and
// the rig shrink (ProxyCamDistVrOverride), the eye anchor (root item+0xE8 + the stance height, eased, the root height
// through a step filter), the body plan of gpig_vr_body.cpp (VrBodyPlan, right before the hide list), the hide list and
// the blink. The hide list holds Darwin (unconditional, or conditional while his body is drawn: hidden only on a pass the
// body unit's world-pass step flags), his drawn gadget items (the body unit's rules by the gadget's joint +0x620) and
// Mooch near the eye. H1 (gpig_vr_render.cpp) asks VrMoochView first, then VrFpView; the R7 world-pass thunk hides the
// listed items around the scene build (WORD +0x10 bit 0, put back where the word holds the value written) and the eye
// copy fills both eyes black during a blink.
// Game calls (the mode request, the raycasts) run only in the TICK, outside every __try of this file; a call that does not
// return (an exception the core's TICK frame catches) is found at the next tick through s_callOpen and stops the unit
// until the next Enter VR (or FirstPerson off and on). Every read and write of game memory sits in a function-local SEH
// block.
// Threads: the game's main thread only (TICK, Present, the render thunks).
#include "gpig_vr.h"
#include "gpig_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ============================================================================================
// FP1. Engine addresses (2009-06-04 Steam build; every use sits behind the signature gate)
// ============================================================================================
static const DWORD kDarwinPtr = 0x009128DC, kCtrlPtr = 0x00912AA4, kMoochPtr = 0x009128E8;
static const DWORD kWndPtr = 0x00912784;     // XGameWnd: +0xC3C / +0xC40 / +0xC44 GPigMove tunables, +0xD7C mouse sensitivity
static const DWORD kCamMgr = 0x00915750;     // camera manager item: [+0x144] = the camera handler
static const DWORD kMoveTaskSlot = 0x009155F4; // the Move task's slot in the motor task array
static const DWORD kFlowPtr = 0x009159C4;    // game flow: [+8] = flow id
static const DWORD kGfmReq = 0x009159D0;     // pending engine teleport / zone wait request
static const DWORD kStamp = 0x00AA75F0;      // frame stamp (+1 per tick)
static const DWORD kTimeScale = 0x0090C2B0, kFrameDt = 0x0090C29C; // T x dt = game seconds per tick
static const DWORD kMousePtr = 0x0099B6B0;   // EXMouse: +0x30 raw X delta of this tick
static const DWORD kInvX = 0x00915855, kTurnGainG = 0x00915778; // invert-X option byte, Darwin's mouse turn gain
static const DWORD kGPigHandlerVt = 0x0070C31C, kMoveTaskVt = 0x006FBE74, kDefModeId = 0x6100003B;
static const DWORD kInactiveId = 0x61000000; // every motor function's and controller's Inactive mode id
// GPigMove modes (fn vt 0x703B78): ids and mode vtables
// (MoveToIdle 0x6100000B, Turn180 0x6100000A and SprintToIdle 0x61000039 end the run after a dash: any id outside the
// sprint ids and Inactive)
static const DWORD kIdMove = 0x61000001, kIdSprint = 0x61000038, kIdSprintTurn = 0x6100003A, kIdSprintOil = 0x61000080;
static const DWORD kVtModeMove = 0x007039C4, kVtModeSprint = 0x00703A74;
static const DWORD kIdSprintIdle = 0x61000039, kVtModeSprintIdle = 0x00703B24; // the all-fours stop (SprintToIdle)
static const DWORD kStopDone = 0x10; // SprintToIdle mode: BYTE, 0 at enter, 1 when its clip ended (-> Inactive request)
// GPigDash modes
static const DWORD kIdDash = 0x6100007A, kVtModeDash = 0x0070092C;
static const DWORD kSetModeFn = 0x005BFA30; // fn vt[8] (thiscall fn, id; ret 4; AL = granted)
// handler / motor / task / controller offsets
static const DWORD kCPos = 0xE8, kCHandler = 0x144, kMotorFnN = 0x4D0, kMotorFns = 0x4D4, kHdTasks = 0x4EC, kHdCtrl = 0x510,
                   kHdGadgets = 0x514;
static const DWORD kFnModes = 0x1C, kFnHandler = 0x18; // fn: current mode object, owning handler
static const DWORD kModeId = 8, kModeTimer = 0x10;
static const DWORD kTFlags = 0x04, kTStick = 0x08, kTThrottle = 0x14;
static const DWORD kFlagDash = 0x08;
static const DWORD kWC3C = 0xC3C, kWC40 = 0xC40, kWC44 = 0xC44, kWSens = 0xD7C;
// camera handler h (the rig)
static const DWORD kHMode = 0x4B4, kHYaw = 0x8B4, kHPitch = 0x8B8, kHLimLo = 0x8E0, kHLimHi = 0x8E4, kHLatch = 0x190C,
                   kHHold = 0x1914, kHEase = 0x1934, kHHighlight = 0x1AB4;
// gadget set: +0x14 count, +0x18 array of gadget handlers; the gadget's item at [gadget+4], its joint id at +0x620
static const DWORD kGsCount = 0x14, kGsArr = 0x18, kGJoint = 0x620;
static const DWORD kItemFlags = 0x10; // WORD; bit 0 = drawn (traversal test 0x60D7A2)
// camera mode ids 0x441100nn, bit n: the gameplay modes that keep the first-person view (02 09 0A 0B 0C 0D 0E 10 11 12 16
// 18), Scan 05, the scripted shots 00 03 04 06 14, the RDV modes 13 17 (01 Initialise is in none of them: head-on-boom)
static const DWORD kCamFpMask = 0x01477E04, kCamScanMask = 0x00000020, kCamScriptMask = 0x00100059, kCamRdvMask = 0x00880000;
// Darwin's health component (handler+0x5A0; its key at +0x88, slot 0 HP at +0x04, as the core's HealthComp reads it)
static const DWORD kHdHealth = 0x5A0, kHcKey = 0x88, kHcHp = 0x04, kDarwinHpKey = 0x40050016;
static const DWORD kMapHash = 0x008FC8C4; // current map file hash (a change = a level load: stance upright)

static const double kPi = 3.14159265358979323846, kDeg = kPi / 180.0;
static const double kAdoptRad = 0.35;       // an engine yaw change beyond this between two Presents is adopted into B
static const double kBFreshS = 0.5;         // H1's last base yaw seeds B when its pose write is at most this old
static const double kCeilStart = 0.02;      // the ceiling cast starts this far above the root
static const double kCastMargin = 0.015;    // a hit leaves this much room
static const double kEyeFloor = 0.03;       // the eye stays at least this far above the root
static const double kLagMax = 0.05;         // the root height filter lags at most this far behind
static const double kFree = 1.0e9;          // "no hit" free length
static const UINT kBusyTicks = 3;           // Presents without an active function before BUSY
static const UINT kR2Debounce = 2, kR2Retry = 10, kPostGrace = 15;
static const UINT kHideMax = 16;

// ============================================================================================
// FP2. Signatures (25 rows for the unit, 8 for the all-fours stop hold; the data dwords sit at or above 0x6F2000, the rest
// is code; none covers a patched byte). Checked once, with IsKnownBuild, at the first TICK or Present that needs them; a
// mismatch of the unit's rows keeps the unit off for the process, one of the stop rows only the stop hold.
// The camera rig, the mouse delta and the option bytes are the Mooch steering's rows (g_vr.mooch.gateOk) for the view part.
// ============================================================================================
struct VrFpSig { const char* name; DWORD addr; const char* bytes; };
static const VrFpSig kVrFpSigs[] = {
    // Move update: eased throttle vs C44, the timer add (T x dt), the C3C compare, the Sprint request and its refusal reset
    {"FP_MoveAccC44", 0x004F2626, "8B 15 84 27 91 00 F3 0F 10 47 14 F3 0F 10 8A 44 0C 00 00"},
    {"FP_MoveTimerAdd", 0x004F2639, "0F 5A C0 0F 5A C9 66 0F 2F C1 76 2F F3 0F 10 05 B0 C2 90 00 F3 0F 10 0D 9C C2 90 00 0F 5A "
                                    "C0 0F 5A C9 F2 0F 59 C1 F3 0F 10 4E 10 0F 5A C9 F2 0F 58 C1 66 0F 5A C0 F3 0F 11 46 10"},
    {"FP_MoveTimerC3C", 0x004F2792, "A1 84 27 91 00 F3 0F 10 46 10 F3 0F 10 90 3C 0C 00 00"},
    {"FP_MoveSprintReq", 0x004F27C0, "68 38 00 00 61 8B CE E8 04 D3 0C 00 84 C0 75 08 0F 57 C0 F3 0F 11 46 10"},
    {"FP_MoveEnter", 0x004F25B0, "D9 EE 0F 57 C0 56 51 D9 1C 24 8B F1 6A 00 F3 0F 11 46 10"},
    // the Move task through the motor (0x5BFA00 = fn+0x24, motor+0x2C = task array, slot [0x9155F4])
    {"FP_MoveTaskSlot", 0x004F25EA, "E8 11 D4 0C 00 8B 40 2C 8B 0D F4 55 91 00 8B 3C 88"},
    // Sprint update: the stick test vs C44, the C40 refresh, the exits to Move and SprintToIdle
    {"FP_SprintC44", 0x004F2F23, "A1 84 27 91 00 8A 4F 04 F3 0F 10 47 08 F3 0F 10 88 44 0C 00 00"},
    {"FP_SprintC40", 0x004F2F78, "D9 80 40 0C 00 00 D9 5E 10"},
    {"FP_SprintMoveReq", 0x004F2FD0, "68 01 00 00 61 8B CE E8 F4 CA 0C 00"},
    {"FP_SprintIdleReq", 0x004F31CC, "68 39 00 00 61 8B CE E8 F8 C8 0C 00 5F 5E 83 C4"},
    // GPigMove Inactive: flag 0x20 -> Sprint; dash exit writes 0x20; dash Charging / Dash set flag 0x08
    {"FP_InactFlag20", 0x004F232D, "68 38 00 00 61 8B CF E8 97 D7 0C 00 83 66 04 DF"},
    {"FP_DashExitFlag", 0x004E122D, "83 60 04 F7 83 48 04 20"},
    {"FP_ChargeFlag08", 0x004E0BF7, "8B 04 82 85 C0 5E 74 04 83 48 04 08"},
    {"FP_DashFlag08", 0x004E0DE6, "D9 58 20 D9 46 18 D9 58 18 83 48 04 08"},
    // the mode request: fn vt[8] (arbitration 0x5BFE10 -> SetMode), the mode-side entry, the motor's function array
    {"FP_SetModeVt8", 0x005BFA30, "56 57 8B 7C 24 0C 8B F1 8B 4E 24 57 56 E8 CE 03 00 00 84 C0 74 0F 6A 00"},
    {"FP_ModeReq", 0x005BFAD0, "8B 49 04 8B 01 8B 40 20 FF E0"},
    {"FP_MotorFns", 0x005BFE5E, "33 DB 39 58 10 89 5C 24 18 7E 57 8D A4 24 00 00 00 00 8B 40 14 8B 34 98 3B F7 74 3A 8B 4E 28 3B 4F 28"},
    // who is controlled (Darwin [0x9128DC], controlled [0x912AA4]); handler+0x510 = controller
    {"FP_CtlDarwin", 0x005B48A2, "39 05 A4 2A 91 00 A1 DC 28 91 00 75 09 3B C3 74 1E A3 A4 2A 91 00"},
    {"FP_HandlerCtrl", 0x0054065E, "4E 37 07 00 EB 02 33 C0 89 86 10 05 00 00 89 70 18 8B 86 10"},
    // gadget set: +0x18 array, +0x14 count (the goggle lookup 0x429FC0)
    {"FP_GadgetGoggle", 0x00429FE3, "8B 57 18 8B 0C B2 8B 01 8B 90 E8 00 00 00 FF D2 84 C0 74 19 8B 47 18 8B 0C B0 8B 11 8B 02 "
                                    "FF D0 3D 68 33 71 00 74 16 8B 00 85 C0 75 F3"},
    // scene traversal: WORD item+0x10 bit 0 (drawn) and the bit-0x10-only list
    {"FP_DrawTest", 0x0060D7A2, "24 11 3C 01 0F 85 50 02"},
    {"FP_SpecialList", 0x0060EAAE, "8B 77 08 F6 46 10 10 75 55"},
    // vt[8] of GPigMove, GPigDash and GPigCombatStand = 0x5BFA30 (data)
    {"FP_D_MoveFnVt8", 0x00703B98, "30 FA 5B 00"},
    {"FP_D_DashFnVt8", 0x007009A0, "30 FA 5B 00"},
    {"FP_D_CStandVt8", 0x00700744, "30 FA 5B 00"},
};
static const UINT kSigN = (UINT)(sizeof(kVrFpSigs) / sizeof(kVrFpSigs[0]));
// The all-fours stop hold (FpFoursStayStopped=stop) has its own rows: a mismatch turns off only that hold
static const VrFpSig kVrFpStopSigs[] = {
    // SprintToIdle enter: the clip-end byte mode+0x10 = 0, then the Move task (motor +0x2C, slot [0x9155F4])
    {"FP_StopEnter", 0x004F3220, "56 8B F1 8B 4E 04 C6 46 10 00 E8 D1 C7 0C 00 8B 40 2C 8B 0D F4 55 91 00"},
    // SprintToIdle slot 8 (the clip-end message): byte = 1
    {"FP_StopAnimEnd", 0x004F1500, "C6 41 10 01 C2 04 00"},
    // SprintToIdle update: stick > 0 -> Move first; then byte != 0 -> Inactive
    {"FP_StopStick", 0x004F3366, "F3 0F 10 47 08 0F 2F 05 2C 74 8B 00 76 12 68 01 00 00 61 8B CE E8 50 C7 0C 00"},
    {"FP_StopInact", 0x004F3476, "80 7E 10 00 74 0C 68 00 00 00 61 8B CE E8 48 C6 0C 00"},
    // the GPig handler's message 0x16000164 (a clip without the loop bit ended) -> the channel's current mode slot 8
    {"FP_AnimEndMsg", 0x0053808D, "81 F9 64 01 00 16 77 49 74 20"},
    {"FP_AnimEndCall", 0x005380B7, "83 FF FF 0F 84 95 00 00 00 57 57 8B CE E8 B7 C6 FF FF 50 8D 8E C0 04 00 00 E8 FB 13 F8 FF"},
    // SprintToIdle vtable 0x703B24: slot 3 update, slot 8 clip end (data)
    {"FP_D_StopVt3", 0x00703B30, "B0 32 4F 00"},
    {"FP_D_StopVt8", 0x00703B44, "00 15 4F 00"},
};
static const UINT kStopSigN = (UINT)(sizeof(kVrFpStopSigs) / sizeof(kVrFpStopSigs[0]));

// Darwin's motor functions by exact vtable (VRFN_* order); FP-capable keep the view, boom ones hand it to the
// head-on-boom camera
static const DWORD kFnVt[VRFN_COUNT] = {0x00703B78, 0x00700980, 0x00700724, 0x007047D0, 0x00702490, 0x00702AF8, 0x007012B8,
                                        0x00702890, 0x00704480, 0x006FFB4C, 0x00703540, 0x00701DB0, 0x00700CD8, 0x00703CE4};
static const char* const kFnName[VRFN_COUNT] = {"GPigMove", "GPigDash", "GPigCombatStand", "GPigStrafe", "GPigIdle",
                                                "GPigJump", "GPigFall", "GPigJetPack", "GPigStairClimb", "GPigClimb",
                                                "GPigLedge", "GPigGrapple", "GPigDeath", "GPigRDV"};
static const DWORD kFpCapable = (1u << VRFN_MOVE) | (1u << VRFN_DASH) | (1u << VRFN_CSTAND) | (1u << VRFN_STRAFE) |
                                (1u << VRFN_IDLE) | (1u << VRFN_JUMP) | (1u << VRFN_FALL) | (1u << VRFN_JETPACK) |
                                (1u << VRFN_STAIR);
static const DWORD kFnBoom = (1u << VRFN_CLIMB) | (1u << VRFN_LEDGE) | (1u << VRFN_GRAPPLE);

// ============================================================================================
// FP3. File state (main thread only)
// ============================================================================================
static VrFpStatus s_fs;               // published to g_vr.fp
static bool s_exc;                    // a game read / write raised an exception in this call
static const char* s_excWhere;
static const char* s_callOpen;        // a game call in flight (set before it, cleared after); found set at the next tick =
                                      // the call raised an exception the core's TICK frame caught
static UINT s_faultEnters;            // g_vr.mode.enters at the fault (a later Enter VR re-arms)
static bool s_fpSeenOff;              // FirstPerson read 0 since the fault (switching it on again re-arms)
static DWORD s_pubTick;
static int s_pubState = -1;
// Darwin's functions (cached per Darwin item, validated every use)
struct FpFns { DWORD d, h; DWORD fn[VRFN_COUNT]; UINT n; };
static FpFns s_fns;
// stance (TICK)
static bool s_want;                   // all fours wanted
static bool s_keyDown;                // the key at the last poll
static double s_idleS;                // FpFoursAutoUpSec: seconds with the stick at 0
static UINT s_sprintTicks;            // consecutive ticks with GPigMove in Sprint
static bool s_postBoost; static UINT s_postGrace;
static bool s_boostSeen;              // FpFoursClearOnBoost: a dash that started with the toggle on (cleared at the dash's
                                      // end and by the key)
static bool s_dashPrev;               // GPigDash in Dash at the last TICK that read Darwin (false while nothing is read)
struct FpStop { DWORD d, fn, mo; bool cleared; };
static FpStop s_stop;                 // the all-fours stop hold: Darwin item, GPigMove, its SprintToIdle mode object; cleared
                                      // = this hold wrote the clip-end byte 1 -> 0 at least once (put back on release)
static DWORD s_tickNo, s_r2Next;      // tick counter, the next tick an R2 request may run after a refusal
static DWORD s_refusedLogTick;
static DWORD s_lastDarwin;
static bool s_flatLogged;
struct FpTun { bool held; DWORD wnd; float save3C, save44, our3C, our44; bool w3C, w44; };
static FpTun s_tun;                   // FpStanceMethod=tunables: the values saved and written
struct FpSum { DWORD tick; DWORD clamps, ups, refused, fours, holds, presses, stops, still, boostClears; bool any; };
static FpSum s_tsum;                  // 10 s stance summary
// view (Present)
static int s_state = VRFS_OFF;
static UINT s_busyRun;                // Presents in a row without an active function
static double s_B;                    // body yaw (the game's psi: forward = (sin, 0, cos))
static bool s_bOk;
static double s_headYaw, s_headPitch; // head yaw / pitch relative to the recentre yaw (radians)
static float s_last8B4; static bool s_lastOk; // h+0x8B4 as written at the last Present (adoption)
static bool s_adoptArmed;             // the adoption test runs (off until the first write after entry / a Mooch return)
static DWORD s_lastStamp; static bool s_stampOk;
static LONGLONG s_qpcFreq, s_qpcLast;
static double s_dt;                   // seconds since the last VrFpFrame (0 .. 0.1)
static UINT s_bodyLowRun;             // Presents with GPigMove in a sprint mode or the dash in Dash (FpEyeSource=body)
struct FpEase { bool init; double from[2], to[2], cur[2], t; };
static FpEase s_ease;                 // [0] height, [1] forward
struct FpSmooth { bool init; double y, v; };
static FpSmooth s_sy;                 // the root height filter
static bool s_anchorOk; static double s_anchor[3]; // the nominal anchor at the last Present (jump test, Mooch distance)
static DWORD s_blinkUntil;            // GetTickCount() until which both eyes are black
static int s_viewSrc = -1;            // 0 boom, 1 first person, 2 Mooch: a change blinks
static DWORD s_stateLogTick; static UINT s_stateLogSkipped;
static bool s_shrinkRefused;          // ProxyCamDistVrOverride refused: not asked again until the next entry
struct FpViewIn { bool on; int kind; double B, root[3], h, f, leanMax, leanUp; };
static FpViewIn s_vw;                 // the view handed to H1 (set at Present, read by VrFpView in the same tick's render)
// casts (TICK; read by VrFpView): free length of each segment (kFree = no hit)
static double s_free[3] = {kFree, kFree, kFree};
static bool s_freeOk;                 // s_free holds a complete cast run
static DWORD s_freeTick;              // s_tickNo of that run (older than kFreeMaxAge ticks = no collision)
static double s_castRootY;            // the raw root height the ceiling cast started from
static const DWORD kFreeMaxAge = 3;
// level loads (stance upright): the map hash at the last TICK, a load flow seen at a Present since the last TICK
static DWORD s_lastMap;
static bool s_loadSeen;
static bool s_noTickLogged;           // the "TICK not installed" line is in the log
// hide list (prepared at Present, applied / restored around the world pass); cond = Darwin's conditional entry (applied
// only when the world-pass step asks), kind 0 Darwin / 1 gadget / 2 Mooch, joint = the gadget's joint id
enum { FPH_DARWIN = 0, FPH_GADGET = 1, FPH_MOOCH = 2 };
struct FpHideEnt { DWORD item; WORD wrote; bool applied, cond; BYTE kind; DWORD joint; };
static FpHideEnt s_hide[kHideMax];
static UINT s_hideN;
struct FpVtOk { DWORD vt; int ok; };
static FpVtOk s_vtCache[32];
static UINT s_vtCacheN;
struct FpVSum { DWORD tick; UINT active, busy; double b0; DWORD adopts, blinks, hits[3]; bool any; };
static FpVSum s_vsum;                 // 10 s view summary

// ============================================================================================
// FP4. Helpers
// ============================================================================================
static bool FFinite(double x) { return x == x && x > -1e30 && x < 1e30; }
static double FWrap(double a) {
    if (!FFinite(a) || a > 1e6 || a < -1e6) return 0.0;
    while (a > kPi) a -= 2.0 * kPi;
    while (a < -kPi) a += 2.0 * kPi;
    return a;
}
static double FClamp(double x, double lo, double hi) { return x < lo ? lo : x > hi ? hi : x; }
static float FDegF(double rad) { return (float)(rad / kDeg); }
static void FCopy(char* dst, size_t cap, const char* src) {
    if (dst && cap) _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : "");
}
static void FExc(const char* where) {
    if (!s_exc) s_excWhere = where;
    s_exc = true;
}
// SEH-guarded game memory access (no game call inside). 1 = done, 0 = not readable, -1 = exception.
static int FRd32(DWORD a, DWORD* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 4)) return 0;
        *v = Rd(a);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int FRd16(DWORD a, WORD* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 2)) return 0;
        *v = *(const volatile WORD*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int FRd8(DWORD a, BYTE* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 1)) return 0;
        *v = *(const volatile BYTE*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int FWr32(DWORD a, DWORD v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 4)) return 0;
        *(volatile DWORD*)a = v;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int FWr16(DWORD a, WORD v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 2)) return 0;
        *(volatile WORD*)a = v;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int FWr8(DWORD a, BYTE v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 1)) return 0;
        *(volatile BYTE*)a = v;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
// the same with the exception noted for the fault path (where = the step)
static bool Rd32(DWORD a, DWORD* v, const char* where) {
    const int r = FRd32(a, v);
    if (r < 0) FExc(where);
    return r > 0;
}
static bool Rd16(DWORD a, WORD* v, const char* where) {
    const int r = FRd16(a, v);
    if (r < 0) FExc(where);
    return r > 0;
}
static bool Rd8(DWORD a, BYTE* v, const char* where) {
    const int r = FRd8(a, v);
    if (r < 0) FExc(where);
    return r > 0;
}
static bool RdF(DWORD a, float* v, const char* where) {
    DWORD d = 0;
    if (!Rd32(a, &d, where)) return false;
    memcpy(v, &d, 4);
    return FFinite(*v);
}
static bool Wr32(DWORD a, DWORD v, const char* where) {
    const int r = FWr32(a, v);
    if (r < 0) FExc(where);
    return r > 0;
}
static bool Wr8(DWORD a, BYTE v, const char* where) {
    const int r = FWr8(a, v);
    if (r < 0) FExc(where);
    return r > 0;
}
static bool WrF(DWORD a, float f, const char* where) {
    DWORD d;
    memcpy(&d, &f, 4);
    return Wr32(a, d, where);
}
static bool FBits(DWORD a, float f) { // the float at a holds exactly f (compare-before-write)
    DWORD d = 0, want;
    memcpy(&want, &f, 4);
    return FRd32(a, &d) > 0 && d == want;
}

const char* VrFpStateName(int st) {
    static const char* const k[VRFS_COUNT] = {"off", "active", "busy", "frozen", "boom", "cutscene", "loading", "mooch"};
    return st >= 0 && st < VRFS_COUNT ? k[st] : "?";
}
const char* VrFpMethodName(UINT v) { return v == VRFM_DARWIN ? "darwin" : v == VRFM_TUNABLES ? "tunables" : "?"; }
const char* VrFpFoursModeName(UINT v) { return v == VRF4_TOGGLE ? "toggle" : v == VRF4_HOLD ? "hold" : "?"; }
const char* VrFpStayStoppedName(UINT v) { return v == VRFT_OFF ? "off" : v == VRFT_STOP ? "stop" : v == VRFT_RUN ? "run" : "?"; }
const char* VrFpEyeSourceName(UINT v) {
    return v == VRFE_BUTTON ? "button" : v == VRFE_BODY ? "body" : v == VRFE_FIXED ? "fixed" : "?";
}
const char* VrFpMoveDirName(UINT v) { return v == VRFD_HEAD ? "head" : v == VRFD_BODY ? "body" : "?"; }
const char* VrFpHideName(UINT v) { return v == VRFH_ALL ? "all" : v == VRFH_BODY ? "body" : v == VRFH_NONE ? "none" : "?"; }
const char* VrFpViewKindName(int k) {
    return k == VRFV_FP ? "fp" : k == VRFV_BUSY ? "busy" : k == VRFV_FROZEN ? "frozen" : "none";
}
const char* VrFpFnName(int i) { return i >= 0 && i < VRFN_COUNT ? kFnName[i] : "?"; }

// ============================================================================================
// FP5. The pure maths (no game access; mirrored by the local simulation script)
// ============================================================================================
// Darwin's per-tick mouse turn (the producer 0x5B04E0's KB/M formula): clamp(dx x s, +-100 s) x 0.01, the invert-X
// option, x [0x915778] / 35 x h+0x1934. The caller multiplies by FpTurnGain for B.
static double FMouseTurn(int dx, double sens, bool invX, double turnK, double ease) {
    double in = FClamp((double)dx * sens, -100.0 * sens, 100.0 * sens) * 0.01;
    if (invX) in = -in;
    return in * turnK / 35.0 * ease;
}
// Height / forward easing: smoothstep over T seconds from the value at the target change (T 0 = cut)
static void FEaseStep(FpEase* e, double th, double tf, double T, double dt) {
    if (!e->init) {
        e->init = true;
        e->from[0] = e->to[0] = e->cur[0] = th;
        e->from[1] = e->to[1] = e->cur[1] = tf;
        e->t = 0.0;
        return;
    }
    if (th != e->to[0] || tf != e->to[1]) {
        e->from[0] = e->cur[0];
        e->from[1] = e->cur[1];
        e->to[0] = th;
        e->to[1] = tf;
        e->t = 0.0;
    }
    if (T <= 0.0) {
        e->cur[0] = e->to[0];
        e->cur[1] = e->to[1];
        return;
    }
    e->t += dt;
    const double s = FClamp(e->t / T, 0.0, 1.0), k = s * s * (3.0 - 2.0 * s);
    for (int i = 0; i < 2; i++) e->cur[i] = e->from[i] + (e->to[i] - e->from[i]) * k;
}
// Root height step filter: a critically damped follower (smooth time T; the rational exp approximation keeps it stable
// for any dt), the lag clamped to kLagMax with the velocity reset at the clamp, so falls and jumps are not delayed
// visibly. T 0 = unfiltered.
static double FSmoothY(FpSmooth* f, double y, double T, double dt) {
    if (!f->init || T <= 0.0 || !FFinite(f->y)) {
        f->init = true;
        f->y = y;
        f->v = 0.0;
        return y;
    }
    const double w = 2.0 / T, x = w * dt, e = 1.0 / (1.0 + x + 0.48 * x * x + 0.235 * x * x * x);
    const double ch = f->y - y, tmp = (f->v + w * ch) * dt;
    f->v = (f->v - w * tmp) * e;
    f->y = y + (ch + tmp) * e;
    if (f->y < y - kLagMax) { f->y = y - kLagMax; f->v = 0.0; }
    else if (f->y > y + kLagMax) { f->y = y + kLagMax; f->v = 0.0; }
    return f->y;
}
// The head lean in world axes: o (WorldScale x the head offset from the recentre point, recentre axes) rotated by B,
// horizontal length at most leanMax, upward at most leanUp (downward the eye floor rule bounds it)
static void FLean(const double o[3], double B, double leanMax, double leanUp, double out[3]) {
    const double c = cos(B), s = sin(B);
    double x = o[0] * c + o[2] * s, z = -o[0] * s + o[2] * c, y = o[1];
    const double hl = sqrt(x * x + z * z);
    if (hl > leanMax && hl > 0.0) {
        x *= leanMax / hl;
        z *= leanMax / hl;
    }
    if (y > leanUp) y = leanUp;
    out[0] = x;
    out[1] = y;
    out[2] = z;
}
// The ceiling free length measured from a cast at raw root height castY, for an eye chain starting at root height y
static double FCeilFree(double free0, double castY, double y) {
    if (!(free0 < kFree)) return free0;
    const double up = y - castY;
    return up > 0.0 ? (free0 > up ? free0 - up : 0.0) : free0;
}
// The eye along the chain root -> up (h) -> forward along B (f) -> lean, each part limited to its free length; at least
// kEyeFloor above the root
static void FEyeChain(const double root[3], double h, double f, double B, const double lean[3], const double fr[3],
                      double eye[3]) {
    const double up = FClamp(h - kCeilStart, 0.0, fr[0] < kFree ? fr[0] : 1e3);
    double p[3] = {root[0], root[1] + kCeilStart + up, root[2]};
    const double fl = fabs(f) < fr[1] ? fabs(f) : fr[1], sg = f < 0.0 ? -1.0 : 1.0;
    p[0] += sg * sin(B) * fl;
    p[2] += sg * cos(B) * fl;
    const double ll = sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
    const double k = (ll > fr[2] && ll > 0.0) ? fr[2] / ll : 1.0;
    for (int i = 0; i < 3; i++) eye[i] = p[i] + lean[i] * k;
    if (eye[1] < root[1] + kEyeFloor) eye[1] = root[1] + kEyeFloor;
}

// ============================================================================================
// FP6. Signature gate
// ============================================================================================
static void FpEvalGate() {
    s_fs.gateDone = true;
    s_fs.sigs = kSigN;
    s_fs.gateOk = false;
    if (!IsKnownBuild()) {
        FCopy(s_fs.gateWhy, sizeof(s_fs.gateWhy), "build not recognised");
        VrLog("vr-fp: gate refused: build not recognised");
        return;
    }
    for (UINT i = 0; i < kSigN; i++) {
        if (BytesAt(kVrFpSigs[i].addr, kVrFpSigs[i].bytes)) continue;
        _snprintf_s(s_fs.gateWhy, sizeof(s_fs.gateWhy), _TRUNCATE, "signature %s mismatch", kVrFpSigs[i].name);
        VrLog("vr-fp: gate refused: signature %s mismatch", kVrFpSigs[i].name);
        return;
    }
    s_fs.gateOk = true;
    s_fs.gateWhy[0] = 0;
    VrLog("vr-fp: gate ok (%u signatures)", kSigN);
    // the all-fours stop hold: its own rows (a mismatch turns off only FpFoursStayStopped=stop)
    s_fs.stopSigs = kStopSigN;
    s_fs.stopGateOk = false;
    for (UINT i = 0; i < kStopSigN; i++) {
        if (BytesAt(kVrFpStopSigs[i].addr, kVrFpStopSigs[i].bytes)) continue;
        _snprintf_s(s_fs.stopGateWhy, sizeof(s_fs.stopGateWhy), _TRUNCATE, "signature %s mismatch", kVrFpStopSigs[i].name);
        VrLog("vr-fp: all-fours stop gate refused: signature %s mismatch (FpFoursStayStopped=stop is off)",
              kVrFpStopSigs[i].name);
        return;
    }
    s_fs.stopGateOk = true;
    s_fs.stopGateWhy[0] = 0;
    VrLog("vr-fp: all-fours stop gate ok (%u signatures)", kStopSigN);
}
static bool FpGateOk() {
    if (!s_fs.gateDone) FpEvalGate();
    return s_fs.gateOk;
}

// ============================================================================================
// FP7. Status, faults, logs
// ============================================================================================
static void FpPublish(bool force) {
    const DWORD now = GetTickCount();
    if (!force && s_state == s_pubState && now - s_pubTick < 100) return;
    s_pubTick = now;
    s_pubState = s_state;
    s_fs.state = s_state;
    s_fs.wantFours = s_want;
    VrLock();
    g_vr.fp = s_fs;
    VrUnlock();
}
static void FpHideRestoreAll(bool count);
static void FpTunRestore(const char* why);
struct FpChar;
static void FpStopRelease(const FpChar* ch, const char* why);
static void FpFault(const char* where) {
    if (!s_fs.faulted) VrLog("vr-fp: exception at %s: first person off until the next Enter VR (or FirstPerson off and on)",
                             where ? where : "?");
    s_exc = false;
    FpHideRestoreAll(false);
    FpTunRestore(NULL);
    s_exc = false;
    FpStopRelease(NULL, "exception");
    s_exc = false; // the restores are best effort: a second exception changes nothing here
    s_fs.faulted = true;
    s_fs.faults++;
    FCopy(s_fs.faultWhere, sizeof(s_fs.faultWhere), where);
    s_faultEnters = g_vr.mode.enters;
    s_fpSeenOff = false;
    s_state = VRFS_OFF;
    s_vw.on = false;
    FCopy(s_fs.why, sizeof(s_fs.why), "exception: first person off");
    if (g_vr.cfg.enabled) ProxyCamDistVrOverride(0.0f, false);
    FpPublish(true);
}
// a fault ends at a later Enter VR, or when FirstPerson is switched off and on
static bool FpFaultHolds() {
    if (!s_fs.faulted) return false;
    if (!g_vr.cfg.firstPerson) s_fpSeenOff = true;
    if (g_vr.mode.enters == s_faultEnters && !(s_fpSeenOff && g_vr.cfg.firstPerson)) return true;
    s_fs.faulted = false;
    s_fs.faultWhere[0] = 0;
    VrLog("vr-fp: re-armed after the exception");
    return false;
}

// ============================================================================================
// FP8. Darwin's functions and the reads both sides use
// ============================================================================================
static void FpScanFns(DWORD d, DWORD h) {
    memset(&s_fns, 0, sizeof(s_fns));
    s_fns.d = d;
    s_fns.h = h;
    DWORD n = 0, arr = 0;
    if (!Rd32(h + kMotorFnN, &n, "read motor") || !Rd32(h + kMotorFns, &arr, "read motor") || !arr || n > 64) return;
    for (DWORD i = 0; i < n; i++) {
        DWORD fn = 0, vt = 0;
        if (!Rd32(arr + 4 * i, &fn, "read motor") || !fn || !Rd32(fn, &vt, "read motor")) continue;
        for (int k = 0; k < VRFN_COUNT; k++)
            if (vt == kFnVt[k] && !s_fns.fn[k]) {
                s_fns.fn[k] = fn;
                s_fns.n++;
            }
    }
}
// The cached functions of Darwin item d (handler h): re-scanned on a new item or when a cached one fails its identity
static bool FpFnsFor(DWORD d, DWORD h) {
    if (!d || !h) return false;
    bool ok = s_fns.d == d && s_fns.h == h && s_fns.fn[VRFN_MOVE];
    for (int k = 0; ok && k < VRFN_COUNT; k++) {
        if (!s_fns.fn[k]) continue;
        DWORD vt = 0, hh = 0;
        if (!Rd32(s_fns.fn[k], &vt, "validate fn") || vt != kFnVt[k] || !Rd32(s_fns.fn[k] + kFnHandler, &hh, "validate fn") ||
            hh != h)
            ok = false;
    }
    if (!ok) FpScanFns(d, h);
    return s_fns.fn[VRFN_MOVE] != 0;
}
// current mode object, its vtable and id of function k (0 = none)
static void FpFnMode(int k, DWORD* mo, DWORD* moVt, DWORD* id) {
    *mo = *moVt = *id = 0;
    if (!s_fns.fn[k]) return;
    if (Rd32(s_fns.fn[k] + kFnModes, mo, "read fn mode") && *mo) {
        Rd32(*mo, moVt, "read fn mode");
        Rd32(*mo + kModeId, id, "read fn mode");
    }
}
struct FpChar {
    DWORD d, m, mooch, hd, ctlModeId; DWORD mo[VRFN_COUNT], moVt[VRFN_COUNT], id[VRFN_COUNT]; DWORD active; bool fnsOk;
    bool hpOk; float hp; // the health component's slot 0 (HP)
};
static void FpReadChar(FpChar* c) {
    memset(c, 0, sizeof(*c));
    Rd32(kDarwinPtr, &c->d, "read Darwin");
    Rd32(kCtrlPtr, &c->m, "read controlled");
    Rd32(kMoochPtr, &c->mooch, "read Mooch");
    DWORD vt = 0;
    if (!c->d || !Rd32(c->d + kCHandler, &c->hd, "read handler") || !c->hd || !Rd32(c->hd, &vt, "read handler") ||
        vt != kGPigHandlerVt) {
        c->hd = 0;
        return;
    }
    DWORD ctl = 0, mo = 0;
    if (Rd32(c->hd + kHdCtrl, &ctl, "read controller") && ctl && Rd32(ctl + 0x1C, &mo, "read controller") && mo)
        Rd32(mo + kModeId, &c->ctlModeId, "read controller");
    DWORD key = 0;
    if (Rd32(c->hd + kHdHealth + kHcKey, &key, "read health") && key == kDarwinHpKey)
        c->hpOk = RdF(c->hd + kHdHealth + kHcHp, &c->hp, "read health");
    c->fnsOk = FpFnsFor(c->d, c->hd);
    for (int k = 0; k < VRFN_COUNT; k++) {
        FpFnMode(k, &c->mo[k], &c->moVt[k], &c->id[k]);
        if (c->mo[k] && c->id[k] && c->id[k] != kInactiveId) c->active |= 1u << k;
    }
}
static int FpFlow() {
    DWORD fo = 0, v = 0;
    if (Rd32(kFlowPtr, &fo, "read flow") && fo && Rd32(fo + 8, &v, "read flow")) return (int)v;
    return -1;
}

// ============================================================================================
// FP9. Stance (TICK)
// ============================================================================================
struct FpTask { DWORD task; bool ok; DWORD flags; float stick, throttle; };
static void FpReadTask(DWORD hd, FpTask* t) {
    memset(t, 0, sizeof(*t));
    DWORD arr = 0, idx = 0, vt = 0;
    if (!Rd32(hd + kHdTasks, &arr, "read task") || !arr || !Rd32(kMoveTaskSlot, &idx, "read task") || idx >= 64 ||
        !Rd32(arr + 4 * idx, &t->task, "read task") || !t->task || !Rd32(t->task, &vt, "read task") || vt != kMoveTaskVt) {
        t->task = 0;
        return;
    }
    t->ok = Rd32(t->task + kTFlags, &t->flags, "read task") && RdF(t->task + kTStick, &t->stick, "read task") &&
            RdF(t->task + kTThrottle, &t->throttle, "read task");
}
struct FpWnd { DWORD wnd; bool ok; float c3c, c40, c44; };
static void FpReadWnd(FpWnd* w) {
    memset(w, 0, sizeof(*w));
    w->ok = Rd32(kWndPtr, &w->wnd, "read XGameWnd") && w->wnd && RdF(w->wnd + kWC3C, &w->c3c, "read XGameWnd") &&
            RdF(w->wnd + kWC40, &w->c40, "read XGameWnd") && RdF(w->wnd + kWC44, &w->c44, "read XGameWnd");
}
static double FpGameDt() { // T x dt of this tick (0 when unreadable)
    float t = 0.0f, dt = 0.0f;
    if (!RdF(kTimeScale, &t, "read dt") || !RdF(kFrameDt, &dt, "read dt")) return 0.0;
    const double v = (double)t * (double)dt;
    return v > 0.0 && v < 1.0 ? v : 0.0;
}

// FpStanceMethod=tunables: XGameWnd+0xC3C / +0xC44 (every GPigMove). The values found are saved at the first write and
// written back where a field holds the value written here.
static void FpTunRestore(const char* why) {
    if (!s_tun.held) return;
    UINT left = 0; // fields that do not hold the value written here (the game changed them): left as found
    if (s_tun.w3C) {
        if (FBits(s_tun.wnd + kWC3C, s_tun.our3C)) WrF(s_tun.wnd + kWC3C, s_tun.save3C, "tunables restore");
        else left++;
    }
    if (s_tun.w44) {
        if (FBits(s_tun.wnd + kWC44, s_tun.our44)) WrF(s_tun.wnd + kWC44, s_tun.save44, "tunables restore");
        else left++;
    }
    memset(&s_tun, 0, sizeof(s_tun));
    s_fs.tunablesHeld = false;
    if (why) VrLog("vr-fp: tunables put back (%s)%s", why, left ? "; a field changed by the game is left as found" : "");
}
static void FpTunApply(const FpWnd& w, bool fours) {
    if (!w.ok) return;
    if (s_tun.held && s_tun.wnd != w.wnd) FpTunRestore("XGameWnd changed");
    if (!s_tun.held) {
        s_tun.held = true;
        s_tun.wnd = w.wnd;
        s_tun.save3C = w.c3c;
        s_tun.save44 = w.c44;
        VrLog("vr-fp: tunables held (C3C %.3f, C44 %.3f saved)", w.c3c, w.c44);
    }
    const float t3C = fours ? 0.0f : s_tun.save3C, t44 = fours ? 0.05f : 1000.0f;
    if (w.c3c != t3C && WrF(w.wnd + kWC3C, t3C, "tunables")) s_fs.tunableWrites++;
    if (w.c44 != t44 && WrF(w.wnd + kWC44, t44, "tunables")) s_fs.tunableWrites++;
    s_tun.our3C = t3C;
    s_tun.our44 = t44;
    s_tun.w3C = true;
    s_tun.w44 = true;
    s_fs.tunablesHeld = true;
}

// The all-fours key: the game window in front, the menu closed, the overlay not latched off. A keyboard key counts only
// while the WndProc matched its press to the all-fours slot; Mouse 4 / Mouse 5 by their button state.
static bool FpKeyHeld() {
    const int vk = GPHotkeyGet(GPHK_VR_FOURS) & GPHK_VKMASK;
    if (!vk || g_gpOpen || g_gpFault || !g_gpWnd || GetForegroundWindow() != g_gpWnd) return false;
    if (vk != 0x05 && vk != 0x06 && !GPHotkeyFoursHeld()) return false;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
static const char* FpKeyWhy() { // NULL = the key may change the wanted stance
    const VrConfig& c = g_vr.cfg;
    if (!c.firstPerson) return "FirstPerson=0";
    if (!FpGateOk()) return "signature gate refused";
    if (s_fs.faulted) return "stopped after an exception";
    if (c.fpFlatTest) return NULL;
    const int vm = g_vr.mode.state;
    if (!c.enabled || (vm != VRMODE_RUNNING && vm != VRMODE_PAUSED)) return "VR is not running";
    if (s_state == VRFS_ACTIVE || s_state == VRFS_BUSY) return NULL;
    return s_fs.why[0] ? s_fs.why : VrFpStateName(s_state);
}
static void FpSetWant(bool want, const char* why) {
    if (want == s_want) return;
    s_want = want;
    s_idleS = 0.0;
    VrLog("vr-fp: %s wanted (%s)", want ? "all fours" : "upright", why);
}
static void FpKeyPoll(double gdt, const FpTask& t) {
    const VrConfig& c = g_vr.cfg;
    const bool down = FpKeyHeld();
    const bool edge = down && !s_keyDown;
    s_keyDown = down;
    const bool hold = c.fpFoursMode == VRF4_HOLD;
    const bool autoUp = !hold && s_want && c.fpAutoUpSec > 0.0f && t.ok;
    if (!edge && !autoUp && !(hold && s_want != down)) return; // nothing to decide this tick
    const char* why = FpKeyWhy();
    if (edge) {
        s_fs.presses++;
        if (why) {
            GPToast(GPTOAST_BAD, "First person is not active (%s)", why);
            VrLog("vr-fp: all-fours key pressed while first person is not active (%s)", why);
        }
    }
    if (why) return;
    // a stance chosen with the key is newer than a dash that started before it: B1's latch is dropped
    if (hold) {
        if (s_want != down) s_boostSeen = false;
        FpSetWant(down, "key held");
        return;
    }
    if (edge) {
        s_boostSeen = false;
        FpSetWant(!s_want, "key");
    }
    // toggle: FpFoursAutoUpSec seconds without stick input end all fours
    if (s_want && c.fpAutoUpSec > 0.0f && t.ok) {
        if (t.stick == 0.0f) {
            s_idleS += gdt;
            if (s_idleS >= c.fpAutoUpSec) FpSetWant(false, "no movement");
        } else s_idleS = 0.0;
    }
}

// a game call in flight: s_callOpen stays set when it does not return
static bool FpCallSetMode(DWORD fn, DWORD id) {
    DWORD vt = 0, slot = 0;
    if (!Rd32(fn, &vt, "mode request") || !Rd32(vt + 8 * 4, &slot, "mode request") || slot != kSetModeFn) return false;
    typedef DWORD(__fastcall * SetMode_t)(void* fn, void* edx, DWORD id); // 0x5BFA30, ret 4 -> AL
    s_callOpen = "GPigMove vt[8] (mode request)";
    const DWORD r = ((SetMode_t)slot)((void*)fn, 0, id) & 0xFF;
    s_callOpen = NULL;
    return r != 0;
}

// The all-fours stop hold ends (why: the reason, logged when the hold had cleared the byte). The clip-end byte goes back to
// 1 only where this hold cleared it, GPigMove sits in the same SprintToIdle mode object of the same Darwin and the
// byte holds the 0 written here; the next motor update then requests Inactive (the stock stand-up). ch = this tick's
// reads, or NULL (read here).
static void FpStopRelease(const FpChar* ch, const char* why) {
    if (!s_fs.stopHeld && !s_stop.cleared) return;
    if (s_stop.cleared && s_stop.mo) {
        FpChar local;
        if (!ch) {
            FpReadChar(&local);
            ch = &local;
        }
        bool put = false;
        if (ch->d == s_stop.d && s_fns.fn[VRFN_MOVE] == s_stop.fn && ch->mo[VRFN_MOVE] == s_stop.mo &&
            ch->moVt[VRFN_MOVE] == kVtModeSprintIdle && ch->id[VRFN_MOVE] == kIdSprintIdle) {
            BYTE b = 1;
            if (Rd8(s_stop.mo + kStopDone, &b, "stop release") && b == 0 && Wr8(s_stop.mo + kStopDone, 1, "stop release")) {
                put = true;
                s_fs.stopRestores++;
            }
        }
        VrLog("vr-fp: all-fours stop released (%s)%s", why ? why : "?",
              put ? ": clip-end byte put back, GPigMove leaves SprintToIdle at its next update" : "");
    }
    memset(&s_stop, 0, sizeof(s_stop));
    s_fs.stopHeld = false;
}

// S1 (FpFoursStayStopped=stop, all fours wanted, method darwin): GPigMove in its all-fours stop SprintToIdle with the stick
// released -> its clip-end byte back to 0 before the motor update, so the update 0x4F32B0 does not request Inactive.
// Anything else ends the hold (FpStopRelease); a stick, a jump, the weapon, the dash or a hit leave SprintToIdle through
// the engine itself.
static void FpStopRule(const FpChar& ch, const FpTask& t, UINT stay, bool blocked, bool boost) {
    const char* why = NULL;
    if (stay != VRFT_STOP) why = stay == VRFT_RUN ? "FpFoursStayStopped=run" : "FpFoursStayStopped=off";
    else if (!s_fs.stopGateOk) why = "stop signatures refused";
    else if (ch.id[VRFN_MOVE] != kIdSprintIdle || ch.moVt[VRFN_MOVE] != kVtModeSprintIdle || !ch.mo[VRFN_MOVE])
        why = "GPigMove not in its all-fours stop";
    else if (!t.ok || t.stick != 0.0f) why = "stick applied";
    else if (blocked) why = "weapon drawn";
    else if (boost) why = "boost";
    FCopy(s_fs.stopWhy, sizeof(s_fs.stopWhy), why);
    if (why) {
        FpStopRelease(&ch, why);
        return;
    }
    const DWORD mo = ch.mo[VRFN_MOVE];
    if (s_fs.stopHeld && (s_stop.d != ch.d || s_stop.mo != mo)) FpStopRelease(&ch, "another Darwin item");
    if (!s_fs.stopHeld) {
        memset(&s_stop, 0, sizeof(s_stop));
        s_stop.d = ch.d;
        s_stop.fn = s_fns.fn[VRFN_MOVE];
        s_stop.mo = mo;
        s_fs.stopHeld = true;
        s_fs.stopHolds++;
    }
    BYTE b = 0;
    if (Rd8(mo + kStopDone, &b, "stop hold") && b != 0 && Wr8(mo + kStopDone, 0, "stop hold")) {
        if (!s_stop.cleared) VrLog("vr-fp: all-fours stop held (the stop clip ended; GPigMove stays in SprintToIdle)");
        s_stop.cleared = true;
        s_fs.stopClears++;
    }
}

// GPigDash in its Dash mode (the charge 0x61000032 is not a dash)
static bool FpDashing(const FpChar& ch) { return ch.id[VRFN_DASH] == kIdDash && ch.moVt[VRFN_DASH] == kVtModeDash; }

// dashStart = the first TICK that reads GPigDash in Dash (s_dashPrev clear)
struct FpTickIn { FpChar c; FpTask t; FpWnd w; double gdt; bool dashStart; };
// S1 alone (a held stop across a tick where the stance gate reports only a BUSY / FROZEN view)
static void FpStopKeep(const FpTickIn& in) {
    const bool blocked = (in.c.active & ((1u << VRFN_CSTAND) | (1u << VRFN_STRAFE))) != 0;
    const bool boost = in.t.ok && (in.t.flags & kFlagDash);
    const UINT stay = g_vr.cfg.fpStayStopped < VRFT_COUNT ? g_vr.cfg.fpStayStopped : (UINT)VRFT_OFF;
    FpStopRule(in.c, in.t, stay, blocked, boost);
}
// The rules of the stance gate holding (gate checked by the caller)
static void FpStanceRules(const FpTickIn& in) {
    const VrConfig& c = g_vr.cfg;
    const FpChar& ch = in.c;
    const DWORD moveId = ch.id[VRFN_MOVE], moveMo = ch.mo[VRFN_MOVE], moveVt = ch.moVt[VRFN_MOVE];
    const bool blocked = (ch.active & ((1u << VRFN_CSTAND) | (1u << VRFN_STRAFE))) != 0;
    s_fs.stayStopped = c.fpStayStopped;
    const bool boost = in.t.ok && (in.t.flags & kFlagDash);
    const bool dashing = FpDashing(ch);
    const bool sprintSet = moveId == kIdSprint || moveId == kIdSprintTurn || moveId == kIdSprintOil;
    s_sprintTicks = moveId == kIdSprint ? s_sprintTicks + 1 : 0;
    // the run after a dash: from the Dash mode until GPigMove leaves the sprint modes for Move / MoveToIdle /
    // SprintToIdle / Turn180, or stays Inactive (another function owns locomotion) for kPostGrace ticks
    if (dashing) {
        if (!s_postBoost) s_fs.postBoosts++;
        s_postBoost = true;
        s_postGrace = 0;
    } else if (s_postBoost) {
        if (sprintSet) s_postGrace = 0;
        else if (moveId != kInactiveId) s_postBoost = false;
        else if (++s_postGrace > kPostGrace) s_postBoost = false;
    }
    // B1 (FpFoursClearOnBoost): a dash that starts while the all-fours toggle is on turns the toggle off at the dash's
    // end, so the upright rules take over from the run after it (with FpEyeSource=button the eye stays low through the
    // dash). The latch is set only on the dash's first tick and the key drops it (FpKeyPoll): a toggle turned on during
    // the dash stays on after it
    const bool toggleOn = s_want && c.fpFoursMode == VRF4_TOGGLE && c.fpClearOnBoost;
    if (dashing) {
        if (in.dashStart && toggleOn) s_boostSeen = true;
    } else if (s_boostSeen) {
        s_boostSeen = false;
        if (toggleOn) {
            s_fs.boostClears++;
            FpSetWant(false, "boost ended, FpFoursClearOnBoost=1");
        }
    }
    s_fs.blocked = blocked;
    s_fs.boost = boost;
    s_fs.postBoost = s_postBoost;
    s_fs.moveModeId = moveId;
    s_fs.dashModeId = ch.id[VRFN_DASH];
    s_fs.stick = in.t.ok ? in.t.stick : -1.0f;
    s_fs.throttle = in.t.ok ? in.t.throttle : -1.0f;
    if (c.fpMethod == VRFM_TUNABLES) {
        FCopy(s_fs.stopWhy, sizeof(s_fs.stopWhy), "method tunables");
        FpStopRelease(&ch, "method tunables");
        FpTunApply(in.w, s_want);
        return;
    }
    if (s_tun.held) FpTunRestore("method darwin");
    if (!moveMo || !in.w.ok) {
        FCopy(s_fs.stopWhy, sizeof(s_fs.stopWhy), "GPigMove not readable");
        FpStopRelease(&ch, "GPigMove not readable");
        return;
    }
    float timer = 0.0f;
    RdF(moveMo + kModeTimer, &timer, "read timer");
    s_fs.timer = timer;
    if (!s_want) {
        FCopy(s_fs.stopWhy, sizeof(s_fs.stopWhy), "upright wanted");
        FpStopRelease(&ch, "upright wanted");
        // R1: the Move timer held at 0 (a dash charge keeps its stock 0.3 s path)
        if (moveId == kIdMove && moveVt == kVtModeMove && !boost && timer != 0.0f && WrF(moveMo + kModeTimer, 0.0f, "R1"))
            s_fs.timerClamps++;
        // R2: stand up from a full-stick Sprint that is no dash and no stock post-dash run
        const bool runKept = s_postBoost && c.fpPostBoostRun;
        if (moveId == kIdSprint && moveVt == kVtModeSprint && !boost && !runKept && in.t.ok && in.t.stick >= in.w.c44 &&
            s_sprintTicks >= kR2Debounce && (LONG)(s_tickNo - s_r2Next) >= 0) {
            if (FpCallSetMode(s_fns.fn[VRFN_MOVE], kIdMove)) {
                s_fs.standUps++;
            } else {
                s_fs.standRefused++;
                s_r2Next = s_tickNo + kR2Retry;
                const DWORD now = GetTickCount();
                if (!s_refusedLogTick || now - s_refusedLogTick >= 10000) {
                    s_refusedLogTick = now | 1;
                    VrLog("vr-fp: stand-up refused by the arbitration (GPigMove Sprint, stick %.2f): retried in %u ticks",
                          in.t.stick, kR2Retry);
                }
            }
        }
        return;
    }
    // F1: Sprint at the next compare (any tilt above 0, or task flag 0x04 / 0x08: at zero stick without them the Move
    // update requests MoveToIdle before the compare); F2: the Sprint holds while the stick is applied; S2
    // (FpFoursStayStopped=run, the A/B test) also at zero stick, so the Sprint never runs out into the stop
    const UINT stay = c.fpStayStopped < VRFT_COUNT ? c.fpStayStopped : (UINT)VRFT_OFF;
    if (moveId == kIdMove && moveVt == kVtModeMove && !blocked) {
        const float t = in.w.c3c + 1.0f;
        if (timer != t && WrF(moveMo + kModeTimer, t, "F1")) s_fs.foursWrites++;
    } else if (moveId == kIdSprint && moveVt == kVtModeSprint && in.t.ok && in.t.stick > 0.0f) {
        if (timer != in.w.c40 && WrF(moveMo + kModeTimer, in.w.c40, "F2")) s_fs.sprintHolds++;
    } else if (moveId == kIdSprint && moveVt == kVtModeSprint && in.t.ok && stay == VRFT_RUN && !blocked && !boost) {
        if (timer != in.w.c40 && WrF(moveMo + kModeTimer, in.w.c40, "S2")) s_fs.stillHolds++;
    }
    // S1: the all-fours stop held while the stick stays released
    FpStopRule(ch, in.t, stay, blocked, boost);
}

// The stance gate; why = the first failing condition. *keepTun = the only failing condition is a first-person view in
// BUSY or FROZEN (an interaction, the first tick after a Pause): the method-T tunables stay held, the rules pause
static const char* FpStanceGate(const FpTickIn& in, bool* keepTun) {
    const VrConfig& c = g_vr.cfg;
    *keepTun = false;
    if (!c.firstPerson) return "FirstPerson=0";
    if (!c.fpUpright) return "FpUpright=0 (stock stance)";
    if (!in.c.d) return "no Darwin";
    if (in.c.m != in.c.d) return "Darwin is not controlled";
    if (!in.c.hd) return "Darwin's handler not recognised";
    if (!in.c.fnsOk) return "GPigMove not found on Darwin";
    if (in.c.ctlModeId != kDefModeId) return "controller not in its Default mode";
    if (!c.fpFlatTest && s_state != VRFS_ACTIVE) {
        *keepTun = s_state == VRFS_BUSY || s_state == VRFS_FROZEN;
        return "first person does not own the view";
    }
    return NULL;
}

static void FpStanceSumLine() {
    if (g_vr.cfg.log < 1) return;
    const DWORD now = GetTickCount();
    if (!s_tsum.tick) {
        memset(&s_tsum, 0, sizeof(s_tsum));
        s_tsum.tick = now | 1;
        s_tsum.clamps = s_fs.timerClamps;
        s_tsum.ups = s_fs.standUps;
        s_tsum.refused = s_fs.standRefused;
        s_tsum.fours = s_fs.foursWrites;
        s_tsum.holds = s_fs.sprintHolds;
        s_tsum.presses = s_fs.presses;
        s_tsum.stops = s_fs.stopHolds;
        s_tsum.still = s_fs.stillHolds;
        s_tsum.boostClears = s_fs.boostClears;
        return;
    }
    if (now - s_tsum.tick < 10000) return;
    VrLog("vr-fp: 10 s stance: %s (%s), timer clamps %lu, stand-ups %lu (refused %lu), fours writes %lu, sprint holds %lu, "
          "key presses %lu, stops held %lu (%s), zero-stick sprint holds %lu, toggles cleared by a boost %lu",
          s_want ? "all fours" : "upright", VrFpMethodName(g_vr.cfg.fpMethod), (unsigned long)(s_fs.timerClamps - s_tsum.clamps),
          (unsigned long)(s_fs.standUps - s_tsum.ups), (unsigned long)(s_fs.standRefused - s_tsum.refused),
          (unsigned long)(s_fs.foursWrites - s_tsum.fours), (unsigned long)(s_fs.sprintHolds - s_tsum.holds),
          (unsigned long)(s_fs.presses - s_tsum.presses), (unsigned long)(s_fs.stopHolds - s_tsum.stops),
          VrFpStayStoppedName(g_vr.cfg.fpStayStopped), (unsigned long)(s_fs.stillHolds - s_tsum.still),
          (unsigned long)(s_fs.boostClears - s_tsum.boostClears));
    s_tsum.tick = 0;
}

// ============================================================================================
// FP10. Collision casts for the eye (TICK, while the view is first person in an XR frame)
// ============================================================================================
// One engine raycast from a along d (length L); the free length (hit distance - kCastMargin, kFree = no hit). false =
// the raycast is refused (its signatures) or raised an exception inside the engine cast (the spawner's recipe catches
// it; its destructor runs).
static bool s_castOff;                // casts stopped for this run (refused, or three exceptions)
static void FpFreeClear() {           // no collision for the eye (the free lengths dropped)
    s_freeOk = false;
    for (int i = 0; i < 3; i++) {
        s_free[i] = kFree;
        s_fs.free[i] = -1.0f;
    }
}
static bool FpCast(const double a[3], const double dir[3], double L, int seg, double* free) {
    *free = kFree;
    if (!(L > 1e-4)) return true;
    const float s4[4] = {(float)a[0], (float)a[1], (float)a[2], 1.0f};
    const float d4[4] = {(float)(dir[0] * L), (float)(dir[1] * L), (float)(dir[2] * L), 0.0f};
    float hit[3] = {0.0f, 0.0f, 0.0f};
    s_callOpen = "engine raycast";
    const int r = GPEngineRaycast(s4, d4, hit);
    s_callOpen = NULL;
    if (r == -2) {
        s_castOff = true;
        FpFreeClear();
        FCopy(s_fs.castWhy, sizeof(s_fs.castWhy), "raycast signatures refused (GF_SPAWN_AIM): no collision for the eye");
        VrLog("vr-fp: %s", s_fs.castWhy);
        return false;
    }
    if (r < 0) {
        if (++s_fs.castFaults >= 3) {
            s_castOff = true;
            FpFreeClear();
            FCopy(s_fs.castWhy, sizeof(s_fs.castWhy), "three exceptions in the engine raycast: no collision for the eye");
            VrLog("vr-fp: %s", s_fs.castWhy);
        }
        return false;
    }
    if (r == 1) {
        const double dx = hit[0] - a[0], dy = hit[1] - a[1], dz = hit[2] - a[2];
        const double dist = sqrt(dx * dx + dy * dy + dz * dz);
        *free = dist > kCastMargin ? dist - kCastMargin : 0.0;
        s_fs.castHits[seg]++;
    }
    return true;
}
static void FpCasts(const FpChar& ch) {
    s_fs.castsOk = false;
    if (s_castOff || !(s_state == VRFS_ACTIVE || s_state == VRFS_BUSY) || !s_vw.on || !VrLoopInFrame()) return;
    float hy = 0.0f, hp = 0.0f, pRel[3] = {0.0f, 0.0f, 0.0f};
    if (!VrRenderHeadEarly(&hy, &hp, pRel)) return;
    float root[3];
    if (!RdF(ch.d + kCPos, &root[0], "read root") || !RdF(ch.d + kCPos + 4, &root[1], "read root") ||
        !RdF(ch.d + kCPos + 8, &root[2], "read root"))
        return;
    const VrConfig& c = g_vr.cfg;
    const double S = FClamp(c.worldScale, kVrWorldScaleMin, kVrWorldScaleMax);
    const double o[3] = {S * pRel[0], S * pRel[1], S * pRel[2]};
    double lean[3];
    FLean(o, s_vw.B, s_vw.leanMax, s_vw.leanUp, lean);
    double fr[3] = {kFree, kFree, kFree};
    // 1: ceiling (root + 0.02 -> root + h)
    const double p0[3] = {root[0], root[1] + kCeilStart, root[2]}, up[3] = {0.0, 1.0, 0.0};
    if (!FpCast(p0, up, s_vw.h - kCeilStart, 0, &fr[0])) return;
    const double upLen = FClamp(s_vw.h - kCeilStart, 0.0, fr[0] < kFree ? fr[0] : 1e3);
    // 2: forward offset along B from the (limited) top of the first segment
    const double p1[3] = {root[0], root[1] + kCeilStart + upLen, root[2]};
    const double sg = s_vw.f < 0.0 ? -1.0 : 1.0, fw[3] = {sg * sin(s_vw.B), 0.0, sg * cos(s_vw.B)};
    if (!FpCast(p1, fw, fabs(s_vw.f), 1, &fr[1])) return;
    const double fl = fabs(s_vw.f) < fr[1] ? fabs(s_vw.f) : fr[1];
    // 3: the head lean from the (limited) anchor
    const double p2[3] = {p1[0] + fw[0] * fl, p1[1], p1[2] + fw[2] * fl};
    const double ll = sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
    if (ll > 1e-4) {
        const double ld[3] = {lean[0] / ll, lean[1] / ll, lean[2] / ll};
        if (!FpCast(p2, ld, ll, 2, &fr[2])) return;
    }
    for (int i = 0; i < 3; i++) {
        s_free[i] = fr[i];
        s_fs.free[i] = fr[i] < kFree ? (float)fr[i] : -1.0f;
    }
    s_freeOk = true;
    s_freeTick = s_tickNo;
    s_castRootY = root[1];
    s_fs.castRuns++;
    s_fs.castsOk = true;
}

// ============================================================================================
// FP11. The view state, B, the rig writes, the anchor (Present)
// ============================================================================================
struct FpRig {
    DWORD hc, camModeId; bool rigOk; float yaw8B4, lim[2], ease; bool limOk; BYTE highlight;
};
static void FpReadRig(FpRig* r) {
    memset(r, 0, sizeof(*r));
    DWORD cm = 0, mo = 0;
    if (!Rd32(kCamMgr, &cm, "read camera") || !cm || !Rd32(cm + 0x144, &r->hc, "read camera") || !r->hc) return;
    if (Rd32(r->hc + kHMode, &mo, "read camera") && mo) Rd32(mo + 8, &r->camModeId, "read camera");
    r->rigOk = RdF(r->hc + kHYaw, &r->yaw8B4, "read rig");
    r->limOk = RdF(r->hc + kHLimLo, &r->lim[0], "read rig") && RdF(r->hc + kHLimHi, &r->lim[1], "read rig") &&
               r->lim[0] < r->lim[1] && r->lim[0] >= -1.6f && r->lim[1] <= 1.6f;
    if (!RdF(r->hc + kHEase, &r->ease, "read rig") || r->ease <= 0.0f || r->ease > 4.0f) r->ease = 1.0f;
    Rd8(r->hc + kHHighlight, &r->highlight, "read rig");
}
static bool FpCamIn(DWORD id, DWORD mask) {
    if ((id & 0xFFFFFF00u) != 0x44110000u) return false;
    const DWORD n = id & 0xFF;
    return n <= 31 && ((mask >> n) & 1u);
}
static bool FpOwns(int st) { return st == VRFS_ACTIVE || st == VRFS_BUSY || st == VRFS_FROZEN; }

// The state of this Present; *why = the reason of a fallback / OFF
static int FpEvalState(const FpChar& ch, const FpRig& rig, int flow, DWORD gfm, const char** why) {
    const VrConfig& c = g_vr.cfg;
    const int vm = g_vr.mode.state;
    *why = NULL;
    if (!c.firstPerson) { *why = "FirstPerson=0"; return VRFS_OFF; }
    if (vm != VRMODE_RUNNING && vm != VRMODE_PAUSED) { *why = "VR is not running"; return VRFS_OFF; }
    if (!FpGateOk()) { *why = "signature gate refused"; return VRFS_OFF; }
    if (!g_vr.mooch.gateDone || !g_vr.mooch.gateOk) { *why = "the Mooch steering's signature gate (camera / mouse rows)"; return VRFS_OFF; }
    if (g_vr.mooch.state != VRMO_OFF || (ch.m && ch.d && ch.m != ch.d)) { *why = "Mooch"; return VRFS_MOOCH; }
    if (!ch.d || !ch.hd) { *why = "no Darwin"; return VRFS_LOADING; }
    if (flow == 2 || flow == 5 || flow == 8 || flow == 9 || gfm) { *why = "loading / teleport"; return VRFS_LOADING; }
    if (flow == 4 || flow == 0x10 || flow == 0x11) {
        if (FpOwns(s_state) && s_vw.on) return VRFS_FROZEN;
        *why = "Pause / menu";
        return VRFS_LOADING;
    }
    if (flow == 6) { *why = "cutscene flow"; return VRFS_CUTSCENE; }
    if (flow != 3) { *why = "game flow"; return VRFS_LOADING; }
    if (!ch.fnsOk) { *why = "Darwin's motor functions not found"; return VRFS_BOOM; }
    if (FpCamIn(rig.camModeId, kCamScriptMask)) { *why = "scripted camera shot"; return VRFS_CUTSCENE; }
    if (FpCamIn(rig.camModeId, kCamRdvMask) || (ch.active & (1u << VRFN_RDV))) { *why = "RDV"; return VRFS_BOOM; }
    if (ch.active & (1u << VRFN_DEATH)) { *why = "death"; return VRFS_BOOM; }
    if (ch.hpOk && ch.hp <= 0.0f) { *why = "death (HP 0)"; return VRFS_BOOM; }
    if (ch.active & kFnBoom) { *why = "climb / ledge / grapple"; return VRFS_BOOM; }
    if (!FpCamIn(rig.camModeId, kCamFpMask | kCamScanMask)) { *why = "camera mode outside the gameplay set"; return VRFS_BOOM; }
    if (ch.active & kFpCapable) { s_busyRun = 0; return VRFS_ACTIVE; }
    if (ch.ctlModeId == kInactiveId) { s_busyRun = 0; *why = "control lock (noclip)"; return VRFS_ACTIVE; }
    if (++s_busyRun >= kBusyTicks) { *why = "interaction (no locomotion function active)"; return VRFS_BUSY; }
    return s_state == VRFS_BUSY ? VRFS_BUSY : VRFS_ACTIVE;
}

static void FpBlink(const char* why) {
    const UINT ms = g_vr.cfg.fpBlinkMs > kVrFpBlinkMsMax ? kVrFpBlinkMsMax : g_vr.cfg.fpBlinkMs;
    if (!ms) return;
    s_blinkUntil = (GetTickCount() + ms) | 1;
    s_fs.blinks++;
    FCopy(s_fs.blinkWhy, sizeof(s_fs.blinkWhy), why);
    if (g_vr.cfg.log >= 1) VrLog("vr-fp: blink %u ms (%s)", ms, why);
}

// B at the entry into the first-person view: H1's last base yaw when its pose write is at most kBFreshS old (the view
// keeps its direction), else the rig's yaw less the head yaw
static void FpSeedB(const FpRig& rig) {
    float by = 0.0f, fdt = 0.0f;
    DWORD bs = 0, st = 0;
    const bool fresh = VrRenderLastBaseYaw(&by, &bs) && FFinite(by) && Rd32(kStamp, &st, "read stamp") &&
                       RdF(kFrameDt, &fdt, "read dt") && fdt > 0.0f && (double)(LONG)(st - bs) * fdt <= kBFreshS &&
                       (LONG)(st - bs) >= 0;
    if (fresh) s_B = FWrap(by);
    else if (rig.rigOk) s_B = FWrap(FWrap(-(double)rig.yaw8B4) - s_headYaw);
    s_bOk = true;
    s_adoptArmed = false;
    VrLog("vr-fp: B seeded %.1f deg (%s)", s_B / kDeg, fresh ? "head-on-boom base yaw" : "camera yaw less the head yaw");
}

// Once per tick (frame stamp moved): the raw mouse X turn (Darwin's formula); *gameTurn = the engine's own turn of it
static double FpMouse(const FpRig& rig, double* gameTurn) {
    *gameTurn = 0.0;
    DWORD stamp = 0;
    bool tick = false;
    if (Rd32(kStamp, &stamp, "read stamp")) {
        tick = !s_stampOk || stamp != s_lastStamp;
        s_lastStamp = stamp;
        s_stampOk = true;
    }
    if (!tick) return 0.0;
    DWORD ms = 0, ux = 0, wnd = 0;
    float sens = 0.0f, turnK = 0.0f;
    BYTE invX = 0;
    if (!Rd32(kMousePtr, &ms, "read mouse") || !ms || !Rd32(ms + 0x30, &ux, "read mouse")) return 0.0;
    if (!Rd32(kWndPtr, &wnd, "read gains") || !wnd || !RdF(wnd + kWSens, &sens, "read gains") || !(sens > 0.0f) ||
        !RdF(kTurnGainG, &turnK, "read gains") || !Rd8(kInvX, &invX, "read gains"))
        return 0.0;
    const int dx = (int)ux;
    s_fs.mouseTicks++;
    *gameTurn = FMouseTurn(dx, sens, invX != 0, turnK, rig.ease);
    return *gameTurn * FClamp(g_vr.cfg.fpTurnGain, kVrFpTurnGainMin, kVrFpTurnGainMax);
}

// C6: the rig follows the view (data writes; CA_Highlight: the pitch only, B frozen and the adoption test off until the
// next yaw write, so the engine's highlight turn is not adopted)
static void FpRigWrite(const FpRig& rig) {
    const VrConfig& c = g_vr.cfg;
    if (!rig.hc) return;
    if (rig.highlight) {
        s_fs.highlightSkips++;
        s_adoptArmed = false;
    } else {
        const float look = (float)FWrap(-(s_B + s_headYaw));
        const float move = c.fpMoveDir == VRFD_BODY ? (float)FWrap(-s_B) : look;
        WrF(rig.hc + kHYaw, look, "rig write");
        WrF(rig.hc + kHLatch, move, "rig write");
        Wr8(rig.hc + kHHold, 0, "rig write");
        s_last8B4 = look;
        s_lastOk = true;
        s_adoptArmed = true;
    }
    if (rig.limOk) WrF(rig.hc + kHPitch, (float)FClamp(s_headPitch, rig.lim[0], rig.lim[1]), "rig write");
    s_fs.rigWrites++;
}

// Leaving the first-person view for a state it does not own: the rig yaw back to -B (the head yaw out of the engine
// camera, which H1's head-on-boom view adds again) and the pitch level, so the fallback camera faces B, its base yaw
// equals B, and a return seeds B from it unchanged. Not while CA_Highlight turns the camera (yaw) or the Mooch steering
// owns the rig (the caller).
static void FpRigPutBack(const FpRig& rig, const char* why) {
    if (!rig.hc || !s_bOk) return;
    if (!rig.highlight) {
        const float y = (float)FWrap(-s_B);
        WrF(rig.hc + kHYaw, y, "rig put back");
        WrF(rig.hc + kHLatch, y, "rig put back");
    }
    if (rig.limOk) WrF(rig.hc + kHPitch, (float)FClamp(0.0, rig.lim[0], rig.lim[1]), "rig put back");
    if (g_vr.cfg.log >= 1)
        VrLog("vr-fp: rig put back to B %.1f deg (%s%s)", s_B / kDeg, why, rig.highlight ? "; yaw left to CA_Highlight" : "");
}

// The eye height / forward targets of FpEyeSource
static void FpEyeTargets(const FpChar& ch, double* th, double* tf) {
    const VrConfig& c = g_vr.cfg;
    const double uh = FClamp(c.fpEyeH, kVrFpEyeHMin, kVrFpEyeHMax), uf = FClamp(c.fpEyeF, kVrFpEyeFMin, kVrFpEyeFMax);
    const double lh = FClamp(c.fpFoursH, kVrFpFoursHMin, kVrFpFoursHMax), lf = FClamp(c.fpFoursF, kVrFpFoursFMin, kVrFpFoursFMax);
    const DWORD mv = ch.id[VRFN_MOVE];
    const bool lowPose = mv == kIdSprint || mv == kIdSprintTurn || mv == kIdSprintOil || ch.id[VRFN_DASH] == kIdDash;
    s_bodyLowRun = lowPose ? s_bodyLowRun + 1 : 0;
    bool low = false;
    if (c.fpEyeSource == VRFE_BUTTON) low = s_want;
    else if (c.fpEyeSource == VRFE_BODY) low = s_bodyLowRun >= 2;
    *th = low ? lh : uh;
    *tf = low ? lf : (double)VrBodyEyeForward((float)uf); // FpBodyEyeForward with a headless body
    s_fs.eyeLow = low;
}

// All fours for the body unit: wanted (the key), the low eye, or the low pose for 2 Presents (sprint modes, the dash)
static bool FpFours() { return s_want || s_fs.eyeLow || s_bodyLowRun >= 2; }

// The anchor (ACTIVE / BUSY): root + eased height (the root height filtered) + eased forward along B; the view handed to H1
static void FpAnchor(const FpChar& ch) {
    const VrConfig& c = g_vr.cfg;
    float r[3];
    if (!RdF(ch.d + kCPos, &r[0], "read root") || !RdF(ch.d + kCPos + 4, &r[1], "read root") ||
        !RdF(ch.d + kCPos + 8, &r[2], "read root")) {
        s_vw.on = false;
        return;
    }
    double th = 0.0, tf = 0.0;
    FpEyeTargets(ch, &th, &tf);
    FEaseStep(&s_ease, th, tf, FClamp(c.fpEaseSec, kVrFpEaseMin, kVrFpEaseMax), s_dt);
    const double yf = FSmoothY(&s_sy, r[1], FClamp(c.fpSmoothSec, kVrFpSmoothMin, kVrFpSmoothMax), s_dt);
    const double h = s_ease.cur[0], f = s_ease.cur[1];
    const double a[3] = {r[0] + sin(s_B) * f, yf + h, r[2] + cos(s_B) * f};
    if (s_anchorOk) {
        const double dx = a[0] - s_anchor[0], dy = a[1] - s_anchor[1], dz = a[2] - s_anchor[2];
        const double jump = sqrt(dx * dx + dy * dy + dz * dz);
        if (jump > FClamp(c.fpBlinkJump, kVrFpBlinkJumpMin, kVrFpBlinkJumpMax)) {
            char w[48];
            _snprintf_s(w, sizeof(w), _TRUNCATE, "anchor jump %.2f", jump);
            FpBlink(w);
            s_fs.anchorJumps++;
        }
    }
    for (int i = 0; i < 3; i++) s_anchor[i] = a[i];
    s_anchorOk = true;
    FpViewIn v;
    memset(&v, 0, sizeof(v));
    v.on = true;
    v.kind = s_state == VRFS_BUSY ? VRFV_BUSY : VRFV_FP;
    v.B = s_B;
    v.root[0] = r[0];
    v.root[1] = yf;
    v.root[2] = r[2];
    v.h = h;
    v.f = f;
    v.leanMax = FClamp(c.fpLeanMax, kVrFpLeanMaxMin, kVrFpLeanMaxMax);
    v.leanUp = FClamp(c.fpLeanUp, kVrFpLeanUpMin, kVrFpLeanUpMax);
    s_vw = v;
    s_fs.targetH = (float)th;
    s_fs.targetF = (float)tf;
    s_fs.height = (float)h;
    s_fs.forward = (float)f;
    s_fs.rootY = r[1];
    s_fs.filtY = (float)yf;
    for (int i = 0; i < 3; i++) s_fs.anchor[i] = (float)a[i];
}

// ============================================================================================
// FP12. Hide (prepared at Present, applied around the world pass's scene build)
// ============================================================================================
// The vtable's MSVC class hierarchy names EXItem (the engine item whose WORD +0x10 the scene traversal tests). 1 / 0 / -1
static const char kExItemTd[] = ".?AVEXItem@@";
static int FpVtIsItemSEH(DWORD vt) {
    __try {
        if (vt < 0x00401000 || (vt & 3) || !Readable((const void*)(vt - 4), 4)) return 0;
        const DWORD col = Rd(vt - 4);
        if (!col || !Readable((const void*)col, 0x14) || Rd(col) != 0) return 0;
        const DWORD chd = Rd(col + 0x10);
        if (!chd || !Readable((const void*)chd, 0x10)) return 0;
        const DWORD nb = Rd(chd + 8), bca = Rd(chd + 0xC);
        if (!nb || nb > 32 || !bca || !Readable((const void*)bca, 4 * nb)) return 0;
        for (DWORD k = 0; k < nb; k++) {
            const DWORD bcd = Rd(bca + 4 * k);
            if (!bcd || !Readable((const void*)bcd, 4)) continue;
            const DWORD td = Rd(bcd);
            if (!td || !Readable((const void*)(td + 8), sizeof(kExItemTd))) continue;
            if (!memcmp((const void*)(td + 8), kExItemTd, sizeof(kExItemTd))) return 1;
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static bool FpVtIsItem(DWORD vt) {
    for (UINT i = 0; i < s_vtCacheN; i++)
        if (s_vtCache[i].vt == vt) return s_vtCache[i].ok > 0;
    const int r = FpVtIsItemSEH(vt);
    if (r < 0) FExc("hide class check");
    if (s_vtCacheN < 32) {
        s_vtCache[s_vtCacheN].vt = vt;
        s_vtCache[s_vtCacheN].ok = r;
        s_vtCacheN++;
    }
    return r > 0;
}
// Items hidden earlier and not restored (a scene build that did not return): put back where the word holds ours
static void FpHideRestoreAll(bool count) {
    for (UINT i = 0; i < s_hideN; i++) {
        FpHideEnt& e = s_hide[i];
        if (!e.applied) continue;
        WORD cur = 0;
        if (FRd16(e.item + kItemFlags, &cur) > 0 && cur == e.wrote) FWr16(e.item + kItemFlags, (WORD)(e.wrote | 1));
        else if (count) s_fs.hideChanged++;
        e.applied = false;
    }
}
static void FpHideAdd(DWORD item, BYTE kind, DWORD joint, bool cond) {
    if (!item || s_hideN >= kHideMax) return;
    for (UINT i = 0; i < s_hideN; i++)
        if (s_hide[i].item == item) return;
    WORD w = 0;
    if (!Rd16(item + kItemFlags, &w, "hide prep") || !(w & 1)) return; // drawn items only
    FpHideEnt& e = s_hide[s_hideN];
    e.item = item;
    e.wrote = 0;
    e.applied = false;
    e.cond = cond;
    e.kind = kind;
    e.joint = joint;
    s_hideN++;
    if (s_fs.hideItemN < 8) {
        s_fs.hideItem[s_fs.hideItemN] = item;
        s_fs.hideJoint[s_fs.hideItemN] = joint;
        s_fs.hideItemN++;
    }
}
static void FpHidePrep(const FpChar& ch) {
    FpHideRestoreAll(true);
    s_hideN = 0;
    s_fs.hideDarwin = false;
    s_fs.hideCond = false;
    s_fs.hideGadgets = 0;
    s_fs.hideMooch = false;
    s_fs.hideVtN = 0;
    s_fs.hideItemN = 0;
    const VrConfig& c = g_vr.cfg;
    if (c.fpHide == VRFH_NONE || !ch.d) return;
    // Darwin: unconditional (his body hidden), or conditional with a visible body (the body unit's plan of this Present)
    const bool cond = VrBodyDarwinEntry() == VRBD_COND;
    FpHideAdd(ch.d, FPH_DARWIN, 0, cond);
    s_fs.hideDarwin = s_hideN > 0;
    s_fs.hideCond = s_fs.hideDarwin && cond;
    if (c.fpHide != VRFH_ALL || !ch.hd) return;
    DWORD gs = 0, n = 0, arr = 0;
    if (Rd32(ch.hd + kHdGadgets, &gs, "read gadgets") && gs && Rd32(gs + kGsCount, &n, "read gadgets") && n <= 32 &&
        Rd32(gs + kGsArr, &arr, "read gadgets") && arr) {
        for (DWORD i = 0; i < n; i++) {
            DWORD g = 0, item = 0, vt = 0;
            if (!Rd32(arr + 4 * i, &g, "read gadgets") || !g || !Rd32(g + 4, &item, "read gadgets") || !item || item == ch.d)
                continue;
            if (!Rd32(item, &vt, "read gadgets") || !FpVtIsItem(vt)) continue;
            DWORD joint = 0;
            Rd32(g + kGJoint, &joint, "read gadgets");
            if (!VrBodyHideGadget(g, item, joint)) continue; // drawn with the body (the weapon, the jetpack per row)
            const UINT before = s_hideN;
            FpHideAdd(item, FPH_GADGET, joint, false);
            if (s_hideN > before) {
                s_fs.hideGadgets++;
                if (s_fs.hideVtN < 8) s_fs.hideVt[s_fs.hideVtN++] = vt;
            }
        }
    }
    // Mooch near the eye while Darwin is controlled
    const double hd = FClamp(c.fpMoochHide, kVrFpMoochHideMin, kVrFpMoochHideMax);
    if (ch.mooch && ch.mooch != ch.m && hd > 0.0 && s_anchorOk) {
        float p[3];
        if (RdF(ch.mooch + kCPos, &p[0], "read Mooch") && RdF(ch.mooch + kCPos + 4, &p[1], "read Mooch") &&
            RdF(ch.mooch + kCPos + 8, &p[2], "read Mooch")) {
            const double dx = p[0] - s_anchor[0], dy = p[1] - s_anchor[1], dz = p[2] - s_anchor[2];
            if (dx * dx + dy * dy + dz * dz < hd * hd) {
                const UINT before = s_hideN;
                FpHideAdd(ch.mooch, FPH_MOOCH, 0, false);
                s_fs.hideMooch = s_hideN > before;
            }
        }
    }
}

// ============================================================================================
// FP13. Entry points
// ============================================================================================
static void FpClock() {
    LARGE_INTEGER q;
    if (!s_qpcFreq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        s_qpcFreq = f.QuadPart > 0 ? f.QuadPart : 1;
    }
    QueryPerformanceCounter(&q);
    s_dt = s_qpcLast ? FClamp((double)(q.QuadPart - s_qpcLast) / (double)s_qpcFreq, 0.0, 0.1) : 0.0;
    s_qpcLast = q.QuadPart;
}

void VrFpTick() {
    if (GetCurrentThreadId() != g_mainTid) return;
    const VrConfig& c = g_vr.cfg;
    if (s_callOpen) { // the last tick's game call did not return: the core's TICK frame caught an exception in it
        const char* where = s_callOpen;
        s_callOpen = NULL;
        FpFault(where);
    }
    s_exc = false;
    s_tickNo++;
    // idle (FirstPerson=0, or neither VR running nor the flat test): no game reads; a key press answers with the toast
    const int vm = g_vr.mode.state;
    const bool vrOn = c.enabled && (vm == VRMODE_RUNNING || vm == VRMODE_PAUSED);
    if (!c.firstPerson || !(vrOn || c.fpFlatTest)) {
        if (s_tun.held) FpTunRestore(!c.firstPerson ? "FirstPerson=0" : "VR is not running");
        if (s_fs.stopHeld || s_stop.cleared) FpStopRelease(NULL, !c.firstPerson ? "FirstPerson=0" : "VR is not running");
        s_boostSeen = false;
        s_dashPrev = false;
        if (s_fs.faulted) FpFaultHolds();
        FpTask none;
        memset(&none, 0, sizeof(none));
        FpKeyPoll(0.0, none);
        s_fs.stanceOk = false;
        FCopy(s_fs.stanceWhy, sizeof(s_fs.stanceWhy), !c.firstPerson ? "FirstPerson=0" : "VR is not running (no flat test)");
        s_exc = false;
        FpPublish(false);
        return;
    }
    if (FpFaultHolds() || !FpGateOk()) {
        if (s_tun.held) FpTunRestore(s_fs.faulted ? "stopped after an exception" : "signature gate refused");
        s_dashPrev = false;
        FpPublish(false);
        return;
    }
    if (c.fpFlatTest && !s_flatLogged) {
        s_flatLogged = true;
        VrLog("vr-fp: stance flat test on (FpStanceFlatTest=1): stance rules without the headset view");
    }
    FpTickIn in;
    memset(&in, 0, sizeof(in));
    FpReadChar(&in.c);
    const bool dashNow = FpDashing(in.c); // B1 arms its latch on the dash's first tick only
    in.dashStart = dashNow && !s_dashPrev;
    s_dashPrev = dashNow;
    // a level load: a new Darwin item, a map change, or a load flow seen at a Present since the last TICK: upright
    DWORD map = 0;
    Rd32(kMapHash, &map, "read map");
    const char* load = NULL;
    if (in.c.d && in.c.d != s_lastDarwin && s_lastDarwin) load = "new Darwin item";
    else if (map && s_lastMap && map != s_lastMap) load = "map change";
    else if (s_loadSeen) load = "level load";
    if (load) {
        FpSetWant(false, load);
        s_postBoost = false;
        s_sprintTicks = 0;
        s_boostSeen = false;
        FpStopRelease(&in.c, load);
    }
    if (in.c.d) s_lastDarwin = in.c.d;
    if (map) s_lastMap = map;
    s_loadSeen = false;
    if (in.c.hd) FpReadTask(in.c.hd, &in.t);
    FpReadWnd(&in.w);
    in.gdt = FpGameDt();
    if (s_exc) { FpFault(s_excWhere); return; }
    FpKeyPoll(in.gdt, in.t);
    bool keepTun = false;
    const char* why = FpStanceGate(in, &keepTun);
    s_fs.stanceOk = why == NULL;
    FCopy(s_fs.stanceWhy, sizeof(s_fs.stanceWhy), why);
    if (!why) {
        FpStanceRules(in);
        FpStanceSumLine();
    } else {
        if (s_tun.held && !(keepTun && c.fpMethod == VRFM_TUNABLES)) FpTunRestore(why);
        // no rules this tick: a held all-fours stop goes back to the engine and a dash in progress is not followed, except
        // where the only failing condition is a first-person view in BUSY / FROZEN (the first tick after a Pause): the
        // stop hold continues there (S1 checks GPigMove again)
        if (keepTun && s_fs.stopHeld && s_want && c.fpMethod == VRFM_DARWIN) {
            FpStopKeep(in);
        } else {
            FCopy(s_fs.stopWhy, sizeof(s_fs.stopWhy), why);
            FpStopRelease(&in.c, why);
        }
        if (!keepTun) s_boostSeen = false;
    }
    if (s_exc) { FpFault(s_excWhere); return; }
    if (in.c.d && c.enabled) FpCasts(in.c);
    if (s_exc) { FpFault(s_excWhere); return; }
    FpPublish(false);
}

static void FpStateLog(int prev, int next, const char* why) {
    const DWORD now = GetTickCount();
    if (s_stateLogTick && now - s_stateLogTick < 250) { s_stateLogSkipped++; return; }
    s_stateLogTick = now | 1;
    VrLog("vr-fp: %s -> %s%s%s%s", VrFpStateName(prev), VrFpStateName(next), why ? " (" : "", why ? why : "", why ? ")" : "");
    if (s_stateLogSkipped) {
        VrLog("vr-fp: %u state changes in the last 250 ms not logged", s_stateLogSkipped);
        s_stateLogSkipped = 0;
    }
}
static void FpViewSumLine() {
    if (g_vr.cfg.log < 1) return;
    const DWORD now = GetTickCount();
    if (!s_vsum.tick) {
        memset(&s_vsum, 0, sizeof(s_vsum));
        s_vsum.tick = now | 1;
        s_vsum.b0 = s_B;
        s_vsum.adopts = s_fs.adopts;
        s_vsum.blinks = s_fs.blinks;
        for (int i = 0; i < 3; i++) s_vsum.hits[i] = s_fs.castHits[i];
        return;
    }
    if (s_state == VRFS_ACTIVE) s_vsum.active++;
    else if (s_state == VRFS_BUSY) s_vsum.busy++;
    if (now - s_vsum.tick < 10000) return;
    if (s_vsum.active || s_vsum.busy)
        VrLog("vr-fp: 10 s view: active %u / busy %u Presents, B delta %.1f deg, adoptions %lu, blinks %lu, cast hits %lu / %lu "
              "/ %lu, hidden %u, rig x%.2f",
              s_vsum.active, s_vsum.busy, FWrap(s_B - s_vsum.b0) / kDeg, (unsigned long)(s_fs.adopts - s_vsum.adopts),
              (unsigned long)(s_fs.blinks - s_vsum.blinks), (unsigned long)(s_fs.castHits[0] - s_vsum.hits[0]),
              (unsigned long)(s_fs.castHits[1] - s_vsum.hits[1]), (unsigned long)(s_fs.castHits[2] - s_vsum.hits[2]), s_hideN,
              s_fs.shrinkOn ? s_fs.shrinkM : 1.0f);
    s_vsum.tick = 0;
}

void VrFpFrame() {
    if (!g_vr.cfg.enabled) return;
    const VrConfig& c = g_vr.cfg;
    FpClock();
    s_exc = false;
    FpHideRestoreAll(true); // nothing applied survives a frame (the world pass restores its own)
    s_hideN = 0;
    s_fs.hideItemN = 0;
    s_fs.hideCond = false;
    if (FpFaultHolds()) { FpPublish(false); return; }
    FpChar ch;
    FpRig rig;
    memset(&ch, 0, sizeof(ch));
    memset(&rig, 0, sizeof(rig));
    int flow = -1;
    DWORD gfm = 0;
    const bool want = c.firstPerson && (g_vr.mode.state == VRMODE_RUNNING || g_vr.mode.state == VRMODE_PAUSED);
    if (want && FpGateOk()) {
        FpReadChar(&ch);
        FpReadRig(&rig);
        flow = FpFlow();
        Rd32(kGfmReq, &gfm, "read teleport request");
        if (flow == 2 || flow == 0xA || flow == 0xB || flow == 0x17) s_loadSeen = true; // Loading, PreLoading, PostGame, LoadHUD
    }
    if (s_exc) { FpFault(s_excWhere); return; }
    const int prev = s_state;
    const char* why = NULL;
    const int next = FpEvalState(ch, rig, flow, gfm, &why);
    if (next != VRFS_ACTIVE && next != VRFS_BUSY) s_busyRun = 0;
    FCopy(s_fs.why, sizeof(s_fs.why), why);
    s_fs.method = c.fpMethod;
    s_fs.eyeSource = c.fpEyeSource;
    s_fs.moveDir = c.fpMoveDir;
    s_fs.hide = c.fpHide;
    s_fs.foursMode = c.fpFoursMode;
    s_fs.stayStopped = c.fpStayStopped;
    s_fs.darwin = ch.d;
    s_fs.h = ch.hd;
    for (int k = 0; k < VRFN_COUNT; k++) {
        s_fs.fn[k] = s_fns.fn[k];
        s_fs.fnMode[k] = ch.id[k];
    }
    s_fs.activeMask = ch.active;
    s_fs.camModeId = rig.camModeId;
    s_fs.ctlModeId = ch.ctlModeId;
    if (next != prev) FpStateLog(prev, next, why);
    // view source: a cut between the first-person view, the head-on-boom view and the Mooch view blinks
    const int src = FpOwns(next) ? 1 : next == VRFS_MOOCH ? 2 : 0;
    if (s_viewSrc >= 0 && src != s_viewSrc && next != VRFS_OFF && prev != VRFS_OFF) {
        FpBlink(src == 1 ? "to first person" : src == 2 ? "to the Mooch view" : "to the head-on-boom view");
    }
    s_viewSrc = next == VRFS_OFF ? -1 : src;
    s_state = next;
    // head (this XR frame's early views)
    float hy = 0.0f, hp = 0.0f, pRel[3];
    if (VrLoopInFrame() && VrRenderHeadEarly(&hy, &hp, pRel)) {
        s_headYaw = hy;
        s_headPitch = hp;
        s_fs.headOk = true;
    } else s_fs.headOk = false;
    if (next == VRFS_ACTIVE || next == VRFS_BUSY) {
        if (!FpOwns(prev) || !s_bOk) {
            FpSeedB(rig);
            s_anchorOk = false;
            s_sy.init = false;
            s_ease.init = false;
            s_shrinkRefused = false;
            s_fs.shrinkWhy[0] = 0;
            FpFreeClear();
        }
        double gameTurn = 0.0;
        const double turn = FpMouse(rig, &gameTurn);
        if (next == VRFS_ACTIVE && !rig.highlight) {
            // adoption: the rig yaw moved beyond what the game's own mouse turn explains (teleport, respawn, Jump to)
            if (s_adoptArmed && s_lastOk && rig.rigOk) {
                const double predicted = (double)s_last8B4 - gameTurn;
                if (fabs(FWrap((double)rig.yaw8B4 - predicted)) > kAdoptRad) {
                    s_B = FWrap(FWrap(-(double)rig.yaw8B4) - s_headYaw);
                    s_fs.adopts++;
                    s_anchorOk = false;
                    s_sy.init = false;
                    VrLog("vr-fp: engine yaw jump adopted (B %.1f deg)", s_B / kDeg);
                    FpBlink("yaw jump");
                }
            }
            s_B = FWrap(s_B + turn);
        }
        FpRigWrite(rig);
        // C5: the rig shrink (a refusal is not retried until the next entry into the first-person view)
        const float m = c.fpRigShrink;
        const bool shrink = m >= kVrFpRigShrinkMin && m <= kVrFpRigShrinkMax;
        if (shrink && !s_shrinkRefused) {
            const char* cw = ProxyCamDistVrOverride(m, true);
            if (cw) {
                s_shrinkRefused = true;
                FCopy(s_fs.shrinkWhy, sizeof(s_fs.shrinkWhy), cw);
                VrLog("vr-fp: rig shrink refused: %s", cw);
            }
            s_fs.shrinkOn = !cw;
            s_fs.shrinkM = m;
        } else if (!shrink && s_fs.shrinkOn) {
            ProxyCamDistVrOverride(0.0f, false);
            s_fs.shrinkOn = false;
            s_fs.shrinkM = 1.0f;
        }
        FpAnchor(ch);
        VrBodyPlan(next, FpFours());
        FpHidePrep(ch);
        if (!g_gpActive) { // the TICK hook exists only with the overlay: no stance rules, eye casts or all-fours key
            static const char kNoTick[] = "GPigMAN TICK not installed ([Overlay] Enabled=0)";
            s_fs.stanceOk = false;
            FCopy(s_fs.stanceWhy, sizeof(s_fs.stanceWhy), kNoTick);
            FCopy(s_fs.castWhy, sizeof(s_fs.castWhy), kNoTick);
            if (!s_noTickLogged) {
                s_noTickLogged = true;
                VrLog("vr-fp: %s: the view runs without the stance rules, the eye collision casts and the all-fours key", kNoTick);
            }
        }
    } else if (next == VRFS_FROZEN) {
        VrBodyPlan(next, FpFours());
        FpHidePrep(ch); // the last anchor and B, the live head (Pause: no update, no writes)
    } else {
        VrBodyPlan(next, FpFours());
        if (FpOwns(prev) && !(next == VRFS_MOOCH && g_vr.mooch.state == VRMO_ACTIVE)) {
            if (!rig.hc) FpReadRig(&rig);
            FpRigPutBack(rig, why ? why : VrFpStateName(next));
        }
        s_vw.on = false;
        s_adoptArmed = false;
        s_lastOk = false;
        if (FpOwns(prev) || s_fs.shrinkOn) ProxyCamDistVrOverride(0.0f, false);
        s_fs.shrinkOn = false;
        if (next == VRFS_MOOCH) s_bOk = false; // B seeds again from the Mooch view on the return
    }
    if (s_exc) { FpFault(s_excWhere); return; }
    s_fs.hideN = s_hideN;
    s_fs.bodyYawDeg = FDegF(s_B);
    s_fs.headYawDeg = FDegF(s_headYaw);
    s_fs.headPitchDeg = FDegF(s_headPitch);
    s_fs.blinkOn = VrFpBlinkNow();
    FpViewSumLine();
    FpPublish(next != prev);
}

bool VrFpView(const float e0[3], const float leanScaled[3], VrFpViewOut* out) {
    (void)e0;
    if (!out || !leanScaled || !s_vw.on || !FpOwns(s_state)) return false;
    const FpViewIn& v = s_vw;
    const double o[3] = {leanScaled[0], leanScaled[1], leanScaled[2]};
    double lean[3], eye[3];
    FLean(o, v.B, v.leanMax, v.leanUp, lean);
    // the free lengths of the last complete cast run while at most kFreeMaxAge ticks old (else no collision); the ceiling
    // length counts from the raw root the cast started at, so a filtered root above it (going down) shortens it
    double fr[3] = {kFree, kFree, kFree};
    if (s_freeOk && s_tickNo - s_freeTick <= kFreeMaxAge) {
        for (int i = 0; i < 3; i++) fr[i] = s_free[i];
        fr[0] = FCeilFree(fr[0], s_castRootY, v.root[1]);
    }
    FEyeChain(v.root, v.h, v.f, v.B, lean, fr, eye);
    for (int i = 0; i < 3; i++) {
        if (!FFinite(eye[i])) return false;
        out->eye[i] = (float)eye[i];
        out->free[i] = fr[i] < kFree ? (float)fr[i] : -1.0f;
        s_fs.eye[i] = (float)eye[i];
    }
    out->kind = s_state == VRFS_FROZEN ? VRFV_FROZEN : v.kind;
    out->baseYaw = (float)v.B;
    s_fs.viewKind = out->kind;
    s_fs.views++;
    return true;
}

int VrFpHideApply(bool darwinCond) {
    UINT n = 0;
    for (UINT i = 0; i < s_hideN; i++) {
        FpHideEnt& e = s_hide[i];
        if (e.cond && !darwinCond) continue; // Darwin drawn on this pass (his body is visible)
        WORD w = 0;
        if (FRd16(e.item + kItemFlags, &w) <= 0 || !(w & 1)) continue;
        e.wrote = (WORD)(w & ~1);
        if (FWr16(e.item + kItemFlags, e.wrote) > 0) {
            e.applied = true;
            n++;
        }
    }
    if (n) s_fs.hideApplied++;
    return (int)n;
}

void VrFpHideRestore() { FpHideRestoreAll(true); }

UINT VrFpHiddenGadgets(DWORD* items, UINT max) {
    UINT n = 0;
    for (UINT i = 0; i < s_hideN && n < max; i++)
        if (s_hide[i].kind == FPH_GADGET) items[n++] = s_hide[i].item;
    return n;
}

bool VrFpBlinkNow() { return s_blinkUntil && (LONG)(s_blinkUntil - GetTickCount()) > 0; }

void VrFpRelease(const char* why) {
    s_exc = false;
    FpHideRestoreAll(false);
    s_hideN = 0;
    FpTunRestore(why ? why : "VR ended");
    if (!g_vr.cfg.fpFlatTest) { // the flat test keeps its stance rules without VR
        FpStopRelease(NULL, why ? why : "VR ended");
        s_boostSeen = false;
        s_exc = false;
    }
    if (FpOwns(s_state) && g_vr.mooch.state != VRMO_ACTIVE && s_fs.gateOk && g_vr.mooch.gateOk) {
        FpRig rig;
        FpReadRig(&rig);
        FpRigPutBack(rig, why ? why : "VR ended");
    }
    if (s_fs.shrinkOn || FpOwns(s_state)) ProxyCamDistVrOverride(0.0f, false);
    s_fs.shrinkOn = false;
    if (FpOwns(s_state)) VrLog("vr-fp: released (%s)", why ? why : "VR ended");
    s_state = VRFS_OFF;
    s_viewSrc = -1;
    s_vw.on = false;
    s_bOk = false;
    s_adoptArmed = false;
    s_lastOk = false;
    s_exc = false;
    FCopy(s_fs.why, sizeof(s_fs.why), why ? why : "VR ended");
    FpPublish(true);
}

void VrFpOnDetach() {
    FpHideRestoreAll(false);
    // a held all-fours stop: the clip-end byte back where Darwin, his GPigMove and its current SprintToIdle mode object are
    // the ones of the hold and the byte holds the 0 written here
    if (s_stop.cleared && s_stop.mo) {
        DWORD d = 0, hd = 0, fvt = 0, fh = 0, cur = 0, mvt = 0, id = 0;
        BYTE b = 1;
        if (FRd32(kDarwinPtr, &d) > 0 && d == s_stop.d && FRd32(d + kCHandler, &hd) > 0 && FRd32(s_stop.fn, &fvt) > 0 &&
            fvt == kFnVt[VRFN_MOVE] && FRd32(s_stop.fn + kFnHandler, &fh) > 0 && fh == hd &&
            FRd32(s_stop.fn + kFnModes, &cur) > 0 && cur == s_stop.mo && FRd32(cur, &mvt) > 0 && mvt == kVtModeSprintIdle &&
            FRd32(cur + kModeId, &id) > 0 && id == kIdSprintIdle && FRd8(cur + kStopDone, &b) > 0 && b == 0)
            FWr8(cur + kStopDone, 1);
        memset(&s_stop, 0, sizeof(s_stop));
    }
    if (s_tun.held) {
        if (s_tun.w3C && FBits(s_tun.wnd + kWC3C, s_tun.our3C)) {
            DWORD d;
            memcpy(&d, &s_tun.save3C, 4);
            FWr32(s_tun.wnd + kWC3C, d);
        }
        if (s_tun.w44 && FBits(s_tun.wnd + kWC44, s_tun.our44)) {
            DWORD d;
            memcpy(&d, &s_tun.save44, 4);
            FWr32(s_tun.wnd + kWC44, d);
        }
        memset(&s_tun, 0, sizeof(s_tun));
    }
}
