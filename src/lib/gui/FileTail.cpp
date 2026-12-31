/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2025 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "FileTail.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace synergy::gui {

namespace {
constexpr int kDirectoryRefreshMs = 1000;
constexpr int kMaximumLineBytes = 512 * 1024;
constexpr qint64 kReadChunkBytes = 64 * 1024;
const QRegularExpression kSegmentPattern(QStringLiteral("^(\\d{14})(?:-(\\d{2}))?\\.log$"));
QString segmentKey(const QString &name)
{
  const auto match = kSegmentPattern.match(name);
  return match.hasMatch() ? match.captured(1) + QStringLiteral("-") +
                                (match.captured(2).isEmpty() ? QStringLiteral("00") : match.captured(2))
                          : QString();
}
QByteArray tailAnchor(QFile &file, qint64 position)
{
  constexpr qint64 kAnchorBytes = 128;
  const auto count = qMin(position, kAnchorBytes);
  return file.seek(position - count) ? file.read(count) : QByteArray{};
}
} // namespace

FileTail::FileTail(const QString &filePath, QObject *parent)
    : QObject(parent),
      m_watcher(new QFileSystemWatcher(this)),
      m_directoryRefresh(new QTimer(this))
{
  connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &FileTail::handlePathChanged);
  connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &FileTail::handlePathChanged);
  // Service log writes may be visible even when the native watcher misses a notification.
  connect(m_directoryRefresh, &QTimer::timeout, this, [this] { handlePathChanged(m_directoryPath); });
  if (QFileInfo(filePath).isDir())
    setWatchedDirectory(filePath);
  else
    setWatchedFile(filePath);
}

void FileTail::setWatchedFile(const QString &filePath)
{
  if (filePath.isEmpty()) {
    return;
  }
  const QFileInfo pathInfo(filePath);
  const auto absolutePath = pathInfo.absoluteFilePath();
  if (!m_directoryMode && m_filePath == absolutePath) {
    return;
  }

  if (m_watcher->files().contains(m_filePath)) {
    m_watcher->removePath(m_filePath);
  }
  if (m_watcher->directories().contains(m_directoryPath)) {
    m_watcher->removePath(m_directoryPath);
  }
  m_directoryRefresh->stop();
  m_filePath = absolutePath;
  m_directoryMode = false;
  m_currentSegment.clear();
  m_directoryPath = pathInfo.absolutePath();
  resetCursor();

  // A service can create a new log after the old file's watch has been removed.
  m_watcher->addPath(m_directoryPath);
  if (pathInfo.isFile()) {
    QFile file(m_filePath);
    if (file.open(QIODevice::ReadOnly)) {
      m_fileIdentity = platform::fileIdentity(file);
      m_lastPos = file.size();
      m_tailAnchor = tailAnchor(file, m_lastPos);
    } else {
      qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "failed to open file for tail:")
                           << m_filePath;
    }
    m_watcher->addPath(m_filePath);
  }
  qDebug().noquote() << QCoreApplication::translate("GuiLogMessages", "Watching log file: %1").arg(m_filePath);
}

void FileTail::setWatchedDirectory(const QString &directoryPath)
{
  const QFileInfo info(directoryPath);
  if (!info.isDir())
    return;
  const auto absolute = info.absoluteFilePath();
  if (m_directoryMode && m_directoryPath == absolute)
    return;
  m_watcher->removePaths(m_watcher->files());
  m_watcher->removePaths(m_watcher->directories());
  m_directoryMode = true;
  m_directoryPath = absolute;
  m_filePath.clear();
  m_currentSegment.clear();
  resetCursor();
  m_watcher->addPath(m_directoryPath);
  QStringList segments;
  for (const auto &entry : QDir(m_directoryPath).entryList(QDir::Files, QDir::Name)) {
    if (kSegmentPattern.match(entry).hasMatch() && !QFileInfo(m_directoryPath, entry).isSymLink())
      segments.append(entry);
  }
  std::sort(segments.begin(), segments.end(), [](const auto &left, const auto &right) {
    return segmentKey(left) < segmentKey(right);
  });
  if (!segments.isEmpty()) {
    m_currentSegment = segments.back();
    m_filePath = QDir(m_directoryPath).filePath(m_currentSegment);
    QFile file(m_filePath);
    if (file.open(QIODevice::ReadOnly)) {
      m_fileIdentity = platform::fileIdentity(file);
      m_lastPos = file.size();
      m_tailAnchor = tailAnchor(file, m_lastPos);
    }
    m_watcher->addPath(m_filePath);
  }
  m_directoryRefresh->start(kDirectoryRefreshMs);
}

void FileTail::handlePathChanged(const QString &path)
{
  if (m_directoryMode) {
    if (path != m_directoryPath && path != m_filePath)
      return;
    QStringList segments;
    for (const auto &entry : QDir(m_directoryPath).entryList(QDir::Files, QDir::Name)) {
      if (kSegmentPattern.match(entry).hasMatch() && !QFileInfo(m_directoryPath, entry).isSymLink())
        segments.append(entry);
    }
    std::sort(segments.begin(), segments.end(), [](const auto &left, const auto &right) {
      return segmentKey(left) < segmentKey(right);
    });
    for (const auto &segment : segments) {
      if (!m_currentSegment.isEmpty() && segmentKey(segment) < segmentKey(m_currentSegment))
        continue;
      if (segment != m_currentSegment) {
        if (!m_filePath.isEmpty())
          m_watcher->removePath(m_filePath);
        m_currentSegment = segment;
        m_filePath = QDir(m_directoryPath).filePath(segment);
        resetCursor();
      }
      if (!m_watcher->files().contains(m_filePath)) {
        m_watcher->addPath(m_filePath);
      }
      QFile file(QDir(m_directoryPath).filePath(segment));
      if (!file.open(QIODevice::ReadOnly) || !seekToCursor(file))
        continue;
      readCompleteLines(file);
    }
    return;
  }
  const bool watched = m_watcher->files().contains(m_filePath);
  if (path != m_filePath && path != m_directoryPath) {
    return;
  }
  if (!QFileInfo(m_filePath).isFile()) {
    resetCursor();
    return;
  }
  if (!watched)
    m_watcher->addPath(m_filePath);

  // Close the read handle after every notification so the service can rotate it.
  QFile file(m_filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "failed to reopen tailed file:")
                         << m_filePath;
    return;
  }
  if (!seekToCursor(file, !watched)) {
    qWarning().noquote() << QCoreApplication::translate("GuiLogMessages", "failed to seek in tailed file:")
                         << m_filePath;
    return;
  }
  readCompleteLines(file);
}

void FileTail::resetCursor()
{
  m_lastPos = 0;
  m_tailAnchor.clear();
  m_fileIdentity.reset();
  m_pendingLine.clear();
  m_lineOverflow = false;
}

bool FileTail::seekToCursor(QFile &file, bool watchRearmed)
{
  const auto identity = platform::fileIdentity(file);
  // A directory notice can read a replacement before the old file watch is retired.
  // Rearming the watch retains that cursor when the opened file is still the same.
  const bool replaced = m_fileIdentity && identity ? *m_fileIdentity != *identity : watchRearmed;
  if (replaced || file.size() < m_lastPos || (!m_tailAnchor.isEmpty() && tailAnchor(file, m_lastPos) != m_tailAnchor))
    resetCursor();
  m_fileIdentity = identity;
  return file.seek(m_lastPos);
}

void FileTail::readCompleteLines(QFile &file)
{
  // One extra byte distinguishes a trailing CR from overflow and lets us
  // check whether the display limit falls inside a UTF-8 character.
  constexpr int kPendingLimit = kMaximumLineBytes + 1;
  while (!file.atEnd()) {
    auto chunk = file.readLine(kReadChunkBytes + 1);
    if (chunk.isEmpty())
      break;
    m_lastPos = file.pos();
    const bool complete = chunk.endsWith('\n');
    if (complete)
      chunk.chop(1);
    const auto remaining = kPendingLimit - m_pendingLine.size();
    const auto retained = qMin(chunk.size(), remaining);
    m_pendingLine.append(chunk.constData(), retained);
    m_lineOverflow |= chunk.size() > retained;
    if (!complete)
      continue;
    if (!m_lineOverflow && m_pendingLine.endsWith('\r'))
      m_pendingLine.chop(1);
    const bool truncated = m_lineOverflow || m_pendingLine.size() > kMaximumLineBytes;
    if (truncated) {
      auto end = kMaximumLineBytes;
      while (end > kMaximumLineBytes - 3 && (static_cast<unsigned char>(m_pendingLine.at(end)) & 0xc0) == 0x80)
        --end;
      m_pendingLine.truncate(end);
    }
    auto line = QString::fromUtf8(m_pendingLine);
    if (truncated)
      line += QCoreApplication::translate("GuiLogMessages", " [log line truncated]");
    m_pendingLine.clear();
    m_lineOverflow = false;
    Q_EMIT newLine(line);
  }
  m_tailAnchor = tailAnchor(file, m_lastPos);
}

} // namespace synergy::gui
