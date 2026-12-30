const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const test = require('node:test');

const handheld = require('../renderer/handheld.js');
const rendererDir = path.resolve(__dirname, '../renderer');

function rect(left, top, width = 160, height = 60) {
  return { left, top, right: left + width, bottom: top + height, width, height };
}

function makeEl(tagName, id, box, opts = {}) {
  const attrs = new Map(Object.entries(opts.attrs || {}));
  const classes = new Set();
  const events = [];
  let scrolled = null;
  let focused = 0;
  let clicked = 0;
  return {
    tagName,
    id,
    type: opts.type || '',
    disabled: Boolean(opts.disabled),
    hidden: Boolean(opts.hidden),
    open: Boolean(opts.open),
    parentElement: opts.parentElement || null,
    dataset: { ...(opts.dataset || {}) },
    options: opts.options || undefined,
    selectedIndex: opts.selectedIndex ?? 0,
    value: opts.value ?? '',
    classList: {
      add: (name) => classes.add(name),
      remove: (name) => classes.delete(name),
      has: (name) => classes.has(name)
    },
    getAttribute: (name) => (attrs.has(name) ? attrs.get(name) : null),
    setAttribute: (name, value) => attrs.set(name, String(value)),
    getBoundingClientRect: () => box,
    focus: () => { focused += 1; opts.onFocus?.(); },
    click: () => { clicked += 1; opts.onClick?.(); },
    close: () => { opts.onClose?.(); },
    dispatchEvent: (ev) => {
      if (typeof Event === 'function' && !(ev instanceof Event)) {
        throw new TypeError("parameter 1 is not of type 'Event'");
      }
      events.push(ev);
    },
    scrollIntoView: (arg) => { scrolled = arg; },
    getStats: () => ({ focused, clicked, scrolled, events, classes: [...classes] })
  };
}

function makePad({ buttons = [], axes = [0, 0] } = {}) {
  const fullButtons = Array.from({ length: 16 }, (_, idx) => {
    const val = buttons.includes(idx);
    return { pressed: val, value: val ? 1 : 0 };
  });
  return { connected: true, buttons: fullButtons, axes };
}

test('readGamepadDirection handles D-Pad buttons 12-15, left-stick deadzone 0.55, and D-Pad precedence', () => {
  assert.equal(handheld.readGamepadDirection(makePad({ buttons: [12] })), 'up');
  assert.equal(handheld.readGamepadDirection(makePad({ buttons: [13] })), 'down');
  assert.equal(handheld.readGamepadDirection(makePad({ buttons: [14] })), 'left');
  assert.equal(handheld.readGamepadDirection(makePad({ buttons: [15] })), 'right');

  // Inside deadzone -> null
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [0.54, -0.54] })), null);
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [-0.3, 0.2] })), null);

  // Outside deadzone -> dominant axis wins
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [0.6, 0.2] })), 'right');
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [-0.8, 0.1] })), 'left');
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [0.2, -0.75] })), 'up');
  assert.equal(handheld.readGamepadDirection(makePad({ axes: [0.55, 0.9] })), 'down');

  // D-Pad takes precedence over stick
  assert.equal(handheld.readGamepadDirection(makePad({ buttons: [14], axes: [1, 0] })), 'left');
});

test('stepDirectionRepeat enforces 360ms initial delay and 140ms repeat interval', () => {
  const rs = handheld.createRepeatState();
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1000), 'right');
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1200), null);
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1359), null);
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1360), 'right');
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1499), null);
  assert.equal(handheld.stepDirectionRepeat(rs, 'right', 1500), 'right');

  // Direction change emits immediately and resets initial delay
  assert.equal(handheld.stepDirectionRepeat(rs, 'down', 1520), 'down');
  assert.equal(handheld.stepDirectionRepeat(rs, 'down', 1800), null);
  assert.equal(handheld.stepDirectionRepeat(rs, 'down', 1880), 'down');

  // Release resets state so next press emits immediately
  assert.equal(handheld.stepDirectionRepeat(rs, null, 1900), null);
  assert.equal(handheld.stepDirectionRepeat(rs, 'down', 1910), 'down');
});

test('isPollingAllowed pauses polling during streaming, hidden tab, blur, or disabled handheld mode', () => {
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'visible', windowFocused: true, playerPhase: 'idle' }), true);
  assert.equal(handheld.isPollingAllowed({ handheldActive: false, visibilityState: 'visible', windowFocused: true, playerPhase: 'idle' }), false);
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'hidden', windowFocused: true, playerPhase: 'idle' }), false);
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'visible', windowFocused: false, playerPhase: 'idle' }), false);
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'visible', windowFocused: true, playerPhase: 'connecting' }), false);
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'visible', windowFocused: true, playerPhase: 'streaming' }), false);
  assert.equal(handheld.isPollingAllowed({ handheldActive: true, visibilityState: 'visible', windowFocused: true, playerPhase: 'error' }), true);
});

test('findNextFocusTarget selects 2D nearest aligned neighbor across all directions', () => {
  const topLeft = { el: 'topLeft', rect: rect(20, 20, 160, 112) };
  const topRight = { el: 'topRight', rect: rect(200, 20, 160, 112) };
  const bottomLeft = { el: 'bottomLeft', rect: rect(20, 160, 160, 112) };
  const bottomRight = { el: 'bottomRight', rect: rect(200, 160, 160, 112) };
  const farRightDiag = { el: 'farRightDiag', rect: rect(420, 120, 160, 112) };
  const all = [topLeft, topRight, bottomLeft, bottomRight, farRightDiag];

  assert.equal(handheld.findNextFocusTarget(all, null, 'right'), 'topLeft');
  assert.equal(handheld.findNextFocusTarget(all, topLeft, 'right'), 'topRight');
  assert.equal(handheld.findNextFocusTarget(all, topRight, 'left'), 'topLeft');
  assert.equal(handheld.findNextFocusTarget(all, topLeft, 'down'), 'bottomLeft');
  assert.equal(handheld.findNextFocusTarget(all, bottomRight, 'up'), 'topRight');
  assert.equal(handheld.findNextFocusTarget(all, topLeft, 'up'), null);
  assert.equal(handheld.findNextFocusTarget(all, topLeft, 'left'), null);
});

test('collectFocusableCandidates enforces strict modal focus trap and skips hidden/disabled controls', () => {
  const bgBtn = makeEl('BUTTON', 'bg-btn', rect(10, 10));
  const modalOk = makeEl('BUTTON', 'modal-ok', rect(100, 200));
  const modalDisabled = makeEl('BUTTON', 'modal-dis', rect(200, 200), { disabled: true });
  const modalHidden = makeEl('BUTTON', 'modal-hid', rect(300, 200), { hidden: true });
  const modalNegTab = makeEl('DIV', 'modal-neg', rect(400, 200), { attrs: { tabindex: '-1' } });
  const modalZeroSize = makeEl('BUTTON', 'modal-zero', rect(500, 200, 0, 0));

  const hiddenParent = { hidden: true, parentElement: null };
  const modalHiddenParent = makeEl('BUTTON', 'modal-hp', rect(600, 200), { parentElement: hiddenParent });

  const openDialog = {
    open: true,
    querySelectorAll: () => [modalOk, modalDisabled, modalHidden, modalNegTab, modalZeroSize, modalHiddenParent]
  };
  const doc = {
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') return [openDialog];
      if (sel === 'section[data-panel]') return [{ hidden: false, querySelectorAll: () => [bgBtn] }];
      return [];
    },
    querySelector: (sel) => (sel === '.sidebar' ? { hidden: false, querySelectorAll: () => [bgBtn] } : null),
    getElementById: () => null
  };

  const candidates = handheld.collectFocusableCandidates(doc, {});
  assert.deepEqual(candidates.map((c) => c.el.id), ['modal-ok']);
});

test('createGamepadNavigator drives A/B/X/Y/LB/RB, focus scrolling, rAF pause on streaming, and graceful degradation', () => {
  let activeEl = null;
  let currentTab = 'devices';
  const calls = [];
  const rafQueue = [];
  let nextRafId = 1;
  let nowMs = 1000;
  let currentPad = null;

  const btn1 = makeEl('BUTTON', 'b1', rect(20, 120, 160, 60), { onFocus: () => { activeEl = btn1; }, onClick: () => calls.push('click:b1') });
  const btn2 = makeEl('BUTTON', 'b2', rect(220, 120, 160, 60), { onFocus: () => { activeEl = btn2; }, onClick: () => calls.push('click:b2') });
  const selectEl = makeEl('SELECT', 's1', rect(420, 120, 160, 60), {
    options: [{ value: 'auto' }, { value: 'on' }, { value: 'off' }],
    selectedIndex: 0,
    value: 'auto',
    onFocus: () => { activeEl = selectEl; }
  });

  const prefsDialog = {
    id: 'preferences-dialog',
    open: false,
    close: () => { prefsDialog.open = false; calls.push('close:prefs'); },
    querySelectorAll: () => [selectEl]
  };
  const otherDialog = {
    id: 'add-device-dialog',
    open: false,
    close: () => { otherDialog.open = false; calls.push('close:add'); },
    querySelectorAll: () => [btn1]
  };

  const listeners = new Map();
  const doc = {
    visibilityState: 'visible',
    get activeElement() { return activeEl; },
    addEventListener: (k, fn) => listeners.set(`doc:${k}`, fn),
    removeEventListener: (k) => listeners.delete(`doc:${k}`),
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') {
        const open = [];
        if (prefsDialog.open) open.push(prefsDialog);
        if (otherDialog.open) open.push(otherDialog);
        return open;
      }
      if (sel === 'section[data-panel]') {
        return [
          { hidden: currentTab !== 'devices', dataset: { panel: 'devices' }, querySelectorAll: () => [btn1, btn2, selectEl] },
          { hidden: currentTab !== 'client-settings', dataset: { panel: 'client-settings' }, querySelectorAll: () => [btn1] }
        ];
      }
      return [];
    },
    querySelector: () => null,
    getElementById: (id) => (id === 'preferences-dialog' ? prefsDialog : null)
  };
  const win = {
    document: doc,
    addEventListener: (k, fn) => listeners.set(`win:${k}`, fn),
    removeEventListener: (k) => listeners.delete(`win:${k}`),
    requestAnimationFrame: (cb) => { const id = nextRafId++; rafQueue.push({ id, cb }); return id; },
    cancelAnimationFrame: (id) => {
      const idx = rafQueue.findIndex((item) => item.id === id);
      if (idx >= 0) rafQueue.splice(idx, 1);
    }
  };
  const navObj = { getGamepads: () => (currentPad ? [currentPad] : []) };

  const controller = handheld.createGamepadNavigator({
    window: win,
    document: doc,
    navigator: navObj,
    now: () => nowMs,
    onShowPage: (page) => { currentTab = page; calls.push(`page:${page}`); },
    onOpenPreferences: () => { prefsDialog.open = true; calls.push('open:prefs'); },
    onClosePreferences: () => { prefsDialog.open = false; calls.push('close:prefs'); },
    onAddDevice: () => calls.push('addDevice'),
    onRefreshDevices: () => calls.push('refreshDevices')
  });

  controller.attach();
  assert.equal(controller.isRunning(), false, 'must stay stopped while handheld mode is off');

  controller.updateState({ handheldActive: true, clientOnly: true, playerPhase: 'idle' });
  assert.equal(controller.isRunning(), true, 'starts rAF loop when handheld mode activates');

  // Pause immediately when streaming begins
  controller.updateState({ playerPhase: 'streaming' });
  assert.equal(controller.isRunning(), false, 'pauses rAF loop while streaming');
  controller.updateState({ playerPhase: 'connecting' });
  assert.equal(controller.isRunning(), false, 'pauses rAF loop while connecting');
  controller.updateState({ playerPhase: 'idle' });
  assert.equal(controller.isRunning(), true, 'resumes rAF loop once stream ends');

  // D-pad right selects btn1 first, then btn2, then selectEl, and scrolls into view
  currentPad = makePad({ buttons: [15] });
  controller.pollOnce(nowMs);
  assert.equal(activeEl, btn1);
  assert.deepEqual(btn1.getStats().scrolled, { block: 'nearest', inline: 'nearest' });

  nowMs += 360;
  controller.pollOnce(nowMs);
  assert.equal(activeEl, btn2);

  // Press A -> clicks btn2
  currentPad = makePad({ buttons: [0] });
  controller.pollOnce(nowMs + 20);
  assert.deepEqual(calls, ['click:b2']);

  // Holding A does NOT re-trigger click
  controller.pollOnce(nowMs + 40);
  assert.deepEqual(calls, ['click:b2']);

  // Move right to select and press A -> cycles select option and dispatches change
  currentPad = makePad({ buttons: [15] });
  controller.pollOnce(nowMs + 60);
  assert.equal(activeEl, selectEl);
  currentPad = makePad({ buttons: [0] });
  controller.pollOnce(nowMs + 80);
  assert.equal(selectEl.value, 'on');
  assert.equal(selectEl.getStats().events.length, 1);
  assert.equal(selectEl.getStats().events[0].type, 'change');
  assert.equal(selectEl.getStats().events[0].bubbles, true);

  // X and Y on devices tab with no modal
  currentPad = makePad({ buttons: [2] });
  controller.pollOnce(nowMs + 100);
  currentPad = makePad({ buttons: [3] });
  controller.pollOnce(nowMs + 120);
  assert.ok(calls.includes('addDevice'));
  assert.ok(calls.includes('refreshDevices'));

  // RB cycles devices -> client-settings -> preferences -> devices
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 140);
  assert.equal(currentTab, 'client-settings');
  currentPad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 150);
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 160);
  assert.equal(prefsDialog.open, true);

  // LB from preferences closes preferences and stays on client-settings
  currentPad = makePad({ buttons: [4] });
  controller.pollOnce(nowMs + 180);
  assert.equal(prefsDialog.open, false);
  assert.equal(currentTab, 'client-settings');

  // B from client-settings returns to devices
  currentPad = makePad({ buttons: [1] });
  controller.pollOnce(nowMs + 200);
  assert.equal(currentTab, 'devices');

  // B closes topmost dialog; X/Y/LB/RB suppressed while non-prefs dialog is open
  otherDialog.open = true;
  calls.length = 0;
  currentPad = makePad({ buttons: [2, 3, 5] });
  controller.pollOnce(nowMs + 220);
  assert.deepEqual(calls, []);
  currentPad = makePad({ buttons: [1] });
  controller.pollOnce(nowMs + 240);
  assert.equal(otherDialog.open, false);
  assert.deepEqual(calls, ['close:add']);

  // Graceful degradation when navigator.getGamepads is missing
  const noGamepadController = handheld.createGamepadNavigator({
    window: { ...win, requestAnimationFrame: win.requestAnimationFrame },
    document: doc,
    navigator: {}
  });
  noGamepadController.updateState({ handheldActive: true, playerPhase: 'idle' });
  assert.equal(noGamepadController.isRunning(), false);
  assert.doesNotThrow(() => noGamepadController.pollOnce(2000));
});

test('styles.css guards light-dark() custom properties for older WebKitGTK and handheld.css scopes rules to data-handheld', () => {
  const stylesCss = fs.readFileSync(path.join(rendererDir, 'styles.css'), 'utf8');
  const handheldCss = fs.readFileSync(path.join(rendererDir, 'handheld.css'), 'utf8');

  // Ensure light-dark() custom properties live inside @supports (color: light-dark(...))
  const supportsMatch = stylesCss.match(/@supports\s*\(color:\s*light-dark\(#000,\s*#fff\)\)\s*\{[\s\S]*?\n\}/);
  assert.ok(supportsMatch, 'styles.css must wrap light-dark() custom properties inside @supports');
  const outsideSupports = stylesCss.replace(supportsMatch[0], '');
  assert.doesNotMatch(outsideSupports, /--[a-z-]+:\s*light-dark\(/, 'no unguarded light-dark() custom property declarations allowed');

  // Ensure handheld console layout stays strictly scoped to html[data-handheld="true"]
  assert.match(handheldCss, /html\[data-handheld="true"\]\s+\.app-shell/);
  assert.match(handheldCss, /html\[data-handheld="true"\]\s+\.bp-shell/);
  assert.match(handheldCss, /\.bp-card:hover/);
  assert.match(handheldCss, /var\(--bp-focus\)/);
});

test('adjustRangeInputValue steps range controls by data-bp-range-step, clamps bounds, and emits input+change', () => {
  const slider = makeEl('INPUT', 'bitrate', rect(10, 10, 300, 40), {
    type: 'range',
    value: '30',
    attrs: { min: '2', max: '150', step: '1' },
    dataset: { bpRangeStep: '5' }
  });
  assert.equal(handheld.isRangeInput(slider), true);
  assert.equal(handheld.getRangeStep(slider), 5);

  assert.equal(handheld.adjustRangeInputValue(slider, 'right'), true);
  assert.equal(slider.value, '35');
  assert.deepEqual(slider.getStats().events.map((event) => event.type), ['input', 'change']);
  assert.equal(slider.getStats().events.every((event) => event.bubbles === true), true);

  assert.equal(handheld.adjustRangeInputValue(slider, 'left'), true);
  assert.equal(slider.value, '30');

  slider.value = '148';
  assert.equal(handheld.adjustRangeInputValue(slider, 'right'), true);
  assert.equal(slider.value, '150');
  const boundedEvents = slider.getStats().events.length;
  assert.equal(handheld.adjustRangeInputValue(slider, 'right'), false);
  assert.equal(slider.value, '150');
  assert.equal(slider.getStats().events.length, boundedEvents, 'no events emitted at max bound');

  slider.value = '4';
  assert.equal(handheld.adjustRangeInputValue(slider, 'left'), true);
  assert.equal(slider.value, '2');
  assert.equal(handheld.adjustRangeInputValue(slider, 'left'), false);

  const textInput = makeEl('INPUT', 'name', rect(10, 10), { type: 'text', value: 'abc' });
  assert.equal(handheld.isRangeInput(textInput), false);
  assert.equal(handheld.adjustRangeInputValue(textInput, 'right'), false);

  const nativeStepSlider = makeEl('INPUT', 'native', rect(10, 10), {
    type: 'range',
    value: '10',
    attrs: { min: '0', max: '20', step: '2' }
  });
  assert.equal(handheld.getRangeStep(nativeStepSlider), 2);
  assert.equal(handheld.adjustRangeInputValue(nativeStepSlider, 'right'), true);
  assert.equal(nativeStepSlider.value, '12');

  const disabledSlider = makeEl('INPUT', 'disabled', rect(10, 10), {
    type: 'range',
    value: '10',
    disabled: true,
    attrs: { min: '0', max: '20', step: '1' }
  });
  assert.equal(handheld.adjustRangeInputValue(disabledSlider, 'right'), false);
});

test('gamepad D-pad Left/Right adjusts a focused range slider instead of jumping focus away', () => {
  const slider = makeEl('INPUT', 'bp-bitrate-slider', rect(40, 100, 360, 40), {
    type: 'range',
    value: '30',
    attrs: { min: '2', max: '150', step: '1' },
    dataset: { bpRangeStep: '5' }
  });
  const button = makeEl('BUTTON', 'bp-apply', rect(40, 220, 180, 48), {
    onFocus: () => { activeEl = button; }
  });
  let activeEl = null;
  slider.focus = () => { activeEl = slider; };
  const bpShell = { id: 'bigpicture-shell', hidden: false, querySelectorAll: () => [slider, button] };
  const netSheet = { id: 'bp-network-sheet', hidden: true, querySelectorAll: () => [] };
  const doc = {
    visibilityState: 'visible',
    documentElement: { dataset: { handheld: 'true', clientOnly: 'true' } },
    get activeElement() { return activeEl; },
    addEventListener: () => {},
    removeEventListener: () => {},
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') return [];
      return [];
    },
    querySelector: () => null,
    getElementById: (id) => {
      if (id === 'bigpicture-shell') return bpShell;
      if (id === 'bp-network-sheet') return netSheet;
      return null;
    }
  };
  let nowMs = 1000;
  let pad = null;
  const win = {
    document: doc,
    addEventListener: () => {},
    removeEventListener: () => {},
    requestAnimationFrame: () => 1,
    cancelAnimationFrame: () => {}
  };
  const nav = { getGamepads: () => (pad ? [pad] : []) };
  const controller = handheld.createGamepadNavigator({
    window: win,
    document: doc,
    navigator: nav,
    now: () => nowMs
  });
  controller.updateState({ handheldActive: true, clientOnly: true, playerPhase: 'idle' });
  activeEl = slider;

  // Right steps the focused slider and keeps focus on it (no spatial jump).
  pad = makePad({ buttons: [15] });
  controller.pollOnce(nowMs);
  assert.equal(slider.value, '35');
  assert.equal(activeEl, slider);
  assert.equal(button.getStats().focused, 0);
  assert.deepEqual(slider.getStats().events.map((event) => event.type), ['input', 'change']);

  // Holding Right repeats after the initial delay and steps continuously.
  controller.pollOnce(nowMs + 120);
  assert.equal(slider.value, '35', 'debounced before initial repeat delay');
  controller.pollOnce(nowMs + 360);
  assert.equal(slider.value, '40');

  // Releasing and pressing Left steps down immediately and keeps focus.
  pad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 400);
  pad = makePad({ buttons: [14] });
  controller.pollOnce(nowMs + 420);
  assert.equal(slider.value, '35');
  assert.equal(activeEl, slider);
  assert.equal(button.getStats().focused, 0);

  // Vertical D-pad still moves spatial focus away from the slider.
  pad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 440);
  pad = makePad({ buttons: [13] });
  controller.pollOnce(nowMs + 460);
  assert.equal(activeEl, button);
});

test('activateElement focuses text-like inputs, password fields, and textareas for BigPicture forms', () => {
  const password = makeEl('INPUT', 'secret', rect(10, 10), { type: 'password' });
  const textarea = makeEl('TEXTAREA', 'peers', rect(10, 10));
  const range = makeEl('INPUT', 'range', rect(10, 10), { type: 'range', value: '30' });
  assert.equal(handheld.activateElement(password), true);
  assert.equal(password.getStats().focused, 1);
  assert.equal(handheld.activateElement(textarea), true);
  assert.equal(textarea.getStats().focused, 1);
  assert.equal(handheld.activateElement(range), true);
  assert.equal(range.getStats().clicked, 1);
});

test('WebKitGTK 4.1 CSS guards cover light-dark, color-mix fallbacks, unsupported features, and layout breakpoints', () => {
  const stylesCss = fs.readFileSync(path.join(rendererDir, 'styles.css'), 'utf8');
  const handheldCss = fs.readFileSync(path.join(rendererDir, 'handheld.css'), 'utf8');
  const popupCss = fs.readFileSync(path.join(rendererDir, 'pairing-popup.css'), 'utf8');
  const files = { styles: stylesCss, handheld: handheldCss, popup: popupCss };

  for (const name of ['styles', 'popup']) {
    const css = files[name];
    const withoutComments = css.replace(/\/\*[\s\S]*?\*\//g, '');
    const supportsBlocks = [...withoutComments.matchAll(/@supports\s*\(color:\s*light-dark\(#000,\s*#fff\)\)\s*\{[\s\S]*?\n\}/g)].map((match) => match[0]);
    assert.ok(supportsBlocks.length >= 1, `${name} must keep light-dark() inside @supports`);
    let outside = withoutComments;
    for (const block of supportsBlocks) outside = outside.replace(block, '');
    assert.doesNotMatch(outside, /light-dark\(/, `${name} must not use light-dark() outside @supports`);
    assert.match(css, /:root\s*\{[\s\S]*?--canvas:\s*#[0-9a-f]{6}/i, `${name} needs static light fallback vars`);
    assert.match(css, /@media\s*\(prefers-color-scheme:\s*dark\)/, `${name} needs a prefers-color-scheme dark fallback`);
    assert.match(css, /:root\[data-theme="dark"\]/, `${name} needs an explicit dark theme fallback`);
  }
  assert.doesNotMatch(handheldCss, /light-dark\(/);
  assert.doesNotMatch(handheldCss, /color-mix\(/);

  for (const [name, css] of Object.entries(files)) {
    assert.doesNotMatch(css, /oklch\(|oklab\(|@layer\b|:has\(|\bdvh\b|\bsvh\b|\blvh\b|scrollbar-gutter|@container\b|@scope\b|subgrid|aspect-ratio/, `${name} uses a feature unsupported by older WebKitGTK`);
    assert.doesNotMatch(css, /^\s*&/m, `${name} must not use CSS nesting`);
    const noComments = css.replace(/\/\*[\s\S]*?\*\//g, '');
    for (const rule of noComments.matchAll(/([^{}]+)\{([^{}]*)\}/g)) {
      const declarations = rule[2].split(';').map((item) => item.trim()).filter(Boolean);
      const seenProps = new Set();
      for (const declaration of declarations) {
        const colon = declaration.indexOf(':');
        if (colon <= 0) continue;
        const prop = declaration.slice(0, colon).trim().toLowerCase();
        const value = declaration.slice(colon + 1).trim();
        if (value.includes('color-mix(')) {
          assert.ok(seenProps.has(prop), `${name} color-mix() on ${prop} must have a static fallback declaration`);
        }
        seenProps.add(prop);
      }
    }
  }

  const allCss = Object.values(files).join('\n').replace(/\/\*[\s\S]*?\*\//g, '');
  const definedVars = new Set([...allCss.matchAll(/(--[a-zA-Z0-9-]+)\s*:/g)].map((match) => match[1]));
  definedVars.add('--bp-fill');
  for (const [name, css] of Object.entries(files)) {
    const noComments = css.replace(/\/\*[\s\S]*?\*\//g, '');
    for (const match of noComments.matchAll(/var\((--[a-zA-Z0-9-]+)/g)) {
      assert.ok(definedVars.has(match[1]), `${name} references undefined CSS variable ${match[1]}`);
    }
  }
  assert.doesNotMatch(allCss, /var\(--danger\)/);

  assert.match(stylesCss, /\.sidebar\s*\{[\s\S]*?overflow-y:\s*auto/);
  assert.match(stylesCss, /\.workspace\s*\{[^}]*min-width:\s*0/);
  assert.match(stylesCss, /\.side-stack\s*\{[^}]*min-width:\s*0/);
  assert.match(stylesCss, /\.device-row > div:nth-child\(2\)\s*\{\s*min-width:\s*0/);
  assert.match(stylesCss, /@media\s*\(max-width:\s*1360px\)\s*\{[\s\S]*?\.device-row\s*\{/);
  assert.match(stylesCss, /@media\s*\(max-width:\s*1180px\)\s*\{[\s\S]*?\.dashboard\s*\{\s*grid-template-columns:\s*minmax\(0,\s*1fr\)/);
  assert.match(stylesCss, /@media\s*\(max-height:\s*760px\)/);
  assert.match(stylesCss, /font-family:[^;]*"Noto Sans CJK SC"/);
  assert.match(handheldCss, /\.bp-range::-webkit-slider-runnable-track/);
  assert.match(handheldCss, /\.bp-net-panel/);
  assert.match(handheldCss, /html\[data-handheld="true"\] \.bp-shell input:focus/);
  assert.match(handheldCss, /height:\s*100vh;[\s\S]*?min-height:\s*100vh;[\s\S]*?max-height:\s*100vh;/);
  // Big Picture topbar right cluster must never shrink or clip at 1280px+.
  assert.match(handheldCss, /\.bp-topbar\s*\{[^}]*gap:\s*10px;[^}]*padding:\s*0 20px;/);
  assert.match(handheldCss, /\.bp-topbar-right\s*\{[^}]*flex:\s*0 0 auto;[^}]*flex-shrink:\s*0;[^}]*margin-left:\s*auto;/);
  assert.match(handheldCss, /\.bp-topbar-right > \*\s*\{[^}]*flex:\s*0 0 auto;[^}]*white-space:\s*nowrap;/);
  assert.match(handheldCss, /\.bp-net-pill\s*\{[^}]*flex:\s*0 0 auto;[^}]*white-space:\s*nowrap;/);
  assert.match(handheldCss, /\.bp-desktop-btn\s*\{[^}]*flex:\s*0 0 auto;[^}]*white-space:\s*nowrap;/);
  // Host card titles need vertical breathing room so WebKitGTK never clips ascenders/CJK glyphs.
  assert.match(handheldCss, /\.bp-card\s*\{[^}]*height:\s*172px;[^}]*padding:\s*18px 18px 16px;/);
  assert.match(handheldCss, /\.bp-card-name\s*\{[^}]*font-weight:\s*700;[^}]*line-height:\s*1\.4;[^}]*padding:\s*3px 0 2px;/);
  // Desktop compact 720p rules keep the EasyTier card fully above the fold.
  assert.match(stylesCss, /\.card\.side-card\s*\{\s*margin-top:\s*0;/);
  assert.match(stylesCss, /\.network-controls > \.switch\s*\{\s*margin-left:\s*auto;\s*\}/);
  assert.match(stylesCss, /@media\s*\(max-height:\s*760px\)\s*\{[\s\S]*?\.page-content\s*\{\s*padding-top:\s*12px;/);
  assert.match(stylesCss, /@media\s*\(max-height:\s*760px\)\s*\{[\s\S]*?\.easytier-details\s*\{\s*margin-top:\s*4px;\s*padding-top:\s*4px;/);
  assert.match(stylesCss, /@media\s*\(max-height:\s*760px\)\s*\{[\s\S]*?\.easytier-peers-form textarea\s*\{\s*min-height:\s*40px;/);
});

test('Big-Picture shell traps focus in #bigpicture-shell / #bp-network-sheet and routes LB/RB/B/X cleanly', () => {
  const bpBtn = makeEl('BUTTON', 'bp-hero-primary', rect(40, 260, 240, 52));
  const netBtn = makeEl('BUTTON', 'bp-net-toggle', rect(800, 120, 80, 40));
  const desktopBtn = makeEl('BUTTON', 'desktop-btn', rect(10, 10, 100, 40));
  const netSheet = { id: 'bp-network-sheet', hidden: true, querySelectorAll: () => [netBtn] };
  const bpShell = { id: 'bigpicture-shell', hidden: false, querySelectorAll: () => [bpBtn] };
  let bpTab = 'home';
  const calls = [];
  const doc = {
    visibilityState: 'visible',
    documentElement: { dataset: { handheld: 'true', clientOnly: 'true' } },
    activeElement: null,
    addEventListener: () => {},
    removeEventListener: () => {},
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') return [];
      if (sel === 'section[data-panel]') return [{ hidden: false, dataset: { panel: 'devices' }, querySelectorAll: () => [desktopBtn] }];
      return [];
    },
    querySelector: (sel) => (sel === '.sidebar' ? { hidden: false, querySelectorAll: () => [desktopBtn] } : null),
    getElementById: (id) => (id === 'bigpicture-shell' ? bpShell : (id === 'bp-network-sheet' ? netSheet : null))
  };

  // Focus stays inside #bigpicture-shell while network sheet is closed
  assert.deepEqual(handheld.collectFocusableCandidates(doc, {}).map((c) => c.el.id), ['bp-hero-primary']);

  // Focus traps inside #bp-network-sheet when open
  netSheet.hidden = false;
  assert.deepEqual(handheld.collectFocusableCandidates(doc, {}).map((c) => c.el.id), ['bp-net-toggle']);

  let nowMs = 3000;
  let pad = null;
  const win = { document: doc, addEventListener: () => {}, removeEventListener: () => {}, requestAnimationFrame: () => 1, cancelAnimationFrame: () => {} };
  const nav = { getGamepads: () => (pad ? [pad] : []) };
  const controller = handheld.createGamepadNavigator({
    window: win,
    document: doc,
    navigator: nav,
    now: () => nowMs,
    onBpTab: (tab) => { bpTab = tab; calls.push(`bpTab:${tab}`); },
    getBpActiveTab: () => bpTab,
    onBpApps: () => calls.push('bpApps'),
    onBpCloseOverlay: () => {
      if (!netSheet.hidden) { netSheet.hidden = true; calls.push('closeNet'); return true; }
      return false;
    }
  });
  controller.updateState({ handheldActive: true, clientOnly: true, playerPhase: 'idle' });

  // B closes network sheet first
  pad = makePad({ buttons: [1] });
  controller.pollOnce(nowMs);
  assert.equal(netSheet.hidden, true);
  assert.deepEqual(calls, ['closeNet']);

  // X opens apps on home
  pad = makePad({ buttons: [2] });
  controller.pollOnce(nowMs + 20);
  assert.ok(calls.includes('bpApps'));

  // RB cycles home -> settings -> home in clientOnly mode
  pad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 40);
  assert.equal(bpTab, 'settings');
  pad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 60);
  pad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 80);
  assert.equal(bpTab, 'home');

  // Dual-role includes host tab
  controller.updateState({ clientOnly: false });
  pad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 100);
  pad = makePad({ buttons: [4] });
  controller.pollOnce(nowMs + 120);
  assert.equal(bpTab, 'host');
});

test('Big-Picture top-bar network pill uses concise Remote/远程 copy with status dot states', () => {
  const i18n = require('../renderer/i18n.js');
  const indexHtml = fs.readFileSync(path.join(rendererDir, 'index.html'), 'utf8');
  assert.match(indexHtml, /<span id="bp-net-label" data-i18n="bpNetworkPill">远程<\/span>/);
  assert.equal(i18n.translate('zh-CN', 'bpNetworkPill'), '远程');
  assert.equal(i18n.translate('en', 'bpNetworkPill'), 'Remote');

  const dotEl = { className: 'bp-dot' };
  const labelEl = { textContent: '' };
  const shellEl = { dataset: {}, style: {}, querySelectorAll: () => [] };
  const origDoc = global.document;
  const origWin = global.window;
  global.window = { sideLanternI18n: i18n };
  global.document = {
    documentElement: { dataset: { handheld: 'true' } },
    querySelectorAll: () => [],
    getElementById: (id) => {
      if (id === 'bigpicture-shell') return shellEl;
      if (id === 'bp-net-dot') return dotEl;
      if (id === 'bp-net-label') return labelEl;
      return null;
    }
  };
  const bpPath = require.resolve('../renderer/bigpicture.js');
  delete require.cache[bpPath];
  const bigpicture = require(bpPath);
  try {
    bigpicture.render({ clientOnly: true, remoteAccess: { enabled: true, phase: 'running' }, easytier: { enabled: false, phase: 'stopped' } }, { language: 'zh-CN' });
    assert.equal(labelEl.textContent, '远程');
    assert.equal(dotEl.className, 'bp-dot on');

    bigpicture.render({ clientOnly: true, remoteAccess: { enabled: true, phase: 'starting' }, easytier: { enabled: false, phase: 'stopped' } }, { language: 'en' });
    assert.equal(labelEl.textContent, 'Remote');
    assert.equal(dotEl.className, 'bp-dot warn');

    bigpicture.render({ clientOnly: true, remoteAccess: { enabled: false, phase: 'stopped' }, easytier: { enabled: false, phase: 'stopped' } }, { language: 'zh-CN' });
    assert.equal(labelEl.textContent, '远程');
    assert.equal(dotEl.className, 'bp-dot');
  } finally {
    global.document.documentElement.dataset.handheld = 'false';
    bigpicture.render(null);
    delete require.cache[bpPath];
    global.document = origDoc;
    global.window = origWin;
  }
});

test('sidebar mode switch button is focusable and activatable via gamepad A when no modal is open', () => {
  const clicked = [];
  const modeBtn = makeEl('BUTTON', 'toggle-handheld-mode', rect(1080, 12, 140, 44), {
    onClick: () => clicked.push('toggle')
  });
  const doc = {
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') return [];
      if (sel === 'section[data-panel]') return [{ hidden: false, querySelectorAll: () => [] }];
      return [];
    },
    querySelector: (sel) => (sel === '.sidebar' ? { hidden: false, querySelectorAll: () => [modeBtn] } : null),
    getElementById: () => null
  };
  const candidates = handheld.collectFocusableCandidates(doc, {});
  assert.deepEqual(candidates.map((c) => c.el.id), ['toggle-handheld-mode']);
  assert.equal(handheld.activateElement(candidates[0].el), true);
  assert.deepEqual(clicked, ['toggle']);
});

test('LB/RB cycles host tab when not clientOnly and B from host returns to devices', () => {
  let currentTab = 'devices';
  const calls = [];
  let nowMs = 2000;
  let currentPad = null;
  const prefsDialog = { id: 'preferences-dialog', open: false, close: () => { prefsDialog.open = false; } };
  const doc = {
    visibilityState: 'visible',
    documentElement: { dataset: { clientOnly: 'false' } },
    activeElement: null,
    addEventListener: () => {},
    removeEventListener: () => {},
    querySelectorAll: (sel) => {
      if (sel === 'dialog[open]') return prefsDialog.open ? [prefsDialog] : [];
      if (sel === 'section[data-panel]') {
        return ['devices', 'host', 'client-settings'].map((panel) => ({
          hidden: currentTab !== panel,
          dataset: { panel },
          querySelectorAll: () => []
        }));
      }
      return [];
    },
    querySelector: () => null,
    getElementById: (id) => (id === 'preferences-dialog' ? prefsDialog : null)
  };
  const win = { document: doc, addEventListener: () => {}, removeEventListener: () => {}, requestAnimationFrame: () => 1, cancelAnimationFrame: () => {} };
  const navObj = { getGamepads: () => (currentPad ? [currentPad] : []) };
  const controller = handheld.createGamepadNavigator({
    window: win,
    document: doc,
    navigator: navObj,
    now: () => nowMs,
    onShowPage: (page) => { currentTab = page; calls.push(`page:${page}`); },
    onOpenPreferences: () => { prefsDialog.open = true; calls.push('open:prefs'); },
    onClosePreferences: () => { prefsDialog.open = false; calls.push('close:prefs'); }
  });
  controller.updateState({ handheldActive: true, clientOnly: false, playerPhase: 'idle' });

  // RB: devices -> host
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs);
  assert.equal(currentTab, 'host');

  // B from host -> devices
  currentPad = makePad({ buttons: [1] });
  controller.pollOnce(nowMs + 20);
  assert.equal(currentTab, 'devices');

  // RB x3: devices -> host -> client-settings -> preferences
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 40);
  assert.equal(currentTab, 'host');
  currentPad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 60);
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 80);
  assert.equal(currentTab, 'client-settings');
  currentPad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 100);
  currentPad = makePad({ buttons: [5] });
  controller.pollOnce(nowMs + 120);
  assert.equal(prefsDialog.open, true);

  // LB from preferences closes preferences and stays on client-settings; LB again -> host
  currentPad = makePad({ buttons: [4] });
  controller.pollOnce(nowMs + 140);
  assert.equal(prefsDialog.open, false);
  assert.equal(currentTab, 'client-settings');
  currentPad = makePad({ buttons: [] });
  controller.pollOnce(nowMs + 160);
  currentPad = makePad({ buttons: [4] });
  controller.pollOnce(nowMs + 180);
  assert.equal(currentTab, 'host');
});
