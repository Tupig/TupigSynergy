# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED MSI_LOG OR NOT EXISTS "${MSI_LOG}" OR IS_DIRECTORY "${MSI_LOG}")
  message(FATAL_ERROR "MSI rejection log is missing")
endif()

# Windows Installer can write UTF-16LE. Let CMake honor the log's BOM.
file(STRINGS "${MSI_LOG}" rejects REGEX "^SynergyRejectInstallRoot$")
file(STRINGS "${MSI_LOG}" transaction REGEX "Doing action: (InstallInitialize|RemoveExistingProducts)( |$)")
if(NOT rejects)
  message(FATAL_ERROR "MSI did not log the install-root rejection")
endif()
if(transaction)
  message(FATAL_ERROR "MSI entered the install transaction despite the root rejection")
endif()

message(STATUS "MSI rejected the install root before starting the transaction")
