@echo off
rem Builds maos.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /DNOMINMAX /I"%~dp0..\..\fcse-include" maos.cpp /Fe:maos.dll /link kernel32.lib
