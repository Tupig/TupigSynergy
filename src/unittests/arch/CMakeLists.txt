# SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

create_test(
  NAME ArchNetworkBSDTests
  DEPENDS arch
  LIBS base
  SOURCE ArchNetworkBSDTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/arch"
)
set_tests_properties(ArchNetworkBSDTests PROPERTIES TIMEOUT 20)
