// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.5 (proxy v9.3c) unified "Target" tab (user answers 2026-11-09 "ok to all 4": every action needs the LOCK, compact pinned view on,
// hover box on, no hand-made "Doors & gates" filter). ONE tab replaces the Crosshair + Target tabs:
//   fixed block (never scrolls; every line always reserved, so nothing moves under the mouse):
//     F1 banner | F2 picker toolbar Source###tpsrc / Filter###tpflt / #idx###tpidx | F3 picker list ##tpick (fixed height,
//     rows ###tp%08X) | F4 lock row: Release / Lock aim target (###tlock, one width), Jump to, Undo jump, Force (always
//     reserved), Level-logic badge, glow state | F5 identity + jump result | F6 state line | F7 warning line |
//     F8 Cancel jobs###tcancel + the running job or the last Action log result
//   body child ##tbody (scrolls; in the pinned full view NoInputs + NoScrollbar), sections in this order:
//     B1 Actions###tact (4-column table ##tactt: primary 150*s, secondary 110*s, tier tag 56*s, params + one line; enemy
//     rows under PushID "esec", object rows under PushID "oquick") | B1b Vision###evision (closed; enemy focus only, gpig_vision.cpp:
//     range / yaw / pitch rows, authored source, ring + cone switch) | B2 Experimental###oexp (closed; only while
//     [Target] ExperimentalActions = 1) | B3 Messages###omsgs (open) / ###omsgsmo (MO, closed) | B4 Level logic###ollogic
//     (open) | B5 Links & contents###olinks | B6 Script procedures###oscript | B7 Lifecycle###olife | B8 Details###ohdr
//     (object details, Visual###ovis, enemy readout###edet, stun###estund, motor functions###emotorfns) | B9 Advanced:
//     raw engine steps###tadv (Controller modes###emodes, Data###odata / ###odatamo, Fields###efields, Raw
//     message###oraw, More###omore, Trace checkbox = [Target] TraceModes) | B10 Action log###olog (open)
//   Unlocked: the list and the lock row stay ("Lock aim target", Jump to off, Undo jump on, Force off); identity / state /
//   warning lines keep their height; the body is not drawn.
// The compact pinned view (GPTargetDrawPinnedCompact, [Overlay] PinnedCompact): a separate ###gpigpin window with 5 lines.
// Hover preview ([Overlay] HoverPreview): a hovered list row draws a thin box on its entity (gpig_highlight.cpp, reads only).
// The picker gather (gpig_core.cpp GPGatherPick) walks the live list once per frame and only while a list is drawn.
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

static const ImVec4 kDimT(0.65f, 0.65f, 0.65f, 1.0f), kScanT(0.45f, 0.85f, 1.0f, 1.0f), kBadT(1.0f, 0.45f, 0.40f, 1.0f),
    kWarnT(1.0f, 0.82f, 0.30f, 1.0f), kGlowT(1.0f, 0.62f, 0.3f, 1.0f);

static GPPickSnap g_ps;      // main thread only (overlay frame)
static GPStableRows g_prows; // list rows hold still under the mouse
static char g_idxText[8] = ""; // #idx field (digits; empty = the combo source)

static int IdxFromText() {
    if (!g_idxText[0]) return -1;
    const long v = strtol(g_idxText, NULL, 10);
    return (v >= 0 && v <= 0xFFFF) ? (int)v : -1;
}

// ============================================================================================
// F2 / F3 picker (GPPickerDraw; the gather is gpig_core.cpp GPGatherPick)
// ============================================================================================
static void DrawToolbar(float sc) {
    ProxyConfig* pc = ProxyCfg();
    const int idx = IdxFromText();
    // Source (fixed width): picking one clears the #idx field
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Source");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f * sc);
    const char* srcPrev = idx >= 0 ? "#idx" : GPPickSourceName((int)pc->pickSource);
    if (ImGui::BeginCombo("###tpsrc", srcPrev)) {
        for (int i = 0; i < GPPS_COMBO_N; i++) {
            char l[48];
            _snprintf_s(l, sizeof(l), _TRUNCATE, "%s###tps%d", GPPickSourceName(i), i);
            if (ImGui::Selectable(l, idx < 0 && (int)pc->pickSource == i)) {
                pc->pickSource = (UINT)i; // = Settings [Target] PickSource (live; Save writes it)
                g_idxText[0] = 0;
                GPLog("picker: source %s", GPPickSourceName(i));
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Aim cone: along the camera ray (PickConeDeg, PickRange), best aimed first.\n"
                          "Nearby: around your character (PickRange), nearest first; also in Pause.\n"
                          "Settings > Target > PickSource.");
    ImGui::SameLine();
    // Filter (fixed width): engine-data filters, then the classes seen in range
    ImGui::TextUnformatted("Filter");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(190.0f * sc);
    const int cur = GPPickFilter();
    char fprev[64];
    GPPickFilterName(cur, fprev, sizeof(fprev));
    if (ImGui::BeginCombo("###tpflt", fprev)) {
        // snapshot when the popup opens (fix step, review): the gather keeps adding classes seen in range, and a sorted
        // insert would push the rows below it down under the mouse
        static int vals[48];
        static int n = 0;
        if (ImGui::IsWindowAppearing() || n == 0) n = GPPickFilterChoices(vals, 48);
        for (int i = 0; i < n; i++) {
            char nm[64], l[96];
            GPPickFilterName(vals[i], nm, sizeof(nm));
            _snprintf_s(l, sizeof(l), _TRUNCATE, "%s###tpf%d", nm, vals[i]); // ID = the value: rows hold still
            if (ImGui::Selectable(l, vals[i] == cur)) {
                pc->pickFilter = (UINT)vals[i]; // = Settings [Target] PickFilter (live; Save writes it)
                GPLog("picker: filter %s", nm);
            }
            if (i == GPPF_FIXED_N - 1 && n > GPPF_FIXED_N) ImGui::Separator();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("From engine data: Things = the MO_ / OB_ / CO_ families, Enemies = MO_, Triggers & logic = every other family,\n"
                          "Progression = Level logic gate / step tiers (campaign maps), Containers = OB_Container or the IO_Container visual,\n"
                          "Class: = one class seen in range (doors: Class:CO_Door). Also the grab key's last fallback. Not applied to #idx.");
    ImGui::SameLine();
    ImGui::TextUnformatted("#idx");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f * sc);
    ImGui::InputText("###tpidx", g_idxText, sizeof(g_idxText), ImGuiInputTextFlags_CharsDecimal);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Type a trigger record number (the '#' in the lists) to list every live trigger with it, any sub-map.\n"
                          "Clear the field to go back to the source. Runtime-created triggers are #0.");
}

static void DrawList(const GPLock* lk, float sc) {
    const ProxyConfig* pc = ProxyCfg();
    const int lines = (pc->pickRows >= 4 && pc->pickRows <= 12) ? (int)pc->pickRows : (int)kDefPickRows;
    const float rowH = ImGui::GetTextLineHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
    const float h = rowH * (float)(lines + 1) + ImGui::GetStyle().CellPadding.y * 2.0f;
    GPRowKey cur[GP_STABLE_MAX];
    const int nCur = g_ps.ok ? g_ps.n : 0;
    for (int k = 0; k < nCur; k++) { cur[k].t = g_ps.c[k].t; cur[k].type = g_ps.c[k].type; cur[k].idx = g_ps.c[k].idx; }
    int row[GP_STABLE_MAX];
    const int nRows = GPStableRowsOrder(&g_prows, cur, nCur, row);
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    const bool tbl = ImGui::BeginTable("##tpick", 5, tf, ImVec2(0.0f, h)); // fixed height: nothing below moves
    if (tbl) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthFixed, 130.0f * sc);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 110.0f * sc);
        ImGui::TableSetupColumn("Logic", ImGuiTableColumnFlags_WidthFixed, 56.0f * sc);
        ImGui::TableSetupColumn("Dist", ImGuiTableColumnFlags_WidthFixed, 60.0f * sc);
        ImGui::TableHeadersRow();
        for (int r = 0; r < nRows; r++) {
            const GPRowKey& key = g_prows.key[r];
            const GPPickCand* c = row[r] >= 0 ? &g_ps.c[row[r]] : NULL; // NULL: placeholder (left the list)
            char lbl[128];
            _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s#%u %s###tp%08X", (c && c->isScan) ? "[scan] " : "", (unsigned)key.idx,
                        c && c->name[0] ? c->name : GPTrigTypeName(key.type), key.t);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (!c) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            else if (c->isScan) ImGui::PushStyleColor(ImGuiCol_Text, kScanT);
            const bool pressed = ImGui::Selectable(lbl, lk && lk->t == key.t, ImGuiSelectableFlags_SpanAllColumns);
            if (!c || c->isScan) ImGui::PopStyleColor();
            if (pressed || ImGui::IsItemClicked(ImGuiMouseButton_Left)) { // lock on press; disarm any "Really?"
                GPLockSet(key.t, c && c->name[0] ? c->name : NULL);
                GPConfirmKeep(0);
            }
            // v1.5 hover preview: thin box on the hovered row's entity (reads only; the glow stays on the lock)
            if (g_gp.hoverPreview && g_gpOpen && ImGui::IsItemHovered()) GPHighlightPreview(key.t);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(GPTrigTypeName(key.type));
            ImGui::TableSetColumnIndex(2);
            if (c) GPEnemyStateText(c->stateKind, c->state);
            else ImGui::TextDisabled("(left the list)");
            ImGui::TableSetColumnIndex(3);
            if (c) GPLevelLogicBadge(c->t);
            else ImGui::TextDisabled("-");
            ImGui::TableSetColumnIndex(4);
            if (c) {
                ImGui::Text("%5.1f m", c->dist);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%.1f deg off the aim%s  sub-map %u", c->ang, g_ps.rayOk ? "" : " (no aim ray)", (unsigned)c->subMap);
            } else {
                ImGui::TextDisabled("-");
            }
        }
        if (!nRows) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (!g_ps.ok) ImGui::TextColored(kBadT, "%s", g_ps.why);
            else if (g_ps.source == GPPS_IDX) ImGui::TextDisabled("#%d: no live trigger with that number in this level", g_ps.idx);
            else ImGui::TextDisabled("Nothing for this source and filter within %.0f m.", pc->pickRange);
        }
        ImGui::EndTable();
    }
    GPStableRowsEnd(&g_prows, tbl);
}

const GPPickSnap* GPPickerDraw(const GPLock* lk) {
    const float sc = GPOverlayScaleNow();
    DrawToolbar(sc);
    GPPickCfg cfg;
    const int idx = IdxFromText();
    GPPickCfgNow(&cfg, idx >= 0 ? GPPS_IDX : -1, -1, idx >= 0 ? idx : 0);
    // freeze the order while the mouse was over the list in the last frame, or a "Really?" of the lock is armed
    cfg.freeze = (g_prows.hovered && g_prows.frame == ImGui::GetFrameCount() - 1) || (lk && GPConfirmArmedOp(lk->t) != 0);
    GPGatherPick(&g_ps, cfg, ImGui::GetFrameCount());
    // the count goes at the end of the toolbar line (after every fixed-width widget: nothing moves when it changes)
    ImGui::SameLine();
    if (g_ps.ok) ImGui::TextColored(kDimT, "%d / %d", g_ps.nAccepted, g_ps.nLive);
    else ImGui::TextColored(kDimT, "-");
    if (ImGui::IsItemHovered()) {
        if (g_ps.ok) ImGui::SetTooltip("live triggers that match the source and filter / all live triggers");
        else ImGui::SetTooltip("%s", g_ps.why);
    }
    DrawList(lk, sc);
    return &g_ps;
}

// ============================================================================================
// helpers
// ============================================================================================
static int LockDistSEH(DWORD t, float* d) { // trigger / body position vs the controlled character (reads only)
    __try {
        const DWORD pl = Rd(0x00912AA4);
        if (!pl) return 0;
        const DWORD item = Rd(t + 0xE8);
        const volatile float* p = (const volatile float*)(t + 0xA4);
        if (item >= 0x10000 && Rd(item + 0x14C) == t) p = (const volatile float*)(item + 0xE8);
        const volatile float* q = (const volatile float*)(pl + 0xE8);
        const float dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2];
        *d = sqrtf(dx * dx + dy * dy + dz * dz);
        return (*d == *d && *d < 1.0e6f) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static const char* GlowShort() { // "locked, glowing" (full state in the tooltip: tint / box)
    if (!g_gp.highlight) return "focused (highlight off)";
    return "focused, glowing";
}

// Jobs: the dormant v2 job (gpig_enemy.cpp) and the experimental Revive / Respawn job (gpig_objact.cpp)
static void JobText(char* buf, size_t cap) {
    const char* a = GPEnemyPending();
    const char* b = GPObjXPending();
    if (a[0] && b[0]) _snprintf_s(buf, cap, _TRUNCATE, "%s; %s", a, b);
    else if (a[0]) _snprintf_s(buf, cap, _TRUNCATE, "%s", a);
    else if (b[0]) _snprintf_s(buf, cap, _TRUNCATE, "%s", b);
    else buf[0] = 0;
}

static void FillLref(const GPLock& lk, GPEnemyRef* r) {
    memset(r, 0, sizeof(*r));
    r->t = lk.t; r->tVt = lk.tVt; r->sub = lk.sub; r->idx = lk.idx;
}

// ============================================================================================
// body sections B1..B10 (only while locked)
// ============================================================================================
static void DrawBody(const GPLock& lk, const GPEnemySnap& snap, bool enemy, const char* objWhy) {
    const float sc = GPOverlayScaleNow();
    const bool objOk = !objWhy[0];
    // B1 Actions: whole engine actions first (tier engine / replay); raw single steps live under Advanced
    if (ImGui::CollapsingHeader("Actions###tact", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (lk.mo && !enemy) ImGui::TextColored(kWarnT, "Enemy actions: %s", !GPFeatureOk(GF_ENEMY_PANEL) ? GPFeatureWhy(GF_ENEMY_PANEL) : snap.why);
        if (!objOk) ImGui::TextColored(kWarnT, "Object actions: %s", objWhy);
        int n = 0;
        if (ImGui::BeginTable("##tactt", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("primary", ImGuiTableColumnFlags_WidthFixed, 150.0f * sc);
            ImGui::TableSetupColumn("secondary", ImGuiTableColumnFlags_WidthFixed, 110.0f * sc);
            ImGui::TableSetupColumn("tier", ImGuiTableColumnFlags_WidthFixed, 56.0f * sc);
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
            if (enemy) n += GPEnemyDrawActionRows(snap, &lk);
            if (objOk) n += GPObjDrawActionRows(&lk); // Quick rows (catalog / visual Open), Drop loot, Spawn contents, Enable parent
            if (lk.mo) n += GPSpawnDrawActionRows(&lk); // v9.5 spcore: Duplicate / Copy, Spawn now / Enable / Respawn / Open box / Wake / Start wave / group, Put back
            ImGui::EndTable();
        }
        if (!n) ImGui::TextDisabled("No whole engine action for this class: see Messages / Script procedures.");
    }
    // ---- v9.5 vision begin ----
    if (enemy) GPVisionDrawBlock(&lk, snap.sel.ref); // "Vision###evision" (closed): range / yaw / pitch rows, authored source, ring + cone switch
    // ---- v9.5 vision end ----
    // B2 Experimental (closed; the section exists only while [Target] ExperimentalActions = 1)
    GPObjDrawExperimental(&lk);
    // ---- v9.5 door begin ----
    // B2b Doorway (gpig_doorway.cpp): class / reason / partners / suggested fix rows for a door, door-shaped static, door panel or
    // a door's slab; draws nothing for any other trigger. Its two-click keys are 0xE0000..0xEFFFF.
    GPDoorwayDraw(&lk);
    // ---- v9.5 door end ----
    // B3 Messages (catalog + instance script + waits + animscript cue rows; open for non-MO locks)
    if (objOk) GPObjDrawMessages(&lk);
    // B4 Level logic (open)
    ImGui::PushID("ollogic");
    GPLevelLogicDraw(&lk);
    ImGui::PopID();
    if (lk.mo) GPSpawnDrawWhyChain(&lk); // v9.5 spcore: "Why not spawned" (enabler chain with live guard values) for an enemy without a body
    // B5 .. B7
    if (objOk) {
        GPObjDrawLinks(&lk);
        GPObjDrawScript(&lk);
        GPObjDrawLifecycle(&lk);
    }
    // B8 Details (one place for every readout)
    if (ImGui::CollapsingHeader("Details###ohdr")) {
        if (objOk) GPObjDrawDetails(&lk);
        else ImGui::TextColored(kWarnT, "%s", objWhy);
        if (enemy) GPEnemyDrawDetails(snap.sel, objOk && GPObjDetailsHasKey(&lk)); // one persistence line
    }
    // B9 Advanced: raw single steps (the engine may undo them); rows keep their generated safety category
    if (ImGui::CollapsingHeader("Advanced: raw engine steps (the engine may undo them)###tadv")) {
        ImGui::TextColored(kDimT, "Single steps of longer engine sequences. For whole state changes use Actions.");
        if (enemy) GPEnemyDrawRawModes(snap);
        if (objOk) GPObjDrawData(&lk);
        if (enemy) GPEnemyDrawFields(snap);
        if (objOk) GPObjDrawRaw(&lk);
        if (lk.mo) {
            bool tr = ProxyCfg()->traceModes != 0;
            if (ImGui::Checkbox("Trace mode changes to the log###etrace", &tr)) {
                ProxyCfg()->traceModes = tr ? 1 : 0; // = Settings [Target] TraceModes (live; Save writes it)
                GPLog("settings: Target.TraceModes = %d (Target tab)", tr ? 1 : 0);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Every change of the focused enemy's state parts goes to gforce_fix.log, one line per change, also with the\n"
                                  "menu closed (Settings > Target > TraceModes).");
        }
    }
    // B10 Action log (open, fixed-height child)
    GPObjDrawLog();
}

// ============================================================================================
// the tab
// ============================================================================================
void DrawTargetTab(bool pinned) {
    static GPEnemySnap snap; // large: keep it off the game's stack
    // (the scale is read by the widgets themselves)
    // F1
    ImGui::TextColored(kWarnT, "Changes can reach your save. Two-click buttons ask \"Really?\".");
    GPLock lk;
    const bool haveLock = GPLockGet(&lk);
    // F2 + F3: picker (a row press is the way to lock; the highlighted row is the lock only)
    GPPickerDraw(haveLock ? &lk : NULL);

    // F4 lock row: one ###tlock slot, as wide as the wider label: nothing moves on lock / release
    const float pad = ImGui::GetStyle().FramePadding.x * 2.0f;
    const float wRel = ImGui::CalcTextSize("Release").x, wLock = ImGui::CalcTextSize("Focus aim target").x;
    const float lw = (wRel > wLock ? wRel : wLock) + pad;
    if (haveLock) {
        if (ImGui::Button("Release###tlock", ImVec2(lw, 0.0f))) GPLockClear("Release (Target tab)");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Release the focus: the glow stops and nothing is acted on. A running Make dormant / Revive / Respawn job on\n"
                              "it is cancelled (as Cancel jobs; it may stop half-way). A Stun still ends on its own timer. Focusing another\n"
                              "target keeps a running job going (the job line names its target).");
    } else {
        const int flow = GameFlowId();
        if (GPOpButton("Focus aim target###tlock", (flow == 3 || flow == 4) ? "" : "only in a level", lw)) GPGrabNow();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Same as the grab key: the scan visor's target (Settings > Target > PreferScanTarget), else the aimed\n"
                              "enemy, else the best aimed trigger for the Filter.");
    }
    GPJumpDrawLockRow(haveLock ? &lk : NULL); // Jump to / Undo jump / Force: fixed widths, always drawn
    ImGui::SameLine();
    if (haveLock) {
        GPLevelLogicBadge(lk.t); // data-driven tier (after every lock-row button, so nothing moves)
        ImGui::SameLine();
        ImGui::TextColored(kGlowT, "%s", GlowShort());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", GPHighlightStatus());
    } else {
        char gk[48] = ""; // unlocked: the hint follows the reserved lock-row slots (spec 2.4)
        if (g_gp.grabKey) GPHotkeyName(g_gp.grabKey, gk, sizeof(gk));
        if (gk[0]) ImGui::TextDisabled("No focus: click a row, or press %s while playing.", gk);
        else ImGui::TextDisabled("No focus: click a row.");
    }

    // the enemy readout (MO_ locks) feeds F6 / F7 and the body
    bool enemy = false;
    if (haveLock && lk.mo) {
        GPEnemyRef lref;
        FillLref(lk, &lref);
        if (GPFeatureOk(GF_ENEMY_PANEL)) GPGatherEnemy(&snap, &lref);
        else { memset(&snap, 0, sizeof(snap)); strcpy_s(snap.why, sizeof(snap.why), GPFeatureWhy(GF_ENEMY_PANEL)); }
        enemy = snap.selOk;
    }
    const char* objWhy = haveLock ? GPObjSnapWhy(&lk) : "no focus";

    // F5 identity + jump result (one line)
    if (haveLock) {
        float d = 0.0f;
        char ds[24] = "";
        if (enemy) _snprintf_s(ds, sizeof(ds), _TRUNCATE, "%.1f m", snap.sel.dist);
        else if (LockDistSEH(lk.t, &d) == 1) _snprintf_s(ds, sizeof(ds), _TRUNCATE, "%.1f m", d);
        const char* nice = enemy && snap.sel.niceName ? snap.sel.niceName : "";
        ImGui::Text("#%u %s%s%s%s  %s  @%08X  ", (unsigned)lk.idx, GPTrigTypeName(lk.type), nice[0] ? " \"" : "", nice, nice[0] ? "\"" : "", ds,
                    (unsigned)lk.t);
    } else {
        ImGui::TextDisabled("(no focus)  "); // the identity line keeps its height; jump results stay visible
    }
    ImGui::SameLine();
    GPJumpDrawStatusInline();

    // F6 state line (always reserved)
    char sb[320];
    if (haveLock && lk.mo && GPSpawnStateLine(&lk, sb, sizeof(sb)) == 1) { // v9.5 spcore: bodyless placed enemy: reason + group
        ImGui::TextUnformatted(sb);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sb);
    } else if (haveLock && enemy) {
        GPEnemyStateLineText(snap.sel, sb, sizeof(sb));
        ImGui::TextUnformatted(sb);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Saberlized = flag h+0x695 (the root the engine derives the rest from); AI = controller mode ctrl+0x1C;\n"
                              "Look = Transform task want / is; Stored = object-state table 0x91385C (0 none, 1 Saberlized, 2 dead);\n"
                              "Sensors = sense count aw+0x3C (their on/off flag is not located yet); Stun = stun mode / task.");
    }
    else if (haveLock && lk.mo) ImGui::TextColored(kDimT, "%s", snap.why[0] ? snap.why : "enemy readout unavailable");
    else if (haveLock && !objWhy[0]) GPObjDrawStateLine(&lk);
    else if (haveLock) ImGui::TextColored(kDimT, "%s", objWhy);
    else ImGui::TextDisabled(" ");

    // F7 warning line (always reserved)
    int spw = 0;
    if (haveLock && lk.mo) spw = GPSpawnWarningLine(&lk, sb, sizeof(sb)); // v9.5 spcore: hazards / parent chain of a bodyless or spawned enemy
    if (spw) {
        ImGui::TextColored(spw == 2 ? kWarnT : kDimT, "%s", sb);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", sb);
    } else if (haveLock && enemy) {
        const int w = GPEnemyWarningText(snap.sel, sb, sizeof(sb));
        ImGui::TextColored(w ? kWarnT : kDimT, "%s", sb);
    } else if (haveLock && GPLevelLogicProgression(lk.t)) {
        ImGui::TextColored(kWarnT, "progression device (Level logic): sends that reach it need two clicks; see Level logic below");
    } else {
        ImGui::TextDisabled(" ");
    }

    // F8 jobs + last result: Cancel first (fixed width), then the running job or the last Action log result
    char job[256];
    JobText(job, sizeof(job));
    const float cw = ImGui::CalcTextSize("Cancel jobs").x + pad;
    if (GPOpButton("Cancel jobs###tcancel", job[0] ? "" : "no job running", cw)) {
        GPEnemyCancelPending();
        GPObjXCancel();
    }
    if (ImGui::IsItemHovered() && job[0]) ImGui::SetTooltip("Stop the running multi-tick job (logged): Make dormant / experimental Revive / Respawn.");
    ImGui::SameLine();
    if (job[0]) ImGui::TextColored(kWarnT, "job: %s", job);
    else {
        const char* last = GPObjLastResult();
        if (last[0]) {
            ImGui::TextColored(kDimT, "last: %s", last);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", last);
        } else {
            ImGui::TextDisabled("last: -");
        }
    }

    // body: scrolls under the fixed block
    const ImGuiWindowFlags bf = pinned ? (ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar) : 0;
    if (ImGui::BeginChild("##tbody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, bf)) {
        if (haveLock) DrawBody(lk, snap, enemy, objWhy);
    }
    ImGui::EndChild();
    GPConfirmKeep(haveLock ? lk.t : 0); // one armed "Really?" app-wide, and only for the lock
}

// ============================================================================================
// compact pinned view (spec 2.5): Ctrl+Insert while the Target tab is selected, [Overlay] PinnedCompact = 1
// ============================================================================================
void GPTargetDrawPinnedCompact(float x, float y) {
    static GPEnemySnap snap;
    static GPPickSnap ps;
    const float sc = GPOverlayScaleNow();
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(760.0f * sc, 1.0e6f)); // longer lines are clipped
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.06f, 0.07f, 0.45f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.62f, 0.3f, 0.85f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f * sc);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav;
    ImGui::Begin(GPIG_NAME " pinned###gpigpin", NULL, fl);
    char tk[48] = "";
    GPHotkeyName(g_gp.toggleKey, tk, sizeof(tk));
    ImGui::TextColored(kDimT, "%s  PINNED (%s = menu)", GPIG_NAME, tk[0] ? tk : "menu key");
    GPLock lk;
    const bool haveLock = GPLockGet(&lk);
    bool enemy = false;
    if (haveLock && lk.mo && GPFeatureOk(GF_ENEMY_PANEL)) {
        GPEnemyRef lref;
        FillLref(lk, &lref);
        GPGatherEnemy(&snap, &lref);
        enemy = snap.selOk;
    }
    // 1. lock
    if (haveLock) {
        float d = 0.0f;
        char ds[24] = "";
        if (enemy) _snprintf_s(ds, sizeof(ds), _TRUNCATE, "%.1f m", snap.sel.dist);
        else if (LockDistSEH(lk.t, &d) == 1) _snprintf_s(ds, sizeof(ds), _TRUNCATE, "%.1f m", d);
        const char* nice = enemy && snap.sel.niceName ? snap.sel.niceName : "";
        ImGui::Text("FOCUS #%u %s%.40s%s%s  %s ", (unsigned)lk.idx, nice[0] ? "\"" : "", nice, nice[0] ? "\"  " : "", GPTrigTypeName(lk.type), ds);
        ImGui::SameLine();
        GPLevelLogicBadge(lk.t);
        ImGui::SameLine();
        ImGui::TextColored(kGlowT, "%s", g_gp.highlight ? "glowing" : "(highlight off)");
    } else {
        char gk[48] = "";
        if (g_gp.grabKey) GPHotkeyName(g_gp.grabKey, gk, sizeof(gk));
        ImGui::TextDisabled("No focus%s%s%s", gk[0] ? " (" : "", gk, gk[0] ? " grabs what you aim at)" : "");
    }
    // 2. state, 3. warning
    char sb[320];
    if (enemy) {
        GPEnemyStateLineText(snap.sel, sb, sizeof(sb));
        ImGui::Text("%.110s", sb);
        const int w = GPEnemyWarningText(snap.sel, sb, sizeof(sb));
        ImGui::TextColored(w ? kWarnT : kDimT, "%.110s", sb);
    } else if (haveLock) {
        const char* why = GPObjSnapWhy(&lk);
        if (!why[0]) GPObjDrawStateLine(&lk);
        else ImGui::TextColored(kDimT, "%s", why);
        if (GPLevelLogicProgression(lk.t)) ImGui::TextColored(kWarnT, "progression device (Level logic)");
        else ImGui::TextDisabled(" ");
    } else {
        ImGui::TextDisabled(" ");
        ImGui::TextDisabled(" ");
    }
    // 4. job / last result
    char job[256];
    JobText(job, sizeof(job));
    const char* last = GPObjLastResult();
    ImGui::TextColored(job[0] ? kWarnT : kDimT, "job: %.60s    last: %.90s", job[0] ? job : "none", last[0] ? last : "-");
    // 5. what is in the aim (the picker's Aim cone source + PickFilter; the lock is skipped)
    GPPickCfg cfg;
    GPPickCfgNow(&cfg, GPPS_AIM, -1, 0);
    cfg.freeze = false;
    GPGatherPick(&ps, cfg, ImGui::GetFrameCount());
    char aim[256];
    size_t n = 0;
    aim[0] = 0;
    int shown = 0;
    for (int k = 0; ps.ok && k < ps.n && shown < 2; k++) {
        const GPPickCand& c = ps.c[k];
        if (haveLock && c.t == lk.t) continue;
        const int w = _snprintf_s(aim + n, sizeof(aim) - n, _TRUNCATE, "%s#%u %.28s %.0f m %.24s", shown ? " | " : "", (unsigned)c.idx,
                                  c.name[0] ? c.name : GPTrigTypeName(c.type), c.dist, c.state);
        if (w > 0) n += (size_t)w;
        shown++;
    }
    ImGui::TextColored(kDimT, "aim: %s", shown ? aim : ps.ok ? "nothing" : ps.why);
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}
