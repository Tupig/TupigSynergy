/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "platform/win32/MSWindowsHook.h"

#include <QTest>

class MSWindowsHookStateTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initializesZoneAndModeStateWithoutInstallingHooks()
  {
    MSWindowsHook hook;
    hook.loadLibrary();
    hook.setSides(0x5);
    QCOMPARE(hook.getSides(), uint32_t{0x5});
    hook.setZone(10, 20, 30, 40, 2);
    hook.setMode(kHOOK_WATCH_JUMP_ZONE);
    hook.setMode(kHOOK_WATCH_JUMP_ZONE);
    hook.setMode(kHOOK_RELAY_EVENTS);
    hook.cleanup();
    QCOMPARE(hook.getSides(), uint32_t{0x5});
  }
};

QTEST_GUILESS_MAIN(MSWindowsHookStateTests)
#include "MSWindowsHookStateTests.moc"
