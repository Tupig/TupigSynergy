/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <cstddef>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

namespace synergy::win32 {

//! 从 `CF_HDROP` 内存块里读出文件路径。
/*!
Windows 把拖进来的文件列表交给放置目标的，是一个装着 `DROPFILES` 表头、后面紧跟
路径的 `HGLOBAL`：从块首偏移 `pFiles` 字节处开始，是一串以 NUL 结尾的字符串，末尾
再加一个 NUL 收尾。`fWide` 指明这些字符串是 UTF-16（常见情况）还是 ANSI。
*
把它和 OLE 那套管线分开，才方便测试：输入就是一串字节，单元测试可以自己合成内存
块——包括格式错误的——不需要真实拖拽，也不需要 `IDataObject`。
*
有意比它替换掉的实现更严格，那份实现在上游 5365e34f0 里被删掉了。老版本用
`wcslen` 遍历列表（无边界——块短一点或对方恶意构造就会读越界），从不检查
`GlobalLock`，还用 `wcstombs` 转换，而后者依赖区域设置，当前代码页之外的路径一律
被弄坏——非 ASCII 文件名到手就是乱码。
*
\param data 已锁定的内存块，不能为空
\param size 内存块的字节大小，即句柄的 `GlobalSize()`
eturn 按顺序找到的路径。块太小装不下表头、`pFiles` 指向块外，或者没有一条完整
路径时，返回空。
*/
std::vector<std::string> readDropFilePaths(const void *data, std::size_t size);

//! 为给定的 UTF-8 路径构造一个宽字符（`fWide=TRUE`）`DROPFILES` 块。
/*!
\p paths 为空，或任一路径无法转成 UTF-16 时，返回空 vector。这个块既可用于单元
测试，也可以塞进 `HGLOBAL` 供 `CF_HDROP` 使用。
*/
std::vector<unsigned char> buildDropFileBlock(const std::vector<std::string> &utf8Paths);

//! 分配一个可移动的 `HGLOBAL`，存放 `buildDropFileBlock(utf8Paths)`。
/*!
调用方拥有该句柄，必须用 `GlobalFree` 释放（或通过 `STGMEDIUM` 交给 OLE，
成功时由 OLE 接管）。失败时返回 `nullptr`。
*/
HGLOBAL createDropFilesHGlobal(const std::vector<std::string> &utf8Paths);

//! 在当前光标位置开始拖放指定文件，使用 OLE 复制效果。
/*!
一直等到用户放下文件或取消。`DoDragDrop` 返回 `DRAGDROP_S_DROP` 时返回 true。
要求当前线程已初始化 COM/OLE（就像 `MSWindowsScreen` 为 `RegisterDragDrop` 做的那样）。
*/
bool startDraggingFiles(const std::vector<std::string> &utf8Paths);

} // namespace synergy::win32
