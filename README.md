# TuPig Synergy / 跨平台键鼠共享

<div align="center">

![TuPig Synergy Banner](https://capsule-render.vercel.app/api?type=waving&color=gradient&customColorList=0,2,15,30&height=180&section=header&text=TuPig%20Synergy&fontSize=45&fontAlignY=35&desc=跨平台键鼠共享工具%20%7C%20Cross-platform%20Keyboard%20Mouse%20Sharing&descAlignY=55&descAlign=50)

**基于 Synergy 的分支，去掉了序列号和许可证激活。一套键盘和鼠标控制多台电脑。**  
**A fork of Synergy with serial-key and license activation removed. One keyboard and mouse control several computers.**

</div>

---

## 📊 Project Status / 项目状态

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

## ✨ Key Features / 核心特性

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

## 🏗️ Architecture Overview / 架构概览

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

The diagram names CMake targets. Windows packages one stable `synergy.exe`: it starts the GUI by default, the core with `--core`, and the service with `--service`. Linux keeps an unversioned `synergy` binary. macOS ships `TuPig Synergy.app`; their core helpers remain separate.

图中是 CMake 目标名。Windows 包只含一个稳定文件 `synergy.exe`：默认启动界面，`--core` 启动核心，`--service` 启动服务。Linux 的 GUI 仍是不带版本号的 `synergy`。macOS 交付 `TuPig Synergy.app`，两者的 core helper 保持独立。

---

## 🚀 Quick Start / 快速开始

### One-click build / 一键构建（Windows）

**双击 `一键构建.bat` 即可**——它会自动装齐工具链（CMake / MSVC / Git）、引导仓库内 vcpkg 并完成编译。全程无需手动操作，首次约 20-40 分钟（主要是下载和编译依赖），之后因为依赖有本地二进制缓存，几秒到几分钟。

**Just double-click `一键构建.bat`** — it installs the toolchain, bootstraps the repository-local vcpkg and builds. No manual steps; the first run takes 20–40 minutes (downloading and compiling dependencies), later runs are fast thanks to the local vcpkg binary cache.

```bat
git clone https://github.com/Tupig/Tupig_synergy.git
cd Tupig_synergy
一键构建.bat
```

### Manual build / 手动构建

Qt 与 OpenSSL 由仓库内 vcpkg 清单安装，不要再装一份系统 Qt，也不要设置 `VCPKG_ROOT`。版本号只来自 `cmake/Version.cmake`。`scripts\build.bat release` 与 `./scripts/build.sh release` 会打开 `SYNERGY_VERSION_RELEASE`，版本字符串是 `X.Y.Z`，不含 `-dev`。

Qt and OpenSSL come from the repository vcpkg manifest. Do not install a second Qt, and do not set `VCPKG_ROOT`. The version comes only from `cmake/Version.cmake`. `scripts\build.bat release` and `./scripts/build.sh release` set `SYNERGY_VERSION_RELEASE`, so the version string is `X.Y.Z` with no `-dev` suffix.

```bat
git clone https://github.com/Tupig/Tupig_synergy.git
cd Tupig_synergy

REM Windows: once, as Administrator (CMake, MSVC Build Tools, Git)
setup.bat
scripts\build.bat release
```

```bash
# macOS Apple Silicon, or Linux. Host tools only: CMake 3.25+, Ninja, a C++ compiler.
# macOS also needs full selected Xcode and the host tools in docs/build.md. Linux needs the documented X11 / libei / libportal packages.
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

### Run / 运行

日常使用打开 GUI。Windows 通过稳定的 `synergy.exe` 进入其他角色；下面列出 core 命令。`server` 和 `client` 是位置参数，必须写上。没有 `--debug`，也没有 `--no-daemon`。详细键名见 [docs/configuration.md](docs/configuration.md)。

Open the GUI for normal use. On Windows, the stable `synergy.exe` selects the other roles; core commands are listed below. `server` and `client` are required positional arguments. There is no `--debug` flag and no `--no-daemon` flag. Key names are in [docs/configuration.md](docs/configuration.md).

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

A client needs the host it should connect to. TLS and peer-fingerprint checks are already on by default. There is no separate password.

```ini
[client]
remoteHost=192.168.1.10

[log]
level=INFO
toFile=false
```

> **MSVC**：`setup.bat` 弹出 Visual Studio 安装器时，安装前必须勾选 **“使用 C++ 的桌面开发”**。换机器时重新运行 `setup.bat` 即可，它只补缺。
>
> When `setup.bat` opens the Visual Studio installer, select **Desktop development with C++** before installing. On another machine, run `setup.bat` again; it only installs what is missing.

### Prebuilt packages / 预编译包

构建入口、依赖来源、CI 与本地发布构建的差异及打包验证见[构建指南](docs/build.md)。发布版本与产物以对应的标签、提交和实际工作流回执为准。下载产物后，按其实际签名、摘要和构建来源证明核验；不能用文档中的旧版本示例推断当前发布状态。

See the [build guide](docs/build.md) for entry points, dependency sources, CI/local release differences and package verification. Identify a release by its actual tag, commit and workflow receipts. Verify the downloaded asset's actual signature, digest and provenance; historical version examples do not establish current release state.

### Updates / 自动更新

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

About three seconds after startup (or via **Help → Check for Updates**), the GUI
queries `https://api.github.com/repos/Tupig/TupigSynergy/releases/latest`. Only a
newer semantic version triggers a prompt; the dialog shows the version and release
notes, and nothing downloads until the user agrees.

Downloads prefer assets under
`https://github.com/Tupig/TupigSynergy/releases/download/`; only when that route
cannot continue does the updater use its constrained GitHub Asset API fallback for
the same Release asset ID. The SHA-256 is computed while the bytes are written and
checked again before installer handoff. A missing or mismatched digest, or a changed
downloaded file, is rejected and requires a fresh download. Windows opens the MSI
(UAC owns the elevation prompt). On macOS, the app-managed verified installer copies
and rechecks the DMG, mounts it, atomically replaces the app bundle, and reopens the
app; it requests system administrator approval only when needed. Linux hands the
package to `xdg-open`. The user still must confirm the download, and nothing installs
or elevates silently. Set `checkForUpdates=false` under `[gui]` to disable the startup
check.


---

## 📁 Project Structure / 项目结构

```
TuPig Synergy (repo root / 仓库根目录)
├── cmake/                      # CMake modules + vcpkg overlay triplets / CMake 模块 + vcpkg 叠加 triplet
├── deploy/                     # Packages: DEB/RPM, DMG, MSI/7Z, Flatpak / 安装包（含 Windows 签名配置）
├── docs/                       # One entry: docs/README.md / 统一文档入口
├── scripts/                    # Build and CI scripts / 构建与 CI 脚本（build.bat、build.sh、ci/）
├── src/                        # Source / 源码
│   ├── apps/                   # core, daemon, gui, and res/ branding / 入口与 res/ 品牌资源
│   ├── lib/                    # 10 libraries / 10 个库（app 为应用库）
│   ├── tools/ci-probes/        # Windows installer probes (CI only) / Windows 安装探针（仅 CI）
│   └── translations/           # Qt .ts files / Qt .ts 翻译
├── vcpkg.json                  # vcpkg manifest / vcpkg 依赖清单
├── CMakeLists.txt              # Root build file / 根构建文件
├── CMakePresets.json           # Per-platform presets / 各平台预设
└── README.md                   # This file / 本文件
```

---

## 🔧 Configuration / 配置

### Settings (GUI INI / 设置文件)

键名以 `src/lib/common/Settings.h` 为准，说明和可运行示例在 [docs/configuration.md](docs/configuration.md)。上面「运行」一节里的 `[client]` 片段可以直接写入 `TuPig Synergy.conf`。屏幕布局是另一份服务端配置（`screens`、`main.position`），不是这份 INI。

Keys are defined in `src/lib/common/Settings.h`. The reference and runnable commands are in [docs/configuration.md](docs/configuration.md). The `[client]` block in the Run section above can be pasted into `TuPig Synergy.conf`. Screen layout is a separate server file (`screens`, `main.position`), not this INI.

---

## 📚 Documentation / 文档

[文档索引 / Documentation index](docs/README.md) 是统一维护入口，包含用户指南与验证流程。

The [documentation index](docs/README.md) is the maintained entry point for user guides and verification procedures.

---

## 📜 License / 许可证

<div align="center">

本项目遵循 **GPL-2.0-only WITH LicenseRef-OpenSSL-Exception** — 详见 [LICENSE](LICENSE) 与 [LICENSES/LicenseRef-OpenSSL-Exception.txt](LICENSES/LicenseRef-OpenSSL-Exception.txt)  
This project is licensed under **GPL-2.0-only WITH LicenseRef-OpenSSL-Exception** — see [LICENSE](LICENSE) and [LICENSES/LicenseRef-OpenSSL-Exception.txt](LICENSES/LicenseRef-OpenSSL-Exception.txt)

</div>

---

## 🙏 Acknowledgments / 致谢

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

### ⭐ If you find this project useful, please consider giving it a star! / 如果这个项目对你有帮助，欢迎点个 Star！

[![Star History Chart](https://api.star-history.com/svg?repos=Tupig/Tupig_synergy&type=Date&theme=dark)](https://star-history.com/#Tupig/Tupig_synergy&Date)

</div>
