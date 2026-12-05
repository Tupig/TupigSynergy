/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXScreen.h"

#include "../app/MockEventQueue.h"
#include "app/core/AppUtil.h"
#include "arch/Arch.h"
#include "base/Log.h"
#include "common/Settings.h"

#include <QTest>

#include <string>
#include <vector>

namespace {

class CoverageAppUtil final : public AppUtil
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

class TestableScreen final : public OSXScreen
{
public:
  using OSXScreen::getKeyState;
  using OSXScreen::handleSystemEvent;
  using OSXScreen::OSXScreen;
  using OSXScreen::updateButtons;
};

} // namespace

class OSXScreenCoverageTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void lifecycleAndReadOnlySurface()
  {
    Arch arch;
    arch.init();
    Log log;
    CoverageAppUtil appUtil;
    MockEventQueue events;
    qDebug() << "before screen";
    TestableScreen screen(&events, false);
    qDebug() << "after screen";
    QVERIFY(screen.isPrimary() == false);
    screen.updateButtons();
    IKeyState::KeyButtonSet pressed;
    screen.getKeyState()->pollPressedKeys(pressed);
    screen.fakeInputBegin();
    screen.fakeInputEnd();
    screen.resetOptions();
    screen.setOptions({});
    screen.setSequenceNumber(17);
    QVERIFY(screen.setClipboard(ClipboardID{}, nullptr));
    screen.checkClipboards();
    screen.openScreensaver(false);
    screen.closeScreensaver();
    screen.screensaver(false);
    const auto dragging = screen.takeDraggingPaths();
    Q_UNUSED(dragging);
    const auto secureInput = screen.getSecureInputApp();
    Q_UNUSED(secureInput);

    // Exercise event translation paths without posting input to the host.
    QVERIFY(screen.onMouseMove());
    QVERIFY(screen.onMouseButton(true, kCGMouseButtonLeft));
    QVERIFY(screen.onMouseButton(false, kCGMouseButtonLeft));
    QVERIFY(screen.onMouseWheel(3, -2));
    const auto modifierHotKey = screen.registerHotKey(kKeyNone, KeyModifierShift);
    QVERIFY(modifierHotKey != 0);
    screen.unregisterHotKey(modifierHotKey);
    QVERIFY(screen.updateScreenShape());
    screen.handlePowerChangeRequest(kIOMessageSystemHasPoweredOn, nullptr);
    screen.handlePowerChangeRequest(kIOMessageSystemWillSleep, reinterpret_cast<void *>(1));
    screen.handleConfirmSleep(Event(EventTypes::System, &screen, nullptr, Event::EventFlags::DontFreeData));
    OSXScreen::powerChangeCallback(&screen, 0, kIOMessageSystemHasPoweredOn, nullptr);
    OSXScreen::displayReconfigurationCallback(CGMainDisplayID(), kCGDisplayDesktopShapeChangedFlag, &screen);

    EventRef carbonEvent = nullptr;
    QCOMPARE(
        CreateEvent(
            kCFAllocatorDefault, kEventClassKeyboard, kEventHotKeyPressed, 0, kEventAttributeNone, &carbonEvent
        ),
        noErr
    );
    QVERIFY(carbonEvent != nullptr);
    Event systemEvent(EventTypes::System, &screen, carbonEvent, Event::EventFlags::DontFreeData);
    screen.handleSystemEvent(systemEvent);
    CFRelease(carbonEvent);

    EventRef scrollEvent = nullptr;
    QCOMPARE(CreateEvent(kCFAllocatorDefault, kEventClassMouse, 11, 0, kEventAttributeNone, &scrollEvent), noErr);
    long scrollX = 2;
    long scrollY = -3;
    SetEventParameter(scrollEvent, 'saxx', typeSInt32, sizeof(scrollX), &scrollX);
    SetEventParameter(scrollEvent, 'saxy', typeSInt32, sizeof(scrollY), &scrollY);
    Event scrollSystemEvent(EventTypes::System, &screen, scrollEvent, Event::EventFlags::DontFreeData);
    screen.handleSystemEvent(scrollSystemEvent);
    CFRelease(scrollEvent);

    EventRef windowEvent = nullptr;
    QCOMPARE(
        CreateEvent(
            kCFAllocatorDefault, kEventClassWindow, kEventWindowActivated, 0, kEventAttributeNone, &windowEvent
        ),
        noErr
    );
    Event windowSystemEvent(EventTypes::System, &screen, windowEvent, Event::EventFlags::DontFreeData);
    screen.handleSystemEvent(windowSystemEvent);
    CFRelease(windowEvent);

    CGEventRef keyEvent = CGEventCreateKeyboardEvent(nullptr, kVK_ANSI_A, true);
    QVERIFY(keyEvent != nullptr);
    screen.onKey(keyEvent);
    screen.handleCGInputEvent(nullptr, kCGEventKeyDown, keyEvent, &screen);
    screen.handleCGInputEvent(nullptr, kCGEventMouseMoved, keyEvent, &screen);
    screen.handleCGInputEventSecondary(nullptr, kCGEventMouseMoved, keyEvent, &screen);
    CFRelease(keyEvent);

    CGEventRef scrollEventQuartz = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 2, 1, -1);
    QVERIFY(scrollEventQuartz != nullptr);
    screen.handleCGInputEvent(nullptr, kCGEventScrollWheel, scrollEventQuartz, &screen);
    CFRelease(scrollEventQuartz);

    qDebug() << "after query";
  }
};

QTEST_GUILESS_MAIN(OSXScreenCoverageTests)
#include "OSXScreenCoverageTests.moc"
