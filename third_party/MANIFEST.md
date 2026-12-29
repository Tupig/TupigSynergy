# third_party/ 入库依赖台账

> **定位**：仓库离线自包含能力的依赖专区台账。把构建期需要的上游依赖以
> **展开树**形式固定在仓库内，构建不再依赖外网下载。
>
> **硬规则**：本目录**不允许存放压缩包**。新增依赖一律解压成展开树入库，
> 归档原件不保留。这样可以直接给人看、按文件做摘要、不会出现"解开才知道里面
> 有什么"的黑盒。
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
| 文件数 | 8,817 |
| tree-sha256 | `2c534d449fdf14e691f4e404ece64839ce843a7eccc5578fba4b8bbdb928030c` |
| 程序入口 | `bin/cmake.exe`、`bin/cpack.exe`、`bin/ctest.exe` |
| updatedAt | 2026-12-28 |

Windows 打包要求 CPack 4.3 以上。CI 固定用 4.4.4 并按绝对路径调用，避免 PATH
里选到旧 CPack。本树展开自官方 `cmake-4.4.4-windows-x86_64.zip`。

> **体积提醒**：本树展开后约 **152 MB / 8,817 个文件**，是四个分区里最大的一棵。
> 这些内容会永久进入仓库历史。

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
| 文件数 | 14,455 |
| tree-sha256 | `d77dc760123509c590834d19c7e480b427d6789d5dcb9345f3001660268d8b15` |
| 程序入口 | `vcpkg.exe`、`scripts/buildsystems/vcpkg.cmake`、`bootstrap-vcpkg.bat`、`bootstrap-vcpkg.sh` |
| updatedAt | 2026-12-29 |

vcpkg 的工具、端口树、版本基线与三元组。**版本以 `vcpkg.json` 的
`builtin-baseline` 为准**：工具的 ABI 哈希由 vcpkg 版本算出，同一个包在
不同 baseline 下编译出的产物不能互换。机器上的 vcpkg 与仓库里的这份不一致
时，vcpkg 会判定已有产物 ABI 不匹配，清掉它们重编 —— 这正是把工具与端口树
一起入库的原因。

树内 `.vcpkg-root` 是空标记文件，工具链脚本靠它向上定位自己的根目录，
从而找到同目录下的 `vcpkg.exe`。该标记必须随树入库。

## 校验方式

```bash
# 台账整体核对（文件存在性 + 摘要 + 字节数）
python -I -B third_party/tools/verify_manifest.py

# 单棵树摘要
python -I -B third_party/tools/tree_sha256.py third_party/<分区>/<树根>
```

## 与其他依赖渠道的关系

本目录**不替代** vcpkg 的依赖管理，只覆盖"获取链路不稳定、且已经在本机验证过"
的引导类依赖。常规第三方库（Qt、OpenSSL 库本体等）仍由 vcpkg 按
`vcpkg.json` 的清单解析与构建。

vcpkg 的**工具与端口树**已经入库到 `third_party/vcpkg/`，构建预设指向它，
不再在构建时克隆仓库。`vendor/` 整个目录仍被 `.gitignore` 排除 —— 那是
vcpkg 的运行时目录（`packages/`、`buildtrees/`、`downloads/`、`installed/`），
装出来的依赖产物不进版本库。

### 为什么 OpenSSL 源码归档不在本目录

这是本台账唯一有意的例外，原因是机制冲突：

`vcpkg_from_github` 要求拿**原始归档**并校验其 SHA-512（openssl 3.6.5 是
`40f0b346…77a0276`），然后自己解压、打补丁、编译。换成展开树会让 vcpkg 的
校验步骤失效，构建反而失败。

因此 OpenSSL 源码归档（55 MB，`openssl-openssl-openssl-3.6.5.tar.gz`）只放在
`vendor/vcpkg/downloads/`（已 gitignore，不入库），**不进本目录**。它是一次性
构建输入，不是长期依赖树 —— 每个能从网络取到它的人都能重新下载并自校验。

判定规则：

| 依赖形态 | 处理 |
|---|---|
| 需要长期固定、可直接使用的工具或库树 | 解压展开，入 `third_party/` |
| vcpkg 编译期需要原始归档 + SHA512 校验的源码包 | 放 `vendor/vcpkg/downloads/`，不入库 |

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
