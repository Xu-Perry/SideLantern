const assert = require('node:assert/strict');
const test = require('node:test');
const { applyHostPortChange, suggestCoexistencePort } = require('../lib/host-port.cjs');

function makeFakeHost({ phase = 'stopped', sessions = [] } = {}) {
  const calls = [];
  let currentPhase = phase;
  return {
    calls,
    getState: () => ({ phase: currentPhase, sessions }),
    async refresh() {
      calls.push('refresh');
      return { phase: currentPhase, sessions };
    },
    async stop() {
      calls.push('stop');
      currentPhase = 'stopped';
    },
    async start() {
      calls.push('start');
      currentPhase = 'running';
    }
  };
}

test('applyHostPortChange restarts a running host, syncs config & tailscale, and persists port', async () => {
  const events = [];
  const host = makeFakeHost({ phase: 'running', sessions: [] });
  let activePort = 47989;

  const result = await applyHostPortChange({
    rawPort: 48989,
    currentPort: activePort,
    installed: true,
    allowRemoteControl: true,
    host,
    ensurePortsAvailable: async p => { events.push(`preflight:${p}`); },
    persistPort: async p => { events.push(`persist:${p}`); },
    syncConfigPort: async p => { events.push(`syncConf:${p}`); },
    updateTailscaleHosting: async (enabled, p) => { events.push(`ts:${enabled}:${p}`); },
    syncRemoteAccess: async () => { events.push('syncRemote'); },
    refreshDisplay: async () => { events.push('refreshDisplay'); },
    onApplied: p => { activePort = p; }
  });

  assert.deepEqual(result, { port: 48989, restarted: true, started: false });
  assert.equal(activePort, 48989);
  assert.deepEqual(host.calls, ['refresh', 'stop', 'start']);
  assert.deepEqual(events, [
    'preflight:48989',
    'persist:48989',
    'syncConf:48989',
    'ts:true:48989',
    'syncRemote',
    'refreshDisplay'
  ]);
});

test('applyHostPortChange blocks port change while an active stream session is running', async () => {
  const host = makeFakeHost({ phase: 'running', sessions: [{ deviceId: 'dev-1', name: 'iPad' }] });
  let persisted = false;

  await assert.rejects(
    () => applyHostPortChange({
      rawPort: 48989,
      currentPort: 47989,
      installed: true,
      allowRemoteControl: true,
      host,
      ensurePortsAvailable: async () => {},
      persistPort: async () => { persisted = true; },
      syncConfigPort: async () => {},
      updateTailscaleHosting: async () => {},
      translateError: key => `ERR:${key}`
    }),
    /ERR:hostPortChangeBusy/
  );
  assert.equal(persisted, false);
  assert.deepEqual(host.calls, ['refresh']);
});

test('applyHostPortChange fails fast on occupied non-overlapping target port without stopping healthy host', async () => {
  const host = makeFakeHost({ phase: 'running', sessions: [] });
  let persisted = false;

  await assert.rejects(
    () => applyHostPortChange({
      rawPort: 48989,
      currentPort: 47989,
      installed: true,
      allowRemoteControl: true,
      host,
      ensurePortsAvailable: async () => { throw new Error('端口 48989/TCP 已被占用'); },
      persistPort: async () => { persisted = true; },
      syncConfigPort: async () => {},
      updateTailscaleHosting: async () => {}
    }),
    /48989\/TCP/
  );
  assert.equal(persisted, false);
  assert.deepEqual(host.calls, ['refresh']);
});

test('applyHostPortChange recovers from startup port-conflict error state by immediately starting host', async () => {
  const events = [];
  const host = makeFakeHost({ phase: 'error', sessions: null });
  let activePort = 47989;

  const result = await applyHostPortChange({
    rawPort: 48989,
    currentPort: activePort,
    installed: true,
    allowRemoteControl: true,
    host,
    ensurePortsAvailable: async () => { events.push('preflight'); },
    persistPort: async p => { events.push(`persist:${p}`); },
    syncConfigPort: async p => { events.push(`syncConf:${p}`); },
    updateTailscaleHosting: async (enabled, p) => { events.push(`ts:${enabled}:${p}`); },
    syncRemoteAccess: async () => { events.push('syncRemote'); },
    refreshDisplay: async () => { events.push('refreshDisplay'); },
    onApplied: p => { activePort = p; }
  });

  assert.deepEqual(result, { port: 48989, restarted: false, started: true });
  assert.equal(activePort, 48989);
  assert.deepEqual(host.calls, ['start']);
  assert.deepEqual(events, [
    'persist:48989',
    'syncConf:48989',
    'ts:true:48989',
    'syncRemote',
    'refreshDisplay'
  ]);
});

test('applyHostPortChange persists without starting when host is stopped', async () => {
  const host = makeFakeHost({ phase: 'stopped' });
  let activePort = 47989;

  const result = await applyHostPortChange({
    rawPort: 49989,
    currentPort: activePort,
    installed: true,
    allowRemoteControl: false,
    host,
    ensurePortsAvailable: async () => {},
    persistPort: async () => {},
    syncConfigPort: async () => {},
    updateTailscaleHosting: async () => {},
    onApplied: p => { activePort = p; }
  });

  assert.deepEqual(result, { port: 49989, restarted: false, started: false });
  assert.equal(activePort, 49989);
  assert.deepEqual(host.calls, []);
  assert.equal(suggestCoexistencePort(47989), 48989);
  assert.equal(suggestCoexistencePort(48989), 49989);
});
