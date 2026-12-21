// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Missile sound graft: the four sfx of the RDV homing missile (lock beep 0x2D701CD5, fire 0x2D70029F, model / flight
// 0x2D701CD4, explosion 0x2D7001BD) exist only in the RDV level banks 0x2D500064 / 0x2D500065. This file gives the
// resident speech bank 0x2D500069 (sb_speech of the language pack) a private, enlarged copy of its sound bank header that
// also holds those four sfx, with memory-wave rows that point at the real ADPCM bytes read from the user's own
// <game>\data\File_COM.bin / File_COM.000 (bank 0x2D500064, else 0x2D500065). The engine then plays them itself (3D
// placement, volume and its slider, variant shuffle, voice priority) on every map. No bank is loaded, no slot, group,
// node state or sample memory of the engine is touched: one aligned pointer, [node+0x24], is swapped by compare-and-swap.
// Engine model (Steam GForce.exe PE ts 0x4A27C5EF; every site below is a kSigsG entry):
//   * Bank manager BM = [0x98FDD0]: enabled byte +0x35C, active count word +0x1E, node list +0x10 (next = node+0). Node:
//     +8 state (4 = loaded), +0x18 bank hash, +0x1C slot, +0x20 sample base, +0x24 header copy, +0x28 sample size, +0x2C
//     voice count, +0x30 gain (state fade). The speech bank is requested by hash at boot (0x5A6E24) and at every level
//     load (0x467601); a request for a bank already in its slot in states 0..4 is dropped (0x5FA838), so its node and
//     header stay for the session. The audio shutdown (0x5FAB70) frees every [node+0x24] through the header free.
//   * Header copy = the bank file's SBNK block [0x800, +0x4C): 'SBNK', version 0x12, bank +8, slot +0xC, seven
//     {u32 count, s32 rel} pairs at +0x10..+0x47 (table base = field + 4 + rel): t1 sfx rows (16 B: id, rel params, rel
//     pool, count +0xC, play state +0xD, flags +0xE), t2 params (32 B), t3 pool refs (8 B: rel element | shuffle bit 0, rel
//     wave), t4 elements (0x10 + 4 * byte +0xC bytes: channel count +0xC, channel mask +0xD, per-channel bytes at +0x10 +
//     4k, 0x604757 / 0x6047A2; flags +9, bit 1 = nested sfx), t5 memory waves (28 B), t6 stream waves, t7 instant streams.
//   * Lookup 0x5FA490: the first node in state 4 whose header holds the id; its search 0x5FA0A0 reads [node+0x24] once
//     and binary-searches t1 (unsigned). Voice start 0x6003F4 keeps the row (voice+0x278) and the node (voice+0x27C); the
//     node serves the gain (0x5FFC1E), the voice count and the stop of its voices when it unloads (0x5FF364). The duration
//     query 0x5FA510 resolves through the row's self-relative offsets; a nested sfx element is played again by id
//     (0x6052C6), through the lookup.
//   * Pool element = ref + ([ref] & ~1) (0x605229), wave = ref + 4 + [ref+4]; a memory wave plays from the absolute
//     pointer [wave+0x10] (0x602B59) with no range check (0x5F4C70). The load turns t5 / t7 sample offsets into those
//     pointers once, in the state 3 -> 4 step (0x5FA2CB).
//   * At run time the engine writes into headers only the row play state +0xD and pool-ref bit 0 (shuffle, 0x5FE808).
//   * Header memory: alloc 0x5F9CE0(size) (cdecl, engine heap under its critical section, returns block + 0x800), free
//     0x5F9D10(p).
// Graft (this file):
//   * Source, once per process, on a thread of its own (no game memory, no engine calls): the pack index, MUSX / SBNK
//     checks, the four sfx rows with their params, pool refs, elements (size derived per element, every ref on a t4
//     element boundary found by walking t4) and memory-wave rows; the ADPCM bytes (DAT4 frame checks) go to one
//     VirtualAlloc buffer (0x20-aligned per wave, a zeroed guard page after the last) that is never freed. The files are
//     opened GENERIC_READ with FILE_SHARE_READ (the engine's own opens use GENERIC_READ + FILE_SHARE_READ, 0x6B7903).
//   * Build, main thread (Present), only in the FrontEnd flow (0x10), so the one allocation lands at a quiet point, before
//     any level data; outside the front end a needed build waits (the stand-ins play meanwhile). The speech header H is
//     copied and checked (bank, version, size, tables, sorted t1, no memory waves, none of the four ids); the copy's
//     shuffle state (t1 row +0xD, pool-ref bit 0) is reset to the bank file's state (0), because the audio thread may
//     write it while the copy is taken and a mark without its count makes the engine's shuffle pick (0x5FE855..0x5FE8B9)
//     index an uninitialised slot. Then the copy is enlarged in a private buffer: params, elements, wave rows
//     (+0x10 = absolute pointer into the buffer), pool refs (bit 0 clear), and a new sorted t1 at the end (H's rows
//     re-pointed + the 4 rows); besides that reset only +0x10 / +0x14 of the copied part change, so H's own t1 block and
//     every nested ref into it stay valid. t5 keeps count 0: the wave rows are reached through the pool refs only, so a
//     load relocation can never add a base to their absolute pointers. A replica of the engine's search and resolve
//     steps checks every row of the result against H and the source; then the engine allocator gives N, the copy goes
//     in, and InterlockedCompareExchange(node+0x24, N, H) publishes it. H is never freed (voices may hold rows in it).
//   * Every frame the bank list is walked again (no node pointer is kept across frames: the shutdown frees the node
//     pool). Mode off: CAS N -> H, N kept. Mode on with H back in the node: H's content is compared with the copy N came
//     from (masked: row +0xD, pool-ref bit 0) and N is published again (no new allocation, any flow); another engine
//     header (a reload) gets a new build in the front end, at most kMaxBuilds per session.
//   * Shutdown: the engine frees the installed header with its own free; N came from its allocator.
#include "gpig_internal.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

// ============================================================================================
// Engine addresses and constants
// ============================================================================================
static const DWORD kBankMgr = 0x0098FDD0, kSpeechBank = 0x2D500069;
static const DWORD kSrcBankA = 0x2D500064, kSrcBankB = 0x2D500065; // RDV level banks (byte-identical missile sfx)
static const DWORD kSfx[4] = {0x2D701CD5, 0x2D70029F, 0x2D701CD4, 0x2D7001BD}; // lock beep, fire, model / flight, explosion
static const DWORD kFnHdrAlloc = 0x005F9CE0, kFnHdrFree = 0x005F9D10;
static const DWORD kTagSbnk = 0x4B4E4253, kTagMusx = 0x5853554D, kTagPc = 0x5F5F4350; // "SBNK", "MUSX", "PC__"
enum { kMaxRef = 16, kMaxEl = 64, kMaxWv = 64, kMaxBuilds = 4, kMaxRows = 4096 };
static const DWORD kMaxHdr = 0x100000, kMaxWave = 0x400000, kMaxAdpcm = 0x200000, kGuard = 0x1000;
static const DWORD kRowSz[7] = {16, 32, 8, 0, 28, 24, 32}; // t1..t7 row sizes (t4 elements: 0x10 + 4 * byte +0xC)
typedef DWORD(__cdecl* HdrAlloc_t)(int size); // 0x5F9CE0
typedef void(__cdecl* HdrFree_t)(DWORD p);    // 0x5F9D10

// ============================================================================================
// Signatures (each code entry unique in .text)
// ============================================================================================
struct SgSig { const char* name; DWORD addr; const char* bytes; };
static const SgSig kSigsG[] = {
    {"SG_HdrAlloc", 0x005F9CE0UL, "8B 44 24 04 85 C0 7E 1F 05 FF 17 00 00 25 00 F8 FF FF 6A 20 50 E8 06 F6 01 00 83 C4 08 85 C0 74 06 05 00 08 00 00 C3"}, // header alloc (cdecl size) -> block + 0x800 (0x619300, engine heap)
    {"SG_HdrFree", 0x005F9D10UL, "8B 44 24 04 85 C0 74 0E 05 00 F8 FF FF 89 44 24 04 E9 0B F6 01 00 C3"}, // header free (cdecl p) -> 0x619331(p - 0x800)
    {"SG_BinSearch", 0x005FA0A0UL, "53 55 8B 6C 24 10 C7 45 00 00 00 00 00 8B 41 24 8B 48 10 56 8B 70 14 33 D2 83 E9 01 57 8D 5C 06 14"}, // sfx search: [node+0x24] read once, t1 count +0x10 / rows +0x14 + rel, unsigned compares
    {"SG_HdrRead", 0x005FA1C8UL, "8B 46 24 83 78 04 12 0F 85 E9 00 00 00 8B 50 08 89 56 18 8B 78 4C 50 81 EF 00 08 00 00"}, // load: SBNK version 0x12, header size = +0x4C - 0x800
    {"SG_LoadReloc", 0x005FA2CBUL, "8B 46 24 8B 50 34 33 C9 39 48 30 8D 54 02 34 7E 17 8D 42 10 90 8B 56 20 01 10 8B 56 24 83 C1 01 83 C0 1C 3B 4A 30 7C ED 8B"}, // load (state 3 -> 4): t5 wave+0x10 += node+0x20
    {"SG_BmLookup", 0x005FA490UL, "53 56 8B 71 10 85 F6 57 8B 7C 24 18 74 1D 8B 5C 24 10 83 7E 08 04 75 0D"}, // lookup: list +0x10, next node+0, first node in state 4 that holds the id
    {"SG_DurQuery", 0x005FA510UL, "51 8D 44 24 08 50 8B 44 24 0C 8D 54 24 04 52 50 E8 6B FF FF FF 84 C0 75 07 83 C8 FF"}, // duration query: lookup, then the row's self-relative offsets
    {"SG_BmSlot", 0x005FA770UL, "53 55 56 8B 74 24 10 8B 6E 1C 85 ED 57 75 4B 33 C0 39 81 60 03 00 00 7E 3E 8B B9 64 03 00 00 8B 76 18 81 E6 FF FF FF 00 8B D7 8D 9B 00 00 00 00"}, // bank node +0x18 bank, +0x1C slot
    {"SG_SlotDrop", 0x005FA838UL, "3B C6 74 3C 8B 50 08 3B D7 7C 05 83 FA 06 7E 30 83 FA 07 74 2B 8B 58 1C 33 DD F7 C3 FF FF FF 00 75 1E 8B 58 18 33 5E 18 F7 C3 FF FF FF 00 0F 84 68 FF"}, // request: a node in states 0..4 with the same slot and bank drops it
    {"SG_BmRequest", 0x005FA890UL, "53 56 8B F1 33 DB 38 9E 5C 03 00 00 74 54 66 83 7E 1E 14 7D 4D"}, // bank manager: enabled byte +0x35C, active count word +0x1E < 20
    {"SG_FreeAll", 0x005FAB70UL, "8B 46 24 50 E8 97 F1 FF FF 8B 46 04 0F 57 C0 83 C4 04 3B C3 89 5E 18"}, // audio shutdown: [node+0x24] freed through 0x5F9D10, state 7
    {"SG_PoolShuffle", 0x005FE808UL, "8B 96 78 02 00 00 0F B6 4A 0D 8B 86 8C 02 00 00 3B C8 72 39"}, // pool pick (shuffle): row+0xD and pool-ref bit0 written at run time
    {"SG_PoolPlay", 0x005FF9CBUL, "8B 86 78 02 00 00 F6 40 0E 01 74 2B 0F B6 48 0C 8B 50 08 8D 0C CA 03 C8"}, // voice row +0x278, pool via row+8 rel
    {"SG_StopNode", 0x005FF364UL, "8B 0F 83 C6 01 83 C7 04 85 C9 74 0F 39 A9 7C 02 00 00 75 E0"}, // unload: every voice whose node (voice+0x27C) is the node is stopped
    {"SG_Gain", 0x005FFC1EUL, "8B 96 7C 02 00 00 F3 0F 10 4A 30 F3 0F 10 96 9C 02 00 00 F3 0F 59 C0"}, // node +0x30 and the volume squared into the gain
    {"SG_VoiceStart", 0x006003F4UL, "8D AE 78 02 00 00 55 83 E8 01 8D BE 7C 02 00 00 57 89 8E 80 02 00 00 88 96 11 01 00 00 89 86 AC 02 00 00 51 8B 0D D0 FD 98 00 A3 C4 C1 90 00 E8 68 A0 FF FF 84 C0 0F 84 5F 05 00 00 8B 0F 83 79 08 04 0F 85 53 05 00 00 8B 45"}, // voice start: lookup into row +0x278 / node +0x27C, node state 4
    {"SG_DefVolume", 0x006004D2UL, "0F B6 47 19 F3 0F 2A C0 F3 0F 59 C1 F3 0F 11 86 9C 02 00 00"}, // params +0x19 volume * 0.01
    {"SG_WaveSrc", 0x00602B59UL, "8B 43 08 0F B6 48 0E 83 E1 07 89 4C 24 10 8B 50 10 89 54 24 14"}, // memory wave start = [wave+0x10] (absolute)
    {"SG_SrcInit", 0x005F4C70UL, "8B 44 24 04 8B 54 24 08 03 D0 89 51 0C 8B 54 24 0C 83 FA FF 89 41 04 89 41 08"}, // source Init: start / end / loop stored, no bounds
    {"SG_ElemChans", 0x00604757UL, "8B 87 84 00 00 00 55 33 ED 80 78 0C 00 0F 86 EB 00 00 00 F3 0F 10 1D A0 26 6F 00 53 BB BC FF FF FF B9 AC FF FF"}, // element: channel count +0xC, channel mask +0xD
    {"SG_ElemChanRd", 0x006047A2UL, "8B 8F 84 00 00 00 8D 04 33 0F BE 14 08"}, // element: per-channel bytes at +0x10 + 4k
    {"SG_ElemWave", 0x00605229UL, "8B 0A 83 E1 FE 8A 86 98 00 00 00 03 CA 89 8E 84 00 00 00"}, // element = ref + ([ref] & ~1)
    {"SG_NestedById", 0x006052C6UL, "8B 0A 8B 44 02 04 83 E1 FE 8A 54 11 09 C0 EA 06 22 D3 88 54 24 38 8B 4C 24 38 51 8B 0D CC FD 98 00 57 50 E8 72 BE FF FF"}, // nested sfx element (+9 bit1): replayed by id (0x601160)
    {"SG_SpeechBoot", 0x005A6E24UL, "6A 00 68 69 00 50 2D E8 3F 38 07 00"}, // boot: speech bank 0x2D500069 requested by hash
    {"SG_SpeechLevel", 0x00467601UL, "6A 00 8B F1 8B 0D C0 05 99 00 68 69 00 50 2D E8 5A 30 1B 00"}, // level load: speech bank 0x2D500069 requested by hash
};
static const int kSigGN = (int)(sizeof(kSigsG) / sizeof(kSigsG[0]));
static int g_sigG = 0; // 0 = not checked, 1 = every entry matches, -1 = refused (g_sigWhyG)
static char g_sigWhyG[96] = "";

static int HexNib(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}
static int SigMatchSEH(DWORD addr, const char* hex) { // 1 = match, 0 = mismatch, -1 = unreadable
    __try {
        const volatile BYTE* p = (const volatile BYTE*)addr;
        const char* s = hex;
        for (;;) {
            while (*s == ' ') s++;
            if (!*s) return 1;
            const int hi = HexNib(s[0]), lo = s[1] ? HexNib(s[1]) : -1;
            if (hi < 0 || lo < 0) return 0;
            if (*p != (BYTE)(hi * 16 + lo)) return 0;
            p++;
            s += 2;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static bool SigsOkG() { // main thread, once
    if (g_sigG == 0) {
        int bad = 0;
        for (int i = 0; i < kSigGN; i++) {
            const int r = SigMatchSEH(kSigsG[i].addr, kSigsG[i].bytes);
            if (r == 1) continue;
            if (!bad) _snprintf_s(g_sigWhyG, sizeof(g_sigWhyG), _TRUNCATE, "signature %s %s", kSigsG[i].name, r < 0 ? "unreadable" : "mismatch");
            GPLog("missile: graft sig MISMATCH %s @0x%08X (expected %s)", kSigsG[i].name, kSigsG[i].addr, kSigsG[i].bytes);
            bad++;
        }
        g_sigG = bad ? -1 : 1;
        GPLogNow("missile: graft signatures %d/%d match%s%s", kSigGN - bad, kSigGN, bad ? ": no graft, the stand-ins play, " : "",
                 bad ? g_sigWhyG : "");
    }
    return g_sigG == 1;
}

// ============================================================================================
// Byte-buffer helpers (private copies only: no game memory)
// ============================================================================================
static DWORD U32(const BYTE* b, DWORD o) { DWORD v; memcpy(&v, b + o, 4); return v; }
static int I32(const BYTE* b, DWORD o) { int v; memcpy(&v, b + o, 4); return v; }
static void P32(BYTE* b, DWORD o, DWORD v) { memcpy(b + o, &v, 4); }
static bool Fail(char* why, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(why, cap, _TRUNCATE, fmt, ap);
    va_end(ap);
    return false;
}

struct SgTab { DWORD n[7], base[7]; };
// Table pairs of a header copy of `size` bytes (base = field + 4 + rel): every base after the header fields and inside the
// copy, every fixed-size table's rows inside (t4 has no fixed row size: walked where it is used). false = malformed.
static bool Tables(const BYTE* h, DWORD size, SgTab* t) {
    if (size < 0x50) return false;
    for (int k = 0; k < 7; k++) {
        const DWORD f = 0x10 + 8 * (DWORD)k;
        const DWORD n = U32(h, f);
        const long long base = (long long)f + 4 + I32(h, f + 4);
        if (n > 0x100000 || base < 0x50 || base > (long long)size) return false;
        if (kRowSz[k] && base + (long long)n * kRowSz[k] > (long long)size) return false;
        t->n[k] = n;
        t->base[k] = (DWORD)base;
    }
    return true;
}
// Replica of the engine's sfx search 0x5FA0A0 over t1 (count +0x10, rows at +0x14 + rel): unsigned compares; on "less"
// lo moves to the upper middle, on "greater" hi to the middle, and lo == hi ends a miss. Returns the row offset or -1.
// The caller checked that t1 lies inside the copy.
static long Search(const BYTE* h, DWORD id) {
    const DWORD n = U32(h, 0x10);
    const DWORD base = 0x14 + (DWORD)I32(h, 0x14);
    if (!n) return -1;
    DWORD lo = 0, hi = n - 1;
    for (;;) {
        const DWORD mid = (lo + hi) >> 1;
        const DWORD v = U32(h, base + 16 * mid);
        if (v == id) return (long)(base + 16 * mid);
        if (lo == hi) return -1;
        if (v < id) lo = (lo + hi + 1) >> 1;
        else hi = mid;
        if (lo > hi) return -1;
    }
}
static bool Ascending(const BYTE* h, DWORD base, DWORD n) {
    for (DWORD i = 1; i < n; i++)
        if (!(U32(h, base + 16 * (i - 1)) < U32(h, base + 16 * i))) return false;
    return true;
}
static DWORD ElemSize(const BYTE* h, DWORD e) { return 0x10 + 4 * (DWORD)h[e + 0xC]; } // 0x604757: channel loop over +0xC
// e is the start of one of the n elements of t4 (walked from the table base, each 0x10 + 4 * byte +0xC long).
static bool ElemOnBoundary(const BYTE* h, DWORD size, DWORD t4, DWORD n, DWORD e) {
    DWORD p = t4;
    for (DWORD i = 0; i < n; i++) {
        if (p == e) return true;
        if (p > e || p + 0x10 > size) return false;
        p += ElemSize(h, p);
    }
    return false;
}

// ============================================================================================
// Source record (the reader thread fills it before g_srcState = SRC_READY; read-only afterwards)
// ============================================================================================
struct SgSfx { DWORD id; BYTE row[16]; BYTE par[32]; int nref; BYTE refEl[kMaxRef], refWv[kMaxRef]; };
struct SgSrc {
    DWORD bank, loc, len, hdrSize, dataSize;
    SgSfx sfx[4];
    int nel; BYTE el[kMaxEl][0x18]; DWORD elSize[kMaxEl], elSrc[kMaxEl];
    int nwv; BYTE wv[kMaxWv][28]; DWORD wvBuf[kMaxWv], wvSrc[kMaxWv]; // wave rows: +0x10 = bufVA + wvBuf[j]
    BYTE* buf; DWORD bufVA, bufBytes, adpcmEnd, adpcmBytes;
};
enum { SRC_IDLE = 0, SRC_READING = 1, SRC_READY = 2, SRC_FAILED = 3 };
static SgSrc g_src;
static volatile LONG g_srcState = SRC_IDLE;
static char g_srcWhy[200] = "";

struct SgFile { HANDLE h; LONGLONG size; };
static bool FOpen(SgFile* f, const wchar_t* path) {
    f->h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    f->size = 0;
    if (f->h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER s;
    if (!GetFileSizeEx(f->h, &s)) { CloseHandle(f->h); f->h = INVALID_HANDLE_VALUE; return false; }
    f->size = s.QuadPart;
    return true;
}
static bool FRead(SgFile* f, LONGLONG at, void* out, DWORD n) {
    if (at < 0 || at + (LONGLONG)n > f->size) return false;
    LARGE_INTEGER p;
    p.QuadPart = at;
    if (!SetFilePointerEx(f->h, p, NULL, FILE_BEGIN)) return false;
    BYTE* o = (BYTE*)out;
    while (n) {
        DWORD got = 0;
        if (!ReadFile(f->h, o, n, &got, NULL) || !got || got > n) return false;
        o += got;
        n -= got;
    }
    return true;
}
static void FClose(SgFile* f) {
    if (f->h != INVALID_HANDLE_VALUE) CloseHandle(f->h);
    f->h = INVALID_HANDLE_VALUE;
}
static void* VAlloc(DWORD n) { return VirtualAlloc(NULL, n ? n : 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE); }
static void VFree(void* p) { if (p) VirtualFree(p, 0, MEM_RELEASE); }

// One element / wave of the source, deduplicated by its offset in the source header. -1 = table full.
static int AddEl(SgSrc* s, const BYTE* h, DWORD e) {
    for (int i = 0; i < s->nel; i++) if (s->elSrc[i] == e) return i;
    if (s->nel >= kMaxEl) return -1;
    const int i = s->nel++;
    s->elSrc[i] = e;
    s->elSize[i] = ElemSize(h, e);
    memcpy(s->el[i], h + e, s->elSize[i]);
    return i;
}
static int AddWv(SgSrc* s, const BYTE* h, DWORD w) {
    for (int i = 0; i < s->nwv; i++) if (s->wvSrc[i] == w) return i;
    if (s->nwv >= kMaxWv) return -1;
    const int i = s->nwv++;
    s->wvSrc[i] = w;
    memcpy(s->wv[i], h + w, 28);
    return i;
}

// The four sfx of the source header h (hsz bytes, tables t): rows, params, pool refs, elements, wave rows.
static bool SrcSfx(SgSrc* s, const BYTE* h, DWORD hsz, const SgTab& t, char* why, size_t wc) {
    for (int k = 0; k < 4; k++) {
        const DWORD id = kSfx[k];
        const long r = Search(h, id);
        if (r < 0) return Fail(why, wc, "sfx 0x%08X is not in bank 0x%08X", id, s->bank);
        SgSfx& x = s->sfx[k];
        x.id = id;
        memcpy(x.row, h + r, 16);
        const int cnt = h[r + 0xC];
        if (cnt < 1 || cnt > kMaxRef) return Fail(why, wc, "sfx 0x%08X: pool count %d", id, cnt);
        x.nref = cnt;
        const long long par = (long long)r + 4 + I32(h, (DWORD)r + 4);
        if (par < t.base[1] || par + 32 > (long long)t.base[1] + 32LL * t.n[1] || (par - t.base[1]) % 32)
            return Fail(why, wc, "sfx 0x%08X: params outside t2", id);
        memcpy(x.par, h + par, 32);
        const long long pool = (long long)r + 8 + I32(h, (DWORD)r + 8);
        if (pool < t.base[2] || pool + 8LL * cnt > (long long)t.base[2] + 8LL * t.n[2] || (pool - t.base[2]) % 8)
            return Fail(why, wc, "sfx 0x%08X: pool refs outside t3", id);
        for (int m = 0; m < cnt; m++) {
            const DWORD q = (DWORD)pool + 8 * (DWORD)m;
            const long long e = (long long)q + (I32(h, q) & ~1), w = (long long)q + 4 + I32(h, q + 4);
            if (e < 0 || e + 0x10 > (long long)hsz || !ElemOnBoundary(h, hsz, t.base[3], t.n[3], (DWORD)e))
                return Fail(why, wc, "sfx 0x%08X ref %d: element not on a t4 element", id, m);
            const int ch = h[e + 0xC];
            if (ch < 1 || ch > 2 || e + ElemSize(h, (DWORD)e) > (long long)hsz) return Fail(why, wc, "sfx 0x%08X ref %d: element channels %d", id, m, ch);
            if (h[e + 9] & 2) return Fail(why, wc, "sfx 0x%08X ref %d: nested sfx element", id, m);
            if (w < t.base[4] || w + 28 > (long long)t.base[4] + 28LL * t.n[4] || (w - t.base[4]) % 28)
                return Fail(why, wc, "sfx 0x%08X ref %d: wave not a memory wave (t5)", id, m);
            const int ei = AddEl(s, h, (DWORD)e), wi = AddWv(s, h, (DWORD)w);
            if (ei < 0 || wi < 0) return Fail(why, wc, "too many elements / waves");
            x.refEl[m] = (BYTE)ei;
            x.refWv[m] = (BYTE)wi;
        }
    }
    return true;
}

// Wave rows of the source: format checks, buffer layout (0x20-aligned per wave), then the ADPCM bytes (DAT4 frames:
// step index <= 88, marker 'A'..'Z') into one buffer with a zeroed guard after the last wave.
static bool SrcWaves(SgSrc* s, SgFile* pk, char* why, size_t wc) {
    DWORD at = 0;
    for (int j = 0; j < s->nwv; j++) {
        const BYTE* w = s->wv[j];
        const DWORD hash = U32(w, 0), ns = U32(w, 4), off = U32(w, 0x10), size = U32(w, 0x14);
        const int ls = I32(w, 8), lb = I32(w, 0x18);
        const DWORD rate = (DWORD)w[0xC] | ((DWORD)w[0xD] << 8), codec = w[0xE], ch = w[0xF];
        if ((hash & 0xFFF00000) != 0x2DA00000) return Fail(why, wc, "wave %d: hash 0x%08X", j, hash);
        if ((codec != 0x11 && codec != 0x14) || ch < 1 || ch > 2 || rate < 8000 || rate > 48000)
            return Fail(why, wc, "wave 0x%08X: codec 0x%02X, %u channels, %u Hz", hash, codec, ch, rate);
        if (!size || size > kMaxWave || (unsigned long long)off + size > s->dataSize) return Fail(why, wc, "wave 0x%08X: data outside the bank", hash);
        if (codec == 0x11 && (size % 0x20 || (size / 0x20) / ch * 56 < ns)) return Fail(why, wc, "wave 0x%08X: DAT4 frames vs samples", hash);
        if (codec == 0x14 && (unsigned long long)size < (unsigned long long)ns * 2 * ch) return Fail(why, wc, "wave 0x%08X: PCM size vs samples", hash);
        if (!(ls == -1 || (ls >= 0 && (DWORD)ls < ns)) || !(lb == -1 || (lb >= 0 && (DWORD)lb < size)))
            return Fail(why, wc, "wave 0x%08X: loop fields", hash);
        at = (at + 0x1F) & ~0x1Fu;
        s->wvBuf[j] = at;
        at += size;
        if (at > kMaxAdpcm) return Fail(why, wc, "sample data above 0x%X bytes", kMaxAdpcm);
    }
    s->adpcmEnd = at;
    s->bufBytes = ((at + 0xFFF) & ~0xFFFu) + kGuard; // VirtualAlloc zero-fills: the guard page reads as silence
    s->buf = (BYTE*)VAlloc(s->bufBytes);
    if (!s->buf) return Fail(why, wc, "no memory for 0x%X bytes of samples (error %u)", s->bufBytes, GetLastError());
    s->bufVA = (DWORD)(UINT_PTR)s->buf;
    s->adpcmBytes = 0;
    for (int j = 0; j < s->nwv; j++) {
        BYTE* w = s->wv[j];
        const DWORD size = U32(w, 0x14);
        BYTE* d = s->buf + s->wvBuf[j];
        if (!FRead(pk, (LONGLONG)s->loc + (LONGLONG)(s->hdrSize + 0x800) + U32(w, 0x10), d, size))
            return Fail(why, wc, "read of wave 0x%08X failed (error %u)", U32(w, 0), GetLastError());
        if (w[0xE] == 0x11)
            for (DWORD f = 0; f < size; f += 0x20)
                if (d[f + 2] > 88 || d[f + 3] < 'A' || d[f + 3] > 'Z') return Fail(why, wc, "wave 0x%08X: DAT4 frame %u malformed", U32(w, 0), f / 0x20);
        P32(w, 0x10, s->bufVA + s->wvBuf[j]);
        s->adpcmBytes += size;
    }
    return true;
}

// The whole source from the data folder dir (with a trailing backslash). Reader thread only; files and our own memory.
static bool SrcLoad(const wchar_t* dir, SgSrc* s, char* why, size_t wc) {
    memset(s, 0, sizeof(*s));
    wchar_t path[MAX_PATH + 32];
    if (_snwprintf_s(path, MAX_PATH + 32, _TRUNCATE, L"%lsFile_COM.bin", dir) < 0) return Fail(why, wc, "data path too long");
    SgFile fi;
    if (!FOpen(&fi, path)) return Fail(why, wc, "cannot open data\\File_COM.bin (error %u)", GetLastError());
    if (fi.size < 0x14 || fi.size > 0x100000) { FClose(&fi); return Fail(why, wc, "File_COM.bin size %lld", fi.size); }
    BYTE* idx = (BYTE*)VAlloc((DWORD)fi.size);
    const bool rd = idx && FRead(&fi, 0, idx, (DWORD)fi.size);
    FClose(&fi);
    if (!rd) { VFree(idx); return Fail(why, wc, "read of File_COM.bin failed"); }
    // index: version 7, count +8, 0x1C-byte entries from +0x14 {len, hash, version, flags, locations, offset, data file no.}
    const DWORD n = U32(idx, 8);
    if (U32(idx, 0) != 7 || n > 0x10000 || 0x14 + 0x1CULL * n > (unsigned long long)fi.size) { VFree(idx); return Fail(why, wc, "File_COM.bin: not a version 7 pack index"); }
    long ent = -1;
    for (DWORD i = 0; i < n && ent < 0; i++) if (U32(idx, 0x14 + 0x1C * i + 4) == kSrcBankA) ent = (long)(0x14 + 0x1C * i);
    for (DWORD i = 0; i < n && ent < 0; i++) if (U32(idx, 0x14 + 0x1C * i + 4) == kSrcBankB) ent = (long)(0x14 + 0x1C * i);
    if (ent < 0) { VFree(idx); return Fail(why, wc, "File_COM.bin lists neither RDV bank 0x2D500064 nor 0x2D500065"); }
    s->len = U32(idx, (DWORD)ent);
    s->bank = U32(idx, (DWORD)ent + 4);
    const DWORD ver = U32(idx, (DWORD)ent + 8), nloc = U32(idx, (DWORD)ent + 0x10), fileNo = U32(idx, (DWORD)ent + 0x18);
    s->loc = U32(idx, (DWORD)ent + 0x14);
    VFree(idx);
    if (ver != 10 || nloc < 1 || s->len < 0x850 || s->len > 0x4000000) return Fail(why, wc, "bank 0x%08X: pack entry version %u / size 0x%X", s->bank, ver, s->len);
    if (fileNo != 0) return Fail(why, wc, "bank 0x%08X lies in data file File_COM.%03u (only File_COM.000 is read)", s->bank, fileNo);
    if (_snwprintf_s(path, MAX_PATH + 32, _TRUNCATE, L"%lsFile_COM.000", dir) < 0) return Fail(why, wc, "data path too long");
    SgFile pk;
    if (!FOpen(&pk, path)) return Fail(why, wc, "cannot open data\\File_COM.000 (error %u)", GetLastError());
    bool ok = false;
    BYTE* h = NULL;
    BYTE mh[0x850];
    do {
        if ((LONGLONG)s->loc + s->len > pk.size) { Fail(why, wc, "bank 0x%08X lies outside File_COM.000", s->bank); break; }
        if (!FRead(&pk, s->loc, mh, sizeof(mh))) { Fail(why, wc, "read of bank 0x%08X failed", s->bank); break; }
        if (U32(mh, 0) != kTagMusx || U32(mh, 4) != s->bank || U32(mh, 8) != 10 || U32(mh, 0xC) != s->len || U32(mh, 0x10) != kTagPc) {
            Fail(why, wc, "bank 0x%08X: not a MUSX v10 PC file", s->bank);
            break;
        }
        if (U32(mh, 0x800) != kTagSbnk || U32(mh, 0x804) != 0x12 || U32(mh, 0x808) != s->bank) { Fail(why, wc, "bank 0x%08X: not an SBNK v0x12 bank", s->bank); break; }
        const DWORD doff = U32(mh, 0x84C);
        s->dataSize = U32(mh, 0x848);
        s->hdrSize = doff - 0x800;
        if (doff < 0x850 || s->hdrSize > kMaxHdr || (s->hdrSize & 3) || (unsigned long long)doff + s->dataSize > s->len) {
            Fail(why, wc, "bank 0x%08X: header / data sizes 0x%X / 0x%X", s->bank, s->hdrSize, s->dataSize);
            break;
        }
        h = (BYTE*)VAlloc(s->hdrSize);
        if (!h || !FRead(&pk, (LONGLONG)s->loc + 0x800, h, s->hdrSize)) { Fail(why, wc, "read of the bank header failed"); break; }
        SgTab t;
        if (!Tables(h, s->hdrSize, &t)) { Fail(why, wc, "bank 0x%08X: a table lies outside the header", s->bank); break; }
        if (t.n[0] < 1 || t.n[0] > kMaxRows || !Ascending(h, t.base[0], t.n[0])) { Fail(why, wc, "bank 0x%08X: sfx rows not sorted", s->bank); break; }
        if (!SrcSfx(s, h, s->hdrSize, t, why, wc)) break;
        if (!SrcWaves(s, &pk, why, wc)) break;
        ok = true;
    } while (0);
    FClose(&pk);
    VFree(h);
    if (!ok && s->buf) { VFree(s->buf); s->buf = NULL; s->bufVA = 0; }
    return ok;
}

static DWORD WINAPI SrcThread(LPVOID) {
    wchar_t dir[MAX_PATH + 8];
    char why[200] = "";
    bool ok = false;
    const DWORD len = GetModuleFileNameW(NULL, dir, MAX_PATH);
    wchar_t* slash = len && len < MAX_PATH ? wcsrchr(dir, L'\\') : NULL;
    if (!slash) {
        Fail(why, sizeof(why), "game folder unknown");
    } else {
        slash[1] = 0;
        if (wcslen(dir) + 6 > MAX_PATH) Fail(why, sizeof(why), "data path too long");
        else { wcscat_s(dir, MAX_PATH + 8, L"data\\"); ok = SrcLoad(dir, &g_src, why, sizeof(why)); }
    }
    strncpy_s(g_srcWhy, sizeof(g_srcWhy), why, _TRUNCATE);
    InterlockedExchange(&g_srcState, ok ? SRC_READY : SRC_FAILED); // full barrier: g_src / g_srcWhy are complete before
    return 0;
}
static void SrcStart() { // main thread; the reader runs once per process
    if (InterlockedCompareExchange(&g_srcState, SRC_READING, SRC_IDLE) != SRC_IDLE) return;
    HANDLE th = CreateThread(NULL, 0, SrcThread, NULL, 0, NULL);
    if (th) { CloseHandle(th); return; }
    _snprintf_s(g_srcWhy, sizeof(g_srcWhy), _TRUNCATE, "reader thread not started (error %u)", GetLastError());
    InterlockedExchange(&g_srcState, SRC_FAILED);
}

// ============================================================================================
// Host header check, graft build and self-check (private buffers only)
// ============================================================================================
// The speech header as this file expects it: SBNK v0x12 of bank 0x2D500069, header size = [+0x4C] - 0x800 = size,
// tables inside, 1..4096 sfx rows sorted ascending, no memory waves (t5 count 0), none of the four sfx.
static bool HostOk(const BYTE* h, DWORD size, SgTab* t, char* why, size_t wc) {
    if (size < 0x50 || size > kMaxHdr || (size & 3)) return Fail(why, wc, "header size 0x%X", size);
    if (U32(h, 0) != kTagSbnk || U32(h, 4) != 0x12 || U32(h, 8) != kSpeechBank) return Fail(why, wc, "not the SBNK v0x12 header of bank 0x2D500069");
    if (U32(h, 0x4C) - 0x800 != size) return Fail(why, wc, "header size field changed");
    if (!Tables(h, size, t)) return Fail(why, wc, "a table lies outside the header");
    if (t->n[0] < 1 || t->n[0] > kMaxRows || !Ascending(h, t->base[0], t->n[0])) return Fail(why, wc, "sfx rows (%u) not sorted", t->n[0]);
    if (t->n[4]) return Fail(why, wc, "the bank has %u memory waves (expected 0)", t->n[4]);
    for (int k = 0; k < 4; k++) if (Search(h, kSfx[k]) >= 0) return Fail(why, wc, "the bank holds sfx 0x%08X already", kSfx[k]);
    return true;
}

// The shuffle state of a header copy back to the bank file's state: t1 row +0xD = 0 and bit 0 of every pool ref = 0.
static void ClearShuffle(BYTE* h, const SgTab& t) {
    for (DWORD i = 0; i < t.n[0]; i++) h[t.base[0] + 16 * i + 0xD] = 0;
    for (DWORD i = 0; i < t.n[2]; i++) h[t.base[2] + 8 * i] &= 0xFE;
}

struct SgLayout { DWORD hostSize, hostN, hostT1, hostT3, hostRefs, par[4], el[kMaxEl], wv[kMaxWv], ref[4], t1, n, size; };
static void LayoutOf(const SgSrc* s, DWORD hostSize, const SgTab& ht, SgLayout* L) {
    memset(L, 0, sizeof(*L));
    L->hostSize = hostSize;
    L->hostN = ht.n[0];
    L->hostT1 = ht.base[0];
    L->hostT3 = ht.base[2];
    L->hostRefs = ht.n[2];
    DWORD o = hostSize;
    for (int k = 0; k < 4; k++) { L->par[k] = o; o += 32; }
    for (int i = 0; i < s->nel; i++) { L->el[i] = o; o += s->elSize[i]; }
    for (int j = 0; j < s->nwv; j++) { L->wv[j] = o; o += 28; }
    for (int k = 0; k < 4; k++) { L->ref[k] = o; o += 8 * (DWORD)s->sfx[k].nref; }
    L->t1 = (o + 15) & ~15u;
    L->n = L->hostN + 4;
    L->size = L->t1 + 16 * L->n;
}
// The grafted header into g (L->size bytes, zeroed by the caller): host copy, params, elements, wave rows, pool refs, then
// t1 = the host rows re-pointed + the four rows, merged in ascending order; +0x10 / +0x14 = the new t1.
static void Build(const BYTE* host, const SgSrc* s, const SgLayout& L, BYTE* g) {
    memcpy(g, host, L.hostSize);
    for (int k = 0; k < 4; k++) memcpy(g + L.par[k], s->sfx[k].par, 32);
    for (int i = 0; i < s->nel; i++) memcpy(g + L.el[i], s->el[i], s->elSize[i]);
    for (int j = 0; j < s->nwv; j++) memcpy(g + L.wv[j], s->wv[j], 28);
    for (int k = 0; k < 4; k++)
        for (int m = 0; m < s->sfx[k].nref; m++) {
            const DWORD q = L.ref[k] + 8 * (DWORD)m;
            P32(g, q, L.el[s->sfx[k].refEl[m]] - q); // even: bit 0 (shuffle mark) clear
            P32(g, q + 4, L.wv[s->sfx[k].refWv[m]] - (q + 4));
        }
    int ord[4] = {0, 1, 2, 3}; // the four rows in ascending id order
    for (int a = 0; a < 4; a++)
        for (int b = a + 1; b < 4; b++)
            if (kSfx[ord[b]] < kSfx[ord[a]]) { const int x = ord[a]; ord[a] = ord[b]; ord[b] = x; }
    DWORD hi = 0;
    int ni = 0;
    for (DWORD i = 0; i < L.n; i++) {
        const DWORD a = L.t1 + 16 * i;
        const bool takeNew = ni < 4 && (hi >= L.hostN || kSfx[ord[ni]] < U32(host, L.hostT1 + 16 * hi));
        if (takeNew) {
            const int k = ord[ni++];
            P32(g, a, kSfx[k]);
            P32(g, a + 4, L.par[k] - (a + 4));
            P32(g, a + 8, L.ref[k] - (a + 8));
            memcpy(g + a + 12, s->sfx[k].row + 12, 4); // count, play state, flags, pad as in the bank file
        } else {
            const DWORD r = L.hostT1 + 16 * hi++;
            P32(g, a, U32(host, r));
            P32(g, a + 4, (DWORD)((long long)r + 4 + I32(host, r + 4) - (a + 4)));
            P32(g, a + 8, (DWORD)((long long)r + 8 + I32(host, r + 8) - (a + 8)));
            memcpy(g + a + 12, host + r + 12, 4);
        }
    }
    P32(g, 0x10, L.n);
    P32(g, 0x14, L.t1 - 0x14);
}
// The engine's view of the result (search replica + the resolve steps of 0x6003A0 / 0x5FF9CB / 0x605229): every host sfx
// resolves to the same params / pool as in the host, every new sfx to the source bytes; t1 sorted; every row target inside;
// the shuffle state is the bank file's (every t1 row +0xD = 0, every pool ref bit 0 clear).
static bool Check(const BYTE* host, const BYTE* g, const SgLayout& L, const SgSrc* s, char* why, size_t wc) {
    if (memcmp(g, host, 0x10) || memcmp(g + 0x18, host + 0x18, L.hostSize - 0x18)) return Fail(why, wc, "self-check: copied part differs");
    if (U32(g, 0x10) != L.n || 0x14 + (DWORD)I32(g, 0x14) != L.t1) return Fail(why, wc, "self-check: t1 pair");
    if (!Ascending(g, L.t1, L.n)) return Fail(why, wc, "self-check: t1 not sorted");
    for (DWORD i = 0; i < L.n; i++) if (g[L.t1 + 16 * i + 0xD]) return Fail(why, wc, "self-check: row %u play state set", i);
    for (DWORD i = 0; i < L.hostN; i++) if (g[L.hostT1 + 16 * i + 0xD]) return Fail(why, wc, "self-check: host row %u play state set", i);
    for (DWORD i = 0; i < L.hostRefs; i++) if (g[L.hostT3 + 8 * i] & 1) return Fail(why, wc, "self-check: host pool ref %u bit 0", i);
    for (DWORD i = 0; i < L.n; i++) {
        const DWORD a = L.t1 + 16 * i;
        const long long p = (long long)a + 4 + I32(g, a + 4), q = (long long)a + 8 + I32(g, a + 8);
        if (p < 0x50 || p + 32 > (long long)L.size || q < 0x50 || q + 8LL * g[a + 0xC] > (long long)L.size)
            return Fail(why, wc, "self-check: row %u targets outside", i);
    }
    for (DWORD j = 0; j < L.hostN; j++) {
        const DWORD r = L.hostT1 + 16 * j, id = U32(host, r);
        const long a = Search(g, id);
        if (a < 0 || Search(host, id) != (long)r) return Fail(why, wc, "self-check: sfx 0x%08X not found", id);
        if ((long long)a + 4 + I32(g, (DWORD)a + 4) != (long long)r + 4 + I32(host, r + 4) ||
            (long long)a + 8 + I32(g, (DWORD)a + 8) != (long long)r + 8 + I32(host, r + 8) || memcmp(g + a + 12, host + r + 12, 4))
            return Fail(why, wc, "self-check: sfx 0x%08X resolves elsewhere", id);
    }
    for (int k = 0; k < 4; k++) {
        const SgSfx& x = s->sfx[k];
        const long a = Search(g, x.id);
        if (a < 0) return Fail(why, wc, "self-check: sfx 0x%08X not found", x.id);
        const DWORD p = (DWORD)(a + 4 + I32(g, (DWORD)a + 4)), pool = (DWORD)(a + 8 + I32(g, (DWORD)a + 8));
        if (memcmp(g + p, x.par, 32) || memcmp(g + a + 12, x.row + 12, 4) || g[a + 0xC] != x.nref)
            return Fail(why, wc, "self-check: sfx 0x%08X row / params", x.id);
        for (int m = 0; m < x.nref; m++) {
            const DWORD q = pool + 8 * (DWORD)m;
            if (I32(g, q) & 1) return Fail(why, wc, "self-check: sfx 0x%08X ref %d bit 0", x.id, m);
            const long long e = (long long)q + I32(g, q), w = (long long)q + 4 + I32(g, q + 4);
            if (e < 0 || e + 0x10 > (long long)L.size || e + ElemSize(g, (DWORD)e) > (long long)L.size || w < 0 || w + 28 > (long long)L.size)
                return Fail(why, wc, "self-check: sfx 0x%08X ref %d outside", x.id, m);
            const int ei = x.refEl[m], wi = x.refWv[m];
            if (ElemSize(g, (DWORD)e) != s->elSize[ei] || memcmp(g + e, s->el[ei], s->elSize[ei]) || memcmp(g + w, s->wv[wi], 28))
                return Fail(why, wc, "self-check: sfx 0x%08X ref %d element / wave", x.id, m);
            const DWORD ptr = U32(g, (DWORD)w + 0x10), sz = U32(g, (DWORD)w + 0x14);
            if (ptr < s->bufVA || (unsigned long long)ptr + sz > (unsigned long long)s->bufVA + s->adpcmEnd)
                return Fail(why, wc, "self-check: sfx 0x%08X ref %d sample pointer", x.id, m);
        }
    }
    return true;
}
// a and b hold the same host header: equal except what the engine writes into a header at run time (t1 row +0xD, bit 0
// of each pool ref's first word). t = the tables of a.
static bool SameHost(const BYTE* a, const BYTE* b, DWORD size, const SgTab& t) {
    if (!memcmp(a, b, size)) return true;
    for (DWORD o = 0; o < size; o++) {
        if (a[o] == b[o]) continue;
        if (o >= t.base[0] && o < t.base[0] + 16 * t.n[0] && (o - t.base[0]) % 16 == 0xD) continue;
        if (o >= t.base[2] && o < t.base[2] + 8 * t.n[2] && (o - t.base[2]) % 8 == 0 && !((a[o] ^ b[o]) & ~1)) continue;
        return false;
    }
    return true;
}

// ============================================================================================
// Engine side (main thread). Game reads / writes sit in SEH-only functions; the two engine calls (alloc / free) do not.
// ============================================================================================
enum { SG_OFF = 0, SG_READING, SG_WAIT, SG_ON, SG_REMOVED, SG_REFUSED };
static const char* const kStName[] = {"off", "reading", "waiting", "installed", "removed", "refused"};
struct SgState {
    int st;
    bool want;
    DWORD node, cur;          // the last walk (display only: no node or header pointer is used across frames)
    DWORD orig, mine;         // the engine header the graft copied / the grafted header (one of them is in the node)
    BYTE* origCopy;           // private copy of orig at the build: the content a re-install compares with
    SgTab origTab;
    SgLayout lay;
    DWORD refused;            // an engine header this file refused (not retried)
    int builds;
    char why[200];
    bool srcLogged;
    bool waitFe;              // a build is needed and waits for the FrontEnd flow
};
static SgState g_g;

// The speech bank's node: the bank manager [0x98FDD0] (enabled byte +0x35C == 1, active count word +0x1E in 0..20), its
// list +0x10 (next = node+0, at most 32 nodes), the first node of bank 0x2D500069 in state 4 (the state the lookup
// 0x5FA490 takes). 1 = found (*node, *hdr = its header copy), 0 = none, -1 = unreadable.
static int SpeechNodeSEH(DWORD* node, DWORD* hdr) {
    __try {
        *node = *hdr = 0;
        const DWORD bm = Rd(kBankMgr);
        if (!bm || *(const volatile BYTE*)(bm + 0x35C) != 1) return -1;
        const int active = *(const volatile short*)(bm + 0x1E);
        if (active < 0 || active > 20) return -1;
        DWORD n = Rd(bm + 0x10);
        for (int i = 0; i < 32 && n; i++) {
            if (Rd(n + 0x18) == kSpeechBank && Rd(n + 8) == 4) {
                const DWORD h = Rd(n + 0x24);
                if (!h) return 0;
                *node = n;
                *hdr = h;
                return 1;
            }
            n = Rd(n);
        }
        return n ? -1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// x is the grafted header of this file (not an engine header that reuses its address): bank, t1 pair, first wave row's
// sample pointer. 1 = ours, 0 = not, -1 = unreadable.
static int OursSEH(DWORD x) {
    __try {
        return Rd(x + 8) == kSpeechBank && Rd(x + 0x10) == g_g.lay.n && Rd(x + 0x14) == g_g.lay.t1 - 0x14 &&
                       Rd(x + g_g.lay.wv[0] + 0x10) == g_src.bufVA + g_src.wvBuf[0]
                   ? 1
                   : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// Header size of an engine header (SBNK tag, version 0x12, [+0x4C] - 0x800). 0 = not such a header / unreadable.
static DWORD HdrSizeSEH(DWORD x) {
    __try {
        if (Rd(x) != kTagSbnk || Rd(x + 4) != 0x12) return 0;
        const DWORD sz = Rd(x + 0x4C) - 0x800;
        return sz >= 0x50 && sz <= kMaxHdr ? sz : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int SnapSEH(DWORD x, BYTE* out, DWORD n) {
    __try {
        memcpy(out, (const void*)x, n);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int PutSEH(DWORD dst, const BYTE* src, DWORD n) { // our freshly allocated header: copy, then read back
    __try {
        memcpy((void*)dst, src, n);
        return memcmp((const void*)dst, src, n) ? 0 : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// [node+0x24]: want when it holds expect. 1 = swapped, 0 = it held something else, -1 = unreadable.
static int SwapSEH(DWORD node, DWORD want, DWORD expect) {
    __try {
        return (DWORD)InterlockedCompareExchange((volatile LONG*)(node + 0x24), (LONG)want, (LONG)expect) == expect ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static bool QuietFlow(int f) { return f == 0x10; } // FrontEnd: the one engine allocation lands before any level data
static void Refuse(DWORD hdr, const char* why) {
    g_g.refused = hdr;
    g_g.st = SG_REFUSED;
    strncpy_s(g_g.why, sizeof(g_g.why), why, _TRUNCATE);
    GPLogNow("missile: graft refused on speech header 0x%08X: %s; the missile sounds use the stand-ins", hdr, why);
}
// The node holds an engine header other than both of ours: our pair is dropped without touching either header (the
// engine freed the one it held; the other stays allocated, voices may hold rows in it).
static void ForgetPair(const char* why, DWORD cur) {
    if (!g_g.mine) return;
    GPLogNow("missile: graft: %s (header 0x%08X; grafted copy 0x%08X and engine copy 0x%08X dropped): a graft wanted on it is a "
             "new build", why, cur, g_g.mine, g_g.orig);
    VFree(g_g.origCopy);
    g_g.origCopy = NULL;
    g_g.mine = g_g.orig = 0;
}

// A new graft for the engine header x of node: copy + check, build + self-check in private memory, then the engine's
// allocator, the copy, and the compare-and-swap. Engine calls run outside every SEH frame of this file.
static void BuildFor(DWORD node, DWORD x) {
    char why[200];
    if (g_g.builds >= kMaxBuilds) { Refuse(x, "the speech header changed too often this session"); return; }
    const DWORD size = HdrSizeSEH(x);
    if (!size) { Refuse(x, "not an SBNK v0x12 header"); return; }
    BYTE* snap = (BYTE*)VAlloc(size);
    if (!snap) { GPLogNow("missile: graft: no memory for a 0x%X-byte copy", size); return; }
    SgTab t;
    if (SnapSEH(x, snap, size) != 1) { VFree(snap); GPLog("missile: graft: speech header 0x%08X unreadable", x); return; }
    if (!HostOk(snap, size, &t, why, sizeof(why))) { VFree(snap); Refuse(x, why); return; }
    ClearShuffle(snap, t); // the snapshot is not atomic: a pick during the copy can leave a mark without its count
    SgLayout L;
    LayoutOf(&g_src, size, t, &L);
    BYTE* b = (BYTE*)VAlloc(L.size);
    if (!b) { VFree(snap); GPLogNow("missile: graft: no memory for a 0x%X-byte build", L.size); return; }
    Build(snap, &g_src, L, b);
    if (!Check(snap, b, L, &g_src, why, sizeof(why))) { VFree(b); VFree(snap); Refuse(x, why); return; }
    DWORD node2 = 0, x2 = 0;
    if (SpeechNodeSEH(&node2, &x2) != 1 || node2 != node || x2 != x) { VFree(b); VFree(snap); return; } // changed meanwhile: next frame
    g_g.builds++;
    const DWORD n = ((HdrAlloc_t)kFnHdrAlloc)((int)L.size);
    if (!n) { VFree(b); VFree(snap); Refuse(x, "the engine's header allocation failed"); return; }
    const int put = PutSEH(n, b, L.size);
    const int sw = put == 1 ? SwapSEH(node, n, x) : -1;
    VFree(b);
    if (sw != 1) { // never published: the engine's own free takes it back
        ((HdrFree_t)kFnHdrFree)(n);
        VFree(snap);
        GPLog("missile: graft: publish on node 0x%08X did not take (copy %d, swap %d): next frame", node, put, sw);
        return;
    }
    VFree(g_g.origCopy);
    g_g.origCopy = snap;
    g_g.origTab = t;
    g_g.lay = L;
    g_g.orig = x;
    g_g.mine = n;
    g_g.st = SG_ON;
    g_g.why[0] = 0;
    GPLogNow("missile: graft on speech bank 0x2D500069 (node 0x%08X): +4 sfx, %d waves (0x%X bytes) from File_COM 0x%08X; header 0x%08X "
             "(0x%X bytes, %u sfx) -> 0x%08X (0x%X bytes, %u sfx)", node, g_src.nwv, g_src.adpcmBytes, g_src.bank, x, size, t.n[0], n,
             L.size, L.n);
}

void GPSndGraftFrame(bool want) {
    if (!g_gpActive || GetCurrentThreadId() != g_mainTid) return;
    g_g.want = want;
    g_g.waitFe = false;
    if (!SigsOkG()) { g_g.st = SG_REFUSED; strncpy_s(g_g.why, sizeof(g_g.why), g_sigWhyG, _TRUNCATE); return; }
    if (want) SrcStart();
    const LONG ss = InterlockedCompareExchange(&g_srcState, SRC_IDLE, SRC_IDLE); // a read with a full barrier
    if ((ss == SRC_READY || ss == SRC_FAILED) && !g_g.srcLogged) {
        g_g.srcLogged = true;
        if (ss == SRC_READY)
            GPLogNow("missile: graft source: File_COM bank 0x%08X at 0x%X (header 0x%X, data 0x%X): 4 sfx, %d elements, %d waves, "
                     "0x%X bytes of samples at 0x%08X (0x%X with the guard)", g_src.bank, g_src.loc, g_src.hdrSize, g_src.dataSize,
                     g_src.nel, g_src.nwv, g_src.adpcmBytes, g_src.bufVA, g_src.bufBytes);
        else GPLogNow("missile: graft source refused: %s; the missile sounds use the stand-ins", g_srcWhy);
    }
    DWORD node = 0, x = 0;
    const int r = SpeechNodeSEH(&node, &x);
    if (r < 0) { // the bank list is unreadable this frame (not created yet, or changing): no decision
        if (g_g.st == SG_OFF && want) g_g.st = SG_WAIT;
        return;
    }
    g_g.node = node;
    g_g.cur = x;
    int ours = 0;
    if (r == 1 && g_g.mine) {
        if (x == g_g.mine) {
            ours = OursSEH(x);
            if (ours < 0) return;
            if (!ours) ForgetPair("the engine reused the grafted header's address for a reload", x);
        } else if (x != g_g.orig) {
            ForgetPair("the engine replaced the speech header", x);
        }
    }
    if (!want) {
        if (ours) {
            const int sw = SwapSEH(node, g_g.orig, g_g.mine);
            if (sw == 1) GPLogNow("missile: graft removed: speech header 0x%08X back in node 0x%08X (grafted copy 0x%08X kept for a later "
                                  "install)", g_g.orig, node, g_g.mine);
            g_g.st = sw == 1 ? SG_REMOVED : SG_ON;
            return;
        }
        g_g.st = g_g.mine ? SG_REMOVED : SG_OFF;
        return;
    }
    if (ss != SRC_READY) {
        g_g.st = ss == SRC_FAILED ? SG_REFUSED : SG_READING;
        if (ss == SRC_FAILED) strncpy_s(g_g.why, sizeof(g_g.why), g_srcWhy, _TRUNCATE);
        return;
    }
    if (r == 0) { g_g.st = SG_WAIT; return; } // no speech node in state 4 (loading or unloading)
    if (ours) { g_g.st = SG_ON; return; }
    if (g_g.mine && x == g_g.orig) { // the engine header N came from is back in the node: install the same copy again
        const DWORD size = HdrSizeSEH(x);
        int same = 0; // 1 = same content, 0 = other content, -1 = no answer this frame (no memory / unreadable)
        if (size == g_g.lay.hostSize) {
            BYTE* snap = (BYTE*)VAlloc(size);
            same = !snap ? -1 : SnapSEH(x, snap, size) != 1 ? -1 : SameHost(g_g.origCopy, snap, size, g_g.origTab) ? 1 : 0;
            VFree(snap);
        }
        if (same < 0) { g_g.st = SG_WAIT; return; }
        if (same) {
            const int sw = SwapSEH(node, g_g.mine, x);
            if (sw == 1) {
                g_g.st = SG_ON;
                GPLogNow("missile: graft installed again: header 0x%08X in node 0x%08X (the same copy, no new allocation)", g_g.mine, node);
            } else {
                g_g.st = SG_WAIT;
            }
            return;
        }
        ForgetPair("the speech header at the engine copy's address holds other content", x);
    }
    if (x == g_g.refused) { g_g.st = SG_REFUSED; return; }
    g_g.waitFe = !QuietFlow(GameFlowId());
    if (g_g.waitFe) { g_g.st = SG_WAIT; return; }
    BuildFor(node, x);
    if (g_g.st != SG_ON && g_g.st != SG_REFUSED) g_g.st = SG_WAIT;
}

bool GPSndGraftActive() { return g_g.st == SG_ON; }

void GPSndGraftGet(GPSndGraftView* v) {
    memset(v, 0, sizeof(*v));
    v->sigsOk = g_sigG == 1;
    v->want = g_g.want;
    v->installed = g_g.st == SG_ON;
    v->state = kStName[g_g.st >= SG_OFF && g_g.st <= SG_REFUSED ? g_g.st : SG_OFF];
    v->node = g_g.node;
    v->curHdr = g_g.cur;
    v->origHdr = g_g.orig;
    v->newHdr = g_g.mine;
    v->origSize = g_g.mine ? g_g.lay.hostSize : 0;
    v->newSize = g_g.mine ? g_g.lay.size : 0;
    v->rows = g_g.mine ? (int)g_g.lay.n : 0;
    v->builds = g_g.builds;
    const LONG ss = InterlockedCompareExchange(&g_srcState, SRC_IDLE, SRC_IDLE);
    v->srcState = ss == SRC_READY ? "ready" : ss == SRC_FAILED ? "refused" : ss == SRC_READING ? "reading" : "idle";
    if (ss == SRC_READY) {
        v->srcBank = g_src.bank;
        v->sfx = 4;
        v->elements = g_src.nel;
        v->waves = g_src.nwv;
        v->bytes = g_src.adpcmBytes;
        v->buf = g_src.bufVA;
        v->bufBytes = g_src.bufBytes;
    }
    strncpy_s(v->why, sizeof(v->why),
              g_g.st == SG_REFUSED ? g_g.why : g_g.st == SG_WAIT && g_g.waitFe ? "the build waits for the main menu (front end)" : "",
              _TRUNCATE);
}

// Reads only. The engine's bank list for MCP sound.banks. Header fields only for nodes in state 4: the engine frees
// [node+0x24] on the way to state 7 without clearing it, and earlier states hold a temporary header.
static int BanksSEH(GPSndBankRow* rows, int max, DWORD* bmOut, int* enabled, int* active) {
    __try {
        *bmOut = 0;
        *enabled = *active = 0;
        const DWORD bm = Rd(kBankMgr);
        *bmOut = bm;
        if (!bm) return -1;
        *enabled = *(const volatile BYTE*)(bm + 0x35C);
        *active = *(const volatile short*)(bm + 0x1E);
        DWORD n = Rd(bm + 0x10);
        int k = 0;
        for (int i = 0; i < 32 && n; i++) {
            if (k < max) {
                GPSndBankRow& r = rows[k];
                memset(&r, 0, sizeof(r));
                r.node = n;
                r.bank = Rd(n + 0x18);
                r.slot = Rd(n + 0x1C);
                r.state = Rd(n + 8);
                r.base = Rd(n + 0x20);
                r.hdr = Rd(n + 0x24);
                r.dataSize = Rd(n + 0x28);
                r.voices = (int)Rd(n + 0x2C);
                r.gain = *(const volatile float*)(n + 0x30);
                if (r.state == 4 && r.hdr && Rd(r.hdr) == kTagSbnk) {
                    r.sfx = (int)Rd(r.hdr + 0x10);
                    r.graft = g_g.mine && r.hdr == g_g.mine && OursSEH(r.hdr) == 1;
                    r.hdrSize = r.graft ? g_g.lay.size : Rd(r.hdr + 0x4C) - 0x800;
                }
                k++;
            }
            n = Rd(n);
        }
        return k;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
int GPSndBanks(GPSndBankRow* rows, int max, DWORD* bm, int* enabled, int* active) {
    if (GetCurrentThreadId() != g_mainTid) return -1;
    return BanksSEH(rows, max, bm, enabled, active);
}
