/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>

#include <functional>

namespace synergy::gui {

//! Incrementally frames one QProcess output channel into complete text records.
class CoreLogFramer
{
public:
  static constexpr qsizetype kDefaultRecordLimit = 512 * 1024;

  using RecordHandler = std::function<void(const QString &)>;
  using OverflowHandler = std::function<void(qsizetype)>;

  explicit CoreLogFramer(qsizetype recordLimit = kDefaultRecordLimit);

  //! Returns false when this call reports a bounded overflow. The stream stays
  //! readable; bytes after the oversized record are framed as later records.
  bool append(QByteArrayView bytes, const RecordHandler &onRecord, const OverflowHandler &onOverflow);

  //! Emits one observed unterminated tail, if any. Safe to call repeatedly.
  void finish(const RecordHandler &onRecord, const OverflowHandler &onOverflow);

  void reset();
  bool isOverflowed() const;

private:
  void closeRecord(const RecordHandler &onRecord);

  qsizetype m_recordLimit;
  QByteArray m_pending;
  bool m_streamStart = true;
  bool m_pendingCarriageReturn = false;
  bool m_discardingRecord = false;
  bool m_overflowed = false;
};

} // namespace synergy::gui
