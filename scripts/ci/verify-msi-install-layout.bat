@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions DisableDelayedExpansion

rem Run only on a disposable Windows test host with a trusted build artifact.
if /i not "%~1"=="--disposable" goto :usage
if "%~4"=="" goto :usage
if not "%~5"=="" goto :usage
set "package_dir=%~f2"
set "install_root=%~f3"
set "evidence=%~f4"
set "system_bin=%SystemRoot%\System32"
set "service_name=TuPig Synergy"
set "arp=HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
set "package="
set "stage=preflight"
for %%F in ("%package_dir%\*.msi") do if exist "%%~fF" (
    if defined package goto :usage
    set "package=%%~fF"
)
if not defined package goto :usage
if exist "%install_root%" goto :unsafe_host
if exist "%evidence%" goto :unsafe_host
"%system_bin%\sc.exe" query "%service_name%" >nul 2>&1
if not "%ERRORLEVEL%"=="1060" goto :unsafe_host
"%system_bin%\reg.exe" query "%arp%" /s /f "%service_name%" /d /e /reg:64 >nul 2>&1
if "%ERRORLEVEL%"=="0" goto :unsafe_host
"%system_bin%\fltmc.exe" >nul 2>&1
if errorlevel 1 goto :unsafe_host

mkdir "%evidence%" || exit /b 1
set "stage=install"
start "" /wait "%system_bin%\msiexec.exe" /i "%package%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%evidence%\install.log"
if errorlevel 1 goto :failed
set "stage=payload"
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe uninstall.exe) do (
    if not exist "%install_root%\bin\%%F" goto :failed
)
if exist "%install_root%\synergy.exe" goto :failed
if not exist "%install_root%\licenses\LICENSE" goto :failed
set "stage=service"
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\service.txt" || goto :failed
"%system_bin%\find.exe" /i "%install_root%\bin\synergy-daemon.exe" "%evidence%\service.txt" >nul || goto :failed
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-state.txt" || goto :failed
"%system_bin%\findstr.exe" /r /c:": *4 " "%evidence%\service-state.txt" >nul || goto :failed
set "stage=log"
if not exist "%install_root%\logs\service" goto :failed
if not exist "%install_root%\logs\accounts" goto :failed
if not exist "%install_root%\bin\synergy.install" goto :failed
set /a log_wait=0
:wait_for_service_log
for %%G in ("%install_root%\logs\service\*.log") do (
  if exist "%%~fG" (
    "%system_bin%\findstr.exe" /i /l /c:"daemon is running" "%%~fG" >nul && goto :service_log_ready
  )
)
if %log_wait% GEQ 10 goto :failed
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a log_wait+=1
goto :wait_for_service_log
:service_log_ready
"%system_bin%\icacls.exe" "%install_root%\logs\service" > "%evidence%\service-log-acl.txt" || goto :failed
"%system_bin%\findstr.exe" /i /l /c:"SYSTEM" /c:"BUILTIN\Administrators" "%evidence%\service-log-acl.txt" >nul || goto :failed
"%system_bin%\icacls.exe" "%install_root%\logs\accounts" > "%evidence%\account-log-acl.txt" || goto :failed
"%system_bin%\findstr.exe" /i /l /c:"SYSTEM" /c:"BUILTIN\Administrators" "%evidence%\account-log-acl.txt" >nul || goto :failed
"%system_bin%\icacls.exe" "%install_root%\bin" > "%evidence%\bin-acl.txt" || goto :failed
set "stage=registry"
"%system_bin%\reg.exe" query "%arp%" /s /f "%install_root%" /d /reg:64 > "%evidence%\registered-location.txt" || goto :failed
"%system_bin%\findstr.exe" /i /l /c:"InstallLocation" "%evidence%\registered-location.txt" >nul || goto :failed

set "stage=removal"
start "" /wait "%install_root%\bin\uninstall.exe" /unknown >nul 2>&1
if not errorlevel 1 goto :failed
>"%evidence%\uninstall-sentinel-expected.txt" echo sentinel-preserved
copy /y "%evidence%\uninstall-sentinel-expected.txt" "%install_root%\logs\uninstall-sentinel.txt" >nul || goto :failed
start "" /wait "%install_root%\bin\uninstall.exe" /quiet
if errorlevel 1 goto :failed
set /a remove_wait=0
:wait_for_quiet_removal
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :quiet_removal_wait
if exist "%install_root%\bin\synergy.exe" goto :quiet_removal_wait
if exist "%install_root%\bin\synergy-core.exe" goto :quiet_removal_wait
if exist "%install_root%\bin\synergy-daemon.exe" goto :quiet_removal_wait
if exist "%install_root%\bin\uninstall.exe" goto :quiet_removal_wait
if not exist "%install_root%\logs\uninstall-sentinel.txt" goto :failed
"%system_bin%\fc.exe" /b "%evidence%\uninstall-sentinel-expected.txt" "%install_root%\logs\uninstall-sentinel.txt" >nul || goto :failed
copy /y "%install_root%\logs\uninstall-sentinel.txt" "%evidence%\uninstall-sentinel.txt" >nul || goto :failed
goto :quiet_removal_done
:quiet_removal_wait
if %remove_wait% GEQ 20 goto :failed
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a remove_wait+=1
goto :wait_for_quiet_removal
:quiet_removal_done

echo PASS: custom MSI path, registered location, service startup and MSI removal.
exit /b 0

:failed
echo ERROR: MSI layout or lifecycle check failed at stage %stage%. Logs: "%evidence%"
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" /qn /norestart /L*v "%evidence%\recovery.log"
exit /b 1

:unsafe_host
echo ERROR: Use a fresh, elevated disposable Windows test host and unused directories.
exit /b 1

:usage
echo Usage: %~nx0 --disposable package-directory custom-install-directory evidence-directory
exit /b 2
