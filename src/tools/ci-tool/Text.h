/* SPDX-License-Identifier: MIT */

// 小工具：文件读取、路径处理、字符串处理。
//
// CI 工具要能在 Linux、macOS、Windows 上跑同一套逻辑，所以路径一律按
// std::filesystem 处理，文件按二进制读，换行判断同时接受 CRLF 与 LF。

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace synergy::ci {

namespace fs = std::filesystem;

// 读整个文件。失败返回空 optional，不抛异常。
std::optional<std::string> readFile(const fs::path &path);

// 写文件（覆盖）。失败返回 false。
bool writeFile(const fs::path &path, std::string_view content);

// 按行切分，同时接受 LF 与 CRLF。末尾换行不产生空行。
std::vector<std::string> splitLines(std::string_view text);

// 去掉首尾空白（空格、制表、CR、LF）。
std::string_view trim(std::string_view text);

// 转小写（只处理 ASCII，够用于扩展名与配置名）。
std::string toLower(std::string_view text);

// 转大写（同上，只处理 ASCII）。
std::string toUpper(std::string_view text);

// 是否以 suffix 结尾。
bool endsWith(std::string_view text, std::string_view suffix);

// 是否以 prefix 开头。
bool startsWith(std::string_view text, std::string_view prefix);

// 是否为合法 UTF-8 字节序列（不接受代理区与超长编码）。
bool isValidUtf8(std::string_view text);

// 输入是否只含 ASCII。
bool isAscii(std::string_view text);

// 把参数拼成一行给人看的用法说明。
std::string joinArgs(const std::vector<std::string> &args, std::size_t from);

// 仓库根：从可执行文件位置向上找带 vcpkg.json 的目录。
// 找不到时返回当前工作目录。
fs::path repositoryRoot();

}  // namespace synergy::ci
