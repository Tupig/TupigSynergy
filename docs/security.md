# 安全策略

### 支持的版本

| 版本 | 支持 |
|---|---|
| 1.21.x 与当前 `main` | 是 |
| 更早的发布线 | 否 |

漏洞请按仓库根目录 [`SECURITY.md`](../SECURITY.md) 上报。私密漏洞报告已开启。
不要把利用细节写进公开 issue。

### 这个程序做什么

TuPig Synergy 在你自己控制的几台电脑之间共享键盘、鼠标和剪贴板。连上的对端可以向另一台机器注入输入。同一组里的机器应彼此信任。不要把它指向你不控制的网络。

### 网络

TLS **默认开启**（`security/tlsEnabled`）。两台电脑都提供证书，并校验对方的 SHA-256 指纹。应用在用户明确确认后保存指纹，后续须重新核对并接受新的指纹才能使用更换后的证书。短于 2048 位的 RSA 密钥会被拒绝。旧设置 `security/checkPeerFingerprints` 无法关闭这些校验。

关掉 TLS 后，这条连接变为明文。明文没有机密性，也没有对端身份。没有单独的服务器密码。设置键和真实的命令行参数见 [`configuration.md`](configuration.md)。

协议有消息长度上限。键鼠路径对输入做频率限制。修饰键掩码里未定义的位会被清掉。组合键拦截读取 `security/blockedKeyCombos`。默认条目是 `0xEFFF:0x0006`（Ctrl+Alt+Delete），对端在删掉这一条之前不能触发安全注意序列。默认值不记警告。只有这个组合再次写入设置时才记警告。格式错误的条目会被跳过。本机键盘不受影响。

守护进程和 core 的 IPC 管道对交互用户可达，因为服务以 SYSTEM 运行。只有 `hello` 带上系统设置目录旁对应令牌文件里的内容，命令才会被接受。每个文件仅 SYSTEM、Administrators 和当前控制台用户可读。服务每秒刷新这两个文件，因为只有 SYSTEM 能看到文件创建之后才出现的控制台会话。core 也会刷新自己的文件。版本号不是凭据。屏幕进入和离开命令只运行设置目录里已经存在的文件。服务模式会把当前设置复制到该目录，再只发送相对文件名。

### 安装包

Release 构建把安装包挂到 GitHub Release `v<X.Y.Z>`。发布作业用 [build provenance](https://github.com/actions/attest-build-provenance)（`actions/attest-build-provenance` v4.2.2）给这些文件的字节签名一份构建来源证明。从跑过这一步的 Release 下载之后：

```bash
gh attestation verify <file> --repo Tupig/Tupig_synergy
```

这份声明说明文件来自本仓库的工作流和提交。它不是 Authenticode 签名，也不是 Apple 公证。

只有配好 `SIGNPATH_API_TOKEN`、`SIGNPATH_ORGANIZATION_ID` 和 `SIGNPATH_PROJECT_SLUG` 时，Windows 包才会由 SignPath Foundation 做 Authenticode 签名。私钥留在 SignPath 的 HSM 上。现在没有这些值，所以当前 Windows 包未签名。本地 Release 构建拿不到这把私钥，因此不签名。CI 启用签名后，`signtool verify` 不通过则该作业停止。macOS 签名只在配好 Apple 签名 secret 时运行。Developer ID 证书是 `APPLE_P12_CERTIFICATE` 里的 base64 P12，只导入当次作业的临时钥匙串。见 [build.md](build.md)。已经发布的 v1.21.2 是在加入来源证明之前构建的，那些资产没有证明。下一次 Release 构建会带上。

工作流每天 8:23（北京时间，UTC+8；cron 是 UTC 的 `23 0 * * *`）也会启动一次 Release 构建。标签 `v<X.Y.Z>` 已经记下这次提交时，不编译、不发布。

Windows 便携包包含 GUI 与 core 角色所用的 `synergy.exe`，但不会注册其 `--service` 角色。Windows 服务只由 MSI 注册；本仓库没有任何代码自行注册服务。

每个交付包都内置其应用所需的第三方运行库、Qt 插件、CRT 与许可声明；构建机的搜索路径不得为缺失依赖兜底。包验证会解包到一次性载荷目录，逐个检查 PE/Mach-O/ELF 依赖与目标架构，并在隔离设置下启动 GUI、core 与 TLS 路径。Windows MSI 验证是只读的 WiX 5.0.2 source/data 导出审计：不执行 `msiexec /a`、不安装服务、不运行自定义操作。Flatpak 交付是包含 app、runtime 与 extensions 的离线 OSTree 仓库归档（按架构提供）。

更新检查通过 HTTPS 查询 GitHub Releases API，只接受 `https://github.com/Tupig/TupigSynergy/releases/download/` 下的资产。只有包的 SHA-256 与 Release 资产发布的 `digest` 完全一致时才会交给系统安装器；摘要缺失或不匹配一律中止更新。提权始终由系统安装器自己的用户可见提示完成（Windows UAC），不会静默提权。

### 其他边界

- 拖放传文件默认关闭（`fileTransfer/enabled`）。
- `synergy.exe --service` 可以把 core 启动到 Windows 安全桌面。UAC 和登录界面需要这个能力；服务与 GUI/core 仍是独立进程。
- `.github/workflows/codeql.yml` 在 push、pull request 和每周定时跑代码扫描。
- Dependabot 安全更新、secret scanning 和 push protection 已开启。

### 更新日志

| 日期 | 改动 |
|---|---|
| 2026-09-18 | 初始安全策略 |
| 2026-09-23 | 记录可配置的键组合拦截 |
| 2026-10-09 | 支持版本与 `SECURITY.md` 对齐。写明 TLS 默认值、未签名的 Windows 包和构建来源证明。去掉“所有连接都是 TLS 1.3”和“服务器有密码”的说法 |
