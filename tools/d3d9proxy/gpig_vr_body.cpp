// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN VR: Darwin's visible body in first person (contract: gpig_vr.h).
// The engine (2009-06-04 Steam build; each fact used below is a signature row of kVrBodySigs):
//   Darwin's item -> animator ([item+0x13C] - 4) -> EXItemRender_SkinAnim ([animator+0x118]): 35 bones, model matrices at
//   +0x3C (64 bytes each, row vectors, rows right / up / forward / translation), the "computed" bits +0x144, the per-pass
//   enable byte +0x0F (bit 1 = shadow pre-pass, bit 3 = main traversal), the instance of a pass [+0x98 + slot x 4] (slot =
//   byte +0x18 + pass index) with the 128-bit mesh mask at +0x00. His model has 6 skinned mesh segments (bit k = segment
//   k, each checked by its object hash): 0 the whole body with the head, 1 a head-region piece, 2 / 3 the hand pieces,
//   4 a small piece above the eyes, 5 a torso piece. The skin draw 0x6800BF, called right after the queue in each pass
//   that draws Darwin, skips a segment whose mask bit is set (test 0x680262).
//   The skeleton is built in the first pass of the frame that draws Darwin and that his renderer enables: the shadow
//   pre-pass (XGameWnd slot 12) when shadows run, else the world pass; the post-skeleton callback then places his gadgets
//   (the gadget pass 0x593440). Segments 0, 4, 5 are skinned on the GPU from a palette built at each flush from the live
//   matrix array (inside the eye loop), segments 1..3 on the CPU at queue time.
// What this unit does:
//   Plan (VrBodyPlan, from VrFpFrame after the eye anchor and before first person's hide list): the model checks and this
//   frame's decisions: the effective mode, Darwin's hide-list entry (unconditional bit 0, or conditional: only on a pass
//   the world-pass step flags), the mesh-mask bits, the bones to collapse, the shadow decision, the gadget rules by joint.
//   Mesh mask (R7 world pass, VrBodyWorldPassPre / Post): the mode's segment bits ORed into the world pass's instance mask
//   around the scene build, put back after it where the dword holds ours. A mask the engine rebuilds inside the traversal
//   (a dirty slot bit, a new geometry handle) would wipe ours: that pass takes first person's bit-0 hide instead. The
//   rebuild check runs in the first pass of the frame that draws Darwin (0x68291D: instance +0x50 vs the frame counter
//   [0xAA75F0]), right after a level-of-detail pick that can rewrite the instance's built handle (0x6829A6); that switch
//   is not predicted: it wipes the mask for one frame (counted: mask.wipes in R7, shadowWrap.wipes in the shadow wrap).
//   Head collapse (headless, eye loop R5 .. R4): rows 0..2 of the head subtree's matrices are zeroed and row 3 is set to
//   the neck joint's origin (every bind vector has w = 0, so a vertex fully weighted to those bones lands on that point);
//   the caster flush inside each eye scene (O1, call 0x65665C at 0x65782A) runs with the stock matrices, so the shadow
//   keeps its head; the matrices go back after eye 1. Backstops at the end of the XR frame, at the top of the TICK and at
//   Present: no update code reads a collapsed bone.
//   Shadow (FpShadow=auto, XGameWnd slot 12 dword 0x6F925C): while Darwin is hidden for the whole frame (his entry
//   unconditional and the world pass R7 armed without a latched fault, so first person's hide list applies), his 6 mask
//   bits are set and the hidden gadget items get WORD +0x10 bit 0x10 around the shadow pre-pass; the pre-pass builds his
//   skeleton all the same (the mask only skips the draw).
//   Flat test (FpBodyFlatTest=1, VR not running): the mask at Present, the collapse after the post-skeleton gadget pass
//   (W2, call 0x593440 at 0x53428E), both back at the next TICK (Hook_Tick, before its flow test); the collapse only while
//   the TICK hook is installed; O1 keeps the shadow's head; gadgets are not hidden.
// Every read and write of game memory sits in a function-local SEH block; each thunk calls its stock function exactly
// once, outside every __try. A write's restore record is in the file state before the write, with each matrix marked
// when this unit writes it, so an exception part-way puts back exactly the words written. Restores are
// compare-before-write. Patch bytes change only at Present, at release and at detach. Threads: the game's main thread
// only (Present, the TICK, the F1 frame end, the render thunks).
#include "gpig_vr.h"
#include "gpig_internal.h"
#include <stdio.h>
#include <string.h>

#if !defined(_M_IX86)
#error "x86 only"
#endif

// ============================================================================================
// VB1. Engine addresses and the expected model
// ============================================================================================
static const DWORD kDarwinPtr = 0x009128DC, kWndPtr = 0x00912784, kFlowPtr = 0x009159C4;
static const DWORD kSkinDrawFlag = 0x0090E90E; // BYTE: 1 = the skin draw (mask test) runs after the queue (0x683341)
static const DWORD kXItemVt = 0x006F947C, kAnimVt = 0x0070BBD4, kRendVt = 0x008A983C, kGeoVt = 0x007208EC,
                   kGPigHandlerVt = 0x0070C31C;
// item, animator, renderer
static const DWORD kItFlags = 0x10, kItAnimNode = 0x13C, kItHandler = 0x144, kItEnv = 0xF8, kItEnvCaster = 0x4;
static const DWORD kAnRend = 0x118;
static const DWORD kRdDirtyA = 0x0C, kRdDirtyB = 0x0D, kRdPassEn = 0x0F, kRdBuilt = 0x10, kRdPassSlot = 0x18,
                   kRdHandle = 0x1C, kRdNodes = 0x2C, kRdBones = 0x30, kRdMats = 0x3C, kRdInstArr = 0x98, kRdMatBits = 0x144;
static const DWORD kNodeSize = 0x48, kNodeParent = 0x0A, kMatSize = 0x40;
// pass index of the per-pass bytes (0x68327A: 1 = the shadow pre-pass, 3 = the main traversal)
static const UINT kPassShadow = 1, kPassMain = 3;
static const BYTE kPassEnShadow = 0x02, kPassEnMain = 0x08;
// instance: mask +0x00..+0x0F; built handle +0x2C and current handle +0x3C, each {file, index, gen, entry}
static const DWORD kInMask = 0x00, kInBuilt = 0x2C, kInHandle = 0x3C;
static const DWORD kHdGen = 0x8, kHdEntry = 0xC, kFileGen = 0x28, kFileObjs = 0x24, kEntryGeo = 0xC;
// geometry (EXGeoAnimSkin): bones, joint table (self-relative), skinned / morph / rigid segment counts, segment list
static const DWORD kGeBones = 0x04, kGeJoints = 0x5C, kGeSkinN = 0x68, kGeSegs = 0x6C, kGeMorphN = 0x70, kGeRigidN = 0x78;
static const DWORD kSegSize = 0x14, kSegObj = 0x0C, kSegMorph = 0x10;
// object table of the geometry file: +0x50 count (WORD), +0x54 self-relative entries of 0x14 bytes, +0x00 hash
static const DWORD kObCount = 0x50, kObRel = 0x54, kObSize = 0x14;
// gadgets: handler +0x514 = gadget set; the set's owner check
static const DWORD kHdGadgets = 0x514;
static const DWORD kWnFlags = 0x70, kWnShadows = 0x00040000;

static const UINT kBoneN = 35, kSegN = 6;
static const DWORD kSegHash[kSegN] = {0x0200070B, 0x02000342, 0x0200033B, 0x0200033C, 0x82000012, 0x82000013};
// joints the unit reads (VBJ_* order): weapon point, head, left attachment point, right hand, left hand, back
enum { VBJ_HAND = 0, VBJ_HEAD, VBJ_LATT, VBJ_RHAND, VBJ_LHAND, VBJ_BACK, VBJ_N };
static const WORD kJointKey[VBJ_N] = {0x007C, 0x0009, 0x002F, 0x007B, 0x002E, 0x002A};
static const DWORD kJointHand = 0x0E00007C, kJointBack = 0x0E00002A; // gadget +0x620 ids of the hand and back joints
// expected bone sets: head subtree 6..11 onto the neck joint 5; arms (upper arm and below) 20..25 / 13..18
static const unsigned long long kHeadSet = 0xFC0ull;
static const UINT kNeckExpect = 5;
static const DWORD kArmRSet = 0x03F00000, kArmLSet = 0x0007E000;
static const BYTE kCpuSegsExpect = 0x0E;
// mesh-mask bits per mode: hands = everything but the two hand pieces; headless = the head-region pieces
static const BYTE kBitsHands = 0x33, kBitsHeadless = 0x12, kBitsAll = 0x3F;
enum { VB_EDIT_MAX = 8, VB_SH_MAX = 16 };

// ============================================================================================
// VB2. Signatures (part VB_CORE: a mismatch keeps the body off for the process; VRBP_*: only that part). The data rows sit
// at or above 0x6F2000, the rest is code; no row covers a patched byte.
// ============================================================================================
enum { VB_CORE = -1 };
struct VbSig { const char* name; DWORD addr; const char* bytes; int part; };
static const VbSig kVrBodySigs[] = {
    // core: EXItem::Render's bit-0 test, the pass index and the per-pass enable byte, XItem vt+0x30 (the shadow walk's
    // render call reaches EXItem::Render), the joint lookup (geometry +0x5C: {u16 bone, u16 key} until key 0xFFFF), the
    // matrix getter (bit i of +0x144 -> +0x3C + i x 64), the geometry resolver (entry while [file+0x28] == gen; entry+0xC =
    // geometry), the object table (+0x50 count, +0x54 self-relative entries), the segment list (+0x6C self-relative) and
    // the gadget joint (gadget +0x620)
    {"VB_ItemBit0", 0x0062B7ED, "F6 46 10 01 8D BE 88 00 00 00 74 7F", VB_CORE},
    {"VB_PassIndex", 0x0068327A, "A0 58 B0 99 00 A8 04 6A 03 59", VB_CORE},
    {"VB_PassEnable", 0x00683292, "8B 7D 08 B0 01 D2 E0 84 46 0F 0F 84 B9 00 00 00", VB_CORE},
    {"VB_D_XItemVt12", 0x006F94AC, "90 0E 47 00", VB_CORE},
    {"VB_JointTable", 0x0067FBBE, "E8 81 24 F9 FF 85 C0 74 05 8B 40 0C EB 02 33 C0 85 C0 74 26 8B 48 5C 85 C9 75 04 33 C0 EB 10 "
                                  "8D 44 01 5C", VB_CORE},
    {"VB_JointWalk", 0x0067FBE3, "66 3B 4C 24 08 74 14", VB_CORE},
    {"VB_MatGetBit", 0x0067D694, "56 FF 74 24 08 8B F1 8D 8E 44 01 00 00 E8 8A 3A E2 FF 85 C0 74 0A", VB_CORE},
    {"VB_MatGet", 0x0067D6AA, "8B 44 24 08 C1 E0 06 03 46 3C", VB_CORE},
    {"VB_Resolve", 0x00612026, "8B 01 85 C0 75 04 21 41 0C C3 8B 50 28 39 51 08 75 04 8B 41 0C C3 52 50 E8 AA FF FF FF C3 8B 01 "
                               "85 C0 74 1E 8B 51 08 3B 50 28 75 04 8B 41 0C C3 8B 40 24 85 C0 74 0B FF 71 04 8B C8 E8 09",
     VB_CORE},
    {"VB_ObjTable", 0x00434280, "8B 44 24 04 56 8D 71 50 6A 14 56 50 E8 DB E7 1E 00 83 C4 0C 85 C0 7D 06 33 C0 5E C2 04 00 8B 4E "
                                "04 85 C9 75 0A 8D 14 80 8D 04 91", VB_CORE},
    {"VB_SegList", 0x00697668, "8B 43 6C 85 C0 75 04 33 D2 EB 04 8D 54 03 6C", VB_CORE},
    {"VB_AttachJoint", 0x00590C8D, "57 8B BE 20 06 00 00 6A 01 8D 4C 24 70 51 57 8B C8 E8 3D 4B FA FF", VB_CORE},
    // mask: the pass's slot / instance, the skin draw's mask test, the mask builder (instance mask cleared, the hash of a
    // segment = object table entry (segment +0x0C & 0xFFFFFF) +0x00), the rebuild test (instance handle +0x2C / +0x30 vs
    // +0x3C / +0x40, slot bit of +0x0C, +0x0D), the skin draw behind byte [0x90E90E]
    {"VB_GeoSlot", 0x0067FAFD, "89 5F 50 8B 06 89 47 54 5F 5E 5B C2 08 00", VRBP_MASK},
    {"VB_MaskTest", 0x00680262, "FF 75 6C 8B 4F 54 E8 C3 0E E2 FF 85 C0 0F 85 83 00 00 00", VRBP_MASK},
    {"VB_MaskBuild", 0x0067FEC5, "55 8B EC 83 EC 24 53 57 8B D9 8B 7B 54 33 C0 AB AB AB AB", VRBP_MASK},
    {"VB_MaskGeo", 0x0067FEE6, "8B 43 54 8D 48 3C 8B 01 3B C7 74 08 8B 40 24", VRBP_MASK},
    {"VB_MaskHash", 0x0067FFB5, "8B 00 8B 4D E4 25 FF FF FF 00 6B C0 14 39 14 08", VRBP_MASK},
    {"VB_MaskHandle", 0x00681C71, "8B BC 83 98 00 00 00 8D 47 2C 8B 08 8D 77 3C 3B 0E C6 45 FF 00 89 45 F8 75 0C 8B 40 04 3B 46 04 "
                                  "75 04 33 D2 EB 03 33 D2 42", VRBP_MASK},
    {"VB_MaskSlotBit", 0x00681C9A, "8B 4B 50 B0 01 D2 E0 22 43 0C 0A C2", VRBP_MASK},
    {"VB_MaskDirty", 0x00681D64, "0F B6 53 0D 23 CA 0B C8 74 13 8B CB E8 50 E1 FF FF", VRBP_MASK},
    {"VB_SkinDraw", 0x00683341, "80 3D 0E E9 90 00 01 75 08 57 8B CE E8 6D CD FF FF", VRBP_MASK},
    // edit: O1's call site (thiscall wnd, the caster flush 0x65665C) between its context and tail, the palette reads of
    // the live array at flush (both paths) and the upload, the skeleton build (0xF5 fill, build, callback, +0x10 = 1) and
    // its gate, the queue, the CPU skin path (segment +0x10 >= 0 or record +0x0C bit 0), its stamp, the flush skip
    {"VB_O1_Ctx", 0x00657820, "E8 BF D4 00 00 83 C4 10 8B CE E8", VRBP_EDIT},
    {"VB_O1_Tail", 0x0065782F, "8D 86 88 01 00 00 50 8B CE E8 20 F2 FF FF", VRBP_EDIT},
    {"VB_PaletteRead", 0x00695F3D, "A1 C4 5D AA 00 8B 40 04 8B 40 3C 89 45 F0 8B 45 10 8B 88 EC 02 00 00 89", VRBP_EDIT},
    {"VB_PaletteRead2", 0x00696274, "A1 C4 5D AA 00 8B 40 04 8B 40 3C 89 45 F0 8B 45 10 8B 88 EC 02 00 00 8B", VRBP_EDIT},
    {"VB_PaletteUp", 0x00695FBA, "8B 04 9D C0 DF 90 00 8B 4D E4 8B 11 6A 03 8D 75 94 56 83 C0 33 50 51 FF 92 78 01 00 00", VRBP_EDIT},
    {"VB_BuildFill", 0x0067D6C8, "8B 46 30 C1 E0 06 50 68 F5 00 00 00 FF 76 3C E8", VRBP_EDIT},
    {"VB_BuildCb", 0x0067D6E7, "E8 7A 24 00 00 8B 46 08 85 C0 74 07 56 6A 01 FF D0 59 59 5F C6 46 10 01", VRBP_EDIT},
    {"VB_RenderBuild", 0x00683304, "38 5E 10 75 0C 38 5E 11 74 07 8B CE E8 A3 A3 FF FF", VRBP_EDIT},
    {"VB_Queue", 0x00683315, "F6 05 58 B0 99 00 02 74 34 8B 4E 50 B0 01 D2 E0 84 46 0E 75 0A 53 8B CE E8 C3 42 01 00", VRBP_EDIT},
    {"VB_CpuSkin", 0x00697759, "83 7B 10 00 7C 04 C6 45 7C 01 80 7D 7C 00 75 20 8B 45 6C F6 40 0C 01 75 17", VRBP_EDIT},
    {"VB_CpuStamp", 0x006973B4, "8B 45 10 83 48 0C 01 8B 0D F0 75 AA 00 89 48 28", VRBP_EDIT},
    {"VB_FlushSkip", 0x00696364, "8B 47 08 F6 40 0C 01 0F 85 89 01 00 00", VRBP_EDIT},
    // shadow: the shadow pre-pass (slot 12: wnd+0x70 bit 0x40000 gate, plain ret), the caster walk's bit-0x10-only test and
    // its render call, the display walk's slot 12 before slot 16
    {"VB_SH_Head", 0x00621B5E, "56 8B F1 F7 46 70 00 00 04 00 74 31", VRBP_SHADOW},
    {"VB_SH_Tail", 0x00621B94, "C6 05 5F B0 99 00 00 5E C3", VRBP_SHADOW},
    {"VB_SH_Walk", 0x0060DA84, "F6 46 10 10 75 4F", VRBP_SHADOW},
    {"VB_SH_Render", 0x0060DAC2, "8B 16 8D 43 5C 50 8D 45 B4 50 8B CE FF 52 30", VRBP_SHADOW},
    {"VB_SH_Order", 0x00638FC1, "8B 06 8B CE FF 50 30 8B 06 8B CE 5E FF 60 40", VRBP_SHADOW},
    // flat: W2's call site in the post-skeleton pass 0x534270 (the motor pass, then the gadget pass on handler+0x514), the
    // gadget pass (thiscall gs, plain ret), its loop, XItemHandler_GPig vt+0xF8 = 0x534270 (data)
    {"VB_PostSkel", 0x00534270, "8B 44 24 04 56 8B F1 50 8D 8E C0 04 00 00 E8 BD 55 F8 FF", VRBP_FLAT},
    {"VB_W2_Ctx", 0x00534283, "8B 8E 14 05 00 00 85 C9 5E 74 05 E8", VRBP_FLAT},
    {"VB_W2_Tail", 0x00534293, "C2 04 00 CC CC CC CC CC CC CC CC CC CC 53 56 8B 74 24 0C", VRBP_FLAT},
    {"VB_GadgetPass", 0x00593440, "56 57 8B F9 E8 B7 FF FF FF 33 F6 39 77 14 7E 18 8B 47 18 8B 0C B0 8B 11 8B 82 00 01 00 00 FF D0 "
                                  "83 C6 01 3B 77 14 7C E8 5F 5E C3", VRBP_FLAT},
    {"VB_GadgetLoop", 0x00593424, "8B 4F 18 8B 0C B1 8B 11 8B 82 F8 00 00 00 FF D0", VRBP_FLAT},
    {"VB_D_GPigVtF8", 0x0070C414, "70 42 53 00", VRBP_FLAT},
};
static const UINT kSigN = (UINT)(sizeof(kVrBodySigs) / sizeof(kVrBodySigs[0]));

// ============================================================================================
// VB3. Patch sites (armed at Present, compare-before-write; rel32 sites: the 4 bytes after the E8; SH: the dword)
// ============================================================================================
static DWORD __fastcall VrThunk_CasterFlush(void* wnd, void* edx);
static DWORD __fastcall VrThunk_ShadowPre(void* wnd, void* edx);
static DWORD __fastcall VrThunk_Attach(void* gs, void* edx);
typedef DWORD(__fastcall* VbThis_t)(void* self, void* edx); // thiscall, no stack arguments, plain ret
static const VbThis_t o_CasterFlush = (VbThis_t)0x0065665C;
static const VbThis_t o_ShadowPre = (VbThis_t)0x00621B5E;
static const VbThis_t o_GadgetPass = (VbThis_t)0x00593440;
struct VbSite { const char* id; DWORD addr; BYTE n; BYTE stock[5]; DWORD stockTarget; void* thunk; bool data; int part;
                const char* role; };
static const VbSite kVrBodySites[VRBSITE_N] = {
    {"O1", 0x0065782A, 5, {0xE8, 0x2D, 0xEE, 0xFF, 0xFF}, 0x0065665C, (void*)&VrThunk_CasterFlush, false, VRBP_EDIT,
     "the eye scene's caster flush sees the stock skeleton"},
    {"SH", 0x006F925C, 4, {0x5E, 0x1B, 0x62, 0x00, 0x00}, 0x00621B5E, (void*)&VrThunk_ShadowPre, true, VRBP_SHADOW,
     "XGameWnd slot 12: the shadow pre-pass wrap"},
    {"W2", 0x0053428E, 5, {0xE8, 0xAD, 0xF1, 0x05, 0x00}, 0x00593440, (void*)&VrThunk_Attach, false, VRBP_FLAT,
     "the flat test's edits after the gadget pass"},
};

// ============================================================================================
// VB4. File state (main thread only)
// ============================================================================================
struct VbModel {             // the model checks of the plan (the derived part cached per item / renderer / geometry)
    bool ok; char why[96];
    DWORD d, anim, rend, inst, geo, file, gen, mats, nodes;
    BYTE slot, passEn, buildPass, cpuSegs;
    bool skinDraw, headOk;
    BYTE jointBone[VBJ_N];   // 0xFF = not in the joint table
    WORD parent[kBoneN];
    unsigned long long head; UINT neck; DWORD armR, armL; DWORD segHash[kSegN];
};
struct VbFrame {             // this Present's decisions (VrBodyPlan; the flat test fills its own in VrBodyFrame)
    bool owns, fours;
    UINT mode;               // effective VRFB_*
    int entry;               // VRBD_*
    BYTE maskBits;
    unsigned long long editSet, headPart; // bones to collapse; those that collapse onto the neck (the rest onto themselves)
    bool shadowWant;
    char why[96];
};
struct VbMask { bool applied; DWORD inst, before, wrote; };
enum { VBE_NONE = 0, VBE_B, VBE_FLAT };
struct VbEdit {              // the bone edits held in the array (window B in the eye loop, or the flat test)
    int kind; DWORD rend, mats, wnd;
    UINT n; BYTE bone[VB_EDIT_MAX], point[VB_EDIT_MAX]; bool swapped[VB_EDIT_MAX];
    bool wrote[VB_EDIT_MAX]; // this unit wrote ours over saved[i] (a bone that held ours already has no saved copy)
    DWORD saved[VB_EDIT_MAX][16], ours[VB_EDIT_MAX][16];
};
struct VbShadow { bool applied; VbMask mask; UINT n; DWORD item[VB_SH_MAX]; WORD wrote[VB_SH_MAX]; };

static VrBodyStatus s_bs;            // published to g_vr.body
static int s_state = VRBS_OFF;
static VbModel s_model;
static VbFrame s_fr;
static DWORD s_planSeq, s_frameSeq;  // VrBodyPlan calls / the plan VrBodyFrame consumed
static VbFrame s_flat;               // the flat test's decisions
static bool s_flatEdits;             // the W2 thunk writes the flat edits this frame
static VbMask s_mask;                // the world pass's mask (R7)
static VbMask s_flatMask[2];         // the flat test's masks (main / shadow pass instance)
static VbEdit s_ed;
static VbShadow s_sh;
static bool s_r7Drawn;               // this frame's world pass drew Darwin with the mask (the eye loop may collapse)
static bool s_exc; static const char* s_excWhere;
static bool s_faulted; static UINT s_faultEnters; static bool s_flatSeenOff; static bool s_faultLogged;
static bool s_siteForeign[VRBSITE_N];
static bool s_everPatched;
static DWORD s_pubTick; static int s_pubState = -1;
static DWORD s_stint;                // g_vr.mode.enters (+ flat runs) of the log-once flags
static bool s_changedLogged, s_backstopLogged;
static const char* s_backstopWhere;
static UINT s_logMode = 0xFFFF; static BYTE s_logBuild = 0xFF, s_logCpu = 0xFF;
static DWORD s_failLogD; static char s_failLogWhy[96];
struct VbSum { DWORD tick, mp, mw, mf, ew, er, o1, ch, sk, sp, sm, sg, bs; };
static VbSum s_sum;

// ============================================================================================
// VB5. SEH-guarded game memory access (no game call inside). 1 = done, 0 = not readable, -1 = exception
// ============================================================================================
static void VbCopy(char* dst, size_t cap, const char* src) {
    if (dst && cap) _snprintf_s(dst, cap, _TRUNCATE, "%s", src ? src : "");
}
static void VbExc(const char* where) {
    if (!s_exc) s_excWhere = where;
    s_exc = true;
}
static int BRd32(DWORD a, DWORD* v) {
    __try {
        if (!a || !Readable((const void*)a, 4)) return 0;
        *v = Rd(a);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int BRd16(DWORD a, WORD* v) {
    __try {
        if (!a || !Readable((const void*)a, 2)) return 0;
        *v = *(const volatile WORD*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int BRd8(DWORD a, BYTE* v) {
    __try {
        if (!a || !Readable((const void*)a, 1)) return 0;
        *v = *(const volatile BYTE*)a;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static bool Rd32(DWORD a, DWORD* v, const char* where) {
    const int r = BRd32(a, v);
    if (r < 0) VbExc(where);
    return r > 0;
}
static bool Rd16(DWORD a, WORD* v, const char* where) {
    const int r = BRd16(a, v);
    if (r < 0) VbExc(where);
    return r > 0;
}
static bool Rd8(DWORD a, BYTE* v, const char* where) {
    const int r = BRd8(a, v);
    if (r < 0) VbExc(where);
    return r > 0;
}
static bool VbIsGameWnd(void* wnd) {
    DWORD gw = 0;
    return wnd && BRd32(kWndPtr, &gw) > 0 && gw == (DWORD)wnd;
}

// ============================================================================================
// VB6. Pure functions (no game access; mirrored by the local numeric harness)
// ============================================================================================
// The subtree of bone b: b and every bone whose parent chain reaches b (parent 0xFFFF = root); n <= 64
static unsigned long long VbSubtree(const WORD* parent, UINT n, UINT b) {
    unsigned long long set = 0;
    if (b >= n || n > 64) return 0;
    for (UINT i = 0; i < n; i++) {
        UINT k = i, steps = 0;
        while (k < n && k != b && steps++ <= n) k = parent[k] == 0xFFFF ? n : parent[k];
        if (k == b) set |= 1ull << i;
    }
    return set;
}
// The bones of an edit set in index order with their collapse points: a bone of headPart collapses onto the neck, any
// other onto its own origin. Returns the count (at most VB_EDIT_MAX).
static UINT VbEditList(unsigned long long set, unsigned long long headPart, UINT neck, BYTE* bone, BYTE* point) {
    UINT n = 0;
    for (UINT b = 0; b < kBoneN && n < VB_EDIT_MAX; b++) {
        if (!((set >> b) & 1ull)) continue;
        bone[n] = (BYTE)b;
        point[n] = (BYTE)(((headPart >> b) & 1ull) ? neck : b);
        n++;
    }
    return n;
}
// The collapse matrix: rows 0..2 zero, row 3 = the point bone's row 3 as stored (x, y, z, w). The palette the engine builds
// from it at flush is [0; 0; 0; row 3 - b x 0] = [0; 0; 0; row 3]: every vertex fully weighted to the bone lands on the point.
static void VbCollapse(const DWORD point[16], DWORD out[16]) {
    for (int i = 0; i < 12; i++) out[i] = 0;
    for (int i = 12; i < 16; i++) out[i] = point[i];
}
// The joint table walk of 0x67FBAB: {u16 bone, u16 key} pairs until key 0xFFFF; the bone of key, or -1
static int VbJointBone(const WORD* pairs, UINT maxPairs, WORD key) {
    for (UINT i = 0; i < maxPairs; i++) {
        const WORD k = pairs[2 * i + 1];
        if (k == 0xFFFF) return -1;
        if (k == key) return (int)pairs[2 * i];
    }
    return -1;
}
// The edit operations on the matrix array (mats = 35 x 64 bytes). Write: ours[] computed from the array's point rows, then
// each bone's matrix saved, the bone marked written and ours written. A bone that holds ours is left: marked with its
// saved copy when an earlier write of the frame put ours there (carried over), else unmarked (that value is the engine's,
// nothing to put back).
static void VbEditBuild(VbEdit* e, const BYTE* mats) {
    for (UINT i = 0; i < e->n; i++) VbCollapse((const DWORD*)(mats + e->point[i] * kMatSize), e->ours[i]);
}
static void VbEditWriteRaw(VbEdit* e, BYTE* mats) {
    for (UINT i = 0; i < e->n; i++) {
        DWORD* m = (DWORD*)(mats + e->bone[i] * kMatSize);
        e->swapped[i] = false;
        if (!memcmp(m, e->ours[i], kMatSize)) continue;
        memcpy(e->saved[i], m, kMatSize);
        e->wrote[i] = true;
        memcpy(m, e->ours[i], kMatSize);
    }
}
// Swap for the caster flush (written bones only): toStock = the saved matrices back where the array holds ours (marked
// swapped); else ours again where the array holds the saved values of a swapped bone. Returns the written bones the array
// did not hold as expected.
static UINT VbEditSwapRaw(VbEdit* e, BYTE* mats, bool toStock) {
    UINT odd = 0;
    for (UINT i = 0; i < e->n; i++) {
        DWORD* m = (DWORD*)(mats + e->bone[i] * kMatSize);
        if (!e->wrote[i]) {
            e->swapped[i] = false;
            continue;
        }
        if (toStock) {
            if (!memcmp(m, e->ours[i], kMatSize)) {
                memcpy(m, e->saved[i], kMatSize);
                e->swapped[i] = true;
            } else odd++;
        } else if (e->swapped[i]) {
            if (!memcmp(m, e->saved[i], kMatSize)) memcpy(m, e->ours[i], kMatSize);
            else odd++;
            e->swapped[i] = false;
        }
    }
    return odd;
}
// Restore (written bones only): the saved matrices back where the array holds ours (a bone between the caster swaps counts
// as ours); the marks cleared. Returns the written bones the array did not hold ours for (left as they are: the engine
// rebuilt them).
static UINT VbEditRestoreRaw(VbEdit* e, BYTE* mats) {
    UINT changed = 0;
    for (UINT i = 0; i < e->n; i++) {
        DWORD* m = (DWORD*)(mats + e->bone[i] * kMatSize);
        const bool wrote = e->wrote[i], swapped = e->swapped[i];
        e->wrote[i] = e->swapped[i] = false;
        if (!wrote || (swapped && !memcmp(m, e->saved[i], kMatSize))) continue;
        if (!memcmp(m, e->ours[i], kMatSize)) memcpy(m, e->saved[i], kMatSize);
        else changed++;
    }
    return changed;
}

// ============================================================================================
// VB7. Names, status, faults
// ============================================================================================
const char* VrBodyModeName(UINT v) {
    return v == VRFB_OFF ? "off" : v == VRFB_HANDS ? "hands" : v == VRFB_HEADLESS ? "headless" : "?";
}
const char* VrBodyShadowName(UINT v) { return v == VRFSH_AUTO ? "auto" : v == VRFSH_STOCK ? "stock" : "?"; }
const char* VrBodyStateName(int st) {
    static const char* const k[VRBS_COUNT] = {"off", "idle", "active", "flat"};
    return st >= 0 && st < VRBS_COUNT ? k[st] : "?";
}
const char* VrBodyEntryName(int e) { return e == VRBD_UNCOND ? "hidden" : e == VRBD_COND ? "drawn" : "stock"; }

static void VbPublish(bool force) {
    const DWORD now = GetTickCount();
    if (!force && s_state == s_pubState && now - s_pubTick < 100) return;
    s_pubTick = now;
    s_pubState = s_state;
    s_bs.state = s_state;
    VrLock();
    g_vr.body = s_bs;
    VrUnlock();
}
static void VbRestoreAll(const char* where, bool backstop);
// An exception in our own code (a thunk, a plan read): the latch, everything ours back (memory writes only), the sites
// disarmed at the next Present; the next Enter VR (or the flat test off and on) re-arms
static void VbFault(const char* where) {
    if (!s_faulted) {
        s_faulted = true;
        s_faultLogged = false;
        s_bs.faults++;
        VbCopy(s_bs.faultWhere, sizeof(s_bs.faultWhere), where ? where : "?");
        s_faultEnters = g_vr.mode.enters;
        s_flatSeenOff = false;
    }
    s_bs.faulted = true;
    VbRestoreAll(NULL, false);
}
static bool VbFaultHolds() {
    if (!s_faulted) return false;
    if (!g_vr.cfg.fpBodyFlat) s_flatSeenOff = true;
    if (g_vr.mode.enters == s_faultEnters && !(s_flatSeenOff && g_vr.cfg.fpBodyFlat)) return true;
    s_faulted = false;
    s_bs.faulted = false;
    s_bs.faultWhere[0] = 0;
    VrLog("vr-body: re-armed after the exception");
    return false;
}

// ============================================================================================
// VB8. Signature gate (once, at the first need)
// ============================================================================================
static const char* const kPartName[VRBP_N] = {"mask", "edit", "shadow", "flat"};
static const char* const kPartOff[VRBP_N] = {
    "the body modes and FpShadow=auto are off (Darwin hidden as with FpBody=off, the game's shadow)",
    "headless and the debug bone are off",
    "FpShadow=auto is off (the game's shadow)", "the flat test's edits are off (its mask works)"};
static int VbSiteState(int k);
static void VbEvalGate() {
    s_bs.gateDone = true;
    s_bs.sigs = kSigN;
    s_bs.gateOk = false;
    for (int p = 0; p < VRBP_N; p++) {
        s_bs.part[p].ok = false;
        s_bs.part[p].why[0] = 0;
    }
    if (!IsKnownBuild()) {
        VbCopy(s_bs.gateWhy, sizeof(s_bs.gateWhy), "build not recognised");
        VrLog("vr-body: gate refused: build not recognised");
        return;
    }
    for (UINT i = 0; i < kSigN; i++) {
        const VbSig& s = kVrBodySigs[i];
        if (BytesAt(s.addr, s.bytes)) continue;
        VrLog("vr-body: sig MISMATCH %s @0x%08X (%s)", s.name, s.addr, s.part == VB_CORE ? "core" : kPartName[s.part]);
        if (s.part == VB_CORE) {
            if (!s_bs.gateWhy[0]) _snprintf_s(s_bs.gateWhy, sizeof(s_bs.gateWhy), _TRUNCATE, "signature %s mismatch", s.name);
        } else if (!s_bs.part[s.part].why[0])
            _snprintf_s(s_bs.part[s.part].why, sizeof(s_bs.part[s.part].why), _TRUNCATE, "signature %s mismatch", s.name);
    }
    if (s_bs.gateWhy[0]) {
        VrLog("vr-body: gate refused (%s): Darwin stays hidden as with FpBody=off, the game's shadow", s_bs.gateWhy);
        return;
    }
    for (int k = 0; k < VRBSITE_N; k++) {
        const VbSite& s = kVrBodySites[k];
        VrGate& g = s_bs.part[s.part];
        if (!g.why[0] && VbSiteState(k) == VRPS_FOREIGN)
            _snprintf_s(g.why, sizeof(g.why), _TRUNCATE, "patch site %s 0x%08X holds other bytes", s.id, s.addr);
    }
    // the shadow wrap sets the mesh-mask bits through the mask part's rows (instance, rebuild test, skin-draw test)
    if (s_bs.part[VRBP_MASK].why[0] && !s_bs.part[VRBP_SHADOW].why[0])
        VbCopy(s_bs.part[VRBP_SHADOW].why, sizeof(s_bs.part[VRBP_SHADOW].why),
               "part mask refused (the wrap sets the mask bits)");
    s_bs.gateOk = true;
    s_bs.gateWhy[0] = 0;
    char parts[96] = "";
    for (int p = 0; p < VRBP_N; p++) {
        VrGate& g = s_bs.part[p];
        g.ok = !g.why[0];
        if (!g.ok) VrLog("vr-body: part %s refused (%s): %s", kPartName[p], g.why, kPartOff[p]);
        else {
            if (parts[0]) strncat_s(parts, sizeof(parts), " / ", _TRUNCATE);
            strncat_s(parts, sizeof(parts), kPartName[p], _TRUNCATE);
        }
    }
    VrLog("vr-body: gate ok (%u signatures; parts ok: %s)", kSigN, parts[0] ? parts : "none");
}
static bool VbGateOk() {
    if (!s_bs.gateDone) VbEvalGate();
    return s_bs.gateOk;
}
static bool VbPartOk(int p) { return s_bs.gateOk && s_bs.part[p].ok; }
static void VbPartOff(int p, const char* why) {
    VrGate& g = s_bs.part[p];
    if (!g.ok) return;
    g.ok = false;
    VbCopy(g.why, sizeof(g.why), why);
    VrLog("vr-body: part %s off (%s): %s", kPartName[p], why, kPartOff[p]);
}

// ============================================================================================
// VB9. Patch sites
// ============================================================================================
static int VbSiteStateSEH(const VbSite& s) {
    __try {
        if (!Readable((const void*)s.addr, s.n)) return VRPS_FOREIGN;
        if (s.data) {
            const DWORD v = Rd(s.addr);
            return v == s.stockTarget ? VRPS_STOCK : v == (DWORD)s.thunk ? VRPS_OURS : VRPS_FOREIGN;
        }
        const BYTE* p = (const BYTE*)s.addr;
        if (p[0] != 0xE8) return VRPS_FOREIGN;
        LONG rel;
        memcpy(&rel, p + 1, 4);
        const DWORD dest = s.addr + 5 + (DWORD)rel;
        return dest == s.stockTarget ? VRPS_STOCK : dest == (DWORD)s.thunk ? VRPS_OURS : VRPS_FOREIGN;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return VRPS_FOREIGN;
    }
}
static int VbSiteState(int k) { return VbSiteStateSEH(kVrBodySites[k]); }
static void VbSiteHex(const VbSite& s, char* buf, size_t cap) {
    BYTE b[5] = {0, 0, 0, 0, 0};
    bool ok = false;
    __try {
        if (Readable((const void*)s.addr, s.n)) {
            memcpy(b, (const void*)s.addr, s.n);
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    if (!ok) { VbCopy(buf, cap, "unreadable"); return; }
    buf[0] = 0;
    for (int i = 0; i < s.n; i++) {
        char t[4];
        _snprintf_s(t, sizeof(t), _TRUNCATE, i ? " %02X" : "%02X", b[i]);
        strncat_s(buf, cap, t, _TRUNCATE);
    }
}
// The raw write (no state check, no log: also from DllMain). rel32: the 4 bytes after the E8; data: the dword (a
// compare-and-swap of the expected value)
static bool VbSiteWriteRaw(const VbSite& s, bool ours) {
    DWORD old;
    if (s.data) {
        const DWORD want = ours ? (DWORD)s.thunk : s.stockTarget, expect = ours ? s.stockTarget : (DWORD)s.thunk;
        if (!VirtualProtect((void*)s.addr, 4, PAGE_READWRITE, &old)) return false;
        const LONG prev = InterlockedCompareExchange((volatile LONG*)s.addr, (LONG)want, (LONG)expect);
        VirtualProtect((void*)s.addr, 4, old, &old);
        return (DWORD)prev == expect;
    }
    const DWORD dest = ours ? (DWORD)s.thunk : s.stockTarget;
    const LONG rel = (LONG)(dest - (s.addr + 5));
    if (!VirtualProtect((void*)(s.addr + 1), 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy((void*)(s.addr + 1), &rel, 4);
    VirtualProtect((void*)(s.addr + 1), 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (const void*)s.addr, s.n);
    return true;
}
// STOCK -> OURS (arm) or OURS -> STOCK (disarm), with the line. Other bytes: left, the site's part off (logged once)
static void VbSiteSet(int k, bool ours) {
    const VbSite& s = kVrBodySites[k];
    const int st = VbSiteState(k);
    if (st == (ours ? VRPS_OURS : VRPS_STOCK)) { s_bs.site[k] = (BYTE)st; return; }
    if (st == VRPS_FOREIGN) {
        if (!s_siteForeign[k]) {
            char hex[24];
            VbSiteHex(s, hex, sizeof(hex));
            VrLog("vr-body: site %s 0x%08X holds other bytes (%s): left as it is", s.id, s.addr, hex);
            s_siteForeign[k] = true;
        }
        char why[64];
        _snprintf_s(why, sizeof(why), _TRUNCATE, "patch site %s 0x%08X holds other bytes", s.id, s.addr);
        VbPartOff(s.part, why);
        s_bs.site[k] = VRPS_FOREIGN;
        return;
    }
    if (!VbSiteWriteRaw(s, ours)) {
        VrLog("vr-body: site %s 0x%08X: write failed (%lu)", s.id, s.addr, GetLastError());
        if (ours) {
            char why[64];
            _snprintf_s(why, sizeof(why), _TRUNCATE, "patch site %s 0x%08X: write failed", s.id, s.addr);
            VbPartOff(s.part, why);
        }
        s_bs.site[k] = (BYTE)VbSiteState(k);
        return;
    }
    if (ours) s_everPatched = true;
    s_bs.site[k] = (BYTE)VbSiteState(k);
    VrLog("vr-body: site %s 0x%08X %s (%s)", s.id, s.addr, ours ? "armed" : "disarmed", s.role);
}
// The sites this Present wants (a site of a part that is off is disarmed); an idle site is not read
static void VbSitesAll(bool o1, bool sh, bool w2) {
    const bool want[VRBSITE_N] = {o1, sh, w2};
    for (int k = 0; k < VRBSITE_N; k++) {
        const bool w = want[k] && VbPartOk(kVrBodySites[k].part);
        if (!w && s_bs.site[k] != VRPS_OURS) continue;
        s_bs.site[k] = (BYTE)VbSiteState(k);
        if (w ? s_bs.site[k] != VRPS_OURS : s_bs.site[k] == VRPS_OURS) VbSiteSet(k, w);
    }
}

// ============================================================================================
// VB10. Model checks (the plan's reads; each Present while a body feature is wanted)
// ============================================================================================
// All 35 parents (node +0x0A) in one SEH block: 1 / 0 / -1
static int VbReadParentsSEH(DWORD nodes, WORD* parent) {
    __try {
        if (!nodes || !Readable((const void*)nodes, kBoneN * kNodeSize)) return 0;
        for (UINT i = 0; i < kBoneN; i++) parent[i] = *(const volatile WORD*)(nodes + i * kNodeSize + kNodeParent);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// The joint table (at most 128 pairs) copied into pairs[256]: 1 / 0 / -1
static int VbReadJointsSEH(DWORD jt, WORD* pairs) {
    __try {
        for (UINT i = 0; i < 128; i++) {
            if (!Readable((const void*)(jt + 4 * i), 4)) return 0;
            pairs[2 * i] = *(const volatile WORD*)(jt + 4 * i);
            pairs[2 * i + 1] = *(const volatile WORD*)(jt + 4 * i + 2);
            if (pairs[2 * i + 1] == 0xFFFF) return 1;
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int VbReadableSEH(DWORD a, DWORD n) {
    __try {
        return a && Readable((const void*)a, n) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static bool VbModelFail(VbModel& m, const char* why) {
    m.ok = false;
    VbCopy(m.why, sizeof(m.why), why);
    if (s_failLogD != m.d || strcmp(s_failLogWhy, m.why) != 0) {
        s_failLogD = m.d;
        VbCopy(s_failLogWhy, sizeof(s_failLogWhy), m.why);
        VrLog("vr-body: model check failed for Darwin 0x%08X: %s (the body modes fall back to off)", m.d, m.why);
    }
    return false;
}
// The heavy part (hashes, joints, parents, subtrees): once per item / renderer / geometry
static bool VbModelDerive(VbModel& m) {
    DWORD v = 0, rel = 0, segs = 0, objs = 0, base = 0;
    WORD cnt = 0;
    if (!Rd32(m.geo + kGeBones, &v, "model") || v != kBoneN) return VbModelFail(m, "geometry bone count is not 35");
    DWORD skinN = 0, morphN = 0, rigidN = 0;
    if (!Rd32(m.geo + kGeSkinN, &skinN, "model") || !Rd32(m.geo + kGeMorphN, &morphN, "model") ||
        !Rd32(m.geo + kGeRigidN, &rigidN, "model") || skinN != kSegN || morphN != 0 || rigidN != 0)
        return VbModelFail(m, "segment counts differ (6 skinned, 0 morph-only, 0 rigid expected)");
    if (!Rd32(m.geo + kGeSegs, &rel, "model") || !rel) return VbModelFail(m, "no segment list");
    segs = m.geo + kGeSegs + rel;
    if (!Rd32(m.file + kFileObjs, &objs, "model") || !objs || !Rd16(objs + kObCount, &cnt, "model") || (short)cnt <= 0 ||
        !Rd32(objs + kObRel, &rel, "model") || !rel)
        return VbModelFail(m, "no object table");
    base = objs + kObRel + rel;
    m.cpuSegs = 0;
    for (UINT k = 0; k < kSegN; k++) {
        DWORD obj = 0, morph = 0, hash = 0;
        if (!Rd32(segs + k * kSegSize + kSegObj, &obj, "model") || !Rd32(segs + k * kSegSize + kSegMorph, &morph, "model"))
            return VbModelFail(m, "segment list not readable");
        obj &= 0x00FFFFFF;
        if (obj >= (DWORD)(short)cnt || !Rd32(base + obj * kObSize, &hash, "model")) return VbModelFail(m, "object index out of range");
        m.segHash[k] = hash;
        if ((LONG)morph >= 0) m.cpuSegs |= (BYTE)(1u << k);
        if (hash != kSegHash[k]) {
            char w[80];
            _snprintf_s(w, sizeof(w), _TRUNCATE, "segment %u hash 0x%08X (0x%08X expected)", k, hash, kSegHash[k]);
            return VbModelFail(m, w);
        }
    }
    if (!Rd32(m.geo + kGeJoints, &rel, "model") || !rel) return VbModelFail(m, "no joint table");
    WORD pairs[256];
    const int jr = VbReadJointsSEH(m.geo + kGeJoints + rel, pairs);
    if (jr < 0) VbExc("model");
    if (jr <= 0) return VbModelFail(m, "joint table not readable");
    for (int j = 0; j < VBJ_N; j++) {
        const int b = VbJointBone(pairs, 128, kJointKey[j]);
        m.jointBone[j] = (BYTE)(b >= 0 && b < (int)kBoneN ? b : 0xFF);
    }
    const int pr = VbReadParentsSEH(m.nodes, m.parent);
    if (pr < 0) VbExc("model");
    if (pr <= 0) return VbModelFail(m, "bone nodes not readable");
    for (UINT i = 0; i < kBoneN; i++)
        if (m.parent[i] != 0xFFFF && m.parent[i] >= kBoneN) return VbModelFail(m, "a bone parent is out of range");
    const BYTE hb = m.jointBone[VBJ_HEAD];
    if (hb == 0xFF) return VbModelFail(m, "head joint 0x0E000009 not in the joint table");
    m.head = VbSubtree(m.parent, kBoneN, hb);
    m.neck = m.parent[hb] == 0xFFFF ? 0xFFFF : m.parent[hb];
    m.headOk = m.head == kHeadSet && m.neck == kNeckExpect;
    m.armR = m.armL = 0;
    const BYTE rh = m.jointBone[VBJ_RHAND], lh = m.jointBone[VBJ_LHAND];
    if (rh != 0xFF && m.parent[rh] < kBoneN && m.parent[m.parent[rh]] < kBoneN)
        m.armR = (DWORD)VbSubtree(m.parent, kBoneN, m.parent[m.parent[rh]]);
    if (lh != 0xFF && m.parent[lh] < kBoneN && m.parent[m.parent[lh]] < kBoneN)
        m.armL = (DWORD)VbSubtree(m.parent, kBoneN, m.parent[m.parent[lh]]);
    if (!m.headOk)
        VrLog("vr-body: head subtree 0x%llX onto bone %u (bones 6..11 onto 5 expected): headless and the head collapse are off",
              m.head, m.neck);
    if (m.armR != kArmRSet || m.armL != kArmLSet)
        VrLog("vr-body: arm subtrees 0x%08lX / 0x%08lX differ from 20..25 / 13..18 (status only)", (unsigned long)m.armR,
              (unsigned long)m.armL);
    return true;
}
// The checks of this Present (vtables, bone count, pass enable, the main pass's instance, the geometry handle); the
// derived part when one of the objects changed
static bool VbModelCheck() {
    VbModel& m = s_model;
    const DWORD pd = m.d, pr = m.rend, pg = m.geo, pf = m.file, pgen = m.gen;
    const bool wasOk = m.ok;
    m.ok = false;
    m.why[0] = 0;
    DWORD d = 0, vt = 0, node = 0, n = 0;
    if (!Rd32(kDarwinPtr, &d, "model") || !d) { m.d = 0; VbCopy(m.why, sizeof(m.why), "no Darwin"); return false; }
    m.d = d;
    if (!Rd32(d, &vt, "model") || vt != kXItemVt) return VbModelFail(m, "Darwin's item is not an XItem");
    if (!Rd32(d + kItAnimNode, &node, "model") || node < 4 || !Rd32(node - 4, &vt, "model") || vt != kAnimVt)
        return VbModelFail(m, "no XItemAnimator_AnimModifier");
    m.anim = node - 4;
    if (!Rd32(m.anim + kAnRend, &m.rend, "model") || !m.rend || !Rd32(m.rend, &vt, "model") || vt != kRendVt)
        return VbModelFail(m, "no EXItemRender_SkinAnim");
    if (!Rd32(m.rend + kRdBones, &n, "model") || n != kBoneN) return VbModelFail(m, "bone count is not 35");
    if (!Rd32(m.rend + kRdNodes, &m.nodes, "model") || !Rd32(m.rend + kRdMats, &m.mats, "model"))
        return VbModelFail(m, "renderer not readable");
    const int ra = VbReadableSEH(m.mats, kBoneN * kMatSize);
    if (ra < 0) VbExc("model");
    if (ra <= 0) return VbModelFail(m, "matrix array not readable");
    if (!Rd8(m.rend + kRdPassEn, &m.passEn, "model")) return VbModelFail(m, "renderer not readable");
    if (!(m.passEn & kPassEnMain)) return VbModelFail(m, "the main pass is disabled for Darwin (renderer +0x0F bit 3)");
    BYTE slot = 0;
    if (!Rd8(m.rend + kRdPassSlot + kPassMain, &slot, "model") || slot > 3) return VbModelFail(m, "main-pass slot out of range");
    m.slot = slot;
    if (!Rd32(m.rend + kRdInstArr + 4 * slot, &m.inst, "model") || !m.inst) return VbModelFail(m, "no main-pass instance");
    DWORD h[4], hr[4], fileGen = 0;
    for (int i = 0; i < 4; i++)
        if (!Rd32(m.inst + kInHandle + 4 * i, &h[i], "model") || !Rd32(m.rend + kRdHandle + 4 * i, &hr[i], "model"))
            return VbModelFail(m, "geometry handle not readable");
    // the same geometry (file, index) as the renderer's handle (the joint lookup 0x67FBAB resolves that one)
    if (h[0] != hr[0] || h[1] != hr[1]) return VbModelFail(m, "the instance's geometry differs from the renderer's");
    m.file = h[0];
    m.gen = h[kHdGen / 4];
    if (!m.file || !Rd32(m.file + kFileGen, &fileGen, "model") || fileGen != m.gen || !h[kHdEntry / 4])
        return VbModelFail(m, "geometry not resolved");
    if (!Rd32(h[kHdEntry / 4] + kEntryGeo, &m.geo, "model") || !m.geo || !Rd32(m.geo, &vt, "model") || vt != kGeoVt)
        return VbModelFail(m, "no EXGeoAnimSkin");
    BYTE sd = 0;
    m.skinDraw = Rd8(kSkinDrawFlag, &sd, "model") && sd == 1;
    // where the skeleton is built this frame: the shadow pre-pass when shadows run, Darwin is a caster and his renderer
    // enables that pass; else the world pass
    DWORD wnd = 0, wf = 0, env = 0;
    const bool shadows = Rd32(kWndPtr, &wnd, "model") && wnd && Rd32(wnd + kWnFlags, &wf, "model") && (wf & kWnShadows);
    const bool caster = Rd32(d + kItEnv, &env, "model") && (env & kItEnvCaster);
    m.buildPass = (BYTE)(shadows && caster && (m.passEn & kPassEnShadow) ? 12 : 18);
    if (s_exc) return VbModelFail(m, "exception in a read");
    if (wasOk && d == pd && m.rend == pr && m.geo == pg && m.file == pf && m.gen == pgen) {
        m.ok = true;
        return true;
    }
    if (!VbModelDerive(m)) return false;
    m.ok = true;
    s_failLogD = 0;
    s_failLogWhy[0] = 0;
    return true;
}
static void VbModelStatus() {
    const VbModel& m = s_model;
    s_bs.darwin = m.d;
    s_bs.renderer = m.ok ? m.rend : 0;
    s_bs.instance = m.ok ? m.inst : 0;
    s_bs.geo = m.ok ? m.geo : 0;
    s_bs.bones = m.ok ? kBoneN : 0;
    s_bs.modelOk = m.ok;
    VbCopy(s_bs.modelWhy, sizeof(s_bs.modelWhy), m.why);
    for (int j = 0; j < VBJ_N; j++) s_bs.jointBone[j] = m.jointBone[j];
    s_bs.subHead = (DWORD)m.head;
    s_bs.neck = (BYTE)(m.neck < 256 ? m.neck : 0xFF);
    s_bs.headOk = m.headOk;
    s_bs.subArmR = m.armR;
    s_bs.subArmL = m.armL;
    s_bs.passEnable = m.passEn;
    s_bs.buildPass = m.ok ? m.buildPass : 0;
    s_bs.cpuSegs = m.cpuSegs;
    s_bs.skinDraw = m.skinDraw;
    for (UINT k = 0; k < kSegN; k++) s_bs.segHash[k] = m.segHash[k];
    if (!m.ok) return;
    if (m.buildPass != s_logBuild || m.cpuSegs != s_logCpu) {
        s_logBuild = m.buildPass;
        s_logCpu = m.cpuSegs;
        VrLog("vr-body: Darwin 0x%08X: skeleton built in the %s (slot %u), CPU-skinned segments 0x%02X%s", m.d,
              m.buildPass == 12 ? "shadow pre-pass" : "world pass", m.buildPass, m.cpuSegs,
              m.cpuSegs == kCpuSegsExpect ? "" : " (0x0E expected)");
    }
}

// ============================================================================================
// VB11. Mesh mask, edits, shadow wrap (memory only)
// ============================================================================================
// The instance of pass p of renderer rend (Darwin d's): 1 = ok, 2 = the engine rebuilds its mask in this pass (a dirty
// slot bit, a new geometry handle), 0 = no instance / identity changed, -1 = exception
static int VbPassInstSEH(DWORD d, DWORD rend, UINT pass, DWORD* inst) {
    __try {
        if (!d || !rend || Rd(kDarwinPtr) != d || !Readable((const void*)(d + kItAnimNode), 4)) return 0;
        const DWORD node = Rd(d + kItAnimNode);
        if (node < 4 || !Readable((const void*)(node - 4 + kAnRend), 4) || Rd(node - 4 + kAnRend) != rend) return 0;
        if (!Readable((const void*)rend, kRdInstArr + 16) || Rd(rend) != kRendVt) return 0;
        const BYTE slot = *(const volatile BYTE*)(rend + kRdPassSlot + pass);
        if (slot > 3) return 0;
        const DWORD in = Rd(rend + kRdInstArr + 4 * slot);
        if (!in || !Readable((const void*)in, kInHandle + 8)) return 0;
        *inst = in;
        const BYTE bit = (BYTE)(1u << slot);
        const BYTE dirty = (BYTE)(*(const volatile BYTE*)(rend + kRdDirtyA) | *(const volatile BYTE*)(rend + kRdDirtyB));
        if ((dirty & bit) || Rd(in + kInBuilt) != Rd(in + kInHandle) || Rd(in + kInBuilt + 4) != Rd(in + kInHandle + 4))
            return 2;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// OR bits into the instance's first mask dword (Darwin's 6 segments); m keeps the value before and the value written
static int VbMaskOrSEH(DWORD inst, BYTE bits, VbMask* m) {
    __try {
        const DWORD cur = Rd(inst + kInMask), want = cur | bits;
        m->inst = inst;
        m->before = cur;
        m->wrote = want;
        m->applied = want != cur;
        if (m->applied) *(volatile DWORD*)(inst + kInMask) = want;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// Back where the dword holds ours: 1 = put back (or nothing applied), 0 = the dword changed (the engine rebuilt it), -1
static int VbMaskBackSEH(VbMask* m) {
    if (!m->applied) return 1;
    m->applied = false;
    __try {
        if (!Readable((const void*)m->inst, 4) || Rd(m->inst + kInMask) != m->wrote) return 0;
        *(volatile DWORD*)(m->inst + kInMask) = m->before;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// Edits: the renderer re-checked (vtable, 35 bones, the build flag when needBuilt, every edited bone's +0x144 bit), the
// collapse matrices built from the array's point rows, the matrices saved and ours written. 1 / 0 (*why) / -1
static int VbEditApplySEH(VbEdit* e, bool needBuilt, const char** why) {
    __try {
        const DWORD rend = e->rend;
        if (!rend || !Readable((const void*)rend, kRdMatBits + 16) || Rd(rend) != kRendVt || Rd(rend + kRdBones) != kBoneN) {
            *why = "renderer changed";
            return 0;
        }
        if (needBuilt && *(const volatile BYTE*)(rend + kRdBuilt) != 1) {
            *why = "no skeleton this frame (renderer +0x10 = 0)";
            return 0;
        }
        const DWORD mats = Rd(rend + kRdMats);
        if (!mats || !Readable((const void*)mats, kBoneN * kMatSize)) {
            *why = "matrix array not readable";
            return 0;
        }
        for (UINT i = 0; i < e->n; i++) {
            const UINT b[2] = {e->bone[i], e->point[i]};
            for (int k = 0; k < 2; k++)
                if (!((Rd(rend + kRdMatBits + 4 * (b[k] >> 5)) >> (b[k] & 31)) & 1)) {
                    *why = "a bone of the set is not computed (+0x144)";
                    return 0;
                }
        }
        e->mats = mats;
        VbEditBuild(e, (const BYTE*)mats);
        VbEditWriteRaw(e, (BYTE*)mats);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int VbEditSwapSEH(VbEdit* e, bool toStock, UINT* odd) {
    __try {
        if (!Readable((const void*)e->mats, kBoneN * kMatSize)) return 0;
        *odd = VbEditSwapRaw(e, (BYTE*)e->mats, toStock);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int VbEditRestoreSEH(VbEdit* e, UINT* changed) {
    __try {
        if (!Readable((const void*)e->mats, kBoneN * kMatSize)) return 0;
        *changed = VbEditRestoreRaw(e, (BYTE*)e->mats);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static void VbEditRestore();
// Write this frame's edit set (window B in the eye loop, or the flat test after the gadget pass). The record is s_ed itself
// before the write: an exception part-way (VbFault -> VbRestoreAll) puts back the bones marked written so far
static bool VbEditApply(int kind, DWORD wnd, const VbFrame& f, bool needBuilt) {
    static VbEdit e, prev;
    memset(&e, 0, sizeof(e));
    e.kind = kind;
    e.rend = s_model.rend;
    e.wnd = wnd;
    e.n = VbEditList(f.editSet, f.headPart, s_model.neck, e.bone, e.point);
    if (!e.n) return false;
    const bool carry = s_ed.kind == kind && s_ed.rend == e.rend && s_ed.n == e.n && !memcmp(s_ed.bone, e.bone, e.n);
    if (carry) { // a second build of the frame: bones that hold ours keep their copy and their mark
        prev = s_ed;
        memcpy(e.saved, s_ed.saved, sizeof(e.saved));
        memcpy(e.ours, s_ed.ours, sizeof(e.ours));
        memcpy(e.wrote, s_ed.wrote, sizeof(e.wrote));
        e.mats = s_ed.mats;
    } else if (s_ed.kind != VBE_NONE) {
        VbEditRestore(); // another edit set held in the array: back first
        if (s_faulted) return false;
    }
    s_ed = e;
    const char* why = NULL;
    const int r = VbEditApplySEH(&s_ed, needBuilt, &why);
    if (r < 0) { VbFault(kind == VBE_B ? "Eye2Pre" : "Attach"); return false; }
    if (r == 0) { // nothing written: the earlier record of the frame stands (or none)
        if (carry) s_ed = prev;
        else s_ed.kind = VBE_NONE;
        s_bs.editSkips++;
        VbCopy(s_bs.editSkipWhy, sizeof(s_bs.editSkipWhy), why);
        return false;
    }
    s_bs.editWrites++;
    if (kind == VBE_FLAT) s_bs.flatEditWrites++;
    return true;
}
static void VbEditRestore() {
    if (s_ed.kind == VBE_NONE) return;
    UINT changed = 0;
    const int r = VbEditRestoreSEH(&s_ed, &changed);
    s_ed.kind = VBE_NONE;
    if (r < 0) { VbFault("restore"); return; }
    s_bs.editRestores++;
    if (changed) {
        s_bs.changedOnRestore += changed;
        if (!s_changedLogged) s_changedLogged = true; // logged at the next Present
    }
}
// The shadow pre-pass wrap: Darwin's 6 mask bits on the shadow pass's instance, WORD +0x10 bit 0x10 on the hidden gadget
// items (first person's list of this Present)
static int VbBitsSetSEH(VbShadow* s) {
    __try {
        for (UINT i = 0; i < s->n; i++) {
            const DWORD it = s->item[i];
            s->wrote[i] = 0;
            if (!it || !Readable((const void*)(it + kItFlags), 2)) continue;
            const WORD w = *(const volatile WORD*)(it + kItFlags);
            if (w & 0x10) continue;
            s->wrote[i] = (WORD)(w | 0x10);
            *(volatile WORD*)(it + kItFlags) = s->wrote[i];
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static int VbBitsBackSEH(VbShadow* s, UINT* changed) {
    __try {
        for (UINT i = 0; i < s->n; i++) {
            const DWORD it = s->item[i];
            if (!s->wrote[i]) continue;
            if (Readable((const void*)(it + kItFlags), 2) && *(const volatile WORD*)(it + kItFlags) == s->wrote[i])
                *(volatile WORD*)(it + kItFlags) = (WORD)(s->wrote[i] & ~0x10);
            else (*changed)++;
            s->wrote[i] = 0;
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static void VbShadowPost();
// The record is s_sh itself, marked applied before the first write: an exception part-way (VbFault -> VbRestoreAll ->
// VbShadowPost) puts back the mask and the gadget words written so far
static bool VbShadowPre() {
    if (s_sh.applied) VbShadowPost(); // a wrap left from an interrupted pre-pass: back first
    if (s_faulted) return false;
    memset(&s_sh, 0, sizeof(s_sh));
    s_sh.applied = true;
    bool any = false;
    if (s_model.ok) {
        DWORD inst = 0;
        const int r = VbPassInstSEH(s_model.d, s_model.rend, kPassShadow, &inst);
        if (r < 0) { VbFault("ShadowPre"); return false; }
        if (r == 2) s_bs.shadowWipes++; // the engine rebuilds the mask in the pre-pass: a one-frame shadow
        else if (r == 1) {
            if (VbMaskOrSEH(inst, kBitsAll, &s_sh.mask) < 0) { VbFault("ShadowPre"); return false; }
            any = true;
            s_bs.shadowMasked++;
        }
    }
    s_sh.n = VrFpHiddenGadgets(s_sh.item, VB_SH_MAX);
    if (s_sh.n) {
        if (VbBitsSetSEH(&s_sh) < 0) { VbFault("ShadowPre"); return false; }
        for (UINT i = 0; i < s_sh.n; i++)
            if (s_sh.wrote[i]) s_bs.shadowGadgets++;
        any = true;
    }
    s_sh.applied = any;
    s_bs.shadowPasses++;
    return any;
}
static void VbShadowPost() {
    if (!s_sh.applied) return;
    s_sh.applied = false;
    const int r = VbMaskBackSEH(&s_sh.mask);
    UINT changed = 0;
    const int b = VbBitsBackSEH(&s_sh, &changed);
    if (r < 0 || b < 0) { VbFault("ShadowPost"); return; }
    if (r == 0) s_bs.shadowWipes++;
    s_bs.changedOnRestore += changed;
}
// Everything ours back (memory writes only). backstop = found after the window that should have put it back (counted
// and logged once per stint with the window name)
static void VbRestoreAll(const char* where, bool backstop) {
    const bool render = s_ed.kind != VBE_NONE || s_mask.applied || s_sh.applied; // the windows that restore inside the render
    if (!render && !s_flatMask[0].applied && !s_flatMask[1].applied) return;
    if (s_ed.kind != VBE_NONE) VbEditRestore();
    if (VbMaskBackSEH(&s_mask) == 0) s_bs.maskWipes++;
    for (int i = 0; i < 2; i++) VbMaskBackSEH(&s_flatMask[i]);
    if (s_sh.applied) VbShadowPost();
    if (backstop && render) {
        s_bs.backstopRestores++;
        if (!s_backstopLogged) {
            s_backstopLogged = true;
            s_backstopWhere = where;
        }
    }
}

// ============================================================================================
// VB12. Thunks (render; each makes its stock call exactly once, outside every __try)
// ============================================================================================
// O1, replaces call 0x65665C at 0x65782A (inside each eye scene 0x6577F6, before the main draw lists): the shadow casters'
// GPU segments flush with the stock matrices, then ours again for the eye's own draws
static DWORD __fastcall VrThunk_CasterFlush(void* wnd, void* edx) {
    const bool swap = s_ed.kind != VBE_NONE && !s_faulted && (DWORD)wnd == s_ed.wnd;
    UINT odd = 0;
    if (swap) {
        const int r = VbEditSwapSEH(&s_ed, true, &odd);
        if (r < 0) VbFault("CasterFlush");
    }
    const DWORD ret = o_CasterFlush(wnd, edx); // stock 0x65665C
    if (swap && !s_faulted) {
        UINT odd2 = 0;
        if (VbEditSwapSEH(&s_ed, false, &odd2) < 0) VbFault("CasterFlush");
        else {
            s_bs.o1Wraps++;
            s_bs.changedOnRestore += odd + odd2;
        }
    }
    return ret;
}
// SH, XGameWnd vt slot 12 (the shadow pre-pass 0x621B5E): while Darwin is hidden for the whole frame (FpShadow=auto; the
// world pass R7 armed without a latched fault, so its hide list applies this frame), his mesh segments and the hidden
// gadget items stay out of the caster lists
static DWORD __fastcall VrThunk_ShadowPre(void* wnd, void* edx) {
    const bool on = !s_faulted && s_state == VRBS_ACTIVE && s_fr.shadowWant && VrRenderWorldPassLive() && VbIsGameWnd(wnd) &&
                    VbShadowPre();
    const DWORD ret = o_ShadowPre(wnd, edx); // stock 0x621B5E
    if (on) VbShadowPost();
    return ret;
}
// W2, replaces call 0x593440 at 0x53428E (the post-skeleton pass, right after the skeleton build): the flat test writes its
// edits after the gadget pass, so the gadgets keep the stock bones and every later queue and flush of the frame sees them
static int VbOwnsGadgetsSEH(DWORD gs) {
    __try {
        const DWORD d = Rd(kDarwinPtr);
        if (!d || !Readable((const void*)(d + kItHandler), 4)) return 0;
        const DWORD h = Rd(d + kItHandler);
        if (!h || !Readable((const void*)h, kHdGadgets + 4) || Rd(h) != kGPigHandlerVt) return 0;
        return Rd(h + kHdGadgets) == gs && d == s_model.d ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
static DWORD __fastcall VrThunk_Attach(void* gs, void* edx) {
    const DWORD ret = o_GadgetPass(gs, edx); // stock 0x593440
    if (s_flatEdits && !s_faulted) {
        const int own = VbOwnsGadgetsSEH((DWORD)gs);
        if (own < 0) VbFault("Attach");
        else if (own > 0) {
            DWORD wnd = 0;
            BRd32(kWndPtr, &wnd);
            VbEditApply(VBE_FLAT, wnd, s_flat, false);
        }
    }
    return ret;
}

// ============================================================================================
// VB13. Entry points
// ============================================================================================
static bool VbVrOn() {
    const int vm = g_vr.mode.state;
    return g_vr.cfg.enabled && (vm == VRMODE_RUNNING || vm == VRMODE_PAUSED);
}
static bool VbDbgBone() { return g_vr.cfg.fpBodyDbgBone <= kVrFpBodyDbgBoneMax; }
static BYTE VbDbgMask() { return (BYTE)(g_vr.cfg.fpBodyDbgMask & kBitsAll); }
static BYTE VbModeBits(UINT mode) { return mode == VRFB_HANDS ? kBitsHands : mode == VRFB_HEADLESS ? kBitsHeadless : 0; }

// The decisions for mode `want` with this Present's model (the first-person view and the flat test share them); the
// debug rows act in the flat test only
static void VbDecide(VbFrame& f, UINT want, bool flat) {
    const VrConfig& c = g_vr.cfg;
    f.mode = VRFB_OFF;
    if (want == VRFB_HANDS || want == VRFB_HEADLESS) {
        if (!s_model.ok) VbCopy(f.why, sizeof(f.why), s_model.why[0] ? s_model.why : "model check failed");
        else if (!VbPartOk(VRBP_MASK)) VbCopy(f.why, sizeof(f.why), "part mask refused");
        else if (!s_model.skinDraw) VbCopy(f.why, sizeof(f.why), "the engine's skin draw flag [0x90E90E] is off");
        else if (want == VRFB_HEADLESS && !VbPartOk(VRBP_EDIT)) VbCopy(f.why, sizeof(f.why), "part edit refused (headless)");
        else if (want == VRFB_HEADLESS && !s_model.headOk) VbCopy(f.why, sizeof(f.why), "head subtree differs (headless)");
        else f.mode = want;
    }
    f.headPart = f.mode == VRFB_HEADLESS ? s_model.head : 0;
    f.editSet = f.headPart;
    if (flat && VbDbgBone() && s_model.ok && VbPartOk(VRBP_EDIT)) f.editSet |= 1ull << c.fpBodyDbgBone;
    f.maskBits = (BYTE)(VbModeBits(f.mode) | (flat && s_model.ok && VbPartOk(VRBP_MASK) ? VbDbgMask() : 0));
}

void VrBodyPlan(int fpState, bool fours) {
    s_planSeq++;
    const VrConfig& c = g_vr.cfg;
    VbFrame f;
    memset(&f, 0, sizeof(f));
    f.owns = fpState == VRFS_ACTIVE || fpState == VRFS_BUSY || fpState == VRFS_FROZEN;
    f.fours = fours;
    f.entry = VRBD_UNCOND;
    s_bs.gadgetsShown = 0;
    s_exc = false;
    const bool wantBody = c.fpBody == VRFB_HANDS || c.fpBody == VRFB_HEADLESS;
    if (!f.owns) VbCopy(f.why, sizeof(f.why), "first person does not own the view");
    else if (c.fpHide == VRFH_NONE) {
        f.entry = VRBD_NONE;
        VbCopy(f.why, sizeof(f.why), "FpHide=none: Darwin drawn as the game draws him");
    } else if ((wantBody || c.fpShadow == VRFSH_AUTO) && !s_faulted && VbGateOk()) {
        VbModelCheck();
        if (s_exc) { VbFault(s_excWhere); s_fr = f; return; }
        VbModelStatus();
        if (wantBody) VbDecide(f, c.fpBody, false);
        if (f.mode != VRFB_OFF) {
            f.entry = f.mode == VRFB_HEADLESS && fours ? VRBD_UNCOND : VRBD_COND;
            if (f.entry == VRBD_UNCOND) VbCopy(f.why, sizeof(f.why), "all fours: the whole body hidden");
        }
        if (f.entry != VRBD_COND) {
            f.maskBits = 0;
            f.editSet = f.headPart = 0;
        }
        // the shadow wrap while Darwin is hidden for the whole frame: his entry unconditional and the world pass applying
        // first person's hide list (R7 armed, no latched fault: the state of the last frame; the thunk checks it again)
        f.shadowWant = c.fpShadow == VRFSH_AUTO && f.entry == VRBD_UNCOND && VbPartOk(VRBP_SHADOW) && VrRenderWorldPassLive();
    } else if (wantBody || c.fpShadow == VRFSH_AUTO)
        VbCopy(f.why, sizeof(f.why), s_faulted ? "exception: body off until the next Enter VR" : "signature gate refused");
    s_fr = f;
}

int VrBodyDarwinEntry() { return s_fr.entry; }

bool VrBodyHideGadget(DWORD g, DWORD item, DWORD joint) {
    (void)g;
    (void)item;
    if (s_fr.entry != VRBD_COND) return true; // Darwin hidden (or the body off): every listed gadget hidden as well
    bool hide = true;
    if (joint == kJointHand) hide = false;                              // the weapon in his hand
    else if (joint == kJointBack) hide = !g_vr.cfg.fpBodyJetpack;       // the jetpack: FpBodyJetpack
    else hide = true;                                                   // the head (goggle helmet, launcher) and the rest
    if (!hide) s_bs.gadgetsShown++;
    return hide;
}

float VrBodyEyeForward(float fpDefault) {
    const float f = s_fr.owns && s_fr.mode == VRFB_HEADLESS ? g_vr.cfg.fpBodyEyeF : fpDefault;
    const float v = f < kVrFpEyeFMin ? kVrFpEyeFMin : f > kVrFpEyeFMax ? kVrFpEyeFMax : f;
    s_bs.eyeForward = v;
    return v;
}

bool VrBodyWorldPassPre(bool mainPass) {
    s_r7Drawn = false;
    if (!mainPass || s_fr.entry != VRBD_COND) return false; // no conditional entry: first person's list decides
    if (s_faulted || s_state != VRBS_ACTIVE) return true;   // the mask cannot apply: Darwin hidden on this pass
    // the head collapse needs O1 (else the eye scene's caster flush would draw a headless shadow): bit 0 for this pass
    if (s_fr.editSet && s_bs.site[VRBSITE_O1] != VRPS_OURS) {
        s_bs.maskFallbacks++;
        return true;
    }
    DWORD inst = 0;
    const int r = VbPassInstSEH(s_model.d, s_model.rend, kPassMain, &inst);
    if (r < 0) { VbFault("WorldPass"); return true; }
    if (r == 0) { s_bs.maskSkips++; return true; }     // Darwin or his renderer changed since Present: bit 0
    if (r == 2) { s_bs.maskFallbacks++; return true; } // the engine rebuilds the mask inside this pass: bit 0
    if (s_fr.maskBits && VbMaskOrSEH(inst, s_fr.maskBits, &s_mask) < 0) { VbFault("WorldPass"); return true; }
    s_bs.maskPasses++;
    s_r7Drawn = true;
    return false;
}

void VrBodyWorldPassPost() {
    if (!s_mask.applied) return;
    const int r = VbMaskBackSEH(&s_mask);
    if (r < 0) VbFault("WorldPass post");
    else if (r == 0) s_bs.maskWipes++;
}

void VrBodyEye2Pre(void* wnd) {
    if (s_faulted || s_state != VRBS_ACTIVE || !s_fr.editSet || !s_r7Drawn || s_ed.kind != VBE_NONE) return;
    if (!VbIsGameWnd(wnd)) return;
    if (s_bs.site[VRBSITE_O1] != VRPS_OURS) {
        s_bs.editSkips++;
        VbCopy(s_bs.editSkipWhy, sizeof(s_bs.editSkipWhy), "O1 not armed");
        return;
    }
    VbEditApply(VBE_B, (DWORD)wnd, s_fr, true);
}

void VrBodyEye1Post(void* wnd) {
    if (s_ed.kind != VBE_B || (DWORD)wnd != s_ed.wnd) return;
    VbEditRestore();
    s_r7Drawn = false;
}

void VrBodyFrameEnd() {
    s_r7Drawn = false;
    VbRestoreAll("the end of the XR frame", true);
}

void VrBodyTick() {
    if (GetCurrentThreadId() != g_mainTid || !g_vr.cfg.enabled) return;
    // the flat test's planned restore; in VR a backstop (the eye loop or the world pass did not put it back)
    VbRestoreAll("the TICK", s_state != VRBS_FLAT);
}

static void VbStintCheck() {
    const DWORD stint = g_vr.mode.enters * 2u + (g_vr.cfg.fpBodyFlat ? 1u : 0u);
    if (stint == s_stint) return;
    s_stint = stint;
    s_changedLogged = s_backstopLogged = false;
    s_backstopWhere = NULL;
}
static void VbLogs() {
    if (s_faulted && !s_faultLogged) {
        s_faultLogged = true;
        VrLog("vr-body: exception at %s: the body is off (Darwin hidden as with FpBody=off) until the next Enter VR (or the "
              "flat test off and on); everything ours put back", s_bs.faultWhere);
    }
    static bool s_chLogged;
    if (s_changedLogged && !s_chLogged) {
        s_chLogged = true;
        VrLog("vr-body: %lu bone matrices / mask words held other values at a restore (left as they are: the engine "
              "rebuilt them); logged once per stint", (unsigned long)s_bs.changedOnRestore);
    }
    if (!s_changedLogged) s_chLogged = false;
    static bool s_bsLogged;
    if (s_backstopLogged && !s_bsLogged) {
        s_bsLogged = true;
        VrLog("vr-body: backstop restore at %s (an edit or a mask held past its window); logged once per stint",
              s_backstopWhere ? s_backstopWhere : "Present");
    }
    if (!s_backstopLogged) s_bsLogged = false;
}
static void VbSumLine() {
    if (g_vr.cfg.log < 1) return;
    const DWORD now = GetTickCount();
    VbSum cur = {now | 1, s_bs.maskPasses, s_bs.maskWipes, s_bs.maskFallbacks, s_bs.editWrites, s_bs.editRestores,
                 s_bs.o1Wraps, s_bs.changedOnRestore, s_bs.editSkips, s_bs.shadowPasses, s_bs.shadowMasked,
                 s_bs.shadowGadgets, s_bs.backstopRestores};
    if (!s_sum.tick) { s_sum = cur; return; }
    if (now - s_sum.tick < 10000) return;
    if (s_state == VRBS_ACTIVE || s_state == VRBS_FLAT)
        VrLog("vr-body: 10 s: %s %s | mask passes %lu (wipes %lu, fallbacks %lu) | edits %lu / restores %lu (O1 wraps %lu, "
              "changed %lu, skipped %lu) | shadow passes %lu (masked %lu, gadgets %lu) | backstops %lu",
              VrBodyStateName(s_state), VrBodyModeName(s_bs.mode), (unsigned long)(cur.mp - s_sum.mp),
              (unsigned long)(cur.mw - s_sum.mw), (unsigned long)(cur.mf - s_sum.mf), (unsigned long)(cur.ew - s_sum.ew),
              (unsigned long)(cur.er - s_sum.er), (unsigned long)(cur.o1 - s_sum.o1), (unsigned long)(cur.ch - s_sum.ch),
              (unsigned long)(cur.sk - s_sum.sk), (unsigned long)(cur.sp - s_sum.sp), (unsigned long)(cur.sm - s_sum.sm),
              (unsigned long)(cur.sg - s_sum.sg), (unsigned long)(cur.bs - s_sum.bs));
    s_sum = cur;
}
static void VbModeLog(UINT mode, const char* why) {
    if (mode == s_logMode) return;
    const UINT prev = s_logMode;
    s_logMode = mode;
    if (prev == 0xFFFF && mode == VRFB_OFF) return;
    VrLog("vr-body: mode %s -> %s%s%s%s", prev == 0xFFFF ? "off" : VrBodyModeName(prev), VrBodyModeName(mode),
          why && why[0] ? " (" : "", why ? why : "", why && why[0] ? ")" : "");
}

// The flat test at Present: the model, the decisions, the sites, the mask (the edits follow in W2)
static void VbFlatFrame() {
    const VrConfig& c = g_vr.cfg;
    VbFrame f;
    memset(&f, 0, sizeof(f));
    VbModelCheck();
    if (s_exc) { VbFault(s_excWhere); return; }
    VbModelStatus();
    VbDecide(f, c.fpBody, true);
    f.entry = VRBD_COND;
    s_flat = f;
    const bool edits = f.editSet != 0;
    VbSitesAll(edits && VbPartOk(VRBP_EDIT), false, edits && VbPartOk(VRBP_FLAT));
    // the edits are put back in GPigMAN's TICK (Hook_Tick, before its flow test), before the next update's triggers read
    // a bone: only while the TICK hook is installed (the overlay on, gate TICK ok, call site 0x458A3A ours)
    DWORD fo = 0, flow = 0;
    const bool tick = g_tickHooked && GPFeatureOk(GF_TICK),
               game = BRd32(kFlowPtr, &fo) > 0 && fo && BRd32(fo + 8, &flow) > 0 && flow == 3;
    s_flatEdits = edits && tick && game && s_bs.site[VRBSITE_O1] == VRPS_OURS && s_bs.site[VRBSITE_W2] == VRPS_OURS;
    VbCopy(s_bs.flatWhy, sizeof(s_bs.flatWhy),
           !edits ? "" : !tick ? "edits need GPigMAN's TICK hook ([Overlay] Enabled=1, gate TICK)"
                       : !game ? "edits only in game flow 3"
                       : s_bs.site[VRBSITE_O1] != VRPS_OURS ? "O1 not armed"
                       : s_bs.site[VRBSITE_W2] != VRPS_OURS ? "W2 not armed" : "");
    // the mask on the main pass's instance and, when it differs, the shadow pass's (the flat view shows both)
    if (f.maskBits && s_model.ok) {
        DWORD inst[2] = {0, 0};
        const UINT pass[2] = {kPassMain, kPassShadow};
        for (int i = 0; i < 2; i++) {
            const int r = VbPassInstSEH(s_model.d, s_model.rend, pass[i], &inst[i]);
            if (r < 0) { VbFault("flat mask"); return; }
            if (r == 2) s_bs.maskFallbacks++;
            if (r != 1 || (i == 1 && inst[1] == inst[0])) continue;
            if (VbMaskOrSEH(inst[i], f.maskBits, &s_flatMask[i]) < 0) { VbFault("flat mask"); return; }
            s_bs.flatMaskWrites++;
            s_bs.maskPasses++;
        }
    }
    s_bs.mode = f.mode;
    VbCopy(s_bs.why, sizeof(s_bs.why), f.why);
    VbModeLog(f.mode, f.why);
}

// The frame fields of the status (every path of VrBodyFrame)
static void VbStatusFrame(const VbFrame& f, bool flat) {
    const VrConfig& c = g_vr.cfg;
    s_bs.wanted = c.fpBody;
    s_bs.shadow = c.fpShadow;
    s_bs.entry = flat ? VRBD_NONE : f.entry;
    s_bs.maskBits = f.maskBits;
    s_bs.editSet[0] = (DWORD)f.editSet;
    s_bs.editSet[1] = (DWORD)(f.editSet >> 32);
    s_bs.shadowWant = s_state == VRBS_ACTIVE && f.shadowWant;
    s_bs.fours = f.fours;
    s_bs.dbgMask = flat ? VbDbgMask() : 0;
    s_bs.dbgBone = (BYTE)(flat && VbDbgBone() ? c.fpBodyDbgBone : 0xFF);
}

void VrBodyFrame() {
    const VrConfig& c = g_vr.cfg;
    s_exc = false;
    VbStintCheck();
    VbRestoreAll("Present", true); // anything applied past its window (an interrupted pass, a missing TICK)
    s_r7Drawn = false;
    s_flatEdits = false;
    const bool vrOn = VbVrOn();
    const bool flat = c.enabled && !vrOn && c.fpBodyFlat;
    if (flat != s_bs.flatOn) {
        VrLog(flat ? "vr-body: body flat test on (FpBodyFlatTest=1): the body edits on the desktop view, restored each tick"
                   : "vr-body: body flat test off");
        s_bs.flatOn = flat;
    }
    const bool planned = s_planSeq != s_frameSeq;
    s_frameSeq = s_planSeq;
    if (!planned) { // VrFpFrame did not plan this Present: nothing of an older plan carries over
        memset(&s_fr, 0, sizeof(s_fr));
        s_fr.entry = VRBD_UNCOND;
    }
    const bool want = flat || (vrOn && c.firstPerson && (c.fpBody != VRFB_OFF || c.fpShadow == VRFSH_AUTO));
    if (VbFaultHolds() || !want || !VbGateOk()) {
        // OFF: VR not running without the flat test, nothing asked for, the gate refused or an exception held
        VbSitesAll(false, false, false);
        s_state = VRBS_OFF;
        s_bs.mode = VRFB_OFF;
        VbCopy(s_bs.why, sizeof(s_bs.why),
               s_faulted       ? "exception: off until the next Enter VR"
               : want          ? "signature gate refused"
               : !vrOn         ? "VR is not running"
               : !c.firstPerson ? "first person is off (FirstPerson=0)"
                               : "nothing to do (FpBody=off, FpShadow=stock)");
        if (!want || !s_bs.gateOk) VbModeLog(VRFB_OFF, NULL);
        VbFrame z; // no mask, no edits, no shadow wrap; the entry first person's hide list takes in VR
        memset(&z, 0, sizeof(z));
        z.entry = vrOn ? s_fr.entry : VRBD_NONE;
        z.fours = vrOn && s_fr.fours;
        VbStatusFrame(z, false);
        VbLogs();
        VbPublish(false);
        return;
    }
    if (flat) {
        s_state = VRBS_FLAT;
        VbFlatFrame();
    } else {
        s_state = s_fr.owns ? VRBS_ACTIVE : VRBS_IDLE;
        const bool edits = c.fpBody == VRFB_HEADLESS;
        VbSitesAll(vrOn && edits, vrOn && c.fpShadow == VRFSH_AUTO && c.firstPerson, false);
        s_bs.mode = s_state == VRBS_ACTIVE ? s_fr.mode : VRFB_OFF;
        VbCopy(s_bs.why, sizeof(s_bs.why), s_state == VRBS_ACTIVE ? s_fr.why : "first person does not own the view");
        if (s_state == VRBS_ACTIVE) VbModeLog(s_fr.mode, s_fr.why);
    }
    VbStatusFrame(s_state == VRBS_FLAT ? s_flat : s_fr, s_state == VRBS_FLAT);
    if (s_exc) VbFault(s_excWhere);
    VbLogs();
    VbSumLine();
    VbPublish(false);
}

void VrBodyRelease(const char* why) {
    s_exc = false;
    VbRestoreAll(NULL, false);
    s_flatEdits = false;
    VbSitesAll(false, false, false);
    memset(&s_fr, 0, sizeof(s_fr));
    s_fr.entry = VRBD_UNCOND;
    if (s_state == VRBS_ACTIVE || s_state == VRBS_IDLE) VrLog("vr-body: released (%s)", why ? why : "VR ended");
    s_state = VRBS_OFF;
    s_bs.mode = VRFB_OFF;
    VbCopy(s_bs.why, sizeof(s_bs.why), why ? why : "VR ended");
    VbPublish(true);
}

void VrBodyOnDetach() {
    VbRestoreAll(NULL, false);
    if (!s_everPatched) return;
    for (int k = 0; k < VRBSITE_N; k++)
        if (VbSiteState(k) == VRPS_OURS) VbSiteWriteRaw(kVrBodySites[k], false);
}
