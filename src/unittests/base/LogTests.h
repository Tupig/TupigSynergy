/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Log.h"

#include <QTest>

class LogTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  // Test are run in order top to bottom
  void printWithErrorValidOutput();
  void printTestPrintLevel();
  void printTestWithArgs();
  void printPreservesBoundaryAndBoundsLongRecords();
  void printTestLogString();
  void printLevelToHigh();
  void printInfoWithFileAndLine();
  void printErrWithFileAndLine();
  void fileLogAppendsAndChangesDestination();
  void fileLogRotatesAndReopens();
  void segmentedLogRotatesAtSizeAndMidnight();
  void segmentedLogPrunesOnlyManagedHistory();
  void segmentedLogFlushesIdleDebug_data();
  void segmentedLogFlushesIdleDebug();

private:
  Log m_log;
};
