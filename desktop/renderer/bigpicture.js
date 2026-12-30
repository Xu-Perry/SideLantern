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
        makePillGroupCard(
          'set-pill:lanBitrate',
          t('bpLanBitrateShort'),
          t('clientBitrateHelp'),
          BITRATE_OPTIONS.map((m) => ({ value: m, label: `${m}M` })),
          Math.round((cs.bitrateKbps || 20000) / 1000),
          (value) => saveClient({ bitrateKbps: Number(value) * 1000 })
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
      const ts = snapshot?.remoteAccess || {};
      const et = snapshot?.easytier || {};
      const tsAvail = ts.available === true;
      const etAvail = et.available === true;
      content.append(
        makePillGroupCard(
          'set-pill:remoteBitrate',
          t('bpRemoteBitrateShort'),
          t('clientRemoteBitrateHelp'),
          BITRATE_OPTIONS.map((m) => ({ value: m, label: `${m}M` })),
          Math.round((cs.remoteBitrateKbps || 30000) / 1000),
          (value) => saveClient({ remoteBitrateKbps: Number(value) * 1000 })
        ),
        makePillGroupCard(
          'set-pill:tailscale',
          'Tailscale',
          !tsAvail
            ? t('tailscaleNotAvailable')
            : (ts.phase === 'running' ? (ts.displayAddress || ts.ip || t('remoteAccessRunning')) : t('remoteAccessStopped')),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          ts.enabled === true,
          (value) => { if (tsAvail) latestCtx?.onToggleTailscale?.(value === true); },
          { disabled: !tsAvail }
        ),
        makePillGroupCard(
          'set-pill:easytier',
          'EasyTier',
          !etAvail
            ? t('easytierNotAvailable')
            : (et.phase === 'running' ? (et.displayAddress || et.ip || t('easytierPhaseRunning')) : t('easytierPhaseStopped')),
          [{ value: true, label: t('bpOn') }, { value: false, label: t('bpOff') }],
          et.enabled === true,
          (value) => { if (etAvail) latestCtx?.onToggleEasyTier?.(value === true); },
          { disabled: !etAvail }
        )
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

    const ts = snapshot?.remoteAccess || {};
    const et = snapshot?.easytier || {};
    const savedFocus = captureFocusKey(body);
    body.replaceChildren();

    const makeNetCard = (key, name, obj, unavailableKey, onToggle) => {
      const avail = obj?.available === true;
      const online = obj?.enabled === true && obj?.phase === 'running';
      const card = el('div', 'bp-net-card');
      const top = el('div', 'bp-net-card-top');
      const title = el('span', 'bp-net-card-title');
      title.append(el('span', `bp-dot${online ? ' on' : ''}`), document.createTextNode(name));
      const toggle = el('button', 'bp-btn-glass small', online ? t('bpOff') : t('bpOn'));
      toggle.type = 'button';
      toggle.disabled = !avail;
      toggle.dataset.bpFocusKey = `net:${key}`;
      toggle.addEventListener('click', () => {
        if (!avail) return;
        onToggle(!online);
      });
      top.append(title, toggle);
      const peersOnline = Array.isArray(obj?.peers) ? obj.peers.filter((p) => p?.online).length : 0;
      const metaText = !avail
        ? t(unavailableKey)
        : (online
            ? [obj.displayAddress || obj.ip, peersOnline > 0 ? `${peersOnline} peers` : ''].filter(Boolean).join(' · ')
            : t('remoteAccessStopped'));
      card.append(top, el('div', 'bp-net-card-meta', metaText));
      return card;
    };

    body.append(
      makeNetCard('tailscale', 'Tailscale', ts, 'tailscaleNotAvailable', (next) => latestCtx?.onToggleTailscale?.(next)),
      makeNetCard('easytier', 'EasyTier', et, 'easytierNotAvailable', (next) => latestCtx?.onToggleEasyTier?.(next))
    );
    restoreFocusKey(body, savedFocus);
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
      networkSheetOpen = !networkSheetOpen;
      renderNetworkSheet(latestSnapshot);
    });
    byId('bp-network-sheet-close')?.addEventListener('click', () => {
      networkSheetOpen = false;
      renderNetworkSheet(latestSnapshot);
    });
    byId('bp-network-sheet')?.addEventListener('click', (e) => {
      if (e.target === byId('bp-network-sheet')) {
        networkSheetOpen = false;
        renderNetworkSheet(latestSnapshot);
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
      networkSheetOpen = false;
      renderNetworkSheet(latestSnapshot);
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
