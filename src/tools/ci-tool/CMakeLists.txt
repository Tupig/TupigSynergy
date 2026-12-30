# SPDX-FileCopyrightText: (C) 2026 TuPig
# SPDX-License-Identifier: MIT

# CI 检查工具集的构建规则。
#
# 这里只定义目标，不设 project() 或 cmake_minimum_required：同一个文件
# 既被主构建（add_subdirectory）引用，也被独立构建（cmake -S src/tools/ci-tool）
# 引用。独立构建时由外面的顶层 CMakeLists.txt 提供这些声明。
#
# 工具不依赖 Qt：Linux 的检查作业没有库内 Qt 树。

add_executable(synergy-ci
  Json.cpp
  Text.cpp
  Xml.cpp
  Pe.cpp
  QtPackages.cpp
  Commands.cpp
  CommandVersion.cpp
  CommandEncoding.cpp
  CommandTranslations.cpp
  CommandReleaseVariants.cpp
  CommandSbom.cpp
  CommandCve.cpp
  CommandQtTree.cpp
  CommandTrimQtSdk.cpp
  CommandTestTrim.cpp
  main.cpp
)

target_compile_features(synergy-ci PRIVATE cxx_std_20)

if(MSVC)
  target_compile_options(synergy-ci PRIVATE /W4 /permissive- /utf-8)
else()
  target_compile_options(synergy-ci PRIVATE -Wall -Wextra -Wpedantic)
endif()

# 输出到固定子目录，CI 按这个路径取可执行文件。
set_target_properties(synergy-ci PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ci-tool")
