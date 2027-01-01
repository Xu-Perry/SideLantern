const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

const desktopDir = path.resolve(__dirname, '..');
const rendererDir = path.join(desktopDir, 'renderer');
const preloadPath = path.join(desktopDir, 'preload.cjs');
const pairingPreloadPath = path.join(desktopDir, 'pairing-popup-preload.cjs');
const bridgePath = path.join(rendererDir, 'tauri-bridge.js');
const indexHtmlPath = path.join(rendererDir, 'index.html');
const pairingHtmlPath = path.join(rendererDir, 'pairing-popup.html');
const i18nJsPath = path.join(rendererDir, 'i18n.js');
const i18nJsonPath = path.join(rendererDir, 'i18n-strings.json');
const buildPs1Path = path.join(desktopDir, 'installer', 'build.ps1');
const rustCommandsPath = path.join(desktopDir, 'src-tauri', 'src', 'commands.rs');
const rustLibPath = path.join(desktopDir, 'src-tauri', 'src', 'lib.rs');

const bridgeSource = fs.readFileSync(bridgePath, 'utf8');

function loadPreloadApi(filePath, globalName) {
  let exposed = null;
  const ctx = {
    require(specifier) {
      if (specifier === 'electron') {
        return {
          contextBridge: {
            exposeInMainWorld(name, api) {
              if (name === globalName) exposed = api;
            }
          },
          ipcRenderer: {
            invoke: () => Promise.resolve(null),
            send: () => {},
            on: () => {},
            removeListener: () => {}
          }
        };
      }
      return require(specifier);
    }
  };
  vm.runInNewContext(fs.readFileSync(filePath, 'utf8'), ctx, { filename: filePath });
  assert.ok(exposed, `Expected ${filePath} to expose window.${globalName}`);
  return exposed;
}

function createTauriMock({ windowLabel = 'main', deferListen = false } = {}) {
  const calls = [];
  const callbacks = new Map();
  const unregistered = [];
  const pendingListeners = [];
  let nextCallbackId = 1;
  let nextEventId = 100;

  const internals = {
    metadata: { currentWindow: { label: windowLabel } },
    transformCallback(fn) {
      const id = nextCallbackId++;
      callbacks.set(id, fn);
      return id;
    },
    unregisterCallback(id) {
      unregistered.push(id);
      callbacks.delete(id);
    },
    invoke(cmd, args) {
      calls.push({ cmd, args });
      if (cmd === 'plugin:event|listen') {
        const eventId = nextEventId++;
        if (deferListen) {
          return new Promise((resolve) => {
            pendingListeners.push({ eventId, event: args.event, handler: args.handler, resolve });
          });
        }
        return Promise.resolve(eventId);
      }
      if (cmd === 'plugin:event|unlisten') {
        return Promise.resolve(null);
      }
      return Promise.resolve({ ok: true, cmd, args });
    }
  };

  return { internals, calls, callbacks, unregistered, pendingListeners };
}

function runBridge({ internals = undefined, windowLabel = 'main', pathname = '/index.html', initialWindow = {}, hasPopupForm = false } = {}) {
  const windowObj = {
    location: { pathname, href: `tauri://localhost${pathname}` },
    ...initialWindow
  };
  if (internals) windowObj.__TAURI_INTERNALS__ = internals;
  const documentObj = {
    getElementById(id) {
      return hasPopupForm && id === 'popup-form' ? {} : null;
    }
  };
  const ctx = vm.createContext({ window: windowObj, document: documentObj, Promise });
  vm.runInContext(bridgeSource, ctx, { filename: bridgePath });
  return windowObj;
}

test('tauri-bridge exposes 100% API parity with desktop/preload.cjs', () => {
  const electronApi = loadPreloadApi(preloadPath, 'sideLantern');
  const mock = createTauriMock({ windowLabel: 'main' });
  const win = runBridge({ internals: mock.internals, windowLabel: 'main', pathname: '/index.html' });

  assert.ok(win.sideLantern, 'window.sideLantern must be injected in Tauri main window');
  assert.equal(win.sideLanternPairing, undefined, 'pairing API must not be injected in main window');

  const electronKeys = Object.keys(electronApi).sort();
  const tauriKeys = Object.keys(win.sideLantern).sort();
  // Windows-only Tauri v2 endpoints added without modifying Electron preload.cjs.
  const tauriOnlyEndpoints = ['applyGamepadDriver', 'applyGamepadMode', 'getGamepadDriverStatus', 'restartVirtualDisplay'];
  assert.equal(electronKeys.length, 63, 'expected 63 live Electron window.sideLantern endpoints (including setRemoteOnlyMode, setLaunchAtLogin, and setPreventSleep)');
  assert.deepEqual(tauriKeys, [...electronKeys, ...tauriOnlyEndpoints].sort());

  for (const key of tauriKeys) {
    assert.equal(typeof win.sideLantern[key], 'function', `window.sideLantern.${key} must be a function`);
  }
});

test('tauri-bridge exposes 100% API parity with desktop/pairing-popup-preload.cjs', () => {
  const electronApi = loadPreloadApi(pairingPreloadPath, 'sideLanternPairing');
  const mock = createTauriMock({ windowLabel: 'pairing-popup' });
  const win = runBridge({
    internals: mock.internals,
    windowLabel: 'pairing-popup',
    pathname: '/pairing-popup.html',
    hasPopupForm: true
  });

  assert.ok(win.sideLanternPairing, 'window.sideLanternPairing must be injected in pairing popup');
  assert.equal(win.sideLantern, undefined, 'main API must not be injected in pairing popup');

  const electronKeys = Object.keys(electronApi).sort();
  const tauriKeys = Object.keys(win.sideLanternPairing).sort();
  assert.equal(electronKeys.length, 5, 'expected 5 live window.sideLanternPairing endpoints');
  assert.deepEqual(tauriKeys, electronKeys);

  for (const key of tauriKeys) {
    assert.equal(typeof win.sideLanternPairing[key], 'function', `window.sideLanternPairing.${key} must be a function`);
  }
});

test('tauri-bridge does not activate in Electron mode or overwrite pre-injected bridges', () => {
  const noTauriWin = runBridge({ internals: undefined, pathname: '/index.html' });
  assert.equal(noTauriWin.sideLantern, undefined);
  assert.equal(noTauriWin.sideLanternPairing, undefined);

  const existingMain = { sentinel: true };
  const mockMain = createTauriMock({ windowLabel: 'main' });
  const preservedMainWin = runBridge({
    internals: mockMain.internals,
    windowLabel: 'main',
    initialWindow: { sideLantern: existingMain }
  });
  assert.equal(preservedMainWin.sideLantern, existingMain);
  assert.equal(mockMain.calls.length, 0);

  const existingPairing = { sentinel: true };
  const mockPairing = createTauriMock({ windowLabel: 'pairing-popup' });
  const preservedPairingWin = runBridge({
    internals: mockPairing.internals,
    windowLabel: 'pairing-popup',
    pathname: '/pairing-popup.html',
    initialWindow: { sideLanternPairing: existingPairing }
  });
  assert.equal(preservedPairingWin.sideLanternPairing, existingPairing);
  assert.equal(mockPairing.calls.length, 0);
});

test('tauri-bridge invokes exact Rust commands registered in commands.rs and lib.rs', async () => {
  const mainMock = createTauriMock({ windowLabel: 'main' });
  const mainWin = runBridge({ internals: mainMock.internals, windowLabel: 'main' });
  const mainEvents = new Set(['onState', 'onUpdateState', 'onOpenPairingPrompt']);
  for (const [name, fn] of Object.entries(mainWin.sideLantern)) {
    if (mainEvents.has(name)) continue;
    await fn('arg-value');
  }
  const mainCommandsCalled = mainMock.calls.map((c) => c.cmd);

  const pairingMock = createTauriMock({ windowLabel: 'pairing-popup' });
  const pairingWin = runBridge({ internals: pairingMock.internals, windowLabel: 'pairing-popup', pathname: '/pairing-popup.html' });
  for (const [name, fn] of Object.entries(pairingWin.sideLanternPairing)) {
    if (name === 'onState') continue;
    await fn('arg-value');
  }
  const pairingCommandsCalled = pairingMock.calls.map((c) => c.cmd);

  const commandsRs = fs.readFileSync(rustCommandsPath, 'utf8');
  const libRs = fs.readFileSync(rustLibPath, 'utf8');
  const handlerMatch = libRs.match(/generate_handler!\[([\s\S]*?)\]/);
  assert.ok(handlerMatch, 'generate_handler![] must exist in desktop/src-tauri/src/lib.rs');
  const registeredInLib = new Set(
    [...handlerMatch[1].matchAll(/commands::([a-z0-9_]+)/g)].map((m) => m[1])
  );

  const extractRustList = (constName) => {
    const m = commandsRs.match(new RegExp(`pub const ${constName}: &\\[&str\\] = &\\[([\\s\\S]*?)\\];`));
    assert.ok(m, `Expected ${constName} in commands.rs`);
    return [...m[1].matchAll(/"([a-z0-9_]+)"/g)].map((x) => x[1]);
  };

  assert.deepEqual([...mainCommandsCalled].sort(), [...extractRustList('MAIN_COMMAND_NAMES')].sort());
  assert.deepEqual([...pairingCommandsCalled].sort(), [...extractRustList('PAIRING_COMMAND_NAMES')].sort());
  assert.deepEqual(
    [...mainCommandsCalled, ...pairingCommandsCalled].sort(),
    [...registeredInLib].sort()
  );
});

test('tauri-bridge event subscriptions forward payloads and clean up synchronously or after async listen', async () => {
  const flush = () => new Promise((resolve) => setImmediate(resolve));

  const mock = createTauriMock({ windowLabel: 'main' });
  const win = runBridge({ internals: mock.internals, windowLabel: 'main' });

  const received = [];
  const unlistenState = win.sideLantern.onState((p) => received.push(['state', p]));
  const unlistenUpdate = win.sideLantern.onUpdateState((p) => received.push(['update', p]));
  const unlistenPrompt = win.sideLantern.onOpenPairingPrompt((p) => received.push(['prompt', p]));
  await flush();

  const listenCalls = mock.calls.filter((c) => c.cmd === 'plugin:event|listen');
  assert.deepEqual(
    listenCalls.map((c) => c.args.event),
    ['side-lantern:state', 'side-lantern:update-state', 'side-lantern:open-pairing-prompt']
  );

  for (const call of listenCalls) {
    mock.callbacks.get(call.args.handler)({ payload: { event: call.args.event } });
  }
  assert.equal(received.length, 3);

  unlistenState();
  unlistenUpdate();
  unlistenPrompt();
  unlistenState(); // idempotent
  const unlistenCalls = mock.calls.filter((c) => c.cmd === 'plugin:event|unlisten');
  assert.equal(unlistenCalls.length, 3);
  assert.equal(mock.unregistered.length, 3);

  // Early unlisten before plugin:event|listen resolves must still unlisten once resolved.
  const deferredMock = createTauriMock({ windowLabel: 'pairing-popup', deferListen: true });
  const deferredWin = runBridge({ internals: deferredMock.internals, windowLabel: 'pairing-popup', pathname: '/pairing-popup.html' });
  const deferredReceived = [];
  const unlistenDeferred = deferredWin.sideLanternPairing.onState((p) => deferredReceived.push(p));
  unlistenDeferred();
  assert.equal(deferredMock.pendingListeners.length, 1);
  deferredMock.pendingListeners[0].resolve(999);
  await flush();
  assert.deepEqual(
    JSON.parse(JSON.stringify(deferredMock.calls.filter((c) => c.cmd === 'plugin:event|unlisten').map((c) => c.args))),
    [{ event: 'side-lantern-pairing:state', eventId: 999 }]
  );
  assert.equal(deferredReceived.length, 0);

  // Failed plugin:event|listen must unregister the local callback instead of leaking it.
  const failingMock = createTauriMock({ windowLabel: 'main' });
  const baseInvoke = failingMock.internals.invoke;
  failingMock.internals.invoke = (cmd, args) => {
    if (cmd === 'plugin:event|listen') return Promise.reject(new Error('denied'));
    return baseInvoke(cmd, args);
  };
  const failingWin = runBridge({ internals: failingMock.internals, windowLabel: 'main' });
  const unlistenFailed = failingWin.sideLantern.onState(() => {});
  await flush();
  assert.equal(failingMock.unregistered.length, 1);
  assert.equal(failingMock.callbacks.size, 0);
  unlistenFailed();
});

test('i18n-strings.json stays in exact parity with desktop/renderer/i18n.js', () => {
  const jsonMessages = JSON.parse(fs.readFileSync(i18nJsonPath, 'utf8'));
  const i18nJs = fs.readFileSync(i18nJsPath, 'utf8');
  const match = i18nJs.match(/const messages = (\{[\s\S]*?\n  \});/);
  assert.ok(match, 'Could not locate inline messages object in desktop/renderer/i18n.js');
  const jsMessages = JSON.parse(JSON.stringify(vm.runInNewContext(`(${match[1]})`, {})));

  const jsonKeys = Object.keys(jsonMessages).sort();
  const jsKeys = Object.keys(jsMessages).sort();
  assert.deepEqual(jsKeys, jsonKeys, 'i18n.js and i18n-strings.json key sets drifted');
  for (const key of jsonKeys) {
    assert.deepEqual(jsMessages[key], jsonMessages[key], `Translation drift for key "${key}"`);
  }
});

test('renderer HTML CSP allows Tauri IPC while blocking external origins and registers tauri-bridge.js in build.ps1', () => {
  const indexHtml = fs.readFileSync(indexHtmlPath, 'utf8');
  const pairingHtml = fs.readFileSync(pairingHtmlPath, 'utf8');
  const buildPs1 = fs.readFileSync(buildPs1Path, 'utf8');

  assert.match(indexHtml, /default-src 'none'/);
  assert.match(indexHtml, /connect-src 'self' ipc: http:\/\/ipc\.localhost/);
  assert.ok(
    indexHtml.indexOf('src="./tauri-bridge.js"') > 0 &&
    indexHtml.indexOf('src="./tauri-bridge.js"') < indexHtml.indexOf('src="./app.js"'),
    'tauri-bridge.js must load before app.js in index.html'
  );

  assert.match(pairingHtml, /default-src 'self'/);
  assert.match(pairingHtml, /connect-src 'self' ipc: http:\/\/ipc\.localhost/);
  assert.ok(
    pairingHtml.indexOf('src="tauri-bridge.js"') > 0 &&
    pairingHtml.indexOf('src="tauri-bridge.js"') < pairingHtml.indexOf('src="pairing-popup.js"'),
    'tauri-bridge.js must load before pairing-popup.js in pairing-popup.html'
  );

  assert.match(indexHtml, /src="\.\/app-icon\.png"/);
  assert.ok(
    fs.existsSync(path.join(desktopDir, 'renderer', 'app-icon.png')),
    'renderer/app-icon.png must exist inside Tauri frontendDist'
  );
  assert.match(buildPs1, /\$TauriExecutable/);
});

test('pairing IPC contract matches Rust commands, capabilities, and background poll loop', async () => {
  const mainMock = createTauriMock({ windowLabel: 'main' });
  const mainWin = runBridge({ internals: mainMock.internals, windowLabel: 'main' });
  await mainWin.sideLantern.pairRemoteHost({ hostId: 'lan:192.168.1.2:47989', pin: '4821' });
  await mainWin.sideLantern.cancelRemotePairing();
  await mainWin.sideLantern.approvePairing({ id: '0123456789abcdef0123456789abcdef', pin: '4821', name: 'iPad' });
  await mainWin.sideLantern.cancelPairing('0123456789abcdef0123456789abcdef');
  await mainWin.sideLantern.setPreferences({ pairingPopupEnabled: false });

  assert.deepEqual(JSON.parse(JSON.stringify(mainMock.calls)), [
    { cmd: 'pair_remote_host', args: { value: { hostId: 'lan:192.168.1.2:47989', pin: '4821' } } },
    { cmd: 'cancel_remote_pairing' },
    { cmd: 'approve_pairing', args: { value: { id: '0123456789abcdef0123456789abcdef', pin: '4821', name: 'iPad' } } },
    { cmd: 'cancel_pairing', args: { id: '0123456789abcdef0123456789abcdef' } },
    { cmd: 'set_preferences', args: { value: { pairingPopupEnabled: false } } }
  ]);

  const pairingMock = createTauriMock({ windowLabel: 'pairing-popup' });
  const pairingWin = runBridge({
    internals: pairingMock.internals,
    windowLabel: 'pairing-popup',
    pathname: '/pairing-popup.html',
    hasPopupForm: true
  });
  await pairingWin.sideLanternPairing.getState();
  await pairingWin.sideLanternPairing.approvePairing({ id: '0123456789abcdef0123456789abcdef', pin: '4821', name: 'iPad' });
  await pairingWin.sideLanternPairing.cancelPairing('0123456789abcdef0123456789abcdef');
  await pairingWin.sideLanternPairing.dismiss();
  assert.deepEqual(JSON.parse(JSON.stringify(pairingMock.calls)), [
    { cmd: 'pairing_get_state' },
    { cmd: 'pairing_approve_pairing', args: { value: { id: '0123456789abcdef0123456789abcdef', pin: '4821', name: 'iPad' } } },
    { cmd: 'pairing_cancel_pairing', args: { id: '0123456789abcdef0123456789abcdef' } },
    { cmd: 'pairing_dismiss' }
  ]);

  const capabilitiesPath = path.join(desktopDir, 'src-tauri', 'capabilities', 'default.json');
  const capabilities = JSON.parse(fs.readFileSync(capabilitiesPath, 'utf8'));
  assert.ok(capabilities.windows.includes('main'), 'capabilities must cover main window');
  assert.ok(capabilities.windows.includes('pairing-popup'), 'capabilities must cover pairing-popup window');
  assert.ok(capabilities.permissions.includes('core:default'), 'capabilities must include core:default');

  const libRs = fs.readFileSync(rustLibPath, 'utf8');
  assert.match(libRs, /PAIRING_POLL_INTERVAL_MS/, 'lib.rs must wire the 1500ms pairing poll timer');
  assert.match(libRs, /run_polling_tick/, 'lib.rs poll loop must call SharedState::run_polling_tick');
  assert.doesNotMatch(libRs, /\btokio::spawn\b/, 'lib.rs must use tauri::async_runtime::spawn, not bare tokio::spawn');
});
