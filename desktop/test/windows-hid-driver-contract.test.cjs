'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const desktopDir = path.resolve(__dirname, '..');
const repoRoot = path.resolve(desktopDir, '..');

function readText(relPath) {
  return fs.readFileSync(path.join(repoRoot, relPath), 'utf8').replace(/\r\n/g, '\n');
}

function createElement() {
  return {
    children: [],
    handlers: new Map(),
    attributes: new Map(),
    dataset: {},
    value: '',
    hidden: false,
    checked: false,
    disabled: false,
    className: '',
    textContent: '',
    addEventListener(name, callback) { this.handlers.set(name, callback); },
    removeAttribute(name) { this.attributes.delete(name); },
    setAttribute(name, value) { this.attributes.set(name, value); },
    append(...children) { this.children.push(...children); },
    replaceChildren(...children) { this.children = children; },
    showModal() { this.open = true; },
    close() { this.open = false; this.handlers.get('close')?.(); },
    focus() {},
    reset() {}
  };
}

function mountRenderer(initialState, bridgeOverrides = {}) {
  const markup = readText('desktop/renderer/index.html');
  const elements = new Map();
  const element = (id) => {
    if (!elements.has(id)) elements.set(id, createElement());
    return elements.get(id);
  };
  element('stream-form').elements = Object.fromEntries(
    ['encoder', 'encodingQualityPreset', 'maxBitrateMbps', 'hevc', 'av1', 'audio', 'adaptiveStreaming', 'clipboardSync', 'micForwarding']
      .map((name) => [name, createElement()])
  );
  element('client-settings-form').elements = {
    resolution: element('client-resolution'),
    customWidth: element('client-resolution-width'),
    customHeight: element('client-resolution-height'),
    fps: element('client-fps'),
    bitrateMbps: element('client-bitrate'),
    remoteBitrateMbps: element('client-remote-bitrate'),
    codec: element('client-codec'),
    hdr: element('client-hdr'),
    displayMode: element('client-display-mode'),
    captureSystemKeys: element('client-capture-keys'),
    clipboardSync: element('client-clipboard-sync'),
    micMode: element('client-mic-mode'),
    showStatsOverlay: element('client-stats-overlay'),
    mouseMode: element('client-mouse-mode'),
    windowMode: element('client-window-mode'),
    hostAudio: element('client-host-audio')
  };
  let onStateCallback;
  const bridge = {
    async getState() { return initialState; },
    onState(cb) { onStateCallback = cb; return () => {}; },
    ...bridgeOverrides
  };
  const pages = ['devices', 'host', 'client-settings'];
  const nav = pages.map((page) => ({ ...createElement(), dataset: { page } }));
  const sections = pages.map((panel) => ({ ...createElement(), dataset: { panel }, hidden: panel !== 'devices' }));
  const hostTabs = ['overview', 'apps', 'display', 'settings'];
  const hostTabButtons = hostTabs.map((hostTab) => ({ ...createElement(), dataset: { hostTab } }));
  const hostSubPanels = hostTabs.map((hostPanel) => ({ ...createElement(), dataset: { hostPanel }, hidden: hostPanel !== 'overview' }));
  const document = {
    documentElement: createElement(),
    getElementById: (id) => (markup.includes(`id="${id}"`) ? element(id) : null),
    createElement,
    querySelectorAll(selector) {
      if (selector === '[data-page]') return nav;
      if (selector === '[data-panel]') return sections;
      if (selector === '[data-host-tab]') return hostTabButtons;
      if (selector === '[data-host-panel]') return hostSubPanels;
      return [];
    }
  };
  const win = {
    sideLantern: bridge,
    addEventListener() {},
    screen: { width: 1920, height: 1080 },
    devicePixelRatio: 1
  };
  const ctx = vm.createContext({ document, window: win });
  vm.runInContext(readText('desktop/renderer/i18n.js'), ctx);
  vm.runInContext(readText('desktop/renderer/app.js'), ctx);
  return {
    element,
    publish: (nextState) => onStateCallback(nextState)
  };
}

function flushMicrotasks() {
  return new Promise((resolve) => setImmediate(resolve));
}

test('InstallVirtualHid.cs obeys strict C# 5.0 syntax and enforces cert, manifest, and shared-cert safety', () => {
  const hidCs = readText('desktop/installer/InstallVirtualHid.cs');
  const setupCs = readText('desktop/installer/SetupSupport.cs');
  const nsi = readText('desktop/installer/SideLantern.nsi');
  const buildPs1 = readText('desktop/installer/build.ps1');

  // Strict C# 5.0 checks matching .NET Framework 4.x csc.exe.
  const hits = [];
  for (let i = 0; i < hidCs.length; i++) {
    const ch = hidCs[i];
    const next = hidCs[i + 1];
    if (ch === '/' && next === '/') {
      while (i < hidCs.length && hidCs[i] !== '\n') i++;
      continue;
    }
    if (ch === '/' && next === '*') {
      i += 2;
      while (i < hidCs.length && !(hidCs[i] === '*' && hidCs[i + 1] === '/')) i++;
      i++;
      continue;
    }
    if (ch === '$' && (next === '"' || (next === '@' && hidCs[i + 2] === '"') || (next === '$' && hidCs[i + 2] === '"'))) {
      hits.push(hidCs.slice(i, i + 20));
      continue;
    }
    if (ch === '@' && next === '"') {
      i += 2;
      while (i < hidCs.length) {
        if (hidCs[i] === '"') {
          if (hidCs[i + 1] === '"') { i += 2; continue; }
          break;
        }
        i++;
      }
      continue;
    }
    if (ch === '"') {
      i++;
      while (i < hidCs.length) {
        if (hidCs[i] === '\\') { i += 2; continue; }
        if (hidCs[i] === '"') break;
        i++;
      }
      continue;
    }
    if (ch === '\'') {
      i++;
      while (i < hidCs.length) {
        if (hidCs[i] === '\\') { i += 2; continue; }
        if (hidCs[i] === '\'') break;
        i++;
      }
    }
  }
  const withoutStrings = hidCs
    .replace(/\/\*[\s\S]*?\*\//g, '')
    .replace(/\/\/[^\n]*/g, '')
    .replace(/@"(?:""|[^"])*"/g, '""')
    .replace(/"(?:\\.|[^"\\])*"/g, '""')
    .replace(/'(?:\\.|[^'\\])'/g, "''");
  assert.deepEqual(hits, [], 'InstallVirtualHid.cs must not use C# 6 string interpolation');
  assert.doesNotMatch(withoutStrings, /\?\./, 'InstallVirtualHid.cs must not use C# 6 null-conditional operator');
  assert.doesNotMatch(withoutStrings, /\?\[/, 'InstallVirtualHid.cs must not use C# 6 null-conditional indexing');
  assert.doesNotMatch(withoutStrings, /\bnameof\s*\(/, 'InstallVirtualHid.cs must not use C# 6 nameof');
  assert.doesNotMatch(withoutStrings, /\bout\s+var\b/, 'InstallVirtualHid.cs must not use C# 7 inline out var');
  assert.doesNotMatch(withoutStrings, /\busing\s+var\b/, 'InstallVirtualHid.cs must not use C# 8 using var');

  assert.match(hidCs, /SideLanternHardwareId\s*=\s*@"Root\\SideLantern\\HID"/);
  assert.match(hidCs, /SideLanternSlotHardwareId\s*=\s*@"SWD\\SideLantern\\HID_Slot"/);
  assert.match(hidCs, /SideLanternDualSenseSlotHardwareId\s*=\s*@"SWD\\SideLantern\\HID_DualSense"/);
  assert.match(hidCs, /CodeSigningEkuOid\s*=\s*"1\.3\.6\.1\.5\.5\.7\.3\.3"/);
  assert.match(hidCs, /ServerAuthEkuOid\s*=\s*"1\.3\.6\.1\.5\.5\.7\.3\.1"/);
  assert.match(hidCs, /basicConstraints\.CertificateAuthority/);
  assert.match(hidCs, /ImportCertIntoStore\(StoreName\.Root,\s*cert\)/);
  assert.match(hidCs, /ImportCertIntoStore\(StoreName\.TrustedPublisher,\s*cert\)/);
  assert.match(hidCs, /ReadVddManagedCertThumbprints\(\)/);
  assert.match(hidCs, /CleanupStaleOemInfs\(installedInf\)/);
  assert.match(hidCs, /RemoveDevicesMatchingHardwareIds\(SlotHardwareIds,/);
  assert.match(hidCs, /RemoveDevicesMatchingHardwareIds\(ControlHardwareIds/);
  assert.match(hidCs, /IsInstalledDllMatching\(expectedDllSha\)/);
  assert.match(hidCs, /HasStaleWudfHostOlderThanInstalledDll\(\)/);
  assert.match(hidCs, /IsExclusiveSideLanternHidWudfHost\(/);
  assert.match(hidCs, /RecycleStaleWudfHostProcesses\(\)/);
  assert.match(hidCs, /Path\.Combine\(sysDir,\s*"drivers",\s*"UMDF",\s*DllFileName\)/);
  assert.match(hidCs, /needsCleanReimport\s*&&\s*hadExistingInstall/);
  const installBody = hidCs.slice(hidCs.indexOf('internal static int Install(string package)'), hidCs.indexOf('internal static int Uninstall()'));
  const removeCtrlIdx = installBody.indexOf('RemoveDevicesMatchingHardwareIds(ControlHardwareIds');
  const recycleIdx = installBody.indexOf('RecycleStaleWudfHostProcesses()');
  const purgeIdx = installBody.indexOf('UninstallOemInfPackages(existingOemInfs');
  const updateIdx = installBody.indexOf('UpdateDriverForPlugAndPlayDevicesW(');
  assert.ok(removeCtrlIdx > 0 && recycleIdx > removeCtrlIdx && purgeIdx > recycleIdx && updateIdx > purgeIdx,
    'Install must remove devices, recycle stale SideLanternHID-only WUDFHost, and purge stale OEM INFs before UpdateDriverForPlugAndPlayDevicesW');
  assert.match(hidCs, /return rebootRequired \? 3010 : 0;/);

  assert.match(setupCs, /case "start-service": StartServiceAfterInstall\(\); return 0;/);
  assert.match(setupCs, /case "hid-status": return InstallVirtualHid\.Status\(\);/);
  assert.match(setupCs, /case "hid-install": return InstallHid\(\);/);
  assert.match(setupCs, /case "hid-uninstall": return UninstallHid\(\);/);

  assert.match(nsi, /!ifdef HID_PACKAGE/);
  assert.match(nsi, /Section "Virtual gamepad driver \(SideLanternHID\)" HidComponent\n  SectionIn RO/);
  assert.match(nsi, /SetupSupport\.exe" hid-install/);
  assert.match(nsi, /SetupSupport\.exe" hid-uninstall/);
  const vddInstallIdx = nsi.indexOf('SetupSupport.exe" vdd-install');
  const hidInstallIdx = nsi.indexOf('SetupSupport.exe" hid-install');
  const startServiceIdx = nsi.indexOf('SetupSupport.exe" start-service');
  assert.ok(vddInstallIdx > 0 && hidInstallIdx > vddInstallIdx && startServiceIdx > hidInstallIdx,
    'NSIS must start SideLanternService only after SideLanternVDD and SideLanternHID driver sections finish');
  assert.match(nsi, /RMDir "\$INSTDIR\\resources\\hid-driver"/);
  assert.match(nsi, /Section "ViGEmBus virtual gamepad support" ViGemComponent/);
  const vigemSection = nsi.slice(nsi.indexOf('Section "ViGEmBus virtual gamepad support" ViGemComponent'), nsi.indexOf('!ifdef VDD_PACKAGE'));
  assert.doesNotMatch(vigemSection, /\bSectionIn\s+RO\b/, 'ViGemComponent must remain optional');

  assert.match(buildPs1, /\[string\] \$VirtualHidArchive,/);
  assert.match(buildPs1, /\[string\] \$VirtualHidSha256,/);
  assert.match(buildPs1, /\[string\] \$VirtualHidDirectory,/);
  assert.match(buildPs1, /\[switch\] \$AllowEphemeralHidCert,/);
  assert.match(buildPs1, /function Assert-SideLanternHidPackage/);
  assert.match(buildPs1, /InstallVirtualHid\.cs/);
  assert.match(buildPs1, /\/DHID_PACKAGE=\$hidDriverPackage/);
});

test('CI workflows wire build_hid, Gate 0 VHF checks, and windows_cpp filtering', () => {
  const installerWf = readText('.github/workflows/build-windows-installer.yml');
  const ciWf = readText('.github/workflows/ci.yml');

  assert.match(installerWf, /\bhid_release_tag:/);
  assert.match(installerWf, /\bhid_archive_sha256:/);
  assert.match(installerWf, /\n  build_hid:\n/);
  assert.match(installerWf, /runs-on:\s*windows-2022/);
  assert.match(installerWf, /vhf\.h/);
  assert.match(installerWf, /VhfUm\.lib/);
  assert.match(installerWf, /sidelantern-hid-x64-installer/);
  assert.match(installerWf, /needs:\s*\[build_vdd,\s*build_hid\]/);
  assert.match(installerWf, /VirtualHidArchive\s*=\s*\$hidZips\[0\]\.FullName/);
  assert.match(ciWf, /drivers\/windows-hid\/\*/);
  assert.match(ciWf, /desktop\\installer\\InstallVirtualHid\.cs/);
});

test('SideLanternHID driver package enforces INF, SDDL, IOCTL, clean-room, and inbox VHF contracts', () => {
  const inf = readText('drivers/windows-hid/src/SideLanternHID.inf');
  const ioctl = readText('drivers/windows-hid/include/sidelantern_hid_ioctl.h');
  const buildDriver = readText('drivers/windows-hid/scripts/build-driver.ps1');
  const pkgs = readText('drivers/windows-hid/packages.config');
  const vddPkgs = readText('drivers/windows-vdd/packages.config');
  const notice = readText('drivers/windows-hid/NOTICE.txt');
  const license = readText('drivers/windows-hid/LICENSE.txt');
  const vcxproj = readText('drivers/windows-hid/src/SideLanternHID.vcxproj');

  // Exact WDK NuGet parity with SideLanternVDD.
  assert.equal(pkgs, vddPkgs, 'SideLanternHID packages.config must match SideLanternVDD WDK NuGet versions');

  // INF class, lockdown, dual HWIDs, and UMDF 2 + VHF policies.
  assert.match(inf, /^PnpLockdown=1$/m);
  assert.match(inf, /^Class=HIDClass$/m);
  assert.match(inf, /^ClassGUID=\{745a17a0-74d3-11d0-b6fe-00a0c90f57da\}$/m);
  assert.match(inf, /^CatalogFile=sidelanternhid\.cat$/m);
  assert.match(inf, /SideLanternHID_Ctrl_Install,\s*Root\\SideLantern\\HID/);
  assert.match(inf, /SideLanternHID_Slot_Install,\s*SWD\\SideLantern\\HID_Slot/);
  assert.match(inf, /SideLanternHID_DualSense_Install,\s*SWD\\SideLantern\\HID_DualSense/);
  assert.match(inf, /UmdfKernelModeClientPolicy=AllowKernelModeClients/);
  assert.match(inf, /UmdfFileObjectPolicy=AllowNullAndUnknownFileObjects/);
  assert.match(inf, /"DeviceGroupId",\s*%REG_SZ%,\s*"SideLanternHIDGroup"/);
  assert.match(inf, /"DeviceCharacteristics",\s*%REG_DWORD%,\s*0x00000100/);

  // Strict SDDL on all three nodes: SYSTEM + Administrators only (never AU or WD).
  const sddlMatches = inf.match(/"Security",,\s*"[^"]+"/g) || [];
  assert.equal(sddlMatches.length, 3, 'Control, VHF slot, and DualSense mshidumdf nodes must all define explicit Security SDDL');
  for (const entry of sddlMatches) {
    assert.match(entry, /"D:P\(A;;GA;;;SY\)\(A;;GA;;;BA\)"/);
  }
  assert.doesNotMatch(inf, /;;;AU|;;;WD/);

  // LowerFilters = vhf MUST appear only on the VHF slot node; DualSense node uses mshidumdf + WUDFRd LowerFilter.
  const ctrlSection = inf.slice(inf.indexOf('[SideLanternHID_Ctrl_HardwareDeviceSettings]'), inf.indexOf('[SideLanternHID_Ctrl_Install.NT.Services]'));
  const slotSection = inf.slice(inf.indexOf('[SideLanternHID_Slot_HardwareDeviceSettings]'), inf.indexOf('[SideLanternHID_Slot_Install.NT.Services]'));
  const dsSection = inf.slice(inf.indexOf('[SideLanternHID_DualSense_HardwareDeviceSettings]'), inf.indexOf('[SideLanternHID_DualSense_Install.NT.Services]'));
  const dsServices = inf.slice(inf.indexOf('[SideLanternHID_DualSense_Install.NT.Services]'), inf.indexOf('[SideLanternHID_DualSense_Install.NT.Wdf]'));
  assert.doesNotMatch(ctrlSection, /LowerFilters/i);
  assert.match(slotSection, /"LowerFilters",\s*%REG_MULTI_SZ_APPEND%,\s*"vhf"/);
  assert.match(slotSection, /"VhfMode",\s*%REG_DWORD%,\s*0x00000001/);
  assert.match(dsSection, /"LowerFilters",\s*%REG_MULTI_SZ_APPEND%,\s*"WUDFRd"/);
  assert.doesNotMatch(dsSection, /\bvhf\b/i);
  assert.match(dsServices, /AddService=mshidumdf,0x00000002,mshidumdf_ServiceInstall/);
  assert.match(dsServices, /ServiceBinary=%12%\\mshidumdf\.sys/);
  const ctrlWdfSection = inf.slice(inf.indexOf('[SideLanternHID_Ctrl_Install.NT.Wdf]'), inf.indexOf('[SideLanternHID_Slot_Install.NT]'));
  assert.match(ctrlWdfSection, /^UmdfHostProcessSharing=ProcessSharingDisabled$/m);
  const slotWdfSection = inf.slice(inf.indexOf('[SideLanternHID_Slot_Install.NT.Wdf]'), inf.indexOf('[SideLanternHID_DualSense_Install.NT]'));
  assert.match(slotWdfSection, /^UmdfHostProcessSharing=ProcessSharingDisabled$/m);
  assert.match(slotWdfSection, /^UmdfMethodNeitherAction=Copy$/m);
  assert.match(slotWdfSection, /^UmdfFsContextUsePolicy=CanUseFsContext2$/m);
  const dsWdfSection = inf.slice(inf.indexOf('[SideLanternHID_DualSense_Install.NT.Wdf]'), inf.indexOf('[SideLanternHID_WdfInstall]'));
  assert.match(dsWdfSection, /^UmdfHostProcessSharing=ProcessSharingDisabled$/m);
  assert.match(dsWdfSection, /^UmdfMethodNeitherAction=Copy$/m);
  assert.match(dsWdfSection, /^UmdfFsContextUsePolicy=CanUseFsContext2$/m);
  assert.match(inf, /SideLanternHID\.dll,,,0x00004000/);

  const dsMiniCpp = readText('drivers/windows-hid/src/DualSenseMiniDevice.cpp');
  assert.match(dsMiniCpp, /IOCTL_HID_GET_STRING/);
  assert.match(dsMiniCpp, /L"Sony Interactive Entertainment"/);
  assert.match(dsMiniCpp, /L"DualSense Wireless Controller"/);
  assert.match(dsMiniCpp, /IOCTL_UMDF_HID_GET_FEATURE/);
  assert.match(dsMiniCpp, /IOCTL_HID_WRITE_REPORT/);
  assert.match(vcxproj, /DualSenseMiniDevice\.cpp/);

  const descriptors = readText('drivers/windows-hid/src/HidDescriptors.h');
  assert.match(descriptors, /L"VHF\\\\VID_045E&PID_0B13&IG_00\\0"/);
  const xboxDesc = descriptors.slice(descriptors.indexOf('kXboxOneReportDescriptor[]'), descriptors.indexOf('kDs4ReportDescriptor[]'));
  assert.match(xboxDesc, /static_assert\(sizeof\(kXboxOneReportDescriptor\)\s*==\s*306/);
  assert.match(xboxDesc, /0x09,\s*0x33,.*Usage \(Rx\)/);
  assert.match(xboxDesc, /0x09,\s*0x34,.*Usage \(Ry\)/);
  assert.match(xboxDesc, /0x09,\s*0x32,.*Usage \(Z\)/);
  assert.match(xboxDesc, /0x09,\s*0x35,.*Usage \(Rz\)/);
  assert.match(xboxDesc, /0x85,\s*0x02,/);
  assert.match(xboxDesc, /0x09,\s*0x85,/);
  assert.match(xboxDesc, /0x09,\s*0x70,/);
  assert.match(xboxDesc, /0x85,\s*0x04,/);
  assert.match(xboxDesc, /0xC0\s*\/\/ End Collection\s*\n\s*\};/);

  // IOCTL header matches control path, slot HWID, protocol version, and limits.
  assert.match(ioctl, /SLHID_IOCTL_GET_CAPABILITIES\s+CTL_CODE\(FILE_DEVICE_UNKNOWN,\s*0x800,\s*METHOD_BUFFERED,\s*FILE_ANY_ACCESS\)/);
  assert.match(ioctl, /SLHID_IOCTL_GET_PROTOCOL_VERSION\s+CTL_CODE\(FILE_DEVICE_UNKNOWN,\s*0x8FF,\s*METHOD_BUFFERED,\s*FILE_ANY_ACCESS\)/);
  assert.match(ioctl, /SLHID_CTRL_HARDWARE_ID_W\[\]\s*=\s*L"Root\\\\SideLantern\\\\HID"/);
  assert.match(ioctl, /SLHID_SLOT_HARDWARE_ID_W\[\]\s*=\s*L"SWD\\\\SideLantern\\\\HID_Slot"/);
  assert.match(ioctl, /SLHID_CTRL_SYMLINK_W\[\]\s*=\s*L"\\\\DosDevices\\\\Global\\\\SideLanternHID"/);
  assert.match(ioctl, /SLHID_CTRL_DEVICE_PATH_W\[\]\s*=\s*L"\\\\\\\\\.\\\\SideLanternHID"/);
  assert.match(ioctl, /SLHID_CURRENT_PROTOCOL_VERSION\s*=\s*\{1,\s*0,\s*0,\s*0\}/);

  const ctrlCpp = readText('drivers/windows-hid/src/ControlDevice.cpp');
  const ifaceIdx = ctrlCpp.indexOf('WdfDeviceCreateDeviceInterface');
  const linkIdx = ctrlCpp.indexOf('WdfDeviceCreateSymbolicLink');
  assert.ok(ifaceIdx > 0 && linkIdx > ifaceIdx, 'ControlDevice must register SLHID_CTRL_INTERFACE_GUID before best-effort Global symlink');

  const clientCpp = readText('src/platform/windows/sidelantern_hid_client.cpp');
  assert.match(clientCpp, /find_device_interface\(SLHID::SLHID_CTRL_INTERFACE_GUID\)/);

  // Build script enforces Gate 0, forbids bundling inbox VHF binaries, and emits matching manifest.json.
  assert.match(buildDriver, /Find-WdkArtifact\s+-FileName\s+'vhf\.h'/);
  assert.match(buildDriver, /Find-WdkArtifact\s+-FileName\s+'VhfUm\.lib'/);
  assert.match(buildDriver, /foreach\s*\(\$forbidden\s+in\s+@\('VhfUm\.dll',\s*'vhf\.sys'\)\)/);
  assert.match(buildDriver, /-u\s+'2\.25\.0'/);
  assert.match(buildDriver, /\$env:GITHUB_RUN_NUMBER/);
  assert.match(buildDriver, /1 \+ \(\$runNum % 65534\)/);
  assert.match(buildDriver, /"\$Version\.\$buildNum"/);
  assert.match(buildDriver, /name\s*=\s*'SideLanternHID'/);
  assert.match(buildDriver, /hardwareId\s*=\s*'Root\\SideLantern\\HID'/);
  assert.match(buildDriver, /slotHardwareId\s*=\s*'SWD\\SideLantern\\HID_Slot'/);
  assert.match(buildDriver, /SideLanternHID-x64\.zip/);
  assert.match(buildDriver, /SHA256SUMS-sidelantern-hid\.txt/);
  assert.match(vcxproj, /VhfUm\.lib/);

  // Clean-room GPL-3.0-or-later notice.
  assert.match(license, /GNU GENERAL PUBLIC LICENSE/);
  assert.match(license, /Version 3/);
  assert.match(notice, /GPL-3\.0-or-later/);
  assert.match(notice, /100% clean-room/i);
  assert.match(notice, /NOT redistributed/i);
});

test('Windows service mode wires gamepadDriver across ServicePolicy, DataMigration, and commands.rs', () => {
  const serviceCs = readText('desktop/native/service/SideLanternService.cs');
  const migrationCs = readText('desktop/native/DataMigration.cs');
  const selfTestCs = readText('desktop/native/service/SelfTest.cs');
  const commandsRs = readText('desktop/src-tauri/src/commands.rs');

  assert.match(serviceCs, /internal string GamepadDriver = "vigembus";/);
  assert.match(serviceCs, /dict\["gamepadDriver"\] = DataMigration\.NormalizeGamepadDriver\(GamepadDriver\);/);
  assert.match(serviceCs, /string confPath = Path\.Combine\(HostConfigDirectory, "sunshine\.conf"\);/);
  assert.match(serviceCs, /LoadGamepadDriverFromSunshineConf\(confPath\)/);
  assert.match(serviceCs, /if \(p\.ContainsKey\("gamepadDriver"\)\)/);
  assert.match(serviceCs, /Invalid gamepadDriver\./);
  assert.match(migrationCs, /ReadGamepadDriverFromSunshineConf/);
  assert.match(migrationCs, /string gamepadDriver\)/);
  assert.match(migrationCs, /ReadGamepadFromSunshineConf/);
  assert.match(migrationCs, /TryParseGamepadMode/);
  assert.match(migrationCs, /string gamepadDriver, string gamepad\)/);
  assert.match(serviceCs, /internal string Gamepad = "auto";/);
  assert.match(serviceCs, /dict\["gamepad"\] = DataMigration\.NormalizeGamepadMode\(Gamepad\);/);
  assert.match(serviceCs, /LoadGamepadFromSunshineConf\(confPath\)/);
  assert.match(serviceCs, /if \(p\.ContainsKey\("gamepad"\)\)/);
  assert.match(serviceCs, /Invalid gamepad\./);
  assert.match(serviceCs, /SimpleJson\.HasBool\(p, "deferRestart", out deferRestart\);/);

  // Strict C# 5.0 syntax check for DataMigration.cs and SelfTest.cs.
  for (const [label, src] of [['DataMigration.cs', migrationCs], ['SelfTest.cs', selfTestCs]]) {
    assert.doesNotMatch(src, /\$\"/, `${label} must avoid C# 6 string interpolation`);
    assert.doesNotMatch(src, /\?\./, `${label} must avoid C# 6 null-conditional operator`);
    assert.doesNotMatch(src, /\bnameof\s*\(/, `${label} must avoid C# 6 nameof`);
    assert.doesNotMatch(src, /\bout\s+var\b/, `${label} must avoid C# 7 out var`);
  }

  // RuntimeState::new uses host/config/sunshine.conf and AppGamepadDriverHooks pushes host.set_policy.
  assert.doesNotMatch(commandsRs, /data_dir\.join\("host"\)\.join\("sunshine\.conf"\)/);
  assert.match(commandsRs, /data_dir\.join\("host"\)\.join\("config"\)\.join\("sunshine\.conf"\)/);
  assert.match(commandsRs, /\.set_policy\(json!\(\{\s*"gamepadDriver":\s*driver\s*\}\)\)/);
  assert.match(commandsRs, /policy\.get\("gamepadDriver"\)/);
  assert.match(commandsRs, /"gamepad":\s*mode,\s*"deferRestart":\s*defer_restart/);
  assert.match(commandsRs, /policy\.get\("gamepad"\)/);
});

test('gamepad driver card stays hidden on macOS/Linux and reflects Windows driver states', async () => {
  const indexHtml = readText('desktop/renderer/index.html');
  assert.match(indexHtml, /id="host-gamepad-driver-card"[^>]*hidden/);
  assert.match(indexHtml, /id="gamepad-driver-nextgen"/);
  assert.match(indexHtml, /id="gamepad-driver-badge"/);
  assert.match(indexHtml, /id="gamepad-driver-feedback"/);

  const baseState = {
    phase: 'stopped',
    settings: {
      encoder: 'auto',
      encodingQualityPreset: 'auto',
      maxBitrateMbps: 0,
      hevc: 'auto',
      av1: 'auto',
      audio: true,
      adaptiveStreaming: true,
      clipboardSync: true,
      micForwarding: true
    },
    preferences: { theme: 'system', language: 'en', pairingPopupEnabled: true },
    devices: [],
    pairings: [],
    remoteDevices: [],
    display: { supported: false },
    virtualMic: { supported: false },
    remoteAccess: { available: false, enabled: false, phase: 'stopped', peers: [] },
    easytier: { available: false, enabled: false, phase: 'stopped', peers: [] },
    player: { available: false, phase: 'idle' }
  };

  const mac = mountRenderer({
    ...baseState,
    platform: 'darwin',
    gamepadDriver: { supported: false, installed: false, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false }
  });
  await flushMicrotasks();
  assert.equal(mac.element('host-gamepad-driver-card').hidden, true);

  const linux = mountRenderer({
    ...baseState,
    platform: 'linux',
    gamepadDriver: { supported: false, installed: false, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false }
  });
  await flushMicrotasks();
  assert.equal(linux.element('host-gamepad-driver-card').hidden, true);

  const win = mountRenderer({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: false, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false }
  });
  await flushMicrotasks();
  assert.equal(win.element('host-gamepad-driver-card').hidden, false);
  assert.equal(win.element('gamepad-driver-nextgen').checked, false);
  assert.equal(win.element('gamepad-driver-nextgen').disabled, true);
  assert.equal(win.element('gamepad-driver-badge').textContent, 'Not Installed');

  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false }
  });
  assert.equal(win.element('gamepad-driver-nextgen').checked, false);
  assert.equal(win.element('gamepad-driver-nextgen').disabled, false);
  assert.equal(win.element('gamepad-driver-badge').textContent, 'Installed');

  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false }
  });
  assert.equal(win.element('gamepad-driver-nextgen').checked, true);
  assert.equal(win.element('gamepad-driver-badge').textContent, 'Active');

  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: false, needsReboot: false, activeDriver: 'vigembus', fallbackActive: true }
  });
  assert.equal(win.element('gamepad-driver-nextgen').checked, false);
  assert.equal(win.element('gamepad-driver-nextgen').disabled, true);
  assert.equal(win.element('gamepad-driver-badge').textContent, 'Unavailable (using ViGEmBus)');
  assert.equal(win.element('gamepad-driver-badge').className, 'badge warn');
});

test('gamepad driver toggle handles success and reverts checkbox on backend error', async () => {
  const calls = [];
  let shouldFail = false;
  const winState = {
    phase: 'running',
    platform: 'win32',
    settings: {
      encoder: 'auto',
      encodingQualityPreset: 'auto',
      maxBitrateMbps: 0,
      hevc: 'auto',
      av1: 'auto',
      audio: true,
      adaptiveStreaming: true,
      clipboardSync: true,
      micForwarding: true
    },
    preferences: { theme: 'system', language: 'en', pairingPopupEnabled: true },
    devices: [],
    pairings: [],
    remoteDevices: [],
    display: { supported: false },
    virtualMic: { supported: false },
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false },
    remoteAccess: { available: false, enabled: false, phase: 'stopped', peers: [] },
    easytier: { available: false, enabled: false, phase: 'stopped', peers: [] },
    player: { available: false, phase: 'idle' }
  };

  const mounted = mountRenderer(winState, {
    async applyGamepadDriver(driver) {
      calls.push(driver);
      if (shouldFail) throw new Error('Restart failed');
      return {
        ...winState,
        gamepadDriver: { ...winState.gamepadDriver, activeDriver: driver }
      };
    }
  });
  await flushMicrotasks();

  const toggle = mounted.element('gamepad-driver-nextgen');
  const changeHandler = toggle.handlers.get('change');
  assert.ok(changeHandler, 'Expected change handler on #gamepad-driver-nextgen');

  toggle.checked = true;
  await changeHandler({ currentTarget: toggle });
  assert.deepEqual(calls, ['sidelantern_hid']);
  assert.equal(toggle.checked, true);
  assert.equal(mounted.element('gamepad-driver-feedback').textContent, 'Next-gen virtual gamepad driver enabled.');

  shouldFail = true;
  toggle.checked = false;
  await changeHandler({ currentTarget: toggle });
  assert.deepEqual(calls, ['sidelantern_hid', 'vigembus']);
  assert.equal(toggle.checked, true, 'Toggle must revert to active driver when apply fails');
  assert.match(mounted.element('gamepad-driver-feedback').textContent, /Restart failed/);
});

test('gamepad emulation mode selector is shown ONLY on Windows with SideLanternHID enabled', async () => {
  const indexHtml = readText('desktop/renderer/index.html');
  assert.match(indexHtml, /id="gamepad-mode-row"[^>]*hidden/);
  assert.match(indexHtml, /id="gamepad-mode-select"/);
  assert.match(indexHtml, /id="gamepad-mode-help"/);
  assert.match(indexHtml, /id="gamepad-mode-ds4-hint"[^>]*hidden/);
  assert.match(indexHtml, /id="gamepad-mode-feedback"/);
  for (const opt of ['auto', 'xone', 'ds4', 'ds5', 'switch']) {
    assert.match(indexHtml, new RegExp(`<option value="${opt}"`));
  }

  const baseState = {
    phase: 'stopped',
    settings: {
      encoder: 'auto',
      encodingQualityPreset: 'auto',
      maxBitrateMbps: 0,
      hevc: 'auto',
      av1: 'auto',
      audio: true,
      adaptiveStreaming: true,
      clipboardSync: true,
      micForwarding: true
    },
    preferences: { theme: 'system', language: 'en', pairingPopupEnabled: true },
    devices: [],
    pairings: [],
    remoteDevices: [],
    display: { supported: false },
    virtualMic: { supported: false },
    remoteAccess: { available: false, enabled: false, phase: 'stopped', peers: [] },
    easytier: { available: false, enabled: false, phase: 'stopped', peers: [] },
    player: { available: false, phase: 'idle' }
  };

  // Hidden on macOS and Linux even if payload claims sidelantern_hid.
  const mac = mountRenderer({
    ...baseState,
    platform: 'darwin',
    gamepadDriver: { supported: false, installed: false, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false, gamepadMode: 'ds4' }
  });
  await flushMicrotasks();
  assert.equal(mac.element('gamepad-mode-row').hidden, true);

  const linux = mountRenderer({
    ...baseState,
    platform: 'linux',
    gamepadDriver: { supported: false, installed: false, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false, gamepadMode: 'ds4' }
  });
  await flushMicrotasks();
  assert.equal(linux.element('gamepad-mode-row').hidden, true);

  // Hidden on Windows when ViGEmBus is active (even when SideLanternHID is installed).
  const win = mountRenderer({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false, gamepadMode: 'ds4' }
  });
  await flushMicrotasks();
  assert.equal(win.element('host-gamepad-driver-card').hidden, false);
  assert.equal(win.element('gamepad-mode-row').hidden, true);

  // Shown on Windows when SideLanternHID is active, with persisted mode selected.
  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false, gamepadMode: 'ds4' }
  });
  assert.equal(win.element('gamepad-mode-row').hidden, false);
  assert.equal(win.element('gamepad-mode-select').value, 'ds4');
  assert.equal(win.element('gamepad-mode-ds4-hint').hidden, false);

  // Legacy x360/xseries tokens map cleanly to Xbox (xone) in the dropdown.
  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false, gamepadMode: 'x360' }
  });
  assert.equal(win.element('gamepad-mode-select').value, 'xone');
  assert.equal(win.element('gamepad-mode-ds4-hint').hidden, true);

  // Switching back to ViGEmBus hides the selector again.
  win.publish({
    ...baseState,
    platform: 'win32',
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'vigembus', fallbackActive: false, gamepadMode: 'xone' }
  });
  assert.equal(win.element('gamepad-mode-row').hidden, true);
});

test('gamepad emulation mode selector persists changes and reverts on IPC error', async () => {
  const calls = [];
  let shouldFail = false;
  const winState = {
    phase: 'running',
    platform: 'win32',
    settings: {
      encoder: 'auto',
      encodingQualityPreset: 'auto',
      maxBitrateMbps: 0,
      hevc: 'auto',
      av1: 'auto',
      audio: true,
      adaptiveStreaming: true,
      clipboardSync: true,
      micForwarding: true
    },
    preferences: { theme: 'system', language: 'en', pairingPopupEnabled: true },
    devices: [],
    pairings: [],
    remoteDevices: [],
    display: { supported: false },
    virtualMic: { supported: false },
    gamepadDriver: { supported: true, installed: true, needsReboot: false, activeDriver: 'sidelantern_hid', fallbackActive: false, gamepadMode: 'auto' },
    remoteAccess: { available: false, enabled: false, phase: 'stopped', peers: [] },
    easytier: { available: false, enabled: false, phase: 'stopped', peers: [] },
    player: { available: false, phase: 'idle' }
  };

  const mounted = mountRenderer(winState, {
    async applyGamepadMode(mode) {
      calls.push(mode);
      if (shouldFail) throw new Error('Mode restart failed');
      return {
        ...winState,
        gamepadDriver: { ...winState.gamepadDriver, gamepadMode: mode }
      };
    }
  });
  await flushMicrotasks();

  const select = mounted.element('gamepad-mode-select');
  const changeHandler = select.handlers.get('change');
  assert.ok(changeHandler, 'Expected change handler on #gamepad-mode-select');

  select.value = 'ds4';
  await changeHandler({ currentTarget: select });
  assert.deepEqual(calls, ['ds4']);
  assert.equal(select.value, 'ds4');
  assert.equal(mounted.element('gamepad-mode-ds4-hint').hidden, false);
  assert.equal(mounted.element('gamepad-mode-feedback').textContent, 'Virtual gamepad emulation mode saved.');

  shouldFail = true;
  select.value = 'xone';
  await changeHandler({ currentTarget: select });
  assert.deepEqual(calls, ['ds4', 'xone']);
  assert.equal(select.value, 'ds4', 'Select must revert to persisted mode on IPC failure');
  assert.equal(mounted.element('gamepad-mode-ds4-hint').hidden, false);
  assert.match(mounted.element('gamepad-mode-feedback').textContent, /Mode restart failed/);
});

test('all SideLanternHID report descriptors are balanced, byte-aligned, and include Switch Pro 0x3F/0x80/0x81', () => {
  const descriptors = readText('drivers/windows-hid/src/HidDescriptors.h');

  function parseDescriptorBytes(name) {
    const marker = `${name}[] = {`;
    const start = descriptors.indexOf(marker);
    assert.ok(start >= 0, `Missing descriptor array ${name}`);
    const end = descriptors.indexOf('};', start);
    assert.ok(end > start, `Unterminated descriptor array ${name}`);
    const body = descriptors.slice(start + marker.length, end).replace(/\/\/[^\n]*/g, '');
    return [...body.matchAll(/0x([0-9A-Fa-f]{2})/g)].map((m) => parseInt(m[1], 16));
  }

  function validateHidDescriptor(name, bytes) {
    let i = 0;
    let collectionDepth = 0;
    let reportSize = 0;
    let reportCount = 0;
    let reportId = 0;
    const reportBits = { input: new Map(), output: new Map(), feature: new Map() };

    while (i < bytes.length) {
      const prefix = bytes[i++];
      assert.notEqual(prefix, 0xFE, `${name}: unexpected long item`);
      const sizeCode = prefix & 0x03;
      const dataLen = sizeCode === 3 ? 4 : sizeCode;
      assert.ok(i + dataLen <= bytes.length, `${name}: truncated item at offset ${i - 1}`);
      let value = 0;
      for (let b = 0; b < dataLen; b++) {
        value |= bytes[i + b] << (8 * b);
      }
      value >>>= 0;
      i += dataLen;

      const type = (prefix >> 2) & 0x03;
      const tag = (prefix >> 4) & 0x0F;

      if (type === 0) {
        if (tag === 0x0A) collectionDepth++;
        else if (tag === 0x0C) {
          collectionDepth--;
          assert.ok(collectionDepth >= 0, `${name}: unmatched End Collection`);
        } else if (tag === 0x08 || tag === 0x09 || tag === 0x0B) {
          const bucket = tag === 0x08 ? reportBits.input : (tag === 0x09 ? reportBits.output : reportBits.feature);
          bucket.set(reportId, (bucket.get(reportId) || 0) + reportSize * reportCount);
        }
      } else if (type === 1) {
        if (tag === 0x07) reportSize = value;
        else if (tag === 0x08) reportId = value;
        else if (tag === 0x09) reportCount = value;
      }
    }

    assert.equal(collectionDepth, 0, `${name}: unclosed Collection`);
    for (const [kind, map] of Object.entries(reportBits)) {
      for (const [id, bits] of map.entries()) {
        assert.equal(bits % 8, 0, `${name}: ${kind} report 0x${id.toString(16)} is not byte-aligned (${bits} bits)`);
      }
    }
    return reportBits;
  }

  for (const name of ['kXboxOneReportDescriptor', 'kDs4ReportDescriptor', 'kDualSenseReportDescriptor']) {
    validateHidDescriptor(name, parseDescriptorBytes(name));
  }

  const dualsenseBits = validateHidDescriptor(
    'kDualSenseReportDescriptor',
    parseDescriptorBytes('kDualSenseReportDescriptor')
  );
  assert.equal(dualsenseBits.input.get(0x01), 63 * 8);
  assert.equal(dualsenseBits.output.get(0x02), 47 * 8);
  assert.equal(dualsenseBits.feature.get(0x05), 40 * 8);
  assert.equal(dualsenseBits.feature.get(0x09), 19 * 8);
  assert.equal(dualsenseBits.feature.get(0x20), 63 * 8);
  assert.match(descriptors, /kDualSenseHardwareIds\[\]\s*=\s*L"VHF\\\\VID_054C&PID_0CE6&MI_03\\0"/);

  // xinputhid.sys only binds when Report 0x03 matches real 045E:0B13 hardware: the
  // DC Enable Actuators usage (0x97) is one 4-bit value, not a 4 x 1-bit array.
  const xbox = parseDescriptorBytes('kXboxOneReportDescriptor');
  assert.equal(xbox.length, 306);
  const xboxHex = xbox.map((b) => b.toString(16).padStart(2, '0')).join(' ');
  assert.ok(
    xboxHex.includes('09 97 15 00 25 01 75 04 95 01 91 02 15 00 25 00 75 04 95 01 91 03 09 70'),
    'Xbox Report 0x03 DC Enable Actuators must be Report Size 4 / Report Count 1 (real hardware layout)'
  );

  const switchBits = validateHidDescriptor('kSwitchProReportDescriptor', parseDescriptorBytes('kSwitchProReportDescriptor'));
  assert.equal(switchBits.input.get(0x3F), 11 * 8);
  assert.equal(switchBits.input.get(0x30), 63 * 8);
  assert.equal(switchBits.input.get(0x21), 63 * 8);
  assert.equal(switchBits.input.get(0x81), 63 * 8);
  assert.equal(switchBits.output.get(0x01), 63 * 8);
  assert.equal(switchBits.output.get(0x10), 63 * 8);
  assert.equal(switchBits.output.get(0x80), 63 * 8);
  assert.match(descriptors, /outBuffer\[0\] = 0x3F;/);
  assert.match(descriptors, /outBuffer\[3\] = 0x08;/);
});
