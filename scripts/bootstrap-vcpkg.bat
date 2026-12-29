@echo off
REM ============================================================================
REM  scripts\bootstrap-vcpkg.bat
REM
REM  Verifies the repository-local vcpkg in third_party\vcpkg.
REM
REM  Self-contained by design:
REM    * no VCPKG_ROOT / no global vcpkg required
REM    * the tool and the port tree ship inside the repository, so the build
REM      never downloads them
REM    * the pinned baseline is read from ..\vcpkg.json (single source of truth)
REM    * idempotent: safe to re-run
REM
REM  Compatible with both `cmd /c` and PowerShell invocation. ASCII-only on
REM  purpose so console code pages cannot corrupt output or parsing.
REM ============================================================================

setlocal disabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
set "REPO_ROOT=%SCRIPT_DIR%.."
set "VCPKG_DIR=%REPO_ROOT%\third_party\vcpkg"
set "MANIFEST=%REPO_ROOT%\vcpkg.json"

echo.
echo === vcpkg preparation ===

REM --- the tool and the port tree ship inside the repository ------------------
if not exist "%VCPKG_DIR%\vcpkg.exe" (
    echo [ERROR] third_party\vcpkg\vcpkg.exe is missing.
    echo         The repository must carry the vcpkg tool so a build needs no download.
    exit /b 1
)
if not exist "%VCPKG_DIR%\scripts\buildsystems\vcpkg.cmake" (
    echo [ERROR] third_party\vcpkg\scripts\buildsystems\vcpkg.cmake is missing.
    echo         The repository must carry the vcpkg port tree.
    exit /b 1
)
if not exist "%VCPKG_DIR%\.vcpkg-root" (
    echo [ERROR] third_party\vcpkg\.vcpkg-root is missing.
    echo         The vcpkg toolchain locates its root through that marker.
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

echo [OK] vcpkg ready: %VCPKG_DIR%
echo.

endlocal
exit /b 0
