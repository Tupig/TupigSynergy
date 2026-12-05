/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXScreen.h"

#include "../app/MockEventQueue.h"
#include "app/clipboard/Clipboard.h"
#include "app/core/AppUtil.h"
#include "arch/Arch.h"
#include "base/Log.h"
#include "common/Settings.h"

#include <QTest>

#include <string>
#include <vector>

namespace {

class InjectionAppUtil final : public AppUtil
{
public:
  int run() override
  {
    return 0;
  }
  void startNode() override
  {
  }
  std::vector<std::string> getKeyboardLayoutList() override
  {
    return {"en"};
  }
  std::string getCurrentLanguageCode() override
  {
    return "en";
  }
};

class InjectionScreen final : public OSXScreen
{
public:
  using OSXScreen::OSXScreen;
};

} // namespace

class OSXScreenInjectionCoverageTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void synthesizesInputAndClipboardOnDisposableHost()
  {
    Arch arch;
    arch.init();
    Log log;
    InjectionAppUtil appUtil;
    MockEventQueue events;

    InjectionScreen screen(&events, false);
    screen.enable();
    screen.enter();
    screen.leave();
    screen.warpCursor(24, 36);
    screen.fakeMouseMove(48, 60);
    screen.fakeMouseButton(kButtonLeft, true);
    screen.fakeMouseButton(kButtonLeft, false);
    screen.fakeMouseRelativeMove(3, -4);
    screen.fakeMouseWheel({2, -3});

    Clipboard clipboard;
    clipboard.add(IClipboard::Format::Text, "coverage");
    QVERIFY(screen.setClipboard(ClipboardID{}, &clipboard));
    screen.screensaver(true);
    screen.screensaver(false);
    screen.disable();
  }
};

QTEST_GUILESS_MAIN(OSXScreenInjectionCoverageTests)
#include "OSXScreenInjectionCoverageTests.moc"
