@echo off
setlocal
rem ---------------------------------------------------------------------------
rem  ui_smoke.bat - builds and runs test\ui_smoke.cpp: a headless (no window /
rem  no ImWindow linkage) Dear ImGui harness that loads the real Malgun+Consolas
rem  font atlas, exercises TextDocument/TextView/DntGrid/LogView and benchmarks
rem  the grid with 207,000 rows x 492 columns.  Output binary goes to
rem  J:\Temp\opencode\dntool_ui_check\ui_smoke.exe.
rem ---------------------------------------------------------------------------
set "ROOT=J:\dntool"
set "OUT=J:\Temp\opencode\dntool_ui_check"
if not exist "%OUT%" mkdir "%OUT%"
clang++ -std=c++20 -O2 -ffunction-sections -fdata-sections ^
  -I "%ROOT%\lib\ImWindow" -I "%ROOT%\lib\ImWindow\Externals\imgui" -I "%ROOT%\src" ^
  "%ROOT%\test\ui_smoke.cpp" ^
  "%ROOT%\src\ui\theme.cpp" "%ROOT%\src\ui\text_view.cpp" "%ROOT%\src\ui\dnt_grid.cpp" ^
  "%ROOT%\src\ui\log_view.cpp" "%ROOT%\src\ui\platform_win32.cpp" "%ROOT%\src\ui\precise_sleep.cpp" ^
  "%ROOT%\lib\ImWindow\Externals\imgui\imgui.cpp" ^
  "%ROOT%\lib\ImWindow\Externals\imgui\imgui_draw.cpp" ^
  "%ROOT%\lib\ImWindow\Externals\imgui\imgui_tables.cpp" ^
  "%ROOT%\lib\ImWindow\Externals\imgui\imgui_widgets.cpp" ^
  -lwinmm -Wl,--gc-sections -o "%OUT%\ui_smoke.exe"
if errorlevel 1 exit /b 1
"%OUT%\ui_smoke.exe"
exit /b %errorlevel%
