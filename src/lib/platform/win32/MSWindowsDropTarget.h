/*
 * Synergy -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 TuPig
 * SPDX-FileCopyrightText: (C) 2014 - 2016 Symless Ltd.
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <oleidl.h>

//! OLE 放置目标，通过 Win32DropData 抓取 `CF_HDROP` 里的路径。
/*!
从 5365e34f0 删掉的骨架恢复而来，但遍历 CF_HDROP 的逻辑放在 Win32DropData
里：本类只负责 COM 部分（`IDropTarget` / `IUnknown`），把锁定的内存块交给
已测试的解析器。

`DragEnter` 记录路径；`Drop` 接受复制效果，所以真实拖到我们窗口上也能工作。
旧的「Esc + 伪造鼠标抬起」抓取手法特意没有恢复。
*/
class MSWindowsDropTarget final : public IDropTarget
{
public:
  MSWindowsDropTarget();
  ~MSWindowsDropTarget() = default;

  // IUnknown
  HRESULT __stdcall QueryInterface(REFIID iid, void **object) override;
  ULONG __stdcall AddRef() override;
  ULONG __stdcall Release() override;

  // IDropTarget
  HRESULT __stdcall DragEnter(IDataObject *dataObject, DWORD keyState, POINTL point, DWORD *effect) override;
  HRESULT __stdcall DragOver(DWORD keyState, POINTL point, DWORD *effect) override;
  HRESULT __stdcall DragLeave() override;
  HRESULT __stdcall Drop(IDataObject *dataObject, DWORD keyState, POINTL point, DWORD *effect) override;

  //! 最近一次携带 CF_HDROP 的 DragEnter/Drop 抓到的路径。
  [[nodiscard]] const std::vector<std::string> &draggingPaths() const;

  //! 清空已抓取的路径（例如传输已经消费掉它们之后）。
  void clearDraggingPaths();

  //! 当前拖拽是否提供 CF_HDROP。
  [[nodiscard]] bool allowDrop() const;

private:
  bool queryDataObject(IDataObject *dataObject) const;
  void capturePaths(IDataObject *dataObject);

  long m_refCount = 1;
  bool m_allowDrop = false;
  std::vector<std::string> m_draggingPaths;
};
