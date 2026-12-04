/*
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QString>

#include <array>
#include <string>

namespace synergy::platform {

//! Installation root whose bin directory contains the MSI layout marker.
QString windowsInstallRoot();

//! Create or open the current account's private child of an installed data directory.
QString windowsAccountDirectory(const QString &parentDirectory);

//! A plain single-link service input under a non-reparse parent.
bool windowsServiceInputIsRegularFile(const QString &path);
bool windowsIsPlainDirectory(const QString &path);

//! Keep a service input and its two parent directories stable while it is read.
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
