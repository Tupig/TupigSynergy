@echo off
setlocal
rem Verify extracted MSI and portable payloads without installing the service.
set "PACKAGE_BUILD=%~1"
if not defined PACKAGE_BUILD set "PACKAGE_BUILD=%~dp0..\..\build"
set "PACKAGE_VERSION_FILE=%PACKAGE_BUILD%\VERSION"
set "PACKAGE_EXPECTED_ARCH=%~2"
if not defined PACKAGE_EXPECTED_ARCH (
  echo ERROR: expected target architecture required: x64 or arm64.
  exit /b 1
)
if /i "%GITHUB_ACTIONS%"=="true" (
  if not defined PACKAGE_EXPECTED_VERSION (
    echo ERROR: GitHub package verification requires PACKAGE_EXPECTED_VERSION from get-version.
    exit /b 1
  )
  if not defined SYNERGY_CI_CMAKE (
    echo ERROR: SYNERGY_CI_CMAKE must point to the repository CMake executable.
    exit /b 1
  )
  if not exist "%SYNERGY_CI_CMAKE%" (
    echo ERROR: SYNERGY_CI_CMAKE does not exist.
    exit /b 1
  )
  python -c "import subprocess,sys; sys.exit(0 if subprocess.check_output([sys.argv[1],'--version'],text=True).splitlines()[0]=='cmake version 4.4.4' else 1)" "%SYNERGY_CI_CMAKE%" || (echo ERROR: repository CMake version must be 4.4.4. & exit /b 1)
  "%SYNERGY_CI_CMAKE%" "-DEXPECTED_ARCH=%PACKAGE_EXPECTED_ARCH%" "-DBUILD_DIR=%PACKAGE_BUILD%" "-DEXTERNAL_EXPECTED_VERSION=%PACKAGE_EXPECTED_VERSION%" -P "%~dp0verify-package-windows.cmake"
) else (
  cmake "-DEXPECTED_ARCH=%PACKAGE_EXPECTED_ARCH%" "-DBUILD_DIR=%PACKAGE_BUILD%" "-DEXPECTED_VERSION_FILE=%PACKAGE_VERSION_FILE%" "-DEXTERNAL_EXPECTED_VERSION=%PACKAGE_EXPECTED_VERSION%" -P "%~dp0verify-package-windows.cmake"
)
exit /b %ERRORLEVEL%
