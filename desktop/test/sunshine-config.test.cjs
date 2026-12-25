const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const {
  LOOPBACK_BIND_ADDRESS,
  applyRemoteOnlyModeChange,
  syncRemoteOnlyConfig
} = require('../lib/sunshine-config.cjs');

test('syncRemoteOnlyConfig toggles bind_address and lan_discovery cleanly while preserving comments and unrelated keys', async (t) => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'sl-sunshine-cfg-'));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const cfgPath = path.join(dir, 'sunshine.conf');

  await fs.writeFile(
    cfgPath,
    '# header comment\nport = 47989\norigin_web_ui_allowed = pc\n',
    'utf8'
  );

  const onResult = await syncRemoteOnlyConfig(cfgPath, true);
  assert.equal(onResult.changed, true);
  assert.equal(onResult.previousBindAddress, '');
  const enabledContent = await fs.readFile(cfgPath, 'utf8');
  assert.equal(
    enabledContent,
    `# header comment\nport = 47989\norigin_web_ui_allowed = pc\nbind_address = ${LOOPBACK_BIND_ADDRESS}\nlan_discovery = disabled\n`
  );

  // Idempotent when already enabled.
  const onAgain = await syncRemoteOnlyConfig(cfgPath, true);
  assert.equal(onAgain.changed, false);

  const offResult = await syncRemoteOnlyConfig(cfgPath, false);
  assert.equal(offResult.changed, true);
  const disabledContent = await fs.readFile(cfgPath, 'utf8');
  assert.equal(
    disabledContent,
    '# header comment\nport = 47989\norigin_web_ui_allowed = pc\nlan_discovery = enabled\n'
  );
});

test('syncRemoteOnlyConfig does not clobber unrelated custom bind_address when disabling and deduplicates entries', async (t) => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'sl-sunshine-cfg-custom-'));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const cfgPath = path.join(dir, 'sunshine.conf');

  await fs.writeFile(
    cfgPath,
    'port = 47989\r\nbind_address = 192.168.1.50\r\nlan_discovery = disabled\r\n',
    'utf8'
  );

  const offResult = await syncRemoteOnlyConfig(cfgPath, false);
  assert.equal(offResult.changed, true);
  assert.equal(
    await fs.readFile(cfgPath, 'utf8'),
    'port = 47989\r\nbind_address = 192.168.1.50\r\nlan_discovery = enabled\r\n'
  );

  // Missing file when disabling is a no-op; enabling creates it.
  const missingCfg = path.join(dir, 'nested', 'sunshine.conf');
  assert.equal((await syncRemoteOnlyConfig(missingCfg, false)).changed, false);
  assert.equal((await syncRemoteOnlyConfig(missingCfg, true)).changed, true);
  assert.equal(
    await fs.readFile(missingCfg, 'utf8'),
    'bind_address = 127.0.0.1\nlan_discovery = disabled\n'
  );
});

test('applyRemoteOnlyModeChange guards active streams, updates EasyTier UPnP, restarts host, and rolls back on failure', async () => {
  const events = [];
  let persisted = false;
  let phase = 'running';
  let sessions = [{}];
  let failNextStart = false;

  const host = {
    getState: () => ({ phase }),
    refresh: async () => ({ sessions }),
    stop: async () => { events.push('host.stop'); phase = 'stopped'; },
    start: async () => {
      events.push('host.start');
      if (failNextStart) {
        failNextStart = false;
        throw new Error('boom');
      }
      phase = 'running';
    }
  };

  // Busy stream guard refuses toggle without mutating state.
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    host,
    persistMode: async (v) => { events.push(`persist:${v}`); persisted = v; },
    syncConfigMode: async (v) => { events.push(`sync:${v}`); return { previousBindAddress: '' }; },
    updateEasyTierDisableUpnp: async (v) => { events.push(`et:${v}`); }
  }), /remoteOnlyChangeBusy/);
  assert.deepEqual(events, []);
  assert.equal(persisted, false);

  // Succeeds when idle and restarts host.
  sessions = [];
  const res = await applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    host,
    persistMode: async (v) => { events.push(`persist:${v}`); persisted = v; },
    syncConfigMode: async (v) => { events.push(`sync:${v}`); return { previousBindAddress: '10.0.0.2' }; },
    updateEasyTierDisableUpnp: async (v) => { events.push(`et:${v}`); },
    syncRemoteAccess: async () => { events.push('syncRemoteAccess'); },
    refreshDisplay: async () => { events.push('refreshDisplay'); }
  });
  assert.deepEqual(res, { enabled: true, restarted: true });
  assert.equal(persisted, true);
  assert.deepEqual(events, [
    'persist:true',
    'sync:true',
    'et:true',
    'host.stop',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay'
  ]);

  // Rollback on restart failure restores previous state and previous custom bind address.
  events.length = 0;
  failNextStart = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    host,
    persistMode: async (v) => { events.push(`persist:${v}`); persisted = v; },
    syncConfigMode: async (v, opts) => {
      events.push(`sync:${v}:${opts?.restoreBindAddress || ''}`);
      return { previousBindAddress: '10.0.0.2' };
    },
    updateEasyTierDisableUpnp: async (v) => { events.push(`et:${v}`); }
  }), /boom/);
  assert.equal(persisted, false);
  assert.deepEqual(events, [
    'persist:true',
    'sync:true:',
    'et:true',
    'host.stop',
    'host.start',
    'persist:false',
    'sync:false:10.0.0.2',
    'et:false',
    'host.start'
  ]);
});
