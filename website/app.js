(function () {
  const release = window.SIDELANTERN_RELEASE;
  if (!release) return;

  const I18N = {
    zh: {
      pageTitle: "SideLantern | 低延迟远程桌面、游戏串流与无线副屏",
      navFeatures: "功能说明",
      navDownload: "下载安装",
      navQuickstart: "快速上手",
      navFaq: "常见问题",
      navSponsor: "赞赏支持",
      navDownloadCta: "下载",
      heroPill: "{version} · 开源免费 · GPLv3",
      heroTitlePrefix: "远程桌面、游戏串流与",
      heroTitleAccent: "无线副屏",
      heroSubtitle:
        "基于 Sunshine 与 Moonlight 构建，覆盖 Windows、macOS、iOS / iPadOS 与 Android / Android TV。桌面端单应用兼顾主机与客户端，自带虚拟屏配置、可选内置 Tailscale / EasyTier、跨端麦克风透传、剪贴板同步与移动端触控板手势。",
      heroPrimaryFallback: "下载 SideLantern",
      heroPrimaryDetected: "下载 {platform} 版",
      heroSecondary: "查看各平台下载",
      heroMeta1: "兼容原版 Moonlight",
      heroMeta2: "4K 高刷 · 10-bit HDR10 · AV1 硬解",
      heroMeta3: "可选内置 Tailscale / EasyTier",
      heroMeta4: "跨端麦克风与剪贴板同步",
      topoHostTitle: "Windows / macOS 主机",
      topoHostSub: "原生硬编 · 虚拟扩展屏 · 虚拟麦克风 · 锁屏唤醒",
      topoBadge: "LAN / P2P 加密直连",
      topoClientTitle: "跨端低延迟客户端",
      topoClientSub: "macOS · Windows · iOS / iPadOS · Android\u00a0/\u00a0TV",
      sc1Route: "外出 / 5G 远程",
      sc1Title: "电脑放家里，外出直接连回去",
      sc1Desc:
        "内置用户态 Tailscale（按主机名哈希选定 UDP 41642–41649）与 EasyTier（自备节点），免公网 IPv4 优先尝试 P2P 直连，自动切换局域网与远程两套码率。",
      sc2Route: "iPad / 平板 / 笔记本",
      sc2Title: "无线扩展屏与 macOS 仅虚拟屏模式",
      sc2Desc:
        "macOS 支持扩展副屏、仅虚拟屏模式（同步窗口并熄灭 MacBook 内置屏背光，休眠或异常退出自动恢复）与原生 Retina HiDPI；Windows 可选配置 MttVDD，自动匹配分辨率、帧率与 HDR。",
      sc3Route: "Windows ↔ macOS 互连",
      sc3Title: "桌面端单应用兼顾主机与客户端",
      sc3Desc:
        "一个安装包同时包含 Sunshine 主机引擎与纯 C++ SDL3 播放器，支持休眠唤醒与锁屏界面直接串流解锁。",
      eyebrowFeatures: "功能说明",
      featuresTitle: "把常要分别配置的组件整合到一个工具里",
      featuresDesc:
        "基于开源的 Sunshine 与 Moonlight 构建，兼容原版 Moonlight 客户端，减少重复装驱动、配组网、搭语音通道的琐碎步骤。",
      f1Title: "可选内置 Tailscale 与 EasyTier",
      f1Desc:
        "桌面与移动端均内置用户态 Tailscale（UDP 41642–41649 确定性端口）与 EasyTier（自备节点），无需安装系统级 VPN 客户端；支持 IPv4 打洞、原生 IPv6 直连与局域网/远程双码率切换。",
      f1Scope: "适用：Windows / macOS / iOS / Android / TV",
      f2Title: "macOS 与 Windows 虚拟显示器",
      f2Desc:
        "macOS 支持扩展副屏、仅虚拟屏模式（迁移窗口与 Spaces 并把内置背光降到 0，支持休眠与异常退出恢复）及原生 Retina HiDPI；Windows 提供可选 MttVDD 配置（不覆盖用户原有设置），动态匹配分辨率、刷新率与 HDR。",
      f2Scope: "适用：Windows / macOS 主机",
      f3Title: "纯 C++ SDL3 硬件解码播放器",
      f3Desc:
        "无 Qt 依赖的轻量客户端，支持 VideoToolbox（含 M3/M4 AV1 硬解）与 D3D11VA 硬解、原生 10-bit P010 HDR10 输出、自定义偶数分辨率及 6 行实时性能浮层。",
      f3Scope: "适用：Windows / macOS 客户端",
      f4Title: "双角色桌面端与移动端触控板手势",
      f4Desc:
        "Windows / macOS 单应用兼顾主机与客户端，支持休眠唤醒和锁屏解锁；iOS / Android 触控板支持速度加速、可调指针速度、长按/双击拖拽、带惯性双指横竖滚动与捏合缩放，以及跟随 macOS 主机偏好的三指/四指手势。",
      f4Scope: "适用：Windows / macOS / iOS / Android",
      f5Title: "剪贴板同步与移动端文件传输",
      f5Desc:
        "支持跨端双向纯文本剪贴板同步（主机端可随时开关）；移动端连接 Windows 主机时，复用已配对设备证书，通过证书固定 HTTPS 浏览目录并双向传输文件。",
      f5Scope: "剪贴板：全端 | 文件传输：Windows 主机 ↔ iOS / Android",
      f6Title: "兼容原版 Moonlight，可与 Sunshine 共存",
      f6Desc:
        "主机端兼容原版 Moonlight 客户端配对与串流；在「主机设置」中可自定义主机基准端口，与已安装的原版 Sunshine 同机共存。",
      f6Scope: "适用：Windows / macOS 主机",
      micBadge: "语音输入",
      micTitle: "跨端麦克风透传与远程语音输入",
      micDesc:
        "串流时直接把桌面端、iOS / iPadOS 或 Android 的麦克风传给远端主机，适合语音通话、线上会议，或远程向 AI 编程工具口述输入。",
      micScope: "全端客户端 ↔ macOS / Windows 主机",
      micPoint1Title: "按需触发，保留蓝牙 A2DP 音质",
      micPoint1Desc:
        "仅在主机应用开始录音时激活客户端麦克风，录音结束后立即释放，闲置期间保留 AirPods 等蓝牙耳机的 A2DP 立体声音质。",
      micPoint2Title: "macOS 与 Windows 原生虚拟麦",
      micPoint2Desc:
        "macOS 提供已公证的纯输入 CoreAudio 虚拟麦克风（支持一键安装）；Windows 复用 Steam Streaming Microphone（主机需安装 Steam）并自动统一采样格式。",
      micPoint3Title: "复用现有 mTLS 加密隧道",
      micPoint3Desc:
        "直接走现有的 LAN / Tailscale / EasyTier mTLS 连接传输，无需额外端口；采用 Opus 48 kHz 编码，内置回声消除（AEC）与自动避让降音。",
      tvBadge: "TV 适配",
      tvTitle: "Android TV 客厅大屏适配",
      tvDesc:
        "同一份 APK 即可安装到电视与盒子：自带原生 Android TV 桌面横幅、高对比度方向键焦点环并保留返回后的焦点位置；串流中可用遥控器返回 / 菜单键或手柄 L1+R1+Start+Select 唤出紧凑单列侧栏。",
      tvScope: "Android / Android TV 共用 APK",
      eyebrowDownload: "下载",
      downloadTitle: "下载各平台安装包",
      downloadDesc:
        "当前最新预发布版本：{version}（{date}）。开源免费（GPLv3），由 Cloudflare R2 提供下载并镜像到 GitHub Releases，Android 与 Android TV 共用同一 APK。",
      dlAndroidName: "Android / TV",
      dlAndroidTvBadge: "手机与电视通用",
      dlAndroidTvNote:
        "适配 Android TV：原生桌面横幅、高对比度遥控器焦点，支持返回 / 菜单键或手柄 L1+R1+Start+Select 唤出侧栏",
      recTag: "当前平台",
      btnDownload: "下载安装包",
      btnTestflight: "通过 TestFlight 安装",
      matrixColFeature: "平台能力一览",
      matrixHost: "被控主机端",
      matrixClient: "主控客户端",
      matrixTailscale: "内置 Tailscale / EasyTier",
      matrixVdd: "虚拟显示器（主机）",
      matrixMic: "跨端麦克风透传",
      matrixClipboard: "双向文本剪贴板同步",
      matrixFiles: "双向文件传输",
      matrixMoonlight: "兼容原版 Moonlight",
      mYes: "支持",
      mVddMac: "扩展 / 仅虚拟屏 / HiDPI",
      mVddWin: "可选 MttVDD / HDR",
      mMicMac: "主机 + 客户端",
      mMicWin: "主机（需 Steam）+ 客户端",
      mMicClient: "客户端",
      mFilesWin: "服务端（对移动端）",
      mFilesMobile: "客户端（连 Windows 主机）",
      mNone: "暂未支持",
      mDash: "-",
      dlFooterText: "安装包托管于 Cloudflare R2 并同步镜像到 GitHub Releases，附带 SHA-256 校验值。",
      dlFooterChecksums: "查看 SHA256SUMS.txt",
      dlFooterAllReleases: "历史版本与更新日志",
      eyebrowQuickstart: "快速上手",
      quickstartTitle: "三步完成首次连接",
      s1Title: "安装并启动主机端",
      s1Desc:
        "在 Windows 或 macOS 主机上安装并启动 SideLantern，完成权限授权与可选虚拟屏配置。若同机装有原版 Sunshine，可在主机设置里修改基准端口共存。",
      s2Title: "局域网发现，或开启内置远程组网",
      s2Desc:
        "同局域网下客户端通过 mDNS 自动发现主机；跨公网访问时，在两端登录同一 Tailscale 账号或配置自备 EasyTier 节点即可。",
      s3Title: "输入 PIN 配对后开始串流",
      s3Desc:
        "在主机端弹窗确认配对，之后即可选择主显示器、物理副屏或虚拟扩展屏开始串流。",
      eyebrowFaq: "常见问题",
      faqTitle: "常见问题与当前限制",
      q1: "家里没有公网 IPv4，能在外面用 5G 远程连回家吗？",
      a1: "可以。在两端开启内置 Tailscale 后，会优先尝试 NAT 打洞与原生公网 IPv6 直连（无需公网 IPv4）。桌面端会按主机名哈希在 <code>UDP 41642–41649</code> 中确定性选端口，在家庭路由器开启 UPnP 或转发该端口段可进一步提升 5G 下的 P2P 直连率；也可以选择自备节点的 EasyTier。",
      q2: "已经装了原版 Sunshine 或 Moonlight，会冲突吗？",
      a2: "SideLantern 主机端兼容原版 Moonlight 客户端。如需与原版 Sunshine 同机共存，只需在桌面端「主机设置」中切换自定义基准端口（例如 <code>48989</code>），客户端会自动发现新端口。",
      q3: "目前有哪些已知限制？",
      a3: "当前仍处于预发布阶段（<code>-rc</code>）：(1) macOS 仅支持 <strong>Apple Silicon + macOS 15.0+</strong>；(2) 文件传输目前仅支持 <strong>iOS / Android 客户端连接 Windows 主机</strong>，macOS 主机与桌面客户端暂未支持；(3) Windows 虚拟麦克风复用 <code>Steam Streaming Microphone</code>，因此主机需安装 Steam；(4) iOS 目前通过 TestFlight（及未签名 IPA）分发，尚未上架 App Store。",
      q4: "各端最低系统版本要求是什么？",
      a4: "Windows 需 <code>Windows 10 / 11 (x64)</code>；macOS 需 <code>macOS 15.0+ (Apple Silicon)</code>；iOS / iPadOS 需 <code>15.0+</code>；Android / Android TV 需 <code>5.0+</code>。",
      q5: "画面会经过第三方服务器中转吗？",
      a5: "不会。局域网与 P2P 远程直连场景下，音视频流与文件传输完全在你的设备之间点对点加密直连；仅在两端均被严格防火墙拦截无法打洞时，才会经 Tailscale DERP 加密中继转发。",
      q6: "跨端麦克风透传需要额外开端口，或影响 AirPods 音质吗？",
      a6: "不需要额外端口。语音采用 <code>Opus 48 kHz</code> 编码，直接复用现有 mTLS 加密隧道（支持 LAN / Tailscale / EasyTier），并内置回声消除（AEC）与自动避让。客户端仅在主机应用实际开始录音时按需激活麦克风，录音结束后立即释放，因此闲置期间可保持 AirPods 等蓝牙耳机的 A2DP 立体声音质。主机端在 macOS 上提供一键安装的已公证纯输入 CoreAudio 虚拟麦克风，Windows 上则复用 <code>Steam Streaming Microphone</code>（需主机已安装 Steam）。",
      eyebrowSponsor: "赞赏支持",
      sponsorTitle: "如果 SideLantern 对你有帮助，欢迎请喝杯咖啡",
      sponsorDesc:
        "SideLantern 完全开源免费，支持 Windows、macOS、iOS / iPadOS 与 Android / Android TV。如果你觉得它省下了不少折腾时间，欢迎随缘请喝杯咖啡。",
      sponsorNote:
        "说明：赞赏完全出于自愿无偿支持，不附带任何付费功能、授权许可或额外服务承诺；所有功能对全部用户永久开放。",
      sponsorQrLabel: "微信扫一扫 · 赞赏码",
      sponsorQrSub: "欢迎请喝杯咖啡",
      footerNote: "基于开源项目 Sunshine 与 Moonlight 构建 · 遵循 GNU GPLv3 协议",
      footerSponsor: "赞赏支持",
      footerGithub: "GitHub 仓库",
      footerReleases: "版本发布",
      footerLicense: "GPLv3 协议"
    },
    en: {
      pageTitle: "SideLantern | Remote Desktop, Game Streaming & Wireless Display",
      navFeatures: "Features",
      navDownload: "Download",
      navQuickstart: "Quick Start",
      navFaq: "FAQ",
      navSponsor: "Sponsor",
      navDownloadCta: "Download",
      heroPill: "{version} · Open Source · GPLv3",
      heroTitlePrefix: "Low-latency remote desktop and ",
      heroTitleAccent: "wireless displays",
      heroSubtitle:
        "Built on Sunshine and Moonlight for Windows, macOS, iOS / iPadOS, and Android / Android TV. One desktop app acts as both host and client, with bundled virtual display setup, optional Tailscale / EasyTier, cross-platform mic forwarding, clipboard sync, and mobile trackpad gestures.",
      heroPrimaryFallback: "Download SideLantern",
      heroPrimaryDetected: "Download for {platform}",
      heroSecondary: "All Platforms",
      heroMeta1: "Moonlight-compatible",
      heroMeta2: "4K High-Refresh · 10-bit HDR10 · AV1",
      heroMeta3: "Optional Tailscale / EasyTier",
      heroMeta4: "Mic Forwarding & Clipboard Sync",
      topoHostTitle: "Windows / macOS Host",
      topoHostSub: "HW Encode · Virtual Display · Virtual Mic · Wake",
      topoBadge: "Encrypted LAN / P2P",
      topoClientTitle: "Cross-Platform Clients",
      topoClientSub: "macOS · Windows · iOS / iPadOS · Android\u00a0/\u00a0TV",
      sc1Route: "Remote / 5G",
      sc1Title: "Leave your desktop at home, connect from anywhere",
      sc1Desc:
        "Optional userspace Tailscale (deterministic port in UDP 41642–41649) and EasyTier (BYO node) establish P2P links without public IPv4 and apply separate LAN and remote bitrates.",
      sc2Route: "iPad / Tablet / Laptop",
      sc2Title: "Virtual extended display and macOS virtual-only mode",
      sc2Desc:
        "macOS supports extended and virtual-only modes (mirrors windows and Spaces while dimming the built-in MacBook backlight to 0 with sleep/crash recovery) plus native Retina HiDPI. Windows includes optional MttVDD setup with dynamic resolution, refresh rate, and HDR matching.",
      sc3Route: "Windows ↔ macOS",
      sc3Title: "Single desktop app for both host and client",
      sc3Desc:
        "One installer includes both the Sunshine-based host engine and a C++ SDL3 player, with display wake and direct lock-screen streaming so you can unlock from the client keyboard.",
      eyebrowFeatures: "Features",
      featuresTitle: "The pieces people usually wire up separately, packaged together",
      featuresDesc:
        "Built on the open-source Sunshine and Moonlight projects and compatible with standard Moonlight clients, without needing separate drivers, VPN daemons, or audio bridges.",
      f1Title: "Optional Built-in Tailscale & EasyTier",
      f1Desc:
        "Embedded userspace Tailscale (deterministic per-host port in UDP 41642–41649) and EasyTier (bring your own node) across desktop and mobile, with no system VPN daemon needed. Supports IPv4 hole punching, native IPv6 direct P2P, and separate LAN/remote bitrates.",
      f1Scope: "Platforms: Windows / macOS / iOS / Android / TV",
      f2Title: "Virtual Displays on macOS & Windows",
      f2Desc:
        "macOS supports extended display and virtual-only mode (mirrors windows/Spaces, dims the built-in MacBook backlight to 0 with sleep/crash recovery) plus native Retina HiDPI. Windows offers optional MttVDD setup (leaves existing user configs untouched) with dynamic resolution, refresh, and HDR matching.",
      f2Scope: "Platforms: Windows / macOS Host",
      f3Title: "Pure C++ SDL3 Desktop Player",
      f3Desc:
        "Lightweight Qt-free desktop client with VideoToolbox (including M3/M4 AV1) and D3D11VA hardware decoding, native 10-bit P010 HDR10 output, custom even resolutions, and a 6-line live telemetry HUD.",
      f3Scope: "Platforms: Windows / macOS Client",
      f4Title: "Dual-Role Desktop & Mobile Trackpad Gestures",
      f4Desc:
        "One desktop installer covers both hosting and streaming, waking sleeping displays to unlock from the lock screen. Mobile trackpad supports velocity acceleration, configurable pointer speed, long-press/double-tap drag, 2-finger H+V scroll with inertia and pinch zoom, and 3-/4-finger gestures following macOS host preferences.",
      f4Scope: "Platforms: Windows / macOS / iOS / Android",
      f5Title: "Clipboard Sync & File Transfer",
      f5Desc:
        "Bidirectional text clipboard sync across platforms (with a host-side toggle), plus mobile-to-Windows folder browsing and bidirectional file transfer over certificate-pinned HTTPS using paired device certificates.",
      f5Scope: "Clipboard: All | Files: Windows Host ↔ iOS / Android",
      f6Title: "Moonlight-Compatible & Sunshine Coexistence",
      f6Desc:
        "Standard Moonlight clients pair and stream directly. Set a custom host base port in Host Settings to run side-by-side with an existing upstream Sunshine installation.",
      f6Scope: "Platforms: Windows / macOS Host",
      micBadge: "Voice Input",
      micTitle: "Cross-Platform Mic Forwarding",
      micDesc:
        "Forward your microphone from desktop, iOS / iPadOS, or Android clients to the remote host during a stream. Useful for voice chat, meetings, or dictating to AI coding tools remotely.",
      micScope: "All Clients ↔ macOS / Windows Host",
      micPoint1Title: "On-Demand Capture, Intact A2DP Audio",
      micPoint1Desc:
        "Activates the client mic only while a host app is recording and releases it immediately afterward, keeping AirPods and Bluetooth A2DP stereo quality intact when idle.",
      micPoint2Title: "macOS & Windows Host Virtual Mics",
      micPoint2Desc:
        "One-click notarized input-only CoreAudio virtual mic on macOS. Reuses Steam Streaming Microphone on Windows (requires Steam installed) with automatic sample format normalization.",
      micPoint3Title: "No Extra Ports, Over Existing mTLS",
      micPoint3Desc:
        "Runs over the existing encrypted mTLS tunnel (LAN / Tailscale / EasyTier) with Opus 48 kHz voice encoding, echo cancellation (AEC), and auto-ducking.",
      tvBadge: "TV Support",
      tvTitle: "Android TV Support",
      tvDesc:
        "The same Android APK works on Android TV devices with a Leanback launcher banner, high-contrast D-pad focus rings with preserved focus state, and a compact single-column sidebar via TV remote Back/Menu or gamepad L1+R1+Start+Select.",
      tvScope: "Single APK for Phone, Tablet & TV",
      eyebrowDownload: "Download",
      downloadTitle: "Download for your platform",
      downloadDesc:
        "Latest pre-release: {version} ({date}). Open source (GPLv3), hosted on Cloudflare R2 and mirrored on GitHub Releases. One APK covers Android and Android TV.",
      dlAndroidName: "Android / TV",
      dlAndroidTvBadge: "Phone & TV",
      dlAndroidTvNote:
        "Android TV support: Leanback banner, high-contrast D-pad focus, and compact sidebar via remote Back/Menu or gamepad L1+R1+Start+Select",
      recTag: "Detected",
      btnDownload: "Download",
      btnTestflight: "Install via TestFlight",
      matrixColFeature: "Platform Capability Matrix",
      matrixHost: "Streaming Host",
      matrixClient: "Streaming Client",
      matrixTailscale: "Built-in Tailscale / EasyTier",
      matrixVdd: "Virtual Display (Host)",
      matrixMic: "Cross-Platform Mic Forwarding",
      matrixClipboard: "Bidirectional Text Clipboard",
      matrixFiles: "Bidirectional File Transfer",
      matrixMoonlight: "Moonlight Compatibility",
      mYes: "Supported",
      mVddMac: "Extended / Virtual-only / HiDPI",
      mVddWin: "Optional MttVDD / HDR",
      mMicMac: "Host & Client",
      mMicWin: "Host (needs Steam) & Client",
      mMicClient: "Client",
      mFilesWin: "Server (for mobile)",
      mFilesMobile: "Client (to Windows host)",
      mNone: "Not yet",
      mDash: "-",
      dlFooterText:
        "Binaries are hosted on Cloudflare R2 and mirrored on GitHub Releases with SHA-256 checksums.",
      dlFooterChecksums: "View SHA256SUMS.txt",
      dlFooterAllReleases: "All Releases & Changelog",
      eyebrowQuickstart: "Quick Start",
      quickstartTitle: "Get connected in three steps",
      s1Title: "Install and start on your host PC or Mac",
      s1Desc:
        "Run the Windows or macOS installer, grant permissions, and enable the optional virtual display. If upstream Sunshine is installed on the same machine, set a custom base port in Host Settings.",
      s2Title: "Discover on LAN or enable built-in remote networking",
      s2Desc:
        "Devices on the same Wi-Fi appear automatically via mDNS. For remote access, sign into the same Tailscale account on both ends or configure your own EasyTier node.",
      s3Title: "Pair with a PIN and start streaming",
      s3Desc:
        "Approve the pairing prompt on the host once, then choose your primary display, physical monitor, or virtual display.",
      eyebrowFaq: "FAQ",
      faqTitle: "Common questions & current limitations",
      q1: "Can I stream over 5G without a public IPv4 address?",
      a1: "Yes. With built-in Tailscale enabled, SideLantern attempts NAT traversal and native public IPv6 direct connections without needing public IPv4. Desktop hosts pick a deterministic port in <code>UDP 41642–41649</code> hashed from the hostname; enabling UPnP or forwarding that range on your home router improves cellular direct-connection rates. You can also use EasyTier with your own node.",
      q2: "Will it conflict with upstream Sunshine or Moonlight?",
      a2: "SideLantern hosts work with standard Moonlight clients. To run alongside upstream Sunshine on the same machine, set a custom host base port (for example <code>48989</code>) in Host Settings, and clients will discover it automatically.",
      q3: "What are the current limitations?",
      a3: "SideLantern is still in pre-release (<code>-rc</code>): (1) macOS requires <strong>Apple Silicon and macOS 15.0+</strong>; (2) file transfer currently works between <strong>iOS / Android clients and a Windows host</strong> only (not macOS host or desktop clients yet); (3) Windows virtual mic reuses <code>Steam Streaming Microphone</code>, so Steam must be installed on the Windows host; (4) iOS is distributed via TestFlight and an unsigned IPA, not the App Store yet.",
      q4: "What are the minimum OS requirements?",
      a4: "Windows: <code>Windows 10 / 11 (x64)</code>; macOS: <code>macOS 15.0+ (Apple Silicon)</code>; iOS / iPadOS: <code>15.0+</code>; Android / Android TV: <code>5.0+</code>.",
      q5: "Does my video stream go through a central server?",
      a5: "No. LAN and direct P2P streams stay encrypted end-to-end between your own devices. Encrypted Tailscale DERP relays are used only as a fallback when strict firewalls block direct UDP on both sides.",
      q6: "Does cross-platform mic forwarding require extra ports or degrade AirPods audio?",
      a6: "No extra ports are needed. Voice audio uses <code>Opus 48 kHz</code> over the existing encrypted mTLS tunnel (LAN / Tailscale / EasyTier), with built-in AEC and auto-ducking. On-demand capture activates the client mic only while a host app is recording and releases it immediately afterward, preserving A2DP stereo quality on AirPods and other Bluetooth headphones when idle. Hosts use a one-click notarized input-only CoreAudio virtual mic on macOS, or reuse <code>Steam Streaming Microphone</code> on Windows (requires Steam installed).",
      eyebrowSponsor: "Sponsor",
      sponsorTitle: "Support the project",
      sponsorDesc:
        "SideLantern is free and open source across Windows, macOS, iOS / iPadOS, and Android / Android TV. If it saves you time, voluntary donations are welcome.",
      sponsorNote:
        "Note: Donations are completely voluntary and come with no paid tiers, exclusive features, or service obligations. Every feature remains free and open to everyone.",
      sponsorQrLabel: "WeChat Appreciation Code",
      sponsorQrSub: "Scan with WeChat",
      footerNote: "Built on open-source Sunshine & Moonlight · Licensed under GNU GPLv3",
      footerSponsor: "Sponsor",
      footerGithub: "GitHub",
      footerReleases: "Releases",
      footerLicense: "GPLv3 License"
    }
  };

  function detectPlatform() {
    const ua = navigator.userAgent || "";
    const platform = (navigator.userAgentData && navigator.userAgentData.platform) || navigator.platform || "";
    if (/android/i.test(ua)) return "android";
    if (/iphone|ipad|ipod/i.test(ua) || (/mac/i.test(platform) && navigator.maxTouchPoints > 1)) return "ios";
    if (/win/i.test(platform) || /windows/i.test(ua)) return "windows";
    if (/mac/i.test(platform) || /macintosh|mac os x/i.test(ua)) return "macos";
    return null;
  }

  function isDarkMode() {
    if (currentTheme === "dark") return true;
    if (currentTheme === "light") return false;
    return !!(window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches);
  }

  const params = new URLSearchParams(window.location.search);
  const paramLang = params.get("lang");
  const paramTheme = params.get("theme");

  const detectedPlatform = detectPlatform();
  let currentLang =
    paramLang === "en" || paramLang === "zh"
      ? paramLang
      : localStorage.getItem("sl_lang") || ((navigator.language || "zh").toLowerCase().startsWith("zh") ? "zh" : "en");
  let currentTheme =
    paramTheme === "light" || paramTheme === "dark"
      ? paramTheme
      : localStorage.getItem("sl_theme") || "system";

  function applyTheme(theme, persist) {
    currentTheme = theme;
    const root = document.documentElement;
    if (theme === "light" || theme === "dark") {
      root.setAttribute("data-theme", theme);
      if (persist !== false) localStorage.setItem("sl_theme", theme);
    } else {
      root.removeAttribute("data-theme");
      if (persist !== false) localStorage.removeItem("sl_theme");
    }
    const dark = isDarkMode();
    const btn = document.getElementById("theme-toggle");
    if (btn) {
      btn.setAttribute("aria-label", dark ? "Switch to light theme" : "Switch to dark theme");
      btn.querySelector("use").setAttribute("href", dark ? "#i-sun" : "#i-moon");
    }
  }

  function t(key, vars) {
    let text = (I18N[currentLang] && I18N[currentLang][key]) || I18N.zh[key] || key;
    if (vars) {
      Object.keys(vars).forEach((k) => {
        text = text.replaceAll("{" + k + "}", vars[k]);
      });
    }
    return text;
  }

  function platformLabel(key) {
    if (key === "android") return t("dlAndroidName");
    return (release.platforms[key] && release.platforms[key].name) || key;
  }

  function renderDownloads() {
    const order = ["macos", "windows", "ios", "android"];
    const iconMap = {
      macos: "#i-apple",
      windows: "#i-windows",
      ios: "#i-phone",
      android: "#i-android"
    };
    const grid = document.getElementById("download-grid");
    grid.innerHTML = order
      .map((key) => {
        const p = release.platforms[key];
        const isRec = detectedPlatform === key;
        const displayName = platformLabel(key);
        const rawBadge = currentLang === "zh" ? p.badgeZh : p.badgeEn;
        const badge =
          key === "android" && !/\bTV\b/i.test(rawBadge)
            ? `${rawBadge} · ${t("dlAndroidTvBadge")}`
            : rawBadge;
        const req = currentLang === "zh" ? p.requirementZh : p.requirementEn;
        const rawNote = currentLang === "zh" ? p.noteZh : p.noteEn;
        const trimmedNote = rawNote.replace(/[。.]+$/, "");
        const note =
          key === "android" && !/\bTV\b/i.test(rawNote)
            ? `${trimmedNote}${currentLang === "zh" ? "。" : ". "}${t("dlAndroidTvNote")}`
            : rawNote;
        const btnLabel = key === "ios" ? t("btnTestflight") : t("btnDownload");
        const secondary = p.secondaryUrl
          ? `<a class="dl-secondary-link" href="${p.secondaryUrl}" target="_blank" rel="noopener">${
              currentLang === "zh" ? p.secondaryLabelZh : p.secondaryLabelEn
            }</a>`
          : "";
        return `
      <article class="download-card${isRec ? " recommended" : ""}">
        ${isRec ? `<span class="rec-tag">${t("recTag")}</span>` : ""}
        <div class="dl-head">
          <div class="dl-icon"><svg class="icon" aria-hidden="true"><use href="${iconMap[key]}"/></svg></div>
          <div>
            <div class="dl-name">${displayName}</div>
            <div class="dl-badge">${badge}</div>
          </div>
        </div>
        <p class="dl-note">${note}</p>
        <div class="dl-meta">
          <span>${req}</span>
          <span>${p.size}</span>
        </div>
        <div class="dl-actions">
          <a class="btn ${isRec ? "btn-primary" : "btn-secondary"}" href="${p.url}" target="_blank" rel="noopener">
            <svg class="icon" aria-hidden="true"><use href="#i-download"/></svg>
            <span>${btnLabel}</span>
          </a>
          ${secondary}
        </div>
      </article>`;
      })
      .join("");
  }

  function renderMatrix() {
    const yes = `<span class="m-yes">✓ ${t("mYes")}</span>`;
    const dash = `<span class="m-no">${t("mDash")}</span>`;
    const none = `<span class="m-no">${t("mNone")}</span>`;
    const rows = [
      [t("matrixHost"), yes, yes, dash, dash],
      [t("matrixClient"), yes, yes, yes, yes],
      [t("matrixTailscale"), yes, yes, yes, yes],
      [
        t("matrixVdd"),
        `<span class="m-yes">✓</span> <span class="m-note">${t("mVddMac")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mVddWin")}</span>`,
        dash,
        dash
      ],
      [
        t("matrixMic"),
        `<span class="m-yes">✓</span> <span class="m-note">${t("mMicMac")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mMicWin")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mMicClient")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mMicClient")}</span>`
      ],
      [t("matrixClipboard"), yes, yes, yes, yes],
      [
        t("matrixFiles"),
        none,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mFilesWin")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mFilesMobile")}</span>`,
        `<span class="m-yes">✓</span> <span class="m-note">${t("mFilesMobile")}</span>`
      ],
      [t("matrixMoonlight"), yes, yes, yes, yes]
    ];
    document.getElementById("matrix-body").innerHTML = rows
      .map((r) => `<tr>${r.map((cell) => `<td>${cell}</td>`).join("")}</tr>`)
      .join("");
  }

  function applyLanguage(lang, persist) {
    currentLang = lang;
    if (persist !== false) localStorage.setItem("sl_lang", lang);
    document.documentElement.lang = lang === "zh" ? "zh-CN" : "en";
    document.title = t("pageTitle");

    const vars = { version: release.version, date: release.releaseDate };
    document.querySelectorAll("[data-i18n]").forEach((el) => {
      el.textContent = t(el.dataset.i18n, vars);
    });
    document.querySelectorAll("[data-i18n-html]").forEach((el) => {
      el.innerHTML = t(el.dataset.i18nHtml, vars);
    });

    const primaryBtn = document.getElementById("hero-primary-btn");
    const primaryLabel = document.getElementById("hero-primary-label");
    if (detectedPlatform && release.platforms[detectedPlatform]) {
      const p = release.platforms[detectedPlatform];
      primaryBtn.href = p.url;
      primaryBtn.target = "_blank";
      primaryBtn.rel = "noopener";
      primaryLabel.textContent = t("heroPrimaryDetected", { platform: platformLabel(detectedPlatform) });
    } else {
      primaryBtn.href = "#download";
      primaryBtn.removeAttribute("target");
      primaryLabel.textContent = t("heroPrimaryFallback");
    }

    document.getElementById("lang-toggle").textContent = lang === "zh" ? "EN" : "中文";
    document.getElementById("checksums-link").href = release.checksumsUrl;
    document.getElementById("all-releases-link").href = release.allReleasesUrl;
    document.getElementById("header-github").href = release.repoUrl;
    document.getElementById("footer-github").href = release.repoUrl;
    document.getElementById("footer-releases").href = release.releasesUrl;
    document.getElementById("footer-license").href = release.repoUrl + "/blob/master/LICENSE";

    renderDownloads();
    renderMatrix();
  }

  /* Scroll Progress Bar & Active Nav Link */
  function initScrollEffects() {
    const bar = document.getElementById("scroll-progress");
    const navLinks = Array.from(document.querySelectorAll(".header-nav a[href^='#']"));
    const sections = navLinks
      .map((a) => ({ a, el: document.querySelector(a.getAttribute("href")) }))
      .filter((item) => item.el);

    function onScroll() {
      const max = document.documentElement.scrollHeight - window.innerHeight;
      const ratio = max > 0 ? Math.min(1, Math.max(0, window.scrollY / max)) : 0;
      if (bar) bar.style.transform = `scaleX(${ratio.toFixed(4)})`;

      const marker = window.scrollY + 140;
      let active = null;
      for (const s of sections) {
        if (s.el.offsetTop <= marker) active = s.a;
      }
      navLinks.forEach((a) => a.classList.toggle("active", a === active));
    }

    window.addEventListener("scroll", onScroll, { passive: true });
    onScroll();
  }

  document.getElementById("lang-toggle").addEventListener("click", () => {
    applyLanguage(currentLang === "zh" ? "en" : "zh", true);
  });

  document.getElementById("theme-toggle").addEventListener("click", () => {
    applyTheme(isDarkMode() ? "light" : "dark", true);
  });

  applyTheme(currentTheme, !paramTheme);
  applyLanguage(currentLang, !paramLang);
  initScrollEffects();
})();
