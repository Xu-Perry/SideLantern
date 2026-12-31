const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const desktopDir = path.resolve(__dirname, '..');
const repoRoot = path.resolve(desktopDir, '..');
const vddXmlPath = path.join(desktopDir, 'installer', 'vdd_settings.xml');
const setupSupportPath = path.join(desktopDir, 'installer', 'SetupSupport.cs');
const installVddPath = path.join(desktopDir, 'installer', 'InstallVirtualDisplay.cs');
const probeVddPath = path.join(desktopDir, 'native', 'ProbeVirtualDisplay.cs');
const nsiPath = path.join(desktopDir, 'installer', 'SideLantern.nsi');
const buildPs1Path = path.join(desktopDir, 'installer', 'build.ps1');
const workflowPath = path.join(repoRoot, '.github', 'workflows', 'build-windows-installer.yml');
const appJsPath = path.join(desktopDir, 'renderer', 'app.js');

const vddXml = fs.readFileSync(vddXmlPath, 'utf8');
const setupSupport = fs.readFileSync(setupSupportPath, 'utf8');
const installVdd = fs.readFileSync(installVddPath, 'utf8');
const probeVdd = fs.readFileSync(probeVddPath, 'utf8');
const nsi = fs.readFileSync(nsiPath, 'utf8');
const buildPs1 = fs.readFileSync(buildPs1Path, 'utf8');
const workflow = fs.readFileSync(workflowPath, 'utf8');
const appJs = fs.readFileSync(appJsPath, 'utf8');

function stripCommentsAndStringsForCSharp5Check(source) {
  return source
    .replace(/\/\*[\s\S]*?\*\//g, '')
    .replace(/\/\/[^\n]*/g, '')
    .replace(/@"(?:""|[^"])*"/g, '""')
    .replace(/"(?:\\.|[^"\\])*"/g, '""')
    .replace(/'(?:\\.|[^'\\])'/g, "''");
}

function parseVddSettings(xml) {
  const countMatch = xml.match(/<monitors>\s*<count>(\d+)<\/count>\s*<\/monitors>/);
  assert.ok(countMatch, 'monitors/count must be present in vdd_settings.xml');
  const monitorCount = Number(countMatch[1]);

  const globalRefreshRates = [];
  for (const match of xml.matchAll(/<g_refresh_rate>\s*(\d+)\s*<\/g_refresh_rate>/g)) {
    globalRefreshRates.push(Number(match[1]));
  }

  const resolutions = [];
  for (const block of xml.matchAll(/<resolution>([\s\S]*?)<\/resolution>/g)) {
    const body = block[1];
    const widthMatch = body.match(/<width>\s*(\d+)\s*<\/width>/);
    const heightMatch = body.match(/<height>\s*(\d+)\s*<\/height>/);
    const refreshMatch = body.match(/<refresh_rate>\s*(\d+)\s*<\/refresh_rate>/);
    assert.ok(widthMatch && heightMatch && refreshMatch, `Incomplete <resolution> entry: ${body}`);
    resolutions.push({
      width: Number(widthMatch[1]),
      height: Number(heightMatch[1]),
      refreshRate: Number(refreshMatch[1]),
    });
  }

  const uniqueSizes = new Set(resolutions.map((r) => `${r.width}x${r.height}`));
  const expandedModes = [];
  for (const r of resolutions) {
    expandedModes.push(`${r.width}x${r.height}@${r.refreshRate}`);
  }
  for (const size of uniqueSizes) {
    for (const hz of globalRefreshRates) {
      expandedModes.push(`${size}@${hz}`);
    }
  }
  const totalModes = resolutions.length + uniqueSizes.size * globalRefreshRates.length;
  return {monitorCount, globalRefreshRates, resolutions, uniqueSizes, expandedModes, totalModes};
}

test('legacy vdd_settings.xml reference stays within IddCx mode limit with zero duplicates', () => {
  const parsed = parseVddSettings(vddXml);
  assert.equal(parsed.monitorCount, 1);
  assert.ok(parsed.resolutions.length > 0);
  assert.ok(parsed.totalModes <= 96, `Expanded MttVDD mode count ${parsed.totalModes} exceeds 96`);
  assert.equal(new Set(parsed.expandedModes).size, parsed.expandedModes.length);
  assert.doesNotMatch(vddXml, /\r\n/, 'vdd_settings.xml must use LF line endings');
  const currentSha = crypto.createHash('sha256').update(fs.readFileSync(vddXmlPath)).digest('hex').toUpperCase();
  assert.equal(currentSha, 'E0B46B12F0E8DDD2EF395A058C04EE9257564E6EB6EB3FC5DA940403101CECAE');
});

function findInterpolatedStrings(source) {
  const hits = [];
  let i = 0;
  while (i < source.length) {
    const ch = source[i];
    const next = source[i + 1];
    if (ch === '/' && next === '/') {
      while (i < source.length && source[i] !== '\n') i++;
      continue;
    }
    if (ch === '/' && next === '*') {
      i += 2;
      while (i < source.length && !(source[i] === '*' && source[i + 1] === '/')) i++;
      i += 2;
      continue;
    }
    if (ch === '$' && (next === '"' || (next === '@' && source[i + 2] === '"') || (next === '$' && source[i + 2] === '"'))) {
      hits.push(source.slice(i, i + 20));
      i++;
      continue;
    }
    if (ch === '@' && next === '"') {
      i += 2;
      while (i < source.length) {
        if (source[i] === '"') {
          if (source[i + 1] === '"') { i += 2; continue; }
          i++;
          break;
        }
        i++;
      }
      continue;
    }
    if (ch === '"') {
      i++;
      while (i < source.length) {
        if (source[i] === '\\') { i += 2; continue; }
        if (source[i] === '"') { i++; break; }
        i++;
      }
      continue;
    }
    if (ch === "'") {
      i++;
      while (i < source.length) {
        if (source[i] === '\\') { i += 2; continue; }
        if (source[i] === "'") { i++; break; }
        i++;
      }
      continue;
    }
    i++;
  }
  return hits;
}

test('all Windows C# helpers obey strict C# 5 syntax for .NET Framework 4.x csc.exe', () => {
  const files = [
    ['InstallVirtualDisplay.cs', installVdd],
    ['SetupSupport.cs', setupSupport],
    ['ProbeVirtualDisplay.cs', probeVdd],
  ];
  for (const [name, raw] of files) {
    assert.deepEqual(findInterpolatedStrings(raw), [], `${name} must not use C# 6 interpolated strings ($"")`);
    const code = stripCommentsAndStringsForCSharp5Check(raw);
    assert.doesNotMatch(code, /\?\./, `${name} must not use C# 6 null-conditional (?.)`);
    assert.doesNotMatch(code, /\?\[/, `${name} must not use C# 6 null-conditional indexing (?[)`);
    assert.doesNotMatch(code, /\bnameof\s*\(/, `${name} must not use C# 6 nameof()`);
    assert.doesNotMatch(code, /\bout\s+var\b/, `${name} must not use C# 7 out var`);
    assert.doesNotMatch(code, /\busing\s+var\b/, `${name} must not use C# 8 using var`);
    assert.doesNotMatch(
      code,
      /^\s*(?:(?:public|private|internal|protected|static|override|virtual|async)\s+)+[\w<>\[\],.]+\s+\w+\s*(?:\([^;{]*\))?\s*=>/m,
      `${name} must not use C# 6 expression-bodied members`
    );
  }
});

test('InstallVirtualDisplay.cs installs/uninstalls SideLanternVDD with strict cert checks and locale-independent cleanup', () => {
  assert.match(installVdd, /Root\\SideLantern\\VDD/);
  assert.match(installVdd, /SOFTWARE\\SideLantern\\VDD/);
  assert.match(installVdd, /1\.3\.6\.1\.5\.5\.7\.3\.3/);
  assert.match(installVdd, /1\.3\.6\.1\.5\.5\.7\.3\.1/);
  assert.match(installVdd, /CertificateAuthority/);
  assert.match(installVdd, /StoreName\.Root/);
  assert.match(installVdd, /StoreName\.TrustedPublisher/);
  assert.match(installVdd, /ManagedCertThumbprints/);
  assert.match(installVdd, /ManagedBy/);
  assert.match(installVdd, /InstalledInf/);
  assert.match(installVdd, /UpdateDriverForPlugAndPlayDevicesW/);
  assert.match(installVdd, /SetupUninstallOEMInfW/);
  assert.match(installVdd, /SetupDiGetDevicePropertyW/);
  assert.match(installVdd, /DiUninstallDevice/);
  assert.match(installVdd, /SuoiForceDelete/);
  assert.match(installVdd, /oem\*\.inf/);

  // Must never parse localized pnputil /enum-drivers output!
  assert.doesNotMatch(installVdd, /enum-drivers/i);
  assert.doesNotMatch(installVdd, /Published Name/i);
  assert.doesNotMatch(installVdd, /发布名称/);
  assert.doesNotMatch(installVdd, /certutil/i);

  // Must retain HKLM\SOFTWARE\SideLantern\VDD when uninstall partially fails so retries can finish cleanup.
  assert.match(installVdd, /if \(failures > 0\)\s*\{[\s\S]*?Retaining HKLM\\[\s\S]*?return 1;\s*\}/);
  assert.match(installVdd, /ResetCertificateCollection\(/);
  assert.match(installVdd, /string\[\] failedInfs = UninstallOemInfPackages\(/);
});

test('InstallVirtualDisplay.cs embeds all 4 historical MttVDD SHA-256 digests and safe cleanup', () => {
  const expectedDigests = [
    'E0B46B12F0E8DDD2EF395A058C04EE9257564E6EB6EB3FC5DA940403101CECAE', // 270427874
    'A04A450AC87E18A4434C9AF509FCFCAD59F8B2EBFCDE2B76DDBB0C21A39CAA58', // b31c3f985
    '1AF13E8DBA2D246DE4FBE5250D73F475AE2393F1C07828BE94C46C7580A3A44A', // 6041ca5c8
    '99D5E8A9B8A0D2741F6281C988F7A87E1EAEE738FF8D3A7C14363D915094A6C5', // acd55bd24
  ];
  const arrayMatch = installVdd.match(/HistoricalBundledSettingsDigests = new\[\]\s*\{([\s\S]*?)\};/);
  assert.ok(arrayMatch, 'InstallVirtualDisplay.cs must declare HistoricalBundledSettingsDigests');
  const found = [...arrayMatch[1].matchAll(/"([0-9A-Fa-f]{64})"/g)].map((m) => m[1].toUpperCase());
  assert.equal(found.length, 4);
  for (const digest of expectedDigests) {
    assert.ok(found.includes(digest), `Missing historical MttVDD digest: ${digest}`);
  }

  assert.match(installVdd, /ClassifyLegacyMttVdd\(\)/);
  assert.match(installVdd, /CleanupLegacyMttVdd\(\)/);
  assert.match(installVdd, /Virtual Driver Control/);
  assert.match(installVdd, /ProtectedInstallPath\.Verify\(LegacyConfigDirectory\)/);
  assert.match(installVdd, /DirectoryTreeContainsReparsePoint\(LegacyConfigDirectory\)/);
});

test('SetupSupport.cs wires SideLanternVDD and MttVDD migration subcommands safely', () => {
  assert.match(setupSupport, /case "vdd-status": return InstallVirtualDisplay\.Status\(\);/);
  assert.match(setupSupport, /case "vdd-install": return InstallVdd\(\);/);
  assert.match(setupSupport, /case "vdd-uninstall": return UninstallVdd\(\);/);
  assert.match(setupSupport, /case "mttvdd-classify": return InstallVirtualDisplay\.ClassifyLegacyMttVdd\(\);/);
  assert.match(setupSupport, /case "mttvdd-cleanup": return InstallVirtualDisplay\.CleanupLegacyMttVdd\(\);/);
  assert.match(setupSupport, /setupKey\.SubKeyCount == 0/);
  assert.doesNotMatch(setupSupport, /case "vdd-repair"/);
});

test('ProbeVirtualDisplay.cs probes both SideLanternVDD and legacy MttVDD', () => {
  assert.match(probeVdd, /Root\\SideLantern\\VDD/);
  assert.match(probeVdd, /Root\\MttVDD/);
  assert.match(probeVdd, /Console\.WriteLine\("driver\\t\{0\}", driverTag\);/);
  assert.match(probeVdd, /"sidelantern-vdd"/);
  assert.match(probeVdd, /"mttvdd"/);
});

test('SideLantern.nsi wires bilingual legacy MttVDD migration wizard and SideLanternVDD uninstall', () => {
  assert.match(nsi, /^!include "nsDialogs\.nsh"$/m);
  assert.match(nsi, /^!insertmacro MUI_LANGUAGE "English"$/m);
  assert.match(nsi, /^!insertmacro MUI_LANGUAGE "SimpChinese"$/m);
  assert.match(nsi, /Page custom LegacyMttVddPageCreate LegacyMttVddPageLeave/);
  assert.match(nsi, /"\$SetupHelper" mttvdd-classify/);
  assert.match(nsi, /"\$INSTDIR\\resources\\SetupSupport\.exe" mttvdd-cleanup/);
  assert.match(nsi, /Section "Virtual display driver \(SideLanternVDD\)" VddComponent\r?\n  SectionIn RO/);
  assert.match(nsi, /"\$INSTDIR\\resources\\SetupSupport\.exe" vdd-install/);
  assert.match(nsi, /"\$INSTDIR\\resources\\SetupSupport\.exe" vdd-uninstall/);
  assert.match(nsi, /卸载旧版虚拟显示器驱动（MttVDD）/);
  assert.match(nsi, /Uninstall legacy virtual display driver \(MttVDD\)/);
  assert.match(nsi, /\$\{NSD_Uncheck\} \$LegacyMttCheckbox/);
  assert.match(nsi, /DeleteRegKey \/ifempty HKLM "\$\{SETUP_KEY\}"/);
  assert.doesNotMatch(nsi, /vdd-repair/);

  // Main Desktop UI must NEVER contain any MttVDD migration prompt/banner.
  assert.doesNotMatch(appJs, /mttvdd-cleanup|mttvdd-classify|卸载旧版虚拟显示器|legacy virtual display migration/i);
});

test('build.ps1 and build-windows-installer.yml bundle SideLanternVDD instead of third-party MttVDD 25.7.23', () => {
  assert.match(buildPs1, /Assert-SideLanternVddPackage/);
  assert.match(buildPs1, /Root\\SideLantern\\VDD/);
  assert.match(buildPs1, /1\.3\.6\.1\.5\.5\.7\.3\.3/);
  assert.match(buildPs1, /1\.3\.6\.1\.5\.5\.7\.3\.1/);
  assert.match(buildPs1, /\$manifest\.name -ne 'SideLanternVDD'/);
  assert.match(buildPs1, /\^\[0-9A-F\]\{40\}\$/);
  assert.match(buildPs1, /\^\[0-9A-F\]\{64\}\$/);
  assert.doesNotMatch(buildPs1, /Virtual-Display-Driver|MttVDD\.cat/);

  const i18nJs = fs.readFileSync(path.join(desktopDir, 'renderer', 'i18n.js'), 'utf8');
  assert.match(i18nJs, /sideLanternVddReady:/);
  assert.match(i18nJs, /sideLanternVddStartService:/);
  assert.match(appJs, /'sideLanternVddReady'/);
  assert.match(appJs, /'sideLanternVddStartService'/);

  assert.match(workflow, /build_vdd:/);
  assert.match(workflow, /vdd_release_tag:/);
  assert.match(workflow, /vdd_archive_sha256:/);
  assert.match(workflow, /WINDOWS_VDD_CERT_PFX_B64/);
  assert.match(workflow, /drivers[\\/]+windows-vdd[\\/]+scripts[\\/]+build-driver\.ps1/);
  assert.doesNotMatch(workflow, /Virtual-Display-Driver\/releases\/download\/25\.7\.23/);
});

test('SideLantern.nsi balances compile-time !if*/!endif and LogicLib ${If*}/${EndIf} without cross-nesting', () => {
  const stack = [];
  const lines = nsi.split(/\r?\n/);

  for (let idx = 0; idx < lines.length; idx++) {
    const lineNo = idx + 1;
    const trimmed = lines[idx].trim();
    if (!trimmed || trimmed.startsWith(';') || trimmed.startsWith('#')) {
      continue;
    }

    const ppMatch = trimmed.match(/^!(if|ifdef|ifndef|ifmacrodef|ifmacrondef|else|endif)\b/i);
    if (ppMatch) {
      const directive = ppMatch[1].toLowerCase();
      if (directive === 'else') {
        assert.ok(stack.length > 0 && stack[stack.length - 1].kind === 'pp', `Line ${lineNo}: !else without matching !if*`);
      } else if (directive === 'endif') {
        const top = stack.pop();
        assert.ok(top && top.kind === 'pp', `Line ${lineNo}: !endif does not close a compile-time !if* (found ${top ? `${top.token} at line ${top.line}` : 'empty stack'})`);
      } else {
        stack.push({kind: 'pp', token: `!${directive}`, line: lineNo});
      }
      continue;
    }

    const logicMatch = trimmed.match(/^\$\{(If|IfNot|Unless|Else|ElseIf|ElseIfNot|ElseUnless|AndIf|AndIfNot|AndUnless|OrIf|OrIfNot|OrUnless|EndIf|EndUnless)\}/);
    if (logicMatch) {
      const directive = logicMatch[1];
      if (directive === 'If' || directive === 'IfNot' || directive === 'Unless') {
        stack.push({kind: 'logic', token: `\${${directive}}`, line: lineNo});
      } else if (directive === 'EndIf' || directive === 'EndUnless') {
        const expectedOpen = directive === 'EndUnless' ? '${Unless}' : null;
        const top = stack.pop();
        assert.ok(
          top && top.kind === 'logic' && (!expectedOpen || top.token === expectedOpen),
          `Line ${lineNo}: \${${directive}} cannot close ${top ? `${top.token} (line ${top.line})` : 'empty stack'}`
        );
      } else {
        const top = stack[stack.length - 1];
        assert.ok(
          top && top.kind === 'logic',
          `Line ${lineNo}: \${${directive}} without matching LogicLib conditional (top is ${top ? `${top.token} at line ${top.line}` : 'empty stack'})`
        );
      }
    }
  }

  assert.deepEqual(stack, [], `Unclosed conditional directives in SideLantern.nsi: ${JSON.stringify(stack)}`);
});
