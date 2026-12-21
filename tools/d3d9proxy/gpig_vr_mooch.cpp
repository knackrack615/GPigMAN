// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR: Mooch steering in the head-on-boom camera (contract: gpig_vr.h).
// In KB/M the game steers Mooch's flight with a virtual cursor stick: EXMouse [0x99B6B0] +0x14/+0x18, integrated from
// DirectInput deltas, read as a fraction of the back buffer (pad+0x1FC4/+0x1FC8); Fly_Active (0x5B4CB8) turns with its X
// offset and integrates the camera rig pitch h+0x8B8 (the climb target, task+0x34 = -h+0x8B8) from its Y offset. In the
// headset that stick cannot be seen and the rig pitch is not shown, so while Mooch flies in VR this unit owns his flight
// targets:
//   heading  a yaw B owned here: at the first steering tick of a flight the yaw the user sees (H1's base yaw), turned by
//            the raw mouse X delta with Darwin's mouse-turn gain ([0x915778] / 35 x h+0x1934 x MoochTurnGain, invert-X
//            byte [0x915855]); MoochSteer=look adds the head yaw beyond MoochYawDeadzoneDeg. The written heading psi_c is
//            held within 150 deg of Mooch's actual heading task+0x30 along the continuously followed difference, so the
//            motor's +-pi unwrap never reverses a turn, also after a flick of more than 180 deg.
//   climb    head_pitch / look: the head's pitch, shaped (dead zone around the neutral, catch-up or offset shape, gain,
//            max climb, yaw fade for head_pitch, engage latch); mouse: mouse Y integrated with Darwin's pitch gain
//            ([0x91577C] / 80 x h+0x1934, invert-Y byte [0x915856]). No usable head: the last target is held for 0.5 s,
//            then eased to level at 30 deg/s.
//   stick    the engine's own centring byte pad+0x27A4 (read only at 0x48AA4A) pins the cursor fields at 0.5, so the stick
//            adds no turn and no pitch rate.
// Writes at Present (VrHook_Present, after VrCoreVrFrame: after this tick's update, before its render), each in its own
// SEH block: W1 h+0x8B4 and W2 h+0x190C = -psi_c, W3 byte h+0x1914 = 0, W4 h+0x8B8 = phi_t, W5 task+0x2C = psi_c and
// task+0x34 = -phi_t, W6 byte pad+0x27A4 = 1. h = [[0x915750]+0x144], handler = [[0x912AA4]+0x144], task =
// [[handler+0x4EC] + 4 x [0x9155FC]] with vtable 0x6FBD2C, pad = [0x9905CC]. No game function is called, no code is
// patched.
// View (VrMoochView, from H1 in gpig_vr_render.cpp): while the steering owns Mooch the head-on-boom base yaw is B and
// the base eye is a level chase eye MoochChaseDist behind Mooch along B (MoochChaseYaw=flight: along his heading),
// raised by the effective MoochChaseRaiseDeg, plus the head lean clamped so that it cannot steer (a slow vertical
// settle, a length limit, and Mooch's depression from the eye held within raise +- parallax at the eye's horizontal
// distance). Mooch's elevation seen from that eye does not depend on his climb: looking at him commands level flight.
// MoochView=rig keeps the game camera's eye and adds its measured depression to the head pitch.
// States: OFF (not owned), WAIT (owned, a gate holds: pin only), ACTIVE (writes), HOLD (Pause entered from ACTIVE: pin
// only, B kept; a Pause entered from WAIT stays WAIT), RELEASING (VR ends or MoochSteer=off mid-flight: rig levelled at
// entry, pin kept until the game size is back, at most 10 s once the VR mode is OFF / RUNNING / PAUSED, then the cursor
// centred at the engine's init values XD W/2, H/2 and the pin dropped). A return to Darwin drops the pin unless
// Darwin's walking Default mode (vt 0x7180F4) owns it.
// Nothing here acts with [VR] Enabled=0 (VrHook_Present runs only on the Ex device), after the signature gate refused, or
// with MoochSteer=off outside a RELEASING it started.
// Threads: the device thread (the game's main thread) only.
#include "gpig_vr.h"
#include "gpig_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ============================================================================================
// MO1. Engine addresses (2009-06-04 Steam build; every use sits behind the signature gate)
// ============================================================================================
static const DWORD kCtrlPtr = 0x00912AA4;   // the controlled character (Darwin or Mooch)
static const DWORD kMoochPtr = 0x009128E8;  // Mooch
static const DWORD kCamMgr = 0x00915750;    // camera manager: [+0x144] = the camera handler h
static const DWORD kPadPtr = 0x009905CC;    // pad
static const DWORD kMousePtr = 0x0099B6B0;  // EXMouse
static const DWORD kXdPtr = 0x0099B5EC;     // XDisplay: u16 +0x0A / +0x0C = back-buffer W / H
static const DWORD kWndPtr = 0x00912784;    // XGameWnd: float +0xD7C = mouse sensitivity
static const DWORD kFlowPtr = 0x009159C4;   // game flow: [+8] = flow id
static const DWORD kTaskSlot = 0x009155FC;  // the task slot index
static const DWORD kCtlLock = 0x00912450;   // control lock (Fly_Active zeroes the task inputs while set)
static const DWORD kStamp = 0x00AA75F0;     // frame stamp (+1 per tick)
static const DWORD kInvX = 0x00915855, kInvY = 0x00915856;           // option bytes: invert X, invert Y (0 = stock flip)
static const DWORD kTurnGainG = 0x00915778, kPitchGainG = 0x0091577C; // Darwin's mouse turn / pitch gains (1.35 / 1.17)
static const DWORD kTaskVt = 0x006FBD2C;    // Mooch's flight task
static const DWORD kDefModeVt = 0x007180F4; // Darwin's walking Default controller mode (its update owns the pin)
static const DWORD kCamFly = 0x44110007, kFlyActive = 0x61000007, kFlyScan = 0x61000087;
// camera handler h
static const DWORD kHMode = 0x4B4, kHYaw = 0x8B4, kHPitch = 0x8B8, kHLimLo = 0x8E0, kHLimHi = 0x8E4, kHTurn = 0x91C,
                   kHRate = 0x920, kHLatch = 0x190C, kHHold = 0x1914, kHEase = 0x1934, kHHighlight = 0x1AB4;
// character / handler / controller / task / pad / EXMouse
static const DWORD kCPos = 0xE8, kCHandler = 0x144, kHdTasks = 0x4EC, kHdCtrl = 0x510, kCtlMode = 0x1C, kModeId = 8;
static const DWORD kTIn0 = 0x04, kTIn1 = 0x08, kTIn2 = 0x0C, kTSpeed = 0x24, kTHdgTgt = 0x2C, kTHdg = 0x30, kTPitchTgt = 0x34,
                   kTPitch = 0x38;
static const DWORD kPRawX = 0x1FCC, kPRawY = 0x1FD0, kPScheme = 0x278C, kPPin = 0x27A4;
static const DWORD kMCurX = 0x14, kMCurY = 0x18, kMInitX = 0x1C, kMInitY = 0x20, kMDx = 0x30, kMDy = 0x34;
static const DWORD kWSens = 0xD7C;

static const double kPi = 3.14159265358979323846, kDeg = kPi / 180.0;
static const double kTurnAheadRad = 150.0 * kDeg;  // the written heading stays within this of the actual heading
static const double kFadeFullDeg = 30.0;           // head_pitch: full pitch weight within this head yaw
static const double kNoHeadHoldS = 0.5, kNoHeadEaseRadS = 30.0 * kDeg;
static const double kMoveHoldS = 0.3;              // MoochSteerOnlyMoving: hold after the last move input
static const double kRigEasePerS = 3.0;            // MoochView=rig: depression easing (the motor's own rate)
static const DWORD kSettleMs = 10000;              // RELEASING: the settle timeout (counted while the VR mode is calm)
static const UINT kSettlePresents = 3;             // RELEASING: equal game sizes over this many Presents
static const double kLimDefault = 1.41372;         // Fly pitch limit (h+0x8E0 / +0x8E4) when the live values are unusable

// ============================================================================================
// MO2. Signatures (38 rows; the two vtable dwords at 0x718100 / 0x718108 are data, the rest code; none covers a patched
// byte). Checked once, with IsKnownBuild; a mismatch keeps the steering off for the process.
// ============================================================================================
struct VrMoochSig { const char* name; DWORD addr; const char* bytes; };
static const VrMoochSig kVrMoochSigs[] = {
    // who is controlled: Mooch globals, Fly_Active enter, the cleanup that hands control back
    {"VR_M_IsMooch", 0x00540F60, "A1 A4 2A 91 00 3B 05 E8 28 91 00 0F 94 C0 C3"},
    {"VR_M_FlyEnterCtl", 0x005B4A09, "A3 A4 2A 91 00 A3 88 27 91 00 E8 B8 92 EE FF A1"},
    {"VR_M_CleanupCtl", 0x005B48A2, "39 05 A4 2A 91 00 A1 DC 28 91 00 75 09 3B C3 74 1E A3 A4 2A 91 00"},
    // handler+0x510 = controller; Fly_Active: control lock, task slot, task vtable
    {"VR_M_HandlerCtrl", 0x0054065E, "4E 37 07 00 EB 02 33 C0 89 86 10 05 00 00 89 70 18 8B 86 10"},
    {"VR_M_FlyLockTask", 0x005B4AB6, "83 3D 50 24 91 00 00 57 8B F9 89 7C 24 60 74 68"},
    {"VR_M_FlyTaskSlot", 0x005B4ADD, "8B 40 2C 8B 0D FC 55 91 00 8B 04 88 85 C0 0F 84"},
    {"VR_M_TaskCtorVt", 0x004B9CC5, "C7 00 2C BD 6F 00"},
    // Fly_Active KB/M branch: cursor read, h+0x8B8 -> climb target, heading base 0x52ACC0, task stores
    {"VR_M_KbmCursor", 0x005B4CB2, "0F 84 87 07 00 00 85 FF F3 0F 10 85 C4 1F 00 00"},
    {"VR_M_KbmPitch", 0x005B4D2C, "F3 0F 10 87 B8 08 00 00 F3 0F 11 44 24 14"},
    {"VR_M_KbmHeadBase", 0x005B509E, "E8 1D 5C F7 FF D9 5C 24 1C"},
    {"VR_M_KbmTaskSt", 0x005B53F8, "0F 28 C3 F3 0F 5C 44 24 14 F3 0F 5C 5C 24 18 F3 0F 11 43 34 F3 0F 10 44 24 1C F3 0F "
                                   "11 43 2C"},
    // pad branch (the scheme gate), pad heading integration of task+0x2C
    {"VR_M_PadPitch", 0x005B5444, "CF E8 76 58 F7 FF DD D8 F3 0F 10 87 B8 08 00 00"},
    {"VR_M_PadHeading", 0x005B56C7, "F3 0F 10 46 2C 0F 5A C0 F2 0F 58 C8 66"},
    // Fly_Active tail: Fly camera request, h+0x91C / h+0x920 from the task
    {"VR_M_TailCam", 0x005B5DCC, "E8 EF 11 F0 FF 83 F8 06 74 41 B9 38 57 91 00 E8 C0 FD F5 FF 85 C0 74 33 0F 57 C0 F3 0F "
                                 "11 80 A4 09 00 00 F3 0F 10 44 24 28 C7 80 A0 09 00 00 07 00 11 44"},
    {"VR_M_TailTurn", 0x005B5E06, "D9 43 2C D9 98 1C 09 00 00 F3 0F 11 80 20 09 00 00"},
    // camera: heading base (CA_Highlight byte, h+0x190C), Fly turn routine (pitch rate, clamp + store), Fly pitch limits
    {"VR_M_HeadingFn", 0x0052ACC0, "8B C1 80 B8 B4 1A 00 00 00 74 18 F3 0F 10 05 A4 26 6F 00 F3 0F 5C 80 AC 1A 00 00 F3 "
                                   "0F 11 80 0C 19 00 00"},
    {"VR_M_TurnPitch", 0x0052809F, "F3 0F 5C 80 20 09 00 00"},
    {"VR_M_TurnPitchSt", 0x00528104, "0F 2F DA 72 03 0F 28 C1 F3 0F 11 80 B8 08 00 00"},
    {"VR_M_PitchLimit", 0x00527EDE, "F3 0F 11 8A E0 08 00 00"},
    // the centring byte and the cursor fields of the pad update
    {"VR_M_PadCentre", 0x0048AA4A, "80 BE A4 27 00 00 00 74 28"},
    {"VR_M_PadCursor", 0x0048A98F, "8B 48 14 8B 40 18 F3 0F 2A C1 8B 0D EC B5 99 00 0F B7 51 0A"},
    // EXMouse: delta fields, the DirectInput integration path, the integration, the engine's centre values
    {"VR_M_MouseDelta", 0x0065506A, "89 46 30 8B 41 04 89 46 34"},
    {"VR_M_MouseDiPath", 0x0065508F, "38 98 90 00 00 00 57 0F 84 87 00 00 00"},
    {"VR_M_MouseInteg", 0x00655123, "8B 01 01 46 14 8B 41 04 01 46 18"},
    {"VR_M_MouseCentre", 0x0060ADC3, "D1 E8 8B F2 D1 E9 83 C2 1C 89 02 89 4A 04 89 46 14"},
    // Darwin's mouse turn inputs and the invert options (B gain, mouse mode)
    {"VR_M_TurnSens", 0x005B0519, "A1 B0 B6 99 00 F3 0F 2A 48 30 F3 0F 2A 50 34 A1 84 27 91 00 F3 0F 10 80 7C 0D 00 00"},
    {"VR_M_InvertX", 0x0052C797, "80 3D 55 58 91 00 00"},
    {"VR_M_InvertY", 0x0052C7B7, "80 3D 56 58 91 00 00 75 0C"},
    // motor: facing from the targets, velocity from task+0x30 / +0x38
    {"VR_M_MotorFacing", 0x00510148, "D9 43 34 D9 5C 24 18 D9 43 2C"},
    {"VR_M_MotorVel", 0x00510466, "D9 46 38 D9 5C 24 10 D9 46 30"},
    // the HUD reticle reads the pinned cursor fields
    {"VR_M_ReticleCur", 0x005CD0A8, "D9 86 C4 1F 00 00 D9 18 D9 86 C8 1F 00 00"},
    // camera update -> yaw latch 0x52AD00, the turn routine's yaw ease, Darwin's Third turn gain /35.0 x h+0x1934
    {"VR_M_CamLatchCall", 0x005311E0, "3D 03 00 11 44 0F 84 E8 01 00 00 8B CE E8 0E 9B FF FF"},
    {"VR_M_TurnYawEase", 0x00528076, "D9 87 B4 08 00 00 D9 1C 24 E8 DE C3 0E 00 D9 9F B4 08 00 00"},
    {"VR_M_TurnDiv35", 0x005221BF, "F3 0F 10 90 34 19 00 00 0F 5A D2 0F 5A D9 F2 0F 5E 1D 60 B6 70 00"},
    // Darwin's Default mode (vt 0x7180F4): slot 3 writes the pin, slot 5 clears it (the return-to-Darwin rule)
    {"VR_M_DefaultPin", 0x005BEA20, "E8 1B 94 EC FF 84 C0 0F 95 C1 88 8B A4 27 00 00"},
    {"VR_M_DefaultUnpin", 0x005BD390, "A1 CC 05 99 00 85 C0 55 56 57 8B F9 74 07 C6 80 A4 27 00 00 00"},
    {"VR_M_DefaultVt3", 0x00718100, "E0 E9 5B 00"},
    {"VR_M_DefaultVt5", 0x00718108, "90 D3 5B 00"},
};
static const UINT kSigN = (UINT)(sizeof(kVrMoochSigs) / sizeof(kVrMoochSigs[0]));

// ============================================================================================
// MO3. File state (device thread only)
// ============================================================================================
static VrMoochStatus s_ms;             // published to g_vr.mooch
static int s_state = VRMO_OFF;
static bool s_flight;                  // a flight is owned (Mooch controlled with G1 passing since its start)
static bool s_wasActive;               // ACTIVE reached in this flight
static bool s_pinWritten;              // the pin is held by this unit (W6 written or found set while owned)
static DWORD s_flightStamp;            // frame stamp at the flight start
static DWORD s_flightTick;             // GetTickCount at the flight start
static DWORD s_waitLogged;             // wait reasons logged in this flight (bit per reason)
static double s_B;                     // the VR-owned yaw (radians, the game's psi: fwd = (sin, 0, cos))
static double s_lastAdded;             // wrap(psi_t - B) of the last write (look's head-yaw term)
static double s_lastPsiC;              // psi_c of the last write (h+0x8B4 = -psi_c): the base of the WAIT re-sync
static double s_turnAcc;               // psi_t - psiA followed continuously (the turn-ahead clamp, MTurnAhead)
static bool s_turnAccOk;
static double s_pb;                    // MoochSteer=mouse: the integrated climb target (radians)
static bool s_engaged;                 // the pitch steers (engage latch passed)
static bool s_headLostRun;             // the last ACTIVE Present had no usable head (the next head re-arms the latch)
static double s_noHeadS;               // seconds without a usable head
static double s_phiHeld;               // the last head-driven climb target (radians)
static double s_moveHoldS;             // MoochSteerOnlyMoving: hold time left
static double s_phiLatch, s_yawLatch;  // MoochSteerOnlyMoving: the latched climb target and head-yaw term (radians)
static bool s_refOk;                   // the vertical lean reference is set for this flight
static double s_ref;                   // vertical lean reference (world units)
static double s_delta;                 // MoochView=rig: the depression added to the head pitch (radians)
static DWORD s_lastStamp;              // frame stamp of the last consumed mouse delta
static bool s_stampOk;
static LONGLONG s_qpcFreq, s_qpcLast;
static double s_dt;                    // seconds since the last VrMoochFrame (0 .. 0.1)
static bool s_exc;                     // a game access raised an exception in this call
static const char* s_excWhere;
static UINT s_faultEnters;             // g_vr.mode.enters at the fault (a later Enter VR re-arms)
static bool s_faultLogged;
// RELEASING
static char s_relWhy[64];
static DWORD s_relTick;
static WORD s_relW, s_relH;
// the view handed to H1 (set at Present, read by VrMoochView in the render of the same tick)
struct MoochViewIn {
    bool on, rig, look;
    double base, chaseYaw;             // base yaw of the rotation, yaw the chase eye trails along
    double pm[3];                      // Mooch's position
    double dist, raise, parallax, leanMax, ref, yawDz; // radians for the angles
};
static MoochViewIn s_vw;
static bool s_elevOk;                  // MoochView=rig: Mooch's elevation from the eye at the last render
static double s_elev;
// 10 s summary
struct MoochSum { DWORD tick; bool any; double hpMin, hpMax, phiMin, phiMax, tpMin, tpMax, b0, parMax; DWORD clamped, lost; };
static MoochSum s_sum;
static DWORD s_pubTick;
static int s_pubState = -1;

// ============================================================================================
// MO4. Helpers
// ============================================================================================
static bool MFinite(double x) { return x == x && x > -1e30 && x < 1e30; }
static double MWrap(double a) {
    if (!MFinite(a) || a > 1e6 || a < -1e6) return 0.0;
    while (a > kPi) a -= 2.0 * kPi;
    while (a < -kPi) a += 2.0 * kPi;
    return a;
}
static double MClamp(double x, double lo, double hi) { return x < lo ? lo : x > hi ? hi : x; }
static double MSign(double x) { return x < 0.0 ? -1.0 : 1.0; }
static float MDegF(double rad) { return (float)(rad / kDeg); }
static void MCopy(char* dst, size_t cap, const char* src) {
    if (dst && cap) _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : "");
}
static void MExc(const char* where) {
    if (!s_exc) s_excWhere = where;
    s_exc = true;
}

// SEH-guarded game memory access (no game call inside). 1 = done, 0 = not readable, -1 = exception.
static int MRd32(DWORD a, DWORD* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 4)) return 0;
        *v = Rd(a);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int MRd8(DWORD a, BYTE* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 1)) return 0;
        *v = *(const volatile BYTE*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int MRd16(DWORD a, WORD* v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 2)) return 0;
        *v = *(const volatile WORD*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int MWr32(DWORD a, DWORD v) {
    __try {
        if (!a || !ReadableFast((const void*)a, 4)) return 0;
        *(volatile DWORD*)a = v;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReadableFastDrop();
        return -1;
    }
}
static int MWr8(DWORD a, BYTE v) {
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
    const int r = MRd32(a, v);
    if (r < 0) MExc(where);
    return r > 0;
}
static bool Rd8(DWORD a, BYTE* v, const char* where) {
    const int r = MRd8(a, v);
    if (r < 0) MExc(where);
    return r > 0;
}
static bool RdF(DWORD a, float* v, const char* where) {
    DWORD d = 0;
    if (!Rd32(a, &d, where)) return false;
    memcpy(v, &d, 4);
    return MFinite(*v);
}
static bool Wr32(DWORD a, DWORD v, const char* where) {
    const int r = MWr32(a, v);
    if (r < 0) MExc(where);
    return r > 0;
}
static bool Wr8(DWORD a, BYTE v, const char* where) {
    const int r = MWr8(a, v);
    if (r < 0) MExc(where);
    return r > 0;
}
static bool WrF(DWORD a, float f, const char* where) {
    DWORD d;
    memcpy(&d, &f, 4);
    return Wr32(a, d, where);
}

const char* VrMoochStateName(int st) {
    static const char* const k[VRMO_COUNT] = {"off", "wait", "active", "hold", "releasing"};
    return st >= 0 && st < VRMO_COUNT ? k[st] : "?";
}
const char* VrMoochSteerName(UINT v) {
    return v == VRMS_HEAD_PITCH ? "head_pitch" : v == VRMS_LOOK ? "look" : v == VRMS_MOUSE ? "mouse" : v == VRMS_OFF ? "off" : "?";
}
const char* VrMoochViewName(UINT v) { return v == VRMV_CHASE ? "chase" : v == VRMV_RIG ? "rig" : "?"; }
const char* VrMoochShapeName(UINT v) { return v == VRMP_CATCHUP ? "catchup" : v == VRMP_OFFSET ? "offset" : "?"; }
const char* VrMoochChaseYawName(UINT v) { return v == VRMY_VIEW ? "view" : v == VRMY_FLIGHT ? "flight" : "?"; }

// ============================================================================================
// MO5. The pure steering maths (no game access; mirrored by the local simulation script)
// ============================================================================================
// Effective raise r and parallax limit p (degrees) from the dead zone: r/2 + p + 1 <= dz.
static double MEffRaise(double raiseDeg, double dzDeg) { return MClamp(raiseDeg, 0.0, 2.0 * (dzDeg - 1.0) > 0.0 ? 2.0 * (dzDeg - 1.0) : 0.0); }
static double MEffParallax(double parDeg, double dzDeg, double rDeg) {
    const double room = dzDeg - rDeg * 0.5 - 1.0;
    return MClamp(parDeg, 0.0, room > 0.0 ? room : 0.0);
}
// head_pitch: pitch weight from the head yaw (1 within 30 deg, 0 at the limit; a limit of 180 = no fade)
static double MYawWeight(double yawDeg, double limDeg) {
    const double y = fabs(yawDeg);
    if (limDeg >= 180.0 || y <= kFadeFullDeg) return 1.0;
    if (limDeg <= kFadeFullDeg) return 0.0;
    return MClamp((limDeg - y) / (limDeg - kFadeFullDeg), 0.0, 1.0);
}
// The shaped climb (degrees) from the shifted pitch a and the head pitch (degrees): catch-up = 0 inside the dead zone,
// the gaze itself from twice the dead zone, a ramp between; offset = |a| - dz beyond the dead zone.
static double MShape(double aDeg, double headPitchDeg, double dzDeg, bool offset, double gain, double maxDeg, double w) {
    const double x = fabs(aDeg);
    double g0;
    if (offset) g0 = x > dzDeg ? x - dzDeg : 0.0;
    else g0 = MClamp((x - dzDeg) / dzDeg, 0.0, 1.0) * fabs(headPitchDeg);
    double m = gain * g0;
    if (m > maxDeg) m = maxDeg;
    return MSign(aDeg) * m * w;
}
static double MYawDz(double yawRad, double dzRad) {
    const double y = fabs(yawRad);
    return y > dzRad ? MSign(yawRad) * (y - dzRad) : 0.0;
}
// psi_c = psiA + clamp(acc, +-150 deg), acc = psi_t - psiA followed continuously from Present to Present (each step adds
// the wrapped change, whole turns are dropped). A plain wrap(psi_t - psiA) changes sign once a fast flick takes psi_t more
// than 180 deg past Mooch's heading, and the motor would then turn him back the short way; the continuous difference
// keeps him turning in the flick's direction until he catches up. *accOk false = start from the wrapped difference.
static double MTurnAhead(double psiT, double psiA, double* acc, bool* accOk, bool* clamped) {
    const double raw = MWrap(psiT - psiA);
    if (!*accOk || !MFinite(*acc)) {
        *acc = raw;
        *accOk = true;
    } else {
        *acc += MWrap(raw - *acc);
        while (*acc > 2.0 * kPi) *acc -= 2.0 * kPi;
        while (*acc < -2.0 * kPi) *acc += 2.0 * kPi;
    }
    *clamped = *acc > kTurnAheadRad || *acc < -kTurnAheadRad;
    return MWrap(psiA + MClamp(*acc, -kTurnAheadRad, kTurnAheadRad));
}

// ============================================================================================
// MO6. Game reads
// ============================================================================================
struct MoochWorld {
    DWORD m, mooch; bool isMooch;
    int flow;                                  // -1 = unreadable
    DWORD h, camMode;
    bool rigOk; float yaw8B4, pitch8B8, latch190C, turn91C, rate920, lim[2], ease;
    BYTE highlight;
    DWORD handler, ctl, modeObj, modeId;
    DWORD task; bool taskVt, taskOk;
    float tIn[3], tSpeed, tHdgTgt, tHdg, tPitchTgt, tPitch;
    bool pmOk; float pm[3];
    DWORD lock;
    DWORD pad, scheme; BYTE pin; bool padOk;
    bool cursorOk; float raw[2];
};
// who is controlled (every Present)
static void MReadCtl(MoochWorld* w) {
    memset(w, 0, sizeof(*w));
    w->flow = -1;
    Rd32(kCtrlPtr, &w->m, "read controlled");
    Rd32(kMoochPtr, &w->mooch, "read Mooch");
    w->isMooch = w->m && w->m == w->mooch;
}
static void MReadPad(MoochWorld* w) {
    if (!Rd32(kPadPtr, &w->pad, "read pad") || !w->pad) return;
    w->padOk = Rd32(w->pad + kPScheme, &w->scheme, "read pad") && Rd8(w->pad + kPPin, &w->pin, "read pad");
    w->cursorOk = RdF(w->pad + kPRawX, &w->raw[0], "read pad") && RdF(w->pad + kPRawY, &w->raw[1], "read pad");
}
// everything the owned states need (Mooch controlled)
static void MReadFull(MoochWorld* w) {
    DWORD v = 0, fo = 0, cm = 0;
    if (Rd32(kFlowPtr, &fo, "read flow") && fo && Rd32(fo + 8, &v, "read flow")) w->flow = (int)v;
    if (Rd32(kCamMgr, &cm, "read camera") && cm && Rd32(cm + 0x144, &w->h, "read camera") && w->h) {
        DWORD mo = 0;
        if (Rd32(w->h + kHMode, &mo, "read camera") && mo) Rd32(mo + 8, &w->camMode, "read camera");
        w->rigOk = RdF(w->h + kHYaw, &w->yaw8B4, "read rig") && RdF(w->h + kHPitch, &w->pitch8B8, "read rig") &&
                   RdF(w->h + kHLatch, &w->latch190C, "read rig") && RdF(w->h + kHTurn, &w->turn91C, "read rig") &&
                   RdF(w->h + kHRate, &w->rate920, "read rig");
        if (!RdF(w->h + kHLimLo, &w->lim[0], "read rig") || !RdF(w->h + kHLimHi, &w->lim[1], "read rig") ||
            !(w->lim[0] < w->lim[1]) || w->lim[0] < -1.6f || w->lim[1] > 1.6f) {
            w->lim[0] = (float)-kLimDefault;
            w->lim[1] = (float)kLimDefault;
        }
        if (!RdF(w->h + kHEase, &w->ease, "read rig") || w->ease <= 0.0f || w->ease > 4.0f) w->ease = 1.0f;
        Rd8(w->h + kHHighlight, &w->highlight, "read rig");
    }
    if (w->m && Rd32(w->m + kCHandler, &w->handler, "read handler") && w->handler) {
        if (Rd32(w->handler + kHdCtrl, &w->ctl, "read controller") && w->ctl &&
            Rd32(w->ctl + kCtlMode, &w->modeObj, "read controller") && w->modeObj)
            Rd32(w->modeObj + kModeId, &w->modeId, "read controller");
        DWORD arr = 0, idx = 0;
        if (Rd32(w->handler + kHdTasks, &arr, "read task") && arr && Rd32(kTaskSlot, &idx, "read task") && idx < 64 &&
            Rd32(arr + 4 * idx, &w->task, "read task") && w->task) {
            DWORD vt = 0;
            w->taskVt = Rd32(w->task, &vt, "read task") && vt == kTaskVt;
            if (w->taskVt)
                w->taskOk = RdF(w->task + kTIn0, &w->tIn[0], "read task") && RdF(w->task + kTIn1, &w->tIn[1], "read task") &&
                            RdF(w->task + kTIn2, &w->tIn[2], "read task") && RdF(w->task + kTSpeed, &w->tSpeed, "read task") &&
                            RdF(w->task + kTHdgTgt, &w->tHdgTgt, "read task") && RdF(w->task + kTHdg, &w->tHdg, "read task") &&
                            RdF(w->task + kTPitchTgt, &w->tPitchTgt, "read task") && RdF(w->task + kTPitch, &w->tPitch, "read task");
        }
    }
    if (w->m)
        w->pmOk = RdF(w->m + kCPos, &w->pm[0], "read position") && RdF(w->m + kCPos + 4, &w->pm[1], "read position") &&
                  RdF(w->m + kCPos + 8, &w->pm[2], "read position");
    Rd32(kCtlLock, &w->lock, "read lock");
    MReadPad(w);
}

// ============================================================================================
// MO7. Signature gate (G0)
// ============================================================================================
static void MoochEvalGate() {
    s_ms.gateDone = true;
    s_ms.sigs = kSigN;
    s_ms.gateOk = false;
    if (!IsKnownBuild()) {
        MCopy(s_ms.gateWhy, sizeof(s_ms.gateWhy), "build not recognised");
        VrLog("vr-mooch: gate refused: build not recognised");
        return;
    }
    for (UINT i = 0; i < kSigN; i++) {
        if (BytesAt(kVrMoochSigs[i].addr, kVrMoochSigs[i].bytes)) continue;
        _snprintf_s(s_ms.gateWhy, sizeof(s_ms.gateWhy), _TRUNCATE, "signature %s mismatch", kVrMoochSigs[i].name);
        VrLog("vr-mooch: gate refused: signature %s mismatch", kVrMoochSigs[i].name);
        return;
    }
    s_ms.gateOk = true;
    s_ms.gateWhy[0] = 0;
    VrLog("vr-mooch: gate ok (%u signatures)", kSigN);
}

// ============================================================================================
// MO8. Pin, release, return to Darwin
// ============================================================================================
// W6: the pin while the pad scheme is KB/M (pad+0x278C != 0)
static void MoochPin(const MoochWorld& w) {
    if (!w.padOk || !w.scheme) return;
    if (w.pin != 1) Wr8(w.pad + kPPin, 1, "write pin");
    s_pinWritten = true;
}
// Rig levelled: h+0x8B8 = 0 (within the limits) and task+0x34 = 0, when the camera is in Fly mode
static void MoochLevelRig(const MoochWorld& w) {
    if (w.camMode != kCamFly || !w.h) return;
    const float z = (float)MClamp(0.0, w.lim[0], w.lim[1]);
    WrF(w.h + kHPitch, z, "level rig");
    if (w.taskVt) WrF(w.task + kTPitchTgt, 0.0f, "level rig");
}
// The engine's centre values (0x60ADC3): +0x14 / +0x1C = W / 2, +0x18 / +0x20 = H / 2. true = written.
static bool MoochCentreCursor(WORD xw, WORD xh, const char* where) {
    DWORD ms = 0;
    if (!xw || !xh || !Rd32(kMousePtr, &ms, where) || !ms) return false;
    const DWORD cx = (DWORD)(xw / 2), cy = (DWORD)(xh / 2);
    return Wr32(ms + kMCurX, cx, where) && Wr32(ms + kMInitX, cx, where) && Wr32(ms + kMCurY, cy, where) &&
           Wr32(ms + kMInitY, cy, where);
}
static bool MoochXdSize(WORD* xw, WORD* xh) {
    DWORD xd = 0;
    *xw = *xh = 0;
    if (MRd32(kXdPtr, &xd) <= 0 || !xd) return false;
    return MRd16(xd + 0x0A, xw) > 0 && MRd16(xd + 0x0C, xh) > 0;
}
static void MoochFlightEnded(const char* why) {
    if (!s_flight) return;
    s_flight = false;
    VrLog("vr-mooch: flight ended (%s) after %.1f s, %lu writes", why, (GetTickCount() - s_flightTick) / 1000.0,
          (unsigned long)s_ms.writes);
}
// Mooch is not controlled after an owned flight: a pin this unit holds goes back to 0 unless Darwin's Default
// mode owns it (its update 0x5BEA2A writes it; a 0 here would leave one tick unpinned, the pad update runs first)
static void MoochDarwinRule() {
    if (!s_pinWritten) return;
    s_pinWritten = false;
    MoochWorld w;
    memset(&w, 0, sizeof(w));
    MReadPad(&w);
    if (!w.padOk || w.pin != 1) return;
    DWORD m = 0, hd = 0, ctl = 0, mo = 0, vt = 0;
    const bool def = Rd32(kCtrlPtr, &m, "Darwin rule") && m && Rd32(m + kCHandler, &hd, "Darwin rule") && hd &&
                     Rd32(hd + kHdCtrl, &ctl, "Darwin rule") && ctl && Rd32(ctl + kCtlMode, &mo, "Darwin rule") && mo &&
                     Rd32(mo, &vt, "Darwin rule") && vt == kDefModeVt;
    if (!def) Wr8(w.pad + kPPin, 0, "Darwin rule");
    VrLog("vr-mooch: return to Darwin: pad centring %s", def ? "left to Default" : "cleared");
}
static void MoochEnterReleasing(const MoochWorld& w, const char* why) {
    MoochLevelRig(w);
    MoochFlightEnded(why);
    s_state = VRMO_RELEASING;
    MCopy(s_relWhy, sizeof(s_relWhy), why);
    MCopy(s_ms.why, sizeof(s_ms.why), why);
    s_relTick = GetTickCount();
    s_relW = s_relH = 0;
    s_ms.relStable = 0;
    s_ms.relCentred[0] = s_ms.relCentred[1] = 0;
    s_ms.releases++;
    s_vw.on = false;
    VrLog("vr-mooch: releasing: rig levelled, waiting for the game size");
}
// RELEASING, each Present: the pin held until the size settles, then the cursor centred and the pin dropped
static void MoochReleaseStep(const MoochWorld& w) {
    if (s_pinWritten && w.padOk && w.pin != 1) Wr8(w.pad + kPPin, 1, "release pin");
    const int vm = g_vr.mode.state;
    WORD xw = 0, xh = 0;
    const bool xdOk = MoochXdSize(&xw, &xh);
    const bool modeCalm = vm == VRMODE_OFF || vm == VRMODE_RUNNING || vm == VRMODE_PAUSED;
    const bool calm = modeCalm && g_vr.size.state == VRSW_IDLE;
    // the timeout counts only in a calm mode: a session retry, bring-up or exit keeps the pin until the size it ends
    // with is known (the cursor centred at the eye size would leave the desktop stick off centre)
    if (!modeCalm) s_relTick = GetTickCount();
    if (calm && xdOk && xw == s_relW && xh == s_relH) s_ms.relStable++;
    else s_ms.relStable = 0;
    s_relW = xw;
    s_relH = xh;
    s_ms.relXd[0] = xw;
    s_ms.relXd[1] = xh;
    s_ms.relMs = GetTickCount() - s_relTick;
    const bool settled = s_ms.relStable >= kSettlePresents;
    if (!settled && s_ms.relMs < kSettleMs) return;
    bool centred = false;
    if (s_pinWritten) {
        centred = xdOk && MoochCentreCursor(xw, xh, "release centre");
        MoochWorld p;
        memset(&p, 0, sizeof(p));
        MReadPad(&p);
        if (p.padOk && p.pin) Wr8(p.pad + kPPin, 0, "release pin");
    }
    s_pinWritten = false;
    s_ms.relCentred[0] = centred ? xw / 2 : 0;
    s_ms.relCentred[1] = centred ? xh / 2 : 0;
    if (centred)
        VrLog("vr-mooch: released: cursor centred at %u,%u of %ux%u, pad centring off (%s)", (UINT)(xw / 2), (UINT)(xh / 2),
              (UINT)xw, (UINT)xh, settled ? "settled" : "timeout");
    else VrLog("vr-mooch: released: cursor not centred (no game size or no pin held), pad centring off (%s)",
               settled ? "settled" : "timeout");
    s_state = VRMO_OFF;
}
// Fault and detach: rig levelled while owned, cursor centred and the pin dropped while held. Memory writes only.
static void MoochRestoreAll() {
    const bool owned = s_flight || s_state == VRMO_RELEASING;
    if (!owned && !s_pinWritten) return;
    MoochWorld w;
    MReadCtl(&w);
    if (s_flight && w.isMooch) {
        MReadFull(&w);
        MoochLevelRig(w);
    } else MReadPad(&w);
    if (s_pinWritten) {
        WORD xw = 0, xh = 0;
        if (MoochXdSize(&xw, &xh)) MoochCentreCursor(xw, xh, "restore");
        if (w.padOk && w.pin == 1) Wr8(w.pad + kPPin, 0, "restore");
    }
    s_pinWritten = false;
    s_flight = false;
    s_state = VRMO_OFF;
    s_vw.on = false;
}

// ============================================================================================
// MO9. Status
// ============================================================================================
static void MoochPublish(bool force) {
    const DWORD now = GetTickCount();
    if (!force && s_state == s_pubState && now - s_pubTick < 100) return;
    s_pubTick = now;
    s_pubState = s_state;
    s_ms.state = s_state;
    s_ms.relPending = s_state == VRMO_RELEASING;
    VrLock();
    g_vr.mooch = s_ms;
    VrUnlock();
}
static void MoochStatusWorld(const MoochWorld& w) {
    VrMoochStatus& s = s_ms;
    s.isMooch = w.isMooch;
    s.flyModeId = w.modeId;
    s.camModeId = w.camMode;
    s.scheme = w.scheme;
    s.task = w.task;
    s.taskVtOk = w.taskVt;
    if (w.taskOk) {
        s.taskHdgTgtDeg = MDegF(w.tHdgTgt);
        s.taskHdgDeg = MDegF(w.tHdg);
        s.taskPitchTgtDeg = MDegF(-w.tPitchTgt);
        s.taskPitchDeg = MDegF(-w.tPitch);
        s.taskSpeedTgt = w.tSpeed;
    }
    s.rigOk = w.rigOk;
    if (w.rigOk) {
        s.rigYawDeg = MDegF(MWrap(-w.yaw8B4));
        s.rigPitchDeg = MDegF(w.pitch8B8);
        s.rigLatchYawDeg = MDegF(MWrap(-w.latch190C));
        s.rigTurn91C = w.turn91C;
        s.rigRate920 = w.rate920;
        s.rigLimDeg[0] = MDegF(w.lim[0]);
        s.rigLimDeg[1] = MDegF(w.lim[1]);
    }
    s.cursorOk = w.padOk && w.cursorOk;
    s.cursorPinned = w.pin;
    s.cursorRaw[0] = w.raw[0];
    s.cursorRaw[1] = w.raw[1];
}
static void MoochSumLine() {
    if (g_vr.cfg.log < 1) return;
    const DWORD now = GetTickCount();
    if (!s_sum.tick) {
        memset(&s_sum, 0, sizeof(s_sum));
        s_sum.tick = now;
        s_sum.b0 = s_B;
        s_sum.clamped = s_ms.turnClamped;
        s_sum.lost = s_ms.headLost;
        return;
    }
    if (now - s_sum.tick < 10000) return;
    if (s_sum.any)
        VrLog("vr-mooch: 10 s: head pitch %.1f..%.1f, phi %.1f..%.1f, task pitch %.1f..%.1f, B delta %.1f, parallax max %.2f, "
              "turn clamped %lu, head lost %lu",
              s_sum.hpMin, s_sum.hpMax, s_sum.phiMin, s_sum.phiMax, s_sum.tpMin, s_sum.tpMax, MWrap(s_B - s_sum.b0) / kDeg,
              s_sum.parMax, (unsigned long)(s_ms.turnClamped - s_sum.clamped), (unsigned long)(s_ms.headLost - s_sum.lost));
    s_sum.tick = 0; // the next ACTIVE Present opens the next window
}
static void MoochSumAdd(double hpDeg, bool head, double phiDeg, double tpDeg) {
    MoochSum& m = s_sum;
    if (!m.tick) return;
    if (!m.any) {
        m.any = true;
        m.hpMin = m.hpMax = hpDeg;
        m.phiMin = m.phiMax = phiDeg;
        m.tpMin = m.tpMax = tpDeg;
    }
    if (head) {
        if (hpDeg < m.hpMin) m.hpMin = hpDeg;
        if (hpDeg > m.hpMax) m.hpMax = hpDeg;
    }
    if (phiDeg < m.phiMin) m.phiMin = phiDeg;
    if (phiDeg > m.phiMax) m.phiMax = phiDeg;
    if (tpDeg < m.tpMin) m.tpMin = tpDeg;
    if (tpDeg > m.tpMax) m.tpMax = tpDeg;
    if (s_ms.chaseParallaxDeg > m.parMax) m.parMax = s_ms.chaseParallaxDeg;
}

// ============================================================================================
// MO10. The owned states
// ============================================================================================
static void MoochStartFlight(const MoochWorld& w) {
    s_flight = true;
    s_wasActive = false;
    s_waitLogged = 0;
    s_lastAdded = 0.0;
    s_lastPsiC = 0.0;
    s_turnAccOk = false;
    s_pb = 0.0;
    s_phiHeld = 0.0;
    s_noHeadS = 0.0;
    s_moveHoldS = 0.0;
    s_phiLatch = s_yawLatch = 0.0;
    s_refOk = false;
    s_delta = 0.0;
    s_elevOk = false;
    s_flightTick = GetTickCount();
    DWORD st = 0;
    s_flightStamp = Rd32(kStamp, &st, "read stamp") ? st : 0;
    s_ms.flights++;
    s_ms.cursorAtLaunch[0] = w.cursorOk ? w.raw[0] : -1.0f;
    s_ms.cursorAtLaunch[1] = w.cursorOk ? w.raw[1] : -1.0f;
}
// Entry into ACTIVE (from WAIT, HOLD or the flight start)
static void MoochEnterActive(const MoochWorld& w, int prev) {
    const VrConfig& c = g_vr.cfg;
    const double rigYaw = w.rigOk ? MWrap(-(double)w.yaw8B4) : s_B;
    const bool first = !s_wasActive;
    if (first) {
        // B = the base yaw of H1's last pose write when it belongs to this flight or to the frame just before its start
        // (H1 renders after Present: at the first owned Present its last write carries the previous stamp)
        float by = 0.0f;
        DWORD bs = 0;
        if (VrRenderLastBaseYaw(&by, &bs) && (LONG)(bs - s_flightStamp) >= -1 && MFinite(by)) s_B = MWrap(by);
        else s_B = rigYaw;
        s_wasActive = true;
        const double dz = c.moochPitchDzDeg, r = MEffRaise(c.moochRaiseDeg, dz);
        VrLog("vr-mooch: flight: steering active (%s, view %s/%s, shape %s, B %.1f, stick at launch x %.3f y %.3f, D %.3f, "
              "raise %.1f, parallax %.1f)",
              VrMoochSteerName(c.moochSteer), VrMoochViewName(c.moochView), VrMoochChaseYawName(c.moochChaseYaw),
              c.moochView == VRMV_RIG ? "offset" : VrMoochShapeName(c.moochShape), s_B / kDeg, s_ms.cursorAtLaunch[0],
              s_ms.cursorAtLaunch[1], c.moochChaseDist, r, MEffParallax(c.moochParallaxDeg, dz, r));
    } else if (prev == VRMO_WAIT && w.rigOk) {
        // the engine's yaw changes during WAIT are adopted: B moves by what h+0x8B4 moved since the last write (-psi_c)
        s_B = MWrap(s_B + MWrap(rigYaw - s_lastPsiC));
    }
    // the followed turn-ahead difference: kept across a Pause (HOLD moves neither B nor Mooch) and across a WAIT that
    // interrupts a flick while the clamp holds it (the next step follows it continuously); otherwise taken fresh
    const bool flick = s_turnAccOk && (s_turnAcc > kTurnAheadRad || s_turnAcc < -kTurnAheadRad);
    if (first || !(prev == VRMO_HOLD || (prev == VRMO_WAIT && flick))) s_turnAccOk = false;
    s_engaged = !c.moochEngage || c.moochSteer == VRMS_MOUSE;
    s_headLostRun = false;
    s_sum.tick = 0;
}
// ACTIVE, each Present: B, the targets, the writes W1..W5 (W6 by the caller)
static void MoochActive(const MoochWorld& w) {
    const VrConfig& c = g_vr.cfg;
    VrMoochStatus& s = s_ms;
    // this tick's mouse delta, once per tick
    DWORD stamp = 0;
    bool tick = false;
    if (Rd32(kStamp, &stamp, "read stamp")) {
        tick = !s_stampOk || stamp != s_lastStamp;
        s_lastStamp = stamp;
        s_stampOk = true;
    }
    int dx = 0, dy = 0;
    DWORD ms = 0, ux = 0, uy = 0;
    if (tick) {
        s.activeTicks++;
        if (Rd32(kMousePtr, &ms, "read mouse") && ms && Rd32(ms + kMDx, &ux, "read mouse") && Rd32(ms + kMDy, &uy, "read mouse")) {
            dx = (int)ux;
            dy = (int)uy;
            s.mouseTicks++;
        }
    }
    s.mouseDx = dx;
    s.mouseDy = dy;
    float sens = 0.0f, turnK = 0.0f, pitchK = 0.0f;
    DWORD wnd = 0;
    BYTE invX = 0, invY = 0;
    const bool sensOk = Rd32(kWndPtr, &wnd, "read gains") && wnd && RdF(wnd + kWSens, &sens, "read gains") && sens > 0.0f;
    const bool turnOk = RdF(kTurnGainG, &turnK, "read gains") && Rd8(kInvX, &invX, "read gains");
    const bool pitchOk = RdF(kPitchGainG, &pitchK, "read gains") && Rd8(kInvY, &invY, "read gains");
    const double ease = w.ease;
    // B: Darwin's per-tick mouse turn (in = clamp(dx x s, +-100 s) x 0.01; x [0x915778] / 35 x h+0x1934)
    if (dx && sensOk && turnOk) {
        double in = MClamp((double)dx * sens, -100.0 * sens, 100.0 * sens) * 0.01;
        if (invX) in = -in;
        s_B = MWrap(s_B + in * turnK / 35.0 * ease * c.moochTurnGain);
    }
    // head (G9: an XR frame with usable early views)
    float hyF = 0.0f, hpF = 0.0f, pRel[3] = {0.0f, 0.0f, 0.0f};
    const bool head = VrLoopInFrame() && VrRenderHeadEarly(&hyF, &hpF, pRel);
    const double hy = hyF, hp = hpF;
    const double S = MClamp(c.worldScale, kVrWorldScaleMin, kVrWorldScaleMax);
    if (head) { // vertical lean reference: latched at the first head of the flight, then settling (dt / (T + dt) per step)
        const double y = S * pRel[1];
        if (!s_refOk) {
            s_ref = y;
            s_refOk = true;
        } else if (c.moochSettleSec > 0.0f) s_ref += (y - s_ref) * (s_dt / ((double)c.moochSettleSec + s_dt));
    }
    // the climb target
    const bool rig = c.moochView == VRMV_RIG;
    const double dz = MClamp(c.moochPitchDzDeg, kVrMoochPitchDzMin, kVrMoochPitchDzMax);
    const double rEff = MEffRaise(c.moochRaiseDeg, dz);
    const double maxClimb = MClamp(c.moochMaxClimbDeg, kVrMoochMaxClimbMin, kVrMoochMaxClimbMax);
    const bool look = c.moochSteer == VRMS_LOOK;
    double phiT = 0.0, yawTerm = 0.0, wgt = 1.0;
    if (rig && s_elevOk && w.taskOk) { // MoochView=rig: depression eased toward phiA - elevM at 3/s
        const double tgt = -(double)w.tPitch - s_elev;
        s_delta += (tgt - s_delta) * MClamp(kRigEasePerS * s_dt, 0.0, 1.0);
    } else if (!rig) s_delta = 0.0;
    if (c.moochSteer == VRMS_MOUSE) { // mouse Y with Darwin's pitch gain and invert rule
        if (dy && sensOk && pitchOk) {
            double yIn = MClamp((double)dy * sens, -100.0 * sens, 100.0 * sens) * 0.01;
            if (invY == 0) yIn = -yIn;
            s_pb += yIn * pitchK / 80.0 * ease;
        }
        s_pb = MClamp(s_pb, -maxClimb * kDeg, maxClimb * kDeg);
        phiT = s_pb;
        s_engaged = true;
    } else if (head) {
        if (s_headLostRun) { // the next usable head re-arms the engage latch
            s_headLostRun = false;
            if (c.moochEngage) s_engaged = false;
        }
        const double hpDeg = hp / kDeg, hyDeg = hy / kDeg;
        const double aDeg = rig ? hpDeg + s_delta / kDeg : hpDeg + rEff * 0.5;
        if (!s_engaged && fabs(aDeg) <= dz) {
            s_engaged = true;
            VrLog("vr-mooch: pitch engaged (head %.1f)", hpDeg);
        }
        if (c.moochSteer == VRMS_HEAD_PITCH) wgt = MYawWeight(hyDeg, c.moochYawLimitDeg);
        const double gain = rig ? MClamp(c.moochPitchGain, kVrMoochPitchGainMin, 1.0)
                                : MClamp(c.moochPitchGain, kVrMoochPitchGainMin, kVrMoochPitchGainMax);
        const double shaped = MShape(aDeg, hpDeg, dz, rig || c.moochShape == VRMP_OFFSET, gain, maxClimb, wgt);
        phiT = s_engaged ? shaped * kDeg : 0.0;
        if (look) yawTerm = MYawDz(hy, MClamp(c.moochYawDzDeg, kVrMoochYawDzMin, kVrMoochYawDzMax) * kDeg);
        if (c.moochOnlyMoving) { // the head terms follow only while a move input is held (and 0.3 s after)
            const bool moving = w.taskOk && (w.tSpeed != 0.0f || w.tIn[0] != 0.0f || w.tIn[1] != 0.0f || w.tIn[2] != 0.0f);
            if (moving) s_moveHoldS = kMoveHoldS;
            else s_moveHoldS -= s_dt;
            if (moving || s_moveHoldS > 0.0) {
                s_phiLatch = phiT;
                s_yawLatch = yawTerm;
            } else {
                phiT = s_phiLatch;
                yawTerm = s_yawLatch;
            }
        }
        s_phiHeld = phiT;
        s_noHeadS = 0.0;
    } else { // no usable head: hold 0.5 s, then ease to level at 30 deg/s
        s.headLost++;
        s_headLostRun = true;
        s_noHeadS += s_dt;
        if (s_noHeadS > kNoHeadHoldS) {
            const double step = kNoHeadEaseRadS * s_dt;
            s_phiHeld = fabs(s_phiHeld) <= step ? 0.0 : s_phiHeld - MSign(s_phiHeld) * step;
        }
        phiT = s_phiHeld;
    }
    phiT = MClamp(phiT, w.lim[0], w.lim[1]);
    // the heading target and the turn-ahead clamp
    const double psiT = MWrap(s_B + yawTerm);
    s_lastAdded = MWrap(psiT - s_B);
    bool clamped = false;
    if (!w.taskOk) s_turnAccOk = false;
    const double psiC = w.taskOk ? MTurnAhead(psiT, w.tHdg, &s_turnAcc, &s_turnAccOk, &clamped) : psiT;
    s_lastPsiC = psiC;
    if (clamped) s.turnClamped++;
    // W1..W5
    const float yawW = (float)MWrap(-psiC);
    WrF(w.h + kHYaw, yawW, "write rig");
    WrF(w.h + kHLatch, yawW, "write rig");
    Wr8(w.h + kHHold, 0, "write rig");
    WrF(w.h + kHPitch, (float)phiT, "write rig");
    if (w.taskVt) {
        WrF(w.task + kTHdgTgt, (float)psiC, "write task");
        WrF(w.task + kTPitchTgt, (float)-phiT, "write task");
    } else s.taskSkips++;
    s.writes++;
    // status
    s.engaged = s_engaged;
    s.headOk = head;
    s.headYawDeg = head ? MDegF(hy) : 0.0f;
    s.headPitchDeg = head ? MDegF(hp) : 0.0f;
    s.yawWeight = (float)wgt;
    s.psiDeg = MDegF(psiT);
    s.psiCDeg = MDegF(psiC);
    s.phiDeg = MDegF(phiT);
    s.pbDeg = MDegF(s_pb);
    s.lastAddedDeg = MDegF(s_lastAdded);
    s.depressionDeg = MDegF(s_delta);
    MoochSumAdd(hp / kDeg, head, phiT / kDeg, w.taskOk ? -(double)w.tPitch / kDeg : 0.0);
    MoochSumLine();
}
// The view for H1 of this tick (ACTIVE / HOLD: B; WAIT in Fly after ACTIVE: B moved by the engine's yaw change since the
// last write)
static void MoochViewPrep(const MoochWorld& w) {
    const VrConfig& c = g_vr.cfg;
    MoochViewIn v;
    memset(&v, 0, sizeof(v));
    double base = 0.0;
    bool on = false;
    if (s_state == VRMO_ACTIVE || s_state == VRMO_HOLD) {
        base = s_B;
        on = true;
    } else if (s_state == VRMO_WAIT && s_wasActive && w.camMode == kCamFly && w.rigOk) {
        base = MWrap(s_B + MWrap(MWrap(-(double)w.yaw8B4) - s_lastPsiC)); // B plus the engine's change since the last write
        on = true;
    }
    if (!on || !w.pmOk) {
        s_vw.on = false;
        return;
    }
    const double dz = MClamp(c.moochPitchDzDeg, kVrMoochPitchDzMin, kVrMoochPitchDzMax);
    const double r = MEffRaise(c.moochRaiseDeg, dz), p = MEffParallax(c.moochParallaxDeg, dz, r);
    v.on = true;
    v.rig = c.moochView == VRMV_RIG;
    v.look = c.moochSteer == VRMS_LOOK;
    v.base = base;
    v.chaseYaw = (c.moochChaseYaw == VRMY_FLIGHT && w.taskOk) ? MWrap(w.tHdg) : base;
    for (int i = 0; i < 3; i++) v.pm[i] = w.pm[i];
    v.dist = MClamp(c.moochChaseDist, kVrMoochChaseDistMin, kVrMoochChaseDistMax);
    v.raise = r * kDeg;
    v.parallax = p * kDeg;
    v.leanMax = MClamp(c.moochLeanMax, kVrMoochLeanMaxMin, kVrMoochLeanMaxMax);
    v.ref = s_refOk ? s_ref : 0.0;
    v.yawDz = MClamp(c.moochYawDzDeg, kVrMoochYawDzMin, kVrMoochYawDzMax) * kDeg;
    s_vw = v;
    s_ms.chaseD = (float)v.dist;
    s_ms.chaseRaiseDeg = (float)r;
    s_ms.chaseParallaxMaxDeg = (float)p;
    s_ms.chaseLeanRefY = (float)v.ref;
    s_ms.bodyYawDeg = MDegF(s_B);
}

// ============================================================================================
// MO11. Entry points
// ============================================================================================
static void MoochClock() {
    LARGE_INTEGER q;
    if (!s_qpcFreq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        s_qpcFreq = f.QuadPart > 0 ? f.QuadPart : 1;
    }
    QueryPerformanceCounter(&q);
    s_dt = s_qpcLast ? MClamp((double)(q.QuadPart - s_qpcLast) / (double)s_qpcFreq, 0.0, 0.1) : 0.0;
    s_qpcLast = q.QuadPart;
}
static void MoochFault() {
    const char* where = s_excWhere ? s_excWhere : "?";
    s_exc = false;
    MoochRestoreAll();
    s_exc = false; // the restore is best effort: a second exception changes nothing here
    s_ms.faulted = true;
    MCopy(s_ms.faultWhere, sizeof(s_ms.faultWhere), where);
    s_faultEnters = g_vr.mode.enters;
    s_state = VRMO_OFF;
    if (!s_faultLogged) {
        s_faultLogged = true;
        VrLog("vr-mooch: exception at %s: steering off until the next Enter VR", where);
    }
    MoochPublish(true);
}
static void MoochWaitNote(const char* why, DWORD bit) {
    MCopy(s_ms.why, sizeof(s_ms.why), why);
    if (s_waitLogged & bit) return;
    s_waitLogged |= bit;
    VrLog("vr-mooch: waiting: %s", why);
}

void VrMoochFrame() {
    if (!g_vr.cfg.enabled) return;
    MoochClock();
    s_exc = false;
    if (!s_ms.gateDone) MoochEvalGate();
    if (s_ms.faulted) {
        if (g_vr.mode.enters == s_faultEnters) { MoochPublish(false); return; }
        s_ms.faulted = false; // a later Enter VR re-arms the steering
        s_ms.faultWhere[0] = 0;
        s_faultLogged = false;
    }
    if (!s_ms.gateOk) {
        s_state = VRMO_OFF;
        MCopy(s_ms.why, sizeof(s_ms.why), "signature gate refused");
        MoochPublish(false);
        return;
    }
    const VrConfig& c = g_vr.cfg;
    s_ms.steer = c.moochSteer;
    s_ms.view = c.moochView;
    s_ms.shape = c.moochView == VRMV_RIG ? (UINT)VRMP_OFFSET : c.moochShape;
    s_ms.chaseYaw = c.moochChaseYaw;
    MoochWorld w;
    MReadCtl(&w);
    const int vm = g_vr.mode.state;
    const bool g1 = c.moochSteer != VRMS_OFF && (vm == VRMODE_RUNNING || vm == VRMODE_PAUSED);
    if (s_exc) { MoochFault(); return; }
    // RELEASING: Mooch back to Darwin -> the Darwin rule; G1 passing again -> owned again (a new flight, no centring)
    if (s_state == VRMO_RELEASING) {
        if (!w.isMooch) {
            MoochDarwinRule();
            s_state = VRMO_OFF;
        } else if (!g1) {
            MReadPad(&w);
            MoochReleaseStep(w);
        }
        if (s_exc) { MoochFault(); return; }
        if (s_state == VRMO_RELEASING && !g1) {
            s_ms.isMooch = w.isMooch;
            MoochPublish(false);
            return;
        }
        if (s_state == VRMO_RELEASING) s_state = VRMO_WAIT;
    }
    if (!g1 || !w.isMooch) {
        if (s_flight) {
            if (w.isMooch) { // G1 failed mid-flight: RELEASING
                MReadFull(&w);
                const char* why = c.moochSteer == VRMS_OFF ? "steer off" : vm == VRMODE_RETRY ? "session lost" : "VR ended";
                MoochEnterReleasing(w, why);
            } else {
                MoochFlightEnded("returned to Darwin");
                MoochDarwinRule();
            }
        }
        if (s_state != VRMO_RELEASING) {
            s_state = VRMO_OFF;
            s_vw.on = false;
            MCopy(s_ms.why, sizeof(s_ms.why), c.moochSteer == VRMS_OFF ? "MoochSteer=off"
                                              : !(vm == VRMODE_RUNNING || vm == VRMODE_PAUSED) ? "VR is not running"
                                                                                              : "Mooch is not controlled");
        }
        s_ms.isMooch = w.isMooch;
        if (s_exc) { MoochFault(); return; }
        MoochPublish(false);
        return;
    }
    // owned (G0, G1, G3 pass)
    MReadFull(&w);
    if (!s_flight) MoochStartFlight(w);
    if (s_exc) { MoochFault(); return; }
    MoochPin(w);
    const int prev = s_state;
    int next = VRMO_WAIT;
    const char* why = NULL;
    DWORD bit = 0;
    if (w.flow == 3) {
        if (!w.h || w.camMode != kCamFly) { why = "camera not in Fly mode"; bit = 1; }
        else if (!w.modeObj || (w.modeId != kFlyActive && w.modeId != kFlyScan)) { why = "Mooch not in Fly_Active / Fly_Scanning"; bit = 2; }
        else if (w.highlight) { why = "CA_Highlight"; bit = 4; }
        else if (w.lock) { why = "control lock"; bit = 8; }
        else if (!w.padOk || !w.scheme) { why = "pad scheme (KB/M only)"; bit = 16; }
        else if (!w.rigOk) { why = "camera rig not readable"; bit = 32; }
        else next = VRMO_ACTIVE;
    } else if (w.flow == 4 && s_wasActive && (prev == VRMO_ACTIVE || prev == VRMO_HOLD)) next = VRMO_HOLD;
    else if (w.flow == 4 && s_wasActive) { why = "Pause while waiting (B re-synced at the next steering tick)"; bit = 256; }
    else if (w.flow == 4) { why = "Pause before the first steering tick"; bit = 64; }
    else { why = "game flow not 3"; bit = 128; }
    if (next == VRMO_WAIT) {
        if (prev != VRMO_WAIT) s_ms.waits++;
        MoochWaitNote(why, bit);
    } else s_ms.why[0] = 0;
    if (next == VRMO_ACTIVE && prev != VRMO_ACTIVE) MoochEnterActive(w, prev);
    s_state = next;
    if (next == VRMO_ACTIVE) MoochActive(w);
    if (s_exc) { MoochFault(); return; }
    MoochViewPrep(w);
    MoochStatusWorld(w);
    MoochPublish(false);
}

bool VrMoochView(const float e0[3], const float leanScaled[3], VrMoochViewOut* out) {
    if (!out || !e0 || !leanScaled || !s_vw.on) return false;
    const MoochViewIn& v = s_vw;
    double eye[3], lean[3];
    if (v.rig) { // the game camera's eye, the head lean as H1's (length at most min(LeanMax, 0.4 |e0 - Pm|))
        const double ex = e0[0] - v.pm[0], ey = e0[1] - v.pm[1], ez = e0[2] - v.pm[2];
        const double lim = MClamp(0.4 * sqrt(ex * ex + ey * ey + ez * ez), 0.0, v.leanMax);
        const double c = cos(v.base), s = sin(v.base);
        lean[0] = leanScaled[0] * c + leanScaled[2] * s;
        lean[1] = leanScaled[1];
        lean[2] = -leanScaled[0] * s + leanScaled[2] * c;
        const double l = sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
        if (l > lim && l > 0.0)
            for (int i = 0; i < 3; i++) lean[i] *= lim / l;
        for (int i = 0; i < 3; i++) eye[i] = e0[i] + lean[i];
        const double hx = v.pm[0] - eye[0], hz = v.pm[2] - eye[2];
        s_elev = atan2(v.pm[1] - eye[1], sqrt(hx * hx + hz * hz)); // Mooch's elevation from the eye
        s_elevOk = MFinite(s_elev);
        s_ms.chaseParallaxDeg = 0.0f;
    } else { // the level chase eye: Pm + (0, D tan r, 0) - D (sin Y, 0, cos Y), plus the clamped lean
        const double D = v.dist;
        const double base[3] = {v.pm[0] - D * sin(v.chaseYaw), v.pm[1] + D * tan(v.raise), v.pm[2] - D * cos(v.chaseYaw)};
        const double c = cos(v.base), s = sin(v.base);
        const double ly = leanScaled[1] - v.ref;
        lean[0] = leanScaled[0] * c + leanScaled[2] * s;
        lean[1] = ly;
        lean[2] = -leanScaled[0] * s + leanScaled[2] * c;
        const double yLim = D * tan(v.parallax); // vertical parallax of Mooch at most p
        lean[1] = MClamp(lean[1], -yLim, yLim);
        if (v.look) { // the lateral part (perpendicular to the chase yaw) within the yaw dead zone's half
            const double ax = cos(v.chaseYaw), az = -sin(v.chaseYaw);
            const double lat = lean[0] * ax + lean[2] * az;
            const double latLim = D * tan(v.parallax < v.yawDz * 0.5 ? v.parallax : v.yawDz * 0.5);
            const double latC = MClamp(lat, -latLim, latLim);
            lean[0] += (latC - lat) * ax;
            lean[2] += (latC - lat) * az;
        }
        const double lim = v.leanMax < 0.4 * D ? v.leanMax : 0.4 * D; // a lean never reaches Mooch
        const double l = sqrt(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
        if (l > lim && l > 0.0)
            for (int i = 0; i < 3; i++) lean[i] *= lim / l;
        // the elevation band: Mooch's depression from the eye within r +- p at the eye's horizontal distance dh (a lean
        // toward Mooch shortens dh to 0.6 D at most, which the vertical clamp above alone would let magnify the depression)
        const double hx = v.pm[0] - (base[0] + lean[0]), hz = v.pm[2] - (base[2] + lean[2]);
        const double dh = sqrt(hx * hx + hz * hz), up0 = D * tan(v.raise);
        lean[1] = MClamp(lean[1], dh * tan(v.raise - v.parallax) - up0, dh * tan(v.raise + v.parallax) - up0);
        for (int i = 0; i < 3; i++) eye[i] = base[i] + lean[i];
        s_ms.chaseParallaxDeg = (float)(fabs(atan2(up0 + lean[1], dh) - v.raise) / kDeg);
    }
    for (int i = 0; i < 3; i++) {
        if (!MFinite(eye[i])) return false;
        out->eye[i] = (float)eye[i];
        s_ms.chaseLean[i] = (float)lean[i];
        s_ms.chaseEye[i] = (float)eye[i];
    }
    out->baseYaw = (float)v.base;
    return true;
}

void VrMoochRelease(const char* why) {
    if (!g_vr.cfg.enabled || !s_flight || s_state == VRMO_RELEASING || s_ms.faulted) return;
    s_exc = false;
    MoochWorld w;
    MReadCtl(&w);
    if (w.isMooch) {
        MReadFull(&w);
        MoochEnterReleasing(w, why && why[0] ? why : "VR ended");
    }
    if (s_exc) { MoochFault(); return; }
    MoochPublish(true);
}

void VrMoochOnDetach() {
    s_exc = false;
    MoochRestoreAll();
}
