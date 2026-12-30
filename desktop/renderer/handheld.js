'use strict';

(() => {
  const DEFAULT_DEADZONE = 0.55;
  const DEFAULT_INITIAL_REPEAT_MS = 360;
  const DEFAULT_REPEAT_INTERVAL_MS = 140;

  const GAMEPAD_BUTTON = Object.freeze({
    A: 0,
    B: 1,
    X: 2,
    Y: 3,
    LB: 4,
    RB: 5,
    DPAD_UP: 12,
    DPAD_DOWN: 13,
    DPAD_LEFT: 14,
    DPAD_RIGHT: 15
  });

  const INTERACTIVE_SELECTOR = 'button, a[href], input, select, textarea, summary, [tabindex]';
  const STREAMING_PHASES = new Set(['connecting', 'streaming']);

  function isButtonPressed(gamepad, index) {
    const btn = gamepad?.buttons?.[index];
    if (!btn) return false;
    return Boolean(btn.pressed || (typeof btn.value === 'number' && btn.value > 0.5));
  }

  /**
   * Read directional intent from D-Pad (buttons 12-15) or Left Stick (axes 0-1).
   * D-Pad takes precedence over analog stick.
   */
  function readGamepadDirection(gamepad, deadzone = DEFAULT_DEADZONE) {
    if (!gamepad) return null;
    if (isButtonPressed(gamepad, GAMEPAD_BUTTON.DPAD_UP)) return 'up';
    if (isButtonPressed(gamepad, GAMEPAD_BUTTON.DPAD_DOWN)) return 'down';
    if (isButtonPressed(gamepad, GAMEPAD_BUTTON.DPAD_LEFT)) return 'left';
    if (isButtonPressed(gamepad, GAMEPAD_BUTTON.DPAD_RIGHT)) return 'right';

    const ax = Number(gamepad.axes?.[0] ?? 0);
    const ay = Number(gamepad.axes?.[1] ?? 0);
    const absX = Math.abs(ax);
    const absY = Math.abs(ay);
    if (absX < deadzone && absY < deadzone) return null;
    if (absX >= absY) return ax < 0 ? 'left' : 'right';
    return ay < 0 ? 'up' : 'down';
  }

  function createRepeatState() {
    return { direction: null, nextRepeatAt: 0 };
  }

  /**
   * Apply initial repeat delay (360ms) and repeat interval (140ms) to held directions.
   * Returns the direction to emit on this tick, or null if debounced/idle.
   */
  function stepDirectionRepeat(repeatState, direction, nowMs, options = {}) {
    const initialDelayMs = options.initialDelayMs ?? DEFAULT_INITIAL_REPEAT_MS;
    const repeatIntervalMs = options.repeatIntervalMs ?? DEFAULT_REPEAT_INTERVAL_MS;

    if (!direction) {
      repeatState.direction = null;
      repeatState.nextRepeatAt = 0;
      return null;
    }
    if (repeatState.direction !== direction) {
      repeatState.direction = direction;
      repeatState.nextRepeatAt = nowMs + initialDelayMs;
      return direction;
    }
    if (nowMs >= repeatState.nextRepeatAt) {
      repeatState.nextRepeatAt = nowMs + repeatIntervalMs;
      return direction;
    }
    return null;
  }

  function isPollingAllowed({ handheldActive, visibilityState, windowFocused, playerPhase } = {}) {
    if (!handheldActive) return false;
    if (visibilityState && visibilityState !== 'visible') return false;
    if (windowFocused === false) return false;
    if (playerPhase && STREAMING_PHASES.has(playerPhase)) return false;
    return true;
  }

  function hasHiddenAncestor(el) {
    let cur = el;
    while (cur) {
      if (cur.hidden) return true;
      cur = cur.parentElement || null;
    }
    return false;
  }

  function isCandidateFocusable(el, win) {
    if (!el || el.disabled) return false;
    if (el.getAttribute?.('aria-disabled') === 'true') return false;
    const tabIndexAttr = el.getAttribute?.('tabindex');
    if (tabIndexAttr === '-1') return false;
    if (el.type === 'hidden') return false;
    if (hasHiddenAncestor(el)) return false;

    const getStyle = win?.getComputedStyle || (typeof getComputedStyle === 'function' ? getComputedStyle : null);
    if (getStyle) {
      const style = getStyle(el);
      if (style && (style.display === 'none' || style.visibility === 'hidden')) return false;
    }

    const rect = el.getBoundingClientRect?.();
    if (!rect || rect.width <= 0 || rect.height <= 0) return false;
    return true;
  }

  function getRectCenter(rect) {
    return {
      x: rect.left + rect.width / 2,
      y: rect.top + rect.height / 2
    };
  }

  function rangesOverlap(aStart, aEnd, bStart, bEnd) {
    return aStart < bEnd && bStart < aEnd;
  }

  /**
   * Pure 2D nearest-neighbor geometric focus selector.
   * Each entry in candidates has `{ el, rect: { left, top, right, bottom, width, height } }`.
   */
  function findNextFocusTarget(candidates, current, direction) {
    if (!Array.isArray(candidates) || candidates.length === 0) return null;
    if (!current || !current.rect) return candidates[0].el;

    const origin = getRectCenter(current.rect);
    let bestEl = null;
    let bestScore = Infinity;

    for (const candidate of candidates) {
      if (!candidate || candidate.el === current.el || !candidate.rect) continue;
      const rect = candidate.rect;
      if (rect.width <= 0 || rect.height <= 0) continue;
      const center = getRectCenter(rect);
      const dx = center.x - origin.x;
      const dy = center.y - origin.y;

      let primary = 0;
      let secondary = 0;
      let aligned = false;

      if (direction === 'right') {
        if (dx <= 1) continue;
        primary = dx;
        secondary = Math.abs(dy);
        aligned = rangesOverlap(current.rect.top, current.rect.bottom, rect.top, rect.bottom);
      } else if (direction === 'left') {
        if (dx >= -1) continue;
        primary = -dx;
        secondary = Math.abs(dy);
        aligned = rangesOverlap(current.rect.top, current.rect.bottom, rect.top, rect.bottom);
      } else if (direction === 'down') {
        if (dy <= 1) continue;
        primary = dy;
        secondary = Math.abs(dx);
        aligned = rangesOverlap(current.rect.left, current.rect.right, rect.left, rect.right);
      } else if (direction === 'up') {
        if (dy >= -1) continue;
        primary = -dy;
        secondary = Math.abs(dx);
        aligned = rangesOverlap(current.rect.left, current.rect.right, rect.left, rect.right);
      } else {
        continue;
      }

      const penalty = aligned ? 0.85 : 2.2;
      const score = Math.hypot(primary, secondary * penalty);
      if (score < bestScore) {
        bestScore = score;
        bestEl = candidate.el;
      }
    }

    return bestEl;
  }

  function getTopmostOpenDialog(doc) {
    const dialogs = [...(doc?.querySelectorAll?.('dialog[open]') || [])];
    return dialogs.length > 0 ? dialogs[dialogs.length - 1] : null;
  }

  function getFocusContainers(doc) {
    const dialog = getTopmostOpenDialog(doc);
    if (dialog) return [dialog];
    const netSheet = doc?.getElementById?.('bp-network-sheet');
    if (netSheet && !netSheet.hidden && doc?.documentElement?.dataset?.handheld === 'true') return [netSheet];
    const bpShell = doc?.getElementById?.('bigpicture-shell');
    if (bpShell && doc?.documentElement?.dataset?.handheld === 'true') {
      return [bpShell];
    }
    const containers = [];
    const sidebar = doc?.querySelector?.('.sidebar');
    if (sidebar && !hasHiddenAncestor(sidebar)) containers.push(sidebar);
    const updateBanner = doc?.getElementById?.('update-banner');
    if (updateBanner && !hasHiddenAncestor(updateBanner)) containers.push(updateBanner);
    const notice = doc?.getElementById?.('action-notice');
    if (notice && !hasHiddenAncestor(notice)) containers.push(notice);
    const activePanel = [...(doc?.querySelectorAll?.('section[data-panel]') || [])]
      .find((panel) => !panel.hidden);
    if (activePanel) containers.push(activePanel);
    return containers;
  }

  function collectFocusableCandidates(doc, win) {
    const containers = getFocusContainers(doc);
    const seen = new Set();
    const candidates = [];
    for (const container of containers) {
      const nodes = container.querySelectorAll?.(INTERACTIVE_SELECTOR) || [];
      for (const el of nodes) {
        if (seen.has(el)) continue;
        seen.add(el);
        if (!isCandidateFocusable(el, win)) continue;
        const rect = el.getBoundingClientRect();
        candidates.push({ el, rect });
      }
    }
    return candidates;
  }

  function activateElement(el) {
    if (!el || el.disabled) return false;
    const tag = String(el.tagName || '').toUpperCase();
    if (tag === 'SELECT') {
      if (typeof el.showPicker === 'function') {
        try {
          el.showPicker();
          return true;
        } catch {
          // Fall through to cycling options when native picker cannot open (e.g. WebKitGTK).
        }
      }
      const options = el.options;
      if (options && options.length > 0) {
        const nextIndex = (Math.max(0, Number(el.selectedIndex) || 0) + 1) % options.length;
        el.selectedIndex = nextIndex;
        el.value = options[nextIndex].value;
        const changeEvent = typeof Event === 'function'
          ? new Event('change', { bubbles: true })
          : { type: 'change', bubbles: true };
        el.dispatchEvent?.(changeEvent);
        return true;
      }
      return false;
    }
    if (tag === 'INPUT' && ['text', 'number', 'search', 'password', 'email', 'url', 'tel'].includes(el.type)) {
      el.focus?.();
      return true;
    }
    if (tag === 'TEXTAREA') {
      el.focus?.();
      return true;
    }
    if (typeof el.click === 'function') {
      el.click();
      return true;
    }
    return false;
  }

  function isRangeInput(el) {
    if (!el || String(el.tagName || '').toUpperCase() !== 'INPUT') return false;
    const type = el.type || el.getAttribute?.('type') || '';
    return String(type).toLowerCase() === 'range';
  }

  function readFiniteNumber(...values) {
    for (const value of values) {
      if (value === undefined || value === null || value === '') continue;
      const numeric = Number(value);
      if (Number.isFinite(numeric)) return numeric;
    }
    return null;
  }

  function getRangeStep(el) {
    const raw = el.dataset?.bpRangeStep
      ?? el.getAttribute?.('data-bp-range-step')
      ?? el.step
      ?? el.getAttribute?.('step');
    const step = Number(raw);
    return Number.isFinite(step) && step > 0 ? step : 1;
  }

  function adjustRangeInputValue(el, direction) {
    if (!isRangeInput(el) || el.disabled) return false;
    const min = readFiniteNumber(el.min, el.getAttribute?.('min'), 0) ?? 0;
    const max = readFiniteNumber(el.max, el.getAttribute?.('max'), 100) ?? 100;
    const current = readFiniteNumber(el.value, min) ?? min;
    const step = getRangeStep(el);
    const delta = direction === 'right' ? step : (direction === 'left' ? -step : 0);
    if (!delta) return false;
    const next = Math.min(max, Math.max(min, Math.round((current + delta) * 1000) / 1000));
    if (next === current) return false;
    el.value = String(next);
    const dispatch = (type) => {
      const event = typeof Event === 'function'
        ? new Event(type, { bubbles: true })
        : { type, bubbles: true };
      el.dispatchEvent?.(event);
    };
    dispatch('input');
    dispatch('change');
    return true;
  }

  function getActiveTab(doc) {
    const prefsDialog = doc?.getElementById?.('preferences-dialog');
    if (prefsDialog?.open) return 'preferences';
    const activePanel = [...(doc?.querySelectorAll?.('section[data-panel]') || [])]
      .find((panel) => !panel.hidden);
    const panelName = activePanel?.dataset?.panel;
    if (panelName === 'host' || panelName === 'client-settings') return panelName;
    return 'devices';
  }

  function createGamepadNavigator(options = {}) {
    const win = options.window ?? (typeof window !== 'undefined' ? window : null);
    const doc = options.document ?? win?.document ?? null;
    const nav = options.navigator ?? win?.navigator ?? null;
    const nowFn = options.now ?? (() => (typeof performance !== 'undefined' ? performance.now() : Date.now()));
    const rafFn = options.requestAnimationFrame ?? win?.requestAnimationFrame?.bind(win) ?? null;
    const cancelRafFn = options.cancelAnimationFrame ?? win?.cancelAnimationFrame?.bind(win) ?? null;
    const onShowPage = options.onShowPage ?? (() => {});
    const onOpenPreferences = options.onOpenPreferences ?? (() => {});
    const onClosePreferences = options.onClosePreferences ?? (() => {});
    const onAddDevice = options.onAddDevice ?? (() => {});
    const onRefreshDevices = options.onRefreshDevices ?? (() => {});
    const onBpTab = options.onBpTab ?? null;
    const getBpActiveTab = options.getBpActiveTab ?? null;
    const onBpApps = options.onBpApps ?? null;
    const onBpCloseOverlay = options.onBpCloseOverlay ?? null;

    let handheldActive = false;
    let clientOnly = undefined;
    let playerPhase = 'idle';
    let windowFocused = true;
    let rafId = null;
    let lastFocusedEl = null;
    const repeatState = createRepeatState();
    const prevButtons = new Map();

    function clearFocusHighlight() {
      if (lastFocusedEl?.classList?.remove) {
        lastFocusedEl.classList.remove('gamepad-focus');
      }
      lastFocusedEl = null;
    }

    function applyFocus(el) {
      if (!el) return;
      if (lastFocusedEl && lastFocusedEl !== el) {
        lastFocusedEl.classList?.remove?.('gamepad-focus');
      }
      el.focus?.({ preventScroll: true });
      el.classList?.add?.('gamepad-focus');
      el.scrollIntoView?.({ block: 'nearest', inline: 'nearest' });
      lastFocusedEl = el;
    }

    function getCurrentFocusEntry(candidates) {
      const active = doc?.activeElement;
      if (active) {
        const matched = candidates.find((entry) => entry.el === active);
        if (matched) return matched;
      }
      if (lastFocusedEl) {
        const matched = candidates.find((entry) => entry.el === lastFocusedEl);
        if (matched) return matched;
      }
      return null;
    }

    function moveFocus(direction) {
      const candidates = collectFocusableCandidates(doc, win);
      if (candidates.length === 0) return null;
      const current = getCurrentFocusEntry(candidates);
      const next = findNextFocusTarget(candidates, current, direction);
      if (next) applyFocus(next);
      return next;
    }

    function switchTab(delta) {
      const dialog = getTopmostOpenDialog(doc);
      const prefsDialog = doc?.getElementById?.('preferences-dialog');
      if (dialog && dialog !== prefsDialog) return false;

      const isClientOnly = clientOnly !== undefined
        ? clientOnly
        : doc?.documentElement?.dataset?.clientOnly === 'true';

      if (onBpTab && doc?.documentElement?.dataset?.handheld === 'true' && doc?.getElementById?.('bigpicture-shell')) {
        const bpOrder = isClientOnly ? ['home', 'settings'] : ['home', 'settings', 'host'];
        const current = getBpActiveTab?.() || 'home';
        const idx = Math.max(0, bpOrder.indexOf(current));
        const target = bpOrder[(idx + delta + bpOrder.length) % bpOrder.length];
        onBpCloseOverlay?.();
        onBpTab(target);
        clearFocusHighlight();
        return true;
      }

      const order = isClientOnly
        ? ['devices', 'client-settings', 'preferences']
        : ['devices', 'host', 'client-settings', 'preferences'];
      const current = getActiveTab(doc);
      const idx = Math.max(0, order.indexOf(current));
      const target = order[(idx + delta + order.length) % order.length];

      if (current === 'preferences' && target !== 'preferences') {
        onClosePreferences();
      }
      if (target === 'preferences') {
        onOpenPreferences();
      } else {
        onShowPage(target);
      }
      clearFocusHighlight();
      return true;
    }

    function handleButton(buttonIndex) {
      const dialog = getTopmostOpenDialog(doc);
      if (buttonIndex === GAMEPAD_BUTTON.A) {
        const candidates = collectFocusableCandidates(doc, win);
        const current = getCurrentFocusEntry(candidates);
        if (!current) {
          if (candidates[0]) applyFocus(candidates[0].el);
          return;
        }
        activateElement(current.el);
        return;
      }
      if (buttonIndex === GAMEPAD_BUTTON.B) {
        if (dialog) {
          dialog.close?.();
          clearFocusHighlight();
          return;
        }
        if (onBpCloseOverlay?.()) {
          clearFocusHighlight();
          return;
        }
        if (onBpTab && doc?.documentElement?.dataset?.handheld === 'true' && doc?.getElementById?.('bigpicture-shell')) {
          if ((getBpActiveTab?.() || 'home') !== 'home') {
            onBpTab('home');
            clearFocusHighlight();
          }
          return;
        }
        if (getActiveTab(doc) !== 'devices') {
          onShowPage('devices');
          clearFocusHighlight();
        }
        return;
      }
      if (buttonIndex === GAMEPAD_BUTTON.X) {
        if (dialog) return;
        if (onBpApps && doc?.documentElement?.dataset?.handheld === 'true' && doc?.getElementById?.('bigpicture-shell')) {
          if ((getBpActiveTab?.() || 'home') === 'home') onBpApps();
          return;
        }
        if (getActiveTab(doc) === 'devices') onAddDevice();
        return;
      }
      if (buttonIndex === GAMEPAD_BUTTON.Y) {
        if (dialog) return;
        if (onBpTab && doc?.documentElement?.dataset?.handheld === 'true' && doc?.getElementById?.('bigpicture-shell')) {
          if ((getBpActiveTab?.() || 'home') === 'home') onRefreshDevices();
          return;
        }
        if (getActiveTab(doc) === 'devices') onRefreshDevices();
        return;
      }
      if (buttonIndex === GAMEPAD_BUTTON.LB) {
        switchTab(-1);
        return;
      }
      if (buttonIndex === GAMEPAD_BUTTON.RB) {
        switchTab(1);
      }
    }

    function readFirstGamepad() {
      if (typeof nav?.getGamepads !== 'function') return null;
      let pads;
      try {
        pads = nav.getGamepads();
      } catch {
        return null;
      }
      if (!pads) return null;
      for (const pad of pads) {
        if (pad && pad.connected !== false) return pad;
      }
      return null;
    }

    function pollOnce(timestamp = nowFn()) {
      const pad = readFirstGamepad();
      if (!pad) {
        stepDirectionRepeat(repeatState, null, timestamp);
        prevButtons.clear();
        return;
      }

      const direction = readGamepadDirection(pad);
      const emitted = stepDirectionRepeat(repeatState, direction, timestamp);
      if (emitted) {
        const active = doc?.activeElement;
        if ((emitted === 'left' || emitted === 'right') && isRangeInput(active) && isCandidateFocusable(active, win)) {
          adjustRangeInputValue(active, emitted);
        } else {
          moveFocus(emitted);
        }
      }

      for (const idx of [
        GAMEPAD_BUTTON.A,
        GAMEPAD_BUTTON.B,
        GAMEPAD_BUTTON.X,
        GAMEPAD_BUTTON.Y,
        GAMEPAD_BUTTON.LB,
        GAMEPAD_BUTTON.RB
      ]) {
        const pressed = isButtonPressed(pad, idx);
        const wasPressed = prevButtons.get(idx) === true;
        prevButtons.set(idx, pressed);
        if (pressed && !wasPressed) handleButton(idx);
      }
    }

    function canPoll() {
      return typeof nav?.getGamepads === 'function' && isPollingAllowed({
        handheldActive,
        visibilityState: doc?.visibilityState,
        windowFocused,
        playerPhase
      });
    }

    function stopLoop() {
      if (rafId !== null) {
        cancelRafFn?.(rafId);
        rafId = null;
      }
      repeatState.direction = null;
      repeatState.nextRepeatAt = 0;
      prevButtons.clear();
    }

    function tick() {
      rafId = null;
      if (!canPoll()) {
        stopLoop();
        return;
      }
      pollOnce(nowFn());
      if (canPoll() && rafFn) {
        rafId = rafFn(tick);
      }
    }

    function sync() {
      if (canPoll() && rafFn) {
        if (rafId === null) rafId = rafFn(tick);
      } else {
        stopLoop();
        if (!handheldActive) clearFocusHighlight();
      }
    }

    function updateState(next = {}) {
      if (typeof next.handheldActive === 'boolean') handheldActive = next.handheldActive;
      if (typeof next.clientOnly === 'boolean') clientOnly = next.clientOnly;
      if (typeof next.playerPhase === 'string') playerPhase = next.playerPhase;
      sync();
    }

    function handleVisibilityChange() { sync(); }
    function handleFocus() { windowFocused = true; sync(); }
    function handleBlur() { windowFocused = false; sync(); }
    function handleGamepadChange() { sync(); }

    let attached = false;
    function attach() {
      if (attached || !win?.addEventListener) return;
      attached = true;
      doc?.addEventListener?.('visibilitychange', handleVisibilityChange);
      win.addEventListener('focus', handleFocus);
      win.addEventListener('blur', handleBlur);
      win.addEventListener('gamepadconnected', handleGamepadChange);
      win.addEventListener('gamepaddisconnected', handleGamepadChange);
      win.addEventListener('pagehide', detach, { once: true });
      sync();
    }

    function detach() {
      if (!attached) return;
      attached = false;
      stopLoop();
      clearFocusHighlight();
      doc?.removeEventListener?.('visibilitychange', handleVisibilityChange);
      win?.removeEventListener?.('focus', handleFocus);
      win?.removeEventListener?.('blur', handleBlur);
      win?.removeEventListener?.('gamepadconnected', handleGamepadChange);
      win?.removeEventListener?.('gamepaddisconnected', handleGamepadChange);
    }

    return {
      attach,
      detach,
      sync,
      updateState,
      pollOnce,
      moveFocus,
      isRunning: () => rafId !== null
    };
  }

  const handheld = {
    DEFAULT_DEADZONE,
    DEFAULT_INITIAL_REPEAT_MS,
    DEFAULT_REPEAT_INTERVAL_MS,
    GAMEPAD_BUTTON,
    readGamepadDirection,
    createRepeatState,
    stepDirectionRepeat,
    isPollingAllowed,
    findNextFocusTarget,
    getFocusContainers,
    collectFocusableCandidates,
    activateElement,
    isRangeInput,
    getRangeStep,
    adjustRangeInputValue,
    createGamepadNavigator
  };

  if (typeof module === 'object' && module.exports) module.exports = handheld;
  else window.sideLanternHandheld = handheld;
})();
