# SPDX-FileCopyrightText: (C) 2026 TuPig
# SPDX-License-Identifier: MIT

# 仅供 CI 使用的验证工具。不是单元测试，默认构建也不编译。
add_subdirectory(ci-probes)

# CI 检查工具：可独立构建，也可作为主构建的一部分。
# 它是 C++ 程序，不需要 Qt，所以 Linux 的检查作业也能用。
add_subdirectory(ci-tool)
