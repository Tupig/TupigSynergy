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
  if (const auto *values = static_cast<CFDictionaryRef>(
          CFDictionaryGetValue(information, kSecCodeInfoTeamIdentifier))) {
    if (CFGetTypeID(values) == CFStringGetTypeID()) {
      const auto text = CFStringGetCStringPtr(static_cast<CFStringRef>(values), kCFStringEncodingUTF8);
      if (text)
        team = QString::fromUtf8(text);
    }
  }
  // The signing authority is read defensively: the key holds either a string
  // or an array of strings depending on the framework version, and only the
  // first entry matters here.
  if (const auto *values = static_cast<CFDictionaryRef>(
          CFDictionaryGetValue(information, kSecCodeInfoAuthority))) {
    const auto type = CFGetTypeID(values);
    if (type == CFStringGetTypeID()) {
      const auto text = CFStringGetCStringPtr(static_cast<CFStringRef>(values), kCFStringEncodingUTF8);
      if (text)
        authority = QString::fromUtf8(text);
    } else if (type == CFArrayGetTypeID() && CFArrayGetCount(values) > 0) {
      const auto first = CFArrayGetValueAtIndex(values, 0);
      if (first && CFGetTypeID(first) == CFStringGetTypeID()) {
        const auto text = CFStringGetCStringPtr(static_cast<CFStringRef>(first), kCFStringEncodingUTF8);
        if (text)
          authority = QString::fromUtf8(text);
      }
    }
  }
  CFRelease(information);

  if (team.isEmpty() && authority.isEmpty())
    return {};
  return QStringLiteral("team=%1 authority=%2").arg(team, authority);
}
