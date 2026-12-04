/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#include "platform/FileIdentity.h"

#include <QFile>
#include <sys/stat.h>

namespace synergy::platform {
std::optional<FileIdentity> fileIdentity(const QFile &file)
{
  struct stat info{};
  if (::fstat(file.handle(), &info) != 0)
    return std::nullopt;
  return FileIdentity{static_cast<std::uint64_t>(info.st_dev), {static_cast<std::uint64_t>(info.st_ino), 0}};
}
} // namespace synergy::platform
