# C++ Verification Results — dntools (2026-12-27)

Evidence for the native C++20 application in `J:\dntool` (clang 23.1.8, Ninja, `build-release\dntools.exe`).
All results below were produced and verified on this machine on **2026-12-27**.

Build/run commands are in [`../BUILD.md`](../BUILD.md). Project structure and build plumbing are in
[`IMWINDOW_BUILD.md`](IMWINDOW_BUILD.md); ImWindow/ImGui internals are in [`IMWINDOW_GUIDE.md`](IMWINDOW_GUIDE.md).

## 1. Summary
| Check | Result | Time |
|---|---|---|
| CMake configure + Ninja build (all modules incl. viewers, renderer, persist, shader pack) | OK, clang 23, Release — `dntools.exe` (WIN32 GUI subsystem 2) + `dntools-cli.exe` (console subsystem 3) | — |
| `test\pak_core_test.exe` (default) | **5,269 checks / 0 failures** | ~75 s |
| `test\pak_core_test.exe --full` | **5,287 checks / 0 failures** | ~3–4 min |
| `test\dnt_core_test.exe` | **ALL PASS — 517 passed / 0 failed** | ~1.8–3.5 s warm |
| `test\dds_test.exe` | **ALL PASS — 416 checks / 0 failures** (DXT3/DXT5 always 4-colour; see §4 / §19) | — |
| `test\mesh_test.exe` | **ALL PASS — 1,147 checks / 0 failures** | — |
| `test\act_test.exe` | **ALL PASS — 1,008 checks / 0 failures** | — |
| `test\effect_test.exe` | **ALL PASS — 677 checks / 0 failures** | — |
| `test\mesh_renderer_test.exe` (DX11) | **ALL PASS — 303 checks / 0 failures** | — |
| `test\fx_test.exe` (FX runtime + DX11 FX render) | **ALL PASS — 262 checks / 0 failures** | ~2.2 s |
| `test\audio_test.exe` (decoders + mixer + signal-11 scheduler) | **ALL PASS — 774 checks / 0 failures** | ~2.5–3 s |
| `test\shader_pack_test.exe` | **ALL PASS — 13,128 checks / 0 failures** | — |
| `test\persist_test.cpp` (core + `ImwWindowManagerDX11` integration) | **ALL PASS — 212 core checks; 344 checks total / 0 failed** | — |
| `test\log_wrap_test.cpp` (headless harness) | **ALL LOG WRAP TESTS PASSED** | — |
| `test\ui_syntax_check.bat` | **ALL OK — 0 warnings** | — |
| `test\ui_smoke.bat` | **ALL UI SMOKE TESTS PASSED** | — |
| CLI smoke (`help x`, `ls Resource00.pak`, `shaders ...`) | OK (`Resource00.pak` → 27,640 files) | — |
| No-console build (`dntools.exe` WIN32 + `dntools-cli.exe`) | PE subsystem **2** vs **3**; `cmd /c "dntools.exe help x > out"` 17 lines, `cmd /c "dntools.exe help x | find /c /v \"\""` 17, `Start-Process -RedirectStandardOutput` 17; GUI launch has no console window (`dntool_gui_noconsole.png`) | — |
| Playable ACT viewer smoke (`cleric.act`, `cleric.act --anim Skill_ThorHammer`, `anta_a_present_crystal_bomb.act`) | OK — action picker + linked animation + FX + slider `/ N f`, FX-only fallback; screenshots `dntool_act*.png` (§16) | — |
| GUI smoke (32 PAKs + DNT / text / DDS / 3D mesh / ACT / ANI, `.skn` → mesh viewer, `--anim ThorHammer` FX + audio, restart/restore, maximize/close, splitters, fonts, grid resizer, tree, log wrap; final smoke 278 MB WS) | OK, screenshots listed in §16 | — |

The unit tests are standalone `.exe` files built with direct `clang++` commands (not CMake test targets yet — see *Open items*).

## 2. PAK core — `test\pak_core_test.exe`
Build command and options are in the header of `test\pak_core_test.cpp`; usage: `pak_core_test.exe [--full-scan] [--full]`.
Real-PAK tests require `L:\DragonNest\Resource00.pak .. Resource31.pak` and `J:\DNresource\Datamine\00001004\Patch00001004.pak`
(skipped with a message if absent). `--full-scan` reads EwAF256 headers of all 32 client PAKs (~40–80 s); `--full` implies
`--full-scan` and runs level-12 strip/re-encrypt on the whole `Patch00001004.pak`.

| Area | Verified result |
|---|---|
| AES-256 | FIPS-197 / NIST test vectors pass (self-contained `pak::Aes256`, ECB encrypt/decrypt) |
| EwAF256 | 410 encrypt → decrypt round-trips pass; header/key-table/padding rules (`>16` byte stripping) covered |
| Client corpus (32 PAKs) | 313,646 unique / 313,751 raw entries scanned successfully; **52,955 encrypted** entries (`--full-scan`/`--full`); **201 tombstones** handled |
| `Patch00001004.pak` | 895 files extracted, 894 encrypted entries, `\mapdata\grid\130_1a\0_0\trigger.ini` = **241,800 bytes** |
| `strip-enc` (level 12, no encryption) | output **52,420,940 bytes** (matches the expected reference size: 52,420,940) |
| `repack -e` (re-encrypted) | output **52,442,868 bytes**; dump round-trip works |
| `pack` + `dump` | byte-identical to source files |
| Independent extraction cross-check | MD5 of 895/895 extracted files identical to the reference extraction |
| Default run totals | 5,269 checks, 0 failures (~75 s) |
| `--full` totals | 5,287 checks, 0 failures (~3–4 min) |

## 3. DNT core — `test\dnt_core_test.exe`
Usage: `dnt_core_test.exe [corpusDir] [uistringXml] [outDir]` (defaults point at the local extracted DNT corpus and its `uistring.xml`; pass explicit directories to override).

| Area | Verified result |
|---|---|
| Fresh corpus tables | **848/848** parse, **2,303,398 rows**, **100 INT64 columns**, **848 `THEND`** trailers |
| `uistring.xml` | **252,360 messages** parsed from a **29,993,072 B** XML in **65 ms**; compact index **19,499,523 B (~19.5 MB)** |
| Relations memory | compact per-family indexes **9.3 MB** vs **86 MB** raw `itemtable` family (raw family bytes transient during warm-up, released immediately) |
| Connect IDs: `npctable._MapIndex` | `"1"` → "Prairie Town"; `"8,11"` → "Calderock Village, Saint Haven" (comma list) |
| Connect IDs: `npctable._ActorIndex` 1002 | → "NPC_Elder_Harold" |
| Connect IDs: `stageentertable._NeedItemID` | → "Memory Fragment" / "Trial Nest Entry Ticket" |
| Connect IDs: `itemtable._SkillID` 40001 | → "Small Red Potion" |
| Connect IDs: `_ItemCategoryType` 5 | → "(Enhancement)" |
| COL-key rule: `_EnchantID` 20 | → 5 rows in `enchanttable` |
| Negative cases | `accounteffecttable._Effect` / `_Explanation` are **not** FK-linked |
| Exports | CSV, XLSX and XML output validated with external tools (Python `zipfile`, `xml.etree`, `csv`) |
| Totals | ALL PASS — **517 passed / 0 failed** (~1.8–3.5 s warm) |

## 4. DDS decoder — `test\dds_test.exe`
| Area | Verified result |
|---|---|
| Synthetic DDS cases | formats, mips, bounds/validation checks pass |
| Real textures | The earlier 430-texture run was pixel-identical to the reference decoder (BC1/uncompressed/palette paths unchanged). **BC2 (DXT3) / BC3 (DXT5) colour halves were fixed after the game-capture comparison (§19): they now always decode as 4-colour mode** (hardware behaviour); the earlier decoder reused the BC1 helper for BC2/BC3 and turned index-3 pixels black whenever c0 < c1 (e.g. `just-glow_wj.dds` differed on 42,618 / 65,536 pixels). DXT1 keeps 3-colour + transparent mode. |
| BC2/BC3 c0<c1 tests | `dxt3_four_color_always`: c0=0x0000, c1=0xF800 -> index 0..3 = (0,0,0), (248,0,0), (82,0,0), (165,0,0) with explicit alpha; `dxt5_four_color_always`: same 4-colour result with DXT5 alpha table |
| Robustness | 2 extra files that crashed the earlier reference decoder are handled without crashing |
| Totals | ALL PASS — **416 checks / 0 failures** (411 before the DXT3/DXT5 4-colour tests) |

## 5. Mesh / skinning parsers — `test\mesh_test.exe`
Covers `src/viewers/{msh,skn,ani,skeleton,material}.*`. Fixtures are read from `L:\DragonNest\Resource*.pak` (override directory with `DN_PAK_DIR`). Build command in `BUILD.md` / the test header.

| Area | Verified result |
|---|---|
| Parsers | MSH v12/v13, SKN (entries, params), ANI v10/v11, compound ANI playlists, zero-length tombstone handling |
| Materials | SKN entry ↔ MSH mesh pairing, `g_DiffuseTex`, diffuse/ambient, alpha, fx flags |
| Skinning | `compute_skin_matrices` + `deform_mesh/normals` **match the reference runtime exactly** on wing / archer / warrior fixtures; root XZ motion removed |
| Synthetic / negative tests | malformed/truncated inputs rejected with error strings, no crash |
| Totals | ALL PASS — **1,147 checks / 0 failures** |

## 6. ACT subsystem — `test\act_test.exe`
Covers `src/viewers/{act,act_library}.*`.

| Area | Verified result |
|---|---|
| Local client ACT corpus (extracted `.act` files) | **18,232** binary ACTs (v1–v6) parsed: **278,721 actions / 4,344,662 signals, 0 errors** |
| PAK scan (10 PAKs) | 8,516 binary ACTs + 12 text playlists + 5 zero-byte entries handled |
| Compound playlists | `archer.act` → 18 child files / 2,043 actions; `warrior.act` → 22 files / 2,482 actions |
| Asset references | `warrior_skill_2st_mysticknight.act` → **403 assets** (`ActAssetRefs`: music/particles/effects/decals/actions/meshes/other) |
| ACT text dump | differential line-count check against the reference ACT text output → identical; `build_act_text`/`build_binary_act_text`/`build_compound_text` covered |
| Robustness | stricter malformed/truncated handling (rejected without crash); compound recursion cycle/depth-limit/error paths |
| Totals | ALL PASS — **1,008 checks / 0 failures** |

## 7. Effect parsers — `test\effect_test.exe`
Covers `src/viewers/effect.*` — `.ptc`/`.eff` parsing and `EffectTrack` sampling only (no runtime/renderer yet).

| Area | Verified result |
|---|---|
| ThorHammer fixtures | 15 `.ptc` + 11 `.eff` parsed, 0 errors |
| Client `.eff` corpus (32 PAKs) | **14,283** entries → **14,281 valid** (v10 12, v12 151, v13 182, v14 13,935, v15 1); 2 genuine rejects (a `.msh` payload named `.eff` + a zero-length tombstone) |
| Client `.ptc` corpus (32 PAKs) | **11,299** entries → **11,296 valid** (incl. 19 legacy v10 with harmless trailing bytes); 3 non-PTC payloads |
| Corpus count difference | An earlier reference extraction reported 11,009 valid EFFs; the 3,272 difference are **EwAF256-encrypted `.eff` blobs** that the extraction wrote undecrypted. The C++ reader decrypts them properly → 14,281 valid. |
| Track helpers | `sample_step`, `sample_catmull`, scalar/vec3 sampling, synthetic key tables, `banner_contains` |
| Totals | ALL PASS — **677 checks / 0 failures** |

## 8. DX11 mesh renderer — `test\mesh_renderer_test.exe`
Covers `src/viewers/mesh_renderer.*` (offscreen MSH + SKN materials + ANI animation renderer). Creates a D3D11 device (hardware, WARP fallback), renders real client assets at 256×256 and reads pixels back via a staging texture. Fixtures from `L:\DragonNest` (`DN_PAK_DIR` override).

| Area | Verified result |
|---|---|
| Projects rendered | wing: **542** non-background px / 1 texture; archer: **732** / 6 textures; warrior: **923** / 7 textures |
| Animation | frame 0 differs from a mid frame; static scene and compound-ANI fallback render the rest pose |
| Textures | textured vs untextured output differs (textures sampled), alpha == 1 |
| Camera | yaw/pitch/distance/target changes output; `reset_camera` restores it; orbit/zoom/pan paths covered |
| Camera helpers (Unity Scene view) | `look_camera` (RMB look in place): yaw 45→35, pitch −30→−32 with the eye fixed (< 0.05 units); `move_camera` (WASD/QE): W for 60 units → (-36.742, -30, 36.742) along forward, D strafe → (42.426, 0, 42.426) |
| Pipeline paths | init / resize / destructor / re-init; grid toggle; background colour; wireframe; error paths |
| Empty scene | zero-vertex `Msh` (effect-only ACT playback) substitutes nominal bounds −100..100 → center origin, `raw_extent 200`, `norm_scale 0.3`; suite re-run after the change: **303 checks / 0 failures** |
| Performance | CPU skinning ≈ **0.45 ms/frame** |
| Totals | ALL PASS — **303 checks / 0 failures** (294 before the camera-helper checks) |

## 9. ACT-driven FX runtime + DX11 FX rendering — `test\fx_test.exe`
Covers `src/viewers/effect_system.{hpp,cpp}` (C++20 effect runtime) and the FX pass in `src/viewers/mesh_renderer.{hpp,cpp}` (`set_action_effects`, `set_show_effects`, `fx_stats`), plus the app wiring (`updateActForAnimation` action matching, `FX` toggle, FX stats in the 3-row mesh toolbar). Runtime-only part needs no D3D; DX11 render part uses hardware, WARP fallback. Totals: **262 checks / 0 failures (~2.2 s)**.

| Area | Verified result |
|---|---|
| Deterministic RNG / seek | 48-bit LCG RNG reproduced bit-exactly; OverLine **all 96 frames** sequential update == fresh seek; bit-identical replay; loop wrap and frame-count change == fresh seek; `advance(dt)` clock |
| OverLine final counts (`Skill_OverLine_Attack_Landing`, `wa_skill3.ani[141]`) | Frames **3 / 20 / 35 / 60** match the reference runtime expectations exactly: instances **30 / 21 / 18 / 86**, particles **41 / 180 / 174 / 92**, mesh cards **39 / 263 / 257 / 50**, decals **28 / 34 / 34 / 17**. Ranges over the clip: instances **8..41**, particles max **268**, mesh cards max **96**, decals max **6**. (Older expected ranges of 17–39 instances / ≤88 mesh cards predate later reference fixes and are superseded by the measured ranges above.) |
| ThorHammer (`CL_Skill_ThorHammer` / `Skill_ThorHammer_PVP`) | 12/12 sampled frames exact vs `effect_test_vh.out`; per-texture sprite histograms, first 4 sprites and every mesh-card instance at frames 20/100/223 match the reference runtime; 26 `.ptc`/`.eff` assets, 28 mesh resources, 44 textures, 0 missing |
| Synthetic / edge cases | Missing / malformed `.ptc`/`.eff`/`.dds` logged + skipped without crash; same-frame spawns **not** deduplicated; signal 79 immediate stop / 80 linear fade; decals; double-play |
| DX11 render (ThorHammer 320A-320, frames 0/20/100/250) | After the FX fixes (alpha ref 1/255, DEST_ALPHA -> ONE, DiffuseUVScroll mask/scroll) frame 0/20/100/250 non-background pixels **4,775 / 100,536 / 68,537 / 98,796** with FX vs **1,710 / 2,289 / 1,891 / 2,172** without FX (diffs 3,661 / 99,126 / 58,584 / 94,729); alpha 255; **0 blend-state failures**; bump pass exercised (**232 bump frames**, frame 5: 47 sprites / 2 bump particles); sprites stay solid in wireframe; resize roundtrip; detach == no-FX; re-init reproduces frame 20; rebuilt `mesh_renderer_test` (303 checks) and `fx_test` (262 checks) pass after the changes |
| GUI smoke | `cleric.skn --anim ThorHammer`: animation `[13] Cl_Skill1_ThorHammer`, `ACT "Skill_ThorHammer" (173 signals)`, toolbar `FX: 18 inst, 72 part, 7 cards`, giant blue/gray FX rendered over the cleric, **427 MB WS / 474 MB private**, screenshot `J:\Temp\opencode\dntool_gui_thorham.png` |
| Known limits | Texture existence = non-empty provider bytes (corrupt DDS skipped by the renderer); point-light EFF ignored; trail/ribbon sig-12 mode; fixed-Y ground snap; exact-view / fixed-axis mesh billboards; mesh two-pass/culling and `yOrder` not implemented (same as the reference runtime); blend factors 11/12 mapped ZERO/ONE; constant blend factor (1,1,1,1); `advance(dt)` may drift — use `update(frame)`/override for exact seeking |

## 10. Audio — `test\audio_test.exe`
Covers `src/audio/audio_decode.{hpp,cpp}`, `audio_player.{hpp,cpp}`, `act_audio.{hpp,cpp}` (vendored `stb_vorbis.c` v1.25 and `minimp3.h` CC0 are `#include`d by `audio_decode.cpp`; no extra link libraries — waveOut is loaded via `LoadLibrary("winmm.dll")`). Totals: **774 checks / 0 failures (~2.5–3 s)**.

| Area | Verified result |
|---|---|
| Decoder reference sizes | PCM sizes exact on 11 samples + 7 references + 3 PAK files: `Archer_Skill_Airwalk.wav` 21,943 B → **96,768 B mono MP3**; `Ambience_Seagulls.ogg` 331,207 B → **2,375,680 B stereo**; `Fireworks_Bomb_a.ogg` 55,067 B → **240,640 B mono**; WAV byte-identical; Vorbis ±1 LSB; MP3 correlation 1.0 |
| Detection / WAV variants | Magic-first detection handles mislabeled real files (MP3-in-WAV etc.); WAV parser: PCM 8/16/24/32, float 32, extensible, A-law/µ-law, JUNK/iXML chunks, error cases (ADPCM rejected) |
| Mixer | 44.1 kHz stereo s16: default volume 10 % → 1638, 0.5 → 8191; clipping, stereo, resampling 48k→44.1k, loops, overlap, fades, stop/flush, async preload + pending voices, 64 MiB cache eviction, VOICE arbitration, signalId dedup |
| ACT signal-11 extraction + scheduler | OverLine frames 1/2/4; ThorHammer **18 events / 12 files / 18 signal ids**; deterministic virtual-clock timings (1/60, 2/60, 4/60 s); transport matrix (pause/seek/reverse/speed/loop-wrap/cancel re-arm); action-change fade; `_a/_b/_c` variants; probability; `nRandom==0` never plays; real wall-clock triggers at **0.017 / 0.033–0.034 / 0.067 s** vs expected 0.017 / 0.033 / 0.067; 3 overlapping voices |
| Output backends | waveOut device opened and a silent loop played + stopped; headless null-output pump works without an endpoint; `Offline` + `render_pcm` deterministic. Media Foundation was tested and rejected (no OGG; MP3 decoded 528 samples short per file) |
| Known limits | WAV ADPCM/other compressed tags rejected; >2 channels mix ch0/1 only; no 3D attenuation/pan; no gapless/crossfade; variant probe only lowercase `_a/_b/_c`; cache keyed by basename; OGG single logical stream only; waveOut shared-mode ~46 ms latency. No automated *audible* verification (scheduler/mixer verified digitally) |

## 11. Shader-pack reader & CLI — `test\shader_pack_test.exe`
Covers `src/pak/shader_pack.*` and the `dntools.exe shaders <file.dat> [outDir]` CLI (`runShadersCli` via `pak::runCli`).

| Area | Verified result |
|---|---|
| `K:\dnshader\DnShaders.dat` | SHD0, **9** entries, 106,976 B, exact EOF |
| `dnshaders2.dat` (client SHD1 shader pack) | SHD1, **170** entries, 1,205,051 B, exact EOF, **170 DXBC** (stages CSH 1 / VSH 60 / FSH 109) |
| `Resource10.pak:\resource\sharedeffect\dnshaders.dat` | SHD0, **456** entries, 17,691,380 B, exact EOF; **456 extraction files byte-identical** |
| CLI summary | diff line-for-line identical to the reference output |
| Robustness caveats | malformed SHD1 wrapper param stops safely instead of throwing an out-of-range read; SHD0 < 4 bytes prints `fxb=0`; SHD1 names already ending `.bin` extract as `.bin.bin` (reference naming kept) |
| Totals | ALL PASS — **13,128 checks / 0 failures** |

## 12. UI state persistence — `test\persist_test.cpp`
Covers `src/ui/persist.{hpp,cpp}` and the integration in `app::runApp` (`src/ui/app.cpp`). Build: core `-DDNTUI_PERSIST_NO_IMWINDOW`; integration `-DDNTUI_PERSIST_TEST_IMWINDOW` linked against `libImWindow.a`/`libimgui.a` with `-ldcomp` (see `BUILD.md`).

| Area | Verified result |
|---|---|
| Store / path | JSON at `%APPDATA%\dntool\state.json` (fallbacks `%LOCALAPPDATA%\dntool\state.json`, `<exe dir>\dntool\state.json`; override `DNTOOL_STATE_FILE`); atomic temp + `MoveFileEx` replace; ≤ 64 MiB; schema version 1 |
| Content | `layout` (verbatim ImWindow `SaveLayoutToString(false)` JSON — MainPlatformWindow Width/Height/Left/Top/Maximized, split ratios, panel classes), `window{x,y,w,h,maximized}`, `files{lastPaks,lastFile,lastDirs}`, `viewer{connectIds,autoFitAll,rowHeight,logWrap,meshGrid}` |
| Clamping | window rect clamped to a visible monitor work area, min 480×320; row height clamped 16–64 |
| ImWindow integration | real `ImwWindowManagerDX11`: layout restore replaces the default dock before the first Run (panels mapped by class name via `SetClassNameFunctions`; unknown class → fallback default layout); window rect applied separately; capture/apply round-trip |
| App integration | load state → `applyPersisted` → class-name functions → `apply_state` (default dock 0.78/0.32 only when no layout) → CLI args win, else reopen `lastPaks`/`lastFile` via deferred `openStartup`. Save triggers (`persistNow`): `SetMainWindowCloseCallback` synchronous save on title-bar X/WM_CLOSE while the window is still alive (before the queued DESTROY runs), immediate save on maximize/restore transitions (`IsWindowMaximized() != win_maximized`), 1 s periodic autosave, save when `mgr.IsExiting()` (File → Exit) |
| Restart smoke (GUI) | window restored at **104,104 1600×900**, dock layout restored, **Resource09 + `npctable.dnt` auto-reopened** — screenshot `J:\Temp\opencode\dntool_gui_restore.png`; test state file `J:\Temp\opencode\dntool_state_test.json` |
| Maximize → close → relaunch (GUI) | window maximized, closed via `CloseMainWindow()` → state JSON `window.maximized=true`, normal rect kept (182,182,1600,900), layout JSON `Maximized: true`; relaunch with state → `IsZoomed=true`, rect -8,-8 1936×1066, exit code 0 — screenshot `J:\Temp\opencode\dntool_gui_maximized.png`. Root cause fixed: queued DESTROY ran before the loop could save, and the 1 s autosave lagged after maximizing; now saved synchronously in the close callback + on maximize transitions. |
| Totals | ALL PASS — **212 core checks**; core + integration **344 checks / 0 failed** |
| Known limits | bounds of already-open floating platform windows are not clamped when the monitor layout changes; maximized restore uses the last normal rectangle |

## 13. Log wrapping — `test\log_wrap_test.cpp`
Headless harness (same stubs/fonts as `ui_smoke`; built via `J:\Temp\opencode\dntool_ui_check\build_log_wrap_test.bat` to `J:\Temp\opencode\dntool_ui_check\log_wrap_test.exe`). Covers `LogView::wrap` (default ON) in `src/ui/log_view.*`.

| Area | Verified result |
|---|---|
| Oracle row counts | wrapped visual-row count matches an independent `CalcTextSize` oracle for ASCII, paths, Hangul, spaces, empty entries, and a > 256 KB pathological line (+ note row) |
| Incremental cache | append and ring-buffer eviction match a fresh full rebuild |
| Wrap off | one row per entry with horizontal scrollbar restored; wrap on disables it |
| Scrolling | auto-scroll pins to the bottom wrapped row; wheel-up unpins; timestamps toggle re-wraps |
| Threading | background-thread appends while frames render are safe |
| Performance | 30,000 lines steady frames **~0.02–0.05 ms** (first full layout 20–250 ms one-time) |
| Limits | 256 KB per line (+ note), 1,000,000 rows max; full text preserved for Copy all/Export; `visual_row_count()` exposed |
| App hook | `app_log().wrap` synced to `state.json` `logWrap`; GUI screenshot `J:\Temp\opencode\dntool_gui_logwrap.png` / `_crop.png` (Wrap checkbox visible) |
| Totals | **ALL LOG WRAP TESTS PASSED** |

## 14. UI components — `test\ui_syntax_check.bat`, `test\ui_smoke.bat`, layout fixes
`ui_syntax_check.bat` compiles every `src\ui` component for warnings; `ui_smoke.bat` builds and runs `test\ui_smoke.cpp` (headless Dear ImGui harness with the real font atlas).

| Area | Verified result |
|---|---|
| Fonts / glyphs | **Segoe UI** (`segoeui.ttf`) UI primary with **Malgun Gothic merged** for Korean-only ranges, Consolas + merged Malgun for mono; atlas **2048×2048**, 2 fonts; Hangul resolvable and ASCII `\` renders as a real backslash (Malgun Gothic alone maps U+005C to a Won sign ₩). Verified via glyph-atlas check + screenshots `dntool_gui_pathfix.png` (viewer header `resource\char\char_common\f_costume_ghost_01_m.dds`), `dntool_filter_path.png`, `dntool_tooltip_path.png`. Falls back to Malgun primary if Segoe UI is missing. |
| Grid virtualization | **207,000 rows × 493 columns**, 900×600 viewport: **198 `cell_text` calls/frame**, **~0.11–0.12 ms/frame** |
| Auto-fit all | 493 columns × 96 samples ≈ **2.4 ms** |
| TextView | 200,000 lines, unwrapped ≈ **0.03 ms/frame** |
| Grid resizer | `header_sep #4a4a4a`, hover `#5b9bd5`, active `#9fd0ff`; ±8 px tolerance choosing the nearest boundary and clamped to half the adjacent column width (20 px columns still clickable); separators drawn on top (1 px normal, 2 px hover/drag); row-height edge grab 5 px with 2 px `#5b9bd5` highlight. Verified via headless tree/grid check + screenshots `dntool_grid_sep_hover.png`, `dntool_grid_sep_drag.png`, `dntool_grid_autofit_edge.png`, `dntool_grid_edge_hover.png`; double-click auto-fit, drag resize and row-height drag still work. |
| Files tree | Directory rows use `SpanAvailWidth` only (no `OpenOnArrow`): single click anywhere on a row (arrow, text, empty right space) toggles expansion; hover spans the full row. Verified via headless check + screenshots `dntool_tree_hover.png`, `dntool_tree_expanded*.png`. |
| Selection / keyboard | click, Down, Ctrl+End, Ctrl+C (clipboard text matches selection); badge click / filter / log tests pass |
| Title-bar close | `ImwWindowManager::OnClosePlatformWindow` patched so closing the MAIN platform window always exits (docked panels are non-closable) and invokes `SetMainWindowCloseCallback` (used for synchronous state save) before queuing DESTROY; `Process.CloseMainWindow()` exits with code 0; secondary windows still respect unclosable panels |
| Panel splitters (ImWindow) | `ImwContainer::Paint`: hit area `iSeparatorSize` 5 → 9 px; after the invisible dragger, a visible full-length 1.5 px line `#666666` (2 px `#5b9bd5` hover, 2 px `#9fd0ff` dragging) + centered 44 px grip pill `#9a9a9a` (blue on hover/drag) for both horizontal and vertical splits; `ResizeNS`/`ResizeEW` cursors; `m_bVisibleDragger` stays false. Verified `dntool_gui_final.png`, `dntool_split_crop.png`, `dntool_split_vcrop.png`. |
| Files panel cleanup | Redundant action buttons removed from `drawFilesPanel` (Open PAK/Folder/Close/Pack/Repack now only in the top toolbar + File menu): panel shows summary (`N PAKs • M files` or hint) + filter + tree/list only. Verified in `dntool_gui_final.png`. |
| Totals | syntax: ALL OK, 0 warnings; smoke: **ALL UI SMOKE TESTS PASSED** |

## 15. CLI smoke
| Command | Result |
|---|---|
| `build-release\dntools-cli.exe help x` | prints the command list (help, ls, find, dump, pack, repack, strip-enc, shaders) — console-subsystem twin |
| `build-release\dntools-cli.exe ls L:\DragonNest\Resource00.pak` | works — **27,640 files** listed |
| `build-release\dntools-cli.exe shaders <file.dat> [outDir]` | works — SHD0/SHD1 summary + extraction (see §11) |
| `build-release\dntools.exe help x` (GUI subsystem) | PE header subsystem **2** (`dntools-cli.exe` = 3). From `cmd.exe`: `cmd /c "dntools.exe help x > J:\Temp\opencode\cli_cmd_out.txt 2>&1"` → **17 lines**; `cmd /c "dntools.exe help x | find /c /v \"\""` → **17**; `Start-Process -RedirectStandardOutput` → 17 lines / exit 0. (PowerShell `& .\dntools.exe …` does not capture GUI-subsystem stdout into its pipeline — Windows quirk; use `dntools-cli.exe`.) |
| `build-release\dntools.exe --gui L:\DragonNest\Resource09.pak --file resource\ext\npctable.dnt` | window opens with **no console window** behind it (`dntool_gui_noconsole.png`) |

## 16. GUI integration smoke
Launch: `build-release\dntools.exe --gui <pak dir or files> [--file <subfile path>]`. Unless noted, scenarios loaded the **32 client PAKs**
from `L:\DragonNest` in the same session (`32 PAKs / 313,445 merged files` after last-wins merging and tombstone hiding).

| Scenario | Verified | Screenshot |
|---|---|---|
| `--gui L:\DragonNest --file resource\ext\npctable.dnt` | GUI launches clean; all 32 PAKs opened; npctable **107 columns × 3,187 rows**; uistring **252,360 messages** loaded; Connect labels shown (e.g. "NPC_Elder_Harold", "Mayor Harold") | `J:\Temp\opencode\dntool_gui.png`, `J:\Temp\opencode\dntool_gui_dnt.png` |
| `maptable.dnt` | **491 columns × 2,065 rows**; grid displays/sizes correctly | `J:\Temp\opencode\dntool_gui_maptable.png` |
| `enchanttable.dnt` | **44.6 MB**, **207,478 rows** opens and stays responsive; peak working set 342 MB | — |
| `uistring.xml` (text viewer) | ~30 MB XML opens in the virtualized text viewer | `J:\Temp\opencode\dntool_gui_text.png` |
| `accounteffecttable.dnt` | opens; uistring text mode / details behave as in `dnt_core_test` | — |
| DDS `mapdata\grid\beyond_ark_collapsed_l_fut\beyond_ark_collapsed_l_fut.dds` | decoded (256×256 **DXT5**) and displayed with a DX11 texture | `J:\Temp\opencode\dntool_gui_dds.png` |
| `--gui L:\DragonNest --file resource\char\player\archer\archer.msh` | 3D viewer alive; textured archer with grid/axes; toolbar `6 meshes | 55 bones | SKN ok | 141 animations | 6/6 textures | animated`; animation playing; **448 MB WS / 484 MB private** | `J:\Temp\opencode\dntool_gui_mesh.png` |
| `.act` `warrior_skill_2st_mysticknight.act`, `.ani` `wa_skill3.ani`, other `.msh` | open cleanly in the GUI smoke session (`.act` → playable ACT viewer, fallback text; ANI summary / mesh views) | — |
| `--gui L:\DragonNest --file resource\char\player\cleric\cleric.act` | Playable ACT viewer: compound playlist flattened, child combo `cleric_basic.act`; action combo shows `[0] Stand (90 f, 32 sig)` with **85 actions**; info `[1/85] "Stand" | link ANI: CH_Cleric_10001_Stand | 90 f, 32 signals | mesh: cleric.msh | anim: CH_Cleric_10001_Stand`; `< Prev` / `Next >` / Pause / Restart + slider `/ 90 f`; textured cleric animated on the grid; row 2 = Wire, Grid, FX, Reset view, Vol 10 % | `J:\Temp\opencode\dntool_act1.png` |
| `--gui L:\DragonNest --file resource\char\player\cleric\cleric.act --anim Skill_ThorHammer` | `selectActActionByName` searched compound children → log `ACT action [1/30] "Skill_SinBreaker"…` then `[21/30] "Skill_ThorHammer_PVP"`; child combo `cleric_skill_1st_paladin.act`; info `[21/30] "Skill_ThorHammer_PVP" | link ANI: Cl_Skill1_ThorHammer | 330 f, 176 signals | mesh: cleric.msh | anim: Cl_Skill1_ThorHammer`; slider `/ 331 f` (slider label fixed: `%.0f` + separate `/ N f`; old `"%.0f / %d"` showed garbage); cleric mid-swing with lightning-wing FX; action dropdown lists `[16]…[24]` actions with frame/signal counts; **321.5 MB WS / 373.4 MB private** | `J:\Temp\opencode\dntool_act2.png`, `J:\Temp\opencode\dntool_act3.png` |
| `--gui L:\DragonNest\Resource04.pak --file mapdata\resource\prop\brokendamage\anta_a_present_crystal_bomb.act` | No sibling mesh → `mesh: none (FX/audio only)`, `[4/7] "Idle3_S3" | link ANI: ANTA_A_Present_Crystal_Bomb | 780 f, 31 signals | mesh: none (FX/audio only) | anim: -`, `/ 781 f`, `FX: 1 inst, 2 part, 5 cards`; blue crystal orb rendered over the grid with nominal empty-scene bounds (−100..100) | `J:\Temp\opencode\dntool_act_fxonly.png` |
| No-console launch (GUI subsystem) | `Start-Process build-release\dntools.exe --gui …`: only the DNTool window (no cmd/console window), title `DNTool - PAK / DNT / DDS viewer`, exits cleanly on `CloseMainWindow` | `J:\Temp\opencode\dntool_gui_noconsole.png` |
| Restart / restore (no GUI args after exiting via title-bar X / File → Exit) | window position **104,104 1600×900**, dock layout restored, **Resource09 + `npctable.dnt` auto-reopened**; exit code 0 | `J:\Temp\opencode\dntool_gui_restore.png` (state file `J:\Temp\opencode\dntool_state_test.json`) |
| Maximize → close (`CloseMainWindow`) → relaunch | state JSON `window.maximized=true`, normal rect kept 182,182 1600×900, layout `Maximized: true`; relaunch `IsZoomed=true`, rect -8,-8 1936×1066; exit code 0 | `J:\Temp\opencode\dntool_gui_maximized.png` |
| `cleric.skn --anim ThorHammer` | `.skn` opens sibling `.msh` in the 3D viewer; animation `[13] Cl_Skill1_ThorHammer`; `ACT "Skill_ThorHammer" (173 signals)`; toolbar `FX: 18 inst, 72 part, 7 cards`; giant blue/gray ThorHammer FX rendered over the cleric; **427 MB WS / 474 MB private** | `J:\Temp\opencode\dntool_gui_thorham.png` |
| Mesh viewer camera automation | mouse over the viewport + W held → camera target moved to **(-23.9, -19.5, 23.9)** (60·dt normalized units along forward; works while paused); toolbar tooltip `LMB orbit, RMB look, MMB pan, WASD/QE move, Shift 3x, wheel zoom, F reset`; no debug overlay left in source | — |
| `.skn` `resource\char\player\archer\archer.skn` | opens the 3D viewer via sibling `.msh`; log `ACT archer: 18 files, 2043 actions`; info `ACT "Event_Mq36_03_1_sc03" (2 signals)` | — |
| Final GUI smoke (all 32 PAKs + `npctable.dnt`) | **278 MB WS**; visible panel splitters (line + grip pill, hover/drag highlight), Files panel without action buttons | `J:\Temp\opencode\dntool_gui_final.png`, `dntool_split_crop.png`, `dntool_split_vcrop.png` |
| Path glyphs, tree, grid resizer, log wrap | see §14 — backslash paths, tree hover/expansion, separator hover/drag/auto-fit, row-edge hover, Wrap toolbar | `dntool_gui_pathfix.png`, `dntool_filter_path.png`, `dntool_tooltip_path.png`, `dntool_tree_*.png`, `dntool_grid_*.png`, `dntool_gui_logwrap.png` / `_crop.png` |

**Integration fix found by smoke testing:** opening the `--file` subfile at startup before the first ImGui frame crashed (AV) because
`ImGui::CalcTextSize` (auto-fit/layout) needs an active frame and font. Fixed by deferring `openStartup` into the first `OnGui`
frame (still the rule for any startup loading/measurement).

## 17. Memory measurements (working set)
Measured as the `dntools.exe` **working set** after loading **all 32 client PAKs** and opening the viewer shown
(single-run snapshots; private memory during the DNT/text runs was ~293–364 MB, archer mesh run 484 MB private).

| Scenario | Working set |
|---|---|
| Empty GUI | ~102 MB |
| Single PAK loaded (DDS viewer) | ~111–116 MB |
| 32 PAKs + `npctable.dnt` (107 cols × 3,187 rows) | 277 MB |
| 32 PAKs + `maptable.dnt` (491 cols × 2,065 rows) | 278 MB |
| 32 PAKs + `accounteffecttable.dnt` | 270 MB |
| 32 PAKs + `uistring.xml` in TextView | 282 MB |
| 32 PAKs + `enchanttable.dnt` (44.6 MB, 207,478 rows) | **342 MB (peak)** |
| 32 PAKs + 3D mesh `archer.msh` (6 meshes, 6 textures, animated) | 448 MB WS / 484 MB private |
| 32 PAKs + `cleric.skn --anim ThorHammer` (3D mesh + FX + audio) | 427 MB WS / 474 MB private |
| 32 PAKs + `cleric.act --anim Skill_ThorHammer` (playable ACT viewer: mesh + anim + FX + audio) | 321.5 MB WS / 373.4 MB private |

Context: the earlier DNT viewer design ballooned to **~4 GB**. The C++ design that keeps this bounded: lazy DNT rows, compact uistring index
(19.5 MB for 252,360 messages), compact relation indexes (9.3 MB), transient raw family bytes only during warm-up, draw-list
virtualized grid, virtualized text view, per-scene texture cache for the mesh viewer, virtualized wrapped log view, FX asset/texture caches and a capped 64 MiB PCM audio cache. All measured scenarios stay far below 4 GB. See `AGENTS.md` *Memory goals*.

## 18. Open verification items / known gaps
- **Not implemented:** stage `.ini` viewers, non-DDS image viewers (PNG/JPG/…), runtime loading of client shader packs (`.fxb`/DXBC) into the renderer (the renderer uses its own built-in HLSL; the SHD0/SHD1 reader/CLI exists), Logs Export button / `dntools.log` sink, DNT details file-reference Open, async DNT search/export, CMake/CTest test targets. No verification claims for these.
- **FX limits:** texture existence = non-empty provider bytes (corrupt DDS skipped by the renderer); point-light EFF ignored; trail/ribbon signal-12 mode; fixed-Y ground snap; exact-view / fixed-axis mesh billboards; mesh two-pass/culling and `yOrder` not implemented (same as the reference runtime); blend factors 11/12 mapped ZERO/ONE; constant blend factor (1,1,1,1); `advance(dt)` may drift (use `update(frame)` for exact seeking).
- **Audio limits:** no automated *audible* verification (scheduler/mixer/decoders verified digitally; waveOut opened and plays a silent loop); WAV ADPCM/other compressed tags rejected; >2 channels mix ch0/1 only; no 3D attenuation/pan; no gapless/crossfade; variant probe only lowercase `_a/_b/_c`; cache keyed by basename; single logical OGG stream; waveOut shared-mode ~46 ms latency.
- **Logs:** wrapping is implemented and verified (§13), but the Logs panel still does **not** expose an Export button (`LogView::export_to_file()` exists in the component, unwired) and there is no automatic `dntools.log` file sink.
- **Persistence limits:** state covers dock layout, main window rect/maximized flag (saved synchronously in the close callback and on maximize/restore transitions), last PAKs/file/dirs and viewer settings. Bounds of already-open **floating platform windows** are not clamped when the monitor layout changes; maximized restore uses the last normal rectangle.
- **Files panel:** action buttons were intentionally removed (they duplicated the toolbar/menu); screenshot-based smoke confirms the summary + filter + tree layout.
- **MeshRenderer limitations:** no shadows, fog, specular, spherical-map, UV-scroll or additive blending; floor grid is finite 6/30-unit line geometry (not infinite analytic LOD); mips only when the DDS carries a complete chain (no runtime mip generation, MSAA or sRGB handling); CPU skinning only; per-mesh blended sort; no device-lost handling. FX rendering is supported (see §9).
- **Shader-pack caveats:** malformed SHD1 wrapper params stop safely instead of throwing an out-of-range read; SHD0 payloads < 4 bytes report `fxb=0`; SHD1 names that already end in `.bin` extract as `.bin.bin` (kept identical to the reference naming).
- **Test packaging:** the test programs are standalone sources in `test\` built on demand with direct `clang++` commands; the compiled `test\*.exe` outputs and the old `test\00Resource.pak` fixture copies were deleted in the cleanup (2026-12-27) and `*.exe` is git-ignored. None are CMake/CTest targets yet and `cmake --build build-release` does not rebuild them. Adding a `dnt_core` library + test targets is the next step.
- **DNT details bar:** resolves uistring text and linked relation labels; it has no clickable "Open" button for file references (e.g. `.xml`/`.lua`/talk files) yet.
- **UI-thread work:** DNT search, CSV/XLSX/XML export, `uistring.xml` parsing (first DNT open) and PAK loading are synchronous on the UI thread. Fast in the tested scenarios; worst-case timings for search/export on the largest tables are not recorded here.
- **Warm-up transient memory:** the relation provider hands out family file bytes as a vector during warm-up (up to ~86 MB for the `itemtable` family), released immediately after indexing; persistent indexes are compact. Not tested with a hard memory cap.
- **Full 32-PAK repack:** `--full` runs level-12 strip/re-encrypt on `Patch00001004.pak` and an encrypted-header scan of all 32 PAKs; a complete 32-PAK repack size/RAM measurement has not been recorded.
- **Effect corpus note:** an earlier reference extraction reported 11,009 valid EFFs and left 3,272 encrypted `.eff` blobs undecrypted; the C++ corpus figure (14,281 valid of 14,283) is the corrected number (see §7).
- **GUI automation:** GUI verification is manual smoke testing with screenshots (paths above); there is no scripted GUI test.
- **DDS test header:** the comment at the top of `test\dds_test.cpp` still describes synthetic-only inputs; the verified run also performs the 430-texture reference cross-check (DXT3/DXT5 now intentionally match hardware 4-colour decoding instead of the earlier BC1-reuse quirk - see §4 / §19).
- **FX mesh cards:** the game renders EFF mesh cards with its full character/effect mesh shader (normal map, multi-light, t6 lookup, mask + UV scroll); DNTool's FX pass uses its simplified FX shader with SKN diffuse texture, lighting approximation and DiffuseUVScroll mask alpha/UV scroll. `DiffuseUVScrollTiling` tiling, normal-map/multi-light terms and actor-space placement (player mesh, ground cracks at the caster) are not replicated.

## 19. Game-capture comparison - `knight_beatcrush.act [3] Shoot`

Goal: find why `resource\weapon\player_projectile\warrior\knight_beatcrush.act` action `[3] "Shoot"`
looked different from the game. Captures: `L:\New folder\here-frame13253.rdc` (game `dragonnest_x64`,
D3D11, frame 13253, the best of 5 captures; Colour Pass #4 = EIDs 1005-2912, 199 draws of which 128 are
FX draws) and `L:\New folder\here.rdc` (DNTool capture). Read with the RenderDoc v1.47 MCP bridge
(`%TEMP%\renderdoc_mcp` file IPC) plus `renderdoccmd convert -c zip.xml` (XML pipeline state + side-car
`.zip` with every buffer referenced by the chunks, including constant-buffer values).

| Finding | Game capture evidence | Fix |
|---|---|---|
| BC2 (DXT3) / BC3 (DXT5) colour decode | Game textures `wj-tx_smokeflow_02.dds` (r104143), `wj-tile_1.dds` (r103297), `just-glow_wj.dds` (r103275), `crack_dissolve_3/4/5-wj.dds` (r104051/53/55), `eye_hjh_t_fireball.dds` (r103955, DXT3), `wj-tx_electric_2*.dds` (r104069/71) are hardware-decoded BC2/BC3: the colour half is always 4-colour. Our decoder reused `decompressBc1Block` for BC2/BC3, so every block with c0 < c1 used the 3-colour + transparent branch and wrote index-3 pixels as opaque black (just-glow differed on 42,618 / 65,536 pixels). This produced the giant opaque black slabs / wrong colours in the viewer. | `decode_bc1_color(..., bool bc1_transparent_mode)` - BC2/BC3 pass `false` (always 4-colour); DXT1 keeps 3-colour + transparent. `dds_test` 416 checks. |
| FX alpha test | Game PS 69973 (FX sprites + cards) and PS 102666 (Flat FX mesh cards): `discard if alpha < cb0[0].x` with `cb0[0].x = 0x3b808081 = 1/255` (`0.0039215689`) for every FX draw. Our FX pass used `alpha8 < 128` for EFF mesh cards, clipping soft cards. | FX alpha ref = 1/255 (`uFxParams2.z = 1.0`); particles still alphaTest = 0. |
| DEST_ALPHA blend factor | Game blends for `WJ-Fx_Wind_Helix_Reverse` (`WJ-S_Helix_3*.skn`, raw EFF `blendOp=1/3`, `destBlend=7` or `dst=2`) are `SRC_ALPHA + ONE [ADD/REV_SUBTRACT]`; `WJ-FX_ElectricBend` raw `src=3,dst=7` is `SRC_COLOR + ONE [ADD]`. The game client maps D3DBLEND_DESTALPHA (zero-based 6) to `D3D11_BLEND_ONE`; never `DEST_ALPHA`. | `fx_blend_factor(6)` returns `D3D11_BLEND_ONE`. |
| DiffuseUVScroll mask + scroll | Game helix/electric/smoke meshes use PS 102994 / 103239; disassembly lines 161-173: `mask = t7.xwyz(uv)`, `uv' = uv + mask.r * frac(scroll * time)`, `diffuse = t0(uv') * color`, `alpha = mask.a * diffuse.a` with `time = cb0[1].x` (seconds); SKN params `g_MaskTex=mask_2-wj.dds`, `g_ScrollSpeedU=-1.8`, `g_ScrollSpeedV=0.5`. | `FxSubMesh{scroll_u, scroll_v, scroll_mask, mask_tex_name}` loaded from SKN params for `DiffuseUVScroll*` materials; `FxFrame::clock_frame`; FX shader samples `uMaskTex` (t2) and applies `mask.r * frac(scroll*time)` UV offset + `mask.a` alpha. |

Other observations: game FX draws in pass #4 use `SRC_ALPHA+ONE[ADD]` (105), `SRC_ALPHA+INV_SRC_ALPHA[ADD]` (46), `SRC_COLOR+ONE[ADD]` (25), `SRC_ALPHA+INV_SRC_ALPHA[REV_SUBTRACT]` (13), `SRC_ALPHA+ONE[REV_SUBTRACT]` (7); no `DEST_ALPHA` state appears. EFF mesh cards (helix, smoke sphere, electric bend, fireball, magic circle, Flat planes) are drawn with the game's mesh shaders (PS 102666/102994/103239/103295, VS 68750) which add normal-map sampling, multi-light terms and a t6 lookup on top of the diffuse/mask formula; the C++ FX pass approximates these cards with its FX shader and now reproduces the overall burst closely.

Result after the fixes (rebuilt `dntools.exe`, 32 PAKs, `--file resource\weapon\player_projectile\warrior\knight_beatcrush.act --anim Shoot`, `DNTOOL_STATE_FILE` isolated): no console errors; frame 48 `FX: 26 inst, 138 part, 67 cards`, frame 84 `FX: 33 inst, 190 part, 63 cards`, frame 105 `FX: 39 inst, 184 part, 73 cards`; the viewer now renders the bright white/gold energy burst, rising helix smoke/flame column, shockwave rings, sparks and debris (screenshots `J:\Temp\opencode\kbc4_1.png` .. `kbc4_8.png`), comparable to the game thumbnail `game13253_thumb.jpg` (bright white burst, rising white helix streaks, shockwave ripple, sparks). The earlier black pillar / opaque dark cards are gone.

Regression tests after all changes: `dds_test` 416 / 0, rebuilt `fx_test` 262 / 0, rebuilt `mesh_renderer_test` 303 / 0.

Remaining known differences: the game also draws the player character and places the ground cracks at the caster's feet; DNTool plays the ACT at the origin with no actor/camera binding. `DiffuseUVScrollTiling` tiling and the full mesh-shader lighting/normal-map/t6 terms for effect meshes are not implemented. Only game frame 13253 was inspected in detail; the other four captures were not analysed.

## 20. ACT first-select / playback performance (2026-12-27)

Symptom: selecting a skill in the playable ACT viewer for the first time stuttered heavily. Standalone
benchmark (`J:\Temp\opencode\perf_act.cpp`): 32 client PAKs (313,445 files),
`resource\char\player\warrior\warrior_skill_1st_paradoxwarrior.act`, action `Skill_TerminusEdge`,
150 frames of `EffectSystem` at 60 fps with the real workspace provider.

| Measurement | Before | After |
|---|---|---|
| `Workspace::listDirectory(dir, ".ani")` | 39.6–40.5 ms | **1.2 ms** |
| EffectSystem provider over 150 frames (92 calls): `findAsset` / read / total | 1158.0 / 3.9 / 1162.0 ms | **0.4 / 2.6 / 3.0 ms** |
| 150-frame `set_time` simulation | 1172.9 ms total; 33 frames > 3 ms; **worst 214.4 ms @ frame 3** (frames 64–81: 32–165 ms) | **12.6 ms total; worst 0.63 ms @ frame 3; no frame > 3 ms** |
| Cold ANI search in the folder (first skill) | 153–155 ms (5 ANI files read/parsed) | 113.5 ms cold (candidate files token-ordered); later skills use the name index + background worker |

Root cause: `Workspace::findAsset`, `listDirectory`, `findIgnoreCase` and `findFile` scanned all 313k
paths linearly. `findAsset` ran once per uncached FX/ANI/texture/audio asset inside the spawn frame
(~13 ms each × 92 assets), producing the 30–214 ms hitches; every ANI search also paid 40 ms per
`listDirectory`.

Fix:
- `Workspace::rebuildIndex` builds lookup indexes into `m_paths` (originally two sorted `uint32` index
  vectors: lowercase basename+full path then lowercase full path; later `m_byBase` was replaced by
  lowercase-basename hash chains and `m_byLowerPath` is sorted from a lowercased blob — see §37; query
  semantics and results are unchanged). `findAsset`, `findIgnoreCase`, `findFile` and `listDirectory`
  use them instead of scanning every path; `listDirectory` returns direct children only and re-sorts its
  result case-sensitively (same semantics as before). `m_assetCache` is guarded by
  `m_assetCacheMutex` (audio decode worker + ANI indexing worker may call `findAsset`/reads).
- `findActAnimation` keeps a persistent per-folder ANI name index (`m_aniIndex`), skips files known not to
  contain the target, orders candidates by file-stem token overlap, and records names via
  `rememberAniNames`; `startAniIndexing` pre-indexes the remaining `.ani` files of the mesh folder in a
  background thread (joined in `clearViewer`/`~DntApp`).
- Opt-in perf log: `DNTOOL_PERF_LOG=<file>` appends `act_action`, `reload_scene` and `slow_frame` (>20 ms)
  lines; unset opens no file.

GUI verification after the fix (rebuilt `dntools.exe`, all 32 PAKs,
`--file resource\char\player\warrior\warrior_skill_1st_paradoxwarrior.act --anim TerminusEdge_Instant2`,
`DNTOOL_PERF_LOG` set):
```
reload_scene ms=9.5 frame_count=155 meshes=7
act_action index=0 name="Skill_SideAttack" ms=63.5..108.1      (first action in the folder: cold ANI search + scene)
reload_scene ms=6.4
act_action index=50 name="Skill_TerminusEdge_Instant2" ms=24.1..35.0   (warm: only the matching ANI read/parse + scene)
```
No `slow_frame` line (>20 ms) appeared during ~9 s of looping playback; screenshot `war1_1.png` shows the
skill playing (player slash arc + smoke, `FX: 34 inst, 96 part, 33 cards`). DNT viewer smoke with
`resource\ext\npctable.dnt` still resolves `resource\uistring\uistring.xml` (18.6 MB index in 48 ms),
Connect IDs and rows (`npc1_1.png`).

Remaining: the very first action in a folder still pays one cold ANI search (~60–110 ms, includes one
1–6 MB ANI read + parse and scene reload); choosing an action whose ANI has not been loaded yet costs
~15–35 ms (read+parse+`reload_scene`); stopping/cancelling the background indexer joins the current ANI
read/parse (≤ ~30 ms) when switching files. No frame-time regression tests are automated; the benchmark
lives in `J:\Temp\opencode` and the perf log is opt-in.

## 21. UI polish (2026-12-27)

Changes:
- **Persistence:** `serialize_state` writes only `files.lastDirs`; `map_state_json` ignores legacy `lastPaks`/`lastFile`
  keys. `DntApp::syncPersisted` no longer assigns them and `runApp` no longer reopens the last session when started
  without CLI arguments. `PersistedState::last_paks`/`last_file` stay in the struct as unused legacy fields.
- **Reset default layout:** AppMenu View -> "Reset default layout" -> `requestResetLayout()` / `takeResetLayoutRequest()`
  -> `resetDefaultLayout()` between frames: restores the normal window rect temporarily, calls
  `ImwWindowManager::LoadLayoutFromString` with the default layout JSON (root `Vertical=false, SplitRatio=0.22`;
  left column `Vertical=true, SplitRatio=0.68`; same as the first-run docking), then persists.
- **`.dat` decoder:** `ext == "dat"` runs `pak::parseShaderPack`; success fills `m_textView` with
  `formatShaderPackSummary` + `formatShaderEntryLine` per entry (`ViewerKind::Text`); failure shows
  "Not a SHD0/SHD1 shader pack (...)" + metadata/hex (`ViewerKind::Default`).
- **Binary toggle:** `m_binaryView`, `m_binaryBytes`, `toggleBinaryView()`, shared `buildHexPreview()` (64 KiB cap, true
  size/truncation note); Viewer header shows `Binary` / `Back to viewer` for DNT/Image/Mesh/Act; body swapped only, `m_kind`
  and renderer state untouched.
- **Viewport background:** `m_meshBg[3]` (default `#333333`), `ColorEdit3("BG", ...)` in `draw3DControlsRow()` ->
  `m_meshRenderer.set_background(...)`; `openMsh`/`prepareActScene` use `m_meshBg`; session-only.
- **Repack warning:** `drawRepackDialog()` shows "Backup your files before testing this unless you know what you're doing."
  in amber above the inputs.
- **Logs / ImGui assertion:** `LogView::draw_list()` now always calls `EndChild()` after `BeginChild()` (the
  "Must call EndChild() and not End()!" assertion came from `EndChild()` being skipped when the child was
  clipped/hidden during a resize). Toolbar controls wrap greedily across rows; count label wraps; wrap layouts
  <= 10,000 live rows re-wrap immediately on width change; list min height 1 px and skipped if the remaining area is empty;
  wrap mode resets `ScrollX`; auto-scroll pins to `ImGui::GetScrollMaxY()`.

Verification:
- `test\persist_test.cpp`: core 250 checks / 0 failed (exit 0); ImWindow integration 382 checks / 0 failed (exit 0);
  asserts no `lastPaks`/`lastFile` in saved JSON, full legacy state still loads and re-serializes without them,
  `lastDirs` round-trips.
- `test\log_wrap_test.cpp`: ALL LOG WRAP TESTS PASSED, including `test_resize_and_clipped_child` (wide -> 150 px ->
  medium -> wide and height-only resizes in an `ImwContainer`-style host child: no host/list horizontal scrollbar,
  zero `ScrollX`, content height matches oracle, pinned to bottom; clipped/hidden child frames keep the window stack
  intact). 30k-line steady frame still ~0.03-0.05 ms.
- GUI smoke (rebuilt `build-release\dntools.exe`, temp `DNTOOL_STATE_FILE`):
  - legacy state with `lastPaks`/`lastFile` + `--gui` -> empty workspace (`PAKs: 0 | Files: 0 | Viewer: none`), saved JSON
    no longer contains `lastPaks`/`lastFile` (`final_empty_1.png`);
  - `--gui L:\DragonNest --file resource\sharedeffect\dnshaders2.dat` -> `Viewer: text | dnshaders2.dat`,
    `dnshaders2.dat: magic=SHD1 count=170 bytes=1205051 consumed=1205051 (exact EOF)` and shader entries listed
    (`final_dat_1.png`);
  - agent smoke: `dnshaders.dat` -> `SHD0 count=456`; invalid `.dat` fallback; Binary toggle on DDS/MSH/ACT shows true
    size + hex and Back to viewer restores rendering/progress; BG `#333333` -> `#DC5353` updates viewport and survives
    `prepareActScene`; Reset default layout restores 22/78 + 68/32 after dragging splitters and after floating the
    Viewer; Repack dialog warning visible; controls row fits at 1600 px.

## 22. Static build, LTO=full, strip, icon, outer-edge resize (2026-12-27)

Build changes (`CMakeLists.txt`):
- Release compile flags: `-O3 -DNDEBUG -flto=full` (C and C++, all targets incl. ImWindow/ImGui/libdeflate);
  Release link flags: `-flto=full` globally plus `-static -static-libgcc -static-libstdc++` on `dntools` and
  `dntools_cli`; POST_BUILD `llvm-strip -s` (`CMAKE_STRIP` = `J:/clang/bin/llvm-strip.exe`) on both.
- `resources/app.rc` (`1 ICON "app.ico"`) added to both executables; `resources/app.ico` contains the
  48/32/16 px icons extracted from `L:\DragonNest\dnlauncher - Copy.exe` (RT_GROUP_ICON 50 -> RT_ICON 1/2/3).

Verification:
- `llvm-objdump -p build-release/dntools.exe` (and `dntools-cli.exe`): imports only Windows system DLLs
  (`KERNEL32`, `USER32`, `SHELL32`, `ole32`, `d3d11`, `dxgi`, `D3DCOMPILER_47`, `api-ms-win-crt-*`); no
  `libc++.dll` / `libunwind.dll`. `llvm-nm` reports `no symbols` for both. Sizes 3,497,472 bytes each.
  Subsystems: GUI 0x2 (`dntools.exe`), CUI 0x3 (`dntools-cli.exe`). `build.ninja` shows `-flto=full` on
  compile/link lines and the `llvm-strip.exe -s` POST_BUILD commands.
- `llvm-readobj --coff-resources dntools.exe`: `ICON` ids 1/2/3 and `GROUP_ICON` id 1 present;
  `ExtractAssociatedIcon(dntools.exe)` yields the Dragon Nest gold "D" icon; running GUI:
  `GetClassLongPtr(hwnd, GCLP_HICON/GCLP_HICONSM)` both non-zero. `dntools-cli.exe help` prints the command list;
  static/LTO GUI opens 32 PAKs and the DNT grid (`post_icon_1.png`).
- Resize fix (`lib/ImWindow/Externals/EasyWindow/EasyWindowWin32.cpp`): synthetic drag of the left border from
  x=300 to x=1200 on a 1000 px window: before the fix the window followed the cursor once Windows' minimum
  track width (~136 px) was hit (rect slid to 1201..1337); after the fix the window stops at 480 px wide with the
  right edge anchored (steps 1..17 shrink 969 -> 489, steps 18..30 stay at `820..1300`, w=480, cursor
  841..1201; `drag_left_test2.ps1`), and `HTLEFT` is returned for the outer 0..6 px.

## 23. No-flicker live resize (composition swap chain + DirectComposition) (2026-12-28)

Research: `bigfatbrowncat/noflicker_directx_window` (README + `main.cpp`, `D3DContextBase.cpp`, `D3DContext_DX11.cpp`,
`DCompContext.cpp`) and [issue #1](https://github.com/bigfatbrowncat/noflicker_directx_window/issues/1). The reference
solution uses `CreateSwapChainForComposition` + a DirectComposition visual on a `WS_EX_NOREDIRECTIONBITMAP` window and
resizes/draws/presents inside `WM_NCCALCSIZE` (`Present(0, DXGI_PRESENT_RESTART)` + `Present(1, DXGI_PRESENT_DO_NOT_SEQUENCE)`,
Intel iGPU `WaitForVBlank` workaround). Issue #1 reports that `DwmFlush()`, `DCompositionWaitForCompositorClock()`,
`IDXGIOutput::WaitForVBlank()` alone or disabling vsync didn't reliably remove the flicker for everyone and that UWP
resize synchronization (`GetResizeDCompositionSynchronizationObject` + `SynchronizedCommit`) isn't applicable to D3D
swap chains; a fork/clone directly using `Commit()` on the swap chain visual also had no effect. Implemented the
reference technique in the local `lib/ImWindow` (patch 5, see `IMWINDOW_BUILD.md` / `IMWINDOW_GUIDE.md` §8.1):
- `EasyWindow` gains `E_FLAG_NO_REDIRECTION_BITMAP` (adds `WS_EX_NOREDIRECTIONBITMAP` in `CreateWindowEx`; verified
  `SetWindowLongPtr(GWL_EXSTYLE, ex | 0x200000)` at runtime leaves the style at `0x110` = ignored) and an
  `OnNcCalcSize` callback fired from `WM_NCCALCSIZE` before returning 0 (after the maximized border inset).
- `ImwPlatformWindowEasyWindow::OnBeforeClientSize` → `ImwPlatformWindowDX11::OnBeforeClientSize` (guarded against
  in-frame `WithinFrameScope` / `IsContextSet`) → `ResizeSwapChain` → `ImwPlatformWindow::RepaintNowAtSize(w,h)`
  (synchronous `Paint` + `PostPaint` + `Render` with a `GetSize()` override for the uncommitted size).
- `ImwWindowManager::Paint` skips the duplicate frame (`m_bPaintedSynchronously`), `WasResizedSynchronously()` lets
  `app::runApp` skip `Sleep(16)` during live resize.
- `ImwPlatformWindowDX11` uses `CreateSwapChainForComposition` (`BufferCount=2`, `FLIP_SEQUENTIAL`,
  `DXGI_FORMAT_B8G8R8A8_UNORM`, `DXGI_ALPHA_MODE_IGNORE`) + `DCompositionCreateDevice(NULL, IID_IDCompositionDevice)`
  target/visual for non-drag-preview windows; drag preview keeps the legacy 1-buffer BitBlt chain; `dcomp` linked.
- `ImwWindowManagerDX11`: `CreateDXGIFactory1(IDXGIFactory2)`, `D3D11_CREATE_DEVICE_BGRA_SUPPORT`, Intel adapter output
  lookup + `SyncIntelOutput()` (`WaitForVBlank`) before the resize present.

Verification:
- Build: `cmake --build build-release` succeeds for both `dntools.exe` and `dntools-cli.exe` (3,500,544 bytes each).
  `llvm-objdump -p build-release/dntools.exe` imports: `D3DCOMPILER_47.dll`, `ole32.dll`, `KERNEL32.dll`, `USER32.dll`,
  `SHELL32.dll`, `dxgi.dll`, `d3d11.dll`, `dcomp.dll`, `api-ms-win-crt-*` (still no libc++/libunwind DLLs).
- Window path: main window `GetWindowLongPtr(GWL_EXSTYLE)` = `0x200110` (`WS_EX_NOREDIRECTIONBITMAP` set at creation);
  hidden drag preview = `0x80010` (legacy path). DComp creation steps all returned `S_OK` (factory QI, composition swap
  chain, `DCompositionCreateDevice`, `CreateTargetForHwnd`, `CreateVisual`, `SetRoot`, `SetContent`, `Commit`).
  Empty GUI and `Resource09.pak` + `resource\ext\npctable.dnt` render correctly through DComp
  (`dntool_dcomp_start.png`, `flicker_static.png`).
- Bottom-right live resize (simulated `WM_NCLBUTTONDOWN HTRIGHT/HTBOTTOMRIGHT` + cursor moves + `WM_MOUSEMOVE` +
  `WM_LBUTTONUP`): 15 steps 1000x700 → 1300x925, per-step `SendMessage` 10/16–18 ms (vblank-paced), window matches
  cursor, content re-laid out (`dntool_resize_after.png`).
- Left-edge live resize (the reported repro: outermost left edge dragged right then back, right edge anchored):
  window 1500x850 at (120,100), `HTLEFT`, 30 steps right (122..362 px) then 30 back; total 60 steps completed, width
  1500→1250→1500, timing 0–44 ms per step (mostly 9–19 ms, vblank wait + loop phase). Desktop recording via
  `J:\ffmpeg\bin\ffmpeg.exe -f gdigrab -framerate 60 -offset_x 80 -offset_y 80 -video_size 1700x940 -i desktop`
  (`J:\Temp\opencode\flicker_rec.mp4`, `flick_sheet.png`): pixel analysis of frames 20–120 found window left x
  moving smoothly 40 → 274 → 42 px, width following the left edge smoothly (1500 → 1266 → ~1500) with no
  black-title pixels and no width jumps/seams
  (the earlier recording was blocked by the user and redone with DNTool foregrounded).
- Maximize / restore / close (external `ShowWindow(SW_MAXIMIZE)`/`SW_RESTORE`): maximized `zipped=True`,
  win `-8,-8,1928,1058`, client `1920x1050`, `ex=0x200110`; restored `zipped=False`, win `234,234,1834,1134`,
  client `1600x900`; content rendered correctly maximized (`dntool_dcomp_max.png`); `WM_CLOSE` → exit code 0, state
  file saved.
- Persistence tests rebuilt with `-ldcomp` in `J:\Temp\opencode\persist_build\`: `persist_test.exe` 250 checks / 0
  failed; `persist_test_imw.exe` (real `ImwWindowManagerDX11` composition windows) 382 checks / 0 failed.
- Artifacts: `J:\Temp\opencode\dntool_dcomp_start.png`, `dntool_resize_after.png`, `dntool_leftresize_after.png`,
  `dntool_dcomp_max.png`, `flicker_static.png`, `flicker_rec.mp4`, `flick_sheet.png`, `dntool_state_maxtest.json`,
  `dntool_state_flicker_test.json`.

## 24. Precise `Sleep` wrap + DComp single-present / grow-only-buffer refinement (2026-12-28)

Follow-up after the RTSS/MSI Afterburner OSD showed 261 FPS / 17.1 ms after a left-edge resize and the user pointed
to compose-rust #164 / PR #1176 / apkipa DCompSync gist. Root causes found by reading compose-rust #164/#157/#1175 and
by recording `dntools.exe` with the OSD visible:
- The old double-present resize path (`Present(0,RESTART)` + `Present(1,DO_NOT_SEQUENCE)`) made the OSD count 200+
  FPS/weird frametimes and still exposed black strips on the opposite edge when shrinking from the left edge, because
  a smaller clip presented inside the old larger `WS_EX_NOREDIRECTIONBITMAP` window leaves an uncovered transparent
  area (also documented in compose-rust #164 and #1175).
- compose-rust #164 design applied: composition swap chain (2 buffers, flip-sequential, BGRA, `DXGI_SCALING_STRETCH`
  — required by `CreateSwapChainForComposition`; `DXGI_SCALING_NONE` fails with the swap-chain error dialog), single
  `Present(0,0)` then `visual->SetClip(0,0,w,h)` + `Commit()` + `WaitForCommitCompletion()` +
  `DCompositionWaitForCompositorClock(0,NULL,17)` (dynamic from `dcomp.dll`; pre-Win11 dynamic
  `dwmapi.dll!DwmFlush` fallback; no `dwmapi.dll` import). The apkipa gist's `SynchronizedCommit`/XAML Islands
  approach was not used (requires XAML Islands/manifest and undocumented user32 ordinals).
- Grow-only buffer + deferred shrink: `ResizeSwapChain` never shrinks the composition buffer; the visual clip follows
  the logical `DisplaySize`. `OnBeforeClientSize` grows in `WM_NCCALCSIZE` (present before the window grows; old
  smaller window clips the larger visual) but defers shrink/mixed resizes (`m_bPendingDeferredResize`) to `WM_SIZE` →
  `OnClientSize`, which calls `RepaintNowAtSize` after the window rect shrank; the old larger buffer covers the window
  in between so no transparent strip can appear. In-frame maximize keeps the guarded fallback path.
- Precise sleep: `src/ui/precise_sleep.{hpp,cpp}` from blat-blatnik/Snippets `precise_sleep.c` (high-resolution
  waitable timer path only; legacy `else` Sleep-slice fallback removed as requested, target Win10 1803+/22H2+).
  v1 of this change used CMake `-Wl,--wrap=Sleep -Wl,--wrap=__imp_Sleep`; the follow-up (§25) replaced every project
  `Sleep` call directly with `dntui::precise_sleep` and removed the wrap flags. `winmm` stays linked for
  `timeGetDevCaps`/`timeBeginPeriod`.

Verification (all on the rebuilt `build-release\dntools.exe`, real mouse drag via `mouse_event`, MSI
Afterburner/RTSS OSD visible in the captured desktop):
- Precise sleep standalone (`sleeptest.cpp` + `precise_sleep.cpp` with `-lwinmm -Wl,--wrap=Sleep -Wl,--wrap=__imp_Sleep`):
  `Sleep(1)` = 1.031, 1.000, 1.000, 1.000, 1.000 ms; `Sleep(16)` = 16.000 ms (default un-wrapped `Sleep(1)` is
  ~15 ms). CMake build uses the wrap flags on both `dntools`/`dntools_cli` (`build.ninja` LINK_FLAGS confirmed).
- Startup/imports: `llvm-readobj --coff-imports dntools.exe`: `WINMM.dll` present; `dcomp.dll` imports only
  `DCompositionCreateDevice` (`DwmFlush` is dynamic, no `dwmapi.dll` import). Size 3,502,592 bytes each.
- Left-edge real drag with OSD, DNTool window 1500x850 at (120,100), `Resource09.pak` + `npctable.dnt`,
  80px right then back (`flicker_rec4.mp4` 60 fps gdigrab): frame analysis of 180 frames found **0** right-edge
  black-gap frames (columns 1525–1538 stayed at background luminance 27 during every frame; earlier
  `flicker_rec3.mp4` with the per-step shrink had black right-edge columns for 10 frames during the shrink, and the
  original double-present `flicker_rec.mp4` also had occasional 1–2 frame gaps). Window content/edge positions tracked
  smoothly (xL 40→~123→45, xR constant 1539). `flicker4_after.png`: OSD shows **55 FPS / 17.1 ms** after drag;
  `osd_sheet4.png` sampled at 12 fps through the drag shows **51–55 FPS** for every frame, never 200+.
- `persist_test_imw` rebuilt with `-ldcomp -ldwmapi` against the current `libImWindow.a`: 382 checks / 0 failed
  (core 250/0 unchanged). Final `dntools.exe` smoke: main window `ex=0x200110`, `ShowWindow(SW_MAXIMIZE)` →
  `IsZoomed=true`, restore → `false`, `WM_CLOSE` → exit code 0, state file written (1,530 bytes), `dntools-cli help x`
  OK. Artifacts: `J:\Temp\opencode\flicker_rec4.mp4`, `osd_sheet4.png`, `flicker4_after.png`,
  `sleeptest.cpp`, `sleeptest.exe`.

## 25. Direct `precise_sleep` replacement, dynamic monitor-refresh pacing, idle power saver (2026-12-28)

Follow-up requested: replace every project `Sleep` with the precise sleep, drop the hardcoded 16 ms (60 FPS) in
favour of the refresh rate of the monitor the window is on (moving to another monitor updates it), and enable ImGui
power saving.
- **Precise sleep direct calls:** `src/ui/precise_sleep.{hpp,cpp}` now exports only
  `dntui::precise_sleep(seconds)` (thread-local high-resolution waitable timer per thread, `timeGetDevCaps` /
  `timeBeginPeriod` / `QueryPerformanceFrequency` initialized once, no legacy Sleep fallback). CMake no longer passes
  `-Wl,--wrap=Sleep`/`--wrap=__imp_Sleep` and the `__wrap_*` exports were removed. All project `Sleep` call sites were
  replaced: `app.cpp` main loop, `platform_win32.cpp` clipboard retry `0.004 s`, `audio_player.cpp` waveOut waits
  `0.001 s`. Grep confirms no remaining `Sleep(` call in `src/` (only a comment in `precise_sleep.hpp`).
  Standalone `sleeptest2.cpp`: `dntui::precise_sleep(0.016)` = 16.017 / 16.000 / 16.000 / 16.000 / 16.000 ms.
- **Dynamic monitor refresh pacing:** `platform_win32.cpp` adds `window_monitor` (`MonitorFromWindow`),
  `window_refresh_rate_hz` (`GetMonitorInfoW` device name + `EnumDisplaySettingsW(ENUM_CURRENT_SETTINGS)`), and
  `wait_for_message_or_timeout` (`MsgWaitForMultipleObjectsEx(..., QS_INPUT, MWMO_INPUTAVAILABLE)`);
  `ImwPlatformWindow::GetWindowHandle()` (base NULL, EasyWindow override returns `EasyWindow::GetHandle()`).
  `runApp` uses a deadline-based loop (`nextFrame += period`), re-queries the monitor when `HMONITOR` changes and once
  per second, and calls `dntui::precise_sleep` for the remaining frame time. `moninfo.exe` on this machine:
  `\\.\DISPLAY2` rect 0,0–1920,1080 = **100 Hz primary**; `\\.\DISPLAY1` rect 1920,0–3840,1080 = **60 Hz**.
  Verified with `dntools.exe` + MSI Afterburner/RTSS OSD:
  - window at (100,100) on DISPLAY2 (100 Hz), continuous mouse input: OSD **96 FPS / 9.9 ms**
    (`J:\Temp\opencode\dyn_100hz.png` / `_osd.png`);
  - moved while running to (2000,100) on DISPLAY1 (60 Hz), continuous mouse input: OSD **58 FPS / 16.4 ms**
    (`dyn_60hz.png` / `_osd.png`).
- **Idle power saver:** local Dear ImGui 1.91.9 has no built-in `ImGuiConfigFlags_EnablePowerSavingMode` (PR #2749
  was not merged; `SkipRefresh` is experimental and explicitly discouraged by ocornut), so the equivalent app-level
  idling was implemented in `runApp`: input activity = hash of the main window's ImGuiIO mouse pos/buttons/wheel/keys/
  WantTextInput; `DntApp::wantsContinuousFrames()` = pack/repack job running or 3D mesh/ACT playing. After 1 s without
  input and no continuous work (or when minimized), target FPS drops to 5 and the loop blocks in
  `wait_for_message_or_timeout` on `QS_INPUT` (so WM_PAINT/timer noise cannot spin the loop; an earlier `QS_ALLINPUT`
  attempt spun at 95% CPU and was fixed). Mouse/keyboard input wakes the wait immediately and restores full monitor
  refresh pacing. Verified: idle `dyn_idle3.png` OSD **5 FPS / 201.1 ms** (after waiting >1 s), moving the mouse →
  `dyn_active3.png`/`dyn_100hz.png` resumes 96–100 FPS; 1 s grace and `WantTextInput`/hero animation keep 3D/ACT views at
  full rate (`wantsContinuousFrames`).
- **Left-edge drag regression check** with the dynamic loop (`flicker_rec6.mp4`, 240 frames, real mouse drag on
  `dntools.exe`): trajectory xL 40→123→47, right edge constant 1539; 239/240 frames clean, one transient right-edge
  dark frame at frame 123 (drag start) — consistent with the rare compose-rust #1175 1-frame race; earlier rec4 had 0.
- **Tests/smoke:** `persist_test_imw` rebuilt against current `libImWindow.a`: **382 / 0**; final `dntools.exe`
  smoke `ex=0x200110`, maximized `IsZoomed=true`, restored false, `WM_CLOSE` exit code 0, state saved; build targets
  `dntools.exe`/`dntools-cli.exe` rebuilt (imports: `WINMM.dll`, `dcomp.dll` only `DCompositionCreateDevice`, no
  `dwmapi.dll`). Test build commands updated: `audio_test.cpp` and `ui_smoke.bat` now include
  `src/ui/precise_sleep.cpp` and `-lwinmm`. Artifacts: `sleeptest2.cpp/.exe`, `moninfo.cpp/.exe`, `dyn_idle3.png`,
  `dyn_active3.png`, `dyn_100hz*.png`, `dyn_60hz*.png`, `flicker_rec6.mp4`.

## 26. Animation timeline independent of GUI FPS (2026-12-28)

Follow-up requested: animation and anything related to it must not depend on GUI FPS (5 FPS power saver, 60 Hz,
100 Hz, frame drops).
- **Playhead (`src/ui/app.{hpp,cpp}`):** `draw3DCanvas` no longer uses `ImGui::GetIO().DeltaTime` to advance
  `m_meshFrame`. It keeps a `std::chrono::steady_clock` timestamp (`m_viewerLastWallTime` / `m_viewerWallTimeValid`,
  reset in `clearViewer`), computes `wallDelta` from real elapsed time each frame, and advances
  `m_meshFrame += wallDelta * 60.0` while playing (wrap uses `fmod` + `m_meshFxSeek` + `m_audioSched->on_loop_wrap`).
  The ACT sound scheduler (`update_frame_position`) and FX timeline (`m_effectSystem.update/set_time`) receive the
  same wall-clock frame. Camera WASD/QE fly uses `wallDelta` clamped to 0.25 s instead of `io.DeltaTime`.
- **FX fade (`src/viewers/effect_system.{hpp,cpp}`):** signal-80 linear fade no longer decrements
  `fade_frames_left -= 1.0f` once per `evaluate()` call (which made fades last fewer seconds at 100 Hz and longer at
  30 Hz). `Instance` now stores `fade_stop_frame` (the stop signal's start frame) and `evaluate(frame)` computes
  `elapsed = frame - (fade_stop_frame - 1)`, `fade_frames_left = max(0, total - elapsed)`,
  `fade_mul = clamp01(left / total)` (first decrement still at the stop frame → `(T-1)/T`, matching the reference
  60 fps per-frame countdown at integer frame steps, but independent of evaluate call count / GUI FPS and deterministic
  on fresh seek). FX particle/EFF evaluation was already analytic in absolute timeline frames and
  `trigger_crossing(prev_frame, frame)` fires all crossed signals on large frame steps.
- **Verification:** `test\fx_test.cpp` rebuilt and run (no fixture changes): **262 checks / 0 failures**, including
  OverLine/ThorHammer exact reference runtime matches, sig79/80 fade/stop checks (`(T-1)/T` at stop, removed after
  `totalFrame`, fades out), signal crossing and DX11 render checks. `dntools.exe`/`dntools-cli.exe` rebuilt
  (`cmake --build build-release`). Source check: no `ImGui::GetIO().DeltaTime` use left in `draw3DCanvas` animation
  path (`grep DeltaTime src/ui/app.cpp` only camera/persist unrelated if any; playhead uses `wallDelta`).

## 27. Animation loop stuck-at-end fix + Loop checkbox (2026-12-28)

User report: "the animation looping is bugging — sometimes it's stuck on end frame and if I move anything
(mouse/keyboard) it plays". Cause found in the viewer toolbars: before `draw3DCanvas` advances the playhead,
the frame slider code ran `if (m_meshFrame > maxF) m_meshFrame = maxF;` (maxF = fc-1) on **every** frame, even
while playing. At monitor refresh rates where the real-time step per GUI frame is slightly under 1 timeline frame
(e.g. 100 Hz: 0.6 frame/frame; or 60 Hz with wall delta 16.4 ms = 0.984 frames), the frame advanced from fc-1 to
fc-1+0.98, was clamped back to fc-1 on the next toolbar pass, and never reached `fc` to wrap — playback stuck on the
end frame until a hitch/input made one step exceed the remaining fraction and wrap.
- Fix: slider clamp is now `if (!m_meshPlaying && m_meshFrame > maxF) m_meshFrame = maxF;` in both mesh viewer and
  ACT viewer; while playing the playhead is free to sit between fc-1 and fc and wraps via `fmod` (wall-clock step
  can be any size). Slider dragging still pauses and seeks within `0..fc-1`.
- **Loop checkbox:** `m_meshLoop` (default ON) added to both the mesh viewer Row 2 (after Play/Pause) and ACT viewer
  Row 1 (after Restart). Tooltip: "Loop animation/action at the end (off: stop at last frame)".
  - Loop ON: existing wrap (`m_meshFrame = fmod(frame, fc)`, FX seek, audio `on_loop_wrap`).
  - Loop OFF: on reaching `fc`, clamp to `fc-1`, set `m_meshPlaying = false`, pause audio (`ActAudioScheduler::pause`)
    and stop; FX/mesh remain at the last frame. Pressing Play at the end restarts from frame 0 (and `m_meshFxSeek`
    + audio start at 0); Restart still replays from frame 0.
  - **Loop ON while stopped at the end frame** (`loopToggled` from `ImGui::Checkbox` only): immediately restarts
    playback from frame 0 (`m_meshPlaying = true`, `m_viewerWallTimeValid = false`, FX seek, audio start at 0).
    Manual pause at the last frame with Loop already ON is not affected (stays paused).
- Rebuilt `build-release\dntools.exe` / `dntools-cli.exe`; `fx_test` 262/0 unchanged; docs updated.

## 28. EFF ice-wave ring rendered black (RenderDoc EID 100 diagnosis + fix, 2026-12-28)

Report: `dntools_2026.12.28_04.38.05_frame5691.rdc` EID 100 shows a black ring while its bound texture
`FX:jw_icewave_g_03.dds` is normal.
- **Capture evidence (2D Render Target 112, 1323x755):** EID 100 is the 2nd mesh-card draw of
  `jw_icewave_big_g_03.eff` (`JW_IceWave_G_03.skn`, 96 indices) with PS `uTex = FX:jw_icewave_g_03.dds` and blend
  `SrcAlpha + One [REV_SUBTRACT]` (raw EFF elem1 `blendOP=3 srcBlend=5 destBlend=2`). The layer itself subtracts
  `R/G` (color track `0,0,0 -> 0.573,0,0.055`) and is not what paints pure black.
- **Root cause:** the final black pixels are written by the sibling EFF elements (EID 94, 118, 142, ... =
  elem0 raw `blendOP=1 srcBlend=3 destBlend=5` -> `SrcColor + SrcAlpha [ADD]`) whose element color is
  `(0.725,0.725,0.725)` with alpha keys `0.002..0.005`. Our FX shader had `alpha_modulate` (`c.rgb *= c.a` when
  `src_blend == ONE` or `SRC_COLOR`); this made the source `~tex*0.725*0.003` (virtually zero), then hardware
  `SRC_COLOR` squared it to 0 and `dst * SRCALPHA (0.003)` also cleared the 0.2 gray background -> pure black ring.
  The game's mesh-card shaders (PS 102666 `sample * cb0[1]`; PS 102994 `diffuse = t0 * color`) do **not** multiply
  RGB by alpha; game capture cb0[1] values (e.g. rgb 0.998 with alpha 0.525) are not premultiplied.
- **Fix (`src/viewers/mesh_renderer.cpp`):** EFF mesh cards set `batch.alpha_modulate = false` (particles keep
  their existing behavior). With the game-accurate shader output, elem0 produces `(tex*0.725)^2 + dest*0.003`
  bright cyan additive while elem1 subtracts the ice tint, matching the game blend states.
- **Verification:** rebuilt `build-release\dntools.exe` / `dntools-cli.exe`; `test\fx_test.cpp` rebuilt and run:
  **262 checks / 0 failures** (render part: frame 250 non-bg 99,281 / diff 96,021, bump pass 232 frames, resize
  roundtrip diff 0, re-init diff 0). Docs updated.

## 29. Game shader integration (`dnshaders2.dat` SHD1) + EID 179 particle alpha fix (2026-12-28)

Request: use the game's actual compiled shaders from `dnshaders2.dat` instead of hand-written HLSL, mapping each FX/material through IDA RE.
- **Capture → SHD1 checksum mapping** (RenderDoc game capture `L:\New folder\here-frame13253.rdc` vs extracted SHD1 entries): `PS 102666` = `059_fs_flat.bin`, `VS 68750` = `118_vs_default.bin` (EID 100 ice-wave card), `PS 69973` = `086_fs_particle.bin`, `VS 69971` = `144_vs_particle.bin` (EID 179 particle sprite, texture `eye_zun_t_fire06_gray.dds`, color `(0.3098,0.1749,0.1749,0.015)`, blend `ONE + SRC_COLOR`); other names mapped: `fs_particle_bump`=87, `fs_flatuvscroll`=60, `fs_flatuvscrollturbulence`=61, `fs_diffuseuvscroll`=48, `_tiling`=49, `_tiling_rim`=50, `_rim`=51, `fs_decal`=25, `fs_decal_pointlight`=26, `vs_decal`=116, `vs_decal_pointlight`=117, `vs_particle_iterate`=150, `vs_particle_bump`=145, `vs_particle_bump_iterate`=147.
- **IDA RE:** `BGFXBridge::LoadCompiledShaderPack` (`0x140ba8950`) loads `DnShaders2.dat`; `sub_140BA9B10` maps SKN `*.fx` names to shader pairs (`Flat.fx` → `vs_default` + `fs_flat`, `FlatUVScroll.fx` → `fs_flatuvscroll`, `Particle.fx` → `vs_particle*` + `fs_particle`/`fs_particle_bump`, `DiffuseUVScroll*.fx` → `fs_diffuseuvscroll*`, `Decal.fx` → `vs_decal` + `fs_decal`); `CEtBillboardEffectEmitter::CreateEmitterBuffer` (`0x140bea3b0`) confirms the 44-byte game particle vertex layout.
- **Implementation (`src/viewers/mesh_renderer.{hpp,cpp}`, `effect_system.*`, `ui/app.cpp`):** `set_shader_pack_provider(ShaderPackProvider)` resolves `resource\sharedeffect\dnshaders2.dat` through `Workspace::readAssetBytes`; `load_game_shaders()` lazily parses the SHD1 pack and creates the client DXBC shaders. EFF mesh cards use game `vs_default` (identity matrices, CPU NDC projection, 2208-byte cbuffer, 32-byte POSITION/NORMAL/TEXCOORD0 layout) + game PS selected from `FxSubMesh::fx_name` (`fs_flat`, `fs_flatuvscroll`, `fs_diffuseuvscroll`, `fs_diffuseuvscrolltiling`). Particle quads use a separate `kGameSpriteVS` adapter (VS output fields in exact `fs_particle` input order: SV_Position, COLOR, TEXCOORD7, FOGFACTOR, TEXCOORD0, TEXCOORD1) + game `fs_particle`/`fs_particle_bump` with a 2048-byte PS cbuffer (`u_alphaRef4 = 1/255`). The original `kFxVS`/`kFxPS` built-in pair is untouched for decals / fallback variants, avoiding the D3D11 VS-out vs PS-in semantic-order signature mismatch that previously caused nondeterministic reads. Blends whose source factor ignores alpha (`ONE`/`SRC_COLOR`) upload a cached premultiplied-alpha DDS texture variant and premultiply vertex RGB so alpha-masked particles (EID 179) remain masked. Decals, `DiffuseEmissiveUVScroll`, rim/turbulence variants and missing-pack cases keep built-in HLSL.
- **Blend mapping verified:** PTC raw `src`/`dst` are zero-based D3D9 enums (`1=ONE`, `2=SRC_COLOR`, `4=SRC_ALPHA`, `5=INVSRC_ALPHA`, `6=DEST_ALPHA→ONE`); EFF raw are 1-based.
- **Verification:** rebuilt `dntools.exe` / `dntools-cli.exe` clean; `test\fx_test.cpp` (also gained the `shader_pack.cpp` link + `using_game_fx_shaders()` and immediate same-frame re-render checks) **268 checks / 0 failures**: game SHD1 shaders active, frame 20 non-bg 100,540 vs no-FX 2,289 (diff 99,124), frame 0 diff 3,543, frame 100 diff 58,584, frame 250 diff 94,356, resize roundtrip diff 0, immediate re-render diff 0, re-init diff 0, 0 blend-state failures. Docs updated.

## 30. Right-click Extract in Files panel (2026-12-28)

Request: add the missing Extract option on right-click in the PAK browser (selected file, folder, all files).
- **Implementation (`src/ui/app.{hpp,cpp}`, `src/ui/app_state.{hpp,cpp}`):** `Workspace::listPrefix(prefix)` uses the sorted lowercase-path index for O(log n + k) prefix enumeration. Files-panel context menus now offer **Extract file...** on file rows and filter results (Win32 `save_file_dialog`, writes bytes via `pak::writeFileBytes`), **Extract folder...** on directory rows (`open_folder_dialog`, recursively extracts effective entries under `<dest>\<PAK path>` preserving structure; `..` path components rejected), and **Extract all files...** on the summary line / blank tree. Extraction runs on the shared background `JobState` + `m_jobThread` worker (like pack/repack), reports progress/summary to the log (`Extract finished: N file(s), B bytes (ms)`), and `jobRunning()` blocks PAK changes while running.
- **Verification:** rebuilt `dntools.exe` / `dntools-cli.exe` clean; headless check on `Resource22.pak` + `Resource04.pak`: workspace 49,248 files, `listPrefix("resource\\particle\\")` → 29,119 entries with correct prefix, `listPrefix("")` → 49,248, extracted `resource\particle\0102.eff` (1,516 B) to the destination path and verified existence. Docs updated.

## 31. Files filter wildcards + tree-preserving search results (2026-12-28)

Request: search should accept `*.skn` and similar patterns, and results should keep the tree instead of a single flat combined list.
- **Wildcard search (`src/ui/app_state.cpp` `Workspace::search`):** queries containing `*` (any sequence, even across `\`) or `?` (single char) are matched as case-insensitive globs; a glob without `\` matches the basename (`*.skn` = every .skn), a glob with `\` matches the full path (`resource\char\*\*.skn`); `;`/`|` splits OR alternatives (`*.skn;*.msh`); plain text still does a case-insensitive full-path substring. `/` in patterns is normalized to `\`. UI limit raised to 50,000 matches.
- **Tree-preserving results (`src/ui/app.{hpp,cpp}`):** `updateFilterResults` builds `m_filterTree` from matching paths (dirs before files, sorted), and the Files panel renders a virtualized (`ImGuiListClipper`) collapsible directory tree (`> name` / `v name`, 14 px per depth, all dirs expanded initially, collapse state kept per folder path); file rows keep selection, tooltip and *Extract file...*, dir rows keep *Extract folder...*. No more flat combined list.
- **Verification:** rebuilt `dntools.exe` / `dntools-cli.exe` clean; headless search check on `Resource22.pak` + `Resource04.pak`: `*.skn` → 5,258 (0 non-.skn), `*.SKN;*.MSH` → 8,607 (0 bad), `resource\char\*\*.skn` → 333 (0 bad), `archer` → 1,025, limit 5 honored. Docs updated.

## 32. Files panel extension counts popup (2026-12-28)

Request: add a button/stats showing total counts per extension (`.skn`, `.act`, etc.); files without an extension print their name.
- **Implementation (`src/ui/app_state.{hpp,cpp}`, `src/ui/app.cpp`):** `Workspace::rebuildIndex` builds `m_extCounts` — a histogram over effective files keyed by lower-case `.ext` (last dot in basename, dot must not be the first character) or by the file name when there is no extension; sorted by count descending, then case-insensitive name. `Workspace::extensionCounts()` exposes it. Files panel summary row gets an **Extensions...** button opening a scrollable popup (`N files in M types`) listing `key  (count)`; clicking a row filters (`*.ext` or the plain name), right-click Extract-all still on the summary.
- **Verification:** rebuilt `dntools.exe` / `dntools-cli.exe` clean; headless check on `Resource22.pak` + `Resource04.pak`: 49,248 files in 27 types, sum of counts == 49,248, top: `.eff` 9,842, `.ptc` 7,730, `.lua` 6,128, `.xml` 5,879, `.skn` 5,258, `.dds` 5,181, `.msh` 3,349, `.ogg` 2,171, `.wav` 1,754, `.act` 851; 2 non-dot (extension-less) keys shown by name. Docs updated.

## 33. Eternity Engine UI File 0.3 (`.ui`) parser + viewer (2026-12-28)

Request: implement `.ui` files, fully understanding the format.
- **Format (reference: `J:\dn-src\Common\EtInterface\EtUIDialog*`, `EtUIControlProperty*`, `EtUITemplate*`, `EtUIType.h`, `EtUI.cpp`, verified against all 1,479 client `.ui` files):** binary `CStream` serialization, no struct padding, little-endian. 1024-byte header (`Eternity Engine UI File 0.3`, version 0x0102, template/control counts, old font count); `SUIDialogInfo` v0x0101–0x0106 (align hori/vert, `SUICoord` = 4 floats normalized to 1024×768 design canvas, D3DCOLOR, `dlgTextureName[260]`, `uiTextureName[260]`, 9-slice frames left/top/right/bottom, modal/sound/lockScaling flags); templates (v0x0101/0x0102: LP string name (u32 length incl. NUL), element count, `SUIElement` v0x0101–0x010b with `SUIColorEx` 6 UI states + current, UV rect, texture width/height/delay, font format/index/height/offsets/shadow, draw type/weight/alpha weights, `TemplateUVCoord`; `existTemplateTexture` → `UIT_<name>.dds`); controls (outer `SUIControlProperty` v0x0101–0x0113: type 0..21 (Static..ListBoxEx), id/hotkey/templateIndex/default/coord/name[32]/customId/tooltip/initState + type-specific union block with its own version). Text strings are `uistring.xml` category 1 message ids (`UiStringLookup`).
- **Newer shipped-client versions discovered (beyond reference headers):** Button property 0x0108 = `szSoundFileName[128]` + bAutoTooltip (158 B total vs 0x0107's 62 B); RadioButton 0x0109 = `szSoundFileName[64]` + move offsets + variable width length + autoTooltip (105 B total); ListBox 0x0103 = v0x0102 + trailing bool; ListBoxEx 0x0103 = v0x0102 + trailing bool, 0x0104 = v0x0102 + 5 trailing bytes (observed 5 independent flags, first two vary); ProgressBar 0x0102 = v0x0101 + trailing bool (always 0 in corpus). All sizes validated because every file parses to exact EOF. Control outer versions actually present: 0x0111 (412), 0x0112 (30920); property histogram: 0x0101 553, 0x0102 1462, 0x0103 420, 0x0104 56, 0x0105 11, 0x0107 2452, 0x0108 7445, 0x0109 18933.
- **Parser/formatter (`src/viewers/ui_layout.{hpp,cpp}`, in `DNTOOLS_SOURCES`):** strict bounds-checked `parse_ui(span)` → `UiParseResult{optional<UiDocument>, error}` (`UiDialogInfo`, `UiTemplate`/`UiElement`, `UiControlProperty`/flattened `UiProperty` union), rejects bad magic/header version/invalid counts/unsupported versions/truncated fields/trailing bytes; enum name/colour/coord formatters, `ui_string_index`/`ui_resolve_text`, `ui_template_for` (clamping like `CEtUIDialog::GetTemplate`), `build_ui_text` full structure dump.
- **Viewer (`src/ui/app.{hpp,cpp}`, `ViewerKind::Ui`, `openUi`/`drawUiViewer`/`getUiTexture`/`releaseUiTextures`):** toolbar **Preview** / **Structure** radio tabs + **Hidden** / **Outlines** toggles, summary (`templates | controls | dialog px | align`). Preview renders design-space bounding box on an ImGui draw list at fit scale: dialog background `dlgTextureName` with 9-slice frame (UV slices from texture size, destination slices from frame pixels) or flat `dialog.color`; controls in order skipping `initState=1` unless Hidden, disabled state colors for `initState=2`; template element sprites (`UIT_<template>.dds` + `TemplateUVCoord` when `existTemplateTexture`, else dialog UI atlas + `UVCoord`), Static 9-slice frames, Button/RadioButton variable-width 3-slice, TextureControl `szTextureFileName` base image, CheckBox/RadioButton align-based button/text rects and icon element, text from uistring with font format (center/right/vcenter/bottom/wordbreak), font color/shadow, per-element font offsets; textures decoded from DDS through `Workspace::findAsset` (folder of the `.ui` preferred) and cached as DX11 SRVs. Structure tab draws `build_ui_text` in `TextView` (incl. resolved uistring text). `Ui` added to Binary-view viewers; parse failures fall back to TextView error.
- **Tests (`test/ui_layout_test.cpp` → `test/ui_layout_test.exe`):** **7,881 checks / 0 failures** over all 32 client PAKs: 1,479 `.ui` files parse exact-EOF (12,185 templates, 33,859 elements, 31,332 controls, 9,086 template textures; header 0x0102 / dialog 0x0106 / template 0x0102 / element 0x010B); exact type counts (Static 20,752, Button 6,570, TextureControl 1,128, RadioButton 903, TextBox 579, CheckBox 336, ProgressBar 269, ComboBox 254, ListBoxEx 160, ImeEditBox 91, EditBox 70, Custom 66, Animation 60, TreeControl 26, Slider 20, MovieControl 13, ListBox 11, HtmlTextBox 11, LineImeEditBox 11, QuestTreeControl 2); exact property version histogram; sample assertions for `simplemenutooltipdlg.ui` (dialog/texture/frame/template/TextBox fields), `battledlg.ui` radio 0x109 (sound[64] = `UI_AI Mode_HeroWindow_01_Pop.ogg`, offsets), `event_daymissiondlg.ui` button 0x108 (sound[128] = `SE_UI_GoblinPass_Window_Open.ogg`), `activitytasklist.ui` ListBoxEx 0x104 flags/frames, `activitytaskitem.ui` ProgressBar 0x102, `jobreselectdlg.ui` ListBox 0x0103; `resource\uistring\uistring.xml` (252,360 messages) resolves all 6,282 positive string ids; synthetic bad magic/version/count/trailing/truncated inputs rejected (plus every prefix of the sample).
- **GUI smoke:** built `dntools.exe`/`dntools-cli.exe` clean; `--gui L:\DragonNest --file resource\ui\battlefield\battledlg.ui` shows the two large Battlefield Mode card templates + labels + Close button (`J:\Temp\opencode\ui_gui_battledlg.png`, 279 MB WS); `--file resource\ui\common\simplemenutooltipdlg.ui` shows the 9-slice ToolTipMenuBase frame (`J:\Temp\opencode\ui_gui_tooltip.png`). Docs updated.

## 34. Optional Tracy profiler integration (default OFF) (2026-12-28)

Request: add https://github.com/wolfpld/tracy, build and test it, but keep it disabled by default afterward.
- **Vendored source:** shallow clone of Tracy **v0.15.1** into `lib/tracy/` (nested `.git` removed; 612 files; client/server/capture/csvexport source; no source patches).
- **CMake (`CMakeLists.txt`):** `option(DNTOOLS_ENABLE_TRACY "Enable Tracy profiler instrumentation (TracyClient)" OFF)` — default **OFF**. When OFF no Tracy target is added, no Tracy include/link is used and the app sources do not define `DNTOOLS_ENABLE_TRACY`; `src/ui/tracy_profiler.hpp` compiles all macros to no-ops. When ON: `TRACY_ENABLE=ON`, `TRACY_STATIC=ON`, `TRACY_ON_DEMAND=ON`, `TRACY_NO_FRAME_IMAGE=ON`, `add_subdirectory(lib/tracy)`, both app targets get `DNTOOLS_ENABLE_TRACY=1` and link `Tracy::TracyClient` (transitively ws2_32/secur32/dbghelp).
- **Instrumentation (`src/ui/tracy_profiler.hpp` + call sites):** wrapper macros `DNTOOLS_TRACY_ZONE`/`_N`/`_C`, `DNTOOLS_TRACY_FRAME`, `DNTOOLS_TRACY_MESSAGE`, `DNTOOLS_TRACY_SET_THREAD_NAME`, `DNTOOLS_TRACY_PLOT`; frame marks in `runApp` loop right after `mgr.Run(false)`/`mgr.Run(true)`; zones `App.loadPaks`, `App.selectFile`, `UI.drawViewerPanel`, `UI.drawFilesPanel`, `UI.drawDntCanvas`, `UI.drawUiViewer`, `UI.drawMeshViewer`, `UI.drawActViewer`, `UI.draw3DCanvas`, `MeshRenderer.render`, `EffectSystem.evaluate`; main thread named `Main Thread` + `DNTool GUI started` message.
- **Build verification — default OFF:** `build-release` reconfigured with `-DDNTOOLS_ENABLE_TRACY=OFF` (cache `DNTOOLS_ENABLE_TRACY:BOOL=OFF`) and rebuilt (no Tracy targets built; `build-release/lib` contains only `ImWindow`/`libdeflate`); `dntools.exe`/`dntools-cli.exe` 3,723,264 B, imports only previous Windows system DLLs (no WS2_32/Secur32/dbghelp/ADVAPI32 from Tracy).
- **Build verification — ON (`-B build-tracy -DDNTOOLS_ENABLE_TRACY=ON`):** configured and built 144 steps incl. `lib/tracy/libTracyClient.a` (`CMakeCache`: `DNTOOLS_ENABLE_TRACY:BOOL=ON`, `TRACY_ENABLE:BOOL=ON`); `build-tracy/dntools.exe` 3,848,704 B; imports include `WS2_32`, `Secur32`, `dbghelp`, `ADVAPI32`.
- **Capture test:** built Tracy's `tracy-capture` and `tracy-csvexport` from `lib/tracy/{capture,csvexport}` with clang MinGW (CPM fetched capstone/zstd/ppqsort/json; flags `-DNO_ISA_EXTENSIONS=ON -DNO_LTO=ON -DCMAKE_CXX_FLAGS="-include atomic" -DCMAKE_CXX_STANDARD_LIBRARIES="-lws2_32 -lsecur32 -ldbghelp"`; the `-include atomic`/libs work around MinGW/libc++ include/link gaps in capture/csvexport only). `tracy-capture -o dntool_tracy.tracy -f -s 5` while `build-tracy\dntools.exe --gui L:\DragonNest --file resource\ui\battlefield\battledlg.ui`: `Frames: 94`, `Time span: 5.08 s`, `Zones: 273`, trace 51.09 KB; `tracy-csvexport` rows include `App.selectFile` (1), `UI.drawViewerPanel` (91), `UI.drawFilesPanel` (90), `UI.drawUiViewer` (91). Second capture on `resource\char\player\archer\archer.msh`: `Frames: 307`, `Zones: 1,520`, trace 87.49 KB; CSV rows `UI.draw3DCanvas` 304, `UI.drawMeshViewer` 304, `UI.drawViewerPanel` 304, `MeshRenderer.render` 304 (mean 22.4 µs), `App.selectFile` 1, `UI.drawFilesPanel` 303.
- **Afterward:** temporary `build-tracy/` removed; `build-release` remains the default **OFF** build; `lib/tracy/` vendored for opt-in `-DDNTOOLS_ENABLE_TRACY=ON`; temp capture/csvexport builds and traces kept/cleaned in `J:\Temp\opencode`. Docs updated.

## 35. PDB symbol files on build (2026-12-28)

Request: add PDB on build.
- **Implementation (`CMakeLists.txt`):** new option `DNTOOLS_BUILD_PDB` default **ON**. When ON: app targets (`dntools`, `dntools_cli`) and the linked vendored static libraries (`ImWindow`, `imgui`, `libdeflate_static`) compile with `-g -gcodeview` (Clang MinGW emits CodeView into COFF objects) and link with `-Wl,--pdb=${CMAKE_CURRENT_BINARY_DIR}/dntools.pdb` / `dntools-cli.pdb`. Works with existing `-O3 -DNDEBUG -flto=full`, static link flags and the post-build `llvm-strip -s`. Set `-DDNTOOLS_BUILD_PDB=OFF` to skip PDB/debug info.
- **Verification:** default `build-release` configured/rebuilt with `DNTOOLS_BUILD_PDB:BOOL=ON` (and `DNTOOLS_ENABLE_TRACY:BOOL=OFF`): `build-release/dntools-cli.pdb`/`dntools.pdb` = 21,770,240 B; `llvm-pdbutil` shows CodeView modules/publics/procedures incl. `app::DntApp::loadPaks`, and `-files` includes `app.cpp`, `mesh_renderer.cpp`, `ui_layout.cpp`, `imgui.cpp`, `ImwWindowManager.cpp`, `deflate_compress.c`. Both exes retain the RSDS record (`dntools.exe` offset 3,655,708 → `J:/dntool/build-release/dntools.pdb`). Also verified with `-DDNTOOLS_ENABLE_TRACY=ON` (`build-tracy/dntools.exe` 3,848,704 B + `dntools.pdb` 19,664,896 B before lib CodeView). Probe test confirmed `-g -gcodeview` + ld.lld `--pdb` + `llvm-strip -s` keeps the Debug Directory/RSDS in the PE. `-DDNTOOLS_BUILD_PDB=OFF` produces no `--pdb`/`gcodeview` flags in `build.ninja`. Temp `build-tracy/` removed after verification; docs updated.

## 36. `build-profile.bat` / LTO+PDB DWARF crash fix (2026-12-28)

Request: `build-profile.bat` failed to link with `LLVM ERROR: cannot debug circular reference to unnamed type` in the X86 AsmPrinter during `ld.lld` LTO backend on `ImGui::ErrorCheckNewFrameSanityChecks` lambda.
- **Root cause:** `build-profile.bat` passed `-DCMAKE_CXX_FLAGS="-g -fno-omit-frame-pointer"`/`-DCMAKE_C_FLAGS=...` globally. On the MinGW target clang's plain `-g` emits **DWARF v4** (`-dwarf-version=4`), so vendored ImGui/ImWindow/libdeflate objects carried DWARF while app objects carried `-g -gcodeview` CodeView (and ld.lld was writing a PDB). Mixing DWARF + CodeView through `-flto=full` + `--pdb` crashed LLVM's CodeView debug emitter.
- **Fix:** (1) `CMakeLists.txt` now applies `-g -gcodeview` to `ImWindow`, `imgui`, `libdeflate_static` as well as `dntools`/`dntools_cli` when `DNTOOLS_BUILD_PDB=ON` (static libraries' functions/source files now appear in the PDB; no DWARF mixed in). (2) `build-profile.bat` no longer passes `-g`; it passes only `-DCMAKE_CXX_FLAGS="-fno-omit-frame-pointer" -DCMAKE_C_FLAGS="-fno-omit-frame-pointer" -DDNTOOLS_ENABLE_TRACY=ON -DDNTOOLS_BUILD_PDB=ON` (CMake adds CodeView). `BUILD.md`/`AGENTS.md` warn not to pass plain `-g` with PDB builds on MinGW.
- **Verification:** `build-profile.bat` commands run directly: configure + build 144 steps clean with Tracy + PDB; `build-profile/dntools.exe` / `dntools-cli.exe` 3,835,904 B each; `dntools.pdb` / `dntools-cli.pdb` 21,987,328 B each; `llvm-pdbutil dump -summary` → 5,368 blocks / 161 streams, `Has Debug Info/Publics/Types: true`; `-symbols` includes `S_LPROC32 app::DntApp::loadPaks` and `app::DntApp::drawUiViewer::<lambda0>::operator()`; `-files` includes `J:\dntool\lib\ImWindow\ImWindow\ImwWindowManager.cpp`, `lib\ImWindow\Externals\imgui\imgui.cpp`, `lib\libdeflate\lib\deflate_compress.c`, `src\ui\app.cpp`, `src\viewers\mesh_renderer.cpp`. Note: at verification time `build-release/dntools.exe` was locked by `AMDProfilerService.exe` (AMD uProf), so `build-release` relink could not complete; close AMD uProf/ProfilerService and rebuild `build-release` to refresh its exe+PDB. `build-profile` build is complete and usable. Docs updated.

## 37. PAK loading / workspace index optimization (2026-12-28)

Request: optimize loading PAKs. Benchmark (`J:\Temp\opencode\bench_load.cpp`, compiling the release `Workspace` + `PakFile` sources; `L:\DragonNest` 32 PAKs / 313,751 raw records / 313,445 effective paths):
- **Before:** `PakFile::open x32` 54.1-57.4 ms; `Workspace::openPakFolder` **938.9 / 934.4 / 941.5 ms** (3 runs). Stage profile of `rebuildIndex` (~886 ms): effective entries + `unordered_map<string, EntryRef>` 140.8 ms, copy keys to `m_paths` 43.7 ms, `sort(m_paths)` 61.3 ms, `sort(m_byBase)` with `baseOfPath`+`ciCmp` **418.7 ms**, `sort(m_byLowerPath)` 54.7 ms, DNT map 32.5 ms, `buildTree` 122.5 ms (per-file map lookup + per-dir file sorts), extension histogram 29.8 ms.
- **Changes (`src/ui/app_state.{hpp,cpp}`):**
  - `openPaks` opens PAKs in parallel (up to 8 threads; results assembled in input order, first input-order error preserved; bounded temporary index buffers). Single PAK still opens inline.
  - Removed `m_entries` (`unordered_map<string, EntryRef>`, a second owned copy of every path). Effective entries are collected as `RawEntry{path, EntryRef}`, sorted once by path, and deduped with greatest `(pak, entry)` winning into `m_paths` + parallel `m_refs` (`EntryRef`); tombstones still skipped, normalization/last-PAK-wins unchanged. `find` binary-searches `m_paths`; all lookups use `m_refs` directly.
  - Lowercased all paths once into a contiguous blob (uninitialized allocation), sorted `m_byLowerPath` using `std::string_view::compare` over that blob (tie by path index), and replaced sorted `m_byBase` with an open-addressed basename hash table (`m_baseHead` + `m_baseNext`): walking `m_byLowerPath` backwards and prepending gives each bucket chain in the exact old `(lowercase basename, lowercase full path, index)` order; `findAsset`/`findFile` scan the bucket chain. `m_byBase` 1.25 MB → `m_baseHead` (~2.1 MB at 524,288 slots) + `m_baseNext` 1.25 MB; the 313k duplicate path strings and map nodes of `m_entries` are gone.
  - Extension histogram filled while building the lowercased blob using a small open-addressed ``ExtSlot`` table keyed by string_view slices (original-case name for extension-less files preserved), no per-file temporary strings.
  - `isExtDntPath` allocation-free (direct case-insensitive scan, `m_dntByBase` built from `m_refs`); `buildTree` takes `m_paths`/`m_refs` directly, skips per-directory file sorts (files arrive sorted by name within each directory) while keeping directory sorts; `PakFile::effectiveEntryIndices`/`uniqueFileCount` use flat open-addressed `uint32` hash tables instead of `unordered_set<string_view>` nodes.
- **After:** `PakFile::open x32` unchanged ~54-58 ms; `Workspace::openPakFolder` **227.5 / 215.1 / 218.8 ms** (3 runs; ~4.3x faster, ~219 ms). Earlier intermediate stages: 630 ms after raw dedup + radix attempts (radix on lowercased full paths was cache-unfriendly at ~180 ms/sort and was replaced by `string_view::compare`), 300 ms after parallel open, 272 ms after effective-entry flat hash + fused histogram, 218 ms after basename hash chains.
- **Exactness check:** compiled the pre-change `Workspace` (copy of `src/ui/app_state.cpp` before edits) and the new one into separate `compare_old.exe`/`compare_new.exe` (`J:\Temp\opencode\compare_ws.cpp`). Each dumps: loaded counts, PAK names/paths, all extension counts, FNV-1a hash of the full directory tree (dirs+files+refs+sizes), hash of all 313,445 paths+refs from `search("*", 1,000,000)`, sampled `find`/`findIgnoreCase`/`findFile` (every 97th path with uppercased case-insensitive query), sampled `findAsset` + `listDirectory` (every 1000th path), fixed `findFile`/`findAsset`/leading-slash/forward-slash queries, `listPrefix` hashes for `resource\ui`, `resource\ext`, empty, `resource\char\player`, and `familyProvider` byte hashes for `npc`/`map`/`enchant`/`item`. Output files are **byte-identical**: SHA-256 `C91FE257F0641C60B0019FE4F1F86B6F4C7339F70930031E200726A947F31383` for both.
- **Build/tests:** `cmake --build build-release` clean (`dntools.exe` + `dntools-cli.exe`, LTO, PDB); rebuilt `test\pak_core_test.exe` (with `src\pak\shader_pack.cpp`, command updated in `BUILD.md`) and ran default: **5,269 checks / 0 failures, 44,348 ms**; `test\ui_syntax_check.bat`: **ALL OK**. Docs updated (`AGENTS.md`, `BUILD.md`, `README.md`, `research/IMWINDOW_GUIDE.md`, `research/README.md`).

## 38. EtWorld map/grid viewer (2026-12-29)

Request: add an EtWorld viewer following the proposed plan (parser + structure inspector + 3D territory/prop preview + optional water/overlays), implemented with parallel research agents (terrain/grid format, prop/event/water/trigger formats, client-PAK corpus inventory).

- **Corpus facts (32 client PAKs, effective last-wins view):** one world root `mapdata` with `mapdata\infomation` (36 B, `"Eternity World Infomation File"` + version 100); **1,069 `gridinfo.ini`** under `mapdata\grid\` (1,068 top-level grids + nested `2-2a\27_gwang2`), all 1×1 sector grids with sector `0_0`; 49,941 effective `mapdata\` paths; ~371,673 prop placements; 62,102 event areas; 412 enabled water planes + 74 rivers; 2 non-empty decals; textures under `mapdata\resource\tile\...`, prop SKN/MSH/ACT/ANI/DDS under `mapdata\resource\prop\...` (39 category folders).
- **Format findings / traps handled:** world header 36 B; `GridInfo.ini` 84 B (one `89_bossa` is 88 B, trailing bytes ignored); `Height.ini` float heightMultiply + int32 count + int16 heights + optional int16 collisions; terrain vertex counts `1 + gridWidth*100/tileSize`, blocks = `ceil(tilesX/50)*ceil(tilesY/50)`; `AlphaTable.ini` packed DWORD weights map A,R,G,B -> layers 0..3; `TexTable.ini` per-block types + up to 4 layer strings + distances + optional rotation section; `PropInfo.ini` legacy v0 (struct 616 B, no magic) and `PROP` v1/v2/v3 (struct 636/640/644 B; 1024-B custom block + vec2/vec3/vec4/string pointer tables; shipped client record size uses `nRecordSize`); `EventAreaInfo.ini` legacy vs `EVENT` v1 (5-byte magic + version, 8 extra bytes per area); `Water.ini` old vs `WATE` v1 (4 extra bytes + two extra W×H maps); `SoundInfo.ini`, `DecalInfo.ini` (228-B records), `TriggerDefine.ini`, `Trigger.ini` (512-B dummy, script/custom elements, 3 element blocks). Sector/prop transform: terrain origin = sector center − gridWidth*100/2; prop/event/sound/water-river local XZ uses `vOffset = sectorCenter − (tileWidthCount*tileSize)/2` (tileSize/2 difference from terrain origin), water plane centered on sector at `waterLevel`; navmesh uses sector center. Prop rotation follows `MatrixEx`: pitch(+x), roll(−z), yaw(−y), then scale, in row-vector D3D layout.
- **Implementation:**
  - `src/viewers/etworld.{hpp,cpp}`: strict bounds-checked parsers (`parse_etworld_info`, `parse_etgrid_info`, `parse_et_height`, `parse_et_alpha_table`, `parse_et_tex_table`, `parse_et_height_attribute`, `parse_et_sector_size`, `parse_et_water`, `parse_et_prop_info`, `parse_et_event_info`, `parse_et_decal_info`, `parse_et_sound_info`, `parse_et_trigger_define`, `parse_et_trigger_info`), `load_etworld_grid` (world header + grid + all sectors + optional files, warnings for malformed optional files, missing Height tolerated), path helpers incl. nested grid split, `build_etworld_text` Structure dump.
  - `src/viewers/etworld_scene.{hpp,cpp}`: CPU scene builder (`build_etworld_scene`): 50×50-tile terrain `TerrainBatch` per block (world positions/normals, normalized 4-layer weights from AlphaTable, layer textures/distances/rotations; diagonal A,C,D / A,D,B), synthetic combined `Msh`/`Skn` for props (resolve `PropInfo` skin name under `mapdata\resource\prop`, parse SKN/MSH, apply client `vOffset` + MatrixEx rotation + scale to rest-pose vertices/normals, preserve material FX/diffuse/ambient/alpha/alphaBlend, cache parsed assets/materials, preload DDS bytes by lowercase name), translucent water plane per enabled sector, stats/bounds.
  - `src/viewers/mesh_renderer.{hpp,cpp}`: additive **layered terrain pass** (`TerrainVertex`, `TerrainBatch`, `set_terrain`, `clear_terrain`; 40-B terrain vertex layout, `kTerrainVS`/`kTerrainPS`, TerrainCB 32 B at b1, 4 world-XZ planar layers with distance/rotation and normalized weights, same lighting as mesh PS, opaque pass before grid/alpha/FX, bounds union, `set_scene()` clears terrain). Existing mesh/FX behavior untouched.
  - `src/ui/app.{hpp,cpp}`: `ViewerKind::EtWorld` dispatch on `mapdata\Infomation` or `GridInfo.ini`; `openEtWorld`/`loadEtWorldGrid`/`rebuildEtWorldScene`/`drawEtWorldViewer`/`drawEtWorldCanvas`/`resetEtWorldCamera`; filterable Grid combo over all 1,069 grids (`2-2a\27_gwang2` supported), Preview/Structure tabs, Terrain/Props/Water/Wire/Grid/Reset view/BG controls, summary line, camera controls (orbit/look/pan/zoom/WASD/QE/Shift/F reset; default distance 122.5 (30% closer than 175), pitch -35); `clearViewer` resets world state and clears terrain; Binary toggle supports EtWorld files.
- **Tests:** new `test/etworld_test.cpp` (synthetic parser cases for all formats + corpus): **180 checks / 0 failures** — 1,069 `GridInfo.ini` parsed (0 bad), grids `1-1a` (100×100, 201×201, 16 blocks, PropInfo v3 107 props, 40,401 alpha/height, tex/attribute/size, event/sound/decal/trigger), `100_1a` (200×200, PropInfo v0 191 props, water enabled level -1680), `32_3a` (`WATE` v1 water), nested `2-2a\27_gwang2` (200×200, 64 blocks), `gm_map` (tile 200, 76×76, 8-byte empty PropInfo), `sainthaven` (400×400, 801×801, 256 blocks, 1,478 props), `103_1a` (`EVENT` v1 >=73 areas), `monolith_gate_event` missing Height tolerated; scene builder terrain 16 blocks / 41,616 verts / 80,000 tris + weights/normals/bounds; prop subset cap 8 -> 8 loaded / 17,503 verts / 22,365 tris, `msh.meshes == skn.entries == prop_meshes`; water plane on `100_1a`; build command added to `BUILD.md`.
- **Build / existing tests:** `cmake --build build-release` clean (`dntools.exe` / `dntools-cli.exe`). Existing `mesh_renderer_test` 303/0 and `fx_test` 268/0 still pass after terrain pass (agent verification); temporary headless DX11 terrain test 50/0. `test\ui_syntax_check.bat` ALL OK after UI changes.
- **GUI smoke (captured with `J:\Temp\opencode\capture_world.ps1`; real app, 32 PAKs):** `--file mapdata\infomation` opens grid `1-1a`: terrain + trees/buildings rendered, log `EtWorld scene: 16 terrain blocks (41616 verts), 103/107 props, water 0, textures 16/16, 89 ms` (`J:\Temp\opencode\etworld_gui_1-1a.png`); `--file mapdata\grid\100_1a\gridinfo.ini`: 64 terrain blocks / 16,644 verts, 163/191 props, water plane 1, 35/35 textures, `240 ms` (`etworld_gui_100_1a.png`); sainthaven: 256 blocks / 665,856 verts / 1,280,000 tris, 1,478/1,478 props, 190/190 textures, `~2.37 s` (`etworld_gui_sainthaven.png`). UI toolbar row verified fully visible after moving summary to its own row.
- **Limits:** props use static rest pose (no ANI/ACT animation, skinning, FX or audio; animated classes are rendered as their SKN/MSH rest pose), `Camera.skn` skipped and no proptable class filtering (`Light.skn` etc. resolve as assets or counted missing), terrain uses planar 4-layer blending for all block types (no cliff two-UV shader, grass, lightmaps, navmesh wireframe, event/decal/trigger spatial overlays yet), water is a flat translucent plane (alpha map/rivers parsed but not drawn). Docs updated (`AGENTS.md`, `BUILD.md`, `README.md`, `research/README.md`, `research/IMWINDOW_GUIDE.md`, `research/IMWINDOW_BUILD.md`).

## 39. Floating Viewer window stutter fix (2026-12-29)

Symptom: undocking the Viewer panel into its own floating platform window made orbiting/panning the 3D viewport (EtWorld preview) stutter, while the docked Viewer was smooth.
- **Root cause:** the main loop's idle power saver / input hash only inspected the **main platform window's** `ImGuiIO` (`mainWin->GetContext()->IO`) and only the main window's minimized state. A floating panel is a secondary `ImwPlatformWindow` with its own `ImGuiContext`/`ImGuiIO`; mouse/keyboard/camera input over the floating Viewer updates that context, never the main one. After 1 s the loop therefore considered the app idle, dropped to the 5 FPS idle throttle (and forced 5 FPS when the main window was minimized), and used the main window's monitor for refresh-rate pacing — producing irregular/stuttered floating-viewport camera movement.
- **Fix (`src/ui/app.cpp` run loop):** added `each_platform_io` to aggregate input hashes and `WantTextInput`/`NavActive`/`MouseDown` across the main window context plus every `GetSecondariesPlatformWindows()` context; `minimized` now means **all** platform windows are minimized (a visible floating Viewer keeps interactive/continuous work at full rate even if the main window is minimized); frame pacing queries the monitor/refresh rate of `mgr.GetFocusedPlatformWindow()` (fallback main) and re-queries on focused-window/monitor change or every 1 s. Docked behavior unchanged.
- **Verification:** rebuilt `build-release`. Crafted a persisted layout with Viewer as a separate 1000×700 platform window (`J:\Temp\opencode\state_world_float.json`, main window holds Files/Logs only); launched `dntools.exe --gui L:\DragonNest --file mapdata\infomation` with `DNTOOL_STATE_FILE` pointing at it: secondary window `DNTool - PAK / DNT / DDS viewer - Viewer` opens and renders the 1-1a EtWorld preview; simulated LMB drag orbit in the floating viewport rotated the camera smoothly/allowing screenshot `J:\Temp\opencode\etworld_float_after_drag.png`. `test\ui_syntax_check.bat` ALL OK. Docs updated (`AGENTS.md`, `BUILD.md`, `research/README.md`).

## 40. CTest targets, Logs Export/sink, async DNT search/export, details file-reference Open, DXGI/DComp dynamic fallback (2026-12-29)

Parallel work stream closing the remaining utility gaps and adding CMake/CTest targets:

- **CTest (`CMakeLists.txt` + `cmake/dntools_tests.cmake`):** `option(DNTOOLS_BUILD_TESTS ON)` + `include(CTest)`; every standalone test target is `EXCLUDE_FROM_ALL` (default `ninja` still builds only `dntools` / `dntools-cli`) with per-test build fixtures (`dnt_build_*`, label `test_build`) so `ctest --test-dir build-release --output-on-failure` builds and runs on demand. 16 tests + 15 fixtures = **31 CTest entries**: `dds_test`, `persist_test_core`, `log_wrap_test`, `ui_smoke`, `ui_syntax_check`, `persist_test_imw`, `pak_core_test`, `mesh_test`, `act_test`, `effect_test`, `mesh_renderer_test`, `fx_test`, `audio_test`, `shader_pack_test`, `ui_layout_test`, `etworld_test`. Client-data tests gated on `L:\DragonNest\Resource00.pak` (or `DN_PAK_DIR`), `dnt_core_test` on its extracted DNT fixture corpus. Test sources compile `-O2 -fno-lto` (no app `-g -gcodeview` / `-static`) and share `libdeflate_static`. `ctest --test-dir build-release --output-on-failure`: **100% tests passed, 0 failed out of 31 (~118 s)**; fast subset `dds_test`, `etworld_test`, `ui_layout_test`, `persist_test_core` 10/10 in ~7.6 s. `dnt_core_test` target builds but is not registered on this machine (fixture corpus absent).
- **Logs Export button + `dntools.log` file sink (`src/ui/log_view.{hpp,cpp}`, `src/ui/app.cpp`):** `LogView::set_export_callback(std::function<bool(std::string&)>)` adds an `Export` button to the LogView toolbar (only when installed; headless harness stays independent of `file_dialog.hpp`); `app::DntApp::init` wires it to `save_file_dialog` + `LogView::export_to_file`. `LogView::set_file_sink` / `clear_file_sink` / `file_sink_path` append formatted lines under `m_mutex` (create parent dirs, append mode, flush per line); enabled by default at `%APPDATA%\dntool\dntools.log` (override `DNTOOL_LOG_FILE`). `test/log_wrap_test.cpp`: **ALL LOG WRAP TESTS PASSED (170 checks / 0 failures)**, including Export button confirm/cancel/failure and 4-thread × 250 concurrent sink appends. `test\ui_syntax_check.bat` ALL OK; `test\ui_smoke.bat` ALL PASSED. Verified live: `%APPDATA%\dntool\dntools.log` created with `[HH:MM:SS.mmm] [LEVEL] ...` lines.
- **Async DNT search/export + DNT details file-reference Open (`src/ui/app.{hpp,cpp}`):** search (Enter) and CSV/XLSX/XML export now run on a cancellable background `std::thread` (`m_dntThread`, generation guard `m_dntJobGen`), publishing results via `pollDntJob()` inside `OnGui`; the toolbar shows a progress message + `Cancel` button, and idle power saving stays off while a DNT job runs. Workers use a UI-thread-built `DntViewSnapshot` (source name, text modes, Connect IDs) plus the read-only `DntTable` so they never touch the UI-owned `DntView`; `clearViewer` joins the worker before releasing the table. Selecting a cell whose raw value is a PAK-relative asset path (`.dds/.skn/.msh/.ani/.act/.eff/.ptc/.dnt/.ext/.ui/.ini/.xml/.lua/.txt/.wav/.ogg/.mp3/.dat/.dmv/.csv/.tga/.bmp/.png/.jpg/.jpeg`) resolves it with `Workspace::findFile` and adds an `Open <basename>` button to the details bar that opens the file in DNTool.
- **DXGI / DirectComposition dynamic fallback (`lib/ImWindow/ImWindowDX11/ImwWindowManagerDX11.cpp`, `ImwPlatformWindowDX11.{h,cpp}`):** in response to an `Entry Point Not Found: CreateDXGIFactory2` launch dialog on an older Windows/DXGI environment, all static `dxgi.dll` and `dcomp.dll` imports were removed. `CreateDXGIFactory1`/`CreateDXGIFactory` and `DCompositionCreateDevice` are resolved dynamically via `LoadLibraryW`/`GetProcAddress`, falling back to `IDXGIFactory` + legacy BitBlt swap chain when unavailable; `UseCompositionSwapChain()` gates `WS_EX_NOREDIRECTIONBITMAP` on the actual presence of `dcomp.dll!DCompositionCreateDevice` and `dxgi.dll!CreateDXGIFactory1` (without relying on `GetVersionExW`, which reports 6.2 for unmanifested binaries on Win10/11). `llvm-readobj --coff-imports build-release\dntools.exe` now shows no `dxgi.dll`/`dcomp.dll` imports at all (only `d3d11.dll!D3D11CreateDevice`, `D3DCOMPILER_47.dll!D3DCompile`, plus KERNEL32/USER32/SHELL32/WINMM/ole32/CRT). Win11 smoke: main window still has `WS_EX_NOREDIRECTIONBITMAP` (`norredirect=True`), composition path active, closes with exit code 0.

## 41. EtWorld water/overlays, animated prop preview, stage `.ini` + non-DDS image viewers, autosave hitch fix (2026-12-29)

Parallel implementation stream (agents with disjoint file ownership) plus final integration:

- **EtWorld water alpha / rivers / spatial overlays (`src/viewers/etworld.{hpp,cpp}`, `etworld_scene.{hpp,cpp}`, UI in `app.cpp`):** `EtWaterRiver` (name, interpolation, width, alphaW/H, points, revision alpha, shader name) and `EtNavMesh`/`EtNavCell` (`parse_et_navmesh`, 0xEFEFEFEF + v10/11/12 + legacy), `EtWater` extended with WATE v1 extra maps and river records; `load_etworld_grid` loads `<sector>\Navigation.ini`. `EtWorldSceneOptions` gained `show_rivers=true`, `show_event_areas=false`, `show_decals=false`, `show_navmesh=false`, `max_event_areas=300`, `max_decals=300`; stats gained `water_alpha_textures`, `river_count`, `river_quads`, `event_area_overlays`, `decal_overlays`, `navmesh_cells`, `navmesh_triangles`. Water now generates an in-memory RGBA8 DDS from the alpha map (`__world_water_alpha_<x>_<y>.dds`, tint `(56,122,199)`, `A = alpha*revision_alpha`, ambient alpha 0.75) instead of a flat plane, with a 1×1 opaque fallback; river strips use `normalize(dir) × (0,1,0)` ± width/2 + prop `vOffset`; event areas are low-alpha vertical boxes colored by `control_id`, decals are terrain-sampled ground quads, navmesh cells are faint filled triangles chunked at 20k cells. `app.cpp` adds Rivers / Event Areas / Decals / Navmesh checkboxes and shows the new stats in the summary + log. `test/etworld_test.cpp`: **278 checks / 0 failures** (959/959 Water.ini incl. 74 rivers, 1059/1059 Navigation.ini with 663,840 cells, 100_1a 512×512 water DDS decoded by `dds.cpp`, `138_1a` WATE v1 2 rivers / 4 quads, 1-1a 71 navmesh cells, event cap, decal overlay). GUI: `100_1a` `EtWorld scene: 64 terrain blocks (166464 verts), 163/191 props, water 1 (+0 rivers), alpha 1, overlays 0/0/0, textures 35/35, 215 ms` (`J:\Temp\opencode\smoke_etworld_water.png`).
- **Animated prop preview (`src/viewers/prop_table.{hpp,cpp}`, `test/prop_table_test.cpp`, UI in `app.cpp`):** IDA-verified client prop dispatch (`sub_140B0A740` AllocProp, `sub_140B0C050` GetPropClassID: `Light.skn`→4, `Camera.skn`→14, else `proptable.dnt` `_ClassID`; 2,638 ActProp-derived unique rows of 7,483 in the shipped 1,025,518 B table; `sub_140AF0BB0` CreateObject, `sub_1401ED6D0` 60 fps; `_VisibleProb`/`_VisibleWeather` no-ops in shipped client). `PropTable::parse` + `classIdFor` + deterministic `pickDefaultAction` (`;` list + per-instance seed); `DntApp::ensurePropTable`/`rebuildEtAnimatedProps`/`openEtWorldAnimatedProp` add an **Animate prop (N)...** combo in the EtWorld toolbar: selecting a prop resolves SKN + sibling MSH, `_AniName`, `_ActName` (ActLibrary compound flattening), deterministic `_DefaultAction`, `link_ani_name` → ANI animation index, and drives the shared 3D viewport / FX / signal-11 audio at 60 fps; `<< Back to full map` restores the map scene. `test/prop_table_test.cpp`: **7,511 checks / 0 failures**. GUI: 1-1a `Elfland_PlantSmall01.skn` (class 1, ANI empty, ACT `Elfland_PlantSmall01.act`, action `Idle`, 3 signals, FX 2 inst / 4 part, static pose — matches client FX-only prop, `smoke_prop_anim.png`); sainthaven `AirShip.skn` (class 1, ANI `AirShip_Ani.ani`, ACT `AirShip.act`, action `Idle`, `4 meshes | 143 bones | SKN ok | 20 animations | 2/2 textures | animated`, 122 ms, `smoke_sh_airship2.png`). Proptable load ~0.4 ms + 1.5 MB; 6 animated skins in 1-1a, 42 in sainthaven.
- **Stage binary `.ini` viewer (`src/viewers/stage_ini.{hpp,cpp}`, `test/stage_ini_test.cpp`):** `parse_stage_ini(fileName, data)` + `is_stage_ini_file` with bounds-checked readers and human-readable dumps for `default.ini` (int32 len + label), `grasstable.ini` (4×3 floats + 2 floats + string + byte blob), `colbuild.ini` (`"Eternity Engine Kd-Tree File"` 1024 B header v10 + primitives/splits/leaves), `navigation.ini` (wraps `parse_et_navmesh` + legacy), `copyinfo.ini` (IDA `sub_140CE5070`, 64 B source grid), and a safe observed-header + bounded hex fallback for opaque `bakeventareainfo.ini`; wired in `selectFile` for `.ini` (falls back to auto text). `test/stage_ini_test.cpp`: **21,537 checks / 0 failures** (1066 default, 1069 grasstable, 1058 colbuild, 1059 navigation, 10 copyinfo, 13 bakeventarea). GUI: `mapdata\grid\1-1a\0_0\grasstable.ini` shows grass width/height, shake min/max, texture, 40,000 grass bytes and exact EOF (`smoke_ini.png`).
- **Non-DDS image viewer (`src/viewers/image_formats.{hpp,cpp}`, `test/image_formats_test.cpp`):** magic-first `decode_image` for TGA (15/16/24/32, 8-bit gray/colormapped, uncompressed + RLE, origin/alpha bits, footer), BMP (CORE/INFO/V4/V5, 1/4/8/16/24/32, BI_RGB + BI_BITFIELDS, top-down/bottom-up), PNG (8/16-bit gray/RGB/gray+alpha/RGBA/palette, all 5 filters, multi-IDAT, tRNS, CRC32; Adam7 rejected) and baseline JPEG (SOF0 8-bit 1–3 components, 4:4:4/4:2:2/4:2:0, Huffman + quant tables, DRI/RSTn, YCbCr/RGB; progressive rejected); wired in `selectFile` for `.tga/.bmp/.png/.jpg/.jpeg` through shared `uploadImageTexture()`. **Real-asset fix:** client `guide01.png` has zlib-wrapped (RFC 1950) IDAT (`78 DA`), so PNG decoding tries `libdeflate_zlib_decompress` first with a raw-DEFLATE fallback, and the synthetic test encoder was corrected to emit zlib IDAT. `test/image_formats_test.cpp`: **250 checks / 0 failures**, clean under `-Wall -Wextra` and ASan/UBSan. GUI: `guide01.png` (`1024 x 512 | PNG`, `smoke_png.png`), `lizardman_buckler.tga` (`256 x 128 | TGA`, `smoke_tga.png`), `adaptability_1.jpg` (`413 x 176 | JPEG`, `smoke_jpg.png`).
- **Autosave hitch fix (`src/ui/persist.cpp`, `src/ui/app.cpp`):** phase-1 floating validation measured 85.1 visual changes/s, median 10 ms, 0 >50 ms gaps with `DNTOOL_STATE_FILE` on C: (fast), but 65.6/s with 3 >50 ms gaps (280/330/210 ms) when the state file was on the J: volume. Root cause: `src/ui/persist.cpp` `FlushFileBuffers` + `MOVEFILE_WRITE_THROUGH` on the 1 s UI-thread autosave blocked ~333 ms on J: vs ~5 ms on C: (`J:\Temp\opencode\cadence_probe\flush_bench.exe`). Removed both forced flushes (keeping atomic temp + `MoveFileExW` replace) and skip autosave when serialized JSON is unchanged (`lastSavedJson`); 2D/3D input aggregation and focused-window pacing from §39 are unchanged. Also noted a Win32 ownership limitation: owned floating secondaries (`pParent = main`) are auto-hidden when main is minimized (`ImwPlatformWindowEasyWindow.cpp:142`), so the all-minimized check applies to unowned windows only.
- **CTest + regression:** `cmake/dntools_tests.cmake` added `image_formats_test`, `prop_table_test`, `stage_ini_test` → **37 CTest entries (19 tests + 18 build fixtures); `ctest --test-dir build-release --output-on-failure` 100% passed (37/37, ~126 s)**. `test\ui_syntax_check.bat` ALL OK. DXGI/DComp imports remain dynamic (see §40); Win11 composition path verified (`WS_EX_NOREDIRECTIONBITMAP` active, exit 0).

## 42. Full-world EtWorld animated props, trigger hitboxes, EtWorld grid default OFF (2026-12-30)

P1 implementation with three parallel agents (MeshRenderer dynamic API, CPU animated props, IDA/source trigger-hitbox research) + app/UI/docs integration:

- **Trigger hitboxes (IDA `sub_140CEA9F0` = `CEtWorldSector::LoadControlArea`, `sub_140CEB730` = `LoadTrigger`; `J:\dn-src\Common\EtWorldBase\EtTriggerElement.cpp`, `EtTrigger.h`):** the client's spatial trigger hitboxes are **`EventAreaInfo.ini` `EtEventArea` boxes linked by `unique_id` (`m_nCreateUniqueID`)** to `Trigger.ini` element parameters with `ParamTypeEnum::EventArea = 6` (int32). `Trigger.ini` has no geometry (512-byte dummy); `colbuild.ini` is the unnamed physics kd-tree. `parse_et_trigger_info` now retains `EtTriggerObject::scripts` and `event_area_refs` (still exact EOF); `build_etworld_text` prints area-ref/script counts. Corpus check: 1,068 non-tombstone `Trigger.ini` / 110,932 trigger objects / 263,635 `event_area_refs`; `11-1a/0_0` 70/70 area refs match its 28 `EtEventArea` boxes. `EtWorldSceneOptions::show_triggers` (default OFF, `max_trigger_boxes = 3000`) → `build_trigger_boxes` renders referenced boxes as translucent control-id-colored volumes plus bright thin 12-edge wireframe bars using exact client `vOffset = center - (vertices-1)*tile/2` and row-vector Y rotation `-rotate°`; stats `trigger_boxes`, `trigger_refs_matched`, `trigger_areas_referenced`. `Triggers` checkbox in the EtWorld toolbar; GUI `1-1a`: `overlays: events 0, triggers 7 (16 refs), decals 0, navmesh 0 cells` (`J:\Temp\opencode\p1_triggers.png`).
- **Dynamic mesh vertex API (`src/viewers/mesh_renderer.{hpp,cpp}`):** `struct DynamicMeshVertex{float pos[3], nrm[3], uv[2];}`, `bool set_dynamic_meshes(const std::vector<int>& mesh_indices)`, `bool update_dynamic_mesh(int mesh_index, uint32_t vertex_offset, uint32_t vertex_count, const DynamicMeshVertex*)`. Existing `GpuMesh` VBs are `D3D11_USAGE_DYNAMIC`; `set_dynamic_meshes` builds a CPU shadow (`cpu_vb`) per requested index and `upload_vertices()` never clobbers caller-owned shadows during `set_frame()`/`render()`. `release_scene()` clears shadows. Verified: `mesh_renderer_test` 303/0, `fx_test` 268/0, temporary DX11 readback check `J:\Temp\opencode\dynamic_mesh_check.exe` **25/0** (partial vertex update changed 1,739 rendered pixels; update survived `set_frame(0)+render()`, invalid inputs rejected).
- **Full-world CPU-animated ActProps (`src/viewers/etworld_scene.{hpp,cpp}`):** `EtWorldSceneOptions{animate_props=false, prop_table=nullptr, max_animated_props=256}`; `EtWorldSceneStats{props_animated, props_animated_loaded, animated_prop_skins, animated_prop_vertices}`; `EtDynamicMeshSlot{mesh_index, vertex_offset, vertex_count, vector<DynamicMeshVertex> vertices}` + `scene.anim_runtime`; `bool update_etworld_animated(EtWorldScene&, float frame60)`. When enabled, ActProp instances classified via `PropTable` (`is_act_prop_class`) are grouped by `(skin, _AniName, _ActName)` into per-group synthetic Msh/Skn submeshes (preserving materials/DDS textures) with contiguous per-instance ranges; each instance resolves compound ANI playlists + `ActLibrary` ACTs, picks `_DefaultAction` via deterministic FNV seed from `unique_id`/position, matches `link_ani_name`, and advances a 60 fps ACT chain (`next_action_name`, ≤8 steps). `compute_skin_matrices` + `deform_all` + `prop_world_matrix` write world-space vertices into `dynamic_slots[*].vertices` with reusable scratch (~1.0–1.5 ms for 1-1a). `DntApp` `Animate props` checkbox (default OFF) calls `set_dynamic_meshes` + `update_etworld_animated` + `update_dynamic_mesh` before `render()`; `wantsContinuousFrames()` stays true while enabled. Removed weak fallback symbol stubs from `etworld_scene.cpp` and linked real `prop_table/dnt_table/act/act_library/ani` sources into the `etworld_test` CTest target.
- **Measurements:** `1-1a` → `props_animated=19/36`, 6 skins, 21,721 dynamic verts, scene rebuild 74 ms, 4,641 vertices differ between frame 0 and 78 (max delta 19.44 units; subtle at full-map zoom: 5 changed pixels in a 640×480 DX11 readback), `update_etworld_animated` 1.0–1.5 ms/frame, deterministic seek (0 diffs). `sainthaven` → `props_animated=82/111`, 85 skins, dynamic slots with max vertex deltas up to 229 units; DX11 readback frame 0 vs 78 **524 changed pixels / 307,200** (`J:\Temp\opencode\p1_dx_delta.exe`), GUI `p1_sh_anim_trig2.png`. `test/etworld_test.cpp` extended with trigger area-ref/determinism checks and animated-prop tests (default off, dynamic slots, finite vertices, frame motion, deterministic seek): **22,044 checks / 0 failures**.
- **EtWorld grid default OFF (`src/ui/app.cpp::openEtWorld`):** `m_meshGrid = false` when opening `mapdata\Infomation` or any `*GridInfo.ini`, so the 3D grid/axes no longer clutter map previews; mesh/ACT viewers still default `Grid` ON (`openMsh` sets `m_meshGrid = true`). Verified GUI `mapdata\grid\100_1a\gridinfo.ini`: `Grid` unchecked (`J:\Temp\opencode\p1_grid_off.png`). Persisted `viewer.meshGrid` still applies and the toolbar checkbox toggles it.
- **ImGui ID conflict fix in single-prop preview:** selecting an entry from **Animate prop (N)...** previously showed both the EtWorld map toolbar and `draw3DControlsRow()`, duplicating the `Wire`, `Grid`, `Reset view` and `BG` widget IDs and triggering Dear ImGui's "2 visible items with conflicting ID" error popup (screenshot from user). `drawEtWorldViewer` now hides the map-specific control row while `m_etPropPreview` is active (leaving the Grid combo + Animate prop combo, with `<< Back to full map`), so only `draw3DControlsRow()` draws those 3D controls. Verified GUI `1-1a` → `Elfland_PlantSmall01.skn`: no ImGui error popup, single `BG`/`Grid`/`Reset view` controls, `FX: 3 inst, 14 part, 0 cards` (`J:\Temp\opencode\idfix_step.png`).
- **Regression:** `ctest --test-dir build-release --output-on-failure` **37/37 passed (~101 s)**; `dntools.exe` / `dntools-cli.exe` build clean.

## 43. Further PAK loading optimization (~219 ms → ~183 ms; Lemire-style SIMD + word hash + parallel collect/sort, 2026-12-30)

Profile of the previous 219 ms `Workspace::openPakFolder` (32 client PAKs, 313,445 effective files): `PakFile::open x32` 22 ms, `effectiveEntryIndices` 29 ms, raw collect 29 ms, `std::sort` on 313k `std::string` records 46 ms, dedup 8 ms, lowercase blob + ext histogram 31 ms, `m_byLowerPath` sort 7 ms, basename hash chains 12 ms, `m_dntByBase` + `buildTree` ~45 ms. Applied optimizations in `src/ui/app_state.cpp` and `src/pak/pak_io.cpp` (all guarded by byte-identical workspace dump comparison):

- **SIMD (Lemire-style) byte scans:** SSE2 `_mm_cmpeq_epi8` / `_mm_cmpgt_epi8` / `_mm_cmplt_epi8` + `_mm_movemask_epi8` over 16-byte chunks for (a) `hasForwardSlash` in normalized path collection — bulk `memcpy` and only run the scalar `'/'`→`'\\'` loop when a slash exists (client PAK paths never contain `'/'`), and (b) uppercase detection + last-`'\\'` (base-name start) in the lowercased path blob — bulk `memcpy` of already-lower-case paths, in-place lowercase only when upper-case bytes are detected. Replaced FNV byte-at-a-time hash in `pak::hashPathBytes` (open-addressed PAK index probing) and `app_state::hashKey` (extension/basename probing) with an 8-byte-at-a-time multiply-shift word hash (`0xBF58476D1CE4E5B9` / `0x94D049BB133111EB` splitmix-style constants), cutting `collect raw` from 56 ms → ~24 ms.
- **4-thread parallel raw collection (`std::atomic<size_t>` work queue, per-PAK `vector<RawEntry>`, move-concat):** `effectiveEntryIndices()` is per-PAK independent, so 8 PAKs per worker on 4 threads; `collect raw` 56 → **22–27 ms**.
- **4-way parallel sort + custom move-merge:** split raw into 4 disjoint chunks, sort in parallel, then pairwise `merge_move` using `std::move` (std::move-iterator semantics) instead of `std::merge`, which copy-assigned `std::string` and allocated 313k buffers (93 ms with `std::merge` → **32–38 ms**). 8 threads were slower than 4 due to merge overhead.
- **`buildTree` zero-prefix-copy + cached file sizes:** `buildTree` now takes `std::string_view prefix` pointing into stable `m_paths[pos]` (no `prefix + dirName + "\\"` allocation per directory, ~50k dirs) and skips redundant name sorts (directories arrive in sorted path order). A parallel `m_fileSizes` vector (decompressedSize cached during dedup) avoids 313k `entry(ref)` lookups: `buildTree` 43 → **34–38 ms**.
- **Exactness:** standalone `J:\Temp\opencode\dump_ws.cpp` workspace dump (all paths+refs, dir tree, extension counts, sampled `find`/`findIgnoreCase`/`findFile`, family provider byte hashes) is **byte-identical** before/after: `paks=32 files=313445 totalBytes=313751`, `paths_hash=d767122f4ff4c5b8`, `tree_hash=9ad662793afbf133`, `ext_hash=ec5682be9abb276e`, `lookup_hash=c0b5936ce41077c5`, `findfile_hash=b72ee354fd33c579`, `family[npc]=ec67eed273f53be6`, `family[map]=beb4d64cc8699037`, `family[enchant]=d795ce0256bceb79`, `family[item]=4db4b8a5778b79f1`.
- **Timings (same machine, in-process `bench_ws` 4-run after warm-up):** old `app_state.cpp` from `HEAD` **262 / 271 / 270 / 276 ms** (mean 270 ms) → optimized **186 / 194 / 195 / 185 ms** (mean 190 ms, ~30% faster); real GUI log 3 runs: **185 / 178 / 185 ms** (mean 183 ms vs 219 ms previously documented, ~5.1x faster than the original ~940 ms). Opt-in stage profiler: compile with `-DDNTOOL_PROFILE_WS` to print `WS_PROF` per-stage timings to stderr.
- **Regression:** `cmake --build build-release` clean; `ctest --test-dir build-release --output-on-failure` **37/37 passed** (incl. `pak_core_test` 5,269/0).

## 44. Files panel "Info" per-PAK encryption percentage popup (2026-12-30)

- Added an **Info** button beside **Extensions...** in the Files panel summary row (`src/ui/app.{hpp,cpp}`). On press it opens `##pak_info` and lazily starts `DntApp::startPakEncScan()` on up to 8 background threads (`cancelPakEncScan()` on PAK load/close/destructor), counting EwAF256-encrypted effective non-tombstone files per loaded PAK with `PakFile::isEncrypted()` (16-byte header probes) and publishing each PAK's result via `std::atomic<bool> done` before UI reads.
- Per-PAK 16-byte probes beat `PakFile::encryptionFlags()`'s 64 KiB batched block reads for this UI use: **138 ms** for 32 client PAKs (8 threads) vs **75,133 ms** for the batched full scan on the same machine (both report identical `52,915 / 313,445 = 16.88%`). Popup shows total + `Resource00.pak  3.3% (917/27639)` … `Resource31.pak  100.0% (2578/2578)`, with `Scanning X / N PAKs...` + Cancel while running; `ImGui::SetNextWindowScroll(0,0)` starts the list at `Resource00.pak`.
- GUI verified: `J:\Temp\opencode\info_popup.png`; log `Encryption scan: 52915/313445 files (16.88%) in 138 ms`. `ctest --test-dir build-release --output-on-failure` **37/37 passed**.

## 45. Repack dialog: 1-to-1 per-PAK output instead of one combined PAK (2026-12-31)

- Reworked the Repack / strip-encryption dialog and `DntApp::startRepackJob()` (`src/ui/app.{hpp,cpp}`): the "Output .pak" single-file field and combined-PAK behavior were removed (a single PAK's 4-byte `fileCount` cannot hold the whole client corpus without overflow/size issues). The dialog now asks for an **Output folder** (folder picker) and always keeps each input's filename: `Resource01.pak -> <folder>\Resource01.pak`, level 12 by default, encryption stripped by default (checkbox opt-in to re-encrypt).
- `startRepackJob()` resolves inputs via `pak::resolveInputs`, loops over each PAK calling `pak::repack({in}, outDir / in.filename(), level, encrypt)`, logs per-PAK progress and aggregates `pak::Stats` into one summary. GUI verified (`J:\Temp\opencode\repack_dlg.png`); functional check with the same `pak::repack` path via CLI on `Resource30.pak` (5,339 files, 5,339 stripped, `encryptedOutput=0`, level 12, 455,746,039 B) and `Resource31.pak` (2,585 files, 2,585 stripped, `encryptedOutput=0`, 195,176,908 B) preserved filenames in `J:\Temp\opencode\repack_perpak\`. `ctest --test-dir build-release --output-on-failure` **37/37 passed**.

## 46. Replace libdeflate with zlib-turbo 1.4 (2026-12-31)

Request: replace the PAK zlib codec with `icodywu/zlib-turbo` (zlib 1.4 API/ABI-compatible, levels 0–12), including per-PAK header/offset recalculation on repack.

- **Vendored** `lib/zlib-turbo` (shallow copy without `.git`, plain-C default build: `ZLIB_TURBO_SIMD=OFF` since its AVX2/PCLMULQDQ path has no runtime dispatch; `ZLIB_BUILD_TESTING/SHARED/INSTALL=OFF`). `CMakeLists.txt` now uses `add_subdirectory(lib/zlib-turbo)` → `zlibstatic` (`build-release/lib/zlib-turbo/libzs.a`) and links it on both app targets + all CTest targets; `DNTOOLS_BUILD_PDB=ON` adds `-g -gcodeview` to `zlibstatic`. `lib/libdeflate/` remains in tree but is no longer compiled or linked.
- **Codec wrapper** (`src/pak/zlib_codec.{hpp,cpp}`): RAII `z_stream` via `deflateInit2(zs, level, Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY)` + `deflateBound`/`deflate(Z_FINISH)`/`deflateReset`; exact-size `decompress` via `thread_local` `inflateInit2(MAX_WBITS)` + `inflate(Z_FINISH)` + `inflateReset`, stopping at zlib stream end and tolerating trailing bytes (32-byte EwAF256 blocks). `src/viewers/image_formats.cpp` PNG IDAT inflate switched to zlib-turbo `inflateInit2` (zlib + raw-deflate fallback); `test/image_formats_test.cpp` PNG encoder uses `compress2`.
- **Headers/offsets:** unchanged recalculation path — `PakWriter::finish()` (`src/pak/pak_writer.cpp`) writes magic/version 11/`fileCount`/`indexOffset = blob end` and full 316-byte index records (`diskSize`, `decompressedSize`, `compressedSize == diskSize`, `diskOffset`, leading `\` path). `Resource31.pak` repacked at level 12 with strip had identical size 195,176,908, count 2,585, indexOffset 194,360,048, first blob `78 DA`, and SHA-256 `5E0B7A05…84646C6` (byte-identical to client original for that file).
- **Byte-identity / baselines:** zlib-turbo levels 0–9 are byte-identical to zlib; levels 10–12 use its extended match finder, so full-patch l12 strip output is **52,310,687 B** vs libdeflate's 52,420,940 B (110 KB smaller). `test/pak_core_test.cpp` level-12 expected size updated to 52,310,687; `comparePakToPatch` still verifies all 895 subfile payloads byte-identically and strip → re-encrypt roundtrip passes (`pak_core_test --full`: **5,287 checks / 0 failures**; default **5,269 / 0**).
- **Measured tradeoff (same machine, 195 MB `Resource31.pak`, clang -O3):** libdeflate l12 compress 3.9 s / inflate 163 ms; zlib-turbo l12 compress 16.1 s / inflate 214 ms (188 ms with AVX2+PCLMULQDQ SIMD build). zlib-turbo's own README confirms level 12 is ~half libdeflate's speed. Both cross-inflate each other's streams cleanly (0 mismatches).
- **Regression:** `cmake --build build-release` clean; `ctest --test-dir build-release --output-on-failure` **37/37 passed**; `test\ui_syntax_check.bat` ALL OK. Historical evidence sections above (§§22, 34–36, 40, 42, 44–45) were recorded when libdeflate was the active codec.

## 47. Memory-aware parallel repack/strip + IDA EwAF256 key audit (2026-12-31)

- **IDA key audit (updated `L:\DragonNest\dragonnest_x64.exe.i64`):** decompiled `sub_140C28F90` (`0x140C28F90`) and `sub_140C29880` — both register the **same 41 `(keyId, 31-char ASCII)` pairs** from `0x1410119e8..0x141011ef8` (master `0x8992FD01` = `fTD6kNYM6vECvYVc3pUutQJ9ZiPoKxQ`, default `0x9BA1A303` = `v4K2jD1GzHMIfNM52KOX2wb4r6xOv3H`). Byte-for-byte diff against `src/pak/ewaf256.cpp`: **41/41 exact match, no missing keys added**.
- **Parallel per-PAK repack** (`src/pak/pak_repacker.cpp`, `src/pak/pak_writer.hpp/.cpp`): added `PakWriter::addPrepared(blob, blobLen, pakPath, realSize)` so already-compressed/encrypted blobs are appended sequentially with exact `diskOffset` / index records. `pak::repack` now groups effective first-wins entries into bounded batches (≤64 MiB decompressed, ≤512 entries, ≤25% of available physical RAM clamped 16–256 MiB) and runs `readSubfile` → `zlib::Compressor(level)` → optional `ewaf::encrypt` on `suggestRepackWorkers()` threads per batch; writes remain strictly sequential, preserving byte-identical PAK layout.
- **Worker/memory selection:** `pak::suggestRepackWorkers()` uses `std::thread::hardware_concurrency()` (capped 16) and Win32 `GlobalMemoryStatusEx.ullAvailPhys` (at most 40% of available RAM reserved, 32 MiB measured cost per level-12 worker, floor 1); optional `DNTOOL_REPACK_THREADS=N` override for diagnostics. `DntApp::startRepackJob` logs chosen worker count and CPU threads. `src/pak/zlib_codec.cpp` now drops/recreates the `thread_local` inflater after any error (zlib state can be left unusable by malformed streams).
- **Measurements (16 logical CPU, 7.31 GiB available RAM):** `Resource31.pak` (100% encrypted, 208 MB input) level-12 strip: 1 worker 76.7 s / 165.8 MB private, 4 workers 31.4 s / 223.5 MB, 8 workers 20.5 s / 307.5 MB, **16 workers 16.3 s / 506.6 MB** (~4.7× faster than 1 worker with bounded <0.5 GB heap). `Patch00001004.pak` level-6 strip 4,510 → **1,194 ms**, level-6 re-encrypt 4,501 → **1,207 ms**; full level-12 strip 138,205 → **54,802 ms** and re-encrypt 140,187 → **56,716 ms** (system-load variance), output size unchanged **52,310,687 B** and all 895 subfile payloads verified byte-identical.
- **Regression:** `pak_core_test` default 5,269/0, `--full` 5,287/0; `ctest --test-dir build-release --output-on-failure` **37/37 passed**.

## 48. Optional multi-threaded repack checkbox (default OFF, persisted) (2026-12-31)

- `pak::repack` gained a `workers` parameter (`src/pak/pak_repacker.hpp`): `0` = auto (`suggestRepackWorkers`, CPU+RAM-aware), `1` = dedicated single-threaded streaming path (one entry payload+blob in memory at a time, lowest RAM); CLI continues to use auto (`0`). Verified single-threaded and auto outputs are **byte-identical** on `Resource31.pak` level-12 strip (2,585 files, 194,917,206 B, SHA-256 `7923F109…DFDC89`).
- Repack dialog (`src/ui/app.cpp`): added **"Multi-threaded (uses all available CPU)"** checkbox, **default OFF** (single-threaded). Hover warning explains auto CPU+memory-aware worker selection (up to 16 threads), 100% CPU usage, ~25 MB/worker + batch buffers RAM increase, and automatic saving. `DntApp::startRepackJob` passes `workers = 0` when checked, `1` when unchecked, and logs the chosen worker count.
- Persistence (`src/ui/persist.{hpp,cpp}`, `test/persist_test.cpp`): `PersistedState::repack_multi_thread` serialized as `viewer.repackMultiThread` (default `false`; legacy state files parse with default false), included in equality/roundtrip tests — **251 checks / 0 failed**. GUI verified default `false`, hover tooltip visible (`J:\Temp\opencode\repack_mt_hover.png`), toggle persisted `true` to `state.json`.
- `ctest --test-dir build-release --output-on-failure` **37/37 passed**.

## 49. Repack / strip-encryption disabled (2026-12-31)

- Single switch `pak::kRepackEnabled = false` + `pak::kRepackDisabledMessage` in `src/pak/pak_repacker.hpp`. GUI Repack menu item and toolbar button are greyed out with a hover tooltip; `requestRepackDialog`, `startRepackJob` and `drawRepackDialog` are guarded. CLI `repack` / `strip-enc` (`src/pak/pak_tool.cpp`) print the disabled message and return 1; `help` marks both commands `(DISABLED)`.
- Core `pak::repack` / `stripEncryption` implementation remains intact in tree (so library/CTest coverage is unaffected) and re-enables everything by flipping `kRepackEnabled` to `true`. Built clean (`dntools.exe`, `dntools-cli.exe`); no new tests run per request.
