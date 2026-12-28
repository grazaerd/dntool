# Research Notes - dntools (C++20)

Index of the technical notes and verification documents for the native C++ project at `J:\dntool`.

- **Test evidence** (results, commands, memory measurements, GUI smoke scenarios) is in [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md).
- **Build / ImWindow notes** are in [`IMWINDOW_BUILD.md`](IMWINDOW_BUILD.md) and [`IMWINDOW_GUIDE.md`](IMWINDOW_GUIDE.md).

## Documents
| File | Topic |
|---|---|
| [CPP_VERIFICATION.md](CPP_VERIFICATION.md) | Verification results: PAK/DNT/DDS/mesh/ACT/effect/FX-runtime+render/audio/mesh-renderer/shader-pack/persist/log-wrap/UI test totals and commands, CLI and GUI smoke scenarios with screenshot paths, section 19 game-capture comparison for `knight_beatcrush.act [3] Shoot`, section 20 ACT first-select / playback performance, section 21 UI polish, section 22 static build / LTO=full / `llvm-strip -s` / launcher icon / outer-edge resize fix, section 23 no-flicker live resize (composition swap chain + DComp, left/right/bottom-right drag recordings, maximize/restore, persist tests), section 24 precise `Sleep` wrapper + single-present/DComp `SetClip`/`Commit`/`WaitForCommitCompletion`/compositor-clock + grow-only buffer/deferred-shrink refinement (0 gap frames in left-edge drag, OSD 51–55 FPS not 200+), section 25 direct `precise_sleep` replacement + dynamic monitor-refresh pacing (100 Hz → 96 FPS / 60 Hz → 58 FPS) + idle power saver (5 FPS / event wake), section 26 GUI-FPS-independent animation timeline (wall-clock playhead, timeline-frame signal-80 fade, fx_test 262/0), section 27 animation loop fix + Loop checkbox (stuck-at-end clamp removed while playing, non-loop stop at last frame), section 28 RenderDoc EID 100 ice-wave black ring diagnosis (EFF mesh cards no longer multiply RGB by vertex alpha; game PS 102666/102994 parity, fx_test 262/0), section 29 game shader integration from `dnshaders2.dat` SHD1 (capture→DXBC checksum mapping, IDA `sub_140BA9B10` fx-name mapping, game `vs_default`/`fs_flat*`/`fs_diffuseuvscroll*` cards + `game_sprite_vs`/`fs_particle*` particles, EID 179 premultiplied-alpha fix, fx_test 268/0), section 30 right-click Extract in Files panel (file/folder/all, `Workspace::listPrefix`, background job) |
| [IMWINDOW_BUILD.md](IMWINDOW_BUILD.md) | Project structure and build: current CMake source list incl. viewer modules, `effect_system`, `src/audio` + vendored decoders, `persist`, `precise_sleep`, `shader_pack`; intentional `lib/ImWindow` patches (font hook, main-window close + close callback, visible splitters, EasyWindow sizing/icon, no-flicker composition-swapchain/DirectComposition resize) + `Sleep` linker wrap; two executables from one `DNTOOLS_SOURCES` (`dntools` WIN32 no-console GUI + `dntools-cli` console twin); playable ACT viewer + shared 3D canvas helpers; ImWindow/ImGui 1.91.9/DX11 integration; CLI/GUI run commands |
| [IMWINDOW_GUIDE.md](IMWINDOW_GUIDE.md) | ImWindow in depth: Init/Run/Destroy lifecycle + patched main-window close/close callback, OnGui, docking/ratio semantics, visible splitters, layout persistence via `persist.*`, menus/toolbars/status bar, custom frame, DX11 rendering & `ImGui::Image` textures, fonts & DPI, input/clipboard pitfalls, `src/ui` component API and wiring of the DNT app |

Project-wide documents outside this folder: [`../AGENTS.md`](../AGENTS.md) (rules, invariants, memory goals, verification checklist),
[`../BUILD.md`](../BUILD.md) (build/run/test guide), [`../README.md`](../README.md) (overview).

## Maintenance rule
Whenever C++ code changes a format, formula, UI behaviour, dependency or benchmark, update **both** `AGENTS.md` and the
matching file in this folder, and record new test evidence in `CPP_VERIFICATION.md`.
