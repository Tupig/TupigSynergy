/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "gui/Messages.h"

#include "common/RuntimeContext.h"
#include "common/Settings.h"
#include "gui/Logger.h"
#include "gui/widgets/MessagePage.h"
#include "gui/widgets/PageHost.h"

#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QtTest>

#include <functional>
#include <thread>

using namespace synergy::gui;

namespace {

QStackedWidget *makeHost(PageHost &host, QWidget *home)
{
  auto *stack = new QStackedWidget(&host);
  stack->setObjectName(QStringLiteral("pageStack"));
  stack->addWidget(home);
  auto *layout = new QVBoxLayout(&host);
  layout->addWidget(stack);
  return stack;
}

QMessageBox *visibleMessageBox()
{
  const auto widgets = QApplication::topLevelWidgets();
  for (auto *widget : widgets) {
    if (auto *box = qobject_cast<QMessageBox *>(widget); box && box->isVisible())
      return box;
  }
  return nullptr;
}

bool clickVisibleMessageBox(const std::function<QAbstractButton *(QMessageBox *)> &select)
{
  auto *box = visibleMessageBox();
  if (!box)
    return false;
  auto *button = select(box);
  if (!button)
    return false;
  button->click();
  return true;
}

bool runModal(const std::function<void()> &show, const std::function<QAbstractButton *(QMessageBox *)> &select)
{
  bool clicked = false;
  bool timedOut = false;
  QElapsedTimer elapsed;
  elapsed.start();
  QTimer timer;
  timer.setInterval(0);
  QObject::connect(&timer, &QTimer::timeout, [&] {
    if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
      if (auto *button = select(box)) {
        clicked = true;
        button->click();
        timer.stop();
        return;
      }
    }
    if (timedOut || elapsed.elapsed() < 2000)
      return;
    if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
      box->reject();
    timedOut = true;
    timer.stop();
  });
  timer.start();
  show();
  timer.stop();
  QCoreApplication::processEvents();
  return clicked && !timedOut;
}

std::function<QAbstractButton *(QMessageBox *)> standardButton(QMessageBox::StandardButton wanted)
{
  return [wanted](QMessageBox *box) -> QAbstractButton * { return box->button(wanted); };
}

std::function<QAbstractButton *(QMessageBox *)> roleButton(QMessageBox::ButtonRole wanted)
{
  return [wanted](QMessageBox *box) -> QAbstractButton * {
    const auto buttons = box->buttons();
    for (auto *button : buttons) {
      if (box->buttonRole(button) == wanted)
        return button;
    }
    return nullptr;
  };
}

QString pageText(PageHost &host)
{
  auto *page = host.findChild<MessagePage *>();
  if (!page)
    return {};
  auto *label = page->findChild<QLabel *>(QStringLiteral("messageText"));
  return label ? label->text() : QString();
}

bool closeFirstPage(PageHost &host)
{
  auto *page = host.findChild<MessagePage *>();
  if (!page)
    return false;
  const auto buttons = page->findChildren<QPushButton *>();
  if (buttons.isEmpty())
    return false;
  buttons.first()->click();
  QCoreApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return !host.hasEditor();
}

void setConnectedMode(Settings::CoreMode coreMode, Settings::ProcessMode processMode, bool closeToTray)
{
  Settings::setValue(Settings::Core::CoreMode, int(coreMode));
  Settings::setValue(Settings::Core::ProcessMode, int(processMode));
  Settings::setValue(Settings::Gui::CloseToTray, closeToTray);
}

} // namespace

class MessagesTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void fileLineAndNonErrorRouting();
  void criticalDialogLifecycle();
  void criticalDialogFromWorkerThread();
  void closeReminderAndReadOnly();
  void firstServerAndConnectedPages();
  void newClientPrompt();
  void clearSettingsPrompt();
  void daemonOfflineChoices();
};

void MessagesTests::fileLineAndNonErrorRouting()
{
  const QMessageLogContext withoutFile(nullptr, 0, nullptr, nullptr);
  static const char sourceFile[] = "MessagesFixture.cpp";
  const QMessageLogContext withFile(sourceFile, 42, nullptr, nullptr);

  QSignalSpy lines(Logger::instance(), &Logger::newLine);
  QVERIFY(lines.isValid());
  messages::messageHandler(QtInfoMsg, withoutFile, QStringLiteral("messages-info"));
  messages::messageHandler(QtWarningMsg, withFile, QStringLiteral("messages-warning"));
  QCOMPARE(lines.count(), 2);
  QVERIFY(lines.at(0).first().toString().contains(QStringLiteral("messages-info")));
  QVERIFY(lines.at(1).first().toString().contains(QStringLiteral("MessagesFixture.cpp:42")));
  QVERIFY(!visibleMessageBox());
}

void MessagesTests::criticalDialogLifecycle()
{
  const QMessageLogContext context(nullptr, 0, nullptr, nullptr);
  const auto first = QStringLiteral("messages-critical-first");
  messages::messageHandler(QtCriticalMsg, context, first);

  QMessageBox *box = nullptr;
  QTRY_VERIFY(box = visibleMessageBox());
  messages::raiseCriticalDialog();
  QVERIFY(box->isVisible());
  QVERIFY(clickVisibleMessageBox(standardButton(QMessageBox::Ignore)));
  QTRY_VERIFY(!box->isVisible());

  messages::messageHandler(QtCriticalMsg, context, first);
  QCoreApplication::processEvents();
  QVERIFY(!visibleMessageBox());

  messages::messageHandler(QtCriticalMsg, context, QStringLiteral("messages-critical-second"));
  QTRY_VERIFY(box = visibleMessageBox());
  QVERIFY(clickVisibleMessageBox(standardButton(QMessageBox::Ok)));
  QTRY_VERIFY(!box->isVisible());
}

void MessagesTests::criticalDialogFromWorkerThread()
{
  const QMessageLogContext context(nullptr, 0, nullptr, nullptr);
  const auto message = QStringLiteral("messages-critical-worker");
  std::thread worker([&] { messages::messageHandler(QtCriticalMsg, context, message); });
  worker.join();

  QMessageBox *box = nullptr;
  QTRY_VERIFY(box = visibleMessageBox());
  QVERIFY(clickVisibleMessageBox(standardButton(QMessageBox::Ok)));
  QTRY_VERIFY(!box->isVisible());
}

void MessagesTests::closeReminderAndReadOnly()
{
  QVERIFY(runModal([] { messages::showCloseReminder(nullptr); }, standardButton(QMessageBox::Ok)));
  QVERIFY(runModal(
      [] { messages::showReadOnlySettings(nullptr, QStringLiteral("/read-only/settings.conf")); },
      standardButton(QMessageBox::Ok)
  ));
}

void MessagesTests::firstServerAndConnectedPages()
{
  {
    PageHost host;
    QWidget home;
    makeHost(host, &home);
    messages::showFirstServerStartMessage(&host);
    QTRY_VERIFY(host.hasEditor());
    QVERIFY(pageText(host).contains(QStringLiteral("server is now running")));
    QVERIFY(closeFirstPage(host));
  }

  struct Case
  {
    Settings::CoreMode coreMode;
    Settings::ProcessMode processMode;
    bool closeToTray;
    QStringList expected;
  };
  const QList<Case> cases{
      {Settings::Server,
       Settings::Desktop,
       false,
       {QStringLiteral("moving your mouse"), QStringLiteral("keep this window open")}},
      {Settings::Client,
       Settings::Desktop,
       false,
       {QStringLiteral("controlling this computer remotely"), QStringLiteral("keep this window open")}},
      {Settings::Server,
       Settings::Service,
       false,
       {QStringLiteral("moving your mouse"), QStringLiteral("close this window")}},
      {Settings::Server,
       Settings::Desktop,
       true,
       {QStringLiteral("moving your mouse"), QStringLiteral("close this window")}},
  };

  const auto restore = qScopeGuard([] { setConnectedMode(Settings::Server, Settings::Desktop, false); });

  for (const auto &item : cases) {
    setConnectedMode(item.coreMode, item.processMode, item.closeToTray);
    PageHost host;
    QWidget home;
    makeHost(host, &home);
    messages::showFirstConnectedMessage(&host);
    QTRY_VERIFY(host.hasEditor());
    const auto text = pageText(host);
    for (const auto &expected : item.expected)
      QVERIFY2(text.contains(expected), qPrintable(text));
    QVERIFY(closeFirstPage(host));
  }
}

void MessagesTests::newClientPrompt()
{
  const auto restore = qScopeGuard([] {
    Settings::setValue(Settings::Security::TlsEnabled, false);
    Settings::setValue(Settings::Security::CheckPeers, false);
  });

  Settings::setValue(Settings::Security::TlsEnabled, true);
  Settings::setValue(Settings::Security::CheckPeers, true);
  bool accepted = false;
  QVERIFY(runModal(
      [&] { accepted = messages::showNewClientPrompt(nullptr, QStringLiteral("Trusted-Peer")); },
      standardButton(QMessageBox::Ok)
  ));
  QVERIFY(accepted);

  Settings::setValue(Settings::Security::TlsEnabled, false);
  QVERIFY(runModal(
      [&] { accepted = messages::showNewClientPrompt(nullptr, QStringLiteral("New-Peer")); },
      roleButton(QMessageBox::AcceptRole)
  ));
  QVERIFY(accepted);

  QVERIFY(runModal(
      [&] { accepted = messages::showNewClientPrompt(nullptr, QStringLiteral("Ignored-Peer")); },
      roleButton(QMessageBox::RejectRole)
  ));
  QVERIFY(!accepted);
}

void MessagesTests::clearSettingsPrompt()
{
  bool confirmed = false;
  QVERIFY(runModal([&] { confirmed = messages::showClearSettings(nullptr); }, standardButton(QMessageBox::Yes)));
  QVERIFY(confirmed);
  QVERIFY(runModal([&] { confirmed = messages::showClearSettings(nullptr); }, standardButton(QMessageBox::No)));
  QVERIFY(!confirmed);
}

void MessagesTests::daemonOfflineChoices()
{
  const auto restore = qScopeGuard([] { Settings::setValue(Settings::Core::ProcessMode, int(Settings::Desktop)); });

  bool retry = false;
  Settings::setValue(Settings::Core::ProcessMode, int(Settings::Service));
  QVERIFY(runModal([&] { retry = messages::showDaemonOffline(nullptr); }, roleButton(QMessageBox::AcceptRole)));
  QVERIFY(retry);
  QCOMPARE(Settings::value(Settings::Core::ProcessMode).toInt(), int(Settings::Service));

  QVERIFY(runModal([&] { retry = messages::showDaemonOffline(nullptr); }, roleButton(QMessageBox::RejectRole)));
  QVERIFY(!retry);
  QCOMPARE(Settings::value(Settings::Core::ProcessMode).toInt(), int(Settings::Service));

  Settings::setValue(Settings::Core::ProcessMode, int(Settings::Service));
  QVERIFY(runModal([&] { retry = messages::showDaemonOffline(nullptr); }, roleButton(QMessageBox::NoRole)));
  QVERIFY(!retry);
  QCOMPARE(Settings::value(Settings::Core::ProcessMode).toInt(), int(Settings::Desktop));
}

int main(int argc, char **argv)
{
  QTemporaryDir directory;
  if (!directory.isValid())
    return 1;
  const auto root = QFileInfo(directory.path()).canonicalFilePath();
  QString contextError;
  if (!synergy::runtime::configureIsolatedRuntime(
          {root, QStringLiteral("ts-messages-") + QUuid::createUuid().toString(QUuid::WithoutBraces)}, &contextError
      ))
    return 2;
  qputenv("XDG_CONFIG_HOME", root.toUtf8());
  qputenv("XDG_STATE_HOME", root.toUtf8());
  QApplication application(argc, argv);
  Settings::setSettingsFile(root + QStringLiteral("/user/test.conf"));
  Settings::setStateFile(root + QStringLiteral("/state/app.state"));
  MessagesTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "MessagesTests.moc"
