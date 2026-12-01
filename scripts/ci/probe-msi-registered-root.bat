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
set "clangcl="
for /f "delims=" %%C in ('where clang-cl') do if not defined clangcl set "clangcl=%%C"
if not defined clangcl exit /b 1
for %%C in ("%clangcl%") do set "llvm_bin=%%~dpC"
set "compiler_resources="
for /f "delims=" %%R in ('"%clangcl%" /clang:-print-resource-dir') do if not defined compiler_resources set "compiler_resources=%%R"
if not exist "%compiler_resources%\lib\windows\clang_rt.profile-x86_64.lib" exit /b 1
set "LIB=%compiler_resources%\lib\windows;%LIB%"
set "cov_reader=%ProgramFiles%\LLVM\bin\llvm-cov.exe"
if not exist "%cov_reader%" exit /b 1
"%clangcl%" /nologo /EHsc /std:c++20 /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /clang:-fprofile-instr-generate /clang:-fcoverage-mapping /c /Fo"%test_root%\root.obj" scripts\ci\probe-msi-registered-root.cpp > "%report%\build.log" 2>&1
if errorlevel 1 (
  type "%report%\build.log"
  exit /b 1
)
"%clangcl%" /nologo /MT /Fe"%test_root%\root.exe" "%test_root%\root.obj" /link msi.lib advapi32.lib clang_rt.profile-x86_64.lib >> "%report%\build.log" 2>&1
if errorlevel 1 (
  type "%report%\build.log"
  exit /b 1
)
start "" /wait "%bin%\msiexec.exe" /i "%input%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%report%\legacy-install.log"
set "result=%ERRORLEVEL%"
>"%report%\legacy-exit.txt" echo %result%
if not "%result%"=="0" exit /b 1
set "LLVM_PROFILE_FILE=%report%\entry-%%p-%%m.profraw"
set "probe_result=0"
call :run_protection_checks || set "probe_result=1"
start "" /wait "%bin%\msiexec.exe" /x "%input%" /qn /norestart /L*v "%report%\legacy-remove.log"
if errorlevel 1 exit /b 1
if not "%probe_result%"=="0" exit /b %probe_result%
pushd "%report%" || exit /b 1
for %%P in (entry-*.profraw) do if exist "%%P" >> profiles.rsp echo %%P
"%llvm_bin%llvm-profdata.exe" merge -sparse @profiles.rsp -o root.profdata || exit /b 1
"%cov_reader%" export --format=lcov "-object=%test_root%\root.obj" -instr-profile=root.profdata > root.lcov || exit /b 1
popd
exit /b 0

:run_protection_checks
"%test_root%\root.exe" "%install_root%" existing 1 > "%report%\stock-root.log" 2>&1 || exit /b 1
if exist "%install_root%-missing" exit /b 2
"%test_root%\root.exe" "%install_root%-missing" new 1 > "%report%\unused-root.log" 2>&1 || exit /b 1
call :negative direct "*S-1-5-32-545:(WD,AD)" || exit /b 1
call :negative inherited "*S-1-5-32-545:(OI)(CI)(IO)(WD,AD)" || exit /b 1
call :negative explicit-creator "*S-1-3-0:(OI)(CI)(IO)(WD,AD)" || exit /b 1
exit /b 0

:negative
set "control=%install_root%-%~1"
if exist "%control%" exit /b 2
mkdir "%control%" || exit /b 1
"%bin%\icacls.exe" "%control%" /setowner "*S-1-5-32-544" > "%report%\%~1-owner.txt" || exit /b 1
"%test_root%\root.exe" "%control%" existing 1 > "%report%\%~1-baseline.log" 2>&1 || exit /b 1
"%bin%\icacls.exe" "%control%" /grant "%~2" > "%report%\%~1-grant.txt" || exit /b 1
"%test_root%\root.exe" "%control%" existing 0 > "%report%\%~1.log" 2>&1 || exit /b 1
rd "%control%" || exit /b 1
exit /b 0
