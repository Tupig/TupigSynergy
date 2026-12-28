# third_party — 离线依赖台账

把构建期需要、但获取链路不稳定的上游依赖，以**展开树**形式固定在仓库内。

## 硬规则

**本目录不允许存放压缩包。** 所有依赖一律解压成展开树入库，归档原件用完即删。

理由：展开树能直接看到每个文件（可审）、按文件逐个算摘要（可校验）、升级时
`diff -r` 能看出上游改了什么（好对比）。压缩包是黑盒，做不到这些。

## 快速开始

```bash
# 校验台账与实物是否一致（文件数 + 树摘要 + 程序入口）
python -I -B third_party/tools/verify_manifest.py

# 算某棵树的摘要
python -I -B third_party/tools/tree_sha256.py third_party/<分区>/<树根>
```

## 目录结构

```
third_party/
├── MANIFEST.md          总台账（人读，含决策历史与体积提醒）
├── lock.json            机器校验基线（treeSha256 / fileCount / path）
├── README.md            本文件
├── sources/
│   └── SOURCE.md        逐份来源说明（上游地址、许可、更新流程）
├── cmake/
│   └── cmake-4.4.4-windows-x86_64/   8,817 文件 / 152 MB
├── zlib/
│   └── zlib-1.3.2/                     262 文件 /   4 MB
├── 7zip/                               107 文件 /   6 MB
└── tools/
    ├── tree_sha256.py                  目录树摘要计算
    └── verify_manifest.py              台账核对
```

## 为什么要这个目录

vcpkg 构建期要联网拉上游源码包。2026-12-11 和 2026-12-28 两次构建都在
openssl 下载这步失败（`curl error 35 / SSL connect error`）。排查确认是到
`codeload.github.com` 的传输链路问题（握手正常、传数据卡死），不是本机配置
错误。依赖展开入库后，构建直接命中本地树。

## 变更纪律

1. 任何内容变更，必须同步更新 `MANIFEST.md`、`lock.json`、`sources/SOURCE.md`
   三处记录。
2. 更新后必须跑 `verify_manifest.py`，全绿才能提交。
3. 归档解压完即删，不留压缩包。

## 体积提醒

当前 `third_party/` 共约 **162 MB**，其中 CMake 展开树独占 **152 MB /
8,817 个文件**。这些内容会永久进入仓库历史，克隆会变慢。后续如果觉得太重，
可考虑的方案：只保留源码类小树、把 CMake 这类构建工具移出、或改用 Git LFS。

## 摘要口径

| 对象 | 算法 |
|---|---|
| 单文件 | SHA-256 |
| 目录树 | tree-sha256（定义见 `MANIFEST.md`） |
| vcpkg portfile | SHA-512（上游归档口径，不通用） |

三种口径针对的输入不同，**不能互相推导**。
