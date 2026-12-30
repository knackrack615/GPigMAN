// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR, OpenXR side (interface: gpig_vr.h): the probe and the headset session.
// The probe runs once after the first CreateDevice with [VR] Mode=Probe, or from the Settings button "Run probe", on its
// own thread:
//   1. runtime selection ([VR] Runtime: auto / steamvr / active / a manifest path)
//   2. manifest parse, LoadLibraryExW of the runtime and direct negotiation (xrNegotiateLoaderRuntimeInterface: no
//      Khronos loader, no API layers)
//   3. instance facts: extensions, runtime name / version, system, view sizes, D3D11 requirements (an XrInstance, no
//      XrSession)
//   4. a D3D11 device on the D3D9 adapter's LUID, plus one on the XR adapter for the log when the LUIDs differ
//   5. the shared-texture test: per format the Ex device creates and fills a texture (g_vr.share, serviced by
//      gpig_vr_d3d9.cpp in its Present hook), D3D11 opens it and reads texel (0, 0) back
//   6. address-space samples (probe start, runtime + D3D11 loaded, probe end) and the teardown; with
//      [VR] ProbeSecondRuntime=1, Runtime=auto and SteamVR running, a second pass with the registry runtime.
// The session (Enter VR / Exit VR from gpig_vr_core.cpp; frames from the VR limiter of gpig_vr_loop.cpp):
//   - bring-up thread, one per Enter VR: runtime selection, manifest and negotiation as the probe does them, a new
//     XrInstance with XR_KHR_D3D11_enable (plus XR_EXT_view_configuration_views_change with FollowRuntimeResolution=1
//     and XR_KHR_win32_convert_performance_counter_time, each when offered), the HMD system (xrGetSystem retried every
//     2 s while no headset answers, until Exit VR cancels), the PRIMARY_STEREO views (published at once: the eye-size
//     switch starts while the bring-up goes on), the D3D11 requirements (the runtime's adapter must be the D3D9 adapter:
//     a shared handle opens only there), a D3D11 device on it, the XrSession, the reference spaces (LOCAL, plus STAGE when
//     xrEnumerateReferenceSpaces lists it), the blend mode and the swapchain format (B8G8R8A8 sRGB, else B8G8R8A8 linear
//     with a warning; the eye texture is B8G8R8A8)
//   - handover: the first VrXrPoll after the bring-up adopts the session; from then on the device thread (the game's main
//     thread) owns every session object and makes every session call: events and the session state machine,
//     xrWaitFrame / xrBeginFrame / xrLocateViews / xrEndFrame, the swapchain (one 2W x H, else two W x H), the D3D11
//     copy of the shared eye texture with its fence, the projection layer; a frame without new eyes sends the last
//     layer again (an xrEndFrame without layers clears the headset's view)
//   - the app space ([VR] Space): every view located and every layer submitted in one frame uses the space fixed after
//     that frame's xrWaitFrame. auto = LOCAL, or STAGE when the level check finds LOCAL tilted against STAGE (OpenXR
//     requires LOCAL to be gravity-aligned; some runtimes give a LOCAL space rotated 180 degrees about Z, an upside-down
//     image). The check (xrLocateSpace LOCAL in STAGE at the frame's display time) runs at the first frame after each
//     xrBeginSession, after a change event of either space (at or after its changeTime) and after lost events. A switch
//     drops the held layer and counts as an app space change (spaceSerial: gpig_vr_render.cpp recentres); a LOCAL
//     change event while STAGE is the app space (a system recentre) recentres the same way and keeps the held layer
//   - teardown on its own thread; on the device thread only when the game window is destroyed (VrXrShutdown)
// Threads: the probe and bring-up threads never call D3D9 and never read game memory; their runtime and D3D11 calls keep
// those threads' own floating-point state. On the device thread every runtime / D3D11 call runs inside one guard per
// entry point: x87 control word 0x027F and MXCSR 0x1F80 while it runs, the game's values back afterwards, SEH around
// it. The device thread never waits for another thread. A probe and a session never overlap: each refuses to start while
// the other exists. Status: the probe builds s_ps and publishes g_vr.probe; the session builds s_xs and publishes g_vr.xr
// (the thread that owns the session at that moment, see s_owner); one copy under VrLock each time; VrLock is never held
// across a call, a wait or a log line.
// Faults: every probe step that calls into the runtime or D3D11 / DXGI runs under its own SEH frame. A fault inside the
// runtime ends the calls into it for that pass (its instance stays alive); a fault inside D3D11 / DXGI ends every
// D3D11 / DXGI call of the probe (its objects stay alive). The share-slot release loop runs on every exit path. A fault
// inside a session's runtime / D3D11 call leaves every session object alive, ends the session (phase FAILED) and makes
// no further session call in this run: Enter VR is refused until the game restarts.
// The system's OpenXR registry keys are read, never written. Runtime DLLs, d3d11.dll and dxgi.dll stay loaded (no
// FreeLibrary). d3d11.dll, dxgi.dll and advapi32.dll are loaded at run time, so the import table stays USER32 + KERNEL32.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <dxgi.h>
#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include "openxr/openxr.h"
#include "openxr/openxr_platform.h"
#include "openxr/openxr_loader_negotiation.h"
#include "gpig_vr.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <xmmintrin.h>
#include <math.h>

// ============================================================================================
// Constants and run-time imports
// ============================================================================================
enum { kPathCap = 1024 };                 // wide path buffers (characters)
enum { kFileCap = 64 * 1024 };            // size limit of a runtime manifest / openvrpaths.vrpath
enum { kJsDepth = 16 };                   // JSON nesting limit
enum { kSysTries = 10 };                  // xrGetSystem tries while no HMD is connected (FORM_FACTOR_UNAVAILABLE)
static const DWORD kSysRetryMs = 2000;    // pause between those tries
static const DWORD kShareWaitMs = 15000;  // share slot: wait for IDLE, then for READY / FAILED
static const UINT kShareSide = 64;        // share-test texture size
static const DWORD kShareFill = D3DCOLOR_ARGB(0xFF, 0x11, 0x22, 0x33);

// Share-test formats in test order (g_vr.probe.share[i]); short = the label of the "probe done" line.
struct VrShareFmt { DWORD d3d; DXGI_FORMAT dxgi; const char* name; const char* shortName; };
static const VrShareFmt kShareFmts[VRSHF_N] = {
    {D3DFMT_A8R8G8B8, DXGI_FORMAT_B8G8R8A8_UNORM, "A8R8G8B8", "BGRA"},
    {D3DFMT_A8B8G8R8, DXGI_FORMAT_R8G8B8A8_UNORM, "A8B8G8R8", "RGBA"},
    {D3DFMT_A2B10G10R10, DXGI_FORMAT_R10G10B10A2_UNORM, "A2B10G10R10", "RGB10"},
    {D3DFMT_A16B16G16R16F, DXGI_FORMAT_R16G16B16A16_FLOAT, "A16B16G16R16F", "FP16"},
};

typedef HRESULT(WINAPI* VrCreateDXGIFactory1_t)(REFIID, void**);
typedef LONG(WINAPI* VrRegOpenKeyExW_t)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
typedef LONG(WINAPI* VrRegQueryValueExW_t)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG(WINAPI* VrRegCloseKey_t)(HKEY);
typedef BOOL(WINAPI* VrOpenProcessToken_t)(HANDLE, DWORD, PHANDLE);
typedef BOOL(WINAPI* VrGetTokenInformation_t)(HANDLE, TOKEN_INFORMATION_CLASS, LPVOID, DWORD, PDWORD);

// ============================================================================================
// State. s_running / s_why: any thread (VrXrStartProbe). Everything else: the probe thread only (one probe at a time).
// ============================================================================================
static volatile LONG s_running = 0;       // 1 while a probe thread runs (CAS in VrXrStartProbe, cleared last by the thread)
static char s_why[64];                    // what started the run ("startup", "button"); written before CreateThread

static VrProbeStatus s_ps;                // the status, published to g_vr.probe by VrPublish
static VrConfig s_cfg;                    // g_vr.cfg copied at probe start
struct VrD3d9Facts { LUID luid; bool luidOk, exDevice, deviceDead; UINT adapter, xdAdapter; };
static VrD3d9Facts s_d9;                  // g_vr.d3d fields copied at probe start
static const char* s_phase = "";          // probe phase, for the thread's safety net
static int s_shareCur = -1;               // share format in progress: the release loop copies FAILED results there

// One runtime pass: entry points (from xrGetInstanceProcAddr) and the instance.
struct VrXrRt {
    PFN_xrGetInstanceProcAddr gipa;
    PFN_xrEnumerateInstanceExtensionProperties enumExt;
    PFN_xrCreateInstance createInstance;
    PFN_xrEnumerateApiLayerProperties enumLayers;      // optional
    PFN_xrDestroyInstance destroyInstance;
    PFN_xrGetInstanceProperties getInstanceProps;
    PFN_xrGetSystem getSystem;
    PFN_xrGetSystemProperties getSystemProps;
    PFN_xrEnumerateViewConfigurations enumViewConfigs;
    PFN_xrEnumerateViewConfigurationViews enumViews;
    PFN_xrResultToString resultToString;               // optional
    PFN_xrGetD3D11GraphicsRequirementsKHR getD3d11Req; // only with XR_KHR_D3D11_enable enabled
    XrInstance inst;                                   // XR_NULL_HANDLE = none (or destroyed)
    XrSystemId sys;
    bool created;                                      // xrCreateInstance succeeded in this pass
    bool d3d11On;                                      // XR_KHR_D3D11_enable is enabled on the instance
    bool viewsChangeOn;                                // XR_EXT_view_configuration_views_change is enabled (session)
    bool perfOn;                                       // XR_KHR_win32_convert_performance_counter_time is enabled (session)
};
static VrXrRt s_rt[2];
// One runtime pass of the shared steps. idx 0 / 1 = probe passes (s_ps.pass[idx], s_rt[idx]); kSesPass = the session's
// bring-up (s_ses.pass, s_ses.rt).
struct VrXrCtx {
    int idx; VrProbePass* p; VrXrRt* rt; const wchar_t* lib; DWORD loadFlags; const char* negName; bool wantD3D11;
    bool wantViewsChange, wantPerfCounter;     // enable these extensions when the runtime offers them
    const VrD3d9Facts* d9;                     // the D3D9 adapter facts of this run (LUID verdict)
    UINT log;                                  // [VR] Log of this run
    bool (*sysWait)(VrXrCtx* c, int tryNo);    // NULL: xrGetSystem tries kSysTries times; else called after each
                                               // FORM_FACTOR_UNAVAILABLE answer, false = stop trying
};
typedef bool (*VrXrStep)(VrXrCtx* c, const char** step);
static XrExtensionProperties* s_extBuf;   // extension list of the running step (the guard frees it after a fault)

// D3D11: the libraries stay loaded; the factory and the share device live until the teardown.
struct VrD11 {
    IDXGIAdapter1* adapter; ID3D11Device* dev; ID3D11DeviceContext* ctx;
    UINT level; HRESULT hr; LUID luid; char desc[128]; char why[96];
};
static HMODULE s_d3d11Dll, s_dxgiDll;
static PFN_D3D11_CREATE_DEVICE s_pCreateDevice;
static VrCreateDXGIFactory1_t s_pCreateFactory;
static IDXGIFactory1* s_factory;          // the probe's factory
static VrD11 s_sh;                        // the share device (on the D3D9 adapter when its LUID is known)
typedef bool (*VrD11Step)(void* ctx, const char** step);

// ============================================================================================
// Session state. s_owner names the thread that owns s_ses and s_xs (only the owner reads or writes them; every change
// of s_owner is interlocked and is the last access of the thread that gives the session away):
//   NONE -> BRINGUP     VrXrStartSession (device thread)
//   BRINGUP -> READY    bring-up thread, after its last step
//   BRINGUP -> NONE     bring-up thread, after a failure or a cancel (objects released, or left alive after a fault)
//   READY -> DEVICE     VrXrPoll / VrXrRequestExit / VrXrShutdown adopt it (device thread)
//   DEVICE -> TEARDOWN  the device thread hands the session to the teardown thread
//   TEARDOWN -> NONE    teardown thread, after the last release
//   DEVICE -> NONE      device thread: a fault, or VrXrShutdown's release on the device thread
// ============================================================================================
enum { VRXO_NONE = 0, VRXO_BRINGUP, VRXO_READY, VRXO_DEVICE, VRXO_TEARDOWN };
enum { kSesPass = 2 };                    // VrXrCtx.idx of the session's bring-up
enum { kImgMax = 8 };                     // images kept per swapchain (a swapchain with more is refused)
enum { kFmtMax = 256 };                   // swapchain formats read from the runtime
static const DWORD kHmdRetryMs = 2000;    // xrGetSystem pause while no headset answers (session)
static const DWORD kExitTimeoutMs = 3000; // xrRequestExitSession -> EXITING, else a forced teardown
static const double kCopyFenceMs = 20.0;  // longest wait for the last frame's D3D11 copy in VrXrBeginFrame
static const XrDuration kImageWaitNs = 100000000; // one xrWaitSwapchainImage call (100 ms)
static const int kImageWaitTries = 10;    // xrWaitSwapchainImage calls on XR_TIMEOUT_EXPIRED before the teardown
static const int kEventsPerPoll = 64;
static const UINT kFrameErrLog = 8;       // frame-call failures logged per session
static const UINT kFrameErrRow = 30;      // failed frame calls with no clean frame between them that end the session
static const DWORD kDxgiB8G8R8A8Srgb = 91, kDxgiB8G8R8A8 = 87; // DXGI_FORMAT_B8G8R8A8_UNORM_SRGB / _UNORM
// Level check: LOCAL is tilted when the angle between its +Y and STAGE's +Y exceeds this. Both spaces are gravity-aligned
// on a conforming runtime (the angle is float rounding, far below 1 degree); a roll or pitch of 10 degrees is a visibly
// tilted horizon, and the failure this check exists for is 180 degrees.
static const double kLevelTiltDeg = 10.0;
static const int kRefSpaceMax = 16;       // reference space types read from xrEnumerateReferenceSpaces

static volatile LONG s_owner = VRXO_NONE;
static volatile LONG s_cancel = 0;        // Exit VR or game exit during the bring-up (the bring-up thread reads it)
static char s_cancelWhy[160];             // written by the device thread before s_cancel is set
static volatile LONG s_sesFaulted = 0;    // an exception inside a session's runtime / D3D11 call: no session in this run
static const char* s_devCall = "";        // device thread: the call in flight inside VrDevRun (for the fault line)
static LARGE_INTEGER s_qpf;               // QueryPerformanceFrequency (device thread)

struct VrSesFns {                         // session entry points (xrGetInstanceProcAddr)
    PFN_xrEnumerateEnvironmentBlendModes enumBlend;
    PFN_xrCreateSession createSession;
    PFN_xrDestroySession destroySession;
    PFN_xrBeginSession beginSession;
    PFN_xrEndSession endSession;
    PFN_xrRequestExitSession requestExit;
    PFN_xrPollEvent pollEvent;
    PFN_xrCreateReferenceSpace createSpace;
    PFN_xrDestroySpace destroySpace;
    PFN_xrEnumerateSwapchainFormats enumFormats;
    PFN_xrCreateSwapchain createSwapchain;
    PFN_xrDestroySwapchain destroySwapchain;
    PFN_xrEnumerateSwapchainImages enumImages;
    PFN_xrAcquireSwapchainImage acquireImage;
    PFN_xrWaitSwapchainImage waitImage;
    PFN_xrReleaseSwapchainImage releaseImage;
    PFN_xrWaitFrame waitFrame;
    PFN_xrBeginFrame beginFrame;
    PFN_xrEndFrame endFrame;
    PFN_xrLocateViews locateViews;
    PFN_xrConvertTimeToWin32PerformanceCounterKHR timeToQpc; // only with XR_KHR_win32_convert_performance_counter_time
    PFN_xrEnumerateReferenceSpaces enumSpaces;                // optional: NULL = LOCAL only (no STAGE, no level check)
    PFN_xrLocateSpace locateSpace;                            // optional: NULL = no level check
};
// Timing sums of one window: predicted display period (ns), xrWaitFrame (ms), copy fence (ms), VrXrSubmit (ms),
// predicted display time - QPC after xrWaitFrame (ms).
enum { VRSUM_PERIOD = 0, VRSUM_WAIT, VRSUM_FENCE, VRSUM_SUBMIT, VRSUM_PREDICT, VRSUM_N };
struct VrSesSums { double v[VRSUM_N]; UINT n[VRSUM_N]; };
struct VrSes {
    VrXrRt rt;                            // instance-level entry points, the instance and the system
    VrSesFns fn;
    VrProbePass pass;                     // runtime facts and the error text of the bring-up steps
    VrConfig cfg;                         // g_vr.cfg at Enter VR
    VrD3d9Facts d9;                       // g_vr.d3d at Enter VR
    char why[96];                         // what started the session
    IDXGIFactory1* factory;
    VrD11 d11;                            // the D3D11 device on the D3D9 adapter
    bool d11Faulted; char d11Why[160];
    ID3D11Query* copyQ; bool copyIssued;  // event query after the swapchain copy: the copy fence
    XrSession session;
    XrSpace local, stage;                 // the reference spaces (stage: XR_NULL_HANDLE when not listed or not created)
    XrSpace app;                          // the app space: local or stage (s_xs.space)
    XrSpace frameSpace;                   // the app space fixed for the frame in progress (VrWaitBody .. VrSubmitBody)
    XrSpace view;                         // VIEW space (HudLock=head; XR_NULL_HANDLE when refused)
    bool checkDue; XrTime checkAfter;     // a level check runs at the first frame whose display time is >= checkAfter
    bool checkWaitLogged;                 // a due check that could not locate LOCAL in STAGE is logged once
    XrEnvironmentBlendMode blend; long long format;
    int layout; UINT eyeW, eyeH;          // the swapchain(s) belong to this eye size (0 = none)
    XrSwapchain sc[2]; UINT nImg[2]; ID3D11Texture2D* img[2][kImgMax];
    ID3D11Texture2D* shared; DWORD sharedHandle; UINT sharedGen;  // the eye texture as opened in D3D11
    DWORD badHandle; UINT badGen; bool badSeen;                   // the last (handle, gen) that did not open
    XrCompositionLayerProjectionView last[2]; bool lastValid;     // the last layer sent with new eyes (hold rule)
    XrSpace lastSpace;                                            // the space that layer belongs to (its views are located in it)
    XrTime lastTime;                      // display time of that layer
    // an app space change event the held layer has not crossed yet: at a display time >= spcTime its views move into the
    // new space (poseInPreviousSpace, when the runtime knows it), so the held image keeps its place in the room
    bool spcPending, spcPoseValid; XrTime spcTime; XrPosef spcPose;
    bool waited, begun, shouldRender; XrTime displayTime; UINT frame; // frame in progress
    bool loss; char lossWhy[160];         // a call answered *_LOST / SESSION_LOSS_PENDING: teardown at the next poll
    bool failNext; char failWhy[160];     // failed frame calls without a clean frame, or an open frame that cannot be
                                          // closed: teardown at the next poll (before any further xrWaitFrame)
    bool exitPending; DWORD exitTick; char exitWhy[160]; // xrRequestExitSession made at exitTick
    bool tdFail; DWORD tdStart;           // teardown: ends in FAILED; its start
    bool frameErr;                        // a frame-loop call failed since the last successful xrWaitFrame
    UINT frameErrLogged, errRow, beginFails, locateErrLogged; DWORD beginRetryTick, eventsLostLogTick;
    bool dirty; DWORD pubTick, logTick;   // publish state changes at the next poll; window ends
    VrSesSums w1, w10;                    // about 1 s (status averages) and 10 s (log line)
    DWORD b10New, b10Held, b10None, b10CopyFails, b10ImgTimeouts; // counters at the start of the 10 s window
    // HUD panel: its swapchain (the HUD target's size), the target as opened in D3D11, the last released image, the
    // world-lock anchor (frame space) and the end-frame failure row with the quad
    struct {
        XrSwapchain sc; UINT n, w, h; ID3D11Texture2D* img[kImgMax];
        bool failed;                      // refused / stuck: no quad until the target size changes
        UINT failW, failH;
        ID3D11Texture2D* shared; DWORD sharedHandle; UINT sharedGen;
        DWORD badHandle; UINT badGen; bool badSeen;
        bool released;                    // the swapchain holds a released image with a HUD picture
        bool placed; XrSpace anchorSpace; float anchorP[3]; float anchorYaw;
        DWORD lastShowTick; UINT recentreSeen; int lockSeen; UINT spaceSerialSeen;
        bool sentLast;                    // the last frame sent the quad
        UINT endFailRow;
    } hud;
};
static VrSes s_ses;                       // owner: see s_owner
static VrXrStatus s_xs;                   // owner: see s_owner; published to g_vr.xr

// ============================================================================================
// Small helpers
// ============================================================================================
static void VrStr(char* d, size_t cap, const char* s) {
    if (d && cap) _snprintf_s(d, cap, _TRUNCATE, "%s", s ? s : "");
}

// Copies at most scap characters of s (which need not be terminated) into d.
static void VrStrN(char* d, size_t dcap, const char* s, size_t scap) {
    size_t i = 0;
    for (; i + 1 < dcap && i < scap && s[i]; i++) d[i] = s[i];
    if (dcap) d[i] = 0;
}

static const char* YesNo(bool b) { return b ? "yes" : "no"; }
static bool LuidEq(const LUID& a, const LUID& b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

// UTF-8 copy of a wide string, cut at a character boundary when it does not fit. false = cut.
static bool VrW2U(const wchar_t* w, char* out, int cap) {
    if (cap <= 0) return false;
    out[0] = 0;
    if (!w || !w[0]) return true;
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL) > 0) return true;
    int lo = 0, hi = (int)wcslen(w); // a prefix of lo units fits, hi units do not
    while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (WideCharToMultiByte(CP_UTF8, 0, w, mid, NULL, 0, NULL, NULL) <= cap - 1) lo = mid;
        else hi = mid;
    }
    if (lo > 0 && w[lo - 1] >= 0xD800 && w[lo - 1] <= 0xDBFF) lo--; // never split a surrogate pair
    const int n = lo > 0 ? WideCharToMultiByte(CP_UTF8, 0, w, lo, out, cap - 1, NULL, NULL) : 0;
    out[n > 0 ? n : 0] = 0;
    return false;
}

// Wide copy of a UTF-8 string. false = it does not fit (out is then empty).
static bool VrU2W(const char* u, wchar_t* out, int cap) {
    out[0] = 0;
    if (!u || !u[0]) return true;
    if (MultiByteToWideChar(CP_UTF8, 0, u, -1, out, cap) > 0) return true;
    out[0] = 0;
    return false;
}

// out = a followed by b; false when it does not fit (out may be a).
static bool VrWCat(wchar_t* out, size_t cap, const wchar_t* a, const wchar_t* b) {
    const size_t na = wcslen(a), nb = wcslen(b);
    if (na + nb + 1 > cap) return false;
    memmove(out, a, na * sizeof(wchar_t));
    memcpy(out + na, b, (nb + 1) * sizeof(wchar_t));
    return true;
}

static bool VrWCopy(wchar_t* out, size_t cap, const wchar_t* s) { return VrWCat(out, cap, L"", s); }

// Absolute, normalised form of a path (GetFullPathNameW: a relative path resolves against the current directory).
static bool VrFullPath(const wchar_t* in, wchar_t* out, DWORD cap) {
    wchar_t tmp[kPathCap];
    const DWORD n = GetFullPathNameW(in, kPathCap, tmp, NULL);
    if (n == 0 || n >= (DWORD)kPathCap || n >= cap) return false;
    memcpy(out, tmp, (n + 1) * sizeof(wchar_t));
    return true;
}

static void VrPublish() {
    VrLock();
    g_vr.probe = s_ps;
    VrUnlock();
}

// The record of a pass index: probe passes 0 / 1, or the session's bring-up (kSesPass).
static VrProbePass* VrPassOf(int idx) { return idx == kSesPass ? &s_ses.pass : &s_ps.pass[idx]; }

// "pass <n>" / "session": the label of a pass in log lines.
static const char* VrPassLabel(int idx, char* buf, size_t cap) {
    if (idx == kSesPass) VrStr(buf, cap, "session");
    else _snprintf_s(buf, cap, _TRUNCATE, "pass %d", idx);
    return buf;
}

// Sets the pass error (printf-style; foreign strings only as %s arguments), logs it and returns false.
static bool VrFail(int idx, const char* fmt, ...) {
    VrProbePass* p = VrPassOf(idx);
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(p->error, sizeof(p->error), _TRUNCATE, fmt, ap);
    va_end(ap);
    char lb[16];
    VrLog("vr-xr: %s: %s", VrPassLabel(idx, lb, sizeof(lb)), p->error);
    return false;
}

static void VrD11Why(VrD11* o, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(o->why, sizeof(o->why), _TRUNCATE, fmt, ap);
    va_end(ap);
}

// ============================================================================================
// JSON: a read-only scanner for runtime manifests and openvrpaths.vrpath. No allocation, nesting limit kJsDepth, never
// reads past the terminating NUL. VrJsonGet(json, "a.b[0]", ...) copies the value: a string (escapes decoded to UTF-8) or
// the text of a number / true / false / null. An object or array value, a missing path, malformed text or a value longer
// than the buffer answer false.
// ============================================================================================
struct JsOut { char* s; size_t cap, n; bool cut; }; // s == NULL: scan only

static void JsPut(JsOut* o, unsigned b) {
    if (!o || !o->s) return;
    if (o->n + 1 < o->cap) o->s[o->n++] = (char)b;
    else o->cut = true;
}

static void JsPutCp(JsOut* o, unsigned cp) {
    if (cp < 0x80) JsPut(o, cp);
    else if (cp < 0x800) { JsPut(o, 0xC0 | (cp >> 6)); JsPut(o, 0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { JsPut(o, 0xE0 | (cp >> 12)); JsPut(o, 0x80 | ((cp >> 6) & 0x3F)); JsPut(o, 0x80 | (cp & 0x3F)); }
    else {
        JsPut(o, 0xF0 | (cp >> 18));
        JsPut(o, 0x80 | ((cp >> 12) & 0x3F));
        JsPut(o, 0x80 | ((cp >> 6) & 0x3F));
        JsPut(o, 0x80 | (cp & 0x3F));
    }
}

static void JsEnd(JsOut* o) {
    if (o && o->s && o->cap) o->s[o->n] = 0;
}

static const char* JsWs(const char* p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int JsHex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Four hex digits at p (stops at the first other character, the NUL included). -1 = malformed.
static long JsHex4(const char* p) {
    long v = 0;
    for (int i = 0; i < 4; i++) {
        const int d = JsHex(p[i]);
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

// String at p (the opening quote) -> o. Returns the position after the closing quote, NULL when malformed.
static const char* JsString(const char* p, JsOut* o) {
    if (*p != '"') return NULL;
    p++;
    for (;;) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"') { p++; break; }
        if (c < 0x20) return NULL; // the NUL and raw control characters
        if (c != '\\') { JsPut(o, c); p++; continue; }
        const char e = p[1];
        if (!e) return NULL;
        p += 2;
        switch (e) {
        case '"': case '\\': case '/': JsPut(o, (unsigned char)e); break;
        case 'b': JsPut(o, '\b'); break;
        case 'f': JsPut(o, '\f'); break;
        case 'n': JsPut(o, '\n'); break;
        case 'r': JsPut(o, '\r'); break;
        case 't': JsPut(o, '\t'); break;
        case 'u': {
            long cp = JsHex4(p);
            if (cp < 0) return NULL;
            p += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                const long lo = (p[0] == '\\' && p[1] == 'u') ? JsHex4(p + 2) : -1;
                if (lo >= 0xDC00 && lo <= 0xDFFF) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                else cp = 0xFFFD; // unpaired high surrogate
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD; // unpaired low surrogate
            JsPutCp(o, (unsigned)cp);
            break;
        }
        default: return NULL;
        }
    }
    JsEnd(o);
    return p;
}

// Number or literal at p -> its text in o. Returns the position after it, NULL when it is neither.
static const char* JsScalar(const char* p, JsOut* o) {
    static const char* const kLit[3] = {"true", "false", "null"};
    for (int i = 0; i < 3; i++) {
        const size_t n = strlen(kLit[i]);
        if (strncmp(p, kLit[i], n) == 0) {
            for (size_t k = 0; k < n; k++) JsPut(o, (unsigned char)p[k]);
            JsEnd(o);
            return p + n;
        }
    }
    const char* q = p;
    if (*q == '-') q++;
    if (*q < '0' || *q > '9') return NULL;
    while ((*q >= '0' && *q <= '9') || *q == '.' || *q == 'e' || *q == 'E' || *q == '+' || *q == '-') q++;
    for (const char* k = p; k < q; k++) JsPut(o, (unsigned char)*k);
    JsEnd(o);
    return q;
}

// Skips one value at p. Returns the position after it, NULL when malformed or nested deeper than kJsDepth.
static const char* JsSkip(const char* p, int depth) {
    if (depth > kJsDepth) return NULL;
    p = JsWs(p);
    if (*p == '"') return JsString(p, NULL);
    if (*p != '{' && *p != '[') return JsScalar(p, NULL);
    const bool obj = *p == '{';
    const char close = obj ? '}' : ']';
    p = JsWs(p + 1);
    if (*p == close) return p + 1;
    for (;;) {
        if (obj) {
            p = JsString(p, NULL);
            if (!p) return NULL;
            p = JsWs(p);
            if (*p != ':') return NULL;
            p++;
        }
        p = JsSkip(p, depth + 1);
        if (!p) return NULL;
        p = JsWs(p);
        if (*p == ',') { p = JsWs(p + 1); continue; }
        if (*p == close) return p + 1;
        return NULL;
    }
}

// Array at p ('['): moves to element idx. NULL when malformed or the array is shorter.
static const char* JsIndex(const char* p, unsigned idx, int depth) {
    if (*p != '[') return NULL;
    p = JsWs(p + 1);
    if (*p == ']') return NULL;
    for (unsigned i = 0; i < idx; i++) {
        p = JsSkip(p, depth + 1);
        if (!p) return NULL;
        p = JsWs(p);
        if (*p != ',') return NULL;
        p = JsWs(p + 1);
    }
    return p;
}

// Object at p ('{'): moves to the value of member key (the first one of that name). NULL when missing or malformed.
static const char* JsMember(const char* p, const char* key, int depth) {
    if (*p != '{') return NULL;
    p = JsWs(p + 1);
    for (;;) {
        char name[64];
        JsOut o = {name, sizeof(name), 0, false};
        p = JsString(p, &o); // also the end of the object ('}'): the member is missing
        if (!p) return NULL;
        p = JsWs(p);
        if (*p != ':') return NULL;
        p = JsWs(p + 1);
        if (!o.cut && strcmp(name, key) == 0) return p;
        p = JsSkip(p, depth + 1);
        if (!p) return NULL;
        p = JsWs(p);
        if (*p != ',') return NULL;
        p = JsWs(p + 1);
    }
}

static bool VrJsonGet(const char* json, const char* path, char* out, size_t cap) {
    if (!json || !path || !out || !cap) return false;
    out[0] = 0;
    const char* p = JsWs(json);
    const char* q = path;
    for (int depth = 0; *q; depth++) {
        if (depth >= kJsDepth) return false;
        if (*q == '[') {
            const char* d = ++q;
            unsigned idx = 0;
            while (*q >= '0' && *q <= '9' && idx < 100000) idx = idx * 10 + (unsigned)(*q++ - '0');
            if (q == d || *q != ']') return false;
            q++;
            p = JsIndex(p, idx, depth);
        } else {
            char key[64];
            size_t k = 0;
            while (*q && *q != '.' && *q != '[') {
                if (k + 1 >= sizeof(key)) return false;
                key[k++] = *q++;
            }
            key[k] = 0;
            if (!k) return false;
            p = JsMember(p, key, depth);
        }
        if (!p) return false;
        if (*q == '.') q++;
        p = JsWs(p);
    }
    JsOut o = {out, cap, 0, false};
    if (*p == '{' || *p == '[') return false;
    p = (*p == '"') ? JsString(p, &o) : JsScalar(p, &o);
    if (!p || o.cut) { out[0] = 0; return false; }
    return true;
}

// ============================================================================================
// Small file: <= kFileCap bytes, UTF-8 BOM skipped, NUL-terminated. Returns the length, -1 on error (logged).
// ============================================================================================
static int VrReadSmallFile(const wchar_t* path, char* buf, int cap) {
    char pu[kPathCap];
    VrW2U(path, pu, sizeof(pu));
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        VrLog("vr-xr: cannot open %s (error %u)", pu, (unsigned)GetLastError());
        return -1;
    }
    LARGE_INTEGER sz;
    sz.QuadPart = 0;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > kFileCap || sz.QuadPart >= cap) {
        VrLog("vr-xr: %s: size unknown or above %u bytes", pu, (unsigned)kFileCap);
        CloseHandle(f);
        return -1;
    }
    const DWORD want = (DWORD)sz.QuadPart;
    DWORD got = 0, err = 0;
    while (got < want) {
        DWORD r = 0;
        if (!ReadFile(f, buf + got, want - got, &r, NULL)) { err = GetLastError(); break; }
        if (!r) break;
        got += r;
    }
    CloseHandle(f);
    if (got < want) {
        VrLog("vr-xr: cannot read %s (error %u)", pu, (unsigned)err);
        return -1;
    }
    buf[got] = 0;
    if (got >= 3 && (BYTE)buf[0] == 0xEF && (BYTE)buf[1] == 0xBB && (BYTE)buf[2] == 0xBF) {
        memmove(buf, buf + 3, got - 3 + 1);
        got -= 3;
    }
    return (int)got;
}

// Reads a small JSON file and copies one value (VrJsonGet). *readOk = the file is readable.
static bool VrJsonFileGet(const wchar_t* path, const char* jpath, char* out, size_t cap, bool* readOk) {
    *readOk = false;
    out[0] = 0;
    char* buf = (char*)HeapAlloc(GetProcessHeap(), 0, kFileCap + 1);
    if (!buf) return false;
    const int n = VrReadSmallFile(path, buf, kFileCap + 1);
    bool ok = false;
    if (n >= 0) {
        *readOk = true;
        ok = VrJsonGet(buf, jpath, out, cap);
    }
    HeapFree(GetProcessHeap(), 0, buf);
    return ok;
}

// ============================================================================================
// B3 runtime selection
// ============================================================================================
// pid of a running vrserver.exe (SteamVR), 0 = none (*err = the snapshot error; 0 = the process list is complete).
static DWORD VrFindVrServer(DWORD* err) {
    *err = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) { *err = GetLastError(); return 0; }
    PROCESSENTRY32W pe;
    memset(&pe, 0, sizeof(pe));
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    for (BOOL ok = Process32FirstW(s, &pe); ok; ok = Process32NextW(s, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"vrserver.exe") == 0) { pid = pe.th32ProcessID; break; }
    }
    CloseHandle(s);
    return pid;
}

static HMODULE VrAdvapi() {
    HMODULE m = GetModuleHandleW(L"advapi32.dll");
    if (!m) m = LoadLibraryW(L"advapi32.dll");
    return m;
}

// 1 = the process token is elevated, 0 = it is not, -1 = unknown.
static int VrElevated() {
    HMODULE adv = VrAdvapi();
    if (!adv) return -1;
    VrOpenProcessToken_t pOpen = (VrOpenProcessToken_t)GetProcAddress(adv, "OpenProcessToken");
    VrGetTokenInformation_t pInfo = (VrGetTokenInformation_t)GetProcAddress(adv, "GetTokenInformation");
    if (!pOpen || !pInfo) return -1;
    HANDLE tok = NULL;
    if (!pOpen(GetCurrentProcess(), TOKEN_QUERY, &tok)) return -1;
    TOKEN_ELEVATION te;
    te.TokenIsElevated = 0;
    DWORD len = 0;
    const BOOL ok = pInfo(tok, TokenElevation, &te, sizeof(te), &len);
    CloseHandle(tok);
    return ok ? (te.TokenIsElevated ? 1 : 0) : -1;
}

// HKLM\SOFTWARE\Khronos\OpenXR\1 ActiveRuntime (read-only). extra = 0: this process's view (the 32-bit one for this x86
// process, through the registry redirector); KEY_WOW64_64KEY: the 64-bit view. REG_EXPAND_SZ is expanded.
static bool VrRegActiveRuntime(REGSAM extra, wchar_t* out, DWORD cap, char* err, size_t errCap) {
    out[0] = 0;
    HMODULE adv = VrAdvapi();
    VrRegOpenKeyExW_t pOpen = adv ? (VrRegOpenKeyExW_t)GetProcAddress(adv, "RegOpenKeyExW") : NULL;
    VrRegQueryValueExW_t pQuery = adv ? (VrRegQueryValueExW_t)GetProcAddress(adv, "RegQueryValueExW") : NULL;
    VrRegCloseKey_t pClose = adv ? (VrRegCloseKey_t)GetProcAddress(adv, "RegCloseKey") : NULL;
    if (!pOpen || !pQuery || !pClose) { VrStr(err, errCap, "advapi32 not available"); return false; }
    HKEY k = NULL;
    LONG r = pOpen(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Khronos\\OpenXR\\1", 0, KEY_QUERY_VALUE | extra, &k);
    if (r != ERROR_SUCCESS) { _snprintf_s(err, errCap, _TRUNCATE, "key not opened (%ld)", (long)r); return false; }
    wchar_t raw[kPathCap];
    DWORD type = 0, size = 0;
    r = pQuery(k, L"ActiveRuntime", NULL, &type, NULL, &size);
    const DWORD maxBytes = (DWORD)(kPathCap - 1) * sizeof(wchar_t);
    if (r == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size <= maxBytes) {
        DWORD got = size;
        r = pQuery(k, L"ActiveRuntime", NULL, &type, (LPBYTE)raw, &got);
        if (r == ERROR_SUCCESS && got > maxBytes) r = ERROR_MORE_DATA;
        if (r == ERROR_SUCCESS) raw[got / sizeof(wchar_t)] = 0; // REG_SZ data need not carry its NUL
    }
    pClose(k);
    if (r != ERROR_SUCCESS) { _snprintf_s(err, errCap, _TRUNCATE, "ActiveRuntime not read (%ld)", (long)r); return false; }
    if (type != REG_SZ && type != REG_EXPAND_SZ) { _snprintf_s(err, errCap, _TRUNCATE, "ActiveRuntime type %u", (unsigned)type); return false; }
    if (size > maxBytes) { VrStr(err, errCap, "ActiveRuntime too long"); return false; }
    if (type == REG_EXPAND_SZ) {
        const DWORD n = ExpandEnvironmentStringsW(raw, out, cap);
        if (n == 0 || n > cap) { out[0] = 0; VrStr(err, errCap, "ActiveRuntime does not expand"); return false; }
    } else if (!VrWCopy(out, cap, raw)) {
        VrStr(err, errCap, "ActiveRuntime too long");
        return false;
    }
    if (!out[0]) { VrStr(err, errCap, "ActiveRuntime is empty"); return false; }
    return true;
}

// steamvr: %LOCALAPPDATA%\openvr\openvrpaths.vrpath runtime[0] + \steamxr_win32.json.
static bool VrSteamVrManifest(int idx, wchar_t* out) {
    wchar_t lad[kPathCap], vrpath[kPathCap], rtW[kPathCap];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", lad, kPathCap);
    if (n == 0) return VrFail(idx, "LOCALAPPDATA is not set");
    if (n >= (DWORD)kPathCap) return VrFail(idx, "LOCALAPPDATA is too long");
    if (!VrWCat(vrpath, kPathCap, lad, L"\\openvr\\openvrpaths.vrpath")) return VrFail(idx, "openvrpaths.vrpath path too long");
    char rt[2048];
    bool readOk = false;
    const bool got = VrJsonFileGet(vrpath, "runtime[0]", rt, sizeof(rt), &readOk);
    if (!readOk) return VrFail(idx, "openvrpaths.vrpath not readable (%%LOCALAPPDATA%%\\openvr)");
    if (!got || !rt[0]) return VrFail(idx, "openvrpaths.vrpath has no runtime[0]");
    VrLog("vr-xr: openvrpaths.vrpath runtime[0] = %s", rt);
    if (!VrU2W(rt, rtW, kPathCap)) return VrFail(idx, "openvrpaths.vrpath runtime[0] too long");
    size_t len = wcslen(rtW);
    while (len > 0 && (rtW[len - 1] == L'\\' || rtW[len - 1] == L'/')) rtW[--len] = 0;
    if (!VrWCat(out, kPathCap, rtW, L"\\steamxr_win32.json")) return VrFail(idx, "SteamVR manifest path too long");
    return true;
}

// active: XR_RUNTIME_JSON (not in an elevated process), else the registry's ActiveRuntime. *src = which one.
static bool VrActiveManifest(int idx, wchar_t* out, const char** src) {
    wchar_t env[kPathCap];
    char u[kPathCap];
    *src = "XR_RUNTIME_JSON";
    const DWORD n = GetEnvironmentVariableW(L"XR_RUNTIME_JSON", env, kPathCap);
    if (n >= (DWORD)kPathCap) return VrFail(idx, "XR_RUNTIME_JSON is too long");
    if (n > 0) {
        const int el = VrElevated();
        VrW2U(env, u, sizeof(u));
        if (el == 0) {
            VrLog("vr-xr: XR_RUNTIME_JSON = %s", u);
            return VrWCopy(out, kPathCap, env) || VrFail(idx, "XR_RUNTIME_JSON is too long");
        }
        VrLog("vr-xr: XR_RUNTIME_JSON = %s ignored (%s)", u, el > 0 ? "elevated process" : "elevation unknown");
    }
    *src = "registry ActiveRuntime";
    wchar_t v64[kPathCap];
    char e32[96] = "", e64[96] = "", u64[kPathCap];
    const bool ok32 = VrRegActiveRuntime(0, out, kPathCap, e32, sizeof(e32));
    const bool ok64 = VrRegActiveRuntime(KEY_WOW64_64KEY, v64, kPathCap, e64, sizeof(e64));
    VrW2U(out, u, sizeof(u));
    VrW2U(v64, u64, sizeof(u64));
    VrLog("vr-xr: registry ActiveRuntime 32-bit view = %s; 64-bit view = %s", ok32 ? u : e32, ok64 ? u64 : e64);
    if (!ok32) return VrFail(idx, "registry ActiveRuntime (32-bit view): %s", e32);
    return true;
}

// Picks the manifest of one pass: manifestW = its absolute path (kPathCap), p->manifest = the display copy.
static bool VrSelectRuntime(UINT sel, const wchar_t* iniPath, int idx, wchar_t* manifestW) {
    VrProbePass* p = VrPassOf(idx);
    p->used = true;
    manifestW[0] = 0;
    char why[96] = "";
    if (sel == VRR_AUTO) {
        DWORD err = 0;
        const DWORD pid = VrFindVrServer(&err);
        if (pid) {
            VrLog("vr-xr: SteamVR running (vrserver.exe pid %u)", (unsigned)pid);
            _snprintf_s(why, sizeof(why), _TRUNCATE, "vrserver.exe running (pid %u)", (unsigned)pid);
            sel = VRR_STEAMVR;
        } else {
            if (err) VrLog("vr-xr: SteamVR not detected (process snapshot failed, error %u)", (unsigned)err);
            else VrLog("vr-xr: SteamVR not running");
            VrStr(why, sizeof(why), "SteamVR not running: ");
            sel = VRR_ACTIVE;
        }
    }
    p->sel = (int)sel;
    wchar_t raw[kPathCap];
    raw[0] = 0;
    bool ok = false;
    const char* src = "";
    switch (sel) {
    case VRR_STEAMVR:
        ok = VrSteamVrManifest(idx, raw);
        if (!why[0]) VrStr(why, sizeof(why), "[VR] Runtime=steamvr");
        break;
    case VRR_ACTIVE:
        ok = VrActiveManifest(idx, raw, &src);
        strncat_s(why, sizeof(why), src, _TRUNCATE);
        break;
    case VRR_PATH:
        VrStr(why, sizeof(why), "[VR] Runtime path");
        ok = (iniPath && iniPath[0]) ? (VrWCopy(raw, kPathCap, iniPath) || VrFail(idx, "[VR] Runtime path too long"))
                                     : VrFail(idx, "no runtime path ([VR] Runtime)");
        break;
    default: ok = VrFail(idx, "unknown [VR] Runtime value %u", sel); break;
    }
    VrStr(p->why, sizeof(p->why), why);
    if (!ok) return false;
    if (!VrFullPath(raw, manifestW, kPathCap)) return VrFail(idx, "manifest path does not resolve");
    char u[kPathCap], lb[16];
    VrW2U(manifestW, u, sizeof(u));
    const bool cut = !VrW2U(manifestW, p->manifest, sizeof(p->manifest));
    if (cut) p->pathCut = true;
    VrLog("vr-xr: %s: manifest %s (%s)%s", VrPassLabel(idx, lb, sizeof(lb)), u, p->why, cut ? " (display cut)" : "");
    return true;
}

// ============================================================================================
// B4 manifest: runtime.library_path -> libW + LoadLibraryExW flags; the negotiate export name -> negName.
// ============================================================================================
static bool VrIsAbsolute(const wchar_t* w) {
    const bool drive = ((w[0] >= L'A' && w[0] <= L'Z') || (w[0] >= L'a' && w[0] <= L'z')) && w[1] == L':' && w[2] == L'\\';
    return drive || w[0] == L'\\';
}

static bool VrReadManifest(int idx, const wchar_t* manifestW, wchar_t* libW, DWORD* loadFlags, char* negName, size_t negCap) {
    VrProbePass* p = VrPassOf(idx);
    char* buf = (char*)HeapAlloc(GetProcessHeap(), 0, kFileCap + 1);
    if (!buf) return VrFail(idx, "out of memory");
    const int n = VrReadSmallFile(manifestW, buf, kFileCap + 1);
    char ver[32], name[128], lib[2048], neg[128];
    const bool haveVer = n >= 0 && VrJsonGet(buf, "file_format_version", ver, sizeof(ver));
    if (n < 0 || !VrJsonGet(buf, "runtime.name", name, sizeof(name))) name[0] = 0;
    const bool haveLib = n >= 0 && VrJsonGet(buf, "runtime.library_path", lib, sizeof(lib)) && lib[0];
    if (n < 0 || !VrJsonGet(buf, "runtime.functions.xrNegotiateLoaderRuntimeInterface", neg, sizeof(neg))) neg[0] = 0;
    HeapFree(GetProcessHeap(), 0, buf);
    if (n < 0) return VrFail(idx, "manifest not readable");
    VrLog("vr-xr: manifest file_format_version %s", haveVer ? ver : "(missing)");
    VrStr(p->manifestName, sizeof(p->manifestName), name);
    if (!haveLib) return VrFail(idx, "manifest has no runtime.library_path");
    VrStr(negName, negCap, neg[0] ? neg : "xrNegotiateLoaderRuntimeInterface");
    if (neg[0]) VrLog("vr-xr: manifest names the negotiate export \"%s\"", neg);

    wchar_t w[kPathCap];
    if (!VrU2W(lib, w, kPathCap)) return VrFail(idx, "runtime.library_path too long");
    for (wchar_t* c = w; *c; c++)
        if (*c == L'/') *c = L'\\';
    char u[kPathCap];
    bool missing = false;
    if (!VrIsAbsolute(w) && !wcschr(w, L'\\')) {
        VrW2U(w, u, sizeof(u));
        VrLog("vr-xr: library_path \"%s\" is a bare file name: default DLL search", u);
        VrWCopy(libW, kPathCap, w);
        *loadFlags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
    } else {
        wchar_t joined[kPathCap];
        if (VrIsAbsolute(w)) {
            VrWCopy(joined, kPathCap, w);
        } else { // relative to the manifest's folder
            const wchar_t* slash = wcsrchr(manifestW, L'\\');
            const size_t dirLen = slash ? (size_t)(slash - manifestW) : 0;
            if (dirLen + 1 + wcslen(w) + 1 > (size_t)kPathCap) return VrFail(idx, "library path too long");
            memcpy(joined, manifestW, dirLen * sizeof(wchar_t));
            joined[dirLen] = L'\\';
            memcpy(joined + dirLen + 1, w, (wcslen(w) + 1) * sizeof(wchar_t));
        }
        if (!VrFullPath(joined, libW, kPathCap)) return VrFail(idx, "library path does not resolve");
        *loadFlags = LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR;
        missing = GetFileAttributesW(libW) == INVALID_FILE_ATTRIBUTES;
        VrW2U(libW, u, sizeof(u));
    }
    const bool cut = !VrW2U(libW, p->library, sizeof(p->library));
    if (cut) p->pathCut = true;
    VrLog("vr-xr: manifest name \"%s\", library %s%s%s", name, u, missing ? " (missing)" : "", cut ? " (display cut)" : "");
    return true;
}

// ============================================================================================
// B6 / B7 runtime steps. Each runs under VrXrGuard; *step names the call in flight for the fault line.
// ============================================================================================
// "<name> (<n>)" through xrResultToString when the instance offers it, else the number.
static const char* VrXrRes(VrXrCtx* c, XrResult r, char* buf, size_t cap) {
    char name[XR_MAX_RESULT_STRING_SIZE];
    name[0] = 0;
    VrXrRt* rt = c->rt;
    if (rt->resultToString && rt->inst != XR_NULL_HANDLE && XR_SUCCEEDED(rt->resultToString(rt->inst, r, name)) && name[0]) {
        name[XR_MAX_RESULT_STRING_SIZE - 1] = 0;
        _snprintf_s(buf, cap, _TRUNCATE, "%s (%d)", name, (int)r);
    } else {
        _snprintf_s(buf, cap, _TRUNCATE, "%d", (int)r);
    }
    return buf;
}

static bool VrGipa(VrXrRt* rt, XrInstance inst, const char* name, PFN_xrVoidFunction* out) {
    *out = NULL;
    PFN_xrVoidFunction f = NULL;
    const XrResult r = rt->gipa(inst, name, &f);
    if (XR_FAILED(r) || !f) return false;
    *out = f;
    return true;
}

static void VrVersionText(XrVersion v, char* buf, size_t cap) {
    _snprintf_s(buf, cap, _TRUNCATE, "%u.%u.%u", (unsigned)XR_VERSION_MAJOR(v), (unsigned)XR_VERSION_MINOR(v),
                (unsigned)XR_VERSION_PATCH(v));
}

// LoadLibraryExW, xrNegotiateLoaderRuntimeInterface, then the bootstrap entry points through getInstanceProcAddr.
static bool VrStepNegotiate(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    char u[kPathCap];
    VrW2U(c->lib, u, sizeof(u));
    *step = "LoadLibraryExW";
    HMODULE m = LoadLibraryExW(c->lib, NULL, c->loadFlags);
    const DWORD e = m ? 0 : GetLastError();
    VrLog("vr-xr: LoadLibraryExW %s (flags 0x%X) -> %p (error %u)", u, (unsigned)c->loadFlags, (void*)m, (unsigned)e);
    p->module = (DWORD)(UINT_PTR)m;
    if (!m) return VrFail(c->idx, "LoadLibraryExW failed (error %u)", (unsigned)e);
    PFN_xrNegotiateLoaderRuntimeInterface neg = (PFN_xrNegotiateLoaderRuntimeInterface)GetProcAddress(m, c->negName);
    if (!neg) return VrFail(c->idx, "the runtime does not export %s", c->negName);

    XrNegotiateLoaderInfo li;
    memset(&li, 0, sizeof(li));
    li.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
    li.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
    li.structSize = sizeof(li);
    li.minInterfaceVersion = 1;
    li.maxInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    li.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
    li.maxApiVersion = XR_MAKE_VERSION(1, 0x3ff, 0xfff);
    XrNegotiateRuntimeRequest rr;
    memset(&rr, 0, sizeof(rr));
    rr.structType = XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST;
    rr.structVersion = XR_RUNTIME_INFO_STRUCT_VERSION;
    rr.structSize = sizeof(rr);
    *step = "xrNegotiateLoaderRuntimeInterface";
    const XrResult r = neg(&li, &rr);
    p->negotiateResult = (int)r;
    p->lastResult = (int)r;
    p->interfaceVersion = rr.runtimeInterfaceVersion;
    p->runtimeApiVersion = rr.runtimeApiVersion;
    char api[32];
    VrVersionText(rr.runtimeApiVersion, api, sizeof(api));
    VrLog("vr-xr: negotiate -> %d: interface %u, api %s", (int)r, (unsigned)rr.runtimeInterfaceVersion, api);
    const bool accept = XR_SUCCEEDED(r) && rr.getInstanceProcAddr && rr.runtimeInterfaceVersion >= 1 &&
                        rr.runtimeInterfaceVersion <= XR_CURRENT_LOADER_RUNTIME_VERSION &&
                        XR_VERSION_MAJOR(rr.runtimeApiVersion) == 1;
    if (!accept)
        return VrFail(c->idx, "negotiation refused (result %d, interface %u, api %s, getInstanceProcAddr %s)", (int)r,
                      (unsigned)rr.runtimeInterfaceVersion, api, rr.getInstanceProcAddr ? "set" : "NULL");
    rt->gipa = rr.getInstanceProcAddr;

    *step = "xrGetInstanceProcAddr";
    if (!VrGipa(rt, XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction*)&rt->enumExt))
        return VrFail(c->idx, "the runtime does not provide xrEnumerateInstanceExtensionProperties");
    if (!VrGipa(rt, XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction*)&rt->createInstance))
        return VrFail(c->idx, "the runtime does not provide xrCreateInstance");
    if (!VrGipa(rt, XR_NULL_HANDLE, "xrEnumerateApiLayerProperties", (PFN_xrVoidFunction*)&rt->enumLayers)) {
        VrLog("vr-xr: xrEnumerateApiLayerProperties not provided by the runtime");
        return true;
    }
    *step = "xrEnumerateApiLayerProperties";
    uint32_t nl = 0;
    const XrResult lr = rt->enumLayers(0, &nl, NULL);
    if (XR_SUCCEEDED(lr)) VrLog("vr-xr: xrEnumerateApiLayerProperties: %u layers (direct negotiation loads none)", (unsigned)nl);
    else VrLog("vr-xr: xrEnumerateApiLayerProperties -> %d", (int)lr);
    return true;
}

// Two-call extension list: the first VRX_N names are kept, the flags cover every name.
static bool VrStepExtensions(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    *step = "xrEnumerateInstanceExtensionProperties";
    uint32_t n = 0;
    XrResult r = rt->enumExt(NULL, 0, &n, NULL);
    p->lastResult = (int)r;
    if (XR_FAILED(r)) return VrFail(c->idx, "xrEnumerateInstanceExtensionProperties -> %d", (int)r);
    if (n > 1024) return VrFail(c->idx, "xrEnumerateInstanceExtensionProperties: %u extensions", (unsigned)n);
    s_extBuf = (XrExtensionProperties*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (n ? n : 1) * sizeof(XrExtensionProperties));
    if (!s_extBuf) return VrFail(c->idx, "out of memory");
    for (uint32_t i = 0; i < n; i++) s_extBuf[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    uint32_t got = 0;
    if (n) r = rt->enumExt(NULL, n, &got, s_extBuf);
    p->lastResult = (int)r;
    if (XR_FAILED(r)) return VrFail(c->idx, "xrEnumerateInstanceExtensionProperties -> %d", (int)r);
    if (got > n) got = n;
    p->nExtTotal = (int)got;
    p->nExt = 0;
    VrLog("vr-xr: %d instance extensions", (int)got);
    for (uint32_t i = 0; i < got; i++) {
        XrExtensionProperties* x = &s_extBuf[i];
        x->extensionName[XR_MAX_EXTENSION_NAME_SIZE - 1] = 0;
        if (!strcmp(x->extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME)) p->hasD3D11 = true;
        if (!strcmp(x->extensionName, XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME)) p->hasViewsChange = true;
        if (!strcmp(x->extensionName, XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME)) p->hasPerfCounter = true;
        if (!strcmp(x->extensionName, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME)) p->hasRefreshRate = true;
        if (p->nExt < VRX_N) {
            VrStr(p->ext[p->nExt], sizeof(p->ext[0]), x->extensionName);
            p->extVer[p->nExt] = x->extensionVersion;
            p->nExt++;
        }
        if (c->log >= 1) VrLog("vr-xr:   %s v%u", x->extensionName, (unsigned)x->extensionVersion);
    }
    HeapFree(GetProcessHeap(), 0, s_extBuf);
    s_extBuf = NULL;
    VrLog("vr-xr: XR_KHR_D3D11_enable %s, XR_EXT_view_configuration_views_change %s", YesNo(p->hasD3D11), YesNo(p->hasViewsChange));
    return true;
}

// xrCreateInstance: API 1.1 when the runtime offers it (retry with 1.0 on API_VERSION_UNSUPPORTED). Enabled when offered
// and wanted: XR_KHR_D3D11_enable (probe pass 0 and the session), XR_EXT_view_configuration_views_change and
// XR_KHR_win32_convert_performance_counter_time (session only).
static bool VrStepCreateInstance(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    XrInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.type = XR_TYPE_INSTANCE_CREATE_INFO;
    VrStr(ci.applicationInfo.applicationName, sizeof(ci.applicationInfo.applicationName), "G-Force");
    ci.applicationInfo.applicationVersion = 1;
    VrStr(ci.applicationInfo.engineName, sizeof(ci.applicationInfo.engineName), "GPigMAN");
    ci.applicationInfo.engineVersion = 1;
    const bool d3d = c->wantD3D11 && p->hasD3D11;
    const bool views = c->wantViewsChange && p->hasViewsChange;
    const bool perf = c->wantPerfCounter && p->hasPerfCounter;
    const char* ext[3];
    uint32_t ne = 0;
    if (d3d) ext[ne++] = XR_KHR_D3D11_ENABLE_EXTENSION_NAME;
    if (views) ext[ne++] = XR_EXT_VIEW_CONFIGURATION_VIEWS_CHANGE_EXTENSION_NAME;
    if (perf) ext[ne++] = XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME;
    ci.enabledExtensionCount = ne;
    ci.enabledExtensionNames = ne ? ext : NULL;
    XrVersion api = XR_VERSION_MINOR(p->runtimeApiVersion) >= 1 ? XR_API_VERSION_1_1 : XR_API_VERSION_1_0;
    XrResult r = XR_ERROR_RUNTIME_FAILURE;
    for (int attempt = 0; attempt < 2; attempt++) {
        ci.applicationInfo.apiVersion = api;
        XrInstance inst = XR_NULL_HANDLE;
        *step = "xrCreateInstance";
        r = rt->createInstance(&ci, &inst);
        p->lastResult = (int)r;
        VrLog("vr-xr: xrCreateInstance(api %u.%u) -> %d", (unsigned)XR_VERSION_MAJOR(api), (unsigned)XR_VERSION_MINOR(api), (int)r);
        if (XR_SUCCEEDED(r) && inst != XR_NULL_HANDLE) {
            rt->inst = inst;
            rt->created = true;
            rt->d3d11On = d3d;
            rt->viewsChangeOn = views;
            rt->perfOn = perf;
            p->instanceApiVersion = api;
            return true;
        }
        if (r != XR_ERROR_API_VERSION_UNSUPPORTED || api == XR_API_VERSION_1_0) break;
        api = XR_API_VERSION_1_0;
    }
    return VrFail(c->idx, "xrCreateInstance -> %d", (int)r);
}

// Instance entry points; xrDestroyInstance first, so the teardown can run whatever comes after.
static bool VrStepInstanceFns(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    struct Fn { const char* name; PFN_xrVoidFunction* out; bool required; };
    const Fn fns[] = {
        {"xrDestroyInstance", (PFN_xrVoidFunction*)&rt->destroyInstance, true},
        {"xrGetInstanceProperties", (PFN_xrVoidFunction*)&rt->getInstanceProps, true},
        {"xrGetSystem", (PFN_xrVoidFunction*)&rt->getSystem, true},
        {"xrGetSystemProperties", (PFN_xrVoidFunction*)&rt->getSystemProps, true},
        {"xrEnumerateViewConfigurations", (PFN_xrVoidFunction*)&rt->enumViewConfigs, true},
        {"xrEnumerateViewConfigurationViews", (PFN_xrVoidFunction*)&rt->enumViews, true},
        {"xrResultToString", (PFN_xrVoidFunction*)&rt->resultToString, false},
    };
    *step = "xrGetInstanceProcAddr";
    for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
        if (!VrGipa(rt, rt->inst, fns[i].name, fns[i].out) && fns[i].required)
            return VrFail(c->idx, "the runtime does not provide %s", fns[i].name);
    }
    if (rt->d3d11On &&
        !VrGipa(rt, rt->inst, "xrGetD3D11GraphicsRequirementsKHR", (PFN_xrVoidFunction*)&rt->getD3d11Req))
        VrLog("vr-xr: xrGetD3D11GraphicsRequirementsKHR not provided by the runtime");
    return true;
}

static bool VrStepInstanceProps(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    XrInstanceProperties ip;
    memset(&ip, 0, sizeof(ip));
    ip.type = XR_TYPE_INSTANCE_PROPERTIES;
    *step = "xrGetInstanceProperties";
    const XrResult r = rt->getInstanceProps(rt->inst, &ip);
    p->lastResult = (int)r;
    char res[96];
    if (XR_FAILED(r)) {
        VrLog("vr-xr: xrGetInstanceProperties -> %s", VrXrRes(c, r, res, sizeof(res)));
        return false;
    }
    ip.runtimeName[XR_MAX_RUNTIME_NAME_SIZE - 1] = 0;
    VrStr(p->runtimeName, sizeof(p->runtimeName), ip.runtimeName);
    p->runtimeVersion = ip.runtimeVersion;
    char ver[32];
    VrVersionText(ip.runtimeVersion, ver, sizeof(ver));
    VrLog("vr-xr: runtime \"%s\" %s", p->runtimeName, ver);
    return true;
}

// xrGetSystem(HMD): while no HMD is connected (FORM_FACTOR_UNAVAILABLE) up to kSysTries tries kSysRetryMs apart, or,
// with c->sysWait (session), until sysWait answers false (each try logged up to the first, then every 30th).
static bool VrStepSystem(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    XrSystemGetInfo gi;
    memset(&gi, 0, sizeof(gi));
    gi.type = XR_TYPE_SYSTEM_GET_INFO;
    gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrResult r = XR_ERROR_RUNTIME_FAILURE;
    for (int t = 1;; t++) {
        XrSystemId sid = XR_NULL_SYSTEM_ID;
        *step = "xrGetSystem";
        r = rt->getSystem(rt->inst, &gi, &sid);
        p->lastResult = (int)r;
        const bool ok = XR_SUCCEEDED(r) && sid != XR_NULL_SYSTEM_ID;
        if (!c->sysWait || ok || t == 1 || t % 30 == 0) VrLog("vr-xr: xrGetSystem -> %d (try %d)", (int)r, t);
        if (ok) {
            rt->sys = sid;
            p->systemOk = true;
            return true;
        }
        if (r != XR_ERROR_FORM_FACTOR_UNAVAILABLE) break;
        if (c->sysWait) {
            if (!c->sysWait(c, t)) break; // bring-up thread, no lock held
            continue;
        }
        if (t >= kSysTries) break;
        Sleep(kSysRetryMs); // probe thread, no lock held
    }
    p->systemOk = false;
    p->reqOk = false;
    if (r == XR_ERROR_FORM_FACTOR_UNAVAILABLE) return VrFail(c->idx, "no HMD (FORM_FACTOR_UNAVAILABLE)");
    char res[96];
    return VrFail(c->idx, "xrGetSystem -> %s", VrXrRes(c, r, res, sizeof(res)));
}

static bool VrStepSystemProps(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    XrSystemProperties sp;
    memset(&sp, 0, sizeof(sp));
    sp.type = XR_TYPE_SYSTEM_PROPERTIES;
    *step = "xrGetSystemProperties";
    const XrResult r = rt->getSystemProps(rt->inst, rt->sys, &sp);
    p->lastResult = (int)r;
    char res[96];
    if (XR_FAILED(r)) {
        VrLog("vr-xr: xrGetSystemProperties -> %s", VrXrRes(c, r, res, sizeof(res)));
        return false;
    }
    sp.systemName[XR_MAX_SYSTEM_NAME_SIZE - 1] = 0;
    VrStr(p->systemName, sizeof(p->systemName), sp.systemName);
    p->vendorId = sp.vendorId;
    p->maxSwapW = sp.graphicsProperties.maxSwapchainImageWidth;
    p->maxSwapH = sp.graphicsProperties.maxSwapchainImageHeight;
    p->maxLayers = sp.graphicsProperties.maxLayerCount;
    p->orientTracking = sp.trackingProperties.orientationTracking != 0;
    p->posTracking = sp.trackingProperties.positionTracking != 0;
    VrLog("vr-xr: system \"%s\" vendor 0x%X, max swapchain %ux%u, layers %u, tracking orientation %d position %d", p->systemName,
          p->vendorId, p->maxSwapW, p->maxSwapH, p->maxLayers, p->orientTracking ? 1 : 0, p->posTracking ? 1 : 0);
    return true;
}

static void VrLogViewConfigs(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    XrViewConfigurationType types[8];
    uint32_t n = 0;
    char res[96];
    *step = "xrEnumerateViewConfigurations";
    XrResult r = rt->enumViewConfigs(rt->inst, rt->sys, 0, &n, NULL);
    if (XR_SUCCEEDED(r) && n > 0 && n <= 8) r = rt->enumViewConfigs(rt->inst, rt->sys, n, &n, types);
    c->p->lastResult = (int)r;
    if (XR_FAILED(r)) { VrLog("vr-xr: xrEnumerateViewConfigurations -> %s", VrXrRes(c, r, res, sizeof(res))); return; }
    if (n > 8) { VrLog("vr-xr: %u view configurations (list not read)", (unsigned)n); return; }
    char list[128] = "none";
    size_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        const int w = _snprintf_s(list + k, sizeof(list) - k, _TRUNCATE, i ? ", %d" : "%d", (int)types[i]);
        if (w < 0) break;
        k += (size_t)w;
    }
    VrLog("vr-xr: view configurations: %s", list);
}

// The configuration list (log only) and the PRIMARY_STEREO views (recommended / max sizes, sample counts).
static bool VrStepViews(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    VrLogViewConfigs(c, step);
    XrViewConfigurationView v[8];
    memset(v, 0, sizeof(v));
    uint32_t n = 0;
    char res[96];
    *step = "xrEnumerateViewConfigurationViews";
    XrResult r = rt->enumViews(rt->inst, rt->sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, NULL);
    if (XR_SUCCEEDED(r) && n > 8) { VrLog("vr-xr: PRIMARY_STEREO has %u views: not read", (unsigned)n); return false; }
    if (XR_SUCCEEDED(r) && n > 0) {
        for (uint32_t i = 0; i < n; i++) v[i].type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
        r = rt->enumViews(rt->inst, rt->sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, v);
    }
    p->lastResult = (int)r;
    if (XR_FAILED(r)) {
        VrLog("vr-xr: xrEnumerateViewConfigurationViews(PRIMARY_STEREO) -> %s", VrXrRes(c, r, res, sizeof(res)));
        return false;
    }
    if (n > 8) n = 8;
    p->nViews = 0;
    for (uint32_t i = 0; i < n; i++) {
        const XrViewConfigurationView& x = v[i];
        VrLog("vr-xr: view %d: recommended %ux%u (max %ux%u), samples %u (max %u)", (int)i, x.recommendedImageRectWidth,
              x.recommendedImageRectHeight, x.maxImageRectWidth, x.maxImageRectHeight, x.recommendedSwapchainSampleCount,
              x.maxSwapchainSampleCount);
        if (p->nViews >= VRVIEW_N) continue;
        VrViewInfo* o = &p->views[p->nViews++];
        o->recW = x.recommendedImageRectWidth;
        o->recH = x.recommendedImageRectHeight;
        o->maxW = x.maxImageRectWidth;
        o->maxH = x.maxImageRectHeight;
        o->recSamples = x.recommendedSwapchainSampleCount;
        o->maxSamples = x.maxSwapchainSampleCount;
    }
    return true;
}

// xrGetD3D11GraphicsRequirementsKHR: the XR adapter LUID and minimum feature level, compared with the D3D9 adapter.
static bool VrStepD3d11Req(VrXrCtx* c, const char** step) {
    VrProbePass* p = c->p;
    VrXrRt* rt = c->rt;
    if (!rt->d3d11On || !rt->getD3d11Req) {
        VrLog("vr-xr: D3D11 requirements: XR_KHR_D3D11_enable %s", p->hasD3D11 ? "not usable" : "not offered");
        return false;
    }
    XrGraphicsRequirementsD3D11KHR rq;
    memset(&rq, 0, sizeof(rq));
    rq.type = XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR;
    *step = "xrGetD3D11GraphicsRequirementsKHR";
    const XrResult r = rt->getD3d11Req(rt->inst, rt->sys, &rq);
    p->lastResult = (int)r;
    char res[96];
    if (XR_FAILED(r)) {
        VrLog("vr-xr: xrGetD3D11GraphicsRequirementsKHR -> %s", VrXrRes(c, r, res, sizeof(res)));
        return false;
    }
    p->reqOk = true;
    p->reqLuid = rq.adapterLuid;
    p->reqMinFeatureLevel = (UINT)rq.minFeatureLevel;
    const VrD3d9Facts* d9 = c->d9;
    p->luidMatch = d9->luidOk && LuidEq(rq.adapterLuid, d9->luid);
    const char* verdict = !d9->luidOk ? "D3D9 LUID unknown" : p->luidMatch ? "match" : "MISMATCH";
    VrLog("vr-xr: D3D11 requirements: LUID %08X:%08X, min feature level 0x%X; D3D9 adapter %u LUID %08X:%08X (XD+0x1110 %u) -> %s",
          (unsigned)rq.adapterLuid.HighPart, (unsigned)rq.adapterLuid.LowPart, p->reqMinFeatureLevel, d9->adapter,
          (unsigned)d9->luid.HighPart, (unsigned)d9->luid.LowPart, d9->xdAdapter, verdict);
    return true;
}

static bool VrStepDestroy(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    if (rt->inst == XR_NULL_HANDLE) return true;
    char lb[16];
    VrPassLabel(c->idx, lb, sizeof(lb));
    if (!rt->destroyInstance) {
        VrLog("vr-xr: %s: instance left alive (xrDestroyInstance not provided)", lb);
        return false;
    }
    *step = "xrDestroyInstance";
    const XrResult r = rt->destroyInstance(rt->inst);
    rt->inst = XR_NULL_HANDLE;
    VrLog("vr-xr: %s: xrDestroyInstance -> %d", lb, (int)r);
    return XR_SUCCEEDED(r);
}

// Runs one runtime step under SEH. After a fault: pass.faulted, no further call into this runtime in this pass (the
// instance is left alive, never destroyed).
static bool VrXrGuard(VrXrCtx* c, VrXrStep fn) {
    if (c->p->faulted) return false;
    const char* step = "runtime call";
    bool ok = false, hit = false;
    DWORD code = 0;
    __try {
        ok = fn(c, &step);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    if (s_extBuf) {
        HeapFree(GetProcessHeap(), 0, s_extBuf);
        s_extBuf = NULL;
    }
    if (!hit) return ok;
    c->p->faulted = true;
    _snprintf_s(c->p->error, sizeof(c->p->error), _TRUNCATE, "exception 0x%08X in %s", (unsigned)code, step);
    VrLog("vr-xr: runtime faulted in %s (exception 0x%08X): instance left alive, no further calls", step, (unsigned)code);
    return false;
}

static void VrXrCtxInit(VrXrCtx* c, int idx) {
    memset(c, 0, sizeof(*c));
    c->idx = idx;
    c->p = VrPassOf(idx);
    const bool ses = idx == kSesPass;
    c->rt = ses ? &s_ses.rt : &s_rt[idx];
    c->d9 = ses ? &s_ses.d9 : &s_d9;
    c->log = ses ? s_ses.cfg.log : s_cfg.log;
}

// One runtime: manifest, load + negotiate, extensions, instance, facts. The instance stays alive for the caller's
// teardown. Returns true when an instance exists.
static bool VrProbeRuntime(int idx, const wchar_t* manifestW, bool wantD3D11) {
    VrProbePass* p = &s_ps.pass[idx];
    VrXrRt* rt = &s_rt[idx];
    memset(rt, 0, sizeof(*rt));
    wchar_t libW[kPathCap];
    DWORD flags = 0;
    char neg[128];
    if (!VrReadManifest(idx, manifestW, libW, &flags, neg, sizeof(neg))) return false;
    VrPublish();
    VrXrCtx c;
    VrXrCtxInit(&c, idx);
    c.lib = libW;
    c.loadFlags = flags;
    c.negName = neg;
    c.wantD3D11 = wantD3D11;
    if (!VrXrGuard(&c, VrStepNegotiate) || !VrXrGuard(&c, VrStepExtensions)) return false;
    VrPublish();
    const bool inst = VrXrGuard(&c, VrStepCreateInstance);
    VrPublish();
    if (!inst || !VrXrGuard(&c, VrStepInstanceFns)) return rt->created;
    VrXrGuard(&c, VrStepInstanceProps);
    if (VrXrGuard(&c, VrStepSystem)) {
        VrXrGuard(&c, VrStepSystemProps);
        VrXrGuard(&c, VrStepViews);
        VrLog("vr-xr: swapchain formats: not available without a session (xrEnumerateSwapchainFormats takes an XrSession; "
              "the probe creates none: Enter VR logs them)");
        if (wantD3D11) VrXrGuard(&c, VrStepD3d11Req);
    } else if (wantD3D11 && !p->faulted) {
        VrLog("vr-xr: D3D11 requirements: no system");
    }
    VrPublish();
    return rt->created;
}

// xrDestroyInstance of one pass (skipped after a runtime fault: the instance is left alive).
static void VrXrDestroy(int idx) {
    if (s_rt[idx].inst == XR_NULL_HANDLE) return;
    VrXrCtx c;
    VrXrCtxInit(&c, idx);
    if (c.p->faulted) {
        VrLog("vr-xr: pass %d: instance left alive (runtime faulted)", idx);
        return;
    }
    VrXrGuard(&c, VrStepDestroy);
}

// Pass-0 summary for the size lock (Resolution=auto, the size clamp): max over the views, the system's swapchain limit.
static void VrSummary() {
    const VrProbePass* p = &s_ps.pass[0];
    UINT w = 0, h = 0;
    for (int i = 0; i < p->nViews && i < VRVIEW_N; i++) {
        if (p->views[i].recW > w) w = p->views[i].recW;
        if (p->views[i].recH > h) h = p->views[i].recH;
    }
    s_ps.recOk = p->systemOk && w > 0 && h > 0;
    s_ps.recW = s_ps.recOk ? w : 0;
    s_ps.recH = s_ps.recOk ? h : 0;
    s_ps.maxSwapOk = p->systemOk && p->maxSwapW > 0 && p->maxSwapH > 0;
    s_ps.maxSwapW = s_ps.maxSwapOk ? p->maxSwapW : 0;
    s_ps.maxSwapH = s_ps.maxSwapOk ? p->maxSwapH : 0;
}

// ============================================================================================
// B8 D3D11 devices. Each step runs under VrD11Guard (probe) / VrD11GuardEx (session): after a fault no further D3D11 /
// DXGI call of that owner (objects left alive).
// ============================================================================================
static bool VrD11GuardEx(VrD11Step fn, void* ctx, bool* faulted, char* why, size_t whyCap) {
    if (*faulted) return false;
    const char* step = "D3D11 call";
    bool ok = false, hit = false;
    DWORD code = 0;
    __try {
        ok = fn(ctx, &step);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    if (!hit) return ok;
    *faulted = true;
    _snprintf_s(why, whyCap, _TRUNCATE, "exception 0x%08X in %s", (unsigned)code, step);
    VrLog("vr-xr: D3D11 faulted in %s (exception 0x%08X): objects left alive, no further D3D11 calls", step, (unsigned)code);
    return false;
}

static bool VrD11Guard(VrD11Step fn, void* ctx) {
    return VrD11GuardEx(fn, ctx, &s_ps.d3d11Faulted, s_ps.d3d11Why, sizeof(s_ps.d3d11Why));
}

// d3d11.dll and dxgi.dll by full system path, once per process (never unloaded).
static bool VrD11Load(VrD11* o) {
    if (s_pCreateDevice && s_pCreateFactory) return true;
    wchar_t sys[MAX_PATH], path[MAX_PATH + 16];
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { VrD11Why(o, "GetSystemDirectoryW failed (%u)", (unsigned)GetLastError()); return false; }
    if (!s_d3d11Dll && VrWCat(path, MAX_PATH + 16, sys, L"\\d3d11.dll")) s_d3d11Dll = LoadLibraryW(path);
    if (!s_d3d11Dll) { VrD11Why(o, "d3d11.dll not loadable (%u)", (unsigned)GetLastError()); return false; }
    if (!s_dxgiDll && VrWCat(path, MAX_PATH + 16, sys, L"\\dxgi.dll")) s_dxgiDll = LoadLibraryW(path);
    if (!s_dxgiDll) { VrD11Why(o, "dxgi.dll not loadable (%u)", (unsigned)GetLastError()); return false; }
    s_pCreateDevice = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(s_d3d11Dll, "D3D11CreateDevice");
    s_pCreateFactory = (VrCreateDXGIFactory1_t)GetProcAddress(s_dxgiDll, "CreateDXGIFactory1");
    if (!s_pCreateDevice || !s_pCreateFactory) { VrD11Why(o, "D3D11CreateDevice / CreateDXGIFactory1 not exported"); return false; }
    return true;
}

// factory = the owner's factory pointer (created on first use, released by VrStepFactoryFree).
struct VrD11Ctx { const LUID* target; UINT minLevel; VrD11* o; const char* role; IDXGIFactory1** factory; };

// The adapter with the target LUID (NULL = the first adapter); o->adapter keeps the reference.
static bool VrD11FindAdapter(VrD11Ctx* c, const char** step) {
    VrD11* o = c->o;
    IDXGIFactory1** f = c->factory;
    *step = "CreateDXGIFactory1";
    if (!*f) {
        const HRESULT hr = s_pCreateFactory(__uuidof(IDXGIFactory1), (void**)f);
        if (FAILED(hr) || !*f) {
            *f = NULL;
            o->hr = hr;
            VrD11Why(o, "CreateDXGIFactory1 failed 0x%08X", (unsigned)hr);
            return false;
        }
    }
    *step = "IDXGIFactory1::EnumAdapters1";
    for (UINT i = 0; i < 16; i++) {
        IDXGIAdapter1* a = NULL;
        const HRESULT hr = (*f)->EnumAdapters1(i, &a);
        if (FAILED(hr) || !a) break; // DXGI_ERROR_NOT_FOUND ends the list
        DXGI_ADAPTER_DESC1 d;
        memset(&d, 0, sizeof(d));
        if (SUCCEEDED(a->GetDesc1(&d)) && (!c->target || LuidEq(d.AdapterLuid, *c->target))) {
            o->adapter = a;
            o->luid = d.AdapterLuid;
            d.Description[127] = 0;
            VrW2U(d.Description, o->desc, sizeof(o->desc));
            return true;
        }
        a->Release();
    }
    o->hr = DXGI_ERROR_NOT_FOUND;
    if (c->target)
        VrD11Why(o, "no DXGI adapter with LUID %08X:%08X", (unsigned)c->target->HighPart, (unsigned)c->target->LowPart);
    else VrD11Why(o, "no DXGI adapter");
    return false;
}

// D3D11CreateDevice on the adapter (BGRA support), feature levels 11_1..10_0 at or above minLevel.
static bool VrStepD11Create(void* vc, const char** step) {
    VrD11Ctx* c = (VrD11Ctx*)vc;
    VrD11* o = c->o;
    o->hr = E_FAIL; // stays when no D3D11CreateDevice call is made (load failure, exception)
    *step = "LoadLibraryW d3d11.dll / dxgi.dll";
    if (!VrD11Load(o) || !VrD11FindAdapter(c, step)) return false;
    static const D3D_FEATURE_LEVEL kAll[4] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                              D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL lv[4];
    UINT n = 0;
    for (int i = 0; i < 4; i++)
        if ((UINT)kAll[i] >= c->minLevel) lv[n++] = kAll[i];
    if (!n) {
        o->hr = E_INVALIDARG;
        VrD11Why(o, "minimum feature level 0x%X is above 11_1", c->minLevel);
        return false;
    }
    D3D_FEATURE_LEVEL got = (D3D_FEATURE_LEVEL)0;
    *step = "D3D11CreateDevice";
    HRESULT hr = s_pCreateDevice(o->adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv, n,
                                 D3D11_SDK_VERSION, &o->dev, &got, &o->ctx);
    if (hr == E_INVALIDARG && lv[0] == D3D_FEATURE_LEVEL_11_1 && n > 1) // a D3D11 runtime without 11_1
        hr = s_pCreateDevice(o->adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv + 1, n - 1,
                             D3D11_SDK_VERSION, &o->dev, &got, &o->ctx);
    o->hr = hr;
    o->level = (UINT)got;
    VrLog("vr-xr: D3D11 device on LUID %08X:%08X \"%s\" (%s) -> 0x%08X, feature level 0x%X", (unsigned)o->luid.HighPart,
          (unsigned)o->luid.LowPart, o->desc, c->role, (unsigned)hr, o->level);
    if (FAILED(hr) || !o->dev || !o->ctx) { VrD11Why(o, "D3D11CreateDevice failed 0x%08X", (unsigned)hr); return false; }
    return true;
}

static bool VrStepD11Free(void* vc, const char** step) {
    VrD11* o = (VrD11*)vc;
    if (o->ctx) {
        *step = "ID3D11DeviceContext::ClearState / Flush";
        o->ctx->ClearState();
        o->ctx->Flush();
        *step = "ID3D11DeviceContext::Release";
        o->ctx->Release();
        o->ctx = NULL;
    }
    *step = "ID3D11Device::Release";
    if (o->dev) { o->dev->Release(); o->dev = NULL; }
    *step = "IDXGIAdapter1::Release";
    if (o->adapter) { o->adapter->Release(); o->adapter = NULL; }
    return true;
}

// vc = IDXGIFactory1** of the owner.
static bool VrStepFactoryFree(void* vc, const char** step) {
    IDXGIFactory1** f = (IDXGIFactory1**)vc;
    *step = "IDXGIFactory1::Release";
    if (*f) { (*f)->Release(); *f = NULL; }
    return true;
}

// The share device: on the D3D9 adapter's LUID (a shared handle opens only on the adapter that created it), else on the
// XR adapter, else the first adapter. When the XR adapter differs from the D3D9 one, a second device on the XR LUID for
// the log, released at once.
static void VrD3d11Devices() {
    const VrProbePass* p0 = &s_ps.pass[0];
    LUID target;
    const LUID* tp = NULL;
    UINT minLevel = D3D_FEATURE_LEVEL_10_0;
    if (s_d9.luidOk) {
        target = s_d9.luid;
        tp = &target;
        if (p0->reqOk && p0->luidMatch && p0->reqMinFeatureLevel) minLevel = p0->reqMinFeatureLevel;
    } else if (p0->reqOk) {
        target = p0->reqLuid;
        tp = &target;
        if (p0->reqMinFeatureLevel) minLevel = p0->reqMinFeatureLevel;
    }
    memset(&s_sh, 0, sizeof(s_sh));
    VrD11Ctx c = {tp, minLevel, &s_sh, "share device", &s_factory};
    s_ps.d3d11Ok = VrD11Guard(VrStepD11Create, &c);
    s_ps.d3d11Level = s_sh.level;
    s_ps.d3d11Luid = s_sh.luid;
    VrStr(s_ps.d3d11Adapter, sizeof(s_ps.d3d11Adapter), s_sh.desc);
    if (!s_ps.d3d11Ok && !s_ps.d3d11Faulted) {
        VrStr(s_ps.d3d11Why, sizeof(s_ps.d3d11Why), s_sh.why);
        VrLog("vr-xr: D3D11 share device not created: %s", s_sh.why);
    }
    if (p0->reqOk && s_d9.luidOk && !p0->luidMatch && !s_ps.d3d11Faulted) {
        s_ps.xrLuidDiffers = true;
        VrD11 xr;
        memset(&xr, 0, sizeof(xr));
        VrD11Ctx cx = {&p0->reqLuid, p0->reqMinFeatureLevel, &xr, "XR adapter, for the log", &s_factory};
        if (!VrD11Guard(VrStepD11Create, &cx) && !s_ps.d3d11Faulted) VrLog("vr-xr: D3D11 device on the XR adapter: %s", xr.why);
        s_ps.d3d11XrHr = xr.hr;
        s_ps.d3d11XrLevel = xr.level;
        VrStr(s_ps.d3d11XrAdapter, sizeof(s_ps.d3d11XrAdapter), xr.desc);
        VrD11Guard(VrStepD11Free, &xr);
        VrStr(s_ps.shareWhy, sizeof(s_ps.shareWhy), "tested on the D3D9 adapter; the XR adapter differs");
    }
    VrPublish();
}

// ============================================================================================
// B9 share test (the D3D11 side). The slot protocol is in gpig_vr.h; the device side is gpig_vr_d3d9.cpp.
// ============================================================================================
// Release loop: hands the slot back from whatever state the probe left it in. Interlocked operations and plain copies
// only (it cannot fault); runs after every format, on a timeout, in the teardown and in the thread's safety net.
static void VrShareRelease() {
    VrShareSlot* s = &g_vr.share;
    for (int i = 0; i < 16; i++) {
        const LONG st = s->state;
        LONG to;
        if (st == VRSH_CREATE) to = VRSH_ABORT;        // the device releases at its next Present and sets IDLE
        else if (st == VRSH_READY) to = VRSH_RELEASE;
        else if (st == VRSH_FAILED) {
            to = VRSH_IDLE;
            if (s_shareCur >= 0 && s_shareCur < VRSHF_N) {
                VrShareResult* r = &s_ps.share[s_shareCur];
                r->checkHr = s->checkHr;
                r->createHr = s->createHr;
                r->fillHr = s->fillHr;
                VrStrN(r->note, sizeof(r->note), s->why, sizeof(s->why));
            }
        } else return; // IDLE, or RELEASE / ABORT handed to the device
        if (InterlockedCompareExchange(&s->state, to, st) == st) return;
    }
}

// Polls the slot every 10 ms (no lock held) until it is in state a or b. -1 = timeout.
static LONG VrShareWait(LONG a, LONG b, DWORD ms) {
    const DWORD t0 = GetTickCount();
    for (;;) {
        const LONG s = g_vr.share.state;
        if (s == a || s == b) return s;
        if (GetTickCount() - t0 >= ms) return -1;
        Sleep(10);
    }
}

static float VrHalf(unsigned h) {
    const unsigned e = (h >> 10) & 0x1F, m = h & 0x3FF;
    float v;
    if (e == 0) v = (float)m / 16777216.0f; // subnormal: m x 2^-24
    else if (e == 31) v = 1.0e9f;           // inf / NaN: never near the fill colour
    else {
        v = 1.0f + (float)m / 1024.0f;
        for (int x = (int)e - 15; x > 0; x--) v *= 2.0f;
        for (int x = (int)e - 15; x < 0; x++) v *= 0.5f;
    }
    return (h & 0x8000) ? -v : v;
}

static bool VrNear(int v, int want, int tol) { return v >= want - tol && v <= want + tol; }

// Texel (0, 0) of fill colour ARGB(FF, 11, 22, 33) in the format D3D11 reports.
static bool VrPixelOk(DXGI_FORMAT f, const BYTE* b) {
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return b[0] == 0x33 && b[1] == 0x22 && b[2] == 0x11 && b[3] == 0xFF;
    case DXGI_FORMAT_R8G8B8A8_UNORM: return b[0] == 0x11 && b[1] == 0x22 && b[2] == 0x33 && b[3] == 0xFF;
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
        const DWORD d = (DWORD)b[0] | ((DWORD)b[1] << 8) | ((DWORD)b[2] << 16) | ((DWORD)b[3] << 24); // ~0xCCD22044
        return VrNear((int)(d & 0x3FF), 68, 2) && VrNear((int)((d >> 10) & 0x3FF), 136, 2) &&
               VrNear((int)((d >> 20) & 0x3FF), 205, 2) && (d >> 30) == 3;
    }
    case DXGI_FORMAT_R16G16B16A16_FLOAT: {
        static const float kWant[4] = {0x11 / 255.0f, 0x22 / 255.0f, 0x33 / 255.0f, 1.0f};
        for (int i = 0; i < 4; i++) {
            const float v = VrHalf((unsigned)b[2 * i] | ((unsigned)b[2 * i + 1] << 8));
            if (v < kWant[i] - 0.01f || v > kWant[i] + 0.01f) return false;
        }
        return true;
    }
    default: return false;
    }
}

struct VrOpenCtx { VrShareResult* r; HANDLE handle; HRESULT fillHr; DXGI_FORMAT expect; };

// OpenSharedResource + GetDesc; with a confirmed fill also a staging copy, Map and texel (0, 0).
static bool VrStepShareOpen(void* vc, const char** step) {
    VrOpenCtx* c = (VrOpenCtx*)vc;
    VrShareResult* r = c->r;
    ID3D11Texture2D* tex = NULL;
    *step = "ID3D11Device::OpenSharedResource";
    r->openHr = s_sh.dev->OpenSharedResource(c->handle, __uuidof(ID3D11Texture2D), (void**)&tex);
    if (SUCCEEDED(r->openHr) && !tex) r->openHr = E_POINTER;
    if (FAILED(r->openHr)) return true;
    D3D11_TEXTURE2D_DESC d;
    memset(&d, 0, sizeof(d));
    *step = "ID3D11Texture2D::GetDesc";
    tex->GetDesc(&d);
    r->dxgiFmt = (DWORD)d.Format;
    const bool sizeOk = d.Width == kShareSide && d.Height == kShareSide;
    if (!sizeOk) _snprintf_s(r->note, sizeof(r->note), _TRUNCATE, "size %ux%u", d.Width, d.Height);
    if (SUCCEEDED(c->fillHr) && sizeOk) {
        D3D11_TEXTURE2D_DESC sd = d;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        ID3D11Texture2D* st = NULL;
        *step = "ID3D11Device::CreateTexture2D (staging)";
        const HRESULT hr = s_sh.dev->CreateTexture2D(&sd, NULL, &st);
        if (FAILED(hr) || !st) {
            r->mapHr = FAILED(hr) ? hr : E_POINTER;
        } else {
            *step = "ID3D11DeviceContext::CopyResource";
            s_sh.ctx->CopyResource(st, tex);
            D3D11_MAPPED_SUBRESOURCE m;
            memset(&m, 0, sizeof(m));
            *step = "ID3D11DeviceContext::Map";
            r->mapHr = s_sh.ctx->Map(st, 0, D3D11_MAP_READ, 0, &m);
            if (SUCCEEDED(r->mapHr) && m.pData) {
                r->pixelBytes = c->expect == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
                memcpy(r->pixel, m.pData, r->pixelBytes);
                *step = "ID3D11DeviceContext::Unmap";
                s_sh.ctx->Unmap(st, 0);
            }
            *step = "ID3D11Texture2D::Release (staging)";
            st->Release();
        }
    }
    *step = "ID3D11Texture2D::Release";
    tex->Release();
    return true;
}

// The open / texel verdict of one READY answer.
static void VrShareVerdict(VrShareResult* r, DXGI_FORMAT expect) {
    if (FAILED(r->fillHr)) { // fill failed or unconfirmed: the open result is the answer, no texel check
        VrStr(r->note, sizeof(r->note), SUCCEEDED(r->openHr) ? "open ok, fill failed" : "open failed, fill failed");
        r->ok = false;
        return;
    }
    r->pixelOk = r->pixelBytes > 0 && SUCCEEDED(r->mapHr) && VrPixelOk((DXGI_FORMAT)r->dxgiFmt, r->pixel);
    r->ok = SUCCEEDED(r->openHr) && r->dxgiFmt == (DWORD)expect && r->pixelOk;
}

// One format. false = the test stops (slot busy, no Present in time, D3D11 fault).
static bool VrShareOne(int i) {
    VrShareResult* r = &s_ps.share[i];
    memset(r, 0, sizeof(*r));
    r->d3dFmt = kShareFmts[i].d3d;
    r->ran = true;
    s_shareCur = i;
    VrShareSlot* s = &g_vr.share;
    if (VrShareWait(VRSH_IDLE, VRSH_IDLE, kShareWaitMs) != VRSH_IDLE) { VrStr(r->note, sizeof(r->note), "slot busy"); return false; }
    s->d3dFmt = kShareFmts[i].d3d;
    s->w = kShareSide;
    s->h = kShareSide;
    s->fill = kShareFill;
    s->handle = NULL;
    s->checkHr = s->createHr = s->fillHr = S_OK;
    s->doneTick = 0;
    s->why[0] = 0;
    s->reqTick = GetTickCount();
    if (InterlockedCompareExchange(&s->state, VRSH_CREATE, VRSH_IDLE) != VRSH_IDLE) {
        VrStr(r->note, sizeof(r->note), "slot busy");
        return false;
    }
    const LONG st = VrShareWait(VRSH_READY, VRSH_FAILED, kShareWaitMs); // a level load can hold Presents
    if (st == VRSH_FAILED) return true; // the release loop copies the device's results
    if (st != VRSH_READY) { VrStr(r->note, sizeof(r->note), "no Present in 15 s"); return false; }
    r->checkHr = s->checkHr;
    r->createHr = s->createHr;
    r->fillHr = s->fillHr;
    VrOpenCtx c = {r, s->handle, s->fillHr, kShareFmts[i].dxgi};
    if (!VrD11Guard(VrStepShareOpen, &c)) { VrStr(r->note, sizeof(r->note), "D3D11 faulted"); return false; }
    VrShareVerdict(r, kShareFmts[i].dxgi);
    return true;
}

static void VrTexelText(const VrShareResult* r, char* buf, size_t cap) {
    static const char kHex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (UINT i = 0; i < r->pixelBytes && i < 8 && n + 4 < cap; i++) {
        if (i) buf[n++] = ' ';
        buf[n++] = kHex[r->pixel[i] >> 4];
        buf[n++] = kHex[r->pixel[i] & 15];
    }
    if (!n && cap > 1) buf[n++] = '-';
    if (cap) buf[n < cap ? n : cap - 1] = 0;
}

static void VrShareLogOne(int i) {
    const VrShareResult* r = &s_ps.share[i];
    char tx[32], nt[96] = "";
    VrTexelText(r, tx, sizeof(tx));
    if (r->note[0]) _snprintf_s(nt, sizeof(nt), _TRUNCATE, " (%s)", r->note);
    VrLog("vr-xr: share %s: check 0x%08X create 0x%08X fill 0x%08X open 0x%08X dxgi %u map 0x%08X texel %s -> %s%s",
          kShareFmts[i].name, (unsigned)r->checkHr, (unsigned)r->createHr, (unsigned)r->fillHr, (unsigned)r->openHr,
          (unsigned)r->dxgiFmt, (unsigned)r->mapHr, tx, r->ok ? "ok" : "FAILED", nt);
}

static const char* VrShareWord(int i) {
    const VrShareResult* r = &s_ps.share[i];
    if (!r->ran) return "not run";
    if (r->ok) return "ok";
    return strcmp(r->note, "open ok, fill failed") == 0 ? r->note : "FAILED";
}

static void VrShareTest() {
    bool exDevice, dead;
    VrLock();
    exDevice = g_vr.d3d.exDevice;
    dead = g_vr.d3d.deviceDead;
    VrUnlock();
    const char* skip = NULL;
    if (!exDevice) skip = "no Ex device";
    else if (dead) skip = "the device is lost (hung / removed)";
    else if (s_ps.d3d11Faulted) skip = "D3D11 faulted";
    else if (!s_ps.d3d11Ok || !s_sh.dev || !s_sh.ctx) skip = "no D3D11 share device";
    if (skip) {
        VrStr(s_ps.shareWhy, sizeof(s_ps.shareWhy), skip);
    } else {
        s_ps.shareRan = true;
        VrPublish();
        for (int i = 0; i < VRSHF_N; i++) {
            const bool go = VrShareOne(i);
            VrShareRelease();
            s_shareCur = -1;
            VrShareLogOne(i);
            VrPublish();
            if (!go) break;
        }
    }
    char sfx[112] = "";
    if (s_ps.shareWhy[0]) _snprintf_s(sfx, sizeof(sfx), _TRUNCATE, " (%s)", s_ps.shareWhy);
    VrLog("vr-xr: share test: A8R8G8B8 %s, A8B8G8R8 %s, A2B10G10R10 %s, A16B16G16R16F %s%s", VrShareWord(0), VrShareWord(1),
          VrShareWord(2), VrShareWord(3), sfx);
    VrPublish();
}

// ============================================================================================
// B10 teardown of pass 0: share slot, D3D11 objects (not after a D3D11 fault), the instance (not after a runtime fault).
// ============================================================================================
static void VrTeardown() {
    VrShareRelease();
    if (s_ps.d3d11Faulted) {
        VrLog("vr-xr: D3D11 objects left alive (D3D11 faulted)");
    } else if (s_sh.dev || s_sh.ctx || s_sh.adapter || s_factory) {
        VrD11Guard(VrStepD11Free, &s_sh);
        VrD11Guard(VrStepFactoryFree, &s_factory);
        if (!s_ps.d3d11Faulted) VrLog("vr-xr: D3D11 objects released");
    }
    VrXrDestroy(0);
    VrPublish();
}

// ============================================================================================
// B2 probe thread
// ============================================================================================
static void VrProbeStart() {
    VrLock();
    s_cfg = g_vr.cfg;
    s_d9.luid = g_vr.d3d.luid;
    s_d9.luidOk = g_vr.d3d.luidOk;
    s_d9.exDevice = g_vr.d3d.exDevice;
    s_d9.deviceDead = g_vr.d3d.deviceDead;
    s_d9.adapter = g_vr.d3d.adapter;
    s_d9.xdAdapter = g_vr.d3d.xdAdapter;
    const UINT runs = g_vr.probe.runs;
    VrUnlock();
    memset(&s_ps, 0, sizeof(s_ps));
    memset(s_rt, 0, sizeof(s_rt));
    memset(&s_sh, 0, sizeof(s_sh));
    s_factory = NULL; // non-NULL only when an earlier run's D3D11 fault left it alive: never called again
    s_shareCur = -1;
    s_ps.state = VRP_RUNNING;
    s_ps.startTick = GetTickCount();
    s_ps.runs = runs + 1;
    VrStr(s_ps.why, sizeof(s_ps.why), s_why);
    VrPublish();
}

// Pass 1: the registry runtime next to SteamVR, only with [VR] ProbeSecondRuntime=1 (read at probe start).
static void VrProbePass1(const wchar_t* manifest0) {
    if (s_cfg.runtime != VRR_AUTO || s_ps.pass[0].sel != VRR_STEAMVR) return;
    if (!s_cfg.probeSecond) { VrLog("vr-xr: pass 1 skipped (ProbeSecondRuntime=0): only SteamVR's runtime is loaded"); return; }
    if (s_ps.pass[0].faulted) { VrLog("vr-xr: pass 1 skipped: the pass 0 runtime faulted"); return; }
    s_phase = "pass 1";
    wchar_t manifestW[kPathCap];
    if (VrSelectRuntime(VRR_ACTIVE, s_cfg.runtimePath, 1, manifestW)) {
        if (_wcsicmp(manifestW, manifest0) == 0) VrFail(1, "the registry runtime is the pass 0 manifest: not loaded twice");
        else VrProbeRuntime(1, manifestW, false);
    }
    VrXrDestroy(1);
    VrPublish();
}

static void VrDoneLine() {
    const DWORD ms = s_ps.endTick - s_ps.startTick;
    const VrProbePass* p = &s_ps.pass[0];
    if (s_ps.state == VRP_FAILED) {
        VrLog("vr-xr: probe FAILED in %u ms: %s", (unsigned)ms, p->error[0] ? p->error : "no instance");
        return;
    }
    char ver[32], sh[96] = "share not run", sum[512];
    VrVersionText(p->runtimeVersion, ver, sizeof(ver));
    if (s_ps.shareRan)
        _snprintf_s(sh, sizeof(sh), _TRUNCATE, "share %s %s, %s %s, %s %s, %s %s", kShareFmts[0].shortName, VrShareWord(0),
                    kShareFmts[1].shortName, VrShareWord(1), kShareFmts[2].shortName, VrShareWord(2), kShareFmts[3].shortName,
                    VrShareWord(3));
    const char* luid = !p->reqOk ? "n/a" : !s_d9.luidOk ? "D3D9 LUID unknown" : p->luidMatch ? "match" : "MISMATCH";
    _snprintf_s(sum, sizeof(sum), _TRUNCATE, "runtime \"%s\" %s%s, D3D11 ext %s, %s, rec %ux%u, max swapchain %ux%u, LUID %s, %s",
                p->runtimeName, ver, p->faulted ? " (faulted)" : "", YesNo(p->hasD3D11), p->systemOk ? "system ok" : "no system",
                s_ps.recW, s_ps.recH, s_ps.maxSwapW, s_ps.maxSwapH, luid, sh);
    VrLog("vr-xr: probe done in %u ms: %s", (unsigned)ms, sum);
}

static void VrProbeRun() {
    s_phase = "start";
    VrProbeStart();
    VrVaSampleNow(&s_ps.vaBefore, "probe start");
    VrVaLog("probe start");
    char rtp[kPathCap] = "";
    if (s_cfg.runtime == VRR_PATH) {
        rtp[0] = ' ';
        VrW2U(s_cfg.runtimePath, rtp + 1, (int)sizeof(rtp) - 1);
    }
    VrLog("vr-xr: probe start (%s), Runtime=%s%s", s_ps.why, VrRuntimeSelName(s_cfg.runtime), rtp);
    if (s_cfg.loader == VRL_KHRONOS) VrLog("vr-xr: Loader=khronos is not available in this build; direct negotiation is used");

    s_phase = "pass 0";
    wchar_t manifest0[kPathCap];
    manifest0[0] = 0;
    if (VrSelectRuntime(s_cfg.runtime, s_cfg.runtimePath, 0, manifest0)) VrProbeRuntime(0, manifest0, true);
    VrSummary();
    VrPublish();

    s_phase = "D3D11 devices";
    VrD3d11Devices();
    s_phase = "share test";
    VrShareTest();
    VrVaSampleNow(&s_ps.vaLoaded, "probe: runtime + D3D11 loaded");
    VrVaLog("probe: runtime + D3D11 loaded");
    s_phase = "teardown";
    VrTeardown();

    VrProbePass1(manifest0);
    s_phase = "end";
    VrVaSampleNow(&s_ps.vaAfter, "probe end");
    VrVaLog("probe end");
    s_ps.state = s_rt[0].created ? VRP_DONE : VRP_FAILED;
    s_ps.endTick = GetTickCount();
    VrPublish();
    VrDoneLine();
}

// Safety net: an exception that escaped a step frame. Runtime and D3D11 objects are left as they are.
static void VrProbeNet(DWORD code) {
    VrLog("vr-xr: probe FAILED: exception 0x%08X in %s (runtime and D3D11 objects left alive)", (unsigned)code, s_phase);
    VrShareRelease();
    s_ps.state = VRP_FAILED;
    s_ps.endTick = GetTickCount();
    _snprintf_s(s_ps.error, sizeof(s_ps.error), _TRUNCATE, "exception 0x%08X in %s", (unsigned)code, s_phase);
    VrPublish();
}

static DWORD WINAPI VrProbeThread(LPVOID) {
    DWORD code = 0;
    bool hit = false;
    __try {
        VrProbeRun();
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    if (hit) VrProbeNet(code);
    InterlockedExchange(&s_running, 0);
    return 0;
}

// ============================================================================================
// B1 public entry points (any thread)
// ============================================================================================
bool VrXrStartProbe(const char* why, char* err, size_t cap) {
    if (err && cap) err[0] = 0;
    if (!g_vr.cfg.enabled) { VrStr(err, cap, "[VR] Enabled=0"); return false; }
    if (InterlockedCompareExchange(&s_running, 1, 0) != 0) { VrStr(err, cap, "a probe is running"); return false; }
    if (s_owner != VRXO_NONE) { // the session sets s_owner before it reads s_running: the two never overlap
        InterlockedExchange(&s_running, 0);
        VrStr(err, cap, "a VR session is starting, running or ending");
        return false;
    }
    VrStr(s_why, sizeof(s_why), why ? why : "");
    DWORD tid = 0;
    HANDLE t = CreateThread(NULL, 256 * 1024, VrProbeThread, NULL, 0, &tid);
    if (!t) {
        const DWORD e = GetLastError();
        InterlockedExchange(&s_running, 0);
        if (err && cap) _snprintf_s(err, cap, _TRUNCATE, "CreateThread failed (%u)", (unsigned)e);
        return false;
    }
    SetThreadPriority(t, THREAD_PRIORITY_BELOW_NORMAL);
    CloseHandle(t);
    return true;
}

bool VrXrProbeRunning() { return s_running != 0; }

// ============================================================================================
// Session: helpers. Every function below touches s_ses / s_xs only on the thread that owns the session (s_owner).
// ============================================================================================
static void VrSesPublish() {
    VrLock();
    g_vr.xr = s_xs;
    VrUnlock();
    s_ses.dirty = false;
}

static void VrSesStage(const char* stage) { VrStr(s_xs.stage, sizeof(s_xs.stage), stage); }

static const char* VrSesStateName(int s) {
    switch (s) {
    case XR_SESSION_STATE_IDLE: return "idle";
    case XR_SESSION_STATE_READY: return "ready";
    case XR_SESSION_STATE_SYNCHRONIZED: return "synchronized";
    case XR_SESSION_STATE_VISIBLE: return "visible";
    case XR_SESSION_STATE_FOCUSED: return "focused";
    case XR_SESSION_STATE_STOPPING: return "stopping";
    case XR_SESSION_STATE_LOSS_PENDING: return "loss_pending";
    case XR_SESSION_STATE_EXITING: return "exiting";
    default: return "unknown";
    }
}

// "<name> (<n>)" through xrResultToString when the session's instance offers it, else the number.
static const char* VrSesRes(XrResult r, char* buf, size_t cap) {
    char name[XR_MAX_RESULT_STRING_SIZE];
    name[0] = 0;
    const VrXrRt* rt = &s_ses.rt;
    if (rt->resultToString && rt->inst != XR_NULL_HANDLE && XR_SUCCEEDED(rt->resultToString(rt->inst, r, name)) && name[0]) {
        name[XR_MAX_RESULT_STRING_SIZE - 1] = 0;
        _snprintf_s(buf, cap, _TRUNCATE, "%s (%d)", name, (int)r);
    } else {
        _snprintf_s(buf, cap, _TRUNCATE, "%d", (int)r);
    }
    return buf;
}

static bool VrSesIsLoss(XrResult r) {
    return r == XR_ERROR_SESSION_LOST || r == XR_ERROR_INSTANCE_LOST || r == XR_SESSION_LOSS_PENDING;
}

// A loss answer (*_LOST, SESSION_LOSS_PENDING) of any call: the next VrXrPoll tears the session down (lost).
static void VrSesNote(XrResult r, const char* call) {
    if (!VrSesIsLoss(r) || s_ses.loss) return;
    char res[96];
    s_ses.loss = true;
    _snprintf_s(s_ses.lossWhy, sizeof(s_ses.lossWhy), _TRUNCATE, "%s -> %s", call, VrSesRes(r, res, sizeof(res)));
    VrLog("vr-xr: %s: the session is lost", s_ses.lossWhy);
}

// A failed frame-loop call: counted, the first kFrameErrLog logged, the loss rule; kFrameErrRow failures with no clean
// frame between them (xrWaitFrame .. xrEndFrame without a failed call) end the session at the next VrXrPoll.
static void VrSesFrameErr(const char* call, XrResult r) {
    char res[96];
    VrSesRes(r, res, sizeof(res));
    s_xs.frameErrors++;
    s_ses.errRow++;
    s_ses.frameErr = true;
    s_ses.dirty = true;
    if (s_ses.frameErrLogged < kFrameErrLog) {
        s_ses.frameErrLogged++;
        VrLog("vr-xr: %s -> %s", call, res);
    }
    VrSesNote(r, call);
    if (s_ses.errRow >= kFrameErrRow && !s_ses.failNext) {
        s_ses.failNext = true;
        _snprintf_s(s_ses.failWhy, sizeof(s_ses.failWhy), _TRUNCATE,
                    "%u failed frame calls without a clean frame (last: %s -> %s)", s_ses.errRow, call, res);
    }
}

static LONGLONG VrQpc() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

static double VrQpcMs(LONGLONG a, LONGLONG b) {
    return s_qpf.QuadPart ? (double)(b - a) * 1000.0 / (double)s_qpf.QuadPart : 0.0;
}

static void VrSesSum(int k, double v) {
    s_ses.w1.v[k] += v;
    s_ses.w1.n[k]++;
    s_ses.w10.v[k] += v;
    s_ses.w10.n[k]++;
}

static float VrSumAvg(const VrSesSums* w, int k, float none) { return w->n[k] ? (float)(w->v[k] / w->n[k]) : none; }

static float VrSumHz(const VrSesSums* w) {
    return (w->n[VRSUM_PERIOD] && w->v[VRSUM_PERIOD] > 0.0) ? (float)(1e9 * w->n[VRSUM_PERIOD] / w->v[VRSUM_PERIOD]) : 0.0f;
}

// A fault inside a session call (bring-up / teardown step guards): no further session call in this run.
static void VrSesFaultNote(const char* what) {
    InterlockedExchange(&s_sesFaulted, 1);
    if (s_xs.faulted) return;
    s_xs.faulted = true;
    VrStr(s_xs.why, sizeof(s_xs.why), what);
}

// Bring-up / teardown threads: one runtime step under VrXrGuard (the session's pass record keeps the fault).
static bool VrSesRtStep(VrXrCtx* c, VrXrStep fn) {
    const bool before = c->p->faulted;
    const bool ok = VrXrGuard(c, fn);
    if (!before && c->p->faulted) VrSesFaultNote(c->p->error);
    return ok;
}

// Bring-up / teardown threads: one D3D11 step under the session's D3D11 guard.
static bool VrSesD11(VrD11Step fn, void* ctx) {
    const bool before = s_ses.d11Faulted;
    const bool ok = VrD11GuardEx(fn, ctx, &s_ses.d11Faulted, s_ses.d11Why, sizeof(s_ses.d11Why));
    if (!before && s_ses.d11Faulted) VrSesFaultNote(s_ses.d11Why);
    return ok;
}

// The PRIMARY_STEREO views of s_ses.pass -> the status: the larger of the views, viewSerial + 1.
static void VrSesViewsToStatus() {
    const VrProbePass* p = &s_ses.pass;
    UINT rw = 0, rh = 0, mw = 0, mh = 0;
    for (int i = 0; i < p->nViews && i < VRVIEW_N; i++) {
        if (p->views[i].recW > rw) rw = p->views[i].recW;
        if (p->views[i].recH > rh) rh = p->views[i].recH;
        if (p->views[i].maxW > mw) mw = p->views[i].maxW;
        if (p->views[i].maxH > mh) mh = p->views[i].maxH;
    }
    s_xs.recW = rw;
    s_xs.recH = rh;
    s_xs.maxW = mw;
    s_xs.maxH = mh;
    s_xs.sizeKnown = rw > 0 && rh > 0;
    s_xs.viewSerial++;
    s_ses.dirty = true;
}

// ============================================================================================
// Session: steps of the bring-up and teardown threads (VrXrStep / VrD11Step shapes, run under the step guards)
// ============================================================================================
static bool VrStepSesFns(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    VrSesFns* f = &s_ses.fn;
    struct Fn { const char* name; PFN_xrVoidFunction* out; };
    const Fn fns[] = {
        {"xrEnumerateEnvironmentBlendModes", (PFN_xrVoidFunction*)&f->enumBlend},
        {"xrCreateSession", (PFN_xrVoidFunction*)&f->createSession},
        {"xrDestroySession", (PFN_xrVoidFunction*)&f->destroySession},
        {"xrBeginSession", (PFN_xrVoidFunction*)&f->beginSession},
        {"xrEndSession", (PFN_xrVoidFunction*)&f->endSession},
        {"xrRequestExitSession", (PFN_xrVoidFunction*)&f->requestExit},
        {"xrPollEvent", (PFN_xrVoidFunction*)&f->pollEvent},
        {"xrCreateReferenceSpace", (PFN_xrVoidFunction*)&f->createSpace},
        {"xrDestroySpace", (PFN_xrVoidFunction*)&f->destroySpace},
        {"xrEnumerateSwapchainFormats", (PFN_xrVoidFunction*)&f->enumFormats},
        {"xrCreateSwapchain", (PFN_xrVoidFunction*)&f->createSwapchain},
        {"xrDestroySwapchain", (PFN_xrVoidFunction*)&f->destroySwapchain},
        {"xrEnumerateSwapchainImages", (PFN_xrVoidFunction*)&f->enumImages},
        {"xrAcquireSwapchainImage", (PFN_xrVoidFunction*)&f->acquireImage},
        {"xrWaitSwapchainImage", (PFN_xrVoidFunction*)&f->waitImage},
        {"xrReleaseSwapchainImage", (PFN_xrVoidFunction*)&f->releaseImage},
        {"xrWaitFrame", (PFN_xrVoidFunction*)&f->waitFrame},
        {"xrBeginFrame", (PFN_xrVoidFunction*)&f->beginFrame},
        {"xrEndFrame", (PFN_xrVoidFunction*)&f->endFrame},
        {"xrLocateViews", (PFN_xrVoidFunction*)&f->locateViews},
    };
    *step = "xrGetInstanceProcAddr";
    for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) {
        if (!VrGipa(rt, rt->inst, fns[i].name, fns[i].out)) return VrFail(c->idx, "the runtime does not provide %s", fns[i].name);
    }
    if (!rt->d3d11On || !rt->getD3d11Req)
        return VrFail(c->idx, "the runtime does not provide xrGetD3D11GraphicsRequirementsKHR");
    if (rt->perfOn &&
        !VrGipa(rt, rt->inst, "xrConvertTimeToWin32PerformanceCounterKHR", (PFN_xrVoidFunction*)&f->timeToQpc)) {
        rt->perfOn = false;
        VrLog("vr-xr: xrConvertTimeToWin32PerformanceCounterKHR not provided by the runtime: no latency figure");
    }
    if (!VrGipa(rt, rt->inst, "xrEnumerateReferenceSpaces", (PFN_xrVoidFunction*)&f->enumSpaces))
        VrLog("vr-xr: xrEnumerateReferenceSpaces not provided by the runtime: LOCAL only");
    if (!VrGipa(rt, rt->inst, "xrLocateSpace", (PFN_xrVoidFunction*)&f->locateSpace))
        VrLog("vr-xr: xrLocateSpace not provided by the runtime: no level check");
    return true;
}

// sysWait of the session: publishes the wait, then sleeps kHmdRetryMs in 100 ms slices. false = cancelled.
static bool VrSesSysWait(VrXrCtx*, int tryNo) {
    if (tryNo == 1)
        VrLog("vr-xr: waiting for the headset (no HMD): xrGetSystem every %u s until a headset answers or Exit VR",
              (unsigned)(kHmdRetryMs / 1000));
    s_xs.hmdWait = true;
    s_xs.hmdTries = (UINT)tryNo;
    VrSesStage("waiting for the headset");
    VrSesPublish();
    for (DWORD w = 0; w < kHmdRetryMs; w += 100) {
        if (s_cancel) return false;
        Sleep(100);
    }
    return !s_cancel;
}

static bool VrStepSesCreate(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    XrGraphicsBindingD3D11KHR gb;
    memset(&gb, 0, sizeof(gb));
    gb.type = XR_TYPE_GRAPHICS_BINDING_D3D11_KHR;
    gb.device = s_ses.d11.dev;
    XrSessionCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.type = XR_TYPE_SESSION_CREATE_INFO;
    ci.next = &gb;
    ci.systemId = rt->sys;
    XrSession s = XR_NULL_HANDLE;
    *step = "xrCreateSession";
    const XrResult r = s_ses.fn.createSession(rt->inst, &ci, &s);
    c->p->lastResult = (int)r;
    char res[96];
    VrXrRes(c, r, res, sizeof(res));
    VrLog("vr-xr: xrCreateSession -> %s", res);
    if (XR_FAILED(r) || s == XR_NULL_HANDLE) return VrFail(c->idx, "xrCreateSession -> %s", res);
    s_ses.session = s;
    return true;
}

static const char* VrSpaceName(int kind) { return kind == VRXS_STAGE ? "STAGE" : "LOCAL"; }

// The app space's status fields (why: printf-style; problem = the image may be tilted: the status line is red).
static void VrSesSpaceWhy(bool problem, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(s_xs.spaceWhy, sizeof(s_xs.spaceWhy), _TRUNCATE, fmt, ap);
    va_end(ap);
    s_xs.spaceProblem = problem;
    s_ses.dirty = true;
}

// A reference space with an identity pose in it (XR_NULL_HANDLE when the runtime refuses it).
static XrSpace VrSesMakeSpace(VrXrCtx* c, XrReferenceSpaceType type, const char** step, XrResult* res) {
    XrReferenceSpaceCreateInfo si;
    memset(&si, 0, sizeof(si));
    si.type = XR_TYPE_REFERENCE_SPACE_CREATE_INFO;
    si.referenceSpaceType = type;
    si.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace sp = XR_NULL_HANDLE;
    *step = "xrCreateReferenceSpace";
    *res = s_ses.fn.createSpace(s_ses.session, &si, &sp);
    c->p->lastResult = (int)*res;
    if (XR_FAILED(*res)) sp = XR_NULL_HANDLE;
    return sp;
}

// The reference space list (log; STAGE listed?), LOCAL (required), STAGE when listed (a failure is logged, not an
// error), the first app space per [VR] Space: local / auto = LOCAL (auto: the level check of the first frame decides),
// stage = STAGE when it exists, else LOCAL with the reason.
static bool VrStepSesSpace(VrXrCtx* c, const char** step) {
    char res[96];
    s_xs.localTiltDeg = -1.0f;
    s_xs.stageListed = false;
    if (s_ses.fn.enumSpaces) {
        XrReferenceSpaceType t[kRefSpaceMax];
        uint32_t n = 0;
        *step = "xrEnumerateReferenceSpaces";
        XrResult r = s_ses.fn.enumSpaces(s_ses.session, 0, &n, NULL);
        if (XR_SUCCEEDED(r) && n > (uint32_t)kRefSpaceMax) { // the two-call idiom gives no partial list
            VrLog("vr-xr: the runtime lists %u reference spaces (more than %d): STAGE treated as not listed", (unsigned)n,
                  kRefSpaceMax);
            n = 0;
        }
        if (XR_SUCCEEDED(r) && n) r = s_ses.fn.enumSpaces(s_ses.session, n, &n, t);
        if (XR_FAILED(r)) {
            n = 0;
            VrLog("vr-xr: xrEnumerateReferenceSpaces -> %s: STAGE treated as not listed", VrXrRes(c, r, res, sizeof(res)));
        }
        if (n > (uint32_t)kRefSpaceMax) n = 0;
        char list[160] = "none";
        size_t k = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (t[i] == XR_REFERENCE_SPACE_TYPE_STAGE) s_xs.stageListed = true;
            const char* nm = t[i] == XR_REFERENCE_SPACE_TYPE_VIEW ? "VIEW" : t[i] == XR_REFERENCE_SPACE_TYPE_LOCAL ? "LOCAL"
                           : t[i] == XR_REFERENCE_SPACE_TYPE_STAGE ? "STAGE" : NULL;
            char num[16];
            if (!nm) { _snprintf_s(num, sizeof(num), _TRUNCATE, "%d", (int)t[i]); nm = num; }
            const int w = _snprintf_s(list + k, sizeof(list) - k, _TRUNCATE, i ? ", %s" : "%s", nm);
            if (w < 0) break;
            k += (size_t)w;
        }
        VrLog("vr-xr: reference spaces: %s", list);
    }
    XrResult r = XR_SUCCESS;
    s_ses.local = VrSesMakeSpace(c, XR_REFERENCE_SPACE_TYPE_LOCAL, step, &r);
    if (s_ses.local == XR_NULL_HANDLE) return VrFail(c->idx, "xrCreateReferenceSpace(LOCAL) -> %s", VrXrRes(c, r, res, sizeof(res)));
    if (s_xs.stageListed) {
        s_ses.stage = VrSesMakeSpace(c, XR_REFERENCE_SPACE_TYPE_STAGE, step, &r);
        if (s_ses.stage == XR_NULL_HANDLE) VrLog("vr-xr: xrCreateReferenceSpace(STAGE) -> %s: LOCAL only", VrXrRes(c, r, res, sizeof(res)));
    }
    s_xs.stageOk = s_ses.stage != XR_NULL_HANDLE;
    s_ses.view = VrSesMakeSpace(c, XR_REFERENCE_SPACE_TYPE_VIEW, step, &r);
    s_xs.viewOk = s_ses.view != XR_NULL_HANDLE;
    if (!s_xs.viewOk) {
        _snprintf_s(s_xs.viewWhy, sizeof(s_xs.viewWhy), _TRUNCATE, "xrCreateReferenceSpace(VIEW) -> %s: HudLock=head acts as world",
                    VrXrRes(c, r, res, sizeof(res)));
        VrLog("vr-xr: %s", s_xs.viewWhy);
    }
    const bool canCheck = s_xs.stageOk && s_ses.fn.locateSpace;
    const UINT want = s_ses.cfg.space;
    s_ses.app = s_ses.local;
    s_xs.space = VRXS_LOCAL;
    if (want == VRSP_STAGE && s_xs.stageOk) {
        s_ses.app = s_ses.stage;
        s_xs.space = VRXS_STAGE;
        VrSesSpaceWhy(false, "Space=stage");
    } else if (want == VRSP_STAGE) {
        VrSesSpaceWhy(true, "Space=stage, but the runtime %s STAGE: LOCAL", s_xs.stageListed ? "did not create" : "does not list");
    } else if (want == VRSP_LOCAL) {
        VrSesSpaceWhy(false, "Space=local");
    } else if (canCheck) {
        VrSesSpaceWhy(false, "Space=auto: LOCAL until the level check");
    } else {
        VrSesSpaceWhy(false, "Space=auto: no level check (%s): LOCAL",
                      !s_xs.stageListed ? "STAGE not listed" : !s_xs.stageOk ? "STAGE not created" : "no xrLocateSpace");
    }
    VrLog("vr-xr: app space %s (%s)%s", VrSpaceName(s_xs.space), s_xs.spaceWhy, s_xs.spaceProblem ? ": the image may be tilted" : "");
    return true;
}

// OPAQUE when listed, else the first mode the runtime lists.
static bool VrStepSesBlend(VrXrCtx* c, const char** step) {
    VrXrRt* rt = c->rt;
    XrEnvironmentBlendMode m[16];
    uint32_t n = 0;
    char res[96];
    *step = "xrEnumerateEnvironmentBlendModes";
    XrResult r = s_ses.fn.enumBlend(rt->inst, rt->sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, NULL);
    if (XR_SUCCEEDED(r) && n > 16) return VrFail(c->idx, "the runtime lists %u environment blend modes", (unsigned)n);
    if (XR_SUCCEEDED(r) && n) r = s_ses.fn.enumBlend(rt->inst, rt->sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, m);
    c->p->lastResult = (int)r;
    if (XR_FAILED(r)) return VrFail(c->idx, "xrEnumerateEnvironmentBlendModes -> %s", VrXrRes(c, r, res, sizeof(res)));
    if (!n || n > 16) return VrFail(c->idx, "the runtime lists no environment blend mode");
    s_ses.blend = m[0];
    char list[96] = "";
    size_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (m[i] == XR_ENVIRONMENT_BLEND_MODE_OPAQUE) s_ses.blend = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        const int w = _snprintf_s(list + k, sizeof(list) - k, _TRUNCATE, i ? ", %d" : "%d", (int)m[i]);
        if (w < 0) break;
        k += (size_t)w;
    }
    VrLog("vr-xr: environment blend modes %s -> %d%s", list, (int)s_ses.blend,
          s_ses.blend == XR_ENVIRONMENT_BLEND_MODE_OPAQUE ? " (opaque)" : " (not opaque: the first listed)");
    return true;
}

static int64_t s_fmtBuf[kFmtMax];         // bring-up thread: the runtime's swapchain formats

// B8G8R8A8 sRGB when listed, else B8G8R8A8 linear (warning), else refused: the copy needs the eye texture's type group.
static bool VrStepSesFormats(VrXrCtx* c, const char** step) {
    uint32_t n = 0;
    char res[96];
    *step = "xrEnumerateSwapchainFormats";
    XrResult r = s_ses.fn.enumFormats(s_ses.session, 0, &n, NULL);
    if (XR_SUCCEEDED(r) && n > kFmtMax) return VrFail(c->idx, "the runtime lists %u swapchain formats", (unsigned)n);
    if (XR_SUCCEEDED(r) && n) r = s_ses.fn.enumFormats(s_ses.session, n, &n, s_fmtBuf);
    c->p->lastResult = (int)r;
    if (XR_FAILED(r)) return VrFail(c->idx, "xrEnumerateSwapchainFormats -> %s", VrXrRes(c, r, res, sizeof(res)));
    if (n > kFmtMax) n = kFmtMax;
    char list[400] = "none";
    size_t k = 0;
    bool srgb = false, lin = false;
    s_xs.nFormats = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (s_fmtBuf[i] == (int64_t)kDxgiB8G8R8A8Srgb) srgb = true;
        if (s_fmtBuf[i] == (int64_t)kDxgiB8G8R8A8) lin = true;
        if (s_xs.nFormats < VRXF_N) s_xs.formats[s_xs.nFormats++] = s_fmtBuf[i];
        const int w = _snprintf_s(list + k, sizeof(list) - k, _TRUNCATE, i ? ", %lld" : "%lld", (long long)s_fmtBuf[i]);
        if (w < 0) break;
        k += (size_t)w;
    }
    if (srgb) {
        s_ses.format = kDxgiB8G8R8A8Srgb;
    } else if (lin) {
        s_ses.format = kDxgiB8G8R8A8;
        VrLog("vr-xr: linear format: the runtime reads the gamma-encoded pixels as linear (brighter image)");
    } else {
        return VrFail(c->idx, "no B8G8R8A8 swapchain format (the copy needs the eye texture's type group; listed: %s)", list);
    }
    s_xs.format = s_ses.format;
    s_xs.srgb = srgb;
    s_xs.blendMode = (UINT)s_ses.blend;
    VrLog("vr-xr: session created (blend %d, formats %s, chosen %lld %s)", (int)s_ses.blend, list, s_ses.format,
          srgb ? "sRGB" : "linear");
    return true;
}

// The copy fence query on the session's D3D11 device.
static bool VrStepSesQuery(void*, const char** step) {
    D3D11_QUERY_DESC qd;
    memset(&qd, 0, sizeof(qd));
    qd.Query = D3D11_QUERY_EVENT;
    *step = "ID3D11Device::CreateQuery";
    const HRESULT hr = s_ses.d11.dev->CreateQuery(&qd, &s_ses.copyQ);
    if (FAILED(hr) || !s_ses.copyQ) {
        s_ses.copyQ = NULL;
        VrD11Why(&s_ses.d11, "CreateQuery(EVENT) failed 0x%08X", (unsigned)hr);
        return false;
    }
    return true;
}

static bool VrStepSesFreeShared(void*, const char** step) {
    *step = "ID3D11Texture2D::Release (eye texture)";
    if (s_ses.shared) { s_ses.shared->Release(); s_ses.shared = NULL; }
    *step = "ID3D11Texture2D::Release (HUD target)";
    if (s_ses.hud.shared) { s_ses.hud.shared->Release(); s_ses.hud.shared = NULL; }
    return true;
}

// Swapchains, the reference spaces and the session (the swapchain images belong to the runtime: no Release).
static bool VrStepSesDestroy(VrXrCtx* c, const char** step) {
    const VrSesFns* f = &s_ses.fn;
    int nsc = 0;
    for (int i = 0; i < 2; i++) {
        if (s_ses.sc[i] != XR_NULL_HANDLE && f->destroySwapchain) {
            *step = "xrDestroySwapchain";
            f->destroySwapchain(s_ses.sc[i]);
            nsc++;
        }
        s_ses.sc[i] = XR_NULL_HANDLE;
    }
    if (s_ses.hud.sc != XR_NULL_HANDLE && f->destroySwapchain) {
        *step = "xrDestroySwapchain (HUD)";
        f->destroySwapchain(s_ses.hud.sc);
        nsc++;
    }
    s_ses.hud.sc = XR_NULL_HANDLE;
    s_ses.hud.released = false;
    XrSpace* spaces[3] = {&s_ses.view, &s_ses.stage, &s_ses.local};
    int nsp = 0;
    for (int i = 0; i < 3; i++) {
        if (*spaces[i] != XR_NULL_HANDLE && f->destroySpace) {
            *step = "xrDestroySpace";
            f->destroySpace(*spaces[i]);
            nsp++;
        }
        *spaces[i] = XR_NULL_HANDLE;
    }
    s_ses.app = s_ses.frameSpace = s_ses.lastSpace = XR_NULL_HANDLE;
    if (s_ses.session == XR_NULL_HANDLE || !f->destroySession) return true;
    *step = "xrDestroySession";
    const XrResult r = f->destroySession(s_ses.session);
    s_ses.session = XR_NULL_HANDLE;
    char res[96];
    VrLog("vr-xr: %d swapchains, %d reference spaces and the session destroyed (xrDestroySession -> %s)", nsc, nsp,
          VrXrRes(c, r, res, sizeof(res)));
    return true;
}

static bool VrStepSesFreeD11(void*, const char** step) {
    *step = "ID3D11Query::Release";
    if (s_ses.copyQ) { s_ses.copyQ->Release(); s_ses.copyQ = NULL; }
    VrStepD11Free(&s_ses.d11, step);
    return VrStepFactoryFree(&s_ses.factory, step);
}

// Every session object, in this order: the opened eye texture; swapchains, space, session; the instance; the copy
// query, the context, the device, the adapter, the factory. Each part under its guard (after a fault in the runtime /
// D3D11 those calls stop and the objects stay alive). The runtime DLL stays loaded.
static void VrSesDestroyAll() {
    VrXrCtx c;
    VrXrCtxInit(&c, kSesPass);
    VrSesD11(VrStepSesFreeShared, NULL);
    VrSesRtStep(&c, VrStepSesDestroy);
    VrSesRtStep(&c, VrStepDestroy);
    VrSesD11(VrStepSesFreeD11, NULL);
}

// The end of a teardown (teardown thread, or the device thread): phase OFF, or FAILED after a loss / error / fault; the
// status published, the log line, s_ses cleared, s_owner NONE (the last access).
static void VrSesFinish() {
    const DWORD ms = GetTickCount() - s_ses.tdStart;
    const bool fail = s_ses.tdFail || s_xs.faulted || s_xs.lost;
    s_xs.phase = fail ? VRXP_FAILED : VRXP_OFF;
    s_xs.running = false;
    s_xs.readyHeld = false;
    VrSesStage("ended");
    VrSesPublish();
    VrLog("vr-xr: session ended (%s) in %u ms%s", s_xs.why, (unsigned)ms,
          s_xs.faulted ? " (faulted: objects left alive)" : "");
    VrVaLog("session end");
    memset(&s_ses, 0, sizeof(s_ses));
    InterlockedExchange(&s_owner, VRXO_NONE);
}

static DWORD WINAPI VrTeardownThread(LPVOID) {
    DWORD code = 0;
    bool hit = false;
    __try {
        VrSesDestroyAll();
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    if (hit) {
        char w[96];
        _snprintf_s(w, sizeof(w), _TRUNCATE, "exception 0x%08X in the teardown", (unsigned)code);
        VrSesFaultNote(w);
    }
    VrSesFinish();
    return 0;
}

// ============================================================================================
// Session: bring-up thread (owner BRINGUP)
// ============================================================================================
// A failed step: what the bring-up made is released (left alive after a fault), phase FAILED. Returns false.
static bool VrBringupFail(const char* fmt, ...) {
    char why[160];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(why, sizeof(why), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (!s_xs.faulted) {
        VrStr(s_xs.why, sizeof(s_xs.why), why);
        VrSesDestroyAll();
    }
    s_xs.phase = VRXP_FAILED;
    s_xs.hmdWait = false;
    VrSesPublish();
    VrLog("vr-xr: session bring-up FAILED at \"%s\": %s%s", s_xs.stage, s_xs.why,
          s_xs.faulted ? " (faulted: objects left alive)" : "");
    return false;
}

// Exit VR during the bring-up: what the bring-up made is released (left alive after a fault), phase OFF. Returns false.
static bool VrBringupCancel() {
    if (!s_xs.faulted) {
        char why[160];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "cancelled (%s)", s_cancelWhy[0] ? s_cancelWhy : "Exit VR");
        VrStr(s_xs.why, sizeof(s_xs.why), why);
        VrSesDestroyAll();
    }
    s_xs.phase = s_xs.faulted ? VRXP_FAILED : VRXP_OFF;
    s_xs.hmdWait = false;
    VrSesPublish();
    VrLog("vr-xr: session bring-up cancelled at \"%s\" (%s)", s_xs.stage, s_xs.why);
    return false;
}

// The bring-up steps. true = the session waits for the device thread (s_owner READY, the last access of this thread).
static bool VrBringupRun() {
    VrXrCtx c;
    VrXrCtxInit(&c, kSesPass);
    c.wantD3D11 = true;
    c.wantViewsChange = s_ses.cfg.followRuntimeRes != 0;
    c.wantPerfCounter = true;
    VrProbePass* p = &s_ses.pass;
    VrXrRt* rt = &s_ses.rt;

    // 1. runtime: manifest, library, negotiation
    VrSesStage("runtime");
    VrSesPublish();
    wchar_t manifestW[kPathCap], libW[kPathCap];
    manifestW[0] = libW[0] = 0;
    const bool sel = VrSelectRuntime(s_ses.cfg.runtime, s_ses.cfg.runtimePath, kSesPass, manifestW);
    s_xs.sel = p->sel;
    VrStr(s_xs.selWhy, sizeof(s_xs.selWhy), p->why);
    VrStr(s_xs.manifest, sizeof(s_xs.manifest), p->manifest);
    if (!sel) return VrBringupFail("runtime: %s", p->error);
    DWORD flags = 0;
    char neg[128];
    if (!VrReadManifest(kSesPass, manifestW, libW, &flags, neg, sizeof(neg))) return VrBringupFail("runtime: %s", p->error);
    VrStr(s_xs.library, sizeof(s_xs.library), p->library);
    VrSesPublish();
    if (s_cancel) return VrBringupCancel();
    c.lib = libW;
    c.loadFlags = flags;
    c.negName = neg;
    VrSesStage("negotiate");
    if (!VrSesRtStep(&c, VrStepNegotiate)) return VrBringupFail("runtime: %s", p->error);

    // 2. extensions, instance; 3. entry points, instance properties
    VrSesStage("extensions");
    if (!VrSesRtStep(&c, VrStepExtensions)) return VrBringupFail("runtime: %s", p->error);
    if (!p->hasD3D11) return VrBringupFail("the runtime offers no XR_KHR_D3D11_enable");
    VrSesStage("instance");
    VrSesPublish();
    if (!VrSesRtStep(&c, VrStepCreateInstance)) return VrBringupFail("runtime: %s", p->error);
    if (!VrSesRtStep(&c, VrStepInstanceFns) || !VrSesRtStep(&c, VrStepSesFns)) return VrBringupFail("runtime: %s", p->error);
    VrSesRtStep(&c, VrStepInstanceProps);
    VrStr(s_xs.runtimeName, sizeof(s_xs.runtimeName), p->runtimeName);
    s_xs.runtimeVersion = p->runtimeVersion;
    s_xs.apiVersion = p->instanceApiVersion;
    s_xs.extViewsChange = rt->viewsChangeOn;
    s_xs.extPerfCounter = rt->perfOn;
    char api[32];
    VrVersionText(p->instanceApiVersion, api, sizeof(api));
    VrLog("vr-xr: session instance: api %s, XR_EXT_view_configuration_views_change %s%s, "
          "XR_KHR_win32_convert_performance_counter_time %s",
          api, rt->viewsChangeOn ? "on" : "off", (!c.wantViewsChange && p->hasViewsChange) ? " (FollowRuntimeResolution=0)" : "",
          rt->perfOn ? "on" : "off");
    VrSesPublish();
    if (s_cancel) return VrBringupCancel();

    // 4. system (waits for the headset); 5. system properties and views, published at once
    VrSesStage("system");
    VrSesPublish();
    c.sysWait = VrSesSysWait;
    const bool sys = VrSesRtStep(&c, VrStepSystem);
    c.sysWait = NULL;
    s_xs.hmdWait = false;
    if (s_cancel) return VrBringupCancel();
    if (!sys) return VrBringupFail("%s", p->error[0] ? p->error : "xrGetSystem failed");
    VrSesStage("views");
    if (!VrSesRtStep(&c, VrStepSystemProps)) return VrBringupFail("xrGetSystemProperties failed");
    VrStr(s_xs.systemName, sizeof(s_xs.systemName), p->systemName);
    s_xs.maxSwapW = p->maxSwapW;
    s_xs.maxSwapH = p->maxSwapH;
    s_xs.maxLayers = p->maxLayers;
    s_xs.posTracking = p->posTracking;
    if (!VrSesRtStep(&c, VrStepViews) || p->nViews < 2) return VrBringupFail("the PRIMARY_STEREO views are not readable");
    VrSesViewsToStatus();
    VrSesPublish();
    if (s_cancel) return VrBringupCancel();

    // 6. D3D11 requirements: one adapter for the game and the headset
    VrSesStage("D3D11 requirements");
    VrSesPublish();
    if (!VrSesRtStep(&c, VrStepD3d11Req)) return VrBringupFail("xrGetD3D11GraphicsRequirementsKHR failed");
    s_xs.minLevel = p->reqMinFeatureLevel;
    if (!s_ses.d9.luidOk)
        return VrBringupFail("the game's GPU LUID is unknown: the shared eye texture needs the headset's GPU (LUID %08X:%08X)",
                             (unsigned)p->reqLuid.HighPart, (unsigned)p->reqLuid.LowPart);
    if (!p->luidMatch)
        return VrBringupFail("the headset's GPU (LUID %08X:%08X) is not the game's GPU (LUID %08X:%08X): the shared eye texture "
                             "needs one adapter",
                             (unsigned)p->reqLuid.HighPart, (unsigned)p->reqLuid.LowPart, (unsigned)s_ses.d9.luid.HighPart,
                             (unsigned)s_ses.d9.luid.LowPart);
    if (s_cancel) return VrBringupCancel();

    // 7. D3D11 device on that adapter + the copy fence query
    VrSesStage("D3D11 device");
    VrSesPublish();
    VrD11Ctx dc = {&s_ses.d9.luid, p->reqMinFeatureLevel ? p->reqMinFeatureLevel : (UINT)D3D_FEATURE_LEVEL_10_0, &s_ses.d11,
                   "session device", &s_ses.factory};
    if (!VrSesD11(VrStepD11Create, &dc)) return VrBringupFail("D3D11 device: %s", s_ses.d11Faulted ? s_ses.d11Why : s_ses.d11.why);
    s_xs.luid = s_ses.d11.luid;
    s_xs.d3d11Level = s_ses.d11.level;
    VrStr(s_xs.d3d11Adapter, sizeof(s_xs.d3d11Adapter), s_ses.d11.desc);
    if (!VrSesD11(VrStepSesQuery, NULL)) return VrBringupFail("D3D11 device: %s", s_ses.d11Faulted ? s_ses.d11Why : s_ses.d11.why);
    if (s_cancel) return VrBringupCancel();

    // 8. session, reference spaces, blend mode, swapchain format
    VrSesStage("session");
    VrSesPublish();
    if (!VrSesRtStep(&c, VrStepSesCreate)) return VrBringupFail("%s", p->error);
    VrSesStage("space");
    if (!VrSesRtStep(&c, VrStepSesSpace)) return VrBringupFail("%s", p->error);
    VrSesStage("blend mode");
    if (!VrSesRtStep(&c, VrStepSesBlend)) return VrBringupFail("%s", p->error);
    VrSesStage("swapchain format");
    if (!VrSesRtStep(&c, VrStepSesFormats)) return VrBringupFail("%s", p->error);

    // 9. ready for the device thread
    VrVaLog("session");
    VrSesStage("ready");
    VrSesPublish();
    if (s_cancel) return VrBringupCancel();
    VrLog("vr-xr: session ready after %u ms: waiting for the game thread", (unsigned)(GetTickCount() - s_xs.startTick));
    InterlockedExchange(&s_owner, VRXO_READY);
    return true;
}

static DWORD WINAPI VrBringupThread(LPVOID) {
    DWORD code = 0;
    bool hit = false, handed = false;
    __try {
        handed = VrBringupRun();
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    if (hit) { // an exception outside the step guards: every object stays alive
        InterlockedExchange(&s_sesFaulted, 1);
        s_xs.faulted = true;
        _snprintf_s(s_xs.why, sizeof(s_xs.why), _TRUNCATE, "exception 0x%08X in the bring-up (%s)", (unsigned)code, s_xs.stage);
        s_xs.phase = VRXP_FAILED;
        s_xs.hmdWait = false;
        VrSesPublish();
        VrLog("vr-xr: session bring-up FAILED: %s (objects left alive)", s_xs.why);
    }
    if (!handed) InterlockedExchange(&s_owner, VRXO_NONE);
    return 0;
}

// ============================================================================================
// Session: the device thread's guard. One per entry point: the runtime and D3D11 see x87 control word 0x027F (every
// exception masked, 53-bit precision, round to nearest) and MXCSR 0x1F80; the game's values come back afterwards.
// ============================================================================================
struct VrFpu { unsigned short cw; unsigned int mxcsr; };

static void VrFpuEnter(VrFpu* s) {
    unsigned short cw = 0, ncw = 0x027F;
    __asm { fnstcw cw }
    s->cw = cw;
    s->mxcsr = _mm_getcsr();
    __asm { fldcw ncw }
    _mm_setcsr(0x1F80);
}

static void VrFpuLeave(const VrFpu* s) {
    unsigned short cw = s->cw;
    __asm { fnclex }
    __asm { fldcw cw }
    _mm_setcsr(s->mxcsr);
}

// An exception inside a device-thread entry point: every session object stays alive, no further session call in this
// run, phase FAILED.
static void VrDevFault(DWORD code, const char* call) {
    InterlockedExchange(&s_sesFaulted, 1);
    VrLog("vr-xr: session faulted in %s (exception 0x%08X): objects left alive, no further session calls", call, (unsigned)code);
    if (s_owner != VRXO_DEVICE) return;
    s_xs.faulted = true;
    _snprintf_s(s_xs.why, sizeof(s_xs.why), _TRUNCATE, "exception 0x%08X in %s", (unsigned)code, call);
    s_xs.phase = VRXP_FAILED;
    s_xs.running = false;
    s_xs.readyHeld = false;
    VrSesStage("faulted");
    VrSesPublish();
    InterlockedExchange(&s_owner, VRXO_NONE);
}

typedef void (*VrDevFn)(void* arg);

// Runs fn on the device thread inside the FPU guard and SEH. false = not run (a fault earlier in this run) or faulted.
static bool VrDevRun(VrDevFn fn, void* arg) {
    if (s_sesFaulted) return false;
    VrFpu f;
    VrFpuEnter(&f);
    DWORD code = 0;
    bool hit = false;
    s_devCall = "session code";
    __try {
        fn(arg);
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        hit = true;
    }
    VrFpuLeave(&f);
    if (hit) VrDevFault(code, s_devCall);
    return !hit;
}

// ============================================================================================
// Session: device thread (owner DEVICE). Every function below runs inside VrDevRun.
// ============================================================================================
// Hands the session to the teardown thread (or releases it here when that thread cannot start). why is copied before
// anything else; nothing in s_ses / s_xs is touched after the hand-over.
static void VrSesTeardown(const char* why, bool lost, bool fail) {
    char res[96];
    if (s_xs.running && s_xs.xrState == XR_SESSION_STATE_STOPPING && s_ses.fn.endSession) {
        s_devCall = "xrEndSession";
        const XrResult r = s_ses.fn.endSession(s_ses.session);
        VrLog("vr-xr: xrEndSession -> %s", VrSesRes(r, res, sizeof(res)));
    }
    VrStr(s_xs.why, sizeof(s_xs.why), why);
    s_xs.running = false;
    s_xs.readyHeld = false;
    if (lost) s_xs.lost = true;
    s_xs.phase = VRXP_TEARDOWN;
    VrSesStage("teardown");
    s_ses.tdFail = fail || lost;
    s_ses.tdStart = GetTickCount();
    s_ses.waited = s_ses.begun = false;
    VrSesPublish();
    VrLog("vr-xr: session teardown (%s)%s", s_xs.why, lost ? ": lost" : "");
    InterlockedExchange(&s_owner, VRXO_TEARDOWN);
    DWORD tid = 0;
    HANDLE t = CreateThread(NULL, 256 * 1024, VrTeardownThread, NULL, 0, &tid);
    if (t) {
        CloseHandle(t);
        return;
    }
    const DWORD e = GetLastError(); // no thread: the session is released on this thread
    VrLog("vr-xr: teardown thread not started (CreateThread error %u): released on the game thread", (unsigned)e);
    VrSesDestroyAll();
    VrSesFinish();
}

// READY / VrXrRequestExit / VrXrShutdown: the device thread takes the session over.
static void VrSesAdopt() {
    InterlockedExchange(&s_owner, VRXO_DEVICE);
    if (!s_qpf.QuadPart) QueryPerformanceFrequency(&s_qpf);
    s_xs.phase = VRXP_SESSION;
    s_xs.handoverTick = GetTickCount();
    s_ses.pubTick = s_ses.logTick = s_xs.handoverTick;
    VrSesStage("session");
    VrSesPublish();
    VrLog("vr-xr: handover after %u ms", (unsigned)(s_xs.handoverTick - s_xs.startTick));
    if (s_cancel) VrSesTeardown(s_cancelWhy[0] ? s_cancelWhy : "Exit VR", false, false);
}

// The level check needs the STAGE space and xrLocateSpace.
static bool VrSesCanCheck() { return s_ses.stage != XR_NULL_HANDLE && s_ses.fn.locateSpace != NULL; }

// A level check at the first frame whose display time is >= after (a check already due keeps the later time).
static void VrSesCheckSchedule(XrTime after) {
    if (!VrSesCanCheck()) return;
    if (!s_ses.checkDue || after > s_ses.checkAfter) s_ses.checkAfter = after;
    s_ses.checkDue = true;
    s_ses.checkWaitLogged = false;
}

// Makes kind (VRXS_*) the app space. A switch drops the held layer (its views belong to the other space) and a pending
// move of it, and counts as an app space change at time (spaceSerial + 1, published at once: gpig_vr_render.cpp
// recentres at the first latch at or after time, which is this frame's).
static void VrSesUseSpace(int kind, XrTime time) {
    const XrSpace sp = kind == VRXS_STAGE ? s_ses.stage : s_ses.local;
    if (sp == XR_NULL_HANDLE || sp == s_ses.app) return;
    const int from = s_xs.space;
    s_ses.app = sp;
    s_xs.space = kind;
    s_xs.spaceSwitches++;
    s_ses.lastValid = false;
    s_ses.spcPending = false;
    s_xs.spaceSerial++;
    s_xs.spaceChangeTime = time;
    VrSesPublish();
    VrLog("vr-xr: app space %s -> %s (serial %u): held layer dropped, the head pose recentres", VrSpaceName(from),
          VrSpaceName(kind), s_xs.spaceSerial);
}

// After xrWaitFrame (time = the frame's display time): LOCAL located in STAGE. The tilt is the angle between LOCAL's +Y
// and STAGE's +Y: up = R(q) (0, 1, 0) = (2 (qx qy - qw qz), 1 - 2 (qx^2 + qz^2), 2 (qy qz + qw qx)) for the orientation q
// of LOCAL in STAGE. Only ORIENTATION_VALID is required: two static spaces may report a valid orientation that is not
// tracked. Without a valid orientation the check stays due (next frame; logged once). The decision: Space=auto ->
// STAGE when the tilt exceeds kLevelTiltDeg, else LOCAL; Space=local / stage keep their space (local with a tilt sets
// spaceProblem).
static void VrSesLevelCheck(XrTime time) {
    XrSpaceLocation loc;
    memset(&loc, 0, sizeof(loc));
    loc.type = XR_TYPE_SPACE_LOCATION;
    s_devCall = "xrLocateSpace";
    const XrResult r = s_ses.fn.locateSpace(s_ses.local, s_ses.stage, time, &loc);
    s_devCall = "session code (level check)";
    VrSesNote(r, "xrLocateSpace"); // a loss answer (SESSION_LOSS_PENDING is a success code) with or without a location
    const XrQuaternionf& q = loc.pose.orientation;
    const double qx = q.x, qy = q.y, qz = q.z, qw = q.w, n2 = qx * qx + qy * qy + qz * qz + qw * qw;
    const bool valid = XR_SUCCEEDED(r) && (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) && n2 > 0.5 && n2 < 2.0;
    if (!valid) {
        if (!s_ses.checkWaitLogged) {
            s_ses.checkWaitLogged = true;
            char res[96];
            if (XR_FAILED(r))
                VrLog("vr-xr: level check: xrLocateSpace(LOCAL in STAGE) -> %s: retried every frame", VrSesRes(r, res, sizeof(res)));
            else
                VrLog("vr-xr: level check: no valid orientation of LOCAL in STAGE yet (flags 0x%X): retried every frame",
                      (unsigned)loc.locationFlags);
            if (s_ses.cfg.space == VRSP_AUTO && !s_xs.levelChecks)
                VrSesSpaceWhy(false, "Space=auto: LOCAL until the level check (LOCAL not located in STAGE yet)");
        }
        return;
    }
    const double ux = 2.0 * (qx * qy - qw * qz) / n2, uy = 1.0 - 2.0 * (qx * qx + qz * qz) / n2, uz = 2.0 * (qy * qz + qw * qx) / n2;
    const double tilt = atan2(sqrt(ux * ux + uz * uz), uy) * (180.0 / 3.14159265358979323846);
    s_ses.checkDue = false;
    s_ses.checkWaitLogged = false;
    s_xs.levelChecks++;
    s_xs.localTiltDeg = (float)tilt;
    s_ses.dirty = true;
    const bool tilted = tilt > kLevelTiltDeg;
    const UINT want = s_ses.cfg.space;
    char lvl[64];
    if (tilted) _snprintf_s(lvl, sizeof(lvl), _TRUNCATE, "LOCAL is tilted %.1f deg against STAGE", tilt);
    else _snprintf_s(lvl, sizeof(lvl), _TRUNCATE, "LOCAL is level (%.1f deg against STAGE)", tilt);
    int kind = VRXS_LOCAL;
    if (want == VRSP_LOCAL) {
        VrSesSpaceWhy(tilted, "Space=local; %s", lvl);
    } else if (want == VRSP_STAGE) {
        kind = VRXS_STAGE;
        VrSesSpaceWhy(false, "Space=stage; %s", lvl);
    } else {
        if (tilted) kind = VRXS_STAGE;
        VrSesSpaceWhy(false, "Space=auto; %s", lvl);
    }
    VrLog("vr-xr: level check %u: %s: using %s%s", s_xs.levelChecks, lvl, VrSpaceName(kind),
          s_xs.spaceProblem ? " (Space=local: the image is tilted)" : "");
    VrSesUseSpace(kind, time);
}

static void VrSesBegin() {
    XrSessionBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.type = XR_TYPE_SESSION_BEGIN_INFO;
    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    s_devCall = "xrBeginSession";
    const XrResult r = s_ses.fn.beginSession(s_ses.session, &bi);
    char res[96];
    VrSesRes(r, res, sizeof(res));
    s_ses.dirty = true;
    if (XR_SUCCEEDED(r)) {
        s_xs.running = true;
        s_xs.readyHeld = false;
        s_ses.waited = s_ses.begun = false;
        s_ses.frame = 0;
        s_ses.beginFails = 0;
        s_ses.errRow = 0;
        VrSesCheckSchedule(0); // the first frame of this running stint
        VrLog("vr-xr: xrBeginSession -> %s: running", res);
        VrSesNote(r, "xrBeginSession");
        return;
    }
    s_ses.beginFails++;
    s_ses.beginRetryTick = GetTickCount();
    s_xs.readyHeld = r != XR_ERROR_SESSION_NOT_READY && r != XR_ERROR_SESSION_RUNNING; // else wait for the next READY
    if (s_ses.beginFails <= 3) VrLog("vr-xr: xrBeginSession -> %s%s", res, s_xs.readyHeld ? " (retried every second)" : "");
    VrSesNote(r, "xrBeginSession");
}

// STOPPING: the frame loop ends (the runtime starts the next running stint with a reset frame state).
static void VrSesEnd() {
    s_xs.readyHeld = false;
    if (!s_xs.running) return;
    s_devCall = "xrEndSession";
    const XrResult r = s_ses.fn.endSession(s_ses.session);
    char res[96];
    s_xs.running = false;
    s_ses.waited = s_ses.begun = false;
    s_ses.dirty = true;
    VrLog("vr-xr: xrEndSession -> %s", VrSesRes(r, res, sizeof(res)));
    VrSesNote(r, "xrEndSession");
}

static void VrSesViewsChanged() {
    VrXrCtx c;
    VrXrCtxInit(&c, kSesPass);
    const char* step = "xrEnumerateViewConfigurationViews";
    s_devCall = step;
    if (!VrStepViews(&c, &step) || s_ses.pass.nViews < 2) {
        VrLog("vr-xr: views changed: the new views are not readable (the eye size stays)");
        return;
    }
    VrSesViewsToStatus();
    VrLog("vr-xr: views changed: recommended %ux%u (max %ux%u), serial %u", s_xs.recW, s_xs.recH, s_xs.maxW, s_xs.maxH,
          s_xs.viewSerial);
}

static void VrSesEvent(const XrEventDataBuffer* ev, bool allowBegin) {
    switch (ev->type) {
    case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED: {
        const XrEventDataSessionStateChanged* e = (const XrEventDataSessionStateChanged*)ev;
        if (e->session != s_ses.session) return;
        s_xs.xrState = (int)e->state;
        if (e->state != XR_SESSION_STATE_READY) s_xs.readyHeld = false;
        s_ses.dirty = true;
        VrLog("vr-xr: session state %s", VrSesStateName((int)e->state));
        switch (e->state) {
        case XR_SESSION_STATE_READY:
            if (allowBegin) {
                VrSesBegin();
            } else {
                s_xs.readyHeld = true;
                VrLog("vr-xr: xrBeginSession waits until the eye size is settled");
            }
            break;
        case XR_SESSION_STATE_STOPPING: VrSesEnd(); break;
        case XR_SESSION_STATE_EXITING:
            VrSesTeardown((s_xs.exitRequested && s_ses.exitWhy[0]) ? s_ses.exitWhy : "the runtime ended the session", false, false);
            break;
        case XR_SESSION_STATE_LOSS_PENDING: VrSesTeardown("the runtime is losing the session (LOSS_PENDING)", true, true); break;
        default: break;
        }
        return;
    }
    case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
        VrSesTeardown("the runtime is going away (INSTANCE_LOSS_PENDING)", true, true);
        return;
    case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING: {
        const XrEventDataReferenceSpaceChangePending* e = (const XrEventDataReferenceSpaceChangePending*)ev;
        if (e->session != s_ses.session) return;
        if (e->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL && e->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE)
            return;
        // either space: LOCAL against STAGE is checked again from the change on
        const int kind = e->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE ? VRXS_STAGE : VRXS_LOCAL;
        VrSesCheckSchedule(e->changeTime);
        s_ses.dirty = true;
        if (kind != s_xs.space) {
            if (kind == VRXS_LOCAL) {
                // LOCAL moves while STAGE is the app space: a system recentre (OpenXR: the leveled head space becomes
                // the new LOCAL). STAGE and the held layer stay where they are; gpig_vr_render.cpp re-takes forward and
                // the origin at the change.
                s_xs.spaceSerial++;
                s_xs.spaceChangeTime = e->changeTime;
                VrLog("vr-xr: the LOCAL space changes at %lld (app space STAGE): the head pose recentres (serial %u%s)",
                      (long long)e->changeTime, s_xs.spaceSerial, VrSesCanCheck() ? "; level check from then on" : "");
                return;
            }
            VrLog("vr-xr: the %s space changes at %lld (not the app space%s)", VrSpaceName(kind), (long long)e->changeTime,
                  VrSesCanCheck() ? "; level check from then on" : "");
            return;
        }
        // the app space: gpig_vr_render.cpp recentres at the change
        s_xs.spaceSerial++;
        s_xs.spaceChangeTime = e->changeTime;
        // the held layer: one change at a time (a second one before the first is crossed: the held views keep their
        // values); the pose is used only as a unit quaternion
        const XrQuaternionf& q = e->poseInPreviousSpace.orientation;
        const double n = (double)q.x * q.x + (double)q.y * q.y + (double)q.z * q.z + (double)q.w * q.w;
        s_ses.spcPoseValid = !s_ses.spcPending && e->poseValid && n > 0.999 && n < 1.001;
        s_ses.spcPending = true;
        s_ses.spcTime = e->changeTime;
        s_ses.spcPose = e->poseInPreviousSpace;
        VrLog("vr-xr: the %s space (the app space) changes at %lld (serial %u, pose %s%s)", VrSpaceName(kind),
              (long long)e->changeTime, s_xs.spaceSerial, s_ses.spcPoseValid ? "known" : "unknown",
              VrSesCanCheck() ? "; level check from then on" : "");
        return;
    }
    case XR_TYPE_EVENT_DATA_VIEW_CONFIGURATION_VIEWS_CHANGED_EXT: {
        const XrEventDataViewConfigurationViewsChangedEXT* e = (const XrEventDataViewConfigurationViewsChangedEXT*)ev;
        if (e->viewConfigurationType == XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO) VrSesViewsChanged();
        return;
    }
    case XR_TYPE_EVENT_DATA_EVENTS_LOST: {
        const XrEventDataEventsLost* e = (const XrEventDataEventsLost*)ev;
        const DWORD now = GetTickCount();
        s_xs.eventsLost += e->lostEventCount;
        s_ses.dirty = true;
        VrSesCheckSchedule(0); // a lost event may have been a space change
        if (!s_ses.eventsLostLogTick || now - s_ses.eventsLostLogTick >= 10000) {
            s_ses.eventsLostLogTick = now ? now : 1;
            VrLog("vr-xr: the runtime dropped %u events (%u in this session)%s", (unsigned)e->lostEventCount,
                  (unsigned)s_xs.eventsLost, VrSesCanCheck() ? ": level check at the next frame" : "");
        }
        return;
    }
    case XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED: VrLog("vr-xr: interaction profile changed"); return;
    default:
        if (s_ses.cfg.log >= 2) VrLog("vr-xr: event type %d", (int)ev->type);
        return;
    }
}

static void VrSesEvents(bool allowBegin) {
    for (int i = 0; i < kEventsPerPoll && s_owner == VRXO_DEVICE; i++) {
        XrEventDataBuffer ev;
        ev.type = XR_TYPE_EVENT_DATA_BUFFER;
        ev.next = NULL;
        s_devCall = "xrPollEvent";
        const XrResult r = s_ses.fn.pollEvent(s_ses.rt.inst, &ev);
        if (r == XR_EVENT_UNAVAILABLE) return;
        if (XR_FAILED(r)) {
            VrSesFrameErr("xrPollEvent", r);
            return;
        }
        VrSesEvent(&ev, allowBegin);
    }
}

// Once per second: averages and the D3D11 device check; every 10 s ([VR] Log >= 1) the summary line.
static void VrSesPeriodic(DWORD now) {
    if (now - s_ses.pubTick >= 1000) {
        s_ses.pubTick = now;
        const VrSesSums* w = &s_ses.w1;
        s_xs.hmdHz = VrSumHz(w);
        s_xs.waitMs = VrSumAvg(w, VRSUM_WAIT, 0.0f);
        s_xs.copyFenceMs = VrSumAvg(w, VRSUM_FENCE, 0.0f);
        s_xs.submitMs = VrSumAvg(w, VRSUM_SUBMIT, 0.0f);
        s_xs.predictMs = VrSumAvg(w, VRSUM_PREDICT, -1.0f);
        memset(&s_ses.w1, 0, sizeof(s_ses.w1));
        s_ses.dirty = true;
        if (s_ses.d11.dev) {
            s_devCall = "ID3D11Device::GetDeviceRemovedReason";
            const HRESULT hr = s_ses.d11.dev->GetDeviceRemovedReason();
            if (hr != S_OK) {
                char why[96];
                _snprintf_s(why, sizeof(why), _TRUNCATE, "D3D11 device removed (0x%08X)", (unsigned)hr);
                VrSesTeardown(why, true, true);
                return;
            }
        }
    }
    if (s_ses.cfg.log >= 1 && now - s_ses.logTick >= 10000) {
        s_ses.logTick = now;
        const VrSesSums* w = &s_ses.w10;
        VrLog("vr-xr: 10 s: %.1f Hz, wait %.2f ms, fence %.2f ms, submit %.2f ms, layers new %u held %u none %u, copy fails %u, "
              "image timeouts %u, predicted %.1f ms",
              (double)VrSumHz(w), (double)VrSumAvg(w, VRSUM_WAIT, 0.0f), (double)VrSumAvg(w, VRSUM_FENCE, 0.0f),
              (double)VrSumAvg(w, VRSUM_SUBMIT, 0.0f), (unsigned)(s_xs.layersNew - s_ses.b10New),
              (unsigned)(s_xs.layersHeld - s_ses.b10Held), (unsigned)(s_xs.layersNone - s_ses.b10None),
              (unsigned)(s_xs.copyFails - s_ses.b10CopyFails), (unsigned)(s_xs.imageTimeouts - s_ses.b10ImgTimeouts),
              (double)VrSumAvg(w, VRSUM_PREDICT, -1.0f));
        s_ses.b10New = s_xs.layersNew;
        s_ses.b10Held = s_xs.layersHeld;
        s_ses.b10None = s_xs.layersNone;
        s_ses.b10CopyFails = s_xs.copyFails;
        s_ses.b10ImgTimeouts = s_xs.imageTimeouts;
        memset(&s_ses.w10, 0, sizeof(s_ses.w10));
    }
}

struct VrPollArg { bool allowBegin; bool run; };

static void VrPollBody(void* vp) {
    VrPollArg* a = (VrPollArg*)vp;
    if (s_owner == VRXO_READY) VrSesAdopt();
    if (s_owner != VRXO_DEVICE) return;
    VrSesEvents(a->allowBegin);
    if (s_owner != VRXO_DEVICE) return;
    const DWORD now = GetTickCount();
    if (s_xs.readyHeld && a->allowBegin && (s_ses.beginFails == 0 || now - s_ses.beginRetryTick >= 1000)) VrSesBegin();
    if (s_ses.exitPending && now - s_ses.exitTick >= kExitTimeoutMs) {
        char why[200];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "%s (no EXITING within %u s of xrRequestExitSession: forced)", s_ses.exitWhy,
                    (unsigned)(kExitTimeoutMs / 1000));
        VrSesTeardown(why, false, false);
        return;
    }
    if (s_ses.loss) {
        VrSesTeardown(s_ses.lossWhy, true, true);
        return;
    }
    if (s_ses.failNext) {
        VrSesTeardown(s_ses.failWhy, false, true);
        return;
    }
    VrSesPeriodic(now);
    if (s_owner != VRXO_DEVICE) return;
    if (s_ses.dirty) VrSesPublish();
    a->run = s_xs.running && !s_xs.faulted;
}

// A frame left open by an earlier call (waited and not begun, or begun and not ended): closed without a layer. "Waited,
// not begun" includes a frame whose xrBeginFrame failed: a later xrWaitFrame must block until the previous frame has been
// begun (OpenXR 10.3), so that frame is begun here first (a repeated begin of a frame the runtime did count answers
// XR_FRAME_DISCARDED, a success). A begin that fails again ends the session at the next poll, before any further wait.
static void VrSesCloseOpen() {
    if (!s_ses.waited && !s_ses.begun) return;
    s_xs.frameErrors++;
    s_ses.dirty = true;
    if (s_ses.frameErrLogged < kFrameErrLog) {
        s_ses.frameErrLogged++;
        VrLog("vr-xr: a frame left open (%s) is closed without a layer", s_ses.begun ? "begun, not ended" : "waited, not begun");
    }
    if (!s_ses.begun) {
        XrFrameBeginInfo bi;
        memset(&bi, 0, sizeof(bi));
        bi.type = XR_TYPE_FRAME_BEGIN_INFO;
        s_devCall = "xrBeginFrame";
        const XrResult r = s_ses.fn.beginFrame(s_ses.session, &bi);
        if (XR_FAILED(r)) {
            char res[96];
            VrSesFrameErr("xrBeginFrame (closing an open frame)", r);
            s_ses.waited = false;
            if (!s_ses.failNext) {
                s_ses.failNext = true;
                _snprintf_s(s_ses.failWhy, sizeof(s_ses.failWhy), _TRUNCATE,
                            "an open frame cannot be begun (xrBeginFrame -> %s): a further xrWaitFrame could block",
                            VrSesRes(r, res, sizeof(res)));
            }
            return;
        }
    }
    XrFrameEndInfo ei;
    memset(&ei, 0, sizeof(ei));
    ei.type = XR_TYPE_FRAME_END_INFO;
    ei.displayTime = s_ses.displayTime;
    ei.environmentBlendMode = s_ses.blend;
    s_devCall = "xrEndFrame";
    const XrResult r = s_ses.fn.endFrame(s_ses.session, &ei);
    if (XR_FAILED(r)) VrSesFrameErr("xrEndFrame (closing an open frame)", r);
    else VrSesNote(r, "xrEndFrame");
    s_ses.waited = s_ses.begun = false;
    s_ses.frameSpace = XR_NULL_HANDLE;
    s_xs.ends++;
    s_xs.layersNone++;
}

static void VrWaitBody(void* vp) {
    VrXrFrame* out = (VrXrFrame*)vp;
    if (!s_xs.running || s_ses.loss || s_ses.failNext) return;
    VrSesCloseOpen();
    if (s_ses.loss || s_ses.failNext) return; // the next VrXrPoll ends the session; no xrWaitFrame that could block
    XrFrameWaitInfo wi;
    memset(&wi, 0, sizeof(wi));
    wi.type = XR_TYPE_FRAME_WAIT_INFO;
    XrFrameState fs;
    memset(&fs, 0, sizeof(fs));
    fs.type = XR_TYPE_FRAME_STATE;
    const LONGLONG t0 = VrQpc();
    s_devCall = "xrWaitFrame";
    const XrResult r = s_ses.fn.waitFrame(s_ses.session, &wi, &fs);
    const LONGLONG t1 = VrQpc();
    if (XR_FAILED(r)) {
        VrSesFrameErr("xrWaitFrame", r);
        return;
    }
    VrSesNote(r, "xrWaitFrame");
    s_ses.frameErr = false; // errRow goes back to 0 only when this frame ends clean (VrSubmitBody)
    s_ses.waited = true;
    s_ses.begun = false;
    s_ses.shouldRender = fs.shouldRender != XR_FALSE;
    s_ses.displayTime = fs.predictedDisplayTime;
    // the level check (it may switch the app space), then this frame's space: the early locate, the late latch and the
    // layer all use it
    if (s_ses.checkDue && fs.predictedDisplayTime >= s_ses.checkAfter) VrSesLevelCheck(fs.predictedDisplayTime);
    s_ses.frameSpace = s_ses.app;
    s_xs.waits++;
    s_xs.lastDisplayTime = fs.predictedDisplayTime;
    VrSesSum(VRSUM_WAIT, VrQpcMs(t0, t1));
    if (fs.predictedDisplayPeriod > 0) VrSesSum(VRSUM_PERIOD, (double)fs.predictedDisplayPeriod);
    if (s_ses.fn.timeToQpc) {
        LARGE_INTEGER pc;
        pc.QuadPart = 0;
        s_devCall = "xrConvertTimeToWin32PerformanceCounterKHR";
        if (XR_SUCCEEDED(s_ses.fn.timeToQpc(s_ses.rt.inst, fs.predictedDisplayTime, &pc)) && pc.QuadPart)
            VrSesSum(VRSUM_PREDICT, VrQpcMs(t1, pc.QuadPart));
    }
    out->ok = true;
    out->shouldRender = s_ses.shouldRender;
    out->displayTime = fs.predictedDisplayTime;
    out->period = fs.predictedDisplayPeriod;
    out->frame = ++s_ses.frame;
}

// The last frame's D3D11 copy must be done before D3D9 writes the eye texture again (at most kCopyFenceMs).
static void VrSesCopyFence() {
    if (!s_ses.copyIssued || !s_ses.copyQ || !s_ses.d11.ctx) return;
    const LONGLONG t0 = VrQpc();
    HRESULT hr = S_FALSE;
    s_devCall = "ID3D11DeviceContext::GetData (copy fence)";
    for (UINT polls = 1;; polls++) {
        hr = s_ses.d11.ctx->GetData(s_ses.copyQ, NULL, 0, 0);
        if (hr != S_FALSE) break;
        if (VrQpcMs(t0, VrQpc()) >= kCopyFenceMs) break;
        if ((polls & 63) == 0) Sleep(0);
        else YieldProcessor();
    }
    VrSesSum(VRSUM_FENCE, VrQpcMs(t0, VrQpc()));
    if (hr != S_OK) {
        s_xs.copyFails++;
        s_ses.dirty = true;
    }
    s_ses.copyIssued = false;
}

static void VrBeginBody(void* vp) {
    bool* ok = (bool*)vp;
    if (!s_ses.waited || s_ses.begun || !s_xs.running) return;
    VrSesCopyFence();
    XrFrameBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.type = XR_TYPE_FRAME_BEGIN_INFO;
    s_devCall = "xrBeginFrame";
    const XrResult r = s_ses.fn.beginFrame(s_ses.session, &bi);
    if (XR_FAILED(r)) { // waited stays set: the next VrXrWaitFrame begins and closes this frame first (VrSesCloseOpen)
        VrSesFrameErr("xrBeginFrame", r);
        return;
    }
    if (r == XR_FRAME_DISCARDED) s_xs.discarded++;
    VrSesNote(r, "xrBeginFrame");
    s_ses.begun = true;
    s_xs.begins++;
    *ok = true;
}

struct VrLocateArg { long long time; VrXrViews* out; };

static void VrLocateBody(void* vp) {
    VrLocateArg* a = (VrLocateArg*)vp;
    const XrSpace sp = s_ses.frameSpace != XR_NULL_HANDLE ? s_ses.frameSpace : s_ses.app;
    if (!s_xs.running || sp == XR_NULL_HANDLE) return;
    XrViewLocateInfo li;
    memset(&li, 0, sizeof(li));
    li.type = XR_TYPE_VIEW_LOCATE_INFO;
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = (XrTime)a->time;
    li.space = sp;
    XrViewState vs;
    memset(&vs, 0, sizeof(vs));
    vs.type = XR_TYPE_VIEW_STATE;
    XrView v[2];
    memset(v, 0, sizeof(v));
    v[0].type = v[1].type = XR_TYPE_VIEW;
    uint32_t n = 0;
    s_devCall = "xrLocateViews";
    const XrResult r = s_ses.fn.locateViews(s_ses.session, &li, &vs, 2, &n, v);
    if (XR_FAILED(r)) {
        VrSesNote(r, "xrLocateViews");
        if (s_ses.locateErrLogged < kFrameErrLog) {
            char res[96];
            s_ses.locateErrLogged++;
            VrLog("vr-xr: xrLocateViews -> %s", VrSesRes(r, res, sizeof(res)));
        }
        return;
    }
    VrXrViews* o = a->out;
    o->time = a->time;
    if (n != 2) return;
    const XrViewStateFlags f = vs.viewStateFlags;
    const bool ori = (f & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0, pos = (f & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;
    for (int i = 0; i < 2; i++) {
        if (ori) {
            o->pose[i].q[0] = v[i].pose.orientation.x;
            o->pose[i].q[1] = v[i].pose.orientation.y;
            o->pose[i].q[2] = v[i].pose.orientation.z;
            o->pose[i].q[3] = v[i].pose.orientation.w;
        }
        if (pos) {
            o->pose[i].p[0] = v[i].pose.position.x;
            o->pose[i].p[1] = v[i].pose.position.y;
            o->pose[i].p[2] = v[i].pose.position.z;
        }
        o->fov[i].l = v[i].fov.angleLeft;
        o->fov[i].r = v[i].fov.angleRight;
        o->fov[i].u = v[i].fov.angleUp;
        o->fov[i].d = v[i].fov.angleDown;
    }
    o->ok = ori;
    o->posOk = pos;
    o->tracked = ori && pos && (f & XR_VIEW_STATE_ORIENTATION_TRACKED_BIT) && (f & XR_VIEW_STATE_POSITION_TRACKED_BIT);
}

// The eye texture of in, opened in D3D11 once per (handle, generation). false = not usable this frame (counted and
// logged once per (handle, generation)).
static bool VrSesOpenShared(const VrXrSubmitIn* in) {
    if (!in->handle || !in->eyeW || !in->eyeH || !s_ses.d11.dev) return false;
    if (s_ses.shared && s_ses.sharedHandle == in->handle && s_ses.sharedGen == in->gen) return true;
    if (s_ses.badSeen && s_ses.badHandle == in->handle && s_ses.badGen == in->gen) return false;
    if (s_ses.shared) {
        s_devCall = "ID3D11Texture2D::Release (eye texture)";
        s_ses.shared->Release();
        s_ses.shared = NULL;
    }
    ID3D11Texture2D* t = NULL;
    s_devCall = "ID3D11Device::OpenSharedResource";
    HRESULT hr = s_ses.d11.dev->OpenSharedResource((HANDLE)(UINT_PTR)in->handle, __uuidof(ID3D11Texture2D), (void**)&t);
    if (SUCCEEDED(hr) && !t) hr = E_POINTER;
    D3D11_TEXTURE2D_DESC d;
    memset(&d, 0, sizeof(d));
    if (SUCCEEDED(hr)) {
        s_devCall = "ID3D11Texture2D::GetDesc";
        t->GetDesc(&d);
        if (d.Width == 2 * in->eyeW && d.Height == in->eyeH && d.Format == DXGI_FORMAT_B8G8R8A8_UNORM && d.MipLevels == 1 &&
            d.ArraySize == 1 && d.SampleDesc.Count == 1) {
            s_ses.shared = t;
            s_ses.sharedHandle = in->handle;
            s_ses.sharedGen = in->gen;
            VrLog("vr-xr: eye texture opened (handle 0x%08X, generation %u, %ux%u)", (unsigned)in->handle, in->gen, d.Width,
                  d.Height);
            return true;
        }
        s_devCall = "ID3D11Texture2D::Release (eye texture)";
        t->Release();
    }
    s_xs.openFails++;
    s_ses.dirty = true;
    s_ses.badSeen = true;
    s_ses.badHandle = in->handle;
    s_ses.badGen = in->gen;
    if (FAILED(hr))
        VrLog("vr-xr: eye texture (handle 0x%08X, generation %u) not opened: 0x%08X", (unsigned)in->handle, in->gen, (unsigned)hr);
    else
        VrLog("vr-xr: eye texture (handle 0x%08X, generation %u) not used: %ux%u format %u, %u mips, %u slices, %u samples "
              "(expected %ux%u format %u, 1, 1, 1)",
              (unsigned)in->handle, in->gen, d.Width, d.Height, (unsigned)d.Format, d.MipLevels, d.ArraySize,
              d.SampleDesc.Count, 2 * in->eyeW, in->eyeH, (unsigned)DXGI_FORMAT_B8G8R8A8_UNORM);
    return false;
}

static void VrSesSwapDestroy() {
    for (int i = 0; i < 2; i++) {
        if (s_ses.sc[i] != XR_NULL_HANDLE) {
            s_devCall = "xrDestroySwapchain";
            s_ses.fn.destroySwapchain(s_ses.sc[i]);
        }
        s_ses.sc[i] = XR_NULL_HANDLE;
        s_ses.nImg[i] = 0;
        memset(s_ses.img[i], 0, sizeof(s_ses.img[i]));
    }
    s_ses.eyeW = s_ses.eyeH = 0;
    s_ses.lastValid = false;
}

// One swapchain w x h (images enumerated into img). The result of the failing call, else XR_SUCCESS.
static XrResult VrSesSwapCreate(UINT w, UINT h, XrSwapchain* outSc, UINT* outN, ID3D11Texture2D** outImg) {
    XrSwapchainCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.type = XR_TYPE_SWAPCHAIN_CREATE_INFO;
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    ci.format = s_ses.format;
    ci.sampleCount = 1;
    ci.width = w;
    ci.height = h;
    ci.faceCount = 1;
    ci.arraySize = 1;
    ci.mipCount = 1;
    XrSwapchain sc = XR_NULL_HANDLE;
    s_devCall = "xrCreateSwapchain";
    XrResult r = s_ses.fn.createSwapchain(s_ses.session, &ci, &sc);
    if (XR_SUCCEEDED(r) && sc == XR_NULL_HANDLE) r = XR_ERROR_RUNTIME_FAILURE;
    if (XR_FAILED(r)) {
        VrSesNote(r, "xrCreateSwapchain");
        return r;
    }
    XrSwapchainImageD3D11KHR im[kImgMax];
    memset(im, 0, sizeof(im));
    for (int i = 0; i < kImgMax; i++) im[i].type = XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR;
    uint32_t n = 0;
    s_devCall = "xrEnumerateSwapchainImages";
    r = s_ses.fn.enumImages(sc, 0, &n, NULL);
    if (XR_SUCCEEDED(r) && (n == 0 || n > (uint32_t)kImgMax)) {
        VrLog("vr-xr: swapchain with %u images: not used (at most %d)", (unsigned)n, kImgMax);
        r = XR_ERROR_SIZE_INSUFFICIENT;
    }
    if (XR_SUCCEEDED(r)) r = s_ses.fn.enumImages(sc, n, &n, (XrSwapchainImageBaseHeader*)im);
    for (uint32_t i = 0; XR_SUCCEEDED(r) && i < n && i < (uint32_t)kImgMax; i++)
        if (!im[i].texture) r = XR_ERROR_RUNTIME_FAILURE;
    if (XR_FAILED(r) || n == 0 || n > (uint32_t)kImgMax) {
        VrSesNote(r, "xrEnumerateSwapchainImages");
        s_devCall = "xrDestroySwapchain";
        s_ses.fn.destroySwapchain(sc);
        return XR_FAILED(r) ? r : XR_ERROR_RUNTIME_FAILURE;
    }
    *outSc = sc;
    *outN = n;
    for (uint32_t i = 0; i < n; i++) outImg[i] = im[i].texture;
    return XR_SUCCESS;
}

// One swapchain w x h into eye slot slot
static XrResult VrSesSwapMake(int slot, UINT w, UINT h) {
    return VrSesSwapCreate(w, h, &s_ses.sc[slot], &s_ses.nImg[slot], s_ses.img[slot]);
}

// The swapchain(s) for eye size w x h: one 2w x h, else two w x h. Kept while the eye size stays. false = none this frame;
// a refusal of both layouts ends the session.
static bool VrSesSwapEnsure(UINT w, UINT h) {
    if (s_ses.sc[0] != XR_NULL_HANDLE && s_ses.eyeW == w && s_ses.eyeH == h) return true;
    VrSesSwapDestroy();
    char res[96];
    int layout = VRXL_SINGLE;
    XrResult r = VrSesSwapMake(0, 2 * w, h);
    if (XR_FAILED(r)) {
        VrLog("vr-xr: swapchain %ux%u refused (%s): one swapchain per eye", 2 * w, h, VrSesRes(r, res, sizeof(res)));
        layout = VRXL_SPLIT;
        r = VrSesSwapMake(0, w, h);
        if (XR_SUCCEEDED(r)) r = VrSesSwapMake(1, w, h);
    }
    if (XR_FAILED(r)) {
        VrSesSwapDestroy();
        char why[160];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "xrCreateSwapchain %ux%u: %s", w, h, VrSesRes(r, res, sizeof(res)));
        VrSesTeardown(why, VrSesIsLoss(r), true);
        return false;
    }
    s_ses.layout = layout;
    s_ses.eyeW = w;
    s_ses.eyeH = h;
    s_xs.layout = layout;
    s_xs.swapW = layout == VRXL_SINGLE ? 2 * w : w;
    s_xs.swapH = h;
    s_xs.swapImages = s_ses.nImg[0];
    s_xs.swapCreates++;
    s_ses.dirty = true;
    VrLog("vr-xr: swapchain %ux%u%s fmt %lld (%s), %u images, layout %s", s_xs.swapW, h, layout == VRXL_SPLIT ? " x 2" : "",
          s_ses.format, s_xs.srgb ? "sRGB" : "linear", s_ses.nImg[0], layout == VRXL_SINGLE ? "single" : "split");
    VrVaLog("swapchain");
    return true;
}

// Acquire + wait of the next image of swapchain slot. 0 = ready (*ix), 1 = no image (the frame goes on without new
// eyes), 2 = the session ended (an acquired image that is not ready cannot be released).
static int VrSesAcquire(int slot, uint32_t* ix) {
    XrSwapchainImageAcquireInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO;
    *ix = 0;
    s_devCall = "xrAcquireSwapchainImage";
    XrResult r = s_ses.fn.acquireImage(s_ses.sc[slot], &ai, ix);
    if (XR_FAILED(r)) {
        VrSesFrameErr("xrAcquireSwapchainImage", r);
        return 1;
    }
    XrSwapchainImageWaitInfo wi;
    memset(&wi, 0, sizeof(wi));
    wi.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO;
    wi.timeout = kImageWaitNs;
    s_devCall = "xrWaitSwapchainImage";
    for (int t = 0; t < kImageWaitTries; t++) {
        r = s_ses.fn.waitImage(s_ses.sc[slot], &wi);
        if (r != XR_TIMEOUT_EXPIRED) break;
        s_xs.imageTimeouts++;
        s_ses.dirty = true;
    }
    if (r == XR_TIMEOUT_EXPIRED) {
        VrSesTeardown("swapchain image not available in 1 s", false, true);
        return 2;
    }
    if (XR_FAILED(r)) {
        char res[96], why[160];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "xrWaitSwapchainImage -> %s", VrSesRes(r, res, sizeof(res)));
        VrSesNote(r, "xrWaitSwapchainImage");
        VrSesTeardown(why, VrSesIsLoss(r), true);
        return 2;
    }
    VrSesNote(r, "xrWaitSwapchainImage");
    return 0;
}

static bool VrSesReleaseImage(int slot) {
    XrSwapchainImageReleaseInfo ri;
    memset(&ri, 0, sizeof(ri));
    ri.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO;
    s_devCall = "xrReleaseSwapchainImage";
    const XrResult r = s_ses.fn.releaseImage(s_ses.sc[slot], &ri);
    if (XR_FAILED(r)) VrSesFrameErr("xrReleaseSwapchainImage", r);
    return XR_SUCCEEDED(r);
}

// New eyes: the D3D11 copy of the eye texture into the swapchain image(s), the copy fence, the release, and the views of
// the layer in pv. false = no new layer this frame (the session may have ended: check s_owner). xrEndFrame uses the most
// recently released image of each swapchain (OpenXR 10.1): after an image goes back without this frame's copy, or after a
// failed release, the images differ from what the held layer describes, so the hold ends (no layer until new eyes arrive).
static bool VrSesCopyEyes(const VrXrSubmitIn* in, XrCompositionLayerProjectionView* pv) {
    if (!s_ses.d11.ctx) return false;
    if (!VrSesOpenShared(in)) return false;
    if (!VrSesSwapEnsure(in->eyeW, in->eyeH)) return false;
    const int nsc = s_ses.layout == VRXL_SPLIT ? 2 : 1;
    uint32_t ix[2] = {0, 0};
    for (int i = 0; i < nsc; i++) {
        const int a = VrSesAcquire(i, &ix[i]);
        if (a == 2) return false;
        if (a == 1) {
            if (i == 1) { // the left image goes back without a copy
                VrSesReleaseImage(0);
                s_ses.lastValid = false;
            }
            return false;
        }
        if (ix[i] >= s_ses.nImg[i] || !s_ses.img[i][ix[i]]) { // not an enumerated image: give it (and slot 0) back
            VrSesFrameErr("xrAcquireSwapchainImage (index)", XR_ERROR_RUNTIME_FAILURE);
            for (int k = 0; k <= i; k++) VrSesReleaseImage(k);
            s_ses.lastValid = false;
            return false;
        }
    }
    const UINT W = in->eyeW, H = in->eyeH;
    ID3D11DeviceContext* ctx = s_ses.d11.ctx;
    s_devCall = "ID3D11DeviceContext::CopySubresourceRegion";
    if (nsc == 1) {
        D3D11_BOX b = {0, 0, 0, 2 * W, H, 1};
        ctx->CopySubresourceRegion(s_ses.img[0][ix[0]], 0, 0, 0, 0, s_ses.shared, 0, &b);
    } else {
        D3D11_BOX bl = {0, 0, 0, W, H, 1}, br = {W, 0, 0, 2 * W, H, 1};
        ctx->CopySubresourceRegion(s_ses.img[0][ix[0]], 0, 0, 0, 0, s_ses.shared, 0, &bl);
        ctx->CopySubresourceRegion(s_ses.img[1][ix[1]], 0, 0, 0, 0, s_ses.shared, 0, &br);
    }
    if (s_ses.copyQ) {
        s_devCall = "ID3D11DeviceContext::End (copy fence)";
        ctx->End(s_ses.copyQ);
        s_ses.copyIssued = true;
    }
    s_devCall = "ID3D11DeviceContext::Flush";
    ctx->Flush();
    bool released = true;
    for (int i = 0; i < nsc; i++) released = VrSesReleaseImage(i) && released;
    if (!released) {
        s_ses.lastValid = false;
        return false;
    }
    for (int i = 0; i < 2; i++) {
        XrCompositionLayerProjectionView* v = &pv[i];
        const VrXrPose* ps = &in->views.pose[i];
        const VrXrFov* fv = &in->views.fov[i];
        memset(v, 0, sizeof(*v));
        v->type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
        v->pose.orientation.x = ps->q[0];
        v->pose.orientation.y = ps->q[1];
        v->pose.orientation.z = ps->q[2];
        v->pose.orientation.w = ps->q[3];
        v->pose.position.x = ps->p[0];
        v->pose.position.y = ps->p[1];
        v->pose.position.z = ps->p[2];
        v->fov.angleLeft = fv->l;
        v->fov.angleRight = fv->r;
        v->fov.angleUp = fv->u;
        v->fov.angleDown = fv->d;
        v->subImage.swapchain = s_ses.sc[nsc == 2 ? i : 0];
        v->subImage.imageRect.offset.x = nsc == 2 ? 0 : (int32_t)((UINT)i * W);
        v->subImage.imageRect.offset.y = 0;
        v->subImage.imageRect.extent.width = (int32_t)W;
        v->subImage.imageRect.extent.height = (int32_t)H;
        v->subImage.imageArrayIndex = 0;
    }
    return true;
}

// p (a pose in a reference space before a change) -> the same place in the space after it; c = the new origin's pose in the
// previous space (XrEventDataReferenceSpaceChangePending::poseInPreviousSpace): q' = conj(qc) q, p' = conj(qc) (p - tc).
static void VrPoseIntoNewSpace(XrPosef* p, const XrPosef& c) {
    const double cx = -c.orientation.x, cy = -c.orientation.y, cz = -c.orientation.z, cw = c.orientation.w; // conj(qc)
    const double qx = p->orientation.x, qy = p->orientation.y, qz = p->orientation.z, qw = p->orientation.w;
    p->orientation.x = (float)(cw * qx + cx * qw + cy * qz - cz * qy);
    p->orientation.y = (float)(cw * qy - cx * qz + cy * qw + cz * qx);
    p->orientation.z = (float)(cw * qz + cx * qy - cy * qx + cz * qw);
    p->orientation.w = (float)(cw * qw - cx * qx - cy * qy - cz * qz);
    const double vx = (double)p->position.x - c.position.x, vy = (double)p->position.y - c.position.y,
                 vz = (double)p->position.z - c.position.z;
    // v' = v + 2w (u x v) + 2 u x (u x v), u = (cx, cy, cz), w = cw
    const double tx = 2.0 * (cy * vz - cz * vy), ty = 2.0 * (cz * vx - cx * vz), tz = 2.0 * (cx * vy - cy * vx);
    p->position.x = (float)(vx + cw * tx + (cy * tz - cz * ty));
    p->position.y = (float)(vy + cw * ty + (cz * tx - cx * tz));
    p->position.z = (float)(vz + cw * tz + (cx * ty - cy * tx));
}

// The first frame at or after a pending app space change: a held layer located before the change moves into the new
// space when the runtime gave the change's pose, so the held image keeps its place in the room (the rendered world
// takes the change at its first late latch after it, gpig_vr_render.cpp). Without that pose the held views keep their
// values.
static void VrSesHeldSpace() {
    if (!s_ses.spcPending || s_ses.displayTime < s_ses.spcTime) return;
    s_ses.spcPending = false;
    if (!s_ses.lastValid || s_ses.lastTime >= s_ses.spcTime) return;
    if (!s_ses.spcPoseValid) {
        VrLog("vr-xr: the %s space changed without its pose: the held layer keeps its views", VrSpaceName(s_xs.space));
        return;
    }
    VrPoseIntoNewSpace(&s_ses.last[0].pose, s_ses.spcPose);
    VrPoseIntoNewSpace(&s_ses.last[1].pose, s_ses.spcPose);
    VrLog("vr-xr: the held layer moved into the changed %s space", VrSpaceName(s_xs.space));
}

// ============================================================================================
// HUD panel: one quad layer after the projection (gpig_vr_hud.cpp draws the target; premultiplied alpha)
// ============================================================================================
static void VrHudSwapDestroy() {
    if (s_ses.hud.sc != XR_NULL_HANDLE) {
        s_devCall = "xrDestroySwapchain (HUD)";
        s_ses.fn.destroySwapchain(s_ses.hud.sc);
    }
    s_ses.hud.sc = XR_NULL_HANDLE;
    s_ses.hud.n = s_ses.hud.w = s_ses.hud.h = 0;
    memset(s_ses.hud.img, 0, sizeof(s_ses.hud.img));
    s_ses.hud.released = false;
}

static void VrHudFail(UINT w, UINT h, const char* fmt, const char* a) {
    s_ses.hud.failed = true;
    s_ses.hud.failW = w;
    s_ses.hud.failH = h;
    s_xs.hudFailed = true;
    _snprintf_s(s_xs.hudWhy, sizeof(s_xs.hudWhy), _TRUNCATE, fmt, a);
    s_ses.dirty = true;
    VrLog("vr-xr: HUD panel off until the HUD target size changes: %s", s_xs.hudWhy);
}

// The HUD target opened in D3D11 once per (handle, generation)
static bool VrHudOpenShared(const VrXrPanelIn* p) {
    if (s_ses.hud.shared && s_ses.hud.sharedHandle == p->handle && s_ses.hud.sharedGen == p->gen) return true;
    if (s_ses.hud.badSeen && s_ses.hud.badHandle == p->handle && s_ses.hud.badGen == p->gen) return false;
    if (s_ses.hud.shared) {
        s_devCall = "ID3D11Texture2D::Release (HUD target)";
        s_ses.hud.shared->Release();
        s_ses.hud.shared = NULL;
    }
    ID3D11Texture2D* t = NULL;
    s_devCall = "ID3D11Device::OpenSharedResource (HUD target)";
    HRESULT hr = s_ses.d11.dev->OpenSharedResource((HANDLE)(UINT_PTR)p->handle, __uuidof(ID3D11Texture2D), (void**)&t);
    if (SUCCEEDED(hr) && !t) hr = E_POINTER;
    if (SUCCEEDED(hr)) {
        D3D11_TEXTURE2D_DESC d;
        memset(&d, 0, sizeof(d));
        t->GetDesc(&d);
        if (d.Width == p->w && d.Height == p->h && d.Format == DXGI_FORMAT_B8G8R8A8_UNORM && d.MipLevels == 1 &&
            d.ArraySize == 1 && d.SampleDesc.Count == 1) {
            s_ses.hud.shared = t;
            s_ses.hud.sharedHandle = p->handle;
            s_ses.hud.sharedGen = p->gen;
            VrLog("vr-xr: HUD target opened (handle 0x%08X, generation %u, %ux%u)", (unsigned)p->handle, p->gen, d.Width, d.Height);
            return true;
        }
        t->Release();
        hr = E_INVALIDARG;
    }
    s_xs.hudOpenFails++;
    s_ses.hud.badSeen = true;
    s_ses.hud.badHandle = p->handle;
    s_ses.hud.badGen = p->gen;
    s_ses.dirty = true;
    VrLog("vr-xr: HUD target (handle 0x%08X, generation %u) not opened: 0x%08X", (unsigned)p->handle, p->gen, (unsigned)hr);
    return false;
}

// The copy of this frame's HUD picture into the HUD swapchain. true = a released image holds it.
static bool VrHudCopy(const VrXrPanelIn* p) {
    if (!s_ses.d11.ctx || !s_ses.d11.dev) return false;
    if (s_ses.hud.failed) {
        if (s_ses.hud.failW == p->w && s_ses.hud.failH == p->h) return false;
        s_ses.hud.failed = false; // another size: try again
        s_xs.hudFailed = false;
        s_xs.hudWhy[0] = 0;
    }
    if (!VrHudOpenShared(p)) return false;
    char res[96];
    if (s_ses.hud.sc == XR_NULL_HANDLE || s_ses.hud.w != p->w || s_ses.hud.h != p->h) {
        VrHudSwapDestroy();
        if (p->w > s_xs.maxSwapW || p->h > s_xs.maxSwapH) {
            char t[64];
            _snprintf_s(t, sizeof(t), _TRUNCATE, "%ux%u above the runtime's swapchain limit", p->w, p->h);
            VrHudFail(p->w, p->h, "%s", t);
            return false;
        }
        const XrResult r = VrSesSwapCreate(p->w, p->h, &s_ses.hud.sc, &s_ses.hud.n, s_ses.hud.img);
        if (XR_FAILED(r)) {
            s_ses.hud.sc = XR_NULL_HANDLE;
            VrHudFail(p->w, p->h, "xrCreateSwapchain: %s", VrSesRes(r, res, sizeof(res)));
            return false;
        }
        s_ses.hud.w = p->w;
        s_ses.hud.h = p->h;
        s_xs.hudSwapW = p->w;
        s_xs.hudSwapH = p->h;
        s_xs.hudSwapImages = s_ses.hud.n;
        s_xs.hudSwapCreates++;
        s_ses.dirty = true;
        VrLog("vr-xr: HUD swapchain %ux%u fmt %lld (%s), %u images", p->w, p->h, s_ses.format, s_xs.srgb ? "sRGB" : "linear",
              s_ses.hud.n);
        VrVaLog("HUD swapchain");
    }
    XrSwapchainImageAcquireInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.type = XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO;
    uint32_t ix = 0;
    s_devCall = "xrAcquireSwapchainImage (HUD)";
    XrResult r = s_ses.fn.acquireImage(s_ses.hud.sc, &ai, &ix);
    if (XR_FAILED(r)) {
        VrSesFrameErr("xrAcquireSwapchainImage (HUD)", r);
        return false;
    }
    XrSwapchainImageWaitInfo wi;
    memset(&wi, 0, sizeof(wi));
    wi.type = XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO;
    wi.timeout = kImageWaitNs;
    s_devCall = "xrWaitSwapchainImage (HUD)";
    for (int t = 0; t < kImageWaitTries; t++) {
        r = s_ses.fn.waitImage(s_ses.hud.sc, &wi);
        if (r != XR_TIMEOUT_EXPIRED) break;
    }
    if (r == XR_TIMEOUT_EXPIRED || XR_FAILED(r)) { // an acquired image that is not ready cannot be released
        VrSesNote(r, "xrWaitSwapchainImage (HUD)");
        VrHudSwapDestroy();
        VrHudFail(p->w, p->h, "xrWaitSwapchainImage: %s", r == XR_TIMEOUT_EXPIRED ? "no image in 1 s" : VrSesRes(r, res, sizeof(res)));
        return false;
    }
    XrSwapchainImageReleaseInfo ri;
    memset(&ri, 0, sizeof(ri));
    ri.type = XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO;
    if (ix >= s_ses.hud.n || !s_ses.hud.img[ix]) {
        VrSesFrameErr("xrAcquireSwapchainImage (HUD index)", XR_ERROR_RUNTIME_FAILURE);
        s_devCall = "xrReleaseSwapchainImage (HUD)";
        s_ses.fn.releaseImage(s_ses.hud.sc, &ri);
        s_ses.hud.released = false; // the released image holds no HUD picture
        return false;
    }
    D3D11_BOX b = {0, 0, 0, p->w, p->h, 1};
    s_devCall = "ID3D11DeviceContext::CopySubresourceRegion (HUD)";
    s_ses.d11.ctx->CopySubresourceRegion(s_ses.hud.img[ix], 0, 0, 0, 0, s_ses.hud.shared, 0, &b);
    if (s_ses.copyQ) {
        s_devCall = "ID3D11DeviceContext::End (copy fence)";
        s_ses.d11.ctx->End(s_ses.copyQ);
        s_ses.copyIssued = true;
    }
    s_devCall = "ID3D11DeviceContext::Flush";
    s_ses.d11.ctx->Flush();
    s_devCall = "xrReleaseSwapchainImage (HUD)";
    r = s_ses.fn.releaseImage(s_ses.hud.sc, &ri);
    if (XR_FAILED(r)) {
        VrSesFrameErr("xrReleaseSwapchainImage (HUD)", r);
        s_ses.hud.released = false;
        return false;
    }
    s_ses.hud.released = true;
    s_xs.hudCopies++;
    return true;
}

// The head of early views: mean position, orientation normalize(q0 + s q1) (s = the sign of their dot product)
static void VrHudHead(const VrXrViews& v, float q[4], float p[3]) {
    const float* a = v.pose[0].q;
    const float* b = v.pose[1].q;
    const float s = (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]) < 0.0f ? -1.0f : 1.0f;
    float n = 0.0f;
    for (int k = 0; k < 4; k++) { q[k] = a[k] + s * b[k]; n += q[k] * q[k]; }
    n = sqrtf(n);
    if (n > 1e-6f) for (int k = 0; k < 4; k++) q[k] /= n;
    else { q[0] = q[1] = q[2] = 0.0f; q[3] = 1.0f; }
    for (int k = 0; k < 3; k++) p[k] = v.posOk ? 0.5f * (v.pose[0].p[k] + v.pose[1].p[k]) : 0.0f;
}

// The quad of this frame (show and a released image), placed by its lock; false = no HUD quad this frame
static bool VrHudPrepare(const VrXrSubmitIn* in, XrSpace frameSp, XrCompositionLayerQuad* q) {
    const VrXrPanelIn* p = &in->hud;
    if (!p->show || !p->handle || !p->w || !p->h || s_xs.panelsLatched) return false;
    if (p->fresh) VrHudCopy(p);
    if (s_owner != VRXO_DEVICE) return false;
    if (s_ses.hud.sc == XR_NULL_HANDLE || !s_ses.hud.released) return false;
    const UINT lockWant = p->lock == VRPL_HEAD && s_ses.view != XR_NULL_HANDLE ? VRPL_HEAD : VRPL_WORLD;
    const float dist = p->dist, width = p->width, down = p->down;
    const float height = width * (float)s_ses.hud.h / (float)s_ses.hud.w;
    memset(q, 0, sizeof(*q));
    q->type = XR_TYPE_COMPOSITION_LAYER_QUAD;
    q->layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT; // premultiplied (no UNPREMULTIPLIED bit)
    q->eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    q->subImage.swapchain = s_ses.hud.sc;
    q->subImage.imageRect.offset.x = 0;
    q->subImage.imageRect.offset.y = 0;
    q->subImage.imageRect.extent.width = (int32_t)s_ses.hud.w;
    q->subImage.imageRect.extent.height = (int32_t)s_ses.hud.h;
    q->subImage.imageArrayIndex = 0;
    q->size.width = width;
    q->size.height = height;
    const DWORD now = GetTickCount();
    if (lockWant == VRPL_HEAD) {
        q->space = s_ses.view;
        q->pose.orientation.w = 1.0f;
        q->pose.position.y = -down;
        q->pose.position.z = -dist;
    } else {
        const char* why = NULL;
        if (!s_ses.hud.placed) why = "first";
        else if (s_ses.hud.lockSeen != (int)lockWant) why = "lock";
        else if (s_ses.hud.recentreSeen != p->recentreSerial) why = "recentre";
        else if (s_ses.hud.spaceSerialSeen != s_xs.spaceSerial || s_ses.hud.anchorSpace != frameSp) why = "space";
        else if (!s_ses.hud.sentLast && now - s_ses.hud.lastShowTick >= 1000) why = "open";
        if (why) {
            float hq[4] = {0, 0, 0, 1}, hp[3] = {0, 0, 0};
            if (in->head.ok) VrHudHead(in->head, hq, hp);
            // forward f = R(q) (0, 0, -1); yaw psi = atan2(-f.x, -f.z) (kept when the head looks straight up / down)
            const float fx = -2.0f * (hq[0] * hq[2] + hq[3] * hq[1]);
            const float fz = -(1.0f - 2.0f * (hq[0] * hq[0] + hq[1] * hq[1]));
            float psi = s_ses.hud.placed ? s_ses.hud.anchorYaw : 0.0f;
            if (fx * fx + fz * fz >= 0.01f) psi = atan2f(-fx, -fz);
            s_ses.hud.anchorYaw = psi;
            memcpy(s_ses.hud.anchorP, hp, sizeof(hp));
            s_ses.hud.anchorSpace = frameSp;
            s_ses.hud.placed = true;
            s_ses.hud.lockSeen = (int)lockWant;
            s_ses.hud.recentreSeen = p->recentreSerial;
            s_ses.hud.spaceSerialSeen = s_xs.spaceSerial;
            s_xs.hudPlacements++;
            s_xs.hudYawDeg = psi * 57.29578f;
            s_ses.dirty = true;
            if (s_ses.cfg.log >= 1)
                VrLog("vr-xr: HUD panel placed (%s): world, %.2f m, %.2f x %.2f m, yaw %.1f", why, dist, width, height,
                      s_xs.hudYawDeg);
        }
        const float psi = s_ses.hud.anchorYaw, sn = sinf(psi), cs = cosf(psi);
        q->space = frameSp;
        q->pose.orientation.y = sinf(0.5f * psi);
        q->pose.orientation.w = cosf(0.5f * psi);
        q->pose.position.x = s_ses.hud.anchorP[0] - dist * sn;
        q->pose.position.y = s_ses.hud.anchorP[1] - down;
        q->pose.position.z = s_ses.hud.anchorP[2] - dist * cs;
    }
    if (s_ses.hud.lockSeen != (int)lockWant && lockWant == VRPL_HEAD) s_ses.hud.lockSeen = (int)lockWant;
    s_xs.hudLockNow = (int)lockWant;
    s_ses.hud.lastShowTick = now;
    return true;
}

static void VrSubmitBody(void* vp) {
    const VrXrSubmitIn* in = (const VrXrSubmitIn*)vp;
    if (!s_ses.begun) return; // a failed xrBeginFrame: waited stays set, the next VrXrWaitFrame closes this frame
    const LONGLONG t0 = VrQpc();
    VrSesHeldSpace();
    const XrSpace sp = s_ses.frameSpace != XR_NULL_HANDLE ? s_ses.frameSpace : s_ses.app;
    XrCompositionLayerProjectionView pv[2];
    memset(pv, 0, sizeof(pv));
    int kind = 0; // 0 = no layer, 1 = new eyes, 2 = the last layer again
    bool hud = false; // the HUD quad goes after the projection
    XrCompositionLayerQuad hq;
    memset(&hq, 0, sizeof(hq));
    if (s_ses.shouldRender) {
        // the HUD copy first (its copy-fence End is issued again by the eye copy, which then covers both)
        if (in) hud = VrHudPrepare(in, sp, &hq);
        if (s_owner != VRXO_DEVICE) return;
        if (in && in->eyes && in->views.ok && VrSesCopyEyes(in, pv)) kind = 1;
        if (s_owner != VRXO_DEVICE) return; // the copy ended the session
        if (!kind && s_ses.lastValid && s_ses.lastSpace == sp) { // a held layer is sent in its own space only
            // with the HUD quad showing (a loading screen: the game window is hidden), the held world goes after
            // ProjHoldMs, so the quad stands over black
            const long long holdNs = in ? (long long)in->projHoldMs * 1000000LL : 0;
            if (hud && (long long)(s_ses.displayTime - s_ses.lastTime) >= holdNs) {
                s_xs.projOmitted++;
            } else {
                memcpy(pv, s_ses.last, sizeof(pv));
                kind = 2;
            }
        }
    }
    XrCompositionLayerProjection layer;
    memset(&layer, 0, sizeof(layer));
    layer.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION;
    layer.layerFlags = 0;
    layer.space = sp;
    layer.viewCount = 2;
    layer.views = pv;
    const XrCompositionLayerBaseHeader* layers[2];
    UINT nLayers = 0;
    if (kind) layers[nLayers++] = (const XrCompositionLayerBaseHeader*)&layer;
    if (hud) layers[nLayers++] = (const XrCompositionLayerBaseHeader*)&hq;
    XrFrameEndInfo ei;
    memset(&ei, 0, sizeof(ei));
    ei.type = XR_TYPE_FRAME_END_INFO;
    ei.displayTime = s_ses.displayTime;
    ei.environmentBlendMode = s_ses.blend;
    ei.layerCount = nLayers;
    ei.layers = nLayers ? layers : NULL;
    s_devCall = "xrEndFrame";
    const XrResult r = s_ses.fn.endFrame(s_ses.session, &ei);
    s_ses.waited = s_ses.begun = false;
    s_ses.frameSpace = XR_NULL_HANDLE;
    s_xs.ends++;
    if (XR_FAILED(r)) {
        VrSesFrameErr("xrEndFrame", r);
        if (kind == 1) s_ses.lastValid = false; // the released image holds eyes no sent layer describes
        if (hud) {
            s_xs.endFailsWithPanels++;
            if (++s_ses.hud.endFailRow >= 2 && !s_xs.panelsLatched) {
                char res[96];
                s_xs.panelsLatched = true;
                _snprintf_s(s_xs.panelsWhy, sizeof(s_xs.panelsWhy), _TRUNCATE, "xrEndFrame refused the HUD quad twice (%s)",
                            VrSesRes(r, res, sizeof(res)));
                VrLog("vr-xr: %s: panels off for this session", s_xs.panelsWhy);
            }
            s_ses.dirty = true;
        }
        s_ses.hud.sentLast = false;
        VrHudNoteShown(false);
    } else {
        s_ses.hud.endFailRow = 0;
        s_ses.hud.sentLast = hud;
        VrHudNoteShown(hud);
        if (hud) {
            s_xs.hudLayers++;
            if (!in->hud.fresh) s_xs.hudHeldLayers++;
        }
        VrSesNote(r, "xrEndFrame");
        if (!s_ses.frameErr) s_ses.errRow = 0; // a clean frame: no failed call since its xrWaitFrame
        if (kind == 1) {
            memcpy(s_ses.last, pv, sizeof(pv));
            s_ses.lastValid = true;
            s_ses.lastSpace = sp;
            s_ses.lastTime = s_ses.displayTime;
            s_xs.layersNew++;
        } else if (kind == 2) {
            s_xs.layersHeld++;
        } else {
            s_xs.layersNone++;
        }
    }
    VrSesSum(VRSUM_SUBMIT, VrQpcMs(t0, VrQpc()));
}

static void VrExitBody(void* vp) {
    const char* why = vp ? (const char*)vp : "Exit VR";
    if (s_owner == VRXO_READY) { // the bring-up has ended: adopt, then the cancel ends it
        VrStr(s_cancelWhy, sizeof(s_cancelWhy), why);
        InterlockedExchange(&s_cancel, 1);
        VrSesAdopt();
        return;
    }
    if (s_owner != VRXO_DEVICE || s_ses.exitPending) return;
    VrStr(s_ses.exitWhy, sizeof(s_ses.exitWhy), why);
    s_xs.exitRequested = true;
    s_ses.dirty = true;
    if (!s_xs.running) {
        VrSesTeardown(why, false, false);
        return;
    }
    s_devCall = "xrRequestExitSession";
    const XrResult r = s_ses.fn.requestExit(s_ses.session);
    char res[96];
    VrLog("vr-xr: xrRequestExitSession (%s) -> %s", why, VrSesRes(r, res, sizeof(res)));
    if (XR_FAILED(r)) {
        VrSesNote(r, "xrRequestExitSession");
        VrSesTeardown(why, VrSesIsLoss(r), false);
        return;
    }
    s_ses.exitPending = true;
    s_ses.exitTick = GetTickCount();
    VrSesPublish();
}

static void VrShutdownBody(void* vp) {
    const char* why = vp ? (const char*)vp : "game exit";
    if (s_owner == VRXO_READY) {
        InterlockedExchange(&s_owner, VRXO_DEVICE);
        s_xs.phase = VRXP_SESSION;
    }
    if (s_owner != VRXO_DEVICE) return;
    char res[96];
    if (s_xs.running && s_xs.xrState == XR_SESSION_STATE_STOPPING && s_ses.fn.endSession) {
        s_devCall = "xrEndSession";
        const XrResult r = s_ses.fn.endSession(s_ses.session);
        VrLog("vr-xr: xrEndSession -> %s", VrSesRes(r, res, sizeof(res)));
    }
    VrStr(s_xs.why, sizeof(s_xs.why), why);
    s_xs.running = false;
    s_xs.phase = VRXP_TEARDOWN;
    VrSesStage("teardown");
    s_ses.tdFail = false;
    s_ses.tdStart = GetTickCount();
    VrSesPublish();
    VrLog("vr-xr: %s: the session is released on the game thread", why);
    VrSesDestroyAll();
    VrSesFinish();
}

// ============================================================================================
// Session: public entry points (gpig_vr.h)
// ============================================================================================
const char* VrXrStartSession(const char* why) {
    static char s_refuse[96];
    if (!g_vr.cfg.enabled) return "[VR] Enabled=0";
    if (s_sesFaulted) return "the runtime faulted earlier in this run: restart the game";
    if (InterlockedCompareExchange(&s_owner, VRXO_BRINGUP, VRXO_NONE) != VRXO_NONE)
        return "a VR session is starting, running or ending";
    if (s_running) { // VrXrStartProbe sets s_running before it reads s_owner: the two never overlap
        InterlockedExchange(&s_owner, VRXO_NONE);
        return "a probe is running: Enter VR after it ends";
    }
    memset(&s_ses, 0, sizeof(s_ses));
    VrLock();
    s_ses.cfg = g_vr.cfg;
    s_ses.d9.luid = g_vr.d3d.luid;
    s_ses.d9.luidOk = g_vr.d3d.luidOk;
    s_ses.d9.exDevice = g_vr.d3d.exDevice;
    s_ses.d9.deviceDead = g_vr.d3d.deviceDead;
    s_ses.d9.adapter = g_vr.d3d.adapter;
    s_ses.d9.xdAdapter = g_vr.d3d.xdAdapter;
    VrUnlock();
    VrStr(s_ses.why, sizeof(s_ses.why), why);
    if (!s_qpf.QuadPart) QueryPerformanceFrequency(&s_qpf);
    const UINT attempts = s_xs.attempts;
    memset(&s_xs, 0, sizeof(s_xs));
    s_xs.attempts = attempts + 1;
    s_xs.localTiltDeg = -1.0f; // no level check yet
    s_xs.hudLockNow = -1;      // no HUD quad sent yet
    s_xs.phase = VRXP_BRINGUP;
    s_xs.startTick = GetTickCount();
    VrSesStage("start");
    s_cancelWhy[0] = 0;
    InterlockedExchange(&s_cancel, 0);
    VrSesPublish();
    char rtp[kPathCap] = "";
    if (s_ses.cfg.runtime == VRR_PATH) {
        rtp[0] = ' ';
        VrW2U(s_ses.cfg.runtimePath, rtp + 1, (int)sizeof(rtp) - 1);
    }
    VrLog("vr-xr: session bring-up (%s), Runtime=%s%s", s_ses.why, VrRuntimeSelName(s_ses.cfg.runtime), rtp);
    if (s_ses.cfg.loader == VRL_KHRONOS) VrLog("vr-xr: Loader=khronos is not available in this build; direct negotiation is used");
    DWORD tid = 0;
    HANDLE t = CreateThread(NULL, 256 * 1024, VrBringupThread, NULL, 0, &tid);
    if (!t) {
        const DWORD e = GetLastError();
        _snprintf_s(s_refuse, sizeof(s_refuse), _TRUNCATE, "CreateThread failed (%u)", (unsigned)e);
        VrStr(s_xs.why, sizeof(s_xs.why), s_refuse);
        s_xs.phase = VRXP_FAILED;
        VrSesPublish();
        VrLog("vr-xr: session bring-up not started: %s", s_refuse);
        InterlockedExchange(&s_owner, VRXO_NONE);
        return s_refuse;
    }
    CloseHandle(t);
    return NULL;
}

void VrXrRequestExit(const char* why) {
    const LONG o = s_owner;
    if (o == VRXO_BRINGUP) {
        VrStr(s_cancelWhy, sizeof(s_cancelWhy), why ? why : "Exit VR");
        InterlockedExchange(&s_cancel, 1);
        VrLog("vr-xr: Exit VR during the bring-up (%s): cancelling", s_cancelWhy);
        return;
    }
    if (o != VRXO_READY && o != VRXO_DEVICE) return;
    VrDevRun(VrExitBody, (void*)why);
}

bool VrXrPoll(bool allowBegin) {
    const LONG o = s_owner;
    if (o != VRXO_READY && o != VRXO_DEVICE) return false;
    VrPollArg a = {allowBegin, false};
    if (!VrDevRun(VrPollBody, &a)) return false;
    return a.run;
}

bool VrXrWaitFrame(VrXrFrame* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (s_owner != VRXO_DEVICE) return false;
    if (!VrDevRun(VrWaitBody, out)) {
        out->ok = false;
        return false;
    }
    return out->ok;
}

bool VrXrBeginFrame() {
    if (s_owner != VRXO_DEVICE) return false;
    bool ok = false;
    if (!VrDevRun(VrBeginBody, &ok)) return false;
    return ok;
}

bool VrXrLocateViews(long long time, VrXrViews* out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (s_owner != VRXO_DEVICE) return false;
    VrLocateArg a = {time, out};
    if (!VrDevRun(VrLocateBody, &a)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    return out->ok;
}

void VrXrSubmit(const VrXrSubmitIn* in) {
    if (s_owner != VRXO_DEVICE) return;
    VrDevRun(VrSubmitBody, (void*)in);
}

void VrXrShutdown(const char* why) {
    const LONG o = s_owner;
    if (o == VRXO_BRINGUP) { // the bring-up thread releases what it made while the process exits
        VrStr(s_cancelWhy, sizeof(s_cancelWhy), why ? why : "game exit");
        InterlockedExchange(&s_cancel, 1);
        return;
    }
    if (o != VRXO_READY && o != VRXO_DEVICE) return;
    VrDevRun(VrShutdownBody, (void*)why);
}

bool VrXrSteamVrRunning() {
    DWORD err = 0;
    return VrFindVrServer(&err) != 0;
}
