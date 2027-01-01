'use strict';

(() => {
  const internals = typeof window !== 'undefined' ? window.__TAURI_INTERNALS__ : null;
  if (!internals || typeof internals.invoke !== 'function') return;

  const invoke = (cmd, args) => (args === undefined ? internals.invoke(cmd) : internals.invoke(cmd, args));

  function subscribeEvent(eventName, callback) {
    if (typeof internals.transformCallback !== 'function') {
      throw new Error('Tauri event bridge is unavailable (missing transformCallback).');
    }
    let disposed = false;
    let eventId = null;
    let unlistenStarted = false;

    const handlerId = internals.transformCallback((event) => {
      if (disposed || typeof callback !== 'function') return;
      const payload = event && typeof event === 'object' && Object.hasOwn(event, 'payload')
        ? event.payload
        : event;
      callback(payload);
    });

    const unregisterLocalCallback = () => {
      if (typeof internals.unregisterCallback === 'function') {
        try {
          internals.unregisterCallback(handlerId);
        } catch {}
      }
    };

    const callUnlisten = (id) => {
      if (unlistenStarted || id === null || id === undefined) return;
      unlistenStarted = true;
      Promise.resolve(invoke('plugin:event|unlisten', { event: eventName, eventId: id })).catch(() => {});
    };

    Promise.resolve(invoke('plugin:event|listen', {
      event: eventName,
      target: { kind: 'Any' },
      handler: handlerId
    })).then((id) => {
      if (disposed) {
        callUnlisten(id);
        unregisterLocalCallback();
        return;
      }
      eventId = id;
    }).catch(() => {
      disposed = true;
      unregisterLocalCallback();
    });

    return () => {
      if (disposed) return;
      disposed = true;
      if (eventId !== null && eventId !== undefined) {
        callUnlisten(eventId);
        unregisterLocalCallback();
      }
    };
  }

  function detectPairingPopup() {
    const label = internals.metadata?.currentWindow?.label;
    if (label === 'pairing-popup') return true;
    const path = String(window.location?.pathname || window.location?.href || '');
    if (/(?:^|[\\/])pairing-popup\.html(?:$|[?#])/i.test(path)) return true;
    return typeof document !== 'undefined' && Boolean(document?.getElementById?.('popup-form'));
  }

  if (detectPairingPopup()) {
    if (!window.sideLanternPairing) {
      window.sideLanternPairing = {
        getState: () => invoke('pairing_get_state'),
        approvePairing: value => invoke('pairing_approve_pairing', { value }),
        cancelPairing: id => invoke('pairing_cancel_pairing', { id }),
        dismiss: () => invoke('pairing_dismiss'),
        onState: callback => subscribeEvent('side-lantern-pairing:state', callback)
      };
    }
    return;
  }

  if (!window.sideLantern) {
    window.sideLantern = {
      getState: () => invoke('get_state'),
      start: () => invoke('start_host'),
      stop: () => invoke('stop_host'),
      restartHost: () => invoke('restart_host'),
      setAllowRemoteControl: value => invoke('set_allow_remote_control', { value }),
      setLaunchAtLogin: value => invoke('set_launch_at_login', { value }),
      setPreventSleep: value => invoke('set_prevent_sleep', { value }),
      revealAppInFinder: () => invoke('reveal_app_in_finder'),
      startAppDrag: () => {
        Promise.resolve(invoke('start_app_drag')).catch(() => {});
      },
      saveSettings: value => invoke('save_settings', { value }),
      setHostPort: value => invoke('set_host_port', { value }),
      setRemoteOnlyMode: value => invoke('set_remote_only_mode', { value }),
      applyVirtualDisplay: value => invoke('apply_virtual_display', { value }),
      restartVirtualDisplay: () => invoke('restart_virtual_display'),
      installVirtualMic: () => invoke('install_virtual_mic'),
      uninstallVirtualMic: () => invoke('uninstall_virtual_mic'),
      getGamepadDriverStatus: () => invoke('get_gamepad_driver_status'),
      applyGamepadDriver: value => invoke('apply_gamepad_driver', { value }),
      applyGamepadMode: value => invoke('apply_gamepad_mode', { value }),
      setRemoteAccessEnabled: value => invoke('set_remote_access_enabled', { value }),
      setRemoteAccessListenPort: value => invoke('set_remote_access_listen_port', { value }),
      loginRemoteAccess: () => invoke('login_remote_access'),
      logoutRemoteAccess: () => invoke('logout_remote_access'),
      setEasyTierEnabled: value => invoke('easytier_set_enabled', { value }),
      getEasyTierInvite: () => invoke('easytier_get_invite'),
      importEasyTierInvite: token => invoke('easytier_import_invite', { token }),
      regenerateEasyTier: () => invoke('easytier_regenerate'),
      setEasyTierPeers: peers => invoke('easytier_set_peers', { peers }),
      setEasyTierListenPort: port => invoke('easytier_set_listen_port', { port }),
      probeTailscaleHost: value => invoke('probe_tailscale_host', { value }),
      warmupRemoteDevices: () => invoke('warmup_remote_devices'),
      refreshRemoteDevices: () => invoke('refresh_remote_devices'),
      addRemoteHost: value => invoke('add_remote_host', { value }),
      removeRemoteHost: id => invoke('remove_remote_host', { id }),
      pairRemoteHost: value => invoke('pair_remote_host', { value }),
      cancelRemotePairing: () => invoke('cancel_remote_pairing'),
      unpairRemoteHost: id => invoke('unpair_remote_host', { id }),
      getRemoteHostDetails: id => invoke('get_remote_host_details', { id }),
      startRemoteStream: value => invoke('start_remote_stream', { value }),
      stopRemoteStream: value => invoke('stop_remote_stream', { value }),
      setClientStreamSettings: value => invoke('set_client_stream_settings', { value }),
      copyText: value => invoke('copy_text', { value }),
      setPreferences: value => invoke('set_preferences', { value }),
      approvePairing: value => invoke('approve_pairing', { value }),
      cancelPairing: id => invoke('cancel_pairing', { id }),
      unpair: id => invoke('unpair', { id }),
      requestPermission: id => invoke('request_permission', { id }),
      openPermissionSettings: id => invoke('open_permission_settings', { id }),
      getApplications: () => invoke('get_applications'),
      saveApplication: input => invoke('save_application', { input }),
      deleteApplication: input => invoke('delete_application', { input }),
      openLogs: () => invoke('open_logs'),
      getLogs: options => invoke('get_logs', { options }),
      exportLogs: () => invoke('export_logs'),
      pickCoverImage: current => invoke('pick_cover_image', { current }),
      getUpdateState: () => invoke('update_get_state'),
      checkForUpdates: () => invoke('update_check'),
      downloadUpdate: () => invoke('update_download'),
      cancelUpdateDownload: () => invoke('update_cancel'),
      ignoreUpdateVersion: version => invoke('update_ignore', { version }),
      dismissUpdateBanner: () => invoke('update_dismiss_banner'),
      installUpdate: () => invoke('update_install'),
      quitForUpdateInstall: () => invoke('update_quit_for_install'),
      openUpdateDownloadPage: () => invoke('update_open_download_page'),
      onUpdateState: callback => subscribeEvent('side-lantern:update-state', callback),
      onState: callback => subscribeEvent('side-lantern:state', callback),
      onOpenPairingPrompt: callback => subscribeEvent('side-lantern:open-pairing-prompt', callback)
    };
  }
})();
