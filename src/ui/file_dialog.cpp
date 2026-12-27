// file_dialog.cpp - Win32 Common Item Dialog wrappers (see file_dialog.hpp).
#include "file_dialog.hpp"

#include <shobjidl.h>
#include <shlobj.h>

#include <algorithm>
#include <utility>

namespace dntui {

namespace {

struct ComInit {
    bool should_uninit = false;
    ComInit() {
        // COINIT_DISABLE_OLE1DDE avoids loading OLE1 support; RPC_E_CHANGED_MODE means
        // the thread already joined an apartment, which is fine for shell dialogs.
        HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        should_uninit = SUCCEEDED(hr);
    }
    ~ComInit() {
        if (should_uninit) ::CoUninitialize();
    }
    ComInit(const ComInit&) = delete;
    ComInit& operator=(const ComInit&) = delete;
};

template <typename T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

using FilterList = std::vector<std::pair<std::wstring, std::wstring>>;

FilterList make_filters(std::initializer_list<FileFilter> filters) {
    FilterList out;
    out.reserve(filters.size() + 1);
    for (const FileFilter& f : filters) {
        if (f.name && f.pattern && *f.name && *f.pattern) out.emplace_back(f.name, f.pattern);
    }
    if (out.empty()) out.emplace_back(L"All Files (*.*)", L"*.*");
    return out;
}

// Parses "Name\0Pattern\0Name2\0Pattern2\0\0".
FilterList parse_filter_spec(const wchar_t* spec) {
    FilterList out;
    if (!spec) return make_filters({});
    const wchar_t* p = spec;
    while (*p) {
        const wchar_t* name = p;
        p += wcslen(p) + 1;
        if (!*p) break; // missing pattern
        const wchar_t* pattern = p;
        p += wcslen(p) + 1;
        out.emplace_back(name, pattern);
    }
    if (out.empty()) out.emplace_back(L"All Files (*.*)", L"*.*");
    return out;
}

// Applies filters + common options; strings in `filters` must outlive the call.
void configure_dialog(IFileDialog* dlg, const wchar_t* title, const FilterList& filters,
                      const wchar_t* initial_dir, DWORD extra_options) {
    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        opts |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | extra_options;
        dlg->SetOptions(opts);
    }
    if (title && *title) dlg->SetTitle(title);

    if (!filters.empty()) {
        std::vector<COMDLG_FILTERSPEC> specs;
        specs.reserve(filters.size());
        for (const auto& f : filters) specs.push_back(COMDLG_FILTERSPEC{f.first.c_str(), f.second.c_str()});
        dlg->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
        dlg->SetFileTypeIndex(1);
    }

    if (initial_dir && *initial_dir) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(::SHCreateItemFromParsingName(initial_dir, nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dlg->SetFolder(folder);
            release(folder);
        }
    }
}

std::string display_name_of(IShellItem* item) {
    if (!item) return {};
    PWSTR psz = nullptr;
    std::string out;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
        out = wide_to_utf8(psz);
    }
    if (psz) ::CoTaskMemFree(psz);
    return out;
}

std::string run_single(IFileDialog* dlg, HWND owner) {
    HRESULT hr = dlg->Show(owner);
    if (FAILED(hr)) return {}; // includes HRESULT_FROM_WIN32(ERROR_CANCELLED)
    IShellItem* item = nullptr;
    std::string out;
    if (SUCCEEDED(dlg->GetResult(&item)) && item) out = display_name_of(item);
    release(item);
    return out;
}

std::vector<std::string> run_multi(IFileOpenDialog* dlg, HWND owner) {
    std::vector<std::string> out;
    HRESULT hr = dlg->Show(owner);
    if (FAILED(hr)) return out;
    IShellItemArray* items = nullptr;
    if (SUCCEEDED(dlg->GetResults(&items)) && items) {
        DWORD count = 0;
        items->GetCount(&count);
        out.reserve(count);
        for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                std::string s = display_name_of(item);
                if (!s.empty()) out.push_back(std::move(s));
            }
            release(item);
        }
    }
    release(items);
    return out;
}

IFileOpenDialog* create_open_dialog() {
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr)) return nullptr;
    return dlg;
}

IFileSaveDialog* create_save_dialog() {
    IFileSaveDialog* dlg = nullptr;
    HRESULT hr = ::CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IFileSaveDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr)) return nullptr;
    return dlg;
}

std::vector<std::string> open_files_impl(HWND owner, const wchar_t* title, FilterList filters,
                                         const wchar_t* initial_dir, bool multiple) {
    ComInit com;
    std::vector<std::string> out;
    IFileOpenDialog* dlg = create_open_dialog();
    if (!dlg) return out;
    DWORD extra = FOS_FILEMUSTEXIST | (multiple ? FOS_ALLOWMULTISELECT : 0u);
    configure_dialog(dlg, title, filters, initial_dir, extra);
    if (multiple) out = run_multi(dlg, owner);
    else {
        std::string s = run_single(dlg, owner);
        if (!s.empty()) out.push_back(std::move(s));
    }
    release(dlg);
    return out;
}

std::string save_impl(HWND owner, const wchar_t* title, FilterList filters, const wchar_t* default_extension,
                      const wchar_t* initial_name, const wchar_t* initial_dir, bool overwrite_prompt) {
    ComInit com;
    IFileSaveDialog* dlg = create_save_dialog();
    if (!dlg) return {};
    DWORD extra = overwrite_prompt ? FOS_OVERWRITEPROMPT : 0u;
    configure_dialog(dlg, title, filters, initial_dir, extra);
    if (initial_name && *initial_name) dlg->SetFileName(initial_name);
    if (default_extension && *default_extension) {
        const wchar_t* ext = default_extension;
        if (*ext == L'.') ++ext;
        if (*ext) dlg->SetDefaultExtension(ext);
    }
    std::string out = run_single(dlg, owner);
    release(dlg);
    return out;
}

} // namespace

HWND active_window() {
    HWND h = ::GetActiveWindow();
    if (!h) h = ::GetForegroundWindow();
    return h;
}

std::string wide_to_utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const char* s) {
    if (!s || !*s) return {};
    int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
    if (n <= 0) n = ::MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    if (n > 1) ::MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

std::string open_file_dialog(HWND owner, const wchar_t* title, std::initializer_list<FileFilter> filters,
                             const wchar_t* initial_dir) {
    std::vector<std::string> v = open_files_impl(owner, title, make_filters(filters), initial_dir, false);
    return v.empty() ? std::string() : std::move(v.front());
}

std::vector<std::string> open_files_dialog(HWND owner, const wchar_t* title, std::initializer_list<FileFilter> filters,
                                           const wchar_t* initial_dir) {
    return open_files_impl(owner, title, make_filters(filters), initial_dir, true);
}

std::string open_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec, const wchar_t* initial_dir) {
    std::vector<std::string> v = open_files_impl(owner, title, parse_filter_spec(filter_spec), initial_dir, false);
    return v.empty() ? std::string() : std::move(v.front());
}

std::vector<std::string> open_files_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec,
                                           const wchar_t* initial_dir) {
    return open_files_impl(owner, title, parse_filter_spec(filter_spec), initial_dir, true);
}

std::string open_folder_dialog(HWND owner, const wchar_t* title, const wchar_t* initial_dir) {
    ComInit com;
    IFileOpenDialog* dlg = create_open_dialog();
    if (!dlg) return {};
    // No file filters for folder picking.
    configure_dialog(dlg, title, FilterList{}, initial_dir, FOS_PICKFOLDERS);
    std::string out = run_single(dlg, owner);
    release(dlg);
    return out;
}

std::string save_file_dialog(HWND owner, const wchar_t* title, std::initializer_list<FileFilter> filters,
                             const wchar_t* default_extension, const wchar_t* initial_name,
                             const wchar_t* initial_dir, bool overwrite_prompt) {
    return save_impl(owner, title, make_filters(filters), default_extension, initial_name, initial_dir,
                     overwrite_prompt);
}

std::string save_file_dialog(HWND owner, const wchar_t* title, const wchar_t* filter_spec,
                             const wchar_t* default_extension, const wchar_t* initial_name,
                             const wchar_t* initial_dir, bool overwrite_prompt) {
    return save_impl(owner, title, parse_filter_spec(filter_spec), default_extension, initial_name, initial_dir,
                     overwrite_prompt);
}

} // namespace dntui
