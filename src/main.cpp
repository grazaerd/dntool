// main.cpp - DNTool entry point: GUI (ImWindow DX11 custom-frame docking + Dear ImGui) or headless CLI.
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#endif

#include "ImWindow/ImwWindowManager.h"
#include "ImWindowDX11/ImwWindowManagerDX11.h"
#include "pak/pak_tool.hpp"
#include "ui/app.hpp"

namespace {

// dntools.exe is a Windows-subsystem (GUI) binary so launching it never flashes a console
// window. When invoked with CLI arguments from cmd/PowerShell, attach to the parent console
// (unless stdout/stderr are already redirected to a pipe/file) so `dntools.exe ls ...` still
// prints to the terminal. dntools-cli.exe is the console-subsystem twin for scripts.
void ensureConsoleForCli() {
#ifdef _WIN32
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
    const bool outValid = hOut != nullptr && hOut != INVALID_HANDLE_VALUE;
    const bool errValid = hErr != nullptr && hErr != INVALID_HANDLE_VALUE;
    const DWORD outType = outValid ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
    const DWORD errType = errValid ? GetFileType(hErr) : FILE_TYPE_UNKNOWN;
    const bool outRedirected = outValid && (outType == FILE_TYPE_PIPE || outType == FILE_TYPE_DISK);
    const bool errRedirected = errValid && (errType == FILE_TYPE_PIPE || errType == FILE_TYPE_DISK);

    if (GetConsoleWindow() == nullptr) {
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
            // No parent console (e.g. spawned from Explorer with CLI args): allocate one so the
            // user can see the output/usage instead of the process silently exiting.
            if (!outRedirected && !errRedirected) AllocConsole();
        }
    }
    if (GetConsoleWindow() != nullptr) {
        if (!outRedirected) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stdout);
        }
        if (!errRedirected) {
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stderr);
        }
        if (!outRedirected && !errRedirected) {
            FILE* f = nullptr;
            freopen_s(&f, "CONIN$", "r", stdin);
        }
    }
    // The GUI-subsystem CRT starts with closed stdio streams. When stdout/stderr were redirected
    // to a pipe/file by the caller, bind the CRT file descriptors to the inherited handles.
    auto bindHandle = [](int targetFd, HANDLE h, DWORD access) {
        if (h == nullptr || h == INVALID_HANDLE_VALUE) return;
        const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_TEXT | access);
        if (fd < 0) return;
        _dup2(fd, targetFd);
        _close(fd);
    };
    if (outRedirected) bindHandle(1, hOut, _O_WRONLY);
    if (errRedirected) bindHandle(2, hErr, _O_WRONLY);
    std::cout.flush();
    std::cerr.flush();
#endif
}

} // namespace

int main(int argc, char** argv) {
    bool guiArgs = argc > 1 && (std::string(argv[1]) == "--gui" || std::string(argv[1]) == "--open");
    if (argc > 1 && !guiArgs) {
        ensureConsoleForCli();
        std::vector<std::string> args;
        args.reserve(static_cast<std::size_t>(argc - 1));
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        int rc = pak::runCli(args, std::cout, std::cerr);
        std::cout.flush();
        std::cerr.flush();
        return rc;
    }

    std::vector<std::string> paks;
    std::string openFile;
    std::string animName;
    if (guiArgs) {
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--file" && i + 1 < argc) {
                openFile = argv[++i];
            } else if (a == "--anim" && i + 1 < argc) {
                animName = argv[++i];
            } else {
                paks.push_back(a);
            }
        }
    }

    ImWindow::ImwWindowManagerDX11 mgr(true);
    if (!mgr.Init()) {
        MessageBoxA(nullptr, "Failed to initialize the DX11 / ImWindow backend.", "DNTool", MB_ICONERROR | MB_OK);
        return 1;
    }
    return app::runApp(mgr, paks, openFile, animName);
}
