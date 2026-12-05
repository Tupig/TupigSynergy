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
if exist "%evidence%" goto :evidence_exists
mkdir "%evidence%" || goto :evidence_create_failed
set "install_root=%evidence%\installed-v213"
set "service_name=TuPig Synergy"
set "arp=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
set "stage=preflight"
set "fixture_failed="
set "failure_stage="
set "install_attempted="
set "preflight_reason="

rem Capture the exact precondition that rejects the host before any MSI transaction.
if /i not "%OS%"=="Windows_NT" goto :preflight_os
if not defined SystemRoot goto :preflight_system_root
if /i not "%PROCESSOR_ARCHITECTURE%"=="AMD64" goto :preflight_architecture
if not defined APPDATA goto :preflight_appdata
if not defined LOCALAPPDATA goto :preflight_local_appdata
if not defined PROGRAMDATA goto :preflight_programdata
set "system_bin=%SystemRoot%\System32"
for %%F in ("%msi%") do if /i not "%%~xF"==".msi" goto :usage
>"%evidence%\preflight-environment.txt" echo OS=%OS%
>>"%evidence%\preflight-environment.txt" echo PROCESSOR_ARCHITECTURE=%PROCESSOR_ARCHITECTURE%
>>"%evidence%\preflight-environment.txt" echo APPDATA=%APPDATA%
>>"%evidence%\preflight-environment.txt" echo LOCALAPPDATA=%LOCALAPPDATA%
>>"%evidence%\preflight-environment.txt" echo PROGRAMDATA=%PROGRAMDATA%

if exist "%APPDATA%\TuPig Synergy" goto :preflight_appdata_present
>"%evidence%\preflight-appdata.txt" echo pass
if exist "%LOCALAPPDATA%\TuPig Synergy" goto :preflight_local_appdata_present
>"%evidence%\preflight-local-appdata.txt" echo pass
if exist "%PROGRAMDATA%\TuPig Synergy" goto :preflight_programdata_present
>"%evidence%\preflight-programdata.txt" echo pass

"%system_bin%\fltmc.exe" > "%evidence%\preflight-elevation.txt" 2>&1
set "elevation_rc=%ERRORLEVEL%"
if "%elevation_rc%"=="0" goto :preflight_elevation_ok
set "preflight_reason=elevation_exit_%elevation_rc%"
goto :preflight_failed
:preflight_elevation_ok
>"%evidence%\preflight-elevation-result.txt" echo pass

"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\preflight-service.txt" 2>&1
set "service_rc=%ERRORLEVEL%"
if "%service_rc%"=="1060" goto :preflight_service_ok
set "preflight_reason=service_query_exit_%service_rc%"
goto :preflight_failed
:preflight_service_ok
>"%evidence%\preflight-service-result.txt" echo pass 1060

"%system_bin%\reg.exe" query "%arp%" /s /f "%service_name%" /d /e /reg:64 > "%evidence%\preflight-arp.txt" 2>&1
set "arp_rc=%ERRORLEVEL%"
if "%arp_rc%"=="0" goto :preflight_arp_present
if "%arp_rc%"=="1" goto :preflight_arp_ok
set "preflight_reason=arp_query_exit_%arp_rc%"
goto :preflight_failed
:preflight_arp_present
set "preflight_reason=arp_entries_present"
goto :preflight_failed
:preflight_arp_ok
>"%evidence%\preflight-arp-result.txt" echo pass 1

"%system_bin%\tasklist.exe" /fi "IMAGENAME eq synergy-core.exe" /nh > "%evidence%\preflight-process.txt" 2>&1
set "tasklist_rc=%ERRORLEVEL%"
if not "%tasklist_rc%"=="0" goto :preflight_tasklist_failed
"%system_bin%\findstr.exe" /i /l /c:"synergy-core.exe" "%evidence%\preflight-process.txt" > "%evidence%\preflight-process-match.txt" 2>&1
set "findstr_rc=%ERRORLEVEL%"
if "%findstr_rc%"=="0" goto :preflight_process_present
if "%findstr_rc%"=="1" goto :preflight_process_ok
set "preflight_reason=process_match_exit_%findstr_rc%"
goto :preflight_failed
:preflight_tasklist_failed
set "preflight_reason=tasklist_exit_%tasklist_rc%"
goto :preflight_failed
:preflight_process_present
set "preflight_reason=synergy_core_process_present"
goto :preflight_failed
:preflight_process_ok
>"%evidence%\preflight-process-result.txt" echo pass 1
>"%evidence%\preflight-result.txt" echo pass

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

:preflight_os
set "preflight_reason=os_not_windows_nt"
goto :preflight_failed
:preflight_system_root
set "preflight_reason=system_root_missing"
goto :preflight_failed
:preflight_architecture
set "preflight_reason=processor_architecture_not_amd64"
goto :preflight_failed
:preflight_appdata
set "preflight_reason=appdata_missing"
goto :preflight_failed
:preflight_local_appdata
set "preflight_reason=local_appdata_missing"
goto :preflight_failed
:preflight_programdata
set "preflight_reason=programdata_missing"
goto :preflight_failed
:preflight_appdata_present
set "preflight_reason=appdata_directory_present"
goto :preflight_failed
:preflight_local_appdata_present
set "preflight_reason=local_appdata_directory_present"
goto :preflight_failed
:preflight_programdata_present
set "preflight_reason=programdata_directory_present"
goto :preflight_failed
:preflight_failed
>"%evidence%\preflight-result.txt" echo fail %preflight_reason%
>"%evidence%\scenario-result.txt" echo failure preflight
echo ERROR: preflight failed: %preflight_reason%.
exit /b 2

:evidence_exists
echo ERROR: evidence path already exists: %evidence%.
exit /b 2

:evidence_create_failed
echo ERROR: cannot create evidence directory: %evidence%.
exit /b 1

:usage
echo Usage: verify-windows-v213-desktop-dpi.bat --disposable ^<official-v2.1.13.msi^> ^<WindowsV213DesktopDpiProbe.exe^> ^<fresh-evidence-dir^>
exit /b 2
