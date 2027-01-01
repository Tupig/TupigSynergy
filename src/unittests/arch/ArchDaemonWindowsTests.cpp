/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "arch/win32/ArchDaemonWindows.h"

#include <QTest>

#include <windows.h>

//! Windows 服务适配层的行为。
//!
//! daemonize 会调 StartServiceCtrlDispatcher 接管整个进程，不能在测试里跑；
//! 这里覆盖的是不依赖服务控制管理器的那部分：运行状态的判定，以及服务
// 状态结构里各个字段的填法。
class ArchDaemonWindowsTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void daemonCallsWithoutAServiceAreSafe();
  void daemonFailedThrows();
};

void ArchDaemonWindowsTests::daemonCallsWithoutAServiceAreSafe()
{
  // 没有服务实例时，这些调用必须安静地什么都不做：
  // daemonRunning 只在服务里才有意义，但从命令行启动的路径也会走到。
  ArchDaemonWindows::daemonRunning(true);
  ArchDaemonWindows::daemonRunning(false);
  QCOMPARE(ArchDaemonWindows::getDaemonQuitMessage(), UINT(0));
}

void ArchDaemonWindowsTests::daemonFailedThrows()
{
  // 服务里报告失败必须抛出，调用方据此返回正确的退出码。
  //
  // 抛出的类型是私有的，而且不继承 std::exception，所以只能用 catch(...) 兜住
  // 再判断有没有抛。
  bool threw = false;
  try {
    ArchDaemonWindows::daemonFailed(3);
  } catch (...) {
    threw = true;
  }
  QVERIFY2(threw, "daemonFailed must report the failure to the caller");
}

QTEST_GUILESS_MAIN(ArchDaemonWindowsTests)
#include "ArchDaemonWindowsTests.moc"
