/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXClipboard.h"
#include "base/Log.h"

#include <QScopeGuard>
#include <QTest>
#include <QUuid>
#include <QtEndian>

namespace {
static_assert(!std::is_copy_constructible_v<OSXClipboard>);

OSXClipboard::OwnedPasteboard openPrivatePasteboard(CFStringRef name)
{
  if (name == nullptr || CFEqual(name, kPasteboardClipboard) || CFEqual(name, kPasteboardFind))
    return {nullptr, CFRelease};

  PasteboardRef raw = nullptr;
  const auto created = PasteboardCreate(name, &raw);
  OSXClipboard::OwnedPasteboard board(raw, CFRelease);
  if (created != noErr || !board)
    return {nullptr, CFRelease};

  CFStringRef actualName = nullptr;
  const auto copied = PasteboardCopyName(board.get(), &actualName);
  const std::unique_ptr<std::remove_pointer_t<CFStringRef>, decltype(&CFRelease)> actual(actualName, CFRelease);
  if (copied != noErr || !actual || !CFEqual(actual.get(), name))
    return {nullptr, CFRelease};

  return board;
}

std::string onePixelBitmap()
{
  QByteArray bytes(44, '\0');
  qToLittleEndian(quint32(40), bytes.data());
  qToLittleEndian(quint32(1), bytes.data() + 4);
  qToLittleEndian(quint32(1), bytes.data() + 8);
  qToLittleEndian(quint16(1), bytes.data() + 12);
  qToLittleEndian(quint16(24), bytes.data() + 14);
  return bytes.toStdString();
}
} // namespace

class OSXPrivateClipboardTests : public QObject
{
  Q_OBJECT

private Q_SLOTS:
  void roundTripsNamedResource()
  {
    using enum IClipboard::Format;
    const auto id = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    const std::unique_ptr<std::remove_pointer_t<CFStringRef>, decltype(&CFRelease)> name(
        CFStringCreateWithFormat(nullptr, nullptr, CFSTR("com.tupig.synergy.tests.%s"), id.constData()), CFRelease
    );
    QVERIFY(name);
    auto writerBoard = openPrivatePasteboard(name.get());
    auto readerBoard = openPrivatePasteboard(name.get());
    QVERIFY(writerBoard && readerBoard);
    OSXClipboard writer(std::move(writerBoard)), reader(std::move(readerBoard));
    const auto clear = qScopeGuard([&] { writer.empty(); });

    QVERIFY(writer.open(42));
    QCOMPARE(writer.getTime(), IClipboard::Time(42));
    QVERIFY(writer.empty());
    QVERIFY(!writer.has(Text));
    QVERIFY(writer.get(Text).empty());
    reader.synchronize();

    // Complete a write transaction before observing the change from a second reference.
    QVERIFY(writer.empty());
    const std::string text = "Private UTF-8: \xE4\xB8\xAD\nsecond line";
    const std::string html = "<b>Private test</b>\n";
    const auto bitmap = onePixelBitmap();
    writer.add(Text, text);
    QVERIFY(!writer.has(HTML));
    QVERIFY(writer.get(HTML).empty());
    writer.add(HTML, html);
    writer.add(Bitmap, bitmap);
    QVERIFY2(QTest::qWaitFor([&] { return reader.synchronize(); }, 2000), "The private peer did not observe the write");
    QVERIFY(!reader.synchronize());
    QVERIFY(reader.open(101));
    QCOMPARE(reader.getTime(), IClipboard::Time(101));
    QVERIFY(reader.has(Text));
    QCOMPARE(reader.get(Text), text);
    QVERIFY(reader.has(HTML));
    QCOMPARE(reader.get(HTML), html);
    QVERIFY(reader.has(Bitmap));
    QCOMPARE(reader.get(Bitmap), bitmap);
    reader.close();

    QVERIFY(writer.empty());
    QVERIFY(!writer.has(Bitmap));
    QVERIFY(writer.get(Bitmap).empty());
    writer.close();
  }

  void missingReferenceStaysDisabled()
  {
    using enum IClipboard::Format;
    OSXClipboard clipboard(OSXClipboard::OwnedPasteboard(nullptr, CFRelease));
    QVERIFY(!clipboard.open(1));
    QCOMPARE(clipboard.getTime(), IClipboard::Time(0));
    QVERIFY(!clipboard.empty());
    QVERIFY(!clipboard.synchronize());
    clipboard.add(Text, "unused fixture");
    QVERIFY(!clipboard.has(Text));
    QVERIFY(clipboard.get(Text).empty());
    clipboard.close();
  }

private:
  Log m_log;
};

QTEST_GUILESS_MAIN(OSXPrivateClipboardTests)
#include "OSXPrivateClipboardTests.moc"
