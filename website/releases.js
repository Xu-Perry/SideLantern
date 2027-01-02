// SideLantern release metadata.
// Hosted installer binaries are served from Cloudflare R2 (https://dl.sidelantern.com/)
// with GitHub Releases preserved for release notes and historical versions.
window.SIDELANTERN_RELEASE = {
  version: "v0.0.6-rc.10",
  releaseDate: "2027-01-02",
  repoUrl: "https://github.com/Xu-Perry/SideLantern",
  releasesUrl: "https://github.com/Xu-Perry/SideLantern/releases/tag/v0.0.6-rc.10",
  allReleasesUrl: "https://github.com/Xu-Perry/SideLantern/releases",
  checksumsUrl: "https://dl.sidelantern.com/v0.0.6-rc.10/SHA256SUMS.txt",
  platforms: {
    macos: {
      id: "macos",
      name: "macOS",
      badgeZh: "Apple Silicon · 已公证",
      badgeEn: "Apple Silicon · Notarized",
      requirementZh: "macOS 15.0+ (arm64)",
      requirementEn: "macOS 15.0+ (arm64)",
      filename: "SideLantern-0.0.6-rc.9-arm64.dmg",
      size: "22 MB",
      url: "https://dl.sidelantern.com/v0.0.6-rc.9/SideLantern-0.0.6-rc.9-arm64.dmg",
      noteZh: "双角色桌面端，含原生虚拟屏",
      noteEn: "Host & client, native virtual display"
    },
    windows: {
      id: "windows",
      name: "Windows",
      badgeZh: "64 位安装包 · x64",
      badgeEn: "64-bit Installer · x64",
      requirementZh: "Windows 10 / 11 (x64)",
      requirementEn: "Windows 10 / 11 (x64)",
      filename: "SideLantern-0.0.6-rc.9-win-x64-setup.exe",
      size: "34 MB",
      url: "https://dl.sidelantern.com/v0.0.6-rc.9/SideLantern-0.0.6-rc.9-win-x64-setup.exe",
      noteZh: "双角色桌面端，含 MttVDD 虚拟屏",
      noteEn: "Host & client, MttVDD virtual display"
    },
    linux: {
      id: "linux",
      name: "Steam Deck / Linux",
      badgeZh: "x86_64 · 免安装便携包",
      badgeEn: "x86_64 · Portable AppImage",
      requirementZh: "SteamOS 3.5+ / 主流 x86_64 Linux",
      requirementEn: "SteamOS 3.5+ / Linux x86_64",
      filename: "SideLantern-0.0.6-rc.9-linux-x86_64-AppImage.zip",
      size: "74 MB",
      url: "https://dl.sidelantern.com/v0.0.6-rc.9/SideLantern-0.0.6-rc.9-linux-x86_64-AppImage.zip",
      noteZh: "掌机与桌面客户端，含大屏手柄模式",
      noteEn: "Client with Big-Picture gamepad mode"
    },
    ios: {
      id: "ios",
      name: "iOS / iPadOS",
      badgeZh: "TestFlight 公开测试",
      badgeEn: "TestFlight Public Beta",
      requirementZh: "iOS / iPadOS 15.0+",
      requirementEn: "iOS / iPadOS 15.0+",
      filename: "TestFlight · 0.0.6 (20)",
      size: "16 MB",
      url: "https://testflight.apple.com/join/xTmRE2n1",
      secondaryUrl: "https://dl.sidelantern.com/v0.0.6-rc.9/SideLantern-0.0.6-rc.9-ios-unsigned.ipa",
      secondaryLabelZh: "未签名 IPA (16.3 MB)",
      secondaryLabelEn: "Unsigned IPA (16.3 MB)",
      noteZh: "移动客户端，含触控板与远程 P2P",
      noteEn: "Client with trackpad gestures & P2P"
    },
    android: {
      id: "android",
      name: "Android",
      badgeZh: "官方签名 APK",
      badgeEn: "Signed APK",
      requirementZh: "Android 5.0+",
      requirementEn: "Android 5.0+",
      filename: "SideLantern-0.0.6-rc.10-android.apk",
      size: "51 MB",
      url: "https://dl.sidelantern.com/v0.0.6-rc.10/SideLantern-0.0.6-rc.10-android.apk",
      noteZh: "手机、平板与 Android TV 客户端",
      noteEn: "One APK for phone, tablet & TV"
    }
  }
};
