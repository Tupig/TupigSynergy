@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions DisableDelayedExpansion

rem Run only on a disposable Windows test host with a trusted build artifact.
set "legacy_msi="
set "legacy_started="
set "candidate_started="
set "candidate_no_argument="
set "dpi_runtime="
set "occupancy_ui="
set "occupancy_error_1610="
set "occupancy_rm_shape="
if /i "%~1"=="--upgrade-disposable" goto :upgrade_arguments
if /i "%~1"=="--upgrade-no-argument" goto :upgrade_no_argument
if /i "%~1"=="--occupancy-ui" goto :occupancy_arguments
if /i "%~1"=="--occupancy-error-1610" goto :occupancy_1610_arguments
if /i "%~1"=="--occupancy-rm-shape" goto :occupancy_rm_shape_arguments
if /i not "%~1"=="--disposable" goto :usage
if not "%~6"=="" goto :usage
if /i "%~5"=="--dpi-runtime" set "dpi_runtime=1"
if not "%~5"=="" if not defined dpi_runtime goto :usage
goto :common_arguments

:upgrade_arguments
if "%~5"=="" goto :usage
if not "%~6"=="" goto :usage
set "legacy_msi=%~f5"
if not exist "%legacy_msi%" goto :usage
goto :common_arguments

:upgrade_no_argument
if "%~5"=="" goto :usage
if not "%~6"=="" goto :usage
set "legacy_msi=%~f5"
set "candidate_no_argument=1"
if not exist "%legacy_msi%" goto :usage

goto :common_arguments

:occupancy_arguments
if /i not "%GITHUB_ACTIONS%"=="true" goto :unsafe_host
if /i not "%~f3"=="%ProgramFiles%\TuPig Synergy MSI Occupancy Test" goto :unsafe_host
if not defined RUNNER_TEMP goto :unsafe_host
if /i not "%~f4"=="%RUNNER_TEMP%\synergy-msi-occupancy-evidence" goto :unsafe_host
goto :occupancy_inputs

:occupancy_1610_arguments
if /i not "%GITHUB_ACTIONS%"=="true" goto :unsafe_host
if /i not "%~f3"=="%ProgramFiles%\TuPig Synergy MSI Error 1610 Test" goto :unsafe_host
if not defined RUNNER_TEMP goto :unsafe_host
if /i not "%~f4"=="%RUNNER_TEMP%\synergy-msi-error-1610-evidence" goto :unsafe_host
set "occupancy_error_1610=1"
goto :occupancy_inputs

:occupancy_rm_shape_arguments
if /i not "%GITHUB_ACTIONS%"=="true" goto :unsafe_host
if /i not "%RUNNER_OS%"=="Windows" goto :unsafe_host
if /i not "%RUNNER_ENVIRONMENT%"=="github-hosted" goto :unsafe_host
if /i not "%~f3"=="%ProgramFiles%\TuPig Synergy MSI Error 1610 Test" goto :unsafe_host
if not defined RUNNER_TEMP goto :unsafe_host
if /i not "%~f4"=="%RUNNER_TEMP%\synergy-msi-rm-shape-evidence" goto :unsafe_host
set "occupancy_rm_shape=1"

:occupancy_inputs
if "%~5"=="" goto :usage
if "%~6"=="" goto :usage
if not "%~7"=="" goto :usage
set "legacy_msi=%~f5"
if not exist "%legacy_msi%" goto :usage
set "occupancy_digest=%~6"
set "occupancy_ui=1"

:common_arguments
if "%~4"=="" goto :usage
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
if not defined legacy_msi call :verify_unowned_destination || exit /b 1
if not defined legacy_msi goto :install_candidate
set "stage=legacy_hash"
"%system_bin%\certutil.exe" -hashfile "%legacy_msi%" SHA256 > "%evidence%\legacy-sha256.txt" || goto :failed
"%system_bin%\findstr.exe" /i /x /l /c:"de9367151620e2ebf807e191ea06fbdf155b4e752fba2147b2731b17d5f74a14" "%evidence%\legacy-sha256.txt" >nul || goto :failed
set "stage=legacy_install"
set "legacy_started=1"
start "" /wait "%system_bin%\msiexec.exe" /i "%legacy_msi%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%evidence%\legacy-install.log"
set "installer_result=%ERRORLEVEL%"
echo Legacy MSI returned %installer_result%.
>"%evidence%\legacy-msi-exit-code.txt" echo %installer_result%
if not "%installer_result%"=="0" goto :failed
set "stage=legacy_service"
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe) do (
    if not exist "%install_root%\%%F" goto :failed
)
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\legacy-service.txt" || goto :failed
"%system_bin%\find.exe" /i "%install_root%\synergy-daemon.exe" "%evidence%\legacy-service.txt" >nul || goto :failed
call :await_running_service "%evidence%\legacy-service-state.txt" || goto :failed
echo PASS: the legacy service is running from the previous install layout.
if defined occupancy_ui goto :occupancy_trial
if defined legacy_msi if not defined candidate_no_argument (
    set "stage=rejected_upgrade"
    set "candidate_started=1"
    call :verify_rejected_upgrade || goto :failed
    set "stage=registered_root_direct_write"
    call :verify_registered_root_acl direct "(WD,AD)" || goto :failed
    set "stage=registered_root_inherited_write"
    call :verify_registered_root_acl inherited "(OI)(CI)(IO)(WD,AD)" || goto :failed
)

:install_candidate
set "stage=install"
if defined legacy_msi set "stage=upgrade"
set "candidate_started=1"
if defined candidate_no_argument (
    start "" /wait "%system_bin%\msiexec.exe" /i "%package%" /qn /norestart /L*v "%evidence%\install.log"
) else (
    start "" /wait "%system_bin%\msiexec.exe" /i "%package%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%evidence%\install.log"
)
set "installer_result=%ERRORLEVEL%"
echo Candidate MSI returned %installer_result%.
>"%evidence%\candidate-msi-exit-code.txt" echo %installer_result%
if not "%installer_result%"=="0" goto :failed
set "stage=payload"
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe uninstall.exe) do (
    if not exist "%install_root%\bin\%%F" (
        echo ERROR: missing installed bin\%%F
        goto :failed
    )
)
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe uninstall.exe) do (
    if exist "%install_root%\%%F" (
        echo ERROR: unexpected executable at install root: %%F
        goto :failed
    )
)
if not exist "%install_root%\licenses\LICENSE" (
    echo ERROR: missing installed licenses\LICENSE
    goto :failed
)
set "stage=service"
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\service.txt" || goto :failed
"%system_bin%\find.exe" /i "%install_root%\bin\synergy-daemon.exe" "%evidence%\service.txt" >nul || goto :failed
call :await_running_service "%evidence%\service-state.txt" || goto :failed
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
set "stage=program_acls"
call :verify_program_acl "%install_root%\bin" bin || goto :failed
if exist "%install_root%\bin\Qt6Core.dll" (
    if not exist "%install_root%\plugins\platforms\qwindows.dll" goto :failed
)
if exist "%install_root%\plugins\." (
    call :verify_program_acl "%install_root%\plugins" plugins || goto :failed
)
set "stage=standard_account_access"
"%package_dir%\src\unittests\platform\WindowsMsiAccessProbe.exe" --disposable "%install_root%" > "%evidence%\standard-account-access.txt" 2>&1
set "standard_account_result=%ERRORLEVEL%"
set "stage=registry"
"%system_bin%\reg.exe" query "%arp%" /s /f "%install_root%" /d /reg:64 > "%evidence%\registered-location.txt" || goto :failed
"%system_bin%\findstr.exe" /i /l /c:"InstallLocation" "%evidence%\registered-location.txt" >nul || goto :failed

if not defined dpi_runtime goto :removal
if not "%standard_account_result%"=="0" goto :removal
set "stage=dpi_runtime"
python -B "%~dp0run-windows-core-dpi.py" "%package_dir%" "%package%" "%install_root%" "%evidence%\windows-core-dpi" || goto :failed

:removal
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
if exist "%install_root%\bin\Qt6Core.dll" goto :quiet_removal_wait
if exist "%install_root%\plugins\platforms\qwindows.dll" goto :quiet_removal_wait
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
if not "%standard_account_result%"=="0" (
    >"%evidence%\scenario-result.txt" echo failure standard_account_access
    echo ERROR: Standard account access check failed. See "%evidence%\standard-account-access.txt".
    exit /b 1
)
>"%evidence%\scenario-result.txt" echo pass

if defined legacy_msi (
    echo PASS: running old service upgraded with no reboot code, old executables replaced, new service running, and standalone uninstall completed.
) else (
    echo PASS: custom MSI path, registered location, service startup and standalone uninstall completed.
)
exit /b 0

:occupancy_trial
set "stage=occupancy_ui"
set "candidate_started=1"
if defined occupancy_error_1610 goto :occupancy_1610_trial
if defined occupancy_rm_shape goto :occupancy_rm_shape_trial
"%package_dir%\src\unittests\platform\WindowsMsiOccupancyProbe.exe" --disposable "%package%" "%occupancy_digest%" > "%evidence%\occupancy-ui.txt" 2>&1 || goto :failed
goto :occupancy_cleanup

:occupancy_1610_trial
"%package_dir%\src\unittests\platform\WindowsMsiOccupancyProbe.exe" --disposable-1610 "%package%" "%occupancy_digest%" > "%evidence%\occupancy-ui.txt" 2>&1 || goto :failed

goto :occupancy_cleanup

:occupancy_rm_shape_trial
"%package_dir%\src\unittests\platform\WindowsMsiOccupancyProbe.exe" --disposable-rm-shape "%package%" "%occupancy_digest%" > "%evidence%\rm-shape-report.txt" 2> "%evidence%\rm-shape-stderr.txt" || goto :failed

:occupancy_cleanup
set "candidate_started="
set "stage=legacy_occupancy_recovery"
call :await_running_service "%evidence%\legacy-service-post-ui.txt" || goto :failed
call :uninstall_legacy "%evidence%\legacy-occupancy-removal.log" || goto :failed
set "legacy_started="
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\occupancy-service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :failed
if exist "%install_root%\synergy.exe" goto :failed
if exist "%install_root%\synergy-core.exe" goto :failed
if exist "%install_root%\synergy-daemon.exe" goto :failed
if exist "%install_root%\bin\synergy.exe" goto :failed
"%system_bin%\reg.exe" query "%arp%" /s /f "%service_name%" /d /e /reg:64 >nul 2>&1
if "%ERRORLEVEL%"=="0" goto :failed
if defined occupancy_rm_shape (
    >>"%evidence%\rm-shape-report.txt" echo cleanup=pass || goto :failed
)
>"%evidence%\scenario-result.txt" echo pass
exit /b 0

:uninstall_legacy
start "" /wait "%system_bin%\msiexec.exe" /x "%legacy_msi%" /qn /norestart /L*v "%~1"
exit /b %ERRORLEVEL%

rem This sibling directory is owned by the disposable test, never by the MSI.
:verify_unowned_destination
set "existing=%install_root%-unowned"
if exist "%existing%" exit /b 1
mkdir "%existing%" || exit /b 1
>"%evidence%\unowned-sentinel.txt" echo unrelated-content
copy /y "%evidence%\unowned-sentinel.txt" "%existing%\unrelated.txt" >nul || exit /b 1
"%system_bin%\icacls.exe" "%existing%" /save "%evidence%\unowned-before.sddl" /T > "%evidence%\unowned-before.txt" || exit /b 1
start "" /wait "%system_bin%\msiexec.exe" /i "%package%" INSTALL_ROOT="%existing%" /qn /norestart /L*v "%evidence%\unowned-install.log"
set "unowned_result=%ERRORLEVEL%"
>"%evidence%\unowned-msi-exit-code.txt" echo %unowned_result%
if "%unowned_result%"=="0" (
    start "" /wait "%system_bin%\msiexec.exe" /x "%package%" /qn /norestart /L*v "%evidence%\unowned-recovery.log"
    >"%evidence%\scenario-result.txt" echo failure unowned_destination_accepted
    echo ERROR: MSI accepted an unrelated existing installation directory.
    exit /b 1
)
if not "%unowned_result%"=="1603" exit /b 1
cmake "-DMSI_LOG=%evidence%\unowned-install.log" -P "%~dp0verify-msi-rejection-log.cmake" || exit /b 1
"%system_bin%\fc.exe" /b "%evidence%\unowned-sentinel.txt" "%existing%\unrelated.txt" >nul || exit /b 1
"%system_bin%\icacls.exe" "%existing%" /save "%evidence%\unowned-after.sddl" /T > "%evidence%\unowned-after.txt" || exit /b 1
"%system_bin%\fc.exe" /b "%evidence%\unowned-before.sddl" "%evidence%\unowned-after.sddl" >nul || exit /b 1
if exist "%existing%\bin" exit /b 1
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\unowned-service.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" exit /b 1
del "%existing%\unrelated.txt" || exit /b 1
rd "%existing%" || exit /b 1
echo PASS: unrelated installation directory rejected with contents and access rules preserved.
exit /b 0

:verify_rejected_upgrade
set "rejected=%install_root%-wrong-location"
if exist "%rejected%" exit /b 1
mkdir "%rejected%" || exit /b 1
>"%rejected%\legacy-sentinel.txt" echo legacy-location-must-stay-empty
copy /y "%rejected%\legacy-sentinel.txt" "%evidence%\rejected-sentinel.txt" >nul || goto :rejected_failed
"%system_bin%\icacls.exe" "%install_root%" /save "%evidence%\rejected-old.sddl" /T > "%evidence%\rejected-old-acl.txt" || goto :rejected_failed
"%system_bin%\icacls.exe" "%rejected%" /save "%evidence%\rejected-target-old.sddl" /T > "%evidence%\rejected-target-old-acl.txt" || goto :rejected_failed
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe) do "%system_bin%\certutil.exe" -hashfile "%install_root%\%%F" SHA256 >> "%evidence%\rejected-old-hashes.txt" || goto :rejected_failed
start "" /wait "%system_bin%\msiexec.exe" /i "%package%" INSTALL_ROOT="%rejected%" /qn /norestart /L*v "%evidence%\rejected-upgrade.log"
set "rejected_result=%ERRORLEVEL%"
>"%evidence%\rejected-upgrade-msi-exit-code.txt" echo %rejected_result%
if "%rejected_result%"=="0" goto :rejected_failed
if not "%rejected_result%"=="1603" goto :rejected_failed
cmake "-DMSI_LOG=%evidence%\rejected-upgrade.log" -P "%~dp0verify-msi-rejection-log.cmake" || goto :rejected_failed
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\rejected-service.txt" || goto :rejected_failed
"%system_bin%\find.exe" /i "%install_root%\synergy-daemon.exe" "%evidence%\rejected-service.txt" >nul || goto :rejected_failed
call :await_running_service "%evidence%\rejected-service-state.txt" || goto :rejected_failed
if not exist "%install_root%\synergy.exe" goto :rejected_failed
if not exist "%install_root%\synergy-core.exe" goto :rejected_failed
if not exist "%install_root%\synergy-daemon.exe" goto :rejected_failed
if exist "%rejected%\bin" goto :rejected_failed
"%system_bin%\icacls.exe" "%install_root%" /save "%evidence%\rejected-new.sddl" /T > "%evidence%\rejected-new-acl.txt" || goto :rejected_failed
"%system_bin%\fc.exe" /b "%evidence%\rejected-old.sddl" "%evidence%\rejected-new.sddl" >nul || goto :rejected_failed
"%system_bin%\icacls.exe" "%rejected%" /save "%evidence%\rejected-target-new.sddl" /T > "%evidence%\rejected-target-new-acl.txt" || goto :rejected_failed
"%system_bin%\fc.exe" /b "%evidence%\rejected-target-old.sddl" "%evidence%\rejected-target-new.sddl" >nul || goto :rejected_failed
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe) do "%system_bin%\certutil.exe" -hashfile "%install_root%\%%F" SHA256 >> "%evidence%\rejected-new-hashes.txt" || goto :rejected_failed
"%system_bin%\fc.exe" /b "%evidence%\rejected-old-hashes.txt" "%evidence%\rejected-new-hashes.txt" >nul || goto :rejected_failed
"%system_bin%\fc.exe" /b "%evidence%\rejected-sentinel.txt" "%rejected%\legacy-sentinel.txt" >nul || goto :rejected_failed
del "%rejected%\legacy-sentinel.txt" || goto :rejected_failed
rd "%rejected%" || goto :rejected_failed
echo PASS: wrong-location upgrade rejected with legacy service and payload preserved.
exit /b 0
:rejected_failed
>"%evidence%\scenario-result.txt" echo failure rejected_upgrade
echo ERROR: wrong-location upgrade was not rejected safely.
if exist "%rejected%\legacy-sentinel.txt" del "%rejected%\legacy-sentinel.txt" >nul 2>&1
if exist "%rejected%" rd "%rejected%" >nul 2>&1
exit /b 1

:verify_registered_root_acl
rem These fixtures alter only the isolated legacy install on a disposable host.
set "acl_case=%evidence%\registered-root-%~1"
set "acl_case_kind=%~1"
for %%D in ("%install_root%") do set "install_parent=%%~dpD"
"%system_bin%\icacls.exe" "%install_root%" /save "%acl_case%-original.sddl" /T > "%acl_case%-original.txt" || exit /b 1
"%system_bin%\icacls.exe" "%install_root%" /grant "*S-1-5-32-545:%~2" > "%acl_case%-grant.txt"
set "acl_case_result=%ERRORLEVEL%"
if "%acl_case_result%"=="0" (
    call :probe_registered_root_acl || set "acl_case_result=1"
)
rem Restore the original descriptor even if the candidate fails unexpectedly.
"%system_bin%\icacls.exe" "%install_parent%." /restore "%acl_case%-original.sddl" > "%acl_case%-restore.txt" || exit /b 1
"%system_bin%\icacls.exe" "%install_root%" /save "%acl_case%-restored.sddl" /T > "%acl_case%-restored.txt" || exit /b 1
"%system_bin%\fc.exe" /b "%acl_case%-original.sddl" "%acl_case%-restored.sddl" >nul || exit /b 1
exit /b %acl_case_result%

:probe_registered_root_acl
"%system_bin%\icacls.exe" "%install_root%" /save "%acl_case%-before.sddl" /T > "%acl_case%-before.txt" || exit /b 1
cmake "-DACL_PATH=%acl_case%-before.sddl" "-DACL_CASE=%acl_case_kind%" -P "%~dp0verify-msi-root-acl-fixture.cmake" > "%acl_case%-acl-check.txt" 2>&1 || exit /b 1
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe) do "%system_bin%\certutil.exe" -hashfile "%install_root%\%%F" SHA256 >> "%acl_case%-before-hashes.txt" || exit /b 1
cmake "-DROOT=%install_root%" "-DOUTPUT=%acl_case%-before-payload-manifest.txt" -P "%~dp0write-payload-manifest.cmake" || exit /b 1
start "" /wait "%system_bin%\msiexec.exe" /i "%package%" INSTALL_ROOT="%install_root%" /qn /norestart /L*v "%acl_case%.log"
set "acl_install_result=%ERRORLEVEL%"
>"%acl_case%-msi-exit-code.txt" echo %acl_install_result%
if not "%acl_install_result%"=="1603" exit /b 1
cmake "-DMSI_LOG=%acl_case%.log" -P "%~dp0verify-msi-rejection-log.cmake" || exit /b 1
"%system_bin%\sc.exe" qc "%service_name%" > "%acl_case%-service.txt" || exit /b 1
"%system_bin%\find.exe" /i "%install_root%\synergy-daemon.exe" "%acl_case%-service.txt" >nul || exit /b 1
call :await_running_service "%acl_case%-service-state.txt" || exit /b 1
if exist "%install_root%\bin" exit /b 1
"%system_bin%\icacls.exe" "%install_root%" /save "%acl_case%-after.sddl" /T > "%acl_case%-after.txt" || exit /b 1
"%system_bin%\fc.exe" /b "%acl_case%-before.sddl" "%acl_case%-after.sddl" >nul || exit /b 1
for %%F in (synergy.exe synergy-core.exe synergy-daemon.exe) do "%system_bin%\certutil.exe" -hashfile "%install_root%\%%F" SHA256 >> "%acl_case%-after-hashes.txt" || exit /b 1
"%system_bin%\fc.exe" /b "%acl_case%-before-hashes.txt" "%acl_case%-after-hashes.txt" >nul || exit /b 1
cmake "-DROOT=%install_root%" "-DOUTPUT=%acl_case%-after-payload-manifest.txt" -P "%~dp0write-payload-manifest.cmake" || exit /b 1
"%system_bin%\fc.exe" /b "%acl_case%-before-payload-manifest.txt" "%acl_case%-after-payload-manifest.txt" >nul || exit /b 1
echo PASS: candidate rejected insecure registered root before modifying the legacy install.
exit /b 0

:verify_program_acl
"%system_bin%\icacls.exe" "%~1" > "%evidence%\%~2-acl.txt" || exit /b 1
pushd "%install_root%" || exit /b 1
"%system_bin%\icacls.exe" "%~2" /save "%evidence%\%~2-acl.sddl" /T > "%evidence%\%~2-acl-save.txt"
set "acl_result=%ERRORLEVEL%"
popd
if not "%acl_result%"=="0" exit /b 1
cmake "-DACL_PATH=%evidence%\%~2-acl.sddl" "-DPROGRAM_DIRECTORY=%~2" -P "%~dp0verify-msi-runtime-acl.cmake" > "%evidence%\%~2-acl-check.txt" 2>&1
exit /b %ERRORLEVEL%

:await_running_service
set /a service_wait=0
:poll_service_state
"%system_bin%\sc.exe" query "%service_name%" > "%~1" 2>&1
"%system_bin%\findstr.exe" /r /c:"STATE *: *4 " "%~1" >nul && exit /b 0
if %service_wait% GEQ 20 exit /b 1
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a service_wait+=1
goto :poll_service_state

:failed
if "%stage%"=="payload" (
    dir /a "%install_root%" > "%evidence%\payload-layout.log" 2>&1
    dir /a "%install_root%\bin" >> "%evidence%\payload-layout.log" 2>&1
    dir /a "%install_root%\licenses" >> "%evidence%\payload-layout.log" 2>&1
)
>"%evidence%\scenario-result.txt" echo failure %stage%
echo ERROR: MSI layout or lifecycle check failed at stage %stage%. Logs: "%evidence%"
if defined candidate_started start "" /wait "%system_bin%\msiexec.exe" /x "%package%" /qn /norestart /L*v "%evidence%\recovery.log"
if "%stage%"=="dpi_runtime" >"%evidence%\dpi-recovery-msi-exit-code.txt" echo %ERRORLEVEL%
if defined legacy_started call :uninstall_legacy "%evidence%\legacy-recovery.log"
if defined occupancy_rm_shape (
    >>"%evidence%\rm-shape-report.txt" echo cleanup=not-verified
)
exit /b 1

:unsafe_host
echo ERROR: Use a fresh, elevated disposable Windows test host and unused directories.
exit /b 1

:usage
echo Usage: %~nx0 --disposable package-directory custom-install-directory evidence-directory [--dpi-runtime]
echo Usage: %~nx0 --upgrade-disposable package-directory custom-install-directory evidence-directory official-2.1.23-msi
echo Usage: %~nx0 --upgrade-no-argument package-directory custom-install-directory evidence-directory official-2.1.23-msi
echo Usage: %~nx0 --occupancy-ui package-directory fixed-occupancy-install-directory evidence-directory official-2.1.23-msi candidate-sha256
echo Usage: %~nx0 --occupancy-error-1610 package-directory fixed-1610-install-directory evidence-directory official-2.1.23-msi candidate-sha256
echo Usage: %~nx0 --occupancy-rm-shape package-directory fixed-1610-install-directory evidence-directory official-2.1.23-msi candidate-sha256
exit /b 2
