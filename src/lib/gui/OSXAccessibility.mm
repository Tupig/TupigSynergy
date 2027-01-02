/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXHelpers.h"

#include <ApplicationServices/ApplicationServices.h>
#include <Security/SecCode.h>

bool checkOSXAccessibilityPermission(bool prompt)
{
  if (!prompt)
    return AXIsProcessTrusted();

  const void *keys[] = {kAXTrustedCheckOptionPrompt};
  const void *values[] = {kCFBooleanTrue};
  const auto options = CFDictionaryCreate(nullptr, keys, values, 1, nullptr, nullptr);
  const bool trusted = AXIsProcessTrustedWithOptions(options);
  CFRelease(options);
  return trusted;
}

namespace {

//! 把 CFString 读成 QString。
//!
//! CFStringGetCStringPtr truncates at an embedded NUL and can return null, so
//! the length-carrying call is used instead.
QString toQString(CFStringRef value)
{
  if (!value)
    return {};
  char buffer[512] = {};
  CFIndex length = 0;
  if (!CFStringGetCString(value, buffer, sizeof(buffer), kCFStringEncodingUTF8, &length))
    return {};
  return QString::fromUtf8(buffer, static_cast<int>(length));
}

} // namespace

QString osxSigningIdentity()
{
  // The permission database matches on the code signature, so read the identity
  // the same way the system does: from the running binary's signing
  // information. A static copy of the app would answer for the disk image
  // rather than for what is running.
  SecCodeRef code = nullptr;
  if (SecCodeCopySelf(kSecCSDefaultFlags, &code) != errSecSuccess || code == nullptr)
    return {};

  CFDictionaryRef information = nullptr;
  const auto status = SecCodeCopySigningInformation(code, kSecCSSigningInformation, &information);
  CFRelease(code);
  if (status != errSecSuccess || information == nullptr) {
    if (information)
      CFRelease(information);
    return {};
  }

  QString team;
  QString authority;
  // CFDictionaryGetValue returns a const pointer, so the values are inspected
  // through their type id rather than cast back to a typed reference.
  if (const auto *values = CFDictionaryGetValue(information, kSecCodeInfoTeamIdentifier)) {
    if (CFGetTypeID(values) == CFStringGetTypeID())
      team = toQString(static_cast<CFStringRef>(values));
  }
  // The signing authority is read defensively: the key holds either a string
  // or an array of strings depending on the framework version, and only the
  // first entry matters here.
  if (const auto *values = CFDictionaryGetValue(information, kSecCodeInfoAuthority)) {
    const auto type = CFGetTypeID(values);
    if (type == CFStringGetTypeID()) {
      authority = toQString(static_cast<CFStringRef>(values));
    } else if (type == CFArrayGetTypeID() && CFArrayGetCount(values) > 0) {
      const auto first = CFArrayGetValueAtIndex(values, 0);
      if (first && CFGetTypeID(first) == CFStringGetTypeID())
        authority = toQString(static_cast<CFStringRef>(first));
    }
  }
  CFRelease(information);

  if (team.isEmpty() && authority.isEmpty())
    return {};
  return QStringLiteral("team=%1 authority=%2").arg(team, authority);
}
