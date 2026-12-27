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
Covers `src/ui/persist.{hpp,cpp}` and the integration in `app::runApp` (`src/ui/app.cpp`). Build: core `-DDNTUI_PERSIST_NO_IMWINDOW`; integration `-DDNTUI_PERSIST_TEST_IMWINDOW` linked against `libImWindow.a`/`libimgui.a` (see `BUILD.md`).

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
- `Workspace::rebuildIndex` builds two sorted `uint32` index vectors into `m_paths` (`m_byBase`:
  lowercase basename then lowercase full path; `m_byLowerPath`: lowercase full path; 2 × 4 B × 313,445 =
  2.5 MB) with `ciCmp` ASCII case-insensitive compares. `findAsset`, `findIgnoreCase`, `findFile` and
  `listDirectory` binary-search them; `listDirectory` returns direct children only and re-sorts its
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
