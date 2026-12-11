# 配置参考

### 配置文件位置

配置文件名来自应用名（`kAppName`）。正常构建中该名字是 `TuPig Synergy`，所以文件是 `TuPig Synergy.conf`，不是 `Synergy.conf`。目录名相同。

Windows 上，`<安装目录>/settings/TuPig Synergy.conf` 或随包交付的 `<安装目录>/settings/synergy.portable` 标记任一存在时进入便携模式，配置文件由应用在首次运行时创建；因此解压新版便携包不会覆盖该文件。否则使用下面第一个已经存在的文件；两个都不存在时创建用户文件：

1. `%APPDATA%\TuPig Synergy\TuPig Synergy.conf`
2. `<系统盘>\ProgramData\TuPig Synergy\TuPig Synergy.conf`

`QSettingsProxy` 只在完全没有文件路径时才读注册表 `HKCU\Software\TuPig Synergy\TuPig Synergy`。

Linux 与 macOS 上，若设置了 `XDG_CONFIG_HOME`，即使文件还不存在也使用 `$XDG_CONFIG_HOME/TuPig Synergy/TuPig Synergy.conf`。未设置该变量时，使用下面第一个已存在的路径，否则创建用户路径。

#### Linux
1. `~/.config/TuPig Synergy/TuPig Synergy.conf`
2. `/etc/TuPig Synergy/TuPig Synergy.conf`

#### macOS
1. `~/Library/TuPig Synergy/TuPig Synergy.conf`
2. `/Library/TuPig Synergy/TuPig Synergy.conf`

证书和日志放在所选配置文件旁边。

`gui/windowGeometry` 不存在该文件中：它位于独立的状态文件
`<状态目录>/TuPig Synergy.state`（见 `Settings::m_stateKeys`）。

---

### 文件格式

INI 风格，节与键值对：

```ini
[section]
key=value
```

注释以 `#` 或 `;` 开头。仅写入非默认值。

---

### GUI 配置节

#### `[client]` — 客户端模式

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `dynamicConnectionInterval` | bool | `false` | 重连指数退避 |
| `languageSync` | bool | `true` | 从服务端同步键盘布局 |
| `remoteHost` | string | — | 逗号分隔主机列表 |
| `yScrollScale` | float | `1.0` | 垂直滚动缩放 (0.1–10.0) |
| `xScrollScale` | float | `1.0` | 水平滚动缩放 (0.1–10.0) |
| `invertYScroll` | bool | `false` | 反转垂直滚动 |
| `invertXScroll` | bool | `false` | 反转水平滚动 |
| `xdpRestoreToken` | UUID | — | XDG Portal 恢复令牌 |

#### `[core]` — 通用选项

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `coreMode` | int | `0` | `0`=无, `1`=客户端, `2`=服务端 |
| `display` | int | 自动 | X11 显示编号 (Linux) |
| `interface` | IP | 自动 | 留空时每次启动监听都挑选一个当前本机 IP，无可用地址时使用回环地址。显式 IP 保持固定。`0.0.0.0` 和 `::` 表示通配绑定，客户端应使用可达的服务端 IP。 |
| `lastVersion` | string | — | 上次运行版本 |
| `port` | int | `22211` | TCP 端口 |
| `preventSleep` | bool | `false` | 阻止系统休眠 |
| `processMode` | int | 已安装的 Windows 为 `0`，其余为 `1` | `0`=服务，`1`=桌面 |
| `computerName` | string | 主机名 | 唯一计算机标识 |
| `useHooks` | bool | `true` | Windows: 钩子 vs 原始输入 |
| `language` | 语言区域代码 | 空 = 系统默认 | 首选项提供 English（`en`）和简体中文（`zh_CN`）。留空时，中文系统使用简体中文，其它系统使用英文。旧版中文值按简体中文处理，其它旧值按英文处理。主动选择语言并保存会覆盖系统默认值。 |
| `enableEnterCommand` | bool | `false` | 进屏时运行命令 |
| `enterCommand` | string | — | 进屏执行命令 |
| `enableExitCommand` | bool | `false` | 离屏时运行命令 |
| `exitCommand` | string | — | 离屏执行命令 |

> 如果配置为空或保留旧值，首选项会直接显示当前对应的语言。只保存其它首选项时保留原语言值。
> 恢复默认值并保存后，清空语言设置并按系统语言决定界面语言。

#### `[daemon]` — Windows 守护进程

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `configFile` | path | — | 守护进程启动核心时使用的核心配置文件 |
| `elevate` | bool | 非便携模式为 `true` | 以提升权限运行 (UAC)。便携模式默认为 `false` |
| `logFile` | path | — | 守护进程日志文件 |
| `logLevel` | string | — | 日志详细程度 |

#### `[gui]` — GUI 行为

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `autoHide` | bool | `false` | 启动时隐藏窗口 |
| `checkForUpdates` | bool | `true` | 启动后检查 GitHub Release 是否有新版本 |
| `closeReminder` | bool | `true` | 显示"后台运行"提醒 |
| `closeToTray` | bool | `true` | 关闭窗口最小化到托盘 |
| `ignoreMissingKeyboardLayouts` | bool | `false` | 抑制缺失键盘布局的警告 |
| `logExpanded` | bool | `true` | 默认展开日志面板 |
| `showVersionInTitle` | bool | `false` | 标题栏显示版本 |
| `shownFirstConnectedMessage` | bool | `false` | 首次连接提示已显示 |
| `shownServerFirstStartMessage` | bool | `false` | 服务端启动提示已显示 |
| `startCoreWithGui` | bool | `false` | GUI 启动时自动启动核心 |
| `symbolicTrayIcon` | bool | `true` | 单色托盘图标 |
| `windowGeometry` | QRect | — | 保存窗口位置/大小（存于状态文件） |

#### `[log]` — 日志

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `file` | path | — | 日志文件路径 |
| `level` | enum | `INFO` | `FATAL`, `ERROR`, `WARNING`, `INFO`, `DEBUG`, `VERBOSE` |
| `toFile` | bool | `false` | 写入文件 |
| `guiDebug` | bool | `false` | 包含 GUI 内部调试 |

#### `[security]` — TLS/安全

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `checkPeerFingerprints` | bool | `true` | 旧设置。使用 TLS 时，始终要求双方校验证书指纹。 |
| `certificate` | path | — | TLS 证书文件 |
| `keySize` | int | `2048` | `2048` 或 `4096` |
| `tlsEnabled` | bool | `true` | 启用 TLS 加密 |
| `blockedKeyCombos` | list | `0xEFFF:0x0006` | 要拦截的键组合，格式 `key[:mask]`。默认拦截 Ctrl+Alt+Delete。列表为空则不拦截 |

#### `[fileTransfer]` — 拖拽文件传输

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `enabled` | bool | `false` | 是否接受服务端推送的文件 |
| `dropDirectory` | path | — | 接收文件的落盘目录；为空则拒绝所有传输 |
| `maxFileSizeMb` | int | `64` | 单个文件大小上限 |
| `maxFileCount` | int | `32` | 单次拖拽的文件数上限 |

> **默认关闭。** 启用后服务端可向本机写入文件，故采用显式启用。开启时，每个文件名
> 都会被归约为单一安全文件名 —— 路径穿越（`../`）、绝对路径、盘符、控制字符、
> Windows 保留设备名与过长名一律**拒绝**而非就地修正，其内容也被丢弃，不会以替换名
> 写入。写入先落暂存文件再改名；目标已存在时改名失败，Windows 上也一样，并改用
> `name (1).ext`。线路上的文件名是 UTF-8，落盘时保持这个名字。
> 声明大小、文件数与累计总量均受限。

#### `[server]` — 服务端模式

| 键 | 类型 | 默认值 | 说明 |
|-----|------|--------|------|
| `clipboardSize` | int | `3` | 剪贴板传输大小上限（MiB） |
| `externalConfig` | bool | `false` | 使用外部服务端配置文件 |
| `externalConfigFile` | path | — | 服务端配置文件路径 |
| `protocol` | enum | `synergy` | `synergy` 或 `barrier` |
| `xdpRestoreToken` | UUID | — | XDG Portal 恢复令牌 |

#### `[internalConfig]` — 服务端布局（GUI 生成）

复杂嵌套结构定义屏幕拓扑。详见下方 **服务端配置**。

---

### 服务端配置 (文本格式)

供 `synergy-core -c config.conf` 使用。由 GUI 的 `[internalConfig]` 导出。

#### 语法

```ini
section: name
    arg = value
end
```

节：`screens`、`aliases`、`links`、`options`

---

#### `screens` — 计算机定义

```ini
section: screens
    my-desktop:
        halfDuplexCapsLock = false
        halfDuplexNumLock = false
    laptop:
        meta = alt
    workstation:
end
```

**屏幕选项：**

| 选项 | 类型 | 说明 |
|------|------|------|
| `halfDuplexCapsLock` | bool | CapsLock 不发送按下+释放 |
| `halfDuplexNumLock` | bool | NumLock 不发送按下+释放 |
| `halfDuplexScrollLock` | bool | ScrollLock 不发送按下+释放 |
| `xtestIsXineramaUnaware` | bool | XTest+Xinerama 兼容 |
| `preserveFocus` | bool | 切屏不丢焦点 |
| `switchCorners` | corners | 角落禁用切屏 |
| `switchCornerSize` | int | 角落热区像素 |
| `shift` / `ctrl` / `alt` / `meta` / `super` | modifier | 修饰键重映射 |

---

#### `aliases` — 主机名别名

```ini
section: aliases
    my-desktop:
        desktop.local
        desktop.office.lan
    laptop:
        laptop.home
end
```

客户端可用规范名或任意别名连接。

---

#### `links` — 屏幕拓扑

```ini
section: links
    my-desktop:
        right = laptop
        up(50,100) = workstation(0,50)
    laptop:
        left = my-desktop
    workstation:
        down = my-desktop
end
```

**链接语法：**
```
{方向}[(起,止)] = 目标[(起,止)]
```

- 方向：`left`、`right`、`up`、`down`
- 范围：`(起,止)` 百分比 (0–100)
- `起` = 上/左边缘，`止` = 下/右边缘

**示例**：`right(0,50) = laptop(50,100)` — 我的右边缘上半段 → laptop 左边缘下半段

---

#### `options` — 全局选项

```ini
section: options
    heartbeat = 5000
    switchDelay = 250
    switchDoubleTap = 250
    switchCornerSize = 6
    relativeMouseMoves = false
    clipboardSharing = true
    clipboardSharingSize = 1024
    win32KeepForeground = true
end
```

| 选项 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `heartbeat` | ms | `5000` | 保活间隔 |
| `switchDelay` | ms | `250` | 边缘停留延迟 |
| `switchDoubleTap` | ms | `250` | 双击边缘切屏 |
| `switchCornerSize` | px | `6` | 角落热区大小 |
| `relativeMouseMoves` | bool | `false` | 锁定时相对移动 |
| `clipboardSharing` | bool | `true` | 启用剪贴板同步 |
| `clipboardSharingSize` | KB | `1024` | 最大剪贴板传输 |
| `win32KeepForeground` | bool | `true` | 切屏抢占焦点 (Windows) |

---

### 热键动作 (`keystroke`, `mousebutton`)

```ini
section: options
    keystroke(control+super+right) = switchInDirection(right)
    keystroke(control+super+left) = switchInDirection(left)
    keystroke(control+alt+delete) = lockCursorToScreen(toggle)
    mousebutton(middle) = switchInDirection(right); switchInDirection(left)
end
```

**动作语法：**
```
keystroke(修饰键+键) = 按下动作; 释放动作
```

**可用动作：**

| 动作 | 语法 | 说明 |
|------|------|------|
| 方向切屏 | `switchInDirection(dir)` | `dir` = `left`/`right`/`up`/`down` |
| 循环切屏 | `switchToNextScreen()` | 顺序切换 |
| 指定屏幕 | `switchToScreen(name)` | 跳转到命名屏幕 |
| 锁定光标 | `lockCursorToScreen(mode)` | `on`/`off`/`toggle` |
| 合成按键 | `keystroke(key)` | 模拟组合键 |
| 按下/释放 | `keyDown(key)`, `keyUp(key)` | 按下/释放 |
| 鼠标按键 | `mousebutton(btn)` | 模拟鼠标按键 |
| 鼠标按下/释放 | `mouseDown(btn)`, `mouseUp(btn)` | 按下/释放 |

**键名：** 标准名 (`F1`–`F24`, `Left`, `Right`, `Space`, `Return`, `Escape`, `Tab`, `BackSpace`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Insert`, `KP_0`–`KP_9`, `KP_Add`, `KP_Subtract` 等) + Unicode `\uXXXX`。

---

### 示例：三显示器横向布局

```ini
# 物理布局：[Laptop] [Desktop] [iMac]
section: screens
    laptop:
    desktop:
    imac:
end

section: links
    desktop:
        left = laptop
        right = imac
    laptop:
        right = desktop
    imac:
        left = desktop
end

section: aliases
    laptop:
        laptop.local
    desktop:
        desktop.office
    imac:
        screen-c.local
end

section: options
    heartbeat = 5000
    switchDelay = 300
    clipboardSharing = true
    clipboardSharingSize = 2048
    keystroke(control+alt+left) = switchInDirection(left)
    keystroke(control+alt+right) = switchInDirection(right)
end
```

---

### 命令行

`server` 与 `client` 是必填的位置参数。`--settings`（`-s`）指定 INI 文件。`--new-instance` 跳过单实例检查。没有 `--debug`，也没有 `--no-daemon`。

```bat
synergy-core --help
synergy-core --version
synergy-core server
synergy-core client --settings "%APPDATA%\TuPig Synergy\TuPig Synergy.conf"
```

```bash
synergy-core --help
synergy-core --version
synergy-core server
synergy-core client --settings "$HOME/.config/TuPig Synergy/TuPig Synergy.conf"
```

Windows 使用稳定的 `synergy.exe`：默认启动界面，`--core` 启动核心，`--service` 启动服务。`--reset` 把设置恢复为默认值。

```bat
synergy.exe --version
synergy.exe --reset
synergy.exe --core --version
synergy.exe --service --version
synergy.exe --service --foreground
```

Linux 运行 `./build/bin/synergy`。macOS 运行 `build/bin/TuPig Synergy.app`。这两个平台都没有 `synergy-daemon`。

### 环境变量

`USE_LEGACY_NETWORK=1` 改用旧的套接字栈。不设置则使用默认的 Qt TLS 栈。程序不读取 `SYNERGY_PORT`、`SYNERGY_CONFIG`、`SYNERGY_LOG_LEVEL` 或 `SYNERGY_TLS_CERT`。端口、配置路径、日志级别和证书写在 INI 里，或用 `--settings` 指定文件。
