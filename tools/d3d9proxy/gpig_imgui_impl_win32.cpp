// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// Build wrapper: compiles the vendored, unmodified imgui/backends/imgui_impl_win32.cpp with GPigMAN's config.
// Needs /I imgui on the command line (the backend includes "imgui.h").
#define IMGUI_USER_CONFIG "gpig_imconfig.h"
#include "imgui/backends/imgui_impl_win32.cpp"
