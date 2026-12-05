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
#include <utility>
#include <vector>

namespace {

const auto kHolderTitle = QStringLiteral("TuPig MSI Occupancy Test Holder");
const auto kWindowTitle = QStringLiteral(u"TuPig Synergy 安装程序");
const auto kError1610 = QStringLiteral(u"部分安装文件或服务仍在使用。继续安装后，需要重新启动 Windows 才能完成更新。");
const auto kError1611 = QStringLiteral(u"安装程序未能关闭所有占用文件的程序。请关闭相关程序后重试。");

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

QString fixtureRoot(bool legacyError)
{
  return QDir(QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles")))
      .filePath(
          legacyError ? QStringLiteral("TuPig Synergy MSI Error 1610 Test")
                      : QStringLiteral("TuPig Synergy MSI Occupancy Test")
      );
}

QByteArray digest(const QString &path)
{
  QFile file(path);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result().toHex() : QByteArray();
}

LRESULT CALLBACK refuseCloseWindowProc(HWND window, UINT message, WPARAM value, LPARAM pointer)
{
  if (message == WM_CLOSE) {
    return 0;
  }
  return DefWindowProcW(window, message, value, pointer);
}

int holdFile(const QString &path, bool legacyError, bool refuseClose = false)
{
  if (!plainPath(fixtureRoot(legacyError), true) ||
      !samePath(path, QDir(fixtureRoot(legacyError)).filePath(QStringLiteral("synergy.exe"))) ||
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
  if (refuseClose) {
    SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(refuseCloseWindowProc));
  }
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

std::optional<QString> registeredHolder(const QString &path, DWORD holderPid)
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
      entries[0].Process.dwProcessId != holderPid || entries[0].strAppName[0] == L'\0') {
    return std::nullopt;
  }
  return QString::fromWCharArray(entries[0].strAppName);
}

QString recordString(MSIHANDLE record, UINT field)
{
  wchar_t value[512]{};
  DWORD length = 512;
  return MsiRecordGetStringW(record, field, value, &length) == ERROR_SUCCESS ? QString::fromWCharArray(value, length)
                                                                             : QString();
}

bool authoredLegacyErrors(const QString &package)
{
  const auto native = QDir::toNativeSeparators(package).toStdWString();
  MSIHANDLE database = 0;
  if (MsiOpenDatabaseW(native.c_str(), nullptr, &database) != ERROR_SUCCESS) {
    return false;
  }
  const auto closeDatabase = synergy::finally([&] { MsiCloseHandle(database); });
  const auto value = [&](const wchar_t *sql) {
    MSIHANDLE view = 0;
    if (MsiDatabaseOpenViewW(database, sql, &view) != ERROR_SUCCESS) {
      return QString();
    }
    const auto closeView = synergy::finally([&] { MsiCloseHandle(view); });
    MSIHANDLE row = 0;
    if (MsiViewExecute(view, 0) != ERROR_SUCCESS || MsiViewFetch(view, &row) != ERROR_SUCCESS) {
      return QString();
    }
    const auto closeRow = synergy::finally([&] { MsiCloseHandle(row); });
    return recordString(row, 1);
  };
  return value(L"SELECT `Message` FROM `Error` WHERE `Error` = 1610") == kError1610 &&
         value(L"SELECT `Message` FROM `Error` WHERE `Error` = 1611") == kError1611 &&
         value(L"SELECT `Dialog` FROM `Dialog` WHERE `Dialog` = 'MsiRMFilesInUse'") ==
             QStringLiteral("MsiRMFilesInUse") &&
         value(L"SELECT `Dialog` FROM `Dialog` WHERE `Dialog` = 'ErrorDlg'") == QStringLiteral("ErrorDlg");
}

bool ownedHolderProcess(HANDLE process)
{
  if (!process || WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
    return false;
  }
  std::vector<wchar_t> image(32768);
  DWORD length = static_cast<DWORD>(image.size());
  return QueryFullProcessImageNameW(process, 0, image.data(), &length) &&
         samePath(
             QDir::fromNativeSeparators(QString::fromWCharArray(image.data(), length)),
             QCoreApplication::applicationFilePath()
         );
}

constexpr UINT kOwnedRmFieldCount = 8;

bool soleOwnedRmFields(const QStringList &fields, const QString &expected, DWORD holderPid)
{
  return fields.size() == static_cast<qsizetype>(kOwnedRmFieldCount) && !expected.isEmpty() && holderPid != 0 &&
         fields[0] == QString::number(holderPid) && fields[1] == expected &&
         std::all_of(fields.cbegin() + 2, fields.cend(), [](const QString &field) { return field.isEmpty(); });
}

enum class ProbeMode
{
  Occupancy,
  Error1610,
  Error1611,
  RmShape,
};

struct InstallerContext
{
  DWORD holderPid = 0;
  HANDLE holderProcess = nullptr;
  bool sawRmRecord = false;
  bool sentIdNo = false;
  bool sentIdYes = false;
  bool error1611 = false;
  bool describeRmShape = false;
};

std::optional<QString> scopedHolder(const InstallerContext &context, const QString &resource)
{
  if (!ownedHolderProcess(context.holderProcess)) {
    std::puts("RM_HOLDER_IDENTITY_REJECTED");
    return std::nullopt;
  }
  if (!plainPath(fixtureRoot(true), true) || !plainPath(resource, false)) {
    std::puts("RM_HOLDER_SCOPE_REJECTED");
    return std::nullopt;
  }
  const auto name = registeredHolder(resource, context.holderPid);
  if (!name) {
    std::puts("RM_HOLDER_SCOPE_REJECTED");
  }
  return name;
}

std::optional<QString> checkedRmField(MSIHANDLE record, UINT field)
{
  wchar_t value[256];
  std::fill_n(value, 256, L'\1');
  DWORD length = 256;
  // A null field can read back as an empty string. A missing terminator, short
  // buffer, or any other read failure must never become an empty participant slot.
  if (MsiRecordGetStringW(record, field, value, &length) != ERROR_SUCCESS || length >= 256 || value[length] != L'\0') {
    return std::nullopt;
  }
  return QString::fromWCharArray(value, length);
}

bool holderMatchesRecord(const InstallerContext &context, MSIHANDLE record)
{
  const auto fieldCount = MsiRecordGetFieldCount(record);
  if (fieldCount != kOwnedRmFieldCount) {
    std::puts("RM_RECORD_SHAPE_REJECTED");
    return false;
  }
  const auto path = QDir(fixtureRoot(true)).filePath(QStringLiteral("synergy.exe"));
  const auto expected = scopedHolder(context, path);
  if (!expected) {
    return false;
  }
  QStringList fields;
  // Slot 0 is MSI format metadata. Only the eight data slots describe participants.
  for (UINT field = 1; field <= fieldCount; ++field) {
    const auto value = checkedRmField(record, field);
    if (!value) {
      std::puts("RM_RECORD_READ_REJECTED");
      return false;
    }
    fields.append(*value);
  }
  std::printf(
      "RM_FIELDS_COMPARED\nRM_PID_MATCHES=%d\nRM_RM_TITLE_MATCHES=%d\n"
      "RM_FIXTURE_TITLE_MATCHES=%d\nRM_REMAINING_EMPTY=%d\n",
      fields[0] == QString::number(context.holderPid), fields[1] == *expected, fields[1] == kHolderTitle,
      std::all_of(fields.cbegin() + 2, fields.cend(), [](const QString &field) { return field.isEmpty(); })
  );
  if (WaitForSingleObject(context.holderProcess, 0) != WAIT_TIMEOUT) {
    std::puts("RM_HOLDER_IDENTITY_REJECTED");
    return false;
  }
  if (!soleOwnedRmFields(fields, *expected, context.holderPid)) {
    std::puts("RM_RECORD_IDENTITY_REJECTED");
    return false;
  }
  return true;
}

const char *recordSlot(
    MSIHANDLE record, UINT field, const QString &pid, const QString &holder, const QString &resource,
    const QString &image
)
{
  const auto value = checkedRmField(record, field);
  if (!value) {
    return "other";
  }
  const auto &text = *value;
  if (text.isEmpty()) {
    return "empty";
  }
  if (text == pid) {
    return "pid";
  }
  if (text == kHolderTitle || text == holder) {
    return "title";
  }
  // Only normalize separators for comparison with the two known paths.
  const auto path = QDir::fromNativeSeparators(text);
  if (path == resource) {
    return "resource";
  }
  if (path == image) {
    return "image";
  }
  return "other";
}

void reportRmShape(const InstallerContext &context, MSIHANDLE record)
{
  const auto resource = QDir(fixtureRoot(true)).filePath(QStringLiteral("synergy.exe"));
  const auto holder = scopedHolder(context, resource);
  if (!holder) {
    std::puts("RM_SHAPE_SCOPE_REJECTED");
    return;
  }
  constexpr UINT maxFields = 8;
  const auto count = MsiRecordGetFieldCount(record);
  const auto lastField = qMin(count, maxFields);
  const auto bucket = count <= maxFields ? QByteArray::number(count) : QByteArray("overflow");
  const auto pid = QString::number(context.holderPid);
  const auto image = QDir::fromNativeSeparators(QCoreApplication::applicationFilePath());
  QByteArray frame = "rm-shape count=" + bucket + " zero=";
  frame += recordSlot(record, 0, pid, *holder, resource, image);
  frame += " slots=";
  for (UINT field = 1; field <= maxFields; ++field) {
    if (field != 1) {
      frame += ',';
    }
    frame += field <= lastField ? recordSlot(record, field, pid, *holder, resource, image) : "omitted";
  }
  std::puts(frame.constData());
}

int CALLBACK installerGuard(void *data, UINT type, MSIHANDLE record)
{
  const auto message = type & 0xFF000000;
  if (auto *context = static_cast<InstallerContext *>(data)) {
    if (message == INSTALLMESSAGE_FILESINUSE) {
      context->sawRmRecord = true;
      std::puts(context->describeRmShape ? "RM_SHAPE_CLASSIC_FALLBACK" : "RM_SCOPE_REJECTED");
      std::fflush(stdout);
      return IDCANCEL;
    }
    if (message == INSTALLMESSAGE_RMFILESINUSE) {
      if (context->describeRmShape) {
        if (std::exchange(context->sawRmRecord, true)) {
          std::puts("RM_SHAPE_DUPLICATE");
        } else {
          reportRmShape(*context, record);
        }
        std::fflush(stdout);
        return IDCANCEL;
      }
      if (std::exchange(context->sawRmRecord, true) || !holderMatchesRecord(*context, record)) {
        std::puts("RM_SCOPE_REJECTED");
        std::fflush(stdout);
        return IDCANCEL;
      }
      if (context->error1611) {
        context->sentIdYes = true;
        std::puts("SCOPED_RM_IDYES");
        std::fflush(stdout);
        return IDYES;
      }
      context->sentIdNo = true;
      std::puts("SCOPED_RM_IDNO");
      std::fflush(stdout);
      return IDNO;
    }
    if (context->sentIdNo &&
        (message == INSTALLMESSAGE_ERROR || message == INSTALLMESSAGE_WARNING || message == INSTALLMESSAGE_USER) &&
        MsiRecordGetInteger(record, 1) == 1610) {
      std::puts("NATIVE_ERROR_1610");
      std::fflush(stdout);
      return 0;
    }
    if (context->sentIdYes &&
        (message == INSTALLMESSAGE_ERROR || message == INSTALLMESSAGE_WARNING || message == INSTALLMESSAGE_USER) &&
        MsiRecordGetInteger(record, 1) == 1611) {
      std::puts("NATIVE_ERROR_1611");
      std::fflush(stdout);
      return 0;
    }
  }
  if (message != INSTALLMESSAGE_ACTIONSTART) {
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

int installUi(const QString &package, const QString &expectedDigest, ProbeMode mode, DWORD holderPid = 0)
{
  const bool legacyRoot = mode != ProbeMode::Occupancy;
  if (!plainPath(package, false) || digest(package) != expectedDigest.toLatin1() ||
      !plainPath(fixtureRoot(legacyRoot), true) || (legacyRoot && !authoredLegacyErrors(package))) {
    return failed("candidate-input");
  }
  InstallerContext context{holderPid};
  context.describeRmShape = mode == ProbeMode::RmShape;
  context.error1611 = mode == ProbeMode::Error1611;
  if (holderPid != 0) {
    context.holderProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, holderPid);
  }
  const auto closeHolder = synergy::finally([&] {
    if (context.holderProcess) {
      CloseHandle(context.holderProcess);
    }
  });
  if (holderPid != 0 && !ownedHolderProcess(context.holderProcess)) {
    if (context.describeRmShape) {
      std::puts("RM_SHAPE_SCOPE_REJECTED");
    }
    return failed("holder-identity");
  }
  MsiSetInternalUI(INSTALLUILEVEL_FULL, nullptr);
  DWORD filter = INSTALLLOGMODE_ACTIONSTART;
  const bool guardRm = mode != ProbeMode::Occupancy;
  if (guardRm) {
    filter |= INSTALLLOGMODE_RMFILESINUSE | INSTALLLOGMODE_FILESINUSE;
  }
  if ((mode == ProbeMode::Error1610 || mode == ProbeMode::Error1611) && holderPid != 0) {
    filter |= INSTALLLOGMODE_ERROR | INSTALLLOGMODE_WARNING | INSTALLLOGMODE_USER;
  }
  if (MsiSetExternalUIRecord(installerGuard, filter, guardRm ? &context : nullptr, nullptr) != ERROR_SUCCESS) {
    return failed("transaction-guard");
  }
  const auto properties = QStringLiteral("REBOOT=ReallySuppress INSTALL_ROOT=\"%1\"")
                              .arg(QDir::toNativeSeparators(fixtureRoot(legacyRoot)))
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

QByteArray validatedRmShape(const QByteArray &output)
{
  const auto value = QStringLiteral("(?:empty|pid|title|resource|image|other)");
  const auto slot = QStringLiteral("(?:omitted|empty|pid|title|resource|image|other)");
  const QRegularExpression frame(
      QStringLiteral(R"(\Arm-shape count=([0-8]|overflow) zero=%1 slots=(%2(?:,%2){7})\z)").arg(value, slot)
  );
  QByteArray shape;
  for (auto line : output.split('\n')) {
    if (line.endsWith('\r')) {
      line.chop(1);
    }
    if (line == "RM_SHAPE_DUPLICATE" || line == "RM_SHAPE_SCOPE_REJECTED") {
      return {};
    }
    if (!line.startsWith("rm-shape")) {
      continue;
    }
    if (!shape.isEmpty() || line.size() > 128) {
      return {};
    }
    const auto match = frame.match(QString::fromLatin1(line));
    if (!match.hasMatch()) {
      return {};
    }
    const auto count = match.captured(1);
    const auto present = count == QStringLiteral("overflow") ? 8 : count.toInt();
    const auto fields = match.captured(2).split(u',');
    for (qsizetype field = 0; field < fields.size(); ++field) {
      if ((fields[field] == QStringLiteral("omitted")) != (field >= present)) {
        return {};
      }
    }
    shape = line;
  }
  return shape;
}

QStringList installerArguments(const QString &package, const QString &digest, ProbeMode mode, DWORD holderPid)
{
  QStringList result{QStringLiteral("--install-ui"), package, digest};
  if (mode == ProbeMode::Error1610) {
    result.append(QStringLiteral("--error-1610"));
  } else if (mode == ProbeMode::Error1611) {
    result.append(QStringLiteral("--error-1611"));
  } else if (mode == ProbeMode::RmShape) {
    result.append(QStringLiteral("--rm-shape"));
  }
  if (mode != ProbeMode::Occupancy && holderPid != 0) {
    result.append(QString::number(holderPid));
  }
  return result;
}

bool runInstaller(
    const QString &package, const QString &expectedDigest, const QString &holder, bool guardControl, ProbeMode mode,
    DWORD holderPid = 0
)
{
  const bool error1610 = mode == ProbeMode::Error1610;
  const bool error1611 = mode == ProbeMode::Error1611;
  const bool describeRmShape = mode == ProbeMode::RmShape;
  QProcess installer;
  installer.start(
      QCoreApplication::applicationFilePath(), installerArguments(package, expectedDigest, mode, holderPid)
  );
  if (!installer.waitForStarted(5000)) {
    return false;
  }
  const auto pid = static_cast<DWORD>(installer.processId());
  QElapsedTimer timeout;
  timeout.start();
  const qint64 timeout_ms = error1611 ? 110000 : 55000;
  int phase = 0;
  bool sawOwnedWindow = false;
  bool sawOccupancy = false;
  bool sawError1610 = false;
  bool sawError1611 = false;
  QByteArray output;
  bool cancelQueued = false;
  bool confirmationQueued = false;
  bool finishQueued = false;
  WindowSet windows{pid};
  while (installer.state() != QProcess::NotRunning && timeout.elapsed() < timeout_ms) {
    output += installer.readAllStandardOutput();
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
      } else if (!cancelQueued && !guardControl && error1610 && output.contains("NATIVE_ERROR_1610") &&
                 hasControl(dialog, text, kError1610)) {
        sawError1610 = true;
        cancelQueued = queueClick(dialog, QStringLiteral(u"否(&N)")) || queueClick(dialog, QStringLiteral(u"取消"));
      } else if (!cancelQueued && !guardControl && error1611 && output.contains("NATIVE_ERROR_1611") &&
                 hasControl(dialog, text, kError1611)) {
        sawError1611 = true;
        cancelQueued = queueClick(dialog, QStringLiteral(u"否(&N)")) || queueClick(dialog, QStringLiteral(u"取消"));
      } else if (!cancelQueued && !guardControl && mode == ProbeMode::Occupancy &&
                 isExpectedOccupancy(dialog, holder)) {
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
  output += installer.readAllStandardOutput();
  if (describeRmShape) {
    const auto shape = validatedRmShape(output);
    const bool guardSeen = output.contains("TRANSACTION_GUARD");
    const bool scopeRejected = output.contains("RM_SHAPE_SCOPE_REJECTED");
    const bool duplicate = output.contains("RM_SHAPE_DUPLICATE");
    const bool classicFallback = output.contains("RM_SHAPE_CLASSIC_FALLBACK");
    const bool safeExit = exited && installer.exitStatus() == QProcess::NormalExit && installer.exitCode() == 0 &&
                          !output.contains("UNEXPECTED_TRANSACTION_ACTION") && !output.contains("SCOPED_RM_IDNO");
    const auto lines = output.split('\n');
    const bool cancelled = lines.contains("INSTALLER_EXIT 1602") || lines.contains("INSTALLER_EXIT 1602\r");
    if (safeExit && cancelled && !guardSeen && !shape.isEmpty() && !guardControl && !classicFallback) {
      std::puts(shape.constData());
    }
    std::printf(
        "rm-shape-status guard_control=%d guard_seen=%d scope_rejected=%d duplicate=%d "
        "classic_fallback=%d installer_cancelled=%d safe_exit=%d\n",
        guardControl, guardSeen, scopeRejected, duplicate, classicFallback, cancelled, safeExit
    );
    return safeExit && cancelled && !scopeRejected && !duplicate && !classicFallback &&
           (guardControl ? guardSeen && shape.isEmpty() : !guardSeen && !shape.isEmpty());
  }
  if (error1611 && !guardControl) {
    std::printf(
        "error-1611: scope_rejected=%d holder_identity_rejected=%d holder_scope_rejected=%d "
        "record_shape_rejected=%d record_read_rejected=%d record_identity_rejected=%d idyes_sent=%d "
        "native_1611=%d chinese_error=%d\n",
        output.contains("RM_SCOPE_REJECTED"), output.contains("RM_HOLDER_IDENTITY_REJECTED"),
        output.contains("RM_HOLDER_SCOPE_REJECTED"), output.contains("RM_RECORD_SHAPE_REJECTED"),
        output.contains("RM_RECORD_READ_REJECTED"), output.contains("RM_RECORD_IDENTITY_REJECTED"),
        output.contains("SCOPED_RM_IDYES"), output.contains("NATIVE_ERROR_1611"), sawError1611
    );
  }
  if (error1610 && !guardControl) {
    std::printf(
        "error-1610: scope_rejected=%d holder_identity_rejected=%d holder_scope_rejected=%d "
        "record_shape_rejected=%d record_read_rejected=%d record_identity_rejected=%d idno_sent=%d "
        "native_1610=%d chinese_error=%d\n",
        output.contains("RM_SCOPE_REJECTED"), output.contains("RM_HOLDER_IDENTITY_REJECTED"),
        output.contains("RM_HOLDER_SCOPE_REJECTED"), output.contains("RM_RECORD_SHAPE_REJECTED"),
        output.contains("RM_RECORD_READ_REJECTED"), output.contains("RM_RECORD_IDENTITY_REJECTED"),
        output.contains("SCOPED_RM_IDNO"), output.contains("NATIVE_ERROR_1610"), sawError1610
    );
    if (output.contains("RM_FIELDS_COMPARED")) {
      std::printf(
          "record_pid_matches=%d record_rm_title_matches=%d record_fixture_title_matches=%d "
          "record_remaining_empty=%d\n",
          output.contains("RM_PID_MATCHES=1"), output.contains("RM_RM_TITLE_MATCHES=1"),
          output.contains("RM_FIXTURE_TITLE_MATCHES=1"), output.contains("RM_REMAINING_EMPTY=1")
      );
    }
  }
  std::printf(
      "%s: owned_window=%d owned_visible=%d installer_class=%d exact_title=%d chinese_occupancy=%d "
      "cancel_queued=%d confirmation_queued=%d installer_exited=%d guard_seen=%d\n",
      guardControl ? "control" : "occupancy", sawOwnedWindow, windows.sawVisible, windows.sawClass, windows.sawTitle,
      sawOccupancy, cancelQueued, confirmationQueued, exited, output.contains("TRANSACTION_GUARD")
  );
  return exited && installer.exitStatus() == QProcess::NormalExit && installer.exitCode() == 0 &&
         output.contains("INSTALLER_EXIT 1602") && !output.contains("UNEXPECTED_TRANSACTION_ACTION") &&
         (guardControl ? output.contains("TRANSACTION_GUARD") : cancelQueued && !output.contains("TRANSACTION_GUARD")
         ) &&
         (!error1610 ||
          (!output.contains("RM_SCOPE_REJECTED") &&
           (guardControl ? !output.contains("SCOPED_RM_IDNO") : sawError1610 && output.contains("SCOPED_RM_IDNO")))) &&
         (!error1611 ||
          (!output.contains("RM_SCOPE_REJECTED") &&
           (guardControl ? !output.contains("SCOPED_RM_IDYES") : sawError1611 && output.contains("SCOPED_RM_IDYES"))));
}

} // namespace

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  const auto args = app.arguments();
  if (!activeConsole()) {
    return failed("disposable-active-console");
  }
  if (args.size() == 3 && (args[1] == QStringLiteral("--hold") || args[1] == QStringLiteral("--hold-1610") ||
                           args[1] == QStringLiteral("--hold-1611"))) {
    return holdFile(args[2], args[1] != QStringLiteral("--hold"), args[1] == QStringLiteral("--hold-1611"));
  }
  const QRegularExpression sha256(QStringLiteral("^[0-9a-f]{64}$"));
  if (args.size() < 4 || !sha256.match(args[3]).hasMatch()) {
    return failed("arguments");
  }
  if (args[1] == QStringLiteral("--install-ui")) {
    const auto option = args.value(4);
    if (args.size() == 4) {
      return installUi(args[2], args[3], ProbeMode::Occupancy);
    }
    const bool describeRmShape = option == QStringLiteral("--rm-shape");
    if (describeRmShape || option == QStringLiteral("--error-1610") || option == QStringLiteral("--error-1611")) {
      const auto mode = describeRmShape
                            ? ProbeMode::RmShape
                            : (option == QStringLiteral("--error-1610") ? ProbeMode::Error1610 : ProbeMode::Error1611);
      if (args.size() == 5) {
        return installUi(args[2], args[3], mode);
      }
      if (args.size() == 6) {
        bool validPid = false;
        const auto pid = args[5].toUInt(&validPid);
        if (validPid && pid != 0) {
          return installUi(args[2], args[3], mode, pid);
        }
      }
    }
    return failed("arguments");
  }
  const bool describeRmShape = args[1] == QStringLiteral("--disposable-rm-shape");
  const bool error1610 = args[1] == QStringLiteral("--disposable-1610");
  const bool error1611 = args[1] == QStringLiteral("--disposable-1611");
  const bool legacyRoot = describeRmShape || error1610 || error1611;
  const auto mode =
      describeRmShape ? ProbeMode::RmShape
                      : (error1610 ? ProbeMode::Error1610 : (error1611 ? ProbeMode::Error1611 : ProbeMode::Occupancy));
  if (args.size() != 4 || (args[1] != QStringLiteral("--disposable") && !legacyRoot) || !plainPath(args[2], false) ||
      digest(args[2]) != args[3].toLatin1() || !plainPath(fixtureRoot(legacyRoot), true) ||
      (legacyRoot && !authoredLegacyErrors(args[2]))) {
    return failed("scope");
  }
  const auto oldGui = QDir(fixtureRoot(legacyRoot)).filePath(QStringLiteral("synergy.exe"));
  const auto oldHash = digest(oldGui);
  if (!plainPath(oldGui, false) || oldHash.isEmpty()) {
    return failed("legacy-file");
  }
  if (!runInstaller(args[2], args[3], {}, true, mode) || digest(oldGui) != oldHash) {
    return failed("transaction-guard-control");
  }
  QProcess holder;
  holder.start(
      QCoreApplication::applicationFilePath(),
      {error1611 ? QStringLiteral("--hold-1611")
                 : (legacyRoot ? QStringLiteral("--hold-1610") : QStringLiteral("--hold")),
       oldGui}
  );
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
  const auto holderPid = static_cast<DWORD>(holder.processId());
  const auto visibleName = registeredHolder(oldGui, holderPid);
  if (!visibleName) {
    return failed("restart-manager-holder");
  }
  if (!runInstaller(args[2], args[3], *visibleName, false, mode, legacyRoot ? holderPid : 0) ||
      digest(oldGui) != oldHash) {
    return failed("occupancy-dialog-or-cancellation");
  }
  if (holder.waitForFinished(0) || !stopHolder()) {
    return failed("holder-cleanup");
  }
  if (describeRmShape) {
    std::puts("PASS: bounded native RM record shape and cancellation");
    return 0;
  }
  std::puts(
      error1611 ? "PASS: exact Chinese MSI error 1611 and cancellation"
                : (error1610 ? "PASS: exact Chinese MSI error 1610 and cancellation"
                             : "PASS: owned Chinese Windows Installer occupancy list and cancellation")
  );
  return 0;
}
