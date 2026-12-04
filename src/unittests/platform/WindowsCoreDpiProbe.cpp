/* SPDX-License-Identifier: MIT */

// Winsock must precede the Win32/IP Helper declarations.
// clang-format off
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <tlhelp32.h>
// clang-format on

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstddef>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using ServiceHandle = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;

int fail(const char *phase)
{
  std::fprintf(stderr, "FAILED %s\n", phase);
  return 1;
}

DWORD processParent(DWORD pid)
{
  const auto handle = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (handle == INVALID_HANDLE_VALUE) {
    return 0;
  }
  const Handle snapshot(handle, CloseHandle);
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL ok = Process32FirstW(snapshot.get(), &entry); ok; ok = Process32NextW(snapshot.get(), &entry)) {
    if (entry.th32ProcessID == pid) {
      return entry.th32ParentProcessID;
    }
  }
  return 0;
}

DWORD registeredDaemon()
{
  const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
  if (!manager) {
    return 0;
  }
  const ServiceHandle service(OpenServiceW(manager.get(), L"TuPig Synergy", SERVICE_QUERY_STATUS), CloseServiceHandle);
  SERVICE_STATUS_PROCESS status{};
  DWORD needed = 0;
  if (!service ||
      !QueryServiceStatusEx(
          service.get(), SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE *>(&status), sizeof(status), &needed
      ) ||
      status.dwCurrentState != SERVICE_RUNNING) {
    return 0;
  }
  return status.dwProcessId;
}

bool processRunsAsLocalSystem(DWORD pid)
{
  const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
  HANDLE rawToken = nullptr;
  if (!process || !OpenProcessToken(process.get(), TOKEN_QUERY, &rawToken)) {
    return false;
  }
  const Handle token(rawToken, CloseHandle);
  DWORD size = 0;
  GetTokenInformation(token.get(), TokenUser, nullptr, 0, &size);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(TOKEN_USER)) {
    return false;
  }
  std::vector<std::byte> buffer(size);
  if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), size, &size)) {
    return false;
  }
  const auto *user = reinterpret_cast<const TOKEN_USER *>(buffer.data());
  SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
  PSID localSystem = nullptr;
  const bool matches =
      AllocateAndInitializeSid(&authority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &localSystem) &&
      EqualSid(user->User.Sid, localSystem);
  if (localSystem) {
    FreeSid(localSystem);
  }
  return matches;
}

bool serviceUsesInstalledImage(const QString &image)
{
  const ServiceHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
  const ServiceHandle service(OpenServiceW(manager.get(), L"TuPig Synergy", SERVICE_QUERY_CONFIG), CloseServiceHandle);
  if (!manager || !service) {
    return false;
  }
  DWORD size = 0;
  QueryServiceConfigW(service.get(), nullptr, 0, &size);
  if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < sizeof(QUERY_SERVICE_CONFIGW)) {
    return false;
  }
  std::vector<std::byte> buffer(size);
  auto *config = reinterpret_cast<QUERY_SERVICE_CONFIGW *>(buffer.data());
  if (!QueryServiceConfigW(service.get(), config, size, &size) || !config->lpBinaryPathName) {
    return false;
  }
  const auto command = QString::fromWCharArray(config->lpBinaryPathName).trimmed();
  const auto start = command.startsWith('"') ? 1 : 0;
  const auto end = command.startsWith('"') ? command.indexOf('"', start) : command.indexOf(' ');
  const auto executable = command.mid(start, end < 0 ? -1 : end - start);
  return !executable.isEmpty() &&
         QFileInfo(executable).canonicalPath().compare(QFileInfo(image).canonicalPath(), Qt::CaseInsensitive) == 0;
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

std::optional<DWORD> daemonCorePid(DWORD daemon, const QString &image)
{
  const auto snapshotHandle = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshotHandle == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  const Handle snapshot(snapshotHandle, CloseHandle);
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (!Process32FirstW(snapshot.get(), &entry)) {
    return std::nullopt;
  }
  DWORD pid = 0;
  do {
    if (entry.th32ParentProcessID != daemon) {
      continue;
    }
    const Handle child(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID), CloseHandle);
    const auto path = child ? processImage(child.get()) : QString();
    if (path.isEmpty()) {
      return std::nullopt;
    }
    if (path.compare(image, Qt::CaseInsensitive) == 0) {
      if (pid != 0) {
        return std::nullopt;
      }
      pid = entry.th32ProcessID;
    }
  } while (Process32NextW(snapshot.get(), &entry));
  return GetLastError() == ERROR_NO_MORE_FILES ? std::optional<DWORD>(pid) : std::nullopt;
}

enum class Listener
{
  Missing,
  Exact,
  Unexpected,
  Unavailable
};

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

bool perMonitorV2(HANDLE process)
{
  using ContextForProcess = DPI_AWARENESS_CONTEXT(WINAPI *)(HANDLE);
  const auto user32 = GetModuleHandleW(L"user32.dll");
  if (!user32) {
    return false;
  }
  const auto query = reinterpret_cast<ContextForProcess>(GetProcAddress(user32, "GetDpiAwarenessContextForProcess"));
  if (!query) {
    return false;
  }
  const auto context = query(process);
  return context && AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

int checkServiceIdle(const QStringList &args)
{
  bool portOk = false;
  const auto port = args[3].toUShort(&portOk);
  const auto image = QFileInfo(args[4]).canonicalFilePath();
  const auto daemon = registeredDaemon();
  DWORD pid = 0;
  if (!portOk || !port || image.isEmpty() || !daemon || daemonCorePid(daemon, image) != DWORD{0} ||
      listenerState(pid, port) != Listener::Missing || registeredDaemon() != daemon) {
    return fail("service-idle");
  }
  std::printf("%lu\n", static_cast<unsigned long>(daemon));
  return 0;
}

int checkServiceIdentity(const QStringList &args)
{
  bool portOk = false;
  const auto port = args[3].toUShort(&portOk);
  const auto image = QFileInfo(args[4]).canonicalFilePath();
  const auto daemon = registeredDaemon();
  DWORD listenerPid = 0;
  if (!portOk || !port || image.isEmpty() || !daemon || daemonCorePid(daemon, image) != DWORD{0} ||
      listenerState(listenerPid, port) != Listener::Missing || registeredDaemon() != daemon) {
    return fail("service-identity");
  }
  std::printf("%d%d\n", serviceUsesInstalledImage(image), processRunsAsLocalSystem(daemon));
  return 0;
}

int sampleServiceStart(const QStringList &args)
{
  bool parentOk = false;
  bool portOk = false;
  const auto parent = args[3].toUInt(&parentOk);
  const auto port = args[4].toUShort(&portOk);
  const auto image = QFileInfo(args[5]).canonicalFilePath();
  if (!parentOk || !parent || !portOk || !port || image.isEmpty() || registeredDaemon() != parent) {
    return fail("service-sample");
  }
  const auto child = daemonCorePid(parent, image);
  if (!child || registeredDaemon() != parent) {
    return fail("service-sample");
  }
  DWORD listenerPid = *child;
  const auto listener = listenerState(listenerPid, port);
  const bool exact = listener == Listener::Exact && *child != 0;
  const bool unexpected = listener == Listener::Unexpected || (listener == Listener::Exact && *child == 0);
  // Internal fixed-width flags only. Never serialize live process identities.
  std::printf("%d%d%d%d\n", *child != 0, exact, unexpected, listener != Listener::Unavailable);
  return 0;
}

} // namespace

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (args.size() == 5 && args[1] == QStringLiteral("--disposable") && args[2] == QStringLiteral("--service-idle")) {
    return checkServiceIdle(args);
  }
  if (args.size() == 5 && args[1] == QStringLiteral("--disposable") &&
      args[2] == QStringLiteral("--service-identity")) {
    return checkServiceIdentity(args);
  }
  if (args.size() == 6 && args[1] == QStringLiteral("--disposable") && args[2] == QStringLiteral("--service-sample")) {
    return sampleServiceStart(args);
  }
  if (args.size() != 7 || args[1] != QStringLiteral("--disposable") ||
      (args[2] != QStringLiteral("desktop") && args[2] != QStringLiteral("service") &&
       args[2] != QStringLiteral("service-recovery"))) {
    return fail("arguments");
  }
  const bool service = args[2] == QStringLiteral("service") || args[2] == QStringLiteral("service-recovery");
  bool pidOk = false;
  bool parentOk = false;
  bool portOk = false;
  DWORD pid = args[3].toUInt(&pidOk);
  DWORD parent = args[4].toUInt(&parentOk);
  const auto port = args[5].toUShort(&portOk);
  const auto image = QFileInfo(args[6]).canonicalFilePath();
  const auto name = QFileInfo(image).fileName();
  if (!pidOk || !parentOk || !portOk || !port || image.isEmpty() ||
      (name != QStringLiteral("synergy-core.exe") && name != QStringLiteral("synergy.exe"))) {
    return fail("identity");
  }
  if (service && parent == 0) {
    parent = registeredDaemon();
  }
  if (parent == 0 || listenerState(pid, port) != Listener::Exact || pid == parent) {
    return fail("listener");
  }
  const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid), CloseHandle);
  if (!process || processParent(pid) != parent || (service && registeredDaemon() != parent) ||
      processImage(process.get()).compare(image, Qt::CaseInsensitive) != 0) {
    return fail("process");
  }
  QFile executable(image);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!executable.open(QIODevice::ReadOnly) || !hash.addData(&executable)) {
    return fail("hash");
  }
  if (listenerState(pid, port) != Listener::Exact) {
    return fail("listener");
  }
  if (!perMonitorV2(process.get())) {
    return fail("dpi-context");
  }

  std::fputs("READY\n", stdout);
  std::fflush(stdout);
  DWORD exitCode = 0;
  if (WaitForSingleObject(process.get(), 30000) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(), &exitCode) ||
      exitCode != 0) {
    return fail("process-exit");
  }
  if (listenerState(pid, port) != Listener::Missing) {
    return fail("listener-removal");
  }
  const QJsonObject evidence{
      {"pid", qint64(pid)},
      {"parent_pid", qint64(parent)},
      {"port", int(port)},
      {"image_sha256", QString::fromLatin1(hash.result().toHex())},
      {"dpi_context", QStringLiteral("PerMonitorV2")},
      {"exit_code", 0},
      {"listener_removed", true},
  };
  const auto json = QJsonDocument(evidence).toJson(QJsonDocument::Compact);
  std::puts(json.constData());
  return 0;
}
