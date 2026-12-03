@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Run only on a fresh, disposable, administrator-owned Windows x64 machine.
rem Both inputs must be trusted MSI files. The candidate must be a newer version.

if /i not "%~1"=="--disposable" goto :usage
if "%~4"=="" goto :usage
if not "%~5"=="" goto :usage
set "old_msi=%~f2"
set "new_msi=%~f3"
set "evidence=%~f4"
set "program=%ProgramFiles%\TuPig Synergy"
set "machine_data=%ProgramData%\TuPig Synergy"
set "account_data=%APPDATA%\TuPig Synergy"
set "system_bin=%SystemRoot%\System32"

if not exist "%old_msi%" goto :usage
if not exist "%new_msi%" goto :usage
if /i "%old_msi%"=="%new_msi%" goto :usage
if exist "%evidence%" goto :usage
if exist "%program%" goto :unsafe_host
if exist "%machine_data%" goto :unsafe_host
if exist "%account_data%" goto :unsafe_host
if exist "%LOCALAPPDATA%\State\TuPig Synergy.state" goto :unsafe_host
if exist "%LOCALAPPDATA%\TuPig Synergy.state" goto :unsafe_host
"%system_bin%\sc.exe" query "TuPig Synergy" >nul 2>&1
if not "%ERRORLEVEL%"=="1060" goto :unsafe_host
"%system_bin%\reg.exe" query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall" /s /f "TuPig Synergy" /d /e /reg:64 >nul 2>&1
if "%ERRORLEVEL%"=="0" goto :unsafe_host
"%system_bin%\fltmc.exe" >nul 2>&1
if errorlevel 1 goto :not_elevated

mkdir "%evidence%" || exit /b 1
call :msi /i "%old_msi%" "%evidence%\01-baseline-install.log" || goto :failed
if not exist "%program%\synergy.exe" goto :failed
if not exist "%program%\synergy-daemon.exe" goto :failed
"%system_bin%\sc.exe" query "TuPig Synergy" > "%evidence%\02-baseline-service.txt" || goto :failed
"%system_bin%\findstr.exe" /r /c:": *4 " "%evidence%\02-baseline-service.txt" >nul || goto :failed

if not exist "%machine_data%" mkdir "%machine_data%" || goto :failed
if not exist "%account_data%" mkdir "%account_data%" || goto :failed
if exist "%machine_data%\synergy-server.conf" goto :failed
if exist "%account_data%\TuPig Synergy.extra.conf" goto :failed
> "%machine_data%\synergy-server.conf" echo # disposable legacy layout fixture
> "%account_data%\TuPig Synergy.extra.conf" echo # disposable legacy settings fixture
> "%machine_data%\unrelated-lifecycle-fixture.txt" echo preserve this unrelated file

call :msi /i "%new_msi%" "%evidence%\03-upgrade.log" || goto :failed
if exist "%program%\synergy.exe" goto :failed
if exist "%program%\synergy-core.exe" goto :failed
if exist "%program%\synergy-daemon.exe" goto :failed
for %%F in ("%program%\synergy_*.exe") do if exist "%%~fF" goto :failed
if exist "%machine_data%\synergy-server.conf" goto :failed
if exist "%account_data%\TuPig Synergy.extra.conf" goto :failed
if not exist "%machine_data%\unrelated-lifecycle-fixture.txt" goto :failed
if not exist "%program%\bin\synergy.exe" goto :failed
if not exist "%program%\uninstall.exe" goto :failed
if not exist "%program%\user\accounts\." goto :failed
if not exist "%program%\logs\service\." goto :failed
"%system_bin%\sc.exe" qc "TuPig Synergy" > "%evidence%\04-service-config.txt" || goto :failed
"%system_bin%\findstr.exe" /i /r /c:"\\bin\\synergy\.exe.*--service" "%evidence%\04-service-config.txt" >nul || goto :failed
"%system_bin%\sc.exe" query "TuPig Synergy" > "%evidence%\05-new-service.txt" || goto :failed
"%system_bin%\findstr.exe" /r /c:": *4 " "%evidence%\05-new-service.txt" >nul || goto :failed
call :wait_for_daemon_log || goto :failed
copy "%program%\logs\service\synergy-daemon.log" "%evidence%\06-daemon.log" >nul || goto :failed

rem Exercise the same full-cleanup MSI property used by uninstall.exe.
call :msi /x "%new_msi%" "%evidence%\07-uninstall.log" SYNERGY_REMOVE_DATA=1 || goto :failed
"%system_bin%\sc.exe" query "TuPig Synergy" > "%evidence%\08-service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :failed
if exist "%program%\bin\synergy.exe" goto :failed
if exist "%program%\uninstall.exe" goto :failed
if exist "%program%\logs\service\synergy-daemon.log" goto :failed
if not exist "%machine_data%\unrelated-lifecycle-fixture.txt" goto :failed
del "%machine_data%\unrelated-lifecycle-fixture.txt" || goto :failed
echo PASS: baseline service, MSI upgrade, legacy cleanup, and full removal.
exit /b 0

:msi
start "" /wait "%system_bin%\msiexec.exe" %~1 "%~2" /qn /norestart /L*v "%~3" %~4
exit /b %ERRORLEVEL%

:wait_for_daemon_log
for /l %%I in (1,1,20) do (
  "%system_bin%\findstr.exe" /l /c:"daemon is running" "%program%\logs\service\synergy-daemon.log" >nul 2>&1 && exit /b 0
  "%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
)
exit /b 1

:failed
echo ERROR: Windows lifecycle check failed. Evidence: "%evidence%"
echo Dispose of the test machine after inspection.
exit /b 1

:unsafe_host
echo ERROR: Existing TuPig Synergy service, settings, or install path detected.
exit /b 1

:not_elevated
echo ERROR: Run from an elevated terminal on the disposable test machine.
exit /b 1

:usage
echo Usage: %~nx0 --disposable old.msi newer.msi fresh-evidence-directory
exit /b 2
