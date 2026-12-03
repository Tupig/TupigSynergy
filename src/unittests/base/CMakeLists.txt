# SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
# SPDX-License-Identifier: MIT

if(WIN32)
  set(extra_libs version)
endif()

create_test(
  NAME StringTests
  DEPENDS base
  LIBS arch
  SOURCE StringTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

create_test(
  NAME UnicodeTests
  DEPENDS base
  LIBS arch ${extra_libs}
  SOURCE UnicodeTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

create_test(
  NAME LogTests
  DEPENDS base
  LIBS arch ${extra_libs}
  SOURCE LogTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

create_test(
  NAME BaseExceptionTests
  DEPENDS base
  LIBS arch
  SOURCE BaseExceptionTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

create_test(
  NAME StopwatchTests
  DEPENDS base
  LIBS arch ${extra_libs}
  SOURCE StopwatchTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

create_test(
  NAME EventQueueTests
  DEPENDS base
  LIBS arch ${extra_libs}
  SOURCE EventQueueTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

# mt 测试随 mt 库并入 base（lib 在 base/mt/），测试目录也跟过去。
if(WIN32)
  set(mt_extra_libs version)
else()
  set(mt_extra_libs)
endif()

foreach(mt_test MutexTests CondVarTests ThreadTests)
  create_test(
    NAME ${mt_test}
    DEPENDS base
    LIBS arch base ${mt_extra_libs}
    SOURCE mt/${mt_test}.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
  )
endforeach()

