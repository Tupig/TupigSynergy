@echo off
REM ============================================================================
REM  scripts\bootstrap-vcpkg.bat
REM
REM  Clones and bootstraps the repository-local vcpkg into vendor\vcpkg.
REM
REM  Self-contained by design:
REM    * no VCPKG_ROOT / no global vcpkg required
REM    * the pinned baseline is read from ..\vcpkg.json (single source of truth)
REM    * idempotent: safe to re-run
REM
REM  Compatible with both `cmd /c` and PowerShell invocation. ASCII-only on
REM  purpose so console code pages cannot corrupt output or parsing.
REM ============================================================================

setlocal disabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
set "REPO_ROOT=%SCRIPT_DIR%.."
set "VCPKG_DIR=%REPO_ROOT%\vendor\vcpkg"
set "MANIFEST=%REPO_ROOT%\vcpkg.json"
set "VCPKG_REPO=https://github.com/microsoft/vcpkg"

echo.
echo === vcpkg bootstrap ===

REM --- locate git -------------------------------------------------------------
where git >nul 2>&1
if errorlevel 1 (
    echo [ERROR] git not found in PATH.
    echo         Install Git for Windows: https://git-scm.com/download/win
    exit /b 1
)

REM --- read pinned baseline from vcpkg.json -----------------------------------
set "BASELINE="
for /f "tokens=2 delims=:," %%a in ('findstr /c:"builtin-baseline" "%MANIFEST%" 2^>nul') do set "BASELINE=%%a"
if defined BASELINE set "BASELINE=%BASELINE: =%"
if defined BASELINE set "BASELINE=%BASELINE:"=%"
if not defined BASELINE (
    echo [ERROR] "builtin-baseline" not found in vcpkg.json
    exit /b 1
)
echo Baseline (from vcpkg.json): %BASELINE%

REM --- initialize if absent --------------------------------------------------
REM Keep existing directories intact: they may contain dependency downloads.
if not exist "%VCPKG_DIR%\.git" (
    if exist "%VCPKG_DIR%" (
        echo [ERROR] vendor\vcpkg exists but has no .git entry. Its files were preserved.
        exit /b 1
    )
    git -c init.defaultBranch=master init -q "%VCPKG_DIR%" || exit /b 1
)

REM Never fall back to the parent repository if the local Git metadata is invalid.
git -C "%VCPKG_DIR%" --git-dir=.git rev-parse --git-dir >nul || exit /b 1
git -C "%VCPKG_DIR%" --git-dir=.git remote get-url origin >nul 2>&1
if errorlevel 1 (
    git -C "%VCPKG_DIR%" --git-dir=.git remote add origin "%VCPKG_REPO%" || exit /b 1
)

REM --- fetch only the pinned baseline; an interrupted fetch can be rerun -----
git -C "%VCPKG_DIR%" cat-file -e "%BASELINE%^{tree}" 2>nul
if errorlevel 1 (
    set "FETCH_OK="
    for /l %%i in (1,1,3) do (
        if not defined FETCH_OK (
            echo Fetching pinned baseline commit ... ^(attempt %%i/3^)
            git -C "%VCPKG_DIR%" fetch --depth 1 origin "%BASELINE%"
            if not errorlevel 1 (
                git -C "%VCPKG_DIR%" cat-file -e "%BASELINE%^{tree}" 2>nul
                if not errorlevel 1 set "FETCH_OK=1"
            )
        )
    )
    if not defined FETCH_OK (
        echo [ERROR] Failed to fetch baseline %BASELINE% after 3 attempts.
        exit /b 1
    )
)
git -C "%VCPKG_DIR%" checkout --quiet "%BASELINE%"
if errorlevel 1 (
    echo [ERROR] Failed to checkout baseline %BASELINE%
    exit /b 1
)

REM --- bootstrap the vcpkg tool ----------------------------------------------
REM Try downloading the vcpkg tool from GitHub up to three times.
if not exist "%VCPKG_DIR%\vcpkg.exe" (
    set "BOOTSTRAP_OK="
    for /l %%i in (1,1,3) do (
        if not defined BOOTSTRAP_OK (
            echo Bootstrapping vcpkg tool ... ^(attempt %%i/3^)
            pushd "%VCPKG_DIR%" || exit /b 1
            call ".\bootstrap-vcpkg.bat" -disableMetrics
            if not errorlevel 1 set "BOOTSTRAP_OK=1"
            popd
        )
    )
    if not defined BOOTSTRAP_OK (
        echo [ERROR] vcpkg bootstrap failed after 3 attempts.
        exit /b 1
    )
)

echo vcpkg ready: %VCPKG_DIR%
echo.

endlocal
exit /b 0
