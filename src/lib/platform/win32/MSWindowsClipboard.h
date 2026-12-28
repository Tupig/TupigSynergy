/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Synergy Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Symless Ltd.
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "IClipboard.h"

#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

class IMSWindowsClipboardConverter;
class IMSWindowsClipboardFacade;

//! Windows 剪贴板实现。
class MSWindowsClipboard : public IClipboard
{
public:
  MSWindowsClipboard(HWND window);
  MSWindowsClipboard(HWND window, IMSWindowsClipboardFacade &facade);
  ~MSWindowsClipboard() override;

  //! 清空剪贴板且不取得所有权。
  /*!
  取得剪贴板所有权并清空其中的数据。
  必须在 open() 成功之后、close() 之前调用。
  无法取得剪贴板所有权时返回 false，此时不应清空剪贴板。
  与 empty() 不同，这样清空后 isOwnedBySynergy() 会返回 false。
  这适用于 Synergy 要把数据放进剪贴板，却让自己认为数据来自其他应用的情况。
  使用 empty() 时，Synergy 认为数据来自服务器，不需要发回；
  emptyUnowned() 则让 Synergy 把数据发送给服务器。
  */
  bool emptyUnowned();

  //! 判断剪贴板是否被 Synergy 占用。
  static bool isOwnedBySynergy();

  // 重写 IClipboard 接口。
  bool empty() override;
  void add(Format, const std::string &data) override;
  bool open(Time) const override;
  void close() const override;
  Time getTime() const override;
  bool has(Format) const override;
  std::string get(Format) const override;

  void setFacade(IMSWindowsClipboardFacade &facade);

private:
  void clearConverters();

  UINT convertFormatToWin32(Format) const;
  HANDLE convertTextToWin32(const std::string &data) const;
  std::string convertTextFromWin32(HANDLE) const;

  static UINT getOwnershipFormat();

private:
  using ConverterList = std::vector<IMSWindowsClipboardConverter *>;

  HWND m_window;
  mutable Time m_time;
  ConverterList m_converters;
  static UINT s_ownershipFormat;
  IMSWindowsClipboardFacade *m_facade;
  bool m_deleteFacade;
};

//! 剪贴板格式转换器接口。
/*!
这个接口定义所有 win32 剪贴板格式转换器共用的方法。
*/
class IMSWindowsClipboardConverter
{
public:
  virtual ~IMSWindowsClipboardConverter() = default;
  // 访问方法。

  // 返回此对象转换所用的剪贴板格式。
  virtual IClipboard::Format getFormat() const = 0;

  // 返回代表此对象转换所用 win32 剪贴板格式的原子值。
  virtual UINT getWin32Format() const = 0;

  // 将 IClipboard 格式转换为 win32 剪贴板格式。
  // 输入数据必须使用 getFormat() 返回的 IClipboard 格式。
  // 返回数据使用 getWin32Format() 返回的 win32 剪贴板格式，
  // 由 GlobalAlloc() 分配。
  virtual HANDLE fromIClipboard(const std::string &) const = 0;

  // 将 win32 剪贴板格式转换为 IClipboard 格式
  // （即 fromIClipboard() 的反向转换）。
  virtual std::string toIClipboard(HANDLE data) const = 0;
};
