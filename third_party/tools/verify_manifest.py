# -*- coding: utf-8 -*-
"""verify_manifest — 核对 third_party/ 台账与实物是否一致。

用法: python -I -B third_party/tools/verify_manifest.py

读取 third_party/lock.json 的展开树记录，逐棵树核对：
  * 树根目录存在
  * 文件数与记录一致
  * tree-sha256 与记录一致
  * 登记的 executableFiles 确实存在

任何一项不符即返回非零，并打印差异。退出码 0 表示台账与实物一致。
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent  # third_party/
LOCK = ROOT / "lock.json"

sys.path.insert(0, str(Path(__file__).resolve().parent))
from tree_sha256 import tree_sha256  # noqa: E402


def main() -> int:
    if not LOCK.is_file():
        print(f"missing lock file: {LOCK}", file=sys.stderr)
        return 2

    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    platforms = lock.get("platforms", {})
    if not platforms:
        print("lock.json has no platforms", file=sys.stderr)
        return 2

    repo_root = ROOT.parent
    failures = 0
    checked = 0

    for platform, trees in platforms.items():
        for name, entry in trees.items():
            checked += 1
            tree_path = repo_root / entry["path"]

            if not tree_path.is_dir():
                print(f"MISSING  {platform}/{name}: {entry['path']}")
                failures += 1
                continue

            count, digest = tree_sha256(tree_path)
            expected_count = entry["fileCount"]
            expected_digest = entry["treeSha256"].lower()

            if count != expected_count:
                print(f"FILES    {platform}/{name}: 记录 {expected_count}，实际 {count}")
                failures += 1
            if digest != expected_digest:
                print(f"TREE     {platform}/{name}")
                print(f"         记录 {expected_digest}")
                print(f"         实际 {digest}")
                failures += 1

            for exe in entry.get("executableFiles", []):
                if not (tree_path / exe).is_file():
                    print(f"EXE      {platform}/{name}: 缺少 {exe}")
                    failures += 1

            if count == expected_count and digest == expected_digest:
                print(f"OK       {platform}/{name}  files={count}")

    if failures:
        print(f"\n失败 {failures} 项")
        return 1

    print(f"\n全部 {checked} 棵树一致")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
