@echo off
rem Builds buggy.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /DLIMITE=100 /DMINIMO=60 /I"%~dp0..\..\fcse-include" buggy.cpp /Fe:buggy.dll /link kernel32.lib
