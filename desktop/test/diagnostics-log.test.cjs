const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const { test } = require('node:test');
const {
  MAX_SUMMARY_PEERS,
  buildDiagnosticsSummary,
  createBoundedLogWriter,
  createDiagnosticsLog,
  LOG_SOURCES,
  redactLogLine
} = require('../lib/diagnostics-log.cjs');

test('redactLogLine scrubs rikey, riKeyHex, password, pin, and PEM private keys', () => {
  const secretHex = '0123456789ABCDEF0123456789ABCDEF';
  assert.equal(
    redactLogLine(`GET /launch?rikey=${secretHex}&rikeyid=42`),
    'GET /launch?rikey=[REDACTED]&rikeyid=42'
  );
  assert.equal(
    redactLogLine(`{"type":"start","riKeyHex":"${secretHex}","width":1920}`),
    '{"type":"start","riKeyHex":"[REDACTED]","width":1920}'
  );
  assert.equal(
    redactLogLine('{"username":"side-lantern","password":"super-secret-password"}'),
    '{"username":"side-lantern","password":"[REDACTED]"}'
  );
  assert.equal(
    redactLogLine('POST /pair?pin=4829&client=mac'),
    'POST /pair?pin=[REDACTED]&client=mac'
  );
  assert.equal(
    redactLogLine('{"pin":"9876"}'),
    '{"pin":"[REDACTED]"}'
  );
  assert.equal(
    redactLogLine('invite token sl-et://v1/eyJuIjoic2wtYWJjZCIsInMiOiJzZWNyZXQifQ copied'),
    'invite token sl-et://v1/[REDACTED] copied'
  );
  assert.equal(
    redactLogLine('{"networkName":"sl-1","networkSecret":"deadbeef01234567"}'),
    '{"networkName":"sl-1","networkSecret":"[REDACTED]"}'
  );
  assert.equal(
    redactLogLine('{"network_name":"sl-1","network_secret":"snake-secret-999"}'),
    '{"network_name":"sl-1","network_secret":"[REDACTED]"}'
  );
  assert.equal(
    redactLogLine('network_secret = "toml-quoted-secret"'),
    'network_secret = "[REDACTED]"'
  );
  assert.equal(
    redactLogLine("network_secret = 'toml-single-secret'"),
    "network_secret = '[REDACTED]'"
  );
  assert.equal(
    redactLogLine('NetworkIdentity { network_name: "sl-1", network_secret: "rust-debug-secret" }'),
    'NetworkIdentity { network_name: "sl-1", network_secret: "[REDACTED]" }'
  );
  assert.equal(
    redactLogLine('NETWORK_SECRET=raw-upper-secret next=ok'),
    'NETWORK_SECRET=[REDACTED] next=ok'
  );
  assert.equal(
    redactLogLine('networkSecret=raw-camel-secret next=ok'),
    'networkSecret=[REDACTED] next=ok'
  );

  const pem = [
    'key dump:',
    '-----BEGIN RSA PRIVATE KEY-----',
    'MIIEowIBAAKCAQEAsecretbodyline1',
    'MIIEowIBAAKCAQEAsecretbodyline2',
    '-----END RSA PRIVATE KEY-----',
    'after key'
  ].join('\n');
  const redactedPem = redactLogLine(pem);
  assert.match(redactedPem, /\[REDACTED PRIVATE KEY\]/);
  assert.equal(redactedPem.includes('secretbodyline1'), false);
  assert.equal(redactedPem.includes('secretbodyline2'), false);
  assert.match(redactedPem, /after key/);
});

test('createDiagnosticsLog redacts streamed secrets, rotates files at maxBytes, and reads across sources', async (t) => {
  const dir = await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(), 'sl-diaglog-')));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));

  let tick = 0;
  const diag = createDiagnosticsLog({
    dataDirectory: dir,
    maxBytes: 300,
    now: () => new Date(Date.UTC(2026, 3, 20, 12, 0, tick++))
  });

  // Stream a multi-line PEM private key and JSON secrets through appendChunk
  diag.appendChunk('player', 'decoder setup ok codec=hevc\n');
  diag.appendChunk('player', 'debug {"riKeyHex":"AABBCCDDEEFF00112233445566778899","password":"pw123"}\n');
  diag.appendChunk('player', '-----BEGIN PRIVATE KEY-----\n');
  diag.appendChunk('player', 'SENSITIVE_BASE64_PAYLOAD_SHOULD_NOT_APPEAR\n');
  diag.appendChunk('player', '-----END PRIVATE KEY-----\n');
  diag.appendChunk('player', 'partial-line-start ');
  diag.appendChunk('player', 'and-end pin=1234\n');

  diag.append('tsnet', 'connected direct ip=100.64.0.10');

  // Write enough lines to desktop.log to trigger rotation (> 300 bytes)
  for (let i = 1; i <= 12; i++) {
    diag.append('desktop', `desktop event number ${i} padding-text-for-rotation-check`);
  }

  // Create Sunshine host engine logs with a secret that must be redacted on read
  await fs.mkdir(path.join(dir, 'host', 'config'), { recursive: true });
  await fs.mkdir(path.join(dir, 'host', 'logs'), { recursive: true });
  await fs.writeFile(
    path.join(dir, 'host', 'config', 'sunshine.log'),
    '[2026-04-20 12:00:05.000]: Info: launch url rikey=DEADBEEF12345678\n'
  );
  await fs.writeFile(
    path.join(dir, 'host', 'logs', 'engine-console.log'),
    'console line pin=7788\n'
  );

  await diag.flush();

  // Verify rotation happened for desktop.log -> desktop.log.1
  const rotatedStat = await fs.stat(path.join(dir, 'logs', 'desktop.log.1'));
  const currentStat = await fs.stat(path.join(dir, 'logs', 'desktop.log'));
  assert.ok(rotatedStat.size > 0);
  assert.ok(currentStat.size > 0);

  // Verify player.log on disk contains zero secrets
  const playerDisk = await fs.readFile(path.join(dir, 'logs', 'player.log'), 'utf8');
  assert.equal(playerDisk.includes('AABBCCDDEEFF00112233445566778899'), false);
  assert.equal(playerDisk.includes('pw123'), false);
  assert.equal(playerDisk.includes('SENSITIVE_BASE64_PAYLOAD'), false);
  assert.equal(playerDisk.includes('pin=1234'), false);
  assert.match(playerDisk, /riKeyHex":"\[REDACTED\]/);
  assert.match(playerDisk, /\[REDACTED PRIVATE KEY\]/);
  assert.match(playerDisk, /partial-line-start and-end pin=\[REDACTED\]/);

  // Verify tail reading across rotation boundary for desktop
  const desktopTail = await diag.readLogs({ source: 'desktop', maxLines: 5 });
  assert.deepEqual(desktopTail.sources, [...LOG_SOURCES]);
  assert.equal(desktopTail.entries.length, 5);
  assert.match(desktopTail.entries[4].text, /desktop event number 12/);

  // Verify sunshine source reads both sunshine.log and engine-console.log redacted
  const sunshineLogs = await diag.readLogs({ source: 'sunshine', maxLines: 20 });
  assert.equal(sunshineLogs.entries.length, 2);
  assert.equal(sunshineLogs.entries.some((e) => e.text.includes('DEADBEEF12345678')), false);
  assert.equal(sunshineLogs.entries.some((e) => e.text.includes('pin=7788')), false);
  assert.match(sunshineLogs.entries[0].text, /rikey=\[REDACTED\]/);
  assert.match(sunshineLogs.entries[1].text, /pin=\[REDACTED\]/);

  // Verify 'all' aggregates sources and respects maxLines
  const allLogs = await diag.readLogs({ source: 'all', maxLines: 10 });
  assert.ok(allLogs.entries.length <= 10);
  assert.ok(allLogs.entries.some((e) => e.source === 'desktop'));

  // Export diagnostic bundle
  const bundlePath = path.join(dir, 'export', 'SideLantern-diagnostics-test.txt');
  const exported = await diag.exportDiagnosticBundle({
    targetFile: bundlePath,
    summary: {
      appVersion: '0.1.0',
      platform: 'darwin',
      note: 'rikey=CAFEBABE12345678'
    }
  });
  assert.equal(exported.filePath, bundlePath);
  assert.ok(exported.bytes > 0);

  const report = await fs.readFile(bundlePath, 'utf8');
  assert.match(report, /=== SideLantern Diagnostic Report ===/);
  assert.match(report, /appVersion: 0\.1\.0/);
  assert.match(report, /=== \[desktop\]/);
  assert.match(report, /=== \[player\]/);
  assert.match(report, /=== \[tsnet\]/);
  assert.match(report, /=== \[sunshine\]/);
  assert.equal(report.includes('CAFEBABE12345678'), false);
  assert.equal(report.includes('DEADBEEF12345678'), false);
  assert.equal(report.includes('SENSITIVE_BASE64_PAYLOAD'), false);
});

test('buildDiagnosticsSummary formats bounded per-peer mesh details and redacts secrets', async (t) => {
  const dir = await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(), 'sl-diagsummary-')));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));

  const tailscalePeers = [];
  for (let i = 0; i < 40; i++) {
    const online = i >= 8;
    const relayPeer = i === 9;
    tailscalePeers.push({
      id: `ts-${i}`,
      hostname: `host-${i}`,
      dnsName: `host-${i}.tailnet.ts.net`,
      ip: `100.64.0.${i + 1}`,
      online,
      sideLanternHost: i % 2 === 0,
      basePort: 47989 + i,
      connectionMode: relayPeer ? 'relay' : 'direct',
      directIpFamily: relayPeer ? '' : 'ipv4',
      relay: relayPeer ? 'derp-hkg' : '',
      endpoint: relayPeer
        ? 'relay://derp-hkg?networkSecret=ts-peer-endpoint-secret'
        : (i === 8 ? '100.64.0.9:41641' : ''),
      networkSecret: 'ts-peer-network-secret',
      password: 'ts-peer-password'
    });
  }

  const summary = buildDiagnosticsSummary({
    version: '0.0.5-rc.5',
    phase: 'running',
    recovery: { status: 'idle' },
    hostPort: 47989,
    allowRemoteControl: true,
    remoteAccess: {
      phase: 'running',
      connectionMode: 'direct',
      directIpFamily: 'ipv4',
      wgPort: 41642,
      wgPortFallback: true,
      peers: tailscalePeers
    },
    easytier: {
      phase: 'running',
      connectionMode: 'direct',
      directIpFamily: 'ipv6',
      ip: '10.126.126.2',
      listenPort: 11012,
      listenPortFallback: true,
      peers: [
        {
          id: 'et-1',
          hostname: 'nas-sl-server',
          ip: '10.126.126.3',
          online: true,
          basePort: 48989,
          connectionMode: 'direct',
          directIpFamily: 'ipv6',
          relay: '',
          rttMs: 18,
          endpoint: 'udp://[fd00::3]:11012',
          networkSecret: 'et-peer-network-secret'
        },
        {
          id: 'et-2',
          name: 'cloud-relay',
          ip: '10.126.126.4',
          online: true,
          basePort: 47989,
          connectionMode: 'relay',
          relay: 'public-hkg-1',
          rttMs: 120,
          endpoints: [
            'tcp://relay.example.com:11010?networkSecret=et-relay-endpoint-secret',
            'networkSecret = "et-relay-quoted-secret"'
          ]
        }
      ]
    },
    player: { phase: 'idle' },
    clientSettings: {
      resolution: '1920x1080',
      fps: 60,
      bitrateKbps: 20000,
      codec: 'hevc',
      hdr: false,
      displayMode: 'exclusive'
    }
  }, {
    appVersion: '0.0.5-rc.5',
    platform: 'darwin',
    arch: 'arm64',
    osRelease: '25.0.0',
    electronVersion: '45.4.1',
    nodeVersion: '24.0.0',
    packaged: true
  });

  assert.equal(summary.appVersion, '0.0.5-rc.5');
  assert.equal(summary.platform, 'darwin');
  assert.equal(summary.packaged, true);
  assert.equal(summary.hostPhase, 'running');
  assert.equal(summary.hostPort, 47989);
  assert.equal(summary.tailscalePhase, 'running');
  assert.equal(summary.tailscaleMode, 'direct');
  assert.equal(summary.tailscaleDirectIpFamily, 'ipv4');
  assert.equal(summary.tailscaleWgPort, 41642);
  assert.equal(summary.tailscaleWgPortFallback, true);
  assert.equal(summary.tailscalePeerCount, 40);
  assert.equal(summary.tailscalePeers.length, MAX_SUMMARY_PEERS);
  assert.equal(summary.tailscalePeers.every((peer) => peer.online), true);
  assert.deepEqual(summary.tailscalePeers[0], {
    name: 'host-8',
    hostname: 'host-8',
    ip: '100.64.0.9',
    online: true,
    basePort: 47997,
    connectionMode: 'direct',
    direct: true,
    relay: '',
    directIpFamily: 'ipv4',
    sideLanternHost: true,
    endpoint: '100.64.0.9:41641'
  });
  const tailscaleRelay = summary.tailscalePeers[1];
  assert.equal(tailscaleRelay.hostname, 'host-9');
  assert.equal(tailscaleRelay.connectionMode, 'relay');
  assert.equal(tailscaleRelay.direct, false);
  assert.equal(tailscaleRelay.relay, 'derp-hkg');
  assert.equal(tailscaleRelay.endpoint, 'relay://derp-hkg?networkSecret=[REDACTED]');

  assert.equal(summary.easytierPhase, 'running');
  assert.equal(summary.easytierDirectIpFamily, 'ipv6');
  assert.equal(summary.easytierIp, '10.126.126.2');
  assert.equal(summary.easytierListenPort, 11012);
  assert.equal(summary.easytierListenPortFallback, true);
  assert.equal(summary.easytierPeerCount, 2);
  assert.deepEqual(summary.easytierPeers[0], {
    name: 'nas-sl-server',
    hostname: 'nas-sl-server',
    ip: '10.126.126.3',
    online: true,
    basePort: 48989,
    connectionMode: 'direct',
    direct: true,
    relay: '',
    directIpFamily: 'ipv6',
    rttMs: 18,
    endpoint: 'udp://[fd00::3]:11012'
  });
  const easytierRelay = summary.easytierPeers[1];
  assert.equal(easytierRelay.name, 'cloud-relay');
  assert.equal(easytierRelay.online, true);
  assert.equal(easytierRelay.connectionMode, 'relay');
  assert.equal(easytierRelay.direct, false);
  assert.equal(easytierRelay.relay, 'public-hkg-1');
  assert.equal(easytierRelay.rttMs, 120);
  assert.deepEqual(easytierRelay.endpoints, [
    'tcp://relay.example.com:11010?networkSecret=[REDACTED]',
    'networkSecret = "[REDACTED]"'
  ]);

  const serialized = JSON.stringify(summary);
  for (const leaked of [
    'ts-peer-network-secret',
    'ts-peer-password',
    'ts-peer-endpoint-secret',
    'et-peer-network-secret',
    'et-relay-endpoint-secret',
    'et-relay-quoted-secret'
  ]) {
    assert.equal(serialized.includes(leaked), false, `summary leaked ${leaked}`);
  }
  assert.equal(serialized.includes('networkSecret'), true);
  assert.equal(serialized.includes('[REDACTED]'), true);

  const bundlePath = path.join(dir, 'bundle', 'diagnostics.txt');
  await createDiagnosticsLog({ dataDirectory: dir }).exportDiagnosticBundle({
    targetFile: bundlePath,
    summary
  });
  const report = await fs.readFile(bundlePath, 'utf8');
  const summaryLine = (key) => {
    const prefix = `${key}: `;
    const line = report.split('\n').find((item) => item.startsWith(prefix));
    assert.ok(line, `missing summary line ${key}`);
    return line.slice(prefix.length);
  };
  assert.match(report, /tailscaleWgPort: 41642/);
  assert.match(report, /tailscaleWgPortFallback: true/);
  assert.match(report, /easytierListenPort: 11012/);
  assert.match(report, /easytierListenPortFallback: true/);
  const reportTailscalePeers = JSON.parse(summaryLine('tailscalePeers'));
  assert.equal(reportTailscalePeers.length, MAX_SUMMARY_PEERS);
  assert.equal(reportTailscalePeers[0].hostname, 'host-8');
  assert.equal(reportTailscalePeers[0].direct, true);
  assert.equal(reportTailscalePeers[1].connectionMode, 'relay');
  assert.equal(reportTailscalePeers[1].endpoint, 'relay://derp-hkg?networkSecret=[REDACTED]');
  const reportEasyTierPeers = JSON.parse(summaryLine('easytierPeers'));
  assert.equal(reportEasyTierPeers[0].connectionMode, 'direct');
  assert.equal(reportEasyTierPeers[0].directIpFamily, 'ipv6');
  assert.equal(reportEasyTierPeers[0].basePort, 48989);
  assert.equal(reportEasyTierPeers[1].connectionMode, 'relay');
  for (const leaked of ['ts-peer-network-secret', 'ts-peer-password', 'et-peer-network-secret', 'et-relay-endpoint-secret']) {
    assert.equal(report.includes(leaked), false, `report leaked ${leaked}`);
  }
});

test('createBoundedLogWriter caps engine-console.log with a .1 backup and export reads both files', async (t) => {
  const dir = await fs.realpath(await fs.mkdtemp(path.join(os.tmpdir(), 'sl-engineconsole-')));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const engineLog = path.join(dir, 'host', 'logs', 'engine-console.log');

  const writer = createBoundedLogWriter({ filePath: engineLog, maxBytes: 256 });
  writer.write('engine startup line\n');
  for (let i = 1; i <= 12; i++) {
    writer.write(`engine line ${i} networkSecret=console-secret-${i} ${'x'.repeat(72)}\n`);
  }
  assert.ok(writer.size <= 256);
  writer.close();

  const currentStat = await fs.stat(engineLog);
  const rotatedStat = await fs.stat(`${engineLog}.1`);
  assert.ok(currentStat.size > 0);
  assert.ok(currentStat.size <= 256);
  assert.ok(rotatedStat.size > 0);
  assert.ok(rotatedStat.size <= 256);

  // An oversized log from an older build is rotated on first open instead of growing further.
  const legacyLog = path.join(dir, 'legacy', 'engine-console.log');
  await fs.mkdir(path.dirname(legacyLog), { recursive: true });
  await fs.writeFile(legacyLog, `legacy oversized line ${'y'.repeat(400)}\n`);
  const legacyWriter = createBoundedLogWriter({ filePath: legacyLog, maxBytes: 256 });
  legacyWriter.write('fresh engine line\n');
  legacyWriter.close();
  assert.match(await fs.readFile(`${legacyLog}.1`, 'utf8'), /legacy oversized line/);
  const legacyCurrent = await fs.readFile(legacyLog, 'utf8');
  assert.match(legacyCurrent, /fresh engine line/);
  assert.equal(legacyCurrent.includes('legacy oversized line'), false);
  assert.ok((await fs.stat(legacyLog)).size <= 256);

  const diag = createDiagnosticsLog({ dataDirectory: dir });
  const sunshine = await diag.readLogs({ source: 'sunshine', maxLines: 100 });
  assert.ok(sunshine.entries.length > 0);
  assert.equal(sunshine.entries.some((entry) => entry.text.includes('console-secret-')), false);
  assert.ok(sunshine.entries.some((entry) => entry.text.includes('networkSecret=[REDACTED]')));

  const bundlePath = path.join(dir, 'export', 'diagnostics.txt');
  const exported = await diag.exportDiagnosticBundle({ targetFile: bundlePath, summary: { appVersion: '1.0.0' } });
  assert.ok(exported.bytes > 0);
  const report = await fs.readFile(bundlePath, 'utf8');
  assert.match(report, /=== \[sunshine\]/);
  assert.match(report, /engine line 12/);
  assert.equal(report.includes('console-secret-'), false);
});
