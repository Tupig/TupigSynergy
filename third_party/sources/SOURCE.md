# 依赖来源说明

本目录记录 `third_party/` 各展开树的获取方式、校验值和更新流程。

**本目录不存放压缩包。** 所有依赖一律解压成展开树入库，归档原件用完即删。
各树的实际位置见 `../lock.json` 的 `path` 字段。

## 为什么不留压缩包

1. **可审**：展开树能直接看到每个文件，压缩包是黑盒。
2. **可校验**：按文件逐个算摘要，比整个归档的单个摘要更能定位问题。
3. **好对比**：升级时 `diff -r` 就能看出上游改了什么。

## 各依赖来源

### CMake 4.4.4 → `third_party/cmake/cmake-4.4.4-windows-x86_64`

- 上游：<https://github.com/Kitware/CMake/releases/tag/v4.4.4>
- 取用文件：`cmake-4.4.4-windows-x86_64.zip`
- 展开后：8,817 文件 / 约 152 MB
- 许可：BSD-3-Clause，见树内 `doc/cmake/LICENSE.rst`
- 摘要：`tree-sha256=2c534d449fdf14e691f4e404ece64839ce843a7eccc5578fba4b8bbdb928030c`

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
6. 跑校验，全绿后删掉归档原件，再提交。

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

## 例外：OpenSSL 源码归档不入库

`vcpkg_from_github` 要求原始归档 + SHA-512 校验，展开树会让它的校验步骤失效。
所以 OpenSSL 源码归档只放 `vendor/vcpkg/downloads/`（已 gitignore），不进
`third_party/`。详见 `../MANIFEST.md` 的「为什么 OpenSSL 源码归档不在本目录」。

OpenSSL 3.6.5 归档信息（供自行下载核对）：

- 文件名：`openssl-openssl-openssl-3.6.5.tar.gz`
- 大小：55,261,814 字节
- SHA-512（vcpkg portfile 要求）：
  `40f0b346a9a5cf4cb37f1ecebdc74750c39a95783710061bfac58964883b0831543ecee0aee9f747ea093781b13c58a543b0b935d222519e3cb19648d77a0276`
- 上游：<https://github.com/openssl/openssl/archive/openssl-3.6.5.tar.gz>
- 实测：`codeload.github.com` 直连会卡死，用 `ghproxy.net` 镜像可下
  （约 30 KB/s，55 MB 需 30 分钟以上）

**镜像的一个坑**：`ghproxy.net` **不支持 HTTP Range 请求**，断点续传会报
`curl: (33) HTTP server does not seem to support byte ranges. Cannot resume.`。
所以必须**一次下完**，中途断了只能删掉重来。下载完成后务必用 SHA512 核对，
不完整文件（常见只有 40 MB 左右）会被 vcpkg 拒绝，而 vcpkg 的报错只说
「curl error 35」，看不出其实是文件不全。
