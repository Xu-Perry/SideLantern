'use strict';

(() => {
  const { translate } = window.sideLanternI18n || { translate: (_l, k) => k };

  const RESOLUTIONS = ['1280x800', '1920x1080', '2560x1440', '2560x1600', '3840x2160'];
  const FPS_OPTIONS = [30, 60, 90, 120];
  const CODEC_OPTIONS = [
    { value: 'auto', key: 'clientCodecAuto' },
    { value: 'h264', label: 'H.264' },
    { value: 'hevc', label: 'HEVC' },
    { value: 'av1', label: 'AV1' }
  ];
  const DISPLAY_MODE_OPTIONS = [
    { value: 'secondary', key: 'bpVirtualDisplayCap' },
    { value: 'primary', key: 'displayModePrimary' },
    { value: 'extend', key: 'displayModeExtend' }
  ];
  const BITRATE_OPTIONS = [10, 20, 25, 30, 40, 60, 80];
  const BITRATE_MIN_MBPS = 2;
  const BITRATE_MAX_MBPS = 150;
  const BITRATE_STEP_MBPS = 1;
  const BITRATE_GAMEPAD_STEP_MBPS = 5;
  const REMOTE_ACCESS_PHASE_LABELS = {
    stopped: 'remoteAccessStopped',
    starting: 'remoteAccessStarting',
    needs_login: 'remoteAccessNeedsLogin',
    needs_machine_auth: 'remoteAccessNeedsApproval',
    running: 'remoteAccessRunning',
    error: 'remoteAccessError'
  };
  const EASYTIER_PHASE_LABELS = {
    stopped: 'easytierPhaseStopped',
    starting: 'easytierPhaseStarting',
    reconnecting: 'easytierPhaseStarting',
    running: 'easytierPhaseRunning',
    error: 'easytierPhaseError'
  };
  const APPS_RETRY_COOLDOWN_MS = 15000;

  let shellEl = null;
  let activeTab = 'home'; // 'home' | 'settings' | 'host'
  let activeSettingsCat = 'display'; // 'display' | 'controls' | 'network' | 'general'
  let focusedHostId = null;
  let networkSheetOpen = false;
  let clockTimer = null;
  let latestSnapshot = null;
  let latestCtx = null;
  let hostAppsCache = new Map();
  let lastLang = 'zh-CN';
  const netDrafts = {
    tailscaleListenPort: '',
    tailscaleListenPortDirty: false,
    easytierNetworkName: '',
    easytierNetworkNameDirty: false,
    easytierNetworkSecret: '',
    easytierPeers: '',
    easytierPeersDirty: false,
    easytierInvite: '',
    easytierListenPort: '',
    easytierListenPortDirty: false
  };

  function captureFocusKey(container) {
    const active = document.activeElement;
    if (!active || !container) return null;
    if (typeof container.contains === 'function' && !container.contains(active)) return null;
    const key = active.dataset?.bpFocusKey || active.getAttribute?.('data-bp-focus-key');
    return key ? { key, hadGamepadFocus: Boolean(active.classList?.contains?.('gamepad-focus')) } : null;
  }

  function restoreFocusKey(container, saved) {
    if (!saved?.key || !container?.querySelectorAll) return;
    const nodes = container.querySelectorAll('[data-bp-focus-key]');
    for (const node of nodes) {
      const key = node.dataset?.bpFocusKey || node.getAttribute?.('data-bp-focus-key');
      if (key === saved.key && !node.disabled) {
        node.focus?.({ preventScroll: true });
        if (saved.hadGamepadFocus) node.classList?.add?.('gamepad-focus');
        return;
      }
    }
  }

  function t(key, values) {
    return translate(lastLang, key, values);
  }

  function byId(id) {
    return document.getElementById(id);
  }

  function el(tag, className, text) {
    const node = document.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined) node.textContent = text;
    return node;
  }

  function createSvgArt(kind) {
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg');
    svg.setAttribute('viewBox', '0 0 140 120');
    svg.setAttribute('class', 'bp-card-art');
    svg.setAttribute('aria-hidden', 'true');
    const paths = kind === 'macos'
      ? [
          ['rect', { x: '24', y: '20', width: '92', height: '60', rx: '8', fill: 'none', stroke: 'currentColor', 'stroke-width': '5' }],
          ['path', { d: 'M12 88h116l-8 10H20l-8-10Z', fill: 'currentColor', opacity: '0.6' }],
          ['circle', { cx: '70', cy: '50', r: '14', fill: 'none', stroke: 'currentColor', 'stroke-width': '4' }]
        ]
      : [
          ['rect', { x: '16', y: '18', width: '108', height: '68', rx: '10', fill: 'none', stroke: 'currentColor', 'stroke-width': '5' }],
          ['path', { d: 'M50 98h40M70 86v12', stroke: 'currentColor', 'stroke-width': '5', 'stroke-linecap': 'round' }],
          ['path', { d: 'M34 40h28M34 54h46M34 68h18', stroke: 'currentColor', 'stroke-width': '4', 'stroke-linecap': 'round', opacity: '0.7' }]
        ];
    for (const [tag, attrs] of paths) {
      const child = document.createElementNS(ns, tag);
      for (const [k, v] of Object.entries(attrs)) child.setAttribute(k, v);
      svg.append(child);
    }
    return svg;
  }

  function isOverlayOnline(snapshot, kind) {
    const obj = kind === 'easytier' ? snapshot?.easytier : snapshot?.remoteAccess;
    return obj?.enabled === true && obj?.phase === 'running';
  }

  function isDeviceAvailable(device, snapshot) {
    if (!device) return false;
    if (device.providerId === 'easytier') return isOverlayOnline(snapshot, 'easytier') && device.online !== false;
    if (device.route === 'tailscale' || device.providerId === 'tailscale') {
      return isOverlayOnline(snapshot, 'tailscale') && device.online !== false;
    }
    return device.online !== false;
  }

  function deviceKind(device, snapshot) {
    if (!isDeviceAvailable(device, snapshot)) return 'offline';
    if (device.platform === 'macos' || device.platform === 'darwin') return 'macos';
    return 'windows';
  }

  function deviceAura(device, snapshot) {
    if (!device || !isDeviceAvailable(device, snapshot)) return 'slate';
    if (device.platform === 'macos' || device.platform === 'darwin') return 'indigo';
    if (device.providerId === 'easytier') return 'teal';
    return 'emerald';
  }

  function routeBadgeText(device, snapshot) {
    if (!isDeviceAvailable(device, snapshot)) return t('deviceOffline');
    const rtt = Number.isFinite(device.rttMs) && device.rttMs > 0 ? Math.round(device.rttMs) : 0;
    if (device.providerId === 'easytier') {
      const mode = device.connectionMode === 'relay' ? t('bpRelay') : t('bpDirect');
      return rtt > 0 ? `EasyTier ${mode} · ${rtt}ms` : `EasyTier ${mode}`;
    }
    if (device.route === 'tailscale') {
      const mode = device.connectionMode === 'relay' ? t('bpRelay') : t('bpDirect');
      return rtt > 0 ? `Tailscale ${mode} · ${rtt}ms` : `Tailscale ${mode}`;
    }
    if (device.route === 'lan') return t('routeLan');
    return t('routeManual');
  }

  function getFocusedDevice(snapshot) {
    const devices = Array.isArray(snapshot?.remoteDevices) ? snapshot.remoteDevices : [];
    if (!devices.length) return null;
    if (focusedHostId) {
      const match = devices.find((d) => d.id === focusedHostId);
      if (match) return match;
    }
    const recent = devices.find((d) => d.id === snapshot?.recentHostId);
    if (recent) return recent;
    return devices.find((d) => d.paired && isDeviceAvailable(d, snapshot)) || devices[0];
  }

  function updateClock() {
    const node = byId('bp-clock');
    if (!node) return;
    const now = new Date();
    const hh = String(now.getHours()).padStart(2, '0');
    const mm = String(now.getMinutes()).padStart(2, '0');
    node.textContent = `${hh}:${mm}`;
  }

  function ensureClock() {
    updateClock();
    if (clockTimer) return;
    clockTimer = typeof setInterval === 'function' ? setInterval(updateClock, 30000) : null;
  }

  function stopClock() {
    if (clockTimer && typeof clearInterval === 'function') clearInterval(clockTimer);
    clockTimer = null;
  }

  function ensureAppsLoaded(device) {
    if (!device || !device.paired || !latestCtx?.api?.getRemoteHostDetails) return;
    const cached = hostAppsCache.get(device.id);
    if (cached) {
      if (!cached.failedAt) return;
      if (Date.now() - cached.failedAt < APPS_RETRY_COOLDOWN_MS) return;
    }
    hostAppsCache.set(device.id, { apps: [], failedAt: 0 });
    Promise.resolve(latestCtx.api.getRemoteHostDetails(device.id))
      .then((details) => {
        if (!details) return;
        hostAppsCache.set(device.id, {
          apps: Array.isArray(details.apps) ? details.apps : [],
          failedAt: 0
        });
        if (latestSnapshot && focusedHostId === device.id && document.documentElement.dataset.handheld === 'true') {
          renderHero(latestSnapshot);
        }
      })
      .catch(() => {
        hostAppsCache.set(device.id, { apps: [], failedAt: Date.now() });
      });
  }

  function renderTopBar(snapshot) {
    const clientOnly = snapshot?.clientOnly === true;
    const hostTab = byId('bp-tab-host');
    if (hostTab) hostTab.hidden = clientOnly;
    if (clientOnly && activeTab === 'host') activeTab = 'home';

    for (const tab of document.querySelectorAll('[data-bp-tab]')) {
      tab.setAttribute('aria-selected', String(tab.dataset.bpTab === activeTab));
    }
    for (const view of document.querySelectorAll('[data-bp-view]')) {
      view.hidden = view.dataset.bpView !== activeTab;
    }

    const tsOn = isOverlayOnline(snapshot, 'tailscale');
    const etOn = isOverlayOnline(snapshot, 'easytier');
    const tsConnecting = snapshot?.remoteAccess?.enabled === true &&
      ['starting', 'reconnecting', 'needs_login', 'needs_machine_auth'].includes(snapshot?.remoteAccess?.phase);
    const etConnecting = snapshot?.easytier?.enabled === true &&
      ['starting', 'reconnecting'].includes(snapshot?.easytier?.phase);
    const dot = byId('bp-net-dot');
    const label = byId('bp-net-label');
    if (dot) {
      const tone = tsOn || etOn ? ' on' : (tsConnecting || etConnecting ? ' warn' : '');
      dot.className = `bp-dot${tone}`;
    }
    if (label) {
      label.textContent = t('bpNetworkPill');
    }
  }

  function renderStreamBanner(snapshot) {
    const banner = byId('bp-stream-banner');
    if (!banner) return;
    const player = snapshot?.player;
    const streaming = player && (player.phase === 'connecting' || player.phase === 'streaming');
    banner.hidden = !streaming;
    if (!streaming) return;
    const target = player.appTitle ? `${player.hostName} · ${player.appTitle}` : (player.hostName || 'Remote');
    const title = byId('bp-stream-title');
    const statsEl = byId('bp-stream-stats');
    if (title) title.textContent = t(player.phase === 'streaming' ? 'playerStreaming' : 'playerConnecting', { target });
    if (statsEl) {
      const s = player.stats;
      statsEl.textContent = s ? `${s.width}×${s.height} · ${Math.round(s.decodedFps || s.fps)} FPS · ${s.rttMs} ms` : '';
    }
  }

  function renderHero(snapshot) {
    const hero = byId('bp-hero');
    if (!hero) return;
    const device = getFocusedDevice(snapshot);
    if (device) focusedHostId = device.id;

    if (shellEl) shellEl.dataset.aura = deviceAura(device, snapshot);

    const savedFocus = captureFocusKey(hero);
    hero.replaceChildren();
    if (!device) {
      const title = el('h1', 'bp-hero-title', t('bpNoHostsTitle'));
      const desc = el('p', 'bp-eyebrow-meta', t('bpNoHostsDesc'));
      const actions = el('div', 'bp-hero-actions');
      const addBtn = el('button', 'bp-btn-cta', `+ ${t('bpAddHostCard')}`);
      addBtn.type = 'button';
      addBtn.dataset.bpFocusKey = 'hero:add';
      addBtn.addEventListener('click', () => latestCtx?.onAddDevice?.());
      actions.append(addBtn);
      hero.append(title, desc, actions);
      restoreFocusKey(hero, savedFocus);
      return;
    }

    const avail = isDeviceAvailable(device, snapshot);
    const osName = device.platform === 'macos' || device.platform === 'darwin'
      ? 'macOS'
      : (device.platform === 'windows' || device.platform === 'win32' ? 'Windows' : 'Desktop');

    const eyebrow = el('div', 'bp-hero-eyebrow');
    const pill = el('span', 'bp-eyebrow-pill');
    const dot = el('span', `bp-dot${avail ? ' on' : ''}`);
    pill.append(dot, document.createTextNode(`${osName} · ${routeBadgeText(device, snapshot)}`));
    const meta = el('span', 'bp-eyebrow-meta', device.port && device.port !== 47989 ? `${device.address}:${device.port}` : device.address);
    eyebrow.append(pill, meta);

    const title = el('h1', 'bp-hero-title', device.name);

    const cs = snapshot?.clientSettings || {};
    const caps = el('div', 'bp-cap-row');
    const resLabel = String(cs.resolution || '1280x800').replace('x', '×');
    caps.append(el('span', 'bp-cap-chip', resLabel));
    caps.append(el('span', 'bp-cap-chip', `${cs.fps || 90} Hz`));
    if (cs.codec) caps.append(el('span', 'bp-cap-chip', cs.codec === 'auto' ? 'AUTO' : String(cs.codec).toUpperCase()));
    if (cs.hdr) caps.append(el('span', 'bp-cap-chip', 'HDR10'));
    caps.append(el('span', 'bp-cap-chip', t(cs.displayMode === 'secondary' ? 'bpVirtualDisplayCap' : (cs.displayMode === 'extend' ? 'displayModeExtend' : 'displayModePrimary'))));

    const actions = el('div', 'bp-hero-actions');
    if (avail && device.paired) {
      const primary = el('button', 'bp-btn-cta', t('bpStreamNowVirtual'));
      primary.type = 'button';
      primary.id = 'bp-hero-primary';
      primary.dataset.bpFocusKey = 'hero:primary';
      primary.addEventListener('click', () => latestCtx?.onQuickStream?.(device, 'secondary'));

      const secondary = el('button', 'bp-btn-glass', t('bpStreamNowPrimary'));
      secondary.type = 'button';
      secondary.dataset.bpFocusKey = 'hero:secondary';
      secondary.addEventListener('click', () => latestCtx?.onQuickStream?.(device, 'primary'));

      const appsBtn = el('button', 'bp-btn-glass', t('bpAppsAndMode'));
      appsBtn.type = 'button';
      appsBtn.dataset.bpFocusKey = 'hero:apps';
      appsBtn.addEventListener('click', () => latestCtx?.onOpenLaunchDialog?.(device));

      actions.append(primary, secondary, appsBtn);
    } else if (avail && !device.paired) {
      const pairBtn = el('button', 'bp-btn-cta', t('bpPairFirst'));
      pairBtn.type = 'button';
      pairBtn.dataset.bpFocusKey = 'hero:pair';
      pairBtn.addEventListener('click', () => latestCtx?.onPairDevice?.(device));
      actions.append(pairBtn);
    } else {
      const offBtn = el('button', 'bp-btn-cta', t('bpHostOffline'));
      offBtn.type = 'button';
      offBtn.disabled = true;
      actions.append(offBtn);
    }

    hero.append(eyebrow, title, caps, actions);

    // Quick-launch app chips for the focused online paired host
    if (avail && device.paired) {
      ensureAppsLoaded(device);
      const cached = hostAppsCache.get(device.id);
      const apps = Array.isArray(cached?.apps) ? cached.apps : [];
      if (apps.length > 0) {
        const quickRow = el('div', 'bp-quick-apps');
        quickRow.append(el('span', 'bp-quick-apps-label', t('bpQuickApps')));
        for (const app of apps.slice(0, 5)) {
          const chip = el('button', 'bp-app-chip', app.title);
          chip.type = 'button';
          chip.dataset.bpFocusKey = `hero:app:${app.id}`;
          chip.addEventListener('click', () => {
            latestCtx?.onStartAppStream?.({
              hostId: device.id,
              appId: app.id,
              appTitle: app.title,
              displayMode: cs.displayMode || 'secondary'
            });
          });
          quickRow.append(chip);
        }
        hero.append(quickRow);
      }
    }
    restoreFocusKey(hero, savedFocus);
  }

  function renderRail(snapshot) {
    const rail = byId('bp-rail');
    if (!rail) return;
    const devices = Array.isArray(snapshot?.remoteDevices) ? snapshot.remoteDevices : [];
    const countEl = byId('bp-rail-count');
    if (countEl) countEl.textContent = t('deviceCountUnit', { count: devices.length });

    const focused = getFocusedDevice(snapshot);
    const savedFocus = captureFocusKey(rail);
    rail.replaceChildren();

    for (const device of devices) {
      const avail = isDeviceAvailable(device, snapshot);
      const kind = deviceKind(device, snapshot);
      const card = el('button', 'bp-card');
      card.type = 'button';
      card.dataset.kind = kind;
      card.dataset.hostId = device.id;
      card.dataset.bpFocusKey = `rail:${device.id}`;
      card.dataset.active = String(focused?.id === device.id);

      const top = el('div', 'bp-card-top');
      const badge = el('span', 'bp-card-badge');
      badge.append(el('span', `bp-dot${avail ? ' on' : ''}`), document.createTextNode(avail ? (device.paired ? t('bpReadyToStream') : t('deviceUnpaired')) : t('deviceOffline')));
      const osTag = el('span', 'bp-card-os', device.platform === 'macos' || device.platform === 'darwin' ? 'macOS' : 'Windows');
      top.append(badge, osTag);

      const bottom = el('div', 'bp-card-bottom');
      bottom.append(
        el('strong', 'bp-card-name', device.name),
        el('span', 'bp-card-sub', routeBadgeText(device, snapshot))
      );

      card.append(createSvgArt(kind), top, bottom);

      const selectDevice = () => {
        if (focusedHostId === device.id) return;
        focusedHostId = device.id;
        for (const c of rail.querySelectorAll('.bp-card[data-host-id]')) {
          c.dataset.active = String(c.dataset.hostId === device.id);
        }
        renderHero(latestSnapshot);
      };
      card.addEventListener('focus', selectDevice);
      card.addEventListener('mouseenter', selectDevice);
      card.addEventListener('click', () => {
        if (focusedHostId !== device.id) {
          selectDevice();
          return;
        }
        if (avail && device.paired) latestCtx?.onQuickStream?.(device, 'secondary');
        else if (avail) latestCtx?.onPairDevice?.(device);
      });

      rail.append(card);
    }

    const addCard = el('button', 'bp-card bp-card-add');
    addCard.type = 'button';
    addCard.id = 'bp-add-host-card';
    addCard.dataset.bpFocusKey = 'rail:add';
    const addIcon = el('span', 'bp-card-add-icon');
    addIcon.innerHTML = '<svg class="icon" aria-hidden="true"><use href="#i-plus"/></svg>';
    const addText = el('div', 'bp-card-bottom');
    addText.append(
      el('strong', 'bp-card-name', t('bpAddHostCard')),
      el('span', 'bp-card-sub', t('bpAddHostSub'))
    );
    addCard.append(addIcon, addText);
    addCard.addEventListener('click', () => latestCtx?.onAddDevice?.());
    rail.append(addCard);
    restoreFocusKey(rail, savedFocus);
  }

  function makePillGroupCard(groupKey, title, desc, options, activeValue, onSelect, { disabled = false } = {}) {
    const card = el('div', 'bp-setting-card');
    const meta = el('div', 'bp-setting-meta');
    meta.append(el('strong', '', title));
    if (desc) meta.append(el('small', '', desc));
    const group = el('div', 'bp-pill-group');
    for (const opt of options) {
      const btn = el('button', 'bp-opt-pill', opt.label);
      btn.type = 'button';
      btn.disabled = disabled || Boolean(opt.disabled);
      btn.dataset.bpFocusKey = `${groupKey}:${opt.value}`;
      btn.setAttribute('aria-pressed', String(String(opt.value) === String(activeValue)));
      btn.addEventListener('click', () => {
        if (btn.disabled) return;
        onSelect(opt.value);
      });
      group.append(btn);
    }
    card.append(meta, group);
    return card;
  }

  function clampBitrateMbps(value) {
    const numeric = Number(value);
    if (!Number.isFinite(numeric)) return BITRATE_MIN_MBPS;
    return Math.min(BITRATE_MAX_MBPS, Math.max(BITRATE_MIN_MBPS, Math.round(numeric)));
  }

  function roundBitrateMbps(kbps, fallbackMbps) {
    const numeric = Number(kbps);
    if (!Number.isFinite(numeric)) return clampBitrateMbps(fallbackMbps);
    return clampBitrateMbps(Math.round(numeric / 1000));
  }

  function setRangeFill(input, mbps) {
    const span = BITRATE_MAX_MBPS - BITRATE_MIN_MBPS;
    const ratio = span > 0 ? ((Number(mbps) - BITRATE_MIN_MBPS) / span) * 100 : 0;
    const percent = Math.max(0, Math.min(100, ratio));
    if (input.style && typeof input.style.setProperty === 'function') {
      input.style.setProperty('--bp-fill', `${percent}%`);
    }
  }

  function makeBitrateCard(presetPrefix, sliderKey, title, desc, kbps, fallbackMbps, onCommit) {
    const current = roundBitrateMbps(kbps, fallbackMbps);
    const card = el('div', 'bp-setting-card bp-slider-card');
    const meta = el('div', 'bp-setting-meta');
    meta.append(el('strong', '', title));
    if (desc) meta.append(el('small', '', desc));

    const control = el('div', 'bp-slider-control');
    const head = el('div', 'bp-slider-head');
    const valueEl = el('output', 'bp-slider-value', `${current} Mbps`);
    valueEl.setAttribute('aria-live', 'off');
    head.append(valueEl);

    const input = el('input', 'bp-range');
    input.type = 'range';
    input.min = String(BITRATE_MIN_MBPS);
    input.max = String(BITRATE_MAX_MBPS);
    input.step = String(BITRATE_STEP_MBPS);
    input.value = String(current);
    input.setAttribute('min', String(BITRATE_MIN_MBPS));
    input.setAttribute('max', String(BITRATE_MAX_MBPS));
    input.setAttribute('step', String(BITRATE_STEP_MBPS));
    input.setAttribute('aria-label', title);
    input.setAttribute('aria-valuetext', `${current} Mbps`);
    input.dataset.bpFocusKey = sliderKey;
    input.dataset.bpRangeStep = String(BITRATE_GAMEPAD_STEP_MBPS);
    setRangeFill(input, current);

    const presets = el('div', 'bp-slider-presets');
    presets.setAttribute('role', 'group');
    presets.setAttribute('aria-label', t('bpBitratePresetsLabel'));
    const presetButtons = new Map();

    const syncUi = (mbps) => {
      valueEl.textContent = `${mbps} Mbps`;
      input.setAttribute('aria-valuetext', `${mbps} Mbps`);
      setRangeFill(input, mbps);
      for (const [preset, button] of presetButtons) {
        button.setAttribute('aria-pressed', String(preset === mbps));
      }
    };

    for (const preset of BITRATE_OPTIONS) {
      const button = el('button', 'bp-opt-pill small', `${preset}M`);
      button.type = 'button';
      button.dataset.bpFocusKey = `${presetPrefix}:${preset}`;
      button.setAttribute('aria-pressed', String(preset === current));
      button.addEventListener('click', () => {
        if (button.disabled) return;
        input.value = String(preset);
        syncUi(preset);
        onCommit(preset * 1000);
      });
      presetButtons.set(preset, button);
      presets.append(button);
    }

    input.addEventListener('input', () => {
      const mbps = clampBitrateMbps(input.value);
      input.value = String(mbps);
      syncUi(mbps);
    });
    input.addEventListener('change', () => {
      const mbps = clampBitrateMbps(input.value);
      input.value = String(mbps);
      syncUi(mbps);
      onCommit(mbps * 1000);
    });

    const ticks = el('div', 'bp-slider-ticks');
    const mid = Math.round((BITRATE_MIN_MBPS + BITRATE_MAX_MBPS) / 2);
    ticks.append(
      el('span', '', `${BITRATE_MIN_MBPS} Mbps`),
      el('span', '', `${mid} Mbps`),
      el('span', '', `${BITRATE_MAX_MBPS} Mbps`)
    );

    control.append(
      head,
      input,
      ticks,
      presets,
      el('p', 'bp-slider-hint', t('bpBitrateSliderHint'))
    );
    card.append(meta, control);
    return card;
  }

  function readNoticeState() {
    const notice = byId('bp-notice');
    const message = byId('bp-notice-message');
    if (!notice || !message || notice.hidden) return null;
    const text = String(message.textContent || '').trim();
    if (!text) return null;
    return {
      text,
      tone: String(notice.className || '').includes('notice-info') ? 'info' : 'error'
    };
  }

  function makeNetworkFeedback(notice, prefix) {
    const box = el('div', `bp-net-feedback${notice?.tone === 'info' ? ' info' : ''}`);
    box.setAttribute('role', notice?.tone === 'info' ? 'status' : 'alert');
    box.hidden = !notice;
    if (!notice) return box;
    box.append(el('span', 'bp-net-feedback-text', notice.text));
    const dismiss = el('button', 'bp-btn-glass tiny', t('close'));
    dismiss.type = 'button';
    dismiss.dataset.bpFocusKey = `${prefix}:notice-dismiss`;
    dismiss.addEventListener('click', () => latestCtx?.onDismissNotice?.());
    box.append(dismiss);
    return box;
  }

  function peerLinesToList(raw) {
    return String(raw ?? '')
      .split(/[\r\n,]+/)
      .map((item) => item.trim())
      .filter(Boolean);
  }

  function snapshotPeerKey(peers) {
    const list = Array.isArray(peers) ? peers.map((item) => String(item ?? '').trim()).filter(Boolean) : [];
    return list.join('\n');
  }

  function syncNetDrafts(snapshot) {
    const ts = snapshot?.remoteAccess || {};
    const et = snapshot?.easytier || {};
    if (netDrafts.tailscaleListenPortDirty) {
      const configured = Number.isInteger(ts.customListenPort) && ts.customListenPort > 0 ? String(ts.customListenPort) : '';
      if (String(netDrafts.tailscaleListenPort ?? '').trim() === configured) {
        netDrafts.tailscaleListenPortDirty = false;
        netDrafts.tailscaleListenPort = '';
      }
    }
    if (netDrafts.easytierNetworkNameDirty) {
      if (String(netDrafts.easytierNetworkName ?? '').trim() === String(et.networkName ?? '').trim()) {
        netDrafts.easytierNetworkNameDirty = false;
        netDrafts.easytierNetworkName = '';
      }
    }
    if (netDrafts.easytierPeersDirty) {
      const draftKey = peerLinesToList(netDrafts.easytierPeers).join('\n');
      if (draftKey === snapshotPeerKey(et.customPeers)) {
        netDrafts.easytierPeersDirty = false;
        netDrafts.easytierPeers = '';
      }
    }
    if (netDrafts.easytierListenPortDirty) {
      const configured = Number.isInteger(et.customListenPort) && et.customListenPort > 0 ? String(et.customListenPort) : '';
      if (String(netDrafts.easytierListenPort ?? '').trim() === configured) {
        netDrafts.easytierListenPortDirty = false;
        netDrafts.easytierListenPort = '';
      }
    }
  }

  function clearTailscalePortDraft() {
    netDrafts.tailscaleListenPort = '';
    netDrafts.tailscaleListenPortDirty = false;
  }

  function clearEasyTierPortDraft() {
    netDrafts.easytierListenPort = '';
    netDrafts.easytierListenPortDirty = false;
  }

  function clearInviteDraft() {
    netDrafts.easytierInvite = '';
  }

  function clearEasyTierDrafts() {
    netDrafts.easytierNetworkName = '';
    netDrafts.easytierNetworkNameDirty = false;
    netDrafts.easytierNetworkSecret = '';
    netDrafts.easytierPeers = '';
    netDrafts.easytierPeersDirty = false;
    netDrafts.easytierInvite = '';
  }

  function handleActionResult(result, onSuccess) {
    if (result && typeof result.then === 'function') {
      result.then((ok) => {
        if (ok === false) return;
        if (typeof onSuccess === 'function') onSuccess();
        if (latestSnapshot) render(latestSnapshot, latestCtx || {});
      }).catch(() => {});
      return;
    }
    if (result === false) return;
    if (typeof onSuccess === 'function') onSuccess();
  }

  function makeScopeToggle(scope, id, enabled, available, onChange, ariaLabel) {
    if (scope === 'sheet') {
      const button = el('button', 'bp-switch');
      button.type = 'button';
      button.setAttribute('role', 'switch');
      button.setAttribute('aria-checked', String(enabled));
      button.setAttribute('aria-label', ariaLabel);
      button.disabled = !available;
      button.dataset.bpFocusKey = `net:${id}`;
      button.addEventListener('click', () => {
        if (button.disabled) return;
        onChange(!enabled);
      });
      return button;
    }
    const group = el('div', 'bp-pill-group');
    for (const value of [true, false]) {
      const button = el('button', 'bp-opt-pill small', t(value ? 'bpOn' : 'bpOff'));
      button.type = 'button';
      button.disabled = !available;
      button.dataset.bpFocusKey = `set-pill:${id}:${value}`;
      button.setAttribute('aria-pressed', String(enabled === value));
      button.addEventListener('click', () => {
        if (button.disabled || enabled === value) return;
        onChange(value);
      });
      group.append(button);
    }
    return group;
  }

  function makeInfoItem(label, value) {
    const item = el('div', 'bp-net-info');
    item.append(el('span', 'bp-net-info-label', label));
    const valueEl = el('span', 'bp-net-info-value');
    if (Array.isArray(value)) valueEl.append(...value);
    else valueEl.textContent = value;
    item.append(valueEl);
    return item;
  }

  function getEasyTierPhaseLabel(et) {
    const phase = et?.phase || 'stopped';
    const hasError = typeof et?.error === 'string' && et.error.trim().length > 0;
    if ((phase === 'starting' || phase === 'reconnecting') && et?.signalingConnected !== true && hasError) {
      return 'easytierPhaseUnreachable';
    }
    return EASYTIER_PHASE_LABELS[phase] || 'easytierPhaseStopped';
  }

  function draftPortValue(configured, draft, dirty) {
    if (dirty) return draft;
    return Number.isInteger(configured) && configured > 0 ? String(configured) : '';
  }

  function buildTailscalePanel(ts, scope) {
    const prefix = scope === 'sheet' ? 'bp-net' : 'set-net';
    const available = ts.available === true;
    const enabled = ts.enabled === true;
    const phase = ts.phase || 'stopped';
    const online = enabled && phase === 'running';
    const warn = enabled && !online && (phase === 'starting' || phase === 'needs_login' || phase === 'needs_machine_auth');

    const panel = el('section', 'bp-net-panel bp-net-panel-tailscale');
    const head = el('div', 'bp-net-head');
    const heading = el('div', 'bp-net-heading');
    heading.append(el('span', `bp-dot${online ? ' on' : warn ? ' warn' : ''}`));
    const headingText = el('div', 'bp-net-heading-text');
    const stateText = t(REMOTE_ACCESS_PHASE_LABELS[phase] || 'remoteAccessStopped');
    headingText.append(
      el('strong', '', 'Tailscale'),
      el('span', `bp-net-state${online ? ' on' : phase === 'error' ? ' error' : warn ? ' warn' : ''}`, stateText)
    );
    heading.append(headingText);
    const headActions = el('div', 'bp-net-head-actions');
    headActions.append(makeScopeToggle(
      scope,
      'tailscale',
      enabled,
      available,
      (next) => latestCtx?.onToggleTailscale?.(next),
      t('tailscaleToggleLabel')
    ));
    head.append(heading, headActions);
    panel.append(head);

    if (!available) {
      panel.append(el('p', 'bp-net-unavailable', t('tailscaleNotAvailable')));
      return panel;
    }

    if (ts.error) panel.append(el('p', 'bp-net-error', String(ts.error)));
    if ((phase === 'running' || phase === 'starting') && ts.wgPortFallback === true) {
      panel.append(el('p', 'bp-net-warning', t('meshPortFallbackNotice')));
    }

    const ip = ts.ip || ts.displayAddress || '';
    const hostname = ts.dnsName || ts.hostname || '';
    const peers = Array.isArray(ts.peers) ? ts.peers : [];
    const onlinePeers = peers.filter((peer) => peer && peer.online).length;
    const relayName = peers
      .map((peer) => (typeof peer?.relay === 'string' ? peer.relay : ''))
      .find(Boolean) || '';
    const wgPort = Number.isInteger(ts.wgPort) && ts.wgPort > 0 && ts.wgPort <= 65535 ? ts.wgPort : 0;
    const mode = phase !== 'running'
      ? t('bpNetIdle')
      : ts.connectionMode === 'direct'
        ? `${t('bpDirect')}${ts.directIpFamily ? ` (${String(ts.directIpFamily).toUpperCase()})` : ''}`
        : ts.connectionMode === 'relay'
          ? `${t('routeRelay')}${relayName ? ` · ${relayName}` : ''}`
          : t('bpNetIdle');

    const infoGrid = el('div', 'bp-net-info-grid');
    infoGrid.append(
      makeInfoItem(t('bpNetIpLabel'), [el('code', '', ip || '—')]),
      makeInfoItem(t('bpNetHostnameLabel'), hostname || '—'),
      makeInfoItem(t('bpNetUdpPortLabel'), wgPort > 0 ? String(wgPort) : '—'),
      makeInfoItem(t('bpNetPeersLabel'), t('bpNetPeersOnline', { online: onlinePeers, total: peers.length })),
      makeInfoItem(t('bpNetModeLabel'), mode)
    );
    panel.append(infoGrid);

    const authUrl = typeof ts.authUrl === 'string' && ts.authUrl.startsWith('https://') ? ts.authUrl : '';
    if (authUrl) {
      const loginBox = el('div', 'bp-login-box');
      const loginHead = el('div', 'bp-login-head');
      loginHead.append(el('span', 'bp-login-label', t('bpNetLoginUrlLabel')));
      const copyUrl = el('button', 'bp-btn-glass tiny bp-btn-primary', t('bpNetCopyLoginUrl'));
      copyUrl.type = 'button';
      copyUrl.dataset.bpFocusKey = `${prefix}:tailscale:copy-url`;
      copyUrl.addEventListener('click', () => latestCtx?.onTailscaleCopyAuthUrl?.(authUrl));
      loginHead.append(copyUrl);
      loginBox.append(loginHead, el('code', 'bp-login-url', authUrl));
      panel.append(loginBox);
    } else if (phase === 'needs_login') {
      panel.append(el('p', 'bp-net-hint', t('bpNetLoginHint')));
    } else if (phase === 'needs_machine_auth') {
      panel.append(el('p', 'bp-net-hint', t('remoteAccessNeedsApprovalHelp')));
    }

    const actions = el('div', 'bp-net-actions');
    const loginBtn = el(
      'button',
      `bp-btn-glass small${phase === 'needs_login' || phase === 'needs_machine_auth' ? ' bp-btn-primary' : ''}`,
      t('remoteAccessSignIn')
    );
    loginBtn.type = 'button';
    loginBtn.dataset.bpFocusKey = `${prefix}:tailscale:login`;
    loginBtn.addEventListener('click', () => latestCtx?.onTailscaleLogin?.());

    const copyAddr = el('button', 'bp-btn-glass small', t('copyRemoteAddress'));
    copyAddr.type = 'button';
    copyAddr.disabled = !ip;
    copyAddr.dataset.bpFocusKey = `${prefix}:tailscale:copy-address`;
    copyAddr.addEventListener('click', () => latestCtx?.onTailscaleCopyAddress?.());

    const logoutBtn = el('button', 'bp-btn-glass small bp-btn-danger', t('remoteAccessSignOut'));
    logoutBtn.type = 'button';
    logoutBtn.disabled = !enabled && phase === 'stopped' && !authUrl;
    logoutBtn.dataset.bpFocusKey = `${prefix}:tailscale:logout`;
    logoutBtn.addEventListener('click', () => latestCtx?.onTailscaleLogout?.());

    actions.append(loginBtn, copyAddr, logoutBtn);
    panel.append(actions);

    const portBlock = el('div', 'bp-net-block');
    portBlock.append(el('span', 'bp-net-field-label', t('meshListenPortHeading')));
    const portRow = el('div', 'bp-net-inline');
    const portInput = el('input');
    portInput.type = 'number';
    portInput.min = '1024';
    portInput.max = '65535';
    portInput.step = '1';
    portInput.inputMode = 'numeric';
    portInput.autocomplete = 'off';
    portInput.setAttribute('min', '1024');
    portInput.setAttribute('max', '65535');
    portInput.setAttribute('step', '1');
    portInput.setAttribute('inputmode', 'numeric');
    portInput.setAttribute('autocomplete', 'off');
    portInput.setAttribute('aria-label', t('meshListenPortHeading'));
    portInput.placeholder = t('tailscaleListenPortPlaceholder');
    portInput.setAttribute('placeholder', t('tailscaleListenPortPlaceholder'));
    portInput.dataset.bpFocusKey = `${prefix}:tailscale:port`;
    portInput.value = draftPortValue(ts.customListenPort, netDrafts.tailscaleListenPort, netDrafts.tailscaleListenPortDirty);
    portInput.addEventListener('input', () => {
      netDrafts.tailscaleListenPort = portInput.value;
      netDrafts.tailscaleListenPortDirty = true;
    });
    const portSave = el('button', 'bp-btn-glass small', t('meshListenPortSave'));
    portSave.type = 'button';
    portSave.dataset.bpFocusKey = `${prefix}:tailscale:port-save`;
    portSave.addEventListener('click', () => {
      const rawPort = String(portInput.value ?? '').trim();
      netDrafts.tailscaleListenPort = portInput.value;
      netDrafts.tailscaleListenPortDirty = true;
      const result = latestCtx?.onTailscaleListenPortApply?.(rawPort);
      handleActionResult(result, clearTailscalePortDraft);
    });
    portRow.append(portInput, portSave);
    portBlock.append(portRow, el('small', 'bp-net-hint', t('tailscaleListenPortHint')));
    panel.append(portBlock);
    return panel;
  }

  function buildEasyTierPanel(et, scope) {
    const prefix = scope === 'sheet' ? 'bp-net' : 'set-net';
    const available = et.available === true;
    const enabled = et.enabled === true;
    const phase = et.phase || 'stopped';
    const online = enabled && phase === 'running';
    const warn = enabled && (phase === 'starting' || phase === 'reconnecting');

    const panel = el('section', 'bp-net-panel bp-net-panel-easytier');
    const head = el('div', 'bp-net-head');
    const heading = el('div', 'bp-net-heading');
    heading.append(el('span', `bp-dot${online ? ' on' : warn ? ' warn' : ''}`));
    const headingText = el('div', 'bp-net-heading-text');
    const stateText = t(getEasyTierPhaseLabel(et));
    headingText.append(
      el('strong', '', 'EasyTier'),
      el('span', `bp-net-state${online ? ' on' : phase === 'error' ? ' error' : warn ? ' warn' : ''}`, stateText)
    );
    heading.append(headingText);
    const headActions = el('div', 'bp-net-head-actions');
    headActions.append(makeScopeToggle(
      scope,
      'easytier',
      enabled,
      available,
      (next) => latestCtx?.onToggleEasyTier?.(next),
      t('easytierToggleLabel')
    ));
    head.append(heading, headActions);
    panel.append(head);

    if (!available) {
      panel.append(el('p', 'bp-net-unavailable', t('easytierNotAvailable')));
      return panel;
    }

    if (et.error) panel.append(el('p', 'bp-net-error', String(et.error)));
    if ((phase === 'running' || phase === 'starting' || phase === 'reconnecting') && et.listenPortFallback === true) {
      panel.append(el('p', 'bp-net-warning', t('meshPortFallbackNotice')));
    }

    const ip = et.ip || et.displayAddress || '';
    const peers = Array.isArray(et.peers) ? et.peers : [];
    const onlinePeers = peers.filter((peer) => peer && peer.online).length;
    const relayName = et.relay || peers
      .map((peer) => (typeof peer?.relay === 'string' ? peer.relay : ''))
      .find(Boolean) || '';
    const mode = phase !== 'running'
      ? t('bpNetIdle')
      : et.connectionMode === 'direct'
        ? `${t('bpDirect')}${et.directIpFamily ? ` (${String(et.directIpFamily).toUpperCase()})` : ''}`
        : et.connectionMode === 'relay'
          ? `${t('bpRelay')}${relayName ? ` · ${relayName}` : ''}`
          : t('bpNetIdle');
    const infoGrid = el('div', 'bp-net-info-grid');
    infoGrid.append(
      makeInfoItem(t('bpNetVirtualIp'), ip || '—'),
      makeInfoItem(t('bpNetPeersLabel'), t('easytierPeerCount', { count: onlinePeers })),
      makeInfoItem(t('bpNetModeLabel'), mode)
    );
    panel.append(infoGrid);
    panel.append(el('p', 'bp-net-hint', t('easytierCardHelp')));

    const form = el('div', 'bp-net-form');
    const fieldGrid = el('div', 'bp-net-field-grid');

    const nameField = el('label', 'bp-net-field');
    nameField.append(el('span', '', t('bpEasyTierNetworkName')));
    const nameInput = el('input');
    nameInput.type = 'text';
    nameInput.maxLength = 64;
    nameInput.spellcheck = false;
    nameInput.autocomplete = 'off';
    nameInput.setAttribute('maxlength', '64');
    nameInput.setAttribute('autocomplete', 'off');
    nameInput.setAttribute('spellcheck', 'false');
    nameInput.placeholder = t('bpEasyTierNetworkNamePlaceholder');
    nameInput.setAttribute('placeholder', t('bpEasyTierNetworkNamePlaceholder'));
    nameInput.dataset.bpFocusKey = `${prefix}:easytier:name`;
    nameInput.value = netDrafts.easytierNetworkNameDirty
      ? netDrafts.easytierNetworkName
      : (et.networkName || '');
    nameInput.addEventListener('input', () => {
      netDrafts.easytierNetworkName = nameInput.value;
      netDrafts.easytierNetworkNameDirty = true;
    });
    nameField.append(nameInput);

    const secretField = el('label', 'bp-net-field');
    secretField.append(el('span', '', t('bpEasyTierNetworkSecret')));
    const secretInput = el('input');
    secretInput.type = 'password';
    secretInput.maxLength = 128;
    secretInput.autocomplete = 'new-password';
    secretInput.spellcheck = false;
    secretInput.setAttribute('maxlength', '128');
    secretInput.setAttribute('autocomplete', 'new-password');
    secretInput.setAttribute('spellcheck', 'false');
    secretInput.placeholder = t('bpEasyTierSecretPlaceholder');
    secretInput.setAttribute('placeholder', t('bpEasyTierSecretPlaceholder'));
    secretInput.dataset.bpFocusKey = `${prefix}:easytier:secret`;
    secretInput.value = netDrafts.easytierNetworkSecret || '';
    secretInput.addEventListener('input', () => {
      netDrafts.easytierNetworkSecret = secretInput.value;
    });
    secretField.append(secretInput);

    fieldGrid.append(nameField, secretField);

    const peersField = el('label', 'bp-net-field');
    peersField.append(el('span', '', t('easytierNodesHeading')));
    const peersInput = el('textarea');
    peersInput.rows = 2;
    peersInput.spellcheck = false;
    peersInput.setAttribute('rows', '2');
    peersInput.setAttribute('spellcheck', 'false');
    peersInput.placeholder = t('easytierNodesPlaceholder');
    peersInput.setAttribute('placeholder', t('easytierNodesPlaceholder'));
    peersInput.dataset.bpFocusKey = `${prefix}:easytier:peers`;
    peersInput.value = netDrafts.easytierPeersDirty
      ? netDrafts.easytierPeers
      : (Array.isArray(et.customPeers) ? et.customPeers.join('\n') : '');
    peersInput.addEventListener('input', () => {
      netDrafts.easytierPeers = peersInput.value;
      netDrafts.easytierPeersDirty = true;
    });
    peersField.append(peersInput);

    const actions = el('div', 'bp-net-actions');
    const applyBtn = el('button', 'bp-btn-glass small bp-btn-primary', t('easytierSaveAndConnect'));
    applyBtn.type = 'button';
    applyBtn.dataset.bpFocusKey = `${prefix}:easytier:apply`;
    applyBtn.addEventListener('click', () => {
      const payload = {
        networkName: String(nameInput.value ?? '').trim(),
        networkSecret: String(secretInput.value ?? ''),
        peers: String(peersInput.value ?? '')
      };
      netDrafts.easytierNetworkName = nameInput.value;
      netDrafts.easytierNetworkNameDirty = true;
      netDrafts.easytierNetworkSecret = secretInput.value;
      netDrafts.easytierPeers = peersInput.value;
      netDrafts.easytierPeersDirty = true;
      const result = latestCtx?.onEasyTierApply?.(payload);
      handleActionResult(result, clearEasyTierDrafts);
    });

    const copyBtn = el('button', 'bp-btn-glass small', t('easytierCopyInvite'));
    copyBtn.type = 'button';
    copyBtn.dataset.bpFocusKey = `${prefix}:easytier:copy-invite`;
    copyBtn.addEventListener('click', () => latestCtx?.onEasyTierCopyInvite?.());

    const regenBtn = el('button', 'bp-btn-glass small', t('easytierRegenerate'));
    regenBtn.type = 'button';
    regenBtn.dataset.bpFocusKey = `${prefix}:easytier:regenerate`;
    regenBtn.addEventListener('click', () => latestCtx?.onEasyTierRegenerate?.());

    actions.append(applyBtn, copyBtn, regenBtn);
    form.append(fieldGrid, peersField, actions, el('p', 'bp-net-hint', t('bpEasyTierSecretKeepNote')));

    const joinBlock = el('div', 'bp-net-block');
    joinBlock.append(el('span', 'bp-net-field-label', t('easytierJoinHeading')));
    const joinRow = el('div', 'bp-net-inline');
    const inviteInput = el('input');
    inviteInput.type = 'text';
    inviteInput.spellcheck = false;
    inviteInput.autocomplete = 'off';
    inviteInput.setAttribute('spellcheck', 'false');
    inviteInput.setAttribute('autocomplete', 'off');
    inviteInput.placeholder = t('easytierInvitePlaceholder');
    inviteInput.setAttribute('placeholder', t('easytierInvitePlaceholder'));
    inviteInput.dataset.bpFocusKey = `${prefix}:easytier:invite`;
    inviteInput.value = netDrafts.easytierInvite || '';
    inviteInput.addEventListener('input', () => {
      netDrafts.easytierInvite = inviteInput.value;
    });
    const importBtn = el('button', 'bp-btn-glass small', t('easytierImportInvite'));
    importBtn.type = 'button';
    importBtn.dataset.bpFocusKey = `${prefix}:easytier:import`;
    importBtn.addEventListener('click', () => {
      const token = String(inviteInput.value ?? '').trim();
      netDrafts.easytierInvite = inviteInput.value;
      const result = latestCtx?.onEasyTierImportInvite?.(token);
      handleActionResult(result, clearInviteDraft);
    });
    joinRow.append(inviteInput, importBtn);
    joinBlock.append(joinRow);

    const portBlock = el('div', 'bp-net-block');
    portBlock.append(el('span', 'bp-net-field-label', t('meshListenPortHeading')));
    const portRow = el('div', 'bp-net-inline');
    const portInput = el('input');
    portInput.type = 'number';
    portInput.min = '1024';
    portInput.max = '65535';
    portInput.step = '1';
    portInput.inputMode = 'numeric';
    portInput.autocomplete = 'off';
    portInput.setAttribute('min', '1024');
    portInput.setAttribute('max', '65535');
    portInput.setAttribute('step', '1');
    portInput.setAttribute('inputmode', 'numeric');
    portInput.setAttribute('autocomplete', 'off');
    portInput.setAttribute('aria-label', t('meshListenPortHeading'));
    portInput.placeholder = t('easytierListenPortPlaceholder');
    portInput.setAttribute('placeholder', t('easytierListenPortPlaceholder'));
    portInput.dataset.bpFocusKey = `${prefix}:easytier:port`;
    portInput.value = draftPortValue(et.customListenPort, netDrafts.easytierListenPort, netDrafts.easytierListenPortDirty);
    portInput.addEventListener('input', () => {
      netDrafts.easytierListenPort = portInput.value;
      netDrafts.easytierListenPortDirty = true;
    });
    const portSave = el('button', 'bp-btn-glass small', t('meshListenPortSave'));
    portSave.type = 'button';
    portSave.dataset.bpFocusKey = `${prefix}:easytier:port-save`;
    portSave.addEventListener('click', () => {
      const rawPort = String(portInput.value ?? '').trim();
      netDrafts.easytierListenPort = portInput.value;
      netDrafts.easytierListenPortDirty = true;
      const result = latestCtx?.onEasyTierListenPortApply?.(rawPort);
      handleActionResult(result, clearEasyTierPortDraft);
    });
    portRow.append(portInput, portSave);
    portBlock.append(portRow, el('small', 'bp-net-hint', t('easytierListenPortHint')));

    panel.append(form, joinBlock, portBlock);
    return panel;
  }

  function buildNetworkPanels(snapshot, scope) {
    return [
      buildTailscalePanel(snapshot?.remoteAccess || {}, scope),
      buildEasyTierPanel(snapshot?.easytier || {}, scope)
    ];
  }

  function renderSettings(snapshot) {
    const cats = byId('bp-settings-cats');
    const content = byId('bp-settings-content');
    if (!cats || !content) return;

    const catDefs = [
      { id: 'display', key: 'bpCatDisplay' },
      { id: 'controls', key: 'bpCatControls' },
      { id: 'network', key: 'bpCatNetwork' },
      { id: 'general', key: 'bpCatGeneral' }
    ];
    const savedCatFocus = captureFocusKey(cats);
    cats.replaceChildren();
    for (const c of catDefs) {
      const btn = el('button', 'bp-cat-btn', t(c.key));
      btn.type = 'button';
      btn.dataset.bpFocusKey = `set-cat:${c.id}`;
      btn.setAttribute('aria-selected', String(activeSettingsCat === c.id));
      btn.addEventListener('click', () => {
        activeSettingsCat = c.id;
        renderSettings(latestSnapshot);
      });
      cats.append(btn);
    }
    restoreFocusKey(cats, savedCatFocus);

    const cs = snapshot?.clientSettings || {};
    const prefs = snapshot?.preferences || {};
    const saveClient = (patch) => latestCtx?.onSaveClientSettings?.(patch);
    const savePrefs = (patch) => latestCtx?.onSavePreferences?.(patch);
    syncNetDrafts(snapshot);

    const savedContentFocus = captureFocusKey(content);
    content.replaceChildren();
    if (activeSettingsCat === 'display') {
      content.append(
        makePillGroupCard(
          'set-pill:res',
          t('clientResolution'),
          t('clientResolutionHelp'),
          RESOLUTIONS.map((r) => ({ value: r, label: r.replace('x', '×') })),
          cs.resolution || '1280x800',
          (value) => saveClient({ resolution: value })
        ),
        makePillGroupCard(
          'set-pill:fps',
          t('clientFps'),
          t('clientFpsHelp'),
          FPS_OPTIONS.map((f) => ({ value: f, label: `${f} FPS` })),
          cs.fps || 90,
          (value) => saveClient({ fps: Number(value) })
        ),
        makePillGroupCard(
          'set-pill:codec',
          t('clientCodec'),
          t('clientCodecHelp'),
          CODEC_OPTIONS.map((c) => ({ value: c.value, label: c.label || t(c.key) })),
          cs.codec || 'auto',
          (value) => saveClient({ codec: value })
        ),
        makePillGroupCard(
          'set-pill:displayMode',
          t('clientDisplayMode'),
          t('clientDisplayModeHelp'),
          DISPLAY_MODE_OPTIONS.map((m) => ({ value: m.value, label: t(m.key) })),
          cs.displayMode || 'secondary',
          (value) => saveClient({ displayMode: value })
        ),
        makeBitrateCard(
          'set-pill:lanBitrate',
          'set-slider:lanBitrate',
          t('bpLanBitrateShort'),
          t('clientBitrateHelp'),
          cs.bitrateKbps || 20000,
          20,
          (kbps) => saveClient({ bitrateKbps: kbps })
        ),
        makePillGroupCard(
          'set-pill:hdr',
          t('clientHdr'),
          t('clientHdrHelp'),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          cs.hdr === true,
          (value) => saveClient({ hdr: value === true })
        ),
        makePillGroupCard(
          'set-pill:stats',
          t('clientStatsOverlay'),
          t('clientStatsOverlayHelp'),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          cs.showStatsOverlay === true,
          (value) => saveClient({ showStatsOverlay: value === true })
        )
      );
    } else if (activeSettingsCat === 'controls') {
      content.append(
        makePillGroupCard(
          'set-pill:mouseMode',
          t('clientMouseMode'),
          t('clientMouseModeHelp'),
          [{ value: 'relative', label: t('mouseModeRelative') }, { value: 'absolute', label: t('mouseModeAbsolute') }],
          cs.mouseMode || 'relative',
          (value) => saveClient({ mouseMode: value })
        ),
        makePillGroupCard(
          'set-pill:windowMode',
          t('clientWindowMode'),
          t('clientWindowModeHelp'),
          [{ value: 'fullscreen', label: t('windowModeFullscreen') }, { value: 'windowed', label: t('windowModeWindowed') }],
          cs.windowMode || 'fullscreen',
          (value) => saveClient({ windowMode: value })
        ),
        makePillGroupCard(
          'set-pill:captureKeys',
          t('clientCaptureKeys'),
          t('clientCaptureKeysHelp'),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          cs.captureSystemKeys === true,
          (value) => saveClient({ captureSystemKeys: value === true })
        ),
        makePillGroupCard(
          'set-pill:clipboardSync',
          t('clientClipboardSync'),
          t('clientClipboardSyncHelp'),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          cs.clipboardSync !== false,
          (value) => saveClient({ clipboardSync: value === true })
        ),
        makePillGroupCard(
          'set-pill:micMode',
          t('clientMicMode'),
          t('clientMicModeHelp'),
          [
            { value: 'auto', label: t('clientMicModeAuto') },
            { value: 'manual', label: t('clientMicModeManual') },
            { value: 'off', label: t('clientMicModeOff') }
          ],
          cs.micMode || 'auto',
          (value) => saveClient({ micMode: value })
        ),
        makePillGroupCard(
          'set-pill:hostAudio',
          t('clientHostAudio'),
          t('clientHostAudioHelp'),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          cs.hostAudio === true,
          (value) => saveClient({ hostAudio: value === true })
        )
      );
    } else if (activeSettingsCat === 'network') {
      const notice = readNoticeState();
      const networkStack = el('div', 'bp-net-stack');
      networkStack.append(...buildNetworkPanels(snapshot, 'settings'));
      content.append(
        makeBitrateCard(
          'set-pill:remoteBitrate',
          'set-slider:remoteBitrate',
          t('bpRemoteBitrateShort'),
          t('clientRemoteBitrateHelp'),
          cs.remoteBitrateKbps || 30000,
          30,
          (kbps) => saveClient({ remoteBitrateKbps: kbps })
        ),
        makeNetworkFeedback(notice, 'set-net'),
        networkStack
      );
    } else {
      content.append(
        makePillGroupCard(
          'set-pill:lang',
          t('language'),
          t('appliesImmediately'),
          [{ value: 'zh-CN', label: '简体中文' }, { value: 'en', label: 'English' }],
          prefs.language || 'zh-CN',
          (value) => savePrefs({ language: value })
        ),
        makePillGroupCard(
          'set-pill:theme',
          t('theme'),
          t('appliesImmediately'),
          [
            { value: 'dark', label: t('darkTheme') },
            { value: 'light', label: t('lightTheme') },
            { value: 'system', label: t('systemTheme') }
          ],
          prefs.theme || 'system',
          (value) => savePrefs({ theme: value })
        ),
        makePillGroupCard(
          'set-pill:handheldMode',
          t('handheldModeTitle'),
          t('handheldModeHelp'),
          [
            { value: 'auto', label: t('handheldModeAuto') },
            { value: 'on', label: t('handheldModeOn') },
            { value: 'off', label: t('handheldModeOff') }
          ],
          prefs.handheldMode || 'auto',
          (value) => savePrefs({ handheldMode: value })
        )
      );
      const actionsCard = el('div', 'bp-setting-card');
      const meta = el('div', 'bp-setting-meta');
      meta.append(el('strong', '', t('logs')), el('small', '', snapshot?.version || ''));
      const group = el('div', 'bp-pill-group');
      const logsBtn = el('button', 'bp-btn-glass small', t('viewLogs'));
      logsBtn.type = 'button';
      logsBtn.dataset.bpFocusKey = 'set-action:logs';
      logsBtn.addEventListener('click', () => latestCtx?.onViewLogs?.());
      const deskBtn = el('button', 'bp-btn-glass small', t('switchToDesktopMode'));
      deskBtn.type = 'button';
      deskBtn.dataset.bpFocusKey = 'set-action:desktop';
      deskBtn.addEventListener('click', () => latestCtx?.onToggleDesktop?.());
      group.append(logsBtn, deskBtn);
      actionsCard.append(meta, group);
      content.append(actionsCard);
    }
    restoreFocusKey(content, savedContentFocus);
  }

  function renderHostView(snapshot) {
    const grid = byId('bp-host-grid');
    if (!grid || snapshot?.clientOnly === true) return;
    const savedFocus = captureFocusKey(grid);
    grid.replaceChildren();
    const allowRemote = snapshot?.allowRemoteControl === true || snapshot?.phase === 'running';
    const remoteOnly = snapshot?.remoteOnlyMode === true || snapshot?.preferences?.remoteOnlyMode === true;

    grid.append(
      makePillGroupCard(
        'host-pill:allowRemote',
        t('allowRemoteControl'),
        snapshot?.address ? `${snapshot.hostname || 'SideLantern'} · ${snapshot.address}` : t(allowRemote ? 'hostSummaryOn' : 'hostSummaryOff'),
        [{ value: true, label: t('hostStatusOn') }, { value: false, label: t('hostStatusOff') }],
        allowRemote,
        (value) => {
          const next = value === true;
          if (next === allowRemote) return;
          latestCtx?.onToggleAllowRemote?.(next);
        }
      ),
      makePillGroupCard(
        'host-pill:remoteOnly',
        t('remoteOnlyTitle'),
        t('remoteOnlyBadge'),
        [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
        remoteOnly,
        (value) => {
          const next = value === true;
          if (next === remoteOnly) return;
          latestCtx?.onToggleRemoteOnly?.(next);
        }
      )
    );

    const advCard = el('div', 'bp-setting-card');
    const meta = el('div', 'bp-setting-meta');
    meta.append(el('strong', '', t('thisHost')), el('small', '', t('bpManageHostAdvanced')));
    const openBtn = el('button', 'bp-btn-glass small', t('manageThisHost'));
    openBtn.type = 'button';
    openBtn.dataset.bpFocusKey = 'host-action:advanced';
    openBtn.addEventListener('click', () => {
      latestCtx?.onToggleDesktop?.();
      latestCtx?.onShowPage?.('host');
    });
    advCard.append(meta, openBtn);
    grid.append(advCard);
    restoreFocusKey(grid, savedFocus);
  }

  function renderNetworkSheet(snapshot) {
    const backdrop = byId('bp-network-sheet');
    const body = byId('bp-network-sheet-body');
    if (!backdrop || !body) return;
    backdrop.hidden = !networkSheetOpen;
    if (!networkSheetOpen) return;

    syncNetDrafts(snapshot);
    const savedFocus = captureFocusKey(body);
    body.replaceChildren();

    const notice = readNoticeState();
    const stack = el('div', 'bp-net-stack');
    stack.append(...buildNetworkPanels(snapshot, 'sheet'));
    body.append(makeNetworkFeedback(notice, 'bp-net'), stack);
    restoreFocusKey(body, savedFocus);
  }

  function setNetworkSheetOpen(open) {
    const next = Boolean(open);
    if (networkSheetOpen === next) return;
    networkSheetOpen = next;
    renderNetworkSheet(latestSnapshot);
    if (!next && latestSnapshot) renderSettings(latestSnapshot);
  }

  function wireStaticListeners() {
    if (shellEl?.dataset?.wired === 'true') return;
    if (!shellEl) return;
    shellEl.dataset.wired = 'true';

    for (const tab of document.querySelectorAll('[data-bp-tab]')) {
      tab.addEventListener('click', () => {
        activeTab = tab.dataset.bpTab;
        renderTopBar(latestSnapshot);
      });
    }
    byId('bp-toggle-desktop')?.addEventListener('click', () => latestCtx?.onToggleDesktop?.());
    byId('bp-stop-stream')?.addEventListener('click', () => latestCtx?.onStopStream?.());
    byId('bp-network-pill')?.addEventListener('click', () => {
      setNetworkSheetOpen(!networkSheetOpen);
    });
    byId('bp-network-sheet-close')?.addEventListener('click', () => {
      setNetworkSheetOpen(false);
    });
    byId('bp-network-sheet')?.addEventListener('click', (e) => {
      if (e.target === byId('bp-network-sheet')) {
        setNetworkSheetOpen(false);
      }
    });
    byId('bp-notice-dismiss')?.addEventListener('click', () => latestCtx?.onDismissNotice?.());
  }

  function setActiveTab(tab) {
    if (tab !== 'home' && tab !== 'settings' && tab !== 'host') return;
    if (tab === 'host' && latestSnapshot?.clientOnly === true) {
      activeTab = 'home';
    } else {
      activeTab = tab;
    }
    renderTopBar(latestSnapshot);
  }

  function closeOverlays() {
    if (networkSheetOpen) {
      setNetworkSheetOpen(false);
      return true;
    }
    return false;
  }

  function openAppsForFocused() {
    const dev = getFocusedDevice(latestSnapshot);
    if (dev && isDeviceAvailable(dev, latestSnapshot) && dev.paired) {
      latestCtx?.onOpenLaunchDialog?.(dev);
    }
  }

  function render(snapshot, ctx = {}) {
    shellEl = byId('bigpicture-shell');
    if (!shellEl) return;
    latestSnapshot = snapshot;
    latestCtx = ctx;
    lastLang = ctx.language || snapshot?.preferences?.language || 'zh-CN';

    const active = document.documentElement?.dataset?.handheld === 'true';
    if (!active) {
      networkSheetOpen = false;
      const sheet = byId('bp-network-sheet');
      if (sheet) sheet.hidden = true;
      stopClock();
      return;
    }
    ensureClock();
    wireStaticListeners();
    syncNetDrafts(snapshot);
    renderTopBar(snapshot);
    renderStreamBanner(snapshot);
    renderHero(snapshot);
    renderRail(snapshot);
    renderSettings(snapshot);
    renderHostView(snapshot);
    renderNetworkSheet(snapshot);
  }

  const bpApi = {
    render,
    setActiveTab,
    getActiveTab: () => activeTab,
    closeOverlays,
    openAppsForFocused,
    isNetworkSheetOpen: () => networkSheetOpen
  };

  if (typeof module === 'object' && module.exports) module.exports = bpApi;
  else window.sideLanternBigPicture = bpApi;
})();
