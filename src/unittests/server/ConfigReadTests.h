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
  void roundTripsHotkeyActions_data();
  void roundTripsHotkeyActions();
  void rejectsMalformedActionLists_data();
  void rejectsMalformedActionLists();
  void parsesScreensAndLinks();
  void parsesGlobalOptions();
  void rejectsUnknownSectionWithLineNumber();
  void rejectsDataOutsideSection();
};
