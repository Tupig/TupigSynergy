# 协议参考

### 概述

TuPig Synergy 协议实现多台计算机间通过 TCP/IP 共享键盘和鼠标。采用客户端-服务器架构，并分离网络角色与控制角色：

| 角色 | 说明 |
|------|------|
| **网络角色** | 连接架构 |
| • **Server（服务端）** | 监听 TCP 端口 22211 |
| • **Client（客户端）** | 主动连接服务端 |
| **控制角色** | 输入流向 |
| • **Primary（主控端）** | 共享键鼠（控制其他机器） |
| • **Secondary（被控端）** | 接收输入事件 |

> **注意**：通常 Primary（主控端）兼任 Server（服务端），但两个角色可以分开，用来穿过防火墙。

### 协议版本

| 版本 | 年份 | 关键特性 |
|------|------|----------|
| 1.0 | 2001 | 基础键鼠共享 |
| 1.1 | 2002 | 物理键码 (`KeyButton`) |
| 1.2 | 2006 | 相对鼠标移动 |
| 1.3 | 2006 | 保活、水平滚动 |
| 1.4 | 2012 | TLS 加密 |
| 1.5 | 2013 | 文件传输 (拖拽) |
| 1.6 | 2014 | 剪贴板流式传输 |
| 1.7 | 2021 | 安全输入通知 |
| 1.8 | 2025 | 语言同步 |

**当前协议**：v1.8（`src/lib/app/protocol/ProtocolTypes.h` 的 `kProtocolMajorVersion` / `kProtocolMinorVersion`）。产品版本是另一件事，来自 `src/cmake/Version.cmake`（当前 1.21.2）。`synergy-core --version` 会同时打印两者。

---

### 连接状态机

```text
DISCONNECTED ──TCP──► CONNECTING ──OK──► HANDSHAKE ──OK──► CONNECTED
     ▲                                      │                    │
     │                TCP 失败               │       CINN         │
     └──────────────────────────────────────┘                    │
                                    │                            ▼
                               COUT ◄───────────────────── ACTIVE
                                    │                            │
                                    └──────── CCLOSE ────────────┘
```

| 状态 | 说明 |
|------|------|
| **Disconnected** | 初始/最终状态，无连接 |
| **Connecting** | TCP 握手进行中 |
| **Handshake** | 版本协商+认证 (30秒超时) |
| **Connected** | 已认证，等待 `CINN` |
| **Active** | 接收/处理输入事件 |

---

### 消息分类

| 前缀 | 类别 | 方向 | 用途 |
|------|------|------|------|
| (无) | **握手** | S→C / C→S | 版本协商 |
| `C` | **命令** | 双向 | 屏幕控制、保活 |
| `D` | **数据** | 双向 | 输入事件、剪贴板 |
| `Q` | **查询** | S→C | 信息请求 |
| `E` | **错误** | S→C | 错误通知 |

---

### 关键消息

#### 握手

| 消息 | 常量 | 方向 | 说明 |
|------|------|------|------|
| `Hello` | `kMsgHello` | S→C | Server 宣告协议版本 |
| `HelloBack` | `kMsgHelloBack` | C→S | Client 响应版本+屏幕名 |

#### 命令 (`C*`)

| 消息 | 常量 | 方向 | 用途 |
|------|------|------|------|
| `CALV` | `kMsgCKeepAlive` | 双向 | 保活 (每 3 秒) |
| `CBYE`/`CCLOSE` | `kMsgCClose` | S→C | 关闭连接 |
| `CINN` | `kMsgCEnter` | S→C | 授予屏幕控制权 |
| `COUT` | `kMsgCLeave` | S→C | 撤销屏幕控制权 |
| `CROP` | `kMsgCResetOptions` | S→C | 重置选项为默认 |
| `CSEC` | `kMsgCScreenSaver` | S→C | 屏保控制 |

#### 数据 (`D*`)

| 消息 | 常量 | 方向 | 用途 |
|------|------|------|------|
| `DKDN` | `kMsgDKeyDown` | S→C | 按键按下 |
| `DKUP` | `kMsgDKeyUp` | S→C | 按键释放 |
| `DKRP` | `kMsgDKeyRepeat` | S→C | 按键重复 |
| `DMMV` | `kMsgDMouseMove` | S→C | 绝对鼠标移动 |
| `DMRM` | `kMsgDMouseRelMove` | S→C | 相对鼠标移动 |
| `DMDN` | `kMsgDMouseDown` | S→C | 鼠标按键按下 |
| `DMUP` | `kMsgDMouseUp` | S→C | 鼠标按键释放 |
| `DMWM` | `kMsgDMouseWheel` | S→C | 滚轮 |
| `DCLP` | `kMsgCClipboard` | 双向 | 剪贴板所有权 |
| `DCLP` | `kMsgDClipboard` | 双向 | 剪贴板数据 |
| `DDRG` | `kMsgDDragInfo` | S→C | 拖拽文件信息 (v1.5+) |
| `DFTR` | `kMsgDFileTransfer` | 双向 | 文件传输数据 (v1.5+) |
| `DSOP` | `kMsgDSetOptions` | S→C | 设置客户端选项 |

#### 查询与错误

| 消息 | 常量 | 方向 | 用途 |
|------|------|------|------|
| `QINF` | `kMsgQInfo` | S→C | 请求屏幕信息 |
| `DINF` | `kMsgDInfo` | C→S | 屏幕尺寸、名称 |
| `EICV` | `kMsgEIncompatible` | S→C | 版本不兼容 |
| `EBSY` | `kMsgEBusy` | S→C | Server 忙 |
| `EBAD` | `kMsgEBad` | S→C | 协议违规 |

---

### 典型消息流

```text
Client                                    Server
  │                                         │
  ├─ TCP SYN ────────────────────────────► │
  ├─ TCP SYN+ACK ◄──────────────────────── ┤
  ├─ TCP ACK ───────────────────────────►  │
  │                                         │
  ├─ HelloBack (v1.8, "my-screen") ──────► │ 握手
  ├─ ◄──────── Hello (v1.8) ────────────── ┤
  │                                         │
  ├─ ◄──────── QINF ────────────────────── ┤ 查询信息
  ├─ DINF (1920x1080, "my-screen") ──────► │
  │                                         │
  ├─ ◄──────── DSOP (options) ──────────── ┤ 设置选项
  │                                         │
  ├─ CALV ◄──────────────────────────────── ┤ 保活
  ├─ CALV ────────────────────────────────► │ (每 3 秒)
  │                                         │
  ├─ ◄──────── CINN (0,0, seq, mods) ────── ┤ 进入屏幕
  │                                         │
  ├─ ◄──────── DMMV (x, y) ──────────────── ┤ 鼠标移动
  ├─ ◄──────── DMDN (btn=1) ─────────────── ┤ 鼠标按下
  ├─ ◄──────── DMUP (btn=1) ─────────────── ┤ 鼠标释放
  ├─ ◄──────── DKDN (key=0x41, mods=0) ──── ┤ 'A' 键按下
  ├─ ◄──────── DKUP (key=0x41, mods=0) ──── ┤ 'A' 键释放
  │                                         │
  ├─ ◄──────── COUT ─────────────────────── ┤ 离开屏幕
  │                                         │
  ├─ ◄──────── CCLOSE ───────────────────── ┤ 关闭连接
  │                                         │
```

---

### 协议约束

| 约束 | 数值 | 常量 |
|------|------|------|
| 最大消息大小 | 4 MB | `PROTOCOL_MAX_MESSAGE_LENGTH` |
| 最大列表元素 | 4,096 | `PROTOCOL_MAX_LIST_LENGTH` |
| 最大 Hello 大小 | 1 KB | `kMaxHelloLength` |
| 保活间隔 | 3.0 秒 | `kKeepAliveRate` |
| 客户端超时 | 9.0 秒 (3×保活) | — |
| 握手超时 | 30 秒 | — |
| 默认端口 | 22211 | — |

---

### TLS 加密 (v1.4+)

```text
1. 建立 TCP 连接
2. TLS 握手
3. 开启 TLS 时，协议握手（Hello / HelloBack）走 TLS
```

TLS 默认开启（`security/tlsEnabled`）。TLS 要求双方都提供证书，并校验对方已保存的指纹。旧配置把 `security/checkPeerFingerprints` 设为 `false` 时仍须校验。关掉 TLS 则使用明文。

**默认 Qt 栈的证书检查**（`src/lib/net/QtSocketFactory.cpp`）：

- 短于 2048 位的 RSA 密钥会被拒绝。
- 其他算法（包括 EC）不按长度拒绝。
- 双方的证书指纹都必须与另一台电脑明确接受并保存的值一致。每台电脑都可以由应用生成自己的证书。
- 旧栈是 `src/lib/net/SecureSocket.h`，仅在 `USE_LEGACY_NETWORK=1` 时使用。

---

### 核心实现文件

| 文件 | 用途 |
|------|------|
| `src/lib/app/protocol/ProtocolTypes.h` | 消息定义，含 `ClientInfo` |
| `src/lib/app/protocol/ProtocolUtil.h` | 序列化与解析 |
| `src/lib/net/QtSocketFactory.cpp` | 默认 TLS 栈 |
| `src/lib/net/SecureSocket.h` | 旧 TLS 栈（`USE_LEGACY_NETWORK=1`） |

---

### 实现检查清单

#### 基础客户端

- [ ] TCP 连接端口 22211
- [ ] Hello/HelloBack 握手
- [ ] 版本协商
- [ ] 保活响应
- [ ] `CINN`/`COUT` 屏幕进出
- [ ] 键盘/鼠标事件合成
- [ ] 修饰键同步

#### 高级特性

- [ ] 剪贴板 (`DCLP`/`C_CLIPBOARD`)
- [ ] 文件传输 (`DDRG`/`DFTR`)
- [ ] TLS 加密
- [ ] 安全输入通知 (`SECN`)
- [ ] 语言同步 (`LSYN` v1.8+)
