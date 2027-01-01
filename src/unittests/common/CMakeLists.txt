# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

synergy_add_test(
  NAME IpcTokenTests
  DEPENDS common
  SOURCE IpcTokenTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
)

synergy_add_test(
  NAME RelativePathTests
  DEPENDS common
  SOURCE RelativePathTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
)

synergy_add_test(
  NAME SettingsDefaultsTests
  DEPENDS common
  SOURCE SettingsDefaultsTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
)

synergy_add_test(
  NAME QSettingsProxyTests
  DEPENDS common
  SOURCE QSettingsProxyTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
)
