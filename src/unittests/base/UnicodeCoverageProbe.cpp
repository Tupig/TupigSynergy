/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Unicode.h"

#include <string>

#if !defined(_M_X64) && !defined(__x86_64__)
#error "The Windows coverage probe requires x64."
#endif

int main()
{
  bool errors = false;
  const std::string utf8 = "A\xC3\xA9";
  if (!Unicode::isUTF8(utf8))
    return 1;
  const auto utf16 = Unicode::UTF8ToUTF16(utf8, &errors);
  if (errors || utf16.empty())
    return 2;
  const auto roundTrip = Unicode::UTF16ToUTF8(utf16, &errors);
  if (errors || roundTrip != utf8)
    return 3;
  const auto ucs2 = Unicode::UTF8ToUCS2(utf8, &errors);
  if (errors || ucs2.empty())
    return 4;
  return Unicode::UCS2ToUTF8(ucs2, &errors) == utf8 && !errors ? 0 : 5;
}
