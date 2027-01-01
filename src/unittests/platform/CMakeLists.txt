# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

if(WIN32)
synergy_add_test(
  NAME InstallRootAclTests
  DEPENDS synergy-msi-acl
  LIBS advapi32
  SOURCE InstallRootAclTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/msi-acl"
)

# msi-acl 不在 src/lib 下，测试要自己找到它的头文件。
target_include_directories(InstallRootAclTests PRIVATE "${CMAKE_SOURCE_DIR}/src")

# synergy-msi-acl 用静态 CRT：它进 MSI 的 DLL，不能依赖运行库 DLL 随包分发。
# 测试必须跟着用静态 CRT，否则链接器会报 RuntimeLibrary 不匹配。
set_target_properties(InstallRootAclTests PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

  synergy_add_test(
    NAME UpdateInstallerTests
    DEPENDS platform
    SOURCE UpdateInstallerTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )

  synergy_add_test(
    NAME WindowsInstalledLogsTests
    DEPENDS common
    LIBS advapi32
    SOURCE WindowsInstalledLogsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
  )

  synergy_add_test(
    NAME WindowsDataPathsTests
    DEPENDS common
    LIBS advapi32
    SOURCE WindowsDataPathsTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/common"
  )
endif()
