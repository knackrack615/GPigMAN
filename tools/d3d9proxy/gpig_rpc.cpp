// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP link, layer 1 (proxy v9.4 / GPigMAN v1.6). See gpig_rpc.h.
// v1.6 (impl-3): built against the v9.3c+ overlay only. Lock rule (user answer 2026-11-09, v9.3c): every action on an
// entity (entity.invoke / .message / .mode, enemy.op, jump.to) acts on the shared lock only, as in the Target tab; anything
// else answers target_invalid "focus.set it first" (GPQueueEnemy / GPQueueObj and the TICK drain enforce it too). New rows
// from the v9.3c tab: device power (op 0x85 setter, EOP_DEVICE_POWER), the controller's engine-entry messages, and
// Experimental "Respawn as <variant>" (gpig_objact.cpp GPObjXVariantsOf; the job despawns with 0x21 since impl-2).
//
// Threads:
//   * pipe thread (GPRpcThread): \\.\pipe\gpigman (byte mode, 1 instance, overlapped, FILE_FLAG_FIRST_PIPE_INSTANCE,
//     PIPE_REJECT_REMOTE_CLIENTS, SD O:<user SID>D:P(A;;GA;;;SY)(A;;GA;;;<user SID>) built with advapi32 loaded at run time),
//     frames "GPM1" + jsonLen + binLen, JSON-RPC 2.0, the RT_PIPE handlers (no engine access except SEH-guarded mem.*),
//     deadlines, the bridge auto-start (job object, KILL_ON_JOB_CLOSE). Never touches D3D, ImGui or the GPReq queue.
//   * main thread, Present hook (GPRpcPresent): every engine read (READ rows), every action's validation + enqueue
//     (ACT rows -> GPQueue / GPQueueEnemy / GPQueueObj / gpig_player.cpp request slots, i.e. the overlay's own TICK path
//     and gates), mem.write, tap install/remove, events and the mode/death/spawn watcher. GPRpcCapturePresent:
//     frame.capture and vr.capture.
//   * main thread, TICK (gpig_core.cpp Drain): GPRpcClaim / GPRpcOnReqDone around requests that carry an rpc serial.
// A call is never reported "timed out" if it ran: only the waiting states (QUEUED, WAIT_TICK, WAIT_FRAMES) can be
// cancelled, and the main thread claims a call with a CAS before running it (D5).
// Every write / action / RAW call is logged to gforce_fix.log with "[MCP]" (GPLogV tag while a call runs on the main
// thread) and appears in the Action log + the event stream; client text is only ever a %s argument.
// imgui/ is vendored and untouched; this TU uses the public ImGui API only (badge + Settings status lines).
#include "gpig_rpc.h"
#include "gpig_vr.h" // vr.status (VrSnapshot of g_vr; read-only)
#include "gpigman.h"
#include "gpig_sigs.h"
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#if defined(_MSC_VER)
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)
#define GP_RETADDR() _ReturnAddress()
#else
#define GP_RETADDR() __builtin_return_address(0)
#endif
// Overlay generation: v9.3c+ only (unified picker GPGatherPick / GPPickFilter, GPGather(s), lock-only GPGatherEnemy(s, ref),
// Clear stored = OOP_CLEAR_STORED). v1.6 removed the v9.3b.1 branches (GPCrosshairPickMode, GPGather(s, pick, lock),
// EOP_CLEAR_STORED are gone from the overlay); gpig_internal.h defines GPIG_PICKER_V15 1 (integration guide, step 2).
#if !defined(GPIG_PICKER_V15) || !GPIG_PICKER_V15
#error "gpig_rpc.cpp needs the v9.3c+ unified picker: gpig_internal.h must define GPIG_PICKER_V15 1"
#endif

// ============================================================================================
// Constants (addresses: 2009-06-04 Steam GForce.exe, PE ts 0x4A27C5EF)
// ============================================================================================
static const DWORD kMapHash = 0x008FC8C4;      // current map file hash
static const DWORD kPlayer = 0x00912AA4;       // controlled character item
static const DWORD kRegCount = 0x00912B90;     // Init registry count / array (placed triggers)
static const DWORD kRegArr = 0x00912B94;
static const DWORD kScriptVt = 0x006F2764;     // XGameScriptMain (gpig_objact.cpp kScriptVt, ctor 0x408C1B)
static const DWORD kMsgBase = 0x41080000;      // trigger message base (gpig_objact.cpp kMsg)
static const DWORD kCamItem = 0x00915750;      // main camera item: [+0x144] = XItemHandler_CameraX (vt 0x70B7EC)
static const DWORD kCamHVt = 0x0070B7EC;
static const DWORD kDisplay = 0x0099B5EC;      // XDisplay*: +0xA / +0xC u16 display size
static const DWORD kGameWnd = 0x00912784;      // XGameWnd*: +0x3F8 world camera (+0x1C eye, +0x2C target, +0x3C up)
static const DWORD kExeTs = 0x4A27C5EF;
static const DWORD kTextLo = 0x00401000, kTextHi = 0x006F2000; // .text (gen_vt7.py section table)
static const DWORD kRdataHi = 0x008F9000;                       // .rdata end (rounded to the .data start)

enum { RPC_PROTO = 1 };
static const DWORD kMagic = 0x314D5047;       // "GPM1"
enum { kMaxJsonIn = 1 << 20, kMaxJsonOut = 4 << 20, kMaxBin = 16 << 20 };
enum { kMaxCalls = 64, kMaxInflight = 16, kMaxMainQ = 32, kMaxRpcReqs = 8 };
enum { RK_READ = 0, RK_ACT, RK_RAW_READ, RK_RAW_WRITE };
enum { RT_PIPE = 0, RT_PRESENT, RT_TICK, RT_FRAME, RT_CAPTURE };
enum { RF_CONFIRM_MAYBE = 1, RF_CONFIRM_ALWAYS = 2, RF_DESTRUCTIVE = 4, RF_DRYRUN = 8, RF_ALWAYSLOAD = 16, RF_BIGRESULT = 32,
       RF_FLOW3 = 64, RF_USER_PROMPT = 128 };
// error codes (design 1.4)
enum {
    E_PARSE = -32700, E_INVALID = -32600, E_NOMETHOD = -32601, E_PARAMS = -32602, E_INTERNAL = -32603,
    E_FEATURE = -32001, E_CONFIRM = -32002, E_STATE = -32003, E_TARGET = -32004, E_TIMEOUT = -32005, E_REFUSED = -32006,
    E_BUSY = -32007, E_DISABLED = -32008, E_MEMFAULT = -32009, E_STOPPING = -32010, E_EXCEPTION = -32011, E_EXPIRED = -32012
};
static const char* ErrName(int c) {
    switch (c) {
    case E_PARSE: return "parse_error"; case E_INVALID: return "invalid_request"; case E_NOMETHOD: return "method_not_found";
    case E_PARAMS: return "invalid_params"; case E_INTERNAL: return "internal"; case E_FEATURE: return "feature_disabled";
    case E_CONFIRM: return "confirm_required"; case E_STATE: return "wrong_state"; case E_TARGET: return "target_invalid";
    case E_TIMEOUT: return "timeout"; case E_REFUSED: return "refused"; case E_BUSY: return "busy";
    case E_DISABLED: return "disabled_by_user"; case E_MEMFAULT: return "memory_fault"; case E_STOPPING: return "server_stopping";
    case E_EXCEPTION: return "exception"; case E_EXPIRED: return "expired";
    }
    return "error";
}

static inline BYTE Rb(DWORD a) { return *(const volatile BYTE*)a; }
static inline WORD Rw(DWORD a) { return *(const volatile WORD*)a; }
static inline float Rf(DWORD a) { return *(const volatile float*)a; }
static inline bool Fin(float f) { return f == f && f > -3.0e38f && f < 3.0e38f; }
static bool InText(DWORD p) { return p >= kTextLo && p < kTextHi; }
// Bounded copies that TRUNCATE (review 2026-11-10): strcpy_s / strcat_s / swprintf_s call the CRT invalid-parameter
// handler on overflow; this DLL installs none, so an over-long string would fast-fail GForce.exe (SEH cannot catch it).
static void SCpy(char* d, size_t cap, const char* s) { if (d && cap) strncpy_s(d, cap, s ? s : "", _TRUNCATE); }
static void SCat(char* d, size_t cap, const char* s) { if (d && cap) strncat_s(d, cap, s ? s : "", _TRUNCATE); }

// ============================================================================================
// Private heap (calls, JSON buffers, binary frames)
// ============================================================================================
static HANDLE g_heap = NULL;
static void* HAlloc(SIZE_T n) { return g_heap ? HeapAlloc(g_heap, 0, n ? n : 1) : NULL; }
static void* HRealloc(void* p, SIZE_T n) { return p ? HeapReAlloc(g_heap, 0, p, n ? n : 1) : HAlloc(n); }
static void HFree(void* p) { if (p && g_heap) HeapFree(g_heap, 0, p); }

// ============================================================================================
// JSON writer (UTF-8; game strings are escaped byte-wise: any non-printable-ASCII byte -> \u00XX)
// ============================================================================================
struct JW {
    char* p; DWORD n, cap, limit; bool oom;
    int depth; bool first[68]; bool afterKey;
};
static void JwInit(JW* w, DWORD limit) { memset(w, 0, sizeof(*w)); w->limit = limit ? limit : kMaxJsonOut; w->first[0] = true; }
static void JwFree(JW* w) { HFree(w->p); w->p = NULL; w->n = w->cap = 0; }
static void JwReset(JW* w) { w->n = 0; w->oom = false; w->depth = 0; w->first[0] = true; w->afterKey = false; }
static void JwRaw(JW* w, const char* s, DWORD len) {
    if (w->oom) return;
    const DWORD need = w->n + len + 1;
    if (need > w->cap) {
        if (need > w->limit + 64) { w->oom = true; return; }
        DWORD nc = w->cap ? w->cap : 256;
        while (nc < need) nc *= 2;
        if (nc > w->limit + 64) nc = w->limit + 64;
        char* np = (char*)HRealloc(w->p, nc);
        if (!np) { w->oom = true; return; }
        w->p = np;
        w->cap = nc;
    }
    memcpy(w->p + w->n, s, len);
    w->n += len;
    w->p[w->n] = 0;
}
static void JwRawS(JW* w, const char* s) { JwRaw(w, s, (DWORD)strlen(s)); }
static void JwSep(JW* w) {
    if (w->afterKey) { w->afterKey = false; return; }
    if (!w->first[w->depth]) JwRaw(w, ",", 1);
    w->first[w->depth] = false;
}
static void JwOpen(JW* w, char c) {
    JwSep(w);
    JwRaw(w, &c, 1);
    if (w->depth < 66) w->depth++;
    w->first[w->depth] = true;
}
static void JwClose(JW* w, char c) {
    JwRaw(w, &c, 1);
    if (w->depth > 0) w->depth--;
}
static void JwObj(JW* w) { JwOpen(w, '{'); }
static void JwEnd(JW* w) { JwClose(w, '}'); }
static void JwArr(JW* w) { JwOpen(w, '['); }
static void JwEndA(JW* w) { JwClose(w, ']'); }
static int Utf8Len(const BYTE* s, int left) { // length of a well-formed UTF-8 sequence at s (2..4), 0 = not one
    const BYTE c = s[0];
    const int n = c >= 0xF0 && c <= 0xF4 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
    if (!n || n > left) return 0;
    for (int k = 1; k < n; k++) if ((s[k] & 0xC0) != 0x80) return 0;
    if (n == 3 && ((c == 0xE0 && s[1] < 0xA0) || (c == 0xED && s[1] >= 0xA0))) return 0; // overlong / surrogate
    if (n == 4 && ((c == 0xF0 && s[1] < 0x90) || (c == 0xF4 && s[1] >= 0x90))) return 0; // overlong / > U+10FFFF
    return n;
}
// Well-formed UTF-8 passes through; any other byte that is not printable ASCII is escaped as \u00XX (= its Latin-1 /
// Windows-1252 reading, which is what a stray byte in a game string means).
static void JwStrBody(JW* w, const char* s, int len) {
    static const char hx[] = "0123456789ABCDEF";
    JwRaw(w, "\"", 1);
    int run = 0;
    for (int i = 0; i < len; i++) {
        const BYTE c = (BYTE)s[i];
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') { run++; continue; }
        if (c >= 0x80) {
            const int u = Utf8Len((const BYTE*)s + i, len - i);
            if (u) { run += u; i += u - 1; continue; }
        }
        if (run) JwRaw(w, s + i - run, (DWORD)run);
        run = 0;
        if (c == '"') JwRaw(w, "\\\"", 2);
        else if (c == '\\') JwRaw(w, "\\\\", 2);
        else if (c == '\n') JwRaw(w, "\\n", 2);
        else if (c == '\t') JwRaw(w, "\\t", 2);
        else if (c == '\r') JwRaw(w, "\\r", 2);
        else { char e[6] = {'\\', 'u', '0', '0', hx[c >> 4], hx[c & 15]}; JwRaw(w, e, 6); }
    }
    if (run) JwRaw(w, s + len - run, (DWORD)run);
    JwRaw(w, "\"", 1);
}
static void JwStrN(JW* w, const char* s, int len) { JwSep(w); JwStrBody(w, s ? s : "", s ? len : 0); }
static void JwStr(JW* w, const char* s) { JwStrN(w, s ? s : "", s ? (int)strlen(s) : 0); }
static void JwKey(JW* w, const char* k) { JwSep(w); JwStrBody(w, k, (int)strlen(k)); JwRaw(w, ":", 1); w->afterKey = true; }
static void JwInt(JW* w, long long v) { char b[32]; _snprintf_s(b, sizeof(b), _TRUNCATE, "%lld", v); JwSep(w); JwRawS(w, b); }
static void JwU(JW* w, DWORD v) { JwInt(w, (long long)v); }
static void JwHex(JW* w, DWORD v) { char b[16]; _snprintf_s(b, sizeof(b), _TRUNCATE, "\"0x%08X\"", v); JwSep(w); JwRawS(w, b); }
static void JwF(JW* w, double v) {
    JwSep(w);
    if (!(v == v) || v > 1e300 || v < -1e300) { JwRaw(w, "null", 4); return; }
    char b[40];
    _snprintf_s(b, sizeof(b), _TRUNCATE, "%.6g", v);
    for (char* q = b; *q; q++) if (*q == ',') *q = '.'; // never a locale comma
    JwRawS(w, b);
}
static void JwB(JW* w, bool v) { JwSep(w); JwRawS(w, v ? "true" : "false"); }
static void JwNull(JW* w) { JwSep(w); JwRaw(w, "null", 4); }
static void JwKS(JW* w, const char* k, const char* s) { JwKey(w, k); JwStr(w, s); }
static void JwKI(JW* w, const char* k, long long v) { JwKey(w, k); JwInt(w, v); }
static void JwKH(JW* w, const char* k, DWORD v) { JwKey(w, k); JwHex(w, v); }
static void JwKF(JW* w, const char* k, double v) { JwKey(w, k); JwF(w, v); }
static void JwKB(JW* w, const char* k, bool v) { JwKey(w, k); JwB(w, v); }
static void JwKV3(JW* w, const char* k, const float* v) { JwKey(w, k); JwArr(w); for (int i = 0; i < 3; i++) JwF(w, v[i]); JwEndA(w); }
static void JwFmt(JW* w, const char* k, const char* fmt, ...) { // key + formatted string value
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    JwKS(w, k, b);
}

// ============================================================================================
// JSON reader: strict RFC 8259 subset into a node array (indices), UTF-8 checked, \u + surrogates, depth <= 64,
// duplicate keys rejected, numbers exact for integers up to 2^63 (no locale dependence).
// ============================================================================================
enum { JT_NULL = 0, JT_FALSE, JT_TRUE, JT_NUM, JT_STR, JT_ARR, JT_OBJ };
struct JNode { BYTE type; bool isInt; WORD pad; int key, keyLen; int s, sLen; double d; long long i; int first, next, count; };
struct JDoc { JNode* n; int nn, cap; char* sb; int sbn, sbcap; const char* err; int root; };
struct JParse { const char* p; const char* e; JDoc* d; int depth; };

static void JDocFree(JDoc* d) { HFree(d->n); HFree(d->sb); memset(d, 0, sizeof(*d)); d->root = -1; }
static int JNew(JParse* P, int type) {
    JDoc* d = P->d;
    if (d->nn >= d->cap) { d->err = "too many JSON values"; return -1; }
    JNode& x = d->n[d->nn];
    memset(&x, 0, sizeof(x));
    x.type = (BYTE)type; x.key = -1; x.first = -1; x.next = -1;
    return d->nn++;
}
static void JWs(JParse* P) { while (P->p < P->e && (*P->p == ' ' || *P->p == '\t' || *P->p == '\n' || *P->p == '\r')) P->p++; }
static bool JPut(JParse* P, BYTE c) {
    if (P->d->sbn >= P->d->sbcap) { P->d->err = "string buffer"; return false; }
    P->d->sb[P->d->sbn++] = (char)c;
    return true;
}
static bool JPutCp(JParse* P, DWORD cp) {
    if (cp < 0x80) return JPut(P, (BYTE)cp);
    if (cp < 0x800) return JPut(P, (BYTE)(0xC0 | (cp >> 6))) && JPut(P, (BYTE)(0x80 | (cp & 0x3F)));
    if (cp < 0x10000) return JPut(P, (BYTE)(0xE0 | (cp >> 12))) && JPut(P, (BYTE)(0x80 | ((cp >> 6) & 0x3F))) && JPut(P, (BYTE)(0x80 | (cp & 0x3F)));
    return JPut(P, (BYTE)(0xF0 | (cp >> 18))) && JPut(P, (BYTE)(0x80 | ((cp >> 12) & 0x3F))) && JPut(P, (BYTE)(0x80 | ((cp >> 6) & 0x3F))) &&
           JPut(P, (BYTE)(0x80 | (cp & 0x3F)));
}
static int JHex4(const char* s) {
    int v = 0;
    for (int k = 0; k < 4; k++) {
        const char c = s[k];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}
static bool JStr(JParse* P, int* off, int* len) { // at '"'
    P->p++;
    *off = P->d->sbn;
    while (P->p < P->e) {
        const BYTE c = (BYTE)*P->p;
        if (c == '"') { P->p++; *len = P->d->sbn - *off; return JPut(P, 0); }
        if (c < 0x20) { P->d->err = "control character in a string"; return false; }
        if (c == '\\') {
            if (P->e - P->p < 2) break;
            const char x = P->p[1];
            P->p += 2;
            DWORD cp;
            switch (x) {
            case '"': cp = '"'; break; case '\\': cp = '\\'; break; case '/': cp = '/'; break; case 'b': cp = 8; break;
            case 'f': cp = 12; break; case 'n': cp = 10; break; case 'r': cp = 13; break; case 't': cp = 9; break;
            case 'u': {
                if (P->e - P->p < 4) { P->d->err = "bad \\u escape"; return false; }
                int v = JHex4(P->p);
                if (v < 0) { P->d->err = "bad \\u escape"; return false; }
                P->p += 4;
                cp = (DWORD)v;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (P->e - P->p < 6 || P->p[0] != '\\' || P->p[1] != 'u') { P->d->err = "lone surrogate"; return false; }
                    const int lo = JHex4(P->p + 2);
                    if (lo < 0xDC00 || lo > 0xDFFF) { P->d->err = "lone surrogate"; return false; }
                    P->p += 6;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + ((DWORD)lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) { P->d->err = "lone surrogate"; return false; }
                break;
            }
            default: P->d->err = "bad escape"; return false;
            }
            if (!JPutCp(P, cp)) return false;
            continue;
        }
        if (c < 0x80) { if (!JPut(P, c)) return false; P->p++; continue; }
        // strict UTF-8 (no overlongs, no surrogates, <= U+10FFFF)
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : -1;
        if (n < 0 || c > 0xF4 || P->e - P->p < n + 1) { P->d->err = "invalid UTF-8"; return false; }
        DWORD cp = c & (n == 1 ? 0x1F : n == 2 ? 0x0F : 0x07);
        for (int k = 1; k <= n; k++) {
            const BYTE cc = (BYTE)P->p[k];
            if ((cc & 0xC0) != 0x80) { P->d->err = "invalid UTF-8"; return false; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((n == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) || (n == 3 && (cp < 0x10000 || cp > 0x10FFFF))) {
            P->d->err = "invalid UTF-8";
            return false;
        }
        for (int k = 0; k <= n; k++) if (!JPut(P, (BYTE)P->p[k])) return false;
        P->p += n + 1;
    }
    P->d->err = "unterminated string";
    return false;
}
static int JValue(JParse* P);
static int JNumber(JParse* P) {
    const char* s = P->p;
    bool neg = false;
    if (P->p < P->e && *P->p == '-') { neg = true; P->p++; }
    if (P->p >= P->e || *P->p < '0' || *P->p > '9') { P->d->err = "bad number"; return -1; }
    if (*P->p == '0' && P->p + 1 < P->e && P->p[1] >= '0' && P->p[1] <= '9') { P->d->err = "leading zero"; return -1; }
    unsigned long long m = 0;
    int digits = 0, exp10 = 0;
    bool intOk = true;
    while (P->p < P->e && *P->p >= '0' && *P->p <= '9') {
        if (digits < 19) { m = m * 10 + (unsigned)(*P->p - '0'); digits++; }
        else { exp10++; intOk = false; }
        P->p++;
    }
    if (P->p < P->e && *P->p == '.') {
        intOk = false;
        P->p++;
        if (P->p >= P->e || *P->p < '0' || *P->p > '9') { P->d->err = "bad number"; return -1; }
        while (P->p < P->e && *P->p >= '0' && *P->p <= '9') {
            if (digits < 19) { m = m * 10 + (unsigned)(*P->p - '0'); digits++; exp10--; }
            P->p++;
        }
    }
    if (P->p < P->e && (*P->p == 'e' || *P->p == 'E')) {
        intOk = false;
        P->p++;
        bool en = false;
        if (P->p < P->e && (*P->p == '+' || *P->p == '-')) { en = *P->p == '-'; P->p++; }
        if (P->p >= P->e || *P->p < '0' || *P->p > '9') { P->d->err = "bad exponent"; return -1; }
        int ev = 0;
        while (P->p < P->e && *P->p >= '0' && *P->p <= '9') { if (ev < 10000) ev = ev * 10 + (*P->p - '0'); P->p++; }
        exp10 += en ? -ev : ev;
    }
    const int k = JNew(P, JT_NUM);
    if (k < 0) return -1;
    JNode& x = P->d->n[k];
    double d = (double)m;
    if (exp10 > 0) d *= pow(10.0, (double)exp10);
    else if (exp10 < 0) d /= pow(10.0, (double)-exp10);
    x.d = neg ? -d : d;
    if (intOk && m <= 0x7FFFFFFFFFFFFFFFull) { x.isInt = true; x.i = neg ? -(long long)m : (long long)m; }
    (void)s;
    return k;
}
static bool JLit(JParse* P, const char* lit) {
    const size_t n = strlen(lit);
    if ((size_t)(P->e - P->p) < n || memcmp(P->p, lit, n) != 0) { P->d->err = "bad literal"; return false; }
    P->p += n;
    return true;
}
static int JValue(JParse* P) {
    JWs(P);
    if (P->p >= P->e) { P->d->err = "unexpected end"; return -1; }
    const char c = *P->p;
    if (c == '{' || c == '[') {
        const bool obj = c == '{';
        if (++P->depth > 64) { P->d->err = "nesting deeper than 64"; return -1; }
        const int k = JNew(P, obj ? JT_OBJ : JT_ARR);
        if (k < 0) return -1;
        P->p++;
        JWs(P);
        int last = -1;
        if (P->p < P->e && *P->p == (obj ? '}' : ']')) { P->p++; P->depth--; return k; }
        for (;;) {
            int ko = -1, kl = 0;
            if (obj) {
                JWs(P);
                if (P->p >= P->e || *P->p != '"') { P->d->err = "expected a key"; return -1; }
                if (!JStr(P, &ko, &kl)) return -1;
                // duplicate key check (bridge and proxy must read the same request)
                for (int q = P->d->n[k].first; q >= 0; q = P->d->n[q].next)
                    if (P->d->n[q].keyLen == kl && memcmp(P->d->sb + P->d->n[q].key, P->d->sb + ko, (size_t)kl) == 0) {
                        P->d->err = "duplicate key";
                        return -1;
                    }
                JWs(P);
                if (P->p >= P->e || *P->p != ':') { P->d->err = "expected ':'"; return -1; }
                P->p++;
            }
            const int v = JValue(P);
            if (v < 0) return -1;
            P->d->n[v].key = ko;
            P->d->n[v].keyLen = kl;
            if (last < 0) P->d->n[k].first = v; else P->d->n[last].next = v;
            last = v;
            P->d->n[k].count++;
            JWs(P);
            if (P->p >= P->e) { P->d->err = "unexpected end"; return -1; }
            if (*P->p == ',') { P->p++; continue; }
            if (*P->p == (obj ? '}' : ']')) { P->p++; break; }
            P->d->err = "expected ',' or a close bracket";
            return -1;
        }
        P->depth--;
        return k;
    }
    if (c == '"') {
        const int k = JNew(P, JT_STR);
        if (k < 0) return -1;
        int o = 0, l = 0;
        if (!JStr(P, &o, &l)) return -1;
        P->d->n[k].s = o;
        P->d->n[k].sLen = l;
        return k;
    }
    if (c == 't') { if (!JLit(P, "true")) return -1; return JNew(P, JT_TRUE); }
    if (c == 'f') { if (!JLit(P, "false")) return -1; return JNew(P, JT_FALSE); }
    if (c == 'n') { if (!JLit(P, "null")) return -1; return JNew(P, JT_NULL); }
    if (c == '-' || (c >= '0' && c <= '9')) return JNumber(P);
    P->d->err = "unexpected character";
    return -1;
}
// Parses text[0..len) into d (allocations on the private heap). false = d->err set.
static bool JParseDoc(JDoc* d, const char* text, int len) {
    memset(d, 0, sizeof(*d));
    d->root = -1;
    d->cap = len + 8 < 65536 ? len + 8 : 65536;
    d->n = (JNode*)HAlloc(sizeof(JNode) * (SIZE_T)d->cap);
    d->sbcap = len + 16;
    d->sb = (char*)HAlloc((SIZE_T)d->sbcap);
    if (!d->n || !d->sb) { d->err = "out of memory"; return false; }
    JParse P = {text, text + len, d, 0};
    const int r = JValue(&P);
    if (r < 0) return false;
    JWs(&P);
    if (P.p != P.e) { d->err = "trailing data"; return false; }
    d->root = r;
    return true;
}
static const JNode* JN(const JDoc* d, int k) { return (d && k >= 0 && k < d->nn) ? &d->n[k] : NULL; }
static const char* JS(const JDoc* d, const JNode* x) { return x ? d->sb + x->s : ""; }
static int JGet(const JDoc* d, int obj, const char* key) {
    const JNode* o = JN(d, obj);
    if (!o || o->type != JT_OBJ) return -1;
    const int kl = (int)strlen(key);
    for (int q = o->first; q >= 0; q = d->n[q].next)
        if (d->n[q].keyLen == kl && memcmp(d->sb + d->n[q].key, key, (size_t)kl) == 0) return q;
    return -1;
}
static bool JKeyIs(const JDoc* d, int k, const char* s) {
    const JNode* x = JN(d, k);
    return x && x->key >= 0 && strcmp(d->sb + x->key, s) == 0;
}
// "0x..." / decimal string or a JSON integer -> DWORD
static bool JAddr(const JDoc* d, int k, DWORD* out) {
    const JNode* x = JN(d, k);
    if (!x) return false;
    if (x->type == JT_NUM) {
        if (!x->isInt || x->i < 0 || x->i > 0xFFFFFFFFll) return false;
        *out = (DWORD)x->i;
        return true;
    }
    if (x->type != JT_STR || x->sLen < 1 || x->sLen > 12) return false;
    const char* s = d->sb + x->s;
    if (s[0] < '0' || s[0] > '9') return false; // no sign / space (strtoul would wrap "-1" to 0xFFFFFFFF)
    const bool hex = s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    if (x->sLen > 10) return false; // "0x" + 8 hex digits / 10 decimal digits
    char* end = NULL;
    const unsigned long long v = _strtoui64(s, &end, hex ? 16 : 10);
    if (!end || *end || v > 0xFFFFFFFFull) return false;
    *out = (DWORD)v;
    return true;
}
// Compact re-serialisation of a parsed node (audit summaries; review 2026-11-10). Depth-bounded.
static void JwNode(JW* w, const JDoc* d, int k, int depth) {
    const JNode* x = JN(d, k);
    if (!x || depth > 16) { JwNull(w); return; }
    switch (x->type) {
    case JT_NULL: JwNull(w); break;
    case JT_FALSE: JwB(w, false); break;
    case JT_TRUE: JwB(w, true); break;
    case JT_NUM: if (x->isInt) JwInt(w, x->i); else JwF(w, x->d); break;
    case JT_STR: JwStrN(w, d->sb + x->s, x->sLen); break;
    case JT_ARR:
        JwArr(w);
        for (int q = x->first; q >= 0 && !w->oom; q = d->n[q].next) JwNode(w, d, q, depth + 1);
        JwEndA(w);
        break;
    default:
        JwObj(w);
        for (int q = x->first; q >= 0 && !w->oom; q = d->n[q].next) { JwKey(w, d->sb + d->n[q].key); JwNode(w, d, q, depth + 1); }
        JwEnd(w);
        break;
    }
}

// ============================================================================================
// Registry types (the table itself is Methods() at the end of the file)
// ============================================================================================
struct GPRpcCall;
typedef int (*RpcFn)(GPRpcCall* c); // 0 = finished (result or error filled), 1 = pending (TICK / frames)
struct RpcMethod {
    const char* name;    // lowercase [a-z0-9._] <= 32 chars; the bridge maps '.' to '_' (tool gpig_<name>)
    const char* summary; // <= 100 chars: first line of the MCP tool description
    const char* desc;    // semantics, confirm rule, flows
    const char* params;  // JSON Schema (object, properties, required, additionalProperties:false; no root combinators)
    const char* result;  // result shape note (text)
    BYTE kind, thread; short feature; WORD flags; WORD timeoutMs;
    RpcFn fn;
};
static const RpcMethod* Methods(int* n);
enum { kMaxProps = 24 };
enum { PT_OBJ = 1, PT_ARR = 2, PT_STR = 4, PT_INT = 8, PT_NUM = 16, PT_BOOL = 32, PT_NULL = 64 };
struct RowMeta { bool ok; int nProps; char prop[kMaxProps][24]; BYTE types[kMaxProps]; DWORD required; char why[96]; };
static RowMeta g_meta[96];
static int g_nMethods = 0;
static DWORD g_methodsHash = 0;

// ============================================================================================
// Call slots (static pool; serial = GPReq.rpcId, unique for the process lifetime)
// ============================================================================================
enum { CS_FREE = 0, CS_NEW, CS_QUEUED, CS_RUNNING, CS_WAIT_TICK, CS_RUNNING_TICK, CS_WAIT_FRAMES, CS_DONE, CS_CANCELLED };
enum { CF_PIPE_DONE = 1, CF_MAIN_DONE = 2 };
enum { kCapLines = 24, kCapLen = 168 };
struct GPRpcCall {
    volatile LONG state, flags;
    DWORD serial; long long id; int mi; DWORD t0, deadline, conn;
    JDoc doc; int params;                  // request (immutable after the pipe thread parsed it)
    JW res;                                // result object (written by the handler's thread while it owns the call)
    int err; char msg[200]; JW data;       // error: code, message, data object
    BYTE* bin; DWORD binLen;               // binary payload (frame.capture / vr.capture), freed with the slot
    char cap[kCapLines][kCapLen]; int ncap; // main-thread log lines captured while the call ran (claim .. done)
    int outCode; char outText[200]; bool outSet; // central refusal points (GPRpcSetOutcome)
    int stage; DWORD sx[8]; float fx[8];   // handler scratch for multi-step calls
    char stageName[16];                    // timeout data: "queued" / "tick" / "frames"
    char audit[168];                       // ACT / RAW: "<method> <params>" (<= 160 printable chars) for the logs (review 2026-11-10)
    char spawn[448];                       // v9.5 spmcp: JSON object of the record a claimed spawn.create made (GPRpcOnSpawnEvent), "" = none
};
static GPRpcCall g_calls[kMaxCalls];
static volatile LONG g_serial = 0;
static GPRpcCall* g_cur = NULL;            // main thread: call whose handler / claimed request runs now
static volatile LONG g_rpcEnqueueId = 0;   // main thread: serial stamped on GPReqs queued by a handler

static void CallFree(GPRpcCall* c) {
    JDocFree(&c->doc);
    JwFree(&c->res);
    JwFree(&c->data);
    HFree(c->bin);
    c->bin = NULL;
    c->binLen = 0;
    c->serial = 0;
    MemoryBarrier();
    InterlockedExchange(&c->state, CS_FREE);
}
static void CallRelease(GPRpcCall* c, LONG flag) {
    const LONG f = InterlockedOr(&c->flags, flag) | flag;
    if ((f & (CF_PIPE_DONE | CF_MAIN_DONE)) == (CF_PIPE_DONE | CF_MAIN_DONE) && !(f & 4)) {
        if (!(InterlockedOr(&c->flags, 4) & 4)) CallFree(c);
    }
}
static GPRpcCall* CallBySerial(DWORD serial) {
    if (!serial) return NULL;
    for (int i = 0; i < kMaxCalls; i++)
        if (g_calls[i].serial == serial && g_calls[i].state != CS_FREE) return &g_calls[i];
    return NULL;
}
static void CallError(GPRpcCall* c, int code, const char* fmt, ...) {
    c->err = code;
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(c->msg, sizeof(c->msg), _TRUNCATE, fmt, ap);
    va_end(ap);
}
// error data object helpers: DataBegin() opens {"k":..., then the caller adds keys; DataEnd closes
static JW* DataBegin(GPRpcCall* c) { JwReset(&c->data); JwObj(&c->data); return &c->data; }
static void DataEnd(GPRpcCall* c) { JwEnd(&c->data); }

// ============================================================================================
// Shared state
// ============================================================================================
static bool g_inited = false;
static CRITICAL_SECTION g_qCs;             // main queue + done queue
static GPRpcCall* g_mainQ[kMaxMainQ];
static int g_mainQn = 0;
struct DoneEnt { GPRpcCall* c; DWORD serial; }; // serial recorded at push: a slot freed + reused meanwhile is skipped
static DoneEnt g_doneE[kMaxCalls * 2];
static int g_doneEn = 0;
static HANDLE g_evWake = NULL;             // auto-reset: state change / done / stop
static volatile LONG g_wantServer = 0;     // [MCP] Server (applier)
static volatile LONG g_allowActions = 1;   // [MCP] AllowActions
static volatile LONG g_rawWrite = 0;       // [MCP] RawWrite
static volatile LONG g_autoStart = 0;      // [MCP] BridgeAutoStart
static volatile LONG g_tapWanted = 0;      // [MCP] MessageTap (installed at the next Present)
static volatile LONG g_kick = 0;           // Settings "Disconnect client"
static volatile LONG g_faultLatch = 0;     // 3 RPC exceptions within 10 s: server latched off until toggled
// v1.6 fix (review 2026-11-10): an OVERLAY fault (g_gpFault, latched until the game restarts) takes the in-game kill switch
// away (no Settings tab, no "Disconnect client", no badge), so the link drops to observe only: ACT / RAW_WRITE calls are
// refused at the pipe, in RunMain and at the TICK claim, and GPRpcPresent answers the queued ones once. Reads keep working
// (status / log.tail help diagnose the fault). The [MCP] rows and g_allowActions / g_rawWrite are not changed.
static const char kOvFaultWhy[] = "the overlay latched off after a fault (no in-game kill switch until the game restarts): observe only";
static inline bool OvFaultBlocks(int kind) { return g_gpFault != 0 && (kind == RK_ACT || kind == RK_RAW_WRITE); }
static volatile LONG g_listening = 0, g_connected = 0, g_verified = 0;
static volatile LONG g_conn = 0;           // connection generation
static volatile LONG g_lastPresent = 0;    // GetTickCount of the last Present (pipe thread: "game not presenting")
static volatile LONG g_frame = 0;          // Present counter
static volatile LONG g_cFlow = -1, g_cMap = 0, g_cTick = 0; // cached flow / map (written each Present)
static volatile LONG g_inflight = 0, g_total = 0;
static DWORD g_srvStart = 0;
static DWORD g_excTicks[3];                // last RPC exceptions (fault latch)
static int g_excN = 0;

// client / indicator info (pipe thread writes, main thread draws)
static CRITICAL_SECTION g_infoCs;
struct RpcInfo {
    DWORD pipePid; char pipeImage[96]; char session[16]; char client[64]; char remote[48]; char lastTool[48];
    char lastMethod[48]; DWORD lastSerial, lastTick, lastActTick, lastRawTick, notifyTick; char lastErr[128];
    DWORD autoPid; char bridge[160];
};
static RpcInfo g_info;
static void InfoErr(const char* fmt, ...) {
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    EnterCriticalSection(&g_infoCs);
    SCpy(g_info.lastErr, sizeof(g_info.lastErr), b);
    LeaveCriticalSection(&g_infoCs);
}

// ============================================================================================
// Escaping for event fragments / log arguments (client text is never a format string)
// ============================================================================================
static void EscInto(char* out, size_t cap, const char* s, int maxIn) { // JSON string body, no quotes
    static const char hx[] = "0123456789ABCDEF";
    size_t n = 0;
    for (int i = 0; s && s[i] && (maxIn < 0 || i < maxIn) && n + 7 < cap; i++) {
        const BYTE c = (BYTE)s[i];
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\') out[n++] = (char)c;
        else if (c == '"' || c == '\\') { out[n++] = '\\'; out[n++] = (char)c; }
        else { out[n++] = '\\'; out[n++] = 'u'; out[n++] = '0'; out[n++] = '0'; out[n++] = hx[c >> 4]; out[n++] = hx[c & 15]; }
    }
    if (cap) out[n < cap ? n : cap - 1] = 0;
}
static void Printable(char* out, size_t cap, const char* s, int maxIn) { // log-safe copy: non-printables -> '?'
    size_t n = 0;
    for (int i = 0; s && s[i] && (maxIn < 0 || i < maxIn) && n + 1 < cap; i++) {
        const BYTE c = (BYTE)s[i];
        out[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    if (cap) out[n] = 0;
}
// Audit summary of a call's params (review 2026-11-10: the old line printed the first 160 bytes of the whole frame, so the
// JSON-RPC envelope pushed target / key / op / confirm out of the log). Re-serialised compact JSON, <= 160 printable chars.
static void ParamsSummary(const JDoc* d, int params, char* out, size_t cap) {
    if (params < 0) { SCpy(out, cap, "{}"); return; }
    JW w;
    JwInit(&w, 2048);
    JwNode(&w, d, params, 0);
    const bool more = w.oom || w.n > 160;
    Printable(out, cap, w.p ? w.p : "{}", 160);
    if (more && cap > 4) SCat(out, cap, "...");
    JwFree(&w);
}

// ============================================================================================
// Event ring (events.poll): 4096 records, seq monotonic, pre-rendered JSON fragments
// ============================================================================================
enum { kEvN = 4096, kEvLen = 236 };
struct EvRec { DWORD seq, ms, frame; char json[kEvLen]; };
static EvRec g_ev[kEvN];
static DWORD g_evHead = 1; // next seq
static CRITICAL_SECTION g_evCs;
static void Ev(const char* kind, const char* fmt, ...) { // fmt = more ',"k":v' pairs (already escaped) or ""
    if (!g_inited) return;
    // review 2026-11-10: render the pairs into a larger buffer first and never cut inside a pair (the old cut at the last
    // ',' could land inside an escaped string = invalid JSON for the bridge, and its strcat_s could fast-fail the game).
    char tmp[1024];
    tmp[0] = 0;
    if (fmt && fmt[0]) {
        va_list ap;
        va_start(ap, fmt);
        _vsnprintf_s(tmp, sizeof(tmp), _TRUNCATE, fmt, ap);
        va_end(ap);
    }
    char body[kEvLen];
    int n = _snprintf_s(body, sizeof(body), _TRUNCATE, "\"kind\":\"%s\"", kind);
    if (n < 0 || n >= (int)sizeof(body) - 24) { n = 0; body[0] = 0; SCpy(body, sizeof(body), "\"kind\":\"?\""); n = (int)strlen(body); }
    static const char kTr[] = ",\"truncated\":true";
    const size_t room = sizeof(body) - 1 - (size_t)n; // characters left for the pairs
    size_t tl = strlen(tmp);
    const bool cut = tl > room || tl >= sizeof(tmp) - 1;
    if (cut) { // keep the longest run of whole top-level pairs that fits together with the marker
        size_t keep = 0;
        bool str = false, esc = false;
        int depth = 0;
        for (size_t i = 0; i < tl; i++) {
            const char ch = tmp[i];
            if (str) { if (esc) esc = false; else if (ch == '\\') esc = true; else if (ch == '"') str = false; continue; }
            if (ch == '"') str = true;
            else if (ch == '{' || ch == '[') depth++;
            else if (ch == '}' || ch == ']') depth--;
            else if (ch == ',' && depth == 0) { if (i + sizeof(kTr) - 1 <= room) keep = i; else break; }
        }
        tmp[keep] = 0;
        tl = keep;
    }
    memcpy(body + n, tmp, tl + 1);
    if (cut) SCat(body, sizeof(body), kTr);
    EnterCriticalSection(&g_evCs);
    EvRec& r = g_ev[g_evHead % kEvN];
    r.seq = g_evHead++;
    r.ms = GetTickCount() - g_srvStart;
    r.frame = (DWORD)g_frame;
    SCpy(r.json, sizeof(r.json), body);
    LeaveCriticalSection(&g_evCs);
}

// ============================================================================================
// Log ring (log.tail) + per-call capture; fed by gpig_core.cpp GPLogV for every line (any thread)
// ============================================================================================
enum { kLogN = 1024, kLogLen2 = 192 };
static char g_logR[kLogN][kLogLen2];
static DWORD g_logSeq[kLogN];
static DWORD g_logHead2 = 1;
static CRITICAL_SECTION g_logCs2;
static volatile LONG g_logInit = 0; // 0 = no, 1 = initialising, 2 = ready

static bool LogRingReady() {
    if (g_logInit == 2) return true;
    if (InterlockedCompareExchange(&g_logInit, 1, 0) == 0) {
        InitializeCriticalSection(&g_logCs2);
        InterlockedExchange(&g_logInit, 2);
        return true;
    }
    for (int i = 0; i < 1000 && g_logInit != 2; i++) Sleep(0);
    return g_logInit == 2;
}

void GPRpcOnLogLine(const char* line) {
    if (!line || !LogRingReady()) return;
    EnterCriticalSection(&g_logCs2);
    SCpy(g_logR[g_logHead2 % kLogN], kLogLen2, line);
    g_logSeq[g_logHead2 % kLogN] = g_logHead2;
    g_logHead2++;
    LeaveCriticalSection(&g_logCs2);
    if (GetCurrentThreadId() == g_mainTid && g_cur && g_cur->ncap < kCapLines) {
        const char* p = strstr(line, "gpig: ");
        p = p ? p + 6 : line;
        if (!strncmp(p, "[MCP] #", 7)) { const char* q = strchr(p + 7, ' '); if (q) p = q + 1; } // the GPRpcLogTag prefix
        SCpy(g_cur->cap[g_cur->ncap++], kCapLen, p);
    }
}

int GPRpcLogTag(char* tag, size_t cap) {
    if (!cap) return 0;
    tag[0] = 0;
    if (!g_cur || GetCurrentThreadId() != g_mainTid) return 0;
    const int n = _snprintf_s(tag, cap, _TRUNCATE, "[MCP] #%u ", g_cur->serial);
    return n < 0 ? 0 : n;
}

DWORD GPRpcCurrentId() { return (g_cur && GetCurrentThreadId() == g_mainTid) ? g_cur->serial : 0; }
DWORD GPRpcEnqueueId() { return GetCurrentThreadId() == g_mainTid ? (DWORD)g_rpcEnqueueId : 0; }

void GPRpcSetOutcome(int code, const char* text) {
    if (!g_cur || GetCurrentThreadId() != g_mainTid) return;
    g_cur->outCode = code;
    g_cur->outSet = true;
    strncpy_s(g_cur->outText, sizeof(g_cur->outText), text ? text : "", _TRUNCATE);
}

// ---- v9.5 enemy begin: F12 ----
void GPRpcJobState(bool running) {
    if (!g_cur || GetCurrentThreadId() != g_mainTid) return;
    g_cur->sx[6] = running ? 1 : 0;
}
// ---- v9.5 enemy end ----
// ---- v9.5 fix begin ----
bool GPRpcActionsOn() { return g_inited && g_wantServer != 0 && g_allowActions != 0 && !g_faultLatch; }
// ---- v9.5 fix end ----

// v9.5 misc: mcp = the line belongs to an assistant action (decided by the Action log writer, gpig_objact.cpp OLogPut: written
// while a call runs, the MCP link's own audit lines, and the follow-up lines of such an action's watch / job)
void GPRpcOnActionLine(const char* line, bool mcp) {
    char e[200];
    EscInto(e, sizeof(e), line, 180);
    Ev("action", ",\"text\":\"%s\",\"src\":\"%s\"", e, mcp ? "mcp" : "ui");
}

void GPRpcOnSetting(const wchar_t* sect, const wchar_t* key, double v, const char* err) {
    char s[32], k[48], e[120];
    WideCharToMultiByte(CP_UTF8, 0, sect ? sect : L"", -1, s, sizeof(s), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, key ? key : L"", -1, k, sizeof(k), NULL, NULL);
    EscInto(e, sizeof(e), err ? err : "", 100);
    char sv[32];
    _snprintf_s(sv, sizeof(sv), _TRUNCATE, "%.6g", v);
    for (char* q = sv; *q; q++) if (*q == ',') *q = '.';
    Ev("settings", ",\"section\":\"%s\",\"key\":\"%s\",\"value\":%s,\"err\":\"%s\",\"src\":\"%s\"", s, k, (v == v) ? sv : "null", e,
       GPRpcCurrentId() ? "mcp" : "ui");
}

void GPRpcOnReqDone(DWORD serial, int how, int code, const char* text); // below (main-thread section)
void GPRpcOnFault(const char* what) {
    char e[160];
    EscInto(e, sizeof(e), what ? what : "", 140);
    Ev("fault", ",\"what\":\"%s\"", e);
    // a claimed call whose request was running when the TICK / overlay faulted is answered "exception" (never left running)
    if (g_inited && GetCurrentThreadId() == g_mainTid && g_cur) GPRpcOnReqDone(g_cur->serial, GPRD_EXCEPTION, 0, "");
}

// ============================================================================================
// Pipe security: DACL "D:P(A;;GA;;;SY)(A;;GA;;;<token user SID>)" (design D1). advapi32 is not imported by GForce.exe
// or by this DLL: it is loaded at run time on the pipe thread (never in DllMain), so the import table stays
// USER32 + KERNEL32. If the descriptor cannot be built, the server does not start (fail closed).
// ============================================================================================
typedef BOOL(WINAPI* OpenProcessToken_t)(HANDLE, DWORD, PHANDLE);
typedef BOOL(WINAPI* GetTokenInformation_t)(HANDLE, TOKEN_INFORMATION_CLASS, LPVOID, DWORD, PDWORD);
typedef BOOL(WINAPI* ConvertSidToStringSidW_t)(PSID, LPWSTR*);
typedef BOOL(WINAPI* ConvertSddlToSd_t)(LPCWSTR, DWORD, PSECURITY_DESCRIPTOR*, PULONG);

static PSECURITY_DESCRIPTOR BuildPipeSd(char* why, size_t cap) {
    HMODULE adv = GetModuleHandleW(L"advapi32.dll");
    if (!adv) adv = LoadLibraryW(L"advapi32.dll");
    if (!adv) { _snprintf_s(why, cap, _TRUNCATE, "advapi32.dll not loadable (%u)", GetLastError()); return NULL; }
    OpenProcessToken_t pOpen = (OpenProcessToken_t)GetProcAddress(adv, "OpenProcessToken");
    GetTokenInformation_t pInfo = (GetTokenInformation_t)GetProcAddress(adv, "GetTokenInformation");
    ConvertSidToStringSidW_t pSid = (ConvertSidToStringSidW_t)GetProcAddress(adv, "ConvertSidToStringSidW");
    ConvertSddlToSd_t pSddl = (ConvertSddlToSd_t)GetProcAddress(adv, "ConvertStringSecurityDescriptorToSecurityDescriptorW");
    if (!pOpen || !pInfo || !pSid || !pSddl) { _snprintf_s(why, cap, _TRUNCATE, "advapi32 exports missing"); return NULL; }
    HANDLE tok = NULL;
    if (!pOpen(GetCurrentProcess(), TOKEN_QUERY, &tok)) { _snprintf_s(why, cap, _TRUNCATE, "OpenProcessToken failed (%u)", GetLastError()); return NULL; }
    BYTE buf[256];
    DWORD len = 0;
    const BOOL ok = pInfo(tok, TokenUser, buf, sizeof(buf), &len);
    CloseHandle(tok);
    if (!ok) { _snprintf_s(why, cap, _TRUNCATE, "GetTokenInformation(TokenUser) failed (%u)", GetLastError()); return NULL; }
    LPWSTR sid = NULL;
    if (!pSid(((TOKEN_USER*)buf)->User.Sid, &sid) || !sid) { _snprintf_s(why, cap, _TRUNCATE, "ConvertSidToStringSid failed"); return NULL; }
    // review 2026-11-10: explicit owner = this user (the bridge checks the pipe owner + the server's token user, so a pipe
    // squatted by another account is refused); truncating format (swprintf_s would fast-fail on overflow)
    wchar_t sddl[512];
    const int sn = _snwprintf_s(sddl, 512, _TRUNCATE, L"O:%sD:P(A;;GA;;;SY)(A;;GA;;;%s)", sid, sid);
    LocalFree(sid);
    if (sn < 0) { _snprintf_s(why, cap, _TRUNCATE, "SDDL too long"); return NULL; }
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!pSddl(sddl, 1 /* SDDL_REVISION_1 */, &sd, NULL) || !sd) {
        _snprintf_s(why, cap, _TRUNCATE, "SDDL conversion failed (%u)", GetLastError());
        return NULL;
    }
    return sd; // LocalFree by the caller
}

static bool EndsWithI(const wchar_t* s, const wchar_t* tail) {
    const size_t a = wcslen(s), b = wcslen(tail);
    return a >= b && _wcsicmp(s + a - b, tail) == 0;
}

// ============================================================================================
// Bridge auto-start ([MCP] BridgeAutoStart): <game dir>\gpigmcp\gpigmcp.exe --game-pid N in a job object with
// KILL_ON_JOB_CLOSE, so it dies with the game (and when the server is switched off). Pipe thread only.
// ============================================================================================
static HANDLE g_job = NULL, g_autoProc = NULL;
static DWORD g_autoPid = 0, g_autoTry = 0;

static void AutoStop(const char* why) {
    if (g_job) {
        TerminateJobObject(g_job, 0);
        CloseHandle(g_job);
        g_job = NULL;
    }
    if (g_autoProc) {
        CloseHandle(g_autoProc);
        g_autoProc = NULL;
        GPLogNow("[MCP] bridge pid %u stopped (%s)", g_autoPid, why);
    }
    g_autoPid = 0;
    EnterCriticalSection(&g_infoCs);
    g_info.autoPid = 0;
    LeaveCriticalSection(&g_infoCs);
}

static void AutoStartTick() {
    if (!g_autoStart) { if (g_autoProc || g_job) AutoStop("BridgeAutoStart off"); return; }
    if (g_autoProc) {
        if (WaitForSingleObject(g_autoProc, 0) != WAIT_OBJECT_0) return;
        DWORD code = 0;
        GetExitCodeProcess(g_autoProc, &code);
        GPLogNow("[MCP] bridge pid %u exited (code %u)", g_autoPid, code);
        CloseHandle(g_autoProc);
        g_autoProc = NULL;
        g_autoPid = 0;
    }
    const DWORD now = GetTickCount();
    if (g_autoTry && now - g_autoTry < 30000) return; // at most one start per 30 s
    g_autoTry = now;
    wchar_t exe[MAX_PATH], dir[MAX_PATH], cmd[MAX_PATH + 64];
    const DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t* sl = wcsrchr(exe, L'\\');
    if (!sl) return;
    sl[1] = 0;
    // truncating formats (review 2026-11-10); a path that does not fit is refused instead of fast-failing the game
    if (_snwprintf_s(dir, MAX_PATH, _TRUNCATE, L"%sgpigmcp", exe) < 0) return;
    const size_t el = wcslen(exe);
    if (_snwprintf_s(exe + el, MAX_PATH - el, _TRUNCATE, L"gpigmcp\\gpigmcp.exe") < 0) { GPLogNow("[MCP] BridgeAutoStart: game path too long"); return; }
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) {
        GPLogNow("[MCP] BridgeAutoStart: %S not found (install the bridge, see README.md)", exe);
        InfoErr("bridge exe not found");
        return;
    }
    if (!g_job) {
        g_job = CreateJobObjectW(NULL, NULL);
        if (!g_job) { GPLogNow("[MCP] BridgeAutoStart: CreateJobObject failed (%u)", GetLastError()); return; }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
        memset(&li, 0, sizeof(li));
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &li, sizeof(li))) {
            GPLogNow("[MCP] BridgeAutoStart: job limits refused (%u): not starting", GetLastError());
            CloseHandle(g_job);
            g_job = NULL;
            return;
        }
    }
    if (_snwprintf_s(cmd, MAX_PATH + 64, _TRUNCATE, L"\"%s\" --game-pid %u", exe, GetCurrentProcessId()) < 0) return;
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, dir, &si, &pi)) {
        GPLogNow("[MCP] BridgeAutoStart: CreateProcess failed (%u)", GetLastError());
        return;
    }
    if (!AssignProcessToJobObject(g_job, pi.hProcess)) {
        GPLogNow("[MCP] BridgeAutoStart: AssignProcessToJobObject failed (%u): bridge not started", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    g_autoProc = pi.hProcess;
    g_autoPid = pi.dwProcessId;
    EnterCriticalSection(&g_infoCs);
    g_info.autoPid = g_autoPid;
    LeaveCriticalSection(&g_infoCs);
    GPLogNow("[MCP] bridge started: pid %u (job object, closes with the game)", g_autoPid);
}

// ============================================================================================
// Pipe thread: one instance, overlapped. Frames: [u32 'GPM1'][u32 jsonLen][u32 binLen][json][bin].
// ============================================================================================
struct OutFrame { OutFrame* next; DWORD len, off; BYTE data[1]; };
struct PipeCtx {
    HANDLE pipe; OVERLAPPED ovC, ovR, ovW; bool connPending, readPending, writePending, connected, hello;
    BYTE* rx; DWORD rxN, rxCap; DWORD rxPartialSince; BYTE rbuf[65536];
    OutFrame* outHead; OutFrame* outTail;
    DWORD retryTick; DWORD conn; DWORD notifyTick;
};
static PipeCtx g_pc;

static void QueueFrame(const char* json, DWORD jlen, const BYTE* bin, DWORD blen) {
    OutFrame* f = (OutFrame*)HAlloc(sizeof(OutFrame) + 12 + jlen + blen);
    if (!f) { InfoErr("out of memory for a reply"); return; }
    f->next = NULL;
    f->len = 12 + jlen + blen;
    f->off = 0;
    DWORD hdr[3] = {kMagic, jlen, blen};
    memcpy(f->data, hdr, 12);
    memcpy(f->data + 12, json, jlen);
    if (blen) memcpy(f->data + 12 + jlen, bin, blen);
    if (g_pc.outTail) g_pc.outTail->next = f; else g_pc.outHead = f;
    g_pc.outTail = f;
}

static void SendJson(JW* w) { if (!w->oom && w->n) QueueFrame(w->p, w->n, NULL, 0); }

static void SendError(long long id, int code, const char* msg, const char* dataJson) {
    JW w;
    JwInit(&w, 1 << 16);
    JwObj(&w);
    JwKS(&w, "jsonrpc", "2.0");
    JwKey(&w, "id");
    if (id >= 0) JwInt(&w, id); else JwNull(&w);
    JwKey(&w, "error");
    JwObj(&w);
    JwKI(&w, "code", code);
    JwKS(&w, "message", msg);
    if (dataJson && dataJson[0]) { JwKey(&w, "data"); JwSep(&w); JwRawS(&w, dataJson); }
    JwEnd(&w);
    JwEnd(&w);
    SendJson(&w);
    JwFree(&w);
}

static void SendNotify(const char* method, const char* paramsJson) {
    JW w;
    JwInit(&w, 1 << 16);
    JwObj(&w);
    JwKS(&w, "jsonrpc", "2.0");
    JwKS(&w, "method", method);
    JwKey(&w, "params");
    JwSep(&w);
    JwRawS(&w, paramsJson && paramsJson[0] ? paramsJson : "{}");
    JwEnd(&w);
    SendJson(&w);
    JwFree(&w);
}

static void LogCallEnd(GPRpcCall* c) { // ACT / RAW calls: result line in gforce_fix.log + an rpc event
    int n = 0;
    const RpcMethod* M = Methods(&n);
    const RpcMethod& m = M[c->mi];
    const DWORD ms = GetTickCount() - c->t0;
    const char* out = c->err ? ErrName(c->err) : "ok";
    if (m.kind != RK_READ && m.kind != RK_RAW_READ) {
        char em[160];
        Printable(em, sizeof(em), c->msg, 150);
        GPLogNow("[MCP] #%u -> %s%s%s (%u ms)", c->serial, out, c->err ? ": " : "", c->err ? em : "", ms);
    }
    if (m.kind != RK_READ || c->err)
        // keys must not repeat the event envelope (kind/seq/ms/frame): v9.4 sent "kind" + "ms" twice -> the bridge's strict
        // parser dropped the link on the next events.poll after ANY ACT / RAW call (found live 2026-11-10, first MCP focus.set)
        Ev("rpc", ",\"id\":%u,\"method\":\"%s\",\"methodKind\":\"%s\",\"outcome\":\"%s\",\"code\":%d,\"durMs\":%u,\"src\":\"mcp\"", c->serial, m.name,
           m.kind == RK_ACT ? "ACT" : m.kind == RK_READ ? "READ" : m.kind == RK_RAW_READ ? "RAW_READ" : "RAW_WRITE", out, c->err, ms);
}

static void Respond(GPRpcCall* c) { // pipe thread; c->state is DONE (or the call ran on the pipe thread)
    if (c->conn != g_pc.conn || !g_pc.connected) return;
    if (!c->err && c->res.oom) CallError(c, E_INTERNAL, "result too large (> %u bytes)", (unsigned)kMaxJsonOut);
    JW w;
    JwInit(&w, kMaxJsonOut + 4096);
    JwObj(&w);
    JwKS(&w, "jsonrpc", "2.0");
    JwKI(&w, "id", c->id);
    if (c->err) {
        JwKey(&w, "error");
        JwObj(&w);
        JwKI(&w, "code", c->err);
        JwKS(&w, "message", c->msg[0] ? c->msg : ErrName(c->err));
        if (c->data.n && !c->data.oom) { JwKey(&w, "data"); JwSep(&w); JwRaw(&w, c->data.p, c->data.n); }
        JwEnd(&w);
    } else {
        JwKey(&w, "result");
        JwSep(&w);
        if (c->res.n) JwRaw(&w, c->res.p, c->res.n); else JwRawS(&w, "{}");
    }
    JwEnd(&w);
    if (w.oom) {
        JwFree(&w);
        SendError(c->id, E_INTERNAL, "result too large", NULL);
    } else {
        QueueFrame(w.p, w.n, c->err ? NULL : c->bin, c->err ? 0 : c->binLen);
        JwFree(&w);
    }
    LogCallEnd(c);
}

static void TimeoutCall(GPRpcCall* c) { // pipe thread: c was CAS'ed to CANCELLED from a waiting state
    JwReset(&c->res);
    CallError(c, E_TIMEOUT, "deadline passed: not run");
    JW* d = DataBegin(c);
    JwKS(d, "stage", c->stageName[0] ? c->stageName : "queued");
    JwKB(d, "ran", false);
    DataEnd(c);
    Respond(c);
}

static bool CasWaitingToCancelled(GPRpcCall* c, const char** stage) {
    for (;;) {
        const LONG s = c->state;
        if (s != CS_QUEUED && s != CS_WAIT_TICK && s != CS_WAIT_FRAMES) return false;
        if (InterlockedCompareExchange(&c->state, CS_CANCELLED, s) == s) {
            *stage = s == CS_QUEUED ? "queued" : s == CS_WAIT_TICK ? "tick" : "frames";
            return true;
        }
    }
}

// Every not-yet-answered call of the current connection: waiting ones are cancelled (never run later); the pipe drops its
// reference (a running one finishes on the main thread and is then freed). why = log text.
static void DropConnCalls(const char* why) {
    int n = 0;
    for (int i = 0; i < kMaxCalls; i++) {
        GPRpcCall* c = &g_calls[i];
        if (c->state == CS_FREE || (c->flags & CF_PIPE_DONE)) continue;
        const char* st = "";
        CasWaitingToCancelled(c, &st);
        InterlockedDecrement(&g_inflight);
        CallRelease(c, CF_PIPE_DONE);
        n++;
    }
    if (n) GPLog("[MCP] %d pending call(s) dropped (%s)", n, why);
}

static void CancelIoAndWait(PipeCtx* p) {
    if (p->pipe == INVALID_HANDLE_VALUE) return;
    CancelIoEx(p->pipe, NULL);
    DWORD x;
    if (p->connPending) { GetOverlappedResult(p->pipe, &p->ovC, &x, TRUE); p->connPending = false; }
    if (p->readPending) { GetOverlappedResult(p->pipe, &p->ovR, &x, TRUE); p->readPending = false; }
    if (p->writePending) { GetOverlappedResult(p->pipe, &p->ovW, &x, TRUE); p->writePending = false; }
}

static void FreeOut(PipeCtx* p) {
    while (p->outHead) { OutFrame* f = p->outHead; p->outHead = f->next; HFree(f); }
    p->outTail = NULL;
}

static void Disconnect(PipeCtx* p, const char* why, bool bye) {
    if (!p->connected) return;
    if (bye && p->pipe != INVALID_HANDLE_VALUE) { // best effort, synchronous-ish: one small frame
        char pj[160], e[120];
        EscInto(e, sizeof(e), why, 100);
        _snprintf_s(pj, sizeof(pj), _TRUNCATE, "{\"reason\":\"%s\"}", e);
        CancelIoAndWait(p); // no overlapped I/O may still point into the frames freed next
        FreeOut(p);
        SendNotify("rpc.bye", pj);
        if (p->outHead) {
            DWORD wr = 0;
            OVERLAPPED ov;
            memset(&ov, 0, sizeof(ov));
            ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (ov.hEvent) {
                if (WriteFile(p->pipe, p->outHead->data, p->outHead->len, NULL, &ov) || GetLastError() == ERROR_IO_PENDING) {
                    if (WaitForSingleObject(ov.hEvent, 200) != WAIT_OBJECT_0) CancelIoEx(p->pipe, &ov); // client not reading
                    GetOverlappedResult(p->pipe, &ov, &wr, TRUE); // only for a write that was queued (else it would wait forever)
                }
                CloseHandle(ov.hEvent);
            }
        }
    }
    CancelIoAndWait(p);
    FreeOut(p);
    DisconnectNamedPipe(p->pipe);
    p->connected = false;
    p->hello = false;
    p->rxN = 0;
    p->rxPartialSince = 0;
    InterlockedExchange(&g_connected, 0);
    InterlockedExchange(&g_verified, 0);
    InterlockedIncrement(&g_conn);
    DropConnCalls(why);
    EnterCriticalSection(&g_infoCs);
    g_info.pipePid = 0;
    g_info.pipeImage[0] = 0;
    g_info.client[0] = 0;
    g_info.remote[0] = 0;
    g_info.session[0] = 0;
    LeaveCriticalSection(&g_infoCs);
    GPLogNow("[MCP] client disconnected (%s)", why);
    Ev("rpc", ",\"client\":\"disconnected\",\"why\":\"%s\"", why);
}

static void ClosePipe(PipeCtx* p, const char* why) {
    if (p->pipe == INVALID_HANDLE_VALUE) return;
    Disconnect(p, why, true);
    CancelIoAndWait(p);
    CloseHandle(p->pipe);
    p->pipe = INVALID_HANDLE_VALUE;
    InterlockedExchange(&g_listening, 0);
    GPLogNow("[MCP] pipe closed (%s)", why);
}

static bool OpenPipe(PipeCtx* p) {
    char why[128] = "";
    PSECURITY_DESCRIPTOR sd = BuildPipeSd(why, sizeof(why));
    if (!sd) {
        GPLogNow("[MCP] pipe DACL could not be built: %s - server not started (fail closed)", why);
        InfoErr("DACL: %s", why);
        return false;
    }
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;
    p->pipe = CreateNamedPipeW(L"\\\\.\\pipe\\gpigman", PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                               PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, &sa);
    const DWORD err = GetLastError();
    LocalFree(sd);
    if (p->pipe == INVALID_HANDLE_VALUE) {
        GPLogNow("[MCP] pipe name taken by another process or not creatable (%u): server not started, retrying every 5 s", err);
        InfoErr("pipe not creatable (%u)", err);
        return false;
    }
    InterlockedExchange(&g_listening, 1);
    GPLogNow("[MCP] pipe \\\\.\\pipe\\gpigman listening (DACL user+SYSTEM, local clients only)");
    return true;
}

static bool VerifyClient(PipeCtx* p) {
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(p->pipe, &pid) || !pid) { GPLogNow("[MCP] client refused: no process id"); return false; }
    wchar_t img[MAX_PATH] = L"";
    DWORD len = MAX_PATH;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        if (!QueryFullProcessImageNameW(h, 0, img, &len)) img[0] = 0;
        CloseHandle(h);
    }
    char ia[MAX_PATH * 3]; // review 2026-11-10: a long UTF-8 path no longer leaves ia unterminated
    if (!WideCharToMultiByte(CP_UTF8, 0, img, -1, ia, (int)sizeof(ia), NULL, NULL)) ia[0] = 0;
    ia[sizeof(ia) - 1] = 0;
    if (!img[0] || !EndsWithI(img, L"\\gpigmcp.exe")) {
        GPLogNow("[MCP] client refused: pid %u image '%s' is not gpigmcp.exe", (unsigned)pid, ia);
        InfoErr("refused pid %u (not gpigmcp.exe)", (unsigned)pid);
        return false;
    }
    if (g_autoProc && WaitForSingleObject(g_autoProc, 0) == WAIT_TIMEOUT && pid != g_autoPid) {
        GPLogNow("[MCP] client refused: pid %u is not the auto-started bridge (pid %u)", (unsigned)pid, g_autoPid);
        return false;
    }
    EnterCriticalSection(&g_infoCs);
    g_info.pipePid = pid;
    const char* base = strrchr(ia, '\\');
    SCpy(g_info.pipeImage, sizeof(g_info.pipeImage), base ? base + 1 : ia);
    LeaveCriticalSection(&g_infoCs);
    GPLogNow("[MCP] client %s pid %u connected", base ? base + 1 : ia, (unsigned)pid);
    return true;
}

static void PostRead(PipeCtx* p) {
    if (p->readPending || !p->connected) return;
    ResetEvent(p->ovR.hEvent);
    if (ReadFile(p->pipe, p->rbuf, sizeof(p->rbuf), NULL, &p->ovR) || GetLastError() == ERROR_IO_PENDING) { p->readPending = true; return; }
    Disconnect(p, "read failed", false);
}

static void PumpWrite(PipeCtx* p) {
    if (p->writePending || !p->connected || !p->outHead) return;
    OutFrame* f = p->outHead;
    ResetEvent(p->ovW.hEvent);
    if (WriteFile(p->pipe, f->data + f->off, f->len - f->off, NULL, &p->ovW) || GetLastError() == ERROR_IO_PENDING) { p->writePending = true; return; }
    Disconnect(p, "write failed", false);
}

static void HandleFrame(PipeCtx* p, const char* json, DWORD len); // dispatch (below)
static void NoteException(const char* where); // below (dispatch section)
static int HandleFrameSEH(PipeCtx* p, const char* json, DWORD len) { // a fault in parsing / dispatch must never take the game down
    __try {
        HandleFrame(p, json, len);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static bool ParseFrames(PipeCtx* p) { // false = protocol violation (disconnected)
    DWORD off = 0;
    while (p->rxN - off >= 12) {
        DWORD hdr[3];
        memcpy(hdr, p->rx + off, 12);
        if (hdr[0] != kMagic || hdr[1] < 2 || hdr[1] > kMaxJsonIn || hdr[2] != 0) {
            GPLogNow("[MCP] protocol violation: bad frame header (magic 0x%08X json %u bin %u)", hdr[0], hdr[1], hdr[2]);
            Disconnect(p, "protocol violation", true);
            return false;
        }
        if (p->rxN - off < 12 + hdr[1]) break;
        if (!HandleFrameSEH(p, (const char*)p->rx + off + 12, hdr[1])) { NoteException("request dispatch"); Disconnect(p, "exception while handling a request", true); return false; }
        if (!p->connected) return false;
        off += 12 + hdr[1];
    }
    if (off) { memmove(p->rx, p->rx + off, p->rxN - off); p->rxN -= off; }
    p->rxPartialSince = p->rxN ? (p->rxPartialSince ? p->rxPartialSince : GetTickCount()) : 0;
    return true;
}

static void OnReadDone(PipeCtx* p) {
    DWORD n = 0;
    p->readPending = false;
    if (!GetOverlappedResult(p->pipe, &p->ovR, &n, FALSE)) {
        const DWORD e = GetLastError();
        Disconnect(p, e == ERROR_BROKEN_PIPE ? "client closed the pipe" : "read error", false);
        return;
    }
    if (n) {
        if (p->rxN + n > p->rxCap) {
            DWORD nc = p->rxCap ? p->rxCap : 65536;
            while (nc < p->rxN + n) nc *= 2;
            if (nc > kMaxJsonIn + 12 + 65536) { Disconnect(p, "frame too large", true); return; }
            BYTE* nb = (BYTE*)HRealloc(p->rx, nc);
            if (!nb) { Disconnect(p, "out of memory", true); return; }
            p->rx = nb;
            p->rxCap = nc;
        }
        memcpy(p->rx + p->rxN, p->rbuf, n);
        p->rxN += n;
        if (!ParseFrames(p)) return;
    }
    PostRead(p);
}

static void OnWriteDone(PipeCtx* p) {
    DWORD n = 0;
    p->writePending = false;
    if (!GetOverlappedResult(p->pipe, &p->ovW, &n, FALSE)) { Disconnect(p, "write error", false); return; }
    OutFrame* f = p->outHead;
    if (f) {
        f->off += n;
        if (f->off >= f->len) {
            p->outHead = f->next;
            if (!p->outHead) p->outTail = NULL;
            HFree(f);
        }
    }
    PumpWrite(p);
}

static void ProcessDone(PipeCtx* p) {
    DoneEnt done[kMaxCalls * 2];
    int n = 0;
    EnterCriticalSection(&g_qCs);
    for (int i = 0; i < g_doneEn; i++) done[n++] = g_doneE[i];
    g_doneEn = 0;
    LeaveCriticalSection(&g_qCs);
    (void)p;
    for (int i = 0; i < n; i++) {
        GPRpcCall* c = done[i].c;
        if (c->serial != done[i].serial || (c->flags & CF_PIPE_DONE)) continue; // dropped with its connection meanwhile
        Respond(c);
        InterlockedDecrement(&g_inflight);
        CallRelease(c, CF_PIPE_DONE);
    }
}

static void CheckDeadlines(PipeCtx* p) {
    const DWORD now = GetTickCount();
    for (int i = 0; i < kMaxCalls; i++) {
        GPRpcCall* c = &g_calls[i];
        if (c->state == CS_FREE || (c->flags & CF_PIPE_DONE) || c->conn != p->conn) continue;
        if ((LONG)(now - c->deadline) < 0) continue;
        const char* st = "";
        if (!CasWaitingToCancelled(c, &st)) continue; // running: it ends within the frame, the real result is reported
        SCpy(c->stageName, sizeof(c->stageName), st);
        TimeoutCall(c);
        InterlockedDecrement(&g_inflight);
        CallRelease(c, CF_PIPE_DONE);
    }
    if (p->rxPartialSince && now - p->rxPartialSince > 10000) Disconnect(p, "partial frame for more than 10 s", true);
}

static DWORD WINAPI GPRpcThread(LPVOID) {
    PipeCtx* p = &g_pc;
    for (;;) {
        const bool want = g_wantServer && !g_faultLatch;
        if (!want) {
            if (p->pipe != INVALID_HANDLE_VALUE) ClosePipe(p, g_faultLatch ? "fault latch" : "[MCP] Server off");
            if (g_autoProc || g_job) AutoStop("server off");
            ProcessDone(p); // releases calls finished after the stop (connection gone: no reply)
            WaitForSingleObject(g_evWake, 250);
            continue;
        }
        if (p->pipe == INVALID_HANDLE_VALUE) {
            if (p->retryTick && GetTickCount() - p->retryTick < 5000) { WaitForSingleObject(g_evWake, 250); continue; }
            p->retryTick = GetTickCount();
            if (!OpenPipe(p)) continue;
            p->retryTick = 0;
        }
        AutoStartTick(); // only while the pipe listens (BridgeAutoStart off = the auto-started bridge is stopped)
        if (g_kick && p->connected) { InterlockedExchange(&g_kick, 0); Disconnect(p, "disconnected from the Settings tab", true); }
        InterlockedExchange(&g_kick, 0);
        if (!p->connected && !p->connPending) {
            ResetEvent(p->ovC.hEvent);
            if (ConnectNamedPipe(p->pipe, &p->ovC)) SetEvent(p->ovC.hEvent);
            else {
                const DWORD e = GetLastError();
                if (e == ERROR_IO_PENDING) p->connPending = true;
                else if (e == ERROR_PIPE_CONNECTED) SetEvent(p->ovC.hEvent);
                else if (e == ERROR_NO_DATA) { DisconnectNamedPipe(p->pipe); WaitForSingleObject(g_evWake, 100); continue; }
                else { ClosePipe(p, "ConnectNamedPipe failed"); continue; }
            }
        }
        HANDLE hs[4];
        int nh = 0;
        hs[nh++] = g_evWake;
        if (!p->connected) hs[nh++] = p->ovC.hEvent;
        if (p->readPending) hs[nh++] = p->ovR.hEvent;
        if (p->writePending) hs[nh++] = p->ovW.hEvent;
        const DWORD w = WaitForMultipleObjects((DWORD)nh, hs, FALSE, 100);
        (void)w;
        if (!p->connected && WaitForSingleObject(p->ovC.hEvent, 0) == WAIT_OBJECT_0) {
            DWORD x;
            if (p->connPending) GetOverlappedResult(p->pipe, &p->ovC, &x, FALSE);
            p->connPending = false;
            ResetEvent(p->ovC.hEvent);
            if (!VerifyClient(p)) { DisconnectNamedPipe(p->pipe); continue; }
            p->connected = true;
            p->hello = false;
            p->conn = (DWORD)g_conn;
            p->rxN = 0;
            InterlockedExchange(&g_connected, 1);
            PostRead(p);
        }
        if (p->readPending && WaitForSingleObject(p->ovR.hEvent, 0) == WAIT_OBJECT_0) OnReadDone(p);
        if (p->writePending && WaitForSingleObject(p->ovW.hEvent, 0) == WAIT_OBJECT_0) OnWriteDone(p);
        ProcessDone(p);
        if (p->connected) CheckDeadlines(p);
        PumpWrite(p);
    }
}

// ============================================================================================
// Schema self-test + param checks (top level; the bridge validates the full schema before forwarding)
// ============================================================================================
static BYTE TypeBit(const char* s, int len) {
    if (len == 6 && !memcmp(s, "object", 6)) return PT_OBJ;
    if (len == 5 && !memcmp(s, "array", 5)) return PT_ARR;
    if (len == 6 && !memcmp(s, "string", 6)) return PT_STR;
    if (len == 7 && !memcmp(s, "integer", 7)) return PT_INT;
    if (len == 6 && !memcmp(s, "number", 6)) return PT_NUM | PT_INT;
    if (len == 7 && !memcmp(s, "boolean", 7)) return PT_BOOL;
    if (len == 4 && !memcmp(s, "null", 4)) return PT_NULL;
    return 0;
}
static bool BuildMeta(const RpcMethod& m, RowMeta* rm) {
    memset(rm, 0, sizeof(*rm));
    JDoc d;
    if (!JParseDoc(&d, m.params, (int)strlen(m.params))) {
        _snprintf_s(rm->why, sizeof(rm->why), _TRUNCATE, "schema JSON: %s", d.err ? d.err : "?");
        JDocFree(&d);
        return false;
    }
    bool ok = true;
    const JNode* t = JN(&d, JGet(&d, d.root, "type"));
    const JNode* ap = JN(&d, JGet(&d, d.root, "additionalProperties"));
    if (!t || t->type != JT_STR || strcmp(JS(&d, t), "object") || !ap || ap->type != JT_FALSE) {
        SCpy(rm->why, sizeof(rm->why), "root must be type object with additionalProperties false");
        ok = false;
    }
    if (JGet(&d, d.root, "oneOf") >= 0 || JGet(&d, d.root, "anyOf") >= 0 || JGet(&d, d.root, "allOf") >= 0) {
        SCpy(rm->why, sizeof(rm->why), "root combinators are not allowed");
        ok = false;
    }
    const int props = JGet(&d, d.root, "properties");
    const JNode* pn = JN(&d, props);
    if (pn && pn->type == JT_OBJ) {
        for (int q = pn->first; q >= 0 && ok; q = d.n[q].next) {
            if (rm->nProps >= kMaxProps || d.n[q].keyLen >= 24) { SCpy(rm->why, sizeof(rm->why), "too many / too long properties"); ok = false; break; }
            SCpy(rm->prop[rm->nProps], 24, d.sb + d.n[q].key);
            BYTE tb = 0;
            const JNode* ty = JN(&d, JGet(&d, q, "type"));
            if (ty && ty->type == JT_STR) tb = TypeBit(JS(&d, ty), ty->sLen);
            else if (ty && ty->type == JT_ARR)
                for (int r = ty->first; r >= 0; r = d.n[r].next) if (d.n[r].type == JT_STR) tb |= TypeBit(d.sb + d.n[r].s, d.n[r].sLen);
            rm->types[rm->nProps] = tb ? tb : 0xFF;
            rm->nProps++;
        }
    }
    const JNode* rq = JN(&d, JGet(&d, d.root, "required"));
    if (rq && rq->type == JT_ARR)
        for (int r = rq->first; r >= 0; r = d.n[r].next) {
            bool found = false;
            for (int k = 0; k < rm->nProps; k++)
                if (d.n[r].type == JT_STR && !strcmp(rm->prop[k], d.sb + d.n[r].s)) { rm->required |= 1u << k; found = true; }
            if (!found) { SCpy(rm->why, sizeof(rm->why), "required names an unknown property"); ok = false; }
        }
    JDocFree(&d);
    rm->ok = ok;
    return ok;
}
static BYTE NodeTypeBit(const JNode* x) {
    switch (x->type) {
    case JT_OBJ: return PT_OBJ; case JT_ARR: return PT_ARR; case JT_STR: return PT_STR;
    case JT_NUM: return x->isInt ? (BYTE)(PT_INT | PT_NUM) : (BYTE)PT_NUM;
    case JT_TRUE: case JT_FALSE: return PT_BOOL;
    }
    return PT_NULL;
}
static bool CheckParams(GPRpcCall* c) { // -32602 on failure
    const RowMeta& rm = g_meta[c->mi];
    const JNode* p = JN(&c->doc, c->params);
    DWORD seen = 0;
    if (p) {
        for (int q = p->first; q >= 0; q = c->doc.n[q].next) {
            const char* k = c->doc.sb + c->doc.n[q].key;
            int idx = -1;
            for (int i = 0; i < rm.nProps; i++) if (!strcmp(rm.prop[i], k)) idx = i;
            char ks[40];
            Printable(ks, sizeof(ks), k, 32);
            if (idx < 0) {
                CallError(c, E_PARAMS, "unknown parameter '%s'", ks);
                JW* d = DataBegin(c);
                JwKS(d, "param", ks);
                JwKey(d, "expected");
                JwArr(d);
                for (int i = 0; i < rm.nProps; i++) JwStr(d, rm.prop[i]);
                JwEndA(d);
                DataEnd(c);
                return false;
            }
            seen |= 1u << idx;
            if (rm.types[idx] != 0xFF && !(NodeTypeBit(&c->doc.n[q]) & rm.types[idx])) {
                CallError(c, E_PARAMS, "parameter '%s' has the wrong type", ks);
                JW* d = DataBegin(c);
                JwKS(d, "param", ks);
                JwKI(d, "expectedTypeMask", rm.types[idx]);
                DataEnd(c);
                return false;
            }
        }
    }
    const DWORD miss = rm.required & ~seen;
    if (miss) {
        int k = 0;
        while (!(miss & (1u << k))) k++;
        CallError(c, E_PARAMS, "missing parameter '%s'", rm.prop[k]);
        JW* d = DataBegin(c);
        JwKS(d, "param", rm.prop[k]);
        JwKS(d, "expected", "present");
        DataEnd(c);
        return false;
    }
    return true;
}

// ---- typed getters (handlers). On a bad value they fill -32602 and return false. ----
static int PNode(GPRpcCall* c, const char* k) { return JGet(&c->doc, c->params, k); }
static bool BadParam(GPRpcCall* c, const char* k, const char* expected) {
    CallError(c, E_PARAMS, "parameter '%s': expected %s", k, expected);
    JW* d = DataBegin(c);
    JwKS(d, "param", k);
    JwKS(d, "expected", expected);
    DataEnd(c);
    return false;
}
static bool PInt(GPRpcCall* c, const char* k, long long lo, long long hi, long long def, long long* out) {
    const JNode* x = JN(&c->doc, PNode(c, k));
    if (!x) { *out = def; return true; }
    if (x->type != JT_NUM || !x->isInt || x->i < lo || x->i > hi) {
        char e[64];
        _snprintf_s(e, sizeof(e), _TRUNCATE, "integer %lld..%lld", lo, hi);
        return BadParam(c, k, e);
    }
    *out = x->i;
    return true;
}
static bool PNum(GPRpcCall* c, const char* k, double lo, double hi, double def, double* out) {
    const JNode* x = JN(&c->doc, PNode(c, k));
    if (!x) { *out = def; return true; }
    if (x->type != JT_NUM || !(x->d >= lo && x->d <= hi)) {
        char e[64];
        _snprintf_s(e, sizeof(e), _TRUNCATE, "number %g..%g", lo, hi);
        return BadParam(c, k, e);
    }
    *out = x->d;
    return true;
}
static bool PBool(GPRpcCall* c, const char* k, bool def, bool* out) {
    const JNode* x = JN(&c->doc, PNode(c, k));
    if (!x) { *out = def; return true; }
    if (x->type != JT_TRUE && x->type != JT_FALSE) return BadParam(c, k, "boolean");
    *out = x->type == JT_TRUE;
    return true;
}
static bool PHas(GPRpcCall* c, const char* k) { return PNode(c, k) >= 0; }
static const char* PStr(GPRpcCall* c, const char* k, int maxLen) { // NULL = absent or bad (check c->err)
    const JNode* x = JN(&c->doc, PNode(c, k));
    if (!x) return NULL;
    if (x->type != JT_STR || x->sLen > maxLen) { char e[48]; _snprintf_s(e, sizeof(e), _TRUNCATE, "string <= %d chars", maxLen); BadParam(c, k, e); return NULL; }
    return JS(&c->doc, x);
}
static bool PAddr(GPRpcCall* c, const char* k, bool required, DWORD def, DWORD* out) {
    const int n = PNode(c, k);
    if (n < 0) { if (required) return BadParam(c, k, "address (\"0x...\" or integer)"); *out = def; return true; }
    if (!JAddr(&c->doc, n, out)) return BadParam(c, k, "address (\"0x...\" or integer 0..0xFFFFFFFF)");
    return true;
}
static bool Confirmed(GPRpcCall* c) { bool b = false; PBool(c, "confirm", false, &b); return b; }
static bool DryRun(GPRpcCall* c) { bool b = false; PBool(c, "dry_run", false, &b); return b; }

// ============================================================================================
// Rate limits (pipe thread; token buckets, defence in depth: the bridge has its own)
// ============================================================================================
struct Bucket { double tokens, rate, burst; DWORD last; };
static Bucket g_bAct = {20, 10, 20, 0}, g_bWrite = {5, 5, 5, 0}, g_bCap = {4, 4, 4, 0}, g_bMem = {32.0 * 1048576, 32.0 * 1048576, 32.0 * 1048576, 0};
static bool Take(Bucket* b, double n, DWORD* retryMs) {
    const DWORD now = GetTickCount();
    if (b->last) { b->tokens += (double)(now - b->last) * b->rate / 1000.0; if (b->tokens > b->burst) b->tokens = b->burst; }
    b->last = now;
    if (b->tokens >= n) { b->tokens -= n; return true; }
    *retryMs = (DWORD)((n - b->tokens) * 1000.0 / b->rate) + 1;
    return false;
}

// ============================================================================================
// Request dispatch (pipe thread)
// ============================================================================================
static GPRpcCall* AllocCall() {
    for (int i = 0; i < kMaxCalls; i++)
        if (g_calls[i].state == CS_FREE && InterlockedCompareExchange(&g_calls[i].state, CS_NEW, CS_FREE) == CS_FREE) {
            GPRpcCall* c = &g_calls[i];
            c->flags = 0;
            c->serial = (DWORD)InterlockedIncrement(&g_serial);
            c->id = -1; c->mi = -1; c->err = 0; c->msg[0] = 0; c->ncap = 0; c->outSet = false; c->outCode = 0; c->outText[0] = 0;
            c->stage = 0; memset(c->sx, 0, sizeof(c->sx)); memset(c->fx, 0, sizeof(c->fx)); c->stageName[0] = 0; c->audit[0] = 0;
            c->bin = NULL; c->binLen = 0; c->spawn[0] = 0;
            JwInit(&c->res, kMaxJsonOut);
            JwInit(&c->data, 1 << 16);
            memset(&c->doc, 0, sizeof(c->doc));
            c->doc.root = -1;
            c->params = -1;
            return c;
        }
    return NULL;
}

static void NoteException(const char* where) {
    const DWORD now = GetTickCount();
    g_excTicks[g_excN++ % 3] = now;
    GPLogNow("[MCP] exception in %s (caught)", where);
    Ev("fault", ",\"what\":\"rpc exception in %s\"", where);
    if (g_excN >= 3 && now - g_excTicks[g_excN % 3] < 10000 && !g_faultLatch) {
        InterlockedExchange(&g_faultLatch, 1);
        GPLogNow("[MCP] 3 exceptions within 10 s: RPC server latched off (toggle [MCP] Server to restart it)");
        SetEvent(g_evWake);
    }
}

static int RunHandlerSEH(RpcFn fn, GPRpcCall* c, bool* exc) {
    __try {
        *exc = false;
        return fn(c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *exc = true;
        return 0;
    }
}

static void Notification(const char* method, GPRpcCall* tmp) {
    const JDoc* d = &tmp->doc;
    const int p = tmp->params;
    if (!strcmp(method, "rpc.client")) {
        const JNode* st = JN(d, JGet(d, p, "state"));
        const int cl = JGet(d, p, "client");
        const JNode* nm = JN(d, JGet(d, cl, "name"));
        const JNode* vs = JN(d, JGet(d, cl, "version"));
        const JNode* rm = JN(d, JGet(d, p, "remote"));
        const JNode* tl = JN(d, JGet(d, p, "tool"));
        const int br = JGet(d, p, "bridge");
        const JNode* bv = JN(d, JGet(d, br, "version"));
        const JNode* bb = JN(d, JGet(d, br, "bind"));
        char s[16] = "", client[64] = "", remote[48] = "", tool[48] = "", bridge[160] = "";
        if (st && st->type == JT_STR) Printable(s, sizeof(s), JS(d, st), 12);
        if (nm && nm->type == JT_STR) {
            Printable(client, sizeof(client), JS(d, nm), 40);
            if (vs && vs->type == JT_STR) { SCat(client, sizeof(client), " "); size_t l = strlen(client); Printable(client + l, sizeof(client) - l, JS(d, vs), 20); }
        }
        if (rm && rm->type == JT_STR) Printable(remote, sizeof(remote), JS(d, rm), 45);
        if (tl && tl->type == JT_STR) Printable(tool, sizeof(tool), JS(d, tl), 45);
        if (bb && bb->type == JT_STR) {
            char a[64] = "", v[24] = "";
            Printable(a, sizeof(a), JS(d, bb), 60);
            if (bv && bv->type == JT_STR) Printable(v, sizeof(v), JS(d, bv), 20);
            _snprintf_s(bridge, sizeof(bridge), _TRUNCATE, "gpigmcp %s on http://%s/mcp", v, a);
        }
        bool changed;
        EnterCriticalSection(&g_infoCs);
        changed = strcmp(g_info.session, s) != 0 || strcmp(g_info.client, client) != 0;
        SCpy(g_info.session, sizeof(g_info.session), s);
        SCpy(g_info.client, sizeof(g_info.client), !strcmp(s, "closed") ? "" : client);
        SCpy(g_info.remote, sizeof(g_info.remote), !strcmp(s, "closed") ? "" : remote);
        if (tool[0]) SCpy(g_info.lastTool, sizeof(g_info.lastTool), tool);
        if (bridge[0]) SCpy(g_info.bridge, sizeof(g_info.bridge), bridge);
        g_info.notifyTick = GetTickCount();
        LeaveCriticalSection(&g_infoCs);
        if (changed) {
            GPLogNow("[MCP] session %s: %s @%s", s, client[0] ? client : "-", remote[0] ? remote : "-");
            char e1[80], e2[60];
            EscInto(e1, sizeof(e1), client, 60);
            EscInto(e2, sizeof(e2), remote, 46);
            Ev("rpc", ",\"session\":\"%s\",\"client\":\"%s\",\"remote\":\"%s\"", s, e1, e2);
        }
        return;
    }
    if (!strcmp(method, "rpc.cancel")) {
        const JNode* idn = JN(d, JGet(d, p, "id"));
        if (!idn || idn->type != JT_NUM || !idn->isInt) return;
        for (int i = 0; i < kMaxCalls; i++) {
            GPRpcCall* c = &g_calls[i];
            if (c->state == CS_FREE || (c->flags & CF_PIPE_DONE) || c->conn != g_pc.conn || c->id != idn->i) continue;
            const char* st = "";
            if (!CasWaitingToCancelled(c, &st)) return; // running or done: the real result is reported
            SCpy(c->stageName, sizeof(c->stageName), st);
            GPLog("[MCP] #%u cancelled by the client (%s)", c->serial, st);
            TimeoutCall(c);
            InterlockedDecrement(&g_inflight);
            CallRelease(c, CF_PIPE_DONE);
            return;
        }
    }
}

static void PushMain(GPRpcCall* c) {
    EnterCriticalSection(&g_qCs);
    const bool ok = g_mainQn < kMaxMainQ;
    if (ok) g_mainQ[g_mainQn++] = c;
    LeaveCriticalSection(&g_qCs);
    if (!ok) { // cannot happen with kMaxInflight 16 < kMaxMainQ 32
        CallError(c, E_BUSY, "main-thread queue full");
        InterlockedExchange(&c->state, CS_DONE);
        Respond(c);
        InterlockedDecrement(&g_inflight);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
    }
}

// ---- Action-log lines for RAW reads (review 2026-11-10). They run on the pipe thread and OLog is main-thread only, so the
// pipe thread queues "#serial method params" and GPRpcPresent writes them. At most 4 lines per 250 ms reach the Action log;
// the rest are counted into one summary line (every call is still in gforce_fix.log, logged at arrival).
enum { kAudN = 16, kAudLen = 176 };
static char g_aud[kAudN][kAudLen];
static int g_audN = 0;
static DWORD g_audDropped = 0;
static void AuditQueue(DWORD serial, const char* text) { // pipe thread
    EnterCriticalSection(&g_qCs);
    if (g_audN < kAudN) _snprintf_s(g_aud[g_audN++], kAudLen, _TRUNCATE, "#%u %s", serial, text);
    else g_audDropped++;
    LeaveCriticalSection(&g_qCs);
}
static void AuditDrain() { // main thread (GPRpcPresent)
    static DWORD last = 0;
    const DWORD now = GetTickCount();
    if (now - last < 250) return;
    last = now;
    char lines[4][kAudLen];
    int n = 0;
    DWORD more = 0;
    EnterCriticalSection(&g_qCs);
    if (g_audN || g_audDropped) {
        n = g_audN < 4 ? g_audN : 4;
        for (int i = 0; i < n; i++) memcpy(lines[i], g_aud[i], kAudLen);
        more = g_audDropped + (DWORD)(g_audN - n);
        g_audN = 0;
        g_audDropped = 0;
    }
    LeaveCriticalSection(&g_qCs);
    for (int i = 0; i < n; i++) GPObjLogAudit("[MCP] %s", lines[i]); // v9.5 misc: Action log + event only (gforce_fix.log has the arrival line)
    if (more) GPObjLogAudit("[MCP] +%u more raw read call(s) (each one is in gforce_fix.log)", more);
}

static void HandleFrame(PipeCtx* p, const char* json, DWORD len) {
    GPRpcCall* c = AllocCall();
    if (!c) { SendError(-1, E_BUSY, "too many calls in flight", "{\"retryMs\":100}"); return; }
    c->conn = p->conn;
    c->t0 = GetTickCount();
    if (!JParseDoc(&c->doc, json, (int)len)) {
        char e[96];
        Printable(e, sizeof(e), c->doc.err ? c->doc.err : "?", 80);
        GPLogNow("[MCP] protocol violation: bad JSON (%s)", e);
        SendError(-1, E_PARSE, e, NULL);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        Disconnect(p, "bad JSON", true);
        return;
    }
    const JDoc* d = &c->doc;
    const JNode* root = JN(d, d->root);
    if (!root || root->type != JT_OBJ) {
        GPLogNow("[MCP] protocol violation: request is not a JSON object (batches are not supported)");
        SendError(-1, E_INVALID, "request must be one JSON object", NULL);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        Disconnect(p, "not a JSON object", true);
        return;
    }
    const JNode* ver = JN(d, JGet(d, d->root, "jsonrpc"));
    const JNode* mth = JN(d, JGet(d, d->root, "method"));
    const JNode* idn = JN(d, JGet(d, d->root, "id"));
    const int pr = JGet(d, d->root, "params");
    const JNode* prn = JN(d, pr);
    long long id = -1;
    if (idn) {
        if (idn->type != JT_NUM || !idn->isInt || idn->i < 1 || idn->i > 0x7FFFFFFF) {
            SendError(-1, E_INVALID, "id must be an integer 1..2^31-1", NULL);
            CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
            return;
        }
        id = idn->i;
    }
    c->id = id;
    if (!ver || ver->type != JT_STR || strcmp(JS(d, ver), "2.0") || !mth || mth->type != JT_STR || (prn && prn->type != JT_OBJ)) {
        SendError(id, E_INVALID, "jsonrpc 2.0 object with a string method and object params expected", NULL);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        return;
    }
    c->params = pr;
    const char* method = JS(d, mth);
    if (id < 0) { Notification(method, c); CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE); return; }
    char mname[48];
    Printable(mname, sizeof(mname), method, 40);
    // kill switch (review 2026-11-10): a frame read in the same loop pass after [MCP] Server went off (or the fault latch)
    // is answered "stopping" and never queued; RunMain and GPRpcClaim re-check the same flags on the main thread.
    if (!g_wantServer || g_faultLatch) {
        SendError(id, E_STOPPING, g_faultLatch ? "the MCP server is latched off after faults" : "the MCP server was switched off in the overlay", NULL);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        return;
    }
    if (!p->hello && strcmp(method, "rpc.hello")) {
        SendError(id, E_INVALID, "rpc.hello must be the first request", NULL);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        Disconnect(p, "no rpc.hello", true);
        return;
    }
    int nm = 0;
    const RpcMethod* M = Methods(&nm);
    int mi = -1;
    for (int i = 0; i < nm && i < (int)(sizeof(g_meta) / sizeof(g_meta[0])); i++)
        if (g_meta[i].ok && !strcmp(M[i].name, method)) { mi = i; break; } // a row refused by the self-test does not exist
    if (mi < 0) {
        char dj[96];
        _snprintf_s(dj, sizeof(dj), _TRUNCATE, "{\"method\":\"%s\"}", mname);
        SendError(id, E_NOMETHOD, "method not found", dj);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        return;
    }
    c->mi = mi;
    const RpcMethod& m = M[mi];
    c->deadline = c->t0 + m.timeoutMs;
    InterlockedIncrement(&g_total);
    EnterCriticalSection(&g_infoCs);
    SCpy(g_info.lastMethod, sizeof(g_info.lastMethod), m.name);
    g_info.lastSerial = c->serial;
    g_info.lastTick = c->t0;
    if (m.kind == RK_ACT) g_info.lastActTick = c->t0;
    if (m.kind == RK_RAW_WRITE) g_info.lastRawTick = c->t0;
    LeaveCriticalSection(&g_infoCs);
    // audit: every ACT / RAW call with its params (re-serialised, <= 160 printable chars), before any gate. The Action log
    // gets the same line: ACT / RAW_WRITE from RunMain (main thread), RAW reads through the pipe-thread queue (AuditQueue).
    if (m.kind != RK_READ) {
        char ps[168];
        ParamsSummary(d, pr, ps, sizeof(ps));
        _snprintf_s(c->audit, sizeof(c->audit), _TRUNCATE, "%s %s", m.name, ps);
        GPLogNow("[MCP] #%u %s", c->serial, c->audit);
        if (m.kind == RK_RAW_READ) AuditQueue(c->serial, c->audit);
    }
    bool ok = CheckParams(c);
    DWORD retry = 0;
    if (ok && OvFaultBlocks(m.kind)) { // v1.6 fix: no in-game kill switch after an overlay fault = observe only
        CallError(c, E_DISABLED, "%s", kOvFaultWhy);
        JW* dd = DataBegin(c); JwKS(dd, "row", "overlay fault"); DataEnd(c);
        ok = false;
    }
    if (ok && m.kind == RK_ACT && !g_allowActions) {
        CallError(c, E_DISABLED, "actions are switched off in the overlay ([MCP] AllowActions = 0)");
        JW* dd = DataBegin(c); JwKS(dd, "row", "[MCP] AllowActions"); DataEnd(c);
        ok = false;
    }
    if (ok && m.kind == RK_RAW_WRITE && !g_rawWrite) {
        CallError(c, E_DISABLED, "raw memory writes are switched off in the overlay ([MCP] RawWrite = 0)");
        JW* dd = DataBegin(c); JwKS(dd, "row", "[MCP] RawWrite"); DataEnd(c);
        ok = false;
    }
    if (ok && m.feature >= 0 && !GPFeatureOk(m.feature)) {
        CallError(c, E_FEATURE, "feature '%s' is not available", GPFeatureName(m.feature));
        JW* dd = DataBegin(c); JwKS(dd, "feature", GPFeatureName(m.feature)); JwKS(dd, "why", GPFeatureWhy(m.feature)); DataEnd(c);
        ok = false;
    }
    if (ok && ((m.kind == RK_ACT && !Take(&g_bAct, 1, &retry)) || (m.kind == RK_RAW_WRITE && !Take(&g_bWrite, 1, &retry)) ||
               (m.thread == RT_CAPTURE && !Take(&g_bCap, 1, &retry)))) {
        CallError(c, E_BUSY, "rate limit");
        JW* dd = DataBegin(c); JwKI(dd, "retryMs", retry); DataEnd(c);
        ok = false;
    }
    if (ok && m.thread != RT_PIPE && g_inflight >= kMaxInflight) {
        CallError(c, E_BUSY, "%d calls in flight", (int)kMaxInflight);
        JW* dd = DataBegin(c); JwKI(dd, "retryMs", 50); DataEnd(c);
        ok = false;
    }
    if (ok && m.thread != RT_PIPE && GetTickCount() - (DWORD)g_lastPresent > 500) {
        CallError(c, E_TIMEOUT, "game not presenting (loading / minimised / device lost?): not run");
        JW* dd = DataBegin(c); JwKS(dd, "stage", "queued"); JwKB(dd, "ran", false); DataEnd(c);
        ok = false;
    }
    if (!ok) {
        if ((m.kind == RK_ACT || m.kind == RK_RAW_WRITE) && c->audit[0]) { // Action log: refused before it reached the game
            char t[kAudLen];
            _snprintf_s(t, sizeof(t), _TRUNCATE, "%.120s -> %s (not run)", c->audit, ErrName(c->err));
            AuditQueue(c->serial, t);
        }
        Respond(c);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        return;
    }
    if (m.thread == RT_PIPE) {
        bool exc = false;
        RunHandlerSEH(m.fn, c, &exc);
        if (exc) { JwReset(&c->res); CallError(c, E_EXCEPTION, "exception in the handler (caught)"); NoteException(m.name); }
        Respond(c);
        CallRelease(c, CF_PIPE_DONE | CF_MAIN_DONE);
        return;
    }
    InterlockedIncrement(&g_inflight);
    InterlockedExchange(&c->state, CS_QUEUED);
    PushMain(c);
}

// ============================================================================================
// Pipe-thread handlers (RT_PIPE): no engine access except SEH-guarded raw memory reads
// ============================================================================================
static DWORD g_nonce = 0;
static const char* KindName(int k) { return k == RK_ACT ? "ACT" : k == RK_READ ? "READ" : k == RK_RAW_READ ? "RAW_READ" : "RAW_WRITE"; }
static const char* ThreadName(int t) { return t == RT_PIPE ? "pipe" : t == RT_PRESENT ? "present" : t == RT_TICK ? "tick" : t == RT_FRAME ? "frame" : "capture"; }

static int H_Hello(GPRpcCall* c) {
    long long proto = 0;
    if (!PInt(c, "proto", 0, 1000, 0, &proto)) return 0;
    if (proto != RPC_PROTO) {
        CallError(c, E_INVALID, "protocol %d not supported (this proxy speaks %d)", (int)proto, (int)RPC_PROTO);
        JW* d = DataBegin(c); JwKI(d, "proto", RPC_PROTO); DataEnd(c);
        return 0;
    }
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "proto", RPC_PROTO);
    JwKS(w, "server", GPIG_NAME);
    JwKS(w, "gpigVersion", GPIG_VERSION);
    JwKH(w, "exeTs", kExeTs);
    JwKI(w, "pid", GetCurrentProcessId());
    JwKey(w, "sigs"); JwArr(w); JwInt(w, GPSigsMatched()); JwInt(w, GPSigsTotal()); JwEndA(w);
    JwKH(w, "methodsHash", g_methodsHash);
    JwKey(w, "limits"); JwObj(w); JwKI(w, "maxJson", kMaxJsonIn); JwKI(w, "maxRespJson", kMaxJsonOut); JwKI(w, "maxBin", kMaxBin); JwEnd(w);
    JwKH(w, "serverNonce", g_nonce);
    JwEnd(w);
    g_pc.hello = true;
    InterlockedExchange(&g_verified, 1);
    const char* cl = PStr(c, "client", 40);
    char cs[48];
    Printable(cs, sizeof(cs), cl ? cl : "?", 40);
    GPLogNow("[MCP] hello from %s (proto %d)", cs, (int)proto);
    return 0;
}

static void DescribeRow(JW* w, int i) {
    int n = 0;
    const RpcMethod& m = Methods(&n)[i];
    JwObj(w);
    JwKS(w, "name", m.name);
    JwKS(w, "summary", m.summary);
    JwKS(w, "desc", m.desc);
    JwKey(w, "params"); JwSep(w); JwRawS(w, m.params);
    JwKS(w, "result", m.result);
    JwKS(w, "kind", KindName(m.kind));
    JwKS(w, "thread", ThreadName(m.thread));
    if (m.feature >= 0) {
        JwKS(w, "feature", GPFeatureName(m.feature));
        JwKS(w, "featureName", GPFeatureName(m.feature));
        const bool ok = GPFeatureOk(m.feature);
        JwKB(w, "enabled", ok);
        JwKS(w, "why", ok ? "" : GPFeatureWhy(m.feature));
    } else {
        JwKB(w, "enabled", true);
    }
    JwKS(w, "confirm", (m.flags & RF_CONFIRM_ALWAYS) ? "always" : (m.flags & RF_CONFIRM_MAYBE) ? "maybe" : "never");
    JwKey(w, "flags");
    JwArr(w);
    static const char* const kF[8] = {"CONFIRM_MAYBE", "CONFIRM_ALWAYS", "DESTRUCTIVE", "DRYRUN", "ALWAYSLOAD", "BIGRESULT", "FLOW3", "USER_PROMPT"};
    for (int b = 0; b < 8; b++) if (m.flags & (1 << b)) JwStr(w, kF[b]);
    JwEndA(w);
    JwKI(w, "timeoutMs", m.timeoutMs);
    JwEnd(w);
}

static int H_Describe(GPRpcCall* c) {
    JW* w = &c->res;
    int n = 0;
    Methods(&n);
    JwObj(w);
    JwKI(w, "proto", RPC_PROTO);
    JwKH(w, "methodsHash", g_methodsHash);
    JwKS(w, "gpigVersion", GPIG_VERSION);
    JwKey(w, "methods");
    JwArr(w);
    for (int i = 0; i < n; i++) if (g_meta[i].ok) DescribeRow(w, i);
    JwEndA(w);
    JwKey(w, "enums");
    JwObj(w);
    JwKey(w, "flows");
    JwObj(w);
    static const int kFlows[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0xA, 0xB, 0x10, 0x11, 0x16, 0x17};
    for (int i = 0; i < (int)(sizeof(kFlows) / sizeof(kFlows[0])); i++) { char k[8]; _snprintf_s(k, sizeof(k), _TRUNCATE, "%d", kFlows[i]); JwKS(w, k, GPFlowName(kFlows[i])); }
    JwEnd(w);
    JwKey(w, "featureNames"); JwArr(w); for (int f = 0; f < GF_COUNT; f++) JwStr(w, GPFeatureName(f)); JwEndA(w);
    JwKey(w, "eventKinds"); // v9.5 spmcp: the kinds events.poll can filter on
    JwArr(w);
    static const char* const kEvKinds[] = {"flow", "map", "focus", "overlay", "action", "job", "mode", "death", "spawn", "spawner", "settings", "tap", "rpc", "fault", "memwrite"};
    for (size_t i = 0; i < sizeof(kEvKinds) / sizeof(kEvKinds[0]); i++) JwStr(w, kEvKinds[i]);
    JwEndA(w);
    JwKey(w, "enemyOps"); JwArr(w); for (int o = 1; o < EOP_COUNT; o++) JwStr(w, GPEnemyOpName(o)); JwEndA(w);
    JwKey(w, "objOps"); JwArr(w); for (int o = 1; o < OOP_COUNT; o++) JwStr(w, GPObjOpName(o)); JwEndA(w);
    JwKey(w, "keyRanges");
    JwObj(w);
    JwKS(w, "0x0001..", "enemy state op (EOP_*, enemyOps index + 1)");
    JwKS(w, "0x1000+mode", "enemy mode switch (low 12 bits of the mode id, ctrl vt[8])");
    JwKS(w, "0x48000", "raw message send (value = message id; always two clicks)");
    JwKS(w, "0x50000+slot", "data slot d0..d15 write (value = new u32)");
    JwKS(w, "0x60000+(proc<<4)+act", "script proc: act 0 run, 1 stop, 2 pause, 3 resume, 4 restart");
    JwKS(w, "0x70000+op", "lifecycle object op (objOps index + 1: Wake / Sleep / RestartScript / Fire / Kill / Broadcast / SpawnContents / ClearStoredState)");
    JwKS(w, "0x80000+op", "BaseScript visual op (RemoveBody / ResetLabel / HitPoke / DropLoot)");
    JwKS(w, "0x90000+op", "experimental (needs [Target] ExperimentalActions=1)");
    JwKS(w, "0xA0000+hash", "experimental Respawn as <variant> (16-bit variant identity, = the Target tab's row)");
    JwKS(w, "0xB0000 / 0xB0001", "device power Disable / Enable (gamescript op 0x85 setter, Security devices)");
    JwKS(w, "0xB1000+msg", "the controller's engine-entry message (message id below 0x1000, keys 0xB1000..0xB1FFF), sent like the tab's Messages row");
    // ---- v9.5 vision begin ----
    JwKS(w, "0xC0000..0xC0003", "vision (XCharacterVision at handler+0x568 + controller +0xCC..): range (value = metres 0..1000), yaw / pitch half-angle (value = degrees 0..360; a plain JSON number, fractions allowed), reset to authored (no value); writes the handler struct and the controller on the tick");
    // ---- v9.5 vision end ----
    // ---- v9.5 integ begin ----
    JwKS(w, "0xD0000..0xDFFFF", "spawner: the overlay's two-click keys (Level tab Spawner, Target tab spawn rows), not entity.invoke keys: the assistant uses spawn.create / spawn.despawn / spawn.putback");
    JwKS(w, "0xE0000..0xEFFFF", "Doorway block: the overlay's two-click keys (Target tab), not entity.invoke keys: each suggested row sends one catalog message to its target trigger; over this link focus that trigger and use its entity.actions rows");
    // ---- v9.5 integ end ----
    // ---- v9.5 object begin ----
    JwKS(w, "0xF0000+id", "catalog message row of the target's class (low 12 bits of a 0x4108xxxx id; the Target tab's Actions + Messages rows, same gates and two-click rules; Disable = 0xF0021, Enable = 0xF0022)");
    JwKS(w, "0xF1000 / 0xF1001", "area rows: Unload area = msg 0x21 to the slot-7 parent TR_Distance (hides its awake descendants, listed in the row) / Enable parent = msg 0x22");
    // ---- v9.5 object end ----
    JwKS(w, "focusRule", "every key acts on the shared focus only (focus.set first); rows of an unfocused target are disabled");
    JwEnd(w);
    JwEnd(w);
    JwEnd(w);
    return 0;
}

static void TapStatsJson(JW* w);
static int H_Status(GPRpcCall* c) {
    JW* w = &c->res;
    JwObj(w);
    JwKS(w, "gpigVersion", GPIG_VERSION);
    JwKH(w, "exeTs", kExeTs);
    JwKey(w, "sigs"); JwArr(w); JwInt(w, GPSigsMatched()); JwInt(w, GPSigsTotal()); JwEndA(w);
    JwKey(w, "features");
    JwArr(w);
    for (int f = 0; f < GF_COUNT; f++) {
        const bool ok = GPFeatureOk(f);
        JwObj(w); JwKS(w, "name", GPFeatureName(f)); JwKB(w, "ok", ok); if (!ok) JwKS(w, "why", GPFeatureWhy(f)); JwEnd(w);
    }
    JwEndA(w);
    JwKB(w, "tickHooked", g_tickHooked);
    JwKey(w, "overlay"); JwObj(w); JwKB(w, "active", g_gpActive); JwKB(w, "fault", g_gpFault != 0); JwKB(w, "open", g_gpOpen != 0);
    JwKB(w, "pinned", g_gpPinned != 0); JwEnd(w);
    JwKey(w, "mcp"); JwObj(w); JwKB(w, "server", g_wantServer != 0); JwKB(w, "allowActions", g_allowActions != 0);
    JwKB(w, "rawWrite", g_rawWrite != 0); JwKB(w, "tap", g_tapWanted != 0); JwKB(w, "autoStart", g_autoStart != 0);
    JwKB(w, "faultLatch", g_faultLatch != 0);
    JwKB(w, "observeOnlyOverlayFault", g_gpFault != 0); // v1.6 fix: ACT / RAW_WRITE refused after an overlay fault
    JwEnd(w);
    const LONG flow = g_cFlow;
    const DWORD now = GetTickCount();
    JwKey(w, "cached"); JwObj(w); JwKI(w, "flow", flow); JwKS(w, "flowName", GPFlowName(flow)); JwKH(w, "map", (DWORD)g_cMap);
    JwKS(w, "mapName", MapName((DWORD)g_cMap)); JwKI(w, "ageMs", g_cTick ? (long long)(now - (DWORD)g_cTick) : -1);
    JwKI(w, "frame", g_frame); JwKI(w, "msSinceLastPresent", g_lastPresent ? (long long)(now - (DWORD)g_lastPresent) : -1); JwEnd(w);
    JwKey(w, "tap"); TapStatsJson(w);
    EnterCriticalSection(&g_infoCs);
    JwKey(w, "calls"); JwObj(w); JwKI(w, "total", g_total); JwKI(w, "inflight", g_inflight); JwKS(w, "lastMethod", g_info.lastMethod);
    JwKS(w, "lastError", g_info.lastErr); JwEnd(w);
    LeaveCriticalSection(&g_infoCs);
    JwEnd(w);
    return 0;
}

// ============================================================================================
// [VR] vr.status (pipe thread, read-only): one VrSnapshot copy of g_vr (gpig_vr.h), then JSON. Size switches, the probe and
// stereo on / off are user-only (overlay Settings > VR); the only g_vr writes of a method are settings.set on the [VR]
// stereo tuning rows of the assistant allowlist (gpig_settings.cpp kMcpRows). vr.capture (below frame.capture) reads the
// eye texture. Text fields of the copy are read with their array bound.
// ============================================================================================
static void VrJsStr(JW* w, const char* k, const char* s, size_t cap) { JwKey(w, k); JwStrN(w, s, (int)strnlen(s, cap)); }
#define VR_JS(w, k, field) VrJsStr((w), (k), (field), sizeof(field))
static void VrJsLuid(JW* w, const char* k, const LUID& l, bool ok) {
    if (ok) JwFmt(w, k, "%08X:%08X", (unsigned)l.HighPart, (unsigned)l.LowPart);
    else { JwKey(w, k); JwNull(w); }
}
static void VrJsVer(JW* w, const char* k, unsigned long long v) { // XrVersion: major 16 / minor 16 / patch 32 bits
    JwFmt(w, k, "%u.%u.%u", (unsigned)((v >> 48) & 0xFFFF), (unsigned)((v >> 32) & 0xFFFF), (unsigned)(v & 0xFFFFFFFFull));
}
static void VrJsSizeText(JW* w, const char* k, int code, bool resolutionKey) {
    char t[24];
    VrSizeText(code, resolutionKey, t, sizeof(t));
    JwKS(w, k, t);
}
static void VrJsPath(JW* w, const char* k, const wchar_t* s, size_t cap) { // UTF-8 copy of a wide path
    char b[MAX_PATH * 3 + 4];
    const int n = (int)wcsnlen(s, cap);
    const int m = n ? WideCharToMultiByte(CP_UTF8, 0, s, n, b, (int)sizeof(b) - 1, NULL, NULL) : 0;
    b[m > 0 ? m : 0] = 0;
    JwKS(w, k, b);
}
static void VrJsVa(JW* w, const VrVaSample& v, DWORD now) { // value only: the caller wrote the key or is in an array
    if (!v.tick) { JwNull(w); return; }
    JwObj(w);
    VR_JS(w, "why", v.why);
    JwKI(w, "msAgo", (long long)(DWORD)(now - v.tick));
    JwKI(w, "freeMB", v.freeMB); JwKI(w, "largestMB", v.largestMB); JwKI(w, "freeRegions", v.freeRegions);
    JwKI(w, "commitMB", v.commitMB); JwKI(w, "reserveMB", v.reserveMB);
    JwEnd(w);
}
static void VrJsConfig(JW* w, const VrConfig& c) {
    JwObj(w);
    JwKS(w, "mode", VrModeName(c.mode));
    JwKS(w, "backend", VrBackendName(c.backend));
    JwKS(w, "loader", VrLoaderName(c.loader));
    JwKS(w, "runtime", VrRuntimeSelName(c.runtime));
    VrJsPath(w, "runtimePath", c.runtimePath, MAX_PATH);
    JwKB(w, "probeSecondRuntime", c.probeSecond != 0);
    JwKB(w, "forceWindowed", c.forceWindowed != 0);
    VrJsSizeText(w, "resolution", c.resolution, true);
    JwKF(w, "renderScale", c.renderScale100 / 100.0);
    VrJsSizeText(w, "mirrorWindow", c.mirror, false);
    JwKI(w, "log", c.log);
    JwKB(w, "stereo", c.stereo != 0);
    JwKS(w, "mirrorMode", VrMirrorModeName(c.mirrorMode));
    JwKI(w, "mirrorFps", c.mirrorFps);
    JwKey(w, "testFov"); JwObj(w);
    JwKF(w, "left", c.testFovDeg[VRFOV_LEFT]); JwKF(w, "right", c.testFovDeg[VRFOV_RIGHT]);
    JwKF(w, "up", c.testFovDeg[VRFOV_UP]); JwKF(w, "down", c.testFovDeg[VRFOV_DOWN]);
    JwEnd(w);
    JwKF(w, "testIpdMm", c.testIpdMm);
    JwKF(w, "cullMarginDeg", c.cullMarginDeg);
    JwKS(w, "noiseInVR", VrNoiseName(c.noise));
    JwKB(w, "glowEyeFix", c.glowFix != 0);
    JwKB(w, "polyEyeFix", c.polyFix != 0);
    JwKB(w, "refractEyeFix", c.refrFix != 0);
    JwKS(w, "flaresInVR", VrFlaresName(c.flares));
    JwKF(w, "flareAlphaVR", c.flareAlpha);
    JwKB(w, "projEyeFix", c.projFix != 0);
    JwKB(w, "fadeEyeFix", c.fadeFix != 0);
    JwKF(w, "worldScale", c.worldScale);
    JwKB(w, "followRuntimeResolution", c.followRuntimeRes != 0);
    JwKB(w, "allowAboveRuntimeMax", c.allowAboveMax != 0);
    JwKS(w, "space", VrSpaceSelName(c.space));
    JwKS(w, "moochSteer", VrMoochSteerName(c.moochSteer));
    JwKS(w, "moochView", VrMoochViewName(c.moochView));
    JwKS(w, "moochPitchShape", VrMoochShapeName(c.moochShape));
    JwKF(w, "moochPitchDeadzoneDeg", c.moochPitchDzDeg);
    JwKF(w, "moochPitchGain", c.moochPitchGain);
    JwKF(w, "moochMaxClimbDeg", c.moochMaxClimbDeg);
    JwKB(w, "moochPitchEngage", c.moochEngage != 0);
    JwKF(w, "moochPitchYawLimitDeg", c.moochYawLimitDeg);
    JwKF(w, "moochYawDeadzoneDeg", c.moochYawDzDeg);
    JwKF(w, "moochTurnGain", c.moochTurnGain);
    JwKB(w, "moochSteerOnlyMoving", c.moochOnlyMoving != 0);
    JwKF(w, "moochChaseDist", c.moochChaseDist);
    JwKF(w, "moochChaseRaiseDeg", c.moochRaiseDeg);
    JwKS(w, "moochChaseYaw", VrMoochChaseYawName(c.moochChaseYaw));
    JwKF(w, "moochParallaxMaxDeg", c.moochParallaxDeg);
    JwKF(w, "moochLeanMax", c.moochLeanMax);
    JwKF(w, "moochLeanSettleSec", c.moochSettleSec);
    JwKB(w, "firstPerson", c.firstPerson != 0);
    JwKB(w, "fpUpright", c.fpUpright != 0);
    JwKS(w, "fpStanceMethod", VrFpMethodName(c.fpMethod));
    JwKS(w, "fpFoursMode", VrFpFoursModeName(c.fpFoursMode));
    JwKF(w, "fpFoursAutoUpSec", c.fpAutoUpSec);
    JwKS(w, "fpFoursStayStopped", VrFpStayStoppedName(c.fpStayStopped));
    JwKB(w, "fpFoursClearOnBoost", c.fpClearOnBoost != 0);
    JwKB(w, "fpPostBoostRun", c.fpPostBoostRun != 0);
    JwKS(w, "fpEyeSource", VrFpEyeSourceName(c.fpEyeSource));
    JwKF(w, "fpEyeHeight", c.fpEyeH);
    JwKF(w, "fpFoursEyeHeight", c.fpFoursH);
    JwKF(w, "fpEyeForward", c.fpEyeF);
    JwKF(w, "fpFoursEyeForward", c.fpFoursF);
    JwKF(w, "fpStanceEaseSec", c.fpEaseSec);
    JwKF(w, "fpEyeSmoothSec", c.fpSmoothSec);
    JwKF(w, "fpLeanMax", c.fpLeanMax);
    JwKF(w, "fpLeanMaxUp", c.fpLeanUp);
    JwKI(w, "fpBlinkMs", c.fpBlinkMs);
    JwKF(w, "fpBlinkJump", c.fpBlinkJump);
    JwKS(w, "fpMoveDir", VrFpMoveDirName(c.fpMoveDir));
    JwKF(w, "fpTurnGain", c.fpTurnGain);
    JwKF(w, "fpRigShrink", c.fpRigShrink);
    JwKS(w, "fpHide", VrFpHideName(c.fpHide));
    JwKF(w, "fpMoochHideDist", c.fpMoochHide);
    JwKB(w, "fpStanceFlatTest", c.fpFlatTest != 0);
    JwKS(w, "fpBody", VrBodyModeName(c.fpBody));
    JwKF(w, "fpBodyEyeForward", c.fpBodyEyeF);
    JwKS(w, "fpShadow", VrBodyShadowName(c.fpShadow));
    JwKB(w, "fpBodyJetpack", c.fpBodyJetpack != 0);
    JwKB(w, "fpBodyFlatTest", c.fpBodyFlat != 0);
    JwKI(w, "fpBodyDebugMask", c.fpBodyDbgMask);
    JwKI(w, "fpBodyDebugBone", c.fpBodyDbgBone);
    char key[48];
    GPHotkeyName(GPHotkeyGet(GPHK_VR_FOURS), key, sizeof(key));
    JwKS(w, "foursKey", key);
    JwEnd(w);
}
// stereo (g_vr.stereo, published by gpig_vr_render.cpp about once per second and at once on a state change)
static void VrJsCheck(JW* w, const char* k, const VrProjCheck& q, bool asym) {
    JwKey(w, k);
    JwObj(w);
    JwKB(w, "ran", q.ran); JwKB(w, "ok", q.ok); JwKI(w, "runs", q.runs);
    if (asym) {
        JwKF(w, "sep", q.sep); JwKF(w, "conv", q.conv);
        if (q.conv > 0.0f) JwKF(w, "expectedSum", (double)q.sep / (double)q.conv);
        else { JwKey(w, "expectedSum"); JwNull(w); }
        JwKF(w, "tanL", q.tanL); JwKF(w, "tanR", q.tanR); JwKF(w, "sum", q.sum); JwKF(w, "roundTripErr", q.roundTripErr);
    } else {
        JwKF(w, "maxErrXY", q.maxErrXY); JwKF(w, "maxErrZ", q.maxErrZ);
    }
    VR_JS(w, "detail", q.detail);
    JwEnd(w);
}
static void VrJsMatrix(JW* w, const char* k, const float* m) {
    JwKey(w, k);
    JwArr(w);
    for (int i = 0; i < 16; i++) JwF(w, m[i]);
    JwEndA(w);
}
static void VrJsStereo(JW* w, const GPVrState& s) {
    static const char* const kState[] = {"off", "blocked", "armed"};
    static const char* const kPatchId[VRRP_ALL] = {"R1", "R2", "R3", "R4", "R5", "R6", "R7"};
    static const DWORD kPatchAddr[VRRP_ALL] = {0x00657BCF, 0x00657C53, 0x00657C97, 0x00657CB9, 0x00657C88, 0x0061085E,
                                               0x0046C248};
    static const char* const kPatchState[] = {"stock", "ours", "foreign"};
    static const char* const kFixId[VRFS_N] = {"FL1"};
    static const DWORD kFixAddr[VRFS_N] = {0x00666156};
    const VrStereoStatus& t = s.stereo;
    // the stereo state machine runs only in the Ex device's Present: Stereo=1 without the Ex device reads as blocked
    const bool noEx = s.cfg.stereo && !s.d3d.exDevice && t.state != VRST_ARMED;
    JwObj(w);
    if (noEx) {
        char why[160];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "no Ex device: %s", s.d3d.exWhy[0] ? s.d3d.exWhy : "not created");
        JwKS(w, "state", "blocked");
        VR_JS(w, "why", why);
    } else {
        JwKS(w, "state", t.state >= VRST_OFF && t.state <= VRST_ARMED ? kState[t.state] : "?");
        VR_JS(w, "why", t.why);
    }
    JwKB(w, "latched", t.latched);
    JwKI(w, "arms", t.arms); JwKI(w, "disarms", t.disarms);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", t.gateDone); JwKB(w, "ok", t.gate.ok); VR_JS(w, "why", t.gate.why);
    // per-fix signature gates: a refused one turns off only its restore (stereo arms without it)
    JwKey(w, "polyEyeFix"); JwObj(w); JwKB(w, "ok", t.polyGate.ok); VR_JS(w, "why", t.polyGate.why); JwEnd(w);
    JwKey(w, "refractEyeFix"); JwObj(w); JwKB(w, "ok", t.refrGate.ok); VR_JS(w, "why", t.refrGate.why); JwEnd(w);
    JwKey(w, "flareEyeFix"); JwObj(w); JwKB(w, "ok", t.flareGate.ok); VR_JS(w, "why", t.flareGate.why); JwEnd(w);
    JwKey(w, "projEyeFix"); JwObj(w); JwKB(w, "ok", t.projGate.ok); VR_JS(w, "why", t.projGate.why); JwEnd(w);
    JwKey(w, "fadeEyeFix"); JwObj(w); JwKB(w, "ok", t.fadeGate.ok); VR_JS(w, "why", t.fadeGate.why); JwEnd(w);
    JwKey(w, "probes"); JwObj(w); JwKB(w, "ok", t.probeGate.ok); VR_JS(w, "why", t.probeGate.why); JwEnd(w);
    JwEnd(w);
    JwKey(w, "patches");
    JwArr(w);
    for (int i = 0; i < VRRP_ALL; i++) {
        JwObj(w);
        JwKS(w, "id", kPatchId[i]); JwKH(w, "addr", kPatchAddr[i]);
        JwKS(w, "state", t.patch[i] <= VRPS_FOREIGN ? kPatchState[t.patch[i]] : "?");
        JwEnd(w);
    }
    JwEndA(w);
    // fix sites (own table; a refused or foreign one turns off only its fix): FL1 = FlareEyeFix
    JwKey(w, "fixPatches");
    JwArr(w);
    for (int i = 0; i < VRFS_N; i++) {
        JwObj(w);
        JwKS(w, "id", kFixId[i]); JwKH(w, "addr", kFixAddr[i]);
        JwKS(w, "state", t.fixPatch[i] <= VRPS_FOREIGN ? kPatchState[t.fixPatch[i]] : "?");
        JwEnd(w);
    }
    JwEndA(w);
    JwKey(w, "eye"); JwObj(w);
    JwKB(w, "ok", t.eyeOk); JwKI(w, "w", t.eyeW); JwKI(w, "h", t.eyeH); JwKI(w, "fmt", t.eyeFmt); JwKH(w, "handle", t.eyeHandle);
    JwKI(w, "gen", t.eyeGen); JwKH(w, "hr", (DWORD)t.eyeHr); JwKB(w, "conversionOk", t.convOk); JwKB(w, "conversionBackOk", t.convBackOk);
    JwKB(w, "stretchFromTexture", t.stretchFromTex); JwKB(w, "stretchLinear", t.stretchLinear);
    JwEnd(w);
    JwKey(w, "backBuffer"); JwObj(w);
    JwKI(w, "w", t.bbW); JwKI(w, "h", t.bbH); JwKI(w, "fmt", t.bbFmt); JwKB(w, "rt0IsBackBuffer", t.rtIsBb);
    JwEnd(w);
    JwKey(w, "frames"); JwObj(w);
    JwKI(w, "loops", t.loops); JwKI(w, "fresh", t.fresh); JwKI(w, "stale", t.stale); JwKI(w, "copyFails", t.copyFails);
    JwKI(w, "p1Calls", t.p1Calls); JwKI(w, "p1World", t.p1World); JwKI(w, "p1Early", t.p1Early); JwKI(w, "validStamp", t.validStamp);
    JwKI(w, "childWindows", t.childWindows);
    JwEnd(w);
    JwKey(w, "projection"); JwObj(w);
    JwKey(w, "fov"); JwObj(w);
    JwKF(w, "left", t.fov[VRFOV_LEFT]); JwKF(w, "right", t.fov[VRFOV_RIGHT]); JwKF(w, "up", t.fov[VRFOV_UP]); JwKF(w, "down", t.fov[VRFOV_DOWN]);
    JwEnd(w);
    JwKF(w, "ipdMm", t.ipdMm); JwKF(w, "worldScale", t.worldScale); JwKF(w, "sep", t.sep);
    if (t.sepSavedOk) JwKF(w, "sepSaved", t.sepSaved);
    else { JwKey(w, "sepSaved"); JwNull(w); }
    JwKF(w, "near", t.nearN); JwKF(w, "far", t.farF);
    VrJsMatrix(w, "left", t.projL);
    VrJsMatrix(w, "right", t.projR);
    VrJsCheck(w, "selfTest", t.selfTest, false);
    VrJsCheck(w, "asymmetry", t.asym, true);
    JwEnd(w);
    JwKey(w, "cull"); JwObj(w);
    JwKB(w, "hook", t.cullHook); VR_JS(w, "why", t.cullWhy); JwKF(w, "inDeg", t.cullInDeg); JwKF(w, "outDeg", t.cullOutDeg);
    JwKI(w, "calls", t.cullCalls); JwKF(w, "marginDeg", t.cullMarginDeg); JwKF(w, "aspect", t.cullAspect); JwKI(w, "cam6D", t.cullCam6D);
    JwKB(w, "clamped", t.cullClamped);
    JwEnd(w);
    // R7 world pass (0x46C248, XGameWnd's world camera): passes, widened ones, fields changed during the build
    JwKey(w, "pass"); JwObj(w);
    JwKI(w, "calls", t.passCalls); JwKI(w, "widened", t.passWidened); JwKI(w, "changed", t.passChanged);
    JwKH(w, "modeId", t.passModeId); JwKF(w, "inDeg", t.passInDeg); JwKF(w, "outDeg", t.passOutDeg);
    JwEnd(w);
    JwKey(w, "mirror"); JwObj(w);
    JwKS(w, "mode", VrMirrorModeName(t.mirrorMode)); JwKI(w, "fps", t.mirrorFps);
    JwKI(w, "presented", t.presented); JwKI(w, "skipped", t.skipped); JwKI(w, "menuForced", t.menuForced);
    JwKI(w, "sizeForced", t.sizeForced); JwKI(w, "stateForced", t.stateForced); JwKI(w, "fenceWaits", t.fenceWaits);
    JwKI(w, "fenceTimeouts", t.fenceTimeouts); JwKI(w, "composeFails", t.composeFails); JwKI(w, "composeStale", t.composeStale);
    VR_JS(w, "why", t.mirrorWhy);
    JwEnd(w);
    const VrStereoTiming& m = t.timing;
    JwKey(w, "timing"); JwObj(w);
    JwKI(w, "frames", m.frames); JwKF(w, "tickHz", m.tickHz); JwKF(w, "presentHz", m.presentHz);
    JwKey(w, "cpu"); JwObj(w);
    JwKF(w, "queue", m.cpuQueueMs); JwKF(w, "eye2", m.cpuEye2Ms); JwKF(w, "seam", m.cpuSeamMs); JwKF(w, "eye1", m.cpuEye1Ms);
    JwKF(w, "copy", m.cpuCopyMs);
    JwEnd(w);
    JwKey(w, "gpu"); JwObj(w);
    JwKB(w, "ok", m.gpuOk); JwKF(w, "eye2", m.gpuEye2Ms); JwKF(w, "seam", m.gpuSeamMs); JwKF(w, "eye1", m.gpuEye1Ms);
    JwKF(w, "copy", m.gpuCopyMs);
    JwEnd(w);
    JwEnd(w);
    JwKey(w, "logs"); JwObj(w);
    JwKI(w, "glowFrames", t.glowFrames); JwKI(w, "glowRestored", t.glowRestored); JwKI(w, "glowFlagAtSeam", t.glowFlagAtSeam);
    JwKI(w, "glowMissed", t.glowMissed); JwKI(w, "noiseFrames", t.noiseFrames); JwKS(w, "noiseMode", VrNoiseName(t.noiseMode));
    JwKI(w, "fadeFrames", t.fadeFrames); JwKI(w, "seamPointFilter", t.seamPointFilter);
    JwKI(w, "polyFrames", t.polyFrames); JwKI(w, "polyRestored", t.polyRestored); JwKI(w, "polyMissed", t.polyMissed);
    JwKI(w, "refrFrames", t.refrFrames); JwKI(w, "refrRestored", t.refrRestored);
    // FlareEyeFix (FL1): mode as used, thunk calls, updates skipped (off), flares placed per eye, quads moved, loops,
    // flares left as the engine drew them (mismatch / odd record / store full / no eye data), words not ours at a write
    JwKey(w, "flare"); JwObj(w);
    JwKS(w, "mode", VrFlaresName(t.flareMode)); JwKI(w, "calls", t.flareCalls); JwKI(w, "off", t.flareOff);
    JwKI(w, "elems", t.flareElems); JwKI(w, "rects", t.flareRects); JwKI(w, "frames", t.flareFrames);
    JwKI(w, "mismatch", t.flareMismatch); JwKI(w, "missed", t.flareMissed); JwKI(w, "oddRec", t.flareOddRec);
    JwKI(w, "cap", t.flareCap); JwKI(w, "stale", t.flareStale);
    JwEnd(w);
    JwKI(w, "projFrames", t.projFrames); JwKI(w, "projRestored", t.projRestored);
    JwKI(w, "fadeCleared", t.fadeCleared); JwKI(w, "noClearFrames", t.noClearFrames);
    // probes (counters only): display batch pending at eye 2, other screen-locked 2D records, blur overlays
    JwKI(w, "batchAtEye2", t.batchAtEye2); JwKI(w, "batchMax", t.batchMax);
    JwKI(w, "twoDOther", t.twoDOther); JwKI(w, "twoDOtherMax", t.twoDOtherMax); JwKH(w, "twoDTypes", t.twoDTypes);
    JwKI(w, "blurFrames", t.blurFrames); JwKI(w, "blurUvNonId", t.blurUvNonId);
    JwKey(w, "filter");
    if (t.filterOk) { JwArr(w); JwF(w, t.filter[0]); JwF(w, t.filter[1]); JwF(w, t.filter[2]); JwEndA(w); }
    else JwNull(w);
    JwEnd(w);
    JwKB(w, "faulted", t.faulted);
    VR_JS(w, "faultWhere", t.faultWhere);
    JwEnd(w);
}
static void VrJsGates(JW* w, const GPVrState& s) {
    static const char* const kName[VRG_COUNT] = {"EX", "LOCK", "SWITCH", "S7", "TICK"};
    JwArr(w);
    for (int g = 0; g < VRG_COUNT; g++) {
        JwObj(w);
        JwKS(w, "name", kName[g]);
        JwKB(w, "ok", s.gate[g].ok);
        if (!s.gate[g].ok) {
            if (s.gate[g].why[0]) VR_JS(w, "why", s.gate[g].why);
            else JwKS(w, "why", "not evaluated (no Direct3DCreate9 with [VR] Enabled=1 yet)");
        }
        JwEnd(w);
    }
    JwEndA(w);
}
static void VrJsPerKind(JW* w, const char* k, const DWORD* v) {
    JwKey(w, k);
    JwObj(w);
    JwKI(w, "tex", v[VRCR_TEX]); JwKI(w, "vol", v[VRCR_VOL]); JwKI(w, "cube", v[VRCR_CUBE]); JwKI(w, "vb", v[VRCR_VB]);
    JwKI(w, "ib", v[VRCR_IB]);
    JwEnd(w);
}
static void VrJsPp(JW* w, const VrD3d9Status& d) {
    const D3DPRESENT_PARAMETERS& p = d.ppAfterReset;
    JwKey(w, "ppAfterReset");
    JwObj(w);
    JwKB(w, "valid", d.ppValid);
    JwKH(w, "hr", (DWORD)d.lastResetHr);
    JwKI(w, "w", p.BackBufferWidth); JwKI(w, "h", p.BackBufferHeight); JwKI(w, "fmt", (int)p.BackBufferFormat);
    JwKI(w, "count", p.BackBufferCount); JwKI(w, "ms", (int)p.MultiSampleType); JwKI(w, "swap", (int)p.SwapEffect);
    JwKI(w, "windowed", p.Windowed); JwKI(w, "ds", p.EnableAutoDepthStencil ? (int)p.AutoDepthStencilFormat : 0);
    JwKH(w, "flags", p.Flags); JwKI(w, "refresh", p.FullScreen_RefreshRateInHz); JwKH(w, "interval", p.PresentationInterval);
    JwEnd(w);
}
static void VrJsMode(JW* w, const char* k, const VrModeInfo& m) { // scan: 0 unknown, 1 progressive, 2 interlaced
    JwKey(w, k);
    if (!m.ok) { JwNull(w); return; }
    JwObj(w);
    JwKI(w, "w", m.w); JwKI(w, "h", m.h); JwKI(w, "refresh", m.refresh); JwKI(w, "fmt", m.fmt); JwKI(w, "scan", m.scan);
    JwEnd(w);
}
static void VrJsShim(JW* w, const VrD3d9Status& d) {
    JwKey(w, "shim");
    JwObj(w);
    JwKI(w, "staged", d.shimLocks); JwKI(w, "tight", d.shimTight); JwKI(w, "passThrough", d.shimPassThrough);
    JwKI(w, "otherPitch", d.shimOtherPitch); JwKI(w, "overruns", d.shimOverruns);
    JwKey(w, "pitches");
    JwArr(w);
    const int n = d.nPitches < 0 ? 0 : d.nPitches > VRPITCH_N ? VRPITCH_N : d.nPitches;
    for (int i = 0; i < n; i++) {
        const VrPitchPair& q = d.pitches[i];
        JwObj(w);
        JwKI(w, "fmt", q.fmt); JwKI(w, "w", q.w); JwKI(w, "tight", q.tight); JwKI(w, "real", q.real); JwKH(w, "ret", q.ret);
        JwKB(w, "staged", q.staged);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
}
static void VrJsD3d9(JW* w, const VrD3d9Status& d) {
    static const char* const kKind[VRCR_N] = {"tex", "vol", "cube", "vb", "ib"};
    JwObj(w);
    JwKB(w, "exObject", d.exObject); JwKB(w, "exDevice", d.exDevice); JwKB(w, "deviceDead", d.deviceDead);
    JwKB(w, "windowed", d.windowed); JwKB(w, "plainFallback", d.plainFallback);
    VR_JS(w, "why", d.exWhy);
    JwKI(w, "adapter", d.adapter); JwKI(w, "adapterCount", d.adapterCount);
    VrJsLuid(w, "luid", d.luid, d.luidOk);
    VR_JS(w, "adapterDesc", d.adapterDesc);
    JwKI(w, "xdAdapter", d.xdAdapter); JwKI(w, "xdAdapterCount", d.xdAdapterCount); JwKB(w, "xdAdapterOk", d.xdAdapterOk);
    JwKey(w, "caps"); JwObj(w); JwKB(w, "ok", d.capsOk); JwKI(w, "maxTextureWidth", d.capsMaxTexW);
    JwKI(w, "maxTextureHeight", d.capsMaxTexH); JwEnd(w);
    JwKI(w, "devTid", d.devTid); JwKI(w, "creates", d.creates); JwKI(w, "resets", d.resets);
    JwKey(w, "bb"); JwObj(w); JwKI(w, "w", d.bbW); JwKI(w, "h", d.bbH); JwEnd(w);
    VrJsPp(w, d);
    JwKey(w, "fullscreen"); JwObj(w); // ForceWindowed=0: desktop mode, the mode passed to CreateDeviceEx / ResetEx
    VrJsMode(w, "desktop", d.desktopMode); VrJsMode(w, "mode", d.fullscreenMode); JwKI(w, "attempt", d.fullscreenAttempt);
    JwKI(w, "plainResets", d.fullscreenPlainResets); JwKI(w, "recoveries", d.fullscreenRecoveries);
    VR_JS(w, "recoveryWait", d.fullscreenWait);
    JwEnd(w);
    JwKey(w, "present"); JwObj(w); JwKI(w, "count", d.presents); JwKI(w, "occluded", d.presentOccluded);
    JwKI(w, "modeChanged", d.presentModeChanged); JwKI(w, "lost", d.presentLost); JwKI(w, "hung", d.presentHung);
    JwKI(w, "removed", d.presentRemoved); JwEnd(w);
    JwKey(w, "createCalls"); // per method: requested pool D(EFAULT), M(ANAGED), S(YSTEMMEM), X (SCRATCH)
    JwObj(w);
    for (int k = 0; k < VRCR_N; k++) {
        JwKey(w, kKind[k]);
        JwArr(w);
        for (int p = 0; p < VRPOOL_N; p++) JwU(w, d.pools[k][p]);
        JwEndA(w);
    }
    JwEnd(w);
    VrJsPerKind(w, "remapped", d.remapped);
    VrJsPerKind(w, "remapFailed", d.remapFailed);
    JwKey(w, "foreignThread"); JwObj(w); JwKI(w, "count", d.foreignThread); JwKI(w, "lastTid", d.foreignTid); JwEnd(w);
    JwKey(w, "managedSites");
    JwArr(w);
    const int n = d.nManagedSites < 0 ? 0 : d.nManagedSites > VRSITE_N ? VRSITE_N : d.nManagedSites;
    for (int i = 0; i < n; i++) {
        JwObj(w); JwKH(w, "ret", d.managedSites[i].ret); VR_JS(w, "module", d.managedSites[i].module); JwKI(w, "n", d.managedSites[i].n); JwEnd(w);
    }
    JwEndA(w);
    VrJsShim(w, d);
    JwEnd(w);
}
static void VrJsSize(JW* w, const VrSizeStatus& z, DWORD now) {
    JwObj(w);
    JwKB(w, "lock", z.lock); JwKI(w, "lockW", z.lockW); JwKI(w, "lockH", z.lockH);
    JwKI(w, "gameW", z.gameW); JwKI(w, "gameH", z.gameH); JwKB(w, "gameXdSaved", z.gameXdSaved);
    JwKS(w, "state", z.state == VRSW_WAITING ? "waiting" : z.state == VRSW_PENDING ? "pending" : "idle");
    VR_JS(w, "waitWhy", z.waitWhy);
    JwKI(w, "pendingPresents", z.pendingPresents);
    JwKey(w, "req"); JwObj(w); JwKB(w, "lock", z.reqLock); JwKI(w, "w", z.reqW); JwKI(w, "h", z.reqH); JwEnd(w);
    JwKI(w, "switches", z.switches); JwKI(w, "switchFails", z.switchFails);
    JwKI(w, "msSinceSwitch", z.lastSwitchTick ? (long long)(DWORD)(now - z.lastSwitchTick) : -1);
    JwKI(w, "fallbackLevel", z.fallbackLevel);
    VR_JS(w, "lastResult", z.lastResult);
    JwKey(w, "xd"); JwObj(w);
    JwKB(w, "ok", z.xdOk); JwKI(w, "u04", z.xd04); JwKI(w, "u06", z.xd06); JwKI(w, "u0A", z.xd0A); JwKI(w, "u0C", z.xd0C);
    JwKI(w, "d11A8", z.xd11A8); JwKI(w, "d11AC", z.xd11AC); JwKI(w, "d11D0", z.xd11D0); JwKI(w, "d11D4", z.xd11D4);
    JwKF(w, "f1100", z.xd1100); JwKF(w, "f1104", z.xd1104); JwKI(w, "b90", z.xd90);
    JwEnd(w);
    JwKI(w, "s4Windows", z.s4Windows);
    JwKey(w, "s7"); JwObj(w); JwKB(w, "on", z.s7On); JwKI(w, "blocked", z.s7Blocked);
    JwKey(w, "lastPick"); JwObj(w); JwKI(w, "w", z.s7LastW); JwKI(w, "h", z.s7LastH); JwEnd(w);
    JwEnd(w);
    JwKey(w, "mirror"); JwObj(w); JwKB(w, "applied", z.mirrorApplied);
    JwKey(w, "rect"); JwArr(w); JwInt(w, z.mirrorRect.left); JwInt(w, z.mirrorRect.top); JwInt(w, z.mirrorRect.right);
    JwInt(w, z.mirrorRect.bottom); JwEndA(w);
    JwEnd(w);
    JwEnd(w);
}
static void VrJsVaRing(JW* w, const VrVaStatus& v, DWORD now) { // newest first
    JwObj(w);
    JwKey(w, "samples");
    JwArr(w);
    const UINT n = v.n < VRVA_N ? v.n : VRVA_N;
    for (UINT i = 0; i < n; i++) VrJsVa(w, v.s[(v.n - 1 - i) % VRVA_N], now);
    JwEndA(w);
    JwEnd(w);
}
static void VrJsPass(JW* w, const VrProbePass& p, int idx) {
    JwObj(w);
    JwKI(w, "pass", idx);
    JwKS(w, "sel", VrRuntimeSelName((UINT)p.sel));
    VR_JS(w, "why", p.why);
    VR_JS(w, "manifest", p.manifest);
    VR_JS(w, "library", p.library);
    JwKB(w, "pathCut", p.pathCut);
    VR_JS(w, "manifestName", p.manifestName);
    JwKB(w, "loaded", p.module != 0);
    JwKI(w, "negotiate", p.negotiateResult);
    JwKI(w, "interfaceVersion", p.interfaceVersion);
    VrJsVer(w, "runtimeApi", p.runtimeApiVersion);
    VrJsVer(w, "instanceApi", p.instanceApiVersion);
    VR_JS(w, "runtimeName", p.runtimeName);
    VrJsVer(w, "runtimeVersion", p.runtimeVersion);
    JwKey(w, "extensions");
    JwArr(w);
    const int ne = p.nExt < 0 ? 0 : p.nExt > VRX_N ? VRX_N : p.nExt;
    for (int i = 0; i < ne; i++) { JwObj(w); VR_JS(w, "name", p.ext[i]); JwKI(w, "version", p.extVer[i]); JwEnd(w); }
    JwEndA(w);
    JwKI(w, "extensionsTotal", p.nExtTotal);
    JwKB(w, "d3d11Ext", p.hasD3D11); JwKB(w, "viewsChangeExt", p.hasViewsChange); JwKB(w, "perfCounterExt", p.hasPerfCounter);
    JwKB(w, "refreshRateExt", p.hasRefreshRate); JwKB(w, "systemOk", p.systemOk);
    JwKey(w, "system"); JwObj(w);
    VR_JS(w, "name", p.systemName); JwKH(w, "vendorId", p.vendorId);
    JwKey(w, "maxSwapchain"); JwObj(w); JwKI(w, "w", p.maxSwapW); JwKI(w, "h", p.maxSwapH); JwEnd(w);
    JwKI(w, "maxLayers", p.maxLayers); JwKB(w, "orientationTracking", p.orientTracking); JwKB(w, "positionTracking", p.posTracking);
    JwEnd(w);
    JwKey(w, "views");
    JwArr(w);
    const int nv = p.nViews < 0 ? 0 : p.nViews > VRVIEW_N ? VRVIEW_N : p.nViews;
    for (int i = 0; i < nv; i++) {
        const VrViewInfo& v = p.views[i];
        JwObj(w);
        JwKI(w, "recW", v.recW); JwKI(w, "recH", v.recH); JwKI(w, "maxW", v.maxW); JwKI(w, "maxH", v.maxH);
        JwKI(w, "recSamples", v.recSamples); JwKI(w, "maxSamples", v.maxSamples);
        JwEnd(w);
    }
    JwEndA(w);
    JwKey(w, "d3d11Req"); JwObj(w); JwKB(w, "ok", p.reqOk); VrJsLuid(w, "luid", p.reqLuid, p.reqOk);
    JwKH(w, "minFeatureLevel", p.reqMinFeatureLevel); JwEnd(w);
    JwKB(w, "luidMatch", p.luidMatch);
    JwKB(w, "faulted", p.faulted);
    JwKI(w, "result", p.lastResult);
    VR_JS(w, "error", p.error);
    JwEnd(w);
}
static const char* VrShareFmtName(DWORD f) {
    return f == 21 ? "A8R8G8B8" : f == 32 ? "A8B8G8R8" : f == 31 ? "A2B10G10R10" : f == 113 ? "A16B16G16R16F" : "?";
}
static void VrJsShare(JW* w, const VrProbeStatus& p) {
    JwObj(w);
    JwKB(w, "ran", p.shareRan);
    VR_JS(w, "why", p.shareWhy);
    JwKey(w, "formats");
    JwArr(w);
    for (int i = 0; i < VRSHF_N; i++) {
        const VrShareResult& r = p.share[i];
        char texel[32] = "";
        const UINT nb = r.pixelBytes > 8 ? 8 : r.pixelBytes;
        for (UINT b = 0; b < nb; b++) {
            const size_t at = strlen(texel);
            _snprintf_s(texel + at, sizeof(texel) - at, _TRUNCATE, "%s%02X", b ? " " : "", (unsigned)r.pixel[b]);
        }
        JwObj(w);
        JwKS(w, "d3d", VrShareFmtName(r.d3dFmt));
        JwKI(w, "d3dFmt", r.d3dFmt); JwKI(w, "dxgiFmt", r.dxgiFmt);
        JwKH(w, "check", (DWORD)r.checkHr); JwKH(w, "create", (DWORD)r.createHr); JwKH(w, "fill", (DWORD)r.fillHr);
        JwKH(w, "open", (DWORD)r.openHr); JwKH(w, "map", (DWORD)r.mapHr);
        JwKS(w, "texel", texel);
        JwKB(w, "texelOk", r.pixelOk); JwKB(w, "ran", r.ran); JwKB(w, "ok", r.ok);
        VR_JS(w, "note", r.note);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
}
static void VrJsProbe(JW* w, const VrProbeStatus& p, DWORD now) {
    static const char* const kState[] = {"idle", "running", "done", "failed"};
    JwObj(w);
    JwKS(w, "state", p.state >= VRP_IDLE && p.state <= VRP_FAILED ? kState[p.state] : "?");
    VR_JS(w, "why", p.why);
    VR_JS(w, "error", p.error); // a failure outside every pass step ("" = none); pass failures are in passes[].error
    JwKI(w, "runs", p.runs);
    const DWORD ms = p.state == VRP_RUNNING ? now - p.startTick : (p.state == VRP_DONE || p.state == VRP_FAILED) ? p.endTick - p.startTick : 0;
    JwKI(w, "ms", ms);
    JwKey(w, "passes");
    JwArr(w);
    for (int i = 0; i < 2; i++)
        if (p.pass[i].used) VrJsPass(w, p.pass[i], i);
    JwEndA(w);
    JwKey(w, "summary"); JwObj(w);
    JwKB(w, "recOk", p.recOk); JwKI(w, "recW", p.recW); JwKI(w, "recH", p.recH);
    JwKB(w, "maxSwapOk", p.maxSwapOk); JwKI(w, "maxSwapW", p.maxSwapW); JwKI(w, "maxSwapH", p.maxSwapH);
    JwEnd(w);
    JwKey(w, "d3d11"); JwObj(w);
    JwKB(w, "ok", p.d3d11Ok); JwKH(w, "featureLevel", p.d3d11Level); VR_JS(w, "adapter", p.d3d11Adapter);
    VrJsLuid(w, "luid", p.d3d11Luid, p.d3d11Luid.LowPart != 0 || p.d3d11Luid.HighPart != 0);
    VR_JS(w, "why", p.d3d11Why); JwKB(w, "faulted", p.d3d11Faulted);
    JwKey(w, "xrAdapter"); JwObj(w); JwKB(w, "differs", p.xrLuidDiffers); JwKH(w, "hr", (DWORD)p.d3d11XrHr);
    JwKH(w, "featureLevel", p.d3d11XrLevel); VR_JS(w, "adapter", p.d3d11XrAdapter); JwEnd(w);
    JwEnd(w);
    JwKey(w, "share"); VrJsShare(w, p);
    JwKey(w, "va"); JwObj(w);
    JwKey(w, "before"); VrJsVa(w, p.vaBefore, now);
    JwKey(w, "loaded"); VrJsVa(w, p.vaLoaded, now);
    JwKey(w, "after"); VrJsVa(w, p.vaAfter, now);
    JwEnd(w);
    JwKS(w, "swapchainFormats", "listed by the headset session: section xr (formats, format)");
    JwEnd(w);
}
// tick (g_vr.tick, published by gpig_vr_d3d9.cpp about once per second on the Ex device, stereo on or off)
static void VrJsTick(JW* w, const VrTickStatus& t) {
    static const char* const kPart[VRTK_N] = {"update", "render", "present", "proxyPresent", "texCreate", "texRelease",
                                              "lock", "unlock"};
    JwObj(w);
    if (!t.windows) JwKS(w, "note", "no window published yet (the Ex device publishes one per second from its first Present)");
    JwKB(w, "hooked", t.hooked); VR_JS(w, "why", t.why); JwKB(w, "releaseHooked", t.releaseHooked);
    JwKI(w, "windows", t.windows); JwKF(w, "windowS", t.windowS); JwKI(w, "ticks", t.ticks);
    JwKF(w, "tickHz", t.tickHz); JwKF(w, "tickMs", t.tickMs); JwKF(w, "otherMsPerTick", t.otherMsPerTick);
    JwKey(w, "limiter");
    if (t.rateOk) { JwObj(w); JwKI(w, "rate", t.rate); JwKI(w, "floor", t.rateFloor); JwKI(w, "ceiling", t.rateCeil); JwEnd(w); }
    else JwNull(w);
    JwKI(w, "finalReleases", t.finalReleases);
    JwKey(w, "parts"); JwObj(w);
    for (int i = 0; i < VRTK_N; i++) {
        const VrTickPart& p = t.part[i];
        JwKey(w, kPart[i]); JwObj(w);
        JwKF(w, "callsPerSec", p.callsPerSec); JwKF(w, "msPerSec", p.msPerSec); JwKF(w, "msPerCall", p.msPerCall);
        JwKF(w, "callsPerTick", p.callsPerTick); JwKF(w, "msPerTick", p.msPerTick);
        JwEnd(w);
    }
    JwEnd(w);
    JwEnd(w);
}
// xr (g_vr.xr, the headset session: gpig_vr_xr.cpp)
static void VrJsXr(JW* w, const VrXrStatus& x, DWORD now) {
    static const char* const kPhase[] = {"off", "bringup", "session", "teardown", "failed"};
    static const char* const kState[] = {"none", "idle", "ready", "synchronized", "visible", "focused", "stopping",
                                         "loss_pending", "exiting"};
    JwObj(w);
    JwKS(w, "phase", x.phase >= VRXP_OFF && x.phase <= VRXP_FAILED ? kPhase[x.phase] : "?");
    JwKS(w, "xrState", x.xrState >= 0 && x.xrState <= 8 ? kState[x.xrState] : "?");
    JwKB(w, "running", x.running); JwKB(w, "readyHeld", x.readyHeld); JwKB(w, "exitRequested", x.exitRequested);
    JwKB(w, "lost", x.lost); JwKB(w, "faulted", x.faulted);
    VR_JS(w, "stage", x.stage); VR_JS(w, "why", x.why);
    JwKI(w, "attempts", x.attempts);
    JwKI(w, "msSinceStart", x.startTick ? (long long)(DWORD)(now - x.startTick) : -1);
    JwKI(w, "msSinceHandover", x.handoverTick ? (long long)(DWORD)(now - x.handoverTick) : -1);
    JwKS(w, "sel", VrRuntimeSelName((UINT)x.sel)); VR_JS(w, "selWhy", x.selWhy);
    VR_JS(w, "manifest", x.manifest); VR_JS(w, "library", x.library); VR_JS(w, "runtimeName", x.runtimeName);
    VrJsVer(w, "runtimeVersion", x.runtimeVersion); VrJsVer(w, "apiVersion", x.apiVersion);
    JwKB(w, "extViewsChange", x.extViewsChange); JwKB(w, "extPerfCounter", x.extPerfCounter);
    VR_JS(w, "systemName", x.systemName);
    JwKI(w, "maxSwapW", x.maxSwapW); JwKI(w, "maxSwapH", x.maxSwapH); JwKI(w, "maxLayers", x.maxLayers);
    JwKB(w, "posTracking", x.posTracking); JwKB(w, "hmdWait", x.hmdWait); JwKI(w, "hmdTries", x.hmdTries);
    JwKB(w, "sizeKnown", x.sizeKnown); JwKI(w, "recW", x.recW); JwKI(w, "recH", x.recH); JwKI(w, "maxW", x.maxW);
    JwKI(w, "maxH", x.maxH); JwKI(w, "viewSerial", x.viewSerial);
    VrJsLuid(w, "luid", x.luid, x.luid.LowPart != 0 || x.luid.HighPart != 0);
    JwKI(w, "d3d11Level", x.d3d11Level); JwKI(w, "minLevel", x.minLevel); VR_JS(w, "d3d11Adapter", x.d3d11Adapter);
    JwKey(w, "formats"); JwArr(w);
    for (int i = 0; i < x.nFormats && i < VRXF_N; i++) JwInt(w, x.formats[i]);
    JwEndA(w);
    JwKI(w, "format", x.format); JwKB(w, "srgb", x.srgb); JwKI(w, "blendMode", x.blendMode);
    JwKS(w, "layout", x.layout == VRXL_SPLIT ? "split" : "single");
    JwKI(w, "swapW", x.swapW); JwKI(w, "swapH", x.swapH); JwKI(w, "swapImages", x.swapImages); JwKI(w, "swapCreates", x.swapCreates);
    // the app space (LOCAL / STAGE) and the level check of LOCAL against STAGE
    JwKS(w, "space", x.space == VRXS_STAGE ? "stage" : "local"); VR_JS(w, "spaceWhy", x.spaceWhy);
    JwKB(w, "spaceProblem", x.spaceProblem); JwKB(w, "stageListed", x.stageListed); JwKB(w, "stageOk", x.stageOk);
    JwKF(w, "localTiltDeg", x.localTiltDeg); JwKI(w, "levelChecks", x.levelChecks); JwKI(w, "spaceSwitches", x.spaceSwitches);
    JwKI(w, "spaceSerial", x.spaceSerial); JwKI(w, "spaceChangeTime", x.spaceChangeTime);
    JwKey(w, "frames"); JwObj(w);
    JwKI(w, "waits", x.waits); JwKI(w, "begins", x.begins); JwKI(w, "discarded", x.discarded); JwKI(w, "ends", x.ends);
    JwKI(w, "layersNew", x.layersNew); JwKI(w, "layersHeld", x.layersHeld); JwKI(w, "layersNone", x.layersNone);
    JwKI(w, "copyFails", x.copyFails); JwKI(w, "openFails", x.openFails); JwKI(w, "imageTimeouts", x.imageTimeouts);
    JwKI(w, "frameErrors", x.frameErrors); JwKI(w, "eventsLost", x.eventsLost);
    JwEnd(w);
    JwKF(w, "hmdHz", x.hmdHz); JwKF(w, "waitMs", x.waitMs); JwKF(w, "copyFenceMs", x.copyFenceMs); JwKF(w, "submitMs", x.submitMs);
    JwKF(w, "predictMs", x.predictMs); JwKI(w, "lastDisplayTime", x.lastDisplayTime);
    JwEnd(w);
}
// mode (g_vr.mode, the VR mode controller: gpig_vr_core.cpp)
static void VrJsModeSt(JW* w, const VrModeStatus& m, DWORD now) {
    JwObj(w);
    JwKS(w, "state", VrModeStateName(m.state)); VR_JS(w, "why", m.why);
    JwKI(w, "msInState", m.stateTick ? (long long)(DWORD)(now - m.stateTick) : -1);
    JwKI(w, "enters", m.enters); JwKI(w, "exits", m.exits); JwKI(w, "fails", m.fails); JwKI(w, "retries", m.retries);
    JwKB(w, "lockedByVr", m.lockedByVr); JwKI(w, "targetW", m.targetW); JwKI(w, "targetH", m.targetH);
    JwKI(w, "viewSerial", m.viewSerial);
    JwKey(w, "rateTarget"); JwObj(w); // [0x90C290]
    JwKB(w, "set", m.rateSet); JwKI(w, "saved", m.rateSaved); JwKI(w, "ours", m.rateOurs);
    JwKB(w, "restorePending", m.rateRestorePending);
    JwEnd(w);
    JwKB(w, "autoDone", m.autoDone); VR_JS(w, "autoWhy", m.autoWhy);
    JwEnd(w);
}
// loop (g_vr.loop, the VR limiter F1: gpig_vr_loop.cpp)
static void VrJsLoop(JW* w, const VrLoopStatus& l) {
    JwObj(w);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", l.gateDone); JwKB(w, "ok", l.gate.ok); VR_JS(w, "why", l.gate.why);
    JwEnd(w);
    JwKB(w, "armed", l.armed);
    JwKI(w, "vrFrames", l.vrFrames); JwKI(w, "stockFrames", l.stockFrames);
    JwKI(w, "rate", l.rate); JwKF(w, "hmdHz", l.hmdHz); JwKF(w, "deltaMinMs", l.deltaMinMs); JwKF(w, "deltaMaxMs", l.deltaMaxMs);
    JwKI(w, "halfRate", l.halfRate); JwKI(w, "rateClamped", l.rateClamped);
    JwKey(w, "msPerFrame"); JwObj(w);
    JwKF(w, "wait", l.waitMs); JwKF(w, "update", l.updateMs); JwKF(w, "present", l.presentMs); JwKF(w, "render", l.renderMs);
    JwKF(w, "eyeWait", l.eyeWaitMs); JwKF(w, "submit", l.submitMs); JwKF(w, "frame", l.frameMs);
    JwEnd(w);
    JwKI(w, "eyeTimeouts", l.eyeTimeouts); JwKI(w, "eyesMissing", l.eyesMissing); JwKI(w, "mirrorBusy", l.mirrorBusy);
    JwKI(w, "focusSwallowed", l.focusSwallowed);
    JwKB(w, "faulted", l.faulted); VR_JS(w, "faultWhere", l.faultWhere);
    JwEnd(w);
}
// views (g_vr.view, the head pose H1 and the headset projections: gpig_vr_render.cpp)
static void VrJsViews(JW* w, const VrViewStatus& v) {
    JwObj(w);
    JwKB(w, "active", v.active);
    JwKI(w, "latches", v.latches); JwKI(w, "latchFails", v.latchFails); JwKI(w, "poseWrites", v.poseWrites);
    JwKI(w, "poseChanged", v.poseChanged);
    JwKV3(w, "rawP", v.rawP);
    JwKey(w, "rawQ"); JwArr(w); for (int i = 0; i < 4; i++) JwF(w, v.rawQ[i]); JwEndA(w);
    JwKV3(w, "headPos", v.headPos); JwKV3(w, "headFwd", v.headFwd);
    JwKF(w, "boomYawDeg", v.boomYawDeg); JwKF(w, "worldScale", v.worldScale); JwKF(w, "ipdMm", v.ipdMm); JwKF(w, "sep", v.sep);
    static const char* const kEye[2] = {"left", "right"};
    JwKey(w, "fovDeg"); JwObj(w);
    for (int e = 0; e < 2; e++) {
        JwKey(w, kEye[e]); JwObj(w);
        JwKF(w, "l", v.fovDeg[e][0]); JwKF(w, "r", v.fovDeg[e][1]); JwKF(w, "u", v.fovDeg[e][2]); JwKF(w, "d", v.fovDeg[e][3]);
        JwEnd(w);
    }
    JwEnd(w);
    JwKF(w, "cantDeg", v.cantDeg);
    JwKI(w, "recentres", v.recentres); JwKB(w, "recentrePending", v.recentrePending); JwKF(w, "yaw0Deg", v.yaw0Deg);
    JwKV3(w, "p0", v.p0);
    JwKS(w, "boomSource", v.boomMooch ? "mooch" : v.boomFpKind != VRFV_NONE ? "fp" : "game");
    JwKS(w, "fpKind", VrFpViewKindName(v.boomFpKind));
    JwEnd(w);
}
// fp (g_vr.fp, first-person Darwin: gpig_vr_fp.cpp); angles in degrees, lengths in world units
static void VrJsFp(JW* w, const VrFpStatus& f) {
    JwObj(w);
    JwKS(w, "state", VrFpStateName(f.state)); VR_JS(w, "why", f.why);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", f.gateDone); JwKB(w, "ok", f.gateOk); VR_JS(w, "why", f.gateWhy); JwKI(w, "sigs", f.sigs);
    JwKey(w, "stop"); JwObj(w);
    JwKB(w, "ok", f.stopGateOk); VR_JS(w, "why", f.stopGateWhy); JwKI(w, "sigs", f.stopSigs);
    JwEnd(w);
    JwEnd(w);
    JwKey(w, "owner"); JwObj(w);
    JwKH(w, "darwin", f.darwin); JwKH(w, "h", f.h); JwKH(w, "camModeId", f.camModeId); JwKH(w, "ctlModeId", f.ctlModeId);
    JwKey(w, "fns"); JwArr(w);
    for (int k = 0; k < VRFN_COUNT; k++) {
        JwObj(w);
        JwKS(w, "name", VrFpFnName(k)); JwKH(w, "fn", f.fn[k]); JwKH(w, "mode", f.fnMode[k]);
        JwKB(w, "active", ((f.activeMask >> k) & 1u) != 0);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    JwKey(w, "stance"); JwObj(w);
    JwKB(w, "ok", f.stanceOk); VR_JS(w, "why", f.stanceWhy);
    JwKS(w, "want", f.wantFours ? "fours" : "upright"); JwKS(w, "method", VrFpMethodName(f.method));
    JwKS(w, "foursMode", VrFpFoursModeName(f.foursMode));
    JwKH(w, "moveMode", f.moveModeId); JwKH(w, "dashMode", f.dashModeId);
    JwKB(w, "blocked", f.blocked); JwKB(w, "boost", f.boost); JwKB(w, "postBoost", f.postBoost);
    JwKF(w, "stick", f.stick); JwKF(w, "throttle", f.throttle); JwKF(w, "timer", f.timer);
    JwKI(w, "timerClamps", f.timerClamps); JwKI(w, "standUps", f.standUps); JwKI(w, "standRefused", f.standRefused);
    JwKI(w, "foursWrites", f.foursWrites); JwKI(w, "sprintHolds", f.sprintHolds); JwKI(w, "presses", f.presses);
    JwKI(w, "postBoosts", f.postBoosts); JwKI(w, "tunableWrites", f.tunableWrites); JwKB(w, "tunablesHeld", f.tunablesHeld);
    JwKS(w, "stayStopped", VrFpStayStoppedName(f.stayStopped)); JwKB(w, "stopHeld", f.stopHeld);
    VR_JS(w, "stopWhy", f.stopWhy); JwKI(w, "stopHolds", f.stopHolds); JwKI(w, "stopClears", f.stopClears);
    JwKI(w, "stopRestores", f.stopRestores); JwKI(w, "stillHolds", f.stillHolds); JwKI(w, "boostClears", f.boostClears);
    JwEnd(w);
    JwKey(w, "eye"); JwObj(w);
    JwKS(w, "source", VrFpEyeSourceName(f.eyeSource)); JwKB(w, "low", f.eyeLow);
    JwKF(w, "targetHeight", f.targetH); JwKF(w, "targetForward", f.targetF);
    JwKF(w, "height", f.height); JwKF(w, "forward", f.forward); JwKF(w, "rootY", f.rootY); JwKF(w, "filteredY", f.filtY);
    JwKV3(w, "anchor", f.anchor); JwKI(w, "anchorJumps", f.anchorJumps); JwKV3(w, "eye", f.eye);
    JwKS(w, "viewKind", VrFpViewKindName(f.viewKind)); JwKI(w, "views", f.views);
    JwKB(w, "castsOk", f.castsOk); VR_JS(w, "castWhy", f.castWhy); JwKI(w, "castRuns", f.castRuns);
    JwKey(w, "castHits"); JwArr(w); for (int i = 0; i < 3; i++) JwU(w, f.castHits[i]); JwEndA(w);
    JwKI(w, "castFaults", f.castFaults);
    JwKV3(w, "free", f.free);
    JwEnd(w);
    JwKey(w, "yaw"); JwObj(w);
    JwKB(w, "headOk", f.headOk); JwKF(w, "B", f.bodyYawDeg); JwKF(w, "headYaw", f.headYawDeg);
    JwKF(w, "headPitch", f.headPitchDeg); JwKS(w, "moveDir", VrFpMoveDirName(f.moveDir));
    JwKI(w, "adopts", f.adopts); JwKI(w, "mouseTicks", f.mouseTicks);
    JwEnd(w);
    JwKey(w, "rig"); JwObj(w);
    JwKI(w, "writes", f.rigWrites); JwKI(w, "highlightSkips", f.highlightSkips); JwKB(w, "shrinkOn", f.shrinkOn);
    JwKF(w, "m", f.shrinkM); VR_JS(w, "shrinkWhy", f.shrinkWhy);
    JwEnd(w);
    JwKey(w, "hide"); JwObj(w);
    JwKS(w, "mode", VrFpHideName(f.hide)); JwKI(w, "n", f.hideN); JwKB(w, "darwin", f.hideDarwin);
    JwKI(w, "gadgets", f.hideGadgets); JwKB(w, "mooch", f.hideMooch);
    JwKey(w, "vtables"); JwArr(w); for (UINT i = 0; i < f.hideVtN && i < 8; i++) JwHex(w, f.hideVt[i]); JwEndA(w);
    JwKB(w, "darwinCond", f.hideCond);
    JwKey(w, "items"); JwArr(w);
    for (UINT i = 0; i < f.hideItemN && i < 8; i++) {
        JwObj(w); JwKH(w, "item", f.hideItem[i]); JwKH(w, "joint", f.hideJoint[i]); JwEnd(w);
    }
    JwEndA(w);
    JwKI(w, "passes", f.hideApplied); JwKI(w, "changedOnRestore", f.hideChanged);
    JwEnd(w);
    JwKey(w, "blink"); JwObj(w);
    JwKB(w, "on", f.blinkOn); JwKI(w, "count", f.blinks); VR_JS(w, "lastWhy", f.blinkWhy);
    JwEnd(w);
    JwKB(w, "faulted", f.faulted); VR_JS(w, "faultWhere", f.faultWhere); JwKI(w, "faults", f.faults);
    JwEnd(w);
}
// body (g_vr.body, Darwin's visible body: gpig_vr_body.cpp)
// HUD panel: gpig_vr_hud.cpp (sites, target, fade / filter) + the XR quad fields of g_vr.xr
static void VrJsHud(JW* w, const GPVrState& s) {
    static const char* const kSite[VRPS_FOREIGN + 1] = {"stock", "ours", "foreign"};
    static const char* const kSiteId[VRHU_N] = {"U1", "U2", "U3", "U4", "U5", "U6"};
    const VrHudStatus& h = s.hud;
    const VrXrStatus& x = s.xr;
    JwObj(w);
    JwKS(w, "state", VrHudStateName(h.state)); VR_JS(w, "why", h.why); JwKB(w, "latched", h.latched); JwKB(w, "flat", h.flat);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", h.gateDone); JwKB(w, "ok", h.gateOk); JwKB(w, "fade", h.fadeOk); JwKB(w, "filter", h.filterOk);
    VR_JS(w, "why", h.gateWhy); JwKI(w, "sigs", h.sigs);
    JwEnd(w);
    JwKey(w, "sites"); JwObj(w);
    for (int k = 0; k < VRHU_N; k++) JwKS(w, kSiteId[k], h.site[k] >= 0 && h.site[k] <= VRPS_FOREIGN ? kSite[h.site[k]] : "?");
    JwEnd(w);
    JwKey(w, "rt"); JwObj(w);
    JwKI(w, "w", h.rtW); JwKI(w, "h", h.rtH); JwKI(w, "gen", h.rtGen); JwKH(w, "handle", h.rtHandle); JwKH(w, "hr", (DWORD)h.rtHr);
    JwEnd(w);
    JwKI(w, "binds", h.binds); JwKI(w, "frames", h.frames); JwKI(w, "backAfter2d", h.backAfter2d); JwKI(w, "rtNotBb", h.rtNotBb);
    JwKI(w, "orphanBinds", h.orphanBinds); JwKI(w, "writeClosed", h.writeClosed); JwKI(w, "alphaForced", h.alphaForced);
    JwKI(w, "unclassified", h.unclassified); JwKH(w, "lastUnclassifiedVt", h.lastUnclassifiedVt);
    JwKey(w, "fade"); JwObj(w);
    JwKF(w, "a", h.fadeA);
    JwKey(w, "rgb"); JwArr(w); for (int k = 0; k < 3; k++) JwF(w, h.fadeRgb[k]); JwEndA(w);
    JwKI(w, "rtApplied", h.fadeRtApplied); JwKI(w, "eyesApplied", h.fadeEyesApplied);
    JwEnd(w);
    JwKey(w, "filter"); JwObj(w);
    JwKB(w, "on", h.filterOn);
    JwKey(w, "f"); JwArr(w); for (int k = 0; k < 3; k++) JwF(w, h.filter[k]); JwEndA(w);
    JwKI(w, "rtApplied", h.filterRtApplied); JwKI(w, "eyesApplied", h.filterEyesApplied);
    JwEnd(w);
    JwKey(w, "query"); JwObj(w); JwKI(w, "timeouts", h.queryTimeouts); JwKF(w, "waitMsMax", h.queryWaitMsMax); JwEnd(w);
    JwKB(w, "shown", h.shown);
    JwKey(w, "markers"); JwObj(w);
    JwKB(w, "on", s.cfg.hudMarkersInEyes != 0); JwKB(w, "gateOk", h.mkGateOk); VR_JS(w, "gateWhy", h.mkGateWhy);
    VR_JS(w, "why", h.mkWhy); JwKI(w, "lastN", h.mkLastN);
    JwKI(w, "records", h.mkRecords); JwKI(w, "infRecords", h.mkInfRecords); JwKI(w, "overflow", h.mkOverflow);
    JwKI(w, "deferred", h.mkDeferred); JwKI(w, "drawn", h.mkDrawn); JwKI(w, "noGeom", h.mkNoGeom);
    JwKI(w, "composites", h.mkComposites); JwKI(w, "eyeLost", h.mkEyeLost);
    JwKey(w, "rectPpt"); JwArr(w); JwF(w, h.mkRectPpt[0]); JwF(w, h.mkRectPpt[1]); JwEndA(w);
    JwKey(w, "diag"); JwArr(w);
    for (int i = 0; i < VR_MKDIAG_N; i++) {
        const VrHudMkDiag& d = h.mkDiag[i];
        if (!d.w) continue;
        JwObj(w);
        JwKH(w, "w", d.w); JwKH(w, "vt", d.vt); JwKH(w, "fn", d.fn);
        JwKS(w, "kind", d.kind == 1 ? "note" : "disp"); JwKI(w, "why", d.why);
        JwKI(w, "n", d.n); JwKI(w, "stamp", d.stamp);
        JwKey(w, "out"); JwArr(w); JwF(w, d.out[0]); JwF(w, d.out[1]); JwEndA(w);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    JwKey(w, "xr"); JwObj(w);
    JwKB(w, "viewSpace", x.viewOk); VR_JS(w, "viewWhy", x.viewWhy);
    JwKS(w, "lock", x.hudLockNow == VRPL_HEAD ? "head" : x.hudLockNow == VRPL_WORLD ? "world" : "none");
    JwKF(w, "yawDeg", x.hudYawDeg);
    JwKey(w, "swap"); JwObj(w);
    JwKI(w, "w", x.hudSwapW); JwKI(w, "h", x.hudSwapH); JwKI(w, "images", x.hudSwapImages); JwKI(w, "creates", x.hudSwapCreates);
    JwEnd(w);
    JwKB(w, "failed", x.hudFailed); VR_JS(w, "failWhy", x.hudWhy);
    JwKB(w, "panelsLatched", x.panelsLatched); VR_JS(w, "panelsWhy", x.panelsWhy);
    JwKI(w, "copies", x.hudCopies); JwKI(w, "openFails", x.hudOpenFails); JwKI(w, "layers", x.hudLayers);
    JwKI(w, "heldLayers", x.hudHeldLayers); JwKI(w, "placements", x.hudPlacements); JwKI(w, "projOmitted", x.projOmitted);
    JwKI(w, "endFailsWithPanels", x.endFailsWithPanels);
    JwEnd(w);
    JwKB(w, "faulted", h.faulted); VR_JS(w, "faultWhere", h.faultWhere);
    JwEnd(w);
}

static void VrJsBody(JW* w, const VrBodyStatus& b) {
    static const char* const kSite[VRPS_FOREIGN + 1] = {"stock", "ours", "foreign"};
    static const char* const kPart[VRBP_N] = {"mask", "edit", "shadow", "flat"};
    static const char* const kSiteId[VRBSITE_N] = {"O1", "SH", "W2"};
    static const char* const kJoint[6] = {"joint7C", "joint09", "joint2F", "joint7B", "joint2E", "joint2A"};
    JwObj(w);
    JwKS(w, "state", VrBodyStateName(b.state)); VR_JS(w, "why", b.why);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", b.gateDone); JwKB(w, "ok", b.gateOk); VR_JS(w, "why", b.gateWhy); JwKI(w, "sigs", b.sigs);
    JwEnd(w);
    JwKey(w, "parts"); JwObj(w);
    for (int p = 0; p < VRBP_N; p++) {
        JwKey(w, kPart[p]); JwObj(w); JwKB(w, "ok", b.part[p].ok); VR_JS(w, "why", b.part[p].why); JwEnd(w);
    }
    JwEnd(w);
    JwKey(w, "sites"); JwObj(w);
    for (int k = 0; k < VRBSITE_N; k++) JwKS(w, kSiteId[k], b.site[k] <= VRPS_FOREIGN ? kSite[b.site[k]] : "?");
    JwEnd(w);
    JwKS(w, "mode", VrBodyModeName(b.mode)); JwKS(w, "wanted", VrBodyModeName(b.wanted));
    JwKS(w, "shadow", VrBodyShadowName(b.shadow)); JwKS(w, "darwinEntry", VrBodyEntryName(b.entry));
    JwKH(w, "darwin", b.darwin); JwKH(w, "renderer", b.renderer); JwKH(w, "instance", b.instance); JwKH(w, "geo", b.geo);
    JwKey(w, "model"); JwObj(w);
    JwKB(w, "ok", b.modelOk); VR_JS(w, "why", b.modelWhy);
    JwKey(w, "segHash"); JwArr(w); for (int k = 0; k < 6; k++) JwHex(w, b.segHash[k]); JwEndA(w);
    JwKH(w, "head", b.subHead); JwKI(w, "neck", b.neck); JwKB(w, "headOk", b.headOk);
    JwKH(w, "armR", b.subArmR); JwKH(w, "armL", b.subArmL); JwKB(w, "skinDraw", b.skinDraw);
    JwEnd(w);
    JwKey(w, "bones"); JwObj(w);
    JwKI(w, "count", b.bones); JwKB(w, "ok", b.modelOk);
    for (int j = 0; j < 6; j++) JwKI(w, kJoint[j], b.jointBone[j] == 0xFF ? -1 : (long long)b.jointBone[j]);
    JwEnd(w);
    JwKH(w, "passEnable", b.passEnable); JwKI(w, "buildPass", b.buildPass); JwKH(w, "cpuSegs", b.cpuSegs);
    JwKey(w, "mask"); JwObj(w);
    JwKH(w, "bits", b.maskBits); JwKI(w, "passes", b.maskPasses); JwKI(w, "wipes", b.maskWipes);
    JwKI(w, "fallbacks", b.maskFallbacks); JwKI(w, "skips", b.maskSkips);
    JwEnd(w);
    JwKey(w, "edits"); JwObj(w);
    JwKey(w, "set"); JwArr(w); JwHex(w, b.editSet[0]); JwHex(w, b.editSet[1]); JwEndA(w);
    JwKI(w, "writes", b.editWrites); JwKI(w, "restores", b.editRestores); JwKI(w, "o1Wraps", b.o1Wraps);
    JwKI(w, "changedOnRestore", b.changedOnRestore); JwKI(w, "skips", b.editSkips); VR_JS(w, "skipWhy", b.editSkipWhy);
    JwKI(w, "backstops", b.backstopRestores);
    JwEnd(w);
    JwKey(w, "shadowWrap"); JwObj(w);
    JwKB(w, "want", b.shadowWant); JwKI(w, "passes", b.shadowPasses); JwKI(w, "masked", b.shadowMasked);
    JwKI(w, "gadgets", b.shadowGadgets); JwKI(w, "wipes", b.shadowWipes);
    JwEnd(w);
    JwKI(w, "gadgetsShown", b.gadgetsShown);
    JwKey(w, "eye"); JwObj(w); JwKF(w, "forward", b.eyeForward); JwKB(w, "fours", b.fours); JwEnd(w);
    JwKey(w, "flat"); JwObj(w);
    JwKB(w, "on", b.flatOn); JwKI(w, "maskWrites", b.flatMaskWrites); JwKI(w, "editWrites", b.flatEditWrites);
    VR_JS(w, "why", b.flatWhy);
    JwEnd(w);
    JwKey(w, "debug"); JwObj(w);
    JwKH(w, "mask", b.dbgMask); JwKI(w, "bone", b.dbgBone == 0xFF ? -1 : (long long)b.dbgBone);
    JwEnd(w);
    JwKB(w, "faulted", b.faulted); VR_JS(w, "faultWhere", b.faultWhere); JwKI(w, "faults", b.faults);
    JwEnd(w);
}
// mooch (g_vr.mooch, the Mooch steering: gpig_vr_mooch.cpp); angles in degrees, climb positive
static void VrJsMooch(JW* w, const VrMoochStatus& m) {
    JwObj(w);
    JwKS(w, "state", VrMoochStateName(m.state)); VR_JS(w, "why", m.why);
    JwKey(w, "gate"); JwObj(w);
    JwKB(w, "evaluated", m.gateDone); JwKB(w, "ok", m.gateOk); VR_JS(w, "why", m.gateWhy); JwKI(w, "sigs", m.sigs);
    JwEnd(w);
    JwKS(w, "steer", VrMoochSteerName(m.steer)); JwKS(w, "view", VrMoochViewName(m.view));
    JwKS(w, "shape", VrMoochShapeName(m.shape)); JwKS(w, "chaseYaw", VrMoochChaseYawName(m.chaseYaw));
    JwKB(w, "isMooch", m.isMooch); JwKH(w, "flyModeId", m.flyModeId); JwKH(w, "camModeId", m.camModeId);
    JwKI(w, "scheme", m.scheme);
    JwKB(w, "engaged", m.engaged); JwKB(w, "headOk", m.headOk);
    JwKF(w, "headYawDeg", m.headYawDeg); JwKF(w, "headPitchDeg", m.headPitchDeg); JwKF(w, "yawWeight", m.yawWeight);
    JwKF(w, "bodyYawDeg", m.bodyYawDeg); JwKF(w, "psiDeg", m.psiDeg); JwKF(w, "psiCDeg", m.psiCDeg);
    JwKF(w, "phiDeg", m.phiDeg); JwKF(w, "pb", m.pbDeg); JwKF(w, "lastAddedDeg", m.lastAddedDeg);
    JwKey(w, "task"); JwObj(w);
    JwKH(w, "ptr", m.task); JwKB(w, "vtOk", m.taskVtOk);
    JwKF(w, "hdgTgtDeg", m.taskHdgTgtDeg); JwKF(w, "hdgDeg", m.taskHdgDeg); JwKF(w, "pitchTgtDeg", m.taskPitchTgtDeg);
    JwKF(w, "pitchDeg", m.taskPitchDeg); JwKF(w, "speedTgt", m.taskSpeedTgt);
    JwEnd(w);
    JwKey(w, "rig"); JwObj(w);
    JwKB(w, "ok", m.rigOk); JwKF(w, "yawDeg", m.rigYawDeg); JwKF(w, "pitchDeg", m.rigPitchDeg);
    JwKF(w, "latchYawDeg", m.rigLatchYawDeg); JwKF(w, "turn91C", m.rigTurn91C); JwKF(w, "rate920", m.rigRate920);
    JwKey(w, "limDeg"); JwArr(w); JwF(w, m.rigLimDeg[0]); JwF(w, m.rigLimDeg[1]); JwEndA(w);
    JwEnd(w);
    JwKey(w, "cursor"); JwObj(w);
    JwKB(w, "ok", m.cursorOk); JwKI(w, "pinned", m.cursorPinned);
    JwKey(w, "raw"); JwArr(w); JwF(w, m.cursorRaw[0]); JwF(w, m.cursorRaw[1]); JwEndA(w);
    JwKey(w, "atLaunch"); JwArr(w); JwF(w, m.cursorAtLaunch[0]); JwF(w, m.cursorAtLaunch[1]); JwEndA(w);
    JwEnd(w);
    JwKey(w, "mouse"); JwObj(w);
    JwKI(w, "dx", m.mouseDx); JwKI(w, "dy", m.mouseDy); JwKI(w, "ticks", m.mouseTicks);
    JwEnd(w);
    JwKey(w, "chase"); JwObj(w);
    JwKF(w, "D", m.chaseD); JwKF(w, "raiseDeg", m.chaseRaiseDeg); JwKF(w, "parallaxMaxDeg", m.chaseParallaxMaxDeg);
    JwKF(w, "parallaxDeg", m.chaseParallaxDeg); JwKF(w, "leanRefY", m.chaseLeanRefY);
    JwKV3(w, "lean", m.chaseLean); JwKV3(w, "eye", m.chaseEye); JwKF(w, "depressionDeg", m.depressionDeg);
    JwEnd(w);
    JwKey(w, "release"); JwObj(w);
    JwKB(w, "pending", m.relPending); JwKI(w, "ms", m.relMs);
    JwKey(w, "xd"); JwArr(w); JwU(w, m.relXd[0]); JwU(w, m.relXd[1]); JwEndA(w);
    JwKI(w, "stablePresents", m.relStable);
    JwKey(w, "centred"); JwArr(w); JwInt(w, m.relCentred[0]); JwInt(w, m.relCentred[1]); JwEndA(w);
    JwEnd(w);
    JwKey(w, "counts"); JwObj(w);
    JwKI(w, "flights", m.flights); JwKI(w, "activeTicks", m.activeTicks); JwKI(w, "writes", m.writes);
    JwKI(w, "taskSkips", m.taskSkips); JwKI(w, "turnClamped", m.turnClamped); JwKI(w, "headLost", m.headLost);
    JwKI(w, "releases", m.releases); JwKI(w, "waits", m.waits);
    JwEnd(w);
    JwKB(w, "faulted", m.faulted); VR_JS(w, "faultWhere", m.faultWhere);
    JwEnd(w);
}
static int H_VrStatus(GPRpcCall* c) {
    const char* sec = PStr(c, "section", 16);
    if (c->err) return 0;
    // the section list: names are compared, never an index; the refusal text is built from the list
    static const char* const kSec[] = {"all", "config", "d3d9", "size", "va", "probe", "stereo", "tick", "xr", "mode", "loop",
                                       "views", "mooch", "fp", "body", "hud"};
    const int nSec = (int)(sizeof(kSec) / sizeof(kSec[0]));
    const char* want = sec ? sec : "all";
    bool known = false;
    for (int i = 0; i < nSec; i++) if (!strcmp(want, kSec[i])) known = true;
    if (!known) {
        char list[200] = "one of";
        for (int i = 0; i < nSec; i++) {
            strncat_s(list, sizeof(list), i ? ", " : " ", _TRUNCATE);
            strncat_s(list, sizeof(list), kSec[i], _TRUNCATE);
        }
        return BadParam(c, "section", list), 0;
    }
    const bool all = !strcmp(want, "all");
#define VR_SEC(name) (all || !strcmp(want, (name)))
    static GPVrState s; // the pipe thread is its only user (RT_PIPE)
    VrSnapshot(&s);
    const DWORD now = GetTickCount();
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "enabled", s.cfg.enabled != 0);
    if (VR_SEC("config")) { JwKey(w, "config"); VrJsConfig(w, s.cfg); }
    if (VR_SEC("d3d9")) { JwKey(w, "gates"); VrJsGates(w, s); JwKey(w, "d3d9"); VrJsD3d9(w, s.d3d); }
    if (VR_SEC("size")) { JwKey(w, "size"); VrJsSize(w, s.size, now); }
    if (VR_SEC("va")) { JwKey(w, "va"); VrJsVaRing(w, s.va, now); }
    if (VR_SEC("probe")) { JwKey(w, "probe"); VrJsProbe(w, s.probe, now); }
    if (VR_SEC("stereo")) { JwKey(w, "stereo"); VrJsStereo(w, s); }
    if (VR_SEC("tick")) { JwKey(w, "tick"); VrJsTick(w, s.tick); }
    if (VR_SEC("xr")) { JwKey(w, "xr"); VrJsXr(w, s.xr, now); }
    if (VR_SEC("mode")) { JwKey(w, "mode"); VrJsModeSt(w, s.mode, now); }
    if (VR_SEC("loop")) { JwKey(w, "loop"); VrJsLoop(w, s.loop); }
    if (VR_SEC("views")) { JwKey(w, "views"); VrJsViews(w, s.view); }
    if (VR_SEC("mooch")) { JwKey(w, "mooch"); VrJsMooch(w, s.mooch); }
    if (VR_SEC("fp")) { JwKey(w, "fp"); VrJsFp(w, s.fp); }
    if (VR_SEC("body")) { JwKey(w, "body"); VrJsBody(w, s.body); }
    if (VR_SEC("hud")) { JwKey(w, "hud"); VrJsHud(w, s); }
#undef VR_SEC
    JwEnd(w);
    return 0;
}
#undef VR_JS

static void LockJson(JW* w, const GPLock* lk) {
    JwKH(w, "t", lk->t);
    JwKey(w, "fp"); JwObj(w); JwKH(w, "vt", lk->tVt); JwKH(w, "sub", lk->sub); JwKI(w, "idx", lk->idx); JwKH(w, "map", lk->map); JwEnd(w);
    JwKI(w, "type", lk->type);
    JwKS(w, "typeName", GPTrigTypeName(lk->type));
    JwKB(w, "mo", lk->mo);
    JwKS(w, "name", lk->name);
    JwKI(w, "serial", lk->serial);
}
static int H_LockGet(GPRpcCall* c) {
    JW* w = &c->res;
    GPLock lk;
    const bool have = GPLockGet(&lk);
    JwObj(w);
    JwKB(w, "focused", have);
    if (have) LockJson(w, &lk);
    JwEnd(w);
    return 0;
}

static int H_LogTail(GPRpcCall* c) {
    long long since = 0, max = 50;
    if (!PInt(c, "since", 0, 0xFFFFFFFFll, 0, &since) || !PInt(c, "max", 1, 200, 50, &max)) return 0;
    const char* grep = PStr(c, "grep", 64);
    if (c->err) return 0;
    if (!LogRingReady()) { CallError(c, E_STATE, "log ring not ready"); return 0; }
    JW* w = &c->res;
    JwObj(w);
    EnterCriticalSection(&g_logCs2);
    const DWORD head = g_logHead2 - 1;
    const DWORD oldest = g_logHead2 > kLogN ? g_logHead2 - kLogN : 1;
    DWORD from = since ? (DWORD)since + 1 : (head >= (DWORD)max ? head - (DWORD)max + 1 : 1);
    JwKI(w, "head", head);
    JwKI(w, "dropped", since && (DWORD)since + 1 < oldest ? oldest - (DWORD)since - 1 : 0);
    if (from < oldest) from = oldest;
    JwKey(w, "lines");
    JwArr(w);
    int n = 0;
    for (DWORD s = from; s <= head && n < max; s++) {
        const char* line = g_logR[s % kLogN];
        if (grep && grep[0] && !strstr(line, grep)) continue;
        JwObj(w); JwKI(w, "seq", s); JwKS(w, "text", line); JwEnd(w);
        n++;
    }
    JwEndA(w);
    LeaveCriticalSection(&g_logCs2);
    JwEnd(w);
    return 0;
}

// ---- v9.5 misc begin ---- one event record vs the `kinds` filter of events.poll (the json starts with "kind":"<k>")
static bool EvKindHit(const EvRec& r, const char (*kinds)[16], int nk) {
    for (int k = 0; k < nk; k++) {
        char pre[32];
        _snprintf_s(pre, sizeof(pre), _TRUNCATE, "\"kind\":\"%s\"", kinds[k]);
        if (strncmp(r.json, pre, strlen(pre)) == 0) return true;
    }
    return false;
}
// ---- v9.5 misc end ----
static volatile LONG g_watchUntil = 0; // mode/death/spawn watcher runs while a client polled those kinds recently
static int H_EventsPoll(GPRpcCall* c) {
    long long since = 0, max = 100;
    if (!PInt(c, "since", 0, 0xFFFFFFFFll, 0, &since) || !PInt(c, "max", 1, 500, 100, &max)) return 0;
    const int kn = PNode(c, "kinds");
    const JNode* kl = JN(&c->doc, kn);
    char kinds[16][16];
    int nk = 0;
    bool watch = !kl;
    if (kl) {
        if (kl->type != JT_ARR) return BadParam(c, "kinds", "array of strings"), 0;
        for (int q = kl->first; q >= 0 && nk < 16; q = c->doc.n[q].next) {
            if (c->doc.n[q].type != JT_STR || c->doc.n[q].sLen > 14) return BadParam(c, "kinds", "array of short strings"), 0;
            SCpy(kinds[nk], 16, c->doc.sb + c->doc.n[q].s);
            if (!strcmp(kinds[nk], "mode") || !strcmp(kinds[nk], "death") || !strcmp(kinds[nk], "spawn")) watch = true;
            nk++;
        }
    }
    if (watch) InterlockedExchange(&g_watchUntil, (LONG)(GetTickCount() + 30000));
    JW* w = &c->res;
    JwObj(w);
    EnterCriticalSection(&g_evCs);
    const DWORD head = g_evHead - 1;
    const DWORD oldest = g_evHead > kEvN ? g_evHead - kEvN : 1;
    DWORD from = (DWORD)since + 1;
    JwKI(w, "head", head);
    JwKI(w, "dropped", from < oldest ? oldest - from : 0);
    if (from < oldest) from = oldest;
    // since = 0: the newest `max` events (first look; with kinds: the newest `max` events of those kinds, v9.5 misc); since > 0:
    // the oldest `max` after it (page forward with the last seq)
    DWORD start = from;
    if (!since && head >= from) {
        if (!nk) { if (head - from + 1 > (DWORD)max) start = head - (DWORD)max + 1; }
        else {
            int found = 0;
            for (DWORD s = head; s >= from && found < max; s--) {
                const EvRec& r = g_ev[s % kEvN];
                if (r.seq == s && EvKindHit(r, kinds, nk)) { found++; start = s; }
            }
        }
    }
    JwKey(w, "events");
    JwArr(w);
    int n = 0;
    for (DWORD s = start; s <= head && n < max; s++) {
        const EvRec& r = g_ev[s % kEvN];
        if (r.seq != s) continue;
        if (nk && !EvKindHit(r, kinds, nk)) continue;
        char hdr[64];
        _snprintf_s(hdr, sizeof(hdr), _TRUNCATE, "{\"seq\":%u,\"ms\":%u,\"frame\":%u,", r.seq, r.ms, r.frame);
        JwSep(w);
        JwRawS(w, hdr);
        JwRawS(w, r.json);
        JwRaw(w, "}", 1);
        n++;
    }
    JwEndA(w);
    LeaveCriticalSection(&g_evCs);
    JwEnd(w);
    return 0;
}

static int H_LevelMaps(GPRpcCall* c) {
    JW* w = &c->res;
    JwObj(w);
    JwKey(w, "maps");
    JwArr(w);
    const int n = ProxyMapCount();
    for (int i = 0; i < n; i++) { JwObj(w); JwKH(w, "hash", ProxyMapHash(i)); JwKS(w, "label", ProxyMapLabel(i)); JwEnd(w); }
    // ---- v9.5 misc begin ---- the dev maps: msc_leveld rows the campaign table does not know, from the main-thread name
    // cache (proxy_mapnames.cpp, immutable snapshot). Rows whose map file is not mounted are not listed (the Level Select
    // hides them; loading one is a DebugBreak): they are only counted.
    const ProxyMapSnap* sn = ProxyMapSnapGet();
    int devListed = 0;
    for (int i = 0; sn && i < sn->n; i++) {
        const ProxyMapRow& r = sn->rows[i];
        if (r.file == 0) continue;
        JwObj(w);
        JwKH(w, "hash", r.hash);
        JwKS(w, "label", r.label);
        JwKB(w, "dev", true);
        JwKI(w, "entrance", r.entrance);
        JwKI(w, "level", r.level);
        JwEnd(w);
        devListed++;
    }
    JwEndA(w);
    JwKB(w, "devTable", sn != NULL);
    JwKI(w, "devListed", devListed);
    JwKI(w, "devNoFile", sn ? sn->devNoFile : 0);
    // ---- v9.5 misc end ----
    JwEnd(w);
    return 0;
}

static int H_SigCheck(GPRpcCall* c) {
    JW* w = &c->res;
    const JNode* names = JN(&c->doc, PNode(c, "names"));
    const char* feat = PStr(c, "feature", 40);
    if (c->err) return 0;
    if (names && names->type != JT_ARR) return BadParam(c, "names", "array of signature names"), 0;
    JwObj(w);
    JwKI(w, "matched", GPSigsMatched());
    JwKI(w, "total", GPSigsTotal());
    if (feat) {
        int f = -1;
        for (int k = 0; k < GF_COUNT; k++) if (!_stricmp(GPFeatureName(k), feat)) f = k;
        if (f < 0) return BadParam(c, "feature", "a feature name from rpc.describe enums.featureNames"), 0;
        char why[128];
        const bool now = GPig_FeatSigsNow(f, why, sizeof(why));
        JwKey(w, "feature"); JwObj(w); JwKS(w, "name", GPFeatureName(f)); JwKB(w, "ok", GPFeatureOk(f));
        JwKS(w, "why", GPFeatureOk(f) ? "" : GPFeatureWhy(f)); JwKB(w, "sigsNow", now); JwKS(w, "sigsNowWhy", now ? "" : why); JwEnd(w);
    }
    JwKey(w, "sigs");
    JwArr(w);
    int listed = 0;
    for (int i = 0; i < kGPigSigCount && listed < 400; i++) {
        bool want = false;
        if (names) {
            for (int q = names->first; q >= 0; q = c->doc.n[q].next)
                if (c->doc.n[q].type == JT_STR && !strcmp(c->doc.sb + c->doc.n[q].s, kGPigSigs[i].name)) want = true;
        } else {
            want = !GPSigOk(kGPigSigs[i].name); // default: the mismatches only
        }
        if (!want) continue;
        JwObj(w);
        JwKS(w, "name", kGPigSigs[i].name);
        JwKH(w, "addr", (DWORD)kGPigSigs[i].addr);
        JwKB(w, "startup", GPSigOk(kGPigSigs[i].name));
        JwKB(w, "now", GPig_SigCheckNow(kGPigSigs[i].name));
        JwEnd(w);
        listed++;
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

// ---- raw memory reads (SEH; committed pages without GUARD / NOACCESS only) ----
static bool PageReadable(DWORD prot) {
    if (prot & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    return (prot & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}
static int CopySEH(void* dst, DWORD src, DWORD n) {
    __try {
        memcpy(dst, (const void*)src, n);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static DWORD SafeRead(DWORD addr, BYTE* out, DWORD len) { // bytes read from the start
    DWORD done = 0;
    while (done < len) {
        MEMORY_BASIC_INFORMATION mi;
        const DWORD a = addr + done;
        if (a < 0x10000 || !VirtualQuery((const void*)a, &mi, sizeof(mi)) || mi.State != MEM_COMMIT || !PageReadable(mi.Protect)) break;
        DWORD avail = (DWORD)((DWORD)mi.BaseAddress + (DWORD)mi.RegionSize - a);
        DWORD n = len - done < avail ? len - done : avail;
        if (!CopySEH(out + done, a, n)) break;
        done += n;
    }
    return done;
}
static int H_MemRead(GPRpcCall* c) {
    DWORD addr = 0;
    long long len = 256;
    if (!PAddr(c, "addr", true, 0, &addr) || !PInt(c, "len", 1, 65536, 256, &len)) return 0;
    const char* as = PStr(c, "as", 8);
    if (c->err) return 0;
    if (!as) as = "hex";
    int unit = 0; // 0 hex, 1 u8, 2 u16, 4 u32, -4 i32, 5 f32, 6 ascii, 7 utf16
    if (!strcmp(as, "hex")) unit = 0; else if (!strcmp(as, "u8")) unit = 1; else if (!strcmp(as, "u16")) unit = 2;
    else if (!strcmp(as, "u32")) unit = 4; else if (!strcmp(as, "i32")) unit = -4; else if (!strcmp(as, "f32")) unit = 5;
    else if (!strcmp(as, "ascii")) unit = 6; else if (!strcmp(as, "utf16")) unit = 7;
    else return BadParam(c, "as", "hex|u8|u16|u32|i32|f32|ascii|utf16"), 0;
    DWORD retry = 0;
    if (!Take(&g_bMem, (double)len, &retry)) { CallError(c, E_BUSY, "memory read rate limit (32 MiB/s)"); JW* d = DataBegin(c); JwKI(d, "retryMs", retry); DataEnd(c); return 0; }
    BYTE* buf = (BYTE*)HAlloc((SIZE_T)len);
    if (!buf) { CallError(c, E_INTERNAL, "out of memory"); return 0; }
    const DWORD n = SafeRead(addr, buf, (DWORD)len);
    if (!n) {
        HFree(buf);
        CallError(c, E_MEMFAULT, "0x%08X is not readable", addr);
        JW* d = DataBegin(c); JwKH(d, "addr", addr); JwKI(d, "len", len); DataEnd(c);
        return 0;
    }
    JW* w = &c->res;
    JwObj(w);
    JwKH(w, "addr", addr);
    JwKI(w, "len", len);
    JwKI(w, "readable", n);
    JwKB(w, "ok", n == (DWORD)len);
    JwKS(w, "as", as);
    if (unit == 0) {
        static const char hx[] = "0123456789ABCDEF";
        char* s = (char*)HAlloc((SIZE_T)n * 2 + 1);
        if (s) {
            for (DWORD i = 0; i < n; i++) { s[2 * i] = hx[buf[i] >> 4]; s[2 * i + 1] = hx[buf[i] & 15]; }
            JwKey(w, "data");
            JwStrN(w, s, (int)(n * 2));
            HFree(s);
        }
    } else if (unit == 6) {
        JwKey(w, "data");
        JwStrN(w, (const char*)buf, (int)strnlen((const char*)buf, n));
    } else if (unit == 7) {
        char* s = (char*)HAlloc((SIZE_T)n * 2 + 8);
        if (s) {
            const int wl = (int)wcsnlen((const wchar_t*)buf, n / 2);
            const int ul = WideCharToMultiByte(CP_UTF8, 0, (const wchar_t*)buf, wl, s, (int)n * 2 + 4, NULL, NULL);
            JwKey(w, "data");
            JwStrN(w, s, ul > 0 ? ul : 0);
            HFree(s);
        }
    } else {
        const DWORD sz = unit == 1 ? 1 : unit == 2 ? 2 : 4;
        JwKey(w, "data");
        JwArr(w);
        for (DWORD i = 0; i + sz <= n; i += sz) {
            if (unit == 1) JwU(w, buf[i]);
            else if (unit == 2) JwU(w, *(const WORD*)(buf + i));
            else if (unit == 4) JwU(w, *(const DWORD*)(buf + i));
            else if (unit == -4) JwInt(w, *(const int*)(buf + i));
            else JwF(w, *(const float*)(buf + i));
        }
        JwEndA(w);
    }
    JwEnd(w);
    HFree(buf);
    return 0;
}

static bool ModuleRange(const char* name, DWORD* lo, DWORD* hi) {
    HMODULE m = NULL;
    if (!name || !_stricmp(name, "GForce.exe")) m = GetModuleHandleW(NULL);
    else if (!_stricmp(name, "d3d9.dll"))
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&g_inited, &m); // any address inside this DLL
    if (!m) return false;
    const BYTE* b = (const BYTE*)m;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    *lo = (DWORD)m;
    *hi = (DWORD)m + nt->OptionalHeader.SizeOfImage;
    return true;
}
static int H_MemFind(GPRpcCall* c) {
    const char* pat = PStr(c, "pattern", 200);
    const char* mod = PStr(c, "module", 16);
    long long align = 1, max = 64;
    DWORD lo = 0, hi = 0;
    if (c->err) return 0;
    if (!pat) return BadParam(c, "pattern", "hex bytes with ?? wildcards"), 0;
    if (!PInt(c, "align", 1, 4, 1, &align) || !PInt(c, "max", 1, 256, 64, &max)) return 0;
    if (align != 1 && align != 4) return BadParam(c, "align", "1 or 4"), 0;
    BYTE pb[64], pm[64];
    int pn = 0;
    for (const char* s = pat; *s;) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (pn >= 64) return BadParam(c, "pattern", "<= 64 bytes"), 0;
        if (s[0] == '?' ) { pb[pn] = 0; pm[pn] = 0; pn++; s += (s[1] == '?') ? 2 : 1; continue; }
        char t[3] = {s[0], s[1], 0};
        char* e = NULL;
        const unsigned long v = strtoul(t, &e, 16);
        if (!e || *e || !s[1]) return BadParam(c, "pattern", "hex bytes like \"8B 0D ?? ?? ?? ??\""), 0;
        pb[pn] = (BYTE)v; pm[pn] = 0xFF; pn++;
        s += 2;
    }
    if (!pn || !pm[0]) return BadParam(c, "pattern", "starts with a fixed byte"), 0;
    if (!ModuleRange(mod, &lo, &hi)) return BadParam(c, "module", "GForce.exe or d3d9.dll"), 0;
    if (PHas(c, "start") && !PAddr(c, "start", false, lo, &lo)) return 0;
    if (PHas(c, "end") && !PAddr(c, "end", false, hi, &hi)) return 0;
    if (hi <= lo) return BadParam(c, "end", "an address above start"), 0;
    if (hi - lo > (64u << 20)) hi = lo + (64u << 20);
    DWORD retry = 0;
    if (!Take(&g_bMem, (double)(hi - lo), &retry)) { CallError(c, E_BUSY, "memory read rate limit (32 MiB/s)"); JW* d = DataBegin(c); JwKI(d, "retryMs", retry); DataEnd(c); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKH(w, "start", lo);
    JwKH(w, "end", hi);
    JwKey(w, "hits");
    JwArr(w);
    int hits = 0;
    DWORD scanned = 0;
    BYTE* chunk = (BYTE*)HAlloc(1 << 20);
    for (DWORD a = lo; a < hi && chunk && hits < max;) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((const void*)a, &mi, sizeof(mi))) break;
        DWORD rend = (DWORD)mi.BaseAddress + (DWORD)mi.RegionSize;
        if (rend > hi) rend = hi;
        if (mi.State == MEM_COMMIT && PageReadable(mi.Protect)) {
            for (DWORD b = a; b < rend && hits < max;) {
                DWORD n = rend - b < (1u << 20) ? rend - b : (1u << 20);
                if (!CopySEH(chunk, b, n)) break;
                scanned += n;
                for (DWORD i = 0; i + (DWORD)pn <= n && hits < max; i++) {
                    if (((b + i) & (DWORD)(align - 1)) || chunk[i] != pb[0]) continue;
                    int k = 1;
                    while (k < pn && (!pm[k] || chunk[i + k] == pb[k])) k++;
                    if (k == pn) { JwHex(w, b + i); hits++; }
                }
                b += n > (DWORD)pn ? n - (DWORD)pn + 1 : n;
            }
        }
        a = rend;
    }
    HFree(chunk);
    JwEndA(w);
    JwKI(w, "scanned", scanned);
    JwKB(w, "capped", hits >= max);
    JwEnd(w);
    return 0;
}

static int H_MemRegions(GPRpcCall* c) {
    DWORD lo = 0x10000, hi = 0x7FFF0000;
    long long max = 128;
    if (!PAddr(c, "start", false, lo, &lo) || !PAddr(c, "end", false, hi, &hi) || !PInt(c, "max", 1, 512, 128, &max)) return 0;
    JW* w = &c->res;
    JwObj(w);
    JwKey(w, "regions");
    JwArr(w);
    int n = 0;
    for (DWORD a = lo; a < hi && n < max;) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((const void*)a, &mi, sizeof(mi)) || !mi.RegionSize) break;
        if (mi.State != MEM_FREE) {
            JwObj(w);
            JwKH(w, "base", (DWORD)mi.BaseAddress);
            JwKH(w, "size", (DWORD)mi.RegionSize);
            JwKS(w, "state", mi.State == MEM_COMMIT ? "commit" : "reserve");
            JwKH(w, "protect", mi.Protect);
            JwKS(w, "type", mi.Type == MEM_IMAGE ? "image" : mi.Type == MEM_MAPPED ? "mapped" : "private");
            if (mi.Type == MEM_IMAGE && mi.AllocationBase) {
                wchar_t path[MAX_PATH];
                if (GetModuleFileNameW((HMODULE)mi.AllocationBase, path, MAX_PATH)) {
                    const wchar_t* b = wcsrchr(path, L'\\');
                    char m8[MAX_PATH];
                    WideCharToMultiByte(CP_UTF8, 0, b ? b + 1 : path, -1, m8, sizeof(m8), NULL, NULL);
                    JwKS(w, "module", m8);
                }
            }
            JwEnd(w);
            n++;
        }
        const DWORD next = (DWORD)mi.BaseAddress + (DWORD)mi.RegionSize;
        if (next <= a) break;
        a = next;
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static bool SafeRd32(DWORD a, DWORD* v) { BYTE b[4]; if (SafeRead(a, b, 4) != 4) return false; memcpy(v, b, 4); return true; }
// vtable -> COL -> TypeDescriptor ".?AV<name>@@". Every read goes through SafeRead (VirtualQuery: committed, readable, not
// PAGE_GUARD; review 2026-11-10): mem.rtti passes client addresses, and touching another thread's stack guard page would
// clear the guard and crash that thread later.
static int RttiOfSEH(DWORD vt, char* out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    if (vt < 0x10000 || (vt & 3)) return 0;
    DWORD col = 0, td = 0;
    if (!SafeRd32(vt - 4, &col) || col < 0x10000) return 0;
    if (!SafeRd32(col + 0x0C, &td) || td < 0x10000) return 0;
    char nm[136];
    const DWORD got = SafeRead(td + 8, (BYTE*)nm, (DWORD)sizeof(nm) - 1);
    nm[got] = 0;
    if (got < 5 || nm[0] != '.' || nm[1] != '?' || nm[2] != 'A') return 0;
    size_t i = 0;
    const char* s = nm + 4;
    while (i + 1 < cap && s[i] && s[i] != '@' && (BYTE)s[i] >= 0x20 && (BYTE)s[i] < 0x7F) { out[i] = s[i]; i++; }
    out[i] = 0;
    return i ? 1 : 0;
}
static int H_MemRtti(GPRpcCall* c) {
    const JNode* a = JN(&c->doc, PNode(c, "addrs"));
    if (!a || a->type != JT_ARR || a->count > 64) return BadParam(c, "addrs", "array of <= 64 addresses"), 0;
    JW* w = &c->res;
    JwObj(w);
    JwKey(w, "rows");
    JwArr(w);
    for (int q = a->first; q >= 0; q = c->doc.n[q].next) {
        DWORD addr = 0;
        if (!JAddr(&c->doc, q, &addr)) continue;
        char nm[96];
        JwObj(w);
        JwKH(w, "addr", addr);
        if (RttiOfSEH(addr, nm, sizeof(nm))) { JwKB(w, "isVtable", true); JwKS(w, "class", nm); }
        else {
            BYTE vb[4];
            const DWORD vt = SafeRead(addr, vb, 4) == 4 ? *(const DWORD*)vb : 0;
            JwKB(w, "isVtable", false);
            if (vt) JwKH(w, "vt", vt);
            JwKS(w, "class", vt && RttiOfSEH(vt, nm, sizeof(nm)) ? nm : "");
        }
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static int H_MsgsPoll(GPRpcCall* c); // tap section

// ============================================================================================
// Main thread: finishing calls, claim / done glue for the core executor
// ============================================================================================
static void PushDone(GPRpcCall* c) {
    EnterCriticalSection(&g_qCs);
    if (g_doneEn < (int)(sizeof(g_doneE) / sizeof(g_doneE[0]))) { g_doneE[g_doneEn].c = c; g_doneE[g_doneEn].serial = c->serial; g_doneEn++; }
    LeaveCriticalSection(&g_qCs);
    SetEvent(g_evWake);
}
// main thread: from -> DONE (reply queued for the pipe thread). false = it was cancelled meanwhile (no reply).
static bool FinishFrom(GPRpcCall* c, LONG from) {
    const bool ok = InterlockedCompareExchange(&c->state, CS_DONE, from) == from;
    if (ok) PushDone(c);
    CallRelease(c, CF_MAIN_DONE);
    return ok;
}

static void StopWaiting(GPRpcCall* c, LONG from, int code, const char* why); // settings section
int GPRpcClaim(DWORD serial) {
    if (!g_inited || GetCurrentThreadId() != g_mainTid) return 0;
    GPRpcCall* c = CallBySerial(serial);
    if (!c) return 0;
    if ((!g_wantServer || g_faultLatch) && c->serial == serial) { // kill switch (review 2026-11-10): answer "not run", never run it
        StopWaiting(c, CS_WAIT_TICK, E_STOPPING, g_faultLatch ? "the MCP server is latched off after faults" : "the MCP server was switched off in the overlay");
        return 0;
    }
    if (g_gpFault && c->serial == serial && c->mi >= 0) { // v1.6 fix: an overlay fault between RunMain and this TICK
        int nm = 0;
        const RpcMethod* M = Methods(&nm);
        if (c->mi < nm && OvFaultBlocks(M[c->mi].kind)) { StopWaiting(c, CS_WAIT_TICK, E_DISABLED, kOvFaultWhy); return 0; }
    }
    if (InterlockedCompareExchange(&c->state, CS_RUNNING_TICK, CS_WAIT_TICK) != CS_WAIT_TICK) {
        if (c->state == CS_CANCELLED && !(c->flags & CF_MAIN_DONE)) CallRelease(c, CF_MAIN_DONE);
        return 0;
    }
    if (c->serial != serial) { InterlockedExchange(&c->state, CS_WAIT_TICK); return 0; }
    g_cur = c;
    return 1;
}

static bool LineRefused(const char* s) {
    return strstr(s, "refused") || strstr(s, "BLOCKED") || strstr(s, "aborted") || strstr(s, "EXPIRED") || strstr(s, "exception");
}
static void ResultFromCapture(GPRpcCall* c, int code, const char* text) {
    if (!code && c->outSet && c->outCode) { code = c->outCode; text = c->outText; }
    const char* firstBad = NULL;
    for (int i = 0; i < c->ncap && !code && !firstBad; i++) if (LineRefused(c->cap[i])) firstBad = c->cap[i];
    if (!code && firstBad) { code = E_REFUSED; text = firstBad; }
    if (!text || !text[0]) text = c->outSet ? c->outText : c->ncap ? c->cap[c->ncap - 1] : "";
    JwReset(&c->res);
    if (code) {
        char t[200];
        Printable(t, sizeof(t), text, 190);
        CallError(c, code, "%s", t[0] ? t : ErrName(code));
        JW* d = DataBegin(c);
        JwKS(d, "why", t);
        JwKey(d, "log"); JwArr(d); for (int i = 0; i < c->ncap; i++) JwStr(d, c->cap[i]); JwEndA(d);
        DataEnd(c);
        return;
    }
    JW* w = &c->res;
    JwObj(w);
    JwKS(w, "outcome", c->sx[6] ? "started" : "done");
    JwKS(w, "text", text);
    if (c->spawn[0]) { JwKey(w, "record"); JwSep(w); JwRawS(w, c->spawn); } // v9.5 spmcp: spawn.create
    if (c->sx[6]) JwKS(w, "note", "multi-tick job: follow it with events.poll (kinds job / action / mode / spawner)");
    JwKey(w, "log"); JwArr(w); for (int i = 0; i < c->ncap; i++) JwStr(w, c->cap[i]); JwEndA(w);
    JwEnd(w);
}

void GPRpcOnReqDone(DWORD serial, int how, int code, const char* text) {
    if (!g_inited || GetCurrentThreadId() != g_mainTid) return;
    GPRpcCall* c = CallBySerial(serial);
    if (!c) { g_cur = NULL; return; }
    switch (how) {
    case GPRD_DEFERRED:
        InterlockedCompareExchange(&c->state, CS_WAIT_TICK, CS_RUNNING_TICK);
        break;
    case GPRD_EXPIRED: case GPRD_DROPPED: {
        LONG from = CS_RUNNING_TICK;
        if (InterlockedCompareExchange(&c->state, CS_RUNNING_TICK, CS_WAIT_TICK) != CS_WAIT_TICK && c->state != CS_RUNNING_TICK) {
            if (c->state == CS_CANCELLED && !(c->flags & CF_MAIN_DONE)) CallRelease(c, CF_MAIN_DONE);
            break;
        }
        JwReset(&c->res);
        if (how == GPRD_EXPIRED) CallError(c, E_EXPIRED, "not run within 3 s (the game left flow 3 or the target stayed busy)");
        else CallError(c, E_STATE, "%s", text && text[0] ? text : "dropped before it ran (death / level load)");
        JW* d = DataBegin(c);
        JwKB(d, "ran", false);
        JwKey(d, "log"); JwArr(d); for (int i = 0; i < c->ncap; i++) JwStr(d, c->cap[i]); JwEndA(d);
        DataEnd(c);
        FinishFrom(c, from);
        break;
    }
    case GPRD_EXCEPTION:
        JwReset(&c->res);
        CallError(c, E_EXCEPTION, "the action raised an exception and was aborted");
        FinishFrom(c, CS_RUNNING_TICK);
        break;
    default:
        ResultFromCapture(c, code, text);
        FinishFrom(c, CS_RUNNING_TICK);
        break;
    }
    g_cur = NULL;
}

// ============================================================================================
// Targets (main thread). Forms: {focus:true} | {idx:N, slot?:S} | {t:"0x..", fp?:{vt,sub,idx,map}} | {aim:true, pick?:...}
// ============================================================================================
struct Tgt { DWORD t, tVt, sub, map, item; WORD idx; int type, slot; bool mo; };
static int TgtReadSEH(DWORD t, Tgt* o) {
    __try {
        int ty = -1;
        if (!GPTrigValidEx(t, &ty)) return 0;
        o->t = t; o->tVt = Rd(t); o->sub = Rd(t + 0x104); o->map = Rd(kMapHash); o->idx = Rw(t + 0x134); o->type = ty;
        o->slot = (int)(Rw(t + 0xE4) >> 8); o->item = Rd(t + 0xE8);
        o->mo = GPIsMOType(ty) && Rd(t + 0x100) == 0x1E000002;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int LiveSEH(DWORD t) {
    __try {
        return GPLiveListContains(t) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static void TgtJson(JW* w, const char* key, const Tgt& g) {
    JwKey(w, key);
    JwObj(w);
    JwKH(w, "t", g.t);
    JwKey(w, "fp"); JwObj(w); JwKH(w, "vt", g.tVt); JwKH(w, "sub", g.sub); JwKI(w, "idx", g.idx); JwKH(w, "map", g.map); JwEnd(w);
    JwKI(w, "type", g.type);
    JwKS(w, "typeName", GPTrigTypeName(g.type));
    JwKI(w, "idx", g.idx);
    JwKI(w, "slot", g.slot);
    JwEnd(w);
}
static bool TgtFail(GPRpcCall* c, const char* why, const Tgt* cand, int n) {
    CallError(c, E_TARGET, "target: %s", why);
    JW* d = DataBegin(c);
    JwKS(d, "why", why);
    if (n > 0) {
        JwKey(d, "candidates");
        JwArr(d);
        for (int i = 0; i < n; i++) {
            JwObj(d); JwKH(d, "t", cand[i].t); JwKI(d, "slot", cand[i].slot); JwKS(d, "typeName", GPTrigTypeName(cand[i].type)); JwEnd(d);
        }
        JwEndA(d);
    }
    DataEnd(c);
    return false;
}
static int IdxScanSEH(int idx, int slot, Tgt* out, int max, int* total) {
    __try {
        *total = 0;
        const DWORD n = Rd(kRegCount), arr = Rd(kRegArr);
        if (!arr || n > 20000 || !Readable((void*)arr, n * 4)) return 0;
        int k = 0;
        for (DWORD i = 0; i < n; i++) {
            const DWORD t = Rd(arr + 4 * i);
            if (t < 0x10000 || (t & 3) || Rw(t + 0x134) != (WORD)idx) continue;
            Tgt g;
            if (TgtReadSEH(t, &g) != 1) continue;
            if (slot >= 0 && g.slot != slot) continue;
            bool dup = false;
            for (int j = 0; j < k; j++) if (out[j].t == t) dup = true;
            if (dup) continue;
            (*total)++;
            if (k < max) out[k++] = g;
        }
        return k;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
// ---- v9.3c unified picker filters (GPPF_*); NULL / "tab" = the [Target] PickFilter in effect ("objects" / "doors" = the
// v9.3b.1 names, kept as aliases of things) ----
static int PickMode(const char* s) {
    if (!s || !strcmp(s, "tab")) return GPPickFilter();
    if (!strcmp(s, "things") || !strcmp(s, "objects") || !strcmp(s, "doors")) return GPPF_THINGS;
    if (!strcmp(s, "enemies")) return GPPF_ENEMIES;
    if (!strcmp(s, "logic")) return GPPF_LOGIC;
    if (!strcmp(s, "progression")) return GPPF_PROGRESSION;
    if (!strcmp(s, "containers")) return GPPF_CONTAINERS;
    if (!strcmp(s, "all")) return GPPF_ALL;
    if (!strcmp(s, "notspawned")) return GPPF_NOTSPAWNED; // v9.5 integ: the spawner's "Not spawned" filter (placed MO_ without a body)
    return -1;
}
static void GatherSnap(GPSnap* s, int pickMode, DWORD lockT) { (void)pickMode; (void)lockT; GPGather(s); }
static void GatherEnemySnap(GPEnemySnap* s, const GPEnemyRef* r) { GPGatherEnemy(s, r); }
static bool ResolveTarget(GPRpcCall* c, Tgt* o) {
    memset(o, 0, sizeof(*o));
    const int tn = PNode(c, "target");
    const JNode* x = JN(&c->doc, tn);
    if (!x || x->type != JT_OBJ) return BadParam(c, "target", "object: {focus:true} | {idx:N, slot?} | {t:\"0x..\", fp?} | {aim:true, pick?}");
    const JDoc* d = &c->doc;
    const int nLock = JGet(d, tn, "focus"), nIdx = JGet(d, tn, "idx"), nT = JGet(d, tn, "t"), nAim = JGet(d, tn, "aim");
    const int forms = (nLock >= 0) + (nIdx >= 0) + (nT >= 0) + (nAim >= 0);
    if (forms != 1) return BadParam(c, "target", "exactly one of focus / idx / t / aim");
    const int flow = GameFlowId();
    if (flow != 3 && flow != 4) {
        CallError(c, E_STATE, "targets exist only in a level (flow 3 or 4; now %d %s)", flow, GPFlowName(flow));
        JW* dd = DataBegin(c); JwKI(dd, "flow", flow); JwKS(dd, "flowName", GPFlowName(flow)); JwKS(dd, "need", "Game (3) or Pause (4)"); DataEnd(c);
        return false;
    }
    DWORD t = 0;
    if (nLock >= 0) {
        GPLock lk;
        if (!GPLockGet(&lk)) return TgtFail(c, "nothing is focused", NULL, 0);
        t = lk.t;
        if (TgtReadSEH(t, o) != 1 || o->tVt != lk.tVt || o->sub != lk.sub || o->idx != lk.idx) return TgtFail(c, "the focused trigger changed", NULL, 0);
        return true;
    }
    if (nIdx >= 0) {
        const JNode* in = JN(d, nIdx);
        const JNode* sn = JN(d, JGet(d, tn, "slot"));
        if (!in || in->type != JT_NUM || !in->isInt || in->i < 1 || in->i > 0xFFFF) return BadParam(c, "target.idx", "integer 1..65535");
        int slot = -1;
        if (sn) { if (sn->type != JT_NUM || !sn->isInt || sn->i < 0 || sn->i > 255) return BadParam(c, "target.slot", "integer 0..255"); slot = (int)sn->i; }
        Tgt hits[8];
        int total = 0;
        const int n = IdxScanSEH((int)in->i, slot, hits, 8, &total);
        if (!n) return TgtFail(c, "no live placed trigger with that index on this map", NULL, 0);
        if (total > 1) return TgtFail(c, "several triggers share that index (sub-maps): add target.slot", hits, n);
        *o = hits[0];
        return true;
    }
    if (nT >= 0) {
        if (!JAddr(d, nT, &t)) return BadParam(c, "target.t", "address string \"0x...\"");
        // review 2026-11-10: a client pointer is dereferenced only after the live-list walk found it (no read of t) and
        // VirtualQuery says the object is committed + readable (never a guard page); actions need the fingerprint
        if (t < 0x10000 || (t & 3) || LiveSEH(t) != 1) return TgtFail(c, "not in the live trigger list", NULL, 0);
        BYTE probe[0x140];
        if (SafeRead(t, probe, (DWORD)sizeof(probe)) != sizeof(probe)) return TgtFail(c, "unreadable", NULL, 0);
        const int r = TgtReadSEH(t, o);
        if (r != 1) return TgtFail(c, r < 0 ? "unreadable" : "not a live trigger", NULL, 0);
        const int fp = JGet(d, tn, "fp");
        int nmi = 0;
        if (fp < 0 && c->mi >= 0 && Methods(&nmi)[c->mi].kind == RK_ACT)
            return BadParam(c, "target.fp", "the fingerprint {vt, sub, idx, map} from the earlier result (actions on a {t} target need it)");
        if (fp >= 0) {
            DWORD vt = 0, sub = 0, idx = 0, map = 0;
            const bool okv = JAddr(d, JGet(d, fp, "vt"), &vt) && JAddr(d, JGet(d, fp, "sub"), &sub) && JAddr(d, JGet(d, fp, "idx"), &idx) &&
                             JAddr(d, JGet(d, fp, "map"), &map);
            if (!okv) return BadParam(c, "target.fp", "{vt, sub, idx, map} from an earlier result");
            if (vt != o->tVt || sub != o->sub || idx != o->idx || map != o->map)
                return TgtFail(c, "fingerprint changed (the trigger was freed / reused or the level changed)", NULL, 0);
        }
        return true;
    }
    const JNode* pk = JN(d, JGet(d, tn, "pick"));
    const char* pick = pk && pk->type == JT_STR ? JS(d, pk) : NULL;
    if (pick && !strcmp(pick, "enemy")) t = GPEnemyAimPick();
    else {
        const int mode = PickMode(pick);
        if (mode < 0) return BadParam(c, "target.pick", "things | enemies | logic | progression | containers | all | notspawned | enemy | tab");
        t = GPAimPickTrigger(mode);
    }
    if (!t) return TgtFail(c, "nothing in the aim cone for that pick filter", NULL, 0);
    if (TgtReadSEH(t, o) != 1) return TgtFail(c, "the aim pick vanished", NULL, 0);
    return true;
}

// v1.6 (v9.3c lock rule, user answer 2026-11-09 "every action requires the LOCK"): every action on an entity acts on the
// shared lock only, exactly as in the Target tab (GPQueueEnemy / GPQueueObj refuse anything else, the TICK drain re-checks
// it, and the lock-row Jump to needs it). Checked here first, also for dry_run, so the assistant gets target_invalid with
// the way out instead of an executor refusal. Main thread.
static const char* const kLockRuleWhy = "not the focused target: actions act on the focus only (Target-tab rule); focus.set it first";
static bool TgtIsLock(const Tgt& g) { return GPLockIs(g.t, g.tVt, g.sub, g.idx); }
static bool LockRule(GPRpcCall* c, const Tgt& g) {
    if (TgtIsLock(g)) return true;
    GPLock lk;
    const bool have = GPLockGet(&lk);
    CallError(c, E_TARGET, "target: %s", kLockRuleWhy);
    JW* d = DataBegin(c);
    JwKS(d, "why", kLockRuleWhy);
    JwKS(d, "fix", "focus.set {target} (it glows in game), then call this again, e.g. with target {focus:true}");
    JwKH(d, "target", g.t);
    JwKB(d, "focused", have);
    if (have) JwKH(d, "focusT", lk.t);
    DataEnd(c);
    return false;
}

// ============================================================================================
// World camera (same reads as gpig_highlight.cpp CaptureWorldCamSEH)
// ============================================================================================
struct WCam { float vp[16]; float dispW, dispH, orgX, orgY; float eye[3], tgt[3], up[3]; bool vpOk; };
static int WCamSEH(WCam* c) {
    __try {
        memset(c, 0, sizeof(*c));
        const DWORD wnd = Rd(kGameWnd), disp = Rd(kDisplay), camItem = Rd(kCamItem);
        if (!wnd || !disp) return 0;
        const volatile float* cam = (const volatile float*)(wnd + 0x3F8);
        for (int k = 0; k < 3; k++) { c->eye[k] = cam[0x1C / 4 + k]; c->tgt[k] = cam[0x2C / 4 + k]; c->up[k] = cam[0x3C / 4 + k]; }
        c->dispW = (float)Rw(disp + 0xA);
        c->dispH = (float)Rw(disp + 0xC);
        c->orgX = (float)(int)Rd(0x0099B5F0);
        c->orgY = (float)(int)Rd(0x0099B5F4);
        if (Rb(0x00912596) || Rb(0x00912518) || !camItem) return 1; // 0x46C050 skipped the world: no VP this frame
        const DWORD h = Rd(camItem + 0x144);
        if (!h || Rd(h) != kCamHVt) return 1;
        const volatile float* m = (const volatile float*)(h + 0x9FC);
        for (int i = 0; i < 16; i++) { c->vp[i] = m[i]; if (!Fin(c->vp[i])) return 1; }
        const float f[3] = {c->tgt[0] - c->eye[0], c->tgt[1] - c->eye[1], c->tgt[2] - c->eye[2]};
        const float fl = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        const float* v = c->vp;
        const float cl = sqrtf(v[3] * v[3] + v[7] * v[7] + v[11] * v[11]);
        c->vpOk = fl > 1e-6f && cl > 0.98f && cl < 1.02f && (v[3] * f[0] + v[7] * f[1] + v[11] * f[2]) / (fl * cl) > 0.995f &&
                  c->dispW > 0.0f && c->dispH > 0.0f;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static float g_bbW = 0.0f, g_bbH = 0.0f; // back buffer (GPRpcPresent, once a second)

// ============================================================================================
// READ handlers (main thread, Present)
// ============================================================================================
static GPSnap g_snap;          // RPC-owned (never the UI's)
static GPEnemySnap g_esnap;    // RPC-owned
static int PlayerFlowOk(GPRpcCall* c, bool needFlow3) {
    const int flow = GameFlowId();
    const bool ok = needFlow3 ? flow == 3 : (flow == 3 || flow == 4 || flow == 5 || flow == 6 || flow == 8 || flow == 9);
    if (ok) return 1;
    CallError(c, E_STATE, "not available in game flow %d (%s)", flow, GPFlowName(flow));
    JW* d = DataBegin(c);
    JwKI(d, "flow", flow);
    JwKS(d, "flowName", GPFlowName(flow));
    JwKS(d, "need", needFlow3 ? "Game (3)" : "a level (3/4/5/6/8/9)");
    DataEnd(c);
    return 0;
}

static void PlayerJson(JW* w, const GPSnap& s, bool full) {
    JwObj(w);
    JwKB(w, "ok", s.playerOk);
    if (s.playerOk) {
        JwKH(w, "ent", s.ent);
        if (full) { JwKH(w, "darwin", s.darwin); JwKH(w, "mooch", s.mooch); }
        JwKB(w, "isMooch", s.entIsMooch);
        JwKV3(w, "pos", s.pos);
        JwKF(w, "yawDeg", s.yawDeg);
    }
    JwKey(w, "hp"); JwArr(w); for (int k = 0; k < 2; k++) if (s.hpOk[k]) JwF(w, s.hp[k]); else JwNull(w); JwEndA(w);
    JwKey(w, "hpMax"); JwArr(w); for (int k = 0; k < 2; k++) if (s.hpOk[k]) JwF(w, s.hpMax[k]); else JwNull(w); JwEndA(w);
    if (full) {
        JwKey(w, "block"); JwArr(w); for (int k = 0; k < 2; k++) if (s.hpOk[k]) JwF(w, s.block[k]); else JwNull(w); JwEndA(w);
        JwKey(w, "hpItem"); JwArr(w); for (int k = 0; k < 2; k++) JwInt(w, s.hpItem[k]); JwEndA(w);
    }
    if (s.livesOk) { JwKI(w, "lives", s.lives); JwKI(w, "livesMax", s.livesMax); JwKI(w, "difficulty", s.difficulty); }
    JwEnd(w);
}

static void JobsJson(JW* w) {
    GPPlayerApiState ps;
    GPPlayerApiGet(&ps);
    JwObj(w);
    JwKS(w, "dormant", GPEnemyPending());
    JwKS(w, "experimental", GPObjXPending());
    JwKB(w, "jumpPending", ps.jumpPending);
    JwKI(w, "undoDepth", ps.undoN);
    JwKS(w, "noclip", ps.ncState == 0 ? "off" : ps.ncState == 1 ? "on" : ps.ncState == 2 ? "exiting" : "lost");
    JwKS(w, "jumpMsg", ps.jmsg);
    JwKS(w, "noclipMsg", ps.nmsg);
    JwEnd(w);
}

static int H_StateGet(GPRpcCall* c) {
    GPLock lk;
    const bool have = GPLockGet(&lk);
    GatherSnap(&g_snap, PickMode(NULL), have ? lk.t : 0);
    const GPSnap& s = g_snap;
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "flow", s.flow);
    JwKS(w, "flowName", GPFlowName(s.flow));
    JwKH(w, "map", s.map);
    JwKS(w, "mapName", MapName(s.map));
    JwKey(w, "menu"); JwObj(w); JwKB(w, "ok", s.menuOk); if (s.menuOk) { JwKH(w, "cur", s.menuCur); JwKH(w, "req", s.menuReq); } JwEnd(w);
    JwKI(w, "frame", g_frame);
    JwKey(w, "overlay"); JwObj(w); JwKB(w, "open", g_gpOpen != 0); JwKB(w, "pinned", g_gpPinned != 0); JwKB(w, "fault", g_gpFault != 0); JwEnd(w);
    JwKey(w, "player"); PlayerJson(w, s, false);
    JwKey(w, "focus"); JwObj(w); JwKB(w, "focused", have); if (have) LockJson(w, &lk); JwEnd(w);
    JwKey(w, "jobs"); JobsJson(w);
    WCam cam;
    if (WCamSEH(&cam) == 1) {
        float f[3] = {cam.tgt[0] - cam.eye[0], cam.tgt[1] - cam.eye[1], cam.tgt[2] - cam.eye[2]};
        const float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        if (l > 1e-6f) for (int k = 0; k < 3; k++) f[k] /= l;
        JwKey(w, "camera"); JwObj(w); JwKV3(w, "eye", cam.eye); JwKV3(w, "fwd", f); JwKB(w, "vpValid", cam.vpOk); JwEnd(w);
    }
    JwEnd(w);
    return 0;
}

static int H_PlayerGet(GPRpcCall* c) {
    if (!PlayerFlowOk(c, false)) return 0;
    GPLock lk;
    const bool have = GPLockGet(&lk);
    GatherSnap(&g_snap, PickMode(NULL), have ? lk.t : 0);
    JW* w = &c->res;
    JwObj(w);
    JwKey(w, "player"); PlayerJson(w, g_snap, true);
    JwKB(w, "god", g_godMode != 0);
    JwKB(w, "infLives", g_infLives != 0);
    GPPlayerApiState ps;
    GPPlayerApiGet(&ps);
    JwKS(w, "noclip", ps.ncState == 0 ? "off" : ps.ncState == 1 ? "on" : ps.ncState == 2 ? "exiting" : "lost");
    JwKI(w, "undoDepth", ps.undoN);
    JwEnd(w);
    return 0;
}

static int H_InventoryGet(GPRpcCall* c) {
    if (!PlayerFlowOk(c, false)) return 0;
    long long cat = -1;
    if (!PInt(c, "cat", -1, 5, -1, &cat)) return 0;
    GatherSnap(&g_snap, PickMode(NULL), 0);
    if (!g_snap.invOk) { CallError(c, E_STATE, "inventory not readable now"); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "lives", g_snap.lives);
    JwKI(w, "livesMax", g_snap.livesMax);
    JwKey(w, "items");
    JwArr(w);
    for (int i = 0; i < g_snap.nItems; i++) {
        const GPItem& it = g_snap.items[i];
        if (cat >= 0 && it.cat != cat) continue;
        JwObj(w); JwKH(w, "hash", it.hash); JwKS(w, "name", GPItemName(it.hash)); JwKI(w, "count", it.count); JwKI(w, "max", it.max);
        JwKI(w, "cat", it.cat); JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

// ---- triggers.list: live env list + child lists (runtime-created triggers included) ----
struct TRow { DWORD t, tVt, sub; int type; WORD idx; BYTE slot, state; float pos[3]; float dist; bool body; };
struct ListCtx { TRow* rows; int n, cap, total; char fam[4]; int types[16]; int nTypes; const char* name; float radius; int state; float pl[3]; bool plOk; };
static int ProbeRowSEH(DWORD t, ListCtx* L) {
    __try {
        int ty = -1;
        if (!GPTrigValidEx(t, &ty)) return 0;
        const char* nm = GPTrigTypeName(ty);
        if (L->fam[0] && strncmp(nm, L->fam, 2) != 0) return 0;
        if (L->nTypes) { bool hit = false; for (int k = 0; k < L->nTypes; k++) if (L->types[k] == ty) hit = true; if (!hit) return 0; }
        if (L->name && !strstr(nm, L->name)) return 0;
        const DWORD st = Rd(t + 0x110), item = Rd(t + 0xE8);
        const int sk = (st & 2) ? 2 : (st & 1) ? 0 : 1; // 0 awake, 1 asleep, 2 dead
        if (L->state >= 0 && L->state != sk) return 0;
        TRow r;
        r.t = t; r.tVt = Rd(t); r.sub = Rd(t + 0x104); r.type = ty; r.idx = Rw(t + 0x134); r.slot = (BYTE)(Rw(t + 0xE4) >> 8); r.state = (BYTE)sk; r.body = item >= 0x10000;
        const float* p = (const float*)(r.body ? item + 0xE8 : t + 0xA4);
        for (int k = 0; k < 3; k++) r.pos[k] = p[k];
        r.dist = -1.0f;
        if (L->plOk) {
            const float dx = r.pos[0] - L->pl[0], dy = r.pos[1] - L->pl[1], dz = r.pos[2] - L->pl[2];
            r.dist = sqrtf(dx * dx + dy * dy + dz * dz);
            if (L->radius > 0.0f && r.dist > L->radius) return 0;
        }
        L->total++;
        for (int k = 0; k < L->n; k++) if (L->rows[k].t == t) { L->total--; return 0; }
        if (L->n < L->cap) L->rows[L->n++] = r;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static bool ListVisitor(DWORD t, void* ctx) { ProbeRowSEH(t, (ListCtx*)ctx); return true; }
static int WalkSEH(GPTrigVisitor fn, void* ctx) {
    __try {
        GPWalkLiveTriggers(fn, ctx);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int PlayerPosSEH(float* p) {
    __try {
        const DWORD e = Rd(kPlayer);
        if (!e) return 0;
        for (int k = 0; k < 3; k++) p[k] = Rf(e + 0xE8 + 4 * (DWORD)k);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int TrigPosSEH(DWORD t, float* p) { // body position if it has one (same rule as the Crosshair tab), else t+0xA4
    __try {
        const DWORD item = Rd(t + 0xE8);
        const DWORD a = item >= 0x10000 ? item + 0xE8 : t + 0xA4;
        for (int k = 0; k < 3; k++) p[k] = Rf(a + 4 * (DWORD)k);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static TRow g_rows[4096];
static int CmpDist(const void* a, const void* b) { const float x = ((const TRow*)a)->dist, y = ((const TRow*)b)->dist; return x < y ? -1 : x > y ? 1 : 0; }
static int CmpIdx(const void* a, const void* b) { return (int)((const TRow*)a)->idx - (int)((const TRow*)b)->idx; }

static void RowTags(JW* w, DWORD t, int type) {
    char tag[64];
    const int k = GPEnemyStateTag(t, type, tag, sizeof(tag));
    if (k >= 0) JwKS(w, "tag", tag);
    GPLLInfo ll;
    if (GPFeatureOk(GF_LEVELLOGIC) && GPLevelLogicOf(t, &ll)) JwKS(w, "tier", ll.tierName ? ll.tierName : "");
}

static int H_TriggersList(GPRpcCall* c) {
    if (!PlayerFlowOk(c, false)) return 0;
    long long off = 0, max = 50;
    double radius = 0.0;
    if (!PInt(c, "offset", 0, 4096, 0, &off) || !PInt(c, "max", 1, 200, 50, &max) || !PNum(c, "radius", 0.0, 100000.0, 0.0, &radius)) return 0;
    const char* fam = PStr(c, "family", 2);
    const char* name = PStr(c, "name", 48);
    const char* state = PStr(c, "state", 8);
    const char* sort = PStr(c, "sort", 8);
    if (c->err) return 0;
    static ListCtx L;
    memset(&L, 0, sizeof(L));
    L.rows = g_rows; L.cap = 4096; L.name = name; L.radius = (float)radius; L.state = -1;
    if (fam) { if (strlen(fam) != 2) return BadParam(c, "family", "two letters: MO TR OB CO PL FS FX CA AI ..."), 0; L.fam[0] = fam[0]; L.fam[1] = fam[1]; }
    if (state) {
        if (!strcmp(state, "awake")) L.state = 0; else if (!strcmp(state, "asleep")) L.state = 1; else if (!strcmp(state, "dead")) L.state = 2;
        else if (strcmp(state, "any")) return BadParam(c, "state", "awake | asleep | dead | any"), 0;
    }
    const JNode* tl = JN(&c->doc, PNode(c, "types"));
    if (tl) {
        if (tl->type != JT_ARR) return BadParam(c, "types", "array of type indices"), 0;
        for (int q = tl->first; q >= 0 && L.nTypes < 16; q = c->doc.n[q].next)
            if (c->doc.n[q].type == JT_NUM && c->doc.n[q].isInt) L.types[L.nTypes++] = (int)c->doc.n[q].i;
    }
    L.plOk = PlayerPosSEH(L.pl) == 1;
    if (!WalkSEH(ListVisitor, &L)) { CallError(c, E_STATE, "exception while walking the live trigger list"); return 0; }
    if (sort && !strcmp(sort, "idx")) qsort(L.rows, (size_t)L.n, sizeof(TRow), CmpIdx);
    else if (L.plOk) qsort(L.rows, (size_t)L.n, sizeof(TRow), CmpDist);
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "total", L.total);
    JwKI(w, "listed", L.n);
    JwKey(w, "rows");
    JwArr(w);
    for (int i = (int)off; i < L.n && i < (int)(off + max); i++) {
        const TRow& r = L.rows[i];
        JwObj(w);
        JwKH(w, "t", r.t);
        JwKey(w, "fp"); JwObj(w); JwKH(w, "vt", r.tVt); JwKH(w, "sub", r.sub); JwKI(w, "idx", r.idx); JwKH(w, "map", (DWORD)g_cMap); JwEnd(w);
        JwKI(w, "idx", r.idx);
        JwKI(w, "slot", r.slot);
        JwKI(w, "type", r.type);
        JwKS(w, "typeName", GPTrigTypeName(r.type));
        JwKV3(w, "pos", r.pos);
        if (r.dist >= 0.0f) JwKF(w, "dist", r.dist);
        JwKS(w, "state", r.state == 0 ? "awake" : r.state == 1 ? "asleep" : "dead");
        JwKB(w, "body", r.body);
        RowTags(w, r.t, r.type);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static GPPickSnap g_psnap; // RPC-owned (never the UI's)
static int H_TriggersNear(GPRpcCall* c) { // v9.3c: the unified picker (Aim source, the given filter), the Target tab's own rows
    // (v1.6: the focus is no candidate source: every action needs focus.set on one of these rows first)
    if (!PlayerFlowOk(c, false)) return 0;
    const char* pick = PStr(c, "pick", 12);
    if (c->err) return 0;
    const int filter = PickMode(pick);
    if (filter < 0) return BadParam(c, "pick", "things | enemies | logic | progression | containers | all | notspawned | tab"), 0;
    GPPickCfg cfg;
    GPPickCfgNow(&cfg, GPPS_AIM, filter, -1);
    cfg.detached = true; // v1.6 fix: never touches the Target tab's list order / cache (rows must not move under the mouse)
    GPGatherPick(&g_psnap, cfg, (int)g_frame);
    char fn[64];
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "ok", g_psnap.ok);
    if (!g_psnap.ok) JwKS(w, "why", g_psnap.why);
    JwKB(w, "rayOk", g_psnap.rayOk);
    JwKS(w, "pick", GPPickFilterName(filter, fn, sizeof(fn)));
    JwKey(w, "candidates");
    JwArr(w);
    for (int i = 0; i < g_psnap.n; i++) {
        const GPPickCand& k = g_psnap.c[i];
        JwObj(w); JwKH(w, "t", k.t); JwKI(w, "idx", k.idx); JwKI(w, "type", k.type); JwKS(w, "typeName", GPTrigTypeName(k.type));
        if (k.name[0]) JwKS(w, "name", k.name);
        JwKF(w, "dist", k.dist); JwKF(w, "angDeg", k.ang); JwKB(w, "body", k.body); JwKB(w, "scanTarget", k.isScan);
        if (k.state[0]) JwKS(w, "state", k.state);
        RowTags(w, k.t, k.type);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static int H_TriggersFind(GPRpcCall* c) {
    if (!PlayerFlowOk(c, false)) return 0;
    long long idx = 0, max = 12;
    if (!PInt(c, "idx", 1, 0xFFFF, 0, &idx) || !PInt(c, "max", 1, 12, 12, &max)) return 0;
    Tgt hits[12];
    int total = 0;
    const int n = IdxScanSEH((int)idx, -1, hits, (int)max, &total);
    float pl[3];
    const bool plOk = PlayerPosSEH(pl) == 1;
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "total", total);
    JwKey(w, "hits");
    JwArr(w);
    for (int i = 0; i < n; i++) {
        JwObj(w);
        const Tgt& g = hits[i];
        JwKH(w, "t", g.t);
        JwKey(w, "fp"); JwObj(w); JwKH(w, "vt", g.tVt); JwKH(w, "sub", g.sub); JwKI(w, "idx", g.idx); JwKH(w, "map", g.map); JwEnd(w);
        JwKI(w, "type", g.type); JwKS(w, "typeName", GPTrigTypeName(g.type)); JwKI(w, "slot", g.slot);
        float p[3];
        if (plOk && TrigPosSEH(g.t, p) == 1)
            JwKF(w, "dist", sqrtf((p[0] - pl[0]) * (p[0] - pl[0]) + (p[1] - pl[1]) * (p[1] - pl[1]) + (p[2] - pl[2]) * (p[2] - pl[2])));
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

// ---- entity.get / entity.actions: object part read under SEH into a plain struct, then serialised ----
enum { kMaxProcs = 48 };
struct OInfo {
    DWORD t, d[16], gf, tf, st, last, fam, sub, parent, item, script, itemVt, h, hVt; int links[8]; DWORD lp[8]; int lpType[8]; WORD lpIdx[8];
    float pos[3], rot[3]; BYTE b137; char itemName[64], hName[64];
    bool scriptOk; int nProcs; char procName[kMaxProcs][13]; int procThreads[kMaxProcs]; BYTE procPaused[kMaxProcs];
};
static int OInfoSEH(DWORD t, OInfo* o) {
    __try {
        memset(o, 0, sizeof(*o));
        o->t = t;
        for (int k = 0; k < 16; k++) o->d[k] = Rd(t + 0x0C + 4 * (DWORD)k);
        for (int k = 0; k < 8; k++) {
            o->links[k] = (int)Rd(t + 0x4C + 4 * (DWORD)k);
            o->lp[k] = Rd(t + 0x6C + 4 * (DWORD)k);
            o->lpType[k] = o->lp[k] >= 0x10000 ? GPTrigTypeFromVt(Rd(o->lp[k])) : -1;
            o->lpIdx[k] = o->lpType[k] >= 0 ? Rw(o->lp[k] + 0x134) : 0;
        }
        o->gf = Rd(t + 0x10C); o->tf = Rd(t + 0x108); o->st = Rd(t + 0x110); o->last = Rd(t + 0x118);
        o->fam = Rd(t + 0x100); o->sub = Rd(t + 0x104); o->parent = Rd(t + 0x94); o->item = Rd(t + 0xE8); o->script = Rd(t + 0x98);
        o->b137 = Rb(t + 0x137);
        for (int k = 0; k < 3; k++) { o->rot[k] = Rf(t + 0xB4 + 4 * (DWORD)k); o->pos[k] = Rf(t + 0xA4 + 4 * (DWORD)k); }
        if (o->item >= 0x10000) {
            for (int k = 0; k < 3; k++) o->pos[k] = Rf(o->item + 0xE8 + 4 * (DWORD)k);
            o->itemVt = Rd(o->item);
            RttiOfSEH(o->itemVt, o->itemName, sizeof(o->itemName));
            o->h = Rd(o->item + 0x144);
            if (o->h >= 0x10000) { o->hVt = Rd(o->h); RttiOfSEH(o->hVt, o->hName, sizeof(o->hName)); }
        }
        // gamescript (s+0x120 procs (0x14 each, name at +2), +0x150 count, +0x158 16 thread slots,
        // thread +0xF2 proc / +0xF3 paused, s+0x134 per-proc paused bytes)
        const DWORD s = o->script;
        if (s >= 0x10000 && Rd(s) == kScriptVt) {
            o->scriptOk = true;
            int n = Rb(s + 0x150);
            if (n > kMaxProcs) n = kMaxProcs;
            const DWORD procs = Rd(s + 0x120), paused = Rd(s + 0x134);
            for (int p = 0; p < n && procs; p++) {
                const DWORD pe = procs + 0x14 * (DWORD)p;
                for (int k = 0; k < 12; k++) {
                    const BYTE ch = Rb(pe + 2 + (DWORD)k);
                    o->procName[p][k] = (char)((ch >= 0x20 && ch < 0x7F) || !ch ? ch : '?');
                    if (!ch) break;
                }
                o->procName[p][12] = 0;
                o->procPaused[p] = paused ? Rb(paused + (DWORD)p) : 0;
            }
            for (int i = 0; i < 16; i++) {
                const DWORD th = Rd(s + 0x158 + 4 * (DWORD)i);
                if (th) { const int p = Rb(th + 0xF2); if (p < n) o->procThreads[p]++; }
            }
            o->nProcs = n;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static void ObjectJson(JW* w, const OInfo& o) {
    JwObj(w);
    JwKH(w, "state", o.st);
    JwKS(w, "stateWords", (o.st & 2) ? "dead" : (o.st & 1) ? "awake" : "asleep");
    JwKH(w, "gflags", o.gf);
    JwKH(w, "tflags", o.tf);
    JwKH(w, "family", o.fam);
    JwKH(w, "subtype", o.sub);
    JwKH(w, "lastMsg", o.last);
    JwKI(w, "counter137", o.b137);
    JwKV3(w, "pos", o.pos);
    JwKV3(w, "rot", o.rot);
    JwKey(w, "d"); JwArr(w); for (int k = 0; k < 16; k++) JwHex(w, o.d[k]); JwEndA(w);
    JwKey(w, "links");
    JwArr(w);
    for (int k = 0; k < 8; k++) {
        JwObj(w);
        JwKI(w, "slot", k);
        JwKI(w, "file", o.links[k]);
        if (o.lp[k]) JwKH(w, "t", o.lp[k]);
        if (o.lpType[k] >= 0) { JwKI(w, "idx", o.lpIdx[k]); JwKS(w, "typeName", GPTrigTypeName(o.lpType[k])); }
        if (k == 7) JwKS(w, "note", "slot 7 = parent link (messages use slots 0..6)");
        JwEnd(w);
    }
    JwEndA(w);
    if (o.parent) JwKH(w, "parent", o.parent);
    JwKey(w, "body");
    JwObj(w);
    JwKB(w, "present", o.item >= 0x10000);
    if (o.item >= 0x10000) {
        JwKH(w, "item", o.item); JwKS(w, "itemClass", o.itemName);
        if (o.h) { JwKH(w, "handler", o.h); JwKS(w, "handlerClass", o.hName); }
    }
    JwEnd(w);
    JwKey(w, "script");
    JwObj(w);
    JwKB(w, "present", o.scriptOk);
    if (o.scriptOk) {
        JwKH(w, "s", o.script);
        JwKey(w, "procs");
        JwArr(w);
        for (int p = 0; p < o.nProcs; p++) {
            JwObj(w); JwKI(w, "proc", p); JwKS(w, "name", o.procName[p]); JwKI(w, "threads", o.procThreads[p]); JwKB(w, "paused", o.procPaused[p] != 0); JwEnd(w);
        }
        JwEndA(w);
    } else if (o.tf & 0x4000000) {
        JwKS(w, "note", "has a gamescript (tf bit26) but no script object: asleep (Wake first)");
    }
    JwEnd(w);
    JwEnd(w);
}

static bool GatherEnemyFor(const Tgt& g) {
    GPEnemyRef r;
    memset(&r, 0, sizeof(r));
    r.t = g.t; r.tVt = g.tVt; r.sub = g.sub; r.idx = g.idx;
    GatherEnemySnap(&g_esnap, &r);
    return g_esnap.selOk && g_esnap.sel.ref.t == g.t;
}

static void EnemyJson(JW* w, const GPEnemy& e) {
    char nb[64];
    JwObj(w);
    JwKS(w, "class", e.trigClass);
    if (e.niceName) JwKS(w, "nice", e.niceName);
    JwKS(w, "label", e.label);
    JwKB(w, "hasBody", e.hasBody);
    JwKB(w, "isEnemy", e.isEnemy);
    JwKB(w, "template", e.isTemplate);
    JwKB(w, "dynamic", e.isDynamic);
    if (e.isEnemy) {
        JwKS(w, "handlerClass", e.handlerClass);
        if (e.ctrlName) JwKS(w, "controller", e.ctrlName);
        if (e.modeOk) {
            JwKey(w, "mode"); JwObj(w); JwKH(w, "id", e.mode); JwKS(w, "name", GPEnemyModeName(e.ref.cVt, e.mode, nb, sizeof(nb))); JwEnd(w);
            JwKey(w, "prev"); JwObj(w); JwKH(w, "id", e.prevMode); JwKS(w, "name", GPEnemyModeName(e.ref.cVt, e.prevMode, nb, sizeof(nb))); JwEnd(w);
        }
        JwKI(w, "weaponised", e.b695);
        JwKI(w, "b694", e.b694);
        JwKI(w, "hold", e.b697);
        JwKF(w, "allyTimer", e.allyT);
        JwKF(w, "hp", e.hp);
        JwKF(w, "hpMax", e.hpMax);
        JwKB(w, "dying", e.dying);
        if (e.xfOk) { JwKey(w, "transform"); JwObj(w); JwKI(w, "want", e.want); JwKI(w, "is", e.is); JwEnd(w); }
        JwKey(w, "stun");
        JwObj(w);
        JwKB(w, "task", e.stunTask); JwKF(w, "secs", e.stunSecs); JwKF(w, "elapsed", e.stunElapsed); JwKB(w, "stunned", e.stunned);
        JwKF(w, "default", e.stunDefault); JwKS(w, "route", e.sf.route == GPSTUN_ROUTE_MODE ? "mode" : "task");
        JwKS(w, "reaction", GPEnemyStunReactName(e));
        JwEnd(w);
        JwKS(w, "phase", e.phaseText);
        JwKS(w, "dormantRoute", GPEnemyRouteText(e));
        if (e.mods[0]) JwKS(w, "mods", e.mods);
        if (e.variant[0]) JwKS(w, "variant", e.variant);
        JwKey(w, "modes");
        JwArr(w);
        for (int i = 0; i < e.nModes; i++) {
            GPEnemyModeView v;
            GPEnemyModeViewOf(e, i, &v);
            JwObj(w);
            JwKH(w, "id", v.id);
            JwKS(w, "name", v.name);
            JwKS(w, "cat", v.cat == GPMCAT_FREE ? "free" : v.cat == GPMCAT_STICKY ? "sticky" : v.cat == GPMCAT_CONFIRM ? "confirm" : "blocked");
            JwKB(w, "current", v.current);
            JwKB(w, "confirm", v.confirm);
            if (v.why) JwKS(w, "why", v.why);
            if (v.confirmWhy) JwKS(w, "confirmWhy", v.confirmWhy);
            if (v.tags[0]) JwKS(w, "tags", v.tags);
            JwEnd(w);
        }
        JwEndA(w);
        if (e.motorOk) {
            JwKey(w, "motorFns");
            JwArr(w);
            for (int i = 0; i < e.nFns; i++) { JwObj(w); JwKS(w, "name", GPEnemyFnName(e.fns[i])); JwKH(w, "mode", e.fns[i].mode); JwEnd(w); }
            JwEndA(w);
        }
    }
    if (e.keyValid) { JwKH(w, "persistKey", e.key); JwKI(w, "stored", e.stored); }
    JwEnd(w);
}

static void LogicJson(JW* w, DWORD t) {
    GPLLInfo ll;
    JwObj(w);
    const bool have = GPLevelLogicOf(t, &ll);
    JwKB(w, "entry", have);
    if (have) {
        JwKS(w, "tier", ll.tierName ? ll.tierName : "");
        JwKS(w, "role", ll.roleName ? ll.roleName : "");
        JwKS(w, "reason", ll.reason ? ll.reason : "");
        JwKH(w, "flags", ll.flags);
        JwKB(w, "viaTemplate", ll.viaTemplate);
        JwKB(w, "swapUnsafe", ll.swapUnsafe);
        JwKB(w, "progression", GPLevelLogicProgression(t));
    }
    JwEnd(w);
}

static bool WantSection(GPRpcCall* c, const char* name) {
    const JNode* s = JN(&c->doc, PNode(c, "sections"));
    if (!s || s->type != JT_ARR) return true;
    for (int q = s->first; q >= 0; q = c->doc.n[q].next) if (c->doc.n[q].type == JT_STR && !strcmp(c->doc.sb + c->doc.n[q].s, name)) return true;
    return false;
}

static OInfo g_oi; // main thread scratch
static int H_EntityGet(GPRpcCall* c) {
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    JW* w = &c->res;
    JwObj(w);
    TgtJson(w, "target", g);
    if (WantSection(c, "object")) {
        JwKey(w, "object");
        if (!GPFeatureOk(GF_OBJ_PANEL)) { JwObj(w); JwKS(w, "unavailable", GPFeatureWhy(GF_OBJ_PANEL)); JwEnd(w); }
        else if (!OInfoSEH(g.t, &g_oi)) { JwObj(w); JwKS(w, "unavailable", "exception while reading (freed?)"); JwEnd(w); }
        else ObjectJson(w, g_oi);
    }
    if (WantSection(c, "enemy") && g.mo) {
        JwKey(w, "enemy");
        if (!GPFeatureOk(GF_ENEMY_PANEL)) { JwObj(w); JwKS(w, "unavailable", GPFeatureWhy(GF_ENEMY_PANEL)); JwEnd(w); }
        else if (!GatherEnemyFor(g)) { JwObj(w); JwKS(w, "unavailable", g_esnap.why[0] ? g_esnap.why : "not readable"); JwEnd(w); }
        else EnemyJson(w, g_esnap.sel);
    }
    if (WantSection(c, "logic")) {
        JwKey(w, "logic");
        if (!GPFeatureOk(GF_LEVELLOGIC)) { JwObj(w); JwKS(w, "unavailable", GPFeatureWhy(GF_LEVELLOGIC)); JwEnd(w); }
        else LogicJson(w, g.t);
    }
    JwEnd(w);
    return 0;
}

// ---- action rows (entity.actions / entity.invoke): one rule per family, the same expressions as the Target tab
// (gpig_enemy_ui.cpp DrawEnemyState / DrawStun / DrawModes) and the TICK re-checks everything from live memory ----
// v1.6: AK_XVAR + 16-bit variant identity hash (Experimental "Respawn as", the tab's own key), AK_DEV + 0 / 1 (device power
// Disable / Enable, engine entry VT61 = EOP_DEVICE_POWER), AK_EMSG + message low 16 bits (the controller's engine-entry
// message, generated kGPMEntries kind MSG, sent like the tab's Messages row)
enum { AK_MODE = 0x1000, AK_RAW = 0x48000, AK_DATA = 0x50000, AK_PROC = 0x60000, AK_LIFE = 0x70000, AK_VIS = 0x80000, AK_EXP = 0x90000,
       AK_XVAR = 0xA0000, AK_DEV = 0xB0000, AK_EMSG = 0xB1000 };
enum { XE_INSTANT = 1, XE_BERSERK_ALLY, XE_BERSERK_HOSTILE, XE_REVIVE, XE_RESPAWN };
#define KEY_CLEAR_STORED ((DWORD)(AK_LIFE + OOP_CLEAR_STORED)) // v9.3c: an object op (any class with a key slot)
static const DWORD kModeActive4C = 0x6100004C;                  // enemy controller Active (Instant weaponise skips it, 0x412712)
static const int kTypeBerserk = 138;                            // MO_Berserk (gpig_trigtypes.h): the Berserk variant rows
// note: an extra line for the row (e.g. a variant's engine data), NULL = none
struct ARow { DWORD key; const char* section; char label[80]; const char* why; bool confirm; const char* confirmWhy; const char* value; int feature; int ia; float fa; int op; const char* note; };

static const char* EnemyOpsWhy(int flow) {
    if (!GPFeatureOk(GF_ENEMY_OPS)) return GPFeatureWhy(GF_ENEMY_OPS);
    if (flow != 3) return "only while playing (game flow 3): close the visor / unpause";
    return "";
}
static const char* EnemyBodyWhy(const GPEnemy& e, const char* opsWhy) {
    if (opsWhy[0]) return opsWhy;
    if (!e.hasBody) return "not spawned (no body)";
    if (!e.isEnemy || !e.modeOk) return "not an XItemHandler_Enemy with a known controller";
    if (e.itemFlags & 0x10) return "body pending delete";
    if (e.itemFlags & 0x1000) return "item flag 0x1000 set (meaning unknown: refused)";
    if (e.dying) return "dying (Death task exists)";
    return "";
}
static char g_ruleBuf[8][192];
// op = EOP_*; sel = berserk allied / blender liquid etc. (ia value for field ops). Fills r; returns false if no such op.
static bool EnemyRule(const GPEnemy& e, int flow, int op, int val, bool sticky, bool blind, float secs, ARow* r) {
    memset(r, 0, sizeof(*r));
    r->key = (DWORD)op; r->section = "enemy"; r->value = "none"; r->op = op; r->feature = GPEnemyOpFeature(op);
    SCpy(r->label, sizeof(r->label), GPEnemyOpName(op));
    const char* opsWhy = EnemyOpsWhy(flow);
    const char* bodyWhy = EnemyBodyWhy(e, opsWhy);
    switch (op) {
    case EOP_WEAPONISE:
        r->why = bodyWhy[0] ? bodyWhy : !(e.ctrlBC & 0x1000) ? "not Saberlizable (ctrl+0xBC bit 0x1000 clear)"
               : !e.rowScanOk ? "chrctr scan ids are not 0x4220xxxx (would become unscannable)" : e.b695 ? "already weaponised" : "";
        return true;
    case EOP_DORMANT: {
        bool conf = false;
        r->why = opsWhy[0] ? opsWhy : GPEnemyDormantWhy(e, g_ruleBuf[0], sizeof(g_ruleBuf[0]), &conf);
        r->confirm = conf;
        r->confirmWhy = conf ? "forced 4B route (two clicks in the Target tab)" : NULL;
        r->ia = (sticky ? GPDORM_STICKY : 0) | (conf ? GPDORM_CONFIRMED : 0);
        r->value = "sticky";
        return true;
    }
    case EOP_HOLD: r->why = bodyWhy; r->ia = val ? 1 : 0; r->value = "on/off (value 1 / 0)"; return true;
    case EOP_ALLY: r->why = bodyWhy; return true;
    case EOP_UNALLY: r->why = bodyWhy[0] ? bodyWhy : !(e.allyT > 0.0f) ? "not allied (SetAllied(0) on a never-allied enemy restores garbage)" : ""; return true;
    case EOP_KILL: r->why = bodyWhy; r->confirm = true; r->confirmWhy = "Kill is always two clicks (Death task, stores 2)"; return true;
    case EOP_EGG_WALK: r->why = !e.eggOk ? "not an EggFan controller (size-checked field)" : bodyWhy; r->ia = val ? 1 : 0; r->value = "0 stationary / 1 walk"; return true;
    case EOP_BLENDER_LIVE:
        r->why = !e.blenderOk ? "not a Food Processor (size-checked field)" : bodyWhy[0] ? bodyWhy : !e.rowScanOk ? "chrctr scan ids not 0x4220xxxx" : "";
        r->ia = val < 0 ? 0 : val > 2 ? 2 : val; r->value = "0 oil / 1 radioactive / 2 glue"; return true;
    case EOP_COFFEE_ARM: r->why = !e.coffeeOk ? "not a Coffee Maker (size-checked field)" : bodyWhy; r->ia = val ? 1 : 0; r->value = "0 intact / 1 broken"; return true;
    case EOP_IRON_F5: r->why = !e.ironOk ? "not a Steam Iron (size-checked field)" : bodyWhy; r->ia = val ? 1 : 0; r->value = "0 / 1"; return true;
    case EOP_STUN: case EOP_UNSTUN: { // v1.6: = the tab's sWhy / uWhy (feature, then the whole body rule, then the stun rule)
        bool conf = false;
        const char* cw = "";
        if (!GPFeatureOk(GF_ENEMY_STUN)) r->why = GPFeatureWhy(GF_ENEMY_STUN);
        else if (bodyWhy[0]) r->why = bodyWhy;
        else r->why = op == EOP_STUN ? GPEnemyStunWhy(e, &conf, &cw) : GPEnemyUnstunWhy(e, &conf, &cw);
        r->confirm = conf;
        r->confirmWhy = conf ? cw : NULL;
        r->ia = (conf ? GPSTUN_CONFIRMED : 0) | (op == EOP_STUN && blind ? GPSTUN_BLIND : 0);
        r->fa = op == EOP_STUN ? secs : 0.0f;
        if (op == EOP_STUN) r->value = "seconds (0 = engine default)";
        return true;
    }
    case EOP_FORCE_STUN: { // v9.5 F13: = the tab's Force stun row: the class's own Stunned mode entered directly (+ its stun task)
        if (!GPEnemyForceStunMode(e)) return false; // no Stunned mode in the generated tables: no row
        const char* cw = "";
        const char* w = GPEnemyForceStunWhy(e, &cw);
        SCpy(g_ruleBuf[3], sizeof(g_ruleBuf[3]), w);
        SCpy(g_ruleBuf[4], sizeof(g_ruleBuf[4]), cw[0] ? cw : "Force stun is always two clicks");
        r->why = bodyWhy[0] ? bodyWhy : g_ruleBuf[3];
        r->confirm = true;
        r->confirmWhy = g_ruleBuf[4];
        r->ia = GPSTUN_CONFIRMED;
        r->fa = secs;
        r->feature = GF_ENEMY_STUN;
        r->value = "seconds (0 = class default)";
        return true;
    }
    case EOP_INSTANT_WEAPONISE: case EOP_BERSERK_VARIANT: // v1.6: = the tab's Experimental rows (iw / ew, gpig_objact.cpp)
        r->why = !GPFeatureOk(GF_EXP_ACTIONS) ? GPFeatureWhy(GF_EXP_ACTIONS) : !ProxyCfg()->experimentalActions
                 ? "[Target] ExperimentalActions is 0 (Settings tab, user only)" : bodyWhy[0] ? bodyWhy
                 : GPObjXPending()[0] ? "another experimental action is running (jobs.cancel stops it)"
                 : (op == EOP_INSTANT_WEAPONISE && e.mode == kModeActive4C) ? "already Active (4C): the engine path skips it too (0x412712)"
                 : (op == EOP_BERSERK_VARIANT && e.type != kTypeBerserk) ? "MO_Berserk only (the fields the Microwave cook sets, 0x507A50)" : "";
        r->confirm = true;
        r->confirmWhy = "experimental action: two clicks";
        r->ia = op == EOP_INSTANT_WEAPONISE ? 2 : (val ? 3 : 2);
        return true;
    case EOP_DEVICE_POWER: { // v1.6: the generated engine entry VT61 (gamescript op 0x85 setter ctrl vt[61]), the tab's two buttons
        GPEnemyEntryView ents[16];
        const int ne = GPEnemyEntriesOf(e, ents, 16);
        int k = -1;
        for (int i = 0; i < ne && k < 0; i++) if (ents[i].kind == GPENT_VT61) k = i;
        if (k < 0) return false; // this controller has no op 0x85 setter: no row
        const GPEnemyEntryView& v = ents[k];
        const bool feat = GPFeatureOk(GF_ENEMY_STUN_MODE);
        const bool inMode = e.mode == v.mode;
        const bool powerKnown = e.sf.smRow >= 0;
        const BYTE power = powerKnown ? e.sf.power : 1;
        GPEnemyModeView mv;
        memset(&mv, 0, sizeof(mv));
        if (v.modeIdx >= 0) GPEnemyModeViewOf(e, v.modeIdx, &mv);
        r->feature = GF_ENEMY_STUN_MODE;
        if (val) { // Enable = op 0x85(1, 0): refused only for the provable no-op (power on outside the mode)
            r->why = !feat ? GPFeatureWhy(GF_ENEMY_STUN_MODE) : bodyWhy[0] ? bodyWhy
                     : (!inMode && powerKnown && power) ? "already on (power +0x109 = 1) outside that mode: nothing to switch on" : "";
            r->ia = 1;
            _snprintf_s(r->label, sizeof(r->label), _TRUNCATE, "Enable (op 0x85(1, 0); leaves %02X)", (unsigned)(v.mode & 0xFFF));
        } else { // Disable = op 0x85(0): power off + vt[8](mode)
            const char* w = !feat ? GPFeatureWhy(GF_ENEMY_STUN_MODE) : bodyWhy[0] ? bodyWhy : v.modeIdx < 0 ? "mode not registered on this controller"
                            : inMode ? (power ? "" : "already off (power +0x109 = 0)") : (mv.why ? mv.why : "");
            SCpy(g_ruleBuf[1], sizeof(g_ruleBuf[1]), w); // mv.why may point into the local mv
            r->why = g_ruleBuf[1];
            const bool conf = !inMode && mv.confirm;
            r->confirm = conf;
            if (conf) { SCpy(g_ruleBuf[2], sizeof(g_ruleBuf[2]), mv.confirmWhy ? mv.confirmWhy : "leaving the current mode has side effects"); r->confirmWhy = g_ruleBuf[2]; }
            r->ia = conf ? 2 : 0;
            _snprintf_s(r->label, sizeof(r->label), _TRUNCATE, "Disable (%02X; op 0x85(0), held until Enable)", (unsigned)(v.mode & 0xFFF));
        }
        return true;
    }
    }
    return false;
}
static void RowJson(JW* w, const ARow& r) {
    JwObj(w);
    JwKH(w, "key", r.key);
    JwKS(w, "section", r.section);
    JwKS(w, "label", r.label);
    if (r.note && r.note[0]) JwKS(w, "note", r.note);
    const bool en = !r.why || !r.why[0];
    JwKB(w, "enabled", en);
    if (!en) JwKS(w, "why", r.why);
    JwKS(w, "confirm", r.confirm ? "always" : "never");
    if (r.confirmWhy) JwKS(w, "confirmWhy", r.confirmWhy);
    JwKS(w, "value", r.value ? r.value : "none");
    if (r.feature >= 0) JwKS(w, "feature", GPFeatureName(r.feature));
    JwEnd(w);
}
// object rows: every one is two-click in v1 (the Target tab's catalog / tag confirm rules live in gpig_objact.cpp and
// are not exported yet: stricter, never looser; the TICK keeps every hard gate)
static const char* ObjFeatWhy(int f, int flow) {
    if (!GPFeatureOk(f)) return GPFeatureWhy(f);
    if (flow != 3) return "only while playing (game flow 3): close the visor / unpause";
    return "";
}
static int ObjRows(const OInfo& o, int flow, ARow* rows, int max) {
    int n = 0;
    ARow r;
#define OROW(k, lbl, f, val, opv) do { if (n < max) { memset(&r, 0, sizeof(r)); r.key = (k); r.section = "object"; r.feature = (f); \
        r.why = ObjFeatWhy((f), flow); r.confirm = true; r.confirmWhy = "object rows are two-click from the assistant (v1)"; \
        r.value = (val); r.op = (opv); SCpy(r.label, sizeof(r.label), (lbl)); rows[n++] = r; } } while (0)
    OROW(AK_RAW, "Send message (raw id)", GF_OBJ_MSGS, "message id (0x4108xxxx or low 16 bits)", OOP_SEND);
    for (int k = 0; k < 16; k++) {
        char lb[48];
        _snprintf_s(lb, sizeof(lb), _TRUNCATE, "Set d%d (now 0x%08X)", k, o.d[k]);
        OROW((DWORD)(AK_DATA + k), lb, GF_OBJ_DATA, "u32", OOP_SETDATA);
    }
    if (o.scriptOk) {
        static const char* const kAct[5] = {"Run", "Stop", "Pause", "Resume", "Restart"};
        static const int kOp[5] = {OOP_RUNPROC, OOP_STOPPROC, OOP_PAUSEPROC, OOP_RESUMEPROC, OOP_RESTARTPROC};
        for (int p = 0; p < o.nProcs && p < 256; p++)
            for (int a = 0; a < 5; a++) {
                char lb[48];
                _snprintf_s(lb, sizeof(lb), _TRUNCATE, "%s proc %d %s", kAct[a], p, o.procName[p]);
                OROW((DWORD)(AK_PROC + (p << 4) + a), lb, GF_OBJ_PROCS, a == 0 ? "args: up to 3 ints" : "none", kOp[a]);
            }
    }
    static const int kLife[] = {OOP_WAKE, OOP_SLEEP, OOP_RESTART_SCRIPT, OOP_FIRE, OOP_KILL, OOP_BROADCAST, OOP_SPAWN_CONTENTS, OOP_CLEAR_STORED};
    for (int i = 0; i < (int)(sizeof(kLife) / sizeof(kLife[0])); i++)
        OROW((DWORD)(AK_LIFE + kLife[i]), GPObjOpName(kLife[i]), GPObjOpFeature(kLife[i]), kLife[i] == OOP_BROADCAST ? "message id" : "none", kLife[i]);
    if (o.item >= 0x10000 && o.h) {
        static const int kVis[] = {OOP_BS_REMOVEBODY, OOP_BS_RESETLABEL, OOP_BS_HITPOKE, OOP_DROPLOOT};
        for (int i = 0; i < 4; i++)
            OROW((DWORD)(AK_VIS + kVis[i]), GPObjOpName(kVis[i]), GF_OBJ_VISUAL, (kVis[i] == OOP_BS_HITPOKE || kVis[i] == OOP_DROPLOOT) ? "mask" : "none", kVis[i]);
    }
#undef OROW
    return n;
}

enum { kMaxActRows = 620 }; // v9.5 object: the catalog message rows (up to ~170) come before the raw object rows
static ARow g_arows[640];
// v1.6: the Experimental section's base rule (gpig_objact.cpp DrawExperimental / XStart): job running, MO_ only, placed, not
// dead, not a spawn template; Revive also refuses a live body. The 0x21 / 0x75 hard gates stay the TICK's (XStart).
static int XFactsSEH(DWORD t, int type, bool* placed, bool* tmpl, bool* dead, bool* alive) {
    __try {
        const DWORD st = Rd(t + 0x110), it = Rd(t + 0xE8);
        *placed = Rd(t + 0xFC) == (DWORD)type && !(st & 0x80000);
        *tmpl = Rb(t + 0x144) != 0;
        *dead = (st & 2) != 0;
        *alive = false;
        if (it >= 0x10000 && !(Rw(it + 0x10) & 0x10)) { // XStart's Revive rule: a body not pending delete and without a Death task
            const DWORD h = Rd(it + 0x144), tasks = h ? Rd(h + 0x4EC) : 0, di = Rd(0x00915634); // kIdxDeathTask
            *alive = !(tasks && di < 256 && Rd(tasks + 4 * di));
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static const char* XBaseWhy(const Tgt& g, int flow, bool revive) {
    if (!GPFeatureOk(GF_EXP_ACTIONS)) return GPFeatureWhy(GF_EXP_ACTIONS);
    if (!ProxyCfg()->experimentalActions) return "[Target] ExperimentalActions is 0 (Settings tab, user only)";
    if (flow != 3) return "only while playing (game flow 3): close the visor / unpause";
    if (GPObjXPending()[0]) return "another experimental action is running (jobs.cancel stops it)";
    if (!g.mo) return "MO_ triggers only (0x21 / 0xBB / 0x75 are MO message cases)";
    bool placed = false, tmpl = false, dead = false, alive = false;
    if (!XFactsSEH(g.t, g.type, &placed, &tmpl, &dead, &alive)) return "target unreadable";
    if (!placed) return "runtime-created: once bodyless it is reaped (0x46D4C0), never respawned";
    if (dead) return "dead trigger (state bit 1): the engine drops every message";
    if (tmpl) return "spawn template: the messages would go to all its clones (0x42FC3E); use Messages";
    if (revive && alive) return "it is alive (has a body): use Respawn";
    return "";
}
// v1.6: the controller's engine-entry messages (generated kGPMEntries kind MSG): the tab sends them through its Messages path
static int EntryMsgs(const GPEnemy& e, WORD* msgs, const char** labels, int max) {
    GPEnemyEntryView ents[16];
    const int ne = GPEnemyEntriesOf(e, ents, 16);
    int n = 0;
    for (int i = 0; i < ne && n < max; i++) {
        if (ents[i].kind != GPENT_MSG) continue;
        bool dup = false;
        for (int k = 0; k < n; k++) if (msgs[k] == ents[i].msg) dup = true;
        if (dup) continue;
        msgs[n] = ents[i].msg;
        labels[n] = ents[i].label;
        n++;
    }
    return n;
}
static GPXVarView g_xvar[16]; // the "Respawn as" rows of the last entity.actions / entity.invoke (main thread)
// ---- v9.5 object begin ----
// F5 / F9 / F7 / F8: the Target tab's catalog message rows (gpig_objact.cpp GPObjActionRows: same ViewSend gates, two-click tags,
// Disable / Enable / Unload area rows) and the notes of the Sleep / RemoveBody rows. The strings of a row live in these buffers
// until the next call (ARow holds pointers; the JSON is written inside the same call).
static GPObjActRow g_oact[176];
static GPObjLifeNotes g_olife;
static bool g_olifeOk = false;
static GPObjRef ObjRefOf(const Tgt& g) {
    GPObjRef r;
    memset(&r, 0, sizeof(r));
    r.t = g.t; r.tVt = g.tVt; r.sub = g.sub; r.map = g.map; r.idx = g.idx;
    return r;
}
// section: NULL / "object" = both groups, "actions" / "messages" = that group only. *why = why no catalog row could be built.
static int ObjCatRows(const Tgt& g, const char* section, ARow* rows, int max, const char** why) {
    const bool wantA = !section || !strcmp(section, "object") || !strcmp(section, "actions");
    const bool wantM = !section || !strcmp(section, "object") || !strcmp(section, "messages");
    g_olifeOk = false;
    const int got = GPObjActionRows(ObjRefOf(g), g_oact, (int)(sizeof(g_oact) / sizeof(g_oact[0])), &g_olife, why);
    if (got > 0 || !(*why)[0]) g_olifeOk = true;
    int n = 0;
    for (int i = 0; i < got && n < max; i++) {
        const GPObjActRow& R = g_oact[i];
        if (R.group == GPOG_ACTIONS ? !wantA : !wantM) continue;
        ARow r;
        memset(&r, 0, sizeof(r));
        r.key = R.key; r.section = R.group == GPOG_ACTIONS ? "actions" : "messages"; r.feature = GF_OBJ_MSGS; r.op = OOP_SEND; r.value = "none";
        SCpy(r.label, sizeof(r.label), R.label);
        r.note = R.note; r.why = R.why; r.confirm = R.confirm; r.confirmWhy = R.confirm ? R.confirmWhy : NULL;
        rows[n++] = r;
    }
    return n;
}
// Sleep / RemoveBody rows: the F7 / F8 notes (the warning is the confirm reason; Sleep keeps its note when it is not undone)
static void ObjLifeFixups(ARow* rows, int n) {
    if (!g_olifeOk) return;
    for (int i = 0; i < n; i++) {
        ARow& r = rows[i];
        if (r.key == (DWORD)(AK_LIFE + OOP_SLEEP)) { r.note = g_olife.sleep; if (g_olife.sleepWarn) r.confirmWhy = g_olife.sleep; }
        else if (r.key == (DWORD)(AK_VIS + OOP_BS_REMOVEBODY)) { r.note = g_olife.removeShort; if (g_olife.removeWarn) r.confirmWhy = g_olife.removeLong; }
    }
}
// ---- v9.5 object end ----
static int H_EntityActions(GPRpcCall* c) {
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    const char* section = PStr(c, "section", 16);
    if (c->err) return 0;
    const int flow = GameFlowId();
    const bool locked = TgtIsLock(g); // v1.6 lock rule: rows of an unlocked target are listed, disabled with the reason
    int n = 0;
    if (g.mo && GPFeatureOk(GF_ENEMY_PANEL) && GatherEnemyFor(g) && (!section || !strcmp(section, "enemy"))) {
        const GPEnemy& e = g_esnap.sel;
        for (int op = EOP_WEAPONISE; op < EOP_COUNT && n < 380; op++) {
            if (op == EOP_SETMODE) continue;
            ARow r;
            if (op == EOP_DEVICE_POWER) { // v1.6: two rows (Disable / Enable), only on a controller with the op 0x85 setter
                for (int on = 0; on < 2 && n < 380; on++) {
                    if (!EnemyRule(e, flow, op, on, false, true, 0.0f, &r)) break;
                    r.key = AK_DEV + (DWORD)on;
                    g_arows[n++] = r;
                }
                continue;
            }
            if (!EnemyRule(e, flow, op, 1, false, true, 0.0f, &r)) continue;
            if ((op == EOP_EGG_WALK && !e.eggOk) || (op == EOP_BLENDER_LIVE && !e.blenderOk) || (op == EOP_COFFEE_ARM && !e.coffeeOk) ||
                (op == EOP_IRON_F5 && !e.ironOk) || (op == EOP_BERSERK_VARIANT && e.type != kTypeBerserk))
                continue;
            if (op == EOP_INSTANT_WEAPONISE || op == EOP_BERSERK_VARIANT) {
                r.section = "experimental";
                if (op == EOP_BERSERK_VARIANT) {
                    ARow h = r;
                    r.key = AK_EXP + XE_BERSERK_ALLY; SCpy(r.label, sizeof(r.label), "Berserk allied (experimental)");
                    h.key = AK_EXP + XE_BERSERK_HOSTILE; SCpy(h.label, sizeof(h.label), "Berserk hostile (experimental)");
                    g_arows[n++] = r;
                    if (n < 380) g_arows[n++] = h;
                    continue;
                }
                r.key = AK_EXP + XE_INSTANT;
            }
            g_arows[n++] = r;
        }
        // v1.6: the engine-entry messages of this controller (the tab's "Message NN" rows; object send path, two clicks here)
        WORD em[8];
        const char* el[8];
        const int nm = EntryMsgs(e, em, el, 8);
        for (int i = 0; i < nm && n < 380; i++) {
            ARow r;
            memset(&r, 0, sizeof(r));
            r.key = AK_EMSG + em[i]; r.section = "enemy"; r.feature = GF_OBJ_MSGS; r.op = OOP_SEND; r.value = "none";
            _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Message %02X (engine entry)", (unsigned)em[i]);
            r.note = el[i];
            r.why = ObjFeatWhy(GF_OBJ_MSGS, flow);
            r.confirm = true;
            r.confirmWhy = "object rows are two-click from the assistant (v1)";
            g_arows[n++] = r;
        }
        const char* gate = !GPFeatureOk(GF_ENEMY_MODES) ? GPFeatureWhy(GF_ENEMY_MODES) : EnemyOpsWhy(flow);
        for (int i = 0; i < e.nModes && n < 380; i++) {
            GPEnemyModeView v;
            GPEnemyModeViewOf(e, i, &v);
            ARow r;
            memset(&r, 0, sizeof(r));
            r.key = AK_MODE + (v.id & 0xFFF); r.section = "modes"; r.feature = GF_ENEMY_MODES; r.op = EOP_SETMODE; r.value = "none";
            _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Mode %02X %s%s", (unsigned)(v.id & 0xFFF), v.name, v.current ? " (current)" : "");
            r.why = gate[0] ? gate : v.why ? v.why : "";
            r.confirm = v.confirm;
            r.confirmWhy = v.confirmWhy ? v.confirmWhy : v.confirm ? "leaving the current mode has side effects" : NULL;
            if (r.why[0] && r.why != gate) { // v.why may point into the local v (whyBuf): keep a copy per row
                static char modeWhy[32][160];
                SCpy(modeWhy[i & 31], sizeof(modeWhy[0]), r.why);
                r.why = modeWhy[i & 31];
            }
            g_arows[n++] = r;
        }
    }
    // ---- v9.5 vision begin ----
    if (g.mo && n + GPVIS_NFIELDS <= 380 && (!section || !strcmp(section, "vision"))) { // rows of an unfocused / unreadable target carry the reason
        static GPVisionRowView vr[GPVIS_NFIELDS];
        static char vNote[GPVIS_NFIELDS][260], vWhy[GPVIS_NFIELDS][112];
        const int nv = GPVisionRows(g.t, g.tVt, g.sub, g.idx, flow, vr, GPVIS_NFIELDS);
        for (int i = 0; i < nv; i++) {
            ARow r;
            memset(&r, 0, sizeof(r));
            r.key = vr[i].key; r.section = "vision"; r.feature = GF_VISION; r.op = EOP_VISION; r.ia = i; r.value = vr[i].value;
            SCpy(r.label, sizeof(r.label), vr[i].label);
            SCpy(vNote[i], sizeof(vNote[i]), vr[i].note);
            r.note = vNote[i][0] ? vNote[i] : NULL;
            SCpy(vWhy[i], sizeof(vWhy[i]), vr[i].why);
            r.why = vWhy[i];
            g_arows[n++] = r;
        }
    }
    // ---- v9.5 vision end ----
    const char* catWhy = ""; // v9.5 object: why no catalog message rows could be built ("" = built)
    if ((!section || strcmp(section, "enemy")) && GPFeatureOk(GF_OBJ_PANEL) && OInfoSEH(g.t, &g_oi)) {
        n += ObjCatRows(g, section, g_arows + n, kMaxActRows - n, &catWhy); // v9.5 object (F5): the tab's Actions + Messages rows first
        const bool objAll = !section || !strcmp(section, "object"); // the raw object rows + experimental rows: section "object" / none
        const int nObj0 = n;
        if (objAll) n += ObjRows(g_oi, flow, g_arows + n, kMaxActRows - n);
        ObjLifeFixups(g_arows + nObj0, n - nObj0); // v9.5 object (F7 / F8)
        if (objAll && g.mo && n < kMaxActRows) {
            static const int kX[2] = {XE_REVIVE, XE_RESPAWN};
            for (int i = 0; i < 2; i++) {
                ARow r;
                memset(&r, 0, sizeof(r));
                r.key = AK_EXP + kX[i]; r.section = "experimental"; r.feature = GF_EXP_ACTIONS; r.value = "none";
                r.op = kX[i] == XE_REVIVE ? OOP_XREVIVE : OOP_XRESPAWN;
                SCpy(r.label, sizeof(r.label), kX[i] == XE_REVIVE ? "Revive (experimental)" : "Respawn (experimental)");
                r.note = kX[i] == XE_REVIVE ? "(waits for a dying body to go; also undoes a 0x21 despawn) clears the stored state -> 0xBB -> 0x75"
                                            : "0x21 despawn (stays gone) -> body gone -> stored 2 cleared -> 0xBB -> 0x75";
                r.why = XBaseWhy(g, flow, kX[i] == XE_REVIVE);
                r.confirm = true;
                r.confirmWhy = "experimental action: two clicks";
                g_arows[n++] = r;
            }
            // v1.6: "Respawn as <variant>" (the tab's rows: engine data only, same identity keys; the job despawns with 0x21)
            const char* base = XBaseWhy(g, flow, false);
            const int nv = ProxyCfg()->experimentalActions ? GPObjXVariantsOf(g.t, g_xvar, 16) : 0;
            for (int i = 0; i < nv && n < kMaxActRows; i++) {
                const GPXVarView& v = g_xvar[i];
                bool clash = false;
                for (int k = 0; k < nv; k++) if (k != i && g_xvar[k].key == v.key) clash = true;
                ARow r;
                memset(&r, 0, sizeof(r));
                r.key = AK_XVAR + v.key; r.section = "experimental"; r.feature = GF_EXP_ACTIONS; r.value = "none"; r.op = OOP_XRESPAWN;
                _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Respawn as %s (experimental)", v.label);
                r.note = v.note;
                r.why = base[0] ? base : v.current ? "this is the current variant" : v.why ? v.why
                        : clash ? "two variants share this key (hash clash): use the Target tab" : "";
                r.confirm = true;
                r.confirmWhy = "experimental action: two clicks";
                g_arows[n++] = r;
            }
        }
    }
    if (!locked) // v1.6 lock rule: every enabled row of an unlocked target would be refused
        for (int i = 0; i < n; i++) if (!g_arows[i].why || !g_arows[i].why[0]) g_arows[i].why = kLockRuleWhy;
    JW* w = &c->res;
    JwObj(w);
    TgtJson(w, "target", g);
    JwKB(w, "focused", locked);
    JwKS(w, "note", "keys go to entity.invoke {target, key, value?, args?, confirm?, dry_run?}; 'why' = disabled reason; "
                    "confirm always = re-call with confirm:true; every action needs the focus (focus.set first, then target {focus:true})");
    if (catWhy[0]) JwKS(w, "catalogNote", catWhy); // v9.5 object: the catalog message rows could not be built (not in a level, target gone)
    JwKey(w, "rows");
    JwArr(w);
    for (int i = 0; i < n; i++) RowJson(w, g_arows[i]);
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static bool LogicVisitor(DWORD t, void* ctx) {
    JW* w = (JW*)ctx;
    GPLLInfo ll;
    if (GPLevelLogicOf(t, &ll) && ll.tier != GPLL_NONE) {
        int ty = -1;
        GPTrigValidEx(t, &ty);
        JwObj(w); JwKH(w, "t", t); JwKI(w, "idx", ll.idx); JwKS(w, "typeName", GPTrigTypeName(ty)); JwKS(w, "tier", ll.tierName ? ll.tierName : "");
        JwKS(w, "role", ll.roleName ? ll.roleName : ""); JwKS(w, "reason", ll.reason ? ll.reason : ""); JwEnd(w);
    }
    return w->n < (3u << 20);
}
static int H_LevelLogic(GPRpcCall* c) {
    bool mapAll = false;
    if (!PBool(c, "map", false, &mapAll)) return 0;
    JW* w = &c->res;
    if (mapAll) {
        if (!PlayerFlowOk(c, false)) return 0;
        JwObj(w);
        JwKH(w, "map", Rd(kMapHash));
        JwKey(w, "entries");
        JwArr(w);
        const bool ok = WalkSEH(LogicVisitor, w) != 0;
        JwEndA(w);
        JwKB(w, "complete", ok);
        JwEnd(w);
        return 0;
    }
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    JwObj(w);
    TgtJson(w, "target", g);
    JwKey(w, "logic");
    LogicJson(w, g.t);
    JwEnd(w);
    return 0;
}

static int H_CameraGet(GPRpcCall* c) {
    WCam cam;
    if (WCamSEH(&cam) != 1) { CallError(c, E_STATE, "camera not readable now (no level / loading)"); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKV3(w, "eye", cam.eye);
    JwKV3(w, "target", cam.tgt);
    JwKV3(w, "up", cam.up);
    float f[3] = {cam.tgt[0] - cam.eye[0], cam.tgt[1] - cam.eye[1], cam.tgt[2] - cam.eye[2]};
    const float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (l > 1e-6f) for (int k = 0; k < 3; k++) f[k] /= l;
    JwKV3(w, "fwd", f);
    JwKB(w, "vpValid", cam.vpOk);
    JwKey(w, "display"); JwObj(w); JwKF(w, "w", cam.dispW); JwKF(w, "h", cam.dispH); JwEnd(w);
    JwKey(w, "bb"); JwObj(w); JwKF(w, "w", g_bbW); JwKF(w, "h", g_bbH); JwEnd(w);
    JwEnd(w);
    return 0;
}

static int H_WorldProject(GPRpcCall* c) {
    const JNode* pts = JN(&c->doc, PNode(c, "points"));
    const char* space = PStr(c, "space", 8);
    if (c->err) return 0;
    if (!pts || pts->type != JT_ARR || pts->count > 64) return BadParam(c, "points", "array of <= 64 [x,y,z]"), 0;
    const int mode = !space || !strcmp(space, "bb") ? 0 : !strcmp(space, "norm") ? 1 : !strcmp(space, "display") ? 2 : -1;
    if (mode < 0) return BadParam(c, "space", "bb | norm | display"), 0;
    WCam cam;
    if (WCamSEH(&cam) != 1 || !cam.vpOk) { CallError(c, E_STATE, "no valid world view-projection this frame (menu / cutscene / loading?)"); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKS(w, "space", mode == 0 ? "bb" : mode == 1 ? "norm" : "display");
    JwKey(w, "pts");
    JwArr(w);
    for (int q = pts->first; q >= 0; q = c->doc.n[q].next) {
        const JNode* a = &c->doc.n[q];
        float p[3] = {0, 0, 0};
        int k = 0;
        if (a->type == JT_ARR) for (int r = a->first; r >= 0 && k < 3; r = c->doc.n[r].next) if (c->doc.n[r].type == JT_NUM) p[k++] = (float)c->doc.n[r].d;
        JwObj(w);
        if (k != 3) { JwKS(w, "error", "need [x,y,z]"); JwEnd(w); continue; }
        const float* m = cam.vp;
        const float X = p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12];
        const float Y = p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13];
        const float W = p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15];
        const bool front = W > 0.05f;
        float x = front ? X / W - cam.orgX : 0.0f, y = front ? Y / W - cam.orgY : 0.0f;
        const bool on = front && x >= 0.0f && y >= 0.0f && x < cam.dispW && y < cam.dispH;
        if (mode == 0 && g_bbW > 0.0f) { x *= g_bbW / cam.dispW; y *= g_bbH / cam.dispH; }
        else if (mode == 1) { x /= cam.dispW; y /= cam.dispH; }
        if (front) { JwKF(w, "x", x); JwKF(w, "y", y); }
        JwKF(w, "depth", W);
        JwKB(w, "onScreen", on);
        JwKB(w, "behind", !front);
        JwEnd(w);
    }
    JwEndA(w);
    JwEnd(w);
    return 0;
}

static int H_SettingsGet(GPRpcCall* c) {
    const char* sect = PStr(c, "section", 24);
    if (c->err) return 0;
    JW* w = &c->res;
    JwObj(w);
    JwKey(w, "rows");
    JwArr(w);
    const int n = GPSettingsRowCount();
    for (int i = 0; i < n; i++) {
        GPSettingRow r;
        if (!GPSettingsRowGet(i, &r)) continue;
        char s8[32], k8[48];
        WideCharToMultiByte(CP_UTF8, 0, r.sect, -1, s8, sizeof(s8), NULL, NULL);
        WideCharToMultiByte(CP_UTF8, 0, r.key, -1, k8, sizeof(k8), NULL, NULL);
        if (sect && _stricmp(sect, s8)) continue;
        JwObj(w);
        JwKS(w, "section", s8); JwKS(w, "key", k8); JwKS(w, "label", r.label);
        JwKS(w, "kind", GPSettingsKindName(r.kind)); JwKS(w, "when", GPSettingsWhenName(r.when));
        JwKF(w, "value", r.value); JwKF(w, "staged", r.staged);
        if (r.hasDef) JwKF(w, "default", r.def);
        JwKF(w, "lo", r.lo); JwKF(w, "hi", r.hi);
        JwKB(w, "live", r.live);
        JwKB(w, "assistant", r.mcpWhy == NULL); // settings.set allowed for this row (review 2026-11-10: allowlist)
        if (r.mcpWhy) JwKS(w, "assistantWhy", r.mcpWhy);
        if (r.err) JwKS(w, "err", r.err);
        JwEnd(w);
    }
    JwEndA(w);
    ProxyRuntime rt;
    ProxyGetRuntime(&rt);
    JwKey(w, "runtime");
    JwObj(w);
    JwKB(w, "fovHooked", rt.fovHooked); JwKB(w, "hudHooked", rt.hudHooked); JwKB(w, "timingOn", rt.timingOn);
    JwKI(w, "hitchNow", rt.hitchNow); JwKI(w, "fpsNow", rt.fpsNow); JwKB(w, "camDist", rt.camDist); JwKF(w, "camDistNow", rt.camDistNow);
    ProxyPhys ph;
    ProxyPhysGet(&ph);
    JwKey(w, "physics"); JwArr(w);
    for (int k = 0; k < PHYS_COUNT; k++) { JwObj(w); JwKB(w, "wanted", ph.wanted[k]); JwKB(w, "installed", ph.installed[k]); JwKB(w, "acting", ph.acting[k]); if (ph.why[k] && ph.why[k][0]) JwKS(w, "why", ph.why[k]); JwEnd(w); }
    JwEndA(w);
    JwEnd(w);
    JwEnd(w);
    return 0;
}

// ============================================================================================
// ACT handlers (main thread at Present: validate + enqueue; the TICK runs them with the overlay's own gates)
// ============================================================================================
static int Refuse(GPRpcCall* c, const ARow& r, const Tgt* g) {
    if (r.feature >= 0 && !GPFeatureOk(r.feature)) {
        CallError(c, E_FEATURE, "feature '%s' is not available", GPFeatureName(r.feature));
        JW* d = DataBegin(c); JwKS(d, "feature", GPFeatureName(r.feature)); JwKS(d, "why", GPFeatureWhy(r.feature)); DataEnd(c);
        return 0;
    }
    const int flow = GameFlowId();
    const char* why = r.why ? r.why : "";
    if (strstr(why, "game flow 3") || strstr(why, "front end (flow")) {
        CallError(c, E_STATE, "%s", why);
        JW* d = DataBegin(c); JwKI(d, "flow", flow); JwKS(d, "flowName", GPFlowName(flow)); JwKS(d, "need", strstr(why, "front end") ? "FrontEnd (0x10)" : "Game (3)"); DataEnd(c);
        return 0;
    }
    CallError(c, E_REFUSED, "%s: %s", r.label, why);
    JW* d = DataBegin(c);
    JwKS(d, "why", why);
    JwKS(d, "op", r.label);
    if (g) JwKH(d, "target", g->t);
    DataEnd(c);
    return 0;
}
static int NeedConfirm(GPRpcCall* c, const ARow& r, const Tgt* g) {
    CallError(c, E_CONFIRM, "two clicks: %s", r.confirmWhy ? r.confirmWhy : r.label);
    JW* d = DataBegin(c);
    JwKS(d, "reason", r.confirmWhy ? r.confirmWhy : "two-click action");
    JwKS(d, "op", r.label);
    if (g) JwKH(d, "target", g->t);
    DataEnd(c);
    return 0;
}
static int DryResult(GPRpcCall* c, const ARow& r, const Tgt* g) {
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "dryRun", true);
    JwKS(w, "op", r.label);
    JwKH(w, "key", r.key);
    if (g) TgtJson(w, "target", *g);
    JwKB(w, "wouldQueue", true);
    JwKS(w, "confirm", r.confirm ? "always" : "never");
    if (r.confirmWhy) JwKS(w, "confirmWhy", r.confirmWhy);
    JwKS(w, "note", "the game tick re-checks every gate from live memory when it runs");
    JwEnd(w);
    return 0;
}
static bool RpcQueueRoom(GPRpcCall* c) {
    if (GPQueueRpcCount() < kMaxRpcReqs) return true;
    CallError(c, E_BUSY, "%d assistant actions are already queued for the next game tick", (int)kMaxRpcReqs);
    JW* d = DataBegin(c); JwKI(d, "retryMs", 100); DataEnd(c);
    return false;
}
static int Queued(GPRpcCall* c, bool ok, bool multiTick) {
    if (!ok) {
        CallError(c, E_REFUSED, "the executor refused the request (see log)");
        JW* d = DataBegin(c);
        JwKey(d, "log"); JwArr(d); for (int i = 0; i < c->ncap; i++) JwStr(d, c->cap[i]); JwEndA(d);
        DataEnd(c);
        return 0;
    }
    c->sx[7] = 1;
    c->sx[6] = multiTick ? 1 : 0;
    SCpy(c->stageName, sizeof(c->stageName), "tick");
    return 1; // WAIT_TICK: GPRpcClaim / GPRpcOnReqDone from the core Drain
}
static bool QueueEnemyRpc(GPRpcCall* c, const GPEnemyRef& ref, int op, int ia, float fa) {
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const bool ok = GPQueueEnemy(ref, op, ia, fa);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    return ok;
}
static bool QueueObjRpc(GPRpcCall* c, const GPObjReq& q) {
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const bool ok = GPQueueObj(q);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    return ok;
}
static bool QueueActRpc(GPRpcCall* c, int action, int a0, int a1) {
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const bool ok = GPQueue(action, a0, a1);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    return ok;
}

static int ReqFillSEH(const Tgt& g, GPObjReq* q, int proc) { // body / handler / script captured now (the TICK re-checks)
    __try {
        q->ref.t = g.t; q->ref.tVt = g.tVt; q->ref.sub = g.sub; q->ref.map = g.map; q->ref.idx = g.idx;
        q->item = Rd(g.t + 0xE8);
        q->h = q->item >= 0x10000 ? Rd(q->item + 0x144) : 0;
        q->s = Rd(g.t + 0x98);
        if (proc >= 0) {
            if (!q->s || Rd(q->s) != kScriptVt || proc >= Rb(q->s + 0x150)) return 0;
            const DWORD pe = Rd(q->s + 0x120) + 0x14 * (DWORD)proc;
            for (int k = 0; k < 12; k++) { q->name[k] = (char)Rb(pe + 2 + (DWORD)k); if (!q->name[k]) break; } // raw: the TICK compares bytes
            q->name[12] = 0;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ---- v9.5 object begin ----
// keys 0xF0000..0xFFFFF: the Target tab's catalog message rows and the parent (area) rows. The row is rebuilt from live memory by the
// tab's own code (GPObjActionRowOf): block reason, two-click rule (a row that needs no confirm runs on the first call, exactly like its
// button), target (the trigger itself, or the slot-7 parent with via = the focus). The TICK keeps every hard gate.
static int InvokeObjCat(GPRpcCall* c, const Tgt& g, DWORD key, bool conf, bool dry) {
    static GPObjActRow R;
    const char* why = "";
    if (!GPObjActionRowOf(ObjRefOf(g), key, &R, &why)) {
        if (strstr(why, "game flow") || strstr(why, "front end (flow")) CallError(c, E_STATE, "%s", why);
        else CallError(c, E_TARGET, "key 0x%X: %s", (unsigned)key, why[0] ? why : "not a row of this trigger");
        return 0;
    }
    ARow r;
    memset(&r, 0, sizeof(r));
    r.key = key; r.section = R.group == GPOG_ACTIONS ? "actions" : "messages"; r.feature = GF_OBJ_MSGS; r.op = OOP_SEND; r.value = "none";
    SCpy(r.label, sizeof(r.label), R.label);
    r.why = R.why; r.confirm = R.confirm; r.confirmWhy = R.confirm ? R.confirmWhy : NULL;
    if (r.why[0]) return Refuse(c, r, &g);
    if (r.confirm && !conf) return NeedConfirm(c, r, &g);
    if (dry) return DryResult(c, r, &g);
    GPObjReq q;
    memset(&q, 0, sizeof(q));
    q.ref = R.target; q.op = OOP_SEND; q.a = R.msg;
    q.flags = (R.confirm ? GPOQ_CONFIRMED : 0) | (R.raw ? GPOQ_RAW : 0);
    q.via = R.toParent ? g.t : 0; // the Focus rule: a parent request is issued from the focused child
    if (!RpcQueueRoom(c)) return 0;
    return Queued(c, QueueObjRpc(c, q), false);
}
// ---- v9.5 object end ----

// The generic invoke behind entity.invoke and its aliases. key = entity.actions row key.
// v1.6: the lock rule first (also for dry_run): every action acts on the shared lock only, as in the Target tab.
static int InvokeKey(GPRpcCall* c, const Tgt& g, DWORD key, bool haveValue, DWORD value, const int* args, int nArgs) {
    if (!LockRule(c, g)) return 0;
    const bool conf = Confirmed(c), dry = DryRun(c);
    const int flow = GameFlowId();
    ARow r;
    memset(&r, 0, sizeof(r));
    // ---- enemy: EOP_* / experimental enemy ops / modes / device power (v1.6) ----
    const bool enemyKey = (key >= 1 && key < (DWORD)EOP_COUNT && key != (DWORD)EOP_SETMODE) || (key >= AK_MODE && key < AK_MODE + 0x1000) ||
                          key == AK_EXP + XE_INSTANT || key == AK_EXP + XE_BERSERK_ALLY || key == AK_EXP + XE_BERSERK_HOSTILE ||
                          key == AK_DEV || key == AK_DEV + 1;
    if (enemyKey) {
        if (!g.mo) { CallError(c, E_TARGET, "enemy ops need an MO_ trigger"); return 0; }
        if (!GPFeatureOk(GF_ENEMY_PANEL)) { r.feature = GF_ENEMY_PANEL; r.why = GPFeatureWhy(GF_ENEMY_PANEL); return Refuse(c, r, &g); }
        if (!GatherEnemyFor(g)) { CallError(c, E_TARGET, "enemy not readable: %s", g_esnap.why[0] ? g_esnap.why : "?"); return 0; }
        const GPEnemy& e = g_esnap.sel;
        if (key >= AK_MODE && key < AK_MODE + 0x1000) {
            int found = -1;
            GPEnemyModeView v;
            for (int i = 0; i < e.nModes && found < 0; i++) if ((e.modes[i].id & 0xFFF) == (key & 0xFFF)) { found = i; GPEnemyModeViewOf(e, i, &v); }
            if (found < 0) { CallError(c, E_TARGET, "mode %03X is not registered on this controller", (unsigned)(key & 0xFFF)); return 0; }
            r.key = key; r.section = "modes"; r.feature = GF_ENEMY_MODES; r.op = EOP_SETMODE;
            _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Mode %02X %s", (unsigned)(v.id & 0xFFF), v.name);
            const char* gate = !GPFeatureOk(GF_ENEMY_MODES) ? GPFeatureWhy(GF_ENEMY_MODES) : EnemyOpsWhy(flow);
            r.why = gate[0] ? gate : v.why ? v.why : "";
            r.confirm = v.confirm;
            r.confirmWhy = v.confirmWhy ? v.confirmWhy : v.confirm ? "leaving the current mode has side effects" : NULL;
            if (r.why[0]) return Refuse(c, r, &g);
            if (r.confirm && !conf) return NeedConfirm(c, r, &g);
            if (dry) return DryResult(c, r, &g);
            if (!RpcQueueRoom(c)) return 0;
            return Queued(c, QueueEnemyRpc(c, e.ref, EOP_SETMODE, (int)v.id, v.confirm ? 1.0f : 0.0f), false);
        }
        int op = (int)key, val = haveValue ? (int)value : 1;
        if (key == AK_EXP + XE_INSTANT) op = EOP_INSTANT_WEAPONISE;
        else if (key == AK_EXP + XE_BERSERK_ALLY) { op = EOP_BERSERK_VARIANT; val = 1; }
        else if (key == AK_EXP + XE_BERSERK_HOSTILE) { op = EOP_BERSERK_VARIANT; val = 0; }
        else if (key == AK_DEV || key == AK_DEV + 1) { op = EOP_DEVICE_POWER; val = (int)(key - AK_DEV); }
        bool sticky = false, blind = true;
        double secs = 0.0;
        if (!PBool(c, "sticky", false, &sticky) || !PBool(c, "blind", true, &blind) || !PNum(c, "seconds", 0.0, 60.0, 0.0, &secs)) return 0;
        if (op == EOP_HOLD && !haveValue) val = 1;
        if (!EnemyRule(e, flow, op, val, sticky, blind, (float)secs, &r)) {
            if (op == EOP_DEVICE_POWER) { CallError(c, E_TARGET, "this controller has no op 0x85 power setter (no Disable / Enable rows)"); return 0; }
            if (op == EOP_FORCE_STUN) { CallError(c, E_TARGET, "this controller has no Stunned mode in the generated tables (no Force stun row)"); return 0; } // v9.5 fix
            CallError(c, E_PARAMS, "unknown enemy op");
            return 0;
        }
        r.key = key;
        if (r.why && r.why[0]) return Refuse(c, r, &g);
        if (r.confirm && !conf) return NeedConfirm(c, r, &g);
        if (dry) return DryResult(c, r, &g);
        if (!RpcQueueRoom(c)) return 0;
        return Queued(c, QueueEnemyRpc(c, e.ref, op, r.ia, r.fa), op == EOP_DORMANT);
    }
    // ---- object rows ----
    if (!GPFeatureOk(GF_OBJ_PANEL)) { r.feature = GF_OBJ_PANEL; r.why = GPFeatureWhy(GF_OBJ_PANEL); SCpy(r.label, sizeof(r.label), "object"); return Refuse(c, r, &g); }
    if (key >= (DWORD)GPOK_MSG && key < (DWORD)GPOK_END) return InvokeObjCat(c, g, key, conf, dry); // v9.5 object (F5 / F9)
    GPObjReq q;
    memset(&q, 0, sizeof(q));
    int proc = -1, op = 0;
    const char* baseWhy = NULL; // v1.6: experimental rows: the tab's base rule (XBaseWhy)
    r.key = key; r.section = "object"; r.confirm = true; r.confirmWhy = "object rows are two-click from the assistant (v1)";
    if (key == AK_RAW) {
        if (!haveValue) return BadParam(c, "value", "message id"), 0;
        op = OOP_SEND;
        q.a = value <= 0xFFFF ? (kMsgBase | value) : value;
        q.flags = GPOQ_RAW;
        _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Send 0x%08X", q.a);
    } else if (key >= AK_EMSG && key < AK_EMSG + 0x1000) { // v1.6: one of this controller's engine-entry messages
        if (!g.mo || !GPFeatureOk(GF_ENEMY_PANEL) || !GatherEnemyFor(g)) { CallError(c, E_TARGET, "engine-entry messages need a readable MO_ enemy"); return 0; }
        WORD em[8];
        const char* el[8];
        const int nm = EntryMsgs(g_esnap.sel, em, el, 8);
        bool hit = false;
        for (int i = 0; i < nm; i++) if (em[i] == (WORD)(key - AK_EMSG)) hit = true;
        if (!hit) { CallError(c, E_TARGET, "message %03X is not an engine entry of this controller (see entity.actions)", (unsigned)(key - AK_EMSG)); return 0; }
        op = OOP_SEND;
        q.a = kMsgBase | (key - AK_EMSG); // a catalog row (not raw), like the tab's Messages / engine-entry button
        _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Message %02X (engine entry)", (unsigned)(key - AK_EMSG));
    } else if (key >= AK_DATA && key < AK_DATA + 16) {
        if (!haveValue) return BadParam(c, "value", "u32"), 0;
        op = OOP_SETDATA; q.a = key - AK_DATA; q.b = value;
        _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Set d%u = 0x%08X", q.a, value);
    } else if (key >= AK_PROC && key < AK_PROC + 0x10000 && (key & 0xF) <= 4) {
        static const int kOp[5] = {OOP_RUNPROC, OOP_STOPPROC, OOP_PAUSEPROC, OOP_RESUMEPROC, OOP_RESTARTPROC};
        proc = (int)((key - AK_PROC) >> 4);
        op = kOp[key & 0xF];
        q.a = (DWORD)proc;
        for (int k = 0; k < 3 && k < nArgs; k++) q.args[k] = args[k];
        _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "%s proc %d", GPObjOpName(op), proc);
    } else if (key > AK_LIFE && key < AK_LIFE + OOP_COUNT) {
        op = (int)(key - AK_LIFE);
        const bool lifeOk = op == OOP_WAKE || op == OOP_SLEEP || op == OOP_RESTART_SCRIPT || op == OOP_FIRE || op == OOP_KILL ||
                            op == OOP_BROADCAST || op == OOP_SPAWN_CONTENTS || op == OOP_CLEAR_STORED;
        if (!lifeOk)
            return BadParam(c, "key", "a lifecycle key from entity.actions"), 0;
        if (op == OOP_BROADCAST) { if (!haveValue) return BadParam(c, "value", "message id"), 0; q.a = value <= 0xFFFF ? (kMsgBase | value) : value; }
        SCpy(r.label, sizeof(r.label), GPObjOpName(op));
    } else if (key > AK_VIS && key < AK_VIS + OOP_COUNT) {
        op = (int)(key - AK_VIS);
        if (op != OOP_BS_REMOVEBODY && op != OOP_BS_RESETLABEL && op != OOP_BS_HITPOKE && op != OOP_DROPLOOT) return BadParam(c, "key", "a visual key from entity.actions"), 0;
        if (op == OOP_BS_HITPOKE || op == OOP_DROPLOOT) q.a = haveValue ? value : 0;
        SCpy(r.label, sizeof(r.label), GPObjOpName(op));
    } else if (key == AK_EXP + XE_REVIVE || key == AK_EXP + XE_RESPAWN) {
        if (!g.mo) { CallError(c, E_TARGET, "Revive / Respawn need a placed MO_ trigger"); return 0; }
        op = key == AK_EXP + XE_REVIVE ? OOP_XREVIVE : OOP_XRESPAWN;
        q.a = GPXV_NONE;
        r.confirmWhy = "experimental action: two clicks";
        SCpy(r.label, sizeof(r.label), GPObjOpName(op));
        baseWhy = XBaseWhy(g, flow, op == OOP_XREVIVE);
    } else if (key >= AK_XVAR && key < AK_XVAR + 0x10000) { // v1.6: Respawn as <variant> (the tab's row; the job despawns with 0x21)
        if (!g.mo) { CallError(c, E_TARGET, "Respawn as a variant needs a placed MO_ trigger"); return 0; }
        op = OOP_XRESPAWN;
        r.confirmWhy = "experimental action: two clicks";
        baseWhy = XBaseWhy(g, flow, false);
        if (!baseWhy[0]) {
            const int nv = GPObjXVariantsOf(g.t, g_xvar, 16);
            int hit = -1, hits = 0;
            for (int i = 0; i < nv; i++) if (g_xvar[i].key == (WORD)(key - AK_XVAR)) { hit = i; hits++; }
            if (!hits) { CallError(c, E_TARGET, "no such variant now (entity.actions lists the current ones)"); return 0; }
            if (hits > 1) { CallError(c, E_TARGET, "two variants share this key (hash clash): use the Target tab"); return 0; }
            const GPXVarView& v = g_xvar[hit];
            _snprintf_s(r.label, sizeof(r.label), _TRUNCATE, "Respawn as %s", v.label);
            baseWhy = v.current ? "this is the current variant" : v.why ? v.why : "";
            q.a = (DWORD)v.kind; q.b = v.val; q.args[0] = v.arg0; q.args[1] = (int)v.arg1; // = gpig_objact.cpp QueueX
            strncpy_s(q.name, sizeof(q.name), v.label, _TRUNCATE);
        } else {
            SCpy(r.label, sizeof(r.label), "Respawn as a variant");
        }
    } else {
        return BadParam(c, "key", "a row key from entity.actions"), 0;
    }
    r.feature = GPObjOpFeature(op);
    r.op = op;
    r.why = ObjFeatWhy(r.feature, flow);
    if (!r.why[0] && baseWhy && baseWhy[0]) { r.why = baseWhy; r.feature = -1; }
    if (op == OOP_SLEEP || op == OOP_BS_REMOVEBODY) { // v9.5 object (F7 / F8): the row's warning is the confirm reason
        static GPObjLifeNotes ln;
        if (GPObjLifeNotesOf(ObjRefOf(g), &ln)) {
            if (op == OOP_SLEEP && ln.sleepWarn) r.confirmWhy = ln.sleep;
            if (op == OOP_BS_REMOVEBODY && ln.removeWarn) r.confirmWhy = ln.removeLong;
        }
    }
    if (r.why[0]) return Refuse(c, r, &g);
    if (!conf) return NeedConfirm(c, r, &g);
    if (dry) return DryResult(c, r, &g);
    if (!ReqFillSEH(g, &q, proc)) { CallError(c, E_TARGET, proc >= 0 ? "no script object or no such proc (asleep? Wake first)" : "target unreadable"); return 0; }
    q.op = op;
    q.flags |= GPOQ_CONFIRMED;
    if (!RpcQueueRoom(c)) return 0;
    return Queued(c, QueueObjRpc(c, q), op == OOP_XREVIVE || op == OOP_XRESPAWN);
}

static int ArgsOf(GPRpcCall* c, int* args) {
    const JNode* a = JN(&c->doc, PNode(c, "args"));
    int n = 0;
    if (a && a->type == JT_ARR)
        for (int q = a->first; q >= 0 && n < 3; q = c->doc.n[q].next)
            if (c->doc.n[q].type == JT_NUM && c->doc.n[q].isInt) args[n++] = (int)c->doc.n[q].i;
    return n;
}
// ---- v9.5 vision begin ----
// entity.invoke keys 0xC0000 range (value = metres), 0xC0001 yaw / 0xC0002 pitch half-angle (value = degrees), 0xC0003 reset to authored: the
// Target tab's Vision rows (gpig_vision.cpp). The value is a plain number here (the generic path reads an address). The TICK re-derives every fact.
static int InvokeVision(GPRpcCall* c, const Tgt& g, DWORD key) {
    if (!LockRule(c, g)) return 0;
    const int field = (int)(key - (DWORD)GPVIS_KEY);
    if (field < 0 || field >= GPVIS_NFIELDS) return BadParam(c, "key", "0xC0000 range, 0xC0001 yaw, 0xC0002 pitch, 0xC0003 reset"), 0;
    if (!g.mo) { CallError(c, E_TARGET, "vision rows need an MO_ trigger"); return 0; }
    double v = 0.0;
    if (field != GPVIS_RESET) {
        if (!PHas(c, "value")) return BadParam(c, "value", field == GPVIS_RANGE ? "metres 0..1000" : "degrees 0..360"), 0;
        if (!PNum(c, "value", -1e9, 1e9, 0.0, &v)) return 0;
        const char* bad = GPVisionCheckValue(field, (float)v);
        if (bad) return BadParam(c, "value", bad), 0;
    }
    ARow r;
    memset(&r, 0, sizeof(r));
    r.key = key; r.section = "vision"; r.feature = GF_VISION; r.op = EOP_VISION; r.ia = field; r.fa = (float)v;
    GPVisionRowView rows[GPVIS_NFIELDS];
    GPVisionRows(g.t, g.tVt, g.sub, g.idx, GameFlowId(), rows, GPVIS_NFIELDS);
    SCpy(r.label, sizeof(r.label), rows[field].label);
    r.why = rows[field].why;
    if (r.why[0]) return Refuse(c, r, &g);
    if (DryRun(c)) return DryResult(c, r, &g);
    GPEnemyRef ref;
    memset(&ref, 0, sizeof(ref));
    ref.t = g.t; ref.tVt = g.tVt; ref.sub = g.sub; ref.idx = g.idx;
    if (!RpcQueueRoom(c)) return 0;
    return Queued(c, QueueEnemyRpc(c, ref, EOP_VISION, field, (float)v), false);
}
// ---- v9.5 vision end ----

static int H_EntityInvoke(GPRpcCall* c) {
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    DWORD key = 0, value = 0;
    if (!PAddr(c, "key", true, 0, &key)) return 0;
    if (key >= (DWORD)GPVIS_KEY && key < (DWORD)GPVIS_KEY + 0x10000) return InvokeVision(c, g, key); // v9.5
    const bool hv = PHas(c, "value");
    if (hv && !PAddr(c, "value", false, 0, &value)) return 0;
    int args[3] = {0, 0, 0};
    const int na = ArgsOf(c, args);
    return InvokeKey(c, g, key, hv, value, args, na);
}
static int H_EntityMessage(GPRpcCall* c) {
    Tgt g;
    DWORD msg = 0;
    if (!ResolveTarget(c, &g) || !PAddr(c, "msg", true, 0, &msg)) return 0;
    return InvokeKey(c, g, AK_RAW, true, msg, NULL, 0);
}
static int H_EntityMode(GPRpcCall* c) {
    Tgt g;
    DWORD mode = 0;
    if (!ResolveTarget(c, &g) || !PAddr(c, "mode", true, 0, &mode)) return 0;
    return InvokeKey(c, g, AK_MODE + (mode & 0xFFF), false, 0, NULL, 0);
}
static int H_EnemyOp(GPRpcCall* c) {
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    const char* op = PStr(c, "op", 24);
    if (c->err) return 0;
    if (!op) return BadParam(c, "op", "enemy op name"), 0;
    struct N { const char* n; DWORD key; int val; };
    // v1.6: the v9.3c Target-tab names are aliases (saberlize = weaponise, freeze / unfreeze = hold / release: "release" here
    // is Unfreeze AI, not the focus Release = focus.clear); device_off / device_on = the op 0x85 Disable / Enable rows
    static const N kN[] = {{"weaponise", EOP_WEAPONISE, 0}, {"saberlize", EOP_WEAPONISE, 0}, {"dormant", EOP_DORMANT, 0},
                           {"hold", EOP_HOLD, 1}, {"freeze", EOP_HOLD, 1}, {"release", EOP_HOLD, 0}, {"unfreeze", EOP_HOLD, 0},
                           {"ally", EOP_ALLY, 0}, {"unally", EOP_UNALLY, 0}, {"kill", EOP_KILL, 0}, {"clear_stored", KEY_CLEAR_STORED, 0},
                           {"stun", EOP_STUN, 0}, {"unstun", EOP_UNSTUN, 0}, {"force_stun", EOP_FORCE_STUN, 0}, {"device_off", AK_DEV, 0}, {"device_on", AK_DEV + 1, 0},
                           {"instant_weaponise", AK_EXP + XE_INSTANT, 0},
                           {"berserk_allied", AK_EXP + XE_BERSERK_ALLY, 1}, {"berserk_hostile", AK_EXP + XE_BERSERK_HOSTILE, 0},
                           {"egg_walk", EOP_EGG_WALK, -1}, {"blender_live", EOP_BLENDER_LIVE, -1}, {"coffee_arm", EOP_COFFEE_ARM, -1},
                           {"iron_f5", EOP_IRON_F5, -1}};
    for (size_t i = 0; i < sizeof(kN) / sizeof(kN[0]); i++) {
        if (_stricmp(op, kN[i].n) && !(kN[i].key < (DWORD)EOP_COUNT && !_stricmp(op, GPEnemyOpName((int)kN[i].key)))) continue;
        DWORD value = kN[i].val < 0 ? 0 : (DWORD)kN[i].val;
        bool hv = kN[i].val >= 0;
        if (kN[i].val < 0 || kN[i].key == EOP_HOLD) {
            if (PHas(c, "value")) { if (!PAddr(c, "value", false, 0, &value)) return 0; hv = true; }
            else if (kN[i].val < 0) return BadParam(c, "value", "the field value (see entity.actions)"), 0;
        }
        return InvokeKey(c, g, kN[i].key, hv, value, NULL, 0);
    }
    return BadParam(c, "op", "weaponise|saberlize|dormant|hold|freeze|release|unfreeze|ally|unally|kill|clear_stored|stun|unstun|force_stun|"
                             "device_off|device_on|instant_weaponise|berserk_allied|berserk_hostile|egg_walk|blender_live|coffee_arm|iron_f5"), 0;
}

static int NiceLockSEH(DWORD t, bool mo, char* out, size_t cap) {
    __try {
        out[0] = 0;
        const char* n = mo ? GPEnemyNiceName(t) : NULL;
        if (n) strncpy_s(out, cap, n, _TRUNCATE);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int H_LockSet(GPRpcCall* c) {
    Tgt g;
    if (!ResolveTarget(c, &g)) return 0;
    if (DryRun(c)) { ARow r; memset(&r, 0, sizeof(r)); SCpy(r.label, sizeof(r.label), "focus"); r.feature = GF_PANEL_TRIG; return DryResult(c, r, &g); }
    char nice[64];
    NiceLockSEH(g.t, g.mo, nice, sizeof(nice));
    if (!GPLockSet(g.t, nice[0] ? nice : NULL)) { CallError(c, E_REFUSED, "focus refused (see log)"); return 0; }
    GPConfirmKeep(0); // v1.6: = the Target tab's list press (lock + disarm any "Really?" armed for another trigger)
    GPLock lk;
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "focused", GPLockGet(&lk));
    if (lk.t) LockJson(w, &lk);
    JwEnd(w);
    return 0;
}
static int H_LockClear(GPRpcCall* c) { // v1.6: = the Target tab's Release (GPLockClear also cancels the jobs on that trigger)
    GPLock lk;
    const bool had = GPLockGet(&lk);
    const int jobs = had ? GPLockClear("[MCP] focus.clear") : 0;
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "wasFocused", had);
    JwKI(w, "jobsCancelled", jobs);
    JwEnd(w);
    return 0;
}

static int H_PlayerAction(GPRpcCall* c) {
    const char* op = PStr(c, "op", 24);
    long long value = 0, who = 0;
    bool on = true, commit = false;
    if (c->err) return 0;
    if (!op) return BadParam(c, "op", "player op"), 0;
    if (!PInt(c, "value", 0, 999, 0, &value) || !PInt(c, "who", 0, 1, 0, &who) || !PBool(c, "on", true, &on) || !PBool(c, "commit", false, &commit)) return 0;
    const bool dry = DryRun(c);
    struct P { const char* n; int action; int feat; };
    static const P kP[] = {{"hp_refill", ACT_HP_REFILL, GF_HEALTH}, {"hp_set", ACT_HP_SET, GF_HEALTH}, {"lives_set", ACT_LIVES_SET, GF_LIVES},
                           {"give_gadgets", ACT_GIVE_GADGETS, GF_GIVE}, {"give_upgrades", ACT_GIVE_UPGRADES, GF_GIVE},
                           {"refill_ammo", ACT_REFILL_AMMO, GF_GIVE}, {"level_select_open", ACT_LEVELSELECT, GF_LEVELSELECT},
                           {"god", -1, GF_GOD}, {"inf_lives", -2, GF_LIVES}};
    for (size_t i = 0; i < sizeof(kP) / sizeof(kP[0]); i++) {
        if (strcmp(op, kP[i].n)) continue;
        ARow r;
        memset(&r, 0, sizeof(r));
        SCpy(r.label, sizeof(r.label), op);
        r.feature = kP[i].feat;
        r.why = "";
        const int flow = GameFlowId();
        if (kP[i].action == ACT_LEVELSELECT) { if (flow != 0x10) r.why = "only in the front end (flow 0x10, main menu)"; }
        else if (kP[i].action > 0 && flow != 3) r.why = "only while playing (game flow 3)";
        if (!GPFeatureOk(r.feature) || r.why[0]) return Refuse(c, r, NULL);
        if (dry) return DryResult(c, r, NULL);
        if (kP[i].action == -1 || kP[i].action == -2) { // the overlay's own toggles (main thread, Interlocked; the TICK applies them)
            volatile LONG* f = kP[i].action == -1 ? &g_godMode : &g_infLives;
            InterlockedExchange(f, on ? 1 : 0);
            GPLogNow("%s %s (assistant)", kP[i].action == -1 ? "god mode" : "infinite lives", on ? "ON" : "OFF"); // GPLogV tags [MCP] #id
            JW* w = &c->res;
            JwObj(w); JwKS(w, "outcome", "done"); JwKB(w, "on", on); JwEnd(w);
            return 0;
        }
        if (!RpcQueueRoom(c)) return 0;
        int a0 = 0, a1 = 0;
        switch (kP[i].action) {
        case ACT_HP_REFILL: a0 = (int)who; break;
        case ACT_HP_SET: a0 = (int)who; a1 = (int)value; break;
        case ACT_LIVES_SET: a0 = (int)value; break;
        case ACT_GIVE_GADGETS: case ACT_GIVE_UPGRADES: case ACT_REFILL_AMMO: a0 = commit ? 1 : 0; break;
        }
        return Queued(c, QueueActRpc(c, kP[i].action, a0, a1), false);
    }
    return BadParam(c, "op", "hp_refill|hp_set|lives_set|god|inf_lives|give_gadgets|give_upgrades|refill_ammo|level_select_open"), 0;
}

// v1.6: the Target tab's lock-row Jump to / Force: the target must be the focus (no auto-focus any more; focus.set first), Force
// is offered only after Jump to found no safe floor (15 s) and is always two clicks (gpig_player.cpp GPPlayerJumpRequest).
static int H_JumpTo(GPRpcCall* c) {
    Tgt g;
    bool force = false;
    if (!ResolveTarget(c, &g) || !PBool(c, "force", false, &force)) return 0;
    if (!LockRule(c, g)) return 0;
    const bool conf = Confirmed(c);
    ARow r;
    memset(&r, 0, sizeof(r));
    SCpy(r.label, sizeof(r.label), force ? "jump (forced)" : "jump");
    r.feature = GF_JUMPTO;
    r.confirmWhy = force ? "Force (no floor) is always two clicks: 1 m above the target, also inside a level exit / killzone"
                         : "an exit / killzone at the landing spot is reported by the tick (confirm_required) and needs confirm:true";
    if (!GPFeatureOk(GF_JUMPTO)) return Refuse(c, r, &g);
    if (force && !conf) return NeedConfirm(c, r, &g);
    if (DryRun(c)) return DryResult(c, r, &g);
    GPLock lk;
    if (!GPLockGet(&lk) || lk.t != g.t) { CallError(c, E_TARGET, "target: the focus changed"); return 0; }
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const char* why = GPPlayerJumpRequest(force ? GPJ_FORCE : GPJ_TARGET, &lk, conf);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    if (why) { CallError(c, E_REFUSED, "%s", why); return 0; }
    return Queued(c, true, false);
}
static int H_JumpUndo(GPRpcCall* c) {
    if (DryRun(c)) { ARow r; memset(&r, 0, sizeof(r)); SCpy(r.label, sizeof(r.label), "undo jump"); r.feature = GF_JUMPTO; return DryResult(c, r, NULL); }
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const char* why = GPPlayerJumpRequest(GPJ_UNDO, NULL, Confirmed(c));
    InterlockedExchange(&g_rpcEnqueueId, 0);
    if (why) { CallError(c, E_REFUSED, "%s", why); return 0; }
    return Queued(c, true, false);
}
static int H_Noclip(GPRpcCall* c) {
    int want = 0;
    if (PHas(c, "on")) { bool on = false; if (!PBool(c, "on", false, &on)) return 0; want = on ? 1 : 2; }
    if (DryRun(c)) { ARow r; memset(&r, 0, sizeof(r)); SCpy(r.label, sizeof(r.label), "noclip"); r.feature = GF_NOCLIP; return DryResult(c, r, NULL); }
    InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const char* why = GPPlayerNoclipRequest(want);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    if (why) { CallError(c, E_REFUSED, "%s", why); return 0; }
    return Queued(c, true, false);
}

// Drive RDV (gpig_rdv.cpp GPRdvRequest): the Player tab's Drive RDV / Leave RDV button with its gates. The tick attaches or
// leaves (the drive of this feature or the game's own RDV) and verifies over the next ticks (outcome "started"; the result
// lines are action events). dry_run = gates + status + what a leave acts on.
static int H_RdvDrive(GPRpcCall* c) {
    int want = 0;
    bool keep = false;
    if (PHas(c, "on")) { bool on = false; if (!PBool(c, "on", false, &on)) return 0; want = on ? 1 : 2; }
    if (!PBool(c, "keep_on_death", false, &keep)) return 0;
    const bool dry = DryRun(c);
    if (!dry) InterlockedExchange(&g_rpcEnqueueId, (LONG)c->serial);
    const char* why = GPRdvRequest(want, keep, dry);
    InterlockedExchange(&g_rpcEnqueueId, 0);
    const char* st = "";
    const char* msg = "";
    GPRdvStatus(&st, &msg);
    const char* rdv = GPRdvLeaveTarget();
    if (why) { CallError(c, E_REFUSED, "%s", why); JW* d = DataBegin(c); JwKS(d, "state", st); JwKS(d, "status", msg); JwKS(d, "rdv", rdv); DataEnd(c); return 0; }
    if (dry) { JW* w = &c->res; JwObj(w); JwKB(w, "dryRun", true); JwKB(w, "wouldQueue", true); JwKS(w, "state", st); JwKS(w, "status", msg); JwKS(w, "rdv", rdv); JwEnd(w); return 0; }
    return Queued(c, true, false);
}

// Missiles on foot (gpig_missile.cpp): the assistant holds the missile key. on:true = held (painting starts or continues in
// the next ticks), on:false = released (the next tick fires at the locks; released = there is a hold to release). A
// hold ends without firing 5 s after the last on:true, with the kill switch or the Player tab's Cancel. The lock / fire
// lines follow as action events. Answered at once with the state; dry_run = the gate verdict.
// The missile sound graft (gpig_sndgraft.cpp): state, the speech node and headers, the source of the samples.
static void SoundGraftJson(JW* w) {
    GPSndGraftView g;
    GPSndGraftGet(&g);
    JwObj(w);
    JwKS(w, "state", g.state);
    JwKB(w, "installed", g.installed);
    JwKB(w, "want", g.want);
    JwKB(w, "sigsOk", g.sigsOk);
    JwKH(w, "node", g.node);
    JwKH(w, "curHdr", g.curHdr);
    JwKH(w, "origHdr", g.origHdr);
    JwKH(w, "newHdr", g.newHdr);
    JwKH(w, "origSize", g.origSize);
    JwKH(w, "newSize", g.newSize);
    JwKI(w, "rows", g.rows);
    JwKI(w, "builds", g.builds);
    JwKS(w, "srcState", g.srcState);
    char src[48] = "";
    if (g.srcBank) _snprintf_s(src, sizeof(src), _TRUNCATE, "File_COM 0x%08X", g.srcBank);
    JwKS(w, "src", src);
    JwKI(w, "sfx", g.sfx);
    JwKI(w, "elements", g.elements);
    JwKI(w, "waves", g.waves);
    JwKH(w, "bytes", g.bytes);
    JwKH(w, "buf", g.buf);
    JwKH(w, "bufBytes", g.bufBytes);
    JwKS(w, "why", g.why);
    JwEnd(w);
}
// sound.banks: the audio bank manager's list in lookup order (the engine plays an sfx from the first node in state 4 whose
// header holds it), plus the graft. Reads only.
static int H_SoundBanks(GPRpcCall* c) {
    GPSndBankRow rows[32];
    DWORD bm = 0;
    int enabled = 0, active = 0;
    const int n = GPSndBanks(rows, 32, &bm, &enabled, &active);
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "readable", n >= 0);
    JwKH(w, "bm", bm);
    JwKI(w, "enabled", enabled);
    JwKI(w, "active", active);
    JwKey(w, "nodes"); JwArr(w);
    for (int i = 0; i < n && i < 32; i++) {
        const GPSndBankRow& r = rows[i];
        JwObj(w);
        JwKI(w, "order", i);
        JwKH(w, "node", r.node);
        JwKH(w, "bank", r.bank);
        JwKH(w, "slot", r.slot);
        JwKI(w, "state", (long long)r.state);
        JwKH(w, "base", r.base);
        JwKH(w, "header", r.hdr);
        JwKH(w, "headerSize", r.hdrSize);
        JwKH(w, "dataSize", r.dataSize);
        JwKI(w, "sfx", r.sfx);
        JwKI(w, "voices", r.voices);
        JwKF(w, "gain", r.gain);
        JwKB(w, "graft", r.graft);
        JwEnd(w);
    }
    JwEndA(w);
    JwKey(w, "graft"); SoundGraftJson(w);
    JwEnd(w);
    return 0;
}
static void MissileStateJson(JW* w, const GPMissileView& v) {
    JwKS(w, "state", v.state);
    JwKI(w, "locks", v.locks);
    JwKI(w, "maxLocks", v.maxLocks);
    JwKI(w, "ammo", v.ammo);
    JwKB(w, "mcpHold", v.mcpHold);
    JwKS(w, "why", v.why);
    JwKS(w, "status", v.last);
}
static int H_MissilesHold(GPRpcCall* c) {
    bool on = false;
    if (!PBool(c, "on", false, &on)) return 0;
    if (!PHas(c, "on")) return BadParam(c, "on", "boolean"), 0;
    const bool dry = DryRun(c);
    bool holding = false;
    const char* why = GPMissileHold(on, dry, &holding);
    GPMissileView v;
    GPMissileGetView(&v);
    if (why) { CallError(c, E_REFUSED, "%s", why); JW* d = DataBegin(c); MissileStateJson(d, v); DataEnd(c); return 0; }
    JW* w = &c->res;
    JwObj(w);
    const bool painting = strcmp(v.state, "painting") == 0;
    if (dry) {
        JwKB(w, "dryRun", true);
        if (on) JwKB(w, "wouldHold", true);
        else JwKB(w, "wouldRelease", holding);
    } else {
        JwKS(w, "outcome", "done");
        if (!on) JwKB(w, "released", holding);
        char t[200];
        if (on) _snprintf_s(t, sizeof(t), _TRUNCATE, "missile key held: the next game ticks lock on along the aim (call again within 5 s to "
                                                     "keep holding; without a call the locks drop and nothing fires)");
        else if (!holding) _snprintf_s(t, sizeof(t), _TRUNCATE, "no assistant hold to release: nothing fires");
        else if (painting && v.locks > 0)
            _snprintf_s(t, sizeof(t), _TRUNCATE, "missile key released: the next game tick fires %d missile%s at the locks (watch the action events)",
                        v.locks, v.locks == 1 ? "" : "s");
        else if (painting) _snprintf_s(t, sizeof(t), _TRUNCATE, "missile key released without a lock: nothing fires");
        else _snprintf_s(t, sizeof(t), _TRUNCATE, "missile key released (state %s): no new volley", v.state);
        JwKS(w, "text", t);
    }
    MissileStateJson(w, v);
    JwEnd(w);
    return 0;
}
static int H_MissilesState(GPRpcCall* c) {
    GPMissileView v;
    GPMissileGetView(&v);
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "available", v.sigsOk);
    MissileStateJson(w, v);
    JwKS(w, "key", v.keyName);
    JwKB(w, "lockAny", v.lockAny);
    JwKI(w, "ammoMax", v.ammoMax);
    JwKey(w, "lockList"); JwArr(w);
    for (int i = 0; i < v.locks && i < 8; i++) {
        JwObj(w);
        JwKH(w, "handle", v.lock[i].handle);
        JwKH(w, "item", v.lock[i].item);
        JwKS(w, "name", v.lock[i].name);
        JwKB(w, "enemy", v.lock[i].enemy);
        JwKS(w, "verdict", GPMissileLockVerdict(i));
        JwKey(w, "pos"); JwArr(w); for (int k = 0; k < 3; k++) JwF(w, v.lock[i].pos[k]); JwEndA(w);
        JwEnd(w);
    }
    JwEndA(w);
    {
        float left = 0.0f;
        int watched = 0, tracked = 0, deflected = 0, released = 0, expired = 0;
        const bool ok = GPMissileDeflectStats(&left, &watched, &tracked, &deflected, &released, &expired);
        JwKey(w, "deflect"); JwObj(w);
        JwKB(w, "available", ok);
        JwKF(w, "windowLeft", left);
        JwKI(w, "watched", watched);
        JwKI(w, "tracked", tracked);
        JwKI(w, "deflected", deflected);
        JwKI(w, "released", released);
        JwKI(w, "expired", expired);
        JwEnd(w);
    }
    {
        GPMissileSoundView s;
        const bool ok = GPMissileSoundGet(&s);
        JwKey(w, "sounds"); JwObj(w);
        JwKB(w, "available", ok);
        JwKS(w, "mode", s.mode == GPMSND_GRAFT ? "graft" : s.mode == GPMSND_STANDIN ? "standin" : "off");
        JwKI(w, "rdvBank", s.rdvBank);
        JwKB(w, "graftActive", s.graftActive);
        JwKB(w, "standins", s.standins);
        JwKH(w, "lock", s.lock);
        JwKH(w, "fire", s.fire);
        JwKH(w, "boom", s.boom);
        JwKH(w, "flight", s.flight);
        JwKI(w, "scriptsSet", s.scriptsSet);
        JwKI(w, "scriptsFound", s.scriptsFound);
        JwKey(w, "graft"); SoundGraftJson(w);
        JwEnd(w);
    }
    JwKey(w, "launcher"); JwObj(w);
    JwKH(w, "ptr", v.launcher);
    JwKI(w, "index", v.launcherIdx);
    JwKH(w, "mode", v.lMode);
    JwKH(w, "prevMode", v.lPrevMode);
    JwKH(w, "item", v.lItem);
    JwKH(w, "joint", v.lJoint);
    JwKI(w, "state658", v.s658);
    JwKI(w, "ammoMirror67C", v.s67C);
    JwKF(w, "cooldown698", v.cooldown);
    JwKI(w, "count720", v.s720);
    JwKI(w, "targets754", v.s754);
    JwKB(w, "owned", v.owned);
    JwEnd(w);
    JwKey(w, "goggle"); JwObj(w);
    JwKH(w, "ptr", v.goggle);
    JwKH(w, "mode", v.gMode);
    JwKH(w, "item", v.gItem);
    JwEnd(w);
    JwKI(w, "firstActiveGadget", v.firstActive);
    JwEnd(w);
    return 0;
}

static int H_SettingsSet(GPRpcCall* c) {
    const char* sect = PStr(c, "section", 24);
    const char* key = PStr(c, "key", 40);
    double v = 0.0;
    if (c->err) return 0;
    if (!sect || !key) return BadParam(c, !sect ? "section" : "key", "string"), 0;
    if (!PNum(c, "value", -1e12, 1e12, 0.0, &v)) return 0;
    wchar_t ws[32], wk[48];
    if (!MultiByteToWideChar(CP_UTF8, 0, sect, -1, ws, 32)) ws[0] = 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, key, -1, wk, 48)) wk[0] = 0;
    // review 2026-11-10: only rows on the gpig_settings.cpp assistant allowlist (tuning: FOV / HUD / timing / physics fixes /
    // camera distance / jump + noclip numbers / highlight). User-only: [MCP], [Debug] (the audit log), [Levels] Log,
    // [Target] ExperimentalActions, JumpConfirmDanger, the noclip exit / killzone blocks, BlockInput, keys, text, colours.
    // The refusal is the same for dry_run.
    const int nRows = GPSettingsRowCount();
    bool found = false;
    for (int i = 0; i < nRows && !found; i++) {
        GPSettingRow r;
        if (!GPSettingsRowGet(i, &r) || _wcsicmp(r.sect, ws) || _wcsicmp(r.key, wk)) continue;
        found = true;
        if (r.mcpWhy) {
            char s8[32], k8[48];
            Printable(s8, sizeof(s8), sect, 24);
            Printable(k8, sizeof(k8), key, 40);
            CallError(c, E_REFUSED, "[%s] %s: %s", s8, k8, r.mcpWhy);
            JW* d = DataBegin(c); JwKS(d, "why", r.mcpWhy); JwKS(d, "row", "Settings tab, user only"); DataEnd(c);
            return 0;
        }
    }
    if (!found) { CallError(c, E_PARAMS, "no such option (see settings.get)"); return 0; }
    if (DryRun(c)) { JW* w = &c->res; JwObj(w); JwKB(w, "dryRun", true); JwKS(w, "note", "allowed row; applied live, never saved"); JwEnd(w); return 0; }
    const char* err = GPSettingsSetLive(ws, wk, v);
    if (err) { CallError(c, E_REFUSED, "%s", err); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKS(w, "outcome", "applied (live, not saved to gforce_fix.ini)");
    JwKF(w, "value", v);
    JwEnd(w);
    return 0;
}

static int H_JobsCancel(GPRpcCall* c) {
    const bool a = GPEnemyCancelPending(0, "the assistant (jobs.cancel)");
    const bool b = GPObjXCancel(0, "the assistant (jobs.cancel)");
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "dormantCancelled", a);
    JwKB(w, "experimentalCancelled", b);
    JwEnd(w);
    return 0;
}

static int H_Toast(GPRpcCall* c) {
    const char* text = PStr(c, "text", 120);
    const char* kind = PStr(c, "kind", 8);
    if (c->err) return 0;
    if (!text) return BadParam(c, "text", "string <= 120 chars"), 0;
    char t[128];
    Printable(t, sizeof(t), text, 120);
    const int k = kind && !strcmp(kind, "good") ? GPTOAST_GOOD : kind && !strcmp(kind, "bad") ? GPTOAST_BAD : GPTOAST_INFO;
    GPToast(k, "[MCP] %s", t);
    JW* w = &c->res;
    JwObj(w);
    JwKS(w, "outcome", "shown");
    JwEnd(w);
    return 0;
}

// ---- v9.5 spmcp begin ----
// ============================================================================================
// Spawner (v9.5 spmcp): spawn.list (READ), spawn.create / spawn.despawn / spawn.putback (ACT). The master switch [Spawn] Enabled is
// the user's (settings.set refuses the [Spawn] rows). Every engine write stays in gpig_spawn.cpp's TICK step: the handlers validate
// with the overlay's own gates (GPSpawnRequest / GPSpawnRecordOp, dry_run = GPSpawnCheck) and queue; the TICK claims the call
// (GPRpcClaim) before its first step, so a call that timed out, was cancelled or hit a kill switch never runs later.
// ============================================================================================
static const char* const kSpPlaceName[SPPL_COUNT] = {"crosshair", "focus", "front"};       // = SPPL_* order
static const char* const kSpLookName[3] = {"default", "dormant", "saberlized"};             // = SPLOOK_* order
static const char* const kSpVarKind[5] = {"default", "placed", "slot", "berserk", "charid"}; // = SPVAR_* order

// false = refused with disabled_by_user (also for dry_run): the user's master switch decides, never the assistant
static bool SpawnMaster(GPRpcCall* c) {
    if (ProxyCfg()->spawnEnabled) return true;
    CallError(c, E_DISABLED, "the spawner is switched off in the overlay ([Spawn] Enabled = 0): the user turns it on in Settings > Spawn > Enabled");
    JW* d = DataBegin(c);
    JwKS(d, "row", "[Spawn] Enabled");
    JwKS(d, "why", "the master switch of every spawner action; spawn.list works with it off");
    DataEnd(c);
    return false;
}

// The class of a `class` parameter: the generated name ("MO_Mouse"), the name without "MO_", the class's msc_chrctr name, or the
// type-table index. false = -32602 filled.
static bool SpawnClassParam(GPRpcCall* c, int* cls) {
    const JNode* x = JN(&c->doc, PNode(c, "class"));
    if (!x) return BadParam(c, "class", "class name (spawn.list classes[].name, e.g. MO_Mouse) or type-table index");
    const int n = GPSpawnClassCount();
    int hit = -1, hits = 0;
    char s2[48] = "";
    const char* s = "";
    const bool byIdx = x->type == JT_NUM && x->isInt;
    if (!byIdx) {
        if (x->type != JT_STR || x->sLen > 47) return BadParam(c, "class", "class name (string <= 47 chars) or type-table index");
        s = JS(&c->doc, x);
        SCpy(s2, sizeof(s2), !_strnicmp(s, "MO_", 3) ? s + 3 : s);
    }
    for (int i = 0; i < n; i++) {
        GPSpawnClassView v;
        if (!GPSpawnClassGet(i, &v)) continue;
        bool m;
        if (byIdx) m = x->i == v.typeIdx;
        else m = !_stricmp(s, v.name) || !_stricmp(s2, v.name + (!_strnicmp(v.name, "MO_", 3) ? 3 : 0)) || (v.nice[0] && !_stricmp(s, v.nice));
        if (m) { if (hit != i) hits++; hit = i; }
    }
    if (hits != 1) {
        CallError(c, E_PARAMS, hits ? "parameter 'class': ambiguous (%d classes match)" : "parameter 'class': no such class", hits);
        JW* d = DataBegin(c);
        JwKS(d, "param", "class");
        JwKS(d, "expected", "a name from spawn.list classes[].name, or the type-table index");
        DataEnd(c);
        return false;
    }
    *cls = hit;
    return true;
}

// The variant parameter: integer index or label (spawn.list variants[]); default 0 = the class default. false = -32602 filled.
static bool SpawnVariantParam(GPRpcCall* c, int cls, int* variant, GPSpawnVariantView* vv) {
    GPSpawnVariantView vars[16];
    const int nv = GPSpawnVariantsOf(cls, vars, 16);
    *variant = 0;
    if (nv < 1) { CallError(c, E_INTERNAL, "the class has no variant list"); return false; }
    const JNode* x = JN(&c->doc, PNode(c, "variant"));
    if (x) {
        int hit = -1;
        if (x->type == JT_NUM && x->isInt) hit = (x->i >= 0 && x->i < nv) ? (int)x->i : -1;
        else if (x->type == JT_STR) {
            const char* s = JS(&c->doc, x);
            for (int i = 0; i < nv; i++) if (!_stricmp(s, vars[i].label)) hit = i;
        } else return BadParam(c, "variant", "variant label or index (spawn.list variants[])");
        if (hit < 0) {
            CallError(c, E_PARAMS, "parameter 'variant': no such variant of this class");
            JW* d = DataBegin(c);
            JwKS(d, "param", "variant");
            JwKey(d, "expected"); JwArr(d); for (int i = 0; i < nv; i++) JwStr(d, vars[i].label); JwEndA(d);
            DataEnd(c);
            return false;
        }
        *variant = hit;
    }
    *vv = vars[*variant];
    return true;
}

// A refusal text of the spawner gates -> the error code the assistant can act on
static int SpawnRefuse(GPRpcCall* c, const char* why, const char* op) {
    int code = E_REFUSED;
    if (strstr(why, "switched off")) code = E_DISABLED;
    else if (strstr(why, "only while playing") || strstr(why, "level changed")) code = E_STATE;
    else if (strstr(why, "another spawner job")) code = E_BUSY;
    else if (strstr(why, "'next to the focus'") || strstr(why, "no focus")) code = E_TARGET;
    char t[300];
    Printable(t, sizeof(t), why, 290);
    CallError(c, code, "%s: %s", op, t);
    JW* d = DataBegin(c);
    JwKS(d, "why", t);
    JwKS(d, "op", op);
    if (code == E_BUSY) JwKI(d, "retryMs", 200);
    if (code == E_STATE) { const int flow = GameFlowId(); JwKI(d, "flow", flow); JwKS(d, "flowName", GPFlowName(flow)); JwKS(d, "need", "Game (3)"); }
    if (code == E_TARGET) JwKS(d, "fix", "focus.set a target, or use placement crosshair / front");
    if (code == E_DISABLED) JwKS(d, "row", "[Spawn] Enabled");
    DataEnd(c);
    return 0;
}
static int SpawnNeedConfirm(GPRpcCall* c, const char* reason, const char* op) {
    char t[500];
    Printable(t, sizeof(t), reason, 490);
    CallError(c, E_CONFIRM, "two clicks: %.200s", t);
    JW* d = DataBegin(c);
    JwKS(d, "reason", t);
    JwKS(d, "op", op);
    DataEnd(c);
    return 0;
}

static void SpawnClassJson(JW* w, const GPSpawnClassView& v, bool on, bool withVariants) {
    JwObj(w);
    JwKS(w, "name", v.name);
    if (v.nice[0]) JwKS(w, "nice", v.nice);
    JwKI(w, "typeIdx", v.typeIdx);
    JwKH(w, "sub", v.sub);
    JwKS(w, "verdict", v.verdictName ? v.verdictName : "?");
    JwKS(w, "gate", v.gate ? v.gate : "ok");
    JwKS(w, "why", v.why ? v.why : "");
    JwKB(w, "experimental", v.experimental);
    JwKB(w, "needsSquad", v.needsSquad);
    if (v.squadSub) JwKH(w, "squadSub", v.squadSub);
    if (v.live) {
        JwKB(w, "inLevel", v.inLevel);
        JwKI(w, "placedHere", v.placedHere);
        if (v.squadSub) JwKB(w, "squadAvail", v.squadAvail);
    }
    JwKey(w, "blocked");
    if (v.blocked) JwStr(w, v.blocked); else JwNull(w);
    JwKB(w, "spawnable", on && !v.blocked);
    if (withVariants) {
        GPSpawnVariantView vars[16];
        const int nv = GPSpawnVariantsOf(v.cls, vars, 16);
        JwKey(w, "variants");
        JwArr(w);
        for (int i = 0; i < nv; i++) {
            JwObj(w);
            JwKI(w, "idx", vars[i].idx);
            JwKS(w, "label", vars[i].label);
            JwKS(w, "kind", (vars[i].kind >= 0 && vars[i].kind < 5) ? kSpVarKind[vars[i].kind] : "?");
            JwKS(w, "note", vars[i].note);
            if (vars[i].kind == SPVAR_PLACED) JwKI(w, "srcIdx", vars[i].srcIdx);
            JwEnd(w);
        }
        JwEndA(w);
    }
    JwEnd(w);
}

static int H_SpawnList(GPRpcCall* c) {
    int onlyCls = -1;
    const bool haveCls = PHas(c, "class");
    if (haveCls && !SpawnClassParam(c, &onlyCls)) return 0;
    bool variants = haveCls, records = true;
    if (!PBool(c, "variants", haveCls, &variants) || !PBool(c, "records", true, &records)) return 0;
    GPSpawnStateView sv;
    GPSpawnStateGet(&sv);
    const int flow = GameFlowId();
    const char* variantsNote = NULL;
    if (variants && flow != 3 && flow != 4) { variants = false; variantsNote = "variants are listed in a level only (they read the live triggers)"; } // the variant lists walk the live trigger list
    const ProxyConfig* pc = ProxyCfg();
    JW* w = &c->res;
    JwObj(w);
    JwKB(w, "enabled", sv.on);
    JwKS(w, "enabledWhy", sv.on ? "" : "the user's master switch [Spawn] Enabled is 0 (Settings > Spawn); spawn.create / despawn / putback are refused until it is turned on");
    JwKS(w, "status", sv.status);
    JwKB(w, "fault", sv.fault);
    JwKB(w, "verdictsTrusted", sv.trusted);
    JwKI(w, "flow", flow);
    JwKS(w, "flowName", GPFlowName(flow));
    JwKB(w, "inLevel", flow == 3 || flow == 4);
    JwKey(w, "features");
    JwObj(w);
    static const struct { const char* n; int f; } kF[] = {{"core", GF_SPAWN}, {"clone", GF_SPAWN_CLONE}, {"squad", GF_SPAWN_SQUAD}, {"aim", GF_SPAWN_AIM}, {"placed", GF_SPAWN_PLACED}};
    for (size_t i = 0; i < sizeof(kF) / sizeof(kF[0]); i++) {
        JwKey(w, kF[i].n);
        JwObj(w);
        const bool ok = GPFeatureOk(kF[i].f);
        JwKB(w, "ok", ok);
        if (!ok) JwKS(w, "why", GPFeatureWhy(kF[i].f));
        JwEnd(w);
    }
    JwEnd(w);
    JwKey(w, "settings");
    JwObj(w);
    JwKS(w, "placement", pc->spawnPlacement < SPPL_COUNT ? kSpPlaceName[pc->spawnPlacement] : "crosshair");
    JwKI(w, "maxAlive", sv.maxAlive);
    JwKB(w, "keepWhenAreaUnloads", pc->spawnKeepZone != 0);
    JwEnd(w);
    JwKI(w, "alive", sv.alive);
    if (variantsNote) JwKS(w, "variantsNote", variantsNote);
    JwKB(w, "jobRunning", sv.jobActive);
    if (sv.job[0]) JwKS(w, "job", sv.job);
    if (sv.last[0]) {
        JwKey(w, "last");
        JwObj(w);
        JwKS(w, "text", sv.last);
        JwKS(w, "kind", sv.lastKind >= 3 ? "bad" : sv.lastKind == 2 ? "warn" : sv.lastKind == 1 ? "good" : "info");
        JwEnd(w);
    }
    JwKey(w, "classes");
    JwArr(w);
    const int nc = GPSpawnClassCount();
    for (int i = 0; i < nc; i++) {
        if (haveCls && i != onlyCls) continue;
        GPSpawnClassView v;
        if (GPSpawnClassGet(i, &v)) SpawnClassJson(w, v, sv.on && GPFeatureOk(GF_SPAWN), variants);
    }
    JwEndA(w);
    JwKey(w, "squads");
    JwArr(w);
    static GPSpawnSquadView sq[16];
    const int nsq = GPSpawnSquads(sq, 16);
    for (int i = 0; i < nsq; i++) {
        JwObj(w);
        JwKI(w, "idx", sq[i].idx);
        JwKS(w, "name", sq[i].name);
        JwKH(w, "sub", sq[i].sub);
        JwKB(w, "awake", sq[i].awake);
        JwEnd(w);
    }
    JwEndA(w);
    if (records) {
        static GPSpawnRecView rv[64];
        const int nr = GPSpawnList(rv, 64);
        JwKI(w, "recordsMax", 64);
        JwKey(w, "records");
        JwArr(w);
        for (int i = 0; i < nr; i++) {
            const GPSpawnRecView& r = rv[i];
            JwObj(w);
            JwKI(w, "record", r.serial);
            JwKS(w, "kind", r.kindText);
            JwKS(w, "undo", r.placed ? "spawn.putback" : "spawn.despawn");
            JwKS(w, "class", r.cls);
            JwKS(w, "name", r.name);
            JwKH(w, "t", r.t);
            JwKey(w, "fp"); JwObj(w); JwKH(w, "vt", r.tVt); JwKH(w, "sub", r.sub); JwKI(w, "idx", r.idx); JwKH(w, "map", r.map); JwEnd(w);
            JwKI(w, "idx", r.idx);
            if (r.srcIdx) JwKI(w, "srcIdx", r.srcIdx);
            JwKB(w, "live", r.live);
            JwKB(w, "gone", r.gone);
            if (r.gone) JwKS(w, "goneWhy", r.goneWhy); else JwKS(w, "state", r.state);
            JwKB(w, "busy", r.busy);
            JwKey(w, "dist");
            if (r.live && r.dist >= 0.0f && Fin(r.dist)) JwF(w, r.dist); else JwNull(w);
            JwEnd(w);
        }
        JwEndA(w);
    }
    JwEnd(w);
    return 0;
}

static int H_SpawnCreate(GPRpcCall* c) {
    if (!SpawnMaster(c)) return 0;
    int cls = -1, variant = 0;
    if (!SpawnClassParam(c, &cls)) return 0;
    GPSpawnVariantView vv;
    if (!SpawnVariantParam(c, cls, &variant, &vv)) return 0;
    GPSpawnReq rq;
    memset(&rq, 0, sizeof(rq));
    rq.cls = cls; rq.variant = variant; rq.placement = -1; rq.look = SPLOOK_DEFAULT; rq.squadIdx = -1;
    const char* ps = PStr(c, "placement", 12);
    const char* lk = PStr(c, "look", 12);
    if (c->err) return 0;
    if (ps) { rq.placement = -1; for (int i = 0; i < SPPL_COUNT; i++) if (!_stricmp(ps, kSpPlaceName[i])) rq.placement = i; if (rq.placement < 0) return BadParam(c, "placement", "crosshair | focus | front"), 0; }
    if (lk) { rq.look = -1; for (int i = 0; i < 3; i++) if (!_stricmp(lk, kSpLookName[i])) rq.look = i; if (rq.look < 0) return BadParam(c, "look", "default | dormant | saberlized"), 0; }
    if (!PBool(c, "allied", false, &rq.allied) || !PBool(c, "hold", false, &rq.hold) || !PBool(c, "keep_zone", false, &rq.keepZone)) return 0;
    const JNode* sn = JN(&c->doc, PNode(c, "squad"));
    if (sn) {
        if (sn->type == JT_STR) {
            const char* s = JS(&c->doc, sn);
            if (!_stricmp(s, "auto")) rq.squadIdx = -1;
            else if (!_stricmp(s, "none")) rq.squadIdx = -2;
            else return BadParam(c, "squad", "auto | none | a squad's #idx (spawn.list squads[])"), 0;
        } else if (sn->type == JT_NUM && sn->isInt && sn->i >= 1 && sn->i <= 0xFFFF) rq.squadIdx = (int)sn->i;
        else return BadParam(c, "squad", "auto | none | a squad's #idx (spawn.list squads[])"), 0;
    }
    const bool conf = Confirmed(c), dry = DryRun(c);
    rq.confirm = conf;
    char text[420];
    InterlockedExchange(&g_rpcEnqueueId, dry ? 0 : (LONG)c->serial); // SpQueue stamps the request with this call's serial
    const int po = dry ? GPSpawnCheck(rq, text, sizeof(text)) : GPSpawnRequest(rq, text, sizeof(text));
    InterlockedExchange(&g_rpcEnqueueId, 0);
    GPSpawnClassView cv;
    char op[80];
    _snprintf_s(op, sizeof(op), _TRUNCATE, "spawn %s", GPSpawnClassGet(cls, &cv) ? cv.name : "?");
    if (po == SPO_REFUSED) return SpawnRefuse(c, text, op);
    if (po == SPO_ARMED) return SpawnNeedConfirm(c, text, op);
    if (dry) {
        JW* w = &c->res;
        JwObj(w);
        JwKB(w, "dryRun", true);
        JwKS(w, "op", op);
        JwKB(w, "wouldQueue", true);
        JwKey(w, "variant"); JwObj(w); JwKI(w, "idx", vv.idx); JwKS(w, "label", vv.label); JwEnd(w);
        JwKS(w, "placement", rq.placement >= 0 ? kSpPlaceName[rq.placement] : "default ([Spawn] Placement)");
        JwKS(w, "confirm", conf ? "given" : "not needed");
        JwKS(w, "note", "the game tick re-checks every gate when it runs, and a level exit / killzone at the spot asks for confirm:true");
        JwEnd(w);
        return 0;
    }
    return Queued(c, true, false);
}

// spawn.despawn (want = GPSPR_SPAWNED) and spawn.putback (GPSPR_PLACED): one record, by id or by the Focus
static int SpawnRecordCall(GPRpcCall* c, int want) {
    const char* op = want == GPSPR_PLACED ? "put back" : "despawn";
    if (!SpawnMaster(c)) return 0;
    const bool hasRec = PHas(c, "record"), hasTgt = PHas(c, "target");
    if (hasRec == hasTgt) return BadParam(c, hasRec ? "target" : "record", "exactly one of record (spawn.list records[].record) or target {focus:true}"), 0;
    DWORD serial = 0;
    if (hasRec) {
        long long v = 0;
        if (!PInt(c, "record", 1, 0x7FFFFFFF, 0, &v)) return 0;
        serial = (DWORD)v;
    } else {
        Tgt g;
        if (!ResolveTarget(c, &g) || !LockRule(c, g)) return 0; // the Focus rule: a target form must be the focus
        serial = GPSpawnRecordOf(g.t);
        if (!serial) {
            CallError(c, E_TARGET, "target: the focus is not a spawner record (spawn.list records[] has the live ones)");
            JW* d = DataBegin(c); JwKS(d, "why", "the focused trigger has no live spawner record"); JwKH(d, "target", g.t); DataEnd(c);
            return 0;
        }
    }
    const bool conf = Confirmed(c), dry = DryRun(c);
    char text[300];
    InterlockedExchange(&g_rpcEnqueueId, dry ? 0 : (LONG)c->serial);
    const int po = GPSpawnRecordOp(serial, want, conf, dry, text, sizeof(text));
    InterlockedExchange(&g_rpcEnqueueId, 0);
    char opn[48];
    _snprintf_s(opn, sizeof(opn), _TRUNCATE, "%s sp#%u", op, (unsigned)serial);
    if (po == SPO_REFUSED) return SpawnRefuse(c, text, opn);
    if (po == SPO_ARMED) return SpawnNeedConfirm(c, text, opn);
    if (dry) {
        JW* w = &c->res;
        JwObj(w);
        JwKB(w, "dryRun", true);
        JwKS(w, "op", opn);
        JwKI(w, "record", serial);
        JwKB(w, "wouldQueue", true);
        JwKS(w, "confirm", conf ? "given" : "not needed");
        JwKS(w, "note", "the game tick re-checks the gates when it runs; the op then goes on over several ticks (spawner events)");
        JwEnd(w);
        return 0;
    }
    return Queued(c, true, true);
}
static int H_SpawnDespawn(GPRpcCall* c) { return SpawnRecordCall(c, GPSPR_SPAWNED); }
static int H_SpawnPutback(GPRpcCall* c) { return SpawnRecordCall(c, GPSPR_PLACED); }

// spawner events (gpig_spawn.cpp): kind "spawner"; "spawned" also fills the "record" object of the claimed call that ran the spawn
void GPRpcOnSpawnEvent(const char* what, DWORD rec, const char* cls, DWORD t, WORD idx, const float* pos, const char* text) {
    if (!g_inited || GetCurrentThreadId() != g_mainTid) return;
    char wh[16], tx[96], cn[48], ps[88] = "", src[24] = "";
    EscInto(wh, sizeof(wh), what ? what : "", 12);
    EscInto(tx, sizeof(tx), text ? text : "", 72);
    EscInto(cn, sizeof(cn), cls ? cls : "", 40);
    const bool spawned = what && !strcmp(what, "spawned");
    if (rec && pos && Fin(pos[0]) && Fin(pos[1]) && Fin(pos[2])) {
        char a[3][24];
        for (int k = 0; k < 3; k++) {
            _snprintf_s(a[k], sizeof(a[k]), _TRUNCATE, "%.2f", pos[k]);
            for (char* q = a[k]; *q; q++) if (*q == ',') *q = '.'; // never a locale comma
        }
        _snprintf_s(ps, sizeof(ps), _TRUNCATE, ",\"pos\":[%s,%s,%s]", a[0], a[1], a[2]);
    }
    if (spawned) _snprintf_s(src, sizeof(src), _TRUNCATE, ",\"src\":\"%s\"", GPRpcCurrentId() ? "mcp" : "ui");
    if (rec) Ev("spawner", ",\"what\":\"%s\",\"rec\":%u,\"class\":\"%s\",\"t\":\"0x%08X\",\"idx\":%u%s%s,\"text\":\"%s\"", wh, (unsigned)rec, cn, (unsigned)t, (unsigned)idx, ps, src, tx);
    else Ev("spawner", ",\"what\":\"%s\",\"text\":\"%s\"", wh, tx);
    if (spawned && rec && g_cur && !g_cur->spawn[0]) { // the claimed call (TICK step of spawn.create): the record is part of its result
        JW rw;
        JwInit(&rw, 1024);
        JwObj(&rw);
        JwKI(&rw, "rec", rec);
        JwKS(&rw, "class", cls ? cls : "");
        Tgt g;
        if (t && TgtReadSEH(t, &g) == 1) TgtJson(&rw, "target", g);
        if (pos && Fin(pos[0]) && Fin(pos[1]) && Fin(pos[2])) JwKV3(&rw, "pos", pos);
        JwKS(&rw, "how", text ? text : "");
        JwEnd(&rw);
        if (!rw.oom && rw.p && rw.n < sizeof(g_cur->spawn)) memcpy(g_cur->spawn, rw.p, rw.n + 1);
        JwFree(&rw);
    }
}

// ---- v9.5 spmcp end ----

// ---- mem.write (main thread at Present = the FRAME point; RawWrite re-checked right before the write) ----
static int WriteSEH(DWORD a, const BYTE* b, DWORD n) {
    __try {
        memcpy((void*)a, b, n);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static void HexOf(const BYTE* b, DWORD n, char* out, size_t cap) {
    static const char hx[] = "0123456789ABCDEF";
    size_t k = 0;
    for (DWORD i = 0; i < n && k + 4 < cap; i++) { out[k++] = hx[b[i] >> 4]; out[k++] = hx[b[i] & 15]; out[k++] = ' '; }
    out[k ? k - 1 : 0] = 0;
}
static int H_MemWrite(GPRpcCall* c) {
    DWORD addr = 0;
    bool allowCode = false;
    if (!PAddr(c, "addr", true, 0, &addr) || !PBool(c, "allow_code", false, &allowCode)) return 0;
    const char* hex = PStr(c, "hex", 800);
    const char* as = PStr(c, "as", 4);
    if (c->err) return 0;
    if (!g_rawWrite) { CallError(c, E_DISABLED, "[MCP] RawWrite is 0"); JW* d = DataBegin(c); JwKS(d, "row", "[MCP] RawWrite"); DataEnd(c); return 0; }
    if (!Confirmed(c)) { ARow r; memset(&r, 0, sizeof(r)); SCpy(r.label, sizeof(r.label), "mem.write"); r.confirmWhy = "raw memory writes always need confirm:true"; return NeedConfirm(c, r, NULL); }
    BYTE buf[256];
    DWORD n = 0;
    if (hex) {
        for (const char* s = hex; *s;) {
            while (*s == ' ') s++;
            if (!*s) break;
            if (n >= 256 || !s[1]) return BadParam(c, "hex", "<= 256 bytes of hex"), 0;
            char t[3] = {s[0], s[1], 0};
            char* e = NULL;
            const unsigned long v = strtoul(t, &e, 16);
            if (!e || *e) return BadParam(c, "hex", "hex bytes"), 0;
            buf[n++] = (BYTE)v;
            s += 2;
        }
    } else if (PHas(c, "value")) {
        const JNode* x = JN(&c->doc, PNode(c, "value"));
        if (!x || x->type != JT_NUM) return BadParam(c, "value", "number"), 0;
        const char* a = as ? as : "u32";
        if (!strcmp(a, "f32")) { const float f = (float)x->d; memcpy(buf, &f, 4); n = 4; }
        else {
            if (!x->isInt) return BadParam(c, "value", "integer for as u8/u16/u32/i32"), 0;
            const DWORD v = (DWORD)x->i;
            n = !strcmp(a, "u8") ? 1 : !strcmp(a, "u16") ? 2 : 4;
            memcpy(buf, &v, n);
        }
    }
    if (!n) return BadParam(c, "hex", "hex bytes or value"), 0;
    if (addr < 0x10000 || addr + n < addr) { CallError(c, E_MEMFAULT, "0x%08X + %u is outside user memory", addr, n); return 0; }
    // ---- refusals, all before anything is written: our own module (would bypass every gate), other images, unmapped /
    // guard / no-access pages, GForce.exe code / read-only data or any read-only page without allow_code. Every region of
    // the range is checked (review 2026-11-10: the old code looked at the first page only).
    HMODULE self = NULL, exe = GetModuleHandleW(NULL);
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&g_inited, &self); // any address inside this DLL
    const DWORD wr = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const DWORD ex = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    bool code = false, readOnly = false, exec = false;
    for (DWORD a = addr; a < addr + n;) {
        MEMORY_BASIC_INFORMATION mi;
        if (!VirtualQuery((const void*)a, &mi, sizeof(mi)) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
            CallError(c, E_MEMFAULT, "0x%08X is not committed / is a guard page", a);
            JW* d = DataBegin(c); JwKH(d, "addr", a); JwKI(d, "len", n); DataEnd(c);
            return 0;
        }
        if (mi.Type == MEM_IMAGE && (HMODULE)mi.AllocationBase != exe) {
            CallError(c, E_REFUSED, "0x%08X is inside %s: refused", a, (HMODULE)mi.AllocationBase == self ? "the proxy DLL itself" : "a system / other module image");
            return 0;
        }
        if (mi.Type == MEM_IMAGE && a < kRdataHi) code = true; // .text / .rdata of GForce.exe
        if (!(mi.Protect & wr)) readOnly = true;
        if (mi.Protect & ex) exec = true;
        const DWORD next = (DWORD)mi.BaseAddress + (DWORD)mi.RegionSize;
        a = next > a ? next : addr + n;
    }
    if (code && !allowCode) { CallError(c, E_REFUSED, "0x%08X is GForce.exe code / read-only data: needs allow_code:true", addr); return 0; }
    if (readOnly && !allowCode) { CallError(c, E_REFUSED, "part of 0x%08X + %u is not writable (needs allow_code:true)", addr, n); return 0; }
    BYTE before[256];
    if (SafeRead(addr, before, n) != n) { CallError(c, E_MEMFAULT, "0x%08X is not readable", addr); return 0; }
    // page by page: every read-only page is opened on its own and gets its OWN old protection back (a 256-byte write spans
    // at most 2 pages; the old code restored the first page's protection over the whole range, e.g. .rdata -> .data)
    struct PageProt { DWORD page, old; bool changed; } pg[2];
    int np = 0;
    bool protFail = false;
    DWORD protErr = 0;
    for (DWORD page = addr & ~0xFFFu; page < addr + n && np < 2; page += 0x1000) {
        MEMORY_BASIC_INFORMATION mi;
        pg[np].page = page; pg[np].old = 0; pg[np].changed = false;
        if (VirtualQuery((const void*)page, &mi, sizeof(mi)) && !(mi.Protect & wr)) {
            const DWORD lo = page > addr ? page : addr;
            const DWORD hi = page + 0x1000 < addr + n ? page + 0x1000 : addr + n;
            if (!VirtualProtect((void*)lo, hi - lo, PAGE_EXECUTE_READWRITE, &pg[np].old)) { protErr = GetLastError(); protFail = true; np++; break; }
            pg[np].changed = true;
        }
        np++;
    }
    int ok = 0;
    if (!protFail && g_rawWrite) ok = WriteSEH(addr, buf, n);
    for (int i = 0; i < np; i++)
        if (pg[i].changed) {
            DWORD x = 0;
            const DWORD lo = pg[i].page > addr ? pg[i].page : addr;
            const DWORD hi = pg[i].page + 0x1000 < addr + n ? pg[i].page + 0x1000 : addr + n;
            VirtualProtect((void*)lo, hi - lo, pg[i].old, &x);
        }
    if (protFail) { CallError(c, E_MEMFAULT, "VirtualProtect failed (%u): nothing written", protErr); return 0; }
    if (!g_rawWrite) { CallError(c, E_DISABLED, "[MCP] RawWrite is 0"); return 0; }
    if (code || exec) FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
    BYTE after[256];
    SafeRead(addr, after, n);
    char hb[800], ha[800];
    HexOf(before, n, hb, sizeof(hb));
    HexOf(after, n, ha, sizeof(ha));
    GPLogNow("mem.write 0x%08X (%u bytes%s): %.180s -> %.180s", addr, n, code ? ", code" : "", hb, ha); // GPLogV tags [MCP] #id
    GPObjLogLine("mem.write 0x%08X (%u bytes): %.60s -> %.60s", addr, n, hb, ha); // OLog adds the [MCP] source while a call runs
    char e1[200];
    EscInto(e1, sizeof(e1), ha, 120);
    Ev("memwrite", ",\"addr\":\"0x%08X\",\"len\":%u,\"after\":\"%s\"", addr, n, e1);
    if (!ok) { CallError(c, E_MEMFAULT, "write faulted at 0x%08X", addr); return 0; }
    JW* w = &c->res;
    JwObj(w);
    JwKH(w, "addr", addr);
    JwKI(w, "len", n);
    JwKS(w, "before", hb);
    JwKS(w, "after", ha);
    JwKB(w, "code", code);
    JwEnd(w);
    return 0;
}

// ============================================================================================
// frame.capture (design 5): at Present, outside every scene: back buffer -> (MSAA resolve) -> 2:1 StretchRect chain ->
// small DEFAULT-pool render target -> event query -> GetRenderTargetData -> system-memory surface -> BGRX8 rows into the
// call's binary payload. The bridge encodes JPEG/PNG (System.Drawing); this DLL gets no new import.
// vr.capture: the same chain with a part of the stereo eye texture as its first source (VrRenderCaptureSource: an AddRef'd
// surface held for the CapShootSEH call only, never kept as capRt). Both sources: the output is cut to kMaxBin bytes (the
// pipe's binary limit; a larger bin drops the bridge link).
// ============================================================================================
enum { CAP_IDLE = 0, CAP_HIDE, CAP_NOW, CAP_FENCE };
enum { CAPSRC_BB = 0, CAPSRC_EYE = 1 };
struct CapState {
    GPRpcCall* c; DWORD serial; int stage; int width; float crop[4]; bool overlay; bool overlayIn;
    DWORD t0, tFence; bool flushed; IDirect3DSurface9* capRt; UINT outW, outH, srcW, srcH; D3DFORMAT fmt; LONG frame;
    int source; int part;                       // CAPSRC_*, VRCAP_* (vr.capture)
    DWORD eyeStamp; bool eyeFresh; UINT eyeW, eyeH, eyeGen; // vr.capture: the eyes in the eye texture at the shot
};
static CapState g_cap;
static volatile LONG g_capHide = 0;
struct RtEnt { IDirect3DSurface9* s; UINT w, h; D3DFORMAT f; DWORD used; };
static RtEnt g_rt[6];
static IDirect3DQuery9* g_capQ = NULL;
static IDirect3DSurface9* g_sys = NULL;
static UINT g_sysW = 0, g_sysH = 0;
static D3DFORMAT g_sysF = D3DFMT_UNKNOWN;
static DWORD g_capLastUse = 0;
static bool g_overlayWantedNow = false;

static void CapReleaseDefault() { // D3DPOOL_DEFAULT objects (before Reset / idle / device change)
    for (int i = 0; i < 6; i++) if (g_rt[i].s) { g_rt[i].s->Release(); g_rt[i].s = NULL; }
    if (g_capQ) { g_capQ->Release(); g_capQ = NULL; }
}
static void CapReleaseAll() {
    CapReleaseDefault();
    if (g_sys) { g_sys->Release(); g_sys = NULL; }
    g_sysW = g_sysH = 0;
}
static IDirect3DSurface9* RtGet(IDirect3DDevice9* dev, UINT w, UINT h, D3DFORMAT f, IDirect3DSurface9* keep) {
    int freeSlot = -1, victim = -1; // a free entry first, else the least recently used one that is not `keep` (the chain's source)
    for (int i = 0; i < 6; i++) { // never hands out `keep` (review 2026-11-10: a same-size match returned the source itself)
        if (g_rt[i].s && g_rt[i].s != keep && g_rt[i].w == w && g_rt[i].h == h && g_rt[i].f == f) { g_rt[i].used = GetTickCount(); return g_rt[i].s; }
        if (!g_rt[i].s) { if (freeSlot < 0) freeSlot = i; }
        else if (g_rt[i].s != keep && (victim < 0 || g_rt[i].used < g_rt[victim].used)) victim = i;
    }
    const int lru = freeSlot >= 0 ? freeSlot : victim;
    if (lru < 0) return NULL;
    if (g_rt[lru].s) { g_rt[lru].s->Release(); g_rt[lru].s = NULL; }
    IDirect3DSurface9* s = NULL;
    if (FAILED(dev->CreateRenderTarget(w, h, f, D3DMULTISAMPLE_NONE, 0, FALSE, &s, NULL)) || !s) return NULL;
    g_rt[lru].s = s; g_rt[lru].w = w; g_rt[lru].h = h; g_rt[lru].f = f; g_rt[lru].used = GetTickCount();
    return s;
}
static void CapFail(int code, const char* fmt, ...) {
    GPRpcCall* c = g_cap.c;
    g_cap.c = NULL;
    g_cap.stage = CAP_IDLE;
    InterlockedExchange(&g_capHide, 0);
    if (!c) return;
    char b[160];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (c->serial != g_cap.serial) return;
    CallError(c, code, "%s", b);
    FinishFrom(c, CS_WAIT_FRAMES);
}

// crop = {x,y,w,h} fractions 0..1 (absent: the whole source). false = BadParam written.
static bool CapParseCrop(GPRpcCall* c, float* crop) {
    crop[0] = 0.0f; crop[1] = 0.0f; crop[2] = 1.0f; crop[3] = 1.0f;
    const int cn = PNode(c, "crop");
    if (cn < 0) return true;
    static const char* const kC[4] = {"x", "y", "w", "h"};
    for (int k = 0; k < 4; k++) {
        const JNode* x = JN(&c->doc, JGet(&c->doc, cn, kC[k]));
        if (!x || x->type != JT_NUM || !(x->d >= 0.0 && x->d <= 1.0)) return BadParam(c, "crop", "{x,y,w,h} fractions 0..1"), false;
        crop[k] = (float)x->d;
    }
    if (crop[2] < 0.01f || crop[3] < 0.01f || crop[0] + crop[2] > 1.0001f || crop[1] + crop[3] > 1.0001f) return BadParam(c, "crop", "a rectangle inside 0..1"), false;
    return true;
}

static int H_FrameCapture(GPRpcCall* c) {
    long long width = 960;
    bool overlay = false;
    if (!PInt(c, "width", 64, 1920, 960, &width) || !PBool(c, "overlay", false, &overlay)) return 0;
    float crop[4];
    if (!CapParseCrop(c, crop)) return 0;
    if (g_cap.c) { CallError(c, E_BUSY, "a capture is already running"); JW* d = DataBegin(c); JwKI(d, "retryMs", 50); DataEnd(c); return 0; }
    memset(&g_cap, 0, sizeof(g_cap));
    g_cap.c = c; g_cap.serial = c->serial; g_cap.width = (int)width; g_cap.overlay = overlay; g_cap.t0 = GetTickCount(); g_cap.frame = g_frame;
    for (int k = 0; k < 4; k++) g_cap.crop[k] = crop[k];
    if (!overlay && g_overlayWantedNow) { g_cap.stage = CAP_HIDE; InterlockedExchange(&g_capHide, 1); } // one frame without ImGui
    else g_cap.stage = CAP_NOW;
    g_cap.overlayIn = overlay && g_overlayWantedNow;
    SCpy(c->stageName, sizeof(c->stageName), "frames");
    return 1;
}

// vr.capture (main thread at Present, like frame.capture): a part of the stereo eye texture, read at the next Present
static int H_VrCapture(GPRpcCall* c) {
    const char* part = PStr(c, "part", 8);
    if (c->err) return 0;
    int p = VRCAP_SBS;
    if (part) {
        if (!strcmp(part, "sbs")) p = VRCAP_SBS;
        else if (!strcmp(part, "left")) p = VRCAP_LEFT;
        else if (!strcmp(part, "right")) p = VRCAP_RIGHT;
        else if (!strcmp(part, "hud")) p = VRCAP_HUD;
        else return BadParam(c, "part", "one of sbs, left, right, hud"), 0;
    }
    long long width = 960;
    if (!PInt(c, "width", 64, 1920, 960, &width)) return 0;
    float crop[4];
    if (!CapParseCrop(c, crop)) return 0;
    if (!g_vr.cfg.enabled) { CallError(c, E_STATE, "VR is off ([VR] Enabled=0)"); return 0; }
    if (g_cap.c) { CallError(c, E_BUSY, "a capture is already running"); JW* d = DataBegin(c); JwKI(d, "retryMs", 50); DataEnd(c); return 0; }
    memset(&g_cap, 0, sizeof(g_cap));
    g_cap.c = c; g_cap.serial = c->serial; g_cap.width = (int)width; g_cap.t0 = GetTickCount(); g_cap.frame = g_frame;
    for (int k = 0; k < 4; k++) g_cap.crop[k] = crop[k];
    g_cap.source = CAPSRC_EYE;
    g_cap.part = p;
    g_cap.stage = CAP_NOW; // no overlay hide: ImGui never draws into the eye texture
    SCpy(c->stageName, sizeof(c->stageName), "frames");
    return 1;
}

// 1 = query issued, else -code. eye == NULL: the back buffer (frame.capture). eye != NULL (vr.capture): that surface takes
// the role of the back buffer `bb` everywhere below (first source, never kept as the result) and eyeRc is its part; the
// caller holds its reference and releases it after this call.
static int CapShootSEH(IDirect3DDevice9* dev, IDirect3DSurface9* eye, const RECT* eyeRc) {
    __try {
        if (dev->TestCooperativeLevel() != D3D_OK) return -1;
        const bool ownBb = eye == NULL;
        IDirect3DSurface9* bb = eye;
        D3DSURFACE_DESC d;
        if (ownBb && (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb)) return -2;
        if (FAILED(bb->GetDesc(&d)) || (d.Format != D3DFMT_A8R8G8B8 && d.Format != D3DFMT_X8R8G8B8)) { if (ownBb) bb->Release(); return -3; }
        D3DCAPS9 caps;
        const bool linear = SUCCEEDED(dev->GetDeviceCaps(&caps)) &&
                            (caps.StretchRectFilterCaps & (D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR)) ==
                                (D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR);
        const D3DTEXTUREFILTERTYPE filt = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
        RECT part = {0, 0, (LONG)d.Width, (LONG)d.Height}; // the source part: the whole back buffer, or the eye part
        if (!ownBb && eyeRc) {
            part = *eyeRc;
            if (part.left < 0) part.left = 0;
            if (part.top < 0) part.top = 0;
            if (part.right > (LONG)d.Width) part.right = (LONG)d.Width;
            if (part.bottom > (LONG)d.Height) part.bottom = (LONG)d.Height;
            if (part.right <= part.left || part.bottom <= part.top) return -4;
        }
        const UINT pw = (UINT)(part.right - part.left), ph = (UINT)(part.bottom - part.top);
        RECT cur; // the crop inside the part
        cur.left = part.left + (LONG)(g_cap.crop[0] * (float)pw);
        cur.top = part.top + (LONG)(g_cap.crop[1] * (float)ph);
        cur.right = cur.left + (LONG)(g_cap.crop[2] * (float)pw);
        cur.bottom = cur.top + (LONG)(g_cap.crop[3] * (float)ph);
        if (cur.right > part.right) cur.right = part.right;
        if (cur.bottom > part.bottom) cur.bottom = part.bottom;
        UINT cw = (UINT)(cur.right - cur.left), ch = (UINT)(cur.bottom - cur.top);
        if (cw < 8 || ch < 8) { if (ownBb) bb->Release(); return -4; }
        UINT outW = (UINT)g_cap.width < cw ? (UINT)g_cap.width : cw;
        UINT outH = (UINT)((double)outW * (double)ch / (double)cw + 0.5);
        if (outH < 1) outH = 1;
        if ((unsigned long long)outW * outH * 4 > (unsigned long long)kMaxBin) { // the pipe's binary limit (both sources)
            outW = (UINT)floor(sqrt((double)kMaxBin / 4.0 * (double)cw / (double)ch));
            if (outW < 1) outW = 1;
            outH = (UINT)((double)outW * (double)ch / (double)cw + 0.5);
            if (outH < 1) outH = 1;
            while (outW > 1 && (unsigned long long)outW * outH * 4 > (unsigned long long)kMaxBin) {
                outW--;
                outH = (UINT)((double)outW * (double)ch / (double)cw + 0.5);
                if (outH < 1) outH = 1;
            }
        }
        IDirect3DSurface9* src = bb;
        UINT srcSW = d.Width, srcSH = d.Height; // full size of the surface `src`
        if (d.MultiSampleType != D3DMULTISAMPLE_NONE) { // resolve first (StretchRect from MSAA needs a full-size, same-rect copy)
            IDirect3DSurface9* res = RtGet(dev, d.Width, d.Height, d.Format, NULL);
            if (!res || FAILED(dev->StretchRect(bb, NULL, res, NULL, D3DTEXF_NONE))) { if (ownBb) bb->Release(); return -5; }
            src = res;
        }
        while (cw / 2 >= outW && ch / 2 >= 1 && cw / 2 >= 8) { // 2:1 bilinear halving = box filter
            const UINT nw = cw / 2, nh = ch / 2 > 0 ? ch / 2 : 1;
            IDirect3DSurface9* dst = RtGet(dev, nw, nh, d.Format, src);
            if (!dst || FAILED(dev->StretchRect(src, &cur, dst, NULL, filt))) { if (ownBb) bb->Release(); return -6; }
            src = dst;
            srcSW = nw; srcSH = nh;
            cur.left = 0; cur.top = 0; cur.right = (LONG)nw; cur.bottom = (LONG)nh;
            cw = nw; ch = nh;
        }
        // review 2026-11-10: when the halving chain already ended at the output size (3840 -> 1920 -> 960 for width 960),
        // that surface IS the result: no StretchRect onto itself. The first source (back buffer or eye surface) is never
        // kept: the back buffer flips at Present, and a Reset releases the eye texture.
        IDirect3DSurface9* fin = NULL;
        if (src != bb && cw == outW && ch == outH && cur.left == 0 && cur.top == 0 && srcSW == cw && srcSH == ch) fin = src;
        else {
            fin = RtGet(dev, outW, outH, d.Format, src);
            if (!fin || fin == src || FAILED(dev->StretchRect(src, &cur, fin, NULL, filt))) { if (ownBb) bb->Release(); return -7; }
        }
        if (ownBb) bb->Release();
        if (!g_capQ && FAILED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &g_capQ))) g_capQ = NULL;
        if (g_capQ) g_capQ->Issue(D3DISSUE_END);
        g_cap.capRt = fin; g_cap.outW = outW; g_cap.outH = outH; g_cap.srcW = pw; g_cap.srcH = ph; g_cap.fmt = d.Format;
        g_cap.tFence = GetTickCount();
        g_cap.flushed = false;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -9;
    }
}

static int CapReadSEH(IDirect3DDevice9* dev, BYTE* out) { // 1 = pixels copied
    __try {
        if (!g_sys || g_sysW != g_cap.outW || g_sysH != g_cap.outH || g_sysF != g_cap.fmt) {
            if (g_sys) { g_sys->Release(); g_sys = NULL; }
            if (FAILED(dev->CreateOffscreenPlainSurface(g_cap.outW, g_cap.outH, g_cap.fmt, D3DPOOL_SYSTEMMEM, &g_sys, NULL)) || !g_sys) return -1;
            g_sysW = g_cap.outW; g_sysH = g_cap.outH; g_sysF = g_cap.fmt;
        }
        if (FAILED(dev->GetRenderTargetData(g_cap.capRt, g_sys))) return -2;
        D3DLOCKED_RECT lr;
        if (FAILED(g_sys->LockRect(&lr, NULL, D3DLOCK_READONLY))) return -3;
        const UINT row = g_cap.outW * 4;
        for (UINT y = 0; y < g_cap.outH; y++) memcpy(out + (SIZE_T)y * row, (const BYTE*)lr.pBits + (SIZE_T)y * (SIZE_T)lr.Pitch, row);
        g_sys->UnlockRect();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -9;
    }
}

void GPRpcCapturePresent(IDirect3DDevice9* dev) {
    if (!g_inited || !g_cap.c || GetCurrentThreadId() != g_mainTid) return;
    GPRpcCall* c = g_cap.c;
    if (c->serial != g_cap.serial || c->state == CS_CANCELLED) { // timed out / server off: forget it (no reply)
        g_cap.c = NULL;
        g_cap.stage = CAP_IDLE;
        InterlockedExchange(&g_capHide, 0);
        if (c->serial == g_cap.serial && !(c->flags & CF_MAIN_DONE)) CallRelease(c, CF_MAIN_DONE);
        return;
    }
    if (c->state != CS_WAIT_FRAMES) return; // the runner sets WAIT_FRAMES right after the handler
    g_capLastUse = GetTickCount();
    if (GetTickCount() - g_cap.t0 > 2300) { CapFail(E_TIMEOUT, "capture did not finish in time (device busy?)"); return; }
    if (g_cap.stage == CAP_HIDE) { g_cap.stage = CAP_NOW; return; } // the next render skips the overlay; capture it at the next Present
    if (g_cap.stage == CAP_NOW) {
        // vr.capture: an AddRef'd surface of the eye texture and the part's rectangle, held for the CapShootSEH call only
        IDirect3DSurface9* eye = NULL;
        RECT eyeRc = {0, 0, 0, 0};
        const bool vr = g_cap.source == CAPSRC_EYE;
        if (vr) {
            char why[160] = "";
            DWORD stamp = 0;
            bool fresh = false;
            const bool ok = VrRenderCaptureSource(dev, g_cap.part, &eye, &eyeRc, &stamp, &fresh, why, sizeof(why));
            if (!ok || !eye) {
                if (eye) eye->Release();
                CapFail(E_STATE, "vr.capture: %s", why[0] ? why : "no eye texture yet");
                return;
            }
            g_cap.eyeStamp = stamp;
            g_cap.eyeFresh = fresh;
            g_cap.eyeW = g_vr.stereo.eyeW; // main thread: the writer of g_vr.stereo
            g_cap.eyeH = g_vr.stereo.eyeH;
            g_cap.eyeGen = g_vr.stereo.eyeGen;
        }
        const int r = CapShootSEH(dev, eye, vr ? &eyeRc : NULL);
        if (eye) eye->Release();
        InterlockedExchange(&g_capHide, 0);
        if (r != 1) {
            static const char* const kWhy[10] = {"", "device lost / not cooperative", "GetBackBuffer failed", "back buffer format is not A8R8G8B8 / X8R8G8B8",
                                                 "crop too small", "MSAA resolve failed", "StretchRect failed", "final StretchRect failed", "", "exception"};
            const char* why = vr && r == -3 ? "eye texture format is not A8R8G8B8 / X8R8G8B8" : kWhy[-r < 10 ? -r : 9];
            CapFail(E_STATE, "%s: %s", vr ? "vr.capture" : "capture", why);
            return;
        }
        g_cap.stage = CAP_FENCE;
        return;
    }
    if (g_cap.stage == CAP_FENCE) {
        bool ready = !g_capQ;
        if (g_capQ) {
            const HRESULT hr = g_capQ->GetData(NULL, 0, g_cap.flushed ? 0 : D3DGETDATA_FLUSH);
            g_cap.flushed = true;
            ready = hr == S_OK || hr == D3DERR_DEVICELOST || GetTickCount() - g_cap.tFence > 250; // then accept one stall
        }
        if (!ready) return;
        const DWORD n = g_cap.outW * g_cap.outH * 4;
        BYTE* px = (BYTE*)HAlloc(n);
        if (!px) { CapFail(E_INTERNAL, "out of memory for %u bytes", n); return; }
        const int r = CapReadSEH(dev, px);
        if (r != 1) { HFree(px); CapFail(E_STATE, "GetRenderTargetData / LockRect failed (%d)", r); return; }
        HFree(c->bin);
        c->bin = px;
        c->binLen = n;
        JwReset(&c->res);
        JW* w = &c->res;
        JwObj(w);
        JwKI(w, "w", g_cap.outW);
        JwKI(w, "h", g_cap.outH);
        JwKI(w, "stride", g_cap.outW * 4);
        JwKS(w, "format", "BGRX8");
        JwKI(w, "srcW", g_cap.srcW); // the source part: the back buffer, or the eye-texture part of vr.capture
        JwKI(w, "srcH", g_cap.srcH);
        if (g_cap.source == CAPSRC_EYE) {
            JwKS(w, "part", g_cap.part == VRCAP_LEFT ? "left" : g_cap.part == VRCAP_RIGHT ? "right" : g_cap.part == VRCAP_HUD ? "hud" : "sbs");
            JwKey(w, "eye"); JwObj(w);
            JwKI(w, "w", g_cap.eyeW); JwKI(w, "h", g_cap.eyeH); JwKI(w, "gen", g_cap.eyeGen); JwKI(w, "stamp", g_cap.eyeStamp);
            JwKB(w, "fresh", g_cap.eyeFresh);
            JwEnd(w);
        }
        JwKey(w, "crop"); JwObj(w); JwKF(w, "x", g_cap.crop[0]); JwKF(w, "y", g_cap.crop[1]); JwKF(w, "w", g_cap.crop[2]); JwKF(w, "h", g_cap.crop[3]); JwEnd(w);
        JwKI(w, "frame", g_frame);
        JwKI(w, "flow", GameFlowId());
        JwKH(w, "map", Rd(kMapHash));
        if (g_cap.source == CAPSRC_BB) JwKB(w, "overlay", g_cap.overlayIn);
        JwKI(w, "ms", GetTickCount() - g_cap.t0);
        JwKB(w, "bin", true);
        JwEnd(w);
        g_cap.c = NULL;
        g_cap.stage = CAP_IDLE;
        FinishFrom(c, CS_WAIT_FRAMES);
    }
}

bool GPRpcHideOverlay() { return g_capHide != 0; }
void GPRpcPreReset() {
    if (!g_inited) return;
    if (g_cap.c) CapFail(E_STATE, "device reset during the capture");
    CapReleaseDefault();
}
void GPRpcPostReset(HRESULT) {}
void GPRpcDeviceCreated(IDirect3DDevice9*) {
    if (!g_inited) return;
    if (g_cap.c) CapFail(E_STATE, "device recreated during the capture");
    CapReleaseAll();
}

// ============================================================================================
// Engine trigger-message tap (design 4.2; shared with the co-op M0b observer = co-op hook T7).
// The vt[7] slot of every trigger vtable (155, all in .rdata) is swapped for a compiled thunk (33 distinct functions,
// all thiscall(msg) ret 4) that records the delivery and calls the original: observe only, no trampolines, nothing
// dropped. Install / remove happen on the main thread at Present (outside UpdateTriggers), all-or-nothing, CAS per slot.
// The thunks are never unloaded: a call already inside one stays safe after removal.
// ============================================================================================
// ---- BEGIN GENERATED gen_vt7.py (do not edit)
// 155 trigger vtables (all in .rdata), slot 7 = [vtbl+0x1C], 33 distinct functions (all in .text, thiscall(msg) ret 4)
struct GPTapFn { DWORD va; const char* prologue; };
struct GPTapSlot { DWORD slot; BYTE fn; BYTE type; };
static const GPTapFn kTapFns[33] = {
    {0x00426150UL, "56 57 8B 7C 24 0C 8B F7 81 E6 FF FF 00 00 8B C6"}, // x7
    {0x00428890UL, "51 55 56 57 8B 7C 24 14 81 E7 FF FF 00 00 33 ED"}, // x1
    {0x0042AC40UL, "56 57 8B 7C 24 0C 0F B7 C7 83 F8 21 8B F1 75 56"}, // x1
    {0x0042B660UL, "56 57 8B 7C 24 0C 57 8B F1 E8 02 60 FF FF 84 C0"}, // x6
    {0x0042BAF0UL, "8B 44 24 04 3D 11 00 08 41 75 07 C7 41 38 00 00"}, // x1
    {0x0042BB10UL, "56 8B 74 24 08 0F B7 C6 83 C0 F0 3D EA 00 00 00"}, // x1
    {0x0042C4F0UL, "E9 6B F1 FF FF CC CC CC CC CC CC CC CC CC CC CC"}, // x2
    {0x0042D1C0UL, "56 8B 74 24 08 56 E8 A5 44 FF FF 0F B7 C6 F7 D8"}, // x52
    {0x0042FC30UL, "55 56 8B F1 80 BE 44 01 00 00 00 57 74 6F 8B 8E"}, // x39
    {0x004319A0UL, "8B 54 24 04 0F B7 C2 2D B4 00 00 00 74 43 83 E8"}, // x1
    {0x00431A10UL, "8B 54 24 04 0F B7 C2 83 E8 10 56 74 4B 83 E8 01"}, // x1
    {0x00431E80UL, "56 57 8B 7C 24 0C 57 8B F1 E8 E2 F7 FE FF 8B C7"}, // x1
    {0x004322D0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 92 F3 FE FF 0F B7"}, // x1
    {0x00432FD0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 92 E6 FE FF 84 C0"}, // x1
    {0x004331D0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 92 E4 FE FF 84 C0"}, // x8
    {0x00433AA0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 C2 DB FE FF 84 C0"}, // x1
    {0x00433D10UL, "56 57 8B 7C 24 0C 57 8B F1 E8 52 D9 FE FF 8B C7"}, // x1
    {0x00434250UL, "56 57 8B 7C 24 0C 57 8B F1 E8 12 D4 FE FF 84 C0"}, // x1
    {0x004347E0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 82 CE FE FF 84 C0"}, // x4
    {0x00434E80UL, "56 57 8B 7C 24 0C 57 8B F1 E8 E2 C7 FE FF 84 C0"}, // x1
    {0x00435D00UL, "56 57 8B 7C 24 0C 57 8B F1 E8 62 B9 FE FF 8B 8E"}, // x2
    {0x00436EC0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 A2 A7 FE FF 0F B7"}, // x1
    {0x00436F30UL, "53 8B 5C 24 08 56 57 53 8B F9 E8 31 A7 FE FF 84"}, // x1
    {0x004388F0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 72 8D FE FF 84 C0"}, // x2
    {0x00438BA0UL, "8B 44 24 04 0F B7 D0 81 FA 16 01 00 00 74 09 89"}, // x1
    {0x0043D5C0UL, "8B 44 24 04 50 E8 A6 40 FE FF B8 03 00 00 00 C2"}, // x2
    {0x0043EA70UL, "53 56 57 8B 7C 24 10 57 8B F1 E8 F1 2B FE FF 81"}, // x1
    {0x00440EA0UL, "55 8B 6C 24 08 56 55 8B F1 E8 C2 07 FE FF F6 86"}, // x1
    {0x00440F90UL, "53 56 8B 74 24 0C 56 8B D9 E8 D2 06 FE FF 0F B7"}, // x1
    {0x004419A0UL, "83 EC 08 56 8B 74 24 10 57 56 8B F9 E8 BF FC FD"}, // x1
    {0x00442520UL, "56 57 8B 7C 24 0C 57 8B F1 E8 42 F1 FD FF 8D 87"}, // x1
    {0x00444930UL, "83 EC 20 56 57 8B 7C 24 2C 57 8B F1 E8 2F CD FD"}, // x1
    {0x00454130UL, "0F B7 44 24 04 83 E8 21 56 8B F1 74 55 83 E8 01"}, // x9
};
static const GPTapSlot kTapSlots[155] = {
    {0x006F2810UL, 8, 10}, {0x006F2E08UL, 8, 97}, {0x006F2E60UL, 3, 129}, {0x006F2F08UL, 8, 33}, {0x006F2F60UL, 8, 71},
    {0x006F2FB8UL, 8, 70}, {0x006F3010UL, 8, 73}, {0x006F3068UL, 10, 69}, {0x006F30C0UL, 8, 75}, {0x006F3120UL, 8, 147},
    {0x006F3180UL, 8, 157}, {0x006F31D8UL, 8, 74}, {0x006F3230UL, 8, 76}, {0x006F3288UL, 8, 72}, {0x006F32E0UL, 8, 111},
    {0x006F3338UL, 8, 77}, {0x006F33A8UL, 8, 78}, {0x006F3418UL, 8, 79}, {0x006F3470UL, 8, 82}, {0x006F34C8UL, 8, 84},
    {0x006F3520UL, 8, 106}, {0x006F3578UL, 8, 108}, {0x006F35D8UL, 8, 119}, {0x006F3638UL, 8, 166},
    {0x006F3690UL, 8, 110}, {0x006F36E8UL, 8, 120}, {0x006F3748UL, 8, 123}, {0x006F37A8UL, 8, 124},
    {0x006F3800UL, 8, 132}, {0x006F3858UL, 8, 126}, {0x006F38B0UL, 8, 127}, {0x006F3908UL, 8, 133},
    {0x006F3960UL, 8, 134}, {0x006F39B8UL, 8, 145}, {0x006F3A10UL, 8, 146}, {0x006F3A68UL, 8, 156},
    {0x006F3AC8UL, 8, 158}, {0x006F3B28UL, 8, 159}, {0x006F3C88UL, 7, 155}, {0x006F3CD0UL, 7, 48},
    {0x006F3D10UL, 7, 46}, {0x006F3D50UL, 7, 47}, {0x006F3D90UL, 7, 114}, {0x006F3DD0UL, 7, 152},
    {0x006F3E10UL, 7, 115}, {0x006F3E50UL, 7, 116}, {0x006F3E90UL, 7, 128}, {0x006F3ED0UL, 26, 44},
    {0x006F3F18UL, 7, 131}, {0x006F3F60UL, 18, 0}, {0x006F3FA8UL, 11, 1}, {0x006F3FF0UL, 20, 2}, {0x006F4038UL, 7, 17},
    {0x006F4078UL, 22, 67}, {0x006F40C0UL, 14, 96}, {0x006F4108UL, 14, 154}, {0x006F4150UL, 14, 107},
    {0x006F4198UL, 16, 137}, {0x006F41E0UL, 17, 161}, {0x006F4228UL, 7, 49}, {0x006F4268UL, 7, 52},
    {0x006F42A8UL, 7, 53}, {0x006F42E8UL, 7, 56}, {0x006F4330UL, 7, 171}, {0x006F4370UL, 14, 141},
    {0x006F43B8UL, 14, 143}, {0x006F4400UL, 3, 8}, {0x006F4450UL, 7, 45}, {0x006F4490UL, 7, 113},
    {0x006F44D0UL, 18, 28}, {0x006F4518UL, 12, 11}, {0x006F4560UL, 18, 41}, {0x006F45A8UL, 18, 121},
    {0x006F45F0UL, 14, 125}, {0x006F4638UL, 24, 136}, {0x006F4688UL, 14, 149}, {0x006F46D0UL, 23, 148},
    {0x006F4720UL, 23, 150}, {0x006F4770UL, 14, 151}, {0x006F4848UL, 3, 32}, {0x006F4898UL, 4, 40},
    {0x006F48E8UL, 5, 61}, {0x006F4938UL, 3, 144}, {0x006F4988UL, 27, 4}, {0x006F49C8UL, 7, 29}, {0x006F4A08UL, 7, 3},
    {0x006F4A48UL, 7, 43}, {0x006F4A88UL, 7, 130}, {0x006F4AC8UL, 29, 24}, {0x006F4B08UL, 7, 20}, {0x006F4B48UL, 7, 23},
    {0x006F4B88UL, 7, 66}, {0x006F4BC8UL, 28, 6}, {0x006F4C08UL, 31, 13}, {0x006F4C48UL, 7, 27}, {0x006F4C88UL, 30, 5},
    {0x006F4CC8UL, 7, 30}, {0x006F4D08UL, 7, 98}, {0x006F4D48UL, 7, 99}, {0x006F4D88UL, 7, 100}, {0x006F4DC8UL, 7, 104},
    {0x006F4E08UL, 7, 162}, {0x006F4E48UL, 7, 163}, {0x006F4E88UL, 7, 169}, {0x006F4EC8UL, 7, 170},
    {0x006F4F08UL, 7, 22}, {0x006F4F48UL, 7, 36}, {0x006F4F90UL, 7, 172}, {0x006F4FD8UL, 7, 173}, {0x006F5018UL, 7, 58},
    {0x006F5060UL, 7, 139}, {0x006F50A0UL, 7, 50}, {0x006F50E0UL, 7, 51}, {0x006F5128UL, 7, 54}, {0x006F5168UL, 7, 55},
    {0x006F51B0UL, 7, 57}, {0x006F51F8UL, 32, 87}, {0x006F52A0UL, 32, 88}, {0x006F52F8UL, 32, 89},
    {0x006F5360UL, 32, 90}, {0x006F53C0UL, 32, 91}, {0x006F5428UL, 32, 92}, {0x006F5488UL, 32, 93},
    {0x006F54E0UL, 32, 95}, {0x006F5530UL, 32, 94}, {0x006F5580UL, 3, 142}, {0x006F55D0UL, 3, 9}, {0x006F5670UL, 0, 86},
    {0x006F56B8UL, 0, 85}, {0x006F5700UL, 0, 165}, {0x006F5748UL, 0, 164}, {0x006F5790UL, 0, 168},
    {0x006F57D8UL, 7, 101}, {0x006F5820UL, 20, 102}, {0x006F5870UL, 7, 59}, {0x006F58E0UL, 1, 140},
    {0x006F5920UL, 0, 109}, {0x006F5968UL, 0, 112}, {0x006F59C0UL, 2, 118}, {0x006F5A00UL, 7, 117},
    {0x006F5A50UL, 7, 122}, {0x006F5B40UL, 6, 160}, {0x006F5B90UL, 6, 167}, {0x006F5CE0UL, 8, 68},
    {0x006F5D68UL, 8, 83}, {0x006F5DC0UL, 9, 81}, {0x006F5E98UL, 8, 138}, {0x006F5FB8UL, 19, 14},
    {0x006F6000UL, 21, 16}, {0x006F6048UL, 13, 105}, {0x006F6090UL, 7, 153}, {0x006F60D8UL, 15, 135},
    {0x006F6268UL, 25, 19}, {0x006F62A8UL, 25, 12}, {0x006F6378UL, 7, 18},
};
// new dispatcher-site signatures (add to gpig_sigs.h, GF_MSGTAP list):
//   {"X_BcastVt7Site", 0x0046D6FCUL, "8B 16 8B 42 1C 55 8B CE FF D0"},
//   {"X_FireVt7Site", 0x0046FCC4UL, "8B 16 50 8B 42 1C 8B CE FF D0"},
// ---- END GENERATED gen_vt7.py
enum { kTapFnN = (int)(sizeof(kTapFns) / sizeof(kTapFns[0])), kTapSlotN = (int)(sizeof(kTapSlots) / sizeof(kTapSlots[0])) };
static_assert(kTapFnN == 33 && kTapSlotN == 155, "regenerate the tap tables with gen_vt7.py");
typedef int(__fastcall* Vt7_t)(void* t, void* edx, DWORD msg);

enum { kTapN = 16384 };
struct TapRing { volatile LONG seq; DWORD frame, t, vt, msg, ret; WORD idx; BYTE path, depth; volatile LONG r, done; }; // seq written last (Interlocked = barrier)
static TapRing g_tapRing[kTapN];
static volatile DWORD g_tapSeq = 0;      // last record written (main thread only)
static int g_tapDepth = 0;               // main thread
static volatile LONG g_tapOff = 0, g_tapTotal = 0, g_tapDropped = 0;
static volatile LONG g_tapInstalled = 0;
static DWORD g_selfLo = 0, g_selfHi = 0;
static char g_tapWhy[96] = "";
static DWORD g_tapRateSec = 0, g_tapRateN = 0, g_tapRatePeak = 0, g_tapRateLast = 0, g_tapStatTick = 0;
// main thread (delivery + stats tick). rateLast = deliveries in the last COMPLETED second: 0 after a quiet gap
// (v9.4 kept the last busy second forever: "last 1/s" with no traffic).
static void TapRateRoll(DWORD nowS) {
    if (nowS == g_tapRateSec) return;
    if (g_tapRateN > g_tapRatePeak) g_tapRatePeak = g_tapRateN;
    g_tapRateLast = (nowS == g_tapRateSec + 1) ? g_tapRateN : 0;
    g_tapRateN = 0;
    g_tapRateSec = nowS;
}
struct TapSub { GPTapSink fn; void* ctx; };
static TapSub g_tapSubs[4];
static const DWORD kRetSend = 0x0046D682, kRetBcast = 0x0046D706, kRetFire = 0x0046FCCE; // after the dispatchers' call reg

static BYTE TapPath(DWORD ret) {
    if (ret == kRetSend) return GPTAP_SEND;
    if (ret == kRetBcast) return GPTAP_BCAST;
    if (ret == kRetFire) return GPTAP_FIRE;
    if (ret >= g_selfLo && ret < g_selfHi) return GPTAP_GPIG;
    return GPTAP_DIRECT;
}
static void TapToRec(const TapRing& r, DWORD seq, GPTapRec* o) {
    o->seq = seq; o->frame = r.frame; o->t = r.t; o->vt = r.vt; o->msg = r.msg; o->retAddr = r.ret; o->idx = r.idx;
    o->path = r.path; o->depth = r.depth; o->done = r.done != 0; o->r = o->done ? (int)r.r : 0; o->type = 0xFF; o->src = 0;
}
static void TapNotify(DWORD seq, bool after) {
    for (int i = 0; i < 4; i++) {
        if (!g_tapSubs[i].fn) continue;
        GPTapRec rec;
        TapToRec(g_tapRing[seq & (kTapN - 1)], seq, &rec);
        __try {
            g_tapSubs[i].fn(&rec, after, g_tapSubs[i].ctx);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_tapSubs[i].fn = NULL; // a faulting subscriber is dropped
        }
    }
}
static DWORD TapBegin(void* t, DWORD msg, DWORD ret) {
    __try {
        const DWORD seq = g_tapSeq + 1;
        TapRing& r = g_tapRing[seq & (kTapN - 1)];
        InterlockedExchange(&r.seq, 0); // readers skip the slot while it is rewritten (full barrier)
        r.frame = (DWORD)g_frame; r.t = (DWORD)t; r.vt = Rd((DWORD)t); r.msg = msg; r.ret = ret; r.idx = Rw((DWORD)t + 0x134);
        r.depth = (BYTE)(g_tapDepth < 255 ? g_tapDepth : 255);
        r.r = 0;
        r.done = 0;
        r.path = TapPath(ret);
        InterlockedExchange(&r.seq, (LONG)seq); // publish: every field above is visible before seq
        g_tapSeq = seq;
        g_tapTotal++;
        TapRateRoll(GetTickCount() / 1000);
        g_tapRateN++;
        if (g_tapSubs[0].fn || g_tapSubs[1].fn || g_tapSubs[2].fn || g_tapSubs[3].fn) TapNotify(seq, false);
        return seq;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static void TapEnd(DWORD seq, int res) {
    if (!seq) return;
    TapRing& r = g_tapRing[seq & (kTapN - 1)];
    if ((DWORD)r.seq != seq) { g_tapDropped++; return; } // overwritten while this delivery was still running (deep nesting)
    r.r = res;
    InterlockedExchange(&r.done, 1); // r is visible before done
    if (g_tapSubs[0].fn || g_tapSubs[1].fn || g_tapSubs[2].fn || g_tapSubs[3].fn) TapNotify(seq, true);
}
static int TapBody(int n, void* t, void* edx, DWORD msg, DWORD ret) {
    const Vt7_t orig = (Vt7_t)kTapFns[n].va; // the slot's original function (never changes)
    if (GetCurrentThreadId() != g_mainTid) { InterlockedIncrement(&g_tapOff); return orig(t, edx, msg); } // co-op PR-14: counted only
    const DWORD seq = TapBegin(t, msg, ret);
    g_tapDepth++;
    const int res = orig(t, edx, msg);
    if (g_tapDepth > 0) g_tapDepth--;
    TapEnd(seq, res);
    return res;
}
template <int N> static int __fastcall Tap7(void* t, void* edx, DWORD msg) { return TapBody(N, t, edx, msg, (DWORD)GP_RETADDR()); }
#define TAP_T(n) (DWORD)&Tap7<n>
static const DWORD kTapThunkFns[kTapFnN] = {
    TAP_T(0), TAP_T(1), TAP_T(2), TAP_T(3), TAP_T(4), TAP_T(5), TAP_T(6), TAP_T(7), TAP_T(8), TAP_T(9), TAP_T(10),
    TAP_T(11), TAP_T(12), TAP_T(13), TAP_T(14), TAP_T(15), TAP_T(16), TAP_T(17), TAP_T(18), TAP_T(19), TAP_T(20),
    TAP_T(21), TAP_T(22), TAP_T(23), TAP_T(24), TAP_T(25), TAP_T(26), TAP_T(27), TAP_T(28), TAP_T(29), TAP_T(30),
    TAP_T(31), TAP_T(32)};
#undef TAP_T

bool GPTapTablesOk(const char** why) {
    static char buf[96];
    *why = "";
    for (int i = 0; i < kTapFnN; i++)
        if (!InText(kTapFns[i].va) || !BytesAt(kTapFns[i].va, kTapFns[i].prologue)) {
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "slot-7 function 0x%08X prologue differs", kTapFns[i].va);
            *why = buf;
            return false;
        }
    for (int i = 0; i < kTapSlotN; i++) {
        const DWORD v = Readable((const void*)kTapSlots[i].slot, 4) ? Rd(kTapSlots[i].slot) : 0;
        if (v != kTapFns[kTapSlots[i].fn].va && !GPTapIsThunk(v)) {
            _snprintf_s(buf, sizeof(buf), _TRUNCATE, "vtable slot 0x%08X holds 0x%08X", kTapSlots[i].slot, v);
            *why = buf;
            return false;
        }
    }
    return true;
}
bool GPTapIsThunk(DWORD fn) {
    for (int i = 0; i < kTapFnN; i++) if (kTapThunkFns[i] == fn) return true;
    return false;
}
DWORD GPTapOrigOf(DWORD fn) {
    for (int i = 0; i < kTapFnN; i++) if (kTapThunkFns[i] == fn) return kTapFns[i].va;
    return fn;
}
static bool SwapSlot(DWORD slot, DWORD expect, DWORD val) {
    DWORD old = 0;
    if (!VirtualProtect((void*)slot, 4, PAGE_READWRITE, &old)) return false;
    const bool ok = (DWORD)InterlockedCompareExchange((volatile LONG*)slot, (LONG)val, (LONG)expect) == expect;
    VirtualProtect((void*)slot, 4, old, &old);
    return ok;
}
static bool TapInstall() { // main thread, Present (outside UpdateTriggers)
    const char* why = "";
    if (!GPTapTablesOk(&why)) { SCpy(g_tapWhy, sizeof(g_tapWhy), why); return false; }
    int done = 0;
    for (; done < kTapSlotN; done++) {
        const GPTapSlot& s = kTapSlots[done];
        if (!SwapSlot(s.slot, kTapFns[s.fn].va, kTapThunkFns[s.fn])) break;
    }
    if (done < kTapSlotN) { // all-or-nothing
        for (int i = 0; i < done; i++) SwapSlot(kTapSlots[i].slot, kTapThunkFns[kTapSlots[i].fn], kTapFns[kTapSlots[i].fn].va);
        _snprintf_s(g_tapWhy, sizeof(g_tapWhy), _TRUNCATE, "slot 0x%08X changed under us: rolled back", kTapSlots[done].slot);
        return false;
    }
    g_tapDepth = 0;
    g_tapWhy[0] = 0;
    InterlockedExchange(&g_tapInstalled, 1);
    return true;
}
static int TapRemove(bool quiet) { // returns slots restored; a slot holding neither value is left alone
    int n = 0, odd = 0;
    for (int i = 0; i < kTapSlotN; i++) {
        const GPTapSlot& s = kTapSlots[i];
        if (SwapSlot(s.slot, kTapThunkFns[s.fn], kTapFns[s.fn].va)) n++;
        else if (Rd(s.slot) != kTapFns[s.fn].va) odd++;
    }
    InterlockedExchange(&g_tapInstalled, 0);
    if (!quiet && odd) GPLogNow("[MCP] tap removal: %d slot(s) held neither the thunk nor the original: left alone", odd);
    return n;
}
void GPTapWant(bool on) { InterlockedExchange(&g_tapWanted, on ? 1 : 0); }
bool GPTapInstalled() { return g_tapInstalled != 0; }
void GPTapTickBegin() { if (GetCurrentThreadId() == g_mainTid) g_tapDepth = 0; }
bool GPTapSubscribe(GPTapSink sink, void* ctx) {
    for (int i = 0; i < 4; i++) if (!g_tapSubs[i].fn) { g_tapSubs[i].ctx = ctx; g_tapSubs[i].fn = sink; return true; }
    return false;
}
void GPTapUnsubscribe(GPTapSink sink, void* ctx) {
    for (int i = 0; i < 4; i++) if (g_tapSubs[i].fn == sink && g_tapSubs[i].ctx == ctx) g_tapSubs[i].fn = NULL;
}
int GPTapRead(DWORD since, GPTapRec* out, int max, DWORD* dropped, DWORD* head) {
    const DWORD h = g_tapSeq;
    *head = h;
    *dropped = 0;
    DWORD from = since + 1;
    if (h >= kTapN && from < h - kTapN + 1) { *dropped = h - kTapN + 1 - from; from = h - kTapN + 1; }
    int n = 0;
    for (DWORD s = from; s <= h && n < max; s++) {
        const TapRing& r = g_tapRing[s & (kTapN - 1)];
        const DWORD s1 = (DWORD)r.seq;
        MemoryBarrier();
        GPTapRec rec;
        TapToRec(r, s, &rec);
        MemoryBarrier();
        if (s1 != s || (DWORD)r.seq != s) { (*dropped)++; continue; } // being rewritten / overwritten while copying
        out[n++] = rec;
    }
    return n;
}
void GPTapGetStats(GPTapStats* s) {
    memset(s, 0, sizeof(*s));
    s->installed = g_tapInstalled != 0;
    s->slots = s->installed ? kTapSlotN : 0;
    s->total = (DWORD)g_tapTotal; s->offThread = (DWORD)g_tapOff; s->dropped = (DWORD)g_tapDropped;
    s->ratePeak = g_tapRatePeak; s->rateLast = g_tapRateLast;
    SCpy(s->why, sizeof(s->why), g_tapWhy);
}
static void TapStatsJson(JW* w) {
    GPTapStats s;
    GPTapGetStats(&s);
    JwObj(w);
    JwKB(w, "wanted", g_tapWanted != 0);
    JwKB(w, "installed", s.installed);
    JwKI(w, "slots", s.slots);
    JwKI(w, "total", s.total);
    JwKI(w, "offThread", s.offThread);
    JwKI(w, "dropped", s.dropped);
    JwKI(w, "ratePeak", s.ratePeak);
    JwKI(w, "rateLast", s.rateLast);
    if (s.why[0]) JwKS(w, "why", s.why);
    JwEnd(w);
}
static void TapPresent() { // main thread: install / remove per [MCP] MessageTap, stats every 10 s
    const bool want = g_tapWanted != 0;
    if (want && !g_tapInstalled) {
        static DWORD lastTry = 0;
        if (lastTry && GetTickCount() - lastTry < 5000) return;
        lastTry = GetTickCount();
        if (!GPFeatureOk(GF_MSGTAP)) {
            SCpy(g_tapWhy, sizeof(g_tapWhy), GPFeatureWhy(GF_MSGTAP));
            static bool told = false;
            if (!told) { told = true; GPLogNow("[MCP] message tap refused: %s", g_tapWhy); }
            return;
        }
        if (TapInstall()) { GPLogNow("[MCP] message tap installed: %d/%d slot-7 entries (%d thunks)", kTapSlotN, kTapSlotN, kTapFnN); Ev("tap", ",\"installed\":true,\"slots\":%d", kTapSlotN); }
        else { GPLogNow("[MCP] message tap NOT installed: %s", g_tapWhy); Ev("tap", ",\"installed\":false,\"why\":\"%s\"", g_tapWhy); }
    } else if (!want && g_tapInstalled) {
        const int n = TapRemove(false);
        GPLogNow("[MCP] message tap removed: %d/%d slot-7 entries restored", n, kTapSlotN);
        Ev("tap", ",\"installed\":false,\"restored\":%d", n);
    }
    if (g_tapInstalled && GetTickCount() - g_tapStatTick > 10000) {
        g_tapStatTick = GetTickCount();
        TapRateRoll(g_tapStatTick / 1000);
        // log + event only on change (v9.4 wrote both every 10 s: 360 events/h flushed flow/map/job events out of the ring)
        static DWORD sTot = 0xFFFFFFFF, sPeak = 0, sLast = 0, sOff = 0, sDrop = 0;
        const DWORD tot = (DWORD)g_tapTotal, off = (DWORD)g_tapOff, drop = (DWORD)g_tapDropped;
        if (tot == sTot && g_tapRatePeak == sPeak && g_tapRateLast == sLast && off == sOff && drop == sDrop) return;
        sTot = tot; sPeak = g_tapRatePeak; sLast = g_tapRateLast; sOff = off; sDrop = drop;
        GPLog("[MCP] tap: %u deliveries, peak %u/s, last %u/s, off-thread %u, dropped %u", (DWORD)g_tapTotal, g_tapRatePeak, g_tapRateLast,
              (DWORD)g_tapOff, (DWORD)g_tapDropped);
        Ev("tap", ",\"installed\":true,\"total\":%u,\"ratePeak\":%u,\"rateLast\":%u,\"offThread\":%u,\"dropped\":%u", (DWORD)g_tapTotal, g_tapRatePeak,
           g_tapRateLast, (DWORD)g_tapOff, (DWORD)g_tapDropped);
    }
}

static int H_MsgsPoll(GPRpcCall* c) {
    long long since = 0, max = 200, depthMax = 255;
    DWORD msg = 0, t = 0;
    long long type = -1, idx = -1;
    if (!PInt(c, "since", 0, 0xFFFFFFFFll, 0, &since) || !PInt(c, "max", 1, 1000, 200, &max) || !PInt(c, "depthMax", 0, 255, 255, &depthMax) ||
        !PInt(c, "type", -1, 173, -1, &type) || !PInt(c, "idx", -1, 0xFFFF, -1, &idx) || !PAddr(c, "msg", false, 0, &msg) || !PAddr(c, "t", false, 0, &t))
        return 0;
    const char* path = PStr(c, "path", 8);
    if (c->err) return 0;
    int pth = -1;
    if (path) {
        static const char* const kP[5] = {"send", "bcast", "fire", "gpig", "direct"};
        for (int k = 0; k < 5; k++) if (!strcmp(path, kP[k])) pth = k;
        if (pth < 0) return BadParam(c, "path", "send | bcast | fire | gpig | direct"), 0;
    }
    if (msg && msg <= 0xFFFF) msg |= kMsgBase;
    GPTapRec* recs = (GPTapRec*)HAlloc(sizeof(GPTapRec) * 2048);
    if (!recs) { CallError(c, E_INTERNAL, "out of memory"); return 0; }
    DWORD dropped = 0, head = 0;
    const int n = GPTapRead((DWORD)since, recs, 2048, &dropped, &head);
    JW* w = &c->res;
    JwObj(w);
    JwKI(w, "head", head);
    JwKI(w, "dropped", dropped);
    JwKB(w, "installed", g_tapInstalled != 0);
    JwKI(w, "offThread", g_tapOff);
    if (!g_tapInstalled) JwKS(w, "note", g_tapWanted ? (g_tapWhy[0] ? g_tapWhy : "installing at the next frame") : "[MCP] MessageTap is 0 (Settings tab, user only)");
    JwKey(w, "recs");
    JwArr(w);
    static const char* const kPath[5] = {"send", "bcast", "fire", "gpig", "direct"};
    int k = 0;
    for (int i = 0; i < n && k < max; i++) {
        const GPTapRec& r = recs[i];
        if ((msg && r.msg != msg) || (t && r.t != t) || (idx >= 0 && r.idx != idx) || (pth >= 0 && r.path != pth) || r.depth > depthMax) continue;
        const int ty = GPTrigTypeFromVt(r.vt);
        if (type >= 0 && ty != type) continue;
        JwObj(w);
        JwKI(w, "seq", r.seq);
        JwKI(w, "frame", r.frame);
        JwKH(w, "t", r.t);
        JwKI(w, "idx", r.idx);
        JwKS(w, "typeName", GPTrigTypeName(ty));
        JwKH(w, "msg", r.msg);
        JwKS(w, "path", kPath[r.path < 5 ? r.path : 4]);
        if (r.path == GPTAP_DIRECT) JwKH(w, "ret", r.retAddr);
        JwKI(w, "depth", r.depth);
        JwKey(w, "r");
        if (r.done) JwInt(w, r.r); else JwNull(w);
        JwEnd(w);
        k++;
    }
    JwEndA(w);
    JwEnd(w);
    HFree(recs);
    return 0;
}

// ============================================================================================
// Present: RPC drain (main thread), events, watcher, tap, janitor
// ============================================================================================
static void RunMain(GPRpcCall* c) {
    if (InterlockedCompareExchange(&c->state, CS_RUNNING, CS_QUEUED) != CS_QUEUED) { CallRelease(c, CF_MAIN_DONE); return; }
    int n = 0;
    const RpcMethod& m = Methods(&n)[c->mi];
    const int flow = GameFlowId();
    // Action log (review 2026-11-10): every ACT / RAW_WRITE call with its params, source [MCP], before its gates run
    if ((m.kind == RK_ACT || m.kind == RK_RAW_WRITE) && c->audit[0]) GPObjLogAudit("[MCP] #%u %s", c->serial, c->audit); // v9.5 misc: not mirrored to gforce_fix.log again (the arrival line is there)
    if (!g_wantServer || g_faultLatch) { // kill switch (review 2026-11-10): queued after Server off / the fault latch
        CallError(c, E_STOPPING, "%s: not run", g_faultLatch ? "the MCP server is latched off after faults" : "the MCP server was switched off in the overlay");
        JW* d = DataBegin(c); JwKB(d, "ran", false); DataEnd(c);
    } else if (OvFaultBlocks(m.kind)) { // v1.6 fix: the overlay latched off after the pipe accepted the call
        CallError(c, E_DISABLED, "%s: not run", kOvFaultWhy);
        JW* d = DataBegin(c); JwKS(d, "row", "overlay fault"); JwKB(d, "ran", false); DataEnd(c);
    } else if (m.kind == RK_ACT && !g_allowActions) {
        CallError(c, E_DISABLED, "actions are switched off in the overlay ([MCP] AllowActions = 0)");
        JW* d = DataBegin(c); JwKS(d, "row", "[MCP] AllowActions"); DataEnd(c);
    } else if (m.kind == RK_RAW_WRITE && !g_rawWrite) {
        CallError(c, E_DISABLED, "raw memory writes are switched off in the overlay ([MCP] RawWrite = 0)");
        JW* d = DataBegin(c); JwKS(d, "row", "[MCP] RawWrite"); DataEnd(c);
    } else if (m.feature >= 0 && !GPFeatureOk(m.feature)) {
        CallError(c, E_FEATURE, "feature '%s' is not available", GPFeatureName(m.feature));
        JW* d = DataBegin(c); JwKS(d, "feature", GPFeatureName(m.feature)); JwKS(d, "why", GPFeatureWhy(m.feature)); DataEnd(c);
    } else if ((m.flags & RF_FLOW3) && flow != 3) {
        CallError(c, E_STATE, "only while playing (game flow 3); now %d %s", flow, GPFlowName(flow));
        JW* d = DataBegin(c); JwKI(d, "flow", flow); JwKS(d, "flowName", GPFlowName(flow)); JwKS(d, "need", "Game (3)"); DataEnd(c);
    }
    if (c->err) { FinishFrom(c, CS_RUNNING); return; }
    g_cur = c;
    bool exc = false;
    const int r = RunHandlerSEH(m.fn, c, &exc);
    g_cur = NULL;
    InterlockedExchange(&g_rpcEnqueueId, 0);
    if (exc) {
        JwReset(&c->res);
        CallError(c, E_EXCEPTION, "exception in the handler (caught; nothing was queued after it)");
        if (g_cap.c == c) { g_cap.c = NULL; g_cap.stage = CAP_IDLE; InterlockedExchange(&g_capHide, 0); }
        NoteException(m.name);
        FinishFrom(c, CS_RUNNING);
        return;
    }
    if (r == 1 && !c->err) {
        InterlockedExchange(&c->state, m.thread == RT_CAPTURE ? CS_WAIT_FRAMES : CS_WAIT_TICK);
        return;
    }
    FinishFrom(c, CS_RUNNING);
}

static void DrainMain() {
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int k = 0; k < 16; k++) {
        GPRpcCall* c = NULL;
        EnterCriticalSection(&g_qCs);
        if (g_mainQn) { c = g_mainQ[0]; memmove(g_mainQ, g_mainQ + 1, sizeof(g_mainQ[0]) * (size_t)(g_mainQn - 1)); g_mainQn--; }
        LeaveCriticalSection(&g_qCs);
        if (!c) break;
        RunMain(c);
        QueryPerformanceCounter(&t1);
        const double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        if (ms > 3.0) {
            static DWORD last = 0;
            if (GetTickCount() - last > 10000) { last = GetTickCount(); GPLog("[MCP] drain took %.1f ms (rest waits for the next frame)", ms); }
            break;
        }
    }
}

// ---- mode / death / spawn watcher (10 Hz while a client polls those kinds) ----
struct WEnt { DWORD t, vt, mode; WORD idx; BYTE flags, gen; float hp; int type; };
enum { WF_USED = 1, WF_BODY = 2, WF_DEAD = 4, WF_CTRL = 8 };
enum { kWN = 4096 };
static WEnt g_w[kWN];
static BYTE g_wGen = 0;
static bool g_wPrimed = false;
static DWORD g_wMap = 0, g_wTick = 0;
static int g_wCount = 0;
struct WRead { DWORD vt, mode, cvt; float hp; BYTE flags; WORD idx; int type; };
static int WReadSEH(DWORD t, WRead* o) {
    __try {
        int ty = -1;
        if (!GPTrigValidEx(t, &ty) || !GPIsMOType(ty) || Rd(t + 0x100) != 0x1E000002) return 0;
        memset(o, 0, sizeof(*o));
        o->type = ty; o->vt = Rd(t); o->idx = Rw(t + 0x134);
        if (Rd(t + 0x110) & 2) o->flags |= WF_DEAD;
        const DWORD item = Rd(t + 0xE8);
        if (item >= 0x10000 && Rd(item + 0x14C) == t && !(Rw(item + 0x10) & 0x10)) {
            o->flags |= WF_BODY;
            const DWORD h = Rd(item + 0x144);
            const DWORD ctrl = h >= 0x10000 ? Rd(h + 0x510) : 0;
            if (ctrl >= 0x10000 && Rd(ctrl + 0x18) == h) {
                o->flags |= WF_CTRL;
                o->cvt = Rd(ctrl);
                const DWORD m = Rd(ctrl + 0x1C);
                o->mode = m ? Rd(m + 8) : 0xFFFFFFFF;
                o->hp = Rf(h + 0x5A4);
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
// open addressing, linear probing; the index uses the high bits of the Fibonacci product (review 2026-11-10: the old
// (t >> 4) * K & 4095 depended only on bits 4..15 of t). Entries are never zeroed in place (that broke probe chains,
// giving false "spawn" events): WatchTick rebuilds the table from the survivors after each pass.
static DWORD WHash(DWORD t) { return (t * 2654435761u) >> 20; } // 12 bits = kWN
static WEnt* WFind(DWORD t, bool add) {
    const DWORD h = WHash(t);
    for (int i = 0; i < kWN; i++) {
        WEnt& e = g_w[(h + (DWORD)i) & (kWN - 1)];
        if ((e.flags & WF_USED) && e.t == t) return &e;
        if (!(e.flags & WF_USED)) {
            if (!add || g_wCount >= kWN * 3 / 4) return NULL;
            memset(&e, 0, sizeof(e));
            e.t = t;
            e.flags = WF_USED;
            g_wCount++;
            return &e;
        }
    }
    return NULL;
}
static bool WatchVisitor(DWORD t, void* ctx) {
    (void)ctx;
    WRead r;
    if (WReadSEH(t, &r) != 1) return true;
    WEnt* e = WFind(t, true);
    if (!e) return true;
    const bool fresh = e->gen == 0 && e->vt == 0;
    char nb[48], ob[48];
    if (fresh) {
        e->vt = r.vt; e->idx = r.idx; e->type = r.type; e->mode = r.mode; e->hp = r.hp; e->flags = (BYTE)(WF_USED | r.flags); e->gen = g_wGen;
        if (g_wPrimed) Ev("spawn", ",\"t\":\"0x%08X\",\"idx\":%u,\"class\":\"%s\",\"dynamic\":%s", t, r.idx, GPTrigTypeName(r.type), r.idx ? "false" : "true");
        return true;
    }
    e->gen = g_wGen;
    if (e->vt != r.vt) { e->vt = r.vt; e->type = r.type; e->mode = r.mode; e->flags = (BYTE)(WF_USED | r.flags); return true; } // reused pointer
    if ((r.flags & WF_CTRL) && (e->flags & WF_CTRL) && r.mode != e->mode) {
        GPEnemyModeName(r.cvt, e->mode, ob, sizeof(ob));
        GPEnemyModeName(r.cvt, r.mode, nb, sizeof(nb));
        char eo[64], en[64];
        EscInto(eo, sizeof(eo), ob, 46);
        EscInto(en, sizeof(en), nb, 46);
        Ev("mode", ",\"t\":\"0x%08X\",\"idx\":%u,\"class\":\"%s\",\"old\":\"0x%08X\",\"new\":\"0x%08X\",\"oldName\":\"%s\",\"newName\":\"%s\"", t, r.idx,
           GPTrigTypeName(r.type), e->mode, r.mode, eo, en);
    }
    const char* how = NULL;
    if ((r.flags & WF_DEAD) && !(e->flags & WF_DEAD)) how = "dead_bit";
    else if (!(r.flags & WF_BODY) && (e->flags & WF_BODY)) how = "body_gone";
    else if ((r.flags & WF_CTRL) && (e->flags & WF_CTRL) && e->hp > 0.0f && !(r.hp > 0.0f)) how = "hp0";
    if (how) Ev("death", ",\"t\":\"0x%08X\",\"idx\":%u,\"class\":\"%s\",\"how\":\"%s\"", t, r.idx, GPTrigTypeName(r.type), how);
    e->mode = r.mode;
    e->hp = r.hp;
    e->flags = (BYTE)(WF_USED | r.flags);
    return true;
}
static void WatchTick() {
    const DWORD now = GetTickCount();
    if (!g_connected || (LONG)(now - (DWORD)g_watchUntil) > 0 || now - g_wTick < 100) return;
    g_wTick = now;
    const int flow = GameFlowId();
    const DWORD map = Rd(kMapHash);
    if (map != g_wMap || (flow != 3 && flow != 4)) { // new level / out of a level: forget everything, re-prime silently
        memset(g_w, 0, sizeof(g_w));
        g_wCount = 0;
        g_wPrimed = false;
        g_wMap = map;
        if (flow != 3 && flow != 4) return;
    }
    if (!GPFeatureOk(GF_LIVELIST)) return;
    g_wGen = (BYTE)(g_wGen == 255 ? 1 : g_wGen + 1); // never 0 (0 = a fresh entry)
    WalkSEH(WatchVisitor, NULL);
    // gone from the live list: forget (deaths were reported while they were visible). Rebuild from the survivors so every
    // probe chain stays intact.
    static WEnt keep[kWN];
    int nk = 0;
    for (int i = 0; i < kWN; i++)
        if ((g_w[i].flags & WF_USED) && g_w[i].gen == g_wGen) keep[nk++] = g_w[i];
    memset(g_w, 0, sizeof(g_w));
    g_wCount = 0;
    for (int i = 0; i < nk; i++) {
        WEnt* e = WFind(keep[i].t, true);
        if (e) *e = keep[i];
    }
    g_wPrimed = true;
}

// ---- v9.5 enemy begin: F12 job events ----
// One "job" event per phase change while a job runs, and one final event (done:true) per ended job whose text is its result
// (never ""): also for a job that started and ended inside one game tick (no running phase was ever visible at Present).
static void JobEvents(const char* job, const GPJobInfo& ji, char* sRun, size_t sRunCap, DWORD* sEnd, bool primed) {
    char e[200];
    if (!primed) { *sEnd = ji.endSeq; SCpy(sRun, sRunCap, ji.active ? ji.phase : ""); return; }
    if (ji.endSeq != *sEnd) { // a job ended since the last Present
        *sEnd = ji.endSeq;
        EscInto(e, sizeof(e), ji.result, 150);
        Ev("job", ",\"job\":\"%s\",\"text\":\"%s\",\"done\":true", job, e);
        sRun[0] = 0;
    }
    if (ji.active && strcmp(ji.phase, sRun)) {
        EscInto(e, sizeof(e), ji.phase, 150);
        Ev("job", ",\"job\":\"%s\",\"text\":\"%s\",\"done\":false", job, e);
        SCpy(sRun, sRunCap, ji.phase);
    }
}
// ---- v9.5 enemy end ----

static void EventsPresent() {
    static int sFlow = -100;
    static DWORD sMap = 0, sLock = 0xFFFFFFFF;
    static LONG sOpen = -1, sPin = -1, sFault = -1;
    static char sDorm[160] = "", sExp[160] = "", sJ[200] = "", sN[200] = "";
    static DWORD sDormEnd = 0, sExpEnd = 0; // v9.5 F12
    static bool sJobPrimed = false;
    const int flow = GameFlowId();
    const DWORD map = Rd(kMapHash);
    InterlockedExchange(&g_cFlow, flow);
    InterlockedExchange(&g_cMap, (LONG)map);
    InterlockedExchange(&g_cTick, (LONG)GetTickCount());
    if (flow != sFlow) {
        if (sFlow != -100) Ev("flow", ",\"old\":%d,\"new\":%d,\"oldName\":\"%s\",\"newName\":\"%s\"", sFlow, flow, GPFlowName(sFlow), GPFlowName(flow));
        sFlow = flow;
    }
    if (map != sMap) {
        if (sMap) { char e[96]; EscInto(e, sizeof(e), MapName(map), 80); Ev("map", ",\"old\":\"0x%08X\",\"new\":\"0x%08X\",\"name\":\"%s\"", sMap, map, e); }
        sMap = map;
    }
    GPLock lk;
    const bool have = GPLockGet(&lk);
    const DWORD ser = have ? lk.serial : 0;
    if (ser != sLock) {
        if (sLock != 0xFFFFFFFF) {
            char e[96];
            EscInto(e, sizeof(e), have ? lk.name : "", 60);
            if (have) Ev("focus", ",\"focused\":true,\"serial\":%u,\"t\":\"0x%08X\",\"idx\":%u,\"name\":\"%s\"", lk.serial, lk.t, lk.idx, e);
            else Ev("focus", ",\"focused\":false");
        }
        sLock = ser;
    }
    if (g_gpOpen != sOpen || g_gpPinned != sPin || g_gpFault != sFault) {
        if (sOpen >= 0) Ev("overlay", ",\"open\":%s,\"pinned\":%s,\"fault\":%s", g_gpOpen ? "true" : "false", g_gpPinned ? "true" : "false", g_gpFault ? "true" : "false");
        sOpen = g_gpOpen; sPin = g_gpPinned; sFault = g_gpFault;
    }
    char e[200];
    // v9.5 F12: phase changes + a final event with the result (the polled text incl. the elapsed time changed every 0.1 s and was
    // "" at the end; an instant job produced no event at all)
    GPJobInfo dji, xji;
    GPEnemyJobInfo(&dji);
    GPObjXJobInfo(&xji);
    JobEvents("dormant", dji, sDorm, sizeof(sDorm), &sDormEnd, sJobPrimed);
    JobEvents("experimental", xji, sExp, sizeof(sExp), &sExpEnd, sJobPrimed);
    sJobPrimed = true;
    GPPlayerApiState ps;
    GPPlayerApiGet(&ps);
    if (strcmp(ps.jmsg, sJ)) { EscInto(e, sizeof(e), ps.jmsg, 150); Ev("job", ",\"job\":\"jump\",\"text\":\"%s\"", e); SCpy(sJ, sizeof(sJ), ps.jmsg); }
    if (strcmp(ps.nmsg, sN)) { EscInto(e, sizeof(e), ps.nmsg, 150); Ev("job", ",\"job\":\"noclip\",\"text\":\"%s\"", e); SCpy(sN, sizeof(sN), ps.nmsg); }
}

static void Janitor() {
    const DWORD now = GetTickCount();
    for (int i = 0; i < kMaxCalls; i++) {
        GPRpcCall* c = &g_calls[i];
        if (c->state == CS_CANCELLED && (c->flags & CF_PIPE_DONE) && !(c->flags & CF_MAIN_DONE) && c->sx[7] && now - c->t0 > 30000)
            CallRelease(c, CF_MAIN_DONE); // its request never came back from the executor (left in a player slot, game quit ...)
        // at Present no TICK runs: a claimed call still RUNNING_TICK lost its report (a path without GPRpcOnReqDone)
        else if (c->state == CS_RUNNING_TICK && c != g_cur) {
            g_cur = c;
            GPRpcOnReqDone(c->serial, GPRD_RAN, E_INTERNAL, "the game tick ran the request but did not report a result (see log)");
        }
    }
    if (g_capLastUse && !g_cap.c && now - g_capLastUse > 30000) { CapReleaseDefault(); g_capLastUse = 0; }
}

static void StopActions(int code, const char* why); // settings section
void GPRpcPresent(IDirect3DDevice9* dev, bool overlayWanted) {
    if (!g_inited || GetCurrentThreadId() != g_mainTid) return;
    g_cur = NULL; // no assistant call is current between frames (a faulted TICK may have left one)
    InterlockedExchange(&g_lastPresent, (LONG)GetTickCount());
    InterlockedIncrement(&g_frame);
    g_overlayWantedNow = overlayWanted;
    static DWORD bbTick = 0;
    if (dev && GetTickCount() - bbTick > 1000) {
        bbTick = GetTickCount();
        IDirect3DSurface9* bb = NULL;
        D3DSURFACE_DESC d;
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb) {
            if (SUCCEEDED(bb->GetDesc(&d))) { g_bbW = (float)d.Width; g_bbH = (float)d.Height; }
            bb->Release();
        }
    }
    static bool sOvFault = false; // v1.6 fix: once, at the first Present after the overlay latched off (Fault / GPig_ImAssert)
    __try {
        if (g_gpFault && !sOvFault) {
            sOvFault = true;
            if (g_wantServer) GPLogNow("[MCP] %s: assistant actions and raw writes are refused, queued ones answered \"not run\"", kOvFaultWhy);
            Ev("fault", ",\"what\":\"overlay latched off: the MCP link is observe only until the game restarts\"");
            StopActions(E_DISABLED, kOvFaultWhy);
        }
        TapPresent();
        EventsPresent();
        if (g_wantServer) WatchTick();
        Janitor(); // first: a call left RUNNING_TICK by the last TICK is answered before new work
        AuditDrain(); // RAW-read / pipe-refused Action-log lines queued by the pipe thread
        DrainMain();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_cur = NULL;
        InterlockedExchange(&g_rpcEnqueueId, 0);
        NoteException("Present drain");
    }
}

bool GPRpcWantsFrame() { return g_inited && g_wantServer && g_connected; }

// ============================================================================================
// Overlay badge + Settings status (ImGui, main thread)
// ============================================================================================
void GPRpcDrawIndicator(float bbW, float bbH) {
    (void)bbH;
    if (!g_inited || !g_connected || bbW <= 0.0f) return;
    char client[64], remote[48], method[48];
    DWORD lastTick, actTick, rawTick, serial;
    EnterCriticalSection(&g_infoCs);
    SCpy(client, sizeof(client), g_info.client[0] ? g_info.client : (g_verified ? "bridge (no session)" : "bridge"));
    SCpy(remote, sizeof(remote), g_info.remote);
    SCpy(method, sizeof(method), g_info.lastMethod);
    lastTick = g_info.lastTick; actTick = g_info.lastActTick; rawTick = g_info.lastRawTick; serial = g_info.lastSerial;
    LeaveCriticalSection(&g_infoCs);
    const DWORD now = GetTickCount();
    char text[200];
    if (method[0])
        _snprintf_s(text, sizeof(text), _TRUNCATE, "MCP  %s%s%s  last: %s #%u (%u s)", client, remote[0] ? " @" : "", remote, method, serial,
                    (now - lastTick) / 1000);
    else
        _snprintf_s(text, sizeof(text), _TRUNCATE, "MCP  %s%s%s", client, remote[0] ? " @" : "", remote);
    const ImU32 col = (rawTick && now - rawTick < 10000) ? IM_COL32(255, 80, 70, 255)
                      : (actTick && now - actTick < 5000) ? IM_COL32(255, 190, 60, 255)
                      : g_info.client[0] ? IM_COL32(90, 230, 110, 255) : IM_COL32(160, 160, 160, 255);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float pad = 6.0f * GPOverlayScaleNow(), r = ts.y * 0.32f;
    const ImVec2 p0(bbW - ts.x - pad * 3.0f - r * 2.0f - 8.0f, 8.0f);
    const ImVec2 p1(bbW - 8.0f, 8.0f + ts.y + pad * 2.0f);
    dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 150), 4.0f);
    dl->AddCircleFilled(ImVec2(p0.x + pad + r, p0.y + pad + ts.y * 0.5f), r, col);
    dl->AddText(ImVec2(p0.x + pad * 2.0f + r * 2.0f, p0.y + pad), IM_COL32(235, 235, 235, 255), text);
}

void GPRpcDrawSettingsStatus() {
    if (!g_inited) { ImGui::TextDisabled("MCP: not initialised (needs the overlay and a game window)"); return; }
    RpcInfo in;
    EnterCriticalSection(&g_infoCs);
    in = g_info;
    LeaveCriticalSection(&g_infoCs);
    const char* st = !g_wantServer ? "off" : g_faultLatch ? "FAULT (3 exceptions in 10 s): switch Server off and on" : !g_listening ? "starting / pipe unavailable (see log)"
                     : g_connected ? (g_verified ? "bridge connected" : "client connected (no hello yet)") : "listening on \\\\.\\pipe\\gpigman";
    // v1.6: every line is always drawn ("-" when empty), so the Disconnect button and the [Debug] rows below never move
    // under the mouse when a client connects / leaves or a problem appears (project rule)
    if (g_faultLatch) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "  MCP server: %s", st);
    else ImGui::TextDisabled("  MCP server: %s", st);
    if (g_connected) ImGui::TextDisabled("  pipe client: %s pid %u%s", in.pipeImage, in.pipePid, in.autoPid ? " (auto-started)" : "");
    else ImGui::TextDisabled("  pipe client: -");
    if (in.client[0]) ImGui::TextDisabled("  session: %s @%s (%s)", in.client, in.remote[0] ? in.remote : "?", in.session);
    else ImGui::TextDisabled("  session: -");
    ImGui::TextDisabled("  bridge: %s", in.bridge[0] ? in.bridge : "-");
    ImGui::TextDisabled("  calls: %ld total, %ld in flight, last %s; message tap %s", (long)g_total, (long)g_inflight, in.lastMethod[0] ? in.lastMethod : "-",
                        g_tapInstalled ? "installed" : g_tapWanted ? (g_tapWhy[0] ? g_tapWhy : "pending") : "off");
    if (in.lastErr[0]) ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.3f, 1.0f), "  last problem: %s", in.lastErr);
    else ImGui::TextDisabled("  last problem: -");
    ImGui::BeginDisabled(!g_connected);
    if (ImGui::SmallButton("Disconnect client###mcpkick")) { InterlockedExchange(&g_kick, 1); SetEvent(g_evWake); }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Drops the bridge once (it reconnects within about 2 s unless Server is off). Turning Server off disconnects at once\n"
                          "and drops the assistant's queued actions.");
}

// ============================================================================================
// Settings appliers ([MCP] rows; main thread)
// ============================================================================================
// main thread: a waiting call is answered "not run" now (the pipe thread replies; a running one cannot exist here)
static void StopWaiting(GPRpcCall* c, LONG from, int code, const char* why) {
    if (InterlockedCompareExchange(&c->state, CS_RUNNING_TICK, from) != from) {
        if (c->state == CS_CANCELLED && !(c->flags & CF_MAIN_DONE)) CallRelease(c, CF_MAIN_DONE);
        return;
    }
    JwReset(&c->res);
    CallError(c, code, "%s: not run", why);
    JW* d = DataBegin(c);
    JwKB(d, "ran", false);
    DataEnd(c);
    FinishFrom(c, CS_RUNNING_TICK);
}
// Executor side: queued GPReqs of the assistant are purged and their calls answered (the player-slot request of a jump /
// noclip then finds no waiting call at its claim and is dropped without running).
static void StopActions(int code, const char* why) {
    GPQueuePurgeRpc();
    for (int i = 0; i < kMaxCalls; i++) {
        GPRpcCall* c = &g_calls[i];
        if (c->state == CS_FREE || (c->flags & CF_MAIN_DONE) || !c->sx[7]) continue;
        StopWaiting(c, CS_WAIT_TICK, code, why);
    }
}
static void StopAllCalls(int code, const char* why) { // main thread: nothing the assistant asked for runs after this
    StopActions(code, why);
    if (g_cap.c) CapFail(code, "%s", why);
    EnterCriticalSection(&g_qCs);
    GPRpcCall* q[kMaxMainQ];
    const int n = g_mainQn;
    for (int i = 0; i < n; i++) q[i] = g_mainQ[i];
    g_mainQn = 0;
    LeaveCriticalSection(&g_qCs);
    for (int i = 0; i < n; i++) StopWaiting(q[i], CS_QUEUED, code, why);
}
const char* GPRpcApplyServer(int on) {
    if (!g_inited) { InterlockedExchange(&g_wantServer, 0); return on ? "needs [Overlay] Enabled=1, a recognised game and the game window" : NULL; }
    if (on) {
        if (!g_wantServer || g_faultLatch) GPLogNow("[MCP] server ON (AllowActions=%d RawWrite=%d MessageTap=%d BridgeAutoStart=%d)", (int)g_allowActions,
                                                    (int)g_rawWrite, (int)g_tapWanted, (int)g_autoStart);
        InterlockedExchange(&g_faultLatch, 0);
        InterlockedExchange(&g_wantServer, 1);
    } else {
        if (g_wantServer) GPLogNow("[MCP] server OFF: client disconnected, queued assistant actions dropped");
        InterlockedExchange(&g_wantServer, 0);
        StopAllCalls(E_STOPPING, "the MCP server was switched off in the overlay");
    }
    SetEvent(g_evWake);
    return NULL;
}
const char* GPRpcApplyAllowActions(int on) {
    if (g_inited && (on != 0) != (g_allowActions != 0)) GPLogNow("[MCP] AllowActions = %d%s", on ? 1 : 0, on ? "" : " (observe only)");
    InterlockedExchange(&g_allowActions, on ? 1 : 0);
    if (!on && g_inited) StopActions(E_DISABLED, "[MCP] AllowActions was switched off"); // reads keep working
    return NULL;
}
const char* GPRpcApplyRawWrite(int on) {
    if ((on != 0) != (g_rawWrite != 0)) GPLogNow("[MCP] RawWrite = %d", on ? 1 : 0);
    InterlockedExchange(&g_rawWrite, on ? 1 : 0);
    return NULL;
}
const char* GPRpcApplyMessageTap(int on) {
    InterlockedExchange(&g_tapWanted, on ? 1 : 0);
    if (on && g_inited && !GPFeatureOk(GF_MSGTAP)) return GPFeatureWhy(GF_MSGTAP);
    return NULL; // installed / removed at the next Present (GPRpcPresent), never from the applier
}
const char* GPRpcApplyBridgeAutoStart(int on) {
    InterlockedExchange(&g_autoStart, on ? 1 : 0);
    if (g_evWake) SetEvent(g_evWake);
    return NULL;
}

// ============================================================================================
// Init / detach
// ============================================================================================
void GPRpcInit() {
    if (g_inited || !g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    g_heap = HeapCreate(0, 0, 0);
    if (!g_heap) { GPLogNow("[MCP] HeapCreate failed: MCP link unavailable"); return; }
    InitializeCriticalSection(&g_qCs);
    InitializeCriticalSection(&g_infoCs);
    InitializeCriticalSection(&g_evCs);
    LogRingReady();
    g_evWake = CreateEventW(NULL, FALSE, FALSE, NULL);
    memset(&g_pc, 0, sizeof(g_pc));
    g_pc.pipe = INVALID_HANDLE_VALUE;
    g_pc.ovC.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_pc.ovR.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_pc.ovW.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_evWake || !g_pc.ovC.hEvent || !g_pc.ovR.hEvent || !g_pc.ovW.hEvent) { GPLogNow("[MCP] CreateEvent failed: MCP link unavailable"); return; }
    LARGE_INTEGER qpc;
    QueryPerformanceCounter(&qpc);
    g_nonce = (DWORD)qpc.LowPart ^ (GetCurrentProcessId() << 16) ^ GetTickCount();
    g_srvStart = GetTickCount();
    GPTrigTypeFromVt(0); // builds the vtable index on the main thread (msgs.poll reads it on the pipe thread)
    ModuleRange("d3d9.dll", &g_selfLo, &g_selfHi);
    int n = 0;
    const RpcMethod* M = Methods(&n);
    g_nMethods = n;
    DWORD h = 2166136261u;
    for (int i = 0; i < n && i < (int)(sizeof(g_meta) / sizeof(g_meta[0])); i++) {
        if (!BuildMeta(M[i], &g_meta[i])) GPLogNow("[MCP] registry row %s refused by the self-test: %s", M[i].name, g_meta[i].why);
        const char* parts[2] = {M[i].name, M[i].params};
        for (int p = 0; p < 2; p++) for (const char* s = parts[p]; *s; s++) { h ^= (BYTE)*s; h *= 16777619u; }
        h ^= (DWORD)M[i].kind | ((DWORD)M[i].flags << 8); h *= 16777619u;
    }
    g_methodsHash = h;
    g_inited = true;
    HANDLE th = CreateThread(NULL, 0, GPRpcThread, NULL, 0, NULL);
    if (th) CloseHandle(th);
    else { GPLogNow("[MCP] pipe thread not created (%u): MCP link unavailable", GetLastError()); g_inited = false; return; }
    const ProxyConfig* pc = ProxyCfg();
    GPRpcApplyAllowActions((int)pc->mcpAllowActions);
    GPRpcApplyRawWrite((int)pc->mcpRawWrite);
    GPRpcApplyMessageTap((int)pc->mcpMessageTap);
    GPRpcApplyBridgeAutoStart((int)pc->mcpBridgeAutoStart);
    GPLog("[MCP] init: %d methods (hash 0x%08X), Server=%u AllowActions=%u RawWrite=%u MessageTap=%u BridgeAutoStart=%u", n, g_methodsHash, pc->mcpServer,
          pc->mcpAllowActions, pc->mcpRawWrite, pc->mcpMessageTap, pc->mcpBridgeAutoStart);
    if (pc->mcpServer) GPRpcApplyServer(1);
}

void GPRpcDetach() { // DllMain DLL_PROCESS_DETACH: memory writes only (no logging, no threads, no waits)
    if (g_tapInstalled) TapRemove(true);
}

// ============================================================================================
// The registry: ONE row per method (rpc.describe returns it; the bridge generates one MCP tool per row).
// Add a method = add a row here (+ its handler). Schemas: root object, additionalProperties false, no root combinators.
// ============================================================================================
#define P_OBJ(props, req) "{\"type\":\"object\",\"properties\":{" props "},\"required\":[" req "],\"additionalProperties\":false}"
#define P_NONE "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}"
#define S_ADDR(d) "{\"type\":[\"string\",\"integer\"],\"description\":\"" d " (\\\"0x...\\\" hex string or integer)\"}"
#define S_TARGET "\"target\":{\"type\":\"object\",\"description\":\"exactly one of {focus:true} (the shared focus = the glowing target; actions act on the focus only) | {idx:N, slot?:S} " \
    "(placed trigger index on this map) | {t:\\\"0x...\\\", fp:{vt,sub,idx,map}} (both from an earlier result; actions refuse a t without fp) | {aim:true, pick?} (best " \
    "candidate in the aim cone)\",\"properties\":{\"focus\":{\"type\":\"boolean\"},\"idx\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535}," \
    "\"slot\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":255},\"t\":{\"type\":\"string\"},\"fp\":{\"type\":\"object\"},\"aim\":{\"type\":\"boolean\"}," \
    "\"pick\":{\"type\":\"string\",\"description\":\"enemy = the best enemy in the aim cone; tab (default) = the Target tab's picker filter; things / enemies / logic / progression / containers / all / notspawned (placed enemies without a body)\"}},\"additionalProperties\":false}"
#define S_CONFIRM "\"confirm\":{\"type\":\"boolean\",\"description\":\"true = the second click of the overlay's two-click Really?\"}," \
    "\"dry_run\":{\"type\":\"boolean\",\"description\":\"true = only report the gate verdict, queue nothing\"}"

static const RpcMethod* Methods(int* n) {
    static const RpcMethod kRpc[] = {
    // ---- link ----
    {"rpc.hello", "Handshake (bridge only)", "First request of every pipe connection.",
     P_OBJ("\"proto\":{\"type\":\"integer\"},\"client\":{\"type\":\"string\"},\"version\":{\"type\":\"string\"},\"pid\":{\"type\":\"integer\"}", "\"proto\""),
     "{proto, server, gpigVersion, exeTs, pid, sigs, methodsHash, limits, serverNonce}", RK_READ, RT_PIPE, -1, 0, 1000, H_Hello},
    {"rpc.describe", "The method registry (bridge builds its MCP tools from it)",
     "Every method with summary, description, JSON schema, kind, thread, feature gate (enabled now + why), confirm rule and timeout.",
     P_NONE, "{proto, methodsHash, methods[], enums{flows, featureNames, eventKinds, enemyOps, objOps, keyRanges}}", RK_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_Describe},
    {"status", "GPigMAN health: version, signatures, features, MCP switches, cached flow/map",
     "Answered by the pipe thread, also while the game is loading. features[] lists every feature gate with the reason when refused.",
     P_NONE, "{gpigVersion, exeTs, sigs, features[], tickHooked, overlay, mcp, cached{flow,map,ageMs}, tap, calls}", RK_READ, RT_PIPE, -1, 0, 1000, H_Status},
    {"vr.status", "VR: config, gates, D3D9Ex device, size lock / switch, address space, last probe, stereo, tick timing, headset session, VR mode, VR limiter, head pose, Mooch steering, first person",
     "Pipe thread: answers also while the game loads or runs its device recovery. Read-only: Enter / Exit VR, recentre, size "
     "switches, the probe and stereo on / off are user-only (overlay Settings > VR). stereo = the dual-eye loop: state + why, "
     "patch sites R1..R7, fix site FL1 (FlareEyeFix: lens flares per eye), eye texture, frame counters, projection + "
     "self-test / asymmetry check, culling fov, R7 world pass, "
     "desktop mirror, timings (ms), logs. tick = per-second window on the Ex device (stereo on or off): ticks/s, limiter rate, "
     "and per part (update, render, present, proxyPresent, texCreate, texRelease, lock, unlock) calls and ms per second, per "
     "call and per tick. xr = the OpenXR session (phase, state, runtime, views, D3D11 device, swapchain, frame counters, "
     "timings). mode = the VR mode controller (state, why, eye-size target, the limiter target [0x90C290]). loop = the VR "
     "limiter at 0x6142FF (gate, armed, frames, rate, ms per frame part, eye waits, mirror busy, focus messages swallowed). "
     "views = the head pose on the world camera (latches, pose writes, head position / forward, IPD, sep, fovs per eye, "
     "cant, recentres, boomSource game / mooch / fp, fpKind fp / busy / frozen / none). mooch = the Mooch steering while "
     "he flies in VR (state off / wait / "
     "active / hold / releasing + why, signature gate, steer / view / shape, head yaw and pitch, the VR-owned yaw B "
     "(bodyYawDeg), heading / climb targets, Mooch's flight task, the camera rig, the cursor stick and its pin, mouse "
     "deltas, chase eye, release, counters; degrees, climb positive). fp = first-person Darwin (state off / active / busy / "
     "frozen / boom / cutscene / loading / mooch + why, signature gate with the all-fours stop rows, owner{Darwin, "
     "handler, camera / controller mode, motor functions with their modes}, stance{gate, wanted upright / fours, method, "
     "GPigMove / GPigDash modes, blocked, boost, postBoost, stick, timer, rule counters, the stay-stopped choice, the "
     "all-fours stop hold (held, why not, holds, clip-end bytes cleared / put back), zero-stick sprint holds, toggles "
     "cleared by a boost}, eye{source, targets, eased height / forward, root height raw / filtered, anchor, eye, casts and "
     "free lengths}, yaw{B, head yaw / pitch, adoptions}, rig{writes, shrink}, hide{count, gadget vtables, darwinCond, "
     "items[{item, joint}]}, blink, faults; degrees, world units). Also with [VR] Enabled=0 while FpStanceFlatTest=1 (stance "
     "only). body = Darwin's visible body (state off / idle / active / flat + why, the signature gate, parts mask / edit / "
     "shadow / flat, sites O1 / SH / W2 stock / ours / foreign, mode and wanted mode, shadow, darwinEntry stock / hidden / "
     "drawn, Darwin / renderer / instance / geometry, model{ok, why, the 6 segment hashes, head subtree and neck bone, arm "
     "subtrees}, bones{count, joint bones}, passEnable, buildPass 12 / 18, cpuSegs, mask{bits, passes, wipes, fallbacks, "
     "skips}, edits{set, writes, restores, o1Wraps, changedOnRestore, skips, backstops}, shadowWrap{want, passes, masked, "
     "gadgets, wipes}, gadgetsShown, eye{forward, fours}, flat{on, writes, why}, debug{mask, bone}, faults).",
     P_OBJ("\"section\":{\"type\":\"string\",\"enum\":[\"all\",\"config\",\"d3d9\",\"size\",\"va\",\"probe\",\"stereo\",\"tick\",\"xr\",\"mode\",\"loop\",\"views\",\"mooch\",\"fp\",\"body\"]}", ""),
     "{enabled, config{...}, gates[], d3d9{...}, size{...}, va{...}, probe{...}, stereo{...}, tick{...}, xr{...}, mode{...}, loop{...}, views{...}, mooch{...}, fp{...}, body{...}}", RK_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_VrStatus},
    // ---- observe ----
    {"state.get", "Game state now: flow, map, menu, player summary, focus, running jobs, camera",
     "Read at the Present hook (main thread). flow 3 = Game, 4 = Pause, 2 = Loading, 0x10 = front end. jobs = multi-tick actions in progress.",
     P_NONE, "{flow, flowName, map, mapName, menu, frame, overlay, player, focus, jobs, camera}", RK_READ, RT_PRESENT, -1, 0, 1000, H_StateGet},
    {"player.get", "Player: position, yaw, HP (Darwin, Mooch), lives, god / infinite lives, noclip",
     "In a level only.", P_NONE, "{player{...}, god, infLives, noclip, undoDepth}", RK_READ, RT_PRESENT, GF_PANEL_PLAYER, 0, 1000, H_PlayerGet},
    {"inventory.get", "Inventory items (hash, name, count, max, category)", "cat 0..5 filters one inventory array.",
     P_OBJ("\"cat\":{\"type\":\"integer\",\"minimum\":-1,\"maximum\":5}", ""), "{lives, livesMax, items[]}", RK_READ, RT_PRESENT, GF_PANEL_INV, 0, 1000, H_InventoryGet},
    {"focus.get", "The shared GPigMAN target focus (what glows in game)", "Pipe thread; the same focus as the overlay's Target tab. Every action acts on it.",
     P_NONE, "{focused, t, fp, type, typeName, mo, name, serial}", RK_READ, RT_PIPE, -1, 0, 1000, H_LockGet},
    {"triggers.list", "List live triggers (runtime-created included) with filters, sorted by distance",
     "family = two-letter class prefix (MO enemies/appliances, TR logic, OB objects, CO doors, PL player points, ...). tag = enemy state, "
     "tier = Level logic tier. Rows carry t + fp for target:{t,fp}.",
     P_OBJ("\"family\":{\"type\":\"string\"},\"types\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"name\":{\"type\":\"string\"},"
           "\"radius\":{\"type\":\"number\",\"minimum\":0},\"state\":{\"type\":\"string\",\"enum\":[\"awake\",\"asleep\",\"dead\",\"any\"]},"
           "\"sort\":{\"type\":\"string\",\"enum\":[\"dist\",\"idx\"]},\"offset\":{\"type\":\"integer\",\"minimum\":0},"
           "\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":200}", ""),
     "{total, listed, rows[{t, fp, idx, slot, type, typeName, pos, dist, state, body, tag?, tier?}]}", RK_READ, RT_PRESENT, GF_LIVELIST, RF_BIGRESULT, 1000, H_TriggersList},
    {"triggers.near", "What the player aims at: the Target tab's picker rows (Aim cone source) for a filter",
     "pick = the picker filter (default: the tab's current one). Rows carry t; focus.set one of them before acting on it.",
     P_OBJ("\"pick\":{\"type\":\"string\",\"description\":\"tab (default) = the Target tab's picker filter; things / enemies / logic / progression / containers / all / notspawned (placed enemies without a body)\"}", ""),
     "{ok, why?, rayOk, pick, candidates[{t, idx, type, typeName, name?, dist, angDeg, body, scanTarget, state?, tag?, tier?}]}", RK_READ, RT_PRESENT, GF_PANEL_TRIG, 0, 1000, H_TriggersNear},
    {"triggers.find", "Find a placed trigger by its record index (#idx) on this map",
     "Several hits = the index exists in several sub-maps (slot).",
     P_OBJ("\"idx\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":12}", "\"idx\""),
     "{total, hits[{t, fp, type, typeName, slot, dist}]}", RK_READ, RT_PRESENT, GF_LIVELIST, 0, 1000, H_TriggersFind},
    {"entity.get", "Everything about one trigger: object (state, d0..d15, links, body, script procs), enemy, level logic",
     "sections limits the parts. The enemy part (MO_ only) lists the registered modes with the same gates as the Target tab.",
     P_OBJ(S_TARGET ",\"sections\":{\"type\":\"array\",\"items\":{\"type\":\"string\",\"enum\":[\"object\",\"enemy\",\"logic\"]}}", "\"target\""),
     "{target, object?, enemy?, logic?}", RK_READ, RT_PRESENT, -1, RF_BIGRESULT, 1000, H_EntityGet},
    {"entity.actions", "The action rows for one trigger (enemy ops, modes, object ops) with enabled / why / confirm",
     "Keys go to entity.invoke. Enemy, mode and catalog message rows (section actions = the Target tab's Actions table incl. Open / Close / "
     "Unlock, Disable (0xF0021) / Enable (0xF0022), Unload area (0xF1000); section messages = its Messages table) use the Target tab's own gates and "
     "two-click rules; the other object rows are two-click from the assistant. Sleep / Remove body rows carry the engine warnings. Disabled rows say "
     "why. Every action acts on the focus only: rows of an unfocused target are disabled (focus.set first). section object (or none) = all object rows; section vision = the Vision rows (keys 0xC0000..0xC0003).",
     P_OBJ(S_TARGET ",\"section\":{\"type\":\"string\",\"enum\":[\"enemy\",\"object\",\"actions\",\"messages\",\"vision\"]}", "\"target\""),
     "{target, focused, rows[{key, section, label, note?, enabled, why?, confirm, confirmWhy?, value, feature}]}", RK_READ, RT_PRESENT, -1, RF_BIGRESULT, 1000, H_EntityActions},
    {"level.logic", "Level-logic tier of a trigger (GATE / STEP / PHYS / PUZZLE / ...) or every entry of this map",
     "Static per-map tables (27 campaign maps) keyed by map + record index.",
     P_OBJ(S_TARGET ",\"map\":{\"type\":\"boolean\"}", ""), "{target, logic} | {map, entries[]}", RK_READ, RT_PRESENT, GF_LEVELLOGIC, RF_BIGRESULT, 1000, H_LevelLogic},
    {"level.maps", "Map list: the 27 campaign maps (file hash + label), then the mounted developer maps (dev:true)",
     "Campaign part = static table; dev part = the proxy's main-thread cache of the msc_leveld rows the campaign table does not know, whose map file is mounted (engine name text), empty until the table is loaded.",
     P_NONE, "{maps[{hash, label, dev?, entrance?, level?}], devTable, devListed, devNoFile}", RK_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_LevelMaps},
    {"camera.get", "World camera: eye, target, up, forward; view-projection validity; display / back-buffer size", "",
     P_NONE, "{eye, target, up, fwd, vpValid, display, bb}", RK_READ, RT_PRESENT, GF_HL_BOX, 0, 1000, H_CameraGet},
    {"world.project", "Project world points to the screen (bb = back-buffer px, display = game px, norm = 0..1)", "Uses the frame's VP snapshot.",
     P_OBJ("\"points\":{\"type\":\"array\",\"maxItems\":64,\"items\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}}},"
           "\"space\":{\"type\":\"string\",\"enum\":[\"bb\",\"norm\",\"display\"]}", "\"points\""),
     "{space, pts[{x, y, depth, onScreen, behind}]}", RK_READ, RT_PRESENT, GF_HL_BOX, 0, 1000, H_WorldProject},
    {"settings.get", "Every gforce_fix.ini option (value now, staged, default, range, live?) + proxy runtime state",
     "assistant = settings.set may change the row; assistantWhy = why it is user-only.",
     P_OBJ("\"section\":{\"type\":\"string\"}", ""), "{rows[], runtime{...}}", RK_READ, RT_PRESENT, -1, RF_BIGRESULT, 1000, H_SettingsGet},
    {"log.tail", "gforce_fix.log lines (since = last seq seen)", "Pipe thread. grep = plain substring.",
     P_OBJ("\"since\":{\"type\":\"integer\",\"minimum\":0},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":200},\"grep\":{\"type\":\"string\"}", ""),
     "{head, dropped, lines[{seq, text}]}", RK_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_LogTail},
    {"events.poll", "Event stream since a seq: flow/map/focus/overlay/action/job/mode/death/spawn/settings/tap/rpc/fault",
     "Returns events with seq > since (since 0 = the newest max, with kinds the newest max of those kinds). Polling mode/death/spawn (or no kinds) turns the 10 Hz enemy watcher on for 30 s. "
     "spawner = the spawner's records: what spawned / gone / dropped with rec (the spawn.list record id), class, t, idx, pos and src mcp | ui.",
     P_OBJ("\"since\":{\"type\":\"integer\",\"minimum\":0},\"kinds\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},"
           "\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":500}", ""),
     "{head, dropped, events[{seq, ms, frame, kind, ...}]}", RK_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_EventsPoll},
    {"msgs.poll", "Engine trigger messages recorded by the slot-7 tap ([MCP] MessageTap=1, user only)",
     "path = send (SendMessage 0x46D660) / bcast (Broadcast 0x46D6D0) / fire (FireOutput 0x46FC90) / gpig (GPigMAN) / direct; r = the "
     "receiver's result (null while it runs).",
     P_OBJ("\"since\":{\"type\":\"integer\",\"minimum\":0},\"msg\":" S_ADDR("message id") ",\"t\":" S_ADDR("receiver") ","
           "\"type\":{\"type\":\"integer\"},\"idx\":{\"type\":\"integer\"},\"path\":{\"type\":\"string\",\"enum\":[\"send\",\"bcast\",\"fire\",\"gpig\",\"direct\"]},"
           "\"depthMax\":{\"type\":\"integer\",\"minimum\":0},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":1000}", ""),
     "{head, dropped, installed, offThread, recs[{seq, frame, t, idx, typeName, msg, path, depth, r}]}", RK_READ, RT_PIPE, GF_MSGTAP, RF_BIGRESULT, 1000, H_MsgsPoll},
    {"frame.capture", "Screenshot of the game (BGRX8 pixels, the bridge returns an image)",
     "overlay:false (default) hides GPigMAN's overlay for one frame. width 64..1920 (default 960), crop = {x,y,w,h} fractions; "
     "the width is lowered so that w x h x 4 stays within the 16 MiB pipe limit.",
     P_OBJ("\"width\":{\"type\":\"integer\",\"minimum\":64,\"maximum\":1920},\"overlay\":{\"type\":\"boolean\"},"
           "\"crop\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},\"w\":{\"type\":\"number\"},\"h\":{\"type\":\"number\"}}}", ""),
     "{w, h, stride, format:BGRX8, srcW, srcH, crop, frame, flow, map, overlay, ms, bin:true} + pixels", RK_READ, RT_CAPTURE, GF_OVERLAY, 0, 2500, H_FrameCapture},
    {"vr.capture", "Image of the stereo eye texture (left | right) or the HUD panel picture (BGRX8 pixels, the bridge returns an image)",
     "part sbs (default) | left | right | hud (the HUD panel target: premultiplied colour over black; needs a headset session or [VR] PanelFlatTest=1); width 64..1920 (default 960); crop = {x,y,w,h} fractions of the part; the width is "
     "lowered so that w x h x 4 stays within the 16 MiB pipe limit. Read-only.",
     P_OBJ("\"part\":{\"type\":\"string\",\"enum\":[\"sbs\",\"left\",\"right\",\"hud\"]},\"width\":{\"type\":\"integer\",\"minimum\":64,"
           "\"maximum\":1920},\"crop\":{\"type\":\"object\",\"properties\":{\"x\":{\"type\":\"number\"},\"y\":{\"type\":\"number\"},"
           "\"w\":{\"type\":\"number\"},\"h\":{\"type\":\"number\"}}}", ""),
     "{w, h, stride, format:BGRX8, srcW, srcH, part, eye{w,h,gen,stamp,fresh}, crop, frame, flow, map, ms, bin:true} + pixels",
     RK_READ, RT_CAPTURE, -1, 0, 2500, H_VrCapture},
    // ---- act ----
    {"focus.set", "Focus a target (it glows; the overlay's Target tab and the assistant share this focus)", "Flow 3/4. Every action acts on the focus only, so focus first.",
     P_OBJ(S_TARGET ",\"dry_run\":{\"type\":\"boolean\"}", "\"target\""), "{focused, t, fp, ...}", RK_ACT, RT_PRESENT, GF_PANEL_TRIG, RF_DRYRUN, 1000, H_LockSet},
    {"focus.clear", "Clear the shared focus (the Target tab's Release)", "Also stops a Make dormant / Revive / Respawn job running on it.", P_NONE,
     "{wasFocused, jobsCancelled}", RK_ACT, RT_PRESENT, -1, 0, 1000, H_LockClear},
    {"entity.invoke", "Run one entity.actions row (enemy op, mode switch, message, data write, script proc, lifecycle, visual)",
     "key from entity.actions; value / args as the row says. The target must be the focus (focus.set first). confirm_required -> re-call "
     "with confirm:true only if the reason is acceptable. Runs on the next game tick with the overlay's gates; the result carries the "
     "Action log lines.",
     P_OBJ(S_TARGET ",\"key\":" S_ADDR("row key") ",\"value\":{\"type\":[\"string\",\"integer\",\"number\"],\"description\":\"row value (\\\"0x...\\\" hex "
           "string or integer; the Vision rows 0xC0000..0xC0002 take a plain number: metres / degrees)\"},\"args\":{\"type\":\"array\",\"maxItems\":3,\"items\":{\"type\":\"integer\"}},"
           "\"seconds\":{\"type\":\"number\",\"minimum\":0,\"maximum\":60},\"sticky\":{\"type\":\"boolean\"},\"blind\":{\"type\":\"boolean\"}," S_CONFIRM,
           "\"target\",\"key\""),
     "{outcome: done|started, text, log[]}", RK_ACT, RT_TICK, -1, RF_CONFIRM_MAYBE | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_EntityInvoke},
    {"entity.message", "Send a trigger message to the focused target (raw id: always two clicks)", "msg 0x4108xxxx or its low 16 bits. The tick keeps every hard gate.",
     P_OBJ(S_TARGET ",\"msg\":" S_ADDR("message id") "," S_CONFIRM, "\"target\",\"msg\""), "{outcome, text, log[]}", RK_ACT, RT_TICK, GF_OBJ_MSGS,
     RF_CONFIRM_ALWAYS | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_EntityMessage},
    {"entity.mode", "Switch the focused enemy's controller mode (registered modes only, Target-tab gates)", "mode = full id or its low 12 bits.",
     P_OBJ(S_TARGET ",\"mode\":" S_ADDR("mode id") "," S_CONFIRM, "\"target\",\"mode\""), "{outcome, text, log[]}", RK_ACT, RT_TICK, GF_ENEMY_MODES,
     RF_CONFIRM_MAYBE | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_EntityMode},
    {"enemy.op", "Focused enemy's state action: saberlize, dormant, freeze, ally, kill, stun, device power, ... (Target-tab rules)",
     "The target must be the focus. seconds = stun length (0 = engine default); sticky = dormant across respawn; value for the size-checked "
     "field ops. weaponise = saberlize, hold / release = freeze / unfreeze (AI hold flag 697; not the focus Release = focus.clear). "
     "stun = the class's own stun route: a mode that ignores the stun task stays as it is (watch the action events for the verdict); "
     "force_stun = the class's Stunned mode entered directly (+ its stun task), always two-click, only where the generated tables name one.",
     P_OBJ(S_TARGET ",\"op\":{\"type\":\"string\",\"enum\":[\"weaponise\",\"saberlize\",\"dormant\",\"hold\",\"freeze\",\"release\",\"unfreeze\",\"ally\",\"unally\",\"kill\",\"clear_stored\","
           "\"stun\",\"unstun\",\"force_stun\",\"device_off\",\"device_on\",\"instant_weaponise\",\"berserk_allied\",\"berserk_hostile\",\"egg_walk\",\"blender_live\",\"coffee_arm\",\"iron_f5\"]},"
           "\"value\":{\"type\":\"integer\"},\"seconds\":{\"type\":\"number\",\"minimum\":0,\"maximum\":60},\"sticky\":{\"type\":\"boolean\"},"
           "\"blind\":{\"type\":\"boolean\"}," S_CONFIRM, "\"target\",\"op\""),
     "{outcome: done|started, text, log[]}", RK_ACT, RT_TICK, GF_ENEMY_OPS, RF_CONFIRM_MAYBE | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_EnemyOp},
    {"player.action", "Player: refill / set HP, set lives, god mode, infinite lives, give gadgets / upgrades, refill ammo, open Level Select",
     "who 0 = Darwin, 1 = Mooch. commit = also store the inventory snapshot. level_select_open: front end only.",
     P_OBJ("\"op\":{\"type\":\"string\",\"enum\":[\"hp_refill\",\"hp_set\",\"lives_set\",\"god\",\"inf_lives\",\"give_gadgets\",\"give_upgrades\","
           "\"refill_ammo\",\"level_select_open\"]},\"value\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":999},\"who\":{\"type\":\"integer\","
           "\"minimum\":0,\"maximum\":1},\"on\":{\"type\":\"boolean\"},\"commit\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"}", "\"op\""),
     "{outcome, text, log[]}", RK_ACT, RT_TICK, -1, RF_DRYRUN, 3500, H_PlayerAction},
    {"jump.to", "Jump the player next to the focused target (GPigMAN Jump to; never the engine teleport)",
     "The target must be the focus (focus.set first). A level exit / killzone at the landing spot answers confirm_required; force = land 1 m "
     "above it without a floor: offered only after a jump found no safe floor (15 s), always confirm:true.",
     P_OBJ(S_TARGET ",\"force\":{\"type\":\"boolean\"}," S_CONFIRM, "\"target\""), "{outcome, text, log[]}", RK_ACT, RT_TICK, GF_JUMPTO,
     RF_CONFIRM_MAYBE | RF_DRYRUN | RF_FLOW3, 4000, H_JumpTo},
    {"jump.undo", "Undo the last jump (8 deep)", "", P_OBJ(S_CONFIRM, ""), "{outcome, text, log[]}", RK_ACT, RT_TICK, GF_JUMPTO, RF_DRYRUN | RF_FLOW3, 4000, H_JumpUndo},
    {"noclip.toggle", "Noclip on / off (Darwin only)", "on omitted = toggle.", P_OBJ("\"on\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"}", ""),
     "{outcome, text, log[]}", RK_ACT, RT_TICK, GF_NOCLIP, RF_DRYRUN | RF_FLOW3, 4000, H_Noclip},
    {"rdv.drive", "Drive RDV on / off: Darwin drives the RDV vehicle on any map (in memory only); off also leaves the game's own RDV",
     "on omitted = toggle. The tick loads IO_RDV on first use, creates the RDV task, gives 50 missile ammo and verifies within 10 "
     "ticks (outcome started; the result lines are action events). on:false leaves this drive or the game's own RDV (m_rdv1 / "
     "m_rdv2): vehicle removed, Darwin's shape, helmet and Saberlizer overlay back, RDV effects deleted. keep_on_death = the "
     "respawn recreates the RDV (drive: experimental; leaving the game's RDV: false writes h+0x26D0 = 0). dry_run = the gate "
     "verdict plus state / status / rdv (what a leave acts on: drive_rdv, game, none).",
     P_OBJ("\"on\":{\"type\":\"boolean\"},\"keep_on_death\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"}", ""),
     "{outcome, text, log[]} | dry_run: {dryRun, wouldQueue, state, status, rdv}", RK_ACT, RT_TICK, -1, RF_DRYRUN | RF_FLOW3, 4000, H_RdvDrive},
    {"missiles.hold", "Missiles on foot: hold / release the missile key (hold = lock on along the aim, release = fire)",
     "Darwin fires the RDV's homing missiles on foot. on:true = the key is held: the next game ticks switch the launcher on "
     "(the helmet stays) and lock on to living enemies under the aim (up to 4, one per tick, at most the missile ammo); it "
     "stays held for 5 s after the last on:true. on:false = released: the next tick fires one missile per lock (no lock = "
     "nothing; released:false = no hold to release). Only on:false fires: a hold that runs out, the [MCP] kill switch and the "
     "user's Cancel in the Player tab drop the locks without firing. The lock and fire lines are action events; read "
     "missiles.state for locks / ammo. Refused without ammo, in an RDV, as Mooch, while dying, under a control lock or in "
     "noclip. dry_run = the gate verdict.",
     P_OBJ("\"on\":{\"type\":\"boolean\"},\"dry_run\":{\"type\":\"boolean\"}", "\"on\""),
     "{outcome, released (on:false), text, state, locks, maxLocks, ammo, mcpHold, why, status} | dry_run: {dryRun, wouldHold | wouldRelease, ...}", RK_ACT, RT_PRESENT, -1,
     RF_DRYRUN | RF_FLOW3, 1000, H_MissilesHold},
    {"missiles.state", "Missiles on foot: state, locks, ammo, launcher and helmet gadget fields, deflects, sounds",
     "Read-only. lockList[].verdict = what a missile hit does to the locked enemy (e.g. 'deflects from the front'; '' = takes "
     "damage). deflect = the deflect guard's counters since its window opened. sounds: mode graft / standin / off "
     "([Player] MissileSounds), rdvBank (1 loaded, 0 none, -1 not decided), graftActive, standins, the ids that play, and "
     "graft{state, installed, node, origHdr, newHdr, sizes, src, sfx, waves, bytes, why}.", P_NONE,
     "{available, state, locks, maxLocks, ammo, mcpHold, why, status, key, lockAny, ammoMax, lockList[{handle, item, name, enemy, "
     "verdict, pos}], deflect{available, windowLeft, watched, tracked, deflected, released, expired}, sounds{available, mode, "
     "rdvBank, graftActive, standins, lock, fire, boom, flight, scriptsSet, scriptsFound, graft{state, installed, want, sigsOk, "
     "node, curHdr, origHdr, newHdr, origSize, newSize, rows, builds, srcState, src, sfx, elements, waves, bytes, buf, bufBytes, "
     "why}}, launcher{ptr, index, mode, prevMode, item, joint, state658, ammoMirror67C, cooldown698, count720, targets754, "
     "owned}, goggle{ptr, mode, item}, firstActiveGadget}", RK_READ, RT_PRESENT, -1, 0, 1000, H_MissilesState},
    {"sound.banks", "Sound banks: the audio bank list (bank, slot, state, header, sfx count) and the missile sound graft",
     "Read-only. nodes[] in lookup order: the engine plays an sfx from the first node in state 4 (loaded) whose header holds "
     "it. graft = true on the speech bank 0x2D500069 while its header is the grafted copy that adds the RDV missile sounds "
     "([Player] MissileSounds graft).", P_NONE,
     "{readable, bm, enabled, active, nodes[{order, node, bank, slot, state, base, header, headerSize, dataSize, sfx, voices, "
     "gain, graft}], graft{...as missiles.state sounds.graft}}", RK_READ, RT_PRESENT, -1, 0, 1000, H_SoundBanks},
    {"settings.set", "Change one LIVE tuning option now (never saved; only rows settings.get marks assistant:true)",
     "Same applier and log as the Settings tab. Allowlist: FOV / HUD / menu safe area, frame limit + 120 fps fixes, camera "
     "distance, jump distances, noclip speed / boost / exit, overlay scale + highlight, VR test fov / test eye distance / "
     "culling margin / glow, sign text, refraction, projected decals and the same clear in both eyes (GlowEyeFix, "
     "PolyEyeFix, RefractEyeFix, ProjEyeFix, FadeEyeFix), lens flare strength in eye mode (FlareAlphaVR), VR world "
     "scale, the Mooch steering tuning (the two "
     "choice rows by number: MoochPitchShape 0 catchup / 1 offset, MoochChaseYaw 0 view / 1 flight), the first-person "
     "tuning (FpFoursAutoUpSec, FpEyeHeight, FpFoursEyeHeight, FpEyeForward, FpFoursEyeForward, FpStanceEaseSec, "
     "FpEyeSmoothSec, FpLeanMax, FpLeanMaxUp, FpBlinkMs, FpBlinkJump, FpTurnGain, FpRigShrink, FpMoochHideDist), the body's "
     "headless eye forward and the flat test's debug rows (FpBodyEyeForward, FpBodyDebugMask 0 .. 63, FpBodyDebugBone 0 .. "
     "34 or 255 = off), the missiles' deflect "
     "limits (MissileDeflectBounces / Homing / Life) and stand-in sound ids (MissileSoundLock / Fire / Boom / Flight: 0 or an "
     "sfx id 0x2D7xxxxx). User-only (refused): "
     "[MCP], [Spawn] (the spawner master switch), [Debug] (incl. the "
     "gforce_fix.log audit log), [Levels] Log, [Target] ExperimentalActions, JumpConfirmDanger, the noclip exit / killzone "
     "blocks, BlockInput, the other [VR] rows (device, size, probe, stereo on / off, desktop mirror, noise, lens "
     "flares (FlaresInVR), MoochSteer, "
     "MoochView, FirstPerson, FpUpright, the first-person choices, FpFoursClearOnBoost, FpPostBoostRun, FpStanceFlatTest, "
     "FoursKey, FpBody, FpShadow, FpBodyJetpack, FpBodyFlatTest), MissileLockAny / MissileLockImmune / MissileSounds, keys, text, other choice lists, colours, restart / reset "
     "rows.",
     P_OBJ("\"section\":{\"type\":\"string\"},\"key\":{\"type\":\"string\"},\"value\":{\"type\":\"number\"},\"dry_run\":{\"type\":\"boolean\"}",
           "\"section\",\"key\",\"value\""), "{outcome, value}", RK_ACT, RT_PRESENT, -1, RF_DRYRUN, 1000, H_SettingsSet},
    {"jobs.cancel", "Stop the running multi-tick jobs (Make dormant, experimental)", "= the Target tab's Cancel jobs.", P_NONE, "{dormantCancelled, experimentalCancelled}",
     RK_ACT, RT_PRESENT, -1, 0, 1000, H_JobsCancel},
    {"overlay.toast", "Show a short message to the player in game (prefixed [MCP])", "",
     P_OBJ("\"text\":{\"type\":\"string\",\"maxLength\":120},\"kind\":{\"type\":\"string\",\"enum\":[\"info\",\"good\",\"bad\"]}", "\"text\""),
     "{outcome}", RK_ACT, RT_PRESENT, GF_OVERLAY, 0, 1000, H_Toast},
    // ---- spawner (v9.5 spmcp; H_Spawn* above the registry) ----
    {"spawn.list", "Spawner: classes with verdicts (ok / two-click / hard block), master switch, spawned records",
     "Works with the spawner off. enabled = the user's [Spawn] Enabled switch: spawn.create / spawn.despawn / spawn.putback are refused with disabled_by_user while it is 0 "
     "(only the user turns it on, in Settings > Spawn). classes[]: name (MO_...), gate = ok | two_click | hard_block (generated verdict; a hard block is a proven crash site "
     "without a parent squad: blocked says why the class cannot be spawned), why, spawnable. With class + variants:true each class lists its variants (the spawn.create "
     "variant labels). squads[] = live parent squads (spawn.create squad). records[] = what the spawner made: record = the id of spawn.despawn (own spawns) / "
     "spawn.putback (placed enemies spawned early); t + fp go to focus.set.",
     P_OBJ("\"class\":{\"type\":[\"string\",\"integer\"],\"description\":\"one class: its name (MO_Mouse or Mouse) or type-table index\"},"
           "\"variants\":{\"type\":\"boolean\",\"description\":\"list the variants of each listed class (default: only when class is given; in a level only)\"},"
           "\"records\":{\"type\":\"boolean\",\"description\":\"list the spawner records (default true)\"}", ""),
     "{enabled, enabledWhy, status, fault, verdictsTrusted, flow, inLevel, features{core, clone, squad, aim, placed}, settings{placement, maxAlive, keepWhenAreaUnloads}, alive, "
     "jobRunning, job?, last?, classes[{name, nice?, typeIdx, sub, verdict, gate, why, experimental, needsSquad, squadSub?, inLevel?, placedHere?, squadAvail?, blocked, "
     "spawnable, variants?[{idx, label, kind, note, srcIdx?}]}], squads[{idx, name, sub, awake}], recordsMax, records[{record, kind, undo, class, name, t, fp, idx, srcIdx?, "
     "live, gone, goneWhy | state, busy, dist}]}",
     RK_READ, RT_PRESENT, -1, RF_BIGRESULT, 1000, H_SpawnList},
    {"spawn.create", "Spawn an enemy of a class at the crosshair, next to the focus or in front of you",
     "Needs the user's [Spawn] Enabled switch (spawn.list enabled) and game flow 3. Same gates as the overlay's Spawn button: a squad-bound class without its parent squad is a "
     "hard block (a proven crash site, refused with its address); two-click classes, spots and the MaxAlive cap answer confirm_required with the reason: re-call with "
     "confirm:true only if it fits what the user asked. dry_run = the gate verdict, nothing queued. Runs on the next game tick; the result carries record (the id for "
     "spawn.despawn), target {t, fp} and pos, and the new enemy is focused. Events: kind spawner.",
     P_OBJ("\"class\":{\"type\":[\"string\",\"integer\"],\"description\":\"class name from spawn.list (MO_Mouse or Mouse) or its type-table index\"},"
           "\"variant\":{\"type\":[\"string\",\"integer\"],\"description\":\"variant label or index from spawn.list (default 0 = the class default)\"},"
           "\"placement\":{\"type\":\"string\",\"enum\":[\"crosshair\",\"focus\",\"front\"],\"description\":\"crosshair = the game's aim ray, focus = next to the focused target, "
           "front = 4 m ahead of the player (default: the user's [Spawn] Placement)\"},"
           "\"look\":{\"type\":\"string\",\"enum\":[\"default\",\"dormant\",\"saberlized\"]},"
           "\"allied\":{\"type\":\"boolean\",\"description\":\"after the body exists: the Ally operation\"},"
           "\"hold\":{\"type\":\"boolean\",\"description\":\"after the body exists: Freeze AI\"},"
           "\"keep_zone\":{\"type\":\"boolean\",\"description\":\"the body stays frozen when its area unloads (game flag 0x4000)\"},"
           "\"squad\":{\"type\":[\"string\",\"integer\"],\"description\":\"parent squad of a squad-bound class: auto (default), none, or a squad #idx from spawn.list squads[]\"},"
           S_CONFIRM, "\"class\""),
     "{outcome: done, text, record{rec, class, target{t, fp, ...}, pos, how}, log[]}", RK_ACT, RT_TICK, GF_SPAWN, RF_CONFIRM_MAYBE | RF_DRYRUN | RF_FLOW3, 3500, H_SpawnCreate},
    {"spawn.despawn", "Remove an enemy the spawner created (record id or the focus): message 0x21 + the engine's reap bits",
     "For enemies the spawner created (class spawns, copies, clones). record = spawn.list records[].record, or target {focus:true} (the focus must be a spawner record; the "
     "focus rule). A placed enemy that was spawned early is spawn.putback. Needs [Spawn] Enabled and game flow 3. An enemy whose script reacts to the 0x21 answers "
     "confirm_required. The call answers outcome started after the first tick step; the end is a spawner event (what gone).",
     P_OBJ("\"record\":{\"type\":\"integer\",\"minimum\":1,\"description\":\"record id from spawn.list / the spawn.create result\"}," S_TARGET "," S_CONFIRM, ""),
     "{outcome: started, text, log[]}", RK_ACT, RT_TICK, GF_SPAWN, RF_CONFIRM_MAYBE | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_SpawnDespawn},
    {"spawn.putback", "Put a placed enemy that was spawned early back to waiting (record id or the focus)",
     "For placed enemies the spawner spawned early (the overlay's Spawn row, Respawn, Spawn group): 0x21, wait for the body to go, restore its game flags and radius, so progression "
     "spawns it normally later. record = spawn.list records[].record, or target {focus:true} (the focus must be a spawner record; the focus rule). Enemies the spawner "
     "created are spawn.despawn. Needs [Spawn] Enabled and game flow 3; confirm_required when its script reacts to the 0x21. The call answers outcome started after "
     "the first tick step; the end is the Action log and a spawner event.",
     P_OBJ("\"record\":{\"type\":\"integer\",\"minimum\":1,\"description\":\"record id from spawn.list\"}," S_TARGET "," S_CONFIRM, ""),
     "{outcome: started, text, log[]}", RK_ACT, RT_TICK, GF_SPAWN, RF_CONFIRM_MAYBE | RF_DRYRUN | RF_DESTRUCTIVE | RF_FLOW3, 3500, H_SpawnPutback},
    // ---- raw ----
    {"mem.read", "Read game memory (SEH-safe; unreadable ranges answer memory_fault / readable:n)", "len <= 65536.",
     P_OBJ("\"addr\":" S_ADDR("address") ",\"len\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":65536},"
           "\"as\":{\"type\":\"string\",\"enum\":[\"hex\",\"u8\",\"u16\",\"u32\",\"i32\",\"f32\",\"ascii\",\"utf16\"]}", "\"addr\""),
     "{addr, len, readable, ok, as, data}", RK_RAW_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_MemRead},
    {"mem.find", "Byte-pattern scan (\"8B 0D ?? ?? ?? ??\") in GForce.exe (default) or d3d9.dll", "At most 64 MiB per call.",
     P_OBJ("\"pattern\":{\"type\":\"string\"},\"module\":{\"type\":\"string\",\"enum\":[\"GForce.exe\",\"d3d9.dll\"]},\"start\":" S_ADDR("start")
           ",\"end\":" S_ADDR("end") ",\"align\":{\"type\":\"integer\",\"enum\":[1,4]},\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":256}", "\"pattern\""),
     "{start, end, hits[], scanned, capped}", RK_RAW_READ, RT_PIPE, -1, 0, 1000, H_MemFind},
    {"mem.regions", "VirtualQuery map (base, size, state, protect, type, module)", "",
     P_OBJ("\"start\":" S_ADDR("start") ",\"end\":" S_ADDR("end") ",\"max\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":512}", ""),
     "{regions[]}", RK_RAW_READ, RT_PIPE, -1, RF_BIGRESULT, 1000, H_MemRegions},
    {"mem.rtti", "RTTI class names of vtables or objects", "",
     P_OBJ("\"addrs\":{\"type\":\"array\",\"maxItems\":64,\"items\":{\"type\":[\"string\",\"integer\"]}}", "\"addrs\""),
     "{rows[{addr, isVtable, vt?, class}]}", RK_RAW_READ, RT_PIPE, -1, 0, 1000, H_MemRtti},
    {"sig.check", "Signature state: startup result + live re-check (default: the mismatches only)", "",
     P_OBJ("\"names\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"feature\":{\"type\":\"string\"}", ""),
     "{matched, total, feature?, sigs[]}", RK_RAW_READ, RT_PIPE, -1, 0, 1000, H_SigCheck},
    {"mem.write", "Write game memory (needs [MCP] RawWrite=1 in game AND confirm:true; logged before/after)",
     "<= 256 bytes. Refused: the proxy DLL, other module images, unmapped / guard pages; GForce.exe code / read-only data needs allow_code.",
     P_OBJ("\"addr\":" S_ADDR("address") ",\"hex\":{\"type\":\"string\"},\"value\":{\"type\":\"number\"},"
           "\"as\":{\"type\":\"string\",\"enum\":[\"u8\",\"u16\",\"u32\",\"i32\",\"f32\"]},\"allow_code\":{\"type\":\"boolean\"},\"confirm\":{\"type\":\"boolean\"}",
           "\"addr\",\"confirm\""),
     "{addr, len, before, after, code}", RK_RAW_WRITE, RT_FRAME, -1, RF_CONFIRM_ALWAYS | RF_DESTRUCTIVE | RF_USER_PROMPT, 1000, H_MemWrite},
    };
    *n = (int)(sizeof(kRpc) / sizeof(kRpc[0]));
    return kRpc;
}
