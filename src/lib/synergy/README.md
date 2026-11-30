# synergy/ — 应用库（App Library）+ TuPig 叠加层

> **English** below / 中文见下

## English

This directory is the **application library** (CMake target name: `app`, see
`CMakeLists.txt` → `set(lib_name app)`). Despite the directory being named
`synergy` (the project name), it is not a catch-all: it owns the runtime that ties
the lower-level libraries (`arch`, `base`, `client`, `common`, `io`, `mt`, `net`,
`platform`, `server`) into a running keyboard/mouse-sharing application.

| Subdirectory | Responsibility |
|---|---|
| `core/` | `App` / `ClientApp` / `ServerApp` lifecycle, settings, exceptions |
| `clipboard/` | Clipboard model and chunking (`IClipboard`, `ClipboardChunk`) |
| `input/` | Key map, key state, input validation, keyboard layout |
| `protocol/` | Wire protocol: chunks, file transfer, packet filtering, message types |
| `screen/` | Screen interfaces (`IScreen`, `IPrimaryScreen`, `IPlatformScreen`) |
| `ipc/` | Core/daemon IPC servers |
| `gui/` | **TuPig overlay**: settings hooks, branded widgets, test helpers |
| `hooks/` | `gui_hook.h` — the `SYNERGY_EXTRA_HEADER` include point |
| `win32/`, `unix/` | Platform-specific `AppUtil` implementations |

### Why `gui/` exists here **and** in `src/lib/gui/`

`src/lib/gui/` is the **upstream GUI framework** (main window, dialogs, widgets,
update flow — 142 files). `src/lib/synergy/gui/` is the **TuPig overlay**
(settings migration, feature handlers, branded helpers — 14 files). The overlay is
built as the `synergy-gui` static sub-library and linked into the `gui` target
through `src/lib/CMakeLists.txt`. Splitting them keeps upstream diffs importable:
TuPig-only code stays in the overlay instead of editing upstream files in place.

## 中文

本目录是**应用库**（CMake target 名：`app`，见 `CMakeLists.txt` 的 `set(lib_name app)`）。
目录虽然叫 `synergy`（与项目同名），但不是杂物堆：它负责把底层库
（`arch`、`base`、`client`、`common`、`io`、`mt`、`net`、`platform`、`server`）
组装成一个能跑的键鼠共享应用。

| 子目录 | 职责 |
|---|---|
| `core/` | `App` / `ClientApp` / `ServerApp` 生命周期、设置、异常 |
| `clipboard/` | 剪贴板模型与分块（`IClipboard`、`ClipboardChunk`） |
| `input/` | 按键映射、按键状态、输入校验、键盘布局 |
| `protocol/` | 线协议：分块、文件传输、包过滤、消息类型 |
| `screen/` | 屏幕接口（`IScreen`、`IPrimaryScreen`、`IPlatformScreen`） |
| `ipc/` | core/daemon 的 IPC 服务 |
| `gui/` | **TuPig 叠加层**：设置钩子、品牌控件、测试辅助 |
| `hooks/` | `gui_hook.h` —— `SYNERGY_EXTRA_HEADER` 的包含点 |
| `win32/`、`unix/` | 平台相关的 `AppUtil` 实现 |

### 为什么 `gui/` 在 `src/lib/gui/` 和这里都有

`src/lib/gui/` 是**上游 GUI 框架**（主窗口、对话框、控件、更新流程——142 个文件）；
`src/lib/synergy/gui/` 是 **TuPig 叠加层**（设置迁移、功能处理、品牌辅助——14 个文件）。
叠加层编译成 `synergy-gui` 静态子库，经 `src/lib/CMakeLists.txt` 链进 `gui` target。
分开是为了让上游 diff 能合入：TuPig 专有代码放在叠加层，不去原地改上游文件。
