cmake_minimum_required(VERSION 3.21)

foreach(entry IN ITEMS SynergyResolveInstallRoot SynergyGuardInstallRoot)
  file(STRINGS "${LCOV_FILE}" matches REGEX "^FNDA:[1-9][0-9]*,${entry}$")
  if(NOT matches)
    message(FATAL_ERROR "Missing positive MSI coverage count for ${entry}")
  endif()
  message(STATUS "${matches}")
endforeach()
