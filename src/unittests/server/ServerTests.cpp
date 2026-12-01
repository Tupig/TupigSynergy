/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-FileCopyrightText: (C) 2014 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ServerTests.h"

#include "OptionTypes.h"
#include "ServerTestFixture.h"
#include "base/EventQueue.h"
#include "base/ILogOutputter.h"
#include "ipc/CoreIpcServer.h"
#include "net/FingerprintDatabase.h"
#include "net/QtSocketFactory.h"
#include "net/SecureUtils.h"
#include "server/ClientListener.h"
#include "server/ClientProxy.h"
#include "server/Server.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QScopeGuard>
#include <QSslCertificate>
#include <QStringList>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

namespace {

const auto kPrimaryShutdownWarning = QStringLiteral("current primary screen is not entered on shutdown");
const auto kSecondaryShutdownWarning = QStringLiteral("current secondary screen is entered on shutdown");

class ScreenShutdownCapture final : public ILogOutputter
{
public:
  ScreenShutdownCapture(Log &log, QStringList &warnings)
      : m_log(log),
        m_warnings(warnings),
        m_previousFilter(log.getFilter())
  {
    m_log.insert(this);
    m_log.setFilter(LogLevel::Level::Warning);
  }

  ~ScreenShutdownCapture() override
  {
    m_log.remove(this);
    m_log.setFilter(m_previousFilter);
  }

  void open(const QString &) override
  {
  }

  void close() override
  {
  }

  bool write(LogLevel::Level level, const QString &message) override
  {
    if (level == LogLevel::Level::Warning) {
      // Debug builds append the source path and line as a separate line.
      const auto firstLine = message.section(QLatin1Char('\n'), 0, 0);
      for (const auto &warning : {kPrimaryShutdownWarning, kSecondaryShutdownWarning}) {
        if (firstLine.endsWith(warning))
          m_warnings.append(warning);
      }
    }
    return true;
  }

private:
  Q_DISABLE_COPY_MOVE(ScreenShutdownCapture)
  Log &m_log;
  QStringList &m_warnings;
  LogLevel::Level m_previousFilter;
};

class LoopbackQtSocketFactory final : public QtSocketFactory
{
public:
  using QtSocketFactory::QtSocketFactory;

  std::unique_ptr<IListenSocket>
  createListen(IArchNetwork::AddressFamily family, SecurityLevel securityLevel) const override
  {
    auto listener = QtSocketFactory::createListen(family, securityLevel);
    m_listener = static_cast<QtListenSocket *>(listener.get());
    return listener;
  }

  quint16 serverPort() const
  {
    return m_listener->serverPort();
  }

private:
  mutable QtListenSocket *m_listener = nullptr;
};

bool pumpUntil(EventQueue &events, const QString &connectionFailure, const std::function<bool()> &done)
{
  if (!connectionFailure.isEmpty() || done()) {
    return connectionFailure.isEmpty();
  }

  QElapsedTimer elapsed;
  elapsed.start();
  QTimer check;
  bool quitPosted = false;
  QObject::connect(&check, &QTimer::timeout, [&] {
    if (!quitPosted && (!connectionFailure.isEmpty() || done() || elapsed.elapsed() >= 10000)) {
      quitPosted = true;
      events.addEvent(Event(EventTypes::Quit));
    }
  });
  check.start(10);
  events.loop();
  return connectionFailure.isEmpty() && done();
}

// protocol_test::EventQueue deliberately records protocol events for unit tests
// and its loop() does not run Qt's dispatcher. This private pump keeps the real
// loopback sockets below isolated while delivering both queues deterministically.
bool pumpLoopbackUntil(protocol_test::EventQueue &events, const std::function<bool()> &done)
{
  QElapsedTimer elapsed;
  elapsed.start();
  while (elapsed.elapsed() < 10000) {
    events.drain();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    events.drain();
    if (done()) {
      return true;
    }
    QTest::qWait(1);
  }
  events.drain();
  return done();
}

bool trustCertificate(const QString &certificatePath, const std::string &databasePath)
{
  const auto certificates = QSslCertificate::fromPath(certificatePath);
  if (certificates.isEmpty()) {
    return false;
  }
  FingerprintDatabase database;
  database.addTrusted({QCryptographicHash::Sha256, certificates.first().digest(QCryptographicHash::Sha256)});
  return database.write(QString::fromStdString(databasePath));
}

} // namespace

void ServerTests::clipboardSharingPolicy_data()
{
  QTest::addColumn<bool>("enabled");
  QTest::addColumn<int>("limitKb");
  QTest::addColumn<bool>("shares");
  QTest::newRow("enabled") << true << 1 << true;
  QTest::newRow("disabled") << false << 1 << false;
  QTest::newRow("zero-limit") << true << 0 << false;
}

void ServerTests::clipboardSharingPolicy()
{
  QFETCH(bool, enabled);
  QFETCH(int, limitKb);
  QFETCH(bool, shares);
  protocol_test::ServerFixture fixture(true, Direction::Right, true);
  QVERIFY(fixture.config.addOption("", kOptionClipboardSharing, enabled));
  QVERIFY(fixture.config.addOption("", kOptionClipboardSharingSize, limitKb));
  QVERIFY(fixture.server->setConfig(fixture.config));

  fixture.switchTo("secondary");
  fixture.events.drain();
  QVERIFY(fixture.secondaryStream->written.find("CINN") != std::string::npos);
  QCOMPARE(fixture.platform->clipboardReads, shares ? static_cast<int>(kClipboardEnd) : 0);

  fixture.secondaryStream->written.clear();
  fixture.platform->clipboardText = "clipboard-policy-test";
  IScreen::ClipboardInfo info{0, 0};
  fixture.events.dispatchEvent(
      Event(EventTypes::ClipboardChanged, fixture.primary.getEventTarget(), &info, Event::EventFlags::DontFreeData)
  );
  fixture.events.drain();
  QCOMPARE(fixture.secondaryStream->written.find(fixture.platform->clipboardText) != std::string::npos, shares);
  QCOMPARE(fixture.platform->clipboardReads, shares ? static_cast<int>(kClipboardEnd) + 1 : 0);
}

void ServerTests::forwardsOnlyCurrentClipboardChangesWithinLimit()
{
  protocol_test::ServerFixture fixture(true, Direction::Right, true);
  QVERIFY(fixture.config.addOption("", kOptionClipboardSharing, 1));
  QVERIFY(fixture.config.addOption("", kOptionClipboardSharingSize, 1));
  QVERIFY(fixture.server->setConfig(fixture.config));

  fixture.switchTo("secondary");
  fixture.events.drain();
  auto &written = fixture.secondaryStream->written;
  QVERIFY(written.find("CINN") != std::string::npos);
  written.clear();

  const auto dispatchClipboard = [&](EventTypes type, uint32_t sequence) {
    IScreen::ClipboardInfo info{0, sequence};
    const bool handled = fixture.events.dispatchEvent(
        Event(type, fixture.primary.getEventTarget(), &info, Event::EventFlags::DontFreeData)
    );
    fixture.events.drain();
    return handled;
  };
  constexpr uint32_t currentSequence = 4;
  const std::string original = "first synthetic clipboard payload";
  fixture.platform->clipboardText = original;
  QVERIFY(dispatchClipboard(EventTypes::ClipboardGrabbed, currentSequence));
  QVERIFY(written.find("CCLP") != std::string::npos);
  QVERIFY(written.find(original) != std::string::npos);
  written.clear();

  const int reads = fixture.platform->clipboardReads;
  fixture.platform->clipboardText = "stale synthetic clipboard payload";
  QVERIFY(dispatchClipboard(EventTypes::ClipboardChanged, currentSequence - 1));
  QCOMPARE(fixture.platform->clipboardReads, reads);
  QVERIFY(written.empty());

  fixture.platform->clipboardText = original;
  QVERIFY(dispatchClipboard(EventTypes::ClipboardChanged, currentSequence));
  QCOMPARE(fixture.platform->clipboardReads, reads + 1);
  QVERIFY(written.empty());

  fixture.platform->clipboardText.assign(2048, 'x');
  QVERIFY(dispatchClipboard(EventTypes::ClipboardChanged, currentSequence));
  QCOMPARE(fixture.platform->clipboardReads, reads + 2);
  QVERIFY(written.empty());

  const std::string replacement = "replacement synthetic clipboard payload";
  fixture.platform->clipboardText = replacement;
  QVERIFY(dispatchClipboard(EventTypes::ClipboardChanged, currentSequence));
  QCOMPARE(fixture.platform->clipboardReads, reads + 3);
  QVERIFY(written.find(replacement) != std::string::npos);
}

void ServerTests::SwitchToScreenInfo_alloc_screen()
{
  auto actual = new Server::SwitchToScreenInfo("test");
  QCOMPARE(actual->m_screen, "test");
  delete actual;
}

void ServerTests::KeyboardBroadcastInfo_alloc_stateAndSceens()
{
  auto info = new Server::KeyboardBroadcastInfo(Server::KeyboardBroadcastInfo::State::kOn, "test");
  QCOMPARE(info->m_state, Server::KeyboardBroadcastInfo::State::kOn);
  QCOMPARE(info->m_screens, "test");
  delete info;
}

void ServerTests::initTestCase()
{
  qunsetenv("SYNERGY_MOUSE_ADJUSTMENT");
  m_log.setFilter(LogLevel::Level::Error);
#ifdef Q_OS_WIN
  m_arch.init();
#endif
  static protocol_test::App app;
  static synergy::core::ipc::CoreIpcServer ipc(nullptr);
}

void ServerTests::warnsOnlyForUnexpectedScreenShutdownState_data()
{
  QTest::addColumn<bool>("primary");
  QTest::addColumn<bool>("entered");
  QTest::addColumn<QStringList>("expectedWarnings");

  QTest::newRow("primary-entered") << true << true << QStringList{};
  QTest::newRow("primary-not-entered") << true << false << QStringList{kPrimaryShutdownWarning};
  QTest::newRow("secondary-not-entered") << false << false << QStringList{};
  QTest::newRow("secondary-entered") << false << true << QStringList{kSecondaryShutdownWarning};
}

void ServerTests::warnsOnlyForUnexpectedScreenShutdownState()
{
  QFETCH(bool, primary);
  QFETCH(bool, entered);
  QFETCH(QStringList, expectedWarnings);

  protocol_test::PrivateSettings settings;
  protocol_test::EventQueue events;
  auto screen = std::make_unique<synergy::Screen>(new protocol_test::PlatformScreen(&events, primary), &events);
  if (primary && !entered) {
    QVERIFY(screen->leave());
  } else if (!primary && entered) {
    screen->enter(0);
  }
  QCOMPARE(screen->isOnScreen(), entered);

  QStringList warnings;
  {
    const ScreenShutdownCapture capture(m_log, warnings);
    screen.reset();
  }
  QCOMPARE(warnings, expectedWarnings);
}

void ServerTests::motionInsideScreenDoesNotSwitch()
{
  protocol_test::ServerFixture fixture;
  QCOMPARE(fixture.server->getNumClients(), 2u);
  fixture.movePrimary(798, 300);
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.secondaryStream->written.empty());
}

void ServerTests::crossingConnectedEdgeEntersSecondary_data()
{
  QTest::addColumn<int>("direction");
  QTest::addColumn<int>("x");
  QTest::addColumn<int>("y");
  QTest::addColumn<int>("expectedX");
  QTest::addColumn<int>("expectedY");
  QTest::newRow("right") << static_cast<int>(Direction::Right) << 799 << 300 << 0 << 300;
  QTest::newRow("left") << static_cast<int>(Direction::Left) << 0 << 300 << 799 << 300;
  QTest::newRow("top") << static_cast<int>(Direction::Top) << 400 << 0 << 400 << 599;
  QTest::newRow("bottom") << static_cast<int>(Direction::Bottom) << 400 << 599 << 400 << 0;
}

void ServerTests::crossingConnectedEdgeEntersSecondary()
{
  QFETCH(int, direction);
  QFETCH(int, x);
  QFETCH(int, y);
  QFETCH(int, expectedX);
  QFETCH(int, expectedY);
  protocol_test::ServerFixture fixture(true, static_cast<Direction>(direction));
  fixture.movePrimary(x, y);
  QCOMPARE(fixture.platform->leaves, 1);
  QVERIFY(!fixture.screen.isOnScreen());
  const auto &output = fixture.secondaryStream->written;
  QVERIFY(output.starts_with("CINN"));
  QCOMPARE(output.substr(4, 4), protocol_test::integers16({expectedX, expectedY}));
}

void ServerTests::requiresTwoEdgeTapsWithAnInwardRetreat_data()
{
  QTest::addColumn<int>("direction");
  QTest::addColumn<QPoint>("edge");
  QTest::addColumn<QPoint>("firstRetreat");
  QTest::addColumn<QPoint>("secondRetreat");
  QTest::newRow("right") << static_cast<int>(Direction::Right) << QPoint(799, 300) << QPoint(790, 300)
                         << QPoint(770, 300);
  QTest::newRow("left") << static_cast<int>(Direction::Left) << QPoint(0, 300) << QPoint(9, 300) << QPoint(29, 300);
  QTest::newRow("top") << static_cast<int>(Direction::Top) << QPoint(400, 0) << QPoint(400, 9) << QPoint(400, 29);
  QTest::newRow("bottom") << static_cast<int>(Direction::Bottom) << QPoint(400, 599) << QPoint(400, 590)
                          << QPoint(400, 570);
}

void ServerTests::requiresTwoEdgeTapsWithAnInwardRetreat()
{
  QFETCH(int, direction);
  QFETCH(QPoint, edge);
  QFETCH(QPoint, firstRetreat);
  QFETCH(QPoint, secondRetreat);
  protocol_test::ServerFixture fixture(true, static_cast<Direction>(direction));
  QVERIFY(fixture.config.addOption("", kOptionScreenSwitchTwoTap, 60000));
  QVERIFY(fixture.server->setConfig(fixture.config));
  auto &written = fixture.secondaryStream->written;
  written.clear();

  fixture.movePrimary(edge.x(), edge.y());
  QVERIFY(fixture.screen.isOnScreen());
  fixture.movePrimary(edge.x(), edge.y());
  QVERIFY(fixture.screen.isOnScreen());
  fixture.movePrimary(firstRetreat.x(), firstRetreat.y());
  fixture.movePrimary(secondRetreat.x(), secondRetreat.y());
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(written.find("CINN") == std::string::npos);

  fixture.movePrimary(edge.x(), edge.y());
  QCOMPARE(fixture.platform->leaves, 1);
  QVERIFY(!fixture.screen.isOnScreen());
  QVERIFY(written.find("CINN") != std::string::npos);
}

void ServerTests::lockedCornersAndScreenOverrides_data()
{
  QTest::addColumn<int>("direction");
  QTest::addColumn<QPoint>("corner");
  QTest::addColumn<QPoint>("clearEdge");
  QTest::addColumn<int>("mask");
  QTest::addColumn<bool>("overridden");
  QTest::newRow("top-right") << static_cast<int>(Direction::Right) << QPoint(799, 20) << QPoint(799, 300)
                             << static_cast<int>(s_topRightCornerMask) << false;
  QTest::newRow("bottom-left") << static_cast<int>(Direction::Left) << QPoint(0, 580) << QPoint(0, 300)
                               << static_cast<int>(s_bottomLeftCornerMask) << false;
  QTest::newRow("top-left") << static_cast<int>(Direction::Top) << QPoint(20, 0) << QPoint(400, 0)
                            << static_cast<int>(s_topLeftCornerMask) << false;
  QTest::newRow("bottom-right") << static_cast<int>(Direction::Bottom) << QPoint(779, 599) << QPoint(400, 599)
                                << static_cast<int>(s_bottomRightCornerMask) << false;
  QTest::newRow("screen-override") << static_cast<int>(Direction::Right) << QPoint(799, 20) << QPoint(799, 300)
                                   << static_cast<int>(s_topRightCornerMask) << true;
}

void ServerTests::lockedCornersAndScreenOverrides()
{
  QFETCH(int, direction);
  QFETCH(QPoint, corner);
  QFETCH(QPoint, clearEdge);
  QFETCH(int, mask);
  QFETCH(bool, overridden);
  protocol_test::ServerFixture fixture(true, static_cast<Direction>(direction));
  QVERIFY(fixture.config.addOption("", kOptionScreenSwitchCorners, mask));
  QVERIFY(fixture.config.addOption("", kOptionScreenSwitchCornerSize, 50));
  if (overridden) {
    QVERIFY(fixture.config.addOption("primary", kOptionScreenSwitchCorners, 0));
  }
  QVERIFY(fixture.server->setConfig(fixture.config));
  fixture.movePrimary(corner.x(), corner.y());
  QCOMPARE(fixture.screen.isOnScreen(), !overridden);
  if (!overridden) {
    QCOMPARE(fixture.platform->leaves, 0);
    fixture.movePrimary(clearEdge.x(), clearEdge.y());
  }
  QCOMPARE(fixture.platform->leaves, 1);
  QVERIFY(!fixture.screen.isOnScreen());
}

void ServerTests::crossingMissingNeighborDoesNotSwitch()
{
  protocol_test::ServerFixture fixture(false);
  fixture.movePrimary(799, 300);
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.screen.isOnScreen());
}

void ServerTests::delayedEdgeSwitchHonorsModifiersAndTimer_data()
{
  QTest::addColumn<bool>("heldAtEdge");
  QTest::addColumn<bool>("heldAtTimeout");
  QTest::addColumn<bool>("currentTimer");
  QTest::newRow("missing-at-edge") << false << false << true;
  QTest::newRow("released-before-timeout") << true << false << true;
  QTest::newRow("unrelated-timer") << true << true << false;
  QTest::newRow("held-through-timeout") << true << true << true;
}

void ServerTests::delayedEdgeSwitchHonorsModifiersAndTimer()
{
  QFETCH(bool, heldAtEdge);
  QFETCH(bool, heldAtTimeout);
  QFETCH(bool, currentTimer);
  protocol_test::ServerFixture fixture;
  QVERIFY(fixture.config.addOption("", kOptionScreenSwitchDelay, 300));
  QVERIFY(fixture.config.addOption("", kOptionScreenSwitchNeedsShift, 1));
  QVERIFY(fixture.server->setConfig(fixture.config));
  fixture.secondaryStream->written.clear();
  fixture.platform->modifiers = heldAtEdge ? KeyModifierShift : 0;
  fixture.movePrimary(799, 300);
  auto *timer = fixture.events.timerForTarget(fixture.server.get());
  QCOMPARE(timer != nullptr, heldAtEdge);
  QVERIFY(fixture.screen.isOnScreen());
  if (!heldAtEdge)
    return;

  fixture.platform->modifiers = heldAtTimeout ? KeyModifierShift : 0;
  EventQueueTimer otherTimer;
  IEventQueue::TimerEvent timeout{currentTimer ? timer : &otherTimer, 1};
  QVERIFY(fixture.events.dispatchEvent(
      Event(EventTypes::Timer, fixture.server.get(), &timeout, Event::EventFlags::DontFreeData)
  ));
  const bool switched = heldAtTimeout && currentTimer;
  QCOMPARE(fixture.screen.isOnScreen(), !switched);
  QCOMPARE(fixture.secondaryStream->written.starts_with("CINN"), switched);
  QCOMPARE(fixture.events.timerForTarget(fixture.server.get()) != nullptr, !currentTimer);
}

void ServerTests::crossingOfflineCycleDoesNotSwitch()
{
  protocol_test::ServerFixture fixture;
  auto &config = fixture.config;
  QVERIFY(config.addScreen("offline-a"));
  QVERIFY(config.addScreen("offline-b"));
  QVERIFY(config.disconnect("primary", Direction::Right));
  QVERIFY(config.connect("primary", Direction::Right, 0.0f, 1.0f, "offline-a", 0.0f, 1.0f));
  QVERIFY(config.connect("offline-a", Direction::Right, 0.0f, 1.0f, "offline-b", 0.0f, 1.0f));
  QVERIFY(config.connect("offline-b", Direction::Right, 0.0f, 1.0f, "offline-a", 0.0f, 1.0f));
  QVERIFY(fixture.server->setConfig(config));
  fixture.secondaryStream->written.clear();

  fixture.movePrimary(799, 300);
  QVERIFY(fixture.screen.isOnScreen());
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.secondaryStream->written.empty());
}

void ServerTests::crossingOfflineCycleCanExitAtDifferentPosition()
{
  protocol_test::ServerFixture fixture;
  auto &config = fixture.config;
  QVERIFY(config.addScreen("offline-a"));
  QVERIFY(config.addScreen("offline-b"));
  QVERIFY(config.disconnect("primary", Direction::Right));
  QVERIFY(config.connect("primary", Direction::Right, 0.0f, 1.0f, "offline-a", 0.0f, 1.0f));
  QVERIFY(config.connect("offline-a", Direction::Right, 0.0f, 0.5f, "offline-b", 0.0f, 1.0f));
  QVERIFY(config.connect("offline-a", Direction::Right, 0.5f, 1.0f, "secondary", 0.0f, 1.0f));
  QVERIFY(config.connect("offline-b", Direction::Right, 0.0f, 1.0f, "offline-a", 0.5f, 1.0f));
  QVERIFY(fixture.server->setConfig(config));
  fixture.secondaryStream->written.clear();

  fixture.movePrimary(799, 100);
  QVERIFY(!fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("CINN" + protocol_test::integers16({0, 201})));
}

void ServerTests::deniedLeaveDoesNotEnterSecondary()
{
  protocol_test::ServerFixture fixture;
  fixture.platform->allowLeave = false;
  fixture.movePrimary(799, 300);
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.empty());
}

void ServerTests::pressedMousePreventsEdgeSwitch()
{
  protocol_test::ServerFixture fixture;
  fixture.platform->mousePressed = true;
  fixture.movePrimary(799, 300);
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.secondaryStream->written.empty());
}

void ServerTests::explicitSwitchReturnsToPrimary()
{
  protocol_test::ServerFixture fixture;
  fixture.switchTo("secondary");
  QCOMPARE(fixture.platform->leaves, 1);
  QVERIFY(fixture.secondaryStream->written.starts_with("CINN"));
  fixture.secondaryStream->written.clear();
  fixture.switchTo("primary");
  QCOMPARE(fixture.platform->enters, 1);
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("COUT"));
}

void ServerTests::unknownTargetDoesNotSwitch()
{
  protocol_test::ServerFixture fixture;
  fixture.switchTo("missing");
  QCOMPARE(fixture.platform->leaves, 0);
  QVERIFY(fixture.secondaryStream->written.empty());
}

void ServerTests::switchesDirectionAndTogglesActiveScreen()
{
  protocol_test::ServerFixture fixture;
  auto *filter = fixture.config.getInputFilter();
  const auto switchInDirection = [&](Direction direction) {
    Server::SwitchInDirectionInfo info(direction);
    return fixture.events.dispatchEvent(
        Event(EventTypes::ServerSwitchInDirection, filter, &info, Event::EventFlags::DontFreeData)
    );
  };
  QVERIFY(switchInDirection(Direction::Left));
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.empty());
  QVERIFY(switchInDirection(Direction::Right));
  QVERIFY(!fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("CINN"));

  fixture.secondaryStream->written.clear();
  QVERIFY(fixture.events.dispatchEvent(Event(EventTypes::ServerToggleScreen, filter)));
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("COUT"));
  fixture.secondaryStream->written.clear();
  QVERIFY(fixture.events.dispatchEvent(Event(EventTypes::ServerToggleScreen, filter)));
  QVERIFY(!fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("CINN"));
}

void ServerTests::toggleWithNoSecondaryKeepsPrimary()
{
  protocol_test::ServerFixture fixture(false);
  QVERIFY(fixture.events.dispatchEvent(Event(EventTypes::ServerToggleScreen, fixture.config.getInputFilter())));
  QVERIFY(fixture.screen.isOnScreen());
}

void ServerTests::cursorLockPreventsCrossingUntilUnlocked()
{
  protocol_test::ServerFixture fixture;
  using Lock = Server::LockCursorToScreenInfo;
  const auto setLock = [&](Lock::State state) {
    Lock info(state);
    return fixture.events.dispatchEvent(Event(
        EventTypes::ServerLockCursorToScreen, fixture.config.getInputFilter(), &info, Event::EventFlags::DontFreeData
    ));
  };
  QVERIFY(setLock(Lock::kOn));
  fixture.movePrimary(799, 300);
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.empty());

  QVERIFY(setLock(Lock::kToggle));
  fixture.movePrimary(400, 300);
  QVERIFY(setLock(Lock::kOff));
  fixture.movePrimary(799, 300);
  QVERIFY(!fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("CINN"));
}

void ServerTests::routesRepeatButtonsAndWheelToActiveScreen()
{
  protocol_test::ServerFixture fixture;
  auto *filter = fixture.config.getInputFilter();
  constexpr auto key = kKeyF4;
  constexpr auto mask = KeyModifierShift;
  IKeyState::KeyInfo repeat{key, mask, 14, 3, {}};
  IPrimaryScreen::ButtonInfo button{2, 0};
  IPrimaryScreen::WheelInfo wheel{120, -240};
  const auto relay = [&] {
    QVERIFY(fixture.events.dispatchEvent(
        Event(EventTypes::KeyStateKeyRepeat, filter, &repeat, Event::EventFlags::DontFreeData)
    ));
    QVERIFY(fixture.events.dispatchEvent(
        Event(EventTypes::PrimaryScreenButtonDown, filter, &button, Event::EventFlags::DontFreeData)
    ));
    QVERIFY(fixture.events.dispatchEvent(
        Event(EventTypes::PrimaryScreenButtonUp, filter, &button, Event::EventFlags::DontFreeData)
    ));
    QVERIFY(fixture.events.dispatchEvent(
        Event(EventTypes::PrimaryScreenWheel, fixture.primary.getEventTarget(), &wheel, Event::EventFlags::DontFreeData)
    ));
  };
  relay();
  QVERIFY(fixture.secondaryStream->written.empty());

  fixture.switchTo("secondary");
  QVERIFY(!fixture.screen.isOnScreen());
  fixture.secondaryStream->written.clear();
  fixture.movePrimary(799, 300);
  QVERIFY(fixture.secondaryStream->written.empty());
  relay();
  const auto expected = "DKRP" + protocol_test::integers16({key, mask, 3}) + "DMDN\x02" + "DMUP\x02" + "DMWM" +
                        protocol_test::integers16({-240});
  QCOMPARE(fixture.secondaryStream->written, expected);
}

void ServerTests::secondaryMotionClampsAndReturnsToPrimary()
{
  protocol_test::ServerFixture fixture;
  QVERIFY(fixture.moveSecondary(1, 1));
  QVERIFY(fixture.secondaryStream->written.empty());
  fixture.switchTo("secondary");
  QVERIFY(!fixture.screen.isOnScreen());
  fixture.secondaryStream->written.clear();

  // The secondary has a left-hand neighbor. Its other three edges clamp.
  QVERIFY(fixture.moveSecondary(20, 0));
  QVERIFY(fixture.moveSecondary(std::numeric_limits<int>::max(), 0));
  QVERIFY(fixture.moveSecondary(0, 700));
  QVERIFY(fixture.moveSecondary(0, -700));
  QVERIFY(fixture.secondaryStream->written.ends_with("DMMV" + protocol_test::integers16({799, 0})));
  QVERIFY(fixture.secondaryStream->written.find("DMMV" + protocol_test::integers16({799, 599})) != std::string::npos);

  fixture.secondaryStream->written.clear();
  QVERIFY(fixture.moveSecondary(0, -1));
  QVERIFY(fixture.secondaryStream->written.empty());
  QVERIFY(fixture.moveSecondary(-900, 300));
  QVERIFY(fixture.screen.isOnScreen());
  QVERIFY(fixture.secondaryStream->written.starts_with("COUT"));
}

void ServerTests::lockedSecondaryMotionUsesRelativePackets()
{
  protocol_test::ServerFixture fixture(true, Direction::Right, true);
  QVERIFY(fixture.config.addOption("", kOptionRelativeMouseMoves, 1));
  QVERIFY(fixture.server->setConfig(fixture.config));
  fixture.switchTo("secondary");
  QVERIFY(!fixture.screen.isOnScreen());
  Server::LockCursorToScreenInfo lock(Server::LockCursorToScreenInfo::kOn);
  QVERIFY(fixture.events.dispatchEvent(Event(
      EventTypes::ServerLockCursorToScreen, fixture.config.getInputFilter(), &lock, Event::EventFlags::DontFreeData
  )));
  fixture.secondaryStream->written.clear();

  QVERIFY(fixture.moveSecondary(-12, 19));
  QCOMPARE(fixture.secondaryStream->written, "DMRM" + protocol_test::integers16({-12, 19}));
  QVERIFY(!fixture.screen.isOnScreen());

  lock.m_state = Server::LockCursorToScreenInfo::kOff;
  QVERIFY(fixture.events.dispatchEvent(Event(
      EventTypes::ServerLockCursorToScreen, fixture.config.getInputFilter(), &lock, Event::EventFlags::DontFreeData
  )));
  fixture.secondaryStream->written.clear();
  QVERIFY(fixture.moveSecondary(20, 20));
  QVERIFY(fixture.secondaryStream->written.starts_with("DMMV"));
}

void ServerTests::secondaryMotionScaling_data()
{
  QTest::addColumn<QByteArray>("setting");
  QTest::addColumn<int>("dx");
  QTest::addColumn<int>("dy");
  QTest::addColumn<int>("expectedX");
  QTest::addColumn<int>("expectedY");
  QTest::newRow("fraction") << QByteArray(" 1.5 ") << -3 << 3 << -5 << 5;
  QTest::newRow("zero") << QByteArray("0") << -3 << 3 << 0 << 0;
  QTest::newRow("inversion") << QByteArray("-2") << -3 << 3 << 6 << -6;
  QTest::newRow("trailing-junk") << QByteArray("2x") << 7 << -11 << 7 << -11;
  QTest::newRow("not-a-number") << QByteArray("NaN") << 7 << -11 << 7 << -11;
  QTest::newRow("infinity") << QByteArray("inf") << 7 << -11 << 7 << -11;
  QTest::newRow("out-of-range-setting") << QByteArray("1e309") << 7 << -11 << 7 << -11;
  QTest::newRow("large-finite-setting") << QByteArray("1e300") << 7 << -11 << 32767 << -32768;
  QTest::newRow("large-event") << QByteArray() << std::numeric_limits<int>::min() << std::numeric_limits<int>::max()
                               << -32768 << 32767;
}

void ServerTests::secondaryMotionScaling()
{
  QFETCH(QByteArray, setting);
  QFETCH(int, dx);
  QFETCH(int, dy);
  QFETCH(int, expectedX);
  QFETCH(int, expectedY);
  if (!setting.isNull())
    QVERIFY(qputenv("SYNERGY_MOUSE_ADJUSTMENT", setting));
  const auto restore = qScopeGuard([] { qunsetenv("SYNERGY_MOUSE_ADJUSTMENT"); });
  protocol_test::ServerFixture fixture(true, Direction::Right, true);
  QVERIFY(fixture.config.addOption("", kOptionRelativeMouseMoves, 1));
  QVERIFY(fixture.server->setConfig(fixture.config));
  fixture.switchTo("secondary");
  Server::LockCursorToScreenInfo lock(Server::LockCursorToScreenInfo::kOn);
  QVERIFY(fixture.events.dispatchEvent(Event(
      EventTypes::ServerLockCursorToScreen, fixture.config.getInputFilter(), &lock, Event::EventFlags::DontFreeData
  )));
  fixture.secondaryStream->written.clear();
  QVERIFY(fixture.moveSecondary(dx, dy));
  QCOMPARE(fixture.secondaryStream->written, "DMRM" + protocol_test::integers16({expectedX, expectedY}));
}

void ServerTests::routesKeyEventsWithBroadcast_data()
{
  QTest::addColumn<bool>("broadcast");
  QTest::addColumn<bool>("secondaryActive");
  QTest::addColumn<QString>("broadcastTargets");
  QTest::addColumn<QString>("keyTargets");
  QTest::addColumn<bool>("receivesKey");
  QTest::newRow("disabled-on-primary") << false << false << QString() << QString() << false;
  QTest::newRow("disabled-on-secondary") << false << true << QString() << QString() << true;
  QTest::newRow("broadcast-all") << true << false << QString() << QString() << true;
  QTest::newRow("broadcast-selected") << true << false << QStringLiteral(":secondary:") << QString() << true;
  QTest::newRow("broadcast-excluded") << true << true << QStringLiteral(":primary:") << QString() << false;
  QTest::newRow("explicit-destination") << true << false << QStringLiteral(":primary:") << QStringLiteral(":secondary:")
                                        << true;
  QTest::newRow("explicit-exclusion") << true << true << QStringLiteral(":secondary:") << QStringLiteral(":primary:")
                                      << false;
}

void ServerTests::routesKeyEventsWithBroadcast()
{
  QFETCH(bool, broadcast);
  QFETCH(bool, secondaryActive);
  QFETCH(QString, broadcastTargets);
  QFETCH(QString, keyTargets);
  QFETCH(bool, receivesKey);
  protocol_test::ServerFixture fixture;
  if (secondaryActive)
    fixture.switchTo("secondary");
  fixture.secondaryStream->written.clear();
  auto *inputFilter = fixture.config.getInputFilter();
  using Broadcast = Server::KeyboardBroadcastInfo;
  Broadcast mode(broadcast ? Broadcast::kOn : Broadcast::kOff, broadcastTargets.toStdString());
  QVERIFY(fixture.events.dispatchEvent(
      Event(EventTypes::ServerKeyboardBroadcast, inputFilter, &mode, Event::EventFlags::DontFreeData)
  ));

  constexpr auto key = kKeyF4;
  constexpr auto mask = KeyModifierShift;
  IKeyState::KeyInfo input{key, mask, 14, 1, keyTargets.toStdString()};
  QVERIFY(fixture.events.dispatchEvent(
      Event(EventTypes::KeyStateKeyDown, inputFilter, &input, Event::EventFlags::DontFreeData)
  ));
  QVERIFY(fixture.events.dispatchEvent(
      Event(EventTypes::KeyStateKeyUp, inputFilter, &input, Event::EventFlags::DontFreeData)
  ));
  const auto payload = protocol_test::integers16({key, mask});
  QCOMPARE(fixture.secondaryStream->written, receivesKey ? "DKDN" + payload + "DKUP" + payload : std::string());
}

void ServerTests::configurationWithoutPrimaryIsRejected()
{
  protocol_test::ServerFixture fixture;
  synergy::server::Config invalid(&fixture.events);
  invalid.addScreen("secondary");
  QVERIFY(!fixture.server->setConfig(invalid));
  QCOMPARE(fixture.server->getNumClients(), 2u);
  fixture.movePrimary(799, 300);
  QCOMPARE(fixture.platform->leaves, 1);
}

void ServerTests::loopbackClientSwitchesAndReconnects_data()
{
  QTest::addColumn<bool>("useTls");
  QTest::newRow("tcp") << false;
  QTest::newRow("tls-peer-auth") << true;
}

void ServerTests::loopbackClientSwitchesAndReconnects()
{
  QFETCH(bool, useTls);
  protocol_test::PrivateSettings settings;
  QTemporaryDir certificates;
  QVERIFY(certificates.isValid());
  TlsConfig serverTls;
  TlsConfig clientTls;
  if (useTls) {
    const auto serverCertificate = certificates.filePath("server.pem");
    const auto clientCertificate = certificates.filePath("client.pem");
    synergy::generatePemSelfSignedCert(serverCertificate, kMinimumRsaBits);
    synergy::generatePemSelfSignedCert(clientCertificate, kMinimumRsaBits);
    serverTls.certificatePath = serverCertificate.toStdString();
    serverTls.trustedClientsDbPath = certificates.filePath("trusted-clients").toStdString();
    clientTls.certificatePath = clientCertificate.toStdString();
    clientTls.trustedServersDbPath = certificates.filePath("trusted-servers").toStdString();
    QVERIFY(trustCertificate(clientCertificate, serverTls.trustedClientsDbPath));
    QVERIFY(trustCertificate(serverCertificate, clientTls.trustedServersDbPath));
  }

  // Only the display endpoints are simulated. Use production protocol objects
  // and real Qt sockets on a private ephemeral loopback port.
  int connected = 0;
  int disconnected = 0;
  QString connectionFailure;
  EventQueue events;
  auto *primaryPlatform = new protocol_test::PlatformScreen(&events, true);
  auto *secondaryPlatform = new protocol_test::PlatformScreen(&events, false);
  synergy::Screen primaryScreen(primaryPlatform, &events);
  synergy::Screen secondaryScreen(secondaryPlatform, &events);
  PrimaryClient primary("primary", &primaryScreen);
  synergy::server::Config config(&events);
  QVERIFY(config.addScreen("primary"));
  QVERIFY(config.addScreen("secondary"));
  QVERIFY(config.connect("primary", Direction::Right, 0.0f, 1.0f, "secondary", 0.0f, 1.0f));
  QVERIFY(config.connect("secondary", Direction::Left, 0.0f, 1.0f, "primary", 0.0f, 1.0f));
  QVERIFY(config.addOption("", kOptionClipboardSharing, 0));

  NetworkAddress listenAddress("127.0.0.1", 0);
  listenAddress.resolve();
  auto serverFactory = std::make_unique<LoopbackQtSocketFactory>(&events, serverTls);
  auto *boundFactory = serverFactory.get();
  ClientListener listener(
      listenAddress, std::move(serverFactory), &events, useTls ? SecurityLevel::PeerAuth : SecurityLevel::PlainText
  );
  const auto port = boundFactory->serverPort();
  QVERIFY(port != 0);
  Server server(config, &primary, &primaryScreen, &events, NetworkProtocol::Synergy, FileTransferSettings{});
  listener.setServer(&server);
  server.setListener(&listener);
  events.addHandler(EventTypes::ClientListenerAccepted, &listener, [&](const auto &) {
    if (auto *proxy = listener.getNextClient()) {
      server.adoptClient(proxy);
    }
  });

  ClientConfig clientConfig;
  clientConfig.useSecureNetwork = useTls;
  Client client(
      &events, "secondary", NetworkAddress("127.0.0.1", port), std::make_unique<QtSocketFactory>(&events, clientTls),
      &secondaryScreen, clientConfig
  );
  events.addHandler(EventTypes::ClientConnected, client.getEventTarget(), [&](const auto &) { ++connected; });
  events.addHandler(EventTypes::ClientDisconnected, client.getEventTarget(), [&](const auto &) { ++disconnected; });
  const auto recordFailure = [&connectionFailure](const Event &event) {
    // These Client events use DontFreeData, so their handler owns the payload.
    const std::unique_ptr<Client::FailInfo> info(static_cast<Client::FailInfo *>(event.getData()));
    if (connectionFailure.isEmpty()) {
      connectionFailure = event.getType() == EventTypes::ClientConnectionRefused
                              ? QStringLiteral("Client connection refused: %1").arg(info->m_what)
                              : QStringLiteral("Client connection failed: %1").arg(info->m_what);
    }
  };
  events.addHandler(EventTypes::ClientConnectionFailed, client.getEventTarget(), recordFailure);
  events.addHandler(EventTypes::ClientConnectionRefused, client.getEventTarget(), recordFailure);

  // This test previously exercised two reconnect cycles. Keep every existing
  // protocol assertion, but run a meaningful bounded lifecycle soak per row.
  constexpr int kReconnectCycles = 64;
  for (int cycle = 1; cycle <= kReconnectCycles; ++cycle) {
    client.connect();
    const bool handshakeCompleted =
        pumpUntil(events, connectionFailure, [&] { return connected == cycle && server.getNumClients() == 2; });
    QVERIFY2(
        handshakeCompleted,
        connectionFailure.isEmpty() ? "Timed out waiting for the client handshake" : qPrintable(connectionFailure)
    );
    QCOMPARE(listener.connectionCount(), 1u);
    QCOMPARE(secondaryPlatform->enables, cycle);

    IPrimaryScreen::MotionInfo edge{799, 300};
    QVERIFY(events.dispatchEvent(Event(
        EventTypes::PrimaryScreenMotionOnPrimary, primary.getEventTarget(), &edge, Event::EventFlags::DontFreeData
    )));
    const bool enteredClient = pumpUntil(events, connectionFailure, [&] { return secondaryPlatform->enters == cycle; });
    QVERIFY2(
        enteredClient,
        connectionFailure.isEmpty() ? "Timed out waiting for the client screen to enter" : qPrintable(connectionFailure)
    );
    QVERIFY(!primaryScreen.isOnScreen());
    QCOMPARE(secondaryPlatform->cursorX, 0);
    QCOMPARE(secondaryPlatform->cursorY, 300);

    Server::SwitchToScreenInfo back("primary");
    QVERIFY(events.dispatchEvent(
        Event(EventTypes::ServerSwitchToScreen, config.getInputFilter(), &back, Event::EventFlags::DontFreeData)
    ));
    const bool leftClient = pumpUntil(events, connectionFailure, [&] { return secondaryPlatform->leaves == cycle; });
    QVERIFY2(
        leftClient,
        connectionFailure.isEmpty() ? "Timed out waiting for the client screen to leave" : qPrintable(connectionFailure)
    );
    QVERIFY(primaryScreen.isOnScreen());

    client.disconnect(nullptr);
    const bool bothDisconnected =
        pumpUntil(events, connectionFailure, [&] { return disconnected == cycle && server.getNumClients() == 1; });
    QVERIFY2(
        bothDisconnected,
        connectionFailure.isEmpty() ? "Timed out waiting for both peers to disconnect" : qPrintable(connectionFailure)
    );
    QVERIFY(!client.isConnected());
    QCOMPARE(listener.connectionCount(), 0u);
    QCOMPARE(secondaryPlatform->disables, cycle);
  }
}

void ServerTests::loopbackClientListenerCapsPendingConnections()
{
  constexpr std::size_t kConnectionCapacity = 32;
  protocol_test::PrivateSettings settings;
  protocol_test::EventQueue events;
  auto *primaryPlatform = new protocol_test::PlatformScreen(&events, true);
  auto *secondaryPlatform = new protocol_test::PlatformScreen(&events, false);
  synergy::Screen primaryScreen(primaryPlatform, &events);
  synergy::Screen secondaryScreen(secondaryPlatform, &events);
  PrimaryClient primary("primary", &primaryScreen);
  synergy::server::Config config(&events);
  QVERIFY(config.addScreen("primary"));
  QVERIFY(config.addScreen("secondary"));
  QVERIFY(config.addOption("", kOptionClipboardSharing, 0));

  NetworkAddress listenAddress("127.0.0.1", 0);
  listenAddress.resolve();
  auto serverFactory = std::make_unique<LoopbackQtSocketFactory>(&events, TlsConfig{});
  auto *boundFactory = serverFactory.get();
  ClientListener listener(listenAddress, std::move(serverFactory), &events, SecurityLevel::PlainText);
  const auto port = boundFactory->serverPort();
  QVERIFY(port != 0);
  Server server(config, &primary, &primaryScreen, &events, NetworkProtocol::Synergy, FileTransferSettings{});
  listener.setServer(&server);
  server.setListener(&listener);
  events.addHandler(EventTypes::ClientListenerAccepted, &listener, [&](const auto &) {
    if (auto *proxy = listener.getNextClient()) {
      server.adoptClient(proxy);
    }
  });

  std::size_t observedPeak = 0;
  const auto observeCapacity = [&] { observedPeak = std::max(observedPeak, listener.connectionCount()); };
  std::vector<std::unique_ptr<QTcpSocket>> pendingSockets;
  pendingSockets.reserve(kConnectionCapacity);
  for (std::size_t i = 0; i < kConnectionCapacity; ++i) {
    auto socket = std::make_unique<QTcpSocket>();
    QObject::connect(socket.get(), &QTcpSocket::connected, observeCapacity);
    socket->connectToHost(QHostAddress::LocalHost, port);
    pendingSockets.push_back(std::move(socket));
  }
  QVERIFY2(
      pumpLoopbackUntil(
          events,
          [&] {
            observeCapacity();
            return listener.connectionCount() == kConnectionCapacity;
          }
      ),
      "Timed out filling the listener's pending connection capacity"
  );
  QCOMPARE(listener.connectionCount(), kConnectionCapacity);

  QTcpSocket rejectedSocket;
  bool rejectedSocketConnected = false;
  bool rejectedSocketClosed = false;
  QObject::connect(&rejectedSocket, &QTcpSocket::connected, [&] {
    rejectedSocketConnected = true;
    observeCapacity();
  });
  QObject::connect(&rejectedSocket, &QTcpSocket::disconnected, [&] {
    rejectedSocketClosed = true;
    observeCapacity();
  });
  rejectedSocket.connectToHost(QHostAddress::LocalHost, port);
  QVERIFY2(
      pumpLoopbackUntil(
          events,
          [&] {
            observeCapacity();
            return rejectedSocketConnected && rejectedSocketClosed;
          }
      ),
      "The over-capacity loopback connection was not promptly closed"
  );
  QCOMPARE(listener.connectionCount(), kConnectionCapacity);
  QVERIFY(observedPeak <= kConnectionCapacity);

  pendingSockets.back()->disconnectFromHost();
  QVERIFY2(
      pumpLoopbackUntil(
          events,
          [&] {
            observeCapacity();
            return listener.connectionCount() == kConnectionCapacity - 1;
          }
      ),
      "Closing a pending connection did not release listener capacity"
  );

  int clientConnected = 0;
  ClientConfig clientConfig;
  clientConfig.useSecureNetwork = false;
  Client client(
      &events, "secondary", NetworkAddress("127.0.0.1", port), std::make_unique<QtSocketFactory>(&events, TlsConfig{}),
      &secondaryScreen, clientConfig
  );
  events.addHandler(EventTypes::ClientConnected, client.getEventTarget(), [&](const auto &) {
    ++clientConnected;
    observeCapacity();
  });
  client.connect();
  QVERIFY2(
      pumpLoopbackUntil(
          events,
          [&] {
            observeCapacity();
            return clientConnected == 1 && client.isConnected() && server.getNumClients() == 2;
          }
      ),
      "A recognized client did not complete the sharing handshake in the freed slot"
  );
  QCOMPARE(listener.connectionCount(), kConnectionCapacity);
  QVERIFY(observedPeak <= kConnectionCapacity);

  client.disconnect(nullptr);
  for (const auto &socket : pendingSockets) {
    socket->disconnectFromHost();
  }
  QVERIFY2(
      pumpLoopbackUntil(
          events,
          [&] {
            observeCapacity();
            return !client.isConnected() && server.getNumClients() == 1 && listener.connectionCount() == 0;
          }
      ),
      "Loopback capacity sockets were not all released during cleanup"
  );
  QCOMPARE(listener.connectionCount(), 0u);
  QVERIFY(observedPeak <= kConnectionCapacity);
}

QTEST_MAIN(ServerTests)
