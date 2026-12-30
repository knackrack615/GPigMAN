// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR: the HUD panel. The game draws its windows once per render through the display's window walker (0x638FDx:
// the list [XD+0x1C], callback 0x638FA7 = hidden test, vt[12], vt[16]); XGameWnd (the world, the stereo eye loop) is in
// the front group, XPIPWnd / XExtraWnd / XMoviePlayer in the normal group and XHUDWnd (HUD, menus, help pane, menu
// pointer, loading screen, the screen fade widget) in the 0x1000 group, drawn last (insert rule 0x638E68). EndFrame (the
// display's vtable slot 12, XDisplay 0x6531F2) then draws the brightness filter and ends the scene.
//   U1  callback imm32 at 0x638FF1 -> VrHud_WalkCb: XHUDWnd binds the HUD target (cleared to transparent black); the
//       back-buffer classes drawn after it unbind around their own draw; every other window passes through.
//   U2  XDisplay slot 12 (0x6F84FC) -> VrHud_EndFrame: unbind, the premultiplied composite of the target over the back
//       buffer (the desktop keeps the stock picture), the desktop fade quad, the fade and the filter on the target, then
//       the stock EndFrame.
//   U3  device SetRenderState (vtable slot 57) -> VrHud_SetRS: while bound, the separate-alpha blend states follow the
//       colour blend (normal blending accumulates coverage, additive keeps it, opaque writes 1), so the target holds
//       premultiplied colour with exact coverage alpha. Installed once; a plain forwarder while nothing is bound.
//   U4..U6 eye markers (HudMarkersInEyes, headset session only): HUD widgets placed on a world point (target reticle,
//       scanner box, object labels) leave the panel and are drawn into each eye at that point (section "Eye markers").
//   EP  VrHudEyePost (after the right eye's copy): the fade and the filter over the eye texture. The fade alpha
//       [0x915B14] is 0 while XHUDWnd draws (the fade widget hides), so the fade reaches the world, the HUD target and
//       the desktop as quads instead.
// Write window: the HUD target and the eye texture are written only inside an XR frame after xrBeginFrame (the D3D11 copy
// of the previous frame is done) or while no headset session exists (PanelFlatTest); in a stock-limiter tick of a running
// session U1 passes through and the HUD draws on the back buffer as stock.
// Signatures (kVrHudSigs) are checked once with IsKnownBuild at the first Present that wants the HUD; none covers a
// patched byte (U1 0x638FF1..F4, U2 0x6F84FC..FF).
#include "gpig_vr.h"
#include <math.h>
#include <stdio.h>

// ============================================================================================
// Constants
// ============================================================================================
static const DWORD kU1Site = 0x00638FF1, kU1Stock = 0x00638FA7; // imm32 of `push 0x638FA7` at 0x638FF0
static const DWORD kXdPtr = 0x0099B5EC;                         // the display object (XDisplay)
static const DWORD kXdVt = 0x006F84CC, kU2Site = 0x006F84FC, kU2Stock = 0x006531F2; // XDisplay vtable, slot 12
static const DWORD kXdSkip = 0xAB4;                             // XD+0xAB4 != 0: EndFrame does nothing
static const DWORD kRsCache = 0x00AA5A78;                       // engine render-state cache (dword per state)
static const DWORD kFadeRgb = 0x00915B08, kFadeA = 0x00915B14;  // fade colour (r, g, b floats) and alpha
static const DWORD kFilterF = 0x0099B5D0, kFilterGate = 0x0099B5F8; // filter multipliers (3 floats), flag bit 1
static const DWORD kStamp = 0x00AA75F0;                         // frame stamp (+1 per tick)
static const DWORD kSlotSetRS = 57;
// window vtables (RTTI labels): bind / back-buffer classes
static const DWORD kVtHud = 0x00718334;                         // XHUDWnd
static const DWORD kVtBack[] = {0x006FA14C, 0x006F922C, 0x006F9804, 0x006F95F4, 0x006F96FC}; // XMoviePlayer, XGameWnd,
                                                                // XPIPWnd, XExtraWnd, XAuxWnd
static const DWORD kWaitMsCap = 20;
// eye markers
// U4: two 12-byte functor calls `mov eax,[ecx]; mov eax,[eax+4]; lea edx,[esp+N]; push edx; call eax`
static const BYTE kU4Stock[2][12] = {
    {0x8B, 0x01, 0x8B, 0x40, 0x04, 0x8D, 0x54, 0x24, 0x0C, 0x52, 0xFF, 0xD0}, // 0x5C4692: +0x10 position (update 0x5C4610)
    {0x8B, 0x01, 0x8B, 0x40, 0x04, 0x8D, 0x54, 0x24, 0x04, 0x52, 0xFF, 0xD0}, // 0x5C2BEF: +0x6C rect (container vt[6])
};
static const DWORD kU4Sites[2] = {0x005C4692, 0x005C2BEF};
static const DWORD kRectFunctorVt = 0x0071A148, kRectFn = 0x005E6150; // the scan reticle box: reticle point, eased
static const DWORD kProjFn = 0x0052C970;                        // world -> mono pixel (handler+0x9FC); thiscall, ret 0x14
static const DWORD kU5Sites[] = {0x0052EF55, 0x00475D27, 0x004760BE, 0x0047619E, 0x0047627E, 0x004A0364};
static const DWORD kU5N = (DWORD)(sizeof(kU5Sites) / sizeof(kU5Sites[0]));
static const DWORD kReticleFunctorVt = 0x00718CDC, kReticleFn = 0x005CCFF0; // the target reticle's position functor
static const DWORD kExec2D = 0x00660908;                        // the window 2D executor (thiscall wnd, no arguments)
static const DWORD kChunkData = 0x10, kChunkBytes = 0x1FF0;    // 2D list chunk: +0 used bytes, data at +0x10
struct HudDispSlot { DWORD vt; DWORD stock; };                  // widget vtables: slot 2 (+8) = the draw dispatch
static const HudDispSlot kU6[] = {
    {0x0071843C, 0x005C3A30}, {0x00718484, 0x005C3A30}, {0x007184CC, 0x005C3A30}, {0x00718534, 0x005C3A30},
    {0x0071857C, 0x005C3080}, {0x007185C4, 0x005C3A30}, {0x0071860C, 0x005C3A30}, {0x0071865C, 0x005C50D0},
    {0x007186B4, 0x005C3A30}, {0x0071870C, 0x005C3A30}, {0x007187AC, 0x005C3A30}, {0x007187F4, 0x005C3A30},
    {0x0071883C, 0x005C3A30}, {0x00718884, 0x005C3A30}, {0x007188FC, 0x005C3A30}, {0x00718944, 0x005C3A30},
};
static const UINT kU6N = (UINT)(sizeof(kU6) / sizeof(kU6[0]));
enum { MK_RECS = 32, MK_SPANS = 32, MK_CHUNKS = 16, MK_WNDS = 4 };

typedef HRESULT(STDMETHODCALLTYPE* SetRS_t)(IDirect3DDevice9*, D3DRENDERSTATETYPE, DWORD);
typedef bool(__cdecl* WalkCb_t)(void* node, int param);
typedef char(__fastcall* EndFrame_t)(void* xd, void* edx);
typedef float*(__fastcall* FunctorInv_t)(void* functor, void* edx, float* out);           // thiscall, ret 4
typedef bool(__fastcall* Proj_t)(void* h, void* edx, float x, float y, float z, float w, float* out); // ret 0x14
typedef void(__fastcall* Disp_t)(void* widget, void* edx, void* wnd);                      // thiscall, ret 4
typedef void(__fastcall* Exec_t)(void* wnd, void* edx);                                   // thiscall, plain ret

struct VrHudSig { const char* name; DWORD addr; const char* bytes; int part; };
enum { HP_HUD = 0, HP_FADE, HP_FILTER, HP_EYE };
static const VrHudSig kVrHudSigs[] = {
    {"VR_P_ListIter", 0x006145B3, "85 C9 56 74 18 FF 74 24 0C 8B 71 04 51 FF 54 24 10 84 C0 59 59 74 0C", HP_HUD},
    {"VR_P_WalkHead", 0x00638FE6, "8B 4E 1C 85 C9 5E 74 0C 6A 00 68", HP_HUD},
    {"VR_P_WalkTail", 0x00638FF5, "E8 B9 B5 FD FF C3", HP_HUD},
    {"VR_P_WalkCb", 0x00638FA7,
     "56 8B 74 24 08 8D 46 FC F7 DE 1B F6 23 F0 66 F7 46 70 00 80 74 04 B0 01 5E C3 8B 06 8B CE FF 50 30 8B 06 8B CE 5E FF 60 40",
     HP_HUD},
    {"VR_P_EndFrameHead", 0x006531F2, "55 8B EC 83 EC 28 56 8B F1 80 BE B4 0A 00 00 00 0F 85 D8 02 00 00", HP_HUD},
    {"VR_P_EndFrameScene", 0x006534CA, "A1 C8 B6 99 00 8B 08 50 FF 91 A8 00 00 00 50 E8 B3 EC 00 00 59 5B B0 01", HP_HUD},
    {"VR_P_RenderEntry", 0x0060AF4F, "56 8B 35 EC B5 99 00 8B 06 8B CE FF 50 2C 8B CE E8 6C E0 02 00 8B 06 8B CE 5E FF 60 30",
     HP_HUD},
    {"VR_P_SetRSCache", 0x00664CE4, "8B 54 24 04 8B 4C 24 08 8D 04 95 78 5A AA 00 39 08 74 1B", HP_HUD},
    {"VR_P_SetRSDevice", 0x00664CFB, "A1 C8 B6 99 00 8B 30 52 50 FF 96 E4 00 00 00", HP_HUD},
    {"VR_P_HudFlags", 0x005C1D20, "81 4E 70 04 10 00 02", HP_HUD},
    {"VR_P_FadeColour", 0x005E7310, "8B 44 24 04 F3 0F 10 05 08 5B 91 00", HP_FADE},
    {"VR_P_FadeVisible", 0x005E7350, "F3 0F 10 05 14 5B 91 00 0F 2F 05 2C 74 8B 00", HP_FADE},
    {"VR_P_FilterGate", 0x006533A7, "F6 05 F8 B5 99 00 02 0F 84 16 01 00 00", HP_FILTER},
    {"VR_P_FilterStore", 0x004978D5, "F3 0F 11 05 D8 B5 99 00 F3 0F 11 05 D4 B5 99 00 F3 0F 11 0D D0 B5 99 00", HP_FILTER},
    {"VR_P_PosBindHead", 0x005C468B, "8B 4E 10 85 C9 74 4C", HP_EYE},
    {"VR_P_PosBindTail", 0x005C469E, "F3 0F 10 44 24 0C F3 0F 10 56 4C", HP_EYE},
    {"VR_P_RectBindHead", 0x005C2BE0, "83 EC 10 56 8B F1 83 7E 6C 00 74 38 8B 4E 6C", HP_EYE},
    {"VR_P_RectBindTail", 0x005C2BFB, "D9 44 24 10 83 EC 10 D9 5C 24 0C 8B CE", HP_EYE},
    {"VR_P_FunctorInvoke", 0x005D4060, "8B C1 8B 50 08 83 EC 08 8D 0C 24 51 8B 48 04 FF D2", HP_EYE},
    {"VR_P_ReticleFn", 0x005CCFF0, "A1 A4 2A 91 00 83 EC 08 85 C0 56", HP_EYE},
    {"VR_P_ProjFn", 0x0052C970, "83 EC 30 F3 0F 10 81 1C 0A 00 00", HP_EYE},
    {"VR_P_ProjWrapHead", 0x0052EF4A, "F3 0F 10 44 24 24 F3 0F 11 40 0C", HP_EYE},
    {"VR_P_ProjWrapTail", 0x0052EF5A, "84 C0 74 61", HP_EYE},
    {"VR_P_DispBase", 0x005C3A30, "57 8B F9 F6 47 04 01 74 31 8B 07 8B 50 04", HP_EYE},
    {"VR_P_DispDelegate", 0x005C3080, "57 8B F9 F6 47 04 01 74 52 8B 4F 5C", HP_EYE},
    {"VR_P_DispSelect", 0x005C50D0, "56 8B F1 8B 4E 2C 85 C9 57 8B 7C 24 0C", HP_EYE},
    {"VR_P_Exec2D", 0x00660908, "55 8D 6C 24 88 81 EC E0 00 00 00", HP_EYE},
    {"VR_P_Exec2DChunk", 0x00660A4E, "8B 08 85 C9 89 4D 6C 8D 70 10", HP_EYE},
    {"VR_P_Exec2DTypes", 0x00660A5E,
     "8B 06 48 0F 84 4C 07 00 00 48 0F 84 E0 06 00 00 48 0F 84 6E 06 00 00 48 0F 84 18 05 00 00 48 0F 84 22 01 00 00 48 0F 85 E8 07 00 00",
     HP_EYE},
    {"VR_P_Exec2DQuadXY", 0x00660AB7, "0F BF 46 08 89 45 70", HP_EYE},
    {"VR_P_Exec2DSpriteXY", 0x00660BCE, "0F BF 46 08 0F BF 4E 0A 0F B7 56 0C", HP_EYE},
    {"VR_P_Exec2DRectX", 0x00660FAB, "0F BF 4E 08 89 4D 74", HP_EYE},
    {"VR_P_Exec2DViewXY", 0x0066114E, "0F BF 46 04 89 45 58", HP_EYE},
};
static const UINT kSigN = (UINT)(sizeof(kVrHudSigs) / sizeof(kVrHudSigs[0]));

// ============================================================================================
// State (device thread)
// ============================================================================================
static VrHudStatus s_hs;
static bool s_pubNow;
static DWORD s_pubTick;
static bool s_wantPrev;                   // Panels / gate / session wanted the sites at the last Present
static IDirect3DDevice9* s_dev;           // the device the target belongs to
static IDirect3DTexture9* s_rtTex;
static IDirect3DSurface9* s_rtSurf;
static UINT s_rtW, s_rtH;
static DWORD s_rtFailTick;
static IDirect3DStateBlock9* s_sb;        // D3DSBT_ALL, for every proxy draw (captured before, applied after)
static IDirect3DQuery9* s_q;              // event query after the render (VrHudEndRender)
static DWORD s_qStamp;                    // the stamp its Issue belongs to (0 = none)
// U3
static void** s_u3Vt;
static SetRS_t s_oSetRS;
static bool s_u3Installed;
// per render
static bool s_2d;                         // the HUD target is bound (between the XHUDWnd bind and U2 / the orphan close)
static bool s_boundOnce;                  // the target was bound in this render (no second clear)
static bool s_fadeOurs; static float s_fadeSaved; // [0x915B14] holds our 0.0 (the value it had)
static float s_fadeRgbNow[3], s_fadeANow; // fade read at the bind
static DWORD s_dest;                      // the last colour DESTBLEND (U3)
static DWORD s_freshStamp;                // the frame stamp of the last completed bind + composite
static DWORD s_bindStampPrev;             // the stamp of the last bind (EP: the HUD drew in the last render)
static bool s_shownLast;                  // the last XR frame sent the HUD quad
static UINT s_recentre;
static DWORD s_vtLogged[16]; static UINT s_vtLoggedN;
// eye markers: a widget whose position functor projected a world point (or is the target reticle) this frame
// a = anchor (display px); world = sized from the scene (scan box), ppt = the HUD projection's pixels per view tangent
// there (x, y; 0 = unknown): the eye scale is the eye's pixels per tangent over it
struct HudMkRec { DWORD w; DWORD stamp; bool inf, world; float P[3]; double a[2], ppt[2]; };
static HudMkRec s_mkRec[MK_RECS];
static bool s_mkRecOn;                    // U4..U6 armed and the markers wanted (set at Present)
static bool s_mkArmed;                    // U4..U6 hold our values
static void* s_pbWidget;                  // U4: the widget whose position functor runs (U5 records into it)
static bool s_pbProj; static float s_pbP[3], s_pbPx[2]; // the projection inside: world point, its pixel
static bool s_pbRect;                     // inside a rect functor (U4 second site): measure the projection's scale
static double s_pbPpt[2]; static bool s_pbPptOk; // that projection's pixels per view tangent at the point
static double s_rectPpt[2];               // the last measured one (a box without a target keeps its size)
// per HUD pass: the marker records taken out of the window lists (copies with their state context)
struct HudMkSpan { DWORD wnd; int rec; UINT off, len; };
static bool s_mkLayer;                    // this HUD pass takes the markers out (decided at the first bind)
static int s_mkCapDepth;
static BYTE s_mkBuf[kChunkBytes]; static UINT s_mkBufN;
static HudMkSpan s_mkSpan[MK_SPANS]; static UINT s_mkSpanN;
static __declspec(align(16)) BYTE s_mkChunk[kChunkData + kChunkBytes]; // the executor's list while it draws one eye
static DWORD s_mkArr[1];
static IDirect3DTexture9* s_mkTex[2];     // the marker layer of each eye (W x H, premultiplied)
static IDirect3DSurface9* s_mkSurf[2];
static DWORD s_mkFailTick;

// ============================================================================================
// Small helpers
// ============================================================================================
#define HUD_REL(p) do { if (p) { (p)->Release(); (p) = NULL; } } while (0)

static void HudCopy(char* dst, size_t cap, const char* s) { strncpy_s(dst, cap, s ? s : "", _TRUNCATE); }

static void HudFault(const char* where) {
    if (s_hs.faulted) return;
    s_hs.faulted = true;
    HudCopy(s_hs.faultWhere, sizeof(s_hs.faultWhere), where);
    s_pubNow = true;
    VrLog("vr-hud: exception in %s: the HUD panel stays off for this run", where);
}

static bool HudRd32(DWORD a, DWORD* v) {
    __try {
        *v = *(const volatile DWORD*)a;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool HudRdF(DWORD a, float* v) {
    __try {
        *v = *(const volatile float*)a;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool HudWrF(DWORD a, float v) {
    __try {
        *(volatile float*)a = v;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static DWORD HudStampNow() {
    DWORD s = 0;
    HudRd32(kStamp, &s);
    return s;
}

static bool HudSessionReads() { return g_vr.xr.phase == VRXP_SESSION; }

// The write window (see the file header)
static bool HudWriteOk() {
    const int ph = g_vr.xr.phase;
    if (ph == VRXP_SESSION) return VrLoopRenderWindow();
    return ph != VRXP_BRINGUP && ph != VRXP_TEARDOWN;
}

static bool HudFlat() { return g_vr.cfg.panelFlatTest != 0 && !HudSessionReads(); }

const char* VrHudStateName(int st) {
    return st == VRHS_ARMED ? "armed" : st == VRHS_BLOCKED ? "blocked" : "off";
}
const char* VrHudLockName(UINT v) { return v == VRPL_HEAD ? "head" : "world"; }

static void HudPublish(bool force) {
    const DWORD now = GetTickCount();
    if (!force && !s_pubNow && now - s_pubTick < 1000) return;
    s_pubNow = false;
    s_pubTick = now;
    VrLock();
    g_vr.hud = s_hs;
    VrUnlock();
}

// ============================================================================================
// Gate
// ============================================================================================
static bool HudVtData() {
    DWORD a = 0, b = 0, c = 0, d = 0;
    if (!HudRd32(kVtHud + 16 * 4, &a) || a != 0x00621CEB) return false; // XHUDWnd slot 16
    if (!HudRd32(kXdVt + 11 * 4, &b) || b != 0x00652462) return false;  // XDisplay slots 11 / 13
    if (!HudRd32(kXdVt + 13 * 4, &c) || c != 0x006510A5) return false;
    if (!HudRd32(kU1Site, &d) || d != kU1Stock) return false;           // U1 stock (checked before the first arm)
    return true;
}

static void HudGate() {
    if (s_hs.gateDone) return;
    s_hs.gateDone = true;
    s_pubNow = true;
    if (!IsKnownBuild()) {
        HudCopy(s_hs.gateWhy, sizeof(s_hs.gateWhy), "build not recognised");
        VrLog("vr-hud: gate refused: build not recognised");
        return;
    }
    bool part[4] = {true, true, true, true};
    const char* first[4] = {NULL, NULL, NULL, NULL};
    for (UINT i = 0; i < kSigN; i++) {
        if (BytesAt(kVrHudSigs[i].addr, kVrHudSigs[i].bytes)) { s_hs.sigs++; continue; }
        const int p = kVrHudSigs[i].part;
        if (part[p]) first[p] = kVrHudSigs[i].name;
        part[p] = false;
    }
    if (part[HP_HUD] && !HudVtData()) { part[HP_HUD] = false; first[HP_HUD] = "vtable data / U1 stock"; }
    s_hs.gateOk = part[HP_HUD];
    s_hs.fadeOk = part[HP_HUD] && part[HP_FADE];
    s_hs.filterOk = part[HP_HUD] && part[HP_FILTER];
    s_hs.mkGateOk = part[HP_HUD] && part[HP_EYE];
    if (!part[HP_EYE]) _snprintf_s(s_hs.mkGateWhy, sizeof(s_hs.mkGateWhy), _TRUNCATE, "signature %s mismatch", first[HP_EYE]);
    if (!s_hs.gateOk) {
        _snprintf_s(s_hs.gateWhy, sizeof(s_hs.gateWhy), _TRUNCATE, "signature %s mismatch", first[HP_HUD]);
        VrLog("vr-hud: gate refused: %s", s_hs.gateWhy);
        return;
    }
    VrLog("vr-hud: gate ok (%u signatures)%s%s%s%s%s%s", s_hs.sigs, s_hs.fadeOk ? "" : "; fade off: ",
          s_hs.fadeOk ? "" : first[HP_FADE], s_hs.filterOk ? "" : "; filter off: ", s_hs.filterOk ? "" : first[HP_FILTER],
          s_hs.mkGateOk ? "" : "; eye markers off: ", s_hs.mkGateOk ? "" : first[HP_EYE]);
}

// ============================================================================================
// Sites
// ============================================================================================
static bool __cdecl VrHud_WalkCb(void* node, int param);
static char __fastcall VrHud_EndFrame(void* xd, void* edx);
static HRESULT STDMETHODCALLTYPE VrHud_SetRS(IDirect3DDevice9* dev, D3DRENDERSTATETYPE st, DWORD v);

static bool HudSwap(DWORD addr, DWORD expect, DWORD val, bool code, DWORD* cur) {
    DWORD old;
    *cur = 0;
    if (!VirtualProtect((void*)addr, 4, code ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &old)) return false;
    const LONG prev = InterlockedCompareExchange((volatile LONG*)addr, (LONG)val, (LONG)expect);
    VirtualProtect((void*)addr, 4, old, &old);
    if (code) FlushInstructionCache(GetCurrentProcess(), (void*)addr, 4);
    *cur = (DWORD)prev;
    return (DWORD)prev == expect;
}

static int HudSiteState(DWORD addr, DWORD stock, DWORD ours) {
    DWORD v = 0;
    if (!HudRd32(addr, &v)) return VRPS_FOREIGN;
    return v == stock ? VRPS_STOCK : v == ours ? VRPS_OURS : VRPS_FOREIGN;
}

static void HudMkSitesRead();

static void HudSitesRead() {
    s_hs.site[VRHU_U1] = HudSiteState(kU1Site, kU1Stock, (DWORD)&VrHud_WalkCb);
    s_hs.site[VRHU_U2] = HudSiteState(kU2Site, kU2Stock, (DWORD)&VrHud_EndFrame);
    s_hs.site[VRHU_U3] = s_u3Installed ? VRPS_OURS : VRPS_STOCK;
    HudMkSitesRead();
}

// U3: once per device vtable (a forwarder while nothing is bound). false = not installed (the alpha fix stays off).
static bool HudU3Ensure(IDirect3DDevice9* dev) {
    void** vt = *(void***)dev;
    if (s_u3Installed) return vt == s_u3Vt;
    if (vt[kSlotSetRS] == (void*)&VrHud_SetRS) return false; // ours without an original: never expected
    if (!PatchSlot(vt, kSlotSetRS, (void*)&VrHud_SetRS, (void**)&s_oSetRS) || !s_oSetRS) return false;
    s_u3Vt = vt;
    s_u3Installed = true;
    VrLog("vr-hud: U3 SetRenderState hook installed (device vtable %p)", vt);
    return true;
}

// ============================================================================================
// Eye markers: sites. Widgets update their position through the +0x10 functor (update 0x5C4610, call at 0x5C469C) and
// cache it in their rect; the world-placed ones project with 0x52C970. Draw only queues records into the window's 2D list
// (executed by 0x660908 at the end of the window's scene).
//   U4  0x5C4692 (12 bytes) -> `call Cave_PosBind`: the functor call with the widget noted (HudPosBind); the projection
//       that runs inside it (U5) or the target reticle's functor (its no-target answer is the aim point on the screen)
//       makes the widget a marker of this frame, with its world point or its screen direction. 0x5C2BEF (12 bytes) ->
//       `call Cave_RectBind`: the same for a container's +0x6C rect functor (vt[6] 0x5C2BE0, then SetRect), e.g. the
//       scan reticle box 0x5E6150 (the reticle point minus half its size, clamped, eased): the anchor is the projected
//       pixel, or without a target the box centre as a direction.
//   U5  the six calls of 0x52C970 (rel32) -> VrHud_Proj: the stock projection; inside U4 its world point and pixel noted.
//   U6  slot 2 (+8) of the 16 widget vtables -> the dispatch hooks: a marker's dispatch during the HUD pass is followed by
//       a copy of the records it appended (with the texture and blend state before them); the originals collapse to
//       nothing on the panel. At U2 the copies run through the executor once per eye into the eye layers, moved to the
//       marker's pixel in that eye, and the layers go over the eye texture.
// ============================================================================================
static void __fastcall HudPosBind(void* functor, float* out, void* widget);
static void __fastcall HudRectBind(void* functor, float* out, void* widget);
static bool __fastcall VrHud_Proj(void* h, void* edx, float x, float y, float z, float w, float* out);
static void __fastcall VrHud_DispBase(void* w, void* edx, void* wnd);
static void __fastcall VrHud_DispDelegate(void* w, void* edx, void* wnd);
static void __fastcall VrHud_DispSelect(void* w, void* edx, void* wnd);

// U4 code: the update's out vector is its [esp+0x0C] (+4 here for the return address), the functor ecx, the widget esi;
// HudPosBind (__fastcall: ecx functor, edx out, one stack argument) pops the widget
static __declspec(naked) void Cave_PosBind() {
    __asm {
        lea edx, [esp + 0x10]
        push esi
        call HudPosBind
        ret
    }
}

// The rect functor call: the out rect is the caller's [esp+4] (+4 for the return address)
static __declspec(naked) void Cave_RectBind() {
    __asm {
        lea edx, [esp + 0x8]
        push esi
        call HudRectBind
        ret
    }
}

static void HudU4Bytes(UINT i, BYTE b[12]) {
    const DWORD cave = i == 0 ? (DWORD)&Cave_PosBind : (DWORD)&Cave_RectBind;
    const DWORD rel = cave - (kU4Sites[i] + 5);
    b[0] = 0xE8;
    memcpy(b + 1, &rel, 4);
    memset(b + 5, 0x90, 7);
}

static int HudU4One(UINT i) {
    BYTE cur[12], ours[12];
    __try {
        memcpy(cur, (const void*)kU4Sites[i], 12);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return VRPS_FOREIGN;
    }
    HudU4Bytes(i, ours);
    return !memcmp(cur, kU4Stock[i], 12) ? VRPS_STOCK : !memcmp(cur, ours, 12) ? VRPS_OURS : VRPS_FOREIGN;
}

static bool HudCodeWrite(DWORD addr, const void* bytes, DWORD n) {
    DWORD old;
    if (!VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)addr, bytes, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
    return true;
}

static int HudU5State(DWORD site) {
    BYTE op = 0;
    DWORD rel = 0;
    __try {
        op = *(const BYTE*)site;
        rel = *(const DWORD*)(site + 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return VRPS_FOREIGN;
    }
    const DWORD dest = site + 5 + rel;
    if (op != 0xE8) return VRPS_FOREIGN;
    return dest == kProjFn ? VRPS_STOCK : dest == (DWORD)&VrHud_Proj ? VRPS_OURS : VRPS_FOREIGN;
}

static bool HudU5Write(DWORD site, DWORD dest) {
    const DWORD rel = dest - (site + 5);
    return HudCodeWrite(site + 1, &rel, 4);
}

static DWORD HudU6Hook(DWORD stock) {
    return stock == 0x005C3080 ? (DWORD)&VrHud_DispDelegate
         : stock == 0x005C50D0 ? (DWORD)&VrHud_DispSelect : (DWORD)&VrHud_DispBase;
}

static int HudU6State(UINT i) {
    DWORD v = 0;
    if (!HudRd32(kU6[i].vt + 8, &v)) return VRPS_FOREIGN;
    return v == kU6[i].stock ? VRPS_STOCK : v == HudU6Hook(kU6[i].stock) ? VRPS_OURS : VRPS_FOREIGN;
}

// all stock -> STOCK, all ours -> OURS, anything else FOREIGN
static int HudGroupState(int (*one)(UINT), UINT n) {
    int st = -1;
    for (UINT i = 0; i < n; i++) {
        const int s = one(i);
        if (st < 0) st = s;
        else if (s != st) return VRPS_FOREIGN;
    }
    return st < 0 ? VRPS_STOCK : st;
}
static int HudU5One(UINT i) { return HudU5State(kU5Sites[i]); }

static void HudMkSitesRead() {
    s_hs.site[VRHU_U4] = HudGroupState(HudU4One, 2);
    s_hs.site[VRHU_U5] = HudGroupState(HudU5One, kU5N);
    s_hs.site[VRHU_U6] = HudGroupState(HudU6State, kU6N);
}

// Memory only (also from DllMain detach): every site back where it holds ours
static void HudMkDisarm() {
    s_mkRecOn = false;
    s_mkLayer = false;
    s_pbWidget = NULL;
    for (UINT i = 0; i < 2; i++)
        if (HudU4One(i) == VRPS_OURS) HudCodeWrite(kU4Sites[i], kU4Stock[i], 12);
    for (DWORD i = 0; i < kU5N; i++)
        if (HudU5State(kU5Sites[i]) == VRPS_OURS) HudU5Write(kU5Sites[i], kProjFn);
    DWORD cur = 0;
    for (UINT i = 0; i < kU6N; i++) HudSwap(kU6[i].vt + 8, HudU6Hook(kU6[i].stock), kU6[i].stock, false, &cur);
    if (s_mkArmed) VrLog("vr-hud: eye markers disarmed");
    s_mkArmed = false;
    HudMkSitesRead();
}

// U6, U5, U4 (records start last); all or none. false = why filled, every site stock.
static bool HudMkArm(char* why, size_t cap) {
    if (s_mkArmed) return true;
    for (UINT i = 0; i < 2; i++)
        if (HudU4One(i) == VRPS_FOREIGN) {
            _snprintf_s(why, cap, _TRUNCATE, "U4 0x%08X holds other bytes", (unsigned)kU4Sites[i]);
            return false;
        }
    for (DWORD i = 0; i < kU5N; i++)
        if (HudU5State(kU5Sites[i]) == VRPS_FOREIGN) {
            _snprintf_s(why, cap, _TRUNCATE, "U5 0x%08X does not call 0x%08X", (unsigned)kU5Sites[i], (unsigned)kProjFn);
            return false;
        }
    for (UINT i = 0; i < kU6N; i++)
        if (HudU6State(i) == VRPS_FOREIGN) {
            _snprintf_s(why, cap, _TRUNCATE, "U6 vtable 0x%08X slot 2 holds another function", (unsigned)kU6[i].vt);
            return false;
        }
    bool ok = true;
    DWORD cur = 0;
    for (UINT i = 0; ok && i < kU6N; i++)
        if (!HudSwap(kU6[i].vt + 8, kU6[i].stock, HudU6Hook(kU6[i].stock), false, &cur) && cur != HudU6Hook(kU6[i].stock))
            ok = false;
    for (DWORD i = 0; ok && i < kU5N; i++)
        if (HudU5State(kU5Sites[i]) == VRPS_STOCK && !HudU5Write(kU5Sites[i], (DWORD)&VrHud_Proj)) ok = false;
    for (UINT i = 0; ok && i < 2; i++)
        if (HudU4One(i) == VRPS_STOCK) {
            BYTE b[12];
            HudU4Bytes(i, b);
            ok = HudCodeWrite(kU4Sites[i], b, 12);
        }
    if (!ok) {
        HudCopy(why, cap, "a site write failed");
        HudMkDisarm();
        return false;
    }
    s_mkArmed = true;
    HudMkSitesRead();
    VrLog("vr-hud: eye markers armed (U4 x2 U5 x%u U6 x%u)", (unsigned)kU5N, kU6N);
    return true;
}

static void HudUnbind(IDirect3DDevice9* dev, bool restoreFade);

static void HudDisarm(const char* why, bool log) {
    if (s_2d && s_dev) HudUnbind(s_dev, true);
    HudMkDisarm();
    DWORD cur = 0;
    HudSwap(kU1Site, (DWORD)&VrHud_WalkCb, kU1Stock, true, &cur);
    HudSwap(kU2Site, (DWORD)&VrHud_EndFrame, kU2Stock, false, &cur);
    HudSitesRead();
    if (s_hs.state == VRHS_ARMED) {
        s_hs.state = VRHS_OFF;
        if (log) VrLog("vr-hud: disarmed (%s)", why);
    }
    HudCopy(s_hs.why, sizeof(s_hs.why), why);
    s_pubNow = true;
}

static void HudBlock(const char* why) {
    HudDisarm(why, false);
    s_hs.state = VRHS_BLOCKED;
    s_hs.latched = true;
    HudCopy(s_hs.why, sizeof(s_hs.why), why);
    VrLog("vr-hud: blocked: %s", why);
    s_pubNow = true;
}

// U2 then U1 (the bind is reachable only once the unbind exists); any failure -> BLOCKED with the sites back
static bool HudArm(IDirect3DDevice9* dev) {
    DWORD xd = 0, xdVt = 0;
    if (!HudRd32(kXdPtr, &xd) || !xd || !HudRd32(xd, &xdVt) || xdVt != kXdVt) {
        char t[96];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "the display object's vtable is 0x%08X, not XDisplay 0x%08X", (unsigned)xdVt,
                    (unsigned)kXdVt);
        HudBlock(t);
        return false;
    }
    const bool u3 = HudU3Ensure(dev);
    DWORD cur = 0;
    if (!HudSwap(kU2Site, kU2Stock, (DWORD)&VrHud_EndFrame, false, &cur) && cur != (DWORD)&VrHud_EndFrame) {
        char t[96];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "U2 0x%08X holds 0x%08X", (unsigned)kU2Site, (unsigned)cur);
        HudBlock(t);
        return false;
    }
    if (!HudSwap(kU1Site, kU1Stock, (DWORD)&VrHud_WalkCb, true, &cur) && cur != (DWORD)&VrHud_WalkCb) {
        char t[96];
        _snprintf_s(t, sizeof(t), _TRUNCATE, "U1 0x%08X holds 0x%08X", (unsigned)kU1Site, (unsigned)cur);
        HudBlock(t);
        return false;
    }
    HudSitesRead();
    s_hs.state = VRHS_ARMED;
    s_hs.why[0] = 0;
    s_pubNow = true;
    VrLog("vr-hud: armed (U1 U2%s)%s", u3 ? " U3" : "", s_hs.flat ? ": flat test" : "");
    return true;
}

// ============================================================================================
// Target and helper objects
// ============================================================================================
static void HudRelease() {
    for (int e = 0; e < 2; e++) { // the eye marker layers
        HUD_REL(s_mkSurf[e]);
        HUD_REL(s_mkTex[e]);
    }
    HUD_REL(s_q);
    s_qStamp = 0;
    HUD_REL(s_sb);
    HUD_REL(s_rtSurf);
    HUD_REL(s_rtTex);
    s_rtW = s_rtH = 0;
    s_hs.rtW = s_hs.rtH = 0;
    s_hs.rtHandle = 0;
    s_freshStamp = 0;
    s_pubNow = true;
}

// The target at the back-buffer size (shared, render target, A8R8G8B8); false = none this frame
static bool HudTargetEnsure(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = NULL;
    D3DSURFACE_DESC d;
    memset(&d, 0, sizeof(d));
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return false;
    const HRESULT hd = bb->GetDesc(&d);
    bb->Release();
    if (FAILED(hd) || !d.Width || !d.Height) return false;
    if (s_rtTex && s_rtSurf && s_rtW == d.Width && s_rtH == d.Height && s_dev == dev) {
        if (!s_sb) dev->CreateStateBlock(D3DSBT_ALL, &s_sb);
        if (!s_q) dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_q);
        return s_sb != NULL;
    }
    if (s_rtFailTick && GetTickCount() - s_rtFailTick < 5000) return false;
    HudRelease();
    s_dev = dev;
    HANDLE h = NULL;
    HRESULT hr = dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &s_rtTex, &h);
    if (SUCCEEDED(hr) && s_rtTex) hr = s_rtTex->GetSurfaceLevel(0, &s_rtSurf);
    if (SUCCEEDED(hr) && s_rtSurf) hr = dev->CreateStateBlock(D3DSBT_ALL, &s_sb);
    if (FAILED(hr) || !s_rtTex || !s_rtSurf || !s_sb) {
        s_hs.rtHr = FAILED(hr) ? hr : E_FAIL;
        HudRelease();
        s_rtFailTick = GetTickCount() | 1;
        VrLog("vr-hud: HUD target %ux%u not created (0x%08X): retry in 5 s", d.Width, d.Height, (unsigned)s_hs.rtHr);
        return false;
    }
    dev->CreateQuery(D3DQUERYTYPE_EVENT, &s_q); // no query = never fresh in XR frames (flat test unaffected)
    dev->ColorFill(s_rtSurf, NULL, D3DCOLOR_ARGB(0, 0, 0, 0));
    s_rtFailTick = 0;
    s_rtW = d.Width;
    s_rtH = d.Height;
    s_hs.rtW = d.Width;
    s_hs.rtH = d.Height;
    s_hs.rtGen++;
    s_hs.rtHandle = (DWORD)(UINT_PTR)h;
    s_hs.rtHr = hr;
    s_pubNow = true;
    VrLog("vr-hud: HUD target %ux%u (handle 0x%08X, generation %u)", d.Width, d.Height, (unsigned)s_hs.rtHandle, s_hs.rtGen);
    VrVaLog("HUD target");
    return true;
}

// ============================================================================================
// Drawing (inside the game's scene; every call between a state-block Capture and Apply)
// ============================================================================================
struct HudTexV { float x, y, z, rhw, u, v; };
struct HudColV { float x, y, z, rhw; DWORD c; };

static void HudBaseState(IDirect3DDevice9* dev) {
    dev->SetVertexShader(NULL);
    dev->SetPixelShader(NULL);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

static void HudColourQuad(IDirect3DDevice9* dev, float w, float h, DWORD colour, DWORD src, DWORD dst, DWORD writeMask) {
    dev->SetTexture(0, NULL);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetRenderState(D3DRS_SRCBLEND, src);
    dev->SetRenderState(D3DRS_DESTBLEND, dst);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, writeMask);
    const HudColV v[4] = {{-0.5f, -0.5f, 0, 1, colour}, {w - 0.5f, -0.5f, 0, 1, colour}, {-0.5f, h - 0.5f, 0, 1, colour},
                          {w - 0.5f, h - 0.5f, 0, 1, colour}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(HudColV));
}

static BYTE HudByte(float f) {
    if (!(f > 0.0f)) return 0;
    if (f >= 1.0f) return 255;
    return (BYTE)(f * 255.0f + 0.5f);
}

// The fade (rgb, a) as read now; false = no visible fade or the fade part is off
static bool HudFadeNow(float rgb[3], float* a) {
    if (!s_hs.fadeOk) return false;
    float v[4] = {0, 0, 0, 0};
    for (int k = 0; k < 3; k++) HudRdF(kFadeRgb + 4 * k, &v[k]);
    HudRdF(kFadeA, &v[3]);
    for (int k = 0; k < 3; k++) rgb[k] = v[k];
    *a = v[3];
    return v[3] >= 1.0f / 255.0f;
}

// The filter multipliers when the EndFrame filter is on and not neutral; false = nothing to do
static bool HudFilterNow(float f[3]) {
    if (!s_hs.filterOk) return false;
    DWORD gate = 0;
    if (!HudRd32(kFilterGate, &gate) || !(gate & 2)) return false;
    bool neutral = true;
    for (int k = 0; k < 3; k++) {
        f[k] = 1.0f;
        HudRdF(kFilterF + 4 * k, &f[k]);
        if (!(f[k] >= 0.0f)) f[k] = 0.0f;
        if (f[k] > 2.0f) f[k] = 2.0f;
        if (fabsf(f[k] - 1.0f) >= 1.0f / 256.0f) neutral = false;
    }
    return !neutral;
}

// Fade C <- (1 - a) C + a rgb (alpha untouched). premulA: the target holds premultiplied colour, so the fade colour is
// scaled by the destination's alpha (DESTALPHA as the source factor).
static void HudFadeQuad(IDirect3DDevice9* dev, float w, float h, const float rgb[3], float a, bool premulA) {
    const DWORD rgbMask = D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE;
    if (premulA) { // src = (rgb a, a): (rgb a) x DESTALPHA + C x (1 - a)
        const DWORD cp = D3DCOLOR_ARGB(HudByte(a), HudByte(rgb[0] * a), HudByte(rgb[1] * a), HudByte(rgb[2] * a));
        HudColourQuad(dev, w, h, cp, D3DBLEND_DESTALPHA, D3DBLEND_INVSRCALPHA, rgbMask);
    } else {
        const DWORD c = D3DCOLOR_ARGB(HudByte(a), HudByte(rgb[0]), HudByte(rgb[1]), HudByte(rgb[2]));
        HudColourQuad(dev, w, h, c, D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, rgbMask);
    }
}

// Filter C <- f C: the quad colour f / 2 with (DESTCOLOR, SRCCOLOR) gives 2 x (f / 2) x C
static void HudFilterQuad(IDirect3DDevice9* dev, float w, float h, const float f[3]) {
    const DWORD c = D3DCOLOR_ARGB(255, HudByte(f[0] * 0.5f), HudByte(f[1] * 0.5f), HudByte(f[2] * 0.5f));
    HudColourQuad(dev, w, h, c, D3DBLEND_DESTCOLOR, D3DBLEND_SRCCOLOR, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN |
                  D3DCOLORWRITEENABLE_BLUE);
}

// ============================================================================================
// U3 forcing
// ============================================================================================
static DWORD HudCache(DWORD st) {
    DWORD v = 0;
    HudRd32(kRsCache + st * 4, &v);
    return v;
}

static void HudForce(IDirect3DDevice9* dev) {
    if (!s_oSetRS || !g_vr.cfg.hudAlphaFix) return;
    DWORD sa = D3DBLEND_ZERO, da = D3DBLEND_ONE; // keep the coverage
    if (s_dest == D3DBLEND_INVSRCALPHA) { sa = D3DBLEND_ONE; da = D3DBLEND_INVSRCALPHA; } // accumulate
    else if (s_dest == D3DBLEND_ZERO) { sa = D3DBLEND_ONE; da = D3DBLEND_ZERO; }         // opaque
    s_oSetRS(dev, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    s_oSetRS(dev, D3DRS_SRCBLENDALPHA, sa);
    s_oSetRS(dev, D3DRS_DESTBLENDALPHA, da);
    s_oSetRS(dev, D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
    s_hs.alphaForced++;
}

// The separate-alpha states back to the engine's cached values (the engine never sets them per frame)
static void HudAlphaRestore(IDirect3DDevice9* dev) {
    if (!s_oSetRS) return;
    for (DWORD st = D3DRS_SEPARATEALPHABLENDENABLE; st <= D3DRS_BLENDOPALPHA; st++)
        s_oSetRS(dev, (D3DRENDERSTATETYPE)st, HudCache(st));
}

static HRESULT STDMETHODCALLTYPE VrHud_SetRS(IDirect3DDevice9* dev, D3DRENDERSTATETYPE st, DWORD v) {
    const HRESULT hr = s_oSetRS(dev, st, v);
    if (s_2d && dev == s_dev) {
        if (st == D3DRS_DESTBLEND) s_dest = v;
        if (st == D3DRS_DESTBLEND || st == D3DRS_SRCBLEND || st == D3DRS_BLENDOP || st == D3DRS_ALPHABLENDENABLE ||
            (st >= D3DRS_SEPARATEALPHABLENDENABLE && st <= D3DRS_BLENDOPALPHA))
            HudForce(dev);
    }
    return hr;
}

// ============================================================================================
// Eye markers: records (U4 / U5), capture (U6), the eye layers (U2)
// ============================================================================================
static bool HudXdSize(double* W, double* H) {
    DWORD xd = 0;
    if (!HudRd32(kXdPtr, &xd) || !xd) return false;
    __try {
        *W = *(const volatile WORD*)(xd + 0xA);
        *H = *(const volatile WORD*)(xd + 0xC);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return *W > 0 && *H > 0;
}

static int HudMkFind(DWORD w) {
    if (!w) return -1;
    for (int i = 0; i < MK_RECS; i++)
        if (s_mkRec[i].w == w) return i;
    return -1;
}

static bool HudMkFresh(int i, DWORD now) { return i >= 0 && s_mkRec[i].w && now - s_mkRec[i].stamp <= 2; }

// The diagnostics table (VrHudMkDiag): the entry of (w, kind), else the stalest one
static void HudMkDiag(DWORD w, BYTE kind, BYTE why, DWORD fn, const float* out) {
    VrHudMkDiag* d = NULL;
    for (int i = 0; i < VR_MKDIAG_N && !d; i++)
        if (s_hs.mkDiag[i].w == w && s_hs.mkDiag[i].kind == kind) d = &s_hs.mkDiag[i];
    if (!d) {
        d = &s_hs.mkDiag[0];
        for (int i = 1; i < VR_MKDIAG_N; i++)
            if (s_hs.mkDiag[i].stamp < d->stamp) d = &s_hs.mkDiag[i];
        memset(d, 0, sizeof(*d));
        d->w = w;
        d->kind = kind;
    }
    HudRd32(w, &d->vt);
    d->fn = fn;
    d->why = why;
    d->n++;
    d->stamp = HudStampNow();
    if (out) { d->out[0] = out[0]; d->out[1] = out[1]; }
}

// The function of a widget's position functor (+0x10), 0 without one
static DWORD HudPosFn(DWORD w) {
    DWORD f = 0, fn = 0;
    if (!HudRd32(w + 0x10, &f) || !f) return 0;
    HudRd32(f + 8, &fn);
    return fn;
}

// From the hooks: widgets with a position functor or a marker record only (the rest would crowd the table out)
static void HudMkDiagSEH(DWORD w, BYTE kind, BYTE why, const float* out) {
    __try {
        const DWORD fn = HudPosFn(w);
        if (fn || HudMkFind(w) >= 0) HudMkDiag(w, kind, why, fn, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// After a position functor ran with U4 noting the widget: keep, refresh or drop the widget's marker record
static void HudMkNote(void* functor, const float* out, void* widget) {
    const DWORD w = (DWORD)widget, now = HudStampNow();
    int i = HudMkFind(w);
    bool inf = false;
    DWORD vt = 0, fn = 0;
    HudRd32((DWORD)functor, &vt);
    HudRd32((DWORD)functor + 8, &fn);
    if (!s_pbProj) {
        if (vt != kReticleFunctorVt || fn != kReticleFn) { // a screen-placed widget
            if (i >= 0) s_mkRec[i].w = 0;
            HudMkDiag(w, 1, 2, fn, out);
            return;
        }
        inf = true; // the target reticle without a target: its point on the screen is a direction
    }
    if (i < 0)
        for (int k = 0; k < MK_RECS && i < 0; k++)
            if (!HudMkFresh(k, now)) i = k;
    if (i < 0) { s_hs.mkOverflow++; HudMkDiag(w, 1, 5, fn, out); return; }
    HudMkRec& r = s_mkRec[i];
    // the anchor = the position the functor gave (the widget's cached position): a screen fraction with flags bit 1,
    // else pixels (the game's own clamping, e.g. an off-screen arrow, is kept)
    double W = 0, H = 0;
    DWORD flags = 0;
    if (!HudXdSize(&W, &H) || !HudRd32(w + 4, &flags)) { r.w = 0; HudMkDiag(w, 1, 6, fn, out); return; }
    const bool rel = (flags & 2) != 0;
    r.a[0] = rel ? (double)out[0] * W : (double)out[0];
    r.a[1] = rel ? (double)out[1] * H : (double)out[1];
    if (inf) {
        s_hs.mkInfRecords++;
    } else {
        memcpy(r.P, s_pbP, sizeof(r.P));
        s_hs.mkRecords++;
    }
    r.w = w;
    r.stamp = now;
    r.inf = inf;
    r.world = false;
    r.ppt[0] = r.ppt[1] = 0.0;
    HudMkDiag(w, 1, inf ? 1 : 0, fn, out);
}

static int HudMkNoteSEH(void* functor, const float* out, void* widget) {
    __try {
        HudMkNote(functor, out, widget);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void __fastcall HudPosBind(void* functor, float* out, void* widget) {
    const FunctorInv_t inv = (FunctorInv_t)(*(void***)functor)[1]; // as the stock bytes: [[ecx] + 4]
    if (!s_mkRecOn || s_pbWidget || s_hs.faulted) {
        inv(functor, NULL, out);
        if (s_mkRecOn && !s_hs.faulted) HudMkDiagSEH((DWORD)widget, 1, 4, out);
        return;
    }
    s_pbWidget = widget;
    s_pbProj = false;
    inv(functor, NULL, out);
    s_pbWidget = NULL;
    if (!HudMkNoteSEH(functor, out, widget)) HudFault("eye marker record");
}

// Inside a rect functor: the same projection of the point moved by 1% of its depth along the camera's right and up
// gives that projection's pixels per view tangent there (the box size the game computed is in its pixels)
static void HudProjScale(void* h, void* edx, float x, float y, float z, float w, const float* px) {
    double r[3], u[3], f[3], E[3];
    if (!VrRenderMonoAxes(r, u, f, E)) return;
    const double D = (x - E[0]) * f[0] + (y - E[1]) * f[1] + (z - E[2]) * f[2];
    if (!(D > 1e-3) || !(D < 1e7)) return;
    const double t = 0.01;
    double ppt[2];
    for (int a = 0; a < 2; a++) {
        const double* d = a == 0 ? r : u;
        float o[4] = {0, 0, 0, 0};
        const float qx = (float)(x + D * t * d[0]), qy = (float)(y + D * t * d[1]), qz = (float)(z + D * t * d[2]);
        if (!((Proj_t)kProjFn)(h, edx, qx, qy, qz, w, o)) return;
        const double dx = (double)o[0] - px[0], dy = (double)o[1] - px[1];
        ppt[a] = sqrt(dx * dx + dy * dy) / t;
        if (!(ppt[a] > 1.0) || !(ppt[a] < 1e6)) return;
    }
    s_pbPpt[0] = ppt[0];
    s_pbPpt[1] = ppt[1];
    s_pbPptOk = true;
}

// After a container's rect functor ran (out = x, y, w, h): the projection inside gives the anchor pixel and the world
// point; the scan reticle box without one is a direction through its centre; anything else stays on the panel
static void HudMkNoteRect(void* functor, const float* out, void* widget) {
    const DWORD w = (DWORD)widget, now = HudStampNow();
    int i = HudMkFind(w);
    DWORD vt = 0, fn = 0;
    HudRd32((DWORD)functor, &vt);
    HudRd32((DWORD)functor + 8, &fn);
    const bool inf = !s_pbProj;
    if (inf && (vt != kRectFunctorVt || fn != kRectFn)) {
        if (i >= 0) s_mkRec[i].w = 0;
        HudMkDiag(w, 1, 2, fn, out);
        return;
    }
    if (i < 0)
        for (int k = 0; k < MK_RECS && i < 0; k++)
            if (!HudMkFresh(k, now)) i = k;
    if (i < 0) { s_hs.mkOverflow++; HudMkDiag(w, 1, 5, fn, out); return; }
    HudMkRec& r = s_mkRec[i];
    double W = 0, H = 0;
    DWORD flags = 0;
    if (!HudXdSize(&W, &H) || !HudRd32(w + 4, &flags)) { r.w = 0; HudMkDiag(w, 1, 6, fn, out); return; }
    if (inf) {
        const bool rel = (flags & 2) != 0;
        const double cx = (double)out[0] + 0.5 * (double)out[2], cy = (double)out[1] + 0.5 * (double)out[3];
        r.a[0] = rel ? cx * W : cx;
        r.a[1] = rel ? cy * H : cy;
        s_hs.mkInfRecords++;
    } else {
        r.a[0] = s_pbPx[0];
        r.a[1] = s_pbPx[1];
        memcpy(r.P, s_pbP, sizeof(r.P));
        s_hs.mkRecords++;
    }
    r.w = w;
    r.stamp = now;
    r.inf = inf;
    r.world = true; // the box is sized from the object's projected bounds (0x49DEE0 corners -> scan mgr +0x58 / +0x5C)
    if (!inf && s_pbPptOk) {
        s_rectPpt[0] = s_pbPpt[0];
        s_rectPpt[1] = s_pbPpt[1];
        s_hs.mkRectPpt[0] = (float)s_pbPpt[0];
        s_hs.mkRectPpt[1] = (float)s_pbPpt[1];
    }
    r.ppt[0] = s_rectPpt[0];
    r.ppt[1] = s_rectPpt[1];
    HudMkDiag(w, 1, inf ? 1 : 0, fn, out);
}

static int HudMkNoteRectSEH(void* functor, const float* out, void* widget) {
    __try {
        HudMkNoteRect(functor, out, widget);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void __fastcall HudRectBind(void* functor, float* out, void* widget) {
    const FunctorInv_t inv = (FunctorInv_t)(*(void***)functor)[1];
    if (!s_mkRecOn || s_pbWidget || s_hs.faulted) {
        inv(functor, NULL, out);
        if (s_mkRecOn && !s_hs.faulted) HudMkDiagSEH((DWORD)widget, 1, 4, out);
        return;
    }
    s_pbWidget = widget;
    s_pbProj = false;
    s_pbPptOk = false;
    s_pbRect = true;
    inv(functor, NULL, out);
    s_pbRect = false;
    s_pbWidget = NULL;
    if (!HudMkNoteRectSEH(functor, out, widget)) HudFault("eye marker rect record");
}

static bool __fastcall VrHud_Proj(void* h, void* edx, float x, float y, float z, float w, float* out) {
    const bool ok = ((Proj_t)kProjFn)(h, edx, x, y, z, w, out);
    if (ok && s_pbWidget && out) {
        s_pbProj = true;
        s_pbP[0] = x;
        s_pbP[1] = y;
        s_pbP[2] = z;
        s_pbPx[0] = out[0];
        s_pbPx[1] = out[1];
        if (s_pbRect) HudProjScale(h, edx, x, y, z, w, out);
    }
    return ok;
}

// 2D records (executor 0x660908): type sizes; pixel words: 2 viewport +4 / +6, 4 rect and 5 sprite +8 / +0xA (size
// +0xC / +0xE), 6 quad four corners at +8 / +0x18 / +0x28 / +0x38 (x, then y at +2)
static DWORD HudRecSize(DWORD type) {
    static const DWORD k[7] = {0, 0x10, 0xC, 8, 0x20, 0x28, 0x44};
    return type < 7 ? k[type] : 0;
}

static void HudRecCollapse(BYTE* rec, DWORD type) {
    if (type == 4 || type == 5) {
        *(WORD*)(rec + 0xC) = 0;
        *(WORD*)(rec + 0xE) = 0;
    } else if (type == 6) {
        const DWORD xy = *(const DWORD*)(rec + 8);
        *(DWORD*)(rec + 0x18) = xy;
        *(DWORD*)(rec + 0x28) = xy;
        *(DWORD*)(rec + 0x38) = xy;
    }
}

// One marker into one eye: a point p of the mono layout goes to e + k (p - a) (a = the marker's anchor, e = the anchor's
// pixel in the eye, k = the scale per axis); sizes scale by k
// anchor a -> eye pixel e; a drawn piece's centre moves by k from the anchor, its size scales by s (s = k except for
// world-sized markers: the scan box corners follow the object, the bracket pieces keep their panel size)
struct HudMkXf { double ax, ay, ex, ey, kx, ky, sx, sy; };

static int HudRound(double x);

static void HudSet16(BYTE* p, double v) {
    const int i = HudRound(v);
    *(short*)p = (short)(i < -32768 ? -32768 : i > 32767 ? 32767 : i);
}

static void HudSetU16(BYTE* p, double v) {
    if (!(v > 0.0)) { *(WORD*)p = 0; return; }
    const int i = HudRound(v);
    *(WORD*)p = (WORD)(i < 1 ? 1 : i > 65535 ? 65535 : i); // a drawn size stays drawn
}

static void HudXy(BYTE* p, const HudMkXf& t) {
    const double x = *(const short*)p, y = *(const short*)(p + 2);
    HudSet16(p, t.ex + t.kx * (x - t.ax));
    HudSet16(p + 2, t.ey + t.ky * (y - t.ay));
}

static void HudWh(BYTE* p, const HudMkXf& t) {
    HudSetU16(p, t.kx * *(const WORD*)p);
    HudSetU16(p + 2, t.ky * *(const WORD*)(p + 2));
}

// A rect / sprite: x, y at p, w, h at p + 4
static void HudRectXf(BYTE* p, const HudMkXf& t) {
    const double x = *(const short*)p, y = *(const short*)(p + 2);
    const double w = *(const WORD*)(p + 4), h = *(const WORD*)(p + 6);
    const double cx = t.ex + t.kx * (x + 0.5 * w - t.ax), cy = t.ey + t.ky * (y + 0.5 * h - t.ay);
    const double w2 = t.sx * w, h2 = t.sy * h;
    HudSet16(p, cx - 0.5 * w2);
    HudSet16(p + 2, cy - 0.5 * h2);
    HudSetU16(p + 4, w2);
    HudSetU16(p + 6, h2);
}

static void HudRecXform(BYTE* rec, DWORD type, const HudMkXf& t) {
    if (type == 2) {
        HudXy(rec + 4, t);
        HudWh(rec + 8, t);
    } else if (type == 4 || type == 5) {
        HudRectXf(rec + 8, t);
    } else if (type == 6) { // the quad's centre by k, its corners around it by s
        double c[2] = {0.0, 0.0};
        for (int k = 0; k < 4; k++) {
            c[0] += 0.25 * *(const short*)(rec + 8 + 0x10 * k);
            c[1] += 0.25 * *(const short*)(rec + 8 + 0x10 * k + 2);
        }
        const double cx = t.ex + t.kx * (c[0] - t.ax), cy = t.ey + t.ky * (c[1] - t.ay);
        for (int k = 0; k < 4; k++) {
            BYTE* q = rec + 8 + 0x10 * k;
            const double x = *(const short*)q, y = *(const short*)(q + 2);
            HudSet16(q, cx + t.sx * (x - c[0]));
            HudSet16(q + 2, cy + t.sy * (y - c[1]));
        }
    }
}

// A window's 2D chunk table: slot pointers and used bytes
struct HudMkMark { DWORD n; DWORD ptr[MK_CHUNKS]; DWORD used[MK_CHUNKS]; };
// 1 = read, 0 = more than MK_CHUNKS chunks, -1 = exception
static int HudMkMarkRead(DWORD wnd, HudMkMark* mk) {
    __try {
        mk->n = 0;
        const DWORD n = *(const DWORD*)(wnd + 0xAC), arr = *(const DWORD*)(wnd + 0xB0);
        if (n > MK_CHUNKS) return 0;
        for (DWORD i = 0; i < n; i++) {
            const DWORD c = *(const DWORD*)(arr + 4 * i);
            mk->ptr[i] = c;
            mk->used[i] = c ? *(const DWORD*)c : 0;
        }
        mk->n = n;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The marker's records: the bytes its dispatch appended (chunks with the same pointer whose used count grew, then new
// chunks: the allocator's order of emission), copied after the texture and blend records in force before them; the
// originals collapse. 1 = done (or nothing appended / no room: the marker stays on the panel), 0 = odd list, -1 = exception
static int HudMkCapture(DWORD wnd, int ri, const HudMkMark* mk) {
    __try {
        const DWORD n = *(const DWORD*)(wnd + 0xAC), arr = *(const DWORD*)(wnd + 0xB0);
        if (n > MK_CHUNKS) return 0;
        DWORD rc[2 * MK_CHUNKS], rf[2 * MK_CHUNKS], rt[2 * MK_CHUNKS];
        UINT nr = 0;
        for (int pass = 0; pass < 2; pass++)
            for (DWORD i = 0; i < n; i++) {
                const DWORD c = *(const DWORD*)(arr + 4 * i);
                if (!c) continue;
                const bool same = i < mk->n && mk->ptr[i] == c;
                if (same != (pass == 0)) continue;
                const DWORD used = *(const DWORD*)c, from = same ? mk->used[i] : 0;
                if (used > kChunkBytes || from > used) return 0;
                if (used == from) continue;
                rc[nr] = c;
                rf[nr] = from;
                rt[nr] = used;
                nr++;
            }
        if (!nr) return 1;
        UINT total = 0;
        for (UINT k = 0; k < nr; k++) {
            DWORD pos = rf[k];
            while (pos < rt[k]) {
                const DWORD sz = HudRecSize(*(const DWORD*)(rc[k] + kChunkData + pos));
                if (!sz || pos + sz > rt[k]) return 0;
                pos += sz;
            }
            total += rt[k] - rf[k];
        }
        // the texture and blend records in force before the marker (the list before its dispatch, in table order)
        const BYTE* ctx[2] = {NULL, NULL}; // type 1, type 3
        for (DWORD i = 0; i < mk->n; i++) {
            const DWORD c = mk->ptr[i];
            if (!c) continue;
            DWORD pos = 0;
            while (pos < mk->used[i]) {
                const BYTE* rec = (const BYTE*)(c + kChunkData + pos);
                const DWORD type = *(const DWORD*)rec, sz = HudRecSize(type);
                if (!sz) break;
                if (type == 1) ctx[0] = rec;
                if (type == 3) ctx[1] = rec;
                pos += sz;
            }
        }
        const UINT need = total + (ctx[0] ? 0x10 : 0) + (ctx[1] ? 8 : 0);
        if (s_mkSpanN >= MK_SPANS || s_mkBufN + need > kChunkBytes) {
            s_hs.mkOverflow++;
            return 1;
        }
        HudMkSpan& sp = s_mkSpan[s_mkSpanN++];
        sp.wnd = wnd;
        sp.rec = ri;
        sp.off = s_mkBufN;
        sp.len = need;
        BYTE* d = s_mkBuf + s_mkBufN;
        if (ctx[0]) { memcpy(d, ctx[0], 0x10); d += 0x10; }
        if (ctx[1]) { memcpy(d, ctx[1], 8); d += 8; }
        for (UINT k = 0; k < nr; k++) {
            memcpy(d, (const void*)(rc[k] + kChunkData + rf[k]), rt[k] - rf[k]);
            d += rt[k] - rf[k];
        }
        s_mkBufN += need;
        for (UINT k = 0; k < nr; k++)
            for (DWORD pos = rf[k]; pos < rt[k];) {
                BYTE* rec = (BYTE*)(rc[k] + kChunkData + pos);
                const DWORD type = *(const DWORD*)rec;
                HudRecCollapse(rec, type);
                pos += HudRecSize(type);
            }
        s_hs.mkDeferred++;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void HudDispatch(DWORD stock, void* w, void* wnd) {
    const Disp_t orig = (Disp_t)stock;
    if (!s_mkLayer || !s_2d || s_mkCapDepth || !wnd || s_hs.faulted) {
        if (s_mkRecOn && !s_hs.faulted)
            HudMkDiagSEH((DWORD)w, 2, !s_mkLayer ? 1 : !s_2d ? 2 : s_mkCapDepth ? 3 : 5, NULL);
        orig(w, NULL, wnd);
        return;
    }
    const int ri = HudMkFind((DWORD)w);
    if (!HudMkFresh(ri, HudStampNow())) {
        HudMkDiagSEH((DWORD)w, 2, 4, NULL);
        orig(w, NULL, wnd);
        return;
    }
    HudMkMark before;
    const int r = HudMkMarkRead((DWORD)wnd, &before);
    if (r < 0) {
        HudFault("eye marker list");
        orig(w, NULL, wnd);
        return;
    }
    s_mkCapDepth++;
    orig(w, NULL, wnd);
    s_mkCapDepth--;
    if (r == 0) { s_hs.mkOverflow++; return; }
    const int c = HudMkCapture((DWORD)wnd, ri, &before);
    if (c < 0) HudFault("eye marker capture");
    else if (c == 0) s_hs.mkOverflow++;
    HudMkDiagSEH((DWORD)w, 2, c == 1 ? 0 : 5, NULL);
}

static void __fastcall VrHud_DispBase(void* w, void* edx, void* wnd) { HudDispatch(0x005C3A30, w, wnd); }
static void __fastcall VrHud_DispDelegate(void* w, void* edx, void* wnd) { HudDispatch(0x005C3080, w, wnd); }
static void __fastcall VrHud_DispSelect(void* w, void* edx, void* wnd) { HudDispatch(0x005C50D0, w, wnd); }

static void HudMkRelease() {
    for (int e = 0; e < 2; e++) {
        HUD_REL(s_mkSurf[e]);
        HUD_REL(s_mkTex[e]);
    }
}

// The two eye layers at the HUD target's size; false = none (retried after 5 s)
static bool HudMkTargets(IDirect3DDevice9* dev) {
    D3DSURFACE_DESC d;
    if (s_mkSurf[0] && s_mkSurf[1] && SUCCEEDED(s_mkSurf[0]->GetDesc(&d)) && d.Width == s_rtW && d.Height == s_rtH)
        return true;
    if (s_mkFailTick && GetTickCount() - s_mkFailTick < 5000) return false;
    HudMkRelease();
    HRESULT hr = S_OK;
    for (int e = 0; e < 2 && SUCCEEDED(hr); e++) {
        hr = dev->CreateTexture(s_rtW, s_rtH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &s_mkTex[e], NULL);
        if (SUCCEEDED(hr)) hr = s_mkTex[e]->GetSurfaceLevel(0, &s_mkSurf[e]);
    }
    if (FAILED(hr) || !s_mkSurf[0] || !s_mkSurf[1]) {
        HudMkRelease();
        s_mkFailTick = GetTickCount() | 1;
        VrLog("vr-hud: eye marker layers %ux%u not created (0x%08X): retry in 5 s", s_rtW, s_rtH, (unsigned)hr);
        return false;
    }
    s_mkFailTick = 0;
    VrLog("vr-hud: eye marker layers 2 x %ux%u", s_rtW, s_rtH);
    return true;
}

// The executor over the eye layer's list (this window's copies, moved into the eye): the window's chunk table points at
// s_mkChunk for the call and is put back after it, also when the call faults
static int HudMkExecSEH(IDirect3DDevice9* dev, DWORD wnd) {
    DWORD n = 0, arr = 0;
    bool swapped = false;
    __try {
        n = *(volatile DWORD*)(wnd + 0xAC);
        arr = *(volatile DWORD*)(wnd + 0xB0);
        s_mkArr[0] = (DWORD)s_mkChunk;
        *(volatile DWORD*)(wnd + 0xB0) = (DWORD)s_mkArr;
        *(volatile DWORD*)(wnd + 0xAC) = 1;
        swapped = true;
        s_2d = true; // U3: premultiplied coverage, as in the HUD pass
        s_dest = HudCache(D3DRS_DESTBLEND);
        HudForce(dev);
        ((Exec_t)kExec2D)((void*)wnd, NULL);
        s_2d = false;
        HudAlphaRestore(dev);
        *(volatile DWORD*)(wnd + 0xAC) = n;
        *(volatile DWORD*)(wnd + 0xB0) = arr;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s_2d = false;
        if (swapped) {
            *(volatile DWORD*)(wnd + 0xAC) = n;
            *(volatile DWORD*)(wnd + 0xB0) = arr;
        }
        return 0;
    }
}

static int HudRound(double x) {
    if (!(x == x)) return 0;
    if (x > 30000.0) x = 30000.0;
    if (x < -30000.0) x = -30000.0;
    return x >= 0.0 ? (int)(x + 0.5) : -(int)(0.5 - x);
}

// U2, after the unbind: the eye layers and their composite over the eye texture (then the eye event query again)
static void HudMkRun(IDirect3DDevice9* dev) {
    const UINT spans = s_mkSpanN;
    s_mkSpanN = 0;
    if (!spans) { s_hs.mkLastN = 0; s_mkBufN = 0; return; }
    const DWORD now = HudStampNow();
    UINT ew = 0, eh = 0;
    IDirect3DSurface9* eye = VrRenderEyeSurfFor(now, &ew, &eh);
    if (!eye || ew != s_rtW || eh != s_rtH || !HudMkTargets(dev)) {
        s_hs.mkEyeLost++;
        HUD_REL(eye);
        s_mkBufN = 0;
        return;
    }
    // the scale per eye and axis: HudMarkerScale x (the eye's pixels per view tangent / the panel's); the panel shows
    // the W x H picture HudWidth wide at HudDistance (square pixels). World-sized markers: eye pixels per tangent / the HUD
    // projection's (measured at the record)
    double ppt[2][2];
    const double panelPpt = (double)s_rtW * (double)g_vr.cfg.hudDist / (double)g_vr.cfg.hudWidth;
    if (VrRenderEyePxPerTan(now, ppt) != 1 || !(panelPpt > 0.0)) {
        s_hs.mkNoGeom += spans;
        HUD_REL(eye);
        s_mkBufN = 0;
        return;
    }
    const double user = g_vr.cfg.hudMarkerScale;

    // each marker into each eye: its anchor's pixel there, the layout around it scaled
    HudMkXf xf[MK_SPANS][2];
    bool ok[MK_SPANS];
    UINT nOk = 0;
    for (UINT s = 0; s < spans; s++) {
        const HudMkRec& r = s_mkRec[s_mkSpan[s].rec];
        double pe[2][2];
        // the scan box with a target: its world point itself (its anchor is that point's pixel)
        ok[s] = r.w && VrRenderHudEyePx(now, r.inf ? NULL : r.P, r.world && !r.inf ? NULL : r.a, pe) == 1;
        if (!ok[s]) { s_hs.mkNoGeom++; continue; }
        for (int e = 0; e < 2; e++) {
            HudMkXf& t = xf[s][e];
            t.ax = r.a[0];
            t.ay = r.a[1];
            t.ex = pe[e][0];
            t.ey = pe[e][1];
            if (r.world && r.ppt[0] > 0.0 && r.ppt[1] > 0.0) { // the scene's angular size
                t.kx = ppt[e][0] / r.ppt[0];
                t.ky = ppt[e][1] / r.ppt[1];
                t.sx = user * ppt[e][0] / panelPpt;
                t.sy = user * ppt[e][1] / panelPpt;
            } else {
                t.kx = t.sx = user * ppt[e][0] / panelPpt;
                t.ky = t.sy = user * ppt[e][1] / panelPpt;
            }
        }
        nOk++;
    }
    s_hs.mkLastN = nOk;
    if (!nOk) {
        HUD_REL(eye);
        s_mkBufN = 0;
        return;
    }
    DWORD wnds[MK_WNDS];
    UINT nw = 0;
    for (UINT s = 0; s < spans; s++) {
        if (!ok[s]) continue;
        bool seen = false;
        for (UINT k = 0; k < nw; k++) seen = seen || wnds[k] == s_mkSpan[s].wnd;
        if (!seen && nw < MK_WNDS) wnds[nw++] = s_mkSpan[s].wnd;
    }
    IDirect3DSurface9 *rt = NULL, *ds = NULL;
    D3DVIEWPORT9 vp;
    const bool vpOk = SUCCEEDED(dev->GetViewport(&vp));
    dev->GetRenderTarget(0, &rt);
    bool fault = false;
    for (int e = 0; e < 2 && !fault; e++) {
        dev->SetRenderTarget(0, s_mkSurf[e]);
        dev->ColorFill(s_mkSurf[e], NULL, D3DCOLOR_ARGB(0, 0, 0, 0));
        for (UINT k = 0; k < nw && !fault; k++) {
            DWORD used = 0;
            for (UINT s = 0; s < spans; s++) {
                const HudMkSpan& sp = s_mkSpan[s];
                if (!ok[s] || sp.wnd != wnds[k]) continue;
                BYTE* d = s_mkChunk + kChunkData + used;
                memcpy(d, s_mkBuf + sp.off, sp.len);
                for (DWORD pos = 0; pos < sp.len;) {
                    const DWORD type = *(const DWORD*)(d + pos);
                    HudRecXform(d + pos, type, xf[s][e]);
                    pos += HudRecSize(type);
                }
                used += sp.len;
            }
            if (!used) continue;
            *(DWORD*)s_mkChunk = used;
            if (!HudMkExecSEH(dev, wnds[k])) fault = true;
        }
    }
    if (rt) dev->SetRenderTarget(0, rt);
    if (vpOk) dev->SetViewport(&vp);
    if (fault) {
        HUD_REL(rt);
        HUD_REL(eye);
        s_mkBufN = 0;
        HudFault("eye marker executor");
        return;
    }
    // the layers over the eye texture (premultiplied), each into its half
    if (SUCCEEDED(s_sb->Capture())) {
        dev->GetDepthStencilSurface(&ds);
        dev->SetDepthStencilSurface(NULL); // the eye texture (2W x H) is wider than the auto depth surface
        dev->SetRenderTarget(0, eye);
        HudBaseState(dev);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        const float W = (float)s_rtW, H = (float)s_rtH;
        for (int e = 0; e < 2; e++) {
            const float x0 = e * W - 0.5f, x1 = x0 + W;
            const HudTexV q[4] = {{x0, -0.5f, 0, 1, 0, 0}, {x1, -0.5f, 0, 1, 1, 0}, {x0, H - 0.5f, 0, 1, 0, 1},
                                  {x1, H - 0.5f, 0, 1, 1, 1}};
            dev->SetTexture(0, s_mkTex[e]);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(HudTexV));
        }
        if (rt) dev->SetRenderTarget(0, rt);
        dev->SetDepthStencilSurface(ds);
        s_sb->Apply();
        if (vpOk) dev->SetViewport(&vp);
        s_hs.mkComposites++;
        s_hs.mkDrawn += nOk;
        VrRenderEyeReissue(now);
    }
    HUD_REL(ds);
    HUD_REL(rt);
    HUD_REL(eye);
    s_mkBufN = 0;
}

static int HudMkRunSEH(IDirect3DDevice9* dev) {
    __try {
        HudMkRun(dev);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ============================================================================================
// U1 / U2
// ============================================================================================
static IDirect3DSurface9* HudBackBuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9* bb = NULL;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return NULL;
    return bb;
}

static bool HudRtIsBb(IDirect3DDevice9* dev) {
    IDirect3DSurface9 *rt = NULL, *bb = HudBackBuffer(dev);
    bool same = false;
    if (bb && SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) same = rt == bb;
    HUD_REL(rt);
    HUD_REL(bb);
    return same;
}

// Bind (first = the frame's first bind: clear + fade hide)
static void HudBind(IDirect3DDevice9* dev, bool first) {
    if (first) {
        dev->ColorFill(s_rtSurf, NULL, D3DCOLOR_ARGB(0, 0, 0, 0));
        // eye markers in this pass: only over this render's eye pair (at the HUD target's size)
        s_mkLayer = false;
        s_mkSpanN = 0;
        s_mkBufN = 0;
        if (s_mkRecOn) {
            UINT w = 0, h = 0;
            IDirect3DSurface9* eye = VrRenderEyeSurfFor(HudStampNow(), &w, &h);
            s_mkLayer = eye && w == s_rtW && h == s_rtH;
            HUD_REL(eye);
            HudCopy(s_hs.mkWhy, sizeof(s_hs.mkWhy), s_mkLayer ? "" : "no eye pair of this render at the HUD size");
        }
        s_fadeANow = 0;
        if (HudFadeNow(s_fadeRgbNow, &s_fadeANow) && !s_fadeOurs) {
            s_fadeSaved = s_fadeANow;
            if (HudWrF(kFadeA, 0.0f)) s_fadeOurs = true;
        }
    }
    dev->SetRenderTarget(0, s_rtSurf);
    s_dest = HudCache(D3DRS_DESTBLEND);
    s_2d = true;
    HudForce(dev);
}

static void HudFadeBack() {
    if (!s_fadeOurs) return;
    float now = -1.0f;
    if (HudRdF(kFadeA, &now) && now == 0.0f) HudWrF(kFadeA, s_fadeSaved); // the update did not write it meanwhile
    s_fadeOurs = false;
}

static void HudUnbind(IDirect3DDevice9* dev, bool restoreFade) {
    s_2d = false;
    HudAlphaRestore(dev);
    IDirect3DSurface9* bb = HudBackBuffer(dev);
    if (bb) {
        dev->SetRenderTarget(0, bb);
        bb->Release();
    }
    if (restoreFade) HudFadeBack();
}

static bool HudIsBackClass(DWORD vt) {
    for (size_t i = 0; i < sizeof(kVtBack) / sizeof(kVtBack[0]); i++)
        if (vt == kVtBack[i]) return true;
    return false;
}

static void HudNoteUnclassified(DWORD vt) {
    s_hs.unclassified++;
    s_hs.lastUnclassifiedVt = vt;
    for (UINT i = 0; i < s_vtLoggedN; i++)
        if (s_vtLogged[i] == vt) return;
    if (s_vtLoggedN < 16) s_vtLogged[s_vtLoggedN++] = vt;
    VrLog("vr-hud: window vt 0x%08X not classified: drawn on whatever target is bound", (unsigned)vt);
}

// 1 = bind, 2 = back-buffer class while bound, 0 = pass through; -1 = exception
static int HudClassify(void* node, DWORD* vtOut) {
    __try {
        if (!node) return 0;
        const DWORD wnd = (DWORD)node - 4;
        const DWORD vt = *(const DWORD*)wnd;
        *vtOut = vt;
        if (*(const WORD*)(wnd + 0x70) & 0x8000) return 0; // hidden: stock answers 1 without a draw
        if (vt == kVtHud) return 1;
        if (HudIsBackClass(vt)) return 2;
        return 3;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static bool HudXdSkip() {
    DWORD xd = 0, v = 0;
    if (!HudRd32(kXdPtr, &xd) || !xd) return true;
    if (!HudRd32(xd + kXdSkip, &v)) return true;
    return (v & 0xFF) != 0;
}

static bool __cdecl VrHud_WalkCb(void* node, int param) {
    const WalkCb_t stock = (WalkCb_t)kU1Stock;
    IDirect3DDevice9* dev = s_dev;
    if (s_hs.state != VRHS_ARMED || s_hs.faulted || !dev || dev != VrD3d9ExDevice() || !s_rtSurf || !s_sb)
        return stock(node, param);
    DWORD vt = 0;
    const int k = HudClassify(node, &vt);
    if (k < 0) { HudFault("window classify"); return stock(node, param); }
    if (k == 1 && !s_2d) {
        if (!HudWriteOk()) { s_hs.writeClosed++; return stock(node, param); }
        if (HudXdSkip()) return stock(node, param);
        if (!s_boundOnce && !HudRtIsBb(dev)) { s_hs.rtNotBb++; return stock(node, param); }
        HudBind(dev, !s_boundOnce);
        s_boundOnce = true;
        s_hs.binds++;
        s_bindStampPrev = HudStampNow();
        return stock(node, param);
    }
    if (k == 2 && s_2d) {
        HudUnbind(dev, false);
        s_hs.backAfter2d++;
        const bool al = stock(node, param);
        HudBind(dev, false);
        return al;
    }
    if (k == 3 && s_2d) HudNoteUnclassified(vt);
    return stock(node, param);
}

// After the HUD pass: the composite over the back buffer, the desktop fade, the fade and filter on the target
static void HudFinish(IDirect3DDevice9* dev) {
    HudUnbind(dev, true); // RT0 = back buffer, alpha states back, [0x915B14] back
    if (s_mkLayer) {
        s_mkLayer = false;
        if (!HudMkRunSEH(dev)) {
            s_2d = false;
            HudFault("eye markers");
        }
    }
    if (FAILED(s_sb->Capture())) return;
    D3DVIEWPORT9 vp;
    const bool vpOk = SUCCEEDED(dev->GetViewport(&vp));
    const float W = (float)s_rtW, H = (float)s_rtH;
    HudBaseState(dev);
    // composite (premultiplied)
    dev->SetTexture(0, s_rtTex);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    const HudTexV q[4] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {W - 0.5f, -0.5f, 0, 1, 1, 0}, {-0.5f, H - 0.5f, 0, 1, 0, 1},
                          {W - 0.5f, H - 0.5f, 0, 1, 1, 1}};
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(HudTexV));
    // the desktop fade quad (the fade widget was hidden in the HUD pass)
    const float a = s_fadeANow;
    if (a >= 1.0f / 255.0f) HudFadeQuad(dev, W, H, s_fadeRgbNow, a, false);
    // the target: fade and filter (premultiplied: the fade colour scaled by the target's alpha)
    float f[3];
    const bool filt = HudFilterNow(f);
    s_hs.filterOn = filt;
    if (filt) memcpy(s_hs.filter, f, sizeof(f));
    if (a >= 1.0f / 255.0f || filt) {
        dev->SetRenderTarget(0, s_rtSurf);
        if (a >= 1.0f / 255.0f) { HudFadeQuad(dev, W, H, s_fadeRgbNow, a, true); s_hs.fadeRtApplied++; }
        if (filt) { HudFilterQuad(dev, W, H, f); s_hs.filterRtApplied++; }
        IDirect3DSurface9* bb = HudBackBuffer(dev);
        if (bb) { dev->SetRenderTarget(0, bb); bb->Release(); }
    }
    s_hs.fadeA = a;
    memcpy(s_hs.fadeRgb, s_fadeRgbNow, sizeof(s_hs.fadeRgb));
    s_sb->Apply();
    if (vpOk) dev->SetViewport(&vp);
    s_freshStamp = HudStampNow();
    s_hs.frames++;
}

static int HudFinishSEH(IDirect3DDevice9* dev) {
    __try {
        HudFinish(dev);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static char __fastcall VrHud_EndFrame(void* xd, void* edx) {
    const EndFrame_t stock = (EndFrame_t)kU2Stock;
    IDirect3DDevice9* dev = s_dev;
    if (s_2d && dev) {
        if (HudXdSkip()) HudUnbind(dev, true);
        else if (!HudFinishSEH(dev)) {
            s_2d = false;
            HudFadeBack();
            HudFault("HUD composite");
        }
    }
    s_boundOnce = false;
    s_mkLayer = false;
    s_mkSpanN = 0;
    s_mkBufN = 0;
    return stock(xd, edx);
}

// At Present while the HUD sites are armed: the eye markers armed in a headset session with HudMarkersInEyes and their
// gate; a site found overwritten turns them off for this run (the gate stays refused)
static void HudMkFrame(bool session) {
    const char* why = !g_vr.cfg.hudMarkersInEyes ? "HudMarkersInEyes=0"
                    : !session                   ? "no headset session"
                    : !s_hs.mkGateOk             ? "gate refused"
                    : s_hs.state != VRHS_ARMED   ? "HUD panel not armed" : NULL;
    if (s_mkArmed && !why &&
        (s_hs.site[VRHU_U4] != VRPS_OURS || s_hs.site[VRHU_U5] != VRPS_OURS || s_hs.site[VRHU_U6] != VRPS_OURS)) {
        HudMkDisarm();
        s_hs.mkGateOk = false;
        HudCopy(s_hs.mkGateWhy, sizeof(s_hs.mkGateWhy), "an eye marker site was overwritten");
        VrLog("vr-hud: eye markers off: a site was overwritten");
        why = "gate refused";
    }
    if (why) {
        if (s_mkArmed) HudMkDisarm();
        s_mkRecOn = false;
        HudCopy(s_hs.mkWhy, sizeof(s_hs.mkWhy), why);
        return;
    }
    if (!s_mkArmed) {
        char t[96] = "";
        if (!HudMkArm(t, sizeof(t))) {
            s_hs.mkGateOk = false;
            HudCopy(s_hs.mkGateWhy, sizeof(s_hs.mkGateWhy), t);
            VrLog("vr-hud: eye markers off: %s", t);
            HudCopy(s_hs.mkWhy, sizeof(s_hs.mkWhy), "gate refused");
            return;
        }
        s_pubNow = true;
    }
    s_mkRecOn = true;
}

// ============================================================================================
// Public entry points
// ============================================================================================
void VrHudFrame(IDirect3DDevice9* dev) {
    if (!dev || !g_vr.cfg.enabled) return;
    if (s_2d) VrHudCloseOrphan(dev); // never expected here (the overlay's Present closes it first)
    s_boundOnce = false;
    const bool session = HudSessionReads();
    const bool flat = HudFlat();
    bool want = g_vr.cfg.panels && !s_hs.faulted && (session || flat);
    if (want) HudGate();
    if (want && !s_hs.gateOk) want = false;
    if (!g_vr.cfg.panels && s_hs.latched) { // Panels 0 -> 1 retries a latched block
        s_hs.latched = false;
        s_hs.state = VRHS_OFF;
        s_pubNow = true;
    }
    if (want && s_hs.latched) want = false;
    if (!want) {
        if (s_hs.state == VRHS_ARMED)
            HudDisarm(!g_vr.cfg.panels ? "Panels=0" : s_hs.faulted ? "exception" : "no headset session", true);
        if (s_rtTex && !s_wantPrev) HudRelease();
        s_wantPrev = false;
        HudPublish(false);
        return;
    }
    s_wantPrev = true;
    s_hs.flat = flat;
    if (!HudTargetEnsure(dev)) {
        if (s_hs.state == VRHS_ARMED) HudDisarm("no HUD target", true);
        HudPublish(false);
        return;
    }
    if (s_hs.state != VRHS_ARMED) {
        if (!HudArm(dev)) { HudPublish(true); return; }
    } else {
        HudSitesRead();
        if (s_hs.site[VRHU_U1] != VRPS_OURS || s_hs.site[VRHU_U2] != VRPS_OURS) HudBlock("a HUD site was overwritten");
    }
    HudMkFrame(session);
    HudPublish(false);
}

void VrHudCloseOrphan(IDirect3DDevice9* dev) {
    if (!s_2d || !dev || dev != s_dev) return;
    HudUnbind(dev, true);
    s_boundOnce = false;
    s_mkLayer = false;
    s_mkSpanN = 0;
    s_mkBufN = 0;
    s_hs.orphanBinds++;
    s_pubNow = true;
}

void VrHudEyePost(IDirect3DDevice9* dev, IDirect3DSurface9* eyeSurf, UINT w, UINT h) {
    if (!dev || !eyeSurf || s_hs.state != VRHS_ARMED || s_hs.faulted || !s_sb || dev != s_dev) return;
    if (!HudWriteOk()) return;
    // the HUD drew in the last render (a hidden HUD hides the stock fade too)
    const DWORD now = HudStampNow();
    if (!s_bindStampPrev || now - s_bindStampPrev > 2) return;
    float rgb[3] = {0, 0, 0}, a = 0, f[3];
    const bool fade = g_vr.cfg.fadeInEyes && HudFadeNow(rgb, &a);
    const bool filt = g_vr.cfg.brightInEyes && HudFilterNow(f);
    if (!fade && !filt) return;
    IDirect3DSurface9 *rt = NULL, *ds = NULL;
    D3DVIEWPORT9 vp;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    dev->GetDepthStencilSurface(&ds); // may be none
    const bool vpOk = SUCCEEDED(dev->GetViewport(&vp));
    if (SUCCEEDED(s_sb->Capture())) {
        dev->SetDepthStencilSurface(NULL); // the eye texture (2W x H) is wider than the auto depth surface
        dev->SetRenderTarget(0, eyeSurf);
        HudBaseState(dev);
        if (fade) { HudFadeQuad(dev, (float)w, (float)h, rgb, a, false); s_hs.fadeEyesApplied++; }
        if (filt) { HudFilterQuad(dev, (float)w, (float)h, f); s_hs.filterEyesApplied++; }
        dev->SetRenderTarget(0, rt);
        dev->SetDepthStencilSurface(ds);
        s_sb->Apply();
        if (vpOk) dev->SetViewport(&vp);
    }
    HUD_REL(ds);
    HUD_REL(rt);
}

void VrHudEndRender(DWORD stamp, bool renderRan) {
    if (!renderRan || !s_q || s_freshStamp != stamp || s_hs.state != VRHS_ARMED) { s_qStamp = 0; return; }
    if (SUCCEEDED(s_q->Issue(D3DISSUE_END))) {
        s_qStamp = stamp;
        s_q->GetData(NULL, 0, D3DGETDATA_FLUSH);
    } else {
        s_qStamp = 0;
    }
}

void VrHudPanelState(DWORD stamp, bool renderRan, DWORD timeoutMs, VrXrPanelIn* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (s_hs.state != VRHS_ARMED || s_hs.faulted || !s_rtTex || !s_hs.rtHandle) return;
    const VrConfig& c = g_vr.cfg;
    out->handle = s_hs.rtHandle;
    out->gen = s_hs.rtGen;
    out->w = s_rtW;
    out->h = s_rtH;
    out->lock = c.hudLock;
    out->dist = c.hudDist;
    out->width = c.hudWidth;
    out->down = c.hudDown;
    out->recentreSerial = s_recentre;
    if (!renderRan) { // nothing rendered: the last image stays where it was shown
        out->show = s_shownLast;
        return;
    }
    if (s_qStamp != stamp || s_freshStamp != stamp) return; // the HUD did not draw this frame (hidden): no quad
    if (timeoutMs > kWaitMsCap) timeoutMs = kWaitMsCap;
    LARGE_INTEGER f, t0, t;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    bool done = false;
    for (UINT polls = 1;; polls++) {
        const HRESULT hr = s_q->GetData(NULL, 0, D3DGETDATA_FLUSH);
        if (hr == S_OK) { done = true; break; }
        if (hr != S_FALSE) break;
        QueryPerformanceCounter(&t);
        if ((t.QuadPart - t0.QuadPart) * 1000 >= (LONGLONG)timeoutMs * f.QuadPart) break;
        YieldProcessor();
        if ((polls & 63) == 0) Sleep(0);
    }
    QueryPerformanceCounter(&t);
    const float ms = (float)((double)(t.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
    if (ms > s_hs.queryWaitMsMax) s_hs.queryWaitMsMax = ms;
    out->show = true;
    out->fresh = done;
    if (!done) s_hs.queryTimeouts++;
}

void VrHudNoteShown(bool shown) {
    if (shown != s_shownLast) s_pubNow = true;
    s_shownLast = shown;
    s_hs.shown = shown;
}

void VrHudRecenter() { s_recentre++; }

void VrHudPreReset() {
    if (s_2d && s_dev) HudUnbind(s_dev, true);
    s_boundOnce = false;
    HudRelease();
}

void VrHudOnDeviceGone(const char* why) {
    if (s_hs.state == VRHS_ARMED) HudDisarm(why ? why : "device gone", true);
    s_2d = false;
    HudFadeBack();
    HudRelease();
    s_dev = NULL;
}

void VrHudOnDetach() {
    if (s_fadeOurs) {
        HudWrF(kFadeA, s_fadeSaved);
        s_fadeOurs = false;
    }
    HudMkDisarm();
    DWORD cur = 0;
    HudSwap(kU1Site, (DWORD)&VrHud_WalkCb, kU1Stock, true, &cur);
    HudSwap(kU2Site, (DWORD)&VrHud_EndFrame, kU2Stock, false, &cur);
    s_2d = false; // U3 stays a forwarder (the device vtable belongs to the runtime)
}

bool VrHudCaptureSource(IDirect3DSurface9** surf, RECT* rc, char* why, size_t cap) {
    if (surf) *surf = NULL;
    if (!surf || !rc) { HudCopy(why, cap, "bad arguments"); return false; }
    if (!s_rtSurf) {
        HudCopy(why, cap, s_hs.state == VRHS_ARMED ? "no HUD target yet"
                          : g_vr.cfg.panels ? "HUD panel not armed (needs a headset session or PanelFlatTest=1)"
                                            : "Panels=0");
        return false;
    }
    s_rtSurf->AddRef();
    *surf = s_rtSurf;
    const RECT r = {0, 0, (LONG)s_rtW, (LONG)s_rtH};
    *rc = r;
    if (why && cap) why[0] = 0;
    return true;
}
