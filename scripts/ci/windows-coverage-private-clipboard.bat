@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions DisableDelayedExpansion
if not "%~1"=="--hosted-private-clipboard" exit /b 1
if not "%~2"=="" exit /b 1

set "build=%CD%\build-coverage"
set "public=%build%\clipboard-coverage"
set "private=%build%\clipboard-coverage-private-work"
if exist "%public%" exit /b 1
if exist "%private%" exit /b 1
mkdir "%public%" || exit /b 1
>"%public%\result.txt" echo status=incomplete

set "stage=host"
if not "%GITHUB_EVENT_NAME%"=="workflow_dispatch" goto :failed
if /i not "%RUNNER_OS%"=="Windows" goto :failed
if /i not "%RUNNER_ARCH%"=="X64" goto :failed
if /i not "%RUNNER_ENVIRONMENT%"=="github-hosted" goto :failed
mkdir "%private%" || goto :failed

set "stage=baseline"
if not exist "%build%\coverage\merged.profdata" goto :failed

set "stage=configuration"
findstr /x /c:"SYNERGY_ENABLE_INTERACTIVE_TESTS:BOOL=OFF" "%build%\CMakeCache.txt" >nul || goto :failed
set "clang="
for /f "tokens=1,* delims==" %%A in ('findstr /b /c:"CMAKE_CXX_COMPILER:" "%build%\CMakeCache.txt"') do set "clang=%%B"
if not exist "%clang%" goto :failed
for %%B in ("%clang%") do set "profdata=%%~dpBllvm-profdata.exe"
set "reader=%ProgramFiles%\LLVM\bin\llvm-cov.exe"
if not exist "%profdata%" goto :failed
if not exist "%reader%" goto :failed
set "resource="
for /f "delims=" %%R in ('"%clang%" /clang:-print-resource-dir') do set "resource=%%R"
if not defined resource goto :failed
if not exist "%resource%\lib\windows\clang_rt.profile-x86_64.lib" goto :failed
set "LIB=%resource%\lib\windows;%LIB%"

set "stage=objects_before_build"
call :check_objects || goto :failed
set "stage=probe_build"
cmake --build "%build%" --target WindowsPrivateClipboardProbe --parallel 4 > "%private%\build.txt" 2>&1 || goto :failed
set "stage=objects_after_build"
call :check_objects || goto :failed

set "stage=probe_run"
set "LLVM_PROFILE_FILE=%private%\clipboard-native-%%p-%%m.profraw"
"%build%\src\unittests\platform\WindowsPrivateClipboardProbe.exe" --disposable-private-clipboard > "%private%\probe.txt" 2>&1
set "probe_exit=%ERRORLEVEL%"
>>"%public%\result.txt" echo probe_exit=%probe_exit%
if not "%probe_exit%"=="0" goto :failed
findstr /x /c:"PASS: private station, clipboard and cleanup verified" "%private%\probe.txt" >nul || goto :failed

set "stage=profiles"
if not exist "%private%\clipboard-native-*.profraw" goto :failed
set "stage=export"
cmake "-DCOVERAGE_BUILD=%build%" "-DCOV_READER=%reader%" "-DPROFILE_TOOL=%profdata%" -DMODE=export -P "%~dp0windows-coverage-private-clipboard.cmake" > "%private%\export.txt" 2>&1 || goto :failed

set "stage=publish"
for %%F in (summary.txt objects.tsv line-delta.tsv clipboard-only.profdata merged-entry-clipboard.profdata) do (
  copy /y "%private%\%%F" "%public%\%%F" >nul || goto :failed
)
copy /y "%private%\clipboard-native-*.profraw" "%public%\" >nul || goto :failed
>"%public%\result.txt" echo status=passed
>>"%public%\result.txt" echo probe_exit=0
exit /b 0

:check_objects
cmake "-DCOVERAGE_BUILD=%build%" -DMODE=verify -P "%~dp0windows-coverage-private-clipboard.cmake" > "%private%\objects-check.txt" 2>&1
exit /b %ERRORLEVEL%

:failed
>"%public%\result.txt" echo status=failed
>>"%public%\result.txt" echo stage=%stage%
if defined probe_exit >>"%public%\result.txt" echo probe_exit=%probe_exit%
exit /b 1
