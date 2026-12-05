// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN (placeholder name): in-game manipulation/debug utility hosted in the d3d9 proxy.
// Integration points called from d3d9proxy.cpp. Everything is a no-op unless [Overlay] Enabled=1
// and the exe is the recognised 2009-06-04 Steam build.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

void GPig_EarlyInit();                                   // DllMain: read ini only (no threads, no ImGui)
void GPig_OnDirect3DCreate9();                           // signatures + input IAT hooks (before DirectInput8Create)
DWORD GPig_AdjustCreateFlags(DWORD flags);               // strips D3DCREATE_PUREDEVICE when the overlay is on
void GPig_OnDeviceCreated(IDirect3DDevice9* dev, HWND wnd); // CreateDevice succeeded: device hooks, WndProc
void GPig_OnDeviceReady();                               // after the proxy's own patches: TICK hook, log thread
void GPig_PreReset(IDirect3DDevice9* dev);
void GPig_PostReset(IDirect3DDevice9* dev, HRESULT hr);
// v9.2: re-check one named gpig_sigs.h entry now (BytesAt). Pure check, works with [Overlay] Enabled=0;
// used by proxy-level patches that are gated on gpig_sigs.h entries (camera distance).
bool GPig_SigCheckNow(const char* name);
// v9.3b: re-check EVERY gpig_sigs.h entry listed for one GPigFeature (gpig_internal.h, e.g. GF_PHYS_ROPES) now (BytesAt).
// Same independence as GPig_SigCheckNow; why (optional) gets "signature NAME mismatch|unknown" on failure.
bool GPig_FeatSigsNow(int feature, char* why, size_t cap);
// v9.3b: DllMain DLL_PROCESS_DETACH. Puts back what noclip patched (two trigger vtable slots, the rel32 at 0x458A73) if
// it is still in place; memory writes only (no logging, no threads, no game calls).
void GPig_OnDetach();
// v9.3c: [Target] PickSource / PickFilter ini text -> ProxyConfig value (def when the text is missing or unknown); pure,
// usable from d3d9proxy.cpp ReadTargetConfig before the overlay starts. GPig_PickFilterIni: the ini text Save writes.
UINT GPig_ParsePickSource(const wchar_t* s, UINT def);
UINT GPig_ParsePickFilter(const wchar_t* s, UINT def);
void GPig_PickFilterIni(UINT filter, wchar_t* buf, size_t cap);
