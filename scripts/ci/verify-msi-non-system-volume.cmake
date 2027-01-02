# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.21)

# Real MSI acceptance for issue #576 on a non-system volume.
#
# Runs only on an ephemeral GitHub-hosted Windows runner. Creates a brand-new
# VHD attached as drive S: (refusing to run if S: already exists), gives its
# root the permissive Authenticated Users ACL of a real non-system volume, and
# then exercises:
#   1. Fresh install of the candidate into a multi-level missing path
#      S:\Program Files\TuPig Synergy (previously failed with 25001).
#   2. Upgrade from official v2.1.26 installed under S:\Program Files to the
#      candidate without passing INSTALL_ROOT, checking root DACL, owner and
#      preserved user configuration data.
#   3. Negative checks: an explicit permissive write grant on the leaf and a
#      non-empty pre-existing folder are still refused with error 25001 before
#      InstallInitialize.
#
# Cleanup (uninstall leftovers, detach and delete the VHD) runs in this outer
# process even when the inner verification stage fails.

if(NOT DEFINED PACKAGE_DIR OR NOT DEFINED LEGACY_MSI OR NOT DEFINED EVIDENCE_DIR)
  message(FATAL_ERROR "Pass PACKAGE_DIR, LEGACY_MSI and EVIDENCE_DIR")
endif()

set(drive_root "S:/")
set(volume_drive "S:")
set(install_root "${volume_drive}/Program Files/TuPig Synergy")
set(vhd_path "$ENV{RUNNER_TEMP}/synergy-non-system-volume-test.vhd")
set(system32 "$ENV{SystemRoot}/System32")
set(msiexec "${system32}/msiexec.exe")

function(run_capture log_name out_result)
  cmake_parse_arguments(ARG "" "" "COMMAND" ${ARGN})
  execute_process(
    COMMAND ${ARG_COMMAND}
    RESULT_VARIABLE result
    OUTPUT_FILE "${EVIDENCE_DIR}/${log_name}.out"
    ERROR_FILE "${EVIDENCE_DIR}/${log_name}.err"
  )
  set(${out_result} "${result}" PARENT_SCOPE)
endfunction()

function(diskpart_run name content)
  set(script "${EVIDENCE_DIR}/${name}.txt")
  # diskpart scripts require Windows backslash paths and CRLF line endings.
  string(REPLACE "\n" "\r\n" crlf "${content}")
  file(WRITE "${script}" "${crlf}\r\n")
  execute_process(
    COMMAND "${system32}/diskpart.exe" /s "${script}"
    RESULT_VARIABLE result
    OUTPUT_FILE "${EVIDENCE_DIR}/${name}.out"
    ERROR_FILE "${EVIDENCE_DIR}/${name}.err"
  )
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "diskpart ${name} failed with ${result}")
  endif()
endfunction()

if(DEFINED INNER_STAGE)
  # ---------------- Inner stage: runs once the volume is mounted -------------
  file(GLOB packages "${PACKAGE_DIR}/*.msi")
  list(LENGTH packages package_count)
  if(NOT package_count EQUAL 1)
    message(FATAL_ERROR "Expected exactly one candidate MSI in ${PACKAGE_DIR}, got ${package_count}")
  endif()
  list(GET packages 0 package)
  message(STATUS "Candidate MSI: ${package}")

  # Write a real .bat file and execute it so quoting matches the project's
  # existing batch harness exactly (CMake-built cmd /c strings mangle quotes).
  set(install_root "${volume_drive}/Program Files/TuPig Synergy")
  string(REPLACE "/" "\\" install_root "${install_root}")
  function(msi_install msi log_name)
    cmake_parse_arguments(ARG "" "" "EXTRA" ${ARGN})
    string(REPLACE "/" "\\" msi_win "${msi}")
    set(log "${EVIDENCE_DIR}/${log_name}.log")
    string(REPLACE "/" "\\" log_win "${log}")
    set(extras "")
    foreach(x IN LISTS ARG_EXTRA)
      string(REPLACE "/" "\\" xw "${x}")
      string(FIND "${xw}" "=" eq_pos)
      if(eq_pos GREATER 0)
        string(SUBSTRING "${xw}" 0 ${eq_pos} prop_key)
        math(EXPR val_start "${eq_pos} + 1")
        string(SUBSTRING "${xw}" ${val_start} -1 prop_val)
        string(APPEND extras " ${prop_key}=\"${prop_val}\"")
      else()
        string(APPEND extras " \"${xw}\"")
      endif()
    endforeach()
    set(bat "${EVIDENCE_DIR}/run-${log_name}.bat")
    file(WRITE "${bat}" "@echo off\r\nstart \"\" /wait \"${msiexec}\" /i \"${msi_win}\"${extras} /qn /norestart /L*v \"${log_win}\"\r\nexit /b %ERRORLEVEL%\r\n")
    execute_process(
      COMMAND cmd.exe /c "${bat}"
      RESULT_VARIABLE result
      OUTPUT_FILE "${EVIDENCE_DIR}/${log_name}.run.out"
      ERROR_FILE "${EVIDENCE_DIR}/${log_name}.run.err"
      TIMEOUT 300
    )
    if(NOT result EQUAL 0)
      message(FATAL_ERROR "${log_name} failed with exit code ${result} (log: ${log})")
    endif()
  endfunction()

  function(check_service_running label)
    execute_process(
      COMMAND powershell.exe -NoProfile -Command "
        for (\$i = 0; \$i -lt 30; \$i++) {
          \$svc = Get-Service -Name 'TuPig Synergy' -ErrorAction SilentlyContinue;
          if (\$svc -and \$svc.Status -eq 'Running') { Write-Output 'SERVICE_RUNNING'; exit 0 }
          Start-Sleep -Seconds 1
        }
        exit 31
      "
      RESULT_VARIABLE svc_result
      OUTPUT_FILE "${EVIDENCE_DIR}/${label}-service.out"
    )
    if(NOT svc_result EQUAL 0)
      message(FATAL_ERROR "${label}: TuPig Synergy service is not running")
    endif()
  endfunction()

  function(require_root_protected root label)
    execute_process(
      COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "
        \$acl = Get-Acl -LiteralPath '${root}';
        \$owner = (\$acl.Owner);
        \$sd = New-Object System.Security.AccessControl.DirectorySecurity;
        Write-Output ('OWNER=' + \$owner);
        Write-Output ('PROTECTED=' + \$acl.AreAccessRulesProtected);
        if (\$owner -notin @('BUILTIN\\Administrators', 'NT AUTHORITY\\SYSTEM')) { exit 11 }
        if (-not \$acl.AreAccessRulesProtected) { exit 12 }
        foreach (\$rule in \$acl.Access) {
          if (\$rule.AccessControlType -ne [System.Security.AccessControl.AccessControlType]::Allow) { exit 13 }
          \$sid = \$rule.IdentityReference.Translate([System.Security.Principal.SecurityIdentifier]).Value;
          if (\$sid -notin @('S-1-5-18', 'S-1-5-32-544', 'S-1-5-32-545')) { exit 14 }
          if (\$sid -eq 'S-1-5-32-545' -and (\$rule.FileSystemRights -band [System.Security.AccessControl.FileSystemRights]::Write)) { exit 15 }
        }
        Write-Output 'ROOT_ACL_OK'
      "
      RESULT_VARIABLE acl_result
      OUTPUT_FILE "${EVIDENCE_DIR}/${label}-root-acl.out"
      ERROR_FILE "${EVIDENCE_DIR}/${label}-root-acl.err"
    )
    if(NOT acl_result EQUAL 0)
      file(READ "${EVIDENCE_DIR}/${label}-root-acl.out" acl_out)
      message(FATAL_ERROR "${label}: install root ACL/owner check failed (${acl_result}):\n${acl_out}")
    endif()
  endfunction()

  function(check_bin_acl label)
    execute_process(
      COMMAND "${system32}/icacls.exe" bin /save "${EVIDENCE_DIR}/${label}-bin.sddl" /T
      WORKING_DIRECTORY "${install_root}"
      RESULT_VARIABLE save_result
    )
    if(NOT save_result EQUAL 0)
      message(FATAL_ERROR "${label}: icacls /save for bin failed")
    endif()
    execute_process(
      COMMAND "${CMAKE_COMMAND}" "-DACL_PATH=${EVIDENCE_DIR}/${label}-bin.sddl" "-DPROGRAM_DIRECTORY=bin"
              -P "${CMAKE_CURRENT_LIST_DIR}/verify-msi-runtime-acl.cmake"
      RESULT_VARIABLE bin_result
      OUTPUT_FILE "${EVIDENCE_DIR}/${label}-bin-check.out"
    )
    if(NOT bin_result EQUAL 0)
      message(FATAL_ERROR "${label}: bin DACL check failed")
    endif()
  endfunction()

  if(INNER_STAGE STREQUAL "fresh")
    message(STATUS "Stage 1: fresh install into multi-level missing path on non-system volume")
    if(EXISTS "S:/Program Files")
      message(FATAL_ERROR "S:/Program Files should not exist before the multi-level fresh install")
    endif()
    msi_install("${package}" fresh-install EXTRA "INSTALL_ROOT=${install_root}")
    foreach(rel "bin/synergy.exe" "bin/uninstall.exe")
      if(NOT EXISTS "${install_root}/${rel}")
        message(FATAL_ERROR "Fresh install missing ${rel}")
      endif()
    endforeach()
    require_root_protected("${install_root}" fresh)
    check_bin_acl(fresh)
    check_service_running(fresh)
    # Seed a known user configuration file for later upgrade retention checks.
    set(config_file "${install_root}/user/shared/TuPig Synergy.conf")
    if(NOT EXISTS "${config_file}")
      message(FATAL_ERROR "Expected shared config path directory missing: ${config_file}")
    endif()
    message(STATUS "Stage 1 PASS")
  elseif(INNER_STAGE STREQUAL "upgrade_prep")
    message(STATUS "Stage 2: install official v2.1.26 into S:/Program Files and seed data")
    # Pre-create the intermediate Program Files directory so v2.1.26 (which
    # predates this fix) also accepts its parent on the permissive volume.
    file(MAKE_DIRECTORY "${volume_drive}/Program Files")
    msi_install("${LEGACY_MSI}" legacy-install EXTRA "INSTALL_ROOT=${install_root}")
    set(config_file "${install_root}/user/shared/TuPig Synergy.conf")
    if(NOT EXISTS "${config_file}")
      message(FATAL_ERROR "Legacy install did not create ${config_file}")
    endif()
    file(APPEND "${config_file}" "\n# NON_SYSTEM_VOLUME_UPGRADE_SENTINEL_576\n")
    message(STATUS "Stage 2 prep PASS")
  elseif(INNER_STAGE STREQUAL "upgrade_run")
    message(STATUS "Stage 2: upgrade without INSTALL_ROOT argument and verify retention")
    msi_install("${package}" upgrade-install)
    if(NOT EXISTS "${install_root}/bin/synergy.exe" OR NOT EXISTS "${install_root}/bin/uninstall.exe")
      message(FATAL_ERROR "Upgrade did not keep the product payload at the non-system-volume root")
    endif()
    execute_process(
      COMMAND powershell.exe -NoProfile -Command "
        \$items = Get-ChildItem 'HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall' |
          ForEach-Object { Get-ItemProperty \$_.PSPath } |
          Where-Object { \$_.DisplayName -eq 'TuPig Synergy' };
        \$loc = (\$items | Select-Object -First 1 -ExpandProperty InstallLocation);
        Write-Output ('INSTALL_LOCATION=' + \$loc);
        if ([string]::IsNullOrEmpty(\$loc)) { exit 21 }
        if ((\$loc.TrimEnd('\\')).ToLowerInvariant() -ne 's:\\program files\\tupig synergy') { exit 22 }
      "
      RESULT_VARIABLE loc_result
      OUTPUT_FILE "${EVIDENCE_DIR}/upgrade-location.out"
    )
    if(NOT loc_result EQUAL 0)
      file(READ "${EVIDENCE_DIR}/upgrade-location.out" loc_out)
      message(FATAL_ERROR "Registered InstallLocation mismatch after upgrade:\n${loc_out}")
    endif()
    set(config_file "${install_root}/user/shared/TuPig Synergy.conf")
    if(NOT EXISTS "${config_file}")
      message(FATAL_ERROR "User config missing after upgrade")
    endif()
    file(READ "${config_file}" config_text)
    string(FIND "${config_text}" "NON_SYSTEM_VOLUME_UPGRADE_SENTINEL_576" sentinel_pos)
    if(sentinel_pos LESS 0)
      message(FATAL_ERROR "User configuration content was not preserved across the upgrade")
    endif()
    require_root_protected("${install_root}" upgraded)
    check_bin_acl(upgraded)
    check_service_running(upgraded)
    message(STATUS "Stage 2 PASS")
  elseif(INNER_STAGE STREQUAL "rejections")
    message(STATUS "Stage 3: explicit leaf write grant and non-empty folder are still rejected")
    foreach(case_name explicit_acl non_empty)
      set(target "${volume_drive}/${case_name}")
      file(MAKE_DIRECTORY "${target}")
      if(case_name STREQUAL "explicit_acl")
        execute_process(
          COMMAND "${system32}/icacls.exe" "${target}" /grant "*S-1-5-11:(WD,AD)"
          RESULT_VARIABLE grant_result
        )
        if(NOT grant_result EQUAL 0)
          message(FATAL_ERROR "Failed to grant explicit write ACL for negative case")
        endif()
      else()
        file(WRITE "${target}/planted.txt" "must remain untouched")
      endif()
      string(REPLACE "/" "\\" target_w "${target}")
      string(REPLACE "/" "\\" package_w "${package}")
      string(REPLACE "/" "\\" log_w "${EVIDENCE_DIR}/reject-${case_name}.log")
      set(rbat "${EVIDENCE_DIR}/run-reject-${case_name}.bat")
      file(WRITE "${rbat}" "@echo off\r\nstart \"\" /wait \"${msiexec}\" /i \"${package_w}\" INSTALL_ROOT=\"${target_w}\" /qn /norestart /L*v \"${log_w}\"\r\nexit /b %ERRORLEVEL%\r\n")
      execute_process(
        COMMAND cmd.exe /c "${rbat}"
        RESULT_VARIABLE reject_code
        TIMEOUT 300
      )
      if(NOT reject_code EQUAL 1603)
        message(FATAL_ERROR "Expected 1603 rejection for ${case_name}, got ${reject_code}")
      endif()
      execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DMSI_LOG=${EVIDENCE_DIR}/reject-${case_name}.log"
                -P "${CMAKE_CURRENT_LIST_DIR}/verify-msi-rejection-log.cmake"
        RESULT_VARIABLE reject_log_check
      )
      if(NOT reject_log_check EQUAL 0)
        message(FATAL_ERROR "Rejection log contract failed for ${case_name}")
      endif()
      if(EXISTS "${target}/bin")
        message(FATAL_ERROR "Rejected install wrote payload into ${target}/bin")
      endif()
      if(EXISTS "${target}/planted.txt")
        file(READ "${target}/planted.txt" planted_text)
        if(NOT planted_text STREQUAL "must remain untouched")
          message(FATAL_ERROR "Planted file content changed during rejected install")
        endif()
      endif()
      file(REMOVE_RECURSE "${target}")
    endforeach()
    message(STATUS "Stage 3 PASS")
  else()
    message(FATAL_ERROR "Unknown INNER_STAGE=${INNER_STAGE}")
  endif()
  return()
endif()

# ----------------------------- Outer runner --------------------------------
if(NOT "$ENV{GITHUB_ACTIONS}" STREQUAL "true" OR NOT "$ENV{RUNNER_ENVIRONMENT}" STREQUAL "github-hosted")
  message(FATAL_ERROR "Refusing to run outside an ephemeral GitHub-hosted runner")
endif()
if(NOT EXISTS "${LEGACY_MSI}" OR IS_DIRECTORY "${LEGACY_MSI}")
  message(FATAL_ERROR "Legacy MSI not found: ${LEGACY_MSI}")
endif()
file(SHA256 "${LEGACY_MSI}" legacy_hash)
if(NOT legacy_hash STREQUAL "520f446d9122bae55f651c5be0bd3e13bf634cebc4007074d0367a01b340d1ad")
  message(FATAL_ERROR "Legacy v2.1.26 MSI SHA-256 mismatch: ${legacy_hash}")
endif()
if(EXISTS "${drive_root}" OR EXISTS "${vhd_path}")
  message(FATAL_ERROR "Drive S: or VHD path already exists; refusing to touch an existing volume")
endif()
if(EXISTS "${EVIDENCE_DIR}")
  message(FATAL_ERROR "Evidence directory already exists: ${EVIDENCE_DIR}")
endif()
file(MAKE_DIRECTORY "${EVIDENCE_DIR}")

# Mount a dedicated NTFS VHD as S: and give its root the exact permissive shape
# observed on a non-system volume (explicit AU (M) plus (OI)(CI)(IO)(M)).
string(REPLACE "/" "\\" vhd_win "${vhd_path}")
diskpart_run(create-attach "
create vdisk file=\"${vhd_win}\" maximum=512 type=fixed
select vdisk file=\"${vhd_win}\"
attach vdisk
create partition primary
format quick fs=ntfs label=\"SynergyNSVol\"
assign letter=S
")

set(mounted FALSE)
foreach(attempt RANGE 1 20)
  if(EXISTS "${drive_root}")
    set(mounted TRUE)
    break()
  endif()
  execute_process(COMMAND powershell.exe -NoProfile -Command "Start-Sleep -Seconds 1" OUTPUT_QUIET ERROR_QUIET)
endforeach()
set(overall_result 0)

if(NOT mounted)
  message(SEND_ERROR "Drive S: did not appear after attaching VHD")
  set(overall_result 1)
endif()

if(overall_result EQUAL 0)
  execute_process(
    COMMAND powershell.exe -NoProfile -Command "
      \$v = Get-Volume -DriveLetter S -ErrorAction Stop;
      Write-Output (\$v.DriveType.ToString() + ' ' + \$v.FileSystemType);
      if (\$v.DriveType -ne 'Fixed' -or \$v.FileSystemType -ne 'NTFS' -or \$v.DriveLetter -eq 'C') { exit 9 }
    "
    RESULT_VARIABLE vol_check
    OUTPUT_FILE "${EVIDENCE_DIR}/volume-info.out"
  )
  if(NOT vol_check EQUAL 0)
    message(SEND_ERROR "Attached S: is not a fixed NTFS non-system volume")
    set(overall_result 1)
  endif()
endif()

if(overall_result EQUAL 0)
  foreach(cmd_args IN ITEMS
      "/setowner *S-1-5-32-544"
      "/inheritance:r"
      "/grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F *S-1-5-11:(M) *S-1-5-11:(OI)(CI)(IO)M *S-1-5-32-545:(RX)")
    separate_arguments(arg_list WINDOWS_COMMAND "${cmd_args}")
    execute_process(COMMAND "${system32}/icacls.exe" "${volume_drive}/." ${arg_list} RESULT_VARIABLE icacls_result)
    if(NOT icacls_result EQUAL 0)
      message(SEND_ERROR "icacls ${cmd_args} failed with ${icacls_result}")
      set(overall_result 1)
      break()
    endif()
  endforeach()
  run_capture(volume-root-acl OUT_UNUSED COMMAND "${system32}/icacls.exe" "${volume_drive}")
endif()

# Run each verification phase in its own child script so a failure in one phase
# never skips cleanup, and cleanup of a previous install between phases is
# explicit and checked.
file(GLOB outer_packages "${PACKAGE_DIR}/*.msi")
set(package_for_uninstall "${outer_packages}")

# Uninstall via a real .bat file so quoting and exit codes are deterministic.
function(run_uninstall extra name out_rc use_legacy)
  set(target_msi "${package_for_uninstall}")
  if(use_legacy)
    set(target_msi "${LEGACY_MSI}")
  endif()
  string(REPLACE "/" "\\" msi_w "${target_msi}")
  string(REPLACE "/" "\\" log_w "${EVIDENCE_DIR}/${name}.log")
  set(bat "${EVIDENCE_DIR}/${name}.bat")
  file(WRITE "${bat}" "@echo off\r\nstart \"\" /wait \"${msiexec}\" /x \"${msi_w}\" ${extra} /qn /norestart /L*v \"${log_w}\"\r\nexit /b %ERRORLEVEL%\r\n")
  execute_process(
    COMMAND cmd.exe /c "${bat}"
    RESULT_VARIABLE rc
    TIMEOUT 300
  )
  set(${out_rc} "${rc}" PARENT_SCOPE)
endfunction()

function(run_inner stage)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DINNER_STAGE=${stage}" "-DPACKAGE_DIR=${PACKAGE_DIR}"
            "-DLEGACY_MSI=${LEGACY_MSI}" "-DEVIDENCE_DIR=${EVIDENCE_DIR}"
            -P "${CMAKE_CURRENT_LIST_FILE}"
    RESULT_VARIABLE inner_rc
  )
  if(NOT inner_rc EQUAL 0)
    message(SEND_ERROR "Inner stage ${stage} failed with ${inner_rc}")
    set(overall_result 1 PARENT_SCOPE)
  endif()
endfunction()

# Stage 1: fresh multi-level install, verify, then uninstall cleanly.
if(overall_result EQUAL 0)
  run_inner(fresh)
  run_uninstall("SYNERGY_REMOVE_DATA=1" "uninstall-after-fresh" fresh_uninstall_rc FALSE)
  if(NOT fresh_uninstall_rc EQUAL 0 AND NOT fresh_uninstall_rc EQUAL 1605)
    message(SEND_ERROR "Uninstall after fresh install failed with ${fresh_uninstall_rc}")
    set(overall_result 1)
  endif()
  if(EXISTS "${install_root}")
    # Remove only the exact test install directory inside our private VHD.
    file(REMOVE_RECURSE "${install_root}")
  endif()
endif()

# Stage 2: legacy 2.1.26 install -> upgrade to candidate -> retention checks -> uninstall.
if(overall_result EQUAL 0)
  run_inner(upgrade_prep)
  if(overall_result EQUAL 0)
    run_inner(upgrade_run)
  endif()
  run_uninstall("SYNERGY_REMOVE_DATA=1" "uninstall-after-upgrade" upgrade_uninstall_rc FALSE)
  if(NOT upgrade_uninstall_rc EQUAL 0 AND NOT upgrade_uninstall_rc EQUAL 1605)
    message(SEND_ERROR "Uninstall after upgrade failed with ${upgrade_uninstall_rc}")
    set(overall_result 1)
  endif()
  if(EXISTS "${install_root}")
    file(REMOVE_RECURSE "${install_root}")
  endif()
endif()

# Stage 3: negative rejections (no product left installed).
if(overall_result EQUAL 0)
  run_inner(rejections)
endif()

# Outer unconditional cleanup of product and VHD.
run_uninstall("" "cleanup-legacy" cleanup_legacy_rc TRUE)
run_uninstall("SYNERGY_REMOVE_DATA=1" "cleanup-candidate" cleanup_cand_rc FALSE)
execute_process(COMMAND powershell.exe -NoProfile -Command "Start-Sleep -Seconds 3" OUTPUT_QUIET ERROR_QUIET)
diskpart_run(detach-vdisk "
select vdisk file=\"${vhd_win}\"
detach vdisk
")
file(REMOVE "${vhd_path}")

if(NOT overall_result EQUAL 0)
  message(FATAL_ERROR "Non-system volume MSI acceptance failed (see errors and logs above)")
endif()
message(STATUS "Non-system volume MSI acceptance PASS (all stages, cleanup completed)")
