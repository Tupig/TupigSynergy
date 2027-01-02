# SPDX-FileCopyrightText: (C) 2024 Deskflow Developers
# SPDX-FileCopyrightText: (C) 2024 Symless Ltd
# SPDX-License-Identifier: MIT

set(target gui)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(APPLE)
  set (platform_sources
    OSXAccessibility.mm
    OSXHelpers.h
    OSXHelpers.mm
  )
endif()

add_library(${target} STATIC
  ${platform_sources}
  Action.cpp
  Action.h
  AppIcon.cpp
  AppMenus.cpp
  AppMenus.h
  AppStyle.cpp
  AppStyle.h
  Diagnostic.cpp
  Diagnostic.h
  FileTail.cpp
  FileTail.h
  Hotkey.cpp
  Hotkey.h
  KeySequence.cpp
  KeySequence.h
  Logger.cpp
  Logger.h
  MainWindow.cpp
  mainwindow/MainWindowConfiguration.cpp
  mainwindow/MainWindowConnection.cpp
  mainwindow/MainWindowWindow.cpp
  MainWindow.h
  MainWindowDesign.cpp
  MainWindowDesign.h
  Motion.cpp
  Motion.h
  Messages.cpp
  Messages.h
  ScreenSetupModel.cpp
  ScreenSetupModel.h
  StyleUtils.h
  TlsUtility.cpp
  TlsUtility.h
  update/UpdateChecker.cpp
  update/UpdateChecker.h
  update/UpdateDialog.cpp
  update/UpdateDialog.h
  update/UpdateDownloader.cpp
  update/UpdateDownloader.h
  update/UpdateVersion.cpp
  update/UpdateVersion.h
  config/Screen.cpp
  config/Screen.h
  config/ScreenConfig.cpp
  config/ScreenConfig.h
  config/ScreenList.cpp
  config/ScreenList.h
  config/ServerConfig.cpp
  config/ServerConfig.h
  core/CoreLogFramer.cpp
  core/CoreLogFramer.h
  core/CoreProcess.cpp
  core/CoreProcess.h
  core/NetworkMonitor.cpp
  core/NetworkMonitor.h
  dialogs/AboutDialog.cpp
  dialogs/AboutDialog.h
  dialogs/AboutDialogDesign.cpp
  dialogs/AboutDialogDesign.h
  dialogs/ActionDialog.cpp
  dialogs/ActionDialog.h
  dialogs/ActionDialogDesign.cpp
  dialogs/ActionDialogDesign.h
  dialogs/ClientConfigDialog.h
  dialogs/ClientConfigDialog.cpp
  dialogs/ClientConfigDialogDesign.h
  dialogs/ClientConfigDialogDesign.cpp
  dialogs/FingerprintDialog.cpp
  dialogs/FingerprintDialog.h
  dialogs/HotkeyDialog.cpp
  dialogs/HotkeyDialog.h
  dialogs/HotkeyDialogDesign.cpp
  dialogs/HotkeyDialogDesign.h
  dialogs/ScreenSettingsDialog.cpp
  dialogs/ScreenSettingsDialog.h
  dialogs/ScreenSettingsDialogDesign.cpp
  dialogs/ScreenSettingsDialogDesign.h
  dialogs/ServerConfigDialog.cpp
  dialogs/ServerConfigDialog.h
  dialogs/ServerConfigDialogDesign.cpp
  dialogs/ServerConfigDialogDesign.h
  dialogs/SettingsDialog.cpp
  dialogs/SettingsDialog.h
  dialogs/SettingsDialogDesign.cpp
  dialogs/SettingsDialogDesign.h
  ipc/IpcClient.cpp
  ipc/IpcClient.h
  ipc/DaemonIpcClient.cpp
  ipc/DaemonIpcClient.h
  ipc/CoreIpcClient.cpp
  ipc/CoreIpcClient.h
  validators/AliasValidator.cpp
  validators/AliasValidator.h
  validators/ComputerNameValidator.cpp
  validators/ComputerNameValidator.h
  validators/EmptyStringValidator.cpp
  validators/EmptyStringValidator.h
  validators/IStringValidator.cpp
  validators/IStringValidator.h
  validators/LineEditValidator.cpp
  validators/LineEditValidator.h
  validators/ScreenDuplicationsValidator.cpp
  validators/ScreenDuplicationsValidator.h
  validators/ScreenNameValidator.cpp
  validators/ScreenNameValidator.h
  validators/SpacesValidator.cpp
  validators/SpacesValidator.h
  validators/ValidationError.cpp
  validators/ValidationError.h
  validators/IpAddressValidator.cpp
  validators/IpAddressValidator.h
  widgets/FingerprintPreview.cpp
  widgets/FingerprintPreview.h
  widgets/KeySequenceWidget.cpp
  widgets/KeySequenceWidget.h
  widgets/LogPanel.cpp
  widgets/LogPanel.h
  widgets/LogWidget.h
  widgets/LogWidget.cpp
  widgets/EngineLogTranslation.cpp
  widgets/EngineLogTranslation.h
  widgets/EngineLogFormats.h
  widgets/MessagePage.cpp
  widgets/MessagePage.h
  widgets/ModeCard.cpp
  widgets/ModeCard.h
  widgets/PageHost.cpp
  widgets/PageHost.h
  widgets/NewScreenWidget.cpp
  widgets/NewScreenWidget.h
  widgets/ScreenSetupView.cpp
  widgets/ScreenSetupView.h
  widgets/SearchWidget.h
  widgets/SearchWidget.cpp
  widgets/StatusBar.cpp
  widgets/StatusBar.h
  widgets/TrashScreenWidget.cpp
  widgets/TrashScreenWidget.h
)

target_link_libraries(
  ${target}
  base
  common
  platform
  Qt6::Core
  Qt6::Widgets
  Qt6::Network)

if(WIN32)
  target_link_libraries(
    ${target}
    arch
    net
  )
endif()

if(APPLE)
  # SecCodeCopySigningInformation and the signing-information keys live here.
  target_link_libraries(${target} "-framework Security")
endif()

set_property(TARGET ${target} PROPERTY AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}")
