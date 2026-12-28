@echo off
rem SPDX-License-Identifier: MIT
setlocal EnableExtensions DisableDelayedExpansion

rem Run only on a disposable Windows test host with a trusted build artifact.
set "legacy_msi="
set "legacy_started="
set "candidate_started="
set "candidate_no_argument="
set "explicit_data_removal="
set "partial_stage_rollback="
set "rollback_private_dir="
set "rollback_link="
set "dpi_runtime="
set "occupancy_ui="
set "occupancy_error_1610="
set "occupancy_error_1611="
set "occupancy_rm_shape="
set "inherited_acl="
if /i "%~1"=="--upgrade-disposable" goto :upgrade_arguments
if /i "%~1"=="--upgrade-no-argument" goto :upgrade_no_argument
if /i "%~1"=="--upgrade-inherited-acl" goto :upgrade_inherited_acl
if /i "%~1"=="--remove-data-disposable" goto :remove_data_arguments
if /i "%~1"=="--rollback-data-disposable" goto :rollback_data_arguments
if /i "%~1"=="--occupancy-ui" goto :occupancy_arguments
if /i "%~1"=="--occupancy-error-1610" goto :occupancy_1610_arguments
if /i "%~1"=="--occupancy-error-1611" goto :occupancy_1611_arguments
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

rem Upgrade from a product whose install root inherited a permissive access
rem control list, the way an install on a non-system volume does. The
rem candidate must resolve that root from the installer database and complete
rem the upgrade instead of refusing the folder.
:upgrade_inherited_acl
if "%~5"=="" goto :usage
if not "%~6"=="" goto :usage
set "legacy_msi=%~f5"
set "candidate_no_argument=1"
set "inherited_acl=1"
if not exist "%legacy_msi%" goto :usage
goto :common_arguments

:remove_data_arguments
if not "%~5"=="" goto :usage
set "explicit_data_removal=1"
goto :common_arguments

:rollback_data_arguments
if not "%~5"=="" goto :usage
set "partial_stage_rollback=1"
goto :common_arguments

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

:occupancy_1611_arguments
if /i not "%GITHUB_ACTIONS%"=="true" goto :unsafe_host
if /i not "%~f3"=="%ProgramFiles%\TuPig Synergy MSI Error 1610 Test" goto :unsafe_host
if not defined RUNNER_TEMP goto :unsafe_host
if /i not "%~f4"=="%RUNNER_TEMP%\synergy-msi-error-1611-evidence" goto :unsafe_host
set "occupancy_error_1611=1"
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
if defined partial_stage_rollback (
    call :verify_partial_stage_rollback_ownership || goto :unsafe_host
)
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
if defined inherited_acl call :prepare_permissive_volume || goto :failed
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
if defined inherited_acl call :verify_permissive_install_root || goto :failed
if defined legacy_msi call :seed_legacy_data || goto :failed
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
for %%F in (synergy.exe uninstall.exe) do (
    if not exist "%install_root%\bin\%%F" (
        echo ERROR: missing installed bin\%%F
        goto :failed
    )
)
for %%F in (synergy.exe uninstall.exe) do (
    if exist "%install_root%\%%F" (
        echo ERROR: unexpected executable at install root: %%F
        goto :failed
    )
)
for %%F in (synergy-core.exe synergy-daemon.exe) do if exist "%install_root%\bin\%%F" (
    echo ERROR: legacy role image remains in bin\%%F
    goto :failed
)
if not exist "%install_root%\licenses\LICENSE" (
    echo ERROR: missing installed licenses\LICENSE
    goto :failed
)
set "stage=runtime_directories"
call :verify_runtime_directory "%install_root%\user" user || goto :failed
call :verify_runtime_directory "%install_root%\user\accounts" user-accounts || goto :failed
call :verify_runtime_directory "%install_root%\user\shared" user-shared || goto :failed
call :verify_runtime_directory "%install_root%\user\shared\service-input" user-service-input || goto :failed
call :verify_runtime_directory "%install_root%\user\service" user-service || goto :failed
call :verify_runtime_directory "%install_root%\user\defaults" user-defaults || goto :failed
if defined legacy_msi call :verify_legacy_data_migrated || goto :failed
set "stage=service"
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\service.txt" || goto :failed
"%system_bin%\find.exe" /i "%install_root%\bin\synergy.exe" "%evidence%\service.txt" >nul || goto :failed
"%system_bin%\find.exe" /i "--service" "%evidence%\service.txt" >nul || goto :failed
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
"%package_dir%\src\tools\ci-probes\WindowsMsiAccessProbe.exe" --disposable "%install_root%" > "%evidence%\standard-account-access.txt" 2>&1
set "standard_account_result=%ERRORLEVEL%"
set "stage=registry"
"%system_bin%\reg.exe" query "%arp%" /s /f "%install_root%" /d /reg:64 > "%evidence%\registered-location.txt" || goto :failed
"%system_bin%\findstr.exe" /i /l /c:"InstallLocation" "%evidence%\registered-location.txt" >nul || goto :failed
if defined explicit_data_removal goto :explicit_maintenance_data_removal
if defined partial_stage_rollback goto :partial_stage_rollback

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
set "uninstall_result=%ERRORLEVEL%"
>"%evidence%\uninstall-launch-exit-code.txt" echo %uninstall_result%
if not "%uninstall_result%"=="0" goto :failed
set /a remove_wait=0
:wait_for_quiet_removal
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :quiet_removal_wait
if exist "%install_root%\bin\synergy.exe" goto :quiet_removal_wait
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

:explicit_maintenance_data_removal
rem This is a direct, controlled maintenance transaction on a fresh disposable install.
rem It deliberately does not claim coverage of uninstall.exe's interactive Yes dialog.
set "stage=explicit_maintenance_fixture"
>"%evidence%\known-settings-expected.txt" echo recognized-settings
copy /y "%evidence%\known-settings-expected.txt" "%install_root%\user\service\TuPig Synergy.conf" >nul || goto :failed
>"%evidence%\known-log-expected.txt" echo recognized-log
copy /y "%evidence%\known-log-expected.txt" "%install_root%\logs\service\synergy.log.1" >nul || goto :failed
>"%evidence%\data-removal-sentinel-expected.txt" echo unrecognized-data-must-remain
copy /y "%evidence%\data-removal-sentinel-expected.txt" "%install_root%\logs\data-removal-sentinel.txt" >nul || goto :failed
set "stage=explicit_maintenance_data_removal"
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" SYNERGY_REMOVE_DATA=1 /qn /norestart /L*v "%evidence%\explicit-data-removal.log"
set "explicit_removal_result=%ERRORLEVEL%"
>"%evidence%\explicit-data-removal-msi-exit-code.txt" echo %explicit_removal_result%
if not "%explicit_removal_result%"=="0" goto :failed
set /a remove_wait=0
:wait_for_explicit_data_removal
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\explicit-service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :explicit_data_removal_wait
if exist "%install_root%\bin\synergy.exe" goto :explicit_data_removal_wait
if exist "%install_root%\bin\uninstall.exe" goto :explicit_data_removal_wait
if exist "%install_root%\user\service\TuPig Synergy.conf" goto :explicit_data_removal_wait
if exist "%install_root%\logs\service\synergy.log.1" goto :explicit_data_removal_wait
if not exist "%install_root%\logs\data-removal-sentinel.txt" goto :failed
"%system_bin%\fc.exe" /b "%evidence%\data-removal-sentinel-expected.txt" "%install_root%\logs\data-removal-sentinel.txt" >nul || goto :failed
copy /y "%install_root%\logs\data-removal-sentinel.txt" "%evidence%\data-removal-sentinel.txt" >nul || goto :failed
if not "%standard_account_result%"=="0" (
    >"%evidence%\scenario-result.txt" echo failure standard_account_access
    echo ERROR: Standard account access check failed. See "%evidence%\standard-account-access.txt".
    exit /b 1
)
>"%evidence%\scenario-result.txt" echo pass explicit_maintenance_data_removal
echo PASS: direct controlled maintenance transaction removed recognized data and preserved the unrecognized sentinel.
exit /b 0
:explicit_data_removal_wait
if %remove_wait% GEQ 20 goto :failed
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a remove_wait+=1
goto :wait_for_explicit_data_removal

:partial_stage_rollback
rem This deliberately fails after a known log has been staged, then checks rollback restores only test-owned bytes.
set "stage=partial_stage_rollback_service_control"
set "rollback_settings=%install_root%\user\service\TuPig Synergy.conf"
set "rollback_link_path=%install_root%\user\service\partial-stage-rollback-link"
call :create_rollback_private_directory || goto :partial_stage_rollback_failed
set "rollback_expected_settings=%rollback_private_dir%\synthetic.conf"
>"%rollback_expected_settings%" echo partial-stage-rollback-known-settings || goto :partial_stage_rollback_failed
call :observe_rollback_service_only || goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_natural_settings"
set "rollback_expected_settings=%rollback_private_dir%\expected.conf"
call :prepare_natural_rollback_settings || goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_fixture"
>"%evidence%\partial-stage-rollback-known-log-expected.txt" echo partial-stage-rollback-known-log
copy /y "%evidence%\partial-stage-rollback-known-log-expected.txt" "%install_root%\logs\service\synergy.log.1" >nul || goto :failed
>"%evidence%\partial-stage-rollback-sentinel-expected.txt" echo partial-stage-rollback-unrecognized-data-must-remain
copy /y "%evidence%\partial-stage-rollback-sentinel-expected.txt" "%install_root%\logs\partial-stage-rollback-sentinel.txt" >nul || goto :failed
call :read_rollback_service_pid || goto :partial_stage_rollback_failed
if not "%rollback_service_pid%"=="%rollback_previous_pid%" goto :partial_stage_rollback_failed
call :require_natural_rollback_settings pre_transaction || goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_transaction"
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" SYNERGY_REMOVE_DATA=1 /qn /norestart /L*v "%evidence%\partial-stage-rollback.log"
set "partial_stage_rollback_result=%ERRORLEVEL%"
>"%evidence%\partial-stage-rollback-msi-exit-code.txt" echo %partial_stage_rollback_result%
if not "%partial_stage_rollback_result%"=="1603" goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_log"
cmake "-DMSI_LOG=%evidence%\partial-stage-rollback.log" -P "%~dp0verify-msi-partial-stage-rollback-log.cmake" || goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_bytes"
set "rollback_bytes_failed="
call :check_partial_stage_rollback_file known_log "%install_root%\logs\service\synergy.log.1" "%evidence%\partial-stage-rollback-known-log-expected.txt" || set "rollback_bytes_failed=1"
call :check_partial_stage_rollback_file known_settings "%rollback_settings%" "%rollback_expected_settings%" || set "rollback_bytes_failed=1"
call :check_partial_stage_rollback_file sentinel "%install_root%\logs\partial-stage-rollback-sentinel.txt" "%evidence%\partial-stage-rollback-sentinel-expected.txt" || set "rollback_bytes_failed=1"
call :observe_rollback_settings post_rollback
if defined rollback_bytes_failed goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_registered"
for %%F in (synergy.exe uninstall.exe) do if not exist "%install_root%\bin\%%F" goto :partial_stage_rollback_failed
"%system_bin%\reg.exe" query "%arp%" /s /f "%install_root%" /d /reg:64 > "%evidence%\partial-stage-rollback-registered-location.txt" || goto :partial_stage_rollback_failed
"%system_bin%\findstr.exe" /i /l /c:"InstallLocation" "%evidence%\partial-stage-rollback-registered-location.txt" >nul || goto :partial_stage_rollback_failed
"%system_bin%\sc.exe" qc "%service_name%" > "%evidence%\partial-stage-rollback-service.txt" || goto :partial_stage_rollback_failed
"%system_bin%\find.exe" /i "%install_root%\bin\synergy.exe" "%evidence%\partial-stage-rollback-service.txt" >nul || goto :partial_stage_rollback_failed
"%system_bin%\find.exe" /i "--service" "%evidence%\partial-stage-rollback-service.txt" >nul || goto :partial_stage_rollback_failed
set "stage=partial_stage_rollback_cleanup"
del /f /q "%rollback_link%" || goto :partial_stage_rollback_failed
if exist "%rollback_link%" goto :partial_stage_rollback_failed
set "rollback_link="
call :release_rollback_private_directory || goto :partial_stage_rollback_failed
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" SYNERGY_REMOVE_DATA=1 /qn /norestart /L*v "%evidence%\partial-stage-rollback-recovery.log"
set "partial_stage_rollback_cleanup_result=%ERRORLEVEL%"
>"%evidence%\partial-stage-rollback-recovery-msi-exit-code.txt" echo %partial_stage_rollback_cleanup_result%
if not "%partial_stage_rollback_cleanup_result%"=="0" goto :partial_stage_rollback_failed
set "candidate_started="
set /a remove_wait=0
:wait_for_partial_stage_rollback_removal
"%system_bin%\sc.exe" query "%service_name%" > "%evidence%\partial-stage-rollback-service-removed.txt" 2>&1
if not "%ERRORLEVEL%"=="1060" goto :partial_stage_rollback_removal_wait
if exist "%install_root%\bin\synergy.exe" goto :partial_stage_rollback_removal_wait
if exist "%install_root%\bin\uninstall.exe" goto :partial_stage_rollback_removal_wait
if exist "%install_root%\user\service\TuPig Synergy.conf" goto :partial_stage_rollback_removal_wait
if exist "%install_root%\logs\service\synergy.log.1" goto :partial_stage_rollback_removal_wait
if not exist "%install_root%\logs\partial-stage-rollback-sentinel.txt" goto :partial_stage_rollback_failed
"%system_bin%\fc.exe" /b "%evidence%\partial-stage-rollback-sentinel-expected.txt" "%install_root%\logs\partial-stage-rollback-sentinel.txt" >nul || goto :partial_stage_rollback_failed
del /f /q "%install_root%\logs\partial-stage-rollback-sentinel.txt" || goto :partial_stage_rollback_failed
if exist "%install_root%\logs\partial-stage-rollback-sentinel.txt" goto :partial_stage_rollback_failed
if not "%standard_account_result%"=="0" (
    >"%evidence%\scenario-result.txt" echo failure standard_account_access
    echo ERROR: Standard account access check failed.
    exit /b 1
)
>"%evidence%\scenario-result.txt" echo pass partial_stage_rollback
echo PASS: controlled partial data-removal stage failure restored test-owned bytes before cleanup.
exit /b 0
:partial_stage_rollback_removal_wait
if %remove_wait% GEQ 20 goto :partial_stage_rollback_failed
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a remove_wait+=1
goto :wait_for_partial_stage_rollback_removal

:partial_stage_rollback_failed
>"%evidence%\scenario-result.txt" echo failure %stage%
echo ERROR: partial-stage rollback assertion failed.
call :cleanup_partial_stage_rollback
exit /b 1

:occupancy_trial
set "stage=occupancy_ui"
set "candidate_started=1"
if defined occupancy_error_1610 goto :occupancy_1610_trial
if defined occupancy_error_1611 goto :occupancy_1611_trial
if defined occupancy_rm_shape goto :occupancy_rm_shape_trial
"%package_dir%\src\tools\ci-probes\WindowsMsiOccupancyProbe.exe" --disposable "%package%" "%occupancy_digest%" > "%evidence%\occupancy-ui.txt" 2>&1 || goto :failed
goto :occupancy_cleanup

:occupancy_1610_trial
"%package_dir%\src\tools\ci-probes\WindowsMsiOccupancyProbe.exe" --disposable-1610 "%package%" "%occupancy_digest%" > "%evidence%\occupancy-ui.txt" 2>&1 || goto :failed

goto :occupancy_cleanup

:occupancy_1611_trial
"%package_dir%\src\tools\ci-probes\WindowsMsiOccupancyProbe.exe" --disposable-1611 "%package%" "%occupancy_digest%" > "%evidence%\occupancy-ui.txt" 2>&1 || goto :failed

goto :occupancy_cleanup

:occupancy_rm_shape_trial
"%package_dir%\src\tools\ci-probes\WindowsMsiOccupancyProbe.exe" --disposable-rm-shape "%package%" "%occupancy_digest%" > "%evidence%\rm-shape-report.txt" 2> "%evidence%\rm-shape-stderr.txt" || goto :failed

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

rem Reproduce the access control list a non-system volume hands down. The
rem volume root grants Authenticated Users write access, and every folder
rem below it inherits that grant. The fixture builds the same shape: a
rem holder directory with the permissive grant, and the install root created
rem inside it so it picks the grant up by inheritance.
rem
rem The grant has to be in place before the legacy installer creates the
rem install root, because a folder only inherits from its parent when it is
rem created.
:prepare_permissive_volume
rem %%~dpD keeps the trailing separator, which icacls reads as part of the
rem path, so the trailing dot drops it the way the other fixtures do it.
for %%D in ("%install_root%") do set "permissive_parent=%%~dpD"
if "%permissive_parent%"=="%install_root%\" goto :permissive_failed
if exist "%permissive_parent%" rd /s /q "%permissive_parent%" >nul 2>&1
mkdir "%permissive_parent%" || goto :permissive_failed
"%system_bin%\icacls.exe" "%permissive_parent%." /save "%evidence%\inherited-acl-before.sddl" /T > "%evidence%\inherited-acl-before.txt" || goto :permissive_failed
"%system_bin%\icacls.exe" "%permissive_parent%." /grant "*S-1-5-11:(OI)(CI)M" > "%evidence%\inherited-acl-grant.txt" || goto :permissive_failed
echo PASS: the permissive holder directory is ready.
exit /b 0
:permissive_failed
echo ERROR: could not prepare the permissive holder directory "%permissive_parent%".
exit /b 1

rem Confirm the legacy install root really picked the permissive grant up by
rem inheritance. Without it the scenario would silently degrade into the
rem ordinary upgrade and prove nothing.
:verify_permissive_install_root
"%system_bin%\icacls.exe" "%install_root%" > "%evidence%\inherited-acl-after.txt" 2>&1 || exit /b 1
findstr.exe /i /c:"Authenticated Users" "%evidence%\inherited-acl-after.txt" >nul || exit /b 1
rem Record where the legacy product registered itself. The candidate resolves
rem the install root from that value, so a mismatch with the folder the
rem legacy installer used shows up here.
"%system_bin%\reg.exe" query "%arp%" /s /f "TuPig Synergy" /d /e /reg:64 > "%evidence%\inherited-acl-registered.txt" 2>&1
echo PASS: the install root inherited the permissive access control list.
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

:verify_runtime_directory
if not exist "%~1\." exit /b 1
"%system_bin%\icacls.exe" "%~1" > "%evidence%\%~2-acl.txt" || exit /b 1
"%system_bin%\findstr.exe" /i /l /c:"SYSTEM" /c:"BUILTIN\Administrators" "%evidence%\%~2-acl.txt" >nul || exit /b 1
exit /b 0

:seed_legacy_data
rem The legacy layout keeps application data in %ProgramData%. Write a sentinel
rem configuration there so the upgrade has something recognizable to migrate.
set "legacy_data=%ProgramData%\TuPig Synergy"
if not exist "%legacy_data%\." mkdir "%legacy_data%" || exit /b 1
>"%legacy_data%\synergy-server.conf" echo section: screens
>>"%legacy_data%\synergy-server.conf" echo     LEGACY-SENTINEL:
>>"%legacy_data%\synergy-server.conf" echo         halfDuplexCapsLock = false
>>"%legacy_data%\synergy-server.conf" echo end
if not exist "%legacy_data%\synergy-server.conf" exit /b 1
echo PASS: seeded the legacy %ProgramData% configuration before upgrading.
exit /b 0

:verify_legacy_data_migrated
rem The upgrade must copy the legacy configuration into <install-root>\user\shared
rem and leave no application data behind in %ProgramData%.
set "legacy_data=%ProgramData%\TuPig Synergy"
set "migrated=%install_root%\user\shared\synergy-server.conf"
"%system_bin%\findstr.exe" /i /l /c:"LEGACY-SENTINEL:" "%migrated%" > "%evidence%\migrated-server-conf.txt" 2>&1
if not "%ERRORLEVEL%"=="0" (
    echo ERROR: the legacy server configuration was not migrated into user\shared.
    exit /b 1
)
echo PASS: the legacy server configuration now lives under the install root.
rem The old uninstaller's cleanup must remove the migrated source files.
if exist "%legacy_data%\synergy-server.conf" (
    echo ERROR: the legacy %ProgramData% configuration remains after upgrade.
    exit /b 1
)
if exist "%legacy_data%\." (
    dir /a "%legacy_data%" > "%evidence%\legacy-programdata-remaining.txt" 2>&1
    echo ERROR: %ProgramData%\TuPig Synergy remains after upgrade.
    exit /b 1
)
echo PASS: %ProgramData% holds no legacy application data after the upgrade.
exit /b 0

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
if defined partial_stage_rollback (
    call :cleanup_partial_stage_rollback
) else if defined candidate_started start "" /wait "%system_bin%\msiexec.exe" /x "%package%" /qn /norestart /L*v "%evidence%\recovery.log"
if "%stage%"=="dpi_runtime" >"%evidence%\dpi-recovery-msi-exit-code.txt" echo %ERRORLEVEL%
if defined legacy_started call :uninstall_legacy "%evidence%\legacy-recovery.log"
if defined occupancy_rm_shape (
    >>"%evidence%\rm-shape-report.txt" echo cleanup=not-verified
)
exit /b 1

:observe_rollback_service_only
rem This control uses only the registered disposable service and the synthetic rollback fixture.
set "rollback_control_report=%evidence%\partial-stage-rollback-service-control.txt"
>"%rollback_control_report%" echo control=started || exit /b 1
if exist "%rollback_link_path%" exit /b 1
call :await_rollback_service running || exit /b 1
set "rollback_previous_pid=%rollback_service_pid%"
"%system_bin%\sc.exe" stop "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service stopped "%rollback_previous_pid%" || exit /b 1
call :observe_rollback_settings old_stopped
copy /y "%rollback_expected_settings%" "%rollback_settings%" >nul || exit /b 1
set "rollback_link=%rollback_link_path%"
"%ComSpec%" /d /c mklink /H "%rollback_link_path%" "%rollback_settings%" >nul 2>&1 || exit /b 1
call :observe_rollback_settings seeded || exit /b 1

"%system_bin%\sc.exe" start "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service running || exit /b 1
if "%rollback_previous_pid%"=="%rollback_service_pid%" exit /b 1
set "rollback_previous_pid=%rollback_service_pid%"
call :observe_rollback_settings restarted
rem Give the restarted process a bounded opportunity to flush asynchronous settings writes.
"%system_bin%\ping.exe" -n 3 127.0.0.1 >nul
call :read_rollback_service_pid || exit /b 1
if not "%rollback_previous_pid%"=="%rollback_service_pid%" exit /b 1
call :observe_rollback_settings running_settled
"%system_bin%\sc.exe" stop "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service stopped "%rollback_previous_pid%" || exit /b 1
call :observe_rollback_settings restopped

del /f /q "%rollback_link%" >nul 2>&1 || exit /b 1
if exist "%rollback_link_path%" exit /b 1
set "rollback_link="
if exist "%rollback_settings%" del /f /q "%rollback_settings%" >nul 2>&1
call :observe_rollback_settings cleaned
if exist "%rollback_settings%" exit /b 1
"%system_bin%\sc.exe" start "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service running || exit /b 1
if "%rollback_previous_pid%"=="%rollback_service_pid%" exit /b 1
set "rollback_previous_pid=%rollback_service_pid%"
"%system_bin%\ping.exe" -n 3 127.0.0.1 >nul
call :read_rollback_service_pid || exit /b 1
if not "%rollback_previous_pid%"=="%rollback_service_pid%" exit /b 1
>>"%rollback_control_report%" echo control=complete || exit /b 1
exit /b 0

:await_rollback_service
set /a rollback_service_wait=0
:poll_rollback_service
if "%~1"=="stopped" (
    "%package_dir%\src\tools\ci-probes\WindowsMsiAccessProbe.exe" --rollback-service-stopped "%install_root%" "%~2" >nul 2>&1 && exit /b 0
) else (
    call :read_rollback_service_pid && exit /b 0
)
if %rollback_service_wait% GEQ 20 exit /b 1
"%system_bin%\ping.exe" -n 2 127.0.0.1 >nul
set /a rollback_service_wait+=1
goto :poll_rollback_service

:read_rollback_service_pid
set "rollback_service_pid="
for /f "delims=" %%P in ('""%package_dir%\src\tools\ci-probes\WindowsMsiAccessProbe.exe" --rollback-service-pid "%install_root%""') do set "rollback_service_pid=%%P"
if not defined rollback_service_pid exit /b 1
exit /b 0

:observe_rollback_settings
set "rollback_observation_failed="
call :classify_rollback_settings "%~1_settings" "%rollback_settings%" || set "rollback_observation_failed=1"
call :classify_rollback_settings "%~1_alias" "%rollback_link_path%" || set "rollback_observation_failed=1"
if defined rollback_observation_failed exit /b 1
exit /b 0

:classify_rollback_settings
if not exist "%~2" (
    >>"%rollback_control_report%" echo %~1=missing
    exit /b 1
)
"%system_bin%\fc.exe" /b "%rollback_expected_settings%" "%~2" >nul 2>&1
if errorlevel 2 (
    >>"%rollback_control_report%" echo %~1=unreadable
    exit /b 1
)
if errorlevel 1 (
    >>"%rollback_control_report%" echo %~1=different
    exit /b 1
)
>>"%rollback_control_report%" echo %~1=match || exit /b 1
exit /b 0

:prepare_natural_rollback_settings
rem Use the service started by the control after it removed both synthetic names.
call :read_rollback_service_pid || exit /b 1
if not "%rollback_service_pid%"=="%rollback_previous_pid%" exit /b 1
"%system_bin%\sc.exe" stop "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service stopped "%rollback_previous_pid%" || exit /b 1
if exist "%rollback_link_path%" exit /b 1
if exist "%rollback_expected_settings%" exit /b 1
python -B -c "import os, stat, sys; s = os.lstat(sys.argv[1]); sys.exit(not (stat.S_ISREG(s.st_mode) and not s.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT and s.st_nlink == 1 and 0 < s.st_size <= 1048576))" "%rollback_settings%" >nul 2>&1 || exit /b 1
copy /b "%rollback_settings%" "%rollback_expected_settings%" >nul 2>&1 || exit /b 1
"%ComSpec%" /d /c mklink /H "%rollback_link_path%" "%rollback_settings%" >nul 2>&1 || exit /b 1
set "rollback_link=%rollback_link_path%"
call :require_natural_rollback_settings natural_frozen || exit /b 1

"%system_bin%\sc.exe" start "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service running || exit /b 1
if "%rollback_service_pid%"=="%rollback_previous_pid%" exit /b 1
set "rollback_previous_pid=%rollback_service_pid%"
"%system_bin%\ping.exe" -n 3 127.0.0.1 >nul
call :read_rollback_service_pid || exit /b 1
if not "%rollback_service_pid%"=="%rollback_previous_pid%" exit /b 1
call :require_natural_rollback_settings natural_running_settled || exit /b 1
"%system_bin%\sc.exe" stop "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service stopped "%rollback_previous_pid%" || exit /b 1
call :require_natural_rollback_settings natural_restopped || exit /b 1

rem Preserve the original fixture's running service when submitting the MSI.
"%system_bin%\sc.exe" start "%service_name%" >nul 2>&1 || exit /b 1
call :await_rollback_service running || exit /b 1
if "%rollback_service_pid%"=="%rollback_previous_pid%" exit /b 1
set "rollback_previous_pid=%rollback_service_pid%"
"%system_bin%\ping.exe" -n 3 127.0.0.1 >nul
call :read_rollback_service_pid || exit /b 1
if not "%rollback_service_pid%"=="%rollback_previous_pid%" exit /b 1
call :require_natural_rollback_settings natural_transaction_running || exit /b 1
exit /b 0

:require_natural_rollback_settings
call :observe_rollback_settings "%~1" || exit /b 1
rem Byte equality is insufficient if QSettings replaced the inode with equal bytes.
python -B -c "import os, stat, sys; a, b = map(os.lstat, sys.argv[1:]); sys.exit(not (all(stat.S_ISREG(s.st_mode) and not s.st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT and s.st_nlink == 2 for s in (a, b)) and os.path.samestat(a, b)))" "%rollback_settings%" "%rollback_link_path%" >nul 2>&1
if errorlevel 1 (
    >>"%rollback_control_report%" echo %~1_hardlink=different
    exit /b 1
)
>>"%rollback_control_report%" echo %~1_hardlink=match || exit /b 1
exit /b 0

:create_rollback_private_directory
rem The protected Program Files sibling is never part of the evidence upload tree.
set "rollback_private_candidate=%ProgramFiles%\TuPig Synergy MSI Rollback Private-%RANDOM%-%RANDOM%-%RANDOM%"
mkdir "%rollback_private_candidate%" >nul 2>&1 || exit /b 1
set "rollback_private_dir=%rollback_private_candidate%"
"%system_bin%\icacls.exe" "%rollback_private_dir%" /inheritance:r /grant:r "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" >nul 2>&1 || exit /b 1
exit /b 0

:release_rollback_private_directory
if not defined rollback_private_dir exit /b 0
if exist "%rollback_private_dir%\synthetic.conf" del /f /q "%rollback_private_dir%\synthetic.conf" >nul 2>&1
if exist "%rollback_private_dir%\expected.conf" del /f /q "%rollback_private_dir%\expected.conf" >nul 2>&1
rd "%rollback_private_dir%" >nul 2>&1 || exit /b 1
set "rollback_private_dir="
exit /b 0

:cleanup_partial_stage_rollback
if defined rollback_link if exist "%rollback_link%" del /f /q "%rollback_link%" >nul 2>&1
call :release_rollback_private_directory
if errorlevel 1 echo ERROR: Could not clean private rollback settings.
if not defined candidate_started exit /b 0
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" SYNERGY_REMOVE_DATA=1 /qn /norestart /L*v "%evidence%\partial-stage-rollback-recovery.log"
set "partial_stage_rollback_recovery_result=%ERRORLEVEL%"
>"%evidence%\partial-stage-rollback-recovery-msi-exit-code.txt" echo %partial_stage_rollback_recovery_result%
if "%partial_stage_rollback_recovery_result%"=="0" exit /b 0
start "" /wait "%system_bin%\msiexec.exe" /x "%package%" /qn /norestart /L*v "%evidence%\partial-stage-rollback-fallback-recovery.log"
>"%evidence%\partial-stage-rollback-fallback-recovery-msi-exit-code.txt" echo %ERRORLEVEL%
exit /b 0

:check_partial_stage_rollback_file
if not exist "%~2" (
    >>"%evidence%\partial-stage-rollback-byte-results.txt" echo %~1=missing
    exit /b 1
)
"%system_bin%\fc.exe" /b "%~3" "%~2" >nul 2>&1
if not "%ERRORLEVEL%"=="0" (
    >>"%evidence%\partial-stage-rollback-byte-results.txt" echo %~1=different
    exit /b 1
)
>>"%evidence%\partial-stage-rollback-byte-results.txt" echo %~1=match
exit /b 0

:verify_partial_stage_rollback_ownership
if /i not "%install_root%"=="%ProgramFiles%\TuPig Synergy MSI Partial Stage Rollback Test" exit /b 1
if /i not "%evidence%"=="%package_dir%\r3-test-evidence\windows-msi-partial-stage-rollback" exit /b 1
exit /b 0

:unsafe_host
echo ERROR: Use a fresh, elevated disposable Windows test host and unused directories.
exit /b 1

:usage
echo Usage: %~nx0 --disposable package-directory custom-install-directory evidence-directory [--dpi-runtime]
echo Usage: %~nx0 --remove-data-disposable package-directory custom-install-directory evidence-directory
echo Usage: %~nx0 --rollback-data-disposable package-directory custom-install-directory evidence-directory
echo Usage: %~nx0 --upgrade-disposable package-directory custom-install-directory evidence-directory official-2.1.23-msi
echo Usage: %~nx0 --upgrade-no-argument package-directory custom-install-directory evidence-directory official-2.1.23-msi
echo Usage: %~nx0 --upgrade-inherited-acl package-directory custom-install-directory evidence-directory official-2.1.23-msi
echo Usage: %~nx0 --occupancy-ui package-directory fixed-occupancy-install-directory evidence-directory official-2.1.23-msi candidate-sha256
echo Usage: %~nx0 --occupancy-error-1610 package-directory fixed-1610-install-directory evidence-directory official-2.1.23-msi candidate-sha256
echo Usage: %~nx0 --occupancy-error-1611 package-directory fixed-1610-install-directory evidence-directory official-2.1.23-msi candidate-sha256
echo Usage: %~nx0 --occupancy-rm-shape package-directory fixed-1610-install-directory evidence-directory official-2.1.23-msi candidate-sha256
exit /b 2
