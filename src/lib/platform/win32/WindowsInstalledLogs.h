/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */
#pragma once

#include <QString>

namespace synergy::platform {

//! 仅当可执行文件位于带有效标记的 MSI 布局内时为真。
bool isWindowsMsiLayout();

//! 返回受保护的已安装日志目录，取不到时返回空。
//! 服务端调用方拿到 logs/service；账号调用方拿到 logs/accounts/<SID>。
QString windowsInstalledLogDirectory(bool forService);

//! 返回 logs/server 或 logs/client 下属于当前账号的私有目录。
QString windowsInstalledCoreLogDirectory(bool server);

} // namespace synergy::platform
