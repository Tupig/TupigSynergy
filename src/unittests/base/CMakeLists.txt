# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: MIT

if(WIN32)
  set(stopwatch_extra_libs version)
endif()

synergy_add_test(
  NAME BaseExceptionTests
  DEPENDS base
  LIBS arch ${stopwatch_extra_libs}
  SOURCE BaseExceptionTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

synergy_add_test(
  NAME StopwatchTests
  DEPENDS base
  LIBS arch ${stopwatch_extra_libs}
  SOURCE StopwatchTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

synergy_add_test(
  NAME StringTests
  DEPENDS base
  LIBS arch ${stopwatch_extra_libs}
  SOURCE StringTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

synergy_add_test(
  NAME FileLogOutputterSegmentsTests
  DEPENDS base
  LIBS arch ${stopwatch_extra_libs}
  SOURCE FileLogOutputterSegmentsTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)

synergy_add_test(
  NAME LogTests
  DEPENDS base
  LIBS arch ${stopwatch_extra_libs}
  SOURCE LogTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/base"
)
