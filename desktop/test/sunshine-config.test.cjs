const assert = require('node:assert/strict');
const fs = require('node:fs/promises');
const os = require('node:os');
const path = require('node:path');
const test = require('node:test');
const {
  LOOPBACK_BIND_ADDRESS,
  applyRemoteOnlyModeChange,
  resolveEffectiveRemoteOnlyConfig,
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

test('syncRemoteOnlyConfig preserves and restores custom non-loopback bind_address when requested', async (t) => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'sl-sunshine-cfg-custom-'));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const cfgPath = path.join(dir, 'sunshine.conf');

  await fs.writeFile(
    cfgPath,
    'port = 47989\r\nbind_address = 192.168.1.50\r\nlan_discovery = enabled\r\n',
    'utf8'
  );

  // Turning ON captures the prior custom bind_address.
  const onResult = await syncRemoteOnlyConfig(cfgPath, true);
  assert.equal(onResult.changed, true);
  assert.equal(onResult.previousBindAddress, '192.168.1.50');
  assert.equal(
    await fs.readFile(cfgPath, 'utf8'),
    'port = 47989\r\nbind_address = 127.0.0.1\r\nlan_discovery = disabled\r\n'
  );

  // Turning OFF with restoreBindAddress restores the custom bind_address cleanly.
  const offRestored = await syncRemoteOnlyConfig(cfgPath, false, { restoreBindAddress: onResult.previousBindAddress });
  assert.equal(offRestored.changed, true);
  assert.equal(
    await fs.readFile(cfgPath, 'utf8'),
    'port = 47989\r\nbind_address = 192.168.1.50\r\nlan_discovery = enabled\r\n'
  );

  // Turning OFF without restoreBindAddress leaves an unrelated custom bind_address untouched.
  await fs.writeFile(
    cfgPath,
    'port = 47989\r\nbind_address = 192.168.1.50\r\nlan_discovery = disabled\r\n',
    'utf8'
  );
  const offUntouched = await syncRemoteOnlyConfig(cfgPath, false);
  assert.equal(offUntouched.changed, true);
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

test('applyRemoteOnlyModeChange guards active host and client streams, preserves bind_address, and rolls back atomically', async () => {
  const events = [];
  let persisted = false;
  let savedBind = '';
  let phase = 'running';
  let sessions = [{}];
  let failSync = false;
  let failStop = false;
  let failNextStart = false;
  let failPersist = false;
  let playerActive = false;
  let easyTierRestarting = false;

  const host = {
    getState: () => ({ phase }),
    refresh: async () => ({ sessions }),
    stop: async () => {
      events.push('host.stop');
      if (failStop) {
        failStop = false;
        throw new Error('stop-boom');
      }
      phase = 'stopped';
    },
    start: async () => {
      events.push('host.start');
      if (failNextStart) {
        failNextStart = false;
        throw new Error('start-boom');
      }
      phase = 'running';
    }
  };

  const makeDeps = (overrides = {}) => ({
    host,
    isPlayerActive: () => playerActive,
    willRestartEasyTier: () => easyTierRestarting,
    persistMode: async (v, opts) => {
      events.push(`persist:${v}:${opts?.previousBindAddress || ''}`);
      if (failPersist) {
        failPersist = false;
        throw new Error('persist-boom');
      }
      persisted = v;
      savedBind = opts?.previousBindAddress || '';
    },
    syncConfigMode: async (v, opts) => {
      events.push(`sync:${v}:${opts?.restoreBindAddress || ''}`);
      if (failSync) {
        failSync = false;
        throw new Error('sync-boom');
      }
      return { previousBindAddress: v ? '10.0.0.2' : '' };
    },
    updateEasyTierDisableUpnp: async (v) => { events.push(`et:${v}`); },
    syncRemoteAccess: async () => { events.push('syncRemoteAccess'); },
    refreshDisplay: async () => { events.push('refreshDisplay'); },
    ...overrides
  });

  // Busy host stream guard refuses toggle without mutating state.
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /remoteOnlyChangeBusy/);
  assert.deepEqual(events, []);
  assert.equal(persisted, false);

  // Busy outbound client stream guard blocks toggle when EasyTier would restart.
  sessions = [];
  playerActive = true;
  easyTierRestarting = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /remoteOnlyClientStreamBusy/);
  assert.deepEqual(events, []);

  // Outbound client stream does not block when EasyTier will not restart.
  easyTierRestarting = false;
  const enabledRes = await applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  });
  assert.deepEqual(enabledRes, { enabled: true, restarted: true, previousBindAddress: '10.0.0.2' });
  assert.equal(persisted, true);
  assert.equal(savedBind, '10.0.0.2');
  assert.deepEqual(events, [
    'sync:true:',
    'host.stop',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay',
    'et:true',
    'persist:true:10.0.0.2'
  ]);

  // Disabling passes saved custom bind_address for restoration and clears savedBind.
  events.length = 0;
  playerActive = false;
  const disabledRes = await applyRemoteOnlyModeChange({
    enabled: false,
    currentEnabled: true,
    savedBindAddress: savedBind,
    ...makeDeps()
  });
  assert.deepEqual(disabledRes, { enabled: false, restarted: true, previousBindAddress: '' });
  assert.equal(persisted, false);
  assert.equal(savedBind, '');
  assert.deepEqual(events, [
    'sync:false:10.0.0.2',
    'host.stop',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay',
    'et:false',
    'persist:false:'
  ]);

  // Rollback on syncConfigMode failure never stops host, updates EasyTier, or persists.
  events.length = 0;
  failSync = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /sync-boom/);
  assert.equal(persisted, false);
  assert.deepEqual(events, ['sync:true:']);

  // Rollback on host.stop failure restores sunshine.conf and does not blindly call host.start or persist.
  events.length = 0;
  failStop = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /stop-boom/);
  assert.equal(persisted, false);
  assert.deepEqual(events, ['sync:true:', 'host.stop', 'sync:false:10.0.0.2']);

  // Rollback on host.start failure restores sunshine.conf and restarts host without committing preference.
  events.length = 0;
  failNextStart = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /start-boom/);
  assert.equal(persisted, false);
  assert.deepEqual(events, [
    'sync:true:',
    'host.stop',
    'host.start',
    'sync:false:10.0.0.2',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay'
  ]);

  // Rollback on persistMode failure reverts sunshine.conf, EasyTier disableUpnp, and restarts host back on prior mode.
  events.length = 0;
  failPersist = true;
  await assert.rejects(() => applyRemoteOnlyModeChange({
    enabled: true,
    currentEnabled: false,
    ...makeDeps()
  }), /persist-boom/);
  assert.equal(persisted, false);
  assert.deepEqual(events, [
    'sync:true:',
    'host.stop',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay',
    'et:true',
    'persist:true:10.0.0.2',
    'sync:false:10.0.0.2',
    'et:false',
    'host.stop',
    'host.start',
    'syncRemoteAccess',
    'refreshDisplay'
  ]);
});

test('applyRemoteOnlyModeChange and resolveEffectiveRemoteOnlyConfig prevent stale preference reversion during live Electron restarts', async (t) => {
  const dir = await fs.mkdtemp(path.join(os.tmpdir(), 'sl-sunshine-live-'));
  t.after(() => fs.rm(dir, { recursive: true, force: true }));
  const cfgPath = path.join(dir, 'sunshine.conf');
  await fs.writeFile(
    cfgPath,
    'port = 47989\nbind_address = 127.0.0.1\nlan_discovery = disabled\n',
    'utf8'
  );

  let preferences = { remoteOnlyMode: true, remoteOnlyPreviousBindAddress: '' };
  let pendingRemoteOnly = null;
  let phase = 'running';
  const launchedConfigs = [];
  let failNextStart = false;
  let failPersist = false;

  const openPrivateHost = async () => {
    const effective = resolveEffectiveRemoteOnlyConfig(preferences, pendingRemoteOnly);
    await syncRemoteOnlyConfig(cfgPath, effective.enabled, {
      restoreBindAddress: effective.restoreBindAddress
    });
    launchedConfigs.push(await fs.readFile(cfgPath, 'utf8'));
    if (failNextStart) {
      failNextStart = false;
      throw new Error('launch-failed');
    }
  };

  const host = {
    getState: () => ({ phase }),
    refresh: async () => ({ sessions: [] }),
    stop: async () => { phase = 'stopped'; },
    start: async () => {
      await openPrivateHost();
      phase = 'running';
    }
  };

  const toggle = enabled => applyRemoteOnlyModeChange({
    enabled,
    currentEnabled: preferences.remoteOnlyMode,
    savedBindAddress: preferences.remoteOnlyPreviousBindAddress,
    host,
    syncConfigMode: (next, options) => syncRemoteOnlyConfig(cfgPath, next, options),
    onPendingModeChange: pending => { pendingRemoteOnly = pending; },
    persistMode: async (next, { previousBindAddress = '' } = {}) => {
      if (failPersist) {
        failPersist = false;
        throw new Error('persist-failed');
      }
      preferences = {
        remoteOnlyMode: next,
        remoteOnlyPreviousBindAddress: next ? previousBindAddress : ''
      };
    }
  });

  // Live toggle true -> false must NOT revert sunshine.conf back to 127.0.0.1 / disabled.
  await toggle(false);
  assert.equal(pendingRemoteOnly, null);
  assert.equal(preferences.remoteOnlyMode, false);
  assert.equal(launchedConfigs.at(-1), 'port = 47989\nlan_discovery = enabled\n');
  assert.equal(await fs.readFile(cfgPath, 'utf8'), 'port = 47989\nlan_discovery = enabled\n');

  // Live toggle false -> true must stay locked to loopback before launch.
  await toggle(true);
  assert.equal(pendingRemoteOnly, null);
  assert.equal(preferences.remoteOnlyMode, true);
  assert.equal(
    launchedConfigs.at(-1),
    `port = 47989\nlan_discovery = disabled\nbind_address = ${LOOPBACK_BIND_ADDRESS}\n`
  );

  // Start failure during true -> false rolls back both sunshine.conf and pending override.
  launchedConfigs.length = 0;
  failNextStart = true;
  await assert.rejects(() => toggle(false), /launch-failed/);
  assert.equal(pendingRemoteOnly, null);
  assert.equal(preferences.remoteOnlyMode, true);
  assert.equal(launchedConfigs.length, 2);
  assert.equal(launchedConfigs[0], 'port = 47989\nlan_discovery = enabled\n');
  assert.equal(
    launchedConfigs[1],
    `port = 47989\nlan_discovery = disabled\nbind_address = ${LOOPBACK_BIND_ADDRESS}\n`
  );
  assert.equal(
    await fs.readFile(cfgPath, 'utf8'),
    `port = 47989\nlan_discovery = disabled\nbind_address = ${LOOPBACK_BIND_ADDRESS}\n`
  );

  // Persist failure during true -> false rolls back sunshine.conf and restarts in previous mode.
  launchedConfigs.length = 0;
  failPersist = true;
  await assert.rejects(() => toggle(false), /persist-failed/);
  assert.equal(pendingRemoteOnly, null);
  assert.equal(preferences.remoteOnlyMode, true);
  assert.equal(launchedConfigs.length, 2);
  assert.equal(launchedConfigs[0], 'port = 47989\nlan_discovery = enabled\n');
  assert.equal(
    launchedConfigs[1],
    `port = 47989\nlan_discovery = disabled\nbind_address = ${LOOPBACK_BIND_ADDRESS}\n`
  );

  // Normal startup self-heals a stale loopback sunshine.conf when remoteOnlyMode is false.
  preferences = { remoteOnlyMode: false, remoteOnlyPreviousBindAddress: '192.168.1.9' };
  await openPrivateHost();
  assert.equal(
    await fs.readFile(cfgPath, 'utf8'),
    'port = 47989\nlan_discovery = enabled\nbind_address = 192.168.1.9\n'
  );
});
