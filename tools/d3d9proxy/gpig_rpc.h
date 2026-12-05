// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP link, layer 1 (proxy v9.4 / GPigMAN v1.6):
// JSON-RPC 2.0 over the local named pipe \\.\pipe\gpigman (DACL: this Windows user + SYSTEM), served by a pipe thread
// inside the game process for the standalone gpigmcp bridge (tools/gpigmcp, MCP "Streamable HTTP" on the LAN).
// ONE self-describing method registry (gpig_rpc.cpp kRpc[]): rpc.describe returns it and the bridge turns every row into
// an MCP tool, so a new method is one new row. The pipe thread never touches the engine, D3D or ImGui: engine reads run
// in the RPC drain of the Present hook (main thread), engine writes / actions go through the core GPReq queue (TICK /
// FRAME drains) with the same gates as the overlay; the overlay's two-click "Really?" is the explicit "confirm": true.
// Also here: the engine trigger-message tap (slot-7 thunks over the 155 trigger vtables, observe only, shared with the
// co-op M0b observer through GPTapSubscribe), the frame capture (back buffer -> small render target -> system memory)
// and the bridge auto-start (job object: the bridge dies with the game).
// Everything is OFF by default: [MCP] Server=0, AllowActions=1 (only effective with Server=1), RawWrite=0,
// MessageTap=0, BridgeAutoStart=0 (proxy_shared.h kDefMcp*).
// gpig_rpc.cpp builds only against the
// v9.3c+ unified picker (gpig_internal.h GPIG_PICKER_V15 1); the v9.3b.1 branches are gone. Every action on an entity follows
// the v9.3c focus rule (only the focused = glowing target is acted on; focus.set first), like the Target tab.
#pragma once
#include "gpig_internal.h"

// ---- Settings rows ([MCP] section, gpig_settings.cpp appliers; main thread). NULL = applied, else the reason. ----
const char* GPRpcApplyServer(int on);          // [MCP] Server: starts / stops the pipe server (stop = immediate disconnect)
const char* GPRpcApplyAllowActions(int on);    // [MCP] AllowActions: 0 = observe only (ACT methods refused, -32008)
const char* GPRpcApplyRawWrite(int on);        // [MCP] RawWrite: mem.write allowed (still needs confirm:true); logged
const char* GPRpcApplyMessageTap(int on);      // [MCP] MessageTap: install / remove the slot-7 thunks at the next Present
const char* GPRpcApplyBridgeAutoStart(int on); // [MCP] BridgeAutoStart: spawn gpigmcp\gpigmcp.exe (job object) with the server
void GPRpcDrawSettingsStatus();                // Settings tab, after the [MCP] rows: server / client / bridge status + Disconnect

// ---- lifecycle (called by gpig_core.cpp / gpig_overlay.cpp; main thread unless noted) ----
void GPRpcInit();                               // GPig_OnDeviceReady: heap, events, pipe thread (idle), [MCP] rows from ProxyCfg()
void GPRpcPresent(IDirect3DDevice9* dev, bool overlayWanted); // Hook_Present after GPDrainFrame: RPC drain, events, tap install
void GPRpcCapturePresent(IDirect3DDevice9* dev); // Hook_Present right before o_Present (after any overlay draw, outside scenes)
bool GPRpcWantsFrame();                         // a client is connected: draw the badge although the menu is closed
bool GPRpcHideOverlay();                        // frame.capture overlay:false: skip the ImGui frame this render
void GPRpcDrawIndicator(float bbW, float bbH);  // inside the ImGui frame (background draw list): "MCP" badge, top right
void GPRpcPreReset();                           // GPig_PreReset: release the capture's D3DPOOL_DEFAULT objects
void GPRpcPostReset(HRESULT hr);
void GPRpcDeviceCreated(IDirect3DDevice9* dev); // GPOverlay_DeviceCreated: device recreated, drop every capture object
void GPRpcOnFault(const char* what);            // overlay / TICK fault latches: event + log
void GPRpcDetach();                             // DllMain DLL_PROCESS_DETACH: tap slots back (memory writes only)

// ---- executor glue (gpig_core.cpp Drain, gpig_player.cpp request slots; main thread) ----
// A request queued while an RPC handler runs on the main thread carries that call's id (GPReq.rpcId); 0 = the UI.
DWORD GPRpcEnqueueId();
// TICK / FRAME drain, before running a request with rpcId != 0: 1 = run it (the call is now RUNNING_TICK and log lines are
// captured for it), 0 = the call was cancelled or timed out: drop the request without running it.
int GPRpcClaim(DWORD rpcId);
enum { GPRD_RAN = 0, GPRD_DEFERRED, GPRD_EXPIRED, GPRD_EXCEPTION, GPRD_DROPPED };
// after the request: ran / deferred (back to WAIT_TICK, retried next tick) / expired (3 s) / exception / dropped (death,
// load). code = 0 or a -320xx refusal code, text = outcome line ("" = take the captured log lines).
void GPRpcOnReqDone(DWORD rpcId, int how, int code, const char* text);
void GPRpcSetOutcome(int code, const char* text); // central refusal points while a claimed call runs (GateCheck, ...)
// ---- v9.5 enemy begin: F12 ----
// A claimed call whose action may start a multi-tick job (Make dormant) is answered "started" only if the job is running
// when the action returns: the action reports its real state (false = finished in the same tick or refused: outcome "done" /
// the refusal). Main thread, only while a call runs.
void GPRpcJobState(bool running);
// ---- v9.5 enemy end ----
DWORD GPRpcCurrentId();                         // the call running on the main thread now (0 = none)
// gpig_core.cpp GPLogV: writes "[MCP] #id " into tag (main thread, while a call runs), returns its length (0 = none)
int GPRpcLogTag(char* tag, size_t cap);
void GPRpcOnLogLine(const char* line);          // gpig_core.cpp GPLogV: every log line (log.tail ring + per-call capture)
void GPRpcOnActionLine(const char* line, bool mcp); // gpig_objact.cpp OLogPut: Action log line -> "action" event (mcp = src)
void GPRpcOnSetting(const wchar_t* sect, const wchar_t* key, double v, const char* err); // gpig_settings.cpp ApplyIfLive
// ---- v9.5 spmcp begin ----
// gpig_spawn.cpp: spawner record events (event kind "spawner"). what = "spawned" | "gone" | "dropped". rec = the spawner record
// serial (0 = none: "dropped" carries the reason in text), cls = generated class name, t / idx = the trigger, pos = 3 floats or
// NULL, text = a short reason. "spawned" also carries src = mcp | ui and, while a claimed assistant call runs on the main
// thread (the TICK step of spawn.create), becomes the "record" object of that call's result. Main thread.
void GPRpcOnSpawnEvent(const char* what, DWORD rec, const char* cls, DWORD t, WORD idx, const float* pos, const char* text);
// ---- v9.5 spmcp end ----
// ---- v9.5 fix begin ----
// The kill switch for later-tick steps of an assistant op whose call has been answered (the spawner's follow-up job): false while
// [MCP] Server or AllowActions is off or the fault latch holds. Main thread.
bool GPRpcActionsOn();
// ---- v9.5 fix end ----

// ---- provided by the integration patch in other files (declared here so gpig_rpc.cpp needs no other header) ----
void GPQueuePurgeRpc();                         // gpig_core.cpp: drop every queued GPReq with rpcId != 0 (server off)
int GPQueueRpcCount();                          // gpig_core.cpp: queued GPReqs with rpcId != 0 (cap 8)
// gpig_settings.cpp: read-only row access for settings.get / one live row for settings.set (same applier + log path as
// a Settings tab edit: stage + ApplyIfLive(DW_APPLY | DW_LOG); never saves the ini)
struct GPSettingRow {
    const wchar_t* sect; const wchar_t* key; const char* label; const char* help;
    int kind, when; float lo, hi;     // OptKind / OptWhen numbers; names from GPSettingsKindName / GPSettingsWhenName
    bool live, hasDef; double value, staged, def; const char* err;
    const char* mcpWhy;               // NULL = settings.set may change it (assistant allowlist), else why it is user-only
};
int GPSettingsRowCount();
bool GPSettingsRowGet(int i, GPSettingRow* out);
const char* GPSettingsKindName(int kind);
const char* GPSettingsWhenName(int when);
// NULL = applied. Refused: rows off the assistant allowlist (GPSettingRow.mcpWhy), not live, out of range (see the patch).
const char* GPSettingsSetLive(const wchar_t* sect, const wchar_t* key, double v);
// gpig_player.cpp: Jump to / Undo / Noclip requests with the button rules (one request at a time, TICK runs them).
// The request carries GPRpcEnqueueId(); ProcessJump / ProcessNoclipReq claim it and report through GPRpcOnReqDone.
enum { GPJ_TARGET = 1, GPJ_FORCE = 2, GPJ_UNDO = 3 }; // = JK_* in gpig_player.cpp
const char* GPPlayerJumpRequest(int kind, const GPLock* lk, bool confirmed); // NULL = queued, else why not
const char* GPPlayerNoclipRequest(int want);    // want 1 = on, 2 = off, 0 = toggle; NULL = queued
struct GPPlayerApiState { bool jumpPending, ncPending; int undoN, ncState; char jmsg[200], nmsg[200]; int jmsgKind, nmsgKind; };
void GPPlayerApiGet(GPPlayerApiState* out);     // main thread
// gpig_objact.cpp (v1.6): the Experimental section's "Respawn as" variants of trigger t (engine data only, XVariants), with
// the tab's 16-bit identity hash as key. kind / val / arg0 / arg1 = GPObjReq a / b / args[0] / args[1] of OOP_XRESPAWN;
// why = hard block (crash site), NULL = none. Main thread, reads only, own SEH. Returns the count.
struct GPXVarView { int kind; DWORD val; int arg0; DWORD arg1; bool current; const char* why; char label[48]; char note[112]; WORD key; };
int GPObjXVariantsOf(DWORD t, GPXVarView* out, int max);

// ---- engine trigger-message tap (slot-7 thunks; shared with the co-op M0b observer) ----
// Record = one delivery to a trigger's vt[7] (the dispatchers SendMessage 0x46D660 / Broadcast 0x46D6D0 /
// FireOutput 0x46FC90, our own sends, and direct calls). Observe only: every delivery reaches the original function.
enum { GPTAP_SEND = 0, GPTAP_BCAST, GPTAP_FIRE, GPTAP_GPIG, GPTAP_DIRECT };
struct GPTapRec { DWORD seq, frame, t, vt, msg, retAddr; WORD idx; BYTE path, depth; int r; bool done; BYTE type; WORD src; };
typedef void (*GPTapSink)(const GPTapRec* rec, bool after, void* ctx); // main thread: before (after = false) and after the call
bool GPTapSubscribe(GPTapSink sink, void* ctx);  // at most 4 sinks; main thread
void GPTapUnsubscribe(GPTapSink sink, void* ctx);
void GPTapWant(bool on);                         // applied at the next Present (GPRpcPresent), outside UpdateTriggers
bool GPTapInstalled();
bool GPTapIsThunk(DWORD fn);                     // gpig_objact.cpp SendNow: a thunk in a slot is still callable code
DWORD GPTapOrigOf(DWORD fn);                     // thunk -> original slot-7 function (fn itself if not a thunk)
bool GPTapTablesOk(const char** why);            // gpig_core.cpp CheckSignatures: 155 slots + 33 prologues as generated
void GPTapTickBegin();                           // gpig_core.cpp TickBody start: nesting depth back to 0
int GPTapRead(DWORD since, GPTapRec* out, int max, DWORD* dropped, DWORD* head); // any thread; returns records copied
struct GPTapStats { bool installed; int slots; DWORD total, offThread, dropped, ratePeak, rateLast; char why[96]; };
void GPTapGetStats(GPTapStats* s);
