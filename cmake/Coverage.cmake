# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

# 源码行覆盖率。
#
# 双端用同一套机制：LLVM 的 source-based coverage。它为每个可执行区域生成
# 计数器，按源码行统计，不是按函数或基本块估算。
#
#   Windows  用 clang-cl（VS 自带的 LLVM），插桩参数 -fprofile-instr-generate
#   macOS    用 Apple clang，参数相同
#
# 两端都用 llvm-profdata / llvm-cov 合并与出报告，所以格式一致、可直接对比。
# 不走 gcc + gcov：项目只发布 Windows x64 和 macOS arm64。
#
# 用法：
#   cmake -B build -DENABLE_COVERAGE=ON ...        （Windows 另需 -T ClangCL）
#   cmake --build build
#   ctest --test-dir build                          ← 跑测试产生 .profraw
#   cmake --build build --target coverage-report   ← 生成报告
#
# 报告落在 build/coverage/：coverage.txt 是逐文件行覆盖率，coverage.lcov 是
# LCOV 格式。

include_guard(GLOBAL)

# 记下本文件所在目录。synergy_finalize_coverage() 在顶层 CMakeLists 里被调用，
# 那时 CMAKE_CURRENT_LIST_DIR 指向的是调用方的目录，不是这里。
set(SYNERGY_COVERAGE_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}")

option(ENABLE_COVERAGE "Instrument the build and produce a source-line coverage report" OFF)

# 关闭时只定义一个空实现，不能直接 return()：顶层 CMakeLists 无条件调用
# synergy_finalize_coverage()，函数没定义会报 Unknown CMake command，把
# 所有非覆盖率的构建一起弄挂。
if(NOT ENABLE_COVERAGE)
  function(synergy_finalize_coverage)
    # 覆盖率关闭时什么也不做。
  endfunction()
  return()
endif()

# ---- 编译器 ----------------------------------------------------------------

# cl.exe 只有按函数/基本块的插桩，拿不到逐行数据，所以覆盖率构建换成
# clang-cl：参数与 cl.exe 兼容，能直接吃现有的 MSVC 工程设置和 Windows SDK。
if(WIN32 AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR
    "ENABLE_COVERAGE 在 Windows 上需要 clang-cl 提供逐行插桩。\n"
    "配置时加 -T ClangCL 选择工具集，例如：\n"
    "  cmake -B build -G Ninja -T ClangCL -DENABLE_COVERAGE=ON ...")
endif()
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "ENABLE_COVERAGE 需要 LLVM 或 Apple clang，当前是 ${CMAKE_CXX_COMPILER_ID}")
endif()

# 覆盖率构建在 Windows 上换成 clang-cl，而工程原本按 MSVC 调校警告开关。
# clang 比 MSVC 多报两类警告，它们在正常的 MSVC 构建里不出现，与覆盖率无关，
# 但会被 /WX（以及项目开的 -Werror）变成编译失败。这里只对覆盖率构建关闭：
#
#   -Wunused-private-field  类里声明了但没人用的私有成员。MSVC 不报这一类。
#   -Wunused-function       MSVC 只在特定情况下报未使用的静态函数。
#   -Wbraced-scalar-init    给标量加花括号的初始化，如 {kKeyNone}。代码库里
#                           大量按键映射表都这么写，MSVC 接受。
#   -Wcast-function-type-mismatch
#                           GetProcAddress 拿到的 FARPROC 转成具体函数指针。
#                           Windows 上这是取可选 API 的标准写法，MSVC 不报。
#
# 这些属于「代码风格、死代码或平台惯例」，是独立的清理问题，不该拦住覆盖率
# 统计。这里只影响覆盖率构建，正常构建仍是 MSVC、仍按原来的警告档位。
if(WIN32)
  add_compile_options(
    -Wno-unused-private-field
    -Wno-unused-function
    -Wno-braced-scalar-init
    -Wno-cast-function-type-mismatch
  )
endif()

# 插桩点会被优化掉，统计出来的行号也会与源码对不上，所以覆盖率构建固定不优化。
# clang-cl 认 MSVC 风格的 /Od，`-O0` 在它那里是「未使用的参数」，会被 -Werror 拦下。
if(WIN32)
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping /Od)
else()
  add_compile_options(-fprofile-instr-generate -fcoverage-mapping -O0)
endif()
add_link_options(-fprofile-instr-generate)

# ---- 原始 profile 落盘 -----------------------------------------------------

# %p 是进程号、%m 是插桩映像号：多个测试并行跑时不会互相覆盖。
#
# 不能只 set(ENV{...})：那改的是 CMake 自己的环境，CTest 拉起测试进程时读不到，
# 插桩库会退回工作目录写 default.profraw（所有测试互相覆盖成一份）。所以要把
# 这个变量写进每个测试的 ENVIRONMENT，见 src/unittests/CMakeLists.txt。
set(SYNERGY_COVERAGE_PROFILE_DIR "${CMAKE_BINARY_DIR}/coverage/profiles")
file(MAKE_DIRECTORY "${SYNERGY_COVERAGE_PROFILE_DIR}")
set(SYNERGY_COVERAGE_PROFILE_FILE "${SYNERGY_COVERAGE_PROFILE_DIR}/%p-%m.profraw")
set(ENV{LLVM_PROFILE_FILE} "${SYNERGY_COVERAGE_PROFILE_FILE}")

# ---- 工具 ------------------------------------------------------------------

find_program(SYNERGY_LLVM_PROFDATA NAMES llvm-profdata llvm-profdata.exe)
find_program(SYNERGY_LLVM_COV NAMES llvm-cov llvm-cov.exe)

# VS 把 LLVM 工具放在 VC/Tools/Llvm 下，不在 PATH 上，找不到时按安装位置再找。
if(WIN32 AND (NOT SYNERGY_LLVM_PROFDATA OR NOT SYNERGY_LLVM_COV))
  # clang-cl 位于 <VS>/VC/Tools/Llvm/x64/bin，从它往上三层就是 Llvm 根。
  get_filename_component(_llvm_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  # 兜底路径不写死版本号：VS 的安装目录用年份（2022）或版本号（18）命名，
  # 两者都会随版本变化。按通配符找，避免换了 runner 上的 VS 就找不到。
  file(GLOB _vs_roots "$ENV{ProgramFiles}/Microsoft Visual Studio/*/Community/VC/Tools/Llvm/x64/bin"
                       "$ENV{ProgramFiles}/Microsoft Visual Studio/*/Professional/VC/Tools/Llvm/x64/bin"
                       "$ENV{ProgramFiles}/Microsoft Visual Studio/*/Enterprise/VC/Tools/Llvm/x64/bin"
                       "$ENV{ProgramFiles}/Microsoft Visual Studio/*/BuildTools/VC/Tools/Llvm/x64/bin")
  foreach(_candidate IN ITEMS "${_llvm_bin}" ${_vs_roots})
    if(NOT SYNERGY_LLVM_PROFDATA AND EXISTS "${_candidate}/llvm-profdata.exe")
      set(SYNERGY_LLVM_PROFDATA "${_candidate}/llvm-profdata.exe")
    endif()
    if(NOT SYNERGY_LLVM_COV AND EXISTS "${_candidate}/llvm-cov.exe")
      set(SYNERGY_LLVM_COV "${_candidate}/llvm-cov.exe")
    endif()
  endforeach()
  unset(_llvm_bin)
  unset(_candidate)
  unset(_vs_roots)
endif()

# macOS 的 Xcode 工具链不在 PATH 上：command -v llvm-cov 找不到，但 xcrun 能找到。
# 这是 Apple 的标准做法——工具链随 Xcode 装在固定位置，由 xcrun 定位。
if(APPLE AND (NOT SYNERGY_LLVM_PROFDATA OR NOT SYNERGY_LLVM_COV))
  find_program(SYNERGY_XCRUN NAMES xcrun)
  if(SYNERGY_XCRUN)
    execute_process(
      COMMAND "${SYNERGY_XCRUN}" --find llvm-profdata
      OUTPUT_VARIABLE _xcrun_profdata
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
    )
    execute_process(
      COMMAND "${SYNERGY_XCRUN}" --find llvm-cov
      OUTPUT_VARIABLE _xcrun_cov
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
    )
    if(NOT SYNERGY_LLVM_PROFDATA AND _xcrun_profdata AND EXISTS "${_xcrun_profdata}")
      set(SYNERGY_LLVM_PROFDATA "${_xcrun_profdata}")
    endif()
    if(NOT SYNERGY_LLVM_COV AND _xcrun_cov AND EXISTS "${_xcrun_cov}")
      set(SYNERGY_LLVM_COV "${_xcrun_cov}")
    endif()
    unset(_xcrun_profdata)
    unset(_xcrun_cov)
  endif()
endif()

if(NOT SYNERGY_LLVM_PROFDATA)
  message(FATAL_ERROR "ENABLE_COVERAGE 需要 llvm-profdata，没找到。加进 PATH 后重新配置。")
endif()
if(NOT SYNERGY_LLVM_COV)
  message(FATAL_ERROR "ENABLE_COVERAGE 需要 llvm-cov，没找到。加进 PATH 后重新配置。")
endif()

message(STATUS "ENABLE_COVERAGE: llvm-profdata=${SYNERGY_LLVM_PROFDATA}")
message(STATUS "ENABLE_COVERAGE: llvm-cov=${SYNERGY_LLVM_COV}")

# ---- 报告目标 --------------------------------------------------------------

# 测试目标由 synergy_add_test 登记到这个全局属性上。按构建目录反查目标不可靠，
# 在注册时记下来最直接。
set_property(GLOBAL PROPERTY SYNERGY_COVERAGE_TESTS "")

# 覆盖率只算项目自己的源码。分母里混进第三方树、生成代码或测试自身，
# 百分比就会变成一个看不出问题的数字。
#
# 忽略规则写在 MakeCoverageReport.cmake.in 里，不在这里通过字符串传递：
# CMake 的 set() 会解析引号里的内容，正则里的转义序列会被当成非法序列报
# 警告，日志门禁会把它判成失败。

# 报告目标要等所有测试目标都注册完才能确定文件路径，所以放到
# synergy_finalize_coverage() 里建。顶层 CMakeLists 在 add_subdirectory(src) 之后调用。
function(synergy_finalize_coverage)
  if(NOT ENABLE_COVERAGE)
    return()
  endif()

  get_property(_tests GLOBAL PROPERTY SYNERGY_COVERAGE_TESTS)
  if(NOT _tests)
    message(WARNING "ENABLE_COVERAGE=ON 但没有任何测试目标，覆盖率报告会是空的。确认 BUILD_TESTS=ON。")
    set(_test_executables "")
  else()
    # 这里必须是配置阶段就能解析出的真实路径。
    # $<TARGET_FILE:...> 是生成器表达式，configure_file 不会求值，原样写进
    # 脚本后 EXISTS 判断会失败；所以直接拼 RUNTIME_OUTPUT_DIRECTORY 和目标名。
    set(_test_executables "")
    foreach(_test IN LISTS _tests)
      get_target_property(_output_dir "${_test}" RUNTIME_OUTPUT_DIRECTORY)
      if(NOT _output_dir)
        message(FATAL_ERROR "覆盖率报告需要 ${_test} 的 RUNTIME_OUTPUT_DIRECTORY，但它是空的。")
      endif()
      list(APPEND _test_executables "${_output_dir}/${_test}${CMAKE_EXECUTABLE_SUFFIX}")
    endforeach()
    unset(_test)
    unset(_output_dir)
  endif()

  set(SYNERGY_COVERAGE_TEST_EXECUTABLES "${_test_executables}")

  # 报告脚本在配置阶段生成：目标路径和忽略规则都是配置时才知道的。
  configure_file(
    "${SYNERGY_COVERAGE_MODULE_DIR}/MakeCoverageReport.cmake.in"
    "${CMAKE_BINARY_DIR}/coverage/MakeCoverageReport.cmake"
    @ONLY
  )

  # 产品可执行文件（界面、核心）也按覆盖率参数插桩编译，但测试链接不到它们
  # 的全部源码——尤其界面库，测试根本不链它。只统计测试二进制会把整批产品
  # 代码漏在分母之外。这里用 file(GENERATE) 把 $<TARGET_FILE:...> 在生成阶段
  # 求值成真实路径（macOS 上 GUI 在 .app 内，configure_file 求值不了）。
  set(_product_files "")
  set(_product_sep "")
  foreach(_product_target IN ITEMS "${CMAKE_PROJECT_NAME}" "${CMAKE_PROJECT_NAME}-core")
    if(TARGET "${_product_target}")
      string(APPEND _product_files "${_product_sep}$<TARGET_FILE:${_product_target}>")
      set(_product_sep ";")
    endif()
  endforeach()
  file(GENERATE
    OUTPUT "${CMAKE_BINARY_DIR}/coverage/product-objects.cmake"
    CONTENT "set(SYNERGY_PRODUCT_EXECUTABLES \"${_product_files}\")\n"
  )
  unset(_product_files)
  unset(_product_sep)
  unset(_product_target)

  add_custom_target(coverage-report
    COMMAND ${CMAKE_COMMAND} -P "${CMAKE_BINARY_DIR}/coverage/MakeCoverageReport.cmake"
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
    COMMENT "生成源码行覆盖率报告"
    VERBATIM
  )

  # 先确保测试可执行文件都编出来，否则第一次直接跑会找不到插桩映像。
  if(_tests)
    add_dependencies(coverage-report ${_tests})
  endif()
endfunction()
