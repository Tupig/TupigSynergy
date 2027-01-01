# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

if(WIN32)
  synergy_add_test(
    NAME ArchNetworkWinsockTests
    DEPENDS arch
    LIBS base ws2_32 version
    SOURCE ArchNetworkWinsockTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/arch"
  )

  synergy_add_test(
    NAME ArchMiscWindowsTests
    DEPENDS arch
    LIBS base version
    SOURCE ArchMiscWindowsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/arch"
  )

  synergy_add_test(
    NAME ArchDaemonWindowsTests
    DEPENDS arch
    LIBS base version
    SOURCE ArchDaemonWindowsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/arch"
  )

  synergy_add_test(
    NAME ArchMultithreadWindowsTests
    DEPENDS arch
    LIBS base version
    SOURCE ArchMultithreadWindowsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/arch"
  )
endif()
