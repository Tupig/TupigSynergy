@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0..\.." || exit /b 1
set "report=%CD%\build\dpi-native-report"
set "manifest=src/apps/synergy-core/synergy-core.exe.manifest"
if exist "%report%" exit /b 2
mkdir "%report%" || exit /b 1
git show "4c29fc7cf8b2c1dac41e921f41d69af951ef6eae:%manifest%" > "%report%\before.manifest" || exit /b 1
copy /y "%manifest:/=\%" "%report%\after.manifest" > nul || exit /b 1
cl /nologo /EHsc /W4 /WX /MT /std:c++20 /D_WIN32_WINNT=0x0A00 /c /Fo"%report%\probe.obj" scripts\ci\probe-windows-dpi.cpp > "%report%\build.log" 2>&1
if errorlevel 1 (
  type "%report%\build.log"
  exit /b 1
)
call :probe before v1 || exit /b 1
call :probe after v2 || exit /b 1
type "%report%\before.log" "%report%\after.log"
exit /b 0

:probe
link /nologo /MANIFEST:EMBED /MANIFESTINPUT:"%report%\%~1.manifest" /OUT:"%report%\%~1.exe" "%report%\probe.obj" user32.lib > "%report%\%~1-link.log" 2>&1
if errorlevel 1 (
  type "%report%\%~1-link.log"
  exit /b 1
)
"%report%\%~1.exe" "%~2" > "%report%\%~1.log" 2>&1
if errorlevel 1 (
  type "%report%\%~1.log"
  exit /b 1
)
exit /b 0
