// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.7 (proxy v9.5, task "door"): the "Doorway" block of the Target tab.
// Data: the generated gpig_doortab.h (gen_doortab.py: 27 campaign maps; classes SEALED /
// FORGOTTEN / CUTSCENE_PROP / LEFTOVER / FACADE / NORMAL for every CO_Door, door-shaped OB_Static and door panel, their slab /
// panel / linker partners and the suggested fix as message rows).
//   * Key: map = [0x8FC8C4] (current map file hash), trigger = u16 t+0x134 (EDB record index): the same key as the Level logic
//     tables, so GF_LEVELLOGIC (LL_MapHashSet / LL_MapHashInit / LL_TrigIdxInit + the env-list walk sites) gates the readout.
//     Runtime clones (t+0xFC = 0) have no entry; every entry, partner and row also carries the class name the generator saw
//     and is refused when the live trigger has another class (stale table / patched level file).
//   * Read-only UI: everything here runs in the overlay frame (main thread) under SEH. Partners are found by record index in
//     one live-list walk per frame (the same walk as the Level logic readout); a click on a partner focuses it (GPLockSet).

//   * Rows are ordinary object actions: a click queues GPObjReq{OOP_SEND, a = 0x4108xxxx} through GPQueueObj with via = the
//     focused trigger (the Focus rule of gpig_core.cpp ObjLockRule: the target is the focus or a trigger its panel names, like
//     "Enable parent"). The TICK drain (gpig_objact.cpp) re-resolves the target, re-checks the hard gates from live memory, and
//     sends through the exact SendMessage 0x46D660 copy with the one-message-per-tick limiter. No engine call and no game write
//     happens in this file. Every row is two-click; "already disabled / enabled" is a hint, never a gate (the engine accepts
//     both messages again). Action keys 0xE0000.. (GPConfirmButton op = DW_KEY + row index) are this block's.
//   * No Settings row: the block exists while the focused trigger has an entry (nothing to configure); no new signature and no
//     new feature: GF_LEVELLOGIC (key) for the readout, GF_OBJ_MSGS for the rows.
// Static analysis only when written; not run in game.
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include "gpig_doortab.h" // generated (gen_doortab.py): include in THIS translation unit only
#include <stdio.h>
#include <string.h>

static_assert(kGPDTBuildTs == 0x4A27C5EFu, "gpig_doortab.h is for another exe build");
static_assert(kGPDTGenVer >= 1u, "gpig_doortab.h gen ver 1 needed: re-run gen_doortab.py");
static_assert(kGPDTMapHashVA == 0x008FC8C4u && kGPDTTrigIdxOff == 0x134u, "doorway runtime key changed");

static const DWORD kMapHash = 0x008FC8C4; // current map file hash (gpig_doortab.h kGPDTMapHashVA)
enum { DW_MAXIDX = 4096, DW_KEY = 0xE0000, DW_MAXROW = 8 }; // 0xE0000..0xEFFFF = this block's two-click keys

static const ImVec4 kWarn(1.0f, 0.82f, 0.30f, 1.0f), kBad(1.0f, 0.45f, 0.40f, 1.0f), kGood(0.45f, 1.0f, 0.45f, 1.0f),
    kDim(0.65f, 0.65f, 0.65f, 1.0f), kInfo(0.45f, 0.85f, 1.0f, 1.0f);

static inline WORD Rw(DWORD a) { return *(const volatile WORD*)a; }

// ============================================================================================
// presentation of the classes
// ============================================================================================
static ImVec4 ClassColor(int cls) {
    switch (cls) {
    case GPDC_SEALED: return ImVec4(1.0f, 0.45f, 0.40f, 1.0f);
    case GPDC_FORGOTTEN: return ImVec4(1.0f, 0.70f, 0.30f, 1.0f);
    case GPDC_CUTSCENE_PROP: return ImVec4(0.45f, 0.85f, 1.0f, 1.0f);
    case GPDC_LEFTOVER: return ImVec4(0.88f, 0.88f, 0.55f, 1.0f);
    case GPDC_FACADE: return ImVec4(0.72f, 0.62f, 1.0f, 1.0f);
    }
    return ImVec4(0.45f, 1.0f, 0.45f, 1.0f);
}
static const char* ClassWhat(int cls, int why) {
    switch (cls) {
    case GPDC_SEALED:
        return "A door that starts disabled and is never enabled, with a scriptless slab (a static) at the same spot: the level seals the\n"
               "doorway with the slab. Disabling the slab opens the doorway.";
    case GPDC_FORGOTTEN:
        if (why == GPDW_NEVER_ENABLED) return "A gameplay door (panels / controllers link to it) that starts disabled while nothing sends it 0x22 (enable).";
        if (why == GPDW_RELOCKED) return "A door that a later message locks (DE / DD), with nothing unlocking it again while its text promises a way in.\n"
                                         "May be by design (a story event).";
        return "A door that starts locked while nothing sends it an unlock (A5 / A9 / CF) and its text or panels promise a way in.";
    case GPDC_CUTSCENE_PROP:
        return "A door that starts disabled and is only linked from an OB_Cutscene: a prop the cutscene animates, not a door of the level.";
    case GPDC_LEFTOVER:
        return "Starts disabled, nothing sends it 0x22, nothing links to it and it links to nothing: unreferenced leftover data.";
    case GPDC_FACADE:
        return "A door panel that is linked to no door trigger and to nothing else: the door it belongs to is level geometry.";
    }
    if (why == GPDW_MONSTER_DOOR) return "A door that opens for monsters only (auto-open bit for MO_ without the player bit).";
    return "No problem found in the static data.";
}
static const char* FlagText(int flags) {
    if (flags & GPDF_VERIFIED) return "USER-VERIFIED";
    if (flags & GPDF_CONFIRMED) return "user-confirmed";
    return "INFERRED (static data)";
}
static ImVec4 FlagColor(int flags) { return (flags & (GPDF_VERIFIED | GPDF_CONFIRMED)) ? kGood : kDim; }

// ============================================================================================
// live reads (own SEH frames; no engine calls, no writes)
// ============================================================================================
static DWORD MapNow() {
    __try {
        return Rd(kMapHash);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static bool ClassOk(int ty, WORD tclass) { return ty >= 0 && !strcmp(GPTrigTypeName(ty), GPDTStr(tclass)); }

struct DWHit { const GPDTMap* m; const GPDTEntry* e; const GPDTEntry* head; WORD idx; DWORD map; int type; };
static int LookupSEH(DWORD t, DWHit* h) { // 1 = entry, 0 = none, -1 = unreadable
    memset(h, 0, sizeof(*h));
    __try {
        if (t < 0x10000 || (t & 3)) return 0;
        const int ty = GPTrigTypeFromVt(Rd(t));
        if (ty < 0) return 0;
        h->type = ty;
        h->map = Rd(kMapHash);
        h->m = GPDTFindMap(h->map);
        if (!h->m) return 0;
        if (Rd(t + 0xFC) != (DWORD)ty) return 0; // runtime clone (+0xFC = 0): no entry
        h->idx = Rw(t + 0x134);
        h->e = GPDTFindEntry(h->m, h->idx);
        if (!h->e || !ClassOk(ty, h->e->tclass)) return 0; // another class than the table saw: not this record
        h->head = h->e->head == h->e->idx ? h->e : GPDTFindEntry(h->m, h->e->head);
        return h->head ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// one-line live state of a trigger: awake / asleep / dead, disabled (gf bit0), CO_Door lock + open (d6), body
static void LiveNoteRaw(DWORD t, char* buf, size_t cap) { // caller holds SEH
    buf[0] = 0;
    const int ty = GPTrigTypeFromVt(Rd(t));
    if (ty < 0) { strcpy_s(buf, cap, "(not a trigger)"); return; }
    const DWORD st = Rd(t + 0x110), gf = Rd(t + 0x10C);
    size_t n = 0;
    int w = _snprintf_s(buf, cap, _TRUNCATE, "%s%s", (st & 2) ? "DEAD" : (st & 1) ? "awake" : "asleep", (gf & 1) ? ", disabled" : ", enabled");
    if (w > 0) n = (size_t)w;
    if (!strcmp(GPTrigTypeName(ty), "CO_Door") && n < cap) {
        const DWORD d6 = Rd(t + 0x24);
        w = _snprintf_s(buf + n, cap - n, _TRUNCATE, ", %s%s", (d6 & 1) ? "LOCKED" : "unlocked", (d6 & 0x80000000u) ? ", open" : ", closed");
        if (w > 0) n += (size_t)w;
    }
    if (n < cap) _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s", Rd(t + 0xE8) ? ", body" : ", no body");
}
static void LiveNote(DWORD t, char* buf, size_t cap) {
    __try {
        LiveNoteRaw(t, buf, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(buf, cap, "(unreadable)");
    }
}
static bool GfDisabled(DWORD t, bool* disabled) { // game_flags bit0 (disabled), false = unreadable
    __try {
        *disabled = (Rd(t + 0x10C) & 1) != 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- record index -> live placed trigger, rebuilt once per overlay frame while the block draws ----
static DWORD g_ixT[DW_MAXIDX];
static int g_ixType[DW_MAXIDX];
static int g_ixFrame = -1;
static DWORD g_ixMap = 0;
static bool IdxVisitor(DWORD t, void* ctx) {
    (void)ctx;
    const int ty = GPTrigTypeFromVt(Rd(t));
    if (ty < 0 || Rd(t + 0xFC) != (DWORD)ty) return true; // placed only (runtime clones have +0xFC = 0)
    const WORD idx = Rw(t + 0x134);
    if (idx < DW_MAXIDX && !g_ixT[idx]) { g_ixT[idx] = t; g_ixType[idx] = ty; }
    return true;
}
static void BuildIdx() {
    const int fr = ImGui::GetFrameCount();
    const DWORD map = MapNow();
    if (fr == g_ixFrame && map == g_ixMap) return;
    g_ixFrame = fr;
    g_ixMap = map;
    memset(g_ixT, 0, sizeof(g_ixT));
    __try {
        GPWalkLiveTriggers(IdxVisitor, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(g_ixT, 0, sizeof(g_ixT)); // a half-built map could point at the wrong trigger
    }
}
static DWORD TrigOf(unsigned idx) { return idx < DW_MAXIDX ? g_ixT[idx] : 0; }

// ============================================================================================
// request: one OOP_SEND object action through the existing machinery (TICK drain re-checks everything)
// ============================================================================================
static bool QueueRow(const GPLock& lk, DWORD tgt, DWORD msg, WORD idx) {
    GPObjReq q;
    memset(&q, 0, sizeof(q));
    __try {
        q.ref.t = tgt;
        q.ref.tVt = Rd(tgt);
        q.ref.sub = Rd(tgt + 0x104);
        q.ref.map = lk.map;
        q.ref.idx = Rw(tgt + 0x134);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        GPObjLogLine("Doorway: #%u is unreadable: nothing queued", (unsigned)idx);
        return false;
    }
    q.via = lk.t;           // Focus rule: issued from the focus's panel (the target may be a partner of the focus)
    q.op = OOP_SEND;
    q.a = msg;
    q.flags = GPOQ_CONFIRMED; // the two clicks were done in the UI
    return GPQueueObj(q);
}

static char g_note[200];
static int g_noteFrame = -1000;

// ============================================================================================
// the block
// ============================================================================================
static void DrawPartners(const GPLock& lk, const DWHit& h) {
    const GPDTPartner* P = GPDTPartners(h.head);
    const bool focusIsHead = h.head->idx == h.idx;
    if (!h.head->nPartner && focusIsHead) return;
    if (!ImGui::BeginTable("##dwpt", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
    const float sc = GPOverlayScaleNow();
    ImGui::TableSetupColumn("role", ImGuiTableColumnFlags_WidthFixed, 150.0f * sc);
    ImGui::TableSetupColumn("trigger", ImGuiTableColumnFlags_WidthFixed, 190.0f * sc);
    ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthFixed, 280.0f * sc);
    ImGui::TableSetupColumn("link", ImGuiTableColumnFlags_WidthStretch);
    int row = 0;
    for (int i = -1; i < (int)h.head->nPartner; i++) { // -1 = the group head itself (when the focus is a partner)
        unsigned idx;
        const char* role;
        const char* rel = "";
        WORD tclass;
        if (i < 0) {
            if (focusIsHead) continue;
            idx = h.head->idx; role = GPDTRoleName(h.head->role); tclass = h.head->tclass; rel = "group head";
        } else {
            if (P[i].idx == h.idx) continue; // the focus itself
            idx = P[i].idx; role = GPDTRoleName(P[i].role); tclass = P[i].tclass; rel = GPDTStr(P[i].rel);
        }
        const DWORD t = TrigOf(idx);
        ImGui::TableNextRow();
        ImGui::PushID(row);
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(role);
        ImGui::TableSetColumnIndex(1);
        char lbl[96];
        _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "#%u %s###dwp", idx, GPDTStr(tclass));
        if (!t) {
            ImGui::TextDisabled("#%u %s", idx, GPDTStr(tclass));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("#%u is not a live placed trigger (area unloaded, freed or another level).", idx);
        } else if (!ClassOk(g_ixType[idx], tclass)) {
            ImGui::TextColored(kBad, "#%u is %s", idx, GPTrigTypeName(g_ixType[idx]));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The table expects %s here: stale table or patched level file. Not offered.", GPDTStr(tclass));
        } else {
            if (ImGui::SmallButton(lbl)) GPLockSet(t, NULL);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Focus #%u (%s)", idx, GPDTStr(tclass));
                if (g_gp.hoverPreview && g_gpOpen) GPHighlightPreview(t); // thin box only (no glow, no game writes)
            }
        }
        ImGui::TableSetColumnIndex(2);
        if (t) {
            char nb[128];
            LiveNote(t, nb, sizeof(nb));
            ImGui::TextColored(kDim, "%s", nb);
        }
        ImGui::TableSetColumnIndex(3);
        ImGui::TextColored(kDim, "%s", rel);
        ImGui::PopID();
        row++;
    }
    ImGui::EndTable();
    (void)lk;
}

static const char* RowWhy(const DWHit& h, const GPDTRow& r, DWORD tgt, char* buf, size_t cap) {
    if (!GPFeatureOk(GF_OBJ_MSGS)) { _snprintf_s(buf, cap, _TRUNCATE, "object messages refused: %s", GPFeatureWhy(GF_OBJ_MSGS)); return buf; }
    if (GameFlowId() != 3) return "only while playing (game flow 3): close the visor / pause";
    if (!tgt) { _snprintf_s(buf, cap, _TRUNCATE, "#%u is not a live placed trigger (area unloaded or another level)", (unsigned)r.target); return buf; }
    if (r.target < DW_MAXIDX && !ClassOk(g_ixType[r.target], r.tclass)) {
        _snprintf_s(buf, cap, _TRUNCATE, "the live #%u is %s, the table expects %s (stale table / patched level file)", (unsigned)r.target,
                    GPTrigTypeName(g_ixType[r.target]), GPDTStr(r.tclass));
        return buf;
    }
    (void)h;
    return "";
}

static void DrawRows(const GPLock& lk, const DWHit& h) {
    const GPDTRow* R = GPDTRows(h.head);
    if (!h.head->nRow || !R) {
        ImGui::TextColored(kDim, "No suggested fix: %s.", h.head->cls == GPDC_FACADE ? "there is no door trigger behind this panel" :
                           h.head->cls == GPDC_NORMAL ? "nothing is wrong with it in the static data" : "nothing to send");
        return;
    }
    ImGui::SeparatorText("Suggested fix (engine message rows, two clicks)");
    const float sc = GPOverlayScaleNow();
    for (int i = 0; i < (int)h.head->nRow && i < DW_MAXROW; i++) {
        const GPDTRow& r = R[i];
        const DWORD tgt = r.target < DW_MAXIDX ? TrigOf(r.target) : 0;
        char whyBuf[200];
        const char* why = RowWhy(h, r, tgt, whyBuf, sizeof(whyBuf));
        const DWORD msg = 0x41080000u | r.msg;
        bool dis = false, have = tgt && GfDisabled(tgt, &dis);
        const char* hint = "";
        if (have && r.msg == 0x21 && dis) hint = "already disabled (gf bit0 set); sending it again is harmless";
        else if (have && r.msg == 0x22 && !dis) hint = "already enabled (gf bit0 clear); sending it again is harmless";
        char label[120];
        if (r.target == lk.idx && tgt == lk.t) _snprintf_s(label, sizeof(label), _TRUNCATE, "%s (0x%X)", GPDTStr(r.verb), (unsigned)r.msg);
        else _snprintf_s(label, sizeof(label), _TRUNCATE, "%s #%u (0x%X)", GPDTStr(r.verb), (unsigned)r.target, (unsigned)r.msg);
        ImGui::PushID(i);
        if (GPConfirmButton(label, why, DW_KEY + i, lk.t, true, 230.0f * sc)) {
            const bool ok = QueueRow(lk, tgt, msg, r.target);
            GPObjLogLine("Doorway: %s -> #%u %s 0x%08X from the focus #%u (%s)", GPDTStr(r.verb), (unsigned)r.target, GPDTStr(r.tclass), (unsigned)msg,
                         (unsigned)lk.idx, ok ? "queued" : "refused, see the log");
            _snprintf_s(g_note, sizeof(g_note), _TRUNCATE, "%s: 0x%08X -> #%u %s", ok ? "queued" : "refused (see the log)", (unsigned)msg,
                        (unsigned)r.target, GPDTStr(r.tclass));
            g_noteFrame = ImGui::GetFrameCount();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
            ImGui::Text("%s #%u %s  <-  message 0x%08X", GPDTStr(r.verb), (unsigned)r.target, GPDTStr(r.tclass), (unsigned)msg);
            if (why[0]) ImGui::TextColored(kBad, "%s", why);
            ImGui::TextColored(kInfo, "catalog row: %s", GPDTStr(r.cat));
            if (GPDTStr(r.note)[0]) ImGui::TextUnformatted(GPDTStr(r.note));
            if (hint[0]) ImGui::TextColored(kDim, "%s", hint);
            ImGui::TextColored(FlagColor(r.flags), "%s", (r.flags & GPDF_VERIFIED) ? "USER-VERIFIED live" : (r.flags & GPDF_UNTESTED) ? "UNTESTED: nobody has run this row on this door" : "INFERRED from static data");
            ImGui::TextColored(kWarn, "Two clicks: this changes what the level has loaded or the door's state. It goes through the Object actions path\n"
                                       "(exact SendMessage copy, hard gates re-checked in the tick); a level reload restores it.");
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        GPTierTag(GPTIER_ENGINE);
        ImGui::SameLine();
        ImGui::TextColored((r.flags & GPDF_VERIFIED) ? kGood : (r.flags & GPDF_UNTESTED) ? kWarn : kDim, "%s",
                           (r.flags & GPDF_VERIFIED) ? "verified" : (r.flags & GPDF_UNTESTED) ? "UNTESTED" : "inferred");
        ImGui::SameLine();
        ImGui::TextColored(kDim, "%s%s%s", GPDTStr(r.note), (hint[0] && GPDTStr(r.note)[0]) ? "; " : "", hint);
        ImGui::PopID();
    }
    // always one line (a dim placeholder when there is no recent click), so the sections below never move under the mouse
    if (g_note[0] && ImGui::GetFrameCount() - g_noteFrame < 600) ImGui::TextColored(kDim, "last click: %s (result: Action log)", g_note);
    else ImGui::TextColored(kDim, "last click: -");
}

void GPDoorwayDraw(const GPLock* lk) {
    if (!lk || !lk->t) return;
    if (!GPFeatureOk(GF_LEVELLOGIC)) return; // the table key (map hash + record index) is proven by this feature's signatures
    if (MapNow() != lk->map) return;         // the level changed since the focus
    DWHit h;
    if (LookupSEH(lk->t, &h) != 1) return;   // no entry: no block (it is not a door, a door panel or a door's partner)
    BuildIdx();
    const bool normal = h.head->cls == GPDC_NORMAL;
    ImGui::PushID("odoorway");
    ImGui::SetNextItemOpen(!normal, ImGuiCond_Appearing); // a problem door opens the block; a normal one leaves it collapsed
    char hdr[96];
    _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Doorway: %s###odoorway", GPDTClassName(h.head->cls));
    if (ImGui::CollapsingHeader(hdr)) {
        const bool focusIsHead = h.head->idx == h.idx;
        // line 1: class + the focus' part in the group + how sure the table is
        ImGui::TextColored(ClassColor(h.head->cls), "%s", GPDTClassName(h.head->cls));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", ClassWhat(h.head->cls, h.head->why));
        ImGui::SameLine();
        if (focusIsHead) ImGui::Text("this %s  %s #%u", GPDTRoleName(h.e->role), h.m->name, (unsigned)h.idx);
        else ImGui::Text("this is the %s of #%u (%s)  %s", GPDTRoleName(h.e->role), (unsigned)h.head->idx, GPDTStr(h.head->tclass), h.m->name);
        ImGui::SameLine();
        ImGui::TextColored(FlagColor(h.head->flags), "[%s%s%s]", FlagText(h.head->flags), h.head->conf ? ", audit confidence " : "",
                           h.head->conf ? (h.head->conf == 3 ? "strong" : h.head->conf == 2 ? "medium" : "weak") : "");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("USER-VERIFIED / user-confirmed: a live test or the user's own report. INFERRED: the class comes from the static\n"
                              "level data (gpig_doortab.h, door_audit); nobody has checked it in game. door_audit category: %s", GPDTAuditName(h.head->audit));
        // reason
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(GPDTStr(h.head->reason));
        ImGui::PopTextWrapPos();
        // the focus' own live state, then the group
        char nb[128];
        LiveNote(lk->t, nb, sizeof(nb));
        ImGui::TextColored(kDim, "live: #%u %s: %s", (unsigned)h.idx, GPDTStr(h.e->tclass), nb);
        if (h.head->flags & GPDF_D2ZERO)
            ImGui::TextColored(kWarn, "d2 (open radius) = 0 with an auto-open bit: an opened door may shut as you approach (INFERRED from the ContextDoor handler "
                                      "0x44C080, UNTESTED).");
        DrawPartners(*lk, h);
        DrawRows(*lk, h);
        ImGui::TextColored(kDim, "Static tables (gpig_doortab.h, door_audit); rows are the Messages rows of the target's class. A level reload restores everything.");
    }
    ImGui::PopID();
}
