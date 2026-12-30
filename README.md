# TuPig Synergy 跨平台键鼠共享

<div align="center">

![TuPig Synergy Banner](https://capsule-render.vercel.app/api?type=waving&color=gradient&customColorList=0,2,15,30&height=180&section=header&text=TuPig%20Synergy&fontSize=45&fontAlignY=35&desc=跨平台键鼠共享工具%20%7C%20Cross-platform%20Keyboard%20Mouse%20Sharing&descAlignY=55&descAlign=50)

**基于 Synergy 的分支，去掉了序列号和许可证激活。一套键盘和鼠标控制多台电脑。**  
**A fork of Synergy with serial-key and license activation removed. One keyboard and mouse control several computers.**

</div>

---

## 📊 项目状态

<div align="center">

![License](https://img.shields.io/github/license/Tupig/Tupig_synergy?style=flat-square&color=2D8CFF)
![Build](https://img.shields.io/github/actions/workflow/status/Tupig/Tupig_synergy/ci.yml?style=flat-square&label=TuPig%20Synergy)
![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20%7C%20Linux-0EA5E9?style=flat-square)
![C++](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=c%2B%2B)
![Qt](https://img.shields.io/badge/Qt-6.7%2B-41CD52?style=flat-square&logo=qt)
![CMake](https://img.shields.io/badge/CMake-3.25%2B-064F8C?style=flat-square&logo=cmake)

</div>

**本项目基于 Synergy/Deskflow，去掉了序列号校验和许可证激活，安装后即可使用。**  
**This project is based on Synergy/Deskflow. Serial-key checks and license activation are removed, so it runs after install.**

---

## ✨ 核心特性

<div align="center">

| Feature / 特性 | Description / 说明 | Status / 状态 |
|---|---|---|
| 🖱️ **Seamless Sharing / 无缝共享** | One keyboard & mouse across multiple computers / 一套键鼠控制多台电脑 | ✅ Stable / 稳定 |
| 🌐 **Cross-Platform / 跨平台** | 64-bit only: Windows x64/arm64, macOS arm64/x86_64, Linux x86_64/aarch64 / 仅 64 位 | ✅ Native / 原生 |
| 🔒 **TLS Encryption / TLS 加密** | Secure communication with OpenSSL 3.0+ / OpenSSL 3.0+ 安全通信 | ✅ Enabled / 已启用 |
| 📋 **Clipboard Sync / 剪贴板同步** | Shared clipboard across all hosts / 所有主机共享剪贴板 | ✅ Full / 完全 |
| 📁 **File Drag-Drop / 文件拖拽** | Windows + macOS implemented; Linux never was / Win/mac 已实现，Linux 从未实现 | ⚠️ Platform-dependent / 视平台而定 |
| ⌨️ **Hotkey Switching / 热键切屏** | Switch screens with a configured hotkey / 用配置好的热键切换屏幕 | ✅ Configurable / 可配置 |
| 🚫 **No License Required / 无需许可证** | No serial key and no activation / 没有序列号，也没有激活 | ✅ No expiry / 无到期 |
| 🎨 **Qt 6 interface / Qt 6 界面** | Graphical interface, Qt 6.7 or newer / 图形界面，Qt 6.7 或更新 | ✅ Included / 已包含 |

</div>

---

## 🏗️ 架构概览

<div align="center">

```mermaid
graph TB
    subgraph "User Interface / 用户界面"
        GUI[Qt6 GUI<br/>synergy]
        CLI[CLI Tools<br/>synergy-core / synergy-daemon]
    end

    subgraph "Core Libraries / 核心库"
        APP[Application Layer<br/>app, common]
        SYNERGY[Synergy Core<br/>core, clipboard, input, protocol, screen]
        NET[Network Stack<br/>net, io, mt]
        PLATFORM[Platform Abstraction<br/>arch, platform/*]
        SERVER[Server Implementation<br/>server]
        CLIENT[Client Implementation<br/>client]
    end

    subgraph "External Dependencies / 外部依赖"
        QT[Qt 6.7+]
        SSL[OpenSSL 3.0+]
        CMAKE[CMake 3.25+]
    end

    GUI --> APP
    CLI --> APP
    APP --> SYNERGY
    SYNERGY --> NET
    SYNERGY --> PLATFORM
    SYNERGY --> SERVER
    SYNERGY --> CLIENT
    NET --> SSL
    PLATFORM --> QT
    APP --> QT
```

</div>

图中是 CMake 目标名。Windows 包只含一个稳定文件 `synergy.exe`：默认启动界面，`--core` 启动核心，`--service` 启动服务。Linux 的 GUI 仍是不带版本号的 `synergy`。macOS 交付 `TuPig Synergy.app`，两者的 core helper 保持独立。

---

## 🚀 快速开始

### 一键构建（Windows）

**双击 `scripts\一键构建.bat` 即可**——它会自动装齐工具链（CMake / MSVC / Git）、引导仓库内 vcpkg 并完成编译。全程无需手动操作，首次约 20-40 分钟（主要是下载和编译依赖），之后因为依赖有本地二进制缓存，几秒到几分钟。

```bat
git clone https://github.com/Tupig/Tupig_synergy.git
cd Tupig_synergy
scripts\一键构建.bat
```

### 手动构建

Qt 与 OpenSSL 由仓库内 vcpkg 清单安装，不要再装一份系统 Qt，也不要设置 `VCPKG_ROOT`。版本号只来自 `src/cmake/Version.cmake`。`scripts\build.bat release` 与 `./scripts/build.sh release` 会打开 `SYNERGY_VERSION_RELEASE`，版本字符串是 `X.Y.Z`，不含 `-dev`。

```bat
git clone https://github.com/Tupig/Tupig_synergy.git
cd Tupig_synergy

REM Windows：以管理员身份运行一次（装 CMake、MSVC 生成工具、Git）
scripts\setup.bat
scripts\build.bat release
```

```bash
# macOS Apple Silicon 或 Linux。只装宿主工具：CMake 3.25+、Ninja、C++ 编译器。
# macOS 还需要完整的所选 Xcode 以及 docs/build.md 里的宿主工具。Linux 需要文档中列出的 X11 / libei / libportal 包。
./scripts/build.sh release
```

> **构建加速 / Build acceleration**：构建使用 vcpkg 的默认本机缓存，不覆盖已有的 `VCPKG_BINARY_SOURCES` 设置。只要依赖和构建配置没变，切换分支或清理 `build/` 后也能复用缓存，不用重编。
>
> Builds use vcpkg's default local binary cache and respect any existing `VCPKG_BINARY_SOURCES` setting. When the dependencies and build settings still match, switching branches or cleaning `build/` can reuse cached packages.

| Platform / 平台 | GUI | Core | Daemon |
|---|---|---|---|
| Windows | `build\bin\Release\synergy.exe` (default) | `build\bin\Release\synergy.exe --core` | `build\bin\Release\synergy.exe --service` |
| Linux | `build/bin/synergy` | `build/bin/synergy-core` | — |
| macOS | `build/bin/TuPig Synergy.app` | `build/bin/synergy-core` | — |

`./scripts/build.sh` on macOS uses the `macos-release` preset (`arm64-osx`). GitHub builds only macOS arm64 and Windows x64. Other platform/architecture source support does not imply a current GitHub package. Every shipped binary is 64-bit (`vcpkg.json` `supports`: `x64 | arm64`). There is no 32-bit build. Details, packaging, and tests: [docs/build.md](docs/build.md); the free self-signed setup that keeps Accessibility grants across updates: [docs/macos-signing.md](docs/macos-signing.md).

macOS 上 `./scripts/build.sh` 使用预设 `macos-release`（`arm64-osx`）。GitHub 仅构建 macOS arm64 与 Windows x64，其他平台/架构的源码支持不代表有现行 GitHub 产物。发布的二进制都是 64 位（`vcpkg.json` 的 `supports` 为 `x64 | arm64`）。没有 32 位构建。打包与测试见 [docs/build.md](docs/build.md)；辅助功能授权跨版本保留的自签名方案见 [docs/macos-signing.md](docs/macos-signing.md)。

### 运行

日常使用打开 GUI。Windows 通过稳定的 `synergy.exe` 进入其他角色；下面列出 core 命令。`server` 和 `client` 是位置参数，必须写上。没有 `--debug`，也没有 `--no-daemon`。详细键名见 [docs/configuration.md](docs/configuration.md)。

```bat
build\bin\Release\synergy.exe --core --version
build\bin\Release\synergy.exe --core server
build\bin\Release\synergy.exe --core client --settings "%APPDATA%\TuPig Synergy\TuPig Synergy.conf"
```

```bash
./build/bin/synergy --version
./build/bin/synergy-core --version
./build/bin/synergy-core server
./build/bin/synergy-core client --settings "$HOME/.config/TuPig Synergy/TuPig Synergy.conf"
```

客户端至少要在配置里写上要连接的主机。TLS 和对端指纹校验默认已经打开，不用再设密码。

```ini
[client]
remoteHost=192.168.1.10

[log]
level=INFO
toFile=false
```

> **MSVC**：`scripts\setup.bat` 弹出 Visual Studio 安装器时，安装前必须勾选 **“使用 C++ 的桌面开发”**。换机器时重新运行 `scripts\setup.bat` 即可，它只补缺。
>

### 预编译包

构建入口、依赖来源、CI 与本地发布构建的差异及打包验证见[构建指南](docs/build.md)。发布版本与产物以对应的标签、提交和实际工作流回执为准。下载产物后，按其实际签名、摘要和构建来源证明核验；不能用文档中的旧版本示例推断当前发布状态。

### 自动更新

GUI 启动约 3 秒后（也可用 **Help → Check for Updates** 手动触发）查询
`https://api.github.com/repos/Tupig/TupigSynergy/releases/latest`。只有语义版本
更新的正式 Release 才会提示；对话框展示版本号与更新说明，用户确认后才下载。

下载优先使用 `https://github.com/Tupig/TupigSynergy/releases/download/` 下的资产；仅当
该路由无法继续时，才使用同一 Release 资产 ID 对应的受限 GitHub Asset API 后备路由。
下载过程中边写盘边计算 SHA-256，并在安装交接前再次校验。摘要缺失、校验不匹配或已下载
文件发生变化时都会拒绝并要求重新下载。Windows 打开 MSI（由 UAC 提示提权）；macOS 由
应用的已验证安装助手复制并复核 DMG、挂载它、原子替换应用 bundle 后重新打开应用，必要时
才显示系统管理员提示；Linux 交给 `xdg-open` 的包管理器。用户仍须点击确认下载，任何一步
都不会静默安装或静默提权。可在 `[gui]` 中设置 `checkForUpdates=false` 关闭启动检查。


---

## 📁 项目结构

```
TuPig Synergy（仓库根目录）
├── cmake/                      # CMake 模块 + vcpkg 叠加 triplet
├── deploy/                     # 安装包（DEB/RPM、DMG、MSI/7Z、Flatpak，含 Windows 签名配置）
├── docs/                       # 统一文档入口：docs/README.md
├── scripts/                    # 构建与 CI 脚本（build.bat、build.sh、ci/）
├── src/                        # 源码
│   ├── apps/                   # 入口（core、daemon、gui）与 res/ 品牌资源
│   ├── lib/                    # 10 个库（app 为应用库）
│   ├── tools/ci-probes/        # Windows 安装探针（仅 CI）
│   └── translations/           # Qt .ts 翻译
├── vcpkg.json                  # vcpkg 依赖清单
├── CMakeLists.txt              # 根构建文件
├── CMakePresets.json           # 各平台预设
└── README.md                   # 本文件
```

---

## 🔧 配置

### 设置文件（GUI INI）

键名以 `src/lib/common/Settings.h` 为准，说明和可运行示例在 [docs/configuration.md](docs/configuration.md)。上面「运行」一节里的 `[client]` 片段可以直接写入 `TuPig Synergy.conf`。屏幕布局是另一份服务端配置（`screens`、`main.position`），不是这份 INI。

---

## 📚 文档

[文档索引 / Documentation index](docs/README.md) 是统一维护入口，包含用户指南与验证流程。

---

## 📜 许可证

<div align="center">

本项目遵循 **GPL-2.0-only WITH LicenseRef-OpenSSL-Exception** — 详见 [LICENSE](LICENSE) 与 [LICENSES/LicenseRef-OpenSSL-Exception.txt](LICENSES/LicenseRef-OpenSSL-Exception.txt)  

</div>

---

## 🙏 致谢

| Project / 项目 | Role / 作用 | License / 许可证 |
|---|---|---|
| [Synergy](https://github.com/symless/synergy) | Original upstream / 最初上游 | GPL-2.0 |
| [Deskflow](https://deskflow.org) | Community upstream / 社区上游 | GPL-2.0 |
| [Qt](https://www.qt.io/) | GUI framework / 图形界面框架 | LGPL-3.0 / Commercial |
| [OpenSSL](https://www.openssl.org/) | TLS and crypto / TLS 与加密 | Apache-2.0 |
| [CMake](https://cmake.org/) | Build system / 构建系统 | BSD-3-Clause |
| [vcpkg](https://github.com/microsoft/vcpkg) | Dependency manager / 依赖管理 | MIT |

---

<div align="center">

### ⭐ 如果这个项目对你有帮助，欢迎点个 Star！

[![Star History Chart](https://api.star-history.com/svg?repos=Tupig/Tupig_synergy&type=Date&theme=dark)](https://star-history.com/#Tupig/Tupig_synergy&Date)

</div>
