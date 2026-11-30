/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "base/Log.h"

#include <QTest>

class UnicodeTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void initTestCase();
  void UTF16ToUTF8();
  void utf8Validity_data();
  void utf8Validity();
  void utf8RoundTrips_data();
  void utf8RoundTrips();
  void utf16BomAndEndian_data();
  void utf16BomAndEndian();
  void ucs2RoundTrips_data();
  void ucs2RoundTrips();
  void ucs2BomAndReplacement();
  void malformedUtf16_data();
  void malformedUtf16();

private:
  Log m_log;
};
