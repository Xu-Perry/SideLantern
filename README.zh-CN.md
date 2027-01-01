# SideLantern

[English](README.md) | 简体中文 | [官网与下载](https://sidelantern.com/)

面向 **Windows**、**macOS**、**Steam Deck / Linux**、**iOS / iPadOS** 与 **Android / Android TV** 的开源远程桌面、游戏串流与无线副屏工具。

SideLantern 基于 [Sunshine](https://github.com/LizardByte/Sunshine) 与 [Moonlight](https://moonlight-stream.org) 构建，完整兼容原版 Moonlight 客户端。项目做这件事的原因很直接：把平时需要分别折腾的组件整合到一起，包括 Windows / macOS 单应用双角色（同时做主机和客户端）、免安装的 Steam Deck / Linux 大屏手柄客户端、自带虚拟显示器配置、可选内置 Tailscale 与 EasyTier、跨端麦克风透传、剪贴板同步、文件传输以及改进后的移动端触控板手势。

## 支持平台

| 平台 | 角色 | 分发形式 | 亮点 |
| --- | --- | --- | --- |
| **Windows（x64）** | 主机 + 客户端 | 安装包（`.exe`） | 内置 SideLanternVDD 虚拟屏与 SideLanternHID 虚拟手柄驱动、D3D11VA HDR10 硬解、文件传输服务端 |
| **macOS（Apple Silicon，15.0+）** | 主机 + 客户端 | 已公证 `.dmg` | 原生 `CGVirtualDisplay`（HiDPI / 只看副屏）、VideoToolbox AV1/HDR10 硬解 |
| **Steam Deck / Linux（`x86_64`）** | 仅客户端 | 免安装 AppImage（`.zip`） | 开箱即用、大屏手柄模式、VA-API 硬件解码、内置 Tailscale 与 EasyTier |
| **iOS / iPadOS（15.0+）** | 仅客户端 | TestFlight / 未签名 `.ipa` | 速度加速触控板、三模式切换、内置 Tailscale 与 EasyTier |
| **Android / Android TV（5.0+）** | 仅客户端 | 官方签名 `.apk` | 手机、平板与 TV 共用同一 APK，内置 Tailscale 与 EasyTier |

## 下载

安装包发布在 [sidelantern.com](https://sidelantern.com/)（Cloudflare R2 加速），同时镜像到 [GitHub Releases](https://github.com/Xu-Perry/SideLantern/releases) 并附带 SHA-256 校验值；iOS / iPadOS 提供 [TestFlight](https://testflight.apple.com/join/xTmRE2n1) 与未签名 IPA。

---

## 功能说明

- **桌面端双角色应用（Windows & macOS）**：一个安装包同时包含基于 Sunshine 的主机引擎与轻量纯 C++ **SDL3** 原生播放器（`sidelantern-player`，无 Qt 依赖）。支持 VideoToolbox（含 M3/M4 AV1）与 D3D11VA 硬件解码、原生 10-bit `P010` HDR10 输出、自定义偶数分辨率、**局域网与远程双码率独立配置**，以及 6 行实时性能 HUD（`Ctrl+Alt+Shift+S`）。
- **Steam Deck / Linux 掌机与桌面客户端（`x86_64` AppImage）**：仅客户端模式，单个免安装 AppImage 内置 Tauri v2 控制面、支持 VA-API + EGL DMA-BUF 硬解的原生 **SDL3** 播放器、Tailscale / EasyTier 与大屏手柄模式。在桌面模式解压 `.zip` 即可开箱即用，也可右键「添加到 Steam」或运行 `./add-to-steam.sh --register-steam` 加入游戏模式。
- **虚拟显示器（macOS & Windows）**：
  - **Windows**：内置 **SideLanternVDD** 动态虚拟显示驱动（随安装包默认安装），按需为每个客户端创建虚拟显示器，并动态匹配分辨率、刷新率与 HDR。
  - **macOS**：原生 **`CGVirtualDisplay`** 虚拟显示器，支持无线副屏与「只看副屏」模式（将现有窗口与 Spaces 同步到虚拟屏，并把 MacBook 内置屏幕背光调至 0，休眠或异常退出后自动恢复亮度），同时支持原生 Retina HiDPI 缩放。
  - **按设备动态创建**：每个无线副屏客户端都会获得一块按自身屏幕分辨率与宽高比动态创建的虚拟显示器，独立编码并支持串流中独立切换分辨率，彼此零干扰，断开连接后自动移除。
- **Windows 内置虚拟手柄驱动（`SideLanternHID`）**：
  - **纯用户态开源驱动**：基于 **UMDF 2 + 微软系统内置 VHF** 洁净室自研，随 Windows 安装包默认预装（免第三方内核驱动、已使用正式代码签名证书签名，不再依赖已停更的第三方虚拟手柄驱动）。
  - **一键开启与 ViGEmBus 兜底**：安装向导仍保留旧版 `ViGEmBus` 为可选兜底组件并默认使用；在 **主机设置 → 启用新一代虚拟手柄驱动** 中打开开关即可切换至 `SideLanternHID`（不可用时自动回退至 `ViGEmBus`）。
  - **多手柄模拟模式**：启用 `SideLanternHID` 后，可在 **主机设置 → 虚拟手柄模拟方式** 中选择 **自动（按客户端手柄匹配）**、**Xbox（One / Series）**、**DualShock 4（PS4）**、**DualSense（PS5）** 或 **Switch Pro**，支持标准震动、陀螺仪/加速度计体感、PlayStation 触控板、灯条与电量上报。（若部分游戏在原生 DualSense 模式下依赖 USB 声卡触觉而不触发标准震动，切换为 **DualShock 4** 可在保留 PS 键位、陀螺仪与触控板的同时恢复正常震动。）
- **移动端触控板与 Android TV（iOS / iPadOS & Android）**：支持基于滑动速度的指针加速、可调指针速度、长按与双击拖拽、带惯性的双指横竖滚动与双指捏合缩放，以及跟随 macOS 主机系统偏好的三指 / 四指手势。同一份 Android APK 同时适配 Android TV（原生桌面横幅、方向键焦点与快捷侧栏）。
- **跨端麦克风透传**：按需触发，仅在主机应用实际开始录音时开启客户端麦克风，录音结束立即释放，闲置期间完整保留 AirPods 等蓝牙耳机的 A2DP 立体声音质。适合语音通话、线上会议，或远程给 AI 编程工具口述输入。采用 Opus 48 kHz 编码并内置回声消除（AEC）与自动避让降音，直接复用现有 mTLS 加密连接（无需额外端口）。主机端在 macOS 上提供已公证的纯输入 CoreAudio 虚拟麦克风，在 Windows 上复用 `Steam Streaming Microphone`。
- **剪贴板同步与文件传输**：支持跨端双向纯文本剪贴板同步（主机端可开关），以及移动端与 Windows 主机之间的目录浏览与双向文件传输（复用已配对设备证书，走证书固定 HTTPS）。
- **可选内置 Tailscale 与 EasyTier**：桌面端与移动端均内置用户态 Tailscale（按主机名哈希在 `UDP 41642–41649` 确定性选端口）与 EasyTier（自备节点），无需安装系统级 VPN 客户端；局域网 mDNS 发现与外部 VPN 均不受影响。
- **唤醒与锁屏直连**：发起串流前唤醒休眠显示器，直接串流 Windows 或 macOS 锁屏界面，通过客户端键盘即可输入密码解锁。
- **Moonlight 兼容与 Sunshine 共存**：主机端完整兼容原版 Moonlight 客户端；在桌面端「主机设置」中可自定义主机基准端口，与原版 Sunshine 同机共存。
- **诊断日志与多语言主题**：应用内可直接查看和导出脱敏轮转日志（`desktop`、`player`、`tsnet`、`sunshine`），支持中英文界面与浅色/深色主题。

---

## 多设备与多虚拟显示器组合

SideLantern 支持多台已配对设备同时从同一台主机串流。下表列出所有支持的并发组合：

| 组合 | 并发行为 |
| --- | --- |
| **无线副屏 + 无线副屏** | 每台设备各自获得一块按自身屏幕分辨率与宽高比动态创建的虚拟显示器，独立编码并支持串流中独立切换分辨率；彼此零干扰，断开连接后自动移除对应虚拟显示器。 |
| **无线副屏 + 主屏** | 可干净共存：一台设备串流独立的虚拟显示器，另一台设备串流或使用主机物理主屏。 |
| **主屏 + 主屏 — 同屏共享** | 多台设备共享主机物理主屏：单一采集、独立编码，并为本地双人合作（例如《双人成行》）提供独立的 1P/2P 虚拟手柄。其他设备连接时会收到三选一提示：**同屏一起看** / **改用无线副屏** / **接管**。 |
| **只看副屏 + 只看副屏 — 同屏共享** | 与「主屏 + 主屏」对称：主机物理主屏保持熄灭/调暗，多台设备共同观看同一虚拟显示器，并显示相同的三选一提示。 |
| **只看副屏 + 无线副屏 — 共存** | 无论先连接还是先断开哪一方都可共存：主机物理主屏为「只看副屏」观看者保持熄灭/调暗，同时其他设备获得各自独立的无线副屏；断开「只看副屏」后恢复主机物理主屏，且不会中断同级的其他无线副屏。 |
| **主屏 ↔ 只看副屏 — 唯一物理互斥** | 两者不能同时运行，因为「只看副屏」会关闭/调暗主机物理主屏；后连接的设备会被自动引导改用无线副屏。 |

**虚拟显示器后端**：Windows 使用内置 **SideLanternVDD** 动态虚拟显示驱动；macOS 使用原生 **`CGVirtualDisplay`**。

**显示模式与移动端入口**：移动端（iOS / iPadOS & Android）的设备详情页使用统一的 **进入桌面**入口，右上角提供三模式切换——**无线副屏**、**只看副屏**或**主屏**；所选模式按主机记忆，快速启动应用也会跟随当前所选模式。

---

## 推荐串流设置

以下为各客户端平台的推荐基础设置，兼顾画面清晰度、帧率流畅度与操作延迟：

| 客户端平台 | 视频编解码器 | 帧平滑 / 帧节奏（Frame Pacing） | 帧率与硬件建议 |
| --- | --- | --- | --- |
| **macOS（Apple Silicon）** | **局域网**：HEVC<br>**公网低码率**：AV1（M3+） / HEVC（M1/M2） | **无需调整**（直通低延迟零拷贝管线，默认关闭垂直同步） | 匹配显示器刷新率（`120Hz` → `120fps`，`60Hz` → `60fps`）；M1/M2 无 AV1 硬件解码。 |
| **Windows（桌面客户端）** | **局域网**：HEVC<br>**公网低码率**：AV1（RTX 30+ / RX 6000+ / Intel 11 代+） / HEVC（其他显卡） | **无需调整**（直通低延迟零拷贝管线，默认关闭垂直同步，配合 DWM/VRR） | 匹配显示器刷新率；建议开启 **G-Sync / FreeSync**。 |
| **Steam Deck（Linux）** | **局域网**：HEVC<br>**公网**：HEVC | **无需调整**（VA-API 零拷贝 + Gamescope 帧节奏控制） | **OLED `90fps` / LCD `60fps`**；避免使用 AV1（Steam Deck AMD Van Gogh 芯片无 AV1 硬件解码）。 |
| **iOS / iPadOS** | **局域网**：HEVC<br>**公网低码率**：AV1（iPhone 15 Pro+ / M3+ iPad） / HEVC（M1/M2 及更早机型） | **优先流畅**（Prefer Smoothness；1 帧抖动缓冲，120Hz 下约 8 ms，可消除鼠标微卡顿；仅在 120Hz 屏幕上以 60fps 玩竞技游戏时才考虑 **优先低延迟** / Prefer Lowest Latency） | 匹配屏幕刷新率（ProMotion 设 `120fps` / 常规 `60fps`）；M1/M2 iPad 无 AV1 硬件解码。 |
| **Android 手机 / 平板** | **局域网**：HEVC（或自动）<br>**公网低码率**：AV1（骁龙 8 Gen 2+ / 天玑 9000+） / HEVC（其他机型） | **有 FPS 限制的平衡**（Balanced with FPS limit，适合游戏/匹配屏幕刷新率）或 **优先最低延迟**（Prefer Lowest Latency，适合桌面鼠标办公 / 竞技 FPS / 高刷屏运行较低串流帧率）；避免 **优先视频流畅度**（Prefer Smoothness，会增加 2–3 帧延迟） | 匹配屏幕刷新率（`60` / `90` / `120fps`）。 |
| **Android TV / 智能电视** | **局域网**：HEVC（或自动）<br>**公网**：HEVC | **有 FPS 限制的平衡**（Balanced with FPS limit）或 **平衡**（Balanced） | 请开启 **电视游戏模式（Game Mode）**；避免使用 AV1（多数电视芯片的 AV1 硬解上限为 `4K60`，而 HEVC 可达 `120fps` 且解码延迟更低）。 |

**三条快速原则：**

- **局域网默认用 HEVC**：全平台高码率下画质几乎一致，且 **HEVC** 拥有最广泛的 `120fps` 硬解支持和更低的解码延迟。
- **公网低码率（< 25 Mbps）**：仅当客户端支持目标帧率下的 **AV1** 硬件解码时再选用 AV1；否则统一使用 **HEVC**。
- **帧节奏设置**：**桌面端与 Steam Deck** 无需额外调整；**iOS / iPadOS** 选 **优先流畅**（Prefer Smoothness）；**Android** 在帧率匹配屏幕刷新率时选 **有 FPS 限制的平衡**（Balanced with FPS limit），用于桌面鼠标办公或在高刷屏上跑较低串流帧率时选 **优先最低延迟**（Prefer Lowest Latency）。

---

## 当前状态与限制

- **macOS 系统要求**：仅支持 Apple Silicon（`arm64`）且需要 **macOS 15.0+**，不支持 Intel Mac。
- **macOS 主机远程手柄**：授予辅助功能权限后，键盘和鼠标输入开箱即用。由于 Apple 限制虚拟 HID 设备创建（`IOHIDUserDevice`），macOS 主机端未内置远程手柄支持。如需从 macOS 主机使用手柄串流玩游戏，可选安装 LizardByte 单独分发（需付费授权）的 [VirtualHIDBroker](https://github.com/LizardByte/libvirtualhid/releases/latest)，在「系统设置」中授予其辅助功能 / 设备控制权限，通过 `VirtualHIDControl.app` 激活授权，然后重启 SideLantern 主机端。Windows 主机通过内置开源 **SideLanternHID** 驱动（并保留 `ViGEmBus` 兜底）原生支持虚拟手柄，无需安装 VirtualHIDBroker。
- **Windows `SideLanternHID` 当前范围**：已支持 Xbox / DualShock 4 / DualSense / Switch Pro 模拟以及标准震动、陀螺仪/加速度计、PlayStation 触控板与灯条；DualSense 自适应扳机与 Xbox 扳机震动规划在后续阶段补齐，不模拟 DualSense USB 声卡触觉（若游戏在原生 DualSense 模式下仅走 USB 声卡触觉，可在主机设置中将模拟方式切换为 **DualShock 4** 或 **Xbox** 恢复标准震动）。
- **文件传输范围**：目前仅支持 **iOS / Android 客户端与 Windows 主机** 之间的双向文件传输，macOS 主机端与桌面客户端暂未实现。
- **Windows 虚拟麦克风依赖**：主机端复用 `Steam Streaming Microphone`，因此 Windows 主机需要已安装 Steam 才能使用麦克风透传。
- **iOS 分发方式**：目前通过 TestFlight（以及未签名 IPA）分发，尚未上架 App Store。

---

## 仓库目录结构（Monorepo）

| 路径 | 模块 | 说明 |
| --- | --- | --- |
| `src/`、`CMakeLists.txt` | **主机串流引擎** | Windows（x64 + SideLanternVDD 虚拟屏与 SideLanternHID 虚拟手柄）与 macOS（ScreenCaptureKit + VideoToolbox + CGVirtualDisplay 虚拟屏）原生采集编码引擎。 |
| `drivers/windows-vdd/` | **Windows 虚拟显示驱动** | 内置 **SideLanternVDD** UMDF 2 / IddCx 动态虚拟显示驱动，支持按设备动态创建无线副屏与「只看副屏」模式。 |
| `drivers/windows-hid/` | **Windows 虚拟手柄驱动** | 洁净室开源 **SideLanternHID** UMDF 2 + 微软系统内置 VHF 纯用户态虚拟手柄驱动，支持 Xbox、DualShock 4、DualSense 与 Switch Pro 模拟。 |
| `desktop/` | **桌面端控制面** | Electron 双角色应用，管理主机被控、设备发现（LAN mDNS + Tailscale）、配对、显示器、权限与诊断日志。 |
| `player/` | **桌面端原生播放器** | 轻量纯 C++ **SDL3** 播放器（`sidelantern-player`），支持 VideoToolbox / D3D11VA 硬解、原生 10-bit `P010` HDR10、自定义分辨率与 6 行实时性能 HUD（`Ctrl+Alt+Shift+S`）。 |
| `desktop/native/tsnet/` | **桌面端内置 Tailscale** | 双向用户态 Go `tsnet` 模块（按主机名哈希选定 `UDP 41642–41649` 端口、4 MiB netstack UDP 缓冲、入站 6 端口转发 + 出站回环代理）。 |
| `desktop/native/tsnet-mobile/` | **移动端内置 Tailscale** | 基于 `gomobile` 构建的移动端库，产出 iOS `TsnetMobile.xcframework` 与 Android `tsnet-mobile.aar`。 |
| `clients/ios/` | **iOS / iPadOS 客户端** | 基于 Moonlight iOS 的定制客户端（`Moonlight.xcodeproj`），首次构建自动拉取 `TsnetMobile.xcframework`。 |
| `clients/android/` | **Android 客户端** | 基于 Moonlight Android 的定制客户端（Gradle），构建时自动校验并拉取 `tsnet-mobile.aar`。 |
| `docs/superpowers/specs/` | **跨端设计规范** | 协议契约、状态机与架构设计文档。 |

---

## 公网下通过 Tailscale 实现 P2P（直连）的条件与限制

内置 Tailscale 可以让你在不暴露 Sunshine 串流与管理端口的前提下跨公网远程串流。要获得低延迟的 **P2P 直连（`DIRECT`）**（避免回落到延迟高、带宽窄的 **DERP 中继**），需要满足以下网络条件并注意主机上行带宽限制：

### 1. NAT 打洞与直连（`DIRECT`）条件

- **至少有一端不能处于严格对称型 NAT（Symmetric NAT）**，且网络未封禁出站 UDP。如果**两端同时**处于严格对称 NAT 或阻断 UDP 的企业防火墙下（例如限制严格的公司 Wi-Fi 加手机蜂窝 CGNAT），打洞会失败并回落到 Tailscale **DERP 中继**，延迟明显上升且带宽受限（通常仅够 **5–15 Mbps**）。
- **主机端路由器推荐配置**：
  - 在主机所在家用路由器上开启 **UPnP / NAT-PMP**，**或者**给主机手动配置 **`UDP 41642–41649`** 端口转发（Port Forwarding）。
  - SideLantern 桌面端 `side-lantern-tsnet` 会避开官方 Tailscale 的 `41641` 端口，根据主机名哈希在 **`UDP 41642–41649`** 中确定性选定固定端口（若被占用则顺延至该范围内下一个空闲端口）。在主机路由器放行这个小端口段，可以明显提高从 4G/5G 蜂窝网络和公司网络打洞直连的成功率。
  - 若路由器支持 NAT 类型设置，优先选择 **Full Cone NAT（NAT1）**。
- **主机防火墙放行**：
  - Windows 安装包会自动为 `side-lantern-tsnet.exe` 创建入站放行规则 `SideLantern-Tsnet-In-UDP`（`UDP 41642–41649`）。如安装了第三方安全软件或处于企业内网，请同步放行该 UDP 端口段。
  - 为支持局域网主机发现，Windows 安装包还会为 `SideLantern.exe` 创建入站规则 `SideLantern-Desktop-In-UDP-5353`（`UDP 5353`，仅限域/专用网络与本地子网），并添加公用网络配置文件的显式阻止规则，以避免首次启动时弹出 Windows 防火墙提示，同时在公用网络下禁止局域网发现流量。
- **账号、建连切换与界面状态徽章**：
  - 两端需登录同一 Tailscale 账号（或通过 ACL 放行互通）。刚建连时可能先经 DERP 握手，几秒内打洞完成后会自动升级为 `DIRECT`。
  - 桌面端界面会实时显示链路状态徽章（**`直连 (IPv6)`**、**`直连 (IPv4)`** 或 **`DERP 中继`**，英文界面对应 **`Direct (IPv6)`** / **`Direct (IPv4)`** / **`DERP Relay`**），可直接确认当前链路状态。

### 2. 无公网 IPv4 时的公网 IPv6 P2P 直连

- **没有公网 IPv4 也能实现 P2P 直连**：目前大多数家用宽带与 4G/5G 手机蜂窝网络都会默认下发原生的**公网 IPv6 单播地址**，不存在运营商级对称 NAT（CGNAT）。
- 即使两端 IPv4 都位于运营商 CGNAT 之后，只要在家庭光猫/路由器上开启 **IPv6**（并避免路由器 IPv6 防火墙拦截 UDP 打洞或放行 `UDP 41642–41649`），通常就能直接建立 **`直连 (IPv6)`**（`Direct (IPv6)`）低延迟 P2P 通道。
- 若公司或校园网络具备 IPv6 或 NAT66 出口且未封禁出站 UDP，通常也可以打通手机 4G/5G 的原生公网 IPv6 地址，实现 **`直连 (IPv6)`**，绕开 IPv4 NAT 限制（但若同时遇到对称型 NAT66 与严格拦截入站的蜂窝 IPv6 防火墙，仍可能回落到 DERP 中继）。
- **如何确认**：查看 SideLantern 的 Tailscale 状态摘要或远程设备卡片徽章。走通 IPv6 直连后会直接显示 **`直连 (IPv6)`**（同时 `tsnet.log` 会记录 `mode=direct family=ipv6`）。

### 3. 公网宽带上行带宽与码率限制

- **跨公网串流的真正瓶颈是主机端家庭宽带的公网上行带宽**，而不是主机下行带宽或客户端下载带宽。
- Sunshine 串流会在目标视频码率之上叠加约 **20% 的 FEC 纠错冗余包** 以及 **WireGuard / UDP / IP 封装开销**（实际物理上行线速约为设定码率的 **1.25 倍**）。例如设定 `80 Mbps` 时，实际需要约 `100 Mbps` 的物理上行带宽。
- 一旦超过主机宽带的上行上限，会触发运营商光猫/BRAS 的周期性限速丢包（常见 100 ms 令牌桶），即便 Ping 延迟只有几毫秒，也会出现视频帧凑不齐包卡死、音频周期性断续的现象。
- **远程（Tailscale）安全码率参考公式：`主机实测公网上行带宽 × 70%`**：
  - 主机上行 **30 Mbps** → 建议设 **18–22 Mbps**
  - 主机上行 **50 Mbps** → 建议设 **30–35 Mbps**
  - 主机上行 **100 Mbps** → 建议设 **65–75 Mbps**
  - 回落 **DERP 中继** 时 → 建议降到 **5–15 Mbps**
- **实用建议**：桌面端已在 **客户端设置** 中拆分为「局域网码率」与「远程（Tailscale）码率」，系统按路由自动切换。公网受限码率下建议优先使用 **AV1** 或 **HEVC** 硬件编解码，同等码率下清晰度明显高于 H.264。

---

## 从源码构建

请带子模块完整克隆仓库（主机引擎、播放器、iOS 与 Android 均依赖对应子模块）：

```bash
git clone --recursive https://github.com/Xu-Perry/SideLantern.git
```

- **桌面端与播放器开发**：见 [desktop/README.md](desktop/README.md)
- **Windows 安装包构建**：见 [desktop/installer/README.md](desktop/installer/README.md)
- **macOS 应用与 DMG 构建**：见 [desktop/installer/macos/README.md](desktop/installer/macos/README.md)
- **iOS / iPadOS 客户端**：用 Xcode 打开 `clients/ios/Moonlight.xcodeproj`（详见 [clients/ios/README.md](clients/ios/README.md)，首次编译会自动拉取 `TsnetMobile.xcframework`）
- **Android 客户端**：用 Android Studio 打开 `clients/android/` 或运行 `cd clients/android && ./gradlew assembleNonRootDebug`（详见 [clients/android/README.md](clients/android/README.md)）
- **移动端 `tsnet` 库**：位于 `desktop/native/tsnet-mobile/`，执行 `./build.sh [ios|android|all]` 构建；预编译产物发布在 [GitHub Releases](https://github.com/Xu-Perry/SideLantern/releases)

> 默认使用与原版 Sunshine 相同的串流端口（`47984–48010`）。如需与已安装的原版 Sunshine 同机共存，可在桌面端 **主机设置** 中修改共存基准端口（例如 `48989`），或先停止原版 Sunshine 服务。

---

## 参与贡献

欢迎提交 Pull Request、反馈或修复问题、完善文档、参与中英文本地化及跨平台测试。仓库结构、各模块构建与测试命令、兼容性准则以及 PR 规范请查阅 [CONTRIBUTING.zh-CN.md](CONTRIBUTING.zh-CN.md)（[English](CONTRIBUTING.md)）。

---

## 上游与协议

基于 [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine)、[moonlight-stream/moonlight-ios](https://github.com/moonlight-stream/moonlight-ios) 与 [moonlight-stream/moonlight-android](https://github.com/moonlight-stream/moonlight-android) 开发，遵循 **GNU General Public License v3.0** 协议，详见 [LICENSE](LICENSE)。

Windows 虚拟显示驱动组件部分源自 [SudoMaker/SudoVDA](https://github.com/SudoMaker/SudoVDA) 与 [Microsoft Windows Indirect Display Driver 示例](https://github.com/microsoft/Windows-driver-samples/tree/master/video/IndirectDisplay)，详见 [drivers/windows-vdd/NOTICE.txt](drivers/windows-vdd/NOTICE.txt) 与 [drivers/windows-vdd/LICENSE.txt](drivers/windows-vdd/LICENSE.txt)。

Windows 虚拟手柄驱动（**SideLanternHID**，位于 [drivers/windows-hid/](drivers/windows-hid/)）为基于 UMDF 2 与微软系统内置 VHF 的洁净室开源实现，遵循 **GPL-3.0-or-later** 协议。
