@echo off
rem Builds luzglobal.dll (32-bit, Visual Studio 2022 Build Tools)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cd /d "%~dp0"
rem optional: regenerate the shader header (the generated luz_vs.h is included)
rem fxc /nologo /T vs_3_0 /E MainVS /O3 /Vn g_luz_vs /Fh luz_vs.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_juntar.h is included)
rem fxc /nologo /T ps_3_0 /E JuntarPS /O3 /Vn g_luz_juntar /Fh luz_juntar.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_arma.h is included)
rem fxc /nologo /T ps_3_0 /E ArmaPS /O3 /Vn g_luz_arma /Fh luz_arma.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_fxaa.h is included)
rem fxc /nologo /T ps_3_0 /E FxaaPS /O3 /Vn g_luz_fxaa /Fh luz_fxaa.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_molhado.h is included)
rem fxc /nologo /T ps_3_0 /E MolhadoPS /O3 /Vn g_luz_molhado /Fh luz_molhado.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_nitidez.h is included)
rem fxc /nologo /T ps_3_0 /E NitidezPS /O3 /Vn g_luz_nitidez /Fh luz_nitidez.h luzglobal.fx
rem optional: regenerate the shader header (the generated luz_somar.h is included)
rem fxc /nologo /T ps_3_0 /E SomarPS /O3 /Vn g_luz_somar /Fh luz_somar.h luzglobal.fx
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /I"%~dp0..\..\fcse-include" /I"%~dp0..\lanterna-sdk" luzglobal.cpp passes.cpp "%~dp0..\lanterna-sdk\engine\scene_depth.cpp" /Fe:luzglobal.dll /link kernel32.lib user32.lib
