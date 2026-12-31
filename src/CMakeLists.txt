# SPDX-FileCopyrightText: (C) 2024 Deskflow Developers
# SPDX-FileCopyrightText: (C) 2012 - 2024 Symless Ltd
# SPDX-FileCopyrightText: (C) 2009 - 2012 Nick Bolton
# SPDX-License-Identifier: MIT

add_subdirectory(lib)
add_subdirectory(apps)
add_subdirectory(tools)

# 测试默认关闭：它们要链 Qt6::Test 并多编一套可执行文件，
# 日常构建和发布包都用不到，只有本机验证和 CI 的测试作业才打开。
option(BUILD_TESTS "Build the unit tests" OFF)
# 单测强依赖 Qt6 的 Test 模块。Qt5 回退构建里 Qt6::* 是 Qt5::* 的别名，
# 再 find_package(Qt6 Test) 会撞上别名报「Targets Defined」，所以只在 Qt6 下挂。
if(BUILD_TESTS AND QT_VERSION_MAJOR EQUAL 6)
  add_subdirectory(unittests)
elseif(BUILD_TESTS)
  message(STATUS "BUILD_TESTS=ON but Qt${QT_VERSION_MAJOR} selected; unit tests require Qt6 - skipping")
endif()

