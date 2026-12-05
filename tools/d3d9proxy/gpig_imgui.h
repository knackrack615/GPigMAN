// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Single include point for Dear ImGui in GPigMAN code: same IMGUI_USER_CONFIG as the build wrappers.
#pragma once
#define IMGUI_USER_CONFIG "gpig_imconfig.h"
#include "imgui/imgui.h"
#include "imgui/backends/imgui_impl_dx9.h"
#include "imgui/backends/imgui_impl_win32.h"
#if !defined(IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS) || !defined(IMGUI_IMPL_WIN32_DISABLE_GAMEPAD) || !defined(IMGUI_DISABLE_FILE_FUNCTIONS)
#error "gpig_imconfig.h (review conditions) not applied"
#endif
