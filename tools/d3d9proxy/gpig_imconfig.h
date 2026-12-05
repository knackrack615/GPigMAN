// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN Dear ImGui user config (IMGUI_USER_CONFIG). Applies the conditions of the 2026-11-09
// supply-chain review of Dear ImGui v1.93.0 @ c1aaac65.
// The vendored imgui/ files are byte-identical to the reviewed release; every option lives here.
#pragma once

#define IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS      // no ShellExecuteW / shell32
#define IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS  // no imm32
#define IMGUI_IMPL_WIN32_DISABLE_GAMEPAD           // no LoadLibraryA("xinput*.dll")
#define IMGUI_DISABLE_FILE_FUNCTIONS               // no imgui.ini / log files, ever
#define IMGUI_DISABLE_DEMO_WINDOWS
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS

// Asserts go to the proxy log and latch the overlay off (no abort(), no __debugbreak()).
void GPig_ImAssert(const char* expr, const char* file, int line);
#define IM_ASSERT(_EXPR) ((_EXPR) ? (void)0 : GPig_ImAssert(#_EXPR, __FILE__, __LINE__))
#define IM_DEBUG_BREAK() ((void)0)
