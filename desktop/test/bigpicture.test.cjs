const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const i18n = require('../renderer/i18n.js');
const tokenCodec = require('../renderer/easytier-token.js');
const { encodeInviteToken } = require('../lib/easytier.cjs');
const rendererDir = path.resolve(__dirname, '../renderer');

function createDom() {
  const nodes = new Map();
  let activeElement = null;

  function makeNode(tagName, id = '') {
    const handlers = new Map();
    const attrs = new Map();
    const classes = new Set();
    const styleProps = new Map();
    const node = {
      tagName: tagName.toUpperCase(),
      id,
      type: '',
      disabled: false,
      hidden: false,
      value: '',
      textContent: '',
      innerHTML: '',
      dataset: {},
      children: [],
      className: '',
      style: {
        setProperty(name, value) { styleProps.set(name, String(value)); },
        getPropertyValue(name) { return styleProps.get(name) || ''; }
      },
      classList: {
        add: (name) => classes.add(name),
        remove: (name) => classes.delete(name),
        contains: (name) => classes.has(name)
      },
      setAttribute(k, v) {
        attrs.set(k, String(v));
        if (k.startsWith('data-')) {
          const prop = k.slice(5).replace(/-([a-z])/g, (_, ch) => ch.toUpperCase());
          this.dataset[prop] = String(v);
        }
      },
      getAttribute(k) {
        return attrs.has(k) ? attrs.get(k) : null;
      },
      removeAttribute(k) {
        attrs.delete(k);
      },
      addEventListener(type, fn) {
        if (!handlers.has(type)) handlers.set(type, []);
        handlers.get(type).push(fn);
      },
      dispatchEvent(event) {
        for (const fn of handlers.get(event.type) || []) fn(event);
        return true;
      },
      click() {
        if (!this.disabled) {
          for (const fn of handlers.get('click') || []) fn({ target: this });
        }
      },
      focus() {
        activeElement = this;
      },
      append(...items) {
        this.children.push(...items);
      },
      replaceChildren(...items) {
        this.children = [...items];
      },
      contains(target) {
        if (target === this) return true;
        return this.children.some((child) => typeof child.contains === 'function' && child.contains(target));
      },
      querySelectorAll(selector) {
        const out = [];
        const walk = (n) => {
          for (const child of n.children || []) {
            if (selector === '[data-bp-focus-key]' && child.dataset?.bpFocusKey !== undefined) out.push(child);
            else if (selector === '[data-bp-tab]' && child.dataset?.bpTab !== undefined) out.push(child);
            else if (selector === '[data-bp-view]' && child.dataset?.bpView !== undefined) out.push(child);
            walk(child);
          }
        };
        walk(this);
        return out;
      }
    };
    return node;
  }

  function register(id, tag = 'div') {
    const n = makeNode(tag, id);
    nodes.set(id, n);
    return n;
  }

  const shell = register('bigpicture-shell');
  register('bp-tab-home', 'button').dataset.bpTab = 'home';
  register('bp-tab-settings', 'button').dataset.bpTab = 'settings';
  register('bp-tab-host', 'button').dataset.bpTab = 'host';
  register('bp-net-dot', 'span');
  register('bp-net-label', 'span');
  register('bp-network-pill', 'button');
  register('bp-clock', 'span');
  register('bp-stream-banner');
  register('bp-hero');
  register('bp-rail');
  register('bp-rail-count', 'span');
  register('bp-settings-cats');
  register('bp-settings-content');
  register('bp-host-grid');
  register('bp-network-sheet').hidden = true;
  register('bp-network-sheet-body');
  register('bp-network-sheet-close', 'button');
  register('bp-notice-dismiss', 'button');
  register('bp-notice').hidden = true;
  register('bp-notice-message');
  register('bp-toggle-desktop', 'button');
  register('bp-stop-stream', 'button');

  const doc = {
    documentElement: { dataset: { handheld: 'true', clientOnly: 'false' } },
    get activeElement() { return activeElement; },
    createElement: (tag) => makeNode(tag),
    createElementNS: (_ns, tag) => makeNode(tag),
    createTextNode: (text) => ({ nodeType: 3, textContent: text, children: [] }),
    getElementById: (id) => nodes.get(id) || null,
    querySelectorAll: (sel) => {
      if (sel === '[data-bp-tab]') return [nodes.get('bp-tab-home'), nodes.get('bp-tab-settings'), nodes.get('bp-tab-host')];
      if (sel === '[data-bp-view]') return [];
      return shell.querySelectorAll(sel);
    }
  };

  return { doc, nodes, getActive: () => activeElement, setActive: (n) => { activeElement = n; } };
}

function loadBigPicture(dom) {
  const origDoc = global.document;
  const origWin = global.window;
  global.document = dom.doc;
  global.window = { sideLanternI18n: i18n };
  const bpPath = require.resolve('../renderer/bigpicture.js');
  delete require.cache[bpPath];
  const bp = require(bpPath);
  return {
    bp,
    cleanup() {
      dom.doc.documentElement.dataset.handheld = 'false';
      bp.render(null);
      delete require.cache[bpPath];
      global.document = origDoc;
      global.window = origWin;
    }
  };
}

function findByFocusKey(root, key) {
  return root.querySelectorAll('[data-bp-focus-key]').find((n) => n.dataset.bpFocusKey === key) || null;
}

function findByClass(root, className) {
  const matches = [];
  const walk = (node) => {
    for (const child of node.children || []) {
      if (typeof child !== 'object' || !child) continue;
      if (String(child.className || '').split(/\s+/).includes(className)) matches.push(child);
      walk(child);
    }
  };
  walk(root);
  return matches;
}

function collectText(node) {
  let text = typeof node.textContent === 'string' ? node.textContent : '';
  for (const child of node.children || []) {
    if (typeof child === 'string') text += child;
    else if (child && typeof child === 'object') text += collectText(child);
  }
  return text;
}

function dispatchInput(node, type, value) {
  if (value !== undefined) node.value = String(value);
  node.dispatchEvent({ type, bubbles: true, target: node });
}

function makeRichNetworkSnapshot() {
  return {
    clientOnly: true,
    remoteDevices: [],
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
      connectionMode: 'direct',
      directIpFamily: 'ipv4',
      authUrl: 'https://login.tailscale.com/a/abc123',
      peers: [{ online: true, relay: 'hkg' }],
      error: null
    },
    easytier: {
      available: true,
      enabled: true,
      phase: 'running',
      signalingConnected: true,
      ip: '10.126.126.5',
      connectionMode: 'direct',
      directIpFamily: 'ipv4',
      relay: '',
      listenPort: 11012,
      listenPortFallback: false,
      customListenPort: 0,
      networkName: 'sl-test-net',
      hasCredentials: true,
      customPeers: ['tcp://node.example.com:11010'],
      effectivePeers: ['tcp://node.example.com:11010'],
      peers: [{ online: true }],
      error: null
    },
    clientSettings: { remoteBitrateKbps: 30000, bitrateKbps: 20000 },
    preferences: { language: 'zh-CN', theme: 'dark', handheldMode: 'on' }
  };
}

test('bigpicture host pills send explicit target booleans and do not invert already-active state', () => {
  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    const calls = [];
    const snap = {
      clientOnly: false,
      allowRemoteControl: true,
      phase: 'running',
      remoteOnlyMode: false,
      remoteDevices: [],
      preferences: { language: 'zh-CN', theme: 'dark', handheldMode: 'on', remoteOnlyMode: false }
    };
    bp.render(snap, {
      language: 'zh-CN',
      onToggleAllowRemote: (next) => calls.push(['allow', next]),
      onToggleRemoteOnly: (next) => calls.push(['remoteOnly', next])
    });
    const grid = dom.nodes.get('bp-host-grid');
    // Already true -> clicking true must NOT fire
    findByFocusKey(grid, 'host-pill:allowRemote:true').click();
    assert.deepEqual(calls, []);
    // Clicking false fires explicit false
    findByFocusKey(grid, 'host-pill:allowRemote:false').click();
    assert.deepEqual(calls, [['allow', false]]);
    // RemoteOnly already false -> clicking false must NOT fire; clicking true fires true
    findByFocusKey(grid, 'host-pill:remoteOnly:false').click();
    assert.deepEqual(calls, [['allow', false]]);
    findByFocusKey(grid, 'host-pill:remoteOnly:true').click();
    assert.deepEqual(calls, [['allow', false], ['remoteOnly', true]]);
  } finally {
    cleanup();
  }
});

test('bigpicture preserves focused element across render() via data-bp-focus-key', () => {
  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    const snap = {
      clientOnly: true,
      remoteDevices: [
        { id: 'd1', name: 'FUXI', address: '192.168.1.10', port: 47989, platform: 'windows', route: 'lan', online: true, paired: true }
      ],
      clientSettings: { resolution: '1280x800', fps: 90, codec: 'hevc', displayMode: 'secondary' },
      preferences: { language: 'zh-CN', theme: 'dark', handheldMode: 'on' }
    };
    bp.render(snap, { language: 'zh-CN' });
    const heroPrimary = findByFocusKey(dom.nodes.get('bp-hero'), 'hero:primary');
    assert.ok(heroPrimary);
    heroPrimary.focus();
    heroPrimary.classList.add('gamepad-focus');

    // Trigger re-render -> DOM node is replaced, focus must move to the new hero:primary node
    bp.render({ ...snap, localDeviceName: 'Updated' }, { language: 'zh-CN' });
    const newPrimary = findByFocusKey(dom.nodes.get('bp-hero'), 'hero:primary');
    assert.notEqual(newPrimary, heroPrimary);
    assert.equal(dom.getActive(), newPrimary);
    assert.equal(newPrimary.classList.contains('gamepad-focus'), true);
  } finally {
    cleanup();
  }
});

test('bigpicture disables unavailable Tailscale/EasyTier toggles and highlights default 30M bitrate', () => {
  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    const toggleCalls = [];
    const snap = {
      clientOnly: true,
      remoteDevices: [],
      remoteAccess: { available: false, enabled: false, phase: 'stopped' },
      easytier: { available: false, enabled: false, phase: 'stopped' },
      clientSettings: { remoteBitrateKbps: 30000 },
      preferences: { language: 'en', theme: 'dark', handheldMode: 'on' }
    };
    const ctx = {
      language: 'en',
      onToggleTailscale: (v) => toggleCalls.push(['ts', v]),
      onToggleEasyTier: (v) => toggleCalls.push(['et', v])
    };
    bp.render(snap, ctx);

    // Open Network settings category
    findByFocusKey(dom.nodes.get('bp-settings-cats'), 'set-cat:network').click();
    const content = dom.nodes.get('bp-settings-content');
    const pill30 = findByFocusKey(content, 'set-pill:remoteBitrate:30');
    assert.ok(pill30, 'default 30M bitrate pill must be rendered');
    assert.equal(pill30.getAttribute('aria-pressed'), 'true');

    const tsOnBtn = findByFocusKey(content, 'set-pill:tailscale:true');
    const etOnBtn = findByFocusKey(content, 'set-pill:easytier:true');
    assert.equal(tsOnBtn.disabled, true);
    assert.equal(etOnBtn.disabled, true);
    tsOnBtn.click();
    etOnBtn.click();
    assert.deepEqual(toggleCalls, []);

    // Open network quick sheet and verify unavailable buttons stay disabled too
    dom.nodes.get('bp-network-pill').click();
    const sheetBody = dom.nodes.get('bp-network-sheet-body');
    const sheetTsBtn = findByFocusKey(sheetBody, 'net:tailscale');
    const sheetEtBtn = findByFocusKey(sheetBody, 'net:easytier');
    assert.equal(sheetTsBtn.disabled, true);
    assert.equal(sheetEtBtn.disabled, true);
    sheetTsBtn.click();
    sheetEtBtn.click();
    assert.deepEqual(toggleCalls, []);

    // Leaving Big-Picture mode explicitly hides #bp-network-sheet
    dom.doc.documentElement.dataset.handheld = 'false';
    bp.render(snap, ctx);
    assert.equal(dom.nodes.get('bp-network-sheet').hidden, true);
  } finally {
    cleanup();
  }
});

test('ensureAppsLoaded applies retry cooldown on failed host details fetch and index.html has CSP-clean markup', async () => {
  const indexHtml = fs.readFileSync(path.join(rendererDir, 'index.html'), 'utf8');
  assert.match(indexHtml, /id="bp-notice"/);
  assert.match(indexHtml, /id="bp-network-sheet-body" class="bp-net-sheet-body"/);
  assert.doesNotMatch(indexHtml, /id="bp-network-sheet-body"[^>]*style=/);
  assert.ok(
    indexHtml.indexOf('src="./easytier-token.js"') > 0 &&
    indexHtml.indexOf('src="./easytier-token.js"') < indexHtml.indexOf('src="./bigpicture.js"') &&
    indexHtml.indexOf('src="./bigpicture.js"') < indexHtml.indexOf('src="./app.js"'),
    'easytier-token.js must load before bigpicture.js and app.js in index.html'
  );

  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    let calls = 0;
    const snap = {
      clientOnly: true,
      remoteDevices: [
        { id: 'd1', name: 'FUXI', address: '192.168.1.10', port: 47989, platform: 'windows', route: 'lan', online: true, paired: true }
      ],
      clientSettings: { resolution: '1280x800', fps: 90, codec: 'hevc', displayMode: 'secondary' },
      preferences: { language: 'zh-CN', theme: 'dark', handheldMode: 'on' }
    };
    const ctx = {
      language: 'zh-CN',
      api: {
        getRemoteHostDetails: async () => {
          calls += 1;
          throw new Error('host unreachable');
        }
      }
    };
    bp.render(snap, ctx);
    await new Promise((r) => setImmediate(r));
    bp.render(snap, ctx);
    bp.render(snap, ctx);
    assert.equal(calls, 1, 'failed getRemoteHostDetails must respect retry cooldown');
  } finally {
    cleanup();
  }
});

test('BigPicture bitrate controls are continuous 2–150 Mbps sliders with presets and persist on change', () => {
  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    const saves = [];
    const snap = {
      clientOnly: true,
      remoteDevices: [],
      remoteAccess: { available: false, enabled: false, phase: 'stopped' },
      easytier: { available: false, enabled: false, phase: 'stopped' },
      clientSettings: { remoteBitrateKbps: 30000, bitrateKbps: 20000 },
      preferences: { language: 'zh-CN', theme: 'dark', handheldMode: 'on' }
    };
    const ctx = { language: 'zh-CN', onSaveClientSettings: (patch) => saves.push(patch) };
    bp.render(snap, ctx);

    findByFocusKey(dom.nodes.get('bp-settings-cats'), 'set-cat:network').click();
    const content = dom.nodes.get('bp-settings-content');
    const remoteSlider = findByFocusKey(content, 'set-slider:remoteBitrate');
    assert.ok(remoteSlider, 'remote bitrate slider must be rendered');
    assert.equal(remoteSlider.type, 'range');
    assert.equal(remoteSlider.getAttribute('min'), '2');
    assert.equal(remoteSlider.getAttribute('max'), '150');
    assert.equal(remoteSlider.getAttribute('step'), '1');
    assert.equal(remoteSlider.dataset.bpRangeStep, '5');
    assert.equal(remoteSlider.value, '30');
    assert.ok(remoteSlider.style.getPropertyValue('--bp-fill').endsWith('%'));
    const values = findByClass(content, 'bp-slider-value');
    assert.equal(values[0].textContent, '30 Mbps');

    // Dragging updates the live badge without persisting on every input tick.
    dispatchInput(remoteSlider, 'input', 57);
    assert.equal(values[0].textContent, '57 Mbps');
    assert.equal(saves.length, 0, 'input events must not call IPC');
    // Change commits once.
    remoteSlider.dispatchEvent({ type: 'change', bubbles: true, target: remoteSlider });
    assert.deepEqual(saves, [{ remoteBitrateKbps: 57000 }]);

    // Quick-tap presets remain available and keep legacy focus keys.
    assert.ok(findByFocusKey(content, 'set-pill:remoteBitrate:30'));
    const preset60 = findByFocusKey(content, 'set-pill:remoteBitrate:60');
    assert.ok(preset60);
    preset60.click();
    assert.deepEqual(saves.at(-1), { remoteBitrateKbps: 60000 });
    assert.equal(values[0].textContent, '60 Mbps');

    // LAN bitrate uses the same 2–150 Mbps slider in Display & Performance.
    findByFocusKey(dom.nodes.get('bp-settings-cats'), 'set-cat:display').click();
    const displayContent = dom.nodes.get('bp-settings-content');
    const lanSlider = findByFocusKey(displayContent, 'set-slider:lanBitrate');
    assert.ok(lanSlider, 'LAN bitrate slider must be rendered');
    assert.equal(lanSlider.type, 'range');
    assert.equal(lanSlider.getAttribute('min'), '2');
    assert.equal(lanSlider.getAttribute('max'), '150');
    assert.equal(lanSlider.getAttribute('step'), '1');
    assert.equal(lanSlider.value, '20');
    dispatchInput(lanSlider, 'input', 46);
    lanSlider.dispatchEvent({ type: 'change', bubbles: true, target: lanSlider });
    assert.deepEqual(saves.at(-1), { bitrateKbps: 46000 });
    findByFocusKey(displayContent, 'set-pill:lanBitrate:30').click();
    assert.deepEqual(saves.at(-1), { bitrateKbps: 30000 });
  } finally {
    cleanup();
  }
});

test('BigPicture sheet and Network settings expose full Tailscale and EasyTier setup controls', () => {
  const dom = createDom();
  const { bp, cleanup } = loadBigPicture(dom);
  try {
    const calls = [];
    const snap = makeRichNetworkSnapshot();
    const ctx = {
      language: 'zh-CN',
      onToggleTailscale: (value) => calls.push(['tsToggle', value]),
      onTailscaleLogin: () => calls.push(['tsLogin']),
      onTailscaleLogout: () => calls.push(['tsLogout']),
      onTailscaleCopyAddress: () => calls.push(['tsCopyAddress']),
      onTailscaleCopyAuthUrl: (url) => calls.push(['tsCopyUrl', url]),
      onTailscaleListenPortApply: (port) => calls.push(['tsPort', port]),
      onToggleEasyTier: (value) => calls.push(['etToggle', value]),
      onEasyTierApply: (payload) => calls.push(['etApply', payload]),
      onEasyTierCopyInvite: () => calls.push(['etCopyInvite']),
      onEasyTierRegenerate: () => calls.push(['etRegen']),
      onEasyTierImportInvite: (token) => calls.push(['etImport', token]),
      onEasyTierListenPortApply: (port) => calls.push(['etPort', port]),
      onDismissNotice: () => calls.push(['dismiss'])
    };
    bp.render(snap, ctx);
    findByFocusKey(dom.nodes.get('bp-settings-cats'), 'set-cat:network').click();
    const content = dom.nodes.get('bp-settings-content');
    const keys = content.querySelectorAll('[data-bp-focus-key]').map((node) => node.dataset.bpFocusKey);
    for (const key of [
      'set-pill:tailscale:true', 'set-pill:tailscale:false',
      'set-pill:easytier:true', 'set-pill:easytier:false',
      'set-net:tailscale:login', 'set-net:tailscale:logout',
      'set-net:tailscale:copy-url', 'set-net:tailscale:copy-address',
      'set-net:tailscale:port', 'set-net:tailscale:port-save',
      'set-net:easytier:name', 'set-net:easytier:secret', 'set-net:easytier:peers',
      'set-net:easytier:apply', 'set-net:easytier:copy-invite', 'set-net:easytier:regenerate',
      'set-net:easytier:invite', 'set-net:easytier:import',
      'set-net:easytier:port', 'set-net:easytier:port-save'
    ]) {
      assert.ok(keys.includes(key), `missing BigPicture network control ${key}`);
    }
    const text = collectText(content);
    assert.match(text, /100\.64\.0\.27/);
    assert.match(text, /deck-sl-server\.tail\.ts\.net/);
    assert.match(text, /41642/);
    assert.match(text, /https:\/\/login\.tailscale\.com\/a\/abc123/);
    assert.match(text, /10\.126\.126\.5/);

    const nameInput = findByFocusKey(content, 'set-net:easytier:name');
    const secretInput = findByFocusKey(content, 'set-net:easytier:secret');
    const peersInput = findByFocusKey(content, 'set-net:easytier:peers');
    assert.equal(nameInput.value, 'sl-test-net');
    assert.equal(secretInput.type, 'password');
    assert.equal(peersInput.value, 'tcp://node.example.com:11010');

    // Typed drafts survive re-renders and focused data-bp-focus-key is restored.
    dispatchInput(nameInput, 'input', 'my-net');
    dispatchInput(secretInput, 'input', 'my-secret');
    dispatchInput(peersInput, 'input', 'tcp://new-node.example.com:11010');
    nameInput.focus();
    nameInput.classList.add('gamepad-focus');
    bp.render(snap, ctx);
    const content2 = dom.nodes.get('bp-settings-content');
    const nameInput2 = findByFocusKey(content2, 'set-net:easytier:name');
    assert.equal(nameInput2.value, 'my-net');
    assert.equal(findByFocusKey(content2, 'set-net:easytier:secret').value, 'my-secret');
    assert.equal(findByFocusKey(content2, 'set-net:easytier:peers').value, 'tcp://new-node.example.com:11010');
    assert.equal(dom.getActive(), nameInput2);
    assert.equal(nameInput2.classList.contains('gamepad-focus'), true);

    findByFocusKey(content2, 'set-net:easytier:apply').click();
    assert.deepEqual(calls.at(-1), ['etApply', {
      networkName: 'my-net',
      networkSecret: 'my-secret',
      peers: 'tcp://new-node.example.com:11010'
    }]);

    findByFocusKey(content2, 'set-net:easytier:copy-invite').click();
    assert.deepEqual(calls.at(-1), ['etCopyInvite']);
    findByFocusKey(content2, 'set-net:easytier:regenerate').click();
    assert.deepEqual(calls.at(-1), ['etRegen']);

    const inviteInput = findByFocusKey(content2, 'set-net:easytier:invite');
    dispatchInput(inviteInput, 'input', 'sl-et://v1/example');
    findByFocusKey(content2, 'set-net:easytier:import').click();
    assert.deepEqual(calls.at(-1), ['etImport', 'sl-et://v1/example']);

    const etPortInput = findByFocusKey(content2, 'set-net:easytier:port');
    dispatchInput(etPortInput, 'input', '11013');
    findByFocusKey(content2, 'set-net:easytier:port-save').click();
    assert.deepEqual(calls.at(-1), ['etPort', '11013']);
    const tsPortInput = findByFocusKey(content2, 'set-net:tailscale:port');
    dispatchInput(tsPortInput, 'input', '41643');
    findByFocusKey(content2, 'set-net:tailscale:port-save').click();
    assert.deepEqual(calls.at(-1), ['tsPort', '41643']);

    findByFocusKey(content2, 'set-net:tailscale:login').click();
    assert.deepEqual(calls.at(-1), ['tsLogin']);
    findByFocusKey(content2, 'set-net:tailscale:copy-url').click();
    assert.deepEqual(calls.at(-1), ['tsCopyUrl', 'https://login.tailscale.com/a/abc123']);
    findByFocusKey(content2, 'set-net:tailscale:copy-address').click();
    assert.deepEqual(calls.at(-1), ['tsCopyAddress']);
    findByFocusKey(content2, 'set-net:tailscale:logout').click();
    assert.deepEqual(calls.at(-1), ['tsLogout']);
    findByFocusKey(content2, 'set-pill:tailscale:false').click();
    assert.deepEqual(calls.at(-1), ['tsToggle', false]);
    findByFocusKey(content2, 'set-pill:easytier:false').click();
    assert.deepEqual(calls.at(-1), ['etToggle', false]);

    // Top-bar Remote pill opens the full sheet with the same controls and notice mirror.
    dom.nodes.get('bp-network-pill').click();
    assert.equal(dom.nodes.get('bp-network-sheet').hidden, false);
    const sheetBody = dom.nodes.get('bp-network-sheet-body');
    const sheetKeys = sheetBody.querySelectorAll('[data-bp-focus-key]').map((node) => node.dataset.bpFocusKey);
    for (const key of [
      'net:tailscale', 'net:easytier',
      'bp-net:tailscale:login', 'bp-net:tailscale:logout',
      'bp-net:tailscale:copy-url', 'bp-net:tailscale:port-save',
      'bp-net:easytier:name', 'bp-net:easytier:secret', 'bp-net:easytier:peers',
      'bp-net:easytier:apply', 'bp-net:easytier:copy-invite',
      'bp-net:easytier:invite', 'bp-net:easytier:import',
      'bp-net:easytier:port-save'
    ]) {
      assert.ok(sheetKeys.includes(key), `missing sharing sheet control ${key}`);
    }
    findByFocusKey(sheetBody, 'net:tailscale').click();
    assert.deepEqual(calls.at(-1), ['tsToggle', false]);
    findByFocusKey(sheetBody, 'bp-net:easytier:apply').click();
    assert.equal(calls.at(-1)[0], 'etApply');

    dom.nodes.get('bp-notice').hidden = false;
    dom.nodes.get('bp-notice').className = 'bp-notice notice-info';
    dom.nodes.get('bp-notice-message').textContent = '已复制登录链接。';
    bp.render(snap, ctx);
    const sheetBody2 = dom.nodes.get('bp-network-sheet-body');
    const feedback = findByClass(sheetBody2, 'bp-net-feedback')[0];
    assert.ok(feedback);
    assert.equal(feedback.hidden, false);
    assert.equal(feedback.className.includes('info'), true);
    assert.match(collectText(feedback), /已复制登录链接。/);
    findByFocusKey(sheetBody2, 'bp-net:notice-dismiss').click();
    assert.deepEqual(calls.at(-1), ['dismiss']);

    dom.nodes.get('bp-notice').className = 'bp-notice';
    dom.nodes.get('bp-notice-message').textContent = '网络错误';
    bp.render(snap, ctx);
    const errorFeedback = findByClass(dom.nodes.get('bp-network-sheet-body'), 'bp-net-feedback')[0];
    assert.ok(errorFeedback);
    assert.equal(errorFeedback.className.includes('info'), false);
    assert.equal(errorFeedback.getAttribute('role'), 'alert');
  } finally {
    cleanup();
  }
});

test('easytier-token codec stays byte-identical to desktop invite token encoding', () => {
  const credentials = {
    networkName: 'sl-custom12345678',
    networkSecret: 'secret-value-0123456789abcdef',
    peers: ['tcp://relay.example.com:11010', 'udp://relay2.example.com:11010', 'tcp://[240e:1234::1]:11010']
  };
  const expected = encodeInviteToken(credentials);
  const encoded = tokenCodec.encodeEasyTierToken(credentials);
  assert.equal(encoded, expected);
  assert.deepEqual(tokenCodec.decodeEasyTierToken(encoded), credentials);
  assert.deepEqual(tokenCodec.normalizePeers(' tcp://a:11010\n\ntcp://a:11010, udp://b:11010 '), ['tcp://a:11010', 'udp://b:11010']);
  assert.throws(() => tokenCodec.encodeEasyTierToken({ networkName: '', networkSecret: 'x', peers: ['tcp://a:11010'] }));
  assert.throws(() => tokenCodec.encodeEasyTierToken({ networkName: 'sl-a', networkSecret: '', peers: ['tcp://a:11010'] }));
  assert.throws(() => tokenCodec.encodeEasyTierToken({ networkName: 'sl-a', networkSecret: 'x', peers: [] }));
  assert.throws(() => tokenCodec.decodeEasyTierToken('not-a-token'));
  const legacyNoPeers = `sl-et://v1/${Buffer.from(JSON.stringify({ n: 'sl-a', s: 'secret-x' })).toString('base64url')}`;
  assert.deepEqual(tokenCodec.decodeEasyTierToken(legacyNoPeers), {
    networkName: 'sl-a',
    networkSecret: 'secret-x',
    peers: []
  });
});
