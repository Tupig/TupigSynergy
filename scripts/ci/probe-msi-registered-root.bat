@echo off
setlocal EnableExtensions DisableDelayedExpansion
if /i not "%GITHUB_ACTIONS%"=="true" exit /b 2
if "%~1"=="" exit /b 2
cd /d "%~dp0..\.." || exit /b 1
set "input=%~f1"
set "test_root=%CD%\build\msi-root-probe"
set "report=%test_root%\report"
set "install_root=%ProgramFiles%\TuPig Synergy MSI No Argument Upgrade Test"
set "bin=%SystemRoot%\System32"
set "expected=de9367151620e2ebf807e191ea06fbdf155b4e752fba2147b2731b17d5f74a14"
if exist "%test_root%" exit /b 2
if exist "%install_root%" exit /b 2
"%bin%\sc.exe" query "TuPig Synergy" > nul 2>&1
if not "%ERRORLEVEL%"=="1060" exit /b 2
mkdir "%report%" || exit /b 1
cmake -E sha256sum "%input%" > "%report%\input.sha256" || exit /b 1
findstr /i /l /b /c:"%expected% " "%report%\input.sha256" > nul || exit /b 1
cl /nologo /EHsc /std:c++20 /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /Fo"%test_root%\root.obj" /Fe"%test_root%\root.exe" scripts\ci\probe-msi-registered-root.cpp msi.lib advapi32.lib > "%report%\build.log" 2>&1
if errorlevel 1 (
  type "%report%\build.log"
  exit /b 1
)
start "" /wait "%bin%\msiexec.exe" /i "%input%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%report%\legacy-install.log"
set "result=%ERRORLEVEL%"
>"%report%\legacy-exit.txt" echo %result%
if not "%result%"=="0" exit /b 1
"%test_root%\root.exe" "%install_root%" > "%report%\root-check.log" 2>&1
set "result=%ERRORLEVEL%"
type "%report%\root-check.log"
start "" /wait "%bin%\msiexec.exe" /x "%input%" /qn /norestart /L*v "%report%\legacy-remove.log"
if errorlevel 1 exit /b 1
exit /b %result%
