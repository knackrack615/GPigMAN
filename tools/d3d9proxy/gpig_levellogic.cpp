// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v1.4 (proxy v9.3b part 1): data-driven "Level logic" badge + readout for any trigger.
// Data: the generated gpig_levellogic.h (gen_levellogic.py, 27
// campaign maps, tiers GATE / STEP / PHYS / TUTORIAL / PUZZLE / EFFECT, reason paths, edges, guards, door audit). It
// replaces the hand-made "Progression device" class list of v9.1..v9.3a.
//   * Key: map = [0x8FC8C4] (current map file hash, written by ChangeLevel 0x467CC7 / init 0x468DF3), trigger = u16
//     t+0x134 (EDB record index, XTrigger::Init 0x423621). Runtime clones (t+0xFC = 0) show their template's entry only
//     when the table marks it TEMPLATE (their +0x134 is unverified).
//   * Read-only: everything here runs in the overlay frame (main thread) under SEH; no engine calls, no writes. The live
//     values (TR_Counter count +0x137 vs d0, game_flags bit0, dead bit, door d6 lock bit, body, stored state, state keys)
//     are plain reads. A click on a node locks that trigger (GPLockSet).
//   * The static tables cover 2,691 of 13,384 placed triggers; the rest show "no entry" plus the edges that reach them.
// Static only when written (2026-11-09); not run in game.
// v1.5 (proxy v9.3c): GPLevelLogicLine is gone (the unified Target tab shows the badge, the warning line and the Level logic
// section instead of the duplicate one-line readouts); the Level logic nodes draw the hover box (GPHighlightPreview).
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include "gpig_levellogic.h" // generated (gen_levellogic.py): include in THIS translation unit only
#include <stdio.h>
#include <string.h>

static_assert(kGPLLBuildTs == 0x4A27C5EFu, "gpig_levellogic.h is for another exe build");
static_assert(kGPLLGenVer >= 1u, "gpig_levellogic.h gen ver 1 needed: re-run gen_levellogic.py");
static_assert(kGPLLMapHashVA == 0x008FC8C4u && kGPLLTrigIdxOff == 0x134u, "level-logic runtime key changed");
static_assert(GPLL_NONE == GPLT_NONE && GPLL_GATE == GPLT_GATE && GPLL_STEP == GPLT_STEP && GPLL_PHYS == GPLT_PHYS &&
                  GPLL_TUTORIAL == GPLT_TUTORIAL && GPLL_PUZZLE == GPLT_PUZZLE && GPLL_EFFECT == GPLT_EFFECT,
              "tier ids differ from gpig_levellogic.h");

static const DWORD kMapHash = 0x008FC8C4;   // current map file hash (gpig_levellogic.h kGPLLMapHashVA)
static const DWORD kObjTable = 0x0091385C;  // object-state table {entries, count}; entry {u16 key, u16 value}
static const int kTyCounter = 4, kTyDoor = 61; // gpig_trigtypes.h indices: TR_Counter, CO_Door
enum { LL_MAXIDX = 4096 };

static const ImVec4 kWarn(1.0f, 0.82f, 0.30f, 1.0f), kBad(1.0f, 0.45f, 0.40f, 1.0f), kGood(0.45f, 1.0f, 0.45f, 1.0f),
    kDim(0.65f, 0.65f, 0.65f, 1.0f), kInfo(0.45f, 0.85f, 1.0f, 1.0f);

static inline BYTE Rb(DWORD a) { return *(const volatile BYTE*)a; }
static inline WORD Rw(DWORD a) { return *(const volatile WORD*)a; }
static bool IsDig(char c) { return c >= '0' && c <= '9'; }
static bool IsHex(char c) { return IsDig(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }
static int HexVal(char c) { return IsDig(c) ? c - '0' : (c >= 'a' ? c - 'a' + 10 : c - 'A' + 10); }

// ============================================================================================
// Tier presentation
// ============================================================================================
static ImVec4 TierColor(int tier) {
    switch (tier) {
    case GPLT_GATE: return ImVec4(1.0f, 0.45f, 0.40f, 1.0f);
    case GPLT_STEP: return ImVec4(1.0f, 0.70f, 0.30f, 1.0f);
    case GPLT_PHYS: return ImVec4(0.95f, 0.50f, 1.0f, 1.0f);
    case GPLT_TUTORIAL: return ImVec4(0.45f, 0.85f, 1.0f, 1.0f);
    case GPLT_PUZZLE: return ImVec4(0.72f, 0.62f, 1.0f, 1.0f);
    case GPLT_EFFECT: return ImVec4(0.88f, 0.88f, 0.55f, 1.0f);
    }
    return kDim;
}
static const char* TierWhat(int tier) {
    switch (tier) {
    case GPLT_GATE: return "reaches a door lock state, a level exit (load / enable) or an objective: the level needs it";
    case GPLT_STEP: return "writes the level step key or a progress key (start / check points and markers read it)";
    case GPLT_PHYS: return "physical gate: its engine damage is the way to a GATE / STEP target in reach (geometry INFERRED)";
    case GPLT_TUTORIAL: return "its chain ends in walkie-talkie / help procs";
    case GPLT_PUZZLE: return "puzzle input: choreography, shield, highlight or AI target";
    case GPLT_EFFECT: return "reaches something that gates nothing (ambush release, key write, item)";
    }
    return "listed (door audit / role) but reaches nothing that gates the level";
}
static bool TierProgression(int tier) { return tier == GPLT_GATE || tier == GPLT_STEP || tier == GPLT_PHYS || tier == GPLT_PUZZLE; }
static const char* RoleName(int r) { return (r >= 0 && r < 20) ? kGPLLRoleName[r] : "?"; }

static void FlagsText(DWORD f, char* buf, size_t cap) {
    buf[0] = 0;
    size_t n = 0;
    for (int b = 0; b < 21 && n + 1 < cap; b++) {
        if (!(f & (1u << b))) continue;
        const int w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s", n ? " " : "", kGPLLFlagName[b]);
        if (w < 0) break;
        n += (size_t)w;
    }
}

// ============================================================================================
// Live reads (SEH frames)
// ============================================================================================
static int KeyValRaw(DWORD key) { // replica of 0x476CC0(key, 0): find compares the low 16 bits (0x476C70); caller holds SEH
    const DWORD entries = Rd(kObjTable), n = Rd(kObjTable + 4);
    if (!entries || n > 0x2000) return 0;
    for (DWORD i = 0; i < n; i++) if (Rw(entries + 4 * i) == (WORD)(key & 0xFFFF)) return (int)Rw(entries + 4 * i + 2);
    return 0;
}
static int KeyVal(DWORD key) {
    __try {
        return KeyValRaw(key);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static DWORD MapNow() {
    __try {
        return Rd(kMapHash);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

struct LLHit { const GPLLMap* m; const GPLLEntry* e; WORD idx; bool tmpl; DWORD map; };
static int LookupSEH(DWORD t, LLHit* h) { // 1 = entry, 0 = none (h->m may still be set), -1 = unreadable
    memset(h, 0, sizeof(*h));
    __try {
        if (t < 0x10000 || (t & 3)) return 0;
        const int ty = GPTrigTypeFromVt(Rd(t));
        if (ty < 0) return 0;
        h->map = Rd(kMapHash);
        h->m = GPLLFindMap(h->map);
        if (!h->m) return 0;
        h->idx = Rw(t + 0x134);
        const GPLLEntry* e = GPLLFindEntry(h->m, h->idx);
        if (!e) return 0;
        if (Rd(t + 0xFC) != (DWORD)ty) { // runtime clone: only a TEMPLATE entry stands in for it
            if (!(e->flags & GPLF_TEMPLATE)) return 0;
            h->tmpl = true;
        }
        h->e = e;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// one-line live state of a trigger (counter count, door lock, enabled, dead, body, stored state)
static void LiveNoteRaw(DWORD t, char* buf, size_t cap) { // caller holds SEH
    buf[0] = 0;
    const int ty = GPTrigTypeFromVt(Rd(t));
    if (ty < 0) { strcpy_s(buf, cap, "(not a trigger)"); return; }
    const DWORD st = Rd(t + 0x110), gf = Rd(t + 0x10C);
    size_t n = 0;
    int w = _snprintf_s(buf, cap, _TRUNCATE, "%s%s", (st & 2) ? "DEAD" : (st & 1) ? "awake" : "asleep", (gf & 1) ? ", disabled" : "");
    if (w > 0) n = (size_t)w;
    if (ty == kTyCounter && n < cap) w = _snprintf_s(buf + n, cap - n, _TRUNCATE, ", count %u/%d", Rb(t + 0x137), (int)Rd(t + 0x0C));
    else if (ty == kTyDoor && n < cap) {
        const DWORD d6 = Rd(t + 0x24);
        w = _snprintf_s(buf + n, cap - n, _TRUNCATE, ", %s%s", (d6 & 1) ? "LOCKED" : "unlocked", (d6 & 0x80000000u) ? " open" : "");
    } else if (GPIsMOType(ty) && n < cap) {
        const DWORD item = Rd(t + 0xE8), key = Rd(t + 0x18);
        const bool kv = (key & 0xFFFF0000) == 0x42000000 && (key & 0xFFFF);
        const int sv = kv ? KeyValRaw(key) : 0;
        w = _snprintf_s(buf + n, cap - n, _TRUNCATE, ", %s%s", item ? "body" : "no body", sv == 1 ? ", stored 1 (weaponised)" : sv == 2 ? ", stored 2 (dead)" : "");
    } else w = 0;
    (void)w;
}
static void LiveNote(DWORD t, char* buf, size_t cap) {
    __try {
        LiveNoteRaw(t, buf, cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strcpy_s(buf, cap, "(unreadable)");
    }
}

// ---- record index -> live placed trigger, rebuilt once per overlay frame while a readout needs it ----
static DWORD g_ixT[LL_MAXIDX];
static int g_ixType[LL_MAXIDX];
static int g_ixFrame = -1;
static DWORD g_ixMap = 0;
static bool IdxVisitor(DWORD t, void* ctx) {
    (void)ctx;
    const int ty = GPTrigTypeFromVt(Rd(t));
    if (ty < 0 || Rd(t + 0xFC) != (DWORD)ty) return true; // placed only (runtime clones have +0xFC = 0)
    const WORD idx = Rw(t + 0x134);
    if (idx < LL_MAXIDX && !g_ixT[idx]) { g_ixT[idx] = t; g_ixType[idx] = ty; }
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
static DWORD TrigOf(unsigned idx) { return idx < LL_MAXIDX ? g_ixT[idx] : 0; }
static int CountOf(DWORD t) { // TR_Counter count byte +0x137 (0x440EA0), -1 = unreadable
    __try {
        return Rb(t + 0x137);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static bool IsDynamic(DWORD t) { // runtime-created: t+0xFC = 0 (CreateDynamicTrigger sets only +0x100/+0x104)
    __try {
        return Rd(t + 0xFC) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
static const char* TypeOf(unsigned idx) { return (idx < LL_MAXIDX && g_ixT[idx]) ? GPTrigTypeName(g_ixType[idx]) : "?"; }

// ============================================================================================
// Public: lookup + badge + one-line summary
// ============================================================================================
bool GPLevelLogicOf(DWORD t, GPLLInfo* out) {
    memset(out, 0, sizeof(*out));
    if (!GPFeatureOk(GF_LEVELLOGIC)) return false;
    LLHit h;
    if (LookupSEH(t, &h) != 1) return false;
    out->tier = h.e->tier; out->role = h.e->role; out->flags = h.e->flags; out->idx = h.idx; out->viaTemplate = h.tmpl;
    out->swapUnsafe = (h.e->flags & GPLF_SWAP_UNSAFE) != 0;
    out->tierName = GPLLTierName(h.e->tier); out->roleName = RoleName(h.e->role);
    out->reason = GPLLStr(h.e->reason); out->audit = h.e->audit ? GPLLAuditName(h.e->audit) : "";
    return true;
}

bool GPLevelLogicProgression(DWORD t) {
    GPLLInfo i;
    return GPLevelLogicOf(t, &i) && TierProgression(i.tier);
}

static void BadgeTooltip(const LLHit& h) {
    const GPLLEntry* e = h.e;
    char fl[256];
    FlagsText(e->flags, fl, sizeof(fl));
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
    ImGui::TextColored(TierColor(e->tier), "%s", GPLLTierName(e->tier));
    ImGui::SameLine();
    ImGui::Text("%s  %s #%u", RoleName(e->role), h.m->name, (unsigned)h.idx);
    ImGui::TextColored(kDim, "%s", TierWhat(e->tier));
    if (e->reason) ImGui::TextUnformatted(GPLLStr(e->reason));
    if (fl[0]) ImGui::TextColored(kDim, "flags: %s", fl);
    if (e->audit) ImGui::TextColored(kDim, "door audit: %s", GPLLAuditName(e->audit));
    if (e->need) ImGui::TextColored(kDim, "TR_Counter fires at d0 = %u", (unsigned)e->need);
    if (h.tmpl) ImGui::TextColored(kWarn, "Runtime clone: this is its spawn template's entry.");
    if (TierProgression(e->tier)) ImGui::TextColored(kWarn, "Changing its state may break this level's progression.");
    ImGui::TextColored(kDim, "Static tables (gpig_levellogic.h); INFERRED where flagged. Target tab > Level logic for the chain.");
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

static void NoEntryTooltip(int r, const LLHit& h) {
    if (!GPFeatureOk(GF_LEVELLOGIC)) ImGui::SetTooltip("Level logic refused: %s", GPFeatureWhy(GF_LEVELLOGIC));
    else if (r < 0) ImGui::SetTooltip("Level logic: trigger unreadable");
    else if (!h.m) ImGui::SetTooltip("No level-logic table for this map (0x%08X): only the 27 campaign maps have one.", h.map);
    else ImGui::SetTooltip("Level logic: no entry for #%u (it reaches nothing on a progression path in the static tables).", (unsigned)h.idx);
}

void GPLevelLogicBadge(DWORD t) {
    LLHit h;
    memset(&h, 0, sizeof(h));
    const int r = GPFeatureOk(GF_LEVELLOGIC) ? LookupSEH(t, &h) : 0;
    if (r != 1) {
        ImGui::TextDisabled("-");
        if (ImGui::IsItemHovered()) NoEntryTooltip(r, h);
        return;
    }
    if (h.e->tier == GPLT_NONE) ImGui::TextDisabled("none%s", h.tmpl ? "*" : "");
    else ImGui::TextColored(TierColor(h.e->tier), "%s%s", GPLLTierName(h.e->tier), h.tmpl ? "*" : "");
    if (ImGui::IsItemHovered()) BadgeTooltip(h);
}

// ============================================================================================
// Readout section
// ============================================================================================
// Engine IF compare (GPLLCmpText rules): low 3 bits 1 ==, 2 >, 3 >=, 4 <, 5 <=, 6 !=; 0x10 = bit test; bit3 NOT and bit7
// ELSE body each negate.
static bool EvalCmp(BYTE cmp, int a, int b) {
    const bool neg = (((cmp >> 3) ^ (cmp >> 7)) & 1) != 0;
    bool r;
    if (cmp & 0x10) r = (a & b) != 0;
    else switch (cmp & 7) {
        case 1: r = a == b; break; case 2: r = a > b; break; case 3: r = a >= b; break;
        case 4: r = a < b; break; case 5: r = a <= b; break; case 6: r = a != b; break;
        default: return false;
        }
    return neg ? !r : r;
}
static bool EvalOp(const char* op, int a, int b) {
    if (!strcmp(op, "==")) return a == b;
    if (!strcmp(op, "!=")) return a != b;
    if (!strcmp(op, ">=")) return a >= b;
    if (!strcmp(op, "<=")) return a <= b;
    if (!strcmp(op, ">")) return a > b;
    if (!strcmp(op, "<")) return a < b;
    if (!strcmp(op, "&")) return (a & b) != 0;
    if (!strcmp(op, "!&")) return (a & b) == 0;
    return false;
}

// edge guards with live key values; *all = every state guard holds now (msg / reaction guards are not live)
static void GuardsText(const GPLLEdge& ed, char* buf, size_t cap, bool* all) {
    buf[0] = 0;
    *all = true;
    const GPLLGuard* g = GPLLEdgeGuards(&ed);
    size_t n = 0;
    for (int k = 0; g && k < ed.nGuard && n + 1 < cap; k++) {
        int w;
        const char* orp = (g[k].cmp & 0x40) ? "or " : "";
        if (g[k].kind == GPLG_STATE) {
            const int v = KeyVal(g[k].key);
            const bool ok = EvalCmp(g[k].cmp, v, g[k].val);
            if (!ok) *all = false;
            w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s%04X%s%d (now %d)", n ? "  " : "", orp, g[k].key & 0xFFFF,
                            GPLLCmpText(g[k].cmp), g[k].val, v);
        } else {
            w = _snprintf_s(buf + n, cap - n, _TRUNCATE, "%s%s%s %s 0x%X", n ? "  " : "", orp, g[k].kind == GPLG_MSG ? "message" : "reaction",
                            GPLLCmpText(g[k].cmp), (unsigned)g[k].val);
        }
        if (w < 0) break;
        n += (size_t)w;
    }
}

static const char* EntryName(BYTE how) {
    switch (how) {
    case 0x00: return "create"; case 0x02: return "hit"; case 0x03: return "death"; case 0x04: return "message";
    case 0x05: return "use"; case 0x0C: return "reaction"; case 0x10: return "scan"; case 0xFE: return "counter"; case 0xFD: return "engine";
    }
    return "proc";
}
static DWORD Msg16(DWORD a) { return (a >> 16) == 0x4108 ? (a & 0xFFFF) : a; }

static void EdgeText(const GPLLEdge& e, char* buf, size_t cap) {
    const char* inf = (e.eflags & GPLEF_INFERRED) ? " (inferred)" : "";
    switch (e.kind) {
    case GPLE_FIRE: {
        char h[64] = "";
        size_t n = 0;
        static const char* const kHow[6] = {"wake", "death", "hit", "scan", "use", "class"};
        for (int b = 0; b < 6; b++) if (e.how & (1 << b)) { const int w = _snprintf_s(h + n, sizeof(h) - n, _TRUNCATE, "%s%s", n ? "/" : "", kHow[b]); if (w > 0) n += (size_t)w; }
        _snprintf_s(buf, cap, _TRUNCATE, "fires d15 0x%X on %s -> L%u%s", Msg16(e.arg), n ? h : "class code", e.slot, inf);
        break;
    }
    case GPLE_LINK: _snprintf_s(buf, cap, _TRUNCATE, "TR_Link d%u: 0x%X%s", e.slot, Msg16(e.arg), inf); break;
    case GPLE_SEND:
        _snprintf_s(buf, cap, _TRUNCATE, "sends 0x%X (%s script%s) -> %s%s", Msg16(e.arg), EntryName(e.how), (e.eflags & GPLEF_ASYNC) ? ", async" : "",
                    e.slot == 0xFF ? "itself" : "link", inf);
        break;
    case GPLE_BCAST: _snprintf_s(buf, cap, _TRUNCATE, "class broadcast 0x%X -> L%u%s", Msg16(e.arg), e.slot, inf); break;
    case GPLE_KEYW: {
        const unsigned k = e.arg & 0xFFFF;
        switch (e.slot) {
        case 0: _snprintf_s(buf, cap, _TRUNCATE, "key %04X = %d (%s; now %d)%s", k, e.val, EntryName(e.how), KeyVal(e.arg), inf); break;
        case 1: _snprintf_s(buf, cap, _TRUNCATE, "key %04X |= %d (now %d)%s", k, e.val, KeyVal(e.arg), inf); break;
        case 2: _snprintf_s(buf, cap, _TRUNCATE, "key %04X &= ~%d (now %d)%s", k, e.val, KeyVal(e.arg), inf); break;
        case 3: _snprintf_s(buf, cap, _TRUNCATE, "counter done -> key %04X = %d (now %d)", k, e.val, KeyVal(e.arg)); break;
        case 4: _snprintf_s(buf, cap, _TRUNCATE, "stores its state in key %04X (1 weaponised, 2 dead; now %d)", k, KeyVal(e.arg)); break;
        case 5: _snprintf_s(buf, cap, _TRUNCATE, "stores its state in key %04X (10 / 20; now %d)", k, KeyVal(e.arg)); break;
        default: _snprintf_s(buf, cap, _TRUNCATE, "key %04X = variable (now %d)%s", k, KeyVal(e.arg), inf); break;
        }
        break;
    }
    case GPLE_OBJ: {
        static const char* const kO[4] = {"adds", "completes", "removes", "marker shows"};
        _snprintf_s(buf, cap, _TRUNCATE, "%s objective %08X%s", kO[e.slot < 4 ? e.slot : 0], e.arg, inf);
        break;
    }
    case GPLE_MARKER: _snprintf_s(buf, cap, _TRUNCATE, "marker shown while key %04X == %d (now %d)", e.arg & 0xFFFF, e.val, KeyVal(e.arg)); break;
    case GPLE_PARENT: _snprintf_s(buf, cap, _TRUNCATE, "spawns clones of its template (L7; clones are not placed)"); break;
    case GPLE_PHYS: {
        static const char* const kP[4] = {"?", "lethal", "exclusive", "shield-pass"};
        _snprintf_s(buf, cap, _TRUNCATE, "%s (%s damage) at %.1f m%s%s", e.slot ? "PHYSICAL GATE" : "physical only", kP[e.how < 4 ? e.how : 0],
                    e.val * 0.1f, inf, " (geometry INFERRED)");
        break;
    }
    case GPLE_SHIELD: _snprintf_s(buf, cap, _TRUNCATE, "owns OB_Shield (shield link L%u)%s", e.slot, e.how == 1 ? ": its damage / death drops it" : ""); break;
    case GPLE_POCKET: {
        static const char* const kK[4] = {"step writer", "progress-key writer", "objective marker", "start / checkpoint"};
        _snprintf_s(buf, cap, _TRUNCATE, "barrier pocket holds a %s at %.1f m (INFERRED)", kK[e.how < 4 ? e.how : 0], e.val * 0.1f);
        break;
    }
    default: _snprintf_s(buf, cap, _TRUNCATE, "edge kind %u", e.kind); break;
    }
}

// clickable node: "[idx] Class" (locks it); the locked one and unloaded ones are plain text
static void NodeButton(unsigned idx, const char* nameHint, DWORD self, const char* id) {
    const DWORD t = TrigOf(idx);
    const char* nm = nameHint && nameHint[0] ? nameHint : TypeOf(idx);
    if (t && t == self) { ImGui::TextColored(kInfo, "[%u] %s", idx, nm); return; }
    if (!t) {
        ImGui::TextDisabled("[%u] %s", idx, nm);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("#%u is not a live placed trigger right now (unloaded, freed or runtime-only).", idx);
        return;
    }
    char lbl[96];
    _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "[%u] %s###%s", idx, nm, id);
    if (ImGui::SmallButton(lbl)) GPLockSet(t, NULL);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Focus #%u (%s)", idx, GPTrigTypeName(g_ixType[idx]));
        if (g_gp.hoverPreview && g_gpOpen) GPHighlightPreview(t); // v1.5: thin box only (no glow, no game writes)
    }
}
static void NodeLive(unsigned idx) {
    const DWORD t = TrigOf(idx);
    if (!t) return;
    char nb[128];
    LiveNote(t, nb, sizeof(nb));
    ImGui::SameLine();
    ImGui::TextColored(kDim, "%s", nb);
}

// connector text with live key values: "key 0B92" -> "key 0B92 (now 0)", "step=6" -> "step=6 (now 5)"
static void AnnotateKeys(const char* in, size_t len, char* out, size_t cap, DWORD stepKey) {
    size_t o = 0;
    out[0] = 0;
    for (size_t i = 0; i < len && o + 1 < cap;) {
        if (i + 8 <= len && !strncmp(in + i, "key ", 4) && IsHex(in[i + 4]) && IsHex(in[i + 5]) && IsHex(in[i + 6]) && IsHex(in[i + 7]) &&
            (i + 8 == len || !IsHex(in[i + 8]))) {
            const DWORD k = (DWORD)((HexVal(in[i + 4]) << 12) | (HexVal(in[i + 5]) << 8) | (HexVal(in[i + 6]) << 4) | HexVal(in[i + 7]));
            const int w = _snprintf_s(out + o, cap - o, _TRUNCATE, "key %.4s (now %d)", in + i + 4, KeyVal(0x42000000u | k));
            if (w < 0) break;
            o += (size_t)w;
            i += 8;
            continue;
        }
        if (stepKey && i + 6 <= len && !strncmp(in + i, "step=", 5) && IsDig(in[i + 5])) {
            size_t j = i + 5;
            while (j < len && IsDig(in[j])) j++;
            const int w = _snprintf_s(out + o, cap - o, _TRUNCATE, "%.*s (now %d)", (int)(j - i), in + i, KeyVal(stepKey));
            if (w < 0) break;
            o += (size_t)w;
            i = j;
            continue;
        }
        out[o++] = in[i++];
        out[o] = 0;
    }
}

// "{0B91==4 0B92==2}" -> "{0B91==4 (now 3)  0B92==2 (now 0)}", *all = every term holds now
static void AnnotateGuards(const char* g, size_t len, char* out, size_t cap, bool* all) {
    *all = true;
    size_t o = 0, i = 0;
    out[0] = 0;
    if (len && g[0] == '{') i = 1;
    if (o + 1 < cap) { out[o++] = '{'; out[o] = 0; }
    while (i < len && g[i] != '}') {
        while (i < len && g[i] == ' ') i++;
        size_t j = i;
        DWORD k = 0;
        int nh = 0;
        while (j < len && IsHex(g[j]) && nh < 4) { k = (k << 4) | (DWORD)HexVal(g[j]); j++; nh++; }
        char op[4] = "";
        int no = 0;
        while (j < len && no < 3 && (g[j] == '=' || g[j] == '!' || g[j] == '<' || g[j] == '>' || g[j] == '&')) op[no++] = g[j++];
        op[no] = 0;
        bool negv = false;
        if (j < len && g[j] == '-') { negv = true; j++; }
        int v = 0, nd = 0;
        while (j < len && IsDig(g[j])) { v = v * 10 + (g[j] - '0'); j++; nd++; }
        size_t e = j;
        while (e < len && g[e] != ' ' && g[e] != '}') e++;
        if (nh == 4 && no && nd) {
            const int cur = KeyVal(0x42000000u | k);
            if (!EvalOp(op, cur, negv ? -v : v)) *all = false;
            const int w = _snprintf_s(out + o, cap - o, _TRUNCATE, "%s%.*s (now %d)", o > 1 ? "  " : "", (int)(e - i), g + i, cur);
            if (w > 0) o += (size_t)w;
        } else if (e > i) { // not a key compare: shown as is, and the set no longer counts as 'holds now'
            *all = false;
            const int w = _snprintf_s(out + o, cap - o, _TRUNCATE, "%s%.*s", o > 1 ? "  " : "", (int)(e - i), g + i);
            if (w > 0) o += (size_t)w;
        }
        if (e == i) e++;
        i = e;
        if (o + 2 >= cap) break;
    }
    if (o + 1 < cap) { out[o++] = '}'; out[o] = 0; }
}

static const char* FindNode(const char* p, unsigned* idx, const char** after) {
    for (; *p; p++) {
        if (*p != '[') continue;
        const char* q = p + 1;
        unsigned v = 0;
        int nd = 0;
        while (IsDig(*q) && nd < 6) { v = v * 10 + (unsigned)(*q - '0'); q++; nd++; }
        if (nd && *q == ']') { *idx = v; *after = q + 1; return p; }
    }
    return NULL;
}

// The reason path of the static table, one node per line: "<connector> [idx] Class =need {guards}  <live state>".
static void DrawChain(const char* s, const GPLLMap* m, DWORD self) {
    unsigned idx = 0;
    const char* after = NULL;
    const char* p = FindNode(s, &idx, &after);
    char conn[256];
    AnnotateKeys(s, p ? (size_t)(p - s) : strlen(s), conn, sizeof(conn), m->stepKey);
    int line = 0;
    while (p) {
        // node: name, counter need "=N", guards "{...}"
        const char* q = after;
        char name[48];
        size_t nn = 0;
        while (*q && nn + 1 < sizeof(name) && (IsDig(*q) || (*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') || *q == '_' || *q == '<' || *q == '>')) name[nn++] = *q++;
        name[nn] = 0;
        int need = -1;
        if (*q == '=' && IsDig(q[1])) { need = 0; q++; while (IsDig(*q)) need = need * 10 + (*q++ - '0'); }
        const char* g0 = NULL;
        size_t gl = 0;
        if (*q == '{') { g0 = q; while (*q && *q != '}') q++; if (*q == '}') q++; gl = (size_t)(q - g0); }
        unsigned nidx = 0;
        const char* nafter = NULL;
        const char* np = FindNode(q, &nidx, &nafter);
        // line
        ImGui::PushID(line);
        if (conn[0]) { ImGui::TextColored(kDim, "%s", conn); ImGui::SameLine(); }
        char id[16];
        _snprintf_s(id, sizeof(id), _TRUNCATE, "llc%d", line);
        NodeButton(idx, name, self, id);
        const DWORD t = TrigOf(idx);
        if (need >= 0) {
            ImGui::SameLine();
            const int cnt = t ? CountOf(t) : -1;
            if (cnt >= 0) ImGui::TextColored(cnt >= need ? kGood : kWarn, "%d/%d", cnt, need);
            else ImGui::TextColored(kDim, "needs %d", need);
        }
        if (g0) {
            char gb[256];
            bool all = true;
            AnnotateGuards(g0, gl, gb, sizeof(gb), &all);
            ImGui::SameLine();
            ImGui::TextColored(all ? kGood : kDim, "%s", gb);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", all ? "Every state-key guard holds now." : "Not every state-key guard holds now.");
        }
        NodeLive(idx);
        ImGui::PopID();
        line++;
        // connector to the next node (or the tail), trimmed
        const char* cs = q;
        const char* ce = np ? np : q + strlen(q);
        while (cs < ce && *cs == ' ') cs++;
        AnnotateKeys(cs, (size_t)(ce - cs), conn, sizeof(conn), m->stepKey);
        { size_t n = strlen(conn); while (n && conn[n - 1] == ' ') conn[--n] = 0; }
        p = np; idx = nidx; after = nafter;
        if (line > 24) break;
    }
    if (conn[0]) ImGui::TextColored(kDim, "%s", conn); // result: "=> DOOR A9", "=> step=1 (now 5)", ...
}

static bool GuardsTestKey(const GPLLEdge& ed, DWORD key) {
    const GPLLGuard* g = GPLLEdgeGuards(&ed);
    for (int k = 0; g && k < ed.nGuard; k++) if (g[k].kind == GPLG_STATE && (g[k].key & 0xFFFF) == (key & 0xFFFF)) return true;
    return false;
}

// one line of buttons: every distinct src of the map's edges that pass the filter
enum { KL_READERS, KL_WRITERS };
static void KeyLinkLine(const GPLLMap* m, DWORD key, int mode, DWORD self, int row) {
    const GPLLEdge* E = GPLLMapEdges(m);
    unsigned seen[24];
    int ns = 0;
    for (int i = 0; i < m->nEdge && ns < 24; i++) {
        const GPLLEdge& ed = E[i];
        const bool hit = mode == KL_READERS ? GuardsTestKey(ed, key)
                                            : (ed.kind == GPLE_KEYW && (ed.arg & 0xFFFF) == (key & 0xFFFF));
        if (!hit) continue;
        bool dup = false;
        for (int k = 0; k < ns; k++) if (seen[k] == ed.src) dup = true;
        if (!dup) seen[ns++] = ed.src;
    }
    ImGui::TextColored(kDim, "key %04X (now %d) %s:", key & 0xFFFF, KeyVal(0x42000000u | (key & 0xFFFF)),
                       mode == KL_READERS ? "is tested by" : "is written by");
    if (!ns) { ImGui::SameLine(); ImGui::TextDisabled("(none in this map's table)"); return; }
    for (int k = 0; k < ns; k++) {
        ImGui::SameLine();
        char id[24];
        _snprintf_s(id, sizeof(id), _TRUNCATE, "llk%d_%d", row, k);
        NodeButton(seen[k], NULL, self, id);
    }
}

void GPLevelLogicDraw(const GPLock* lk) {
    if (!lk || !lk->t) return;
    if (!ImGui::CollapsingHeader("Level logic###ollogic", ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (!GPFeatureOk(GF_LEVELLOGIC)) { ImGui::TextColored(kBad, "Level logic refused: %s", GPFeatureWhy(GF_LEVELLOGIC)); return; }
    const DWORD map = MapNow();
    if (map != lk->map) { ImGui::TextDisabled("The level changed since the focus."); return; }
    const GPLLMap* m = GPLLFindMap(map);
    if (!m) { ImGui::TextDisabled("No level-logic table for this map (0x%08X): only the 27 campaign maps have one.", map); return; }
    BuildIdx();
    LLHit h;
    const int r = LookupSEH(lk->t, &h);
    const GPLLEntry* e = r == 1 ? h.e : NULL;
    const unsigned idx = lk->idx;
    const bool dynamic = IsDynamic(lk->t);
    // ---- header ----
    if (e) {
        char fl[256];
        FlagsText(e->flags, fl, sizeof(fl));
        ImGui::TextColored(TierColor(e->tier), "%s", GPLLTierName(e->tier));
        if (ImGui::IsItemHovered()) BadgeTooltip(h);
        ImGui::SameLine();
        ImGui::Text("%s  %s #%u%s", RoleName(e->role), m->name, idx, h.tmpl ? "  (runtime clone: the template's entry)" : "");
        ImGui::SameLine();
        ImGui::TextColored(kDim, "%s", TierWhat(e->tier));
        if (fl[0] || e->audit) ImGui::TextColored(kDim, "%s%s%s%s", fl[0] ? "flags: " : "", fl, e->audit ? "   door audit: " : "", e->audit ? GPLLAuditName(e->audit) : "");
    } else if (dynamic) {
        ImGui::TextDisabled("Runtime-created trigger: no entry of its own (only a TEMPLATE entry would stand in).");
    } else {
        ImGui::TextDisabled("%s #%u: no entry of its own (it reaches nothing on a progression path). What reaches it:", m->name, idx);
    }
    if (m->stepKey)
        ImGui::TextColored(kDim, "Level step key %04X = %d now (%u GATE, %u STEP, %u PHYS entries in %s)", m->stepKey & 0xFFFF, KeyVal(m->stepKey),
                           (unsigned)m->nTier[GPLT_GATE], (unsigned)m->nTier[GPLT_STEP], (unsigned)m->nTier[GPLT_PHYS], m->name);
    // ---- chain (reason path) with live values ----
    if (e && e->reason) {
        ImGui::SeparatorText("Chain (live)");
        DrawChain(GPLLStr(e->reason), m, lk->t);
    }
    // ---- warnings (design "Action warnings on GATE/STEP"), one line each ----
    if (e && TierProgression(e->tier)) {
        const GPLLEdge* O = GPLLOutEdges(m, e);
        bool death = (e->flags & GPLF_DEATH_FIRE) != 0, feedsCounter = false;
        for (int i = 0; O && i < e->nEdge; i++) {
            if ((O[i].kind == GPLE_FIRE && (O[i].how & GPLH_DEATH)) || (O[i].kind == GPLE_SEND && O[i].how == 0x03)) death = true;
            const GPLLEntry* de = O[i].dst != 0xFFFF ? GPLLFindEntry(m, O[i].dst) : NULL;
            if (de && de->role == GPLR_COUNTER) feedsCounter = true;
        }
        if (death) ImGui::TextColored(kWarn, "Despawn (0x21 / 0x79) skips its death outputs: the chain stalls (Kill keeps them).");
        if (feedsCounter) ImGui::TextColored(kWarn, "It feeds a TR_Counter: one message from this panel to the counter also counts +1.");
        if (e->role == GPLR_COUNTER) ImGui::TextColored(kWarn, "TR_Counter: every message counts +1 (0x53 = -1, 0x64 = reset), none while disabled.");
        if (e->role == GPLR_ENEMY) ImGui::TextColored(kWarn, "Instant weaponise / Make dormant skip its reactions; what already fired stays fired.");
        if (e->flags & GPLF_SWAP_UNSAFE) ImGui::TextColored(kWarn, "Respawn as another class breaks progression here (swap unsafe).");
    }
    if (e && (e->flags & GPLF_COUNTER_STARVED)) ImGui::TextColored(kWarn, "Door audit: its counter cannot reach d0 from distinct senders (plausible soft-lock).");
    if (e && (e->flags & GPLF_INFERRED)) ImGui::TextColored(kDim, "The chain uses an INFERRED edge (cutscene, geometry or reflection).");
    // ---- outgoing edges ----
    char hdr[64];
    if (e && e->nEdge) {
        _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "Out: what it does (%u)###llout", (unsigned)e->nEdge);
        if (ImGui::TreeNode(hdr)) {
            const GPLLEdge* O = GPLLOutEdges(m, e);
            if (ImGui::BeginTable("##llot", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
                for (int i = 0; O && i < e->nEdge; i++) {
                    const GPLLEdge& ed = O[i];
                    char et[200], gt[256];
                    bool all = true;
                    EdgeText(ed, et, sizeof(et));
                    GuardsText(ed, gt, sizeof(gt), &all);
                    ImGui::TableNextRow();
                    ImGui::PushID(i);
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextUnformatted(et);
                    ImGui::TableSetColumnIndex(1);
                    if (ed.dst != 0xFFFF) { NodeButton(ed.dst, NULL, lk->t, "llo"); NodeLive(ed.dst); }
                    else ImGui::TextDisabled("-");
                    ImGui::TableSetColumnIndex(2);
                    if (gt[0]) ImGui::TextColored(all ? kGood : kDim, "if %s", gt);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
    }
    // ---- incoming edges (also for triggers without an entry) ----
    const GPLLEdge* E = GPLLMapEdges(m);
    int nIn = 0;
    for (int i = 0; i < m->nEdge; i++) if (E[i].dst == idx) nIn++;
    if (!dynamic) {
        _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "In: what reaches it (%d)###llin", nIn);
        if (ImGui::TreeNodeEx(hdr, e ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!nIn) ImGui::TextDisabled("Nothing in this map's table sends to #%u.", idx);
            else if (ImGui::BeginTable("##llit", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
                for (int i = 0, row = 0; i < m->nEdge && row < 64; i++) {
                    const GPLLEdge& ed = E[i];
                    if (ed.dst != idx) continue;
                    char et[200], gt[256];
                    bool all = true;
                    EdgeText(ed, et, sizeof(et));
                    GuardsText(ed, gt, sizeof(gt), &all);
                    ImGui::TableNextRow();
                    ImGui::PushID(row++);
                    ImGui::TableSetColumnIndex(0);
                    NodeButton(ed.src, NULL, lk->t, "lli");
                    NodeLive(ed.src);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(et);
                    ImGui::TableSetColumnIndex(2);
                    if (gt[0]) ImGui::TextColored(all ? kGood : kDim, "if %s", gt);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }
    }
    // ---- state keys: readers of the keys it writes, writers of the keys its sends test ----
    if (e && e->nEdge) {
        const GPLLEdge* O = GPLLOutEdges(m, e);
        DWORD keys[12];
        int modes[12], nk = 0;
        for (int i = 0; O && i < e->nEdge && nk < 12; i++) {
            if (O[i].kind == GPLE_KEYW && O[i].slot != 0xFF) { keys[nk] = O[i].arg; modes[nk++] = KL_READERS; }
            const GPLLGuard* g = GPLLEdgeGuards(&O[i]);
            for (int k = 0; g && k < O[i].nGuard && nk < 12; k++)
                if (g[k].kind == GPLG_STATE) { keys[nk] = g[k].key; modes[nk++] = KL_WRITERS; }
        }
        int shown = 0;
        for (int i = 0; i < nk; i++) {
            bool dup = false;
            for (int j = 0; j < i; j++) if ((keys[j] & 0xFFFF) == (keys[i] & 0xFFFF) && modes[j] == modes[i]) dup = true;
            if (dup) continue;
            if (!shown++) ImGui::SeparatorText("State keys");
            ImGui::PushID(i);
            KeyLinkLine(m, keys[i], modes[i], lk->t, i);
            ImGui::PopID();
        }
    }
}
