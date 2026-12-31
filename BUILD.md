# Build & Run Guide — dntools (native C++20)

Everything here is for the native C++20 project at `J:\dntool`.

## Requirements
- **Windows x64** with a desktop session and a **Direct3D 11 capable GPU/driver** to run the GUI (the CLI needs no display).
- **clang 23** (target `x86_64-w64-windows-gnu`): `J:\clang\bin\clang++.exe` (C++20) and `J:\clang\bin\clang.exe` (C11).
- **CMake 4.2.1**: `J:\cmake\bin\cmake.exe`.
- **Ninja 1.13.2**: `J:\sfk\ninja.exe`.
- All three bin directories are expected on `PATH` (`clang`, `clang++`, `cmake`, `ninja` resolve in a normal shell).
  If not, add `J:\clang\bin;J:\cmake\bin;J:\sfk` to `PATH` or use the full paths shown below.
- No package manager or external SDK. Third-party code is vendored under `lib/`:
  - `lib/ImWindow/` — ImWindow (docking + custom-frame window manager), `ImWindowDX11` backend, `ImWindowEasyWindow`/`EasyWindow`, `Externals/imgui` (**Dear ImGui 1.91.9**), `JsonStthm`. Contains five intentional local ImWindow patches: (1) the Route A font hook (`ImwConfig.h` defines `IMW_CUSTOM_FONTS(io)` → `dntui::install_fonts_before_init(io)`; `ImwWindowManager.cpp::Init()` calls it); (2) main-window close — `OnClosePlatformWindow` lets the main window close even with non-closable panels and invokes `SetMainWindowCloseCallback` before queuing DESTROY (title-bar X / `CloseMainWindow()` exits with code 0); (3) `ImwContainer::Paint` panel splitters — 9 px hit area, 1.5 px `#666666` line (2 px `#5b9bd5` hover / `#9fd0ff` drag) + centered 44 px grip pill (`#9a9a9a`, blue on hover/drag), `ResizeNS`/`ResizeEW` cursors (`m_bVisibleDragger` stays false); (4) `Externals/EasyWindow/EasyWindowWin32.cpp` — manual borderless resizing clamps to the minimum window size (480x320) while keeping the opposite edge anchored, and the window class loads the embedded icon (resource id 1) with the stock `IDI_APPLICATION` fallback; (5) **no-flicker live window resize** — composition swap chain (`CreateSwapChainForComposition`, 2-buffer flip-sequential BGRA, `DXGI_SCALING_STRETCH`) hosted by a DirectComposition visual in a `WS_EX_NOREDIRECTIONBITMAP` window (`E_FLAG_NO_REDIRECTION_BITMAP`); grow-only oversized buffer + visual clip; grow frames paint/present synchronously in `WM_NCCALCSIZE` before the window adopts the new size, shrink/mixed frames are deferred to `WM_SIZE` after the window shrinks so no transparent strip can open; each resize frame uses single `Present(0,0)` + `SetClip` + `Commit` + `WaitForCommitCompletion` + `DCompositionWaitForCompositorClock` (dynamic `DwmFlush` fallback on pre-Win11), with an Intel iGPU VBlank workaround and legacy BitBlt fallback for the drag-preview window (see `research/IMWINDOW_BUILD.md` patch 5).
  - `lib/zlib-turbo/` — zlib-turbo 1.4 (zlib-compatible C library, levels 0-12; `zlibstatic` target).
  - `lib/tracy/` — vendored [Tracy](https://github.com/wolfpld/tracy) v0.15.1 (client/server + capture/csvexport sources). Optional and **not built by default**; see "Optional Tracy profiler" below.
  - `src/audio/vendor/` — vendored `stb_vorbis.c` (v1.25, OGG Vorbis) and `minimp3.h` (CC0, MP3), `#include`d by `src/audio/audio_decode.cpp` (not separate CMake sources). No Media Foundation / external codec DLLs.
- Windows SDK headers/libs come from the clang MinGW sysroot (`d3d11`, `dxgi`, `dcomp`, `d3dcompiler`, `winmm`, `ole32` are linked).

## Configure & build
Run from `J:\dntool`:

```powershell
# 1. Configure (once; Ninja re-runs CMake automatically when CMakeLists.txt changes)
J:\cmake\bin\cmake.exe -S . -B build-release -G Ninja `
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release

# 2. Build
J:\cmake\bin\cmake.exe --build build-release
#    equivalent: J:\sfk\ninja.exe -C build-release
```

- Shorter form once the cache exists: `cmake --build build-release` (or `ninja -C build-release`).
- **Static + LTO + strip are automatic** (`CMakeLists.txt`): Release compiles/links every target with `-flto=full`; `dntools`/`dntools_cli` link with `-static -static-libgcc -static-libstdc++` (libc++/libc++abi/libunwind/compiler-rt and ImGui/ImWindow/zlib-turbo are all inside the exe; only Windows system DLLs remain imports) and run `llvm-strip -s` as a POST_BUILD step (`CMAKE_STRIP` = `J:/clang/bin/llvm-strip.exe`). No extra configure flags are needed.
- **PDB symbols are automatic** (`DNTOOLS_BUILD_PDB=ON` by default): app sources **and** the linked static libraries (`ImWindow`, `imgui`, `zlibstatic`) compile with `-g -gcodeview` and ld.lld links with `-Wl,--pdb=<build>/dntools.pdb` / `dntools-cli.pdb`, producing `dntools.pdb` and `dntools-cli.pdb` next to the executables (~21.8 MB, CodeView modules/publics/procedures + source files for app, ImWindow, ImGui and zlib-turbo). The PE debug directory/RSDS record survives `llvm-strip -s` and points at the PDB, so DbgHelp/Tracy sampling/WinDbg can resolve function names; use `-DDNTOOLS_BUILD_PDB=OFF` for a symbol-less release build. **Do not pass plain `-g` in `CMAKE_CXX_FLAGS`/`CMAKE_C_FLAGS` on MinGW**: plain `-g` emits DWARF, and mixing DWARF objects with CodeView/PDB in an LTO link crashes ld.lld (`LLVM ERROR: cannot debug circular reference to unnamed type`); use `-fno-omit-frame-pointer` only and let `DNTOOLS_BUILD_PDB` add `-g -gcodeview` everywhere.
- Build only the app (skips the unused `imgui2` sample and `zlib_test` side targets): `ninja -C build-release dntools`.
- Debug build (separate tree, enables the D3D11 debug layer in ImWindow): configure with `-B build-debug -DCMAKE_BUILD_TYPE=Debug`.
- Stale cache / toolchain moved: delete the build directory (`Remove-Item -Recurse -Force build-release`) or pass `--fresh` to configure.
- `compile_commands.json` is generated at `build-release/compile_commands.json` (`CMAKE_EXPORT_COMPILE_COMMANDS ON`).

### Optional Tracy profiler (default OFF)
`DNTOOLS_ENABLE_TRACY` defaults to **OFF**. Normal builds compile no Tracy source, include no Tracy headers and link no Tracy library; `src/ui/tracy_profiler.hpp` expands all instrumentation macros to no-ops.

To build with profiling (separate tree recommended):
```powershell
J:\cmake\bin\cmake.exe -S . -B build-tracy -G Ninja `
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release `
  -DDNTOOLS_ENABLE_TRACY=ON
J:\cmake\bin\cmake.exe --build build-tracy
```
This builds the vendored `TracyClient` static library (`TRACY_ENABLE=ON`, `TRACY_STATIC=ON`, `TRACY_ON_DEMAND=ON`, `TRACY_NO_FRAME_IMAGE=ON`), defines `DNTOOLS_ENABLE_TRACY=1` and links it into `dntools.exe` / `dntools-cli.exe`. Instrumentation: `FrameMark` per `runApp` loop iteration (`Run(false)`+`Run(true)`), zones `App.loadPaks`, `App.selectFile`, `UI.drawViewerPanel`, `UI.drawFilesPanel`, `UI.drawDntCanvas`, `UI.drawUiViewer`, `UI.drawMeshViewer`, `UI.drawActViewer`, `UI.draw3DCanvas`, `MeshRenderer.render`, `EffectSystem.evaluate`, plus GUI start message and main thread name.

Capture a trace with `tracy-capture.exe` (build from `lib/tracy/capture` or use a Tracy release) while the app is running (TCP port 8086):
```powershell
tracy-capture.exe -o trace.tracy -f -s 5
# launch build-tracy\dntools.exe while capture is waiting; then export with tracy-csvexport
tracy-csvexport.exe trace.tracy > trace.csv
```
The Tracy tools can be built from source with clang MinGW (Tracy capture/csvexport CMake needs CPM-downloaded capstone/zstd/ppqsort/json; configure with `-DNO_ISA_EXTENSIONS=ON -DNO_LTO=ON "-DCMAKE_CXX_FLAGS=-include atomic" "-DCMAKE_CXX_STANDARD_LIBRARIES=-lws2_32 -lsecur32 -ldbghelp"`). Full evidence is in `research/CPP_VERIFICATION.md` §34.

### Profiling build (`build-profile.bat`: Tracy + PDB + frame pointers)
For low-level Tracy sampling / source-line heat maps build the separate `build-profile` tree via `build-profile.bat` (or equivalent commands):
```powershell
J:\cmake\bin\cmake.exe -S . -B build-profile -G Ninja `
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_CXX_FLAGS="-fno-omit-frame-pointer" -DCMAKE_C_FLAGS="-fno-omit-frame-pointer" `
  -DDNTOOLS_ENABLE_TRACY=ON -DDNTOOLS_BUILD_PDB=ON
J:\cmake\bin\cmake.exe --build build-profile
```
Do **not** put plain `-g` in `CMAKE_CXX_FLAGS`/`CMAKE_C_FLAGS`: `DNTOOLS_BUILD_PDB` already adds `-g -gcodeview` to the app and vendored static libraries; plain `-g` produces DWARF and mixing DWARF with CodeView/PDB in the LTO link crashes ld.lld (`LLVM ERROR: cannot debug circular reference to unnamed type`). The resulting `build-profile\dntools.exe`/`dntools-cli.exe` include Tracy + PDBs (`dntools.pdb`, `dntools-cli.pdb`) and frame pointers; run the exe elevated to let Tracy's call-stack sampling resolve symbols via DbgHelp.

### `build.bat` and `PAUSE`
`build.bat` is the human double-click script:

```bat
cmake -S . -B build-release -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release && cd build-release && ninja
PAUSE
```

**It ends with `PAUSE`, so it blocks until a key is pressed.** Automation and agents must invoke `cmake` / `ninja`
directly as shown above instead of calling `build.bat`.

## Output paths
| Path | What |
|---|---|
| `build-release\dntools.exe` | Main application, **Windows GUI subsystem** (PE subsystem 2, ~3.72 MB without Tracy / ~3.85 MB with Tracy; statically linked with full LTO and post-build `llvm-strip -s`: libc++/libunwind/ImWindow/ImGui/zlib-turbo are embedded, only Windows system DLLs are imported; application icon embedded from `resources/app.rc` + `resources/app.ico`, extracted from the Dragon Nest launcher). Launching it from Explorer/desktop/shortcut opens only the DNTool window — no console window. With CLI arguments it attaches to the parent console (`AttachConsole`) or binds inherited redirected stdout/stderr handles, so `dntools.exe ls …` still prints from `cmd.exe` and `Start-Process -RedirectStandardOutput`. |
| `build-release\dntools.pdb`, `build-release\dntools-cli.pdb` | CodeView PDB symbol files generated by default (`DNTOOLS_BUILD_PDB=ON`, ~21.8 MB) next to the executables, including symbols for app sources plus ImWindow/ImGui/zlib-turbo. Built with clang `-g -gcodeview` + `ld.lld -Wl,--pdb=...`; the PE debug directory (RSDS record pointing at the PDB) survives the post-build `llvm-strip -s`. Disable with `-DDNTOOLS_BUILD_PDB=OFF`. |
| `build-release\dntools-cli.exe` | Console-subsystem twin (PE subsystem 3, ~3.50 MB, same static/LTO/strip/icon settings) built from the same `DNTOOLS_SOURCES` (`OUTPUT_NAME dntools-cli`). Use it for PowerShell pipelines/scripts/automation that capture output (PowerShell does not capture a GUI-subsystem exe's stdout with `&`). |
| `resources\app.rc`, `resources\app.ico` | Application icon resource (id 1, 48/32/16 px, from the Dragon Nest launcher) compiled into both exes on every build |
| `build-release\lib\ImWindow\libImWindow.a` | ImWindow static library |
| `build-release\lib\ImWindow\Externals\imgui\libimgui.a` | Dear ImGui 1.91.9 static library |
| `build-release\lib\zlib-turbo\libzs.a` | zlib-turbo static library linked into `dntools.exe` (no `zlib.dll` needed at runtime) |
| `build-release\lib\ImWindow\Externals\imgui\imgui2.exe` | Side product of the vendored ImGui subproject; not used by `dntools.exe` |
| `build-release\compile_commands.json` | Compilation database |
| `test\*_test.cpp` (+ `persist_test.cpp`, `log_wrap_test.cpp`, `ui_smoke.cpp`, `ui_smoke.bat`, `ui_syntax_check.bat`) | Standalone test **sources** (sources only in the clean tree; compiled `test\*.exe` outputs removed in cleanup and git-ignored). Registered as CTest targets (`cmake/dntools_tests.cmake`) and also buildable with the direct `clang++` commands in each test header / the test table below. `persist_test` builds into `J:\Temp\opencode\...`. |

## Run

### GUI
```powershell
# Empty GUI
.\build-release\dntools.exe

# GUI with startup inputs: PAK files or ONE directory of PAKs, optional subfile to open
.\build-release\dntools.exe --gui L:\DragonNest\Resource00.pak L:\DragonNest\Resource01.pak
.\build-release\dntools.exe --gui L:\DragonNest --file resource\ext\npctable.dnt
.\build-release\dntools.exe --open L:\DragonNest --file resource\ext\npctable.dnt   # --open is an alias of --gui

# 3D mesh viewer: textured, animated archer (auto-links sibling .skn/.ani/.act)
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.msh
# Selecting a .skn opens the sibling .msh in the 3D viewer (falls back to text summary if none):
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.skn
# --anim <substr>: pick the first ANI choice/animation whose name contains <substr> (case-insensitive)
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.skn --anim ThorHammer
# Playable ACT viewer: selecting a .act opens the 3D viewport with an action picker
# (action combo, < Prev / Next >, Play/Pause, Restart, frame slider) playing the action's linked
# animation + ACT-driven FX + signal-11 audio. Compound playlists show a child-.act combo.
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.act
# --anim <substr> also works for ACTs: picks the first action whose name contains <substr>
# (searches the other compound-playlist children too), e.g. Skill_ThorHammer_PVP here:
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.act --anim Skill_ThorHammer
# ACT with no sibling mesh: plays effects/audio only on the action's frame length
.\build-release\dntools.exe --gui L:\DragonNest\Resource04.pak --file mapdata\resource\prop\brokendamage\anta_a_present_crystal_bomb.act
# Non-playable / empty ACTs (or parse errors) fall back to the full ActViewer text dump.

# A directory argument loads every *.pak inside it (sorted). --file takes a PAK subfile path
# without leading backslash, e.g. resource\ext\npctable.dnt, resource\uistring\uistring.xml, a .dds path.
# Options after --gui/--open: [pak files or one folder...] [--file <subfile>] [--anim <substr>].
# With no arguments the GUI starts with an empty workspace (the last session is not reopened).
```

- The GUI **needs an interactive desktop with a DX11 GPU**. Without a DX11 device a MessageBox reports the failure and the process exits; there is no headless GUI mode.
- Window title `DNTool - PAK / DNT / DDS viewer`, initial size 1600×900.
- Layout: **Files** panel left (22 %), **Viewer** panel right (78 %), **Logs** panel at the bottom of the left column (32 % of that column). Panels are dockable/floatable/resizable by ImWindow (window resize has a minimum size of 480x320; dragging any edge/corner stops at the minimum while the opposite edge stays anchored); **View -> Reset default layout** restores this docking (22/78 split and 68/32 left column, closing floating panels). **Live resize is flicker-free:** the main (and each floating) DX11 window uses a DirectComposition-hosted composition swap chain with no redirection surface (`WS_EX_NOREDIRECTIONBITMAP`) and a grow-only oversized buffer; the visual clip is the logical client size. Grow steps paint/present synchronously in `WM_NCCALCSIZE` before the window adopts the new rect; shrink/mixed steps are deferred to `WM_SIZE` (after the window shrinks) so the smaller visual never leaves a transparent strip inside the old larger window. Each resize frame uses a single `Present(0,0)` followed by `SetClip` + `Commit` + `WaitForCommitCompletion` + `DCompositionWaitForCompositorClock` (dynamic `DwmFlush` fallback on older Windows), then the loop skips the duplicate frame and sleep so resize messages are processed at refresh rate. Frame pacing follows the refresh rate of the monitor containing the focused platform window, falling back to the main window (`MonitorFromWindow` + `EnumDisplaySettingsW`, re-checked on focused-window/monitor change / every 1 s: 100 Hz → ~100 FPS, moving to a 60 Hz monitor → ~60 FPS). Idle power saver: after 1 s with no input and no 3D/ACT playback or pack job, the loop drops to 5 FPS and blocks in `MsgWaitForMultipleObjectsEx(...QS_INPUT...)` until input arrives. Floating ImWindow panels (e.g. the Viewer as a separate window) have their own ImGuiContext; input hash/wake detection and the all-windows-minimized check aggregate every platform window, and pacing uses the focused platform window's monitor refresh rate, so dragging/orbiting in a floating viewport runs at full refresh instead of being throttled by the main window's idle state. All `Sleep` calls were replaced with `dntui::precise_sleep` (`src/ui/precise_sleep.cpp`, high-resolution waitable timer per thread, ~16.000 ms for `precise_sleep(0.016)`, no legacy fallback).
- Menu **File**: Open PAK(s)…, Open folder of PAKs…, Pack folder…, Repack / Strip encryption…, Close all PAKs, Exit. Toolbar: Open PAKs, Open Folder, Pack…, Repack…, Close All.
- Viewer by file extension: `.dnt`/`.ext` → DNT grid viewer; `.dds` and `.tga`/`.bmp`/`.png`/`.jpg`/`.jpeg` (`src/viewers/image_formats.*`) → image viewer with DX11 texture; `.msh` or `.skn` (sibling `.msh`) → 3D mesh viewer (DX11 offscreen render: SKN materials/textures, auto-linked sibling `.ani` + `.act` action matching, ACT-driven FX rendering, ACT sound playback, 3-row toolbar: mesh info + matched action; ANI-file/animation combos, Play/Pause, frame slider; Wire, Grid, FX toggle, Reset view, Vol 0-100 % default 10 %, BG viewport colour picker (default `#333333`, session-only), FX stats `FX: N inst, N part, N cards`; Unity Scene-view camera: LMB drag orbit, RMB drag FPS look in place, MMB drag pan, wheel dolly/zoom, WASD fly/strafe, Q/E (or Ctrl/Space) down/up, Shift 3× speed, F/Reset view — works while hovering or dragging even when paused, disabled while typing in a text field or when a popup is open; click focuses the viewport; tooltip `LMB orbit, RMB look, MMB pan, WASD/QE move, Shift 3x, wheel zoom, F reset`; 60 fps playback); `.act` → **playable ACT viewer** in the 3D viewport (see the ACT viewer notes below), falling back to the full ActViewer-style text in the text viewer (`parse_act` + `build_act_text`) when parsing fails or the ACT has no actions/playable children; `.ani` → text summary (compound child list or animations list); `.eff` → text summary (version/frames/resources/elements); `.ptc` → text summary (version/emitters/bbox/textures); `.ui` → **UI layout viewer** (Eternity Engine UI File 0.3 parser `src/viewers/ui_layout.*`; **Preview** tab draws the dialog on a design-space canvas: background `dlgTextureName` with optional 9-slice frame or flat color, template sprites from `UIT_<template>.dds` / UI atlas, Static 9-slice, variable-width Button/RadioButton 3-slice, TextureControl textures, CheckBox/RadioButton button+icon rects, uistring.xml text with alignment/color/shadow, `initState` hidden/disabled handling, **Hidden**/**Outlines** toggles; **Structure** tab shows dialog info, templates/elements and controls/properties with resolved strings in TextView; fallback to parse-error text on bad files); binary stage `.ini` (`default`, `grasstable`, `colbuild`, `navigation`, `copyinfo`, `bakeventareainfo` via `parse_stage_ini`) → structured dump; `.xml`, `.lua`, `.txt`, other `.ini`, `.dmv`, other text-like → virtualized text viewer; `.dat` → shader-pack decoder (`pak::parseShaderPack`: `SHD0`/`SHD1` summary + per-shader entries in a `TextView`, non-pack fallback to metadata + hex); anything else → metadata + hex preview of the first 64 KiB. **Binary** button in the Viewer header (DNT/Image/Mesh/Act/Ui/EtWorld): toggles a hex+ASCII dump of the full file (64 KiB display cap, true size shown) and back without disturbing renderer/animation state.
- Timing: playhead uses wall-clock; `m_meshFrame += wallDelta * 60` (`steady_clock` delta, not `ImGui::GetIO().DeltaTime`), loop wrap `fmod`, FX update/seek, audio scheduler position; camera fly uses `wallDelta` clamped 0.25 s. **Loop checkbox** (`m_meshLoop`, default ON) is in both mesh and ACT toolbars; off stops at the last frame (`m_meshFrame = fc-1`, `m_meshPlaying = false`, audio paused), Play from the end restarts at frame 0, and checking Loop again while stopped on the end frame auto-resumes playback from frame 0 (only on the toggle, so pausing at the last frame with Loop ON stays paused). The frame slider only clamps `m_meshFrame` to `fc-1` while paused (clamping every frame while playing pinned playback at the end frame when the real-time step per GUI frame was < 1 frame; fixed). `.msh` / `.skn` viewer notes: camera = `Camera{yaw=45, pitch=-30, distance=400, target}` in normalized model space (~60 extent); `MeshRenderer::look_camera` (RMB look in place: yaw −= dx·0.20, pitch −= dy·0.20, clamp ±89°, eye fixed) and `move_camera` (WASD/QE along the turntable basis, input normalized, speed = 60·dt·(Shift ? 3 : 1) units, target+eye move together). Sibling `.skn`, `.ani` and `.act` are looked up by same dir/stem (case-insensitive) through `Workspace::findIgnoreCase`; compound playlists expand child ANIs/ACTs through `Workspace::findAsset` (the ACT library provider uses `findAsset(name, dir)`); `.act` actions are matched to the selected animation (`chooseAction` token rules) and shown in the info line / log (`ACT archer: 18 files, 2043 actions`, `ACT "Event_Mq36_03_1_sc03" (2 signals)`); `.dds` texture bytes are resolved through `findAsset(ddsName, m_meshDir)` and cached per scene (toolbar shows `loaded/total textures`); `findAsset` uses the ranked asset lookup order (same dir → parent dir → extension-specific roots such as `resource\particle`, `resource\effect`, `resource\char`, `resource\texture`, `resource\weapon`, `resource\sound` → any dir, prefix tie-break) and is cached per `(dir, name)`, which matters because the client has **1,219 duplicate DDS basenames**; FX assets (`.ptc`/`.eff`/`.dds`/`.skn`/`.msh`) are resolved by the same workspace-ranked asset provider and cached by `EffectSystem`. The frame slider prints `%.0f` followed by a separate `/ N f` label (`SliderFloat` supports only one float in its format). Row 3 and the viewport are shared helpers `draw3DControlsRow()` / `draw3DCanvas(fc)` with the ACT viewer. The renderer shows `N meshes | N bones | SKN ok/no SKN | N animations | ... | animated/static`. Smoke: `cleric.skn --anim ThorHammer` → `[13] Cl_Skill1_ThorHammer`, `ACT "Skill_ThorHammer" (173 signals)`, `FX: 18 inst, 72 part, 7 cards`, 427 MB WS / 474 MB private (`dntool_gui_thorham.png`).
- **Playable `.act` viewer:** selecting any `.act` opens `ViewerKind::Act` (`openAct` → `prepareActScene` → `applyActAction` → `drawActViewer`) in the 3D viewport with the `draw3DCanvas` camera/movement controls. **Compound playlists** are flattened into binary leaf entries (`m_actChildChoices`: recursive, depth ≤ 8, visited set, missing/unparseable children logged); a child `.act` combo appears when there is more than one leaf and `loadActChild(i)` switches the scene. **Toolbar row 1:** action combo `[i] name (L f, S sig)` listing every action of the loaded `.act`, `< Prev` / `Next >`, Play/Pause, Restart, Loop checkbox (default ON), and the frame slider `/ N f`; **row 2:** `draw3DControlsRow()` = Wire, Grid, FX, Reset view, Vol 0-100 % (default 10 %), BG colour picker, FX stats. **Timeline:** `playbackFrameCount()` = `max(1, animation frame count, action frame count)` where the action length is `max(action.length, max signal end+1, 1)` clamped to 6000 frames; the playhead advances at 60 fps, loops, re-seeks FX/audio on wrap, and the slider pauses & seeks. **Mesh resolution** (`ensureActMesh` once per loaded ACT): (1) explicit `.msh`/`.skn` names in `ActLibrary::refs(action).meshes` (a `.skn` maps to its sibling same-stem `.msh`, else the `mshFileName` field of the SKN header), (2) sibling `<act stem>.msh`/`.skn` next to the `.act`, (3) any `.msh` in the ACT folder with the longest common stem prefix (`cleric_skill.act` → `cleric.msh`); `loadActMesh` also loads the paired `.skn` and logs `ACT mesh: …`. **Animation:** `findActAnimation` matches normalized `link_ani_name` (then the action name) against ANIs: explicit `.ani` refs in the action string tables first, then every `.ani` in the mesh folder and ACT folder (compound ANIs expanded; parsed ANIs are cached in `m_meshAniChoices` for the session). A match selects the animation (`m_meshChoice`/`m_meshAnimIndex`); no match keeps the static rest pose; `m_overrideAction` pins the chosen action so only it drives `EffectSystem` and the signal-11 `ActAudioScheduler`. **Effect-only playback:** acts without a resolvable mesh show `mesh: none (FX/audio only)`; `MeshRenderer::set_scene` gives an empty `Msh` nominal bounds `-100..100` (`raw_extent 200`, `norm_scale 0.3`) so FX raw coordinates normalize sensibly, and FX/audio play over the action timeline (e.g. `[3] Idle3_S3`, 780 f, 5 FX cards). `--anim <substr>` in ACT mode calls `selectActActionByName` (current actions first, then the other compound children, restoring the original child on no match). Verified: `cleric.act` (`cleric_basic.act`, 85 actions, `[1/85] "Stand"`, link `CH_Cleric_10001_Stand`, 90 f, 32 signals, mesh `cleric.msh`, anim `CH_Cleric_10001_Stand`), `cleric.act --anim Skill_ThorHammer` (`cleric_skill_1st_paladin.act`, `[21/30] "Skill_ThorHammer_PVP"`, 330 f / 176 signals, anim `Cl_Skill1_ThorHammer`, `/ 331 f`, cleric mid-swing with lightning-wing FX; `dntool_act2.png`, `dntool_act3.png`), `anta_a_present_crystal_bomb.act` (FX-only; `dntool_act_fxonly.png`).
- **FX (particles/effects/decals):** `EffectSystem` simulates ACT signals 12 (`.ptc`), 33 (`.eff`), 51 (`.dds` decals) and 79/80 (stop/fade) at 60 fps with a bit-exact deterministic PRNG and deterministic seek/wrap; `MeshRenderer` draws them in the same offscreen target after meshes/grid (non-bump mesh cards → non-bump particles → bump last; cached D3D11 blend states (DEST_ALPHA index maps to ONE, as in the game client), FX alpha ref 1/255 on mesh cards (game PS 69973/102666: discard only alpha8 < 1), lit cards, bump back-buffer refraction; DiffuseUVScroll* EFF mesh cards sample SKN `g_MaskTex` and scroll diffuse UV by `mask.r * frac(scroll * time)` with alpha `* mask.a`). **Game shader integration:** `DntApp::init` passes a `ShaderPackProvider` (`readAssetBytes`) to `MeshRenderer::set_shader_pack_provider`; `MeshRenderer::load_game_shaders()` parses SHD1 `resource\sharedeffect\dnshaders2.dat` from the loaded PAKs and creates the actual client DXBC shaders. Game captures + IDA (`BGFXBridge::LoadCompiledShaderPack` → `sub_140BA9B10` fx-name mapping) mapped: EFF cards use game `vs_default` (identity matrices, CPU NDC projection, 2208-byte cbuffer, 32-byte POSITION/NORMAL/TEXCOORD0) + `fs_flat` / `fs_flatuvscroll` / `fs_diffuseuvscroll` / `fs_diffuseuvscrolltiling` chosen from `FxSubMesh::fx_name`; particle quads use a thin `game_sprite_vs` output-order adapter (VS output semantic order must match PS input order!) + `fs_particle` / `fs_particle_bump`; blends whose source factor ignores alpha (`ONE`/`SRC_COLOR`, e.g. RenderDoc EID 179 `eye_zun_t_fire06_gray.dds`) use a cached premultiplied-alpha DDS variant + premultiplied vertex RGB. Decals, `DiffuseEmissiveUVScroll`, rim/turbulence variants and missing pack fall back to the built-in HLSL. The toolbar `FX` checkbox shows/hides the pass. Files: `src/viewers/effect_system.{hpp,cpp}` + FX pass in `mesh_renderer.{hpp,cpp}`; tests `test\fx_test.exe` (268 checks, incl. DX11 render with game SHD1 shaders active) and `test\mesh_renderer_test.exe` (303 checks).
- **Audio (ACT signal 11):** `src/audio/{audio_decode,audio_player,act_audio}.*` — self-contained decoders (stb_vorbis OGG, minimp3 MP3/MP3-in-WAV, built-in RIFF WAV; magic-first detection), 44.1 kHz stereo s16 software mixer (VOICE slot arbitration, loop dedup, 3D retrigger cut per signalId/filename, fades, 64 MiB PCM cache, default volume 10 %), waveOut output via dynamically loaded `winmm.dll` with a null-output fallback, and a wall-clock `ActAudioScheduler` (fires once at `startFrame/60` s; reverse silent). Wired into the mesh viewer (Vol slider, Play/Pause, seek, loop wrap); errors/asset misses go to the Logs panel. Vendored `src/audio/vendor/stb_vorbis.c` / `minimp3.h` are `#include`d by `audio_decode.cpp` (do not add them to CMake). Tests: `test\audio_test.exe` (774 checks).
- **EtWorld map/grid viewer (`mapdata\Infomation` or `*GridInfo.ini`):** opens in `ViewerKind::EtWorld` (`src/viewers/etworld.*` parser + `etworld_scene.*` CPU scene builder + `MeshRenderer` terrain/prop passes). Selecting `mapdata\infomation` enumerates all `mapdata\grid\*\gridinfo.ini` grids (1,069 entries incl. nested `2-2a\27_gwang2`) and defaults to `1-1a`; selecting a `GridInfo.ini` opens that grid. **Toolbar:** Preview/Structure tabs, filterable Grid combo, Terrain/Props/Water/Rivers toggles (default ON), Event Areas/Triggers/Decals/Navmesh overlays (default OFF), Wire, **Grid (default OFF for EtWorld; mesh/ACT viewers keep it ON)**, Reset view, BG colour, **Animate props** (full-world 60 fps CPU-animated ActProps, default OFF) and **Animate prop (N)...** combo (`proptable.dnt`-driven ActProp preview: resolves SKN+MSH, `_AniName`, `_ActName`, deterministic `_DefaultAction` and `link_ani_name`, plays ANI + ACT FX + signal-11 audio in the shared 3D viewport at 60 fps; `<< Back to full map` restores map preview); summary line (`grid | sectors/units | terrain blocks/tris | props loaded/total (missing/failed) | water planes (+rivers, quads) | textures resolved/total` + overlay counts). **Structure** tab lists world/grid info, sector center/origin, terrain vertices/height range/alpha/TexTable blocks/attribute/sector size, water (old/`WATE` v1), prop list (name/pos/rot/scale/id), event areas, sound BGM/envs, decals, triggers. **Preview:** 4-layer textured terrain built from `Height.ini`/`AlphaTable.ini`/`TexTable.ini` in 50×50-tile blocks (diagonal split A,C,D/A,D,B; per-layer world-XZ UV, distance/rotation, weights A,R,G,B), props from `PropInfo.ini` (v0 legacy and `PROP` v1–v3; `Light.skn`/`Camera.skn` class handling limited to skipping `Camera.skn`) resolved by SKN/MSH basename under `mapdata\resource\prop` and placed with the client `MatrixEx` pitch/roll/yaw + scale + sector `vOffset`, water with a generated in-memory RGBA8 DDS alpha texture (`__world_water_alpha_<x>_<y>.dds`), river strips (`WATE` v1), and optional Event Area / **Trigger hitbox** (`EventAreaInfo.ini` boxes linked by `unique_id` to `Trigger.ini` `ParamTypeEnum::EventArea=6` refs; translucent + bright wireframe edges) / Decal / Navmesh overlays, and **full-world CPU-animated ActProps** (`Animate props` checkbox: `proptable.dnt` per-instance 60 fps ANI/ACT skinning via `MeshRenderer::set_dynamic_meshes`/`update_dynamic_mesh` + `EtWorldScene::dynamic_slots`/`update_etworld_animated`; 1-1a 19/36 loaded / 6 skins / 21,721 verts, sainthaven 82/111 / 85 skins, ~1.0–1.5 ms/frame update for 1-1a; world-prop FX/audio not included, single-prop preview provides them). Camera: LMB orbit, RMB look, MMB pan, wheel zoom, WASD/QE fly, Shift 3x, F reset (default distance 122.5 = old 175 zoomed in 30%, pitch -35). Smoke/log: `1-1a` 16 terrain blocks / 80,000 tris + 103/107 props in 89 ms; `100_1a` 64 blocks / 16,644 verts + 163/191 props + 1 water plane + alpha DDS ~215 ms; `sainthaven` 256 blocks / 1,280,000 tris + 1,478/1,478 props / 190 textures ~2.3–4 s (`J:\Temp\opencode\etworld_gui_1-1a.png`, `etworld_gui_100_1a.png`, `etworld_gui_sainthaven.png`, `smoke_etworld_water.png`, `smoke_prop_anim.png`, `smoke_sh_airship2.png`). **Limits:** no world-prop FX/audio (single ActProp preview in the toolbar provides them), no `_IntersectionType` two-pass alpha for overlapping props, planar 4-layer terrain (no cliff two-UV/grass/lightmaps).
- **PAK load / workspace index:** opening a PAK folder opens the files in parallel (up to 8 threads; results keep input order and the first input-order error), merges effective entries (last PAK wins, tombstones hidden), and builds `m_paths`/`m_refs` + lookup indexes: sorted lowercase-path index `m_byLowerPath` and lowercase basename hash-chain buckets (`m_baseHead`/`m_baseNext`) for `findAsset`/`findFile`; the Files tree is built directly from the sorted paths/refs. Loading all 32 client PAKs (313,445 files) takes **~183 ms** (GUI log 185 / 178 / 185 ms; down from ~219 ms and ~940 ms originally; `PakFile::open x32` ~22 ms with 8 workers), output identical to the previous implementation (verified against a pre-change workspace dump; `research/CPP_VERIFICATION.md` §37).
- Startup inputs (`--gui`/`--file`/`--anim`) are loaded at the start of the first `OnGui` frame (not before the loop - ImGui text measurement requires an active frame/font). Command-line inputs win over the saved session.
- **UI state persistence:** `%APPDATA%\dntool\state.json` (fallbacks `%LOCALAPPDATA%\dntool\state.json`, `<exe dir>\dntool\state.json`; override with env `DNTOOL_STATE_FILE`), atomic temp+replace, ≤ 64 MiB, schema version 1. Saves the ImWindow dock layout (panels mapped by class name `Files`/`Viewer`/`Logs`), main window rect + maximized flag (clamped to a visible monitor work area, min 480×320), `files{lastDirs}` (dialog MRU only; `lastPaks`/`lastFile` are **not** saved any more, and legacy keys in old state files are ignored), and viewer settings (`connectIds`, `autoFitAll`, `rowHeight`, `logWrap`, `meshGrid`). State is loaded at start, layout + clamped window rect restored before the first frame, saved synchronously on main-window close via `ImwWindowManager::SetMainWindowCloseCallback` (state captured while the window is still alive, before the queued DESTROY runs), immediately on maximize/restore transitions (`IsWindowMaximized() != win_maximized`), every 1 s (autosave; skips writing when serialized JSON is unchanged) and on exit (`mgr.IsExiting()`, e.g. File → Exit). State writes are atomic temp + `MoveFileExW` **without** `FlushFileBuffers`/`MOVEFILE_WRITE_THROUGH` so autosave on slow/network drives does not block the UI thread (~333 ms hitch on J: before, ~5 ms on C:). If there is no saved layout the default dock (0.78/0.32) is used. Limits: bounds of already-open floating platform windows are not clamped when the monitor layout changes; maximized restore uses the last normal rectangle.
- **Closing:** the title-bar X and File → Exit both quit (exit code 0) even though the docked panels are non-closable (`ImwWindowManager::OnClosePlatformWindow` patch + `SetMainWindowCloseCallback` save hook). Verified maximize + close + relaunch: state JSON `window.maximized=true` with the normal rect kept (182,182 1600×900), layout `Maximized: true`; relaunch opens maximized (`IsZoomed=true`, rect -8,-8 1936×1066, `dntool_gui_maximized.png`).
- **Fonts:** UI = Segoe UI primary with Malgun Gothic merged for Korean-only ranges; mono = Consolas + merged Malgun Gothic (Malgun alone renders ASCII `\` as a Won sign, so paths show real backslashes).
- **Files panel:** summary line (`N PAKs • M files` or the "No PAK loaded" hint), filter box and tree/list only — the Open/Folder/Close/Pack/Repack buttons were removed from the panel (they duplicated the top toolbar and File menu, which are the single action surface). The filter box supports wildcard globs (`*.skn`, `char*.msh`, `?rcher.msh`, path globs `resource\char\*\*.skn`; `;`/`|` = OR alternatives) as well as plain substrings (up to 50,000 matches); filtered results keep the directory tree hierarchy (collapsible, virtualized `ImGuiListClipper` rows, all dirs expanded initially). **Info** button next to **Extensions...** shows per-PAK EwAF256 encryption percentages in a popup (background 8-thread 16-byte header scan, ~138 ms for 32 client PAKs, total 52,915/313,445 = 16.88%, Cancel while scanning, cached until PAKs change). **Extensions...** button next to the summary opens a popup with total counts per extension (`.ext` keys; extension-less files shown by name, sorted by count descending); clicking a row filters by it. Single click anywhere on a directory row (arrow, text, empty right space) toggles expansion; hover spans the full row. **Right-click Extract:** file rows/filter results → *Extract file...* (save dialog); directory rows → *Extract folder...* (folder picker; recursive extraction to `<dest>\<PAK path>` with background job + log); summary line/blank tree → *Extract all files...*. `Workspace::listPrefix` enumerates via sorted lowercase-path index; extraction writes using `pak::writeFileBytes`, rejects `..` path components, and shares the pack/repack job guard (`jobRunning()`).
- **Panel splitters:** visible separator lines + a centered grip pill between docked panels (9 px grab area; `#666666` → `#5b9bd5` hover → `#9fd0ff` dragging; NS/EW resize cursor), implemented in `ImwContainer::Paint`.
- **DNT grid resizer:** header separators use `#4a4a4a` (hover `#5b9bd5`, dragging `#9fd0ff`), ±8 px grab tolerance clamped to half the adjacent column width, row-height bottom edge grab 5 px with a hover/drag highlight; double-click still auto-fits / resets row height.
- **Logs panel:** `LogView` wraps long lines by default (`Wrap` checkbox; toolbar `Auto-scroll | Timestamps | Wrap | Copy all | Export | Clear | counts`), virtualized wrapped rows with incremental cache, auto-scroll pinned to the bottom wrapped row; `wrap` is persisted. `Export` uses `set_export_callback` → save dialog + `export_to_file`; `dntools.log` file sink at `%APPDATA%\dntool\dntools.log` (`DNTOOL_LOG_FILE` override, append mode, flushed per line). Toolbar controls flow across rows at narrow widths; `BeginChild`/`EndChild` are always paired in `LogView::draw_list` (fixes the ImGui `Must call EndChild() and not End()` assertion and unreadable logs after resizing); small/medium wrap layouts re-wrap immediately on resize, wrap mode clears `ScrollX`, auto-scroll pins to `GetScrollMaxY()`.
- Pack dialog: Source folder (Select…), Output `.pak` (Browse…; defaults to `<selected folder>.pak`), compression level slider 0–12, "Encrypt with EwAF256" checkbox. Repack dialog: input PAK list (Add PAKs… / add folder / Clear), **Output folder** (Browse…; 1-to-1 per-PAK output `Resource01.pak -> <folder>\Resource01.pak`, no combined PAK), level slider (default 12), **Multi-threaded (uses all available CPU)** checkbox (default OFF = single-threaded streaming with minimal RAM; ON = auto CPU+memory-aware workers with hover warning; saved in `state.json` as `viewer.repackMultiThread`), encrypt checkbox (unchecked = strip encryption), **Repack / Strip** button. The Repack dialog shows the warning `Backup your files before testing this unless you know what you're doing.` above the inputs.
- Heavy work happens on worker threads; the Logs panel and status text show progress/result.
- **No console window:** `dntools.exe` is linked as a Windows GUI-subsystem executable (`add_executable(dntools WIN32 …)` in `CMakeLists.txt`, PE subsystem 2), so double-clicking / launching from Explorer or a shortcut shows only the DNTool window. The GUI logs into the **Logs** panel (`dntui::app_log()`, 30,000-line ring buffer, Export button + `%APPDATA%\dntool\dntools.log` file sink). Starting the GUI with no arguments does not open a console.

### CLI
Any first argument other than `--gui` / `--open` runs the headless CLI (`pak::runCli`); no window or DX11 device is created. Prefer **`dntools-cli.exe`** (console-subsystem twin, same commands) in scripts and whenever output must be piped/captured. `dntools.exe` also works from `cmd.exe` (it calls `ensureConsoleForCli()`: `AttachConsole(ATTACH_PARENT_PROCESS)`, or `AllocConsole()` when started without a parent console, then reopens `CONOUT$`/`CONIN$`; redirected stdout/stderr pipe or file handles are bound to CRT fd 1/2 with `_open_osfhandle`/`_dup2`). Note: Windows PowerShell's `& .\dntools.exe … | …` does not capture a GUI-subsystem exe's stdout into the PowerShell pipeline — use `dntools-cli.exe`, `cmd /c "dntools.exe … > out.txt"`, or `Start-Process -RedirectStandardOutput`.

```powershell
.\build-release\dntools-cli.exe help x
.\build-release\dntools-cli.exe ls L:\DragonNest\Resource00.pak
.\build-release\dntools-cli.exe find npctable L:\DragonNest\Resource00.pak
.\build-release\dntools-cli.exe dump -f trigger L:\DNresource\Datamine\00001004\Patch00001004.pak out_dir
.\build-release\dntools-cli.exe dump "L:\DragonNest\*.pak" out_dir
.\build-release\dntools-cli.exe pack -l 12 folder out.pak
.\build-release\dntools-cli.exe pack -l 12 -e folder encrypted.pak
.\build-release\dntools-cli.exe repack -l 12 -e in.pak reencrypted.pak
.\build-release\dntools-cli.exe strip-enc in.pak stripped.pak
.\build-release\dntools-cli.exe shaders K:\dnshader\DnShaders.dat out_shaders
.\build-release\dntools-cli.exe shaders dnshaders2.dat out_shaders_dx11
# dntools.exe takes the same arguments (cmd.exe redirect / Start-Process redirection captures its output):
cmd /c ".\build-release\dntools.exe help x > J:\Temp\opencode\cli_out.txt 2>&1"
```

| Command | Description |
|---|---|
| `help` | Prints the command list (`help x` also works — extra args are ignored). |
| `ls file...` | Prints the effective file list of each PAK: paths, count (`Read N files`). `Resource00.pak` → 27,640 files. |
| `find [-r] string file` | Finds paths whose file name matches a case-sensitive substring (or ECMAScript regex with `-r`). |
| `dump [-f pattern] [-r] src... dest` | Extracts non-tombstone entries into `dest\<fullPath>` (auto-decrypts EwAF256, inflates with zlib-turbo). `-f` filters entries (substring, or regex with `-r`); a `src` ending in `/*` or `\*` expands to the `.pak` files in that directory. |
| `pack [-l 0..12] [-e] folder output.pak` | Recursively packs a folder; the selected folder's **parent** is the PAK root (folder name preserved); level default 12; `-e` wraps entries in EwAF256 (key `0x9BA1A303`). |
| `repack [-l 0..12] [-e] src... output.pak` | **DISABLED** (`pak::kRepackEnabled = false`); prints disabled message and returns 1. Implementation retained (CPU+memory-aware parallel workers, `DNTOOL_REPACK_THREADS=N` override) and re-enabled by flipping that switch. |
| `strip-enc src... output.pak` | **DISABLED** — alias for repack without encryption at level 12. |
| `shaders file.dat [outDir]` | Inspects/extracts compiled Dragon Nest shader packs: SHD0 (`DnShaders.dat`, DX9 `.fxb`) and SHD1 (`dnshaders2.dat`, DX11 `DXBC`). Without `outDir` prints a summary (format, entry count, DXBC/stage/param counts, exact EOF); with `outDir` extracts `%03d_<safeName>.fxb` (SHD0) or `.bin` + `.dxbc` (SHD1) using the `%03d_<safeName>` naming. |

The CLI has no DNT commands yet. Verified: `help x`, `ls Resource00.pak` (27,640 files), `shaders` (SHD0/SHD1 summary + extraction, byte-identical to the reference output).

## Test executables

`DNTOOLS_BUILD_TESTS` defaults **ON** (`include(CTest)` in `CMakeLists.txt`, targets in `cmake/dntools_tests.cmake`).
Every test executable is `EXCLUDE_FROM_ALL` so the default `cmake --build build-release` still builds only `dntools` / `dntools-cli`;
each registered test has a `dnt_build_<name>` setup fixture that builds just that target on demand:

```
J:\cmake\bin\ctest.exe --test-dir build-release --output-on-failure
J:\cmake\bin\ctest.exe --test-dir build-release -R "etworld_test|log_wrap_test|dds_test"
```

37 CTest entries (19 tests + 18 build fixtures): `dds_test`, `image_formats_test`, `persist_test_core`, `log_wrap_test`, `ui_smoke`, `ui_syntax_check`, `persist_test_imw`, `pak_core_test`, `mesh_test`, `act_test`, `effect_test`, `mesh_renderer_test`, `fx_test`, `audio_test`, `shader_pack_test`, `ui_layout_test`, `etworld_test`, `prop_table_test`, `stage_ini_test`. Client-data tests are registered only when `L:\DragonNest\Resource00.pak` (or `DN_PAK_DIR`) exists; `dnt_core_test` has a CMake target (`cmake --build build-release --target dnt_core_test`) but is registered only when its extracted DNT fixture corpus + `uistring.xml` are present. Verified: **37/37 CTest entries passed (~126 s)**; fast subset `dds_test`, `image_formats_test`, `etworld_test`, `ui_layout_test`, `persist_test_core` 12/12.

Tests also live in `test\` as standalone console programs that can be built directly with the `clang++` commands below (run from `J:\dntool`); test sources compile with `-O2 -fno-lto` and share `zlibstatic`.

| Test | Source → exe | Command | Verified result |
|---|---|---|---|
| PAK core | `test\pak_core_test.cpp` → `test\pak_core_test.exe` | `test\pak_core_test.exe` (default, ~75 s; needs `L:\DragonNest\Resource00..31.pak` and `J:\DNresource\Datamine\00001004\Patch00001004.pak`, skipped with a message if absent) or `--full` (~3–4 min), `--full-scan` | default: 5,269 checks / 0 failures; `--full`: 5,287 checks / 0 failures |
| DNT core | `test\dnt_core_test.cpp` → `test\dnt_core_test.exe` | `test\dnt_core_test.exe [corpusDir] [uistringXml] [outDir]` (~1.8–3.5 s warm) | ALL PASS: 517 passed / 0 failed |
| DDS | `test\dds_test.cpp` → `test\dds_test.exe` | `test\dds_test.exe` | 416 checks / 0 failures (DXT3/DXT5 always 4-colour, matching hardware/game decoding instead of the old 3-colour quirk) |
| Mesh / skinning | `test\mesh_test.cpp` → `test\mesh_test.exe` | `test\mesh_test.exe` (fixtures from `L:\DragonNest\Resource*.pak`, override dir with `DN_PAK_DIR`) | 1,147 checks / 0 failures |
| ACT | `test\act_test.cpp` → `test\act_test.exe` | `test\act_test.exe` (extracted ACT corpus + client PAKs; paths in the test header) | 1,008 checks / 0 failures |
| Effect parsers | `test\effect_test.cpp` → `test\effect_test.exe` | `test\effect_test.exe [--no-pak] [--no-thor] [--pak-dir <dir>]` | 677 checks / 0 failures |
| UI layout | `test\ui_layout_test.cpp` → `test\ui_layout_test.exe` | `test\ui_layout_test.exe [--no-pak]` (client PAKs `L:\DragonNest`, override `DN_PAK_DIR`; 1,479 `.ui` + uistring.xml) | 7,881 checks / 0 failures (1479 files exact EOF, 12185 templates, 33859 elements, 31332 controls, 6282/6282 uistring ids resolved) |
| EtWorld | `test\etworld_test.cpp` → `test\etworld_test.exe` | `test\etworld_test.exe [--no-pak] [--pak-dir <dir>]` (client PAKs; synthetic parser cases + 1,069 GridInfo + grids 1-1a / 100_1a / 32_3a / nested 2-2a\27_gwang2 / gm_map / sainthaven / 103_1a / missing-Height grid + terrain/prop/water/river/overlay/trigger-hitbox/animated-prop scene builder + 959 Water.ini + 1059 Navigation.ini) | 22,044 checks / 0 failures |
| Prop table | `test\prop_table_test.cpp` → `test\prop_table_test.exe` | `test\prop_table_test.exe [pakDir]` (client PAKs; 7,483 unique proptable.dnt rows, `Light.skn`/`Camera.skn` special cases, class dispatch, deterministic `_DefaultAction`, malformed inputs) | 7,511 checks / 0 failures |
| Stage `.ini` | `test\stage_ini_test.cpp` → `test\stage_ini_test.exe` | `test\stage_ini_test.exe` (client PAKs; `default`/`grasstable`/`colbuild`/`navigation`/`copyinfo`/`bakeventareainfo` corpus + synthetic truncations) | 21,537 checks / 0 failures |
| Non-DDS images | `test\image_formats_test.cpp` → `test\image_formats_test.exe` | `test\image_formats_test.exe` (synthetic TGA/BMP/PNG/JPEG round-trips + malformed/truncation/mutation invariants; ASan/UBSan clean) | 250 checks / 0 failures |
| Mesh renderer (DX11) | `test\mesh_renderer_test.cpp` → `test\mesh_renderer_test.exe` | `test\mesh_renderer_test.exe` (needs a DX11 device: hardware, WARP fallback; fixtures from `L:\DragonNest`, override with `DN_PAK_DIR`) | 303 checks / 0 failures (incl. `move_camera` W/D and `look_camera` yaw/pitch/eye-fixed checks) |
| FX runtime + DX11 FX render | `test\fx_test.cpp` → `test\fx_test.exe` | `test\fx_test.exe` (~2.2 s; needs a DX11 device + client PAKs; OverLine/ThorHammer fixtures are extracted client assets, see the test header) | 268 checks / 0 failures (incl. game SHD1 FX shaders active + deterministic re-render) |
| Audio | `test\audio_test.cpp` → `test\audio_test.exe` | `test\audio_test.exe` (~2.5–3 s; env overrides `DNT_AUDIO_SAMPLES`, `DNT_AUDIO_REFS`, `DNT_ACTS_DIR`, `DNT_PAK_DIR`; opens waveOut or falls back to a headless null pump) | 774 checks / 0 failures |
| Shader pack | `test\shader_pack_test.cpp` → `test\shader_pack_test.exe` | `test\shader_pack_test.exe` (samples `K:\dnshader\DnShaders.dat`, `dnshaders2.dat`, `Resource10.pak:\resource\sharedeffect\dnshaders.dat`, skipped if absent; reference CLI diff when reference outputs exist) | 13,128 checks / 0 failures |
| UI persistence | `test\persist_test.cpp` → `persist_test.exe` (core) / `persist_test_imw.exe` (ImWindow integration) in `J:\Temp\opencode\persist_build\` | core: no ImWindow (`-DDNTUI_PERSIST_NO_IMWINDOW`) — JSON store + clamping, 250 checks; integration: real `ImwWindowManagerDX11` layout/window save+restore — **382 checks / 0 failed** total | ALL PASS |
| Log wrap | `test\log_wrap_test.cpp` | headless harness like `ui_smoke` (build script `J:\Temp\opencode\dntool_ui_check\build_log_wrap_test.bat`, exe `J:\Temp\opencode\dntool_ui_check\log_wrap_test.exe`) | ALL LOG WRAP TESTS PASSED; 30k lines steady ~0.02–0.05 ms/frame |
| UI syntax | `test\ui_syntax_check.bat` | `test\ui_syntax_check.bat` (compiles each `src\ui` component with `-Wall -Wextra -Wpedantic` to `J:\Temp\opencode\dntool_ui_check`) | ALL OK, 0 warnings |
| UI smoke | `test\ui_smoke.cpp` via `test\ui_smoke.bat` | `test\ui_smoke.bat` (builds + runs headless ImGui harness, exe in `J:\Temp\opencode\dntool_ui_check\ui_smoke.exe`) | ALL UI SMOKE TESTS PASSED |

Build commands (from the test file headers; PowerShell `^` is cmd syntax — run in `cmd` or put on one line in PowerShell):

```bat
rem pak_core_test.exe
clang++ -std=c++20 -O2 -I "J:\dntool\lib\zlib-turbo" -I "J:\dntool\src" ^
  "J:\dntool\test\pak_core_test.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\pak_writer.cpp" ^
  "J:\dntool\src\pak\pak_repacker.cpp" "J:\dntool\src\pak\pak_tool.cpp" "J:\dntool\src\pak\shader_pack.cpp" ^
  "J:\dntool\build-release\lib\zlib-turbo\libzs.a" -o "J:\dntool\test\pak_core_test.exe"

rem dnt_core_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src "J:\dntool\test\dnt_core_test.cpp" ^
  "J:\dntool\src\dnt\dnt_table.cpp" "J:\dntool\src\dnt\uistring.cpp" "J:\dntool\src\dnt\dnt_relations.cpp" ^
  "J:\dntool\src\dnt\dnt_view.cpp" "J:\dntool\src\dnt\dnt_export.cpp" -o "J:\dntool\test\dnt_core_test.exe"

rem dds_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src "J:\dntool\test\dds_test.cpp" "J:\dntool\src\viewers\dds.cpp" -o "J:\dntool\test\dds_test.exe"

rem mesh_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\mesh_test.cpp" "J:\dntool\src\viewers\msh.cpp" "J:\dntool\src\viewers\skn.cpp" ^
  "J:\dntool\src\viewers\ani.cpp" "J:\dntool\src\viewers\skeleton.cpp" "J:\dntool\src\viewers\material.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\mesh_test.exe"

rem act_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\act_test.cpp" "J:\dntool\src\viewers\act.cpp" "J:\dntool\src\viewers\act_library.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\act_test.exe"

rem ui_layout_test.exe (all client .ui files + uistring.xml)
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\ui_layout_test.cpp" "J:\dntool\src\viewers\ui_layout.cpp" "J:\dntool\src\dnt\uistring.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\ui_layout_test.exe"

rem etworld_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\etworld_test.cpp" "J:\dntool\src\viewers\etworld.cpp" "J:\dntool\src\viewers\etworld_scene.cpp" ^
  "J:\dntool\src\viewers\msh.cpp" "J:\dntool\src\viewers\skn.cpp" "J:\dntool\src\viewers\material.cpp" ^
  "J:\dntool\src\viewers\skeleton.cpp" "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" ^
  "J:\dntool\src\pak\ewaf256.cpp" "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\etworld_test.exe"

rem effect_test.exe
clang++ -std=c++20 -O2 -I "J:\dntool\src" -I "J:\dntool\lib\zlib-turbo" ^
  "J:\dntool\test\effect_test.cpp" "J:\dntool\src\viewers\effect.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\effect_test.exe"

rem mesh_renderer_test.exe (DX11)
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo -I J:\dntool\lib\ImWindow ^
  "J:\dntool\test\mesh_renderer_test.cpp" "J:\dntool\src\viewers\mesh_renderer.cpp" "J:\dntool\src\viewers\dds.cpp" ^
  "J:\dntool\src\viewers\msh.cpp" "J:\dntool\src\viewers\skn.cpp" "J:\dntool\src\viewers\ani.cpp" ^
  "J:\dntool\src\viewers\skeleton.cpp" "J:\dntool\src\viewers\material.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\pak\shader_pack.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -ld3d11 -ldxgi -ld3dcompiler -luuid -o "J:\dntool\test\mesh_renderer_test.exe"

rem fx_test.exe (runtime + DX11 FX render)
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo -I J:\dntool\lib\ImWindow ^
  "J:\dntool\test\fx_test.cpp" "J:\dntool\src\viewers\effect_system.cpp" "J:\dntool\src\viewers\effect.cpp" ^
  "J:\dntool\src\viewers\act.cpp" "J:\dntool\src\viewers\act_library.cpp" "J:\dntool\src\viewers\mesh_renderer.cpp" ^
  "J:\dntool\src\viewers\dds.cpp" "J:\dntool\src\viewers\msh.cpp" "J:\dntool\src\viewers\skn.cpp" ^
  "J:\dntool\src\viewers\ani.cpp" "J:\dntool\src\viewers\skeleton.cpp" "J:\dntool\src\viewers\material.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\pak\shader_pack.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -ld3d11 -ldxgi -ld3dcompiler -luuid -o "J:\dntool\test\fx_test.exe"

rem audio_test.exe (winmm linked for precise_sleep.cpp timeBeginPeriod)
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\audio_test.cpp" "J:\dntool\src\audio\audio_decode.cpp" "J:\dntool\src\audio\audio_player.cpp" ^
  "J:\dntool\src\audio\act_audio.cpp" "J:\dntool\src\viewers\act.cpp" "J:\dntool\src\viewers\act_library.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\ui\precise_sleep.cpp" ^
  "J:\dntool\build-release\lib\zlib-turbo\libzs.a" -lwinmm ^
  -o "J:\dntool\test\audio_test.exe"

rem shader_pack_test.exe
clang++ -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\zlib-turbo ^
  "J:\dntool\test\shader_pack_test.cpp" "J:\dntool\src\pak\shader_pack.cpp" ^
  "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
  "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
  -o "J:\dntool\test\shader_pack_test.exe"

rem persist_test.exe (core, no ImWindow) / persist_test_imw.exe (real ImwWindowManagerDX11 integration)
clang++ -std=c++20 -O2 -Wall -Wextra -I J:\dntool\src -DDNTUI_PERSIST_NO_IMWINDOW ^
  J:\dntool\test\persist_test.cpp J:\dntool\src\ui\persist.cpp -o J:\dntool\test\persist_test.exe
clang++ -std=c++20 -O2 -Wall -Wextra -DDNTUI_PERSIST_TEST_IMWINDOW ^
  -I J:\dntool\src -I J:\dntool\lib\ImWindow ^
  J:\dntool\test\persist_test.cpp J:\dntool\src\ui\persist.cpp ^
  J:\dntool\build-release\lib\ImWindow\libImWindow.a J:\dntool\build-release\lib\ImWindow\Externals\imgui\libimgui.a ^
  -ld3d11 -ldxgi -ldcomp -ld3dcompiler -lole32 -ldwmapi -lgdi32 -luser32 -lshell32 -ladvapi32 ^
  -o J:\dntool\test\persist_test_imw.exe

rem log_wrap_test.exe: headless harness built like ui_smoke (theme.cpp + log_view.cpp + platform_win32.cpp + imgui*.cpp);
rem see J:\Temp\opencode\dntool_ui_check\build_log_wrap_test.bat (output in J:\Temp\opencode\dntool_ui_check\log_wrap_test.exe)
```

`dnt_core_test.exe` defaults to a warm corpus directory and `uistring.xml` (paths in the `test\dnt_core_test.cpp` header); override with the args above.
Detailed results, memory measurements and GUI smoke scenarios: [`research/CPP_VERIFICATION.md`](research/CPP_VERIFICATION.md).
**Next step:** add these as CMake test targets (`enable_testing()`, `add_executable(<name>_test ...)`, `add_test`) linking a `dnt_core` static library so `ctest --test-dir build-release` runs them.

## CMake structure & adding sources
Root `CMakeLists.txt` (`project(dntools)`, C++20 / C11, `CMAKE_EXPORT_COMPILE_COMMANDS ON`):

- `set(DNTOOLS_SOURCES ...)` lists the sources shared by both executables; `add_executable(dntools WIN32 ${DNTOOLS_SOURCES})` builds the GUI-subsystem `dntools.exe` (no console window) and `add_executable(dntools_cli ${DNTOOLS_SOURCES})` (`OUTPUT_NAME dntools-cli`, console subsystem) builds the CLI/script twin:
  - `src/main.cpp`
  - UI: `src/ui/app.cpp`, `app_state.cpp`, `theme.cpp`, `file_dialog.cpp`, `text_view.cpp`, `dnt_grid.cpp`, `log_view.cpp`, `platform_win32.cpp`, `persist.cpp`, `precise_sleep.cpp` (`precise_sleep` calls, dynamic monitor pacing, idle power saver)
  - PAK: `src/pak/aes256.cpp`, `ewaf256.cpp`, `zlib_codec.cpp`, `pak_io.cpp`, `pak_writer.cpp`, `pak_repacker.cpp`, `pak_tool.cpp`, `shader_pack.cpp`
  - DNT: `src/dnt/dnt_table.cpp`, `uistring.cpp`, `dnt_relations.cpp`, `dnt_view.cpp`, `dnt_export.cpp`
  - Viewers: `src/viewers/dds.cpp`, `act.cpp`, `act_library.cpp`, `effect.cpp`, `effect_system.cpp`, `msh.cpp`, `skn.cpp`, `ani.cpp`, `skeleton.cpp`, `material.cpp`, `mesh_renderer.cpp`
  - Audio: `src/audio/audio_decode.cpp`, `src/audio/audio_player.cpp`, `src/audio/act_audio.cpp` (vendored `src/audio/vendor/stb_vorbis.c` and `vendor/minimp3.h` are `#include`d by `audio_decode.cpp` - do **not** add them as CMake sources; `winmm` is linked for `precise_sleep.cpp` and waveOut is still loaded via `LoadLibrary`)
- `add_subdirectory(lib/ImWindow)` → `ImWindow` static lib (which adds `Externals/imgui` → `imgui` static lib, plus the DX11/EasyWindow layers).
- `add_subdirectory(lib/zlib-turbo)` → `zlibstatic` (static-only via `ZLIB_BUILD_SHARED=OFF`, `ZLIB_BUILD_TESTING=OFF`, `ZLIB_INSTALL=OFF`).
- Include directories: `lib/ImWindow`, `lib/zlib-turbo`, `${CMAKE_SOURCE_DIR}/src` (source includes are `"pak/..."`, `"dnt/..."`, `"ui/..."`, `"viewers/..."`, `"ImWindow/..."`).
- Link libraries: `ImWindow`, `d3d11`, `dxgi`, `dcomp`, `winmm`, `d3dcompiler`, `zlibstatic`, `ole32` (`dcomp` is now loaded dynamically via `LoadLibraryW`/`GetProcAddress`; `dxgi.dll` factory creation is likewise dynamic, so the final executable has **no static `dxgi.dll`/`dcomp.dll` imports** and falls back to a legacy BitBlt swap chain on older Windows; `winmm` = `timeGetDevCaps`/`timeBeginPeriod` for `precise_sleep.cpp`). All project `Sleep` calls are replaced directly with `dntui::precise_sleep` (no linker wrap needed). `DwmFlush` is resolved dynamically from `dwmapi.dll` at runtime (no import-table dependency).

**To add a source file:** add its path to `DNTOOLS_SOURCES` and rebuild (Ninja re-configures automatically; both executables get it). Headers are not required in the list.
**To add an include directory:** add it to the `foreach(target dntools dntools_cli)` loop's `target_include_directories(... PRIVATE ${CMAKE_SOURCE_DIR}/src/<module>)`.
**To add a system library:** add it to the same loop's `target_link_libraries(... PRIVATE <lib>)` (e.g. `windowscodecs` if WIC is ever used). `winmm` is linked for `precise_sleep.cpp` (`timeGetDevCaps`/`timeBeginPeriod`); audio `waveOut` itself is still loaded dynamically by `audio_player.cpp`.
**Recommended when adding tests to CMake:** move non-`main` sources into `add_library(dnt_core STATIC ...)` linked by both `dntools` targets and the `*_test` executables; test exes then land in `build-release\*.exe`. Never compile `src/main.cpp` into test binaries. Use `test\*.bat` / `test\*.cpp` as the reference commands until then.
**Cleanup (2026-12-27):** the unused legacy prototypes (`src/pak/pak_struct.hpp`, `pak_read.cpp`, `pak_write.cpp`, `src/util/*`, `src/dir.*`, `src/sample.h`, `src/util.hpp`), compiled `test\*.exe` outputs and the unused `test\00Resource.pak` fixture copies (`test/we`, `test/ww`) were removed. `test\` now holds sources only (rebuild with the commands in the test headers / below); `.gitignore` ignores `build-release/` and `*.exe`.

## zlib-turbo link note
- Link the **static** target `zlibstatic` (as `CMakeLists.txt` does). Include `<zlib.h>` (directory `lib/zlib-turbo` is on the include path). `src/pak/zlib_codec.*` wraps it (levels 0–12, default 12).
- zlib-turbo keeps zlib 1.4 API/ABI and levels 0–9 byte-identical to zlib; levels 10–12 are its own extended match finder (smaller output, different bytes than libdeflate level 12). `ZLIB_TURBO_SIMD=OFF` by default (AVX2/PCLMULQDQ without runtime dispatch); `ZLIB_TURBO_THREADS` enables opt-in `deflateSetThreads()`.
- `z_stream` objects are **not thread-safe** — create one per call or per thread (`pak::zlib::Compressor` is RAII; `pak::zlib::decompress` uses a `thread_local` inflater).
- Because zlib-turbo is linked statically, `dntools.exe` has no runtime DLL dependency on zlib-turbo (copy the exe alone to an empty folder and it runs).

## ImGui / ImWindow application notes
- `main()` constructs `ImWindow::ImwWindowManagerDX11 mgr(true)` (the `true` enables the custom-drawn frame/title bar), calls `mgr.Init()`, then hands over to `app::runApp(mgr, paks, openFile, animName)`.
- `runApp` applies theme + clipboard + fonts-done-in-Init, sets title/size, creates `AppMenu`/`AppToolBar`/`AppStatusBar` and the three panels, docks them, calls `app.openStartup(...)`, then runs the paced main loop: it queries the refresh rate of the monitor containing the main window (`MonitorFromWindow` + `GetMonitorInfoW` + `EnumDisplaySettingsW`; re-checks when the monitor changes and once per second; fallback 60 Hz) and uses `dntui::precise_sleep` to hit that period (`100 Hz → ~100 FPS`, moving the window to a `60 Hz` monitor → `~60 FPS`). `dntui::precise_sleep` (`src/ui/precise_sleep.cpp`, `CreateWaitableTimerExW(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)` + short wait slices + QPC spin, per-thread timer, fallback branch removed) also replaced the clipboard retry and waveOut wait `Sleep` calls. Idle power saver (local Dear ImGui 1.91.9 has no built-in power-save flag): after 1 s without input and when `DntApp::wantsContinuousFrames()` is false (no 3D mesh / ACT playback, no pack/repack job), the target drops to 5 FPS and the loop waits in `MsgWaitForMultipleObjectsEx(...QS_INPUT...)` (instant wake on input; minimized window also throttled). The sleep is skipped after a synchronous resize frame (grow in `WM_NCCALCSIZE` or deferred shrink in `WM_SIZE`) so queued resize messages are processed at refresh rate. Do not call `ImGui::Shutdown()` yourself — the manager destroys the ImGui context.
- Panels derive from `ImWindow::ImwWindow` and override `OnGui()`; global chrome derives from `ImwMenu` / `ImwToolBar` / `ImwStatusBar`. ImGui calls are valid only inside `OnGui`/frame callbacks.
- **Performance diagnostics:** set `DNTOOL_PERF_LOG=<path>` before launching to append lines for each ACT action selection (`act_action index=... ms=...`), scene rebuild (`reload_scene ms=...`) and any canvas frame slower than 20 ms (`slow_frame ms=... frame=... fc=... inst=... part=... cards=... eff=... mesh=... tex=...`). No file is opened when unset. Workspace asset lookups are O(log n) via sorted basename / lowercase-path indexes built at PAK load (`m_byBase`, `m_byLowerPath`, ~2.5 MB for 313,445 files); `Workspace::findAsset`'s cache is mutex-guarded for the audio decode thread and the ANI indexing thread. The playable ACT viewer keeps a small per-folder ANI animation-name index and indexes the remaining `.ani` files in a background thread after the first action is selected, so subsequent skill selections only read/parse the matching ANI.
- DX11: `mgr.GetDX11Device()` / `GetDX11DeviceContext()` provide the device used for the DDS image texture. ImWindow's DX11 backend renders ImGui itself (no `imgui_impl_*` backends linked).
- Detailed integration notes: `research/IMWINDOW_BUILD.md` and `research/IMWINDOW_GUIDE.md`.

## Troubleshooting
| Symptom | Cause / fix |
|---|---|
| Build hangs with "Press any key" | `build.bat` was invoked from automation (it ends in `PAUSE`). Use `cmake --build build-release` / `ninja -C build-release`. |
| `clang++`/`cmake` not found | Add `J:\clang\bin;J:\cmake\bin;J:\sfk` to `PATH` or call the full paths. |
| CMake complains the compiler changed or cache is stale | Delete `build-release` and reconfigure. |
| App shows "Failed to initialize the DX11 / ImWindow backend" | No DX11-capable GPU/session (RDP/VM/headless). Run on the desktop session. |
| GUI crashes / blank layout with `--gui ... --file ...` | Startup must stay deferred into the first `OnGui` frame (ImGui text measurement needs an active frame/font); do not call `CalcTextSize` before the loop. |
| `ninja` does nothing after adding a file | The file was not added to `CMakeLists.txt`; or the build directory differs (`build-release` vs `build-debug`). |
| Korean text shows as boxes | `IMW_CUSTOM_FONTS` hook not active (check `lib/ImWindow/ImwConfig.h` / `ImwWindowManager.cpp`) or `C:\Windows\Fonts\malgun.ttf` / `consola.ttf` missing. The UI primary is Segoe UI (`segoeui.ttf`) with Malgun merged for Korean; if Segoe UI is missing it falls back to Malgun primary. |
| Backslash `\` in paths looks like `₩` (Won sign) | Malgun Gothic is being used as the UI primary font: U+005C is rendered as a Won sign. Restore the default Segoe UI primary (`theme.cpp` `install_fonts_before_init`) or do not override `ui_ttf` with Malgun. |
