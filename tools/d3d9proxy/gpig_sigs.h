// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Byte signatures of the G-Force Steam exe (PE ts 0x4A27C5EF), generated from the decrypted image; each code entry is unique in .text.
// Base set: 47 entries + GPigMAN v1 extras
// + v1.1 (proxy v9.1) enemy-state signatures and data checks + v1.2 (proxy v9.2) camera-distance and highlight checks
// + v1.3a (proxy v9.3a) Object actions / enemy modes engine calls
// + v1.3 (proxy v9.3) Object actions panel evidence sites.
// + v1.4 (proxy v9.3b) Jump to / Noclip engine calls, slots and evidence sites.
// + v1.4 (proxy v9.3b) 120 fps physics fixes R1-R6 patch sites and evidence.
// + v1.4 (proxy v9.3b) Level logic key sites + Experimental actions.
// + v1.4 (proxy v9.3b part 1) stun fix: engine stun paths + Security stun mode.
// + v1.4.1 noclip camera turn: Inactive update / turn-input sites.
// + v1.5 (proxy v9.3c) Section warp: TR_LoadLevel DoLoad, entrance search, GFM teleport cycle.
// + v1.6 (proxy v9.4, the v9.3c.1 step) Level Select dev rows / [DEV] labels / buttons / pause.
// + v1.6 (proxy v9.4 impl-2) msg 0x79 fix: MO 0x21 case / index, gf clear, wake gf gate; F_MO_case79 removed.
// + v1.6 (proxy v9.4 impl-3) MCP message tap: Broadcast / FireOutput vt[7] call sites (unique in .text).
// Every entry was re-checked against GForce_memdump.bin (2026-11-09). name, VA, bytes.
#pragma once
struct GPigSig { const char* name; unsigned long addr; const char* bytes; };
static const GPigSig kGPigSigs[] = {
    {"H_tick_UpdateTriggers", 0x00458A35UL, "B9 A8 2A 91 00 E8 61 A6 01 00"},
    {"H_tick_context", 0x00458A30UL, "E8 8B AA FA FF B9 A8 2A 91 00 E8 61 A6 01 00 E8 7C AA FA FF"},
    {"H_ray_call", 0x0046C2B3UL, "8B 0D CC 05 99 00 E8 42 C4 01 00"},
    {"H_spawncb_push", 0x00467542UL, "68 20 5C 42 00 56 B9 A8 2A 91 00 E8 6E C0 00 00"},
    {"H_reqlvl_doload1", 0x00442C2BUL, "8B 0D 84 27 91 00 56 E8 19 44 02 00"},
    {"H_reqlvl_doload2", 0x00442C6EUL, "8B 0D 84 27 91 00 50 E8 D6 43 02 00"},
    {"H_reqlvl_checkpt", 0x004772D5UL, "8B 0D 84 27 91 00 52 E8 6F FD FE FF"},
    {"H_chglvl_vslot9", 0x0046C015UL, "B9 70 21 91 00 E8 11 BF FE FF"},
    {"H_chglvl_newgame", 0x005EF4D7UL, "B9 70 21 91 00 E8 4F 8A E6 FF"},
    {"H_chglvl_restart", 0x004430E4UL, "B9 70 21 91 00 C6 05 A8 25 91 00 01 C6 05 A9 25 91 00 01 E8 34 4E 01 00"},
    {"H_chglvl_devwarp", 0x0046BAE7UL, "E8 F4 12 03 00 83 C4 04 6A 01 53 6A 01 56 B9 70 21 91 00 E8"},
    {"H_chglvl_4182E3", 0x004182DEUL, "B9 70 21 91 00 E8 48 FC 03 00"},
    {"H_chglvl_5A9326", 0x005A9321UL, "B9 70 21 91 00 E8 05 EC EA FF"},
    {"H_chglvl_5F259E", 0x005F259EUL, "E8 8D 59 E6 FF"},
    {"H_fov_existing", 0x0046C0E4UL, "8D 43 38 F3 0F 11 04 24 50 8B CE E8 DC B5 FF FF"},
    {"F_CreateMonsterTrigger", 0x0042DBB0UL, "8B 44 24 0C 8B 4C 24 08 8B 54 24 04 50 51 52 68 02 00 00 1E E8 27 FD FF FF 83 C4 10 C3"},
    {"F_SendMessage", 0x0046D660UL, "56 8B 74 24 08 8B 86 10 01 00 00 D1 E8 A8 01 57 8B F9 75 4C 8B 16 8B 44"},
    {"F_SendTrigMsg_cdecl", 0x0041E940UL, "8B 44 24 08 8B 4C 24 04 50 51 B9 A8 2A 91 00 E8 0C ED 04 00 C3"},
    {"F_GetZoneWord", 0x0060BCC2UL, "55 8B EC 56 FF 75 0C E8 94 FF FF FF 8B F0 85 F6"},
    {"F_MO_ReceiveMessage", 0x0042FC30UL, "55 56 8B F1 80 BE 44 01 00 00 00 57 74 6F 8B 8E"},
    {"F_MO_case75", 0x0042FD63UL, "8B 96 10 01 00 00 C1 EA 0B F6 C2 01 0F 85 F5 01 00 00"},
    {"F_AddItem", 0x0049D430UL, "83 EC 1C 55 56 8B 74 24 28 56 8B E9 E8 DF FA FF FF 84 C0 0F 84 03 01 00"},
    {"F_IsAllowed", 0x0049CF20UL, "80 B9 94 00 00 00 00 75 4A 8B 44 24 04 3D 0B 00 05 40 77 29"},
    {"F_GetCount", 0x0049CFD0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 B2 27 FF FF 83 C4"},
    {"F_RefillToMax", 0x0049D560UL, "56 57 8B 7C 24 0C 57 8B F1 E8 B2 F9 FF FF 84 C0"},
    {"F_StoreSnapshot", 0x0049D080UL, "8B 44 24 04 85 C0 75 0A A1 78 38 91 00 05 04 0C"},
    {"F_InvalidateSnapshot", 0x0049CDE0UL, "8B 44 24 04 33 C9 3B C1 75 0C A1 78 38 91 00 88 88 A4 23 00 00 C3"},
    {"F_RequestLevel", 0x00467050UL, "8B 44 24 04 85 C0 75 0A C7 81 A0 06 00 00 01 00 00 00 8B 54 24 08 89 91"},
    {"F_ChangeLevel", 0x00457F30UL, "8A 44 24 10 8B 54 24 08 88 81 84 04 00 00 8B 4C 24 0C 8B 44 24 04 51 52"},
    {"F_OnCommand", 0x0046B120UL, "6A FF 68 60 51 6D 00 64 A1 00 00 00 00 50 83 EC"},
    {"F_OnCommand_default", 0x0046B9A8UL, "8B D6 33 DB 81 E2 00 00 00 F0 81 FA 00 00 00 F0 89 9F 74 05 00 00 0F 85"},
    {"F_OnCommand_warp", 0x0046BAD2UL, "F7 C6 00 00 00 01 74 38 53 89 35 EC 25 91 00 89 1D F0 25 91"},
    {"F_DevTeleportTail", 0x0046BAB3UL, "8B 15 A4 2A 91 00 88 5A 7E A1 A4 2A 91 00 8B 80 48 01 00 00 3B C3 74 47 66"},
    {"F_MenuReqProcess", 0x005EEFA8UL, "8B 46 4C 85 C0 74 1F 8B 4E 44 89 4E 48 89 46 44 C7 46 4C 00 00 00 00"},
    {"F_MenuIsActive", 0x005EED70UL, "B8 03 00 00 00 39 41 44 77 08 39 41 4C 77 03 32 C0 C3 B0 01 C3"},
    {"F_LvlSelOnSelect", 0x005EC930UL, "8B 44 24 04 3B 41 54 73 34 8B 51 58 8D 04 40 03"},
    {"F_DoorSwitch", 0x0042BB10UL, "56 8B 74 24 08 0F B7 C6 83 C0 F0 3D EA 00 00 00 0F 87 F2 00 00 00"},
    {"F_DoorA9", 0x0042BB87UL, "83 61 24 FE B8 00 00 00 80 85 41 24 75 7C 09 41 24 81 49 24 00 00 00 20"},
    {"F_CO_Generic", 0x0042B660UL, "56 57 8B 7C 24 0C 57 8B F1 E8 02 60 FF FF 84 C0"},
    {"F_BaseReceiveMessage", 0x00421670UL, "55 8B 6C 24 08 56 8B F1 83 BE 98 00 00 00 00 57 89 AE 18 01 00 00"},
    {"F_HealthMirror", 0x0053F2BEUL, "8B 86 88 00 00 00 83 F8 FF 74 38 50 B9 58 54 91 00 E8 5C DD F5 FF"},
    {"F_HealthSetBlock", 0x0053EA70UL, "0F 57 C9 F3 0F 10 44 24 04 0F 2F C8 73 11 F3 0F 10 51 4C 0F 5A C8 0F 5A"},
    {"F_MO_PersistKey", 0x0042E680UL, "8B 41 18 8B C8 81 E1 00 00 FF FF 81 F9 00 00 00 42 75 07 0F B7 D0"},
    {"F_SpawnCB", 0x00425C20UL, "8B 4C 24 0C 8B 41 58 85 C0 74 04 8D 44 08 58 8B"},
    {"F_XTriggerInit_types", 0x0042364EUL, "0F B7 10 C1 E2 04 8B 0C 0A 89 8E FC 00 00 00"},
    {"F_LoadBank", 0x0061A66FUL, "6A 01 E8 9D F1 FF FF 84 C0 59 75 0B 6A 01 6A 00"},
    {"F_DbgPrinter", 0x004034C0UL, "C3 CC CC CC"},
    {"X_HealthBindGPig", 0x005421D0UL, "68 16 00 05 40 81 C1 A0 05 00 00 E8 30 C9 FF FF"},
    {"X_GPigHandlerCtor", 0x0054472CUL, "C7 06 1C C3 70 00 C7 86 E0 26 00 00 01 00 05 40"},
    {"X_DeathDecrement", 0x004E1630UL, "83 3D 58 54 91 00 00 56 8B F1 76 27 83 2D 58 54"},
    {"X_LivesMaxRead", 0x00466B20UL, "8B 54 24 04 0F B6 41 18 83 FA 03 0F 46 C2 83 F8"},
    {"X_CheatBypass", 0x004606F7UL, "C6 05 EC 54 91 00 01"},
    {"X_FindItem", 0x0049D030UL, "53 8B 5C 24 08 56 57 33 FF 8D 71 14"},
    {"X_RayBuilder", 0x00488700UL, "81 EC 00 01 00 00 53 56 57 8B D9 B9 10 00 00 00 BE 10 B4 99 00"},
    {"X_RayDirStore", 0x00488867UL, "F3 0F 11 9B 80 27 00 00"},
    {"X_PadGlobalStore", 0x00487EA1UL, "89 35 CC 05 99 00"},
    {"X_TrigInitAppend", 0x00423832UL, "8B 3D 90 2B 91 00 6A FF 8D 47 01 50 B9 84 2B 91 00 E8 38 2A 09 00 8B 0D 94 2B 91 00 89 34"},
    {"X_TrigWalk", 0x00418371UL, "8B 3D 90 2B 91 00 3B FA 7E 5F 56 8B 35 94 2B 91 00"},
    {"X_TrigInit", 0x00423600UL, "66 8B 44 24 0C 53 55 56 8B F1 66 8B 4C 24 1C 33 DB 8D 6E 04 89 5D 04 89"},
    {"X_PlayerStore", 0x0043F708UL, "89 0D A4 2A 91 00"},
    {"X_PresentSite", 0x006510EEUL, "8B 08 53 53 53 53 50 FF 51 44"},
    {"X_EndSceneSite", 0x006534CAUL, "A1 C8 B6 99 00 8B 08 50 FF 91 A8 00 00 00"},
    {"X_MouseCoop", 0x00655022UL, "8B 15 EC B5 99 00 8B 06 8B 08 6A 06 FF B2 88 00 00 00 50 FF 51 34"},
    {"X_CursorPolicy", 0x00654FC2UL, "8A 44 24 04 84 C0 A2 AC B7 99 00"},
    {"D_LivesMaxTable", 0x008FC80CUL, "0A 00 00 00 05 00 00 00 03 00 00 00 02 00 00 00"},
    {"D_MenuMgrVt0", 0x0071ACCCUL, "D0 EC 5E 00"},
    {"D_MenuMgrVt7", 0x0071ACE8UL, "E0 EF 5E 00"},
    {"D_CODoorVt0", 0x006F48CCUL, "90 35 42 00"},
    {"D_CODoorVt7", 0x006F48E8UL, "10 BB 42 00"},
    {"D_XGameWndVt9", 0x006F9250UL, "F0 BF 46 00"},
    {"D_XGameWndVt28", 0x006F929CUL, "20 B1 46 00"},
    {"D_TypeRow61", 0x008F9948UL, "05 00 00 1E 82 00 00 1F 00 00 00 00 01 00 00 00"},
    // ---- v1.1 (proxy v9.1): F15 enemy state switcher + live-list picker fix. Generated from
    //      GForce_memdump.bin 2026-11-09 (all unique in the image;
    //      re-disassembled for this build) ----
    {"E_SetWeaponised", 0x0053FF60UL, "8A 44 24 04 56 57 8B F9 88 87 95 06 00 00 E8 8D 66 EE FF 8B B0 4C 01 00 00 85 F6 0F 84 90 00 00 00 81 BE 00 01 00 00 02"},
    {"E_PersistState", 0x00540020UL, "56 8B F1 E8 D8 65 EE FF 85 C0 74 3B 8B CE E8 CD 65 EE FF 8B 80 4C 01 00 00 8B 40 18 8B C8 81 E1 00 00 FF FF 81 F9 00 00 00 42 75 1B 0F B7 D0 85 D2 74 14 85 C0 74 10 8B 4C 24 08 51 50 B9 5C 38 91 00 E8 79 6C F3 FF 5E C2"},
    {"E_GetTransformTask", 0x00411E40UL, "6A FF 68 EB 2E 6D 00 64 A1 00 00 00 00 50 56 A1 0C 03 91 00 33 C4 50 8D 44 24 08 64 A3 00 00 00 00 80 7C 24 18 00 8B 41 2C 8B 0D 48 56 91 00 8D 34 88 74 2E 83"},
    {"E_GetDeathTask", 0x0040CB50UL, "6A FF 68 EB 2D 6D 00 64 A1 00 00 00 00 50 56 A1 0C 03 91 00 33 C4 50 8D 44 24 08 64 A3 00 00 00 00 80 7C 24 18 00 8B 41 2C 8B 0D 34 56 91 00 8D 34 88 74 2E 83"},
    {"E_ObjStateGet", 0x00476CC0UL, "8B 44 24 04 85 C0 74 11 50 E8 A2 FF FF FF 85 C0 74 07 0F B7 40 02 C2 08 00 8B 44 24 08 C2 08 00"},
    {"E_ObjStateFind", 0x00476C70UL, "56 8B 74 24 08 33 C0 85 F6 74 2A 8B 51 04 85 D2 53 57 76 1D 8B 39 81 E6 FF FF 00 00 8B CF 8B FF 0F B7 19 3B DE 74 12 83 C0 01 83 C1 04 3B C2 72"},
    {"E_ObjStateSet", 0x00476CE0UL, "56 57 8B 7C 24 0C 85 FF 8B F1 75 07 5F 33 C0 5E C2 08 00 57 E8 77 FF FF FF 85 C0 75 5B 8B 46 08"},
    {"E_CtrlSetMode_vt8", 0x005BFA30UL, "56 57 8B 7C 24 0C 8B F1 8B 4E 24 57 56 E8 CE 03 00 00 84 C0 74 0F 6A 00 57 8B CE E8 80 76 EF FF 5F 5E C2 04 00 5F 32 C0"},
    {"E_ModeMachineSetMode", 0x004B70D0UL, "51 53 56 8B F1 8B 4E 1C 57 33 FF 85 C9 C7 44 24 0C FF FF FF FF 74 07 8B 41 08 89 44 24 0C 8B 5C 24 14 33 C0 39 7E 10 76 22 8B 56 14 55 8D 49 00"},
    {"E_ModeMachineGetMode", 0x004B6FC0UL, "8B 41 1C 85 C0 75 04 83 C8 FF C3 8B 40 08 C3"},
    {"E_SetAllied_5B1E10", 0x005B1E10UL, "80 7C 24 04 00 56 8B F1 0F 84 A2 00 00 00 F3 0F 10 86 C0 00 00 00 0F 2F 05 2C 74 8B 00 77 7F 8B"},
    {"E_SetAllied_56EE30", 0x0056EE30UL, "57 8B F9 E8 88 81 F4 FF 3D 56 00 00 61 75 34 8B CF E8 5A 11 04 00 85 C0"},
    {"E_SetAllied_570F00", 0x00570F00UL, "56 8B F1 E8 B8 60 F4 FF 3D 56 00 00 61 75 0E 8B 06 8B 50 20 68 5B 00 00"},
    {"E_SetAllied_575C60", 0x00575C60UL, "53 56 33 DB 38 5C 24 0C 57 8B F1 0F 84 B3 02 00 00 E8 CA B3 03 00 84 C0"},
    {"E_SetAllied_57F0D0", 0x0057F0D0UL, "53 8B 5C 24 08 84 DB 56 8B F1 74 66 E8 5F 1F 03 00 84 C0 75 5D 8B CE E8"},
    {"E_CtrlUpdate_5B2270", 0x005B2270UL, "0F 57 C0 53 56 8B F1 F3 0F 10 8E C0 00 00 00 33 DB 0F 2F C8 57 76 45 F3 0F 10 15 B0 C2 90 00 F3"},
    {"E_HoldUpdate_5B0D20", 0x005B0D20UL, "8B 41 18 80 B8 97 06 00 00 00 75 1D 80 B8 95 06 00 00 00 8B 01 8B 50 20"},
    {"E_ResGate_5BFE10", 0x005BFE10UL, "51 53 55 56 57 8B 7C 24 18 89 4C 24 10 8B CF E8"},
    {"E_BlenderTexture", 0x00552910UL, "8B 81 9C 06 00 00 2D 00 00 00 7D 74 18 83 E8 01 74 0C 83 E8 01 75 2E B8 CE 03 00 06 EB 0C B8 CF 03 00 06 EB 05 B8 CD 03 00 06 50 8B 81 1C 05 00 00 8B 50 08 52 68 CC 03 00 06 81 C1 DC 01 00 00 E8 65 5D 0E 00 C3"},
    {"E_ChrRowLookup", 0x005352E0UL, "8B 15 F0 4D 90 00 56 8B 74 24 08 33 C0 85 D2 57 7E 1C 8B 3D F4 4D 90 00"},
    {"E_SpawnXorD4", 0x00430701UL, "8A 4B 60 84 C9 74 0A F6 46 1C 01 74 23 84 C9 75 06 F6 46 1C 01 75 19 83"},
    {"E_EggFanActive", 0x0055D8B0UL, "51 56 8B F1 E8 F7 26 05 00 8B 10 8B C8 8B 42 14"},
    {"E_EggFanB1Update", 0x0055DE80UL, "56 57 6A 00 8B F1 E8 25 21 05 00 8B C8 E8 BE C0"},
    {"E_EggFanDetonateEnter", 0x0055DFC0UL, "83 EC 10 56 8B F1 E8 D5 1F 05 00 85 C0 74 10 6A"},
    {"E_ItemDtorClearTrig", 0x00472BEEUL, "8B 8E 4C 01 00 00 3B CB 74 22 8B 01 8B 50 08 FF D2 3B C6 75 17 8B 8E 4C 01 00 00 E8 82 F4 FA FF 8B 86 4C 01 00 00 89 98 E8 00 00"},
    {"E_EnvListWalk", 0x0042CA87UL, "A1 6C 2B 91 00 85 C0 74 20 8D 50 FC 85 D2 74 19 56 52 8B CF E8 50 FC FF FF 85 C0 75 0E 8B 52 08 85 D2 74 05 83 C2 FC 75"},
    {"E_ChildListWalk", 0x0042FC3EUL, "8B 8E 8C 00 00 00 85 C9 74 65 8B 41 08 85 C0 74 16 8B 90 04 01 00 00 81 FA DE 00 00 1F 74 11 81 FA 9C 00 00 1F 74 11 8B 49 04 85 C9 75 DC"},
    {"E_ScanTargetExpr", 0x00471075UL, "8B 15 F8 54 91 00 85 D2 75 0D 8B 3D 00 55 91 00 85 FF 74 03 8B 57 08 39 96 4C 01 00 00"},
    {"E_ShredderActiveExit", 0x00572960UL, "81 7C 24 04 00 00 00 61 56 8B F1 0F 85 C8 00 00"},
    {"D_CtrlBaseVt8", 0x0071795CUL, "30 FA 5B 00"},
    {"D_CtrlBaseVt43", 0x007179E8UL, "10 1E 5B 00"},
    {"D_CtrlBaseUpdate", 0x00717944UL, "70 22 5B 00"},
    {"D_EggFanCtrlVt35", 0x0070E2B0UL, "B0 D8 55 00"},
    {"D_BlenderHVt59", 0x0070D498UL, "10 29 55 00"},
    {"D_EnemyHSize", 0x0070BF88UL, "9C 06 00 00"},
    {"D_EnemyHVt0", 0x0070BF94UL, "50 F9 53 00"},
    {"D_BlenderHSize", 0x0070D2A0UL, "A0 06 00 00"},
    {"D_CoffeeHSize", 0x0070D82CUL, "A0 06 00 00"},
    {"D_CDPlayerHSize", 0x0070D548UL, "A0 06 00 00"},
    {"D_EggFanCtrlSize", 0x0070E214UL, "FC 00 00 00"},
    {"D_IronCtrlSize", 0x0070F988UL, "04 01 00 00"},
    {"D_TypeRow73Blender", 0x008F9A08UL, "02 00 00 1E 92 00 00 1F"},
    {"D_TypeRow147Mouse", 0x008F9EA8UL, "02 00 00 1E E5 00 00 1F"},
    // ---- v1.2 (proxy v9.2): third-person camera distance. Checked against
    //      GForce_memdump.bin 2026-11-09, each unique in the image. The proxy re-checks them right before patching
    //      (GPig_SigCheckNow), also with [Overlay] Enabled=0. Patch sites: cave A' 0x51A23C (5 bytes, inside
    //      C_CamProbeLenSite), cave B 0x52DC67 (8 bytes, inside C_CamEyeRadiusSite). Note: the recipe's eye-builder
    //      guard address 0x5313CC is off by 2; the bytes start at 0x5313CA. ----
    {"C_CamProbeLenStore", 0x0051A217UL, "F3 0F 11 44 24 0C 74 1D F3 0F 10 89 74 05 00 00"},
    {"C_CamProbeLenSite", 0x0051A236UL, "F3 0F 11 44 24 0C D9 44 24 14 53 D9 E0 57 D9 5C 24 18"},
    {"C_CamEyeRadiusSite", 0x0052DC5FUL, "F3 0F 11 86 C4 08 00 00 F3 0F 10 86 C8 08 00 00 F3 0F 10 8E BC 08 00 00"},
    {"C_CamEyeBuilderCall", 0x005313CAUL, "74 07 8B CE E8 4D C7 FF FF"},
    {"D_CamHandlerVt50", 0x0070B8B4UL, "20 0F 53 00 30 A0 52 00 C0 34 40 00 20 0A 53 00 E0 F8 52 00 10 9E 52 00"},
    {"D_CamThirdProbeVt22", 0x0070AE44UL, "A0 A1 51 00 00 1E 52 00 B0 3F 52 00 90 BD 51 00 D0 9F 51 00 F0 9F 51 00 A0 C5 51 00"},
    // ---- v1.2 (proxy v9.2): locked-target highlight. Checked against
    //      GForce_memdump.bin 2026-11-09: each code entry unique in the image.
    //      No patch: the ghost writes data only (item+0x4C colour, 16-bit flags +0x64) at the Present hook. ----
    {"HL_vt12_head", 0x00470E90UL, "83 EC 10 53 55 56 8B F1 8B 8E 44 01 00 00 33 DB 3B CB 57 74 0A 8B 01 8B 90 94 00 00 00 FF D2 A1 84 27 91 00 38 98 64 05 00 00 0F 84 CA 00 00 00"}, // XItem vt[12]: goggles [[0x912784]+0x564]
    {"HL_vt12_visor", 0x00470F8AUL, "39 1D 0C 55 91 00 0F 84 87 02 00 00"},                                  // scan visor [0x91550C]
    {"HL_vt12_tint", 0x00471208UL, "66 83 4E 64 04 66 81 66 64 FD FF C6 86 8C 01 00 00 01 50 EB 3C"},       // visor tint: +0x64 |= 4, &= ~2
    {"HL_vt12_clean", 0x0047121DUL, "38 9E 8C 01 00 00 74 2F 66 81 66 64 F9 FF 8B 4C 24 24 8D 46 4C 50 89 58 14 66 81 60 18 7F FF 51 8B CE 88 9E 8C 01 00 00"}, // post-visor &= ~6
    {"HL_zfunc_sh", 0x006966D8UL, "8A 86 A8 01 00 00 C0 E8 05 A8 01 75 08 66 F7 47 04 00 10 74 0B 6A 08 6A 17 E8 EE E5 FC FF"}, // 0x20 -> ZFUNC ALWAYS
    {"HL_zfunc_ff", 0x00694702UL, "8A 47 18 C0 E8 05 A8 01 75 08 66 F7 43 04 00 10 74 0B 6A 08 6A 17 E8 C7 05 FD FF"},
    {"HL_combine", 0x00638161UL, "55 8B EC 51 51 8B 55 10 8B 45 0C 53 8B 5D 08 56 57 6A 0C 59 8B F2 8B FB F3 A5 8A 48 1A 3A 4B 1A"},
    {"HL_item_ctor", 0x00472A56UL, "8B F1 89 74 24 10 E8 40 80 1B 00 33 DB C7 06 7C 94 6F 00"},              // XItem vtable 0x6F947C
    {"D_XItemVt12", 0x006F94ACUL, "90 0E 47 00"},                                                            // XItem vt[12] = 0x470E90
    {"HL_scanbounds", 0x0049EBF0UL, "6A FF 68 2B 66 6D 00 64 A1 00 00 00 00 50 81 EC BC 00 00 00 53 55 56 57 A1 0C 03 91 00 33 C4 50 8D 84 24 D0 00 00 00 64 A3 00 00 00 00 89 4C 24 14 8B AC 24 EC 00 00 00 33 DB 3B EB 75 0B 8B 69 08 3B EB 0F 84 DD 0C 00 00"}, // node ecx, trig arg 4
    {"HL_scanbounds_ret", 0x0049F935UL, "8B 8C 24 D0 00 00 00 64 89 0D 00 00 00 00 59 5F 5E 5D 5B 81 C4 C8 00 00 00 C2 10 00"}, // ret 0x10
    {"HL_vpcopy", 0x0052C940UL, "83 EC 40 56 57 8B C1 B9 10 00 00 00 BE 10 B3 99 00 8D 7C 24 08 F3 A5 8D B8 FC 09 00 00 B9 10 00 00 00 8D 74 24 08 F3 A5 5F 5E 83 C4 40 C3"}, // handler+0x9FC = VP
    {"HL_render_skip", 0x0046C050UL, "83 EC 50 80 3D 96 25 91 00 00 53 8B D9 0F 85 3F 03 00 00 80 3D 18 25 91 00 00 0F 85 32 03 00 00"}, // [0x912596]/[0x912518]
    {"HL_dispsize", 0x00653DD3UL, "8B 86 A8 11 00 00 80 F9 01 66 89 46 0A 75 08 8B 86 9C 11 00 00 EB 06 8B 86 AC 11 00 00 D9 E8 66 89 46 0C"}, // XDisplay +0xA/+0xC u16
    // ---- v1.3a (proxy v9.3a): engine-driven Object actions + generic enemy modes/stun/dormant v2. Generated from
    //      GForce_memdump.bin 2026-11-09 (code: unique in .text;
    //      data: exact bytes). E_* / D_* enemy entries gate GF_ENEMY_* since step 2. ----
    {"F_Activate", 0x0046D610UL, "56 8B 74 24 08 8B 86 10 01 00 00 D1 E8 A8 01 75 31 F6 86 10 01 00 00 01"}, // Activate thiscall(env 0x912AA8; trig) ret 4 (ecx unused)
    {"F_Deactivate", 0x0046D5E0UL, "56 8B 74 24 08 8B 86 10 01 00 00 D1 E8 A8 01 75 1B F6 86 10 01 00 00 01"}, // Deactivate thiscall(env; trig) ret 4
    {"F_SetStateBits", 0x00420BF0UL, "8B 44 24 04 56 8B F1 8B 16 09 86 10 01 00 00 8B"}, // trig thiscall(bits): state |= bits, wakes item
    {"F_ClearStateBits", 0x00420C20UL, "8B 44 24 04 56 8B F1 8B 16 F7 D0 21 86 10 01 00"}, // trig thiscall(bits): state &= ~bits
    {"F_RunScript", 0x00403010UL, "51 53 8B 5C 24 0C 56 8B F1 80 BE 54 01 00 00 00 74 22 8B 86 2C 01 00 00"}, // XGameScriptMain thiscall(id, force) ret 8; 0xFF = rejected
    {"F_KillThread", 0x004012B0UL, "56 57 8B 7C 24 0C 8B F1 8B 84 BE 58 01 00 00 8B"}, // thread vt[5] thiscall(slot) ret 4; no NULL-slot check
    {"F_CreateGameScript", 0x0041F2E0UL, "6A FF 68 06 33 6D 00 64 A1 00 00 00 00 50 83 EC 08 53 56 57 A1 0C 03 91"}, // trig vt[12] (call directly; FS_PrecachePriority overrides vt[12])
    {"F_ItemIsA", 0x00403480UL, "56 8B F1 8B 8E 44 01 00 00 85 C9 74 14 8B 01 8B 10 FF D2 8B 4C 24 08 3B"}, // item thiscall(classInfo): handler kind-of
    {"F_ReleasePickups", 0x0045F5E0UL, "6A FF 68 70 4E 6D 00 64 A1 00 00 00 00 50 83 EC 44 53 55 56 57 A1 0C 03"}, // BaseScript handler thiscall(params[0x20], +0x14 mask) ret 4
    {"F_ScriptEntryLookup", 0x0060D05BUL, "8B 44 24 04 C1 F8 08 50 E8 B4 FD FF FF 85 C0 74 0B FF 74 24 08 8B C8 E8"}, // env 0x912AA8 thiscall(u16 [t+0xE4], [t+0x130]) -> blob
    {"F_Vt9AnimMsg", 0x00421500UL, "53 8B 5C 24 08 57 8B F9 8B 87 E8 00 00 00 85 C0 0F 84 CA 00 00 00 8B 80"}, // XTrigger vt[9]: ids 3..12 -> t+0x137 (0x4215F6), cue jump
    {"F_OBStaticMsg", 0x004347E0UL, "56 57 8B 7C 24 0C 57 8B F1 E8 82 CE FE FF 84 C0 74 09 8B 06 8B 50 3C 8B"}, // OB_Static/OB_Container vt[7] (21/22 persist d1)
    {"F_TrigInRange", 0x004219F0UL, "51 F3 0F 10 0D 6C 25 91 00 F3 0F 10 15 70 25 91"}, // dist^2 t+0xA4 to [0x91256C] vs +0xF4 (readout replica)
    {"F_FireOutput", 0x0046FC90UL, "51 55 8B 6C 24 0C 81 7D 48 00 00 08 41 89 4C 24 04 74 73 56 57 33 FF 57"}, // XItemEnv::FireOutput thiscall(env; trig); d15 0x41080000 skipped
    {"F_StateGet", 0x00476CC0UL, "8B 44 24 04 85 C0 74 11 50 E8 A2 FF FF FF 85 C0 74 07 0F B7 40 02 C2 08 00 8B 44 24 08 C2 08 00"}, // alias of E_ObjStateGet
    {"F_BroadcastLinks", 0x0041E960UL, "8B 44 24 08 8B 4C 24 04 50 51 B9 A8 2A 91 00 E8 5C ED 04 00 C3 CC CC CC"}, // cdecl(trig, msg) -> 0x46D6D0 linkPtr[0..6]
    {"F_BSRemoveBody", 0x0045B160UL, "8B 41 04 66 83 48 10 10 83 C0 10 33 C0 C3"}, // BaseScript vt[50]: item+0x10 |= 0x10 (transient)
    {"F_BSResetLabel", 0x00459CC0UL, "56 8B F1 8B 46 04 8B 80 4C 01 00 00 85 C0 74 07"}, // BaseScript vt[51]: t+0x137 = 0
    {"E_StunTaskGet", 0x0042F980UL, "6A FF 68 3B 3C 6D 00 64 A1 00 00 00"}, // XMotorTask_Stun get/create thiscall(motor h+0x4C0; create) ret 4; +4 = seconds
    {"E_Unstun", 0x0040CC40UL, "8B 41 2C 8B 0D 30 56 91 00 56 8D 34"}, // thiscall(motor h+0x4C0), plain ret (= op 0xB7, Dish msg 0x11)
    {"E_IsStunned", 0x005B1590UL, "E8 0B EA FF FF 8B C8 E8 74 7C F0 FF"}, // res-1 owner kind-of 0x6FEBDC (replicated, not called)
    {"E_ResOwnerGet", 0x005BFEE0UL, "53 56 57 8B F9 33 F6 39 77 10 7E 21"}, // first motor fn whose current mode has mask & 1 (replicated)
    {"E_FrozenTaskGet", 0x0044CCE0UL, "6A FF 68 7B 48 6D 00 64 A1 00 00 00"}, // XMotorTask_Frozen get/create (disabled until the Frozen exit is read)
    {"E_HazardTaskGet", 0x004C2430UL, "6A FF 68 7B 7D 6D 00 64 A1 00 00 00"}, // XMotorTask_HazardCovered get/create (disabled, probe)
    {"E_InvFindWeapon", 0x005711F0UL, "53 56 57 8B F9 33 F6 39 77 14 7E 4C 8B 5C 24 10 83 FB FF 74 0E 8B 47 18 8B 0C B0 39 99 20 06 00 00 75 2D 8B 57 18 8B 0C B2 8B 01 8B 90 E8 00 00 00 FF D2 84 C0 74 19 8B 47 18 8B 0C B0 8B 11 8B 02 FF D0 3D 64 60"}, // thiscall(ecx = *(h+0x514) inventory POINTER; idx) ret 4 -> laser
    {"E_LaserHolster", 0x00590490UL, "8B 81 24 06 00 00 8B 50 10 81 C1 24 06 00 00 6A 00 68 49 00"}, // XItemHandler_WeaponLaserGuide vt[60]: weapon mode 0x61000049
    {"E_GetYaw", 0x00534E50UL, "51 8B 41 04 D9 80 A8 00 00 00 D9 80"}, // thiscall(h) -> ST0 atan2(item+0xA8, item+0xB0)
    {"E_GetPhys", 0x004A2720UL, "8B 41 04 8B 80 48 01 00 00 C3"}, // thiscall(h) -> phys (+8 bit0 airborne)
    {"E_SquadBound_540070", 0x00540070UL, "56 8B F1 E8 88 65 EE FF 85 C0 74 3F"}, // squad-bound check (replica gate: [t+0x94]+0x100/+0x104)
    {"D_TypeInfoColPtr", 0x008AA45CUL, "80 A9 8D 00"}, // type_info vftable 0x8AA460 [-4] = COL 0x8DA980 (RTTI check)
    {"D_LaserGuideVt60", 0x0071616CUL, "90 04 59 00"}, // [0x71607C+0xF0] = 0x590490 holster
    {"D_XfFnVt8", 0x00709734UL, "30 FA 5B 00"}, // XMotorFunction_EnemyTransform vt[8] = SetMode 0x5BFA30
    {"D_IdleFnVt8", 0x00707A68UL, "30 FA 5B 00"}, // XMotorFunction_EnemyIdle vt[8] = 0x5BFA30
    {"D_StunnedFnVt8", 0x006FEF50UL, "30 FA 5B 00"}, // XMotorFunction_Stunned vt[8] = 0x5BFA30
    {"D_BaseScriptVt50", 0x006F8E64UL, "60 B1 45 00 C0 9C 45 00"}, // XItemHandler_BaseScript vt[50]/[51]
    {"D_ObjectVt50", 0x006F6A3CUL, "60 B1 45 00 C0 9C 45 00"}, // XItemHandler_Object vt[50]/[51]
    {"D_CI_BaseScript", 0x006F88ACUL, "00 AC 6F 00 94 88 6F 00"}, // class-info {parent, name} XItemHandler_BaseScript
    {"D_CI_Object", 0x006F67B0UL, "AC 88 6F 00"}, // class-info XItemHandler_Object parent = 0x6F88AC
    {"D_CI_Stunned", 0x006FEBDCUL, "D8 B9 6F 00 C4 EB 6F 00"}, // class-info {parent, name} XMotorFunction_Stunned
    {"D_NPCVt9", 0x006F2E10UL, "C0 1A 43 00"}, // NP_NPCGeneric vt[9] = 0x431AC0
    // ---- v1.3a step 2 (proxy v9.3a): enemy side v2 (dormant v2 / Hold v2 / stun / modes leave rules). Evidence
    //      sites for the layouts the TICK ops write (unique in .text). ----
    {"E_TaskDeleteIdiom", 0x0057298DUL, "8B 48 2C 8B 15 48 56 91 00 8D 3C 91 8B 0F 85 C9 74 0E 8B 01 8B 10 6A 01 FF D2 C7 07 00 00 00 00"}, // Shredder 4C exit: task = [motor+0x2C][idx]; t->vt[0](1); slot = 0
    {"E_MoveStopIdiom", 0x004BF548UL, "8B 15 F4 55 91 00 8B 04 91 85 C0 74 1F D9 86 CC 00 00 00 0F 57 C0 D9 58 0C F3 0F 11 40 08 D9 86 CC 00 00 00 F3 0F 11 40 14 D9 58 18"}, // CutScene stop: Move task +8 = 0, +0xC/+0x18 = yaw, +0x14 = 0
    {"E_FlyLandReq", 0x00504DFEUL, "8B 0D 58 56 91 00 8B 04 88 85 C0 74 2A 80 78 28 00 74 0E 68 06 00 00 61 8B CE"}, // Fly update: task byte +0x28 -> SetMode(0x61000006 Land)
    {"E_FlyLandExit", 0x00504D50UL, "56 8B F1 8B 46 04 8B 48 18 E8 C2 D9 F9 FF 85 C0 74 06 66 81 60 08 FE FF"}, // Land exit: phys word +8 &= ~1 (airborne), task +0x60 = 1
    {"E_XfInactiveUpd", 0x0050D1B0UL, "56 8B F1 8B 4E 04 E8 45 28 0B 00 8B 40 2C 8B 0D 48 56 91 00 8B 04 88 85 C0 74 31 8A 48 04"}, // Transform fn Inactive update: want/is -> 0x20 / 0x50
    {"E_StunnedRetrig", 0x004D5280UL, "56 8B F1 8B 4E 04 80 79 39 00 74 2E 57 E8 6E A7 0E 00 8B 40 2C 8B 0D 30 56 91 00 8B"}, // Stunned fn: +0x39 = 0 ignores a re-stun (task +0xD)
    {"E_StunDurRow", 0x005B281EUL, "85 BE B0 00 00 00 0F 84 24 03 00 00 8B CE E8 5F ED FF FF 84 C0 74 08 C7 44 24 1C 00 00 00 00 8B 46 18 8B 80 1C 05 00 00 F3 0F 10 40 24 8B"}, // OnDamage: stun mask ctrl+0xB0, duration [h+0x51C]+0x24
    {"E_MSensorStunDur", 0x005711CEUL, "F3 0F 10 40 20 0F 2F 05 2C 74 8B 00 76 04"}, // MotionSensor vt[20]: duration = trig+0x20 when > 0
    {"E_MSensorLaserBusy", 0x00571450UL, "56 8B F1 8B 46 18 8B 88 14 05 00 00 6A FF E8 8D FD FF FF 85 C0 74 09 80 B8 F4"}, // MotionSensor A5: laser = 0x5711F0(*(h+0x514), -1), busy = byte +0x6F4
    {"E_IronSquadExit", 0x0056B0E0UL, "81 7C 24 04 5B 00 00 61 75 15 8B 49 18 51 68 BF 00 00 1F E8 78 4F FD FF"}, // Iron 56 exit: only when next == 5B, squad 0x540070(0x1F0000BF) unchecked
    {"E_ZombieA7Exit", 0x0058CFC2UL, "8B CD E8 C7 2F 02 00 8B 88 4C 01 00 00 8B 81 94 00 00 00 81 B8 00 01 00 00 0E 00 00 1E 75 3C 81 B8 04 01 00"}, // ZombieComputer A7 exit: [trig+0x94]+0x100 deref without a check
    {"D_MSensorVt20", 0x007100F4UL, "90 11 57 00"}, // MotionSensor ctrl vt[20] = 0x571190
    // ---- v1.3 step 3 (proxy v9.3): Object actions panel. Evidence sites for the layouts the TICK ops replicate or
    //      write (script object/threads, op 0x26-0x28 thread controls, BaseScript waits, socket 116, drop-loot mask)
    //      (code entries unique in .text). ----
    {"X_SendMsgTail", 0x0046D682UL, "83 E8 01 74 12 83 E8 01 75 34 56 8B CF E8 7C FF"}, // SendMessage 0x46D660: r = vt[7]; r==1 -> inline Deactivate, r==2 -> 0x46D610
    // v9.4 MCP message tap (GF_MSGTAP): the other two dispatchers' vt[7] calls; the tap labels a delivery by the return
    // address after these calls (0x46D706 Broadcast, 0x46FCCE FireOutput; SendMessage's is 0x46D682 above)
    {"X_BcastVt7Site", 0x0046D6FCUL, "8B 16 8B 42 1C 55 8B CE FF D0"}, // Broadcast 0x46D6D0: mov edx,[esi]; mov eax,[edx+1C]; push ebp; mov ecx,esi; call eax
    {"X_FireVt7Site", 0x0046FCC4UL, "8B 16 50 8B 42 1C 8B CE FF D0"},  // FireOutput 0x46FC90: mov edx,[esi]; push eax; mov eax,[edx+1C]; mov ecx,esi; call eax
    {"X_OpPause", 0x004023F5UL, "81 7F 08 FE 00 00 00 8D 93 58 01 00 00 BE 10 00 00 00 7D 3D 8D A4 24 00"}, // script op 0x26: threads +0xF2 == p -> +0xF3 = 1; s+0x134[p] = 1
    {"X_OpResume", 0x00402491UL, "81 7F 08 FE 00 00 00 8D 8B 58 01 00 00 7D 46 BE 10 00 00 00 8B 11 85 D2"}, // script op 0x27: +0xF3 = 0, +0x04 = 0; s+0x134[p] = 0
    {"X_OpRestart", 0x00402574UL, "0F B6 B2 F2 00 00 00 8D 04 B6 8B B3 20 01 00 00 66 8B 04 86 66 89 82 D8"}, // script op 0x28: +0xD8 = proc start, flags +0xEA..0xEE/+0xF3/+0x0C = 0
    {"X_SetVarLocals", 0x0040142CUL, "8B 89 A0 01 00 00 8B 41 10 85 C0 74 0C 8B 4C 24 0C 0F B6 D2"}, // SetVar: var >= s+0x14F -> [thread+0x10][var - globals]
    {"X_ScriptCtorCounts", 0x00402C7CUL, "8A 4D 2D 88 8E 4E 01 00 00 8A 55 2E 88 96 4F 01 00 00 0F B6 45 2F 3A C3"}, // script ctor: s+0x14E vars, +0x14F globals, +0x150 procs, +0x14C lines
    {"X_ScriptCtorPtrs", 0x00402D46UL, "8D 44 95 34 8D 4D 34 89 8E 20 01 00 00 89 86 1C 01 00 00 33"}, // script ctor: s+0x120 procs = blob+0x34, s+0x11C lines
    {"X_RunSyncThread", 0x00402A94UL, "8D 7E 14 8B 06 8B 50 28 8B CE FF D2 6A 01 57 8D 44 24 14 50 8B CE 89 BE"}, // RunSync: embedded thread s+0x14, s+0x1A0 = thread (locals s+0x24 not reset)
    {"X_ScriptLookupArgs", 0x0041F318UL, "8B 86 30 01 00 00 33 DB 3B C3 0F 8C 47 01 00 00 50 0F B7 86 E4 00 00 00 50 B9 A8 2A 91 00 E8 20"}, // CreateGameScript: blob = 0x60D05B(env; u16 [t+0xE4], [t+0x130])
    {"X_BSWaitSlots", 0x00421542UL, "8B 8F E8 00 00 00 8B 81 44 01 00 00 B9 03 00 00 00 39 88 E0 04 00 00 BA 06 00 00 00 75 0E 39 98"}, // vt[9]: loop slots h+0x4E0/0x4FC/0x518/0x534 (type 3, msg +4), wait h+0x4A0
    {"X_Socket116", 0x00438BB8UL, "8B 81 E8 00 00 00 85 C0 74 39 8B 80 44 01 00 00 85 C0 74 2F 8B 80 FC 05"}, // PowerCore_Socket 116: handler +0x5FC read (socket handler only)
    {"X_DropLootMask", 0x0045F682UL, "81 B8 04 01 00 00 CA 00 00 1F 75 54 8B CE E8 6B 6F FC FF 8B 80 4C 01 00 00 8B 58 18 3B DF 75 07"}, // 0x45F5E0: OB_Container (0x1F0000CA) mask = d3, else params+0x14
    {"X_ScriptVtStore", 0x00408C1BUL, "C7 06 64 27 6F 00 E8 4A FE FF FF 66 8B BF E4 00"}, // script ctor stores vtable 0x6F2764 ([t+0x98] check)
    {"X_RunScriptRet", 0x0040326DUL, "53 50 8B CE FF D2 85 C0 74 4A 3D FF 00 00 00 74 43 8B 8C 86 54 01 00 00"}, // RunScript async: StartThread -> slot, returns slot (0xFF rejected)
    {"D_GameScriptVt", 0x006F2778UL, "B0 12 40 00 B0 D7 40 00 00 11 40 00 70 2A 40 00"}, // XGameScriptMain vt[5] 0x4012B0 / vt[6] / vt[7] 0x401100 / vt[8] 0x402A70
    // ---- v1.4 (proxy v9.3b part 1): Jump to + Noclip (gpig_player.cpp). 29
    //      code sigs + 4 slot/vtable dwords (re-verified) and 10 evidence sites for the
    //      globals/fields the gates read (code entries unique). ----
    {"JT_ResetHistory", 0x004AE3F0UL, "83 79 04 00 0F 57 C0 74 48 8B 41 04"}, // XItemPhysics ResetHistory thiscall(phys), plain ret
    {"JT_ZeroVelocity", 0x004AD0F0UL, "0F 57 C0 F3 0F 11 81 D8 00 00 00 F3"}, // XItemPhysics ZeroVelocity thiscall(phys), plain ret (+0xAC..+0xD8 = 0)
    {"JT_IsZoneActive", 0x0060D0ECUL, "66 83 7C 24 04 FF 75 04 32 C0 EB 2A 8B 44 24 04 C1 F8 08 50 E8 EF"}, // IsZoneActive thiscall(env 0x912AA8; WORD zone) ret 4 -> al
    {"JT_CamHandler", 0x00515BA0UL, "8B 41 18 85 C0 74 07 8B 80 44 01 00 00 C3"}, // GetCameraHandler thiscall(0x915738) -> [[+0x18]+0x144]
    {"JT_SetOrbit", 0x0052ADE0UL, "F3 0F 10 44 24 04 D9 81 CC 08 00 00 F3 0F 11 81"}, // camera SetOrbit thiscall(hc; float yaw) ret 4 (+0x8B4 yaw, +0x8BC = +0x8CC)
    {"JT_SnapFrames", 0x0052AF00UL, "8A 44 24 04 88 81 26 19 00 00 C6 81 70 19 00 00"}, // camera SnapFrames thiscall(hc; byte) ret 4 (+0x1926)
    {"JT_CamYaw", 0x0052ACC0UL, "8B C1 80 B8 B4 1A 00 00 00 74 18 F3"}, // camera yaw thiscall(hc) -> ST0 (move heading base, 0x5B8C37)
    {"JT_MoochRecall", 0x00540FF0UL, "81 EC 28 01 00 00 53 55 8B 2D DC 28 91 00 56 8B"}, // Mooch recall: no args, no ecx, plain ret; derefs [0x9128E8] unguarded
    {"JT_MoochRecallCond", 0x0046BE71UL, "A1 E8 28 91 00 85 C0 74 20 8B 80 44 01 00 00 F3 0F 10 80 8C 06 00 00 0F 2E 05 2C 74 8B 00 9F F6 C4 44 7A 05"}, // TeleportTo: recall only when Mooch handler +0x68C == 0.0
    {"JT_TpMoveTaskYaw", 0x0046BDABUL, "8B 8D EC 04 00 00 8B 15 F4 55 91 00 8B 04 91 85 C0 74 09 D9 86 B8 00 00 00 D9 58 18"}, // TeleportTo: Move task [[h+0x4EC]+4*[0x9155F4]] +0x18 = yaw
    {"JT_FloorQCtor", 0x004708F0UL, "55 56 8B E9 57 8D 75 30 BF 03 00 00"}, // floor query ctor thiscall(Q), plain ret (no dtor)
    {"JT_FloorQInit", 0x0063338EUL, "55 8B EC 8B 45 08 D9 00 33 D2 D9 19"}, // floor query init thiscall(Q; vec4*, minY, maxY, 0, 0x400) ret 0x14
    {"JT_FloorQuery", 0x004725B0UL, "81 EC 64 01 00 00 56 57 8B F9 8D 4C"}, // XItemEnv floor query thiscall(env 0x912AA8; Q, 1, 1) ret 0xC
    {"JT_FloorUseRespawn", 0x00545024UL, "6A 01 6A 01 8D 4C 24 20 51 B9 A8 2A 91 00 E8 79 D5 F2 FF F6 84 24 78 01 00 00 01 74 0C F3 0F 10 44 24 78 F3 0F 11 44 24 0C"}, // SetRespawnPoint floor probe: hit = Q+0x160 bit0, floorY = Q+0x60
    {"JT_TrigVolume", 0x0041F4B0UL, "81 EC 34 01 00 00 57 8B F9 8B 87 08 01 00 00 C1"}, // trigger volume test thiscall(t; vec4* pos) ret 4 -> al
    {"JT_ContactCoarse", 0x00421BA9UL, "F3 0F 10 89 F4 00 00 00 66 0F 28 C2 F2 0F 59 C2 F2 0F 58 D8 66 0F 5A C3 F3 0F 5A C0 0F 5A C9 66 0F 2F C8 76 21"}, // trigger contact: |pos - t+0xC4|^2 < t+0xF4, then 0x41F4B0
    {"NC_ControlLock", 0x004582B0UL, "80 7C 24 04 00 74 1C 83 B9 E4 02 00 00 00 75 09 8B 44 24 08 A3 50 24 91 00"}, // XApp SetPlayerControlLock thiscall(0x912170; bool, mask) ret 8; count [0x912454]
    {"NC_LockReset", 0x00458300UL, "33 C0 89 81 E4 02 00 00 A3 50 24 91"}, // control lock reset (count = mask = 0)
    {"NC_CollisionGate", 0x0060BEC5UL, "8B 46 08 F6 40 10 10 75 17 8B 88 48 01 00 00 85 C9 74 0D 0F B7 41 08 A8 22 75 05 8B 01 FF 50 10"}, // world collision skipped when phys word +8 & 0x22
    {"NC_GravityGate", 0x004AE052UL, "F6 46 08 01 0F 85 82 00 00 00"}, // gravity skipped when phys byte +8 bit0
    {"NC_ShouldFallGround", 0x004C0BC2UL, "F6 45 0A 01 0F 85 99 00 00 00"}, // should-fall false when phys +0x0A bit0 (no Fall mode, no 30 m death)
    {"NC_GetAxis", 0x0048AFA0UL, "A1 0C D2 8F 00 85 44 24 0C 74 31"}, // XGamePad GetAxis thiscall(pad; byte idx, axis, mask) ret 0xC -> ST0
    {"NC_KillzoneUpd", 0x00443070UL, "83 EC 24 56 8B F1 8B 46 18 8B C8 C1 E9 1E F6 C1"}, // TR_Killzone vt5 (slot 0x6F4B40), plain ret, returns 3
    {"NC_LoadLevelWake", 0x00441070UL, "83 EC 20 56 8B F1 F6 86 0C 01 00 00"}, // TR_LoadLevel vt6 wake (slot 0x6F4C04): 2 = countdown, 3 = stay asleep
    {"NC_PhysUpdate", 0x004ADF40UL, "83 EC 14 56 8B F1 F3 0F 10 86 10 01 00 00"}, // XItemPhysics vt0 update
    {"NC_PrePhysSite", 0x00458A6EUL, "B9 A8 2A 91 00 E8 68 73 01 00"}, // UpdateGame: mov ecx,0x912AA8; call 0x46FDE0 (pre-physics hook site 0x458A73)
    {"NC_BaseActiveMove", 0x005B8D88UL, "D9 44 24 24 D9 44 24 28 E8 15 EF 0F 00 D9 5C 24 1C D9 44 24 1C D8 44 24 14 D9 5C 24 14 D9"}, // GPig BaseActive: heading = camYaw + atan2(ax, -ay)
    {"NC_FallDeath", 0x004C0CF8UL, "6A 01 8D 8F C0 04 00 00 E8 4B BE F4"}, // Fall update: past fn+0x38 (30 m) -> Death task
    {"NC_DispConsume", 0x004AE0EDUL, "F3 0F 10 4E 14 F3 0F 10 56 38"}, // phys update adds +0x14..+0x20 RAW (caller scales by T*dt)
    {"X_GfmRequestInit", 0x006F06ACUL, "A2 CC 59 91 00 A2 CD 59 91 00 A2 CE 59 91 00 A3"}, // GFM request fields init: byte [0x9159CC], [0x9159D0], [0x9159D4] = -1, [0x9159E0] = -1
    {"X_GfmUpdateReqs", 0x005A9395UL, "8B 4E 04 80 79 24 00 74 0E 8B 01 8B 50 10 6A 00 6A 06 FF D2 5F 5E C3 83"}, // XGameFlowGame::Update: GFM +0x24 -> 6, +0x28 -> 5 Teleporting, +0x2C -> 0xB
    {"X_RdvTaskSlot", 0x0043EEFBUL, "8B 80 EC 04 00 00 8B 15 8C 56 91 00 83 3C 90 00 8D"}, // RDV task = [[h+0x4EC]+4*[0x91568C]]
    {"X_PhysAttachedGate", 0x0046FDF4UL, "0F B7 46 10 A8 10 75 16 A8 02 74 12 83 BE 70 01 00 00 00 75"}, // 0x46FDE0: item+0x170 != 0 (attached) skips physics
    {"X_ZoneWordStore", 0x005A7734UL, "B9 A8 2A 91 00 E8 84 45 06 00 D9 EE 8B 0D A4 2A"}, // WaitZone enter: GetZoneWord(ecx 0x912AA8; out, pos) -> item+0x154
    {"X_TdtIdiom", 0x005A9B70UL, "F3 0F 10 05 B0 C2 90 00 F3 0F 10 0D 9C C2 90 00 0F 5A C0 0F 5A C9 F2 0F 59 C1 56 8B F1 F3 0F 10 4E 0C"}, // T*dt = [0x90C2B0] * [0x90C29C] (Teleporting update timer)
    {"X_PadIdxAxis", 0x005B8C4BUL, "A1 84 27 91 00 85 C0 74 06 8B 80 74 06 00 00 6A 01 6A 00 50 8B CE E8 3A"}, // BaseActive: pad index [[0x912784]+0x674], GetAxis(idx, 0, 1)
    {"X_TpCamPivot", 0x0046BE3FUL, "6A 01 8B CF F3 0F 11 87 40 09 00 00 F3 0F 11 8F"}, // TeleportTo: hc+0x940..0x94C = pos, SnapFrames(1)
    {"X_CamModeIdGet", 0x004B6FC0UL, "8B 41 1C 85 C0 75 04 83 C8 FF C3 8B"}, // camera mode id = [[hc+0x498+0x1C]+8] (-1 = none)
    {"X_CamModeThirdCmp", 0x00440D40UL, "B9 38 57 91 00 E8 56 4E 0D 00 8B F8 8D 8F 98 04 00 00 E8 69 62 07 00 3D"}, // camera handler +0x498 mode id vs 0x44110002 (Third)
    {"D_KillzoneVt5", 0x006F4B40UL, "70 30 44 00"}, // TR_Killzone vtable 0x6F4B2C slot 5 = 0x443070
    {"D_LoadLevelVt6", 0x006F4C04UL, "70 10 44 00"}, // TR_LoadLevel vtable 0x6F4BEC slot 6 = 0x441070
    {"D_XItemPhysVt0", 0x006FB1C4UL, "40 DF 4A 00"}, // XItemPhysics vtable (item+0x148) slot 0 = update = 0x4ADF40
    {"D_XItemPhysVt4", 0x006FB1D4UL, "D0 14 4B 00"}, // XItemPhysics vtable slot 4 = 0x4B14D0
    // v9.3b review fix: noclip edge guard + control-lock epoch evidence
    {"NC_CamZonePoint", 0x005310EAUL, "F3 0F 10 86 C0 04 00 00 F3 0F 11 44 24 1C F3 0F 10 86 C4 04 00 00 F3 0F 11 44 24 20 F3 0F 10 86 C8 04 00 00 8D 4C 24 1C 51 8D 54 24 14 F3 0F 11 44 24 28 F3 0F 10 86 CC 04 00 00 52 B9 A8 2A 91 00 F3 0F 11 44 24 30 E8 8C AB 0D 00"}, // camera update 0x530F20: zone word of the camera point handler+0x4C0 (GetZoneWord 0x60BCC2) -> camItem+0x154
    {"NC_CamZoneWait9", 0x00531509UL, "E8 DE BB 0D 00 84 C0 75 1B B9 38 57 91 00 E8 84 46 FE FF 3B C6 75 0D 53 6A 09 B9 A8 59 91 00 E8 A3 5B F8 FF"}, // camera update: !IsZoneActive(camItem+0x154) and active handler -> GFM SetMode(9) CameraCutWaitZone
    {"X_PreLoadLockReset", 0x005A9B20UL, "B9 70 21 91 00 E8 D6 E7 EA FF"}, // PreLoading enter: XApp control-lock reset 0x458300 (unconditional)
    {"X_RespawnLockReset", 0x00546815UL, "B9 70 21 91 00 E8 E1 1A F1 FF"}, // XGPigDeathMode_Respawn exit -> 0x5467F0: control-lock reset 0x458300
    // v1.4.1 noclip camera turn (2026-11-09): Inactive vt slot hook -> stock + 0x5B04E0
    {"NC_InactiveUpd", 0x005B7BE0UL, "56 8B F1 8B 46 04 8B 48 18 E8 12 EA E6 FF 39 05 A4 2A 91 00 75 41 83 3D 50 24 91 00 00 75 0F"}, // GPig Inactive update (vt 0x718044 slot 3): player check, mask [0x912450]==0 -> SetMode(Default 0x6100003B)
    {"NC_InactiveCamZero", 0x005B7C0EUL, "8B 4E 04 E8 4A 86 FF FF B9 38 57 91 00 E8 80 DF F5 FF 85 C0 74 13 0F 57 C0 F3 0F 11 80 1C 09 00 00 F3 0F 11 80 20 09 00 00 5E C3"}, // Inactive update: 0x5B0260(ctrl) then hc+0x91C/+0x920 = 0 (camera rotation input killed under the lock)
    {"D_GPigInactiveVt3", 0x00718050UL, "E0 7B 5B 00"}, // XControllerMode_GPig_Inactive vtable 0x718044 slot 3 = update 0x5B7BE0
    {"NC_CamInput", 0x005B04E0UL, "83 EC 24 53 56 8B 35 CC 05 99 00 8B D9 57 B9 38 57 91 00 E8 A8 56 F6 FF"}, // camera rotation input thiscall(ctrl) plain ret: KB/M mouse or pad right stick -> hc+0x91C/+0x920
    {"NC_CamInputMouse", 0x005B0519UL, "A1 B0 B6 99 00 F3 0F 2A 48 30 F3 0F 2A 50 34 A1 84 27 91 00 F3 0F 10 80 7C 0D"}, // camera input KB/M: mouse deltas [0x99B6B0]+0x30/+0x34 x sensitivity [0x912784]+0xD7C
    {"NC_CamInputMouseSt", 0x005B05FFUL, "F3 0F 11 8F 1C 09 00 00 F3 0F 11 87 20 09 00 00 E8 4C 09 F9 FF 84 C0"}, // camera input KB/M: store hc+0x91C/+0x920, then 0x540F60 (player is Mooch) -> Darwin returns
    {"NC_CamInputPad", 0x005B082EUL, "A1 84 27 91 00 85 C0 74 06 8B 80 74 06 00 00 6A 02 6A 02 50 8B CE E8 57 A7 ED FF D9 9F 1C"}, // camera input pad: GetAxis(idx, 2, 2) -> hc+0x91C
    {"NC_DefaultCamTrio", 0x005BD365UL, "8B 4E 04 E8 F3 2E FF FF 8B 4E 04 E8 6B 31 FF FF 8B 4E 04 E8 33 30 FF FF"}, // GPig camera update 0x5BCDB0 tail: 0x5B0260 / 0x5B04E0 / 0x5B03B0 with ecx = ctrl
    {"NC_CamManualRot", 0x00522037UL, "F3 0F 10 81 1C 09 00 00 F3 0F 10 0D 78 57 91 00 0F 5A C0 0F 5A C9 F2 0F 59 C1"}, // Third-family slot 34 0x521FF0: yawIn = hc+0x91C * [0x915778], pitchIn = hc+0x920 * [0x91577C]
    {"NC_CamInvert", 0x0052C770UL, "80 7C 24 04 00 74 20 80 3D 58 58 91 00 00 74 4C 8B 44 24 0C F3 0F 10 05 A4 26 6F 00 F3 0F 5C 00"}, // invert helper thiscall(hc; byte aim, float* yaw, float* pitch) ret 0xC: [0x915855] X, [0x915856] Y, [0x915858] aim Y
    {"NC_CamInputClear", 0x0053148FUL, "F3 0F 11 86 04 09 00 00 F3 0F 11 86 00 09 00 00 F3 0F 11 86 1C 09 00 00"}, // camera update 0x530F20 end: clears hc+0x904/+0x900/+0x91C (NOT +0x920)
    // ---- v1.4 (proxy v9.3b part 1): 120 fps physics fixes R1-R6 (proxy_phys.cpp).
    //      Patch sites (stock bytes), the code around them, the vtable slots that reach them and the 60/rate source;
    //      (code entries unique, no branch into the replaced ranges). ----
    {"PH_SetRate60", 0x0060B1A9UL, "D9 45 08 D9 C1 DE F9 D9 1D A4 C2 90 00"}, // SetRate 0x60B137: [0x90C2A4] = 60/rate ([0x90C280] / rate), the r every physics fix uses
    {"PH_RopeStepSite", 0x004828B0UL, "74 0F 85 C0 74 04 85 C9 75 07 81 4F 20 00 00 00 80 8B CE E8 38 F8 FF FF 8B 7F 20"}, // XItemPhysics_Rope slot 25: call 0x482100 (rope step: vt+0x74 forces + Verlet 0x47BA90) at 0x4828C3, once per tick
    {"PH_RopeStepFn", 0x00482100UL, "56 8B F1 8B 06 8B 50 74 FF D2 8B CE E8 7F 99 FF FF 33 C9"}, // rope step thiscall(rope), no stack args: vt+0x74, Verlet 0x47BA90 ((1/30)^2, no dt)
    {"PH_RopeStepTail", 0x0048214EUL, "C6 86 B4 02 00 00 00 8B CE 5E E9 A3 D7 FF FF"}, // rope step tail: +0x2B4 = 0, jmp 0x47F900 (plain ret 0x480405)
    {"PH_RopeSlot25", 0x00482610UL, "83 EC 20 56 8B F1 8B 46 04 57 8B B8 4C 01 00 00"}, // XItemPhysics_Rope slot 25 0x482610 head (vt+0x64 per-tick dispatch 0x46FD70)
    {"PH_RopeCtor", 0x00483C80UL, "56 8B F1 E8 C8 F6 FF FF 0F 57 C0 C7 06 54 9C 6F 00"}, // XItemPhysics_Rope ctor: RopeBase ctor 0x483350, vtable 0x6F9C54
    {"PH_RopeAccZero", 0x004834E2UL, "0F 57 C0 89 9E 4C 02 00 00 89 9E 40 02 00 00 89 9E 48 02 00 00 F3 0F 11 86 B8 02 00 00"}, // RopeBase ctor: +0x2B8 (1/30 accumulator, unused by Rope) = 0.0 -> our step accumulator
    {"PH_RopeVt0Stub", 0x00492110UL, "B0 01 C3"}, // Rope vt[0] = stub (the RopeBase 1/30 accumulator 0x483C10 is not used)
    {"D_RopeVt0", 0x006F9C54UL, "10 21 49 00"}, // XItemPhysics_Rope vtable slot 0 = 0x492110 (stub)
    {"D_RopeVt25", 0x006F9CB8UL, "10 26 48 00"}, // XItemPhysics_Rope vtable slot 25 = 0x482610
    {"PH_ExtDecay", 0x004C03A4UL, "F3 0F 10 41 10 F3 0F 10 51 14 F3 0F 10 59 18 F3 0F 10 61 1C 0F 5A C8 F2 0F 10 05 A8 5C 6F 00 0F 5A D2 0F 5A DB"}, // XExtMoveMode_Active[12]: no ext push -> vel *= [0x6F5CA8] (0.9) per tick, disp32 at 0x4C03BF
    {"PH_ExtSteer", 0x004C0313UL, "F2 0F 10 05 F8 26 6F 00 F2 0F 59 E0"}, // ExtMove steer vel += (ext-vel)*0.1 (left stock: redirecting it would halve one-shot impulses)
    {"PH_ExtDisp", 0x004C0402UL, "F3 0F 10 05 B0 C2 90 00 F3 0F 10 0D 9C C2 90 00"}, // ExtMove displacement = vel*T*dt (dt-correct)
    {"D_ExtActiveVt12", 0x006FCB4CUL, "30 02 4C 00"}, // XExtMoveMode_Active vtable slot 12 = 0x4C0230
    {"D_ExtDecayK", 0x006F5CA8UL, "00 00 00 C0 CC CC EC 3F"}, // double 0.8999999761581421 (0.9f), shared constant: never written
    {"PH_RotSpin", 0x0044F3CDUL, "F3 0F 10 85 C4 06 00 00 0F 5A D8 0F 5A C0 0F 5A D2 F2 0F 5C D3 F2 0F 59 15 08 27 6F 00 F2 0F 58 D0 66 0F 5A C2 F3 0F 11 85 C4 06 00 00"}, // XItemHandler_Rotator[3]: spin +0x6C4 += (target-spin)*[0x6F2708] (0.5) per tick, disp32 at 0x44F3E6
    {"PH_RotCoast", 0x0044F4F0UL, "F3 0F 10 85 C4 06 00 00 F2 0F 10 15 E0 80 6F 00 0F 57 C9 0F 5A C0 F2 0F 59 05 60 83 6F 00 66 0F 5A C0 F3 0F 11 85 C4 06 00 00"}, // XItemHandler_Rotator[3]: released spin +0x6C4 *= [0x6F8360] (0.98) per tick, disp32 at 0x44F50A
    {"D_RotatorVt3", 0x006F7878UL, "80 EF 44 00"}, // XItemHandler_Rotator vtable slot 3 = 0x44EF80
    {"D_RotCoastK", 0x006F8360UL, "00 00 00 00 29 5C EF 3F"}, // double 0.9800000190734863 (0.98f), shared constant: never written
    {"PH_ClothVerletA", 0x006409F9UL, "55 8B EC 83 EC 44 D9 EE D9 59 0C D9 41 20 D9 45 08 D9 C0 DE CA D9 C9 D9 5D BC"}, // cloth particle integrator 0x6409F9(h): A*h (should be A*h^2); site 0x640A07 fld [ebp+8]; fld st0
    {"PH_ClothVerletB", 0x00640A27UL, "D8 49 2C D9 5D C8 D9 41 30 D9 E8 DE E1 D9 5D 08 D9 45 08 D9 5D FC"}, // cloth integrator: (1-d) per call; site 0x640A2D fld [ecx+0x30]; fld1; fsubrp (x87 stack empty)
    {"PH_ClothCall", 0x00641601UL, "DD D8 51 D9 45 74 D9 1C 24 E8 EA F3 FF FF D9 EE"}, // EXCloth update: x87 stack popped before call 0x6409F9(h) (h >= 0 branch)
    {"PH_ClothH", 0x00641BF6UL, "D9 87 D4 00 00 00 8B B7 B0 00 00 00 D8 0D A4 C2 90 00"}, // EXPCloth[0]: h = [+0xD4] * 60/rate
    {"PH_RBDampLin", 0x00669A61UL, "D9 E8 B8 00 01 00 00 85 46 58 74 32 D9 86 28 01 00 00"}, // EX6DRigidBody[21] 0x669838: eax = 0x100 (re-tested at 0x669EC0), body +0x58 & 0x100 = dt branch (never set)
    {"PH_RBDampLinSite", 0x00669A9DUL, "EB 08 DD D8 D9 86 28 01 00 00 D9 5D 08 D9 86 1C 01 00 00"}, // raw linear damping: fstp st0; fld [esi+0x128] (site 0x669A9F) -> [ebp+8]
    {"PH_RBDampAng", 0x00669EC0UL, "85 46 58 74 37 D9 86 D8 01 00 00 A1 80 C2 90 00"}, // EX6DRigidBody[21]: angular dt branch test (eax = 0x100 still)
    {"PH_RBDampAngSite", 0x00669EFAUL, "EB 06 D9 86 D8 01 00 00 D9 5D 08 D9 86 68 01 00 00"}, // raw angular damping: fld [esi+0x1D8] (site 0x669EFC) -> [ebp+8]
    {"D_RBVt21", 0x008A9318UL, "38 98 66 00"}, // EX6DRigidBody vtable slot 21 = 0x669838
    {"PH_CamEaseClamp", 0x005311A6UL, "F3 0F 10 0D B8 C2 90 00 F3 0F 10 05 58 27 6F 00 0F 2F C8 73 10 F3 0F 10 05 A0 26 6F 00 0F 2F C1 73 03 0F 28 C1 8D AE 98 04 00 00 8B CD F3 0F 11 86 34 19 00 00 E8 E0 5D F8 FF"}, // camera handler update: cam+0x1934 = clamp([0x90C2B8], [0x6F26A0] 1.0, [0x6F2758] 2.0); site 0x5311A6..0x5311CB
    {"PH_TimeDerived", 0x0060AFF7UL, "D9 05 A4 C2 90 00 D9 C1 DE C9 D9 1D B8 C2 90 00"}, // [0x90C2B8] = timescale [0x90C2B0] * 60/rate [0x90C2A4]
    {"PH_TimescaleSet", 0x0060B1E1UL, "D9 44 24 04 D9 1D B0 C2 90 00 E9 EF FD FF FF"}, // SetTimescale: [0x90C2B0] = arg, then the derived globals 0x60AFDF
    // v1.4 (proxy v9.3b) Level logic key sites + Experimental actions engine paths
    {"LL_MapHashSet", 0x00467CBFUL, "8B 44 24 30 85 C0 74 05 A3 C4 C8 8F 00"}, // XGameWnd::ChangeLevel: [0x8FC8C4] = new map file hash (level-logic table key)
    {"LL_MapHashInit", 0x00468DF3UL, "A3 C4 C8 8F 00 C6 44 24 54 02"}, // init: [0x8FC8C4] = map file hash
    {"LL_TrigIdxInit", 0x0042361AUL, "66 89 86 E4 00 00 00 66 89 8E 34 01 00 00"}, // XTrigger::Init: +0xE4 = map slot word, +0x134 = EDB record index
    {"X_InstWeapSeq", 0x00412705UL, "8B AF 10 05 00 00 8B CD E8 AE 48 0A 00 3D 4C 00 00 61 74 31 6A 01 8D 8F C0 04 00 00 E8 1A F7 FF FF 85 C0 74 08 C6 40 04 01 C6 40 05 01 6A 01 8B CF E8 25 D8 12 00 8B 55 00 8B 42 20 68 4C 00 00 61 8B CD FF D0"}, // instant weaponise: mode != 4C -> GetXfTask(1) want = is = 1, SetWeaponised(1), ctrl vt[8](0x6100004C)
    // v1.6 (proxy v9.4 impl-2, msg 0x79 fix): the Respawn job despawns with 0x21, not 0x79 (0x79 sets no disable bit, so the
    // same frame's wake vt[6] spawns a fresh body at once); F_MO_case79 removed (code unique in
    // .text).
    {"F_MO_case21", 0x0042FD01UL, "8B 86 E8 00 00 00 83 8E 0C 01 00 00 01 85 C0 74 0E B9 10 00 00 00 84 48 10 75 04 66 09 48 10 8A 86 10 01 00 00 F6 D0 0F BE C0 83 E0 01 5F 03 C0 5E 83 C8 01 5D C2 04 00"}, // MO msg 0x21: gf |= 1 (after the every-id clear 0x42FCD3: stays disabled), body -> item+0x10 |= 0x10 (deferred delete), return 1 awake / 3
    {"D_MOJumpIdx21", 0x0042FF90UL, "00 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 05 01 02"}, // MO msg index table 0x42FF90 ids 0x00..0x22: 0x00 -> case 0, 0x21 -> case 1 (0x42FD01), 0x22 -> case 2
    {"SP_GfClear", 0x0042FCCCUL, "3D 1D 01 00 00 74 06 21 8E 0C 01 00 00 3D 9D 00 00 00"}, // MO msg: every id except 0x11D/0x11E clears gf bit0 (0xBB / 0x75 re-enable after 0x21)
    {"SP_WakeGf", 0x0042E970UL, "56 8B F1 F6 86 0C 01 00 00 01 74 07 B8 03 00 00 00 5E C3 F3 0F 10 05 6C 25 91 00"}, // MO vt[6] wake: gf bit0 -> 3 (a 0x21-despawned trigger stays asleep)
    {"F_MO_caseBB", 0x0042FEB7UL, "68 00 10 00 00 8B CE E8 5D 0D FF FF 68 00 08 00 00 8B CE E8 51 0D FF FF EB 73"}, // MO msg 0xBB: ClearStateBits(0x1000), ClearStateBits(0x800) (allow a respawn)
    {"E_SpawnCharacter", 0x0042D9C0UL, "83 EC 10 0F 57 C0 56 8B F1 8B 06 F3 0F 10 8E B8 00 00 00 8B 50 44 56 F3 0F 11 44 24 08 F3 0F 11 4C 24 0C F3 0F 11 44 24 10 F3 0F 11 44 24 14 FF D2 50 8B 06 8B 50 48 8B CE FF D2 50 8D 44 24 10 50 8D 8E A4 00 00 00 51 E8 33 79 10 00 89 86 E8 00 00 00"}, // MO vt[16] SpawnCharacter: CreateCharacterItem(t+0xA4, yaw, vt[18] charId, vt[17] ctrl rec, t) -> +0xE8
    {"E_HumanSkinGet", 0x0042E6C0UL, "8B 41 2C 8B C8 81 E1 00 00 FF FF 81 F9 00 00 C0 01 75 07 0F B7 D0 85 D2 75 02 33 C0 C3"}, // MO_Human d8 skin override getter: (d8 & 0xFFFF0000) == 0x01C00000 && low16 != 0, else 0
    {"E_HumanSkinLoad", 0x005685E2UL, "53 55 6A 00 8B CF E8 D3 60 EC FF 8B 0D BC C8 8F 00 50 E8 C7 D7 0B 00 8B D8 85 DB 8D AE 9C 06 00 00"}, // Human handler vt[2]: GetFile(0x42E6C0()) -> h+0x69C (skin override at spawn)
    {"E_BlenderLiquidScan", 0x0053FFB0UL, "81 BE 04 01 00 00 92 00 00 1F 8B 48 5C 75 2C 8B 46 24 2D 00 00 00 7D 74 18 83 E8 01 74 0C 83 E8 01 75 18 B9 BC 00 20 42 EB 11 B9 BD 00 20 42 EB 0A B9 BB 00 20 42 EB 03 8B 48 58"}, // SetWeaponised: subtype 0x1F000092 d6 7D000000/1/2 -> scan 0x422000BB/BD/BC (liquid list)
    {"E_BerserkCtrlInit", 0x00551D4EUL, "8B 80 4C 01 00 00 3B C3 74 12 38 98 65 01 00 00 74 0A F3 0F 10 05 68 2D 6F 00 EB 03 0F 57 C0 88 9E F8 00 00 00 F3 0F 11 86 F4 00 00 00"}, // Berserk ctrl init: trig+0x165 -> ctrl+0xF4 = [0x6F2D68] ally delay, ctrl+0xF8 = 0
    {"E_BerserkAllyTimer", 0x00551D90UL, "0F 57 C9 56 8B F1 F3 0F 10 86 F4 00 00 00 0F 2F C1 76 50 F3 0F 10 15 B0 C2 90 00 F3 0F 10 1D 9C C2 90 00 0F 5A C0 0F 5A D2 0F 5A DB F2 0F 59 D3 F2 0F 5C C2 66 0F 5A C0 0F 2F C8 F3 0F 11 86 F4 00 00 00 72 1E 8B 4E 18 8B 91 1C 05 00 00 D9 42 38 8B 06 8B 80 AC 00 00 00 51 D9 1C 24 6A 01 8B CE FF D0"}, // Berserk ctrl update: ctrl+0xF4 -= T*dt; <= 0 -> vt[43](1, row+0x38) SetAllied
    {"E_BerserkDropMask", 0x0042ECD0UL, "80 B9 64 01 00 00 00 74 06 B8 40 80 00 00 C3 8B 41 40 A9 00 80 00 00 75 05 B8 07 00 00 00 C3"}, // MO_Berserk vt[20]: trig+0x164 -> drop mask 0x8040, else d13 / 7
    {"D_MOJumpTab", 0x0042FF78UL, "39 FD 42 00 01 FD 42 00 52 FD 42 00 63 FD 42 00 A9 FD 42 00 44 FF 42 00"}, // MO msg jump table: 00 / 21 / 22 / 75 / 79 / default
    {"D_MOJumpTab2", 0x0043000CUL, "8D FE 42 00 B7 FE 42 00 D1 FE 42 00 10 FF 42 00 23 FF 42 00 44 FF 42 00"}, // MO msg jump table 2 (id - 0xB5): B5 / BB / 118 / 122 / 123 / default
    {"D_HumanVt1", 0x006F3790UL, "A0 F8 42 00"}, // MO_Human vtable 0x6F378C slot 1 = 0x42F8A0 (preloads the d8 skin)
    {"D_BerserkAllyDelay", 0x006F2D68UL, "33 33 33 3F"}, // float 0.7: Berserk ally delay (s)
    {"D_MOJumpIdx", 0x00430005UL, "03 05 05 05 04"}, // MO msg index table 0x42FF90: 0x75 -> case 3, 0x79 -> case 4
    {"D_MOJumpIdxBB", 0x0043002AUL, "01"}, // MO msg index table 2 0x430024: 0xBB -> case 1 (0x42FEB7)
    // v1.4 (proxy v9.3b part 1) stun fix after the user test (engine-equivalent Stun / Unstun):
    // damage/flash stun path, class reactions, awareness blind, Security stun mode 75 + op 0x85 setter
    // (code sigs unique in .text)
    {"E_DmgStunCall", 0x005B2875UL, "6A 01 8B CE E8 82 D3 E7 FF 85 C0 74 0B F3 0F 10 44 24 24 F3 0F 11 40 04 8B 16 53 50 8B 42 54 8B CE FF D0"}, // OnDamage stun: t = 0x42FC00(ctrl,1); t+4 = dur; ctrl vt[21](t, srcH ebx) (NULL task passed through)
    {"E_DmgSrcH", 0x005B2496UL, "E8 65 05 EC FF 83 C4 04 85 C0 0F 84 6D 0B 00 00 8B 80 44 01 00 00 85 C0 89 44 24 18 0F 84 5B 0B 00 00"}, // OnDamage: source handler = [0x472A00(info+4)]+0x144, never NULL past here
    {"E_StunnedEnterCopy", 0x004D5440UL, "8B 15 30 56 91 00 8B 04 91 85 C0 74 08 D9 40 04 D9 5E 10"}, // Stunned fn 31 enter: copies task +4 into its own timer once
    {"E_IronVt21", 0x0056B140UL, "83 EC 18 56 57 8B 7C 24 28 8B 07 8B 10 8B F1 8B CF FF D2 3D 84 48 71 00 74 3D 8B 00 85 C0 75 F3 8B CF E8 99 B4 EB FF F3 0F 10 80 CC 00 00 00 0F 5A C0 F2 0F 58 05 D0 29 6F 00"}, // Iron ctrl vt[21]: src->vt[0]() class walk (taser 0x714884), else t+0x10 = [src+4]+0xCC + pi: DEREFS src
    {"E_SpkWallVt21", 0x0057BF50UL, "53 56 57 8B F9 33 DB 33 F6 39 5F 48 7E 24 8B FF 8B 47 4C 8B 0C B0 8B 11 8B 02 FF D0 3D B0 75 71 00 75 07 85 DB 74 18 83 EB 01 83 C6 01 3B 77 48 7C DE 33 C9 E8 57 EE 02 00"}, // SpeakerWall ctrl vt[21]: walks [ctrl+0x4C][0..[ctrl+0x48]) for Steer_FollowPath 0x7175B0; none -> call 0x5AADE0 with ECX = 0
    {"E_DishVt21", 0x00575C00UL, "8B 44 24 04 D9 40 04 51 D9 1C 24 E8 F0 FD FF FF C2 08 00"}, // SatelliteDish ctrl vt[21]: 0x575A00(ctrl, t+4) linked OB_Shield drop
    {"D_BaseCtrlVt21", 0x00717990UL, "70 81 4E 00"}, // base ctrl vtable slot 21 = 0x4E8170 (ret 8)
    {"D_IronVt21", 0x0070FB30UL, "40 B1 56 00"}, // Iron ctrl vtable slot 21 = 0x56B140
    {"D_DishVt21", 0x00710C88UL, "00 5C 57 00"}, // SatelliteDish ctrl vtable slot 21 = 0x575C00
    {"D_SpkWallVt21", 0x00711A78UL, "50 BF 57 00"}, // SpeakerWall ctrl vtable slot 21 = 0x57BF50
    {"D_FollowPathGetter", 0x005ACDF0UL, "B8 B0 75 71 00 C3"}, // Steer_FollowPath vt[0] class-info getter (0x7175B0)
    {"E_FlashBlind", 0x005B1D25UL, "8B 4F 18 F3 0F 5A 44 24 2C F2 0F 10 0D 70 3B 6F 00 8B 01 8B 90 FC 00 00 00 F2 0F 5E C8 66 0F 5A C1 F3 0F 11 44 24 14 FF D2 F3 0F 10 44 24 14 8B 7F 18 F3 0F 11 40 0C 8B 87 EC 04 00 00 8B 0D 30 56 91 00 83 3C 88 00"}, // flash path: aw = h vt[63](); aw+0xC = 5.0/d (blind), before the stun-task check
    {"E_SenseGate", 0x005398B0UL, "8B 51 28 F3 0F 10 4A 10 0F 57 C0 0F 2F C8 76 11 0F B6 41 04 83 E8 02 74 05 83 E8 02 75 03 32 C0 C3 F3 0F 10 4A 0C 0F 2F C8 76 0D 8A 41 04 3C 01 74 EC 2C 03 3C 03 76 E6"}, // sense gate: aw+0x10 blocks types 2/4, aw+0xC blocks types 1 and 3..6
    {"E_AwCountdown", 0x0053A0F6UL, "F3 0F 10 4E 0C 0F 5A C9 0F 5A D2 0F 5A DB F2 0F 59 D3 F2 0F 5C CA 0F 57 D2 66 0F 5A C9 F3 0F 11 4C 24 10 F3 0F 5A C9 66 0F 2F D1 F3 0F 11 44 24 0C 5D 8D 44 24 08 73 04 8D 44 24 0C D9 00 F3 0F 10 4E 10 D9 5E 0C"}, // awareness update: aw+0xC = max(aw+0xC - dt*scale, 0)
    {"E_AwVt63", 0x00538E40UL, "8D 81 48 06 00 00 C3"}, // enemy handler vt[63] = lea eax,[ecx+0x648] (awareness)
    {"D_AwVt", 0x0070BEECUL, "D0 AB 53 00 70 B2 53 00 F0 AD 53 00 B0 9F 53 00"}, // awareness vtable: slot 3 = update 0x539FB0
    {"E_AwEnable", 0x00539D70UL, "56 57 8B F9 33 F6 39 77 3C 7E 20 53 8B 5C 24 10 8B 47 40 8B 0C B0 85 C9 74 08 8B 11 8B 42 10 53 FF D0"}, // senses on/off: list aw+0x3C count / aw+0x40 array
    {"E_PlayerItemWrite", 0x0043F702UL, "8B 8E E8 00 00 00 89 0D A4 2A 91 00"}, // [0x912AA4] = item of the controlled character
    {"E_SetAlliedUnstun", 0x005B1E7CUL, "85 C0 74 29 57 8B CE E8 18 E1 FF FF 8B 48 2C 8B 15 30 56 91 00 8D 3C 91 8B 0F 85 C9 74 0E"}, // SetAllied(1) deletes the stun task
    {"E_HumanKoEnter", 0x0056A2A7UL, "E8 D4 56 EC FF 85 C0 74 0D F3 0F 10 05 B8 26 6F 00 F3 0F 11 40 04 5E C2 04"}, // Human/SWAT 31 enter: stun task +4 = FLT_MAX (knock-out)
    {"E_AirConRestun", 0x0054A599UL, "E8 72 FC F6 FF EB 02 33 C0 C7 44 24 1C FF FF FF FF 89 06 8B 36 85 F6 74 0D F3 0F 10 05 B8 26 6F 00 F3 0F 11 46 04"}, // AirCon 31 update: re-creates a FLT_MAX stun task every update
    {"E_DishMsg11", 0x00431A40UL, "8B B0 10 05 00 00 85 F6 74 67 8B CE E8 4F E5 17 00 8B C8 E8 E8 B1 FD FF 8B CE E8 B1 32 14 00 B8 03 00 00 00 5E C2 04 00"}, // MO_SatelliteDish msg 0x11: Unstun 0x40CC40 + shield up 0x574D10 (the class end-stun)
    {"E_DishShieldDrop", 0x00575A5DUL, "39 78 2C 74 0E F3 0F 10 05 B8 26 6F 00"}, // 0x575A00: dish trig+0x2C != 0 -> drop time FLT_MAX (no limit)
    {"E_DishShieldOthers", 0x00575ACEUL, "50 E8 CC FB FF FF 84 C0 75 05 83 44 24 10 01"}, // 0x575A00: counts other linked dishes still up (0x5756A0); any up -> no drop
    {"E_SecStunEnter", 0x005796B8UL, "D9 9E 00 01 00 00 8B 8E 04 01 00 00"}, // Security 75 enter: ctrl+0x100 = trigger vt[21]()
    {"E_SecSensesOff", 0x00579704UL, "8B 4E 18 8B 11 8B 82 FC 00 00 00 83 C4 08 6A 00 FF D0 8B C8 E8 53 06 FC FF"}, // Security 75 enter: senses off 0x539D70(h vt[63](), 0)
    {"E_SecStunTask", 0x00579728UL, "6A 01 8B CE E8 6F 68 03 00 8B C8 E8 48 62 EB FF 85 C0 74 20 F3 0F 10 86 00 01 00 00 0F 5A C0 F2 0F 5C 05 30 A1 6F 00 66 0F 5A C0 F3 0F 11 40 04 C6 40 0D 01"}, // Security 75 enter: task +4 = ctrl+0x100 - 1.2, +0xD = 1
    {"E_SecStunUpd", 0x00576F00UL, "F3 0F 10 0D B0 C2 90 00 F3 0F 10 15 9C C2 90 00 F3 0F 10 81 00 01 00 00"}, // Security 75 update: ctrl+0x100 -= [0x90C2B0]*[0x90C29C]
    {"E_SecStunUpdGate", 0x00576F3DUL, "80 B9 09 01 00 00 00 74 14 8B 01 8B 50 20 68 4C 00 00 61"}, // Security 75 update: timer <= 0 and power ctrl+0x109 != 0 -> vt[8](4C)
    {"E_SecStunExit", 0x00576F60UL, "56 8B F1 8B 4E 18 E8 95 F6 EA FF 83 B8 4C 01 00 00 00 74 1C 8B 4E 18 E8 84 F6 EA FF 8B 80 4C 01 00 00 68 1A 01 08 41"}, // Security 75 exit: broadcasts 0x4108011A
    {"E_SecSetPower", 0x00576EB0UL, "80 7C 24 04 00 75 16 8B 01 8B 50 20 68 75 00 00 61 C6 81 09 01 00 00 00 FF D2 C2 08 00 F3 0F 10 44 24 08 C6 81 09 01 00 00 01 F3 0F 11 81 00 01 00 00 C2 08 00"}, // Security ctrl vt[61] (gamescript op 0x85): (0) power off + vt[8](75); (1, secs) power on, timer = secs; ret 8
    {"E_SecSensesOn", 0x00576FA0UL, "56 8B F1 8B 8E 04 01 00 00 8B 01 8B 90 E4 00 00 00 6A 00 6A 00 FF D2 0F 57 C0 8B 4E 18 F3 0F 11 86 F8 00 00 00"}, // Security 4C enter: cone vt[57](0,0), +0xF8 = 0, senses on
    {"E_SecMoochGate", 0x00578BF0UL, "3B C2 74 08 85 C9 74 3A 3B CA 75 36 8B 4E 18 80 B9 95 06 00 00 00 74 2A"}, // Security OnDamage (ctrl vt[10] 0x578BD0): Mooch source, h+0x695 != 0
    {"E_SecMoochDurGate", 0x00578C08UL, "E8 F3 D9 EA FF 8B 88 4C 01 00 00 8B 01 8B 50 54 FF D2 D9 EE D9 C9 DF F1 DD D8 76 0E 8B 06 8B 50 20 68 75 00 00 61 8B CE FF D2"}, // Security OnDamage: trigger vt[21]() > 0 (jbe 0x578C22) -> vt[8](0x61000075) (Mooch hit)
    {"E_TurretStunUpd", 0x0057A640UL, "56 8B F1 E8 58 59 03 00 8B 40 2C 8B 0D 90 56 91 00 83 3C 88 00 75 1E 6A 01 8B CE E8 40 59 03 00 8B C8 E8 89 3F F4 FF C7 40 20 01 00 00 00 C7 40 1C 2F 07 00 09 81 BE 0C 01 00 00 09 00 51 46 75 0D"}, // SecurityTurret 75 update: anim task, then 0x576F00
    {"E_TrigDurCam", 0x0041EA00UL, "D9 41 44 C3 CC CC CC CC"}, // MO_SecurityCamera trigger vt[21]: fld [ecx+0x44] (d14)
    {"E_TrigDurTurret", 0x0042F720UL, "56 8B F1 8B 06 8B 50 08 57 FF D2 8B F8 8B 8F 44 01 00 00 85 C9 74 16 8B 01 8B 10 FF D2 8D 49 00 3D 9C 12 71 00 74 0C 8B 00 85 C0 75 F3 D9 46 44"}, // MO_SecurityTurret trigger vt[21]: turret handler ? row+0x30 : d14
    {"E_SetModeSame", 0x004B711BUL, "80 7C 24 18 00 75 04 3B F9 74 24"}, // SetMode: same id without force returns without re-entering
    {"D_Lead12", 0x006FA130UL, "00 00 00 40 33 33 F3 3F"}, // double 1.2 (Security stun pose lead)
    {"D_SecCamVt61", 0x00710F88UL, "B0 6E 57 00"}, // SecurityCamera ctrl vtable slot 61 = 0x576EB0
    {"D_SecDevVt61", 0x00711228UL, "B0 6E 57 00"}, // SecurityDevice ctrl vtable slot 61 = 0x576EB0
    {"D_SecTurVt61", 0x007113B8UL, "B0 6E 57 00"}, // SecurityTurret ctrl vtable slot 61 = 0x576EB0
    {"SW_LLMsg10", 0x00444941UL, "0F B7 C7 85 C0 0F 84 BC 00 00 00 83 F8 10 0F 84 A4 00 00 00"}, // TR_LoadLevel vt[7] 0x444930: low16 == 0x10 -> DoLoad 0x4428B0 (after base 0x421670)
    {"SW_LLMsg10Call", 0x004449F9UL, "8B CE E8 B0 DE FF FF 5F 5E 83 C4 20 C2 04 00"}, // TR_LoadLevel vt[7]: call DoLoad, returns its result (1 -> SendMessage Deactivate)
    {"D_LoadLevelVt7", 0x006F4C08UL, "30 49 44 00"}, // TR_LoadLevel vtable 0x6F4BEC slot 7 = 0x444930
    {"SW_DoLoadLife", 0x004428F3UL, "8B 56 18 C1 EA 0A F6 C2 01 74 30 81 4E 18 00 00 00 80 BB 01 00 00 00 09 9E 0C 01 00 00 83 3D 58 54 91 00 00"}, // DoLoad: d3 bit10 (0x400) -> d3 |= 0x80000000, game_flags |= 1, lives -= 1 (0 lives: 0x4772B0 path)
    {"SW_DoLoadSound", 0x00442983UL, "8B 15 C4 C8 8F 00 6A FF 52 E8 8F D0 04 00 8B F8 83 C4 08 85 FF 74 1C 8B 47 2C 50 B9 5C 1D 91 00 E8 48 29 01 00 8B 4F 2C 51 B9 5C 1D 91 00 E8 2A 29 01 00 85 ED 74 0E 8B 55 04 A1 84 27 91 00 89 90 A8 06 00 00"}, // DoLoad: leveld row of [0x8FC8C4] +0x2C sound pair 0x4552F0 / 0x4552E0, wnd+0x6A8 = map file
    {"SW_DoLoadReload", 0x00442A25UL, "8B 46 18 8B C8 C1 E9 04 F6 C1 01 75 76 8B D0 C1 EA 06 F6 C2 01 75 6C C1 E8 02 A8 01 74 29"}, // DoLoad: d3 bit4 / bit6 -> [0x8FC8C4] = -1 (load branch); bit2 -> same-map branch
    {"SW_DoLoadMapCmp", 0x00442A6CUL, "66 8B 86 E4 00 00 00 66 89 44 24 10 8B 4C 24 10 C1 F9 08 51 B9 A8 2A 91 00 E8 6A A3 1C 00 8B 40 1C 85 C0 74 21 8B 78 24 85 FF 74 1A 8B CE E8 71 DC FF FF 3B 47 04 75 0E 32 DB EB 0C"}, // DoLoad: same map iff 0x440710 (d1) == [[[0x60CDF4(env, slot)]+0x1C]+0x24]+4
    {"SW_DoLoadBanks", 0x00442AB4UL, "8B 56 18 C1 EA 03 F6 C2 01 74 28 8B 46 10 8B C8 81 E1 00 00 00 FF 81 F9 00 00 00 01 75 07 0F B7 D0 85 D2 75 02 33 C0 8B 0D 84 27 91 00 50 E8 19 4B 02 00"}, // DoLoad: d3 bit3 -> 0x467600 (sound banks of d1)
    {"SW_DoLoadRefill", 0x00442AE7UL, "8B 46 18 C1 E8 05 A8 01 74 13 8B 44 24 0C 85 C0 74 0B 8D 88 A0 05 00 00 E8 CC C4 0F 00 84 DB 0F 84 7A 01 00 00"}, // DoLoad: d3 bit5 -> health refill 0x53EFD0; bl == 0 -> same-map tail 0x442C86
    {"SW_DoLoadSameMap", 0x00442C86UL, "8B 76 14 56 6A FF E8 5F C0 FF FF 83 C4 08 85 C0 74 05 A3 D0 59 91 00 5F 5E B8 01 00 00 00 5B 83 C4 08 C3"}, // DoLoad same-map tail: [0x9159D0] = 0x43ECF0(-1, d2) if found; ret 1
    {"SW_MapSlotLookup", 0x0060CDF4UL, "80 7C 24 04 00 7E 11 0F BE 44 24 04 8B 49 14 C1 E0 04 8B 44 08 0C EB 0D 8B 49 28 85 C9 75 04 33 C0 EB 02 8B 01 C2 04 00"}, // 0x60CDF4 thiscall(env; char slot): slot > 0 ? [[env+0x14]+slot*16+0xC] : ([env+0x28] ? [[env+0x28]] : 0)
    {"SW_TrigTargetMap", 0x00440710UL, "8B 41 10 8B C8 81 E1 00 00 00 FF 81 F9 00 00 00 01 75 07 0F B7 D0 85 D2 75 02 33 C0 C3"}, // 0x440710: d1 if (d1 & 0xFF000000) == 0x01000000 and low16 != 0, else 0
    {"SW_EntranceMatch", 0x0043E980UL, "8B 44 24 04 81 B8 00 01 00 00 03 00 00 1E 53 8B 5C 24 0C 57 8B 7C 24 14 75 34 80 FB FF 74 17 66 8B 88 E4 00 00 00 66 89 4C 24 0C 8B 54 24 0C C1 FA 08 3A D3 75 18 39 78 0C 75 13 F6 80 0C 01 00 00 01 74 3C 83 A0 0C 01 00 00 FE 5F 5B C3"}, // 0x43E980(t, slot, e): family 0x1E000003 and d0 == e -> t (clears game_flags bit0); else children +0x8C
    {"SW_EntranceFind", 0x0043ECF0UL, "A1 6C 2B 91 00 85 C0 53 56 57 74 2F 8D 70 FC 85 F6 74 28 8B 7C 24 14 8B 5C 24 10 EB 03 8D 49 00 57 53 56 E8 68 FC FF FF 83 C4 0C 85 C0 75 0E 8B 76 08 85 F6 74 05 83 C6 FC 75 E5 33 C0 5F 5E 5B C3"}, // 0x43ECF0(slot, e): env list [0x912B6C] (t = node - 4, next [t+8]) pre-order
    {"SW_TpRespawnCall", 0x0046BD71UL, "33 DB 81 BE 00 01 00 00 03 00 00 1E 0F 95 C3 83 EB 01 23 DE 74 10 8B 53 10 C1 EA 02 F6 C2 01 C6 44 24 24 00 75 05 C6 44 24 24 01 8B 44 24 24 6A 00 50 56 8B CD E8 E5 91 0D 00"}, // TeleportTo: SetRespawnPoint 0x544F90(trig, !(PL && d1 bit2), commit 0) for GPig, always
    {"SW_TpScript", 0x0046BFA2UL, "8B 8E 98 00 00 00 85 C9 5F 5D 5B 74 1A 8B 96 08 01 00 00 C1 EA 1A F6 C2 01 74 0C 6A 01 68 12 01 00 00 E8 47 70 F9 FF"}, // TeleportTo: trig+0x98 and trig_flags bit26 -> RunScript(0x112 onteleporting, 1)
    {"SW_TpUpdateCall", 0x005A9BB5UL, "8B 46 04 8B 48 28 51 8B 0D 84 27 91 00 E8 69 20 EC FF 8B 56 04 C7 42 28 00 00 00 00 8B 4E 04 8B 01 8B 50 10 6A 00 6A 08 FF D2"}, // Teleporting update: TeleportTo([GFM+0x28]) (only caller), +0x28 = 0, SetMode(8)
    {"SW_RespawnCommitGate", 0x00545104UL, "80 BC 24 88 01 00 00 00 74 2D"}, // SetRespawnPoint: commit byte == 0 skips the checkpoint commit 0x4774F0
    // ---- v1.6 (proxy v9.4, the v9.3c.1 step) Level Select: dev rows, labels, buttons, pause
    //      (re-checked 2026-11-10: match + unique in .text) ----
    {"LD_PopulateGetRow", 0x005ECF00UL, "56 E8 EA 2A EA FF 33 D2 83 C4 04 3B C2 0F 84 98 00 00 00 8A 48 0C 84 C9"}, // A1 site: E8 at 0x5ECF01 -> GetRow; byte +0x0C filter
    {"LD_GetRow", 0x0048F9F0UL, "8B 0D 04 45 91 00 85 C9 75 03 33 C0 C3 8B 44 24 04 8B D0 C1 E2 04 03 D0 8D 04 91 C3"}, // cdecl GetRow(i) = [0x914504] + i*0x44
    {"LD_GetCount", 0x0048FA10UL, "A1 04 45 91 00 F7 D8 1B C0 23 05 08 45 91 00 C3"}, // count [0x914508] (0 if no table)
    {"LD_PopulateInsert", 0x005ECF61UL, "8B 4D 54 33 FF 33 C0 85 C9 7E 1B 8B 75 58 8A 54 24 28 83 C6 08 3A 16 72 03 8D 78 01 83 C0 01 83 C6 0C 3B C1 7C EF 6A 01 8D 4C 24 24 51 57 8B CB E8 2A FD FF FF"}, // stable upper-bound insert by order byte
    {"LD_PopulateCall_vt15", 0x005ED060UL, "56 8B F1 E8 18 FE FF FF 8B CE 5E E9 50 64 E1 FF"}, // menu open repopulates (live toggle)
    {"LD_PopulateCall_vt9", 0x005ED0A6UL, "68 3E 3B 00 43 55 8B CF E8 DD B8 FF FF 8B CF E8 C6 FD FF FF"}, // build populates once
    {"LD_Loader", 0x00490D10UL, "51 A1 04 45 91 00 85 C0 74 09 50 E8 5E 4B 17 00 83 C4 04 8B 0D BC C8 8F 00 56 57 6A 00 68 10 00 C1 01 C7 05"}, // msc_leveld loaded once into [0x914504]
    {"FS_GetFileInfo", 0x0064DD91UL, "56 57 8B F1 33 FF 39 7E 10 7E 33 8B 46 14 FF 74 24 0C 8B 0C B8 E8 4B FD FF FF 85 C0 74 1A F7 40 34 00 00 00 80 75 19 FF 30 68 48 1B 72 00 6A 02 E8 FA 56 DB FF 83 C4 0C 47 3B 7E 10 7C CD 33 C0 5F 5E C2 04 00"}, // EXFileSys::GetFileInfo(hash) thiscall ret 4, read-only
    {"FS_GetFileInfoList", 0x0064DAF6UL, "8B 51 28 83 FA 04 56 8B 71 2C 57 7E 44 83 79 30 01 75 3E 8D 4A FF 33 FF 8D 41 01 EB 19 3B C7 74"}, // per-list lookup (bsearch / linear)
    {"FS_SetSingleton", 0x0064D64DUL, "8B 44 24 04 A3 84 B6 99 00 B0 01 C3"}, // [0x99B684] = EXFileSys
    {"FS_PCLevelCheck", 0x00468E02UL, "A1 C4 C8 8F 00 8B 0D 84 B6 99 00 50 E8 7E 4F 1E 00 83 CF FF 3B C3 74 0C F7 05 C4 C8 8F 00 00 00 00 80 74 06 89 3D C4 C8 8F 00"}, // engine precedent: PCLevel validated with GetFileInfo
    {"LL_MapLoadFail", 0x0046A11BUL, "6A 01 51 8B 0D BC C8 8F 00 E8 97 BC 1B 00 3B C3 89 86 90 06 00 00 75 27 A1 C4 C8 8F 00 50 E8 F2 A3 1A 00 8B 0D C4 C8 8F 00 50 51 68 F8 91 6F 00 6A 03 E8 6E 93 F9 FF 83 C4 14 E8 74 91 18 00"}, // missing map file -> DebugBreak (why the filter is mandatory)
    {"LS_StartGame", 0x005EF460UL, "53 6A 01 E8 08 8B FF FF A1 FC 25 91 00 8B 0D 84 27 91 00 89 81 74 05 00 00 A1 F8 25 91 00 8B 15"}, // Level Select start (same reset as New Game)
    {"LD_PopulateName", 0x005ECF2FUL, "50 8D 44 24 20 88 4C 24 2C 50 8B CD 89 54 24 28 E8 DC ED FD FF 50"}, // A2 site: E8 at 0x5ECF3F -> NameBuilder 0x5CBD20 (ecx = menu, args out,row)
    {"LD_PopulateNameTmpDtor", 0x005ECF53UL, "8D 4C 24 1C C6 44 24 34 00 E8 4F 16 06 00"}, // populate destroys the builder's temp string
    {"LD_NameBuilder", 0x005CBD20UL, "83 EC 1C 8B 4C 24 24 8B 51 28 56 8D 44 24 08 50 52 C7 44 24 0C 00 00 00 00 E8 82 45 EC FF"}, // reads only row+0x28; thiscall(out,row) ret 8
    {"LD_NameBuilderOk", 0x005CBD4BUL, "8B 44 24 08 50 E8 D9 D8 06 00 8B C6 5E 83 C4 1C C2 08 00"}, // found: out = FromWide(text ptr)
    {"TX_Lookup", 0x004902C0UL, "8B 0D E8 44 91 00 85 C9 56 0F 84 B0 00 00 00 E8 BB 43 19 00"}, // cdecl (hash, out*) -> al
    {"TX_LookupNullOut", 0x00490303UL, "8B 4C 24 0C 85 C9 74 70 89 71 04"}, // out == NULL -> found, no write
    {"ST_FromWide", 0x0063962EUL, "56 57 8B 7C 24 0C 8B F1 83 26 00 85 FF 74 1B 6A 01 57 E8 6B 5C 06 00"}, // wstring ctor from const wchar_t* (thiscall ret 4, returns this)
    {"ST_FromWideRet", 0x0063964EUL, "57 FF 36 E8 71 5C 06 00 59 59 5F 8B C6 5E C2 04 00"}, // FromWide returns this, ret 4
    {"F_MainCreditsAdd", 0x005EEC1FUL, "6A 00 68 89 40 00 43 6A 0D 8B CE E8 D1 A2 FF FF 50 8B CF E8 59 5B FD FF 6A 00"}, // main site: E8 at 0x5EEC32 (existing stub)
    {"LS_MainOptionsBtn", 0x005EEC09UL, "68 1D 3B 00 43 6A 06 8B CE E8 E9 A2 FF FF"}, // existing proxy guard
    {"LP_PauseTitle", 0x005EFD13UL, "68 1F 3B 00 43 55 8B CE E8 70 8C FF FF"}, // Pause Menu builder title call
    {"LP_PauseSaveBtn", 0x005EFD84UL, "6A 00 68 5E 40 00 43 6A 11 8B CE E8 6C 91 FF FF"}, // Save Last Checkpoint create
    {"LP_PauseSaveAdd", 0x005EFDC6UL, "53 8B CF E8 C2 49 FD FF 6A 00 6A 10"}, // P1 site: E8 at 0x5EFDC9 -> AddToList
    {"F_CreateButton", 0x005E8F00UL, "56 6A 00 6A 10 8B F1 E8 9D C8 01 00"}, // thiscall(menu; id,text,0) ret 0xC; prologue intact
    {"F_AddToListPro", 0x005C4790UL, "56 57 8B F9 8B 47 2C 8D 77 20 83 C0 01 3B 46 04"}, // AddToList prologue intact (no MinHook)
    {"F_MenuListBuild", 0x005E8990UL, "6A FF 68 58 AD 6E 00 64 A1 00 00 00 00 50 83 EC 08"}, // 0x5E8990 prologue intact (no MinHook)
    {"F_EngineAllocPro", 0x006057A9UL, "6A 04 B8 B2 BE 6E 00 E8 9C 4F 0B 00"}, // engine new(size, 0) cdecl
    {"F_SetVisBinding", 0x005C36E0UL, "8B 44 24 04 89 41 08 C2 04 00"}, // widget+0x08 = visible binding
    {"F_BindInvoke", 0x005D7E90UL, "8B C1 8B 48 04 8B 40 08 FF E0"}, // binding vt[1]: ecx=[b+4]; jmp [b+8]
    {"D_BoolBindVt", 0x0071A3DCUL, "80 0F 5D 00 90 7E 5D 00"}, // bool fn binding vtable
    {"F_WidgetUpdBinding", 0x005C4618UL, "8B 4E 08 85 C9 BB 01 00 00 00 74 2C 8B 01 8B 50 04 FF D2 84 C0"}, // update calls visible binding each frame
    {"F_WidgetUpdHidden", 0x005C466CUL, "84 5E 04 0F 84 0E 01 00 00"}, // hidden: no child update/input
    {"F_LayoutSkipHidden", 0x005C2C70UL, "E8 BB 0C 00 00 F6 00 01 74 27"}, // stack layout skips hidden
    {"F_FocusSkipHidden", 0x005C42D3UL, "8B 47 04 A8 01 75 06 33 C0 5F C2 04 00"}, // focus skips hidden
    {"F_BtnPress", 0x005E7F70UL, "8B 0D 84 5A 91 00 E9 65 6D 00 00"}, // button cb -> request(id)
    {"F_MenuRequest", 0x005EECE0UL, "8B 44 24 04 83 F8 02 75 03 8B 41 48 89 41 4C C2 04 00"}, // id 2 = previous
    {"F_HudRegMenuMgr", 0x005CB142UL, "89 46 1C E8 16 FA FF FF"}, // [0x915A84] set before menus are built
    {"F_HudRegPause", 0x005CB366UL, "E8 A5 47 02 00"}, // Pause menu built once
    {"F_LoadHudOnce", 0x005A6B8FUL, "6A 00 6A 17 8B CE FF D2"}, // LoadHUD entered once
    {"LP_DiffBack", 0x005EF8E9UL, "68 C5 2F 00 43 6A 0F 8B CD E8 69 96 FF FF 8B 74 24 14 50 8B CE E8 8D 4E FD FF 8B C6"}, // P2 site: E8 at 0x5EF8FE -> AddToList(root; Back 0xF)
    {"LP_LsBack", 0x005ED1C8UL, "68 C5 2F 00 43 6A 02 8B CF E8 8A BD FF FF 50 8B CD E8 B2 75 FD FF"}, // LS Back = previous menu
    {"LP_OptBackFE", 0x005EFA81UL, "68 C5 2F 00 43 6A 0F 8B CE E8 D1 94 FF FF"}, // Options Back(0xF) (precedent)
    {"LP_OptBackFEPred", 0x005EFAA1UL, "C7 00 DC A3 71 00 89 70 04 C7 40 08 A0 80 5E 00"}, // {0x71A3DC, menu, 0x5E80A0}
    {"LP_OptBackPause", 0x005EFAC5UL, "68 C5 2F 00 43 6A 05 8B CE E8 8D 94 FF FF"}, // Options Back(5)
    {"LP_OptBackPausePred", 0x005EFAE5UL, "C7 00 DC A3 71 00 89 70 04 C7 40 08 C0 80 5E 00"}, // {0x71A3DC, menu, 0x5E80C0}
    {"F_CreateFooterBtn", 0x005E8F60UL, "6A FF 68 A1 AD 6E 00 64 A1 00 00 00 00 50 83 EC 08"}, // thiscall(menu; id,text) ret 8
    {"F_FooterBtnRet", 0x005E9137UL, "8B C7 8B 4C 24 18 64 89 0D 00 00 00 00 59 5F 5E 5B 83 C4 14 C2 08 00"}, // footer button returns the button (eax = edi), ret 8
    {"F_FlowIsFrontEnd", 0x005E80A0UL, "B9 A8 59 91 00 E8 16 EF EC FF 83 F8 10 0F 94 C0 C3"}, // flow == 0x10
    {"F_FlowNotFrontEnd", 0x005E80C0UL, "B9 A8 59 91 00 E8 F6 EE EC FF 83 F8 10 0F 95 C0 C3"}, // flow != 0x10
    {"LP_PauseExit", 0x005A7450UL, "8B 0D 84 27 91 00 6A 00 E8 C1 A4 07 00 6A 64 68 06 00 D0 2D"}, // P3 site: E8 at 0x5A7458 -> UnpauseWorld
    {"D_PauseFlowVtExit", 0x007171A4UL, "50 74 5A 00"}, // XGameFlowPause vt[5] Exit = 0x5A7450
    {"F_UnpauseWorld", 0x0062191EUL, "8B 89 B8 00 00 00 85 C9 74 05 E9 E7 C8 07 00 C2 04 00"}, // thiscall(wnd; bool) ret 4
    {"F_SetModeExitCall", 0x004B712EUL, "8B 11 8B 42 14 53 FF D0 8B 44 24 0C 89 46 20"}, // SetMode: cur->vt[5](newId)
    {"F_LsOnSelectFlag", 0x005EC959UL, "C6 05 F4 25 91 00 01 C7 44 24 04 12 00 00 00 E9 03 B6 FF FF"}, // only in-pause writer of 0x9125F4
    {"F_OpLsFlag", 0x0040B046UL, "38 05 F4 25 91 00"}, // script op 0xBE reads it
    {"F_LsStartSetMode", 0x005EF54CUL, "53 6A 0A B9 A8 59 91 00 E8 77 7B EC FF"}, // start -> SetMode(0xA) (Exit arg 0xA)
    {"F_LoadSetMode", 0x005F25C9UL, "6A 00 6A 0A B9 A8 59 91 00 E8 F9 4A EC FF"}, // Load -> SetMode(0xA)
    {"F_PauseUpdPending", 0x005A74D3UL, "8B 4E 04 83 79 2C FF 5E 74 0B"}, // pending level -> SetMode(0xB)
    {"F_ChangeLevelGfm", 0x005A6C00UL, "8B 44 24 04 8A 54 24 08 89 41 2C 8A 44 24 0C 88 51 31 88 41 30 C2 0C 00"}, // GFM ChangeLevel: +0x2C pending level, +0x31 / +0x30 flags (start path evidence)
    // ---- v9.5 spgen begin ----
    // Spawner (v9.5 spgen): engine calls, evidence sites and hard-block evidence of the spawner
    // (44 designed rows; skipped here, already in the table: SP_KeyOf, SP_WakeGf, SP_GfClear) + SP_DishRelink / SP_ShieldLinkRead (Duplicate hard block).
    // Same VA as an existing, shorter entry: SP_New = F_EngineAllocPro, SP_SpawnWeapRule = E_SpawnXorD4, SP_Case75Full = F_MO_case75 (longer evidence bytes).
    {"SP_MOClone", 0x0042EB30UL, "56 8B F1 E8 18 FD FF FF 85 C0 74 06 8B 4E 1C 89 48 1C 5E C3"}, // MO vt[15] clone wrapper thiscall(src) plain ret -> new XTrigger* (39 MO classes)
    {"SP_CloneCore", 0x0042E850UL, "53 55 8B E9 8B 95 04 01 00 00 8D 85 B4 00 00 00 50 8B 85 00 01 00 00 8D 8D A4 00 00 00 51 52 50"}, // clone core: CreateDynamicTrigger(src family/sub/pos/rot) + copies
    {"SP_CloneCopyD", 0x0042E8AFUL, "8D 75 0C 8D 7B 0C B9 10 00 00 00 F3 A5 8B B5 94 00 00 00 85 F6 74 2D 6A 00 6A 0C 89 B3 94"}, // clone copies data[16] (rep movsd, d3 included) + parent attach test
    {"SP_DishClone", 0x0042F680UL, "53 55 8B E9 E8 C7 F1 FF FF 8B D8 85 DB 74 5E 8B 45 1C 57 6A"}, // SatelliteDish vt[15]: clone then SetLinkPtr on its OB_Shield
    {"SP_SetPos", 0x004091A0UL, "8B 44 24 04 D9 00 D9 99 A4 00 00 00 D9 40 04 D9 99 A8 00 00 00 D9 40 08"}, // XTrigger SetPos thiscall(t; vec4*) ret 4 -> +0xA4
    {"SP_SetRot", 0x0040E9F0UL, "8B 44 24 04 D9 00 D9 99 B4 00 00 00 D9 40 04 D9 99 B8 00 00 00 D9 40 08"}, // XTrigger SetRot thiscall(t; vec4*) ret 4 -> +0xB4
    {"SP_New", 0x006057A9UL, "6A 04 B8 B2 BE 6E 00 E8 9C 4F 0B 00 E8 87 35 09"}, // operator new cdecl(size, 0) (child-list node, 0xC bytes)
    {"SP_ListAppend", 0x006147A6UL, "8B 44 24 04 8B 51 04 83 60 04 00 56 8B 74 24 0C 85 F6 89 10 75 02 8B F0"}, // XList append thiscall(list; node, obj) ret 8 (parent+0x8C)
    {"SP_ListRemove", 0x0061464FUL, "8B C1 8B 4C 24 04 3B 08 75 05 8B 51 04 89 10 3B 48 04 75 05"}, // XList remove thiscall(list; node) ret 4 (env list 0x912B6C, node = t+4)
    {"SP_RayCtor", 0x004B8220UL, "56 8B F1 57 C7 06 58 B9 6F 00 C7 86 B0 00 00 00"}, // RaycastInfo ctor thiscall(buf 0x140)
    {"SP_RayCast", 0x004B7F10UL, "8B 44 24 20 53 66 8B 5C 24 10 55 8B 6C 24 0C 56"}, // RaycastInfo Cast thiscall(buf; 8 args) ret 0x20
    {"SP_RayDtor", 0x004B81A0UL, "C7 01 58 B9 6F 00 51 B9 AC 55 91 00 E8 9F FE FF FF C3"}, // RaycastInfo dtor thiscall(buf), plain ret
    {"SP_ZoneLoaded", 0x0060D07AUL, "66 83 7C 24 04 FF 75 04 32 C0 EB 2A 8B 44 24 04 C1 F8 08 50 E8 61 FD FF FF 85 C0 74 EB 0F B6 4C 24 04 8B 80 30 01 00 00"}, // zone rec +0x6B check thiscall(env; WORD) ret 4 (MO wake 0x42EA4D)
    {"SP_CreateDynamic", 0x0042D8F0UL, "51 8B 44 24 0C 8B 4C 24 08 56 6A 00 50 51 E8 ED 5F FF FF 8B F0 83 C4 0C"}, // CreateDynamicTrigger cdecl(family, sub, pos, rot) (Experimental dynamic squad only)
    {"SP_SquadAttach", 0x0058BD2FUL, "81 8E 0C 01 00 00 00 80 00 00 6A 00 6A 0C 89 9E 94 00 00 00 E8 61 9A 07 00 83 C4 08 56 50 8D 8B 8C 00 00 00 E8 4E 8A 08 00 83 C6 04 56 B9 6C 2B 91 00 E8 E9"}, // engine squad attach of a dynamic MO (ZombieComputer fan): gf|=0x8000, +0x94, node, append, env remove
    {"SP_FanSpawn", 0x0058BCFBUL, "68 9E 00 00 1F E8 AB 1E EA FF 8B F0 83 C4 0C 85 F6"}, // push 0x1F00009E; call CreateMonsterTrigger; test (ZombieComputer)
    {"SP_GetSquadOwn", 0x0053FCC0UL, "56 8B F1 E8 38 69 EE FF 85 C0 74 33 8B CE E8 2D 69 EE FF 83"}, // 0x53FCC0 squad of the caller's own trigger (attach source)
    {"SP_WakeRange", 0x0042E983UL, "F3 0F 10 05 6C 25 91 00 F3 0F 10 9E A4 00 00 00 F3 0F 10 0D 70 25 91 00"}, // MO vt[6]: camera focus [0x91256C] vs t+0xA4
    {"SP_WakeZone", 0x0042EA26UL, "0F B7 86 E4 00 00 00 50 B9 A8 2A 91 00 E8 B4 E6 1D 00 84 C0 0F 84 E2 00 00 00 0F B7 8E E4 00 00 00 51 B9 A8 2A 91 00 E8 28 E6 1D 00 84 C0 0F 84 C8 00 00 00"}, // MO vt[6]: 0x60D0EC + 0x60D07A on word t+0xE4, then state 0x1000
    {"SP_WakeCutscene", 0x0042EA6CUL, "80 3D 50 1B 91 00 00 74 16 80 3D 52 1B 91 00 00 75 0D 80 3D 53 1B 91 00 00 0F 84 F1 FE FF FF"}, // MO vt[6]: [0x911B50] && ![0x911B52] && ![0x911B53] -> refuse
    {"SP_WakeSaved", 0x0042EA8BUL, "8B CE E8 EE FB FF FF 85 C0 74 1D 6A 00 8B CE E8 E1 FB FF FF 50 B9 5C 38 91 00 E8 16 82 04 00 83 F8 02 0F 84 C9 FE FF FF"}, // MO vt[6]: GetState(key) == 2 -> refuse
    {"SP_WakeTemplate", 0x0042EAC0UL, "8B 41 08 85 C0 74 16 8B 90 04 01 00 00 81 FA DE 00 00 1F 74 11 81 FA 9C 00 00 1F 74 11 8B 49 04 85 C9 75 DC EB 1B 8D 88 3C 01 00 00 EB 06"}, // MO vt[6]: child 0x1F0000DE (+0x13C) / 0x1F00009C (+0x164) -> template
    {"SP_SpawnWeapRule", 0x00430701UL, "8A 4B 60 84 C9 74 0A F6 46 1C 01 74 23 84 C9 75 06 F6 46 1C 01 75 19 83 F8 01 74 14 80 BF 95 06 00 00 00 75 0B 6A 00 8B"}, // spawn: weap = row+0x60 XOR d4 bit0, or stored 1, or 695
    {"SP_SpawnWeapXf", 0x00430731UL, "6A 01 8B CF E8 26 F8 10 00 6A 01 8D 8F C0 04 00 00 E8 F9 16 FE FF 85 C0 74 08 C6 40 05 01 C6 40 04 01"}, // weaponised spawn: SetWeaponised(1) + Xf want=is=1
    {"SP_UpdNoBody", 0x00430161UL, "83 BE E8 00 00 00 00 75 5E 68 18 5E 6F 00 6A 00 56 E8 49"}, // MO Update: no body -> latch 0x1000|0x800
    {"SP_UpdReapDyn", 0x004301A7UL, "8B 86 10 01 00 00 C1 E8 13 A8 01 74 0C 68 00 00 10 00 8B CE E8 30 0A FF FF"}, // MO Update: dynamic (0x80000) bodyless -> 0x100000 (reap)
    {"SP_UpdFreeze", 0x004302BEUL, "8B 86 0C 01 00 00 C1 E8 0E A8 01 0F 85 80 00 00 00 81 BE 04 01 00 00 E5 00 00 1F 75 5A 83 7E 24 01"}, // MO Update: gf bit14 freezes the body instead of the zone delete; Mouse d6 roam
    {"SP_UpdZoneDel", 0x00430335UL, "8B B6 E8 00 00 00 BF 01 00 00 00 83 C6 10 66 83 0E 10 8B C7 5F 5E 83 C4 28 C3"}, // MO Update: zone unloaded -> item+0x10 |= 0x10, sleep (no latch)
    {"SP_ChildGate", 0x004722A1UL, "F6 86 10 01 00 00 01 74 20 8B B6 8C 00 00 00 85 F6 74 16 8B 46 08 85 C0 8B 76 04 74 08 50"}, // UpdateTrigger: children only while the parent is awake
    {"SP_ReapLoop", 0x004730F3UL, "8B 46 08 85 C0 74 05 8D 78 FC EB 02 33 FF 56 8B CB E8 07 F1 FF FF 56 8B CB E8 AF A3 FF FF 85 FF 8B F7 75 DC 5F"}, // UpdateTriggers: UpdateTrigger then ReapTrigger for every env node
    {"SP_Reap", 0x0046D4C0UL, "53 57 8B 7C 24 0C 8B 87 8C 00 00 00 85 C0 8B D9 74 1A 56 8B 70 04 8B 40 08 85 C0 74 08 50 8B CB E8 DB"}, // ReapTrigger: children first, 0x100000 + no body -> unlink (parent list or env) + vt[0](1)
    {"SP_ReapParent", 0x0046D50AUL, "8B 87 94 00 00 00 85 C0 74 4C 8D 88 8C 00 00 00 8B 01 85 C0 74 27 39 78 08 74 1C 8B 40 04 85 C0 75 F4 89 87 94 00 00 00 8B 17 8B 02 6A 01 8B CF FF D0 5F 5B C2 04 00 50 E8 08 71 1A 00 C7 87"}, // ReapTrigger: unlink from parent+0x8C / env list
    {"SP_Case75Full", 0x0042FD63UL, "8B 96 10 01 00 00 C1 EA 0B F6 C2 01 0F 85 F5 01 00 00 83 BE E8 00 00 00 00 0F 85 E8 01 00 00 F6 86 10 01 00 00 01 0F 85 DB 01 00 00 8B 06 21 8E 0C 01 00 00 8B 50 40 8B CE FF D2 5F 5E B8 02 00 00 00 5D C2 04 00"}, // MO 0x75: guards 0x800 / body / awake, gf &= ~1, vt[16], return 2
    {"SP_CutsceneSpawn", 0x00418E30UL, "F3 0F 10 05 64 2D 6F 00 8B 4C 24 64 6A 75 55 F3 0F 11 83 F4 00 00 00 E8 14 7E 00 00"}, // engine precedent: OB_Cutscene sets +0xF4 = 1e6 and sends 0x75 to a placed actor
    {"SP_CtlClone", 0x004293F9UL, "57 8D 8E 3C 01 00 00 E8 1B F4 FF FF 8D 4C 24 08 8B F8 51 8B CF E8 8D FD FD FF F3 0F 10 05 98 59 6F 00 8D 96 B4 00 00 00 52 8B CF F3 0F 11 87 F4 00 00 00 E8 BF 55 FE FF 68 00 04 00 00 8B CF E8"}, // AI_SpawnController clone: pool 0x428820, SetPos, +0xF4 = [0x6F5998], SetRot, state 0x400
    {"SP_InitVt1", 0x0042385CUL, "8B 96 0C 01 00 00 C1 EA 0B F6 C2 01 5F 75 2B 39 9E A0 00 00 00 75 23 8B 06 8B 50 04 8B CE FF D2"}, // XTrigger::Init tail: vt[1] asset request unless gf 0x800 or +0xA0 set
    {"SP_CrashShaver", 0x00560850UL, "56 8B F1 8B 4E 18 68 BC 00 00 1F E8 10 F8 FD FF 8B C8 E8 D9 59 EC"}, // ElectricShaver: 0x540070 -> 0x426240 reads [NULL+0x1D8]
    {"SP_CrashIron", 0x0056B0B1UL, "8B F1 8B 4E 18 51 68 BF 00 00 1F E8 AF 4F FD FF 8B C8 E8 C8 E3 EB FF"}, // Iron: 0x540070 -> 0x429490 unchecked
    {"SP_CrashFreshener", 0x0054B708UL, "57 68 FC 00 00 1F E8 5D 49 FF FF F3 0F 10 44 24 30 F3 0F 10 88 A4 00"}, // AirFreshener: 0x540070 -> [eax+0xA4] unchecked
    {"SP_CrashZombie", 0x0058BA0EUL, "E8 7D 45 02 00 8B 80 4C 01 00 00 8B 80 94 00 00 00 81 B8 00 01 00 00 0E 00 00 1E 75 0C 81 B8 04 01"}, // ZombieComputer: [[item+0x14C]+0x94]+0x100 read without a parent check
    {"SP_GuardCPUFan", 0x0055B4A2UL, "68 A2 00 00 1F 89 45 00 F3 0F 11 46 38 E8 BC 4B FE FF 85 C0 0F 84 EF 03 00 00"}, // CPUFan ctrl init: 0x540070 NULL -> skip the whole squad block (inert, no crash)
    {"SP_DishRelink", 0x0042F6CCUL, "3B C5 74 0F 83 C6 01 83 FE 04 72 DC 5E 5F 5D 8B C3 5B C3 53 6A 00 8B CF E8 A7 15 FF FF 5E 8B C3 5F 5D"}, // SatelliteDish vt[15] 0x42F680: finds the OB_Shield link equal to the source dish and re-points it to the clone (call SetLinkPtr 0x420C90 at 0x42F6E4): Duplicate hard block
    {"SP_ShieldLinkRead", 0x0058EE8FUL, "33 FF 33 DB 33 F6 56 8B CD E8 E3 1D E9 FF 85 C0 74 42 81 B8 00 01 00 00 02 00 00 1E 75 36 8B 40"}, // shield builder 0x58EE50: GetLinkPtr(0..3) read at [+0x100] / [+0x18] without a lifetime check (0x58EE98..0x58EEAD): dangling after the clone is reaped
    // ---- v9.5 spgen end ----
    // ---- v9.5 vision begin ----
    {"V_HandlerCtorVision", 0x00538FBAUL, "8D 8E 68 05 00 00 C6 44 24 1C 03 89 BE 64 05 00 00 E8 A0 42 00"}, // XItemHandler_Character ctor 0x538F50: lea ecx,[esi+0x568]; call 0x53D270 (embedded XCharacterVision)
    {"V_Apply5B1060", 0x005B1060UL, "56 8B F1 8B 46 18 8B 8E C8 00 00 00 05 68 05 00 00 89 48 18 D9 86 CC 00 00 00 D9 58 24 F3 0F 10 86 D0 00 00 00 0F 5A C8 F2 0F 10 05 68 2C 6F 00 F2 0F 59 C8 F2 0F 5A C9 F3 0F 11 48 1C F3 0F 10 8E D4 00 00 00 0F 5A C9 F2 0F 59 C8 66 0F 5A C9 F3 0F 11 48 20 D9 86 D8 00 00 00 D9 58 30 F3 0F 10 8E DC 00 00 00 0F 5A C9 F2 0F 59 C8 66 0F 5A C9 F3 0F 11 48 28 F3 0F 10 8E E0 00 00 00 0F 5A C9 F2 0F 59 C8 66 0F 5A C1 F3 0F 11 40 2C"}, // ctrl -> handler struct copy (id, range, deg x pi/180, range2, deg2): the layout the Vision writes mirror
    {"V_DegToRad", 0x006F2C68UL, "00 00 00 A0 46 DF 91 3F"}, // double float(pi/180) used by 0x5B1060
    {"V_CanSeeHead", 0x0053D910UL, "81 EC 14 01 00 00 55 56 8B B4 24 20 01 00 00 85 F6 8B E9 0F 84 DF 00 00 00 8B 4D 04 85 C9 0F 84 D4 00 00 00 F3 0F 10 4D 24 0F 57 C0 0F 2E C8 9F F6 C4 44 7A 12 F3 0F 10 4D 30 0F 2E C8 9F F6 C4 44 0F 8B B1 00 00 00 80 3D 40 25 91 00 00 0F 85"}, // XCharacterVision::CanSee gates 1-2 (owner / target, range or range2 non-zero, [0x912540])
    {"V_CanSeeRange", 0x0053D964UL, "F3 0F 10 86 E8 00 00 00 F3 0F 10 89 E8 00 00 00 F3 0F 10 91 EC 00 00 00 F3 0F 10 99 F0 00 00 00 0F 5A C0 0F 5A C9 F2 0F 5C C1 66 0F 5A C8 F3 0F 10 86 EC 00 00 00 0F 5A C0 0F 5A D2 F2 0F 5C C2 F3 0F 10 96 F0 00 00 00 F3 0F 5A C9 66 0F 5A C0 F3 0F 5A C0 66 0F 28 E1 F2 0F 59 E1 0F 5A"}, // CanSee gate 3: 3D distance^2 between the item positions +0xE8..0xF0 <= range^2
    {"V_ConeHead", 0x0053D2C0UL, "51 F3 0F 10 44 24 10 0F 5A C8 F2 0F 10 05 D0 29 6F 00 66 0F 2F C8 56 72 74 F3 0F 10 4C 24 18 0F 5A C9 66 0F 2F C8 72 65 8B 44"}, // cone test 0x53D2C0: range / pitch >= pi -> sphere branch
    {"V_ConeWedge", 0x0053D34DUL, "8B 74 24 0C F3 0F 10 46 08 F3 0F 10 0E 0F 5A C0 66 0F 28 D0 F2 0F 59 D0 F3 0F 11 4C 24 04 0F 5A C9 66 0F 28 C1 F2 0F 59 C1 0F 57 C9 F2 0F 58 D0 F2 0F 5A C2 0F 2F C1 72 0C F3 0F 5A C0 F2 0F 51 C0 66 0F 5A C8 0F 5A C1 F3 0F 11 4C 24 0C F3 0F 10 4C 24 10 0F 5A C9 66 0F 2F"}, // cone test wedge branch: horizontal distance <= range, |atan2| <= yaw, elevation <= pitch
    {"V_OpA5", 0x0040A97AUL, "8B 88 44 01 00 00 F3 0F 2A 47 0C 8B 89 10 05 00 00 F3 0F 5A C0 F2 0F 5E 05 30 74 8B 00 F2 0F 5A C0 F3 0F 11 81 CC 00 00 00 8B 47 10 85 C0 7E 0C F3 0F 2A C0 F3 0F 11 81 D0 00 00 00 8B 7F 14 85 FF 7E 0C F3 0F 2A C7 F3 0F 11 81 D4 00 00 00 6A 01 E8 90 66 1A 00"}, // gamescript op 0xA5 side function: ctrl+0xCC = p1/100, +0xD0 / +0xD4 = p2 / p3 when > 0, then 0x5B1060(1)
    {"V_OpA6", 0x0040AA2AUL, "8B 88 44 01 00 00 F3 0F 2A 47 0C 8B 89 10 05 00 00 F3 0F 5A C0 F2 0F 5E 05 30 74 8B 00 F2 0F 5A C0 F3 0F 11 81 D8 00 00 00 8B 47 10 85 C0 7E 0C F3 0F 2A C0 F3 0F 11 81 DC 00 00 00 8B 7F 14 85 FF 7E 0C F3 0F 2A C7 F3 0F 11 81 E0 00 00 00 6A 01 E8 E0 65 1A 00"}, // gamescript op 0xA6 side function: secondary cone ctrl+0xD8 / +0xDC / +0xE0
    {"V_CtrlInitTable", 0x005B3370UL, "8B CE 89 9E B0 00 00 00 C7 86 BC 00 00 00 00 10 00 00 FF D0 D9 05 20 91 6F 00 F3 0F 7E 00 66 0F D6 86 C8 00 00 00 F3 0F 7E 40 08 66 0F D6 86 D0 00 00 00 F3 0F 7E 40 10 66 0F D6 86 D8 00 00 00 F3 0F 7E 40 18 66 0F D6 86 E0 00 00 00 8B 48 20 89 8E E8 00 00 00"}, // XController_Enemy Init 0x5B3130: copies the class table (vt[44]) into ctrl+0xC8..+0xE8
    // ---- v9.5 vision end ----
    // ---- v9.5 fix begin ----
    {"SP_TrigPreload", 0x0041F000UL, "80 7C 24 04 00 56 8B F1 74 2F 83 BE A0 00 00 00 00 75 57 8B 06 8B 50 04 FF D2 8B 86 A0 00 00 00 85 C0 74 46 83 78 0C 00 74 40 56 B9 A8 38 91 00 E8 8B A6 05 00 5E C2 04 00"}, // XTrigger preload thiscall(t; bool) ret 4: true = vt[1] request at +0xA0 unless set, then 0x4796C0(0x9138A8, t) when it has entries (the class spawn's Init-tail step)
    // ---- v9.5 fix end ----
};
static const int kGPigSigCount = (int)(sizeof(kGPigSigs) / sizeof(kGPigSigs[0]));
// gpig_core.cpp CheckSignatures() keeps results in g_sigOk[kGPigSigMax]: entries past it would never be checked
static const int kGPigSigMax = 512; // v9.3b: 341 entries (physics 276 + level logic / experimental 19 + review fix 4 + stun fix 42); v1.4.1: +11 noclip camera turn = 352; v1.5: +18 section warp = 370; v1.6: +62 Level Select = 432; v1.6 impl-2: +4 / -1 (msg 0x79 fix) = 435; v1.6 impl-3: +2 message tap = 437; v1.7 (proxy v9.5): +43 spawner + 10 vision + 1 spawner preload = 491
static_assert(sizeof(kGPigSigs) / sizeof(kGPigSigs[0]) <= kGPigSigMax, "raise kGPigSigMax");
