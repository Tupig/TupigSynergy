@echo off
REM setup.bat
REM One-click environment setup for TuPig Synergy.
REM Installs CMake, MSVC Build Tools, Git via winget, then bootstraps vcpkg.
REM Must be run as Administrator.
REM Pure cmd batch - no PowerShell.

setlocal enabledelayedexpansion

echo.
echo ========================================
echo   TuPig Synergy - Environment Setup
echo ========================================
echo.

REM --- Check Administrator Privileges ---
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [ERROR] Administrator privileges required.
    echo.
    echo Please right-click this file and select "Run as administrator".
    echo Or open an elevated CMD and run: setup.bat
    echo.
    pause
    exit /b 1
)
echo [OK] Running as Administrator
echo.

REM --- Step 1: Check / Install CMake ---
echo [Step 1/4] Checking CMake...
where cmake >nul 2>&1
if %errorlevel% equ 0 (
    cmake --version | findstr /R "^cmake" >nul
    echo [OK] CMake found
    goto :check_msvc
)
echo CMake not found. Installing via winget...
winget install Kitware.CMake --accept-package-agreements --accept-source-agreements
if %errorlevel% neq 0 (
    echo [ERROR] CMake installation failed (error %errorlevel%)
    echo Please install manually: https://cmake.org/download/
    pause
    exit /b 1
)
REM Refresh PATH
REM Derive from %ProgramFiles% rather than a literal "C:\..." so this still
REM works when the system drive is not C:.
set "PATH=%PATH%;%ProgramFiles%\CMake\bin"
where cmake >nul 2>&1
if %errorlevel% neq 0 (
    echo [WARNING] CMake installed but not in PATH. Please restart terminal.
    echo Manual path: %ProgramFiles%\CMake\bin
)
echo [OK] CMake installed
echo.

:check_msvc
REM --- Step 2: Check / Install MSVC Build Tools ---
echo [Step 2/4] Checking MSVC Build Tools...
where cl >nul 2>&1
if %errorlevel% equ 0 (
    echo [OK] MSVC compiler found
    goto :check_git
)
echo MSVC Build Tools not found. Installing via winget...
echo.
REM 自动带上 "Desktop development with C++" 工作负载，用户无需手动勾选。
REM --override 传入 VSLayout 参数；已安装时 winget 会直接返回成功。
winget install Microsoft.VisualStudio.2022.BuildTools ^
    --accept-package-agreements --accept-source-agreements ^
    --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
if %errorlevel% neq 0 (
    echo [WARN] 首次安装失败，重试一次 / retrying once...
    winget install Microsoft.VisualStudio.2022.BuildTools ^
        --accept-package-agreements --accept-source-agreements ^
        --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
)
REM 无论是否刚装好，刷新 PATH 让 cl.exe 立即可见
call :refresh_vs_path
where cl >nul 2>&1
if %errorlevel% neq 0 (
    echo [ERROR] MSVC 编译器仍不可用。请安装 Visual Studio Build Tools 并勾选
    echo         "使用 C++ 的桌面开发" 工作负载，然后重新运行本脚本。
    echo [ERROR] MSVC C++ toolset still unavailable. Install "Desktop development
    echo         with C++" workload, then re-run this script.
    pause
    exit /b 1
)
echo [OK] MSVC Build Tools ready
echo.
goto :check_git

:refresh_vs_path
REM 通过 vswhere 找到最新 VS 安装，把 VC Tools 的 bin 目录加入 PATH。
REM 这样同一个 cmd 会话里无需重启就能找到 cl.exe。
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "!VSWHERE!" exit /b 0
for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH exit /b 0
if exist "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" (
    call "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
)
exit /b 0

:check_git
REM --- Step 3: Check / Install Git ---
echo [Step 3/4] Checking Git...
where git >nul 2>&1
if %errorlevel% equ 0 (
    echo [OK] Git found
    goto :bootstrap_vcpkg
)
echo Git not found. Installing via winget...
winget install Git.Git --accept-package-agreements --accept-source-agreements
if %errorlevel% neq 0 (
    echo [ERROR] Git installation failed (error %errorlevel%)
    echo Please install manually: https://git-scm.com/download/win
    pause
    exit /b 1
)
REM Refresh PATH (see the CMake step for why %ProgramFiles% and not a literal path)
set "PATH=%PATH%;%ProgramFiles%\Git\cmd"
echo [OK] Git installed
echo.

:bootstrap_vcpkg
REM --- Step 4: Bootstrap vcpkg ---
echo [Step 4/4] Bootstrapping vcpkg...
call "%~dp0scripts\bootstrap-vcpkg.bat"
if %errorlevel% neq 0 (
    echo [ERROR] vcpkg bootstrap failed
    pause
    exit /b 1
)
echo.

REM --- Done ---
echo ========================================
echo   Environment Setup Complete
echo ========================================
echo.
echo Next steps:
echo   scripts\build.bat release
echo.
echo Advanced equivalent:
echo   cmake --preset windows-msvc-release
echo   cmake --build build --config Release
echo.
echo Output: build\bin\Release\synergy_^<version^>.exe (GUI)
echo         build\bin\Release\synergy-core.exe        (core)
echo         build\bin\Release\synergy-daemon.exe      (daemon)
echo.

endlocal
