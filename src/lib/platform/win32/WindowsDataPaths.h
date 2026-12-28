/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QString>

#include <array>
#include <string>

namespace synergy::platform {

//! 带 MSI 布局标记的安装根目录（其 bin 子目录里有该标记）。
QString windowsInstallRoot();

//! 创建或打开当前账号在已安装数据目录下的私有子目录。
QString windowsAccountDirectory(const QString &parentDirectory);

//! 位于非重解析点父目录下的普通单链接服务输入文件。
bool windowsServiceInputIsRegularFile(const QString &path);
bool windowsIsPlainDirectory(const QString &path);

//! 读取期间保持服务输入文件及其两级父目录不被替换。
class WindowsServiceInputPin
{
public:
  explicit WindowsServiceInputPin(const QString &path);
  ~WindowsServiceInputPin();
  WindowsServiceInputPin(const WindowsServiceInputPin &) = delete;
  WindowsServiceInputPin &operator=(const WindowsServiceInputPin &) = delete;

  bool isValid() const;

private:
  std::array<void *, 3> m_handles{};
};

std::wstring windowsProcessSid();
std::wstring windowsConsoleUserSid();

} // namespace synergy::platform
