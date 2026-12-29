# ImWindow / ImGui / DX11 — Project Structure & Build Notes

How the C++ project at `J:\dntool` is structured and built, how ImWindow + Dear ImGui + Direct3D 11 are wired into the
integrated app, how to add sources to CMake, and how to run it. Step-by-step commands: [`../BUILD.md`](../BUILD.md).
In-depth ImWindow/ImGui notes (lifecycle, docking, fonts, input/clipboard, `src/ui` component API):
[`IMWINDOW_GUIDE.md`](IMWINDOW_GUIDE.md). Test results and evidence: [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md).

## 1. Project structure

```
J:\dntool
├─ CMakeLists.txt          root CMake project "dntools": DNTOOLS_SOURCES -> dntools (WIN32 GUI subsystem, no console) + dntools-cli (console twin);
│                          Release -flto=full, static link, POST_BUILD llvm-strip -s, resources/app.rc icon
├─ build.bat               human convenience: cmake configure + ninja, then PAUSE
├─ resources/              app.rc (`1 ICON "app.ico"`) + app.ico (48/32/16 px launcher icon)
├─ src/
│  ├─ main.cpp             entry point: argv dispatch → GUI (--gui/--open) or CLI (pak::runCli)
│  ├─ ui/                  app.{hpp,cpp} (DntApp, panels, menus, viewer dispatch, dialogs, jobs),
│  │                       app_state.{hpp,cpp} (Workspace, sorted path indexes, ANI background indexer), persist.{hpp,cpp} (UI state), theme.*,
│  │                       file_dialog.*, text_view.*, dnt_grid.*, log_view.* (wrap), platform_win32.*, ui_imgui.hpp
│  ├─ pak/                 aes256, ewaf256, zlib_codec, pak_io (+ pak_core.hpp/pak_error.hpp), pak_writer,
│  │                       pak_repacker, pak_tool (CLI incl. shaders), shader_pack (SHD0/SHD1)
│  ├─ dnt/                 dnt_table, uistring, dnt_relations (+ dnt_relations.tsv, dnt_relations_data.hpp),
│  │                       dnt_view, dnt_export, dnt_util.hpp
│  ├─ viewers/             dds, msh, skn, ani, skeleton, material, act, act_library, effect, effect_system, ui_layout, etworld, etworld_scene, mesh_renderer
│  ├─ audio/               audio_decode (stb_vorbis/minimp3/built-in WAV), audio_player (mixer/waveOut/null/offline),
│  │                       act_audio (signal-11 scheduler), vendor/ (included by audio_decode.cpp, not CMake sources)
├─ lib/
│  ├─ ImWindow/            vendored ImWindow + ImWindowDX11 + ImWindowEasyWindow/EasyWindow + Externals/imgui (1.91.9)
│  │                       + five local patches: Route A font hook (ImwConfig.h IMW_CUSTOM_FONTS, ImwWindowManager.cpp Init),
│  │                         main-window close + SetMainWindowCloseCallback (ImwWindowManager.h/.cpp),
│  │                         visible splitters + 9 px hit area (ImwContainer.cpp Paint),
│  │                         EasyWindowWin32 borderless-resize 480x320 minimum with anchored opposite edge + window icon from resource id 1,
│  │                         no-flicker live resize (composition swap chain + DComp visual, WS_EX_NOREDIRECTIONBITMAP, WM_NCCALCSIZE present-before-resize, Intel VBlank sync; EasyWindow/ImwPlatformWindow*/ImwWindowManager*)
│  └─ libdeflate/          vendored libdeflate (static + shared + gzip tool)
├─ test/                   pak_core_test, dnt_core_test, dds_test, mesh_test, act_test, effect_test,
│                          mesh_renderer_test, fx_test, audio_test, shader_pack_test.cpp, persist_test.cpp, log_wrap_test.cpp,
│                          ui_smoke.cpp + ui_smoke.bat, ui_syntax_check.bat
├─ build-release/          Ninja build tree (generated) → build-release\dntools.exe (GUI, no console) + dntools-cli.exe (console)
├─ AGENTS.md, BUILD.md, README.md
└─ research/               README.md, CPP_VERIFICATION.md, IMWINDOW_BUILD.md, IMWINDOW_GUIDE.md
```

Root `CMakeLists.txt` (current source list and build flags):

```cmake
cmake_minimum_required(VERSION 3.13)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_C_STANDARD 11)

project(dntools LANGUAGES C CXX RC)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Always build statically linked binaries with full LTO: libc++, libc++abi, libunwind and
# compiler-rt are linked into the executables (only Windows system DLLs remain imports).
set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -flto=full")
set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -flto=full")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -flto=full")
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -flto=full")
set(DNTOOLS_STATIC_LINK_FLAGS -static -static-libgcc -static-libstdc++)

set(DNTOOLS_SOURCES
            src/main.cpp
            # UI app + reusable widgets
            src/ui/app.cpp
            src/ui/app_state.cpp
            src/ui/theme.cpp
            src/ui/file_dialog.cpp
            src/ui/text_view.cpp
            src/ui/dnt_grid.cpp
            src/ui/log_view.cpp
            src/ui/platform_win32.cpp
            src/ui/persist.cpp
            # PAK / EwAF256 / libdeflate core
            src/pak/aes256.cpp
            src/pak/ewaf256.cpp
            src/pak/zlib_codec.cpp
            src/pak/pak_io.cpp
            src/pak/pak_writer.cpp
            src/pak/pak_repacker.cpp
            src/pak/pak_tool.cpp
            src/pak/shader_pack.cpp
            # DNT core (tables, uistring, Connect IDs, export)
            src/dnt/dnt_table.cpp
            src/dnt/uistring.cpp
            src/dnt/dnt_relations.cpp
            src/dnt/dnt_view.cpp
            src/dnt/dnt_export.cpp
            # Viewers / asset parsers
            src/viewers/dds.cpp
            src/viewers/act.cpp
            src/viewers/act_library.cpp
            src/viewers/effect.cpp
            src/viewers/effect_system.cpp
            src/viewers/msh.cpp
            src/viewers/skn.cpp
            src/viewers/ani.cpp
            src/viewers/skeleton.cpp
            src/viewers/material.cpp
            src/viewers/mesh_renderer.cpp
            src/viewers/ui_layout.cpp
            src/viewers/etworld.cpp
            src/viewers/etworld_scene.cpp
            # Audio (MP3-in-WAV / OGG / WAV decoders, mixer, ACT signal-11 scheduler)
            src/audio/audio_decode.cpp
            src/audio/audio_player.cpp
            src/audio/act_audio.cpp
            )

# GUI executable: WIN32 subsystem so no console window opens when launched
# (double-click / shortcut / explorer). CLI mode still attaches to the parent console.
# resources/app.rc embeds the application icon (extracted from the Dragon Nest launcher).
add_executable(dntools WIN32 ${DNTOOLS_SOURCES} resources/app.rc)
# Console-subsystem twin for scripts/automation/CLI use (same code, output pipes cleanly).
add_executable(dntools_cli ${DNTOOLS_SOURCES} resources/app.rc)
set_target_properties(dntools_cli PROPERTIES OUTPUT_NAME "dntools-cli")

# Post-build strip with llvm-strip -s so the shipped executables carry no symbol table.
if(CMAKE_STRIP AND EXISTS "${CMAKE_STRIP}")
    set(DNTOOLS_STRIP "${CMAKE_STRIP}")
else()
    find_program(DNTOOLS_STRIP NAMES llvm-strip strip)
endif()
if(DNTOOLS_STRIP)
    add_custom_command(TARGET dntools POST_BUILD COMMAND "${DNTOOLS_STRIP}" -s "$<TARGET_FILE:dntools>" VERBATIM)
    add_custom_command(TARGET dntools_cli POST_BUILD COMMAND "${DNTOOLS_STRIP}" -s "$<TARGET_FILE:dntools_cli>" VERBATIM)
else()
    message(WARNING "llvm-strip/strip not found: executables will not be stripped")
endif()

set(imwindow "${CMAKE_CURRENT_SOURCE_DIR}/lib/ImWindow")
set(libdeflate "${CMAKE_CURRENT_SOURCE_DIR}/lib/libdeflate")

add_subdirectory(${imwindow})
add_subdirectory(${libdeflate})

foreach(target dntools dntools_cli)
    target_include_directories(${target} PRIVATE ${imwindow})
    target_include_directories(${target} PRIVATE ${libdeflate})
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src)

    target_link_libraries(${target} PRIVATE ImWindow)
    target_link_libraries(${target} PRIVATE d3d11)
    target_link_libraries(${target} PRIVATE dxgi)
    target_link_libraries(${target} PRIVATE d3dcompiler)
    target_link_libraries(${target} PRIVATE libdeflate_static)
    target_link_libraries(${target} PRIVATE ole32)
    target_link_options(${target} PRIVATE ${DNTOOLS_STATIC_LINK_FLAGS})
endforeach()
```

Source includes are rooted at `src/` (`"pak/..."`, `"dnt/..."`, `"ui/..."`, `"viewers/..."`) and `lib/ImWindow`
(`"ImWindow/ImwWindow.h"`, `"ImWindowDX11/ImwWindowManagerDX11.h"`, `"Externals/imgui/imgui.h"`).

### What each vendored part provides
| Component | Target | Notes |
|---|---|---|
| `lib/ImWindow` | `ImWindow` (STATIC) | Window/docking manager: `ImWindow/*.cpp` (window manager, containers, menu, status bar, toolbar, platform window base), `ImWindowDX11/*.cpp` (DX11 manager, DX11 platform window, Win32 message helper), `ImWindowEasyWindow/*.cpp` + `Externals/EasyWindow/*.cpp` (Win32 window creation/loop), `JsonStthm` (layout persistence JSON). Links `imgui` privately; its own `CMakeLists.txt` sets C++17 (does not affect `dntools`' C++20). |
| `lib/ImWindow/Externals/imgui` | `imgui` (STATIC) | Dear ImGui **1.91.9** (`imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`, `imgui_demo.cpp`). Its CMake also defines a sample exe `imgui2` using the stock `imgui_impl_win32/dx11` backends — **not used by `dntools`**. |
| `lib/libdeflate` | `libdeflate_static` (STATIC), `libdeflate_shared` (DLL), `libdeflate-gzip` | `dntools` links only `libdeflate_static`; the DLL and gzip exe are harmless side products (`-DLIBDEFLATE_BUILD_SHARED_LIB=OFF -DLIBDEFLATE_BUILD_GZIP=OFF` to skip). |

### Intentional `lib/ImWindow` patches (five)

1. **Route A font hook** — `lib/ImWindow/ImwConfig.h` (end of file):
   ```cpp
   namespace dntui { void install_fonts_before_init(ImGuiIO& io); }
   #define IMW_CUSTOM_FONTS(io) ::dntui::install_fonts_before_init(io)
   ```
   `lib/ImWindow/ImWindow/ImwWindowManager.cpp::Init()`:
   ```cpp
   if (io.Fonts->Fonts.size() == 0)
   {
   #ifdef IMW_CUSTOM_FONTS
       IMW_CUSTOM_FONTS(io);          // dntui::install_fonts_before_init: Segoe UI + Malgun merged + Consolas
   #else
       io.Fonts->AddFontDefault();
   #endif
       io.Fonts->Build();
   }
   ```
   `install_fonts_before_init` loads **Segoe UI** (`segoeui.ttf`) as UI primary with **Malgun Gothic merged** for Korean-only ranges (no Basic Latin, so ASCII `\` stays a backslash — Malgun alone renders it as a Won sign), Consolas + merged Malgun for mono; falls back to Malgun primary if Segoe UI is missing or `ui_ttf` is overridden.
2. **Main-window close + close callback** — `ImwWindowManager::OnClosePlatformWindow` always allows closing the MAIN platform window even when docked panels are non-closable (`Files`/`Viewer`/`Logs` use `SetClosable(false)`), and calls `m_oMainWindowCloseCallback` (registered with `SetMainWindowCloseCallback(std::function<void()>)` in `ImwWindowManager.h/.cpp`) before queuing DESTROY. `runApp` uses it to `persistNow()` synchronously while the window/containers are still alive. Secondary platform windows keep the unclosable rule.
3. **Visible splitters** — `ImwContainer::Paint`: separator hit area `iSeparatorSize` 5 → 9 px; after the invisible dragger item it draws a full-length 1.5 px line `#666666` (2 px `#5b9bd5` hover, 2 px `#9fd0ff` dragging) and a centered 44 px grip pill `#9a9a9a` (blue on hover/drag) for both horizontal and vertical splits, with `ResizeNS`/`ResizeEW` cursors; `Config::m_bVisibleDragger` stays `false`.
4. **EasyWindowWin32 resize minimum + launcher icon** — `lib/ImWindow/Externals/EasyWindow/EasyWindowWin32.cpp`: manual borderless resizing clamps to a 480×320 client minimum (`c_iMinWidth`/`c_iMinHeight`) with the opposite edge anchored (dragging the left/top edge past the minimum no longer slides the window), and the window class loads the embedded application icon from resource id 1 (`LoadImage(wc.hInstance, MAKEINTRESOURCE(1), …)` for big and small icons, falling back to `IDI_APPLICATION` when the resource is absent, e.g. in test executables).
5. **No-flicker live resize (composition swap chain + DirectComposition, based on `bigfatbrowncat/noflicker_directx_window` / gamedev.net jbatez):**
   - `EasyWindow.h/.cpp`: `OnNcCalcSize` callback (invoked from `WM_NCCALCSIZE` after the maximized border inset, with the incoming client width/height) and `E_FLAG_NO_REDIRECTION_BITMAP` (adds `WS_EX_NOREDIRECTIONBITMAP` in the `CreateWindowEx` ex-style; the style cannot be set later with `SetWindowLongPtr` — verified it stays `0x110`).
   - `ImwPlatformWindowEasyWindow`: `UseCompositionSwapChain()` virtual (DX11 returns true except for the layered drag-preview window) selects the flag; `OnNcCalcSize` forwards to `OnBeforeClientSize(w,h)`; `GetSize()` honours the `ImwPlatformWindow` size override used during the synchronous repaint.
   - `ImwPlatformWindow` / `ImwWindowManager`: `RepaintNowAtSize(w,h)` paints + `PostPaint` + `Render`s the window synchronously with the override size when no ImGui frame/context switch is active; marks `m_bPaintedSynchronously` so the next `Paint()` skips the duplicate frame; sets `ImwWindowManager::m_bSynchronousFrame`, exposed as `WasResizedSynchronously()` for the app loop (`app::runApp` skips `Sleep(16)` during live resize). `Run(false)` resets the flag each iteration.
   - `ImwWindowManagerDX11`: DXGI factory created via dynamically resolved `CreateDXGIFactory1` (falling back to `CreateDXGIFactory` / `IDXGIFactory` on older Windows; no static `dxgi.dll` import), D3D11 device with `D3D11_CREATE_DEVICE_BGRA_SUPPORT`, and Intel adapter first-output lookup (`SyncIntelOutput()` calls `IDXGIOutput::WaitForVBlank()`, no-op if no Intel adapter). `ImwPlatformWindowDX11::UseCompositionSwapChain()` gates `WS_EX_NOREDIRECTIONBITMAP` on the presence of `dcomp.dll!DCompositionCreateDevice` and `dxgi.dll!CreateDXGIFactory1`; `DCompositionCreateDevice` is loaded dynamically (no static `dcomp.dll` import), falling back to the legacy redirection surface + BitBlt swap chain on Win7/8.0.
   - `ImwPlatformWindowDX11`: non-drag-preview windows create `IDXGISwapChain1` via `CreateSwapChainForComposition` (`DXGI_FORMAT_B8G8R8A8_UNORM`, `BufferCount=2`, `FLIP_SEQUENTIAL`, `DXGI_SCALING_STRETCH` — required by `CreateSwapChainForComposition`; `DXGI_SCALING_NONE` makes creation fail; `DXGI_ALPHA_MODE_IGNORE`, flags 0) and host it in `IDCompositionDevice`/`IDCompositionTarget`/`IDCompositionVisual` (`DCompositionCreateDevice(NULL, IID_IDCompositionDevice)`; `CreateTargetForHwnd(hwnd, FALSE)`, `CreateVisual`, `SetRoot`, `SetContent`, initial `SetClip(0,0,w,h)`, `Commit`). The composition buffer is **grow-only** (`ResizeSwapChain` only reallocates when the requested size exceeds the buffer; visual clip = logical client size). `OnBeforeClientSize` checks guards and classifies grow (`w>=clientW && h>=clientH`): grow resizes and runs `RepaintNowAtSize` in `WM_NCCALCSIZE` before the OS adopts the new rect (old smaller window clips the larger visual); shrink/mixed sets `m_bPendingDeferredResize` and returns without presenting, then `WM_SIZE` → `OnClientSize` runs `RepaintNowAtSize` after the window rect shrank (the old larger buffer keeps covering the window in between, so no transparent strip opens). `RenderDrawLists` always uses single `Present(0,0)`; for a sync resize frame it then calls `visual->SetClip(0,0,w,h)` + `Commit()` + `WaitForCommitCompletion()` + `DCompositionWaitForCompositorClock(0,NULL,17)` (resolved dynamically from `dcomp.dll`; Win11 21H2+; pre-Win11 falls back to dynamically loaded `dwmapi.dll!DwmFlush`). Normal frames commit the clip only when the logical size changes. In-frame resizes (e.g. title-bar maximize inside `OnGui`) skip the sync path (`WithinFrameScope` / `IsContextSet` guards) and fall back to `WM_SIZE` → `OnClientSize` → grow-only resize + normal frame. Drag preview (WS_POPUP + layered alpha) uses the legacy 1-buffer `CreateSwapChain` (`R8G8B8A8_UNORM`) path.
   - Link: `dcomp` (`CMakeLists.txt` targets `dntools`/`dntools_cli`; direct test builds use `-ldcomp`). Imports show the system `dcomp.dll`; `DwmFlush` is not an import (loaded at runtime from `dwmapi.dll` only if the compositor clock API is missing).
6. **Precise `Sleep` replacement** (app-level, `src/ui/precise_sleep.{hpp,cpp}`, based on blat-blatnik/Snippets `precise_sleep.c`): `CreateWaitableTimerExW(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)` + short waits (`maxTicks = wPeriodMin*9500` in 100 ns units) + QPC spin for the last 1.02 ms; `timeGetDevCaps`/`timeBeginPeriod(wPeriodMin)` and `QueryPerformanceFrequency` init, waitable timer handle per thread. Legacy `else` Sleep-slice fallback removed (target Windows 10 1803+/22H2+). All project `Sleep` calls are replaced directly with `dntui::precise_sleep` (app loop, `platform_win32.cpp` clipboard retry, `audio_player.cpp` waveOut waits); no linker `--wrap` needed. `winmm` is linked for `timeGetDevCaps`/`timeBeginPeriod`. Verified standalone: `precise_sleep(0.016)` = 16.000–16.017 ms.
7. **Dynamic monitor refresh pacing + idle power saver** (`app::runApp`): window handle via `ImwPlatformWindow::GetWindowHandle()` (base returns NULL, `ImwPlatformWindowEasyWindow` returns EasyWindow `GetHandle()`); `platform_win32.cpp` provides `window_monitor` (`MonitorFromWindow`), `window_refresh_rate_hz` (`GetMonitorInfoW` device name + `EnumDisplaySettingsW(ENUM_CURRENT_SETTINGS).dmDisplayFrequency`) and `wait_for_message_or_timeout` (`MsgWaitForMultipleObjectsEx` with `QS_INPUT`/`MWMO_INPUTAVAILABLE`). Main loop paces to `1/refreshHz` with deadline-based `dntui::precise_sleep`, re-queries on monitor change or once per second (100 Hz window → ~100 FPS, moving to 60 Hz monitor → ~60 FPS). `DntApp::wantsContinuousFrames()` = pack/repack job running or 3D mesh/ACT playing; after 1 s without input (mouse pos/buttons/wheel/keys/text-input hash from the main ImGuiIO) with no continuous work (or when minimized) the loop targets 5 FPS and waits in `MsgWaitForMultipleObjectsEx(...QS_INPUT...)` until input wakes it. Dear ImGui 1.91.9 has no built-in `ImGuiConfigFlags_EnablePowerSavingMode`, so this is the app-level equivalent.
This runs before the main platform window (and its DX11 font atlas texture) is created, so the first font becomes the
default in every ImWindow context (main, floating, drag preview) and the atlas is built once (2048×2048, verified in
`test\ui_smoke.bat`). `dntui::install_fonts(mgr, opt)` (Route B) remains as a no-lib-edit fallback. Details:
`IMWINDOW_GUIDE.md` §9.

## 2. ImWindow / ImGui / DX11 integration points

### Entry point (`src/main.cpp`)
```cpp
// dntools.exe is built as a WIN32 (GUI-subsystem) executable, so launching it normally never
// opens a console window. For CLI arguments ensureConsoleForCli() attaches to the parent
// console (AttachConsole(ATTACH_PARENT_PROCESS)) or allocates one when there is no parent
// console and no redirection; when stdout/stderr are already pipes/files it binds the
// inherited handles to CRT fd 1/2 (_open_osfhandle + _dup2). dntools-cli.exe (console
// subsystem twin) uses the same main() and needs none of that for PowerShell capture.
int main(int argc, char** argv) {
    bool guiArgs = argc > 1 && (std::string(argv[1]) == "--gui" || std::string(argv[1]) == "--open");
    if (argc > 1 && !guiArgs) {
        ensureConsoleForCli();
        std::vector<std::string> args(argv + 1, argv + argc);
        return pak::runCli(args, std::cout, std::cerr);      // headless CLI, no ImWindow/DX11
    }
    std::vector<std::string> paks; std::string openFile, animName;
    if (guiArgs) {
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--file" && i + 1 < argc) openFile = argv[++i];
            else if (a == "--anim" && i + 1 < argc) animName = argv[++i];
            else paks.push_back(a);
        }
    }
    ImWindow::ImwWindowManagerDX11 mgr(true);                // true = custom-drawn frame / title bar
    if (!mgr.Init()) {
        MessageBoxA(nullptr, "Failed to initialize the DX11 / ImWindow backend.", "DNTool", MB_ICONERROR | MB_OK);
        return 1;
    }
    return app::runApp(mgr, paks, openFile, animName);
}
```

### Application start-up (`app::runApp`, `src/ui/app.cpp`)
```cpp
dntui::apply_theme();                         // dark palette + metrics (global ImGui style)
dntui::apply_window_manager_theme(mgr);       // ImWindow tab/dock colours
dntui::install_win32_clipboard_all(mgr);      // Win32 clipboard callbacks for all contexts
mgr.SetMainTitle("DNTool - PAK / DNT / DDS viewer");
mgr.GetMainPlatformWindow()->SetSize(1600, 900);

DntApp app;
app.init(&mgr);                               // DX11 device pointer, default state
AppMenu menu(&app); AppToolBar toolbar(&app); AppStatusBar status(&app);   // created after Init, before first frame

auto* files  = new FilesPanel(&app);
auto* viewer = new ViewerPanel(&app);
auto* log    = new LogPanel(&app);
mgr.Dock(files);
mgr.DockWith(viewer, files, ImWindow::E_DOCK_ORIENTATION_RIGHT, 0.78f);   // Files 22% | Viewer 78%
mgr.DockWith(log,    files, ImWindow::E_DOCK_ORIENTATION_BOTTOM, 0.32f);  // Files 68% | Logs 32% (left column)
app.openStartup(startupPaks, openFilePath);   // deferred: processed at the start of the first OnGui frame

while (true) {
    if (!mgr.Run(false)) break;
    if (!mgr.Run(true)) break;
    ... // app loop queries monitor refresh Hz, sleeps with precise_sleep (100Hz/60Hz),
        // and enters idle power saver (5 FPS, MsgWait QS_INPUT) after 1 s without input
}
return 0;                                     // manager destructor -> Destroy() (frees windows + ImGui contexts)
```

- **Fonts already installed** by the Route A hook inside `mgr.Init()` — no font setup code in `main`/`runApp` is needed (`#ifndef IMW_CUSTOM_FONTS dntui::install_fonts(...)` is only a fallback). UI primary is **Segoe UI** with Malgun Gothic merged for Korean-only ranges (ASCII `\` stays a real backslash; Malgun alone shows a Won sign); mono is Consolas + merged Malgun.
- **Persistence:** `runApp` loads `state.json` (`src/ui/persist.*`) at start, calls `app.applyPersisted(state)`, registers the class-name panel factory (`Files`/`Viewer`/`Logs`) via `SetClassNameFunctions`, then `apply_state` restores the ImWindow layout + clamped window rect/maximized before the first frame (default dock 0.78/0.32 only if nothing was restored). Startup inputs come only from CLI arguments (`--gui`/`--open`/`--file`/`--anim`) through the deferred `openStartup`; `serialize_state` writes only `files.lastDirs` and ignores legacy `lastPaks`/`lastFile` keys, and a launch with no arguments no longer reopens the previous PAK/file session. Saving (`persistNow` = `syncPersisted` + `capture_state` + `save_state`) runs from the main-window close callback (`SetMainWindowCloseCallback`), on maximize/restore transitions, every 1 s, and on `IsExiting()`. State file: `%APPDATA%\dntool\state.json` (fallbacks `%LOCALAPPDATA%`, `<exe dir>`; env `DNTOOL_STATE_FILE`), atomic replace, ≤ 64 MiB, schema 1.
- **Splitters:** panel separators are drawn by the patched `ImwContainer::Paint` (9 px hit area, 1.5 px line + 44 px grip pill, blue on hover/drag, NS/EW resize cursors).
- **Docking ratios (verified):** `DockWith(win, with, orient, fRatio)` gives the **new** window `fRatio` for every orientation (`TOP/LEFT` and `RIGHT/BOTTOM` set `m_fSplitRatio` accordingly in `ImwContainer::Dock`). The app's `0.78f` RIGHT gives Files 22 % / Viewer 78 %; `0.32f` BOTTOM on `files` gives Logs 32 % of the left column. (An earlier version of this note had this reversed; `IMWINDOW_GUIDE.md` §5 has the corrected table.)
- **Deferred startup:** anything that measures text with `ImGui::CalcTextSize` (auto-fit, `set_columns`/`set_rows` with auto-fit, layout) requires an active ImGui frame and font. Loading `--file` before the first `OnGui` crashed (AV) in smoke testing; `openStartup` stores the inputs and the first `OnGui` (Files panel draw) calls `loadPaks` / `selectFile`. Keep startup loading inside `OnGui`.
- **DX11 device:** `ImwWindowManagerDX11::InternalInit()` creates `CreateDXGIFactory` + `D3D11CreateDevice(D3D_DRIVER_TYPE_HARDWARE)` (debug layer in `_DEBUG` builds; a MessageBox reports failure and `Init()` returns false). Accessors: `GetDXGIFactory()`, `GetDX11Device()`, `GetDX11DeviceContext()`. `DntApp` stores `ID3D11Device*` (and the context) and uses them to upload the decoded DDS as an `ID3D11Texture2D` + `ID3D11ShaderResourceView`, displayed with `ImGui::Image((ImTextureID)srv, size)`. The 3D `.msh` viewer uses the same device through `MeshRenderer::init(device, context)`: it renders MSH+SKN+ANI into an offscreen RGBA8+D24S8 target (CPU skinning on the UI thread, ~0.45 ms/frame) and the app shows `color_srv()` via `ImDrawList::AddImage` + `InvisibleButton`; `render(camera)` restores/unbinds its own pipeline state so ImGui drawing is unaffected. Do not create a second device.
- **Swap chain / rendering:** `ImwPlatformWindowDX11` creates a DirectComposition-hosted composition swap chain for every non-drag-preview window (`CreateSwapChainForComposition`, `BufferCount=2`, `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL`, `DXGI_FORMAT_B8G8R8A8_UNORM`, `DXGI_SCALING_STRETCH`, `DXGI_ALPHA_MODE_IGNORE`, window with `WS_EX_NOREDIRECTIONBITMAP`; `DCompositionCreateDevice` target/visual), RTV, states, runtime-compiled ImGui shaders (`D3DCompile`), font atlas texture and the ImGui draw renderer; normal frames call single `Present(0, 0)` (no vsync, hence `Sleep(16)`). A grow resize frame in `WM_NCCALCSIZE` resizes (grow-only) and presents the larger frame before the window grows (old window clips it); a shrink/mixed frame is deferred to `WM_SIZE` and presented after the window shrinks (old larger buffer covers the window; no gap). Sync resize frames follow `Present(0,0)` with `SetClip(0,0,w,h)` + `Commit` + `WaitForCommitCompletion` + `DCompositionWaitForCompositorClock` (dynamic `DwmFlush` fallback). The layered drag-preview window keeps the legacy 1-buffer BitBlt swap chain. Extra platform windows (undocked/floating panels) share the main device, shaders and font atlas; each has its own ImGui context/swap chain. Link `dcomp` (`winmm` for precise sleep).
- **Resize fast path:** `ImwPlatformWindow::RepaintNowAtSize(w,h)` paints + `PostPaint` + `Render`s a single platform window synchronously with a size override (`GetSize()` returns the new size even though the HWND still has the old client rect during `WM_NCCALCSIZE`). It is only allowed between frames (no `WithinFrameScope`, no `IsContextSet`); the frame is marked `m_bPaintedSynchronously` so `ImwWindowManager::Paint()` skips the duplicate frame in the same loop iteration, and `ImwWindowManager::WasResizedSynchronously()` tells `app::runApp` to skip `Sleep(16)` so queued resize messages are processed back-to-back at display refresh rate.
- **ImGui backends:** ImWindow implements Win32 input and DX11 rendering itself. `imgui_impl_win32.cpp` / `imgui_impl_dx11.cpp` are **not** compiled into `ImWindow` or `dntools` (only the unused `imgui2` sample exe).
- **App loop:** `mgr.Run(false)` = `PreUpdate()` + `Update()` (message pump, dock actions, `Paint()` → every visible panel's `OnGui()`, status bar, etc.) and returns whether the main platform window still exists; `mgr.Run(true)` = `PreRender()` + `Render()` for each platform window (`ImGui::Render()` + DX11 draw + `Present`). Normal frames call single `Present(0,0)` (no vsync); pacing uses `dntui::precise_sleep` to the current monitor refresh period (re-queried on monitor change/1 s: 100 Hz → ~100 FPS, 60 Hz → ~60 FPS). Idle power saver: after 1 s without input and no continuous 3D/ACT/job work (or when minimized), target drops to 5 FPS with `MsgWaitForMultipleObjectsEx(...QS_INPUT...)`. Iterations that performed a synchronous resize frame skip the sleep (the resize frame waited on commit completion/compositor clock) and the next resize message is processed immediately.
- **Clipboard:** ImWindow/EasyWindow do not provide clipboard callbacks; `dntui::install_win32_clipboard_all(mgr)` installs UTF-8 ⇄ `CF_UNICODETEXT` callbacks on the main and every secondary context (Ctrl+C in grid/text, Ctrl+V paste work; `ui_smoke` verifies copy).
- **Global chrome:** `AppMenu : ImwMenu(0, false)` (File / View / Help), `AppToolBar : ImwToolBar(0, false)` (Open PAKs, Open Folder, Pack…, Repack…, Close All), `AppStatusBar : ImwStatusBar(0, false)` (counts/current viewer/name). Constructed after `Init()` and before the first `Run()`; owned by the manager.
- **Panels:** `FilesPanel`, `ViewerPanel`, `LogPanel` derive from `ImwWindow` with `SetClosable(false)` and forward `OnGui()` to `DntApp::drawFilesPanel/drawViewerPanel/drawLogPanel`. `DntApp` owns all state (workspace, DNT table/view/grid, text view, DDS image/texture, mesh scene + `MeshRenderer` + camera + texture cache, job state, dialogs). See `IMWINDOW_GUIDE.md` §12–§13 for the component APIs and wiring examples (the guide's example panels predate the integrated single `ViewerPanel` dispatch, but the hooks are the same).
- **Worker threads:** pack/repack jobs (`std::thread`) and `DntRelations::warmUpAsync` post results via atomics/mutex polled in `OnGui` (`pollJob`) and log with `dntui::app_log()`. Never call ImGui from a worker thread.

## 3. Adding sources to CMake

Build tree: `build-release` (Ninja). Any change to `CMakeLists.txt` is picked up automatically on the next `cmake --build build-release`.

**a) Add a `.cpp` to the executable** — extend `add_executable(dntools ...)` (all current `src/ui`, `src/pak`, `src/dnt` and `src/viewers` sources are already listed; e.g. for a future runtime effect module):
```cmake
add_executable(dntools
    src/main.cpp
    ...
    src/viewers/effect_system.cpp   # example for a new file
)
```
Headers are optional in the list. Paths are relative to the root `CMakeLists.txt`.

**b) Add a module include directory** (only needed if a module has its own sub-root):
```cmake
target_include_directories(dntools PRIVATE ${CMAKE_SOURCE_DIR}/src/dnt)
```
`${CMAKE_SOURCE_DIR}/src` is already included, so `"pak/..."`, `"dnt/..."`, `"ui/..."`, `"viewers/..."` resolve as-is.

**c) Recommended: core library + CMake test targets** (the tests currently build standalone):
```cmake
add_library(dnt_core STATIC
    src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp src/pak/pak_io.cpp
    src/pak/pak_writer.cpp src/pak/pak_repacker.cpp src/pak/pak_tool.cpp
    src/dnt/dnt_table.cpp src/dnt/uistring.cpp src/dnt/dnt_relations.cpp src/dnt/dnt_view.cpp src/dnt/dnt_export.cpp
    src/viewers/dds.cpp src/viewers/msh.cpp src/viewers/skn.cpp src/viewers/ani.cpp src/viewers/skeleton.cpp
    src/viewers/material.cpp src/viewers/act.cpp src/viewers/act_library.cpp src/viewers/effect.cpp src/viewers/mesh_renderer.cpp
    src/viewers/effect_system.cpp
    src/audio/audio_decode.cpp src/audio/audio_player.cpp src/audio/act_audio.cpp)
target_include_directories(dnt_core PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(dnt_core PUBLIC libdeflate_static)

add_executable(dntools src/main.cpp
    src/ui/app.cpp src/ui/app_state.cpp src/ui/theme.cpp src/ui/file_dialog.cpp   # list every UI .cpp explicitly
    src/ui/text_view.cpp src/ui/dnt_grid.cpp src/ui/log_view.cpp src/ui/platform_win32.cpp)
target_link_libraries(dntools PRIVATE dnt_core ImWindow d3d11 dxgi d3dcompiler ole32)

enable_testing()
add_executable(pak_core_test test/pak_core_test.cpp)
target_link_libraries(pak_core_test PRIVATE dnt_core)
add_test(NAME pak_core_test COMMAND pak_core_test)
```
Test sources must not include `src/main.cpp`; `ui_smoke` links ImGui sources directly (no ImWindow). `mesh_renderer_test` additionally links `d3d11 dxgi d3dcompiler uuid` and needs a DX11 device (hardware, WARP fallback). Fixture paths should be passed as arguments or resolved relative to `J:\dntool\test\...`.

**d) Link libraries:** already linked: `ImWindow` (pulls in `imgui`, EasyWindow, JsonStthm), `d3d11`, `dxgi`, `dcomp`, `d3dcompiler`, `winmm` (timeGetDevCaps/timeBeginPeriod for precise sleep), `libdeflate_static`, `ole32` (COM for file dialogs). `DwmFlush` is loaded dynamically from `dwmapi.dll` (no import). Possibly needed later: `windowscodecs` (WIC), `gdi32`/`user32` (already via ImWindow/EasyWindow), `dxguid` only if referenced.

**e) libdeflate:** link `libdeflate_static`, include `<libdeflate.h>`; use `src/pak/zlib_codec.*` (libdeflate compressor/decompressor handles are not thread-safe; `Compressor` is RAII). Static linking means no `libdeflate.dll` at runtime.

**f) ImGui include path:** `imgui`'s include dirs are private to `ImWindow`; `dntools` gets `Externals/imgui/imgui.h` through the `lib/ImWindow` include dir, or via `src/ui/ui_imgui.hpp` (tries `<imgui.h>` then the relative path).

Do not modify `lib/libdeflate`; the five patched spots in `lib/ImWindow` (font hook in `ImwConfig.h`/`ImwWindowManager.cpp`, main-window close + close callback in `ImwWindowManager.h/.cpp`, visible splitters in `ImwContainer.cpp`, EasyWindowWin32 480×320 resize minimum + icon resource + `OnNcCalcSize`/`E_FLAG_NO_REDIRECTION_BITMAP` in `Externals/EasyWindow/EasyWindow.h/.cpp`, and the no-flicker composition swapchain/DirectComposition resize path in `ImwPlatformWindowEasyWindow`, `ImwPlatformWindow`, `ImwWindowManager`, `ImwPlatformWindowDX11`, `ImwWindowManagerDX11`) are intentional — keep them.

## 4. Configure, build, run

```powershell
cd J:\dntool

# Configure (once)
J:\cmake\bin\cmake.exe -S . -B build-release -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
# Build (re-run after every change; CMake re-configures automatically when CMakeLists.txt changed)
J:\cmake\bin\cmake.exe --build build-release          # or: J:\sfk\ninja.exe -C build-release dntools

# CLI (headless, no DX11 needed) - console-subsystem twin for scripts/PowerShell capture
.\build-release\dntools-cli.exe help x
.\build-release\dntools-cli.exe ls L:\DragonNest\Resource00.pak
.\build-release\dntools-cli.exe strip-enc in.pak plain.pak
.\build-release\dntools-cli.exe shaders K:\dnshader\DnShaders.dat out_shaders
# dntools.exe (GUI subsystem, PE 2) also accepts CLI args from cmd.exe / redirected handles:
cmd /c ".\build-release\dntools.exe help x > out.txt 2>&1"

# GUI (needs an interactive desktop with a DX11-capable GPU; no console window opens)
.\build-release\dntools.exe
.\build-release\dntools.exe --gui L:\DragonNest --file resource\ext\npctable.dnt
.\build-release\dntools.exe --open L:\DragonNest\Resource00.pak L:\DragonNest\Resource01.pak
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.msh
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.act --anim Skill_ThorHammer
```

- **Do not use `build.bat` from automation** — it ends in `PAUSE`.
- **Build outputs:** Release builds use `-flto=full` (all targets, compile + link) and static linking (`-static -static-libgcc -static-libstdc++`) for `dntools.exe` and `dntools-cli.exe`; a POST_BUILD step runs `llvm-strip -s` on both (no symbols, only Windows system DLL imports; see `CPP_VERIFICATION.md` §22). `resources/app.rc` embeds `app.ico` (launcher icon extracted from the Dragon Nest launcher) in both executables; the patched EasyWindow window class loads it from resource id 1.
- GUI window: title `DNTool - PAK / DNT / DDS viewer`, 1600×900, Files (left 22 %) | Viewer (right 78 %), Logs below Files (32 %). Menu/toolbar: Open PAKs, Open Folder, Pack…, Repack…, Close All / Close all PAKs, Exit; View → "Reset default layout" restores the 22/78 + 68/32 docking. Pack/Repack dialogs run on worker threads; the Repack dialog shows an amber warning ("Backup your files before testing this unless you know what you're doing."). The Logs panel shows `app_log()` output (in-memory only, word wrap ON by default). The Files panel itself has summary + filter + tree only (its action buttons were removed — the toolbar/menu are the single action surface); panel separators are visible (line + grip pill). Closing via title-bar X saves state synchronously and exits with code 0; the next launch with no arguments restores layout, window rect/maximized state and viewer settings, but **does not** reopen the previous PAKs/file (session startup comes only from CLI arguments; legacy `lastPaks`/`lastFile` state keys are ignored).
- `--gui`/`--open`: each non-`--file`/`--anim` argument is a PAK file, or a single directory (loads all `*.pak` inside, sorted). `--file` is a PAK subfile path without leading backslash; looked up case-insensitively (full path first, then file name). `--anim <substr>` selects the first matching animation/action (case-insensitive): in the mesh viewer the first ANI choice/animation whose name contains the substring (falls back to the ANI choice filename) after the mesh scene loads; in the playable ACT viewer the first action containing the substring (`selectActActionByName`, also searching the other compound-playlist child `.act` files and restoring the original child on no match).
- Viewer dispatch by `--file`/selection: `.dnt`/`.ext` → DNT grid; `.dds` → DX11 texture image viewer; `mapdata\Infomation` / `*GridInfo.ini` → EtWorld map/grid viewer (Preview/Structure tabs, 4-layer terrain + static props + water plane, 1,069-grid picker, filterable combo, Unity camera; `src/viewers/etworld.*` + `etworld_scene.*` + `MeshRenderer::set_terrain`); `.msh` → 3D mesh viewer; `.skn` → sibling `.msh` 3D viewer (else text summary); `.act` → **playable ACT viewer** in the 3D viewport (action combo `[i] name (L f, S sig)`, `< Prev`/`Next >`, Play/Pause, Restart, frame slider `/ N f`; compound playlists flattened into a child-`.act` combo; chosen action's linked animation + ACT-driven FX + signal-11 audio; `.msh` from action `.msh`/`.skn` refs → sibling `<act stem>.msh`/`.skn` → best same-folder `.msh` stem prefix; `.ani` matched by normalized `link_ani_name`/action name in explicit `.ani` refs then all `.ani` of the mesh/ACT folder; no mesh → FX/audio only over the action length with nominal empty-scene bounds; full ACT text dump is the fallback for empty/parse-error ACTs; `dntool_act1.png`/`dntool_act2.png`/`dntool_act3.png`/`dntool_act_fxonly.png`); `.dat` → SHD0/SHD1 shader-pack summary in the text view, or metadata + hex preview when not a shader pack; `.ani`/`.eff`/`.ptc` → text summaries; text-like → `TextView`; other → metadata + hex preview. The viewer header offers a **Binary** toggle (DNT/Image/Mesh/ACT) that swaps the body for a shared 64 KiB hex preview (`buildHexPreview()`, true size + truncation note) and `Back to viewer` restores it without touching viewer state. The 3D mesh viewer (`MeshRenderer` + `EffectSystem` + `AudioPlayer`) auto-links sibling `.skn`/`.ani`/`.act`, matches the ACT action (`ACT "<action>" (N signals)`), renders FX, and plays ACT sounds; 3-row toolbar: info+ACT; ANI-file/animation combos, Play/Pause, frame slider (`%.0f` + separate `/ N f`); Wire, Grid, FX, Reset view, Vol 0–100 % (default 10 %), FX stats; viewport background `BG` colour picker (`#333333` default, session-only). Scattered assets (textures, sibling/child ANI/ACT, FX assets) resolve through ranked `Workspace::findAsset` (same lookup rules as the client asset resolver: same dir → parent → extension roots → any, prefix tie-break; cached; 1,219 duplicate DDS basenames in the client; backed by sorted path indexes rebuilt in `Workspace::rebuildIndex`, with an ANI name index + background indexer started on demand). Both 3D viewers share `draw3DControlsRow()`/`draw3DCanvas(fc)`. Camera = Unity Scene view: LMB orbit, RMB FPS look in place (`look_camera`), MMB pan, wheel, WASD/QE fly/strafe (`move_camera`, 60·dt·(Shift?3:1) units), Shift 3×, F reset (works while hovering/dragging even when paused; disabled while typing or with a popup open). Examples: `--gui L:\DragonNest --file resource\char\player\archer\archer.msh` → `6 meshes | 55 bones | SKN ok | 141 animations | 6/6 textures | animated` (448 MB WS, `dntool_gui_mesh.png`); `--gui L:\DragonNest --file resource\char\player\cleric\cleric.skn --anim ThorHammer` → `[13] Cl_Skill1_ThorHammer`, `ACT "Skill_ThorHammer" (173 signals)`, `FX: 18 inst, 72 part, 7 cards` (427 MB WS / 474 MB private, `dntool_gui_thorham.png`).
- FX runtime + audio: `EffectSystem` (`src/viewers/effect_system.*`) is fed by the matched ACT actions and rendered by the `MeshRenderer` FX pass (`FX` toggle); `AudioPlayer` + `ActAudioScheduler` (`src/audio/*`) play signal-11 sounds (decoders stb_vorbis/minimp3/built-in RIFF WAV, `#include`d vendor files, waveOut via `LoadLibrary("winmm.dll")` or headless null pump, offline `render_pcm`). Tests: `test\fx_test.exe` (262 checks), `test\audio_test.exe` (774 checks); `mesh_renderer_test.exe` 303 checks (incl. `look_camera`/`move_camera`).
- The CLI has no DNT commands yet; `shaders <file.dat> [outDir]` is implemented (see above).
- Without a DX11 device a MessageBox reports failure and the process exits; there is no headless GUI mode.
- Tests: standalone exes in `test\` (`pak_core_test.exe`, `dnt_core_test.exe`, `dds_test.exe`, `mesh_test.exe`, `act_test.exe`, `effect_test.exe`, `mesh_renderer_test.exe`, `fx_test.exe`, `audio_test.exe`, `shader_pack_test.exe`, `etworld_test.exe`) and harnesses `persist_test.cpp` (core + ImwWindowManagerDX11 integration, built to `J:\Temp\opencode\persist_build\`), `log_wrap_test.cpp` (`J:\Temp\opencode\dntool_ui_check\build_log_wrap_test.bat`), `test\ui_syntax_check.bat`, `test\ui_smoke.bat`; commands and results in `BUILD.md` and `CPP_VERIFICATION.md`.
- **Perf log:** set `DNTOOL_PERF_LOG=<file>` to append `act_action`, `reload_scene` and `slow_frame` (>20 ms) timing lines; when unset no file is opened.
- **Console behaviour:** `dntools.exe` is a WIN32 GUI-subsystem executable (PE 2) and opens no console window when launched normally; `dntools-cli.exe` is the console-subsystem twin (PE 3). For CLI arguments, `main.cpp` attaches to the parent console or allocates one when output is not redirected, so `cmd /c "dntools.exe help x > out.txt"` works from `cmd.exe` (use `dntools-cli.exe` for PowerShell pipelines).
