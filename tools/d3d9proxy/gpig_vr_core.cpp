// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR core (interface: gpig_vr.h): the [VR] ini keys (g_vr.cfg, with the stereo keys gpig_vr_render.cpp acts on),
// the shared state g_vr and its lock, VrLog, the address-space (VA) samples, the startup probe, the VR mode controller
// and the Settings tab's VR status block with its buttons (Enter VR / Exit VR, Recenter, Apply size, Run probe, Stereo on /
// off, Builder log).
// VR mode controller (one headset stint, VrModeStatus): Enter VR (button or Mode=Auto) arms the VR limiter (F1,
// gpig_vr_loop.cpp) and starts the session bring-up (gpig_vr_xr.cpp); once the runtime reports its recommended size the
// eye size is requested through the size switch (Resolution / RenderScale; a change while in VR switches again), the
// session may begin when the switch is done, stereo stays armed from READY on, the limiter target [0x90C290] follows the
// headset rate while the session runs. A lost session is retried (3 s apart, at most 3 times). Exit VR or an end: the
// session ends, F1 goes back to the game's call, [0x90C290] back (after a movie), the game size back.
// [VR] Enabled=0 (the default): this file reads the ini in DllMain and draws one "VR is off" line in the Settings tab;
// nothing else runs (no log line, no thread).
// The Mooch steering keys (MoochSteer .. MoochLeanSettleSec) are read here; gpig_vr_mooch.cpp acts on them, and Exit VR
// or the end of a stint hands a flight it owns to its release (VrMoochRelease). The first-person keys (FirstPerson ..
// FpStanceFlatTest) are read here as well, also with Enabled=0 (the stance flat test); gpig_vr_fp.cpp acts on them, and
// Exit VR or the end of a stint releases it (VrFpRelease). The body keys (FpBody .. FpBodyDebugBone) are read with them;
// gpig_vr_body.cpp acts on them, and Exit VR or the end of a stint releases it (VrBodyRelease).
// Lock rule (gpig_vr.h): VrLock is held for plain memory copies only. Nothing in this file logs, waits or calls out while
// holding it: the VirtualQuery walk and every ImGui call work on local copies.
// Threads: VrCoreReadIni / VrCoreLogConfig run in DllMain; VrCoreOnDeviceReady, the mode controller and
// VrCoreDrawSettingsStatus on the game's main thread; VrLog, VrSnapshot, VrVaSampleNow and VrVaLog on any thread.
#include "gpig_internal.h"
#include "gpig_rpc.h"
#include "gpig_vr.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>
#include <stdlib.h>

GPVrState g_vr; // zero-initialised; VrCoreReadIni fills cfg in DllMain

static CRITICAL_SECTION s_cs;
static bool s_csInit = false;
static UINT s_lockModeRaw = kDefVrLockMode; // [VR] LockMode as written (VrCoreLogConfig names a value out of range)
static char s_runtimeWhy[200]; // VrCoreReadIni: why the [VR] Runtime path is not used ("" = fine); VrCoreLogConfig logs it

// ============================================================================================
// Small text helpers (pure)
// ============================================================================================
static void TrimW(wchar_t* s) {
    if (!s) return;
    wchar_t* e = s + wcslen(s);
    while (e > s && (e[-1] == L' ' || e[-1] == L'\t')) *--e = 0;
    wchar_t* b = s;
    while (*b == L' ' || *b == L'\t') b++;
    if (b != s) memmove(s, b, (wcslen(b) + 1) * sizeof(wchar_t));
}
static bool IsSepW(wchar_t c) { return c == L'\\' || c == L'/'; }
static bool IsAlphaW(wchar_t c) { return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z'); }

// names[i] (case-insensitive) or the single digit i -> i; anything else (also empty) -> def
static UINT ParseNamed(const wchar_t* s, const wchar_t* const* names, UINT n, UINT def) {
    if (!s || !s[0]) return def;
    for (UINT i = 0; i < n; i++)
        if (!_wcsicmp(s, names[i])) return i;
    if (s[1] == 0 && s[0] >= L'0' && s[0] < (wchar_t)(L'0' + n)) return (UINT)(s[0] - L'0');
    return def;
}
static const wchar_t* const kModeIni[VRM_COUNT] = {L"OnDemand", L"Auto", L"Probe"};
static const wchar_t* const kBackendIni[VRB_COUNT] = {L"openxr", L"helper64", L"openvr"};
static const wchar_t* const kLoaderIni[VRL_COUNT] = {L"direct", L"khronos"};
static const wchar_t* const kMoochSteerIni[VRMS_COUNT] = {L"head_pitch", L"look", L"mouse", L"off"};
static const wchar_t* const kMoochViewIni[VRMV_COUNT] = {L"chase", L"rig"};
static const wchar_t* const kMoochShapeIni[VRMP_COUNT] = {L"catchup", L"offset"};
static const wchar_t* const kMoochChaseYawIni[VRMY_COUNT] = {L"view", L"flight"};
static const wchar_t* const kFpMethodIni[VRFM_COUNT] = {L"darwin", L"tunables"};
static const wchar_t* const kFpFoursModeIni[VRF4_COUNT] = {L"toggle", L"hold"};
static const wchar_t* const kFpStayStoppedIni[VRFT_COUNT] = {L"off", L"stop", L"run"};
static const wchar_t* const kFpEyeSourceIni[VRFE_COUNT] = {L"button", L"body", L"fixed"};
static const wchar_t* const kFpMoveDirIni[VRFD_COUNT] = {L"head", L"body"};
static const wchar_t* const kFpHideIni[VRFH_COUNT] = {L"all", L"body", L"none"};
static const wchar_t* const kFpBodyIni[VRFB_COUNT] = {L"off", L"hands", L"headless"};
static const wchar_t* const kHudLockIni[VRPL_COUNT] = {L"world", L"head"};
static const wchar_t* const kFpShadowIni[VRFSH_COUNT] = {L"auto", L"stock"};
const char* VrBackendName(UINT b) { return b == VRB_OPENXR ? "openxr" : b == VRB_HELPER64 ? "helper64" : b == VRB_OPENVR ? "openvr" : "?"; }
const char* VrLoaderName(UINT l) { return l == VRL_DIRECT ? "direct" : l == VRL_KHRONOS ? "khronos" : "?"; }
static const wchar_t* const kMirrorModeIni[VRMM_COUNT] = {L"right", L"left", L"sbs", L"off"};
static const wchar_t* const kNoiseIni[VRN_COUNT] = {L"sync", L"off", L"stock"};
static const wchar_t* const kFlaresIni[VRFL_COUNT] = {L"eye", L"off", L"stock"};
static const wchar_t* const kSpaceIni[VRSP_COUNT] = {L"auto", L"local", L"stage"};
const char* VrSpaceSelName(UINT s) { return s == VRSP_AUTO ? "auto" : s == VRSP_LOCAL ? "local" : s == VRSP_STAGE ? "stage" : "?"; }
const char* VrMirrorModeName(UINT m) {
    return m == VRMM_RIGHT ? "right" : m == VRMM_LEFT ? "left" : m == VRMM_SBS ? "sbs" : m == VRMM_OFF ? "off" : "?";
}
const char* VrNoiseName(UINT n) { return n == VRN_SYNC ? "sync" : n == VRN_OFF ? "off" : n == VRN_STOCK ? "stock" : "?"; }
const char* VrFlaresName(UINT n) { return n == VRFL_EYE ? "eye" : n == VRFL_OFF ? "off" : n == VRFL_STOCK ? "stock" : "?"; }

const char* VrModeName(UINT mode) {
    return mode == VRM_ONDEMAND ? "OnDemand" : mode == VRM_AUTO ? "Auto" : mode == VRM_PROBE ? "Probe" : "?";
}
const char* VrRuntimeSelName(UINT sel) {
    return sel == VRR_AUTO ? "auto" : sel == VRR_STEAMVR ? "steamvr" : sel == VRR_ACTIVE ? "active" : sel == VRR_PATH ? "path" : "?";
}

void VrSizeText(int code, bool resolutionKey, char* buf, size_t cap) {
    if (!buf || !cap) return;
    if (VrSizeIsWxH(code)) _snprintf_s(buf, cap, _TRUNCATE, "%ux%u", VrSizeW(code), VrSizeH(code));
    else if (resolutionKey) strncpy_s(buf, cap, code == VRSZ_GAME ? "game" : "auto", _TRUNCATE);
    else strncpy_s(buf, cap, code == VRSZ_KEEP ? "keep" : "fit", _TRUNCATE);
}

// 1..5 decimal digits at *p (no sign); advances *p
static bool ParseSide(const wchar_t** p, UINT* out) {
    UINT v = 0;
    int n = 0;
    while (**p >= L'0' && **p <= L'9') {
        if (++n > 5) return false;
        v = v * 10 + (UINT)(**p - L'0');
        (*p)++;
    }
    *out = v;
    return n > 0;
}

// Resolution: "auto" / "game" / WxH with both sides in kVrMinSide..kVrMaxSide. MirrorWindow: "fit" / "keep" / WxH of at
// least 320 x 240 and at most kVrMaxSide per side. The separator is x, X or *; spaces around it are allowed.
bool VrParseSize(const wchar_t* s, bool resolutionKey, int* code) {
    if (!s || !code) return false;
    wchar_t t[64];
    wcsncpy_s(t, 64, s, _TRUNCATE);
    TrimW(t);
    if (!t[0]) return false;
    if (resolutionKey) {
        if (!_wcsicmp(t, L"auto")) { *code = VRSZ_AUTO; return true; }
        if (!_wcsicmp(t, L"game")) { *code = VRSZ_GAME; return true; }
    } else {
        if (!_wcsicmp(t, L"fit")) { *code = VRSZ_FIT; return true; }
        if (!_wcsicmp(t, L"keep")) { *code = VRSZ_KEEP; return true; }
    }
    const wchar_t* p = t;
    UINT w = 0, h = 0;
    if (!ParseSide(&p, &w)) return false;
    while (*p == L' ' || *p == L'\t') p++;
    if (*p != L'x' && *p != L'X' && *p != L'*') return false;
    p++;
    while (*p == L' ' || *p == L'\t') p++;
    if (!ParseSide(&p, &h) || *p) return false;
    const UINT minW = resolutionKey ? kVrMinSide : 320, minH = resolutionKey ? kVrMinSide : 240;
    if (w < minW || h < minH || w > kVrMaxSide || h > kVrMaxSide) return false;
    *code = VrSizeCode(w, h);
    return true;
}

// ============================================================================================
// [VR] keys (DllMain: values only, no log, no thread; the log file is truncated after every key is read)
// ============================================================================================
// [VR] Runtime: auto / steamvr / active, anything else non-empty = a runtime manifest path. A path relative to a folder is
// joined with the ini file's folder (the exe folder); a fully qualified path, a rooted one ("\x.json") or a drive-relative
// one ("D:x.json") is resolved by GetFullPathNameW as Windows resolves it. The result is a full path in runtimePath; a value
// that fills the read buffer or does not resolve leaves the default (s_runtimeWhy says why).
static void ReadRuntime(const wchar_t* ini) {
    VrConfig& c = g_vr.cfg;
    c.runtime = kDefVrRuntime;
    c.runtimePath[0] = 0;
    s_runtimeWhy[0] = 0;
    wchar_t v[2 * MAX_PATH];
    const DWORD n = GetPrivateProfileStringW(L"VR", L"Runtime", L"", v, 2 * MAX_PATH, ini);
    TrimW(v);
    if (!v[0]) return;
    if (!_wcsicmp(v, L"auto")) { c.runtime = VRR_AUTO; return; }
    if (!_wcsicmp(v, L"steamvr")) { c.runtime = VRR_STEAMVR; return; }
    if (!_wcsicmp(v, L"active")) { c.runtime = VRR_ACTIVE; return; }
    if (n >= 2 * MAX_PATH - 1) { strncpy_s(s_runtimeWhy, sizeof(s_runtimeWhy), "the path fills the read buffer (too long)", _TRUNCATE); return; }
    const bool qualified = (IsAlphaW(v[0]) && v[1] == L':') || IsSepW(v[0]);
    wchar_t joined[3 * MAX_PATH];
    if (qualified) wcsncpy_s(joined, 3 * MAX_PATH, v, _TRUNCATE);
    else {
        wcsncpy_s(joined, 3 * MAX_PATH, ini, _TRUNCATE);
        wchar_t* cut = joined + wcslen(joined);
        while (cut > joined && !IsSepW(cut[-1])) cut--;
        *cut = 0; // folder of the ini, with its trailing separator ("" if the ini path has none)
        if (wcslen(joined) + wcslen(v) + 1 > 3 * MAX_PATH) {
            strncpy_s(s_runtimeWhy, sizeof(s_runtimeWhy), "the path joined with the ini folder is too long", _TRUNCATE);
            return;
        }
        wcscat_s(joined, 3 * MAX_PATH, v);
    }
    wchar_t full[MAX_PATH];
    const DWORD r = GetFullPathNameW(joined, MAX_PATH, full, NULL);
    if (!r) {
        _snprintf_s(s_runtimeWhy, sizeof(s_runtimeWhy), _TRUNCATE, "the path does not resolve (GetFullPathNameW error %u)", GetLastError());
        return;
    }
    if (r >= MAX_PATH) {
        _snprintf_s(s_runtimeWhy, sizeof(s_runtimeWhy), _TRUNCATE, "the full path needs %u characters (at most %u)", r, MAX_PATH - 1);
        return;
    }
    wcsncpy_s(c.runtimePath, MAX_PATH, full, _TRUNCATE);
    c.runtime = VRR_PATH;
}

// RenderScale as a float 0.5 .. 2.0, stored x 100; out of range = clamped; not a number = the default
static UINT ReadRenderScale(const wchar_t* ini) {
    wchar_t v[64];
    GetPrivateProfileStringW(L"VR", L"RenderScale", L"", v, 64, ini);
    TrimW(v);
    if (!v[0]) return kDefVrRenderScale100;
    wchar_t* end = NULL;
    const double f = wcstod(v, &end);
    if (!end || end == v || *end || !(f == f)) return kDefVrRenderScale100;
    if (f < 0.5) return 50;
    if (f > 2.0) return 200;
    return (UINT)(f * 100.0 + 0.5);
}

// [VR] key as a float: empty or not a number = def; out of lo .. hi = clamped
static float ReadFloat(const wchar_t* ini, const wchar_t* key, float def, float lo, float hi) {
    wchar_t v[64];
    GetPrivateProfileStringW(L"VR", key, L"", v, 64, ini);
    TrimW(v);
    if (!v[0]) return def;
    wchar_t* end = NULL;
    const double f = wcstod(v, &end);
    if (!end || end == v || *end || !(f == f)) return def;
    if (f < lo) return lo;
    if (f > hi) return hi;
    return (float)f;
}

void VrCoreReadIni(const wchar_t* ini) {
    if (!s_csInit) { InitializeCriticalSection(&s_cs); s_csInit = true; }
    VrConfig& c = g_vr.cfg;
    c.enabled = kDefVrEnabled;
    c.mode = kDefVrMode;
    c.backend = kDefVrBackend;
    c.loader = kDefVrLoader;
    c.runtime = kDefVrRuntime;
    c.runtimePath[0] = 0;
    c.probeSecond = kDefVrProbeSecond;
    c.renderScale100 = kDefVrRenderScale100;
    c.forceWindowed = kDefVrForceWindowed;
    c.resolution = kDefVrResolution;
    c.mirror = kDefVrMirror;
    c.log = kDefVrLog;
    c.lockMode = kDefVrLockMode;
    c.stereo = kDefVrStereo;
    c.mirrorMode = kDefVrMirrorMode;
    c.mirrorFps = kDefVrMirrorFps;
    for (int k = 0; k < VRFOV_N; k++) c.testFovDeg[k] = VrDefTestFovDeg(k);
    c.testIpdMm = kDefVrTestIpdMm;
    c.cullMarginDeg = kDefVrCullMarginDeg;
    c.noise = kDefVrNoise;
    c.glowFix = kDefVrGlowFix;
    c.polyFix = kDefVrPolyFix;
    c.refrFix = kDefVrRefrFix;
    c.flares = kDefVrFlares;
    c.flareAlpha = kDefVrFlareAlpha;
    c.projFix = kDefVrProjFix;
    c.fadeFix = kDefVrFadeFix;
    c.worldScale = kDefVrWorldScale;
    c.followRuntimeRes = kDefVrFollowRes;
    c.allowAboveMax = kDefVrAllowAboveMax;
    c.space = kDefVrSpace;
    c.moochSteer = kDefVrMoochSteer;
    c.moochView = kDefVrMoochView;
    c.moochShape = kDefVrMoochShape;
    c.moochPitchDzDeg = kDefVrMoochPitchDz;
    c.moochPitchGain = kDefVrMoochPitchGain;
    c.moochMaxClimbDeg = kDefVrMoochMaxClimb;
    c.moochEngage = kDefVrMoochEngage;
    c.moochYawLimitDeg = kDefVrMoochYawLimit;
    c.moochYawDzDeg = kDefVrMoochYawDz;
    c.moochTurnGain = kDefVrMoochTurnGain;
    c.moochOnlyMoving = kDefVrMoochOnlyMoving;
    c.moochChaseDist = kDefVrMoochChaseDist;
    c.moochRaiseDeg = kDefVrMoochRaise;
    c.moochChaseYaw = kDefVrMoochChaseYaw;
    c.moochParallaxDeg = kDefVrMoochParallax;
    c.moochLeanMax = kDefVrMoochLeanMax;
    c.moochSettleSec = kDefVrMoochSettle;
    c.firstPerson = kDefVrFirstPerson;
    c.fpUpright = kDefVrFpUpright;
    c.fpMethod = kDefVrFpMethod;
    c.fpFoursMode = kDefVrFpFoursMode;
    c.fpAutoUpSec = kDefVrFpAutoUp;
    c.fpStayStopped = kDefVrFpStayStopped;
    c.fpClearOnBoost = kDefVrFpClearOnBoost;
    c.fpPostBoostRun = kDefVrFpPostBoostRun;
    c.fpEyeSource = kDefVrFpEyeSource;
    c.fpEyeH = kDefVrFpEyeH;
    c.fpFoursH = kDefVrFpFoursH;
    c.fpEyeF = kDefVrFpEyeF;
    c.fpFoursF = kDefVrFpFoursF;
    c.fpEaseSec = kDefVrFpEase;
    c.fpSmoothSec = kDefVrFpSmooth;
    c.fpLeanMax = kDefVrFpLeanMax;
    c.fpLeanUp = kDefVrFpLeanUp;
    c.fpBlinkMs = kDefVrFpBlinkMs;
    c.fpBlinkJump = kDefVrFpBlinkJump;
    c.fpMoveDir = kDefVrFpMoveDir;
    c.fpTurnGain = kDefVrFpTurnGain;
    c.fpRigShrink = kDefVrFpRigShrink;
    c.fpHide = kDefVrFpHide;
    c.fpMoochHide = kDefVrFpMoochHide;
    c.fpFlatTest = kDefVrFpFlatTest;
    c.fpBody = kDefVrFpBody;
    c.fpBodyEyeF = kDefVrFpBodyEyeF;
    c.fpShadow = kDefVrFpShadow;
    c.fpBodyJetpack = kDefVrFpBodyJetpack;
    c.fpBodyFlat = kDefVrFpBodyFlat;
    c.fpBodyDbgMask = kDefVrFpBodyDbgMask;
    c.fpBodyDbgBone = kDefVrFpBodyDbgBone;
    c.panels = kDefVrPanels;
    c.hudLock = kDefVrHudLock;
    c.hudDist = kDefVrHudDist;
    c.hudWidth = kDefVrHudWidth;
    c.hudDown = kDefVrHudDown;
    c.projHoldMs = kDefVrProjHoldMs;
    c.hudAlphaFix = kDefVrHudAlphaFix;
    c.fadeInEyes = kDefVrFadeInEyes;
    c.brightInEyes = kDefVrBrightInEyes;
    c.panelFlatTest = kDefVrPanelFlatTest;
    c.hudMarkersInEyes = kDefVrHudMarkersInEyes;
    c.hudMarkerScale = kDefVrHudMarkerScale;
    if (!ini || !ini[0]) return;
    c.enabled = GetPrivateProfileIntW(L"VR", L"Enabled", kDefVrEnabled, ini) != 0;
    wchar_t v[64];
    GetPrivateProfileStringW(L"VR", L"Mode", L"", v, 64, ini);
    TrimW(v);
    c.mode = ParseNamed(v, kModeIni, VRM_COUNT, kDefVrMode);
    GetPrivateProfileStringW(L"VR", L"Backend", L"", v, 64, ini);
    TrimW(v);
    c.backend = ParseNamed(v, kBackendIni, VRB_COUNT, kDefVrBackend);
    GetPrivateProfileStringW(L"VR", L"Loader", L"", v, 64, ini);
    TrimW(v);
    c.loader = ParseNamed(v, kLoaderIni, VRL_COUNT, kDefVrLoader);
    ReadRuntime(ini);
    c.probeSecond = GetPrivateProfileIntW(L"VR", L"ProbeSecondRuntime", kDefVrProbeSecond, ini) != 0;
    c.renderScale100 = ReadRenderScale(ini);
    c.forceWindowed = GetPrivateProfileIntW(L"VR", L"ForceWindowed", kDefVrForceWindowed, ini) != 0;
    int code = 0;
    GetPrivateProfileStringW(L"VR", L"Resolution", L"", v, 64, ini);
    c.resolution = VrParseSize(v, true, &code) ? code : kDefVrResolution;
    GetPrivateProfileStringW(L"VR", L"MirrorWindow", L"", v, 64, ini);
    c.mirror = VrParseSize(v, false, &code) ? code : kDefVrMirror;
    const UINT lg = GetPrivateProfileIntW(L"VR", L"Log", kDefVrLog, ini);
    c.log = lg <= 2 ? lg : kDefVrLog;
    const UINT lm = GetPrivateProfileIntW(L"VR", L"LockMode", kDefVrLockMode, ini);
    c.lockMode = lm < VRLM_COUNT ? lm : kDefVrLockMode;
    s_lockModeRaw = lm;
    // stereo (all live: the Settings rows change them later)
    c.stereo = GetPrivateProfileIntW(L"VR", L"Stereo", kDefVrStereo, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"MirrorMode", L"", v, 64, ini);
    TrimW(v);
    c.mirrorMode = ParseNamed(v, kMirrorModeIni, VRMM_COUNT, kDefVrMirrorMode);
    const int fps = (int)GetPrivateProfileIntW(L"VR", L"MirrorFps", kDefVrMirrorFps, ini);
    c.mirrorFps = fps < 0 ? 0 : fps > (int)kVrMirrorFpsMax ? kVrMirrorFpsMax : (UINT)fps;
    static const wchar_t* const kFovKey[VRFOV_N] = {L"TestFovLeft", L"TestFovRight", L"TestFovUp", L"TestFovDown"};
    for (int k = 0; k < VRFOV_N; k++) c.testFovDeg[k] = ReadFloat(ini, kFovKey[k], VrDefTestFovDeg(k), kVrTestFovMinDeg, kVrTestFovMaxDeg);
    c.testIpdMm = ReadFloat(ini, L"TestIpdMm", kDefVrTestIpdMm, 0.0f, kVrTestIpdMaxMm);
    c.cullMarginDeg = ReadFloat(ini, L"CullMarginDeg", kDefVrCullMarginDeg, 0.0f, kVrCullMarginMaxDeg);
    GetPrivateProfileStringW(L"VR", L"NoiseInVR", L"", v, 64, ini);
    TrimW(v);
    c.noise = ParseNamed(v, kNoiseIni, VRN_COUNT, kDefVrNoise);
    c.glowFix = GetPrivateProfileIntW(L"VR", L"GlowEyeFix", kDefVrGlowFix, ini) != 0;
    c.polyFix = GetPrivateProfileIntW(L"VR", L"PolyEyeFix", kDefVrPolyFix, ini) != 0;
    c.refrFix = GetPrivateProfileIntW(L"VR", L"RefractEyeFix", kDefVrRefrFix, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"FlaresInVR", L"", v, 64, ini);
    TrimW(v);
    c.flares = ParseNamed(v, kFlaresIni, VRFL_COUNT, kDefVrFlares);
    c.flareAlpha = ReadFloat(ini, L"FlareAlphaVR", kDefVrFlareAlpha, 0.0f, 1.0f);
    c.projFix = GetPrivateProfileIntW(L"VR", L"ProjEyeFix", kDefVrProjFix, ini) != 0;
    c.fadeFix = GetPrivateProfileIntW(L"VR", L"FadeEyeFix", kDefVrFadeFix, ini) != 0;
    // headset (all live)
    c.worldScale = ReadFloat(ini, L"WorldScale", kDefVrWorldScale, kVrWorldScaleMin, kVrWorldScaleMax);
    c.followRuntimeRes = GetPrivateProfileIntW(L"VR", L"FollowRuntimeResolution", kDefVrFollowRes, ini) != 0;
    c.allowAboveMax = GetPrivateProfileIntW(L"VR", L"AllowAboveRuntimeMax", kDefVrAllowAboveMax, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"Space", L"", v, 64, ini);
    TrimW(v);
    c.space = ParseNamed(v, kSpaceIni, VRSP_COUNT, kDefVrSpace);
    // Mooch steering (all live)
    GetPrivateProfileStringW(L"VR", L"MoochSteer", L"", v, 64, ini);
    TrimW(v);
    c.moochSteer = ParseNamed(v, kMoochSteerIni, VRMS_COUNT, kDefVrMoochSteer);
    GetPrivateProfileStringW(L"VR", L"MoochView", L"", v, 64, ini);
    TrimW(v);
    c.moochView = ParseNamed(v, kMoochViewIni, VRMV_COUNT, kDefVrMoochView);
    GetPrivateProfileStringW(L"VR", L"MoochPitchShape", L"", v, 64, ini);
    TrimW(v);
    c.moochShape = ParseNamed(v, kMoochShapeIni, VRMP_COUNT, kDefVrMoochShape);
    GetPrivateProfileStringW(L"VR", L"MoochChaseYaw", L"", v, 64, ini);
    TrimW(v);
    c.moochChaseYaw = ParseNamed(v, kMoochChaseYawIni, VRMY_COUNT, kDefVrMoochChaseYaw);
    c.moochPitchDzDeg = ReadFloat(ini, L"MoochPitchDeadzoneDeg", kDefVrMoochPitchDz, kVrMoochPitchDzMin, kVrMoochPitchDzMax);
    c.moochPitchGain = ReadFloat(ini, L"MoochPitchGain", kDefVrMoochPitchGain, kVrMoochPitchGainMin, kVrMoochPitchGainMax);
    c.moochMaxClimbDeg = ReadFloat(ini, L"MoochMaxClimbDeg", kDefVrMoochMaxClimb, kVrMoochMaxClimbMin, kVrMoochMaxClimbMax);
    c.moochEngage = GetPrivateProfileIntW(L"VR", L"MoochPitchEngage", kDefVrMoochEngage, ini) != 0;
    c.moochYawLimitDeg = ReadFloat(ini, L"MoochPitchYawLimitDeg", kDefVrMoochYawLimit, kVrMoochYawLimitMin, kVrMoochYawLimitMax);
    c.moochYawDzDeg = ReadFloat(ini, L"MoochYawDeadzoneDeg", kDefVrMoochYawDz, kVrMoochYawDzMin, kVrMoochYawDzMax);
    c.moochTurnGain = ReadFloat(ini, L"MoochTurnGain", kDefVrMoochTurnGain, kVrMoochTurnGainMin, kVrMoochTurnGainMax);
    c.moochOnlyMoving = GetPrivateProfileIntW(L"VR", L"MoochSteerOnlyMoving", kDefVrMoochOnlyMoving, ini) != 0;
    c.moochChaseDist = ReadFloat(ini, L"MoochChaseDist", kDefVrMoochChaseDist, kVrMoochChaseDistMin, kVrMoochChaseDistMax);
    c.moochRaiseDeg = ReadFloat(ini, L"MoochChaseRaiseDeg", kDefVrMoochRaise, kVrMoochRaiseMin, kVrMoochRaiseMax);
    c.moochParallaxDeg = ReadFloat(ini, L"MoochParallaxMaxDeg", kDefVrMoochParallax, kVrMoochParallaxMin, kVrMoochParallaxMax);
    c.moochLeanMax = ReadFloat(ini, L"MoochLeanMax", kDefVrMoochLeanMax, kVrMoochLeanMaxMin, kVrMoochLeanMaxMax);
    c.moochSettleSec = ReadFloat(ini, L"MoochLeanSettleSec", kDefVrMoochSettle, kVrMoochSettleMin, kVrMoochSettleMax);
    // first person (all live; also read with Enabled=0: the stance flat test)
    c.firstPerson = GetPrivateProfileIntW(L"VR", L"FirstPerson", kDefVrFirstPerson, ini) != 0;
    c.fpUpright = GetPrivateProfileIntW(L"VR", L"FpUpright", kDefVrFpUpright, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"FpStanceMethod", L"", v, 64, ini);
    TrimW(v);
    c.fpMethod = ParseNamed(v, kFpMethodIni, VRFM_COUNT, kDefVrFpMethod);
    GetPrivateProfileStringW(L"VR", L"FpFoursMode", L"", v, 64, ini);
    TrimW(v);
    c.fpFoursMode = ParseNamed(v, kFpFoursModeIni, VRF4_COUNT, kDefVrFpFoursMode);
    c.fpAutoUpSec = ReadFloat(ini, L"FpFoursAutoUpSec", kDefVrFpAutoUp, kVrFpAutoUpMin, kVrFpAutoUpMax);
    GetPrivateProfileStringW(L"VR", L"FpFoursStayStopped", L"", v, 64, ini);
    TrimW(v);
    c.fpStayStopped = ParseNamed(v, kFpStayStoppedIni, VRFT_COUNT, kDefVrFpStayStopped);
    c.fpClearOnBoost = GetPrivateProfileIntW(L"VR", L"FpFoursClearOnBoost", kDefVrFpClearOnBoost, ini) != 0;
    c.fpPostBoostRun = GetPrivateProfileIntW(L"VR", L"FpPostBoostRun", kDefVrFpPostBoostRun, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"FpEyeSource", L"", v, 64, ini);
    TrimW(v);
    c.fpEyeSource = ParseNamed(v, kFpEyeSourceIni, VRFE_COUNT, kDefVrFpEyeSource);
    c.fpEyeH = ReadFloat(ini, L"FpEyeHeight", kDefVrFpEyeH, kVrFpEyeHMin, kVrFpEyeHMax);
    c.fpFoursH = ReadFloat(ini, L"FpFoursEyeHeight", kDefVrFpFoursH, kVrFpFoursHMin, kVrFpFoursHMax);
    c.fpEyeF = ReadFloat(ini, L"FpEyeForward", kDefVrFpEyeF, kVrFpEyeFMin, kVrFpEyeFMax);
    c.fpFoursF = ReadFloat(ini, L"FpFoursEyeForward", kDefVrFpFoursF, kVrFpFoursFMin, kVrFpFoursFMax);
    c.fpEaseSec = ReadFloat(ini, L"FpStanceEaseSec", kDefVrFpEase, kVrFpEaseMin, kVrFpEaseMax);
    c.fpSmoothSec = ReadFloat(ini, L"FpEyeSmoothSec", kDefVrFpSmooth, kVrFpSmoothMin, kVrFpSmoothMax);
    c.fpLeanMax = ReadFloat(ini, L"FpLeanMax", kDefVrFpLeanMax, kVrFpLeanMaxMin, kVrFpLeanMaxMax);
    c.fpLeanUp = ReadFloat(ini, L"FpLeanMaxUp", kDefVrFpLeanUp, kVrFpLeanUpMin, kVrFpLeanUpMax);
    const int blink = (int)GetPrivateProfileIntW(L"VR", L"FpBlinkMs", kDefVrFpBlinkMs, ini);
    c.fpBlinkMs = blink < 0 ? 0 : blink > (int)kVrFpBlinkMsMax ? kVrFpBlinkMsMax : (UINT)blink;
    c.fpBlinkJump = ReadFloat(ini, L"FpBlinkJump", kDefVrFpBlinkJump, kVrFpBlinkJumpMin, kVrFpBlinkJumpMax);
    GetPrivateProfileStringW(L"VR", L"FpMoveDir", L"", v, 64, ini);
    TrimW(v);
    c.fpMoveDir = ParseNamed(v, kFpMoveDirIni, VRFD_COUNT, kDefVrFpMoveDir);
    c.fpTurnGain = ReadFloat(ini, L"FpTurnGain", kDefVrFpTurnGain, kVrFpTurnGainMin, kVrFpTurnGainMax);
    // FpRigShrink: 0 = off, else 0.02 .. 1
    c.fpRigShrink = ReadFloat(ini, L"FpRigShrink", kDefVrFpRigShrink, 0.0f, kVrFpRigShrinkMax);
    if (c.fpRigShrink > 0.0f && c.fpRigShrink < kVrFpRigShrinkMin) c.fpRigShrink = kVrFpRigShrinkMin;
    GetPrivateProfileStringW(L"VR", L"FpHide", L"", v, 64, ini);
    TrimW(v);
    c.fpHide = ParseNamed(v, kFpHideIni, VRFH_COUNT, kDefVrFpHide);
    c.fpMoochHide = ReadFloat(ini, L"FpMoochHideDist", kDefVrFpMoochHide, kVrFpMoochHideMin, kVrFpMoochHideMax);
    c.fpFlatTest = GetPrivateProfileIntW(L"VR", L"FpStanceFlatTest", kDefVrFpFlatTest, ini) != 0;
    // visible body (all live; also read with Enabled=0)
    GetPrivateProfileStringW(L"VR", L"FpBody", L"", v, 64, ini);
    TrimW(v);
    c.fpBody = ParseNamed(v, kFpBodyIni, VRFB_COUNT, kDefVrFpBody);
    c.fpBodyEyeF = ReadFloat(ini, L"FpBodyEyeForward", kDefVrFpBodyEyeF, kVrFpEyeFMin, kVrFpEyeFMax);
    GetPrivateProfileStringW(L"VR", L"FpShadow", L"", v, 64, ini);
    TrimW(v);
    c.fpShadow = ParseNamed(v, kFpShadowIni, VRFSH_COUNT, kDefVrFpShadow);
    c.fpBodyJetpack = GetPrivateProfileIntW(L"VR", L"FpBodyJetpack", kDefVrFpBodyJetpack, ini) != 0;
    c.fpBodyFlat = GetPrivateProfileIntW(L"VR", L"FpBodyFlatTest", kDefVrFpBodyFlat, ini) != 0;
    const int dm = (int)GetPrivateProfileIntW(L"VR", L"FpBodyDebugMask", kDefVrFpBodyDbgMask, ini);
    c.fpBodyDbgMask = dm < 0 ? 0 : dm > (int)kVrFpBodyDbgMaskMax ? kVrFpBodyDbgMaskMax : (UINT)dm;
    const int db = (int)GetPrivateProfileIntW(L"VR", L"FpBodyDebugBone", kDefVrFpBodyDbgBone, ini);
    c.fpBodyDbgBone = db >= 0 && db <= (int)kVrFpBodyDbgBoneMax ? (UINT)db : kDefVrFpBodyDbgBone; // anything else = off
    // panels (all live)
    c.panels = GetPrivateProfileIntW(L"VR", L"Panels", kDefVrPanels, ini) != 0;
    GetPrivateProfileStringW(L"VR", L"HudLock", L"", v, 64, ini);
    TrimW(v);
    c.hudLock = ParseNamed(v, kHudLockIni, VRPL_COUNT, kDefVrHudLock);
    c.hudDist = ReadFloat(ini, L"HudDistance", kDefVrHudDist, kVrHudDistMin, kVrHudDistMax);
    c.hudWidth = ReadFloat(ini, L"HudWidth", kDefVrHudWidth, kVrHudWidthMin, kVrHudWidthMax);
    c.hudDown = ReadFloat(ini, L"HudDown", kDefVrHudDown, kVrHudDownMin, kVrHudDownMax);
    const int ph = (int)GetPrivateProfileIntW(L"VR", L"ProjHoldMs", kDefVrProjHoldMs, ini);
    c.projHoldMs = ph < 0 ? 0 : ph > (int)kVrProjHoldMsMax ? kVrProjHoldMsMax : (UINT)ph;
    c.hudAlphaFix = GetPrivateProfileIntW(L"VR", L"Hud2dAlphaFix", kDefVrHudAlphaFix, ini) != 0;
    c.fadeInEyes = GetPrivateProfileIntW(L"VR", L"FadeInEyes", kDefVrFadeInEyes, ini) != 0;
    c.brightInEyes = GetPrivateProfileIntW(L"VR", L"BrightnessInEyes", kDefVrBrightInEyes, ini) != 0;
    c.panelFlatTest = GetPrivateProfileIntW(L"VR", L"PanelFlatTest", kDefVrPanelFlatTest, ini) != 0;
    c.hudMarkersInEyes = GetPrivateProfileIntW(L"VR", L"HudMarkersInEyes", kDefVrHudMarkersInEyes, ini) != 0;
    c.hudMarkerScale = ReadFloat(ini, L"HudMarkerScale", kDefVrHudMarkerScale, kVrHudMarkerScaleMin, kVrHudMarkerScaleMax);
}

// DllMain, after the proxy's version line (no other thread runs yet): the config as read, only with Enabled=1
void VrCoreLogConfig() {
    const VrConfig& c = g_vr.cfg;
    if (!c.enabled) return;
    char res[24], mir[24], path[MAX_PATH * 3 + 40];
    VrSizeText(c.resolution, true, res, sizeof(res));
    VrSizeText(c.mirror, false, mir, sizeof(mir));
    path[0] = 0;
    if (c.runtime == VRR_PATH) {
        char p[MAX_PATH * 3];
        if (!WideCharToMultiByte(CP_UTF8, 0, c.runtimePath, -1, p, sizeof(p), NULL, NULL)) strncpy_s(p, sizeof(p), "?", _TRUNCATE);
        const bool found = GetFileAttributesW(c.runtimePath) != INVALID_FILE_ATTRIBUTES;
        _snprintf_s(path, sizeof(path), _TRUNCATE, " \"%s\"%s", p, found ? "" : " (file not found)");
    }
    VrLog("vr: [VR] Enabled=1 Mode=%s Backend=%s Loader=%s Runtime=%s%s ProbeSecondRuntime=%u ForceWindowed=%u Resolution=%s "
          "RenderScale=%u.%02u MirrorWindow=%s Log=%u LockMode=%u (%s)",
          VrModeName(c.mode), VrBackendName(c.backend), VrLoaderName(c.loader), VrRuntimeSelName(c.runtime), path, c.probeSecond,
          c.forceWindowed, res, c.renderScale100 / 100, c.renderScale100 % 100, mir, c.log,
          c.lockMode, c.lockMode == VRLM_DYNAMIC ? "dynamic" : c.lockMode == VRLM_DISCARD ? "discard" : "upload");
    VrLog("vr: [VR] Stereo=%u MirrorMode=%s MirrorFps=%u TestFov=L%.1f R%.1f U%.1f D%.1f TestIpdMm=%.1f CullMarginDeg=%.1f "
          "NoiseInVR=%s GlowEyeFix=%u PolyEyeFix=%u RefractEyeFix=%u FlaresInVR=%s FlareAlphaVR=%.2f ProjEyeFix=%u "
          "FadeEyeFix=%u",
          c.stereo, VrMirrorModeName(c.mirrorMode), c.mirrorFps, c.testFovDeg[VRFOV_LEFT], c.testFovDeg[VRFOV_RIGHT],
          c.testFovDeg[VRFOV_UP], c.testFovDeg[VRFOV_DOWN], c.testIpdMm, c.cullMarginDeg, VrNoiseName(c.noise), c.glowFix,
          c.polyFix, c.refrFix, VrFlaresName(c.flares), c.flareAlpha, c.projFix, c.fadeFix);
    VrLog("vr: [VR] WorldScale=%.3f FollowRuntimeResolution=%u AllowAboveRuntimeMax=%u Space=%s", c.worldScale,
          c.followRuntimeRes, c.allowAboveMax, VrSpaceSelName(c.space));
    VrLog("vr: [VR] MoochSteer=%s MoochView=%s MoochPitchShape=%s MoochPitchDeadzoneDeg=%.1f MoochPitchGain=%.2f "
          "MoochMaxClimbDeg=%.1f MoochPitchEngage=%u MoochPitchYawLimitDeg=%.1f MoochYawDeadzoneDeg=%.1f MoochTurnGain=%.2f "
          "MoochSteerOnlyMoving=%u MoochChaseDist=%.3f MoochChaseRaiseDeg=%.1f MoochChaseYaw=%s MoochParallaxMaxDeg=%.1f "
          "MoochLeanMax=%.3f MoochLeanSettleSec=%.1f",
          VrMoochSteerName(c.moochSteer), VrMoochViewName(c.moochView), VrMoochShapeName(c.moochShape), c.moochPitchDzDeg,
          c.moochPitchGain, c.moochMaxClimbDeg, c.moochEngage, c.moochYawLimitDeg, c.moochYawDzDeg, c.moochTurnGain,
          c.moochOnlyMoving, c.moochChaseDist, c.moochRaiseDeg, VrMoochChaseYawName(c.moochChaseYaw), c.moochParallaxDeg,
          c.moochLeanMax, c.moochSettleSec);
    VrLog("vr: [VR] FirstPerson=%u FpUpright=%u FpStanceMethod=%s FpFoursMode=%s FpFoursAutoUpSec=%.1f "
          "FpFoursStayStopped=%s FpFoursClearOnBoost=%u FpPostBoostRun=%u FpEyeSource=%s FpEyeHeight=%.3f FpFoursEyeHeight=%.3f FpEyeForward=%.3f FpFoursEyeForward=%.3f "
          "FpStanceEaseSec=%.2f FpEyeSmoothSec=%.2f FpLeanMax=%.2f FpLeanMaxUp=%.2f FpBlinkMs=%u FpBlinkJump=%.2f "
          "FpMoveDir=%s FpTurnGain=%.2f FpRigShrink=%.3f FpHide=%s FpMoochHideDist=%.3f FpStanceFlatTest=%u",
          c.firstPerson, c.fpUpright, VrFpMethodName(c.fpMethod), VrFpFoursModeName(c.fpFoursMode), c.fpAutoUpSec,
          VrFpStayStoppedName(c.fpStayStopped), c.fpClearOnBoost, c.fpPostBoostRun, VrFpEyeSourceName(c.fpEyeSource), c.fpEyeH, c.fpFoursH, c.fpEyeF, c.fpFoursF, c.fpEaseSec,
          c.fpSmoothSec, c.fpLeanMax, c.fpLeanUp, c.fpBlinkMs, c.fpBlinkJump, VrFpMoveDirName(c.fpMoveDir), c.fpTurnGain,
          c.fpRigShrink, VrFpHideName(c.fpHide), c.fpMoochHide, c.fpFlatTest);
    VrLog("vr: [VR] FpBody=%s FpBodyEyeForward=%.3f FpShadow=%s FpBodyJetpack=%u FpBodyFlatTest=%u FpBodyDebugMask=%u "
          "FpBodyDebugBone=%u",
          VrBodyModeName(c.fpBody), c.fpBodyEyeF, VrBodyShadowName(c.fpShadow), c.fpBodyJetpack, c.fpBodyFlat, c.fpBodyDbgMask,
          c.fpBodyDbgBone);
    VrLog("vr: [VR] Panels=%u HudLock=%s HudDistance=%.2f HudWidth=%.2f HudDown=%.2f ProjHoldMs=%u Hud2dAlphaFix=%u "
          "FadeInEyes=%u BrightnessInEyes=%u HudMarkersInEyes=%u HudMarkerScale=%.2f PanelFlatTest=%u",
          c.panels, VrHudLockName(c.hudLock), c.hudDist, c.hudWidth, c.hudDown, c.projHoldMs, c.hudAlphaFix, c.fadeInEyes,
          c.brightInEyes, c.hudMarkersInEyes, c.hudMarkerScale, c.panelFlatTest);
    if (s_runtimeWhy[0]) VrLog("vr: [VR] Runtime path not used: %s (Runtime=%s)", s_runtimeWhy, VrRuntimeSelName(c.runtime));
    if (s_lockModeRaw != c.lockMode)
        VrLog("vr: [VR] LockMode=%u is not a mode (0 dynamic, 1 upload, 2 discard): upload", s_lockModeRaw);
    if (c.backend != VRB_OPENXR) VrLog("vr: Backend=%s is not available in this build; openxr is used", VrBackendName(c.backend));
    if (c.loader == VRL_KHRONOS) VrLog("vr: Loader=khronos is not available in this build; direct negotiation is used");
}

// Main thread, once (d3d9proxy.cpp OnDeviceReady): Mode=Probe starts the startup probe; the other modes log what runs
void VrCoreOnDeviceReady() {
    static bool s_done = false;
    if (s_done) return;
    s_done = true;
    if (!g_vr.cfg.enabled) return;
    if (g_vr.cfg.mode == VRM_PROBE) {
        char err[160] = "";
        if (!VrXrStartProbe("startup", err, sizeof(err))) VrLog("vr: startup probe not started: %s", err[0] ? err : "?");
        return;
    }
    if (g_vr.cfg.mode == VRM_AUTO) VrLog("vr: Mode=Auto: Enter VR runs at the first level while SteamVR runs");
    else VrLog("vr: Mode=OnDemand: Settings > VR \"Enter VR\" starts a headset session");
}

// ============================================================================================
// Log, lock, snapshot
// ============================================================================================
void VrLog(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    Log("%s", line);
    if (!g_gpActive) return; // the MCP log.tail ring exists only with the overlay
    char tagged[1100];
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snprintf_s(tagged, sizeof(tagged), _TRUNCATE, "[%02u:%02u:%02u.%03u] %s", st.wHour, st.wMinute, st.wSecond,
                st.wMilliseconds, line);
    GPRpcOnLogLine(tagged);
}

void VrLock() { if (s_csInit) EnterCriticalSection(&s_cs); }
void VrUnlock() { if (s_csInit) LeaveCriticalSection(&s_cs); }

// Every text array of a copy ends in a NUL, whatever its writer left there: readers may pass the copy's texts to "%s".
#define VR_TERM(a) ((a)[sizeof(a) - 1] = 0)
static void TerminateTexts(GPVrState* s) {
    for (int g = 0; g < VRG_COUNT; g++) VR_TERM(s->gate[g].why);
    VR_TERM(s->d3d.exWhy);
    VR_TERM(s->d3d.adapterDesc);
    VR_TERM(s->d3d.loaderGateWhy);
    for (int i = 0; i < VRSITE_N; i++) VR_TERM(s->d3d.managedSites[i].module);
    VR_TERM(s->size.waitWhy);
    VR_TERM(s->size.lastResult);
    for (int i = 0; i < VRVA_N; i++) VR_TERM(s->va.s[i].why);
    VrProbeStatus& p = s->probe;
    VR_TERM(p.why);
    VR_TERM(p.error);
    for (int k = 0; k < 2; k++) {
        VrProbePass& q = p.pass[k];
        VR_TERM(q.why); VR_TERM(q.manifest); VR_TERM(q.library); VR_TERM(q.manifestName); VR_TERM(q.runtimeName);
        VR_TERM(q.systemName); VR_TERM(q.error);
        for (int j = 0; j < VRX_N; j++) VR_TERM(q.ext[j]);
    }
    VR_TERM(p.d3d11Adapter); VR_TERM(p.d3d11Why); VR_TERM(p.d3d11XrAdapter); VR_TERM(p.shareWhy);
    for (int i = 0; i < VRSHF_N; i++) VR_TERM(p.share[i].note);
    VR_TERM(p.vaBefore.why); VR_TERM(p.vaLoaded.why); VR_TERM(p.vaAfter.why);
    VR_TERM(s->share.why);
    VrStereoStatus& t = s->stereo;
    VR_TERM(t.gate.why); VR_TERM(t.why); VR_TERM(t.selfTest.detail); VR_TERM(t.asym.detail); VR_TERM(t.cullWhy);
    VR_TERM(t.mirrorWhy); VR_TERM(t.faultWhere); VR_TERM(t.polyGate.why); VR_TERM(t.refrGate.why);
    VR_TERM(t.flareGate.why); VR_TERM(t.projGate.why); VR_TERM(t.fadeGate.why); VR_TERM(t.probeGate.why);
    VR_TERM(s->tick.why);
    VR_TERM(s->tick.lock.modeWhy);
    VrXrStatus& x = s->xr;
    VR_TERM(x.stage); VR_TERM(x.why); VR_TERM(x.selWhy); VR_TERM(x.manifest); VR_TERM(x.library); VR_TERM(x.runtimeName);
    VR_TERM(x.systemName); VR_TERM(x.d3d11Adapter);
    VR_TERM(s->mode.why); VR_TERM(s->mode.autoWhy);
    VR_TERM(s->loop.gate.why); VR_TERM(s->loop.faultWhere);
    VR_TERM(s->mooch.why); VR_TERM(s->mooch.gateWhy); VR_TERM(s->mooch.faultWhere);
    VrFpStatus& f = s->fp;
    VR_TERM(f.why); VR_TERM(f.gateWhy); VR_TERM(f.faultWhere); VR_TERM(f.stanceWhy); VR_TERM(f.castWhy);
    VR_TERM(f.shrinkWhy); VR_TERM(f.blinkWhy); VR_TERM(f.stopGateWhy); VR_TERM(f.stopWhy);
    VrBodyStatus& b = s->body;
    VR_TERM(b.why); VR_TERM(b.gateWhy); VR_TERM(b.modelWhy); VR_TERM(b.editSkipWhy); VR_TERM(b.flatWhy); VR_TERM(b.faultWhere);
    for (int p = 0; p < VRBP_N; p++) VR_TERM(b.part[p].why);
}
#undef VR_TERM

void VrSnapshot(GPVrState* out) {
    if (!out) return;
    VrLock();
    memcpy(out, &g_vr, sizeof(*out));
    VrUnlock();
    TerminateTexts(out); // on the copy, outside the lock
}

// ============================================================================================
// Address-space samples
// ============================================================================================
// VirtualQuery walk from the lowest to the highest application address: free total, largest free block, free regions,
// committed and reserved totals (MB, rounded down). No lock, no log.
void VrVaSampleNow(VrVaSample* out, const char* why) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const unsigned long long lo = (ULONG_PTR)si.lpMinimumApplicationAddress;
    const unsigned long long top = (unsigned long long)(ULONG_PTR)si.lpMaximumApplicationAddress + 1; // exclusive
    unsigned long long freeB = 0, largest = 0, commit = 0, reserve = 0;
    UINT nFree = 0;
    unsigned long long p = lo;
    for (int guard = 0; p < top && guard < 200000; guard++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)(ULONG_PTR)p, &mbi, sizeof(mbi))) break;
        const unsigned long long base = (ULONG_PTR)mbi.BaseAddress;
        const unsigned long long end = base + mbi.RegionSize;
        if (end <= p) break;
        const unsigned long long a = base < lo ? lo : base, b = end > top ? top : end;
        const unsigned long long size = b > a ? b - a : 0;
        if (mbi.State == MEM_FREE) {
            freeB += size;
            nFree++;
            if (size > largest) largest = size;
        } else if (mbi.State == MEM_COMMIT) commit += size;
        else if (mbi.State == MEM_RESERVE) reserve += size;
        p = end;
    }
    out->tick = GetTickCount();
    out->freeMB = (UINT)(freeB >> 20);
    out->largestMB = (UINT)(largest >> 20);
    out->freeRegions = nFree;
    out->commitMB = (UINT)(commit >> 20);
    out->reserveMB = (UINT)(reserve >> 20);
    strncpy_s(out->why, sizeof(out->why), why ? why : "", _TRUNCATE);
}

void VrVaLog(const char* why) {
    VrVaSample s;
    VrVaSampleNow(&s, why); // outside the lock
    VrLock();
    g_vr.va.s[g_vr.va.n % VRVA_N] = s;
    g_vr.va.n++;
    VrUnlock();
    VrLog("vr: VA %s: free %u MB, largest %u MB (%u free regions), committed %u MB, reserved %u MB", why ? why : "", s.freeMB,
          s.largestMB, s.freeRegions, s.commitMB, s.reserveMB);
}

// ============================================================================================
// VR mode controller (main thread; VrCoreVrFrame at every Present on the alive Ex device)
// ============================================================================================
static const DWORD kRateTarget = 0x0090C290;  // the limiter's target rate (the stock limiter's cap; FPSLimit writes it)
static const DWORD kMoviePtr = 0x00AAA258;    // movie player object, 0 = no movie (a movie writes 60 to the target)
static const DWORD kXdPtr = 0x0099B5EC;       // XDisplay: byte XD+0x90 = the game's own windowed mode
static const DWORD kRetryMs = 3000, kFollowStableMs = 500;
static const UINT kRetryMax = 3;

static VrModeStatus s_mode;      // published to g_vr.mode on change
static bool s_modeDirty;
static VrXrStatus s_xr;          // the frame's copy of g_vr.xr (taken under VrLock)
static DWORD s_retryTick;        // RETRY: when it started
static bool s_unlockAsked;       // RESTORING: the request for the game size is out
// eye-size follow: the values of the last request, and the current values with the time they were first seen
static bool s_reqValid;
static int s_reqRes, s_seenRes;
static UINT s_reqScale, s_seenScale, s_reqSerial, s_seenSerial;
static DWORD s_seenTick;

const char* VrModeStateName(int st) {
    static const char* const kName[VRMODE_COUNT] = {"off", "starting", "sizing", "ready", "running", "paused", "retry",
                                                    "exiting", "restoring"};
    return st >= 0 && st < VRMODE_COUNT ? kName[st] : "?";
}

// SEH-guarded game memory access (no game call inside). 1 = done, 0 = not readable, -1 = exception.
static int CoreRd32(DWORD a, DWORD* v) {
    __try {
        if (!Readable((const void*)a, 4)) return 0;
        *v = Rd(a);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int CoreWr32(DWORD a, DWORD v) {
    __try {
        if (!Readable((const void*)a, 4)) return 0;
        *(volatile DWORD*)a = v;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int CoreRdXd90(BYTE* b) {
    __try {
        const DWORD xd = Rd(kXdPtr);
        if (!xd || !Readable((const void*)(xd + 0x90), 1)) return 0;
        *b = *(const volatile BYTE*)(xd + 0x90);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int CoreFlow() {
    __try {
        return GameFlowId();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void ModeSet(int st) {
    if (s_mode.state == st) return;
    s_mode.state = st;
    s_mode.stateTick = GetTickCount();
    s_modeDirty = true;
}
static void ModeWhy(const char* why) {
    _snprintf_s(s_mode.why, sizeof(s_mode.why), _TRUNCATE, "%s", why ? why : "");
    s_modeDirty = true;
}
static void ModePublish() {
    if (!s_modeDirty) return;
    VrLock();
    g_vr.mode = s_mode;
    VrUnlock();
    s_modeDirty = false;
}
static void XrCopy() {
    VrLock();
    memcpy(&s_xr, &g_vr.xr, sizeof(s_xr));
    VrUnlock();
    s_xr.why[sizeof(s_xr.why) - 1] = 0;
    s_xr.stage[sizeof(s_xr.stage) - 1] = 0;
}
static bool XrAlive(int phase) { return phase == VRXP_BRINGUP || phase == VRXP_SESSION || phase == VRXP_TEARDOWN; }

// ---- [0x90C290] (F3): the headset rate while a session runs, the saved value back at the end (after a movie) ----
static void RateSetTry() {
    if (s_mode.rateSet) return;
    const float hz = g_vr.loop.hmdHz; // published by the VR limiter at once when it changes
    if (!(hz > 0.0f)) return;
    DWORD movie = 1, cur = 0;
    if (CoreRd32(kMoviePtr, &movie) <= 0 || movie) return; // the movie player owns the target meanwhile
    if (CoreRd32(kRateTarget, &cur) <= 0) return;
    int ours = (int)(hz + 0.5f);
    if (ours < 30) ours = 30;
    if (ours > 240) ours = 240;
    if (CoreWr32(kRateTarget, (DWORD)ours) <= 0) return;
    s_mode.rateSaved = (int)cur;
    s_mode.rateOurs = ours;
    s_mode.rateSet = true;
    s_mode.rateRestorePending = false;
    s_modeDirty = true;
    VrLog("vr-mode: limiter target [0x90C290] %d -> %d (headset %.2f Hz)", (int)cur, ours, hz);
}
static void RateRestore() {
    if (!s_mode.rateSet) return;
    DWORD movie = 0, cur = 0;
    if (CoreRd32(kMoviePtr, &movie) > 0 && movie) {
        if (!s_mode.rateRestorePending) VrLog("vr-mode: limiter target restore waits for the movie to end");
        s_mode.rateRestorePending = true;
        s_modeDirty = true;
        return;
    }
    const int rd = CoreRd32(kRateTarget, &cur);
    if (rd > 0 && (int)cur == s_mode.rateOurs) {
        CoreWr32(kRateTarget, (DWORD)s_mode.rateSaved);
        VrLog("vr-mode: limiter target [0x90C290] back to %d", s_mode.rateSaved);
    } else if (rd > 0) VrLog("vr-mode: limiter target [0x90C290] holds %d (not %d): left as it is", (int)cur, s_mode.rateOurs);
    s_mode.rateSet = false;
    s_mode.rateRestorePending = false;
    s_modeDirty = true;
}

// ---- end of a stint ----
// The session is gone (OFF / FAILED): F1 back to the game's call, [0x90C290] back, a size request that has not run yet
// dropped (no Reset), then the game size (RESTORING: after a running switch, or with the lock on) or OFF.
// Stereo follows [VR] Stereo again (VrCoreWantsStereo is false from here on).
static void StintEnd() {
    VrMoochRelease(s_mode.why[0] ? s_mode.why : "VR ended"); // a flight the Mooch steering owns: RELEASING
    VrFpRelease(s_mode.why[0] ? s_mode.why : "VR ended");    // first person: rig shrink off, hidden items / tunables /
                                                             // a held all-fours stop back
    VrBodyRelease(s_mode.why[0] ? s_mode.why : "VR ended");  // visible body: edits / masks back, patch sites disarmed
    if (!VrLoopArm(false)) VrLog("vr-mode: F1 site not restored (see the vr-loop line)");
    RateRestore();
    s_unlockAsked = false;
    VrD3d9DropQueuedSize("VR ends");
    if (g_vr.size.lock || g_vr.size.state != VRSW_IDLE) ModeSet(VRMODE_RESTORING);
    else {
        ModeSet(VRMODE_OFF);
        VrLog("vr-mode: VR off");
    }
}
// An end with a reason (counts fails): a live session is asked to end first (EXITING), else the stint ends at once
static void ModeFail(const char* why) {
    s_mode.fails++;
    ModeWhy(why);
    VrLog("vr-mode: VR ends: %s", why);
    if (XrAlive(s_xr.phase)) {
        if (s_xr.phase != VRXP_TEARDOWN) VrXrRequestExit(why);
        ModeSet(VRMODE_EXITING);
    } else StintEnd();
}

// ---- eye size ----
// Records the values of a request (or of a decision not to request)
static void SizeReqNote(UINT serial) {
    s_reqValid = true;
    s_reqRes = s_seenRes = g_vr.cfg.resolution;
    s_reqScale = s_seenScale = g_vr.cfg.renderScale100;
    s_reqSerial = s_seenSerial = serial;
    s_seenTick = GetTickCount();
}

// STARTING: the runtime's recommended size is known -> the eye size (Resolution=game: none)
static void SizeStart() {
    if (g_vr.cfg.resolution == VRSZ_GAME) {
        SizeReqNote(s_xr.viewSerial);
        ModeSet(VRMODE_READY);
        VrLog("vr-mode: Resolution=game: no eye-size switch");
        return;
    }
    if (g_vr.size.state != VRSW_IDLE) return; // a switch is queued or running: wait for it
    const bool lockWasOn = g_vr.size.lock;
    UINT w = 0, h = 0;
    const char* sw = VrD3d9SizeWhy(VRREQ_LOCK, &w, &h);
    s_mode.viewSerial = s_xr.viewSerial;
    if (!sw) {
        const char* r = VrD3d9RequestSize(VRREQ_LOCK);
        if (r) {
            char t[160];
            _snprintf_s(t, sizeof(t), _TRUNCATE, "eye size: %s", r);
            ModeFail(t);
            return;
        }
        s_mode.lockedByVr = !lockWasOn;
        s_mode.targetW = w;
        s_mode.targetH = h;
        SizeReqNote(s_xr.viewSerial);
        ModeSet(VRMODE_SIZING);
        VrLog("vr-mode: eye size %ux%u requested (runtime recommends %ux%u, RenderScale %u.%02u)", w, h, s_xr.recW, s_xr.recH,
              g_vr.cfg.renderScale100 / 100, g_vr.cfg.renderScale100 % 100);
    } else if (!strncmp(sw, "already locked at", 17)) {
        s_mode.targetW = g_vr.size.lockW;
        s_mode.targetH = g_vr.size.lockH;
        SizeReqNote(s_xr.viewSerial);
        ModeSet(VRMODE_READY);
        VrLog("vr-mode: eye size %ux%u in place", g_vr.size.lockW, g_vr.size.lockH);
    } else {
        char t[160];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "eye size: %s", sw);
        ModeFail(t);
    }
    s_modeDirty = true;
}

// READY / RUNNING / PAUSED: a change of Resolution, RenderScale or (Resolution=auto, FollowRuntimeResolution) the runtime's
// recommended size switches the eye size again, once the new values have held for 0.5 s and no switch is queued
static void SizeFollow() {
    if (g_vr.size.state != VRSW_IDLE) return;
    const int res = g_vr.cfg.resolution;
    const UINT scale = g_vr.cfg.renderScale100;
    const UINT serial = (res == VRSZ_AUTO && g_vr.cfg.followRuntimeRes) ? s_xr.viewSerial : s_reqSerial;
    if (s_reqValid && res == s_reqRes && scale == s_reqScale && serial == s_reqSerial) return;
    const DWORD now = GetTickCount();
    if (res != s_seenRes || scale != s_seenScale || serial != s_seenSerial) {
        s_seenRes = res;
        s_seenScale = scale;
        s_seenSerial = serial;
        s_seenTick = now;
        return;
    }
    if (now - s_seenTick < kFollowStableMs) return;
    const bool viewChange = serial != s_reqSerial;
    SizeReqNote(serial);
    s_mode.viewSerial = serial;
    s_modeDirty = true;
    if (res == VRSZ_GAME) {
        if (!g_vr.size.lock) return;
        const char* r = VrD3d9RequestSize(VRREQ_UNLOCK);
        if (r) VrLog("vr-mode: Resolution=game: no request for the game size: %s", r);
        else VrLog("vr-mode: Resolution=game: back to the game size");
        return;
    }
    UINT w = 0, h = 0;
    const char* sw = VrD3d9SizeWhy(VRREQ_LOCK, &w, &h);
    if (sw) {
        if (strncmp(sw, "already locked at", 17)) VrLog("vr-mode: eye size not switched: %s", sw);
        return;
    }
    const char* r = VrD3d9RequestSize(VRREQ_LOCK);
    if (r) {
        VrLog("vr-mode: eye size not switched: %s", r);
        return;
    }
    s_mode.targetW = w;
    s_mode.targetH = h;
    VrLog("vr-mode: eye size %ux%u requested (%s)", w, h,
          viewChange ? "the runtime's recommended size changed" : "Resolution / RenderScale changed");
}

// ---- Enter / Exit / Recenter ----
const char* VrCoreEnterWhy() {
    static char buf[200];
    const VrConfig& c = g_vr.cfg;
    const VrD3d9Status& d = g_vr.d3d;
    if (!c.enabled) return "[VR] Enabled=0 for this run";
    if (d.plainFallback) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "plain device, VR off: %s", d.exWhy);
        return buf;
    }
    if (!d.exDevice) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "no Ex device: %s", d.exWhy[0] ? d.exWhy : "not created");
        return buf;
    }
    if (d.deviceDead) return "device lost (hung / removed): restart the game";
    if (s_mode.state != VRMODE_OFF) return "VR is on";
    const char* iw = GPInput_VrHooksWhy();
    if (iw) return iw;
    if (VrXrProbeRunning()) return "a probe is running";
    int phase = VRXP_OFF;
    bool faulted = false;
    VrLock();
    phase = g_vr.xr.phase;
    faulted = g_vr.xr.faulted;
    VrUnlock();
    if (phase == VRXP_TEARDOWN) return "the last session is ending";
    if (phase == VRXP_BRINGUP || phase == VRXP_SESSION) return "a session exists";
    if (faulted) return "the runtime faulted earlier in this run: restart the game";
    if (!g_vr.stereo.gateDone) return "stereo gate not evaluated yet (no frame on the Ex device)";
    if (!g_vr.stereo.gate.ok) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "stereo gate refused: %s", g_vr.stereo.gate.why);
        return buf;
    }
    if (g_vr.stereo.latched) return "stereo stopped after an error: set Stereo off (and on) first";
    const char* lw = VrLoopGateWhy();
    if (lw) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "VR limiter gate refused: %s", lw);
        return buf;
    }
    const char* rw = ProxyVrRateWhy();
    if (rw) return rw;
    if (c.resolution != VRSZ_GAME) {
        if (!c.forceWindowed) return "the eye size needs the windowed device (ForceWindowed=1) or Resolution=game";
        if (!g_vr.gate[VRG_SWITCH].ok) {
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "gate SWITCH refused: %s", g_vr.gate[VRG_SWITCH].why);
            return buf;
        }
        BYTE b90 = 0;
        const int r = CoreRdXd90(&b90);
        if (r <= 0) return "XD [0x99B5EC] unreadable: the eye size cannot be set";
        if (b90) {
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "game windowed mode (XD+0x90 = %u): the eye size needs the game's fullscreen "
                        "setting (the proxy runs it windowed) or Resolution=game", b90);
            return buf;
        }
    }
    return NULL;
}

const char* VrCoreEnterVr(const char* why) {
    static char buf[200];
    const char* label = why ? why : "?";
    const char* w = VrCoreEnterWhy();
    if (w) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s", w);
        VrLog("vr-mode: Enter VR refused (%s): %s", label, buf);
        return buf;
    }
    if (!VrLoopArm(true)) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "the F1 site 0x6142FF could not be patched (see the vr-loop line)");
        VrLog("vr-mode: Enter VR refused (%s): %s", label, buf);
        return buf;
    }
    const char* x = VrXrStartSession(label);
    if (x) {
        _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%s", x);
        VrLoopArm(false);
        VrLog("vr-mode: Enter VR refused (%s): %s", label, buf);
        return buf;
    }
    s_mode.enters++;
    s_mode.retries = 0;
    s_mode.lockedByVr = false;
    s_mode.targetW = s_mode.targetH = 0;
    s_mode.viewSerial = 0;
    s_mode.rateRestorePending = false;
    s_mode.why[0] = 0;
    s_reqValid = false;
    s_unlockAsked = false;
    ModeSet(VRMODE_STARTING);
    s_modeDirty = true;
    VrLog("vr-mode: Enter VR (%s)", label);
    ModePublish();
    return NULL;
}

void VrCoreExitVr(const char* why) {
    const int st = s_mode.state;
    if (st == VRMODE_OFF || st == VRMODE_EXITING || st == VRMODE_RESTORING) return;
    VrMoochRelease(why ? why : "Exit VR"); // a flight the Mooch steering owns: RELEASING (rig levelled at once)
    VrFpRelease(why ? why : "Exit VR");    // first person: rig shrink off, hidden items / tunables / a held all-fours stop
                                           // back, state off
    VrBodyRelease(why ? why : "Exit VR");  // visible body: edits / masks back, patch sites disarmed, state off
    if (st != VRMODE_RETRY) VrXrRequestExit(why ? why : "Exit VR");
    s_mode.exits++;
    ModeWhy(why);
    ModeSet(VRMODE_EXITING);
    VrLog("vr-mode: VR ends on request: %s", why ? why : "?");
    ModePublish();
}

void VrCoreRecenter() {
    VrRenderRecenter();
    VrHudRecenter(); // a world-locked HUD panel is placed in front again
    VrLog("vr-mode: recentre requested (applied at the next head pose)");
}

bool VrCoreAllowBegin() {
    const int st = s_mode.state;
    return (st == VRMODE_READY || st == VRMODE_RUNNING || st == VRMODE_PAUSED) && g_vr.size.state == VRSW_IDLE;
}
bool VrCoreWantsStereo() {
    const int st = s_mode.state;
    return st == VRMODE_READY || st == VRMODE_RUNNING || st == VRMODE_PAUSED;
}

// Mode=Auto: once per run, at the first Present in game flow 3 or 4 with VR off
static void ModeAuto() {
    if (g_vr.cfg.mode != VRM_AUTO || s_mode.autoDone || s_mode.state != VRMODE_OFF) return;
    const int flow = CoreFlow();
    if (flow != 3 && flow != 4) return;
    s_mode.autoDone = true;
    s_modeDirty = true;
    const UINT rt = g_vr.cfg.runtime;
    if ((rt == VRR_AUTO || rt == VRR_STEAMVR) && VrXrSteamVrRunning()) {
        const char* r = VrCoreEnterVr("Mode=Auto");
        if (r) _snprintf_s(s_mode.autoWhy, sizeof(s_mode.autoWhy), _TRUNCATE, "Mode=Auto: Enter VR refused: %s", r);
        return;
    }
    _snprintf_s(s_mode.autoWhy, sizeof(s_mode.autoWhy), _TRUNCATE,
                "Mode=Auto needs SteamVR running (Runtime=auto or steamvr): Enter VR from Settings > VR");
    VrLog("vr-mode: %s", s_mode.autoWhy);
}

void VrCoreVrFrame(IDirect3DDevice9* dev) {
    (void)dev;
    if (!g_vr.cfg.enabled) return;
    if (s_mode.rateRestorePending && !s_mode.rateSet) s_mode.rateRestorePending = false;
    if (s_mode.rateRestorePending && (s_mode.state == VRMODE_OFF || s_mode.state == VRMODE_RESTORING)) RateRestore();
    ModeAuto();
    const int st = s_mode.state;
    if (st == VRMODE_OFF) { ModePublish(); return; }
    XrCopy();
    const bool dead = !XrAlive(s_xr.phase); // OFF / FAILED
    switch (st) {
    case VRMODE_EXITING:
        if (dead) {
            VrLog("vr-mode: session ended (%s)", s_xr.why[0] ? s_xr.why : "no reason given");
            StintEnd();
        }
        break;
    case VRMODE_RESTORING:
        if (g_vr.size.state != VRSW_IDLE) break;
        if (!g_vr.size.lock) {
            ModeSet(VRMODE_OFF);
            VrLog("vr-mode: VR off (game size %ux%u)", g_vr.size.gameW, g_vr.size.gameH);
        } else if (!s_unlockAsked) {
            s_unlockAsked = true;
            const char* r = VrD3d9RequestSize(VRREQ_UNLOCK);
            if (r) {
                VrLog("vr-mode: no request for the game size (%s): VR off with the eye size kept", r);
                ModeSet(VRMODE_OFF);
            }
        } else {
            VrLog("vr-mode: the switch back ended with the lock on (%s): VR off", g_vr.size.lastResult);
            ModeSet(VRMODE_OFF);
        }
        break;
    case VRMODE_RETRY:
        if (GetTickCount() - s_retryTick < kRetryMs) break;
        {
            s_mode.retries++;
            s_modeDirty = true;
            const char* r = VrXrStartSession("retry");
            if (r) {
                char t[200];
                _snprintf_s(t, sizeof(t), _TRUNCATE, "retry %u refused: %s", s_mode.retries, r);
                ModeFail(t);
            } else {
                ModeSet(VRMODE_STARTING);
                VrLog("vr-mode: retry %u of %u: session bring-up", s_mode.retries, kRetryMax);
            }
        }
        break;
    default: // STARTING .. PAUSED
        if (dead) {
            if (s_xr.lost && s_mode.retries < kRetryMax) {
                ModeWhy(s_xr.why[0] ? s_xr.why : "session lost");
                s_retryTick = GetTickCount();
                ModeSet(VRMODE_RETRY);
                VrLog("vr-mode: session lost (%s): retry in 3 s", s_mode.why);
            } else {
                char t[200];
                _snprintf_s(t, sizeof(t), _TRUNCATE, "session: %s", s_xr.why[0] ? s_xr.why : s_xr.stage);
                ModeFail(t);
            }
            break;
        }
        if (st == VRMODE_STARTING) {
            if (s_xr.sizeKnown) SizeStart();
            break;
        }
        if (st == VRMODE_SIZING) {
            if (g_vr.size.state == VRSW_IDLE) {
                ModeSet(VRMODE_READY);
                VrLog("vr-mode: eye size switch done (%s)", g_vr.size.lastResult[0] ? g_vr.size.lastResult : "no result");
            }
            break;
        }
        // READY / RUNNING / PAUSED
        if (g_vr.stereo.latched) {
            char t[200];
            _snprintf_s(t, sizeof(t), _TRUNCATE, "stereo stopped: %s", g_vr.stereo.why);
            ModeFail(t);
            break;
        }
        if (st == VRMODE_READY && s_xr.running) {
            ModeSet(VRMODE_RUNNING);
            VrRenderRecenter(); // the first head pose of the session is the forward direction and origin
            VrLog("vr-mode: running (%s, %.2f Hz)", s_xr.runtimeName, s_xr.hmdHz);
        } else if (st == VRMODE_RUNNING && !s_xr.running) {
            ModeSet(VRMODE_PAUSED);
            VrLog("vr-mode: paused (the runtime stopped the session: headset off or dashboard): stock pacing");
        } else if (st == VRMODE_PAUSED && s_xr.running) {
            ModeSet(VRMODE_RUNNING);
            VrLog("vr-mode: running again");
        }
        if (s_mode.state == VRMODE_RUNNING) RateSetTry();
        SizeFollow();
        break;
    }
    ModePublish();
}

// ============================================================================================
// Settings tab: VR status block + buttons (main thread, ImGui; one VrSnapshot per frame)
// ============================================================================================
static const ImVec4 kVrRed(1.0f, 0.45f, 0.4f, 1.0f);
static const ImVec4 kVrAmber(1.0f, 0.82f, 0.3f, 1.0f);
static GPVrState s_ui;        // the frame's snapshot (main thread only; several KB, kept off the stack)
static char s_btnMsg[200];    // result of the last button press (shown next to the buttons)
static bool s_btnErr = false; // s_btnMsg is a refusal (red)

static void LuidText(const LUID& l, bool ok, char* buf, size_t cap) {
    if (ok) _snprintf_s(buf, cap, _TRUNCATE, "%08X:%08X", (unsigned)l.HighPart, (unsigned)l.LowPart);
    else strncpy_s(buf, cap, "?", _TRUNCATE);
}
static void XrVersionText(unsigned long long v, char* buf, size_t cap) { // XR_MAKE_VERSION layout: 16 / 16 / 32 bits
    _snprintf_s(buf, cap, _TRUNCATE, "%u.%u.%u", (unsigned)((v >> 48) & 0xFFFF), (unsigned)((v >> 32) & 0xFFFF),
                (unsigned)(v & 0xFFFFFFFFull));
}

// A hung / removed device stops the overlay before this tab is drawn: that state shows in the log and vr.status only.
static void UiDeviceLine(const GPVrState& s) {
    const VrD3d9Status& d = s.d3d;
    if (d.plainFallback) { ImGui::TextColored(kVrRed, "Device: plain device, VR off: %s", d.exWhy); return; }
    if (!d.exObject) {
        ImGui::TextColored(kVrRed, "Device: no Ex device: %s", d.exWhy[0] ? d.exWhy : "Direct3DCreate9Ex not used (see the log)");
        return;
    }
    if (!d.exDevice) { ImGui::TextDisabled("Device: Ex object ready, no device yet%s%s", d.exWhy[0] ? ": " : "", d.exWhy); return; }
    char luid[24];
    LuidText(d.luid, d.luidOk, luid, sizeof(luid));
    ImGui::TextDisabled("Device: Ex on | adapter %u \"%s\" LUID %s | caps %ux%u | back buffer %ux%u %s | presents %u (occluded %u)",
                        d.adapter, d.adapterDesc, luid, d.capsOk ? d.capsMaxTexW : 0, d.capsOk ? d.capsMaxTexH : 0, d.bbW, d.bbH,
                        d.windowed ? "windowed" : "fullscreen", (unsigned)d.presents, (unsigned)d.presentOccluded);
}

static void UiSizeLines(const GPVrState& s) {
    const VrSizeStatus& z = s.size;
    char lock[64];
    if (z.lock) _snprintf_s(lock, sizeof(lock), _TRUNCATE, "on %ux%u (game %ux%u)", z.lockW, z.lockH, z.gameW, z.gameH);
    else _snprintf_s(lock, sizeof(lock), _TRUNCATE, "off (game %ux%u)", z.gameW, z.gameH);
    const bool waiting = z.state == VRSW_WAITING;
    const char* st = waiting ? "waiting: " : z.state == VRSW_PENDING ? "running" : "idle";
    ImGui::TextDisabled("Size lock: %s | switch: %s%s%s%s", lock, st, waiting ? z.waitWhy : "", z.lastResult[0] ? " | last: " : "",
                        z.lastResult);
    char s7[48], mir[24];
    if (z.s7On) _snprintf_s(s7, sizeof(s7), _TRUNCATE, "on (%u blocked)", z.s7Blocked);
    else strncpy_s(s7, sizeof(s7), "off", _TRUNCATE);
    VrSizeText(s.cfg.mirror, false, mir, sizeof(mir));
    ImGui::TextDisabled("Options resolution block: %s   Mirror: %s%s", s7, mir, z.mirrorApplied ? " (window resized)" : "");
}

static void UiVaLine(const GPVrState& s) {
    if (!s.va.n) { ImGui::TextDisabled("VA: no sample yet"); return; }
    const VrVaSample& v = s.va.s[(s.va.n - 1) % VRVA_N];
    ImGui::TextDisabled("VA: free %u MB, largest %u MB (%s, %u s ago)", v.freeMB, v.largestMB, v.why, (unsigned)((GetTickCount() - v.tick) / 1000));
}

static void UiProbePass(const GPVrState& s, int i) {
    const VrProbePass& p = s.probe.pass[i];
    if (!p.used) return;
    char ver[32], rec[48];
    XrVersionText(p.runtimeVersion, ver, sizeof(ver));
    if (p.nViews > 0)
        _snprintf_s(rec, sizeof(rec), _TRUNCATE, "rec %ux%u max %ux%u", p.views[0].recW, p.views[0].recH, p.views[0].maxW, p.views[0].maxH);
    else strncpy_s(rec, sizeof(rec), "n/a", _TRUNCATE);
    const char* luid = !p.reqOk ? "n/a" : !s.d3d.luidOk ? "D3D9 LUID unknown" : p.luidMatch ? "match" : "MISMATCH";
    ImGui::TextDisabled("  pass %d: runtime \"%s\" %s (%s) | D3D11 ext %s | view %s | LUID %s", i,
                        p.runtimeName[0] ? p.runtimeName : p.manifestName, ver, p.why, p.hasD3D11 ? "yes" : "no", rec, luid);
    if (p.faulted) ImGui::TextColored(kVrRed, "  pass %d: runtime faulted: no further calls", i);
    else if (p.error[0]) ImGui::TextColored(kVrRed, "  pass %d: %s", i, p.error);
}

static const char* ShareText(const VrShareResult& r) { return !r.ran ? "not run" : r.ok ? "ok" : r.note[0] ? r.note : "FAILED"; }

static void UiProbeLines(const GPVrState& s) {
    const VrProbeStatus& p = s.probe;
    switch (p.state) {
    case VRP_RUNNING: ImGui::TextDisabled("Probe: running (%u s)", (unsigned)((GetTickCount() - p.startTick) / 1000)); break;
    case VRP_DONE: ImGui::TextDisabled("Probe: done (run %u, %s, %u ms)", p.runs, p.why, (unsigned)(p.endTick - p.startTick)); break;
    case VRP_FAILED:
        ImGui::TextColored(kVrRed, "Probe: failed: %s", p.error[0] ? p.error : p.pass[0].error[0] ? p.pass[0].error : "see the log");
        break;
    default: ImGui::TextDisabled("Probe: idle"); return;
    }
    UiProbePass(s, 0);
    UiProbePass(s, 1);
    if (p.d3d11Faulted) ImGui::TextColored(kVrRed, "  D3D11 faulted: no further calls");
    if (!p.shareRan && !p.shareWhy[0]) return;
    ImGui::TextDisabled("  share: BGRA %s  RGBA %s  RGB10 %s  FP16 %s%s%s%s", ShareText(p.share[0]), ShareText(p.share[1]),
                        ShareText(p.share[2]), ShareText(p.share[3]), p.shareWhy[0] ? " (" : "", p.shareWhy, p.shareWhy[0] ? ")" : "");
}

// Stereo (g_vr.stereo, published by gpig_vr_render.cpp): the state line, then projection / mirror / timing while armed.
// The eye texture is 2 x eyeW wide (left | right), eyeW x eyeH = the back buffer.
static const char* CheckText(const VrProjCheck& k) { return !k.ran ? "not run" : k.ok ? "ok" : "FAILED"; }
static void UiStereoLines(const GPVrState& s) {
    const VrStereoStatus& t = s.stereo;
    const bool armed = t.state == VRST_ARMED;
    if (armed) {
        const bool asymBad = t.asym.ran && !t.asym.ok;
        const ImVec4 col = asymBad ? kVrAmber : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        ImGui::TextColored(col, "Stereo: armed | eye texture %ux%u (gen %u) | loops %u fresh %u stale %u | self-test %s, asymmetry %s",
                           2 * t.eyeW, t.eyeH, t.eyeGen, (unsigned)t.loops, (unsigned)t.fresh, (unsigned)t.stale,
                           CheckText(t.selfTest), CheckText(t.asym));
    } else if (s.cfg.stereo && !s.d3d.exDevice) // the stereo state machine runs only in the Ex device's Present
        ImGui::TextColored(kVrAmber, "Stereo: blocked: no Ex device: %s", s.d3d.exWhy[0] ? s.d3d.exWhy : "not created");
    else if (t.state == VRST_BLOCKED && t.latched)
        ImGui::TextColored(kVrRed, "Stereo: %s", t.why[0] ? t.why : "stopped: set Stereo off and on to retry");
    else if (t.state == VRST_BLOCKED)
        ImGui::TextColored(kVrAmber, "Stereo: blocked: %s", t.why[0] ? t.why : "?");
    else
        ImGui::TextDisabled("Stereo: off");
    if (t.faulted)
        ImGui::TextColored(kVrRed, "Stereo: exception in %s: stereo stops and stays off until Stereo is set off and on",
                           t.faultWhere[0] ? t.faultWhere : "?");
    if (!armed) return;
    char cull[160] = "";
    if (!t.cullHook) _snprintf_s(cull, sizeof(cull), _TRUNCATE, " (hook: %s)", t.cullWhy[0] ? t.cullWhy : "not installed");
    if (t.cullClamped) strncat_s(cull, sizeof(cull), " (clamped)", _TRUNCATE);
    if (t.passWidened) { // R7: passes that skip 0x46C0EF (Cutscene camera mode, no camera item)
        const size_t at = strlen(cull);
        _snprintf_s(cull + at, sizeof(cull) - at, _TRUNCATE, " | R7 %u passes (mode 0x%08X)", (unsigned)t.passWidened,
                    (unsigned)t.passModeId);
    }
    ImGui::TextDisabled("Projection: fov L%.1f R%.1f U%.1f D%.1f | IPD %.0f mm -> sep %.4f | near %.4g far %.4g | culling %.1f -> %.1f deg%s",
                        t.fov[VRFOV_LEFT], t.fov[VRFOV_RIGHT], t.fov[VRFOV_UP], t.fov[VRFOV_DOWN], t.ipdMm, t.sep, t.nearN, t.farF,
                        t.cullInDeg, t.cullOutDeg, cull);
    char mir[160] = "";
    if (t.mirrorFps > 0) _snprintf_s(mir, sizeof(mir), _TRUNCATE, ", %u per second", t.mirrorFps);
    if (g_gpOpen && t.mirrorMode == VRMM_OFF) strncat_s(mir, sizeof(mir), " (menu open: live)", _TRUNCATE);
    if (t.mirrorWhy[0]) {
        const size_t at = strlen(mir);
        _snprintf_s(mir + at, sizeof(mir) - at, _TRUNCATE, " (%s)", t.mirrorWhy);
    }
    const ImVec4 mcol = t.mirrorWhy[0] ? kVrAmber : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    ImGui::TextColored(mcol, "Mirror: %s%s | presented %u skipped %u | %.0f ticks/s, %.0f presents/s", VrMirrorModeName(t.mirrorMode),
                       mir, (unsigned)t.presented, (unsigned)t.skipped, t.timing.tickHz, t.timing.presentHz);
    const VrStereoTiming& m = t.timing;
    char gpu[96];
    if (m.gpuOk)
        _snprintf_s(gpu, sizeof(gpu), _TRUNCATE, "GPU eye2 %.2f seam %.2f eye1 %.2f copy %.2f ms", m.gpuEye2Ms, m.gpuSeamMs,
                    m.gpuEye1Ms, m.gpuCopyMs);
    else strncpy_s(gpu, sizeof(gpu), "GPU: n/a", _TRUNCATE);
    ImGui::TextDisabled("Timing: %s | CPU queue %.2f eye2 %.2f seam %.2f eye1 %.2f copy %.2f ms", gpu, m.cpuQueueMs, m.cpuEye2Ms,
                        m.cpuSeamMs, m.cpuEye1Ms, m.cpuCopyMs);
}

// Tick timing (g_vr.tick, published by gpig_vr_d3d9.cpp about once per second on the Ex device, any Stereo value)
static void UiTickLine(const GPVrState& s) {
    const VrTickStatus& t = s.tick;
    if (!t.windows) return;
    const VrTickPart* p = t.part;
    char rate[40] = "";
    if (t.rateOk) _snprintf_s(rate, sizeof(rate), _TRUNCATE, " (limiter %d, %d..%d)", t.rate, t.rateFloor, t.rateCeil);
    if (t.ticks)
        ImGui::TextDisabled("Tick: %.1f/s%s | ms per tick: update %.2f render %.2f present %.2f proxy %.2f other %.2f | "
                            "D2 create %.1f/tick %.2f ms, D3 lock %.1f/tick %.2f ms",
                            t.tickHz, rate, p[VRTK_UPDATE].msPerTick, p[VRTK_RENDER].msPerTick, p[VRTK_PRESENT].msPerTick,
                            p[VRTK_PROXY].msPerTick, t.otherMsPerTick, p[VRTK_TEXCREATE].callsPerTick,
                            p[VRTK_TEXCREATE].msPerTick, p[VRTK_LOCK].callsPerTick, p[VRTK_LOCK].msPerTick);
    else
        ImGui::TextDisabled("Tick: not measured (%s)%s | present %.1f/s %.2f ms each", t.why[0] ? t.why : "no tick in the window",
                            rate, p[VRTK_PRESENT].callsPerSec, p[VRTK_PRESENT].msPerCall);
    // texture locks of the same window: LockMode, the costliest lock caller, the upload path, the pool
    const VrLockWindow& k = t.lock;
    const char* mode = k.mode == VRLM_DYNAMIC ? "dynamic" : k.mode == VRLM_DISCARD ? "discard" : "upload";
    char top[80] = "none";
    if (k.nSite)
        _snprintf_s(top, sizeof(top), _TRUNCATE, "0x%06X %.0f/s x %.3f ms", k.site[0].ret, k.site[0].perSec, k.site[0].msPerCall);
    if (!k.modeOk)
        ImGui::TextColored(kVrAmber, "Locks: loader gate refused (%s): every texture dynamic | top caller %s",
                           k.modeWhy[0] ? k.modeWhy : "?", top);
    else
        ImGui::TextDisabled("Locks: LockMode %s | top caller %s | upload %.0f/s x %.3f ms, fallback %u, late %u, fails %u | "
                            "pool %u (%u KB, busy %u)",
                            mode, top, k.uploadsPerSec, k.uploadMsPerCall, (unsigned)k.fallbacks, (unsigned)k.lateRefused,
                            (unsigned)k.uploadFails, k.poolEntries, (unsigned)(k.poolBytes / 1024), k.poolBusy);
}

// Headset (g_vr.mode / xr / loop / view): the VR line, then frames and head while a stint runs
static const char* XrStateName(int st) {
    static const char* const kName[] = {"none", "idle", "ready", "synchronized", "visible", "focused", "stopping",
                                        "loss pending", "exiting"};
    return st >= 0 && st <= 8 ? kName[st] : "?";
}
static const char* XrPhaseName(int ph) {
    return ph == VRXP_OFF ? "off" : ph == VRXP_BRINGUP ? "bring-up" : ph == VRXP_SESSION ? "session" : ph == VRXP_TEARDOWN ? "teardown"
                                                                                                                          : ph == VRXP_FAILED ? "failed" : "?";
}
static void UiModeLines(const GPVrState& s) {
    const VrModeStatus& m = s.mode;
    const VrXrStatus& x = s.xr;
    const VrLoopStatus& l = s.loop;
    const VrViewStatus& v = s.view;
    if (m.state == VRMODE_OFF) {
        if (m.fails && m.why[0]) ImGui::TextColored(kVrRed, "VR: off | last stint ended: %s", m.why);
        else if (m.why[0]) ImGui::TextDisabled("VR: off | last stint: %s", m.why);
        else ImGui::TextDisabled("VR: off (Enter VR starts a headset session)");
        if (m.autoWhy[0]) ImGui::TextColored(kVrAmber, "%s", m.autoWhy);
        if (x.faulted) ImGui::TextColored(kVrRed, "Session: the runtime faulted (%s): restart the game for VR", x.why);
        return;
    }
    char ver[32], sess[96], eye[128], swap[96];
    XrVersionText(x.runtimeVersion, ver, sizeof(ver));
    if (x.phase == VRXP_BRINGUP)
        _snprintf_s(sess, sizeof(sess), _TRUNCATE, "bring-up: %s", x.hmdWait ? "waiting for the headset (no HMD)" : x.stage);
    else if (x.phase == VRXP_SESSION)
        _snprintf_s(sess, sizeof(sess), _TRUNCATE, "session %s%s", XrStateName(x.xrState), x.running ? " running" : "");
    else _snprintf_s(sess, sizeof(sess), _TRUNCATE, "session %s", XrPhaseName(x.phase));
    const UINT ew = s.size.lock ? s.size.lockW : s.d3d.bbW, eh = s.size.lock ? s.size.lockH : s.d3d.bbH;
    if (x.sizeKnown)
        _snprintf_s(eye, sizeof(eye), _TRUNCATE, "eye %ux%u (rec %ux%u x %u.%02u, max %ux%u)", ew, eh, x.recW, x.recH,
                    s.cfg.renderScale100 / 100, s.cfg.renderScale100 % 100, x.maxW, x.maxH);
    else _snprintf_s(eye, sizeof(eye), _TRUNCATE, "eye %ux%u (runtime size not known yet)", ew, eh);
    if (x.swapCreates)
        _snprintf_s(swap, sizeof(swap), _TRUNCATE, " | swapchain fmt %lld %s x%u %s", x.format, x.srgb ? "sRGB" : "linear",
                    x.swapImages, x.layout == VRXL_SPLIT ? "split" : "single");
    else swap[0] = 0;
    const bool busy = m.state == VRMODE_STARTING || m.state == VRMODE_SIZING || m.state == VRMODE_RETRY;
    const ImVec4 col = busy ? kVrAmber : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    ImGui::TextColored(col, "VR: %s | runtime \"%s\" %s (%s) | %s | %.0f Hz | %s%s", VrModeStateName(m.state),
                       x.runtimeName[0] ? x.runtimeName : "?", ver, x.selWhy[0] ? x.selWhy : "?", sess, x.hmdHz, eye, swap);
    if (m.state == VRMODE_RETRY || (m.why[0] && m.state == VRMODE_EXITING))
        ImGui::TextColored(m.state == VRMODE_RETRY ? kVrAmber : kVrRed, "  %s%s", m.state == VRMODE_RETRY ? "retry after: " : "", m.why);
    if (x.spaceWhy[0]) { // the app space (gpig_vr_xr.cpp): red when the image may be tilted
        char tilt[32];
        if (x.localTiltDeg >= 0.0f) _snprintf_s(tilt, sizeof(tilt), _TRUNCATE, "%.1f deg", x.localTiltDeg);
        else strncpy_s(tilt, sizeof(tilt), "not measured", _TRUNCATE);
        ImGui::TextColored(x.spaceProblem ? kVrRed : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
                           "  Space: %s (%s) | LOCAL tilt %s | checks %u, switches %u%s", x.space == VRXS_STAGE ? "STAGE" : "LOCAL",
                           x.spaceWhy, tilt, x.levelChecks, x.spaceSwitches, x.spaceProblem ? " | the image may be tilted" : "");
    }
    if (l.faulted) ImGui::TextColored(kVrRed, "  VR limiter: exception in %s", l.faultWhere);
    if (!l.vrFrames && !l.stockFrames) return;
    ImGui::TextDisabled("Frames: %u VR (stock %u) rate %d | wait %.2f eye GPU wait %.2f submit %.2f ms | layers new %u held %u "
                        "none %u | mirror busy %u | focus swallowed %u",
                        (unsigned)l.vrFrames, (unsigned)l.stockFrames, l.rate, l.waitMs, l.eyeWaitMs, l.submitMs,
                        (unsigned)x.layersNew, (unsigned)x.layersHeld, (unsigned)x.layersNone, (unsigned)l.mirrorBusy,
                        (unsigned)l.focusSwallowed);
    if (!v.latches) return;
    // valid = head poses written in the last window; lost = none (views not valid, or no world pass: menus, movies)
    ImGui::TextDisabled("Head: %s (latches %u, fails %u) | IPD %.1f mm -> sep %.4f | WorldScale %.2f | fov L %.0f %.0f %.0f %.0f "
                        "R %.0f %.0f %.0f %.0f | cant %.2f | recentred %u",
                        v.active ? "valid" : "lost", (unsigned)v.latches, (unsigned)v.latchFails, v.ipdMm, v.sep, v.worldScale,
                        v.fovDeg[0][0], v.fovDeg[0][1], v.fovDeg[0][2], v.fovDeg[0][3], v.fovDeg[1][0], v.fovDeg[1][1],
                        v.fovDeg[1][2], v.fovDeg[1][3], v.cantDeg, v.recentres);
}

// Mooch steering (gpig_vr_mooch.cpp): after the Head line; amber in WAIT / RELEASING with the reason, red when refused or
// faulted; nothing before the first flight
static void UiMoochLine(const GPVrState& s) {
    const VrMoochStatus& m = s.mooch;
    if (!m.gateDone) return;
    if (!m.gateOk) { ImGui::TextColored(kVrRed, "Mooch: steering off (%s)", m.gateWhy); return; }
    if (m.faulted) {
        ImGui::TextColored(kVrRed, "Mooch: exception at %s: steering off until the next Enter VR", m.faultWhere);
        return;
    }
    if (m.state == VRMO_OFF && !m.flights) return;
    char launch[48];
    if (m.cursorAtLaunch[0] >= 0.0f)
        _snprintf_s(launch, sizeof(launch), _TRUNCATE, "launch %.2f %.2f", m.cursorAtLaunch[0], m.cursorAtLaunch[1]);
    else strncpy_s(launch, sizeof(launch), "launch not read", _TRUNCATE);
    const bool amber = m.state == VRMO_WAIT || m.state == VRMO_RELEASING;
    const ImVec4 col = amber ? kVrAmber : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    ImGui::TextColored(col, "Mooch: %s %s/%s | B %.1f | head pitch %.1f -> phi %.1f (%s) | task pitch %.1f | D %.2f parallax "
                            "%.1f | cursor %s (%s)%s%s",
                       VrMoochStateName(m.state), VrMoochSteerName(m.steer), VrMoochViewName(m.view), m.bodyYawDeg,
                       m.headPitchDeg, m.phiDeg, m.engaged ? "engaged" : "waiting for level", m.taskPitchDeg, m.chaseD,
                       m.chaseParallaxDeg, m.cursorPinned ? "pinned" : "free", launch, m.why[0] && m.state != VRMO_ACTIVE ? " | " : "",
                       m.state != VRMO_ACTIVE ? m.why : "");
}

// First person (gpig_vr_fp.cpp): after the Mooch line; amber in BUSY / FROZEN / a fallback with the reason, red when the
// gate refused, after an exception or when the stance gate refuses in the flat test; nothing while FirstPerson=0 and idle
static void UiFpLine(const GPVrState& s) {
    const VrFpStatus& f = s.fp;
    const VrConfig& c = s.cfg;
    if (f.gateDone && !f.gateOk) { ImGui::TextColored(kVrRed, "FP: first person off (%s)", f.gateWhy); return; }
    if (f.faulted) {
        ImGui::TextColored(kVrRed, "FP: exception at %s: off until the next Enter VR (or FirstPerson off and on)", f.faultWhere);
        return;
    }
    if (!c.firstPerson && f.state == VRFS_OFF) return;
    char key[48];
    GPHotkeyName(GPHotkeyGet(GPHK_VR_FOURS), key, sizeof(key));
    const bool own = f.state == VRFS_ACTIVE || f.state == VRFS_BUSY || f.state == VRFS_FROZEN;
    const char* stance = !c.fpUpright  ? "stock stance"
                         : !f.wantFours ? "upright"
                         : f.blocked    ? "fours: blocked (weapon drawn)"
                         : f.stopHeld   ? "fours (stopped)"
                                        : "fours";
    char hid[32];
    _snprintf_s(hid, sizeof(hid), _TRUNCATE, "hidden %u", f.hideN);
    ImVec4 col = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    if (f.state == VRFS_BUSY || f.state == VRFS_FROZEN || (f.state != VRFS_ACTIVE && f.state != VRFS_OFF)) col = kVrAmber;
    if (c.fpFlatTest && !f.stanceOk && f.stanceWhy[0]) col = kVrRed;
    ImGui::TextColored(col, "FP: %s %s (key %s) | eye %.3f u (%s) | B %.0f deg | rig x%.2f | %s%s%s%s%s",
                       VrFpStateName(f.state), stance, key, own ? f.height : 0.0f, VrFpEyeSourceName(c.fpEyeSource),
                       f.bodyYawDeg, f.shrinkOn ? f.shrinkM : 1.0f, hid, f.why[0] ? " | " : "", f.why,
                       !f.stanceOk && f.stanceWhy[0] && (c.fpFlatTest || own) ? " | stance: " : "",
                       !f.stanceOk && (c.fpFlatTest || own) ? f.stanceWhy : "");
    if (c.fpFlatTest)
        ImGui::TextColored(kVrAmber, "FP: stance flat test on (FpStanceFlatTest=1): stand-ups %lu (refused %lu), timer clamps "
                                     "%lu, fours writes %lu, sprint holds %lu, stops held %lu (bytes %lu, put back %lu), "
                                     "zero-stick sprint holds %lu, toggles cleared by a boost %lu",
                           (unsigned long)f.standUps, (unsigned long)f.standRefused, (unsigned long)f.timerClamps,
                           (unsigned long)f.foursWrites, (unsigned long)f.sprintHolds, (unsigned long)f.stopHolds,
                           (unsigned long)f.stopClears, (unsigned long)f.stopRestores, (unsigned long)f.stillHolds,
                           (unsigned long)f.boostClears);
    if (f.gateDone && f.gateOk && !f.stopGateOk && c.fpStayStopped == VRFT_STOP)
        ImGui::TextColored(kVrAmber, "FP: all-fours stop hold off (%s)", f.stopGateWhy);
}

// Visible body (gpig_vr_body.cpp): after the FP line; amber outside ACTIVE / FLAT or with a reason, red after a gate
// refusal or an exception; nothing while the state is off with FpBody=off, FpShadow=stock and the flat test off (the
// debug rows act in the flat test only), in VR as well as on the desktop
static void UiBodyLine(const GPVrState& s) {
    const VrBodyStatus& b = s.body;
    const VrConfig& c = s.cfg;
    if (b.gateDone && !b.gateOk) { ImGui::TextColored(kVrRed, "Body: off (%s)", b.gateWhy); return; }
    if (b.faulted) {
        ImGui::TextColored(kVrRed, "Body: exception at %s: off until the next Enter VR (or the flat test off and on)",
                           b.faultWhere);
        return;
    }
    if (b.state == VRBS_OFF && c.fpBody == VRFB_OFF && c.fpShadow == VRFSH_STOCK && !c.fpBodyFlat) return;
    static const char* const kSite[VRPS_FOREIGN + 1] = {"stock", "ours", "foreign"};
    const char* s0 = b.site[VRBSITE_O1] <= VRPS_FOREIGN ? kSite[b.site[VRBSITE_O1]] : "?";
    const char* s1 = b.site[VRBSITE_SH] <= VRPS_FOREIGN ? kSite[b.site[VRBSITE_SH]] : "?";
    const char* s2 = b.site[VRBSITE_W2] <= VRPS_FOREIGN ? kSite[b.site[VRBSITE_W2]] : "?";
    const bool live = b.state == VRBS_ACTIVE || b.state == VRBS_FLAT;
    ImVec4 col = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    if (!live || (b.mode != b.wanted && b.why[0])) col = kVrAmber;
    char part[96] = "";
    for (int p = 0; p < VRBP_N; p++) {
        static const char* const kPart[VRBP_N] = {"mask", "edit", "shadow", "flat"};
        if (!b.gateDone || b.part[p].ok) continue;
        char t[40];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "%s%s off", part[0] ? ", " : " | ", kPart[p]);
        strncat_s(part, sizeof(part), t, _TRUNCATE);
        col = kVrRed;
    }
    ImGui::TextColored(col, "Body: %s %s (%s) | shadow %s | mask 0x%02X | edits %lu | sites O1 %s SH %s W2 %s%s%s%s",
                       VrBodyModeName(b.mode), VrBodyStateName(b.state), VrBodyEntryName(b.entry), VrBodyShadowName(c.fpShadow),
                       b.maskBits, (unsigned long)b.editWrites, s0, s1, s2, part, b.why[0] ? " | " : "", b.why);
    if (b.flatOn)
        ImGui::TextColored(kVrAmber, "Body: flat test on (FpBodyFlatTest=1): mask writes %lu, edit writes %lu, O1 wraps %lu, "
                                     "restore changed %lu, CPU segments 0x%02X, skeleton built in slot %u%s%s",
                           (unsigned long)b.flatMaskWrites, (unsigned long)b.flatEditWrites, (unsigned long)b.o1Wraps,
                           (unsigned long)b.changedOnRestore, b.cpuSegs, b.buildPass, b.flatWhy[0] ? " | " : "", b.flatWhy);
}

// HUD panel (gpig_vr_hud.cpp + the XR quad): red after a gate refusal, an exception or a block; amber while a headset
// session or the flat test wants it and it is not armed; nothing with Panels=0
static void UiHudLine(const GPVrState& s) {
    const VrHudStatus& h = s.hud;
    const VrConfig& c = s.cfg;
    if (!c.panels) return;
    if (h.gateDone && !h.gateOk) { ImGui::TextColored(kVrRed, "HUD panel: off (%s)", h.gateWhy); return; }
    if (h.faulted) { ImGui::TextColored(kVrRed, "HUD panel: exception at %s: off for this run", h.faultWhere); return; }
    if (h.state == VRHS_BLOCKED) { ImGui::TextColored(kVrRed, "HUD panel: blocked: %s (Panels off and on retries)", h.why); return; }
    const VrXrStatus& x = s.xr;
    const bool session = x.phase == VRXP_SESSION;
    if (h.state != VRHS_ARMED) {
        if (session || c.panelFlatTest)
            ImGui::TextColored(kVrAmber, "HUD panel: not armed%s%s", h.why[0] ? ": " : "", h.why);
        else
            ImGui::TextDisabled("HUD panel: waits for Enter VR (%s lock, %.1f m, %.2f m wide)", VrHudLockName(c.hudLock),
                                c.hudDist, c.hudWidth);
        return;
    }
    ImGui::TextDisabled("HUD panel: %s | target %ux%u (gen %u) | binds %lu, frames %lu | %s lock%s | quads %lu (held %lu), "
                        "placements %lu, world omitted %lu%s%s",
                        h.flat ? "flat test" : "armed", h.rtW, h.rtH, h.rtGen, (unsigned long)h.binds, (unsigned long)h.frames,
                        x.hudLockNow == VRPL_HEAD ? "head" : x.hudLockNow == VRPL_WORLD ? "world" : VrHudLockName(c.hudLock),
                        c.hudLock == VRPL_HEAD && session && !x.viewOk ? " (no VIEW space: world)" : "",
                        (unsigned long)x.hudLayers, (unsigned long)x.hudHeldLayers, (unsigned long)x.hudPlacements,
                        (unsigned long)x.projOmitted, x.hudFailed ? " | swapchain: " : x.panelsLatched ? " | " : "",
                        x.hudFailed ? x.hudWhy : x.panelsLatched ? x.panelsWhy : "");
}

static void UiGateLines(const GPVrState& s) {
    static const char* const kGate[VRG_COUNT] = {"EX", "LOCK", "SWITCH", "S7", "TICK"};
    for (int g = 0; g < VRG_COUNT; g++)
        if (!s.gate[g].ok && s.gate[g].why[0]) ImGui::TextColored(kVrRed, "gate %s refused: %s", kGate[g], s.gate[g].why);
}

static void BtnMsg(bool err, const char* text, const char* why) { // why = NULL: the text alone
    _snprintf_s(s_btnMsg, sizeof(s_btnMsg), _TRUNCATE, "%s%s%s", text, why ? ": " : "", why ? why : "");
    s_btnErr = err;
}

static void UiButtons(const GPVrState& s) {
    // Enter VR / Exit VR, Recenter, Builder log (first row)
    const bool vrOn = s_mode.state != VRMODE_OFF; // main thread: the controller's own state
    if (!vrOn) {
        const char* ew = VrCoreEnterWhy();
        ImGui::BeginDisabled(ew != NULL);
        const bool enter = ImGui::Button("Enter VR###vrenter");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (ew) ImGui::SetTooltip("%s", ew);
            else
                ImGui::SetTooltip("Starts a headset session on the [VR] Runtime: the eye size switches to the runtime's recommended\n"
                                  "size x RenderScale (Resolution=auto; one dropped frame), stereo arms, the headset paces the\n"
                                  "game. The HUD and menus show on a panel (Panels); movies stay on the desktop.");
        }
        if (enter && !ew) {
            const char* r = VrCoreEnterVr("Settings");
            BtnMsg(r != NULL, r ? "Enter VR refused" : "VR starting", r);
        }
    } else {
        const bool exiting = s_mode.state == VRMODE_EXITING || s_mode.state == VRMODE_RESTORING;
        ImGui::BeginDisabled(exiting);
        const bool exitVr = ImGui::Button("Exit VR###vrenter");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", exiting ? "VR is ending" : "Ends the headset session; the game returns to its own size and pacing.");
        if (exitVr && !exiting) {
            VrCoreExitVr("Exit VR"); // the session end reason (vr-xr: session ended (Exit VR))
            BtnMsg(false, "VR ending", NULL);
        }
    }
    ImGui::SameLine();
    const bool canRecenter = s_mode.state == VRMODE_RUNNING || s_mode.state == VRMODE_PAUSED;
    ImGui::BeginDisabled(!canRecenter);
    const bool recenter = ImGui::Button("Recenter###vrrecenter");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", canRecenter ? "The current head direction becomes forward (the game camera's direction) and the head\n"
                                              "position becomes the camera position."
                                            : "only while a headset session runs");
    if (recenter && canRecenter) {
        VrCoreRecenter();
        BtnMsg(false, "recentre requested", NULL);
    }
    ImGui::SameLine();
    const bool armed = s.stereo.state == VRST_ARMED;
    ImGui::BeginDisabled(!armed);
    const bool blog = ImGui::Button("Builder log###vrblog");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", armed ? "Logs every camera-builder call for 300 frames (return address, world camera or other,\n"
                                        "update or render phase, inside the world pass or not): vr-render lines in the log."
                                      : "only while stereo is armed");
    if (blog && armed) {
        const char* r = VrRenderBuilderLog();
        BtnMsg(r != NULL, r ? "builder log refused" : "builder log starts at the next frame", r);
    }
    // Apply size / Run probe / Stereo (second row)
    UINT w = 0, h = 0;
    const char* why = vrOn ? "VR is on: Exit VR first" : VrD3d9SizeWhy(VRREQ_TOGGLE, &w, &h);
    char label[64];
    const char* verb = s.size.lock ? "Back to game size" : "Apply size";
    if (!why && w && h) _snprintf_s(label, sizeof(label), _TRUNCATE, "%s (%ux%u)###vrapply", verb, w, h);
    else _snprintf_s(label, sizeof(label), _TRUNCATE, "%s###vrapply", verb);
    ImGui::BeginDisabled(why != NULL);
    const bool apply = ImGui::Button(label);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (why) ImGui::SetTooltip("%s", why);
        else
            ImGui::SetTooltip("Switches the game's back buffer through its own lost-device recovery (one dropped frame). Runs in game flow 3 or 4\n"
                              "outside movies; a failed switch falls back to the previous size, then the game size.");
    }
    if (apply && !why) {
        const char* r = VrD3d9RequestSize(VRREQ_TOGGLE);
        BtnMsg(r != NULL, r ? "size switch refused" : "size switch queued", r);
    }
    ImGui::SameLine();
    const bool running = VrXrProbeRunning();
    const bool probeOff = running || vrOn;
    ImGui::BeginDisabled(probeOff);
    const bool probe = ImGui::Button("Run probe###vrprobe");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", running ? "a probe is running"
                                : vrOn ? "VR is on: Exit VR first"
                                       : "Loads the OpenXR runtime ([VR] Runtime) on its own thread, logs what it offers (runtime, extensions,\n"
                                         "eye sizes, D3D11 adapter) and tests the shared texture formats. No headset session.");
    if (probe && !probeOff) {
        char err[160] = "";
        if (VrXrStartProbe("button", err, sizeof(err))) BtnMsg(false, "probe started", NULL);
        else BtnMsg(true, "probe not started", err[0] ? err : "?");
    }
    // Stereo on / off: writes [VR] Stereo (the Settings row shows it; Save stores it); gpig_vr_render.cpp arms or disarms
    // at the next Present
    ImGui::SameLine();
    const char* swWhy = !g_vr.cfg.enabled ? "VR is off ([VR] Enabled=0)"
                        : !g_vr.d3d.exDevice ? "no Ex device: stereo needs the game on the Direct3D 9Ex device"
                        : g_vr.d3d.deviceDead ? "device lost (hung / removed): restart the game"
                        : !VrExDeviceActive() ? "the Ex device is not active" : NULL;
    ImGui::BeginDisabled(swWhy != NULL);
    const bool stereo = ImGui::Button(g_vr.cfg.stereo ? "Stereo off###vrstereo" : "Stereo on###vrstereo");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (swWhy) ImGui::SetTooltip("%s", swWhy);
        else
            ImGui::SetTooltip("Renders both eyes through the engine's own dual-eye loop into a shared eye texture (left | right).\n"
                              "MirrorMode picks what the desktop shows. Saved with the Stereo row. VR keeps stereo on while a\n"
                              "headset session runs, whatever this setting.");
    }
    if (stereo && !swWhy) {
        VrLock();
        g_vr.cfg.stereo = g_vr.cfg.stereo ? 0 : 1;
        VrUnlock();
        const UINT on = g_vr.cfg.stereo; // main thread: the only writer of cfg.stereo
        VrLog("vr: Stereo=%u (Settings button)", on);
        BtnMsg(false, on ? "stereo requested (arms at the next frame when the gates allow)" : "stereo off requested", NULL);
    }
    if (s_btnMsg[0]) {
        ImGui::SameLine();
        if (s_btnErr) ImGui::TextColored(kVrRed, "%s", s_btnMsg);
        else ImGui::TextColored(kVrAmber, "%s", s_btnMsg);
    }
}

void VrCoreDrawSettingsStatus() {
    if (!g_vr.cfg.enabled) {
        ImGui::TextDisabled("VR is off for this run ([VR] Enabled=0): set Enabled, Save, restart the game.");
        if (g_vr.cfg.fpFlatTest) { // the stance flat test runs without the VR device
            VrSnapshot(&s_ui);
            UiFpLine(s_ui);
        }
        return;
    }
    VrSnapshot(&s_ui);
    UiModeLines(s_ui);
    UiMoochLine(s_ui);
    UiFpLine(s_ui);
    UiBodyLine(s_ui);
    UiHudLine(s_ui);
    UiDeviceLine(s_ui);
    UiSizeLines(s_ui);
    UiVaLine(s_ui);
    UiProbeLines(s_ui);
    UiStereoLines(s_ui);
    UiTickLine(s_ui);
    UiGateLines(s_ui);
    UiButtons(s_ui);
}
