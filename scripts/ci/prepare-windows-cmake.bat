@echo off
setlocal EnableExtensions EnableDelayedExpansion
if not defined GITHUB_PATH exit /b 1
if not defined GITHUB_ENV exit /b 1
for %%I in ("%~dp0..\..") do set "REPO_ROOT=%%~fI"
set "toolbin=%REPO_ROOT%\third_party\cmake\cmake-4.4.4-windows-x86_64\bin"
if not exist "%toolbin%\cmake.exe" exit /b 1
if not exist "%toolbin%\cpack.exe" exit /b 1
if not exist "%toolbin%\ctest.exe" exit /b 1
"%toolbin%\cmake.exe" --version || exit /b 1
"%toolbin%\cpack.exe" --version || exit /b 1
"%toolbin%\ctest.exe" --version || exit /b 1
python -c "import subprocess,sys; sys.exit(0 if subprocess.check_output([sys.argv[1],'--version'],text=True).splitlines()[0]=='cmake version 4.4.4' else 1)" "%toolbin%\cmake.exe" || exit /b 1
python -c "import subprocess,sys; sys.exit(0 if subprocess.check_output([sys.argv[1],'--version'],text=True).splitlines()[0]=='cpack version 4.4.4' else 1)" "%toolbin%\cpack.exe" || exit /b 1
python -c "import subprocess,sys; sys.exit(0 if subprocess.check_output([sys.argv[1],'--version'],text=True).splitlines()[0]=='ctest version 4.4.4' else 1)" "%toolbin%\ctest.exe" || exit /b 1
>>"%GITHUB_PATH%" echo %toolbin%
if errorlevel 1 exit /b 1
set "toolbin_slash=%toolbin:\=/%"
>>"%GITHUB_ENV%" echo SYNERGY_CI_CMAKE=%toolbin_slash%/cmake.exe
if errorlevel 1 exit /b 1
>>"%GITHUB_ENV%" echo SYNERGY_CI_CPACK=%toolbin_slash%/cpack.exe
if errorlevel 1 exit /b 1
>>"%GITHUB_ENV%" echo SYNERGY_CI_CTEST=%toolbin_slash%/ctest.exe
if errorlevel 1 exit /b 1
endlocal
exit /b 0
