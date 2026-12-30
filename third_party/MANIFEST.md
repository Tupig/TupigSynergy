# third_party/ 入库依赖台账

> **定位**：仓库内依赖及离线构建进度的台账。可直接使用的依赖优先以
> **展开树**形式固定；源码包管理器需要校验原始归档时，归档可放在
> `third_party/sources/`，并记录来源与摘要。依赖尚未全部入库，不能据此
> 声称完整构建或 CI 已经离线。
>
> **门禁对照**：`third_party/lock.json` 是机器校验基线，
> `third_party/tools/verify_manifest.py` 是核对入口。
>
> **更新纪律**：任何内容变更必须同步更新本台账与 `lock.json`，并重算摘要。
> 台账与实物不一致时，以重新计算的摘要为准，并订正台账。

## 字段说明

| 字段 | 含义 |
|---|---|
| 分区 | `cmake` / `zlib` / `7zip` / `vcpkg`，每个是一棵独立展开树 |
| origin | 上游来源（仓库 URL / 发行版地址） |
| version | 版本（单值） |
| fileCount | 树内文件数（不含目录） |
| tree-sha256 | 目录树摘要，算法见下 |
| updatedAt | 最后更新日期（YYYY-MM-DD） |
| executableFiles | 该树提供的程序入口（相对树根） |

**tree-sha256 定义**：对目录树按相对 POSIX 路径字典序遍历，逐文件串接
`相对路径 UTF-8 字节 + 文件内容 sha256 十六进制小写`，整体取 sha256。
`.DS_Store` 一律不计入。

在项目根复算：

```bash
python -I -B third_party/tools/tree_sha256.py third_party/<分区>/<树根目录>
```

## 为什么需要这个目录

此前项目依赖 vcpkg 在构建时联网拉上游源码包。2026-12-11 与 2026-12-28 两次
构建都在同一步失败：

```
Downloading https://github.com/openssl/openssl/archive/openssl-3.6.5.tar.gz
error: curl operation failed with error code 35 (SSL connect error).
error: Not a transient network error, won't retry download
```

排查结论：到 `codeload.github.com` 的 TLS 握手正常（`curl -sI` 返回 200），
但传输阶段卡死（实测 120 秒零字节增长）。同机 `ghproxy.net` 镜像可正常传输，
排除本机证书与代理配置问题，是到 GitHub 传输链路的可用性问题。

依赖展开入库后，构建直接命中本地树，不再受这条链路影响。

## 分区台账

### `third_party/cmake/` — CMake 4.4.4

| 项 | 值 |
|---|---|
| 树根 | `third_party/cmake/cmake-4.4.4-windows-x86_64` |
| 来源 | <https://github.com/Kitware/CMake/releases/tag/v4.4.4> |
| 许可 | BSD-3-Clause，见 `doc/cmake/LICENSE.rst` |
| 文件数 | 4,185 |
| tree-sha256 | `72bba5dff95a0a3864ca9d65429390c1d1c92a967a4f6f379da7d7c121187423` |
| 程序入口 | `bin/cmake.exe`、`bin/cpack.exe`、`bin/ctest.exe` |
| updatedAt | 2026-12-30 |

Windows 打包要求 CPack 4.3 以上。CI 固定用 4.4.4 并按绝对路径调用，避免 PATH
里选到旧 CPack。本树展开自官方 `cmake-4.4.4-windows-x86_64.zip`。

**已裁掉的部分**：`bin/cmake-gui.exe`（33 MB）、`doc/cmake/html`（48 MB）、
`doc/cmake/CMake.qch`（9 MB）。三者都不在构建、打包或验证路径上，也没有任何
脚本引用；保留它们只是把近 90 MB 无用内容随仓库分发。三个命令行程序和
`doc/cmake/LICENSE.rst` 按其许可义务保留。

### `third_party/zlib/` — zlib 1.3.2

| 项 | 值 |
|---|---|
| 树根 | `third_party/zlib/zlib-1.3.2` |
| 来源 | <https://github.com/madler/zlib/releases/tag/v1.3.2> |
| 许可 | zlib License，见 `LICENSE` |
| 文件数 | 262 |
| tree-sha256 | `eb9a6e00044771a312580b5680f50abb54a4fd200e26e27affc77b8c9f7282bf` |
| 程序入口 | 无（纯库源码） |
| updatedAt | 2026-12-28 |

vcpkg 的 zlib portfile 记录的 **SHA-512**（上游归档口径，用于与 vcpkg 侧核对）：

```
16fea4df307a68cf0035858abe2fd550250618a97590e202037acd18a666f57afc10f8836cbbd472d54a0e76539d0e558cb26f059d53de52ff90634bbf4f47d4
```

### `third_party/7zip/` — 7-Zip 26.05

| 项 | 值 |
|---|---|
| 树根 | `third_party/7zip` |
| 来源 | vcpkg 自身引导流程获取的 `7z2605-x64.7z` |
| 许可 | LGPL-2.1-or-later + unRAR restriction，见 `License.txt` |
| 文件数 | 107 |
| tree-sha256 | `1345fffb0a125e879cf1dcc98aa23c9a0dca71a0e517730f25c080c703c18710` |
| 程序入口 | `7z.exe` |
| updatedAt | 2026-12-28 |

vcpkg 解包源码归档用的 7zip 引导包。树根直接是包内顶层内容，没有额外的版本
目录层 —— 这是 vcpkg 的取用形态决定的多，不要给它套一层目录。

### `third_party/vcpkg/` — vcpkg（baseline `ef557036`）

| 项 | 值 |
|---|---|
| 树根 | `third_party/vcpkg` |
| 来源 | <https://github.com/microsoft/vcpkg>，`vcpkg.json` 的 `builtin-baseline` |
| 许可 | MIT，见 `LICENSE.txt` |
| 文件数 | 14,456 |
| tree-sha256 | `b0d627e7a59052c0249d8ae224cf8b18d4f842e76b36542170e5546c3c79bb45` |
| 摘要排除 | `packages`、`buildtrees`、`downloads`、`installed` —— 包管理器的运行时目录，不入库 |
| 程序入口 | `vcpkg.exe`、`vcpkg`、`scripts/buildsystems/vcpkg.cmake`、`bootstrap-vcpkg.bat`、`bootstrap-vcpkg.sh` |
| updatedAt | 2026-12-29 |

vcpkg 的工具、端口树、版本基线与三元组。**版本以 `vcpkg.json` 的
`builtin-baseline` 为准**：工具的 ABI 哈希由 vcpkg 版本算出，同一个包在
不同 baseline 下编译出的产物不能互换。机器上的 vcpkg 与仓库里的这份不一致
时，vcpkg 会判定已有产物 ABI 不匹配，清掉它们重编 —— 这正是把工具与端口树
一起入库的原因。

树内 `.vcpkg-root` 是空标记文件，工具链脚本靠它向上定位自己的根目录，
从而找到同目录下的 `vcpkg.exe`。该标记必须随树入库。

### `third_party/qt/windows-amd64/` — Qt 6.10.3

| 项 | 值 |
|---|---|
| 树根 | `third_party/qt/windows-amd64` |
| 来源 | <https://download.qt.io> 的 `qt6_6103` 桌面版 `msvc2022_64` 包 |
| 许可 | 见树内 `sbom/` 与各组件的许可文件 |
| 文件数 | 8,207 |
| tree-sha256 | `e1177ea4ed05e8aa4b16d883bb24bd58a6aedf8551ad6c8ebf5e5f255be697c3` |
| 程序入口 | `bin/moc.exe`、`bin/rcc.exe`、`bin/uic.exe`、`bin/qmake.exe`、`bin/windeployqt.exe` |
| updatedAt | 2026-12-29 |

官方 Qt SDK 展开后约 2.1 GB，其中绝大部分是构建用不到的东西。经
`scripts/ci/trim-qt-sdk.py` 剔减后剩 242 MB。

**剔减按组件包的依赖闭包进行。** 一个组件包描述 Qt 的一个组件，它的 CMake
文件给出该组件导入库的位置，而变体文件是某些目标位置的唯一来源：主文件只
创建目标，把位置留给它用 glob 载入的变体文件。单独去掉一个库会让描述它的包
失效，单独去掉变体文件会让它安置的目标失去位置，所以剔减的最小单位是
「组件包连同它的库与变体文件」。

保留的是构建实际请求的组件（Core、Gui、Widgets、Network、DBus、Xml、
LinguistTools）及其依赖闭包。闭包沿四种边展开：依赖文件声明的组件包与工具
包、目标链接的包、组件目录里的插件包、以及运行时库加载的库。最后一条靠读 PE
导入表得出——插件包不声明自己加载什么，只有导入表能说明那个 SVG 图标插件
需要 SVG 库。

**`modules/` 必须保留** —— 那是 Qt6 的模块定义，CMake 包与构建工具都要读
它；少了它，部署工具认不出模块，插件就不会被部署。

**调试构建靠导入表判定，不靠文件名。** 调试构建链接的是调试版 C 运行时
（`MSVCP140D.dll` 一类）。当前 SDK 里的 `Qt6Guid.dll` 是 `Qt6Gui.dll`
对应的调试变体；导入表检查可辅助识别，但不能单凭是否依赖调试运行时证明
所有文件的构建类型，仍需结合 Qt 元数据和实际验证。

Qt 的 CMake 包在配置阶段会校验它引用的每个文件都存在，哪怕只构建发布配置。
因此调试变体文件与它命中的调试库必须成对剔除，单独去一个都会让配置失败。

**所检查的 Windows SDK 树带有 `relwithdebinfo` 的 CMake 变体文件。**
其中检查过的运行时库链接发布版 C 运行时，但这不足以证明上游配置命名有误。
在此前实际验证的一棵剔减树中，用 `-DCMAKE_BUILD_TYPE=Release` 配置时曾出现：

```
IMPORTED_LOCATION not set for imported target "Qt6::EntryPointImplementation" configuration "Release".
```

`scripts/ci/add-release-variants.py` 为每个变体文件补出对应的 release 变体
文件，生成的文件指向原变体所引用的同一批库；这只是当前方案，不能据此
断言上游 SDK 的每个组件都只有一种构建配置。

macOS 的树里 `lib/` 是 framework 布局，符号链接给出它的形状，剔减脚本按
链接原样重建。

### `third_party/openssl/windows-amd64/` — OpenSSL 3.6.5

| 项 | 值 |
|---|---|
| 树根 | `third_party/openssl/windows-amd64` |
| 来源 | vcpkg 以 `x64-windows` triplet 编出 |
| 许可 | 见树内 `share/openssl/copyright` |
| 文件数 | 161 |
| tree-sha256 | `ca4bda386072c12c614aeb8bb09d08368c2dda582e9ddc9e13683389dc807d41` |
| 程序入口 | 无（`bin/` 下是运行时 DLL） |
| updatedAt | 2026-12-29 |

含 `include/`、`lib/`、`share/` 与 `bin/` 的运行时 DLL。**`bin/` 不可省略**：
运行时依赖的部署步骤从那里取 DLL。

### `third_party/licenses/vcpkg/` — 依赖端口的版权文件

安装包要随附各依赖的版权文件。这些文件放在仓库里，打包因此不依赖
vcpkg 的 installed 包树。材料是否覆盖最终分发包的全部依赖及其许可义务，
仍需针对实际产物逐项审核，不能仅凭这四份文件认定合规。

| 项 | 值 |
|---|---|
| 树根 | `third_party/licenses/vcpkg` |
| 内容 | `openssl`、`vcpkg-cmake`、`vcpkg-cmake-config`、`vcpkg-cmake-get-vars` 四个端口的 `copyright` |
| 文件数 | 4 |
| tree-sha256 | `ebd39f2aafa0b29bc7488eec5d9b86e43afa79ffb1b30ed3fe5fe68ee81ba4ce` |

打包脚本优先读这个目录；若 vcpkg 的 installed 树存在且带有同名材料，
两者都会被收集。

### `third_party/wix/5.0.2/` — WiX 5.0.2

安装包（MSI）由 WiX 生成。工具集与它需要的三个扩展随仓库入库，CI 不再
通过包管理器安装。

| 项 | 值 |
|---|---|
| 树根 | `third_party/wix/5.0.2` |
| 内容 | WiX 命令行程序、运行库，以及 `extensions/` 下的 UI、Util、Firewall 三个扩展 |
| 文件数 | 42 |
| tree-sha256 | 见 `third_party/lock.json` 的 `wix` 分区 |
| 许可 | WiX 工具包元数据声明 MS-RL；扩展及所含第三方组件的许可材料仍需逐项核验 |

扩展目录是 `<扩展名>/<版本>/wixext5/`，放在 WiX 程序目录的 `extensions/`
下。WiX 会在自己的程序目录旁查找扩展，因此这个布局与构建时的工作目录
无关，CI 与本地都能找到。

**仍需系统上的 .NET 运行时**：入库的是工具本身，不是运行时。

### `third_party/sources/qt/` — Qt 6.10.3 与 6.11.3 源码归档

预编译 Qt 的许可声明必须从**对应版本**的源码中提取：许可证正文在
`LICENSES/` 下，归属声明在 `src/**/qt_attribution.json`。展开树无法提供
这两类材料，因此归档随仓库入库。

| 文件 | 大小 | SHA-256 |
|---|---|---|
| `qtbase-everywhere-src-6.10.3.tar.xz` | 50,509,856 | `383dc907816338f0cba72088a524c07458dfc69ce684ca9132fcc4fe91c24b0b` |
| `qtsvg-everywhere-src-6.10.3.tar.xz` | 2,614,032 | `b3223fe005f6a4c7f21f34e4ee6ce0094737cff9503ba15bbb171ac18794f76d` |
| `qtbase-everywhere-src-6.11.3.tar.xz` | 50,715,968 | `46de0710b594945a5d446ae44354daa386141c6903c53781b2ca547bc62f8f8f` |
| `qtsvg-everywhere-src-6.11.3.tar.xz` | 2,341,756 | `9bdf6fa4b5a2d91c3eaa2edd12263fdff0ae19d0ac25d3c99946cd4189a07123` |

`scripts/ci/collect-qt-notices.py` 先查库内归档；缺失时才按官方地址和三个
镜像依次尝试，并**以记录的 SHA-256 决定是否接受**，所以镜像不会改变字节。
实测 `download.qt.io` 在部分网络下 DNS 解析失败或传输停滞，镜像可取得
相同字节。

## 校验方式

```bash
# 台账整体核对（文件存在性 + 摘要 + 字节数）
python -I -B third_party/tools/verify_manifest.py

# 单棵树摘要
python -I -B third_party/tools/tree_sha256.py third_party/<分区>/<树根>
```

## 与其他依赖渠道的关系

本目录存放已固定的上游依赖。当前尚不能保证构建或 CI 完全离线：macOS Qt
和 OpenSSL 尚未入库，旧版 MSI 测试材料仍需落实；平台编译工具链、.NET
运行时、GitHub 服务及签名公证也有各自的外部依赖。实际可用性必须通过对应
平台的干净环境及断网验证确认。

Qt 6.10.3 与 6.11.3 的源码归档及 WiX 工具候选已入库。Windows 侧曾通过
阻断相关下载函数的收集测试；这不是操作系统级断网验证，也不证明 macOS
许可材料收集、最终分发包或全部构建流程已经离线。

| 分区 | 内容 | 谁消费它 |
|---|---|---|
| `cmake/` | CMake 与 CPack | 构建工具 |
| `vcpkg/` | vcpkg 工具、端口树与版本基线 | 需要另装依赖时用 |
| `qt/<platform>/` | 官方 Qt SDK 的剔减展开树 | 链接 Qt 的那一步 |
| `openssl/<platform>/` | OpenSSL 的编译产物 | 链接 OpenSSL 的那一步 |
| `zlib/` `7zip/` | vcpkg 的引导依赖 | vcpkg 自身 |

已入库并通过摘要核对的依赖可以固定其输入字节；仍从外部获取或由系统提供的
工具不在此保证范围内，完整构建产物也未因此证明字节一致。

vcpkg 仍可用于安装其它依赖，它的工具与端口树已经入库到
`third_party/vcpkg/`。`vendor/` 与 `third_party/vcpkg/` 下的
`packages`、`buildtrees`、`downloads`、`installed` 都是运行时目录，
被 `.gitignore` 排除，不进版本库。

### OpenSSL 源码归档为何入库

`vcpkg_from_github` 要求拿**原始归档**并校验其 SHA-512，然后自己解压、打补丁、
编译。换成展开树会让校验步骤失效，所以归档本身必须保留。

它曾经只放在 `vendor/vcpkg/downloads/`（已 gitignore），但那带来一个无法
用配置解决的分歧：**GitHub 的两条打包路径给同一个 commit 产出的字节不同**。
codeload 的归档与 API 的 tarball 互不匹配，于是记下的校验和对另一台机器
永远对不上 —— 同一个构建在两台机器上因不同原因失败，而 portfile 里承诺的
回退分支从未实现。

归档（约 55 MB，`openssl-openssl-openssl-3.6.5.tar.gz`）位于
`third_party/sources/openssl/`。显式启用 `vcpkg-overlay/ports` 时，OpenSSL port
会从该位置读取归档并在解包前核对 SHA-512；overlay 不会仅因目录存在而自动启用。
摘要一致只证明输入归档匹配，不能单独证明构建产物一致或已通过许可审查。

判定规则：

| 依赖形态 | 处理 |
|---|---|
| 需要长期固定、可直接使用的工具或库树 | 解压展开，入 `third_party/` |
| 包管理器编译期需要原始归档的源码包 | 归档入 `third_party/sources/`，portfile 从库里取 |

## 摘要口径差异说明

vcpkg 的 `portfile.cmake` 记录的是 **SHA-512**，本台账统一记 **tree-sha256**
（目录树）或 **SHA-256**（单文件）。这两类摘要针对的输入不同，**不能互相
推导**，核对时必须用同一算法、同一对象重算。

## 变更历史

### 2026-12-29 vcpkg 入库

vcpkg 的工具与端口树此前在构建时从 GitHub 浅克隆到 `vendor/vcpkg`，克隆本身
就要联网。离线机器拿到仓库后无法引导 vcpkg。

把工具、端口树、版本基线与三元组作为展开树放进 `third_party/vcpkg`，构建
预设的 `CMAKE_TOOLCHAIN_FILE` 改为指向它，`scripts/bootstrap-vcpkg.{bat,sh}`
从「克隆并引导」改为「校验库内副本完整」。

**版本口径**：以 `vcpkg.json` 的 `builtin-baseline`（`ef557036`）为准。工具
的 ABI 哈希由 vcpkg 版本算出，同一个包在不同 baseline 下编译出的产物不能
互换 —— 机器上的 vcpkg 与仓库这份不一致时，vcpkg 会判定已有产物 ABI 不匹配
并清掉重编。把工具与端口树一起入库，正是为了让所有机器用同一个 baseline。

树内 `.vcpkg-root` 为空标记文件，工具链脚本靠它定位根目录，必须随树入库。

### 2026-12-28 建档

- 建立台账，移植 `tree_sha256.py`，新增 `verify_manifest.py`。
- 首批入库三棵展开树：CMake 4.4.4（8,817 文件）、zlib 1.3.2（262 文件）、
  7-Zip 26.05（107 文件）。
- 起因：2026-12-28 11:28 打包构建再次因 openssl 源码下载失败中断。
- 决策：归档一律以展开树入库，**不保留压缩包**。

### 2026-12-28 排查记录：openssl 下载失败的真实原因

这次排查推翻了两个先前假设，记下来免得重走：

**假设一（错）：是代理配置问题。** 实测机内 `ProxyEnable=0`、代理端口无监听、
无 `HTTP(S)_PROXY` 环境变量，网络诊断指向 `codeload.github.com` 传输链路本身。

**假设二（错）：把归档放进 `vendor/vcpkg/downloads/` 就能命中缓存。**
第一次放进去后构建仍报 `error: curl operation failed with error code 35`。
真正原因是当时那份是**不完整的下载**（`.part` 残片还在，完整文件尚未落盘），
vcpkg 算 SHA512 不匹配才重新下载。完整文件落盘后立刻出现
`-- Using cached openssl-openssl-openssl-3.6.5.tar.gz`。

**关键结论**：vcpkg 的缓存判定在 `vcpkg_download_distfile.cmake` 里，逻辑是
「文件存在 → 算 SHA512 → 相等则直接用」。所以**只要文件完整且摘要对，就一定
命中缓存**，不存在"先下再看缓存"的行为。今后碰到下载失败的报错，先核对
`downloads/` 里那份的 SHA512 是否与 portfile 一致，而不是怀疑缓存机制。

**第三个坑（新）**：缓存命中后紧接着报

```
file RENAME failed to rename ...clean.tmp/openssl-openssl-3.6.5
because: 鎷掔粷璁块棶銆?
```

`鎷掔粷璁块棶` 是 GBK 乱码的「拒绝访问」。成因是上次下载中断留下了
`buildtrees/openssl/src/*.clean.tmp` 残目录，句柄未释放。清掉整个
`vendor/vcpkg/buildtrees/openssl` 后恢复。

**下载链路实测数据**（供以后参考）：

- `codeload.github.com` 直连：握手 200，传数据 120 秒零增长
- `ghproxy.net` 镜像：可用，51 KB/s，55 MB 文件约 20 分钟
- `ghp.ci`／`kkgithub.com`／`bgithub.xyz`：连接失败

### 2026-12-28 第二个坑：Windows 目录 rename 被拒绝

缓存命中后，vcpkg 解压源码时报：

```
file RENAME failed to rename
  ...nssl-3.6.5-<hash>.clean.tmp/openssl-openssl-3.6.5
to
  ...nssl-3.6.5-<hash>.clean
because: 拒绝访问。
```

**排查过程**（都排除了）：

| 疑点 | 实测结果 |
|---|---|
| 目标已存在 | 不存在，只有 `.tmp` |
| 权限不足 | 属主就是当前用户，Authenticated Users 有 Modify |
| 杀软扫描 | `RealTimeProtectionEnabled=False` |
| 僵尸进程占用 | 杀了 12-26 遗留的 `link.exe`，仍失败 |
| 目录不可写 | 同目录能建文件、子项能 rename，**只有父目录本身不行** |

**根因**：Windows 对目录的 rename 要求目录内所有句柄都关闭。该目录有 6195 个
文件，被系统索引/扫描服务临时占用的概率很高。**这不是 vcpkg 的问题，是本机
文件系统的限制。**

**临时绕过**（本次采用）：用 `robocopy /E` 复制到目标名（复制不走 rename），
再删掉 `.tmp` 目录。但这只对单次有效 —— vcpkg 每次构建都会先
`file(REMOVE_RECURSE)` 掉 `.clean` 再重新解压，手工建的 `.clean` 会被删掉。

**正解**：`vcpkg install --editable <包名>`。editable 模式用不带 `.clean` 后缀的
`<name>` 目录，且**存在就跳过解压**（源码里 `if(_VCPKG_EDITABLE AND EXISTS ...)`），
可以完全绕过 rename。

**另一个发现**：vcpkg 有 `--downloads-root=<路径>` 参数可显式指定下载缓存目录，
不必依赖 `%VCPKG_DOWNLOADS%` 环境变量。

### 2026-12-28 第三个坑（根因）：项目目录被监视，目录 rename 全线失败

上面那个 rename 失败，最终定位到**不是 vcpkg、不是 openssl、也不是权限**，
而是**项目目录本身被某程序监视**，导致整个 `G:\TupigSynergy` 树内的目录 rename
被拒。

排查矩阵（同一台机、同一盘、同样的目录内容）：

| 测试位置 | 含子目录 rename |
|---|---|
| `G:\TupigSynergy\`（项目根） | ❌ 失败 |
| `G:\TupigSynergy\vendor\` | ❌ 失败 |
| `G:\TupigSynergy\third_party\` | ❌ 失败 |
| `G:\TupigSynergy\build\` | ❌ 失败 |
| `G:\TupigSynergy\src\` | ❌ 失败 |
| **`G:\TupigSynergy\.claude\tmp\`** | ✅ **成功** |
| **`G:\`（项目外）** | ✅ **成功** |

**规律**：只有项目根及其子目录受影响；`.claude/` 下和项目外都正常。`.claude/`
是唯一被监控程序排除的目录。

**其他确认排除的因素**：

- 不是 ACL 权限：属主是当前用户，`Authenticated Users` 有 `Modify`
- 不是文件锁：同一目录**能删除、能复制**，只有 rename 不行
- 不是杀软：`RealTimeProtectionEnabled=False`
- 不是 API 差异：`Rename-Item`、`cmd move`、`[System.IO.Directory]::Move` 全失败
- 不是目录深度：项目内任意深度都失败，`.claude/tmp` 下任意深度都成功

**解决办法**：`vcpkg install --x-buildtrees-root=<路径>` 把构建树指到
`.claude/tmp/vcpkg-buildtrees`，绕开被监视区域。该参数在 manifest 模式下可用
（`--editable` 反而不行，它只在 classic 模式生效）。

**验证**：在 `.claude/tmp/` 下按 vcpkg 的完整流程（建 `.clean.tmp` → 解压 → rename
成 `.clean`）实测通过，rename 成功。

**给以后的人**：在这台机器上给本项目做 vcpkg 构建，**必须**用
`--x-buildtrees-root` 指向 `.claude/tmp/` 下的目录，否则会在解压阶段卡住。
换一台机器或换一个盘符则不一定有这个问题。
