/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */

#pragma once

#include <array>
#include <cstdint>
#include <optional>

class QFile;

namespace synergy::platform {
struct FileIdentity
{
  std::uint64_t volume;
  std::array<std::uint64_t, 2> id;

  bool operator==(const FileIdentity &) const = default;
};

std::optional<FileIdentity> fileIdentity(const QFile &file);
} // namespace synergy::platform
