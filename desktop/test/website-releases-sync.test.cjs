const assert = require('node:assert/strict');
const { spawnSync } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const repoRoot = path.resolve(__dirname, '..', '..');
const scriptPath = path.join(repoRoot, 'scripts', 'sync-website-releases.mjs');
const jsonPath = path.join(repoRoot, 'website', 'releases.json');
const jsPath = path.join(repoRoot, 'website', 'releases.js');

async function loadSyncModule() {
  return import(`file://${scriptPath}`);
}

function readJsonClone() {
  return JSON.parse(fs.readFileSync(jsonPath, 'utf8'));
}

function evaluateReleasesJs(source) {
  const sandbox = { window: {} };
  vm.runInNewContext(source, sandbox);
  return JSON.parse(JSON.stringify(sandbox.window.SIDELANTERN_RELEASE));
}

test('website/releases.json is valid and matches website/releases.js byte-for-byte', async () => {
  const { validateReleasesMetadata, renderReleasesJs, syncWebsiteReleases } = await loadSyncModule();
  const data = readJsonClone();

  assert.deepEqual(validateReleasesMetadata(data), []);
  assert.equal(renderReleasesJs(data), fs.readFileSync(jsPath, 'utf8').replace(/\r\n/g, '\n'));

  const result = syncWebsiteReleases({ jsonPath, jsPath, check: true });
  assert.equal(result.ok, true);
  assert.equal(result.inSync, true);
  assert.deepEqual(result.errors, []);

  const cli = spawnSync(process.execPath, [scriptPath, '--check'], { encoding: 'utf8' });
  assert.equal(cli.status, 0, cli.stderr || cli.stdout);
});

test('generated website/releases.js preserves full window.SIDELANTERN_RELEASE contract for website/app.js', async () => {
  const { renderReleasesJs } = await loadSyncModule();
  const data = readJsonClone();
  const generated = evaluateReleasesJs(renderReleasesJs(data));
  const current = evaluateReleasesJs(fs.readFileSync(jsPath, 'utf8'));

  assert.deepEqual(generated, current);
  for (const key of ['version', 'releaseDate', 'repoUrl', 'releasesUrl', 'allReleasesUrl', 'checksumsUrl', 'platforms']) {
    assert.ok(generated[key], `missing top-level key ${key}`);
  }
  for (const platformKey of ['macos', 'windows', 'linux', 'ios', 'android']) {
    const p = generated.platforms[platformKey];
    assert.ok(p, `missing platform ${platformKey}`);
    for (const field of ['id', 'name', 'badgeZh', 'badgeEn', 'requirementZh', 'requirementEn', 'filename', 'size', 'url', 'noteZh', 'noteEn']) {
      assert.ok(typeof p[field] === 'string' && p[field].length > 0, `missing ${platformKey}.${field}`);
    }
  }
  assert.deepEqual(Object.keys(generated.platforms), ['macos', 'windows', 'linux', 'ios', 'android']);
  assert.ok(generated.platforms.ios.secondaryUrl.startsWith('https://dl.sidelantern.com/'));
  assert.ok(generated.platforms.ios.secondaryLabelZh.length > 0);
  assert.ok(generated.platforms.ios.secondaryLabelEn.length > 0);
});

function makeLinuxPlatformEntry(overrides = {}) {
  const filename = overrides.filename ?? 'SideLantern-0.0.6-rc.7-linux-x86_64-AppImage.zip';
  const tag = overrides.tag ?? 'v0.0.6-rc.7';
  const version = overrides.version ?? '0.0.6-rc.7';
  return {
    version,
    channel: 'prerelease',
    tag,
    publishedAt: '2026-12-31T00:00:00Z',
    filename,
    url: `https://dl.sidelantern.com/${tag}/${filename}`,
    fallbackUrl: `https://github.com/Xu-Perry/SideLantern/releases/download/${tag}/${filename}`,
    sha256: 'a'.repeat(64),
    sizeBytes: 62000000,
    minOs: 'SteamOS 3.5+ / glibc 2.35+',
    notes: {
      zh: ['新增 Steam Deck / Linux 掌机与桌面客户端（AppImage），支持大屏手柄模式。'],
      en: ['Added Steam Deck / Linux client (AppImage) with Big-Picture gamepad mode.']
    },
    website: {
      key: 'linux',
      name: 'Steam Deck / Linux',
      badgeZh: '免安装 AppImage · x64',
      badgeEn: 'Portable AppImage · x64',
      requirementZh: 'SteamOS 3.5+ / glibc 2.35+',
      requirementEn: 'SteamOS 3.5+ / glibc 2.35+',
      size: '59 MB',
      noteZh: '客户端，含大屏手柄模式与硬解',
      noteEn: 'Client with Big-Picture mode & VA-API'
    },
    ...overrides
  };
}

test('optional 5th platform linux-x64 validates and renders platforms.linux for .zip, .AppImage.zip, and .AppImage', async () => {
  const { validateReleasesMetadata, renderReleasesJs, syncWebsiteReleases } = await loadSyncModule();

  const filenames = [
    'SideLantern-0.0.6-rc.7-linux-x86_64-AppImage.zip',
    'SideLantern-0.0.6-rc.7-linux-x86_64.AppImage.zip',
    'SideLantern-0.0.6-rc.7-linux-x86_64.AppImage'
  ];

  for (const filename of filenames) {
    const sample = readJsonClone();
    sample.platforms['linux-x64'] = makeLinuxPlatformEntry({ filename });
    assert.deepEqual(validateReleasesMetadata(sample), [], `expected valid linux-x64 for ${filename}`);

    const rendered = evaluateReleasesJs(renderReleasesJs(sample));
    assert.deepEqual(Object.keys(rendered.platforms), ['macos', 'windows', 'linux', 'ios', 'android']);
    assert.equal(rendered.platforms.linux.id, 'linux');
    assert.equal(rendered.platforms.linux.name, 'Steam Deck / Linux');
    assert.equal(rendered.platforms.linux.filename, filename);
    assert.equal(rendered.platforms.linux.url, `https://dl.sidelantern.com/v0.0.6-rc.7/${filename}`);
    assert.equal(rendered.platforms.linux.size, '59 MB');
    for (const field of ['id', 'name', 'badgeZh', 'badgeEn', 'requirementZh', 'requirementEn', 'filename', 'size', 'url', 'noteZh', 'noteEn']) {
      assert.ok(typeof rendered.platforms.linux[field] === 'string' && rendered.platforms.linux[field].length > 0, `missing linux.${field}`);
    }
  }

  // minOs is optional on linux-x64.
  const withoutMinOs = readJsonClone();
  const linuxNoMinOs = makeLinuxPlatformEntry();
  delete linuxNoMinOs.minOs;
  withoutMinOs.platforms['linux-x64'] = linuxNoMinOs;
  assert.deepEqual(validateReleasesMetadata(withoutMinOs), []);

  // End-to-end sync check with 5-platform metadata in temp directory.
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'sl-releases-linux-'));
  try {
    const tmpJson = path.join(tmpDir, 'releases.json');
    const tmpJs = path.join(tmpDir, 'releases.js');
    const sample5 = readJsonClone();
    sample5.platforms['linux-x64'] = makeLinuxPlatformEntry();
    fs.writeFileSync(tmpJson, JSON.stringify(sample5, null, 2), 'utf8');

    const wrote = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: false });
    assert.equal(wrote.ok, true);
    assert.equal(wrote.wrote, true);
    const verified = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: true });
    assert.equal(verified.ok, true);
    assert.equal(verified.inSync, true);
    assert.equal(evaluateReleasesJs(fs.readFileSync(tmpJs, 'utf8')).platforms.linux.id, 'linux');
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test('validator rejects insecure or non-allowlisted URLs and path traversal', async () => {
  const { validateReleasesMetadata } = await loadSyncModule();

  const cases = [
    (d) => { d.platforms['windows-x64'].url = d.platforms['windows-x64'].url.replace('https://', 'http://'); },
    (d) => { d.platforms['macos-arm64'].url = 'https://evil.example.com/v0.0.5-rc.7/SideLantern-0.0.5-rc.7-arm64.dmg'; },
    (d) => { d.platforms['macos-arm64'].url = 'https://dl.sidelantern.com/other/SideLantern-0.0.5-rc.7-arm64.dmg'; },
    (d) => { d.platforms['android-apk'].fallbackUrl = 'https://github.com/other/repo/releases/download/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-android.apk'; },
    (d) => { d.platforms['windows-x64'].url = 'https://user:pass@dl.sidelantern.com/v0.0.5-rc.7/SideLantern-0.0.5-rc.7-win-x64-setup.exe'; },
    (d) => { d.platforms['windows-x64'].url = 'https://dl.sidelantern.com:8443/v0.0.5-rc.7/SideLantern-0.0.5-rc.7-win-x64-setup.exe'; },
    (d) => { d.platforms['android-apk'].filename = '../SideLantern-0.0.5-rc.8-android.apk'; },
    (d) => { d.platforms['ios-testflight'].testflightUrl = 'https://example.com/join/xTmRE2n1'; },
    (d) => { d.platforms['ios-testflight'].testflightUrl = 'https://testflight.apple.com/join/xTmRE2n1/extra'; },
    (d) => { d.platforms['ios-testflight'].testflightUrl = 'https://testflight.apple.com/join/xTmRE2n1/'; },
    (d) => { d.platforms['ios-testflight'].testflightUrl = 'https://testflight.apple.com/join/abc-def'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.7/SideLantern-0.0.5-rc.8-ios-unsigned.ipa'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/sub/SideLantern-0.0.5-rc.8-ios-unsigned.ipa'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-ios-unsigned.ipa/'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/../SideLantern-0.0.5-rc.8-ios-unsigned.ipa'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/%2e%2e/SideLantern-0.0.5-rc.8-ios-unsigned.ipa'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-ios-unsigned.zip'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaFallbackUrl = 'https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/other.ipa'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaFallbackUrl = 'https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.7/SideLantern-0.0.5-rc.8-ios-unsigned.ipa'; },
    (d) => { d.checksumsUrl = 'https://dl.sidelantern.com/v0.0.5-rc.8/SHA256SUMS.txt?foo=bar'; }
  ];

  for (const mutate of cases) {
    const sample = readJsonClone();
    mutate(sample);
    assert.ok(validateReleasesMetadata(sample).length > 0, `expected failure for ${mutate.toString()}`);
  }
});

test('validator rejects malformed hashes, sizes, version numbers, channels, and notes', async () => {
  const { validateReleasesMetadata } = await loadSyncModule();

  const cases = [
    (d) => { d.schemaVersion = 2; },
    (d) => { d.platforms['macos-arm64'].sha256 = d.platforms['macos-arm64'].sha256.toUpperCase(); },
    (d) => { d.platforms['windows-x64'].sha256 = 'deadbeef'; },
    (d) => { d.platforms['ios-testflight'].unsignedIpaSha256 = 'z'.repeat(64); },
    (d) => { d.platforms['android-apk'].sizeBytes = 0; },
    (d) => { d.platforms['android-apk'].sizeBytes = 123.5; },
    (d) => { d.platforms['android-apk'].versionCode = 0; },
    (d) => { d.platforms['android-apk'].minSdk = -1; },
    (d) => { d.platforms['ios-testflight'].buildNumber = 0; },
    (d) => { d.platforms['macos-arm64'].channel = 'beta'; },
    (d) => { d.platforms['macos-arm64'].channel = 'stable'; },
    (d) => { d.platforms['macos-arm64'].tag = 'v0.0.5-rc.10'; },
    (d) => { d.platforms['ios-testflight'].channel = 'stable'; },
    (d) => { d.platforms['ios-testflight'].tag = 'v0.0.5-rc.10'; },
    (d) => { d.platforms['freebsd-x64'] = { ...d.platforms['macos-arm64'] }; },
    (d) => { d.platforms['linux-x64'] = null; },
    (d) => { d.platforms['linux-x64'] = { ...d.platforms['macos-arm64'] }; },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ filename: 'SideLantern-0.0.6-rc.7-linux-x86_64.tar.gz' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ filename: 'SideLantern-0.0.6-rc.7-linux-x86_64.dmg' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ filename: '../SideLantern-0.0.6-rc.7-linux-x86_64.zip' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ minOs: '' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ minOs: null }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ sha256: 'bad' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ url: 'https://evil.example.com/v0.0.6-rc.7/SideLantern-0.0.6-rc.7-linux-x86_64-AppImage.zip' }); },
    (d) => { d.platforms['linux-x64'] = makeLinuxPlatformEntry({ channel: 'stable' }); },
    (d) => {
      const entry = makeLinuxPlatformEntry();
      entry.website.key = 'steamdeck';
      d.platforms['linux-x64'] = entry;
    },
    (d) => { d.platforms['macos-arm64'].notes.zh = []; },
    (d) => { d.platforms['windows-x64'].notes.en = ['']; },
    (d) => { d.releaseDate = '2026-02-30'; }
  ];

  for (const mutate of cases) {
    const sample = readJsonClone();
    mutate(sample);
    assert.ok(validateReleasesMetadata(sample).length > 0, `expected failure for ${mutate.toString()}`);
  }
});

test('syncWebsiteReleases detects drift in --check mode and writes updated releases.js otherwise', async () => {
  const { syncWebsiteReleases } = await loadSyncModule();
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'sl-releases-sync-'));
  try {
    const tmpJson = path.join(tmpDir, 'releases.json');
    const tmpJs = path.join(tmpDir, 'releases.js');
    fs.copyFileSync(jsonPath, tmpJson);
    fs.writeFileSync(tmpJs, 'window.SIDELANTERN_RELEASE = {};\n', 'utf8');

    const drift = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: true });
    assert.equal(drift.ok, false);
    assert.equal(drift.inSync, false);
    assert.equal(drift.wrote, false);

    const updated = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: false });
    assert.equal(updated.ok, true);
    assert.equal(updated.wrote, true);
    assert.equal(fs.readFileSync(tmpJs, 'utf8').replace(/\r\n/g, '\n'), fs.readFileSync(jsPath, 'utf8').replace(/\r\n/g, '\n'));

    const verified = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: true });
    assert.equal(verified.ok, true);
    assert.equal(verified.inSync, true);
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test('syncWebsiteReleases normalizes CRLF in --check mode while still detecting content drift', async () => {
  const { renderReleasesJs, syncWebsiteReleases } = await loadSyncModule();
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'sl-releases-crlf-'));
  try {
    const tmpJson = path.join(tmpDir, 'releases.json');
    const tmpJs = path.join(tmpDir, 'releases.js');
    fs.copyFileSync(jsonPath, tmpJson);

    const expectedLf = renderReleasesJs(readJsonClone());
    const expectedCrlf = expectedLf.replace(/\n/g, '\r\n');
    assert.notEqual(expectedCrlf, expectedLf);

    fs.writeFileSync(tmpJs, expectedCrlf, 'utf8');
    const crlfCheck = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: true });
    assert.equal(crlfCheck.ok, true);
    assert.equal(crlfCheck.inSync, true);
    assert.equal(crlfCheck.wrote, false);
    assert.deepEqual(crlfCheck.errors, []);

    const crlfDrifted = expectedCrlf.replace(
      'window.SIDELANTERN_RELEASE = {',
      'window.SIDELANTERN_RELEASE = { /* drift */'
    );
    assert.notEqual(crlfDrifted, expectedCrlf);
    fs.writeFileSync(tmpJs, crlfDrifted, 'utf8');
    const driftCheck = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: true });
    assert.equal(driftCheck.ok, false);
    assert.equal(driftCheck.inSync, false);
    assert.equal(driftCheck.wrote, false);
    assert.ok(driftCheck.errors.length > 0);

    const rewrite = syncWebsiteReleases({ jsonPath: tmpJson, jsPath: tmpJs, check: false });
    assert.equal(rewrite.ok, true);
    assert.equal(rewrite.wrote, true);
    assert.equal(fs.readFileSync(tmpJs, 'utf8'), expectedLf);
    assert.equal(fs.readFileSync(tmpJs, 'utf8').includes('\r\n'), false);
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
});

test('CLI rejects unknown flags with non-zero exit code', () => {
  for (const flag of ['--chekc', '--dry-run', 'unexpected']) {
    const cli = spawnSync(process.execPath, [scriptPath, flag], { encoding: 'utf8' });
    assert.notEqual(cli.status, 0, `expected non-zero exit for ${flag}`);
    assert.match(cli.stderr, /Unknown argument/i);
    assert.match(cli.stderr, /Usage:/i);
  }
});
