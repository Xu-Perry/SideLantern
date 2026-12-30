const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const tokenCodec = require('../renderer/easytier-token.js');
const { encodeInviteToken } = require('../lib/easytier.cjs');
const markup = fs.readFileSync(path.join(__dirname, '../renderer/index.html'), 'utf8');
const appSource = fs.readFileSync(path.join(__dirname, '../renderer/app.js'), 'utf8');
const i18nSource = fs.readFileSync(path.join(__dirname, '../renderer/i18n.js'), 'utf8');

function createElement() {
  return {
    children: [],
    handlers: new Map(),
    attributes: new Map(),
    dataset: {},
    value: '',
    hidden: false,
    disabled: false,
    textContent: '',
    className: '',
    addEventListener(name, callback) {
      if (!this.handlers.has(name)) this.handlers.set(name, []);
      this.handlers.get(name).push(callback);
    },
    removeAttribute(name) { this.attributes.delete(name); },
    setAttribute(name, value) { this.attributes.set(name, String(value)); },
    getAttribute(name) { return this.attributes.has(name) ? this.attributes.get(name) : null; },
    append(...children) { this.children.push(...children); },
    replaceChildren(...children) { this.children = [...children]; },
    showModal() { this.open = true; },
    close() { this.open = false; for (const fn of this.handlers.get('close') || []) fn(); },
    focus() {},
    reset() {}
  };
}

function createBaseState(overrides = {}) {
  return {
    phase: 'running',
    allowRemoteControl: true,
    clientOnly: true,
    hostname: 'Deck',
    localDeviceName: 'Steam Deck',
    address: '192.168.1.42:48989',
    devices: [],
    pairings: [],
    sessions: null,
    remoteDevices: [],
    recentHostId: null,
    player: { available: false, phase: 'idle', stats: null },
    remoteAccess: {
      available: true,
      enabled: true,
      phase: 'needs_login',
      ip: '100.64.0.27',
      dnsName: 'deck-sl-server.tail.ts.net',
      hostname: 'Deck',
      wgPort: 41642,
      wgPortFallback: false,
      customListenPort: 0,
      authUrl: 'https://login.tailscale.com/a/test123',
      connectionMode: 'direct',
      directIpFamily: 'ipv4',
      peers: [{ online: true, relay: 'hkg' }],
      error: null
    },
    easytier: {
      available: true,
      enabled: false,
      phase: 'stopped',
      signalingConnected: false,
      ip: '',
      connectionMode: '',
      directIpFamily: '',
      relay: '',
      listenPort: 0,
      listenPortFallback: false,
      customListenPort: 0,
      networkName: 'sl-test-net',
      hasCredentials: true,
      customPeers: [],
      effectivePeers: [],
      peers: [],
      error: null
    },
    clientSettings: {
      resolution: '1280x800',
      fps: 90,
      bitrateKbps: 20000,
      remoteBitrateKbps: 30000,
      codec: 'auto',
      hdr: false,
      displayMode: 'secondary',
      captureSystemKeys: false,
      clipboardSync: true,
      micMode: 'auto',
      mouseMode: 'relative',
      windowMode: 'fullscreen',
      hostAudio: false,
      showStatsOverlay: false
    },
    settings: {
      encoder: 'auto',
      encodingQualityPreset: 'auto',
      maxBitrateMbps: 0,
      hevc: 'auto',
      av1: 'auto',
      audio: true,
      adaptiveStreaming: true,
      clipboardSync: true,
      micForwarding: true
    },
    preferences: { theme: 'dark', launchAtLogin: false, language: 'zh-CN', handheldMode: 'on' },
    display: { available: false },
    version: '0.1.0',
    legacyPairing: false,
    ...overrides
  };
}

function mount(initialState, extraBridge = {}) {
  const elements = new Map();
  const element = (id) => {
    if (!elements.has(id)) elements.set(id, createElement());
    return elements.get(id);
  };
  element('stream-form').elements = Object.fromEntries(
    ['encoder', 'encodingQualityPreset', 'maxBitrateMbps', 'hevc', 'av1', 'audio', 'adaptiveStreaming', 'clipboardSync', 'micForwarding']
      .map((name) => [name, createElement()])
  );
  element('client-settings-form').elements = {
    resolution: element('client-resolution'),
    customWidth: element('client-resolution-width'),
    customHeight: element('client-resolution-height'),
    fps: element('client-fps'),
    bitrateMbps: element('client-bitrate'),
    remoteBitrateMbps: element('client-remote-bitrate'),
    codec: element('client-codec'),
    hdr: element('client-hdr'),
    displayMode: element('client-display-mode'),
    captureSystemKeys: element('client-capture-keys'),
    clipboardSync: element('client-clipboard-sync'),
    micMode: element('client-mic-mode'),
    showStatsOverlay: element('client-stats-overlay'),
    mouseMode: element('client-mouse-mode'),
    windowMode: element('client-window-mode'),
    hostAudio: element('client-host-audio')
  };

  const calls = [];
  let currentState = initialState;
  let publishState = null;
  let captured = null;
  const bridge = {
    async getState() { return currentState; },
    onState(callback) { publishState = callback; return () => {}; },
    async setClientStreamSettings(payload) {
      calls.push(['setClientStreamSettings', payload]);
      currentState = { ...currentState, clientSettings: { ...payload } };
      return currentState;
    },
    async setRemoteAccessEnabled(value) {
      calls.push(['setRemoteAccessEnabled', value]);
      currentState = { ...currentState, remoteAccess: { ...currentState.remoteAccess, enabled: value } };
      return currentState;
    },
    async loginRemoteAccess() {
      calls.push(['loginRemoteAccess']);
      return currentState;
    },
    async logoutRemoteAccess() {
      calls.push(['logoutRemoteAccess']);
      currentState = { ...currentState, remoteAccess: { ...currentState.remoteAccess, enabled: false, phase: 'stopped' } };
      return currentState;
    },
    async setRemoteAccessListenPort(port) {
      calls.push(['setRemoteAccessListenPort', port]);
      currentState = {
        ...currentState,
        remoteAccess: { ...currentState.remoteAccess, customListenPort: port }
      };
      return currentState;
    },
    async copyText(text) {
      calls.push(['copyText', text]);
      return true;
    },
    async setEasyTierPeers(peers) {
      calls.push(['setEasyTierPeers', peers]);
      const normalized = String(peers).split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
      currentState = {
        ...currentState,
        easytier: {
          ...currentState.easytier,
          customPeers: normalized,
          effectivePeers: normalized,
          networkName: currentState.easytier.networkName || 'sl-generated-net'
        }
      };
      return currentState;
    },
    async getEasyTierInvite() {
      calls.push(['getEasyTierInvite']);
      return encodeInviteToken({
        networkName: currentState.easytier.networkName || 'sl-generated-net',
        networkSecret: 'base-secret-0123456789abcdef0123',
        peers: currentState.easytier.customPeers
      });
    },
    async importEasyTierInvite(token) {
      calls.push(['importEasyTierInvite', token]);
      const decoded = tokenCodec.decodeEasyTierToken(token);
      currentState = {
        ...currentState,
        easytier: {
          ...currentState.easytier,
          enabled: true,
          phase: 'running',
          ip: '10.126.126.5',
          customPeers: decoded.peers,
          effectivePeers: decoded.peers,
          networkName: decoded.networkName,
          hasCredentials: true
        }
      };
      return currentState;
    },
    async setEasyTierEnabled(value) {
      calls.push(['setEasyTierEnabled', value]);
      currentState = {
        ...currentState,
        easytier: {
          ...currentState.easytier,
          enabled: value,
          phase: value ? 'starting' : 'stopped',
          networkName: currentState.easytier.networkName || 'sl-generated-net',
          hasCredentials: true
        }
      };
      return currentState;
    },
    async regenerateEasyTier() {
      calls.push(['regenerateEasyTier']);
      return currentState;
    },
    async setEasyTierListenPort(port) {
      calls.push(['setEasyTierListenPort', port]);
      currentState = {
        ...currentState,
        easytier: { ...currentState.easytier, customListenPort: port }
      };
      return currentState;
    },
    ...extraBridge
  };

  const pages = ['devices', 'host', 'client-settings'];
  const nav = pages.map((page) => ({ ...createElement(), dataset: { page } }));
  const sections = pages.map((panel) => ({ ...createElement(), dataset: { panel }, hidden: panel !== 'devices' }));
  const hostTabs = ['overview', 'apps', 'display', 'settings'];
  const hostTabButtons = hostTabs.map((hostTab) => ({ ...createElement(), dataset: { hostTab } }));
  const hostSubPanels = hostTabs.map((hostPanel) => ({ ...createElement(), dataset: { hostPanel }, hidden: hostPanel !== 'overview' }));
  const filterKeys = ['all', 'lan', 'easytier', 'tailscale', 'manual'];
  const filters = filterKeys.map((filter) => ({ ...createElement(), dataset: { filter } }));
  const logSourceKeys = ['all', 'desktop', 'player', 'tsnet', 'easytier', 'sunshine'];
  const logSourceButtons = logSourceKeys.map((logSource) => ({ ...createElement(), dataset: { logSource } }));
  const goButtons = ['host', 'devices'].map((go) => ({ ...createElement(), dataset: { go } }));

  const document = {
    documentElement: createElement(),
    getElementById: (id) => (markup.includes(`id="${id}"`) ? element(id) : null),
    createElement,
    querySelectorAll(selector) {
      if (selector === '[data-page]') return nav;
      if (selector === '[data-panel]') return sections;
      if (selector === '[data-host-tab]') return hostTabButtons;
      if (selector === '[data-host-panel]') return hostSubPanels;
      if (selector === '[data-filter]') return filters;
      if (selector === '[data-log-source]') return logSourceButtons;
      if (selector === '[data-go]') return goButtons;
      if (selector === '[data-i18n]') return [{ ...createElement(), dataset: { i18n: 'appSettings' } }];
      if (selector === '[data-i18n-tip]') return [{ ...createElement(), dataset: { i18nTip: 'clientRemoteBitrateTip' } }];
      return [];
    }
  };
  const window = {
    sideLantern: bridge,
    sideLanternEasyTierToken: tokenCodec,
    sideLanternBigPicture: {
      render(snapshot, ctx) {
        captured = { snapshot, ctx };
      }
    },
    addEventListener() {},
    screen: { width: 1280, height: 800 },
    devicePixelRatio: 1
  };
  const context = vm.createContext({
    document,
    window,
    setTimeout,
    clearTimeout,
    queueMicrotask,
    console
  });
  vm.runInContext(i18nSource, context);
  vm.runInContext(appSource, context);
  return {
    element,
    calls,
    document,
    getCaptured: () => captured,
    publish: (state) => {
      currentState = state;
      publishState?.(state);
    }
  };
}

const nextTurn = () => new Promise((resolve) => setImmediate(resolve));
async function settle() {
  await nextTurn();
  await nextTurn();
  await nextTurn();
}

function lastNotice(renderer) {
  const notice = renderer.element('bp-notice');
  const message = renderer.element('bp-notice-message');
  return { hidden: notice.hidden, text: message.textContent, className: notice.className };
}

test('BigPicture Tailscale actions reuse existing backend IPC and validate listen ports', async () => {
  const renderer = mount(createBaseState());
  await settle();
  const { ctx } = renderer.getCaptured();
  assert.ok(ctx, 'BigPicture context must be rendered');

  assert.equal(await ctx.onTailscaleLogin(), true);
  assert.deepEqual(renderer.calls.at(-1), ['loginRemoteAccess']);

  await ctx.onTailscaleCopyAuthUrl('https://login.tailscale.com/a/test123');
  assert.deepEqual(renderer.calls.at(-1), ['copyText', 'https://login.tailscale.com/a/test123']);
  assert.equal(lastNotice(renderer).hidden, false);

  await ctx.onTailscaleListenPortApply('41643');
  assert.deepEqual(renderer.calls.at(-1), ['setRemoteAccessListenPort', 41643]);
  assert.equal(lastNotice(renderer).hidden, false);

  const callsBeforeInvalid = renderer.calls.length;
  const invalidResult = await ctx.onTailscaleListenPortApply('99999');
  assert.equal(invalidResult, false);
  assert.equal(renderer.calls.length, callsBeforeInvalid, 'invalid port must not call backend');
  assert.match(lastNotice(renderer).text, /1024–65535/);

  ctx.onTailscaleLogout();
  renderer.element('confirm-action').handlers.get('click')[0]();
  await settle();
  assert.deepEqual(renderer.calls.at(-1), ['logoutRemoteAccess']);
});

test('BigPicture EasyTier apply edits network credentials through invite token IPC without invented APIs', async () => {
  const renderer = mount(createBaseState());
  await settle();
  const { ctx } = renderer.getCaptured();

  const result = await ctx.onEasyTierApply({
    networkName: 'my-home-net',
    networkSecret: 'new-secret-0123456789abcdef',
    peers: 'tcp://node.example.com:11010\nudp://node2.example.com:11010'
  });
  assert.equal(result, true);
  assert.deepEqual(
    renderer.calls.slice(0, 3).map(([name]) => name),
    ['setEasyTierPeers', 'getEasyTierInvite', 'importEasyTierInvite']
  );
  const token = renderer.calls[2][1];
  assert.ok(token.startsWith('sl-et://v1/'));
  assert.deepEqual(tokenCodec.decodeEasyTierToken(token), {
    networkName: 'my-home-net',
    networkSecret: 'new-secret-0123456789abcdef',
    peers: ['tcp://node.example.com:11010', 'udp://node2.example.com:11010']
  });
  assert.equal(lastNotice(renderer).hidden, false);
  assert.equal(renderer.getCaptured().snapshot.easytier.networkName, 'my-home-net');

  // Secret blank keeps the existing backend secret while changing the network name.
  renderer.calls.length = 0;
  renderer.publish(createBaseState({
    easytier: {
      ...createBaseState().easytier,
      customPeers: ['tcp://node.example.com:11010'],
      effectivePeers: ['tcp://node.example.com:11010']
    }
  }));
  await settle();
  const ctx2 = renderer.getCaptured().ctx;
  await ctx2.onEasyTierApply({
    networkName: 'renamed-net',
    networkSecret: '',
    peers: 'tcp://node.example.com:11010'
  });
  const token2 = renderer.calls.find(([name]) => name === 'importEasyTierInvite')?.[1];
  const decoded2 = tokenCodec.decodeEasyTierToken(token2);
  assert.equal(decoded2.networkName, 'renamed-net');
  assert.equal(decoded2.networkSecret, 'base-secret-0123456789abcdef0123');
});

test('BigPicture EasyTier peers-only apply connects and guard actions surface notices', async () => {
  const renderer = mount(createBaseState());
  await settle();
  const { ctx } = renderer.getCaptured();

  // Enabling without a configured node must not call the backend.
  ctx.onToggleEasyTier(true);
  await settle();
  assert.equal(renderer.calls.some(([name]) => name === 'setEasyTierEnabled'), false);
  assert.equal(lastNotice(renderer).hidden, false);

  renderer.calls.length = 0;
  const ok = await ctx.onEasyTierApply({
    networkName: '',
    networkSecret: '',
    peers: 'tcp://node.example.com:11010'
  });
  assert.equal(ok, true);
  assert.deepEqual(renderer.calls.map(([name]) => name), ['setEasyTierPeers', 'setEasyTierEnabled']);
  assert.deepEqual(renderer.calls[1], ['setEasyTierEnabled', true]);

  // Copy invite + import invite + listen port use existing IPC handlers.
  renderer.calls.length = 0;
  ctx.onEasyTierCopyInvite();
  await settle();
  assert.deepEqual(renderer.calls.map(([name]) => name), ['getEasyTierInvite', 'copyText']);

  const pasted = tokenCodec.encodeEasyTierToken({
    networkName: 'sl-joined-net',
    networkSecret: 'joined-secret-0123456789abcdef',
    peers: ['tcp://joined.example.com:11010']
  });
  await ctx.onEasyTierImportInvite(pasted);
  assert.deepEqual(renderer.calls.at(-1), ['importEasyTierInvite', pasted]);

  await ctx.onEasyTierListenPortApply('11013');
  assert.deepEqual(renderer.calls.at(-1), ['setEasyTierListenPort', 11013]);

  ctx.onEasyTierRegenerate();
  renderer.element('confirm-action').handlers.get('click')[0]();
  await settle();
  assert.deepEqual(renderer.calls.at(-1), ['regenerateEasyTier']);
});

test('BigPicture bitrate slider changes are queued optimistically and persist the latest value', async () => {
  const renderer = mount(createBaseState());
  await settle();
  let { ctx, snapshot } = renderer.getCaptured();
  assert.equal(snapshot.clientSettings.remoteBitrateKbps, 30000);

  ctx.onSaveClientSettings({ remoteBitrateKbps: 45000 });
  ctx.onSaveClientSettings({ remoteBitrateKbps: 75000 });
  await settle();
  const saves = renderer.calls.filter(([name]) => name === 'setClientStreamSettings');
  assert.ok(saves.length >= 1);
  const finalSave = saves.at(-1)[1];
  assert.equal(finalSave.remoteBitrateKbps, 75000);
  assert.equal(finalSave.resolution, '1280x800');
  assert.equal(finalSave.fps, 90);
  await settle();
  snapshot = renderer.getCaptured().snapshot;
  assert.equal(snapshot.clientSettings.remoteBitrateKbps, 75000);
  ctx = renderer.getCaptured().ctx;

  ctx.onDismissNotice();
  await settle();
  assert.equal(renderer.element('bp-notice').hidden, true);
});
