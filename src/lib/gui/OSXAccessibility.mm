/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "OSXHelpers.h"

#include <ApplicationServices/ApplicationServices.h>
#include <Security/SecCertificate.h>
#include <Security/SecCode.h>

#include <algorithm>
#include <cstring>
#include <vector>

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
//! the buffer is sized from the string and the copy is done explicitly.
QString toQString(CFStringRef value)
{
  if (!value)
    return {};
  const auto length = CFStringGetLength(value);
  if (length <= 0)
    return {};
  const auto capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
  std::vector<char> buffer(static_cast<size_t>(capacity), '\0');
  if (!CFStringGetCString(value, buffer.data(), static_cast<CFIndex>(buffer.size()), kCFStringEncodingUTF8))
    return {};
  // The written bytes exclude the terminator. The length in UTF-16 units is
  // not the length in UTF-8 bytes, so the byte count is measured instead.
  const auto written = std::strlen(buffer.data());
  return written > 0 ? QString::fromUtf8(buffer.data(), static_cast<int>(written)) : QString();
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
  if (const auto *values = CFDictionaryGetValue(information, kSecCodeInfoTeamIdentifier)) {
    if (CFGetTypeID(values) == CFStringGetTypeID())
      team = toQString(static_cast<CFStringRef>(values));
  }

  // There is no authority string in the signing information; the certificates
  // are there as DER data. Their subject summary names the authority that
  // signed the app, which is what a user compares when a permission prompt
  // appears again.
  QString authority;
  if (const auto *values = CFDictionaryGetValue(information, kSecCodeInfoCertificates)) {
    if (CFGetTypeID(values) == CFArrayGetTypeID()) {
      // CFArrayRef is a pointer to a const type, so reading the array through
      // a const pointer needs no cast away.
      const auto certificates = const_cast<CFArrayRef>(static_cast<CFArrayRef>(values));
      if (CFArrayGetCount(certificates) > 0) {
        const auto first = CFArrayGetValueAtIndex(certificates, 0);
        if (first && CFGetTypeID(first) == CFDataGetTypeID()) {
          const auto bytes = static_cast<CFDataRef>(first);
          const auto size = CFDataGetLength(bytes);
          if (size > 0) {
            std::vector<uint8_t> der(static_cast<size_t>(size));
            CFDataGetBytes(bytes, CFRangeMake(0, size), der.data());
            if (const auto *data = CFDataCreate(nullptr, der.data(), size, nullptr)) {
              if (const auto *certificate = SecCertificateCreateWithData(nullptr, data)) {
                if (const auto *summary = SecCertificateCopySubjectSummary(certificate)) {
                  authority = toQString(summary);
                  CFRelease(summary);
                }
                CFRelease(certificate);
              }
              CFRelease(data);
            }
          }
        }
      }
    }
  }
  CFRelease(information);

  if (team.isEmpty() && authority.isEmpty())
    return {};
  return QStringLiteral("team=%1 authority=%2").arg(team, authority);
}
