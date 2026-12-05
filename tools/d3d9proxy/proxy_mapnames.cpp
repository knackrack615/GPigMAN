// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN d3d9 proxy v9.5 (GPigMAN; task "misc" F1): msc_leveld name cache.
//
// MapName() (d3d9proxy.cpp) knows the 27 campaign maps from a table. Every other msc_leveld row (the Whiteroom, designer
// and test maps the Level Select shows as "[DEV] ..." rows) is named here from the engine's own data:
//   table  = [0x914504] rows, count [0x914508], row = 0x44 bytes: +0 map hash, +4 level number, +8 entrance, +0xC Level
//            Select order byte, +0x28 name text hash (VERIFIED; proxy_levelselect.cpp reads the same)
//   text   = TX_Lookup 0x4902C0 cdecl (hash, out*) -> al, read-only binary search of the loaded text database (VERIFIED by
//            disassembly of 0x4902C0 / 0x62468F / 0x6128C7 / 0x611976; the Level Select labels use the same call)
//   file   = EXFileSys::GetFileInfo 0x64DD91 (thiscall ecx = [0x99B684], ret 4), read-only; a row whose map file is not in
//            the mounted file lists is hidden by the Level Select (loading it = DebugBreak 0x46A11B, VERIFIED in v9.4)
// Accepted deviation from "engine calls run in the TICK" (brief rule 5): TX_Lookup and GetFileInfo are called from Hook_Present
// because both are read-only (above: TX_Lookup writes only the caller's out struct, GetFileInfo walks the file lists), on the main
// thread, under SEH (MnFillSEH).
// Threading: ProxyMapNamesFrame runs on the main thread (Hook_Present, gpig_overlay.cpp) and is the only writer. It builds
// a complete immutable snapshot and publishes the pointer with one interlocked store. Snapshots are never freed (readers on
// the level logger and the MCP pipe threads hold no lock), so the number of builds is capped (MN_MAXBUILDS, ~17 KB each).
// A build happens when the table pointer / count, the file system singleton (or its +0x10 count) or the text manager
// changed, and a few times again while some row names could not be resolved yet (text database not loaded). Nothing is
// built while a level loads.
// A signature mismatch (GF_MAPNAMES) builds nothing: MapName then knows the campaign maps only.
#include "gpig_internal.h"
#include "gpigman.h"
#include <string.h>
#include <stdio.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

enum { MN_ROW = 0x44, MN_MAXROWS = 1024, MN_MAXBUILDS = 8, MN_MAXRETRY = 4, MN_NAMECHARS = 52 };

typedef bool (__cdecl* PFN_TxLookup)(DWORD hash, void* out);                  // 0x4902C0
typedef void* (__fastcall* PFN_GetFileInfo)(void* fs, void* edx, DWORD hash); // 0x64DD91 thiscall ret 4
static const PFN_TxLookup kTxLookup = (PFN_TxLookup)0x004902C0;
static const PFN_GetFileInfo kGetFileInfo = (PFN_GetFileInfo)0x0064DD91;
struct MnTxOut { const wchar_t* text; DWORD rest[7]; }; // TX_Lookup writes +0x00..+0x14

static const ProxyMapSnap* volatile g_snap = NULL; // the published snapshot (immutable, never freed)

const ProxyMapSnap* ProxyMapSnapGet() { return g_snap; }

const char* ProxyMapCacheLabel(DWORD h) {
    const ProxyMapSnap* s = g_snap;
    if (!s) return NULL;
    for (int i = 0; i < s->n; i++)
        if (s->rows[i].hash == h) return s->rows[i].label;
    return NULL;
}

static bool MnHashOk(DWORD m) { return (m & 0xFF000000) == 0x01000000 && (m & 0xFFFF) != 0; } // TR_LoadLevel's rule 0x4429C8

// "[DEV] <engine name>" (printable ASCII, other characters '?'), or "[DEV] (no name text)". *unres counts a name text hash
// the lookup could not resolve (0x43xxxxxx class): the text database may not be loaded yet.
static void MnLabel(const BYTE* r, char* out, size_t cap, int* unres) {
    const DWORD nameHash = *(const DWORD*)(r + 0x28);
    MnTxOut tx;
    memset(&tx, 0, sizeof(tx));
    const wchar_t* w = NULL;
    if (kTxLookup(nameHash, &tx)) w = tx.text;
    else if ((nameHash >> 24) == 0x43 && nameHash != 0x43000000) (*unres)++;
    size_t n = 0;
    const char* pre = "[DEV] ";
    while (pre[n] && n + 1 < cap) { out[n] = pre[n]; n++; }
    if (w && w[0]) {
        for (int i = 0; i < MN_NAMECHARS && w[i] && n + 1 < cap; i++)
            out[n++] = (w[i] >= 0x20 && w[i] < 0x7F) ? (char)w[i] : '?';
    } else {
        const char* nt = "(no name text)";
        for (int i = 0; nt[i] && n + 1 < cap; i++) out[n++] = nt[i];
    }
    out[n] = 0;
}

// Fills s->rows with every non-campaign row that has a valid map hash. Table, text and file system reads sit under one SEH
// frame (the table may be freed at a level unload; the build only runs outside loads, but a stale pointer must not crash).
static bool MnFillSEH(const BYTE* t, int n, void* fs, ProxyMapSnap* s, int cap, int* unres) {
    __try {
        int k = 0, noFile = 0, un = 0;
        for (int i = 0; i < n && k < cap; i++) {
            const BYTE* r = t + i * MN_ROW;
            const DWORD m = *(const DWORD*)r;
            if (!MnHashOk(m) || ProxyMapIsCampaign(m)) continue;
            ProxyMapRow& o = s->rows[k++];
            o.hash = m;
            o.level = *(const DWORD*)(r + 4);
            o.entrance = *(const DWORD*)(r + 8);
            o.order = r[0x0C];
            o.file = 2;
            if (fs) {
                o.file = kGetFileInfo(fs, NULL, m) ? 1 : 0;
                if (!o.file) noFile++;
            }
            MnLabel(r, o.label, sizeof(o.label), &un);
        }
        s->n = k;
        s->devNoFile = noFile;
        *unres = un;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static int MnCountSEH(const BYTE* t, int n) { // rows a build would keep (no engine calls)
    __try {
        int k = 0;
        for (int i = 0; i < n; i++) {
            const DWORD m = *(const DWORD*)(t + i * MN_ROW);
            if (MnHashOk(m) && !ProxyMapIsCampaign(m)) k++;
        }
        return k;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// EXFileSys +0x10 / +0x14: the loop bound and the array of GetFileInfo 0x64DD91 (it walks [fs+0x14] while the index is below
// [fs+0x10]; signature bytes FS_GetFileInfo). INFERRED to be the mounted file lists (live read 2026-11-12: [fs+0x10] = 3,
// [fs+0x14] = a heap pointer): the key then sees lists mounted after the singleton exists, so an early "no map file"
// answer is rebuilt. A different meaning of the field would only add rebuilds (capped by MN_MAXBUILDS).
static DWORD MnListCount(DWORD fs) {
    if (!fs) return 0;
    __try {
        return Rd(fs + 0x10);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void ProxyMapNamesFrame() {
    static DWORD sTab, sCnt, sFs, sTm, sFl;  // the key of the last build attempt
    static bool sTried, sStop; // sStop: build limit reached or code not recognised (permanent)
    static int sBuilds, sRetry, sUnres;
    static DWORD sFrames, sLastBuild;
    if (GetCurrentThreadId() != g_mainTid) return;
    static int known = -1;
    if (known < 0) known = IsKnownBuild() ? 1 : 0;
    if (!known || sStop) return;
    sFrames++;
    const DWORD tab = Rd(0x00914504), cnt = Rd(0x00914508), fs = Rd(0x0099B684), tm = Rd(0x009144E8);
    if (!tab || !cnt) return; // msc_leveld not loaded yet
    const DWORD fl = MnListCount(fs);
    const bool changed = !sTried || tab != sTab || cnt != sCnt || fs != sFs || tm != sTm || fl != sFl;
    const bool retry = sTried && !changed && sUnres > 0 && sRetry < MN_MAXRETRY && sFrames - sLastBuild > 600;
    if (!changed && !retry) return;
    const int flow = GameFlowId();
    if (flow == 2 || flow == 0xA || flow == 0x17) return; // a level is loading: try again after it
    if (sBuilds >= MN_MAXBUILDS) {
        sStop = true;
        Log("mapnames: build limit (%d) reached, the published snapshot stays", MN_MAXBUILDS);
        return;
    }
    char why[96];
    if (!GPig_FeatSigsNow(GF_MAPNAMES, why, sizeof(why))) {
        sStop = true;
        Log("mapnames: not built: code not recognised (%s); MapName knows the campaign maps only", why);
        return;
    }
    sTried = true; // the key is recorded for every attempt, so a failing build is not retried every frame
    sTab = tab; sCnt = cnt; sFs = fs; sTm = tm; sFl = fl;
    sLastBuild = sFrames;
    if (retry) sRetry++; else sRetry = 0;
    sBuilds++;
    int n = (int)cnt;
    if (n > MN_MAXROWS) n = MN_MAXROWS;
    if (!Readable((const void*)tab, (SIZE_T)n * MN_ROW)) { Log("mapnames: msc_leveld table 0x%08X not readable, not built", tab); return; }
    const int want = MnCountSEH((const BYTE*)tab, n);
    if (want < 0) { Log("mapnames: exception reading the msc_leveld table, not built"); return; }
    const size_t bytes = sizeof(ProxyMapSnap) + (want > 1 ? (size_t)(want - 1) * sizeof(ProxyMapRow) : 0);
    ProxyMapSnap* s = (ProxyMapSnap*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    if (!s) { Log("mapnames: out of memory, not built"); return; }
    int unres = 0;
    if (!MnFillSEH((const BYTE*)tab, n, (void*)fs, s, want, &unres)) {
        Log("mapnames: exception while building the cache, not published");
        HeapFree(GetProcessHeap(), 0, s);
        return;
    }
    sUnres = unres;
    InterlockedExchangePointer((PVOID volatile*)&g_snap, s);
    Log("mapnames: msc_leveld cache published: %d dev rows (%d with a map file, %d without%s), %d name texts unresolved%s",
        s->n, s->n - s->devNoFile, s->devNoFile, fs ? "" : "; file system not up: not checked", unres,
        unres > 0 && sRetry < MN_MAXRETRY ? " (retries later)" : "");
}
