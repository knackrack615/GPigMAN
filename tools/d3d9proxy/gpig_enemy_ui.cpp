// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN enemy widgets for the unified "Target" tab (ImGui). History: v1.3 / proxy v9.3 "Target" tab (was the F15
// "Enemy state" tab); v1.3a engine-driven enemy side (Modes x gpig_modetab.h, engine stun, dormant v2); v1.4 data-driven
// Level logic instead of the hand-made progression list, Experimental actions; v1.4 stun fix (route mode / task).
// v1.5 (proxy v9.3c, unified Target tab): this file keeps the
// shared two-click helpers and the WIDGETS only; gpig_target_ui.cpp composes the tab. Widgets (all for the LOCKED enemy,
// user answer 2026-11-09 "every action needs the lock"):
//   * GPEnemyDrawActionRows: rows of the tab's 4-column Actions table with the tier words engine / replay / raw (spec 5):
//     Saberlize (engine), Make dormant (replay), Freeze AI / Unfreeze (engine), Stun / Unstun (engine), Ally / Un-ally
//     (replay), Kill (engine), then the generated engine entries of the controller (gpig_modetab.h kGPMEntries: op 0x85
//     setter rows, message-routed rows through the Messages send path, hit-reaction modes as the same vt[8] switch).
//     v9.5: the Stun row's status words come from the generated stun-task table (what the current mode's code does with the
//     task); a Force stun row (raw tier, always two clicks) follows it where the tables name the class's own Stunned mode.
//   * GPEnemyStateLineText / GPEnemyWarningText: the fixed state line (695 | AI | Look | Stored | Sensors | Stun) and the
//     one warning line (state parts that disagree, predicted from the VERIFIED base decision trees).
//   * GPEnemyDrawRawModes: Advanced > Controller modes, each row with its generated safety tag and the predicted engine
//     follow-up (GPEnemyPredictAfter), because a raw vt[8] switch is one step the engine may undo (spec 1.2).
//   * GPEnemyDrawFields (Advanced) and GPEnemyDrawDetails (readout, stun facts, motor functions).
// Removed here in v1.5: DrawTargetTab (now gpig_target_ui.cpp), the enemy cone list, the "Not yet" placeholders and
// DisabledButton, the duplicate State / RTTI / Level logic readouts, the per-tab trace checkbox (now [Target]
// TraceModes, GPEnemyFrame), "Clear stored state" (Advanced > More, the generic object op), the Pending line (the tab's
// jobs line). Every button only queues a request; the TICK drain re-resolves the target and re-checks every gate.
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <string.h>

static const ImVec4 kWarn(1.0f, 0.82f, 0.30f, 1.0f), kBad(1.0f, 0.45f, 0.40f, 1.0f), kGood(0.45f, 1.0f, 0.45f, 1.0f),
    kDim(0.65f, 0.65f, 0.65f, 1.0f), kAlly(0.45f, 0.85f, 1.0f, 1.0f);

bool GPOpButton(const char* label, const char* why, float width) {
    const bool en = !why || !why[0];
    ImGui::BeginDisabled(!en);
    const bool pressed = ImGui::Button(label, ImVec2(width > 0.0f ? width : 0.0f, 0.0f));
    ImGui::EndDisabled();
    if (!en && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", why);
    return pressed && en;
}

// Two-click confirm (user request 2026-11-09, replaces the "Really ...? Yes / Cancel" panel): the first click arms the
// button, which turns red and reads "Really?"; a second click on the same button for the same target within 3 s runs
// it. A timeout, another target or another armed button disarms it. need=false makes it a plain button (same ImGui ID).
// ONE armed slot app-wide (v1.5: also the Jump buttons, armed by the TICK through GPConfirmArm). Main thread only.
static int g_armOp = 0;
static DWORD g_armT = 0, g_armTick = 0;

bool GPConfirmButton(const char* label, const char* why, int op, DWORD t, bool need, float minW) {
    const bool armed = need && g_armOp == op && g_armT == t && (GetTickCount() - g_armTick) < 3000;
    char lbl[128];
    _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s###cb%d", armed ? "Really?" : label, op);
    // v9.3b review fix: fixed width = max(label, "Really?", minW): the armed button covers the same rectangle
    const float pad = ImGui::GetStyle().FramePadding.x * 2.0f;
    float w = ImGui::CalcTextSize(label, NULL, true).x;
    const float wr = ImGui::CalcTextSize("Really?").x;
    if (wr > w) w = wr;
    w += pad;
    if (minW > w) w = minW;
    if (armed) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.14f, 0.12f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.20f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.00f, 0.25f, 0.20f, 1.0f));
    }
    const bool pressed = GPOpButton(lbl, why, w);
    if (armed) ImGui::PopStyleColor(3);
    if (!pressed) return false;
    if (!need || armed) { g_armOp = 0; return true; }
    g_armOp = op; g_armT = t; g_armTick = GetTickCount();
    return false;
}

// target changed: never confirm against another one. The Undo jump key is not bound to a target (t = 0): it stays.
void GPConfirmKeep(DWORD t) { if (g_armOp && g_armT != t && g_armOp != GPKEY_JUMP_UNDO) g_armOp = 0; }
int GPConfirmArmedOp(DWORD t) { return (g_armOp && g_armT == t && (GetTickCount() - g_armTick) < 3000) ? g_armOp : 0; }
void GPConfirmArm(int op, DWORD t) { g_armOp = op; g_armT = t; g_armTick = GetTickCount(); }
void GPConfirmDisarm(int op) { if (!op || g_armOp == op) g_armOp = 0; }

// v1.5 action tier tag (design section 5.1): engine (green) / replay (cyan) / raw (grey), tooltip = the meaning
void GPTierTag(int tier) {
    static const char* const kName[3] = {"engine", "replay", "raw"};
    static const char* const kTip[3] = {
        "engine: " GPIG_NAME " calls the engine's own entry with its own preconditions; the engine does the rest.",
        "replay: " GPIG_NAME " replays a multi-step engine sequence (no single engine entry exists, or its context can't be built).",
        "raw: one step / poke the engine may undo or only partly apply (Advanced only)."};
    const int t = tier >= 0 && tier < 3 ? tier : 2;
    ImGui::TextColored(t == GPTIER_ENGINE ? kGood : t == GPTIER_REPLAY ? kAlly : kDim, "%s", kName[t]);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kTip[t]);
}

void GPEnemyStateText(int kind, const char* text) {
    const ImVec4& c = kind == GPST_DORMANT ? kGood : kind == GPST_WEAPONISED ? kBad : kind == GPST_ALLIED ? kAlly
                    : kind == GPST_TRANSIENT ? kWarn : kDim;
    ImGui::TextColored(c, "%s", text);
}

static float ColW(float w) { return w * GPOverlayScaleNow(); }

static const ImVec4& PhaseColor(int ph) {
    switch (ph) {
    case GPPH_APPLIANCE: return kGood;
    case GPPH_ANIMATING: case GPPH_BLOCKED: return kBad;
    case GPPH_LANDING: case GPPH_REVERTING: return kWarn;
    }
    return kDim;
}

static const DWORD kModeInactive = 0x61000000, kModeDormant = 0x6100004B, kModeXform = 0x61000020, kModeActive = 0x6100004C;
// Actions keys of the op 0x85 rows (the Modes keys are 0x1000 + mode low byte <= 0x10FF)
enum { kKeyDevOff = 0x1100, kKeyDevOn = 0x1101, kKeyForceStun = 0x1102 }; // v9.5: kKeyForceStun = the Force stun button

// ---- gates (the same rules the TICK re-checks, gpig_enemy.cpp) ----
static const char* OpsWhy(const GPEnemySnap& snap) {
    if (!GPFeatureOk(GF_ENEMY_OPS)) return GPFeatureWhy(GF_ENEMY_OPS);
    if (snap.flow != 3) return "only while playing (game flow 3): close the visor / pause";
    return "";
}
static const char* BodyWhy(const GPEnemy& e, const char* opsWhy) {
    if (opsWhy[0]) return opsWhy;
    if (!e.hasBody) return "not spawned (no body)";
    if (!e.isEnemy || !e.modeOk) return "not an XItemHandler_Enemy with a known controller";
    if (e.itemFlags & 0x10) return "body pending delete";
    if (e.itemFlags & 0x1000) return "item flag 0x1000 set (meaning unknown: refused)";
    if (e.dying) return "dying (Death task exists)";
    return "";
}

// ============================================================================================
// F6 state line + F7 warning (spec 5.3)
// ============================================================================================
void GPEnemyStateLineText(const GPEnemy& e, char* buf, size_t cap) {
    if (!cap) return;
    if (!e.hasBody) {
        _snprintf_s(buf, cap, _TRUNCATE, "not spawned (no body) | Stored %d%s", e.keyValid ? e.stored : -1, e.keyValid ? "" : " (no key)");
        return;
    }
    if (!e.isEnemy || !e.modeOk) { _snprintf_s(buf, cap, _TRUNCATE, "body present, not an XItemHandler_Enemy with a known controller"); return; }
    char mb[48], look[16], st[16], sn[16], stun[32];
    GPEnemyModeName(e.ref.cVt, e.mode, mb, sizeof(mb));
    if (e.xfOk) _snprintf_s(look, sizeof(look), _TRUNCATE, "%u/%u", (unsigned)e.want, (unsigned)e.is); else strcpy_s(look, sizeof(look), "-");
    if (e.keyValid) _snprintf_s(st, sizeof(st), _TRUNCATE, "%d", e.stored); else strcpy_s(st, sizeof(st), "- (no key)");
    if (e.sf.senses >= 0) _snprintf_s(sn, sizeof(sn), _TRUNCATE, "%d", e.sf.senses); else strcpy_s(sn, sizeof(sn), "-");
    if (e.sf.smOn) _snprintf_s(stun, sizeof(stun), _TRUNCATE, "mode %02X", (unsigned)(e.sf.stunModeId & 0xFFF));
    else if (e.stunTask) {
        if (e.sf.fltMax) strcpy_s(stun, sizeof(stun), "task (no limit)");
        else _snprintf_s(stun, sizeof(stun), _TRUNCATE, "%.1f s task", e.stunSecs);
    } else strcpy_s(stun, sizeof(stun), "-");
    char extra[48] = "";
    if (e.dying) strcpy_s(extra, sizeof(extra), " | DYING");
    else if (e.allyT > 0.0f) _snprintf_s(extra, sizeof(extra), _TRUNCATE, " | allied %.0f s", e.allyT);
    _snprintf_s(buf, cap, _TRUNCATE, "Saberlized %u | AI %s | Look %s | Stored %s | Sensors %s | Stun %s%s%s", (unsigned)e.b695, mb, look,
                st, sn, stun, e.b697 ? " | held (697)" : "", extra);
}

int GPEnemyWarningText(const GPEnemy& e, char* buf, size_t cap) {
    if (!cap) return 0;
    buf[0] = 0;
    if (!e.hasBody || !e.isEnemy || !e.modeOk) { strcpy_s(buf, cap, "(no body: nothing to compare)"); return 0; }
    if (e.xfOk && e.is && !e.b695) { strcpy_s(buf, cap, "looks Saberlized but the flag (695) is off: Make dormant"); return 1; }
    if (e.b695 && (e.mode == kModeInactive || e.mode == kModeDormant) && !e.b694 && !e.b697) {
        strcpy_s(buf, cap, "flag (695) on: the engine transforms it next update (-> 20 -> 4C)");
        return 1;
    }
    if (e.mode == kModeXform) { strcpy_s(buf, cap, "(transforming: 4C once the look has played)"); return 0; }
    char pb[160];
    DWORD next = 0xFFFFFFFF;
    if (GPEnemyPredictAfter(e, e.mode, false, pb, sizeof(pb), &next) == GPPRED_MOVES && next != 0xFFFFFFFF) {
        char nb[48];
        _snprintf_s(buf, cap, _TRUNCATE, "the engine returns to %s next update (%s)", GPEnemyModeName(e.ref.cVt, next, nb, sizeof(nb)), pb);
        return 1;
    }
    strcpy_s(buf, cap, "(state consistent)");
    return 0;
}

// ============================================================================================
// Actions rows (spec 2.1 / 5.2): col 0 primary 150*s, col 1 secondary 110*s, col 2 tier, col 3 params + one line
// ============================================================================================
static bool g_eSticky = false;   // Make dormant: also d4 bit0 (session only)
static float g_stunSecs = 0.0f;  // Stun seconds (0 = engine / class default), session only
static bool g_stunBlind = true;  // Stun task route: flash-path blind too

static void RowExpl(const ImVec4& col, const char* text, const char* tip) {
    ImGui::TextColored(col, "%s", text);
    if (tip && tip[0] && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
}

// "Take off (B1): damage reaction ..." -> "Take off (B1)"; "1F via vt[22] ..." -> "Mode 1F"
static void EntryShort(const GPEnemyEntryView& v, char* out, size_t cap) {
    const char* s = v.label ? v.label : "";
    size_t n = 0;
    while (s[n] && s[n] != ':' && strncmp(s + n, " via ", 5) != 0 && n < 22 && n + 1 < cap) { out[n] = s[n]; n++; }
    out[n] = 0;
    if (n < 4 || !strncmp(out, "mode_", 5)) _snprintf_s(out, cap, _TRUNCATE, "Mode %02X", (unsigned)(v.mode & 0xFFF));
}

static const char* EntryKindText(int k) {
    switch (k) {
    case GPENT_ONDAMAGE: return "damage path OnDamage vt[10]";
    case GPENT_VT19: return "damage reaction vt[19]";
    case GPENT_VT22: return "hit reaction vt[22] (INFERRED)";
    case GPENT_VT61: return "gamescript op 0x85 setter vt[61]";
    case GPENT_MSG: return "message case";
    }
    return "?";
}

int GPEnemyDrawActionRows(const GPEnemySnap& snap, const GPLock* lk) {
    if (!snap.selOk) return 0;
    const GPEnemy& e = snap.sel;
    const float w0 = ColW(150.0f), w1 = ColW(110.0f);
    const char* opsWhy = OpsWhy(snap);
    const char* bodyWhy = BodyWhy(e, opsWhy);
    int rows = 0;
    ImGui::PushID("esec");

    // 1. Saberlize (engine): the Saberlizer hit's own call SetWeaponised(1) (0x5B2559), its own gates (0x5B251F..0x5B2549)
    char wWhy[112] = "";
    if (bodyWhy[0]) strcpy_s(wWhy, sizeof(wWhy), bodyWhy);
    else if (!(e.ctrlBC & 0x1000)) strcpy_s(wWhy, sizeof(wWhy), "not Saberlizable (ctrl+0xBC bit 0x1000 clear)");
    else if (!e.rowScanOk) strcpy_s(wWhy, sizeof(wWhy), "chrctr scan ids are not 0x4220xxxx (would become unscannable)");
    else if (e.b695) strcpy_s(wWhy, sizeof(wWhy), "already Saberlized (695 = 1)");
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    rows++;
    if (GPOpButton("Saberlize###eweap", wWhy, w0)) GPQueueEnemy(e.ref, EOP_WEAPONISE, 0, 0.0f);
    const char* flagNote = e.hasBody && e.isEnemy ? GPEnemyFlagNote(e) : "";
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("SetWeaponised(1) exactly as the Saberlizer hit (0x5B2559; no mode gate). The engine then derives\n"
                                                  "the rest from flag 695: 4B -> 20 Transform (look, stored 1, event 0x1C) -> 4C, senses on.\n"
                                                  "Skipped: event 0x6005001B (no listeners in the 5 maps) and the attacker+0x420 write.%s%s", flagNote[0] ? "\nNote: " : "", flagNote);
    ImGui::TableSetColumnIndex(2);
    GPTierTag(GPTIER_ENGINE);
    ImGui::TableSetColumnIndex(3);
    RowExpl(wWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), flagNote[0] ? "SetWeaponised(1); this mode never reads flag 695" : "SetWeaponised(1), the Saberlizer hit's own call", wWhy[0] ? wWhy : flagNote);

    // 2. Make dormant (replay): the engine's only live un-Saberlize chain (Shredder / Toaster "go home")
    char dBuf[160];
    bool dConfirm = false;
    const char* dWhy = opsWhy[0] ? opsWhy : GPEnemyDormantWhy(e, dBuf, sizeof(dBuf), &dConfirm);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    rows++;
    if (GPConfirmButton("Make dormant", dWhy, EOP_DORMANT, e.ref.t, dConfirm, w0))
        GPQueueEnemy(e.ref, EOP_DORMANT, (g_eSticky ? GPDORM_STICKY : 0) | (dConfirm ? GPDORM_CONFIRMED : 0), 0.0f);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The engine never un-Saberlizes except Shredder / Toaster going home; this replays that chain for any class:\n"
                          "hoppers and flyers land, Move stops (0x5731CA), want = 0 (0x5732F0), TransformBack through the Transform\n"
                          "motor function, drive tasks deleted, SetWeaponised(0) + stored 0, then the controller route: %s.%s",
                          GPEnemyRouteText(e), dConfirm ? "\nForced 4B: two clicks." : "");
    ImGui::TableSetColumnIndex(2);
    GPTierTag(GPTIER_REPLAY);
    ImGui::TableSetColumnIndex(3);
    ImGui::Checkbox("sticky###esticky", &g_eSticky);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Placed triggers only: also sets d4 bit0 so it respawns dormant (until the level reloads).");
    ImGui::SameLine();
    RowExpl(dWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), "engine \"go home\" chain, any class", dWhy);

    // 3. Freeze AI / Unfreeze (engine): hold flag 697 = gamescript ops 0x62 / 0x63
    const char* holdNote = e.hasBody && e.isEnemy ? GPEnemyHoldNote(e) : "";
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    rows++;
    if (GPOpButton("Freeze AI###ehold", bodyWhy, w0)) GPQueueEnemy(e.ref, EOP_HOLD, 1, 0.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes h+0x697 like gamescript op 0x62 (0x40973C).%s%s", holdNote[0] ? "\n" : "", holdNote);
    ImGui::TableSetColumnIndex(1);
    if (GPOpButton("Unfreeze###eunhold", bodyWhy, w1)) GPQueueEnemy(e.ref, EOP_HOLD, 0, 0.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clears h+0x697 like op 0x63 (0x4097CC); the base Hold update 0x5B0D20 then goes to 4C (Saberlized) or 4B.");
    ImGui::TableSetColumnIndex(2);
    GPTierTag(GPTIER_ENGINE);
    ImGui::TableSetColumnIndex(3);
    char hl[160];
    _snprintf_s(hl, sizeof(hl), _TRUNCATE, "hold flag 697 = %u (gamescript op 0x62 / 0x63)%s%s", (unsigned)e.b697, holdNote[0] ? "; " : "", holdNote);
    RowExpl(bodyWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), hl, bodyWhy);

    // 4. Stun / Unstun (engine): the class's own stun route (gpig_stuntab.h)
    {
        const GPStunFacts& f = e.sf;
        const bool stunOk = GPFeatureOk(GF_ENEMY_STUN);
        const bool modeRoute = f.route == GPSTUN_ROUTE_MODE;
        bool sConf = false, uConf = false;
        const char* sCw = "";
        const char* uCw = "";
        const char* sWhy = !stunOk ? GPFeatureWhy(GF_ENEMY_STUN) : bodyWhy[0] ? bodyWhy : GPEnemyStunWhy(e, &sConf, &sCw);
        const char* uWhy = !stunOk ? GPFeatureWhy(GF_ENEMY_STUN) : bodyWhy[0] ? bodyWhy : GPEnemyUnstunWhy(e, &uConf, &uCw);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        rows++;
        const int sIa = (sConf ? GPSTUN_CONFIRMED : 0) | (g_stunBlind ? GPSTUN_BLIND : 0);
        if (GPConfirmButton("Stun", sWhy, EOP_STUN, e.ref.t, sConf, w0)) GPQueueEnemy(e.ref, EOP_STUN, sIa, g_stunSecs);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (modeRoute)
                ImGui::SetTooltip("vt[8](%02X) like a Mooch hit (OnDamage 0x578BD0 -> 0x578C30), then op 0x85's setter vt[61](1, N) and the\n"
                                  "enter's task refresh; senses off until the device returns to 4C by itself.%s%s",
                                  (unsigned)(f.stunModeId & 0xFFF), sConf ? "\nTwo clicks: " : "", sConf ? sCw : "");
            else {
                char rdw[220];
                GPEnemyStunReadText(e, rdw, sizeof(rdw)); // v9.5 F13: what the current mode's code does with the task (generated)
                ImGui::SetTooltip("Stun task (0x42F980) + the class stun reaction ctrl vt[21] (%s; source = your character, as from a hit)\n"
                                  "+ the flash-path blind: the damage stun 0x5B2875, plus aw+0xC like the flash 0x5B1D57.\n"
                                  "Each mode decides whether it honours the stun task: %s.\n"
                                  "The Action log reports what the mode did (took it / ignored it / consumed it) after about %d ticks.%s%s",
                                  GPEnemyStunReactName(e), rdw, 6, sConf ? "\nTwo clicks: " : "", sConf ? sCw : "");
            }
        }
        ImGui::TableSetColumnIndex(1);
        const int uIa = uConf ? GPSTUN_CONFIRMED : 0;
        if (GPConfirmButton("Unstun", uWhy, EOP_UNSTUN, e.ref.t, uConf, w1)) GPQueueEnemy(e.ref, EOP_UNSTUN, uIa, 0.0f);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            if (f.smOn && f.modeFeat)
                ImGui::SetTooltip("op 0x85(1, 0): the device leaves %02X itself (0x576F3D): message 0x11A, senses on; the pose ends now (0x40CC40).%s%s",
                                  (unsigned)(f.stunModeId & 0xFFF), uConf ? "\nTwo clicks: " : "", uConf ? uCw : "");
            else
                ImGui::SetTooltip("%s; lowers the blind by " GPIG_NAME "'s share only (an engine blind stays).%s%s",
                                  f.endMsg ? "The class's own end-stun message (its case calls 0x40CC40; Dish 0x11 also raises the shield)"
                                           : "0x40CC40 (= gamescript op 0xB7)", uConf ? "\nTwo clicks: " : "", uConf ? uCw : "");
        }
        ImGui::TableSetColumnIndex(2);
        GPTierTag(GPTIER_ENGINE);
        ImGui::TableSetColumnIndex(3);
        ImGui::SetNextItemWidth(ColW(90.0f));
        const float def = modeRoute ? f.engDur : e.stunDefault;
        char fmt[32];
        _snprintf_s(fmt, sizeof(fmt), _TRUNCATE, g_stunSecs <= 0.0f ? "def %.1f s" : "%%.1f s", def > 0.0f ? def : e.stunDefault);
        ImGui::SliderFloat("###estuns", &g_stunSecs, 0.0f, 60.0f, fmt);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("0 = the engine's own time: stun mode = trigger vt[21] (Security d14 / turret row+0x30), as the Mooch hit uses;\n"
                              "task route = chrctr row+0x24%s. Ctrl+click to type.", e.msensorDur ? " (MotionSensor: trig+0x20 when > 0)" : "");
        ImGui::SameLine();
        ImGui::BeginDisabled(modeRoute);
        ImGui::Checkbox("Blind###estunblind", &g_stunBlind);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Task route: also block vision / sense types 1, 3..6 for the stun time (flash-path blind aw+0xC, 0x5B1D57;\n"
                              "gate 0x5398B0). " GPIG_NAME " extension: the engine flash writes at most 5 s. The stun mode turns the senses off itself.");
        ImGui::SameLine();
        char sl[160];
        if (!f.ok) strcpy_s(sl, sizeof(sl), "stun facts unreadable");
        else if (modeRoute) _snprintf_s(sl, sizeof(sl), _TRUNCATE, "mode %02X = the Mooch hit; senses off", (unsigned)(f.stunModeId & 0xFFF));
        else {
            // v9.5 F13: the current mode's own code vs the stun task (generated kGPSReads), not "stun ok"
            char mn[64], rd[96] = "";
            GPEnemyModeName(e.ref.cVt, e.mode, mn, sizeof(mn));
            if (f.rdTabOk && f.rdRow < 0 && f.rdReader) _snprintf_s(rd, sizeof(rd), _TRUNCATE, "; %s hands over to a mode that reads it", mn);
            else if (f.rdTabOk && f.rdRow < 0) _snprintf_s(rd, sizeof(rd), _TRUNCATE, "; %s ignores the stun task (engine behaviour)", mn);
            else if (f.rdTabOk && f.rdWhen == GPRDW_PRESENT && f.rdTo) _snprintf_s(rd, sizeof(rd), _TRUNCATE, "; %s reads it (-> %02X)", mn, (unsigned)(f.rdTo & 0xFFF));
            _snprintf_s(sl, sizeof(sl), _TRUNCATE, "task + reaction%s%s%s", e.fnStun >= 0 ? "" : "; no Stunned function: Really?",
                        f.smRow >= 0 ? "; stun mode not used (Details)" : "", rd);
        }
        RowExpl(sWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), sl, sWhy[0] ? sWhy : f.noModeWhy);

        // v9.5 F13: Force stun = the override for a mode that ignores the stun task: the class's own Stunned mode entered directly
        // (vt[8], + the stun task where that mode waits for it). Always two clicks; the row exists only where the generated tables
        // (gpig_stuntab.h) name a Stunned mode for this controller.
        if (GPEnemyForceStunMode(e)) {
            const char* fcw = "";
            const char* fWhy = GPEnemyForceStunWhy(e, &fcw);
            char fn[64], fl[200];
            GPEnemyModeName(e.ref.cVt, e.sf.forceMode, fn, sizeof(fn));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            rows++;
            if (GPConfirmButton("Force stun", fWhy, kKeyForceStun, e.ref.t, true, w0)) GPQueueEnemy(e.ref, EOP_FORCE_STUN, GPSTUN_CONFIRMED, g_stunSecs);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%sSwitches the controller into its own Stunned mode %s through vt[8], the same switch as its Modes row%s.\n"
                                  "Use it when the current mode ignores the stun task (the Stun row reports that).\nTwo clicks: %s", fWhy, fWhy[0] ? "\n\n" : "", fn,
                                  e.sf.forceKind == GPFS_TASKMODE ? ", after creating the stun task (that mode's update keeps it while the task exists)" : "", fcw);
            ImGui::TableSetColumnIndex(2);
            GPTierTag(GPTIER_RAW);
            ImGui::TableSetColumnIndex(3);
            _snprintf_s(fl, sizeof(fl), _TRUNCATE, "override: vt[8](%s)%s", fn, e.sf.forceKind == GPFS_TASKMODE ? " + the stun task" : "");
            RowExpl(fWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), fl, fWhy[0] ? fWhy : fcw);
        }
    }

    // 5. Ally / Un-ally (replay / engine): NanoHacker tail 0x5B26E1..0x5B270D / vt[43](0, 0) as at 0x5B2277
    const char* uaWhy = bodyWhy[0] ? bodyWhy : !(e.allyT > 0.0f) ? "not allied (SetAllied(0) on a never-allied enemy restores garbage)" : "";
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    rows++;
    if (GPOpButton("Ally###eally", bodyWhy, w0)) GPQueueEnemy(e.ref, EOP_ALLY, 0, 0.0f);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Replays the NanoHacker tail (0x5B26E1..0x5B270D): SetAllied(1, chrctr ally seconds) through the class vtable,\n"
                          "then SetWeaponised(1) if ctrl+0xBC != 0. Again = refreshes the timer.");
    ImGui::TableSetColumnIndex(1);
    if (GPOpButton("Un-ally###eunally", uaWhy, w1)) GPQueueEnemy(e.ref, EOP_UNALLY, 0, 0.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("vt[43](0, 0), the engine's own un-ally (as at 0x5B2277).");
    ImGui::TableSetColumnIndex(2);
    GPTierTag(GPTIER_REPLAY);
    ImGui::TableSetColumnIndex(3);
    char al[96];
    if (e.allyT > 0.0f) _snprintf_s(al, sizeof(al), _TRUNCATE, "NanoHacker effect: allied, %.0f s left", e.allyT);
    else strcpy_s(al, sizeof(al), "NanoHacker effect: fights on your side");
    RowExpl(bodyWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), al, bodyWhy);

    // 6. Kill (engine): Death task 0x40CB50(h+0x4C0, 1) = the HP-zero path 0x539152
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    rows++;
    if (GPConfirmButton("Kill", bodyWhy, EOP_KILL, e.ref.t, true, w0)) GPQueueEnemy(e.ref, EOP_KILL, 0, 0.0f);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Death task (0x40CB50, the HP-zero path 0x539152): the engine's own death; death links fire, stores 2.\n"
                                                  "Click twice. Despawn is the Messages row 0x21 (0x79 is undone at once: the engine respawns it);\n"
                                                  "both skip the death outputs.");
    ImGui::TableSetColumnIndex(2);
    GPTierTag(GPTIER_ENGINE);
    ImGui::TableSetColumnIndex(3);
    RowExpl(bodyWhy[0] ? kDim : kWarn, "Death task as at HP 0; death links fire, stores 2: Really?", bodyWhy);

    // 7. generated engine entries of this controller (kGPMEntries; the row set is fixed per controller)
    GPEnemyEntryView ents[16];
    const int ne = GPEnemyEntriesOf(e, ents, 16);
    WORD msgDone[16];
    int nMsgDone = 0;
    for (int i = 0; i < ne; i++) {
        const GPEnemyEntryView& v = ents[i];
        if (v.kind == GPENT_ONDAMAGE && e.sf.smRow >= 0 && v.mode == e.sf.stunModeId) continue; // = the Stun row (Mooch hit)
        char nm[40], expl[220];
        ImGui::PushID(i);
        if (v.kind == GPENT_MSG) { // the engine reaches the mode through a message case: send that message (Messages path)
            bool dup = false;
            for (int k = 0; k < nMsgDone; k++) if (msgDone[k] == v.msg) dup = true;
            if (dup) { ImGui::PopID(); continue; }
            msgDone[nMsgDone++] = v.msg;
            size_t n = 0;
            expl[0] = 0;
            for (int k = i; k < ne; k++) {
                if (ents[k].kind != GPENT_MSG || ents[k].msg != v.msg) continue;
                const int w = _snprintf_s(expl + n, sizeof(expl) - n, _TRUNCATE, "%s%s", n ? "; " : "", ents[k].label);
                if (w > 0) n += (size_t)w;
            }
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            rows++;
            _snprintf_s(nm, sizeof(nm), _TRUNCATE, "Message %02X", (unsigned)v.msg);
            GPObjDrawSendButton(lk, 0x41080000u | v.msg, nm, w0);
            ImGui::TableSetColumnIndex(2);
            GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            RowExpl(ImGui::GetStyleColorVec4(ImGuiCol_Text), expl, "Generated engine entry (gpig_modetab.h): the class's message case switches the mode itself.");
        } else if (v.kind == GPENT_VT61) { // op 0x85 setter: Disable = op 0x85(0), Enable = op 0x85(1, 0)
            const bool feat = GPFeatureOk(GF_ENEMY_STUN_MODE);
            const bool inMode = e.mode == v.mode;
            const bool powerKnown = e.sf.smRow >= 0; // the live byte (StunFactsOf reads ctrl+gateOff in every mode)
            const BYTE power = powerKnown ? e.sf.power : 1;
            GPEnemyModeView mv;
            memset(&mv, 0, sizeof(mv));
            if (v.modeIdx >= 0) GPEnemyModeViewOf(e, v.modeIdx, &mv);
            const char* offWhy = !feat ? GPFeatureWhy(GF_ENEMY_STUN_MODE) : bodyWhy[0] ? bodyWhy : v.modeIdx < 0 ? "mode not registered on this controller"
                                 : inMode ? (power ? "" : "already off (power +0x109 = 0)") : (mv.why ? mv.why : "");
            const bool conf = !inMode && mv.confirm;
            // fix step (review): the setter 0x576EB0 has no mode test, so only the provable no-op is refused (power already
            // on outside the mode). Power 0 outside the mode is a real level-script state (StunGate): Enable re-arms it.
            const char* onWhy = !feat ? GPFeatureWhy(GF_ENEMY_STUN_MODE) : bodyWhy[0] ? bodyWhy
                                : (!inMode && powerKnown && power) ? "already on (power +0x109 = 1) outside that mode: nothing to switch on" : "";
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            rows++;
            _snprintf_s(nm, sizeof(nm), _TRUNCATE, "Disable (%02X)", (unsigned)(v.mode & 0xFFF));
            if (GPConfirmButton(nm, offWhy, kKeyDevOff, e.ref.t, conf, w0)) GPQueueEnemy(e.ref, EOP_DEVICE_POWER, conf ? 2 : 0, 0.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Gamescript op 0x85(0) = ctrl vt[61] 0x%06X: power +0x109 = 0 and vt[8](%02X) (0x576EB7..0x576EC8): the device\n"
                                  "goes to its Hit/Stunned mode and stays there (senses off) until Enable.%s%s", (unsigned)v.fn, (unsigned)(v.mode & 0xFFF),
                                  conf && mv.confirmWhy ? "\nTwo clicks: " : conf ? "\nTwo clicks." : "", conf && mv.confirmWhy ? mv.confirmWhy : "");
            ImGui::TableSetColumnIndex(1);
            if (GPConfirmButton("Enable", onWhy, kKeyDevOn, e.ref.t, false, w1)) GPQueueEnemy(e.ref, EOP_DEVICE_POWER, 1, 0.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%sGamescript op 0x85(1, 0) = ctrl vt[61]: power +0x109 = 1, timer +0x100 = 0 (0x576ECD; the engine's setter has\n"
                                  "no mode test). In %02X the mode's own update leaves to 4C this frame (message 0x11A, senses on); outside it,\n"
                                  "it re-arms the power byte so the next %02X (a Mooch hit) ends on its own timer again.", onWhy, onWhy[0] ? "\n" : "",
                                  (unsigned)(v.mode & 0xFFF), (unsigned)(v.mode & 0xFFF));
            ImGui::TableSetColumnIndex(2);
            GPTierTag(GPTIER_ENGINE);
            ImGui::TableSetColumnIndex(3);
            const unsigned m8 = (unsigned)(v.mode & 0xFFF);
            if (!powerKnown)
                _snprintf_s(expl, sizeof(expl), _TRUNCATE, "op 0x85 device power: ? (stun-mode table not matched)%s", inMode ? ", in the mode" : "");
            else if (inMode)
                _snprintf_s(expl, sizeof(expl), _TRUNCATE, "op 0x85 device power: %s", power ? "on, in the mode (Enable ends it now)"
                                                                                                : "OFF (+0x109 = 0): held in the mode until Enable");
            else if (power)
                _snprintf_s(expl, sizeof(expl), _TRUNCATE, "op 0x85 device power: on (not in %02X)", m8);
            else
                _snprintf_s(expl, sizeof(expl), _TRUNCATE, "op 0x85 device power: OFF (+0x109 = 0) outside %02X: a Mooch hit would hold it in %02X "
                            "(Enable re-arms)", m8, m8);
            RowExpl(powerKnown && !power && !inMode ? kWarn : offWhy[0] && onWhy[0] ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), expl, v.label);
        } else { // damage / hit reactions: their context (a hit) can't be built: the same vt[8] switch as the entry's site
            GPEnemyModeView mv;
            memset(&mv, 0, sizeof(mv));
            if (v.modeIdx >= 0) GPEnemyModeViewOf(e, v.modeIdx, &mv);
            const char* gate = !GPFeatureOk(GF_ENEMY_MODES) ? GPFeatureWhy(GF_ENEMY_MODES) : opsWhy;
            const char* why = gate[0] ? gate : v.modeIdx < 0 ? "mode not registered on this controller" : mv.why ? mv.why : "";
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            rows++;
            EntryShort(v, nm, sizeof(nm));
            if (GPConfirmButton(nm, why, 0x1000 + (int)(v.mode & 0xFFF), e.ref.t, mv.confirm, w0)) // same key as its Modes row
                GPQueueEnemy(e.ref, EOP_SETMODE, (int)v.mode, mv.confirm ? 1.0f : 0.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%sThe engine enters %02X from its %s 0x%06X (switch at 0x%06X). " GPIG_NAME " makes the same vt[8] switch\n"
                                  "without the hit, so the entry's own preconditions are not checked.%s\n%s", why, why[0] ? "\n" : "",
                                  (unsigned)(v.mode & 0xFFF), EntryKindText(v.kind), (unsigned)v.fn, (unsigned)v.site,
                                  v.inferred ? " (entry INFERRED)" : "", mv.tip);
            ImGui::TableSetColumnIndex(2);
            GPTierTag(GPTIER_REPLAY);
            ImGui::TableSetColumnIndex(3);
            char pb[120];
            GPEnemyPredictAfter(e, v.mode, true, pb, sizeof(pb));
            _snprintf_s(expl, sizeof(expl), _TRUNCATE, "%s; then %s", v.label ? v.label : "", pb);
            RowExpl(why[0] ? kDim : mv.confirm ? kWarn : ImGui::GetStyleColorVec4(ImGuiCol_Text), expl, why);
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    return rows;
}

// ============================================================================================
// Advanced > Controller modes (raw vt[8] switches, spec 2.2): generated safety tag + predicted engine follow-up
// ============================================================================================
void GPEnemyDrawRawModes(const GPEnemySnap& snap) {
    if (!snap.selOk) return;
    const GPEnemy& e = snap.sel;
    if (!e.hasBody || !e.isEnemy || !e.modeOk) return;
    char mb[48], hdr[160];
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Controller modes (%d)  now %s   694=%u 695=%u 697=%u###emodes", e.nModes,
                GPEnemyModeName(e.ref.cVt, e.mode, mb, sizeof(mb)), (unsigned)e.b694, (unsigned)e.b695, (unsigned)e.b697);
    if (!ImGui::TreeNode(hdr)) return;
    const bool modesOk = GPFeatureOk(GF_ENEMY_MODES);
    if (!modesOk) ImGui::TextColored(kBad, "Mode switching refused: %s", GPFeatureWhy(GF_ENEMY_MODES));
    ImGui::TextColored(kDim, "Raw ctrl vt[8] switch (old exit, new enter). Follower modes are re-derived from 694/695/697 by the base updates.");
    const char* opsWhy = OpsWhy(snap);
    const char* gate = !modesOk ? GPFeatureWhy(GF_ENEMY_MODES) : opsWhy;
    if (ImGui::BeginTable("##emodet", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("mode", ImGuiTableColumnFlags_WidthFixed, ColW(150.0f));
        ImGui::TableSetupColumn("id", ImGuiTableColumnFlags_WidthFixed, ColW(70.0f));
        ImGui::TableSetupColumn("safety", ImGuiTableColumnFlags_WidthFixed, ColW(56.0f));
        ImGui::TableSetupColumn("then", ImGuiTableColumnFlags_WidthStretch);
        for (int i = 0; i < e.nModes; i++) {
            GPEnemyModeView v;
            GPEnemyModeViewOf(e, i, &v);
            const char* why = gate[0] ? gate : v.why ? v.why : "";
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            // fa = 1: confirmed (the TICK re-derives the two-click rule from live memory and refuses fa = 0)
            if (GPConfirmButton(v.name, why, 0x1000 + (int)(v.id & 0xFFF), e.ref.t, v.confirm, ColW(150.0f)))
                GPQueueEnemy(e.ref, EOP_SETMODE, (int)v.id, v.confirm ? 1.0f : 0.0f);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s%s%s%s%s%s%s%s%s", why, why[0] ? "\n\n" : "", v.confirmWhy ? "Two clicks: " : "", v.confirmWhy ? v.confirmWhy : "",
                                  v.confirmWhy ? "\n" : "", v.tip, v.tags[0] ? "\nTags: " : "", v.tags,
                                  v.confirm && v.cat != GPMCAT_CONFIRM && !v.confirmWhy ? "\nLeaving the current mode has side effects: two clicks." : "");
            ImGui::TableSetColumnIndex(1);
            if (v.current) ImGui::TextColored(kGood, "%02X now", (unsigned)(v.id & 0xFFF));
            else ImGui::Text("%02X%s", (unsigned)(v.id & 0xFFF), v.redirect ? " via 4C" : "");
            ImGui::TableSetColumnIndex(2);
            switch (v.cat) { // the generated safety category (raw rows keep it: not all two-click, spec verdict 2)
            case GPMCAT_FREE: ImGui::TextColored(kDim, "free"); break;
            case GPMCAT_STICKY: ImGui::TextColored(kAlly, "sticky"); break;
            case GPMCAT_CONFIRM: ImGui::TextColored(kWarn, "confirm"); break;
            default: ImGui::TextColored(kBad, "blocked"); break;
            }
            ImGui::TableSetColumnIndex(3);
            char pb[160];
            const int pk = GPEnemyPredictAfter(e, v.redirect ? kModeActive : v.id, !v.current, pb, sizeof(pb));
            ImGui::TextColored(pk == GPPRED_MOVES ? kWarn : pk == GPPRED_UNKNOWN ? kDim : ImGui::GetStyleColorVec4(ImGuiCol_Text), "%s", pb);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Predicted from the live flags 694 / 695 / 697 and the Transform look (spec 5.3); the Action log shows the\n"
                                  "observed mode at +1 and +10 ticks after a switch.%s", pk == GPPRED_MOVES ? "\nThe engine undoes this switch: for the whole state change use Actions." : "");
        }
        ImGui::EndTable();
    }
    ImGui::TreePop();
}

// ============================================================================================
// Advanced > Fields: size-checked pokes with no engine message, mode or d-slot
// ============================================================================================
void GPEnemyDrawFields(const GPEnemySnap& snap) {
    if (!snap.selOk) return;
    const GPEnemy& e = snap.sel;
    if (!(e.eggOk || e.blenderOk || e.coffeeOk || e.ironOk)) return;
    if (!ImGui::TreeNode("Fields (size-checked; no engine message or mode)###efields")) return;
    const char* bodyWhy = BodyWhy(e, OpsWhy(snap));
    if (e.eggOk) {
        ImGui::Text("EggFan walk ctrl+0xF8 = %u", e.eggWalk);
        ImGui::SameLine();
        if (GPOpButton("Walk / chase###eeggw1", bodyWhy)) GPQueueEnemy(e.ref, EOP_EGG_WALK, 1, 0.0f);
        ImGui::SameLine();
        if (GPOpButton("Stationary###eeggw0", bodyWhy)) GPQueueEnemy(e.ref, EOP_EGG_WALK, 0, 0.0f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("ctrl+0xF8 (controller 0x70E224, size 0xFC). Takes effect at the next Active update; a chase in progress continues.");
    }
    if (e.blenderOk) {
        const char* bWhy = bodyWhy[0] ? bodyWhy : !e.rowScanOk ? "chrctr scan ids not 0x4220xxxx" : "";
        ImGui::Text("Food Processor live liquid");
        ImGui::SameLine();
        if (GPOpButton("Oil###eliq0", bWhy)) GPQueueEnemy(e.ref, EOP_BLENDER_LIVE, 0, 0.0f);
        ImGui::SameLine();
        if (GPOpButton("Radioactive###eliq1", bWhy)) GPQueueEnemy(e.ref, EOP_BLENDER_LIVE, 1, 0.0f);
        ImGui::SameLine();
        if (GPOpButton("Glue###eliq2", bWhy)) GPQueueEnemy(e.ref, EOP_BLENDER_LIVE, 2, 0.0f);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Composite: d6 + h+0x69C (handler size 0x6A0) + texture 0x552910 + scan refresh. Attacks and puddles keep the\n"
                              "old liquid until a respawn; d6 alone (Data editor) only applies on respawn. \"Regular\" = Make dormant.");
        ImGui::TextColored(kDim, "Superseded by Experimental 'Respawn as' if that test passes (v9.3b test item 11); removed after it.");
    }
    if (e.coffeeOk) {
        ImGui::Text("Coffee Maker arm h+0x69C = %u", e.coffeeArm);
        ImGui::SameLine();
        if (GPOpButton("Arm broken###ecof1", bodyWhy)) GPQueueEnemy(e.ref, EOP_COFFEE_ARM, 1, 0.0f);
        ImGui::SameLine();
        if (GPOpButton("Arm intact###ecof0", bodyWhy)) GPQueueEnemy(e.ref, EOP_COFFEE_ARM, 0, 0.0f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("h+0x69C (handler size 0x6A0): only the attack gate changes; the arm mesh does not (experimental).");
    }
    if (e.ironOk) {
        ImGui::Text("Steam Iron ctrl+0xF5 = %u", e.ironF5);
        ImGui::SameLine();
        if (GPOpButton("1###eiron1", bodyWhy)) GPQueueEnemy(e.ref, EOP_IRON_F5, 1, 0.0f);
        ImGui::SameLine();
        if (GPOpButton("0###eiron0", bodyWhy)) GPQueueEnemy(e.ref, EOP_IRON_F5, 0, 0.0f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("ctrl+0xF5 (controller size 0x104): set from d6 at spawn; forces 0.8 at 0x56C0B0. Meaning unknown (experimental).");
    }
    ImGui::TreePop();
}

// ============================================================================================
// Details: the enemy readout (one place: v1.5 removed the duplicates), the stun facts, the motor functions
// ============================================================================================
static void DrawStunFacts(const GPEnemy& e) {
    const GPStunFacts& f = e.sf;
    if (!f.ok) { ImGui::TextColored(kWarn, "Stun facts unreadable (controller not in the tables)."); return; }
    if (f.route == GPSTUN_ROUTE_MODE) {
        ImGui::TextColored(kGood, "Route: controller mode %02X Hit/Stunned, the same switch as a Mooch hit (0x578C30)", (unsigned)(f.stunModeId & 0xFFF));
        ImGui::TextColored(kDim, "Enter: senses off, link message 0xC2, stun pose (time - 1.2 s). After the time: back to 4C, message 0x11A, senses on.");
    } else {
        ImGui::Text("Route: stun task + class reaction (%s) + flash-path blind", GPEnemyStunReactName(e));
        if (f.smRow >= 0) ImGui::TextColored(kWarn, "Stun mode %02X not used: %s", (unsigned)(f.stunModeId & 0xFFF), f.noModeWhy);
    }
    if (f.smRow >= 0)
        ImGui::Text("Stun mode %02X: %s; timer +0x100 %.1f s, power +0x109 %u, engine time %s%.1f s", (unsigned)(f.stunModeId & 0xFFF),
                    f.smOn ? "ACTIVE" : "not active", f.smTimer, f.power, f.engDurKnown ? "" : "? ", f.engDur);
    if (f.awOk) {
        ImGui::Text("Senses: %d, vision %s, blind aw+0xC %.1f s", f.senses, f.vision == 1 ? "on" : f.vision == 0 ? "OFF" : "n/a", f.blind);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Count = aw+0x3C (0x539D70 loops them). The per-sense on/off flag is not located yet (only vision is read).");
        if (f.ownBlind > 0.0f) { ImGui::SameLine(); ImGui::TextColored(kDim, "(" GPIG_NAME " share %.1f s)", f.ownBlind); }
    } else {
        ImGui::TextColored(kDim, "Senses: awareness h+0x648 not recognised (no blind)");
    }
    if (e.motorOk) {
        if (e.fnStun >= 0) {
            const GPEnemyFn& fn = e.fns[e.fnStun];
            ImGui::Text("Stunned function: %s (prio %u); a re-stun %s", GPEnemyFnName(fn), fn.prio,
                        e.stunRetrig ? "restarts it" : "keeps the running pose (+0x39 = 0, 0x4D5286)");
        } else {
            ImGui::TextColored(kWarn, "No Stunned function: no stun pose; " GPIG_NAME " deletes its own task after the time.");
        }
        if (e.stunTask) {
            char ts[48];
            if (f.fltMax) strcpy_s(ts, sizeof(ts), "FLT_MAX (level message / knock-out)");
            else _snprintf_s(ts, sizeof(ts), _TRUNCATE, "%.1f s", e.stunSecs);
            ImGui::Text("Stun task: %s (elapsed %.1f)%s%s", ts, e.stunElapsed, e.stunned ? "   STUNNED (owns resource 1)" : "",
                        f.watch ? "   " GPIG_NAME " expiry pending" : "");
        } else {
            ImGui::TextColored(kDim, "Stun task: none%s", e.stunned ? "   (Stunned still owns resource 1)" : "");
        }
    }
    {   // v9.5 F13: the current mode's own code vs the stun task (generated kGPSReads) and the class's Stunned mode (Force stun)
        char rdw[220], sm[64];
        GPEnemyStunReadText(e, rdw, sizeof(rdw));
        ImGui::TextColored(f.rdTabOk && f.rdRow < 0 && !f.rdReader ? kWarn : kDim, "Stun task vs the current mode: %s", rdw);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Static (gpig_stuntab.h kGPSReads): the mode implementation and the tail calls into other mode implementations. The controller-level\n"
                              "code and the Stunned motor function are not covered; the Action log reports what the mode actually did after about 6 ticks.");
        if (f.forceMode) {
            GPEnemyModeName(e.ref.cVt, f.forceMode, sm, sizeof(sm));
            ImGui::TextColored(kDim, "Class Stunned mode: %s (Force stun enters it directly)", sm);
        } else {
            ImGui::TextColored(kDim, "Class Stunned mode: none in the generated tables (no Force stun row)");
        }
    }
    if (f.smRow >= 0 && !f.w695) ImGui::TextColored(kWarn, "Dormant: the stun mode is only used on a Saberlized device (0x578BFF): task route.");
    if (f.koMode) ImGui::TextColored(kWarn, "Knocked out (mode 31 made a FLT_MAX stun, 0x56A2B0): leave 31 with Controller modes (it unstuns after the switch).");
    if (f.restunMode) ImGui::TextColored(kWarn, "Mode 31 re-creates a FLT_MAX stun every update (0x54A599).");
    if (f.attackSite)
        ImGui::TextColored(kWarn, "This mode spawns its attack (0x%06X) without reading the stun task or the senses: it keeps attacking while stunned (engine behaviour, INFERRED).", (unsigned)f.attackSite);
    if (f.shieldLink)
        ImGui::TextColored(kDim, "Dish: the stun drops its linked OB_Shield %s%s (0x575A00)%s", f.shieldFltMax ? "with no time limit (trig+0x2C != 0)" : "for the stun time",
                           f.shieldOthers ? " only if the other linked dishes are down" : "", f.shieldOthers ? "; other dishes on that shield exist" : "");
    if (f.vt20Mode)
        ImGui::TextColored(kDim, "The engine's damage path refuses stuns in this mode (vt[20] test 0x%06X); only the flash stuns it here.", (unsigned)f.vt20Site);
    else if (f.vt20Fn)
        ImGui::TextColored(kDim, "Class damage-stun rule vt[20] 0x%06X (the damage path asks it; the flash path and " GPIG_NAME " do not).", (unsigned)f.vt20Fn);
    if (f.flashImmune) ImGui::TextColored(kDim, "Flash-immune (d4 bit3, 0x5B1CE5): the engine flash never blinds it; " GPIG_NAME "'s blind still applies.");
    if (e.allyT > 0.0f) ImGui::TextColored(kDim, "Allied: becoming allied deletes the stun task (0x5B1E8B); the ally timer keeps running.");
    ImGui::TextColored(kDim, "Damage: %s; B4 0x%X / while stunned B8 0x%X", e.ctrlB0 ? "stunnable by damage (B0), takes damage only while stunned (0x5B27E9)"
                                                                                : "not stunned by damage (B0 = 0)", e.ctrlB4, e.ctrlB8);
}

void GPEnemyDrawDetails(const GPEnemy& e, bool keyShown) { // keyShown: the object Details printed the persistence key line
    ImGui::PushID("edetail");
    if (ImGui::TreeNode("Enemy readout###edet")) {
        // Persistence facts (v9.1 review, kept for maintainers): Weaponise/Ally end in stored object state 1; Kill and the
        // EggFan kill-run modes (B1/B2/66, also reached through a larger d6 radius) end in 2; Make dormant stores 0. The
        // stored value is copied into the checkpoint snapshot (0x476FC0 -> [0x913878]+0x48) and from there into DATAn.
        ImGui::TextColored(e.hasBody && e.isEnemy ? kGood : kWarn, "%s", e.label);
        if (e.mods[0]) { ImGui::SameLine(); ImGui::TextColored(kWarn, "  %s", e.mods); }
        if (e.isDynamic) { ImGui::SameLine(); ImGui::TextColored(kDim, "[runtime-created]"); }
        if (e.hasBody && e.isEnemy) {
            char mb[64], pb[64];
            ImGui::Text("Controller %s (size 0x%X)   (the handler is in the object details above)", e.ctrlName ? e.ctrlName : "?", e.cSize);
            ImGui::TextColored(kDim, "Dormant route: %s", GPEnemyRouteText(e));
            ImGui::Text("Mode %s  (prev %s)   HP %.0f / %.0f", e.modeOk ? GPEnemyModeName(e.ref.cVt, e.mode, mb, sizeof(mb)) : "-",
                        e.modeOk ? GPEnemyModeName(e.ref.cVt, e.prevMode, pb, sizeof(pb)) : "-", e.hp, e.hpMax);
            ImGui::Text("Saberlized h+0x695 = %u   hold h+0x697 = %u   inactive latch h+0x694 = %u   transform want/is = %s%u/%u", e.b695, e.b697,
                        e.b694, e.xfOk ? "" : "(no task) ", e.want, e.is);
            if (e.motorOk) {
                ImGui::TextColored(PhaseColor(e.phase), "Animation: %s", e.phaseText);
                ImGui::TextColored(kDim, "Move task %s%.2f   Fly task %s (land %u)   Idle anim %s%08X   %s", e.moveTask ? "speed " : "none ",
                                   e.moveSpeed, e.flyTask ? "yes" : "no", e.flyLand, e.idleTask ? "0x" : "none ", e.idleTask ? e.idleAnim : 0,
                                   e.airborne ? "airborne" : "on ground/static");
            }
            ImGui::Text("ctrl+0xBC = 0x%X (Saberlizer bit 0x1000 %s)   ally timer %.1f s   item flags 0x%04X%s", e.ctrlBC,
                        (e.ctrlBC & 0x1000) ? "set" : "clear", e.allyT, e.itemFlags, e.dying ? "   DEATH TASK" : "");
        }
        static const char* const kScan[] = {"none", "plain (row+0x58)", "Saberlized (row+0x5C)", "Food Processor liquid", "other"};
        ImGui::Text("Scan id 0x%08X = %s   charId 0x%08X%s", e.scanId, kScan[e.scanKind < 5 ? e.scanKind : 4], e.charId,
                    e.rowOk ? "" : " (no chrctr row)");
        if (e.rowOk)
            ImGui::Text("chrctr: hack level %d, ally %.0f s, spawns Saberlized %d (XOR d4 bit0 = %u), scan ids %08X/%08X%s", e.rowHack,
                        e.rowAllySecs, e.rowSpawnWeap, e.d4 & 1, e.rowScanPlain, e.rowScanWeap, e.rowScanOk ? "" : "  (NOT 0x4220xxxx)");
        // fix step (review, design section 6 "persistence x2"): one persistence line per Details. The object Details line
        // (d3 = the MO_ key slot, named values for MO_) replaces this one whenever the object sections can draw.
        if (!keyShown) {
            if (e.keyValid) {
                static const char* const kStored[] = {"0 none", "1 SABERLIZED", "2 DEAD"};
                ImGui::TextColored(e.stored > 0 ? kWarn : kDim, "Stored object state (key 0x%08X): %s", e.key,
                                   (e.stored >= 0 && e.stored <= 2) ? kStored[e.stored] : "?");
            } else {
                ImGui::TextColored(kDim, "No persistence key (d3 0x%08X): states are not stored for this trigger", e.key);
            }
        }
        if (e.variant[0]) ImGui::Text("Variant: %s", e.variant);
        ImGui::TreePop();
    }
    if (e.hasBody && e.isEnemy && e.modeOk && ImGui::TreeNode("Stun (engine)###estund")) {
        DrawStunFacts(e);
        ImGui::TreePop();
    }
    if (e.motorOk) {
        char mh[64];
        _snprintf_s(mh, sizeof(mh), _TRUNCATE, "Motor functions (%d)###emotorfns", e.nFns);
        if (ImGui::TreeNode(mh)) {
            for (int i = 0; i < e.nFns; i++) {
                const GPEnemyFn& f = e.fns[i];
                char own[24] = "";
                size_t n = 0;
                for (int L = 0; L < 4; L++)
                    if (e.owner[L] == i) { const int w = _snprintf_s(own + n, sizeof(own) - n, _TRUNCATE, " [res%d]", L); if (w > 0) n += (size_t)w; }
                ImGui::BulletText("%s  prio %u  mode %02X  mask 0x%X%s", GPEnemyFnName(f), f.prio, f.mode == 0xFFFFFFFF ? 0xFFu : (unsigned)(f.mode & 0xFFF),
                                  f.mask, own);
            }
            ImGui::TreePop();
        }
    }
    ImGui::PopID();
}
