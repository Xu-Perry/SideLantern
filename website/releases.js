// SideLantern release metadata.
// Hosted installer binaries are served from Cloudflare R2 (https://dl.sidelantern.com/)
// with GitHub Releases preserved for release notes and historical versions.
window.SIDELANTERN_RELEASE = {
  version: "v0.0.5-rc.4",
  releaseDate: "2026-12-22",
  repoUrl: "https://github.com/Xu-Perry/SideLantern",
  releasesUrl: "https://github.com/Xu-Perry/SideLantern/releases/tag/v0.0.5-rc.4",
  allReleasesUrl: "https://github.com/Xu-Perry/SideLantern/releases",
  checksumsUrl: "https://dl.sidelantern.com/v0.0.5-rc.4/SHA256SUMS.txt",
  platforms: {
    macos: {
      id: "macos",
      name: "macOS",
      badgeZh: "Apple Silicon · 已公证",
      badgeEn: "Apple Silicon · Notarized",
      requirementZh: "macOS 15.0+ (arm64)",
      requirementEn: "macOS 15.0+ (arm64)",
      filename: "SideLantern-0.0.5-rc.4-arm64.dmg",
      size: "189 MB",
      url: "https://dl.sidelantern.com/v0.0.5-rc.4/SideLantern-0.0.5-rc.4-arm64.dmg",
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
      filename: "SideLantern-0.0.5-rc.4-win-x64-setup.exe",
      size: "197 MB",
      url: "https://dl.sidelantern.com/v0.0.5-rc.4/SideLantern-0.0.5-rc.4-win-x64-setup.exe",
      noteZh: "双角色桌面端，含 MttVDD 虚拟屏",
      noteEn: "Host & client, MttVDD virtual display"
    },
    ios: {
      id: "ios",
      name: "iOS / iPadOS",
      badgeZh: "TestFlight 公开测试",
      badgeEn: "TestFlight Public Beta",
      requirementZh: "iOS / iPadOS 15.0+",
      requirementEn: "iOS / iPadOS 15.0+",
      filename: "TestFlight · 0.0.5 (4)",
      size: "TestFlight",
      url: "https://testflight.apple.com/join/xTmRE2n1",
      secondaryUrl: "https://dl.sidelantern.com/v0.0.5-rc.4/SideLantern-0.0.5-rc.4-ios-unsigned.ipa",
      secondaryLabelZh: "未签名 IPA (16.9 MB)",
      secondaryLabelEn: "Unsigned IPA (16.9 MB)",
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
      filename: "SideLantern-0.0.5-rc.4-android.apk",
      size: "50.9 MB",
      url: "https://dl.sidelantern.com/v0.0.5-rc.4/SideLantern-0.0.5-rc.4-android.apk",
      noteZh: "手机、平板与 Android TV 客户端",
      noteEn: "One APK for phone, tablet & TV"
    }
  }
};
