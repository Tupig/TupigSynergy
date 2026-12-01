/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Synergy Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsClipboardConversionTests.h"

#include "IMSWindowsClipboardFacade.h"
#include "MSWindowsClipboard.h"
#include "MSWindowsClipboardBitmapConverter.h"
#include "base/FinalAction.h"

#include <array>
#include <cstring>

namespace {

//! Captures what \c MSWindowsClipboard::add() hands to the clipboard facade.
/*!
Owning and freeing the converted HGLOBAL mirrors the real facade, where
\c SetClipboardData() takes ownership of the handle.
*/
class MockClipboardFacade : public IMSWindowsClipboardFacade
{
public:
  void write(HANDLE win32Data, UINT win32Format) override
  {
    ++m_writeCount;
    m_lastFormat = win32Format;
    m_lastBytes.clear();

    if (win32Data != nullptr) {
      const void *locked = GlobalLock(win32Data);
      if (locked != nullptr) {
        m_lastBytes = QByteArray(static_cast<const char *>(locked), static_cast<int>(GlobalSize(win32Data)));
        GlobalUnlock(win32Data);
      }
      GlobalFree(win32Data);
    }
  }

  int writeCount() const
  {
    return m_writeCount;
  }
  UINT lastFormat() const
  {
    return m_lastFormat;
  }
  const QByteArray &lastBytes() const
  {
    return m_lastBytes;
  }

private:
  int m_writeCount = 0;
  UINT m_lastFormat = 0;
  QByteArray m_lastBytes;
};

//! Text data produced by \c MSWindowsClipboardUTF16Converter is NUL-terminated UTF-16.
QString utf16TextOf(const QByteArray &bytes)
{
  return QString::fromUtf16(reinterpret_cast<const char16_t *>(bytes.constData()), (bytes.size() / 2) - 1);
}

} // namespace

void MSWindowsClipboardConversionTests::initTestCase()
{
  m_log.setFilter(LogLevel::Level::Verbose);
}

void MSWindowsClipboardConversionTests::addText_invokesInjectedFacadeWithUtf16Data()
{
  MockClipboardFacade facade;
  MSWindowsClipboard clipboard(nullptr, facade);

  clipboard.add(IClipboard::Format::Text, "plain text");

  QCOMPARE(facade.writeCount(), 1);
  QCOMPARE(facade.lastFormat(), static_cast<UINT>(CF_UNICODETEXT));
  QCOMPARE(utf16TextOf(facade.lastBytes()), QStringLiteral("plain text"));
}

void MSWindowsClipboardConversionTests::addText_convertsNonAsciiCharacters()
{
  MockClipboardFacade facade;
  MSWindowsClipboard clipboard(nullptr, facade);

  // UTF-8 bytes for U+4E2D U+6587, kept as escapes so the source stays ASCII.
  clipboard.add(IClipboard::Format::Text, "\xE4\xB8\xAD\xE6\x96\x87");

  QCOMPARE(facade.writeCount(), 1);
  QCOMPARE(utf16TextOf(facade.lastBytes()), QString::fromUtf8("\xE4\xB8\xAD\xE6\x96\x87"));
}

void MSWindowsClipboardConversionTests::addHtml_writesRegisteredHtmlFormat()
{
  MockClipboardFacade facade;
  MSWindowsClipboard clipboard(nullptr, facade);

  clipboard.add(IClipboard::Format::HTML, "<b>bold</b>");

  QCOMPARE(facade.writeCount(), 1);
  QCOMPARE(facade.lastFormat(), static_cast<UINT>(RegisterClipboardFormat(L"HTML Format")));
  QVERIFY(facade.lastBytes().contains("<b>bold</b>"));
}

void MSWindowsClipboardConversionTests::addEmptyText_doesNotInvokeFacade()
{
  MockClipboardFacade facade;
  MSWindowsClipboard clipboard(nullptr, facade);

  clipboard.add(IClipboard::Format::Text, "");

  QCOMPARE(facade.writeCount(), 0);
}

void MSWindowsClipboardConversionTests::setFacade_twice_replacesWithoutDeletingPrevious()
{
  MockClipboardFacade first;
  MockClipboardFacade second;

  MSWindowsClipboard clipboard(nullptr);
  clipboard.setFacade(first);
  clipboard.add(IClipboard::Format::Text, "one");
  clipboard.setFacade(second);
  clipboard.add(IClipboard::Format::Text, "two");

  QCOMPARE(first.writeCount(), 1);
  QCOMPARE(utf16TextOf(first.lastBytes()), QStringLiteral("one"));
  QCOMPARE(second.writeCount(), 1);
  QCOMPARE(utf16TextOf(second.lastBytes()), QStringLiteral("two"));
}

void MSWindowsClipboardConversionTests::bitmapRgbRoundTrip_data()
{
  QTest::addColumn<int>("depth");
  QTest::newRow("rgb24") << 24;
  QTest::newRow("rgb32") << 32;
}

void MSWindowsClipboardConversionTests::bitmapRgbRoundTrip()
{
  QFETCH(int, depth);
  MSWindowsClipboardBitmapConverter converter;
  QCOMPARE(converter.getFormat(), IClipboard::Format::Bitmap);
  QCOMPARE(converter.getWin32Format(), static_cast<UINT>(CF_DIB));

  BITMAPINFOHEADER header{};
  header.biSize = static_cast<DWORD>(sizeof(header));
  header.biWidth = 1;
  header.biHeight = 1;
  header.biPlanes = 1;
  header.biBitCount = static_cast<WORD>(depth);
  header.biCompression = BI_RGB;
  header.biSizeImage = 4;
  const std::array<unsigned char, 4> pixel{0, 0, 255, 0};
  std::string dib(reinterpret_cast<const char *>(&header), sizeof(header));
  dib.append(reinterpret_cast<const char *>(pixel.data()), pixel.size());

  const HANDLE memory = converter.fromIClipboard(dib);
  QVERIFY(memory != nullptr);
  const auto cleanup = synergy::finally([&] { GlobalFree(memory); });
  const auto actual = converter.toIClipboard(memory);
  QCOMPARE(actual.size(), GlobalSize(memory));
  QVERIFY(actual.starts_with(dib));
}

void MSWindowsClipboardConversionTests::bitmap16ToRgb32()
{
  MSWindowsClipboardBitmapConverter converter;
  BITMAPINFOHEADER header{};
  header.biSize = static_cast<DWORD>(sizeof(header));
  header.biWidth = 1;
  header.biHeight = 1;
  header.biPlanes = 1;
  header.biBitCount = 16;
  header.biCompression = BI_BITFIELDS;
  header.biSizeImage = 4;
  const std::array<DWORD, 3> masks{0xf800, 0x07e0, 0x001f};
  const std::array<unsigned char, 4> pixel{0, 0xf8, 0, 0};

  std::string dib(reinterpret_cast<const char *>(&header), sizeof(header));
  dib.append(reinterpret_cast<const char *>(masks.data()), sizeof(masks));
  dib.append(reinterpret_cast<const char *>(pixel.data()), pixel.size());
  const HANDLE memory = converter.fromIClipboard(dib);
  QVERIFY(memory != nullptr);
  const auto cleanup = synergy::finally([&] { GlobalFree(memory); });
  const auto actual = converter.toIClipboard(memory);

  QCOMPARE(actual.size(), sizeof(BITMAPINFOHEADER) + 4);
  BITMAPINFOHEADER converted{};
  std::memcpy(&converted, actual.data(), sizeof(converted));
  QCOMPARE(converted.biSize, static_cast<DWORD>(sizeof(converted)));
  QCOMPARE(converted.biWidth, 1L);
  QCOMPARE(converted.biHeight, 1L);
  QCOMPARE(converted.biPlanes, static_cast<WORD>(1));
  QCOMPARE(converted.biBitCount, static_cast<WORD>(32));
  QCOMPARE(converted.biCompression, static_cast<DWORD>(BI_RGB));
  QCOMPARE(static_cast<unsigned char>(actual[sizeof(converted)]), 0);
  QCOMPARE(static_cast<unsigned char>(actual[sizeof(converted) + 1]), 0);
  QCOMPARE(static_cast<unsigned char>(actual[sizeof(converted) + 2]), 255);
}

QTEST_MAIN(MSWindowsClipboardConversionTests)
