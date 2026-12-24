@echo off
rem Builds the 8 Expanded World plugins and CombatOverhaul.dll (32-bit). Needs Visual Studio 2022 Build Tools (C++ x86, CMake).
cmd /c ""%~dp0plugins\berserker\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\buggy\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\imagem\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\lanterna\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\maos\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\mundo\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\neon\build.cmd"" || exit /b 1
cmd /c ""%~dp0plugins\sangue\build.cmd"" || exit /b 1
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0combat-overhaul\build.ps1" || exit /b 1
echo All built.
