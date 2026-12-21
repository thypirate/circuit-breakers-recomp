@echo off
rem Build Circuit Breakers Recompiled on this PC from your own disc (Windows x64).
rem   Build_From_Disc.cmd "C:\path\to\Circuit Breakers (USA).cue" ["C:\path\to\SCPH1001.BIN"]
rem The arguments go in any order: the .cue (or .chd) is the disc, anything else the BIOS.
rem Keep all nine .bin files beside the .cue: tracks 2 to 9 are the music, and a dump without them is refused.
rem Double-click works too: it asks for the CUE. With a BIOS path it also compiles the SCPH-1001 backend.
rem The alternative to CircuitBreakers.exe (the setup launcher, the main way). Needs Python 3.11+ (py or python),
rem else the Python CircuitBreakers.exe's setup installed.
rem Runs psxrecomp_cli.py generate (checks the disc, recompiles the game into generated\) and rebuild (downloads
rem the portable cmake-clang toolchain once, builds build-release\CircuitBreakers_Recompiled.exe).
rem Nothing is uploaded anywhere. The dump is copied into disc\ here, where the game finds it.
setlocal EnableExtensions
cd /d "%~dp0"

set "DISC="
set "BIOS="
:next_arg
if "%~1"=="" goto args_done
if /i "%~x1"==".cue" goto arg_disc
if /i "%~x1"==".chd" goto arg_disc
set "BIOS=%~f1"
shift
goto next_arg
:arg_disc
if defined DISC goto two_discs
set "DISC=%~f1"
shift
goto next_arg
:args_done

if defined DISC goto have_disc
set /p "DISC=Drag your Circuit Breakers (USA) .cue file here and press Enter: "
if not defined DISC goto no_disc
set "DISC=%DISC:"=%"
:have_disc
if not exist "%DISC%" goto no_disc
if defined BIOS if not exist "%BIOS%" goto no_bios

set "PY="
py -3 -c "import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)" >nul 2>nul
if not errorlevel 1 set "PY=py -3"
if not "%PY%"=="" goto have_py
python -c "import sys; sys.exit(0 if sys.version_info >= (3, 11) else 1)" >nul 2>nul
if not errorlevel 1 set "PY=python"
if not "%PY%"=="" goto have_py
rem No Python installed: the Python that CircuitBreakers.exe's setup brought with the build tools, if it ran here.
set "PACKPY=%USERPROFILE%\.local\share\retcomm\toolchains\cmake-clang-v1\latest\python\python.exe"
if not exist "%PACKPY%" goto no_py
set PY="%PACKPY%"
:have_py

for /f "usebackq delims=" %%v in ("VERSION") do set "VERSION=%%v"
echo == Circuit Breakers Recompiled %VERSION%: build from "%DISC%"

if not defined BIOS %PY% psxrecomp\psxrecomp_cli.py generate --config game.toml --project-root "%CD%" --disc "%DISC%"
if defined BIOS %PY% psxrecomp\psxrecomp_cli.py generate --config game.toml --project-root "%CD%" --disc "%DISC%" --bios "%BIOS%"
if errorlevel 1 goto failed

rem The flavor of every build of this port: packaging\kit\cmake_options.txt, Windows-only lines included.
set "KIT_CMAKE="
for /f "usebackq eol=# tokens=1,2" %%a in ("packaging\kit\cmake_options.txt") do call :kit_option "%%a" "%%b"
if not defined KIT_CMAKE goto no_options
%PY% psxrecomp\psxrecomp_cli.py rebuild --config game.toml --project-root "%CD%" --build-dir build-release --exe-basename CircuitBreakers_Recompiled --no-pgo%KIT_CMAKE% --cmake-extra=-DPSX_GAME_VERSION=%VERSION%
if errorlevel 1 goto failed
if not exist "build-release\CircuitBreakers_Recompiled.exe" goto failed

rem The player's notes, beside the game. The framework stages mods\bundled itself.
if exist "packaging\windows\HOW_TO_RUN.txt" copy /y "packaging\windows\HOW_TO_RUN.txt" "build-release\" >nul

echo.
echo Done. The game is in "%CD%\build-release". See HOW_TO_RUN.txt there.
echo Start it with CircuitBreakers_Recompiled.exe in that folder (it opens now).
explorer /select,"%CD%\build-release\CircuitBreakers_Recompiled.exe"
pause
exit /b 0

rem One line of packaging\kit\cmake_options.txt: "-D..." or "windows: -D...".
:kit_option
if "%~2"=="" (set "KIT_CMAKE=%KIT_CMAKE% --cmake-extra=%~1") else if /i "%~1"=="windows:" set "KIT_CMAKE=%KIT_CMAKE% --cmake-extra=%~2"
exit /b 0

:no_options
echo packaging\kit\cmake_options.txt is missing or empty: the kit is incomplete.
pause
exit /b 1
:no_disc
echo Disc not found: "%DISC%"
goto usage
:two_discs
echo Circuit Breakers has one disc: give one .cue file.
goto usage
:no_bios
echo BIOS not found: "%BIOS%"
goto usage
:usage
echo Usage: Build_From_Disc.cmd "C:\path\to\Circuit Breakers (USA).cue" ["C:\path\to\SCPH1001.BIN"]
pause
exit /b 2
:no_py
echo Python 3.11 or newer is required: https://www.python.org/downloads/windows/
echo Tick "Add python.exe to PATH" in the installer, then run this again.
echo (Or double-click CircuitBreakers.exe instead: its setup brings its own Python.)
pause
exit /b 2
:failed
echo.
echo The build failed. The messages above say which step stopped.
pause
exit /b 1
