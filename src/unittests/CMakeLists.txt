# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

# 单元测试用 Qt 的 QTest 框架。每个测试是一个独立可执行文件，
# 由 CTest 逐个拉起，这样一个用例崩溃不会带走其它用例。
#
# 测试默认关闭（见 src/CMakeLists.txt 的 BUILD_TESTS），只有本机验证
# 和 CI 的测试作业才打开。

# enable_testing() 在顶层 CMakeLists.txt 调用。CTest 只认顶层生成的
# CTestTestfile.cmake 作为入口，写在子目录里 ctest 找不到用例。

# 单测强依赖 Qt6 的 Test 模块。不要在调用方之外再写一遍 find_package(Qt6)：
# 父目录 src/CMakeLists.txt 已经按 Qt 主版本号做过门禁。
find_package(Qt6 ${REQUIRED_QT_VERSION} REQUIRED COMPONENTS Test)

# 所有测试结果统一落到一个目录，CI 失败时直接读这里的 txt。
set(SYNERGY_TEST_RESULT_DIR "${CMAKE_BINARY_DIR}/src/unittests/test-results")
file(MAKE_DIRECTORY "${SYNERGY_TEST_RESULT_DIR}")

# 定义一个测试可执行文件并注册到 CTest。
#
#   NAME               测试名，同时是可执行文件名和 CTest 用例名
#   DEPENDS            被测的库目标（必需的链接依赖）
#   SOURCE             源文件名，相对于当前目录
#   LIBS               额外链接的库
#   WORKING_DIRECTORY  运行目录，测试读写相对路径时要用
#   TIMEOUT            CTest 超时秒数，默认 60
#
# 之所以不用 add_test 直接挂 target，是为了让每个用例都写一份独立的结果
# 文件：Windows 上标准输出有时抓不到，失败时只能靠文件定位。
function(synergy_add_test)
  set(options)
  set(oneValueArgs NAME DEPENDS SOURCE WORKING_DIRECTORY TIMEOUT)
  set(multiValueArgs LIBS)
  cmake_parse_arguments(T "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

  foreach(required NAME DEPENDS SOURCE WORKING_DIRECTORY)
    if("${T_${required}}" STREQUAL "")
      message(FATAL_ERROR "synergy_add_test 缺少必需参数 ${required}")
    endif()
  endforeach()

  if(NOT T_TIMEOUT)
    set(T_TIMEOUT 60)
  endif()

  add_executable(${T_NAME} "${T_SOURCE}")
  set_target_properties(${T_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    # 多配置生成器（Visual Studio）会在输出目录下再按配置建子目录，
    # 而 ctest 登记的命令用的是 $<TARGET_FILE:...>，会带上那层子目录。
    # 这里同时指定配置目录，多配置生成器就不会再加一层。
    RUNTIME_OUTPUT_DIRECTORY_<CONFIG> "${CMAKE_CURRENT_BINARY_DIR}"
  )
  target_link_libraries(${T_NAME} PRIVATE ${T_DEPENDS} ${T_LIBS} Qt6::Test)

  # Qt 的运行时部署只拷程序实际加载的库，不含 Qt6Test。
  # 缺了它，Windows 加载器会在进入 main 之前就结束进程，而且不打印任何东西——
  # 看起来像测试「超时」，实际是根本没能启动。这里把它拷到测试自己的目录。
  if(WIN32)
    foreach(_qt_dll Qt6Test.dll)
      set(_qt_dll_path "${QT6_INSTALL_PREFIX}/bin/${_qt_dll}")
      if(NOT EXISTS "${_qt_dll_path}")
        set(_qt_dll_path "${QT_ROOT_DIR}/bin/${_qt_dll}")
      endif()
      if(EXISTS "${_qt_dll_path}")
        add_custom_command(TARGET ${T_NAME} POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_qt_dll_path}" "$<TARGET_FILE_DIR:${T_NAME}>"
          VERBATIM
        )
      endif()
      unset(_qt_dll_path)
    endforeach()
    unset(_qt_dll)
  endif()

  # 大端平台上协议测试要用到字节序判断。
  if(CMAKE_CXX_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    target_compile_definitions(${T_NAME} PRIVATE WORDS_BIGENDIAN=1)
  endif()

  add_test(
    NAME ${T_NAME}
    COMMAND $<TARGET_FILE:${T_NAME}>
      -o -,txt
      -o "${SYNERGY_TEST_RESULT_DIR}/${T_NAME}.txt,txt"
    WORKING_DIRECTORY "${T_WORKING_DIRECTORY}"
  )
  set_tests_properties(${T_NAME} PROPERTIES TIMEOUT ${T_TIMEOUT})

  # 临时文件放在本次构建目录内；不替换其他测试环境设置。
  set(_test_temp "${CMAKE_BINARY_DIR}/src/unittests/temp/${T_NAME}")
  file(MAKE_DIRECTORY "${_test_temp}")
  set_property(TEST ${T_NAME} APPEND PROPERTY ENVIRONMENT
    "TMPDIR=${_test_temp}" "TMP=${_test_temp}" "TEMP=${_test_temp}")

  # 覆盖率构建要知道有哪些测试可执行文件：llvm-cov 必须拿到每一份插桩映像，
  # 才能把计数器映射回源码行。这里登记，Coverage.cmake 在配置末尾读取。
  if(ENABLE_COVERAGE)
    set_property(GLOBAL APPEND PROPERTY SYNERGY_COVERAGE_TESTS "${T_NAME}")

    # 必须写进测试自己的环境：cmake 里 set(ENV{...}) 只影响 cmake 自身进程，
    # ctest 拉起的测试进程读不到，插桩库会退回工作目录写 default.profraw，
    # 多个测试就会互相覆盖成一份。
    #
    # 用 *_APPEND 而不是直接设置：下面 macOS、Windows 插件路径、Unix 平台插件
    # 也各写一条 ENVIRONMENT，直接设置会互相覆盖，最后一条赢。
    set_property(TEST ${T_NAME} APPEND PROPERTY
      ENVIRONMENT "LLVM_PROFILE_FILE=${SYNERGY_COVERAGE_PROFILE_FILE}"
    )
  endif()

  # 测试可执行文件落在各自子目录里，而 Qt 和 OpenSSL 的运行时 DLL 在主输出
  # 目录。Windows 的加载器只查 exe 所在目录、当前目录和 PATH，所以不把主
  # 输出目录加进 PATH 的话，从项目根跑 ctest 会报「找不到 Qt6Core.dll」。
  if(WIN32)
    set(_runtime_dir "$<TARGET_FILE_DIR:synergy-core>")
    set_tests_properties(${T_NAME} PROPERTIES
      ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_runtime_dir}"
    )
    unset(_runtime_dir)
  endif()

  # macOS 上让 Qt 在后台原生渲染，不把测试可执行文件提升成带 Dock 图标的应用。
  if(APPLE)
    set_property(TEST ${T_NAME} APPEND PROPERTY
      ENVIRONMENT "QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM=1"
    )
  endif()

  # GUI 测试运行时需要 Qt 的平台插件。共享 Qt（vcpkg 的 dynamic triplet）
  # 从磁盘加载 qwindows.dll，找不到时 Qt 会直接 abort，退出码看起来像崩溃，
  # 实际是配置问题。这里把插件目录指给它，省得调用方自己设环境变量。
  #
  # 注意 QT_QPA_PLATFORM_PLUGIN_PATH 要指向 platforms 目录本身，不是它的父目录。
  if(WIN32 AND QT_IS_SHARED)
    set(_qt_platforms
      "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/Qt6/plugins/platforms"
    )
    if(EXISTS "${_qt_platforms}")
      set_property(TEST ${T_NAME} APPEND PROPERTY
        ENVIRONMENT "QT_QPA_PLATFORM_PLUGIN_PATH=${_qt_platforms}"
      )
    endif()
  endif()

  # Unix 上（特别是无显示器的 CI）用 minimal 平台插件，不需要 X/Wayland。
  if(UNIX AND NOT APPLE)
    set_property(TEST ${T_NAME} APPEND PROPERTY
      ENVIRONMENT "QT_QPA_PLATFORM=minimal"
    )
  endif()
endfunction()

add_subdirectory(base)
add_subdirectory(common)
add_subdirectory(gui)
add_subdirectory(platform)

if(WIN32)
  add_subdirectory(arch)
endif()
