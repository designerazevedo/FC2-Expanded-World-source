@echo off
rem Builds lanterna.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
rem optional: regenerate the shader header (the generated facho_ps.h is included)
rem fxc /nologo /T ps_3_0 /E MainPS /O3 /Vn g_facho_ps /Fh facho_ps.h facho.fx
rem optional: regenerate the shader header (the generated lente_ps.h is included)
rem fxc /nologo /T ps_3_0 /E LentePS /O3 /Vn g_lente_ps /Fh lente_ps.h facho.fx
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /I"%~dp0..\..\fcse-include" /I"%~dp0..\lanterna-sdk" lanterna.cpp "%~dp0..\lanterna-sdk\grass_spot_light.cpp" "%~dp0..\lanterna-sdk\engine\sky_pass.cpp" "%~dp0..\lanterna-sdk\engine\scene_depth.cpp" "%~dp0..\lanterna-sdk\engine\ray.cpp" /Fe:lanterna.dll /link kernel32.lib user32.lib
