const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const http = require('node:http');
const https = require('node:https');
const { test } = require('node:test');
const { extractX509SignatureBytes, generateSelfSignedIdentity } = require('../lib/client-identity.cjs');
const {
  DEFAULT_PAIR_PIN_TIMEOUT_MS,
  aes128EcbDecrypt,
  aes128EcbEncrypt,
  cancelApp,
  fetchAppList,
  fetchServerInfo,
  fetchStreamModes,
  genAesKey,
  launchApp,
  pairHost,
  resumeApp,
  startOrResumeStreamSession,
  unpairHost
} = require('../lib/gamestream-client.cjs');

/**
 * Starts a local mock Sunshine GameStream HTTP + mTLS HTTPS server implementing
 * the exact 5-step pairing cryptography from src/nvhttp.cpp.
 */
async function startMockSunshineHost({ expectedPin = '4826', supportStreamModes = true } = {}) {
  const serverId = generateSelfSignedIdentity({ commonName: 'Mock Sunshine Host' });
  const serverCertSig = extractX509SignatureBytes(serverId.certPem);
  const authorizedCerts = new Set();
  const sessions = new Map();
  let lastLaunchQuery = null;
  let cancelled = false;

  const normalizePem = (pem) => pem.replace(/\r\n/g, '\n').trim();

  const handleHttp = (req, res) => {
    const url = new URL(req.url, 'http://127.0.0.1');
    const q = url.searchParams;
    if (url.pathname === '/serverinfo') {
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end(`<root status_code="200">
        <hostname>STUDIO-PC</hostname>
        <appversion>7.1.431.-1</appversion>
        <GfeVersion>3.23.0.74</GfeVersion>
        <uniqueid>host-uuid-1234</uniqueid>
        <HttpsPort>${httpsPort}</HttpsPort>
        <ExternalPort>${httpPort}</ExternalPort>
        <LocalIP>127.0.0.1</LocalIP>
        <ServerCodecModeSupport>65793</ServerCodecModeSupport>
        <PairStatus>0</PairStatus>
        <currentgame>0</currentgame>
        <state>SUNSHINE_SERVER_FREE</state>
        <HostPlatform>windows</HostPlatform>
      </root>`);
      return;
    }

    if (url.pathname === '/pair') {
      const uid = q.get('uniqueid');
      const phrase = q.get('phrase');
      if (phrase === 'getservercert') {
        const salt = Buffer.from(q.get('salt'), 'hex');
        const clientCertPem = Buffer.from(q.get('clientcert'), 'hex').toString('utf8');
        const aesKey = genAesKey(salt, expectedPin);
        sessions.set(uid, { aesKey, clientCertPem });
        const plaincert = Buffer.from(serverId.certPem, 'utf8').toString('hex').toUpperCase();
        res.writeHead(200, { 'Content-Type': 'application/xml' });
        res.end(`<root status_code="200"><paired>1</paired><plaincert>${plaincert}</plaincert></root>`);
        return;
      }
      const sess = sessions.get(uid);
      if (!sess) {
        res.writeHead(200);
        res.end('<root status_code="400" status_message="Invalid uniqueid"><paired>0</paired></root>');
        return;
      }
      if (q.has('clientchallenge')) {
        const decrypted = aes128EcbDecrypt(sess.aesKey, Buffer.from(q.get('clientchallenge'), 'hex'));
        const serverSecret = crypto.randomBytes(16);
        const serverChallenge = crypto.randomBytes(16);
        const hash = crypto.createHash('sha256')
          .update(Buffer.concat([decrypted, serverCertSig, serverSecret]))
          .digest();
        const encrypted = aes128EcbEncrypt(sess.aesKey, Buffer.concat([hash, serverChallenge]));
        sess.serverSecret = serverSecret;
        sess.serverChallenge = serverChallenge;
        res.writeHead(200);
        res.end(`<root status_code="200"><paired>1</paired><challengeresponse>${encrypted.toString('hex').toUpperCase()}</challengeresponse></root>`);
        return;
      }
      if (q.has('serverchallengeresp')) {
        sess.clientHash = aes128EcbDecrypt(sess.aesKey, Buffer.from(q.get('serverchallengeresp'), 'hex'));
        const sig = crypto.sign('sha256', sess.serverSecret, serverId.keyPem);
        const pairingSecret = Buffer.concat([sess.serverSecret, sig]);
        res.writeHead(200);
        res.end(`<root status_code="200"><paired>1</paired><pairingsecret>${pairingSecret.toString('hex').toUpperCase()}</pairingsecret></root>`);
        return;
      }
      if (q.has('clientpairingsecret')) {
        const raw = Buffer.from(q.get('clientpairingsecret'), 'hex');
        const clientSecret = raw.subarray(0, 16);
        const clientSig = raw.subarray(16);
        const clientX509 = new crypto.X509Certificate(sess.clientCertPem);
        const clientCertSig = extractX509SignatureBytes(sess.clientCertPem);
        const expectedHash = crypto.createHash('sha256')
          .update(Buffer.concat([sess.serverChallenge, clientCertSig, clientSecret]))
          .digest();
        const hashOk = crypto.timingSafeEqual(expectedHash, sess.clientHash);
        const sigOk = crypto.verify('sha256', clientSecret, clientX509.publicKey, clientSig);
        if (hashOk && sigOk) {
          authorizedCerts.add(normalizePem(sess.clientCertPem));
          res.writeHead(200);
          res.end('<root status_code="200"><paired>1</paired></root>');
        } else {
          res.writeHead(200);
          res.end('<root status_code="200"><paired>0</paired></root>');
        }
        return;
      }
    }

    res.writeHead(404);
    res.end('<root status_code="404"/>');
  };

  const handleHttps = (req, res) => {
    const peer = req.socket.getPeerCertificate(false);
    let peerPem = '';
    if (peer?.raw) {
      const b64 = peer.raw.toString('base64');
      const lines = [];
      for (let i = 0; i < b64.length; i += 64) lines.push(b64.slice(i, i + 64));
      peerPem = normalizePem(`-----BEGIN CERTIFICATE-----\n${lines.join('\n')}\n-----END CERTIFICATE-----`);
    }
    if (!peerPem || !authorizedCerts.has(peerPem)) {
      res.writeHead(200);
      res.end('<root status_code="401" status_message="Unauthorized"/>');
      return;
    }

    const url = new URL(req.url, 'https://127.0.0.1');
    const q = url.searchParams;
    if (url.pathname === '/pair' && q.get('phrase') === 'pairchallenge') {
      res.writeHead(200);
      res.end('<root status_code="200"><paired>1</paired></root>');
      return;
    }
    if (url.pathname === '/serverinfo') {
      res.writeHead(200);
      res.end(`<root status_code="200">
        <hostname>STUDIO-PC</hostname>
        <appversion>7.1.431.-1</appversion>
        <GfeVersion>3.23.0.74</GfeVersion>
        <uniqueid>host-uuid-1234</uniqueid>
        <HttpsPort>${httpsPort}</HttpsPort>
        <ExternalPort>${httpPort}</ExternalPort>
        <LocalIP>127.0.0.1</LocalIP>
        <ServerCodecModeSupport>65793</ServerCodecModeSupport>
        <PairStatus>1</PairStatus>
        <currentgame>0</currentgame>
        <state>SUNSHINE_SERVER_FREE</state>
        <HostPlatform>windows</HostPlatform>
      </root>`);
      return;
    }
    if (url.pathname === '/applist') {
      res.writeHead(200);
      res.end(`<root status_code="200">
        <App><IsHdrSupported>1</IsHdrSupported><AppTitle>Desktop &amp; Workspace</AppTitle><ID>881448767</ID></App>
        <App><IsHdrSupported>0</IsHdrSupported><AppTitle>Steam Big Picture</AppTitle><ID>111222</ID></App>
      </root>`);
      return;
    }
    if (url.pathname === '/sidelantern/v1/stream-modes') {
      if (!supportStreamModes) {
        res.writeHead(404);
        res.end('<root status_code="404"/>');
        return;
      }
      res.writeHead(200);
      res.end(`<root status_code="200" version="1" join_current="0" manual_video_version="1">
        <mode id="primary" available="1" reason=""/>
        <mode id="secondary" available="0" reason="no_secondary_display"/>
        <mode id="extend" available="1" reason=""/>
      </root>`);
      return;
    }
    if (url.pathname === '/launch' || url.pathname === '/resume') {
      lastLaunchQuery = Object.fromEntries(q.entries());
      res.writeHead(200);
      res.end(`<root status_code="200"><sessionUrl0>rtspenc://127.0.0.1:48010</sessionUrl0><gamesession>1</gamesession><resume>1</resume></root>`);
      return;
    }
    if (url.pathname === '/cancel') {
      cancelled = true;
      res.writeHead(200);
      res.end('<root status_code="200"><cancel>1</cancel></root>');
      return;
    }
    res.writeHead(404);
    res.end('<root status_code="404"/>');
  };

  const httpServer = http.createServer(handleHttp);
  const httpsServer = https.createServer({
    cert: serverId.certPem,
    key: serverId.keyPem,
    requestCert: true,
    rejectUnauthorized: false
  }, handleHttps);

  await new Promise((r) => httpServer.listen(0, '127.0.0.1', r));
  await new Promise((r) => httpsServer.listen(0, '127.0.0.1', r));
  const httpPort = httpServer.address().port;
  const httpsPort = httpsServer.address().port;

  return {
    endpoint: { host: '127.0.0.1', httpPort, httpsPort },
    getLastLaunchQuery: () => lastLaunchQuery,
    wasCancelled: () => cancelled,
    async close() {
      await Promise.all([
        new Promise((r) => httpServer.close(r)),
        new Promise((r) => httpsServer.close(r))
      ]);
    }
  };
}

test('full 5-step GameStream pairing, serverinfo, applist, stream-modes, launch/resume, and cancel', async (t) => {
  const host = await startMockSunshineHost({ expectedPin: '4826', supportStreamModes: true });
  t.after(() => host.close());

  const clientId = generateSelfSignedIdentity();

  // Before pairing: HTTP serverinfo works and reports PairStatus=false.
  const preInfo = await fetchServerInfo(host.endpoint, clientId);
  assert.equal(preInfo.hostname, 'STUDIO-PC');
  assert.equal(preInfo.hostPlatform, 'windows');
  assert.equal(preInfo.pairStatus, false);

  // Wrong PIN fails verification before step 4.
  await assert.rejects(
    () => pairHost(host.endpoint, clientId, '9999', { deviceName: 'My Mac' }),
    /PIN mismatch|verification failed/i
  );

  // Correct PIN completes all 5 steps including HTTPS pairchallenge.
  const paired = await pairHost(host.endpoint, clientId, '4826', { deviceName: 'My Mac' });
  assert.equal(paired.paired, true);
  assert.ok(paired.serverCertPem.startsWith('-----BEGIN CERTIFICATE-----'));

  const pinnedEndpoint = { ...host.endpoint, serverCertPem: paired.serverCertPem };

  // After pairing: mTLS HTTPS serverinfo reports PairStatus=true.
  const postInfo = await fetchServerInfo(pinnedEndpoint, clientId);
  assert.equal(postInfo.pairStatus, true);
  assert.equal(postInfo.serverCodecModeSupport, 65793);

  // Fetch app list with XML entity decoding.
  const apps = await fetchAppList(pinnedEndpoint, clientId);
  assert.equal(apps.length, 2);
  assert.equal(apps[0].id, 881448767);
  assert.equal(apps[0].title, 'Desktop & Workspace');
  assert.equal(apps[0].isHdrSupported, true);

  // Fetch SideLantern stream modes.
  const modes = await fetchStreamModes(pinnedEndpoint, clientId);
  assert.equal(modes.supported, true);
  assert.equal(modes.manualVideoVersion, 1);
  assert.equal(modes.modes.length, 3);
  assert.equal(modes.modes.find(m => m.id === 'extend').available, true);
  assert.equal(modes.modes.find(m => m.id === 'secondary').available, false);

  // Launch & resume generate random 32-hex riKey and pass display mode.
  const launched = await launchApp(pinnedEndpoint, clientId, {
    appId: 881448767,
    width: 2560,
    height: 1440,
    fps: 120,
    bitrateKbps: 40000,
    displayMode: 'extend',
    manualVideo: true
  });
  assert.equal(launched.sessionUrl, 'rtspenc://127.0.0.1:48010');
  assert.match(launched.riKeyHex, /^[0-9A-F]{32}$/);
  assert.ok(launched.riKeyId > 0);
  assert.equal(host.getLastLaunchQuery().mode, '2560x1440x120');
  assert.equal(host.getLastLaunchQuery().sidelantern_mode, 'extend');
  assert.equal(host.getLastLaunchQuery().sidelantern_manual_video, '1');

  const resumed = await resumeApp(pinnedEndpoint, clientId, { appId: 881448767, width: 1920, height: 1080, fps: 60 });
  assert.equal(resumed.sessionUrl, 'rtspenc://127.0.0.1:48010');

  const cancelRes = await cancelApp(pinnedEndpoint, clientId);
  assert.equal(cancelRes.cancelled, true);
  assert.equal(host.wasCancelled(), true);

  // Unpair tolerates 404 gracefully on Sunshine.
  const unpairRes = await unpairHost(pinnedEndpoint, clientId);
  assert.equal(unpairRes.ok, true);
  assert.equal(unpairRes.serverAcknowledged, false);
});

test('fetchStreamModes gracefully falls back to primary-only on upstream Sunshine 404', async (t) => {
  const host = await startMockSunshineHost({ expectedPin: '1234', supportStreamModes: false });
  t.after(() => host.close());

  const clientId = generateSelfSignedIdentity();
  const paired = await pairHost(host.endpoint, clientId, '1234');
  const modes = await fetchStreamModes({ ...host.endpoint, serverCertPem: paired.serverCertPem }, clientId);
  assert.equal(modes.supported, false);
  assert.deepEqual(modes.modes, [{ id: 'primary', available: true, reason: '' }]);
});

test('TLS certificate pinning aborts during handshake before sending HTTP bytes or rikey', async (t) => {
  const rogueServerId = generateSelfSignedIdentity({ commonName: 'Rogue Host' });
  const expectedServerId = generateSelfSignedIdentity({ commonName: 'Paired Host' });
  const clientId = generateSelfSignedIdentity();

  let receivedHttpRequests = 0;
  const rogueHttps = https.createServer({
    cert: rogueServerId.certPem,
    key: rogueServerId.keyPem,
    requestCert: true,
    rejectUnauthorized: false
  }, (_req, res) => {
    receivedHttpRequests++;
    res.writeHead(200);
    res.end('<root status_code="200"><sessionUrl0>rtsp://127.0.0.1:48010</sessionUrl0></root>');
  });
  await new Promise((r) => rogueHttps.listen(0, '127.0.0.1', r));
  t.after(() => new Promise((r) => rogueHttps.close(r)));

  const httpsPort = rogueHttps.address().port;
  await assert.rejects(
    () => launchApp(
      { host: '127.0.0.1', httpPort: httpsPort + 5, httpsPort, serverCertPem: expectedServerId.certPem },
      clientId,
      { appId: 100, width: 1920, height: 1080, fps: 60 }
    ),
    /certificate|self-signed|unable to verify|SIDELANTERN_CERT_MISMATCH|paired identity/i
  );
  assert.equal(receivedHttpRequests, 0, 'rogue server must never receive HTTP request or rikey');
});

test('fetchServerInfo with requireHttps: true rejects on cert mismatch or HTTPS failure without falling back to HTTP', async (t) => {
  const rogueServerId = generateSelfSignedIdentity({ commonName: 'Rogue MITM Host' });
  const expectedServerId = generateSelfSignedIdentity({ commonName: 'Trusted Paired Host' });
  const clientId = generateSelfSignedIdentity();

  let httpFallbackHits = 0;
  const spoofedHttp = http.createServer((_req, res) => {
    httpFallbackHits += 1;
    res.writeHead(200, { 'Content-Type': 'application/xml' });
    res.end(`<root status_code="200">
      <hostname>SPOOFED-PC</hostname>
      <uniqueid>host-uuid-1234</uniqueid>
      <PairStatus>1</PairStatus>
    </root>`);
  });

  let httpsHits = 0;
  const rogueHttps = https.createServer({
    cert: rogueServerId.certPem,
    key: rogueServerId.keyPem,
    requestCert: true,
    rejectUnauthorized: false
  }, (_req, res) => {
    httpsHits += 1;
    res.writeHead(200, { 'Content-Type': 'application/xml' });
    res.end(`<root status_code="200">
      <hostname>ROGUE-PC</hostname>
      <uniqueid>host-uuid-1234</uniqueid>
      <PairStatus>1</PairStatus>
    </root>`);
  });

  await Promise.all([
    new Promise((r) => spoofedHttp.listen(0, '127.0.0.1', r)),
    new Promise((r) => rogueHttps.listen(0, '127.0.0.1', r))
  ]);
  t.after(() => Promise.all([
    new Promise((r) => spoofedHttp.close(r)),
    new Promise((r) => rogueHttps.close(r))
  ]));

  const httpPort = spoofedHttp.address().port;
  const httpsPort = rogueHttps.address().port;

  // Missing serverCertPem or client identity must reject immediately without touching HTTP.
  await assert.rejects(
    () => fetchServerInfo({ host: '127.0.0.1', httpPort, httpsPort }, clientId, { requireHttps: true }),
    /requires client identity, server certificate/i
  );
  await assert.rejects(
    () => fetchServerInfo(
      { host: '127.0.0.1', httpPort, httpsPort, serverCertPem: expectedServerId.certPem },
      null,
      { requireHttps: true }
    ),
    /requires client identity, server certificate/i
  );
  assert.equal(httpFallbackHits, 0);

  // Cert mismatch over HTTPS must reject and NEVER fall back to HTTP even when HTTP serves PairStatus=1.
  await assert.rejects(
    () => fetchServerInfo(
      { host: '127.0.0.1', httpPort, httpsPort, serverCertPem: expectedServerId.certPem },
      clientId,
      { requireHttps: true }
    ),
    /certificate|self-signed|unable to verify|SIDELANTERN_CERT_MISMATCH|paired identity/i
  );
  assert.equal(httpsHits, 0, 'mismatched HTTPS server must be rejected during TLS handshake');
  assert.equal(httpFallbackHits, 0, 'requireHttps: true must never fall back to plaintext HTTP');

  // Unreachable HTTPS port must also reject without falling back to HTTP.
  const closedServer = https.createServer({ cert: expectedServerId.certPem, key: expectedServerId.keyPem });
  await new Promise((r) => closedServer.listen(0, '127.0.0.1', r));
  const unreachableHttpsPort = closedServer.address().port;
  await new Promise((r) => closedServer.close(r));

  await assert.rejects(
    () => fetchServerInfo(
      { host: '127.0.0.1', httpPort, httpsPort: unreachableHttpsPort, serverCertPem: expectedServerId.certPem },
      clientId,
      { requireHttps: true, timeoutMs: 2000 }
    )
  );
  assert.equal(httpFallbackHits, 0, 'HTTPS failure must never fall back to plaintext HTTP');

  // Valid pinned mTLS HTTPS succeeds when PairStatus=1 and rejects when PairStatus=0.
  let servePaired = false;
  const trustedHttps = https.createServer({
    cert: expectedServerId.certPem,
    key: expectedServerId.keyPem,
    requestCert: true,
    rejectUnauthorized: false
  }, (_req, res) => {
    res.writeHead(200, { 'Content-Type': 'application/xml' });
    res.end(`<root status_code="200">
      <hostname>TRUSTED-PC</hostname>
      <uniqueid>host-uuid-1234</uniqueid>
      <PairStatus>${servePaired ? 1 : 0}</PairStatus>
    </root>`);
  });
  await new Promise((r) => trustedHttps.listen(0, '127.0.0.1', r));
  t.after(() => new Promise((r) => trustedHttps.close(r)));
  const trustedPort = trustedHttps.address().port;

  await assert.rejects(
    () => fetchServerInfo(
      { host: '127.0.0.1', httpPort, httpsPort: trustedPort, serverCertPem: expectedServerId.certPem },
      clientId,
      { requireHttps: true }
    ),
    /paired status/i
  );
  assert.equal(httpFallbackHits, 0);

  servePaired = true;
  const verified = await fetchServerInfo(
    { host: '127.0.0.1', httpPort, httpsPort: trustedPort, serverCertPem: expectedServerId.certPem },
    clientId,
    { requireHttps: true }
  );
  assert.equal(verified.hostname, 'TRUSTED-PC');
  assert.equal(verified.uniqueId, 'host-uuid-1234');
  assert.equal(verified.pairStatus, true);
  assert.equal(httpFallbackHits, 0);
});

test('DEFAULT_PAIR_PIN_TIMEOUT_MS matches host 5-minute pairing session timeout', () => {
  assert.equal(DEFAULT_PAIR_PIN_TIMEOUT_MS, 300000);
});

/**
 * Creates a minimal stateful mock Sunshine mTLS HTTPS host enforcing src/nvhttp.cpp's
 * /launch (400 if busy), /resume (503 if idle), and /cancel (clears running app) semantics.
 */
async function startStatefulMockHost({ initialCurrentGame = 0, apps } = {}) {
  const serverId = generateSelfSignedIdentity({ commonName: 'Stateful Sunshine Host' });
  const appList = apps || [
    { id: 881448767, title: 'Desktop', isHdrSupported: true },
    { id: 155578360, title: 'Orca', isHdrSupported: false },
    { id: 111222, title: 'Steam Big Picture', isHdrSupported: true }
  ];
  let currentGame = initialCurrentGame;
  const requests = [];

  const httpsServer = https.createServer({
    cert: serverId.certPem,
    key: serverId.keyPem,
    requestCert: true,
    rejectUnauthorized: false
  }, (req, res) => {
    const url = new URL(req.url, 'https://127.0.0.1');
    const q = Object.fromEntries(url.searchParams.entries());
    requests.push({ path: url.pathname, query: q });

    if (url.pathname === '/serverinfo') {
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end(`<root status_code="200">
        <hostname>MAC-HOST</hostname>
        <appversion>7.1.431.-1</appversion>
        <uniqueid>mac-host-uuid</uniqueid>
        <HttpsPort>${httpsPort}</HttpsPort>
        <PairStatus>1</PairStatus>
        <currentgame>${currentGame}</currentgame>
        <state>${currentGame > 0 ? 'SUNSHINE_SERVER_BUSY' : 'SUNSHINE_SERVER_FREE'}</state>
        <HostPlatform>macos</HostPlatform>
      </root>`);
      return;
    }

    if (url.pathname === '/applist') {
      const body = appList
        .map(a => `<App><IsHdrSupported>${a.isHdrSupported ? 1 : 0}</IsHdrSupported><AppTitle>${a.title}</AppTitle><ID>${a.id}</ID></App>`)
        .join('');
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end(`<root status_code="200">${body}</root>`);
      return;
    }

    if (url.pathname === '/launch') {
      if (currentGame > 0) {
        res.writeHead(200, { 'Content-Type': 'application/xml' });
        res.end('<root status_code="400" status_message="An app is already running on this host"><resume>0</resume></root>');
        return;
      }
      currentGame = Number(q.appid || 0);
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end('<root status_code="200"><sessionUrl0>rtspenc://127.0.0.1:48010</sessionUrl0><gamesession>1</gamesession></root>');
      return;
    }

    if (url.pathname === '/resume') {
      if (currentGame === 0) {
        res.writeHead(200, { 'Content-Type': 'application/xml' });
        res.end('<root status_code="503" status_message="No running app to resume"><resume>0</resume></root>');
        return;
      }
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end('<root status_code="200"><sessionUrl0>rtspenc://127.0.0.1:48010</sessionUrl0><resume>1</resume></root>');
      return;
    }

    if (url.pathname === '/cancel') {
      currentGame = 0;
      res.writeHead(200, { 'Content-Type': 'application/xml' });
      res.end('<root status_code="200"><cancel>1</cancel></root>');
      return;
    }

    res.writeHead(404);
    res.end('<root status_code="404"/>');
  });

  await new Promise((r) => httpsServer.listen(0, '127.0.0.1', r));
  const httpsPort = httpsServer.address().port;

  return {
    endpoint: {
      host: '127.0.0.1',
      httpPort: httpsPort + 5,
      httpsPort,
      serverCertPem: serverId.certPem
    },
    requests,
    getCurrentGame: () => currentGame,
    setCurrentGame: (id) => { currentGame = id; },
    async close() {
      await new Promise((r) => httpsServer.close(r));
    }
  };
}

test('startOrResumeStreamSession: idle host (currentGame=0) calls /launch for default Desktop and explicit app', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 0 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  const defaultResult = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 0 },
    width: 1920,
    height: 1080,
    fps: 60,
    bitrateKbps: 20000,
    displayMode: 'extend',
    useSideLanternMode: true,
    manualVideo: true
  });
  assert.equal(defaultResult.action, 'launch');
  assert.equal(defaultResult.cancelledPrevious, false);
  assert.equal(defaultResult.appId, 881448767);
  assert.equal(defaultResult.appTitle, 'Desktop');
  assert.equal(defaultResult.session.sessionUrl, 'rtspenc://127.0.0.1:48010');
  assert.deepEqual(host.requests.map(r => r.path), ['/applist', '/launch']);
  assert.equal(host.requests[1].query.appid, '881448767');
  assert.equal(host.requests[1].query.sidelantern_mode, 'extend');
  assert.equal(host.requests[1].query.sidelantern_manual_video, '1');

  host.setCurrentGame(0);
  host.requests.length = 0;

  const explicitResult = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 0 },
    appId: 111222,
    appTitle: 'Steam Big Picture',
    width: 2560,
    height: 1440,
    fps: 120,
    bitrateKbps: 40000,
    displayMode: 'primary',
    useSideLanternMode: true,
    manualVideo: false
  });
  assert.equal(explicitResult.action, 'launch');
  assert.equal(explicitResult.cancelledPrevious, false);
  assert.equal(explicitResult.appId, 111222);
  assert.equal(explicitResult.appTitle, 'Steam Big Picture');
  assert.deepEqual(host.requests.map(r => r.path), ['/launch']);
  assert.equal(host.requests[0].query.appid, '111222');
});

test('startOrResumeStreamSession: same app running (currentGame === appId) calls /resume', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 155578360 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  const res = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 155578360 },
    appId: 155578360,
    appTitle: 'Orca',
    width: 1920,
    height: 1080,
    fps: 60,
    displayMode: 'primary',
    useSideLanternMode: true
  });
  assert.equal(res.action, 'resume');
  assert.equal(res.cancelledPrevious, false);
  assert.equal(res.appId, 155578360);
  assert.equal(res.appTitle, 'Orca');
  assert.deepEqual(host.requests.map(r => r.path), ['/resume']);
  assert.equal(host.requests[0].query.appid, '155578360');
});

test('startOrResumeStreamSession: default connect while another app (Orca) is running calls /resume with 155578360 (no /cancel, no /launch)', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 155578360 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  const res = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 155578360 },
    width: 1920,
    height: 1080,
    fps: 60,
    bitrateKbps: 25000,
    displayMode: 'primary',
    useSideLanternMode: true,
    manualVideo: true
  });
  assert.equal(res.action, 'resume');
  assert.equal(res.cancelledPrevious, false);
  assert.equal(res.appId, 155578360);
  assert.equal(res.appTitle, 'Orca');
  assert.equal(host.getCurrentGame(), 155578360);
  assert.deepEqual(host.requests.map(r => r.path), ['/applist', '/resume']);
  assert.equal(host.requests[1].query.appid, '155578360');
  assert.equal(host.requests[1].query.sidelantern_mode, 'primary');
  assert.equal(host.requests[1].query.sidelantern_manual_video, '1');
});

test('startOrResumeStreamSession: explicit different app while Orca is running calls /cancel then /launch', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 155578360 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  const res = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 155578360 },
    appId: 881448767,
    appTitle: 'Desktop',
    width: 1920,
    height: 1080,
    fps: 60,
    displayMode: 'secondary',
    useSideLanternMode: true
  });
  assert.equal(res.action, 'launch');
  assert.equal(res.cancelledPrevious, true);
  assert.equal(res.appId, 881448767);
  assert.equal(res.appTitle, 'Desktop');
  assert.equal(host.getCurrentGame(), 881448767);
  assert.deepEqual(host.requests.map(r => r.path), ['/cancel', '/launch']);
  assert.equal(host.requests[1].query.appid, '881448767');
  assert.equal(host.requests[1].query.sidelantern_mode, 'secondary');
});

test('startOrResumeStreamSession: race where currentGame > 0 stops before /resume (503) falls back cleanly to /launch', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 0 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  // Default connect saw stale serverInfo.currentGame=155578360, but host is already idle -> 503 -> fallback /launch Desktop
  const defaultRes = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 155578360 },
    width: 1920,
    height: 1080,
    fps: 60,
    displayMode: 'primary',
    useSideLanternMode: true
  });
  assert.equal(defaultRes.action, 'launch');
  assert.equal(defaultRes.cancelledPrevious, false);
  assert.equal(defaultRes.appId, 881448767);
  assert.equal(defaultRes.appTitle, 'Desktop');
  assert.deepEqual(host.requests.map(r => r.path), ['/applist', '/resume', '/launch']);
  assert.equal(host.requests[1].query.appid, '155578360');
  assert.equal(host.requests[2].query.appid, '881448767');

  // Explicit same-app request saw stale currentGame=155578360, host is idle -> 503 -> fallback /launch 155578360
  host.setCurrentGame(0);
  host.requests.length = 0;

  const explicitRes = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 155578360 },
    appId: 155578360,
    appTitle: 'Orca',
    width: 1920,
    height: 1080,
    fps: 60
  });
  assert.equal(explicitRes.action, 'launch');
  assert.equal(explicitRes.cancelledPrevious, false);
  assert.equal(explicitRes.appId, 155578360);
  assert.equal(explicitRes.appTitle, 'Orca');
  assert.deepEqual(host.requests.map(r => r.path), ['/resume', '/launch']);
  assert.equal(host.requests[0].query.appid, '155578360');
  assert.equal(host.requests[1].query.appid, '155578360');
});

test('startOrResumeStreamSession: race where /launch hits 400 already running on default connect re-fetches serverInfo and calls /resume', async (t) => {
  const host = await startStatefulMockHost({ initialCurrentGame: 155578360 });
  t.after(() => host.close());
  const clientId = generateSelfSignedIdentity();

  // Default connect saw stale serverInfo.currentGame=0, while host already has Orca (155578360) running.
  const res = await startOrResumeStreamSession(host.endpoint, clientId, {
    serverInfo: { currentGame: 0 },
    width: 1920,
    height: 1080,
    fps: 60,
    displayMode: 'extend',
    useSideLanternMode: true,
    manualVideo: true
  });
  assert.equal(res.action, 'resume');
  assert.equal(res.cancelledPrevious, false);
  assert.equal(res.appId, 155578360);
  assert.equal(res.appTitle, 'Orca');
  assert.deepEqual(host.requests.map(r => r.path), ['/applist', '/launch', '/serverinfo', '/resume']);
  assert.equal(host.requests[1].query.appid, '881448767');
  assert.equal(host.requests[3].query.appid, '155578360');
  assert.equal(host.requests[3].query.sidelantern_mode, 'extend');
  assert.equal(host.requests[3].query.sidelantern_manual_video, '1');
});

test('startOrResumeStreamSession: does not mask non-race 503 encoder failure or non-race 400 launch error', async () => {
  const calls = [];
  const endpoint = { host: '127.0.0.1', httpPort: 47989, httpsPort: 47984 };
  const identity = { uniqueId: 'test-client' };

  const encoder503 = Object.assign(
    new Error('Failed to initialize video capture/encoding. Is a display connected and turned on?'),
    { statusCode: 503 }
  );
  await assert.rejects(
    () => startOrResumeStreamSession(endpoint, identity, {
      serverInfo: { currentGame: 155578360 },
      apps: [{ id: 881448767, title: 'Desktop' }, { id: 155578360, title: 'Orca' }],
      deps: {
        resumeApp: async () => { calls.push('resume'); throw encoder503; },
        launchApp: async () => { calls.push('launch'); return { sessionUrl: 'rtsp://x' }; }
      }
    }),
    /Failed to initialize video capture/
  );
  assert.deepEqual(calls, ['resume']);

  calls.length = 0;
  const missingParam400 = Object.assign(
    new Error('Missing a required launch parameter'),
    { statusCode: 400 }
  );
  await assert.rejects(
    () => startOrResumeStreamSession(endpoint, identity, {
      serverInfo: { currentGame: 0 },
      apps: [{ id: 881448767, title: 'Desktop' }],
      deps: {
        launchApp: async () => { calls.push('launch'); throw missingParam400; },
        fetchServerInfo: async () => { calls.push('serverinfo'); return { currentGame: 155578360 }; },
        resumeApp: async () => { calls.push('resume'); return { sessionUrl: 'rtsp://x' }; }
      }
    }),
    /Missing a required launch parameter/
  );
  assert.deepEqual(calls, ['launch']);

  // Verify cancelTimeoutMs default >= 15000ms and /cancel returning cancelled:false fails cleanly.
  let observedCancelTimeout = 0;
  await assert.rejects(
    () => startOrResumeStreamSession(endpoint, identity, {
      serverInfo: { currentGame: 155578360 },
      appId: 881448767,
      appTitle: 'Desktop',
      deps: {
        cancelApp: async (_ep, _id, opts) => {
          observedCancelTimeout = opts.timeoutMs;
          return { cancelled: false };
        },
        launchApp: async () => { throw new Error('should not launch when cancel returned false'); }
      }
    }),
    /cancel|结束|failed|无法/i
  );
  assert.ok(observedCancelTimeout >= 15000, `Expected cancelTimeoutMs >= 15000, got ${observedCancelTimeout}`);

  // Verify 400 recovery re-fetches over HTTPS and rethrows original error if refreshed currentGame === 0.
  let observedRequireHttps = false;
  const alreadyRunning400 = Object.assign(
    new Error('An app is already running on this host'),
    { statusCode: 400 }
  );
  await assert.rejects(
    () => startOrResumeStreamSession(endpoint, identity, {
      serverInfo: { currentGame: 0 },
      apps: [{ id: 881448767, title: 'Desktop' }],
      deps: {
        launchApp: async () => { throw alreadyRunning400; },
        fetchServerInfo: async (_ep, _id, opts) => {
          observedRequireHttps = Boolean(opts.requireHttps);
          return { currentGame: 0 };
        },
        resumeApp: async () => { throw new Error('should not resume when refreshed currentGame is 0'); }
      }
    }),
    /already running/i
  );
  assert.equal(observedRequireHttps, true);
});
