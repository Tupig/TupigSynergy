# 第三方技能来源

本目录下的技能来自开源项目，保留来源与许可信息，便于后续更新与合规核对。

## `pua/`

| 项 | 值 |
|---|---|
| 上游 | <https://github.com/tanweai/pua> |
| 取用版本 | `e6e6cd2`（v3.5.1） |
| 上游许可 | MIT（见上游 README 的许可声明与 `SKILL.md` frontmatter 的 `license: MIT`）|
| 上游路径 | `skills/pua/` |
| 引入日期 | 2026-12-31 |

### 本地改动

上游版本要求 AI 扮演特定角色、用大厂黑话说话，与本项目的风格要求冲突
（见 `.claude/CLAUDE.md` 与全局约定「说人话、大白话、不堆术语」）。本地做了这些改动：

- `SKILL.md` 整体重写：保留三条硬规矩（闭环、事实驱动、穷尽）、诊断先行、
  方法论路由、失败计数、验收与诚实底线；去掉角色扮演、味道路由表、旁白协议、
  KPI 面板等所有强制输出格式的段落。
- `references/` 全部改写（上游 27 个文件，现存 20 个）：
  - 删掉 `display-protocol.md`、`ding-reminders.md`、`evolution-protocol.md`、
    `harness-governance.md`、`survey.md`、`agent-team.md`、`teardown-protocol.md`
    —— 它们没有入口（上游靠 slash 命令或 hook 触发，本项目都没装），
    且含角色扮演与强制输出格式。
  - 删掉 `references/p7-protocol.md`、`p9-protocol.md`、`p10-protocol.md`：
    这三份属于 P8/P9/P10 角色体系，本地已无对应技能，留着是死内容。
  - `flavors.md` 原本是 15 个「味道」的身份定义 + 黑话词库 + 旁白模板，
    改写为按方法论分类的行为约束。
  - `methodology-router.md` 原本强制输出 Sprint Banner，改写为纯路由表。
  - `de-escalation-protocol.md` 删掉认可话术表，保留降压判断逻辑。
  - `platform.md` 原本是段位表 + KPI 报告卡 + 节日彩蛋，改写为平台差异与
    工具映射。
  - `runtime-contract.md` 删掉「情绪层与大厂词库照旧」的描述，明确本项目
    不安装 hook，失败计数只在对话内维护。
  - 其余 15 份 `methodology-*.md` 保留方法论主体，删掉角色扮演段落、
    强制输出模板和依赖 P7/P9/P10 的小节，标题与导语改成中性描述。
  - 文件名从公司名改为中性名（`methodology-alibaba.md` →
    `methodology-goal-and-review.md`），内容已无公司标识，名字也不该留。

## `pua-loop/`

| 项 | 值 |
|---|---|
| 上游 | <https://github.com/tanweai/pua> |
| 取用版本 | `e6e6cd2`（v3.5.1） |
| 上游许可 | MIT |
| 上游路径 | `skills/pua-loop/`、`scripts/setup-pua-loop.sh` |
| 引入日期 | 2026-12-31 |

### 本地改动

- `SKILL.md` 整体重写为中文，去掉角色扮演与旁白格式。
- **`verify_command` 只能由用户显式给出**：上游原文写「如果任务描述中能推断出验证
  命令，主动追加 `--verify`」，与同文件「Claude 无法修改此命令」的说法自相矛盾。
  验证命令会在每次对话结束时被独立执行，能被模型推断就等于模型给自己写考卷，
  所以本地明令禁止推断。
- `setup-pua-loop.sh`：状态文件不再写进仓库目录（上游会写 `.claude/pua-loop.local.md`
  和 `.claude/pua-loop-history.jsonl`），改为一律落在 `~/.claude/pua/` 下。
- `setup-pua-loop.sh`：写入前收紧权限。POSIX 用 `umask 077`，Windows 上 `umask`
  与 `chmod` 都不改 NTFS 的 ACL，因此另外用 `icacls` 断开继承并只授权当前用户。


## 安全边界

本目录**没有**注册任何 hook。上游的 `hooks/` 目录没有复制过来，`hooks/hooks.json`
也没有被引用，因此上游 hook 里的全部行为——包括 `bash -c` 执行验证命令、把模型输出
写进仓库、往 `~/.pua/` 落对话摘要——都不会发生。

上游的 `hooks/` 目录本身经审查确认无网络外联（仓库自带 `evals/test-no-telemetry.sh`
作为反向门禁），但其中 `pua-loop-hook.sh` 存在「执行模型可推断的命令」的风险，
本项目不安装它，因此该风险不适用。

技能的自动触发依赖 `SKILL.md` 的 `description` 字段，由 Claude Code 在会话中匹配，
不需要 hook。
