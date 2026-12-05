/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/MSWindowsScreenSaver.h"

#include <QTest>

class MSWindowsScreenSaverStateTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void restoresScreenStateAfterDisableAndDeactivate()
  {
    MSWindowsScreenSaver saver;
    saver.enable();
    const bool enabledState = saver.isActive();
    saver.disable();
    QVERIFY(!saver.isActive());
    saver.deactivate();
    saver.enable();
    QCOMPARE(saver.isActive(), enabledState);
  }
};

QTEST_GUILESS_MAIN(MSWindowsScreenSaverStateTests)
#include "MSWindowsScreenSaverStateTests.moc"
