# AGENTS / 协作规则

> 本文件是本仓库对**所有 AI 协作代理与贡献者**的统一约束。与 GitHub Issues
> （问题追踪，<https://github.com/Tupig/Tupig_synergy/issues>；原台账
> `.github/ISSUE_TEMPLATE/security-quality-refactoring.md` 已于 2026-10-08 全量迁移并删除）配套使用。

### 适用范围

适用于本仓库的所有改动。若本文件的规则与临时要求冲突，应当**先提出冲突**，而不是默默破坏约定。

### 强制约束

| # | 规则 | 理由 |
|---|---|---|
| R1 | Windows 自动化脚本一律 `.bat`，**全仓库禁止出现任何 `.ps1`**。 | Windows 上只保留一种脚本运行时，规避执行策略问题。 |
| R2 | `.bat` 必须同时能被 `cmd /c` 与 PowerShell 调用。 | 调用方不固定，脚本不得假定其中一种。 |
| R3 | 脚本内容**只用 ASCII 字符**。 | 控制台代码页（GBK/UTF-8）会破坏批处理中的非 ASCII 字符，甚至导致解析错误。 |
| R4 | 不得出现机器专属绝对路径，不得要求预设环境变量。 | 每台机器环境不同；脚本须自行定位 VS、vcpkg 与工具链。 |
| R5 | 第三方依赖统一来自 vcpkg 的**清单（manifest）模式**，但有**一处已记录的例外**：**CI** 使用预编译 Qt 分发，并以 classic 模式用 vcpkg 仅装 OpenSSL。 | 发布构建的依赖来源唯一；CI 的例外以构建耗时换取了与发布构建的完全一致，故须保持版本兼容（见下）。 |
| R6 | vcpkg baseline 固定在 `vcpkg.json` 的 `builtin-baseline`，是**唯一真源**；脚本须读取它，不得复制一份。 | 保证克隆可复现。 |
| R7 | `vendor/`（vcpkg 检出）与 `build/` 永不入库，一律本地引导生成。 | 保持仓库轻量、可克隆。 |
| R8 | 代码必须能在 Windows、macOS、Linux 三平台编译。平台相关代码放在 `src/lib/platform/<os>/`。 | 单一源码树 + 条件编译。 |
| R8a | 通用业务、界面、协议与测试代码使用 C++（仅外部 C ABI 必需时使用 C）。Objective-C/Objective-C++ 仅限必须使用 Apple 运行时语法、API 或 block 的窄 macOS 原生桥接；不存在这些构造时优先使用 `.cpp`。 | 保持可移植代码统一，并收束不可避免的 Apple 集成。 |
| R9 | 文档在单一文件内中英双语（分节 `## English` + `## 中文`）。 | 一份文档，两类读者。 |
| R10 | 提交信息使用中文 Conventional Commits：`feat`、`fix`、`docs`、`refactor`、`test`、`ci`、`build` 或 `chore`，后面跟中文说明。 | 项目约定。英文说明会打断现有历史，也和双语文档不一致。 |
| R11 | 每项任务在动手前都用实时 todo 列表跟踪。状态一变就更新，每个环节都要有条目。列表缺失或过期时，先停下补记再继续。做法见 [任务进度](#任务进度-r11)。 | 进度必须可见。仍有未完成条目时，宣布完成无效。 |

### 任务进度 R11

以本节入库规则为准。本地 Claude 会话也可以加载 `.claude/rules/todo-tracking.md` 中的副本；干净检出不需要这个本地文件。

第一步动手之前，以及给出最终答复之前：

1. 每个工作环节一条 todo。只有一步的任务也要两条：做这件事，再核对结果。
2. 开始某条之前先标成进行中。同一时刻只有一条处于进行中。
3. 某一步结束的同一轮里，把它标成已完成或已取消，再把下一条标成进行中。
4. 出现新环节就立刻补一条。只写在回复里、没有进列表的工作，算遗漏。

**违反时。** 没有另一套检查程序。代理自己停下：漏掉的条目还没按真实状态写上之前，不得开始下一步，也不得声称任务已完成。仍有待办或进行中的条目时，宣布完成的回复无效。只有确定不做的环节才标取消，并在条目文字里写明原因。

### 目录结构

新文件一律以下列现有结构为准：

- `src/apps/` —— 可执行程序（`synergy-gui`/`synergy-core`/`synergy-daemon`）与共享资源
  （`res/branding`、`res/icons`）。
- `src/lib/` —— 库：`arch/`、`base/`、`client/`、`common/`、`gui/`、`io/`、`net/`、
  `platform/`、`server/`，以及 `app/`（包含 TuPig 的 `gui/` 和 `hooks/`）。线程相关代码放在 `base/mt/`。
- `src/tools/ci-probes/` —— Windows 安装验收探针。只有 CI 步骤显式指定目标时才编译，
  不进入默认构建，也不进 MSI 载荷。
- `src/translations/` —— 应用翻译文件。
- `src/cmake/` —— CMake 模块（`Synergy.cmake`、`Version.cmake` 等）；`deploy/` —— 打包；
  `scripts/` —— 用户入口，CI 专用辅助脚本及 SonarQube 等工具配置放 `scripts/ci/`。
- `extra/` 已不存在 —— 不要恢复；资源放到上述真正拥有它的位置。

### 构建与依赖策略

- 用户可见入口只有两个：`scripts/setup.bat`（一次性安装宿主工具链）与 `scripts/build.bat` / `scripts/build.sh`
  （分平台构建）。不应再有其他前置步骤。仓库根目录不放入口脚本。
- `scripts/bootstrap-vcpkg.{bat,sh}` 校验仓库内 `third_party/vcpkg` 的工具、端口树与 `.vcpkg-root`
  是否齐备，并从 `vcpkg.json` 读取固定 baseline；可重复执行，不联网克隆。
- C++ 工具链（MSVC / clang / gcc）、CMake、Ninja 是宿主前置条件，**不纳入仓库**。本地 macOS manifest
  构建还需要已选为活动开发者目录的完整 Xcode、pkgconf、Autoconf 及 autoconf-archive、Automake 和
  GNU Libtool，供固定端口构建使用。这些属于宿主构建工具；Qt、OpenSSL 及所有应用库依赖仍由 vcpkg 获取。
- 构建产物只有 64 位（`vcpkg.json` 的 `supports` 为 `x64 | arm64`）。不要增加 x86 / Win32 目标。
- Windows 上必须在 CMake 之前激活 MSVC 环境（`vcvarsall.bat x64`）。vcpkg 依赖 VC 环境变量来定位
  Visual Studio 实例；若缺少这些变量，在实例元数据没有 `isComplete` 标记的 Build Tools 上会报
  *"Could not locate a complete Visual Studio instance"*。`scripts/build.bat` 已自动处理，**不要删除**该步骤。
- 不要在静态 vcpkg triplet 下追加 `/MD`，也不要再引入依赖机器的 vcpkg 查找方式（`VCPKG_ROOT`、
  `C:\Users\<user>\vcpkg`）。
- **MSVC 运行库必须跟随 vcpkg triplet，而由 `CMakeLists.txt` 负责解析出它。**
  vcpkg 在普通 Windows 配置下**并不会**设置 `CMAKE_MSVC_RUNTIME_LIBRARY`：其
  `buildsystems/vcpkg.cmake` 仅在设置了 `VCPKG_CHAINLOAD_TOOLCHAIN_FILE` 时才 include 平台工具链
  （`scripts/buildsystems/vcpkg.cmake:209`），且从不给该变量默认值，因此
  `toolchains/windows.cmake` —— 即「依据 `VCPKG_CRT_LINKAGE` 推导运行库」的那个文件 —— 根本不会
  执行；`VCPKG_CRT_LINKAGE` 在项目作用域亦为空（已实测）。故项目改为**直接读取 triplet 文件**
  中的该设置（退路是 vcpkg 的 `-static` 命名约定），据此设 `/MT` 或 `/MD`，并在配置日志中打印
  实际来源。**不要把任一方写死**：强行指定 `/MT` 会让所有动态 CRT 配置 —— 正是 CI 两条 Windows 腿
  所用的 —— 以 `/MT` 链接 `/MD` 依赖并报 `LNK2038 RuntimeLibrary mismatch`。唯一的真实约束是
  ASan：它需要动态 triplet，`windows-msvc-asan` 预设已提供，配置阶段亦会校验。

**CI 的依赖例外（R5）及其义务。** `.github/actions/install-dependencies` 通过
`jurplel/install-qt-action` 安装 Qt，并以 `--classic` 运行 `johnwason/vcpkg-action` 仅装 OpenSSL，
因此 CI 的 Qt **不来自** `vcpkg.json`。这是有意为之：vcpkg 从源码构建 Qt，每条 CI 腿要数小时，而
manifest 仍是发布构建与所有本地构建的唯一真源。该例外附带三项要求：

1. CI 所用 Qt 版本必须 **≥ 项目下限**（`CMakeLists.txt` 的 `REQUIRED_QT_VERSION`，当前 6.7.0，
   RHEL 8 回退 5.13）。CI 现固定为 6.9.3 / 6.10.3 / 6.11.1。**升级时须重新核对该下限**，不要凭假设。
2. CI 的 Qt 是**共享**的，而 manifest 构建的是**静态** Qt。因此 CI **并未覆盖**发布所用的静态 Qt 路径。
   把 CI 绿灯当作**逻辑**上的证据，而非静态链接模型的证据；后者由本地 `scripts/build.bat release` 覆盖。
3. 任何必须保留的差异（例如针对某个 Qt 版本的适配）都须记录在此处或 `docs/build.md` ——
   CI 与发布之间未记录的差异，正是二者静默漂移的成因。
4. Windows 上 CI 使用**动态 CRT（`/MD`）**，而 manifest 的 Windows triplet 使用**静态 CRT（`/MT`）**；
   CI 的 Windows 腿从不覆盖 `/MT`。该路径请用本地 `scripts\build.bat release` 验证
   （运行库由 `CMakeLists.txt` 的运行库块依据 triplet 推导）。

### 测试套件

测试套件不入库：任何构建目标、CI 作业或文档都不得引用测试源码或测试目录。
请在你自己的本地检出里跑测试。提交信息、代码注释和文档都不得描述本机测试过程。

### 打包运行依赖完整性（RPACKAGE）

所有交付的 MSI、便携归档、macOS app/DMG 和 Linux 原生包都必须包含应用所需的第三方库及插件，包括传递依赖和许可声明。不能让构建机的 Qt、OpenSSL、包管理器或搜索路径补齐运行时缺失的应用依赖。静态构建只复制仍需动态链接的依赖；静态依赖的许可声明仍须随包交付。

宿主提供受支持的操作系统内核及 ABI、Windows 系统 API、macOS 的 `/usr/lib` 和 `/System/Library`，或 Linux 的 glibc/加载器及 POSIX shell/coreutils。显示服务、已安装字体和 GPU 驱动属于宿主组件。这些边界不能用于排除 Qt、OpenSSL、编译器可再分发运行库或应用插件。

包验证须解包到一次性目录，不安装依赖或服务；检查每个 PE/Mach-O/ELF 的依赖及目标架构，并在隔离设置与依赖搜索路径后启动。GUI 平台插件启动、core 加载启动、core 实际连接和硬件权限验收应分开报告。CI 预编译依赖检查不代表本机静态发布构建已通过。Flatpak 必须交付包含应用、runtime 和 extensions 的离线 OSTree 仓库归档，附带哈希及双语安装说明。单个应用包不足以交付，完整离线验收必须另有所有组件的证据。

### 交付约束 —— 不要把这些当缺陷「修复」

本节即权威清单。以下均为**有意设计**，不是缺陷：

- **Windows 安装版只装一个固定路径的主程序 `bin/synergy.exe` 和 `uninstall.exe`。** 默认启动界面，
  `--core` 启动共享核心，`--service` 启动服务；三种角色仍在独立进程中运行。服务保持会话 0 与安全桌面
  支持。独立 core 和 daemon 构建目标仅供开发/测试，不能进入 MSI。
- **便携包不注册服务。** 它运行桌面共享；不要为其恢复服务映像或自注册逻辑。
- **Windows 安装版应用文件是 `synergy.exe`。** 不得安装版本化 GUI 副本、`synergy-core.exe` 或
  `synergy-daemon.exe`。WiX 服务、防火墙、快捷方式和安装后启动均使用稳定主程序；macOS 与 Linux 保留
  各自现有入口。
- **macOS 交付的是 `.dmg` 内的 `.app` bundle**，而非裸二进制 —— 签名与公证都要求 bundle 结构。
- **本代码库中没有任何地方注册 Windows 服务，这是有意为之。**
  `synergy.exe` 无法自行安装：既无 `--install-service` 选项，也无 `CreateService` 调用。
  服务注册由 MSI 通过 `ServiceInstall` 提供。不要为了让旧文档「成真」而去实现自安装选项 ——
  `docs/troubleshooting.md` 记录的是真实做法（MSI 或 `sc create`）。

### 改动流程

1. 动手改代码前先给出方案，优先选择最小且正确的改动。
2. `main` 是唯一长期保留的分支。仅为满足 Pull Request 和分支保护要求使用临时 `feature/<主题>` 或 `fix/<主题>` 分支；一个提交只做一件逻辑独立的事，提交信息遵循中文 Conventional Commits（R10）。向 `main` 开 Pull Request，验证通过后合并，整合完成后删除临时分支。不要直接推送到受保护的 `main`。
3. 必须有证据验证（构建日志、命令输出、真实运行）。严禁仅凭推理声称通过。
4. 代码变更须同步更新 GitHub Issues（问题追踪；关联 issue 验证通过后关闭并附证据）。

### 已知环境陷阱

- `third_party/vcpkg/.git` 的 HEAD 就是 `vcpkg.json` 的 `builtin-baseline` 提交；vcpkg 解析 baseline
  时在该目录查 Git 历史。删掉这个 `.git`（或让它落到外层项目仓库）会让配置报
  `versions/baseline.json ... failed with exit code 128`。
- `third_party/vcpkg/` 里的 `packages/`、`buildtrees/`、`downloads/`、`installed/` 是包管理器运行时
  目录，不入库，也不计入 `third_party/lock.json` 的树摘要。
- **GitHub 链路慢或抖动时**：首次配置需要下载大体积资源（Strawberry Perl 约 290 MB，为 OpenSSL
  所需；随后还有 Qt 6 源码）。链路不稳时传输可能中途停住。vcpkg 会把这些文件缓存于
  `third_party/vcpkg/downloads/`，已存在的文件会被复用，因此**重新运行构建脚本即可有效续传** —— 不要为了
  “干净重来”而删除该目录。vcpkg 会用记录的 SHA-512 校验每个资源，写入不完整的文件会被拒绝而非误用。
- `third_party/vcpkg/downloads/` 与 vcpkg 二进制缓存是重复构建成本低的关键，请在两次构建之间保留它们。
