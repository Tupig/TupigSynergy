/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#include "platform/FileIdentity.h"

#include <QFile>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstring>
#include <io.h>

namespace synergy::platform {
std::optional<FileIdentity> fileIdentity(const QFile &file)
{
  const int descriptor = file.handle();
  if (descriptor < 0)
    return std::nullopt;
  const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(descriptor));
  if (handle == INVALID_HANDLE_VALUE)
    return std::nullopt;

  FILE_ID_INFO info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
    FileIdentity identity{info.VolumeSerialNumber, {}};
    static_assert(sizeof(identity.id) == sizeof(info.FileId.Identifier));
    std::memcpy(identity.id.data(), info.FileId.Identifier, sizeof(identity.id));
    return identity;
  }

  BY_HANDLE_FILE_INFORMATION fallback{};
  if (!GetFileInformationByHandle(handle, &fallback))
    return std::nullopt;
  const auto index = (static_cast<std::uint64_t>(fallback.nFileIndexHigh) << 32) | fallback.nFileIndexLow;
  return FileIdentity{fallback.dwVolumeSerialNumber, {index, 0}};
}
} // namespace synergy::platform
