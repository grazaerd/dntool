This is vibecoded for tooling.

# DNTool

DNTool is a native C++20 Windows application for working with Dragon Nest game data. It reads and writes
Dragon Nest `.pak` archives (including EwAF256-encrypted entries and zlib-turbo compression), browses and
exports DNT tables, displays DDS textures, and renders MSH/SKN models, ANI animations, ACT action scripts,
PTC/EFF particle effects and ACT-triggered sound in a GPU-accelerated viewport.

| Playable ACT viewer | PAK browser, filtering and file preview |
|---|---|
| ![Playable ACT viewer](media/act.gif) | ![PAK browser and file preview](media/demo.gif) |

## Features

- **PAK archives**
  - Open one or more `.pak` files, or a folder of PAKs. Duplicate paths are merged into one effective view
    (last PAK wins, tombstones hidden). All 32 client PAKs (313,445 merged files) load in ~0.22 s.
  - Files panel with a full-path filter and a lazily expanded directory tree.
  - Pack a folder into a PAK (zlib-turbo level 0-12, default 12; optional EwAF256 encryption with the default
    key `0x9BA1A303`).
  - Repack existing PAKs, or strip EwAF256 encryption.
  - Command line commands: `help`, `ls`, `find`, `dump`, `pack`, `repack`, `strip-enc`, `shaders`.
- **DNT / EXT tables**
  - Virtualized table grid with search, `id` sorting, Connect IDs labels, auto-fit and adjustable row height.
  - `uistring.xml` text mode for numeric columns, with clickable type badges.
  - Details bar with resolved strings and linked table labels.
  - Export to CSV, XLSX and XML.
- **Images (DDS and non-DDS)**
  - DXT1/DXT3/DXT5 and uncompressed DDS textures, plus TGA, BMP, PNG and baseline JPEG decoded and shown on
    a DX11 texture with size, format and average color information.
- **3D mesh and animation viewer**
  - Selecting `.msh` or `.skn` opens the model with SKN materials and textures, skeletal animation and
    sibling `.ani`/`.act` files linked automatically.
  - 60 fps playback with animation selection, Play/Pause and a frame slider.
  - Wireframe, grid/axes and FX toggles.
  - Unity Scene-view style camera: LMB orbit, RMB look, MMB pan, wheel zoom, WASD/QE movement, Shift for
    faster movement, `F` to reset.
- **Playable ACT viewer**
  - Selecting `.act` opens the 3D viewport with an action list, previous/next buttons, Play/Pause, Restart
    and a frame slider.
  - Each action plays its linked animation, ACT-driven particle/effect/decal assets and signal-11 audio.
  - Compound playlist ACTs are flattened into a child-ACT selector.
  - ACTs without a resolvable mesh play effects and audio only; non-playable or invalid ACTs fall back to a
    full textual dump.
- **Effects and audio**
  - PTC particle emitters, EFF effect meshes and particles, ground decals, and alpha/blend modes rendered
    in the same viewport as the model.
  - OGG (stb_vorbis), MP3 and MP3-in-WAV (minimp3), and RIFF WAV decoding with a software mixer and wall-clock
    ACT signal scheduling.
- **Shader packs**
  - Inspect and extract SHD0/SHD1 compiled Dragon Nest shader packs with the `shaders` command.
- **UI layout viewer**
  - `.ui` files (Eternity Engine UI File 0.3) open in a Preview/Structure viewer with a design-space render
    of dialog textures, template sprites, text from `uistring.xml`, and the full parsed dialog/template/control
    dump.
- **EtWorld map/grid viewer**
  - `mapdata\Infomation` or any `mapdata\grid\<grid>\GridInfo.ini` opens in a Preview/Structure viewer:
    4-layer textured terrain blocks, SKN/MSH props placed with the client transform (with an optional
    full-world **Animate props** mode: 60 fps `proptable.dnt`-driven ANI/ACT CPU skinning), water planes with
    generated alpha texture and river strips, optional Event Area / **Trigger hitbox** / Decal / Navmesh
    overlays, a single-prop **Animate prop** preview (ANI + ACT FX + audio) and a filterable grid picker
    across all 1,069 client grids; Structure lists terrain, props, event areas, sound, decals and triggers.
    The reference grid is OFF by default for EtWorld views (mesh/ACT viewers keep it ON).
    Camera matches the 3D viewer (orbit/look/pan/zoom/WASD/QE/F reset).
- **Stage `.ini` viewer**
  - Binary sector `.ini` files (`default`, `grasstable`, `colbuild`, `navigation`, `copyinfo`) are shown as
    structured dumps instead of raw bytes.
- **Optional profiling**
  - Optional [Tracy](https://github.com/wolfpld/tracy) instrumentation (`-DDNTOOLS_ENABLE_TRACY=ON`, off by
    default) with frame marks and zones around the UI panels, file loading, 3D/effect rendering and `.ui`/DNT
    canvases.
- **Desktop UI**
  - Docked Files, Viewer and Logs panels with visible splitters, dark theme, Korean font fallback, wrapped
    logs with Export and `%APPDATA%\dntool\dntools.log` sink, cancellable background DNT search/export,
    file-reference Open in the DNT details bar, and saved window layout and viewer settings between runs.
- **Tests**
  - CMake/CTest targets (`DNTOOLS_BUILD_TESTS`, default ON, `ctest --test-dir build-release --output-on-failure`)
    for all standalone core, parser, renderer, audio, UI and persistence test programs.

## Requirements

- Windows 10 or 11 (64-bit) with a Direct3D 11 capable GPU and an interactive desktop session for the GUI.
- [clang](https://clang.llvm.org/) 23 for the `x86_64-w64-windows-gnu` (MinGW) target, including the
  matching linker and tools.
- [CMake](https://cmake.org/) 4.2.1 or newer.
- [Ninja](https://ninja-build.org/) 1.13 or newer.
- Dragon Nest `.pak` files (not included) to view game data. The archive tools work on any supported PAK.

ImWindow, Dear ImGui and zlib-turbo are linked statically. Only Windows system DLLs (D3D11, DXGI,
D3DCompiler, etc.) are needed at runtime, so the executables can be copied to another folder and run as-is.

Tracy (`lib/tracy/`) is vendored for optional profiling, but `-DDNTOOLS_ENABLE_TRACY` is **OFF** by default
and normal builds contain no Tracy code. Configure a separate tree with `-DDNTOOLS_ENABLE_TRACY=ON` to
enable `TracyClient` and the instrumentation zones/frame marks (capture on port 8086 with Tracy profiler or
`tracy-capture`).

## How to build

From the project root, with `clang`, `clang++`, `cmake` and `ninja` on `PATH`:

```powershell
cmake -S . -B build-release -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
```

`build.bat` runs the same commands and then waits for a key press.

Release builds compile and link with full LTO (`-flto=full`), statically link the C++ runtime, ImWindow, Dear
ImGui and zlib-turbo (`-static -static-libgcc -static-libstdc++`), strip the binaries with `llvm-strip -s` in a
post-build step and embed the Dragon Nest launcher icon (`resources/app.rc`, `resources/app.ico`). No extra
configure flags are needed. CodeView debug info is enabled by default (`DNTOOLS_BUILD_PDB=ON`) and produces
`dntools.pdb` / `dntools-cli.pdb` next to the executables for debuggers and Tracy sampling (disable with
`-DDNTOOLS_BUILD_PDB=OFF`).

The build produces two executables from the same source list:

| Output | Description |
| --- | --- |
| `build-release\dntools.exe` | GUI application (~3.5 MB), built as a Windows GUI-subsystem program so no console window opens. With CLI arguments it attaches to the parent console or binds redirected stdout/stderr. |
| `build-release\dntools-cli.exe` | Console-subsystem twin for scripts, pipes and PowerShell pipelines. |

## Usage

### GUI

```powershell
# Start with an empty workspace
.\build-release\dntools.exe

# Open PAKs or one folder of PAKs, optionally select a file and/or an animation/action
.\build-release\dntools.exe --gui L:\DragonNest
.\build-release\dntools.exe --gui L:\DragonNest --file resource\ext\npctable.dnt
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\archer\archer.msh
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.skn --anim ThorHammer
.\build-release\dntools.exe --gui L:\DragonNest --file resource\char\player\cleric\cleric.act --anim Skill_ThorHammer
```

`--file` is a PAK subfile path without the leading backslash. `--anim` selects the first matching animation
for the 3D mesh viewer or the first matching action for the playable ACT viewer. `--open` is an alias of
`--gui`.

Viewers open automatically from the Files panel by extension:

| Extension | Viewer |
| --- | --- |
| `.dnt`, `.ext` | DNT table grid |
| `.dds`, `.tga`, `.bmp`, `.png`, `.jpg`, `.jpeg` | DDS / non-DDS image viewer (DX11 texture) |
| `.msh`, `.skn` | 3D mesh and animation viewer (`.skn` uses its sibling `.msh`) |
| `.act` | Playable ACT viewer (3D viewport + action list), or text dump when not playable |
| `.ui` | UI layout viewer (Preview/Structure tabs) |
| `mapdata\Infomation`, `*GridInfo.ini` | EtWorld map/grid viewer (Preview/Structure tabs) |
| `.ani`, `.eff`, `.ptc`, `.skn` (no sibling `.msh`) | Text summary |
| binary stage `.ini` (`default`, `grasstable`, `colbuild`, `navigation`, `copyinfo`) | Structured `.ini` dump |
| `.xml`, `.lua`, `.txt`, other `.ini`, `.dmv` and similar | Text viewer |
| `.dat` shader packs | SHD0/SHD1 shader summary and extracted entry list |
| Anything else | Metadata and hex preview |

Window layout, window size, recent folders and viewer settings are saved to `%APPDATA%\dntool\state.json`
when the window closes and restored on the next launch. Open PAKs and the selected file are not restored:
with no command line inputs the GUI starts with an empty workspace. The `DNTOOL_STATE_FILE` environment
variable overrides the state file path.

### Command line

Use `dntools-cli.exe` for scripts and output capture:

```powershell
.\build-release\dntools-cli.exe help
.\build-release\dntools-cli.exe ls L:\DragonNest\Resource00.pak
.\build-release\dntools-cli.exe find npctable L:\DragonNest\Resource00.pak
.\build-release\dntools-cli.exe dump -f trigger L:\DragonNest\Resource00.pak out_dir
.\build-release\dntools-cli.exe dump "L:\DragonNest\*.pak" out_dir
.\build-release\dntools-cli.exe pack -l 12 folder out.pak
.\build-release\dntools-cli.exe pack -l 12 -e folder encrypted.pak
.\build-release\dntools-cli.exe repack -l 12 -e in.pak reencrypted.pak
.\build-release\dntools-cli.exe strip-enc in.pak plain.pak
.\build-release\dntools-cli.exe shaders DnShaders.dat out_shaders
```

`dntools.exe` accepts the same arguments. From `cmd.exe` its output can be redirected or piped normally
(`cmd /c "dntools.exe help > out.txt"`). PowerShell does not capture the output of a GUI-subsystem program
with `&`, so use `dntools-cli.exe` there.

## Tests

Test sources live in `test/` as standalone console programs registered as CMake/CTest targets
(`DNTOOLS_BUILD_TESTS`, default ON): `ctest --test-dir build-release --output-on-failure` builds each test
on demand (37 entries: 19 tests + 18 build fixtures, all passing). Direct `clang++` commands are also
documented in each test file header and in [BUILD.md](BUILD.md).
Some tests use local Dragon Nest PAK files as fixtures (expected under `L:\DragonNest`; see the test headers
for overrides) and skip fixture-dependent checks when those files are not present.

| Test | Covers |
| --- | --- |
| `pak_core_test.cpp` | PAK parsing, AES-256, EwAF256, zlib-turbo codec, writer, pack, repack, strip-encryption |
| `shader_pack_test.cpp` | SHD0/SHD1 shader pack parsing and extraction |
| `dnt_core_test.cpp` | DNT/EXT tables, `uistring.xml`, Connect IDs, CSV/XLSX/XML export |
| `dds_test.cpp` | DDS decoding |
| `image_formats_test.cpp` | TGA, BMP, PNG and baseline JPEG decoding |
| `prop_table_test.cpp` | `proptable.dnt` lookup and client prop class dispatch |
| `stage_ini_test.cpp` | Binary stage `.ini` parsers |
| `etworld_test.cpp` | EtWorld formats, water, rivers and spatial overlays |
| `ui_layout_test.cpp` | Eternity Engine UI file parsing |
| `mesh_test.cpp` | MSH, SKN, ANI, materials and skinning |
| `act_test.cpp` | ACT parsing, compound playlists, action matching and asset references |
| `effect_test.cpp` | PTC/EFF parsers and animation tracks |
| `mesh_renderer_test.cpp` | DX11 mesh renderer |
| `fx_test.cpp` | Effect runtime and DX11 FX rendering |
| `audio_test.cpp` | Audio decoders, mixer and ACT signal scheduler |
| `persist_test.cpp` | UI state persistence |
| `log_wrap_test.cpp` | Log view wrapping |
| `ui_smoke.bat`, `ui_syntax_check.bat` | UI component smoke tests and syntax checks |

## Project layout

| Path | Contents |
| --- | --- |
| `src/main.cpp` | Entry point, CLI/GUI dispatch and console handling |
| `src/pak/` | PAK I/O, AES-256, EwAF256, zlib-turbo codec, writer, repacker, CLI tools, shader packs |
| `src/dnt/` | DNT/EXT parser, `uistring.xml`, Connect IDs, view model, exports |
| `src/viewers/` | DDS, MSH, SKN, ANI, skeleton, materials, ACT, effects, DX11 mesh/FX renderer |
| `src/audio/` | OGG, MP3 and WAV decoders, software mixer, ACT audio scheduler, vendored decoder headers |
| `src/ui/` | ImWindow/ImGui application, workspace index, panels, grid, text and log views, persistence |
| `lib/` | Vendored ImWindow, Dear ImGui and zlib-turbo sources |
| `resources/` | Application icon resource (`app.rc`, `app.ico`) |
| `media/` | README demo GIFs |
| `test/` | Standalone test sources and scripts |
| `research/` | Verification results, build and ImWindow notes, document index |
| `build-release/` | Generated build tree and executables |

## Documentation

- [BUILD.md](BUILD.md): detailed build, run and test instructions.
- [research/CPP_VERIFICATION.md](research/CPP_VERIFICATION.md): test and GUI verification results.
- [research/IMWINDOW_BUILD.md](research/IMWINDOW_BUILD.md): build structure and ImWindow integration notes.
- [research/IMWINDOW_GUIDE.md](research/IMWINDOW_GUIDE.md): ImWindow usage guide and UI component reference.
- [research/README.md](research/README.md): index of the research documents.
- [AGENTS.md](AGENTS.md): project rules and conventions for development.

## Credits and license

DNTool is distributed under the MIT License; see [LICENSE](LICENSE). It bundles or links third-party
components under their own licenses: ImWindow, Dear ImGui, zlib-turbo, stb_vorbis and minimp3.
