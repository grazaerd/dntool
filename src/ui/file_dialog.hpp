// file_dialog.hpp - Win32 Common Item Dialog (IFileOpenDialog / IFileSaveDialog) wrappers.
//
// All functions return UTF-8 std::string paths.  They are modal and must be called
// from the UI thread (inside ImwWindow::OnGui / a menu / a button handler).
// COM is initialized on demand (STA); an existing apartment on the calling thread
// is accepted as-is.  Requires ole32.lib (already linked by dntools).
//
// Example:
//   auto f = dntui::open_file_dialog(dntui::active_window(), L"Open PAK",
//                                    {{L"Dragon Nest PAK (*.pak)", L"*.pak"},
//                                     {L"All Files (*.*)", L"*.*"}});
//   std::string dir = dntui::open_folder_dialog(owner, L"Select folder to pack");
//   std::string out = dntui::save_file_dialog(owner, L"Export CSV",
//                                             {{L"CSV (UTF-8 with BOM)", L"*.csv"}}, L"csv",
//                                             L"npctable.csv");
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <windows.h>

#include <initializer_list>
#include <string>
#include <vector>

namespace dntui {

struct FileFilter {
    const wchar_t* name;    // e.g. L"Dragon Nest DNT (*.dnt)"
    const wchar_t* pattern; // e.g. L"*.dnt;*.ext"  (semicolon separated)
};

// Owner HWND for the modal dialog: active window of this thread, else foreground window.
HWND active_window();

// UTF-8 string for display/logging. Empty on cancel or failure.
std::string open_file_dialog(HWND owner, const wchar_t* title,
                             std::initializer_list<FileFilter> filters = {},
                             const wchar_t* initial_dir = nullptr);

// Multi-select file open. Empty vector on cancel or failure.
std::vector<std::string> open_files_dialog(HWND owner, const wchar_t* title,
                                           std::initializer_list<FileFilter> filters = {},
                                           const wchar_t* initial_dir = nullptr);

// Folder picker (FOS_PICKFOLDERS). Returns the folder path, e.g. "C:\\resource".
std::string open_folder_dialog(HWND owner, const wchar_t* title = L"Select folder",
                               const wchar_t* initial_dir = nullptr);

// Save file dialog. default_extension has no leading dot (e.g. L"csv"); when non-empty
// it is appended automatically to names typed without an extension.  initial_name is
// the pre-filled file name.  Returns "" on cancel.
std::string save_file_dialog(HWND owner, const wchar_t* title,
                             std::initializer_list<FileFilter> filters,
                             const wchar_t* default_extension,
                             const wchar_t* initial_name = nullptr,
                             const wchar_t* initial_dir = nullptr,
                             bool overwrite_prompt = true);

// Raw Win32 double-NUL filter-string convenience overloads:
//   L"Dragon Nest DNT (*.dnt)\0*.dnt\0All Files (*.*)\0*.*\0"
std::string open_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec,
                             const wchar_t* initial_dir = nullptr);
std::vector<std::string> open_files_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec,
                                           const wchar_t* initial_dir = nullptr);
std::string save_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec,
                             const wchar_t* default_extension, const wchar_t* initial_name = nullptr,
                             const wchar_t* initial_dir = nullptr, bool overwrite_prompt = true);

// Encoding helpers (UTF-16 <-> UTF-8); implemented locally so src/ui has no
// dependency on UTIL::wide_to_utf8.
std::string wide_to_utf8(const wchar_t* w);
std::wstring utf8_to_wide(const char* s);

} // namespace dntui
