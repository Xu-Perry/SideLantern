const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const i18n = require('../renderer/i18n.js');
const rendererDir = path.resolve(__dirname, '../renderer');

function createDom() {
  const nodes = new Map();
  let activeElement = null;

  function makeNode(tagName, id = '') {
    const handlers = new Map();
    const attrs = new Map();
    const classes = new Set();
    const node = {
      tagName: tagName.toUpperCase(),
      id,
      type: '',
      disabled: false,
      hidden: false,
      textContent: '',
      innerHTML: '',
      dataset: {},
      children: [],
      className: '',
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
      addEventListener(type, fn) {
        handlers.set(type, fn);
      },
      click() {
        if (!this.disabled) handlers.get('click')?.({ target: this });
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
