@echo off
rem Builds berserker.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /DNOMINMAX /I"%~dp0..\..\fcse-include" /I"%~dp0..\..\combat-overhaul\src" berserker.cpp civis.cpp corpos.cpp "%~dp0..\..\combat-overhaul\src\engine\shooting.cpp" "%~dp0..\..\combat-overhaul\src\engine\game.cpp" "%~dp0..\..\combat-overhaul\src\engine\bullets.cpp" "%~dp0..\..\combat-overhaul\src\engine\ray.cpp" /Fe:berserker.dll /link kernel32.lib user32.lib
