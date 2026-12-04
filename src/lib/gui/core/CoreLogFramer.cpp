/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig Synergy Contributors
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreLogFramer.h"

#include <utility>

namespace synergy::gui {

namespace {
constexpr char kUtf8Bom[] = {'\xEF', '\xBB', '\xBF'};
}

CoreLogFramer::CoreLogFramer(const qsizetype recordLimit) : m_recordLimit(recordLimit)
{
}

bool CoreLogFramer::append(const QByteArrayView bytes, const RecordHandler &onRecord, const OverflowHandler &onOverflow)
{
  bool reportedOverflow = false;
  for (const auto value : bytes) {
    const auto byte = static_cast<char>(value);

    if (m_discardingRecord) {
      if (m_pendingCarriageReturn) {
        m_pendingCarriageReturn = false;
        if (byte == '\n') {
          m_discardingRecord = false;
          m_streamStart = false;
        }
        continue;
      }
      if (byte == '\r') {
        m_pendingCarriageReturn = true;
        continue;
      }
      if (byte == '\n') {
        m_discardingRecord = false;
        m_streamStart = false;
      }
      continue;
    }

    if (m_pendingCarriageReturn) {
      m_pendingCarriageReturn = false;
      closeRecord(onRecord);
      if (byte == '\n') {
        continue;
      }
    }

    if (byte == '\r') {
      m_pendingCarriageReturn = true;
      continue;
    }
    if (byte == '\n') {
      closeRecord(onRecord);
      continue;
    }

    if (m_pending.size() == m_recordLimit) {
      m_overflowed = true;
      m_discardingRecord = true;
      m_pending.clear();
      m_pending.squeeze();
      m_pendingCarriageReturn = false;
      onOverflow(m_recordLimit);
      reportedOverflow = true;
      if (byte == '\r') {
        m_pendingCarriageReturn = true;
      } else if (byte == '\n') {
        m_discardingRecord = false;
        m_streamStart = false;
      }
      continue;
    }
    m_pending.append(byte);
  }
  return !reportedOverflow;
}

void CoreLogFramer::finish(const RecordHandler &onRecord, const OverflowHandler &onOverflow)
{
  (void)onOverflow;
  if (m_discardingRecord) {
    m_discardingRecord = false;
    m_pendingCarriageReturn = false;
    m_streamStart = false;
    return;
  }

  if (m_pendingCarriageReturn) {
    m_pendingCarriageReturn = false;
    closeRecord(onRecord);
  }
  closeRecord(onRecord);
}

void CoreLogFramer::reset()
{
  m_pending.clear();
  m_pending.squeeze();
  m_streamStart = true;
  m_pendingCarriageReturn = false;
  m_discardingRecord = false;
  m_overflowed = false;
}

bool CoreLogFramer::isOverflowed() const
{
  return m_overflowed;
}

void CoreLogFramer::closeRecord(const RecordHandler &onRecord)
{
  const auto atStreamStart = std::exchange(m_streamStart, false);
  if (m_pending.isEmpty()) {
    return;
  }

  const auto hasLeadingBom = m_pending.startsWith(QByteArrayView(kUtf8Bom, sizeof(kUtf8Bom)));
  if (hasLeadingBom) {
    m_pending.remove(0, sizeof(kUtf8Bom));
  }
  if (m_pending.isEmpty()) {
    if (hasLeadingBom && !atStreamStart) {
      onRecord(QString(QChar::ByteOrderMark));
    }
    return;
  }

  const auto record = hasLeadingBom && !atStreamStart ? QString(QChar::ByteOrderMark) + QString::fromUtf8(m_pending)
                                                      : QString::fromUtf8(m_pending);
  m_pending.clear();
  onRecord(record);
}

} // namespace synergy::gui
