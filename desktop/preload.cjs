const { contextBridge, ipcRenderer } = require('electron');

const invoke = (action, input) => ipcRenderer.invoke(`side-lantern:${action}`, input);

contextBridge.exposeInMainWorld('sideLantern', {
  getState: () => invoke('getState'),
  start: () => invoke('start'),
  stop: () => invoke('stop'),
  restartHost: () => invoke('restartHost'),
  setAllowRemoteControl: value => invoke('setAllowRemoteControl', value),
  setPreLoginEnabled: value => invoke('setPreLoginEnabled', value),
  setPreventSleep: value => invoke('setPreventSleep', value),
  revealAppInFinder: () => invoke('revealAppInFinder'),
  startAppDrag: () => ipcRenderer.send('side-lantern:startAppDrag'),
  saveSettings: value => invoke('saveSettings', value),
  setHostPort: value => invoke('setHostPort', value),
  setRemoteOnlyMode: value => invoke('setRemoteOnlyMode', value),
  applyVirtualDisplay: value => invoke('applyVirtualDisplay', value),
  installVirtualMic: () => invoke('installVirtualMic'),
  uninstallVirtualMic: () => invoke('uninstallVirtualMic'),
  setRemoteAccessEnabled: value => invoke('setRemoteAccessEnabled', value),
  setRemoteAccessListenPort: value => invoke('setRemoteAccessListenPort', value),
  loginRemoteAccess: () => invoke('loginRemoteAccess'),
  logoutRemoteAccess: () => invoke('logoutRemoteAccess'),
  setEasyTierEnabled: value => invoke('easytier:set-enabled', value),
  getEasyTierInvite: () => invoke('easytier:get-invite'),
  importEasyTierInvite: token => invoke('easytier:import-invite', token),
  regenerateEasyTier: () => invoke('easytier:regenerate'),
  setEasyTierPeers: peers => invoke('easytier:set-peers', peers),
  setEasyTierListenPort: port => invoke('easytier:set-listen-port', port),
  probeTailscaleHost: value => invoke('probeTailscaleHost', value),
  warmupRemoteDevices: () => invoke('warmupRemoteDevices'),
  refreshRemoteDevices: () => invoke('refreshRemoteDevices'),
  addRemoteHost: value => invoke('addRemoteHost', value),
  removeRemoteHost: id => invoke('removeRemoteHost', id),
  pairRemoteHost: value => invoke('pairRemoteHost', value),
  cancelRemotePairing: () => invoke('cancelRemotePairing'),
  unpairRemoteHost: id => invoke('unpairRemoteHost', id),
  getRemoteHostDetails: id => invoke('getRemoteHostDetails', id),
  startRemoteStream: value => invoke('startRemoteStream', value),
  stopRemoteStream: value => invoke('stopRemoteStream', value),
  setClientStreamSettings: value => invoke('setClientStreamSettings', value),
  copyText: value => invoke('copyText', value),
  setPreferences: value => invoke('setPreferences', value),
  approvePairing: value => invoke('approvePairing', value),
  cancelPairing: id => invoke('cancelPairing', id),
  unpair: id => invoke('unpair', id),
  requestPermission: id => invoke('requestPermission', id),
  openPermissionSettings: id => invoke('openPermissionSettings', id),
  getApplications: () => invoke('getApplications'),
  saveApplication: input => invoke('saveApplication', input),
  deleteApplication: input => invoke('deleteApplication', input),
  openLogs: () => invoke('openLogs'),
  getLogs: options => invoke('getLogs', options),
  exportLogs: () => invoke('exportLogs'),
  pickCoverImage: current => invoke('pickCoverImage', current),
  getUpdateState: () => invoke('update:getState'),
  checkForUpdates: () => invoke('update:check'),
  downloadUpdate: () => invoke('update:download'),
  cancelUpdateDownload: () => invoke('update:cancel'),
  ignoreUpdateVersion: version => invoke('update:ignore', version),
  dismissUpdateBanner: () => invoke('update:dismissBanner'),
  installUpdate: () => invoke('update:install'),
  quitForUpdateInstall: () => invoke('update:quitForInstall'),
  openUpdateDownloadPage: () => invoke('update:openDownloadPage'),
  onUpdateState(callback) {
    const listener = (_event, updateState) => callback(updateState);
    ipcRenderer.on('side-lantern:update-state', listener);
    return () => ipcRenderer.removeListener('side-lantern:update-state', listener);
  },
  onState(callback) {
    const listener = (_event, state) => callback(state);
    ipcRenderer.on('side-lantern:state', listener);
    return () => ipcRenderer.removeListener('side-lantern:state', listener);
  },
  onOpenPairingPrompt(callback) {
    const listener = (_event, payload) => callback(payload);
    ipcRenderer.on('side-lantern:open-pairing-prompt', listener);
    return () => ipcRenderer.removeListener('side-lantern:open-pairing-prompt', listener);
  }
});
