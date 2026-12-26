const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const desktopDir = path.resolve(__dirname, '..');
const vddXmlPath = path.join(desktopDir, 'installer', 'vdd_settings.xml');
const setupSupportPath = path.join(desktopDir, 'installer', 'SetupSupport.cs');
const installVddPath = path.join(desktopDir, 'installer', 'InstallVirtualDisplay.cs');
const nsiPath = path.join(desktopDir, 'installer', 'SideLantern.nsi');

const vddXmlBytes = fs.readFileSync(vddXmlPath);
const vddXml = vddXmlBytes.toString('utf8');
const setupSupport = fs.readFileSync(setupSupportPath, 'utf8');
const installVdd = fs.readFileSync(installVddPath, 'utf8');
const nsi = fs.readFileSync(nsiPath, 'utf8');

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

  // Exact MttVDD 25.7.23 Driver.cpp loadSettings() expansion formula:
  // each <resolution> adds 1 mode, plus each <g_refresh_rate> is added to every unique (width, height).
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

test('vdd_settings.xml stays within MttVDD 25.7.23 / IddCx target-mode limit with zero duplicates', () => {
  const parsed = parseVddSettings(vddXml);
  assert.equal(parsed.monitorCount, 1);
  assert.ok(parsed.resolutions.length > 0, 'vdd_settings.xml must define at least one resolution');
  assert.ok(
    parsed.totalModes <= 96,
    `Expanded MttVDD mode count ${parsed.totalModes} exceeds the safe IddCx limit of 96 (Virtual-Display-Driver #254)`
  );
  assert.equal(parsed.expandedModes.length, parsed.totalModes);
  assert.equal(
    new Set(parsed.expandedModes).size,
    parsed.expandedModes.length,
    'Expanded MttVDD modes must not contain duplicate (width, height, refresh_rate) entries'
  );
  for (const r of parsed.resolutions) {
    assert.ok(r.width > 0 && r.width % 2 === 0, `Width must be positive and even: ${r.width}`);
    assert.ok(r.height > 0 && r.height % 2 === 0, `Height must be positive and even: ${r.height}`);
    assert.ok(r.refreshRate > 1, `Refresh rate must be > 1 Hz: ${r.refreshRate}`);
  }
  assert.match(vddXml, /<HDRPlus>true<\/HDRPlus>/);
  assert.doesNotMatch(vddXml, /\r\n/, 'vdd_settings.xml must use LF line endings');
});

test('SetupSupport.cs SHA-256 constant matches bundled vdd_settings.xml', () => {
  const actualSha = crypto.createHash('sha256').update(vddXmlBytes).digest('hex').toUpperCase();
  const constMatch = setupSupport.match(/private const string VddSettingsSha256 = "([0-9A-Fa-f]{64})";/);
  assert.ok(constMatch, 'SetupSupport.cs must declare VddSettingsSha256');
  assert.equal(constMatch[1].toUpperCase(), actualSha);
  assert.match(setupSupport, /VerifyDigest\(Path\.Combine\(package, "vdd_settings\.xml"\), VddSettingsSha256\);/);
  assert.match(setupSupport, /VerifyDigest\(settingsPath, VddSettingsSha256\);/);
  assert.match(setupSupport, /case "vdd-repair": return RepairVdd\(\);/);
});

test('InstallVirtualDisplay.cs repairs known-broken 156-mode digests safely and restarts MttVDD', () => {
  const actualSha = crypto.createHash('sha256').update(vddXmlBytes).digest('hex').toUpperCase();
  const arrayMatch = installVdd.match(/KnownBrokenSettingsDigests = new\[\]\s*\{([\s\S]*?)\};/);
  assert.ok(arrayMatch, 'InstallVirtualDisplay.cs must declare KnownBrokenSettingsDigests');
  const digests = [...arrayMatch[1].matchAll(/"([^"]+)"/g)].map((m) => m[1]);
  assert.ok(digests.length >= 2, 'KnownBrokenSettingsDigests must include commits 6041ca5c8 and b31c3f985');
  for (const digest of digests) {
    assert.match(digest, /^[0-9A-Fa-f]{64}$/, `Invalid SHA-256 digest: ${digest}`);
    assert.notEqual(digest.toUpperCase(), actualSha, 'Known-broken digest must differ from current vdd_settings.xml');
  }
  assert.ok(digests.map((d) => d.toUpperCase()).includes('1AF13E8DBA2D246DE4FBE5250D73F475AE2393F1C07828BE94C46C7580A3A44A'));
  assert.ok(digests.map((d) => d.toUpperCase()).includes('A04A450AC87E18A4434C9AF509FCFCAD59F8B2EBFCDE2B76DDBB0C21A39CAA58'));

  assert.match(installVdd, /TryRepairKnownBrokenConfig\(/);
  assert.match(installVdd, /File\.Replace\(tempPath, targetPath, null, true\)/);
  assert.match(installVdd, /EnsureLocalServiceReadAccess\(/);
  assert.match(installVdd, /EnsureFileLocalServiceReadAccess\(/);
  assert.match(installVdd, /pnputil\.exe/);
  assert.match(installVdd, /\/restart-device /);
  assert.match(nsi, /SetupSupport\.exe" vdd-repair/);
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
