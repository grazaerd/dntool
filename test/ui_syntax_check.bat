@echo off
setlocal
rem ---------------------------------------------------------------------------
rem  ui_syntax_check.bat - compile every component in J:\dntool\src\ui to an
rem  object file in J:\Temp\opencode\dntool_ui_check (clang++ C++20, MinGW).
rem  Include paths match the ones documented in research\IMWINDOW_GUIDE.md.
rem ---------------------------------------------------------------------------
set "ROOT=J:\dntool"
set "OUT=J:\Temp\opencode\dntool_ui_check"
if not exist "%OUT%" mkdir "%OUT%"
set "INC=-I %ROOT%\lib\ImWindow -I %ROOT%\lib\ImWindow\Externals\imgui -I %ROOT%\lib\ImWindow\Externals\imgui\backends -I %ROOT%\src"
set "FAIL=0"
for %%F in (theme file_dialog text_view dnt_grid log_view platform_win32) do (
  echo [clang++] %%F.cpp
  clang++ -std=c++20 -Wall -Wextra -Wpedantic -c %INC% "%ROOT%\src\ui\%%F.cpp" -o "%OUT%\%%F.o"
  if errorlevel 1 (
    echo   FAILED: %%F.cpp
    set "FAIL=1"
  ) else (
    echo   ok
  )
)
if "%FAIL%"=="1" (
  echo UI SYNTAX CHECK: FAILED
  exit /b 1
)
echo UI SYNTAX CHECK: ALL OK
exit /b 0
