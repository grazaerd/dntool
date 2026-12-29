# ImWindow / Dear ImGui / DX11 Guide for DNTool

Practical notes from reading `J:\dntool\lib\ImWindow` (ImWindow + Dear ImGui 1.91.9 + EasyWindow +
DX11 backend) and from building the UI components in `J:\dntool\src\ui`.
Everything here was verified against the sources in this repo; measured numbers come from
`test\ui_smoke.bat` (headless ImGui harness, clang++ 23 `-O2`, no DX11 present step).

> Companion docs: [`IMWINDOW_BUILD.md`](IMWINDOW_BUILD.md) covers project structure and the CMake/build
> plumbing; [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md) holds the C++ test results. Status: the app is integrated
> (`src/main.cpp` + `src/ui/app.*`). Five local `lib/ImWindow` patches are **applied**: Route A font hook (`ImwConfig.h`
> `IMW_CUSTOM_FONTS` + `ImwWindowManager.cpp::Init()`, §9.2 — UI primary is now **Segoe UI** with Malgun Gothic merged
> for Korean-only ranges), main-window close + `SetMainWindowCloseCallback` (§3.4, §11), visible splitters in
> `ImwContainer::Paint` (§5 — 9 px hit area, line + grip pill), EasyWindowWin32 manual borderless resizing
> clamping to a 480x320 minimum with the opposite edge anchored (no window slide when dragging the left/top edge
> past the minimum) plus the window class loading the embedded application icon from resource id 1 (`app.rc`,
> §7), and **no-flicker live resize** (composition swap chain + DirectComposition visual, `WS_EX_NOREDIRECTIONBITMAP`,
> synchronous paint/present from `WM_NCCALCSIZE` before the window adopts the new size, §8.1). `DockWith(..., RIGHT, r)` gives the **new** window the
> share `r` for every orientation (§5 — corrected below); panels no longer inherit `ImwMenu` (§11). The app persists
> layout/window/files/settings via `src/ui/persist.*` (§5, §12.7).

Contents
1. [File map](#1-file-map)
2. [Build & run notes](#2-build--run-notes)
3. [Lifecycle: Init -> Run loop -> Destroy](#3-lifecycle)
4. [ImwWindow and OnGui](#4-imwwindow-and-ongui)
5. [Docking, floating, tabs, layout persistence](#5-docking-floating-tabs-layout-persistence)
6. [Menus, toolbars, status bar](#6-menus-toolbars-status-bar)
7. [Custom frame & title bar paint](#7-custom-frame--title-bar-paint)
8. [DX11 rendering internals](#8-dx11-rendering-internals)
9. [Fonts, Korean glyphs, DPI](#9-fonts-korean-glyphs-dpi)
10. [Input handling & clipboard](#10-input-handling--clipboard)
11. [Pitfalls in the old main.cpp prototype (historical)](#11-pitfalls-in-the-old-maincpp-prototype-historical--fixed-in-the-integrated-app)
12. [src/ui component reference & integration](#12-srcui-component-reference--integration)
13. [Layout / wiring used by the integrated app](#13-layout--wiring-used-by-the-integrated-app)
14. [Verification commands](#14-verification-commands)

---

## 1. File map

| Path | Role |
|---|---|
| `lib/ImWindow/ImWindow/ImwWindowManager.{h,cpp}` | Manager base: Init/Run/Destroy, window registry, dock/float action queue, **Paint()** (builds the per-frame ImGui layout: title bar, menu bar, toolbars, content, status bar), drag & drop docking logic. |
| `lib/ImWindow/ImWindow/ImwWindow.{h,cpp}` | Base class for app panels. `OnGui()` is the only required override. |
| `lib/ImWindow/ImWindow/ImwPlatformWindow.{h,cpp}` | One OS window + optional own ImGuiContext (secondary windows), container, context switching, `Render()`. |
| `lib/ImWindow/ImWindow/ImwContainer.cpp` | Split/tab container tree: tab bar (`c_fTabHeight = 25.f`), splitter dragging, **calls `OnGui()`** inside `BeginChild(GetId(), …, HorizontalScrollbar | AlwaysUseWindowPadding)`, context menus for tabs. |
| `lib/ImWindow/ImWindow/ImwMenu/ImwStatusBar/ImwToolBar.{h,cpp}` | Lightweight base classes that auto-register themselves in the manager's vector. |
| `lib/ImWindow/ImWindowEasyWindow/ImwWindowManagerEasyWindow.cpp` | Base for easy-window managers: custom-frame flag, cursor pos (Win32 `GetCursorPos`), left click (`GetAsyncKeyState`). |
| `lib/ImWindow/ImWindowEasyWindow/ImwPlatformWindowEasyWindow.cpp` | Creates the OS window via EasyWindow, maps EasyWindow keys to ImGui keys, pumps mouse/key/char/focus/drop into `ImGuiIO`. |
| `lib/ImWindow/Externals/EasyWindow/EasyWindowWin32.cpp` | Raw Win32 window + WndProc: message pump (max 10 msgs/frame/window), mouse capture, borderless resize (`WM_NCHITTEST`), `WM_CHAR`, drop files. **Patched:** manual resize clamps to a 480×320 minimum with the opposite edge anchored (§7), the window class loads the embedded application icon from resource id 1, `WM_NCCALCSIZE` fires `OnNcCalcSize` after the maximized inset (§8.1), and `E_FLAG_NO_REDIRECTION_BITMAP` adds `WS_EX_NOREDIRECTIONBITMAP` at window creation. |
| `lib/ImWindow/ImWindowDX11/ImwWindowManagerDX11.{h,cpp}` | DXGI factory (`CreateDXGIFactory1` → `IDXGIFactory2`) + D3D11 device/context (BGRA support) + optional Intel iGPU output (`SyncIntelOutput()`), creates `ImwPlatformWindowDX11`, DX11 title bar (icon + title + min/max/close). |
| `lib/ImWindow/ImWindowDX11/ImwPlatformWindowDX11.cpp` | Composition swap chain + DirectComposition visual (legacy BitBlt swap chain for the drag-preview window), RTV, ImGui shaders (compiled with `D3DCompile` at runtime), dynamic VB/IB, font texture upload, `RenderDrawLists()`, synchronous `WM_NCCALCSIZE` resize+paint+present (§8.1). |
| `lib/ImWindow/Externals/imgui/` | Dear ImGui 1.91.9 (`imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`, `backends/imgui_impl_win32/dx11.cpp` NOT used by ImWindow's build; they are only linked into the unused `imgui2` sample target). |
| `lib/ImWindow/ImwConfig.h` | Includes `imgui.h`, **`imgui_internal.h`**, `JsonStthm.h`; defines `IMW_USE_LAYOUT_SERIALIZATION` and `IMW_CUSTOM_*` hooks — including the applied `IMW_CUSTOM_FONTS(io)` → `::dntui::install_fonts_before_init(io)` font hook. |
| `src/ui/*` | UI components (theme/fonts, file dialogs, text view, DNT grid, log view, clipboard) and the integrated app (`app.{hpp,cpp}` = `DntApp`/panels/menus/jobs, `app_state.{hpp,cpp}` = `Workspace`). |

---

## 2. Build & run notes

* Toolchain: `clang++` (clang 23, target `x86_64-w64-windows-gnu`), C++20, CMake + Ninja.
  `build.bat` runs `cmake -S . -B build-release -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release && cd build-release && ninja`.
* `lib/ImWindow/CMakeLists.txt` builds a static lib `ImWindow` made of:
  * ImWindow core + EasyWindow + DX11 backend + `JsonStthm.cpp`
  * `add_subdirectory(Externals/imgui)` → static lib `imgui` (`imgui.cpp imgui_draw.cpp imgui_tables.cpp imgui_widgets.cpp imgui_demo.cpp`)
  * It also declares an extra executable target `imgui2` (the stock Win32+D3D11 ImGui example from `Externals/imgui/examples`). It is part of the default `ALL` target, so a plain `ninja` in `build-release` builds it too (extra compile/link time for `backends/imgui_impl_win32.cpp` + `imgui_impl_dx11.cpp` + the example `main.cpp`). It is **not** linked into `dntools` and must not be confused with ImWindow's own EasyWindow backends; use `ninja dntools` to skip it.
* Resize frames are presented once and synchronize with the compositor (`SetClip` + `Commit` + `WaitForCommitCompletion` + `DCompositionWaitForCompositorClock` / dynamic `DwmFlush`); normal frames keep `Present(0,0)` + monitor-refresh precise sleep.
* `dntools` links `ImWindow d3d11 dxgi dcomp d3dcompiler winmm libdeflate_static ole32`; all project `Sleep` calls now use `dntui::precise_sleep` (`src/ui/precise_sleep.cpp`) directly. `ole32` is needed by `IFileOpenDialog`/`IFileSaveDialog` (`src/ui/file_dialog.cpp`); `winmm` by `timeGetDevCaps`/`timeBeginPeriod` in precise sleep.
* Include paths: `target_include_directories(dntools PRIVATE ${imwindow})` is already set, so `#include "ImWindow/ImwWindowManager.h"`, `#include "ImWindow/ImwWindow.h"`, `#include "ImWindowDX11/ImwWindowManagerDX11.h"` work. The `imgui` include directory is **PRIVATE** to the `imgui` target and does **not** propagate; `src/ui/ui_imgui.hpp` resolves `imgui.h` via `-I …/Externals/imgui` if present, otherwise via the relative path `../../lib/ImWindow/Externals/imgui/imgui.h`. If you add `-I lib/ImWindow/Externals/imgui` explicitly, both work. `CMakeLists.txt` also adds `${CMAKE_SOURCE_DIR}/src`, so app code includes `"ui/theme.hpp"`, `"pak/pak_core.hpp"`, `"dnt/dnt_table.hpp"`, `"viewers/dds.hpp"`.
* The UI components are integrated in `CMakeLists.txt`: `add_executable(dntools ...)` lists `src/main.cpp`, `src/ui/app.cpp`, `app_state.cpp`, `theme.cpp`, `file_dialog.cpp`, `text_view.cpp`, `dnt_grid.cpp`, `log_view.cpp`, `platform_win32.cpp`, `persist.cpp`, all `src/pak/*` core sources (incl. `shader_pack.cpp`), all `src/dnt/*` sources and all `src/viewers/*` sources (`dds`, `msh`, `skn`, `ani`, `skeleton`, `material`, `act`, `act_library`, `effect`, `mesh_renderer`). Add any new `.cpp` there explicitly.
* ImGui build flags: `imconfig.h` is stock (no `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`), so both the bool `BeginChild` overload used by ImWindow and the modern `ImGuiChildFlags` API used by `src/ui` compile. `IMGUI_DEFINE_MATH_OPERATORS` is defined only in some ImWindow `.cpp` files (ImwWindowManager.cpp, ImwPlatformWindow.cpp, ImwWindowManagerDX11.cpp), not globally — don't rely on `ImVec2 operator+` in your own code unless you define it yourself.
* `ImTextureID` is `ImU64`; `ImDrawIdx` is `unsigned short` (16-bit) and the DX11 renderer passes `VtxOffset`/`IdxOffset` to `DrawIndexed`, so large draw lists are fine.
* **The old `src/main.cpp` prototype has been replaced** by the integrated entry (`argv` dispatch in `src/main.cpp` + `app::runApp` in `src/ui/app.cpp`, using `"ImWindow/..."` includes and never calling `ImGui::Shutdown()`). Section 11 keeps the old pitfalls as a checklist; all are fixed in the integrated app.

---

## 3. Lifecycle

### 3.1 `ImwWindowManagerDX11 mgr(true);` — the `true` means custom frame

Constructor chain: `ImwWindowManagerDX11(bool bCustomFrame)` → `ImwWindowManagerEasyWindow` (sets `m_bCustomFrame`, disables ImWindow's own self-managed title bar) → `ImwWindowManager`. The manager registers itself as the singleton `ImwWindowManager::GetInstance()` (`s_pInstance = this`).

### 3.2 `mgr.Init()` — exactly what happens, in order

1. `m_pImGuiContext = ImGui::CreateContext(); ImGui::SetCurrentContext(...)`.
2. `InternalInit()` → DX11 override: `CreateDXGIFactory`, `D3D11CreateDevice(HARDWARE)` → `m_pDXGIFactory`, `m_pDX11Device`, `m_pDX11DeviceContext`. On failure a `MessageBox` is shown and `Init` returns false.
3. `io.IniFilename = NULL;` (no `imgui.ini`).
4. **Fonts** (`ImwWindowManager.cpp`, `Init()`), with the Route A hook **applied**:
   ```cpp
   if (io.Fonts->Fonts.size() == 0)
   {
   #ifdef IMW_CUSTOM_FONTS
       IMW_CUSTOM_FONTS(io);         // dntui::install_fonts_before_init: Segoe UI + Malgun merged + Consolas
   #else
       io.Fonts->AddFontDefault();   // ProggyClean 13px, Latin only, no Hangul
   #endif
       io.Fonts->Build();
   }
   ```
   `IMW_CUSTOM_FONTS(io)` is defined in `lib/ImWindow/ImwConfig.h` as `::dntui::install_fonts_before_init(io)`, so the app fonts become `Fonts[0]` and are baked into the atlas before the DX11 texture exists (section 9.2).
5. `CreatePlatformWindow(MAIN, NULL)` → `ImwPlatformWindowDX11`:
   * EasyWindow window `"ImwPlatformWindowEasyWindow"`, 800×600, style `E_STYLE_BORDERLESS_RESIZABLE` (custom frame), flags `CATCH_ALT_KEY | ACCEPT_FILES_DROP | ALWAYS_CAPTURE_MOUSE_ON_CLICK | NO_REDIRECTION_BITMAP` (the last for the composited DX11 windows; not for the layered drag preview).
   * Compiles the ImGui VS/PS (`vs_4_0`/`ps_4_0`) via `D3DInclude`, creates input layout, constant buffer, blend/rasterizer (scissor) state.
   * Creates a `IDXGISwapChain1` via `CreateSwapChainForComposition` (`BufferCount=2`, `FLIP_SEQUENTIAL`, `DXGI_FORMAT_B8G8R8A8_UNORM`, `DXGI_ALPHA_MODE_IGNORE`) and binds it to an `IDCompositionVisual` root on the HWND (`DCompositionCreateDevice(NULL, IID_IDCompositionDevice)` — see §8.1); creates the RTV. The layered drag-preview window keeps the legacy 1-buffer BitBlt chain.
   * `RegenFontTexture(nullptr)` → `io.Fonts->GetTexDataAsRGBA32()` (builds the atlas if needed), creates the font `ID3D11Texture2D`/SRV/sampler, sets `io.Fonts->TexID = (ImTextureID)m_pDX11FontTextureView`.
   * `Show(true)`.
6. `CanCreateMultipleWindow()` is `true` for DX11 → creates the **drag preview** window (`E_PLATFORM_WINDOW_TYPE_DRAG_PREVIEW`, style `WS_POPUP`, alpha 128, own ImGuiContext sharing the font atlas, own swap chain). It is shown while a tab is dragged outside dock areas.
7. Secondary (floating) windows are created lazily by `Float()` / dragging a tab out: each is a new `ImwPlatformWindowDX11` with its own `ImGuiContext` (created with `ImGui::CreateContext(global->IO.Fonts)`, i.e. **shared font atlas, separate IO/Style**) and its own swap chain. `ImwPlatformWindow::SetContext(true)` copies the global style into the window's context before painting, and `RestoreContext(true)` copies the (possibly modified) style back.

After `Init()` returns the main context is current and **no frame is in progress** — this is the right place for `apply_theme()`, `apply_window_manager_theme(mgr)`, `install_win32_clipboard_all(mgr)`, `SetMainTitle` and `SetSize` (all done in `app::runApp`, `src/ui/app.cpp`). Fonts are already loaded in step 4 (Route A); `install_fonts(mgr)` (Route B) is only the fallback when the hook is not compiled in.

### 3.3 `mgr.Run(false)` and `mgr.Run(true)`

The app loop is:

```cpp
while (true) {
    if (!mgr.Run(false)) break;
    if (!mgr.Run(true)) break;
    ... // monitor-refresh pacing with precise_sleep + idle power saver (details below)
}
```

* `Run(false)` = **update + simulate** (resets `m_bSynchronousFrame`):
  * `PreUpdate()`: for main, drag preview and each secondary window → `EasyWindow::Update()` (pumps up to 10 pending messages per window: `PeekMessage(PM_NOREMOVE)` + `GetMessage/TranslateMessage/DispatchMessage`), syncs `io.KeyCtrl/KeyShift/KeyAlt`, sets the OS cursor from the ImGui mouse cursor.
  * `Update()`:
    1. `UpdatePlatformwWindowActions()` — show/hide/maximize/minimize/position/size/destroy; a queued DESTROY of the main window calls `Destroy()`.
    2. `UpdateDockActions()` — applies `Dock/DockWith/DockTo/Float/UnDock` requests queued since the last frame.
    3. `UpdateOrphans()` — windows created with `new` but not docked are auto-docked (`DockToBest`, or floated if multiple windows are supported).
    4. Deferred deletes (`Destroy()`ed windows/menus/status bars/toolbars/secondary platform windows) — deleting an `ImwWindow` here calls `RemoveWindow`, which asserts `m_pCurrentPlatformWindow == NULL`; that is why you must never `delete` an `ImwWindow` yourself during a frame, use `pWindow->Destroy()`.
    5. `UpdateDragWindow()` (tab dragging / drop highlight).
    6. `Paint()` for main, drag preview and every secondary window, then `PostPaint()` (drop highlight overlay via foreground draw list, 1px window border).
  * Returns `m_pMainPlatformWindow != NULL` (false after a main-window close was processed).
* `Run(true)` = **render**: `PreRender()`, then for every platform window with `m_bNeedRender`: `pWindow->Render()` → switch context, `ImGui::Render()`, `RenderDrawLists(GetDrawData())` (DX11: clear, upload VB/IB, draw, `Present(0,0)` — **no vsync**, paced by the loop's monitor-refresh `precise_sleep` / compositor waits on resize), `RestoreContext()`. `PostRender()`.
* **Synchronous resize frames (§8.1):** `WM_NCCALCSIZE` (dispatched during `PreUpdate`'s message pump, i.e. between ImGui frames) calls `OnBeforeClientSize`. Grow resizes (grow-only buffer) and calls `RepaintNowAtSize(w,h)` before the window grows (old smaller window clips the larger visual). Shrink/mixed sets `m_bPendingDeferredResize` and returns; `WM_SIZE` → `OnClientSize` calls `RepaintNowAtSize(w,h)` after the window shrank (the larger old buffer covers the window in between, so no transparent strip is exposed). `Paint()` skips that window in the same `Update()` (already painted) and `WasResizedSynchronously()` lets the app skip the frame sleep, so queued resize messages are processed back-to-back paced by `WaitForCommitCompletion` + `DCompositionWaitForCompositorClock`.
* **Precise `Sleep` + dynamic monitor pacing + idle power saver:** all project `Sleep` calls were replaced with `dntui::precise_sleep(seconds)` (`src/ui/precise_sleep.cpp`: `CreateWaitableTimerExW(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)` short waits + `QueryPerformanceCounter` spin; per-thread timer; legacy fallback omitted; `precise_sleep(0.016)` ≈ 16.000 ms; `winmm` linked for `timeBeginPeriod`). `runApp` queries the main window's monitor (`ImwPlatformWindow::GetWindowHandle()` → `window_monitor`/`window_refresh_rate_hz`: `MonitorFromWindow` + `GetMonitorInfoW` + `EnumDisplaySettingsW`; re-queries on monitor change and once per second) and sleeps to `1/refreshHz` with a frame deadline (100 Hz monitor → ~100 FPS; moving the window to a 60 Hz monitor at runtime → ~60 FPS; verified with MSI Afterburner/RTSS OSD: 96 FPS / 9.9 ms on DISPLAY2 100 Hz, 58 FPS / 16.4 ms after moving to DISPLAY1 60 Hz). Idle power saver (local Dear ImGui 1.91.9 has no built-in `EnablePowerSavingMode` flag): after 1 s without input (mouse position/buttons/wheel/keys/text-input hash) and with `DntApp::wantsContinuousFrames()` false (no 3D mesh/ACT playback, no pack/repack job), or when minimized, the loop targets 5 FPS and blocks in `wait_for_message_or_timeout` (`MsgWaitForMultipleObjectsEx(..., QS_INPUT, MWMO_INPUTAVAILABLE)`); any input wakes it immediately (verified: idle OSD 5 FPS / 201 ms, mouse move resumes full refresh).

`Paint()` always marks the platform window `m_bNeedRender = true`, so with the classic loop every iteration renders. The app loop paces to the current monitor's refresh rate with `dntui::precise_sleep` (high-resolution waitable timer + QPC spin) and drops to 5 FPS when idle (1 s no input, no continuous 3D/ACT/job work).

### 3.4 Shutdown

* Clicking the custom title-bar **X** → `ImwPlatformWindowEasyWindow::OnClose` → `ImwPlatformWindow::OnClose` → `ImwWindowManager::OnClosePlatformWindow`. **Patched behaviour (DNTool):** the **main** platform window is always allowed to close (its docked Files/Viewer/Logs panels are `SetClosable(false)`, so stock ImWindow would refuse), and `OnClosePlatformWindow` invokes `m_oMainWindowCloseCallback` (registered via `SetMainWindowCloseCallback`) **before** queuing DESTROY so the app can save state synchronously while the window is still alive. Secondary windows still respect unclosable panels and close independently; their docked windows are destroyed with them. The DESTROY action itself is processed in the next `Run(false)` (that is why a save in the loop body would be too late for the title-bar X).
* Next `Run(false)` → `Destroy()`: deletes auto-deleted menus/status bars/toolbars, deletes DragPreview, all platform windows (each container's destructor **deletes the ImwWindow objects inside it**), calls `InternalDestroy()` (releases DXGI/D3D11), destroys the ImGui context. `m_pMainPlatformWindow` becomes NULL → `Run(false)` returns false → the loop ends.
* Leaving `main` then runs `~ImwWindowManagerDX11` → `Destroy()` again (no-op because the main platform window is already NULL, but it clears menus etc.), then `s_pInstance = 0`.
* **Do not call `ImGui::Shutdown()` / `ImGui::DestroyContext()` yourself** — the manager owns the context.

---

## 4. ImwWindow and OnGui

```cpp
class PakPanel : public ImWindow::ImwWindow {
public:
    PakPanel() { SetTitle("Files"); }          // title shown in tab + OS window title
    void OnGui() override { /* ImGui calls, valid only here */ }
};
```

* `ImwWindow(EWindowMode mode = E_WINDOW_MODE_NORMAL)` — protected ctor; registers the window in the manager. Modes:
  * `NORMAL`: dockable / tabbable.
  * `ALONE`: split as a special window (always alone in its pane; other windows can still be docked around it).
  * `PLACEHOLDER`: drop target placeholder (sample).
* Lifecycle: created with `new` → orphan → docked by `Dock/DockWith` (applied next `Update`) or auto-docked by `UpdateOrphans`. `Destroy()` requests deferred deletion (and removes it from containers). The manager/containers delete docked windows at shutdown.
* `OnGui()` is called **once per frame while the window is the active tab of its container**, from `ImwContainer::Paint()`:
  ```cpp
  ImGui::BeginChild(pActiveWindow->GetId(), ImVec2(0, 0), false,
                    ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysUseWindowPadding);
  ...
  pActiveWindow->OnGui();
  ImGui::EndChild();
  ```
  Consequences:
  * You are inside an ImGui **child window** whose content size is `GetContentRegionAvail()`; a horizontal scrollbar appears automatically if any item is wider than the pane (it eats height), so size widgets to `GetContentRegionAvail()`.
  * Window padding = `style.WindowPadding` (our theme: 8×6). `IsFillingSpace()` zeroes padding for the active window.
  * Widget IDs are scoped to the child window whose ID is the ImwWindow's numeric id (`GetId()` / `GetIdStr()`), so different ImwWindow instances don't collide; inside one panel use `PushID`/unique ids (our widgets take an `id` string; e.g. `view.draw("##tv")`, `grid.draw("##grid")`).
  * Only the visible tab of a container gets `OnGui()` — hidden tabs are not called. Do heavy lazy work when a panel becomes visible, or keep state updates outside OnGui.
  * `OnGui()` is only valid between `NewFrame`/`Render`; never call ImGui functions from worker threads. If a worker thread finishes loading, store the result behind a mutex/atomic and consume it at the top of `OnGui()`.
* Other virtuals: `OnContextMenu()` (tab right-click popup, called inside `BeginPopupContextItem("TabMenu")` — use `ImGui::MenuItem/Selectable`), `OnDropFiles(int count, char** files, const ImVec2& pos)` (EasyWindow delivers ANSI paths + drop point), `GetParameters/SetParameters` (layout serialization).
* `SetClosable(false)` prevents closing the tab and blocks closing the platform window that holds it.
* `GetLastPosition()/GetLastSize()` = screen-space rect of the content child from the last paint.

---

## 5. Docking, floating, tabs, layout persistence

```cpp
mgr.Dock(window, E_DOCK_ORIENTATION_CENTER, 0.5f);                 // into main platform window
mgr.DockWith(window, withWindow, E_DOCK_ORIENTATION_RIGHT, 0.22f); // relative to withWindow's container
mgr.DockTo(window, E_DOCK_ORIENTATION_TOP, 0.3f, container, position); // low level
mgr.Float(window, ImVec2(x, y), ImVec2(w, h));                      // own borderless OS window
mgr.UnDock(window);
mgr.FocusWindow(window);                                            // activate tab / bring to front
```

All of these only **queue** a `DockAction`; it is applied at the next `Run(false)`. Multiple calls before the first frame are fine and are processed in order. Ratios must satisfy `0 < ratio < 1` (`ImwContainer::Dock` asserts). Orientation details:

| Orientation | Result | What `fRatio` means |
|---|---|---|
| `CENTER` | Add as tab in the same container (asserts if the container is already split — use it on unsplit containers or via `DockWith(..., CENTER)` onto a tabbed window) | ignored |
| `TOP` / `LEFT` | New window goes to split[0] (top/left, `m_fSplitRatio = fRatio`), existing windows to split[1] | fraction given to the **new** window |
| `BOTTOM` / `RIGHT` | Existing windows stay in split[0], new window goes to split[1] (bottom/right, `m_fSplitRatio = 1 - fRatio` so split[1] gets `fRatio`) | fraction given to the **new** window |
| `E_WINDOW_MODE_ALONE` | gets its own split side against the rest | like above |

So `DockWith(out, main, E_DOCK_ORIENTATION_RIGHT, 0.7f)` gives `out` 70% on the right and leaves `main` 30% on the left: `fRatio` is always the **new** window's share. Verified in `ImwContainer::Dock` / `Paint`: `RIGHT`/`BOTTOM` store `m_fSplitRatio = 1 - fRatio` because split[0] is the existing window, and `Paint` gives split[0] `m_fSplitRatio` of the space. The integrated app relies on this: `DockWith(viewer, files, RIGHT, 0.78f)` → Files 22% | Viewer 78%; `DockWith(log, files, BOTTOM, 0.32f)` → Files 68% | Logs 32% of the left column. (An earlier version of this guide had the ratio reversed.)

Other facts:

* Each container paints a tab bar (height 25 px) when it holds ≥ 2 windows (or a dragged tab); tabs show the window title; active tab text uses `ImGuiCol_Text`; colors come from `Config` (`apply_window_manager_theme` sets CUSTOM: normal `#1f1f1f`, active `#2e2e2e`, border `#171717`).
* Tab interactions (in `ImwContainer`): click = activate; middle-click = close (if closable); right-click = popup with Close / Dock to → submenu of all windows/platforms / Float; drag = `StartDragWindow` (a drag preview OS window follows the cursor). While dragging, the best dock target is highlighted (left/right/top/bottom border zones 25% of the content area → split; center/inside a container → tab; drag onto a tab area reorders; drop on empty space → `Float` if multiple windows are supported, else re-dock).
* Splits are resized by dragging the separator between panes. **Patched paint (`ImwContainer::Paint`):** `iSeparatorSize` is **9 px** (was 5); after the invisible dragger item a visible full-length **1.5 px line `#666666`** is drawn (2 px `#5b9bd5` on hover, 2 px `#9fd0ff` while dragging) plus a centered **44 px grip pill** (`#9a9a9a`, blue on hover/drag) for both horizontal (top/bottom split) and vertical (left/right split) separators, with `ResizeNS` / `ResizeEW` mouse cursors. `Config::m_bVisibleDragger` stays `false` (the stock dragger button remains invisible).
* Floating windows: new OS window, own swap chain, own ImGui context (shared font atlas), title bar = app title + " - " + active tab title, taskbar-less borderless window owned by the main window.
* Layout persistence is compiled in (`IMW_USE_LAYOUT_SERIALIZATION` is defined in `ImwConfig.h`):
  ```cpp
  ImwString layout;
  mgr.SaveLayoutToString(layout);          // or SaveLayoutToFile("layout.json")
  mgr.LoadLayoutFromFile("layout.json");   // recreates containers/tabs/platform windows
  ```
  To restore, every window must already exist (matched by `GetId()` / tab order — ids are assigned sequentially by construction order, so construct windows in the same order) or you register `ImwWindowManager::ClassNameFunctions` (`GetClassName`, `CanCreateWindowByClassName`, `CreateWindowByClassName`) via `SetClassNameFunctions` so `LoadLayoutFromString` can recreate missing windows by class name. **Implemented in the app (`src/ui/persist.*`, §12.7):** `runApp` loads `state.json` with `load_state`, registers the class-name factory (`Files`/`Viewer`/`Logs`) via `SetClassNameFunctions`, calls `apply_state` (which restores `layout` verbatim — `SaveLayoutToString(false)` JSON — and applies the clamped window rect/maximized flag) **before** the first `Run()`; if no layout is restored it creates the panels and applies the default dock (0.78 / 0.32). Saving uses `capture_state` (`SaveLayoutToString` + window rect/maximized) + `save_state` from `persistNow`, triggered by the main-window close callback (synchronous, window still alive), on maximize/restore transitions, every 1 s, and on `IsExiting()`. Unknown panel classes fall back to the default layout.

---

## 6. Menus, toolbars, status bar

All three are **singletons owned by the manager** (not per-window); their constructors register `this` with `ImwWindowManager::GetInstance()`, so they must be created **after** `Init()` and before the first `Run()`:

```cpp
class AppMenu : public ImWindow::ImwMenu {
public:
    AppMenu() : ImwMenu(0, true) {}        // (priority, auto_deleted)
    void OnMenu() override {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open PAK...", "Ctrl+O")) { /* ... */ }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit")) ImWindow::ImwWindowManager::GetInstance()->Destroy();
            ImGui::EndMenu();
        }
    }
};
```

* **ImwMenu**: `OnMenu()` is called only for the main platform window inside `ImGui::BeginMenuBar()`; write one `BeginMenu("...")/EndMenu()` per menu (multiple ImwMenu objects are ordered by priority, higher first). The menu bar is **auto-hidden** unless the mouse is within 50 px of the top of the window, a popup is open, or the platform window is not showing content; the title bar stays. Auto-deleted menus are deleted by `Destroy()`; there is no `ImwMenu::Destroy()` — keep menu objects alive for the process lifetime.
* **ImwToolBar**: `OnToolBar()` is called for the main platform window inside the main content area, **above** the docked panels, followed by `ImGui::Separator()`. Draw buttons with `ImGui::Button/SmallButton` + `SameLine()`. `Destroy()` removes it via a deferred delete; auto-deleted toolbars are deleted at shutdown.
* **ImwStatusBar**: `OnStatusBar()` is called at the bottom of the main platform window; ImWindow wraps the status bars in `ImGui::Columns(count)` and calls `NextColumn()` after each, so each status bar is a column — put one logical item per status bar. Height = text line height + `Config::m_oStatusBarFramePadding.y*2` (4 px with our theme). `ImwStatusBar` has no `Destroy()`; let the manager delete it (auto-deleted) at exit.
* Don't combine `ImwWindow` and `ImwMenu` in one class like the old prototype (`class MyImwWindow : public ImwWindow, ImwMenu`): every ImwMenu instance is global, so a second instance would add a second menu bar entry; and the window cannot be recreated by itself.

---

## 7. Custom frame & title bar paint

`ImwWindowManagerDX11 mgr(true)`:

* `IsUsingCustomFrame() == true` → EasyWindow style `E_STYLE_BORDERLESS_RESIZABLE`: `WS_OVERLAPPED | WS_SYSMENU | WS_SIZEBOX | WS_MAXIMIZEBOX | WS_MINIMIZEBOX`, no caption, no native frame; EasyWindow handles resize borders manually via `WM_NCHITTEST` (it returns resize codes at the edges using `m_oBorderThickness` computed from `AdjustWindowRectEx`). **Patched EasyWindowWin32:** manual drag-resize clamps to a 480×320 minimum (`c_iMinWidth`/`c_iMinHeight`) with the opposite edge anchored, so dragging the left/top edge past the minimum stops at the minimum instead of sliding the window; the window class loads the embedded launcher icon from resource id 1 (`LoadImage(wc.hInstance, MAKEINTRESOURCE(1), …)` for big/small icons, `IDI_APPLICATION` fallback for test executables without the resource).
* `ImwWindowManagerDX11::GetTitleBarHeight()` = `WindowPadding.y + FramePadding.y*2 + max(font_size, 21)`. With the DNT theme (padding 6, frame padding 4, font 15): **35 px**.
* `Paint()` draws (per platform window, inside `ImGui::Begin("ImWindow", …, NoTitleBar|NoResize|NoMove|NoCollapse|NoSavedSettings|NoScrollbar|NoScrollWithMouse|NoBringToFrontOnFocus)` with rounding/padding temporarily zero):
  1. Title bar child `##ImWindowTitle` (35 px) → `ImwWindowManagerDX11::PaintTitleBar`:
     * draws the small 20×20 "ImWindow" icon with `ImDrawList` primitives;
     * then `ImwWindowManager::PaintTitleBar`: title text (`GetMainTitle()`; secondary windows show app title + " - " + active tab), a dummy to fill, then three 24 px buttons `##Minimize`, `##Maximize`, `##Close` drawn as vector glyphs. Clicking calls `pPlatformWindow->SetWindowMinimized/Maximized/OnClose()`. Close button uses red hover colors. Hover sets `m_eHoveredArea` (platform window) which EasyWindow's `BorderlessHoveredArea` callback returns as `E_HOVEREDAREA_*` → `WM_NCHITTEST` returns `HTMINBUTTON/HTMAXBUTTON/HTCLOSE/HTCAPTION` (native snap layouts on Win11 hover work through these hit codes).
     * Draggable area: `ImGui::ButtonBehavior` on the title region (excluding the 3 buttons); while held, `pPlatformWindow->Moving(...)` moves the window via `GetCursorPos`/`SetPosition` (the whole window is dragged by the OS, not by ImGui). Double-click on the title bar toggles maximize.
  2. `##ImWindowMain` child (the rest of the client area): menu bar (main window, auto-hidden), then `##ImWindowContent` (height `-statusbar`): toolbars (main only) + `##ImWindowContentSub` → `PaintContainer()` → docked panels; then status bar child at the bottom (main only).
  3. `PostPaint` → `OnOverlay()` draws a 1 px border around each window (`ImGuiCol_Border`).
* The OS window title is refreshed (`RefreshTitle()`) whenever the active tab of a floating/main window changes.
* Because the title bar is ImGui content, `ImGui::GetIO().DisplaySize` equals the **client** size (including the title bar area). `GetMainPlatformWindow()->SetSize(w, h)` sets the client size (EasyWindow `SetSize(w,h,true)`); use `SetPosition(x,y)` for the client top-left.
* `GetTitleBarHeight()` uses `ImGuiContext::FontSize` of the main context; if you later change the font size, the title bar follows automatically.

---

## 8. DX11 rendering internals

* `ImwPlatformWindowDX11::RenderDrawLists(ImDrawData*)`:
  * clears the RTV with hard-coded `{0.4, 0.4, 0.4, 1}` (the ImGui windows themselves cover the whole client area with `ImGuiCol_WindowBg`);
  * grows dynamic vertex/index buffers (`D3D11_MAP_WRITE_DISCARD`), copies all `CmdLists` Vtx/Idx buffers contiguously (16-bit indices + `IdxOffset`/`VtxOffset` per command);
  * orthographic projection constant buffer (`DisplaySize`);
  * **backs up** viewports/scissors/RS/BS/shader resources/samplers/shaders/CBs/IA state and restores them after drawing (`BACKUP_DX11_STATE`);
  * per command: `UserCallback` if set, else `PSSetShaderResources(0, 1, (ID3D11ShaderResourceView**)&pCommand->TextureId)`, scissor = clip rect, `DrawIndexed`;
  * `Present(0, 0)` (no vsync; writes the current back buffer; composition/buffer handling in §8.1).
* **Textures / `ImGui::Image`**: the pixel shader samples `Texture2D texture0 : register(t0)` and the renderer binds `ImTextureID` directly as an `ID3D11ShaderResourceView*`. So to display a texture: create an SRV and call
  ```cpp
  ImGui::Image((ImTextureID)(intptr_t)srv, ImVec2(w, h));               // 1.91.9: no tint/border args
  // or tinted, with a border/layout:
  ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)srv, p_min, p_max, ImVec2(0,0), ImVec2(1,1), IM_COL32_WHITE);
  ```
  D3D11 textures have the origin at top-left and ImGui UV (0,0) is top-left, so no vertical flip is needed (unlike OpenGL). Don't destroy the texture while a frame referencing it can still be presented.
* **3D viewport**: ImWindow has no ImGui multi-viewport / no docking branch, and `RenderDrawLists` is not designed to render scene geometry before the UI (it clears the RTV itself). Recommended approach: render the 3D scene (mesh preview, DDS preview, etc.) into an **offscreen `ID3D11Texture2D` + RTV (+ depth) + SRV**, then show it with `ImGui::Image` in your panel each frame. Implemented for the 3D mesh viewer: `dnt::viewers::MeshRenderer` renders MSH+SKN+ANI into an offscreen RGBA8 + D24S8 target (`color_srv()` shown via `ImDrawList::AddImage` + `InvisibleButton`); `render(camera)` binds its own pipeline state and unbinds render targets/resources before returning, so it is safe to call from `OnGui` before ImGui's DX11 draw pass. If you need to render directly to the backbuffer, subclass `ImwPlatformWindowDX11` / `ImwWindowManagerDX11` (both `CreatePlatformWindow` and `RenderDrawLists` are virtual) — but that requires linking/overriding the protected factory and is not needed for a textured viewport.
* Getting the device from app code: keep your own `ImwWindowManagerDX11&` reference or cast `static_cast<ImwWindowManagerDX11*>(ImwWindowManager::GetInstance())`; `GetDX11Device()`, `GetDX11DeviceContext()`, `GetDXGIFactory()` are public. If you use `SetContext`/custom rendering outside OnGui, remember `ImwPlatformWindow::SetContext/RestoreContext` are protected.
* Shaders are compiled at runtime with `D3DCompile` → `d3dcompiler` must be linked (it is). On resize `OnBeforeClientSize`/`OnClientSize` call `ResizeSwapChain` (`ResizeBuffers` + recreate the RTV + viewport) and ImGui's DisplaySize follows `GetClientSize()` (or the override during a synchronous resize frame) each frame.
* Font texture: RGBA32, `DXGI_FORMAT_R8G8B8A8_UNORM`, linear wrap sampler; `RegenFontTexture(nullptr)` releases only `m_pDX11FontTextureView` (not the old texture object) — calling it a few times is acceptable, calling it every frame is a leak.

### 8.1 No-flicker live resize (composition swap chain + DirectComposition)

Reference: `bigfatbrowncat/noflicker_directx_window` (originated from the gamedev.net thread by jbatez) and its issue #1. The key trick is to resize the swap chain, draw and present a frame at the new size **before** the window actually adopts the new rectangle (in `WM_NCCALCSIZE`), using a `CreateSwapChainForComposition` flip-model chain hosted by a DirectComposition visual (no GDI redirection surface).

* **Window:** non-drag-preview `ImwPlatformWindowDX11` windows are created with `WS_EX_NOREDIRECTIONBITMAP` (`EasyWindow::E_FLAG_NO_REDIRECTION_BITMAP`). Runtime `SetWindowLongPtr(GWL_EXSTYLE, ex | WS_EX_NOREDIRECTIONBITMAP)` does not stick (verified: stayed `0x110`); it must be in `CreateWindowEx`.
* **Swap chain:** `ImwPlatformWindowDX11::CreateSwapChain()` queries `IDXGIFactory2` from the manager's factory (`CreateDXGIFactory1(IDXGIFactory2)`, device created with `D3D11_CREATE_DEVICE_BGRA_SUPPORT`), creates `DXGI_SWAP_CHAIN_DESC1 { Width, Height, Format=B8G8R8A8_UNORM, BufferCount=2, BufferUsage=RENDER_TARGET_OUTPUT, SwapEffect=FLIP_SEQUENTIAL, Scaling=STRETCH, AlphaMode=IGNORE, Flags=0 }` via `CreateSwapChainForComposition` (STRETCH is required; `DXGI_SCALING_NONE` fails), then `DCompositionCreateDevice(NULL, IID_IDCompositionDevice)` → `CreateTargetForHwnd(hwnd, FALSE)` → `CreateVisual` → `SetRoot` → `SetContent(swapChain)` → `SetClip(0,0,w,h)` → `Commit`. The drag-preview window (WS_POPUP + layered alpha) uses the legacy 1-buffer `CreateSwapChain` BitBlt chain.
* **Grow-only buffer + clip:** the composition swap chain buffer is never shrunk during a drag (`ResizeSwapChain` only reallocates when the requested size exceeds the buffer); `RenderDrawLists` sets the visual clip to the logical `DisplaySize` (`UpdateCompositionClip`). An oversized buffer with a clip to the logical client size keeps the window fully covered in every intermediate state, so no transparent/black strip can open (the failure mode described in compose-rust issue #164 and #1175).
* **Resize path:** `EasyWindowWin32::Proc` `WM_NCCALCSIZE` computes the incoming client size (after the maximized border inset) and fires `OnNcCalcSize` **before returning 0**. `ImwPlatformWindowEasyWindow` forwards it to `OnBeforeClientSize(w,h)`. Guards: composition enabled, has rendered at least once, no ImGui frame in progress (`WithinFrameScope` in either current/target context), not `IsContextSet()`, `w/h > 0`.
  * **Grow** (`w >= clientW && h >= clientH`): `ResizeSwapChain` grows the buffer if needed, then `m_bSynchronousResizePresent = true; RepaintNowAtSize(w,h)` before the window adopts the new rect. The old smaller window clips the larger visual, so no gap is exposed.
  * **Shrink / mixed** (either dimension smaller): set `m_bPendingDeferredResize` + pending size and return without presenting. Windows then commits the smaller window rect and sends `WM_SIZE`; `OnClientSize` sees the pending size, keeps the grow-only buffer (still covering the window), and calls `RepaintNowAtSize(w,h)` synchronously after the rect shrank. This avoids the guaranteed uncovered strip that a smaller visual presented during `WM_NCCALCSIZE` would expose inside the still-larger window (left-edge drag moving right was the repro).
  * `RepaintNowAtSize` overrides `GetSize()` to the new size, runs `Paint()` + `PostPaint()` + `Render()` synchronously for this window. `RenderDrawLists` presents once with `Present(0,0)`; on a sync resize frame it then calls `visual->SetClip(0,0,w,h)`, `Commit()`, `WaitForCommitCompletion()`, and `DCompositionWaitForCompositorClock(0, NULL, 17)` (resolved dynamically from `dcomp.dll`, Win11 21H2+; on older Windows dynamically loaded `dwmapi.dll!DwmFlush`), all before returning (before the rect change for grow; after it for shrink). Normal frames only commit the clip when the logical size changes.
* **Frame pacing:** `RepaintNowAtSize` marks the window `m_bPaintedSynchronously`, so `Paint()` in the same loop iteration skips repainting it; `ImwWindowManager::m_bSynchronousFrame` makes `WasResizedSynchronously()` true and `app::runApp` skips the frame sleep that iteration. Resize messages are processed back-to-back, paced by commit completion + compositor clock. Normal pacing follows the monitor refresh rate via `dntui::precise_sleep` (100 Hz → ~100 FPS, 60 Hz → ~60 FPS), with idle power saver at 5 FPS after 1 s without input (see §3.3).
* **Intel iGPU workaround:** `ImwWindowManagerDX11::InternalInit` scans adapters for VendorId `0x8086` and keeps its first `IDXGIOutput`; `SyncIntelOutput()` calls `WaitForVBlank()` right before the resize present (no-op on AMD/NVIDIA-only systems).
* **Limits / notes:** the composition path requires `dcomp.dll!DCompositionCreateDevice` and `dxgi.dll!CreateDXGIFactory1` (Windows 8+/8.1+ desktop); both are probed dynamically and `WS_EX_NOREDIRECTIONBITMAP` is only requested when present. On older Windows the classic redirection surface + legacy BitBlt swap chain is used (`CreateDXGIFactory` / `IDXGIFactory` fallback), with no static `dxgi.dll` or `dcomp.dll` imports. `dwmapi.dll!DwmFlush` is loaded only as pre-Win11 compositor-clock fallback. `WS_EX_NOREDIRECTIONBITMAP` windows rely on DComp for all pixels (no GDI redirection surface); the layered drag preview is excluded. The primary fix follows `bigfatbrowncat/noflicker_directx_window` plus the compose-rust #164 / #157 / #1175 design (single Present + DComp `SetClip`/`Commit`/`WaitForCommitCompletion` + compositor clock, grow-only buffer, deferred shrink). The UWP `SynchronizedCommit` gist (apkipa) requires XAML Islands / undocumented user32 ordinals + a manifest and is intentionally not used.

---

## 9. Fonts, Korean glyphs, DPI

### 9.1 Why the default font is a problem

`ImwWindowManager::Init()` adds `AddFontDefault()` (ProggyClean, 13 px, ranges `0x20–0xFF`) and calls `io.Fonts->Build()` **before** the main platform window (and therefore the DX11 font texture) is created. DNT `uistring` text is Korean (Hangul syllables U+AC00–U+D7A3) which the default font cannot render. `ImFontAtlas::GetGlyphRangesKorean()` = `0x0020–0x00FF`, `0x3131–0x3163`, `0xAC00–0xD7A3`, `0xFFFD` — note it does **not** include `…` (U+2026), arrows or CJK punctuation, so `src/ui/theme.cpp` adds `0x1100–0x11FF`, `0x2000–0x206F`, `0x2190–0x21FF`, `0x25A0–0x25FF`, `0x3000–0x303F`, `0xFF00–0xFFEF`, `0xFFFD`.

Glyph range pointers handed to `ImFontConfig::GlyphRanges` (or `AddFontFromFileTTF(..., ranges)`) must stay valid for the lifetime of the atlas → `theme.cpp` keeps them in static `ImVector<ImWchar>`s. Also, every ImGui context created by ImWindow for secondary windows **shares the main context's `ImFontAtlas`**, so one atlas must contain all fonts; each context has its own `io.FontDefault` pointer (nullptr → `Fonts[0]`).

### 9.2 Route A (applied in the app): pre-init hook — `IMW_CUSTOM_FONTS` in `ImwConfig.h` + `ImwWindowManager.cpp`

`dntui::install_fonts_before_init(ImGuiIO&)` in `src/ui/theme.cpp` adds:
1. **UI primary font**: `%WINDIR%\Fonts\segoeui.ttf` (Segoe UI) at 15 px with Latin + punctuation/symbols, **merged** (`MergeMode = true`) with `malgun.ttf` for **Korean-only ranges** (Hangul/Jamo/CJK punctuation/fullwidth, **no Basic Latin**) so Segoe UI keeps ASCII — this matters for `\` (U+005C): Malgun Gothic renders it as a **Won sign (₩)**; Hangul still comes from Malgun.
2. **Mono font**: `%WINDIR%\Fonts\consola.ttf` at 15 px with Latin + General Punctuation, **merged** (`MergeMode = true`) with `malgun.ttf` at the same size using Korean-only ranges (no Basic Latin, so Consolas keeps its own glyphs and Hangul falls back to Malgun).
3. If Segoe UI is missing (or `ui_ttf` is overridden), the UI primary falls back to `malgun.ttf`; if no TTF can be loaded → `AddFontDefault()` fallback.

Because it is the first font registered, it becomes `Fonts[0]` → default font in every ImWindow context (main, floating, drag preview) and the atlas is built once (`ImWindow` calls `io.Fonts->Build()` right after the hook, before the DX11 texture upload).

The hook is **applied** in `lib/ImWindow` (keep it — one of the five intentional local `lib/` patches; the others are the main-window close/callback, the visible splitters, the EasyWindowWin32 resize minimum + icon resource, and the no-flicker composition-swapchain resize path, see §3.4, §5, §7, §8.1). The patch in `lib/ImWindow/ImWindow/ImwWindowManager.cpp`, `Init()`:

Before the patch the code read:

```cpp
		// Add default font
		if (io.Fonts->Fonts.size() == 0)
		{
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
```

and now reads:

```cpp
		// Add default font (or application fonts through the optional IMW_CUSTOM_FONTS hook)
		if (io.Fonts->Fonts.size() == 0)
		{
#ifdef IMW_CUSTOM_FONTS
			IMW_CUSTOM_FONTS(io);
#else
			io.Fonts->AddFontDefault();
#endif
			io.Fonts->Build();
		}
```

`lib/ImWindow/ImwConfig.h`, at the end after the imgui includes, now contains (applied):

```cpp
// --- optional application font hook (see research/IMWINDOW_GUIDE.md "Fonts") ---
// Uncomment to let ImWindow::Init() load the DNT fonts (Segoe UI + Malgun / Consolas with Hangul
// ranges) BEFORE the main platform window and its DX11 font texture are created.
namespace dntui { void install_fonts_before_init(ImGuiIO& io); } // defined in src/ui/theme.cpp
#define IMW_CUSTOM_FONTS(io) ::dntui::install_fonts_before_init(io)
```

(If you prefer to keep `ImwConfig.h` free of `dntui` names, add `-DIMW_CUSTOM_FONTS(io)=...` on the command line instead; clang accepts function-like `-D` from the shell with quoting, CMake needs `add_compile_definitions("IMW_CUSTOM_FONTS(io)=::dntui::install_fonts_before_init(io)")` plus a declaration visible in `ImwWindowManager.cpp`. The header approach is simpler.)

In `app::runApp` (`src/ui/app.cpp`) fonts need no explicit call — the hook already ran inside `mgr.Init()`. The start-up sequence is:

```cpp
dntui::apply_theme();                               // dark palette + metrics (global style)
dntui::apply_window_manager_theme(mgr);             // tab colors + dock highlight
dntui::install_win32_clipboard_all(mgr);            // ImWindow has no clipboard backend
mgr.SetMainTitle("DNTool - PAK / DNT / DDS viewer");
mgr.GetMainPlatformWindow()->SetSize(1600, 900);
// fonts are already loaded by the Route A hook inside mgr.Init()
#ifndef IMW_CUSTOM_FONTS
dntui::install_fonts(mgr, dntui::FontOptions{});    // Route B fallback only
#endif
```

Measured with the harness: `add_fonts` ~10 ms (reading the TTFs), `io.Fonts->Build()` ~105–190 ms, atlas **2048×2048** RGBA32, 2 fonts, all Hangul tested (`가`, `한`, `…`) resolvable in both `ui` and `mono`. The integrated app uses this route; `test\ui_smoke.bat` confirms the 2048×2048 Malgun+Consolas atlas.

### 9.3 Route B (no lib edit; fallback — not used by the app)

```cpp
mgr.Init();
dntui::install_fonts(mgr, dntui::FontOptions{});  // before the first Run()!
```

`install_fonts` calls `add_fonts(io)` (appends Malgun + Consolas after the existing ProggyClean `Fonts[0]`), sets `io.FontDefault = ui`, calls `mgr.RegenFontTexture()` (rebuilds the DX11 font texture in place and updates secondary windows' SRV when they are created later), and sets `FontDefault` on every secondary platform window context. Works because `AddFont` invalidates the atlas (`TexReady=false`, `ClearTexData`) and `GetTexDataAsRGBA32()` re-runs `Build()` when pixel data is missing; it must be called while no frame is in progress (Init → before first Run). Limitations: `Fonts[0]` stays ProggyClean, so the transient drag-preview window (its context is private) renders the dragged panel with Latin-only glyphs during the drag; also `RegenFontTexture()` dereferences the drag-preview window and therefore only works with `ImwWindowManagerDX11` (not the base manager, which has no drag window). Calling `install_fonts` again later (e.g. to change font size) should be done between frames and is safe but leaks the previous D3D texture (minor).

### 9.4 Route C / other notes

* No fonts at all: Latin works, Hangul renders as the fallback glyph (missing glyph boxes). Our components adapt (`ellipsis_text()` falls back to `..`).
* Fonts loaded at 15 px: `ImGui::GetTextLineHeight()` = 15, grid default row height 26, header 30, tab 25, title bar 35.
* To reduce atlas memory: `FontOptions::mono_size = 0` reuses the Malgun UI font for cells/text view (one Hangul set instead of two), or `korean = false`. To change sizes: `FontOptions{ .ui_size = 16, .mono_size = 16 }`, or call `install_fonts_before_init_ex(io, ui_px, mono_px)` from your own hook. Consolas + merged Hangul are baked into `Fonts::mono` (used by `DntGrid`, `TextView` text area, `LogView` list) — Latin is monospace, Hangul has proportional Malgun advance (fine).
* `ImGui::PushFont(font)` in 1.91.9 takes one argument; our `push_ui_font()/push_mono_font()/pop_font()` are balanced RAII-friendly helpers that push `nullptr` (default font) when no custom font exists.
* **IME / Korean typing**: EasyWindow has no IMM/IME support (no `ImmAssociateContext`, no `WM_IME_*` handling, no `PlatformSetImeDataFn`); hardware scan-code input plus layout-produced `WM_CHAR` works for Latin, but Korean IME composition will not work in `InputText` (you can paste Korean text via Ctrl+V once clipboard callbacks are installed). Displaying Korean is fully supported.

### 9.5 DPI

* EasyWindow/ImWindow never call `SetProcessDpiAwareness`/`SetProcessDPIAware` and there is no application manifest → the process is **DPI-unaware** by default. At 125%/150% scaling Windows bitmap-stretches the window (blurry, but everything scales proportionally and mouse coordinates stay consistent). Nothing breaks; it just looks soft.
* If you want crisp rendering: call `SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` (or `SetProcessDPIAware()`) **as the very first statement in `main`**, before constructing the manager, then scale UI metrics by `dpi = GetDpiForSystem()/96.0` (or `GetDpiForWindow` once the window exists): font sizes `15*dpi`, `DntGrid::set_row_height(26*dpi)` (max 64 – clamp your own scale or raise the max), `theme` paddings are constants and will look small at 150% unless you also scale `style.FramePadding`, `style.ScrollbarSize`, `ImwContainer::c_fTabHeight` (hard-coded 25 px in the lib) etc. ImWindow's title bar and tab bar sizes are fixed pixel constants, so full HiDPI needs small lib tweaks; the pragmatic default for a tool is to stay DPI-unaware.
* Initial size: the main window is created 800×600; `app::runApp` resizes it right after `Init()`:
  ```cpp
  mgr.GetMainPlatformWindow()->SetSize(1600, 900);   // done in src/ui/app.cpp
  // mgr.GetMainPlatformWindow()->SetPosition(80, 60); // optional
  ```
* `DntGrid` / `TextView` / `LogView` take explicit `ImVec2 size` or fill `GetContentRegionAvail()`; they handle arbitrary panel sizes, including tiny ones (down to a few pixels).

---

## 10. Input handling & clipboard

* Message pump: `EasyWindowWin32::Update()` drains **at most 10 messages per window per frame** (`PeekMessage(PM_NOREMOVE)` + `GetMessage`), so a flood of input is spread over frames. `WM_PAINT` is consumed (`BeginPaint/EndPaint`), `WM_ERASEBKGND` returns 1 (no flicker).
* Mouse: `WM_LBUTTONDOWN` captures the mouse when `E_FLAG_ALWAYS_CAPTURE_MOUSE_ON_CLICK` (always set) and releases on `WM_LBUTTONUP` → drags outside the client area keep delivering moves. `WM_MOUSEMOVE`/`WM_NCMOUSEMOVE` call `GetCursorPos` + `ClientToScreen` and push `AddMousePosEvent`. Buttons: left/right/middle/X1/X2 → `AddMouseButtonEvent`. Wheel: only vertical (`AddMouseWheelEvent(0, delta/120)`); EasyWindow never sends horizontal wheel, and this ImGui 1.91.9 build does not translate Shift+wheel into horizontal scrolling → horizontal scrolling relies on scrollbars (drag the bar) or keyboard in our widgets. `ImGui::SetMouseCursor()` is applied each frame in `ImwPlatformWindowEasyWindow::PreUpdate` (arrow, text, hand, resize NS/EW/NESW/NWSE).
* Keyboard: `WM_KEYDOWN/UP/SYSKEYDOWN/SYSKEYUP` → `OnKey(EasyWindow::EKey)` → `s_iTranslateEasyWindowKeyToImGuiKey[eKey]` → `io.AddKeyEvent(ImGuiKey, down)`. Modifiers: EasyWindow additionally sends `KEY_CTRL/KEY_SHIFT/KEY_ALT/KEY_META` mapped to `ImGuiMod_Ctrl/Shift/Alt/Super` when both left+right keys are released (and both Left/Right events) — **io.KeyCtrl only becomes true from the `ImGuiMod_Ctrl` event**, not from `ImGuiKey_LeftCtrl` alone (this matters for unit tests/simulated input; EasyWindow does it correctly).
  * Key repeats: EasyWindow filters `WM_KEYDOWN` repeats (`KF_REPEAT`) and only sends one down event; use `ImGui::IsKeyPressed(key, true)` for repeat behaviour.
  * `WM_CHAR` → `io.AddInputCharacter((ImWchar)wParam)`; UTF-16 code units only (no supplementary-plane characters, which are rare in DNT text).
  * `E_FLAG_CATCH_ALT_KEY` consumes `WM_SYSKEYDOWN` (returns 1 without `DefWindowProc`), so **Alt+F4 is likely swallowed**; rely on the title-bar X or a File → Exit menu item calling `ImwWindowManager::GetInstance()->Destroy()`. Alt key events still reach ImGui (`KeyAlt` + `ImGuiMod_Alt`). Application shortcuts (Ctrl+O, etc.) should be handled inside `OnMenu`/`OnGui` with `ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)` guarded by `!io.WantTextInput`.
* Focus: `WM_SETFOCUS/WM_KILLFOCUS` → `OnFocus` → clears input keys and `ActiveId` of that platform window, `io.AddFocusEvent`. Platform windows each have their own context; only the focused one receives keys.
* Drag & drop files: `E_FLAG_ACCEPT_FILES_DROP` (`WS_EX_ACCEPTFILES`) → `WM_DROPFILES` → `OnDropFiles(int count, char** files, ImVec2 pos)` on the `ImwWindow` under `pos`. Note EasyWindow passes `DragQueryFileA` ANSI paths (use `MultiByteToWideChar(CP_ACP, …)` if the system code page is not UTF-8; Korean Windows ANSI = CP949) and `DragQueryPoint` gives **client coordinates** of the drop window; `ImwPlatformWindow::OnDropFiles` forwards them to `GetWindowAtPos` which expects platform-window content coordinates — this works for the main window, but for floating platform windows the coordinate space may not match (treat `pos` with suspicion; the drop still reaches the window if the hit test succeeds). Not critical for the DNT tool but worth knowing if you implement drag & drop.
* **Clipboard is NOT wired by ImWindow/EasyWindow.** In ImGui 1.91.9 `ImGui::SetClipboardText/GetClipboardText` go through `ImGuiContext::PlatformIO.Platform_SetClipboardTextFn/Platform_GetClipboardTextFn`; with these null, our Ctrl+C, text view/grid copy, and even `InputText` Ctrl+C/V/X/A silently do nothing. Fix: call `dntui::install_win32_clipboard_all(mgr)` right after `Init()` (`src/ui/platform_win32.cpp` installs UTF-8 ⇄ `CF_UNICODETEXT` callbacks on the main context and every secondary platform window context; Win32 clipboard is UTF-16 so Korean copies/pastes correctly).
* Context menus: right-click in a panel is yours to handle (`ImGui::BeginPopupContextWindow`/`BeginPopupContextItem` inside OnGui). Tab right-click is handled by ImwContainer → `OnContextMenu()`.

---

## 11. Pitfalls in the old `main.cpp` prototype (historical — fixed in the integrated app)

The old prototype `src/main.cpp` has been replaced by the integrated entry (`src/main.cpp` argv dispatch + `app::runApp` in `src/ui/app.cpp`). The table is kept as a checklist of rules; the "Issue" column describes the removed prototype.

| Issue in old `src/main.cpp` | Fix / rule |
|---|---|
| `#include "../ImWindow/Externals/imgui/imgui.h"` etc. | Library lives in `lib/ImWindow`; use `#include "ImWindow/ImwWindow.h"`, `"ImWindow/ImwWindowManager.h"`, `"ImWindowDX11/ImwWindowManagerDX11.h"` (`-I lib/ImWindow` is already on the target) and `#include "ui/ui_imgui.hpp"` (or `imgui.h` with an include path) for ImGui. |
| `ImGui::Shutdown()` after the loop | Removed in ImGui 1.91.9 and unnecessary: `ImwWindowManager::Destroy()` already destroys all contexts. Just return after the loop. |
| `ImwWindowManagerDX11 oMgr2(true)` + `InitMain()` using `GetInstance()` | Works (singleton), but confusing; either pass the manager by reference or use `GetInstance()` consistently. The reference is only valid after the manager object exists and `Init()` was called (creating `ImwWindow`/`ImwMenu` before `Init()` dereferences a null manager). |
| `class MyImwWindow : public ImwWindow, ImwMenu` | Don't mix: menus are global. Use separate `ImwMenu` instance(s). |
| Many `static` locals inside `OnGui()` | Use class members. Statics are shared across all instances (e.g. two table panels would fight over selection) and are never reset. |
| Blocking `GetOpenFileNameA`/compression inside `OnGui()` | Modal dialog is OK (blocks the UI thread; the frame resumes after it closes). Heavy file I/O or compression is not: move it to a worker thread and poll the result at the top of `OnGui()`; call `app_log().info(...)` from the worker (thread-safe) and show a progress/disabled state. |
| Synchronous loading of 30 MB `uistring.xml` per selection | Do it on a worker thread; when done, `view.set_bytes_auto(std::move(text))` inside `OnGui` (UI thread only). |
| `reader_pak` loop / raw `fstream` scanning | Not UI; use the new PAK/DNT cores from the other agents. |
| `struct MyImwWindow { ORDER: MessageBox error handling etc. }` | — |
| Calling `delete` on `ImwWindow*` | Use `pWindow->Destroy()` (deferred; direct delete asserts when called during a frame). Docked windows are deleted by the manager at shutdown; never keep owning pointers that outlive destruction without nulling them. |
| Creating `ImwMenu`/`ImwToolBar`/`ImwStatusBar` after the first frame | Construct them after `Init()` and before the first `Run()`; their constructors register with the manager and `Paint()` iterates those vectors. |
| Assuming `DockWith(..., RIGHT, 0.7f)` gives the new window 70% | For RIGHT/BOTTOM the ratio is the **existing** window's share (see section 5). |
| No clipboard | `dntui::install_win32_clipboard_all(mgr)`. |
| No font hook | Korean is invisible until fonts are installed (section 9, Route A or B). Do not use Malgun Gothic as the UI primary — it renders ASCII `\` as a Won sign; keep Segoe UI primary + Malgun merged for Korean ranges. |
| Main window won't close with non-closable panels | Patched `OnClosePlatformWindow` allows closing the MAIN platform window and calls `SetMainWindowCloseCallback` (use it for synchronous state save); secondary windows keep the unclosable rule. |
| Style set after `Init()` | Fine: `SetContext(true)` copies the global style to secondary window contexts on each paint. Set `io.FontDefault`/fonts before the first frame only. |
| ImGui IDs | Each ImwWindow paints in its own child window so tabs don't collide; within a panel make ids unique (our widgets take an `id`). |
| `SetProcessDPIAware` | Not called by the lib; default is blurry-but-consistent scaling (section 9.5). |

---

## 12. src/ui component reference & integration

All files are in `J:\dntool\src\ui`, namespace `dntui`, C++20, only public `imgui.h` (no `imgui_internal.h`). `src/ui/ui_imgui.hpp` is the include shim. Only `theme.cpp` and `platform_win32.cpp` include ImWindow headers (for `ImwWindowManager`).

### 12.1 `theme.hpp/.cpp`

* `hex_rgb(0xRRGGBB, alpha=0xFF) -> ImU32` (ABGR), `hex_vec4(...) -> ImVec4`.
* `namespace palette` — ImU32 constants for the dark theme palette: `bg #1c1c1c`, `text_area_bg #202020`, `toolbar_bg #262626`, `details_bg #222222`, `header_bg #2e2e2e`, `header_hover #3a3a3a`, `header_border #171717`, `header_sep #4a4a4a`, `header_sep_hover #5b9bd5`, `header_sep_active #9fd0ff`, `header_text #f0f0f0`, `row_even #1e1e1e`, `row_odd #242424`, `row_hover #2c3540`, `selection #2b5c8f`, `selection_unfocused #33475c`, `selection_cell_border #5b9bd5`, `cell_sep #2a2a2a`, `text #e3e3e3`, `text_selected #ffffff`, `label #dcdcdc`, `info #e8e8e8`, `detail #d0d0d0`, `link #9fd0ff`, `search_highlight #6b5a1f`, `badge_string #3d5a80`, `badge_int #44603f`, `badge_float #6a4c33`, `badge_bool #5d4372`, `badge_uitext #2e7d5b`, `badge_gray #4a4a4a`, `badge_text_fg #f2f2f2`, buttons `#3a3a3a/#4a4a4a/#2f2f2f` border `#505050`, inputs `#141414` border `#4a4a4a`, scrollbar track `#232323` thumb `#555555/#7a7a7a/#8c8c8c`, corner `#2e2e2e`, log colors, etc.
* `void apply_theme(ImGuiStyle* style = nullptr)` — all `ImGuiCol_*` + metrics (FrameRounding 3, GrabRounding 4, ScrollbarRounding 5, ChildBorderSize 1, WindowPadding 8×6, FramePadding 8×4, ItemSpacing 8×6, ScrollbarSize 14).
* `void apply_window_manager_theme(ImWindow::ImwWindowManager& mgr)` — CUSTOM tab colors (`#1f1f1f` inactive, `#2e2e2e` active, `#171717` border), tab border on, drop-highlight `#2b5c8f` at 55% alpha.
* Fonts: `FontOptions { ui_size=15, mono_size=15, korean=true, ui_ttf, mono_ttf, korean_ttf, font_dir }`, `Fonts { ui, mono, korean, custom }`, `fonts()`, `ui_font()`, `mono_font()`, `push_ui_font()/push_mono_font()/pop_font()`, `add_fonts(io, opt)`, `install_fonts(mgr, opt)` (Route B), `install_fonts_before_init(io)` / `install_fonts_before_init_ex(io, ui_px, mono_px)` (Route A hook). **Defaults:** UI = Segoe UI primary with Malgun Gothic merged for Korean-only ranges (falls back to Malgun primary when Segoe UI is missing or `ui_ttf` is overridden); mono = Consolas + merged Malgun. Malgun as UI primary renders ASCII `\` as a Won sign — prefer Segoe UI.

### 12.2 `file_dialog.hpp/.cpp` (needs `ole32`)

```cpp
#include "ui/file_dialog.hpp"
auto owner = dntui::active_window(); // GetActiveWindow() else GetForegroundWindow()
std::string pak = dntui::open_file_dialog(owner, L"Open PAK",
        {{L"Dragon Nest PAK (*.pak)", L"*.pak"}, {L"All Files (*.*)", L"*.*"}});
std::vector<std::string> paks = dntui::open_files_dialog(owner, L"Open PAKs", {{L"PAK (*.pak)", L"*.pak"}});
std::string dir  = dntui::open_folder_dialog(owner, L"Select folder to pack");
std::string csv  = dntui::save_file_dialog(owner, L"Export CSV",
        {{L"CSV (UTF-8 with BOM)", L"*.csv"}}, L"csv", L"npctable.csv");
```
All return UTF-8 `std::string` (empty on cancel/failure; vector empty on cancel). Double-NUL filter-string overloads exist too: `open_file_dialog(owner, title, L"DNT (*.dnt)\0*.dnt\0All Files (*.*)\0*.*\0")`. Internals: `CoInitializeEx(STA)` on demand (accepts already-initialized apartment), `FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR` (+ `FOS_ALLOWMULTISELECT`, `FOS_PICKFOLDERS`, `FOS_OVERWRITEPROMPT` as needed), `SetDefaultExtension` strips a leading dot, `SIGDN_FILESYSPATH`. `wide_to_utf8` / `utf8_to_wide` helpers are exported. Dialogs are modal — call them from button handlers in `OnGui`/menus.

### 12.3 `text_view.hpp/.cpp`

`TextDocument` (data model, no ImGui):
* `set_utf8(std::string)`, `set_bytes(std::string raw, TextEncoding)`, `set_bytes_auto(std::string raw)` (BOM detection: UTF-8 BOM stripped, UTF-16LE/BE BOM decoded manually + converted to UTF-8; else strict UTF-8 validation → UTF-8 or **CP949** fallback for legacy Korean text), `load_file(utf8_path, &err)`, `clear()`.
* Lazy line index: built on the first `line_count()`/`raw_line()` call with a single `memchr`-style scan; `LineSpan { uint32 start, end }` = 8 bytes/line (260k lines → ~2 MB). `\n`, `\r\n`, `\r` all terminate lines; a trailing newline does not create an extra empty line.
* `raw_line(i) -> string_view` (doc encoding), `line_utf8(i)` (decoded, full line), `display_line(i, max_chars = 4096)` (lazily decoded/validated per call: invalid bytes → `?`, tabs → 4 spaces, C0 controls/DEL → space, over-long lines capped with `… (+N bytes)`; CP949 lines convert only a bounded prefix), `longest_line()`.
* `find_line(from, utf8_needle, case_insensitive, backwards, wrap)` — per-line search, query converted to CP949 when needed, ASCII-only case folding, wrap-around.
* `append_lines(first, last, out)` / `extract_lines(first, last)` — UTF-8, `\n` joined.

`TextView` (ImGui widget):
* Data: `load_file`, `set_text(utf8)`, `set_bytes_auto(raw)` (for PAK subfile bytes), `set_bytes(raw, enc)`, `clear()`; public `TextDocument doc`.
* Options (public fields): `wrap`, `show_toolbar`, `line_height` (0 = text height + 6), `search_buf[256]`, `search_case_insensitive`.
* Selection: `sel_anchor`, `sel_cursor` (whole logical lines), `has_selection()`, `clear_selection()`, `select_all()`, `select_line(line, keep_anchor)`, `selection_first/last()`, `selected_text()`, `copy_selection()`, `copy_all()`, `all_text()`.
* Navigation: `scroll_to_line(line, center=false)` (applied next frame), `find_next(backwards=false)` (uses `search_buf`, wraps, selects + centers the match, sets `status()`), `current_line()`, `status()`.
* Drawing: `draw(id, size = 0)` → toolbar + text area; `draw_text_area(id, size = 0)` → only the virtualized area (call it inside any child window); `draw_toolbar()`.
* Rendering: toolbar row (Wrap checkbox, Copy, Copy all, Find `InputTextWithHint` + Enter, `Aa` ignore-case, Prev, Next, right-aligned status/counters). Text area = `BeginChild` (zero padding, bg `#202020`, `HorizontalScrollbar` when not wrapping) with explicit `SetNextWindowContentSize`. Unwrapped: fixed line height, `ImGuiListClipper` over lines, content width = max over ≤ 512 sampled lines + the longest line (capped 200k px). Wrapped: exact wrap layout `WrapRow { line, byte_begin, byte_end }` + `m_wrap_prefix[line] → first visual row`; built on demand when wrap is enabled, **debounced 120 ms** while the window is resized; rows are fixed-height visual rows clipped by `ImGuiListClipper` too. Search matches are highlighted (`search_highlight`), selected lines filled `#2b5c8f` with white text. Mouse: click selects a line, Shift+click extends, drag extends; click below text clears. Keyboard (child focused, not typing): Up/Down/PageUp/PageDown/Home/End (Shift extends), Ctrl+A, Ctrl+C. Native ImGui wheel scrolling (vertical); horizontal via the child scrollbar. Wrap toggle keeps the current line in view.
* Measured (harness): 200k-line synthetic file: unwrapped frame ≈ 0.03 ms incl. ImGui NewFrame/Render; wrap layout for 200k lines ≈ 130–175 ms one-time (long lines dominate; typical 260k-line 30 MB `uistring.xml` is similar); first frame after `set_text` builds the index lazily (~10 ms for 30 MB).

### 12.4 `dnt_grid.hpp/.cpp`

See the header comment for the full API. Summary:

```cpp
struct GridColumn { title, data_col(-1 = id), badge, badge_color, toggleable, numeric,
                    pref_width, min_width, width, manual, auto_fitted, tooltip };
struct GridCallbacks { row_id(vr), cell_text(vr, data_col), on_selection_changed(vr, gc),
                       on_badge_click(data_col), on_id_header_click(), on_header_click(gc, dc),
                       on_cell_double_click(vr, gc) };

DntGrid grid;
grid.set_callbacks({...});
grid.set_columns(cols);                 // initialize widths; runs auto_fit_all() if auto_fit_all_enabled
grid.set_rows(rows, row_map = {});      // row_map: view_row -> data row (filter/sort); resets selection + scroll
grid.draw("##grid", ImVec2(0, 0));      // fills GetContentRegionAvail() or explicit size
```
* Layout constants: `kHeaderHeight 30`, `kDefaultRowHeight 26`, row height clamp `[16, 64]` (`set_row_height`), `max_auto_width 640`, `min_width` per column (min 20), separator hit ±8 px (`kSeparatorHitHalf`, nearest boundary, tolerance clamped to half the adjacent column width so 20 px columns stay sortable), header bottom edge hit 5 px (`kRowHeightHit`).
* Colours from `palette`: header `#2e2e2e` (hover `#3a3a3a`), badge pills (16×16 rounded 3 px, width grows for multi-char badges), zebra rows `#1e1e1e/#242424`, hover row `#2c3540`, selection row `#2b5c8f` + 1 px `#5b9bd5` cell outline, cell separators `#2a2a2a`, header column separators drawn on top in a second pass (1 px `#4a4a4a` normal, 2 px `#5b9bd5` hover, 2 px `#9fd0ff` dragging), row-height edge highlight 2 px `#5b9bd5` while hovered/dragged, header bottom border `#171717`, dark native scrollbars (theme).
* Scrolling: child window with explicit content size (fixpoint includes the horizontal scrollbar height so the last row is never hidden behind it); native vertical + horizontal scrollbars (wheel, thumb drag), header painted fixed at the top while columns move with `scroll_x`. Selected row/column changes via keyboard auto-scroll both axes.
* Header: badge pill (clickable when `toggleable` → `on_badge_click(data_col)`, hand cursor), title with ellipsis, optional sort triangle (`set_sort_indicator(grid_col, ascending)` / `clear_sort_indicator()`), header tooltip (`GridColumn::tooltip`). Click order: bottom edge → row-height drag (double-click resets 26); separator → column resize drag (double-click = `auto_fit_column(col)`); then column body: badge (if toggleable) → `on_badge_click`; id column (`data_col < 0`) → `on_id_header_click` (or `on_header_click` when no id callback); other columns → `on_header_click(grid_col, data_col)`.
* Body: click selects cell `(view_row, grid_col)`, calls `on_selection_changed` (only when it changed); double-click also calls `on_cell_double_click`. Whole row gets the selection background; selected cell gets an outline. Hover highlights the row. Truncated cell text shows a wrapped tooltip (max 2000 bytes, 44 em wide) after 0.55 s hover. Ctrl+C copies `selected_cell_text()`. Empty table draws "No rows".
* Keyboard (child focused, `!io.WantTextInput`): Left/Right/Up/Down (repeat), PageUp/PageDown (visible rows − 1), Home/End (Ctrl+Home/End = first/last column), Ctrl+C. Any click in the canvas calls `ImGui::SetWindowFocus()` so the child receives keys; clicking the search box/another panel removes focus.
* Auto-fit: `auto_fit_all()` samples up to 96 rows spread evenly (`sample_row`), measures `cell_text`/id text + 12 px, max(header width, min_width, preferred width for id col), clamps to `max_auto_width`, sets `auto_fitted = true`. `auto_fit_column(grid_col, 256)` does one column. Both use `ImGui::CalcTextSize`, so call them while a frame is active (inside `OnGui`, e.g. right after `set_columns`/`set_rows`). `auto_fit_all_enabled` backs the "Auto-fit all" checkbox: while true, `set_columns`, `set_rows`, `refresh`, `set_badge` re-run `auto_fit_all()`.
* `set_badge(data_col, text, color)` + `refresh()` is the hook for toggling text mode: the app flips its per-column mode in `on_badge_click(data_col)`, then updates the pill (`"t"` with `badge_uitext` vs `"#"`/`"f"`/`"b"` raw) and calls `grid.refresh()`.
* Cost: per frame O(visible rows) × O(columns) simple loop (x accumulation for hit tests/visibility) and only visible cells call `cell_text`. Harness: 207,000 rows × 493 grid columns, 900×600 viewport → **198 `cell_text` calls/frame**, **≈ 0.12 ms** CPU per frame (`-O2`, including ImGui frame overhead share), `auto_fit_all` ≈ 2.4 ms for 493 columns × 96 samples. 40 frames → 10,050 vertices total (grid + text view + log in the same frame). No per-cell ImGui IDs/state at all.
* Callbacks must be cheap (they run inside `draw`); returning small `std::string`s for visible cells is fine (~200 allocations/frame). Never call `set_rows`/`set_columns` from inside `cell_text`.

### 12.5 `log_view.hpp/.cpp`

* `LogView(capacity = 30000)`: thread-safe ring buffer (`add(level, string_view)` splits multi-line input, `addf(level, fmt, ...)`, `debug/info/warn/error(fmt, ...)`), `clear()`, `line_count()`, `dropped()`, `snapshot()`, `all_text()`, `export_to_file(utf8_path)` (host wires the path from `save_file_dialog`), `visual_row_count()` (visual rows after `draw()`).
* `bool wrap = true` (**default ON**): long lines wrap across virtualized visual rows (UTF-8/Hangul-aware, prefers spaces) instead of forcing a horizontal scrollbar; horizontal scrollbar is off while wrapping. Incremental wrap cache invalidated on append/evict/clear/width change (120 ms debounce)/wrap toggle/font change; caps 256 KB per line (+ note row) and 1,000,000 rows; full text preserved for Copy all/Export. Verified by `test\log_wrap_test.cpp` (ALL PASS; 30k lines steady ~0.02–0.05 ms/frame, first full layout 20–250 ms one-time).
* `draw(id, size = 0, show_toolbar = true)` → toolbar (`Auto-scroll | Timestamps | Wrap | Copy all | Clear | counts`, two rows when narrow) + virtualized list; `draw_list(id, size)` for list only. Colours: debug `#9a9a9a`, info `#dcdcdc`, warn `#e0b050`, error `#f06a6a`. Auto-scroll pins to the bottom wrapped row; wheel-up while hovering unpins. With wrap off, horizontal scrollbar is estimated from the longest line (mono font assumption). The app persists `wrap` in `state.json` (`logWrap`).
* `dntui::app_log()` returns a process-wide `LogView(30000)` usable from any thread: `dntui::app_log().info("Loaded %s (%zu files)", path, count);`.

### 12.6 `platform_win32.hpp/.cpp`

* `install_win32_clipboard(ImGuiContext* ctx = nullptr)`, `install_win32_clipboard_all(ImWindow::ImwWindowManager& mgr)` - Win32 UTF-8 ⇄ `CF_UNICODETEXT` callbacks for `ImGuiContext::PlatformIO` (retries `OpenClipboard` up to 8×4 ms, allocates with `GlobalAlloc(GMEM_MOVEABLE)`).

### 12.7 `persist.hpp/.cpp` (UI state persistence)

* `PersistedState { layout_json, win_x/y/w/h, win_maximized, last_paks, last_file, connect_ids, auto_fit_all, row_height, log_wrap, mesh_grid, last_dirs, version=1 }`, `WindowRect`, `WorkArea`; `kMinWindowWidth 480`, `kMinWindowHeight 320`, row height clamp `[16, 64]`. `last_paks`/`last_file` are legacy unused fields: `serialize_state` writes only `files.lastDirs`, and `parse_state` ignores legacy `lastPaks`/`lastFile` keys (old state files still load).
* State file: `%APPDATA%\dntool\state.json` (fallbacks `%LOCALAPPDATA%\dntool\state.json`, `<exe dir>\dntool\state.json`; override env `DNTOOL_STATE_FILE`) via `state_file_path()`. Atomic write (temp + `MoveFileEx` replace), ≤ 64 MiB, schema version 1. API: `load_state`/`save_state`/`load_state_file`/`save_state_file`/`serialize_state`/`parse_state`, `capture_window_rect`/`apply_window_rect`, `capture_layout`/`apply_layout`, `capture_state`/`apply_state`, `clamp_window_rect`/`desktop_work_areas`. `DNTUI_PERSIST_NO_IMWINDOW` compiles the core without ImWindow (used by the core persist test).
* App wiring (`src/ui/app.cpp::runApp`): load state → `app.applyPersisted(state)` (viewer settings + `app_log().wrap`; row height re-applied to the grid after DNT auto-fit) → `SetClassNameFunctions` (`Files`/`Viewer`/`Logs` factory) → `apply_state` (restores ImWindow layout + clamped window rect/maximized; default dock 0.78/0.32 only when no layout) → startup inputs come only from CLI args via deferred `openStartup` (a launch with no arguments no longer reopens the previous PAK/file session; `last_paks`/`last_file` are legacy unused fields). Save (`persistNow` = `syncPersisted` + `capture_state` + `save_state`): **synchronous main-window close callback** (`SetMainWindowCloseCallback`), **immediately on maximize/restore transitions**, every 1 s, and on `IsExiting()` (File → Exit); callback cleared after the loop. Verified: restart (104,104 1600×900, layout restored), maximize → close → relaunch (`window.maximized=true`, normal rect 182,182 1600×900, relaunched `IsZoomed=true` -8,-8 1936×1066); `persist_test` core 250 checks / 0 failed, ImwWindow integration 382 checks / 0 failed. Limits: floating platform windows' bounds are not clamped on monitor change; maximized restore uses the last normal rect.

---

## 13. Layout / wiring used by the integrated app

Implemented in `src/ui/app.cpp` (`app::runApp`, `DntApp`) and `src/ui/app_state.*` (`Workspace`). The sketch below shows the structure; the real app uses one `ViewerPanel` with an extension-based content registry (DNT / text / DDS / hex preview) instead of separate table/text panels, and loads startup inputs (`--gui`, `--file`) in the first `OnGui` frame. It also restores/saves UI state via `src/ui/persist.*` (layout, window rect/maximized, recent directories, viewer settings — §12.7), installs the Route A fonts (Segoe UI + Malgun merged, §9.2), docks the panels with the visible splitters (§5), and keeps the Files panel to summary + filter + tree (actions live in the toolbar/File menu).

```cpp
#include "ImWindow/ImwWindow.h"
#include "ImWindow/ImwWindowManager.h"
#include "ImWindowDX11/ImwWindowManagerDX11.h"
#include "ui/theme.hpp"
#include "ui/platform_win32.hpp"
#include "ui/file_dialog.hpp"
#include "ui/dnt_grid.hpp"
#include "ui/text_view.hpp"
#include "ui/log_view.hpp"

class FilesPanel : public ImWindow::ImwWindow { /* tree + open buttons */ };
class TablePanel : public ImWindow::ImwWindow { dntui::DntGrid grid; /* ... */ };
class TextPanel  : public ImWindow::ImwWindow { dntui::TextView view; /* ... */ };
class LogPanel   : public ImWindow::ImwWindow { /* app_log().draw("##log"); */ };

int main() {
    ImWindow::ImwWindowManagerDX11 mgr(true);
    if (!mgr.Init()) return 1;

    dntui::apply_theme();                               // dark palette + metrics (global style)
    dntui::apply_window_manager_theme(mgr);             // tab colors + dock highlight
    dntui::install_win32_clipboard_all(mgr);            // ImWindow has no clipboard backend
#ifndef IMW_CUSTOM_FONTS                                  // Route A: fonts already loaded in Init()
    dntui::install_fonts(mgr, dntui::FontOptions{});    // Route B: rebuild DX11 font texture now
#endif
    mgr.SetMainTitle("DNTool - PAK / DNT / DDS viewer");
    mgr.GetMainPlatformWindow()->SetSize(1600, 900);

    new AppMenu();          // ImwMenu   (File: Open PAK(s) / Open folder, Pack folder, Repack, Exit ...)
    new AppToolBar();       // ImwToolBar
    new AppStatusBar();     // ImwStatusBar

    auto* files  = new FilesPanel();
    auto* viewer = new ViewerPanel();   // real app: one ViewerPanel dispatching DNT grid / TextView / DDS image / 3D .msh / hex
    auto* log    = new LogPanel();

    // Ratios: fRatio is the share of the NEW window for every orientation.
    mgr.Dock(files);                                                          // fills the main window
    mgr.DockWith(viewer, files, ImWindow::E_DOCK_ORIENTATION_RIGHT, 0.78f);  // files 22% | viewer 78%
    mgr.DockWith(log,    files, ImWindow::E_DOCK_ORIENTATION_BOTTOM, 0.32f); // files 68% / logs 32% (left column)
    // app.openStartup(paks, openFile);  // deferred: loaded in the first OnGui frame (CalcTextSize needs an active frame/font)

    while (true) {
        if (!mgr.Run(false)) break;
        if (!mgr.Run(true)) break;
        ... // app loop: monitor refresh pacing (precise_sleep) + idle power saver (5 FPS)
    }
    return 0;        // ~ImwWindowManagerDX11() -> Destroy(); contexts/windows freed by the manager
}
```

Wiring `DntGrid` to the C++ DNT core (`src/dnt/dnt_table.hpp`, `dnt_view.hpp` — `dnt::DntTable`, `dnt::DntView`):

```cpp
// Badge rules (col is the data column index, 0-based):
static void apply_badge(dntui::GridColumn& gc, const dnt::DntTable& t, const dnt::DntView& view, int col) {
    const dnt::Column& c = t.column((size_t)col);
    const bool toggle_kind = !c.isString() && c.type != dnt::TYPE_BOOL && !c.isFloat();
    const bool text = view.textMode((size_t)col);
    gc.toggleable = toggle_kind;
    if (c.isString()) {
        gc.badge = "t"; gc.badge_color = dntui::palette::badge_string; gc.toggleable = false;
        gc.tooltip = "STRING - {mid} placeholders are resolved via uistring.xml";
    } else if (c.type == dnt::TYPE_BOOL) {
        gc.badge = "b"; gc.badge_color = dntui::palette::badge_bool; gc.toggleable = false; gc.tooltip = "BOOL";
    } else if (c.isFloat()) {
        gc.badge = "f"; gc.badge_color = dntui::palette::badge_float; gc.toggleable = false;
        gc.tooltip = std::string(c.typeName()) + " (float)";
    } else if (text) {
        gc.badge = "t"; gc.badge_color = dntui::palette::badge_uitext;
        gc.tooltip = std::string(c.typeName()) + " - uistring text mode (click to show raw numbers)";
    } else if (c.type == dnt::TYPE_INT64) {
        gc.badge = "l"; gc.badge_color = dntui::palette::badge_int;
        gc.tooltip = "INT64 (click to enable uistring text mode)";
    } else {
        gc.badge = "#"; gc.badge_color = dntui::palette::badge_int;
        gc.tooltip = std::string(c.typeName()) + " (click to enable uistring text mode)";
    }
}

void TablePanel::open_table(std::unique_ptr<dnt::DntTable> table, const std::string& source_name,
                            const dnt::UiStringLookup* uistring, const dnt::DntRelations* relations) {
    m_table = std::move(table);
    m_source_name = source_name;
    m_view = std::make_unique<dnt::DntView>(*m_table, m_source_name, uistring, relations, /*connectIds=*/true);
    m_view->initTextModes();

    std::vector<dntui::GridColumn> cols;
    // id column: width from the longest ItemID (badge + padding + digits)
    int max_digits = 1;
    for (size_t r = 0; r < m_table->rowCount(); ++r) {
        const int len = (int)std::to_string(m_table->rowId(r)).size();
        if (len > max_digits) max_digits = len;
    }
    dntui::GridColumn id;
    id.title = "id"; id.data_col = -1; id.badge = "#"; id.badge_color = dntui::palette::badge_int;
    id.numeric = true; id.min_width = 44.0f; id.pref_width = std::max(70.0f, 48.0f + max_digits * 8.4f);
    id.tooltip = "ItemID (row key) - click to sort";
    cols.push_back(id);
    for (size_t ci = 0; ci < m_table->fieldCount(); ++ci) {
        const dnt::Column& c = m_table->column(ci);
        dntui::GridColumn gc;
        gc.title = dnt::DntView::cleanHeader(c.name);      // strips the leading '_'
        gc.data_col = (int)ci;
        gc.numeric = !c.isString();                          // right-aligned numbers
        gc.min_width = c.isString() ? 60.0f : 44.0f;
        gc.pref_width = 104.0f;                              // preferred width: 70..280 by name heuristics (prefWidthOf in app.cpp)
        apply_badge(gc, *m_table, *m_view, (int)ci);
        cols.push_back(gc);
    }

    m_grid.set_callbacks(dntui::GridCallbacks{
        [this](int vr) -> std::uint32_t { return (std::uint32_t)m_table->rowId((size_t)m_grid.data_row(vr)); },
        [this](int vr, int dc) -> std::string {               // called only for visible cells (+ auto-fit samples)
            return m_view->displayText((size_t)m_grid.data_row(vr), (size_t)dc);
        },
        [this](int vr, int gc) {                              // selection -> details bar
            if (vr < 0 || gc <= 0) { m_details.clear(); return; }
            m_details = m_view->describeCell((size_t)m_grid.data_row(vr), (size_t)(gc - 1));
        },
        [this](int dc) {                                      // numeric badge clicked -> toggle uistring text mode
            m_view->toggleTextMode((size_t)dc);
            if (dntui::GridColumn* gc = m_grid.column(dc + 1)) apply_badge(*gc, *m_table, *m_view, dc); // grid col 0 = id
            m_grid.refresh();                                 // re-runs auto-fit when enabled
        },
        [this]() {                                            // id header clicked -> sort by ItemID
            m_id_sort_asc = !m_id_sort_asc;
            rebuild_row_map(/*by_id=*/true, -1);
            m_grid.set_sort_indicator(0, m_id_sort_asc);
            m_grid.set_rows((int)m_table->rowCount(), m_row_order);
        },
        [this](int gc, int dc) {                              // other header -> sort by that column
            m_sort_by_id = false;
            m_sort_asc = (m_sort_col == dc) ? !m_sort_asc : true;
            m_sort_col = dc;
            rebuild_row_map(/*by_id=*/false, dc);
            m_grid.set_sort_indicator(gc, m_sort_asc);
            m_grid.set_rows((int)m_table->rowCount(), m_row_order);
        },
        nullptr });
    m_grid.set_columns(std::move(cols));
    m_grid.set_rows((int)m_table->rowCount());                // identity mapping: view row == data row
    m_grid.set_sort_indicator(0, m_id_sort_asc);
}

// Inside TablePanel::OnGui():
//   search box -> auto hits = m_view->search(query);  m_grid.set_rows(0, hits);  (view_row -> hits[view_row])
//   auto-fit checkbox -> m_grid.auto_fit_all_enabled = auto_fit; if (auto_fit) m_grid.auto_fit_all();
//   row height slider -> m_grid.set_row_height(h);
//   m_grid.draw("##dnt_grid");       // fills the remaining panel height
//   details bar (palette::details_bg child) -> m_details
```

`DntView::displayText(row, col)` already implements uistring text mode, `{mid}` placeholders, `#N/A` blanks, Connect-IDs labels and raw fallback; `m_view->search()` returns the data-row indices for a query, which is exactly the `row_map` `DntGrid::set_rows` expects. `set_rows` clears the selection and scrolls back to the top, so a search re-filters cleanly. `describeCell()` produces the `Row R • ItemID I • _Col = raw` plus link text for the details bar.

Text viewer panel:

```cpp
void TextPanel::OnGui() {
    // worker thread result hand-off:
    if (auto loaded = m_pending.try_take()) { m_view.set_bytes_auto(std::move(*loaded)); }
    m_view.draw("##dnt_text", ImVec2(0, 0));   // toolbar + virtualized area; fills remaining panel
    // optional own bottom bar, details, etc.
}
```

Notes:
* `set_columns`, `set_rows`, `auto_fit_all`, `auto_fit_column`, `set_badge`, `refresh` should be called inside `OnGui` (frame active) because auto-fit uses `ImGui::CalcTextSize`; `set_sort_indicator`, `set_row_height`, `scroll_to_row`, `select_cell`, `clear_selection`, `TextView::load_file/set_text/set_bytes*`, `LogView::add*` are safe outside a frame.
* When a new table is loaded, call `set_columns` then `set_rows` (this clears selection/scroll and runs auto-fit if enabled), then `select_cell(0, 0)` if desired and `on_selection_changed` will fire on the next user action.
* Details bar: use `palette::details_bg` child + `palette::detail` text, and `palette::link` for clickable file references that open `TextView`.
* `Export` buttons: `save_file_dialog(owner, L"Export CSV", {{L"CSV", L"*.csv"}}, L"csv", default_name)`, `log.export_to_file(path)`.
* Status bar: one `ImwStatusBar` per column; e.g. one shows `"%zu files"`, another the selected cell / busy state.

**Implementation status (2026-12-27)** — this layout is implemented in `src/ui/app.cpp` (`app::runApp`, `DntApp`) and `src/ui/app_state.*` (`Workspace`); the DNT wiring above matches `DntApp::openDnt` / `buildDntColumns` / `drawDntToolbar` / `drawDntCanvas`. Differences in the app:
* `ViewerPanel` is a single panel with an extension dispatcher (`.dnt`/`.ext` → DNT grid, `.dds` → DX11 texture image, `.msh` → 3D mesh viewer, `.skn` → sibling `.msh` 3D viewer or text summary, `.act` → playable ACT viewer in the 3D viewport, `.dat` → SHD0/SHD1 shader-pack summary in `TextView` (metadata + hex fallback if not a shader pack), `.ani`/`.eff`/`.ptc` → text summaries, text-like → `TextView`, other → metadata + hex preview) rather than separate table/text panels. The viewer header offers a **Binary** toggle for DNT/Image/Mesh/ACT that swaps the body for a shared 64 KiB hex preview (`buildHexPreview()`, true size/truncation note); `Back to viewer` restores it without touching `m_kind` or renderer state. The 3D viewer owns a `MeshRenderer` on the manager's DX11 device and shows `color_srv()` through `ImDrawList::AddImage` + `InvisibleButton`; `set_scene`/`set_frame`/`set_action_effects`/`render(camera)` run inside `OnGui`. It auto-links sibling `.skn`/`.ani`/`.act`, matches the ACT action for the selected animation (`chooseAction`; info `ACT "<action>" (N signals)`), runs the `EffectSystem` FX simulation + DX11 FX pass (`FX` toggle, stats `FX: N inst, N part, N cards`) and the `ActAudioScheduler`/`AudioPlayer` sound playback (`Vol` 0–100 %, default 10 %), in a 3-row toolbar; viewport background is configurable via `ColorEdit3("BG", ...)` (`m_meshBg`, default `#333333`, session-only). The playable ACT viewer flattens compound playlists, has an action combo with frame/signal counts, `< Prev`/`Next >`/Pause/Restart and a frame slider `/ N f`, and falls back to FX/audio-only playback with nominal empty-scene bounds when no mesh is found. Camera = Unity Scene view (LMB orbit, RMB FPS look in place, MMB pan, wheel, WASD/QE, Shift 3×, F reset; helpers `MeshRenderer::look_camera`/`move_camera`, speed `60·dt·(Shift?3:1)`). `--anim <substr>` selects the first matching ANI choice/animation after startup. Verified: `--gui L:\DragonNest --file resource\char\player\archer\archer.msh` → `6 meshes | 55 bones | SKN ok | 141 animations | 6/6 textures | animated` (448 MB WS, `dntool_gui_mesh.png`); `archer.skn` → `ACT archer: 18 files, 2043 actions`; `cleric.skn --anim ThorHammer` → `[13] Cl_Skill1_ThorHammer`, `ACT "Skill_ThorHammer" (173 signals)`, `FX: 18 inst, 72 part, 7 cards`, 427 MB WS / 474 MB private (`dntool_gui_thorham.png`).
* Auto-fit-all checkbox defaults **ON**; row height slider 16–48 px (+ drag header bottom edge, double-click reset to 26); Export is a combo (CSV / XLSX / XML) whose save-dialog export runs on the UI thread; Connect-ID warm-up runs on a background thread and cells refresh when ready; DNT search is synchronous on the UI thread.
* Details bar resolves uistring text and linked relation labels, but there is **no file-reference Open button** yet.
* Logs panel draws `app_log().draw(...)` (Auto-scroll, Timestamps, Wrap, Copy all, Clear, counts; word wrap is ON by default — §12.5); **no Export button** yet (`LogView::export_to_file` exists but is not wired) and no log file sink.
* Startup inputs (`--gui [paks...] [--file path] [--anim <substr>]`) are loaded via `app.openStartup(...)` at the start of the first `OnGui` frame — calling loading/auto-fit before the loop crashes because `ImGui::CalcTextSize` needs an active frame/font. `--anim` picks the first ANI choice/animation whose name contains the substring (case-insensitive; falls back to the ANI choice filename) and calls `reloadMeshScene`.
* **UI state persistence (§12.7):** `state.json` stores layout + window rect/maximized + recent directories (`files.lastDirs`) + viewer settings (`connectIds`, `autoFitAll`, `rowHeight`, `logWrap`, `meshGrid`). Legacy `lastPaks`/`lastFile` keys are neither written nor read; a launch with no arguments no longer reopens the previous PAK/file session (startup comes only from CLI arguments). Saved synchronously in the main-window close callback, on maximize/restore transitions, every 1 s, and on exit; restored before the first frame (default dock only when no layout). Restart and maximize → close → relaunch verified (`dntool_gui_restore.png`, `dntool_gui_maximized.png`).
* **View menu:** "Reset default layout" calls `resetDefaultLayout()` between frames — restores the normal window rect temporarily, loads the default layout JSON (root `Vertical=false, SplitRatio=0.22`; left column `Vertical=true, SplitRatio=0.68`), then persists.
* **Repack dialog:** shows an amber warning above the inputs ("Backup your files before testing this unless you know what you're doing.").
* **Fonts (§9.2):** Segoe UI primary + Malgun Gothic merged for Korean-only ranges; Consolas + merged Malgun for mono. Fixes Malgun's Won-sign rendering of ASCII `\` (`dntool_gui_pathfix.png`); falls back to Malgun primary if Segoe UI is absent.
* **Files panel:** summary line + filter + tree/list only; the duplicated Open/Folder/Close/Pack/Repack buttons were removed (top toolbar and File menu are the single action surface). Single click anywhere on a directory row toggles expansion with full-row hover (`dntool_tree_hover.png`).
* **DNT grid:** separator/hover/drag colours and ±8 px clamped hit tolerance, 2-pass separator lines, 5 px row-height edge with highlight (`dntool_grid_sep_hover/drag.png`, `dntool_grid_autofit_edge.png`, `dntool_grid_edge_hover.png`).
* **Splitters (§5):** visible 1.5 px lines + 44 px grip pill between panels, 9 px hit area, blue hover/drag highlight (`dntool_gui_final.png`, `dntool_split_crop.png`, `dntool_split_vcrop.png`).
* **CLI `shaders <file.dat> [outDir]`** implements the SHD0/SHD1 `ShaderPackReader` (summary/extraction identical to the reference output; `shader_pack_test` 13,128 checks).
* **FX runtime + DX11 FX pass:** `EffectSystem` (`src/viewers/effect_system.*`, signals 12/33/51/79/80, 60 fps, bit-exact 48-bit LCG RNG, deterministic seek/wrap) feeds the `MeshRenderer` FX pass; `fx_test` 262 checks (OverLine/ThorHammer exact vs reference expectations + DX11 render output).
* **Path indexes / ANI indexer / perf log:** `Workspace::rebuildIndex` keeps `m_paths` + parallel `m_refs`, a sorted lowercase-path index (`m_byLowerPath`, sorted from a lowercased blob) and lowercase-basename hash chains (`m_baseHead`/`m_baseNext`) used by `findAsset`/`findIgnoreCase`/`findFile`/`listDirectory`; PAKs open in parallel (up to 8 threads) and 32 client PAKs load in ~219 ms (was ~940 ms, §37 of `CPP_VERIFICATION.md`). `findActAnimation` keeps a persistent per-folder ANI name index and `startAniIndexing` pre-indexes remaining `.ani` files in a background thread. `DNTOOL_PERF_LOG=<file>` (opt-in) appends `act_action`, `reload_scene` and `slow_frame` (>20 ms) lines.
* **Audio:** `src/audio/*` (stb_vorbis / minimp3 / built-in RIFF WAV decoders, 44.1 kHz stereo mixer, waveOut or null pump, `ActAudioScheduler`); `audio_test` 774 checks; wired into the mesh viewer (`Vol` slider default 10 %, Play/Pause, seek, loop wrap).
* **EtWorld viewer:** selecting `mapdata\Infomation` or any `mapdata\Grid\<grid>\GridInfo.ini` opens `ViewerKind::EtWorld` (`src/viewers/etworld.*` parser + `etworld_scene.*` CPU builder): Preview renders layered 4-texture terrain (`MeshRenderer::set_terrain`), static props via a synthetic combined Msh/Skn (client MatrixEx/vOffset transforms) and a water plane; Structure shows terrain/props/event/sound/decal/trigger data; filterable grid combo covers all 1,069 grids; Terrain/Props/Water/Wire/Grid/BG controls and Unity camera. `etworld_test` 180 checks; GUI screenshots in `CPP_VERIFICATION.md` §38.
* **Mesh camera:** Unity Scene-view controls — LMB orbit, RMB FPS look in place (`look_camera`), MMB pan, wheel zoom, WASD/QE fly/strafe (`move_camera`), Shift 3×, F reset; keyboard works while hovering/dragging even when paused, disabled when typing or with a popup open; `mesh_renderer_test` 303 checks.
* Verified results: [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md).

## 14. Verification commands

Integrated app (2026-12-27 — full matrices, memory numbers and screenshots in [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md)):

```powershell
cd J:\dntool
J:\cmake\bin\cmake.exe --build build-release

# CLI (headless)
.\build-release\dntools.exe help x
.\build-release\dntools.exe ls L:\DragonNest\Resource00.pak          # 27,640 files
.\build-release\dntools.exe shaders K:\dnshader\DnShaders.dat out_shaders   # SHD0/SHD1 summary or extraction

# GUI smoke (needs DX11 desktop): 32 PAKs, npctable 107 cols x 3,187 rows, uistring 252,360 messages (final: 278 MB WS)
.\build-release\dntools.exe --gui L:\DragonNest --file resource\ext\npctable.dnt

# 3D mesh viewer smoke: textured, animated archer (6 meshes | 55 bones | SKN ok | 141 animations | 6/6 textures | animated; 448 MB WS)
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.msh
# .skn opens the sibling .msh; ACT matching (log "ACT archer: 18 files, 2043 actions", info ACT "Event_Mq36_03_1_sc03" (2 signals)):
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.skn
# --anim + FX + audio smoke: ThorHammer on the cleric ([13] Cl_Skill1_ThorHammer, ACT "Skill_ThorHammer" (173 signals), FX: 18 inst, 72 part, 7 cards; 427 MB WS / 474 MB private)
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.skn --anim ThorHammer

# Persistence smoke: close via title-bar X (or maximize first), relaunch with no args -> layout/window/session restored
.\build-release\dntools.exe

# Standalone tests (built with direct clang++ commands, see ..\BUILD.md)
J:\dntool\test\pak_core_test.exe        # default 5,269 checks / 0 failures (~75 s); --full 5,287 checks
J:\dntool\test\dnt_core_test.exe        # ALL PASS 517 passed / 0 failed
J:\dntool\test\dds_test.exe             # ALL PASS 416 checks / 0 failures
J:\dntool\test\mesh_test.exe            # ALL PASS 1,147 checks / 0 failures
J:\dntool\test\act_test.exe             # ALL PASS 1,008 checks / 0 failures
J:\dntool\test\effect_test.exe          # ALL PASS 677 checks / 0 failures
J:\dntool\test\mesh_renderer_test.exe   # ALL PASS 303 checks / 0 failures (DX11 hardware; incl. look_camera/move_camera)
J:\dntool\test\fx_test.exe              # ALL PASS 262 checks / 0 failures (EffectSystem OverLine/ThorHammer + DX11 FX render)
J:\dntool\test\audio_test.exe           # ALL PASS 774 checks / 0 failures (decoders/mixer/scheduler/waveOut)
J:\dntool\test\shader_pack_test.exe     # ALL PASS 13,128 checks / 0 failures (SHD0/SHD1 + reference CLI diff)
J:\Temp\opencode\persist_build\persist_test.exe      # core 250 checks / 0 failed (built with -DDNTUI_PERSIST_NO_IMWINDOW)
J:\Temp\opencode\persist_build\persist_test_imw.exe  # real ImwWindowManagerDX11; 382 checks / 0 failed
J:\Temp\opencode\dntool_ui_check\log_wrap_test.exe   # built by build_log_wrap_test.bat; ALL LOG WRAP TESTS PASSED
```

UI component harnesses:

```bat
rem compile every component to an object under J:\Temp\opencode\dntool_ui_check
J:\dntool\test\ui_syntax_check.bat

rem headless ImGui smoke + benchmark harness (builds imgui + src\ui into ui_smoke.exe and runs it)
J:\dntool\test\ui_smoke.bat
```

Equivalent single-TU syntax check:

```bat
clang++ -std=c++20 -Wall -Wextra -Wpedantic -c -I J:\dntool\lib\ImWindow -I J:\dntool\lib\ImWindow\Externals\imgui -I J:\dntool\lib\ImWindow\Externals\imgui\backends -I J:\dntool\src J:\dntool\src\ui\text_view.cpp -o J:\Temp\opencode\dntool_ui_check\text_view.o
```

Latest smoke output (this machine):

```
== Fonts ==
  add_fonts 9.9 ms, atlas Build 179.4 ms, atlas 2048x2048, fonts=2
== Grid 207k x 492 (900x600 viewport, 40 frames) ==
  avg 0.122 ms, max 0.300 ms, cell_text calls/frame=198
== TextView 200k lines unwrapped ==
  avg frame 0.031 ms (incl. whole NewFrame/Render)
  after click: sel=(5,1) events=1
  after DownArrow: sel=(6,1) events=2
  after Ctrl+End: sel=(206999,492)
  after Ctrl+C: clip='3519474' selected='3519474'
  after badge click: badge_clicks=1
  auto_fit_all (493 cols x 96 samples): 2.38 ms; widths[0..3]=72 76 73 198
== TextView ==
  first search hit at line 0 (match at line 1)
  wrap layout + first frame: 130.79 ms
  wrap mode avg frame: 0.033 ms
ALL UI SMOKE TESTS PASSED
```

The harness also checks `TextDocument` (CRLF/CR/LF, UTF-8 BOM, UTF-16LE BOM, CP949 auto-detection/search/decoding, invalid UTF-8 bytes, tab/control sanitisation, 5000-char line cap, backward/wrapped search, file loading) and threaded `LogView` appends. It is not a substitute for a real DX11 run (no window/texture present), but it exercises the exact ImGui code paths (clipper, child scroll, hit testing, keyboard events, clipboard callbacks).
