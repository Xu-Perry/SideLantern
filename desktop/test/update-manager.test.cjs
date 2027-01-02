const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const { EventEmitter } = require('node:events');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');

const {
  CHECK_THROTTLE_MS,
  MAX_METADATA_BYTES,
  OFFICIAL_DOWNLOAD_PAGE,
  STALE_FILE_MAX_AGE_MS,
  cleanupUpdatesDirectory,
  compareOsVersions,
  compareSemver,
  createElectronNetFetch,
  createUpdateManager,
  fetchWithValidatedRedirects,
  getChannelForVersion,
  isSafeFilename,
  parseSemver,
  readBoundedText,
  resolvePlatformKey,
  shouldOfferUpdate,
  validateAllowedUrl,
  validatePlatformMetadata
} = require('../lib/update-manager.cjs');

function sha256Hex(buffer) {
  return crypto.createHash('sha256').update(buffer).digest('hex');
}

function makeResponse({ status = 200, body = '', headers = {}, type = 'basic' } = {}) {
  const headerMap = new Map(
    Object.entries(headers).map(([k, v]) => [k.toLowerCase(), String(v)])
  );
  const bytes = Buffer.isBuffer(body) ? body : Buffer.from(body);
  let consumed = false;
  const stream = new ReadableStream({
    pull(controller) {
      if (consumed) {
        controller.close();
        return;
      }
      consumed = true;
      if (bytes.byteLength > 0) controller.enqueue(bytes);
      controller.close();
    }
  });
  return {
    ok: status >= 200 && status < 300,
    status,
    type,
    headers: {
      get: (name) => headerMap.get(String(name).toLowerCase()) ?? null
    },
    body: stream,
    async arrayBuffer() {
      return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
    }
  };
}

function makeChunkedResponse({ chunks, headers = {}, status = 200, onPull } = {}) {
  const headerMap = new Map(
    Object.entries(headers).map(([k, v]) => [k.toLowerCase(), String(v)])
  );
  let index = 0;
  const stream = new ReadableStream({
    async pull(controller) {
      if (onPull) await onPull(index, controller);
      if (index >= chunks.length) {
        controller.close();
        return;
      }
      const chunk = chunks[index];
      index += 1;
      controller.enqueue(Buffer.isBuffer(chunk) ? chunk : Buffer.from(chunk));
    }
  });
  return {
    ok: status >= 200 && status < 300,
    status,
    type: 'basic',
    headers: {
      get: (name) => headerMap.get(String(name).toLowerCase()) ?? null
    },
    body: stream
  };
}

function makeMetadata({
  version = '0.0.5-rc.8',
  platformKey = 'macos-arm64',
  filename = platformKey === 'windows-x64'
    ? `SideLantern-${version}-win-x64-setup.exe`
    : `SideLantern-${version}-arm64.dmg`,
  sha256 = 'a'.repeat(64),
  sizeBytes = 1024,
  minOs = platformKey === 'windows-x64' ? '10.0.19041' : '15.0',
  url = `https://dl.sidelantern.com/v${version}/${filename}`,
  fallbackUrl = `https://github.com/Xu-Perry/SideLantern/releases/download/v${version}/${filename}`,
  notes = { zh: ['修复若干问题。'], en: ['Bug fixes.'] }
} = {}) {
  return {
    schemaVersion: 1,
    updatedAt: '2026-12-25T03:23:25Z',
    latestTag: `v${version}`,
    releaseDate: '2026-12-25',
    repoUrl: 'https://github.com/Xu-Perry/SideLantern',
    checksumsUrl: `https://dl.sidelantern.com/v${version}/SHA256SUMS.txt`,
    platforms: {
      [platformKey]: {
        version,
        channel: version.includes('-') ? 'prerelease' : 'stable',
        tag: `v${version}`,
        publishedAt: '2026-12-25T03:23:25Z',
        filename,
        url,
        fallbackUrl,
        sha256,
        sizeBytes,
        minOs,
        notes
      }
    }
  };
}

async function withTempDir(fn) {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'sl-updater-test-'));
  try {
    await fn(dir);
  } finally {
    await fs.rm(dir, { recursive: true, force: true });
  }
}

test('resolvePlatformKey supports darwin/arm64 and win32/x64 only', () => {
  assert.equal(resolvePlatformKey('darwin', 'arm64'), 'macos-arm64');
  assert.equal(resolvePlatformKey('win32', 'x64'), 'windows-x64');
  assert.equal(resolvePlatformKey('darwin', 'x64'), null);
  assert.equal(resolvePlatformKey('win32', 'arm64'), null);
  assert.equal(resolvePlatformKey('linux', 'x64'), null);
});

test('parseSemver and compareSemver handle numeric -rc.N and stable precedence', () => {
  assert.deepEqual(parseSemver('v0.0.5-rc.10+build.42'), {
    major: 0,
    minor: 0,
    patch: 5,
    prerelease: ['rc', '10'],
    raw: '0.0.5-rc.10'
  });
  assert.equal(parseSemver('not-a-version'), null);
  assert.equal(parseSemver(''), null);

  assert.equal(compareSemver('0.0.5-rc.10', '0.0.5-rc.9'), 1);
  assert.equal(compareSemver('0.0.5-rc.9', '0.0.5-rc.10'), -1);
  assert.equal(compareSemver('0.0.5', '0.0.5-rc.99'), 1);
  assert.equal(compareSemver('0.0.5-rc.99', '0.0.5'), -1);
  assert.equal(compareSemver('0.0.5-alpha.1', '0.0.5-rc.1'), -1);
  assert.equal(compareSemver('0.0.5-1', '0.0.5-alpha'), -1);
  assert.equal(compareSemver('0.0.5-rc.1', '0.0.5-rc.1.0'), -1);
  assert.equal(compareSemver('v0.0.5-rc.7', '0.0.5-rc.7'), 0);
  assert.equal(compareSemver('1.0.0', '0.9.9'), 1);
  assert.equal(getChannelForVersion('0.0.5-rc.7'), 'prerelease');
  assert.equal(getChannelForVersion('0.0.5'), 'stable');
  assert.throws(() => compareSemver('invalid', '0.0.5'), /SemVer/);
});

test('compareOsVersions compares dotted numeric versions', () => {
  assert.equal(compareOsVersions('15.2', '15.0'), 1);
  assert.equal(compareOsVersions('15.0.0', '15.0'), 0);
  assert.equal(compareOsVersions('14.7', '15.0'), -1);
  assert.equal(compareOsVersions('10.0.22621', '10.0.19041'), 1);
  assert.equal(compareOsVersions('10.0.17763', '10.0.19041'), -1);
  assert.equal(compareOsVersions('unknown', '15.0'), null);
});

test('shouldOfferUpdate enforces channel, minOs, ignoredVersion, and manual override', () => {
  const rc8 = validatePlatformMetadata(makeMetadata({ version: '0.0.5-rc.8' }), 'macos-arm64');
  const stable005 = validatePlatformMetadata(makeMetadata({ version: '0.0.5' }), 'macos-arm64');
  const stable006 = validatePlatformMetadata(makeMetadata({ version: '0.0.6' }), 'macos-arm64');

  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.7', candidate: rc8, osVersion: '15.1' }),
    { available: true, reason: 'update_available' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.7', candidate: stable005, osVersion: '15.1' }),
    { available: true, reason: 'update_available' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5', candidate: rc8, osVersion: '15.1' }),
    { available: false, reason: 'channel_mismatch' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5', candidate: stable006, osVersion: '15.1' }),
    { available: true, reason: 'update_available' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.8', candidate: rc8, osVersion: '15.1' }),
    { available: false, reason: 'up_to_date' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.7', candidate: rc8, osVersion: '14.7' }),
    { available: false, reason: 'os_unsupported' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.7', candidate: rc8, osVersion: '15.1', ignoredVersion: '0.0.5-rc.8', manual: false }),
    { available: false, reason: 'ignored' }
  );
  assert.deepEqual(
    shouldOfferUpdate({ currentVersion: '0.0.5-rc.7', candidate: rc8, osVersion: '15.1', ignoredVersion: '0.0.5-rc.8', manual: true }),
    { available: true, reason: 'update_available' }
  );
});

test('validateAllowedUrl enforces strict HTTPS allowlist and blocks traversal/spoofing', () => {
  assert.ok(validateAllowedUrl('https://sidelantern.com/releases.json', { purpose: 'metadata' }));
  assert.ok(validateAllowedUrl('https://dl.sidelantern.com/releases.json', { purpose: 'metadata' }));
  assert.throws(() => validateAllowedUrl('http://sidelantern.com/releases.json', { purpose: 'metadata' }), /HTTPS/);
  assert.throws(() => validateAllowedUrl('https://sidelantern.com/releases.json?x=1', { purpose: 'metadata' }), /query/);
  assert.throws(() => validateAllowedUrl('https://evil.com/releases.json', { purpose: 'metadata' }), /disallowed/);

  assert.ok(validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-arm64.dmg'));
  assert.ok(validateAllowedUrl('https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-arm64.dmg'));
  assert.ok(validateAllowedUrl('https://objects.githubusercontent.com/github-production-release-asset/123?X-Amz-Signature=abc'));
  assert.ok(validateAllowedUrl('https://release-assets.githubusercontent.com/assets/456?sig=xyz'));

  assert.throws(() => validateAllowedUrl('http://dl.sidelantern.com/v0.0.5-rc.8/app.dmg'), /HTTPS/);
  assert.throws(() => validateAllowedUrl('https://user:pass@dl.sidelantern.com/v0.0.5-rc.8/app.dmg'), /credentials/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com:8443/v0.0.5-rc.8/app.dmg'), /port/);
  assert.throws(() => validateAllowedUrl('https://evil-dl.sidelantern.com/v0.0.5-rc.8/app.dmg'), /disallowed/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/other/app.dmg'), /disallowed/);
  assert.throws(() => validateAllowedUrl('https://github.com/OtherUser/SideLantern/releases/download/v1.0.0/a.dmg'), /disallowed/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/%2e%2e/secret'), /traversal/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/app.dmg#frag'), /fragment/);
});

test('fetchWithValidatedRedirects validates every hop and enforces maxRedirects', async () => {
  const seen = [];
  const validFetch = async (url, init) => {
    seen.push({ url, redirect: init.redirect });
    if (seen.length === 1) {
      return makeResponse({
        status: 302,
        headers: { location: 'https://objects.githubusercontent.com/asset/1?sig=ok' }
      });
    }
    return makeResponse({ status: 200, body: 'ok' });
  };
  const { response, finalUrl } = await fetchWithValidatedRedirects(
    'https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/app.dmg',
    { fetchFn: validFetch, purpose: 'download' }
  );
  assert.equal(response.status, 200);
  assert.equal(finalUrl, 'https://objects.githubusercontent.com/asset/1?sig=ok');
  assert.equal(seen[0].redirect, 'manual');

  const spoofFetch = async () => makeResponse({
    status: 302,
    headers: { location: 'https://evil.example.com/payload.dmg' }
  });
  await assert.rejects(
    () => fetchWithValidatedRedirects('https://dl.sidelantern.com/v0.0.5-rc.8/app.dmg', { fetchFn: spoofFetch }),
    (err) => err.code === 'url_blocked'
  );

  const downgradeFetch = async () => makeResponse({
    status: 301,
    headers: { location: 'http://objects.githubusercontent.com/asset/1' }
  });
  await assert.rejects(
    () => fetchWithValidatedRedirects('https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/app.dmg', { fetchFn: downgradeFetch }),
    (err) => err.code === 'url_blocked'
  );

  const loopFetch = async () => makeResponse({
    status: 307,
    headers: { location: 'https://dl.sidelantern.com/v0.0.5-rc.8/app.dmg' }
  });
  await assert.rejects(
    () => fetchWithValidatedRedirects('https://dl.sidelantern.com/v0.0.5-rc.8/app.dmg', { fetchFn: loopFetch, maxRedirects: 2 }),
    (err) => err.code === 'too_many_redirects'
  );

  const opaqueFetch = async () => makeResponse({ status: 0, type: 'opaqueredirect' });
  await assert.rejects(
    () => fetchWithValidatedRedirects('https://dl.sidelantern.com/v0.0.5-rc.8/app.dmg', { fetchFn: opaqueFetch }),
    (err) => err.code === 'url_blocked'
  );
});

test('readBoundedText enforces metadata size cap on header and streaming body', async () => {
  const ok = makeResponse({ body: JSON.stringify({ hello: 'world' }) });
  assert.equal(await readBoundedText(ok, 100), '{"hello":"world"}');

  const bigHeader = makeResponse({ body: 'hi', headers: { 'content-length': MAX_METADATA_BYTES + 1 } });
  await assert.rejects(() => readBoundedText(bigHeader, MAX_METADATA_BYTES), (err) => err.code === 'metadata_too_large');

  const bigStream = makeChunkedResponse({ chunks: [Buffer.alloc(60), Buffer.alloc(60)] });
  await assert.rejects(() => readBoundedText(bigStream, 100), (err) => err.code === 'metadata_too_large');
});

test('validatePlatformMetadata accepts real website/releases.json and rejects bad fields', async () => {
  const realPath = path.join(__dirname, '..', '..', 'website', 'releases.json');
  const realData = JSON.parse(await fs.readFile(realPath, 'utf8'));
  const mac = validatePlatformMetadata(realData, 'macos-arm64');
  const win = validatePlatformMetadata(realData, 'windows-x64');
  const macTagVersion = String(realData.platforms['macos-arm64'].tag || '').replace(/^v/, '');
  const winTagVersion = String(realData.platforms['windows-x64'].tag || '').replace(/^v/, '');
  assert.equal(mac.version, realData.platforms['macos-arm64'].version);
  assert.equal(win.version, realData.platforms['windows-x64'].version);
  if (macTagVersion) {
    assert.equal(mac.version, macTagVersion);
  }
  if (winTagVersion) {
    assert.equal(win.version, winTagVersion);
  }
  assert.ok(mac.filename.endsWith('.dmg'));
  assert.ok(win.filename.endsWith('.exe'));

  assert.throws(() => validatePlatformMetadata({ ...makeMetadata(), schemaVersion: 2 }, 'macos-arm64'), /schemaVersion/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ sha256: 'BAD' }), 'macos-arm64'), /sha256/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ sizeBytes: 0 }), 'macos-arm64'), /sizeBytes/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ filename: '../evil.dmg' }), 'macos-arm64'), /filename/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ filename: 'SideLantern-0.0.5-rc.8.sh' }), 'macos-arm64'), /filename/);
  assert.equal(isSafeFilename('SideLantern-0.0.5-rc.8-arm64.dmg'), true);
  assert.equal(isSafeFilename('../a.dmg'), false);
});

test('cleanupUpdatesDirectory prunes .part, outdated installers, and aged files', async () => {
  await withTempDir(async (dir) => {
    const nowMs = Date.UTC(2026, 11, 25);
    const files = [
      'SideLantern-0.0.5-rc.8-arm64.dmg.part',
      'SideLantern-0.0.5-rc.7-arm64.dmg',
      'SideLantern-0.0.5-rc.6-arm64.dmg',
      'SideLantern-0.0.5-rc.8-arm64.dmg',
      'old-artifact.dmg'
    ];
    for (const name of files) {
      await fs.writeFile(path.join(dir, name), 'x');
    }
    const oldTime = new Date(nowMs - STALE_FILE_MAX_AGE_MS - 1000);
    await fs.utimes(path.join(dir, 'old-artifact.dmg'), oldTime, oldTime);

    const removed = await cleanupUpdatesDirectory({
      updatesDir: dir,
      currentVersion: '0.0.5-rc.7',
      now: nowMs
    });
    assert.deepEqual(removed.sort(), [
      'SideLantern-0.0.5-rc.6-arm64.dmg',
      'SideLantern-0.0.5-rc.7-arm64.dmg',
      'SideLantern-0.0.5-rc.8-arm64.dmg.part',
      'old-artifact.dmg'
    ]);
    const remaining = await fs.readdir(dir);
    assert.deepEqual(remaining, ['SideLantern-0.0.5-rc.8-arm64.dmg']);
  });
});

test('updateManager checks with fallback, persists state, enforces 24h throttle and ignoredVersion', async () => {
  await withTempDir(async (dataDir) => {
    let clock = 1_000_000;
    const requestedUrls = [];
    let currentRemoteVersion = '0.0.5-rc.8';
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.2',
      now: () => clock,
      fetchFn: async (url) => {
        requestedUrls.push(url);
        if (url === 'https://sidelantern.com/releases.json') {
          throw new Error('network down');
        }
        return makeResponse({
          body: JSON.stringify(makeMetadata({ version: currentRemoteVersion, platformKey: 'macos-arm64' }))
        });
      }
    });

    await manager.init();
    const first = await manager.checkForUpdates({ manual: false });
    assert.equal(first.phase, 'available');
    assert.equal(first.silentDiscovery, true);
    assert.equal(first.available.version, '0.0.5-rc.8');
    assert.deepEqual(requestedUrls, [
      'https://sidelantern.com/releases.json',
      'https://dl.sidelantern.com/releases.json'
    ]);

    // Throttle blocks silent re-check within 24h.
    requestedUrls.length = 0;
    clock += 1000;
    await manager.checkForUpdates({ manual: false });
    assert.equal(requestedUrls.length, 0);

    // Ignore version persists to update-state.json.
    await manager.ignoreVersion('0.0.5-rc.8');
    const saved = JSON.parse(await fs.readFile(path.join(dataDir, 'update-state.json'), 'utf8'));
    assert.equal(saved.ignoredVersion, '0.0.5-rc.8');

    // Manual check bypasses throttle AND ignoredVersion.
    const manualRes = await manager.checkForUpdates({ manual: true });
    assert.equal(manualRes.phase, 'available');
    assert.equal(manualRes.silentDiscovery, false);

    // After 24h, silent check skips ignored version.
    clock += CHECK_THROTTLE_MS + 1000;
    const ignoredRes = await manager.checkForUpdates({ manual: false });
    assert.equal(ignoredRes.phase, 'idle');

    // Newer version automatically clears ignoredVersion.
    clock += CHECK_THROTTLE_MS + 1000;
    currentRemoteVersion = '0.0.5-rc.9';
    const newerRes = await manager.checkForUpdates({ manual: false });
    assert.equal(newerRes.phase, 'available');
    assert.equal(newerRes.available.version, '0.0.5-rc.9');
    assert.equal(newerRes.ignoredVersion, '');
  });
});

test('updateManager skips silent check when streaming is active or unpackaged', async () => {
  await withTempDir(async (dataDir) => {
    let fetchCount = 0;
    let hostSessions = 1;
    let playerActive = false;
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'win32',
      arch: 'x64',
      packaged: true,
      getHostSessionCount: async () => hostSessions,
      isPlayerActive: () => playerActive,
      fetchFn: async () => {
        fetchCount += 1;
        return makeResponse({ body: JSON.stringify(makeMetadata({ platformKey: 'windows-x64' })) });
      }
    });
    await manager.init();
    await manager.checkForUpdates({ manual: false });
    assert.equal(fetchCount, 0);

    hostSessions = 0;
    playerActive = true;
    await manager.checkForUpdates({ manual: false });
    assert.equal(fetchCount, 0);

    const devManager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'win32',
      arch: 'x64',
      packaged: false,
      fetchFn: async () => {
        fetchCount += 1;
        return makeResponse({ body: JSON.stringify(makeMetadata({ platformKey: 'windows-x64' })) });
      }
    });
    await devManager.init();
    await devManager.checkForUpdates({ manual: false });
    assert.equal(fetchCount, 0);
  });
});

test('updateManager downloads with progress, verifies SHA-256, and deletes corrupt files', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.from('SideLantern fake installer payload 1234567890');
    const validSha = sha256Hex(payload);
    const updatesDir = path.join(dataDir, 'updates');
    let serveCorrupt = true;
    let failPrimary = false;
    const fetchedUrls = [];
    const openedUrls = [];

    const manager = createUpdateManager({
      dataDir,
      updatesDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.0',
      openExternal: async (url) => { openedUrls.push(url); },
      fetchFn: async (url) => {
        fetchedUrls.push(url);
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              sha256: validSha,
              sizeBytes: payload.byteLength
            }))
          });
        }
        if (failPrimary && url.startsWith('https://dl.sidelantern.com/')) {
          return makeResponse({ status: 503, body: 'unavailable' });
        }
        const data = serveCorrupt
          ? Buffer.from('CORRUPT!    fake installer payload 1234567890')
          : payload;
        assert.equal(data.byteLength, payload.byteLength);
        return makeChunkedResponse({
          chunks: [data.subarray(0, 20), data.subarray(20)],
          headers: { 'content-length': data.byteLength }
        });
      }
    });

    await manager.init();
    await manager.checkForUpdates({ manual: true });

    // Corrupt payload fails SHA-256 and deletes .part file.
    manager.downloadUpdate();
    await manager.waitForDownload();
    const corruptState = manager.getState();
    assert.equal(corruptState.phase, 'error');
    assert.equal(corruptState.error.code, 'sha256_mismatch');
    assert.deepEqual(await fs.readdir(updatesDir), []);

    // Size mismatch also deletes .part file cleanly.
    const sizeMismatchManager = createUpdateManager({
      dataDir: path.join(dataDir, 'size-mismatch'),
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.0',
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              sha256: validSha,
              sizeBytes: payload.byteLength
            }))
          });
        }
        return makeResponse({ body: payload.subarray(0, 10) });
      }
    });
    await sizeMismatchManager.init();
    await sizeMismatchManager.checkForUpdates({ manual: true });
    sizeMismatchManager.downloadUpdate();
    await sizeMismatchManager.waitForDownload();
    assert.equal(sizeMismatchManager.getState().error.code, 'size_mismatch');
    assert.deepEqual(await fs.readdir(path.join(dataDir, 'size-mismatch', 'updates')), []);

    // Open official download page works as recovery action.
    await manager.openDownloadPage();
    assert.deepEqual(openedUrls, [OFFICIAL_DOWNLOAD_PAGE]);

    // Primary HTTP 503 falls back to GitHub Releases and verifies successfully.
    serveCorrupt = false;
    failPrimary = true;
    manager.downloadUpdate();
    await manager.waitForDownload();
    const readyState = manager.getState();
    assert.equal(readyState.phase, 'ready');
    assert.equal(readyState.progress.percent, 100);
    assert.ok(fetchedUrls.some((u) => u.startsWith('https://github.com/Xu-Perry/SideLantern/releases/download/')));
    assert.equal(readyState.downloadedPath, path.join(updatesDir, 'SideLantern-0.0.5-rc.8-arm64.dmg'));
    const written = await fs.readFile(readyState.downloadedPath);
    assert.deepEqual(written, payload);
  });
});

test('updateManager cancels active download and removes .part file', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.alloc(1024, 0x42);
    const updatesDir = path.join(dataDir, 'updates');
    let releaseSecondChunk;
    const manager = createUpdateManager({
      dataDir,
      updatesDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.0',
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              sha256: sha256Hex(payload),
              sizeBytes: payload.byteLength
            }))
          });
        }
        return makeChunkedResponse({
          chunks: [payload.subarray(0, 128), payload.subarray(128)],
          onPull: async (idx) => {
            if (idx === 1) {
              await new Promise((resolve) => { releaseSecondChunk = resolve; });
            }
          }
        });
      }
    });

    await manager.init();
    await manager.checkForUpdates({ manual: true });
    manager.downloadUpdate();
    await new Promise((resolve) => setTimeout(resolve, 25));
    const afterCancel = await manager.cancelDownload();
    releaseSecondChunk?.();
    assert.equal(afterCancel.phase, 'available');
    assert.deepEqual(await fs.readdir(updatesDir), []);
  });
});

test('updateManager guards active streams and handles Windows vs macOS install handoff', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.from('verified-installer-binary');
    const sha = sha256Hex(payload);
    let hostSessions = 1;
    let playerActive = false;
    const openedPaths = [];
    const quitCalls = [];

    const winManager = createUpdateManager({
      dataDir: path.join(dataDir, 'win'),
      currentVersion: '0.0.5-rc.7',
      platform: 'win32',
      arch: 'x64',
      packaged: true,
      getOsVersion: () => '10.0.22621',
      getHostSessionCount: async () => hostSessions,
      isPlayerActive: () => playerActive,
      openPath: async (p) => { openedPaths.push(p); return ''; },
      requestQuit: async (opts) => { quitCalls.push(opts); },
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({ platformKey: 'windows-x64', sha256: sha, sizeBytes: payload.byteLength }))
          });
        }
        return makeResponse({ body: payload });
      }
    });

    await winManager.init();
    await winManager.checkForUpdates({ manual: true });
    winManager.downloadUpdate();
    await winManager.waitForDownload();

    // Blocked when host session active.
    const blockedHost = await winManager.installUpdate();
    assert.equal(blockedHost.ok, false);
    assert.equal(blockedHost.reason, 'stream_active');
    assert.equal(openedPaths.length, 0);

    // Blocked when player active.
    hostSessions = 0;
    playerActive = true;
    const blockedPlayer = await winManager.installUpdate();
    assert.equal(blockedPlayer.ok, false);
    assert.equal(blockedPlayer.reason, 'stream_active');
    assert.equal(openedPaths.length, 0);

    // Passes once streaming ends: launches .exe via openPath then requests graceful quit.
    playerActive = false;
    const winRes = await winManager.installUpdate();
    assert.equal(winRes.ok, true);
    assert.equal(winRes.action, 'launched_installer');
    assert.equal(openedPaths.length, 1);
    assert.ok(openedPaths[0].endsWith('.exe'));
    assert.deepEqual(quitCalls, [{ source: 'updater', force: false }]);

    // macOS path: mounts .dmg via openPath and does NOT auto-quit.
    openedPaths.length = 0;
    quitCalls.length = 0;
    const macManager = createUpdateManager({
      dataDir: path.join(dataDir, 'mac'),
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.2',
      getHostSessionCount: async () => 0,
      isPlayerActive: () => false,
      openPath: async (p) => { openedPaths.push(p); return ''; },
      requestQuit: async (opts) => { quitCalls.push(opts); },
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({ platformKey: 'macos-arm64', sha256: sha, sizeBytes: payload.byteLength }))
          });
        }
        return makeResponse({ body: payload });
      }
    });

    await macManager.init();
    await macManager.checkForUpdates({ manual: true });
    macManager.downloadUpdate();
    await macManager.waitForDownload();

    const macRes = await macManager.installUpdate();
    assert.equal(macRes.ok, true);
    assert.equal(macRes.action, 'mounted_dmg');
    assert.equal(macRes.state.dmgOpened, true);
    assert.equal(openedPaths.length, 1);
    assert.ok(openedPaths[0].endsWith('.dmg'));
    assert.equal(quitCalls.length, 0);

    // Explicit quit button triggers graceful quit.
    const quitRes = await macManager.quitForInstall();
    assert.equal(quitRes.ok, true);
    assert.equal(quitRes.action, 'quitting');
    assert.deepEqual(quitCalls, [{ source: 'updater', force: false }]);
  });
});

test('updateManager reports unsupported platform and blocks install in dev mode', async () => {
  await withTempDir(async (dataDir) => {
    const linuxManager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'linux',
      arch: 'x64',
      packaged: true
    });
    const linuxState = await linuxManager.init();
    assert.equal(linuxState.supported, false);
    assert.equal(linuxState.phase, 'unsupported');

    const payload = Buffer.from('dev-check-payload');
    const devManager = createUpdateManager({
      dataDir: path.join(dataDir, 'dev'),
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: false,
      getOsVersion: () => '15.2',
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({ platformKey: 'macos-arm64', sha256: sha256Hex(payload), sizeBytes: payload.byteLength }))
          });
        }
        return makeResponse({ body: payload });
      }
    });
    await devManager.init();
    await devManager.checkForUpdates({ manual: true });
    devManager.downloadUpdate();
    await devManager.waitForDownload();
    const res = await devManager.installUpdate();
    assert.equal(res.ok, false);
    assert.equal(res.reason, 'dev_mode');
  });
});

test('primary download stall aborts only that attempt and falls back to fallbackUrl', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.from('fallback-after-stall-payload');
    const seenUrls = [];
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      stallTimeoutMs: 40,
      getOsVersion: () => '15.2',
      fetchFn: async (url, init) => {
        seenUrls.push(url);
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              sha256: sha256Hex(payload),
              sizeBytes: payload.byteLength
            }))
          });
        }
        if (url.startsWith('https://dl.sidelantern.com/')) {
          // Stall until this attempt's signal aborts.
          await new Promise((_resolve, reject) => {
            init.signal.addEventListener('abort', () => reject(init.signal.reason), { once: true });
          });
        }
        return makeResponse({ body: payload });
      }
    });

    await manager.init();
    await manager.checkForUpdates({ manual: true });
    manager.downloadUpdate();
    await manager.waitForDownload();
    const finalState = manager.getState();
    assert.equal(finalState.phase, 'ready');
    assert.equal(finalState.error, null);
    assert.ok(seenUrls.some((u) => u.startsWith('https://dl.sidelantern.com/v')));
    assert.ok(seenUrls.some((u) => u.startsWith('https://github.com/Xu-Perry/SideLantern/releases/download/')));
    assert.deepEqual(await fs.readFile(finalState.downloadedPath), payload);
  });
});

test('downloadUpdate is blocked when os_unsupported or already ready/installing', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.from('too-new-os-payload');
    let downloadRequests = 0;
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '14.7',
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              minOs: '15.0',
              sha256: sha256Hex(payload),
              sizeBytes: payload.byteLength
            }))
          });
        }
        downloadRequests += 1;
        return makeResponse({ body: payload });
      }
    });

    await manager.init();
    const checkState = await manager.checkForUpdates({ manual: true });
    assert.equal(checkState.phase, 'error');
    assert.equal(checkState.error.code, 'os_unsupported');
    assert.equal(checkState.osUnsupportedMinOs, '15.0');

    const blocked = manager.downloadUpdate();
    await manager.waitForDownload();
    assert.equal(blocked.phase, 'error');
    assert.equal(blocked.error.code, 'os_unsupported');
    assert.equal(downloadRequests, 0);

    // Already-ready manager ignores duplicate downloadUpdate() calls.
    let readyDownloadCalls = 0;
    const readyManager = createUpdateManager({
      dataDir: path.join(dataDir, 'ready'),
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.2',
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'macos-arm64',
              sha256: sha256Hex(payload),
              sizeBytes: payload.byteLength
            }))
          });
        }
        readyDownloadCalls += 1;
        return makeResponse({ body: payload });
      }
    });
    await readyManager.init();
    await readyManager.checkForUpdates({ manual: true });
    readyManager.downloadUpdate();
    await readyManager.waitForDownload();
    assert.equal(readyManager.getState().phase, 'ready');
    assert.equal(readyDownloadCalls, 1);
    readyManager.downloadUpdate();
    await readyManager.waitForDownload();
    assert.equal(readyDownloadCalls, 1);
  });
});

test('createElectronNetFetch exposes manual redirect hops cleanly and streams responses', async () => {
  const events = [];
  const netRequest = ({ url, method, redirect }) => {
    events.push({ url, method, redirect });
    const req = new EventEmitter();
    req.setHeader = () => {};
    req.abort = () => {
      req.aborted = true;
      // Simulate Electron emitting ERR_ABORTED after aborting on redirect.
      process.nextTick(() => req.emit('error', new Error('ERR_ABORTED')));
    };
    req.end = () => {
      process.nextTick(() => {
        if (url.startsWith('https://dl.sidelantern.com/')) {
          req.emit('redirect', 302, 'GET', 'https://objects.githubusercontent.com/asset/99?sig=ok', {
            location: ['https://objects.githubusercontent.com/asset/99?sig=ok']
          });
          return;
        }
        if (url.startsWith('https://github.com/')) {
          req.emit('redirect', 302, 'GET', 'https://evil.example.com/bad.dmg', {});
          return;
        }
        const res = new EventEmitter();
        res.statusCode = 200;
        res.headers = { 'content-length': ['5'] };
        req.emit('response', res);
        process.nextTick(() => {
          res.emit('data', Buffer.from('he'));
          res.emit('data', Buffer.from('llo'));
          res.emit('end');
        });
      });
    };
    return req;
  };

  const fetchFn = createElectronNetFetch({ netRequest });
  const { response, finalUrl } = await fetchWithValidatedRedirects(
    'https://dl.sidelantern.com/v0.0.5-rc.8/SideLantern-0.0.5-rc.8-arm64.dmg',
    { fetchFn, purpose: 'download' }
  );
  assert.equal(events[0].redirect, 'manual');
  assert.equal(finalUrl, 'https://objects.githubusercontent.com/asset/99?sig=ok');
  assert.equal(await readBoundedText(response, 100), 'hello');

  await assert.rejects(
    () => fetchWithValidatedRedirects(
      'https://github.com/Xu-Perry/SideLantern/releases/download/v0.0.5-rc.8/app.dmg',
      { fetchFn, purpose: 'download' }
    ),
    (err) => err.code === 'url_blocked'
  );
});

test('closeWriteStream waits for close before unlink on failure (avoids Windows EBUSY)', async () => {
  await withTempDir(async (dataDir) => {
    const order = [];
    const payload = Buffer.from('stream-close-order-payload-12345');
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'win32',
      arch: 'x64',
      packaged: true,
      getOsVersion: () => '10.0.22621',
      createWriteStream: () => {
        const ws = new EventEmitter();
        ws.closed = false;
        ws.destroyed = false;
        ws.write = () => true;
        ws.end = (cb) => {
          setTimeout(() => {
            ws.closed = true;
            order.push('close');
            ws.emit('close');
            cb?.();
          }, 15);
        };
        ws.destroy = () => {
          ws.destroyed = true;
          setTimeout(() => {
            ws.closed = true;
            order.push('close');
            ws.emit('close');
          }, 15);
        };
        return ws;
      },
      fsImpl: {
        ...fs,
        unlink: async (target) => {
          if (target.endsWith('.part')) order.push('unlink');
          return fs.unlink(target);
        }
      },
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'windows-x64',
              sha256: 'b'.repeat(64),
              sizeBytes: payload.byteLength
            }))
          });
        }
        return makeResponse({ body: payload });
      }
    });

    await manager.init();
    await manager.checkForUpdates({ manual: true });
    manager.downloadUpdate();
    await manager.waitForDownload();
    assert.equal(manager.getState().error.code, 'sha256_mismatch');
    assert.equal(order[0], 'close');
    assert.ok(order.includes('unlink'));
    assert.ok(order.indexOf('close') < order.indexOf('unlink'));
  });
});

test('Windows installUpdate restores ready phase when requestQuit is canceled or throws', async () => {
  await withTempDir(async (dataDir) => {
    const payload = Buffer.from('win-quit-restore-payload');
    let quitMode = 'cancel';
    const manager = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'win32',
      arch: 'x64',
      packaged: true,
      getOsVersion: () => '10.0.22621',
      openPath: async () => '',
      requestQuit: async () => {
        if (quitMode === 'cancel') return { canceled: true, sessionCount: 1 };
        if (quitMode === 'false') return false;
        throw new Error('quit failed');
      },
      fetchFn: async (url) => {
        if (url.endsWith('/releases.json')) {
          return makeResponse({
            body: JSON.stringify(makeMetadata({
              platformKey: 'windows-x64',
              sha256: sha256Hex(payload),
              sizeBytes: payload.byteLength
            }))
          });
        }
        return makeResponse({ body: payload });
      }
    });

    await manager.init();
    await manager.checkForUpdates({ manual: true });
    manager.downloadUpdate();
    await manager.waitForDownload();

    const canceled = await manager.installUpdate();
    assert.equal(canceled.ok, false);
    assert.equal(canceled.reason, 'stream_active');
    assert.equal(manager.getState().phase, 'ready');
    assert.equal(manager.getState().streamActive, true);

    quitMode = 'false';
    const falsy = await manager.installUpdate();
    assert.equal(falsy.ok, false);
    assert.equal(falsy.reason, 'quit_canceled');
    assert.equal(manager.getState().phase, 'ready');

    quitMode = 'throw';
    const thrown = await manager.installUpdate();
    assert.equal(thrown.ok, false);
    assert.equal(thrown.reason, 'quit_failed');
    assert.equal(manager.getState().phase, 'ready');
    assert.equal(manager.getState().error.code, 'install_failed');
  });
});

test('validateAllowedUrl rejects encoded slashes/double-encoding and metadata enforces numeric minOs', () => {
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/foo%2fbar.dmg'), /encoded|traversal/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/foo%252fbar.dmg'), /encoded|double/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/%252e%252e/secret.dmg'), /encoded|double/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/app%5cbad.dmg'), /encoded/);
  assert.throws(() => validateAllowedUrl('https://dl.sidelantern.com/v0.0.5-rc.8/app%20name.dmg'), /percent/);
  assert.throws(() => validateAllowedUrl('https://objects.githubusercontent.com/asset/123%20file.dmg'), /percent/);
  assert.throws(() => validateAllowedUrl('https://objects.githubusercontent.com/asset/123%252ffile'), /encoded|double/);
  assert.ok(validateAllowedUrl('https://objects.githubusercontent.com/asset/123?sig=a%2Bb%3D'));

  assert.throws(() => validatePlatformMetadata(makeMetadata({ minOs: '15.x' }), 'macos-arm64'), /minOs/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ platformKey: 'windows-x64', minOs: 'Windows 10' }), 'windows-x64'), /minOs/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ minOs: '15..0' }), 'macos-arm64'), /minOs/);
  assert.throws(() => validatePlatformMetadata(makeMetadata({ minOs: '15.0-beta' }), 'macos-arm64'), /minOs/);
  assert.equal(validatePlatformMetadata(makeMetadata({ platformKey: 'windows-x64', minOs: '10.0.19041' }), 'windows-x64').minOs, '10.0.19041');
});

test('createElectronNetFetch aborts req on oversized metadata, Content-Length mismatch, non-2xx, and pre-response abort', async () => {
  await withTempDir(async (dataDir) => {
    const makeMockNet = (handler) => {
      const aborts = [];
      const netRequest = ({ url }) => {
        const req = new EventEmitter();
        req.setHeader = () => {};
        req.abort = () => {
          aborts.push(url);
          req.aborted = true;
        };
        req.end = () => {
          process.nextTick(() => handler(req, url));
        };
        return req;
      };
      return { fetchFn: createElectronNetFetch({ netRequest }), aborts };
    };

    // 1. readBoundedText rejects oversized streaming body -> req.abort() called.
    const oversized = makeMockNet((req) => {
      const res = new EventEmitter();
      res.statusCode = 200;
      res.headers = {};
      req.emit('response', res);
      process.nextTick(() => {
        res.emit('data', Buffer.alloc(60, 0x41));
        res.emit('data', Buffer.alloc(60, 0x42));
      });
    });
    const oversizedRes = await oversized.fetchFn('https://sidelantern.com/releases.json');
    await assert.rejects(() => readBoundedText(oversizedRes, 100), (err) => err.code === 'metadata_too_large');
    assert.deepEqual(oversized.aborts, ['https://sidelantern.com/releases.json']);

    // 2. readBoundedText rejects declared Content-Length > maxBytes -> req.abort() called.
    const declaredBig = makeMockNet((req) => {
      const res = new EventEmitter();
      res.statusCode = 200;
      res.headers = { 'content-length': ['500'] };
      req.emit('response', res);
    });
    const declaredBigRes = await declaredBig.fetchFn('https://sidelantern.com/releases.json');
    await assert.rejects(() => readBoundedText(declaredBigRes, 100), (err) => err.code === 'metadata_too_large');
    assert.deepEqual(declaredBig.aborts, ['https://sidelantern.com/releases.json']);

    // 3. downloadFromSingleUrl rejects Content-Length mismatch and non-2xx -> req.abort() called.
    const payload = Buffer.from('expected-size-payload');
    const dlMock = makeMockNet((req, url) => {
      const res = new EventEmitter();
      if (url.endsWith('/releases.json')) {
        const body = JSON.stringify(makeMetadata({
          platformKey: 'macos-arm64',
          sha256: sha256Hex(payload),
          sizeBytes: payload.byteLength
        }));
        res.statusCode = 200;
        res.headers = { 'content-length': [String(Buffer.byteLength(body))] };
        req.emit('response', res);
        process.nextTick(() => {
          res.emit('data', Buffer.from(body));
          res.emit('end');
        });
        return;
      }
      if (url.startsWith('https://dl.sidelantern.com/')) {
        // Non-2xx response on primary.
        res.statusCode = 500;
        res.headers = { 'content-length': ['1000'] };
        req.emit('response', res);
        return;
      }
      // Content-Length mismatch on fallback.
      res.statusCode = 200;
      res.headers = { 'content-length': ['999'] };
      req.emit('response', res);
    });

    const mgr = createUpdateManager({
      dataDir,
      currentVersion: '0.0.5-rc.7',
      platform: 'darwin',
      arch: 'arm64',
      packaged: true,
      getOsVersion: () => '15.2',
      fetchFn: dlMock.fetchFn
    });
    await mgr.init();
    await mgr.checkForUpdates({ manual: true });
    mgr.downloadUpdate();
    await mgr.waitForDownload();
    assert.equal(mgr.getState().error.code, 'size_mismatch');
    assert.ok(dlMock.aborts.some((u) => u.startsWith('https://dl.sidelantern.com/v')));
    assert.ok(dlMock.aborts.some((u) => u.startsWith('https://github.com/Xu-Perry/SideLantern/releases/download/')));

    // 4. Pre-response req 'abort' event rejects cleanly instead of hanging.
    const preAbort = makeMockNet((req) => {
      req.emit('abort');
    });
    await assert.rejects(
      () => preAbort.fetchFn('https://sidelantern.com/releases.json'),
      (err) => err.code === 'canceled'
    );
  });
});
