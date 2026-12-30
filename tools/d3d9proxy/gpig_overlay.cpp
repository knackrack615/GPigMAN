// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN overlay: Dear ImGui 1.93.0 (reviewed, vendored unmodified in imgui/; options in
// gpig_imconfig.h) drawn at IDirect3DDevice9::EndScene (slot 42) once per frame on the main thread,
// with a Present (slot 17) fallback when EndScene does not target the back buffer. Present also runs
// the FRAME drain for front-end actions. Review conditions applied here: io.IniFilename/LogFilename =
// nullptr, ConfigErrorRecoveryEnableAssert = false, embedded default font only, no DPI/alpha-
// compositing calls, Invalidate/CreateDeviceObjects around Reset, no rendering while the device is
// lost, no ImGui init/teardown in DllMain, one mutex shared by the WndProc feed and the frame, game strings
// never used as format strings. Hidden overlay: frames are skipped, except (v9.2) while the locked-target highlight
// is drawable (gpig_highlight.cpp), a toast is up or the panels are PINNED (gpig_hotkey.cpp); such a frame has
// io.MouseDrawCursor = false and ImGuiConfigFlags_NoMouseCursorChange (no SetCursor from the backend), the WndProc
// feeds/blocks nothing, and the pinned window is ImGuiWindowFlags_NoInputs (dimmed, not movable, never focused).
// v9.4 MCP link (gpig_rpc.cpp): Present runs the RPC drain after GPDrainFrame and the frame capture right before the real
// Present; a connected client keeps closed-menu frames on for the "MCP" badge; frame.capture overlay:false skips one
// ImGui frame (GPRpcHideOverlay).
// [VR] (gpig_vr.h): on the Direct3D 9Ex device ImGui draws in back-buffer pixels with the mouse mapped from the client area
// (VrOverlayMap, the size lock makes them differ) and a UI scale that keeps its size on screen (VrStyleFollowMap), and
// nothing is drawn once Present reported a hung / removed device.
#include "gpig_internal.h"
#include "gpig_rpc.h"
#include "gpig_vr.h" // [VR] S6 mouse / DisplaySize mapping on the Ex device, dead-device stop, Status tab line
#include "gpig_imgui.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

typedef HRESULT(STDMETHODCALLTYPE* Present_t)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(STDMETHODCALLTYPE* EndScene_t)(IDirect3DDevice9*);
static Present_t o_Present;
static EndScene_t o_EndScene;

static CRITICAL_SECTION g_imCs;
static bool g_imCsInit = false;
static bool g_imCtx = false, g_imWin32 = false, g_imDx9 = false;
static HWND g_imWnd = NULL;
static IDirect3DDevice9* g_imDev = NULL;
static volatile LONG g_devLost = 0, g_justOpened = 0;
static bool g_drawnThisFrame = false, g_inOwnScene = false;
static volatile bool g_inFrame = false;
static float g_scale = 1.0f;
static volatile LONG g_rescaleReq = 0; // v1.1: [Overlay] Scale changed live in the settings panel
static float g_rescaleTo = 0.0f;
static volatile LONG g_bbDirty = 1;    // v9.2: back-buffer size (highlight projection) re-read after CreateDevice/Reset
static float g_bbW = 0.0f, g_bbH = 0.0f;
static float s_styleMap = 1.0f; // [VR] S6: back buffer / client height the style is built with (1 = no mapping)

float GPOverlayScaleNow() { return g_scale; }
void GPOverlayRequestRescale(float scale) { g_rescaleTo = scale; InterlockedExchange(&g_rescaleReq, 1); }

static float AutoScale() {
    RECT rc = {0, 0, 0, 0};
    GetClientRect(g_gpWnd, &rc);
    float sc = (float)(rc.bottom - rc.top) / 1080.0f;
    if (sc < 1.0f) sc = 1.0f;
    if (sc > 4.0f) sc = 4.0f;
    return sc;
}

// Between frames only (FrameBody, before NewFrame): rebuild the style from scratch at the new scale. The scale is the size
// on screen; with the [VR] S6 mapping ImGui draws in back-buffer pixels, so it is multiplied by back buffer / client.
static void ApplyStyleScale(float requested) {
    const float sc = (requested > 0.0f ? requested : AutoScale()) * s_styleMap;
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);
    st.ScaleAllSizes(sc);
    st.FontScaleMain = sc;
    st.Colors[ImGuiCol_WindowBg].w = 0.92f;
    g_scale = sc;
    if (s_styleMap != 1.0f)
        GPLogNow("overlay: UI scale %.2f (%s, x %.3f back buffer / client)", sc, requested > 0.0f ? "fixed" : "auto", s_styleMap);
    else GPLogNow("overlay: UI scale %.2f (%s)", sc, requested > 0.0f ? "fixed" : "auto");
}

static void CsInit() {
    if (!g_imCsInit) { InitializeCriticalSection(&g_imCs); g_imCsInit = true; }
}

void GPig_ImAssert(const char* expr, const char* file, int line) {
    static int n = 0;
    if (n++ < 8) GPLogNow("ImGui assert failed: %s (%s:%d) - overlay latched off", expr ? expr : "?", file ? file : "?", line);
    InterlockedExchange(&g_gpFault, 1);
    // Always give the game its input back: an assert outside a frame (WndProc feed, Reset paths) would
    // otherwise leave the overlay open + blocking while the latched toggle key is ignored (review fix).
    GPInput_SetOpen(false);
    if (g_inFrame) RaiseException(0xE0475047u, 0, 0, NULL); // abort the frame; caught by FrameSEH
}

static void Fault(const char* why) {
    if (!InterlockedExchange(&g_gpFault, 1)) { GPLogNow("overlay latched off: %s", why); GPRpcOnFault(why); } // v9.4: + event
    GPInput_SetOpen(false);
}

// ============================================================================================
// UI
// ============================================================================================
// v1.5 (proxy v9.3c): the Crosshair tab, its Pick filter (kPickModes / g_pickMode, "Doors & gates") and its accessors are
// gone: the unified picker (gpig_target_ui.cpp + gpig_core.cpp GPGatherPick) and [Target] PickFilter replace them.
// The Level tab ends with Section warp (GPSectionWarpDraw, gpig_player.cpp).

// v9.2 review: candidate rows hold still while the mouse is over the table (see gpig_internal.h). The state is only
// trusted when it was written in the previous ImGui frame (tab switched away / list not drawn = score order again).
int GPStableRowsOrder(GPStableRows* L, const GPRowKey* cur, int nCur, int* row) {
    if (nCur < 0) nCur = 0;
    const bool hold = L->hovered && L->frame == ImGui::GetFrameCount() - 1;
    GPRowKey nk[GP_STABLE_MAX];
    bool used[GP_STABLE_MAX] = {};
    int n = 0;
    if (hold) {
        for (int r = 0; r < L->n && r < GP_STABLE_MAX; r++) {
            int j = -1;
            for (int k = 0; k < nCur && k < GP_STABLE_MAX; k++)
                if (!used[k] && cur[k].t == L->key[r].t) { j = k; break; }
            row[n] = j;
            nk[n] = j >= 0 ? cur[j] : L->key[r];
            if (j >= 0) used[j] = true;
            n++;
        }
    }
    for (int k = 0; k < nCur && k < GP_STABLE_MAX && n < GP_STABLE_MAX; k++) {
        if (used[k]) continue;
        row[n] = k;
        nk[n] = cur[k];
        n++;
    }
    memcpy(L->key, nk, sizeof(GPRowKey) * (size_t)n);
    L->n = n;
    return n;
}

void GPStableRowsEnd(GPStableRows* L, bool tableDrawn) {
    L->frame = ImGui::GetFrameCount();
    L->hovered = tableDrawn && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                 ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); // EndTable's ItemAdd(OuterRect)
}

static bool ActionButton(const char* label, bool enabled, const char* why) {
    ImGui::BeginDisabled(!enabled);
    bool pressed = ImGui::Button(label);
    ImGui::EndDisabled();
    if (!enabled && why && why[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", why);
    return pressed && enabled;
}

static const char* InGameWhy(const GPSnap& s, int feature) {
    if (!GPFeatureOk(feature)) return GPFeatureWhy(feature);
    if (s.flow != 3) return "only while playing (game flow 3)";
    return "";
}

static void DrawPlayerVitals(const GPSnap& s) {
    static int hpSet[2] = {40, 10};
    static int livesSet = 5;
    if (!GPFeatureOk(GF_PANEL_PLAYER)) { ImGui::Text("Player panel refused: %s", GPFeatureWhy(GF_PANEL_PLAYER)); return; }
    if (!s.playerOk) { ImGui::TextUnformatted("No controlled character (not in a level)."); }
    else {
        ImGui::Text("Controlled: %s (0x%08X)   Darwin 0x%08X   Mooch 0x%08X", s.entIsMooch ? "Mooch" : (s.ent == s.darwin ? "Darwin" : "other"),
                    s.ent, s.darwin, s.mooch);
        ImGui::Text("Position  x %.3f  y %.3f  z %.3f", s.pos[0], s.pos[1], s.pos[2]);
        ImGui::Text("Yaw       %.1f deg", s.yawDeg);
    }
    ImGui::Separator();
    const char* why = InGameWhy(s, GF_HEALTH);
    for (int who = 0; who < 2; who++) {
        ImGui::PushID(who);
        const char* nm = who ? "Mooch" : "Darwin";
        if (!s.hpOk[who]) ImGui::Text("%s HP: n/a (not spawned)", nm);
        else {
            ImGui::Text("%s HP %.0f / %.0f   (item %d / %d, damage block %.1f s)", nm, s.hp[who], s.hpMax[who], s.hpItem[who],
                        s.hpItemMax[who], s.block[who]);
            if (ActionButton("Refill", why[0] == 0, why)) GPQueue(ACT_HP_REFILL, who, 0);
            ImGui::SameLine();
            int mx = s.hpItemMax[who] > 0 ? s.hpItemMax[who] : 100;
            if (hpSet[who] > mx) hpSet[who] = mx;
            ImGui::SetNextItemWidth(160 * g_scale);
            ImGui::SliderInt("##hp", &hpSet[who], 1, mx);
            ImGui::SameLine();
            if (ActionButton("Set HP", why[0] == 0, why)) GPQueue(ACT_HP_SET, who, hpSet[who]);
        }
        ImGui::PopID();
    }
    bool god = g_godMode != 0;
    const char* gwhy = GPFeatureOk(GF_GOD) ? "" : GPFeatureWhy(GF_GOD);
    ImGui::BeginDisabled(gwhy[0] != 0);
    if (ImGui::Checkbox("God mode (damage-block timer held; falls/kill volumes still kill)", &god)) {
        InterlockedExchange(&g_godMode, god ? 1 : 0);
        GPLogNow("god mode %s", god ? "ON (TICK writes 1e6 to health comp +0x4C, Darwin + Mooch)"
                                    : "OFF (timers cleared on the next in-game tick)");
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    if (!GPFeatureOk(GF_LIVES)) { ImGui::Text("Lives refused: %s", GPFeatureWhy(GF_LIVES)); return; }
    if (s.livesOk) ImGui::Text("Lives %d   (max %d on difficulty %d)", s.lives, s.livesMax, s.difficulty);
    else ImGui::TextUnformatted("Lives: n/a");
    const char* lwhy = InGameWhy(s, GF_LIVES);
    ImGui::SetNextItemWidth(160 * g_scale);
    ImGui::SliderInt("##lives", &livesSet, 0, 99);
    ImGui::SameLine();
    if (ActionButton("Set lives", lwhy[0] == 0, lwhy)) GPQueue(ACT_LIVES_SET, livesSet, 0);
    ImGui::SameLine();
    if (ActionButton("-1", lwhy[0] == 0 && s.livesOk, lwhy)) GPQueue(ACT_LIVES_SET, s.lives - 1, 0);
    ImGui::SameLine();
    if (ActionButton("+1", lwhy[0] == 0 && s.livesOk, lwhy)) GPQueue(ACT_LIVES_SET, s.lives + 1, 0);
    ImGui::SameLine();
    if (ActionButton("Max", lwhy[0] == 0 && s.livesOk, lwhy)) GPQueue(ACT_LIVES_SET, s.livesMax, 0);
    bool inf = g_infLives != 0;
    if (ImGui::Checkbox("Infinite lives (refill to the difficulty max every tick)", &inf)) {
        InterlockedExchange(&g_infLives, inf ? 1 : 0);
        GPLogNow("infinite lives %s", inf ? "ON" : "OFF");
    }
}

static void DrawPlayerTab(const GPSnap& s) {
    DrawPlayerVitals(s);
    GPPlayerDrawSection(); // v1.4 (proxy v9.3b) Noclip (gpig_player.cpp); v1.5: Jump to / Undo jump / #idx are in the Target tab
}

static void DrawInventoryTab(const GPSnap& s) {
    static bool commit = false;
    const char* why = InGameWhy(s, GF_GIVE);
    ImGui::Checkbox("Commit to the inventory snapshot (survives respawn/warp, goes into the next save)", &commit);
    if (ActionButton("Give all weapons + gadgets", why[0] == 0, why)) GPQueue(ACT_GIVE_GADGETS, commit ? 1 : 0, 0);
    ImGui::SameLine();
    if (ActionButton("Give all upgrades", why[0] == 0, why)) GPQueue(ACT_GIVE_UPGRADES, commit ? 1 : 0, 0);
    ImGui::SameLine();
    if (ActionButton("Refill ammo", why[0] == 0, why)) GPQueue(ACT_REFILL_AMMO, commit ? 1 : 0, 0);
    ImGui::Separator();
    if (!GPFeatureOk(GF_PANEL_INV)) { ImGui::Text("Inventory panel refused: %s", GPFeatureWhy(GF_PANEL_INV)); return; }
    if (!s.invOk) { ImGui::TextUnformatted("Inventory: n/a (not in a level)"); return; }
    ImGui::Text("%d items", s.nItems);
    if (ImGui::BeginTable("inv", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("arr");
        ImGui::TableSetupColumn("hash");
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("count");
        ImGui::TableSetupColumn("max");
        ImGui::TableHeadersRow();
        for (int i = 0; i < s.nItems; i++) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::Text("%d", s.items[i].cat);
            ImGui::TableNextColumn(); ImGui::Text("%08X", s.items[i].hash);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(GPItemName(s.items[i].hash));
            ImGui::TableNextColumn(); ImGui::Text("%d", s.items[i].count);
            ImGui::TableNextColumn(); ImGui::Text("%d", s.items[i].max);
        }
        ImGui::EndTable();
    }
}

static void DrawLevelTab(const GPSnap& s) {
    ImGui::Text("Current map  0x%08X  %s", s.map, MapName(s.map));
    ImGui::Text("TR_LoadLevel request 0x%08X e%u   load slot 0x%08X e%u   Level-Select flag %u", Rd(0x009125EC), Rd(0x009125F0),
                Rd(0x009125F8), Rd(0x009125FC), (unsigned)*(const volatile BYTE*)0x009125F4);
    if (s.menuOk) ImGui::Text("HUD menu manager 0x%08X: current 0x%X, requested 0x%X", s.menuMgr, s.menuCur, s.menuReq);
    const char* why = !GPFeatureOk(GF_LEVELSELECT) ? GPFeatureWhy(GF_LEVELSELECT)
                      : s.flow != 0x10                ? "front end only (game flow 0x10)"
                      : !s.menuOk || s.menuCur != 0xF ? "go to the main menu first"
                                                       : "";
    if (ActionButton("Open Level Select (hidden menu 0x0E)", why[0] == 0, why)) GPQueue(ACT_LEVELSELECT, 0, 0);
    ImGui::TextDisabled("Keyboard/arrow keys only inside that menu. Picking a level starts the New Game path.");
    GPSectionWarpDraw(); // v1.5 (proxy v9.3c): every start point of this map + dev-hub alcoves (gpig_player.cpp)
    GPSpawnDrawLevelSection(); // v9.5 spcore: Spawner (class spawn, spawned list, enemies that have no body yet; gpig_spawn.cpp)
}

static void DrawStatusTab() {
    ImGui::Text("%s %s   signatures %d/%d match", GPIG_NAME, GPIG_VERSION, GPSigsMatched(), GPSigsTotal());
    for (int f = 0; f < GF_COUNT; f++) {
        bool ok = GPFeatureOk(f);
        ImGui::TextColored(ok ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f) : ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%-18s %s", GPFeatureName(f), ok ? "ok" : "refused");
        if (!ok) { ImGui::SameLine(); ImGui::TextUnformatted(GPFeatureWhy(f)); }
    }
    ImGui::Separator();
    ImGui::Text("TICK hook %s   input hooks: %s", g_tickHooked ? "installed" : "OFF", GPInput_Status());
    ImGui::Text("threads: main %u  CreateDevice %u  Present %u  EndScene %u  Tick %u  WndProc %u", g_mainTid, g_tidCreateDevice,
                g_tidPresent, g_tidEndScene, g_tidTick, g_tidWndProc);
    char hint[160];
    GPHotkeyHint(hint, sizeof(hint));
    ImGui::Text("hotkeys: %s", hint);
    ImGui::Text("pinned %d   block input %d   UI scale %.2f", (int)g_gpPinned, g_gp.blockInput, g_scale);
    ImGui::Text("highlight: %s   (back buffer %.0f x %.0f)", GPHighlightStatus(), g_bbW, g_bbH);
    // [VR] one line; the details and the buttons are in Settings > VR (main thread: g_vr.d3d / g_vr.size / g_vr.stereo are
    // written here too). A hung / removed device stops the overlay (DrawOverlay), so that state shows in the log and
    // vr.status only.
    char vr[64];
    if (!g_vr.cfg.enabled) strncpy_s(vr, sizeof(vr), "off", _TRUNCATE);
    else if (!g_vr.d3d.exDevice) strncpy_s(vr, sizeof(vr), "no Ex device, see Settings > VR", _TRUNCATE);
    else if (g_vr.size.lock) _snprintf_s(vr, sizeof(vr), _TRUNCATE, "Ex device, lock %ux%u, see Settings > VR", g_vr.size.lockW, g_vr.size.lockH);
    else strncpy_s(vr, sizeof(vr), "Ex device, lock off, see Settings > VR", _TRUNCATE);
    char st[48] = "";
    if (g_vr.cfg.enabled && g_vr.stereo.state == VRST_ARMED)
        _snprintf_s(st, sizeof(st), _TRUNCATE, ", stereo armed (mirror %s)", VrMirrorModeName(g_vr.cfg.mirrorMode));
    else if (g_vr.cfg.enabled && g_vr.stereo.state == VRST_BLOCKED) strncpy_s(st, sizeof(st), ", stereo blocked", _TRUNCATE);
    ImGui::Text("VR: %s%s", vr, st);
}

static void DrawLogTab() {
    static char lines[64][192];
    int n = GPLogTail(lines, 64);
    ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    for (int i = 0; i < n; i++) ImGui::TextUnformatted(lines[i]);
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

// pinned (v9.2, backlog B1): the same window, same position and size, drawn with ImGuiWindowFlags_NoInputs and a dimmed
// background + orange border; the menu is closed then, so no input reaches ImGui and nothing is blocked.
// v1.5 (proxy v9.3c): the tab selected in the last interactive frame is remembered; pinning while it is the Target tab
// (and [Overlay] PinnedCompact = 1) draws only the compact 5-line ###gpigpin window at the main window's position.
static bool g_tabTarget = false;  // the Target tab was the selected tab in the last full-window frame
static ImVec2 g_mainPos(-1.0f, -1.0f); // main window position in the last full-window frame (-1 = never drawn)

static void DrawUI(bool pinned) {
    if (pinned && g_tabTarget && g_gp.pinnedCompact) {
        const float x = g_mainPos.x >= 0.0f ? g_mainPos.x : 24 * g_scale, y = g_mainPos.y >= 0.0f ? g_mainPos.y : 24 * g_scale;
        GPTargetDrawPinnedCompact(x, y);
        return;
    }
    static GPSnap snap; // large: keep it off the game's stack
    GPGather(&snap); // v1.5: no trigger walk here (the Target tab's picker walks while its list is drawn)
    ImGui::SetNextWindowPos(ImVec2(24 * g_scale, 24 * g_scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(720 * g_scale, 660 * g_scale), ImGuiCond_FirstUseEver); // v1.5: was 640 x 560
    char hint[160], title[96];
    GPHotkeyHint(hint, sizeof(hint));
    ImGuiWindowFlags fl = 0;
    if (pinned) {
        const ImVec4 tb(0.42f, 0.22f, 0.05f, 0.80f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.06f, 0.07f, 0.45f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.62f, 0.3f, 0.85f));
        ImGui::PushStyleColor(ImGuiCol_TitleBg, tb);
        ImGui::PushStyleColor(ImGuiCol_TitleBgActive, tb);
        ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, tb);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * g_scale);
        fl = ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus;
        _snprintf_s(title, sizeof(title), _TRUNCATE, "%s  [PINNED: input goes to the game]###gpigman", GPIG_NAME);
    } else {
        _snprintf_s(title, sizeof(title), _TRUNCATE, "%s %s%s###gpigman", GPIG_NAME, GPIG_VERSION, g_gpPinned ? "  [pinned]" : "");
    }
    ImGui::Begin(title, NULL, fl); // "###gpigman": one window ID whatever the title says
    if (!pinned) g_mainPos = ImGui::GetWindowPos(); // v1.5: the compact pinned view opens here
    ImGui::Text("flow %d (%s)   map 0x%08X %s", snap.flow, GPFlowName(snap.flow), snap.map, MapName(snap.map));
    if (!pinned) {
        if (g_gpPinned) {
            if (ImGui::SmallButton("Unpin###pinbtn")) GPPinSet(false);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Closing the menu then hides the panels instead of pinning them.");
        } else {
            if (ImGui::SmallButton("Pin###pinbtn")) GPPinSet(true);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Close the menu and keep these panels on screen, dimmed and non-interactive:\n"
                                  "all input goes to the game, readouts stay live. The menu key reopens the menu.");
        }
        ImGui::SameLine();
    }
    ImGui::TextDisabled("%s", hint);
    bool tabTarget = false;
    if (ImGui::BeginTabBar("tabs")) {
        if (ImGui::BeginTabItem("Player")) { DrawPlayerTab(snap); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Inventory")) { DrawInventoryTab(snap); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Target")) { tabTarget = true; DrawTargetTab(pinned); ImGui::EndTabItem(); } // v1.5: unified (was Crosshair + Target)
        if (ImGui::BeginTabItem("Level")) { DrawLevelTab(snap); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Settings")) { DrawSettingsTab(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Status")) { DrawStatusTab(); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Log")) { DrawLogTab(); ImGui::EndTabItem(); }
        ImGui::EndTabBar();
        if (!pinned) g_tabTarget = tabTarget; // remembered for the pinned dispatch (a pinned frame keeps the last choice)
    }
    ImGui::End();
    if (pinned) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(5);
    }
}

// ============================================================================================
// [VR] S6: on the Ex device the back buffer can differ from the window's client area (size lock, mirror window), and the
// windowed Present stretches it into the client. ImGui then draws in back-buffer pixels (DisplaySize = back buffer) and gets its
// mouse in back-buffer coordinates; the UI scale is multiplied by back buffer / client height (VrStyleFollowMap), so the menu
// keeps its size on screen. The factor is measured each frame and used by the WndProc feed until the next one; both
// run under g_imCs. Without the Ex device the factor is 1 and nothing changes.
// ============================================================================================
static float s_mapSx = 1.0f, s_mapSy = 1.0f; // back buffer / client, per axis (1 = no mapping)

static bool VrMapActive() { return s_mapSx != 1.0f || s_mapSy != 1.0f; }

static LPARAM VrMapLParam(LPARAM l) {
    const int x = (int)(short)LOWORD(l), y = (int)(short)HIWORD(l);
    float fx = x * s_mapSx, fy = y * s_mapSy;
    if (fx < -32768.0f) fx = -32768.0f;
    if (fx > 32767.0f) fx = 32767.0f;
    if (fy < -32768.0f) fy = -32768.0f;
    if (fy > 32767.0f) fy = 32767.0f;
    return MAKELPARAM((WORD)(short)fx, (WORD)(short)fy);
}

// between ImGui_ImplWin32_NewFrame (client DisplaySize, client mouse) and ImGui::NewFrame (the last position event wins)
static void VrOverlayMap(ImGuiIO& io) {
    s_mapSx = s_mapSy = 1.0f;
    if (!VrExDeviceActive() || g_bbW <= 0.0f || g_bbH <= 0.0f) return;
    RECT rc = {0, 0, 0, 0};
    if (!GetClientRect(g_gpWnd, &rc) || rc.right - rc.left <= 0 || rc.bottom - rc.top <= 0) return;
    const float cw = (float)(rc.right - rc.left), ch = (float)(rc.bottom - rc.top);
    if (cw == g_bbW && ch == g_bbH) return;
    s_mapSx = g_bbW / cw;
    s_mapSy = g_bbH / ch;
    io.DisplaySize = ImVec2(g_bbW, g_bbH);
    if (GetForegroundWindow() != g_gpWnd) return;
    POINT pt;
    if (GetCursorPos(&pt) && ScreenToClient(g_gpWnd, &pt)) io.AddMousePosEvent(pt.x * s_mapSx, pt.y * s_mapSy);
}

// After VrOverlayMap, before ImGui::NewFrame: the style follows back buffer / client height when it moves by more than 2 %
// (size switch, mirror window, window resize), so the UI keeps its size on screen
static void VrStyleFollowMap() {
    const float d = s_mapSy - s_styleMap, tol = 0.02f * s_styleMap;
    if (d <= tol && d >= -tol) return;
    s_styleMap = s_mapSy;
    ApplyStyleScale(g_gp.scale);
}

// ============================================================================================
// ImGui lifetime + frame
// ============================================================================================
static void InitBody(IDirect3DDevice9* dev) {
    if (!g_imCtx) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigErrorRecoveryEnableAssert = false;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.MouseDrawCursor = true; // the game hides the OS cursor; ImGui draws its own while open (FrameBody sets it per frame)
        float sc = g_gp.scale;
        if (sc <= 0.0f) {
            RECT rc = {0, 0, 0, 0};
            GetClientRect(g_gpWnd, &rc);
            sc = (float)(rc.bottom - rc.top) / 1080.0f;
            if (sc < 1.0f) sc = 1.0f;
            if (sc > 4.0f) sc = 4.0f;
        }
        g_scale = sc;
        ImGui::StyleColorsDark();
        ImGuiStyle& st = ImGui::GetStyle();
        st.ScaleAllSizes(sc);
        st.FontScaleMain = sc;
        st.Colors[ImGuiCol_WindowBg].w = 0.92f;
        io.Fonts->AddFontDefault(); // embedded font only (review condition)
        g_imCtx = true;
        GPLogNow("ImGui %s context created (scale %.2f)", IMGUI_VERSION, sc);
    }
    if (g_imWin32 && g_imWnd != g_gpWnd) { ImGui_ImplWin32_Shutdown(); g_imWin32 = false; }
    if (!g_imWin32) {
        if (!ImGui_ImplWin32_Init(g_gpWnd)) { Fault("ImGui_ImplWin32_Init failed"); return; }
        g_imWin32 = true;
        g_imWnd = g_gpWnd;
    }
    if (!g_imDx9) {
        if (!ImGui_ImplDX9_Init(dev)) { Fault("ImGui_ImplDX9_Init failed"); return; }
        g_imDx9 = true;
        g_imDev = dev;
        GPLogNow("ImGui backends initialised (window %p, device %p)", g_gpWnd, dev);
    }
}

static void FrameBody() {
    const bool open = g_gpOpen != 0; // read once: the whole frame follows one state
    const bool pinned = !open && g_gpPinned != 0;
    static bool wasOpen = false;
    const bool justClosed = wasOpen && !open;
    wasOpen = open;
    if (InterlockedExchange(&g_rescaleReq, 0)) ApplyStyleScale(g_rescaleTo);
    ImGuiIO& io = ImGui::GetIO();
    if (InterlockedExchange(&g_justOpened, 0) || justClosed) {
        // v9.2: also on close, so a slider held while the menu closed (pin key) cannot keep following the mouse in the
        // pinned window (the backend still reports the cursor position there)
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
    // v9.2: a closed-menu frame (locked-target highlight only) draws no cursor and never touches the OS cursor
    // (ImGui_ImplWin32_NewFrame -> UpdateMouseCursor would call SetCursor); the WndProc feeds no input while closed.
    io.MouseDrawCursor = open;
    if (open) io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    else io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    VrOverlayMap(io); // [VR] S6: DisplaySize = back buffer, mouse client -> back buffer (Ex device only)
    VrStyleFollowMap();
    ImGui::NewFrame();
    if (justClosed) ImGui::SetWindowFocus(NULL); // drop keyboard focus / an active text field of the closed menu
    GPHighlightDraw(g_bbW, g_bbH); // background draw list; own SEH per game read
    if (open || pinned) DrawUI(pinned);
    GPToastDraw(g_bbW, g_bbH);     // v9.2: background draw list, about 2 s
    GPRpcDrawIndicator(g_bbW, g_bbH); // v9.4: "MCP" badge top right while a client is connected (green / amber ACT / red RAW)
    ImGui::Render();
    // v9.2: a text field has the keyboard (io.WantTextInput, set by NewFrame from the previous frame): the WndProc then
    // leaves Home / Ctrl+Insert etc. to the field
    InterlockedExchange(&g_gpTextInput, (open && io.WantTextInput) ? 1 : 0);
    ImDrawData* dd = ImGui::GetDrawData();
    if (dd && dd->TotalVtxCount > 0) ImGui_ImplDX9_RenderDrawData(dd); // nothing to draw: no state block, no draw calls
}

static int GuardedCall(int which, IDirect3DDevice9* dev) {
    __try {
        g_inFrame = true;
        if (which == 0) InitBody(dev);
        else FrameBody();
        g_inFrame = false;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_inFrame = false;
        return 0;
    }
}

static bool RTIsBackbuffer(IDirect3DDevice9* dev) {
    IDirect3DSurface9 *rt = NULL, *bb = NULL;
    bool same = false;
    if (SUCCEEDED(dev->GetRenderTarget(0, &rt)) && rt) {
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) { same = rt == bb; bb->Release(); }
        rt->Release();
    }
    return same;
}

static void DrawOverlay(IDirect3DDevice9* dev, bool ownScene) {
    if (g_gpFault || g_devLost || !g_gpWnd || g_vr.d3d.deviceDead) return; // [VR] D4: hung / removed device
    if (dev->TestCooperativeLevel() != D3D_OK) return;
    CsInit();
    EnterCriticalSection(&g_imCs);
    if (!g_imDx9 || !g_imWin32 || g_imWnd != g_gpWnd) {
        if (!GuardedCall(0, dev)) Fault("exception during ImGui init");
    }
    if (!g_gpFault && g_imDx9 && g_imDev == dev && InterlockedExchange(&g_bbDirty, 0)) {
        // v9.2: back-buffer size for the highlight projection (ImGui draws 1:1 into render-target pixels)
        IDirect3DSurface9* bb = NULL;
        D3DSURFACE_DESC d;
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb && SUCCEEDED(bb->GetDesc(&d))) {
            g_bbW = (float)d.Width;
            g_bbH = (float)d.Height;
            GPLog("overlay: back buffer %u x %u", d.Width, d.Height);
        } else InterlockedExchange(&g_bbDirty, 1);
        if (bb) bb->Release();
    }
    if (!g_gpFault && g_imDx9 && g_imDev == dev) {
        // Present fallback: EndScene never had the back buffer bound, so bind it here (else the overlay
        // would be drawn into an off-screen target) and restore the game's RT0 + viewport afterwards.
        IDirect3DSurface9 *oldRt = NULL, *bb = NULL;
        D3DVIEWPORT9 oldVp;
        bool swapped = false;
        if (ownScene && SUCCEEDED(dev->GetRenderTarget(0, &oldRt)) && oldRt &&
            SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb && bb != oldRt &&
            SUCCEEDED(dev->GetViewport(&oldVp)))
            swapped = SUCCEEDED(dev->SetRenderTarget(0, bb));
        bool began = !ownScene || SUCCEEDED(dev->BeginScene());
        if (began) {
            int ok = GuardedCall(1, dev);
            if (ownScene) { g_inOwnScene = true; dev->EndScene(); g_inOwnScene = false; }
            if (!ok) Fault("exception during the ImGui frame");
            g_drawnThisFrame = true;
        }
        if (swapped) { dev->SetRenderTarget(0, oldRt); dev->SetViewport(&oldVp); }
        if (bb) bb->Release();
        if (oldRt) oldRt->Release();
    }
    LeaveCriticalSection(&g_imCs);
}

// v9.2: an ImGui frame is needed for the menu, the pinned panels, the locked-target box or a toast.
// v9.4: ... or the MCP badge (client connected); frame.capture overlay:false hides one frame (GPRpcHideOverlay).
static bool WantsFrameRaw() { return g_gpOpen || g_gpPinned || GPHighlightWantsFrame() || GPToastActive() || GPRpcWantsFrame(); }
static bool WantsFrame() { return WantsFrameRaw() && !GPRpcHideOverlay(); }

static HRESULT STDMETHODCALLTYPE Hook_EndScene(IDirect3DDevice9* dev) {
    DWORD tid = GetCurrentThreadId();
    if (!g_tidEndScene) { g_tidEndScene = tid; GPLog("thread: first EndScene on tid %u (main %u)", tid, g_mainTid); }
    if (!g_inOwnScene && !g_drawnThisFrame && tid == g_mainTid && WantsFrame() && RTIsBackbuffer(dev))
        DrawOverlay(dev, false);
    return o_EndScene(dev);
}

static HRESULT STDMETHODCALLTYPE Hook_Present(IDirect3DDevice9* dev, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) {
    DWORD tid = GetCurrentThreadId();
    if (!g_tidPresent) { g_tidPresent = tid; GPLog("thread: first Present on tid %u (main %u)", tid, g_mainTid); }
    if (tid == g_mainTid) {
        VrHudCloseOrphan(dev); // [VR] a HUD-target bind left open by an exception: closed before any ImGui draw
        ProxyCamDistFrame(); // v9.2: camera distance ease, once per Present (one Present per game update)
        ProxyMapNamesFrame(); // v9.5 misc: msc_leveld name cache (rebuilds only when the table / file system / text changed)
        GPDrainFrame();
        GPRpcPresent(dev, WantsFrameRaw()); // v9.4: MCP drain (reads, action enqueue, events, tap), before the lock upkeep
        GPHotkeyPresent();    // v9.2: grab hotkey (lock via GPLockSet) + pin toasts, before the lock upkeep below
        GPHighlightPresent(); // v9.2: lock upkeep + locked-target tint (after all game logic, before the next render)
        if (WantsFrame() && !g_drawnThisFrame) DrawOverlay(dev, true); // EndScene missed the back buffer
        GPRpcCapturePresent(dev); // v9.4: frame.capture (after any overlay draw, outside every scene); also vr.capture
    }
    // [VR] o_Present is VrHook_Present on the Ex device: the stereo Present skip (MirrorMode=off / MirrorFps) is decided there,
    // after everything above, so the overlay's Present work and both MCP captures run on every frame
    g_drawnThisFrame = false;
    HRESULT hr = o_Present(dev, a, b, w, r);
    if (hr == D3DERR_DEVICELOST) InterlockedExchange(&g_devLost, 1);
    return hr;
}

static void LogOwner(const char* what, void* fn) {
    HMODULE m = NULL;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)fn, &m) && m)
        GetModuleFileNameA(m, path, MAX_PATH);
    GPLog("overlay: %s original %p in %s", what, fn, path);
}

void GPOverlay_InstallDeviceHooks(IDirect3DDevice9* dev) {
    void** vt = *(void***)dev;
    bool ok1 = PatchSlot(vt, 17, (void*)Hook_Present, (void**)&o_Present);
    bool ok2 = PatchSlot(vt, 42, (void*)Hook_EndScene, (void**)&o_EndScene);
    GPLog("overlay: device vtable %p Present hook %s, EndScene hook %s", vt, ok1 ? "ok" : "FAILED", ok2 ? "ok" : "FAILED");
    if (o_Present) LogOwner("Present", (void*)o_Present);
    if (o_EndScene) LogOwner("EndScene", (void*)o_EndScene);
    if (!ok1 || !ok2) Fault("device hooks could not be installed");
}

void GPOverlay_DeviceCreated(IDirect3DDevice9* dev) {
    CsInit();
    EnterCriticalSection(&g_imCs);
    if (g_imDx9 && g_imDev != dev) { // the game recreated its device: the backend holds a ref on the old one
        ImGui_ImplDX9_Shutdown();
        g_imDx9 = false;
        g_imDev = NULL;
        GPLog("overlay: device recreated, DX9 backend shut down (re-initialised on the next frame)");
    }
    InterlockedExchange(&g_devLost, 0);
    InterlockedExchange(&g_bbDirty, 1);
    LeaveCriticalSection(&g_imCs);
    GPRpcDeviceCreated(dev); // v9.4: frame.capture objects of the old device are dropped
}

static int InvalidateSEH() {
    __try {
        ImGui_ImplDX9_InvalidateDeviceObjects();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void GPOverlay_PreReset() {
    CsInit();
    EnterCriticalSection(&g_imCs);
    InterlockedExchange(&g_devLost, 1);
    // Always release ImGui's D3DPOOL_DEFAULT objects (even after a fault), or the game's Reset fails.
    if (g_imDx9 && !InvalidateSEH()) GPLogNow("overlay: exception while releasing ImGui device objects before Reset");
    LeaveCriticalSection(&g_imCs);
}

void GPOverlay_PostReset(HRESULT hr) {
    CsInit();
    EnterCriticalSection(&g_imCs);
    if (SUCCEEDED(hr)) {
        if (g_imDx9 && !g_gpFault) ImGui_ImplDX9_CreateDeviceObjects();
        InterlockedExchange(&g_devLost, 0);
        InterlockedExchange(&g_bbDirty, 1); // the back-buffer size may have changed

    } else {
        GPLog("overlay: Reset failed (0x%08X): not drawing until a Reset succeeds", (unsigned)hr);
    }
    LeaveCriticalSection(&g_imCs);
}

void GPOverlay_OnMsg(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!g_imWin32 || g_gpFault) return;
    CsInit();
    EnterCriticalSection(&g_imCs);
    if (m == WM_MOUSEMOVE && VrMapActive()) l = VrMapLParam(l); // [VR] S6: client -> back-buffer coordinates
    ImGui_ImplWin32_WndProcHandler(h, m, w, l);
    LeaveCriticalSection(&g_imCs);
}

void GPOverlay_OnOpened() { InterlockedExchange(&g_justOpened, 1); }
