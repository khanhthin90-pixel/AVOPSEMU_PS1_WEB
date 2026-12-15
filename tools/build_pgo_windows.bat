@echo off
rem PGO build of AVOPSEMU.exe. Run from "x64 Native Tools Command Prompt for VS".
rem Needs cmake, ninja and QT_ROOT_DIR (same as the windows-release preset).
setlocal
cd /d "%~dp0.."
where cl >nul 2>nul || (echo Open the x64 Native Tools Command Prompt first. & exit /b 1)
if "%QT_ROOT_DIR%"=="" (echo Set QT_ROOT_DIR to your Qt msvc x64 folder. & exit /b 1)
set "OUT=build\windows-pgo"

cmake -S . -B "%OUT%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DAVOPSEMU_QT=ON -DCMAKE_PREFIX_PATH="%QT_ROOT_DIR%" -DAVOPSEMU_PGO=GENERATE || exit /b 1
cmake --build "%OUT%" --target avopsemu_qt || exit /b 1
del /q "%OUT%\*.pgc" 2>nul

echo.
echo TRAINING: boot the BIOS, play GTA 2 for a few minutes (menu and gameplay), then close the emulator normally.
set "PATH=%QT_ROOT_DIR%\bin;%PATH%"
start "" /wait "%OUT%\AVOPSEMU.exe"
if not exist "%OUT%\*.pgc" (echo No .pgc profile was written. PGO build aborted. & exit /b 1)

cmake -S . -B "%OUT%" -DAVOPSEMU_PGO=USE || exit /b 1
cmake --build "%OUT%" --target avopsemu_qt || exit /b 1
echo.
echo Done: %OUT%\AVOPSEMU.exe
