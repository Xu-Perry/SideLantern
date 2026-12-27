(function () {
  const release = window.SIDELANTERN_RELEASE;
  if (!release) return;

  const I18N = {
    zh: {
      pageTitle: "SideLantern | 低延迟远程桌面、游戏串流与无线副屏",
      navFeatures: "功能",
      navDownload: "下载",
      navQuickstart: "上手",
      navFaq: "常见问题",
      navSponsor: "赞赏",
      navDownloadCta: "下载",
      heroPill: "{version} · 开源免费 · GPLv3",
      heroTitlePrefix: "远程桌面、游戏串流与",
      heroTitleAccent: "无线副屏",
      heroSubtitle:
        "基于 Sunshine 与 Moonlight 构建，覆盖桌面、移动与 TV，自带动态多虚拟屏、同屏协作、P2P 组网与麦克风透传。",
      heroPrimaryFallback: "下载 SideLantern",
      heroPrimaryDetected: "下载 {platform} 版",
      heroSecondary: "全部平台",
      heroMeta1: "4K 高刷 · 10-bit HDR10",
      heroMeta2: "内置 Tailscale / EasyTier",
      heroMeta3: "兼容原版 Moonlight",
      topoHostTitle: "Windows / macOS 主机",
      topoHostSub: "硬件编码 · 多虚拟屏 · 虚拟麦",
      topoBadge: "LAN / P2P 加密直连",
      topoClientTitle: "跨端客户端",
      topoClientSub: "macOS · Windows · iOS · Android\u00a0/\u00a0TV",
      eyebrowFeatures: "功能",
      featuresTitle: "把常用组件整合在一处",
      featuresDesc:
        "基于开源的 Sunshine 与 Moonlight 扩展，减少驱动、组网与语音桥接的重复配置。",
      f1Title: "多块动态虚拟屏",
      f1Desc: "Windows 内置 SideLanternVDD、macOS 原生 CGVirtualDisplay，按设备创建、断开即移除。",
      f2Title: "内置远程 P2P 组网",
      f2Desc: "可选用户态 Tailscale 与自备节点 EasyTier，支持直连与双码率。",
      f3Title: "原生 SDL3 播放器",
      f3Desc: "无 Qt 依赖的 C++ 客户端，支持 10-bit HDR10、AV1 硬解与实时浮层。",
      f4Title: "跨端麦克风透传",
      f4Desc: "复用 mTLS 按需传输 Opus 语音，闲置时保留 AirPods 立体声。",
      f5Title: "移动端三模式、手势与 TV",
      f5Desc: "统一「进入桌面」与右上角三模式切换（按主机记忆，快启跟随），支持多指手势与同包 TV。",
      f6Title: "开放兼容，同机共存",
      f6Desc: "兼容原版 Moonlight 客户端，可自定义端口与原版 Sunshine 共存。",
      vdBlockEyebrow: "多设备与显示模式",
      vdBlockTitle: "一台主机，多台设备各用各的屏",
      vdBlockDesc: "支持多台设备同时串流：既可各自开启独立分辨率的无线副屏，也可同屏共享主屏或「只看副屏」玩本地合作。",
      vdCapWinTitle: "Windows · SideLanternVDD",
      vdCapWinDesc: "安装包可选内置动态虚拟显示驱动，按需创建虚拟屏并匹配分辨率、刷新率与 HDR，断开即自动移除，无需额外配置第三方驱动。",
      vdCapMacTitle: "macOS · CGVirtualDisplay",
      vdCapMacDesc: "原生虚拟显示器支持 Retina HiDPI 缩放，提供无线副屏与「只看副屏」模式，可将 MacBook 内置背光调至 0 并在退出、唤醒或异常后自动恢复。",
      vdCapMobTitle: "移动端 · 统一三模式入口",
      vdCapMobDesc: "iOS / iPadOS 与 Android 设备详情页整合为单个「进入桌面」入口，右上角切换无线副屏 / 只看副屏 / 主屏并按主机记忆，快速启动应用跟随当前模式。",
      vdColCombo: "并发组合",
      vdColStatus: "状态",
      vdColBehavior: "并发行为",
      vdTagMulti: "独立多屏",
      vdTagCoexist: "干净共存",
      vdTagShare: "同屏共享",
      vdTagGuided: "自动引导",
      vdR1Combo: "无线副屏 + 无线副屏",
      vdR1Desc: "每台设备按自身分辨率与宽高比独立创建虚拟屏，支持串流中各自调节分辨率且互不干扰，断开后自动移除。",
      vdR2Combo: "无线副屏 + 主屏",
      vdR2Desc: "一台设备串流独立虚拟副屏，另一台设备继续观看或操作主机物理主屏，彼此互不干扰。",
      vdR3Combo: "主屏 + 主屏",
      vdR3Desc: "多台设备共享主机主屏，单一采集、独立编码并提供独立 1P/2P 虚拟手柄（适合《双人成行》等本地合作）；新设备接入时提示三选一：同屏一起看 / 改用无线副屏 / 接管。",
      vdR4Combo: "只看副屏 + 只看副屏",
      vdR4Desc: "主机物理主屏保持熄灭/调暗，多台设备共同观看同一虚拟屏，新设备接入时同样提供三选一提示。",
      vdR5Combo: "只看副屏 + 无线副屏",
      vdR5Desc: "任意连接与断开顺序均可共存；断开「只看副屏」后恢复主机物理主屏，且不会中断其他无线副屏。",
      vdR6Combo: "主屏 ↔ 只看副屏",
      vdR6Desc: "唯一的物理互斥组合（因「只看副屏」会熄灭主机主屏）；后连接的设备会自动引导改用无线副屏。",
      eyebrowDownload: "下载",
      downloadTitle: "选择你的平台",
      downloadDesc: "当前预发布版 {version}（{date}）· GPLv3 开源免费，Android 与 TV 共用同一 APK。",
      dlAndroidName: "Android / TV",
      dlNoteWindows: "双角色桌面端，内置动态虚拟屏",
      recTag: "当前平台",
      btnDownload: "下载安装包",
      btnTestflight: "通过 TestFlight 安装",
      matrixColFeature: "平台能力一览",
      matrixHost: "被控主机端",
      matrixClient: "主控客户端",
      matrixTailscale: "内置 Tailscale / EasyTier",
      matrixVdd: "虚拟显示器（主机）",
      matrixMulti: "多设备并发 / 显示模式",
      matrixMic: "跨端麦克风透传",
      matrixClipboard: "双向文本剪贴板同步",
      matrixFiles: "双向文件传输",
      matrixMoonlight: "兼容原版 Moonlight",
      mYes: "支持",
      mVddMac: "CGVirtualDisplay · 多屏 / 只看副屏 / HiDPI",
      mVddWin: "内置 SideLanternVDD（可选）· 多屏 / HDR",
      mMultiHost: "多虚拟屏 / 同屏共享（1P/2P 手柄）",
      mMultiClient: "统一三模式切换 / 同屏",
      mMicMac: "主机 + 客户端",
      mMicWin: "主机（需 Steam）+ 客户端",
      mMicClient: "客户端",
      mFilesWin: "服务端（对移动端）",
      mFilesMobile: "客户端（连 Windows）",
      mNone: "暂未支持",
      mDash: "-",
      dlFooterText: "安装包托管于 Cloudflare R2 并镜像至 GitHub Releases，附带 SHA-256 校验。",
      dlFooterChecksums: "SHA256SUMS.txt",
      dlFooterAllReleases: "历史版本与更新日志",
      eyebrowQuickstart: "快速上手",
      quickstartTitle: "三步开始串流",
      s1Title: "安装并启动主机端",
      s1Desc: "在 Windows（可选内置 SideLanternVDD）或 macOS 上安装并完成授权，按需自定义共存端口。",
      s2Title: "局域网发现或开启远程组网",
      s2Desc: "同局域网通过 mDNS 自动发现；跨公网登录同一 Tailscale 或配置自备 EasyTier 节点。",
      s3Title: "输入 PIN 配对并连接",
      s3Desc: "主机端确认一次配对后，点击「进入桌面」并切换无线副屏、只看副屏或主屏；多台设备可同时连。",
      eyebrowFaq: "常见问题",
      faqTitle: "常见问题与当前限制",
      q1: "没有公网 IPv4，外出 5G 能直连回家吗？",
      a1: "可以。开启内置 Tailscale 后会优先尝试 NAT 打洞与原生 IPv6 直连；桌面端按主机名固定选用 <code>UDP 41642–41649</code>，路由器开启 UPnP 或端口转发可进一步提高直连率，也可用自备节点的 EasyTier。",
      q2: "已经装了原版 Sunshine 或 Moonlight，会冲突吗？",
      a2: "主机端直接兼容原版 Moonlight 客户端。如需与原版 Sunshine 同机运行，在「主机设置」中修改基准端口（如 <code>48989</code>），客户端会自动发现。",
      q3: "麦克风透传要开额外端口，或影响 AirPods 音质吗？",
      a3: "不需要额外端口。语音以 <code>Opus 48 kHz</code> 复用现有 mTLS 隧道传输并带 AEC，仅在主机录音时按需激活、结束后立即释放，闲置时保持 AirPods A2DP 立体声音质。",
      q4: "画面会经过第三方服务器中转吗？",
      a4: "不会。局域网与 P2P 直连均在你的设备间端到端加密传输；仅在双方防火墙均拦截直连时，才回退到 Tailscale DERP 加密中继。",
      q5: "目前有哪些已知限制？",
      a5: "当前为 <code>-rc</code> 预发布阶段：macOS 仅支持 <strong>Apple Silicon + macOS 15.0+</strong>；Windows 虚拟麦复用 <code>Steam Streaming Microphone</code>（主机需装 Steam）；文件传输目前仅限 <strong>iOS / Android 连接 Windows 主机</strong>；iOS 通过 TestFlight 与未签名 IPA 分发。",
      q6: "多台设备能同时连接吗？Windows 还需要额外配置虚拟屏吗？",
      a6: "Windows 安装包已内置可选的 <code>SideLanternVDD</code> 动态虚拟显示驱动，无需手动配置第三方虚拟屏；macOS 使用原生 <code>CGVirtualDisplay</code>，支持 HiDPI 与「只看副屏」熄屏自动恢复。多台设备可各自创建独立分辨率的无线副屏（断开自动移除），也可同屏共享主屏或「只看副屏」（提供独立 1P/2P 虚拟手柄），且「只看副屏」与「无线副屏」任意顺序共存。仅「主屏 ↔ 只看副屏」因物理熄屏冲突，后接入的设备会自动引导改用无线副屏。",
      eyebrowSponsor: "赞赏支持",
      sponsorTitle: "觉得好用？欢迎请喝杯咖啡",
      sponsorDesc: "SideLantern 完全开源免费。所有功能对全部用户永久开放。",
      sponsorNote: "说明：赞赏出于完全自愿，不附带付费功能、授权许可或额外服务承诺。",
      sponsorQrLabel: "微信扫一扫 · 赞赏码",
      sponsorQrSub: "自愿支持",
      footerNote: "基于开源项目 Sunshine 与 Moonlight 构建 · GNU GPLv3",
      footerSponsor: "赞赏",
      footerGithub: "GitHub",
      footerReleases: "版本发布",
      footerLicense: "GPLv3"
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
        "Built on Sunshine and Moonlight for desktop, mobile, and TV, with dynamic multi-virtual displays, shared-screen co-op, built-in P2P, and mic forwarding.",
      heroPrimaryFallback: "Download SideLantern",
      heroPrimaryDetected: "Download for {platform}",
      heroSecondary: "All Platforms",
      heroMeta1: "4K · 10-bit HDR10 · AV1",
      heroMeta2: "Built-in Tailscale & EasyTier",
      heroMeta3: "Moonlight-compatible",
      topoHostTitle: "Windows / macOS Host",
      topoHostSub: "HW Encode · Multi-Display & Mic",
      topoBadge: "Encrypted LAN / P2P",
      topoClientTitle: "Cross-Platform Clients",
      topoClientSub: "macOS · Windows · iOS · Android\u00a0/\u00a0TV",
      eyebrowFeatures: "Features",
      featuresTitle: "Everything needed in one package",
      featuresDesc:
        "Extends open-source Sunshine and Moonlight so virtual displays, remote P2P, and voice input work together.",
      f1Title: "Dynamic Virtual Displays",
      f1Desc: "Built-in SideLanternVDD on Windows & native CGVirtualDisplay on macOS, auto-removed on disconnect.",
      f2Title: "Built-in Remote P2P",
      f2Desc: "Optional userspace Tailscale & EasyTier (BYO node) with direct P2P and dual bitrates.",
      f3Title: "Native SDL3 Player",
      f3Desc: "Qt-free C++ player with 10-bit HDR10, AV1/HEVC hardware decode, and live HUD.",
      f4Title: "Mic Forwarding",
      f4Desc: "On-demand Opus voice input over mTLS. Preserves AirPods A2DP stereo when idle.",
      f5Title: "Mobile Modes, Trackpad & TV",
      f5Desc: "Unified Enter Desktop with a per-host 3-mode switcher (Quick Launch follows), gestures & Android TV.",
      f6Title: "Open & Coexistent",
      f6Desc: "Works with standard Moonlight clients. Custom host port coexists with Sunshine.",
      vdBlockEyebrow: "Multi-Device & Display Modes",
      vdBlockTitle: "One host, multiple screens at once",
      vdBlockDesc: "Stream to multiple paired devices simultaneously—each with its own independent Wireless Display, or sharing the Primary or Virtual Only screen for local co-op.",
      vdCapWinTitle: "Windows · SideLanternVDD",
      vdCapWinDesc: "Optional built-in dynamic virtual display driver during install. Creates per-device displays on demand with resolution, refresh-rate, and HDR matching—removed automatically on disconnect with zero third-party driver setup.",
      vdCapMacTitle: "macOS · CGVirtualDisplay",
      vdCapMacDesc: "Native virtual displays with Retina HiDPI scaling for Wireless Display and Virtual Only modes, dimming the built-in MacBook backlight to 0 and auto-restoring brightness on exit, wake, or crash.",
      vdCapMobTitle: "Mobile · Unified 3-Mode Entry",
      vdCapMobDesc: "iOS / iPadOS and Android use a single Enter Desktop entry with a top-right switcher for Wireless Display / Virtual Only / Primary—remembered per host, with Quick Launch apps following the active mode.",
      vdColCombo: "Combination",
      vdColStatus: "Status",
      vdColBehavior: "Concurrent Behavior",
      vdTagMulti: "Independent",
      vdTagCoexist: "Coexist",
      vdTagShare: "Shared",
      vdTagGuided: "Guided",
      vdR1Combo: "Wireless Display + Wireless Display",
      vdR1Desc: "Each device gets its own virtual display matched to its resolution and aspect ratio, with independent mid-stream resolution switching, zero interference, and auto-removal on disconnect.",
      vdR2Combo: "Wireless Display + Primary",
      vdR2Desc: "One device streams an independent virtual display while another device uses or streams the host physical primary screen.",
      vdR3Combo: "Primary + Primary",
      vdR3Desc: "Multiple devices share the host primary screen with a single capture, independent encoders, and separate 1P/2P virtual gamepads for local co-op (e.g., It Takes Two). Additional devices see a 3-choice prompt: Join together / Switch to Wireless Display / Take over.",
      vdR4Combo: "Virtual Only + Virtual Only",
      vdR4Desc: "Keeps the host physical screen dimmed/off while multiple devices share the virtual screen together, with the same 3-choice prompt.",
      vdR5Combo: "Virtual Only + Wireless Display",
      vdR5Desc: "Coexists in any connect/disconnect order. Disconnecting Virtual Only restores the host physical screen without interrupting sibling Wireless Displays.",
      vdR6Combo: "Primary ↔ Virtual Only",
      vdR6Desc: "The sole physical conflict (Virtual Only dims/turns off the host primary screen). The second device is automatically guided to a Wireless Display.",
      eyebrowDownload: "Download",
      downloadTitle: "Download for your platform",
      downloadDesc: "Latest pre-release {version} ({date}) · Open source under GPLv3. One APK covers Android & TV.",
      dlAndroidName: "Android / TV",
      dlNoteWindows: "Host & client, built-in dynamic virtual display",
      recTag: "Detected",
      btnDownload: "Download",
      btnTestflight: "Install via TestFlight",
      matrixColFeature: "Platform Capability Matrix",
      matrixHost: "Streaming Host",
      matrixClient: "Streaming Client",
      matrixTailscale: "Built-in Tailscale / EasyTier",
      matrixVdd: "Virtual Display (Host)",
      matrixMulti: "Multi-Device / Display Modes",
      matrixMic: "Mic Forwarding",
      matrixClipboard: "Text Clipboard Sync",
      matrixFiles: "File Transfer",
      matrixMoonlight: "Moonlight Compatibility",
      mYes: "Yes",
      mVddMac: "CGVirtualDisplay · Multi / Virtual Only / HiDPI",
      mVddWin: "Built-in SideLanternVDD (optional) · Multi / HDR",
      mMultiHost: "Multi-VDD / Shared (1P/2P gamepads)",
      mMultiClient: "3-mode switcher / Shared",
      mMicMac: "Host & Client",
      mMicWin: "Host (needs Steam) & Client",
      mMicClient: "Client",
      mFilesWin: "Server (for mobile)",
      mFilesMobile: "Client (to Windows)",
      mNone: "Not yet",
      mDash: "-",
      dlFooterText: "Binaries are hosted on Cloudflare R2 and mirrored on GitHub Releases with SHA-256 checksums.",
      dlFooterChecksums: "SHA256SUMS.txt",
      dlFooterAllReleases: "All Releases & Changelog",
      eyebrowQuickstart: "Quick Start",
      quickstartTitle: "Connected in three steps",
      s1Title: "Install and launch host",
      s1Desc: "Run the Windows (optional SideLanternVDD) or macOS app, grant permissions, and customize the port if needed.",
      s2Title: "Discover on LAN or P2P",
      s2Desc: "Hosts appear automatically over mDNS on LAN, or remotely via Tailscale / your own EasyTier node.",
      s3Title: "Pair and start streaming",
      s3Desc: "Approve the one-time PIN prompt, tap Enter Desktop, and choose Wireless Display, Virtual Only, or Primary—multiple devices can connect at once.",
      eyebrowFaq: "FAQ",
      faqTitle: "Common questions & limitations",
      q1: "Can I stream over 5G without a public IPv4 address?",
      a1: "Yes. Built-in Tailscale attempts NAT traversal and direct IPv6 without public IPv4. Desktop hosts use a deterministic port in <code>UDP 41642–41649</code> (UPnP or port forwarding improves direct 5G links), or you can use EasyTier with your own node.",
      q2: "Will it conflict with upstream Sunshine or Moonlight?",
      a2: "Standard Moonlight clients connect directly. To run alongside upstream Sunshine on the same machine, set a custom base port (such as <code>48989</code>) in Host Settings.",
      q3: "Does mic forwarding need extra ports or hurt AirPods audio?",
      a3: "No extra ports are needed. <code>Opus 48 kHz</code> voice runs over the existing mTLS tunnel with AEC, activating only while a host app records and releasing immediately so AirPods keep A2DP stereo when idle.",
      q4: "Does my stream pass through a third-party server?",
      a4: "No. LAN and P2P streams stay encrypted end-to-end between your devices; encrypted Tailscale DERP relays are used only when strict firewalls block direct UDP on both sides.",
      q5: "What are the current limitations?",
      a5: "Pre-release (<code>-rc</code>) notes: macOS requires <strong>Apple Silicon + macOS 15.0+</strong>; Windows virtual mic reuses <code>Steam Streaming Microphone</code> (Steam must be installed); file transfer currently works only between <strong>iOS / Android clients and a Windows host</strong>; iOS ships via TestFlight and an unsigned IPA.",
      q6: "Can multiple devices stream at once? Does Windows need manual virtual display setup?",
      a6: "No manual third-party virtual display setup is required. The Windows installer bundles the optional <code>SideLanternVDD</code> dynamic virtual display driver, and macOS uses native <code>CGVirtualDisplay</code> with Retina HiDPI and auto-restoring Virtual Only dimming. Multiple devices can each spin up an independent Wireless Display matched to their resolution (auto-removed on disconnect), share the Primary or Virtual Only screen together (with separate 1P/2P virtual gamepads), or combine Virtual Only with Wireless Displays in any order. Only Primary ↔ Virtual Only conflict physically, and the second device is automatically guided to a Wireless Display.",
      eyebrowSponsor: "Sponsor",
      sponsorTitle: "Support the project",
      sponsorDesc: "SideLantern is free and open source. Every feature remains open to everyone.",
      sponsorNote: "Note: Donations are strictly voluntary and include no paid tiers, licenses, or service obligations.",
      sponsorQrLabel: "WeChat Appreciation Code",
      sponsorQrSub: "Voluntary support",
      footerNote: "Built on open-source Sunshine & Moonlight · GNU GPLv3",
      footerSponsor: "Sponsor",
      footerGithub: "GitHub",
      footerReleases: "Releases",
      footerLicense: "GPLv3"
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
        const badge = currentLang === "zh" ? p.badgeZh : p.badgeEn;
        const req = currentLang === "zh" ? p.requirementZh : p.requirementEn;
        const note = key === "windows" ? t("dlNoteWindows") : currentLang === "zh" ? p.noteZh : p.noteEn;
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
    const yes = `<span class="m-yes"><span class="m-mark">✓</span> ${t("mYes")}</span>`;
    const dash = `<span class="m-no">${t("mDash")}</span>`;
    const none = `<span class="m-no">${t("mNone")}</span>`;
    const rows = [
      [t("matrixHost"), yes, yes, dash, dash],
      [t("matrixClient"), yes, yes, yes, yes],
      [t("matrixTailscale"), yes, yes, yes, yes],
      [
        t("matrixVdd"),
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mVddMac")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mVddWin")}</span>`,
        dash,
        dash
      ],
      [
        t("matrixMulti"),
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMultiHost")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMultiHost")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMultiClient")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMultiClient")}</span>`
      ],
      [
        t("matrixMic"),
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMicMac")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMicWin")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMicClient")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mMicClient")}</span>`
      ],
      [t("matrixClipboard"), yes, yes, yes, yes],
      [
        t("matrixFiles"),
        none,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mFilesWin")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mFilesMobile")}</span>`,
        `<span class="m-yes"><span class="m-mark">✓</span></span> <span class="m-note">${t("mFilesMobile")}</span>`
      ],
      [t("matrixMoonlight"), yes, yes, yes, yes]
    ];
    document.getElementById("matrix-body").innerHTML = rows
      .map((r) => `<tr>${r.map((cell) => `<td>${cell}</td>`).join("")}</tr>`)
      .join("");
  }

  function renderVdMatrix() {
    const body = document.getElementById("vd-matrix-body");
    if (!body) return;
    const badge = (cls, label) => `<span class="vd-status-pill ${cls}">${label}</span>`;
    const rows = [
      [t("vdR1Combo"), badge("vd-status-multi", t("vdTagMulti")), t("vdR1Desc")],
      [t("vdR2Combo"), badge("vd-status-coexist", t("vdTagCoexist")), t("vdR2Desc")],
      [t("vdR3Combo"), badge("vd-status-share", t("vdTagShare")), t("vdR3Desc")],
      [t("vdR4Combo"), badge("vd-status-share", t("vdTagShare")), t("vdR4Desc")],
      [t("vdR5Combo"), badge("vd-status-coexist", t("vdTagCoexist")), t("vdR5Desc")],
      [t("vdR6Combo"), badge("vd-status-guided", t("vdTagGuided")), t("vdR6Desc")]
    ];
    body.innerHTML = rows
      .map(([combo, status, desc]) => `<tr><td>${combo}</td><td>${status}</td><td>${desc}</td></tr>`)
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
    renderVdMatrix();
  }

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
