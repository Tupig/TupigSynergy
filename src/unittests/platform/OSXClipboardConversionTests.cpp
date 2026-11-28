/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */
#include "OSXClipboardBMPConverter.h"
#include "OSXClipboardHTMLConverter.h"
#include "OSXClipboardTextConverter.h"
#include "OSXClipboardUTF16Converter.h"
#include "OSXClipboardUTF8Converter.h"
#include "base/Log.h"

#include <QTest>
#include <QtEndian>

class OSXClipboardConversionTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void formatConvert_UTF8();
  void textEncodingPreservesBytes_data();
  void textEncodingPreservesBytes();
  void htmlPreservesUnicodeAndNormalizesLinefeeds();
  void nativeTextAndUtf16RoundTrip();
  void wrapsDib_data();
  void wrapsDib();
  void rejectsWrongBmpEnvelope();

private:
  Log m_log;
};

void OSXClipboardConversionTests::formatConvert_UTF8()
{
  OSXClipboardUTF8Converter converter;
  QCOMPARE(IClipboard::Format::Text, converter.getFormat());
  QCOMPARE(converter.getOSXFormat(), CFSTR("public.utf8-plain-text"));
  QCOMPARE(converter.fromIClipboard("test data\n"), "test data\r");
  QCOMPARE(converter.toIClipboard("test data\r"), "test data\n");
}

namespace {
class EncodingConverter : public OSXClipboardTextConverter
{
public:
  using OSXClipboardTextConverter::convertString;
};
} // namespace

void OSXClipboardConversionTests::textEncodingPreservesBytes_data()
{
  QTest::addColumn<QByteArray>("input");
  QTest::addColumn<quint32>("encoding");
  QTest::addColumn<QByteArray>("expected");
  QTest::newRow("ascii") << QByteArray("plain") << quint32(kCFStringEncodingUTF8) << QByteArray("plain");
  QTest::newRow("unicode") << QByteArray::fromHex("c3a9e4b8ad") << quint32(kCFStringEncodingUTF16LE)
                           << QByteArray::fromHex("e9002d4e");
  QTest::newRow("empty") << QByteArray() << quint32(kCFStringEncodingUTF8) << QByteArray();
  QTest::newRow("invalid-utf8") << QByteArray::fromHex("ff") << quint32(kCFStringEncodingUTF8) << QByteArray();
}

void OSXClipboardConversionTests::textEncodingPreservesBytes()
{
  QFETCH(QByteArray, input);
  QFETCH(quint32, encoding);
  QFETCH(QByteArray, expected);
  const auto actual = EncodingConverter::convertString(input.toStdString(), kCFStringEncodingUTF8, encoding);
  QCOMPARE(QByteArray::fromStdString(actual), expected);
}

void OSXClipboardConversionTests::htmlPreservesUnicodeAndNormalizesLinefeeds()
{
  const OSXClipboardHTMLConverter converter;
  QCOMPARE(converter.getFormat(), IClipboard::Format::HTML);
  QVERIFY(CFEqual(converter.getOSXFormat(), CFSTR("public.html")));
  const std::string unicode = QByteArray::fromHex("c3a9e4b8ad").toStdString();
  const auto html = std::string("<p>") + unicode + "</p>";
  QCOMPARE(converter.fromIClipboard(html + "\n"), html + "\r");
  QCOMPARE(converter.toIClipboard(html + "\r\n"), html + "\n");
}

void OSXClipboardConversionTests::nativeTextAndUtf16RoundTrip()
{
  const OSXClipboardTextConverter text;
  const OSXClipboardUTF16Converter utf16;
  QCOMPARE(text.getFormat(), IClipboard::Format::Text);
  QVERIFY(CFEqual(text.getOSXFormat(), CFSTR("public.plain-text")));
  QCOMPARE(text.fromIClipboard("test\ntext"), std::string("test\rtext"));
  QCOMPARE(text.toIClipboard("test\r\ntext"), std::string("test\ntext"));
  QCOMPARE(utf16.getFormat(), IClipboard::Format::Text);
  QVERIFY(CFEqual(utf16.getOSXFormat(), CFSTR("public.utf16-plain-text")));
  const auto mixed = QByteArray::fromHex("c3a9e4b8ad0af09f9a80").toStdString();
  QCOMPARE(utf16.toIClipboard(utf16.fromIClipboard(mixed)), mixed);
}

void OSXClipboardConversionTests::wrapsDib_data()
{
  QTest::addColumn<quint32>("headerSize");
  QTest::addColumn<quint16>("depth");
  QTest::addColumn<quint32>("compression");
  QTest::addColumn<quint32>("declaredColors");
  QTest::addColumn<int>("metadataSize");
  QTest::newRow("uncompressed") << 40u << quint16(24) << 0u << 0u << 40;
  QTest::newRow("external-rgb-masks") << 40u << quint16(32) << 3u << 0u << 52;
  QTest::newRow("external-alpha-mask") << 40u << quint16(32) << 6u << 0u << 56;
  QTest::newRow("extended-header") << 124u << quint16(32) << 3u << 0u << 124;
  QTest::newRow("implicit-palette") << 40u << quint16(8) << 0u << 0u << 1064;
  QTest::newRow("explicit-palette") << 40u << quint16(8) << 0u << 2u << 48;
}

void OSXClipboardConversionTests::wrapsDib()
{
  QFETCH(quint32, headerSize);
  QFETCH(quint16, depth);
  QFETCH(quint32, compression);
  QFETCH(quint32, declaredColors);
  QFETCH(int, metadataSize);
  QByteArray metadata(metadataSize, '\0');
  qToLittleEndian(headerSize, metadata.data());
  qToLittleEndian(quint32(1), metadata.data() + 4);
  qToLittleEndian(quint32(1), metadata.data() + 8);
  qToLittleEndian(quint16(1), metadata.data() + 12);
  qToLittleEndian(depth, metadata.data() + 14);
  qToLittleEndian(compression, metadata.data() + 16);
  qToLittleEndian(declaredColors, metadata.data() + 32);
  if (compression != 0) {
    const auto maskOffset = 40;
    qToLittleEndian(quint32(0x00ff0000), metadata.data() + maskOffset);
    qToLittleEndian(quint32(0x0000ff00), metadata.data() + maskOffset + 4);
    qToLittleEndian(quint32(0x000000ff), metadata.data() + maskOffset + 8);
    if (compression == 6 || headerSize == 124) {
      qToLittleEndian(quint32(0xff000000), metadata.data() + maskOffset + 12);
    }
  }
  const auto dib = (metadata + QByteArray::fromHex("01020304")).toStdString();

  const OSXClipboardBMPConverter bitmap;
  QCOMPARE(bitmap.getFormat(), IClipboard::Format::Bitmap);
  QVERIFY(CFEqual(bitmap.getOSXFormat(), CFSTR("com.microsoft.bmp")));
  auto bmp = bitmap.fromIClipboard(dib);
  constexpr int fileHeaderSize = 14;
  QCOMPARE(bmp.size(), dib.size() + fileHeaderSize);
  QVERIFY(bmp.starts_with("BM"));
  QCOMPARE(qFromLittleEndian<quint32>(bmp.data() + 2), quint32(bmp.size()));
  const auto pixelOffset = quint32(fileHeaderSize + metadataSize);
  QCOMPARE(qFromLittleEndian<quint32>(bmp.data() + 10), pixelOffset);
  QCOMPARE(bitmap.toIClipboard(bmp), dib);

  // The internal format stores the pixels directly after the DIB metadata.
  bmp.insert(pixelOffset, 4, '\0');
  qToLittleEndian(quint32(bmp.size()), bmp.data() + 2);
  qToLittleEndian(pixelOffset + 4u, bmp.data() + 10);
  QCOMPARE(bitmap.toIClipboard(bmp), dib);
}

void OSXClipboardConversionTests::rejectsWrongBmpEnvelope()
{
  const OSXClipboardBMPConverter bitmap;
  QVERIFY(bitmap.fromIClipboard("abc").empty());
  QVERIFY(bitmap.toIClipboard("BM").empty());
  QVERIFY(bitmap.toIClipboard(std::string(16, 'x')).empty());
}

QTEST_APPLESS_MAIN(OSXClipboardConversionTests)
#include "OSXClipboardConversionTests.moc"
