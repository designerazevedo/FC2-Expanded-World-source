@echo off

rem Builds sangue.dll (32-bit, Visual Studio 2022 Build Tools)

call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1

cd /d "%~dp0"

cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /DNOMINMAX /I"%~dp0..\..\fcse-include" /I"%~dp0..\..\combat-overhaul\src" sangue.cpp "%~dp0..\..\combat-overhaul\src\engine\bullets.cpp" "%~dp0..\..\combat-overhaul\src\engine\damage.cpp" "%~dp0..\..\combat-overhaul\src\engine\game.cpp" impacts_ew.cpp "%~dp0..\..\combat-overhaul\src\engine\ray.cpp" /Fe:sangue.dll /link kernel32.lib user32.lib

