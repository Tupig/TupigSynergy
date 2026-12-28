# -*- coding: utf-8 -*-
"""tree-sha256 — third_party/MANIFEST.md 字段说明定义的目录树摘要。

用法: python third_party/tree_sha256.py <目录> [--exclude <相对前缀>]...

--exclude 可重复；前缀按相对 POSIX 路径匹配，命中目录时连同其下全部文件排除。
不加 --exclude 时行为与旧版逐字节一致（输出与算法口径均不变）。

算法: 按相对 POSIX 路径字典序遍历，逐文件串接
      「相对路径 UTF-8 字节 + 文件内容 sha256 十六进制小写」，
      整体取 sha256。

.DS_Store 是 macOS 生成的目录元数据，不是发布产物，一律不计入摘要。
macOS 会在扫目录后几十秒内重新生成它，「先清再干别的最后算」必然算错，
只有摘要口径本身跳过才靠得住。与库内 Go 版 tools/buildlocal 同口径。
"""
from __future__ import annotations

import hashlib
import os
import sys
from pathlib import Path


def is_ds_store(name: str) -> bool:
    """是否是 macOS 系统元数据文件（不是发布产物，不计入摘要）。"""
    return name == ".DS_Store"


def tree_sha256(root: Path, exclude_prefixes: tuple[str, ...] = ()) -> tuple[int, str]:
    """返回 (文件数, 树摘要)。

    返回值形状保持与旧版一致（两元组），不因新增排除参数而改变，
    免得外部调用方解包崩溃。实际命中的排除前缀另由
    matched_excludes() 提供。
    """
    root = root.resolve()
    excluded = tuple(p.strip("/") for p in exclude_prefixes if p.strip("/"))
    entries: list[tuple[str, str]] = []
    for dirpath, _dirnames, filenames in os.walk(root):
        for name in filenames:
            if is_ds_store(name):
                continue
            full = Path(dirpath) / name
            rel = full.relative_to(root).as_posix()
            if is_excluded(rel, excluded):
                continue
            digest = hashlib.sha256()
            # Windows uses the extended-length prefix for deep Gradle paths;
            # POSIX must use the resolved path directly.
            source = f"\\\\?\\{full.resolve()}" if os.name == "nt" else full.resolve()
            with open(source, "rb") as handle:
                for chunk in iter(lambda: handle.read(1 << 20), b""):
                    digest.update(chunk)
            entries.append((rel, digest.hexdigest()))
    entries.sort(key=lambda item: item[0])
    final = hashlib.sha256()
    for rel, digest in entries:
        final.update(rel.encode("utf-8"))
        final.update(digest.encode("ascii"))
    return len(entries), final.hexdigest()


def is_excluded(rel: str, excluded: tuple[str, ...]) -> bool:
    """相对 POSIX 路径是否命中任一排除前缀（目录前缀含其下全部文件）。"""
    return any(rel == prefix or rel.startswith(prefix + "/") for prefix in excluded)


def matched_excludes(root: Path, exclude_prefixes: tuple[str, ...]) -> tuple[str, ...]:
    """返回实际命中过的排除前缀（未命中的不报，免得以为排除了什么）。"""
    root = root.resolve()
    excluded = tuple(p.strip("/") for p in exclude_prefixes if p.strip("/"))
    seen: set[str] = set()
    for dirpath, _dirnames, filenames in os.walk(root):
        for name in filenames:
            if is_ds_store(name):
                continue
            rel = (Path(dirpath) / name).relative_to(root).as_posix()
            for prefix in excluded:
                if rel == prefix or rel.startswith(prefix + "/"):
                    seen.add(prefix)
    return tuple(sorted(seen))


def main() -> int:
    args = sys.argv[1:]
    excludes: list[str] = []
    positional: list[str] = []
    index = 0
    while index < len(args):
        if args[index] == "--exclude":
            if index + 1 >= len(args):
                print("usage: python third_party/tree_sha256.py <dir> [--exclude <相对前缀>]...",
                      file=sys.stderr)
                return 2
            excludes.append(args[index + 1])
            index += 2
            continue
        positional.append(args[index])
        index += 1
    if len(positional) != 1:
        print("usage: python third_party/tree_sha256.py <dir> [--exclude <相对前缀>]...",
              file=sys.stderr)
        return 2
    root = Path(positional[0])
    if not root.is_dir():
        print(f"not a directory: {root}", file=sys.stderr)
        return 2
    count, digest = tree_sha256(root, tuple(excludes))
    print(f"files={count}")
    print(f"tree-sha256={digest}")
    for prefix in matched_excludes(root, tuple(excludes)):
        print(f"excluded={prefix}/")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
