/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Chris Rizzitello <https://github.com/Tupig/Tupig_synergy/issues>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "LogWidget.h"
#include "EngineLogTranslation.h"
#include "common/LogLevel.h"
#include "gui/StyleUtils.h"

#include <gui/Logger.h>

#include <QCoreApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QHeaderView>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>

#include <utility>

namespace {
constexpr int kHistoryLimit = 10000;
constexpr qsizetype kHistoryTextLimit = 4 * 1024 * 1024;
constexpr qsizetype kRecordTextLimit = 512 * 1024;
constexpr qsizetype kPreviewTextLimit = 8 * 1024;
constexpr int kMaximumRowHeight = 65535;

QString limitLogText(const QString &text, qsizetype limit)
{
  if (text.size() <= limit)
    return text;

  const auto marker = QCoreApplication::translate("GuiLogMessages", " [log line truncated]");
  auto end = qMax<qsizetype>(0, limit - marker.size());
  if (end > 0 && text.at(end - 1).isHighSurrogate() && text.at(end).isLowSurrogate())
    --end;
  return text.left(end) + marker;
}

class LogMessageItem final : public QTableWidgetItem
{
public:
  using QTableWidgetItem::QTableWidgetItem;

  int wrappedHeight(int width, const QFont &font, int lineHeight) const;

private:
  mutable int m_width = 0;
  mutable QFont m_font;
  mutable int m_lineHeight = 0;
  mutable int m_height = 0;
};

QColor levelColor(const QString &level)
{
  if (level == QStringLiteral("warn"))
    return QColor(QStringLiteral("#e0a83c"));
  if (level == QStringLiteral("error"))
    return QColor(QStringLiteral("#e0605f"));
  return QColor(QStringLiteral("#7aa2f7"));
}
} // namespace

LogWidget::LogWidget(QWidget *parent) : QWidget{parent}, m_table{new QTableWidget(this)}
{
  m_table->setObjectName(QStringLiteral("logRecords"));
  m_table->setColumnCount(3);
  m_table->setShowGrid(false);
  m_table->setSelectionMode(QAbstractItemView::NoSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setFocusPolicy(Qt::NoFocus);
  m_table->setWordWrap(true);
  m_table->setTextElideMode(Qt::ElideNone);
  m_table->verticalHeader()->setMinimumSectionSize(0);
  m_table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_table->horizontalHeader()->hide();
  m_table->verticalHeader()->hide();
  // 时间与级别按内容取宽，避免等宽字体下的省略号；消息列占满剩余宽度。
  m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
  m_table->viewport()->installEventFilter(this);
  auto *scrollBar = m_table->verticalScrollBar();
  connect(scrollBar, &QScrollBar::valueChanged, this, [this, scrollBar](int value) {
    // User scrolling and search may pause following; content/layout adjustments may not.
    if (m_adjustingContents)
      return;
    m_followTail = value == scrollBar->maximum();
    if (!m_followTail)
      requestViewportUpdate();
  });
  connect(scrollBar, &QScrollBar::rangeChanged, this, [this] { requestViewportUpdate(); });
  connect(m_table->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int column, int, int newWidth) {
    if (column == 2) {
      m_messageColumnWidth = qMax(1, newWidth);
      QTimer::singleShot(0, this, [this] { updateVisibleHeight(); });
    }
  });

  QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
  font.setPixelSize(12);
  m_table->setFont(font);

  auto *layout = new QVBoxLayout;
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(m_table);
  setLayout(layout);
  m_messageColumnWidth = qMax(1, m_table->columnWidth(2));
  m_table->installEventFilter(this);

  connect(synergy::gui::Logger::instance(), &synergy::gui::Logger::newLine, this, &LogWidget::appendLine);
}

int LogWidget::rowHeight() const
{
  // 设计稿行高 1.55：字号 12 时约 19px。
  return qRound(m_table->fontMetrics().height() * 1.55);
}

LogWidget::Record LogWidget::parse(const QString &line)
{
  // "[2026-11-15T00:52:25.518] INFO: message"
  Record record;
  record.message = line;

  // The core's usage hint is split from the preceding timestamped error.
  constexpr auto coreHelp = QT_TRANSLATE_NOOP("EngineLogMessages", "Try `synergy-core --help' for more information.");
  constexpr auto windowsCoreHelp =
      QT_TRANSLATE_NOOP("EngineLogMessages", "Try `synergy-core.exe --help' for more information.");
  if (line == QLatin1String(coreHelp) || line == QLatin1String(windowsCoreHelp)) {
    record.message = QCoreApplication::translate("EngineLogMessages", qUtf8Printable(line));
    return record;
  }

  const auto close = line.indexOf(QLatin1String("] "));
  if (close > 0 && line.startsWith(QLatin1Char('['))) {
    record.time = line.mid(1, close - 1);
    if (record.time.size() >= 19 && record.time.at(10) == QLatin1Char('T')) {
      record.time.truncate(19);
      record.time[10] = QLatin1Char(' ');
    }
    const auto colon = line.indexOf(QLatin1Char(':'), close + 2);
    if (colon > 0) {
      record.level = line.mid(close + 2, colon - close - 2).trimmed();
      const auto level = LogLevel::indexOfOption(record.level);
      if (level >= 0)
        record.level = LogLevel::toString(static_cast<int>(level));
      else if (record.level == QStringLiteral("CRITICAL"))
        record.level = tr("Critical");
      record.message = line.mid(colon + 1).trimmed();
      // Engine and service processes send raw data even when the GUI uses another language.
      // Only an exact catalogue match is translated. Raw history stays available for copy.
      record.message = synergy::gui::translateEngineLogMessage(record.message);
    }
  }
  return record;
}

void LogWidget::appendLine(const QString &msg)
{
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  const auto retained = limitLogText(msg, kRecordTextLimit);
  while (m_history.size() >= kHistoryLimit || m_historyTextSize + retained.size() > kHistoryTextLimit) {
    const auto &oldest = m_history.front();
    --m_counts[levelIndex(oldest)];
    if (m_filter.isEmpty() || levelOf(oldest) == m_filter) {
      m_table->removeRow(0);
      if (m_table->rowCount() == 0)
        m_latestLine.clear();
    }
    m_historyTextSize -= oldest.size();
    m_history.pop_front();
  }
  m_history.push_back(retained);
  m_historyTextSize += retained.size();
  ++m_counts[levelIndex(retained)];
  if (m_filter.isEmpty() || levelOf(retained) == m_filter) {
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    populateRow(row, retained);
    m_latestLine = retained;
  }
  updateVisibleHeight();
  Q_EMIT historyChanged(m_latestLine);
}

void LogWidget::populateRow(int row, const QString &line)
{
  const auto record = parse(line);
  m_table->setRowHeight(row, rowHeight());

  auto *time = new QTableWidgetItem(record.time);
  time->setForeground(QColor(QStringLiteral("#6f6f78")));
  auto *level = new QTableWidgetItem(record.level);
  level->setForeground(levelColor(levelOf(line)));
  auto *message = new LogMessageItem(limitLogText(record.message, kPreviewTextLimit));
  message->setData(Qt::UserRole, record.message);
  message->setForeground(QColor(synergy::gui::isDarkMode() ? QStringLiteral("#cfcfd6") : QStringLiteral("#3a3a40")));
  m_table->setItem(row, 0, time);
  m_table->setItem(row, 1, level);
  m_table->setItem(row, 2, message);
}

void LogWidget::setVisibleLines(int lines)
{
  m_visibleLines = qMax(1, lines);
  updateVisibleHeight();
}

void LogWidget::changeEvent(QEvent *event)
{
  QWidget::changeEvent(event);
  if (event->type() == QEvent::LanguageChange && !m_history.empty())
    rebuild(false);
}

bool LogWidget::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == m_table->viewport() && event->type() == QEvent::Resize) {
    const auto *resize = static_cast<QResizeEvent *>(event);
    updateVisibleHeight(resize->size().width() != resize->oldSize().width());
  } else if (watched == m_table->viewport() && event->type() == QEvent::Show) {
    requestViewportUpdate();
  } else if (watched == m_table &&
             (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)) {
    updateVisibleHeight(true);
  }
  return QWidget::eventFilter(watched, event);
}

void LogWidget::updateVisibleHeight(bool refreshColumnWidth)
{
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  const int count = m_table->rowCount();
  // Querying sectionSize flushes native ResizeToContents work. Keep that out of
  // bulk append, while small logs and explicit geometry changes stay immediate.
  if (refreshColumnWidth || (count > 0 && count <= m_visibleLines))
    m_messageColumnWidth = qMax(1, m_table->columnWidth(2));
  int height = 0;
  for (int row = qMax(0, count - m_visibleLines); row < count; ++row) {
    if (!m_table->item(row, 2))
      continue;
    m_table->setRowHeight(row, wrappedRowHeight(row));
    height += m_table->rowHeight(row);
  }
  const int rows = qMin(count, m_visibleLines);
  height = rows == 0 ? 0 : qMin(height + 2, 236);
  // 空态完全隐藏记录区，避免留下一条边框线。
  m_table->setVisible(rows > 0);
  m_table->setFixedHeight(height);
  setFixedHeight(height);
  requestViewportUpdate();
}

int LogWidget::wrappedRowHeight(int row) const
{
  // Both row population paths use immutable LogMessageItems in column 2.
  const auto *item = static_cast<const LogMessageItem *>(m_table->item(row, 2));
  return item
             ? item->wrappedHeight(qMax(1, m_messageColumnWidth - 16), m_table->font(), m_table->fontMetrics().height())
             : rowHeight();
}

int LogMessageItem::wrappedHeight(int width, const QFont &font, int lineHeight) const
{
  if (m_width == width && m_lineHeight == lineHeight && m_font == font)
    return m_height;

  qreal textHeight = 0;
  // Qt's size hint can miss wrapping within long words.
  const auto paragraphs = text().split(QLatin1Char('\n'));
  for (const auto &paragraph : paragraphs) {
    QTextLayout layout(paragraph, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    layout.beginLayout();
    while (textHeight < kMaximumRowHeight) {
      auto line = layout.createLine();
      if (!line.isValid())
        break;
      line.setLineWidth(width);
      textHeight += line.height();
    }
    layout.endLayout();
    if (paragraph.isEmpty())
      textHeight += lineHeight;
    if (textHeight >= kMaximumRowHeight)
      break;
  }
  m_width = width;
  m_font = font;
  m_lineHeight = lineHeight;
  m_height = qMin(qMax(qRound(lineHeight * 1.55), qCeil(textHeight) + 8), kMaximumRowHeight);
  return m_height;
}

void LogWidget::wrapViewportRows()
{
  const int first = m_table->rowAt(0);
  if (first < 0 || !m_table->isVisible())
    return;
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  // Only lay out rows that the user can see. The tail still owns the panel height.
  const int viewportHeight = m_table->viewport()->height();
  const int oldOffset = -m_table->rowViewportPosition(first);
  const int firstHeight = wrappedRowHeight(first);
  const int offset = qBound(0, oldOffset, firstHeight - 1);
  m_table->setRowHeight(first, firstHeight);
  int top = firstHeight - offset;
  for (int row = first + 1; row < m_table->rowCount() && top < viewportHeight; ++row) {
    m_table->setRowHeight(row, wrappedRowHeight(row));
    top += m_table->rowHeight(row);
  }
  if (m_table->rowViewportPosition(first) != -offset) {
    m_table->scrollToItem(m_table->item(first, 2), QAbstractItemView::PositionAtTop);
    auto *bar = m_table->verticalScrollBar();
    bar->setValue(bar->value() + offset);
  }
}

void LogWidget::setLevelFilter(const QString &level)
{
  const auto next =
      (level == QStringLiteral("info") || level == QStringLiteral("warn") || level == QStringLiteral("error"))
          ? level
          : QString();
  if (next == m_filter)
    return;
  m_filter = next;
  rebuild();
}

QString LogWidget::levelOf(const QString &line)
{
  const auto close = line.indexOf(QLatin1String("] "));
  if (close < 0)
    return {};
  const auto start = close + 2;
  const auto colon = line.indexOf(QLatin1Char(':'), start);
  if (colon < 0)
    return {};
  const auto level = line.mid(start, colon - start).trimmed();
  if (level.startsWith(QLatin1String("WARN")))
    return QStringLiteral("warn");
  if (level.startsWith(QLatin1String("ERR")) || level.startsWith(QLatin1String("CRIT")) ||
      level.startsWith(QLatin1String("FATAL")))
    return QStringLiteral("error");
  return QStringLiteral("info");
}

int LogWidget::levelIndex(const QString &line)
{
  const auto level = levelOf(line);
  return level == QStringLiteral("warn") ? 1 : level == QStringLiteral("error") ? 2 : 0;
}

void LogWidget::rebuild(bool resetScroll)
{
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  auto *scrollBar = m_table->verticalScrollBar();
  const int anchorRow = m_table->rowAt(0);
  const int anchorOffset = anchorRow < 0 ? 0 : -m_table->rowViewportPosition(anchorRow);
  m_table->setRowCount(0);
  m_latestLine.clear();
  QList<QString> visible;
  for (const auto &line : m_history) {
    if (m_filter.isEmpty() || levelOf(line) == m_filter)
      visible.append(line);
  }
  if (!visible.isEmpty())
    m_latestLine = visible.last();
  m_table->setRowCount(visible.size());
  for (int row = 0; row < visible.size(); ++row)
    populateRow(row, visible.at(row));
  updateVisibleHeight(true);
  if (resetScroll || m_followTail) {
    scrollToBottom();
  } else if (anchorRow >= 0 && anchorRow < m_table->rowCount()) {
    m_table->setRowHeight(anchorRow, wrappedRowHeight(anchorRow));
    m_table->scrollToItem(m_table->item(anchorRow, 0), QAbstractItemView::PositionAtTop);
    scrollBar->setValue(scrollBar->value() + qMin(anchorOffset, m_table->rowHeight(anchorRow) - 1));
  }
  Q_EMIT historyChanged(m_latestLine);
}

void LogWidget::clear()
{
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  m_followTail = true;
  m_history.clear();
  m_historyTextSize = 0;
  m_latestLine.clear();
  m_counts = {0, 0, 0};
  m_table->setRowCount(0);
  updateVisibleHeight();
  Q_EMIT historyChanged(m_latestLine);
}

QString LogWidget::allText() const
{
  QStringList lines;
  lines.reserve(m_table->rowCount());
  for (const auto &line : m_history) {
    if (m_filter.isEmpty() || levelOf(line) == m_filter)
      lines.append(line);
  }
  return lines.join(QLatin1Char('\n'));
}

QString LogWidget::latestDisplayText() const
{
  const auto record = parse(m_latestLine);
  if (record.level.isEmpty())
    return limitLogText(record.message, kPreviewTextLimit);
  return limitLogText(QStringLiteral("[%1] %2: %3").arg(record.time, record.level, record.message), kPreviewTextLimit);
}

std::array<int, 3> LogWidget::levelCounts() const
{
  return m_counts;
}

void LogWidget::findNext(const QString &text)
{
  if (text.isEmpty() || m_table->rowCount() == 0)
    return;
  const int current = m_table->currentRow();
  for (int offset = 1; offset <= m_table->rowCount(); ++offset) {
    const int row = (qMax(0, current) + offset) % m_table->rowCount();
    const auto *message = m_table->item(row, 2);
    if (message && message->data(Qt::UserRole).toString().contains(text)) {
      showMatch(row);
      return;
    }
  }
}

void LogWidget::findPrevious(const QString &text)
{
  if (text.isEmpty() || m_table->rowCount() == 0)
    return;
  const int current = qMax(0, m_table->currentRow());
  for (int offset = 1; offset <= m_table->rowCount(); ++offset) {
    const int row = (current - offset + m_table->rowCount() * 2) % m_table->rowCount();
    const auto *message = m_table->item(row, 2);
    if (message && message->data(Qt::UserRole).toString().contains(text)) {
      showMatch(row);
      return;
    }
  }
}

void LogWidget::showMatch(int row)
{
  m_table->setRowHeight(row, wrappedRowHeight(row));
  m_table->setCurrentCell(row, 2);
  m_table->scrollToItem(m_table->item(row, 2));
}

void LogWidget::requestViewportUpdate()
{
  if (m_viewportUpdatePending)
    return;
  m_viewportUpdatePending = true;
  // Wait for Qt's pending row/viewport layout, including appends while hidden.
  QTimer::singleShot(0, this, [this] {
    // Scrolling or wrapping can trigger another layout pass. Let that pass
    // schedule a fresh update instead of losing its range notification.
    m_viewportUpdatePending = false;
    if (m_followTail)
      scrollToBottom();
    else
      wrapViewportRows();
  });
}

void LogWidget::scrollToBottom() const
{
  const QScopedValueRollback<bool> adjusting(m_adjustingContents, true);
  m_followTail = true;
  auto *bar = m_table->verticalScrollBar();
  bar->setValue(bar->maximum());
}
