if(WIN32)
  synergy_add_test(
    NAME UpdateInstallerTests
    DEPENDS platform
    SOURCE UpdateInstallerTests.cpp
    WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/platform"
  )
endif()
