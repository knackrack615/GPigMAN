// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN v9.5 "Vision" rows for the Target tab's Enemy section (generator gen_vision.py).
//   * Engine facts (VERIFIED in the memdump, see the generated gpig_vision.h): XItemHandler_Character ctor 0x538F50 embeds an
//     XCharacterVision at handler+0x568 (call 0x538FCB); XItemHandler_Enemy and its 41 derived classes inherit it. The enemy
//     controller (XController_Enemy, ctrl = *(h+0x510)) holds the authored copy: +0xCC range m, +0xD0 / +0xD4 yaw / pitch half-angle
//     deg, +0xD8 / +0xDC / +0xE0 the secondary cone. The controller Init 0x5B3130 copies the class default table (ctrl vt[44]) into
//     them, gamescript op 0xA5 (0x40A930) / 0xA6 (0x40A9E0) overwrite them, and 0x5B1060 copies them into the handler struct
//     (range as is, degrees x float(pi/180) as radians). CanSee 0x53D910 reads the HANDLER struct, so a live edit writes both.
//   * Which handlers / controllers have the fields is decided by the class-info chain of the live objects (XItemHandler_Enemy,
//     XController_Enemy, sizes, the vision vptr at h+0x568, ctrl+0x18 == h), not by a hand list; gpig_vision.h lists the classes
//     only to check the exe (GPVisionTablesOk).
//   * Gates of CanSee 0x53D910 (VERIFIED): primary range or range2 non-zero, global byte [0x912540] == 0, 3D distance between the
//     item positions (+0xE8 / +0xEC / +0xF0) <= range (the primary range always applies), cone 0x53D2C0 (range >= pi m AND pitch >= pi
//     rad: sphere; else wedge: horizontal distance <= range, |atan2(x, z)| <= yaw, |atan2(y, horizontal)| <= pitch), world ray
//     0x405A40 (INFERRED line of sight). The ring drawn by the overlay is the exact range gate; the cone axes (owner item matrix
//     rows) and the apex (item position; the engine adds a model offset, 0x53D480) are INFERRED.
//   * Writes: the TICK drain only (EOP_VISION through GPQueueEnemy: Focus rule, feature gate, one request per click), own SEH, every
//     fact re-derived from live memory first. Bounds: range 0..1000 m (no engine limit; CanSee squares it in double), angles 0..360 deg
//     (>= 180 deg yaw = every direction; the wedge elevation never exceeds 90 deg, so a pitch >= 90 deg removes the vertical limit and
//     only pitch >= 180 deg with range >= pi m selects the sphere branch).
//   * Threads: the readout, the UI and the overlay shape run on the overlay frame (main thread, reads only, own SEH); the writes run
//     in the TICK drain (main thread). Nothing here keeps a game pointer across ticks.
#include "gpig_internal.h"
#include "gpig_imgui.h"
#include "gpig_vision.h" // generated (gen_vision.py): include in THIS translation unit only
#include <stdio.h>
#include <string.h>
#include <math.h>

static_assert(kGPVBuildTs == 0x4A27C5EFu, "gpig_vision.h is for another exe build");
static_assert(kGPVGenVer >= 1u, "gpig_vision.h gen ver 1 needed: re-run gen_vision.py");

static const ImVec4 kWarnV(1.0f, 0.82f, 0.30f, 1.0f), kDimV(0.65f, 0.65f, 0.65f, 1.0f);

static const DWORD VT_XITEM_V = 0x006F947C; // XItem (rows +0x88 right, +0x98 up, +0xA8 forward, translation +0xB8)
static const float kRangeMax = 1000.0f, kAngleMax = 360.0f;

static inline float RdF(DWORD a) { return *(const volatile float*)a; }
static inline BYTE RdB(DWORD a) { return *(const volatile BYTE*)a; }
static inline WORD RdW(DWORD a) { return *(const volatile WORD*)a; }
static bool FinF(float v) { return v == v && v < 3.0e38f && v > -3.0e38f; }
static bool InText(DWORD p) { return p >= 0x00401000 && p < 0x006F0000; }
static bool InData(DWORD p) { return p >= 0x006F2000 && p < 0x00B78000; }
static double DegToRadK() { double k; memcpy(&k, &kGPVDegToRadBits, 8); return k; }
// the 0x5B1060 conversions: degrees -> radians (float * float(pi/180) in double, narrowed); op 0xA5 centimetres -> metres
static float EngineRad(float deg) { return (float)((double)deg * DegToRadK()); }
static float EngineMetres(int cm) { return (float)((double)(float)cm / kGPVCentiDiv); }

// vt[0] of every handler / controller class is `mov eax, imm32; ret` (class-info getter)
static DWORD CiOfVt(DWORD vt) {
    if (vt < 0x00401000 || vt >= 0x00B78000) return 0;
    const DWORD f = Rd(vt);
    if (!InText(f) || RdB(f) != 0xB8 || RdB(f + 5) != 0xC3) return 0;
    const DWORD ci = Rd(f + 1);
    return InData(ci) ? ci : 0;
}
static bool ChainHas(DWORD ci, DWORD want) {
    for (int i = 0; ci && i < 16; i++, ci = Rd(ci)) if (ci == want) return true;
    return false;
}
static void ReadName(DWORD ci, char* out, size_t cap) { // class-info +4 -> ASCII name (caller holds an SEH frame)
    out[0] = 0;
    const DWORD p = Rd(ci + 4);
    if (!InData(p)) return;
    size_t n = 0;
    for (; n + 1 < cap; n++) {
        const BYTE c = RdB(p + (DWORD)n);
        if (c < 0x20 || c > 0x7E) break;
        out[n] = (char)c;
    }
    out[n] = 0;
}
// class default table of a controller vtable: vt[44] is `mov eax, table; ret` for all 41 classes (gpig_vision.h); 0 = other shape
static DWORD DefaultTableOf(DWORD cvt) {
    const DWORD g = Rd(cvt + 0xB0);
    if (!InText(g) || RdB(g) != 0xB8 || RdB(g + 5) != 0xC3) return 0;
    const DWORD t = Rd(g + 1);
    return InData(t) ? t : 0;
}

// ============================================================================================
// Readout (overlay frame / MCP; reads only)
// ============================================================================================
static void SetWhy(GPVisionFacts* f, const char* why) { strncpy_s(f->why, sizeof(f->why), why, _TRUNCATE); }

static void ScriptRowsFor(GPVisionFacts* f, WORD idx) {
    f->nRows = 0;
    f->mapOk = false;
    const DWORD map = Rd(kGPVMapHashVA);
    const GPVMap* m = GPVFindMap(map);
    if (!m) return;
    f->mapOk = true;
    for (int i = m->first; i < m->first + m->n && f->nRows < 8; i++) {
        const GPVScript& s = kGPVScripts[i];
        if (s.idx != idx) continue;
        GPVScriptRow& r = f->rows[f->nRows++];
        r.idx = s.idx; r.kind = s.kind; r.flags = s.flags; r.entry = s.entry; r.line = s.line; r.p1 = s.p1; r.p2 = s.p2; r.p3 = s.p3;
        strncpy_s(r.proc, sizeof(r.proc), s.proc, _TRUNCATE);
    }
}

// authored = class default overlaid with the unconditional oncreate op 0xA5 rows in program order: range = p1 / 100 (always),
// yaw = p2 and pitch = p3 only when > 0 (0x40A9A8 / 0x40A9BB). Fills f->aOk / av / src.
static void BuildAuthored(GPVisionFacts* f) {
    f->aOk = false;
    f->src[0] = 0;
    size_t n = 0;
    char* s = f->src;
    const size_t cap = sizeof(f->src);
    float a[3] = {0, 0, 0};
    bool have = false;
    if (f->dflOk) { a[0] = f->dv[0]; a[1] = f->dv[1]; a[2] = f->dv[2]; have = true; }
    int applied = 0, cond = 0, other = 0, var = 0, a6 = 0;
    char rowTxt[160] = "";
    for (int i = 0; i < f->nRows; i++) {
        const GPVScriptRow& r = f->rows[i];
        const bool isA6 = (r.kind & 1) != 0;
        if (isA6) { a6++; continue; }
        if (r.kind == 2) { other++; continue; }
        if (r.flags & (2 | 4 | 8)) { var++; continue; }
        if (r.flags & 1) { cond++; continue; }
        a[0] = EngineMetres(r.p1);
        if (r.p2 > 0) a[1] = (float)r.p2;
        if (r.p3 > 0) a[2] = (float)r.p3;
        have = true;
        applied++;
        _snprintf_s(rowTxt, sizeof(rowTxt), _TRUNCATE, "op 0xA5 p1=%d p2=%d p3=%d (oncreate, line %d)", r.p1, r.p2, r.p3, (int)r.line);
    }
    if (!have) { _snprintf_s(s, cap, _TRUNCATE, "no class default table readable and no unconditional oncreate op 0xA5"); return; }
    f->aOk = true;
    f->av[0] = a[0]; f->av[1] = a[1]; f->av[2] = a[2];
    if (applied) {
        n = (size_t)_snprintf_s(s, cap, _TRUNCATE, "gamescript %s: range p1/100", rowTxt);
        _snprintf_s(s + n, cap - n, _TRUNCATE, "; yaw / pitch p2 / p3 only when > 0, else the class default (%.0f / %.0f)", f->dflOk ? f->dv[1] : 0.0f,
                    f->dflOk ? f->dv[2] : 0.0f);
    } else {
        _snprintf_s(s, cap, _TRUNCATE, "%s", f->placed ? (f->mapOk ? "class default (no unconditional oncreate op 0xA5 for this trigger)"
                                                                   : "class default (no table for this map)")
                                                        : "class default (runtime-created trigger: no authored row)");
    }
    n = strlen(s);
    if (cond) { _snprintf_s(s + n, cap - n, _TRUNCATE, "; %d guarded oncreate op 0xA5 not applied (IF-guarded: the guard decides)", cond); n = strlen(s); }
    if (other) { _snprintf_s(s + n, cap - n, _TRUNCATE, "; %d op 0xA5 in another proc (runs when that proc does)", other); n = strlen(s); }
    if (var) { _snprintf_s(s + n, cap - n, _TRUNCATE, "; %d op 0xA5 with a script variable (not static)", var); n = strlen(s); }
    if (a6) _snprintf_s(s + n, cap - n, _TRUNCATE, "; %d op 0xA6 (secondary cone)", a6);
}

static int ReadCore(DWORD t, DWORD tVt, DWORD sub, WORD idx, GPVisionFacts* f) {
    memset(f, 0, sizeof(*f));
    f->t = t;
    int ty = -1;
    if (!t || !GPTrigValidEx(t, &ty)) { SetWhy(f, "the trigger is not live"); return 0; }
    if (Rd(t) != tVt || Rd(t + 0x104) != sub || RdW(t + kGPVTrigIdxOff) != idx) { SetWhy(f, "the trigger changed (focus again)"); return 0; }
    if (!GPIsMOType(ty)) { SetWhy(f, "not an MO_ trigger"); return 0; }
    f->placed = Rd(t + 0xFC) == (DWORD)ty; // +0xFC = the type index for map triggers, 0 for runtime-created ones
    const DWORD item = Rd(t + 0xE8);
    if (item < 0x10000 || Rd(item + 0x14C) != t || (RdW(item + 0x10) & 0x10)) { SetWhy(f, "not spawned (no body)"); return 0; }
    f->item = item;
    const DWORD h = Rd(item + 0x144);
    if (h < 0x10000) { SetWhy(f, "the body has no handler"); return 0; }
    f->h = h;
    const DWORD hci = CiOfVt(Rd(h));
    if (!hci || !ChainHas(hci, kGPVEnemyHCi)) { SetWhy(f, "the handler is not an XItemHandler_Enemy (no controller fields)"); return 0; }
    ReadName(hci, f->hName, sizeof(f->hName));
    if (Rd(hci + 8) < kGPVHandlerMinSize || Rd(h + kGPVVisionOff) != kGPVVisionVt) { SetWhy(f, "the handler has no XCharacterVision at +0x568"); return 0; }
    const DWORD c = Rd(h + 0x510);
    if (c < 0x10000) { SetWhy(f, "the handler has no controller"); return 0; }
    f->ctrl = c;
    const DWORD cvt = Rd(c);
    const DWORD cci = CiOfVt(cvt);
    if (!cci || !ChainHas(cci, kGPVEnemyCCi) || Rd(cci + 8) < kGPVCtrlMinSize || Rd(c + 0x18) != h) {
        SetWhy(f, "the controller is not an XController_Enemy of this handler");
        return 0;
    }
    ReadName(cci, f->cName, sizeof(f->cName));
    // controller (authored copy) and handler struct (what CanSee reads)
    f->cv[0] = RdF(c + kGPVCtrlRange); f->cv[1] = RdF(c + kGPVCtrlYaw); f->cv[2] = RdF(c + kGPVCtrlPitch);
    f->cv[3] = RdF(c + kGPVCtrlRange2); f->cv[4] = RdF(c + kGPVCtrlYaw2); f->cv[5] = RdF(c + kGPVCtrlPitch2);
    const double toDeg = 1.0 / DegToRadK();
    f->hv[0] = RdF(h + kGPVHRange);
    f->hv[1] = (float)((double)RdF(h + kGPVHYaw) * toDeg);
    f->hv[2] = (float)((double)RdF(h + kGPVHPitch) * toDeg);
    f->hv[3] = RdF(h + kGPVHRange2);
    f->hv[4] = (float)((double)RdF(h + kGPVHYaw2) * toDeg);
    f->hv[5] = (float)((double)RdF(h + kGPVHPitch2) * toDeg);
    f->id = Rd(c + kGPVCtrlId);
    for (int i = 0; i < 6; i++) if (!FinF(f->cv[i]) || !FinF(f->hv[i])) { SetWhy(f, "a vision field is not a finite float"); return 0; }
    f->match = true;
    for (int i = 0; i < 6; i++) {
        const float tol = i % 3 == 0 ? 1e-3f * (1.0f + fabsf(f->cv[i])) : 0.02f;
        if (fabsf(f->hv[i] - f->cv[i]) > tol) f->match = false;
    }
    // class default (ctrl vt[44] table)
    const DWORD tb = DefaultTableOf(cvt);
    if (tb) {
        f->dTable = tb;
        f->dv[0] = RdF(tb + 4); f->dv[1] = RdF(tb + 8); f->dv[2] = RdF(tb + 12);
        f->dv[3] = RdF(tb + 0x10); f->dv[4] = RdF(tb + 0x14); f->dv[5] = RdF(tb + 0x18);
        f->dflOk = true;
        for (int i = 0; i < 6; i++) if (!FinF(f->dv[i])) f->dflOk = false;
    }
    if (f->placed) ScriptRowsFor(f, idx);
    BuildAuthored(f);
    // geometry (overlay): the item logic position CanSee's range gate uses (+0xE8..0xF0), the XItem matrix rows for the cone axes
    f->pos[0] = RdF(item + 0xE8); f->pos[1] = RdF(item + 0xEC); f->pos[2] = RdF(item + 0xF0);
    f->posOk = FinF(f->pos[0]) && FinF(f->pos[1]) && FinF(f->pos[2]);
    if (Rd(item) == VT_XITEM_V) {
        f->xitem = true;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++) {
                f->ax[r][k] = RdF(item + 0x88 + 0x10 * (DWORD)r + 4 * (DWORD)k);
                if (!FinF(f->ax[r][k])) f->xitem = false;
            }
    }
    f->ok = true;
    return 1;
}

int GPVisionRead(DWORD t, DWORD tVt, DWORD sub, WORD idx, GPVisionFacts* f) {
    __try {
        return ReadCore(t, tVt, sub, idx, f);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        f->ok = false;
        SetWhy(f, "game memory not readable");
        return -1;
    }
}

const char* GPVisionCheckValue(int field, float v) {
    if (!FinF(v)) return "not a finite number";
    if (field == GPVIS_RANGE) return (v >= 0.0f && v <= kRangeMax) ? NULL : "range must be 0..1000 m (0 = no sight)";
    if (field == GPVIS_YAW || field == GPVIS_PITCH) return (v >= 0.0f && v <= kAngleMax) ? NULL : "angle must be 0..360 deg (>= 180 yaw = every direction)";
    return NULL;
}

// "" = the Vision rows can act (the same gates the TICK re-checks); else why not
static const char* VisionWhy(const GPVisionFacts& f, int flow) {
    if (!GPFeatureOk(GF_VISION)) return GPFeatureWhy(GF_VISION);
    if (flow != 3) return "only while playing (game flow 3): close the visor / unpause";
    if (!f.ok) return f.why[0] ? f.why : "not readable";
    return "";
}

// ============================================================================================
// TICK op (EOP_VISION): ia = GPVIS_* field, fa = value (GPEnemyRunOp)
// ============================================================================================
static void FieldText(int field, char* buf, size_t cap) {
    const char* nm = field == GPVIS_RANGE ? "range" : field == GPVIS_YAW ? "yaw" : field == GPVIS_PITCH ? "pitch" : "reset";
    strncpy_s(buf, cap, nm, _TRUNCATE);
}

static int RunSEH(const GPEnemyRef& r, int field, float v, char* msg, size_t cap) { // 1 = done, 0 = refused (msg), -1 = exception
    __try {
        GPVisionFacts f;
        if (ReadCore(r.t, r.tVt, r.sub, r.idx, &f) != 1) { _snprintf_s(msg, cap, _TRUNCATE, "refused: %s", f.why); return 0; }
        float w[3] = {f.cv[0], f.cv[1], f.cv[2]};
        if (field == GPVIS_RESET) {
            if (!f.aOk) { strncpy_s(msg, cap, "refused: no authored values (no class default table)", _TRUNCATE); return 0; }
            w[0] = f.av[0]; w[1] = f.av[1]; w[2] = f.av[2];
        } else {
            const char* bad = GPVisionCheckValue(field, v);
            if (bad) { _snprintf_s(msg, cap, _TRUNCATE, "refused: %s", bad); return 0; }
            w[field] = v;
        }
        for (int i = 0; i < 3; i++) {
            const char* bad = GPVisionCheckValue(i, w[i]);
            if (bad) { _snprintf_s(msg, cap, _TRUNCATE, "refused: authored value %d: %s", i, bad); return 0; }
        }
        // both copies: controller (authored deg / m) and handler struct (m / radians, the 0x5B1060 conversion)
        const DWORD c = f.ctrl, h = f.h;
        if (field == GPVIS_RESET || field == GPVIS_RANGE) { *(volatile float*)(c + kGPVCtrlRange) = w[0]; *(volatile float*)(h + kGPVHRange) = w[0]; }
        if (field == GPVIS_RESET || field == GPVIS_YAW) { *(volatile float*)(c + kGPVCtrlYaw) = w[1]; *(volatile float*)(h + kGPVHYaw) = EngineRad(w[1]); }
        if (field == GPVIS_RESET || field == GPVIS_PITCH) { *(volatile float*)(c + kGPVCtrlPitch) = w[2]; *(volatile float*)(h + kGPVHPitch) = EngineRad(w[2]); }
        GPVisionFacts g;
        const int ok2 = ReadCore(r.t, r.tVt, r.sub, r.idx, &g);
        const char* cn = strncmp(f.hName, "XItemHandler_Enemy", 18) == 0 && f.hName[18] ? f.hName + 18 : f.hName; // short class name
        _snprintf_s(msg, cap, _TRUNCATE, "#%u %s %s: %.2f -> %.2f m, %.1f -> %.1f / %.1f -> %.1f deg; read back %.2f / %.1f / %.1f, handler %s controller",
                    (unsigned)r.idx, cn, field == GPVIS_RESET ? "reset" : field == GPVIS_RANGE ? "range" : field == GPVIS_YAW ? "yaw" : "pitch",
                    f.cv[0], w[0], f.cv[1], w[1], f.cv[2], w[2], ok2 == 1 ? g.hv[0] : -1.0f, ok2 == 1 ? g.hv[1] : -1.0f, ok2 == 1 ? g.hv[2] : -1.0f,
                    ok2 == 1 && g.match ? "matches" : "DIFFERS from");
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strncpy_s(msg, cap, "exception while reading / writing the vision fields", _TRUNCATE);
        return -1;
    }
}

void GPVisionRunOp(const GPEnemyRef& r, int field, float v) {
    char what[32];
    FieldText(field, what, sizeof(what));
    if (GetCurrentThreadId() != g_mainTid || GameFlowId() != 3) { GPLogNow("vision %s refused: not in the TICK drain", what); return; }
    if (field < 0 || field >= GPVIS_NFIELDS) { GPLogNow("vision refused: bad field %d", field); return; }
    char msg[640];
    msg[0] = 0;
    const int res = RunSEH(r, field, v, msg, sizeof(msg));
    if (res == 1) GPObjLogLine("vision %.185s", msg);
    else GPLogNow("vision %s on #%u %s: %s", what, (unsigned)r.idx, res == 0 ? "not run" : "ABORTED", msg);
}

// ============================================================================================
// Tables vs the exe (CheckSignatures): class-infos, default tables, the vision vptr
// ============================================================================================
static int TablesSEH(char* why, size_t cap) {
    __try {
        if (Rd(kGPVEnemyHCi) != kGPVCharCi || Rd(kGPVEnemyHCi + 8) < kGPVHandlerMinSize) { strncpy_s(why, cap, "XItemHandler_Enemy class-info differs", _TRUNCATE); return 0; }
        if (Rd(kGPVEnemyCCi + 8) != kGPVCtrlMinSize) { strncpy_s(why, cap, "XController_Enemy class-info differs", _TRUNCATE); return 0; }
        if (CiOfVt(kGPVVisionVt) != 0x0070BF50u || Rd(0x0070BF50u + 8) != 0x38) { strncpy_s(why, cap, "XCharacterVision class-info differs", _TRUNCATE); return 0; }
        for (int i = 0; i < kGPVHandlerN; i++) {
            const GPVHandlerCls& h = kGPVHandlers[i];
            if (Rd(h.ci) != h.parent || Rd(h.ci + 8) != h.size || !ChainHas(h.ci, kGPVEnemyHCi)) {
                _snprintf_s(why, cap, _TRUNCATE, "handler class %s differs", h.name);
                return 0;
            }
        }
        for (int i = 0; i < kGPVCtrlN; i++) {
            const GPVCtrlCls& c = kGPVCtrls[i];
            const DWORD tb = DefaultTableOf(c.vt);
            if (CiOfVt(c.vt) != c.ci || Rd(c.ci) != c.parent || Rd(c.ci + 8) != c.size || !ChainHas(c.ci, kGPVEnemyCCi) || tb != c.table ||
                Rd(tb) != c.id || RdF(tb + 4) != c.range || RdF(tb + 8) != c.yaw || RdF(tb + 12) != c.pitch || RdF(tb + 0x10) != c.range2 ||
                RdF(tb + 0x14) != c.yaw2 || RdF(tb + 0x18) != c.pitch2 || RdB(tb + 0x20) != c.flag) {
                _snprintf_s(why, cap, _TRUNCATE, "controller class %s differs", c.name);
                return 0;
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        strncpy_s(why, cap, "exception while checking the vision tables", _TRUNCATE);
        return 0;
    }
}

bool GPVisionTablesOk(const char** why) {
    static char buf[96];
    buf[0] = 0;
    const bool ok = TablesSEH(buf, sizeof(buf)) == 1;
    *why = buf;
    return ok;
}

// ============================================================================================
// World shape (overlay frame, menu open): polylines of the range gate and the cone, drawn by gpig_highlight.cpp
// ============================================================================================
static GPVisionShape g_shape; // main thread (overlay frame) only

static void AddSeg(GPVisionShape* s, const float* a, const float* b, int kind) {
    if (s->n >= GPVS_MAX) return;
    GPVisionSeg& g = s->seg[s->n++];
    for (int k = 0; k < 3; k++) { g.a[k] = a[k]; g.b[k] = b[k]; }
    g.kind = (BYTE)kind;
}
static void AddPoly(GPVisionShape* s, const float (*pts)[3], int n, int kind) {
    for (int i = 0; i + 1 < n; i++) AddSeg(s, pts[i], pts[i + 1], kind);
}
// point on the sphere of radius r around o: direction cos(e) * (sin(a) * X + cos(a) * Z) + sin(e) * Y
static void Dir(const float o[3], const float ax[3][3], float r, float a, float e, float* out) {
    const float ca = cosf(a), sa = sinf(a), ce = cosf(e), se = sinf(e);
    for (int k = 0; k < 3; k++) out[k] = o[k] + r * (ce * (sa * ax[0][k] + ca * ax[2][k]) + se * ax[1][k]);
}
// arc: azimuth a0..a1 at elevation e (azimuthal = true), or elevation e0..e1 at azimuth a (false)
static void Arc(GPVisionShape* s, const float o[3], const float ax[3][3], float r, bool azimuthal, float fixed, float v0, float v1, int kind) {
    int n = (int)ceilf(fabsf(v1 - v0) / 0.2618f); // 15 degree steps
    if (n < 2) n = 2;
    if (n > 48) n = 48;
    float pts[49][3];
    for (int i = 0; i <= n; i++) {
        const float v = v0 + (v1 - v0) * (float)i / (float)n;
        if (azimuthal) Dir(o, ax, r, v, fixed, pts[i]); else Dir(o, ax, r, fixed, v, pts[i]);
    }
    AddPoly(s, pts, n + 1, kind);
}
static void ConeShape(GPVisionShape* s, const float o[3], const float ax[3][3], float r, float yaw, float pitch, int kind) {
    const float kPi = 3.14159265f, kHalf = 1.57079633f;
    if (!(r > 0.0f)) return;
    if (r >= kPi && pitch >= kPi) { // sphere branch of 0x53D2C0: three great circles
        Arc(s, o, ax, r, true, 0.0f, -kPi, kPi, kind);
        Arc(s, o, ax, r, false, 0.0f, -kPi, kPi, kind);
        Arc(s, o, ax, r, false, kHalf, -kPi, kPi, kind);
        return;
    }
    const float Y = yaw > kPi ? kPi : yaw, P = pitch > kHalf ? kHalf : pitch; // elevation = atan2(y, horizontal) never exceeds 90 deg
    Arc(s, o, ax, r, true, 0.0f, -Y, Y, kind);
    if (P > 0.02f) {
        Arc(s, o, ax, r, true, P, -Y, Y, kind);
        Arc(s, o, ax, r, true, -P, -Y, Y, kind);
    }
    if (Y < kPi - 0.02f && P > 0.02f) {
        Arc(s, o, ax, r, false, Y, -P, P, kind);
        Arc(s, o, ax, r, false, -Y, -P, P, kind);
        for (int sy = -1; sy <= 1; sy += 2)
            for (int se = -1; se <= 1; se += 2) { float c[3]; Dir(o, ax, r, sy * Y, se * P, c); AddSeg(s, o, c, kind); }
    } else if (Y >= kPi - 0.02f && P > 0.02f) { // full yaw: two meridians so the band reads as a volume
        Arc(s, o, ax, r, false, 0.0f, -P, P, kind);
        Arc(s, o, ax, r, false, kPi, -P, P, kind);
    }
    float fwd[3];
    Dir(o, ax, r, 0.0f, 0.0f, fwd);
    AddSeg(s, o, fwd, kind);
}

static int ShapeCore(const GPLock& lk, GPVisionShape* s) {
    GPVisionFacts f;
    s->n = 0;
    s->ok = false;
    if (ReadCore(lk.t, lk.tVt, lk.sub, lk.idx, &f) != 1 || !f.posOk) return 0;
    for (int k = 0; k < 3; k++) s->apex[k] = f.pos[k];
    s->range = f.hv[0]; s->yaw = f.hv[1]; s->pitch = f.hv[2]; s->range2 = f.hv[3];
    s->match = f.match;
    s->haveAxes = f.xitem;
    const float kRad = (float)DegToRadK();
    // range ring: the exact CanSee gate 3 (3D distance <= range from the item position), drawn as the horizontal circle
    if (f.hv[0] > 0.0f) {
        const float world[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        Arc(s, f.pos, world, f.hv[0], true, 0.0f, -3.14159265f, 3.14159265f, 0);
    }
    if (f.xitem) {
        float ax[3][3];
        for (int r = 0; r < 3; r++) {
            const float l = sqrtf(f.ax[r][0] * f.ax[r][0] + f.ax[r][1] * f.ax[r][1] + f.ax[r][2] * f.ax[r][2]);
            if (!(l > 1e-4f)) { s->haveAxes = false; break; }
            for (int k = 0; k < 3; k++) ax[r][k] = f.ax[r][k] / l;
        }
        if (s->haveAxes) {
            ConeShape(s, f.pos, ax, f.hv[0], f.hv[1] * kRad, f.hv[2] * kRad, 1);
            if (f.hv[3] > 0.0f) ConeShape(s, f.pos, ax, f.hv[3] < f.hv[0] ? f.hv[3] : f.hv[0], f.hv[4] * kRad, f.hv[5] * kRad, 2);
        }
    }
    s->ok = true;
    return 1;
}

const GPVisionShape* GPVisionShapeNow(const GPLock& lk) {
    __try {
        return ShapeCore(lk, &g_shape) == 1 ? &g_shape : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

// ============================================================================================
// Rows for the assistant link (entity.actions): keys 0xC0000 range (value metres), 0xC0001 yaw, 0xC0002 pitch (degrees), 0xC0003 reset
// ============================================================================================
int GPVisionRows(DWORD t, DWORD tVt, DWORD sub, WORD idx, int flow, GPVisionRowView* out, int max) {
    if (max < GPVIS_NFIELDS) return 0;
    GPVisionFacts f;
    GPVisionRead(t, tVt, sub, idx, &f);
    const char* why = VisionWhy(f, flow);
    static const char* const kLabel[GPVIS_NFIELDS] = {"Vision range (m)", "Vision yaw half-angle (deg)", "Vision pitch half-angle (deg)", "Vision reset to authored"};
    static const char* const kValue[GPVIS_NFIELDS] = {"metres 0..1000 (0 = no sight)", "degrees 0..360", "degrees 0..360", "none"};
    for (int i = 0; i < GPVIS_NFIELDS; i++) {
        GPVisionRowView& r = out[i];
        memset(&r, 0, sizeof(r));
        r.key = (DWORD)(GPVIS_KEY + i);
        strncpy_s(r.label, sizeof(r.label), kLabel[i], _TRUNCATE);
        r.value = kValue[i];
        strncpy_s(r.why, sizeof(r.why), why, _TRUNCATE);
        if (f.ok) {
            if (i == GPVIS_RESET) {
                _snprintf_s(r.note, sizeof(r.note), _TRUNCATE, "current %.2f m / %.1f / %.1f deg; authored %.2f m / %.1f / %.1f deg. %s", f.hv[0], f.hv[1], f.hv[2],
                            f.aOk ? f.av[0] : 0.0f, f.aOk ? f.av[1] : 0.0f, f.aOk ? f.av[2] : 0.0f, f.src);
                if (!r.why[0] && !f.aOk) strncpy_s(r.why, sizeof(r.why), "no authored values (no class default table)", _TRUNCATE);
            } else {
                _snprintf_s(r.note, sizeof(r.note), _TRUNCATE, "current %.2f%s (controller %.2f); authored %.2f. Writes the handler struct and the controller (CanSee reads the handler).",
                            f.hv[i], i == 0 ? " m" : " deg", f.cv[i], f.aOk ? f.av[i] : 0.0f);
            }
        }
    }
    return GPVIS_NFIELDS;
}

// ============================================================================================
// UI: the Vision block of the Target tab's Enemy section (overlay frame)
// ============================================================================================
static float g_in[3] = {0, 0, 0};          // edit fields (range, yaw, pitch)
static bool g_dirty[3] = {false, false, false};
static DWORD g_inSerial = 0, g_inT = 0;

static void FieldRow(int field, const GPVisionFacts& f, const GPEnemyRef& ref, const char* why, const char* name, const char* unit, float sc) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(name);
    ImGui::TableSetColumnIndex(1);
    ImGui::Text("%.2f", f.hv[field]);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("handler struct (what CanSee reads). Controller copy: %.2f%s", f.cv[field], unit);
    ImGui::TableSetColumnIndex(2);
    if (f.aOk) ImGui::Text("%.2f", f.av[field]); else ImGui::TextDisabled("-");
    ImGui::TableSetColumnIndex(3);
    char id[32];
    _snprintf_s(id, sizeof(id), _TRUNCATE, "##vin%d", field);
    ImGui::SetNextItemWidth(90.0f * sc);
    if (!g_dirty[field]) g_in[field] = f.hv[field];
    if (ImGui::InputFloat(id, &g_in[field], 0.0f, 0.0f, "%.2f")) g_dirty[field] = true;
    if (ImGui::IsItemActive()) g_dirty[field] = true;
    ImGui::TableSetColumnIndex(4);
    const char* bad = GPVisionCheckValue(field, g_in[field]);
    const char* w = why[0] ? why : bad ? bad : "";
    char lb[32];
    _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Set###vset%d", field);
    if (GPOpButton(lb, w, 52.0f * sc)) {
        if (GPQueueEnemy(ref, EOP_VISION, field, g_in[field])) g_dirty[field] = false;
    }
}

void GPVisionDrawBlock(const GPLock* lk, const GPEnemyRef& ref) {
    if (!lk || !lk->t) return;
    ImGui::PushID("evis");
    const bool open = ImGui::CollapsingHeader("Vision###evision");
    if (!open) { ImGui::PopID(); return; }
    const float sc = GPOverlayScaleNow();
    if (g_inSerial != lk->serial || g_inT != lk->t) { g_inSerial = lk->serial; g_inT = lk->t; g_dirty[0] = g_dirty[1] = g_dirty[2] = false; }
    GPVisionFacts f;
    GPVisionRead(lk->t, lk->tVt, lk->sub, lk->idx, &f);
    const int flow = GameFlowId();
    const char* why = VisionWhy(f, flow);
    if (!f.ok) {
        ImGui::TextColored(kDimV, "No vision rows: %s", f.why[0] ? f.why : (!GPFeatureOk(GF_VISION) ? GPFeatureWhy(GF_VISION) : "not readable"));
        ImGui::PopID();
        return;
    }
    ImGui::TextColored(kDimV, "%s embeds XCharacterVision at +0x568; %s holds the authored values (ctrl +0xCC / +0xD0 / +0xD4). CanSee reads the handler copy; Set writes both.",
                       f.hName, f.cName);
    if (ImGui::BeginTable("##visn", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthFixed, 170.0f * sc);
        ImGui::TableSetupColumn("current", ImGuiTableColumnFlags_WidthFixed, 70.0f * sc);
        ImGui::TableSetupColumn("authored", ImGuiTableColumnFlags_WidthFixed, 70.0f * sc);
        ImGui::TableSetupColumn("edit", ImGuiTableColumnFlags_WidthFixed, 100.0f * sc);
        ImGui::TableSetupColumn("go", ImGuiTableColumnFlags_WidthFixed, 60.0f * sc);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("current");
        ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("authored");
        FieldRow(GPVIS_RANGE, f, ref, why, "Range (m)", " m", sc);
        FieldRow(GPVIS_YAW, f, ref, why, "Yaw half-angle (deg)", " deg", sc);
        FieldRow(GPVIS_PITCH, f, ref, why, "Pitch half-angle (deg)", " deg", sc);
        ImGui::TableNextRow(); // secondary cone: read-only (shown whenever the row exists so the table never changes height)
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("Secondary cone (read only)");
        ImGui::TableSetColumnIndex(1);
        if (f.hv[3] != 0.0f || f.hv[4] != 0.0f || f.hv[5] != 0.0f) ImGui::Text("%.2f m", f.hv[3]); else ImGui::TextDisabled("off");
        ImGui::TableSetColumnIndex(2);
        if (f.hv[3] != 0.0f || f.hv[4] != 0.0f || f.hv[5] != 0.0f) ImGui::Text("%.0f / %.0f deg", f.hv[4], f.hv[5]);
        ImGui::EndTable();
    }
    // fixed lines (the same four every frame while focused, so nothing moves under the mouse)
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(kDimV, "Source: %s", f.src);
    if (f.dflOk) ImGui::TextColored(kDimV, "Class default (%s vt[44] table 0x%08X): %.2f m / %.0f / %.0f deg; script op 0xA5 overwrites it at oncreate.", f.cName, (unsigned)f.dTable, f.dv[0], f.dv[1], f.dv[2]);
    else ImGui::TextColored(kDimV, "Class default: no readable table (ctrl vt[44])");
    const char* warn = !f.match ? "The handler copy differs from the controller (another writer set only one): Set writes both."
                       : (f.hv[0] <= 0.0f && f.hv[3] <= 0.0f) ? "Range 0: CanSee fails its first gate (no sight through this vision component)." : " ";
    ImGui::TextColored(kWarnV, "%s", warn);
    ImGui::PopTextWrapPos();
    char rb[48];
    _snprintf_s(rb, sizeof(rb), _TRUNCATE, "Reset to authored###vreset");
    const char* rw = why[0] ? why : !f.aOk ? "no authored values (no class default table)" : "";
    if (GPOpButton(rb, rw, 0.0f)) GPQueueEnemy(ref, EOP_VISION, GPVIS_RESET, 0.0f);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Writes the authored range / yaw / pitch (%.2f m / %.1f / %.1f deg) = the class default overlaid with the unconditional oncreate op 0xA5 of this trigger.",
                          f.aOk ? f.av[0] : 0.0f, f.aOk ? f.av[1] : 0.0f, f.aOk ? f.av[2] : 0.0f);
    ImGui::SameLine();
    bool d = g_gp.visionDraw != 0;
    if (ImGui::Checkbox("Draw the range ring and cone (menu open)###vdraw", &d)) g_gp.visionDraw = d ? 1 : 0; // = Settings [Overlay] VisionShape (live; Save writes it)
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("While the menu is open the focused enemy shows its range (exact CanSee gate: 3D distance between the item positions) as a ring and its yaw / pitch\n"
                          "cone (axes = the owner item's matrix, INFERRED; the engine adds a model offset to the apex). Overlay only: nothing is written to the game.");
    if (!GPFeatureOk(GF_HL_BOX)) { // v9.5 fix: the shape is drawn by the highlight box path (gpig_highlight.cpp GPVisionDrawWorld)
        ImGui::SameLine();
        ImGui::TextColored(kDimV, "not drawn: %s", GPFeatureWhy(GF_HL_BOX));
    }
    ImGui::PopID();
}
