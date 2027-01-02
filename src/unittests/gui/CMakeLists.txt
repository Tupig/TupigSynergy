# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

# gui 库纯逻辑面的测试。这些被测类不依赖事件循环和系统特权：
# 版本比较（UpdateVersion）、核心日志分帧（CoreLogFramer）、
# 输入验证器 / 按键序列 / 屏幕列表（GuiLogicTests）。
#
# gui 库的头文件按 "update/UpdateVersion.h" 这类相对 src/lib/gui 的路径引用，
# 与 InstallRootAclTests 一样显式给测试目标加上 src 根目录。

synergy_add_test(
  NAME UpdateVersionTests
  DEPENDS gui
  SOURCE UpdateVersionTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/gui"
)
target_include_directories(UpdateVersionTests PRIVATE "${CMAKE_SOURCE_DIR}/src/lib/gui")

synergy_add_test(
  NAME CoreLogFramerTests
  DEPENDS gui
  SOURCE CoreLogFramerTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/gui"
)
target_include_directories(CoreLogFramerTests PRIVATE "${CMAKE_SOURCE_DIR}/src/lib/gui")

synergy_add_test(
  NAME GuiLogicTests
  DEPENDS gui
  SOURCE GuiLogicTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/gui"
)
target_include_directories(GuiLogicTests PRIVATE "${CMAKE_SOURCE_DIR}/src/lib/gui")
