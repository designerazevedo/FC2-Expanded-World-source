@echo off
rem Builds neon.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
rem optional: regenerate the shader header (the generated neon_vs.h is included)
rem fxc /nologo /T vs_3_0 /E MainVS /O3 /Vn g_neon_vs /Fh neon_vs.h neon.fx
rem optional: regenerate the shader header (the generated neon_ps.h is included)
rem fxc /nologo /T ps_3_0 /E MainPS /O3 /Vn g_neon_ps /Fh neon_ps.h neon.fx
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /I"%~dp0..\..\fcse-include" /I"%~dp0..\lanterna-sdk" neon.cpp "%~dp0..\lanterna-sdk\engine\sky_pass.cpp" "%~dp0..\lanterna-sdk\engine\scene_depth.cpp" /Fe:neon.dll /link kernel32.lib user32.lib
