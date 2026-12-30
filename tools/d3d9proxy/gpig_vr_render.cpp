// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR stereo (contract: gpig_vr.h): the engine's own dual-eye loop (EXWnd::Render 0x657B8C) renders both eyes every
// frame XGameWnd renders, and each finished eye is copied out of the back buffer into one shared eye texture 2W x H
// (left eye in x 0..W-1, right eye in x W..2W-1; W x H = the back buffer).
//   R1  0x657BCF je -> nop nop: the eye loop takes the eye-byte path (dual branch) for XGameWnd in every flow
//   R2  0x657C53 push 9 -> push 0xF: eye 2 (left) renders full colour
//   R5  0x657C88 call 0x6577F6 -> VrThunk_Eye2: glow count, RNG, noise bit, the immediate-polygon list header (wnd+0x3CC),
//       the refraction count (wnd+0x1A8) and the projector count (wnd+0x180) saved, the left eye cleared when vt[17] cleared
//       no colour (FadeEyeFix), the flare quads' left-eye words, the probes, the body unit's head collapse
//       (VrBodyEye2Pre), then the left eye's scene
//   R3  0x657C97 call 0x655A62 -> VrThunk_Seam: left copy, the right eye's viewport and colour / Z / stencil clear, the
//       engine's default render / sampler states (0x664D87, sampler 0 filters LINEAR as vt[17] sets them), the glow composite
//       flag, the noise RNG, the polygon list header (PolyEyeFix), the refraction count (RefractEyeFix) and the projector
//       count (ProjEyeFix) for eye 1, the flare quads' right-eye words
//   R4  0x657CB9 call 0x6577F6 -> VrThunk_Eye1: the right eye's scene, the body unit's bones back (VrBodyEye1Post, also
//       on a frame stereo does not own), the flare quads' engine words back, right copy, desktop mirror (MirrorMode left /
//       sbs)
//   R6  0x61085E call 0x60B2A2 -> VrThunk_PostBuilder: after the world camera's builder, the eye projections 0x99B590 (left,
//       eye 2) / 0x99B550 (right, eye 1), the eye separation [0x90CDDC] (R10), the projection self-test and the asymmetry
//       check. In an XR frame of the VR limiter: the fovs and the IPD of this frame's late-latched views (no latch for this
//       frame = the engine's own matrices stay and the eyes are not copied); else the test fov and TestIpdMm. The eye
//       distance is WorldScale x IPD.
//   R9  the culling fov for both eyes through d3d9proxy.cpp's 0x46C0EF hook (VrRenderCullFov, ProxyVrFovHook): the union
//       of both eyes' frusta (the headset's fovs located early in an XR frame, else the test fov) plus CullMarginDeg
//   R7  0x46C248 call 0x621A50 -> VrThunk_WorldPass: XGameWnd's world-pass scene build (builder, R6, culling, record
//       queue). The game skips 0x46C0EF in camera mode Cutscene (0x44110003) and without a camera item, so R9 does not
//       run there; when the world camera's fov at the pass is below the culling fov, the thunk applies the culling fov
//       through the engine's setter 0x65F961 (fov and projection distance together), calls 0x621A50 and puts the two
//       fields back. Gameplay passes arrive with R9's value and pass through unchanged.
//   H1  the same thunk, in an XR frame: the views are located again for the frame's display time (late latch) and the head
//       pose goes onto the world camera (head-on-boom: the game camera's eye position and yaw are the base, the head's
//       offset from the recentre point x WorldScale and its orientation are added): eye cam+0x1C, target cam+0x2C (eye +
//       forward), up cam+0x3C (x y z each) before 0x621A50, the 12 saved dwords back after it (compare-before-write), so
//       the game's own camera never sees the head pose. While the Mooch steering (gpig_vr_mooch.cpp) owns Mooch, the base
//       yaw is its yaw B and the base eye its chase eye (VrMoochView); else while first person (gpig_vr_fp.cpp) owns the
//       view, the base yaw is Darwin's body yaw B and the eye sits at his head (VrFpView). Around 0x621A50 the thunk sets
//       the body unit's mesh mask (VrBodyWorldPassPre / Post, gpig_vr_body.cpp) and hides first person's listed items
//       (VrFpHideApply with the body unit's answer for Darwin's conditional entry / VrFpHideRestore); during a view cut the
//       right copy fills both eyes black (VrFpBlinkNow).
//   FL1 0x666156 call 0x665B3F -> VrThunk_Flare (own site table kVrFixSites, armed with stereo after R1..R7): the per-flare
//       update of the flare list 0x665FD7 (env render, inside XGameWnd's world pass, after R6). The engine's update runs as
//       it is: one front test, one on-screen test on the mono culling frustum, one occlusion ray from the head, one fade
//       step, the sizes and strengths, and the quads it appends to XGameWnd's 2D list at the head's mono pixel. The thunk
//       finds those quads and computes each one's left and right eye position (FlareEyeFix, [VR] FlaresInVR /
//       FlareAlphaVR): R5 writes the left words, the seam the right words, R4 the engine's words back. Other bytes at FL1
//       or a refused signature turn off only FlareEyeFix.
//   The eye texture carries an event query issued after the right copy: VrRenderEyeWait tells the VR limiter when the
//   GPU has finished the pair, before the D3D11 side reads the shared texture.
//   Desktop: MirrorMode right / left / sbs / off and MirrorFps; a skipped desktop Present runs a one-frame GPU fence and a
//   CheckDeviceState every 0.5 s.
//   Builder log (Settings > VR button): for 300 Presents the EXCamera builder slot [0x7225EC] (vt[1] 0x65DCF6) counts
//   every builder call by return address, camera (XGameWnd's world camera or another), phase (update / render) and
//   whether it runs inside the world pass.
// Nothing here acts with [VR] Enabled=0 (no Ex device: VrRenderFrame / VrRenderSkipPresent never run and the other entry
// points return at once) or with Stereo=0 while VR is off (every site holds the game's bytes; VrRenderFrame reads a few
// values per Present). VR (the mode controller in gpig_vr_core.cpp) keeps stereo armed while a headset stint runs.
// Threads: everything runs on the device thread (the game's main thread): the Present hook, the Reset / recreate / dead
// device paths and the render thunks. Patch bytes change only in the Present hook, the device-event functions and DllMain
// detach, never while the eye loop runs. Game calls and D3D calls stay outside every __try here: an exception there
// belongs to the game. Lines written from render code go through a small queue that VrRenderFrame flushes at Present.
#include "gpig_vr.h"
#include "gpig_internal.h"
#include <d3d9.h>
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ============================================================================================
// R1. Engine addresses and typedefs (2009-06-04 Steam build; every use sits behind the stereo gate)
// ============================================================================================
static const DWORD kGameWndPtr = 0x00912784, kGameWndVt = 0x006F922C, kCamVt = 0x007225E8, kCurWnd = 0x0099B5E4;
static const DWORD kDevPtr = 0x0099B6C8, kXdPtr = 0x0099B5EC, kAppPtr = 0x0099033C, kStamp = 0x00AA75F0;
static const DWORD kShaderPath = 0x0099B6BA, kStereoFlag = 0x0099B0AC, kToeIn = 0x0099B0AD, kEyeByte2 = 0x0090CDD9,
                   kEyeByte1 = 0x0090CDDA, kSep = 0x0090CDDC, kConv = 0x0090CDE0, kRng = 0x0090C62C;
static const DWORD kEyeLeft = 0x0099B590, kEyeRight = 0x0099B550; // eye 2 (left), eye 1 (right)
static const DWORD kFilter = 0x0099B5D0;                            // three floats (EndFrame colour filter)
static const DWORD kMapHash = 0x008FC8C4;                           // current map file hash
// Main camera item [0x915750] (XCameraManager 0x915738 +0x18); its handler item+0x144 holds the camera mode at +0x4B4
// (mode id at mode+8; 0x44110003 = XCameraMode_Cutscene)
static const DWORD kCamItem = 0x00915750;
typedef void(__fastcall* VrScene_t)(void* wnd, void* edx);                                        // 0x6577F6
typedef void(__fastcall* VrSeam_t)(void* wnd, void* edx, DWORD r, DWORD g, DWORD b, DWORD a, DWORD z); // 0x655A62
typedef void(__fastcall* VrEnvCopy_t)(void* env, void* edx, void* cam);                           // 0x60B2A2
typedef void(__stdcall* VrBuild_t)(float* out, float l, float r, float b, float t, float n, float f); // 0x65D9EC
typedef void(__stdcall* VrRescale_t)(float* m);                                                    // 0x65D938
typedef void(__cdecl* VrSetRS_t)(DWORD state, DWORD value);                                        // 0x664CE4
typedef char(__fastcall* VrSetVp_t)(void* xd, void* edx, const int* rect);                         // 0x652651
typedef void(__cdecl* VrStateReset_t)();                                       // 0x664D87 (ends leave; ret at 0x664F02)
typedef void(__cdecl* VrSetSS_t)(DWORD sampler, DWORD type, DWORD value);       // 0x664D4D (engine sampler-state cache)
// 0x621A50: thiscall XGameWnd, args (cam, view out = wnd+0x4A8, float wnd+0xA1C), ret 0xC, AL = built (the caller ignores it)
typedef char(__fastcall* VrSceneBuild_t)(void* wnd, void* edx, void* cam, void* viewOut, float f);
// 0x65F961: EXCamera SetViewport, thiscall cam, args (const float rect[4], float vertical fov in radians), ret 8; writes
// cam+0x04..+0x10 = rect, +0x18 = fov, +0x14 = rect[3] x 0.5 / tan(fov / 2)
typedef void(__fastcall* VrSetVpF_t)(void* cam, void* edx, const float* rect, float fovRad);
static const VrScene_t o_Scene = (VrScene_t)0x006577F6;
static const VrSceneBuild_t o_SceneBuild = (VrSceneBuild_t)0x00621A50;
static const VrSetVpF_t o_SetVpF = (VrSetVpF_t)0x0065F961;
static const VrSeam_t o_Seam = (VrSeam_t)0x00655A62;
static const VrEnvCopy_t o_EnvCopy = (VrEnvCopy_t)0x0060B2A2;
static const VrBuild_t o_Build = (VrBuild_t)0x0065D9EC;
static const VrRescale_t o_Rescale = (VrRescale_t)0x0065D938;
static const VrSetRS_t o_SetRS = (VrSetRS_t)0x00664CE4;
static const VrSetVp_t o_SetVp = (VrSetVp_t)0x00652651;
static const VrStateReset_t o_StateReset = (VrStateReset_t)0x00664D87;
static const VrSetSS_t o_SetSS = (VrSetSS_t)0x00664D4D;
// 0x665B3F: the flare update, thiscall element, args (window, &camera position, &camera forward), ret 0xC
typedef void(__fastcall* VrFlUpd_t)(void* el, void* edx, void* wnd, void* camPos, void* camFwd);
static const VrFlUpd_t o_FlUpd = (VrFlUpd_t)0x00665B3F;
// The head's view matrix (0x665FD7 copies it for the flare camera), the mono world view-projection in pixels that 0x665B3F
// projects the light with (0x638B52), the pixel offset 0x457840 subtracts (two ints)
static const DWORD kFlV = 0x0099B1D0, kFlM = 0x0099B310, kPixOff = 0x0099B5F0;
// XGameWnd's 2D list: chunk table count wnd+0xAC / array wnd+0xB0; chunk {+0 used, +4 age, +8 full, records from +0x10,
// 0x1FF0 bytes} (allocator 0x690FF6, reset only at 0x621D06); the eye tails jump to the executor 0x660908 (0x657B87 shader
// scene, 0x6577F1 fixed function)
static const DWORD kChunkData = 0x10, kChunkBytes = 0x1FF0, kExec2D = 0x00660908;
static const DWORD kFlTailJmp[2] = {0x00657B87, 0x006577F1};

static const DWORD kRsColorWrite = 0xA8; // D3DRS_COLORWRITEENABLE (set only through the engine's cached SetRS 0x664CE4)
// The engine's sampler-state cache 0xAA52D8, index sampler * 0xE + type (0x664D4D): sampler 0 MAGFILTER (5) / MINFILTER (6)
// / MIPFILTER (7) at 0xAA52EC / 0xAA52F0 / 0xAA52F4; value 1 = POINT, 2 = LINEAR
static const DWORD kSampCache = 0x00AA52D8;
static const DWORD kSsMag = 5, kSsMin = 6, kSsMip = 7, kTexfPoint = 1, kTexfLinear = 2;
// XGameWnd+0x74 value that gates the screen noise quad in both scenes (test byte [esi+0x74],2 at 0x657969 on the shader
// path, 0x6575ED fixed function; the effects manager 0x4978A0 sets it)
static const WORD kNoiseBit = 0x0002;
static const double kPi = 3.14159265358979323846;
static const double kDeg = kPi / 180.0;
static const double kCullCapRad = 2.8; // the largest culling fov handed to the game (160.4 deg)

// Present / device HRESULTs (d3d9.h 9Ex values)
static const HRESULT kHrOccluded = (HRESULT)0x08760878L, kHrModeChanged = (HRESULT)0x08760877L;
static const HRESULT kHrHung = (HRESULT)0x88760874L, kHrRemoved = (HRESULT)0x88760870L;
static const HRESULT kHrLost = (HRESULT)0x88760868L, kHrOutOfVidMem = (HRESULT)0x8876017CL;

// ============================================================================================
// R2. Stereo signatures (context around each patch site, the callees the thunks call, the data the code relies on).
// None of them covers a patched byte; each is unique in .text.
// ============================================================================================
struct VrStereoSig { const char* name; DWORD addr; const char* bytes; };
static const VrStereoSig kVrStereoSigs[] = {
    {"VR_R1_GateHead", 0x00657BBA, "F7 46 70 00 00 80 00 88 9E 78 02 00 00 74 1B 66 F7 46 74 00 04"},
    {"VR_R1_GateTail", 0x00657BD1, "A0 D9 CD 90 00 3A C3 8A 0D DA CD 90 00 75 1C 3A CB 75 1C"},
    {"VR_R2_MaskHead", 0x00657C46, "33 C0 38 1D AD B0 99 00 55 0F 94 C0 6A"},
    {"VR_R2_MaskTail", 0x00657C54, "BD A8 00 00 00 55 A3 D0 B7 99 00 E8 80 D0 00 00"},
    {"VR_R5_Eye2Head", 0x00657C6C, "C7 05 CC B7 99 00 02 00 00 00 C6 05 C8 B7 99 00 01 8B CE 75 07 E8 62 F7 FF FF EB 05"},
    {"VR_R3_SeamArgs", 0x00657C8D, "33 FF 47 57 57 57 57 53 8B CE"},
    {"VR_R4_Eye1Head", 0x00657C9C, "38 1D BA B6 99 00 89 3D CC B7 99 00 88 1D C8 B7 99 00 8B CE 75 07 E8 31 F7 FF FF EB 05"},
    {"VR_R4_Eye1Tail", 0x00657CBE, "6A 0F 55 E8 1E D0 00 00 59 59 89 1D CC B7 99 00"},
    {"VR_R6_BuilderCall", 0x00610851, "8B 06 6A 00 8B CE FF 50 04 8B 4D 08 56"},
    {"VR_R6_After", 0x00610863, "8B 5D 10 D9 43 30"},
    {"VR_F_Seam", 0x00655A62, "55 8B EC 51 A1 C8 B6 99 00 53 56 33 DB 38 5D 18 57 8B F9"},
    {"VR_F_SeamRet", 0x00655AE8, "59 59 5F 5E 5B C9 C2 14 00"},
    {"VR_F_Scene", 0x006577F6, "53 55 56 8B F1 8B 86 B8 00 00 00 33 DB 3B C3 57"},
    {"VR_F_EnvCopy", 0x0060B2A2, "8B 44 24 04 D9 40 1C D9 19 D9 40 20 D9 59 04"},
    {"VR_F_EnvCopyRet", 0x0060B2C9, "D9 40 34 D9 59 18 D9 40 38 D9 59 1C C2 04 00"},
    {"VR_F_Builder", 0x0065D9EC, "55 8B EC D9 45 1C 8B 45 08 D9 C0 D8 C1 D9 45 10 D8 65 0C"},
    {"VR_F_BuilderRet", 0x0065DA6D, "D9 58 38 D9 58 3C 5D C2 1C 00"},
    {"VR_F_Rescale", 0x0065D938, "55 8B EC 56 8B 75 08 D9 46 3C 51 D8 66 38 51"},
    {"VR_F_RescaleRet", 0x0065D9BE, "4A 75 EA 5D C2 04 00"},
    {"VR_F_SetRS", 0x00664CE4, "8B 54 24 04 8B 4C 24 08 8D 04 95 78 5A AA 00 39 08 74 1B"},
    {"VR_F_SetViewport", 0x00652651, "55 8B EC 83 EC 28 8B 45 08 53 8B 58 08 56 8B 30 57"},
    {"VR_F_StateReset", 0x00664D87, "55 8B EC 51 A1 EC B5 99 00 53 56 57 FF B0 CC 11 00 00 6A 07"},
    {"VR_F_StateResetRet", 0x00664EF1, "53 68 8D 00 00 00 E8 E8 FD FF FF 59 59 5F 5E 5B C9 C3"},
    {"VR_F_SetSS", 0x00664D4D, "55 8B EC 8B 45 08 8B 4D 10 6B C0 0E 03 45 0C 8D 04 85 D8 52 AA 00 39 08 74 1E"},
    {"VR_E_ResetFilters", 0x00664DE6, "6A 02 5F 57 6A 06 56 E8 5B FF FF FF 57 6A 05 56 E8 52 FF FF FF 57 6A 07 56 E8 49 FF FF FF"},
    {"VR_E_Vt17Reset", 0x00655F3F, "88 9E EC 03 00 00 E8 3D EE 00 00"},
    {"VR_E_Vt17Linear", 0x0065609A, "6A 02 5F 57 6A 06 53 E8 A7 EC 00 00 57 6A 05 53 E8 9E EC 00 00 57 6A 07 53 E8 95 EC 00 00"},
    {"VR_E_ExecPoint", 0x00661201, "84 5E 08 74 17 53 6A 06 6A 00 E8 3D 3B 00 00 53 6A 05 6A 00 E8 33 3B 00 00 53 EB 18"},
    {"VR_E_NearFar", 0x0065DB0B, "D9 43 4C DC 0D F0 25 72 00 56 57 D9 5D F0 D9 43 50"},
    {"VR_E_EyeDst", 0x0065DC36, "BF 50 B5 99 00"},
    {"VR_E_EyeDst2", 0x0065DC8F, "BF 90 B5 99 00"},
    {"VR_E_RecCopy1", 0x0069226E, "8D 83 10 01 00 00 68 50 B5 99 00 50"},
    {"VR_E_RecCopy2", 0x006922A3, "8D 83 50 01 00 00 68 90 B5 99 00 50"},
    {"VR_E_SepRead", 0x0065532D, "D9 05 DC CD 90 00 80 F9 01 D9 5D 18"},
    {"VR_E_ParallelBr", 0x0065535C, "84 C0 53 8B 5D 7C 0F 85 B1 04 00 00"},
    {"VR_E_SepAdd", 0x00655819, "D9 43 30 D8 45 18 D9 5B 30"},
    {"VR_E_ClearColour", 0x00655F4A, "8B 46 70 A8 02 74 7E 8B 46 78 0F B6 D0 C1 E2 10 80 7E 7B 7F"},
    {"VR_E_Glow270", 0x00656F5E, "38 1D C8 B7 99 00 75 07 8B 44 24 14 89 58 0C 89 9F 70 02 00 00"},
    {"VR_E_NoiseRng", 0x006B347C, "BE 2C C6 90 00 8B CE E8 58 59 F6 FF"},
    {"VR_E_CurWnd", 0x00621D1D, "C7 86 84 00 00 00 80 80 80 80 89 35 E4 B5 99 00"},
    {"VR_E_FrameStamp", 0x0067A929, "FF 41 08 81 41 10 AA AA 10 00"},
    {"VR_E_FovCall", 0x0046C0CC, "F3 0F 10 80 E8 08 00 00 0F 5A C0 F2 0F 59 05 68 2C 6F 00"},
    {"VR_E_FovVertical", 0x0065F9BC, "D9 47 0C 5F DC 0D 08 27 6F 00 D8 4D 0C D9 5E 14"},
    // R7: the scene-build call of XGameWnd::Render vt[18] (args cam = esi, view out = wnd+0x4A8, float wnd+0xA1C), the
    // code after it, the camera-mode test that skips 0x46C0EF (handler mode id 0x44110003), the callee 0x621A50 (ret 0xC)
    // and the camera setter 0x65F961 (rect, fov +0x18, projection distance +0x14, ret 8)
    {"VR_R7_CallHead", 0x0046C232, "D9 83 1C 0A 00 00 55 57 51 D9 1C 24 8D AB A8 04 00 00 55 56 8B CB"},
    {"VR_R7_After", 0x0046C24D, "8D 54 24 20 52 B9 D0 B1 99 00 E8 45 69 1B 00 8B F0"},
    {"VR_E_CutSkip", 0x0046C0A6, "B9 38 57 91 00 E8 F0 9A 0A 00 8D 88 98 04 00 00 E8 05 AF 04 00 3D 03 00 11 44 74 32"},
    {"VR_F_SceneBuild", 0x00621A50, "56 8B F1 8B 86 48 01 00 00 85 C0 74 35 8B 0D 40 03 99 00 85 C9 74 2B"},
    {"VR_F_SceneBuildRet", 0x00621A8E, "B0 01 EB 02 32 C0 5E C2 0C 00"},
    {"VR_F_SetVpF", 0x0065F961, "55 8B EC 56 8B F1 57 8B 7D 08 D9 07 51 D9 5E 04 D9 47 04 D9 5E 08"},
    {"VR_F_SetVpFFov", 0x0065F983, "D9 45 0C D9 5E 18 D9 45 0C DC 0D 08 27 6F 00"},
    {"VR_F_SetVpFRet", 0x0065F9CC, "5E 5D C2 08 00 55 8B EC 56 8B 75 08"},
    // H1: the EXCamera builder (vt[1] 0x65DCF6) reads target - eye (cam+0x2C - cam+0x1C) and the up vector (cam+0x3C..+0x44)
    {"VR_H1_BuilderEyeTgt", 0x0065DD05, "8D 73 2C D9 06 D8 63 1C D9 5D EC D9 46 04 D8 63 20 D9 5D F0 D9 46 08 D8 63 24 D9 5D F4"},
    {"VR_H1_BuilderUp", 0x0065DEAE, "D9 43 40 D8 4D D8 D9 43 3C D8 4D D4 DE C1 D9 43 44 D8 4D DC"},
};
// PolyEyeFix (R5 save / R3 restore of XGameWnd's immediate-polygon list header wnd+0x3CC..+0x3E8): the flush 0x660190
// tests the count at list+0 and resets the header through 0x65FE51 at its end without a keep-flag test; 0x65FE51 writes
// the 8 dwords {0,0,0,0,0,0,6,6}; the shader scene flushes wnd+0x3CC (0x6578CF); vt[17] clears it once per frame
// (0x6560CC); the window slot +0xA4 appends into it (mode 1 at +0x3E0, append 0x65FD39: global records 0x99B8E8, cap
// 0x400). A mismatch turns off only this restore (s_st.polyGate).
static const VrStereoSig kVrPolySigs[] = {
    {"VR_E_PolyFlushTail", 0x0066060C, "8B 4C 24 60 83 C4 3C E8 39 F8 FF FF 5F 5E 5B 8B E5 5D C3"},
    {"VR_E_PolyFlushHead", 0x006601A4, "33 FF 39 39 89 4C 24 24 89 44 24 2C 0F 84 62 04 00 00"},
    {"VR_E_PolyReset", 0x0065FE51, "33 D2 6A 06 58 89 51 04 89 51 0C 89 41 18 89 51 08 89 51 10 89 41 1C 89 11 89 51 14 C3"},
    {"VR_E_PolySceneCall", 0x006578BE, "8D 8E C4 03 00 00 E8 50 83 00 00 8D 8E CC 03 00 00 E8 BC 88 00 00"},
    {"VR_E_PolyVt17", 0x006560BB, "8D 8E C4 03 00 00 E8 F5 9A 00 00 8D 8E CC 03 00 00 E8 80 9D 00 00"},
    {"VR_E_PolyAppendSlot", 0x0065FF43,
     "56 FF 74 24 0C 8D B1 E0 03 00 00 FF 74 24 0C 81 C1 CC 03 00 00 C7 06 01 00 00 00 E8 D6 FD FF FF 83 26 00 5E C2"},
};
// RefractEyeFix (R5 save / R3 restore of the refraction list count wnd+0x1A8): the pass 0x6568DF reads the count +0x1A8
// and zeroes it at 0x656A52 without a keep-flag test; the scene runs the pass only with [XDisplay+0x80]==1 (0x6579D5).
// A mismatch turns off only this restore (s_st.refrGate).
static const VrStereoSig kVrRefrSigs[] = {
    {"VR_E_RefrHead", 0x006568E5, "33 FF 47 8B E9 8B B5 A8 01 00 00 57 6A 18"},
    {"VR_E_RefrReset", 0x00656A50, "5F 5E 89 9D A8 01 00 00 5D 5B 59 59 C3"},
    {"VR_E_RefrGate", 0x006579D5, "80 B8 80 00 00 00 01 0F 85 04 01 00 00 8B CE E8 F6 EE FF FF"},
};
// FlareEyeFix (FL1 + R5 / R3 / R4 word writes): the flare loop around FL1 (element in ecx, i in esi, manager in ebx across
// the call; args window [ebp+0x44], &position, &forward) and its callee 0x665B3F (ret 0xC), the view copy 0x99B1D0 of the
// list update, the projection through 0x99B310 and the pixel offset, the on-screen test on XD W / H, the component loop
// (alpha byte, ghost centre p + 2 t (c - p), the rect call vt+0xBC), the type-4 record writer (x0 / y0 = desc + window
// words +0x38 / +0x3C), the 2D allocator (chunk table +0xAC / +0xB0, record at chunk + 0x10 + used) and its only reset,
// the executor's dispatcher and record sizes, the two eye tails up to their jumps into the executor (the jumps are checked
// as sites: VrFlTailsOk), the world-pass order (builder with R6 before the env render) and the eye separation sign.
static const VrStereoSig kVrFlareSigs[] = {
    {"VR_FL_LoopHead", 0x00666142, "80 B9 E6 00 00 00 00 74 10 8D 45 48 50 8D 45 D4 50 FF 75 44"},
    {"VR_FL_LoopTail", 0x0066615B, "4E 79 CE 5F 5E 5B 83 C5 78 C9 C3"},
    {"VR_FL_ListUpd", 0x00665FD7, "55 8D 6C 24 88 81 EC 24 01 00 00 53 8B D9 83 7B 24 00 0F 84 71 01 00 00 A1 E4 B5 99 00"},
    {"VR_FL_ViewCopy", 0x00665FFC, "BE D0 B1 99 00 8D 7D 94 8D 85 54 FF FF FF F3 A5"},
    {"VR_FL_Update", 0x00665B3F, "55 8D 6C 24 94 81 EC 58 01 00 00 53 56 8B D9 8B 4D 78"},
    {"VR_FL_Project", 0x00665C42, "50 D9 43 04 8D 45 5C D9 5D 48 50 D9 43 08 D9 5D 4C D9 43 0C D9 5D 50 E8 F4 2E FD FF"},
    {"VR_FL_OnScreen", 0x00665C69, "8B 0D EC B5 99 00 D9 5D 40 D9 EE D8 55 5C DF E0 F6 C4 41 74 4E 0F B7 41 0A"},
    {"VR_FL_CompCentre", 0x00665E50, "D9 45 7C 8B 7D 74 D8 65 38 8B 07 6A 02 8B CF D8 45 7C D9 5D 2C"},
    {"VR_FL_CompLoop", 0x00665EA8, "8D 73 18 0F B6 46 07 89 45 7C DB 45 7C D8 4D 78 D8 4D 3C D9 5D 34"},
    {"VR_FL_RectCall", 0x00665FA0, "8D 4D 08 88 45 0B 8B 07 51 8B CF FF 90 BC 00 00 00 0F B7 83 E4 00 00 00"},
    {"VR_FL_Proj", 0x00638B52, "55 8B EC 83 EC 60 D9 05 40 B3 99 00 56 D9 5D A0 8B 75 0C"},
    {"VR_FL_PixOffset", 0x00457840, "8B 4C 24 08 8B 44 24 04 D9 41 08 F3 0F 10 01 D9 58 08 F3 0F 2A 0D F0 B5 99 00"},
    {"VR_FL_Rect4", 0x00660803, "55 8B EC 57 6A 20 8B F9 E8 E6 07 03 00 85 C0 74 65 8B 4D 08 C7 00 04 00 00 00"},
    {"VR_FL_Rect4Words", 0x00660838, "66 8B 57 38 66 03 51 04 5E 66 89 50 08 66 8B 57 3C 66 03 51 06 66 89 50 0A"},
    {"VR_FL_Alloc2D", 0x00690FF6, "53 56 57 8B F9 33 DB 33 C0 39 9F AC 00 00 00 76 2C 8B 8F B0 00 00 00"},
    {"VR_FL_AllocRet", 0x00691078, "8B 0E 8B 54 24 10 8D 44 31 10 03 CA 5F 89 0E C7 46 04 20 00 00 00"},
    {"VR_FL_Reset2D", 0x00621D06, "E8 6F F2 06 00 89 9E 9C 00 00 00 89 9E 94 00 00 00"},
    {"VR_FL_ExecDispatch", 0x00660A5E,
     "8B 06 48 0F 84 4C 07 00 00 48 0F 84 E0 06 00 00 48 0F 84 6E 06 00 00 48 0F 84 18 05 00 00 48 0F 84 22 01 00 00 "
     "48 0F 85 E8 07 00 00"},
    {"VR_FL_ExecT4Read", 0x00660F94,
     "8B 4E 04 0F B6 56 06 0F B6 C1 81 E1 00 FF 00 FF C1 E0 10 0B C2 0B C1 0F BF 4E 08 89 4D 74"},
    {"VR_FL_ExecT4Size", 0x006610D7, "83 6D 6C 20 83 C6 20"},
    {"VR_FL_ExecT3Size", 0x0066113F, "83 6D 6C 08 83 C4 18 83 C6 08"},
    {"VR_FL_ExecT1Size", 0x00661268, "83 6D 6C 10 83 C4 18 83 C6 10"},
    {"VR_FL_ExecTailSh", 0x00657B75, "6A 04 6A 17 E8 66 D1 00 00 83 C4 10 5F 8B CE 5E 5D 5B"},
    {"VR_FL_ExecTailFF", 0x006577DC, "F6 46 70 08 59 59 5D 5B 74 07 8B CE E8 E1 22 04 00 5F 8B CE 5E"},
    {"VR_FL_SceneOrder", 0x00621A78, "E8 AC ED FE FF FF B6 48 01 00 00 8B 0D 40 03 99 00 E8 5A DA FE FF"},
    {"VR_FL_EnvCallHead", 0x0060F55C, "8B CE E8 8A E5 FF FF 8B CE E8 52 DC FF FF 8B 8E 98 00 00 00"},
    {"VR_FL_EnvCallTail", 0x0060F575, "83 25 7C B0 99 00 00 6A 06 59 8B FB"},
    {"VR_FL_SepSign", 0x00655333, "80 F9 01 D9 5D 18"},
};
// ProjEyeFix (R5 save / R3 restore of the projector / decal list count wnd+0x180): the pass 0x65675C (only caller 0x65787D,
// in each eye's scene) tests wnd+0x70 bit 0x80000, reads the count +0x180 and the records +0x184 and zeroes the count at
// 0x6568D1 without a keep-flag test.
static const VrStereoSig kVrProjSigs[] = {
    {"VR_PJ_Head", 0x00656767, "8B 35 C8 B6 99 00 57 8B F9 F7 47 70 00 00 08 00 8B 0D EC B5 99 00"},
    {"VR_PJ_Count", 0x0065678D, "8B 9F 80 01 00 00"},
    {"VR_PJ_Data", 0x006567F7, "8B B7 84 01 00 00"},
    {"VR_PJ_Reset", 0x006568C5, "C6 05 5F B0 99 00 00 E8 96 BE 05 00 83 A7 80 01 00 00 00 5F 5E 5B"},
    {"VR_PJ_SceneCall", 0x00657876, "E8 4A 8E 05 00 8B CE E8 DA EE FF FF"},
};
// FadeEyeFix (R5 clear of the left eye): vt[17]'s fade rect through vt+0xE4 and the Z / stencil test after it; the colour
// modes are the main table's VR_E_ClearColour (0x655F4A, also required by this gate).
static const VrStereoSig kVrFadeSigs[] = {
    {"VR_FD_Quad", 0x00655FBE, "8B CC 89 01 8B 06 8B CE 89 65 FC FF 90 E4 00 00 00 F6 46 70 04"},
};
// Probes (counters only): the display's dynamic batch flush (+0x10 pending count) and its call in each scene, the bit-8
// blur overlay test; the refraction / blur block's [XD+0x80] test is RefractEyeFix's VR_E_RefrGate (also required here).
static const VrStereoSig kVrProbeSigs[] = {
    {"VR_BT_Flush", 0x006B06C5, "56 8B F1 80 7E 21 01 57 75 05 E8 66 F9 FF FF 33 FF 39 7E 10 7E 07 8B CE"},
    {"VR_BT_ProbeFlush", 0x00657870, "8B 88 FC 00 00 00 E8 4A 8E 05 00"},
    {"VR_BL_Bit8", 0x00657A75, "F6 46 74 08 74 54 E8 03 B9 05 00 A1 D0 ED AA 00"},
};

// The thunks (R6 / R7 / FL1 below); their addresses go into the site tables.
static void __fastcall VrThunk_Seam(void* wnd, void* edx, DWORD r, DWORD g, DWORD b, DWORD a, DWORD z);
static void __fastcall VrThunk_Eye1(void* wnd, void* edx);
static void __fastcall VrThunk_Eye2(void* wnd, void* edx);
static void __fastcall VrThunk_PostBuilder(void* env, void* edx, void* cam);
static char __fastcall VrThunk_WorldPass(void* wnd, void* edx, void* cam, void* viewOut, float f);
static void __fastcall VrThunk_Flare(void* el, void* edx, void* wnd, void* camPos, void* camFwd);

// Patch sites, indexed by VRRP_*. rel32 sites (thunk != NULL) write the 4 bytes after the E8; byte sites write n bytes.
struct VrSite { const char* id; DWORD addr; BYTE n; BYTE stock[5]; BYTE ours[2]; DWORD stockTarget; void* thunk; };
static const VrSite kVrSites[VRRP_ALL] = {
    {"R1", 0x00657BCF, 2, {0x74, 0x13, 0, 0, 0}, {0x90, 0x90}, 0, NULL},
    {"R2", 0x00657C53, 1, {0x09, 0, 0, 0, 0}, {0x0F, 0}, 0, NULL},
    {"R3", 0x00657C97, 5, {0xE8, 0xC6, 0xDD, 0xFF, 0xFF}, {0, 0}, 0x00655A62, (void*)&VrThunk_Seam},
    {"R4", 0x00657CB9, 5, {0xE8, 0x38, 0xFB, 0xFF, 0xFF}, {0, 0}, 0x006577F6, (void*)&VrThunk_Eye1},
    {"R5", 0x00657C88, 5, {0xE8, 0x69, 0xFB, 0xFF, 0xFF}, {0, 0}, 0x006577F6, (void*)&VrThunk_Eye2},
    {"R6", 0x0061085E, 5, {0xE8, 0x3F, 0xAA, 0xFF, 0xFF}, {0, 0}, 0x0060B2A2, (void*)&VrThunk_PostBuilder},
    {"R7", 0x0046C248, 5, {0xE8, 0x03, 0x58, 0x1B, 0x00}, {0, 0}, 0x00621A50, (void*)&VrThunk_WorldPass},
};
// R1 last on arm (the dual branch opens only once every thunk is in), first on disarm
static const int kArmOrder[VRRP_ALL] = {VRRP_R3, VRRP_R4, VRRP_R5, VRRP_R6, VRRP_R7, VRRP_R2, VRRP_R1};
static const int kDisarmOrder[VRRP_ALL] = {VRRP_R1, VRRP_R2, VRRP_R7, VRRP_R6, VRRP_R5, VRRP_R4, VRRP_R3};
// Fix sites, indexed by VRFS_*: armed after R1..R7 (VrFixSitesArm), restored before them (VrPatchesRestore, detach). Each
// belongs to one fix (kFixSiteFix): other bytes or a failed write there turn off only that fix's gate.
static const VrSite kVrFixSites[VRFS_N] = {
    {"FL1", 0x00666156, 5, {0xE8, 0xE4, 0xF9, 0xFF, 0xFF}, {0, 0}, 0x00665B3F, (void*)&VrThunk_Flare},
};
static const char* const kFixSiteFix[VRFS_N] = {"FlareEyeFix"};
static const char* const kFixSiteOff[VRFS_N] = {"lens flares stay at the engine's screen spot in both eyes"};

// ============================================================================================
// File state (device thread only)
// ============================================================================================
static VrStereoStatus s_st;            // published to g_vr.stereo by VrPublish
static bool s_armed;                   // R1..R7 patched (state ARMED)
static IDirect3DTexture9* s_eyeTex;    // shared eye texture 2W x H, A8R8G8B8, render target, DEFAULT pool
static IDirect3DSurface9* s_eyeSurf;   // its level 0
static UINT s_eyeW, s_eyeH;            // W x H per eye (= the back buffer the texture belongs to)
static bool s_eyeValid;                // the eye texture holds a complete pair of this texture generation
static DWORD s_presentStamp;           // frame stamp at the last Present (R6 phase gate)
static bool s_p1Ok;                    // R6 wrote this render's eye projections
static DWORD s_p1Stamp;                // frame stamp of that R6
static LONGLONG s_p1EndQpc;            // QPC at the end of that R6
static bool s_loop;                    // the current eye loop is XGameWnd's and runs our thunk code
static bool s_fresh;                   // this loop's eyes use this render's R6 projections (copies run)
static bool s_leftOk;                  // the left copy of this loop succeeded
static DWORD s_stamp;                  // frame stamp of this loop
static bool s_fadeNow;                 // fade-previous-frame clear mode in this loop
static bool s_noClearNow;              // no-colour-clear mode in this loop (wnd+0x70 bit 1 clear: vt[17] cleared no colour)
static bool s_bbFresh;                 // the back buffer holds a frame whose eyes reached the eye texture
static bool s_presentDue = true;       // the next desktop Present is due (MirrorMode / MirrorFps)
static int s_save270;                  // glow count XGameWnd+0x270 before eye 2
// immediate-polygon list header XGameWnd+0x3CC..+0x3E8 (count, per-mode texture / type, mode index, flags) before eye 2;
// valid for this loop's seam only when s_savePolyOk (count 1..0x400). Cleared at every R5 entry and at its seam use, so
// no snapshot of an earlier frame reaches eye 1 (the records 0x99B8E8 are never cleared, only the header)
static DWORD s_savePoly[8];
static bool s_savePolyOk;
// refraction list XGameWnd+0x1A8 (count) / +0x1AC (records) before eye 2; valid when s_saveRefrOk (count > 0, records set)
static DWORD s_save1A8, s_save1AC;
static bool s_saveRefrOk;
// projector / decal list XGameWnd+0x180 (count) / +0x184 (records) before eye 2; valid when s_saveProjOk (wnd+0x70 bit
// 0x80000 set, count > 0, records set)
static DWORD s_save180, s_save184;
static bool s_saveProjOk;
static DWORD s_saveRng;                // global RNG 0x90C62C before eye 2 (NoiseInVR sync and off)
static DWORD s_noiseWnd;               // NoiseInVR=off: the window whose +0x74 word the eye loop wrote ...
static WORD s_save74;                  // ... and the value written (kNoiseBit cleared)
static bool s_noiseCleared;            // the noise bit is cleared and waits for its restore
static bool s_faulted;                 // an exception in our thunk code (disarm + latch at the next Present)
static bool s_selfTestFailed;          // projection self-test failure (disarm + latch at the next Present)
static bool s_everPatched;             // some site holds or held our bytes in this run (detach check)
static bool s_foreignLogged[VRRP_ALL];
static bool s_fixArmed[VRFS_N];        // the fix site holds our bytes since this arm (VrFixSitesArm)
static bool s_fixForeignLogged[VRFS_N];

// FlareEyeFix (FL1): the flare quads of this render (record pointer, the engine's x0 / y0 dword at rec+8, the left and the
// right eye's dword), collected in vt[18] for the eye loop of the same render. Dropped at every Present, after R4, at
// arm and disarm; s_flUse = R5 wrote the left words (the seam and R4 act on them)
enum { VRFQ_STORE = 96, VRFQ_CHUNKS = 16, VRFQ_COMPS = 10 };
struct VrFlQuad { DWORD rec, mono, left, right; };
static VrFlQuad s_fl[VRFQ_STORE];
static UINT s_flN;
static DWORD s_flStamp;                // frame stamp of the stored quads
static bool s_flUse;
static double s_flTan[8];              // R6 of this render: left eye tan l r u d, right eye tan l r u d ...
static double s_flSep;                 // ... the eye separation ...
static DWORD s_flTanStamp;             // ... and the frame stamp of that R6
static float s_hmV[16], s_hmM[16];     // R6 of this render: the mono view 0x99B1D0 and view-projection 0x99B310 ...
static double s_hmOff[2];              // ... the pixel offset [0x99B5F0] / [0x99B5F4] ...
static DWORD s_hmStamp;                // ... and its frame stamp (the HUD eye markers, VrRenderHudEyePx)

// eye separation (R10)
static bool s_sepActive;               // [0x90CDDC] holds the value R6 wrote (s_sepWrittenBits)
static DWORD s_sepWrittenBits;

// projection checks
static bool s_asymDone;                // asymmetry check done (run or skipped) in this arm
static bool s_testValid;               // s_testTan / s_testN / s_testF hold the last self-tested values
static double s_testTan[8];            // left eye tan l r u d, right eye tan l r u d
static float s_testN, s_testF;
static bool s_stLogPending, s_stLoggedThisArm, s_stLastOk;
static bool s_nfPending; static float s_nfRaw; static DWORD s_nfLogTick;
static bool s_nfBadLogged;
static float s_projLogged[VRFOV_N + 2]; // test fov L R U D, IPD and WorldScale as last logged

// culling fov (R8)
static bool s_cullPending; static float s_cullLoggedDeg = -1.0f; static DWORD s_cullLogTick;
static bool s_cullClampPending, s_cullClampLogged; static float s_cullCoveredDeg;
// R7 world pass: the culling fov / camera mode of its last line, that line's tick, the "fields changed" line (once per arm)
static float s_passLoggedDeg = -1.0f; static DWORD s_passLoggedMode, s_passLogTick; static bool s_passChangedLogged;

// per-arm one-shot logs
static bool s_fadeLogged, s_glowLogged, s_noiseLeftLogged, s_polyLogged, s_noClearLogged;

// desktop mirror / Present skip (R9)
static char s_mirrorWhyEye[sizeof(s_st.mirrorWhy)], s_mirrorWhyFence[sizeof(s_st.mirrorWhy)];
static LONGLONG s_lastStateQpc;
static SIZE s_lastClient;
// MirrorFps schedule: when the next scheduled desktop Present is due (0 = the next one) and the rate it belongs to;
// this tick's Present time and the smoothed tick period (a decision made in the render acts on the next tick's Present)
static LONGLONG s_mirrorNextQpc, s_frameQpc, s_tickQpc;
static UINT s_mirrorSchedFps;
static bool s_stateOk = true;
static HRESULT s_lastStateHr = S_OK;
static IDirect3DQuery9* s_fence[2];
static bool s_fenceIssued[2];
static int s_fenceIdx;
static bool s_fenceFailed;
static DWORD s_fenceLogTick;

// eye texture creation
static char s_eyeWhy[128];
static char s_createWhy[96];
static DWORD s_createFailTick;
static UINT s_createFailW, s_createFailH;

// timing (R10)
static LONGLONG s_qpcFreq;
struct VrFrameTimes { LONGLONG t0, t1, seam, queue; };
static VrFrameTimes s_fr;
struct VrAcc { double cpu[5]; UINT nCpu, nQueue; double gpu[4]; UINT nGpu; }; // cpu: queue, eye2, seam, eye1, copy
static VrAcc s_acc1, s_acc10;
enum { VRTS_FREE = 0, VRTS_BUILDING, VRTS_ISSUED };
struct VrTsSet { IDirect3DQuery9* dj; IDirect3DQuery9* fq; IDirect3DQuery9* ts[5]; int state; UINT age; };
static VrTsSet s_ts[4];
static bool s_gpuReady, s_gpuFailed, s_gpuLogged;
static int s_tsCur = -1;
static UINT s_tsFrame;

// publish window and the 10 s summary
static LONGLONG s_pubQpc, s_winQpc, s_sumQpc;
static DWORD s_winStamp, s_winFresh, s_winPresents, s_sumStamp;
static bool s_pubNow;
static VrStereoStatus s_sum; // counters at the last 10 s summary

// colour filter / child windows logs (R11)
static bool s_fltSeen, s_fltPending; static float s_fltLast[3]; static DWORD s_fltMoveTick, s_fltLogTick;
static bool s_childPending, s_childSeen; static DWORD s_childMap;

// headset views (XR frames of the VR limiter)
static VrXrViews s_frameViews;         // located early in the frame (culling fov of R9 / R7)
static bool s_frameActive;             // s_frameViews holds this frame's valid views
struct VrLatch { bool valid; DWORD stamp; VrXrViews v; double ipdM; };
static VrLatch s_latch;                // H1's late latch: the views R6 builds the eyes from and the layer is submitted with
static VrViewStatus s_view;            // published to g_vr.view with the stereo publish
static DWORD s_viewPubLatches;         // s_view.latches at the last publish (active = latches since)
static double s_bg;                    // the base yaw at the last pose write (radians): the game camera's, or B of the
                                       // Mooch steering while it owns the view
static bool s_bgValid;                 // a pose write happened in this run
static DWORD s_bgStamp;                // frame stamp of that pose write
static double s_headP[3];              // head position (app space -> game axes) at the last latch with valid positions
static bool s_spacePending;            // the app space changed (a runtime move of it, a system recentre while STAGE is the
                                       // app space, or the session switched spaces): recentre at a latch at or after the
                                       // change
static bool s_p0Due;                   // a space-change recentre without valid positions: p0 is taken at the next latch
                                       // with valid positions (the last head position is in the space before the change)
static UINT s_spaceSerial;             // g_vr.xr.spaceSerial seen
static long long s_spaceTime;
static bool s_viewLogPending = true;   // the next latch logs the per-eye views (first latch of a session, a recentre)
static float s_viewLogged[2][4], s_viewLoggedCant;
static bool s_cantLogged, s_poseChangedLogged;
// eye texture GPU-done event query (issued after the right copy in an XR frame)
static IDirect3DQuery9* s_eyeQ;
static DWORD s_eyeQStamp;              // frame stamp of the pair the query belongs to
static DWORD s_eyeQFailTick;           // a failed create: retried at most every 5 s
static bool s_eyeQLogged;
// builder-call log (Settings button)
enum { VRBL_IDLE = 0, VRBL_REQUESTED, VRBL_RUNNING };
struct VrBlEntry { DWORD ret; BYTE world, render, inPass; DWORD n; };
enum { VRBL_N = 64, VRBL_PRESENTS = 300 };
static VrBlEntry s_bl[VRBL_N];
static UINT s_blN, s_blPresents;
static DWORD s_blCalls, s_blDropped;
static int s_blState;
static bool s_inPass;                  // inside the R7 thunk's 0x621A50 call

// ============================================================================================
// Small helpers
// ============================================================================================
#define VR_REL(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)

static void VrCopy(char* dst, size_t cap, const char* src) {
    if (dst && cap) _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : "");
}

static LONGLONG VrQpc() {
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    return q.QuadPart;
}
static void VrQpcInit() {
    if (s_qpcFreq > 0) return;
    LARGE_INTEGER f;
    if (QueryPerformanceFrequency(&f) && f.QuadPart > 0) s_qpcFreq = f.QuadPart;
}
static double VrQpcMs(LONGLONG d) { return s_qpcFreq > 0 ? (double)d * 1000.0 / (double)s_qpcFreq : 0.0; }

static bool VrFinite(double v) { return v == v && v < 1e30 && v > -1e30; }
static DWORD VrBits(float f) { DWORD d; memcpy(&d, &f, 4); return d; }
static float VrFloat(DWORD d) { float f; memcpy(&f, &d, 4); return f; }

static float VrClampF(float v, float lo, float hi, float def) {
    if (!(v == v)) return def;
    return v < lo ? lo : v > hi ? hi : v;
}
static void VrCfgFov(float out[VRFOV_N]) {
    for (int i = 0; i < VRFOV_N; i++)
        out[i] = VrClampF(g_vr.cfg.testFovDeg[i], kVrTestFovMinDeg, kVrTestFovMaxDeg, VrDefTestFovDeg(i));
}
static float VrCfgIpd() { return VrClampF(g_vr.cfg.testIpdMm, 0.0f, kVrTestIpdMaxMm, kDefVrTestIpdMm); }
static float VrCfgMargin() { return VrClampF(g_vr.cfg.cullMarginDeg, 0.0f, kVrCullMarginMaxDeg, kDefVrCullMarginDeg); }
static UINT VrCfgMirrorFps() { return g_vr.cfg.mirrorFps > kVrMirrorFpsMax ? kVrMirrorFpsMax : g_vr.cfg.mirrorFps; }
static UINT VrCfgNoise() { return g_vr.cfg.noise < VRN_COUNT ? g_vr.cfg.noise : (UINT)VRN_SYNC; }
static UINT VrCfgFlares() { return g_vr.cfg.flares < VRFL_COUNT ? g_vr.cfg.flares : (UINT)VRFL_EYE; }
static float VrCfgFlareAlpha() { return VrClampF(g_vr.cfg.flareAlpha, 0.0f, 1.0f, kDefVrFlareAlpha); }
static float VrCfgWorldScale() { return VrClampF(g_vr.cfg.worldScale, kVrWorldScaleMin, kVrWorldScaleMax, kDefVrWorldScale); }
static float VrSepFor(float ipdMm) { return VrCfgWorldScale() * ipdMm / 2000.0f; }
// Stereo is wanted: the Stereo key, or a headset stint of the VR mode controller
static bool VrWant() { return g_vr.cfg.stereo != 0 || VrCoreWantsStereo(); }
static const DWORD kCamBuildSlot = 0x007225EC, kCamBuild = 0x0065DCF6; // EXCamera vt[1] (builder, thiscall, ret 4)
typedef DWORD(__fastcall* VrCamBuild_t)(void* cam, void* edx, DWORD a);

// SEH-guarded game memory access (no game call, no D3D call inside)
static bool VrRd32(DWORD a, DWORD* v) {
    __try {
        if (!Readable((const void*)a, 4)) return false;
        *v = Rd(a);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static bool VrRd8(DWORD a, BYTE* v) {
    __try {
        if (!Readable((const void*)a, 1)) return false;
        *v = *(const volatile BYTE*)a;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static bool VrRdF(DWORD a, float* v) {
    DWORD d = 0;
    if (!VrRd32(a, &d)) return false;
    *v = VrFloat(d);
    return true;
}
static bool VrWr32(DWORD a, DWORD v) {
    __try {
        if (!Readable((const void*)a, 4)) return false;
        *(volatile DWORD*)a = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
// wnd == [0x912784] (XGameWnd)
static bool VrIsGameWnd(void* wnd) {
    DWORD gw = 0;
    return wnd && VrRd32(kGameWndPtr, &gw) && gw == (DWORD)wnd;
}

// Lines from render code: formatted into a small queue (no file I/O there), written by VrRenderFrame at the next Present.
enum { VRQ_N = 8, VRQ_LEN = 320 };
static char s_qLines[VRQ_N][VRQ_LEN];
static UINT s_qHead, s_qCount, s_qDropped;
static void VrQLog(const char* fmt, ...) {
    if (s_qCount >= VRQ_N) { s_qDropped++; return; }
    char* line = s_qLines[(s_qHead + s_qCount) % VRQ_N];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, VRQ_LEN, _TRUNCATE, fmt, ap);
    va_end(ap);
    s_qCount++;
}
static void VrQFlush() {
    while (s_qCount) {
        VrLog("%s", s_qLines[s_qHead]);
        s_qHead = (s_qHead + 1) % VRQ_N;
        s_qCount--;
    }
    if (s_qDropped) {
        VrLog("vr-render: %u deferred log lines dropped (queue full)", s_qDropped);
        s_qDropped = 0;
    }
}

// A caught exception in our own render-path code: stereo falls back to the stock path for the rest of the frame and
// VrRenderFrame disarms (latched) at the next Present.
static void VrFault(const char* where) {
    if (!s_faulted) {
        s_faulted = true;
        s_st.faulted = true;
        VrCopy(s_st.faultWhere, sizeof(s_st.faultWhere), where);
        VrQLog("vr-render: exception in %s: stereo stops at the next frame", where);
    }
    s_loop = false;
}

static const char* VrFmtName(DWORD f) {
    return f == D3DFMT_X8R8G8B8 ? "X8R8G8B8" : f == D3DFMT_A8R8G8B8 ? "A8R8G8B8" : "?";
}

static bool VrClientSize(SIZE* s) {
    const HWND h = VrD3d9GameWindow();
    RECT rc;
    if (!h || !GetClientRect(h, &rc)) return false;
    s->cx = rc.right - rc.left;
    s->cy = rc.bottom - rc.top;
    return true;
}

// ============================================================================================
// R2 / R3. Patch sites: state, writes, restores
// ============================================================================================
static int VrSiteState(const VrSite& s) {
    __try {
        if (!Readable((const void*)s.addr, s.n)) return VRPS_FOREIGN;
        const BYTE* p = (const BYTE*)s.addr;
        if (s.thunk) {
            if (p[0] != 0xE8) return VRPS_FOREIGN;
            LONG rel;
            memcpy(&rel, p + 1, 4);
            const DWORD dest = s.addr + 5 + (DWORD)rel;
            if (dest == s.stockTarget) return VRPS_STOCK;
            if (dest == (DWORD)s.thunk) return VRPS_OURS;
            return VRPS_FOREIGN;
        }
        if (!memcmp(p, s.stock, s.n)) return VRPS_STOCK;
        if (!memcmp(p, s.ours, s.n)) return VRPS_OURS;
        return VRPS_FOREIGN;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return VRPS_FOREIGN;
    }
}
static int VrSiteState(int i) { return VrSiteState(kVrSites[i]); }

static void VrSiteHex(const VrSite& s, char* buf, size_t cap) {
    BYTE b[5] = {0, 0, 0, 0, 0};
    bool ok = false;
    __try {
        if (Readable((const void*)s.addr, s.n)) {
            memcpy(b, (const void*)s.addr, s.n);
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (!ok) { VrCopy(buf, cap, "unreadable"); return; }
    buf[0] = 0;
    for (int k = 0; k < s.n; k++) {
        char t[4];
        _snprintf_s(t, sizeof(t), _TRUNCATE, k ? " %02X" : "%02X", b[k]);
        strncat_s(buf, cap, t, _TRUNCATE);
    }
}

// The raw write (no state check, no log: also used from DllMain). rel32 sites: the 4 bytes after the E8; byte sites: n bytes.
static bool VrSiteWriteRaw(const VrSite& s, bool ours) {
    BYTE buf[4];
    DWORD at;
    SIZE_T len;
    if (s.thunk) {
        const DWORD dest = ours ? (DWORD)s.thunk : s.stockTarget;
        const LONG rel = (LONG)(dest - (s.addr + 5));
        memcpy(buf, &rel, 4);
        at = s.addr + 1;
        len = 4;
    } else {
        memcpy(buf, ours ? s.ours : s.stock, s.n);
        at = s.addr;
        len = s.n;
    }
    DWORD old;
    if (!VirtualProtect((void*)at, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)at, buf, len);
    VirtualProtect((void*)at, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (const void*)s.addr, s.n);
    return true;
}
static bool VrSiteWriteRaw(int i, bool ours) { return VrSiteWriteRaw(kVrSites[i], ours); }

// Arm: STOCK -> OURS; disarm: OURS -> STOCK. 2 = written, 1 = already as wanted, 0 = other bytes (left), -1 = write failed.
// Other bytes are logged once per site (*foreignLogged).
static int VrSiteSetAt(const VrSite& s, bool* foreignLogged, bool ours) {
    const int st = VrSiteState(s);
    if (st == (ours ? VRPS_OURS : VRPS_STOCK)) return 1;
    if (st == VRPS_FOREIGN) {
        if (!*foreignLogged) {
            char hex[24];
            VrSiteHex(s, hex, sizeof(hex));
            VrLog("vr-render: patch %s 0x%08X holds other bytes (%s): left as it is", s.id, s.addr, hex);
            *foreignLogged = true;
        }
        return 0;
    }
    if (!VrSiteWriteRaw(s, ours)) {
        VrLog("vr-render: patch %s 0x%08X: VirtualProtect failed (%lu)", s.id, s.addr, GetLastError());
        return -1;
    }
    if (ours) s_everPatched = true;
    return 2;
}
static int VrSiteSet(int i, bool ours) { return VrSiteSetAt(kVrSites[i], &s_foreignLogged[i], ours); }

// Arm order; a failure puts back the sites written so far (reverse order). -1 = every site ours, else the failed index.
static int VrSitesArm() {
    int written[VRRP_ALL];
    int nw = 0;
    for (int k = 0; k < VRRP_ALL; k++) {
        const int i = kArmOrder[k];
        const int r = VrSiteSet(i, true);
        if (r == 2) { written[nw++] = i; continue; }
        if (r == 1) continue;
        while (nw > 0) VrSiteSet(written[--nw], false);
        return i;
    }
    return -1;
}

// Disarm order: OURS -> STOCK; *notOurs counts sites with other bytes (left) and failed writes.
static void VrSitesRestore(UINT* restored, UINT* notOurs) {
    *restored = 0;
    *notOurs = 0;
    for (int k = 0; k < VRRP_ALL; k++) {
        const int i = kDisarmOrder[k];
        const int r = VrSiteSet(i, false);
        if (r == 2) (*restored)++;
        else if (r <= 0) (*notOurs)++;
    }
}

static void VrPatchStates() {
    for (int i = 0; i < VRRP_ALL; i++) s_st.patch[i] = (BYTE)VrSiteState(i);
    for (int k = 0; k < VRFS_N; k++) s_st.fixPatch[k] = (BYTE)VrSiteState(kVrFixSites[k]);
}

// The gate a fix site belongs to (FL1 -> FlareEyeFix)
static VrGate* VrFixSiteGate(int k) { return k == VRFS_FL1 ? &s_st.flareGate : NULL; }

// A fix's gate off for the rest of the run (FL1 with other bytes, a failed write, another writer, a moved eye-tail jump)
static void VrFixGateOff(int k, const char* why) {
    VrGate* g = VrFixSiteGate(k);
    if (!g || !g->ok) return;
    g->ok = false;
    VrCopy(g->why, sizeof(g->why), why);
    VrLog("vr-render: %s off (%s): %s", kFixSiteFix[k], why, kFixSiteOff[k]);
    s_pubNow = true;
}

// SEH: the target of an E9 rel32 jump at 'at'
static bool VrJmpTarget(DWORD at, DWORD* dest) {
    __try {
        if (!Readable((const void*)at, 5) || *(const volatile BYTE*)at != 0xE9) return false;
        LONG rel;
        memcpy(&rel, (const void*)(at + 1), 4);
        *dest = at + 5 + (DWORD)rel;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// FlareEyeFix relies on XGameWnd's 2D list running at the end of each eye's scene: both eye-tail jumps reach the executor
static bool VrFlTailsOk(char* why, size_t cap) {
    for (int i = 0; i < 2; i++) {
        DWORD dest = 0;
        if (VrJmpTarget(kFlTailJmp[i], &dest) && dest == kExec2D) continue;
        _snprintf_s(why, cap, _TRUNCATE, "eye-tail jump 0x%08X does not reach the 2D executor 0x%08X", kFlTailJmp[i],
                    kExec2D);
        return false;
    }
    return true;
}

// After R1..R7 (VrArm): each fix site whose gate passed goes STOCK -> OURS. Other bytes, a failed write or a moved eye-tail
// jump turn off only that fix's gate (logged); stereo arms either way.
static void VrFixSitesArm() {
    for (int k = 0; k < VRFS_N; k++) {
        s_fixArmed[k] = false;
        const VrGate* g = VrFixSiteGate(k);
        if (!g || !g->ok) continue;
        char why[96] = "";
        if (k == VRFS_FL1 && !VrFlTailsOk(why, sizeof(why))) {
            VrFixGateOff(k, why);
            continue;
        }
        const VrSite& s = kVrFixSites[k];
        const int r = VrSiteSetAt(s, &s_fixForeignLogged[k], true);
        if (r >= 1) {
            s_fixArmed[k] = true;
            continue;
        }
        if (r == 0) _snprintf_s(why, sizeof(why), _TRUNCATE, "patch site %s 0x%08X holds other bytes", s.id, s.addr);
        else _snprintf_s(why, sizeof(why), _TRUNCATE, "patch site %s 0x%08X: write failed", s.id, s.addr);
        VrFixGateOff(k, why);
    }
}

// OURS -> STOCK (logging); *notOurs counts sites with other bytes (left) and failed writes
static void VrFixSitesRestore(UINT* restored, UINT* notOurs) {
    for (int k = 0; k < VRFS_N; k++) {
        const int r = VrSiteSetAt(kVrFixSites[k], &s_fixForeignLogged[k], false);
        s_fixArmed[k] = false;
        if (r == 2) (*restored)++;
        else if (r <= 0) (*notOurs)++;
    }
}

// One required row of another table (by name): a mismatch or a missing row turns the gate off
static void VrFixGateReuse(VrGate* g, const VrStereoSig* sigs, size_t n, const char* name) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(sigs[i].name, name) != 0) continue;
        if (BytesAt(sigs[i].addr, sigs[i].bytes)) return;
        break;
    }
    if (!g->ok) return;
    g->ok = false;
    _snprintf_s(g->why, sizeof(g->why), _TRUNCATE, "signature %s mismatch", name);
}

// One per-fix gate: every signature of the table matches (why = the first mismatch, each mismatch logged)
static VrGate VrFixGate(const VrStereoSig* sigs, size_t n, const char* fix) {
    VrGate g;
    memset(&g, 0, sizeof(g));
    for (size_t i = 0; i < n; i++) {
        if (BytesAt(sigs[i].addr, sigs[i].bytes)) continue;
        VrLog("vr-render: sig MISMATCH %s @0x%08X (%s off)", sigs[i].name, sigs[i].addr, fix);
        if (!g.why[0]) _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "signature %s mismatch", sigs[i].name);
    }
    g.ok = !g.why[0];
    return g;
}

// Static gate (once, first VrRenderFrame): known build, VRG_EX, every stereo signature, no site holding other bytes.
// The PolyEyeFix / RefractEyeFix gates are evaluated with it and refuse only their own restore.
static void VrStereoEvalGate() {
    VrGate g;
    memset(&g, 0, sizeof(g));
    char sigWhy[96] = "";
    for (size_t i = 0; i < sizeof(kVrStereoSigs) / sizeof(kVrStereoSigs[0]); i++) {
        const VrStereoSig& s = kVrStereoSigs[i];
        if (BytesAt(s.addr, s.bytes)) continue;
        VrLog("vr-render: sig MISMATCH %s @0x%08X", s.name, s.addr);
        if (!sigWhy[0]) _snprintf_s(sigWhy, sizeof(sigWhy), _TRUNCATE, "signature %s mismatch", s.name);
    }
    int foreign = -1;
    for (int i = 0; i < VRRP_ALL && foreign < 0; i++)
        if (VrSiteState(i) == VRPS_FOREIGN) foreign = i;
    if (!IsKnownBuild()) VrCopy(g.why, sizeof(g.why), "build not recognised");
    else if (!g_vr.gate[VRG_EX].ok) _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "gate EX refused (%s)", g_vr.gate[VRG_EX].why);
    else if (sigWhy[0]) VrCopy(g.why, sizeof(g.why), sigWhy);
    else if (foreign >= 0)
        _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "patch site R%d 0x%08X holds other bytes", foreign + 1,
                    kVrSites[foreign].addr);
    else g.ok = true;
    s_st.gate = g;
    s_st.polyGate = VrFixGate(kVrPolySigs, sizeof(kVrPolySigs) / sizeof(kVrPolySigs[0]), "PolyEyeFix");
    s_st.refrGate = VrFixGate(kVrRefrSigs, sizeof(kVrRefrSigs) / sizeof(kVrRefrSigs[0]), "RefractEyeFix");
    s_st.flareGate = VrFixGate(kVrFlareSigs, sizeof(kVrFlareSigs) / sizeof(kVrFlareSigs[0]), "FlareEyeFix");
    if (s_st.flareGate.ok) {
        if (VrSiteState(kVrFixSites[VRFS_FL1]) == VRPS_FOREIGN)
            _snprintf_s(s_st.flareGate.why, sizeof(s_st.flareGate.why), _TRUNCATE, "patch site FL1 0x%08X holds other bytes",
                        kVrFixSites[VRFS_FL1].addr);
        else VrFlTailsOk(s_st.flareGate.why, sizeof(s_st.flareGate.why));
        s_st.flareGate.ok = !s_st.flareGate.why[0];
    }
    s_st.projGate = VrFixGate(kVrProjSigs, sizeof(kVrProjSigs) / sizeof(kVrProjSigs[0]), "ProjEyeFix");
    s_st.fadeGate = VrFixGate(kVrFadeSigs, sizeof(kVrFadeSigs) / sizeof(kVrFadeSigs[0]), "FadeEyeFix");
    VrFixGateReuse(&s_st.fadeGate, kVrStereoSigs, sizeof(kVrStereoSigs) / sizeof(kVrStereoSigs[0]), "VR_E_ClearColour");
    s_st.probeGate = VrFixGate(kVrProbeSigs, sizeof(kVrProbeSigs) / sizeof(kVrProbeSigs[0]), "probes");
    VrFixGateReuse(&s_st.probeGate, kVrRefrSigs, sizeof(kVrRefrSigs) / sizeof(kVrRefrSigs[0]), "VR_E_RefrGate");
    s_st.gateDone = true;
    VrPatchStates();
    if (g.ok) VrLog("vr-render: gate: STEREO ok");
    else VrLog("vr-render: gate: STEREO REFUSED (%s)", g.why);
    if (!s_st.polyGate.ok) VrLog("vr-render: PolyEyeFix refused (%s): sign text and list polygons stay in the left eye",
                                 s_st.polyGate.why);
    if (!s_st.refrGate.ok) VrLog("vr-render: RefractEyeFix refused (%s): refraction stays in the left eye", s_st.refrGate.why);
    if (!s_st.flareGate.ok)
        VrLog("vr-render: FlareEyeFix refused (%s): lens flares stay at the engine's screen spot in both eyes",
              s_st.flareGate.why);
    if (!s_st.projGate.ok) VrLog("vr-render: ProjEyeFix refused (%s): the projector list stays in the left eye", s_st.projGate.why);
    if (!s_st.fadeGate.ok)
        VrLog("vr-render: FadeEyeFix refused (%s): without a colour clear the left eye draws over the last desktop frame",
              s_st.fadeGate.why);
    if (!s_st.probeGate.ok) VrLog("vr-render: eye-difference probes refused (%s)", s_st.probeGate.why);
    s_pubNow = true;
}

// ============================================================================================
// Noise bit and eye separation restores (memory only)
// ============================================================================================
// 1 = written back, 0 = the window or its +0x74 word changed since the eye loop wrote it (left), -1 = exception
static int VrNoiseWriteBack(WORD* cur) {
    __try {
        *cur = 0;
        if (!s_noiseWnd || Rd(kGameWndPtr) != s_noiseWnd || !Readable((const void*)(s_noiseWnd + 0x74), 2)) return 0;
        volatile WORD* p = (volatile WORD*)(s_noiseWnd + 0x74);
        *cur = *p;
        if (*cur != s_save74) return 0;
        *p = (WORD)(s_save74 | kNoiseBit);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The one restore of the noise bit (NoiseInVR=off): compare-before-write, logged once per arm when left to the game.
static void VrNoiseRestore(const char* where) {
    if (!s_noiseCleared) return;
    WORD cur = 0;
    const int r = VrNoiseWriteBack(&cur);
    s_noiseCleared = false;
    if (r != 1 && !s_noiseLeftLogged) {
        s_noiseLeftLogged = true;
        VrQLog("vr-render: noise bit left as the game set it (XGameWnd+0x74 = 0x%04X, %s)", (unsigned)cur, where);
    }
}

// [0x90CDDC] back to the game's value while it holds the value R6 wrote (else the game wrote it: left)
static void VrSepRestore() {
    if (!s_sepActive) return;
    DWORD cur = 0;
    if (s_st.sepSavedOk && VrRd32(kSep, &cur) && cur == s_sepWrittenBits) VrWr32(kSep, VrBits(s_st.sepSaved));
    s_sepActive = false;
}

// Everything the arm wrote, back (VrDisarm, the armed branch of VrRenderOnDeviceGone): the fix sites, R1..R7 (disarm
// order), the eye separation, the noise bit, the culling-fov hook. *restored / *notOurs count both site tables.
static void VrPatchesRestore(const char* where, UINT* restored, UINT* notOurs) {
    UINT fr = 0, fn = 0;
    VrFixSitesRestore(&fr, &fn);
    VrSitesRestore(restored, notOurs);
    *restored += fr;
    *notOurs += fn;
    VrSepRestore();
    VrNoiseRestore(where);
    ProxyVrFovHook(false);
}

// ============================================================================================
// Render objects
// ============================================================================================
static void VrTimingRelease() {
    for (int k = 0; k < 4; k++) {
        VrTsSet& s = s_ts[k];
        VR_REL(s.dj);
        VR_REL(s.fq);
        for (int i = 0; i < 5; i++) VR_REL(s.ts[i]);
        s.state = VRTS_FREE;
        s.age = 0;
    }
    s_gpuReady = false;
    s_tsCur = -1;
}

static void VrFenceRelease() {
    VR_REL(s_fence[0]);
    VR_REL(s_fence[1]);
    s_fenceIssued[0] = s_fenceIssued[1] = false;
    s_fenceIdx = 0;
}

static bool VrHolds() { return s_eyeTex || s_eyeSurf || s_eyeQ || s_fence[0] || s_fence[1] || s_gpuReady; }

// Only ARMED holds the eye texture, its event query, the fences and the timing queries: every way out of ARMED and every
// block releases them.
static void VrReleaseObjects() {
    VR_REL(s_eyeQ);
    s_eyeQStamp = 0;
    VR_REL(s_eyeSurf);
    VR_REL(s_eyeTex);
    VrFenceRelease();
    VrTimingRelease();
    s_eyeValid = false;
    s_bbFresh = false;
    s_st.eyeOk = false;
    s_st.eyeHandle = 0;
    s_pubNow = true;
}

// ============================================================================================
// R5. Eye texture
// ============================================================================================
// The eye texture's event query (VrRenderEyeWait); a failed create is logged once and retried at most every 5 s.
static void VrEyeQueryEnsure(IDirect3DDevice9* dev) {
    if (s_eyeQ || !s_eyeTex) return;
    if (s_eyeQFailTick && GetTickCount() - s_eyeQFailTick < 5000) return;
    const HRESULT hr = dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_eyeQ);
    if (SUCCEEDED(hr) && s_eyeQ) {
        s_eyeQFailTick = 0;
        s_eyeQStamp = 0;
        return;
    }
    VR_REL(s_eyeQ);
    s_eyeQFailTick = GetTickCount() | 1;
    if (!s_eyeQLogged) {
        s_eyeQLogged = true;
        VrLog("vr-render: eye texture event query not available (0x%08X): no eyes reach the headset", (unsigned)hr);
    }
}

// NULL = the eye texture matches the back buffer; else why not (static text).
static const char* VrEyeEnsure(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = NULL;
    HRESULT hr = dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    if (FAILED(hr) || !bb) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "eye texture: GetBackBuffer 0x%08X", (unsigned)hr);
        return s_eyeWhy;
    }
    D3DSURFACE_DESC d;
    memset(&d, 0, sizeof(d));
    hr = bb->GetDesc(&d);
    bb->Release();
    if (FAILED(hr)) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "eye texture: back-buffer GetDesc 0x%08X", (unsigned)hr);
        return s_eyeWhy;
    }
    if (d.MultiSampleType != D3DMULTISAMPLE_NONE) return "multisampled back buffer (game AA): stereo needs MSAA off";
    if (d.Format != D3DFMT_X8R8G8B8 && d.Format != D3DFMT_A8R8G8B8) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "back-buffer format %d: stereo needs X8R8G8B8 or A8R8G8B8",
                    (int)d.Format);
        return s_eyeWhy;
    }
    const UINT W = d.Width, H = d.Height;
    if (s_eyeTex && s_eyeSurf && s_eyeW == W && s_eyeH == H) return NULL;
    // a failed CreateTexture at this size is retried at most once per second
    if (s_createFailTick && GetTickCount() - s_createFailTick < 1000 && s_createFailW == W && s_createFailH == H)
        return s_createWhy;
    D3DCAPS9 caps;
    memset(&caps, 0, sizeof(caps));
    hr = dev->GetDeviceCaps(&caps);
    if (FAILED(hr)) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "eye texture: GetDeviceCaps 0x%08X", (unsigned)hr);
        return s_eyeWhy;
    }
    if (2 * W > caps.MaxTextureWidth || H > caps.MaxTextureHeight) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "eye texture %ux%u above the device's texture limit %ux%u",
                    2 * W, H, (unsigned)caps.MaxTextureWidth, (unsigned)caps.MaxTextureHeight);
        return s_eyeWhy;
    }
    IDirect3D9* d3d = VrD3d9ExObject();
    if (!d3d) return "eye texture: no IDirect3D9Ex object";
    const UINT ad = g_vr.d3d.adapter;
    hr = d3d->CheckDeviceFormat(ad, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DUSAGE_RENDERTARGET, D3DRTYPE_TEXTURE,
                                D3DFMT_A8R8G8B8);
    if (FAILED(hr)) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "A8R8G8B8 render-target textures not supported (0x%08X)",
                    (unsigned)hr);
        return s_eyeWhy;
    }
    // A copy within one format needs no conversion (StretchRect between equal formats).
    const bool convOk = d.Format == D3DFMT_A8R8G8B8 ||
                        SUCCEEDED(d3d->CheckDeviceFormatConversion(ad, D3DDEVTYPE_HAL, d.Format, D3DFMT_A8R8G8B8));
    if (!convOk) {
        _snprintf_s(s_eyeWhy, sizeof(s_eyeWhy), _TRUNCATE, "StretchRect %s -> A8R8G8B8 not supported", VrFmtName(d.Format));
        return s_eyeWhy;
    }
    const bool convBackOk = d.Format == D3DFMT_A8R8G8B8 ||
                            SUCCEEDED(d3d->CheckDeviceFormatConversion(ad, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, d.Format));
    VR_REL(s_eyeQ);
    s_eyeQStamp = 0;
    VR_REL(s_eyeSurf);
    VR_REL(s_eyeTex);
    s_eyeValid = false;
    HANDLE h = NULL;
    IDirect3DTexture9* tex = NULL;
    IDirect3DSurface9* surf = NULL;
    hr = dev->CreateTexture(2 * W, H, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, &h);
    if (SUCCEEDED(hr) && tex) hr = tex->GetSurfaceLevel(0, &surf);
    if (FAILED(hr) || !tex || !surf) {
        VR_REL(surf);
        VR_REL(tex);
        s_createFailTick = GetTickCount() | 1;
        s_createFailW = W;
        s_createFailH = H;
        s_st.eyeHr = FAILED(hr) ? hr : E_FAIL;
        _snprintf_s(s_createWhy, sizeof(s_createWhy), _TRUNCATE, "eye texture: CreateTexture 0x%08X", (unsigned)s_st.eyeHr);
        s_pubNow = true;
        return s_createWhy;
    }
    s_createFailTick = 0;
    s_eyeTex = tex;
    s_eyeSurf = surf;
    s_eyeW = W;
    s_eyeH = H;
    s_eyeValid = false;
    VrStereoStatus& s = s_st;
    s.eyeGen++;
    s.eyeOk = true;
    s.eyeW = W;
    s.eyeH = H;
    s.eyeFmt = D3DFMT_A8R8G8B8;
    s.eyeHandle = (DWORD)h;
    s.eyeHr = hr;
    s.convOk = convOk;
    s.convBackOk = convBackOk;
    s.stretchFromTex = (caps.DevCaps2 & D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES) != 0;
    s.stretchLinear = (caps.StretchRectFilterCaps & D3DPTFILTERCAPS_MINFLINEAR) != 0;
    s.bbW = W;
    s.bbH = H;
    s.bbFmt = (DWORD)d.Format;
    IDirect3DSurface9* rt = NULL;
    IDirect3DSurface9* bb2 = NULL;
    dev->GetRenderTarget(0, &rt);
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb2);
    s.rtIsBb = rt && rt == bb2;
    VR_REL(rt);
    VR_REL(bb2);
    s_eyeQFailTick = 0;
    VrEyeQueryEnsure(dev);
    s_pubNow = true;
    VrLog("vr-render: eye texture %ux%u A8R8G8B8 shared handle 0x%08X (gen %u; back buffer %ux%u fmt %d; StretchRect from "
          "textures %s, back to fmt %d %s, filter %s)",
          2 * W, H, (unsigned)s.eyeHandle, s.eyeGen, W, H, (int)d.Format, s.stretchFromTex ? "yes" : "no", (int)d.Format,
          convBackOk ? "ok" : "not supported", s.stretchLinear ? "LINEAR" : "POINT");
    VrVaLog("eye texture");
    return NULL;
}

// ============================================================================================
// R10. Timing: CPU (QPC) per frame, GPU timestamp sets read back at Present without waiting
// ============================================================================================
static void VrTimingCreate(IDirect3DDevice9* dev) {
    HRESULT hr = S_OK;
    for (int k = 0; k < 4 && SUCCEEDED(hr); k++) {
        VrTsSet& s = s_ts[k];
        hr = dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &s.dj);
        if (SUCCEEDED(hr)) hr = dev->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &s.fq);
        for (int i = 0; i < 5 && SUCCEEDED(hr); i++) hr = dev->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &s.ts[i]);
        s.state = VRTS_FREE;
        s.age = 0;
    }
    if (FAILED(hr)) {
        VrTimingRelease();
        s_gpuFailed = true;
        if (!s_gpuLogged) {
            s_gpuLogged = true;
            VrLog("vr-render: GPU timestamps not available (0x%08X)", (unsigned)hr);
        }
        return;
    }
    s_gpuReady = true;
}

static void VrTsBegin() {
    s_tsCur = -1;
    if (!s_gpuReady) return;
    const int k = (int)(s_tsFrame++ % 4);
    VrTsSet& s = s_ts[k];
    if (s.state != VRTS_FREE) return; // its data is not back yet: this frame has CPU times only
    s.dj->Issue(D3DISSUE_BEGIN);
    s.ts[0]->Issue(D3DISSUE_END);
    s.state = VRTS_BUILDING;
    s_tsCur = k;
}
static void VrTsIssue(int i) {
    if (s_tsCur >= 0) s_ts[s_tsCur].ts[i]->Issue(D3DISSUE_END);
}
static void VrTsEnd() {
    if (s_tsCur < 0) return;
    VrTsSet& s = s_ts[s_tsCur];
    s.ts[4]->Issue(D3DISSUE_END);
    s.dj->Issue(D3DISSUE_END);
    s.fq->Issue(D3DISSUE_END);
    s.state = VRTS_ISSUED;
    s.age = 0;
    s_tsCur = -1;
}

static void VrAccAddCpu(const LONGLONG part[5]) {
    VrAcc* a[2] = {&s_acc1, &s_acc10};
    for (int j = 0; j < 2; j++) {
        if (part[0] >= 0) { a[j]->cpu[0] += VrQpcMs(part[0]); a[j]->nQueue++; }
        for (int i = 1; i < 5; i++) a[j]->cpu[i] += VrQpcMs(part[i] > 0 ? part[i] : 0);
        a[j]->nCpu++;
    }
}

// Present: each issued set read with GetData(..., 0) (no flush, never waits); a set without data after 8 Presents is
// dropped; a set whose loop did not finish is freed (its disjoint query never ended, so it is not read).
static void VrTimingReadBack() {
    if (!s_gpuReady) return;
    s_tsCur = -1;
    for (int k = 0; k < 4; k++) {
        VrTsSet& s = s_ts[k];
        if (s.state == VRTS_BUILDING) { s.state = VRTS_FREE; continue; }
        if (s.state != VRTS_ISSUED) continue;
        BOOL disjoint = FALSE;
        UINT64 freq = 0, t[5] = {0, 0, 0, 0, 0};
        HRESULT hr = s.dj->GetData(&disjoint, sizeof(disjoint), 0);
        if (hr == S_OK) hr = s.fq->GetData(&freq, sizeof(freq), 0);
        for (int i = 0; i < 5 && hr == S_OK; i++) hr = s.ts[i]->GetData(&t[i], sizeof(t[i]), 0);
        if (hr == S_FALSE) {
            if (++s.age >= 8) s.state = VRTS_FREE;
            continue;
        }
        if (FAILED(hr)) { // a query in error must be recreated: all sets go, the next Present creates them again
            VrTimingRelease();
            return;
        }
        s.state = VRTS_FREE;
        if (disjoint || !freq) continue;
        bool mono = true;
        for (int i = 0; i < 4; i++) mono = mono && t[i + 1] >= t[i];
        if (!mono) continue;
        VrAcc* a[2] = {&s_acc1, &s_acc10};
        for (int j = 0; j < 2; j++) {
            for (int i = 0; i < 4; i++) a[j]->gpu[i] += (double)(t[i + 1] - t[i]) * 1000.0 / (double)freq;
            a[j]->nGpu++;
        }
    }
}

// ============================================================================================
// R7. Projections: eye matrices, self-test, asymmetry check
// ============================================================================================
// Signed edge tangents of one eye (OpenXR style: left / down negative): left eye aL = -L, aR = +R, aU = +U, aD = -D;
// the right eye mirrors left and right. tan4 = {tan aL, tan aR, tan aU, tan aD}.
static void VrEyeTangents(bool left, const float fov[VRFOV_N], double tan4[4]) {
    const double L = fov[VRFOV_LEFT] * kDeg, R = fov[VRFOV_RIGHT] * kDeg, U = fov[VRFOV_UP] * kDeg, D = fov[VRFOV_DOWN] * kDeg;
    tan4[0] = tan(left ? -L : -R);
    tan4[1] = tan(left ? R : L);
    tan4[2] = tan(U);
    tan4[3] = tan(-D);
}

// Headset fovs: the four angles of a view are finite, within +-89 degrees, l < r and d < u (else the view is not used)
static const double kVrFovMaxRad = 89.0 * kDeg;
static bool VrFovOk(const VrXrFov& f) {
    const double a[4] = {f.l, f.r, f.u, f.d};
    for (int i = 0; i < 4; i++)
        if (!VrFinite(a[i]) || fabs(a[i]) > kVrFovMaxRad) return false;
    return f.l < f.r && f.d < f.u;
}
static bool VrViewsUsable(const VrXrViews* v) { return v && v->ok && VrFovOk(v->fov[0]) && VrFovOk(v->fov[1]); }
// OpenXR angles -> tan4 {tan l, tan r, tan u, tan d} (the format of VrEyeTangents)
static void VrFovTangents(const VrXrFov& f, double tan4[4]) {
    tan4[0] = tan((double)f.l);
    tan4[1] = tan((double)f.r);
    tan4[2] = tan((double)f.u);
    tan4[3] = tan((double)f.d);
}

// The engine's builder 0x65D9EC (_31 = +(l+r)/(r-l), w = +z, so its l / r / b / t are the negated edges x n) and its
// rescale 0x65D938: the vertex-shader fog sees the same clip z as the mono projection at this n / f.
static void VrBuildEye(const double tan4[4], float n, float f, float* m) {
    const float l = (float)(-n * tan4[1]), r = (float)(-n * tan4[0]), b = (float)(-n * tan4[2]), t = (float)(-n * tan4[3]);
    o_Build(m, l, r, b, t, n, f);
    o_Rescale(m);
}

// clip = [x y z 1] M (row vectors, M[i][j] = m[4 i + j])
static void VrClip(const float* m, double x, double y, double z, double c[4]) {
    for (int j = 0; j < 4; j++) c[j] = x * m[j] + y * m[4 + j] + z * m[8 + j] + m[12 + j];
}

// Frustum edges (z = 1) -> NDC -1 / +1, near / far points -> z/w -1 / +1, w > 0. Errors are accumulated into out.
static bool VrSelfTest(const float* m, const double tan4[4], float n, float f, VrProjCheck* out) {
    struct Probe { double x, y, z; int axis; double want; };
    const Probe pr[6] = {{tan4[0], 0.0, 1.0, 0, -1.0}, {tan4[1], 0.0, 1.0, 0, 1.0}, {0.0, tan4[3], 1.0, 1, -1.0},
                         {0.0, tan4[2], 1.0, 1, 1.0},  {0.0, 0.0, (double)n, 2, -1.0}, {0.0, 0.0, (double)f, 2, 1.0}};
    double exy = 0.0, ez = 0.0;
    bool wOk = true;
    for (int i = 0; i < 6; i++) {
        double c[4];
        VrClip(m, pr[i].x, pr[i].y, pr[i].z, c);
        if (!(c[3] > 0.0) || !VrFinite(c[pr[i].axis])) { wOk = false; continue; }
        const double e = fabs(c[pr[i].axis] / c[3] - pr[i].want);
        if (pr[i].axis == 2) { if (e > ez) ez = e; }
        else if (e > exy) exy = e;
    }
    if ((float)exy > out->maxErrXY) out->maxErrXY = (float)exy;
    if ((float)ez > out->maxErrZ) out->maxErrZ = (float)ez;
    return wOk && VrFinite(exy) && VrFinite(ez) && exy <= 1e-4 && ez <= 1e-3;
}

// SEH: the engine's left-eye matrix (0x99B590) and the sep / conv the builder read for it
static int VrAsymReads(float S[16], float* sep, float* conv) {
    __try {
        memcpy(S, (const void*)kEyeLeft, 64);
        *sep = *(const volatile float*)kSep;
        *conv = *(const volatile float*)kConv;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Once per arm, at the first armed world R6 before the overwrite: the engine built 0x99B590 this frame with the game's own
// sep / conv, so tanL + tanR = sep / conv > 0 if +x is right in view space; a rebuild through the engine's builder from the
// recovered tangents checks the call ABI, the argument order and the n / f source.
static void VrAsymCheck(float n, float f) {
    VrProjCheck& a = s_st.asym;
    float S[16], sep = 0.0f, conv = 0.0f;
    if (VrAsymReads(S, &sep, &conv) < 0) { VrFault("AsymCheck"); return; }
    a.sep = sep;
    a.conv = conv;
    if (!(sep > 0.0f) || !(conv > 0.0f)) {
        _snprintf_s(a.detail, sizeof(a.detail), _TRUNCATE, "skipped: sep %.5f conv %.5f", sep, conv);
        VrQLog("vr-render: asymmetry check skipped: sep %.5f conv %.5f", sep, conv);
        return;
    }
    const double s11 = S[0], s22 = S[5], s31 = S[8], s32 = S[9], s34 = S[11];
    if (!(fabs(s11) > 0.0) || !(fabs(s22) > 0.0) || !(fabs(s34) > 0.0) || !VrFinite(s11) || !VrFinite(s22) ||
        !VrFinite(s31) || !VrFinite(s32) || !VrFinite(s34)) {
        VrCopy(a.detail, sizeof(a.detail), "skipped: engine left-eye matrix unusable");
        VrQLog("vr-render: asymmetry check skipped: engine left-eye matrix at 0x99B590 unusable (_11 %g _22 %g _34 %g)", s11,
               s22, s34);
        return;
    }
    // the rescale scales all 16 elements: normalise by _34
    const double tL = (-s34 - s31) / s11, tR = (s34 - s31) / s11, tU = (s34 - s32) / s22, tD = (-s34 - s32) / s22;
    const double sum = tL + tR, vsum = tU + tD, expected = (double)sep / (double)conv;
    float M[16];
    o_Build(M, (float)(-n * tR), (float)(-n * tL), (float)(-n * tU), (float)(-n * tD), n, f);
    o_Rescale(M);
    double big = 0.0, diff = 0.0;
    for (int i = 0; i < 16; i++) {
        if (fabs((double)S[i]) > big) big = fabs((double)S[i]);
        const double d = fabs((double)M[i] - (double)S[i]);
        if (d > diff || !VrFinite(d)) diff = VrFinite(d) ? d : 1e30;
    }
    const double rt = big > 0.0 ? diff / big : 1.0; // largest element difference relative to the largest |S| element
    a.ran = true;
    a.runs++;
    a.tanL = (float)tL;
    a.tanR = (float)tR;
    a.sum = (float)sum;
    a.roundTripErr = (float)rt;
    const bool signOk = sum > 0.0, vertOk = fabs(vsum) <= 1e-4 * (1.0 + fabs(tU)), rtOk = rt <= 1e-5;
    a.ok = signOk && vertOk && rtOk;
    if (!signOk) _snprintf_s(a.detail, sizeof(a.detail), _TRUNCATE, "tanL + tanR %+.5f is not positive", sum);
    else if (!vertOk) _snprintf_s(a.detail, sizeof(a.detail), _TRUNCATE, "tanU + tanD %+.2e is not 0", vsum);
    else if (!rtOk) _snprintf_s(a.detail, sizeof(a.detail), _TRUNCATE, "round trip %.2e above 1e-5", rt);
    else a.detail[0] = 0;
    if (a.ok)
        VrQLog("vr-render: asymmetry sign OK (engine left eye built with the game's sep %.5f conv %.5f: tanL %+.5f tanR %+.5f "
               "sum %+.5f, expected sep/conv %+.5f; round trip %.2e)",
               sep, conv, tL, tR, sum, expected, rt);
    else
        VrQLog("vr-render: asymmetry sign FAILED (%s; engine left eye built with the game's sep %.5f conv %.5f: tanL %+.5f "
               "tanR %+.5f sum %+.5f, expected sep/conv %+.5f; round trip %.2e)",
               a.detail, sep, conv, tL, tR, sum, expected, rt);
    s_pubNow = true;
}

// ============================================================================================
// R6. The thunks
// ============================================================================================
// ---- R6 post-builder ----
struct VrP1In { DWORD stamp; float near4C, far50; };
// 1 = XGameWnd's world camera in XGameWnd's pass (fields read), 0 = another camera / window, -1 = exception
static int VrP1Reads(void* cam, VrP1In* o) {
    __try {
        const DWORD gw = Rd(kGameWndPtr);
        if (!gw || (DWORD)cam != gw + 0x3F8) return 0;
        if (!Readable((const void*)gw, 0x3F8 + 0x54)) return 0;
        if (Rd(gw) != kGameWndVt || Rd((DWORD)cam) != kCamVt || Rd(kCurWnd) != gw) return 0;
        o->stamp = Rd(kStamp);
        o->near4C = *(const volatile float*)((DWORD)cam + 0x4C);
        o->far50 = *(const volatile float*)((DWORD)cam + 0x50);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static int VrP1Write(const float* L, const float* R) {
    __try {
        memcpy((void*)kEyeLeft, L, 64);
        memcpy((void*)kEyeRight, R, 64);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// [0x90CDDC] = sep; *prev = the value found (the game's value on the first write of an arm or after the game wrote it)
static int VrSepSwap(DWORD bits, DWORD* prev) {
    __try {
        *prev = *(const volatile DWORD*)kSep;
        *(volatile DWORD*)kSep = bits;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// SEH: the mono camera after the world builder (R6), kept for the HUD eye markers
static int VrHmReads() {
    __try {
        memcpy(s_hmV, (const void*)kFlV, sizeof(s_hmV));
        memcpy(s_hmM, (const void*)kFlM, sizeof(s_hmM));
        s_hmOff[0] = (double)(int)Rd(kPixOff);
        s_hmOff[1] = (double)(int)Rd(kPixOff + 4);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void VrP1(void* cam) {
    s_st.p1Calls++;
    if (!s_armed || s_faulted) return;
    VrP1In in;
    const int r = VrP1Reads(cam, &in);
    if (r < 0) { VrFault("PostBuilder"); return; }
    if (r == 0) return;
    // phase gate: a world-camera build in the game update (before this tick's Present) is refused
    if (in.stamp != s_presentStamp) { s_st.p1Early++; return; }
    const float n = (float)((double)in.near4C * 18.0), f = in.far50;
    if (!(n > 0.0f) || !(f > n) || !VrFinite(f)) {
        if (!s_nfBadLogged) {
            s_nfBadLogged = true;
            VrQLog("vr-render: R6 near / far unusable (cam+0x4C %g x 18, cam+0x50 %g): eye projections left to the engine",
                   in.near4C, in.far50);
        }
        return;
    }
    if (n != s_st.nearN || f != s_st.farF) {
        s_st.nearN = n;
        s_st.farF = f;
        s_nfRaw = in.near4C;
        s_nfPending = true;
    }
    // 1. asymmetry check (reads the engine's own left eye before the overwrite)
    if (!s_asymDone) {
        s_asymDone = true;
        VrAsymCheck(n, f);
        if (s_faulted) return;
    }
    // 2. eye projections: in an XR frame the fovs of this frame's late latch (H1; view 0 = left -> eye 2, view 1 = right ->
    // eye 1), without that latch nothing is written (the engine's matrices stay, s_p1Ok stays false: no eye copies, the
    // headset keeps its last layer); outside XR frames the test fov (the right eye mirrors left and right)
    float fov[VRFOV_N];
    double tl[4], tr[4];
    float ipd;
    if (VrLoopInFrame()) {
        if (!s_latch.valid || s_latch.stamp != in.stamp) return;
        VrFovTangents(s_latch.v.fov[0], tl);
        VrFovTangents(s_latch.v.fov[1], tr);
        const VrXrFov& lf = s_latch.v.fov[0];
        fov[VRFOV_LEFT] = (float)(-lf.l / kDeg);
        fov[VRFOV_RIGHT] = (float)(lf.r / kDeg);
        fov[VRFOV_UP] = (float)(lf.u / kDeg);
        fov[VRFOV_DOWN] = (float)(-lf.d / kDeg);
        ipd = (float)(s_latch.ipdM * 1000.0);
    } else {
        VrCfgFov(fov);
        VrEyeTangents(true, fov, tl);
        VrEyeTangents(false, fov, tr);
        ipd = VrCfgIpd();
    }
    float L[16], R[16];
    VrBuildEye(tl, n, f, L);
    VrBuildEye(tr, n, f, R);
    if (VrP1Write(L, R) < 0) { VrFault("PostBuilder"); return; }
    memcpy(s_st.projL, L, sizeof(L));
    memcpy(s_st.projR, R, sizeof(R));
    // 3. eye separation (R10): WorldScale x IPD / 2
    const float sep = VrSepFor(ipd);
    DWORD prev = 0;
    if (VrSepSwap(VrBits(sep), &prev) < 0) { VrFault("PostBuilder"); return; }
    if (!s_sepActive || prev != s_sepWrittenBits) { // the game's value: first write of this arm, or the game wrote it since
        s_st.sepSaved = VrFloat(prev);
        s_st.sepSavedOk = true;
    }
    s_sepWrittenBits = VrBits(sep);
    s_sepActive = true;
    s_st.sep = sep;
    // the eye data FL1 places this render's flare quads with
    memcpy(s_flTan, tl, sizeof(tl));
    memcpy(s_flTan + 4, tr, sizeof(tr));
    s_flSep = sep;
    s_flTanStamp = in.stamp;
    // the mono camera of this render for the HUD eye markers (VrRenderHudEyePx)
    if (VrHmReads() < 0) { VrFault("PostBuilder"); return; }
    s_hmStamp = in.stamp;
    s_st.ipdMm = ipd;
    s_st.worldScale = VrCfgWorldScale();
    memcpy(s_st.fov, fov, sizeof(fov));
    // 4. self-test when a tangent moved by more than 1e-5 (headset fovs vary slightly per frame) or n / f changed since
    // the last test of this arm
    bool moved = !s_testValid || n != s_testN || f != s_testF;
    for (int i = 0; i < 4 && !moved; i++)
        if (fabs(tl[i] - s_testTan[i]) > 1e-5 || fabs(tr[i] - s_testTan[4 + i]) > 1e-5) moved = true;
    if (moved) {
        for (int i = 0; i < 4; i++) {
            s_testTan[i] = tl[i];
            s_testTan[4 + i] = tr[i];
        }
        s_testN = n;
        s_testF = f;
        s_testValid = true;
        VrProjCheck& t = s_st.selfTest;
        t.maxErrXY = 0.0f;
        t.maxErrZ = 0.0f;
        const bool okL = VrSelfTest(L, tl, n, f, &t);
        const bool okR = VrSelfTest(R, tr, n, f, &t);
        t.ran = true;
        t.runs++;
        t.ok = okL && okR;
        if (t.ok) t.detail[0] = 0;
        else
            _snprintf_s(t.detail, sizeof(t.detail), _TRUNCATE, "%s eye: max xy err %.2e, z err %.2e (n %.5g f %.5g)",
                        okL ? "right" : "left", t.maxErrXY, t.maxErrZ, n, f);
        if (!t.ok) s_selfTestFailed = true;
        else if (!s_stLoggedThisArm || !s_stLastOk) s_stLogPending = true;
        s_pubNow = true;
    }
    // 5. this render's projections are in place
    s_p1Stamp = in.stamp;
    s_p1Ok = true;
    s_p1EndQpc = VrQpc();
    s_st.p1World++;
}

static void __fastcall VrThunk_PostBuilder(void* env, void* edx, void* cam) {
    VrP1(cam);
    o_EnvCopy(env, edx, cam); // stock 0x60B2A2
}

// ---- FL1 flare quads (FlareEyeFix) ----
// The flare update 0x665B3F decides once per render, from the head: in front (0x665BA4), on screen on the mono culling
// frustum (0x665C72..0x665CB2), one occlusion ray, one fade step (+0xDC), the edge factor F and the intensity I. For each
// component j with a colour alpha byte it appends a texture record (type 1, when the flare has a texture set) and a screen
// rect (type 4, 0x20 bytes: +4 colour, alpha byte +7, +8 x0, +0xA y0, +0xC w, +0xE h as int16 pixel words) centred on
// p + 2 t_j (c - p): p = the light's mono pixel, c = the display centre (W / 2, H / 2), t_j = float el+0x18+0x14 j. Both
// eyes replay the 2D list unchanged, so each quad sits at the head's mono pixel in both eyes. FL1 keeps every engine
// decision and moves only x0 / y0 of each quad per eye.
//
// Pure maths (no game read, no Windows call; the numeric harness compiles these functions on their own). Row vectors,
// m[4 i + j] = row i, column j. Mono pixel of X: ([X 1] M).xy / w - off (0x638B52 + 0x457840; M = 0x99B310, off =
// [0x99B5F0] / [0x99B5F4]). The head's view position v = [X 1] V (V = 0x99B1D0: +x right, +y up, +z forward). Eye pixel:
// x = kx ((v.x + s sep) / v.z - tL), y = ky (tU - v.y / v.z), kx = W / (tR - tL), ky = H / (tU - tD); eye 2 (left, e = 0)
// s = +1, eye 1 (right, e = 1) s = -1 (0x655333 negates sep for eye 1).
struct VrFlGeom {
    double pm[2];    // the light's mono pixel
    double pe[2][2]; // the light's pixel per eye (0 = left / eye 2, 1 = right / eye 1)
    double A[2][4];  // per eye: a mono pixel offset into that eye, diag(kx, -ky) J_m^-1 (row-major 2 x 2)
};

// The upper 3 x 3 of V is a rotation: unit columns (+-1e-3), at right angles (|dot| < 1e-3)
static bool VrFlRigid(const float* V) {
    for (int a = 0; a < 3; a++)
        for (int b = a; b < 3; b++) {
            const double d = (double)V[a] * V[b] + (double)V[4 + a] * V[4 + b] + (double)V[8 + a] * V[8 + b];
            if (a == b ? !(fabs(sqrt(d) - 1.0) <= 1e-3) : !(fabs(d) < 1e-3)) return false;
        }
    return true;
}

// 1 = g filled. 0 = refused: the light at or behind the head's eye plane (v.z <= 1e-4), a clip w <= 0, a singular mono
// map, a degenerate eye fov. P = the light (3 floats); tan8 = left eye tan l r u d, right eye tan l r u d (R6's tangents).
// J_m = the mono pixels per unit of view tangent, measured on M itself (P moved by v.z along the view's x and y axes, the
// world columns 0 and 1 of V): any culling fov, aspect or principal point of the mono projection.
static int VrFlGeomCalc(const float* V, const float* M, double offX, double offY, double W, double H, const double* tan8,
                        double sep, const float* P, VrFlGeom* g) {
    const double px = P[0], py = P[1], pz = P[2];
    const double vx = px * V[0] + py * V[4] + pz * V[8] + V[12];
    const double vy = px * V[1] + py * V[5] + pz * V[9] + V[13];
    const double vz = px * V[2] + py * V[6] + pz * V[10] + V[14];
    if (!(vz > 1e-4)) return 0;
    double q[3][2];
    for (int k = 0; k < 3; k++) {
        const double ax = k == 1 ? V[0] : k == 2 ? V[1] : 0.0;
        const double ay = k == 1 ? V[4] : k == 2 ? V[5] : 0.0;
        const double az = k == 1 ? V[8] : k == 2 ? V[9] : 0.0;
        const double x = px + vz * ax, y = py + vz * ay, z = pz + vz * az;
        const double cx = x * M[0] + y * M[4] + z * M[8] + M[12];
        const double cy = x * M[1] + y * M[5] + z * M[9] + M[13];
        const double cw = x * M[3] + y * M[7] + z * M[11] + M[15];
        if (!(cw > 1e-9)) return 0;
        q[k][0] = cx / cw - offX;
        q[k][1] = cy / cw - offY;
    }
    const double j00 = q[1][0] - q[0][0], j01 = q[2][0] - q[0][0], j10 = q[1][1] - q[0][1], j11 = q[2][1] - q[0][1];
    const double det = j00 * j11 - j01 * j10;
    if (!(fabs(det) >= 1e-6) || !(fabs(det) < 1e30)) return 0;
    const double i00 = j11 / det, i01 = -j01 / det, i10 = -j10 / det, i11 = j00 / det;
    g->pm[0] = q[0][0];
    g->pm[1] = q[0][1];
    for (int e = 0; e < 2; e++) {
        const double* T = tan8 + 4 * e; // tan l, r, u, d
        const double s = e == 0 ? 1.0 : -1.0;
        if (!(T[1] - T[0] > 1e-6) || !(T[2] - T[3] > 1e-6)) return 0;
        const double kx = W / (T[1] - T[0]), ky = H / (T[2] - T[3]);
        g->pe[e][0] = kx * ((vx + s * sep) / vz - T[0]);
        g->pe[e][1] = ky * (T[2] - vy / vz);
        g->A[e][0] = kx * i00;
        g->A[e][1] = kx * i01;
        g->A[e][2] = -ky * i10;
        g->A[e][3] = -ky * i11;
    }
    return 1;
}

// The engine's centre of the quad of the component at ghost position t: cm = p_m + 2 t (c - p_m), c = (W / 2, H / 2)
// (0x665E50..0x665EEF); its centre in eye e: ce = p_e + A_e (cm - p_m) (the engine's ghost line, through the head's
// straight-ahead direction, mapped into the eye: ghosts keep the light's disparity)
static void VrFlCentres(const VrFlGeom& g, int e, double t, double W, double H, double cm[2], double ce[2]) {
    cm[0] = g.pm[0] + 2.0 * t * (0.5 * W - g.pm[0]);
    cm[1] = g.pm[1] + 2.0 * t * (0.5 * H - g.pm[1]);
    const double dx = cm[0] - g.pm[0], dy = cm[1] - g.pm[1];
    ce[0] = g.pe[e][0] + g.A[e][0] * dx + g.A[e][1] * dy;
    ce[1] = g.pe[e][1] + g.A[e][2] * dx + g.A[e][3] * dy;
}

// Round half away from zero; the argument limited to +-1e6, NaN -> 0
static int VrFlRound(double x) {
    if (!(x == x)) return 0;
    if (x > 1e6) x = 1e6;
    if (x < -1e6) x = -1e6;
    return x >= 0.0 ? (int)(x + 0.5) : -(int)(0.5 - x);
}
static int VrFlClamp16(int v) { return v < -32768 ? -32768 : v > 32767 ? 32767 : v; }

// A type-4 record (words x0 y0 w h, window offset wx wy) is the quad of the component at t: its centre is within 3 px of
// the engine's centre (the engine truncates x0 and w toward zero, 0x665F5E..0x665F89: a matching record is off by less
// than 1.5 px)
// FlareEyeFix mismatch diagnostics: which check left a flare at the engine's (mono) position, with the numbers of the
// last case of each kind; one log line per 10 s while either count moves (VrFlDiag10, at eye 2's end)
static UINT s_fdCount, s_fdPos, s_fdLogCount, s_fdLogPos, s_fdFlush;
static DWORD s_fdTick;
static UINT s_fdNc, s_fdNt, s_fdNq;
static double s_fdT, s_fdEx, s_fdEy, s_fdW, s_fdH;
static float s_fdP[3];
static int s_fdK, s_fdX0, s_fdY0, s_fdWw, s_fdWh;

static void VrFlDiagCount(DWORD nc, UINT nt, UINT nq, const void* e) {
    s_fdCount++;
    s_fdNc = nc;
    s_fdNt = nt;
    s_fdNq = nq;
    memcpy(s_fdP, e, sizeof(s_fdP));
}

static void VrFlDiag10() {
    const DWORD now = GetTickCount();
    if (s_fdTick && now - s_fdTick < 10000) return;
    s_fdTick = now | 1;
    if (s_fdCount == s_fdLogCount && s_fdPos == s_fdLogPos) return;
    VrQLog("vr-render: flare diag 10 s: count mismatch %u (last nc %u drawn %u quads %u, P %.1f %.1f %.1f) | position "
           "mismatch %u (last quad %d of t %.3f: off by %.1f, %.1f px at %d, %d size %dx%d, display %.0fx%.0f) | early "
           "flushes %u",
           s_fdCount - s_fdLogCount, s_fdNc, s_fdNt, s_fdNq, s_fdP[0], s_fdP[1], s_fdP[2], s_fdPos - s_fdLogPos, s_fdK,
           s_fdT, s_fdEx, s_fdEy, s_fdX0, s_fdY0, s_fdWw, s_fdWh, s_fdW, s_fdH, s_fdFlush);
    s_fdLogCount = s_fdCount;
    s_fdLogPos = s_fdPos;
    s_fdFlush = 0;
}

static bool VrFlRecOk(const VrFlGeom& g, double t, double W, double H, int x0, int y0, int w, int h, int wx, int wy);

// VrFlRecOk's check with its numbers kept for the diagnostics line
static bool VrFlRecOkDiag(const VrFlGeom& g, double t, double W, double H, int x0, int y0, int w, int h, int wx, int wy,
                          UINT k, const void* e) {
    if (VrFlRecOk(g, t, W, H, x0, y0, w, h, wx, wy)) return true;
    double cm[2], ce[2];
    VrFlCentres(g, 0, t, W, H, cm, ce);
    s_fdPos++;
    s_fdK = (int)k;
    s_fdT = t;
    s_fdEx = (double)(short)(x0 - wx) + 0.5 * w - cm[0];
    s_fdEy = (double)(short)(y0 - wy) + 0.5 * h - cm[1];
    s_fdX0 = x0 - wx;
    s_fdY0 = y0 - wy;
    s_fdWw = w;
    s_fdWh = h;
    s_fdW = W;
    s_fdH = H;
    memcpy(s_fdP, e, sizeof(s_fdP));
    return false;
}

static bool VrFlRecOk(const VrFlGeom& g, double t, double W, double H, int x0, int y0, int w, int h, int wx, int wy) {
    double cm[2], ce[2];
    VrFlCentres(g, 0, t, W, H, cm, ce);
    const double ex = (double)(short)(x0 - wx) + 0.5 * w - cm[0], ey = (double)(short)(y0 - wy) + 0.5 * h - cm[1];
    return fabs(ex) <= 3.0 && fabs(ey) <= 3.0;
}

// The record's x0 / y0 dword (x0 low word, y0 high word) in eye e: the engine's words moved by the rounded shift from the
// engine's centre to the eye's centre, clamped to int16
static DWORD VrFlEyeWords(const VrFlGeom& g, int e, double t, double W, double H, int x0, int y0) {
    double cm[2], ce[2];
    VrFlCentres(g, e, t, W, H, cm, ce);
    const int nx = VrFlClamp16(x0 + VrFlRound(ce[0] - cm[0])), ny = VrFlClamp16(y0 + VrFlRound(ce[1] - cm[1]));
    return (DWORD)(WORD)nx | ((DWORD)(WORD)ny << 16);
}

// Record sizes by type, as the 2D executor 0x660908 steps them (dispatcher 0x660A5E); 0 = a type it does not know
static DWORD VrRecSize(DWORD type) {
    static const DWORD k[7] = {0, 0x10, 0xC, 8, 0x20, 0x28, 0x44};
    return type < 7 ? k[type] : 0;
}

// XGameWnd's 2D chunk table before the flare's update: slot pointers and used bytes
struct VrFlMark { DWORD n; DWORD ptr[VRFQ_CHUNKS]; DWORD used[VRFQ_CHUNKS]; };
// 1 = read, 0 = not collected this call (more than 16 chunks: flareCap; unreadable), -1 = exception
static int VrFlMarkRead(void* wnd, VrFlMark* mk) {
    __try {
        const DWORD w = (DWORD)wnd;
        mk->n = 0;
        if (!Readable((const void*)w, 0xB4)) return 0;
        const DWORD n = Rd(w + 0xAC), arr = Rd(w + 0xB0);
        if (n > VRFQ_CHUNKS) {
            s_st.flareCap++;
            return 0;
        }
        if (n && !Readable((const void*)arr, 4 * n)) return 0;
        for (DWORD i = 0; i < n; i++) {
            const DWORD c = Rd(arr + 4 * i);
            mk->ptr[i] = c;
            mk->used[i] = 0;
            if (!c) continue;
            if (!Readable((const void*)c, 4)) return 0;
            mk->used[i] = Rd(c);
        }
        mk->n = n;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// After the flare's update (no game call, no D3D call): its quads and their eye words into s_fl. 1 = done (stored, left as
// found with a counter, or nothing appended), -1 = exception.
static int VrFlCollect(void* el, void* wnd, const VrFlMark* mk) {
    __try {
        const DWORD e = (DWORD)el, w = (DWORD)wnd;
        // 1. the frame: the store belongs to one render; stale = no R6 eye data of this render
        const DWORD stamp = Rd(kStamp);
        if (stamp != s_flStamp) {
            s_flN = 0;
            s_flStamp = stamp;
        }
        const bool stale = !s_p1Ok || s_p1Stamp != stamp || s_flTanStamp != stamp;
        // 2. the bytes the call appended: chunks with the same pointer whose used count grew, then new chunks. The
        // allocator 0x690FF6 takes the first chunk with room, marks a chunk full when a record does not fit and puts a new
        // chunk into the first empty slot or at the end, so this order is the order of emission.
        if (!Readable((const void*)w, 0xB4)) return 1;
        const DWORD n = Rd(w + 0xAC), arr = Rd(w + 0xB0);
        if (n > VRFQ_CHUNKS) {
            s_st.flareCap++;
            return 1;
        }
        if (n && !Readable((const void*)arr, 4 * n)) return 1;
        DWORD rChunk[2 * VRFQ_CHUNKS], rFrom[2 * VRFQ_CHUNKS], rTo[2 * VRFQ_CHUNKS];
        UINT nr = 0;
        for (int pass = 0; pass < 2; pass++)
            for (DWORD i = 0; i < n; i++) {
                const DWORD c = Rd(arr + 4 * i);
                if (!c) continue;
                const bool same = i < mk->n && mk->ptr[i] == c;
                if (same != (pass == 0)) continue;
                if (!Readable((const void*)c, kChunkData + kChunkBytes)) {
                    s_st.flareOddRec++;
                    return 1;
                }
                const DWORD used = Rd(c), from = same ? mk->used[i] : 0;
                if (used > kChunkBytes || from > used) {
                    s_st.flareOddRec++;
                    return 1;
                }
                if (used == from) continue;
                rChunk[nr] = c;
                rFrom[nr] = from;
                rTo[nr] = used;
                nr++;
            }
        if (!nr) return 1; // nothing appended: behind the head, off screen, occluded or faded out
        // 3. the records, with the executor's types and sizes; the type-4 quads in order
        DWORD q[VRFQ_COMPS];
        UINT nq = 0;
        for (UINT k = 0; k < nr; k++) {
            DWORD pos = rFrom[k];
            while (pos < rTo[k]) {
                const DWORD rec = rChunk[k] + kChunkData + pos, type = Rd(rec), sz = VrRecSize(type);
                if (!sz || pos + sz > rTo[k] || (type == 4 && nq == VRFQ_COMPS)) {
                    s_st.flareOddRec++;
                    return 1;
                }
                if (type == 4) q[nq++] = rec;
                pos += sz;
            }
        }
        if (!nq) return 1;
        // 4. strength (FlareAlphaVR): each quad lives for this frame only, so its alpha byte is scaled once; also for the
        // flares the steps below leave at the engine's position, so the strength does not jump on those frames
        const float alpha = VrCfgFlareAlpha();
        if (alpha < 1.0f)
            for (UINT k = 0; k < nq; k++) {
                volatile BYTE* a = (volatile BYTE*)(q[k] + 7);
                *a = (BYTE)((double)*a * alpha + 0.5);
            }
        if (stale) {
            s_st.flareStale++;
            return 1;
        }
        // 5. the components the engine drew: colour alpha byte el+0x1F+0x14 j != 0 (0x665EAB..0x665EC8), one quad each
        if (!Readable((const void*)e, 0xE8)) return 1;
        const DWORD nc = *(const volatile WORD*)(e + 0xE4);
        float t[VRFQ_COMPS];
        UINT nt = 0;
        if (nc <= VRFQ_COMPS)
            for (DWORD j = 0; j < nc; j++)
                if (*(const volatile BYTE*)(e + 0x1F + 0x14 * j)) t[nt++] = *(const volatile float*)(e + 0x18 + 0x14 * j);
        if (nc > VRFQ_COMPS || nt != nq) {
            VrFlDiagCount(nc, nt, nq, (const void*)e);
            s_st.flareMismatch++;
            return 1;
        }
        // 6. this render's matrices, pixel offset and display size; the window's 2D offset
        float V[16], M[16], P[3];
        memcpy(V, (const void*)kFlV, sizeof(V));
        memcpy(M, (const void*)kFlM, sizeof(M));
        memcpy(P, (const void*)e, sizeof(P));
        const int offX = (int)Rd(kPixOff), offY = (int)Rd(kPixOff + 4);
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)xd, 0x10)) return 1;
        const double W = *(const volatile WORD*)(xd + 0xA), H = *(const volatile WORD*)(xd + 0xC);
        const int wx = *(const volatile short*)(w + 0x38), wy = *(const volatile short*)(w + 0x3C);
        // 7..9. the light: mono pixel, the mono map, its pixel and map per eye
        VrFlGeom g;
        if (!VrFlRigid(V) || !VrFlGeomCalc(V, M, offX, offY, W, H, s_flTan, s_flSep, P, &g)) {
            s_st.flareStale++;
            return 1;
        }
        // 10. each quad against the engine's centre, then its eye words
        DWORD mono[VRFQ_COMPS], left[VRFQ_COMPS], right[VRFQ_COMPS];
        for (UINT k = 0; k < nq; k++) {
            mono[k] = Rd(q[k] + 8);
            const DWORD wh = Rd(q[k] + 0xC);
            const int x0 = (short)(WORD)mono[k], y0 = (short)(WORD)(mono[k] >> 16);
            // the size words are unsigned: the executor reads +0x0C / +0x0E with movzx (0x660BD6); the glow at the light
            // (t 0) of a near-screen sun is wider than 32767 px
            if (!VrFlRecOkDiag(g, t[k], W, H, x0, y0, (WORD)wh, (WORD)(wh >> 16), wx, wy, k, (const void*)e)) {
                s_st.flareMismatch++;
                return 1;
            }
            left[k] = VrFlEyeWords(g, 0, t[k], W, H, x0, y0);
            right[k] = VrFlEyeWords(g, 1, t[k], W, H, x0, y0);
        }
        // 11. all of the flare's quads or none (never half a flare per eye)
        if (s_flN + nq > VRFQ_STORE) {
            s_st.flareCap++;
            return 1;
        }
        for (UINT k = 0; k < nq; k++) {
            VrFlQuad& f = s_fl[s_flN++];
            f.rec = q[k];
            f.mono = mono[k];
            f.left = left[k];
            f.right = right[k];
        }
        s_st.flareElems++;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The stored quads' x0 / y0 dwords, compare-before-write: R5 engine -> left, the seam left -> right, R4 right -> engine.
// *missed = dwords that held another value (left as found). 1 = done, -1 = exception
enum { VRFLW_LEFT = 0, VRFLW_RIGHT, VRFLW_MONO };
static int VrFlWrite(int to, UINT* missed) {
    __try {
        *missed = 0;
        for (UINT k = 0; k < s_flN; k++) {
            const VrFlQuad& f = s_fl[k];
            const DWORD want = to == VRFLW_LEFT ? f.mono : to == VRFLW_RIGHT ? f.left : f.right;
            const DWORD val = to == VRFLW_LEFT ? f.left : to == VRFLW_RIGHT ? f.right : f.mono;
            volatile DWORD* p = (volatile DWORD*)(f.rec + 8);
            if (*p == want) *p = val;
            else (*missed)++;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Probe: XGameWnd's 2D list at eye 2: screen rect / quad records (types 4, 5, 6) that are not quads of this frame's flare
// store; *types = bit n for a record of type n. 1 = walked, 0 = unreadable or a record the executor does not know (the
// walk stops, nothing counted), -1 = exception
static int VrFl2dScan(void* wnd, DWORD* count, DWORD* types) {
    __try {
        *count = 0;
        *types = 0;
        const DWORD w = (DWORD)wnd;
        if (!Readable((const void*)w, 0xB4)) return 0;
        const DWORD n = Rd(w + 0xAC), arr = Rd(w + 0xB0);
        if (n > VRFQ_CHUNKS || (n && !Readable((const void*)arr, 4 * n))) return 0;
        UINT walked = 0;
        for (DWORD i = 0; i < n; i++) {
            const DWORD c = Rd(arr + 4 * i);
            if (!c) continue;
            if (!Readable((const void*)c, kChunkData + kChunkBytes)) return 0;
            const DWORD used = Rd(c);
            if (used > kChunkBytes) return 0;
            for (DWORD pos = 0; pos < used;) {
                const DWORD rec = c + kChunkData + pos, type = Rd(rec), sz = VrRecSize(type);
                if (!sz || pos + sz > used || ++walked > 4096) return 0;
                if (type >= 4) {
                    bool flare = false;
                    if (type == 4)
                        for (UINT k = 0; k < s_flN && !flare; k++) flare = s_fl[k].rec == rec;
                    if (!flare) {
                        (*count)++;
                        *types |= 1u << type;
                    }
                }
                pos += sz;
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// FL1: the engine's update as it is (PIP / aux / extra windows, stock, stereo not armed); off = no update (no quad, no
// ray: the fade holds until stereo ends); eye = the update, then its quads into s_fl (alpha scaled by FlareAlphaVR)
static void __fastcall VrThunk_Flare(void* el, void* edx, void* wnd, void* camPos, void* camFwd) {
    s_st.flareCalls++;
    const UINT mode = VrCfgFlares();
    if (!s_armed || s_faulted || !s_st.flareGate.ok || mode == VRFL_STOCK || !VrIsGameWnd(wnd)) {
        o_FlUpd(el, edx, wnd, camPos, camFwd); // stock 0x665B3F
        return;
    }
    if (mode == VRFL_OFF) {
        s_st.flareOff++;
        return;
    }
    VrFlMark mk;
    const int r = VrFlMarkRead(wnd, &mk);
    o_FlUpd(el, edx, wnd, camPos, camFwd); // stock 0x665B3F, outside every __try
    if (r < 0 || (r > 0 && VrFlCollect(el, wnd, &mk) < 0)) VrFault("Flare");
}

// ---- R5 eye 2 (left) ----
static bool VrClearColour(void* wnd, DWORD* colour); // R3 below: the seam's clear colour (FadeEyeFix uses it at R5)
struct VrE2In {
    DWORD stamp; int c270; WORD w74; DWORD w70; BYTE b7B; DWORD rng; bool noiseCleared;
    bool listsRead;                // wnd+0x180..+0x3EB readable: poly / c1A8 / p1AC / c180 / p184 hold the values below
    DWORD poly[8];                 // immediate-polygon list header wnd+0x3CC..+0x3E8 (poly[0] = count)
    DWORD c1A8, p1AC;              // refraction list count / record pointer
    DWORD c180, p184;              // projector / decal list count / record pointer
    bool uvIdentity;               // wnd+0xE8..+0x104 = (0, 0, 1, 1, 0, 0, 1, 1) (blur overlay UV transform)
    BYTE xd80;                     // [XDisplay+0x80] (the refraction / blur block runs with 1)
    bool batchOk; DWORD batchN;    // the display's dynamic batch [XD+0xFC] read: its pending count +0x10
};
// XGameWnd fields the list restores read and write: wnd+0x180 (projector count) .. wnd+0x3EB (end of the polygon header)
static const DWORD kListLo = 0x180, kListHi = 0x3EC;
// the identity UV transform of the blur overlays (wnd+0xE8..+0x104)
static const float kUvIdentity[8] = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
static const DWORD kPolyCap = 0x400;   // records in the global array 0x99B8E8 (append 0x65FD39 refuses count >= 0x400)
// 1 = XGameWnd's loop on the Ex device (fields read; with clearNoise the noise bit is cleared), 0 = not ours, -1 = exception
static int VrEye2Reads(void* wnd, DWORD dev, bool clearNoise, VrE2In* o) {
    __try {
        const DWORD w = (DWORD)wnd;
        if (!w || Rd(kGameWndPtr) != w || Rd(kDevPtr) != dev) return 0;
        if (!Readable((const void*)w, 0x280)) return 0;
        o->listsRead = Readable((const void*)(w + kListLo), kListHi - kListLo);
        if (o->listsRead) {
            for (int i = 0; i < 8; i++) o->poly[i] = Rd(w + 0x3CC + 4 * (DWORD)i);
            o->c1A8 = Rd(w + 0x1A8);
            o->p1AC = Rd(w + 0x1AC);
            o->c180 = Rd(w + 0x180);
            o->p184 = Rd(w + 0x184);
        }
        o->uvIdentity = true;
        for (int i = 0; i < 8; i++)
            if (*(const volatile float*)(w + 0xE8 + 4 * (DWORD)i) != kUvIdentity[i]) o->uvIdentity = false;
        const DWORD xd = Rd(kXdPtr);
        if (xd && Readable((const void*)xd, 0x100)) {
            o->xd80 = *(const volatile BYTE*)(xd + 0x80);
            const DWORD bt = Rd(xd + 0xFC);
            if (bt && Readable((const void*)bt, 0x14)) {
                o->batchN = Rd(bt + 0x10);
                o->batchOk = true;
            }
        }
        o->stamp = Rd(kStamp);
        o->c270 = (int)Rd(w + 0x270);
        o->w74 = *(const volatile WORD*)(w + 0x74);
        o->w70 = Rd(w + 0x70);
        o->b7B = *(const volatile BYTE*)(w + 0x7B);
        o->rng = Rd(kRng);
        o->noiseCleared = false;
        if (clearNoise && (o->w74 & kNoiseBit)) {
            *(volatile WORD*)(w + 0x74) = (WORD)(o->w74 & ~kNoiseBit);
            o->noiseCleared = true;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static bool VrEye2Pre(void* wnd) {
    s_loop = false;
    // the list snapshots belong to this entry only: a snapshot of an earlier frame would replay old records in eye 1
    s_savePolyOk = false;
    s_saveRefrOk = false;
    s_saveProjOk = false;
    s_flUse = false; // no loop acts on an earlier frame's flare decision
    if (!s_armed || s_faulted) return false;
    IDirect3DDevice9* dev = VrD3d9ExDevice();
    if (!dev) return false;
    const UINT noise = VrCfgNoise();
    VrE2In in;
    memset(&in, 0, sizeof(in));
    const int r = VrEye2Reads(wnd, (DWORD)dev, noise == VRN_OFF, &in);
    if (r < 0) { VrFault("Eye2Pre"); return false; }
    if (r == 0) return false;
    s_loop = true;
    s_st.loops++;
    s_stamp = in.stamp;
    s_fresh = s_p1Ok && s_p1Stamp == s_stamp && s_eyeSurf != NULL;
    s_p1Ok = false;
    s_leftOk = false;
    // glow: the count eye 2 may use up
    s_save270 = in.c270;
    if (in.c270 > 0) s_st.glowFrames++;
    // immediate-polygon list (sign text): the header eye 2's flush resets, kept for the seam (PolyEyeFix)
    if (in.listsRead && s_st.polyGate.ok && in.poly[0] >= 1 && in.poly[0] <= kPolyCap) {
        memcpy(s_savePoly, in.poly, sizeof(s_savePoly));
        s_savePolyOk = true;
        s_st.polyFrames++;
    }
    // refraction list: the count eye 2's refraction pass zeroes (RefractEyeFix)
    if (in.listsRead && s_st.refrGate.ok && (int)in.c1A8 > 0 && in.p1AC) {
        s_save1A8 = in.c1A8;
        s_save1AC = in.p1AC;
        s_saveRefrOk = true;
        s_st.refrFrames++;
    }
    // projector / decal list: the count eye 2's projector pass zeroes (ProjEyeFix); the pass draws it only with wnd+0x70
    // bit 0x80000, so it is kept only then (with the bit clear the stock zeroing stays as it is)
    if (in.listsRead && s_st.projGate.ok && (in.w70 & 0x80000) && (int)in.c180 > 0 && in.p184) {
        s_save180 = in.c180;
        s_save184 = in.p184;
        s_saveProjOk = true;
        s_st.projFrames++;
    }
    // noise overlay; sync and off keep the engine's random state the same in both eyes (put back at the seam), so the
    // other in-scene RNG readers draw the same values in eye 1
    if (in.w74 & kNoiseBit) s_st.noiseFrames++;
    s_st.noiseMode = noise;
    if (noise != VRN_STOCK) s_saveRng = in.rng;
    if (in.noiseCleared) {
        s_save74 = (WORD)(in.w74 & ~kNoiseBit);
        s_noiseWnd = (DWORD)wnd;
        s_noiseCleared = true;
    }
    // fade-previous-frame clear mode: vt[17] did not clear, so the left eye draws over the last desktop picture unless
    // FadeEyeFix clears it (below)
    s_fadeNow = (in.w70 & 2) != 0 && in.b7B <= 0x7F;
    if (s_fadeNow) {
        s_st.fadeFrames++;
        if (!s_fadeLogged) {
            s_fadeLogged = true;
            VrQLog("vr-render: fade-previous-frame clear mode (byte wnd+0x7B = 0x%02X): vt[17] did not clear, the left eye "
                   "draws over the last desktop frame unless FadeEyeFix clears it; the seam clears the right eye",
                   (unsigned)in.b7B);
        }
    }
    // no-colour-clear mode: with wnd+0x70 bit 1 clear vt[17] skips both its full clear and its fade rect (0x655F4D)
    s_noClearNow = (in.w70 & 2) == 0;
    if (s_noClearNow) {
        s_st.noClearFrames++;
        if (!s_noClearLogged) {
            s_noClearLogged = true;
            VrQLog("vr-render: no-colour-clear mode (wnd+0x70 = 0x%08X): vt[17] cleared no colour, the left eye draws over "
                   "the last desktop frame unless FadeEyeFix clears it; the seam clears the right eye",
                   (unsigned)in.w70);
        }
    }
    // FadeEyeFix: without vt[17]'s colour clear the left eye is cleared here with the colour the seam gives the right eye
    // (+0x78 in the fade mode, black with bit 1 clear), so both eyes start from the same picture
    if ((s_fadeNow || s_noClearNow) && s_st.fadeGate.ok && g_vr.cfg.fadeFix) {
        DWORD colour = 0xFF000000, xd = 0;
        if (!VrClearColour(wnd, &colour)) { // a fault: the rest of the frame takes the stock path (no clear here)
            VrFault("Eye2Pre");
            return false;
        }
        if (VrRd32(kXdPtr, &xd) && xd) o_SetVp((void*)xd, NULL, (const int*)((DWORD)wnd + 0x48)); // the eyes' viewport
        o_SetRS(kRsColorWrite, 0xF);
        dev->Clear(0, NULL, D3DCLEAR_TARGET, colour, 1.0f, 0);
        s_st.fadeCleared++;
    }
    // probes (counters only)
    if (s_st.probeGate.ok) {
        if (in.batchOk && (int)in.batchN > 0) { // records queued in the display's dynamic batch before eye 2's scene
            s_st.batchAtEye2++;
            if (in.batchN > s_st.batchMax) s_st.batchMax = in.batchN;
        }
        if (in.xd80 == 1 && (in.w74 & 9)) { // a blur overlay (bit 0x1 / 0x8) and its UV transform
            s_st.blurFrames++;
            if (!in.uvIdentity) s_st.blurUvNonId++;
        }
        if (s_st.flareGate.ok) { // screen-locked 2D records other than this frame's flare quads
            DWORD n2d = 0, types = 0;
            const int rs = VrFl2dScan(wnd, &n2d, &types);
            if (rs < 0) {
                VrFault("Eye2Pre");
                return false;
            }
            if (rs > 0 && n2d) {
                s_st.twoDOther++;
                if (n2d > s_st.twoDOtherMax) s_st.twoDOtherMax = n2d;
                s_st.twoDTypes |= types;
            }
        }
    }
    // flare quads (FlareEyeFix): the left eye's words before eye 2's scene, only on a frame without a fault (a faulted
    // frame skips the seam's right words and R4's engine words, so left words would stay in eye 1's 2D list)
    s_st.flareMode = VrCfgFlares();
    if (s_faulted) return false;
    if (s_fresh && s_flN && s_flStamp == s_stamp && s_st.flareGate.ok && s_st.flareMode == VRFL_EYE) {
        UINT missed = 0;
        if (VrFlWrite(VRFLW_LEFT, &missed) < 0) {
            VrFault("Flare");
            return false;
        }
        s_flUse = true;
        s_st.flareFrames++;
        s_st.flareRects += s_flN;
        s_st.flareMissed += missed;
    }
    if (s_faulted) return false;
    // timing
    s_fr.t0 = VrQpc();
    s_fr.t1 = s_fr.t0;
    s_fr.seam = 0;
    s_fr.queue = (s_fresh && s_p1EndQpc && s_fr.t0 >= s_p1EndQpc) ? s_fr.t0 - s_p1EndQpc : -1;
    VrTsBegin();
    return true;
}

// Early flush (XR frames): the recorded eye commands go to the GPU now, so it draws eye 2 while the CPU records the seam
// and eye 1 (without it the GPU starts the pair only at VrRenderEyeWait's flush). The query only flushes here: the pair's
// own Issue after the copy sets s_eyeQStamp, which VrRenderEyeWait requires.
static void VrEyeFlush() {
    if (!s_eyeQ || !VrLoopInFrame()) return;
    s_eyeQStamp = 0;
    if (FAILED(s_eyeQ->Issue(D3DISSUE_END))) return;
    s_eyeQ->GetData(NULL, 0, D3DGETDATA_FLUSH);
    s_fdFlush++;
}

static void VrEye2Post() {
    s_fr.t1 = VrQpc();
    VrTsIssue(1);
    VrEyeFlush();
    VrFlDiag10();
}

static void __fastcall VrThunk_Eye2(void* wnd, void* edx) {
    const bool mine = VrEye2Pre(wnd);
    VrBodyEye2Pre(wnd); // the body unit's head collapse for both eyes (its own state; restored after eye 1)
    o_Scene(wnd, edx); // stock 0x6577F6: eye 2 = left
    if (mine) VrEye2Post();
}

// ---- R3 seam ----
// RT0 -> the left (x 0..W-1) or right (x W..2W-1) half of the eye texture; false = not copied (counted in copyFails)
static bool VrCopyEye(IDirect3DDevice9* dev, bool right) {
    IDirect3DSurface9* rt = NULL;
    bool ok = false;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        D3DSURFACE_DESC d;
        memset(&d, 0, sizeof(d));
        if (SUCCEEDED(rt->GetDesc(&d)) && d.Width == s_eyeW && d.Height == s_eyeH) {
            const RECT dst = {right ? (LONG)s_eyeW : 0, 0, right ? (LONG)(2 * s_eyeW) : (LONG)s_eyeW, (LONG)s_eyeH};
            ok = SUCCEEDED(dev->StretchRect(rt, NULL, s_eyeSurf, &dst, D3DTEXF_NONE));
        }
        rt->Release();
    }
    if (!ok) s_st.copyFails++;
    // first person's blink over a view cut: both eyes black (the pair is complete after the right copy)
    if (ok && right && VrFpBlinkNow()) dev->ColorFill(s_eyeSurf, NULL, D3DCOLOR_ARGB(255, 0, 0, 0));
    return ok;
}

// The left eye's clear colour (vt[17] formula 0x655F51..0x655F8C) with alpha forced to 0xFF; black when +0x70 bit 1 is clear
static bool VrClearColour(void* wnd, DWORD* colour) {
    __try {
        const DWORD w = (DWORD)wnd;
        *colour = 0xFF000000;
        if (!Readable((const void*)w, 0x80)) return false;
        if (!(Rd(w + 0x70) & 2)) return true;
        const DWORD c = Rd(w + 0x78);
        *colour = 0xFF000000 | (c & 0x0000FF00) | ((c >> 16) & 0xFF) | ((c & 0xFF) << 16);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct VrSeamIo {
    BYTE flag; int cnt; int c270; bool restored;
    bool polyRestored, polyMissed; DWORD polyAtSeam; // PolyEyeFix: header put back / count not 0 at the seam (its value)
    bool refrRestored;                               // RefractEyeFix: count put back
    bool projRestored;                               // ProjEyeFix: count put back
};
// Glow composite flag +0x278 cleared (eye 1 composites only a glow it renders itself), the glow count +0x270 put back for
// eye 1 (GlowEyeFix), the immediate-polygon list header +0x3CC..+0x3E8 put back for eye 1 when eye 2's flush left it
// empty (PolyEyeFix), the refraction count +0x1A8 put back while its record pointer +0x1AC is unchanged (RefractEyeFix),
// the projector count +0x180 put back while its record pointer +0x184 is unchanged (ProjEyeFix), the global RNG put back
// (NoiseInVR sync and off). 1 = done, 0 = window unreadable, -1 = exception
static int VrSeamGlow(void* wnd, bool glowFix, bool polyFix, bool refrFix, bool projFix, bool syncRng, VrSeamIo* o) {
    __try {
        const DWORD w = (DWORD)wnd;
        if (!Readable((const void*)w, 0x280)) return 0;
        o->flag = *(const volatile BYTE*)(w + 0x278);
        o->cnt = (int)Rd(w + 0x25C);
        o->c270 = (int)Rd(w + 0x270);
        o->restored = false;
        if (o->flag) *(volatile BYTE*)(w + 0x278) = 0;
        if (glowFix && s_save270 > 0 && o->c270 == 0) {
            *(volatile DWORD*)(w + 0x270) = (DWORD)s_save270;
            o->c270 = s_save270;
            o->restored = true;
        }
        if ((polyFix && s_savePolyOk) || (refrFix && s_saveRefrOk) || (projFix && s_saveProjOk)) {
            if (Readable((const void*)(w + kListLo), kListHi - kListLo)) {
                if (polyFix && s_savePolyOk) {
                    // eye 2's flush 0x660190 drew the records and reset the header at 0x660613; a count other than 0
                    // means something appended after that flush (its record overwrote one of eye 2's): left as found
                    o->polyAtSeam = Rd(w + 0x3CC);
                    if (o->polyAtSeam == 0) {
                        for (int i = 0; i < 8; i++) *(volatile DWORD*)(w + 0x3CC + 4 * (DWORD)i) = s_savePoly[i];
                        o->polyRestored = true;
                    } else o->polyMissed = true;
                }
                if (refrFix && s_saveRefrOk && Rd(w + 0x1A8) == 0 && Rd(w + 0x1AC) == s_save1AC) {
                    *(volatile DWORD*)(w + 0x1A8) = s_save1A8;
                    o->refrRestored = true;
                }
                // eye 2's projector pass zeroed the count (0x6568D1); eye 1's pass zeroes it again after drawing
                if (projFix && s_saveProjOk && Rd(w + 0x180) == 0 && Rd(w + 0x184) == s_save184) {
                    *(volatile DWORD*)(w + 0x180) = s_save180;
                    o->projRestored = true;
                }
            }
        }
        if (syncRng) *(volatile DWORD*)kRng = s_saveRng;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void VrSeam(void* wnd) {
    IDirect3DDevice9* dev = VrD3d9ExDevice();
    const LONGLONG ta = VrQpc();
    if (s_fresh && s_eyeSurf && dev) {
        s_leftOk = VrCopyEye(dev, false);
        // the pair in the texture is complete again only after the right copy
        if (s_leftOk) s_eyeValid = false;
    }
    DWORD xd = 0;
    const bool xdOk = VrRd32(kXdPtr, &xd) && xd;
    if (xdOk) o_SetVp((void*)xd, NULL, (const int*)((DWORD)wnd + 0x48)); // the left eye's viewport
    DWORD colour = 0xFF000000;
    if (!VrClearColour(wnd, &colour)) VrFault("Seam");
    o_SetRS(kRsColorWrite, 0xF); // full colour for eye 1 (engine cache stays right), set before the clear
    if (dev) dev->Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, colour, 1.0f, 0);
    // Eye 1 starts from the state defaults eye 2 started from: eye 2's 2D command list (0x660908, run at the end of each
    // scene) leaves sampler 0 MIN / MAG / MIP at its last texture record's filter (POINT at 0x661206..0x66121B), and only
    // vt[17] resets them, once, before eye 2. The calls vt[17] makes: the default-state reset (call at 0x655F45; it sets
    // sampler 0 MIN / MAG / MIP LINEAR itself at 0x664DE6..0x664DFF and leaves COLORWRITEENABLE and FILLMODE alone), then
    // LINEAR through the engine's sampler cache (0x65609A..0x6560B3; cache hits after the reset, kept as a guard). Both go
    // through the engine's state caches, so the caches stay right. vt[17]'s other calls 0x65FBBB / 0x65FE51 write only
    // window fields (no device state) and are not repeated. The reset reads XD without a null check: called only with XD.
    // The flush 0x660190 inside eye 2's scene resets the immediate-polygon list itself (0x65FE51 at 0x660613, no keep-flag
    // test), so VrSeamGlow puts the header saved at R5 back here (PolyEyeFix) and eye 1's flush draws the same records.
    DWORD mag = 0, mn = 0, mip = 0;
    if (VrRd32(kSampCache + 4 * kSsMag, &mag) && VrRd32(kSampCache + 4 * kSsMin, &mn) &&
        VrRd32(kSampCache + 4 * kSsMip, &mip) && (mag == kTexfPoint || mn == kTexfPoint || mip == kTexfPoint))
        s_st.seamPointFilter++;
    if (xdOk) {
        o_StateReset();
        o_SetSS(0, kSsMin, kTexfLinear);
        o_SetSS(0, kSsMag, kTexfLinear);
        o_SetSS(0, kSsMip, kTexfLinear);
    }
    VrSeamIo io;
    memset(&io, 0, sizeof(io));
    const int r = VrSeamGlow(wnd, g_vr.cfg.glowFix != 0, g_vr.cfg.polyFix != 0 && s_st.polyGate.ok,
                             g_vr.cfg.refrFix != 0 && s_st.refrGate.ok, g_vr.cfg.projFix != 0 && s_st.projGate.ok,
                             s_st.noiseMode != VRN_STOCK, &io);
    // one use per snapshot: eye 1's flush ends with the stock reset, nothing later in this frame reads them
    s_savePolyOk = false;
    s_saveRefrOk = false;
    s_saveProjOk = false;
    if (r < 0) VrFault("Seam");
    else if (r > 0) {
        if (io.flag) s_st.glowFlagAtSeam++;
        if (io.restored) s_st.glowRestored++;
        if (io.polyRestored) s_st.polyRestored++;
        if (io.refrRestored) s_st.refrRestored++;
        if (io.projRestored) s_st.projRestored++;
        if (io.polyMissed) {
            s_st.polyMissed++;
            if (!s_polyLogged) {
                s_polyLogged = true;
                VrQLog("vr-render: poly list: count %u at the seam (saved %u at eye 2): something appended after eye 2's "
                       "flush, the right eye's list is left as found this frame",
                       (unsigned)io.polyAtSeam, (unsigned)s_savePoly[0]);
            }
        }
        if (io.flag && io.cnt <= 0 && io.c270 <= 0) {
            s_st.glowMissed++;
            if (!s_glowLogged) {
                s_glowLogged = true;
                VrQLog("vr-render: glow: eye 2 composited a glow, nothing is left for eye 1 to render one (list %d, +0x270 "
                       "%d, saved %d): the right eye has no glow this frame",
                       io.cnt, io.c270, s_save270);
            }
        }
    }
    // flare quads: the right eye's words for eye 1's 2D list
    if (s_flUse) {
        UINT missed = 0;
        if (VrFlWrite(VRFLW_RIGHT, &missed) < 0) {
            VrFault("Flare");
            s_flUse = false;
        } else s_st.flareMissed += missed;
    }
    s_fr.seam = VrQpc() - ta;
    VrTsIssue(2);
    VrEyeFlush();
}

static void __fastcall VrThunk_Seam(void* wnd, void* edx, DWORD r, DWORD g, DWORD b, DWORD a, DWORD z) {
    if (!s_loop || s_faulted || !VrIsGameWnd(wnd)) {
        if (s_armed) r = g = b = a = 1; // with R2 the left half is full colour: keep the right full colour too
        o_Seam(wnd, edx, r, g, b, a, z);
        return;
    }
    VrSeam(wnd);
}

// ---- R4 eye 1 (right) + desktop mirror ----
// MirrorMode as used: off acts as right while the GPigMAN menu is not available (it is the way back to a live desktop)
static UINT VrMirrorModeEff(char* why, size_t cap) {
    UINT m = g_vr.cfg.mirrorMode;
    if (m >= VRMM_COUNT) m = VRMM_RIGHT;
    if (m == VRMM_OFF && !(g_gpActive && !g_gpFault)) {
        m = VRMM_RIGHT;
        VrCopy(why, cap, "MirrorMode=off needs the GPigMAN menu (it brings the desktop back): right eye shown");
    }
    return m;
}

// Is the next tick's desktop Present due? It runs about one tick after this tick's Present (s_frameQpc + s_tickQpc) and is
// due when that lands within half a tick of the scheduled time. Only scheduled Presents move the schedule
// (VrMirrorScheduled): forced ones (menu, size, device state, fence) do not push it back.
static bool VrMirrorDue(UINT mode) {
    if (mode == VRMM_OFF) return false;
    const UINT fps = VrCfgMirrorFps();
    if (fps != s_mirrorSchedFps) { // another rate: a new schedule from the next Present
        s_mirrorSchedFps = fps;
        s_mirrorNextQpc = 0;
    }
    if (!fps || !s_mirrorNextQpc || !s_frameQpc || !s_tickQpc) return true;
    return s_frameQpc + s_tickQpc >= s_mirrorNextQpc - s_tickQpc / 2;
}

// A scheduled desktop Present (fresh eyes, MirrorFps due) runs at this tick's Present: the next one is due one interval
// after the last scheduled time, or one interval after this Present when the schedule fell more than an interval behind
static void VrMirrorScheduled() {
    const UINT fps = s_mirrorSchedFps;
    if (!fps || s_qpcFreq <= 0 || !s_frameQpc) { s_mirrorNextQpc = 0; return; }
    const LONGLONG iv = s_qpcFreq / (LONGLONG)fps, next = s_mirrorNextQpc + iv;
    s_mirrorNextQpc = (s_mirrorNextQpc && next > s_frameQpc) ? next : s_frameQpc + iv;
}

static bool VrRdWndByte(void* wnd, DWORD off, BYTE* v) {
    __try {
        const DWORD w = (DWORD)wnd;
        if (!Readable((const void*)(w + off), 1)) return false;
        *v = *(const volatile BYTE*)(w + off);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The left eye or both eyes (letterboxed) from the eye texture over RT0; the HUD and the overlay draw over it afterwards.
static void VrCompose(IDirect3DDevice9* dev, UINT mode) {
    IDirect3DSurface9* rt = NULL;
    HRESULT hr = dev->GetRenderTarget(0, &rt);
    if (FAILED(hr) || !rt) { s_st.composeFails++; return; }
    D3DSURFACE_DESC d;
    memset(&d, 0, sizeof(d));
    const UINT W = s_eyeW, H = s_eyeH;
    if (FAILED(rt->GetDesc(&d)) || d.Width != W || d.Height != H) {
        rt->Release();
        s_st.composeFails++;
        return;
    }
    if (mode == VRMM_LEFT) {
        const RECT src = {0, 0, (LONG)W, (LONG)H};
        hr = dev->StretchRect(s_eyeSurf, &src, rt, &src, D3DTEXF_NONE);
    } else { // sbs: each half W/2 x H/2 keeps the eye aspect in the band y H/4 .. 3H/4
        DWORD xd = 0;
        const int vp[4] = {0, 0, (int)W, (int)H};
        if (VrRd32(kXdPtr, &xd) && xd) o_SetVp((void*)xd, NULL, vp);
        o_SetRS(kRsColorWrite, 0xF);
        dev->Clear(0, NULL, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        const RECT src = {0, 0, (LONG)(2 * W), (LONG)H};
        const RECT dst = {0, (LONG)(H / 4), (LONG)W, (LONG)(H / 4 + H / 2)};
        hr = dev->StretchRect(s_eyeSurf, &src, rt, &dst, s_st.stretchLinear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
    }
    rt->Release();
    if (FAILED(hr)) s_st.composeFails++;
    else if (!s_bbFresh) s_st.composeStale++;
}

static void VrEye1Post(void* wnd, LONGLONG t3) {
    VrNoiseRestore("eye loop"); // first, so nothing later in this function can skip it
    // flare quads: the engine's words back after eye 1's scene; the store ends with this loop
    if (s_flUse) {
        UINT missed = 0;
        if (VrFlWrite(VRFLW_MONO, &missed) < 0) VrFault("Flare");
        else s_st.flareMissed += missed;
    }
    s_flN = 0;
    s_flUse = false;
    IDirect3DDevice9* dev = VrD3d9ExDevice();
    VrTsIssue(3);
    const LONGLONG t4 = VrQpc();
    if (s_fresh && s_leftOk && s_eyeSurf && dev) {
        if (VrCopyEye(dev, true)) {
            s_st.fresh++;
            s_st.validStamp = s_stamp;
            s_bbFresh = true;
            s_eyeValid = true;
            // the screen fade and the brightness filter on both eyes (the HUD panel takes them out of the HUD pass)
            VrHudEyePost(dev, s_eyeSurf, 2 * s_eyeW, s_eyeH);
            // XR frame: the event query after the pair's copies (VrRenderEyeWait waits on it before the D3D11 side reads)
            if (s_eyeQ && VrLoopInFrame()) {
                const HRESULT hq = s_eyeQ->Issue(D3DISSUE_END);
                if (SUCCEEDED(hq)) s_eyeQStamp = s_stamp;
                else {
                    VR_REL(s_eyeQ);
                    s_eyeQStamp = 0;
                    s_eyeQFailTick = GetTickCount() | 1;
                    VrQLog("vr-render: eye texture event query Issue failed (0x%08X): recreated within 5 s", (unsigned)hq);
                }
            }
        }
    } else {
        s_st.stale++;
    }
    // desktop mirror
    char why[sizeof(s_st.mirrorWhy)] = "";
    const UINT mode = VrMirrorModeEff(why, sizeof(why));
    s_st.mirrorMode = mode;
    s_st.mirrorFps = VrCfgMirrorFps();
    s_presentDue = VrMirrorDue(mode);
    // the next Present shows this frame when: no fresh eyes, MirrorFps due, the menu open, or one of the persistent force
    // rules of VrRenderSkipPresent holds (no event queries, the last CheckDeviceState not OK, the client size changed)
    bool willPresent = !s_bbFresh || s_presentDue || g_gpOpen != 0 || s_fenceFailed || !s_stateOk;
    if (!willPresent && (mode == VRMM_LEFT || mode == VRMM_SBS)) {
        SIZE sz;
        willPresent = !VrClientSize(&sz) || sz.cx != s_lastClient.cx || sz.cy != s_lastClient.cy;
    }
    if ((mode == VRMM_LEFT || mode == VRMM_SBS) && willPresent && dev) {
        BYTE capture = 0;
        VrRdWndByte(wnd, 0x8F, &capture);
        if (!s_eyeValid) VrCopy(why, sizeof(why), "no complete eye pair yet: right eye shown");
        else if (capture) VrCopy(why, sizeof(why), "window capture requested this frame: right eye shown");
        else if (s_fadeNow) VrCopy(why, sizeof(why), "fade-previous-frame mode: right eye shown");
        else if (s_noClearNow) VrCopy(why, sizeof(why), "no colour clear: right eye shown");
        else if (!s_st.stretchFromTex) VrCopy(why, sizeof(why), "the driver cannot StretchRect from a texture: right eye shown");
        else if (!s_st.convBackOk)
            VrCopy(why, sizeof(why), "StretchRect A8R8G8B8 -> back-buffer format not supported: right eye shown");
        else VrCompose(dev, mode);
    }
    VrCopy(s_mirrorWhyEye, sizeof(s_mirrorWhyEye), why);
    VrTsIssue(4);
    VrTsEnd();
    const LONGLONG t5 = VrQpc();
    const LONGLONG part[5] = {s_fr.queue, s_fr.t1 - s_fr.t0, s_fr.seam, t4 - t3, t5 - t4};
    VrAccAddCpu(part);
    s_loop = false;
}

static void __fastcall VrThunk_Eye1(void* wnd, void* edx) {
    const bool mine = s_loop && !s_faulted && VrIsGameWnd(wnd);
    if (!mine) s_loop = false;
    const LONGLONG t3 = mine ? VrQpc() : 0;
    o_Scene(wnd, edx); // stock 0x6577F6: eye 1 = right
    VrBodyEye1Post(wnd); // the body unit's bones back (keyed on its own state, also when this loop is not ours)
    if (mine) VrEye1Post(wnd, t3);
}

// ============================================================================================
// R8. Culling fov
// ============================================================================================
struct VrCullIn { BYTE cam6D; UINT xdW, xdH; };
// 1 = XGameWnd's world camera (fields read), 0 = another camera, -1 = exception
static int VrCullReads(DWORD cam, VrCullIn* o) {
    __try {
        const DWORD gw = Rd(kGameWndPtr);
        if (!gw || cam != gw + 0x3F8) return 0;
        if (!Readable((const void*)gw, 4) || Rd(gw) != kGameWndVt) return 0;
        if (!Readable((const void*)cam, 0x70) || Rd(cam) != kCamVt) return 0;
        o->cam6D = *(const volatile BYTE*)(cam + 0x6D);
        o->xdW = o->xdH = 0;
        const DWORD xd = Rd(kXdPtr);
        if (xd && Readable((const void*)(xd + 0x0A), 4)) {
            o->xdW = *(const volatile WORD*)(xd + 0x0A);
            o->xdH = *(const volatile WORD*)(xd + 0x0C);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Half-extents (tangents) of the union of both eyes' frusta: horizontal Th, vertical Tv. In an XR frame with this frame's
// early views: Th = max over the eyes of max(-tan l, tan r), Tv = max over the eyes of max(tan u, -tan d); else the test
// fov (the eyes mirror each other).
static void VrCullTangents(double* Th, double* Tv) {
    if (VrLoopInFrame() && s_frameActive) {
        double th = 0.0, tv = 0.0;
        for (int e = 0; e < 2; e++) {
            double t4[4];
            VrFovTangents(s_frameViews.fov[e], t4);
            const double h = -t4[0] > t4[1] ? -t4[0] : t4[1], v = t4[2] > -t4[3] ? t4[2] : -t4[3];
            if (h > th) th = h;
            if (v > tv) tv = v;
        }
        *Th = th;
        *Tv = tv;
        return;
    }
    float fov[VRFOV_N];
    VrCfgFov(fov);
    const double tL = tan(fov[VRFOV_LEFT] * kDeg), tR = tan(fov[VRFOV_RIGHT] * kDeg);
    const double tU = tan(fov[VRFOV_UP] * kDeg), tD = tan(fov[VRFOV_DOWN] * kDeg);
    *Tv = tU > tD ? tU : tD;
    *Th = tL > tR ? tL : tR;
}

// The culling fov of the world camera (no counters): the union of both eyes' frusta at the aspect a, plus CullMarginDeg
// on each side, at most kCullCapRad, never below fovIn. 1 = computed, 0 = not XGameWnd's world camera, -1 = exception.
struct VrCullOut { float fov; double aspect; BYTE cam6D; float marginDeg; bool clamped; float coveredDeg; };
static int VrCullCompute(DWORD cam, float fovIn, VrCullOut* o) {
    VrCullIn in;
    memset(&in, 0, sizeof(in));
    const int r = VrCullReads(cam, &in);
    if (r <= 0) return r;
    double aXd = 1.0;
    if (in.xdW && in.xdH) aXd = (double)in.xdW / (double)in.xdH;
    else if (s_eyeW && s_eyeH) aXd = (double)s_eyeW / (double)s_eyeH;
    const double aProj = in.cam6D ? aXd : 1.0;
    const double a = aProj < aXd ? aProj : aXd; // never larger than either aspect the culling lineages could use
    double Th = 0.0, Tv = 0.0;
    VrCullTangents(&Th, &Tv);
    const double T = Tv > Th / a ? Tv : Th / a;
    const float marginDeg = VrCfgMargin();
    const double m = marginDeg * kDeg;
    double out = 2.0 * (atan(T) + m);
    o->clamped = false;
    o->coveredDeg = 0.0f;
    if (out > kCullCapRad) {
        out = kCullCapRad;
        o->clamped = true;
        // the eye half-angle the capped fov covers on the binding axis
        const double half = kCullCapRad * 0.5 - m;
        o->coveredDeg = (float)((Th / a > Tv ? atan(tan(half) * a) : half) / kDeg);
    }
    if (out < fovIn) out = fovIn;
    o->fov = (float)out;
    o->aspect = a;
    o->cam6D = in.cam6D;
    o->marginDeg = marginDeg;
    return 1;
}

// One culling fov applied to a world pass (R9 or R7): the cull block and cullCalls. The "culling fov" line is queued for
// R9 values only (R7 logs its own line).
static void VrCullNote(float fovIn, const VrCullOut& c, bool fromR9) {
    VrStereoStatus& s = s_st;
    s.cullCalls++;
    s.cullInDeg = (float)(fovIn / kDeg);
    s.cullOutDeg = (float)(c.fov / kDeg);
    s.cullAspect = (float)c.aspect;
    s.cullCam6D = c.cam6D;
    s.cullMarginDeg = c.marginDeg;
    if (c.clamped) s_cullCoveredDeg = c.coveredDeg;
    if (c.clamped && !s.cullClamped && !s_cullClampLogged) s_cullClampPending = true;
    s.cullClamped = c.clamped;
    if (fromR9 && fabsf(s.cullOutDeg - s_cullLoggedDeg) > 0.5f) s_cullPending = true;
}

// The body unit's shadow wrap: the R7 thunk applies first person's hide list on the main pass (see VrThunk_WorldPass)
bool VrRenderWorldPassLive() { return s_armed && !s_faulted; }

bool VrRenderCullFov(DWORD cam, float fovIn, float* fovOut) {
    if (!s_armed) return false;
    if (!fovOut || s_faulted) return false;
    VrCullOut c;
    const int r = VrCullCompute(cam, fovIn, &c);
    if (r < 0) { VrFault("CullFov"); return false; }
    if (r == 0) return false;
    *fovOut = c.fov;
    VrCullNote(fovIn, c, true);
    return true;
}

// ============================================================================================
// R7. World pass: 0x46C248 call 0x621A50 -> VrThunk_WorldPass
// ============================================================================================
// cam+0x04..+0x18 as raw bits: rect l t r b, projection distance (+0x14), vertical fov (+0x18); pose = cam+0x1C..+0x48 as
// raw bits: eye x y z w, target x y z w, up x y z w (H1)
struct VrPassCam { DWORD f[6]; DWORD pose[12]; };
// 1 = XGameWnd's pass with its world camera (fields read), 0 = another window / camera, -1 = exception. *modeId = the main
// camera handler's mode id ([[[[0x915750]+0x144]+0x4B4]+8]; 0 = no camera item or unreadable), status only.
static int VrPassRead(void* wnd, void* cam, VrPassCam* o, DWORD* modeId) {
    __try {
        const DWORD gw = Rd(kGameWndPtr);
        if (!gw || (DWORD)wnd != gw || (DWORD)cam != gw + 0x3F8) return 0;
        if (!Readable((const void*)gw, 0x3F8 + 0x4C)) return 0;
        if (Rd(gw) != kGameWndVt || Rd((DWORD)cam) != kCamVt) return 0;
        memcpy(o->f, (const void*)((DWORD)cam + 4), sizeof(o->f));
        memcpy(o->pose, (const void*)((DWORD)cam + 0x1C), sizeof(o->pose));
        if (modeId) {
            *modeId = 0;
            const DWORD item = Rd(kCamItem);
            const DWORD h = (item && Readable((const void*)(item + 0x144), 4)) ? Rd(item + 0x144) : 0;
            const DWORD mode = (h && Readable((const void*)(h + 0x4B4), 4)) ? Rd(h + 0x4B4) : 0;
            if (mode && Readable((const void*)(mode + 8), 4)) *modeId = Rd(mode + 8);
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// After the build: cam+0x14 / +0x18 back to the saved bits. ours = the fields as the setter left them (compare-before-write:
// when cam+0x04..+0x18 differ from them, the fields stay as found); ours = NULL writes without the compare. 1 = written
// back, 0 = changed (left), -1 = exception.
static int VrPassRestore(void* cam, const VrPassCam* saved, const VrPassCam* ours) {
    __try {
        const DWORD c = (DWORD)cam;
        if (!Readable((const void*)c, 0x1C)) return -1;
        if (ours && memcmp((const void*)(c + 4), ours->f, sizeof(ours->f)) != 0) return 0;
        *(volatile DWORD*)(c + 0x14) = saved->f[4];
        *(volatile DWORD*)(c + 0x18) = saved->f[5];
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void VrPassNote(float in, const VrCullOut& c, DWORD modeId) {
    VrStereoStatus& s = s_st;
    s.passWidened++;
    s.passModeId = modeId;
    s.passInDeg = (float)(in / kDeg);
    s.passOutDeg = (float)(c.fov / kDeg);
    VrCullNote(in, c, false);
    const DWORD now = GetTickCount();
    if ((fabsf(s.passOutDeg - s_passLoggedDeg) > 0.5f || modeId != s_passLoggedMode) &&
        (!s_passLogTick || now - s_passLogTick >= 1000)) {
        s_passLogTick = now | 1;
        s_passLoggedDeg = s.passOutDeg;
        s_passLoggedMode = modeId;
        VrQLog("vr-render: R7 world pass: culling fov %.1f -> %.1f deg (camera mode 0x%08X)", s.passInDeg, s.passOutDeg,
               modeId);
    }
}

static void VrPassChanged() {
    s_st.passChanged++;
    if (s_passChangedLogged) return;
    s_passChangedLogged = true;
    VrQLog("vr-render: R7 camera fields changed during the world pass: left as the game wrote them");
}

// ---- H1: the head pose on the world camera (head-on-boom) ----
// The session's app space (LOCAL or STAGE, VrXrStatus.space; OpenXR axes x right, y up, -z forward) -> game axes (x right,
// y up, z forward): p = (x, y, -z), q = (-qx, -qy, qz, qw).
struct VrV3 { double x, y, z; };
// v rotated by the unit quaternion q (x y z w): v + 2 q.xyz x (q.xyz x v + w v)
static VrV3 VrRotQ(const double q[4], const VrV3& v) {
    const double tx = q[1] * v.z - q[2] * v.y + q[3] * v.x;
    const double ty = q[2] * v.x - q[0] * v.z + q[3] * v.y;
    const double tz = q[0] * v.y - q[1] * v.x + q[3] * v.z;
    VrV3 o;
    o.x = v.x + 2.0 * (q[1] * tz - q[2] * ty);
    o.y = v.y + 2.0 * (q[2] * tx - q[0] * tz);
    o.z = v.z + 2.0 * (q[0] * ty - q[1] * tx);
    return o;
}
// rotation about the game's y axis: (0, 0, 1) -> (sin a, 0, cos a), the game's forward at yaw a
static VrV3 VrRotY(double a, const VrV3& v) {
    const double c = cos(a), s = sin(a);
    VrV3 o;
    o.x = v.x * c + v.z * s;
    o.y = v.y;
    o.z = -v.x * s + v.z * c;
    return o;
}

// The head from the two eye views: centre (positions valid only), orientation = the normalised sum of both eyes'
// orientations (the second sign-matched), forward / up, IPD (valid positions, else TestIpdMm, at most 0.1 m) and the
// angle between the eyes' orientations (cant). raw* = the same head in the app space.
struct VrHead { VrV3 p; bool posOk; VrV3 f, u; double ipdM, cantDeg; double rawP[3], rawQ[4]; };
static void VrHeadFrom(const VrXrViews& v, VrHead* h) {
    double qa[4], qb[4];
    for (int i = 0; i < 4; i++) {
        qa[i] = v.pose[0].q[i];
        qb[i] = v.pose[1].q[i];
    }
    const double na = sqrt(qa[0] * qa[0] + qa[1] * qa[1] + qa[2] * qa[2] + qa[3] * qa[3]);
    const double nb = sqrt(qb[0] * qb[0] + qb[1] * qb[1] + qb[2] * qb[2] + qb[3] * qb[3]);
    for (int i = 0; i < 4; i++) {
        qa[i] = na > 0.0 ? qa[i] / na : (i == 3 ? 1.0 : 0.0);
        qb[i] = nb > 0.0 ? qb[i] / nb : (i == 3 ? 1.0 : 0.0);
    }
    const double dot = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
    const double sg = dot < 0.0 ? -1.0 : 1.0, ad = fabs(dot) > 1.0 ? 1.0 : fabs(dot);
    h->cantDeg = 2.0 * atan2(sqrt(1.0 - ad * ad), ad) / kDeg; // 2 acos(|dot|)
    double q[4], nq = 0.0;
    for (int i = 0; i < 4; i++) {
        q[i] = qa[i] + sg * qb[i];
        nq += q[i] * q[i];
    }
    nq = sqrt(nq);
    for (int i = 0; i < 4; i++) {
        q[i] = nq > 0.0 ? q[i] / nq : qa[i];
        h->rawQ[i] = q[i];
    }
    const double qg[4] = {-q[0], -q[1], q[2], q[3]}; // game axes
    const VrV3 zf = {0.0, 0.0, 1.0}, yu = {0.0, 1.0, 0.0};
    h->f = VrRotQ(qg, zf);
    h->u = VrRotQ(qg, yu);
    h->posOk = v.posOk;
    for (int i = 0; i < 3; i++) h->rawP[i] = 0.5 * ((double)v.pose[0].p[i] + (double)v.pose[1].p[i]);
    if (v.posOk) {
        h->p.x = h->rawP[0];
        h->p.y = h->rawP[1];
        h->p.z = -h->rawP[2];
        const double dx = (double)v.pose[0].p[0] - v.pose[1].p[0], dy = (double)v.pose[0].p[1] - v.pose[1].p[1],
                     dz = (double)v.pose[0].p[2] - v.pose[1].p[2];
        h->ipdM = sqrt(dx * dx + dy * dy + dz * dz);
        if (!VrFinite(h->ipdM) || h->ipdM > 0.1) h->ipdM = VrCfgIpd() / 1000.0;
    } else {
        h->p.x = s_headP[0];
        h->p.y = s_headP[1];
        h->p.z = s_headP[2];
        h->ipdM = VrCfgIpd() / 1000.0;
    }
}

// cam+0x1C..+0x48: writes the x y z dwords of eye / target / up (the w dwords stay); 1 = written, 0 = not readable,
// -1 = exception
static int VrPoseWrite(void* cam, const DWORD pose[12]) {
    __try {
        const DWORD c = (DWORD)cam;
        if (!Readable((const void*)(c + 0x1C), 48)) return 0;
        for (int i = 0; i < 12; i++)
            if ((i & 3) != 3) *(volatile DWORD*)(c + 0x1C + 4 * (DWORD)i) = pose[i];
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// After the build: the 12 saved dwords back while cam+0x1C..+0x48 hold what H1 wrote (ours; NULL = without the
// compare). 1 = written back, 0 = changed (left), -1 = exception.
static int VrPoseRestore(void* cam, const DWORD saved[12], const DWORD* ours) {
    __try {
        const DWORD c = (DWORD)cam;
        if (!Readable((const void*)(c + 0x1C), 48)) return -1;
        if (ours && memcmp((const void*)(c + 0x1C), ours, 48) != 0) return 0;
        for (int i = 0; i < 12; i++) *(volatile DWORD*)(c + 0x1C + 4 * (DWORD)i) = saved[i];
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void VrPoseChanged() {
    s_view.poseChanged++;
    if (s_poseChangedLogged) return;
    s_poseChangedLogged = true;
    VrQLog("vr-render: H1 camera inputs changed during the world pass: left as the game wrote them");
}

// The per-eye views line: the first latch of a session (and after a recentre request), and when the cant or a fov angle
// moves by more than 0.1 degree; one line when the eyes are canted (the engine renders parallel eyes).
static void VrViewsLog(const VrXrViews& v, const VrHead& h) {
    float fd[2][4];
    bool moved = s_viewLogPending || fabsf((float)h.cantDeg - s_viewLoggedCant) > 0.1f;
    for (int e = 0; e < 2; e++) {
        const VrXrFov& f = v.fov[e];
        fd[e][0] = (float)(f.l / kDeg);
        fd[e][1] = (float)(f.r / kDeg);
        fd[e][2] = (float)(f.u / kDeg);
        fd[e][3] = (float)(f.d / kDeg);
        for (int k = 0; k < 4; k++)
            if (fabsf(fd[e][k] - s_viewLogged[e][k]) > 0.1f) moved = true;
    }
    if (!moved) return;
    s_viewLogPending = false;
    memcpy(s_viewLogged, fd, sizeof(fd));
    s_viewLoggedCant = (float)h.cantDeg;
    const VrXrPose& a = v.pose[0];
    const VrXrPose& b = v.pose[1];
    VrQLog("vr-render: views: left pos (%.3f %.3f %.3f) q (%.4f %.4f %.4f %.4f) fov %.1f %.1f %.1f %.1f deg; right pos "
           "(%.3f %.3f %.3f) q (%.4f %.4f %.4f %.4f) fov %.1f %.1f %.1f %.1f deg; IPD %.1f mm, cant %.2f deg, tracked %d, "
           "positions %s",
           a.p[0], a.p[1], a.p[2], a.q[0], a.q[1], a.q[2], a.q[3], fd[0][0], fd[0][1], fd[0][2], fd[0][3], b.p[0], b.p[1],
           b.p[2], b.q[0], b.q[1], b.q[2], b.q[3], fd[1][0], fd[1][1], fd[1][2], fd[1][3], h.ipdM * 1000.0, h.cantDeg,
           v.tracked ? 1 : 0, v.posOk ? "valid" : "not valid");
    if (h.cantDeg > 0.1 && !s_cantLogged) {
        s_cantLogged = true;
        VrQLog("vr-render: the eyes are canted %.2f deg: the engine renders parallel eyes", h.cantDeg);
    }
}

// H1 (in an XR frame, at XGameWnd's world pass, before 0x621A50): late latch of this frame's views, then the head on the
// boom. Base = the game camera as committed (saved): eye e0 = cam+0x1C, yaw Bg of (target - eye); the head relative to
// the recentre point (yaw0, p0), scaled by WorldScale (offset at most 1 world unit), rotated by Bg: eye = e0 + R_y(Bg) o,
// target = eye + forward, up. Providers, asked in this order: the Mooch steering (VrMoochView, gpig_vr_mooch.cpp: base
// yaw its B, the eye its chase eye or the game eye for MoochView=rig, its own lean limits), first person (VrFpView,
// gpig_vr_fp.cpp: base yaw Darwin's body yaw B, the eye at his head with the lean limited by the collision casts); else
// the game camera as above. The game camera's own pitch and roll are not used. true = written (ours = the 12 dwords as
// written; the caller puts the saved ones back after the build) and the latch belongs to this frame.
static bool VrH1(void* cam, const VrPassCam& saved, long long t, DWORD stamp, DWORD ours[12]) {
    s_latch.valid = false;
    VrXrViews v;
    memset(&v, 0, sizeof(v));
    VrXrLocateViews(t, &v); // gpig_vr_xr.cpp (its own guard)
    if (!VrViewsUsable(&v)) {
        s_view.latchFails++;
        return false;
    }
    VrHead h;
    VrHeadFrom(v, &h);
    if (h.posOk) {
        s_headP[0] = h.p.x;
        s_headP[1] = h.p.y;
        s_headP[2] = h.p.z;
    }
    VrViewStatus& w = s_view;
    // recentre (button, the controller at RUNNING, or an app space change: the runtime moved it, a system recentre while
    // STAGE is the app space, or the session switched)
    const bool spaceDue = s_spacePending && v.time >= s_spaceTime;
    if (w.recentrePending || spaceDue) {
        const double yaw0 = atan2(h.f.x, h.f.z);
        w.yaw0Deg = (float)(yaw0 / kDeg);
        // without valid positions a space change keeps a zero offset (p0 = the last head position) until the next
        // latch with valid positions takes p0 in the new space; a button recentre keeps the origin
        if (h.posOk || spaceDue) {
            w.p0[0] = (float)h.p.x;
            w.p0[1] = (float)h.p.y;
            w.p0[2] = (float)h.p.z;
        }
        s_p0Due = !h.posOk && (spaceDue || s_p0Due);
        w.recentres++;
        w.recentrePending = false;
        s_spacePending = false;
        s_pubNow = true;
        VrQLog("vr-render: recentred (yaw %.1f deg, head %.3f %.3f %.3f%s%s)", w.yaw0Deg, h.p.x, h.p.y, h.p.z,
               h.posOk ? "" : (s_p0Due ? ", positions not valid: origin at the next valid latch"
                                       : ", positions not valid: origin kept"),
               spaceDue ? ", runtime space change" : "");
    } else if (s_p0Due && h.posOk) {
        w.p0[0] = (float)h.p.x;
        w.p0[1] = (float)h.p.y;
        w.p0[2] = (float)h.p.z;
        s_p0Due = false;
        s_pubNow = true;
        VrQLog("vr-render: recentre origin taken (head %.3f %.3f %.3f)", h.p.x, h.p.y, h.p.z);
    }
    const double yaw0 = w.yaw0Deg * kDeg;
    const VrV3 rel = {h.p.x - w.p0[0], h.p.y - w.p0[1], h.p.z - w.p0[2]};
    const VrV3 P = VrRotY(-yaw0, rel), F = VrRotY(-yaw0, h.f), U = VrRotY(-yaw0, h.u);
    // base: the game camera's eye and yaw
    const VrV3 e0 = {VrFloat(saved.pose[0]), VrFloat(saved.pose[1]), VrFloat(saved.pose[2])};
    const VrV3 tg = {VrFloat(saved.pose[4]), VrFloat(saved.pose[5]), VrFloat(saved.pose[6])};
    const double dx = tg.x - e0.x, dz = tg.z - e0.z;
    if (VrFinite(dx) && VrFinite(dz) && dx * dx + dz * dz >= 1e-8) s_bg = atan2(dx, dz);
    if (!VrFinite(e0.x) || !VrFinite(e0.y) || !VrFinite(e0.z)) {
        s_view.latchFails++;
        return false;
    }
    const double S = VrCfgWorldScale();
    VrV3 o = {S * P.x, S * P.y, S * P.z};
    // the Mooch steering's view (base yaw B, its eye and lean limits) while it owns Mooch
    const float e0f[3] = {(float)e0.x, (float)e0.y, (float)e0.z}, of[3] = {(float)o.x, (float)o.y, (float)o.z};
    VrMoochViewOut mv;
    const bool mooch = VrMoochView(e0f, of, &mv) && VrFinite(mv.baseYaw);
    VrFpViewOut fv;
    memset(&fv, 0, sizeof(fv));
    const bool fp = !mooch && VrFpView(e0f, of, &fv) && VrFinite(fv.baseYaw);
    VrV3 eye;
    if (mooch) {
        s_bg = mv.baseYaw;
        eye.x = mv.eye[0];
        eye.y = mv.eye[1];
        eye.z = mv.eye[2];
    } else if (fp) {
        s_bg = fv.baseYaw;
        eye.x = fv.eye[0];
        eye.y = fv.eye[1];
        eye.z = fv.eye[2];
    } else {
        const double ol = sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
        if (ol > 1.0) {
            o.x /= ol;
            o.y /= ol;
            o.z /= ol;
        }
        const VrV3 ob = VrRotY(s_bg, o);
        eye.x = e0.x + ob.x;
        eye.y = e0.y + ob.y;
        eye.z = e0.z + ob.z;
    }
    const VrV3 fw = VrRotY(s_bg, F), up = VrRotY(s_bg, U);
    memcpy(ours, saved.pose, sizeof(saved.pose));
    ours[0] = VrBits((float)eye.x);
    ours[1] = VrBits((float)eye.y);
    ours[2] = VrBits((float)eye.z);
    ours[4] = VrBits((float)(eye.x + fw.x));
    ours[5] = VrBits((float)(eye.y + fw.y));
    ours[6] = VrBits((float)(eye.z + fw.z));
    ours[8] = VrBits((float)up.x);
    ours[9] = VrBits((float)up.y);
    ours[10] = VrBits((float)up.z);
    const int r = VrPoseWrite(cam, ours);
    if (r < 0) {
        VrPoseRestore(cam, saved.pose, NULL); // a write cut short: the saved camera back
        VrFault("WorldPass H1");
        return false;
    }
    if (r == 0) {
        s_view.latchFails++;
        return false;
    }
    s_latch.valid = true;
    s_latch.stamp = stamp;
    s_latch.v = v;
    s_latch.ipdM = h.ipdM;
    s_bgValid = true;
    s_bgStamp = stamp;
    w.boomMooch = mooch;
    w.boomFpKind = fp ? fv.kind : VRFV_NONE;
    // status
    w.latches++;
    w.poseWrites++;
    for (int i = 0; i < 3; i++) w.rawP[i] = (float)h.rawP[i];
    for (int i = 0; i < 4; i++) w.rawQ[i] = (float)h.rawQ[i];
    w.headPos[0] = (float)P.x;
    w.headPos[1] = (float)P.y;
    w.headPos[2] = (float)P.z;
    w.headFwd[0] = (float)F.x;
    w.headFwd[1] = (float)F.y;
    w.headFwd[2] = (float)F.z;
    w.boomYawDeg = (float)(s_bg / kDeg);
    w.worldScale = (float)S;
    w.ipdMm = (float)(h.ipdM * 1000.0);
    w.sep = (float)(S * h.ipdM * 0.5);
    for (int e = 0; e < 2; e++) {
        w.fovDeg[e][0] = (float)(v.fov[e].l / kDeg);
        w.fovDeg[e][1] = (float)(v.fov[e].r / kDeg);
        w.fovDeg[e][2] = (float)(v.fov[e].u / kDeg);
        w.fovDeg[e][3] = (float)(v.fov[e].d / kDeg);
    }
    w.cantDeg = (float)h.cantDeg;
    VrViewsLog(v, h);
    return true;
}

// Armed: when the world camera's fov at this pass is below the culling fov (the passes that skip the 0x46C0EF call), the
// engine's setter 0x65F961 applies the culling fov with the camera's own rect (fov and projection distance stay consistent
// for both culling lineages), 0x621A50 builds, culls and queues with it, and the two fields go back. Gameplay passes hold
// R9's value already (out == in) and run the stock call only. The restore depends on this pass's widen only, so a fault
// in between puts the fields back too. In an XR frame H1 writes the head pose first (the build, the culling and R6 use
// it) and its 12 saved dwords go back after the build: without that restore a tick without a camera update (Pause) would
// take the written pose as its base and drift, and the next update would see a head-moved camera.
static char __fastcall VrThunk_WorldPass(void* wnd, void* edx, void* cam, void* viewOut, float f) {
    VrPassCam saved, ours;
    DWORD poseOurs[12];
    bool widened = false, haveOurs = false, posed = false, mainPass = false;
    if (s_armed && !s_faulted) {
        DWORD modeId = 0;
        const int r = VrPassRead(wnd, cam, &saved, &modeId);
        if (r < 0) VrFault("WorldPass");
        else if (r > 0) {
            mainPass = true;
            s_st.passCalls++;
            long long t = 0;
            DWORD stamp = 0;
            if (VrLoopFrameTime(&t, &stamp)) posed = VrH1(cam, saved, t, stamp, poseOurs);
            const float in = VrFloat(saved.f[5]), h = VrFloat(saved.f[3]);
            VrCullOut c;
            int k = 0;
            if (!s_faulted && VrFinite(in) && in > 0.01f && in < (float)kCullCapRad && VrFinite(h) && h > 0.0f) {
                k = VrCullCompute((DWORD)cam, in, &c);
                if (k < 0) VrFault("WorldPass");
            }
            if (k > 0 && c.fov > in) {
                float rect[4];
                memcpy(rect, saved.f, sizeof(rect));
                o_SetVpF(cam, NULL, rect, c.fov); // stock 0x65F961 (game call, outside every __try)
                widened = true;
                haveOurs = VrPassRead(wnd, cam, &ours, NULL) > 0;
                if (haveOurs) VrPassNote(in, c, modeId);
                else VrFault("WorldPass");
            }
        }
    }
    // the body unit's mesh mask for this build (a visible body), then first person's hide list (Darwin unless his body is
    // drawn on this pass, his hidden gadget items, Mooch near the eye): WORD +0x10 bit 0 cleared for this build only, put
    // back after it where each word holds the value written. Both eyes draw the records this build queues; the mask is
    // read by the skin draw inside it
    const bool darwinBit0 = mainPass && !s_faulted ? VrBodyWorldPassPre(true) : false;
    const int hidden = mainPass && !s_faulted ? VrFpHideApply(darwinBit0) : 0;
    s_inPass = true; // builder log: calls from inside the world pass
    const char ret = o_SceneBuild(wnd, edx, cam, viewOut, f); // stock 0x621A50
    s_inPass = false;
    if (hidden) VrFpHideRestore();
    VrBodyWorldPassPost(); // the mask back where the dword holds ours (no-op without a mask write)
    if (widened) {
        const int k = VrPassRestore(cam, &saved, haveOurs ? &ours : NULL);
        if (k < 0) VrFault("WorldPass");
        else if (k == 0) VrPassChanged();
    }
    if (posed) { // H1 restore (required: see above)
        const int k = VrPoseRestore(cam, saved.pose, poseOurs);
        if (k < 0) VrFault("WorldPass H1");
        else if (k == 0) VrPoseChanged();
    }
    return ret;
}

// ============================================================================================
// R15. Headset frame interface (VR limiter, gpig_vr_loop.cpp; device thread)
// ============================================================================================
void VrRenderFrameViews(const VrXrViews* early) {
    if (early && VrViewsUsable(early)) {
        s_frameViews = *early;
        s_frameActive = true;
        return;
    }
    memset(&s_frameViews, 0, sizeof(s_frameViews));
    s_frameActive = false;
    if (!early) s_latch.valid = false; // end of the frame: the latch belongs to it
}

// The Mooch steering's head input (gpig_vr_mooch.cpp, at Present): this frame's early views, converted as H1 converts the
// late ones, relative to the recentre yaw and origin
bool VrRenderHeadEarly(float* yawRelRad, float* pitchUpRad, float pRel[3]) {
    if (!yawRelRad || !pitchUpRad || !pRel || !s_frameActive || !s_view.recentres) return false;
    VrHead h;
    VrHeadFrom(s_frameViews, &h);
    const double yaw0 = s_view.yaw0Deg * kDeg;
    const VrV3 rel = {h.p.x - s_view.p0[0], h.p.y - s_view.p0[1], h.p.z - s_view.p0[2]};
    const VrV3 P = VrRotY(-yaw0, rel), F = VrRotY(-yaw0, h.f);
    const double yaw = atan2(F.x, F.z), pitch = atan2(F.y, sqrt(F.x * F.x + F.z * F.z));
    if (!VrFinite(yaw) || !VrFinite(pitch) || !VrFinite(P.x) || !VrFinite(P.y) || !VrFinite(P.z)) return false;
    *yawRelRad = (float)yaw;
    *pitchUpRad = (float)pitch;
    pRel[0] = (float)P.x;
    pRel[1] = (float)P.y;
    pRel[2] = (float)P.z;
    return true;
}

bool VrRenderLastBaseYaw(float* yawRad, DWORD* stamp) {
    if (!yawRad || !stamp || !s_bgValid) return false;
    *yawRad = (float)s_bg;
    *stamp = s_bgStamp;
    return true;
}

bool VrRenderEyeWait(DWORD stamp, DWORD timeoutMs, VrXrSubmitIn* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!s_armed || s_faulted || !s_eyeValid || !s_eyeQ || !s_eyeSurf) return false;
    if (s_st.validStamp != stamp || s_eyeQStamp != stamp || !s_latch.valid || s_latch.stamp != stamp) return false;
    VrQpcInit();
    const LONGLONG t0 = VrQpc(), limit = s_qpcFreq > 0 ? s_qpcFreq * (LONGLONG)timeoutMs / 1000 : 0;
    for (UINT polls = 1;; polls++) {
        const HRESULT hr = s_eyeQ->GetData(NULL, 0, D3DGETDATA_FLUSH);
        if (hr == S_OK) break;
        if (hr != S_FALSE) return false; // an error (device lost, removed): no eyes this frame
        if (!limit || VrQpc() - t0 >= limit) return false;
        YieldProcessor();
        if ((polls & 63) == 0) Sleep(0);
    }
    out->eyes = true;
    out->handle = s_st.eyeHandle;
    out->gen = s_st.eyeGen;
    out->eyeW = s_eyeW;
    out->eyeH = s_eyeH;
    out->views = s_latch.v;
    return true;
}

// ---- HUD eye markers (gpig_vr_hud.cpp) ----
// Mono pixel of the world point X on this render's mono camera; false = at or behind the w = 0 plane
static bool VrHmMono(const double X[3], double q[2]) {
    const float* M = s_hmM;
    const double cx = X[0] * M[0] + X[1] * M[4] + X[2] * M[8] + M[12];
    const double cy = X[0] * M[1] + X[1] * M[5] + X[2] * M[9] + M[13];
    const double cw = X[0] * M[3] + X[1] * M[7] + X[2] * M[11] + M[15];
    if (!(cw > 1e-9)) return false;
    q[0] = cx / cw - s_hmOff[0];
    q[1] = cy / cw - s_hmOff[1];
    return true;
}

int VrRenderHudEyePx(DWORD stamp, const float* P, const double a[2], double out[2][2]) {
    if (!s_armed || s_faulted || s_hmStamp != stamp || s_flTanStamp != stamp || !s_eyeW || !s_eyeH) return 0;
    const float* V = s_hmV;
    if (!VrFlRigid(V)) return 0;
    // the view axes and the eye from V (rows r.x u.x f.x / r.y u.y f.y / r.z u.z f.z / -eye.r -eye.u -eye.f)
    const double r[3] = {V[0], V[4], V[8]}, u[3] = {V[1], V[5], V[9]}, f[3] = {V[2], V[6], V[10]};
    double E[3];
    for (int k = 0; k < 3; k++) E[k] = -(V[12] * r[k] + V[13] * u[k] + V[14] * f[k]);
    // depth: P's view depth, or far enough that the eyes see no disparity
    double D = 1e4;
    if (P) {
        D = (P[0] - E[0]) * f[0] + (P[1] - E[1]) * f[1] + (P[2] - E[2]) * f[2];
        if (!(D > 1e-3) || !(D < 1e7)) return 0;
    }
    float Q[3];
    if (!P && !a) return 0;
    if (P && !a) { // the world point itself
        for (int k = 0; k < 3; k++) Q[k] = P[k];
    } else {
        // the mono pixel of the direction (tx, ty, 1) is affine in tx, ty: solve it for the anchor a
        double q00[2], q10[2], q01[2], X[3];
        for (int k = 0; k < 3; k++) X[k] = E[k] + f[k];
        if (!VrHmMono(X, q00)) return 0;
        for (int k = 0; k < 3; k++) X[k] = E[k] + f[k] + r[k];
        if (!VrHmMono(X, q10)) return 0;
        for (int k = 0; k < 3; k++) X[k] = E[k] + f[k] + u[k];
        if (!VrHmMono(X, q01)) return 0;
        const double a0 = q10[0] - q00[0], a1 = q10[1] - q00[1], b0 = q01[0] - q00[0], b1 = q01[1] - q00[1];
        const double det = a0 * b1 - b0 * a1, d0 = a[0] - q00[0], d1 = a[1] - q00[1];
        if (!(fabs(det) >= 1e-9) || !(fabs(det) < 1e30)) return 0;
        const double tx = (d0 * b1 - b0 * d1) / det, ty = (a0 * d1 - d0 * a1) / det;
        if (!(fabs(tx) < 1e3) || !(fabs(ty) < 1e3)) return 0;
        for (int k = 0; k < 3; k++) Q[k] = (float)(E[k] + D * (tx * r[k] + ty * u[k] + f[k]));
    }
    VrFlGeom g;
    if (!VrFlGeomCalc(V, s_hmM, s_hmOff[0], s_hmOff[1], (double)s_eyeW, (double)s_eyeH, s_flTan, s_flSep, Q, &g)) return 0;
    for (int e = 0; e < 2; e++) {
        out[e][0] = g.pe[e][0];
        out[e][1] = g.pe[e][1];
    }
    return 1;
}

int VrRenderEyePxPerTan(DWORD stamp, double ppt[2][2]) {
    if (!s_armed || s_faulted || s_flTanStamp != stamp || !s_eyeW || !s_eyeH) return 0;
    for (int e = 0; e < 2; e++) {
        const double* T = s_flTan + 4 * e; // tan l, r, u, d
        if (!(T[1] - T[0] > 1e-6) || !(T[2] - T[3] > 1e-6)) return 0;
        ppt[e][0] = (double)s_eyeW / (T[1] - T[0]);
        ppt[e][1] = (double)s_eyeH / (T[2] - T[3]);
    }
    return 1;
}

int VrRenderMonoAxes(double r[3], double u[3], double f[3], double E[3]) {
    if (!s_armed || s_faulted || !s_hmStamp) return 0;
    const float* V = s_hmV;
    if (!VrFlRigid(V)) return 0;
    for (int k = 0; k < 3; k++) {
        r[k] = V[4 * k];
        u[k] = V[4 * k + 1];
        f[k] = V[4 * k + 2];
    }
    for (int k = 0; k < 3; k++) E[k] = -(V[12] * r[k] + V[13] * u[k] + V[14] * f[k]);
    return 1;
}

IDirect3DSurface9* VrRenderEyeSurfFor(DWORD stamp, UINT* w, UINT* h) {
    if (!s_armed || s_faulted || !s_eyeValid || !s_eyeSurf || s_st.validStamp != stamp) return NULL;
    if (w) *w = s_eyeW;
    if (h) *h = s_eyeH;
    s_eyeSurf->AddRef();
    return s_eyeSurf;
}

void VrRenderEyeReissue(DWORD stamp) {
    if (!s_eyeQ || s_eyeQStamp != stamp || !VrLoopInFrame()) return;
    const HRESULT hq = s_eyeQ->Issue(D3DISSUE_END);
    if (FAILED(hq)) {
        VR_REL(s_eyeQ);
        s_eyeQStamp = 0;
        s_eyeQFailTick = GetTickCount() | 1;
        VrQLog("vr-render: eye texture event query Issue failed (0x%08X): recreated within 5 s", (unsigned)hq);
    }
}

void VrRenderRecenter() {
    s_view.recentrePending = true;
    s_viewLogPending = true;
    s_cantLogged = false;
    s_pubNow = true;
}

// ---- builder-call log ----
// thiscall cam, one stack argument, ret 4 (as the stock vt[1] 0x65DCF6, which it calls)
static DWORD __fastcall VrHook_CamBuild(void* cam, void* edx, DWORD a);

static int VrBlWorldCam(DWORD cam) {
    __try {
        const DWORD gw = Rd(kGameWndPtr);
        return gw && cam == gw + 0x3F8 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void VrBlNote(DWORD ret, void* cam) {
    s_blCalls++;
    const int wc = VrBlWorldCam((DWORD)cam);
    DWORD stamp = 0;
    VrRd32(kStamp, &stamp);
    const BYTE world = wc > 0 ? 1 : 0, render = stamp == s_presentStamp ? 1 : 0, inPass = s_inPass ? 1 : 0;
    for (UINT i = 0; i < s_blN; i++) {
        VrBlEntry& e = s_bl[i];
        if (e.ret == ret && e.world == world && e.render == render && e.inPass == inPass) { e.n++; return; }
    }
    if (s_blN >= VRBL_N) { s_blDropped++; return; }
    VrBlEntry& e = s_bl[s_blN++];
    e.ret = ret;
    e.world = world;
    e.render = render;
    e.inPass = inPass;
    e.n = 1;
}

static DWORD __fastcall VrHook_CamBuild(void* cam, void* edx, DWORD a) {
    if (s_blState == VRBL_RUNNING && GetCurrentThreadId() == g_vr.d3d.devTid) VrBlNote((DWORD)_ReturnAddress(), cam);
    return ((VrCamBuild_t)kCamBuild)(cam, edx, a); // stock 0x65DCF6
}

// [0x7225EC] swapped only while it holds `expect` (*cur = the value found)
static bool VrBlSwap(DWORD expect, DWORD val, DWORD* cur) {
    DWORD old;
    *cur = 0;
    if (!VirtualProtect((void*)kCamBuildSlot, 4, PAGE_READWRITE, &old)) return false;
    const LONG prev = InterlockedCompareExchange((volatile LONG*)kCamBuildSlot, (LONG)val, (LONG)expect);
    VirtualProtect((void*)kCamBuildSlot, 4, old, &old);
    *cur = (DWORD)prev;
    return (DWORD)prev == expect;
}

// The slot back (compare); log = the summary lines (after a full run)
static void VrBlStop(const char* why, bool log) {
    if (s_blState == VRBL_IDLE) return;
    DWORD cur = 0;
    if (s_blState == VRBL_RUNNING && !VrBlSwap((DWORD)&VrHook_CamBuild, kCamBuild, &cur))
        VrLog("vr-render: builder log: slot 0x7225EC holds 0x%08X: left as it is", cur);
    const bool ran = s_blState == VRBL_RUNNING;
    s_blState = VRBL_IDLE;
    if (!ran) return;
    if (!log) {
        VrLog("vr-render: builder log stopped after %u frames (%s)", s_blPresents, why);
        return;
    }
    VrLog("vr-render: builder log: %u frames, %u calls (%u distinct, %u not recorded)", s_blPresents, (unsigned)s_blCalls,
          s_blN, (unsigned)s_blDropped);
    for (UINT i = 0; i < s_blN; i++) {
        const VrBlEntry& e = s_bl[i];
        VrLog("vr-render: builder log: ret 0x%08X, %s, %s, %s, %u", e.ret, e.world ? "world" : "other",
              e.render ? "render" : "update", e.inPass ? "in pass" : "outside", (unsigned)e.n);
    }
}

// Present: start a requested run, count its Presents, end it after VRBL_PRESENTS
static void VrBlFrame() {
    if (s_blState == VRBL_REQUESTED) {
        DWORD cur = 0;
        s_blN = 0;
        s_blCalls = s_blDropped = 0;
        s_blPresents = 0;
        if (!s_armed) { s_blState = VRBL_IDLE; return; }
        if (!VrBlSwap(kCamBuild, (DWORD)&VrHook_CamBuild, &cur)) {
            s_blState = VRBL_IDLE;
            VrLog("vr-render: builder log not started: slot 0x7225EC holds 0x%08X (not 0x0065DCF6)", cur);
            return;
        }
        s_blState = VRBL_RUNNING;
        VrLog("vr-render: builder log started (%u frames)", (unsigned)VRBL_PRESENTS);
        return;
    }
    if (s_blState == VRBL_RUNNING && ++s_blPresents >= VRBL_PRESENTS) VrBlStop("done", true);
}

const char* VrRenderBuilderLog() {
    if (!s_armed) return "stereo is not armed";
    if (s_blState != VRBL_IDLE) return "the builder log is running";
    s_blState = VRBL_REQUESTED;
    return NULL;
}

// ============================================================================================
// R9. Present skip, fence, device state
// ============================================================================================
static void VrNotePresent() {
    s_st.presented++;
    SIZE sz = {-1, -1};
    if (!VrClientSize(&sz)) { sz.cx = -1; sz.cy = -1; }
    s_lastClient = sz;
}

// Two event queries: this frame's END is issued, then the previous one is awaited (at most 100 ms), so at most one frame
// stays queued without the Present. false = no event queries (the caller presents).
static bool VrFence(IDirect3DDevice9* dev) {
    if (s_fenceFailed) return false;
    if (!s_fence[0] || !s_fence[1]) {
        VrFenceRelease();
        HRESULT hr = dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_fence[0]);
        if (SUCCEEDED(hr)) hr = dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_fence[1]);
        if (FAILED(hr) || !s_fence[0] || !s_fence[1]) {
            VrFenceRelease();
            s_fenceFailed = true;
            VrCopy(s_mirrorWhyFence, sizeof(s_mirrorWhyFence), "event queries unavailable: desktop Present kept");
            VrLog("vr-render: event queries unavailable (0x%08X): every desktop Present is kept", (unsigned)hr);
            return false;
        }
    }
    const int i = s_fenceIdx, o = i ^ 1;
    s_fence[i]->Issue(D3DISSUE_END);
    s_fenceIssued[i] = true;
    if (s_fenceIssued[o]) {
        const LONGLONG t0 = VrQpc(), limit = s_qpcFreq > 0 ? s_qpcFreq / 10 : 0;
        UINT polls = 0;
        bool timeout = false;
        for (;;) {
            const HRESULT hr = s_fence[o]->GetData(NULL, 0, D3DGETDATA_FLUSH);
            polls++;
            if (hr != S_FALSE) break; // S_OK or an error
            if (!limit || VrQpc() - t0 >= limit) { timeout = true; break; }
            YieldProcessor();
            if ((polls & 63) == 0) Sleep(0);
        }
        s_fenceIssued[o] = false;
        if (polls > 1) s_st.fenceWaits++;
        if (timeout) {
            s_st.fenceTimeouts++;
            const DWORD now = GetTickCount();
            if (!s_fenceLogTick || now - s_fenceLogTick >= 10000) {
                s_fenceLogTick = now | 1;
                VrLog("vr-render: fence timeout: the GPU is more than 100 ms behind");
            }
        }
    }
    s_fenceIdx = o;
    return true;
}

static const char* VrStateName(HRESULT hr) {
    if (hr == S_OK) return "ok";
    if (hr == kHrOccluded) return "occluded";
    if (hr == kHrModeChanged) return "mode changed";
    if (hr == kHrLost) return "DEVICELOST";
    if (hr == kHrHung) return "DEVICEHUNG";
    if (hr == kHrRemoved) return "DEVICEREMOVED";
    if (hr == kHrOutOfVidMem) return "OUTOFVIDEOMEMORY";
    return "?";
}

bool VrRenderSkipPresent(IDirect3DDevice9* dev) {
    const bool fresh = s_bbFresh;
    s_bbFresh = false;
    const bool due = s_presentDue;
    s_presentDue = true;
    if (!s_armed || !fresh || due || !dev || dev != VrD3d9ExDevice()) {
        if (s_armed) {
            VrNotePresent();
            if (fresh && due) VrMirrorScheduled();
        }
        return false;
    }
    if (g_gpOpen) { s_st.menuForced++; VrNotePresent(); return false; }
    SIZE sz;
    if (!VrClientSize(&sz) || sz.cx != s_lastClient.cx || sz.cy != s_lastClient.cy) {
        s_st.sizeForced++;
        VrNotePresent();
        return false;
    }
    const LONGLONG now = VrQpc();
    if (!s_lastStateQpc || s_qpcFreq <= 0 || now - s_lastStateQpc >= s_qpcFreq / 2) {
        s_lastStateQpc = now;
        const HRESULT hr = ((IDirect3DDevice9Ex*)dev)->CheckDeviceState(VrD3d9GameWindow());
        // a mode change on the fullscreen device needs the real Present: its result requests the device recovery (D4)
        s_stateOk = hr == S_OK || hr == kHrOccluded || (hr == kHrModeChanged && g_vr.d3d.windowed);
        if (hr != s_lastStateHr) {
            s_lastStateHr = hr;
            VrLog("vr-render: CheckDeviceState 0x%08X (%s)%s", (unsigned)hr, VrStateName(hr),
                  s_stateOk ? "" : ": desktop Presents kept so the runtime reports it");
        }
    }
    if (!s_stateOk) { s_st.stateForced++; VrNotePresent(); return false; } // the real Present reports it (D4)
    if (!VrFence(dev)) { VrNotePresent(); return false; }
    s_st.skipped++;
    return true;
}

// ============================================================================================
// R11 / R12. Logs, publish, summaries
// ============================================================================================
static int VrChildCount(UINT* n) {
    __try {
        *n = 0;
        const DWORD gw = Rd(kGameWndPtr);
        if (!gw || !Readable((const void*)gw, 0x14)) return 0;
        DWORD node = Rd(gw + 0x10);
        UINT c = 0;
        while (node && c < 64) {
            if (!Readable((const void*)node, 8)) break;
            c++;
            node = Rd(node + 4);
        }
        *n = c;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// At arm and at each map change: XGameWnd's child windows (vt[16] draws them after vt[19]: not in the eye texture)
static void VrChildrenLog() {
    DWORD map = 0;
    VrRd32(kMapHash, &map);
    if (!s_childPending && map == s_childMap) return;
    s_childPending = false;
    s_childMap = map;
    UINT n = 0;
    if (VrChildCount(&n) <= 0) return;
    const bool changed = s_childSeen && n != s_st.childWindows;
    s_st.childWindows = n;
    s_childSeen = true;
    if (n || changed) VrLog("vr-render: XGameWnd child windows %u (drawn after the eye copies: not in the eye texture)", n);
}

// EndFrame colour filter values (desktop only); logged once they settle (no move above 0.001 for 1 s), at most once per s
static void VrFilterLog() {
    float v[3];
    const bool ok = VrRdF(kFilter, &v[0]) && VrRdF(kFilter + 4, &v[1]) && VrRdF(kFilter + 8, &v[2]);
    s_st.filterOk = ok;
    if (!ok) return;
    memcpy(s_st.filter, v, sizeof(v));
    const DWORD now = GetTickCount();
    bool moved = !s_fltSeen;
    for (int i = 0; i < 3; i++)
        if (fabsf(v[i] - s_fltLast[i]) > 0.001f) moved = true;
    if (moved) {
        memcpy(s_fltLast, v, sizeof(v));
        s_fltSeen = true;
        s_fltMoveTick = now;
        s_fltPending = true;
    }
    if (s_fltPending && now - s_fltMoveTick >= 1000 && (!s_fltLogTick || now - s_fltLogTick >= 1000)) {
        VrLog("vr-render: colour filter %.3f %.3f %.3f (desktop only; not in the eye texture)", v[0], v[1], v[2]);
        s_fltPending = false;
        s_fltLogTick = now | 1;
    }
}

// Lines whose values come from render code, written here at most once per second
static void VrDeferredLogs() {
    const DWORD now = GetTickCount();
    if (s_nfPending && (!s_nfLogTick || now - s_nfLogTick >= 1000)) {
        s_nfPending = false;
        s_nfLogTick = now | 1;
        VrLog("vr-render: near %.5g far %.5g (cam+0x4C %.6g x 18)", s_st.nearN, s_st.farF, s_nfRaw);
    }
    if (s_cullPending && (!s_cullLogTick || now - s_cullLogTick >= 1000)) {
        s_cullPending = false;
        s_cullLogTick = now | 1;
        s_cullLoggedDeg = s_st.cullOutDeg;
        VrLog("vr-render: culling fov %.1f -> %.1f deg (aspect %.3f, cam+0x6D %u, margin %.1f)", s_st.cullInDeg,
              s_st.cullOutDeg, s_st.cullAspect, (unsigned)s_st.cullCam6D, s_st.cullMarginDeg);
    }
    if (s_cullClampPending) {
        s_cullClampPending = false;
        s_cullClampLogged = true;
        VrLog("vr-render: culling fov clamped to 160.4 deg: eye edges beyond %.1f deg can lose objects", s_cullCoveredDeg);
    }
    if (s_stLogPending && s_st.selfTest.ok) {
        s_stLogPending = false;
        s_stLoggedThisArm = true;
        s_stLastOk = true;
        VrLog("vr-render: projection self-test OK (max xy err %.2e, z err %.2e; %u runs)", s_st.selfTest.maxErrXY,
              s_st.selfTest.maxErrZ, (unsigned)s_st.selfTest.runs);
    }
    float fov[VRFOV_N];
    VrCfgFov(fov);
    const float ipd = VrCfgIpd(), ws = VrCfgWorldScale();
    if (memcmp(fov, s_projLogged, sizeof(fov)) || ipd != s_projLogged[VRFOV_N] || ws != s_projLogged[VRFOV_N + 1]) {
        memcpy(s_projLogged, fov, sizeof(fov));
        s_projLogged[VRFOV_N] = ipd;
        s_projLogged[VRFOV_N + 1] = ws;
        VrLog("vr-render: test projection fov L%.1f R%.1f U%.1f D%.1f, IPD %.1f mm -> sep %.5f (world scale %.3f; outside "
              "headset frames)",
              fov[0], fov[1], fov[2], fov[3], ipd, VrSepFor(ipd), ws);
    }
}

static void VrWindowReset(LONGLONG now) {
    memset(&s_acc1, 0, sizeof(s_acc1));
    s_winQpc = now;
    s_winStamp = s_presentStamp;
    s_winFresh = s_st.fresh;
    s_winPresents = g_vr.d3d.presents;
}

static void VrPublish(bool immediate) {
    const LONGLONG now = VrQpc();
    const bool due = !s_pubQpc || (s_qpcFreq > 0 && now - s_pubQpc >= s_qpcFreq);
    if (!immediate && !s_pubNow && !due) return;
    if (!s_winQpc) VrWindowReset(now);
    if (s_qpcFreq > 0 && now - s_winQpc >= s_qpcFreq / 2) { // averages over a window of at least 0.5 s
        const double secs = (double)(now - s_winQpc) / (double)s_qpcFreq;
        VrStereoTiming& t = s_st.timing;
        t.frames = s_st.fresh - s_winFresh;
        t.tickHz = (float)((double)(DWORD)(s_presentStamp - s_winStamp) / secs);
        t.presentHz = (float)((double)(DWORD)(g_vr.d3d.presents - s_winPresents) / secs);
        const VrAcc& a = s_acc1;
        t.cpuQueueMs = a.nQueue ? (float)(a.cpu[0] / a.nQueue) : 0.0f;
        t.cpuEye2Ms = a.nCpu ? (float)(a.cpu[1] / a.nCpu) : 0.0f;
        t.cpuSeamMs = a.nCpu ? (float)(a.cpu[2] / a.nCpu) : 0.0f;
        t.cpuEye1Ms = a.nCpu ? (float)(a.cpu[3] / a.nCpu) : 0.0f;
        t.cpuCopyMs = a.nCpu ? (float)(a.cpu[4] / a.nCpu) : 0.0f;
        t.gpuOk = s_gpuReady && a.nGpu > 0;
        t.gpuEye2Ms = a.nGpu ? (float)(a.gpu[0] / a.nGpu) : 0.0f;
        t.gpuSeamMs = a.nGpu ? (float)(a.gpu[1] / a.nGpu) : 0.0f;
        t.gpuEye1Ms = a.nGpu ? (float)(a.gpu[2] / a.nGpu) : 0.0f;
        t.gpuCopyMs = a.nGpu ? (float)(a.gpu[3] / a.nGpu) : 0.0f;
        VrWindowReset(now);
    }
    VrPatchStates();
    VrCopy(s_st.mirrorWhy, sizeof(s_st.mirrorWhy), s_mirrorWhyFence[0] ? s_mirrorWhyFence : s_mirrorWhyEye);
    if (!s_armed) s_st.mirrorWhy[0] = 0;
    s_view.active = s_view.latches != s_viewPubLatches; // head pose writes since the last publish
    s_viewPubLatches = s_view.latches;
    VrLock();
    memcpy(&g_vr.stereo, &s_st, sizeof(s_st));
    g_vr.view = s_view;
    VrUnlock();
    s_pubQpc = now;
    s_pubNow = false;
}

static void VrSummaryReset(LONGLONG now) {
    s_sumQpc = now;
    s_sumStamp = s_presentStamp;
    s_sum = s_st;
    memset(&s_acc10, 0, sizeof(s_acc10));
}

// Every 10 s while armed and [VR] Log >= 1: counter deltas over the 10 s, averages, current near / far / filter
static void VrSummary10() {
    const LONGLONG now = VrQpc();
    if (s_qpcFreq <= 0 || now - s_sumQpc < 10 * s_qpcFreq) return;
    const double secs = (double)(now - s_sumQpc) / (double)s_qpcFreq;
    const VrStereoStatus& s = s_st;
    const VrStereoStatus& b = s_sum;
    const VrAcc& a = s_acc10;
    if (g_vr.cfg.log >= 1) {
        char gpu[96], filt[48], mir[sizeof(s_st.mirrorWhy) + 16];
        if (a.nGpu)
            _snprintf_s(gpu, sizeof(gpu), _TRUNCATE, "GPU eye2 %.2f seam %.2f eye1 %.2f copy %.2f ms", a.gpu[0] / a.nGpu,
                        a.gpu[1] / a.nGpu, a.gpu[2] / a.nGpu, a.gpu[3] / a.nGpu);
        else VrCopy(gpu, sizeof(gpu), "GPU n/a");
        if (s.filterOk) _snprintf_s(filt, sizeof(filt), _TRUNCATE, "%.3f %.3f %.3f", s.filter[0], s.filter[1], s.filter[2]);
        else VrCopy(filt, sizeof(filt), "n/a");
        const char* mw = s_mirrorWhyFence[0] ? s_mirrorWhyFence : s_mirrorWhyEye;
        if (mw[0]) _snprintf_s(mir, sizeof(mir), _TRUNCATE, "%s (%s)", VrMirrorModeName(s.mirrorMode), mw);
        else VrCopy(mir, sizeof(mir), VrMirrorModeName(s.mirrorMode));
        const double nc = a.nCpu ? (double)a.nCpu : 1.0, nq = a.nQueue ? (double)a.nQueue : 1.0;
        VrLog("vr-render: 10 s: %.1f ticks/s, loops %u fresh %u stale %u copyFail %u p1Early %u | culling %u (R7 widened "
              "%u, changed %u) | %s | CPU queue %.2f eye2 "
              "%.2f seam %.2f eye1 %.2f copy %.2f ms | mirror %s presented %u skipped %u (menu %u, size %u, state %u, fence "
              "%u/%u) composeStale %u | glow %u/%u restored, flag at seam %u, missed %u, sampler POINT at seam %u | poly "
              "%u/%u restored, missed %u | refraction %u/%u restored | noise %u "
              "(%s) | fade %u | near %.5g far %.5g | filter %s",
              (double)(DWORD)(s_presentStamp - s_sumStamp) / secs, (unsigned)(s.loops - b.loops),
              (unsigned)(s.fresh - b.fresh), (unsigned)(s.stale - b.stale), (unsigned)(s.copyFails - b.copyFails),
              (unsigned)(s.p1Early - b.p1Early), (unsigned)(s.cullCalls - b.cullCalls),
              (unsigned)(s.passWidened - b.passWidened), (unsigned)(s.passChanged - b.passChanged), gpu, a.cpu[0] / nq,
              a.cpu[1] / nc, a.cpu[2] / nc, a.cpu[3] / nc, a.cpu[4] / nc, mir, (unsigned)(s.presented - b.presented), (unsigned)(s.skipped - b.skipped),
              (unsigned)(s.menuForced - b.menuForced), (unsigned)(s.sizeForced - b.sizeForced),
              (unsigned)(s.stateForced - b.stateForced), (unsigned)(s.fenceWaits - b.fenceWaits),
              (unsigned)(s.fenceTimeouts - b.fenceTimeouts), (unsigned)(s.composeStale - b.composeStale),
              (unsigned)(s.glowFrames - b.glowFrames), (unsigned)(s.glowRestored - b.glowRestored),
              (unsigned)(s.glowFlagAtSeam - b.glowFlagAtSeam), (unsigned)(s.glowMissed - b.glowMissed),
              (unsigned)(s.seamPointFilter - b.seamPointFilter), (unsigned)(s.polyFrames - b.polyFrames),
              (unsigned)(s.polyRestored - b.polyRestored), (unsigned)(s.polyMissed - b.polyMissed),
              (unsigned)(s.refrFrames - b.refrFrames), (unsigned)(s.refrRestored - b.refrRestored),
              (unsigned)(s.noiseFrames - b.noiseFrames),
              VrNoiseName(s.noiseMode), (unsigned)(s.fadeFrames - b.fadeFrames),
              s.nearN, s.farF, filt);
    }
    if (g_vr.cfg.log >= 1 && (s.flareGate.ok || s.projGate.ok || s.fadeGate.ok || s.probeGate.ok))
        VrLog("vr-render: 10 s eyediff: flares %u rects, mismatch %u, missed %u, stale %u, cap %u | proj %u/%u | fadeCleared "
              "%u (noClear %u) | batch %u (max %u) | 2D other %u (types 0x%X) | blur %u (UV %u)",
              (unsigned)(s.flareRects - b.flareRects), (unsigned)(s.flareMismatch - b.flareMismatch),
              (unsigned)(s.flareMissed - b.flareMissed), (unsigned)(s.flareStale - b.flareStale),
              (unsigned)(s.flareCap - b.flareCap), (unsigned)(s.projFrames - b.projFrames),
              (unsigned)(s.projRestored - b.projRestored), (unsigned)(s.fadeCleared - b.fadeCleared),
              (unsigned)(s.noClearFrames - b.noClearFrames), (unsigned)(s.batchAtEye2 - b.batchAtEye2), (unsigned)s.batchMax,
              (unsigned)(s.twoDOther - b.twoDOther), (unsigned)s.twoDTypes, (unsigned)(s.blurFrames - b.blurFrames),
              (unsigned)(s.blurUvNonId - b.blurUvNonId));
    if (g_vr.cfg.log >= 2 && s.p1Early != b.p1Early)
        VrLog("vr-render: R6 phase gate refused %u world-camera builds before this tick's Present in 10 s",
              (unsigned)(s.p1Early - b.p1Early));
    VrSummaryReset(now);
}

// ============================================================================================
// R4. Arm / disarm state machine
// ============================================================================================
// (5) data gates; true = a reason in why
static bool VrDataWhy(char* why, size_t cap) {
    BYTE sp = 0, fl = 0, ti = 0, e2 = 0, e1 = 0;
    if (!VrRd8(kShaderPath, &sp) || !VrRd8(kStereoFlag, &fl) || !VrRd8(kToeIn, &ti) || !VrRd8(kEyeByte2, &e2) ||
        !VrRd8(kEyeByte1, &e1)) {
        VrCopy(why, cap, "render flags unreadable");
        return true;
    }
    if (sp != 1) { VrCopy(why, cap, "fixed-function render path"); return true; }
    if (fl) { VrCopy(why, cap, "the game's stereo flag [0x99B0AC] is set"); return true; }
    if (ti) { VrCopy(why, cap, "the toe-in selector [0x99B0AD] is set"); return true; }
    if (e2 != 1) { _snprintf_s(why, cap, _TRUNCATE, "eye byte [0x90CDD9] is %u (needs 1)", (unsigned)e2); return true; }
    if (e1 != 1) { _snprintf_s(why, cap, _TRUNCATE, "eye byte [0x90CDDA] is %u (needs 1)", (unsigned)e1); return true; }
    return false;
}

static bool VrDeviceWhy(IDirect3DDevice9* dev, char* why, size_t cap) {
    if (g_vr.d3d.deviceDead) { VrCopy(why, cap, "device lost (hung / removed): restart the game"); return true; }
    if (!VrExDeviceActive()) {
        _snprintf_s(why, cap, _TRUNCATE, "no Ex device: %s", g_vr.d3d.exWhy[0] ? g_vr.d3d.exWhy : "not created");
        return true;
    }
    DWORD gdev = 0;
    if (!VrRd32(kDevPtr, &gdev) || gdev != (DWORD)dev) { VrCopy(why, cap, "the game's device is not the Ex device"); return true; }
    return false;
}

// Arm checks (0)..(6) in order; nothing here allocates. true = a reason in why.
static bool VrArmWhy(IDirect3DDevice9* dev, char* why, size_t cap) {
    if (s_st.latched) { VrCopy(why, cap, s_st.why); return true; }
    if (!s_st.gate.ok) { _snprintf_s(why, cap, _TRUNCATE, "gate STEREO refused: %s", s_st.gate.why); return true; }
    if (VrDeviceWhy(dev, why, cap)) return true;
    DWORD app = 0;
    BYTE rec = 0;
    if (!VrRd32(kAppPtr, &app) || !app || !VrRd8(app + 0x94, &rec)) { VrCopy(why, cap, "the game's app object is unreadable"); return true; }
    if (rec) { VrCopy(why, cap, "the game's device recovery is pending"); return true; }
    if (g_vr.size.state == VRSW_PENDING) { VrCopy(why, cap, "a size switch is running"); return true; }
    if (VrDataWhy(why, cap)) return true;
    for (int i = 0; i < VRRP_ALL; i++) {
        if (VrSiteState(i) != VRPS_FOREIGN) continue;
        _snprintf_s(why, cap, _TRUNCATE, "patch site R%d 0x%08X holds other bytes", i + 1, kVrSites[i].addr);
        return true;
    }
    return false;
}

// Checks while armed (every Present); true = a reason in why
static bool VrArmedWhy(IDirect3DDevice9* dev, char* why, size_t cap) {
    if (VrDeviceWhy(dev, why, cap)) return true;
    if (VrDataWhy(why, cap)) return true;
    // fix sites: another writer turns off only that fix; stereo stays armed
    for (int k = 0; k < VRFS_N; k++) {
        const int st = VrSiteState(kVrFixSites[k]);
        s_st.fixPatch[k] = (BYTE)st;
        if (!s_fixArmed[k] || st == VRPS_OURS) continue;
        s_fixArmed[k] = false;
        char w2[96];
        _snprintf_s(w2, sizeof(w2), _TRUNCATE, "patch site %s changed by another writer", kVrFixSites[k].id);
        VrFixGateOff(k, w2);
    }
    for (int i = 0; i < VRRP_ALL; i++) {
        const int st = VrSiteState(i);
        s_st.patch[i] = (BYTE)st;
        if (st == VRPS_OURS) continue;
        _snprintf_s(why, cap, _TRUNCATE, "patch site R%d changed by another writer", i + 1);
        return true;
    }
    return false;
}

static void VrBlock(const char* why) {
    if (VrHolds()) VrReleaseObjects();
    const bool change = s_st.state != VRST_BLOCKED || strcmp(s_st.why, why) != 0;
    s_st.state = VRST_BLOCKED;
    if (!change) return;
    VrCopy(s_st.why, sizeof(s_st.why), why);
    VrLog("vr-render: stereo blocked: %s", why);
    s_pubNow = true;
}

static void VrToOff() {
    ProxyVrFovHook(false);
    if (VrHolds()) VrReleaseObjects();
    s_st.state = VRST_OFF;
    s_st.why[0] = 0;
    s_pubNow = true;
}

// Sites back (fix sites, then R1..R7 in disarm order), sep back, noise bit back, FOV hook off, builder log stopped, render
// objects released, the flare store dropped. stop = latch.
static void VrDisarm(const char* why, bool stop) {
    VrBlStop("stereo disarmed", false);
    UINT restored = 0, notOurs = 0;
    VrPatchesRestore("disarm", &restored, &notOurs);
    VrReleaseObjects();
    s_armed = false;
    s_loop = false;
    s_p1Ok = false;
    s_flN = 0;
    s_flUse = false;
    s_st.disarms++;
    char text[256];
    if (stop) _snprintf_s(text, sizeof(text), _TRUNCATE, "stopped after %s: set Stereo off and on to retry", why);
    else VrCopy(text, sizeof(text), why);
    s_st.latched = stop;
    s_st.state = (stop || VrWant()) ? VRST_BLOCKED : VRST_OFF;
    VrCopy(s_st.why, sizeof(s_st.why), text);
    VrPatchStates();
    VrLog("vr-render: stereo disarmed: %s (%u sites restored, %u not ours: left)", text, restored, notOurs);
    s_pubNow = true;
}

static void VrCountersReset() {
    VrStereoStatus& s = s_st;
    s.loops = s.fresh = s.stale = s.copyFails = 0;
    s.p1Calls = s.p1World = s.p1Early = 0;
    s.cullCalls = 0;
    s.cullClamped = false;
    s.passCalls = s.passWidened = s.passChanged = s.passModeId = 0;
    s.passInDeg = s.passOutDeg = 0.0f;
    s.presented = s.skipped = s.menuForced = s.stateForced = s.sizeForced = 0;
    s.fenceWaits = s.fenceTimeouts = s.composeFails = s.composeStale = 0;
    s.glowFrames = s.glowRestored = s.glowFlagAtSeam = s.glowMissed = s.noiseFrames = s.fadeFrames = 0;
    s.polyFrames = s.polyRestored = s.polyMissed = s.refrFrames = s.refrRestored = 0;
    s.seamPointFilter = 0;
    s.flareMode = 0;
    s.flareCalls = s.flareOff = s.flareElems = s.flareRects = s.flareFrames = s.flareMismatch = s.flareMissed = 0;
    s.flareOddRec = s.flareCap = s.flareStale = 0;
    s.projFrames = s.projRestored = s.fadeCleared = s.noClearFrames = 0;
    s.batchAtEye2 = s.batchMax = s.twoDOther = s.twoDOtherMax = s.twoDTypes = s.blurFrames = s.blurUvNonId = 0;
    memset(&s.timing, 0, sizeof(s.timing));
    memset(&s.selfTest, 0, sizeof(s.selfTest));
    memset(&s.asym, 0, sizeof(s.asym));
}

// (7) eye texture, (8) culling-fov hook (warning only), (9) patch writes; then ARMED. A failed patch write stops stereo
// like a fault (latched): no new attempt until a Present sees Stereo=0, so the eye texture, the hook and the patch writes
// do not repeat.
static void VrArm(IDirect3DDevice9* dev) {
    const char* ew = VrEyeEnsure(dev);
    if (ew) {
        char why[128];
        VrCopy(why, sizeof(why), ew);
        VrBlock(why);
        return;
    }
    const char* fw = ProxyVrFovHook(true);
    s_st.cullHook = fw == NULL;
    VrCopy(s_st.cullWhy, sizeof(s_st.cullWhy), fw ? fw : "");
    if (fw) VrLog("vr-render: culling fov hook not installed (%s): the eye images can lose objects at their edges", fw);
    const int bad = VrSitesArm();
    if (bad >= 0) {
        ProxyVrFovHook(false);
        char text[96];
        _snprintf_s(text, sizeof(text), _TRUNCATE, "stopped after patch write failed at R%d: set Stereo off and on to retry",
                    bad + 1);
        s_st.latched = true;
        VrBlock(text); // releases the eye texture
        return;
    }
    VrFixSitesArm(); // after R1..R7: a refusal there turns off only that fix
    const LONGLONG now = VrQpc();
    s_armed = true;
    s_st.arms++;
    s_st.state = VRST_ARMED;
    s_st.why[0] = 0;
    s_st.latched = false;
    s_st.faulted = false;
    VrCountersReset();
    // per-arm state
    s_asymDone = false;
    s_testValid = false;
    s_stLogPending = s_stLoggedThisArm = s_stLastOk = false;
    s_fadeLogged = s_glowLogged = s_noiseLeftLogged = s_polyLogged = s_cullClampLogged = s_nfBadLogged = false;
    s_noClearLogged = false;
    s_cullClampPending = false;
    s_cullLoggedDeg = -1.0f;
    s_passLoggedDeg = -1.0f;
    s_passLoggedMode = 0;
    s_passLogTick = 0;
    s_passChangedLogged = false;
    s_poseChangedLogged = false;
    s_latch.valid = false;
    s_sepActive = false;
    DWORD sepNow = 0;
    s_st.sepSavedOk = VrRd32(kSep, &sepNow);
    s_st.sepSaved = VrFloat(sepNow);
    s_presentDue = true;
    s_bbFresh = s_p1Ok = s_loop = false;
    s_savePolyOk = s_saveRefrOk = s_saveProjOk = false;
    s_flN = 0;
    s_flUse = false;
    s_flTanStamp = 0;
    s_hmStamp = 0;
    s_stateOk = true;
    s_lastStateQpc = 0;
    s_lastStateHr = S_OK;
    s_mirrorNextQpc = 0;
    s_fenceFailed = false;
    s_gpuFailed = false;
    s_mirrorWhyEye[0] = s_mirrorWhyFence[0] = 0;
    SIZE sz = {-1, -1};
    if (!VrClientSize(&sz)) { sz.cx = -1; sz.cy = -1; }
    s_lastClient = sz;
    s_childPending = true;
    s_childSeen = false;
    s_fltSeen = s_fltPending = false;
    VrWindowReset(now);
    VrSummaryReset(now);
    float fov[VRFOV_N];
    VrCfgFov(fov);
    const float ipd = VrCfgIpd();
    memcpy(s_projLogged, fov, sizeof(fov));
    s_projLogged[VRFOV_N] = ipd;
    s_projLogged[VRFOV_N + 1] = VrCfgWorldScale();
    VrPatchStates();
    char mirror[48], hook[96];
    char mw[sizeof(s_st.mirrorWhy)] = "";
    const UINT mode = VrMirrorModeEff(mw, sizeof(mw));
    if (VrCfgMirrorFps())
        _snprintf_s(mirror, sizeof(mirror), _TRUNCATE, "%s, %u per second", VrMirrorModeName(mode), VrCfgMirrorFps());
    else VrCopy(mirror, sizeof(mirror), VrMirrorModeName(mode));
    if (fw) _snprintf_s(hook, sizeof(hook), _TRUNCATE, "off (%s)", fw);
    else VrCopy(hook, sizeof(hook), "on");
    VrLog("vr-render: stereo armed (R1..R7%s; eye texture %ux%u; test fov L%.1f R%.1f U%.1f D%.1f; IPD %.1f mm -> sep %.5f; "
          "mirror %s%s; culling hook %s%s)",
          s_fixArmed[VRFS_FL1] ? ", FL1" : "", 2 * s_eyeW, s_eyeH, fov[0], fov[1], fov[2], fov[3], ipd, VrSepFor(ipd), mirror,
          mw[0] ? " (MirrorMode=off without the GPigMAN menu: right)" : "", hook,
          VrCoreWantsStereo() ? "; headset stint: fovs and IPD from the headset in XR frames" : "");
    s_pubNow = true;
}

void VrRenderFrame(IDirect3DDevice9* dev) {
    if (!dev || dev != VrD3d9ExDevice()) return;
    VrQpcInit();
    // tick period for the MirrorFps schedule (Present to Present; a stall such as a level load counts as 0.25 s at most)
    const LONGLONG qnow = VrQpc();
    if (s_frameQpc && qnow > s_frameQpc && s_qpcFreq > 0) {
        LONGLONG d = qnow - s_frameQpc;
        if (d > s_qpcFreq / 4) d = s_qpcFreq / 4;
        s_tickQpc = s_tickQpc ? (s_tickQpc * 7 + d) / 8 : d;
    }
    s_frameQpc = qnow;
    VrQFlush(); // lines from the last render first
    DWORD stamp = 0;
    VrRd32(kStamp, &stamp);
    s_presentStamp = stamp; // R6 phase gate: builds before this Present are refused
    s_p1Ok = false;
    s_flN = 0;      // no stored flare quad outlives the Present of its frame (the 2D chunks reset at 0x621D06)
    s_flUse = false;
    if (s_noiseCleared) VrNoiseRestore("Present"); // an eye loop left the bit cleared (fault)
    if (!s_st.gateDone) VrStereoEvalGate();
    const bool want = VrWant(); // the Stereo key or a headset stint
    if (!want && (s_st.latched || s_faulted || s_selfTestFailed)) { // Stereo=0 ends a stop
        s_st.latched = false;
        s_faulted = false;
        s_selfTestFailed = false;
        s_st.faulted = false;
        s_pubNow = true;
    }
    char why[160];
    if (s_armed) {
        const bool stop = s_faulted || s_selfTestFailed;
        why[0] = 0;
        if (s_faulted) _snprintf_s(why, sizeof(why), _TRUNCATE, "exception in %s", s_st.faultWhere);
        else if (s_selfTestFailed) {
            _snprintf_s(why, sizeof(why), _TRUNCATE, "projection self-test FAILED: %s", s_st.selfTest.detail);
            VrLog("vr-render: projection self-test FAILED: %s", s_st.selfTest.detail);
        } else if (!want) VrCopy(why, sizeof(why), "Stereo=0 and VR off");
        else VrArmedWhy(dev, why, sizeof(why));
        if (why[0]) VrDisarm(why, stop);
    }
    if (!s_armed && want) {
        if (VrArmWhy(dev, why, sizeof(why))) VrBlock(why);
        else VrArm(dev);
    }
    if (!want && !s_armed && s_st.state != VRST_OFF) VrToOff();
    if (s_armed) {
        const char* ew = VrEyeEnsure(dev); // recreated after VrRenderPreReset at the new back-buffer size
        if (ew) {
            char w2[128];
            VrCopy(w2, sizeof(w2), ew);
            VrDisarm(w2, false);
        } else {
            VrEyeQueryEnsure(dev); // a failed create is retried here
            if (!s_gpuReady && !s_gpuFailed) VrTimingCreate(dev);
            VrTimingReadBack(); // never waits
            VrFilterLog();
            VrChildrenLog();
            VrDeferredLogs();
            VrSummary10();
        }
    }
    VrBlFrame();
    // an app space change (the runtime moved the app space, a system recentre while STAGE is the app space, or the
    // session switched between LOCAL and STAGE): H1 recentres at the first latch at or after the change
    UINT serial = 0;
    long long changeTime = 0;
    VrLock();
    serial = g_vr.xr.spaceSerial;
    changeTime = g_vr.xr.spaceChangeTime;
    VrUnlock();
    if (serial != s_spaceSerial) {
        if (serial > s_spaceSerial) { // a new session starts at 0 again: only an increase is a change
            s_spacePending = true;
            s_spaceTime = changeTime;
        }
        s_spaceSerial = serial;
    }
    VrQFlush();
    VrPublish(false);
}

// ============================================================================================
// R13. Device events
// ============================================================================================
void VrRenderPreReset() {
    const bool held = VrHolds();
    VR_REL(s_eyeQ);
    s_eyeQStamp = 0;
    s_latch.valid = false;
    VR_REL(s_eyeSurf);
    VR_REL(s_eyeTex);
    VrFenceRelease();
    VrTimingRelease();
    s_st.eyeOk = false;
    s_st.eyeHandle = 0;
    s_eyeValid = false;
    s_bbFresh = false;
    s_p1Ok = false;
    s_createFailTick = 0;
    if (held) VrPublish(true);
}

void VrRenderOnDeviceGone(const char* why) {
    VrQFlush();
    VrBlStop("device gone", false);
    s_latch.valid = false;
    const char* text = g_vr.d3d.deviceDead ? "device lost (hung / removed): restart the game" : (why ? why : "device gone");
    if (s_armed) {
        UINT restored = 0, notOurs = 0;
        VrPatchesRestore("device gone", &restored, &notOurs);
        VrReleaseObjects();
        s_armed = false;
        s_loop = false;
        s_p1Ok = false;
        s_flN = 0;
        s_flUse = false;
        s_st.disarms++;
        s_st.state = VrWant() ? VRST_BLOCKED : VRST_OFF;
        VrCopy(s_st.why, sizeof(s_st.why), text);
        VrPatchStates();
        VrLog("vr-render: stereo disarmed: %s (%u sites restored, %u not ours: left)", why ? why : "device gone", restored,
              notOurs);
        VrQFlush();
    } else {
        if (VrHolds()) VrReleaseObjects();
        if (s_st.state == VRST_BLOCKED && !s_st.latched) VrCopy(s_st.why, sizeof(s_st.why), text);
    }
    s_bbFresh = false;
    s_presentDue = true;
    VrPublish(true);
}

void VrRenderOnDetach() {
    if (s_blState == VRBL_RUNNING) { // the builder slot back where ours (memory write only)
        DWORD cur = 0;
        VrBlSwap((DWORD)&VrHook_CamBuild, kCamBuild, &cur);
        s_blState = VRBL_IDLE;
    }
    if (!s_everPatched && !s_sepActive && !s_noiseCleared) return;
    if (VrSiteState(kVrFixSites[VRFS_FL1]) == VRPS_OURS) VrSiteWriteRaw(kVrFixSites[VRFS_FL1], false);
    for (int k = 0; k < VRRP_ALL; k++) {
        const int i = kDisarmOrder[k];
        if (VrSiteState(i) == VRPS_OURS) VrSiteWriteRaw(i, false);
    }
    VrSepRestore();
    if (s_noiseCleared) {
        WORD cur = 0;
        VrNoiseWriteBack(&cur);
        s_noiseCleared = false;
    }
}

// ============================================================================================
// R14. vr.capture source
// ============================================================================================
static bool VrWhy(char* why, size_t cap, const char* text) {
    VrCopy(why, cap, text);
    return false;
}

bool VrRenderCaptureSource(IDirect3DDevice9* dev, int part, IDirect3DSurface9** surf, RECT* rc, DWORD* stamp, bool* fresh,
                           char* why, size_t cap) {
    if (surf) *surf = NULL;
    if (!surf || !rc || !stamp || !fresh) return VrWhy(why, cap, "bad arguments");
    if (!dev || dev != VrD3d9ExDevice()) return VrWhy(why, cap, "not the Ex device");
    if (part == VRCAP_HUD) { // the HUD panel's target (gpig_vr_hud.cpp): no eye stamp
        *stamp = 0;
        *fresh = true;
        return VrHudCaptureSource(surf, rc, why, cap);
    }
    if (!s_armed) {
        char t[160];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "stereo not armed: %s",
                    s_st.why[0] ? s_st.why : (VrWant() ? "not armed yet" : "Stereo=0 and VR off"));
        return VrWhy(why, cap, t);
    }
    if (!s_eyeSurf) return VrWhy(why, cap, "no eye texture yet");
    if (!s_st.stretchFromTex) return VrWhy(why, cap, "the driver cannot StretchRect from a texture");
    if (!s_eyeValid) return VrWhy(why, cap, "no eyes captured since the stereo arm or the last Reset");
    s_eyeSurf->AddRef();
    *surf = s_eyeSurf;
    const LONG W = (LONG)s_eyeW, H = (LONG)s_eyeH;
    RECT r = {0, 0, 2 * W, H};
    if (part == VRCAP_LEFT) r.right = W;
    else if (part == VRCAP_RIGHT) r.left = W;
    *rc = r;
    *stamp = s_st.validStamp;
    DWORD now = 0;
    VrRd32(kStamp, &now);
    *fresh = now - s_st.validStamp <= 1;
    if (why && cap) why[0] = 0;
    return true;
}
