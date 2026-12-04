@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions DisableDelayedExpansion

rem This fixture installs only the pinned historical MSI on a fresh disposable Windows host.
if /i not "%~1"=="--disposable" goto :usage
if "%~4"=="" goto :usage
if not "%~5"=="" goto :usage
set "msi=%~f2"
set "probe=%~f3"
set "evidence=%~f4"
if not exist "%msi%" goto :usage
if not exist "%probe%" goto :usage
if exist "%evidence%" goto :unsafe_host
set "system_bin=%SystemRoot%\System32"
set "install_root=%evidence%\installed-v213"
set "service_name=TuPig Synergy"
set "arp=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
set "stage=preflight"
set "fixture_failed="
set "failure_stage="
set "install_attempted="

if /i not "%OS%"=="Windows_NT" goto :unsafe_host
if not defined SystemRoot goto :unsafe_host
if /i not "%PROCESSOR_ARCHITECTURE%"=="AMD64" goto :unsafe_host
if not defined APPDATA goto :unsafe_host
if not defined LOCALAPPDATA goto :unsafe_host
if not defined PROGRAMDATA goto :unsafe_host
for %%F in ("%msi%") do if /i not "%%~xF"==".msi" goto :usage
if exist "%APPDATA%\TuPig Synergy" goto :unsafe_host
if exist "%LOCALAPPDATA%\TuPig Synergy" goto :unsafe_host
if exist "%PROGRAMDATA%\TuPig Synergy" goto :unsafe_host
"%system_bin%\fltmc.exe" >nul 2>&1
if errorlevel 1 goto :unsafe_host
"%system_bin%\sc.exe" query "%service_name%" >nul 2>&1
if not "%ERRORLEVEL%"=="1060" goto :unsafe_host
"%system_bin%\reg.exe" query "%arp%" /s /f "%service_name%" /d /e /reg:64 >nul 2>&1
if "%ERRORLEVEL%"=="0" goto :unsafe_host
"%system_bin%\tasklist.exe" /fi "IMAGENAME eq synergy-core.exe" /nh | "%system_bin%\findstr.exe" /i /l /c:"synergy-core.exe" >nul
if not errorlevel 1 goto :unsafe_host

mkdir "%evidence%" || exit /b 1
"%system_bin%\certutil.exe" -hashfile "%msi%" SHA256 > "%evidence%\msi-sha256.txt" || goto :failed
"%system_bin%\findstr.exe" /i /x /l /c:"302f4d45d0691de3cc60f7d63745e85afdee8c7f8bceced8d4d4a4a577b61b7b" "%evidence%\msi-sha256.txt" >nul || goto :failed

set "stage=install"
set "install_attempted=1"
start "" /wait "%system_bin%\msiexec.exe" /i "%msi%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%evidence%\install.log"
set "install_result=%ERRORLEVEL%"
>"%evidence%\install-exit-code.txt" echo %install_result%
if not "%install_result%"=="0" goto :failed

set "stage=payload"
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe synergy_2.1.13.exe) do if not exist "%install_root%\%%F" goto :failed
"%system_bin%\certutil.exe" -hashfile "%install_root%\synergy-core.exe" SHA256 > "%evidence%\installed-core-sha256.txt" || goto :failed
"%system_bin%\findstr.exe" /i /x /l /c:"78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b" "%evidence%\installed-core-sha256.txt" >nul || goto :failed

rem The MSI can register the historical service; stop it before one global close event is used.
set "stage=desktop_preflight"
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-after-install.txt" 2>&1
if errorlevel 1 goto :failed
"%system_bin%\sc.exe" stop "%service_name%" > "%evidence%\service-stop.txt" 2>&1
set /a stop_wait=0
:wait_for_service_stop
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-stopped-state.txt" 2>&1
"%system_bin%\findstr.exe" /i /l /c:"STOPPED" "%evidence%\service-stopped-state.txt" >nul && goto :probe
if %stop_wait% GEQ 20 goto :failed
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a stop_wait+=1
goto :wait_for_service_stop

:probe
"%system_bin%\tasklist.exe" /fi "IMAGENAME eq synergy-core.exe" /nh | "%system_bin%\findstr.exe" /i /l /c:"synergy-core.exe" >nul
if not errorlevel 1 goto :failed
set "stage=desktop_probe"
"%probe%" --disposable "%install_root%\synergy-core.exe" "%evidence%" > "%evidence%\desktop-observation.json"
set "probe_result=%ERRORLEVEL%"
>"%evidence%\probe-exit-code.txt" echo %probe_result%
if not "%probe_result%"=="0" goto :failed

:cleanup
if not defined install_attempted goto :failed_after_cleanup
set "stage=uninstall"
"%system_bin%\msiexec.exe" /x "%msi%" /qn /norestart /L*v "%evidence%\uninstall.log"
set "uninstall_result=%ERRORLEVEL%"
>"%evidence%\uninstall-exit-code.txt" echo %uninstall_result%
if not "%uninstall_result%"=="0" goto :failed_after_cleanup
set "stage=uninstall_verify"
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe synergy_2.1.13.exe) do if exist "%install_root%\%%F" goto :failed_after_cleanup
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-after-uninstall.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :failed_after_cleanup
if defined fixture_failed goto :failed_after_cleanup
>"%evidence%\scenario-result.txt" echo pass
echo PASS: pinned v2.1.13 desktop direct-core DPI observation and MSI cleanup completed.
exit /b 0

:failed
set "fixture_failed=1"
if not defined failure_stage set "failure_stage=%stage%"
>"%evidence%\scenario-result.txt" echo failure %failure_stage%
goto :cleanup

:failed_after_cleanup
if not defined failure_stage set "failure_stage=%stage%"
>"%evidence%\scenario-result.txt" echo failure %failure_stage%
echo ERROR: v2.1.13 desktop fixture failed during %failure_stage%. Evidence was retained.
exit /b 1

:unsafe_host
echo ERROR: requires an elevated, fresh disposable Windows host with no existing TuPig Synergy service.
exit /b 2

:usage
echo Usage: verify-windows-v213-desktop-dpi.bat --disposable ^<official-v2.1.13.msi^> ^<WindowsV213DesktopDpiProbe.exe^> ^<fresh-evidence-dir^>
exit /b 2
