/* SPDX-License-Identifier: MIT */

// Winsock must precede the Win32/IP Helper declarations.
// clang-format off
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
// clang-format on

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTcpServer>

#include <cstddef>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr auto kExpectedCoreSha256 = "78bd720063909742622c2c57468a6a2fbf357b63eba4511ec13b81ef5a0fe54b";
constexpr qint64 kCaptureLimitBytes = 64 * 1024;
constexpr int kStartTimeoutMs = 30000;
constexpr int kStopTimeoutMs = 30000;

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

enum class Listener
{
  Missing,
  Exact,
  Unexpected,
  Unavailable
};

QString canonicalFile(const QString &path)
{
  return QFileInfo(path).canonicalFilePath();
}

bool isSafeEvidenceDirectory(const QString &path)
{
  const QFileInfo info(path);
  if (!info.isAbsolute() || !info.isDir() || info.isSymLink()) {
    return false;
  }
  const auto canonical = info.canonicalFilePath();
  return !canonical.isEmpty() && canonical != QDir::rootPath();
}

QString sha256(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) {
    return {};
  }
  return QString::fromLatin1(hash.result().toHex());
}

bool writeFile(const QString &path, const QByteArray &contents)
{
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size() && file.commit();
}

QString processImage(HANDLE process)
{
  std::wstring path(32768, L'\0');
  DWORD size = static_cast<DWORD>(path.size());
  if (!QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
    return {};
  }
  return QFileInfo(QString::fromWCharArray(path.data(), size)).canonicalFilePath();
}

bool activeConsoleSession()
{
  DWORD currentSession = 0;
  const DWORD activeSession = WTSGetActiveConsoleSessionId();
  return activeSession != 0 && activeSession != 0xFFFFFFFF &&
         ProcessIdToSessionId(GetCurrentProcessId(), &currentSession) && currentSession == activeSession;
}

bool coreProcessIsUnique(DWORD expectedPid, const QString &expectedImage)
{
  const auto snapshotHandle = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshotHandle == INVALID_HANDLE_VALUE) {
    return false;
  }
  const Handle snapshot(snapshotHandle, CloseHandle);
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  int matches = 0;
  for (BOOL listed = Process32FirstW(snapshot.get(), &entry); listed; listed = Process32NextW(snapshot.get(), &entry)) {
    if (_wcsicmp(entry.szExeFile, L"synergy-core.exe") != 0) {
      continue;
    }
    if (entry.th32ProcessID != expectedPid) {
      return false;
    }
    const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID), CloseHandle);
    if (!process || processImage(process.get()).compare(expectedImage, Qt::CaseInsensitive) != 0) {
      return false;
    }
    ++matches;
  }
  return GetLastError() == ERROR_NO_MORE_FILES && matches == 1;
}

struct BoundedCapture
{
  QByteArray bytes;
  bool truncated = false;

  bool drain(HANDLE pipe)
  {
    while (true) {
      DWORD available = 0;
      if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
        return GetLastError() == ERROR_BROKEN_PIPE;
      }
      if (available == 0) {
        return true;
      }
      char chunk[4096];
      DWORD read = 0;
      const DWORD requested = qMin<DWORD>(available, sizeof(chunk));
      if (!ReadFile(pipe, chunk, requested, &read, nullptr)) {
        return GetLastError() == ERROR_BROKEN_PIPE;
      }
      const qint64 remaining = kCaptureLimitBytes - bytes.size();
      if (read > remaining) {
        if (remaining > 0) {
          bytes.append(chunk, static_cast<qsizetype>(remaining));
        }
        truncated = true;
        return false;
      }
      bytes.append(chunk, static_cast<qsizetype>(read));
    }
  }
};

struct NativeProcess
{
  Handle process{nullptr, CloseHandle};
  Handle thread{nullptr, CloseHandle};
  Handle stdoutPipe{nullptr, CloseHandle};
  Handle stderrPipe{nullptr, CloseHandle};
  DWORD pid = 0;

  bool running() const
  {
    return process && WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
  }

  bool wait(DWORD timeout) const
  {
    return process && WaitForSingleObject(process.get(), timeout) == WAIT_OBJECT_0;
  }
};

bool makeCapturePipe(Handle &read, Handle &write)
{
  SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
  HANDLE reader = nullptr;
  HANDLE writer = nullptr;
  if (!CreatePipe(&reader, &writer, &security, 0) || !SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0)) {
    if (reader) {
      CloseHandle(reader);
    }
    if (writer) {
      CloseHandle(writer);
    }
    return false;
  }
  read = Handle(reader, CloseHandle);
  write = Handle(writer, CloseHandle);
  return true;
}

std::optional<NativeProcess> startCore(const QString &core, const QString &settings)
{
  Handle stdoutWrite{nullptr, CloseHandle};
  Handle stderrWrite{nullptr, CloseHandle};
  NativeProcess result;
  if (!makeCapturePipe(result.stdoutPipe, stdoutWrite) || !makeCapturePipe(result.stderrPipe, stderrWrite)) {
    return std::nullopt;
  }
  const HANDLE inputHandle =
      CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (inputHandle == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  const Handle input(inputHandle, CloseHandle);
  if (!SetHandleInformation(input.get(), HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
    return std::nullopt;
  }
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdInput = input.get();
  startup.hStdOutput = stdoutWrite.get();
  startup.hStdError = stderrWrite.get();
  PROCESS_INFORMATION information{};
  auto command = QStringLiteral("\"%1\" %2 %3 \"%4\"")
                     .arg(core, QStringLiteral("server"), QStringLiteral("--settings"), settings)
                     .toStdWString();
  const auto workingDirectory = QFileInfo(core).absolutePath().toStdWString();
  if (!CreateProcessW(
          nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, workingDirectory.c_str(),
          &startup, &information
      )) {
    return std::nullopt;
  }
  result.process = Handle(information.hProcess, CloseHandle);
  result.thread = Handle(information.hThread, CloseHandle);
  result.pid = information.dwProcessId;
  return result;
}

template <class Table, class Check> bool readTcpListeners(ULONG family, Check check)
{
  DWORD size = 0;
  if (GetExtendedTcpTable(nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0) !=
      ERROR_INSUFFICIENT_BUFFER) {
    return false;
  }
  for (int attempt = 0; attempt < 3; ++attempt) {
    std::vector<std::byte> buffer(size);
    const auto result = GetExtendedTcpTable(buffer.data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_LISTENER, 0);
    if (result == ERROR_INSUFFICIENT_BUFFER) {
      continue;
    }
    if (result != NO_ERROR) {
      return false;
    }
    const auto *table = reinterpret_cast<const Table *>(buffer.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
      if (!check(table->table[i])) {
        return false;
      }
    }
    return true;
  }
  return false;
}

Listener listenerState(DWORD &pid, quint16 port)
{
  bool exact = false;
  bool unexpected = false;
  const bool ipv4 = readTcpListeners<MIB_TCPTABLE_OWNER_PID>(AF_INET, [&](const auto &row) {
    if (ntohs(static_cast<u_short>(row.dwLocalPort)) != port) {
      return true;
    }
    if (row.dwOwningPid == 0 || (pid != 0 && row.dwOwningPid != pid) || row.dwLocalAddr != htonl(INADDR_LOOPBACK) ||
        exact) {
      unexpected = true;
      return true;
    }
    pid = row.dwOwningPid;
    exact = true;
    return true;
  });
  const bool ipv6 = readTcpListeners<MIB_TCP6TABLE_OWNER_PID>(AF_INET6, [&](const auto &row) {
    unexpected |= ntohs(static_cast<u_short>(row.dwLocalPort)) == port;
    return true;
  });
  if (!ipv4 || !ipv6) {
    return Listener::Unavailable;
  }
  if (unexpected) {
    return Listener::Unexpected;
  }
  return exact ? Listener::Exact : Listener::Missing;
}

struct DpiObservation
{
  bool available = false;
  QString context = QStringLiteral("unavailable");
};

DpiObservation observeDpi(HANDLE process)
{
  using ContextForProcess = DPI_AWARENESS_CONTEXT(WINAPI *)(HANDLE);
  using ContextsEqual = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT, DPI_AWARENESS_CONTEXT);
  const auto user32 = GetModuleHandleW(L"user32.dll");
  const auto query =
      user32 ? reinterpret_cast<ContextForProcess>(GetProcAddress(user32, "GetDpiAwarenessContextForProcess"))
             : nullptr;
  const auto equal =
      user32 ? reinterpret_cast<ContextsEqual>(GetProcAddress(user32, "AreDpiAwarenessContextsEqual")) : nullptr;
  if (!query || !equal) {
    return {};
  }
  const auto context = query(process);
  if (!context) {
    return {true, QStringLiteral("unknown")};
  }
  if (equal(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    return {true, QStringLiteral("PerMonitorV2")};
  }
  if (equal(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE)) {
    return {true, QStringLiteral("PerMonitor")};
  }
  if (equal(context, DPI_AWARENESS_CONTEXT_SYSTEM_AWARE)) {
    return {true, QStringLiteral("System")};
  }
  if (equal(context, DPI_AWARENESS_CONTEXT_UNAWARE)) {
    return {true, QStringLiteral("Unaware")};
  }
  return {true, QStringLiteral("unknown")};
}

bool hasDpiWarning(const BoundedCapture &stdoutCapture, const BoundedCapture &stderrCapture)
{
  const auto output = stdoutCapture.bytes + stderrCapture.bytes;
  const auto normalized = QString::fromUtf8(output).toLower();
  return normalized.contains(QStringLiteral("dpi")) && normalized.contains(QStringLiteral("warn"));
}

bool requestGracefulStop(const NativeProcess &process)
{
  if (!process.running()) {
    return false;
  }
  const Handle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, L"Global\\TuPig SynergyClose"), CloseHandle);
  if (!event || !SetEvent(event.get())) {
    return false;
  }
  return process.wait(kStopTimeoutMs);
}

void emitReport(const QJsonObject &report)
{
  const auto json = QJsonDocument(report).toJson(QJsonDocument::Compact);
  std::fwrite(json.constData(), 1, static_cast<size_t>(json.size()), stdout);
  std::fputc('\n', stdout);
}

int fail(const QString &stage, QJsonObject report = {})
{
  report.insert(QStringLiteral("passed"), false);
  report.insert(QStringLiteral("stage"), stage);
  emitReport(report);
  return 1;
}

} // namespace

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() != 4 || args[1] != QStringLiteral("--disposable")) {
    std::fputs(
        "Usage: WindowsV213DesktopDpiProbe --disposable <v2.1.13 synergy-core.exe> <fresh evidence dir>\n", stderr
    );
    return 2;
  }

  const auto core = canonicalFile(args[2]);
  const auto evidence = canonicalFile(args[3]);
  if (core.isEmpty() ||
      QFileInfo(core).fileName().compare(QStringLiteral("synergy-core.exe"), Qt::CaseInsensitive) != 0 ||
      !isSafeEvidenceDirectory(evidence)) {
    return fail(QStringLiteral("arguments"));
  }
  if (sha256(core) != QString::fromLatin1(kExpectedCoreSha256)) {
    return fail(QStringLiteral("core_hash"));
  }

  const auto settings = evidence + QStringLiteral("/isolated-settings.ini");
  const auto config = evidence + QStringLiteral("/loopback-server.conf");
  const auto stdoutPath = evidence + QStringLiteral("/core-stdout.raw");
  const auto stderrPath = evidence + QStringLiteral("/core-stderr.raw");
  for (const auto &path : {settings, config, stdoutPath, stderrPath}) {
    if (QFile::exists(path)) {
      return fail(QStringLiteral("non_fresh_evidence"));
    }
  }

  QTcpServer portReservation;
  if (!portReservation.listen(QHostAddress::LocalHost, 0)) {
    return fail(QStringLiteral("loopback_port"));
  }
  const auto port = portReservation.serverPort();
  portReservation.close();

  const auto settingsContents = QStringLiteral(
                                    "[core]\n"
                                    "interface=127.0.0.1\n"
                                    "port=%1\n"
                                    "computerName=desktop-dpi-probe\n"
                                    "useHooks=false\n"
                                    "enableEnterCommand=false\n"
                                    "enableExitCommand=false\n"
                                    "processMode=1\n"
                                    "\n[server]\n"
                                    "externalConfig=true\n"
                                    "externalConfigFile=%2\n"
                                    "\n[security]\n"
                                    "tlsEnabled=false\n"
                                    "checkPeerFingerprints=false\n"
                                    "\n[fileTransfer]\n"
                                    "enabled=false\n"
                                    "\n[log]\n"
                                    "toFile=false\n"
  )
                                    .arg(port)
                                    .arg(config);
  const QByteArray configContents(
      "section: screens\n"
      "  desktop-dpi-probe:\n"
      "end\n\n"
      "section: links\n"
      "  desktop-dpi-probe:\n"
      "end\n\n"
      "section: options\n"
      "  clipboardSharing = false\n"
      "  protocol = synergy\n"
      "  relativeMouseMoves = false\n"
      "  win32KeepForeground = false\n"
      "  defaultLockToScreenState = false\n"
      "  disableLockToScreen = true\n"
      "  switchCorners = none\n"
      "end\n"
  );
  if (!writeFile(settings, settingsContents.toUtf8()) || !writeFile(config, configContents)) {
    return fail(QStringLiteral("fixture_write"));
  }
  if (!activeConsoleSession()) {
    return fail(QStringLiteral("active_console_session"));
  }
  const auto started = startCore(core, settings);
  if (!started) {
    return fail(QStringLiteral("process_start"));
  }
  auto process = std::move(*started);
  BoundedCapture stdoutCapture;
  BoundedCapture stderrCapture;

  bool listenerReady = false;
  bool listenerUnexpected = false;
  bool outputTruncated = false;
  bool captureReadFailed = false;
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < kStartTimeoutMs && process.running()) {
    const bool stdoutOk = stdoutCapture.drain(process.stdoutPipe.get());
    const bool stderrOk = stderrCapture.drain(process.stderrPipe.get());
    outputTruncated = stdoutCapture.truncated || stderrCapture.truncated;
    if (!stdoutOk || !stderrOk) {
      captureReadFailed = true;
      break;
    }
    if (outputTruncated) {
      break;
    }
    DWORD listenerPid = process.pid;
    const auto listener = listenerState(listenerPid, port);
    if (listener == Listener::Exact) {
      listenerReady = true;
      break;
    }
    if (listener == Listener::Unexpected) {
      listenerUnexpected = true;
      break;
    }
    Sleep(25);
  }

  const bool processIdentity =
      process.process && processImage(process.process.get()).compare(core, Qt::CaseInsensitive) == 0;
  const bool processUnique = processIdentity && coreProcessIsUnique(process.pid, core);
  const auto dpi = process.process ? observeDpi(process.process.get()) : DpiObservation{};
  const bool gracefulStop = processUnique && requestGracefulStop(process);
  bool forcedCleanup = false;
  if (process.running()) {
    forcedCleanup = true;
    TerminateProcess(process.process.get(), 1);
    process.wait(10000);
  }

  if (!stdoutCapture.drain(process.stdoutPipe.get()) || !stderrCapture.drain(process.stderrPipe.get())) {
    captureReadFailed = true;
  }
  outputTruncated = stdoutCapture.truncated || stderrCapture.truncated;
  const bool stdoutWritten = writeFile(stdoutPath, stdoutCapture.bytes);
  const bool stderrWritten = writeFile(stderrPath, stderrCapture.bytes);
  DWORD removedPid = process.pid;
  const bool listenerRemoved = listenerState(removedPid, port) == Listener::Missing;
  const bool dpiWarning = hasDpiWarning(stdoutCapture, stderrCapture);
  DWORD exitCode = 0;
  const bool exitCodeRead = GetExitCodeProcess(process.process.get(), &exitCode) != FALSE;
  const bool passed = listenerReady && !listenerUnexpected && processIdentity && processUnique && !outputTruncated &&
                      !captureReadFailed && gracefulStop && !forcedCleanup && stdoutWritten && stderrWritten &&
                      exitCodeRead && exitCode == 0 && listenerRemoved;
  const QJsonObject report{
      {QStringLiteral("passed"), passed},
      {QStringLiteral("core_sha256"), sha256(core)},
      {QStringLiteral("listener_ready"), listenerReady},
      {QStringLiteral("listener_unexpected"), listenerUnexpected},
      {QStringLiteral("process_identity"), processIdentity},
      {QStringLiteral("process_unique"), processUnique},
      {QStringLiteral("dpi_query_available"), dpi.available},
      {QStringLiteral("dpi_context"), dpi.context},
      {QStringLiteral("dpi_warning"), dpiWarning},
      {QStringLiteral("stdout_bytes"), qint64(stdoutCapture.bytes.size())},
      {QStringLiteral("stderr_bytes"), qint64(stderrCapture.bytes.size())},
      {QStringLiteral("output_truncated"), outputTruncated},
      {QStringLiteral("capture_read_failed"), captureReadFailed},
      {QStringLiteral("graceful_stop"), gracefulStop},
      {QStringLiteral("forced_cleanup"), forcedCleanup},
      {QStringLiteral("exit_code"), qint64(exitCode)},
      {QStringLiteral("listener_removed"), listenerRemoved},
  };
  emitReport(report);
  return passed ? 0 : 1;
}
