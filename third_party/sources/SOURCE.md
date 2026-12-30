# 依赖来源说明

本目录记录 `third_party/` 各展开树的获取方式、校验值和更新流程。

**本目录以展开树为主，但保留两类归档**：

1. 包管理器在编译期必须校验原始归档的源码包（OpenSSL），归档留在
   `sources/openssl/`；
2. 预编译 Qt 的许可声明必须从对应版本的源码中提取许可证正文与归属
   声明，Qt 源码归档留在 `sources/qt/`，由
   `scripts/ci/collect-qt-notices.py` 在校验摘要后提取。

除这两类外，其它依赖一律解压成展开树入库，归档原件用完即删。
各树的实际位置见 `../lock.json` 的 `path` 字段。

## 为什么不都留展开树

1. **可审**：展开树能直接看到每个文件，压缩包是黑盒。
2. **可校验**：按文件逐个算摘要，比整个归档的单个摘要更能定位问题。
3. **好对比**：升级时 `diff -r` 就能看出上游改了什么。

## 例外：两类必须保留原始归档的依赖

| 依赖 | 原因 |
|---|---|
| OpenSSL 源码包 | `vcpkg` 的 portfile 要求原始归档并校验其 SHA-512，展开树会让该校验失效。 |
| Qt 源码包 | 预编译 Qt 的许可声明要从源码中的 `LICENSES/` 与 `qt_attribution.json` 提取，展开树无法提供与版本严格对应的这两类材料。 |

## 各依赖来源

### CMake 4.4.4 → `third_party/cmake/cmake-4.4.4-windows-x86_64`

- 上游：<https://github.com/Kitware/CMake/releases/tag/v4.4.4>
- 取用文件：`cmake-4.4.4-windows-x86_64.zip`
- 展开后：4,185 文件 / 约 64 MB
- 裁掉：`bin/cmake-gui.exe`、`doc/cmake/html`、`doc/cmake/CMake.qch`（都不在构建路径上）
- 许可：BSD-3-Clause，见树内 `doc/cmake/LICENSE.rst`
- 摘要：`tree-sha256=72bba5dff95a0a3864ca9d65429390c1d1c92a967a4f6f379da7d7c121187423`

### zlib 1.3.2 → `third_party/zlib/zlib-1.3.2`

- 上游：<https://github.com/madler/zlib/releases/tag/v1.3.2>
- 取用文件：`madler-zlib-v1.3.2.tar.gz`
- 展开后：262 文件 / 约 4 MB
- 许可：zlib License，见树内 `LICENSE`
- 摘要：`tree-sha256=eb9a6e00044771a312580b5680f50abb54a4fd200e26e27affc77b8c9f7282bf`
- vcpkg portfile 记录的 **SHA-512**（归档口径，与树摘要不可互推）：

  ```
  16fea4df307a68cf0035858abe2fd550250618a97590e202037acd18a666f57afc10f8836cbbd472d54a0e76539d0e558cb26f059d53de52ff90634bbf4f47d4
  ```

### 7-Zip 26.05 → `third_party/7zip`

- 上游：vcpkg 引导流程获取的 `7z2605-x64.7z`
- 展开后：107 文件 / 约 6 MB
- 许可：LGPL-2.1-or-later + unRAR restriction，见树内 `License.txt`
- 摘要：`tree-sha256=1345fffb0a125e879cf1dcc98aa23c9a0dca71a0e517730f25c080c703c18710`
- 注意：树根直接是包内顶层内容，没有额外版本目录层。

## 更新流程

1. 在能正常访问上游的机器上下载新版本归档。
2. 解压到对应分区的树根目录（保持包内原始目录结构）。
3. 算树摘要：

   ```bash
   python -I -B third_party/tools/tree_sha256.py third_party/<分区>/<树根>
   ```

4. 更新 `../lock.json` 的 `treeSha256`、`fileCount`、`version`。
5. 更新 `../MANIFEST.md` 对应分区的表格。
6. 跑校验；按上面的例外规则保留 OpenSSL 与 Qt 源码归档，其余归档是否清理须先确认，再提交。

```bash
python -I -B third_party/tools/verify_manifest.py
```

## 摘要口径

| 对象 | 算法 |
|---|---|
| 单文件 | SHA-256 |
| 目录树 | tree-sha256（定义见 `../MANIFEST.md`） |
| vcpkg portfile | SHA-512（上游归档口径，不通用） |

三种口径针对的输入不同，**不能互相推导**。核对时必须用同一算法、同一对象重算。

## 例外：OpenSSL 源码归档

OpenSSL 源码归档随仓库入库于 `third_party/sources/openssl/`。显式启用
`vcpkg-overlay/ports` 时，其 OpenSSL port 从那里解包并在解包前核对 SHA-512；
仅有该目录并不会自动启用 overlay。
以下信息对应当前库内文件，不能与其他打包路径生成的归档混用：

- 文件名：`openssl-openssl-openssl-3.6.5.tar.gz`
- 大小：55,258,376 字节
- SHA-512：
  `03367f48b57ab42a6d14ce39707a69b41fcd015487449b5ffeb6c9cd33081e25ac86112acc1bfeb47362805ad58ba79a5f5c8098f24902f87c25346cc2a52c86`
- 上游项目：<https://github.com/openssl/openssl>
- 实测：`codeload.github.com` 直连会卡死，用 `ghproxy.net` 镜像可下
  （约 30 KB/s，55 MB 需 30 分钟以上）

**镜像的一个坑**：`ghproxy.net` **不支持 HTTP Range 请求**，断点续传会报
`curl: (33) HTTP server does not seem to support byte ranges. Cannot resume.`。
所以必须**一次下完**，中途断了只能删掉重来。下载完成后务必用 SHA512 核对，
不完整文件（常见只有 40 MB 左右）会被 vcpkg 拒绝，而 vcpkg 的报错只说
「curl error 35」，看不出其实是文件不全。

### Qt 6.10.3 与 6.11.3 源码归档 → `third_party/sources/qt/`

预编译 Qt 的许可声明需要对应版本的源码：`scripts/ci/collect-qt-notices.py`
从归档里提取 `LICENSES/` 下的许可证正文与 `src/**/qt_attribution.json` 归属
声明，并核对每个文件的摘要。当前收集逻辑使用原始归档并检查固定摘要；
已入库的版本可使用这些文件，但缺失其他版本或模块时仍可能访问外部站点。

| 文件 | 大小 | SHA-256 |
|---|---|---|
| `qtbase-everywhere-src-6.10.3.tar.xz` | 50,509,856 字节 | `383dc907816338f0cba72088a524c07458dfc69ce684ca9132fcc4fe91c24b0b` |
| `qtsvg-everywhere-src-6.10.3.tar.xz` | 2,614,032 字节 | `b3223fe005f6a4c7f21f34e4ee6ce0094737cff9503ba15bbb171ac18794f76d` |
| `qtbase-everywhere-src-6.11.3.tar.xz` | 50,715,968 字节 | `46de0710b594945a5d446ae44354daa386141c6903c53781b2ca547bc62f8f8f` |
| `qtsvg-everywhere-src-6.11.3.tar.xz` | 2,341,756 字节 | `9bdf6fa4b5a2d91c3eaa2edd12263fdff0ae19d0ac25d3c99946cd4189a07123` |

- 上游：`https://download.qt.io/archive/qt/6.10/6.10.3/submodules/<文件名>`
- 实测：`download.qt.io` 在部分网络下 DNS 解析失败或传输停滞；已验证
  `mirrors.tuna.tsinghua.edu.cn/qt` 与 `mirror.nju.edu.cn/qt` 可取得相同字节。
- 脚本先查库内归档，缺失时才按官方地址、阿里云、南京大学、清华镜像的顺序
  逐个尝试，并**以记录的 SHA-256 决定是否接受**，所以镜像不会改变字节。
