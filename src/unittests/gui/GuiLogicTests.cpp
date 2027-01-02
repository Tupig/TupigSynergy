/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "KeySequence.h"
#include "config/ScreenList.h"
#include "validators/ComputerNameValidator.h"
#include "validators/EmptyStringValidator.h"
#include "validators/IpAddressValidator.h"
#include "validators/SpacesValidator.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using synergy::gui::Screen;
using synergy::gui::ScreenList;

namespace {

//! gui 库里三个纯逻辑面的组合套件：输入验证器、按键序列、屏幕列表。
//!
//! 验证器守住用户输入的第一道门；IP 验证器的正则要确认「含 IP 才拒绝」
//! 不会被子串误匹配（999.1.1.1 的子串 99.1.1.1 是合法 IP 形状）。
//! 按键序列走 QSettings 往返；屏幕列表按 9 级方位优先级放置新屏幕。
class GuiLogicTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void initTestCase();
  void cleanupTestCase();

  // SpacesValidator
  void spacesValidatorRejectsSpaces();
  void spacesValidatorAcceptsPlainText();

  // ComputerNameValidator
  void computerNameValidatorAcceptsLegalNames();
  void computerNameValidatorRejectsIllegalNames();
  void computerNameValidatorLengthBoundary();

  // EmptyStringValidator
  void emptyStringValidatorBoundary();

  // IpAddressValidator
  void ipAddressValidatorRejectsIpAddresses();
  void ipAddressValidatorAcceptsHostnames();
  void ipAddressValidatorSubstringTrap();

  // KeySequence
  void keySequenceRoundTripThroughSettings();
  void keySequenceMouseButton();
  void keySequenceToString();

  // ScreenList
  void screenListPlacesScreenInNearestEmptySlot();
  void screenListPrefersLeftSlotFirst();
  void screenListFallsBackToFirstEmptyWhenPrioritySlotsTaken();
  void screenListFullGridDropsExtraScreen();

private:
  std::unique_ptr<QTemporaryDir> m_root;
};

void GuiLogicTests::initTestCase()
{
  m_root = std::make_unique<QTemporaryDir>();
  QVERIFY(m_root->isValid());
}

void GuiLogicTests::cleanupTestCase()
{
  m_root.reset();
}

void GuiLogicTests::spacesValidatorRejectsSpaces()
{
  const validators::SpacesValidator validator(QStringLiteral("message"));
  QVERIFY(!validator.validate(QStringLiteral("has space")));
  QVERIFY(!validator.validate(QStringLiteral(" ")));
  // tab 不是空格字符 QChar::Space，当前行为是接受；把行为钉死以防悄悄改变。
  QVERIFY(validator.validate(QStringLiteral("\ttab")));
}

void GuiLogicTests::spacesValidatorAcceptsPlainText()
{
  const validators::SpacesValidator validator(QStringLiteral("message"));
  QVERIFY(validator.validate(QStringLiteral("desktop-pc")));
  QVERIFY(validator.validate(QStringLiteral("")));
}

void GuiLogicTests::computerNameValidatorAcceptsLegalNames()
{
  const validators::ComputerNameValidator validator(QStringLiteral("message"));
  QVERIFY(validator.validate(QStringLiteral("abc._-123")));
  QVERIFY(validator.validate(QStringLiteral("Desktop-PC_1")));
  // 实测：\w 在此正则下不匹配 CJK，中文屏幕名会被拒绝（当前真实契约）。
  QVERIFY(!validator.validate(QStringLiteral("中文屏幕名")));
}

void GuiLogicTests::computerNameValidatorRejectsIllegalNames()
{
  const validators::ComputerNameValidator validator(QStringLiteral("message"));
  QVERIFY(!validator.validate(QStringLiteral("bad/name")));
  QVERIFY(!validator.validate(QStringLiteral("bad:name")));
  QVERIFY(!validator.validate(QStringLiteral("bad name")));
}

void GuiLogicTests::computerNameValidatorLengthBoundary()
{
  const validators::ComputerNameValidator validator(QStringLiteral("message"));
  const auto legal255 = QStringLiteral("a").repeated(255);
  const auto illegal256 = QStringLiteral("a").repeated(256);
  QVERIFY(validator.validate(legal255));
  QVERIFY(!validator.validate(illegal256));
}

void GuiLogicTests::emptyStringValidatorBoundary()
{
  const validators::EmptyStringValidator validator(QStringLiteral("message"));
  QVERIFY(!validator.validate(QStringLiteral("")));
  QVERIFY(validator.validate(QStringLiteral("x")));
}

void GuiLogicTests::ipAddressValidatorRejectsIpAddresses()
{
  const validators::IpAddressValidator validator(QStringLiteral("message"));
  QVERIFY(!validator.validate(QStringLiteral("192.168.1.1")));
  QVERIFY(!validator.validate(QStringLiteral("255.255.255.255")));
  QVERIFY(!validator.validate(QStringLiteral("0.0.0.0")));
  // 端口写法同样内嵌了 IP 形状，当前实现按「含 IP 即拒绝」处理。
  QVERIFY(!validator.validate(QStringLiteral("host:192.168.1.1")));
}

void GuiLogicTests::ipAddressValidatorAcceptsHostnames()
{
  const validators::IpAddressValidator validator(QStringLiteral("message"));
  QVERIFY(validator.validate(QStringLiteral("host1")));
  QVERIFY(validator.validate(QStringLiteral("desktop-pc")));
  QVERIFY(validator.validate(QStringLiteral("my.server.example")));
}

void GuiLogicTests::ipAddressValidatorSubstringTrap()
{
  // 999.1.1.1 的首八位组 999 不匹配任何 0-255 形状，实测接受。
  // abc99.1.1.1 同理：c9 之间没有词边界，正则无法在 99 处起始匹配。
  // 真正会拦的是词边界后接合法 IP：host-192.168.1.1（- 是非词字符）。
  const validators::IpAddressValidator validator(QStringLiteral("message"));
  QVERIFY(validator.validate(QStringLiteral("999.1.1.1")));
  QVERIFY(validator.validate(QStringLiteral("abc99.1.1.1")));
  QVERIFY(!validator.validate(QStringLiteral("host-192.168.1.1")));
}

void GuiLogicTests::keySequenceRoundTripThroughSettings()
{
  const auto settingsPath = m_root->filePath(QStringLiteral("keys.ini"));
  QSettings settings(settingsPath, QSettings::IniFormat);

  KeySequence original;
  QVERIFY(original.appendKey(Qt::CTRL | Qt::ALT, Qt::Key_S));
  QVERIFY(original.valid());

  original.saveSettings(settings);
  settings.sync();

  KeySequence loaded;
  loaded.loadSettings(settings);
  QCOMPARE(loaded, original);
  QCOMPARE(loaded.toString(), original.toString());
}

void GuiLogicTests::keySequenceMouseButton()
{
  KeySequence sequence;
  QVERIFY(sequence.appendMouseButton(1));
  QVERIFY(sequence.isMouseButton());
  QVERIFY(sequence.valid());

  // 序列化后仍是同一个按键序列。
  const auto settingsPath = m_root->filePath(QStringLiteral("mouse.ini"));
  QSettings settings(settingsPath, QSettings::IniFormat);
  sequence.saveSettings(settings);
  settings.sync();
  KeySequence loaded;
  loaded.loadSettings(settings);
  QCOMPARE(loaded, sequence);
  QVERIFY(loaded.isMouseButton());
}

void GuiLogicTests::keySequenceToString()
{
  KeySequence empty;
  QVERIFY(!empty.valid());

  KeySequence single;
  QVERIFY(single.appendKey(Qt::CTRL, Qt::Key_A));
  QVERIFY(single.valid());
  QVERIFY(!single.toString().isEmpty());
  QVERIFY(!single.isMouseButton());
}

namespace {

//! 造一个指定名字的屏幕；primary 为真时标记为服务器（isPrimary）。
Screen makeScreen(const QString &name, bool primary = false)
{
  Screen screen;
  screen.setName(name);
  if (primary) {
    screen.markAsPrimary();
  }
  return screen;
}

//! 用空屏（isNull）把列表填到 size 个槽，返回可放置的初始列表。
ScreenList makeGridWithServer(int width, int serverIndex, int size)
{
  ScreenList list(width);
  for (int index = 0; index < size; ++index) {
    list.append(makeScreen(index == serverIndex ? QStringLiteral("server") : QString()));
  }
  list[serverIndex] = makeScreen(QStringLiteral("server"), true);
  return list;
}

} // namespace

void GuiLogicTests::screenListPlacesScreenInNearestEmptySlot()
{
  // 5 列网格、服务器在 0 号位、列表 10 槽：右侧（1 号）与下侧（5 号）都是空位。
  const auto list = makeGridWithServer(5, 0, 10);
  QCOMPARE(list.size(), 10);
  QVERIFY(list.at(0).isPrimary());
  QVERIFY(list.at(1).isNull());

  ScreenList target = list;
  target.addScreenByPriority(makeScreen(QStringLiteral("client")));
  // 第一优先级是服务器左侧；服务器在 0 号位时左邻越界，落到右邻 1 号。
  QCOMPARE(target.at(1).name(), QStringLiteral("client"));
}

void GuiLogicTests::screenListPrefersLeftSlotFirst()
{
  // 服务器在 7 号位（第二行中间）：左邻 6 号与右邻 8 号都是空位，
  // 优先级 1 是左侧，新屏必须进 6 号。
  const auto list = makeGridWithServer(5, 7, 15);
  QVERIFY(list.at(6).isNull());
  QVERIFY(list.at(8).isNull());

  ScreenList target = list;
  target.addScreenByPriority(makeScreen(QStringLiteral("left-first")));
  QCOMPARE(target.at(6).name(), QStringLiteral("left-first"));
  QVERIFY(target.at(8).isNull());
}

void GuiLogicTests::screenListFallsBackToFirstEmptyWhenPrioritySlotsTaken()
{
  // 服务器在 5 号位（第二行行首）：左邻、左上、左下都越界（行首不绕行），
  // 有效邻位只有右6、上0、下10、右上1、右下11。把它们全部占满后，
  // addScreenByPriority 应回落到 addScreenToFirstEmpty，放进第一个空位 2 号。
  auto list = makeGridWithServer(5, 5, 20);
  const int neighbors[] = {6, 0, 10, 1, 11};
  for (const int index : neighbors) {
    QVERIFY(list.at(index).isNull());
    list[index] = makeScreen(QStringLiteral("block%1").arg(index));
  }

  list.addScreenByPriority(makeScreen(QStringLiteral("fallback")));
  QCOMPARE(list.at(2).name(), QStringLiteral("fallback"));
}

void GuiLogicTests::screenListFullGridDropsExtraScreen()
{
  // 列表无空槽时 addScreenToFirstEmpty 不扩容：新屏被静默丢弃。
  // 这是当前实现的真实契约，钉死以防将来在不知情时改变行为。
  ScreenList list(5);
  for (int index = 0; index < 5; ++index) {
    list.append(makeScreen(QStringLiteral("full%1").arg(index)));
  }
  list[0] = makeScreen(QStringLiteral("server"), true);
  QCOMPARE(list.size(), 5);

  list.addScreenByPriority(makeScreen(QStringLiteral("extra")));
  QCOMPARE(list.size(), 5);
  for (const auto &screen : list) {
    QVERIFY(screen.name() != QStringLiteral("extra"));
  }
}

} // namespace

QTEST_GUILESS_MAIN(GuiLogicTests)
#include "GuiLogicTests.moc"
