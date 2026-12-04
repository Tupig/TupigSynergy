/* SPDX-License-Identifier: MIT */

#pragma once

#include <QDir>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUuid>

#include <optional>

// Test-only matching of the original startup record across the three independent streams.
class WindowsServiceLogEvidence
{
public:
  struct StartupLine
  {
    void observe(const QString &line)
    {
      if (isStartup(line)) {
        if (count == 0) {
          text = line;
        }
        if (count < 2) {
          ++count;
        }
      }
    }

    QString text;
    int count = 0;
  };

  void observeTail(const QString &line)
  {
    m_tail.observe(line);
  }
  void observeForwarded(const QString &line)
  {
    m_forwarded.observe(line);
  }
  bool sawBothSignals() const
  {
    return m_tail.count > 0 && m_forwarded.count > 0;
  }

  QJsonObject
  facts(const std::optional<QStringList> &records, const QString &settings, const QString &stopAccepted) const
  {
    static const QRegularExpression dispatch(QStringLiteral(
        R"LOG(^running command \((?:not )?elevated\): .+ --settings "([^"]+)" --service-launch --service-launch-id ([0-9a-f-]{36})$)LOG"
    ));
    StartupLine raw;
    int dispatches = 0;
    QString launch;
    bool afterDispatch = false;
    if (records) {
      for (const auto &line : *records) {
        const auto payload = infoPayload(line);
        if (payload.startsWith(QStringLiteral("running command ("))) {
          ++dispatches;
          const auto command = dispatch.match(payload);
          if (command.hasMatch() &&
              QDir::cleanPath(QDir::fromNativeSeparators(command.captured(1))).compare(settings, Qt::CaseInsensitive) ==
                  0) {
            const auto id = QUuid(command.captured(2));
            if (!id.isNull() && id.toString(QUuid::WithoutBraces) == command.captured(2)) {
              launch = command.captured(2);
            }
          }
        }
        if (isStartup(line)) {
          if (raw.count == 0) {
            afterDispatch = dispatches == 1;
          }
          raw.observe(line);
        }
      }
    }
    const bool anchored = dispatches == 1 && !launch.isEmpty() && afterDispatch;
    const bool same = raw.count == 1 && m_tail.count == 1 && m_forwarded.count == 1 && raw.text == m_tail.text &&
                      raw.text == m_forwarded.text;
    return {
        {"raw_scan_complete", records.has_value()},
        {"raw_launch_anchor_matched", anchored},
        {"raw_startup_once", raw.count == 1},
        {"tail_startup_once", m_tail.count == 1},
        {"core_forward_startup_once", m_forwarded.count == 1},
        {"same_startup_record", same},
        {"stop_ack_matches_anchor", anchored && stopAccepted == launch},
    };
  }

private:
  static QString infoPayload(const QString &line)
  {
    if (line.size() > 4096) {
      return {};
    }
    static const QRegularExpression info(QStringLiteral(
        R"(^\[[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}(?:Z|[+-][0-9]{2}:[0-9]{2})?\] [Ii][Nn][Ff][Oo]: ([^\r\n]+)$)"
    ));
    return info.match(line).captured(1);
  }

  static bool isStartup(const QString &line)
  {
    return infoPayload(line) == QStringLiteral("server started successfully, waiting for clients");
  }

  StartupLine m_tail;
  StartupLine m_forwarded;
};
