/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QTest>

class ConfigReadTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  void roundTripsListenAddress_data();
  void roundTripsListenAddress();
  void roundTripsSharingLayout();
  void roundTripsHotkeyActions_data();
  void roundTripsHotkeyActions();
  void rejectsMalformedActionLists_data();
  void rejectsMalformedActionLists();
  void parsesGlobalCornerToggles();
  void rejectsExtraGlobalCornerValues();
  void parsesScreensAndLinks();
  void parsesGlobalOptions();
  void skipsWhitespaceOnlyLines();
  void preservesErrorLineAfterWhitespace();
  void rejectsUnknownSectionWithLineNumber();
  void rejectsDataOutsideSection();
  void roundTripsClipboardSharingSize_data();
  void roundTripsClipboardSharingSize();
  void parseInt_data();
  void parseInt();
  void parseIntervalBoundaries_data();
  void parseIntervalBoundaries();
  void rejectsReloadAndPreservesState_data();
  void rejectsReloadAndPreservesState();
  void acceptsGuiScreenNames_data();
  void acceptsGuiScreenNames();
  void rejectsInvalidNamesAndPreservesLayout_data();
  void rejectsInvalidNamesAndPreservesLayout();
  void rejectsMissingEquals_data();
  void rejectsMissingEquals();
};
