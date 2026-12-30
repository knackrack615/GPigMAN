// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR: the interface shared by the VR units. One owner file per declaration:
//   gpig_vr_core.cpp  [VR] ini keys -> g_vr.cfg, the shared state g_vr and its lock, VA samples, the Settings status block
//                     and its buttons, the startup probe, the VR mode controller (Enter VR / Exit VR / Recenter, Mode=Auto,
//                     the eye-size requests of a headset stint, the limiter target [0x90C290])
//   gpig_vr_loop.cpp  the VR limiter (F1: the game's adaptive-limiter call at 0x6142FF; with a running headset session one
//                     XR frame paces one game tick), the tick rate from the display times (F2), the stock limiter's
//                     deadline and rate after each XR frame (F3), the focus-message filter (F4), the loop status
//   gpig_vr_d3d9.cpp  D3D9Ex device: D0 Direct3DCreate9Ex, D1 CreateDeviceEx (+ S1 size lock), D2 MANAGED -> DEFAULT remap,
//                     D3 lock-pitch shim, D4 Present codes, D5 Reset (+ S2 size lock, S4 window fix-ups), S3 size switch,
//                     S5 mirror window, S7 Options-resolution block, the device side of the share test, tick timing
//                     (update / render through the app vtable, Present, D2 / D3 calls), [VR] LockMode (how the texture
//                     loader's textures are filled: system-memory upload, dynamic, dynamic with a discard lock) and the
//                     lock attribution (per lock caller, per creator, per level)
//   gpig_vr_render.cpp  stereo: the engine's dual-eye loop (R1..R5 patches, the seam and eye thunks), the eye projections
//                     after the world camera's builder (R6; the headset's fovs in an XR frame, else the test fov), the eye
//                     separation (R10), the culling fov (R9, through the 0x46C0EF hook of d3d9proxy.cpp, and R7, the
//                     world-pass thunk at 0x46C248 for the passes that skip 0x46C0EF: Cutscene camera mode, no camera
//                     item), the head pose on the world camera (H1, in the same world-pass thunk: late-latched views,
//                     head-on-boom), the shared eye texture and its GPU-done event query, the desktop mirror (MirrorMode /
//                     MirrorFps), per-eye timings and the glow / noise / filter logs, the builder-call log, the
//                     eye-texture source of the MCP vr.capture; the per-eye fixes of the engine's one-pass data: lens flare
//                     positions per eye (FL1, FlareEyeFix), the projector list count (ProjEyeFix), the left eye's clear
//                     when the game clears no colour (FadeEyeFix), and the eye-difference probes
//   gpig_vr_mooch.cpp Mooch steering while VR runs (Present-time writes of his flight targets: a VR-owned yaw turned by
//                     the mouse, the head's pitch as the climb target, the engine's cursor-stick centring byte), the
//                     level chase eye H1 uses while steering owns Mooch, the release at Exit VR / MoochSteer=off
//   gpig_vr_fp.cpp    first-person Darwin: his stance (upright by default, all fours on a key, kept through a stop, ended
//                     by a boost) in the TICK, the view state
//                     (first person, interaction hold, Pause freeze, head-on-boom fallbacks), the VR-owned body yaw B and
//                     the camera rig writes at Present, the eye anchor with its collision casts, the hide list around the
//                     world pass, the blink that covers view cuts, the release at Exit VR
//   gpig_vr_body.cpp  Darwin's visible body in first person: the body plan before the hide list (model checks, mode,
//                     Darwin's hide-list entry, the gadget rules by joint, the headless eye forward), the per-pass mesh
//                     mask around the world pass, the head collapse in the eye loop with the shadow casters' stock
//                     skeleton (O1), the shadow pre-pass wrap (FpShadow=auto, XGameWnd slot 12), the flat test and the
//                     debug rows, the backstop restores
//   gpig_vr_hud.cpp   the HUD panel: the game's HUD and menus drawn into their own render target (U1 walker callback,
//                     U2 EndFrame, U3 separate-alpha forcing), its desktop composite, the screen fade and brightness
//                     filter on the target and the eye images, the target's event query and its part of the submit
//   gpig_vr_xr.cpp    OpenXR runtime selection, direct negotiation, the Probe thread, the D3D11 devices, the D3D11 side of
//                     the share test; the headset session (bring-up thread, the session state machine and the frame
//                     functions on the device thread, the D3D11 copy of the eye texture into the swapchain, teardown)
//   d3d9proxy.cpp     ProxyVrFovHook (the 0x46C0EF hook for the culling fov), ProxySetRate (the per-tick rate setter for
//                     the VR limiter), ProxyCamDistVrOverride (proxy_shared.h: the camera distance caves as the rig
//                     shrink of first person)
// [VR] Enabled=0 (the default): no Ex device, no VR hooks, no patches, no threads; these units only read the ini.
// Threads: the D3D9 device has no D3DCREATE_MULTITHREADED flag, so every D3D9 call runs on the device thread (the game's
// main thread, g_vr.d3d.devTid). The probe thread never calls D3D9: it asks the device thread through g_vr.share, which
// gpig_vr_d3d9.cpp services in its Present hook. The probe runs every OpenXR, D3D11 and DXGI call on its own thread. A
// headset session is built by a bring-up thread and torn down by a teardown thread; between its handover and its teardown
// every runtime / D3D11 call of the session runs on the device thread inside gpig_vr_xr.cpp's guard (x87 control word and
// MXCSR saved, set to the runtime defaults and put back, SEH around the calls), so a runtime never changes the game
// thread's floating-point state. The device thread never waits for another thread: it hands the session to the teardown
// thread and goes on. The pipe thread (MCP vr.status) and the overlay read g_vr through VrSnapshot only.
#pragma once
#include "proxy_shared.h"
#include <d3d9.h>

// ============================================================================================
// [VR] keys (gforce_fix.ini). Missing-key defaults live here only: VrCoreReadIni, gpig_settings.cpp kDefaults and the
// commented lines of the sample gforce_fix.ini use these values.
// ============================================================================================
enum { VRM_ONDEMAND = 0, VRM_AUTO = 1, VRM_PROBE = 2, VRM_COUNT };               // Mode
enum { VRB_OPENXR = 0, VRB_HELPER64 = 1, VRB_OPENVR = 2, VRB_COUNT };           // Backend (only openxr is implemented)
enum { VRL_DIRECT = 0, VRL_KHRONOS = 1, VRL_COUNT };                            // Loader (only direct is implemented)
enum { VRR_AUTO = 0, VRR_STEAMVR = 1, VRR_ACTIVE = 2, VRR_PATH = 3, VRR_COUNT }; // Runtime
// Resolution and MirrorWindow are one int each (also the Settings K_CHOICE value): the two named values below, else
// VrSizeCode(W, H). Resolution: VRSZ_AUTO = the runtime's recommended size (from the headset session, else the last
// probe), VRSZ_GAME = no size lock. MirrorWindow: VRSZ_FIT = client of the eye aspect, 90 % of the work-area height; VRSZ_KEEP = leave the window.
enum { VRSZ_AUTO = 0, VRSZ_GAME = 1 };
enum { VRSZ_FIT = 0, VRSZ_KEEP = 1 };
static const UINT kDefVrEnabled = 0, kDefVrMode = VRM_ONDEMAND, kDefVrBackend = VRB_OPENXR, kDefVrLoader = VRL_DIRECT,
                  kDefVrRuntime = VRR_AUTO, kDefVrForceWindowed = 1, kDefVrLog = 1;
static const UINT kDefVrProbeSecond = 0, kDefVrRenderScale100 = 100; // ProbeSecondRuntime; RenderScale 1.0 (stored x 100)
static const int kDefVrResolution = VRSZ_AUTO, kDefVrMirror = VRSZ_FIT;
// Size-lock limits: both sides aligned up to kVrAlign and >= kVrMinSide; W <= min(kVrMaxSide, caps.MaxTextureWidth / 2)
// (room for the side-by-side eye texture), H <= min(kVrMaxSide, caps.MaxTextureHeight); once the headset session or a
// probe has reported the system, also W <= maxSwapchainImageWidth / 2 and H <= maxSwapchainImageHeight, and (unless
// AllowAboveRuntimeMax) W <= maxImageRectWidth and H <= maxImageRectHeight of the larger view.
static const UINT kVrMinSide = 512, kVrMaxSide = 8192, kVrAlign = 8;
static inline int VrSizeCode(UINT w, UINT h) { return (int)(((w & 0x7FFF) << 16) | (h & 0xFFFF)); }
static inline bool VrSizeIsWxH(int code) { return code > 1; }
static inline UINT VrSizeW(int code) { return code > 1 ? ((UINT)code >> 16) : 0; }
static inline UINT VrSizeH(int code) { return code > 1 ? ((UINT)code & 0xFFFF) : 0; }
// Stereo keys (gpig_vr_render.cpp acts on them; gpig_vr_core.cpp reads them, gpig_settings.cpp has their rows).
// MirrorMode: what the desktop window shows while stereo is armed. right = the back buffer as the eye loop leaves it (the
// right eye, then HUD and overlay); left = the left eye copied back over it; sbs = left | right from the eye texture,
// letterboxed into the back buffer; off = no desktop Present for frames whose eyes reached the eye texture. off acts as right
// while the GPigMAN menu is not available ([Overlay] Enabled=0, overlay inactive or stopped after a fault): the open menu is
// what brings back a live desktop.
enum { VRMM_RIGHT = 0, VRMM_LEFT = 1, VRMM_SBS = 2, VRMM_OFF = 3, VRMM_COUNT };
// NoiseInVR: the screen noise overlay (XGameWnd+0x74 value 0x2). sync = the same noise in both eyes (the global RNG 0x90C62C
// is saved before eye 2 and put back at the seam); off = the noise flag is cleared for the eye loop; the engine's random
// state is the same in both eyes (the RNG is put back at the seam as with sync); stock = the engine's per-draw noise.
enum { VRN_SYNC = 0, VRN_OFF = 1, VRN_STOCK = 2, VRN_COUNT };
// FlaresInVR: the lens flares (2D quads of XGameWnd's 2D list, positioned once per render from the head's mono projection)
// while stereo is armed. eye = each eye draws each quad at its own view of the light (FL1 moves the quad's x / y words per
// eye; the engine's visibility, fade, size and strength stay); off = no flare quads (the engine's update is skipped, its fade
// holds until stereo ends); stock = the engine's quads at the same pixels in both eyes.
enum { VRFL_EYE = 0, VRFL_OFF = 1, VRFL_STOCK = 2, VRFL_COUNT };
enum { VRFOV_LEFT = 0, VRFOV_RIGHT, VRFOV_UP, VRFOV_DOWN, VRFOV_N }; // test fov half-angles of the left eye
static const UINT kDefVrStereo = 0, kDefVrMirrorMode = VRMM_RIGHT, kDefVrMirrorFps = 0, kDefVrNoise = VRN_SYNC,
                  kDefVrGlowFix = 1, kDefVrPolyFix = 1, kDefVrRefrFix = 1;
static const UINT kDefVrFlares = VRFL_EYE, kDefVrProjFix = 1, kDefVrFadeFix = 1;
static const float kDefVrFlareAlpha = 1.0f; // FlareAlphaVR 0 .. 1
// Test fov defaults: the game's own view (60 degrees vertical) on a 16:9 eye: up / down 30, left / right
// atan(tan 30 x 16 / 9) = 45.75, so both eyes and the culling camera match the game's frustum until a headset supplies
// its fov.
static const float kDefVrTestFovUpDownDeg = 30.0f, kDefVrTestFovSideDeg = 45.75f;
static inline float VrDefTestFovDeg(int k) {
    return (k == VRFOV_UP || k == VRFOV_DOWN) ? kDefVrTestFovUpDownDeg : kDefVrTestFovSideDeg;
}
// LockMode: how the Ex device serves the texture loader's textures (EXTexture vt[7] 0x6B5411: a MANAGED create, then one
// flags-0 lock per mip level). upload = the texture is DEFAULT (not dynamic); the loader's locks write a pooled
// D3DPOOL_SYSTEMMEM texture of the same description and one UpdateTexture after the last level copies it on the GPU
// timeline (no CPU lock of a video-memory resource). dynamic = DEFAULT + DYNAMIC, the loader's locks go to the runtime as
// they are. discard = dynamic, plus D3DLOCK_DISCARD on the loader's first level-0 lock of each texture (a test mode).
// Every other MANAGED create is DEFAULT + DYNAMIC in all modes. VrConfig.lockMode is read at each loader create: a change
// of the field applies to textures created after it. The ini key is read once, at DLL load; a value above VRLM_DISCARD
// is read as upload.
enum { VRLM_DYNAMIC = 0, VRLM_UPLOAD = 1, VRLM_DISCARD = 2, VRLM_COUNT };
static const UINT kDefVrLockMode = VRLM_UPLOAD;
static const float kDefVrTestIpdMm = 64.0f, kDefVrCullMarginDeg = 5.0f;
static const float kVrTestFovMinDeg = 10.0f, kVrTestFovMaxDeg = 80.0f, kVrTestIpdMaxMm = 80.0f, kVrCullMarginMaxDeg = 20.0f;
static const UINT kVrMirrorFpsMax = 120;
// [VR] WorldScale: world units per real metre for the head movement and the eye distance. sep [0x90CDDC] = WorldScale x
// IPD (mm) / 1000 / 2 (the engine offsets eye 2 by +sep and eye 1 by -sep in view x, so the eye distance is 2 x sep); the
// IPD is the headset's in an XR frame, else TestIpdMm.
static const float kDefVrWorldScale = 0.46f, kVrWorldScaleMin = 0.05f, kVrWorldScaleMax = 1.0f;
// [VR] FollowRuntimeResolution (1: a change of the runtime's recommended size during a session switches the eye size) and
// [VR] AllowAboveRuntimeMax (1: no clamp to the runtime's maximum image size)
static const UINT kDefVrFollowRes = 1, kDefVrAllowAboveMax = 0;
// [VR] Space: the OpenXR reference space the headset session locates its views in and submits its layer in (the app
// space). auto = LOCAL while LOCAL is level against STAGE (or while that check cannot run), STAGE when LOCAL is tilted
// and the runtime lists STAGE (some runtimes give a LOCAL space that is not gravity-aligned: the image is upside down);
// local / stage = that space (stage without a STAGE space = LOCAL). Read at each Enter VR.
enum { VRSP_AUTO = 0, VRSP_LOCAL = 1, VRSP_STAGE = 2, VRSP_COUNT };
static const UINT kDefVrSpace = VRSP_AUTO;
// Mooch steering keys (gpig_vr_mooch.cpp acts on them, all live). MoochSteer: head_pitch = the head's pitch sets the climb,
// the mouse X turns the VR-owned yaw B, the head yaw looks around; look = head_pitch plus the head yaw beyond
// MoochYawDeadzoneDeg turns Mooch; mouse = mouse X turns B, mouse Y pitches (Darwin's gain and invert rule), the head looks
// around; off = the game's own steering. MoochView: chase = a level eye MoochChaseDist behind Mooch; rig = the game camera's
// eye (collision-checked) with a measured-depression compensation and the offset shape. MoochPitchShape: catchup = beyond
// twice the dead zone Mooch flies at the gaze; offset = he flies the dead zone flatter than the gaze. MoochChaseYaw: view
// = the chase eye sits behind Mooch along B (Mooch stays centred); flight = along his actual heading (trailing camera).
enum { VRMS_HEAD_PITCH = 0, VRMS_LOOK = 1, VRMS_MOUSE = 2, VRMS_OFF = 3, VRMS_COUNT };
enum { VRMV_CHASE = 0, VRMV_RIG = 1, VRMV_COUNT };
enum { VRMP_CATCHUP = 0, VRMP_OFFSET = 1, VRMP_COUNT };
enum { VRMY_VIEW = 0, VRMY_FLIGHT = 1, VRMY_COUNT };
static const UINT kDefVrMoochSteer = VRMS_HEAD_PITCH, kDefVrMoochView = VRMV_CHASE, kDefVrMoochShape = VRMP_CATCHUP,
                  kDefVrMoochChaseYaw = VRMY_VIEW, kDefVrMoochEngage = 1, kDefVrMoochOnlyMoving = 0;
static const float kDefVrMoochPitchDz = 8.0f, kVrMoochPitchDzMin = 2.0f, kVrMoochPitchDzMax = 30.0f;
static const float kDefVrMoochPitchGain = 1.0f, kVrMoochPitchGainMin = 0.5f, kVrMoochPitchGainMax = 2.0f;
static const float kDefVrMoochMaxClimb = 60.0f, kVrMoochMaxClimbMin = 10.0f, kVrMoochMaxClimbMax = 81.0f;
static const float kDefVrMoochYawLimit = 75.0f, kVrMoochYawLimitMin = 35.0f, kVrMoochYawLimitMax = 180.0f;
static const float kDefVrMoochYawDz = 10.0f, kVrMoochYawDzMin = 2.0f, kVrMoochYawDzMax = 45.0f;
static const float kDefVrMoochTurnGain = 1.0f, kVrMoochTurnGainMin = 0.0f, kVrMoochTurnGainMax = 3.0f;
static const float kDefVrMoochChaseDist = 0.2f, kVrMoochChaseDistMin = 0.05f, kVrMoochChaseDistMax = 1.0f;
static const float kDefVrMoochRaise = 5.0f, kVrMoochRaiseMin = 0.0f, kVrMoochRaiseMax = 20.0f;
static const float kDefVrMoochParallax = 4.0f, kVrMoochParallaxMin = 0.0f, kVrMoochParallaxMax = 10.0f;
static const float kDefVrMoochLeanMax = 0.05f, kVrMoochLeanMaxMin = 0.01f, kVrMoochLeanMaxMax = 1.0f;
static const float kDefVrMoochSettle = 4.0f, kVrMoochSettleMin = 0.0f, kVrMoochSettleMax = 30.0f;
// First-person keys (gpig_vr_fp.cpp acts on them, all live; VrCoreReadIni reads them also with [VR] Enabled=0, so the
// stance flat test runs without the headset path). FpStanceMethod: darwin = per-tick writes on Darwin's GPigMove plus
// the engine's own mode request; tunables = XGameWnd's GPigMove tunables (every character with GPigMove). FpFoursMode:
// the all-fours key toggles or is held. FpFoursStayStopped (method darwin, while all fours is wanted and the stick is
// released): stop = GPigMove's own all-fours stop (SprintToIdle 0x61000039) plays and GPigMove stays in it (its
// clip-end byte is cleared each tick and put back on release); run = GPigMove stays in Sprint at zero stick (an A/B
// test: the run's root motion is predicted to keep carrying Darwin forward); off = the stock stand-up. FpEyeSource:
// button = the eye height follows the wanted stance; body = it follows Darwin's pose (GPigMove's sprint modes, the dash);
// fixed = always the upright height. FpMoveDir: head = he walks where the head looks; body = along the body yaw B.
// FpHide: all = Darwin, his drawn gadget items and Mooch near the eye; body = Darwin only; none.
enum { VRFM_DARWIN = 0, VRFM_TUNABLES = 1, VRFM_COUNT };
enum { VRF4_TOGGLE = 0, VRF4_HOLD = 1, VRF4_COUNT };
enum { VRFT_OFF = 0, VRFT_STOP = 1, VRFT_RUN = 2, VRFT_COUNT };
enum { VRFE_BUTTON = 0, VRFE_BODY = 1, VRFE_FIXED = 2, VRFE_COUNT };
enum { VRFD_HEAD = 0, VRFD_BODY = 1, VRFD_COUNT };
enum { VRFH_ALL = 0, VRFH_BODY = 1, VRFH_NONE = 2, VRFH_COUNT };
static const UINT kDefVrFirstPerson = 1, kDefVrFpUpright = 1, kDefVrFpMethod = VRFM_DARWIN, kDefVrFpFoursMode = VRF4_TOGGLE,
                  kDefVrFpStayStopped = VRFT_STOP, kDefVrFpClearOnBoost = 1,
                  kDefVrFpPostBoostRun = 0, kDefVrFpEyeSource = VRFE_BUTTON, kDefVrFpMoveDir = VRFD_HEAD,
                  kDefVrFpHide = VRFH_ALL, kDefVrFpFlatTest = 0, kDefVrFpBlinkMs = 150, kVrFpBlinkMsMax = 500;
static const float kDefVrFpAutoUp = 0.0f, kVrFpAutoUpMin = 0.0f, kVrFpAutoUpMax = 10.0f;
static const float kDefVrFpEyeH = 0.20f, kVrFpEyeHMin = 0.10f, kVrFpEyeHMax = 0.30f;
static const float kDefVrFpFoursH = 0.065f, kVrFpFoursHMin = 0.03f, kVrFpFoursHMax = 0.15f;
static const float kDefVrFpEyeF = 0.03f, kVrFpEyeFMin = -0.05f, kVrFpEyeFMax = 0.10f;
static const float kDefVrFpFoursF = 0.10f, kVrFpFoursFMin = 0.0f, kVrFpFoursFMax = 0.20f;
static const float kDefVrFpEase = 0.25f, kVrFpEaseMin = 0.0f, kVrFpEaseMax = 1.0f;
static const float kDefVrFpSmooth = 0.08f, kVrFpSmoothMin = 0.0f, kVrFpSmoothMax = 0.3f;
static const float kDefVrFpLeanMax = 0.30f, kVrFpLeanMaxMin = 0.05f, kVrFpLeanMaxMax = 1.0f;
static const float kDefVrFpLeanUp = 0.15f, kVrFpLeanUpMin = 0.05f, kVrFpLeanUpMax = 0.5f;
static const float kDefVrFpBlinkJump = 0.3f, kVrFpBlinkJumpMin = 0.1f, kVrFpBlinkJumpMax = 2.0f;
static const float kDefVrFpTurnGain = 1.0f, kVrFpTurnGainMin = 0.25f, kVrFpTurnGainMax = 4.0f;
static const float kDefVrFpRigShrink = 0.05f, kVrFpRigShrinkMin = 0.02f, kVrFpRigShrinkMax = 1.0f; // 0 = off
static const float kDefVrFpMoochHide = 0.06f, kVrFpMoochHideMin = 0.0f, kVrFpMoochHideMax = 0.3f;
// Body keys (gpig_vr_body.cpp acts on them, all live; VrCoreReadIni reads them also with Enabled=0). FpBody: off = Darwin
// hidden while first person owns the view (FpHide); hands = only his two hand pieces are drawn (his other mesh segments
// are masked in the world pass); headless = his body is drawn, the head-region pieces masked and the head bones collapsed
// onto the neck joint for the eye loop (the shadow casters keep the stock skeleton), the eye FpBodyEyeForward ahead; on
// all fours the whole body is hidden in headless. With FpHide=all and a visible body the weapon in his hand stays drawn,
// the head gadgets are hidden and the jetpack follows FpBodyJetpack; with FpHide=body every gadget item stays drawn.
// FpShadow: stock = the game's shadow; auto = no Darwin shadow while his body is hidden for the whole frame by the world
// pass (stereo armed; his mesh segments masked and the hidden gadget items skipped in the shadow pre-pass).
// FpBodyFlatTest: the body's mask and edits on the desktop view while VR is not running ([VR] Enabled=1; the edits need
// GPigMAN's TICK hook). In the flat test only: FpBodyDebugMask = these mesh segment bits masked too;
// FpBodyDebugBone = that bone collapsed onto its own origin (255 = off).
enum { VRFB_OFF = 0, VRFB_HANDS = 1, VRFB_HEADLESS = 2, VRFB_COUNT };
enum { VRFSH_AUTO = 0, VRFSH_STOCK = 1, VRFSH_COUNT };
static const UINT kDefVrFpBody = VRFB_OFF, kDefVrFpShadow = VRFSH_STOCK, kDefVrFpBodyJetpack = 0, kDefVrFpBodyFlat = 0,
                  kDefVrFpBodyDbgMask = 0, kVrFpBodyDbgMaskMax = 63, kDefVrFpBodyDbgBone = 255, kVrFpBodyDbgBoneMax = 34;
static const float kDefVrFpBodyEyeF = 0.065f; // range kVrFpEyeFMin .. kVrFpEyeFMax
// Panel keys (gpig_vr_hud.cpp and gpig_vr_xr.cpp act on them, all live). Panels: 1 = the game's HUD and menus (XHUDWnd)
// are drawn into their own render target and shown in the headset as a quad layer (the desktop gets the same picture
// composited over the world); 0 = projection-only frames (the HUD reaches the desktop only). HudLock: head = the HUD
// quad sits in the VIEW space (always in view), world = it is placed in the room in front of the head (first show, after
// 1 s hidden, a recentre, an app-space change, a HudLock change). HudDistance / HudWidth / HudDown: the quad's distance,
// width and drop below eye height in metres (its height follows the render target's aspect). ProjHoldMs: while the HUD
// quad shows and no new eyes arrive (loading screens: the game window is hidden), the last projection layer is held this
// long, then omitted (the HUD quad over black). Hud2dAlphaFix: the separate-alpha blend states are forced while the HUD
// draws into its target (exact coverage alpha for the composite). FadeInEyes / BrightnessInEyes: the game's screen fade
// and brightness filter are applied to the eye images (the fade widget is taken out of the HUD pass and applied to the
// eyes and the HUD target). HudMarkersInEyes: the HUD elements the game places on a world point (target reticle,
// scanner box, object labels) are drawn into each eye at that point instead of on the panel, HudMarkerScale times the
// angular size they have on the panel (the scanner box's corners follow the object's angular size). PanelFlatTest: the HUD
// target and its desktop composite without a headset session (Ex device).
enum { VRPL_WORLD = 0, VRPL_HEAD = 1, VRPL_COUNT };
static const UINT kDefVrPanels = 1, kDefVrHudLock = VRPL_HEAD, kDefVrHudAlphaFix = 1, kDefVrFadeInEyes = 1,
                  kDefVrBrightInEyes = 1, kDefVrPanelFlatTest = 0, kDefVrHudMarkersInEyes = 1, kDefVrProjHoldMs = 250,
                  kVrProjHoldMsMax = 2000;
static const float kDefVrHudDist = 2.0f, kVrHudDistMin = 0.3f, kVrHudDistMax = 5.0f;
static const float kDefVrHudWidth = 1.6f, kVrHudWidthMin = 0.2f, kVrHudWidthMax = 5.0f;
static const float kDefVrHudDown = 0.1f, kVrHudDownMin = -1.0f, kVrHudDownMax = 1.0f;
static const float kDefVrHudMarkerScale = 1.0f, kVrHudMarkerScaleMin = 0.25f, kVrHudMarkerScaleMax = 4.0f;

struct VrConfig {                  // owner: gpig_vr_core.cpp (DllMain read; Settings appliers on the main thread)
    UINT enabled;                  // [VR] Enabled as read at launch (restart): 1 = Ex device + size lock + Probe
    UINT mode;                     // [VR] Mode VRM_* (restart; Probe runs once after the first CreateDevice; OnDemand: Enter
                                   // VR in Settings > VR; Auto: Enter VR once at the first level while SteamVR runs)
    UINT backend;                  // [VR] Backend VRB_* (restart; anything but openxr is logged and ignored)
    UINT loader;                   // [VR] Loader VRL_* (restart; khronos is logged and ignored, direct is used)
    UINT runtime;                  // [VR] Runtime VRR_* (read by each probe run)
    wchar_t runtimePath[MAX_PATH]; // [VR] Runtime given as a path to a runtime manifest JSON (runtime == VRR_PATH): full
                                   // path; a relative ini value is resolved against the ini folder when it is read
    UINT probeSecond;              // [VR] ProbeSecondRuntime (live, default 0): 1 = with Runtime=auto and SteamVR running,
                                   // the probe also loads the registry's active runtime afterwards, in a second instance
    UINT renderScale100;           // [VR] RenderScale x 100 (live, 50..200, default 100): Resolution=auto = the runtime's
                                   // recommended size (the headset session's, else the last probe's) x RenderScale,
                                   // aligned to 8 and clamped (Enter VR, a change while in VR, Apply size)
    UINT forceWindowed;           // [VR] ForceWindowed (restart): 1 = windowed pp on every CreateDevice / Reset
    int resolution;                // [VR] Resolution: VRSZ_AUTO / VRSZ_GAME / VrSizeCode (startup lock for W x H; Enter VR;
                                   // Apply size)
    int mirror;                    // [VR] MirrorWindow: VRSZ_FIT / VRSZ_KEEP / VrSizeCode of the client (live)
    UINT log;                      // [VR] Log: 0 = errors + one line per event, 1 = summaries (default), 2 = per resource / window
    UINT lockMode;                 // [VR] LockMode VRLM_* (ini at DLL load; read per texture-loader create; default upload)
    // Stereo (all live; Settings appliers write them on the main thread under VrLock; gpig_vr_render.cpp reads them on the
    // main thread at every Present and in the render thunks)
    UINT stereo;                   // [VR] Stereo (default 0): 1 = arm the stereo eye loop whenever every gate allows it
    UINT mirrorMode;               // [VR] MirrorMode VRMM_* (default right)
    UINT mirrorFps;                // [VR] MirrorFps (0 .. 120, default 0 = every frame): desktop Presents per second while
                                   // stereo is armed; frames in between skip the desktop Present like MirrorMode=off
    float testFovDeg[VRFOV_N];     // [VR] TestFovLeft / TestFovRight / TestFovUp / TestFovDown (10 .. 80 degrees, defaults
                                   // 45.75 / 45.75 / 30 / 30): half-angles of the left eye's frustum; the right eye mirrors
                                   // left and right
    float testIpdMm;               // [VR] TestIpdMm (0 .. 80, default 64): eye distance in real millimetres
    float cullMarginDeg;           // [VR] CullMarginDeg (0 .. 20, default 5): added to each side of the culling fov
    UINT noise;                    // [VR] NoiseInVR VRN_* (default sync)
    UINT glowFix;                  // [VR] GlowEyeFix (default 1): the glow count XGameWnd+0x270 that eye 2 can leave at 0 is
                                   // put back for eye 1 (glow in both eyes). The glow composite flag XGameWnd+0x278 is
                                   // cleared at the seam with either value, so eye 1 composites only a glow it renders itself
    UINT polyFix;                  // [VR] PolyEyeFix (default 1): XGameWnd's immediate-polygon list (header wnd+0x3CC..+0x3E8,
                                   // records in the global array 0x99B8E8: sign text, glyph quads) is drawn and reset by
                                   // eye 2's flush 0x660190 (reset call 0x660613, no keep-flag test); the header saved before
                                   // eye 2 is put back at the seam, so eye 1 draws the same records
    UINT refrFix;                  // [VR] RefractEyeFix (default 1): the refraction list count wnd+0x1A8 that eye 2's
                                   // refraction pass 0x6568DF zeroes (0x656A52; the pass runs only with [XDisplay+0x80]==1)
                                   // is put back at the seam while the record pointer wnd+0x1AC is unchanged
    UINT flares;                   // [VR] FlaresInVR VRFL_* (default eye)
    float flareAlpha;              // [VR] FlareAlphaVR (0 .. 1, default 1): the alpha byte of every flare quad FL1 identifies
                                   // is scaled by it, with FlaresInVR=eye only (stock and off ignore it)
    UINT projFix;                  // [VR] ProjEyeFix (default 1): the projector / decal list count wnd+0x180 that eye 2's
                                   // projector pass 0x65675C zeroes (0x6568D1, no keep-flag test; the pass draws the list
                                   // only with wnd+0x70 bit 0x80000) is put back at the seam while the record pointer
                                   // wnd+0x184 is unchanged; only when the bit is set at eye 2
    UINT fadeFix;                  // [VR] FadeEyeFix (default 1): when vt[17] clears no colour (fade-previous-frame mode:
                                   // wnd+0x70 bit 1 set and byte wnd+0x7B <= 0x7F; or bit 1 clear), the left eye is cleared
                                   // before its scene with the colour the seam clears the right eye with
    // Headset (all live; Settings appliers write them on the main thread under VrLock)
    float worldScale;              // [VR] WorldScale (0.05 .. 1.0, default 0.46): world units per real metre (head
                                   // movement and eye distance)
    UINT followRuntimeRes;         // [VR] FollowRuntimeResolution (default 1): with Resolution=auto, a new recommended size
                                   // of the running session switches the eye size
    UINT allowAboveMax;            // [VR] AllowAboveRuntimeMax (default 0): 1 = eye sizes above the runtime's maximum image
                                   // size are not clamped
    UINT space;                    // [VR] Space VRSP_* (default auto; copied at Enter VR, so a change applies to the next one)
    // Mooch steering (all live; Settings appliers write them on the main thread under VrLock; gpig_vr_mooch.cpp reads them
    // on the main thread at every Present and in VrMoochView). Ranges and defaults: the kDefVrMooch* / kVrMooch* constants.
    UINT moochSteer;               // [VR] MoochSteer VRMS_* (default head_pitch)
    UINT moochView;                // [VR] MoochView VRMV_* (default chase)
    UINT moochShape;               // [VR] MoochPitchShape VRMP_* (default catchup; rig uses offset)
    float moochPitchDzDeg;         // [VR] MoochPitchDeadzoneDeg (2 .. 30, default 8): bounds the effective raise and parallax
    float moochPitchGain;          // [VR] MoochPitchGain (0.5 .. 2, default 1; rig: at most 1)
    float moochMaxClimbDeg;        // [VR] MoochMaxClimbDeg (10 .. 81, default 60)
    UINT moochEngage;              // [VR] MoochPitchEngage (default 1): the pitch steers only after the head passes the
                                   // level band once per steering start
    float moochYawLimitDeg;        // [VR] MoochPitchYawLimitDeg (35 .. 180, default 75): head_pitch fades the pitch out
                                   // between 30 deg of head yaw and this yaw (180 = no fade)
    float moochYawDzDeg;           // [VR] MoochYawDeadzoneDeg (2 .. 45, default 10; look only)
    float moochTurnGain;           // [VR] MoochTurnGain (0 .. 3, default 1): mouse X on B
    UINT moochOnlyMoving;          // [VR] MoochSteerOnlyMoving (default 0): the head terms follow only while a move input
                                   // is held (and 0.3 s after)
    float moochChaseDist;          // [VR] MoochChaseDist (0.05 .. 1 world units, default 0.2)
    float moochRaiseDeg;           // [VR] MoochChaseRaiseDeg (0 .. 20, default 5; effective at most 2 x (dead zone - 1))
    UINT moochChaseYaw;            // [VR] MoochChaseYaw VRMY_* (default view)
    float moochParallaxDeg;        // [VR] MoochParallaxMaxDeg (0 .. 10, default 4; effective at most dead zone - raise / 2 - 1)
    float moochLeanMax;            // [VR] MoochLeanMax (0.01 .. 1 world units, default 0.05; effective at most 0.4 x distance)
    float moochSettleSec;          // [VR] MoochLeanSettleSec (0 .. 30, default 4; 0 = the vertical lean reference is
                                   // latched at the first steering tick of a flight)
    // First person (all live; Settings appliers write them on the main thread under VrLock; gpig_vr_fp.cpp reads them on
    // the main thread in the TICK, at every Present and in VrFpView). Ranges and defaults: the kDefVrFp* / kVrFp* constants.
    // The all-fours key [VR] FoursKey is a hotkey slot (GPHK_VR_FOURS, gpig_hotkey.cpp).
    UINT firstPerson;              // [VR] FirstPerson (default 1): in VR the eye sits at Darwin's head
    UINT fpUpright;                // [VR] FpUpright (default 1): Darwin stays upright; 0 = the stock automatic all fours
    UINT fpMethod;                 // [VR] FpStanceMethod VRFM_* (default darwin)
    UINT fpFoursMode;              // [VR] FpFoursMode VRF4_* (default toggle)
    float fpAutoUpSec;             // [VR] FpFoursAutoUpSec (0 .. 10, default 0 = never): this long without movement ends a
                                   // toggled all fours
    UINT fpStayStopped;            // [VR] FpFoursStayStopped VRFT_* (default stop): Darwin on all fours with the stick
                                   // released while all fours is wanted (method darwin)
    UINT fpClearOnBoost;           // [VR] FpFoursClearOnBoost (default 1): a Left Shift boost started while the all-fours
                                   // toggle is on turns the toggle off when the boost ends (upright after it); a key
                                   // press during the boost keeps the key's choice
    UINT fpPostBoostRun;           // [VR] FpPostBoostRun (default 0): 1 = the stock all-fours run after a dash stays while
                                   // the stick is at full throttle (as fast as the upright walk: no speed value); 0 = he
                                   // stands up right after the dash
    UINT fpEyeSource;              // [VR] FpEyeSource VRFE_* (default button)
    float fpEyeH, fpFoursH;        // [VR] FpEyeHeight (0.10 .. 0.30, default 0.20) / FpFoursEyeHeight (0.03 .. 0.15, default
                                   // 0.065): world units above the root
    float fpEyeF, fpFoursF;        // [VR] FpEyeForward (-0.05 .. 0.10, default 0.03) / FpFoursEyeForward (0 .. 0.20, default
                                   // 0.10): world units along B
    float fpEaseSec;               // [VR] FpStanceEaseSec (0 .. 1, default 0.25; 0 = cut): height / forward changes
    float fpSmoothSec;             // [VR] FpEyeSmoothSec (0 .. 0.3, default 0.08; 0 = off): the root height step filter
    float fpLeanMax, fpLeanUp;     // [VR] FpLeanMax (0.05 .. 1, default 0.30) horizontal / FpLeanMaxUp (0.05 .. 0.5, default
                                   // 0.15) upward head lean in world units (sanity bounds against tracking glitches)
    UINT fpBlinkMs;                // [VR] FpBlinkMs (0 .. 500, default 150; 0 = hard cuts): both eyes black over view cuts
    float fpBlinkJump;             // [VR] FpBlinkJump (0.1 .. 2, default 0.3): an anchor jump beyond this blinks
    UINT fpMoveDir;                // [VR] FpMoveDir VRFD_* (default head)
    float fpTurnGain;              // [VR] FpTurnGain (0.25 .. 4, default 1): mouse X on B, a factor of Darwin's own turn
    float fpRigShrink;             // [VR] FpRigShrink (0 = off, 0.02 .. 1, default 0.05): the game camera's distance factor
                                   // while first person owns the view (zone, aim and scanner rays start at the head)
    UINT fpHide;                   // [VR] FpHide VRFH_* (default all)
    float fpMoochHide;             // [VR] FpMoochHideDist (0 .. 0.3, default 0.06): Mooch within this of the eye is hidden
    UINT fpFlatTest;               // [VR] FpStanceFlatTest (default 0): the stance rules without the headset view (works
                                   // with [VR] Enabled=0)
    // Body (all live; Settings appliers write them on the main thread under VrLock; gpig_vr_body.cpp reads them at every
    // Present and in its render thunks). Defaults: the kDefVrFpBody* constants.
    UINT fpBody;                   // [VR] FpBody VRFB_* (default off)
    float fpBodyEyeF;              // [VR] FpBodyEyeForward (-0.05 .. 0.10, default 0.065): the upright eye forward with a
                                   // headless body (Darwin's eyes sit 0.053 .. 0.07 ahead of his root)
    UINT fpShadow;                 // [VR] FpShadow VRFSH_* (default stock)
    UINT fpBodyJetpack;            // [VR] FpBodyJetpack (default 0): 1 = the jetpack stays drawn with a visible body
                                   // (FpHide=all; with FpHide=body every gadget item stays drawn)
    UINT fpBodyFlat;               // [VR] FpBodyFlatTest (default 0)
    UINT fpBodyDbgMask;            // [VR] FpBodyDebugMask (0 .. 63, default 0)
    UINT fpBodyDbgBone;            // [VR] FpBodyDebugBone (0 .. 34, 255 = off; default 255)
    // Panels (all live; Settings appliers write them on the main thread under VrLock; gpig_vr_hud.cpp reads them at every
    // Present and in its render hooks, the XR side through VrXrSubmitIn). Ranges and defaults: kDefVrHud* / kVrHud*.
    UINT panels;                   // [VR] Panels (default 1)
    UINT hudLock;                  // [VR] HudLock VRPL_* (default head)
    float hudDist, hudWidth, hudDown; // [VR] HudDistance (0.3 .. 5, 2.0) / HudWidth (0.2 .. 5, 1.6) / HudDown (-1 .. 1, 0.1)
    UINT projHoldMs;               // [VR] ProjHoldMs (0 .. 2000, default 250)
    UINT hudAlphaFix;              // [VR] Hud2dAlphaFix (default 1)
    UINT fadeInEyes, brightInEyes; // [VR] FadeInEyes / BrightnessInEyes (default 1 / 1)
    UINT panelFlatTest;            // [VR] PanelFlatTest (default 0)
    UINT hudMarkersInEyes;         // [VR] HudMarkersInEyes (default 1)
    float hudMarkerScale;          // [VR] HudMarkerScale (0.25 .. 4, default 1 = the angular size they have on the panel)
};

// ============================================================================================
// Gates (owner: gpig_vr_d3d9.cpp, evaluated once in VrD3d9Create from kVrSigs[] + IsKnownBuild; main thread)
// ============================================================================================
enum { VRG_EX = 0,   // Ex conversion allowed: known build, D0/D1/D4/D5/D6 sites, the 7 MANAGED sites, the 2 pitch-ignoring
                     // lock sites (return addresses 0x651166 / 0x6B55ED) and their writers
       VRG_LOCK,     // size lock S1/S2/S4: VRG_EX + post-create copy, SetMode head, SetRect, centre formula, window list walk
       VRG_SWITCH,   // runtime size switch S3: VRG_LOCK + main-loop flag test, recovery entry, Present-path writer, movie ctor
       VRG_S7,       // Options-resolution block: the XD vt[3] slot holds 0x6545A0 (or the stub) + the 0x458700 call bytes
       VRG_TICK,     // tick timing: VRG_EX + the tick body 0x6141DA, update 0x458D10, render 0x60AF4F, the rate setter, and
                     // the app vtable slots 0x6F8718 / 0x6F871C hold update / render (or the timing hooks)
       VRG_COUNT };
struct VrGate { bool ok; char why[96]; }; // why = first failed check ("" when ok)

// ============================================================================================
// D3D9 side status (owner: gpig_vr_d3d9.cpp; written on the device thread)
// ============================================================================================
enum { VRCR_TEX = 0, VRCR_VOL, VRCR_CUBE, VRCR_VB, VRCR_IB, VRCR_N }; // device slots 23..27
enum { VRPOOL_N = 4 };                                                 // D3DPOOL_DEFAULT, MANAGED, SYSTEMMEM, SCRATCH
enum { VRSITE_N = 16, VRPITCH_N = 16 };
struct VrSiteCount { DWORD ret; DWORD n; char module[24]; };  // return address of a MANAGED create, count, module name
// First lock of a (format, level width) on a remapped texture: tight and real pitch, the caller's return address, and
// whether the shim staged it.
struct VrPitchPair { DWORD fmt; UINT w; UINT tight, real; DWORD ret; bool staged; };
struct VrModeInfo { bool ok; UINT w, h, refresh; DWORD fmt, scan; }; // a display mode (scan = D3DSCANLINEORDERING)
struct VrD3d9Status {
    bool exObject;                 // D0: the game's IDirect3D9 is the Ex object
    bool exDevice;                 // D1: the game's current device is the Ex device. Status only: the D2 remap and the
                                   // D3 shim key on the device pointer and run on every call to the Ex device (also
                                   // after deviceDead), never on this flag
    bool deviceDead;               // D4: Present returned DEVICEHUNG / DEVICEREMOVED: VR off, overlay off, restart the game
    bool windowed;                 // the pp of the last successful create / Reset is windowed
    bool plainFallback;            // CreateDeviceEx failed or its hooks could not be installed: plain IDirect3D9 device with
                                   // the game's pp; every later CreateDevice of this run goes to that plain IDirect3D9
    char exWhy[128];               // why exObject / exDevice is false ("" = fine)
    UINT adapter, adapterCount;    // ordinal the game passed to CreateDevice, IDirect3D9::GetAdapterCount
    LUID luid; bool luidOk;        // IDirect3D9Ex::GetAdapterLUID(adapter)
    char adapterDesc[128];         // D3DADAPTER_IDENTIFIER9.Description of that adapter
    UINT xdAdapter, xdAdapterCount; bool xdAdapterOk; // XD+0x1110 / XD+0x1108 at CreateDevice (adapter == xdAdapter expected)
    bool capsOk; UINT capsMaxTexW, capsMaxTexH;       // D3DCAPS9 MaxTextureWidth / MaxTextureHeight (read once per create)
    DWORD devTid;                  // device thread (= the proxy's g_devTid)
    UINT creates, resets;          // successful CreateDeviceEx / Reset calls on the Ex device
    UINT bbW, bbH;                 // back buffer after the last create / Reset (GetBackBuffer desc)
    D3DPRESENT_PARAMETERS ppAfterReset; HRESULT lastResetHr; bool ppValid; // pp as the runtime left it after the last o_Reset
    // Fullscreen Ex device ([VR] ForceWindowed=0): the desktop mode at the last fullscreen create / Reset
    // (GetAdapterDisplayModeEx), the mode passed to the last successful CreateDeviceEx / ResetEx (an EnumAdapterModesEx
    // entry with the pp size and refresh; Format = the back-buffer format or the display format, refresh 0 on attempts 3
    // and 4) and its attempt (1..4; 0 = windowed or none; each create sets it, a successful ResetEx overwrites it);
    // fullscreenPlainResets = Resets on the Ex device that went to the runtime's Reset after every ResetEx attempt returned
    // D3DERR_INVALIDCALL; fullscreenRecoveries = the game's device recoveries requested after S_PRESENT_MODE_CHANGED;
    // fullscreenWait = why such a request waits ("" = none waiting)
    VrModeInfo desktopMode, fullscreenMode; UINT fullscreenAttempt;
    UINT fullscreenPlainResets, fullscreenRecoveries; char fullscreenWait[96];
    DWORD presents, presentOccluded, presentModeChanged, presentHung, presentRemoved, presentLost;
    DWORD pools[VRCR_N][VRPOOL_N]; // D2: create calls by method and requested pool (histogram)
    DWORD remapped[VRCR_N], remapFailed[VRCR_N];
    DWORD foreignThread, foreignTid; // D2: creates on a thread other than devTid, the last such thread
    VrSiteCount managedSites[VRSITE_N]; int nManagedSites;
    // D3: shimLocks = staged locks (only at the two pitch-ignoring lock sites); shimTight = locks there whose real pitch is
    // tight; shimPassThrough = not shimmed (rect / read-only / format not in the table / any other caller); shimOtherPitch =
    // locks from other callers whose real pitch differs from tight (passed through: those writers use the pitch);
    // shimOverruns = canary hits.
    DWORD shimLocks, shimTight, shimPassThrough, shimOtherPitch, shimOverruns;
    VrPitchPair pitches[VRPITCH_N]; int nPitches;
    // LockMode and the lock attribution. loaderGateOk = the texture loader's frame and fill loop match (13 signatures +
    // the EXTexture vtable data, evaluated with the gates): without it every texture is dynamic and nothing is attributed.
    // lockMode = the mode of the last loader create (VRLM_*). Totals since the device create (device thread):
    // uploads / uploadFails = UpdateTexture calls after a loader fill and their failures (a failure copies the levels
    // with UpdateSurface and logs the outcome); oneShots = upload textures created for one fill because the pool had none
    // free; fallbacks = upload-mode creates that ran as dynamic (no upload texture, the DEFAULT create failed, another
    // level count, the D3 lock hooks not in the texture's vtable, the tag not stored, a refused description, the flight
    // table full); lateRefused = locks of an upload-mode
    // texture outside its fill (refused with D3DERR_INVALIDCALL, as for any non-dynamic DEFAULT texture); discards = locks
    // given D3DLOCK_DISCARD (discard mode); attribMiss = loader creates without a readable game frame; refusedDescs =
    // descriptions whose UpdateTexture failed (their later creates are dynamic); abandonedFills = upload-mode textures the
    // loader left without filling every level (their upload texture went back at the next loader create). Pool: upload
    // textures held, their bytes, the ones waiting for their GPU copy or their fill.
    bool loaderGateOk; char loaderGateWhy[96]; UINT lockMode;
    DWORD uploads, uploadFails, oneShots, fallbacks, lateRefused, discards, attribMiss; UINT refusedDescs;
    DWORD abandonedFills;
    UINT poolEntries, poolBusy; DWORD poolBytes;
};

// ============================================================================================
// Size lock / switch status (owner: gpig_vr_d3d9.cpp; device thread)
// ============================================================================================
enum { VRSW_IDLE = 0, VRSW_WAITING, VRSW_PENDING }; // WAITING = queued, a switch gate holds it; PENDING = S3 flag written
struct VrSizeStatus {
    bool lock;                     // S1/S2 write lockW x lockH on every CreateDevice / Reset
    UINT lockW, lockH;
    UINT gameW, gameH;             // the game's own back-buffer size (its pp before any VR rewrite)
    bool gameXdSaved;              // the game's XD size values are saved for the current lock stint (written back on the
                                   // locked -> unlocked transition, then cleared)
    int state;                     // VRSW_*
    bool reqLock; UINT reqW, reqH; // the queued / pending target (reqLock = 0: back to the game size)
    char waitWhy[96];              // VRSW_WAITING: the gate that holds the request
    UINT pendingPresents;          // VRSW_PENDING: Presents seen while the S3 byte reads 1 (Presents outside the main loop)
    UINT switches, switchFails;    // completed switches, switches that ended on a fallback size
    DWORD lastSwitchTick;
    UINT fallbackLevel;            // last switch: 0 target, 1 previous size, 2 game size, 3 every attempt failed
    char lastResult[160];
    // XD = [0x99B5EC] after the last create / Reset (read under SEH)
    bool xdOk; WORD xd04, xd06, xd0A, xd0C; DWORD xd11A8, xd11AC, xd11D0, xd11D4; float xd1100, xd1104; BYTE xd90;
    UINT s4Windows;                // windows rewritten by the last S4 pass
    bool s7On; UINT s7Blocked; WORD s7LastW, s7LastH; // stub in XD vt[3], Options picks blocked (a revert counts too), last pick
    bool mirrorApplied; RECT mirrorRect;               // S5: the game window moved by MirrorWindow (window rect)
};

// ============================================================================================
// Address-space samples (owner: gpig_vr_core.cpp; any thread)
// ============================================================================================
struct VrVaSample { DWORD tick; UINT freeMB, largestMB, freeRegions, commitMB, reserveMB; char why[40]; };
enum { VRVA_N = 8 };
struct VrVaStatus { VrVaSample s[VRVA_N]; UINT n; }; // ring: the newest sample is s[(n - 1) % VRVA_N]

// ============================================================================================
// Probe status (owner: gpig_vr_xr.cpp; built on the probe thread in a local copy, published under VrLock after each step)
// ============================================================================================
enum { VRP_IDLE = 0, VRP_RUNNING, VRP_DONE, VRP_FAILED };
enum { VRX_N = 48, VRVIEW_N = 4, VRSHF_N = 4 }; // extensions kept, views kept, share-test formats
struct VrViewInfo { UINT recW, recH, maxW, maxH, recSamples, maxSamples; };
// One runtime: pass[0] = the [VR] Runtime choice, pass[1] = the registry runtime when auto picked SteamVR for pass[0].
struct VrProbePass {
    bool used;
    int sel;                       // VRR_* that picked this manifest
    char why[96];                  // "vrserver.exe running" / "registry ActiveRuntime" / "XR_RUNTIME_JSON" / "ini path"
    char manifest[MAX_PATH];       // display copy of the manifest path (UTF-8); the probe itself works on wide paths
    char library[MAX_PATH];        // display copy of the library path as loaded (UTF-8)
    bool pathCut;                  // a display copy above is cut short (the wide path is longer)
    char manifestName[64];         // runtime.name of the manifest
    DWORD module;                  // HMODULE of the runtime (0 = not loaded); never unloaded
    int negotiateResult;           // XrResult of xrNegotiateLoaderRuntimeInterface
    UINT interfaceVersion; unsigned long long runtimeApiVersion;
    unsigned long long instanceApiVersion; // the apiVersion xrCreateInstance accepted
    char runtimeName[128]; unsigned long long runtimeVersion;
    int nExt; char ext[VRX_N][64]; UINT extVer[VRX_N]; int nExtTotal;
    bool hasD3D11, hasViewsChange, hasPerfCounter, hasRefreshRate;
    bool systemOk;                 // xrGetSystem returned a system id (system, views and D3D11 requirements need it)
    char systemName[128]; UINT vendorId, maxSwapW, maxSwapH, maxLayers; bool orientTracking, posTracking;
    int nViews; VrViewInfo views[VRVIEW_N];
    bool reqOk; LUID reqLuid; UINT reqMinFeatureLevel; // xrGetD3D11GraphicsRequirementsKHR
    bool luidMatch;                // reqLuid == g_vr.d3d.luid
    bool faulted;                  // an exception inside a runtime call: no further call into this runtime in this pass
                                   // (its instance is left alive, not destroyed)
    int lastResult; char error[160];
};
struct VrShareResult {             // share test, one format
    DWORD d3dFmt, dxgiFmt;         // D3DFORMAT created on the Ex device, the DXGI format D3D11 reported for it
    HRESULT checkHr, createHr, fillHr, openHr, mapHr;
    BYTE pixel[8]; UINT pixelBytes; bool pixelOk; // texel (0,0) read back in D3D11; pixelOk = the fill colour came through
    bool ran, ok; char note[80];   // note: e.g. "open ok, fill failed" (texel check skipped)
};
struct VrProbeStatus {
    int state; DWORD startTick, endTick; UINT runs; char why[64]; // why = what started the run ("startup", "button")
    char error[160];               // a failure outside every pass step (the probe thread's safety net); "" = none
    VrProbePass pass[2];
    // Pass-0 summary for the size lock (Resolution=auto and the size clamp); gpig_vr_d3d9.cpp copies it under VrLock.
    bool recOk; UINT recW, recH;             // max over views of recommendedImageRectWidth / Height
    bool maxSwapOk; UINT maxSwapW, maxSwapH; // maxSwapchainImageWidth / Height
    // D3D11 device of the share test: on the D3D9 adapter's LUID (a shared handle opens only on the same adapter).
    bool d3d11Ok; UINT d3d11Level; char d3d11Adapter[128]; LUID d3d11Luid; char d3d11Why[96];
    bool d3d11Faulted;             // an exception inside a D3D11 / DXGI call: those objects are left alive, no further call
    // The XR adapter when its LUID differs from the D3D9 adapter's: a second D3D11 device, created for the log only.
    bool xrLuidDiffers; HRESULT d3d11XrHr; UINT d3d11XrLevel; char d3d11XrAdapter[128];
    bool shareRan; char shareWhy[96]; VrShareResult share[VRSHF_N];
    VrVaSample vaBefore, vaLoaded, vaAfter;
};

// ============================================================================================
// Share-test slot. Every transition is an InterlockedCompareExchange on state; the other fields are written before the
// transition that hands them over.
//   probe   IDLE -> CREATE      request (d3dFmt / w / h / fill / reqTick) filled in
//   device  CREATE -> READY     texture created, handle valid; fillHr may be a failure (the texture exists, its content is
//                               not the fill colour)
//   device  CREATE -> FAILED    format check, create or handle failed; also every CREATE while the device is dead
//   probe   READY -> RELEASE    after opening / reading the texture in D3D11
//   probe   FAILED -> IDLE      after copying the results
//   device  RELEASE / ABORT -> IDLE   texture released
//   probe   on every exit path (done, error, timeout, exception) the release loop: CREATE -> ABORT, READY -> RELEASE,
//           FAILED -> IDLE, until the slot is IDLE or handed to the device (RELEASE / ABORT)
//   device  READY for more than 30 s -> IDLE (texture released, why "device-side timeout"); a Reset / device recreate /
//           dead device releases the texture and moves CREATE / READY -> FAILED
//   device  FAILED for more than 30 s -> IDLE (the probe never copied the results: it hangs or has exited)
//   doneTick = the time of the device's READY / FAILED transition (both 30 s bounds count from it)
// ============================================================================================
enum { VRSH_IDLE = 0, VRSH_CREATE, VRSH_READY, VRSH_FAILED, VRSH_RELEASE, VRSH_ABORT };
struct VrShareSlot {
    volatile LONG state;
    DWORD d3dFmt; UINT w, h; DWORD fill;        // request (probe thread)
    HANDLE handle;                              // READY: the shared handle of the Ex-device texture
    HRESULT checkHr, createHr, fillHr;          // CheckDeviceFormat(RENDERTARGET), CreateTexture, ColorFill + event query
    DWORD reqTick, doneTick;
    char why[96];
};

// ============================================================================================
// Stereo status (owner: gpig_vr_render.cpp). The render thunks keep file-static counters; VrRenderFrame (main thread, every
// Present) publishes them here with one copy under VrLock. Other threads read it through VrSnapshot.
// ============================================================================================
enum { VRST_OFF = 0,     // Stereo=0: every patch site holds the game's bytes, no eye texture
       VRST_BLOCKED,     // Stereo=1, not armed: a gate keeps it from arming (why, re-checked every Present), or it stopped
                         // after a thunk exception / projection self-test failure / failed patch write (latched: arms
                         // again only after Stereo has been 0 at a Present); patch sites as for OFF, no eye texture, no
                         // queries
       VRST_ARMED };     // Stereo=1, R1..R7 patched; the eye texture exists (between a Reset and the next Present it is
                         // released and recreated)
// Patch sites (stock bytes -> ours): R1 0x657BCF je -> nop nop, R2 0x657C53 push 9 -> push 0xF, R3 0x657C97 call 0x655A62
// -> seam thunk, R4 0x657CB9 call 0x6577F6 -> eye-1 thunk, R5 0x657C88 call 0x6577F6 -> eye-2 thunk, R6 0x61085E call
// 0x60B2A2 -> post-builder thunk, R7 0x46C248 call 0x621A50 -> world-pass thunk (the culling fov for passes that skip
// 0x46C0EF). R9 (0x46C0EF) is d3d9proxy.cpp's hook, reported in cullHook.
// VRRP_N counts R1..R6; VRRP_ALL counts every site incl. R7 (the patch table of the MCP vr.status lists all of them), and
// patch[] has VRRP_ALL entries.
enum { VRRP_R1 = 0, VRRP_R2, VRRP_R3, VRRP_R4, VRRP_R5, VRRP_R6, VRRP_N, VRRP_R7 = VRRP_N, VRRP_ALL };
enum { VRPS_STOCK = 0, VRPS_OURS = 1, VRPS_FOREIGN = 2 };
// Fix sites (own table, armed with stereo after R1..R7): FL1 0x666156 call 0x665B3F (the per-flare update of the flare list
// 0x665FD7) -> flare thunk (FlareEyeFix). Other bytes there, a failed write or another writer turn off only that fix's
// gate; stereo arms and stays armed. fixPatch[] has VRFS_N entries (MCP vr.status stereo.fixPatches).
enum { VRFS_FL1 = 0, VRFS_N };
enum { VRCAP_SBS = 0, VRCAP_LEFT = 1, VRCAP_RIGHT = 2, VRCAP_HUD = 3 }; // vr.capture parts: the eye texture, the HUD target
struct VrStereoTiming {            // averages over the last published window (about 1 s)
    UINT frames;                   // eye loops with both copies in the window
    float tickHz;                  // game ticks per second in the window (frame stamp [0xAA75F0] delta / window seconds)
    float presentHz;               // real desktop Presents per second in the window
    float cpuQueueMs;              // R6 return -> R5 entry (record queue + the rest of the world window's vt[18])
    float cpuEye2Ms, cpuSeamMs, cpuEye1Ms, cpuCopyMs; // CPU (QPC) per part: eye 2 scene, seam, eye 1 scene, right copy + mirror
    bool gpuOk;                    // timestamp queries available and not disjoint in the window
    float gpuEye2Ms, gpuSeamMs, gpuEye1Ms, gpuCopyMs;  // GPU (D3DQUERYTYPE_TIMESTAMP) for the same parts
};
struct VrProjCheck {               // projection self-test (corners) or the asymmetry / round-trip check
    bool ran, ok;
    DWORD runs;                    // runs since the last arm (self-test: every change of fov / n / f; asymmetry: once)
    float maxErrXY, maxErrZ;       // self-test: worst |ndc - expected| for the frustum edges / near and far
    float tanL, tanR, sum, roundTripErr; // asymmetry: tangents of the engine's own eye-2 matrix, tanL + tanR, rebuild error
    float sep, conv;               // asymmetry: [0x90CDDC] / [0x90CDE0] as the engine's builder read them for that matrix
                                   // (the game's values on the arm frame); the expected sum is sep / conv
    char detail[96];
};
struct VrStereoStatus {
    VrGate gate;                   // static gate: known build, VRG_EX, kVrStereoSigs (evaluated once, first Present on the Ex device)
    bool gateDone;
    // per-fix gates (evaluated with the static gate): kVrPolySigs for PolyEyeFix, kVrRefrSigs for RefractEyeFix. A failed
    // one turns off only that restore (why = the first mismatching signature); stereo arms without it
    VrGate polyGate, refrGate;
    // the same for kVrFlareSigs (FlareEyeFix; also off when FL1 holds other bytes, a write of FL1 fails, another writer
    // changes FL1 while armed, or an eye-tail jump 0x657B87 / 0x6577F1 does not reach the 2D executor 0x660908), kVrProjSigs
    // (ProjEyeFix), kVrFadeSigs (FadeEyeFix) and kVrProbeSigs (the eye-difference probes)
    VrGate flareGate, projGate, fadeGate, probeGate;
    BYTE fixPatch[VRFS_N];         // VRPS_* per fix site at the last check (FL1)
    int state; char why[96];       // VRST_*; why = what keeps it from arming, or the reason of the last disarm
    bool latched;                  // BLOCKED after a thunk exception, a projection self-test failure or a failed patch
                                   // write: no arm attempt until a Present sees Stereo=0 (why = "stopped after ...")
    UINT arms, disarms;
    BYTE patch[VRRP_ALL];          // VRPS_* per site at the last check (R1..R7)
    // shared eye texture: 2W x H, left eye in x 0..W-1, right eye in x W..2W-1 (W x H = the back buffer). eyeW x eyeH is
    // one eye (W x H); the texture is 2 * eyeW wide
    bool eyeOk; UINT eyeW, eyeH; DWORD eyeFmt; DWORD eyeHandle; UINT eyeGen; HRESULT eyeHr;
    bool convOk;                   // CheckDeviceFormatConversion(back-buffer format -> eye format): the eye copies
    bool convBackOk;               // CheckDeviceFormatConversion(eye format -> back-buffer format): MirrorMode left / sbs
    bool stretchFromTex;           // D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES (MirrorMode left / sbs, vr.capture)
    bool stretchLinear;            // StretchRectFilterCaps has D3DPTFILTERCAPS_MINFLINEAR (sbs 2:1 filter; else POINT)
    UINT bbW, bbH; DWORD bbFmt; bool rtIsBb; // back buffer at arm time; RT0 == back buffer at Present
    // frames since the last arm
    DWORD loops;                   // eye loops of XGameWnd that ran the thunks
    DWORD fresh;                   // both eyes copied with this frame's R6 projections (eye texture valid)
    DWORD stale;                   // eye loop without this frame's R6 (copies skipped)
    DWORD copyFails;               // StretchRect failures
    DWORD p1Calls, p1World;        // R6 calls, R6 calls that wrote the eye projections (world camera, XGameWnd pass)
    DWORD p1Early;                 // R6 calls with the world camera and [0x99B5E4] == XGameWnd before this tick's Present
                                   // (update phase): refused by the phase gate
    DWORD validStamp;              // frame stamp [0xAA75F0] of the last fresh eye texture
    UINT childWindows;             // XGameWnd child windows at the last check (drawn after the eye copies, not in the eyes)
    // projection (R6) and separation (R10)
    float fov[VRFOV_N];            // left-eye half-angles in degrees as applied (the right eye mirrors left / right)
    float ipdMm, worldScale, sep;  // sep written to [0x90CDDC]
    float sepSaved; bool sepSavedOk; // [0x90CDDC] at the first arm (written back at disarm while it holds our value)
    float nearN, farF;             // n = 18 x cam+0x4C, f = cam+0x50
    float projL[16], projR[16];    // last matrices written to 0x99B590 (left, eye 2) and 0x99B550 (right, eye 1)
    VrProjCheck selfTest, asym;
    // culling fov: the last value applied to a world pass, by R9 (0x46C0EF, gameplay camera modes) or by R7 (the world-pass
    // thunk, passes without the 0x46C0EF call: Cutscene camera mode, no camera item, R9 not installed); cullCalls counts
    // both (one per XGameWnd world pass while armed). cullAspect = the aspect it used (min of the mono projection's
    // aspect, which is XD W / H when byte cam+0x6D != 0 and 1.0 otherwise, and XD W / H); cullClamped = the 2.8 rad cap
    // bound (the eye edges can lose objects)
    bool cullHook; char cullWhy[64]; float cullInDeg, cullOutDeg; DWORD cullCalls;
    float cullMarginDeg, cullAspect; BYTE cullCam6D; bool cullClamped;
    // R7 world pass (0x46C248 -> 0x621A50, XGameWnd's world camera only): passCalls = thunk entries while armed;
    // passWidened = passes whose camera fov sat below the culling fov (the fov and projection distance set through the
    // engine's setter 0x65F961 for the build, culling and record queue, then put back); passChanged = passes whose camera
    // fields differed from what the setter wrote when the build returned (left as found); passModeId = the camera
    // handler's mode id at the last widened pass (0x44110003 Cutscene; 0 = no camera item); passInDeg / passOutDeg = that
    // pass's camera fov and culling fov
    DWORD passCalls, passWidened, passChanged, passModeId;
    float passInDeg, passOutDeg;
    // desktop mirror
    UINT mirrorMode, mirrorFps;    // as applied
    DWORD presented, skipped;      // real desktop Presents / skipped ones while armed
    DWORD menuForced;              // Presents made because the GPigMAN menu is open (the menu always shows live)
    DWORD stateForced;             // Presents made because CheckDeviceState did not answer S_OK / occluded / mode changed
    DWORD sizeForced;              // Presents made because the game window's client size changed since the last real one
    DWORD fenceWaits, fenceTimeouts; // frame fence of skipped Presents
    DWORD composeFails;            // left / sbs composition failures
    DWORD composeStale;            // left / sbs compositions from the last valid eyes on a frame without fresh eyes
    char mirrorWhy[96];            // why the mode in use differs from MirrorMode ("" = as set)
    VrStereoTiming timing;
    // logs: glow count at eye 2 / restored for eye 1, glow composite flag (XGameWnd+0x278) set at the seam (cleared there),
    // frames where eye 2 composited a glow and nothing is left for eye 1 to render one, noise overlay frames,
    // fade-previous-frame clear mode (byte XGameWnd+0x7B <= 0x7F), EndFrame colour-filter values [0x99B5D0..0x99B5D8]
    DWORD glowFrames, glowRestored; DWORD glowFlagAtSeam, glowMissed; DWORD noiseFrames; UINT noiseMode; DWORD fadeFrames;
    // immediate-polygon list (PolyEyeFix): frames with a list count of 1..0x400 at eye 2 (header saved), restores at the
    // seam, frames with a count other than 0 at the seam (something appended after eye 2's flush: restore skipped);
    // refraction (RefractEyeFix): frames with a refraction count at eye 2, restores at the seam
    DWORD polyFrames, polyRestored, polyMissed; DWORD refrFrames, refrRestored;
    // seams whose cached sampler-0 MAG / MIN / MIP filter (0xAA52EC / F0 / F4) read POINT (1) before the seam's state reset
    // (eye 2's 2D command list leaves its last texture filter; the reset puts eye 1 back on the engine defaults, LINEAR)
    DWORD seamPointFilter;
    // FlareEyeFix: flareMode = FlaresInVR at the last eye loop (VRFL_*); flareCalls = FL1 thunk calls (one per in-use flare
    // per window pass); flareOff = engine updates skipped with FlaresInVR=off; flareElems = flares whose quads got eye words;
    // flareRects = quad records moved at R5 (sum over loops); flareFrames = eye loops that moved quads; flareMismatch =
    // flares left as the engine drew them because their records did not match their components or the mono projection
    // (more than 3 px off); flareMissed = record words that held another value than ours at a write (left as found);
    // flareOddRec = flares whose call appended a record of an unknown type or more than 10 quads (left as found);
    // flareCap = flares left as found because the frame's store (96 quads) or the window's chunk table (16) is full;
    // flareStale = flares left at the engine's words because this render has no usable eye data (no R6 of this render,
    // a view matrix that is not rigid, a light at the eye plane, a singular mono map)
    UINT flareMode;
    DWORD flareCalls, flareOff, flareElems, flareRects, flareFrames, flareMismatch, flareMissed, flareOddRec, flareCap,
        flareStale;
    // ProjEyeFix: loops with wnd+0x70 bit 0x80000 and a projector count at eye 2 (saved), restores at the seam
    DWORD projFrames, projRestored;
    // FadeEyeFix: left-eye clears at R5; loops where vt[17] made no colour clear because wnd+0x70 bit 1 is clear (the
    // fade-previous-frame mode counts in fadeFrames)
    DWORD fadeCleared, noClearFrames;
    // probes (counters only): loops with records pending in the display's dynamic batch [[XD+0xFC]+0x10] before eye 2's
    // scene and the largest such count; loops with screen-rect / quad records (types 4, 5, 6) in XGameWnd's 2D list that are
    // not flare quads of this frame's store and the largest such count, the record types seen (bit n = type n); loops with
    // a blur overlay ([XD+0x80] == 1 and wnd+0x74 bit 0x1 or 0x8) and those whose UV transform wnd+0xE8..+0x104 is not
    // the identity (0, 0, 1, 1, 0, 0, 1, 1)
    DWORD batchAtEye2, batchMax;
    DWORD twoDOther, twoDOtherMax, twoDTypes;
    DWORD blurFrames, blurUvNonId;
    bool filterOk; float filter[3];
    bool faulted; char faultWhere[48]; // an exception inside a thunk's own code: stereo disarms at the next Present (latched)
};

// ============================================================================================
// Tick timing (owner: gpig_vr_d3d9.cpp; Ex device, any Stereo value). QPC around the game's update (XApp vt[23] 0x458D10)
// and render (vt[24] 0x60AF4F) through the app vtable slots 0x6F8718 / 0x6F871C (gate TICK), the real Present, the rest of
// the proxy's Present hook, the D2 MANAGED -> DEFAULT texture creates, Release calls on remapped textures and the D3
// LockRect / UnlockRect hooks; device thread only. VrHook_Present publishes a window about once per second.
// ============================================================================================
enum { VRTK_UPDATE = 0, // app vt[23]: game update (every call; ticks = calls from the tick body 0x6141F3)
       VRTK_RENDER,     // app vt[24]: render (XD vt[11], the window walk 0x638FD0, XD vt[12]: every draw of the frame)
       VRTK_PRESENT,    // the runtime's Present (desktop Presents only; MirrorMode=off / MirrorFps skips are not in it)
       VRTK_PROXY,      // the proxy's Present hook without the runtime's Present (share service, mirror window, stereo
                        // state machine and eye texture, Present-skip fence, size switch)
       VRTK_TEXCREATE,  // D2 CreateTexture MANAGED -> DEFAULT (the whole remap path, upload textures included)
       VRTK_TEXRELEASE, // Release of a remapped texture (finalReleases counts those that destroyed it)
       VRTK_LOCK,       // D3 LockRect hook (every texture of a hooked vtable)
       VRTK_UNLOCK,     // D3 UnlockRect hook (same; the UpdateTexture after a loader fill included)
       VRTK_N };
struct VrTickPart { float callsPerSec, msPerSec, msPerCall, callsPerTick, msPerTick; };
// Lock attribution window (owner: gpig_vr_d3d9.cpp; published with the tick window, about once per second).
//   site[]: the texture locks of the D3 hook by return address, top VRLK_SITES by ms per second; first* = the first lock
//           of a remapped texture after its create (the loader's level 0)
//   creator[]: remapped-texture creates by creator, top VRLK_CREATORS by creates per second. caller = the return address
//           of the loader call (EXTexture vt[7] 0x6B5411): 0x6B590D Animate, 0x6B5755 Bind, 0x658DAC SetFrame (next =
//           its caller: 0x45A967 = the animscript event SetTextureAnimFrame), 0x658DDC SetImage; for other MANAGED creates
//           and loader creates without a readable frame, the create's own return address (next 0). locks / lockMs = the
//           locks of that creator's textures; the description is the creator's last texture (frames / fps from the
//           image header, obj = the EXTexture)
//   level*: locks of remapped textures by mip level
//   tickFirst*: the first texture lock of each tick (update phase) vs the rest (needs the tick hooks)
//   upload*: UpdateTexture after a loader fill (upload mode); the counts below are for the window
enum { VRLK_SITES = 8, VRLK_CREATORS = 8, VRLK_LEVELS = 10 };
struct VrLockSiteStat { DWORD ret; float perSec, msPerCall, msPerSec, maxMs, firstPerSec, firstMsPerCall; };
struct VrLockCreatorStat {
    DWORD caller, next; float createsPerSec, createMsPerCall, locksPerSec, lockMsPerSec, firstLockMsPerCall, finalsPerSec;
    DWORD fmt; UINT w, h, levels; BYTE frames, fps; DWORD obj;
};
struct VrLockWindow {
    UINT mode; bool modeOk; char modeWhy[96]; // mode of the last loader create; modeOk = loader gate; why not
    VrLockSiteStat site[VRLK_SITES]; int nSite;
    VrLockCreatorStat creator[VRLK_CREATORS]; int nCreator;
    float levelPerSec[VRLK_LEVELS], levelMsPerCall[VRLK_LEVELS];
    float tickFirstPerSec, tickFirstMsPerCall, tickRestMsPerCall;
    float uploadsPerSec, uploadMsPerCall;
    DWORD uploadFails, oneShots, fallbacks, lateRefused, discards, attribMiss;
    UINT poolEntries, poolBusy; DWORD poolBytes;
};
struct VrTickStatus {
    bool hooked; char why[96];     // update / render hooks in the app vtable; why not ("" when hooked)
    bool releaseHooked;            // the Release hook sits in every shimmed texture vtable
    UINT windows;                  // windows published since the first Present on the Ex device
    float windowS;                 // length of the last window (seconds)
    UINT ticks;                    // ticks in the window (update calls from the tick body)
    float tickHz, tickMs;          // ticks per second, 1000 / tickHz
    float otherMsPerTick;          // tickMs minus update, render, Present and proxy Present ms per tick (limiter spin,
                                   // the game's Present wrapper and the overlay's Present hook)
    bool rateOk; int rateFloor, rateCeil, rate; // limiter [0x90C28C] / [0x90C290] / [0x90C294] at the publish
    DWORD finalReleases;           // remapped-texture Releases that returned 0 (texture destroyed) in the window
    VrTickPart part[VRTK_N];
    VrLockWindow lock;             // lock attribution of the same window
};

// ============================================================================================
// VR mode (owner: gpig_vr_core.cpp; device thread, published on change). One headset stint runs Enter VR -> STARTING
// (bring-up; the eye size is requested once the runtime reports it) -> SIZING (the size switch runs) -> READY (the
// session may begin) -> RUNNING / PAUSED (the runtime's STOPPING: headset off, dashboard) -> EXITING (Exit VR or an end)
// -> RESTORING (back to the game size) -> OFF. RETRY: after a lost session a new bring-up starts in 3 s (at most 3 times).
// ============================================================================================
enum { VRMODE_OFF = 0, VRMODE_STARTING, VRMODE_SIZING, VRMODE_READY, VRMODE_RUNNING, VRMODE_PAUSED, VRMODE_RETRY,
       VRMODE_EXITING, VRMODE_RESTORING, VRMODE_COUNT };
struct VrModeStatus {            // owner gpig_vr_core.cpp (device thread)
    int state; char why[160]; DWORD stateTick;   // why = refusal / failure / end reason of the last stint
    UINT enters, exits, fails, retries;
    bool lockedByVr; UINT targetW, targetH; UINT viewSerial;
    bool rateSet; int rateSaved, rateOurs; bool rateRestorePending; // [0x90C290]
    bool autoDone; char autoWhy[96];
};
// VR limiter (owner: gpig_vr_loop.cpp; device thread, published about once per second). Counters since launch; the ms
// values are averages per VR frame over the last window. gate = the F1 gate (evaluated once, at the first Enter VR or
// Settings draw); armed = 0x6142FF calls the VR limiter.
struct VrLoopStatus {            // owner gpig_vr_loop.cpp (device thread)
    VrGate gate; bool gateDone; bool armed;
    DWORD vrFrames, stockFrames;
    int rate; float hmdHz, deltaMinMs, deltaMaxMs; DWORD halfRate, rateClamped;
    float waitMs, updateMs, presentMs, renderMs, eyeWaitMs, submitMs, frameMs;
    DWORD eyeTimeouts, eyesMissing, mirrorBusy, focusSwallowed;
    bool faulted; char faultWhere[48];
};
// Head pose on the world camera (owner: gpig_vr_render.cpp; device thread, published with g_vr.stereo). headPos /
// headFwd: game axes (x right, y up, z forward) relative to the recentre point; boomYawDeg = the base yaw at the last pose
// write (the game camera's yaw, or B while Mooch steering owns the view: boomMooch, or B of first person: boomFpKind).
struct VrViewStatus {            // owner gpig_vr_render.cpp (device thread)
    bool active; DWORD latches, latchFails, poseWrites, poseChanged;
    float rawP[3], rawQ[4];                      // last latched head (the session's app space, VrXrStatus.space)
    float headPos[3], headFwd[3], boomYawDeg, worldScale, ipdMm, sep;
    float fovDeg[2][4]; float cantDeg;           // per eye l r u d (degrees, OpenXR signs)
    UINT recentres; bool recentrePending; float yaw0Deg, p0[3];
    bool boomMooch;                              // the last pose write used the Mooch view (VrMoochView)
    int boomFpKind;                              // VRFV_* of the last pose write (VRFV_NONE = not the first-person view)
};

// Mooch steering (owner: gpig_vr_mooch.cpp; device thread, published at most 10 times per second and on a state change).
// Angles in degrees; climb positive. task* = Mooch's flight task (+0x2C heading target, +0x30 heading, -(+0x34) climb
// target, -(+0x38) climb, +0x24 speed target); rig* = the camera handler h (-h+0x8B4 yaw, h+0x8B8 pitch, -h+0x190C latched
// yaw, h+0x91C turn target, h+0x920 pitch rate, h+0x8E0 / +0x8E4 limits).
enum { VRMO_OFF = 0, VRMO_WAIT, VRMO_ACTIVE, VRMO_HOLD, VRMO_RELEASING, VRMO_COUNT };
struct VrMoochStatus {
    int state; char why[96];                     // VRMO_*; why = the gate that holds WAIT / OFF, the release reason
    bool gateDone, gateOk; char gateWhy[96]; UINT sigs; // signature gate (evaluated once)
    UINT steer, view, shape, chaseYaw;           // as applied (VRMS_* / VRMV_* / VRMP_* / VRMY_*)
    bool isMooch; DWORD flyModeId, camModeId, scheme; // Mooch controlled, his controller mode id, camera mode id, pad+0x278C
    bool engaged, headOk; float headYawDeg, headPitchDeg, yawWeight;
    float bodyYawDeg, psiDeg, psiCDeg, phiDeg, pbDeg, lastAddedDeg; // B, heading target, clamped heading, climb target
    DWORD task; bool taskVtOk; float taskHdgTgtDeg, taskHdgDeg, taskPitchTgtDeg, taskPitchDeg, taskSpeedTgt;
    bool rigOk; float rigYawDeg, rigPitchDeg, rigLatchYawDeg, rigTurn91C, rigRate920, rigLimDeg[2];
    bool cursorOk; BYTE cursorPinned; float cursorRaw[2], cursorAtLaunch[2]; // pad+0x27A4, pad+0x1FCC / +0x1FD0
    int mouseDx, mouseDy; DWORD mouseTicks;
    float chaseD, chaseRaiseDeg, chaseParallaxMaxDeg, chaseParallaxDeg, chaseLeanRefY, chaseLean[3], chaseEye[3];
    float depressionDeg;                         // MoochView=rig: the measured depression added to the head pitch
    bool relPending; DWORD relMs; UINT relXd[2], relStable; int relCentred[2];
    DWORD flights, activeTicks, writes, taskSkips, turnClamped, headLost, releases, waits;
    bool faulted; char faultWhere[48];           // an exception in a game access: steering off until the next Enter VR
};

// First-person Darwin (owner: gpig_vr_fp.cpp; main thread: the TICK and the Present step publish at most 10 times per
// second and at once on a state change). States: OFF (FirstPerson=0, VR not running, gate refused, after an exception),
// ACTIVE (the eye at Darwin's head, stance rules on), BUSY (no locomotion function active for 3 Presents, e.g. a box open:
// the anchor holds at the root, B frozen), FROZEN (Pause / menus: the last anchor, the live head), BOOM (climb, ledge,
// grapple, death, RDV, a camera mode outside the gameplay set), CUTSCENE (cutscene flow or a scripted camera shot),
// LOADING (loading, teleport, zone wait, no Darwin), MOOCH (the Mooch steering runs or Mooch is controlled). BOOM /
// CUTSCENE / LOADING / MOOCH leave the view to the head-on-boom camera (or the Mooch view).
enum { VRFS_OFF = 0, VRFS_ACTIVE, VRFS_BUSY, VRFS_FROZEN, VRFS_BOOM, VRFS_CUTSCENE, VRFS_LOADING, VRFS_MOOCH, VRFS_COUNT };
enum { VRFV_NONE = 0, VRFV_FP, VRFV_BUSY, VRFV_FROZEN, VRFV_COUNT }; // the view VrFpView hands to H1
// Darwin's motor functions the unit tracks (by exact vtable): FP-capable MOVE .. STAIR, boom CLIMB .. GRAPPLE, DEATH, RDV
enum { VRFN_MOVE = 0, VRFN_DASH, VRFN_CSTAND, VRFN_STRAFE, VRFN_IDLE, VRFN_JUMP, VRFN_FALL, VRFN_JETPACK, VRFN_STAIR,
       VRFN_CLIMB, VRFN_LEDGE, VRFN_GRAPPLE, VRFN_DEATH, VRFN_RDV, VRFN_COUNT };
struct VrFpStatus {
    int state; char why[96];                     // VRFS_*; why = the reason of a fallback / OFF
    bool gateDone, gateOk; char gateWhy[96]; UINT sigs; // signature gate (evaluated once)
    bool faulted; char faultWhere[48]; DWORD faults; // an exception: off until the next Enter VR (or FirstPerson off / on)
    UINT method, eyeSource, moveDir, hide, foursMode, stayStopped; // as applied (VRFM_* / VRFE_* / VRFD_* / VRFH_* /
                                                                   // VRF4_* / VRFT_*)
    bool stopGateOk; char stopGateWhy[96]; UINT stopSigs; // the stop hold's own signature rows (a mismatch turns off only
                                                          // FpFoursStayStopped=stop)
    // Darwin
    DWORD darwin, h, fn[VRFN_COUNT], fnMode[VRFN_COUNT], activeMask, camModeId, ctlModeId;
    // stance (TICK): the gate, the wanted stance, GPigMove / GPigDash modes, the Move task, the rules' counters
    bool stanceOk; char stanceWhy[96]; bool wantFours;
    DWORD moveModeId, dashModeId; bool blocked, boost, postBoost; float stick, throttle, timer;
    DWORD timerClamps, standUps, standRefused, foursWrites, sprintHolds, presses, postBoosts, tunableWrites;
    bool tunablesHeld;
    // stay stopped on all fours: the stop hold active (GPigMove held in SprintToIdle), why it is not, holds
    // started, clip-end bytes cleared / put back; Sprint grace refreshes at zero stick (run); toggles cleared by a boost
    bool stopHeld; char stopWhy[64]; DWORD stopHolds, stopClears, stopRestores, stillHolds, boostClears;
    // eye (Present): targets of FpEyeSource, the eased height / forward, the root height (raw / filtered), the anchor; the
    // collision casts (TICK): runs, hits per segment (ceiling, forward, lean), free lengths (-1 = no hit)
    bool eyeLow; float targetH, targetF, height, forward, rootY, filtY, anchor[3]; DWORD anchorJumps;
    bool castsOk; char castWhy[96]; DWORD castRuns, castHits[3], castFaults; float free[3];
    // yaw (degrees): B, the head relative to the recentre yaw; adoptions of engine yaw jumps
    bool headOk; float bodyYawDeg, headYawDeg, headPitchDeg; DWORD adopts, mouseTicks;
    // rig writes, CA_Highlight skips, the rig shrink (ProxyCamDistVrOverride)
    DWORD rigWrites, highlightSkips; bool shrinkOn; float shrinkM; char shrinkWhy[64];
    // hide list of this Present (Darwin, gadget items, Mooch), the passes that hid, words changed by the game in between
    UINT hideN; bool hideDarwin, hideMooch; UINT hideGadgets, hideVtN; DWORD hideVt[8], hideApplied, hideChanged;
    bool hideCond; UINT hideItemN; DWORD hideItem[8], hideJoint[8]; // Darwin's entry conditional (visible body); the
                                                                     // listed items with their joint id (0 = not a gadget)
    // blink, the view handed to H1
    bool blinkOn; DWORD blinks; char blinkWhy[48];
    int viewKind; DWORD views; float eye[3];
};

// Darwin's visible body (owner: gpig_vr_body.cpp; main thread: published at most 10 times per second and at once on a state
// change). States: OFF (VR not running and no flat test, nothing asked for or FirstPerson=0, gate refused, after an
// exception), IDLE (VR runs with a body mode or FpShadow=auto, first person does not own the view), ACTIVE (first person
// owns the view: this Present's plan decides), FLAT (FpBodyFlatTest=1 with VR not running). Parts: mask (the per-pass
// mesh mask), edit (the bone collapse and O1), shadow (the slot-12 wrap; refused with the mask part), flat (the flat
// test's write point W2). Sites (VRPS_*): O1 0x65782A, SH 0x6F925C, W2 0x53428E.
// Darwin's hide-list entry (VRBD_*): none = FpHide=none; uncond = hidden for the pass (the body off, all fours with a
// headless body); cond = drawn, hidden only on a pass whose mask the engine rebuilds.
enum { VRBS_OFF = 0, VRBS_IDLE, VRBS_ACTIVE, VRBS_FLAT, VRBS_COUNT };
enum { VRBP_MASK = 0, VRBP_EDIT, VRBP_SHADOW, VRBP_FLAT, VRBP_N };
enum { VRBSITE_O1 = 0, VRBSITE_SH, VRBSITE_W2, VRBSITE_N };
enum { VRBD_NONE = 0, VRBD_UNCOND, VRBD_COND };
struct VrBodyStatus {
    int state; char why[96];                     // VRBS_*; why = what keeps the mode off / the fallback
    bool gateDone, gateOk; char gateWhy[96]; UINT sigs; // core signature gate (evaluated once)
    VrGate part[VRBP_N]; BYTE site[VRBSITE_N];   // part gates; site states VRPS_*
    UINT mode, wanted, shadow;                   // effective FpBody (VRFB_*), FpBody asked for, FpShadow (VRFSH_*)
    // model: Darwin, renderer, instance (main pass), geometry; joint bones (VBJ order: 7C, 09, 2F, 7B, 2E, 2A; 0xFF = none)
    DWORD darwin, renderer, instance, geo; UINT bones; bool modelOk; char modelWhy[96];
    BYTE jointBone[6]; DWORD subHead, subArmR, subArmL; BYTE neck; bool headOk; DWORD segHash[6];
    BYTE passEnable, buildPass, cpuSegs; bool skinDraw; // renderer +0x0F; 12 = shadow pre-pass, 18 = world pass; bit k =
                                                         // CPU-skinned segment k; [0x90E90E] == 1
    // this frame
    int entry; BYTE maskBits; DWORD editSet[2]; bool shadowWant, fours; float eyeForward; UINT gadgetsShown;
    BYTE dbgMask, dbgBone;                       // dbgBone 0xFF = off
    // counters (since launch)
    DWORD maskPasses, maskWipes, maskFallbacks, maskSkips;
    DWORD editWrites, editRestores, o1Wraps, changedOnRestore, editSkips; char editSkipWhy[48];
    DWORD backstopRestores;
    DWORD shadowPasses, shadowMasked, shadowGadgets, shadowWipes;
    bool flatOn; DWORD flatMaskWrites, flatEditWrites; char flatWhy[64];
    bool faulted; char faultWhere[48]; DWORD faults;
};

// ============================================================================================
// HUD panel (owner: gpig_vr_hud.cpp; device thread, published at changes and about once per second). Sites: U1 = the
// window walker's callback imm32 at 0x638FF1 (XHUDWnd binds the HUD target, back-buffer windows draw on the back buffer),
// U2 = the live display vtable's EndFrame slot (XDisplay 0x6F84FC: unbind, desktop composite, fade / filter on the
// target), U3 = device SetRenderState (vtable slot 57: separate-alpha forcing while bound; installed once, a forwarder
// otherwise).
// ============================================================================================
enum { VRHS_OFF = 0, VRHS_ARMED, VRHS_BLOCKED };
enum { VRHU_U1 = 0, VRHU_U2, VRHU_U3, VRHU_U4, VRHU_U5, VRHU_U6, VRHU_N }; // U4..U6: the eye markers (all-or-none each)
// Eye marker diagnostics: the latest event per (widget, kind). kind 1 = position note (why: 0 projected, 1 reticle
// direction, 2 dropped without a projection, 3 not recording, 4 nested, 5 table full, 6 no screen size); kind 2 =
// dispatch of a widget with a position functor (why: 0 captured, 1 no eye layer, 2 outside the HUD pass, 3 inside a
// captured widget, 4 no fresh record, 5 odd list or no room)
enum { VR_MKDIAG_N = 48 };
struct VrHudMkDiag { DWORD w, vt, fn, n, stamp; float out[2]; BYTE kind, why; };
struct VrHudStatus {
    int state; char why[128]; bool latched;       // VRHS_*; blocked: latched until Panels goes 0 -> 1 or a new session
    bool gateDone, gateOk, fadeOk, filterOk; char gateWhy[96]; UINT sigs;
    int site[VRHU_N];                             // VRPS_*
    bool flat;                                    // armed by PanelFlatTest (no headset session)
    UINT rtW, rtH, rtGen; DWORD rtHandle; long rtHr;
    DWORD binds, frames, backAfter2d, rtNotBb, orphanBinds, writeClosed, unclassified, alphaForced;
    DWORD lastUnclassifiedVt;
    float fadeA, fadeRgb[3]; DWORD fadeRtApplied, fadeEyesApplied;
    float filter[3]; bool filterOn; DWORD filterRtApplied, filterEyesApplied;
    DWORD queryTimeouts; float queryWaitMsMax;
    bool shown;                                   // the last XR frame sent the HUD quad
    // eye markers (HudMarkersInEyes): gate, why the layer is off this frame, counters
    bool mkGateOk; char mkGateWhy[96]; char mkWhy[96];
    DWORD mkRecords, mkInfRecords, mkOverflow, mkDeferred, mkDrawn, mkNoGeom, mkComposites, mkEyeLost;
    UINT mkLastN;                                 // markers drawn into the eyes in the last frame
    float mkRectPpt[2];                           // the scan box's HUD projection pixels per view tangent (last measured)
    VrHudMkDiag mkDiag[VR_MKDIAG_N];
    bool faulted; char faultWhere[48];
};

// ============================================================================================
// OpenXR session (owner: gpig_vr_xr.cpp). Phases: OFF -> BRINGUP (bring-up thread) -> SESSION (the device thread owns
// every session object) -> TEARDOWN (teardown thread) -> OFF, or FAILED with why. The bring-up and teardown threads
// publish g_vr.xr under VrLock with one copy per step; in SESSION the device thread publishes it (state changes at once,
// counters about once per second). Other threads read it through VrSnapshot. A probe and a session never overlap.
// ============================================================================================
enum { VRXP_OFF = 0, VRXP_BRINGUP, VRXP_SESSION, VRXP_TEARDOWN, VRXP_FAILED };
enum { VRXL_SINGLE = 0,           // one swapchain 2W x H; the left view uses x 0..W-1, the right view x W..2W-1
       VRXL_SPLIT = 1 };          // one swapchain W x H per view (when the runtime refuses the 2W x H swapchain)
enum { VRXF_N = 16 };             // swapchain formats kept for the status
// The app space: VRXS_LOCAL or VRXS_STAGE (VrXrStatus.space). Poses are in it (x right, y up, -z forward); q = x, y, z, w.
enum { VRXS_LOCAL = 0, VRXS_STAGE = 1 };
struct VrXrPose { float q[4]; float p[3]; };
struct VrXrFov { float l, r, u, d; };        // radians, OpenXR signs (l and d negative for a centred eye)
struct VrXrViews {
    bool ok;                      // xrLocateViews succeeded and both orientations are valid
    bool posOk;                   // both positions valid (pose[i].p is not read otherwise)
    bool tracked;                 // orientations and positions actively tracked
    long long time;               // XrTime the views were located for (ns)
    VrXrPose pose[2];             // 0 = left eye, 1 = right eye (PRIMARY_STEREO view order)
    VrXrFov fov[2];
};
struct VrXrFrame {
    bool ok;                      // xrWaitFrame succeeded
    bool shouldRender;            // XrFrameState::shouldRender
    long long displayTime;        // XrFrameState::predictedDisplayTime (ns)
    long long period;             // XrFrameState::predictedDisplayPeriod (ns)
    UINT frame;                   // frames waited since the last xrBeginSession
};
// One panel source of an XR frame (a shared D3D9 render target, premultiplied alpha). show = the quad is sent this frame;
// fresh = the target holds this frame's picture and its GPU work is done (copied into the panel swapchain); show without
// fresh = the last released image is sent again.
struct VrXrPanelIn {
    bool show, fresh;
    DWORD handle; UINT gen; UINT w, h; // shared handle, generation, size of the target (A8R8G8B8)
    UINT lock;                    // VRPL_*
    float dist, width, down;      // metres
    UINT recentreSerial;          // + 1 per recentre request: world-locked panels are placed again
};
struct VrXrSubmitIn {
    bool eyes;                    // the eye texture holds this frame's pair, rendered with views; its GPU work is done
    DWORD handle;                 // shared handle of the eye texture (g_vr.stereo.eyeHandle)
    UINT gen;                     // eye texture generation (g_vr.stereo.eyeGen): another value = another texture
    UINT eyeW, eyeH;              // one eye; the texture is 2 * eyeW x eyeH, A8R8G8B8 (DXGI_FORMAT_B8G8R8A8_UNORM)
    VrXrViews views;              // the views the pair is rendered with (this frame's late latch)
    // Panels (filled by F1 after the eye wait; zero = no panel, the frame is projection-only as before the panels)
    bool renderRan;               // the game's render ran in this XR frame
    VrXrViews head;               // F1's early views of this frame (the head pose for world-locked placement)
    VrXrPanelIn hud;              // the HUD target (gpig_vr_hud.cpp VrHudPanelState)
    UINT projHoldMs;              // [VR] ProjHoldMs at this frame
};
struct VrXrStatus {
    int phase;                    // VRXP_*
    int xrState;                  // XrSessionState of the last state event (0 = none yet)
    bool running;                 // between xrBeginSession and xrEndSession
    bool readyHeld;               // READY seen; xrBeginSession waits for VrXrPoll(allowBegin = true)
    bool exitRequested;           // VrXrRequestExit ran for this session
    bool lost;                    // ended by LOSS_PENDING, INSTANCE_LOSS_PENDING or a *_LOST result
    bool faulted;                 // an exception inside a runtime / D3D11 call: no further call, objects left alive
    char stage[48];               // bring-up / teardown step in flight, or the last one
    char why[160];                // failure or end reason ("" = none)
    UINT attempts;                // bring-ups started since launch
    DWORD startTick, handoverTick;
    // runtime and instance
    int sel;                      // VRR_* that picked the manifest
    char selWhy[96];
    char manifest[MAX_PATH], library[MAX_PATH]; // display copies (UTF-8)
    char runtimeName[128];
    unsigned long long runtimeVersion, apiVersion;
    bool extViewsChange, extPerfCounter;        // enabled on this instance
    char systemName[128];
    UINT maxSwapW, maxSwapH, maxLayers;
    bool posTracking;
    bool hmdWait; UINT hmdTries;  // xrGetSystem answers FORM_FACTOR_UNAVAILABLE: retried every 2 s
    // PRIMARY_STEREO views: the larger of the two views
    bool sizeKnown; UINT recW, recH, maxW, maxH;
    UINT viewSerial;              // + 1 per published set (bring-up, XR_EXT_view_configuration_views_change event)
    // D3D11 device of the session (the D3D9 adapter = the runtime's adapter)
    LUID luid; UINT d3d11Level, minLevel; char d3d11Adapter[128];
    // swapchain
    int nFormats; long long formats[VRXF_N]; long long format; bool srgb;
    UINT blendMode;               // XrEnvironmentBlendMode passed to xrEndFrame
    int layout;                   // VRXL_*
    UINT swapW, swapH, swapImages, swapCreates;
    // App space (VRXS_*): LOCAL, or STAGE when [VR] Space asks for it or LOCAL is tilted against STAGE (level check:
    // xrLocateSpace(LOCAL in STAGE) at the first frame after each xrBeginSession and after a change event of either space,
    // at or after its changeTime). spaceWhy = why this space; spaceProblem = the image may be tilted (Space=local with a
    // tilted LOCAL, Space=stage without a STAGE space). localTiltDeg = angle between LOCAL's +Y and STAGE's +Y at the last
    // check (-1 = none yet).
    int space; char spaceWhy[128]; bool spaceProblem;
    bool stageListed, stageOk;    // xrEnumerateReferenceSpaces lists STAGE; the STAGE space exists
    float localTiltDeg; UINT levelChecks, spaceSwitches;
    // App space changes: + 1 per XrEventDataReferenceSpaceChangePending of the app space's type, per LOCAL change event
    // while STAGE is the app space (a system recentre) and per switch of the app space; spaceChangeTime = the time from
    // which located views reflect it (gpig_vr_render.cpp recentres there)
    UINT spaceSerial; long long spaceChangeTime;
    // frame loop since the session began (device thread)
    DWORD waits, begins, discarded, ends, layersNew, layersHeld, layersNone, copyFails, openFails, imageTimeouts;
    DWORD frameErrors, eventsLost;
    // averages over the last published window (about 1 s)
    float hmdHz, waitMs, copyFenceMs, submitMs, predictMs;
    long long lastDisplayTime;
    // HUD panel (quad layer): VIEW space for HudLock=head (viewWhy when it is missing: head lock falls back to world)
    bool viewOk; char viewWhy[96];
    bool hudFailed; char hudWhy[128];   // the HUD swapchain refused / stuck: no HUD quad until the size changes
    bool panelsLatched; char panelsWhy[128]; // xrEndFrame refused frames with the HUD quad twice in a row: off this session
    UINT hudSwapW, hudSwapH, hudSwapImages, hudSwapCreates;
    DWORD hudCopies, hudOpenFails, hudLayers, hudHeldLayers, hudPlacements, projOmitted, endFailsWithPanels;
    int hudLockNow;               // VRPL_* of the last sent HUD quad (-1 = none yet)
    float hudYawDeg;              // world lock: the placement yaw
};

// ============================================================================================
// The shared state (owner: gpig_vr_core.cpp). Writers hold VrLock() for multi-field updates; readers on other threads use
// VrSnapshot. VrLock is held for plain memory copies only: never across a VrLog / Log call, a D3D9 / D3D11 / DXGI / OpenXR
// call, LoadLibrary, Sleep, a wait or another lock. Slow work (the VirtualQuery walk, each probe step) builds its result in
// a local copy and publishes it under the lock with one copy. g_vr.share follows its own protocol (above), never VrLock.
// ============================================================================================
struct GPVrState {
    VrConfig cfg;
    VrGate gate[VRG_COUNT];
    VrD3d9Status d3d;
    VrSizeStatus size;
    VrVaStatus va;
    VrProbeStatus probe;
    VrShareSlot share;
    VrStereoStatus stereo;         // owner: gpig_vr_render.cpp
    VrTickStatus tick;             // owner: gpig_vr_d3d9.cpp
    VrXrStatus xr;                 // owner: gpig_vr_xr.cpp
    VrModeStatus mode;             // owner: gpig_vr_core.cpp
    VrLoopStatus loop;             // owner: gpig_vr_loop.cpp
    VrViewStatus view;             // owner: gpig_vr_render.cpp
    VrMoochStatus mooch;           // owner: gpig_vr_mooch.cpp
    VrFpStatus fp;                 // owner: gpig_vr_fp.cpp
    VrBodyStatus body;             // owner: gpig_vr_body.cpp
    VrHudStatus hud;               // owner: gpig_vr_hud.cpp
};
extern GPVrState g_vr;
static inline bool VrExDeviceActive() { return g_vr.cfg.enabled && g_vr.d3d.exDevice && !g_vr.d3d.deviceDead; }
static inline bool VrStereoArmed() { return g_vr.stereo.state == VRST_ARMED; }

// ---- gpig_vr_core.cpp ----
void VrCoreReadIni(const wchar_t* ini);       // d3d9proxy.cpp InitPathsAndConfig (DllMain): keys -> g_vr.cfg, lock init; no log
void VrCoreLogConfig();                       // DllMain after the proxy's version line: one "vr: ..." line, only with Enabled=1
void VrCoreOnDeviceReady();                   // d3d9proxy.cpp OnDeviceReady (main thread, once): the startup probe (Mode=Probe)
// VR log line (fmt is a literal; game / runtime strings go through "%s"): gforce_fix.log through Log() always, plus the MCP
// log.tail ring (GPRpcOnLogLine) while the overlay is active. Opens the file per call: nothing per frame, nothing per
// resource below [VR] Log=2. Any thread; never while holding VrLock.
void VrLog(const char* fmt, ...);
void VrLock();
void VrUnlock();
void VrSnapshot(GPVrState* out);              // any thread: copy of g_vr under the lock
void VrVaSampleNow(VrVaSample* out, const char* why); // VirtualQuery walk of the user address space; any thread; no lock, no log
void VrVaLog(const char* why);                // sample (outside the lock), store in g_vr.va (under it), then one "vr: VA" line
const char* VrModeName(UINT mode);            // "OnDemand" / "Auto" / "Probe"
const char* VrRuntimeSelName(UINT sel);       // "auto" / "steamvr" / "active" / "path"
const char* VrBackendName(UINT backend);      // "openxr" / "helper64" / "openvr"
const char* VrLoaderName(UINT loader);        // "direct" / "khronos"
void VrSizeText(int code, bool resolutionKey, char* buf, size_t cap); // "auto" / "game" / "fit" / "keep" / "2016x2112"
bool VrParseSize(const wchar_t* s, bool resolutionKey, int* code);    // ini text -> code (false = not understood)
void VrCoreDrawSettingsStatus();              // gpig_settings.cpp, after the last [VR] row (ImGui): status lines + buttons
const char* VrMirrorModeName(UINT mode);      // "right" / "left" / "sbs" / "off" (also the ini text)
const char* VrNoiseName(UINT noise);          // "sync" / "off" / "stock" (also the ini text)
const char* VrFlaresName(UINT flares);        // "eye" / "off" / "stock" (also the ini text)
const char* VrSpaceSelName(UINT space);       // "auto" / "local" / "stage" (also the ini text)
// VR mode controller (VrModeStatus). Enter VR: the F1 limiter armed, then the session bring-up; the eye size follows
// Resolution / RenderScale once the runtime reports its recommended size; stereo is armed from READY on; Exit VR (or an
// end) restores the limiter call, [0x90C290] and the game size.
const char* VrCoreEnterVr(const char* why);   // main thread: NULL = VR starts; else the refusal (VrCoreEnterWhy text)
void VrCoreExitVr(const char* why);           // main thread
const char* VrCoreEnterWhy();                 // main thread: NULL = Enter VR would start
void VrCoreRecenter();                        // main thread
void VrCoreVrFrame(IDirect3DDevice9* dev);    // VrHook_Present, before VrRenderFrame: the VR mode controller
bool VrCoreAllowBegin();                      // F1: the eye size is settled (X may begin the session)
bool VrCoreWantsStereo();                     // VrRenderFrame: VR keeps the eye loop armed
const char* VrModeStateName(int state);       // "off" / "starting" / ... / "restoring" (VRMODE_*)

// ---- gpig_vr_loop.cpp ----
// The VR limiter at 0x6142FF (F1). Every function runs on the device thread except VrWndFilter (the window's thread, which
// is the game's main thread). Nothing here acts with [VR] Enabled=0 or before the first Enter VR.
const char* VrLoopGateWhy();                  // main: F1 gate (evaluated once); NULL = ok
bool VrLoopArm(bool on);                      // main: F1 rel32 at 0x6142FF; true = in the wanted state
bool VrLoopInFrame();                         // main: between a successful VrXrWaitFrame and VrXrSubmit
bool VrLoopRenderWindow();                    // main: in an XR frame after a successful VrXrBeginFrame (the render)
bool VrLoopFrameTime(long long* displayTime, DWORD* stamp); // main: the XR frame in progress
void VrLoopOnDetach();                        // DllMain detach: rel32 back where ours (memory write only)
void VrLoopNoteMirrorBusy();                  // D4 (VrHook_Present): a desktop Present answered D3DERR_WASSTILLDRAWING
bool VrWndFilter(HWND h, UINT m, WPARAM w, LPARAM l); // F4, GP_WndProc: true = swallowed (DefWindowProcA answers)
bool VrWndClipFree();                         // F4, the game's ClipCursor import hook: true = pass NULL (VR on, not in front)

// ---- gpig_input.cpp ----
// Main thread: NULL = the hooks F4 needs are in place (the WndProc subclass of the device window, the hook of the game's
// ClipCursor import; both exist only with the GPigMAN overlay active), else why VR cannot start.
const char* GPInput_VrHooksWhy();

// ---- gpig_vr_d3d9.cpp ----
typedef HRESULT(STDMETHODCALLTYPE* VrCreateDeviceFn)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                                     IDirect3DDevice9**);
typedef HRESULT(STDMETHODCALLTYPE* VrResetFn)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
// D0 (Proxy_Direct3DCreate9, main thread): NULL unless [VR] Enabled=1, VRG_EX ok and Direct3DCreate9Ex succeeded; the
// returned object is the IDirect3D9Ex the game then uses as its IDirect3D9. create9Ex = d3d9.dll!Direct3DCreate9Ex.
IDirect3D9* VrD3d9Create(UINT sdk, FARPROC create9Ex);
bool VrD3d9IsExObject(IDirect3D9* d3d);       // Hook_CreateDevice: take the VR path for this IDirect3D9
// D1 + S1 + D6 (Hook_CreateDevice, main thread; pp has already passed through FixPresentParams): CreateDeviceEx with the
// VR pp rewrite and the size lock; retries lock size -> previous back-buffer size (a recreate with the lock off) -> game
// size, never the game's fullscreen pp; last resort a plain IDirect3D9 device (pp as FixPresentParams left it, then
// gamePp), which stays the path for every later create of this run. On an Ex success: D2 / D4 hooks once per device
// vtable (before GPig_OnDeviceCreated, so the overlay's Present hook chains onto the VR one), caps read + logged, S7 when
// the lock is on, adapter / LUID log. pp = the game's pp (E+0x5AC), gamePp = its copy taken before FixPresentParams.
// create9 = d3d9.dll!Direct3DCreate9 (plain fallback).
HRESULT VrD3d9CreateDevice(IDirect3D9* self, UINT adapter, D3DDEVTYPE type, HWND wnd, DWORD flags,
                           D3DPRESENT_PARAMETERS* pp, const D3DPRESENT_PARAMETERS* gamePp, IDirect3DDevice9** out,
                           VrCreateDeviceFn oCreate, FARPROC create9);
// After a successful create, before GPig_OnDeviceCreated: device thread id, back-buffer size, XD snapshot, VA sample
// "device create". No-op for a device other than the Ex device.
void VrD3d9OnDeviceCreated(IDirect3DDevice9* dev);
bool VrD3d9OwnsDevice(IDirect3DDevice9* dev); // Hook_Reset: this is the Ex device
// D5 + S2 + S4 (Hook_Reset after FixPresentParams, main thread): pp rewrite + size lock on every call, fallback chain
// (target -> previous size -> game size), the saved game XD values written back on the locked -> unlocked transition,
// GPig_PreReset, o_Reset, pp log, S4 window fix-ups, GPig_PostReset. Returns the final hr.
HRESULT VrD3d9Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp, VrResetFn oReset);
// DllMain DLL_PROCESS_DETACH: the F1 call back where ours (VrLoopOnDetach), the Mooch steering's restores
// (VrMoochOnDetach), first person's hidden items and tunables (VrFpOnDetach), the body's edits, masks and patch sites
// (VrBodyOnDetach), the stereo patch bytes, the eye separation,
// the noise bit and the builder slot back where ours (VrRenderOnDetach), then the timing and S7 slots back if ours
// (memory writes only)
void VrD3d9OnDetach();
void VrD3d9TickFromLoop();                    // F1, right before its update call: that call counts a tick
enum { VRREQ_TOGGLE = 0, VRREQ_LOCK = 1, VRREQ_UNLOCK = 2 };
// Main thread (Settings button): queue a size switch (S3 at the next allowed Present). NULL = queued, else why not.
const char* VrD3d9RequestSize(int what);
// Main thread (the end of a VR stint): a request in the queue (VRSW_WAITING, no S3 byte written) is dropped without a
// Reset. true = a request is dropped. A running switch (VRSW_PENDING) is not touched.
bool VrD3d9DropQueuedSize(const char* why);
// Main thread: the static checks of VrD3d9RequestSize(what) (gates, Ex device, ForceWindowed, the game's windowed byte
// XD+0x90, Resolution, pending switch). NULL = it would queue (*w x *h = the target), else the refusal text. Flow / movie /
// debounce gates never refuse: a queued request waits.
const char* VrD3d9SizeWhy(int what, UINT* w, UINT* h);
// Device thread accessors for gpig_vr_render.cpp: the Ex device (an IDirect3DDevice9Ex; NULL when there is none, also
// between the game's release and a recreate), the IDirect3D9Ex object as its IDirect3D9 (NULL without Enabled=1), the
// game window XD+0x88 (NULL when unreadable or not a window).
IDirect3DDevice9* VrD3d9ExDevice();
IDirect3D9* VrD3d9ExObject();
HWND VrD3d9GameWindow();

// ---- gpig_vr_render.cpp ----
// Every function runs on the device thread (the game's main thread). Nothing here acts with [VR] Enabled=0: without the Ex
// device VrRenderFrame / VrRenderSkipPresent are never called and the others return at once.
// VrHook_Present, before the real Present (device alive, dev = the Ex device): the frame stamp of this Present for the R6
// phase gate (R6 builds in the game update, before this Present, are refused), the noise bit back if an eye loop left it
// cleared, the arm / disarm state machine (Stereo, the latch, the gates, the patch bytes), the eye texture (created to match
// the back buffer), timing read-back, the per-second publish to g_vr.stereo and the log summaries.
void VrRenderFrame(IDirect3DDevice9* dev);
// VrHook_Present, right before the real Present: true = skip it (the caller returns S_OK). Only while stereo is armed and the
// back buffer holds a frame whose eyes reached the eye texture, MirrorMode=off (menu available) or MirrorFps not due, the
// GPigMAN menu closed, the game window's client size unchanged since the last real Present, and the last CheckDeviceState
// answer S_OK / occluded / mode changed. A skip issues the frame fence and waits (at most 100 ms) for the previous one, so
// the GPU queue stays one frame deep without the Present.
bool VrRenderSkipPresent(IDirect3DDevice9* dev);
// VrD3d9Reset, before GPig_PreReset: the eye texture, its surface and the queries are released (recreated at the next
// Present from the back-buffer desc); the patches stay (the thunks skip the copies while there is no eye texture).
void VrRenderPreReset();
// The Ex device goes away (D6 recreate, D4 hung / removed): disarm (patch bytes of FL1 and R1..R7, eye separation and
// noise bit back where ours, the flare store dropped) and release every render object; Stereo=1 re-arms at a later Present
// on a new device. Memory writes, Release calls and log lines (never called from DllMain).
void VrRenderOnDeviceGone(const char* why);
// DllMain DLL_PROCESS_DETACH (from VrD3d9OnDetach): the patch bytes (FL1, then R1..R7) back where ours, [0x90CDDC] back
// while it holds our value, the noise bit back while XGameWnd+0x74 holds the value the eye loop wrote; memory writes only
// (no D3D call, no log, no lock).
void VrRenderOnDetach();
// d3d9proxy.cpp Hook_GameplaySetVp (render, main thread): while stereo is armed and cam is the world camera
// ([0x912784]+0x3F8), *fovOut = the vertical culling fov (radians) that covers both eye frusta plus CullMarginDeg, at the
// smaller of the mono projection's aspect (XD W / H when byte cam+0x6D != 0, else 1.0) and XD W / H; never below fovIn,
// at most 2.8 rad (logged when that cap cuts the eye edges); true = use it (FOVScale is not applied). false = not armed /
// not the world camera. The R7 world-pass thunk applies the same value to the passes that skip this call.
bool VrRenderCullFov(DWORD cam, float fovIn, float* fovOut);
// gpig_vr_body.cpp (main thread: its plan at Present and its shadow pre-pass thunk): true = R1..R7 are armed and no thunk
// exception is latched, so the world pass applies first person's hide list on its main pass (VrFpHideApply)
bool VrRenderWorldPassLive();
// gpig_rpc.cpp capture at Present (main thread): an AddRef'd surface of the eye texture (level 0) and the rectangle of the
// part (VRCAP_*); *stamp = the frame stamp of the eyes in it, *fresh = they are the last frame's. The caller copies out of
// it within the same call and releases it there: it is never kept as a capture target (a Reset releases the eye texture).
// false + why: not armed, no eye texture yet, no fresh eyes since the last arm, the driver cannot StretchRect from a texture.
bool VrRenderCaptureSource(IDirect3DDevice9* dev, int part, IDirect3DSurface9** surf, RECT* rc, DWORD* stamp, bool* fresh,
                           char* why, size_t cap);
// F1 after xrWaitFrame: the views located for this frame's display time (culling fov of R9 / R7 in this frame); NULL at
// the end of the frame (outside XR frames the culling uses the test fov).
void VrRenderFrameViews(const VrXrViews* early);
// F1 after the render: true = the eye texture holds this frame's pair (stamp), rendered with this frame's late-latched
// views, and its GPU work is done (event query, waited at most timeoutMs); *out = handle, generation, eye size, views.
bool VrRenderEyeWait(DWORD stamp, DWORD timeoutMs, VrXrSubmitIn* out);
// HUD eye markers (gpig_vr_hud.cpp, inside the HUD pass of the render with this stamp). VrRenderHudEyePx: the pixel in
// each eye half (0 = left) of the direction through the mono display pixel a, at the view depth of the world point P
// (P = NULL: at infinity; a = NULL: P itself); 0 = no camera data of this render. VrRenderEyeSurfFor: the eye texture (AddRef), only when it
// holds this render's pair. VrRenderEyeReissue: the eye event query again after later draws into the eye texture.
int VrRenderHudEyePx(DWORD stamp, const float* P, const double a[2], double out[2][2]);
// The eye images' pixels per unit of view tangent of this render: [eye][0] = x, [eye][1] = y; 0 = no data
int VrRenderEyePxPerTan(DWORD stamp, double ppt[2][2]);
// The mono camera of the latest render: right, up, forward axes and the eye (world); 1 = ok
int VrRenderMonoAxes(double r[3], double u[3], double f[3], double E[3]);
IDirect3DSurface9* VrRenderEyeSurfFor(DWORD stamp, UINT* w, UINT* h);
void VrRenderEyeReissue(DWORD stamp);
void VrRenderRecenter();                      // the next latch with valid views becomes the forward direction and origin
const char* VrRenderBuilderLog();             // Settings button: builder-call log over 300 Presents (NULL = started)
// Inside an XR frame with usable early views (VrRenderFrameViews) and a recentre done: the head relative to the recentre
// yaw and origin, game axes: *yawRelRad = atan2(F.x, F.z), *pitchUpRad = atan2(F.y, |F.xz|) (positive = up), pRel = P in
// real metres. false = no usable head this frame.
bool VrRenderHeadEarly(float* yawRelRad, float* pitchUpRad, float pRel[3]);
// H1's base yaw at its last pose write and the frame stamp [0xAA75F0] of that write. false = no pose write in this run.
bool VrRenderLastBaseYaw(float* yawRad, DWORD* stamp);

// ---- gpig_vr_mooch.cpp ----
// Every function runs on the device thread (the game's main thread). Nothing acts with [VR] Enabled=0.
// VrHook_Present, right after VrCoreVrFrame (every Present on the alive Ex device, VR on or off): signature gate, states,
// B, the pitch target, the writes W1..W6, the release and the return-to-Darwin rule, the status publish and the logs.
void VrMoochFrame();
// H1 (gpig_vr_render.cpp), after the head is latched: e0 = the game camera's eye, leanScaled = WorldScale x the head
// position relative to the recentre origin (world units, game axes, before H1's own length limit). true = the steering
// owns the view: out->baseYaw is the base yaw of the head-on-boom rotation, out->eye the eye (the lean included); false =
// the head-on-boom rule of the game camera applies. No game memory access (the Present step read what it needs).
struct VrMoochViewOut { float baseYaw; float eye[3]; };
bool VrMoochView(const float e0[3], const float leanScaled[3], VrMoochViewOut* out);
// gpig_vr_core.cpp VrCoreExitVr / StintEnd: a flight owned by the steering goes to RELEASING (rig levelled at once, the
// pin kept until the game size is back). Idempotent; the Present-time check catches the same end.
void VrMoochRelease(const char* why);
void VrMoochOnDetach();                       // DllMain detach (from VrD3d9OnDetach): memory writes only, no log
const char* VrMoochStateName(int st);         // "off" / "wait" / "active" / "hold" / "releasing"
const char* VrMoochSteerName(UINT v);         // "head_pitch" / "look" / "mouse" / "off" (also the ini text)
const char* VrMoochViewName(UINT v);          // "chase" / "rig"
const char* VrMoochShapeName(UINT v);         // "catchup" / "offset"
const char* VrMoochChaseYawName(UINT v);      // "view" / "flight"

// ---- gpig_vr_fp.cpp ----
// Every function runs on the game's main thread. The stance part (VrFpTick) acts also with [VR] Enabled=0 when
// FpStanceFlatTest=1; everything else needs the Ex device and a running VR stint.
// gpig_core.cpp TickBody, after GPPlayerTick (flow 3, before UpdateGame): the all-fours key, the stance rules, the
// collision casts for the eye. The game calls of the unit (the mode request, the raycasts) run only here.
void VrFpTick();
// VrHook_Present, after VrMoochFrame (every Present on the alive Ex device): the view state, B, the rig writes and the
// rig shrink, the eye anchor, the hide list, the blink, the status publish and the logs.
void VrFpFrame();
// H1 (gpig_vr_render.cpp), after VrMoochView answered false: e0 = the game camera's eye, leanScaled = WorldScale x the head
// position relative to the recentre origin (world units, recentre axes). true = first person owns the view: out->baseYaw
// = B (the base yaw of the head-on-boom rotation), out->eye = the eye (the lean included, limited by the collision casts),
// out->kind = VRFV_*, out->free = the free lengths in use (-1 = no hit). No game memory access.
struct VrFpViewOut { int kind; float baseYaw; float eye[3]; float free[3]; };
bool VrFpView(const float e0[3], const float leanScaled[3], VrFpViewOut* out);
// The R7 world-pass thunk (gpig_vr_render.cpp) around 0x621A50: WORD +0x10 bit 0 of the listed items cleared (returns
// the count) and put back where each word holds the value written. darwinCond = the body unit asks for Darwin's
// conditional entry on this pass (VrBodyWorldPassPre).
int VrFpHideApply(bool darwinCond);
void VrFpHideRestore();
// The body unit's shadow wrap (render, the same frame): the gadget items of this Present's hide list
UINT VrFpHiddenGadgets(DWORD* items, UINT max);
bool VrFpBlinkNow();                          // the eye copy: both eyes black this frame (a view cut)
// gpig_vr_core.cpp VrCoreExitVr / StintEnd: the rig shrink off, hidden items, tunables and a held all-fours stop back,
// state OFF. Idempotent.
void VrFpRelease(const char* why);
void VrFpOnDetach();                          // DllMain detach (from VrD3d9OnDetach): memory writes only, no log
const char* VrFpStateName(int st);            // "off" / "active" / "busy" / "frozen" / "boom" / "cutscene" / "loading" / "mooch"
const char* VrFpMethodName(UINT v);           // "darwin" / "tunables" (also the ini text)
const char* VrFpFoursModeName(UINT v);        // "toggle" / "hold"
const char* VrFpStayStoppedName(UINT v);      // "off" / "stop" / "run" (also the ini text)
const char* VrFpEyeSourceName(UINT v);        // "button" / "body" / "fixed"
const char* VrFpMoveDirName(UINT v);          // "head" / "body"
const char* VrFpHideName(UINT v);             // "all" / "body" / "none"
const char* VrFpViewKindName(int k);          // "fp" / "busy" / "frozen" / "none"
const char* VrFpFnName(int i);                // VRFN_* -> "GPigMove" ...

// ---- gpig_vr_body.cpp ----
// Every function runs on the game's main thread. Nothing acts with [VR] Enabled=0 (no Present hook); with FpBody=off,
// FpShadow=stock and the debug rows off nothing is read or patched.
// VrFpFrame, every Present, after the eye anchor and before the hide list: the plan of this Present (model checks of
// Darwin's renderer, 35 bones, the 6 mesh segments by hash, the joint map and the head subtree; the effective mode,
// Darwin's entry, the mesh-mask bits, the bones to collapse, the shadow decision). fpState = VRFS_*; fours = all fours
// (wanted, the low eye or the low pose).
void VrBodyPlan(int fpState, bool fours);
int VrBodyDarwinEntry();                        // FpHidePrep: VRBD_UNCOND or VRBD_COND (this Present's plan)
bool VrBodyHideGadget(DWORD g, DWORD item, DWORD joint); // FpHidePrep (FpHide=all only): true = hide the gadget's item
                                                         // (joint = gadget +0x620: head hidden, hand drawn, back =
                                                         // FpBodyJetpack); with FpHide=body no gadget item is hidden
float VrBodyEyeForward(float fpDefault);        // FpEyeTargets: the upright eye forward (FpBodyEyeForward when headless)
void VrBodyFrame();                             // VrHook_Present, after VrFpFrame: restores, the flat test, sites, status, logs
void VrBodyFrameEnd();                          // F1 step 10 (and the frame of an exception): backstop restore
void VrBodyTick();                              // Hook_Tick, first, in every flow: the flat test's restore; in VR a backstop
bool VrBodyWorldPassPre(bool mainPass);         // R7 thunk, before VrFpHideApply: the mesh mask; true = Darwin bit 0 this pass
void VrBodyWorldPassPost();                     // R7 thunk, after the scene build: the mask back where ours
void VrBodyEye2Pre(void* wnd);                  // R5 thunk, before eye 2's scene: the head collapse (XGameWnd)
void VrBodyEye1Post(void* wnd);                 // R4 thunk, after eye 1's scene, whether or not stereo owns the loop: restore
void VrBodyRelease(const char* why);            // VrCoreExitVr / StintEnd: everything back, sites disarmed (writes + log)
void VrBodyOnDetach();                          // DllMain detach (from VrD3d9OnDetach): memory writes only, no log
const char* VrBodyModeName(UINT v);             // "off" / "hands" / "headless" (also the ini text)
const char* VrBodyShadowName(UINT v);           // "auto" / "stock" (also the ini text)
const char* VrBodyStateName(int st);            // "off" / "idle" / "active" / "flat"
const char* VrBodyEntryName(int e);             // VRBD_*: "stock" / "hidden" / "drawn"

// ---- gpig_vr_hud.cpp ----
// Every function runs on the device thread (the game's main thread). Nothing acts with [VR] Enabled=0 or Panels=0.
// Write window: the HUD target and the eye texture are written by the panel code only inside an XR frame after
// xrBeginFrame (F1 render), or while no headset session exists (PanelFlatTest); a stock-limiter tick of a running session
// draws the HUD on the back buffer as stock.
void VrHudFrame(IDirect3DDevice9* dev);         // VrHook_Present after VrRenderFrame: gate, sites arm / disarm, target
void VrHudCloseOrphan(IDirect3DDevice9* dev);   // overlay Hook_Present, first: a bind left open by an exception is closed
// VrEye1Post, after the right eye's copy: the screen fade and the brightness filter over the eye texture (2w x h)
void VrHudEyePost(IDirect3DDevice9* dev, IDirect3DSurface9* eyeSurf, UINT w, UINT h);
void VrHudEndRender(DWORD stamp, bool renderRan); // F1 after the render: the HUD target's event query
// F1 after the eye wait: the HUD part of the submit (waits at most timeoutMs for the target's GPU work)
void VrHudPanelState(DWORD stamp, bool renderRan, DWORD timeoutMs, VrXrPanelIn* out);
void VrHudNoteShown(bool shown);                // gpig_vr_xr.cpp after xrEndFrame: the HUD quad went out
void VrHudRecenter();                           // VrCoreRecenter / Settings: world-locked panels placed again
void VrHudPreReset();                           // before a Reset: the target, its query and state block released
void VrHudOnDeviceGone(const char* why);        // device recreate / dead: released, sites disarmed
void VrHudOnDetach();                           // DllMain detach: site memory back where ours, no D3D call, no log
bool VrHudCaptureSource(IDirect3DSurface9** surf, RECT* rc, char* why, size_t cap); // vr.capture part=hud
const char* VrHudStateName(int st);             // "off" / "armed" / "blocked"
const char* VrHudLockName(UINT v);              // "world" / "head" (also the ini text)

// ---- d3d9proxy.cpp ----
// Main thread. on: install the 0x46C0EF hook (Hook_GameplaySetVp) when it is not in place (BytesAt check of the stock call);
// off: put the stock call back when this function installed it and FOVScale is 1.0 (else the hook stays for FOVScale).
// NULL = done (or nothing to do), else why not.
const char* ProxyVrFovHook(bool on);
bool ProxySetRate(int rate);                  // main: Hook_SetRate body; false = the rate hook is not installed
const char* ProxyVrRateWhy();                 // NULL = ProxySetRate works

// ---- gpig_vr_xr.cpp ----
// Any thread: start the probe thread (runtime selection, negotiation, instance facts, D3D11 devices, share test, teardown).
// false = not started (*err: already running, [VR] Enabled=0, thread creation failed).
bool VrXrStartProbe(const char* why, char* err, size_t cap);
bool VrXrProbeRunning();
// Session (6). Device thread = the game's main thread (g_vr.d3d.devTid) for every function below except
// VrXrSteamVrRunning (any thread).
// Enter VR: starts the bring-up thread (runtime per [VR] Runtime, instance, system, views, D3D11 device on the D3D9
// adapter, session, LOCAL and STAGE spaces, swapchain format). NULL = started; else why not (Enabled=0, a probe runs, a
// session or a teardown exists, thread creation failed).
const char* VrXrStartSession(const char* why);
// Exit VR: a running session -> xrRequestExitSession (forced teardown after 3 s without EXITING); a session that is not
// running -> teardown; the bring-up -> cancelled (the thread releases what it made). No effect in OFF / FAILED.
void VrXrRequestExit(const char* why);
// Every F1 call: adopts a finished bring-up, drains xrPollEvent, runs the state machine (READY -> xrBeginSession when
// allowBegin, STOPPING -> xrEndSession, EXITING / LOSS_PENDING -> teardown), the exit timeout and the per-second
// publish. true = the session runs: the caller runs one XR frame (VrXrWaitFrame .. VrXrSubmit) this call.
bool VrXrPoll(bool allowBegin);
// xrWaitFrame (blocks: the pacing). An open frame of an earlier call (waited and not begun, or begun and not ended) is
// first closed with xrBeginFrame / xrEndFrame and no layer. After the wait: the level check when one is due (it may
// switch the app space) and the frame's app space is fixed. false = no frame (out->ok false; the caller paces the stock
// way this call).
bool VrXrWaitFrame(VrXrFrame* out);
// After VrXrWaitFrame: waits (at most 20 ms) for the D3D11 copy of the last frame, then xrBeginFrame. The caller writes
// the eye texture only after this call.
bool VrXrBeginFrame();
// xrLocateViews(PRIMARY_STEREO, time, the frame's app space). Between VrXrWaitFrame and VrXrSubmit; any number of calls,
// all in the space VrXrWaitFrame fixed for the frame (the layer of VrXrSubmit uses it too). false = out->ok false.
bool VrXrLocateViews(long long time, VrXrViews* out);
// Ends the frame begun by VrXrBeginFrame (always call it after a successful VrXrWaitFrame): in->eyes -> D3D11 copy of the
// eye texture into the swapchain and the projection layer with in->views; no eyes -> the last layer again (hold) when one
// exists, else no layer; shouldRender false -> no layer.
void VrXrSubmit(const VrXrSubmitIn* in);
// Game window destroyed (WndProc): every session object is destroyed at once, on this thread (no runtime call after it).
void VrXrShutdown(const char* why);
// vrserver.exe runs (Toolhelp snapshot). Any thread.
bool VrXrSteamVrRunning();
