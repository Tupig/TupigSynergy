# SPDX-FileCopyrightText: (C) 2026 TuPig
# SPDX-License-Identifier: MIT

# Windows CI 安装验收探针。
#
# 这些是可执行程序，不是单元测试：GitHub 上的 MSI 布局校验脚本
# （scripts/ci/verify-msi-install-layout.bat 和 run-windows-core-dpi.py）在安装完
# 包之后显式调用它们，用来读回 MSI 的实际状态。
#
# 除 WindowsMsiAccessProbe 外全部 EXCLUDE_FROM_ALL：默认构建不编译，CI 显式
# --target 时才产出。WindowsMsiAccessProbe 是例外，见其定义处的说明。
#
# 整个目录只在 Windows 上参与构建。

if(NOT WIN32)
  return()
endif()

# 探针输出到固定目录，CI 脚本按这个路径取可执行文件。
set(ci_probe_output_dir "${CMAKE_BINARY_DIR}/src/tools/ci-probes")

# 由一次性打包核心验收夹具显式调用。
add_executable(WindowsCoreDpiProbe EXCLUDE_FROM_ALL WindowsCoreDpiProbe.cpp)
set_target_properties(WindowsCoreDpiProbe PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${ci_probe_output_dir}")
target_compile_definitions(WindowsCoreDpiProbe PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(WindowsCoreDpiProbe PRIVATE Qt::Core advapi32 iphlpapi user32 ws2_32)

add_executable(WindowsCoreDpiDriver EXCLUDE_FROM_ALL WindowsCoreDpiDriver.cpp)
set_target_properties(WindowsCoreDpiDriver PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${ci_probe_output_dir}")
target_compile_definitions(WindowsCoreDpiDriver PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(WindowsCoreDpiDriver PRIVATE gui Qt::Widgets Qt::Network)
add_dependencies(WindowsCoreDpiDriver WindowsCoreDpiProbe)

# 仅试验用。该目标从不进入默认 CTest、MSI 载荷或 CI 构建。
add_executable(WindowsMsiOccupancyProbe EXCLUDE_FROM_ALL WindowsMsiOccupancyProbe.cpp)
set_target_properties(WindowsMsiOccupancyProbe PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${ci_probe_output_dir}")
target_include_directories(WindowsMsiOccupancyProbe PRIVATE "${CMAKE_SOURCE_DIR}/src/lib")
target_compile_definitions(WindowsMsiOccupancyProbe PRIVATE NOMINMAX UNICODE _UNICODE)
target_link_libraries(WindowsMsiOccupancyProbe PRIVATE Qt::Core msi rstrtmgr user32)

# 一次性 MSI 校验脚本在安装完成后显式调用该可执行文件。
# 不带 EXCLUDE_FROM_ALL：CI 的 MSI 生命周期步骤直接调用它，没有单独的 --target 构建步骤，
# 只能随主构建产出。
add_executable(WindowsMsiAccessProbe WindowsMsiAccessProbe.cpp)
set_target_properties(WindowsMsiAccessProbe PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${ci_probe_output_dir}")
target_link_libraries(WindowsMsiAccessProbe PRIVATE advapi32 bcrypt netapi32)
if(MINGW)
  target_link_options(WindowsMsiAccessProbe PRIVATE -municode)
endif()
