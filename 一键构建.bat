@echo off
REM ============================================================================
REM  一键构建.bat  --  One-click build for TuPig Synergy (Windows)
REM
REM  这个脚本把"环境准备 + 构建"合成一步，用户双击即可：
REM    1. 检查并自动安装缺失的工具链（CMake / MSVC / Git），需要管理员权限
REM    2. 引导仓库内 vcpkg（首次约 63MB，之后复用）
REM    3. 配置并编译（依赖走本地二进制缓存，第二次起秒级复用）
REM
REM  纯 cmd 批处理，兼容 cmd /c 与 PowerShell 调用；ASCII 之外只用于注释。
REM  非管理员运行时会自动请求提权（UAC）。
REM ============================================================================

setlocal enabledelayedexpansion

set "SCRIPT_DIR=%~dp0"
set "REPO_ROOT=%SCRIPT_DIR%."

echo.
echo ============================================================
echo   TuPig Synergy - One-click Build / 一键构建
echo ============================================================
echo.

REM --- 1. 管理员权限：需要装工具链时提权 -------------------------------------
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo [INFO] 需要管理员权限来安装工具链，正在请求提权...
    echo [INFO] Requesting administrator privileges...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b 0
)
echo [OK] 管理员权限已就绪 / Administrator ready
echo.

REM --- 2. 环境准备（幂等：已装的会跳过）-------------------------------------
echo ============================================================
echo   Step 1/2: 准备构建环境 / Preparing build environment
echo ============================================================
call "%SCRIPT_DIR%setup.bat"
if errorlevel 1 (
    echo.
    echo [ERROR] 环境准备失败，请查看上方输出。
    echo [ERROR] Environment setup failed; see output above.
    pause
    exit /b 1
)
echo.

REM --- 3. 构建（依赖缓存：第二次起极快）-------------------------------------
echo ============================================================
echo   Step 2/2: 构建 / Building
echo ============================================================
call "%SCRIPT_DIR%scripts\build.bat" release
if errorlevel 1 (
    echo.
    echo [ERROR] 构建失败，请查看上方输出。
    echo [ERROR] Build failed; see output above.
    pause
    exit /b 1
)

echo.
echo ============================================================
echo   构建完成 / Build complete
echo ============================================================
echo   输出目录 / Output: build\bin\Release
echo.
echo   以后再次构建只需运行：scripts\build.bat release
echo   (依赖已缓存，第二次起很快 / dependencies cached, fast on re-run)
echo.
pause
endlocal
exit /b 0
