# Research Notes - dntools (C++20)

Index of the technical notes and verification documents for the native C++ project at `J:\dntool`.

- **Test evidence** (results, commands, memory measurements, GUI smoke scenarios) is in [`CPP_VERIFICATION.md`](CPP_VERIFICATION.md).
- **Build / ImWindow notes** are in [`IMWINDOW_BUILD.md`](IMWINDOW_BUILD.md) and [`IMWINDOW_GUIDE.md`](IMWINDOW_GUIDE.md).

## Documents
| File | Topic |
|---|---|
| [CPP_VERIFICATION.md](CPP_VERIFICATION.md) | Verification results: PAK/DNT/DDS/mesh/ACT/effect/FX-runtime+render/audio/mesh-renderer/shader-pack/persist/log-wrap/UI test totals and commands, CLI and GUI smoke scenarios with screenshot paths, section 19 game-capture comparison for `knight_beatcrush.act [3] Shoot`, section 20 ACT first-select / playback performance, section 21 UI polish, section 22 static build / LTO=full / `llvm-strip -s` / launcher icon / outer-edge resize fix |
| [IMWINDOW_BUILD.md](IMWINDOW_BUILD.md) | Project structure and build: current CMake source list incl. viewer modules, `effect_system`, `src/audio` + vendored decoders, `persist`, `shader_pack`; intentional `lib/ImWindow` patches (font hook, main-window close + close callback, visible splitters, EasyWindow sizing/icon); two executables from one `DNTOOLS_SOURCES` (`dntools` WIN32 no-console GUI + `dntools-cli` console twin); playable ACT viewer + shared 3D canvas helpers; ImWindow/ImGui 1.91.9/DX11 integration; CLI/GUI run commands |
| [IMWINDOW_GUIDE.md](IMWINDOW_GUIDE.md) | ImWindow in depth: Init/Run/Destroy lifecycle + patched main-window close/close callback, OnGui, docking/ratio semantics, visible splitters, layout persistence via `persist.*`, menus/toolbars/status bar, custom frame, DX11 rendering & `ImGui::Image` textures, fonts & DPI, input/clipboard pitfalls, `src/ui` component API and wiring of the DNT app |

Project-wide documents outside this folder: [`../AGENTS.md`](../AGENTS.md) (rules, invariants, memory goals, verification checklist),
[`../BUILD.md`](../BUILD.md) (build/run/test guide), [`../README.md`](../README.md) (overview).

## Maintenance rule
Whenever C++ code changes a format, formula, UI behaviour, dependency or benchmark, update **both** `AGENTS.md` and the
matching file in this folder, and record new test evidence in `CPP_VERIFICATION.md`.
