// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Drive RDV: Darwin drives the RDV vehicle on any map, in memory only (Player tab row + MCP method rdv.drive); the same
// row leaves the game's own RDV (m_rdv1 / m_rdv2).
// Engine model (Steam GForce.exe PE ts 0x4A27C5EF; every address below was read in the memdump, and every site the code
// depends on is an entry of kSigs):
//   * The RDV is one motor task on Darwin: XMotorTask_RDV (vt 0x6FBE84, 0x78 bytes) in the slot
//     [[h+0x4EC] + 4*[0x91568C]] (h = [item+0x144], motor = h+0x4C0, motor+0x2C = h+0x4EC). GetOrCreate 0x40CA50 /
//     Delete 0x43ECC0 are the engine's own helpers (start point 0x43EF90, TeleportTo 0x43F1F6 / 0x43F2A4, respawn 0x546941).
//   * While the task exists the engine does the rest on its next updates: Darwin's controller (h+0x510, XController_GPig
//     vt 0x70C4A4, ctrl+0x18 = h) switches Default 0x6100003B -> RDV 0x6100006E (0x5BE99D / 0x5BEAC4) and back when the
//     slot is empty (0x5BDB96); the motor function XMotorFunction_GPigRDV (vt 0x703CE4, motor function list motor+0x10 /
//     +0x14) leaves Inactive (0x4CAC90 -> selector 0x4CA580: no rail = Move 0x61000001), whose exit runs Start 0x4F3570:
//     three items from IO_RDV 0x01060030 into h+0x68C / +0x690 / +0x694, gravity bit phys+8 bit0, collision shape
//     0x4AE640(0.366, 0.366, 1, 0). Without the task it goes back to Inactive (exceptions: "Ending a drive" below), whose
//     enter 0x4C8900 runs Stop 0x4F3880: items detached and flagged for deletion, gravity bit cleared. Stop does NOT
//     restore the collision shape: this file keeps the shape inputs phys+0x188..+0x19C from before the attach and puts
//     them back (+ recompute 0x4AE4A0) when the vehicle items are deleted.
//   * Placement: Start's shape is a sphere of radius 0.183 centred on the item origin (0x4AE640 flag 1 -> +0x194 = 0,
//     recompute 0x4AE4A0 type 0), while Darwin's own capsule (0x542215: 0x4AE640(0.28, 0.21, 0, 0)) ends at the origin.
//     Move enter 0x4CACD0 then turns gravity on (task+0x58 clear: phys word +8 &= ~1, +0xE0 = 0, phys+0xDC = [wnd+0xB64],
//     0x4CADC2). The stock RDV start point raises the spawn twice before that sphere exists: spawn y = start point y +
//     0.183 (0x43F5D1), then ConfigureRdvTask + 0.183 (0x43EFBD). The attach raises Darwin by the same 0.366, so the
//     sphere starts 0.183 clear.
//   * Drive model: task byte +0x58 picks the drive code in the Move update (0x4D0493): set = Steer 0x4CAE70 (per tick
//     without dt, vehicle capsule 0x4F46EF, gravity wnd+0xB98), clear = the stock model 0x4CBAD0 of free driving on the
//     RDV levels (dt-scaled speed and heading, the 0.183 sphere every tick at 0x4F46BC, gravity wnd+0xB64). The attach
//     leaves +0x58 = 0 (ctor 0x4BA980). Without an RV path the stock model takes its heading from fn+0x98..+0xA0 (0x4CC1AF;
//     it writes it itself only while it is zero, 0x4CC2F2) and its target speed from task+0x40 * wnd+0xB44 (0x4CD138).
//     So every drive tick this file writes the heading (sin psi, 0, cos psi, 0) with psi turned by A / D (kTurnDeg at once
//     while W is held; without W the turn rate eases in and out, kTurnIdleDeg / kTurnIdleAccel), the throttle
//     task+0x40 / +0x44 = kCruise * W (else kCrawl, above 0: at target speed 0 the stock yaw falls to 0 / 180 deg), and 0
//     into the Move mode's sideways state +0x40..+0x4C (0x4CC43B), so A / D turn the RDV instead of pushing it sideways.
//     Input = the RDV controller's own axis query GetAxis 0x48AFA0 on [0x9905CC] (0x5BDD31), none while the control lock
//     [0x912450] is set. The heading of the motor function at the attach goes back when the drive ends.
//     The Move update rebuilds part of that sideways state in the same frame: without a rail the RDV controller writes the
//     camera-relative stick into task+0x4C..+0x54 every frame (task+0x58 = 0: 0x5BDE11 -> 0x5BE0FB; the controllers run
//     first in 0x46D760 (0x46D76D), after this file's tick and before the item updates), and the stock model adds its
//     part sideways to the heading, wnd+0xB6C (2) * dt per frame (0x4CC467..0x4CC534, capped at wnd+0xB70), to the
//     velocity it steers by (0x4CCD21, 0x4CD054). While driving that part is negligible; at crawl speed it sets the
//     velocity direction and with it the body yaw (0x4CD455), which the model pulls toward the heading only beyond
//     wnd+0xB90 (10 deg), by wnd+0xB8C (20) * dt * excess per frame (0x4CD2D3..0x4CD34B; the heading itself only at
//     |velocity.xz| = 0, 0x4CD1F0; angle lerp 0x614462): A / D without W swing the body toward the turn on the press
//     (about 70 deg in the first frame at 120 fps). So while a drive is on, the RDV controller mode's Update slot (vt
//     0x71812C slot 3 = 0x718138, called only through 0x4B6F80) runs Hook_RdvModeUpd: the stock Update 0x5BDB50, then,
//     in a frame DriveInput armed (W not held), the stick vector becomes its part along the heading fn+0x98 (sideways
//     part 0). The other reader in that frame is the Move update's helper 0x4CA8D0 (0x4D052A; reads it at 0x4CAA33),
//     which keeps that part along the heading. With W held the stick stays as the controller wrote it. The slot is set in
//     a tick (the controller updates run after it) and put back in the first tick after the drive.
//   * Fall / death net (every attaching / on tick): grounded = word phys+0x0A & 3 (the collision step clears it at
//     0x4B338A and sets it from its contact latches at 0x4B3583). The sphere centre of the last grounded tick is kept;
//     falling more than kNetDrop below it, sinking faster than kNetSpeed for kNetFastTicks airborne ticks, kNetAir seconds
//     airborne (T [0x90C2B0] * dt [0x90C29C] per tick), or the floor query finding the floor the sphere left above it
//     (through the floor) ends the drive at once. A Death task or the RDV Death mode ends it as well, unless "back in the
//     RDV after a death" is on (then the respawn reset 0x546941 recreates the task, the stock RDV level path). After a
//     fall, once the controller is back, Darwin stands on the floor the engine floor query (GPFloorProbe) finds under the
//     last grounded spot, else on the spot where the drive began.
//   * Ending a drive = task delete, then GPigRDV Stop 0x4F3880 (vt[13]) in the same tick. The engine runs Stop only at the
//     motor function's Inactive enter 0x4C8900, which comes late or not at all: the RDV Death mode 0x4D0580 goes
//     Inactive only once the Death task slot is empty (0x4D059C), and the Move update 0x4D03A0 without the task enters
//     mode 0x6100001F instead (0x4D03EC) while the task at [0x915618] exists. Stop skips empty slots, so the engine's own
//     call later leaves the items alone; the motor function's update vt[11] 0x4F3960 reads the slots only while the task
//     exists (0x4F39CF).
//   * Child items: the env walk 0x46FD70 (UpdateGame 0x458A49) recurses through item+0x168 child lists (0x46DB90) and reads
//     each child's phys item+0x148; the item destructor and the env delete (0x60B3A7) never unlink an item from its
//     parent's list, only 0x46EA70 does. The three vehicle items are unlinked by Stop alone (the GPig handler destructor
//     0x544810 flags them for deletion without unlinking).
//   * Effects: the RDV motor function holds five effect slots (ctor 0x4D0763). fn+0x38 = the handler of the low-health
//     smoke item (0x4CA680: at HP <= 30 CreateItemFromFile 0x01060033 / 0x04001BDA, XItem with an
//     XItemHandler_BaseScript, an env item placed on Darwin every call by 0x4C8570, never a child item); fn+0x3C / +0x40
//     (stock model 0x4CBC13 / 0x4CBD70), +0x44 (Rail enter 0x4C8A70) and +0x48 (Death enter 0x4CDC11) =
//     XItemAnimator_Script objects in Darwin's item animator list (0x492030 / 0x492400 -> 0x628A7F, animator+0x0C = the
//     item). Every RDV mode update but Inactive's calls 0x4CA680, the Move update also in the tick it finds the RDV slot empty
//     (0x4D0527), and nothing deletes the smoke while the function is Inactive, so it stays where a drive ended. After a
//     drive, once the function is Inactive, this file deletes each slot the way the engine does (item / animator +0x10
//     |= 0x10 and slot = 0: 0x4CA88B, 0x4CBC63, 0x4CBDBA, 0x4C9C24; the Death exit sets the word to 0x10, 0x4CDCE1).
//   * Head gadget: in the RDV controller mode the paint 0x5BD450 selects the missile launchers 0x50000016 (head joint
//     0x0E000009) and 0x5000000E (joint 0x0E000070) through 0x593640 / SetCurrent 0x593350, which switches off every
//     active gadget on the target's joint: the GadgetGoggle on the head joint (Darwin's helmet; the Saberlizer's scanner
//     overlay needs it active, 0x5A00C0). Only the gadget builder (0x543194) activates the Goggle. After a drive, with the
//     controller in Default, the RDV and Death slots empty, this file selects the head gadget of the attach snapshot (the
//     builder's Goggle for the game's own RDV) through 0x593640, switches launcher 0x5000000E off through its own
//     Deactivate (vt+0xF0), selects the Saberlizer again when it is active (its Activate writes Goggle+0x660 = 2) and
//     checks the result over kPostVerify ticks. Gadget system gs = [h+0x514] (vt 0x7139FC, gs+4 = item, count gs+0x14,
//     array gs+0x18); gadget: owner item +0x5FC, gs +0x600, type +0x604, joint +0x620, mode [[g+0x640]+8].
//   * Scanner overlay: Goggle+0x660 = requested scanner state, +0x65C = applied state. Only the Goggle's scanner mode
//     0x61000082 (entered from 0x61000002 while +0x660 != 0, vt+0x130 0x5915C0) applies a request, and only when the two
//     differ (0x5916E3): 0x591620 (scanner off), for 2 the scanner mode [0x9154F0+0x1C] = 1 (0x49DCD0), then +0x65C =
//     +0x660 (0x59175A / 0x5917CF). The controller's Default exit clears +0x660 (0x5BD435); a Goggle the RDV paint switches
//     off before its next scanner update keeps +0x65C = 2, and the Saberlizer's request then equals it and is never
//     applied. So with the Goggle on outside 0x61000082, a +0x65C other than 0 is settled the engine's way (0x591620,
//     +0x65C = 0: the request-drop branch 0x5916F7 + 0x5917CF) before the Saberlizer is selected; the check reads the
//     scanner mode itself.
//   * The game's own RDV (m_rdv1 / m_rdv2): Leave runs the same task delete + Stop. Darwin's on-foot shape inputs come
//     from his builder's own call 0x4AE640([0x703D20] 0.28, [0x704510] 0.21, 0, 0.0) (0x5421FC): radius +0x188 = 0.105,
//     half height +0x18C = 0.14; the offset +0x190..+0x19C is rewritten every tick by the handler update (vt+0x114
//     0x5440B0 -> 0x4AE6D0, run while h+0x41C bit 0x100 is clear, 0x5391B0; Stop clears that bit). The helmet goes back
//     with the builder's head gadget, the effects as above. "Back in the RDV after a death" off writes h+0x26D0 = 0; on
//     an RDV level a checkpoint (char id 0x79130005) writes 1 again (0x545153), and TeleportTo to such a start point
//     builds the task itself (0x46BEA5 -> 0x43EF90).
//   * Weapon slots: the HUD's three weapon slots hold inventory hashes in XHudViewGadgets (vt 0x7194A4, one of the views
//     of the HUD view manager 0x915A68: count +0x10, array +0x14; slots +0x44 / +0x48 / +0x4C, selected slot weapon
//     +0x80). The HUD and the draw path map a hash to a gadget type (0x543400: Plasma Gun 0x40050002 -> 0x50000001; every
//     non-weapon hash -> 0x50000000, XItemHandler_WeaponTaser, the unarmed hand gadget active whenever no weapon is drawn)
//     and take the first gadget of that type in gs (FindByType 0x593310). Without one the slot shows its icon without
//     the ammo number (0x5D5663) and a draw selects nothing (XGPigWeaponMode_Changing 0x4FAA77 -> 0x593640 finds none).
//     The gadget builder 0x542270 (once per Darwin) makes every gadget, one per weapon type whether owned or not; gs
//     Remove 0x593290 (gadget destructor, gadget OnDamage 0x590B20) takes one out. After a drive, once the head gadget
//     step is over and the controller is in Default, this file logs the slots and checks every owned weapon (inventory
//     count > 0, in a slot or not) against gs. When an owned weapon has no gadget and it is the Plasma Gun, it
//     replays the builder's own block for that gadget (0x54240D: projectile template 0x52000002, XItemHandler_WeaponMissile
//     0x50000001 on joint 0x0E00007C, gs Add 0x5935F0, ammo 0x40130001), at most once per Darwin and level and only with
//     file 0x01060033 (the gun's models) loaded, and checks the gadget in the next tick. It starts Inactive like the
//     builder's; the next draw of the slot selects and shows it the engine's way. The slot table and h+0x26E0 belong to
//     the engine (the HUD writes h+0x26E0 every frame, 0x5D64F5).
//   * IO_RDV is loaded by the engine only on m_rdv1 / m_rdv2 (level loader 0x5A9FE2: GetFile 0x625DC0 thiscall(ecx =
//     [0x8FC8BC], hash, 1)). GetFile's flag selects the load worker 0x6125CF branch for a file in info state 0: flag 1 =
//     0x6110BA -> 0x64DEF1(wait = 0): queued (state 1), returned unloaded; flag 0 = 0x64DF47 -> 0x64DEF1(wait = 1):
//     0x64D824 waits for state 3 / 5 and 0x64DA60(1) drains the queue; a listed file that is not loaded goes through
//     vt[3] 0x624732 (drain, flag-0 load) before GetFile returns. This file uses flag 0, the call CreateItemFromFile
//     0x4733D0 (used by Start) makes itself (0x473416). A load can fail, so the attach requires the EXFileRef
//     vtable 0x720D64 and the file's own load test vt[1] 0x624803 to answer true.
//     GetFile adds a reference (file vt[12], refcount file+0x0C); ReleaseFile 0x625ADD(&ptr) drops it and unloads at 0. The
//     file list of the manager is the array at fm+0x18 (count fm+0x24, array fm+0x28, hash file+8; 0x62520A). Every item
//     made by CreateItemFromFile 0x4733D0 holds its own file reference (item+0x188, 0x473497). This file holds one
//     reference for the level: it is released in the first flow-3 tick after a level change (like the engine, which keeps
//     IO_RDV for the whole RDV level), after a check that the list holds that pointer with the IO_RDV hash.
//   * Controller lookup: [h+0x510] (written by the GPig handler slot 2 0x5453EC; read by the HUD 0x5CC0D0) when it holds a
//     XController_GPig whose +0x18 is h, else the controller registry 0x915A14 (list +0x10 count / +0x14 array, filled by
//     0x5C0060 from 0x54540D) searched for the same. Current mode id = [[x+0x1C]+8] for controllers and motor functions
//     (state machine 0x4B7260 / 0x4B6FC0).
//   * Missile ammo = inventory item 0x40130008 (AddItem 0x49D430 thiscall(0x915458; hash, count, max, absCount, absMax)).
//   * h+0x26D0 = "recreate the RDV task at the respawn" (0x546918); checkpoints write it (0x545130: 1 only for char id
//     0x79130005). Optional for a drive, off by default; when on it is set again whenever a checkpoint clears it. Every end
//     of a drive puts the saved value back: at once when the session ends in a tick, else (session forgotten, repeated
//     faults) in the next flow-3 tick through the live player chain; a level load drops that pending write.
//   * A Movie flow (7) can start inside a level (XTrigger_OB_Cutscene writes the movie request [0x9159E0] at 0x43C582): the
//     drive and its watch stay; the next flow-3 tick re-checks map and Darwin's objects, and a load flow or map change ends
//     them.
// Threads: the UI, the Present hook and the TICK all run on the game's main thread. Every write and engine call runs in
// the TICK (flow 3) through GPRdvTick, except the sideways steering filter: armed by the tick, it writes the session's
// task stick vector inside the RDV controller mode's Update of the same frame (Hook_RdvModeUpd, main thread, SEH).
// GPRdvFrame (Present) only drops state on a level change. Game reads sit in SEH-only functions. Engine calls run only
// after every kSigs entry matched (checked once; fail closed); the weapon slot step also needs every kWSigs entry.
#include "gpig_internal.h"
#include "gpig_rpc.h" // GPRpcEnqueueId / GPRpcClaim / GPRpcOnReqDone / GPRpcJobState: the MCP call behind a request
#include "gpig_imgui.h"
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

// ============================================================================================
// Engine addresses
// ============================================================================================
static const DWORD kPlayer = 0x00912AA4, kDarwin = 0x009128DC, kMapHash = 0x008FC8C4, kFileMgrPtr = 0x008FC8BC;
static const DWORD kInv = 0x00915458, kInvDefs = 0x009144FC, kInvDefCount = 0x00914500;
static const DWORD kIdxRdvTask = 0x0091568C, kIdxDeathTask = 0x00915634, kCtrlReg = 0x00915A14;
static const DWORD VT_GPIG_H = 0x0070C31C, VT_PHYS = 0x006FB1C4, VT_CTRL_GPIG = 0x0070C4A4, VT_CTRL_REG = 0x007178A8;
static const DWORD VT_RDV_TASK = 0x006FBE84, VT_FN_GPIGRDV = 0x00703CE4, VT_RDV_HANDLER = 0x00712F54, VT_FILEREF = 0x00720D64;
static const DWORD kFileIoRdv = 0x01060030, kAmmoMissile = 0x40130008, kMapM06 = 0x01010016;
static const DWORD kModeDefault = 0x6100003B, kModeRdv = 0x6100006E, kFnInactive = 0x61000000, kFnDeath = 0x61000037;
static const DWORD kShapeConst = 0x00703D1C, kShapeK = 0x006F2708, kLiftConst = 0x006F6408;
static const DWORD kTimeScale = 0x0090C2B0, kFrameDt = 0x0090C29C; // T * dt = seconds per tick (0x4CB386)
static const int kAmmoGive = 50, kAmmoMax = 100;  // max 100 = the item's maximum read on m_rdv1
static const int kVerifyTicks = 10, kEndTicks = 60, kFallbackTicks = 5;
// Fall net (stock model: gravity 18): units below the last grounded sphere centre; downward speed (units / s) over
// consecutive airborne ticks (above sqrt(2 * 18 * 20)); seconds airborne; the put-back height above the floor; the floor
// query window around the last grounded sphere centre (from kProbeUp above it, kProbeDepth deep: the floor 0.183 below the
// centre, or above it when the sphere sank in). Through the floor: at least kThroughBelow under the last grounded centre,
// and the floor query at the current x / z finds a floor within kThroughTol of the one the sphere left (every
// kThroughEvery airborne ticks).
static const float kNetDrop = 20.0f, kNetSpeed = 30.0f, kNetAir = 3.0f, kPutBackClear = 0.05f, kProbeUp = 0.5f, kProbeDepth = 1.0f;
static const float kThroughBelow = 0.5f, kThroughTol = 0.3f;
static const int kNetFastTicks = 3, kThroughEvery = 10;
// Drive input (stock model): task speed scale at full W (1.5 * wnd+0xB44 = 7.5 units / s, the stock cruise), the scale
// without W (above 0, header "Drive model"), heading turn rate at full A / D (degrees / s, dt-scaled), stick dead zone,
// axis signs (forward = -axis 1 and right = +axis 0, the reading of the noclip movement in gpig_player.cpp), heading
// resync after a collision turned the body (more than kResyncDeg off for kResyncTicks ticks).
static const float kCruise = 1.5f, kCrawl = 1e-4f, kTurnDeg = 150.0f, kAxisDead = 0.2f, kSignX = 1.0f, kSignY = -1.0f;
// Turning without W: the turn rate moves toward kTurnIdleDeg (deg / s) at full A / D by kTurnIdleAccel (deg / s^2) both
// ways, so a turn in place starts and stops over about 0.25 s.
static const float kTurnIdleDeg = 110.0f, kTurnIdleAccel = 440.0f;
// Sideways steering filter (header "Drive model"): the RDV controller mode (vtable, its Update slot, the stock Update)
static const DWORD VT_RDV_MODE = 0x0071812C, kSlotRdvUpd = 0x00718138, kOrigRdvUpd = 0x005BDB50;
static const float kResyncDeg = 100.0f, kPi = 3.14159265f;
static const int kResyncTicks = 30;
static const DWORD kCtrlLock = 0x00912450, kPadObj = 0x009905CC, kGameWnd = 0x00912784; // 0x5BDD31: lock, pad, wnd+0x674
static const DWORD kLockCount = 0x00912454; // player control lock count (the lock test of the player gates; UI flap log)
static const DWORD VT_RDV_MOVE = 0x006FDF84, kFnMove = 0x61000001;
// Effects (header "Effects"): smoke item XItem + XItemHandler_BaseScript, the other slots XItemAnimator_Script
static const DWORD VT_XITEM = 0x006F947C, VT_SCRIPT_H = 0x006F8D9C, VT_ANIM_SCRIPT = 0x0070BAB4;
// Head gadget (header "Head gadget")
static const DWORD VT_GS = 0x007139FC, VT_GOGGLE = 0x0071337C, VT_MULTIMISSILE = 0x007165E4, VT_CHIP = 0x0071593C;
static const DWORD kGadDeactivate = 0x00590490; // vt+0xF0 of the Goggle and the MultiMissile launchers
// Scanner overlay: the Goggle's request drop 0x591620 (scanner off; plain ret, ecx unused) and the scanner mode
// [0x9154F0+0x1C] (0x49DCD0: 1 = the Saberlizer's scanner overlay)
static const DWORD kGogScanOff = 0x00591620, kScanMgr = 0x009154F0;
static const DWORD kGadGoggle = 0x7E100000, kGadHeadLauncher = 0x50000016, kGadLauncher70 = 0x5000000E, kGadChip = 0x50000003;
static const DWORD kJointHead = 0x0E000009, kJoint70 = 0x0E000070;
static const DWORD kGadOff = 0x61000000, kGadShow = 0x61000048, kGadHide = 0x61000049, kGadOn = 0x61000002, kGadScan = 0x61000082;
// after a drive: ticks to wait for the gates (and for the Saberlizer overlay request to be applied), ticks to check the result
static const int kPostWait = 120, kPostVerify = 10;
// Darwin's on-foot shape inputs: the builder's own call (0x5421FC)
static const DWORD kFootA = 0x00703D20, kFootB = 0x00704510;
// Weapon slots (header "Weapon slots"): the HUD view manager and its XHudViewGadgets, the unarmed hand gadget, the "no
// weapon drawn" hash, the Plasma Gun (inventory hash, gadget type, class, hand joint, model, ammo, file of its models)
static const DWORD kViewMgr = 0x00915A68, VT_VIEWMGR = 0x00718A54, VT_HUDGADGETS = 0x007194A4;
static const DWORD kGadTaser = 0x50000000, kInvNoWeapon = 0x40050001;
static const DWORD kInvPlasma = 0x40050002, kGadPlasma = 0x50000001, VT_WMISSILE = 0x0071641C, kJointHand = 0x0E00007C;
static const DWORD kModelPlasma = 0x04001941, kAmmoPlasma = 0x40130001, kFileWeapons = 0x01060033;
// The builder's Plasma Gun block (0x54240D): allocation sizes, projectile template type / model, weapon category, sound,
// model at +0x66C, the template's float constants
static const DWORD kSzTpl = 0x6A4, kSzMissile = 0x720, kTplPlasma = 0x52000002, kTplModel = 0x04001942, kCatPlasma = 0x4F000007;
static const DWORD kSndPlasma = 0x2D700BCB, kModel66C = 0x04001C58, kTplC = 0x006F9130, kOneConst = 0x006F26A0;

// Engine functions: thiscall through __fastcall with a dummy EDX (callee pops the stack arguments; ebx / esi / edi / ebp
// preserved by every callee, read in their prologues / epilogues).
typedef DWORD(__fastcall* GetFile_t)(void* fm, void* edx, DWORD hash, DWORD flag);             // 0x625DC0 ret 8 -> file
typedef void(__fastcall* ReleaseFile_t)(void* fm, void* edx, DWORD* pp);                      // 0x625ADD ret 4 (*pp = 0)
typedef DWORD(__fastcall* FileLoaded_t)(void* file, void* edx);                               // 0x624803 plain ret -> al
typedef DWORD(__fastcall* TaskGet_t)(void* motor, void* edx, DWORD create);                   // 0x40CA50 ret 4 (byte) -> task
typedef void(__fastcall* TaskDel_t)(void* motor, void* edx);                                  // 0x43ECC0 plain ret
typedef int(__fastcall* AddItem_t)(void* inv, void* edx, DWORD hash, int count, int max, int absCount, int absMax); // 0x49D430 ret 0x14
typedef DWORD(__fastcall* SetMode_t)(void* ctrl, void* edx, DWORD id);                        // 0x5BFA30 ret 4 -> al
typedef void(__fastcall* PhysVoid_t)(void* phys, void* edx);                                  // 0x4AE4A0 / 0x4AE3F0 / 0x4AD0F0 plain ret
typedef void(__fastcall* FnVoid_t)(void* fn, void* edx);                                      // 0x4F3880 plain ret
typedef float(__fastcall* GetAxis_t)(void* pad, void* edx, DWORD idx, DWORD axis, DWORD mask); // 0x48AFA0 ret 0xC -> ST0
typedef DWORD(__fastcall* GadgetSel_t)(void* gs, void* edx, DWORD type);                      // 0x593640 ret 4 -> gadget / 0
typedef void(__fastcall* GadgetVoid_t)(void* g, void* edx);                                   // vt+0xF0 0x590490 plain ret
typedef void(__fastcall* ShapeSet_t)(void* phys, void* edx, float a, float b, DWORD flag, float c); // 0x4AE640 ret 0x10
typedef void(__fastcall* ModeUpd_t)(DWORD mode, DWORD edx);                                 // 0x5BDB50 plain ret (ecx = mode)
static const GetFile_t GameGetFile = (GetFile_t)0x00625DC0;
static const ReleaseFile_t GameReleaseFile = (ReleaseFile_t)0x00625ADD;
static const FileLoaded_t GameFileLoaded = (FileLoaded_t)0x00624803; // EXFileRef vt[1]
static const TaskGet_t GameTaskGet = (TaskGet_t)0x0040CA50;
static const TaskDel_t GameTaskDelete = (TaskDel_t)0x0043ECC0;
static const AddItem_t GameAddItem = (AddItem_t)0x0049D430;
static const SetMode_t GameCtrlSetMode = (SetMode_t)0x005BFA30;
static const PhysVoid_t GameShapeRecalc = (PhysVoid_t)0x004AE4A0;
static const PhysVoid_t GameResetHistory = (PhysVoid_t)0x004AE3F0;
static const PhysVoid_t GameZeroVelocity = (PhysVoid_t)0x004AD0F0;
static const FnVoid_t GameRdvStop = (FnVoid_t)0x004F3880; // GPigRDV vt[13]: ecx = motor function, h = [ecx+0x18]
static const GetAxis_t GameGetAxis = (GetAxis_t)0x0048AFA0;  // ecx = [0x9905CC], (pad index, axis, 1) as 0x5BDD5C
static const GadgetSel_t GameGadgetSel = (GadgetSel_t)0x00593640; // ecx = gs: first gadget of the type -> SetCurrent
static const ShapeSet_t GameShapeSet = (ShapeSet_t)0x004AE640;   // +0x188 = b / 2, +0x18C = a / 2, offset, recalc
// Plasma Gun gadget recipe (the builder's block 0x54240D; header "Weapon slots")
typedef void*(__cdecl* Alloc_t)(DWORD size, DWORD flag);                                     // 0x6057A9 cdecl -> object / 0
typedef DWORD(__fastcall* TplCtor_t)(void* t, void* edx, float a, DWORD b, float c);         // 0x598360 ret 0xC -> t
typedef void(__fastcall* TplInit_t)(void* t, void* edx, DWORD type, DWORD model, DWORD file); // 0x594810 ret 0xC
typedef DWORD(__fastcall* MslCtor_t)(void* g, void* edx, DWORD tpl);                         // 0x5A3760 ret 4 -> g
typedef void(__fastcall* WpnInit_t)(void* g, void* edx, DWORD type, DWORD cat, DWORD model, DWORD file); // 0x59E9A0 ret 0x10
typedef void(__fastcall* AimMode_t)(void* g, void* edx, DWORD mode, float x, float y, float z, float w); // 0x5A24A0 ret 0x14
typedef void(__fastcall* WpnSpeed_t)(void* g, void* edx, DWORD mode, float speed);           // 0x5A24F0 ret 8
typedef DWORD(__fastcall* GsAdd_t)(void* gs, void* edx, DWORD g);                            // 0x5935F0 ret 4 -> index
typedef void(__fastcall* SetAmmo_t)(void* g, void* edx, DWORD hash);                         // 0x59EE40 ret 4
static const Alloc_t GameAlloc = (Alloc_t)0x006057A9;      // engine operator new (size, 0)
static const TplCtor_t GameTplCtor = (TplCtor_t)0x00598360; // projectile template ctor
static const TplInit_t GameTplInit = (TplInit_t)0x00594810; // template type / model / file
static const MslCtor_t GameMslCtor = (MslCtor_t)0x005A3760; // XItemHandler_WeaponMissile ctor (template at +0x708)
static const WpnInit_t GameWpnInit = (WpnInit_t)0x0059E9A0; // +0x670 = category, +0x604 / +0x608 / +0x60C (0x590440)
static const AimMode_t GameAimMode = (AimMode_t)0x005A24A0; // +0x6E8 = mode (mode 1 also stores the vector)
static const WpnSpeed_t GameWpnSpeed = (WpnSpeed_t)0x005A24F0; // +0x6F0 = mode, mode 0: +0x6EC = speed
static const GsAdd_t GameGsAdd = (GsAdd_t)0x005935F0;       // +0x5FC = gs+4, +0x600 = gs, vt+8 (modes, Inactive), append
static const SetAmmo_t GameSetAmmo = (SetAmmo_t)0x0059EE40; // +0x6C8 = ammo hash

static float F(DWORD a) { return *(const volatile float*)a; }
static void WF(DWORD a, float v) { *(volatile float*)a = v; }
static BYTE RB(DWORD a) { return *(const volatile BYTE*)a; }
static void WB(DWORD a, BYTE v) { *(volatile BYTE*)a = v; }
static void WD(DWORD a, DWORD v) { *(volatile DWORD*)a = v; }

// ============================================================================================
// Signatures (each code entry unique in .text; data entries = constants / vtable slots)
// ============================================================================================
struct RdvSig { const char* name; DWORD addr; const char* bytes; };
static const RdvSig kSigs[] = {
    {"RDV_GetFile", 0x00625DC0UL, "56 FF 74 24 0C 6A 00 6A FF FF 74 24 14 E8 C2 FA FF FF 8B F0 85 F6 74 07 8B 06 8B CE FF 50 30 8B C6 5E C2 08 00"},
    {"RDV_ReleaseFile", 0x00625ADDUL, "55 8B EC 8B 45 08 53 33 DB 3B C3 57 8B F9 0F 84 A1 00 00 00 56 8B 30 3B F3 0F 84 95 00 00 00 89 18 8B 06 8B CE FF 50 34"},
    {"RDV_FileFind", 0x00625230UL, "57 33 FF 39 7E 24 7E 4E 8B 46 28 8B 0C B8 8B 45 08 39 41 08"},
    {"RDV_FileAppend", 0x00625988UL, "8B 45 F0 83 48 3C FF 56 8D 48 18 E8 28 30 E0 FF"},
    {"RDV_LoaderIO", 0x005A9FE2UL, "8B 0D BC C8 8F 00 55 56 57 6A 01 68 30 00 06 01 E8 C9 BD 07 00"},
    {"RDV_TaskGetOrCreate", 0x0040CA50UL, "6A FF 68 8B 2D 6D 00 64 A1 00 00 00 00 50 56 A1 0C 03 91 00 33 C4 50 8D 44 24 08 64 A3 00 00 00 00 80 7C 24 18 00 8B 41 2C 8B 0D 8C 56 91 00 8D 34 88 74 2E 83 3E 00 75 29 6A 00 6A 78 E8 17 8D 1F 00 83 C4 08 89 44 24 18 85 C0 C7 44 24 10 00 00 00 00 74 09 8B C8 E8 D4 DE 0A 00 EB 02 33 C0 89 06 8B 06 8B 4C 24 08 64 89 0D 00 00 00 00 59 5E 83 C4 0C C2 04 00"},
    {"RDV_TaskDelete", 0x0043ECC0UL, "8B 41 2C 8B 0D 8C 56 91 00 56 8D 34 88 8B 0E 85 C9 74 0E 8B 11 8B 02 6A 01 FF D0 C7 06 00 00 00 00 5E C3"},
    {"RDV_TaskCtor", 0x004BA980UL, "0F 57 C0 F3 0F 10 0D A0 26 6F 00 8B C1 33 C9 C7 00 84 BE 6F 00 89 48 04 89 48 08 89 48 0C 89 48 10 89 48 14 89 48 18 89 48 1C 89 48 20 F3 0F 11 40 60 89 48 38 88 48 30 88 48 3C 88 48 58 89 48 5C F3 0F 11 48 40 F3 0F 11 48 44 F3 0F 11 48 48 F3 0F 11 40 54 F3 0F 11 40 50 F3 0F 11 40 4C F3 0F 11 40 68 F3 0F 11 40 64 F3 0F 10 05 44 27 6F 00 89 48 28 F3 0F 11 40 70 89 48 24 88 48 74 C7 40 34 13 00 11 44 C3"},
    {"RDV_CfgLift", 0x0043EFA0UL, "F3 0F 10 80 EC 00 00 00 8B CE F3 0F 11 44 24 10 E8 4B 76 FE FF 85 F6 F3 0F 5A 44 24 10 F2 0F 58 05 08 64 6F 00 F2 0F 5A C0 F3 0F 11 80 EC 00 00 00 C6 40 7E 00"},
    {"RDV_CfgFlags", 0x0043EFDCUL, "8D 8E C0 04 00 00 85 C9 74 16 53 E8 64 DA FC FF 88 58 30 8B 4F 10 C1 E9 05 84 CB 74 03 88 58 58"},
    {"RDV_AddItem", 0x0049D430UL, "83 EC 1C 55 56 8B 74 24 28 56 8B E9 E8 DF FA FF FF 84 C0 0F 84 03 01 00 00"},
    {"RDV_AddItemTail", 0x0049D4D2UL, "80 7C 24 40 00 74 06 8B 4C 24 38 EB 07 8B 4E 10 03 4C 24 38 80 7C 24 3C 00 89 4E 10 74 04 8B C7 EB 05 8B 46 0C 03 C7 3B C1 0F 4F C1 8B F8 2B 7E 0C 89 46 0C 8B 74 24 30"},
    {"RDV_AddItemRet", 0x0049D54AUL, "5F 5B 5E 5D 83 C4 1C C2 14 00"},
    {"RDV_InvArrFind", 0x0049CF80UL, "8B 51 0C 33 C0 85 D2 56 76 18 8B 49 10 8B 74 24 08 83 C1 08 3B 31 74 0D 83 C0 01 83 C1 14 3B C2 72 F2 83 C8 FF 5E C2 04 00"},
    {"RDV_InvFindItem", 0x0049D030UL, "53 8B 5C 24 08 56 57 33 FF 8D 71 14 8D 64 24 00 8B 56 FC 33 C0 85 D2 76 15 8B 0E"},
    {"RDV_SmModeId", 0x004B6FC0UL, "8B 41 1C 85 C0 75 04 83 C8 FF C3 8B 40 08 C3"},
    {"RDV_SmSetMode", 0x004B70D0UL, "51 53 56 8B F1 8B 4E 1C 57 33 FF 85 C9 C7 44 24 0C FF FF FF FF 74 07 8B 41 08 89 44 24 0C 8B 5C 24 14"},
    {"RDV_CtrlSetMode", 0x005BFA30UL, "56 57 8B 7C 24 0C 8B F1 8B 4E 24 57 56 E8 CE 03 00 00 84 C0 74 0F 6A 00 57 8B CE E8 80 76 EF FF 5F 5E C2 04 00 5F 32 C0 5E C2 04 00"},
    {"RDV_CtrlCreate", 0x005453AFUL, "83 BE 10 05 00 00 00 75 5A 6A 00 68 98 00 00 00 E8 E5 03 0C 00 8B F8 83 C4 08 89 7C 24 0C 85 FF C7 44 24 18 00 00 00 00 74 11 8B CF E8 20 CD FF FF C7 07 A4 C4 70 00 8B C7 EB 02 33 C0 89 86 10 05 00 00 89 70 18 8B 86 10 05 00 00"},
    {"RDV_CtrlRegister", 0x005453FBUL, "6A 00 50 6A 00 B9 14 5A 91 00 C7 44 24 24 FF FF FF FF E8 4E AC 07 00"},
    {"RDV_RegAdd", 0x005C0060UL, "53 8B 5C 24 08 56 8B F1 8B 4E 10 33 C0 85 C9 57 7E 14 8B 56 14 8B 3A 3B 5F 28 77 2C"},
    {"RDV_DarwinCtrl", 0x005CC0D0UL, "A1 DC 28 91 00 85 C0 74 11 8B 80 44 01 00 00 85 C0 74 07 8B 80 10 05 00 00 C3 33 C0 C3"},
    {"RDV_DefEnterSw", 0x005BE97EUL, "57 53 8B CE E8 C9 C6 FF FF 8B 4E 04 8B 51 18 8B 82 EC 04 00 00 8B 15 8C 56 91 00 83 3C 90 00 74 0C 8B 01 8B 50 20 68 6E 00 00 61 FF D2"},
    {"RDV_DefUpdSw", 0x005BEAA9UL, "57 53 8B CE E8 4E D0 FF FF 8B 4E 04 8B 51 18 8B 82 EC 04 00 00 8B 15 8C 56 91 00 83 3C 90 00 74 0C 8B 01 8B 50 20 68 6E 00 00 61 FF D2"},
    {"RDV_RdvModeExit", 0x005BDB72UL, "8B 46 04 8B 58 18 8B 93 EC 04 00 00 A1 8C 56 91 00 8B 04 82 85 C0 89 4C 24 18 89 44 24 20 8D BD 00 09 00 00 75 2C 88 87 B4 00 00 00 C7 87 A0 00 00 00 13 00 11 44 F3 0F 11 87 A4 00 00 00 8B 4E 04 8B 11 8B 42 20 68 3B 00 00 61 FF D0 E9 5C 05 00 00"},
    {"RDV_FnFind", 0x0040CD30UL, "56 57 8B F9 33 F6 39 77 10 7E 20 EB 03 8D 49 00 8B 47 14 8B 0C B0 8B 11 8B 02 FF D0 3D D0 3C 70 00 74 0D 83 C6 01 3B 77 10 7C E5 5F 33 C0 5E C3 8B 4F 14 8B 04 B1 5F 5E C3"},
    {"RDV_FnCtor", 0x004F3510UL, "56 8B F1 E8 B8 D1 FD FF 0F 57 C0 C7 06 E4 3C 70 00"},
    {"RDV_FnInactUpd", 0x004CAC90UL, "8B 49 04 8B 41 18 8B 80 EC 04 00 00 8B 15 8C 56 91 00 83 3C 90 00 74 19 8B 15 34 56 91 00 83 3C 90 00 74 0D 8B 01 8B 50 20 68 37 00 00 61 FF D2 C3 E9 BA F8 FF FF"},
    {"RDV_Start", 0x004F3570UL, "53 55 8B D9 56 8B 73 18 57 8B CE E8 80 30 F3 FF 6A 00 6A 01 68 3C 2F 71 00 68 71 1A 00 04 68 30 00 06 01 8B F8 E8 36 FE F7 FF 8B E8 8B 85 44 01 00 00 83 C4 14 6A 25 C6 80 7C 04 00 00 01 55 B9 A8 2A 91 00 89 AE 8C 06 00 00 E8 51 A4 F7 FF 6A 00 55 8B CF E8 47 B4 F7 FF 6A 00 6A 01 68 AC 88 6F 00 68 74 1A 00 04 68 30 00 06 01 C6 85 80 00 00 00 05 C6 45 7E 00 E8 E4 FD F7 FF 8B E8 8B 8D 44 01 00 00 83 C4 14 C6 81 7C 04 00 00 01 6A 04 55 B9 A8 2A 91 00 89 AE 90 06 00 00 E8 FF A3 F7 FF 6A 00 55 8B CF E8 F5 B3 F7 FF 6A 00 6A 01 68 AC 88 6F 00 68 73 1A 00 04 68 30 00 06 01 C6 85 80 00 00 00 05 C6 45 7E 00 E8 92 FD F7 FF 8B E8 8B 95 44 01 00 00 83 C4 14 6A 04 C6 82 7C 04 00 00 01 55 B9 A8 2A 91 00 89 AE 94 06 00 00 E8 AD A3 F7 FF 6A 00 55 8B CF E8 A3 B3 F7 FF D9 EE 51 D9 1C 24 D9 05 1C 3D 70 00 C6 85 80 00 00 00 05 C6 45 7E 00 81 8E 1C 04 00 00 00 01 00 00 6A 01 83 EC 08 D9 54 24 04 D9 1C 24 8B CE E8 7F F0 FA FF 8B C8 E8 98 AF FB FF 8B CE E8 71 F0 FA FF 66 83 48 08 01 0F 57 C0 C6 87 80 00 00 00 04 F3 0F 11 87 C8 00 00 00 F3 0F 11 87 D0 00 00 00 C6 47 7E 00 F3 0F 11 83 B4 00 00 00 D9 87 CC 00 00 00 5F D9 9B B0 00 00 00 5E 5D C6 83 C8 00 00 00 00 C6 83 C9 00 00 00 00 5B C3"},
    {"RDV_Stop", 0x004F3880UL, "51 56 8B 71 18 85 F6 0F 84 AF 00 00 00 8B 86 94 06 00 00 53 8B 9E 8C 06 00 00 55 8B AE 90 06 00 00 57 8B CE 89 44 24 10 E8 53 2D F3 FF 85 ED 8B F8 74 17 55 8B CF E8 B5 B1 F7 FF 66 83 4D 10 10 C7 86 90 06 00 00 00 00 00 00 85 DB 74 17 53 8B CF E8 9A B1 F7 FF 66 83 4B 10 10 C7 86 8C 06 00 00 00 00 00 00 8B 5C 24 10 85 DB 74 17 53 8B CF E8 7B B1 F7 FF 66 83 4B 10 10 C7 86 94 06 00 00 00 00 00 00 81 A6 1C 04 00 00 FF FE FF FF 8B CE E8 0B EE FA FF 66 81 60 08 FE FF 0F 57 C0 C6 87 80 00 00 00 04 F3 0F 11 87 C8 00 00 00 F3 0F 11 87 D0 00 00 00 C6 47 7E 00 5F 5D 5B 5E 59 C3"},
    {"RDV_ShapeRecalc", 0x004AE4A0UL, "F3 0F 10 81 8C 01 00 00 D9 81 90 01 00 00 F3 0F 10 89 88 01 00 00 D9 99 48 01 00 00 D9 81 94 01 00 00 0F 5A C0 D9 99 4C 01 00 00 0F 5A C9 66 0F 2F C8 D9 81 98 01 00 00 D9 99 50 01 00 00 D9 81 9C 01 00 00 D9 99 54 01 00 00 72 17"},
    {"RDV_ShapeSet", 0x004AE640UL, "80 7C 24 0C 00 F3 0F 10 5C 24 04 F2 0F 10 0D 08 27 6F 00 0F 57 C0 74 0A F3 0F 11 81 94 01 00 00 EB 22 F3 0F 10 54 24 10 0F 2E D0 9F F6 C4 44 7A 0B 0F 5A D3 F2 0F 59 D1 66 0F 5A D2 F3 0F 11 91 94 01 00 00 F3 0F 11 81 9C 01 00 00 F3 0F 11 81 98 01 00 00 F3 0F 11 81 90 01 00 00 0F 5A C3 F2 0F 59 C1 66 0F 5A C0 F3 0F 11 81 8C 01 00 00 F3 0F 10 44 24 08 0F 5A C0 F2 0F 59 C1 66 0F 5A C0 F3 0F 11 81 88 01 00 00 E8 D3 FD FF FF C2 10 00"},
    {"RDV_ResetHistory", 0x004AE3F0UL, "83 79 04 00 0F 57 C0 74 48 8B 41 04 D9 80 E8 00 00 00 05 E8 00 00 00 D9 59 4C D9 40 04 D9 59 50 D9 40 08 D9 59 54 D9 40 0C D9 59 58"},
    {"RDV_ZeroVelocity", 0x004AD0F0UL, "0F 57 C0 F3 0F 11 81 D8 00 00 00 F3 0F 11 81 D4 00 00 00 F3 0F 11 81 D0 00 00 00 F3 0F 11 81 CC 00 00 00 F3 0F 11 81 C8 00 00 00 F3 0F 11 81 C4 00 00 00 F3 0F 11 81 C0 00 00 00"},
    {"RDV_ItemFileRef", 0x00473493UL, "8B 4C 24 0C 89 8E 88 01 00 00 8B 4C 24 0C"},
    {"RDV_Keep26D0", 0x00545153UL, "81 FE 05 00 13 79 75 48 8B 97 EC 04 00 00 C6 87 D0 26 00 00 01"},
    {"RDV_Respawn26D0", 0x00546918UL, "80 BE D0 26 00 00 00 F3 0F 11 86 34 06 00 00 F3 0F 11 86 38 06 00 00 F3 0F 11 86 3C 06 00 00 0F 84 3B 01 00 00 6A 01 8B CF E8 0A 61 EC FF"},
    {"RDV_RdvHandlerVt", 0x0058D4FDUL, "CC CC CC 56 8B F1 C7 06 54 2F 71 00"},
    {"RDV_MoveExit", 0x004D043AUL, "A1 8C 56 91 00 8B 3C 82 85 FF 75 0E 68 00 00 00 61 8B CE E8 7E F6 0E 00"},
    {"RDV_D_FnVt12", 0x00703D14UL, "70 35 4F 00 80 38 4F 00"},         // GPigRDV vt[12] Start 0x4F3570, vt[13] Stop 0x4F3880
    {"RDV_FileInfoFind", 0x006128C7UL, "8B 0D 78 C4 90 00 85 C9 53 8B 5C 24 08 56 57 74 37 8B 35 74 C4 90 00 33 FF 4E 8D 46 01 EB 17 3B C7 74 25 3B D3 76 06 8B F0 33 C0 EB 05 8B F8 33 C0 40 03 C6 03 C7 99 2B C2 D1 F8 8B 14 C1 3B D3 75 DD 8B 44 C1 04 EB 07 53 E8 4F FD FF FF 59 5F 5E 5B C3"},
    {"RDV_FileInfoGet", 0x00612664UL, "6A 08 B8 65 C3 6E 00 E8 E1 80 0A 00 8B 0D 84 B6 99 00 85 C9 75 04 33 C0 EB 3F 8B 5D 08 53 E8 0A B7 03 00 8B F8 85 FF 74 ED 8B 77 28 85 F6 75 27"},
    {"RDV_FileLoaded", 0x00624803UL, "FF 71 08 E8 BC E0 FE FF 85 C0 59 74 0E 80 78 18 04 74 08 83 78 24 00 0F 95 C0 C3 32 C0 C3"},
    {"RDV_LoadFlagSw", 0x00612636UL, "80 7C 24 08 00 74 0E FF 74 24 0C 56 E8 73 EA FF FF 59 59 EB 0C 8B 0D 84 B6 99 00 56 E8 F0 B8 03 00"},
    {"RDV_LoadQueue", 0x0064DEF1UL, "56 8B 74 24 08 80 7E 18 00 75 45 53 57 8D 59 18 8D 7E 04 57 8B CB E8 A2 67 FC FF 84 C0 75 2F 57 8B CB E8 E2 66 FC FF 83 C8 FF 2B 44 24 14 80 7C 24 18 00 C6 46 18 01 89 46 1C 74 12 6A 01 56 E8 EF F8 FF FF 6A 01 E8 24 FB FF FF 83 C4 0C 5F 5B"},
    {"RDV_LoadNow", 0x0064DF47UL, "56 8B 74 24 08 80 7E 18 02 57 8B F9 75 0A 6A 01 56 E8 C7 F8 FF FF 59 59 80 7E 18 00 74 04 8B C6 EB 25 8D 46 04 50 8D 4F 20 E8 39 67 FC FF 84 C0 75 EC 6A 01 68 FF FF FF 7F 56 8B CF E8 69 FF FF FF"},
    {"RDV_D_FileRefVt", 0x00720D64UL, "19 55 62 00 03 48 62 00"},       // EXFileRef vt[0] 0x625519, vt[1] 0x624803
    {"RDV_D_LiftConst", 0x006F6408UL, "00 00 00 40 8B 6C C7 3F"},       // double 0.183
    {"RDV_D_ShapeConst", 0x00703D1CUL, "5A 64 BB 3E"},                 // float 0.366
    {"RDV_D_ShapeK", 0x006F2708UL, "00 00 00 00 00 00 E0 3F"},         // double 0.5
    {"RDV_D_CtrlVt7", 0x0070C4C0UL, "B0 E5 5B 00 30 FA 5B 00"},        // XController_GPig vt[7] 0x5BE5B0, vt[8] 0x5BFA30
    {"RDV_D_DefModeVt", 0x007180FCUL, "40 E9 5B 00 E0 E9 5B 00"},      // Default mode Enter 0x5BE940 / Update 0x5BE9E0
    {"RDV_D_RdvModeVt", 0x00718138UL, "50 DB 5B 00"},                  // RDV mode Update 0x5BDB50
    // placement and fall / death net
    {"RDV_SpawnLift", 0x0043F5CBUL, "F3 0F 5A 4C 24 1C F2 0F 58 0D 08 64 6F 00"},
    {"RDV_SpawnCfg", 0x0043F60DUL, "E8 3E 5C 10 00 83 C4 10 3B C3 89 86 E8 00 00 00 0F 84 A9 00 00 00 8B 80 44 01 00 00 50 8B CE E8 5F F9 FF FF"},
    {"RDV_MoveUpdHead", 0x004D03A0UL, "51 8B 15 8C 56 91 00 56 8B F1 8B 4E 04 8B 41 18 8B 80 EC 04 00 00 83 3C 90 00 74 1B 8B 15 34 56 91 00 83 3C 90 00 74 0F 8B 01 8B 50 20 68 37 00 00 61 FF D2 5E 59 C3"},
    {"RDV_MoveGround", 0x004CB380UL, "0F B7 47 0A A8 03 F3 0F 10 05 B0 C2 90 00 F3 0F 10 0D 9C C2 90 00"},
    {"RDV_GroundClear", 0x004B3384UL, "8B 46 04 8D 6E 0A 66 C7 45 00 00 00"},
    {"RDV_GroundSet", 0x004B357AUL, "80 BE CD 01 00 00 00 74 0C 66 83 4D 00 01 C6 86 CD 01 00 00 00 80 BE CE 01 00 00 00 74 0C 66 83 4D 00 02 C6 86 CE 01 00 00 00"},
    {"RDV_MoveEnterGrav", 0x004CAD1DUL, "80 78 58 00 0F 84 9B 00 00 00 8B CF E8 F2 79 FD FF 66 81 60 08 FE FF"},
    {"RDV_GPigShape", 0x00542215UL, "D9 05 10 45 70 00 6A 00 83 EC 08 D9 5C 24 04 D9 05 20 3D 70 00 D9 1C 24 E8 0E C4 F6 FF"},
    {"RDV_InactEnter", 0x004C8900UL, "56 8B F1 8B 4E 04 8B 01 8B 50 34 FF D2 8B 46 04 8B 48 18 51 68 E7 01 70 2D"},
    {"RDV_DeathUpd", 0x004D0580UL, "83 EC 10 56 8B F1 8B 4E 04 57 E8 71 F4 0E 00 8B 3D 34 56 91 00 8B 40 2C 83 3C B8 00 75 64 8B 0D DC 28 91 00"},
    {"RDV_FnUpdTask", 0x004F39A8UL, "8B B3 8C 06 00 00 8B AB 90 06 00 00 8B 9B 94 06 00 00 8B CF E8 3F C0 0C 00 8B 40 2C 8B 0D 8C 56 91 00 8D 04 88 8B 00 85 C0 89 44 24 24 0F 84 99 0D 00 00"},
    // stock drive model and its input
    {"RDV_ModelSw", 0x004D0493UL, "80 7F 58 00 8B CE 74 07 E8 D0 A9 FF FF EB 05 E8 29 B6 FF FF"},
    {"RDV_SphereTick", 0x004F46BCUL, "80 78 58 00 75 2D D9 EE 51 8B 4C 24 44 D9 1C 24 D9 05 1C 3D 70 00 6A 01 83 EC 08 D9 54 24 04 D9 1C 24 E8 3D E0 FA FF 8B C8 E8 56 9F FB FF"},
    {"RDV_HeadRead", 0x004CC1AFUL, "F3 0F 10 88 98 00 00 00 F3 0F 10 80 9C 00 00 00 F3 0F 10 90 A0 00 00 00"},
    {"RDV_HeadZeroWr", 0x004CC2F2UL, "F3 0F 11 98 A0 00 00 00 F3 0F 11 A0 9C 00 00 00 F3 0F 11 90 98 00 00 00"},
    {"RDV_SpeedSel", 0x004CD138UL, "80 78 58 00 74 0A F3 0F 10 83 54 0B 00 00 EB 08 F3 0F 10 83 44 0B 00 00"},
    {"RDV_SideBuild", 0x004CC43BUL, "F2 0F 59 F9 F3 0F 5A 4C 24 40 F3 0F 11 6E 40 F3 0F 10 6C 24 48 F2 0F 58 F9 F3 0F 11 6E 44 F3 0F 11 76 48 F2 0F 5A CF F3 0F 11 4E 4C"},
    {"RDV_PadAxis", 0x0048AFA0UL, "A1 0C D2 8F 00 85 44 24 0C 74 31 83 B9 8C 27 00 00 00 75 16 0F B6 54 24 04 C1 E2 04 03 54 24 08 D9 84 91 84 02 00 00 C2 0C 00"},
    {"RDV_CtrlAxes", 0x005BDD31UL, "83 3D 50 24 91 00 00 F3 0F 11 44 24 1C F3 0F 11 44 24 24 75 3E A1 84 27 91 00 85 C0 74 06 8B 80 74 06 00 00 6A 01 6A 00 50 8B CE E8 3F D2 EC FF D9 5C 24 1C A1 84 27 91 00 85 C0 74 06 8B 80 74 06 00 00 6A 01 6A 01 50 8B CE E8 20 D2 EC FF D9 5C 24 24"},
    {"RDV_MoveFxTail", 0x004D0527UL, "8B 4E 04 E8 A1 A3 FF FF 8B 4E 04 5E 83 C4 04 E9 45 A1 FF FF"},
    {"RDV_MoveEnterStock", 0x004CADC2UL, "8B CF E8 57 79 FD FF 66 81 60 08 FE FF 8B CF E8 4A 79 FD FF 0F 57 C0 F3 0F 11 80 E0 00 00 00 A1 84 27 91 00 F3 0F 10 80 64 0B 00 00 8B CF F3 0F 11 44 24 08 E8 25 79 FD FF F3 0F 10 44 24 08 F3 0F 11 80 DC 00 00 00"},
    {"RDV_D_MoveVt", 0x006FDF84UL, "F0 84 4C 00 60 08 50 00 D0 AC 4C 00 A0 03 4D 00 C0 34 40 00 90 8A 4C 00"},
    // sideways steering filter: the controllers update before the items, a mode's Update runs through vt+0xC, the RDV
    // mode's Update (ecx = mode, one plain ret) writes the stick for task+0x58 = 0, the stock model reads it
    {"RDV_CtrlFirst", 0x0046D76DUL, "B9 14 5A 91 00 E8 69 26 15 00 8B 86 A4 00 00 00"},
    {"RDV_ModeUpdCall", 0x004B6F80UL, "83 79 1C 00 74 0A 8B 49 1C 8B 01 8B 50 0C FF E2 C3"},
    {"RDV_D_RdvModeVt0", 0x0071812CUL, "A0 E4 5B 00 20 E5 5B 00 B0 C2 5B 00"}, // slots 0..2 before Update
    {"RDV_ModeUpdHead", 0x005BDB50UL, "83 EC 44 53 55 56 8B F1 57 B9 38 57 91 00 89 74 24 14 E8 39 80 F5 FF"},
    {"RDV_ModeUpdRet", 0x005BE41EUL, "8B 4E 04 E8 BA 20 FF FF 8B 4E 04 E8 82 1F FF FF 8B 4E 04 E8 5A 9C FF FF 5F 5E 5D 5B 83 C4 44 C3"},
    {"RDV_SteerStock", 0x005BDE11UL, "8B 74 24 20 0F 84 E0 02 00 00 80 7E 58 00 0F 84 D6 02 00 00"},
    {"RDV_SteerWrite", 0x005BE0FBUL, "F3 0F 10 4C 24 34 F3 0F 10 54 24 3C F3 0F 10 5C 24 38 F3 0F 11 4E 4C F3 0F 11 5E 50 F3 0F 11 56 54"},
    {"RDV_SideRead", 0x004CC467UL, "F3 0F 10 68 50 F3 0F 10 48 4C F3 0F 10 70 54"},
    // effect slots of the RDV motor function
    {"RDV_FxCtor", 0x004D0763UL, "F3 0F 10 05 A0 26 6F 00 89 46 38 89 46 3C 89 46 40 89 46 44 89 46 48 F3 0F 11 8E BC 00 00 00 F3 0F 11 86 C4 00 00 00"},
    {"RDV_SmokeHelper", 0x004CA836UL, "83 7E 38 00 75 69 6A 00 6A 01 68 AC 88 6F 00 68 DA 1B 00 04 68 33 00 06 01 E8 7C 8B FA FF 8B F8 83 C4 14 85 FF 74 48 66 83 4F 10 20 6A 00 57 B9 A8 2A 91 00 E8 A1 31 FA FF 8B CE E8 FA DC FF FF 8B 8F 44 01 00 00 89 4E 38 5F 8B CE 5E 83 C4 10 E9 E5 DC FF FF 8B 4E 38 85 C9 74 13 E8 69 BD F5 FF 83 C0 10 66 83 08 10 C7 46 38 00 00 00 00"},
    {"RDV_Fx3CDel", 0x004CBC38UL, "8B 46 04 39 58 3C 74 2D 8B CF E8 B9 A9 F5 FF 50 68 F4 1B 00 04 68 33 00 06 01 E8 D9 63 FC FF 8B 46 04 8B 40 3C 83 C0 10 83 C4 0C 66 83 08 10 8B 46 04 89 58 3C"},
    {"RDV_Fx40Del", 0x004CBD8FUL, "8B 46 04 39 58 40 74 30 8B CF E8 62 A8 F5 FF 50 68 F3 1B 00 04 68 33 00 06 01 E8 82 62 FC FF 8B 46 04 8B 40 40 83 C0 10 83 C4 0C 66 83 08 10 8B 46 04 89 58 40"},
    {"RDV_Fx44Del", 0x004C9C13UL, "8B 4E 04 83 79 44 00 74 16 8B D1 8B 42 44 83 C0 10 66 83 08 10 8B 46 04 C7 40 44 00 00 00 00 5E"},
    {"RDV_Fx48Del", 0x004CDCD0UL, "56 8B F1 8B 46 04 83 78 48 00 74 15 8B C8 8B 51 48 66 C7 42 10 10 00 8B 46 04 C7 40 48 00 00 00 00"},
    {"RDV_FxNew", 0x00492030UL, "8B 0D BC C8 8F 00 56 57 8B 7C 24 0C 57 E8 F0 29 19 00 84 C0 74 33 E8 75 09 F8 FF 8B 4C 24 10 8B F0 8B 06 8B 50 68 51 57 8B CE FF D2 84 C0 74 0F 8B 4C 24 14 56 E8 15 6A 19 00 5F 8B C6 5E C3 8B 06 8B 10 6A 01 8B CE FF D2 5F 33 C0 5E C3"},
    {"RDV_FxNewAt", 0x00492400UL, "8B 0D BC C8 8F 00 56 57 8B 7C 24 0C 57 E8 20 26 19 00 84 C0 74 3F E8 A5 05 F8 FF 8B 4C 24 10 8B F0 8B 06 8B 50 68 51 57 8B CE FF D2 84 C0 74 1B 8B 7C 24 14 56 8B CF E8 43 66 19 00 8B 87 3C 01 00 00 85 C0 74 14 83 C0 FC EB 11 8B 06 8B 10 6A 01 8B CE FF D2 5F 33 C0 5E C3 33 C0"},
    {"RDV_FxParent", 0x00628A7FUL, "8B 44 24 04 85 C0 74 16 89 48 0C C6 40 7E 00 83 C0 04 50 81 C1 3C 01 00 00 E8 5D BB FE FF"},
    {"RDV_AnimAlloc", 0x004129E1UL, "6A 00 68 80 01 00 00 E8 BC 2D 1F 00 83 C4 08 89 44 24 04 85 C0 C7 44 24 10 00 00 00 00 74 17 8B C8 E8 E9 F1 11 00"},
    {"RDV_AnimCtor", 0x00531BF0UL, "56 8B F1 E8 C4 4B 10 00 0F 57 C0 C7 06 B4 BA 70 00"},
    {"RDV_ItemNew", 0x00472E81UL, "6A 00 68 94 01 00 00 E8 1C 29 19 00 83 C4 08 89 44 24 04 85 C0 C7 44 24 10 00 00 00 00 74 17 8B C8 E8 89 FB FF FF"},
    {"RDV_ItemCtorVt", 0x00472A5CUL, "E8 40 80 1B 00 33 DB C7 06 7C 94 6F 00 89 9E 68 01 00 00"},
    {"RDV_ItemHandler", 0x00473592UL, "8B 44 24 20 3B C3 74 1C 8B 50 0C FF D2 8B F8 3B FB 74 11 57 8B CE E8 9D 54 1B 00 8B 07 8B 50 08 8B CF FF D2"},
    {"RDV_HAttach", 0x00628A4AUL, "8B 44 24 04 85 C0 89 81 44 01 00 00 74 03 89 48 04 C2 04 00"},
    {"RDV_SmokeFactory", 0x0045FAF1UL, "6A 00 68 FC 05 00 00 E8 AC 5C 1A 00 83 C4 08 89 44 24 04 85 C0 C7 44 24 10 00 00 00 00 74 17 8B C8 E8 D9 E6 FF FF"},
    {"RDV_SmokeHCtor", 0x0045E219UL, "E8 92 A6 04 00 33 DB C7 06 9C 8D 6F 00"},
    {"RDV_D_SmokeCi", 0x006F88B8UL, "D0 FA 45 00"},
    // Darwin's on-foot collision shape
    {"RDV_GPigShapeArgs", 0x005421FCUL, "A1 84 27 91 00 D9 80 F4 0B 00 00 51 D9 9E DC 00 00 00 8B CE D9 EE D9 1C 24 D9 05 10 45 70 00 6A 00 83 EC 08 D9 5C 24 04 D9 05 20 3D 70 00 D9 1C 24 E8 0E C4 F6 FF"},
    {"RDV_GPigOffGate", 0x005391B0UL, "8B 86 1C 04 00 00 C1 E8 08 A8 01 75 0C 8B 16 8B 82 14 01 00 00 8B CE FF D0"},
    {"RDV_ShapeOffset", 0x004AE6D0UL, "8B 44 24 04 D9 00 D9 99 90 01 00 00 D9 40 04 D9 99 94 01 00 00 D9 40 08 D9 99 98 01 00 00 D9 40 0C D9 99 9C 01 00 00 E8 A4 FD FF FF"},
    {"RDV_GPigOffCall", 0x00544267UL, "F3 0F 11 4C 24 24 8D 54 24 24 52 8B CF F3 0F 11 54 24 2C F3 0F 11 5C 24 30 F3 0F 11 44 24 34 E8 45 A4 F6 FF"},
    {"RDV_D_FootA", 0x00703D20UL, "29 5C 8F 3E"},
    {"RDV_D_FootB", 0x00704510UL, "3D 0A 57 3E"},
    {"RDV_D_GPigVt114", 0x0070C430UL, "B0 40 54 00"},
    // head gadget, launchers, Saberlizer overlay
    {"RDV_G_SelType", 0x00593640UL, "53 56 8B 71 14 33 C0 85 F6 57 7E 1B 8B 51 18 8B 7C 24 10 8B 1A 39 BB 04 06 00 00 74 12 83 C0 01 83 C2 04 3B C6 7C EC 5F 5E 33 C0 5B C2 04 00 5F 5E 5B 89 44 24 04 E9 D5 FC FF FF"},
    {"RDV_G_SetCur", 0x00593350UL, "53 55 56 8B F1 8B 46 18 8B 4C 24 10 8B 2C 88 8B 9D 20 06 00 00 57 33 FF 39 7E 14 7E 37 8D 49 00 8B 56 18 8B 0C BA 39 99 20 06 00 00 75 1E 8B 01 8B 90 E8 00 00 00 FF D2 84 C0 74 10 8B 46 18 8B 0C B8 8B 11 8B 82 F0 00 00 00 FF D0 83 C7 01 3B 7E 14 7C CC 8B 55 00 8B 82 EC 00 00 00 8B CD FF D0 5F 5E 8B C5 5D 5B C2 04 00"},
    {"RDV_G_PaintHead", 0x005BD59BUL, "68 16 00 00 50 8B CD 89 44 24 28 E8 95 60 FD FF"},
    {"RDV_G_Paint70", 0x005BDA33UL, "68 0E 00 00 50 E8 03 5C FD FF 8B F0 A1 84 27 91 00"},
    {"RDV_G_BuildGog", 0x00543182UL, "8B 8D 14 05 00 00 56 89 7C 24 28 E8 5E 04 05 00 8B 06 8B 90 EC 00 00 00 8B CE"},
    {"RDV_G_IsActive", 0x005903E0UL, "56 8D B1 24 06 00 00 8B CE E8 D2 6B F2 FF 3D 00 00 00 61 74 12 8B CE E8 C4 6B F2 FF 3D 49 00 00 61 74 04 B0 01 5E C3 32 C0 5E C3"},
    {"RDV_G_ActDeact", 0x00590470UL, "8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 48 00 00 61 FF D2 C3 CC CC CC CC CC CC CC 8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 49 00 00 61 FF D2 C3"},
    {"RDV_G_ChipAct", 0x005A00C0UL, "56 8B F1 E8 A8 03 FF FF 8B B6 FC 05 00 00 85 F6 74 27 8B 86 44 01 00 00 85 C0 74 1D 8B 80 14 05 00 00 6A FF 8B C8 E8 D5 9E E8 FF 85 C0 74 0A C7 80 60 06 00 00 02 00 00 00 5E C3"},
    {"RDV_G_HideExit", 0x00590FF0UL, "81 7C 24 04 48 00 00 61 56 8B F1 74 23 8B 4E 04"},
    {"RDV_G_GogItem", 0x005904B5UL, "8B 87 08 06 00 00 83 F8 FF 6A 00 6A 01 6A 00 74 2A 50 8B 87 0C 06 00 00 50 E8 FD 2E EE FF"},
    {"RDV_D_GogVt", 0x00713464UL, "E0 03 59 00 70 04 59 00 90 04 59 00"},
    {"RDV_D_MmVt", 0x007166CCUL, "F0 EB 59 00 70 04 59 00 90 04 59 00"},
    {"RDV_D_ChipVt", 0x00715A24UL, "F0 EB 59 00 C0 00 5A 00 00 01 5A 00"},
    {"RDV_D_GsVt", 0x007139FCUL, "E0 35 59 00"},
    // Goggle scanner state (+0x660 requested / +0x65C applied), scanner mode [0x9154F0+0x1C]
    {"RDV_G_ScanOff", 0x00591620UL, "B9 38 57 91 00 E8 76 45 F8 FF 50 68 E2 11 70 2D B9 C0 1C 91 00 E8 76 3C EC FF B9 38 57 91 00 E8 5C 45 F8 FF 50 68 4A 00 70 2D B9 C0 1C 91 00 E8 5C 3C EC FF B9 38 57 91 00 E8 42 45 F8 FF 50 68 4C 00 70 2D B9 C0 1C 91 00 E8 42 3C EC FF 6A 00 B9 F0 54 91 00 E8 56 C6 F0 FF 6A 00 B9 48 46 91 00 E8 9A 5D F0 FF C3"},
    {"RDV_G_ScanSync", 0x005916E3UL, "8B 86 5C 06 00 00 39 86 60 06 00 00 0F 84 EB 00 00 00 8B CE E8 24 FF FF FF"},
    {"RDV_G_ScanApply2", 0x00591748UL, "6A 01 B9 F0 54 91 00 E8 7C C5 F0 FF 8B 86 60 06 00 00 89 86 5C 06 00 00"},
    {"RDV_G_ScanCopy", 0x005917CFUL, "8B 86 60 06 00 00 89 86 5C 06 00 00 E9 C2 00 00 00"},
    {"RDV_G_GogHook", 0x005915C0UL, "83 B9 60 06 00 00 00 74 18 8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 82 00 00 61 FF D2 C3"},
    {"RDV_G_DefExit660", 0x005BD42CUL, "83 B8 5C 06 00 00 00 74 0A C7 80 60 06 00 00 00 00 00 00"},
    {"RDV_ScanMode", 0x0049DCD0UL, "56 57 8B 7C 24 0C 8B F1 39 7E 1C 0F 84 AB 00 00 00"},
    {"RDV_ScanModeWr", 0x0049DD79UL, "89 5E 10 89 5E 0C 89 5E 18 89 5E 08 89 5E 14 89 7E 1C 5B 5F 5E C2 04 00"},
    {"RDV_D_GogVt130", 0x007134ACUL, "C0 15 59 00"}, // Goggle vt+0x130 = 0x5915C0 (0x61000002 -> 0x61000082 hook)
};
static const int kSigN = (int)(sizeof(kSigs) / sizeof(kSigs[0]));
// Weapon slot step after a drive (header "Weapon slots"): its own table, checked once; a mismatch refuses only that step
static const RdvSig kWSigs[] = {
    // slot census: hash -> gadget type, weapon test, gadget lookup, the HUD slot view and its manager
    {"RDV_W_InvToGad", 0x00543400UL, "8B 44 24 04 05 FE FF FA BF 83 F8 0A 77 37 FF 24 85 4C 34 54 00 B8 01 00 00 50 C3 B8 03 00 00 50 C3 B8 10 00 00 50 C3 B8 06 00 00 50 C3 B8 11 00 00 50 C3 B8 0A 00 00 50 C3 B8 12 00 00 50 C3 B8 13 00 00 50 C3 B8 00 00 00 50 C3 90 15 34 54 00 45 34 54 00 45 34 54 00 27 34 54 00 45 34 54 00 1B 34 54 00 21 34 54 00 2D 34 54 00 33 34 54 00 39 34 54 00 3F 34 54 00"}, // InvToGadget, whole function + jump table (the replica InvToGadget)
    {"RDV_W_IsWeapon", 0x005433E0UL, "8B 44 24 04 83 F8 FF 74 0C 3D 01 00 05 40 74 05 B0 01 C2 04 00 32 C0 C2 04 00"}, // IsWeapon (false for -1 and 0x40050001)
    {"RDV_W_FindType", 0x00593310UL, "8B 51 14 53 56 33 C0 85 D2 57 7E 1D 8B 71 18 8B 7C 24 10 8B CE 8B 19 39 BB 04 06 00 00 74 12 83 C0 01 83 C1 04 3B C2 7C EC 5F 5E 33 C0 5B C2 04 00 8B 04 86 5F 5E 5B C2 04 00"}, // gs FindByType: first entry of the type, no owner test (the replica GadByType)
    {"RDV_W_HudSlots", 0x005D54BBUL, "C7 06 A4 94 71 00 F3 0F 11 46 7C 83 C8 FF 89 46 78 89 86 80 00 00 00 33 C9 89 4E 70 89 46 44 89 46 48 89 46 4C C7 46 50 02 00 05 40"}, // XHudViewGadgets ctor: vt, +0x80, slots +0x44..+0x4C, wheel
    {"RDV_W_HudAmmo", 0x005D5663UL, "8B 44 24 24 8B 7C 81 44 83 FF FF 74 3D E8 3B 6A FF FF 85 C0 74 34 8B B0 14 05 00 00 57 E8 7B DD F6 FF 83 C4 04 50 8B CE E8 80 DC FB FF 8B F0"}, // slot ammo text: slot hash -> 0x543400 -> FindByType
    {"RDV_W_HudDrawn", 0x005D64F5UL, "6A 01 68 13 00 00 10 50 E8 FE 24 EB FF 84 C0 74 11 81 FE 00 00 11 44 74 09 8B 97 80 00 00 00 52 EB 05 68 01 00 05 40 8B CB E8 9D CE F6 FF 8B 87 80 00"}, // h+0x26E0 = view+0x80 while 0x10000013 is held, else 0x40050001
    {"RDV_W_ViewMgr", 0x005A9191UL, "B9 68 5A 91 00 E8 E5 1C 02 00"}, // gameplay HUD builder on the view manager 0x915A68
    {"RDV_W_ViewFind", 0x0040CCF0UL, "56 57 8B F9 33 F6 39 77 10 7E 20 EB 03 8D 49 00 8B 47 14 8B 0C B0 8B 11 8B 02 FF D0 3D 80 94 71 00 74 0D 83 C6 01 3B 77 10 7C E5 5F 33 C0 5E C3 8B 4F 14 8B 04 B1 5F 5E C3"}, // view lookup by class 0x719480: count [ecx+0x10], array [ecx+0x14]
    {"RDV_W_ViewOp79", 0x0040D320UL, "53 8B 59 0C 56 8B 71 10 57 B9 68 5A 91 00 E8 BD F9 FF FF 8B F8 85 FF 74 46 85 F6 76 0E 6A 01 53 83 C6 FF 56 8B CF E8 65 85 1C 00 33 C0 8D 4F 44 39 19 74 18 83 C0 01 83 C1 04 83 F8 03 72 F1 8B 44 24 10 0F B6 00 5F 5E 5B C2 08 00 8B 4C 24 10 89 9F 80 00 00 00"}, // gamescript op 0x79 side: view manager 0x915A68, slots +0x44.., selected +0x80
    {"RDV_W_HudCls", 0x005D53C0UL, "B8 80 94 71 00 C3"}, // XHudViewGadgets vt[0]: class info 0x719480
    {"RDV_W_HudVt", 0x007194A4UL, "C0 53 5D 00"}, // XHudViewGadgets vt[0] = 0x5D53C0
    {"RDV_W_ViewMgrVt", 0x00718A54UL, "90 01 5C 00 80 AA 5C 00 40 AA 5C 00 60 00 5C 00"}, // view manager vt (slot 3 = 0x5C0060)
    // the draw path that selects a gadget of the slot type: controller mode slot 8, Default weapon routine, Changing
    {"RDV_W_DesiredWpn", 0x005B7BA0UL, "8B 41 04 8B 48 18 8B 81 E0 26 00 00 50 E8 4E B8 F8 FF"}, // controller mode slot 8: InvToGadget(h+0x26E0)
    {"RDV_W_DefWeapon", 0x005BE8F3UL, "8B 17 8B 42 20 8B CF FF D0 8B D8 53 8B CE E8 AA B8 EF FF 81 FB 00 00 00 50"}, // Default weapon routine: weapon task type = slot 8
    {"RDV_W_Changing", 0x004FAA77UL, "8B 57 14 52 8B CB E8 BE 8B 09 00"}, // XGPigWeaponMode_Changing enter: 0x593640(gs, task+0x14)
    // the builder's Plasma Gun block and every function it calls
    {"RDV_W_BuildPlas", 0x0054240DUL, "6A 00 68 A4 06 00 00 E8 90 33 0C 00 83 C4 08 89 44 24 18 85 C0 C7 44 24 24 05 00 00 00 74 1D D9 05 30 91 6F 00 51 D9 1C 24 6A 01 D9 EE 51 8B C8 D9 1C 24 E8 1B 5F 05 00 8B F0 EB 02 33 F6 68 33 00 06 01 68 42 19 00 04 68 02 00 00 52 8B CE 89 7C 24 30 E8 AB 23 05 00 6A 00 68 20 07 00 00 E8 38 33 0C 00 83 C4 08 89 44 24 18 85 C0 C7 44 24 24 06 00 00 00 74 0C 56 8B C8 E8 D4 12 06 00 8B F0 EB 02 33 F6 68 33 00 06 01 68 41 19 00 04 68 07 00 00 4F 68 01 00 00 50 8B CE 89 7C 24 34 E8 EF C4 05 00 0F 57 C0 F3 0F 10 0D A0 26 6F 00 83 EC 10 8B C4 89 64 24 28 6A 02 8B CE F3 0F 11 00 F3 0F 11 40 04 F3 0F 11 48 08 F3 0F 11 40 0C E8 BF FF 05 00 8B 15 84 27 91 00 D9 82 70 0C 00 00 51 D9 1C 24 6A 00 8B CE E8 F6 FF 05 00 C7 86 94 06 00 00 CB 0B 70 2D C6 86 75 06 00 00 00 C7 86 6C 06 00 00 58 1C 00 04 A1 84 27 91 00 F3 0F 10 80 3C 0D 00 00 F3 0F 11 86 84 06 00 00 C6 86 74 06 00 00 00 8B 8D 14 05 00 00 56 E8 B3 10 05 00 68 01 00 13 40 8B CE E8 F7 C8 05 00 6A 00 68 E4 07"}, // builder block 0x54240D..0x54254D
    {"RDV_W_Alloc", 0x006057A9UL, "6A 04 B8 B2 BE 6E 00 E8 9C 4F 0B 00 E8 87 35 09 00 FF 75 0C 8B 0D E8 05 99 00 FF 75 08 83 65 FC 00 E8 B2 61 01 00 83 4D FC FF 8B F0 E8 8D 35 09 00 8B C6 E8 D9 4F 0B 00 C3"}, // operator new (size, 0) cdecl
    {"RDV_W_TplCtor", 0x00598360UL, "56 8B F1 E8 08 C3 FF FF F3 0F 10 44 24 08 8A 44"}, // projectile template ctor (0.0, 1, 0.04) ret 0xC
    {"RDV_W_TplInit", 0x00594810UL, "8B 44 24 04 8B 54 24 0C 56 8B F1 8B 4C 24 0C 50 89 86 FC 05 00 00 89 8E 04 06 00 00 89 96 08 06 00 00 E8 B9 B8 EF FF 83 C4 04 85 C0 74 09 8A 40 04 88 86 28 06 00 00 5E C2 0C 00"}, // template init (type, model, file) ret 0xC
    {"RDV_W_MslCtor", 0x005A3760UL, "56 8B F1 E8 68 EB FF FF 8B 4C 24 08 0F 57 C0 33 C0 89 8E 08 07 00 00 B9 01 00 00 00 89 86 04 07 00 00 89 86 18 07 00 00 88 86 1C 07 00 00 C7 06 1C 64 71 00 89 8E 0C 07 00 00 89 8E 10 07 00 00 F3 0F 11 86 14 07 00 00 C7 86 00 07 00 00 FF FF FF FF 8B C6 5E C2 04 00"}, // XItemHandler_WeaponMissile ctor (template) ret 4
    {"RDV_W_WpnInit", 0x0059E9A0UL, "8B 44 24 08 8B 54 24 10 52 8B 54 24 08 89 81 70 06 00 00 8B 44 24 10 50 52 E8 82 1A FF FF C2 10 00"}, // weapon init (type, category, model, file) ret 0x10
    {"RDV_W_GadInit", 0x00590440UL, "8B 44 24 04 8B 54 24 08 89 81 04 06 00 00 8B 44 24 0C 89 91 08 06 00 00 89 81 0C 06 00 00 C2 0C 00"}, // gadget init: +0x604 type, +0x608 model, +0x60C file
    {"RDV_W_AimMode", 0x005A24A0UL, "8B 44 24 04 83 F8 01 89 81 E8 06 00 00 75 38 F3 0F 10 44 24 08 F3 0F 11 81 D8 06 00 00 F3 0F 10 44 24 0C F3 0F 11 81 DC 06 00 00 F3 0F 10 44 24 10 F3 0F 11 81 E0 06 00 00 F3 0F 10 44 24 14 F3 0F 11 81 E4 06 00 00 C2 14 00"}, // (mode, vec4) ret 0x14
    {"RDV_W_Speed", 0x005A24F0UL, "8B 44 24 04 85 C0 89 81 F0 06 00 00 75 0E F3 0F 10 44 24 08 F3 0F 11 81 EC 06 00 00 C2 08 00"}, // (mode, speed) ret 8
    {"RDV_W_GsAdd", 0x005935F0UL, "53 56 8B F1 8B 46 04 57 8B 7C 24 10 8B 17 89 87 FC 05 00 00 8B 42 08 8B CF 89 B7 00 06 00 00 FF D0 8B 5E 14 83 C6 08 8D 43 01 3B 46 04 7E 08 50 8B CE E8 69 30 E9 FF 8B 4E 0C 8B 56 10 89 3C 8A 83 46 0C 01 5F 5E 8B C3 5B C2 04 00"}, // gs Add: +0x5FC, +0x600, vt+8, append
    {"RDV_W_SetAmmo", 0x0059EE40UL, "8B 44 24 04 83 F8 FF 74 06 89 81 C8 06 00 00 C2 04 00"}, // +0x6C8 = ammo hash ret 4
    {"RDV_W_MslSetup", 0x0059F7D0UL, "6A FF 68 51 59 6E 00 64 A1 00 00 00 00 50 51 53 56 57 A1 0C 03 91 00 33 C4 50 8D 44 24 14 64 A3 00 00 00 00 8B F9 6A 00 6A 28 E8 AA 5F 06 00 8B"}, // WeaponMissile vt+8: its modes, then Inactive
    {"RDV_W_MslVt", 0x0071641CUL, "C0 37 5A 00 C0 3E 5A 00 D0 F7 59 00"}, // WeaponMissile vt [0] class, [1] dtor, [2] setup 0x59F7D0
};
static const int kWSigN = (int)(sizeof(kWSigs) / sizeof(kWSigs[0]));
static int g_sigState = 0; // 0 = not checked, 1 = every entry matches, -1 = refused (g_sigWhy)
static char g_sigWhy[96] = "";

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
// The entries of a table that do not match (count); why = the first of them.
static int SigTableBad(const RdvSig* t, int n, char* why, size_t cap) {
    int bad = 0;
    for (int i = 0; i < n; i++) {
        const int r = SigMatchSEH(t[i].addr, t[i].bytes);
        if (r == 1) continue;
        if (!bad) _snprintf_s(why, cap, _TRUNCATE, "signature %s %s", t[i].name, r < 0 ? "unreadable" : "mismatch");
        GPLog("rdv: sig MISMATCH %s @0x%08X (expected %s)", t[i].name, t[i].addr, t[i].bytes);
        bad++;
    }
    return bad;
}
static bool SigsOk() { // main thread, once
    if (g_sigState == 0) {
        const int bad = SigTableBad(kSigs, kSigN, g_sigWhy, sizeof(g_sigWhy));
        g_sigState = bad ? -1 : 1;
        GPLogNow("rdv: signatures %d/%d match%s%s", kSigN - bad, kSigN, bad ? ": Drive RDV refused, " : "", bad ? g_sigWhy : "");
    }
    return g_sigState == 1;
}
static int g_wSigState = 0; // kWSigs: 0 = not checked, 1 = every entry matches, -1 = refused (g_wSigWhy)
static char g_wSigWhy[96] = "";
static bool WSigsOk() { // main thread, once
    if (g_wSigState == 0) {
        const int bad = SigTableBad(kWSigs, kWSigN, g_wSigWhy, sizeof(g_wSigWhy));
        g_wSigState = bad ? -1 : 1;
        GPLogNow("rdv: weapon slot signatures %d/%d match%s%s", kWSigN - bad, kWSigN, bad ? ": weapon slot step refused, " : "",
                 bad ? g_wSigWhy : "");
    }
    return g_wSigState == 1;
}

// ============================================================================================
// State (main thread only)
// ============================================================================================
enum { RM_INFO = 0, RM_GOOD, RM_WARN, RM_BAD };                       // status colours, = MK_* in gpig_player.cpp
enum { RP_RAN = 0, RP_REFUSED, RP_EXPIRED };                           // request outcome
enum { RS_OFF = 0, RS_ATTACHING, RS_ON, RS_DETACHING, RS_ENDING };      // session state
static const char* const kStateName[] = {"off", "attaching", "on", "leaving", "ending"};

// The session: Darwin's item / handler / physics / RDV motor function at the attach, the task (ours, or the game's own for
// stock), the collision shape inputs from before; fall net: sphere centre of the last grounded tick, last y, airborne
// time, fast-sinking ticks, ticks to the next through-floor query; put back after a fall; home = Darwin's position before
// the attach lift (the attach gate requires the grounded latch there); drive input: heading psi (radians, item yaw
// convention), the motor function heading from before the attach, resync ticks, turn rate (deg / s, signed; zero at the
// attach, adopt, resync and detach); sideways steering filter: armed for the next controller update (sideCtrl = Darwin's
// controller of that tick), refused once for the session when the slot does not hold the stock Update; head gadget
// snapshot (headType / j70Type = type of the active gadget on joint 0x0E000009 / 0x0E000070, 0 = none).
struct Sess {
    int state, ticks; DWORD map, item, h, phys, motor, task, fn; bool mcp, keep, set26, fallbackDone, shapeSaved, deathSeen, redeleted;
    bool stock; // the game's own RDV: Leave only
    BYTE old26; float shape[6];
    float ground[3], prevY, airT; int fastTicks, probeTicks; bool putBack;
    float home[3];
    float psi, fnHead[4], turnRate; bool headSaved; int resyncTicks;
    bool sideArm, sideRefused; DWORD sideCtrl;
    DWORD headType, j70Type; bool gadSnap;
};
static Sess g_s;
// After a drive (ours or the game's own): effect cleanup once the RDV motor function is Inactive, head gadget restore once
// the controller is in Default, then a check over kPostVerify ticks, then the weapon slot step (wpn 1: waits for the
// controller's Default mode; wpn 2: the re-created gadget wpnG with its template wpnTpl in gs wpnGs, checked one tick
// later); a level change drops it (the load rebuilds Darwin).
struct Post {
    bool on, mcp, stock, fxDone, gadDone, chip; DWORD map, item, h, headType, j70Type; int wait, verify;
    int wpn, wpnWait; DWORD wpnG, wpnTpl, wpnGs;
    char fx[96], gad[192];
};
static Post g_post;
// The Darwin (map + item) whose Plasma Gun gadget this file re-created: at most once per Darwin and level; a level change
// clears it.
struct WpnMade { DWORD map, item; };
static WpnMade g_wm;
// The IO_RDV reference this file holds (GetFile): kept for the level, released in the first flow-3 tick after it changes.
struct FileRef { DWORD file, map; bool orphan; };
static FileRef g_f;
// h+0x26D0 to put back after a session ended without a live read (Defer26 / Apply26); dropped by a level load.
struct Pend26 { DWORD map, item, h; BYTE old; bool mcp, on; };
static Pend26 g_p26;
struct Req { int kind; bool keep; DWORD when, rpc; }; // kind 1 = attach, 2 = leave
static Req g_req;
static char g_msg[320] = "";
static int g_msgKind = RM_INFO;
static DWORD g_lastMap = 0;
static int g_faults = 0;
static bool g_uiKeep = false;

// Status line (+ toast). Log = also one Action log line (tag "rdv", mirrored to gforce_fix.log), else only gforce_fix.log.
static void SetMsgV(int k, bool toast, bool actionLog, const char* fmt, va_list ap) {
    _vsnprintf_s(g_msg, sizeof(g_msg), _TRUNCATE, fmt, ap);
    g_msgKind = k;
    if (actionLog) GPObjLogLineTag("rdv", "%s", g_msg);
    else if (k == RM_BAD || k == RM_WARN || k == RM_GOOD) GPLogNow("rdv: %s", g_msg);
    else GPLog("rdv: %s", g_msg);
    if (toast) GPToast(k == RM_BAD || k == RM_WARN ? GPTOAST_BAD : k == RM_GOOD ? GPTOAST_GOOD : GPTOAST_INFO, "%s", g_msg);
}
static void Step(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsgV(k, toast, true, fmt, ap); va_end(ap); }
static void Note(int k, bool toast, const char* fmt, ...) { va_list ap; va_start(ap, fmt); SetMsgV(k, toast, false, fmt, ap); va_end(ap); }

// ============================================================================================
// Reads (callers hold an SEH frame unless the name ends in SEH)
// ============================================================================================
static DWORD ModeIdOf(DWORD sm) { const DWORD m = Rd(sm + 0x1C); return m ? Rd(m + 8) : 0xFFFFFFFF; } // replica of 0x4B6FC0

// via 1 = [h+0x510], 2 = the controller registry; 0 = not found
static DWORD FindCtrl(DWORD h, int* via) {
    *via = 0;
    DWORD c = Rd(h + 0x510);
    if (c && Rd(c) == VT_CTRL_GPIG && Rd(c + 0x18) == h) { *via = 1; return c; }
    if (Rd(kCtrlReg) != VT_CTRL_REG) return 0;
    const DWORD n = Rd(kCtrlReg + 0x10), arr = Rd(kCtrlReg + 0x14);
    if (!arr || n > 256) return 0;
    for (DWORD i = 0; i < n; i++) {
        c = Rd(arr + 4 * i);
        if (c && Rd(c) == VT_CTRL_GPIG && Rd(c + 0x18) == h) { *via = 2; return c; }
    }
    return 0;
}
static DWORD FindRdvFn(DWORD motor) { // replica of 0x40CD30 with the exact class (vtable) instead of the class-info walk
    const DWORD n = Rd(motor + 0x10), arr = Rd(motor + 0x14);
    if (!arr || n > 64) return 0;
    for (DWORD i = 0; i < n; i++) {
        const DWORD e = Rd(arr + 4 * i);
        if (e && Rd(e) == VT_FN_GPIGRDV) return e;
    }
    return 0;
}

struct RCtx {
    int flow; DWORD map, ctrlItem, darwin, item, h, hVt, phys, motor, tasks, task, taskVt, ctrl, ctrlMode, fn, fnMode;
    DWORD it[3], itHVt, itFile; int ctrlVia; bool physOk, death, grounded; float hp, pos[3]; BYTE keep26;
};
static int ReadSEH(RCtx* c, DWORD itemOverride) { // 1 = item found, 0 = none, -1 = exception
    __try {
        memset(c, 0, sizeof(*c));
        c->flow = GameFlowId();
        c->map = Rd(kMapHash);
        c->ctrlItem = Rd(kPlayer);
        c->darwin = Rd(kDarwin);
        c->ctrlMode = c->fnMode = 0xFFFFFFFF;
        c->item = itemOverride ? itemOverride : c->ctrlItem;
        if (!c->item) return 0;
        c->h = Rd(c->item + 0x144);
        c->phys = Rd(c->item + 0x148);
        c->physOk = c->phys && Rd(c->phys) == VT_PHYS;
        for (int k = 0; k < 3; k++) c->pos[k] = F(c->item + 0xE8 + 4 * k);
        c->grounded = c->physOk && (*(const volatile WORD*)(c->phys + 0x0A) & 3) != 0; // as the Move steer 0x4CB380
        if (!c->h) return 1;
        c->hVt = Rd(c->h);
        if (c->hVt != VT_GPIG_H) return 1;
        c->motor = c->h + 0x4C0;
        c->tasks = Rd(c->h + 0x4EC);
        const DWORD iR = Rd(kIdxRdvTask), iD = Rd(kIdxDeathTask);
        if (c->tasks && iR < 256 && iD < 256) {
            c->task = Rd(c->tasks + 4 * iR);
            c->death = Rd(c->tasks + 4 * iD) != 0;
            if (c->task) c->taskVt = Rd(c->task);
        }
        c->hp = F(c->h + 0x5A0 + 4);
        for (int k = 0; k < 3; k++) c->it[k] = Rd(c->h + 0x68C + 4 * k);
        if (c->it[0]) {
            const DWORD ih = Rd(c->it[0] + 0x144);
            c->itHVt = ih ? Rd(ih) : 0;
            c->itFile = Rd(c->it[0] + 0x188);
        }
        c->ctrl = FindCtrl(c->h, &c->ctrlVia);
        if (c->ctrl) c->ctrlMode = ModeIdOf(c->ctrl);
        c->fn = FindRdvFn(c->motor);
        if (c->fn) c->fnMode = ModeIdOf(c->fn);
        c->keep26 = RB(c->h + 0x26D0);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// File list of the manager (read only): the file object with this hash (want = 0) or `want` itself. refs = file+0x0C.
static DWORD FileListFind(DWORD hash, DWORD want, DWORD* refs) {
    *refs = 0;
    const DWORD fm = Rd(kFileMgrPtr);
    if (!fm) return 0;
    const DWORD n = Rd(fm + 0x24), arr = Rd(fm + 0x28);
    if (!arr || n > 100000) return 0;
    for (DWORD i = 0; i < n; i++) {
        const DWORD f = Rd(arr + 4 * i);
        if (!f || Rd(f + 8) != hash || (want && f != want)) continue;
        *refs = Rd(f + 0x0C);
        return f;
    }
    return 0;
}

// Inventory replica of FindItem 0x49D030: six arrays {.., count +0xC, data +0x10} from inv+4 (stride 0x18), entries of
// 0x14 bytes {hash +8, count +0xC, max +0x10}.
static DWORD FindInvItem(DWORD hash) {
    for (int k = 0; k < 6; k++) {
        const DWORD arr = kInv + 4 + k * 0x18;
        const DWORD n = Rd(arr + 0x0C), data = Rd(arr + 0x10);
        if (!data || n > 1000) continue;
        for (DWORD i = 0; i < n; i++)
            if (Rd(data + i * 0x14 + 8) == hash) return data + i * 0x14;
    }
    return 0;
}

// The RDV sphere in the collision shape inputs: GPigRDV Start 0x4AE640(0.366, 0.366, flag 1, 0) and the stock model's
// per-tick call (0x4F46BC) write radius +0x188 = half height +0x18C = (float)(0.366 * k) (k = double [0x6F2708]). The
// offset +0x190..+0x19C is not part of the test: once Stop clears h+0x41C bit 0x100, every handler update rewrites it
// (0x5391B0 -> vt+0x114 0x5440B0 -> 0x4AE6D0: joint 0x0E000070 offset, y + [phys+0x18C], z + 0.02), so it is non-zero
// in every tick after the leave.
static bool ShapeIsRdv(DWORD phys) {
    const float r = (float)((double)F(kShapeConst) * *(const volatile double*)kShapeK);
    return F(phys + 0x188) == r && F(phys + 0x18C) == r;
}

static float WrapPi(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a <= -kPi) a += 2.0f * kPi;
    return a;
}

// Gadget system of Darwin's handler: vt 0x7139FC with gs+4 = his item and a plausible array; 0 = not found.
static DWORD GadgetSystem(DWORD h, DWORD item) {
    const DWORD gs = Rd(h + 0x514);
    if (!gs || Rd(gs) != VT_GS || Rd(gs + 4) != item) return 0;
    const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
    return arr && n >= 1 && n <= 32 ? gs : 0;
}
static DWORD GadMode(DWORD g) { const DWORD m = Rd(g + 0x640); return m ? Rd(m + 8) : 0xFFFFFFFF; } // [[g+0x624+0x1C]+8]
static bool GadActive(DWORD g) { const DWORD id = GadMode(g); return id != kGadOff && id != kGadHide; } // replica of 0x5903E0
// The gadget 0x593640 would pick for this type (the first one), if it belongs to this gadget system / item; 0 = none.
static DWORD GadFind(DWORD gs, DWORD item, DWORD type) {
    const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
    for (DWORD i = 0; i < n && i < 32; i++) {
        const DWORD g = Rd(arr + 4 * i);
        if (!g || Rd(g + 0x604) != type) continue;
        return Rd(g + 0x5FC) == item && Rd(g + 0x600) == gs ? g : 0;
    }
    return 0;
}
// A launcher of the RDV paint (MultiMissile on its joint) switched off through its own Deactivate (vt+0xF0 0x590490).
static bool LauncherOff(DWORD gs, DWORD item, DWORD type, DWORD joint) {
    const DWORD g = GadFind(gs, item, type);
    if (!g || Rd(g) != VT_MULTIMISSILE || Rd(g + 0x620) != joint || Rd(VT_MULTIMISSILE + 0xF0) != kGadDeactivate) return false;
    if (!GadActive(g)) return false;
    ((GadgetVoid_t)kGadDeactivate)((void*)g, 0);
    return true;
}

// ============================================================================================
// Gates
// ============================================================================================
static bool FlowLeavesLevel(int flow) { // Loading, PreLoading, PostGame and the out-of-level flows (Movie 7: see GPRdvFrame)
    switch (flow) {
    case 2: case 0xA: case 0xB: case 1: case 0x10: case 0x11: case 0x16: case 0x17: return true;
    }
    return false;
}

// RDV-specific part of the attach gate; c = the controlled character. NULL = allowed.
static const char* RdvWhy(const RCtx& c, char* buf, size_t cap) {
    if (!c.item) return "no controlled character";
    if (c.ctrlItem != c.darwin) return "playing as Mooch: Darwin only";
    if (c.hVt != VT_GPIG_H) return "the controlled character is not Darwin";
    if (c.map == kMapM06) return "not on m_06 (Mooch level)";
    if (!c.physOk) return "player physics (item+0x148) not found";
    if (!c.tasks) return "player motor tasks not found";
    if (c.task) return "Darwin already has an RDV task";
    if (c.death || !(c.hp > 0.0f)) return "dying or dead";
    if (c.it[0] || c.it[1] || c.it[2]) return "RDV vehicle items exist (h+0x68C..0x694)";
    if (!c.ctrl) return "Darwin's controller not found ([h+0x510] / controller list): refused";
    if (c.ctrlMode != kModeDefault) {
        _snprintf_s(buf, cap, _TRUNCATE, "Darwin's controller is in mode 0x%08X: only in its Default mode 0x6100003B", c.ctrlMode);
        return buf;
    }
    if (!c.fn) return "Darwin's RDV motor function (vt 0x703CE4) not found";
    if (c.fnMode != kFnInactive) {
        _snprintf_s(buf, cap, _TRUNCATE, "Darwin's RDV motor function is in mode 0x%08X (needs Inactive 0x61000000)", c.fnMode);
        return buf;
    }
    if (!Rd(kFileMgrPtr)) return "file manager [0x8FC8BC] missing";
    return NULL;
}

// Full attach gate (UI / MCP / TICK). out = the context read for it.
static const char* AttachWhy(RCtx* out, char* buf, size_t cap) {
    if (!SigsOk()) return g_sigWhy;
    if (const char* w = GPPlayerRdvGate(buf, cap)) return w; // Jump-to gates + no control lock + noclip off + no jump / warp / noclip request
    const int rc = ReadSEH(out, 0);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    return RdvWhy(*out, buf, cap);
}

// Leave gate for the game's own RDV (no session of this file); c = Darwin as the controlled character. NULL = allowed.
static const char* StockWhy(RCtx* c, char* buf, size_t cap) {
    if (const char* w = GPPlayerRdvLeaveGate()) return w; // flow 3, nothing pending, no control lock, no request waiting
    const int rc = ReadSEH(c, 0);
    if (rc != 1) return rc < 0 ? "player unreadable" : "no controlled character";
    if (c->ctrlItem != c->darwin) return "playing as Mooch: Darwin only";
    if (c->hVt != VT_GPIG_H) return "the controlled character is not Darwin";
    if (!c->task) return "not driving the RDV";
    if (c->taskVt != VT_RDV_TASK) {
        _snprintf_s(buf, cap, _TRUNCATE, "the RDV task slot holds vtable 0x%08X, not XMotorTask_RDV 0x006FBE84", c->taskVt);
        return buf;
    }
    if (c->death || !(c->hp > 0.0f)) return "dying or dead: leave after the respawn";
    if (!c->physOk) return "player physics (item+0x148) not found";
    if (!c->fn) return "Darwin's RDV motor function (vt 0x703CE4) not found";
    return NULL;
}
static bool StockPresent() { // main thread: Darwin is in the game's own RDV and no session of this file runs
    if (g_s.state != RS_OFF) return false;
    RCtx c;
    return ReadSEH(&c, 0) == 1 && c.ctrlItem == c.darwin && c.hVt == VT_GPIG_H && c.task && c.taskVt == VT_RDV_TASK;
}

static const char* RequestWhy(int w, char* buf, size_t cap) {
    if (!g_gpActive) return "GPigMAN is not active";
    if (!SigsOk()) return g_sigWhy;
    if (g_req.kind) return "a Drive RDV request is waiting for the next game tick";
    if (w == 2) {
        if (g_s.state == RS_ON || g_s.state == RS_ATTACHING) return NULL;
        if (g_s.state != RS_OFF) return "the RDV is leaving";
        if (g_post.on) return "the helmet, effects and weapons of the last RDV are being put back (a few ticks)";
        RCtx c;
        return StockWhy(&c, buf, cap); // the game's own RDV
    }
    if (g_s.state != RS_OFF) return g_s.state == RS_ON ? "already driving the RDV" : "the RDV is attaching or leaving";
    if (g_post.on) return "the helmet, effects and weapons of the last RDV are being put back (a few ticks)";
    RCtx c;
    return AttachWhy(&c, buf, cap);
}

// ============================================================================================
// Steps (TICK, flow 3; callers hold an SEH frame)
// ============================================================================================
static void Restore26(const RCtx& c) {
    if (!g_s.set26) return;
    g_s.set26 = false;
    if (c.h == g_s.h && RB(g_s.h + 0x26D0) == 1) WB(g_s.h + 0x26D0, g_s.old26);
}

// Session cleared without a live read (Forget, repeated faults): h+0x26D0 is put back by Apply26 in a flow-3 tick.
static void Defer26() {
    if (!g_s.set26) return;
    g_p26.map = g_s.map; g_p26.item = g_s.item; g_p26.h = g_s.h; g_p26.old = g_s.old26; g_p26.mcp = g_s.mcp; g_p26.on = true;
    g_s.set26 = false;
}
static void Apply26() { // TICK, caller holds an SEH frame
    if (!g_p26.on) return;
    const Pend26 p = g_p26;
    memset(&g_p26, 0, sizeof(g_p26));
    // the live chain map / [0x9128DC] -> item -> item+0x144 = h, as at the attach; 1 = the value this file wrote
    if (Rd(kMapHash) != p.map || Rd(kDarwin) != p.item || Rd(p.item + 0x144) != p.h || Rd(p.h) != VT_GPIG_H ||
        RB(p.h + 0x26D0) != 1) {
        GPLog("rdv: back in the RDV after a death: h+0x26D0 of 0x%08X left to the game (Darwin's object or the value changed)", p.h);
        return;
    }
    WB(p.h + 0x26D0, p.old);
    const int src = GPObjLogSource(p.mcp ? 1 : 0);
    GPObjLogLineTag("rdv", "Drive RDV: back in the RDV after a death undone (h+0x26D0 = %u)", (unsigned)p.old);
    GPObjLogSource(src);
}

// The heading the stock model reads (fn+0x98..+0xA4, 0x4CC1AF): unit vector of psi in the item yaw convention.
static void WriteHeading(DWORD fn, float psi) {
    WF(fn + 0x98, sinf(psi));
    WF(fn + 0x9C, 0.0f);
    WF(fn + 0xA0, cosf(psi));
    WF(fn + 0xA4, 0.0f);
}
// The motor function's heading from before the attach goes back once the RDV slot is empty (it persists between drives:
// only the constructor 0x4C9DC0 zeroes it).
static void RestoreHead(const RCtx& c) {
    if (!g_s.headSaved) return;
    g_s.headSaved = false;
    if (!g_s.fn || c.h != g_s.h || Rd(g_s.fn) != VT_FN_GPIGRDV || Rd(g_s.fn + 0x18) != g_s.h) return;
    for (int k = 0; k < 4; k++) WF(g_s.fn + 0x98 + 4 * k, g_s.fnHead[k]);
}

// A task the engine created (the respawn 0x546941 builds a fresh one: +0x30 / +0x58 = 0) gets the attach writes: the
// re-sync request, the crawl speed, the heading of the item's yaw (task byte +0x58 stays 0: the stock model).
static void Adopt(const RCtx& c) {
    g_s.task = c.task;
    WB(c.task + 0x30, 1);
    WF(c.task + 0x40, kCrawl);
    WF(c.task + 0x44, kCrawl);
    g_s.psi = WrapPi(F(c.item + 0xCC));
    g_s.resyncTicks = 0;
    g_s.turnRate = 0.0f;
    if (c.fn == g_s.fn && Rd(c.fn) == VT_FN_GPIGRDV && Rd(c.fn + 0x18) == c.h) WriteHeading(c.fn, g_s.psi);
}

// Sideways steering filter (header "Drive model"). The slot holds Hook_RdvModeUpd from the first armed tick of a drive
// to the first tick after it (GPRdvTick); g_sideFrames counts the filtered controller updates of that time.
static bool g_sideSlot = false;
static DWORD g_sideFrames = 0;

static bool SwapDword(DWORD addr, DWORD expect, DWORD val) { // only if the slot holds `expect`
    DWORD old;
    if (!VirtualProtect((void*)addr, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    const LONG prev = InterlockedCompareExchange((volatile LONG*)addr, (LONG)val, (LONG)expect);
    VirtualProtect((void*)addr, 4, old, &old);
    return (DWORD)prev == expect;
}

// After the stock Update of an RDV controller mode: the stick vector task+0x4C..+0x54 of the session's task without its
// part sideways to the heading the stock model reads (fn+0x98..+0xA0, the unit vector of WriteHeading). Only for the
// current RDV mode of the controller DriveInput saw in this frame's tick, the task in Darwin's RDV slot (stock model, no
// rail) and the motor function in Move; once per arming (an update of another controller leaves the arming alone).
static void SideFilterSEH(DWORD mode) {
    __try {
        const DWORD ctrl = g_s.sideCtrl, h = g_s.h, task = g_s.task, fn = g_s.fn;
        if (!ctrl || Rd(mode + 4) != ctrl) return; // another controller's RDV mode
        g_s.sideArm = false;
        if (g_s.state != RS_ON && g_s.state != RS_ATTACHING) return;
        if (!h || !task || !fn) return;
        if (Rd(mode) != VT_RDV_MODE || Rd(mode + 8) != kModeRdv) return;
        if (Rd(ctrl) != VT_CTRL_GPIG || Rd(ctrl + 0x18) != h || Rd(ctrl + 0x1C) != mode) return; // left for Default: skip
        const DWORD tasks = Rd(h + 0x4EC), iR = Rd(kIdxRdvTask);
        if (!tasks || iR >= 256 || Rd(tasks + 4 * iR) != task || Rd(task) != VT_RDV_TASK) return;
        if (RB(task + 0x58) != 0 || RB(task + 0x3C) != 0) return; // Steer model or on a rail
        if (Rd(fn) != VT_FN_GPIGRDV || Rd(fn + 0x18) != h || ModeIdOf(fn) != kFnMove) return;
        const float hx = F(fn + 0x98), hy = F(fn + 0x9C), hz = F(fn + 0xA0), hh = hx * hx + hy * hy + hz * hz;
        // the model's sideways part s - h (s . h) (0x4CC467) is 0 for s = h (s . h) when |h| = 1, else only for s = 0
        const bool unit = fabsf(hh - 1.0f) < 0.01f; // false for NaN as well
        const float d = unit ? F(task + 0x4C) * hx + F(task + 0x50) * hy + F(task + 0x54) * hz : 0.0f;
        const bool ok = unit && d == d;
        WF(task + 0x4C, ok ? hx * d : 0.0f);
        WF(task + 0x50, ok ? hy * d : 0.0f);
        WF(task + 0x54, ok ? hz * d : 0.0f);
        g_sideFrames++;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// RDV controller mode slot 3 (0x718138) while the filter is set: the stock Update (the stick into task+0x4C..+0x54 at
// 0x5BE0FB, paint, camera; Default when the RDV slot is empty), then the filter in a frame DriveInput armed.
static void __fastcall Hook_RdvModeUpd(DWORD mode, DWORD edx) {
    ((ModeUpd_t)kOrigRdvUpd)(mode, edx);
    if (g_s.sideArm && GetCurrentThreadId() == g_mainTid) SideFilterSEH(mode);
}

// TICK (the controller updates of this frame run after it). false = the slot does not hold the stock Update (another
// hook): no filter for this session.
static bool SideSlotOn() {
    if (g_sideSlot) return true;
    if (g_s.sideRefused) return false;
    if (Rd(kSlotRdvUpd) != kOrigRdvUpd || !SwapDword(kSlotRdvUpd, kOrigRdvUpd, (DWORD)&Hook_RdvModeUpd)) {
        g_s.sideRefused = true;
        GPLog("rdv: sideways steering filter NOT set (slot 0x%08X = 0x%08X): turning in place keeps the stock sideways steering",
              kSlotRdvUpd, Rd(kSlotRdvUpd));
        return false;
    }
    g_sideSlot = true;
    g_sideFrames = 0;
    GPLog("rdv: sideways steering filter set (RDV controller mode slot 0x%08X -> stock Update 0x%08X + filter)", kSlotRdvUpd, kOrigRdvUpd);
    return true;
}
static void SideSlotOff() { // TICK, no drive on
    if (!g_sideSlot) return;
    g_sideSlot = false;
    const bool ok = SwapDword(kSlotRdvUpd, (DWORD)&Hook_RdvModeUpd, kOrigRdvUpd);
    GPLog("rdv: sideways steering filter %s (%u filtered frames)", ok ? "removed" : "slot changed by another hook: left as it is",
          (unsigned)g_sideFrames);
}

// Drive input, every tick of a drive while the stock model runs (header "Drive model"): A / D turn psi (W held: kTurnDeg
// at once; no W: the rate eases toward kTurnIdleDeg by kTurnIdleAccel both ways), W sets the throttle, the sideways state
// of the Move mode is zeroed, and without W the sideways steering filter is armed for this frame's controller update.
// The engine reads all of it in this frame's controller and item updates.
static void DriveInput(const RCtx& c) {
    g_s.sideArm = false; // armed again at the end, for this tick only
    if (g_s.stock || !c.task || c.task != g_s.task || c.taskVt != VT_RDV_TASK || !c.fn || c.fn != g_s.fn || c.fnMode != kFnMove) return;
    if (Rd(c.fn) != VT_FN_GPIGRDV || Rd(c.fn + 0x18) != c.h) return;
    if (RB(c.task + 0x58) != 0 || RB(c.task + 0x3C) != 0) return; // Steer model or on a rail: the engine drives
    float dt = F(kTimeScale) * F(kFrameDt);
    if (!(dt > 0.0f)) return;
    if (dt > 0.1f) dt = 0.1f;
    float x = 0.0f, y = 0.0f;
    const DWORD pad = Rd(kPadObj), wnd = Rd(kGameWnd);
    if (pad && Rd(kCtrlLock) == 0) { // as the RDV controller 0x5BDD31: no input while the game holds the controls
        const DWORD idx = wnd ? Rd(wnd + 0x674) & 0xFF : 0;
        x = GameGetAxis((void*)pad, 0, idx, 0, 1);
        y = GameGetAxis((void*)pad, 0, idx, 1, 1);
        if (!(x == x)) x = 0.0f;
        if (!(y == y)) y = 0.0f;
    }
    const float turn = kSignX * x, thr = kSignY * y;
    const float yaw = F(c.item + 0xCC);
    if (yaw == yaw && fabsf(WrapPi(yaw - g_s.psi)) > kResyncDeg * kPi / 180.0f) {
        if (++g_s.resyncTicks >= kResyncTicks) { // a collision turned the body
            g_s.psi = WrapPi(yaw);
            g_s.resyncTicks = 0;
            g_s.turnRate = 0.0f;
        }
    } else {
        g_s.resyncTicks = 0;
    }
    const float t = turn > kAxisDead || turn < -kAxisDead ? (turn > 1.0f ? 1.0f : turn < -1.0f ? -1.0f : turn) : 0.0f;
    if (thr > kAxisDead) {
        g_s.turnRate = t * kTurnDeg; // W held: the full rate at once (the ease starts from it when W is released)
    } else {
        const float target = t * kTurnIdleDeg, step = kTurnIdleAccel * dt;
        if (g_s.turnRate < target) g_s.turnRate = g_s.turnRate + step < target ? g_s.turnRate + step : target;
        else if (g_s.turnRate > target) g_s.turnRate = g_s.turnRate - step > target ? g_s.turnRate - step : target;
    }
    if (g_s.turnRate != 0.0f) g_s.psi = WrapPi(g_s.psi + g_s.turnRate * (kPi / 180.0f) * dt);
    WriteHeading(c.fn, g_s.psi);
    const float s = thr > kAxisDead ? kCruise * (thr < 1.0f ? thr : 1.0f) : kCrawl; // never negative: S = crawl (brake)
    WF(c.task + 0x40, s);
    WF(c.task + 0x44, s);
    const DWORD m = Rd(c.fn + 0x1C); // current mode object: XRDVMode_Move, back pointer fn, id 0x61000001
    if (m && Rd(m) == VT_RDV_MOVE && Rd(m + 4) == c.fn && Rd(m + 8) == kFnMove)
        for (int k = 0; k < 4; k++) WF(m + 0x40 + 4 * k, 0.0f);
    // W not held: this frame's controller update drops the stick's sideways part (with W the stick stays as it is)
    if (thr <= kAxisDead && c.ctrl && SideSlotOn()) {
        g_s.sideCtrl = c.ctrl;
        g_s.sideArm = true;
    }
}

// GPigRDV Stop 0x4F3880 in the same tick, right after the task delete (header: why the engine's own call comes late).
// Stop detaches the three items from [h+4] (0x46EA70), flags them for deletion (+0x10 |= 0x10) and zeroes
// h+0x68C..+0x694. Only with the RDV slot empty: vt[11] 0x4F3960 dereferences the item slots while the task exists.
// Returns the log text.
static const char* StopNow(const RCtx& c) {
    if (!c.it[0] && !c.it[1] && !c.it[2]) return "no vehicle items to detach";
    const DWORD iR = Rd(kIdxRdvTask);
    if (!c.tasks || iR >= 256 || Rd(c.tasks + 4 * iR)) return "the RDV slot is not empty: the vehicle is left to the engine";
    if (!c.fn || Rd(c.fn) != VT_FN_GPIGRDV || Rd(c.fn + 0x18) != c.h || Rd(c.h + 4) != c.item ||
        Rd(VT_FN_GPIGRDV + 0x34) != 0x004F3880)
        return "RDV motor function not as expected: the vehicle is left to the engine";
    GameRdvStop((void*)c.fn, 0);
    return "vehicle detached (Stop 0x4F3880)";
}

static const char* Who() { return g_s.stock ? "Leave RDV" : "Drive RDV"; } // log prefix of the session

static void StartDetach(const RCtx& c, const char* why, int kind = RM_INFO, bool toast = false) {
    if (c.task) GameTaskDelete((void*)g_s.motor, 0); // 0x43ECC0: vt[0](1) + slot = 0 (the stock helper of TeleportTo)
    const char* stop = StopNow(c);
    Restore26(c);
    const DWORD iR = Rd(kIdxRdvTask);
    if (c.tasks && iR < 256 && !Rd(c.tasks + 4 * iR)) RestoreHead(c); // RDV slot empty: nothing reads the heading
    g_s.state = RS_DETACHING;
    g_s.ticks = 0;
    g_s.fallbackDone = false;
    g_s.turnRate = 0.0f;
    g_s.sideArm = false;
    Step(kind, toast, "%s: RDV task deleted (%s), %s; waiting for the game", Who(), why, stop);
}

// Fall net reference = this tick's sphere centre (attach, a task the game recreated).
static void NetReset(const RCtx& c) {
    for (int k = 0; k < 3; k++) g_s.ground[k] = c.pos[k];
    g_s.prevY = c.pos[1];
    g_s.airT = 0.0f;
    g_s.fastTicks = 0;
    g_s.probeTicks = 0;
}

// Through the floor: well under the last grounded sphere centre, and the floor query at this x / z finds the floor the
// sphere left (0.183 under that centre) above it. Driving off a ledge finds no floor at that height. *fy = that floor.
static bool ThroughFloor(const RCtx& c, float* fy) {
    if (++g_s.probeTicks < kThroughEvery) return false;
    g_s.probeTicks = 0;
    if (!(c.pos[1] < g_s.ground[1] - kThroughBelow) || !GPFeatureOk(GF_JUMPTO)) return false; // JT_FloorQ* signatures
    const float r = (float)((double)F(kShapeConst) * *(const volatile double*)kShapeK);
    float y = 0.0f;
    if (!GPFloorProbe(c.pos[0], g_s.ground[1] + kProbeUp, c.pos[2], kProbeDepth, &y)) return false;
    if (fabsf(y - (g_s.ground[1] - r)) > kThroughTol) return false;
    *fy = y;
    return true;
}

// Fall / death net (attaching and on; caller holds an SEH frame). true = the RDV task was deleted in this tick.
static bool NetTick(const RCtx& c) {
    char wb[160];
    if (c.death || c.fnMode == kFnDeath) {
        if (g_s.keep) { // the respawn reset 0x546941 recreates the task: the stock RDV level path
            if (!g_s.deathSeen) {
                g_s.deathSeen = true;
                Step(RM_WARN, false, "Drive RDV: Darwin is dying; back in the RDV after a death is on, so the respawn recreates the RDV");
            }
            return false;
        }
        if (!c.task) return false;
        _snprintf_s(wb, sizeof(wb), _TRUNCATE, "net: Darwin is dying (%s)", c.death ? "Death task" : "RDV Death mode 0x61000037");
        StartDetach(c, wb, RM_WARN, true);
        return true;
    }
    if (!c.task || !c.physOk) return false;
    const float y = c.pos[1], dt = F(kTimeScale) * F(kFrameDt);
    if (c.grounded) {
        NetReset(c);
        return false;
    }
    if (dt > 0.0f && dt < 1.0f) {
        g_s.airT += dt;
        g_s.fastTicks = (g_s.prevY - y) / dt > kNetSpeed ? g_s.fastTicks + 1 : 0;
    }
    g_s.prevY = y;
    const float drop = g_s.ground[1] - y;
    float floorY = 0.0f;
    if (drop > kNetDrop)
        _snprintf_s(wb, sizeof(wb), _TRUNCATE, "net: %.2f below the last floor contact y %.2f", drop, g_s.ground[1]);
    else if (g_s.fastTicks >= kNetFastTicks)
        _snprintf_s(wb, sizeof(wb), _TRUNCATE, "net: sinking faster than %.0f units/s for %d ticks at y %.2f", kNetSpeed, g_s.fastTicks, y);
    else if (g_s.airT > kNetAir)
        _snprintf_s(wb, sizeof(wb), _TRUNCATE, "net: airborne for %.1f s at y %.2f", g_s.airT, y);
    else if (ThroughFloor(c, &floorY))
        _snprintf_s(wb, sizeof(wb), _TRUNCATE, "net: through the floor at y %.2f (the floor it left is at y %.2f)", y, floorY);
    else
        return false;
    g_s.putBack = true;
    StartDetach(c, wb, RM_WARN, true);
    return true;
}

// Session over without engine calls (level change, the character object went away): the engine frees the RDV with the
// level; the file reference is released and h+0x26D0 put back (Apply26) in a later flow-3 tick.
static void Forget(const char* why) {
    const int was = g_s.state;
    const char* who = Who();
    const int src = GPObjLogSource(g_s.mcp ? 1 : 0); // the line carries the source of the session's request
    Defer26();
    memset(&g_s, 0, sizeof(g_s));
    if (g_f.file) g_f.orphan = true;
    if (was != RS_OFF) Step(RM_WARN, false, "%s ended: %s (the game frees the RDV with the level)", who, why);
    GPObjLogSource(src);
}

// ============================================================================================
// After a drive: effects and head gadget (TICK, flow 3; callers hold an SEH frame)
// ============================================================================================
// Head gadget snapshot at the attach: the type of the active gadget on the head joint and on joint 0x0E000070. A head
// launcher or an empty head (an RDV drive before, in this level) counts as the builder's Goggle; a 0x5000000E launcher
// as none.
static void GadSnapshot(DWORD h, DWORD item) {
    g_s.gadSnap = false;
    g_s.headType = kGadGoggle;
    g_s.j70Type = 0;
    const DWORD gs = GadgetSystem(h, item);
    if (!gs) return;
    DWORD head = 0, j70 = 0;
    const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
    for (DWORD i = 0; i < n; i++) {
        const DWORD g = Rd(arr + 4 * i);
        if (!g || Rd(g + 0x5FC) != item || Rd(g + 0x600) != gs || !GadActive(g)) continue;
        const DWORD joint = Rd(g + 0x620), type = Rd(g + 0x604);
        if (joint == kJointHead && !head) head = type;
        if (joint == kJoint70 && !j70) j70 = type;
    }
    g_s.headType = head && head != kGadHeadLauncher ? head : kGadGoggle;
    g_s.j70Type = j70 == kGadLauncher70 ? 0 : j70;
    g_s.gadSnap = true;
}

// The five effect slots of the RDV motor function, deleted the engine's way (header "Effects"). Only while the function
// is Inactive: every other mode update runs the smoke helper 0x4CA680 again. Text = what happened.
static void FxCleanup(DWORD fn, DWORD item, char* out, size_t cap) {
    int done = 0, kept = 0;
    char kb[64] = "";
    const DWORD hs = Rd(fn + 0x38);
    if (hs) {
        const DWORD it = Rd(hs + 4);
        if (Rd(hs) == VT_SCRIPT_H && it && Rd(it) == VT_XITEM && Rd(it + 0x144) == hs) {
            *(volatile WORD*)(it + 0x10) |= 0x10; // 0x4CA89A
            WD(fn + 0x38, 0);
            done++;
        } else {
            kept++;
            _snprintf_s(kb, sizeof(kb), _TRUNCATE, "; smoke slot 0x%08X not as expected (vt 0x%08X), left", hs, Rd(hs));
        }
    }
    static const DWORD kSlots[4] = {0x3C, 0x40, 0x44, 0x48};
    for (int k = 0; k < 4; k++) {
        const DWORD a = Rd(fn + kSlots[k]);
        if (!a) continue;
        if (Rd(a) != VT_ANIM_SCRIPT || Rd(a + 0x0C) != item) { kept++; continue; }
        if (kSlots[k] == 0x48) *(volatile WORD*)(a + 0x10) = 0x10; // Death exit 0x4CDCE1
        else *(volatile WORD*)(a + 0x10) |= 0x10;                   // 0x4CBC63 / 0x4CBDBA / 0x4C9C24
        WD(fn + kSlots[k], 0);
        done++;
    }
    if (!done && !kept) _snprintf_s(out, cap, _TRUNCATE, "no effects left");
    else _snprintf_s(out, cap, _TRUNCATE, "%d effect%s deleted%s%s", done, done == 1 ? "" : "s", kept ? ", some left (not as expected)" : "", kb);
}

// Goggle scanner state settled (header "Scanner overlay"): an active Goggle outside its scanner mode with +0x65C != 0
// gets the engine's request-drop branch (0x591620, +0x65C = 0). Text = what happened ("" = nothing to do).
static void GogSettle(DWORD gog, char* out, size_t cap) {
    out[0] = 0;
    if (!gog || Rd(gog) != VT_GOGGLE || !GadActive(gog) || GadMode(gog) == kGadScan) return;
    const DWORD v = Rd(gog + 0x65C);
    if (!v) return;
    ((GadgetVoid_t)kGogScanOff)((void*)gog, 0);
    WD(gog + 0x65C, 0);
    _snprintf_s(out, cap, _TRUNCATE, ", Goggle scanner state +0x65C %u -> 0 (0x591620)", v);
}

// Head gadget back (header "Head gadget"): the snapshot's head gadget through 0x593640 (SetCurrent switches the head
// launcher off), launcher 0x5000000E off, the Goggle's scanner state settled, the Saberlizer selected again when it is
// active. false = no gadget system.
static bool GadRestore(DWORD h, DWORD item, DWORD headType, DWORD j70Type, bool* chip, char* out, size_t cap) {
    *chip = false;
    const DWORD gs = GadgetSystem(h, item);
    if (!gs) { _snprintf_s(out, cap, _TRUNCATE, "gadget system [h+0x514] not found"); return false; }
    char a[48] = "", b[48] = "", d[48] = "", s[64] = "";
    const DWORD head = GadFind(gs, item, headType);
    const bool headOk = head && Rd(head + 0x620) == kJointHead && (headType != kGadGoggle || Rd(head) == VT_GOGGLE);
    if (!headOk) _snprintf_s(a, sizeof(a), _TRUNCATE, "head gadget 0x%08X not found", headType);
    else if (GadActive(head)) _snprintf_s(a, sizeof(a), _TRUNCATE, "head gadget 0x%08X already on", headType);
    else {
        const DWORD g = GameGadgetSel((void*)gs, 0, headType);
        _snprintf_s(a, sizeof(a), _TRUNCATE, "head gadget 0x%08X %s", headType, g == head ? "selected" : "not selected");
    }
    if (LauncherOff(gs, item, kGadHeadLauncher, kJointHead)) strcpy_s(b, sizeof(b), ", head launcher off");
    if (j70Type && j70Type != kGadLauncher70 && GadFind(gs, item, j70Type)) {
        GameGadgetSel((void*)gs, 0, j70Type);
        _snprintf_s(d, sizeof(d), _TRUNCATE, ", 0x%08X selected again", j70Type);
    } else if (LauncherOff(gs, item, kGadLauncher70, kJoint70)) {
        strcpy_s(d, sizeof(d), ", launcher 0x5000000E off");
    }
    if (headOk) GogSettle(head, s, sizeof(s)); // before the Saberlizer's request (header "Scanner overlay")
    const DWORD chipG = GadFind(gs, item, kGadChip);
    const char* e = "";
    if (chipG && Rd(chipG) == VT_CHIP && GadActive(chipG) && headOk && GadActive(head) && Rd(head) == VT_GOGGLE) {
        GameGadgetSel((void*)gs, 0, kGadChip); // Deactivate 0x5A0100 + Activate 0x5A00C0: Goggle+0x660 = 2
        *chip = true;
        e = ", Saberlizer selected again (scanner overlay)";
    }
    _snprintf_s(out, cap, _TRUNCATE, "%s%s%s%s%s", a, b, d, s, e);
    return true;
}

// Check after the restore: the Goggle on with its item, both launchers hiding or off without items, the Goggle's
// scanner state settled, with the Saberlizer the scanner overlay on (scanner mode 1, Goggle+0x65C = 2). NULL = all hold,
// else the first part that does not; *wait = only the overlay is missing and its request waits for the Goggle's scanner
// mode (+0x660 = 2, +0x65C = 0: applied once the Goggle's show ends).
static bool LauncherDown(DWORD g) { const DWORD m = GadMode(g); return m == kGadHide || (m == kGadOff && !Rd(g + 4)); }
static const char* GadCheck(DWORD h, DWORD item, DWORD headType, bool chip, bool* wait, char* buf, size_t cap) {
    *wait = false;
    const DWORD gs = GadgetSystem(h, item);
    if (!gs) return "gadget system [h+0x514] not found";
    const DWORD head = GadFind(gs, item, headType);
    if (!head) return "head gadget not found";
    const DWORD m = GadMode(head);
    if (headType == kGadGoggle) {
        if (m != kGadShow && m != kGadOn && m != kGadScan) {
            _snprintf_s(buf, cap, _TRUNCATE, "Goggle in mode 0x%08X", m);
            return buf;
        }
        const DWORD it = Rd(head + 4);
        if (!it || Rd(it) != VT_XITEM || Rd(it + 0x20) != Rd(head + 0x608)) return "Goggle item (helmet) missing";
    } else if (!GadActive(head)) {
        return "head gadget not on";
    }
    const DWORD l16 = GadFind(gs, item, kGadHeadLauncher), l0e = GadFind(gs, item, kGadLauncher70);
    if (l16 && !LauncherDown(l16)) return "head launcher 0x50000016 on (or off with its item)";
    if (l0e && !LauncherDown(l0e)) return "launcher 0x5000000E on (or off with its item)";
    if (headType != kGadGoggle) return NULL;
    const DWORD req = Rd(head + 0x660), applied = Rd(head + 0x65C);
    if (m != kGadScan && applied != 0) { // outside 0x61000082 the engine leaves +0x65C = 0 (0x5917CF before 0x5918BC)
        _snprintf_s(buf, cap, _TRUNCATE, "Goggle scanner state +0x65C = %u outside its scanner mode (request %u)", applied, req);
        return buf;
    }
    const DWORD chipG = chip ? GadFind(gs, item, kGadChip) : 0;
    if (!chipG || !GadActive(chipG)) return NULL; // no Saberlizer selected again, or the player put it away meanwhile
    const DWORD scan = Rd(kScanMgr + 0x1C);
    if (applied == 2 && scan == 1) return NULL;
    if (req == 2 && applied == 0) *wait = true;
    _snprintf_s(buf, cap, _TRUNCATE, "Saberlizer overlay off (scanner mode %u, Goggle request %u / applied %u, mode 0x%08X)", scan, req,
                applied, m);
    return buf;
}

// ============================================================================================
// After a drive: weapon slots (header "Weapon slots"; TICK, flow 3; callers hold an SEH frame)
// ============================================================================================
// Inventory weapon hash -> gadget type: replica of 0x543400 (its jump table is part of RDV_W_InvToGad).
static DWORD InvToGadget(DWORD hash) {
    switch (hash) {
    case kInvPlasma: return kGadPlasma; // Plasma Gun
    case 0x40050005: return 0x50000006; // Magnetic Grapple
    case 0x40050007: return 0x50000003; // Saberlizer
    case 0x40050008: return 0x50000010; // NanoHacker
    case 0x40050009: return 0x50000011; // Freeze Gun
    case 0x4005000A: return 0x5000000A; // Flame Thrower
    case 0x4005000B: return 0x50000012; // Shot Bolter
    case 0x4005000C: return 0x50000013; // Cluster Rifle
    }
    return kGadTaser; // every other hash: the unarmed hand gadget
}
// The inventory hashes InvToGadget maps to a gadget type of their own (one gadget each from the builder 0x542270)
static const DWORD kWeaponHashes[] = {kInvPlasma, 0x40050005, 0x40050007, 0x40050008, 0x40050009, 0x4005000A, 0x4005000B, 0x4005000C};
static const int kWeaponN = (int)(sizeof(kWeaponHashes) / sizeof(kWeaponHashes[0]));
static bool IsWeaponHash(DWORD hash) { return hash != 0xFFFFFFFF && hash != kInvNoWeapon; } // replica of 0x5433E0
static const char* WeaponName(DWORD hash) { // msc_text names of the weapons; NULL = other
    switch (hash) {
    case 0x40050002: return "Plasma Gun";
    case 0x40050005: return "Magnetic Grapple";
    case 0x40050007: return "Saberlizer";
    case 0x40050008: return "NanoHacker";
    case 0x40050009: return "Freeze Gun";
    case 0x4005000A: return "Flame Thrower";
    case 0x4005000B: return "Shot Bolter";
    case 0x4005000C: return "Cluster Rifle";
    }
    return NULL;
}
// The first gadget of the type in gs, whoever owns it: replica of FindByType 0x593310 (the HUD's and the draw path's
// lookup). 0 = none.
static DWORD GadByType(DWORD gs, DWORD type) {
    const DWORD n = Rd(gs + 0x14), arr = Rd(gs + 0x18);
    for (DWORD i = 0; i < n && i < 32; i++) {
        const DWORD g = Rd(arr + 4 * i);
        if (g && Rd(g + 0x604) == type) return g;
    }
    return 0;
}
// XHudViewGadgets in the HUD view manager (the engine's lookup 0x40CCF0 walks the same array by class); 0 = not found.
static DWORD HudGadgetsView() {
    if (Rd(kViewMgr) != VT_VIEWMGR) return 0;
    const DWORD n = Rd(kViewMgr + 0x10), arr = Rd(kViewMgr + 0x14);
    if (!arr || n < 1 || n > 256) return 0;
    for (DWORD i = 0; i < n; i++) {
        const DWORD v = Rd(arr + 4 * i);
        if (v && Rd(v) == VT_HUDGADGETS) return v;
    }
    return 0;
}

// Weapon census. Missing = an owned weapon (inventory count > 0, in a slot or not) whose gadget type (InvToGadget) gs
// has no gadget of: walked over kWeaponHashes, in m[]. Slot rows (log text only): the three slots, plus the selected slot
// weapon (+0x80) when no slot holds it, each with its gadget type, the gadget FindByType returns and the inventory count;
// no rows when the HUD slot view is not found (view = 0). drawn = h+0x26E0, hand = the type of the first active gadget on
// the hand joint (0 = none).
struct WSlot { DWORD hash, type, g; int owned; bool sel; };
struct WMiss { DWORD hash, type; int owned; };
struct WCensus { DWORD gs, view, drawn, hand, other; int nGad, n, nMissing; bool plasma; WSlot s[4]; WMiss m[kWeaponN]; };
static bool WCensusRead(const RCtx& c, WCensus* w) { // false = gs not found
    memset(w, 0, sizeof(*w));
    w->gs = GadgetSystem(c.h, c.item);
    if (!w->gs) return false;
    const DWORD n = Rd(w->gs + 0x14), arr = Rd(w->gs + 0x18);
    w->nGad = (int)n;
    w->drawn = Rd(c.h + 0x26E0);
    for (DWORD i = 0; i < n && i < 32 && !w->hand; i++) {
        const DWORD g = Rd(arr + 4 * i);
        if (g && Rd(g + 0x620) == kJointHand && GadActive(g)) w->hand = Rd(g + 0x604);
    }
    for (int k = 0; k < kWeaponN; k++) {
        const DWORD hash = kWeaponHashes[k], type = InvToGadget(hash);
        const DWORD e = FindInvItem(hash);
        const int owned = e ? (int)Rd(e + 0x0C) : 0;
        if (owned <= 0 || GadByType(w->gs, type)) continue;
        WMiss& m = w->m[w->nMissing++];
        m.hash = hash;
        m.type = type;
        m.owned = owned;
        if (type == kGadPlasma) w->plasma = true;
        else if (!w->other) w->other = type;
    }
    w->view = HudGadgetsView();
    if (!w->view) return true;
    const DWORD sel = Rd(w->view + 0x80);
    bool selSeen = false;
    for (int k = 0; k < 4; k++) {
        DWORD hash = sel;
        if (k < 3) hash = Rd(w->view + 0x44 + 4 * k);
        else if (selSeen || !IsWeaponHash(sel)) break;
        WSlot& s = w->s[w->n++];
        s.hash = hash;
        if (!IsWeaponHash(hash)) continue;
        s.sel = hash == sel;
        if (s.sel) selSeen = true;
        s.type = InvToGadget(hash);
        s.g = GadByType(w->gs, s.type);
        const DWORD e = FindInvItem(hash);
        s.owned = e ? (int)Rd(e + 0x0C) : 0;
    }
    return true;
}
// The census text of one Action log line: that line keeps 199 characters, less the "[MCP] " source prefix (6) and
// "Leave RDV: weapon slots: " (25), so the text is cut at kCensusLen characters. Order: gadget count, missing weapons
// outside the slot rows ("(no slot)", or without a suffix when the slot view is not found), slot rows (* = the selected
// slot; "sel" = the selected weapon outside the slots), drawn / hand; a cut drops the end first. Example: "12 gadgets;
// 1* Plasma Gun: no gadget 0x50000001 (owned 1); 2 Saberlizer ok; 3 Cluster Rifle ok; drawn 0x40050001, hand 0x50000000".
static const int kCensusLen = 199 - 6 - 25;
static void WCensusText(const WCensus& w, char* out, size_t cap) {
    char b[400] = "";
    for (int k = 0; k < w.nMissing; k++) {
        const WMiss& m = w.m[k];
        bool inRow = false;
        for (int r = 0; r < w.n; r++) inRow = inRow || w.s[r].hash == m.hash;
        if (inRow) continue;
        char one[96];
        _snprintf_s(one, sizeof(one), _TRUNCATE, "; %s%s: no gadget 0x%08X (owned %d)", WeaponName(m.hash), w.view ? " (no slot)" : "",
                    m.type, m.owned);
        strncat_s(b, sizeof(b), one, _TRUNCATE);
    }
    if (!w.view) strncat_s(b, sizeof(b), "; HUD slot view (vt 0x7194A4) not found", _TRUNCATE);
    for (int k = 0; k < w.n; k++) {
        const WSlot& s = w.s[k];
        char idx[8], nm[16], st[64];
        if (k < 3) _snprintf_s(idx, sizeof(idx), _TRUNCATE, "%d%s", k + 1, s.sel ? "*" : "");
        else strcpy_s(idx, sizeof(idx), "sel");
        const char* name = WeaponName(s.hash);
        if (!name) { _snprintf_s(nm, sizeof(nm), _TRUNCATE, "0x%08X", s.hash); name = nm; }
        if (s.hash == 0xFFFFFFFF) strcpy_s(st, sizeof(st), "empty");
        else if (!IsWeaponHash(s.hash) || s.g || s.type == kGadTaser) _snprintf_s(st, sizeof(st), _TRUNCATE, "%s ok", name);
        else if (s.owned <= 0) _snprintf_s(st, sizeof(st), _TRUNCATE, "%s not owned", name);
        else _snprintf_s(st, sizeof(st), _TRUNCATE, "%s: no gadget 0x%08X (owned %d)", name, s.type, s.owned);
        char one[80];
        _snprintf_s(one, sizeof(one), _TRUNCATE, "; %s %s", idx, st);
        strncat_s(b, sizeof(b), one, _TRUNCATE);
    }
    char full[480];
    _snprintf_s(full, sizeof(full), _TRUNCATE, "%d gadgets%s; drawn 0x%08X, hand 0x%08X", w.nGad, b, w.drawn, w.hand);
    const size_t keep = cap - 1 < (size_t)kCensusLen ? cap - 1 : (size_t)kCensusLen;
    _snprintf_s(out, cap, _TRUNCATE, "%.*s", (int)keep, full);
}

// Gates of the re-creation beyond the census (controller Default is the caller's). NULL = allowed; *wnd = [0x912784].
static const char* PlasmaWhy(const RCtx& c, const WCensus& w, DWORD* wnd) {
    if (g_wm.map == c.map && g_wm.item == c.item) return "re-created once on this level already";
    if (w.nGad >= 32) return "gadget system full";
    *wnd = Rd(kGameWnd);
    if (!*wnd) return "tuning block [0x912784] missing";
    DWORD refs = 0;
    const DWORD f = FileListFind(kFileWeapons, 0, &refs); // the gun's models (Show 0x590690 -> CreateItemFromFile)
    if (!f || refs < 1 || Rd(f) != VT_FILEREF || !(GameFileLoaded((void*)f, 0) & 0xFF)) return "file 0x01060033 (the gun's models) not loaded";
    return NULL;
}
// The builder's block 0x54240D for the Plasma Gun gadget, call by call with its constants (RDV_W_BuildPlas): projectile
// template, XItemHandler_WeaponMissile on it, type / model / file, aim mode 2, projectile speed [wnd+0xC70], the
// builder's field writes, gs Add (owner, its modes, Inactive), ammo hash. Returns the gadget; 0 = an allocation failed
// (text in err).
static DWORD PlasmaMake(DWORD gs, DWORD wnd, DWORD* tpl, char* err, size_t cap) {
    *tpl = 0;
    void* t = GameAlloc(kSzTpl, 0);
    if (!t) { _snprintf_s(err, cap, _TRUNCATE, "template allocation (0x%X bytes) failed", kSzTpl); return 0; }
    GameTplCtor(t, 0, 0.0f, 1, F(kTplC));
    GameTplInit(t, 0, kTplPlasma, kTplModel, kFileWeapons);
    void* g = GameAlloc(kSzMissile, 0);
    if (!g) { _snprintf_s(err, cap, _TRUNCATE, "gadget allocation (0x%X bytes) failed, template 0x%08X left", kSzMissile, (DWORD)t); return 0; }
    GameMslCtor(g, 0, (DWORD)t);
    GameWpnInit(g, 0, kGadPlasma, kCatPlasma, kModelPlasma, kFileWeapons);
    GameAimMode(g, 0, 2, 0.0f, 0.0f, F(kOneConst), 0.0f);
    GameWpnSpeed(g, 0, 0, F(wnd + 0xC70));
    const DWORD gd = (DWORD)g;
    WD(gd + 0x694, kSndPlasma);
    WB(gd + 0x675, 0);
    WD(gd + 0x66C, kModel66C);
    WF(gd + 0x684, F(wnd + 0xD3C));
    WB(gd + 0x674, 0);
    GameGsAdd((void*)gs, 0, gd);
    GameSetAmmo(g, 0, kAmmoPlasma);
    *tpl = (DWORD)t;
    return gd;
}
// The re-created gadget, one tick later: FindByType returns it, class, owner, gs, joint, model / file, ammo, template,
// a current mode. NULL = all hold.
static const char* PlasmaCheck(const RCtx& c, char* buf, size_t cap) {
    const DWORD gs = GadgetSystem(c.h, c.item), g = g_post.wpnG;
    if (!gs || gs != g_post.wpnGs) return "gadget system changed";
    const DWORD found = GadByType(gs, kGadPlasma);
    if (found != g) { _snprintf_s(buf, cap, _TRUNCATE, "FindByType returns 0x%08X", found); return buf; }
    if (Rd(g) != VT_WMISSILE) { _snprintf_s(buf, cap, _TRUNCATE, "vtable 0x%08X", Rd(g)); return buf; }
    if (Rd(g + 0x5FC) != c.item || Rd(g + 0x600) != gs) return "owner item / gadget system fields";
    if (Rd(g + 0x620) != kJointHand) { _snprintf_s(buf, cap, _TRUNCATE, "joint 0x%08X", Rd(g + 0x620)); return buf; }
    if (Rd(g + 0x608) != kModelPlasma || Rd(g + 0x60C) != kFileWeapons) return "model / file";
    if (Rd(g + 0x6C8) != kAmmoPlasma) return "ammo hash +0x6C8";
    if (Rd(g + 0x708) != g_post.wpnTpl) return "projectile template +0x708";
    if (GadMode(g) == 0xFFFFFFFF) return "no current mode";
    return NULL;
}
// Weapon slot step (Post: wpn 1 / 2): census line, then the Plasma Gun re-creation when its gadget is missing.
static void WeaponTick(const RCtx& c, const char* who) {
    if (g_post.wpn == 2) {
        char cb[64];
        const char* bad = PlasmaCheck(c, cb, sizeof(cb));
        if (!bad)
            Step(RM_GOOD, true, "%s: Plasma Gun gadget 0x%08X re-created with the builder's recipe (0x54240D), mode 0x%08X: "
                 "the weapon 0x40050002 resolves again", who, g_post.wpnG, GadMode(g_post.wpnG));
        else
            Step(RM_WARN, true, "%s: Plasma Gun gadget 0x%08X check failed: %s; a level reload restores the gun", who, g_post.wpnG, bad);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    if (!WSigsOk()) {
        Step(RM_WARN, false, "%s: weapon slots not checked: %s", who, g_wSigWhy);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    const bool ctrlOk = c.ctrl && c.ctrlMode == kModeDefault;
    if (!ctrlOk && ++g_post.wpnWait < kPostWait) return; // the census follows once the controller is in Default
    WCensus w;
    char t[kCensusLen + 1];
    const bool read = WCensusRead(c, &w);
    if (read) WCensusText(w, t, sizeof(t));
    else strcpy_s(t, sizeof(t), "gadget system [h+0x514] not found");
    Step(read && w.nMissing ? RM_WARN : RM_INFO, false, "%s: weapon slots: %s", who, t);
    if (!read || !w.nMissing) { memset(&g_post, 0, sizeof(g_post)); return; }
    if (!ctrlOk) { // the verdict on a line of its own: the census line can use the whole Action log line
        Step(RM_WARN, false, "%s: controller 0x%08X not in Default after %d ticks: no gadget re-created", who, c.ctrlMode, kPostWait);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    if (w.other) Step(RM_WARN, true, "%s: no re-creation recipe for gadget 0x%08X; a level reload restores it", who, w.other);
    if (!w.plasma) { memset(&g_post, 0, sizeof(g_post)); return; }
    DWORD wnd = 0;
    if (const char* why = PlasmaWhy(c, w, &wnd)) {
        Step(RM_WARN, true, "%s: Plasma Gun gadget 0x50000001 not re-created: %s; a level reload restores the gun", who, why);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    g_wm.map = c.map; // before the engine calls: a fault inside them does not repeat them
    g_wm.item = c.item;
    DWORD tpl = 0;
    char eb[96] = "";
    const DWORD g = PlasmaMake(w.gs, wnd, &tpl, eb, sizeof(eb));
    if (!g) {
        Step(RM_BAD, true, "%s: Plasma Gun gadget re-creation failed: %s; a level reload restores the gun", who, eb);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    g_post.wpn = 2;
    g_post.wpnG = g;
    g_post.wpnTpl = tpl;
    g_post.wpnGs = w.gs;
    Note(RM_INFO, false, "%s: Plasma Gun gadget 0x%08X added to the gadget system (checked in the next tick)", who, g);
}
// Its own SEH frame: a fault ends the step (g_wm keeps a started re-creation from running again on this level).
static void WeaponTickSEH(const RCtx& c, const char* who) {
    __try {
        WeaponTick(c, who);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        memset(&g_post, 0, sizeof(g_post));
        GPLogNow("rdv: %s: the weapon slot step raised an exception: step ended", who);
    }
}

static void SchedulePost() {
    memset(&g_post, 0, sizeof(g_post));
    g_post.on = true;
    g_post.map = g_s.map; g_post.item = g_s.item; g_post.h = g_s.h;
    g_post.mcp = g_s.mcp; g_post.stock = g_s.stock;
    g_post.headType = g_s.gadSnap ? g_s.headType : kGadGoggle;
    g_post.j70Type = g_s.gadSnap ? g_s.j70Type : 0;
}

static void WeaponStart() { // helmet and effects over (done or given up): the weapon slot step from the next tick
    g_post.verify = 0;
    g_post.wpn = 1;
    g_post.wpnWait = 0;
}
static void PostTickBody() {
    const char* who = g_post.stock ? "Leave RDV" : "Drive RDV";
    const char* after = g_post.stock ? "after leaving the game's RDV" : "after the drive";
    // the live chain map / [0x9128DC] -> item -> item+0x144 = h, as at the session
    if (Rd(kMapHash) != g_post.map || Rd(kDarwin) != g_post.item || Rd(g_post.item + 0x144) != g_post.h || Rd(g_post.h) != VT_GPIG_H) {
        GPLog("rdv: %s: Darwin's object changed; helmet and effects left to the level load", after);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    RCtx c;
    if (ReadSEH(&c, g_post.item) != 1) return;
    if (c.task) {
        Step(RM_INFO, false, "%s: the RDV task is back: the helmet and effects stay with the RDV", who);
        memset(&g_post, 0, sizeof(g_post));
        return;
    }
    if (c.death) return; // the death flow owns Darwin: ticks of it do not count
    if (g_post.wpn) { WeaponTickSEH(c, who); return; }
    if (g_post.verify) { // check over kPostVerify ticks (kPostWait while only the overlay request waits for the Goggle)
        char cb[128];
        bool wait = false;
        const char* bad = g_post.gadDone ? GadCheck(g_post.h, g_post.item, g_post.headType, g_post.chip, &wait, cb, sizeof(cb)) : NULL;
        if (!bad) {
            Step(RM_GOOD, false, "%s: %s: %s; %s", who, after, g_post.fx[0] ? g_post.fx : "effects not reached", g_post.gad);
            WeaponStart();
        } else if (++g_post.verify > (wait ? kPostWait : kPostVerify)) {
            Step(RM_WARN, true, "%s: %s: %s; %s; check failed: %s (a level reload restores the helmet)", who, after,
                 g_post.fx[0] ? g_post.fx : "effects not reached", g_post.gad, bad);
            WeaponStart();
        }
        return;
    }
    g_post.wait++;
    if (!g_post.fxDone && c.fn && Rd(c.fn + 0x18) == c.h && c.fnMode == kFnInactive) {
        FxCleanup(c.fn, c.item, g_post.fx, sizeof(g_post.fx));
        g_post.fxDone = true;
    }
    if (!g_post.gadDone && c.ctrl && c.ctrlMode == kModeDefault) {
        if (!GadRestore(c.h, c.item, g_post.headType, g_post.j70Type, &g_post.chip, g_post.gad, sizeof(g_post.gad)))
            strcat_s(g_post.gad, sizeof(g_post.gad), ": helmet left as it is");
        g_post.gadDone = true;
    }
    if (g_post.fxDone && g_post.gadDone) { g_post.verify = 1; return; }
    if (g_post.wait < kPostWait) return;
    char why[160];
    _snprintf_s(why, sizeof(why), _TRUNCATE, "%s%s", g_post.fxDone ? "" : "effects: RDV motor function not Inactive",
                g_post.gadDone ? "" : (g_post.fxDone ? "helmet: controller not in Default" : ", helmet: controller not in Default"));
    Step(RM_WARN, true, "%s: %s, %d ticks: %s (RDV mode 0x%08X, controller 0x%08X); %s%s%s", who, after, g_post.wait, why,
         c.fnMode, c.ctrlMode, g_post.fx, g_post.fx[0] && g_post.gad[0] ? "; " : "", g_post.gad);
    WeaponStart();
}
static void PostTick() {
    if (!g_post.on) return;
    const int src = GPObjLogSource(g_post.mcp ? 1 : 0); // the lines carry the source of the request
    PostTickBody();
    GPObjLogSource(src);
}

static void Finish(const RCtx& c) {
    Restore26(c);
    RestoreHead(c);
    char shape[112] = "";
    if (g_s.shapeSaved && c.phys == g_s.phys && c.physOk) {
        if (ShapeIsRdv(c.phys)) {
            // all six inputs from before the attach; the handler update rewrites the offset from the restored half
            // height on its next run (ShapeIsRdv)
            for (int k = 0; k < 6; k++) WF(c.phys + 0x188 + 4 * k, g_s.shape[k]);
            GameShapeRecalc((void*)c.phys, 0); // 0x4AE4A0: the derived shape fields from the inputs (what 0x4AE640 ends with)
            strcpy_s(shape, sizeof(shape), ", collision shape restored");
        } else {
            strcpy_s(shape, sizeof(shape), ", collision shape changed by the game meanwhile: left as it is");
        }
    } else if (g_s.stock && c.phys == g_s.phys && c.physOk) {
        if (ShapeIsRdv(c.phys)) { // the builder's own call (0x5421FC); the handler update sets the offset every tick
            GameShapeSet((void*)c.phys, 0, F(kFootA), F(kFootB), 0, 0.0f);
            strcpy_s(shape, sizeof(shape), ", Darwin's own collision shape set (his builder's call)");
        } else {
            strcpy_s(shape, sizeof(shape), ", collision shape changed by the game meanwhile: left as it is");
        }
    }
    char back[160] = "";
    if (g_s.putBack && c.physOk && c.phys == g_s.phys && c.ctrlItem == g_s.item) {
        // after a fall: Darwin's capsule bottom (= origin, 0x542215) onto the floor the engine floor query finds under
        // the last grounded sphere centre (the latch may have held while the sphere sank in), else onto the spot where
        // the drive began; then the attach's own writes (position, transform cache, history, velocity)
        float p[3], fy = 0.0f;
        const bool probeOk = GPFeatureOk(GF_JUMPTO); // the probe's engine calls (JT_FloorQ*) are signatures of GF_JUMPTO
        const char* where;
        if (probeOk && GPFloorProbe(g_s.ground[0], g_s.ground[1] + kProbeUp, g_s.ground[2], kProbeDepth, &fy)) {
            p[0] = g_s.ground[0]; p[1] = fy + kPutBackClear; p[2] = g_s.ground[2];
            where = "on the floor under the last floor contact";
        } else {
            for (int k = 0; k < 3; k++) p[k] = g_s.home[k];
            where = probeOk ? "at the drive's start (no floor found)" : "at the drive's start (no floor probe)";
        }
        WF(c.item + 0xE8, p[0]);
        WF(c.item + 0xEC, p[1]);
        WF(c.item + 0xF0, p[2]);
        WB(c.item + 0x7E, 0);
        GameResetHistory((void*)c.phys, 0);
        GameZeroVelocity((void*)c.phys, 0);
        _snprintf_s(back, sizeof(back), _TRUNCATE, ", put back %s (%.2f, %.2f, %.2f)", where, p[0], p[1], p[2]);
    }
    g_s.putBack = false;
    const int ticks = g_s.ticks;
    g_s.state = RS_OFF;
    if (g_s.stock)
        Step(RM_GOOD, true, "Leave RDV: left the game's RDV after %d ticks (controller 0x%08X%s); helmet and effects follow",
             ticks, c.ctrlMode, shape);
    else
        Step(RM_GOOD, true, "Drive RDV: left the RDV after %d ticks (controller 0x%08X%s%s); IO_RDV kept for this level",
             ticks, c.ctrlMode, shape, back);
    SchedulePost();
}

static void AmmoGrant() {
    if (!Rd(kInvDefs) || !Rd(kInvDefCount)) { Step(RM_WARN, false, "Drive RDV: missile ammo not given (inventory definitions not loaded)"); return; }
    DWORD e = FindInvItem(kAmmoMissile);
    const int c0 = e ? (int)Rd(e + 0x0C) : 0, m0 = e ? (int)Rd(e + 0x10) : 0;
    if (e && c0 >= kAmmoGive) { Step(RM_INFO, false, "Drive RDV: missile ammo 0x40130008 = %d (max %d), nothing added", c0, m0); return; }
    // AddItem: a new item gets count = 50, max = max(50, 100); an existing one count := 50 (clamped to its max), and max := 100
    // only when it is below 50 (0x49D4D2)
    if (!e || m0 < kAmmoGive) GameAddItem((void*)kInv, 0, kAmmoMissile, kAmmoGive, kAmmoMax, 1, 1);
    else GameAddItem((void*)kInv, 0, kAmmoMissile, kAmmoGive, 0, 1, 0);
    e = FindInvItem(kAmmoMissile);
    if (!e) { Step(RM_WARN, false, "Drive RDV: missile ammo 0x40130008 not added (no inventory definition)"); return; }
    Step(RM_INFO, false, "Drive RDV: missile ammo 0x40130008 %d -> %d (max %d)", c0, (int)Rd(e + 0x0C), (int)Rd(e + 0x10));
}

// IO_RDV: the reference kept from an earlier attach on this level, else GetFile(hash, 1). 0 = not available (reason in g_msg).
static DWORD EnsureFile(const RCtx& c) {
    DWORD refs = 0;
    if (g_f.file && !g_f.orphan && g_f.map == c.map) {
        if (FileListFind(kFileIoRdv, g_f.file, &refs) == g_f.file && refs >= 1) { // list entry with the IO_RDV hash
            Step(RM_INFO, false, "Drive RDV: IO_RDV 0x%08X kept from earlier on this level (refs %u)", g_f.file, refs);
            return g_f.file;
        }
        Step(RM_WARN, false, "Drive RDV: the kept IO_RDV reference 0x%08X does not match the file list: dropped", g_f.file);
        memset(&g_f, 0, sizeof(g_f));
    }
    const DWORD before = FileListFind(kFileIoRdv, 0, &refs);
    const DWORD t0 = GetTickCount();
    const DWORD f = GameGetFile((void*)Rd(kFileMgrPtr), 0, kFileIoRdv, 0); // flag 0: loads before it returns (blocking)
    const DWORD ms = GetTickCount() - t0;
    if (!f) { Step(RM_BAD, true, "Drive RDV refused: GetFile(IO_RDV 0x01060030) returned NULL (not in the file list?)"); return 0; }
    g_f.file = f;
    g_f.map = c.map;
    g_f.orphan = false;
    DWORD refsAfter = 0;
    const bool listed = FileListFind(kFileIoRdv, f, &refsAfter) == f;
    if (before) Step(RM_INFO, false, "Drive RDV: IO_RDV 0x%08X was in the file list (refs %u -> %u)", f, refs, refsAfter);
    else Step(RM_INFO, false, "Drive RDV: GetFile(IO_RDV) returned 0x%08X after %u ms (refs %u%s)", f, ms, refsAfter, listed ? "" : ", NOT found in the file list");
    return f;
}

// Attach in this tick. Returns RP_*; the multi-tick verify follows in SessionTick.
static int Attach(const Req& r, const char** text) {
    *text = NULL;
    if (g_s.state != RS_OFF) { *text = "Drive RDV: already driving (or leaving): nothing to do"; return RP_RAN; }
    if (GetTickCount() - r.when > 3000) { Step(RM_BAD, true, "Drive RDV request expired: not back in gameplay within 3 s"); return RP_EXPIRED; }
    RCtx c;
    char gb[200];
    const char* why = AttachWhy(&c, gb, sizeof(gb));
    if (why) { Step(RM_BAD, true, "Drive RDV refused: %s", why); return RP_REFUSED; }
    const DWORD file = EnsureFile(c);
    if (!file) return RP_REFUSED;
    // Start 0x4F3570 needs the entities 0x04001A71/73/74 of a loaded file (0x473442 returns NULL for a missing one, and Start
    // reads through it): only a file that its own load test calls loaded is used
    const DWORD fvt = Rd(file);
    if (fvt != VT_FILEREF) {
        Step(RM_BAD, true, "Drive RDV refused: IO_RDV 0x%08X has vtable 0x%08X, not EXFileRef 0x00720D64; its reference is kept until the level changes",
             file, fvt);
        return RP_REFUSED;
    }
    if (!(GameFileLoaded((void*)file, 0) & 0xFF)) { // vt[1] 0x624803: info && byte info+0x18 != 4 && info+0x24 != 0
        Step(RM_BAD, true, "Drive RDV refused: IO_RDV 0x%08X is not loaded (its load test 0x624803 says no); its reference is kept until the level changes",
             file);
        return RP_REFUSED;
    }
    Step(RM_INFO, false, "Drive RDV: IO_RDV 0x%08X loaded (load test 0x624803)", file);
    RCtx d; // GetFile may run long: re-read Darwin (same objects, no task yet)
    if (ReadSEH(&d, c.item) != 1 || d.h != c.h || d.phys != c.phys || d.task || d.ctrlMode != kModeDefault) {
        Step(RM_BAD, true, "Drive RDV refused: Darwin changed while IO_RDV loaded");
        return RP_REFUSED;
    }
    if (!d.fn || d.fn != c.fn || Rd(d.fn) != VT_FN_GPIGRDV || Rd(d.fn + 0x18) != d.h) {
        Step(RM_BAD, true, "Drive RDV refused: Darwin's RDV motor function changed while IO_RDV loaded");
        return RP_REFUSED;
    }
    memset(&g_s, 0, sizeof(g_s));
    g_s.map = c.map; g_s.item = c.item; g_s.h = c.h; g_s.phys = c.phys; g_s.motor = c.motor; g_s.fn = d.fn;
    g_s.mcp = r.rpc != 0;
    g_s.keep = r.keep;
    for (int k = 0; k < 6; k++) g_s.shape[k] = F(c.phys + 0x188 + 4 * k);
    g_s.shapeSaved = true;
    for (int k = 0; k < 3; k++) g_s.home[k] = d.pos[k]; // grounded here (attach gate): the put-back fallback
    for (int k = 0; k < 4; k++) g_s.fnHead[k] = F(d.fn + 0x98 + 4 * k); // the heading goes back when the drive ends
    g_s.headSaved = true;
    g_s.psi = WrapPi(F(d.item + 0xCC));
    GadSnapshot(d.h, d.item);
    const DWORD task = GameTaskGet((void*)c.motor, 0, 1);
    if (task) { g_s.task = task; g_s.state = RS_ATTACHING; } // from here on the per-tick watch owns it
    if (!task || Rd(task) != VT_RDV_TASK) {
        if (task) GameTaskDelete((void*)c.motor, 0);
        memset(&g_s, 0, sizeof(g_s));
        Step(RM_BAD, true, "Drive RDV refused: the RDV task was not created (0x%08X)", task);
        return RP_REFUSED;
    }
    WB(task + 0x30, 1); // path re-sync request, as a start point writes it (0x43EFEC)
    // task byte +0x58 stays 0 from the ctor 0x4BA980: the stock model 0x4CBAD0 drives (header "Drive model"); speed and
    // heading are in place before the Move enter / update of this tick's item updates read them
    WF(task + 0x40, kCrawl);
    WF(task + 0x44, kCrawl);
    WriteHeading(d.fn, g_s.psi);
    // the RDV start point's two lifts (spawn 0x43F5D1 + ConfigureRdvTask 0x43EFBD: 2 x double 0.183, transform cache), so
    // Start's sphere (radius 0.183 about the origin) begins 0.183 above the floor Darwin's capsule stands on; then the
    // physics history like Jump to. The engine reacts to the new task only in the item updates after this tick.
    const double lift = *(const volatile double*)kLiftConst;
    const float yLifted = (float)((double)F(c.item + 0xEC) + 2.0 * lift);
    WF(c.item + 0xEC, yLifted);
    WB(c.item + 0x7E, 0);
    GameResetHistory((void*)c.phys, 0);
    GameZeroVelocity((void*)c.phys, 0);
    RCtx lifted = d; // fall net reference: the lifted sphere centre
    lifted.pos[1] = yLifted;
    NetReset(lifted);
    Step(RM_INFO, false, "Drive RDV: RDV task 0x%08X created on Darwin (slot %u), controller via %s, heading %.0f deg, head gadget 0x%08X%s",
         task, Rd(kIdxRdvTask), c.ctrlVia == 1 ? "[h+0x510]" : "the controller list", g_s.psi * 180.0f / kPi, g_s.headType,
         g_s.gadSnap ? "" : " (builder default: gadget system not read)");
    AmmoGrant();
    if (r.keep) {
        g_s.old26 = RB(c.h + 0x26D0);
        WB(c.h + 0x26D0, 1);
        g_s.set26 = true;
        Step(RM_INFO, false, "Drive RDV: back in the RDV after a death on (h+0x26D0 %u -> 1)", (unsigned)g_s.old26);
    }
    GPRpcJobState(true); // the claimed call answers "started": the verify runs over the next ticks
    *text = "Drive RDV: attaching (the result follows in the Action log within 10 ticks)";
    Note(RM_INFO, false, "Drive RDV: attaching...");
    return RP_RAN;
}

// Leave the game's own RDV (no session of this file): task delete + Stop as for a drive, h+0x26D0 as the request says;
// Finish sets Darwin's own shape, the post-drive tick puts the helmet back and deletes the effects.
static int LeaveStock(const Req& r, const char** text) {
    if (GetTickCount() - r.when > 3000) { Step(RM_BAD, true, "Leave RDV: request expired: not back in gameplay within 3 s"); return RP_EXPIRED; }
    RCtx c;
    char gb[200];
    const char* why = g_post.on ? "the helmet, effects and weapons of the last RDV are being put back (a few ticks)" : StockWhy(&c, gb, sizeof(gb));
    if (why) { Step(RM_BAD, true, "Leave RDV refused: %s", why); return RP_REFUSED; }
    memset(&g_s, 0, sizeof(g_s));
    g_s.stock = true;
    g_s.map = c.map; g_s.item = c.item; g_s.h = c.h; g_s.phys = c.phys; g_s.motor = c.motor; g_s.task = c.task; g_s.fn = c.fn;
    g_s.mcp = r.rpc != 0;
    g_s.keep = r.keep;
    g_s.headType = kGadGoggle; // the builder's head gadget (0x543194); no snapshot exists for the game's RDV
    g_s.j70Type = 0;
    char k26[96];
    const BYTE v26 = c.keep26;
    if (!r.keep && v26) {
        WB(c.h + 0x26D0, 0); // the respawn reset 0x546918 then does not recreate the task
        _snprintf_s(k26, sizeof(k26), _TRUNCATE, "h+0x26D0 %u -> 0: a respawn does not recreate the RDV", (unsigned)v26);
    } else {
        _snprintf_s(k26, sizeof(k26), _TRUNCATE, "h+0x26D0 = %u left: %s", (unsigned)v26,
                    v26 ? "a respawn recreates the RDV" : "a respawn does not recreate the RDV");
    }
    Step(RM_INFO, false, "Leave RDV: the game's RDV task 0x%08X (RDV mode 0x%08X, controller 0x%08X, rail %u); %s", c.task,
         c.fnMode, c.ctrlMode, (unsigned)RB(c.task + 0x3C), k26);
    StartDetach(c, "requested: the game's RDV");
    GPRpcJobState(true);
    *text = "Leave RDV: leaving the game's RDV (the result follows in the Action log)";
    return RP_RAN;
}

static int Leave(const Req& r, const char** text) {
    *text = NULL;
    if (g_s.state == RS_OFF) return LeaveStock(r, text);
    if (g_s.state != RS_ON && g_s.state != RS_ATTACHING) { *text = "Drive RDV: already leaving: nothing to do"; return RP_RAN; }
    if (GetTickCount() - r.when > 3000) { Step(RM_BAD, true, "Drive RDV: leave request expired: not back in gameplay within 3 s"); return RP_EXPIRED; }
    RCtx c;
    if (ReadSEH(&c, g_s.item) != 1 || c.h != g_s.h || c.hVt != VT_GPIG_H || c.darwin != g_s.item) {
        Forget("Darwin's character object changed");
        *text = g_msg;
        return RP_RAN;
    }
    g_s.mcp = r.rpc != 0; // the follow-up lines carry the source of this request
    StartDetach(c, "requested");
    GPRpcJobState(true);
    *text = "Drive RDV: leaving (the result follows in the Action log)";
    return RP_RAN;
}

// ============================================================================================
// Per tick (flow 3)
// ============================================================================================
static void VerifyTick(const RCtx& c) {
    g_s.ticks++;
    if (!c.task) { g_s.state = RS_ENDING; g_s.ticks = 0; Step(RM_WARN, true, "Drive RDV: the game removed the RDV task during the attach"); return; }
    if (NetTick(c)) return; // fall / death net: the sphere starts falling in the attach ticks already
    const bool taskOk = c.task == g_s.task && c.taskVt == VT_RDV_TASK;
    const bool itemsOk = c.it[0] && c.it[1] && c.it[2] && c.itHVt == VT_RDV_HANDLER;
    const bool ctrlOk = c.ctrlMode == kModeRdv;
    const bool fnOk = c.fn && c.fnMode != kFnInactive && c.fnMode != kFnDeath && c.fnMode != 0xFFFFFFFF;
    DriveInput(c); // from the first Move tick on (its own gates)
    if (taskOk && itemsOk && ctrlOk && fnOk) {
        g_s.state = RS_ON;
        Step(RM_GOOD, true, "Drive RDV: attached after %d ticks (controller 0x%08X, RDV mode 0x%08X, drive model %s, vehicle 0x%08X, its file 0x%08X)",
             g_s.ticks, c.ctrlMode, c.fnMode, RB(c.task + 0x58) ? "Steer (task+0x58 set)" : "stock", c.it[0], c.itFile);
        return;
    }
    if (c.death) return; // the engine's death flow owns Darwin from here; the task goes with the respawn (ENDING then)
    if (g_s.ticks < kVerifyTicks) return;
    Step(RM_BAD, true, "Drive RDV verify failed after %d ticks (task %s, vehicle 0x%08X vt 0x%08X, controller 0x%08X, RDV mode 0x%08X): leaving",
         g_s.ticks, taskOk ? "ok" : "changed", c.it[0], c.itHVt, c.ctrlMode, c.fnMode);
    StartDetach(c, "verify failed");
}

static void OnTick(const RCtx& c) {
    if (c.task != g_s.task) {
        if (c.task && c.taskVt == VT_RDV_TASK) {
            Adopt(c);
            NetReset(c); // the respawn moved Darwin: new fall reference
            Step(RM_INFO, false, "Drive RDV: the game recreated the RDV task 0x%08X (respawn)", c.task);
        }
        else { g_s.state = RS_ENDING; g_s.ticks = 0; Step(RM_WARN, true, "Drive RDV ended by the game (teleport, death or script): waiting for the vehicle to go"); return; }
    }
    if (c.ctrlItem != g_s.item) { // the game switched the player to Mooch (or another character)
        Step(RM_WARN, true, "Drive RDV: the game switched to another character");
        StartDetach(c, "character switch");
        return;
    }
    if (NetTick(c)) return; // fall / death net
    if (!c.death && c.fnMode != kFnDeath) g_s.deathSeen = false;
    if (g_s.keep && !c.death && c.keep26 == 0) { // a checkpoint context wrote 0 (0x5451A3)
        WB(g_s.h + 0x26D0, 1);
        if (!g_s.set26) { g_s.set26 = true; g_s.old26 = 0; }
        Step(RM_INFO, false, "Drive RDV: back in the RDV after a death: h+0x26D0 set again (a checkpoint cleared it)");
    }
    DriveInput(c);
}

static void EndTick(const RCtx& c) {
    if (c.task && c.taskVt == VT_RDV_TASK) {
        if (g_s.state == RS_ENDING) {
            Adopt(c);
            NetReset(c);
            g_s.state = RS_ON;
            Step(RM_INFO, false, "Drive RDV: the RDV task is back (respawn kept the RDV)");
            return;
        }
        if (!g_s.redeleted) { g_s.redeleted = true; g_s.task = c.task; StartDetach(c, "the RDV task came back while leaving"); return; }
    }
    if (c.death) { // ticks of the death flow do not count; the respawn reset removes / recreates the task
        g_s.putBack = false; // the respawn places Darwin
        return;
    }
    g_s.ticks++;
    if (g_s.ticks == 1 && !c.task && (c.it[0] || c.it[1] || c.it[2])) {
        // the task went (here or by the game) and the item updates since then did not run Stop (mode 0x6100001F branch,
        // header): once per leave / end
        const char* stop = StopNow(c);
        Step(RM_WARN, false, "%s: vehicle items set with no RDV task (motor function mode 0x%08X): %s", Who(), c.fnMode, stop);
        return;
    }
    const bool itemsGone = !c.it[0] && !c.it[1] && !c.it[2];
    const bool ctrlBack = c.ctrl && c.ctrlMode != kModeRdv;
    if (itemsGone && ctrlBack) { Finish(c); return; }
    if (itemsGone && c.ctrl && !ctrlBack && !c.task && g_s.ticks >= kFallbackTicks && !g_s.fallbackDone) {
        // the mode-0x6E update switches back by itself when the slot is empty (0x5BDBB8); if it did not, the same call
        g_s.fallbackDone = true;
        if (Rd(c.ctrl) == VT_CTRL_GPIG && Rd(VT_CTRL_GPIG + 0x20) == 0x005BFA30) {
            const DWORD ok = GameCtrlSetMode((void*)c.ctrl, 0, kModeDefault) & 0xFF;
            Step(RM_WARN, false, "%s: controller in RDV mode %d ticks after the task went: SetMode(0x6100003B) %s", Who(), g_s.ticks, ok ? "ok" : "refused");
        }
        return;
    }
    if (g_s.ticks >= kEndTicks) {
        Restore26(c);
        RestoreHead(c);
        g_s.state = RS_OFF;
        Step(RM_BAD, true, "%s: the vehicle did not go within %d ticks (items 0x%08X/0x%08X/0x%08X, controller 0x%08X)%s", Who(), kEndTicks,
             c.it[0], c.it[1], c.it[2], c.ctrlMode, g_s.stock ? "" : "; IO_RDV stays loaded for this level");
        SchedulePost(); // its own gates: no RDV task, controller Default, motor function Inactive
    }
}

static void SessionTick() {
    if (g_s.state == RS_OFF) return;
    RCtx c;
    const int rc = ReadSEH(&c, g_s.item); // Darwin's own item, also while the game controls another character
    if (rc < 0) return;
    if (rc != 1 || c.map != g_s.map || c.darwin != g_s.item || c.h != g_s.h || c.hVt != VT_GPIG_H) { Forget("Darwin's character object changed"); return; }
    const int src = GPObjLogSource(g_s.mcp ? 1 : 0); // later-tick lines carry the source of the request
    switch (g_s.state) {
    case RS_ATTACHING: VerifyTick(c); break;
    case RS_ON: OnTick(c); break;
    case RS_DETACHING: case RS_ENDING: EndTick(c); break;
    }
    GPObjLogSource(src);
}

// The reference kept for an earlier level: released after a check that the list holds it with the IO_RDV hash.
static void ReleaseOrphan() {
    if (!g_f.file || !g_f.orphan || g_s.state != RS_OFF) return;
    const DWORD f = g_f.file;
    memset(&g_f, 0, sizeof(g_f));
    DWORD refs = 0;
    if (FileListFind(kFileIoRdv, f, &refs) != f || refs < 1) { // the pointer is read only through the list
        Step(RM_WARN, false, "Drive RDV: IO_RDV reference 0x%08X from the previous level not found in the file list: left to the engine", f);
        return;
    }
    DWORD p = f;
    GameReleaseFile((void*)Rd(kFileMgrPtr), 0, &p); // 0x625ADD: *pp = 0, refcount - 1, unload at 0
    DWORD after = 0;
    const bool inList = FileListFind(kFileIoRdv, f, &after) == f;
    Step(RM_INFO, false, "Drive RDV: IO_RDV reference of the previous level released (refs %u -> %s)", refs, inList ? "kept by others" : "unloaded");
}

static void ProcessReq() {
    if (!g_req.kind) return;
    const Req r = g_req;
    memset(&g_req, 0, sizeof(g_req));
    if (r.rpc && !GPRpcClaim(r.rpc)) { GPLog("rdv: [MCP] #%u request skipped: the call was cancelled or timed out", r.rpc); return; }
    const char* text = NULL;
    const int po = r.kind == 1 ? Attach(r, &text) : Leave(r, &text);
    if (!r.rpc) return;
    if (po == RP_EXPIRED) GPRpcOnReqDone(r.rpc, GPRD_EXPIRED, 0, g_msg);
    else GPRpcOnReqDone(r.rpc, GPRD_RAN, po == RP_REFUSED ? -32006 : 0, text ? text : g_msg);
}

static void TickBody() {
    ReleaseOrphan();
    Apply26();
    SessionTick();
    Apply26(); // a session SessionTick forgot, before a new attach reads h+0x26D0
    PostTick(); // helmet and effects after a drive (a Finish of this tick included)
    ProcessReq();
}
static int TickSEH() {
    __try {
        TickBody();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ============================================================================================
// Entry points
// ============================================================================================
void GPRdvTick() { // GPPlayerTick body (flow 3, main thread)
    if (!g_gpActive || !SigsOk()) return; // no request or session exists without every signature (RequestWhy)
    if (g_sideSlot && g_s.state != RS_ON && g_s.state != RS_ATTACHING) SideSlotOff(); // the first tick after a drive
    if (TickSEH()) { g_faults = 0; return; }
    if (GPRpcCurrentId()) GPRpcOnReqDone(GPRpcCurrentId(), GPRD_EXCEPTION, 0, ""); // the claimed request faulted
    GPObjLogSource(-1);
    memset(&g_req, 0, sizeof(g_req));
    if (++g_faults >= 3 && g_s.state != RS_OFF) {
        Defer26(); // h+0x26D0 goes back in the next tick (Apply26 runs first in TickBody)
        memset(&g_s, 0, sizeof(g_s));
        memset(&g_post, 0, sizeof(g_post));
        if (g_f.file) g_f.orphan = true;
        Note(RM_BAD, true, "Drive RDV: stopped watching after repeated errors (the RDV stays as the game has it)");
        return;
    }
    GPLogNow("rdv: the Drive RDV tick raised an exception (request dropped)");
}

void GPRdvFrame() { // GPPlayerFrame (Present, main thread): level change / teleport -> drop requests, forget the session
    if (!g_gpActive) return;
    const int flow = GameFlowId();
    const DWORD map = Rd(kMapHash);
    const bool mapChanged = g_lastMap && map != g_lastMap;
    const bool levelChange = FlowLeavesLevel(flow) || mapChanged;
    g_lastMap = map;
    // Teleporting 5 / WaitZone 8: the engine moves the player; Movie 7: a request would wait for the end of the movie
    if ((levelChange || flow == 5 || flow == 7 || flow == 8) && g_req.kind) {
        if (g_req.rpc) GPRpcOnReqDone(g_req.rpc, GPRD_DROPPED, 0, "dropped before it ran: level load, movie or engine teleport");
        const bool leaveReq = g_req.kind == 2;
        memset(&g_req, 0, sizeof(g_req));
        Note(RM_WARN, false, "%s request dropped (level load, movie or engine teleport)", leaveReq ? "Leave RDV" : "Drive RDV");
    }
    // the Movie flow is no level change: the session and the pending h+0x26D0 write wait for the next flow-3 tick, which
    // re-checks the live objects (SessionTick / Apply26)
    if (!levelChange) return;
    if (g_s.state != RS_OFF) Forget("level change or reload");
    if (g_f.file) g_f.orphan = true;
    // a load flow or a new map: whether Darwin's objects survive the load is UNKNOWN, and a write through the session's
    // pointers could hit a freed or reused object, so the pending h+0x26D0 write is dropped; the load rebuilds Darwin with
    // his helmet and all his gadgets, so the post-drive work and the re-creation record are dropped as well
    memset(&g_p26, 0, sizeof(g_p26));
    memset(&g_post, 0, sizeof(g_post));
    memset(&g_wm, 0, sizeof(g_wm));
}

const char* GPRdvBlockWhy() { // Jump to / noclip gate (gpig_player.cpp GateWhy)
    if (g_req.kind) return "a Drive RDV request is waiting for the next game tick";
    if (g_s.state == RS_ATTACHING) return "the RDV is attaching";
    if (g_s.state == RS_DETACHING || g_s.state == RS_ENDING) return "the RDV is leaving";
    return NULL;
}

const char* GPRdvRequest(int want, bool keepOnDeath, bool dryRun) {
    static char buf[200];
    if (GetCurrentThreadId() != g_mainTid) return "not on the main thread";
    const int w = want == 1 || want == 2 ? want : (g_s.state == RS_ON || g_s.state == RS_ATTACHING || StockPresent() ? 2 : 1);
    char gb[200];
    const char* why = RequestWhy(w, gb, sizeof(gb));
    if (why && why[0]) { strcpy_s(buf, sizeof(buf), why); return buf; }
    if (dryRun) return NULL;
    g_req.kind = w;
    g_req.keep = keepOnDeath;
    g_req.when = GetTickCount();
    g_req.rpc = GPRpcEnqueueId();
    if (w == 1) Note(RM_INFO, false, "Drive RDV: requested (the next game tick attaches it%s)", keepOnDeath ? ", back in the RDV after a death" : "");
    else if (g_s.state == RS_OFF) Note(RM_INFO, false, "Leave RDV: leaving the game's RDV requested (the next game tick%s)", keepOnDeath ? ", back in the RDV after a death" : "");
    else Note(RM_INFO, false, "Drive RDV: leave requested (the next game tick)");
    return NULL;
}

const char* GPRdvLeaveTarget() {
    if (g_s.state == RS_ON || g_s.state == RS_ATTACHING) return "drive_rdv";
    return StockPresent() ? "game" : "none";
}

void GPRdvStatus(const char** state, const char** status) {
    *state = g_req.kind ? "requested" : kStateName[g_s.state >= 0 && g_s.state <= RS_ENDING ? g_s.state : 0];
    *status = g_msg;
}

// ============================================================================================
// UI (Player tab, after Noclip)
// ============================================================================================
static const ImVec4 kWarnC(1.0f, 0.82f, 0.30f, 1.0f), kBadC(1.0f, 0.45f, 0.40f, 1.0f), kGoodC(0.45f, 1.0f, 0.45f, 1.0f),
    kDimC(0.65f, 0.65f, 0.65f, 1.0f); // = gpig_player.cpp

// The section's state comes from live reads every frame (StockPresent, RequestWhy). Key of one frame: bit 0 = our drive
// on / attaching, bit 1 = the game's RDV, bit 2 = a refusal reason (button disabled), bits 3-4 = the waiting request kind,
// bits 5-7 = the session state. The section shows a new key only after it held for kUiHoldFrames consecutive frames; the
// button requests the action its shown label names (GPRdvRequest checks it against the live state and refuses
// otherwise). Flap detector: kUiFlapN or more key changes within kUiFlapMs write one gforce_fix.log line (at most one
// per kUiFlapLogMs): the last keys, the inputs that differed between those changes, the newest refusal text of those
// changes, this frame's inputs (hex). A pause of kUiGapMs between draws (overlay closed, other tab) shows the live key at
// once and starts the count again.
static const int kUiHoldFrames = 3, kUiFlapN = 6, kUiRing = 8;
static const DWORD kUiFlapMs = 1000, kUiFlapLogMs = 5000, kUiGapMs = 250;
struct UiSnap {
    DWORD ms, player, darwin, h, hVt, task, taskVt, ctrlMode, fnMode, lock, whyHash; int rc, flow, nc; BYTE key;
    char why[64]; // refusal text of that frame (cut), "" = none
};
struct UiState {
    bool init, logged; BYTE live, shown, cand; int candFrames, head, n; DWORD lastDraw, lastLog; UiSnap ring[kUiRing];
    char why[200]; // the last refusal text (tooltip of a disabled button)
};
static UiState g_ui;

static BYTE UiKey(bool on, bool stock, bool why, int req, int st) {
    return (BYTE)((on ? 1 : 0) | (stock ? 2 : 0) | (why ? 4 : 0) | ((req & 3) << 3) | ((st & 7) << 5));
}
static DWORD UiHash(const char* s) { // FNV-1a of the refusal text; 0 = none
    if (!s) return 0;
    DWORD h = 2166136261u;
    for (; *s; s++) h = (h ^ (BYTE)*s) * 16777619u;
    return h ? h : 1;
}
static DWORD LockCountSEH() {
    __try {
        return Rd(kLockCount);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xFFFFFFFF;
    }
}
// This frame's inputs of the section's state: the reads of StockPresent / RequestWhy, the control lock count, noclip.
static void UiSnapRead(UiSnap* s) {
    RCtx c;
    s->rc = ReadSEH(&c, 0);
    s->flow = c.flow; s->player = c.ctrlItem; s->darwin = c.darwin; s->h = c.h; s->hVt = c.hVt;
    s->task = c.task; s->taskVt = c.taskVt; s->ctrlMode = c.ctrlMode; s->fnMode = c.fnMode;
    s->lock = LockCountSEH();
    GPPlayerApiState a;
    GPPlayerApiGet(&a);
    s->nc = a.ncState;
}
// One log line: changes in the window, the last keys, the inputs that differed between the cnt newest changes (rd = read
// result, f = flow, pl / dw = player / Darwin item, h / hvt = handler, task / tvt = RDV slot, ctl / fn = controller /
// RDV motor function mode, lk = lock count, nc = noclip state, why = refusal text), the newest refusal text among those
// changes (up to kUiWhyLog characters), then this frame's values (flow, noclip, lock count, controller mode, RDV slot,
// player / Darwin / handler last). A gforce_fix.log line holds 191 characters including GPLog's 21-character time
// prefix, so a long line loses the pointers at its end.
static const int kUiWhyLog = 40;
static void UiFlapLog(int cnt) {
    static const struct { const char* name; size_t off; } kF[] = {
        {"rd", offsetof(UiSnap, rc)}, {"f", offsetof(UiSnap, flow)}, {"pl", offsetof(UiSnap, player)},
        {"dw", offsetof(UiSnap, darwin)}, {"h", offsetof(UiSnap, h)}, {"hvt", offsetof(UiSnap, hVt)},
        {"task", offsetof(UiSnap, task)}, {"tvt", offsetof(UiSnap, taskVt)}, {"ctl", offsetof(UiSnap, ctrlMode)},
        {"fn", offsetof(UiSnap, fnMode)}, {"lk", offsetof(UiSnap, lock)}, {"nc", offsetof(UiSnap, nc)},
        {"why", offsetof(UiSnap, whyHash)}};
    const UiSnap* e[kUiRing]; // newest first
    for (int i = 0; i < cnt; i++) e[i] = &g_ui.ring[(g_ui.head - 1 - i + kUiRing) % kUiRing];
    char vary[80] = "";
    for (size_t f = 0; f < sizeof(kF) / sizeof(kF[0]); f++) {
        const DWORD v0 = *(const DWORD*)((const BYTE*)e[0] + kF[f].off);
        for (int i = 1; i < cnt; i++) {
            if (*(const DWORD*)((const BYTE*)e[i] + kF[f].off) == v0) continue;
            if (vary[0]) strcat_s(vary, sizeof(vary), ",");
            strcat_s(vary, sizeof(vary), kF[f].name);
            break;
        }
    }
    char keys[24] = "";
    for (int i = (cnt < 4 ? cnt : 4) - 1; i >= 0; i--) {
        char k[4];
        _snprintf_s(k, sizeof(k), _TRUNCATE, "%02X", e[i]->key);
        if (keys[0]) strcat_s(keys, sizeof(keys), ">");
        strcat_s(keys, sizeof(keys), k);
    }
    const char* why = "-"; // the newest refusal text of the window (an alternation can end on the key without one)
    for (int i = 0; i < cnt; i++)
        if (e[i]->why[0]) { why = e[i]->why; break; }
    const UiSnap* s = e[0];
    char dw[16] = "=dw", hv[16] = ""; // player == Darwin; handler vtable only when it is not the GPig handler's
    if (s->player != s->darwin) _snprintf_s(dw, sizeof(dw), _TRUNCATE, " dw %X", s->darwin);
    if (s->h && s->hVt != VT_GPIG_H) _snprintf_s(hv, sizeof(hv), _TRUNCATE, "/%X", s->hVt);
    char pl[48];
    if (s->rc < 0) strcpy_s(pl, sizeof(pl), "read fault");
    else _snprintf_s(pl, sizeof(pl), _TRUNCATE, "pl %X%s h %X%s", s->player, dw, s->h, hv);
    GPLogNow("rdv: UI flap %d/s keys %s vary %s; why %.*s; f%d nc %d lk %d ctl %X task %X/%X %s", cnt, keys,
             vary[0] ? vary : "none", kUiWhyLog, why, s->flow, s->nc, (int)s->lock, s->ctrlMode, s->task, s->taskVt, pl);
}
// A change of the live key: snapshot of the inputs, then the flap check over the last kUiFlapMs.
static void UiChange(BYTE key, const char* why, DWORD now) {
    UiSnap& s = g_ui.ring[g_ui.head];
    UiSnapRead(&s);
    s.ms = now;
    s.key = key;
    s.whyHash = UiHash(why);
    strncpy_s(s.why, sizeof(s.why), why ? why : "", _TRUNCATE);
    g_ui.head = (g_ui.head + 1) % kUiRing;
    if (g_ui.n < kUiRing) g_ui.n++;
    int cnt = 0;
    while (cnt < g_ui.n && now - g_ui.ring[(g_ui.head - 1 - cnt + kUiRing) % kUiRing].ms <= kUiFlapMs) cnt++;
    if (cnt < kUiFlapN || (g_ui.logged && now - g_ui.lastLog < kUiFlapLogMs)) return;
    g_ui.logged = true;
    g_ui.lastLog = now;
    UiFlapLog(cnt);
}
// The key the section shows this frame (header above).
static BYTE UiShow(BYTE key, const char* why) {
    const DWORD now = GetTickCount();
    if (why) strncpy_s(g_ui.why, sizeof(g_ui.why), why, _TRUNCATE);
    if (!g_ui.init || now - g_ui.lastDraw > kUiGapMs) {
        g_ui.init = true;
        g_ui.live = g_ui.shown = g_ui.cand = key;
        g_ui.candFrames = g_ui.head = g_ui.n = 0;
        g_ui.lastDraw = now;
        return key;
    }
    g_ui.lastDraw = now;
    if (key != g_ui.live) {
        g_ui.live = key;
        UiChange(key, why, now);
    }
    if (key == g_ui.shown) {
        g_ui.candFrames = 0;
    } else {
        if (key != g_ui.cand) { g_ui.cand = key; g_ui.candFrames = 0; }
        if (++g_ui.candFrames >= kUiHoldFrames) { g_ui.shown = key; g_ui.candFrames = 0; }
    }
    return g_ui.shown;
}

void GPRdvDrawSection() {
    ImGui::SeparatorText("Drive RDV");
    if (!SigsOk()) ImGui::TextColored(kBadC, "Drive RDV refused: %s", g_sigWhy);
    // live state of this frame (the key, the flap detector, the refusal text)
    const bool on = g_s.state == RS_ON || g_s.state == RS_ATTACHING;
    const bool stock = !on && StockPresent(); // Darwin is in the game's own RDV (e.g. m_rdv1 / m_rdv2)
    const bool leave = on || stock;
    char wb[200];
    const char* why = RequestWhy(leave ? 2 : 1, wb, sizeof(wb));
    if (why && !why[0]) why = NULL;
    const int st = g_s.state >= 0 && g_s.state <= RS_ENDING ? g_s.state : 0;
    // shown state: label, status, enabled state and hint follow the key once it held for kUiHoldFrames frames
    const BYTE shown = UiShow(UiKey(on, stock, why != NULL, g_req.kind, st), why);
    const bool sOn = (shown & 1) != 0, sStock = (shown & 2) != 0, sDisabled = (shown & 4) != 0;
    const int sReq = (shown >> 3) & 3, sSt = (shown >> 5) & 7;
    char lbl[48];
    _snprintf_s(lbl, sizeof(lbl), _TRUNCATE, "%s###rdvbtn", sOn ? "Leave RDV" : sStock ? "Leave the game's RDV" : "Drive RDV");
    const float w = ImGui::CalcTextSize("Leave the game's RDV  ").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::BeginDisabled(sDisabled);
    const bool pressed = ImGui::Button(lbl, ImVec2(w, 0.0f));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (sDisabled) ImGui::SetTooltip("%s", g_ui.why);
        else if (sOn) ImGui::SetTooltip("Leave the RDV of Drive RDV: the engine removes the vehicle; Darwin's collision shape,\n"
                                        "helmet and Saberlizer overlay are put back, the RDV smoke and effects deleted, his\n"
                                        "weapons checked against his gadgets (a missing Plasma Gun gadget is rebuilt).");
        else if (sStock) ImGui::SetTooltip("Leave the game's own RDV (the RDV level's): Darwin continues on foot with his own\n"
                                           "collision shape and helmet; the RDV smoke and effects are deleted. His weapons are\n"
                                           "checked against his gadgets: a missing Plasma Gun gadget is rebuilt with the game's own\n"
                                           "recipe. The checkbox decides whether a respawn puts him back in the RDV.");
        else ImGui::SetTooltip("Darwin drives the RDV vehicle here (free movement, no rails). Darwin only, on the ground,\n"
                               "in the normal camera. Gives 50 missile ammo. The first use loads the RDV file (short hitch).\n"
                               "A fall (more than 20 units below the last floor contact, or through the floor) or a death\n"
                               "leaves the RDV; after a fall Darwin is put back on the floor at the last floor contact\n"
                               "(no floor found there: where the drive began).");
    }
    if (pressed) { // the action the label names; GPRdvRequest refuses it when the live state does not allow it
        const bool sLeave = sOn || sStock;
        const char* r = GPRdvRequest(sLeave ? 2 : 1, g_uiKeep, false);
        if (r) Note(RM_BAD, true, "%s refused: %s", sLeave ? "Leave RDV" : "Drive RDV", r);
    }
    ImGui::SameLine();
    const int ss = sSt <= RS_ENDING ? sSt : 0;
    ImGui::TextColored(sReq ? kWarnC : ss == RS_ON ? kGoodC : ss == RS_OFF ? kDimC : kWarnC, "%s",
                       sReq ? "waiting for the game tick" : ss == RS_OFF && sStock ? "in the game's RDV" : kStateName[ss]);
    ImGui::SameLine();
    ImGui::BeginDisabled(ss != RS_OFF || sReq != 0);
    ImGui::Checkbox("Back in the RDV after a death###rdvkeep", &g_uiKeep);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Drive RDV: on = the respawn recreates the RDV (h+0x26D0 = 1, set again after checkpoints;\n"
                          "experimental). Off: a death returns Darwin on foot. Applies to the next Drive RDV.\n"
                          "Leave the game's RDV: off writes h+0x26D0 = 0, so the respawn reset does not recreate it;\n"
                          "on leaves it. On an RDV level a checkpoint sets it again, and a respawn at an RDV start point\n"
                          "builds the RDV either way.");
    if (sStock) // the game drives its own RDV with its own controls: DriveInput acts only on a Drive RDV session
        ImGui::TextColored(kDimC, "The game's own RDV controls apply; hold the right mouse button to paint targets, release to fire.");
    else
        ImGui::TextColored(kDimC, "W drives, S brakes, A / D turn; hold the right mouse button to paint targets, release to fire.");
    if (g_msg[0])
        ImGui::TextColored(g_msgKind == RM_BAD ? kBadC : g_msgKind == RM_WARN ? kWarnC : g_msgKind == RM_GOOD ? kGoodC : kDimC, "%s", g_msg);
}
