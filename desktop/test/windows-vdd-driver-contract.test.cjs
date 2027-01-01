'use strict';

const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const repoRoot = path.resolve(__dirname, '..', '..');
const driverRoot = path.join(repoRoot, 'drivers', 'windows-vdd');

const SUDOVDA_INTERFACE_GUID = 'e5bcc234-1e0c-418a-a0d4-ef8b7501414d';
const CODE_SIGNING_EKU = '1.3.6.1.5.5.7.3.3';
const SERVER_AUTH_EKU = '1.3.6.1.5.5.7.3.1';

function readText(relPath) {
  return fs.readFileSync(path.join(repoRoot, relPath), 'utf8');
}

function parseGuidStruct(headerSource, symbolName) {
  const regex = new RegExp(
    `GUID\\s+${symbolName}\\s*=\\s*\\{\\s*(0x[0-9a-fA-F]+),\\s*(0x[0-9a-fA-F]+),\\s*(0x[0-9a-fA-F]+),\\s*\\{([^}]+)\\}\\s*\\}`,
  );
  const match = headerSource.match(regex);
  assert.ok(match, `Could not parse GUID ${symbolName} from header`);
  const d1 = parseInt(match[1], 16).toString(16).padStart(8, '0');
  const d2 = parseInt(match[2], 16).toString(16).padStart(4, '0');
  const d3 = parseInt(match[3], 16).toString(16).padStart(4, '0');
  const d4 = match[4]
    .split(',')
    .map((part) => parseInt(part.trim(), 16).toString(16).padStart(2, '0'));
  assert.equal(d4.length, 8, `GUID ${symbolName} must have 8 trailing bytes`);
  return `${d1}-${d2}-${d3}-${d4.slice(0, 2).join('')}-${d4.slice(2).join('')}`.toLowerCase();
}

test('SideLanternVDD license and attribution files exist', () => {
  const licensePath = path.join(driverRoot, 'LICENSE.txt');
  const noticePath = path.join(driverRoot, 'NOTICE.txt');
  assert.ok(fs.existsSync(licensePath), 'drivers/windows-vdd/LICENSE.txt must exist');
  assert.ok(fs.existsSync(noticePath), 'drivers/windows-vdd/NOTICE.txt must exist');

  const license = fs.readFileSync(licensePath, 'utf8');
  const notice = fs.readFileSync(noticePath, 'utf8');
  assert.match(license, /MIT License/);
  assert.match(license, /Microsoft Public License|MS-PL/);
  assert.match(notice, /SudoMaker\/SudoVDA/);
  assert.match(notice, /Windows-driver-samples/);
});

test('SideLanternVDD IOCTL header and INF stay consistent and isolated from SudoVDA and MttVDD', () => {
  const ioctlHeader = readText('drivers/windows-vdd/include/sidelantern_vdd_ioctl.h');
  const clientHeader = readText('drivers/windows-vdd/include/sidelantern_vdd.h');
  const inf = readText('drivers/windows-vdd/src/SideLanternVDD.inf');
  const driverCpp = readText('drivers/windows-vdd/src/Driver.cpp');

  const interfaceGuid = parseGuidStruct(ioctlHeader, 'SLVDD_INTERFACE_GUID');
  assert.notEqual(
    interfaceGuid,
    SUDOVDA_INTERFACE_GUID,
    'SideLanternVDD must not reuse upstream SudoVDA interface GUID',
  );
  assert.match(
    interfaceGuid,
    /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/,
    'SLVDD_INTERFACE_GUID should be a valid UUID v4',
  );

  assert.match(ioctlHeader, /SLVDD_HARDWARE_ID\[\]\s*=\s*"Root\\\\SideLantern\\\\VDD"/);
  assert.match(ioctlHeader, /SLVDD_REGISTRY_PATH_W\[\]\s*=\s*L"SOFTWARE\\\\SideLantern\\\\VDD"/);
  assert.doesNotMatch(ioctlHeader, /PROTOCAL/i, 'Upstream PROTOCAL typo must remain fixed');

  assert.match(inf, /CatalogFile\s*=\s*sidelanternvdd\.cat/i);
  assert.match(inf, /Root\\SideLantern\\VDD/);
  assert.match(inf, /SideLanternVDD\.dll/);
  assert.match(inf, /"DeviceGroupId",\s*%REG_SZ%,\s*"SideLanternVDDGroup"/);
  assert.match(inf, /"Security",,\s*"D:P\(A;;GA;;;SY\)\(A;;GA;;;BA\)\(A;;GRGW;;;AU\)"/);
  assert.match(inf, /PnpLockdown\s*=\s*1/);

  for (const [label, content] of [
    ['ioctl header', ioctlHeader],
    ['client header', clientHeader],
    ['INF', inf],
    ['Driver.cpp', driverCpp],
  ]) {
    assert.doesNotMatch(content, /SudoVDA|SudoMaker|MttVDD/i, `${label} must not contain legacy driver identifiers`);
  }

  // Verify client wrapper does not open overlapped handles for synchronous IOCTLs.
  assert.doesNotMatch(clientHeader, /FILE_FLAG_OVERLAPPED/);

  // Verify departure race fix, INF isolation, monotonic stamping, and symbol upload contracts.
  assert.match(inf, /UmdfHostProcessSharing\s*=\s*ProcessSharingDisabled/);
  assert.match(inf, /SideLanternVDD\.dll,,,0x00004000/);
  assert.match(driverCpp, /PrepareForDeparture\(\)/);
  assert.match(driverCpp, /CancelDeparture\(\)/);
  assert.match(driverCpp, /m_departing/);
  assert.match(driverCpp, /m_activeStops/);
  assert.match(driverCpp, /DetachSwapChainWithoutDelete\(\)/);
  assert.match(driverCpp, /DeleteSwapChainOnce\(\)/);
  assert.match(driverCpp, /ResolveConfiguredRenderAdapter\(\)/);
  assert.doesNotMatch(driverCpp, /g_watchdog_timeout\.store\(0\)/);
  // Ensure IndirectMonitorContextWrapper is declared before DisconnectAllMonitors uses it.
  assert.ok(
    driverCpp.indexOf('WDF_DECLARE_CONTEXT_TYPE(IndirectMonitorContextWrapper);') <
      driverCpp.indexOf('void DisconnectAllMonitors()'),
    'WDF_DECLARE_CONTEXT_TYPE(IndirectMonitorContextWrapper) must precede DisconnectAllMonitors()',
  );
});

test('generate-signing-cert.ps1 restricts EKU strictly to Code Signing without serverAuth', () => {
  const script = readText('drivers/windows-vdd/scripts/generate-signing-cert.ps1');
  const buildScript = readText('drivers/windows-vdd/scripts/build-driver.ps1');
  const workflow = readText('.github/workflows/build-windows-vdd.yml');

  assert.match(script, new RegExp(CODE_SIGNING_EKU.replaceAll('.', '\\.')));
  assert.match(script, new RegExp(SERVER_AUTH_EKU.replaceAll('.', '\\.')));
  assert.match(script, /2\.5\.29\.37=\{text\}\$codeSigningEkuOid/);
  assert.match(script, /2\.5\.29\.19=\{critical\}\{text\}CA=false/);
  assert.match(script, /-KeyUsage DigitalSignature\b(?!\s*,)/);
  assert.match(script, /\$ekuValues\.Count -ne 1/);

  assert.match(buildScript, /Assert-CodeSigningOnlyCert/);
  assert.match(buildScript, /1\.3\.6\.1\.5\.5\.7\.3\.3/);
  assert.match(buildScript, /1\.3\.6\.1\.5\.5\.7\.3\.1/);

  assert.match(workflow, /WINDOWS_VDD_CERT_PFX_B64/);
  assert.match(workflow, /WINDOWS_VDD_CERT_PASSWORD/);
  assert.match(workflow, /1\.3\.6\.1\.5\.5\.7\.3\.3/);
});
