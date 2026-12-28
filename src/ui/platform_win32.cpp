// platform_win32.cpp - Win32 clipboard callbacks for ImGui (see platform_win32.hpp).
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <string>

#include "platform_win32.hpp"
#include "ui/precise_sleep.hpp"

#include "ImWindow/ImwWindowManager.h"

namespace dntui {

namespace {

std::string g_clipboard_utf8; // storage returned by clipboard_get; valid until the next call

std::string wide_to_utf8_local(const wchar_t* w, int count) {
    if (!w || count <= 0) return {};
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, w, count, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, count, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide_local(const char* s) {
    if (!s || !*s) return {};
    int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
    if (n <= 0) n = ::MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<std::size_t>(n - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

const char* clipboard_get(ImGuiContext*) {
    g_clipboard_utf8.clear();
    // Another process may hold the clipboard open for a few milliseconds; retry briefly.
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (!::OpenClipboard(nullptr)) {
            precise_sleep(0.004);
            continue;
        }
        HANDLE h = ::GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const wchar_t* w = static_cast<const wchar_t*>(::GlobalLock(h));
            if (w) {
                g_clipboard_utf8 = wide_to_utf8_local(w, static_cast<int>(wcslen(w)));
                ::GlobalUnlock(h);
            }
        }
        ::CloseClipboard();
        break;
    }
    return g_clipboard_utf8.c_str();
}

void clipboard_set(ImGuiContext*, const char* text) {
    if (!text) text = "";
    std::wstring w = utf8_to_wide_local(text);
    if (w.empty() && *text) return; // invalid UTF-8: leave the clipboard untouched
    w.push_back(L'\0');
    const SIZE_T bytes = w.size() * sizeof(wchar_t);
    for (int attempt = 0; attempt < 8; ++attempt) {
        if (!::OpenClipboard(nullptr)) {
            precise_sleep(0.004);
            continue;
        }
        ::EmptyClipboard();
        HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem) {
            void* p = ::GlobalLock(mem);
            if (p) {
                ::memcpy(p, w.data(), bytes);
                ::GlobalUnlock(mem);
                if (!::SetClipboardData(CF_UNICODETEXT, mem)) ::GlobalFree(mem); // ownership transfers on success
            } else {
                ::GlobalFree(mem);
            }
        }
        ::CloseClipboard();
        return;
    }
}

} // namespace

void install_win32_clipboard(ImGuiContext* ctx) {
    if (!ctx) ctx = ImGui::GetCurrentContext();
    if (!ctx) return;
    ImGuiPlatformIO& pio = ctx->PlatformIO;
    pio.Platform_GetClipboardTextFn = &clipboard_get;
    pio.Platform_SetClipboardTextFn = &clipboard_set;
    pio.Platform_ClipboardUserData = nullptr;
}

void install_win32_clipboard_all(ImWindow::ImwWindowManager& mgr) {
    install_win32_clipboard(nullptr);
    const ImWindow::ImwPlatformWindowVector& secondaries = mgr.GetSecondariesPlatformWindows();
    for (int i = 0; i < secondaries.Size; ++i) {
        ImWindow::ImwPlatformWindow* pw = secondaries[i];
        if (pw) install_win32_clipboard(pw->GetContext());
    }
}

void* window_monitor(void* hwnd) {
    if (!hwnd) return nullptr;
    return reinterpret_cast<void*>(::MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST));
}

int window_refresh_rate_hz(void* hwnd) {
    if (!hwnd) return 0;
    const HMONITOR mon = ::MonitorFromWindow(static_cast<HWND>(hwnd), MONITOR_DEFAULTTONEAREST);
    if (!mon) return 0;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (!::GetMonitorInfoW(mon, &mi)) return 0;
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (!::EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) return 0;
    const int hz = static_cast<int>(dm.dmDisplayFrequency);
    return hz > 1 ? hz : 0;
}

bool wait_for_message_or_timeout(double seconds) {
    const DWORD ms = seconds > 0.0 ? static_cast<DWORD>(seconds * 1000.0 + 0.5) : 0;
    // Only wake for real input messages (QS_INPUT) so WM_PAINT / timer noise does not spin
    // the idle power-saver loop.
    const DWORD r = ::MsgWaitForMultipleObjectsEx(0, nullptr, ms, QS_INPUT, MWMO_INPUTAVAILABLE);
    return r == WAIT_OBJECT_0;
}

} // namespace dntui
