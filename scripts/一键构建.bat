@echo off
REM ============================================================================
REM  One-click build for TuPig Synergy (Windows).
REM
REM  Double-click to prepare the toolchain and build:
REM    1. Install missing CMake, MSVC and Git tools (requires elevation).
REM    2. Bootstrap the repository-local vcpkg.
REM    3. Configure and build, reusing the local dependency cache.
REM
REM  ASCII-only batch script for cmd /c and PowerShell callers.
REM  Requests elevation when not running as administrator.
REM ============================================================================

setlocal disabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
REM 本脚本位于 scripts\，仓库根在上一级。
set "REPO_ROOT=%~dp0.."
set "SYNERGY_BUILD_ENTRY=%~f0"

echo.
echo ============================================================
echo   TuPig Synergy - One-click Build
echo ============================================================
echo.

REM --- 1. Request elevation for toolchain installation -----------------------
fltmc >nul 2>&1
if errorlevel 1 (
    if /i "%~1"=="--elevated" (
        echo [ERROR] Administrator check failed after elevation.
        exit /b 1
    )
    echo [INFO] Requesting administrator privileges...
    goto :request_elevation
)
echo [OK] Administrator ready
echo.

REM --- 2. Prepare the build environment -------------------------------------
echo ============================================================
echo   Step 1/2: Preparing build environment
echo ============================================================
call "%SCRIPT_DIR%setup.bat"
if errorlevel 1 (
    echo.
    echo [ERROR] Environment setup failed; see output above.
    pause
    exit /b 1
)
echo.

REM --- 3. Build with the local dependency cache ------------------------------
echo ============================================================
echo   Step 2/2: Building
echo ============================================================
call "%SCRIPT_DIR%build.bat" release
if errorlevel 1 (
    echo.
    echo [ERROR] Build failed; see output above.
    pause
    exit /b 1
)

echo.
echo ============================================================
echo   Build complete
echo ============================================================
echo   Output: build\bin\Release
echo.
echo   To build again: scripts\build.bat release
echo.
pause
endlocal
exit /b 0

:request_elevation
powershell -NoProfile -Command "try { $child = Start-Process -FilePath $env:SYNERGY_BUILD_ENTRY -ArgumentList '--elevated' -Verb RunAs -Wait -PassThru -ErrorAction Stop; exit $child.ExitCode } catch { Write-Error $_; exit 1 }"
exit /b %errorlevel%
