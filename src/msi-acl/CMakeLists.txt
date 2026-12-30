# SPDX-License-Identifier: MIT

# Shared access control checks for the Windows installer.
#
# Both installer gates inspect the same folders and must reach the same
# verdict, so the checks live in one place:
#
#   - deploy/windows/SynergyInstallRoot.cpp decides whether the installer may
#     write into the install root it resolved.
#   - src/apps/synergy-uninstall/WindowsInstallActions.cpp decides whether the
#     migration may move data into that root.
#
# The library is deliberately free of third-party dependencies: it is linked
# into the MSI helper DLLs, whose import list the packaging check constrains
# to the system libraries.

add_library(synergy-msi-acl STATIC
  InstallRootAcl.h
  InstallRootAcl.cpp
)

set_target_properties(synergy-msi-acl PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

target_compile_definitions(synergy-msi-acl PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(synergy-msi-acl PUBLIC advapi32)
