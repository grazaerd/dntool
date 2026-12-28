// platform_win32.hpp - small Win32 glue that the ImWindow/EasyWindow backend does not provide.
//
// CLIPBOARD PITFALL: ImWindow (EasyWindow) never installs clipboard callbacks.  In Dear ImGui
// 1.91.9, ImGui::SetClipboardText()/GetClipboardText() go through
// ImGuiContext::PlatformIO.Platform_SetClipboardTextFn / Platform_GetClipboardTextFn; when those
// are null, copying (our grid/text-view Ctrl+C, ImGui::InputText Ctrl+C/X/V/A) silently does
// nothing.  Call dntui::install_win32_clipboard_all(mgr) once after ImwWindowManager::Init()
// (and before/after fonts - order does not matter) to wire UTF-8 <-> CF_UNICODETEXT clipboard
// on the main context and on every secondary (floating) platform-window context.
#pragma once

#include "ui_imgui.hpp"

namespace ImWindow { class ImwWindowManager; }

namespace dntui {

// Installs Win32 clipboard callbacks on `ctx` (nullptr = current ImGui context).
void install_win32_clipboard(ImGuiContext* ctx = nullptr);

// Installs the clipboard callbacks on the current (main) context and on every secondary
// platform window context owned by the ImWindow manager.
void install_win32_clipboard_all(ImWindow::ImwWindowManager& mgr);

// Monitor of the window (nearest monitor), monitor refresh rate in Hz (0 if unavailable),
// and a message-wait used by the idle power-saver (returns true if a message/input arrived).
void* window_monitor(void* hwnd);
int window_refresh_rate_hz(void* hwnd);
bool wait_for_message_or_timeout(double seconds);

} // namespace dntui
