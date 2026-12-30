# SPDX-FileCopyrightText: (C) 2026 TuPig
# SPDX-License-Identifier: MIT

# 独立构建入口。
#
# CI 的检查作业只需要这个工具，不需要 Qt/vcpkg，所以给它们一个最小工程：
#
#   cmake -S src/tools/ci-tool/standalone -B <build-dir> -DCMAKE_BUILD_TYPE=Release
#   cmake --build <build-dir>
#
# 规则本身在上一级，与主构建共用同一份，避免两处目标定义漂移。

cmake_minimum_required(VERSION 3.20)

project(SynergyCiTool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/.." synergy-ci)
