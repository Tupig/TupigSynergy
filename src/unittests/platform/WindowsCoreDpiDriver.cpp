/* SPDX-License-Identifier: MIT */

#include "WindowsServiceLogEvidence.h"
#include "base/FinalAction.h"
#include "common/Constants.h"
#include "common/IpcToken.h"
#include "common/Settings.h"
#include "gui/FileTail.h"
#include "gui/config/ServerConfig.h"
#include "gui/core/CoreProcess.h"
#include "gui/ipc/CoreIpcClient.h"
#include "gui/ipc/DaemonIpcClient.h"
#include "platform/FileIdentity.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QPair>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStringDecoder>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

using synergy::core::ConnectionState;
using synergy::core::ProcessState;
using synergy::gui::CoreProcess;
using synergy::gui::ipc::CoreIpcClient;
using synergy::gui::ipc::DaemonIpcClient;

int fail(const char *phase)
{
  std::fprintf(stderr, "FAILED %s\n", phase);
  return 1;
}

template <class Ready> bool waitUntil(Ready ready, int timeout = 20000)
{
  QElapsedTimer timer;
  timer.start();
  while (!ready() && timer.elapsed() < timeout) {
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    QThread::msleep(20);
  }
  return ready();
}

struct CoreLog
{
  bool started = false;
  bool dpiWarning = false;

  void observe(const QString &line)
  {
    started |= line.contains(QStringLiteral("server started successfully, waiting for clients"), Qt::CaseInsensitive);
    dpiWarning |= line.contains(QStringLiteral("SetProcessDpiAwarenessContext() failed"), Qt::CaseInsensitive);
  }
};

struct LogCursor
{
  synergy::platform::FileIdentity identity;
  qint64 offset;
  QByteArray anchor;
};

std::optional<quint32> createProcessErrorCode(const QString &events)
{
  // Log::makeMessage supplies the timestamp and severity. XArchWindows emits
  // the numeric DWORD in brackets before any localized system text.
  static const QRegularExpression errorCode(
      QStringLiteral(
          R"(^\[[0-9]{4}-[0-9]{2}-[0-9]{2}t[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}(?:z|[+-][0-9]{2}:[0-9]{2})?\] )"
          R"(error: daemon failed to run command, error: \[([0-9]{1,10})\](?=[ \r]|$))"
      ),
      QRegularExpression::MultilineOption
  );
  std::optional<quint32> result;
  auto matches = errorCode.globalMatch(events);
  while (matches.hasNext()) {
    bool valid = false;
    const auto code = matches.next().capturedView(1).toUInt(&valid);
    if (!valid || (result && *result != code)) {
      return std::nullopt;
    }
    result = code;
  }
  return result;
}

class StartupLogScan
{
public:
  StartupLogScan(const QString &path, const QString &expectedDirectory, bool strict = false)
      : m_target(path),
        m_strict(strict)
  {
    const QFileInfo target(path);
    const auto parent = target.isDir() ? path : target.absolutePath();
    if ((m_strict && !target.isDir()) || expectedDirectory.compare(parent, Qt::CaseInsensitive) != 0 ||
        QFileInfo(expectedDirectory).canonicalFilePath().compare(expectedDirectory, Qt::CaseInsensitive) != 0) {
      m_target.clear();
      return;
    }
    m_complete = visit([this](QFile &file, const synergy::platform::FileIdentity &identity) {
      const qint64 offset = file.size();
      const auto anchor = m_strict ? readAnchor(file, offset) : std::optional<QByteArray>(QByteArray{});
      if (offset < 0 || !anchor) {
        return false;
      }
      m_baseline.insert(file.fileName(), {identity, offset, *anchor});
      return true;
    });
  }

  bool baselineAvailable() const
  {
    return m_complete;
  }

  std::optional<QStringList> appendedRecords() const
  {
    if (!m_strict || !m_complete) {
      return std::nullopt;
    }
    qint64 remaining = 128 * 1024;
    qsizetype originals = 0;
    QStringList records;
    const bool complete = visit([&](QFile &file, const synergy::platform::FileIdentity &identity) {
      qint64 offset = 0;
      bool partialPrefix = false;
      const auto old = m_baseline.constFind(file.fileName());
      if (old != m_baseline.cend()) {
        ++originals;
        offset = old->offset;
        if (old->identity != identity || file.size() < offset || readAnchor(file, offset) != old->anchor) {
          return false;
        }
        partialPrefix = !old->anchor.isEmpty() && !old->anchor.endsWith('\n');
      }
      if (!file.seek(offset)) {
        return false;
      }
      const auto append = file.read(remaining + 1);
      if (append.size() > remaining || file.error() != QFile::NoError) {
        return false;
      }
      remaining -= append.size();
      qsizetype start = 0;
      for (auto end = append.indexOf('\n', start); end >= 0; end = append.indexOf('\n', start)) {
        if (!partialPrefix) {
          auto record = QByteArrayView(append).sliced(start, end - start);
          if (record.endsWith('\r')) {
            record.chop(1);
          }
          QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
          const QString line = decoder(record);
          if (decoder.hasError()) {
            return false;
          }
          records.append(line);
        }
        partialPrefix = false;
        start = end + 1;
      }
      return true;
    });
    if (!complete || originals != m_baseline.size()) {
      return std::nullopt;
    }
    return records;
  }

  QJsonObject read()
  {
    constexpr qint64 maximumBytes = 128 * 1024;
    qint64 remaining = maximumBytes;
    qsizetype originalFilesSeen = 0;
    QByteArray events;
    const auto scan = visit([&](QFile &file, const synergy::platform::FileIdentity &identity) {
      qint64 offset = 0;
      const auto old = m_baseline.constFind(file.fileName());
      if (old != m_baseline.cend()) {
        ++originalFilesSeen;
        if (old->identity != identity || file.size() < old->offset) {
          return false;
        }
        offset = old->offset;
      }
      if (!file.seek(offset)) {
        return false;
      }
      const auto append = file.read(remaining + 1);
      if (append.size() > remaining || file.error() != QFile::NoError) {
        return false;
      }
      remaining -= append.size();
      events += append.toLower();
      events += '\n';
      return true;
    });
    const bool watchdogRequestRejected =
        events.contains("cannot apply watchdog command:") ||
        events.contains("config file must be a relative path under the settings directory:");
    const bool coreConfigPathMissing = events.contains("no configuration path provided");
    const bool coreConfigOpenFailed = events.contains("cannot open configuration");
    const bool coreConfigParseFailed = events.contains("cannot read configuration");
    const bool coreConfigFailed = coreConfigPathMissing || coreConfigOpenFailed || coreConfigParseFailed ||
                                  events.contains("failed to load config:");
    const bool createProcessFailed = events.contains("daemon failed to run command, error:");
    static const QRegularExpression outerFailure(
        QStringLiteral(
            R"(^\[[^\]\r\n]+\] fatal: daemon failed to start process, )"
            R"((?:unknown error|error: (?!process immediately stopped\b|process stopped unexpectedly\b)))"
        ),
        QRegularExpression::MultilineOption
    );
    const auto text = QString::fromLatin1(events);
    QJsonObject result{
        {"log_scan_complete", m_complete && scan && originalFilesSeen == m_baseline.size()},
        {"log_command_dispatched",
         events.contains("running command (elevated):") || events.contains("running command (not elevated):")},
        {"log_process_start_failed",
         events.contains("daemon failed to run command") || events.contains("daemon failed to start process")},
        {"log_environment_failed", events.contains("could not create environment block")},
        {"log_core_ipc_failed", events.contains("core ipc server failed to write its hello token") ||
                                    events.contains("ipc server failed to listen")},
        {"log_core_start", events.contains("server started successfully, waiting for clients")},
        {"log_core_screen_bind_failed", events.contains("primary screen unavailable") ||
                                            events.contains("failed to start server") ||
                                            events.contains("cannot listen for clients")},
        {"log_config_failed", watchdogRequestRejected || coreConfigFailed},
        {"log_watchdog_request_rejected", watchdogRequestRejected},
        {"log_core_config_failed", coreConfigFailed},
        {"log_core_config_path_missing", coreConfigPathMissing},
        {"log_core_config_open_failed", coreConfigOpenFailed},
        {"log_core_config_parse_failed", coreConfigParseFailed},
        {"log_token_lookup_failed", events.contains("cannot get user token without winlogon.exe") ||
                                        events.contains("found winlogon.exe but failed to open process handle") ||
                                        events.contains("could not open token, process handle:") ||
                                        events.contains("could not get token from session")},
        {"log_token_duplicate_failed", events.contains("could not duplicate token")},
        {"log_create_process_as_user_failed", createProcessFailed},
        {"log_watchdog_outer_exception", outerFailure.match(text).hasMatch()},
        {"log_watchdog_child_exit",
         events.contains("daemon failed to start process, error: process immediately stopped") ||
             events.contains("daemon failed to start process, error: process stopped unexpectedly")},
        {"log_dpi_warning", events.contains("setprocessdpiawarenesscontext() failed")},
    };
    if (createProcessFailed) {
      if (const auto code = createProcessErrorCode(text)) {
        result.insert("create_process_as_user_error", static_cast<qint64>(*code));
      }
    }
    return result;
  }

private:
  static std::optional<QByteArray> readAnchor(QFile &file, qint64 offset)
  {
    if (offset < 0) {
      return std::nullopt;
    }
    const qint64 count = std::min<qint64>(offset, 128);
    if (!file.seek(offset - count)) {
      return std::nullopt;
    }
    const auto bytes = file.read(count);
    if (bytes.size() != count || file.error() != QFile::NoError) {
      return std::nullopt;
    }
    return bytes;
  }

  template <class Action> bool visit(Action action) const
  {
    const QFileInfo target(m_target);
    if (target.isSymLink() || target.isJunction() ||
        target.canonicalFilePath().compare(m_target, Qt::CaseInsensitive)) {
      return false;
    }

    QFileInfoList files;
    if (target.isDir()) {
      static const QRegularExpression segment(QStringLiteral("^[0-9]{14}(?:-[0-9]{2})?\\.log$"));
      const QDir dir(m_target);
      for (const auto &entry : dir.entryInfoList(QDir::Files, QDir::Name)) {
        if (segment.match(entry.fileName()).hasMatch()) {
          files.append(entry);
        }
      }
    } else if (target.isFile()) {
      files.append(target);
    } else {
      return false;
    }
    if (files.isEmpty() || files.size() > 16) {
      return false;
    }
    if (m_strict) {
      const auto key = [](const QFileInfo &file) {
        const auto name = file.completeBaseName();
        return name.size() == 14 ? name + QStringLiteral("-00") : name;
      };
      std::ranges::sort(files, {}, key);
      if (std::adjacent_find(files.cbegin(), files.cend(), [&](const auto &a, const auto &b) {
            return key(a) == key(b);
          }) != files.cend()) {
        return false;
      }
    }

    bool complete = true;
    for (const auto &fileInfo : files) {
      if (fileInfo.isSymLink() || fileInfo.isJunction() ||
          fileInfo.canonicalFilePath().compare(fileInfo.absoluteFilePath(), Qt::CaseInsensitive)) {
        complete = false;
        continue;
      }
      QFile file(fileInfo.absoluteFilePath());
      if (!file.open(QIODevice::ReadOnly)) {
        complete = false;
        continue;
      }
      const auto identity = synergy::platform::fileIdentity(file);
      complete &= identity && action(file, *identity);
    }
    return complete;
  }

  QString m_target;
  QHash<QString, LogCursor> m_baseline;
  bool m_strict = false;
  bool m_complete = false;
};

struct StagedInput
{
  QString path;
  QString source;
  QByteArray digest;
};

QByteArray fileDigest(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray{};
}

bool removeStagedInput(const StagedInput &input)
{
#ifdef Q_OS_WIN
  const QFileInfo file(input.path);
  if (file.isSymLink() || file.isJunction()) {
    return false;
  }
  const auto native = QDir::toNativeSeparators(file.absoluteFilePath()).toStdWString();
  const auto handle = CreateFileW(
      native.c_str(), DELETE | GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr
  );
  if (handle == INVALID_HANDLE_VALUE) {
    return GetLastError() == ERROR_FILE_NOT_FOUND;
  }
  const auto close = synergy::finally([&] { CloseHandle(handle); });
  BY_HANDLE_FILE_INFORMATION info{};
  std::wstring canonical(32768, L'\0');
  const DWORD length = GetFinalPathNameByHandleW(handle, canonical.data(), static_cast<DWORD>(canonical.size()), 0);
  if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1 ||
      (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0 || length <= 4 ||
      length >= canonical.size() || canonical.compare(0, 4, L"\\\\?\\") != 0 ||
      CompareStringOrdinal(native.c_str(), -1, canonical.c_str() + 4, -1, TRUE) != CSTR_EQUAL) {
    return false;
  }
  QCryptographicHash hash(QCryptographicHash::Sha256);
  char buffer[4096];
  DWORD count = 0;
  do {
    if (!ReadFile(handle, buffer, sizeof(buffer), &count, nullptr)) {
      return false;
    }
    hash.addData(QByteArrayView(buffer, count));
  } while (count != 0);
  FILE_DISPOSITION_INFO remove{TRUE};
  return hash.result() == input.digest &&
         SetFileInformationByHandle(handle, FileDispositionInfo, &remove, sizeof(remove));
#else
  Q_UNUSED(input);
  return false;
#endif
}

quint32 idleDaemon(const QString &observer, quint16 port, const QString &image)
{
  QProcess check;
  check.start(
      observer, {QStringLiteral("--disposable"), QStringLiteral("--service-idle"), QString::number(port), image}
  );
  if (!check.waitForFinished(2000) || check.exitStatus() != QProcess::NormalExit || check.exitCode() != 0) {
    return 0;
  }
  return check.readAllStandardOutput().trimmed().toUInt();
}

std::optional<QPair<bool, bool>> installedServiceIdentity(const QString &observer, quint16 port, const QString &image)
{
  QProcess check;
  check.start(
      observer, {QStringLiteral("--disposable"), QStringLiteral("--service-identity"), QString::number(port), image}
  );
  if (!check.waitForFinished(2000) || check.exitStatus() != QProcess::NormalExit || check.exitCode() != 0) {
    return std::nullopt;
  }
  const auto bits = check.readAllStandardOutput().trimmed();
  if (bits.size() != 2 || std::any_of(bits.cbegin(), bits.cend(), [](char bit) { return bit != '0' && bit != '1'; })) {
    return std::nullopt;
  }
  return QPair<bool, bool>{bits[0] == '1', bits[1] == '1'};
}

bool stageFixture(
    const QString &settingsPath, const QString &layoutPath, const QString &externalLayoutPath, quint16 port,
    bool service, bool parseInvalid = false
)
{
  QFile layout(layoutPath);
  const QByteArray content =
      parseInvalid ? "section: screens\n\tDpiProbe:\nend\nsection: options\n\tclipboardSharing = maybe\nend\n"
                   : "section: screens\n\tDpiProbe:\nend\nsection: options\n\tclipboardSharing = false\nend\n";
  if (!layout.open(QIODevice::WriteOnly | QIODevice::NewOnly) || layout.write(content) != content.size()) {
    return false;
  }
  layout.close();

  QSettings config(settingsPath, QSettings::IniFormat);
  config.setValue(Settings::Core::ComputerName, QStringLiteral("DpiProbe"));
  config.setValue(Settings::Core::CoreMode, int(Settings::Server));
  config.setValue(Settings::Core::Interface, QStringLiteral("127.0.0.1"));
  config.setValue(Settings::Core::Port, port);
  config.setValue(Settings::Core::ProcessMode, int(service ? Settings::Service : Settings::Desktop));
  config.setValue(Settings::Core::Language, QStringLiteral("en"));
  config.setValue(Settings::Core::UseHooks, false);
  config.setValue(Settings::Core::PreventSleep, false);
  config.setValue(Settings::Core::EnableEnterCommand, false);
  config.setValue(Settings::Core::EnableExitCommand, false);
  config.setValue(Settings::Security::TlsEnabled, false);
  config.setValue(Settings::FileTransfer::Enabled, false);
  config.setValue(Settings::Server::ExternalConfig, true);
  config.setValue(Settings::Server::ExternalConfigFile, externalLayoutPath);
  config.setValue(Settings::Log::ToFile, false);
  config.sync();
  return config.status() == QSettings::NoError;
}

bool rewriteOwnedFixture(const QString &layoutPath, QList<StagedInput> &staged)
{
  const QByteArray repaired = "section: screens\n\tDpiProbe:\nend\nsection: options\n\tclipboardSharing = false\nend\n";
  QFile layout(layoutPath);
  if (!layout.open(QIODevice::WriteOnly | QIODevice::Truncate) || layout.write(repaired) != repaired.size()) {
    return false;
  }
  layout.close();
  const auto repairedDigest = fileDigest(layoutPath);
  if (repairedDigest.isEmpty()) {
    return false;
  }
  for (auto &input : staged) {
    if (input.source != layoutPath) {
      continue;
    }
    const QFileInfo target(input.path);
    if (target.isSymLink() || target.isJunction() || fileDigest(input.path) != input.digest) {
      return false;
    }
    QFile file(input.path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(repaired) != repaired.size()) {
      return false;
    }
    file.close();
    if (!synergy::restrictSecretFilePermissions(input.path) || fileDigest(input.path) != repairedDigest) {
      return false;
    }
    input.digest = repairedDigest;
  }
  return true;
}

} // namespace

int main(int argc, char **argv)
{
  // Keep production in-process diagnostics out of the redacted fixture record.
  qInstallMessageHandler([](QtMsgType, const QMessageLogContext &, const QString &) {});
  QApplication app(argc, argv);
  const auto args = app.arguments();
  const bool recovery = args.size() == 5 && args[2] == QStringLiteral("service-recovery");
  const bool strict = args.size() == 5 &&
                      (args[2] == QStringLiteral("service") || args[2] == QStringLiteral("service-recovery")) &&
                      args[4] == QStringLiteral("--require-service-filetail");
  if ((args.size() != 4 && !strict) || args[1] != QStringLiteral("--disposable") ||
      (args[2] != QStringLiteral("desktop") && args[2] != QStringLiteral("service") && !recovery) ||
      QApplication::platformName() != QStringLiteral("windows")) {
    return fail("arguments-or-platform");
  }

  const bool service = args[2] == QStringLiteral("service") || recovery;
  const auto mode = service ? Settings::Service : Settings::Desktop;
  const QDir bin(QCoreApplication::applicationDirPath());
  const QFileInfo standalone(bin.filePath(QString::fromLatin1(kCoreBinName)));
  const auto image =
      (standalone.isFile() ? standalone : QFileInfo(bin.filePath(QStringLiteral("synergy.exe")))).canonicalFilePath();
  const auto observer = bin.filePath(QStringLiteral("WindowsCoreDpiProbe.exe"));
  const QFileInfo marker(bin.filePath(QStringLiteral("synergy.install")));
  const bool installed =
      bin.dirName().compare(QStringLiteral("bin"), Qt::CaseInsensitive) == 0 && marker.isFile() && !marker.isSymLink();
  const QFileInfo portableMarker(bin.filePath(QStringLiteral("settings/synergy.portable")));
  const bool portable = portableMarker.isFile() && !portableMarker.isSymLink();
  if (image.isEmpty() || !QFileInfo(observer).isFile() || (!installed && (service || !portable)) ||
      QFileInfo(image).canonicalPath().compare(bin.canonicalPath(), Qt::CaseInsensitive) != 0) {
    return fail("package-layout");
  }
  QFile executable(image);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!executable.open(QIODevice::ReadOnly) || !hash.addData(&executable) ||
      QString::fromLatin1(hash.result().toHex()) != args[3]) {
    return fail("package-hash");
  }
  executable.close();

  QLocalSocket existingCore;
  existingCore.connectToServer(QString::fromLatin1(kCoreIpcName));
  if (existingCore.waitForConnected(500) || existingCore.error() != QLocalSocket::ServerNotFoundError) {
    return fail("core-endpoint-preflight");
  }

  QTcpServer reservation;
  if (!reservation.listen(QHostAddress::LocalHost, 0)) {
    return fail("loopback-fixture");
  }
  const auto port = reservation.serverPort();

  QTemporaryDir fixture;
  if (!fixture.isValid()) {
    return fail("fixture-settings");
  }
  const auto fixtureStem = QStringLiteral("dpi-probe-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
  const auto fixtureName = fixtureStem + QStringLiteral(".conf");
  const auto settingsPath = fixture.filePath(fixtureName);
  const auto layoutPath = fixture.filePath(QStringLiteral("server.conf"));
  QString serviceLayoutPath;
  // Read the production system root before overriding the settings file.
  // Legacy CoreProcess copies the fixture basename; the unified build stages
  // fixed service inputs under the MSI's protected user/shared directory.
  QList<StagedInput> staged;
  if (service) {
    const QDir shared(Settings::systemDir());
    const QDir privateInput(shared.filePath(QStringLiteral("service-input")));
    const bool unified = QFileInfo(image).fileName() == QStringLiteral("synergy.exe");
    const auto expectedRoot = unified
                                  ? bin.filePath(QStringLiteral("../user/shared"))
                                  : QDir(qEnvironmentVariable("ProgramData")).filePath(QString::fromLatin1(kAppName));
    if (shared.canonicalPath().isEmpty() ||
        shared.canonicalPath().compare(shared.absolutePath(), Qt::CaseInsensitive) != 0 ||
        shared.canonicalPath().compare(QFileInfo(expectedRoot).canonicalFilePath(), Qt::CaseInsensitive) != 0 ||
        (unified && (privateInput.canonicalPath().isEmpty() ||
                     privateInput.canonicalPath().compare(privateInput.absolutePath(), Qt::CaseInsensitive) != 0))) {
      return fail("service-input-root");
    }
    if (unified) {
      staged = {
          {privateInput.filePath(QStringLiteral("core.conf")), settingsPath, {}},
          {privateInput.filePath(QStringLiteral("server.conf")), layoutPath, {}},
      };
    } else {
      serviceLayoutPath = shared.filePath(fixtureStem + QStringLiteral("-server.conf"));
      staged = {{shared.filePath(fixtureName), settingsPath, {}}};
    }
    for (const auto &file : staged) {
      const QFileInfo existing(file.path);
      if (existing.exists() || existing.isSymLink() || existing.isJunction()) {
        return fail("preexisting-service-input");
      }
    }
  }
  if (!stageFixture(
          settingsPath, layoutPath, serviceLayoutPath.isEmpty() ? layoutPath : serviceLayoutPath, port, service,
          recovery
      )) {
    return fail("fixture-settings");
  }
  Settings::setSettingsFile(settingsPath);
  Settings::setStateFile(fixture.filePath(QStringLiteral("state.ini")));
  Settings::save(false);
  for (auto &file : staged) {
    file.digest = fileDigest(file.source);
    if (file.digest.isEmpty()) {
      return fail("service-input-digest");
    }
  }

  CoreLog coreLog;
  DaemonIpcClient daemon;
  std::unique_ptr<synergy::gui::FileTail> serviceLog;
  QString reportedLogPath;
  bool filetailAnyLine = false;
  if (service && !strict) {
    const auto logs = QFileInfo(bin.filePath(QStringLiteral("../logs/service"))).canonicalFilePath();
    QObject::connect(&daemon, &DaemonIpcClient::connected, &daemon, &DaemonIpcClient::requestLogPath);
    QObject::connect(&daemon, &DaemonIpcClient::logPathReceived, &app, [&](const QString &value) {
      reportedLogPath = QFileInfo(value).canonicalFilePath();
    });
    daemon.connectToServer();
    if (!waitUntil([&] { return daemon.isConnected() && !reportedLogPath.isEmpty(); }) || logs.isEmpty() ||
        (reportedLogPath.compare(logs, Qt::CaseInsensitive) != 0 &&
         QFileInfo(reportedLogPath).canonicalPath().compare(logs, Qt::CaseInsensitive) != 0)) {
      return fail("authenticated-service-log");
    }
    serviceLog = std::make_unique<synergy::gui::FileTail>(reportedLogPath);
    QObject::connect(serviceLog.get(), &synergy::gui::FileTail::newLine, &app, [&](const QString &line) {
      filetailAnyLine = true;
      coreLog.observe(line);
    });
  }

  const synergy::gui::ServerConfig config;
  CoreProcess core(config);
  WindowsServiceLogEvidence delivery;
  QJsonObject strictDiagnostics;
  bool emitStrictFailure = strict;
  bool collectDelivery = false;
  QString stopAccepted;
  const auto publishStrictFailure = synergy::finally([&] {
    if (emitStrictFailure) {
      std::puts(QJsonDocument(strictDiagnostics).toJson(QJsonDocument::Compact).constData());
    }
  });
  if (strict) {
    strictDiagnostics = delivery.facts(std::nullopt, {}, {});
    for (const auto &field :
         {"managed_directory", "owned_tail_armed", "authenticated_start", "native_listener_exact", "authenticated_stop",
          "process_exited_cleanly", "listener_removed"}) {
      strictDiagnostics.insert(field, false);
    }
    auto *client = core.findChild<DaemonIpcClient *>(QString(), Qt::FindDirectChildrenOnly);
    if (!client) {
      return fail("installed-filetail-arming");
    }
    const auto expectedDirectory = QDir::cleanPath(bin.filePath(QStringLiteral("../logs/service")));
    QObject::connect(client, &DaemonIpcClient::logPathReceived, &app, [&](const QString &value) {
      reportedLogPath = QDir::cleanPath(QDir::fromNativeSeparators(value));
    });
    QObject::connect(client, &DaemonIpcClient::stopAccepted, &app, [&](const QString &value) { stopAccepted = value; });
    QObject::connect(&core, &CoreProcess::logLine, &app, [&](const QString &line) {
      if (collectDelivery) {
        delivery.observeForwarded(line);
      }
    });
    core.retryDaemon();
    if (!waitUntil([&] { return client->isConnected() && !reportedLogPath.isEmpty(); })) {
      return fail("installed-filetail-arming");
    }
    const QFileInfo target(reportedLogPath);
    if (!target.isDir() || target.isSymLink() || target.isJunction() ||
        target.canonicalFilePath().compare(expectedDirectory, Qt::CaseInsensitive) != 0 ||
        reportedLogPath.compare(expectedDirectory, Qt::CaseInsensitive) != 0) {
      return fail("installed-filetail-arming");
    }
    strictDiagnostics.insert("managed_directory", true);
    const auto tails = core.findChildren<synergy::gui::FileTail *>(QString(), Qt::FindDirectChildrenOnly);
    if (tails.size() != 1) {
      return fail("installed-filetail-arming");
    }
    auto *watcher = tails.front()->findChild<QFileSystemWatcher *>(QString(), Qt::FindDirectChildrenOnly);
    if (!watcher || !std::ranges::any_of(watcher->directories(), [&](const QString &path) {
          return path.compare(expectedDirectory, Qt::CaseInsensitive) == 0;
        })) {
      return fail("installed-filetail-arming");
    }
    QObject::connect(tails.front(), &synergy::gui::FileTail::newLine, &app, [&](const QString &line) {
      if (collectDelivery) {
        delivery.observeTail(line);
      }
    });
    strictDiagnostics.insert("owned_tail_armed", true);
  }
  bool requestedStop = false;
  bool ended = false;
  bool failed = false;
  bool daemonConnectionFailed = false;
  bool processStartingSeen = false;
  bool processStartedSeen = false;
  bool connectionListeningSeen = false;
  bool startedAndListeningSeen = false;
  const auto latchReadyStates = [&] {
    const bool started = core.processState() == ProcessState::Started;
    const bool listening = core.connectionState() == ConnectionState::Listening;
    processStartedSeen |= started;
    connectionListeningSeen |= listening;
    startedAndListeningSeen |= started && listening;
  };
  QObject::connect(&core, &CoreProcess::daemonIpcClientConnectionFailed, &app, [&] { daemonConnectionFailed = true; });
  QObject::connect(&core, &CoreProcess::connectionStateChanged, &app, latchReadyStates);
  QObject::connect(&core, &CoreProcess::error, &app, [&](auto) { failed = true; });
  QObject::connect(&core, &CoreProcess::processStateChanged, &app, [&](ProcessState state) {
    processStartingSeen |= state == ProcessState::Starting;
    latchReadyStates();
    if (!service && requestedStop && state == ProcessState::RetryPending) {
      QMetaObject::invokeMethod(&core, [&] { core.stop(mode); }, Qt::QueuedConnection);
    }
  });
  if (!service) {
    QObject::connect(&core, &CoreProcess::logLine, &app, [&](const QString &line) { coreLog.observe(line); });
  }
  reservation.close();
  const auto daemonPid = service ? idleDaemon(observer, port, image) : 0;
  if (service && !daemonPid) {
    return fail("service-baseline-idle");
  }
  const auto cleanupServiceInputs = [&] {
    if (!service) {
      return true;
    }
    if (!waitUntil([&] { return idleDaemon(observer, port, image) == daemonPid; }, 7000)) {
      return false;
    }
    bool removed = true;
    for (const auto &file : staged) {
      removed &= removeStagedInput(file);
    }
    return removed;
  };
  const auto cleanup = synergy::finally([&] {
    if (ended) {
      return;
    }
    if (core.processState() != ProcessState::Stopped) {
      if (core.processState() != ProcessState::Stopping) {
        core.stop(mode);
      }
      if (!waitUntil([&] { return core.processState() == ProcessState::Stopped; }, 5000)) {
        if (service) {
          fixture.setAutoRemove(false);
          fail("service-stop-unconfirmed-inputs-retained");
        }
        return;
      }
    }
    if (!cleanupServiceInputs()) {
      fixture.setAutoRemove(false);
      fail("service-input-cleanup-unconfirmed");
    }
  });

  // Legacy service startup only copies the settings INI. Give its external layout
  // the same protected root and ACL, while keeping the desktop fixture private.
  if (!serviceLayoutPath.isEmpty()) {
    const auto digest = fileDigest(layoutPath);
    if (digest.isEmpty() || !QFile::copy(layoutPath, serviceLayoutPath)) {
      return fail("service-layout-stage");
    }
    staged.append({serviceLayoutPath, layoutPath, digest});
    if (!synergy::restrictSecretFilePermissions(serviceLayoutPath)) {
      return fail("service-layout-stage");
    }
  }

  std::optional<StartupLogScan> logScan;
  const auto collectDeliveryFacts = [&] {
    const auto facts = delivery.facts(logScan->appendedRecords(), staged.front().path, stopAccepted);
    for (auto entry = facts.constBegin(); entry != facts.constEnd(); ++entry) {
      strictDiagnostics.insert(entry.key(), entry.value());
    }
  };
  const auto preserveFailedDelivery = synergy::finally([&] {
    if (emitStrictFailure && logScan) {
      collectDeliveryFacts();
    }
  });
  QProcess sample;
  QTimer sampleTimer;
  bool nativeSampleSeen = false;
  bool nativeSampleFailed = false;
  bool nativeChildSeen = false;
  bool nativeListenerSeen = false;
  bool nativeUnexpectedListenerSeen = false;
  if (service) {
    logScan.emplace(reportedLogPath, QDir::cleanPath(bin.filePath(QStringLiteral("../logs/service"))), strict);
    if (strict && !logScan->baselineAvailable()) {
      return fail("installed-filetail-arming");
    }
    QObject::connect(&sample, &QProcess::errorOccurred, &app, [&](auto) { nativeSampleFailed = true; });
    QObject::connect(
        &sample, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), &app,
        [&](int code, QProcess::ExitStatus status) {
          const auto bits = sample.readAllStandardOutput().trimmed();
          sample.readAllStandardError();
          if (code != 0 || status != QProcess::NormalExit || bits.size() != 4 ||
              std::any_of(bits.cbegin(), bits.cend(), [](char bit) { return bit != '0' && bit != '1'; })) {
            nativeSampleFailed = true;
            return;
          }
          nativeSampleSeen = true;
          nativeChildSeen |= bits[0] == '1';
          nativeListenerSeen |= bits[1] == '1';
          nativeUnexpectedListenerSeen |= bits[2] == '1';
          nativeSampleFailed |= bits[3] == '0';
        }
    );
    const auto sampleOnce = [&] {
      if (sample.state() == QProcess::NotRunning) {
        sample.start(
            observer, {QStringLiteral("--disposable"), QStringLiteral("--service-sample"), QString::number(daemonPid),
                       QString::number(port), image}
        );
      }
    };
    QObject::connect(&sampleTimer, &QTimer::timeout, &app, sampleOnce);
    sampleOnce();
    sampleTimer.start(250);
  }

  core.setMode(Settings::Server);
  collectDelivery = strict && !recovery;
  core.start(mode);
  bool ready = waitUntil([&] {
                 // Watcher delivery is tested separately from authenticated service startup.
                 const bool startupObserved =
                     service ? nativeChildSeen && nativeListenerSeen && !nativeUnexpectedListenerSeen : coreLog.started;
                 return failed || (core.processState() == ProcessState::Started &&
                                   core.connectionState() == ConnectionState::Listening && startupObserved);
               }) &&
               !failed;
  sampleTimer.stop();
  sample.blockSignals(true);
  if (sample.state() != QProcess::NotRunning) {
    nativeSampleFailed = true;
    sample.kill();
    sample.waitForFinished(500);
  }
  if (strict) {
    strictDiagnostics.insert("authenticated_start", processStartedSeen);
    strictDiagnostics.insert(
        "native_listener_exact", nativeChildSeen && nativeListenerSeen && !nativeUnexpectedListenerSeen
    );
  }
  QJsonObject recoveryEvidence;
  if (recovery) {
    const auto negativeLog = logScan->read();
    const bool negativeStopped = waitUntil([&] { return core.processState() == ProcessState::Stopped; }, 7000) &&
                                 core.connectionState() == ConnectionState::Disconnected;
    const bool negativeIdle = idleDaemon(observer, port, image) == daemonPid;
    const bool onlyParseFailure =
        negativeLog.value("log_scan_complete").toBool() && negativeLog.value("log_command_dispatched").toBool() &&
        negativeLog.value("log_core_config_parse_failed").toBool() &&
        !negativeLog.value("log_core_config_open_failed").toBool() &&
        !negativeLog.value("log_core_config_path_missing").toBool() &&
        !negativeLog.value("log_watchdog_request_rejected").toBool() &&
        !negativeLog.value("log_token_lookup_failed").toBool() &&
        !negativeLog.value("log_token_duplicate_failed").toBool() &&
        !negativeLog.value("log_create_process_as_user_failed").toBool() &&
        !negativeLog.value("log_watchdog_outer_exception").toBool() && !negativeLog.value("log_dpi_warning").toBool();
    recoveryEvidence = {
        {"negative_authenticated_request", processStartingSeen && nativeChildSeen},
        {"negative_native_child_seen", nativeChildSeen},
        {"negative_native_child_exited", negativeStopped && negativeIdle},
        {"negative_listener_absent", !nativeListenerSeen && !nativeUnexpectedListenerSeen && negativeIdle},
        {"negative_gui_stopped", core.processState() == ProcessState::Stopped},
        {"negative_gui_disconnected", core.connectionState() == ConnectionState::Disconnected},
        {"negative_failure_config_parse", onlyParseFailure},
        {"negative_no_auth_or_acl_failure", !daemonConnectionFailed && !nativeSampleFailed},
    };
    if (ready || !failed ||
        std::any_of(recoveryEvidence.constBegin(), recoveryEvidence.constEnd(), [](const auto &flag) {
          return !flag.toBool();
        })) {
      return fail("service-recovery-negative");
    }
    if (!rewriteOwnedFixture(layoutPath, staged)) {
      return fail("service-recovery-repair");
    }
    recoveryEvidence.insert("recovery_acl_preserved", true);
    logScan.emplace(reportedLogPath, QDir::cleanPath(bin.filePath(QStringLiteral("../logs/service"))), true);
    if (!logScan->baselineAvailable()) {
      return fail("service-recovery-repair");
    }
    failed = false;
    daemonConnectionFailed = false;
    processStartingSeen = false;
    processStartedSeen = false;
    connectionListeningSeen = false;
    startedAndListeningSeen = false;
    nativeSampleSeen = false;
    nativeSampleFailed = false;
    nativeChildSeen = false;
    nativeListenerSeen = false;
    nativeUnexpectedListenerSeen = false;
    sample.blockSignals(false);
    sampleTimer.start(250);
    collectDelivery = true;
    core.start(mode);
    ready = waitUntil([&] {
              return failed || (core.processState() == ProcessState::Started &&
                                core.connectionState() == ConnectionState::Listening && nativeChildSeen &&
                                nativeListenerSeen && !nativeUnexpectedListenerSeen);
            }) &&
            !failed;
    sampleTimer.stop();
    sample.blockSignals(true);
    if (sample.state() != QProcess::NotRunning) {
      nativeSampleFailed = true;
      sample.kill();
      sample.waitForFinished(500);
    }
    strictDiagnostics.insert("authenticated_start", processStartedSeen);
    strictDiagnostics.insert(
        "native_listener_exact", nativeChildSeen && nativeListenerSeen && !nativeUnexpectedListenerSeen
    );
  }
  if (!ready) {
    if (logScan && !strict) {
      auto diagnostic = logScan->read();
      diagnostic.insert("daemon_connection_failed", daemonConnectionFailed);
      diagnostic.insert("process_starting_seen", processStartingSeen);
      diagnostic.insert("process_started_seen", processStartedSeen);
      diagnostic.insert("connection_listening_seen", connectionListeningSeen);
      diagnostic.insert("started_and_listening_seen", startedAndListeningSeen);
      diagnostic.insert("process_started_current", core.processState() == ProcessState::Started);
      diagnostic.insert("connection_listening_current", core.connectionState() == ConnectionState::Listening);
      diagnostic.insert("core_error_seen", failed);
      diagnostic.insert("filetail_any_line", filetailAnyLine);
      diagnostic.insert("filetail_start", coreLog.started);
      diagnostic.insert("native_sample_seen", nativeSampleSeen);
      diagnostic.insert("native_sample_failed", nativeSampleFailed);
      diagnostic.insert("native_child_seen", nativeChildSeen);
      diagnostic.insert("native_listener_seen", nativeListenerSeen);
      diagnostic.insert("native_unexpected_listener_seen", nativeUnexpectedListenerSeen);
      std::puts(QJsonDocument(diagnostic).toJson(QJsonDocument::Compact).constData());
    }
    return fail("authenticated-core-start");
  }

  if (strict) {
    waitUntil([&] { return delivery.sawBothSignals(); }, 5000);
  }

  CoreIpcClient desktop;
  bool desktopStopAccepted = false;
  if (!service) {
    QObject::connect(&desktop, &CoreIpcClient::serverShutdown, &app, [&] { desktopStopAccepted = true; });
    desktop.connectToServer();
    if (!waitUntil([&] { return desktop.isConnected(); })) {
      return fail("authenticated-desktop-stop-client");
    }
  }

  QProcess process;
  process.start(
      observer, {QStringLiteral("--disposable"), args[2], QStringLiteral("0"),
                 service ? QStringLiteral("0") : QString::number(QCoreApplication::applicationPid()),
                 QString::number(port), image}
  );
  if (!process.waitForStarted(5000) ||
      !waitUntil([&] { return process.canReadLine() || process.state() == QProcess::NotRunning; }, 5000) ||
      process.readLine().trimmed() != "READY") {
    return fail("native-observer-ready");
  }

  requestedStop = true;
  if (service) {
    core.stop(mode);
  } else {
    desktop.sendStop();
    desktop.flushPendingWrites();
  }
  const bool stopped = waitUntil(
      [&] {
        return process.state() == QProcess::NotRunning && core.processState() == ProcessState::Stopped &&
               (service || desktopStopAccepted);
      },
      32000
  );
  const auto observed = QJsonDocument::fromJson(process.readAllStandardOutput());
  if (strict) {
    collectDelivery = false;
    strictDiagnostics.insert(
        "authenticated_stop", !stopAccepted.isEmpty() && core.processState() == ProcessState::Stopped
    );
    strictDiagnostics.insert(
        "process_exited_cleanly", observed.isObject() && observed.object().value("exit_code").toInt(-1) == 0
    );
    strictDiagnostics.insert(
        "listener_removed", observed.isObject() && observed.object().value("listener_removed").toBool()
    );
  }
  if (!stopped || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return fail("correlated-core-stop");
  }
  ended = true;
  const bool ownedInputsRemoved = cleanupServiceInputs();
  if (!ownedInputsRemoved) {
    fixture.setAutoRemove(false);
    return fail("service-fixture-cleanup");
  }
  if (strict) {
    collectDeliveryFacts();
    if (std::any_of(strictDiagnostics.constBegin(), strictDiagnostics.constEnd(), [](const auto &flag) {
          return !flag.toBool();
        })) {
      return fail("installed-filetail-evidence");
    }
  }
  const auto serviceLogEvidence = logScan ? logScan->read() : QJsonObject{};
  const bool cleanStartup = service ? serviceLogEvidence.value("log_scan_complete").toBool() &&
                                          serviceLogEvidence.value("log_core_start").toBool() &&
                                          !serviceLogEvidence.value("log_dpi_warning").toBool()
                                    : coreLog.started && !coreLog.dpiWarning;
  if (!observed.isObject() || observed.object().value(QStringLiteral("image_sha256")).toString() != args[3] ||
      !cleanStartup) {
    return fail("runtime-evidence");
  }
  if (recovery) {
    const bool daemonStillIdle = idleDaemon(observer, port, image) == daemonPid;
    const auto serviceIdentity = installedServiceIdentity(observer, port, image);
    recoveryEvidence.insert("recovery_authenticated_start", processStartedSeen);
    recoveryEvidence.insert("recovery_gui_started", processStartedSeen);
    recoveryEvidence.insert("recovery_gui_listening", connectionListeningSeen);
    recoveryEvidence.insert(
        "recovery_native_listener_exact", nativeChildSeen && nativeListenerSeen && !nativeUnexpectedListenerSeen
    );
    recoveryEvidence.insert(
        "recovery_filetail_delivery",
        std::all_of(
            strictDiagnostics.constBegin(), strictDiagnostics.constEnd(), [](const auto &flag) { return flag.toBool(); }
        )
    );
    recoveryEvidence.insert("recovery_authenticated_stop", !stopAccepted.isEmpty());
    recoveryEvidence.insert("recovery_core_exit_cleanly", observed.object().value("exit_code").toInt(-1) == 0);
    recoveryEvidence.insert("recovery_listener_removed", observed.object().value("listener_removed").toBool());
    recoveryEvidence.insert("service_running_before_after", daemonPid != 0 && daemonStillIdle);
    recoveryEvidence.insert("service_installed_image", serviceIdentity && serviceIdentity->first);
    recoveryEvidence.insert("service_owner_local_system", serviceIdentity && serviceIdentity->second);
    recoveryEvidence.insert("owned_inputs_removed", ownedInputsRemoved);
    if (std::any_of(recoveryEvidence.constBegin(), recoveryEvidence.constEnd(), [](const auto &flag) {
          return !flag.toBool();
        })) {
      return fail("service-recovery-runtime");
    }
    emitStrictFailure = false;
    const QJsonObject response{{"role", args[2]}, {"evidence", recoveryEvidence}};
    std::puts(QJsonDocument(response).toJson(QJsonDocument::Compact).constData());
    return 0;
  }
  QJsonObject evidence{
      {"probe", observed.object()}, {"authenticated_start", true}, {"authenticated_stop", true},
      {"startup_seen", true},       {"dpi_warning", false},
  };
  if (service) {
    evidence.insert(QStringLiteral("service_launch_id_matched"), true);
  }
  if (strict) {
    evidence.insert(QStringLiteral("service_filetail"), strictDiagnostics);
    emitStrictFailure = false;
  }
  const QJsonObject response{{"role", args[2]}, {"evidence", evidence}};
  std::puts(QJsonDocument(response).toJson(QJsonDocument::Compact).constData());
  return 0;
}
