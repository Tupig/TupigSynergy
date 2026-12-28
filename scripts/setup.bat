@echo off
REM setup.bat
REM One-click environment setup for TuPig Synergy.
REM Installs CMake, MSVC Build Tools, Git via winget, then bootstraps vcpkg.
REM Must be run as Administrator.
REM Pure cmd batch - no PowerShell.

setlocal disabledelayedexpansion

echo.
echo ========================================
echo   TuPig Synergy - Environment Setup
echo ========================================
echo.

REM --- Check Administrator Privileges ---
fltmc >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Administrator privileges required.
    echo.
    echo Please right-click this file and select "Run as administrator".
    echo Or open an elevated CMD and run: scripts\setup.bat
    echo.
    pause
    exit /b 1
)
echo [OK] Running as Administrator
echo.

REM --- Step 1: Check / Install CMake ---
echo [Step 1/4] Checking CMake...
call :check_cmake
if errorlevel 1 if exist "%ProgramFiles%\CMake\bin\cmake.exe" (
    set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
    call :check_cmake
)
if not errorlevel 1 (
    echo [OK] CMake can read the project presets
    goto :check_msvc
)
where cmake >nul 2>&1
if errorlevel 1 (
    echo CMake not found. Installing via winget...
    winget install --id Kitware.CMake --exact --accept-package-agreements --accept-source-agreements
) else (
    echo CMake cannot read the project presets. Upgrading via winget...
    winget upgrade --id Kitware.CMake --exact --accept-package-agreements --accept-source-agreements
)
if %errorlevel% neq 0 (
    echo [ERROR] CMake installation failed (error %errorlevel%)
    echo Please install manually: https://cmake.org/download/
    pause
    exit /b 1
)
REM Refresh PATH
REM Derive from %ProgramFiles% rather than a literal "C:\..." so this still
REM works when the system drive is not C:.
if exist "%ProgramFiles%\CMake\bin\cmake.exe" set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
call :check_cmake
if errorlevel 1 (
    echo [ERROR] CMake still cannot read the project presets.
    exit /b 1
)
echo [OK] CMake can read the project presets
echo.
goto :check_msvc

:check_cmake
pushd "%~dp0.." || exit /b 1
cmake --list-presets >nul 2>&1
set "CMAKE_CHECK_RC=%errorlevel%"
popd
exit /b %CMAKE_CHECK_RC%

:check_msvc
setlocal enabledelayedexpansion
REM --- Step 2: Check / Install MSVC Build Tools ---
echo [Step 2/4] Checking MSVC Build Tools...
call :refresh_vs_path
if not errorlevel 1 (
    echo [OK] MSVC compiler found
    goto :check_git
)
if defined VSWHERE (
    set "BUILD_TOOLS_PATH="
    for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products Microsoft.VisualStudio.Product.BuildTools -version 17.0 -property installationPath`) do set "BUILD_TOOLS_PATH=%%i"
    if defined BUILD_TOOLS_PATH goto :modify_msvc
)
echo MSVC Build Tools not found. Installing via winget...
echo.
REM Select the Desktop development with C++ workload automatically.
winget install Microsoft.VisualStudio.2022.BuildTools ^
    --accept-package-agreements --accept-source-agreements ^
    --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
if %errorlevel% neq 0 (
    echo [WARN] First install attempt failed; retrying once...
    winget install Microsoft.VisualStudio.2022.BuildTools ^
        --accept-package-agreements --accept-source-agreements ^
        --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
)
goto :verify_msvc

:modify_msvc
for %%i in ("!VSWHERE!") do set "VS_INSTALLER=%%~dpiSetup.exe"
if not exist "!VS_INSTALLER!" (
    echo [ERROR] Visual Studio Installer not found: "!VS_INSTALLER!"
    exit /b 1
)
echo Adding the C++ workload to the existing Build Tools instance...
start "" /wait "!VS_INSTALLER!" modify --installPath "!BUILD_TOOLS_PATH!" --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --quiet --norestart
if errorlevel 1 (
    echo [ERROR] Visual Studio Installer returned !errorlevel!.
    exit /b 1
)

:verify_msvc
call :refresh_vs_path
if errorlevel 1 (
    echo [ERROR] MSVC C++ toolset still unavailable. Install the
    echo         "Desktop development with C++" workload, then re-run this script.
    pause
    exit /b 1
)
echo [OK] MSVC Build Tools ready
echo.
goto :check_git

:refresh_vs_path
REM Use vswhere to find the latest VS installation and activate its tools.
REM This makes cl.exe available without restarting the current cmd session.
set "VSWHERE="
if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not defined VSWHERE if exist "%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not defined VSWHERE if exist "%SystemDrive%\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" set "VSWHERE=%SystemDrive%\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if not defined VSWHERE if exist "%SystemDrive%\Program Files\Microsoft Visual Studio\Installer\vswhere.exe" set "VSWHERE=%SystemDrive%\Program Files\Microsoft Visual Studio\Installer\vswhere.exe"
if not defined VSWHERE exit /b 1
set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH exit /b 1
if not exist "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" exit /b 1
call "!VSPATH!\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 exit /b 1
where cl >nul 2>&1
exit /b %errorlevel%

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
setlocal disabledelayedexpansion
call "%~dp0bootstrap-vcpkg.bat"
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
