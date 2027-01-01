/* SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception */
#pragma once

#include <QString>

#include <windows.h>

namespace synergy::platform {

//! 仅当可执行文件位于带有效标记的 MSI 布局内时为真。
bool isWindowsMsiLayout();

//! 返回受保护的已安装日志目录，取不到时返回空。
//! 服务端调用方拿到 logs/service；账号调用方拿到 logs/accounts/<SID>。
QString windowsInstalledLogDirectory(bool forService);

//! 返回 logs/server 或 logs/client 下属于当前账号的私有目录。
QString windowsInstalledCoreLogDirectory(bool server);

//! 检查访问控制表是否没有向非管理主体授予写权限。
//!
//! 此函数不检查目录属主；调用方必须单独检查属主和路径。
bool hasProtectedServiceAcl(PACL acl);

//! 目录的属主是否可信。
//!
//! 服务目录要求属主是管理员；账号目录允许属主就是该账号自己。
bool trustedExistingDirectory(const QString &path, const QString &sid, bool service = false);

} // namespace synergy::platform
