# SPDX-License-Identifier: MIT

# 库内依赖的接入。
#
# third_party/ 里放着构建期要用的上游展开树：Qt 与 OpenSSL。构建优先用
# 库内那份，这样拿到仓库的人不需要联网 —— 依赖既不用下载，也不用在本地
# 编译。库内没有对应平台时才回退到 vcpkg 解析出的那一份。
#
# 每个平台一个目录，命名与 third_party/ 下的分区一致：
#
#   third_party/qt/<platform>/
#   third_party/openssl/<platform>/
#
# platform 取 windows-amd64 或 macos-arm64。Linux 与其它平台没有库内树，
# 走 vcpkg 的常规解析。

include_guard(GLOBAL)

set(SYNERGY_THIRD_PARTY_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../third_party")

if(WIN32)
  set(SYNERGY_THIRD_PARTY_PLATFORM "windows-amd64")
elseif(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
  set(SYNERGY_THIRD_PARTY_PLATFORM "macos-arm64")
elseif(APPLE)
  set(SYNERGY_THIRD_PARTY_PLATFORM "macos-x64")
endif()

if(SYNERGY_THIRD_PARTY_PLATFORM)
  # 只在库内确实带着这棵树时才把它加进搜索路径。缺树不是错误：那条路
  # 上 vcpkg 会解析出等价的依赖。
  #
  # SYNERGY_THIRD_PARTY_PREFIX_PATH 可以把搜索路径换成别处的树。剔减
  # 规则要拿自己剔出来的树做真实构建来验证，用的就是这个开关。
  if(SYNERGY_THIRD_PARTY_PREFIX_PATH)
    list(APPEND CMAKE_PREFIX_PATH ${SYNERGY_THIRD_PARTY_PREFIX_PATH})
    message(STATUS "Using the given third-party trees: ${SYNERGY_THIRD_PARTY_PREFIX_PATH}")
  else()
    foreach(_component IN ITEMS qt openssl)
      set(_tree "${SYNERGY_THIRD_PARTY_ROOT}/${_component}/${SYNERGY_THIRD_PARTY_PLATFORM}")
      if(EXISTS "${_tree}")
        list(APPEND CMAKE_PREFIX_PATH "${_tree}")
        message(STATUS "Using the in-repository ${_component} tree: ${_tree}")
      endif()
    endforeach()
  endif()

  # The runtime libraries of an in-repository OpenSSL live in its bin
  # directory. Naming it here lets the packaging steps copy them next to the
  # binaries and lets the deployment tool find the matching library.
  #
  # A build that names its own OpenSSL keeps it: the value that came with the
  # command line is the one the caller asked for.
  set(_openssl_tree "${SYNERGY_THIRD_PARTY_ROOT}/openssl/${SYNERGY_THIRD_PARTY_PLATFORM}")
  if(EXISTS "${_openssl_tree}/bin" AND NOT DEFINED OPENSSL_ROOT_DIR)
    set(OPENSSL_ROOT_DIR "${_openssl_tree}")
    message(STATUS "Using the in-repository OpenSSL runtime: ${OPENSSL_ROOT_DIR}")
  endif()
endif()
