/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "MSWindowsClipboard.h"

#include "MSWindowsClipboardBitmapConverter.h"
#include "MSWindowsClipboardFacade.h"
#include "MSWindowsClipboardHTMLConverter.h"
#include "MSWindowsClipboardUTF16Converter.h"
#include "base/Log.h"
#include "common/Constants.h"

//
// MSWindowsClipboard
//

UINT MSWindowsClipboard::s_ownershipFormat = 0;

MSWindowsClipboard::MSWindowsClipboard(HWND window)
    : m_window(window),
      m_time(0),
      m_facade(new MSWindowsClipboardFacade()),
      m_deleteFacade(true)
{
  // 添加转换器，把最优先的放前面。
  m_converters.push_back(new MSWindowsClipboardUTF16Converter);
  m_converters.push_back(new MSWindowsClipboardBitmapConverter);
  m_converters.push_back(new MSWindowsClipboardHTMLConverter);
}

MSWindowsClipboard::MSWindowsClipboard(HWND window, IMSWindowsClipboardFacade &facade) : MSWindowsClipboard(window)
{
  delete m_facade;
  m_facade = &facade;
  m_deleteFacade = false;
}

MSWindowsClipboard::~MSWindowsClipboard()
{
  clearConverters();

  // 注入的 facade 由调用方持有，只释放内部默认实例。
  if (m_deleteFacade)
    delete m_facade;
}

void MSWindowsClipboard::setFacade(IMSWindowsClipboardFacade &facade)
{
  // 多次使用这个入口时，删除注入的 facade 会释放调用方持有的对象。
  if (m_deleteFacade) {
    delete m_facade;
  }
  m_facade = &facade;
  m_deleteFacade = false;
}

bool MSWindowsClipboard::emptyUnowned()
{
  LOG_DEBUG("empty clipboard");

  // 清空剪贴板并取得所有权。
  if (!EmptyClipboard()) {
    // 集成测试无法触发这种情况，不过用户也从未报告过这个错误。
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "failed to grab clipboard"));
    return false;
  }

  return true;
}

bool MSWindowsClipboard::empty()
{
  if (!emptyUnowned()) {
    return false;
  }

  // 将剪贴板标记为由 Synergy 持有。
  HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 1);
  if (nullptr == SetClipboardData(getOwnershipFormat(), data)) {
    LOG_WARN(QT_TRANSLATE_NOOP("EngineLogMessages", "failed to set clipboard data"));
    GlobalFree(data);
    return false;
  }

  return true;
}

void MSWindowsClipboard::add(Format format, const std::string &data)
{
  // 没有数据时提前退出，避免错误地报告剪贴板数据转换失败。
  if (data.empty()) {
    LOG_DEBUG("not adding 0 bytes to clipboard format: %d", format);
    return;
  }
  bool isSucceeded = false;
  // 将数据转换成 win32 格式。
  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    IMSWindowsClipboardConverter *converter = *index;

    // 跳过其他格式的转换器。
    if (converter->getFormat() == format) {
      HANDLE win32Data = converter->fromIClipboard(data);
      if (win32Data != nullptr) {
        LOG_DEBUG("add %d bytes to clipboard format: %d", data.size(), format);
        m_facade->write(win32Data, converter->getWin32Format());
        isSucceeded = true;
        break;
      } else {
        LOG_DEBUG("failed to convert clipboard data to platform format");
      }
    }
  }

  if (!isSucceeded) {
    LOG_DEBUG("missed clipboard data convert for format: %d", format);
  }
}

bool MSWindowsClipboard::open(Time time) const
{
  LOG_DEBUG("open clipboard");

  // Windows 上的剪贴板是全局互斥锁，第一次不一定能锁住，
  // 所以放弃之前多试几次。重试方式参考 Chromium 的 ScopedClipboard::Acquire()。
  static const int kMaxRetries = 5;
  static const int kRetryDelayMs = 5;

  for (int i = 0; i < kMaxRetries; ++i) {
    if (OpenClipboard(m_window)) {
      m_time = time;
      return true;
    }

    if (i < kMaxRetries - 1) {
      LOG_DEBUG("failed to open clipboard (attempt %d/%d, error=%d), retrying", i + 1, kMaxRetries, GetLastError());
      Sleep(kRetryDelayMs);
    }
  }

  LOG_WARN("failed to open clipboard after %d attempts: %d", kMaxRetries, GetLastError());
  return false;
}

void MSWindowsClipboard::close() const
{
  LOG_DEBUG("close clipboard");
  CloseClipboard();
}

IClipboard::Time MSWindowsClipboard::getTime() const
{
  return m_time;
}

bool MSWindowsClipboard::has(Format format) const
{
  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    IMSWindowsClipboardConverter *converter = *index;
    if (converter->getFormat() == format) {
      if (IsClipboardFormatAvailable(converter->getWin32Format())) {
        return true;
      }
    }
  }
  return false;
}

std::string MSWindowsClipboard::get(Format format) const
{
  // 为第一个能处理的剪贴板格式找到转换器。
  IMSWindowsClipboardConverter *converter = nullptr;
  for (ConverterList::const_iterator index = m_converters.begin(); index != m_converters.end(); ++index) {

    converter = *index;
    if (converter->getFormat() == format) {
      break;
    }
    converter = nullptr;
  }

  // 没有转换器就说明没有认识的格式。
  if (converter == nullptr) {
    LOG_WARN("no converter for format %d", format);
    return std::string();
  }

  // 获取剪贴板数据的句柄。
  HANDLE win32Data = GetClipboardData(converter->getWin32Format());
  if (win32Data == nullptr) {
    // 注意：集成测试无法触发这种情况；只有选中的转换器返回无效格式时才会发生，
    // 而公开函数无法造成这种情况。
    return std::string();
  }

  // 转换。
  return converter->toIClipboard(win32Data);
}

void MSWindowsClipboard::clearConverters()
{
  for (ConverterList::iterator index = m_converters.begin(); index != m_converters.end(); ++index) {
    delete *index;
  }
  m_converters.clear();
}

bool MSWindowsClipboard::isOwnedBySynergy()
{
  // 尚未创建所有权格式时先创建。
  if (s_ownershipFormat == 0) {
    s_ownershipFormat = RegisterClipboardFormatW(kClipboardOwnershipFormatW);
  }
  return (IsClipboardFormatAvailable(getOwnershipFormat()) != 0);
}

UINT MSWindowsClipboard::getOwnershipFormat()
{
  // 尚未创建所有权格式时先创建。
  if (s_ownershipFormat == 0) {
    s_ownershipFormat = RegisterClipboardFormatW(kClipboardOwnershipFormatW);
  }

  // 返回格式。
  return s_ownershipFormat;
}
