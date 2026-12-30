# 编译指南

macOS 的清单基线和原生 CI 安装包使用 Qt 6.11.3。这个版本会先核对 Cocoa 事件类型再读取鼠标点击属性，修正 macOS 27 状态栏菜单异常。Windows CI 的 Qt 版本独立固定。


Windows 最高压缩打包要求 CPack 4.3 或更高版本；现有配置与构建要求保持不变。
打包前记录 `cmake --version` 与 `cpack --version`，旧 CPack 明确失败关闭，7Z 请求 level 9，
并向 WiX 5 传递 `-dcl high`；实际 cabinet 与归档属性仍以包验收证据为准。

Windows CI 将已核验的 CMake 4.3.4 Windows amd64 wheel 解包到 runner 临时目录，并将 Windows 配置/构建/打包 helper 绑定到配对的绝对路径，避免 PATH 或缓存选择旧 CPack；不全局安装 CMake，也不改变本机现有配置与构建要求。

### 固定版本GitHub交付与翻译维护

`src/cmake/Version.cmake` 是已提交版本的唯一来源，须与 `vcpkg.json` 一致。
环境变量及缓存补丁号不能覆盖它。PR保留开发版后缀，手动snapshot保留快照后缀；CI不再推算
补丁号，也不把生成改动提交回源分支。

已审核PR整合到受保护 `main` 后，先核对获准源码清单，再把新 `v2.1.1` 标签绑定到该整合SHA；
以此已存在的准确标签触发 `ci.yml`，选择 `package-type=release`，在 `release-notes-zh` 和
`release-notes-en` 分别用简短的 Markdown 列表说明用户可见的变化，每条以 `- ` 开头。
工作流生成分节标题，拒绝原始 HTML 和代码块围栏，确保签名与来源信息可见。
发布步骤只接受手动触发及准确
版本标签ref，要求标签SHA = 本次运行SHA = 当前整合main SHA。查询错误均拒绝，只有明确HTTP404
才表示Release不存在。任何现存Release（包括草稿）都拒绝，绝不替换资产；失败草稿另行审核处置，
重跑不覆盖它。Windows x64与macOS arm64必须构建、契约和解包载荷审计全部成功，才把完整资产上传
新草稿并最后公开。不替换已发布代码/标签/资产；后续源码修正须提交新版本并使用新标签。

CI 不编译测试程序，也不运行任何 CTest 套件。`src/tools/ci-probes` 下的 Windows 安装验收探针
是 CI 步骤唯一显式构建的可执行程序；它们不安装，也不匹配 `package-*` 发布资产。
GitHub仅构建Windows x64和macOS arm64，不调度Linux或其他架构；绿灯仅证明记录中的编译/检查范围，不代表真实输入或硬件验收。

普通构建及 `app_translations` 仅用lrelease编译已审核 `.ts`，在构建目录生成 `.qm`。需要有意更新
翻译源时，运行 `cmake --build build --target update_translations`，审核所有目录变化并完成中文，
再执行 `python3 scripts/ci/check-translations.py`。维护目标不加入ALL，英文仍仅复数；普通发布构建
不会运行lupdate或静默改变源码身份。

### Ubuntu CI 的 APT 引导

历史Linux CI参考（现行双平台工作流不调度）：Ubuntu 的 checkout 前 Git 引导将活跃的官方 archive/security
`/ubuntu` 与 ports `/ubuntu-ports` 源 URI 从 HTTP 改为 HTTPS，保持主机、包选择、签名密钥、
禁用段落及其他源文本。Ubuntu runner 的单个公共 CA 文件只读挂载到
`/run/synergy-ci/host-ca-certificates.crt`，不包含私钥，也不新增自定义信任根。引导在改源之前
要求 CA 为可读、非空的普通文件，每次 APT 调用临时传入 `Acquire::https::CAInfo`，保持服务器、
主机名和仓库签名校验。安装 Git 工具时明确安装 `ca-certificates`；后续依赖安装使用容器正常
系统 CA 和已保留的 HTTPS 源。Debian 及其他发行版的命令保持不变。

APT 引导阶段与错误保持可见，失败即停止 checkout。任务仍为 20 分钟，不新增重试循环或 HTTP
回退。离线夹具只证明改写和命令行为；runner CA 可用性、TLS 下载、实际包安装及 ARM 引导超时
仍需独立原生 CI 证据。经审核回滚本次 CI/文档改动会恢复此前传输及其潜在 HTTP 故障。本地
manifest 发布构建和已记录的 CI 依赖例外仍遵循原有依赖政策。


### Debian 系 CI 依赖诊断

公共 Debian 系依赖步骤为现有每个 APT 操作和包可用性探测输出 `CI-DEPS` 开始/结束标记。
结束标记包含耗时秒数和真实退出状态，保留 `apt-get` 的正常进度与错误；探测元数据仍被抑制，
但阶段及结果可见。必需操作失败即终止步骤；原可选 OpenGL 安装失败及包不可用路径继续保持
非致命语义。

Linux 作业的 20 分钟预算、包请求、源、CA/TLS/签名检查及其他平台命令保持不变。外部超时可能
只留下开始而没有结束标记，这能定位活跃阶段，不伪造退出状态。诊断仅建立操作可见性，
不代表已修复或证实网络/耗时根因；本地 manifest 构建政策不变。

### Ubuntu 24.04 CI 的 Qt5 依赖选择

以下选择是上文诊断基线中“包请求不变”的唯一例外。
Ubuntu 24.04 CI 原本就选择 Qt5 5.15.13，因为系统 Qt6 6.4.2 低于项目的 6.7.0 下限。
仅当 `/etc/os-release` 中字面值精确为 `ID=ubuntu`、`VERSION_ID=24.04` 时选择较小依赖集合，
支持标准无引号、单引号和双引号值。相关元数据缺失、不可读、格式错误或重复，以及其他系统
和版本，均保留完整集合。元数据只作为数据读取，绝不执行。

APT 前仅输出一次 `CI-DEPS selection=ubuntu24-qt5` 或 `CI-DEPS selection=full` 标记。
精确 Ubuntu 24.04 分支只省去四个直接 Qt6 开发/工具包请求及两个 Qt6 翻译包的完整探测/安装对；
保留 Qt5 默认 Recommends 和插件、公共依赖、doxygen/help2man、Mesa/OpenGL/GTK/X11、
libei/libportal 探测及可选 OpenGL 行为。不新增翻译、测试或 man 页面跳过；原 Qt5 策略中
适用的项目仍须如实报告为 Not Run。

20 分钟预算、APT 诊断、软件源和信任检查保持不变。已观察到的 71.2 MB Qt6/LLVM15 下载池
不代表净下载量或耗时节省保证。DEB 包测试可能经 `qt6-svg-plugins` 的 Recommends 再拉入
Qt6，打包策略不变。真实 Qt 选择、下载量、耗时、构建及包验收仍需原生 CI 证据，不能仅凭
这次依赖缩减宣称通过。

### 编译环境要求

| 组件 | 最低版本 | 说明 |
|------|----------|------|
| **CMake** | 3.25+ | 预设使用 schema 第 6 版，因此需要 3.25 |
| **Qt** | 6.7.0+ | Core, Widgets, Network, DBus (Linux) |
| **OpenSSL** | 3.0+ | TLS/加密支持 |
| **libportal** | 0.8.0+ | 仅 Linux/BSD (Wayland Portal) |
| **libei** | 1.0+ | 仅 Linux/BSD (输入仿真) |

低于 0.8.0 的 libportal 没有 `libportal/inputcapture.h`。装了 libei、但没有 libportal 或版本过旧时，仍然可以编译：Wayland Portal 捕获不参与构建，libei 走 socket 后端。

### 架构

构建产物**只有 64 位**。`vcpkg.json` 的 `"supports"` 是 `x64 | arm64`。没有 32 位（x86）目标。

| 平台 | 架构 |
|------|------|
| Windows | x64（`vcvarsall.bat x64`，triplet `x64-windows-static`）；GitHub仅构建x64 |
| Linux | x86_64 与 aarch64 |
| macOS | 本地与GitHub均为arm64（`arm64-osx`） |

x86_64 与 x64 都是 64 位 Intel/AMD，不是 32 位。

面向 `main` 的PR仅验证Windows x64和macOS arm64。手动snapshot选择Windows、macOS或两者，不发布。Windows 只交付稳定的 `synergy.exe`：默认界面、`--core` 核心和 `--service` 服务。仅准确标签的手动 `package-type=release` 按上文固定版本流程交付Windows/macOS包；不再由定时任务或已公开Release事件启动发布。

macOS 与 Linux 的 vcpkg overlay 使用平台系统运行库（`VCPKG_CRT_LINKAGE=dynamic`），Qt/OpenSSL 仍保持静态库（`VCPKG_LIBRARY_LINKAGE=static`）。这与 Windows 发布 triplet 的 `/MT`、以及 CI 的共享 Qt 分发分别不同。

这些构建跑在 GitHub 托管的运行器上。Qt 和 OpenSSL 下载到运行器，不会下载到克隆仓库的那台机器。只克隆仓库不会去取它们。`vendor/` 不入库。

### 源码职责划分

入口保持为 `scripts/setup.bat` 和 `scripts/build.{bat,sh}`。运行时代码放在 `src/lib`，应用与打包资源分别放在
`src/apps` 和 `deploy`，仅 CI 使用的安装探针放在 `src/tools/ci-probes`。

- `server/config/` 分别负责配置解析、动作语法、连接单元、序列化与读取上下文；`server/Config.h` 仍是公开模型接口。
- `ServerInput.cpp`、`ServerSwitching.cpp` 和 `ServerClipboard.cpp` 将输入派发、屏幕切换、剪贴板与文件传输
  从客户端生命周期管理中分离。
- `gui/mainwindow/` 负责连接与配置操作；`gui/config/` 的类型统一放在 `synergy::gui` 命名空间。
- 平台屏幕实现仍位于 `platform/<os>/`，按事件、输入、显示或会话职责拆分；按键查找表与事件派发代码分离。
- `app/protocol/ProtocolTypes.h` 保持为包含入口，控制、输入与数据消息的声明按领域拆分。
  协议名称、版本和序列化字段顺序保持不变。

CMake 显式列出每个编译单元。拆分源码时必须保留平台条件并验证 Windows、macOS 与 Linux 构建；
本机编译通过不能代替跨平台验收。

### 默认启用组件

- ✅ TuPig Synergy（Windows 为 `synergy.exe`，Linux 为 `synergy`，macOS 为 `TuPig Synergy.app`）
- ✅ Windows 核心与服务角色：`synergy.exe --core`、`synergy.exe --service`
- ✅ macOS 与 Linux 的独立核心 helper（`synergy-core`）

### CMake 配置选项

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `BUILD_GUI` | 编译 Qt GUI | `ON` |
| `BUILD_INSTALLER` | 编译平台安装包 | `ON` |
| `BUILD_X11_SUPPORT` | 编译 X11 后端 (Linux/BSD) | `ON` |
| `BUILD_OSX_BUNDLE` | 编译 macOS `.app` 包 | `ON` |
| `CLEAN_TRS` | 清理翻译文件中过时字符串 | `OFF` |
| `SYNERGY_CORE_FLAVOR` | 以 “TuPig Synergy Core” 构建；同时将 GUI/测试/安装包默认置为关闭（无界面构建） | `OFF` |
| `APPLE_CODESIGN_DEV` | Apple 开发者代码签名身份（缓存变量，非 `option()`） | 未设置 |
| `CMAKE_COMPILE_WARNING_AS_ERROR` | 编译器警告使构建失败 | `ON` |

**构建：**

```bash
# Windows：scripts\build.bat release
# Linux 或 macOS（Apple Silicon）：
./scripts/build.sh release
```

不带 `CMakePresets.json` 里 vcpkg 工具链的 `cmake -S` 找不到 Qt。

---

### 🪟 Windows（MSVC + vcpkg）

依赖由 vcpkg 清单模式解析，仓库内的 vcpkg 会自动引导，因此无需配置 `VCPKG_ROOT`。

```bat
REM 一次性：安装宿主工具链（以管理员身份运行）
scripts\setup.bat

REM 构建（自动引导 vcpkg、配置、编译）
scripts\build.bat release
```

`scripts\build.bat` 会通过 `vswhere` 定位 Visual Studio，激活 MSVC x64 环境，然后选用与该
Visual Studio 对应的预设。Visual Studio 2022 使用 `windows-msvc-release`。Visual Studio 2026
使用 `windows-msvc-2026-release`，因为 vcpkg 用同一套编译器构建依赖，而 VS 2022 的链接器
解不开较新的静态 STL 符号。
该预设打开 `SYNERGY_VERSION_RELEASE`，版本字符串是 `src/cmake/Version.cmake` 里的 `X.Y.Z`
（当前 1.21.2），不是 `X.Y.Z-dev+<sha>`。

产物：

| 文件 | 作用 |
|------|------|
| `build\bin\Release\synergy.exe` | 稳定 Windows 映像。默认启动界面，`--core` 启动核心，`--service` 启动 Windows 服务。 |
| `build\bin\Release\uninstall.exe` | MSI 卸载器。便携 7Z 不含它，也不会注册 Windows 服务。 |

检查每个 Windows 角色：

```bat
build\bin\Release\synergy.exe --version
build\bin\Release\synergy.exe --core --version
build\bin\Release\synergy.exe --service --version
build\bin\Release\synergy.exe --core server
```

core 角色同时打印产品版本和 `protocol v1.8`。GUI 打印 `TuPig Synergy: 1.21.2`。service 角色只打印 `1.21.2`。参数说明见 [configuration.md](configuration.md#命令行)。

#### Windows 代码签名

Release CI 通过 [SignPath Foundation](https://signpath.org/) 在打包 MSI 前签名 `synergy.exe` 与 `uninstall.exe`。私钥留在 SignPath 的 HSM 上。本仓库不存放证书、密码或令牌。便携 7Z 由已签名的 `synergy.exe` 打成，压缩包本身不是 Authenticode 文件。本地 Release 构建不签名，因为 Foundation 的私钥不能拿到开发机上用。

只有下面三项 GitHub Actions 值都设置了才签名（Settings、Secrets and variables、Actions）：

| 名称 | 种类 | 含义 |
|---|---|---|
| `SIGNPATH_API_TOKEN` | secret | 可提交该签名策略的用户 API 令牌。唯一的 secret。 |
| `SIGNPATH_ORGANIZATION_ID` | variable | Foundation 批准项目后给出的组织 id。 |
| `SIGNPATH_PROJECT_SLUG` | variable | 本仓库对应的项目 slug。 |

`SIGNPATH_POLICY_SLUG` 是可选变量。为空时工作流使用 `release-signing`。

到 <https://signpath.org/> 为公开仓库 `https://github.com/Tupig/Tupig_synergy` 申请。批准之后：

1. 在本仓库安装 SignPath GitHub App，并把预置的 Trusted Build System GitHub.com 关联到该项目。
2. 创建签名策略 `release-signing`，范围是 `main` 分支和 Release 标签。
3. 按仓库里的 XML 添加两份构件配置，slug 必须一致：`windows-executables` 对应 `deploy/windows/signpath/windows-executables.xml`，`windows-msi` 对应 `deploy/windows/signpath/windows-msi.xml`。
4. 把 API 令牌存成上面的 secret，把组织 id 和项目 slug 存成那两个变量。这三项都不要提交进仓库。

缺任何一项必填值时，作业记下签名已跳过，并上传未签名包。三项都在、SignPath 返回文件之后 `signtool verify` 失败，则作业失败。

---

### 🍎 macOS（本地与 GitHub 均为 Apple Silicon）

宿主工具是已选为活动开发者目录的完整 Xcode、CMake 3.25+、Ninja、pkgconf、Autoconf 及 autoconf-archive、Automake 和 GNU Libtool。Qt 子模块构建需要 Xcode 版本工具，只有 Command Line Tools 并不足够。先在 Xcode 的 Locations 设置中选择已安装的 Xcode，并确认 `xcodebuild -version` 成功。Qt、OpenSSL 及其库依赖来自仓库内 vcpkg；Homebrew 只提供这些宿主构建工具，不要把 CMake 指到 Homebrew 的 Qt。

CI 使用仍受维护的 Homebrew `openssl@3` 主线，并将自动发现的前缀作为 `OPENSSL_ROOT_DIR`。它与发布清单同为主版本 3，但小版本和链接模型可能不同；本地发布依赖仍以 `vcpkg.json` 为准。OpenSSL 4 源码兼容性继续由 [#307](https://github.com/Tupig/TupigSynergy/issues/307) 跟踪。

```bash
xcodebuild -version
brew install cmake ninja pkgconf autoconf autoconf-archive automake libtool
./scripts/build.sh release
```

`./scripts/build.sh` 选择预设 `macos-release`（Ninja，triplet `arm64-osx`），这是 Apple Silicon。历史 `macos-x64`/`mac_x64` 说明属于单独Intel架构记录，现行GitHub不调度、不交付该产物。本地构建默认请求 macOS 15，与 macOS overlay triplet 的依赖构建目标一致；这不是兼容性验收承诺。若选定依赖需要较新系统，可用 `-DCMAKE_OSX_DEPLOYMENT_TARGET=<版本>` 显式调整应用目标。现行macOS arm64 CI产物因提供方归档的要求而明确以macOS15为目标。配置阶段检查选定 Qt/OpenSSL 架构及静态归档成员；打包验证检查每个 Mach-O 架构和 app 的 `LSMinimumSystemVersion`。依赖要求高于请求目标时会拒绝构建，不能将其重新标注为兼容。已有构建缓存会保留显式选定的旧目标；若要转为当前默认，先运行 `cmake --preset macos-release -DCMAKE_OSX_DEPLOYMENT_TARGET=15`，再使用构建入口。triplet 部署目标变化后会重建旧依赖缓存；请保留下载及二进制缓存。

产物：`build/bin/TuPig Synergy.app` 与 `build/bin/synergy-core`。

#### macOS 代码签名（开发用）

```bash
security find-identity -v -p codesigning login.keychain-db
cmake --preset macos-release -DAPPLE_CODESIGN_DEV="Apple Development: Name (TEAMID)"
codesign -d -r- "build/bin/TuPig Synergy.app"
```

本地开发用 Apple Development 证书。分发签名在设置了 CI secret `APPLE_CODESIGN_ID` 时由 CI 完成。

---

### 🐧 Linux（Ubuntu / Debian / Fedora / Arch）

安装 C++ 编译器、CMake 3.25+、Ninja，以及 vcpkg 不负责构建的系统库（X11 与 Wayland portal）。不要为这次构建安装发行版 Qt 或 OpenSSL，也不要把 `CMAKE_PREFIX_PATH` 指过去：`./scripts/build.sh` 使用 vcpkg 工具链，按 `vcpkg.json` 从源码构建 Qt 与 OpenSSL。

#### Ubuntu / Debian

```bash
sudo apt update && sudo apt install -y \
  cmake ninja-build g++ pkg-config \
  libx11-dev libxi-dev libxtst-dev \
  libxinerama-dev libxrandr-dev \
  libxkbcommon-dev libglib2.0-dev \
  libportal-dev libei-dev
```

#### Fedora / RHEL

```bash
sudo dnf install -y \
  cmake ninja-build gcc-c++ pkgconf-pkg-config \
  libX11-devel libXi-devel libXtst-devel \
  libXinerama-devel libXrandr-devel \
  libxkbcommon-devel glib2-devel \
  libportal-devel libei-devel
```

#### Arch Linux

```bash
sudo pacman -S \
  cmake ninja gcc pkgconf \
  libx11 libxi libxtst libxinerama \
  libxrandr libxkbcommon glib2 \
  libportal libei
```

#### 编译

```bash
./scripts/build.sh release
```

产物：`build/bin/synergy`（GUI，不带版本号，因为 `.desktop` 的 `Exec=` 按这个名字启动）和 `build/bin/synergy-core`。vcpkg 若因缺少系统库停下，安装它点名的包后再运行脚本。`third_party/vcpkg/downloads/` 里已有的下载会被复用。

---

### 📦 打包与安装

| 目标 | 命令 | 输出 |
|------|------|------|
| **本地安装** | `cmake --install build --prefix /usr/local` | 系统级 |
| **暂存安装** | `DESTDIR=/tmp/pkg cmake --install build` | 打包暂存 |
| **二进制包** | `cmake --build build --target package` | 平台原生包 |
| **源码包** | `cmake --build build --target package_source` | 源码压缩包 |

**支持的包格式：**

| 平台 | 格式 |
|------|------|
| **所有平台** | TGZ, TBZ2, TXZ, TZST |
| **Linux本地/源码打包** | DEB或RPM（依 `/etc/os-release` 选择）；`deploy/linux/` 保留Flatpak清单与Arch模板；现行GitHub不调度Linux |
| **macOS** | DMG (DragNDrop) |
| **Windows** | 7Z（便携）、MSI (WiX，见说明) |

> **说明**：AppImage **未实现** —— `deploy/`、`.github/` 中不存在任何 `appimage` 引用。Flatpak清单位于 `deploy/linux/flatpak/`，仅保留源码支持，现行GitHub没有消费它的任务；本地 `package` 目标不产出Flatpak包。MSI 使用机器上已安装的 WiX（CI 固定 5.0.2；CPack 请求 WiX v4 schema）。

---

### 🔧 进阶配置

#### Sanitizer 构建

```bash
cmake --preset linux-asan-build && cmake --build --preset linux-asan-build
cmake --preset linux-tsan-build && cmake --build --preset linux-tsan-build
```

Windows ASan 使用预设 `windows-msvc-asan`。它改用动态 CRT triplet `x64-windows`，因为 MSVC ASan 需要 `/MD`。没有 MemorySanitizer 预设。

#### ccache 加速编译

```bash
cmake -S . -B build \
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
```

---

### 🧪 测试

测试套件不入库。没有任何构建目标、CI 作业或文档引用测试源码，默认构建也不编译测试程序。
请在你自己的本地检出里跑测试。

---

### 源码编码

CI 作业 `lint-encoding` 在版本计划之后、编译和打包之前运行 `python3 scripts/ci/check-encoding.py`。在检出的仓库里执行同一条命令即可。它按配置的根目录往下走，跳过指定的目录名，并并行检查文件。每个文件分块读取。前 4 KiB 里出现 NUL、且没有 UTF-8/UTF-16/UTF-32 BOM 时，记为 `binary`，不再读这个文件的剩余部分。

默认白名单是 `utf-8`，即不带 BOM 的 UTF-8。ASCII 文件会被标成 `ascii`，仍然通过，因为 ASCII 属于 UTF-8。要允许 BOM，把 `utf-8-bom` 加进白名单（别名是 `utf-8-sig` 和 `utf-8-with-bom`）。若只允许 ASCII，白名单里就只留 `ascii`。`binary` 和 `unreadable` 不会被接受。

`on_violation` 默认是 `fail`：每个不合规文件打一行，进程以 1 退出，编译作业不会开始。设成 `warn`，或加上 `--warn`，会打出同样的行并以 0 退出。配置写成 `warn` 时，`--fail` 仍强制以非零退出。

| 键 | 默认 | 含义 |
|----|------|------|
| `roots` | `.` | 从仓库根目录开始扫描 |
| `extensions` | C/C++、Qt、CMake、脚本、YAML、JSON、XML | 算作源码的后缀 |
| `names` | `CMakeLists.txt` | 不论后缀都纳入的文件名 |
| `allowed` | `utf-8` | 白名单。也可写 `ascii` 和 `utf-8-bom` |
| `exclude_dirs` | `vendor`、`build`、`.git`、`dist`、`node_modules`、`downloads`、`logs`、`vcpkg_installed`、`generated`、`autogen`、`CMakeFiles` | 任意层级都跳过的目录名 |
| `on_violation` | `fail` | `fail` 以 1 退出。`warn` 只打印并以 0 退出 |

失败时路径和检测到的编码在同一行：

```text
encoding FAIL src/foo.cpp detected=utf-8-bom allowed=utf-8
encoding FAIL count=1 checked=669 allowed=utf-8 mode=fail
```

全部通过时只有一行：`encoding OK checked=669 violations=0 allowed=utf-8 mode=fail`。明细行列出每个不合规文件，最后一行是汇总。

---

### ❓ 常见编译问题排查

| 问题 | 解决方案 |
|------|----------|
| `Qt6 not found` | 重新运行 `scripts\build.bat` 或 `scripts/build.sh`。不要把 `Qt6_DIR` 或 `CMAKE_PREFIX_PATH` 指到发行版 Qt。 |
| `OpenSSL not found` | 同上。OpenSSL 是 vcpkg 清单依赖，不是要另外指给 CMake 的系统包。 |
| `X11 libs missing`（X11 库缺失） | 安装 `libx11-dev`、`libxi-dev`、`libxtst-dev` 以及上面 Linux 软件包列表里的其余项。 |
| `Wayland protocols`（Wayland 协议） | 日志点名时再安装 `libwayland-dev` 与 `wayland-protocols`。 |
| vcpkg 下载中断 | 重新运行构建脚本。保留 `third_party/vcpkg/downloads/`；不完整文件会因 SHA-512 校验失败而被拒绝。 |
| `encoding FAIL ... detected=` | 该文件不在白名单里。另存为不带 BOM 的 UTF-8，或把检测到的编码加进 `allowed`。`utf-8` 已经接受 `ascii`。`detected=binary` 表示文件里有 NUL，需要另存为文本。 |
| `_FORTIFY_SOURCE` 被重复定义 | 工具链已经定义过（Flatpak 用的是 3）。构建保留那一个定义，不再加第二个。 |
| 找不到 MSVC CRT 合并模块 | 动态 CRT 的发布构建在没有合并模块时，把 `vcruntime140.dll` 和 `msvcp140.dll` 装到可执行文件旁边。 |

---

### 完整打包运行依赖

所有交付的 MSI/便携包、app/DMG 和 Linux 原生包均须携带应用运行依赖及其许可声明。部署依据实际链接的依赖关系，包括 GUI/core 辅助程序和动态加载的 Qt 插件。缺库、加载路径无法解析、架构错误或许可来源缺失都应阻止打包或验证通过。静态 Qt 构建只保留实际需要的动态依赖，同时携带静态链接库的许可。

Windows/macOS CI 的预编译 Qt 提供方另附 `qtbase`、`qtsvg` 对应精确版本的源码许可材料。收集器核对 Qt 官方源码归档 SHA256，并记录选定 SDK 提供方哈希、完整许可文本、归属声明及来源记录。CI 在配置前记录原始清单摘要；配置和打包阶段都拒绝之后的清单或许可内容改动。源码归档留在 CI 缓存，本地 manifest 构建继续使用 vcpkg 的许可材料。

Windows 包把应用 DLL 和必需的 VC 可再分发运行库放在可执行文件旁，通过包内 `qt.conf` 定位 Qt 插件。便携包省略服务 daemon，MSI 保留。交付完整软件包，不把 GUI 可执行文件与运行依赖拆开分发。 当前 Windows CI 的 Qt 部署选择 Schannel TLS 插件，其 TLS 提供方属于 Windows 系统；应用直接链接的 OpenSSL 运行库仍随包携带。不强行加入可选的 Qt OpenSSL 插件。PE 依赖检查及当前 CI 系统启动通过，不能证明最低 Windows 版本兼容性。

MSI 把程序和随程序加载的 DLL 放在 `bin/`，其旁分别放置 `plugins/`、`translations/` 和 `licenses/`。运行 `bin/uninstall.exe` 可打开这份安装的 Windows Installer 卸载界面，用户配置和日志会保留。便携包沿用原有布局，`settings/` 与程序仍在同一级。

macOS 同时部署 GUI 与 `synergy-core`，将第三方加载路径改为 app 内部位置，去除构建机 RPATH，并在依赖修复及资源安装后签名。验证器把 DMG 中的 app 复制到临时目录，检查所有 Mach-O 文件和插件，通过 `--help` 启动 GUI 的 `QApplication`/Cocoa，并让真实 core 客户端使用一次性身份和信任库连接私有 TLS 回环服务。必须完成 TLS 握手、客户端证书检查以及 core 对服务端指纹的接受，随后停止且不发送 Synergy 问候消息。实际加载的库必须位于包内或系统目录。这是包 TLS/启动证据，不是主窗口、TCC 权限或输入共享功能验收。翻译文件只放在 `Contents/Resources/translations`。

预编译 Qt 6 的 OpenSSL 插件动态解析 OpenSSL ABI 3，因此仅扫描导入表无法覆盖全部依赖。macOS 打包会在需要时显式把该运行库及提供方许可文本复制进 app；CI 为此安装 `openssl@3`，这是预编译 Qt 依赖例外的一部分。Homebrew 查找仅限 GitHub Actions；本地 manifest 构建使用选定 SDK，缺少必需运行库时失败。安装后的 app 不依赖 Homebrew。core 另行静态链接的 OpenSSL 无法代替此插件运行库。CI runner 通过也不能证明最低 macOS 部署版本兼容性；当前提供方对象可能要求较新的系统。

Linux 包将应用可执行文件、库和插件放在应用私有的 `libexec/synergy` 目录，提供启动包装脚本。验证器只解包原生软件包，不安装它们或联网下载依赖，检查 ELF 依赖闭包，并在移除构建搜索路径后加载包内 Qt 平台插件。

Linux CI 保留发行包的许可文档，必要时仅从已安装 RPM 的精确版本恢复缺失声明。配置前，`scripts/ci/prepare-runtime-notices.py` 根据有限来源档案核对已安装包所有者、源版本、ELF64 架构与实际 SONAME。有发布证据时使用上游/发行版 SHA256；libproxy 和固定官方 GCC 修订使用精确原始字节的本地计算摘要并保留来源身份，不冒称验签。keyutils因官方kernel快照返回403，固定从已审查的Buildroot端点下载同一SHA256字节；不引入HTTP错误通用镜像回退。完整保留作者声明和被委托许可，包括 libportal 并入的 GPLv3 以及 libxcb 精确协议输入声明。GCC 使用有界流式档案（下载128 MiB、180000成员、展开1 GiB、单声明2 MiB、输出32 MiB、180秒）；其他来源保留较小上限。未知身份、布局或哈希失败时提供有界公开包元数据诊断，维护者须审查新固定值、完整回归后再做原生验证。最终收集器逻辑不变，只复制实际暂存依赖闭包使用的声明，未用准备映射不提供豁免。Ubuntu24.04 静态 libportal 先核对固定 Git commit，再把精确0.9.1源码声明及完整GPLv3放入原有额外声明目录，不虚构已安装动态提供方身份。本项CI补充不改变本地vcpkg manifest依赖或许可来源。

宿主边界是受支持的操作系统内核/ABI 和系统 API；macOS 包括 `/usr/lib` 与 `/System/Library`，Linux 包括 glibc/加载器及 POSIX shell/coreutils。显示服务、字体及 GPU 驱动由宿主提供。Qt、OpenSSL 和应用插件应随包携带，不能算作这些宿主边界。DEB/RPM/Arch 元数据可以声明最小操作系统运行前提。

检查入口为 `scripts\ci\verify-package-windows.bat build <x64-or-arm64>`、`bash scripts/ci/verify-package-macos.sh --expected-arch <x64-or-arm64> build` 或 `bash scripts/ci/verify-package-linux.sh --expected-arch <x64-or-arm64> build <发行版类型>`。须显式声明已批准的构建目标，支持x86_64/amd64及aarch64别名。macOS通用app声明`x64,arm64`，GUI/core须精确匹配，依赖额外的受支持64位切片仍逐片检查闭包。启动前检查完整解包载荷字节、归档成员和原生切片，`V64_NATIVE_*`记录实际遍历摘要及计数。每项结果都应关联准确的构建提交。使用预编译/共享依赖的 CI 绿灯不证明本机 vcpkg 静态发布路径已通过。Flatpak 的交付目标是为每种受支持架构提供包含应用、runtime 和 extensions 的离线 OSTree 仓库 `.tar.zst`，附带哈希及双语离线说明。它须按准确提交独立验证，单个应用文件或尚未验收的离线流水线不能宣称交付完整。

---

## 构建预设与脚本

### 一键构建

The repository is self-contained. Third-party dependencies (Qt, OpenSSL and their transitive
dependencies) are managed by vcpkg in manifest mode, and the repository-local vcpkg is bootstrapped
automatically — no `VCPKG_ROOT`, no global install, no manual environment variables.

本仓库自包含。第三方依赖（Qt、OpenSSL 及其传递依赖）由 vcpkg 清单模式管理，仓库内的 vcpkg 自动引导
—— 无需 `VCPKG_ROOT`、无需全局安装、无需手工设置环境变量。

| Platform / 平台 | Command / 命令 |
|---|---|
| Windows | `scripts\build.bat release` |
| Linux / macOS | `./scripts/build.sh release` |

The `*-release` presets set `SYNERGY_VERSION_RELEASE=ON`, so the version string is `X.Y.Z` from `src/cmake/Version.cmake`. Configuring without that preset (or without `-DSYNERGY_VERSION_RELEASE=ON`) produces `X.Y.Z-dev+<sha>`.

这些 `*-release` 预设都会设置 `SYNERGY_VERSION_RELEASE=ON`，版本字符串是 `src/cmake/Version.cmake` 里的 `X.Y.Z`。不用该预设、也不传 `-DSYNERGY_VERSION_RELEASE=ON` 时，版本是 `X.Y.Z-dev+<sha>`。

Both scripts accept only `release`: every vcpkg triplet in this repository sets
`VCPKG_BUILD_TYPE release`, so a Debug configuration cannot link the dependencies. For
instrumented builds use the diagnostics presets (`linux-asan-build` / `linux-tsan-build`).

Both scripts call `scripts/bootstrap-vcpkg.{bat,sh}`, which verifies the in-repository vcpkg tree
under `third_party/vcpkg` (tool, ports, `.vcpkg-root`) and reads the baseline pinned by
`builtin-baseline` in `vcpkg.json`. The tree's `.git` HEAD is that baseline commit, which is what
vcpkg queries when it resolves the baseline. The baseline is the single source of truth and is read
from `vcpkg.json`, not duplicated in the scripts.

两个脚本都会调用 `scripts/bootstrap-vcpkg.{bat,sh}`：校验 `third_party/vcpkg` 下的工具、端口树与
`.vcpkg-root`，并读取 `vcpkg.json` 中 `builtin-baseline` 固定的版本。该树内 `.git` 的 HEAD 就是这个
baseline 提交，vcpkg 解析 baseline 时查的正是它。baseline 是唯一真源，由脚本从 `vcpkg.json` 读取，
不在脚本里复制一份。

两个脚本都只接受 `release`：本仓库所有 vcpkg triplet 均设置
`VCPKG_BUILD_TYPE release`，Debug 配置无法链接依赖。需要插桩构建请使用诊断预设
（`linux-asan-build` / `linux-tsan-build`）。

> **Windows prerequisite / Windows 前置条件**: a C++ toolchain (Visual Studio 2022 or 2026 Build Tools with
> the "Desktop development with C++" workload), CMake 3.25+ and Git. Run `scripts/setup.bat` once to install
> them. `scripts\build.bat` locates Visual Studio through `vswhere` and activates the MSVC environment
> itself — do not hardcode install paths or pre-set `VCPKG_ROOT`.
>
> **Windows 前置条件**：C++ 工具链（含 "Desktop development with C++" 工作负载的 Visual Studio 2022
> 或 2026 Build Tools）、CMake 3.25+ 与 Git。首次运行 `scripts\setup.bat` 安装。`scripts\build.bat` 会通过 `vswhere`
> 自行定位 Visual Studio 并激活 MSVC 环境 —— 不要硬编码安装路径，也不要预设 `VCPKG_ROOT`。

### `CMakePresets.json` 预设清单

| Preset | Purpose / 用途 |
|---|---|
| `windows-msvc`, `windows-msvc-release`, `windows-msvc-debug` | Windows x64, Visual Studio 2022, static triplet |
| `windows-msvc-2026`, `windows-msvc-2026-release` | Windows x64, Visual Studio 2026, static triplet. `scripts\build.bat` selects this when VS 2026 is the newest install. |
| `linux`, `linux-release` | Linux x64, Ninja, static triplet |
| `macos`, `macos-release` | macOS arm64, Ninja, static triplet |
| `linux-asan-build`, `linux-tsan-build` | Linux diagnostics (`RelWithDebInfo` + `-O1`) / Linux 诊断构建 |

```bash
# 列出预设
cmake --list-presets

# 直接配置与构建（脚本已代为完成这两步）
# 直接配置与构建（脚本已代为完成这两步）
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
```

> There is no `CMakeUserPresets.json` in this repository — it is git-ignored and was removed.
>
> 本仓库不包含 `CMakeUserPresets.json` —— 该文件已被忽略并移除。
