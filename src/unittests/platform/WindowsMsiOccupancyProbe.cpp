/* SPDX-License-Identifier: MIT */

#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <windows.h>
#include <msi.h>
#include <msiquery.h>
#include <restartmanager.h>
#include <tlhelp32.h>
// clang-format on

#include "base/FinalAction.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <vector>

namespace {

const auto kHolderTitle = QStringLiteral("TuPig MSI Occupancy Test Holder");
const auto kWindowTitle = QStringLiteral(u"TuPig Synergy 安装程序");

int failed(const char *stage)
{
  std::fprintf(stderr, "FAILED %s\n", stage);
  return 1;
}

bool samePath(const QString &left, const QString &right)
{
  return !left.isEmpty() && !right.isEmpty() &&
         QDir::cleanPath(left).compare(QDir::cleanPath(right), Qt::CaseInsensitive) == 0;
}

bool plainPath(const QString &path, bool directory)
{
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const auto attrs = GetFileAttributesW(native.c_str());
  return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
         bool(attrs & FILE_ATTRIBUTE_DIRECTORY) == directory && samePath(QFileInfo(path).canonicalFilePath(), path);
}

bool activeConsole()
{
  DWORD session = 0;
  return qEnvironmentVariable("GITHUB_ACTIONS") == QStringLiteral("true") &&
         ProcessIdToSessionId(GetCurrentProcessId(), &session) && session != 0 && session != 0xFFFFFFFF &&
         session == WTSGetActiveConsoleSessionId();
}

QString fixtureRoot()
{
  return QDir(QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles")))
      .filePath(QStringLiteral("TuPig Synergy MSI Occupancy Test"));
}

QByteArray digest(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result().toHex() : QByteArray();
}

int holdFile(const QString &path)
{
  if (!plainPath(fixtureRoot(), true) || !samePath(path, QDir(fixtureRoot()).filePath(QStringLiteral("synergy.exe"))) ||
      !plainPath(path, false)) {
    return failed("holder-path");
  }
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const auto handle = CreateFileW(
      native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr
  );
  if (handle == INVALID_HANDLE_VALUE) {
    return failed("holder-lock");
  }
  const auto release = synergy::finally([&] { CloseHandle(handle); });
  const auto title = kHolderTitle.toStdWString();
  const auto window = CreateWindowExW(
      WS_EX_NOACTIVATE, L"STATIC", title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 200, 100, nullptr,
      nullptr, nullptr, nullptr
  );
  if (!window) {
    return failed("holder-window");
  }
  const auto destroy = synergy::finally([&] { DestroyWindow(window); });
  ShowWindow(window, SW_SHOWNOACTIVATE);
  std::puts("READY");
  std::fflush(stdout);
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 120000 && IsWindow(window)) {
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
      DispatchMessageW(&message);
    }
    QThread::msleep(20);
  }
  return IsWindow(window) ? failed("holder-timeout") : 0;
}

std::optional<QString> registeredHolder(const QString &path, const QProcess &holder)
{
  DWORD session = 0;
  wchar_t key[CCH_RM_SESSION_KEY + 1]{};
  if (RmStartSession(&session, 0, key) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  const auto end = synergy::finally([&] { RmEndSession(session); });
  const auto native = QDir::toNativeSeparators(path).toStdWString();
  const wchar_t *file = native.c_str();
  if (RmRegisterResources(session, 1, &file, 0, nullptr, 0, nullptr) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  std::array<RM_PROCESS_INFO, 2> entries{};
  UINT needed = 0;
  UINT count = static_cast<UINT>(entries.size());
  DWORD reasons = 0;
  if (RmGetList(session, &needed, &count, entries.data(), &reasons) != ERROR_SUCCESS || count != 1 ||
      entries[0].Process.dwProcessId != holder.processId() || entries[0].strAppName[0] == L'\0') {
    return std::nullopt;
  }
  return QString::fromWCharArray(entries[0].strAppName);
}

int CALLBACK installerGuard(void *, UINT type, MSIHANDLE record)
{
  if ((type & 0xFF000000) != INSTALLMESSAGE_ACTIONSTART) {
    return 0;
  }
  wchar_t action[128]{};
  DWORD length = 128;
  if (MsiRecordGetStringW(record, 1, action, &length) != ERROR_SUCCESS) {
    return IDCANCEL;
  }
  const auto name = QString::fromWCharArray(action);
  if (name == QStringLiteral("InstallInitialize")) {
    std::puts("TRANSACTION_GUARD");
    std::fflush(stdout);
    return IDCANCEL;
  }
  if (name == QStringLiteral("RemoveExistingProducts") || name == QStringLiteral("StopServices") ||
      name == QStringLiteral("InstallFiles") || name == QStringLiteral("InstallFinalize") ||
      name == QStringLiteral("ScheduleReboot") || name == QStringLiteral("ForceReboot")) {
    std::puts("UNEXPECTED_TRANSACTION_ACTION");
    std::fflush(stdout);
    return IDCANCEL;
  }
  return 0;
}

int installUi(const QString &package, const QString &expectedDigest)
{
  if (!plainPath(package, false) || digest(package) != expectedDigest.toLatin1() || !plainPath(fixtureRoot(), true)) {
    return failed("candidate-input");
  }
  MsiSetInternalUI(INSTALLUILEVEL_FULL, nullptr);
  if (MsiSetExternalUIRecord(installerGuard, INSTALLLOGMODE_ACTIONSTART, nullptr, nullptr) != ERROR_SUCCESS) {
    return failed("transaction-guard");
  }
  const auto properties = QStringLiteral("REBOOT=ReallySuppress INSTALL_ROOT=\"%1\"")
                              .arg(QDir::toNativeSeparators(fixtureRoot()))
                              .toStdWString();
  const auto native = QDir::toNativeSeparators(package).toStdWString();
  const auto result = MsiInstallProductW(native.c_str(), properties.c_str());
  std::printf("INSTALLER_EXIT %u\n", result);
  return result == ERROR_INSTALL_USEREXIT ? 0 : failed("installer-result");
}

struct WindowSet
{
  DWORD pid;
  HWND root = nullptr;
  bool sawVisible = false;
  bool sawClass = false;
  bool sawTitle = false;
};

BOOL CALLBACK locateInstaller(HWND hwnd, LPARAM argument)
{
  auto &windows = *reinterpret_cast<WindowSet *>(argument);
  DWORD owner = 0;
  GetWindowThreadProcessId(hwnd, &owner);
  if (owner != windows.pid || !IsWindowVisible(hwnd)) {
    return TRUE;
  }
  windows.sawVisible = true;
  wchar_t kind[40]{};
  wchar_t title[80]{};
  GetClassNameW(hwnd, kind, 40);
  GetWindowTextW(hwnd, title, 80);
  const auto windowClass = QString::fromWCharArray(kind);
  const bool matchesClass =
      windowClass == QStringLiteral("#32770") || windowClass == QStringLiteral("MsiDialogCloseClass");
  const bool matchesTitle = QString::fromWCharArray(title) == kWindowTitle;
  windows.sawClass |= matchesClass;
  windows.sawTitle |= matchesTitle;
  if (matchesClass && matchesTitle && IsWindowEnabled(hwnd)) {
    windows.root = hwnd;
    return FALSE;
  }
  return TRUE;
}

struct Control
{
  HWND hwnd;
  QString kind;
  QString text;
};

struct Dialog
{
  HWND hwnd;
  DWORD pid;
  std::vector<Control> controls;
};

std::optional<DWORD_PTR>
windowMessage(const Dialog &dialog, HWND hwnd, UINT message, WPARAM value = 0, LPARAM pointer = 0)
{
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != dialog.pid || GetAncestor(hwnd, GA_ROOT) != dialog.hwnd) {
    return std::nullopt;
  }
  DWORD_PTR answer = 0;
  if (!SendMessageTimeoutW(hwnd, message, value, pointer, SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &answer)) {
    return std::nullopt;
  }
  return answer;
}

BOOL CALLBACK inspectControl(HWND hwnd, LPARAM argument)
{
  auto &dialog = *reinterpret_cast<Dialog *>(argument);
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != dialog.pid || GetAncestor(hwnd, GA_ROOT) != dialog.hwnd || !IsWindowVisible(hwnd) ||
      dialog.controls.size() >= 40) {
    return TRUE;
  }
  wchar_t kind[40]{};
  GetClassNameW(hwnd, kind, 40);
  const auto name = QString::fromWCharArray(kind);
  if (name != QStringLiteral("Static") && name != QStringLiteral("Button") && name != QStringLiteral("ListBox")) {
    return TRUE;
  }
  wchar_t caption[512]{};
  if (name == QStringLiteral("ListBox")) {
    const auto count = windowMessage(dialog, hwnd, LB_GETCOUNT);
    const auto length = windowMessage(dialog, hwnd, LB_GETTEXTLEN);
    if (count != 1 || !length || *length == 0 || *length >= 512 ||
        !windowMessage(dialog, hwnd, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(caption))) {
      return TRUE;
    }
  } else if (!windowMessage(dialog, hwnd, WM_GETTEXT, 512, reinterpret_cast<LPARAM>(caption))) {
    return TRUE;
  }
  dialog.controls.push_back({hwnd, name, QString::fromWCharArray(caption).simplified()});
  return TRUE;
}

bool hasControl(const Dialog &dialog, const QString &kind, const QString &text)
{
  return std::any_of(dialog.controls.begin(), dialog.controls.end(), [&](const Control &control) {
    return control.kind == kind && control.text == text;
  });
}

bool queueClick(const Dialog &dialog, const QString &text)
{
  const auto button = std::find_if(dialog.controls.begin(), dialog.controls.end(), [&](const Control &control) {
    return control.kind == QStringLiteral("Button") && control.text == text && IsWindowEnabled(control.hwnd);
  });
  if (button == dialog.controls.end()) {
    return false;
  }
  DWORD pid = 0;
  GetWindowThreadProcessId(button->hwnd, &pid);
  return pid == dialog.pid && GetAncestor(button->hwnd, GA_ROOT) == dialog.hwnd && IsWindowVisible(button->hwnd) &&
         IsWindowEnabled(button->hwnd) && PostMessageW(button->hwnd, BM_CLICK, 0, 0);
}

void steerWizard(const Dialog &dialog, int &phase)
{
  const auto text = QStringLiteral("Static");
  const auto next = QStringLiteral(u"下一步(&N)");
  const auto license = QStringLiteral(u"最终用户许可协议");
  if (phase == 0 && hasControl(dialog, text, QStringLiteral(u"欢迎使用 TuPig Synergy 安装向导")) &&
      queueClick(dialog, next)) {
    ++phase;
  } else if (phase == 1 && hasControl(dialog, text, license) &&
             queueClick(dialog, QStringLiteral(u"我接受许可协议中的条款(&A)"))) {
    ++phase;
  } else if (phase == 2 && hasControl(dialog, text, license) && queueClick(dialog, next)) {
    ++phase;
  } else if (phase == 3 && hasControl(dialog, text, QStringLiteral(u"目标文件夹")) && queueClick(dialog, next)) {
    ++phase;
  } else if (phase == 4 && hasControl(dialog, text, QStringLiteral(u"已准备好安装 TuPig Synergy")) &&
             queueClick(dialog, QStringLiteral(u"安装(&I)"))) {
    ++phase;
  }
}

bool isExpectedOccupancy(const Dialog &dialog, const QString &holder)
{
  const auto text = QStringLiteral("Static");
  return hasControl(dialog, text, QStringLiteral(u"使用中的文件")) &&
         hasControl(dialog, text, QStringLiteral(u"一些需要更新的文件当前正在使用中。")) &&
         hasControl(
             dialog, text,
             QStringLiteral(
                 u"以下应用程序正在使用此安装程序需要更新的文件。可以让安装向导关闭这些应用程序，稍后再尝试重新启动这些"
                 u"应用程序或重新启动计算机。"
             )
         ) &&
         hasControl(dialog, QStringLiteral("ListBox"), holder);
}

bool runInstaller(const QString &package, const QString &expectedDigest, const QString &holder, bool guardControl)
{
  QProcess installer;
  installer.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--install-ui"), package, expectedDigest});
  if (!installer.waitForStarted(5000)) {
    return false;
  }
  const auto pid = static_cast<DWORD>(installer.processId());
  QElapsedTimer timeout;
  timeout.start();
  int phase = 0;
  bool sawOwnedWindow = false;
  bool sawOccupancy = false;
  bool cancelQueued = false;
  bool confirmationQueued = false;
  bool finishQueued = false;
  WindowSet windows{pid};
  while (installer.state() != QProcess::NotRunning && timeout.elapsed() < 55000) {
    windows.root = nullptr;
    // Only this test-installer process's windows are inspected.
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
      THREADENTRY32 entry{};
      entry.dwSize = sizeof(entry);
      if (Thread32First(snapshot, &entry)) {
        do {
          if (entry.th32OwnerProcessID == pid) {
            EnumThreadWindows(entry.th32ThreadID, locateInstaller, reinterpret_cast<LPARAM>(&windows));
          }
        } while (!windows.root && Thread32Next(snapshot, &entry));
      }
      CloseHandle(snapshot);
    }
    if (windows.root) {
      sawOwnedWindow = true;
      Dialog dialog{windows.root, pid, {}};
      EnumChildWindows(windows.root, inspectControl, reinterpret_cast<LPARAM>(&dialog));
      const auto text = QStringLiteral("Static");
      if (hasControl(dialog, text, QStringLiteral(u"TuPig Synergy 安装向导中断"))) {
        if (!finishQueued) {
          finishQueued = queueClick(dialog, QStringLiteral(u"完成(&F)"));
        }
      } else if (cancelQueued && !confirmationQueued &&
                 hasControl(dialog, text, QStringLiteral(u"是否确实要取消安装 TuPig Synergy?"))) {
        confirmationQueued = queueClick(dialog, QStringLiteral(u"是(&Y)"));
      } else if (!cancelQueued && !guardControl && isExpectedOccupancy(dialog, holder)) {
        sawOccupancy = true;
        cancelQueued = queueClick(dialog, QStringLiteral(u"取消"));
      } else if (!cancelQueued) {
        steerWizard(dialog, phase);
      }
    }
    installer.waitForFinished(200);
  }
  const bool exited = installer.state() == QProcess::NotRunning;
  if (!exited) {
    // Only the exact test UI child is stopped. Never terminate msiexec or its service by name.
    installer.kill();
    installer.waitForFinished(2000);
  }
  const auto output = installer.readAllStandardOutput();
  std::printf(
      "%s: owned_window=%d owned_visible=%d installer_class=%d exact_title=%d chinese_occupancy=%d "
      "cancel_queued=%d confirmation_queued=%d installer_exited=%d guard_seen=%d\n",
      guardControl ? "control" : "occupancy", sawOwnedWindow, windows.sawVisible, windows.sawClass, windows.sawTitle,
      sawOccupancy, cancelQueued, confirmationQueued, exited, output.contains("TRANSACTION_GUARD")
  );
  return exited && installer.exitStatus() == QProcess::NormalExit && installer.exitCode() == 0 &&
         output.contains("INSTALLER_EXIT 1602") && !output.contains("UNEXPECTED_TRANSACTION_ACTION") &&
         (guardControl ? output.contains("TRANSACTION_GUARD") : cancelQueued && !output.contains("TRANSACTION_GUARD"));
}

} // namespace

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (!activeConsole()) {
    return failed("disposable-active-console");
  }
  if (args.size() == 3 && args[1] == QStringLiteral("--hold")) {
    return holdFile(args[2]);
  }
  const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
  if (args.size() != 4 || !sha256.match(args[3]).hasMatch()) {
    return failed("arguments");
  }
  if (args[1] == QStringLiteral("--install-ui")) {
    return installUi(args[2], args[3]);
  }
  if (args[1] != QStringLiteral("--disposable") || !plainPath(args[2], false) ||
      digest(args[2]) != args[3].toLatin1() || !plainPath(fixtureRoot(), true)) {
    return failed("scope");
  }
  const auto oldGui = QDir(fixtureRoot()).filePath(QStringLiteral("synergy.exe"));
  const auto oldHash = digest(oldGui);
  if (!plainPath(oldGui, false) || oldHash.isEmpty()) {
    return failed("legacy-file");
  }
  if (!runInstaller(args[2], args[3], {}, true) || digest(oldGui) != oldHash) {
    return failed("transaction-guard-control");
  }
  QProcess holder;
  holder.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--hold"), oldGui});
  const auto stopHolder = [&] {
    if (holder.state() == QProcess::NotRunning) {
      return true;
    }
    holder.kill();
    return holder.waitForFinished(2000);
  };
  const auto cleanupHolder = synergy::finally([&] { stopHolder(); });
  if (!holder.waitForStarted(5000) || (!holder.canReadLine() && !holder.waitForReadyRead(5000)) ||
      holder.readLine().trimmed() != "READY") {
    return failed("holder-start");
  }
  const auto visibleName = registeredHolder(oldGui, holder);
  if (!visibleName) {
    return failed("restart-manager-holder");
  }
  if (!runInstaller(args[2], args[3], *visibleName, false) || digest(oldGui) != oldHash) {
    return failed("occupancy-dialog-or-cancellation");
  }
  if (holder.waitForFinished(0) || !stopHolder()) {
    return failed("holder-cleanup");
  }
  std::puts("PASS: owned Chinese Windows Installer occupancy list and cancellation");
  return 0;
}
