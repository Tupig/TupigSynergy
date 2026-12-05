# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.21)

if(NOT DEFINED MSI_LOG OR NOT EXISTS "${MSI_LOG}" OR IS_DIRECTORY "${MSI_LOG}")
  message(FATAL_ERROR "MSI partial-stage rollback log is missing")
endif()

# Scan only fixed action and diagnostic records. Do not print MSI_LOG contents:
# it can contain installer paths even when deferred CustomActionData is hidden.
file(STRINGS "${MSI_LOG}" stage_rejection REGEX "DATA_REMOVAL_STAGE_REJECT:source-identity")
file(STRINGS "${MSI_LOG}" invoked_rollback
  REGEX "Invoking remote custom action\\. .*Entrypoint: RollbackDataRemoval( |$)")
file(STRINGS "${MSI_LOG}" invoked_commit
  REGEX "Invoking remote custom action\\. .*Entrypoint: CommitDataRemoval( |$)")

if(NOT stage_rejection)
  message(FATAL_ERROR "MSI did not report the expected fixed stage rejection")
endif()
if(NOT invoked_rollback)
  message(FATAL_ERROR "MSI did not invoke deferred rollback")
endif()
if(invoked_commit)
  message(FATAL_ERROR "MSI invoked commit after a rejected stage")
endif()

message(STATUS "MSI partial-stage rollback was invoked without commit")
