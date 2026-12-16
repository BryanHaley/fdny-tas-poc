@echo off
rem Builds fdnytas (dinput8.dll) and copies it into the game folder.
rem Usage: build.bat [game folder]   (default: D:\Games\FDNY)
rem Needs: Visual Studio 2022 (C++), CMake 3.15+, Rust with the i686-pc-windows-msvc target.
setlocal
set GAMEDIR=%~1
if "%GAMEDIR%"=="" set GAMEDIR=D:\Games\FDNY
cd /d "%~dp0"

if not exist build\CMakeCache.txt (
	cmake -S . -B build -G "Visual Studio 17 2022" -A Win32 -DCMAKE_POLICY_VERSION_MINIMUM=3.5 || exit /b 1
)
cmake --build build --config Release || exit /b 1

if not exist "%GAMEDIR%\FDNYFirefighter.exe" (
	echo Game not found in "%GAMEDIR%"; built dll is build\Release\dinput8.dll
	exit /b 1
)
copy /y build\Release\dinput8.dll "%GAMEDIR%\dinput8.dll" >nul || exit /b 1
if not exist "%GAMEDIR%\tas" mkdir "%GAMEDIR%\tas"
echo Deployed to %GAMEDIR%\dinput8.dll
