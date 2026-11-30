# SPDX-FileCopyrightText: (C) 2024 Deskflow Developers
# SPDX-FileCopyrightText: (C) 2012 - 2024 Symless Ltd
# SPDX-FileCopyrightText: (C) 2009 - 2012 Nick Bolton
# SPDX-License-Identifier: MIT

add_subdirectory(arch)
add_subdirectory(base)
add_subdirectory(client)
add_subdirectory(common)
# app/ builds the application library (CMake target `app`), not a project-named
# catch-all. It also carries the TuPig overlay under app/gui/. See app/README.md.
add_subdirectory(app)
# mt/ is folded into base/ (mt/ -> base/mt/); io/ stays separate because it
# depends on base/BaseException while base/arch already depend on common, so
# merging io/ into common/ would create a dependency cycle.
add_subdirectory(io)
add_subdirectory(net)
add_subdirectory(platform)
add_subdirectory(server)
if(BUILD_GUI)
  add_subdirectory(gui)
  # Synergy GUI overlay wiring: the synergy-gui sublibrary (built by the
  # add_subdirectory(app) above, from its gui/ subdirectory) provides
  # app/hooks/gui_hook.h behind the SYNERGY_EXTRA_HEADER guard. The gui
  # target only exists from here on, so the define, the src/lib include root
  # and the link edge are attached now.
  target_compile_definitions(gui PRIVATE SYNERGY_EXTRA_HEADER)
  target_include_directories(gui PRIVATE ${CMAKE_SOURCE_DIR}/src/lib)
  target_link_libraries(gui synergy-gui)
endif()
