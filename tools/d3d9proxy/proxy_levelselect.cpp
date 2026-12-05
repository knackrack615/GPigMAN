// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN d3d9 proxy v9.4 (GPigMAN v1.6; the v9.3c.1 step): Level Select dev levels + "Select Level" in the Pause Menu.
// Static RE of the 2026-11-09 memdump;
// every site, register contract and ret size re-checked 2026-11-10. 62 signatures
// (gpig_sigs.h LD_* / FS_* / TX_* / ST_* / LS_* / LP_* / F_* / D_*) in four feature lists GF_LS_DEVROWS / GF_LS_DEVLABEL /
// GF_LS_BUTTONS / GF_LS_PAUSE, checked here with GPig_FeatSigsNow (works with [Overlay] Enabled=0), like the physics fixes.
//
// Six rel32 retargets, guard "the call goes to the original or to ours, else refuse". No inline hooks, no msc_leveld writes,
// no engine data-file edits, no polling thread:
//   A1 0x5ECF01 populate 0x5ECE80: GetRow(i) 0x48F9F0       -> LsGetRowDev   [Levels] LevelSelectDevLevels, fully live
//   A2 0x5ECF3F populate: NameBuilder 0x5CBD20 (row name)    -> LsNameHook    with A1 ("[DEV] ..." labels; optional)
//   M1 0x5EEC32 main menu: AddToList(Credits) 0x5C4790       -> LsMainBtnThunk  [Levels] LevelSelectButton, at startup
//   P1 0x5EFDC9 Pause Menu: AddToList(Save Last Checkpoint)  -> LsPauseBtnThunk [Levels] LevelSelectInPause, at startup
//   P2 0x5EF8FE difficulty menu: AddToList(Back 0xF)          -> LsDiffBackThunk with P1 (in-game Back -> Pause Menu)
//   P3 0x5A7458 XGameFlowPause::Exit: UnpauseWorld 0x62191E  -> LsPauseExitThunk with P1 ([0x9125F4] restore)
//
// (A) Dev levels, ENGINE-DRIVEN (no row numbers): a msc_leveld row the engine hides (byte +0x0C == 0, populate 0x5ECF13) is
// listed when its map hash passes TR_LoadLevel's own rule (0x4429C8: (h & 0xFF000000) == 0x01000000 && low16 != 0) and the
// map FILE is in the mounted file lists: EXFileSys::GetFileInfo 0x64DD91 (thiscall ecx = [0x99B684], ret 4, read-only), the
// engine's own PCLevel check (0x468E02). The file check is mandatory: a missing map file = DebugBreak (0x46A11B). The table
// is never written: an eligible row is copied into a shadow with +0x0C = K = 1 + max(+0x0C) and returned instead of the
// row; populate reads it before the next GetRow and never keeps the pointer (0x5ECF00..0x5ECFA7). +0x0C is only the Level
// Select order byte (not saved: the saved field is the level number +0x04).
// (B) Menus are built ONCE per launch (LoadHUD 0x17 entered once, 0x5A6B8F): M1 / P1 / P2 must be in place before that
// (OnDeviceReady; too late = [0x915A84] != 0). Our buttons carry the engine's own bool visibility binding {vt 0x71A3DC,
// obj, fn} (setter 0x5C36E0, evaluated every frame by the widget update 0x5C4618; hidden widgets are skipped by layout,
// focus and input), so once built the keys show / hide them live. P2 copies the Options menu's two-Back pattern
// (0x5EFA81..0x5EFB04): Back(0xF) iff flow == 0x10 (0x5E80A0), a new Back(5) iff flow != 0x10 (0x5E80C0); without it an
// in-game Back on the difficulty prompt opens the Main Menu over the paused level. P3: the Pause Menu predicate snapshots
// [0x9125F4] ("started from Level Select", set by the row pick 0x5EC959); Exit(next) with next not in {4, 0xA, 0xB}
// restores it, so an aborted pick can't leave the flag set in the resumed level (script op 0xBE 0x40B046).
// Starting a level from the pause menu = the shipped pause Load Game path (SetMode(0xA) synchronously); no disk write.
#include "gpig_internal.h"
#include "gpigman.h"
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

static ProxyConfig* Cfg() { return ProxyCfg(); }

// ---- engine functions (signatures in GF_LS_* lists) ----
typedef BYTE* (__cdecl* PFN_GetRow)(int idx);                                                       // 0x48F9F0 cdecl
typedef void* (__fastcall* PFN_GetFileInfo)(void* fs, void* edx, DWORD hash);                       // 0x64DD91 thiscall ret 4
typedef void* (__fastcall* PFN_NameBuilder)(void* self, void* edx, void* out, const BYTE* row);     // 0x5CBD20 thiscall ret 8
typedef bool (__cdecl* PFN_TxLookup)(DWORD hash, void* out);                                        // 0x4902C0 cdecl -> al
typedef void* (__fastcall* PFN_WStrFromW)(void* s, void* edx, const wchar_t* w);                    // 0x63962E thiscall ret 4
typedef void (__fastcall* PFN_AddToList)(void* list, void* edx, void* w);                           // 0x5C4790 thiscall ret 4
typedef void* (__fastcall* PFN_CreateButton)(void* menu, void* edx, DWORD id, DWORD text, DWORD z); // 0x5E8F00 ret 0xC
typedef void* (__fastcall* PFN_CreateFooter)(void* menu, void* edx, DWORD id, DWORD text);          // 0x5E8F60 ret 8
typedef void (__fastcall* PFN_SetBinding)(void* w, void* edx, void* binding);                       // 0x5C36E0 ret 4
typedef void* (__cdecl* PFN_EngineNew)(DWORD size, DWORD flags);                                    // 0x6057A9 cdecl
static const PFN_GetRow kGetRow = (PFN_GetRow)0x0048F9F0;
static const PFN_GetFileInfo kGetFileInfo = (PFN_GetFileInfo)0x0064DD91;
static const PFN_NameBuilder kNameBuilder = (PFN_NameBuilder)0x005CBD20;
static const PFN_TxLookup kTxLookup = (PFN_TxLookup)0x004902C0;
static const PFN_WStrFromW kWStrFromW = (PFN_WStrFromW)0x0063962E;
static const PFN_AddToList kAddToList = (PFN_AddToList)0x005C4790;
static const PFN_CreateButton kCreateButton = (PFN_CreateButton)0x005E8F00;
static const PFN_CreateFooter kCreateFooter = (PFN_CreateFooter)0x005E8F60;
static const PFN_SetBinding kSetVisible = (PFN_SetBinding)0x005C36E0;
static const PFN_EngineNew kEngineNew = (PFN_EngineNew)0x006057A9;

// ---- the six sites: E8 address, original destination ----
static const DWORD kSiteA1 = 0x005ECF01, kOrigA1 = 0x0048F9F0; // populate: GetRow
static const DWORD kSiteA2 = 0x005ECF3F, kOrigA2 = 0x005CBD20; // populate: NameBuilder
static const DWORD kSiteM1 = 0x005EEC32, kOrigM1 = 0x005C4790; // main menu: AddToList(Credits)
static const DWORD kSiteP1 = 0x005EFDC9, kOrigP1 = 0x005C4790; // Pause Menu: AddToList(Save Last Checkpoint)
static const DWORD kSiteP2 = 0x005EF8FE, kOrigP2 = 0x005C4790; // difficulty menu: AddToList(Back 0xF)
static const DWORD kSiteP3 = 0x005A7458, kOrigP3 = 0x0062191E; // XGameFlowPause::Exit: UnpauseWorld

static DWORD Rel32Dest(DWORD site) { return site + 5 + (DWORD)*(const LONG*)(site + 1); }
static bool WriteRel32(DWORD site, DWORD target) { // same as d3d9proxy.cpp PatchRel32Call
    DWORD old;
    if (!VirtualProtect((void*)(site + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    InterlockedExchange((volatile LONG*)(site + 1), (LONG)(target - (site + 5)));
    VirtualProtect((void*)(site + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)site, 5);
    return true;
}
// The existing guard rule (v6 ProxyApplyLevelSelectButton): an E8 whose destination is the original or ours, else refuse.
static const char* LsRetarget(DWORD site, DWORD orig, DWORD ours, bool wantOurs) {
    if (!Readable((const void*)site, 5) || *(const BYTE*)site != 0xE8) return "site is not a call";
    const DWORD d = Rel32Dest(site), want = wantOurs ? ours : orig;
    if (d != orig && d != ours) return "call redirected by something else";
    if (d == want) return NULL;
    return WriteRel32(site, want) ? NULL : "VirtualProtect failed";
}

// ============================================================================================
// (A) dev levels: A1 + A2
// ============================================================================================
enum { LS_MAXROWS = 1024, LS_ROW = 0x44 };
static BYTE g_lsShadow[LS_ROW];          // the eligible row of this GetRow, with +0x0C = K
static BYTE g_lsK;                        // order given to dev rows in this populate
static BYTE g_lsElig[LS_MAXROWS / 8];     // eligibility of this populate (bit per row index)
static BYTE g_lsDup[LS_MAXROWS / 8];      // name text shared with another dev row (the label gets the map hash)
static int g_lsCurIdx = -1;               // row index currently in the shadow (for A2)
static DWORD g_lsSetHash;                 // FNV-1a of the shown set: the set is logged only when it changes
static int g_lsShown, g_lsNoFile, g_lsBadHash; // last populate (Settings status)
static bool g_lsScanned;                  // a populate ran with dev levels on since the install
static bool g_lsDevOn, g_lsLabelOn, g_lsTxOk;  // A1 / A2 ours now; TX_Lookup + FromWide signatures ok (log names)
static char g_lsDevWhy[112], g_lsLabelWhy[112];

static bool Bit(const BYTE* a, int i) { return (a[i >> 3] & (1 << (i & 7))) != 0; }
static void SetBit(BYTE* a, int i) { a[i >> 3] |= (BYTE)(1 << (i & 7)); }
static bool LsMapHashOk(DWORD m) { return (m & 0xFF000000) == 0x01000000 && (m & 0xFFFF) != 0; } // 0x4429C8 (bit 31 clear)
static bool LsFileExists(void* fs, DWORD h) { return fs && kGetFileInfo(fs, NULL, h) != NULL; }

struct LsTxOut { const wchar_t* text; DWORD rest[7]; }; // TX_Lookup writes +0x00..+0x14 (0x4902C0); 0x20 reserved
static const wchar_t* LsText(DWORD hash) {
    LsTxOut t;
    memset(&t, 0, sizeof(t));
    if (!kTxLookup(hash, &t) || !t.text || !t.text[0]) return NULL;
    return t.text;
}
static void LsTextUtf8(DWORD hash, char* out, size_t cap) { // log only (needs g_lsTxOk)
    out[0] = 0;
    const wchar_t* w = g_lsTxOk ? LsText(hash) : NULL;
    if (!w) return;
    wchar_t tw[48];
    int k = 0;
    while (k < 47 && w[k]) { tw[k] = w[k]; k++; }
    tw[k] = 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, tw, -1, out, (int)cap, NULL, NULL)) out[0] = 0;
}

static void LsLogBanks(const BYTE* row, void* fs, char* out, size_t cap) { // banks the engine would queue (0x61A66F rule)
    out[0] = 0;
    int n = 0;
    for (int b = 0; b < 3; b++) {
        const DWORD h = *(const DWORD*)(row + 0x10 + 4 * b);
        if ((h & 0xF00000) != 0x500000) continue;
        const int w = _snprintf_s(out + n, cap - n, _TRUNCATE, "%s%08X %s", n ? ", " : "", (unsigned)h,
                                  LsFileExists(fs, h) ? "ok" : "MISSING");
        if (w < 0) break;
        n += w;
    }
    if (!n) strcpy_s(out, cap, "none");
}

// Logs the shown set (first populate after an install, then only when it changes). Main thread, inside populate.
static void LsLogSet(const BYTE* t, int n, void* fs) {
    Log("levelselect: dev levels: K=0x%02X, %d shown, %d hidden (no map file), %d invalid map hashes", g_lsK, g_lsShown,
        g_lsNoFile, g_lsBadHash);
    char nm[160], banks[160];
    for (int i = 0; i < n; i++) {
        if (!Bit(g_lsElig, i)) continue;
        const BYTE* r = t + i * LS_ROW;
        LsTextUtf8(*(const DWORD*)(r + 0x28), nm, sizeof(nm));
        LsLogBanks(r, fs, banks, sizeof(banks));
        Log("  row %d map 0x%08X e%u level %u '%s'%s banks %s", i, *(const DWORD*)r, (unsigned)r[8], *(const DWORD*)(r + 4),
            nm[0] ? nm : (ProxyMapIsCampaign(*(const DWORD*)r) ? MapName(*(const DWORD*)r) : "(no name text)"), // v9.5 misc: MapName names dev maps too
            Bit(g_lsDup, i) ? " (shared name: label gets the map hash)" : "", banks);
    }
    char line[160];
    int used = 0, inLine = 0;
    for (int i = 0; i < n; i++) {
        const BYTE* r = t + i * LS_ROW;
        const DWORD m = *(const DWORD*)r;
        if (r[0x0C] || !LsMapHashOk(m) || Bit(g_lsElig, i)) continue;
        if (!inLine) used = _snprintf_s(line, sizeof(line), _TRUNCATE, "  hidden (no map file):");
        const int w = _snprintf_s(line + used, sizeof(line) - used, _TRUNCATE, " %08X", (unsigned)m);
        if (w > 0) used += w;
        if (++inLine == 10) { Log("%s", line); inLine = 0; }
    }
    if (inLine) Log("%s", line);
    // bank-check calibration: the first campaign row (lowest non-zero order). 0/N found = bank hashes are not file-list
    // entries, so the bank column above means nothing (INFERRED from sound init 0x61A439, which looks one up the same way)
    int cal = -1;
    for (int i = 0; i < n; i++) {
        const BYTE o = t[i * LS_ROW + 0x0C];
        if (o && (cal < 0 || o < t[cal * LS_ROW + 0x0C])) cal = i;
    }
    if (cal >= 0) {
        const BYTE* r = t + cal * LS_ROW;
        int tot = 0, ok = 0;
        for (int b = 0; b < 3; b++) {
            const DWORD h = *(const DWORD*)(r + 0x10 + 4 * b);
            if ((h & 0xF00000) != 0x500000) continue;
            tot++;
            if (LsFileExists(fs, h)) ok++;
        }
        Log("  bank check calibration: row %d map 0x%08X (%s) banks found %d/%d%s", cal, *(const DWORD*)r, MapName(*(const DWORD*)r),
            ok, tot, (tot && !ok) ? " -> bank hashes are not file-list entries: ignore the bank column" : "");
    }
}

// Recomputed on every populate (populate always starts at row 0: xor esi,esi at 0x5ECEE3).
static void LsScan() {
    memset(g_lsElig, 0, sizeof(g_lsElig));
    memset(g_lsDup, 0, sizeof(g_lsDup));
    g_lsShown = g_lsNoFile = g_lsBadHash = 0;
    g_lsCurIdx = -1;
    g_lsScanned = true;
    const BYTE* t = (const BYTE*)Rd(0x00914504);
    int n = (int)Rd(0x00914508);
    if (n > LS_MAXROWS) n = LS_MAXROWS;
    if (!t || n <= 0 || !Readable(t, (SIZE_T)n * LS_ROW)) {
        if (g_lsSetHash != 1) { g_lsSetHash = 1; Log("levelselect: dev levels: msc_leveld table not readable, none listed"); }
        return;
    }
    BYTE maxOrd = 0;
    for (int i = 0; i < n; i++)
        if (t[i * LS_ROW + 0x0C] > maxOrd) maxOrd = t[i * LS_ROW + 0x0C];
    g_lsK = maxOrd < 0xFF ? (BYTE)(maxOrd + 1) : (BYTE)0xFF;
    void* fs = (void*)Rd(0x0099B684); // EXFileSys singleton (set at 0x64D64D)
    for (int i = 0; i < n; i++) {
        const BYTE* r = t + i * LS_ROW;
        if (r[0x0C]) continue; // listed by the engine (campaign, or another mod's order)
        if (!LsMapHashOk(*(const DWORD*)r)) { g_lsBadHash++; continue; }
        if (!LsFileExists(fs, *(const DWORD*)r)) { g_lsNoFile++; continue; }
        SetBit(g_lsElig, i);
        g_lsShown++;
    }
    for (int i = 0; i < n; i++) { // shared name text ("Designer Test Map" x N): the label adds the map hash
        if (!Bit(g_lsElig, i)) continue;
        const DWORD ti = *(const DWORD*)(t + i * LS_ROW + 0x28);
        for (int j = 0; j < n; j++)
            if (j != i && Bit(g_lsElig, j) && *(const DWORD*)(t + j * LS_ROW + 0x28) == ti) { SetBit(g_lsDup, i); break; }
    }
    DWORD h = 2166136261u; // FNV-1a over K, n and the shown row indices
    const DWORD parts[2] = {g_lsK, (DWORD)n};
    for (int k = 0; k < 2; k++) { h ^= parts[k]; h *= 16777619u; }
    for (int i = 0; i < n; i++)
        if (Bit(g_lsElig, i)) { h ^= (DWORD)i; h *= 16777619u; }
    if (h < 2) h += 2; // 0 = never logged, 1 = "table not readable"
    if (h != g_lsSetHash) { g_lsSetHash = h; LsLogSet(t, n, fs); }
}

// A1: cdecl like GetRow (the caller cleans up with add esp,4 at 0x5ECF08; GetRow already clobbers ecx/edx).
static BYTE* __cdecl LsGetRowDev(int idx) {
    BYTE* row = kGetRow(idx);
    if (!row || !Cfg()->levelSelectDevLevels) return row;
    if (idx == 0) LsScan();
    if (idx < 0 || idx >= LS_MAXROWS || !Bit(g_lsElig, idx)) return row;
    memcpy(g_lsShadow, row, sizeof(g_lsShadow));
    g_lsShadow[0x0C] = g_lsK; // the only byte populate needs to list it
    g_lsCurIdx = idx;
    return g_lsShadow;
}

// A2: thiscall NameBuilder(out, row), ecx = menu, ret 8 (= __fastcall with 2 stack args). Campaign rows go to the engine;
// only our shadow row is relabelled. out = the engine's wide string (one pointer), built with the same ctor NameBuilder uses
// (FromWide 0x63962E at 0x5CBD50); populate then copies it (0x64E661) and destroys it (0x64E5B0), as for the engine's result.
static void* __fastcall LsNameHook(void* self, void* edx, void* out, const BYTE* row) {
    (void)edx;
    if (row != g_lsShadow) return kNameBuilder(self, NULL, out, row);
    const DWORD map = *(const DWORD*)row;
    const unsigned ent = row[8];
    const bool dup = g_lsCurIdx >= 0 && g_lsCurIdx < LS_MAXROWS && Bit(g_lsDup, g_lsCurIdx);
    wchar_t buf[96];
    if (const wchar_t* tx = LsText(*(const DWORD*)(row + 0x28))) {
        if (dup) swprintf_s(buf, 96, L"[DEV] %.56ls %08X", tx, (unsigned)map);
        else swprintf_s(buf, 96, L"[DEV] %.64ls", tx);
    } else { // no name text: MW_Tutorial e13, m_02d e99, ...
        const char* cn = ProxyMapCampaignLabel(map); // v9.5 misc: campaign names only (NULL otherwise; MapName also names dev maps)
        if (cn) swprintf_s(buf, 96, L"[DEV] %.48hs e%u", cn, ent);
        else swprintf_s(buf, 96, L"[DEV] Map %08X e%u", (unsigned)map, ent);
    }
    return kWStrFromW(out, NULL, buf); // returns out (= the builder's own return)
}

static const char* LsDevFail(const char* why) {
    strcpy_s(g_lsDevWhy, sizeof(g_lsDevWhy), why);
    Log("levelselect: dev levels NOT installed: %s", g_lsDevWhy);
    return g_lsDevWhy;
}

// Install A2 (optional) then A1. Main thread (OnDeviceReady or the Settings tab); populate runs on the same thread.
// Never re-checks a list while its site is ours (the lists contain A1 / A2): returns early when installed.
static const char* LsDevInstall(const char* how) {
    if (g_lsDevOn) return NULL;
    if (!IsKnownBuild()) return LsDevFail("build not recognised");
    char w[96];
    if (!GPig_FeatSigsNow(GF_LS_DEVROWS, w, sizeof(w))) {
        char why[112];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "code not recognised (%s)", w);
        return LsDevFail(why);
    }
    if (!g_lsLabelOn) { // A2 first, so the first listed row already has its label
        g_lsLabelWhy[0] = 0;
        g_lsTxOk = GPig_FeatSigsNow(GF_LS_DEVLABEL, w, sizeof(w));
        if (!g_lsTxOk) _snprintf_s(g_lsLabelWhy, sizeof(g_lsLabelWhy), _TRUNCATE, "code not recognised (%s)", w);
        else if (const char* e = LsRetarget(kSiteA2, kOrigA2, (DWORD)&LsNameHook, true))
            strcpy_s(g_lsLabelWhy, sizeof(g_lsLabelWhy), e);
        else g_lsLabelOn = true;
    }
    if (const char* e = LsRetarget(kSiteA1, kOrigA1, (DWORD)&LsGetRowDev, true)) {
        if (g_lsLabelOn && !LsRetarget(kSiteA2, kOrigA2, (DWORD)&LsNameHook, false)) g_lsLabelOn = false;
        return LsDevFail(e);
    }
    g_lsDevOn = true;
    g_lsDevWhy[0] = 0;
    g_lsSetHash = 0; // the next populate logs the set
    g_lsScanned = false;
    Log("levelselect: dev levels ON (%s; GetRow 0x5ECF01%s%s); applies the next time Level Select opens", how,
        g_lsLabelOn ? ", [DEV] labels 0x5ECF3F" : "; labels NOT installed: ", g_lsLabelOn ? "" : g_lsLabelWhy);
    return NULL;
}

static const char* LsDevRemove() {
    const char* why = NULL;
    if (!g_lsDevOn && !g_lsLabelOn) return NULL; // never installed (or already removed): the game is stock
    if (g_lsDevOn) {
        if (const char* e = LsRetarget(kSiteA1, kOrigA1, (DWORD)&LsGetRowDev, false)) why = e; // stays ours: rows pass through (key 0)
        else g_lsDevOn = false;
    }
    if (g_lsLabelOn) {
        if (const char* e = LsRetarget(kSiteA2, kOrigA2, (DWORD)&LsNameHook, false)) { if (!why) why = e; } // non-shadow rows pass
        else g_lsLabelOn = false;
    }
    Log("levelselect: dev levels OFF (%s)", why ? why : "stock GetRow / name calls back");
    return why;
}

// ============================================================================================
// (B) buttons: M1 + P1 (one routine, two thunks), P2, P3
// ============================================================================================
struct LsBoolBinding { DWORD vt; void* obj; DWORD fn; }; // vt 0x71A3DC: [0] 0x5D0F80 delete (engine free), [1] 0x5D7E90 invoke
static void* LsMakeBinding(void* obj, DWORD fn) {
    LsBoolBinding* b = (LsBoolBinding*)kEngineNew(sizeof(LsBoolBinding), 0); // engine heap: the widget's dtor frees it
    if (b) { b->vt = 0x0071A3DC; b->obj = obj; b->fn = fn; }
    return b;
}

static volatile LONG g_lsSnapValid = 0; // P3: [0x9125F4] as it was when this pause's Pause Menu first showed
static volatile BYTE g_lsSnap = 0;
static int g_lsRestores = 0;
// Binding fns: invoked as fn(ecx = obj) through 0x5D7E90 (jmp), result in al; every frame by the widget update.
static bool __fastcall LsMainVisible(void* obj) { (void)obj; return Cfg()->levelSelectButton != 0; }
static bool __fastcall LsPauseVisible(void* obj) { // runs every frame while the Pause Menu list is updated
    (void)obj;
    const int flow = GameFlowId();
    if (flow == 4 && !g_lsSnapValid) { g_lsSnap = *(volatile BYTE*)0x009125F4; InterlockedExchange(&g_lsSnapValid, 1); }
    return Cfg()->levelSelectInPause != 0 && flow == 4;
}

static bool g_lsBuilt[2];   // [0] main menu, [1] Pause Menu: BUILT with our button (log + status)
static bool g_lsDiffBuilt;  // difficulty menu built with the in-game Back(5)
static void __cdecl LsAddButton(void* menu, void* list, void* prev, int which) {
    kAddToList(list, NULL, prev);                               // the engine's own call (Credits / Save Last Checkpoint)
    void* btn = kCreateButton(menu, NULL, 0x0E, 0x43003B3E, 0); // "Select Level" -> HUD menu 0x0E
    void* b = btn ? LsMakeBinding(menu, which ? (DWORD)&LsPauseVisible : (DWORD)&LsMainVisible) : NULL;
    if (!b) { Log("levelselect: %s: engine allocation failed, 'Select Level' not added", which ? "Pause Menu" : "main menu"); return; }
    kSetVisible(btn, NULL, b);                                  // never add an unbound button
    kAddToList(list, NULL, btn);
    g_lsBuilt[which ? 1 : 0] = true;
    Log("levelselect: %s built with 'Select Level' (menu 0x0E; shown %s)", which ? "Pause Menu" : "main menu",
        which ? "in a level while [Levels] LevelSelectInPause=1" : "while [Levels] LevelSelectButton=1");
}
// E8 at 0x5EEC32 (main menu builder): ecx = edi = list, esi = menu, [esp+4] = Credits button; AddToList pops 4.
static __declspec(naked) void LsMainBtnThunk() {
    __asm {
        push 0                      // which = main menu
        push dword ptr [esp + 8]    // prev button (address computed before the push decrements esp)
        push ecx                    // list
        push esi                    // menu
        call LsAddButton
        add esp, 16
        ret 4
    }
}
// E8 at 0x5EFDC9 (Pause Menu builder 0x5EFD00): same contract, [esp+4] = Save Last Checkpoint (ebx).
static __declspec(naked) void LsPauseBtnThunk() {
    __asm {
        push 1                      // which = Pause Menu
        push dword ptr [esp + 8]
        push ecx
        push esi
        call LsAddButton
        add esp, 16
        ret 4
    }
}

// P2. Do NOT use Back = 2 ("previous") or Back(0x0E): the engine keeps one previous menu (0x5EEFAF), so Level Select would
// ping-pong with the difficulty prompt. Front end: identical to retail (Back(0xF) shown, Back(5) hidden).
static void __cdecl LsDiffBack(void* menu, void* root, void* backFE) {
    void* back5 = kCreateFooter(menu, NULL, 5, 0x43002FC5);        // "Back" -> Pause Menu (5)
    void* bFE = back5 ? LsMakeBinding(menu, 0x005E80A0) : NULL;    // engine predicate: flow == 0x10 (front end)
    void* b5 = bFE ? LsMakeBinding(menu, 0x005E80C0) : NULL;       // engine predicate: flow != 0x10 (in a level)
    if (!b5) {
        kAddToList(root, NULL, backFE);
        Log("levelselect: difficulty menu: engine allocation failed, retail Back only");
        return;
    }
    kSetVisible(backFE, NULL, bFE);
    kAddToList(root, NULL, backFE);
    kSetVisible(back5, NULL, b5);
    kAddToList(root, NULL, back5);
    g_lsDiffBuilt = true;
    Log("levelselect: difficulty menu built with an in-game Back -> Pause Menu (front end unchanged)");
}
// E8 at 0x5EF8FE (difficulty builder): ecx = esi = footer root, [esp+4] = Back(0xF), ebp = the menu (0x5EF5B7, never
// reassigned before the site); the next instruction (mov eax,esi) ignores eax.
static __declspec(naked) void LsDiffBackThunk() {
    __asm {
        push dword ptr [esp + 4]    // Back(0xF)
        push ecx                    // footer root
        push ebp                    // difficulty menu
        call LsDiffBack
        add esp, 12
        ret 4
    }
}

// P3. During one pause the only writer of [0x9125F4] is the row pick (0x5EC959); every start / load leaves flow 4 to 0xA /
// 0xB (0x5EF554, 0x5F25D2, pending level 0x5A74D3) and keeps the value ChangeLevel uses. Resume / quit restore.
static void __cdecl LsOnPauseExit(DWORD next) {
    if (next == 4) return;                                       // pause -> pause re-entry: the same pause goes on
    if (!InterlockedExchange(&g_lsSnapValid, 0)) return;         // the Pause Menu never showed in this pause
    if (next == 0x0A || next == 0x0B) return;                    // a level start / load: the flag was set on purpose
    const BYTE now = *(volatile BYTE*)0x009125F4;
    if (now != g_lsSnap) {
        *(volatile BYTE*)0x009125F4 = g_lsSnap;
        g_lsRestores++;
        Log("levelselect: left Level Select without starting a level: 'started from Level Select' flag 0x9125F4 %u -> %u "
            "(value before the pause; flow 4 -> 0x%X)", (unsigned)now, (unsigned)g_lsSnap, (unsigned)next);
    }
}
static DWORD g_lsUnpauseWorld = 0x0062191E;
// E8 at 0x5A7458 in XGameFlowPause::Exit(next) 0x5A7450 (ret 4; called by SetMode as cur->vt[5](newId) at 0x4B7133):
// ecx = XGameWnd, [esp] = ret 0x5A745D, [esp+4] = 0 (UnpauseWorld's arg), [esp+8] = Exit's ret, [esp+0xC] = next.
static __declspec(naked) void LsPauseExitThunk() {
    __asm {
        push ecx                         // XGameWnd (the original's this)
        push dword ptr [esp + 0x10]      // next flow id (= [esp+0xC] before the push ecx)
        call LsOnPauseExit
        add esp, 4
        pop ecx
        jmp dword ptr [g_lsUnpauseWorld] // UnpauseWorld(wnd; 0), ret 4 -> 0x5A745D
    }
}

static bool g_lsMainPatched, g_lsPausePatched;
static char g_lsMainWhy[160], g_lsPauseWhy[160];

// OnDeviceReady (CreateDevice, game thread): before LoadHUD builds the menus. Every list is checked before anything is
// patched (the lists contain our own sites F_MainCreditsAdd / LP_PauseSaveAdd / LP_DiffBack / LP_PauseExit). GF_LS_BUTTONS
// includes the prologues of 0x5E8F00 / 0x5C4790 / 0x5E8990, so another mod's MinHook (select_level.asi) skips the buttons:
// never two "Select Level" rows.
static void LsInstallButtons() {
    const ProxyConfig* c = Cfg();
    const bool wantMain = c->levelSelectButton != 0, wantPause = c->levelSelectInPause != 0;
    if (!wantMain && !wantPause) {
        Log("levelselect: buttons: main off, Pause Menu off ([Levels] LevelSelectButton=0, LevelSelectInPause=0)");
        return;
    }
    char w[96], shared[160] = "";
    if (!IsKnownBuild()) strcpy_s(shared, sizeof(shared), "build not recognised");
    else if (Rd(0x00915A84) != 0) strcpy_s(shared, sizeof(shared), "menus already built (restart the game)");
    else if (!GPig_FeatSigsNow(GF_LS_BUTTONS, w, sizeof(w)))
        _snprintf_s(shared, sizeof(shared), _TRUNCATE, "%s (another mod hooking the menu code, e.g. select_level.asi?)", w);
    if (shared[0]) { // both rows show it (a restart would not help either)
        strcpy_s(g_lsMainWhy, sizeof(g_lsMainWhy), shared);
        strcpy_s(g_lsPauseWhy, sizeof(g_lsPauseWhy), shared);
        Log("levelselect: Select Level buttons NOT installed: %s", shared);
        return;
    }
    bool pauseOk = false;
    if (wantPause) {
        if (GPig_FeatSigsNow(GF_LS_PAUSE, w, sizeof(w))) pauseOk = true;
        else _snprintf_s(g_lsPauseWhy, sizeof(g_lsPauseWhy), _TRUNCATE, "code not recognised (%s)", w);
    }
    if (wantMain) {
        if (const char* e = LsRetarget(kSiteM1, kOrigM1, (DWORD)&LsMainBtnThunk, true)) strcpy_s(g_lsMainWhy, sizeof(g_lsMainWhy), e);
        else g_lsMainPatched = true;
    }
    if (pauseOk) { // P2 + P3 first, P1 last (the button never exists without its Back and flag guards); all or none
        bool p2 = false, p3 = false;
        const char* e = LsRetarget(kSiteP2, kOrigP2, (DWORD)&LsDiffBackThunk, true);
        if (!e) { p2 = true; e = LsRetarget(kSiteP3, kOrigP3, (DWORD)&LsPauseExitThunk, true); }
        if (!e) { p3 = true; e = LsRetarget(kSiteP1, kOrigP1, (DWORD)&LsPauseBtnThunk, true); }
        if (e) {
            if (p3) LsRetarget(kSiteP3, kOrigP3, (DWORD)&LsPauseExitThunk, false);
            if (p2) LsRetarget(kSiteP2, kOrigP2, (DWORD)&LsDiffBackThunk, false);
            strcpy_s(g_lsPauseWhy, sizeof(g_lsPauseWhy), e);
        } else
            g_lsPausePatched = true;
    }
    Log("levelselect: buttons: main %s%s, Pause Menu %s%s (main 0x5EEC32; pause 0x5EFDC9, difficulty Back 0x5EF8FE, pause exit "
        "0x5A7458)", g_lsMainPatched ? "ON" : wantMain ? "NOT installed: " : "off", g_lsMainPatched || !wantMain ? "" : g_lsMainWhy,
        g_lsPausePatched ? "ON" : wantPause ? "NOT installed: " : "off", g_lsPausePatched || !wantPause ? "" : g_lsPauseWhy);
}

// ============================================================================================
// proxy interface (proxy_shared.h)
// ============================================================================================
void ProxyLevelSelectInstallAtStart() { // d3d9proxy.cpp OnDeviceReady, first (before LoadHUD builds the menus)
    static bool done = false;
    if (done) return;
    done = true;
    LsInstallButtons();
    if (Cfg()->levelSelectDevLevels) LsDevInstall("startup");
    else Log("levelselect: dev levels off ([Levels] LevelSelectDevLevels=0)");
}

// v9.4: no code patch after the build (menus are built once per launch); the button's binding reads the key every frame.
const char* ProxyApplyLevelSelectButton(UINT on) {
    if (!ProxyOnMainThread()) return "not on the main thread";
    Cfg()->levelSelectButton = on ? 1 : 0;
    Log("levelselect: main-menu button %s (%s)", on ? "ON" : "OFF",
        g_lsMainPatched ? "live" : on ? "takes effect after a restart: the menus are built once at startup" : "not installed");
    return NULL;
}
const char* ProxyApplyLevelSelectInPause(UINT on) {
    if (!ProxyOnMainThread()) return "not on the main thread";
    Cfg()->levelSelectInPause = on ? 1 : 0;
    Log("levelselect: Pause Menu button %s (%s)", on ? "ON" : "OFF",
        g_lsPausePatched ? "live" : on ? "takes effect after a restart: the menus are built once at startup" : "not installed");
    return NULL;
}
const char* ProxyApplyLevelSelectDevLevels(UINT on) {
    if (!ProxyOnMainThread()) return "not on the main thread";
    Cfg()->levelSelectDevLevels = on ? 1 : 0; // LsGetRowDev also tests it (stock rows while 0)
    return on ? LsDevInstall("live") : LsDevRemove();
}

static void LsRestoreIfOurs(DWORD site, DWORD orig, DWORD ours) { // detach: memory writes only
    if (Readable((const void*)site, 5) && *(const BYTE*)site == 0xE8 && Rel32Dest(site) == ours) WriteRel32(site, orig);
}
void ProxyLevelSelectOnDetach() {
    // A1 / A2 / P3 run after the build: put the stock calls back. M1 / P1 / P2 stay: they ran once at the build, and the
    // built menus hold bindings into this DLL, which unloads only at process exit (same exposure as the other caves).
    LsRestoreIfOurs(kSiteA1, kOrigA1, (DWORD)&LsGetRowDev);
    LsRestoreIfOurs(kSiteA2, kOrigA2, (DWORD)&LsNameHook);
    LsRestoreIfOurs(kSiteP3, kOrigP3, (DWORD)&LsPauseExitThunk);
    g_lsDevOn = g_lsLabelOn = false;
}

void ProxyLevelSelectGet(ProxyLevelSelect* o) {
    memset(o, 0, sizeof(*o));
    o->mainPatched = g_lsMainPatched;
    o->pausePatched = g_lsPausePatched;
    o->mainBuilt = g_lsBuilt[0];
    o->pauseBuilt = g_lsBuilt[1];
    o->diffBuilt = g_lsDiffBuilt;
    o->devOn = g_lsDevOn;
    o->labelOn = g_lsLabelOn;
    o->devScanned = g_lsScanned;
    o->devShown = g_lsShown;
    o->devNoFile = g_lsNoFile;
    o->devBadHash = g_lsBadHash;
    o->devK = g_lsK;
    o->flagRestores = g_lsRestores;
    o->mainWhy = g_lsMainWhy;
    o->pauseWhy = g_lsPauseWhy;
    o->devWhy = g_lsDevWhy;
    o->labelWhy = g_lsLabelWhy;
}
