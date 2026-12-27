// ui_imgui.hpp - single place where the DNT UI components pull in Dear ImGui.
//
// The UI components only need the public imgui.h API.  They do NOT include any
// ImWindow header (only theme.cpp needs ImwWindowManager for the font-texture
// rebuild hook).  This keeps them cheap to compile and independent from
// ImWindow internals.
//
// Resolution order:
//   1. <imgui.h>                 when the build adds -I lib/ImWindow/Externals/imgui
//   2. ../../lib/ImWindow/Externals/imgui/imgui.h   (path relative to src/ui)
#pragma once

#if defined(__has_include)
#  if __has_include(<imgui.h>)
#    include <imgui.h>
#  else
#    include "../../lib/ImWindow/Externals/imgui/imgui.h"
#  endif
#else
#  include "../../lib/ImWindow/Externals/imgui/imgui.h"
#endif
