@echo off
rem Builds imagem.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /I"%~dp0..\..\fcse-include" imagem.cpp /Fe:imagem.dll /link kernel32.lib user32.lib
